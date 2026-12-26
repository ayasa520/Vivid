import json
import pathlib
import tempfile
import unittest

import vivid_webui_server as webui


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
