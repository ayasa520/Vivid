import json
import pathlib
import tempfile
import unittest

import vivid_webui_server as webui


class WallpaperSettingsTest(unittest.TestCase):
    def test_edit_and_select_preserve_other_projects_and_outputs(self):
        key = webui.PER_OUTPUT_PROJECTS
        state = {"global": {key: {
            "DP-1": {
                "project-path": "lake",
                "project-type": "video",
                "savedProjects": {
                    "lake": {"user-properties": {"volume": 20}},
                    "city": {"user-properties": {"speed": 1}},
                },
            },
            "DP-2": {"project-path": "clouds"},
        }}}
        original = json.loads(json.dumps(state))
        edited = webui.wallpaper_properties_patch(state, "DP-1", "city", "scene", {"speed": 2})
        self.assertEqual(edited[key]["DP-1"]["project-path"], "lake")
        self.assertEqual(edited[key]["DP-1"]["project-type"], "video")
        snapshot = {"global": edited}
        city = webui.stored_project_entry(snapshot, "DP-1", "city")
        self.assertEqual(city["user-properties"], {"speed": 2})
        selected = webui.wallpaper_select_patch(snapshot, "DP-1", "city", "scene",
                                                city["user-properties"])
        display = selected[key]["DP-1"]
        self.assertEqual(display["project-path"], "city")
        self.assertEqual(display["project-type"], "scene")
        self.assertEqual(display["saved-projects"]["lake"]["user-properties"], {"volume": 20})
        self.assertEqual(selected[key]["DP-2"], state["global"][key]["DP-2"])
        self.assertEqual(edited[key]["DP-1"]["project-path"], "lake")
        self.assertEqual(state, original)


class ProjectLibraryTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = pathlib.Path(folder.name).resolve()

    def test_local_folder_and_single_file(self):
        video = self.root / "海 风.MP4"
        cover = video.with_suffix(".jpg")
        for path in (video, cover, self.root / "lake.mov", self.root / "night.m4v",
                     self.root / "city.MKV", self.root / "clouds.webm",
                     self.root / "note.txt", self.root / "unsupported.avi"):
            path.touch()

        projects = webui.list_projects(self.root)
        self.assertEqual(len(projects), 5)
        self.assertEqual(len({p["configId"] for p in projects}), 5)
        self.assertTrue(all(p["type"] == "video" and p["path"] == p["entryPath"]
                            for p in projects))
        single, = webui.list_projects(video)
        self.assertIn(single, projects)
        self.assertEqual(single["title"], video.stem)
        self.assertEqual(single["previewPath"], str(cover))
        patch = webui.wallpaper_select_patch({}, "DP-1", single["path"], single["type"], {})
        selected = patch[webui.PER_OUTPUT_PROJECTS]["DP-1"]
        self.assertEqual(selected["project-path"], str(video))
        self.assertEqual(selected["project-type"], "video")

    def test_steam_project_keeps_directory_identity(self):
        steamapps = self.root / "steamapps"
        (steamapps / "common" / "wallpaper_engine").mkdir(parents=True)
        project = steamapps / "workshop" / "content" / "431960" / "123"
        project.mkdir(parents=True)
        video = project / "clip.mp4"
        video.touch()
        (project / "project.json").write_text(json.dumps({
            "type": "video", "title": "Example", "file": video.name, "workshopid": 123,
        }))
        item, = webui.list_projects(self.root)
        self.assertEqual(item["configId"], "workshop:123")
        self.assertEqual(item["path"], str(project))
        self.assertEqual(item["entryPath"], str(video))
        self.assertEqual(webui.list_projects(project), [item])
        self.assertEqual(webui.list_projects(video)[0]["path"], str(video))
