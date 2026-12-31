"""Read-only access to the public Wallpaper Engine Workshop catalog."""

from collections import OrderedDict
import html
import http.client
import json
import re
import threading
import time
from urllib.error import HTTPError
from urllib.parse import parse_qs, urlencode, urlsplit
from urllib.request import Request, urlopen


# This identifies the catalog to browse and its local content directory.
WORKSHOP_APP_ID = 431960
PAGE_SIZE = 30
BROWSE_URL = "https://steamcommunity.com/workshop/browse/?"
DETAILS_URL = "https://api.steampowered.com/ISteamRemoteStorage/GetPublishedFileDetails/v1/"
TREND_DAYS = {"day": 1, "trend": 7, "month": 30, "quarter": 90, "halfYear": 180, "year": 365}
SORTS = {"rated": "toprated", "latest": "mostrecent", "updated": "lastupdated",
         "popular": "totaluniquesubscribers", "relevance": "textsearch"}
# Use Steam's canonical tag names both for the filter controls and to validate
# incoming selections. A wallpaper has one tag per group except for features.
FILTER_GROUPS = {
    "features": ("Approved", "Audio responsive", "Customizable", "3D", "HDR",
                 "Puppet Warp", "Media Integration", "User Shortcut", "Video Texture"),
    "types": ("Scene", "Video", "Web"),
    "ratings": ("Everyone", "Questionable", "Mature"),
    "resolutions": (
        "Standard Definition", "1280 x 720", "1366 x 768", "1920 x 1080", "2560 x 1440", "3840 x 2160",
        "Ultrawide Standard Definition", "Ultrawide 2560 x 1080", "Ultrawide 3440 x 1440",
        "Dual Standard Definition", "Dual 3840 x 1080", "Dual 5120 x 1440", "Dual 7680 x 2160",
        "Triple Standard Definition", "Triple 4096 x 768", "Triple 5760 x 1080", "Triple 7680 x 1440",
        "Triple 11520 x 2160", "Portrait Standard Definition", "Portrait 720 x 1280",
        "Portrait 1080 x 1920", "Portrait 1440 x 2560", "Portrait 2160 x 3840",
        "Other resolution", "Dynamic resolution",
    ),
    "genres": (
        "Abstract", "Animal", "Anime", "Cartoon", "CGI", "Cyberpunk", "Fantasy", "Game",
        "Girls", "Guys", "Landscape", "Medieval", "Memes", "MMD", "Music", "Nature", "Pixel art",
        "Relaxing", "Retro", "Sci-Fi", "Sports", "Technology", "Television", "Vehicle", "Unspecified",
    ),
}
DEFAULT_FILTERS = {**FILTER_GROUPS, "features": (), "ratings": ("Everyone",)}
TYPES = tuple(tag.lower() for tag in FILTER_GROUPS["types"])
PREVIEW_HOSTS = ("images.steamusercontent.com", "steamuserimages-a.akamaihd.net",
                 "steamuserimages-a.akamaihd.net.cn")


class WorkshopError(Exception):
    """Stable error codes for the localized catalog UI."""


def fetch(url, *, data=None, timeout=12):
    limit = 4 * 1024 * 1024
    request = Request(url, data=data, headers={"User-Agent": "VividWorkshop/1.0"})
    try:
        with urlopen(request, timeout=timeout) as response:
            body = response.read(limit + 1)
    except HTTPError as error:
        error.close()
        raise WorkshopError("busy" if error.code == 429 else "network") from error
    except (OSError, http.client.HTTPException) as error:
        raise WorkshopError("network") from error
    if len(body) > limit:
        raise WorkshopError("invalidResponse")
    return body


def valid_id(value):
    # PublishedFileId_t is uint64. Never pass it through a JS floating point number.
    return (isinstance(value, str) and re.fullmatch(r"[1-9][0-9]{0,19}", value) is not None
            and int(value) < (1 << 64) - 1)


def search_id(text):
    if re.fullmatch(r"[0-9]+", text):
        if not valid_id(text):
            raise WorkshopError("invalid")
        return text
    if "://" not in text:
        return None
    try:
        url = urlsplit(text)
        ids = parse_qs(url.query).get("id", [])
        if (url.scheme in ("https", "http") and url.netloc.lower() == "steamcommunity.com"
                and url.path.rstrip("/") in ("/sharedfiles/filedetails", "/workshop/filedetails")
                and len(ids) == 1 and valid_id(ids[0])):
            return ids[0]
    except ValueError:
        pass
    raise WorkshopError("invalid")


def preview_url(raw):
    try:
        url = urlsplit(raw)
    except ValueError:
        return ""
    if url.scheme != "https" or url.netloc not in PREVIEW_HOSTS or not url.path.startswith("/ugc/"):
        return ""
    return url._replace(query="", fragment="").geturl()


def wallpaper(row, filters=None):
    item = row.get("publishedfileid")
    if (not valid_id(item) or row.get("consumer_appid", row.get("consumer_app_id")) != WORKSHOP_APP_ID
            or row.get("file_type", 0) != 0 or row.get("banned") or row.get("result", 1) != 1):
        return None
    tags = [tag["tag"] for tag in row.get("tags", []) if tag.get("tag")]
    kind = next((tag.lower() for tag in tags if tag.lower() in TYPES), None)
    if not kind or "Asset" in tags or "Preset" in tags or "Application" in tags:
        return None
    if filters:
        for group, selected in filters.items():
            if group == "features":
                if not all(tag in tags for tag in selected):
                    return None
            elif selected != FILTER_GROUPS[group] and not any(tag in tags for tag in selected):
                return None
    entry = {
        "id": item, "type": kind, "title": (row.get("title") or item)[:256],
        "description": (row.get("short_description") or row.get("description") or "")[:1200],
        "size": max(0, int(row.get("file_size") or 0)),
        "preview": preview_url(row.get("preview_url") or ""),
        "resolution": next((tag for tag in tags if tag in FILTER_GROUPS["resolutions"]
                            or re.fullmatch(r"\d+ x \d+", tag)), ""),
    }
    if "Approved" in tags:
        entry["approved"] = True
    return entry


def community_file(item):
    # The Web API and Steam Community are separate services. On Web API
    # outages a public item page still identifies the exact file and app.
    body = fetch(f"https://steamcommunity.com/sharedfiles/filedetails/?id={item}&l=english").decode()
    if not re.search(rf"""<a onclick="SubscribeItem\(\s*'{item}',\s*'{WORKSHOP_APP_ID}'\s*\);" id="SubscribeItemBtn" """, body):
        return []

    def field(pattern):
        match = re.search(pattern, body, re.S)
        return html.unescape(match[1]) if match else ""

    tags = []
    for group in re.findall(r'class="workshopTags">(.*?)</div>', body, re.S):
        tags.extend({"tag": html.unescape(tag)} for tag in re.findall(r'<a [^>]+>([^<]+)</a>', group))
    size = re.search(r'class="detailsStatRight">([\d.]+) ([KMGT])B</div>', body)
    entry = wallpaper({
        "publishedfileid": item, "consumer_appid": WORKSHOP_APP_ID, "tags": tags,
        "title": field(r'class="workshopItemTitle">([^<]*)</div>'),
        "preview_url": field(r'<meta property="og:image" content="([^"]+)"'),
        "file_size": float(size[1]) * 1000 ** (" KMGT".index(size[2])) if size else 0,
        "description": field(r'id="highlightContent">([^<]*)'),
    })
    return [entry] if entry else []


def published_file(item):
    params = {"itemcount": 1, "publishedfileids[0]": item}
    try:
        payload = json.loads(fetch(DETAILS_URL, data=urlencode(params).encode(), timeout=5))
    except WorkshopError as error:
        if str(error) == "network":
            return community_file(item)
        raise
    for row in payload["response"]["publishedfiledetails"]:
        if row.get("publishedfileid") == item:
            entry = wallpaper(row)
            return [entry] if entry else []
    return []


def search_filters(request):
    supplied = request.get("filters", {})
    kind = request.get("kind", "")
    if (not isinstance(supplied, dict) or supplied.keys() - FILTER_GROUPS.keys()
            or kind not in ("", *TYPES) or (kind and "types" in supplied)):
        raise WorkshopError("invalid")
    filters = DEFAULT_FILTERS.copy()
    if kind:
        filters["types"] = (kind.title(),)
    for group, values in supplied.items():
        options = FILTER_GROUPS[group]
        if (not isinstance(values, list) or len(values) > len(options)
                or any(tag not in options for tag in values)):
            raise WorkshopError("invalid")
        # Normalize the order for both the request URL and the in-memory cache.
        selected = tuple(tag for tag in options if tag in values)
        if len(selected) != len(values):
            raise WorkshopError("invalid")
        filters[group] = selected
    return filters


def browse(text, filters, sort, page):
    required = list(filters["features"])
    excluded = ["Asset", "Preset"]
    # Steam intersects required tags. For multiple choices in a mutually
    # exclusive group, exclude the complement so Steam applies the union
    # across the entire catalog before ranking and paginating the results.
    for group in ("ratings", "types", "genres", "resolutions"):
        selected = filters[group]
        if not selected:
            return {"items": [], "more": False, "pages": 0}
        if len(selected) == 1:
            required.append(selected[0])
        else:
            excluded.extend(tag for tag in FILTER_GROUPS[group] if tag not in selected)
            if group == "types":
                excluded.append("Application")
    params = {"appid": WORKSHOP_APP_ID, "section": "readytouseitems",
              "browsesort": SORTS.get(sort, "trend"), "l": "english", "p": page,
              "searchtext": text, "requiredtags[]": required, "excludedtags[]": excluded}
    if sort in TREND_DAYS:
        params["days"] = TREND_DAYS[sort]
    body = fetch(BROWSE_URL + urlencode(params, doseq=True)).decode("utf-8")
    # Steam's public catalog embeds the initial page in a JSON data script.
    # Parse just that data. Do not serve the remote page or execute any script.
    match = re.search(r'<script\b[^>]*\bid="valve-ssr-data"[^>]*>(.*?)</script>', body, re.S)
    if not match:
        raise WorkshopError("invalidResponse")
    data = json.loads(json.loads(match[1])["renderContext"]["queryData"])
    for query in data["queries"]:
        key = query["queryKey"]
        if key[0] != "workshop_browse" or key[1]["appid"] != WORKSHOP_APP_ID:
            continue
        result = query["state"]["data"]
        if result["eresult"] != 1 or result["current_page"] != page:
            raise WorkshopError("invalidResponse")
        items = []
        for row in result.get("results", [])[:PAGE_SIZE]:
            entry = wallpaper(row, filters)
            if entry:
                items.append(entry)
        pages = min(result["total_pages"], 10000)
        return {"items": items, "more": page < pages, "pages": pages}
    raise WorkshopError("invalidResponse")


class WorkshopCatalog:
    def __init__(self):
        self.lock = threading.Lock()
        self.pages = OrderedDict()

    def search(self, request):
        text = request.get("text", "")
        if not isinstance(text, str) or len(text) > 512:
            raise WorkshopError("invalid")
        text = text.strip()
        filters = search_filters(request)
        sort = request.get("sort", "relevance" if text else "trend")
        page = request.get("page", 1)
        if (not isinstance(sort, str) or sort not in (*SORTS, *TREND_DAYS)
                or type(page) is not int or not 1 <= page <= 10000):
            raise WorkshopError("invalid")
        item = search_id(text)
        key = (item,) if item else (text, tuple(filters.values()), sort, page)
        with self.lock:
            cached = self.pages.get(key)
            if cached and not request.get("refresh") and time.monotonic() - cached[0] < 180:
                return cached[1]
        try:
            if item:
                result = {"items": published_file(item), "more": False}
            else:
                result = browse(text, filters, sort, page)
        except (AttributeError, IndexError, KeyError, TypeError, ValueError) as error:
            raise WorkshopError("invalidResponse") from error

        with self.lock:
            self.pages[key] = (time.monotonic(), result)
            self.pages.move_to_end(key)
            while len(self.pages) > 12:
                self.pages.popitem(last=False)
        return result
