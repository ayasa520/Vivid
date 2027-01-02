import json
import pathlib
import tempfile
import unittest
from unittest import mock

from vivid_playlist import playlist_index
from vivid_protocol_config_keys import PROJECT_BROWSER_FILTER_STATE
import vivid_webui_server as webui


class PlaylistLibraryTest(unittest.TestCase):
    def setUp(self):
        scratch = tempfile.TemporaryDirectory()
        self.addCleanup(scratch.cleanup)
        root = pathlib.Path(scratch.name)
        self.config = {
            webui.WALLPAPER_SOURCES: [{"type": "folder", "path": str(root)},
                                      {"type": "folder", "path": str(root / "offline")}],
            webui.WALLPAPER_METADATA: {
                "workshop:10": {"favorite": True, "tags": ["Dusk"]},
                "workshop:12": {"favorite": True},
            },
        }
        for key, title, tags in (("10", "Clouds", ["Nature"]), ("11", "Autumn", ["Nature", "Sky"]),
                                 ("12", "Beach", []), ("13", "Desert", [])):
            project = root / key
            project.mkdir()
            (project / "clip.mp4").touch()
            manifest = {"title": title, "tags": tags, "workshopid": key, "type": "video",
                        "file": "clip.mp4", "contentrating": "Mature" if key == "12" else "Everyone"}
            (project / "project.json").write_text(json.dumps(manifest))

    def groups(self, *rules):
        with mock.patch.object(webui, "normalize_scene_properties", side_effect=AssertionError):
            index = playlist_index({**self.config, webui.SMART_PLAYLISTS: rules})
        items = [pathlib.Path(item["path"]).name for item in index["items"]]
        self.assertEqual(len(items), len(set(items)))
        return [[items[i] for i in group] for group in index["groups"]]

    def test_manual_order_mixed_with_filters_and_exclusions(self):
        manual = {"auto-fill": False, "items": ["workshop:13", "workshop:10", "workshop:13",
                                                "workshop:999", "workshop:12"]}
        combined = {**manual, "auto-fill": True, "tags": ["Nature"]}
        self.assertEqual(self.groups(manual, combined, {**combined, "excluded": ["workshop:11"]},
                                     {"auto-fill": False, "items": []}),
                         [["13", "10"], ["13", "10", "11"], ["13", "10"], []])

    def test_author_tags_personal_tags_favorites_and_untagged_items(self):
        self.assertEqual(self.groups({"favorites-only": True}, {"tags": ["DUSK", "sky"]},
                                     {"tags": ["nature", "dusk"], "match-all-tags": True},
                                     {"favorites-only": True, "tags": ["Sky"]}, {"tags": ["Unspecified"]}),
                         [["10"], ["11", "10"], ["10"], [], ["13"]])

    def test_no_lists_uses_title_order_and_only_respects_rating_filters(self):
        self.assertEqual(self.groups(), [["11", "10", "13"]])
        self.config[PROJECT_BROWSER_FILTER_STATE] = json.dumps({
            "contentrating": {"Mature": True}, "tags": {"Nature": False},
            "type": {"video": False}, "favoritesOnly": True,
        })
        self.assertEqual(self.groups(), [["11", "12", "10", "13"]])
        self.config[PROJECT_BROWSER_FILTER_STATE] = "broken"
        self.assertEqual(self.groups(), [["11", "10", "13"]])


class PlaylistUpdateTest(unittest.TestCase):
    def test_metadata_merges_without_a_display_and_removes_empty_entries(self):
        key = webui.WALLPAPER_METADATA
        previous = {"workshop:11": {"favorite": True}, "path:/x": {"favorite": True}}
        config = {key: previous}
        request = {"configId": "path:/x", "tags": [" Nature ", "nature", "云"]}
        patch = webui.wallpaper_update_patch("metadata", request, {"global": config})
        self.assertEqual(previous["path:/x"], {"favorite": True})
        self.assertEqual(patch[key]["path:/x"], {"favorite": True, "tags": ["Nature", "云"]})
        patch = webui.wallpaper_metadata_patch(patch, {"configId": "path:/x", "favorite": False})
        self.assertEqual(patch[key]["path:/x"], {"tags": ["Nature", "云"]})
        self.assertEqual(webui.wallpaper_metadata_patch(patch, {"configId": "path:/x", "tags": []}),
                         {key: {"workshop:11": {"favorite": True}}})

    def test_rejects_invalid_values_stale_edits_and_oversized_snapshots(self):
        for invalid in ({"configId": "path:", "favorite": True}, {"favorite": 1},
                        {"tags": [" "]}, {"tags": ["a\0b"]}, {"tags": "red"}, {}):
            with self.assertRaises(ValueError):
                webui.wallpaper_metadata_patch({}, {"configId": "workshop:1", **invalid})
        for invalid in ({webui.CHANGE_WALLPAPER_MODE: 3}, {webui.CHANGE_WALLPAPER_INTERVAL: 0},
                        {webui.CHANGE_WALLPAPER: 1}):
            with self.assertRaises(ValueError):
                webui.wallpaper_update_patch("playlists", {"playlists": [], **invalid}, {"global": {}})
        with self.assertRaises(webui.PlaylistChanged):
            webui.wallpaper_update_patch("playlists", {"playlists": [], "previous": []},
                                         {"global": {webui.SMART_PLAYLISTS: [{"name": "New list"}]}})
        with self.assertRaises(OverflowError):
            webui.wallpaper_update_patch("metadata", {"configId": "path:/x", "tags": ["云" * 22000]},
                                         {"global": {}})

    @mock.patch.object(webui, "producer_control")
    def test_concurrent_rotation_replays_only_the_requested_property_edit(self, control):
        def snapshot(serial, path):
            return {}, {"playlist": {"serial": serial}, "outputs": [{"displayKey": "DP-1"}],
                        "global": {webui.PER_OUTPUT_PROJECTS: {"DP-1": {"project-path": path}}}}

        handler = webui.VividWebUIHandler.__new__(webui.VividWebUIHandler)
        handler.path = "/api/wallpaper/properties"
        handler.server = mock.Mock(socket_path="display.sock")
        handler._read_json_body = mock.Mock(return_value={"displayKey": "DP-1", "projectPath": "/old",
                                                         "properties": {"color": "red"}})
        handler._producer_state = mock.Mock(side_effect=[snapshot(6, "/old"), snapshot(7, "/new")])
        handler._send_json = mock.Mock()
        control.side_effect = [webui.PlaylistChanged("rotated"), {}]
        handler.do_POST()
        self.assertEqual(handler._send_json.call_args.args[0], 200)
        self.assertEqual([call.args[2]["ifPlaylistSerial"] for call in control.call_args_list], [6, 7])
        entry = control.call_args.args[2][webui.PER_OUTPUT_PROJECTS]["DP-1"]
        self.assertEqual(entry["project-path"], "/new")
        self.assertEqual(entry[webui.SAVED_PROJECTS]["/old"]["user-properties"], {"color": "red"})
