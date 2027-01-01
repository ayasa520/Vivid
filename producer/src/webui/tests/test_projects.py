from email.message import Message
import io
import json
import pathlib
import tempfile
import unittest
from unittest import mock

import vivid_webui_server as webui


class WebUIStartupTest(unittest.TestCase):
    @mock.patch.object(webui, "producer_control")
    def test_waits_for_producer_and_respects_explicit_clear(self, control):
        config = {webui.WALLPAPER_SOURCES: [], webui.CHANGE_WALLPAPER_DIRECTORY_PATH: "/old"}
        control.side_effect = [FileNotFoundError, ConnectionRefusedError, {"payload": {"global": config}}]
        with mock.patch.object(webui.time, "sleep"):
            self.assertTrue(webui.should_open_on_startup("display.sock"))
        self.assertEqual(control.call_args_list, [mock.call("display.sock", webui.CONTROL_GET_STATE)] * 3)

    @mock.patch.object(webui, "producer_control")
    def test_configured_sources_skip_open_even_when_offline(self, control):
        for kind in ("steam", "folder", "video"):
            source = {"type": kind, "path": "/offline/movie.mp4" if kind == "video" else "/offline"}
            control.return_value = {"payload": {"global": {webui.WALLPAPER_SOURCES: [source]}}}
            self.assertFalse(webui.should_open_on_startup("display.sock"))
        control.return_value = {"payload": {"global": {webui.CHANGE_WALLPAPER_DIRECTORY_PATH: "/offline"}}}
        self.assertFalse(webui.should_open_on_startup("display.sock"))

    @mock.patch.object(webui, "producer_control")
    def test_missing_snapshot_is_not_an_empty_library(self, control):
        control.return_value = {"payload": {}}
        self.assertFalse(webui.should_open_on_startup("display.sock"))
        control.side_effect = FileNotFoundError
        with mock.patch.object(webui.time, "monotonic", side_effect=[0, 15]), mock.patch.object(webui.sys, "stderr"):
            self.assertFalse(webui.should_open_on_startup("display.sock"))

    @mock.patch.object(webui.threading, "Thread")
    @mock.patch.object(webui, "producer_control", return_value={"payload": {"global": {}}})
    @mock.patch.object(webui, "ThreadingHTTPServer")
    def test_joint_startup_uses_the_bound_port_once_before_serving_edits(self, server, control, thread):
        httpd = server.return_value
        httpd.server_address = ("0.0.0.0", 9876)

        def serve():
            control.assert_called_once_with("display.sock", webui.CONTROL_GET_STATE)

        with mock.patch.object(webui.sys, "argv", ["webui", "--socket", "display.sock"]) as argv, \
                mock.patch.object(webui.sys, "stdout"):
            webui.main()
            control.assert_not_called()
            thread.assert_not_called()
            argv.append("--open-if-no-sources")
            httpd.serve_forever.side_effect = serve
            webui.main()
        thread.assert_called_once_with(target=webui.open_browser, args=("http://127.0.0.1:9876/",), daemon=True)
        thread.return_value.start.assert_called_once()

    @mock.patch.object(webui.subprocess, "run", side_effect=FileNotFoundError)
    def test_missing_desktop_opener_is_nonfatal(self, run):
        url = "http://127.0.0.1:9876/"
        with mock.patch.object(webui.shutil, "which", return_value=None), mock.patch.object(webui.sys, "stderr"):
            webui.open_browser(url)
        run.assert_called_once()
        self.assertEqual(run.call_args.args[0], ["gio", "open", url])

    @mock.patch.object(webui.subprocess, "run")
    def test_appimage_opens_browser_with_host_runtime(self, run):
        url = "http://127.0.0.1:9876/"
        env = {"APPDIR": "/image", "PATH": "/image/bin:/usr/bin", "HOSTPATH": "/usr/bin",
               "PYTHONHOME": "/image", "GST_PLUGIN_SYSTEM_PATH_1_0": "/image/lib/gstreamer-1.0"}
        with mock.patch.dict(webui.os.environ, env, clear=True), mock.patch.object(webui.shutil, "which"):
            webui.open_browser(url)
            self.assertEqual(dict(webui.os.environ), env)
        run.assert_called_once()
        self.assertEqual(run.call_args.args[0], ["xdg-open", url])
        self.assertTrue(run.call_args.kwargs["start_new_session"])
        host = run.call_args.kwargs["env"]
        self.assertEqual(host["PATH"], "/usr/bin")
        self.assertNotIn("PYTHONHOME", host)
        self.assertNotIn("GST_PLUGIN_SYSTEM_PATH_1_0", host)


class ReportEnvironmentTest(unittest.TestCase):
    def test_packaged_version_and_host_distribution_without_launch_paths(self):
        with mock.patch.dict(webui.os.environ, {
            "APPIMAGE": "/private/Vivid.AppImage", "VIVID_BUILD_VERSION": "development",
            "XDG_CURRENT_DESKTOP": "KDE", "XDG_SESSION_TYPE": "wayland",
        }, clear=True), mock.patch.object(pathlib.Path, "is_file", return_value=False), \
                mock.patch.object(pathlib.Path, "read_text", side_effect=["1.2.3\n", 'PRETTY_NAME="Test Linux"']):
            info = webui.report_environment()
        self.assertEqual(info["package"], "AppImage")
        self.assertEqual(info["version"], "1.2.3")
        self.assertEqual(info["os"], "Test Linux")
        self.assertEqual(info["desktop"], "KDE")
        self.assertEqual(info["session"], "wayland")
        self.assertNotIn("private", json.dumps(info))

    def test_missing_optional_metadata_does_not_block_the_controller(self):
        with mock.patch.dict(webui.os.environ, {"VIVID_BUILD_VERSION": "dev-123"}, clear=True), \
                mock.patch.object(pathlib.Path, "read_text", side_effect=OSError):
            info = webui.report_environment()
        self.assertEqual(info["version"], "dev-123")
        self.assertEqual(info["os"], "Linux")

    def test_renderer_errors_keep_their_targets_in_the_status_snapshot(self):
        handler = webui.VividWebUIHandler.__new__(webui.VividWebUIHandler)
        handler.server = mock.Mock(socket_path="unused")
        handler.path = "/api/renderer-status"
        handler._send_json = mock.Mock()
        errors = ["renderer route 7 failed to start: missing scene"]
        targets = {"7": {"displayKey": "secondary", "projectPath": "/lake"}}
        state = {"renderer-errors": errors, "renderer-error-targets": targets}
        with mock.patch.object(webui, "producer_control", return_value={"payload": state}):
            handler.do_GET()
        handler._send_json.assert_called_once_with(200, {
            "ok": True, "errors": errors, "errorTargets": targets, "upscaling": {},
        })


class ResourceDirectoryTest(unittest.TestCase):
    def setUp(self):
        handler = webui.VividWebUIHandler
        self.handler = handler.__new__(handler)
        self.handler.client_address = ("127.0.0.1", 49152)
        self.handler.headers = Message()
        self.handler.headers["Host"] = "127.0.0.1:8765"
        self.handler.headers["Origin"] = "http://127.0.0.1:8765"
        self.handler.headers["Content-Type"] = "application/json"
        self.handler.path = "/api/scene-assets/choose-directory"
        self.handler._read_json_body = mock.Mock(return_value={"locale": "zh-CN"})
        self.handler._send_json = mock.Mock()

    @mock.patch.object(webui.subprocess, "run")
    def test_preserves_portal_path_and_handles_cancel(self, run):
        path = "/run/flatpak/doc/1234/测试 素材 "
        run.return_value.returncode = 0
        for selection in (path, ""):
            run.return_value.stdout = selection.encode("utf-8")
            self.handler.do_POST()
            self.handler._send_json.assert_called_with(200, {"ok": True, "path": selection or None})
        self.assertEqual(run.call_args.args[0][1], "选择场景资源目录")

    @mock.patch.object(webui, "choose_scene_directory")
    def test_picker_is_local_and_same_origin(self, choose):
        self.handler.headers.replace_header("Origin", "http://localhost:1234")
        self.handler.do_POST()
        self.handler._send_json.assert_called_with(403, mock.ANY)
        self.handler.headers.replace_header("Origin", "http://127.0.0.1:8765")
        self.handler.client_address = ("192.0.2.1", 49152)
        self.handler.do_POST()
        self.handler._send_json.assert_called_with(403, mock.ANY)
        choose.assert_not_called()

    @mock.patch.object(webui, "choose_scene_directory")
    def test_busy_and_failed_picker_can_be_retried(self, choose):
        with self.handler._chooser_lock:
            self.handler.do_POST()
            self.handler._send_json.assert_called_with(409, mock.ANY)
            choose.assert_not_called()
        choose.side_effect = [RuntimeError("missing portal"), None]
        self.handler.do_POST()
        self.handler._send_json.assert_called_with(502, {"ok": False, "error": "missing portal"})
        self.handler.do_POST()
        self.handler._send_json.assert_called_with(200, {"ok": True, "path": None})

    @mock.patch.object(webui.subprocess, "run")
    def test_wallpaper_chooser_modes_multiselect_and_cancel(self, run):
        self.handler.path = "/api/wallpaper/choose-sources"
        run.return_value.returncode = 0
        for kind, title, flag in (("steam", "选择 Steam 库", "--directories"),
                                  ("folder", "选择本地文件夹", "--directories"),
                                  ("video", "选择本地视频文件", "--videos")):
            self.handler._read_json_body.return_value = {"type": kind, "locale": "zh-CN"}
            paths = ["/run/user/1000/doc/1234/海 风", "/tmp/line\nbreak "]
            for selected in (paths, []):
                run.return_value.stdout = "\0".join(selected).encode("utf-8")
                self.handler.do_POST()
                self.assertEqual(run.call_args.args[0][1:], [title, flag])
                self.handler._send_json.assert_called_with(200, {"ok": True, "paths": selected})

    @mock.patch.object(webui.subprocess, "run")
    def test_wallpaper_chooser_shares_access_checks_and_lock(self, run):
        self.handler.path = "/api/wallpaper/choose-sources"
        self.handler._read_json_body.return_value = {"type": "unknown"}
        self.handler.do_POST()
        self.handler._send_json.assert_called_with(400, mock.ANY)
        self.handler._read_json_body.return_value = {"type": "folder"}
        with self.handler._chooser_lock:
            self.handler.do_POST()
            self.handler._send_json.assert_called_with(409, mock.ANY)
        self.handler.headers.replace_header("Origin", "http://localhost:1234")
        self.handler.do_POST()
        self.handler._send_json.assert_called_with(403, mock.ANY)
        run.assert_not_called()


class WallpaperSettingsTest(unittest.TestCase):
    def test_snapshot_allows_next_edit_before_first_frame_error(self):
        key = webui.J["CONTROL_ENVELOPE"]
        applied = mock.Mock()

        def response(opcode, request, **fields):
            fields[key["requestId"]] = request
            body = webui.encode_control_frame(opcode, fields)[webui.FRAME_HEADER_BYTES:]
            return webui.EVT_CONTROL, body

        def replies():
            yield webui.EVT_WELCOME, b""
            yield response(webui.CONTROL_STATE_SNAPSHOT, 7)
            applied.assert_not_called()
            yield response(webui.CONTROL_STATE_SNAPSHOT, 9)
            applied.assert_called_once_with()
            yield response(webui.CONTROL_ERROR, 8, **{key["message"]: "missing scene"})

        with mock.patch.object(webui.socket, "socket") as connection, mock.patch.object(
            webui.select, "select", return_value=([], [], [])
        ), mock.patch.object(webui, "read_frame", side_effect=replies()):
            with self.assertRaisesRegex(RuntimeError, "missing scene"):
                webui.producer_control("unused", webui.CONTROL_SET_STATE,
                                       {key["requestId"]: 8}, on_applied=applied)
            connection.return_value.__enter__.return_value.sendall.assert_called_with(
                webui.encode_control_frame(webui.CONTROL_GET_STATE, {key["requestId"]: 9}))

    def test_mute_preserves_latest_selection_and_saved_properties(self):
        key = webui.PER_OUTPUT_PROJECTS
        original = {"project-path": "lake", "saved-projects": {"lake": {"speed": 3}}}
        state = {"global": {key: {"panel": original}}, "outputs": [{"displayKey": "panel"}]}
        patch = webui.wallpaper_update_patch("mute", {"displayKey": "panel", "mute": True}, state)
        self.assertEqual(patch[key]["panel"], {**original, "mute": True})
        self.assertNotIn("mute", original)

    def test_selection_saves_pending_edit_for_its_own_output(self):
        key = webui.PER_OUTPUT_PROJECTS
        state = {"global": {key: {"panel": {"saved-projects": {"/old": {"meta": 7}}}}}}
        edit = {"displayKey": "panel", "projectPath": "/old", "projectType": "scene",
                "properties": {"rate": 2}}
        for output, path in (("panel", "/new"), ("panel", "/old"), ("other", "/new")):
            patch = webui.wallpaper_select_patch(state, output, path, "scene", {"rate": 4}, edit)
            entry = patch[key][output]
            self.assertEqual(entry["project-path"], path)
            saved = entry["saved-projects"]
            self.assertEqual(saved[path]["user-properties"], {"rate": 4})
            if output == "other":
                self.assertNotIn("/old", saved)
            elif path == "/new":
                self.assertEqual(saved["/old"]["user-properties"], {"rate": 2})
                self.assertEqual(saved["/old"]["meta"], 7)
        self.assertEqual(state["global"][key]["panel"]["saved-projects"]["/old"], {"meta": 7})

    def test_upscale_override_stays_with_its_display_and_project(self):
        key = webui.PER_OUTPUT_PROJECTS
        original = {"user-properties": {"speed": 3}, "scene-video-upscale": 1}
        state = {"global": {key: {"panel": {"project-path": "/other",
                                            "savedProjects": {"/lake": original}}}}}
        state["outputs"] = [{"displayKey": "panel"}]
        request = {"displayKey": "panel", "projectPath": "/lake", "projectType": "scene",
                   "key": "scene-image-upscale", "value": 4}
        patch = webui.wallpaper_update_patch("upscale", request, state)
        self.assertEqual(patch[key]["panel"]["project-path"], "/other")
        saved = patch[key]["panel"]["saved-projects"]["/lake"]
        self.assertEqual(saved, {**original, "scene-image-upscale": 4})
        request["value"] = None
        reset = webui.wallpaper_update_patch("upscale", request, {**state, "global": patch})
        self.assertEqual(reset[key]["panel"]["saved-projects"]["/lake"], original)
        for value in (True, -1, 42, "S"):
            with self.assertRaises(ValueError):
                webui.wallpaper_update_patch("upscale", {**request, "value": value}, state)
        with self.assertRaises(ValueError):
            webui.wallpaper_update_patch("upscale", {**request, "key": "video-upscale"}, state)

    def test_wallpaper_playback_settings_preserve_properties_and_other_wallpapers(self):
        key = webui.PER_OUTPUT_PROJECTS
        original = {"user-properties": {"volume": {"value": 37}, "mute": {"value": True}},
                    "scene-video-upscale": 2}
        other = {"project-path": "/lake", "saved-projects": {"/lake": {"volume": 90}}}
        entry = {"project-path": "/other", "mute": True, "content-fit": 2,
                 "savedProjects": {"/lake": original, "/other": {"volume": 20}}}
        state = {"global": {key: {"panel": entry, "external": other}},
                 "outputs": [{"displayKey": "panel"}, {"displayKey": "external"}]}
        request = {"displayKey": "panel", "projectPath": "/lake", "projectType": "scene"}
        snapshot = state
        for setting, value in (("mute", False), ("volume", 0), ("content-fit", 3)):
            patch = webui.wallpaper_update_patch(
                "playback", {**request, "key": setting, "value": value}, snapshot)
            snapshot = {**state, "global": patch}
        expected = {**original, "mute": False, "volume": 0, "content-fit": 3}
        self.assertEqual(webui.stored_project_entry(snapshot, "panel", "/lake"), expected)
        self.assertEqual(patch[key]["external"], other)
        self.assertEqual(patch[key]["panel"]["project-path"], "/other")
        self.assertTrue(patch[key]["panel"]["mute"])
        self.assertEqual(patch[key]["panel"]["content-fit"], 2)
        self.assertEqual(webui.stored_project_entry(snapshot, "panel", "/other"), {"volume": 20})
        self.assertNotIn("volume", original)
        selected = webui.wallpaper_update_patch("select", request, snapshot)
        self.assertEqual(selected[key]["panel"]["saved-projects"]["/lake"],
                         {**expected, "project-type": "scene"})
        for setting in ("mute", "volume", "content-fit"):
            patch = webui.wallpaper_update_patch(
                "playback", {**request, "key": setting, "value": None}, snapshot)
            snapshot = {**state, "global": patch}
        self.assertEqual(webui.stored_project_entry(snapshot, "panel", "/lake"), original)

    def test_playback_values_are_typed_and_scoped_to_supported_projects(self):
        state = {"global": {}, "outputs": [{"displayKey": "panel"}]}
        request = {"displayKey": "panel", "projectPath": "/lake"}
        for kind in ("scene", "web", "video"):
            for key, value in (("volume", 100), ("mute", True), ("content-fit", 1)):
                edit = {**request, "projectType": kind, "key": key, "value": value}
                patch = webui.wallpaper_update_patch("playback", edit, state)
                saved = patch[webui.PER_OUTPUT_PROJECTS]["panel"]["saved-projects"]["/lake"]
                self.assertEqual(saved, {key: value})
        for key, values in (("content-fit", (True, 0, 4, "1", 2.0)), ("mute", (0, 1, "false")),
                            ("volume", (False, -1, 101, 0.5, "60")), ("video-upscale", (None, 1))):
            for value in values:
                with self.assertRaises(ValueError):
                    webui.wallpaper_update_patch("playback", {
                        **request, "projectType": "video", "key": key, "value": value,
                    }, state)
        for fields in ({"projectType": "web"}, {"projectType": "other", "value": 42}):
            with self.assertRaises(ValueError):
                webui.wallpaper_update_patch("playback", {**request, "key": "volume", **fields}, state)

    def test_upscale_presets_for_video_and_scene_textures(self):
        state = {"global": {}, "outputs": [{"displayKey": "panel"}]}
        for kind, key in (("video", "video-upscale"), ("scene", "scene-video-upscale"),
                          ("scene", "scene-image-upscale")):
            request = {"displayKey": "panel", "projectPath": "/lake", "projectType": kind,
                       "key": key}
            for value in range(42):
                patch = webui.wallpaper_update_patch("upscale", {**request, "value": value}, state)
                saved = patch[webui.PER_OUTPUT_PROJECTS]["panel"]["saved-projects"]["/lake"]
                self.assertEqual(saved[key], value)
            for value in (True, -1, 42, "3", 3.0):
                with self.assertRaises(ValueError):
                    webui.wallpaper_update_patch("upscale", {**request, "value": value}, state)

    def test_renderer_error_reaches_wallpaper_selection(self):
        def response(opcode, request, **fields):
            fields[webui.J["CONTROL_ENVELOPE"]["requestId"]] = request
            body = webui.encode_control_frame(opcode, fields)[webui.FRAME_HEADER_BYTES:]
            return webui.EVT_CONTROL, body

        hello = (webui.EVT_WELCOME, b"")
        key = webui.J["CONTROL_ENVELOPE"]
        request = {key["requestId"]: 8}
        missing = "missing file: /assets/fonts/scene.ttf"
        replies = [
            hello,
            response(webui.CONTROL_ERROR, 7, **{key["message"]: "unrelated"}),
            response(webui.CONTROL_ACK, 8),
            hello,
            response(webui.CONTROL_ERROR, 8, **{key["message"]: missing}),
        ]
        with mock.patch.object(webui.socket, "socket"), mock.patch.object(
            webui, "read_frame", side_effect=replies
        ):
            result = webui.producer_control("unused", webui.CONTROL_SET_STATE, request)
            self.assertEqual(result["opcode"], webui.CONTROL_ACK)
            with self.assertRaisesRegex(RuntimeError, "missing file: /assets/fonts/scene") as error:
                webui.producer_control("unused", webui.CONTROL_SET_STATE, request)
            self.assertIn(missing, str(error.exception))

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


class StandaloneLibraryTest(unittest.TestCase):
    def make_scene(self, path):
        path.mkdir(parents=True)
        (path / "project.json").write_text(json.dumps({
            "title": "Sample", "type": "scene", "file": "scene.json",
        }))
        (path / "scene.pkg").write_bytes(b"sample")
        return path

    def test_scene_requires_a_document_or_package(self):
        with tempfile.TemporaryDirectory() as folder:
            root = pathlib.Path(folder).resolve()
            manifest = root / "project.json"
            manifest.write_text(json.dumps({"type": "scene"}))
            self.assertEqual(webui.list_projects(root), [])
            manifest.write_text(json.dumps({"type": "", "file": "scene.json"}))
            self.assertEqual(webui.list_projects(root), [])
            (root / "scene.pkg").write_bytes(b"sample")
            self.assertEqual(webui.load_project(root)["entryPath"], str(root / "scene.pkg"))
            (root / "scene.json").write_text("{}")
            project = webui.load_project(root)
            self.assertEqual(project["type"], "scene")
            self.assertEqual(project["entryPath"], str(root / "scene.json"))

    def test_workshop_library_without_installed_assets(self):
        with tempfile.TemporaryDirectory() as folder:
            root = pathlib.Path(folder).resolve()
            workshop = root / "steamapps" / "workshop" / "content" / "431960"
            project = self.make_scene(workshop / "42")
            self.assertFalse(webui.has_wallpaper_engine_install(root))
            self.assertEqual(webui.wallpaper_engine_project_roots(root), [str(workshop)])
            for selection in (root, workshop, project):
                self.assertEqual([p["path"] for p in webui.list_projects(selection)], [str(project)])

    def test_project_and_collection_inside_a_steam_library(self):
        with tempfile.TemporaryDirectory() as folder:
            root = pathlib.Path(folder).resolve()
            (root / "steamapps" / "common" / "wallpaper_engine").mkdir(parents=True)
            workshop = root / "steamapps" / "workshop" / "content" / "431960"
            project = self.make_scene(workshop / "42")
            self.make_scene(workshop / "43")
            loose = self.make_scene(root / "external" / "loose")
            local = self.make_scene(root / "steamapps" / "local-scenes" / "sample")
            for selection, expected in ((project, project), (loose, loose), (loose.parent, loose),
                                        (local.parent, local)):
                self.assertEqual([p["path"] for p in webui.list_projects(selection)], [str(expected)])
            self.assertEqual(webui.normalize_library_root_path(workshop), str(root))

    def test_direct_project_hides_its_embedded_video(self):
        with tempfile.TemporaryDirectory() as folder:
            project = self.make_scene(pathlib.Path(folder).resolve() / "standalone")
            (project / "movie.mp4").write_bytes(b"sample")
            for selection in (project, project.parent):
                projects = webui.list_projects(selection)
                self.assertEqual([(p["path"], p["type"]) for p in projects],
                                 [(str(project), "scene")])


class ProjectPreviewTest(unittest.TestCase):
    def test_gif_poster_keeps_the_first_frame_and_its_extensions(self):
        # Two frames sharing a black and white palette and a loop extension.
        header = bytes.fromhex("474946383961 0100 0100 800000 000000 ffffff")
        loop = bytes.fromhex("21ff0b 4e45545343415045322e30 0301000000")
        delay = bytes.fromhex("21f90400 0a00 0000")
        black = bytes.fromhex("2c 0000 0000 0100 0100 00 02 02 4401 00")
        white = bytes.fromhex("2c 0000 0000 0100 0100 00 02 02 4c01 00")
        first = header + loop + delay + black
        source = io.BytesIO(first + delay + white + b"\x3b")
        self.assertEqual(webui.gif_first_frame_end(source), len(first))


class ProjectLibraryTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = pathlib.Path(folder.name).resolve()

    @mock.patch.object(webui, "projects_from_roots")
    def test_settings_include_sources_before_a_project_scan(self, scan):
        workshop = self.root / "steamapps" / "workshop" / "content" / "431960"
        workshop.mkdir(parents=True)
        legacy = {webui.CHANGE_WALLPAPER_DIRECTORY_PATH: str(workshop)}
        steam = {"type": "steam", "path": str(self.root)}
        sources = [steam, {"type": "video", "path": "/offline/movie.mp4"}]
        handler = webui.VividWebUIHandler.__new__(webui.VividWebUIHandler)
        handler.server = mock.Mock(socket_path="unused", report_environment={})
        handler.path = "/api/state"
        handler._send_json = mock.Mock()
        for config, expected in ((legacy, [steam]), ({webui.WALLPAPER_SOURCES: sources}, sources),
                                 ({**legacy, webui.WALLPAPER_SOURCES: []}, [])):
            control = {"payload": {"global": config}}
            with mock.patch.object(webui, "producer_control", return_value=control):
                handler.do_GET()
            handler._send_json.assert_called_with(200, {
                "ok": True, "control": control, "environment": {}, "sources": expected,
            })
        scan.assert_not_called()
        self.assertNotIn(webui.WALLPAPER_SOURCES, legacy)

    def test_legacy_source_and_explicit_clear(self):
        steam = self.root / "steamapps" / "workshop" / "content" / "431960"
        project = steam / "123"
        project.mkdir(parents=True)
        (project / "project.json").write_text('{"type":"video","file":"clip.mp4"}')
        video = project / "clip.mp4"
        video.touch()
        for path, kind, expected in ((self.root, "steam", self.root), (steam, "steam", self.root),
                                     (project, "folder", project), (video, "video", video)):
            config = {webui.CHANGE_WALLPAPER_DIRECTORY_PATH: str(path)}
            self.assertEqual(webui.wallpaper_sources(config), [{"type": kind, "path": str(expected)}])
            self.assertEqual(webui.wallpaper_sources({**config, webui.WALLPAPER_SOURCES: []}), [])

    def test_combined_scan_preserves_typed_roots_and_skips_duplicates(self):
        steam = self.root / "Steam"
        workshop = steam / "SteamApps" / "Workshop" / "Content" / "431960"
        nested = workshop / "999"
        nested.mkdir(parents=True)
        (nested / "project.json").write_text('{"type":"scene"}')
        (nested / "scene.pkg").touch()
        (nested / "embedded.mp4").touch()
        local = self.root / "local"
        local.mkdir()
        video = local / "海 风.MP4"
        video.touch()
        alias = self.root / "alias.mp4"
        alias.symlink_to(video)
        other = self.root / "city.webm"
        other.touch()
        extra = steam / "loose.mkv"
        extra.touch()
        self.assertEqual(webui.source_roots("folder", str(steam)), [str(steam)])
        self.assertEqual(webui.source_roots("steam", str(steam)), [str(workshop)])
        sources = [
            {"type": "steam", "path": str(steam)},
            {"type": "folder", "path": str(nested)},
            {"type": "folder", "path": str(local)},
            {"type": "video", "path": str(video)},
            {"type": "video", "path": str(alias)},
            {"type": "video", "path": str(other)},
            {"type": "folder", "path": str(self.root / "offline")},
        ]
        handler = webui.VividWebUIHandler.__new__(webui.VividWebUIHandler)
        handler.path = "/api/projects?includeState=0"
        handler._producer_state = mock.Mock(return_value=({}, {"global": {webui.WALLPAPER_SOURCES: sources}}))
        handler._send_json = mock.Mock()
        handler.do_GET()
        status, response = handler._send_json.call_args.args
        self.assertEqual(status, 200)
        self.assertNotIn("state", response)
        self.assertEqual(response["sources"], sources)
        self.assertEqual(response["unavailable"], [6])
        self.assertCountEqual([item["path"] for item in response["projects"]], map(str, (nested, video, other)))

    def test_edit_without_display_preserves_offline_paths_and_saved_wallpapers(self):
        key = webui.WALLPAPER_SOURCES
        old = str(self.root / "offline")
        config = {webui.CHANGE_WALLPAPER_DIRECTORY_PATH: old,
                  webui.PER_OUTPUT_PROJECTS: {"DP-1": {"project-path": old}}}
        video = self.root / "clip.MOV"
        video.touch()
        request = {"operation": "add", "type": "video", "paths": [str(video)] * 2}
        patch = webui.wallpaper_update_patch("sources", request, {"global": config})
        self.assertEqual(patch, {key: [{"type": "folder", "path": old},
                                       {"type": "video", "path": str(video)}]})
        self.assertEqual(webui.wallpaper_sources_patch(patch, request), {})
        remove = {"operation": "remove", "type": "folder", "paths": [old]}
        edited = webui.wallpaper_sources_patch(patch, remove)
        self.assertEqual(edited, {key: [{"type": "video", "path": str(video)}]})
        self.assertEqual(webui.wallpaper_sources_patch(edited, {**request, "operation": "remove"}), {key: []})
        self.assertTrue(video.is_file())
        self.assertEqual(config[webui.PER_OUTPUT_PROJECTS]["DP-1"]["project-path"], old)

    def test_invalid_source_does_not_partially_add_a_batch(self):
        video = self.root / "clip.mp4"
        video.touch()
        unsupported = self.root / "clip.avi"
        unsupported.touch()
        for kind, paths in (("steam", [self.root]), ("folder", [video]), ("video", [self.root]),
                            ("video", [video, unsupported]), ("video", [self.root / "gone.mp4"]),
                            ("folder", ["relative"]), ("other", [self.root])):
            request = {"operation": "add", "type": kind, "paths": list(map(str, paths))}
            with self.assertRaises(ValueError):
                webui.wallpaper_sources_patch({}, request)

    def test_steam_layout_selections_are_one_source(self):
        apps = self.root / "steamapps"
        workshop = apps / "workshop" / "content" / "431960"
        workshop.mkdir(parents=True)
        paths = list(map(str, (self.root, apps, workshop)))
        patch = webui.wallpaper_sources_patch({}, {"operation": "add", "type": "steam", "paths": paths})
        self.assertEqual(patch, {webui.WALLPAPER_SOURCES: [{"type": "steam", "path": str(self.root)}]})

    def test_oversized_list_cannot_make_the_producer_snapshot_unreadable(self):
        state = {"global": {"volume": 50}, "outputs": [{"displayKey": "DP-1"}]}
        request = {"operation": "add", "type": "folder", "paths": [str(self.root)]}
        with mock.patch.object(webui, "MAX_BODY_BYTES", 128):
            with self.assertRaises(OverflowError):
                webui.wallpaper_update_patch("sources", request, state)
        self.assertEqual(state["global"], {"volume": 50})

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
