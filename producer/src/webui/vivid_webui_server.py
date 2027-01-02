#!/usr/bin/env python3

import argparse
import json
import mimetypes
import os
import pathlib
import select
import shutil
import socket
import stat
import struct
import subprocess
import sys
import threading
import time
import urllib.parse
import urllib.error
import urllib.request
from contextlib import ExitStack, contextmanager
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

from vivid_workshop import (
    DEFAULT_FILTERS, FILTER_GROUPS, WORKSHOP_APP_ID, WorkshopCatalog, WorkshopError, valid_id,
)
from vivid_protocol_codec import pack_control_header
from vivid_protocol_config_keys import (
    CHANGE_WALLPAPER, CHANGE_WALLPAPER_DIRECTORY_PATH, CHANGE_WALLPAPER_INTERVAL, CHANGE_WALLPAPER_MODE,
    CONTENT_FIT, MUTE, PER_OUTPUT_PROJECTS, SCENE_IMAGE_UPSCALE,
    SCENE_VIDEO_UPSCALE, SMART_PLAYLISTS, VIDEO_UPSCALE, VOLUME, WALLPAPER_METADATA, WALLPAPER_SOURCES,
)
from vivid_protocol_json_fields import J
from vivid_protocol_meta import error_name
from vivid_protocol_constants import (
    VIVID_DISPLAY_CONTROL_ACK as CONTROL_ACK,
    VIVID_DISPLAY_CONTROL_ERROR as CONTROL_ERROR,
    VIVID_DISPLAY_CONTROL_GET_SCREENSHOT as CONTROL_GET_SCREENSHOT,
    VIVID_DISPLAY_CONTROL_GET_STATE as CONTROL_GET_STATE,
    VIVID_DISPLAY_CONTROL_HEADER_BYTES as CONTROL_HEADER_BYTES,
    VIVID_DISPLAY_CONTROL_NEXT_WALLPAPER as CONTROL_NEXT_WALLPAPER,
    VIVID_DISPLAY_CONTROL_SCREENSHOT as CONTROL_SCREENSHOT,
    VIVID_DISPLAY_CONTROL_SET_CONTENT_FIT as CONTROL_SET_CONTENT_FIT,
    VIVID_DISPLAY_CONTROL_SET_MUTED as CONTROL_SET_MUTED,
    VIVID_DISPLAY_CONTROL_SET_SCENE_FPS as CONTROL_SET_SCENE_FPS,
    VIVID_DISPLAY_CONTROL_SET_STATE as CONTROL_SET_STATE,
    VIVID_DISPLAY_CONTROL_SET_VOLUME as CONTROL_SET_VOLUME,
    VIVID_DISPLAY_CONTROL_STATE_SNAPSHOT as CONTROL_STATE_SNAPSHOT,
    VIVID_DISPLAY_CODEC_MAX_BODY_BYTES as MAX_BODY_BYTES,
    VIVID_DISPLAY_ERR_CONTROL_INVALID as ERR_CONTROL_INVALID,
    VIVID_DISPLAY_ERR_CONTROL_NO_FRAME as ERR_CONTROL_NO_FRAME,
    VIVID_DISPLAY_ERR_CONTROL_PLAYLIST_CHANGED as ERR_CONTROL_PLAYLIST_CHANGED,
    VIVID_DISPLAY_ERR_CONTROL_SCREENSHOT_BUSY as ERR_CONTROL_SCREENSHOT_BUSY,
    VIVID_DISPLAY_ERR_OUTPUT_REJECTED as ERR_OUTPUT_REJECTED,
    VIVID_DISPLAY_FRAME_HEADER_BYTES as FRAME_HEADER_BYTES,
    VIVID_DISPLAY_EVT_CONTROL as EVT_CONTROL,
    VIVID_DISPLAY_EVT_WELCOME as EVT_WELCOME,
    VIVID_DISPLAY_PROTOCOL_NAME as PROTOCOL_NAME,
    VIVID_DISPLAY_PROTOCOL_VERSION as PROTOCOL_VERSION,
    VIVID_DISPLAY_REQ_CONTROL as REQ_CONTROL,
    VIVID_DISPLAY_REQ_HELLO as REQ_HELLO,
)


CONTROL_ACTIONS = {
    "getState": CONTROL_GET_STATE,
    "nextWallpaper": CONTROL_NEXT_WALLPAPER,
    "setMuted": CONTROL_SET_MUTED,
    "setVolume": CONTROL_SET_VOLUME,
    "setContentFit": CONTROL_SET_CONTENT_FIT,
    "setSceneFps": CONTROL_SET_SCENE_FPS,
    "patchState": CONTROL_SET_STATE,
}

WALLPAPER_ENGINE_WORKSHOP_APP_ID = str(WORKSHOP_APP_ID)
STEAM_APPS_NAMES = ("steamapps", "SteamApps", "Steamapps")
SOURCE_CHOOSER_TITLES = {
    "steam": ("Choose Steam libraries", "选择 Steam 库"),
    "folder": ("Choose local folders", "选择本地文件夹"),
    "video": ("Choose video files", "选择本地视频文件"),
}
PROJECT_TYPES = {"video", "web", "scene"}
PROJECT_CONTENT_RATINGS = ("Everyone", "Questionable", "Mature")
SCENE_PROPERTY_EDITABLE_STRINGS = {
    "color",
    "combo",
    "directory",
    "file",
    "scenetexture",
    "textinput",
}
SCENE_PROPERTY_STRING_TYPES = SCENE_PROPERTY_EDITABLE_STRINGS | {"group", "text"}
SCENE_PROPERTY_EDITABLE_TYPES = SCENE_PROPERTY_EDITABLE_STRINGS | {"bool", "slider"}
THUMBNAIL_EXTENSIONS = (".gif", ".jpg", ".jpeg", ".png", ".webp", ".bmp")
LOCAL_VIDEO_EXTENSIONS = {".mp4", ".m4v", ".mov", ".mkv", ".webm"}
REMOTE_IMAGE_MAX_BYTES = 16 * 1024 * 1024
REMOTE_IMAGE_TIMEOUT_SECONDS = 8
REMOTE_IMAGE_USER_AGENT = (
    "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 "
    "(KHTML, like Gecko) VividWebUI/0.1 Safari/537.36"
)


def default_socket_path():
    env_socket = os.environ.get("VIVID_DISPLAY_SOCKET")
    if env_socket:
        return env_socket

    runtime_dir = os.environ.get("XDG_RUNTIME_DIR", "/tmp")
    host_runtime_dir = runtime_dir

    # Flatpak gives the app an app-private runtime directory. The producer
    # intentionally publishes the display socket in the host runtime directory
    # so the unsandboxed GNOME Shell consumer can connect to the same endpoint.
    if pathlib.Path("/.flatpak-info").exists():
        runtime_path = pathlib.Path(runtime_dir)
        if runtime_path.parent.name == "app":
            host_runtime_dir = str(runtime_path.parent.parent)

    return str(pathlib.Path(host_runtime_dir) / "vivid" / "display-v1.sock")


def report_environment():
    """Identify the running build and host without exposing paths or hostnames."""
    flatpak = pathlib.Path("/.flatpak-info").is_file()
    package = "native"
    if flatpak:
        package = "Flatpak"
    elif os.environ.get("APPIMAGE") or os.environ.get("APPDIR"):
        package = "AppImage"
    try:
        version = pathlib.Path(__file__).with_name("version.txt").read_text(encoding="utf-8").strip()
    except (OSError, UnicodeError):
        version = os.environ.get("VIVID_BUILD_VERSION", "development")

    # /etc/os-release inside Flatpak describes the runtime, not the host.
    release = pathlib.Path("/run/host/os-release" if flatpak else "/etc/os-release")
    try:
        lines = release.read_text(encoding="utf-8").splitlines()
        distro = next((line.partition("=")[2].strip('"') for line in lines if line.startswith("PRETTY_NAME=")),
                      "Linux")
    except (OSError, UnicodeError):
        distro = "Linux"
    kernel = os.uname()
    return {
        "version": version, "package": package, "os": distro,
        "kernel": kernel.release, "arch": kernel.machine,
        "desktop": os.environ.get("XDG_CURRENT_DESKTOP", ""),
        "session": os.environ.get("XDG_SESSION_TYPE", ""),
    }


def encode_frame(opcode, body=b""):
    if len(body) > MAX_BODY_BYTES:
        raise ValueError(f"frame body too large: {len(body)} bytes")
    return struct.pack("<HH", opcode, len(body) + FRAME_HEADER_BYTES) + body


def encode_json_frame(opcode, payload):
    return encode_frame(opcode, json.dumps(payload, separators=(",", ":")).encode("utf-8"))


def encode_control_frame(control_opcode, payload):
    body_json = json.dumps(payload or {}, ensure_ascii=False, separators=(",", ":")).encode("utf-8")
    control_header = pack_control_header(control_opcode, 0, len(body_json))
    return encode_frame(REQ_CONTROL, control_header + body_json)


def read_exact(sock, size):
    chunks = []
    remaining = size
    while remaining:
        chunk = sock.recv(remaining)
        if not chunk:
            raise ConnectionError("producer closed the socket")
        chunks.append(chunk)
        remaining -= len(chunk)
    return b"".join(chunks)


def read_frame(sock, header=b""):
    if len(header) > FRAME_HEADER_BYTES:
        raise ValueError("frame header is too large")
    header += read_exact(sock, FRAME_HEADER_BYTES - len(header))
    opcode, total_length = struct.unpack("<HH", header)
    if total_length < FRAME_HEADER_BYTES:
        raise ValueError(f"invalid frame length: {total_length}")
    body_length = total_length - FRAME_HEADER_BYTES
    if body_length > MAX_BODY_BYTES:
        raise ValueError(f"frame body too large: {body_length}")
    return opcode, read_exact(sock, body_length)


def decode_json(body):
    if not body:
        return {}
    text = body.decode("utf-8")
    return json.loads(text) if text.strip() else {}


def decode_control(body):
    if len(body) < CONTROL_HEADER_BYTES:
        raise ValueError("control frame body is too small")
    opcode, flags, json_length = struct.unpack("<HHI", body[:CONTROL_HEADER_BYTES])
    payload = body[CONTROL_HEADER_BYTES:]
    if len(payload) != json_length:
        raise ValueError(f"control json length mismatch: header={json_length} body={len(payload)}")
    return {
        "opcode": opcode,
        "flags": flags,
        "payload": decode_json(payload),
    }


@contextmanager
def controller_connection(socket_path):
    with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as sock:
        sock.settimeout(5.0)
        sock.connect(socket_path)
        sock.sendall(encode_json_frame(REQ_HELLO, {
            J["HELLO"]["protocol"]: PROTOCOL_NAME,
            J["HELLO"]["version"]: PROTOCOL_VERSION,
            J["HELLO"]["clientName"]: "wallpaper-webui",
            J["HELLO"]["role"]: "controller",
            J["HELLO"]["features"]: ["socket-control-v1"],
        }))

        opcode, body = read_frame(sock)
        if opcode != EVT_WELCOME:
            raise RuntimeError(f"expected WELCOME, got opcode {opcode}")
        welcome = decode_json(body)
        if not isinstance(welcome, dict):
            raise ValueError("Invalid producer WELCOME")
        yield sock, welcome


class PlaylistChanged(RuntimeError):
    pass


def producer_control(socket_path, control_opcode, payload=None, *, on_applied=None):
    payload = dict(payload or {})
    request_id = int(payload.get(J["CONTROL_ENVELOPE"]["requestId"], 0) or 0)
    if request_id <= 0:
        request_id = int(time.time() * 1000) & 0xFFFFFFFFFFFFFFFF
    payload[J["CONTROL_ENVELOPE"]["requestId"]] = request_id

    with controller_connection(socket_path) as (sock, _welcome):
        sock.sendall(encode_control_frame(control_opcode, payload))
        snapshot_id = None
        if control_opcode in (CONTROL_SET_STATE, CONTROL_NEXT_WALLPAPER):
            # The producer waits for every renderer's first frame before replying.
            # Allow the three 60 s startup stages plus worker shutdown and HELLO.
            sock.settimeout(3 * 60 + 20)
            if on_applied is not None and not select.select([sock], [], [], 0.01)[0]:
                # Commands on one connection are applied in order. A snapshot
                # after the write confirms that later editors can read its
                # changes, even while the renderer is preparing its first frame.
                # The original ACK/error still belongs to this HTTP request.
                snapshot_id = request_id % 0xFFFFFFFFFFFFFFFF + 1
                sock.sendall(encode_control_frame(CONTROL_GET_STATE, {
                    J["CONTROL_ENVELOPE"]["requestId"]: snapshot_id,
                }))

        for _ in range(32):
            opcode, body = read_frame(sock)
            if opcode != EVT_CONTROL:
                continue

            control = decode_control(body)
            if control["opcode"] not in (CONTROL_STATE_SNAPSHOT, CONTROL_ACK, CONTROL_ERROR):
                continue
            response_payload = control.get("payload") or {}
            response_id = int(response_payload.get(J["CONTROL_ENVELOPE"]["requestId"], 0) or 0)
            if response_id == snapshot_id and control["opcode"] == CONTROL_STATE_SNAPSHOT:
                on_applied()
                snapshot_id = None
                continue
            if response_id not in (0, request_id):
                continue
            if control["opcode"] == CONTROL_ERROR:
                code = response_payload.get(J["CONTROL_ENVELOPE"]["code"])
                if code == ERR_CONTROL_PLAYLIST_CHANGED:
                    raise PlaylistChanged(producer_control_error_text(control))
                if code == ERR_CONTROL_INVALID and (SMART_PLAYLISTS in payload or WALLPAPER_METADATA in payload):
                    raise ValueError(producer_control_error_text(control))
                raise RuntimeError(producer_control_error_text(control))
            return control

        raise TimeoutError("producer did not return a control response")


class ScreenshotError(RuntimeError):
    def __init__(self, control):
        code = control["payload"].get(J["CONTROL_ENVELOPE"]["code"])
        if type(code) is not int:
            raise ValueError("Invalid screenshot error code")
        super().__init__(producer_control_error_text(control))
        self.status = {
            ERR_CONTROL_INVALID: 400,
            ERR_OUTPUT_REJECTED: 404,
            ERR_CONTROL_NO_FRAME: 409,
            ERR_CONTROL_SCREENSHOT_BUSY: 429,
        }.get(code, 502)


def producer_screenshot(socket_path, display_key):
    request_id = J["CONTROL_ENVELOPE"]["requestId"]
    request = {request_id: 1}
    if display_key is not None:
        request[J["SCREENSHOT"]["displayKey"]] = display_key

    with controller_connection(socket_path) as (sock, welcome):
        features = welcome.get(J["WELCOME"]["features"])
        if not isinstance(features, list) or "wallpaper-screenshot-v1" not in features:
            raise RuntimeError("The running producer does not support wallpaper screenshots")
        sock.sendall(encode_control_frame(CONTROL_GET_SCREENSHOT, request))

        # The descriptor travels with the first byte of the reply. A stream
        # socket may split the header, even for a small control message.
        header, ancillary, flags, _ = sock.recvmsg(
            FRAME_HEADER_BYTES, socket.CMSG_SPACE(struct.calcsize("i")), socket.MSG_CMSG_CLOEXEC)
        fds = [fd for level, kind, data in ancillary
               if level == socket.SOL_SOCKET and kind == socket.SCM_RIGHTS
               for fd, in struct.iter_unpack("i", data)]
        try:
            opcode, body = read_frame(sock, header)
            if opcode != EVT_CONTROL or flags & socket.MSG_CTRUNC:
                raise ValueError("Invalid screenshot response")
            control = decode_control(body)
            payload = control["payload"]
            if not isinstance(payload, dict) or payload.get(request_id) != request[request_id]:
                raise ValueError("Unexpected screenshot request ID")
            if control["opcode"] == CONTROL_ERROR:
                raise ScreenshotError(control)
            if control["opcode"] != CONTROL_SCREENSHOT or len(fds) != 1:
                raise ValueError("Expected one wallpaper PNG descriptor")
            if display_key is not None and payload.get(J["SCREENSHOT"]["displayKey"]) != display_key:
                raise ValueError("Unexpected screenshot display")
            fd = fds[0]
            if not stat.S_ISREG(os.fstat(fd).st_mode) or os.pread(fd, 8, 0) != b"\x89PNG\r\n\x1a\n":
                raise ValueError("Invalid wallpaper PNG")
            source = os.fdopen(fd, "rb", buffering=0)
            fds.clear()
            return source
        finally:
            for fd in fds:
                os.close(fd)


def response_payload(response):
    return response.get("payload") if isinstance(response, dict) else {}


def format_producer_error_payload(payload):
    if not isinstance(payload, dict):
        return "producer error"
    code = int(payload.get(J["CONTROL_ENVELOPE"]["code"], 0) or 0)
    message = payload.get(J["CONTROL_ENVELOPE"]["message"], "")
    message = message if isinstance(message, str) else str(message)
    return f"{error_name(code)}: {message}" if message else error_name(code)


def producer_control_error_text(control):
    if not isinstance(control, dict):
        return "producer control error"
    if control.get("opcode") != CONTROL_ERROR:
        return "producer control error"
    return format_producer_error_payload(response_payload(control))


def coerce_uint(value, default=0):
    try:
        parsed = int(value)
    except (TypeError, ValueError):
        return default
    return parsed if parsed > 0 else default


def global_config_from_state(state):
    return state.get("global", {}) if isinstance(state, dict) else {}


def state_outputs(state):
    outputs = state.get("outputs", []) if isinstance(state, dict) else []
    return outputs if isinstance(outputs, list) else []


def primary_display_key(state):
    global_config = global_config_from_state(state)
    configured = global_config.get("primary-display-key")
    configured = configured.strip() if isinstance(configured, str) else ""
    if configured:
        return configured

    outputs = state_outputs(state)
    for output in outputs:
        if not isinstance(output, dict):
            continue
        if output.get("primary"):
            key = output.get("displayKey")
            key = key.strip() if isinstance(key, str) else ""
            if key:
                return key

    for output in outputs:
        if isinstance(output, dict):
            key = output.get("displayKey")
            key = key.strip() if isinstance(key, str) else ""
            if key:
                return key

    return ""


def output_for_display_key(state, display_key):
    for output in state_outputs(state):
        if not isinstance(output, dict):
            continue
        output_key = output.get("displayKey")
        output_key = output_key.strip() if isinstance(output_key, str) else ""
        if output_key == display_key:
            return output
    return None


def validate_display_key(state, display_key):
    if not display_key:
        raise ValueError("Display connector key is required")
    if output_for_display_key(state, display_key) is None:
        raise ValueError("Display connector key does not match a live output")
    return display_key


def per_output_target_key(request, state):
    global_config = global_config_from_state(state)
    if global_config.get("multi-display-mode") != "independent":
        requested = request.get("displayKey") if isinstance(request, dict) else None
        requested = requested.strip() if isinstance(requested, str) else ""
        if requested:
            return validate_display_key(state, requested)
        return validate_display_key(state, primary_display_key(state))

    requested = request.get("displayKey") if isinstance(request, dict) else None
    requested = requested.strip() if isinstance(requested, str) else ""
    if requested:
        return validate_display_key(state, requested)

    selected = global_config.get("current-config-display-key")
    selected = selected.strip() if isinstance(selected, str) else ""
    if selected:
        return validate_display_key(state, selected)

    return validate_display_key(state, primary_display_key(state))


def json_object(value):
    return value if isinstance(value, dict) else {}


SAVED_PROJECTS = "saved-projects"


def per_output_projects(state):
    return json_object(global_config_from_state(state).get(PER_OUTPUT_PROJECTS))


def saved_projects(entry):
    saved = entry.get(SAVED_PROJECTS)
    return json_object(entry.get("savedProjects") if saved is None else saved)


def stored_project_entry(state, display_key, project_path):
    entry = json_object(per_output_projects(state).get(display_key))
    return json_object(saved_projects(entry).get(project_path))


def per_output_projects_remove_patch(state, display_key):
    if not display_key:
        raise ValueError("Display connector key is required for wallpaper removal")
    projects = per_output_projects(state).copy()
    projects.pop(display_key, None)
    return {PER_OUTPUT_PROJECTS: projects}


def saved_wallpaper_patch(state, display_key, project_path):
    # The snapshot belongs to this request. Copy only the dictionaries we edit
    # and let the control encoder read the remaining outputs and projects in place.
    projects = per_output_projects(state).copy()
    entry = json_object(projects.get(display_key)).copy()
    saved = saved_projects(entry).copy()
    saved[project_path] = json_object(saved.get(project_path)).copy()
    entry[SAVED_PROJECTS] = saved
    entry.pop("savedProjects", None)
    projects[display_key] = entry
    return {PER_OUTPUT_PROJECTS: projects}


def wallpaper_properties_patch(state, display_key, project_path, project_type, properties):
    patch = saved_wallpaper_patch(state, display_key, project_path)
    entry = patch[PER_OUTPUT_PROJECTS][display_key]
    project = entry[SAVED_PROJECTS][project_path]
    if project_type:
        project["project-type"] = project_type
    project["user-properties"] = json_object(properties)
    entry.pop("user-properties", None)
    entry.pop("userProperties", None)
    return patch


def validate_wallpaper_override(action, project_type, key, value):
    if action == "upscale":
        allowed = {"video": (VIDEO_UPSCALE,), "scene": (SCENE_IMAGE_UPSCALE, SCENE_VIDEO_UPSCALE)}
        if key not in allowed.get(project_type, ()):
            raise ValueError("Invalid upscaling preference")
        if value is not None and (type(value) is not int or not 0 <= value <= 41):
            raise ValueError("Upscaling must be null or an integer from 0 to 41")
        return
    if key not in (CONTENT_FIT, MUTE, VOLUME):
        raise ValueError("Invalid wallpaper playback preference")
    if value is None:
        return
    if key == MUTE and type(value) is not bool:
        raise ValueError("Mute must be null or a boolean")
    if key == CONTENT_FIT and (type(value) is not int or not 1 <= value <= 3):
        raise ValueError("Fit mode must be null or an integer from 1 to 3")
    if key == VOLUME and (type(value) is not int or not 0 <= value <= 100):
        raise ValueError("Volume must be null or an integer from 0 to 100")


def wallpaper_select_patch(state, display_key, project_path, project_type, properties, previous_edit=None):
    patch = wallpaper_properties_patch(state, display_key, project_path, project_type, properties)
    entry = patch[PER_OUTPUT_PROJECTS][display_key]
    edit = json_object(previous_edit)
    previous_path = edit.get("projectPath")
    if (edit.get("displayKey") == display_key and isinstance(previous_path, str)
            and previous_path and previous_path != project_path):
        # Preserve metadata in the same snapshot as the selection. Never let
        # an older edit replace the properties of the newly selected project.
        previous = json_object(entry[SAVED_PROJECTS].get(previous_path)).copy()
        if edit.get("projectType"):
            previous["project-type"] = edit["projectType"]
        previous["user-properties"] = json_object(edit.get("properties"))
        entry[SAVED_PROJECTS][previous_path] = previous
    entry["project-path"] = project_path
    if project_type:
        entry["project-type"] = project_type
    return patch


def wallpaper_metadata_patch(config, request):
    config_id = request.get("configId")
    if (not isinstance(config_id, str) or not config_id.startswith(("workshop:", "path:"))
            or not config_id.partition(":")[2] or "\0" in config_id):
        raise ValueError("Invalid wallpaper ID")
    if "tags" not in request and "favorite" not in request:
        raise ValueError("Missing favorite or tags")
    metadata = json_object(config.get(WALLPAPER_METADATA)).copy()
    entry = json_object(metadata.get(config_id)).copy()
    if "favorite" in request:
        if type(request["favorite"]) is not bool:
            raise ValueError("Expected a favorite flag")
        if request["favorite"]:
            entry["favorite"] = True
        else:
            entry.pop("favorite", None)
    if "tags" in request:
        tags = request["tags"]
        if not isinstance(tags, list) or not all(isinstance(tag, str) and tag.strip() and "\0" not in tag for tag in tags):
            raise ValueError("Expected a list of tags")
        if tags:
            unique = {}
            for tag in tags:
                unique.setdefault(tag.strip().lower(), tag.strip())
            entry["tags"] = list(unique.values())
        else:
            entry.pop("tags", None)
    if entry:
        metadata[config_id] = entry
    else:
        metadata.pop(config_id, None)
    return {WALLPAPER_METADATA: metadata}


def wallpaper_update_patch(action, request, state):
    if action in ("metadata", "playlists"):
        config = global_config_from_state(state)
        if action == "metadata":
            patch = wallpaper_metadata_patch(config, request)
        else:
            if not isinstance(request.get("playlists"), list):
                raise ValueError("Expected a list of smart playlists")
            if "previous" in request and request["previous"] != config.get(SMART_PLAYLISTS, []):
                raise PlaylistChanged("Playlists were changed by another controller")
            patch = {SMART_PLAYLISTS: request["playlists"]}
            if CHANGE_WALLPAPER in request:
                if type(request[CHANGE_WALLPAPER]) is not bool:
                    raise ValueError("Expected a playback flag")
                patch[CHANGE_WALLPAPER] = request[CHANGE_WALLPAPER]
            for key, low, high in ((CHANGE_WALLPAPER_MODE, 0, 2), (CHANGE_WALLPAPER_INTERVAL, 1, 1440)):
                if key in request:
                    if type(request[key]) is not int or not low <= request[key] <= high:
                        raise ValueError(f"Invalid {key}")
                    patch[key] = request[key]
        snapshot = json.dumps({**state, "global": {**config, **patch}}, ensure_ascii=False, separators=(",", ":"))
        if len(snapshot.encode("utf-8")) + CONTROL_HEADER_BYTES > MAX_BODY_BYTES:
            raise OverflowError("The playlist settings exceed the producer state limit")
        return patch
    if action == "sources":
        config = global_config_from_state(state)
        patch = wallpaper_sources_patch(config, request)
        if patch and request["operation"] == "add":
            # A list can fit SET_STATE while making the larger GET_STATE
            # reply impossible to read. Keep the controller able to remove
            # paths even after a large batch of individual videos.
            sources = patch[WALLPAPER_SOURCES]
            primary = next((s for s in sources if s["type"] == "steam"), sources[0])
            prospective = {**config, **patch, CHANGE_WALLPAPER_DIRECTORY_PATH: primary["path"]}
            snapshot = json.dumps({**state, "global": prospective}, ensure_ascii=False, separators=(",", ":"))
            if len(snapshot.encode("utf-8")) + CONTROL_HEADER_BYTES > MAX_BODY_BYTES:
                raise OverflowError("The wallpaper list exceeds the producer state limit")
        return patch
    display_key = per_output_target_key(request, state)
    if action == "remove":
        return per_output_projects_remove_patch(state, display_key)
    if action == "mute":
        muted = request.get("mute")
        if not isinstance(muted, bool):
            raise ValueError("mute must be a boolean")
        projects = per_output_projects(state).copy()
        entry = json_object(projects.get(display_key)).copy()
        entry["mute"] = muted
        entry.pop("muted", None)
        projects[display_key] = entry
        return {PER_OUTPUT_PROJECTS: projects}

    path = request.get("projectPath") or request.get("path") or ""
    if not path:
        raise ValueError("projectPath is required")
    project_type = request.get("projectType") or request.get("type") or ""
    if action in ("playback", "upscale"):
        if not isinstance(path, str) or not isinstance(project_type, str) or project_type not in PROJECT_TYPES:
            raise ValueError("Invalid wallpaper path or type")
        if "value" not in request:
            raise ValueError("Wallpaper override requires a value or null")
        key = request.get("key")
        value = request["value"]
        validate_wallpaper_override(action, project_type, key, value)
        # A wallpaper may expose its own volume or mute property. Only edit
        # the producer's setting alongside user-properties, never inside it.
        patch = saved_wallpaper_patch(state, display_key, path)
        project = patch[PER_OUTPUT_PROJECTS][display_key][SAVED_PROJECTS][path]
        if value is None:
            project.pop(key, None)
        else:
            project[key] = value
        return patch

    properties = request.get("properties")
    if action == "properties":
        return wallpaper_properties_patch(state, display_key, path, project_type, properties)

    if action != "select":
        raise ValueError("Invalid wallpaper action")
    if properties is None:
        stored = stored_project_entry(state, display_key, path)
        properties = stored.get("user-properties")
        if properties is None:
            properties = stored.get("userProperties")
        if not project_type:
            project_type = (stored.get("project-type") or stored.get("projectType")
                            or stored.get("type") or "")
    return wallpaper_select_patch(state, display_key, path, project_type, properties,
                                  request.get("previousEdit"))


def is_local_video(path):
    return path.suffix.lower() in LOCAL_VIDEO_EXTENSIONS and path.is_file()


def has_wallpaper_engine_install(steam_library_path):
    if not steam_library_path:
        return False
    return any((pathlib.Path(steam_library_path) / name / "common" / "wallpaper_engine").is_dir()
               for name in STEAM_APPS_NAMES)


def steam_apps_directory(root):
    for name in STEAM_APPS_NAMES:
        apps = root / name
        if apps.is_dir():
            return apps
    # Also accept steamapps itself and selections inside the two relevant
    # Steam trees. A separate collection may live on the same drive.
    for apps in (root, *root.parents):
        if apps.name not in STEAM_APPS_NAMES or not apps.is_dir():
            continue
        parts = tuple(part.lower() for part in root.relative_to(apps).parts)
        for layout in (("common", "wallpaper_engine"),
                       ("workshop", "content", WALLPAPER_ENGINE_WORKSHOP_APP_ID)):
            depth = min(len(parts), len(layout))
            if parts[:depth] == layout[:depth]:
                return apps
    return None


def steam_project_roots(apps):
    candidates = [
        apps / workshop / content / WALLPAPER_ENGINE_WORKSHOP_APP_ID
        for workshop in ("workshop", "Workshop") for content in ("content", "Content")
    ]
    projects = apps / "common" / "wallpaper_engine" / "projects"
    candidates.extend((projects / "defaultprojects", projects / "myprojects"))
    return [str(path.resolve()) for path in candidates if path.is_dir()]


def legacy_source(path):
    # Only the old, untyped setting needs layout inference. A folder added
    # explicitly must stay a folder even when it lives below steamapps.
    current = pathlib.Path(path)
    try:
        current = current.expanduser().resolve()
        if not current.is_dir() and current.suffix.lower() in LOCAL_VIDEO_EXTENSIONS:
            return {"type": "video", "path": str(current)}
        if not (current / "project.json").is_file():
            apps = steam_apps_directory(current)
            if apps and (has_wallpaper_engine_install(apps.parent) or steam_project_roots(apps)):
                return {"type": "steam", "path": str(apps.parent)}
    except (OSError, RuntimeError, ValueError):
        pass
    return {"type": "folder", "path": str(current)}


def normalize_library_root_path(path):
    return legacy_source(path)["path"] if path else ""


def wallpaper_sources(global_config):
    sources = global_config.get(WALLPAPER_SOURCES)
    if isinstance(sources, list):
        return sources
    path = global_config.get(CHANGE_WALLPAPER_DIRECTORY_PATH)
    return [legacy_source(path)] if path else []


def source_roots(kind, path):
    """Return None for unavailable sources, including temporarily unmounted drives."""
    try:
        root = pathlib.Path(path).expanduser()
        if not root.is_absolute() or not os.access(root, os.R_OK):
            return None
        if kind == "video":
            return [str(root)] if is_local_video(root) else None
        if not root.is_dir() or not os.access(root, os.X_OK):
            return None
        if kind == "folder":
            return [str(root)]
        if kind == "steam":
            apps = steam_apps_directory(root)
            if apps and os.access(apps, os.R_OK | os.X_OK):
                return steam_project_roots(apps)
    except (OSError, RuntimeError, ValueError):
        return None
    return None


def library_roots(sources):
    roots = []
    unavailable = []
    for index, source in enumerate(sources):
        paths = source_roots(source["type"], source["path"])
        if paths is None:
            unavailable.append(index)
        else:
            roots.extend(paths)
    return list(dict.fromkeys(roots)), unavailable


def wallpaper_engine_project_roots(library_path):
    return library_roots([legacy_source(library_path)])[0] if library_path else []


def source_key(kind, path):
    # A Steam library and its steamapps folder name the same source. Keep
    # the original path for storage, including any portal document grant.
    root = pathlib.Path(os.path.expanduser(path))
    if kind == "steam":
        root = steam_apps_directory(root) or root
    return os.path.realpath(root)


def wallpaper_sources_patch(global_config, request):
    kind = request.get("type")
    paths = request.get("paths")
    if (kind not in ("steam", "folder", "video") or not isinstance(paths, list) or not paths
            or not all(isinstance(path, str) and path for path in paths)):
        raise ValueError("Invalid wallpaper source")
    sources = wallpaper_sources(global_config)
    operation = request.get("operation")
    if operation == "remove":
        updated = [source for source in sources
                   if source["type"] != kind or source["path"] not in paths]
    elif operation == "add":
        # Validate only additions. Losing access to an older source must not
        # prevent editing another one or removing the unavailable path.
        updated = sources.copy()
        seen = {source_key(kind, source["path"]) for source in sources if source["type"] == kind}
        for path in paths:
            if source_roots(kind, path) is None:
                raise ValueError(f"Invalid {kind} source: {path}")
            key = source_key(kind, path)
            if key not in seen:
                updated.append({"type": kind, "path": path})
                seen.add(key)
    else:
        raise ValueError("Invalid wallpaper source operation")
    return {WALLPAPER_SOURCES: updated} if updated != sources else {}


def read_project_json(project_dir):
    try:
        with open(pathlib.Path(project_dir) / "project.json", "r", encoding="utf-8") as file:
            data = json.load(file)
    except (OSError, json.JSONDecodeError, UnicodeDecodeError):
        return None
    return data if isinstance(data, dict) else None


def resolve_legacy_project_type(manifest):
    entry = str(manifest.get("file") or "").strip().lower()
    if not entry:
        return None
    if entry.endswith((".json", ".pkg")):
        return "scene"
    if entry.endswith((".html", ".htm")):
        return "web"
    return None


def resolve_project_type(manifest):
    raw_type = str(manifest.get("type") or "").strip().lower()
    if raw_type in PROJECT_TYPES:
        return raw_type
    if raw_type:
        return None
    return resolve_legacy_project_type(manifest)


def resolve_entry_file(manifest, project_type):
    if isinstance(manifest.get("file"), str) and manifest["file"]:
        return manifest["file"]
    if project_type == "web":
        return "index.html"
    return None


def resolve_regular_file(project_dir, relative_path):
    if not isinstance(relative_path, str) or not relative_path:
        return None
    path = pathlib.Path(project_dir) / relative_path
    try:
        if path.is_file():
            return str(path)
    except OSError:
        return None
    return None


def resolve_preview_file(project_dir, manifest):
    candidates = [
        "preview.gif",
        manifest.get("preview"),
        "preview.jpg",
        "preview.jpeg",
        "preview.png",
        "preview.webp",
    ]
    for candidate in candidates:
        if not candidate:
            continue
        path = resolve_regular_file(project_dir, candidate)
        if path:
            return path
    return None


def normalize_project_tags(manifest):
    tags = manifest.get("tags")
    if not isinstance(tags, list):
        return []
    return [tag for tag in tags if isinstance(tag, str) and tag]


def normalize_project_content_rating(value):
    rating = value.strip() if isinstance(value, str) else ""
    return rating or PROJECT_CONTENT_RATINGS[0]


def resolve_project_config_id(project_dir, manifest):
    workshop_id = manifest.get("workshopid")
    if workshop_id is not None and str(workshop_id) != "":
        return f"workshop:{workshop_id}"
    return f"path:{project_dir}"


def normalize_scene_property_value(property_type, value, fallback=None):
    if property_type == "bool":
        if isinstance(value, bool):
            return value
        if isinstance(value, (int, float)):
            return abs(value) >= 0.0001
        if isinstance(value, str):
            lowered = value.strip().lower()
            if lowered in ("", "0", "false", "off", "no"):
                return False
            if lowered in ("1", "true", "on", "yes"):
                return True
        return bool(fallback)
    if property_type == "slider":
        if isinstance(value, (int, float)):
            return float(value)
        if isinstance(value, str):
            try:
                return float(value.strip())
            except ValueError:
                pass
        return float(fallback) if isinstance(fallback, (int, float)) else 0.0
    if property_type in SCENE_PROPERTY_STRING_TYPES:
        if isinstance(value, list):
            return " ".join(str(item) for item in value)
        if isinstance(value, str):
            return value.strip() if property_type == "color" else value
        if isinstance(value, bool):
            return "true" if value else "false"
        if isinstance(value, (int, float)):
            return str(value)
        return fallback if isinstance(fallback, str) else ""
    return value if value is not None else fallback


def normalize_scene_property_options(property_data):
    options = property_data.get("options")
    if not isinstance(options, list):
        return []
    normalized = []
    for option in options:
        if not isinstance(option, dict):
            continue
        text = option.get("label") if isinstance(option.get("label"), str) else option.get("text")
        if not isinstance(text, str):
            text = str(option.get("value", ""))
        raw_value = option.get("value", text)
        value = normalize_scene_property_value("combo", raw_value, "")
        normalized.append({
            "text": text,
            "value": value,
            "rawValue": raw_value if raw_value is not None else text,
            "condition": option.get("condition", "").strip()
            if isinstance(option.get("condition"), str) else "",
        })
    return normalized


def normalize_scene_property(name, property_data):
    if not isinstance(property_data, dict):
        return None
    property_type = str(property_data.get("type") or "").strip().lower()
    if not property_type:
        return None
    default_value = normalize_scene_property_value(property_type, property_data.get("value"), "")
    return {
        "name": name,
        "type": property_type,
        "text": property_data.get("text") if isinstance(property_data.get("text"), str) else name,
        "order": property_data.get("order") if isinstance(property_data.get("order"), (int, float)) else 0,
        "condition": property_data.get("condition", "").strip()
        if isinstance(property_data.get("condition"), str) else "",
        "mode": property_data.get("mode", "").strip().lower()
        if isinstance(property_data.get("mode"), str) else "",
        "min": property_data.get("min") if isinstance(property_data.get("min"), (int, float)) else None,
        "max": property_data.get("max") if isinstance(property_data.get("max"), (int, float)) else None,
        "step": property_data.get("step") if isinstance(property_data.get("step"), (int, float)) else None,
        "defaultValue": default_value,
        "editable": property_type in SCENE_PROPERTY_EDITABLE_TYPES,
        "storesString": property_type in SCENE_PROPERTY_STRING_TYPES,
        "options": normalize_scene_property_options(property_data),
    }


def normalize_scene_properties(manifest, project_type):
    if project_type not in ("scene", "web"):
        return []
    general = manifest.get("general")
    if not isinstance(general, dict):
        return []
    properties = general.get("properties")
    if not isinstance(properties, dict):
        return []
    result = [
        normalized
        for name, property_data in properties.items()
        if (normalized := normalize_scene_property(name, property_data)) is not None
    ]
    return sorted(result, key=lambda item: (item["order"], item["name"]))


def modified_time(path):
    try:
        return pathlib.Path(path).stat().st_mtime
    except OSError:
        return 0


def project_summary(path, manifest, project_type):
    project_path = str(path)
    title = manifest.get("title").strip() if isinstance(manifest.get("title"), str) else ""
    return {
        "path": project_path,
        "basename": path.name,
        "title": title or path.name,
        "tags": normalize_project_tags(manifest),
        "contentrating": normalize_project_content_rating(manifest.get("contentrating")),
        "workshopId": manifest.get("workshopid"),
        "type": project_type,
        "configId": resolve_project_config_id(project_path, manifest),
    }


def project_metadata(path, manifest, project_type, entry, entry_path, preview_path):
    return {
        **project_summary(path, manifest, project_type),
        "description": manifest.get("description") if isinstance(manifest.get("description"), str) else "",
        "entry": entry,
        "entryPath": entry_path,
        "preview": manifest.get("preview") if isinstance(manifest.get("preview"), str) else None,
        "previewPath": preview_path,
        "sceneProperties": normalize_scene_properties(manifest, project_type),
        "updatedTime": int(modified_time(path)),
    }


def load_project(path, *, summary=False):
    path = pathlib.Path(path)
    if not path.is_dir():
        if not is_local_video(path):
            return None
        if summary:
            return project_summary(path, {"title": path.stem}, "video")
        # The renderer accepts a regular file as the project path. Keep that
        # identity for per-display settings, even for videos in the same folder.
        preview = next((image for ext in THUMBNAIL_EXTENSIONS
                        if (image := path.with_suffix(ext)).is_file()), None)
        manifest = {"title": path.stem, "preview": preview.name if preview else None}
        return project_metadata(path, manifest, "video", path.name, str(path),
                                str(preview) if preview else None)

    manifest = read_project_json(path)
    if manifest is None:
        return None
    project_type = resolve_project_type(manifest)
    if not project_type:
        return None
    entry = resolve_entry_file(manifest, project_type)
    entry_path = resolve_regular_file(path, entry)
    if project_type == "scene" and not entry_path:
        entry_path = resolve_regular_file(path, "scene.pkg")
    if not entry_path and (entry or project_type == "scene"):
        return None

    if summary:
        return project_summary(path, manifest, project_type)
    return project_metadata(path, manifest, project_type, entry, entry_path,
                            resolve_preview_file(path, manifest))


def list_projects(library_path):
    return projects_from_roots(wallpaper_engine_project_roots(library_path))


def installed_workshop_items(sources, ids):
    # Steam may create the Workshop root only after the first subscription.
    # Look up just the requested directories and use the same manifest and
    # entry file checks as a library scan. An open link proves no subscription.
    found = set()
    for source in sources:
        if source["type"] not in ("steam", "folder"):
            continue
        for path in source_roots(source["type"], source["path"]) or []:
            root = pathlib.Path(path)
            if (root.name != WALLPAPER_ENGINE_WORKSHOP_APP_ID
                    or root.parent.name.lower() != "content"
                    or root.parent.parent.name.lower() != "workshop"):
                continue
            for item in ids:
                if item not in found and load_project(root / item):
                    found.add(item)
    return [item for item in ids if item in found]


def projects_from_roots(roots, *, summary=False):
    projects = []
    seen = set()
    for root in roots:
        root = pathlib.Path(root)
        try:
            if root.is_dir() and not (root / "project.json").is_file():
                children = list(root.iterdir())
            else:
                children = [root]
        except OSError:
            continue
        for child in children:
            # A video can also be listed by its parent folder, and a Steam
            # project by a collection. Keep the first accessible project path
            # as its settings key, resolving aliases only for comparison.
            key = os.path.realpath(child)
            if key in seen:
                continue
            project = load_project(child, summary=summary)
            if project:
                seen.add(key)
                projects.append(project)
    return sorted(projects, key=lambda item: item["path"])


def parse_query(path):
    parsed = urllib.parse.urlparse(path)
    query = urllib.parse.parse_qs(parsed.query, keep_blank_values=True)
    return parsed.path, {key: values[-1] if values else "" for key, values in query.items()}


def parse_query_bool(value, default=True):
    if value is None or value == "":
        return default
    return str(value).strip().lower() not in ("0", "false", "no", "off")


def gif_first_frame_end(source):
    """Find the end of the first image without decoding pixels or reading later frames."""
    def skip_color_table(flags):
        if flags & 0x80:
            source.read(3 * (2 << (flags & 7)))

    # Extensions and compressed image data both use length-prefixed sub-blocks.
    # Walk their boundaries instead of looking for marker bytes inside the data.
    def skip_sub_blocks():
        while length := source.read(1)[0]:
            source.read(length)

    try:
        header = source.read(13)
        if header[:6] not in (b"GIF87a", b"GIF89a"):
            return None
        skip_color_table(header[10])
        marker = source.read(1)
        while marker == b"\x21":
            source.read(1)  # Extension label
            skip_sub_blocks()
            marker = source.read(1)
        if marker != b"\x2c":
            return None
        descriptor = source.read(9)
        skip_color_table(descriptor[8])
        source.read(1)  # LZW minimum code size
        skip_sub_blocks()
        return source.tell()
    except IndexError:
        return None  # Incomplete image, let the browser handle the original file.


def validate_remote_image_url(url):
    try:
        parsed = urllib.parse.urlsplit(url)
    except ValueError as error:
        raise ValueError(f"invalid remote image URL: {error}") from error
    if parsed.scheme not in ("http", "https") or not parsed.netloc:
        raise ValueError("remote image URL must use http or https")
    return parsed


def run_chooser(title, *options):
    chooser = os.environ.get("VIVID_DIRECTORY_CHOOSER", "vivid-choose-directory")
    result = subprocess.run(
        [chooser, title, *options], capture_output=True, timeout=200,
    )
    if result.returncode:
        raise RuntimeError(result.stderr.decode("utf-8", "replace").strip() or "File chooser failed")
    return result.stdout.decode("utf-8")


def choose_scene_directory(locale):
    title = "选择场景资源目录" if locale == "zh-CN" else "Choose scene resource directory"
    return run_chooser(title) or None


def choose_wallpaper_sources(kind, locale):
    title = SOURCE_CHOOSER_TITLES[kind][1 if locale == "zh-CN" else 0]
    paths = run_chooser(title, "--videos" if kind == "video" else "--directories")
    return paths.split("\0") if paths else []


class VividWebUIHandler(BaseHTTPRequestHandler):
    server_version = "VividWebUI/0.1"
    _wallpaper_lock = threading.Lock()
    _chooser_lock = threading.Lock()
    # Reuse browser connections across a grid of previews. Keep short JSON
    # replies prompt and release each connection's worker after an idle period.
    protocol_version = "HTTP/1.1"
    disable_nagle_algorithm = True
    timeout = 10

    def handle(self):
        try:
            super().handle()
        except (BrokenPipeError, ConnectionResetError):
            # Navigation can cancel a preview or close an idle keep-alive socket.
            return

    def _send_json(self, status, payload):
        body = json.dumps(payload, separators=(",", ":")).encode("utf-8")
        self.send_response(status)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def _read_json_body(self):
        length = int(self.headers.get("Content-Length", "0") or "0")
        if length <= 0:
            return {}
        return json.loads(self.rfile.read(length).decode("utf-8"))

    def _send_file(self, target, *, cache_control=None, gif_poster=False):
        try:
            source = target.open("rb", buffering=-1 if gif_poster else 0)
        except OSError:
            self.send_error(404)
            return

        with source:
            frame_end = gif_first_frame_end(source) if gif_poster else None
            if gif_poster:
                source.seek(0)
            # The original header, palettes, transparency and first image form
            # a complete static GIF once followed by the stream trailer.
            trailer = b"\x3b" if frame_end else b""
            size = frame_end or os.fstat(source.fileno()).st_size
            content_type = mimetypes.guess_type(str(target))[0] or "application/octet-stream"
            self.send_response(200)
            self.send_header("Content-Type", content_type)
            self.send_header("Content-Length", str(size + len(trailer)))
            if cache_control:
                self.send_header("Cache-Control", cache_control)
            self.end_headers()
            if size:
                self.connection.sendfile(source, count=size)
            if trailer:
                self.wfile.write(trailer)

    def _serve_static(self, request_path):
        rel_path = request_path.lstrip("/") or "index.html"
        if rel_path.endswith("/"):
            rel_path += "index.html"

        root = pathlib.Path(self.server.web_root).resolve()
        target = (root / rel_path).resolve()
        if not str(target).startswith(str(root)) or not target.is_file():
            self.send_error(404)
            return

        self._send_file(target)

    def _serve_thumbnail(self, path, poster):
        target = pathlib.Path(path)
        if target.suffix.lower() not in THUMBNAIL_EXTENSIONS or not target.is_file():
            self.send_error(404)
            return

        self._send_file(target, cache_control="private, max-age=60",
                        gif_poster=poster and target.suffix.lower() == ".gif")

    def _serve_remote_image(self, url):
        parsed = validate_remote_image_url(url)
        origin = f"{parsed.scheme}://{parsed.netloc}/"
        request = urllib.request.Request(url, headers={
            "User-Agent": REMOTE_IMAGE_USER_AGENT,
            "Accept": "image/avif,image/webp,image/apng,image/svg+xml,image/*,*/*;q=0.8",
            "Referer": origin,
        })

        try:
            with urllib.request.urlopen(
                request,
                timeout=REMOTE_IMAGE_TIMEOUT_SECONDS,
            ) as response:
                content_length = response.headers.get("Content-Length")
                if content_length and int(content_length) > REMOTE_IMAGE_MAX_BYTES:
                    raise ValueError(f"remote image is too large: {content_length} bytes")

                data = response.read(REMOTE_IMAGE_MAX_BYTES + 1)
                if len(data) > REMOTE_IMAGE_MAX_BYTES:
                    raise ValueError(
                        f"remote image exceeded {REMOTE_IMAGE_MAX_BYTES} bytes"
                    )

                content_type = response.headers.get_content_type()
                if not content_type.startswith("image/"):
                    raise ValueError(f"remote response is not an image: {content_type}")
        except (OSError, urllib.error.HTTPError, urllib.error.URLError, ValueError) as error:
            self.send_error(502, str(error))
            return

        self.send_response(200)
        self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(len(data)))
        self.send_header("Cache-Control", "private, max-age=3600")
        self.end_headers()
        self.wfile.write(data)

    def _producer_state(self):
        control = producer_control(self.server.socket_path, CONTROL_GET_STATE)
        payload = response_payload(control)
        return control, payload

    def _loopback_request(self):
        return (self.client_address[0] == "127.0.0.1"
                and self.headers.get("Host", "").partition(":")[0] in ("127.0.0.1", "localhost"))

    def _serve_screenshot(self, raw_query):
        # Permit native clients without browser headers, and same-origin
        # downloads from this WebUI. Never let a remote page request a frame
        # by embedding the local URL as an image.
        host = self.headers.get("Host", "")
        if (not self._loopback_request()
                or self.headers.get("Origin") not in (None, f"http://{host}")
                or self.headers.get("Sec-Fetch-Site") not in (None, "none", "same-origin")):
            self._send_json(403, {"ok": False, "error": "localOnly"})
            return
        try:
            query = urllib.parse.parse_qs(raw_query, keep_blank_values=True,
                                          errors="strict", max_num_fields=1)
            key = query["displayKey"][0] if query else None
            if key is not None and (not key.strip() or "\0" in key):
                raise ValueError
        except (KeyError, ValueError):
            self._send_json(400, {"ok": False, "error": "Expected an optional nonempty displayKey"})
            return
        try:
            source = producer_screenshot(self.server.socket_path, key)
        except ScreenshotError as error:
            self._send_json(error.status, {"ok": False, "error": str(error)})
            return
        except (OSError, ValueError, RuntimeError) as error:
            self._send_json(502, {"ok": False, "error": str(error)})
            return

        with source:
            size = os.fstat(source.fileno()).st_size
            self.send_response(200)
            self.send_header("Content-Type", "image/png")
            self.send_header("Content-Disposition", 'attachment; filename="vivid-wallpaper.png"')
            self.send_header("Content-Length", str(size))
            self.send_header("Cache-Control", "private, no-store")
            self.send_header("Cross-Origin-Resource-Policy", "same-origin")
            self.send_header("X-Content-Type-Options", "nosniff")
            self.end_headers()
            self.connection.sendfile(source, count=size)

    def do_GET(self):
        parsed = urllib.parse.urlparse(self.path)
        if parsed.path == "/api/wallpaper/screenshot":
            self._serve_screenshot(parsed.query)
            return

        request_path, query = parse_query(self.path)
        if request_path == "/api/renderer-status":
            try:
                control = producer_control(self.server.socket_path, CONTROL_GET_STATE,
                                           {J["CONTROL_ENVELOPE"]["statusOnly"]: True})
                state = response_payload(control)
                status = {"ok": True, "errors": state.get("renderer-errors", []),
                          "errorTargets": state.get("renderer-error-targets", {}),
                          "upscaling": state.get("renderer-upscaling", {})}
                if "playlist" in state:
                    status["playlist"] = state["playlist"]
                self._send_json(200, status)
            except Exception as error:
                self._send_json(502, {"ok": False, "error": str(error)})
            return

        if request_path == "/api/state":
            try:
                control, state = self._producer_state()
                self._send_json(200, {"ok": True, "control": control,
                                      "sources": wallpaper_sources(global_config_from_state(state)),
                                      "environment": self.server.report_environment})
            except Exception as error:
                self._send_json(502, {"ok": False, "error": str(error)})
            return

        if request_path == "/api/projects":
            try:
                include_state = parse_query_bool(query.get("includeState"), True)
                requested_library_path = query.get("libraryPath", "")
                if include_state or not requested_library_path:
                    control, state = self._producer_state()
                else:
                    control, state = None, {}
                global_config = global_config_from_state(state)
                sources = ([legacy_source(requested_library_path)] if requested_library_path
                           else wallpaper_sources(global_config))
                roots, unavailable = library_roots(sources)
                payload = {
                    "ok": True,
                    "libraryPath": sources[0]["path"] if sources else "",
                    "sources": sources,
                    "unavailable": unavailable,
                    "roots": roots,
                    "projects": projects_from_roots(roots),
                    "timestamp": int(time.time()),
                }
                if include_state:
                    payload["state"] = state
                    payload["control"] = control
                self._send_json(200, payload)
            except Exception as error:
                self._send_json(502, {"ok": False, "error": str(error)})
            return

        if request_path == "/api/thumbnail":
            self._serve_thumbnail(query.get("path", ""), parse_query_bool(query.get("poster"), False))
            return

        if request_path == "/api/remote-image":
            try:
                self._serve_remote_image(query.get("url", ""))
            except Exception as error:
                self._send_json(502, {"ok": False, "error": str(error)})
            return

        self._serve_static(request_path)

    def _local_json_request(self):
        host = self.headers.get("Host", "")
        return (self._loopback_request()
                and self.headers.get("Origin") == f"http://{host}"
                and self.headers.get_content_type() == "application/json")

    def _workshop(self, action):
        if not self._local_json_request():
            self.close_connection = True
            self._send_json(403, {"ok": False, "error": "localOnly"})
            return
        try:
            if not 0 < int(self.headers.get("Content-Length", "0")) <= 8192:
                raise ValueError
            request = self._read_json_body()
            if not isinstance(request, dict):
                raise ValueError
            if action == "filters":
                result = {"groups": FILTER_GROUPS, "defaults": DEFAULT_FILTERS}
            elif action == "search":
                result = self.server.workshop.search(request)
            elif action == "installed":
                ids = request.get("ids")
                if not isinstance(ids, list) or not 1 <= len(ids) <= 32 or not all(map(valid_id, ids)):
                    raise ValueError
                _, state = self._producer_state()
                sources = wallpaper_sources(global_config_from_state(state))
                result = {"ids": installed_workshop_items(sources, ids)}
            else:
                self._send_json(404, {"ok": False, "error": "invalid"})
                return
            self._send_json(200, {"ok": True, **result})
        except (ValueError, RecursionError):
            self.close_connection = True
            self._send_json(400, {"ok": False, "error": "invalid"})
        except WorkshopError as error:
            self._send_json(400 if str(error) == "invalid" else 502, {"ok": False, "error": str(error)})
        except (OSError, RuntimeError):
            self._send_json(502, {"ok": False, "error": "unavailable"})

    def _choose_paths(self, *, wallpaper):
        # Opening a native dialog is only available to the local WebUI.
        if not self._local_json_request():
            self.close_connection = True
            self._send_json(403, {"ok": False, "error": "Open the chooser from the local WebUI"})
            return
        try:
            request = self._read_json_body()
            if not isinstance(request, dict):
                self._send_json(400, {"ok": False, "error": "Expected a JSON object"})
                return
            kind = request.get("type")
            if wallpaper and (not isinstance(kind, str) or kind not in SOURCE_CHOOSER_TITLES):
                self._send_json(400, {"ok": False, "error": "Unknown wallpaper source type"})
                return
            if not self._chooser_lock.acquire(blocking=False):
                self._send_json(409, {"ok": False, "error": "A file chooser is already open"})
                return
            try:
                if wallpaper:
                    result = {"paths": choose_wallpaper_sources(kind, request.get("locale"))}
                else:
                    result = {"path": choose_scene_directory(request.get("locale"))}
            finally:
                self._chooser_lock.release()
            self._send_json(200, {"ok": True, **result})
        except (OSError, ValueError, RuntimeError, subprocess.TimeoutExpired) as error:
            self._send_json(502, {"ok": False, "error": str(error)})

    def do_POST(self):
        request_path, _query = parse_query(self.path)

        if request_path.startswith("/api/workshop/"):
            self._workshop(request_path[len("/api/workshop/"):])
            return

        if request_path in ("/api/scene-assets/choose-directory", "/api/wallpaper/choose-sources"):
            self._choose_paths(wallpaper=request_path == "/api/wallpaper/choose-sources")
            return

        if request_path == "/api/config":
            try:
                payload = self._read_json_body()
                control = producer_control(self.server.socket_path, CONTROL_SET_STATE, payload)
                self._send_json(200, {"ok": True, "control": control})
            except Exception as error:
                self._send_json(502, {"ok": False, "error": str(error)})
            return

        if request_path in ("/api/wallpaper/metadata", "/api/wallpaper/playlists",
                            "/api/wallpaper/sources", "/api/wallpaper/select", "/api/wallpaper/properties",
                            "/api/wallpaper/remove", "/api/wallpaper/mute", "/api/wallpaper/playback",
                            "/api/wallpaper/upscale"):
            try:
                request = self._read_json_body()
                action = request_path.rsplit("/", 1)[1]
                if not isinstance(request, dict):
                    raise ValueError("Expected a JSON object")
                # Each patch replaces the complete source list or per-output
                # table. Protect the snapshot and its write together without
                # waiting for a slow HTTP client or an unrelated first frame.
                with ExitStack() as update:
                    update.enter_context(self._wallpaper_lock)
                    for attempt in range(2):
                        _control, state = self._producer_state()
                        patch = wallpaper_update_patch(action, request, state)
                        if not patch:
                            result = {"unchanged": True}
                            break
                        serial = json_object(state.get("playlist")).get("serial")
                        if PER_OUTPUT_PROJECTS in patch and serial is not None:
                            patch[J["CONTROL_ENVELOPE"]["ifPlaylistSerial"]] = serial
                        try:
                            control = producer_control(self.server.socket_path, CONTROL_SET_STATE, patch,
                                                       on_applied=update.close)
                        except PlaylistChanged:
                            # Only this precondition error guarantees that the
                            # entire patch was rejected before application.
                            if attempt:
                                raise
                            continue
                        result = {"control": control}
                        if action == "metadata":
                            result["metadata"] = patch[WALLPAPER_METADATA].get(request["configId"], {})
                        break
                self._send_json(200, {"ok": True, **result})
            except PlaylistChanged as error:
                self._send_json(409, {"ok": False, "error": str(error)})
            except OverflowError as error:
                self._send_json(413, {"ok": False, "error": str(error)})
            except ValueError as error:
                self._send_json(400, {"ok": False, "error": str(error)})
            except Exception as error:
                self._send_json(502, {"ok": False, "error": str(error)})
            return

        if request_path == "/api/control":
            try:
                request = self._read_json_body()
                action = request.get("action")
                opcode = int(request.get("opcode") or CONTROL_ACTIONS.get(action, CONTROL_SET_STATE))
                if opcode == CONTROL_GET_SCREENSHOT:
                    self._send_json(400, {"ok": False, "error": "Use GET /api/wallpaper/screenshot"})
                    return
                payload = request.get("payload")
                if payload is None:
                    payload = {
                        key: value
                        for key, value in request.items()
                        if key not in ("action", "opcode", "payload")
                    }
                control = producer_control(self.server.socket_path, opcode, payload)
                self._send_json(200, {"ok": True, "control": control})
            except Exception as error:
                self._send_json(502, {"ok": False, "error": str(error)})
            return

        self.send_error(404)

    def log_message(self, fmt, *args):
        return


def should_open_on_startup(socket_path):
    # The launcher starts both processes concurrently. Take one snapshot
    # before serving requests so an early library edit cannot trigger a tab.
    deadline = time.monotonic() + 10
    while True:
        try:
            control = producer_control(socket_path, CONTROL_GET_STATE)
        except (OSError, RuntimeError, ValueError) as error:
            if isinstance(error, (FileNotFoundError, ConnectionRefusedError)) and time.monotonic() < deadline:
                time.sleep(0.1)
                continue
            print(f"VividWebUI: could not check wallpaper sources: {error}", file=sys.stderr)
            return False

        state = response_payload(control)
        config = state.get("global") if isinstance(state, dict) else None
        if not isinstance(config, dict):
            return False
        # A typed list takes precedence even when empty. The legacy path
        # alone counts as a source without probing a potentially offline mount.
        return not config.get(WALLPAPER_SOURCES, config.get(CHANGE_WALLPAPER_DIRECTORY_PATH))


def open_browser(url):
    env = os.environ.copy()
    if env.get("APPDIR"):
        # AppRun and sharun select bundled interpreters and media plugins.
        # Host applications must keep working after the image is unmounted.
        env["PATH"] = env.get("HOSTPATH", env.get("PATH", os.defpath))
        for key in ("PYTHONHOME", "PYTHONNOUSERSITE", "PYTHONDONTWRITEBYTECODE",
                    "GST_PLUGIN_PATH", "GST_PLUGIN_SYSTEM_PATH", "GST_PLUGIN_SYSTEM_PATH_1_0",
                    "GST_PLUGIN_SCANNER_1_0", "GST_REGISTRY_1_0"):
            env.pop(key, None)

    # Some desktop openers wait for the browser to exit. Keep both out of
    # the HTTP loop and the process group torn down by the launcher.
    try:
        opener = ["xdg-open"] if shutil.which("xdg-open", path=env.get("PATH")) else ["gio", "open"]
        subprocess.run([*opener, url], check=True, env=env, stdin=subprocess.DEVNULL, start_new_session=True)
    except (OSError, subprocess.CalledProcessError) as error:
        print(f"VividWebUI: could not open {url} automatically: {error}", file=sys.stderr)


def main():
    parser = argparse.ArgumentParser(description="Vivid producer WebUI socket bridge")
    parser.add_argument("--host", default=os.environ.get("VIVID_WEBUI_HOST", "127.0.0.1"))
    parser.add_argument("--port", type=int, default=int(os.environ.get("VIVID_WEBUI_PORT", "8765")))
    parser.add_argument("--socket", default=default_socket_path())
    parser.add_argument("--web-root", default=str(pathlib.Path(__file__).resolve().parent))
    parser.add_argument("--open-if-no-sources", action="store_true",
                        help="Open the WebUI in the default browser if no wallpaper sources are configured")
    args = parser.parse_args()

    httpd = ThreadingHTTPServer((args.host, args.port), VividWebUIHandler)
    httpd.socket_path = args.socket
    httpd.web_root = args.web_root
    httpd.report_environment = report_environment()
    httpd.workshop = WorkshopCatalog()
    host, port = httpd.server_address
    url = f"http://{'127.0.0.1' if host == '0.0.0.0' else host}:{port}/"
    print(f"VividWebUI: {url}", flush=True)
    if args.open_if_no_sources and should_open_on_startup(args.socket):
        threading.Thread(target=open_browser, args=(url,), daemon=True).start()
    httpd.serve_forever()


if __name__ == "__main__":
    main()
