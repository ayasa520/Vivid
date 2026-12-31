"""Check project-specific capture settings without starting the renderer."""

import json
from pathlib import Path
import tempfile
import unittest

from capture_vivid_scene import build_parser, parse_capture_inputs


class CaptureSettingsTest(unittest.TestCase):
    def test_project_precedence(self):
        display = {
            "project-path": "/current",
            "saved-projects": {
                "/current": {"scene-image-upscale": 0, "scene-video-upscale": 0},
                "/capture": {
                    "scene-image-upscale": 3,
                    "scene-video-upscale": 2,
                    "user-properties": {"tint": "1 0 0"},
                },
            },
        }
        with tempfile.TemporaryDirectory() as directory:
            config = Path(directory) / "config.json"
            config.write_text(json.dumps({"global": {"per-output-projects": {"DP-1": display}}}))
            scenario = Path(directory) / "scenario.json"
            scenario.write_text(json.dumps({"project": "/capture"}))
            cli = ["--library", "libVividScene.so", "--output", "frame.png",
                   "--config", str(config), "--display-key", "DP-1", "--scenario", str(scenario)]

            args, _, saved = parse_capture_inputs(build_parser(), cli)
            self.assertEqual((args.project, args.image_upscale, args.video_upscale), ("/capture", 3, 2))
            self.assertEqual(saved, {"tint": "1 0 0"})

            args, _, saved = parse_capture_inputs(build_parser(), cli + ["--project", "/current"])
            self.assertEqual((args.project, args.image_upscale, args.video_upscale), ("/current", 0, 0))
            self.assertEqual(saved, {})


if __name__ == "__main__":
    unittest.main()
