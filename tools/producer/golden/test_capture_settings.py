"""Check project-specific capture settings without starting the renderer."""

import json
from pathlib import Path
import tempfile
import unittest

from capture_vivid_scene import build_parser, load_producer_capture_settings, parse_capture_inputs


class CaptureSettingsTest(unittest.TestCase):
    def test_capture_uses_only_steam_sources_in_order(self):
        global_config = {
            "per-output-projects": {"DP-1": {"project-path": "/current"}},
            "change-wallpaper-directory-path": "/legacy",
        }
        mixed = [
            {"type": "folder", "path": "/collection"},
            {"type": "steam", "path": "/games"},
            {"type": "video", "path": "/clip.mp4"},
            {"type": "steam", "path": "/other"},
        ]
        with tempfile.TemporaryDirectory() as directory:
            config = Path(directory) / "config.json"
            for sources, expected in ((None, ["/legacy"]), ([], []), (mixed, ["/games", "/other"])):
                if sources is not None:
                    global_config["wallpaper-sources"] = sources
                config.write_text(json.dumps({"global": global_config}))
                settings, _ = load_producer_capture_settings(config, "DP-1", None)
                self.assertEqual(settings["steam_libraries"], expected)

    def test_project_precedence(self):
        display = {
            "project-path": "/current",
            "content-fit": 2,
            "saved-projects": {
                "/current": {"scene-image-upscale": 0, "scene-video-upscale": 0},
                "/capture": {
                    "content-fit": 3, "mute": False, "volume": 0,
                    "scene-image-upscale": 3,
                    "scene-video-upscale": 2,
                    "user-properties": {"tint": "1 0 0"},
                },
            },
        }
        with tempfile.TemporaryDirectory() as directory:
            config = Path(directory) / "config.json"
            global_config = {"volume": 75, "mute": True, "per-output-projects": {"DP-1": display}}
            config.write_text(json.dumps({"global": global_config}))
            scenario = Path(directory) / "scenario.json"
            scenario.write_text(json.dumps({"project": "/capture"}))
            cli = ["--library", "libVividScene.so", "--output", "frame.png",
                   "--config", str(config), "--display-key", "DP-1", "--scenario", str(scenario)]

            args, _, saved = parse_capture_inputs(build_parser(), cli)
            self.assertEqual((args.project, args.image_upscale, args.video_upscale), ("/capture", 3, 2))
            self.assertEqual((args.content_fit, args.mute, args.volume), (3, False, 0))
            self.assertEqual(saved, {"tint": "1 0 0"})

            args, _, _ = parse_capture_inputs(
                build_parser(), cli + ["--image-upscale", "32", "--video-upscale", "27"])
            self.assertEqual((args.image_upscale, args.video_upscale), (32, 27))

            args, _, saved = parse_capture_inputs(build_parser(), cli + ["--project", "/current"])
            self.assertEqual((args.project, args.image_upscale, args.video_upscale), ("/current", 0, 0))
            self.assertEqual((args.content_fit, args.mute, args.volume), (2, True, 75))
            self.assertEqual(saved, {})

            display["mute"] = True
            config.write_text(json.dumps({"global": global_config}))
            self.assertTrue(load_producer_capture_settings(config, "DP-1", "/capture")[0]["mute"])


if __name__ == "__main__":
    unittest.main()
