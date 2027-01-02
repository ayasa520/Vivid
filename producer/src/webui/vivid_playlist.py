"""Build the producer's playlist index using the same library scan as the WebUI."""

import json
import sys

from vivid_protocol_config_keys import PROJECT_BROWSER_FILTER_STATE, SMART_PLAYLISTS, WALLPAPER_METADATA
from vivid_webui_server import json_object, library_roots, projects_from_roots, wallpaper_sources


def playlist_index(config):
    roots, _ = library_roots(wallpaper_sources(config))
    projects = projects_from_roots(roots, summary=True)
    # Ignore transient searches and ordinary browse filters, but never put a
    # rating the user has hidden on the desktop during unattended playback.
    try:
        filters = json_object(json.loads(config.get(PROJECT_BROWSER_FILTER_STATE) or "{}"))
    except (ValueError, TypeError):
        filters = {}
    ratings = {"Mature": False, **json_object(filters.get("contentrating"))}
    metadata = config.get(WALLPAPER_METADATA, {})
    rules = config.get(SMART_PLAYLISTS) or [{}]
    # Explicit choices retain insertion order. A rule may also contribute
    # matching wallpapers after those choices. Removing a match excludes it
    # only from this playlist, without changing its favorite flag or tags.
    available = {}
    for project in projects:
        if ratings.get(project["contentrating"]) is False:
            continue
        key = project["configId"]
        personal = metadata.get(key, {})
        tags = {tag.strip().lower() for tag in project["tags"] + personal.get("tags", []) if tag.strip()}
        available.setdefault(key, (project, bool(personal.get("favorite")), tags or {"unspecified"}))

    ordered = sorted(available, key=lambda key: available[key][0]["title"].lower())
    indices = {}
    items, groups = [], []
    for rule in rules:
        selected = dict.fromkeys(key for key in rule.get("items", []) if key in available)
        if rule.get("auto-fill", True):
            excluded = set(rule.get("excluded", []))
            wanted = {tag.strip().lower() for tag in rule.get("tags", [])}
            for key in ordered:
                _, favorite, tags = available[key]
                if key in excluded or (rule.get("favorites-only") and not favorite):
                    continue
                if wanted and not (wanted <= tags if rule.get("match-all-tags") else wanted & tags):
                    continue
                selected[key] = None
        group = []
        for key in selected:
            if key not in indices:
                project = available[key][0]
                indices[key] = len(items)
                items.append({"path": project["path"], "type": project["type"]})
            group.append(indices[key])
        groups.append(group)
    return {"items": items, "groups": groups}


if __name__ == "__main__":
    json.dump(playlist_index(json.load(sys.stdin.buffer)), sys.stdout, separators=(",", ":"))
