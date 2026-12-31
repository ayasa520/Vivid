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
SORTS = {"trend": "trend", "latest": "mostrecent", "popular": "totaluniquesubscribers"}
TYPES = ("scene", "video", "web")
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


def wallpaper(row):
    item = row.get("publishedfileid")
    if (not valid_id(item) or row.get("consumer_appid", row.get("consumer_app_id")) != WORKSHOP_APP_ID
            or row.get("file_type", 0) != 0 or row.get("banned") or row.get("result", 1) != 1):
        return None
    tags = [tag["tag"] for tag in row.get("tags", []) if tag.get("tag")]
    kind = next((tag.lower() for tag in tags if tag.lower() in TYPES), None)
    if not kind:
        return None
    return {
        "id": item, "type": kind, "title": (row.get("title") or item)[:256],
        "description": (row.get("short_description") or row.get("description") or "")[:1200],
        "size": max(0, int(row.get("file_size") or 0)),
        "preview": preview_url(row.get("preview_url") or ""),
        "resolution": next((tag for tag in tags if re.fullmatch(r"\d+ x \d+", tag)), ""),
    }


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


def browse(text, kind, sort, page):
    order = "textsearch" if text and sort == "trend" else SORTS[sort]
    params = {"appid": WORKSHOP_APP_ID, "section": "readytouseitems", "browsesort": order,
              "days": 7, "l": "english", "p": page, "searchtext": text,
              "requiredtags[]": ["Everyone"] + ([kind.title()] if kind else [])}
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
            entry = wallpaper(row)
            if entry and (not kind or entry["type"] == kind):
                items.append(entry)
        return {"items": items, "more": page < result["total_pages"]}
    raise WorkshopError("invalidResponse")


class WorkshopCatalog:
    def __init__(self):
        self.lock = threading.Lock()
        self.pages = OrderedDict()

    def search(self, request):
        text = request.get("text", "")
        kind = request.get("kind", "")
        sort = request.get("sort", "trend")
        page = request.get("page", 1)
        if (not isinstance(text, str) or len(text) > 512 or kind not in ("", *TYPES)
                or not isinstance(sort, str) or sort not in SORTS
                or type(page) is not int or not 1 <= page <= 10000):
            raise WorkshopError("invalid")
        text = text.strip()
        item = search_id(text)
        key = (item,) if item else (text, kind, sort, page)
        with self.lock:
            cached = self.pages.get(key)
            if cached and not request.get("refresh") and time.monotonic() - cached[0] < 180:
                return cached[1]
        try:
            if item:
                result = {"items": published_file(item), "more": False}
            else:
                result = browse(text, kind, sort, page)
        except (AttributeError, IndexError, KeyError, TypeError, ValueError) as error:
            raise WorkshopError("invalidResponse") from error

        with self.lock:
            self.pages[key] = (time.monotonic(), result)
            self.pages.move_to_end(key)
            while len(self.pages) > 12:
                self.pages.popitem(last=False)
        return result
