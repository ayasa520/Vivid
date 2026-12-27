"""Assemble Vivid's multi-process runtime for AnyLinux sharun."""

import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import sysconfig
import tempfile


PRODUCER = Path(__file__).resolve().parents[3] / "producer"
GST_PLUGINS = """
    coreelements app gio isomp4 matroska videoparsersbad jpegformat nvcodec va
    libav vpx aom jpeg
    playback typefindfunctions audioparsers audioconvert audioresample volume
    autodetect pulseaudio alsa faad mpg123 opus vorbis flac
""".split()


def copy_dependencies(inputs, registry, lib):
    # ldd includes the loader and transitive dependencies. Keep the requested
    # SONAME so a symlink on the builder never points outside the image.
    result = subprocess.check_output(
        ["ldd", *inputs], text=True, env={**os.environ, "LC_ALL": "C"}
    )
    for line in result.splitlines():
        if "=> not found" in line:
            sys.exit(f"Unresolved AppImage dependency: {line.strip()}")
        name, _, target = line.strip().partition(" => ")
        path = Path((target or name).split(" (0x")[0])
        if not path.is_absolute() or line.endswith(":") or path.is_relative_to(registry):
            continue
        destination = lib / (Path(name).name if target else path.name)
        if not destination.exists():
            shutil.copy(path, destination)


def assemble(app, stage, tools, arch, app_id, nvcodec):
    registry = stage / "lib/vivid-renderers"
    lib = app / "lib"
    payload = app / ".bin"
    web = app / "renderers/web"
    for directory in (app / "bin", payload, lib / "gstreamer-1.0"):
        directory.mkdir(parents=True)

    subprocess.run(["tar", "-xf", tools / f"anylinux-{arch}.tar", "-C", app,
                    "sharun", "dash", "dash-COPYING"], check=True)
    launcher = app / "sharun"
    os.link(launcher, app / "AppRun")
    shutil.copy(PRODUCER / "packaging/appimage/AppRun.sh", app)
    shutil.copy(stage / "bin/vivid", app / "bin")
    shutil.copytree(stage / "share", app / "share")
    shutil.copy(stage / f"share/applications/{app_id}.desktop", app)
    shutil.copy(stage / f"share/icons/hicolor/scalable/apps/{app_id}.svg", app)
    (app / ".DirIcon").symlink_to(f"{app_id}.svg")

    gst = Path("/usr/lib/gstreamer-1.0")
    programs = [stage / "bin/vivid-producer", stage / "bin/vivid-choose-directory", gst / "gst-plugin-scanner"]
    programs.extend(Path("/usr/bin") / name for name in ("bash", "setsid", "sleep", "python3"))
    for program in programs:
        shutil.copy(program, payload)
        os.link(launcher, app / "bin" / program.name)

    # The registry resolves symlinks and requires each worker to live under
    # its own root. Hardlink sharun at the exact paths in the shipped manifests.
    for kind in ("scene", "video", "web"):
        manifest = registry / f"vivid-{kind}.renderer.json"
        executable = json.loads(manifest.read_text())["executable"]
        worker = registry / executable
        entry = app / "renderers" / executable
        entry.parent.mkdir(parents=True)
        shutil.copy(manifest, app / "renderers")
        os.link(launcher, entry)
        shutil.copy(worker, payload)
        programs.append(worker)

    shutil.copy(registry / "scene/libdxcompiler.so", lib)
    # CEF resolves resources and the helper relative to the web worker.
    # Keep both launchers next to the assets, with both payloads in .bin.
    helper = registry / "web/vivid-web-helper"
    shutil.copy(helper, payload)
    os.link(launcher, web / helper.name)
    shutil.copytree(registry / "web", web, dirs_exist_ok=True, ignore=shutil.ignore_patterns(
        "vivid-web-renderer", "vivid-web-helper", "libcef.so",
    ))
    subprocess.run(["strip", "--strip-debug", "-o", web / "libcef.so",
                    registry / "web/libcef.so"], check=True)
    programs.extend([helper, *web.glob("*.so*")])

    stdlib = Path(sysconfig.get_path("stdlib"))
    shutil.copytree(stdlib, lib / stdlib.name, ignore=shutil.ignore_patterns(
        "site-packages", "dist-packages", "__pycache__", "test", "tests",
        "ensurepip", "idlelib", "tkinter", "_tkinter.*", "*_test*.so",
    ))
    programs.extend((lib / stdlib.name / "lib-dynload").glob("*.so"))

    # dlopen users are invisible to ldd. Bundle GStreamer plugins and NSS
    # modules explicitly, leaving Vulkan ICDs, CUDA and VA drivers on the host.
    for plugin in GST_PLUGINS:
        source = nvcodec if plugin == "nvcodec" else gst / f"libgst{plugin}.so"
        shutil.copy(source, lib / gst.name)
        programs.append(source)
    for name in ("libsoftokn3.so", "libfreeblpriv3.so", "libnssckbi.so", "libpulse.so.0"):
        source = Path("/usr/lib") / name
        shutil.copy(source, lib)
        programs.append(source)
    copy_dependencies(programs, registry, lib)
    # GBM must match the host's Mesa backend layout. Keep the bundled loader
    # as a fallback for systems without libgbm. sharun reads .env at each
    # exec, preserving the daemon's GBM preload for CEF child processes.
    (lib / "fallback").mkdir()
    (lib / "libgbm.so.1").rename(lib / "fallback/libgbm.so.1")
    (app / ".env").write_text(
        "SHARUN_ALLOW_LD_PRELOAD=1\n"
        "SHARUN_FALLBACK_LIBRARY_PATH=${SHARUN_DIR}/lib/fallback\n"
    )
    # Chromium locates ICU and ANGLE beside the loader's path for libcef.
    # Search the original CEF directory after the common Vulkan loader.
    (lib / "lib.path").write_text("+\n+/gstreamer-1.0\n+/../renderers/web\n")
    licenses = app / "share/licenses/vivid"
    licenses.mkdir(parents=True)
    shutil.copy(PRODUCER.parent / "LICENSE", licenses)
    for name in ("LICENSE.txt", "CREDITS.html"):
        shutil.copy(Path(os.environ["VIVID_FLATPAK_CEF_ROOT"]) / name, licenses)


def main():
    build = Path(sys.argv[1]).resolve()
    arch, app_id, nvcodec = sys.argv[2:]
    tools = build / "tools"
    version = os.environ["VIVID_FLATPAK_APP_VERSION"]
    name = f"Vivid-{version}-{arch}.AppImage"
    with tempfile.TemporaryDirectory(dir=build) as directory:
        app = Path(directory) / "AppDir"
        assemble(app, build / "stage", tools, arch, app_id, Path(nvcodec))
        subprocess.run([
            tools / "appimagetool", "--mkdwarfs", tools / "mkdwarfs",
            "--dwarfs-comp", "zstd:level=15 -S24 -B2", "--name", name, "--output", directory, app,
        ], check=True, env={**os.environ, "VERSION": version})
        (Path(directory) / name).replace(build / name)
    print(f"AppImage: {build / name}")


if __name__ == "__main__":
    main()
