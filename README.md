# Vivid

[English](README.md) | [简体中文](README.zh-CN.md)

<p align="center">
  <img src="producer/resources/io.github.ayasa520.Vivid.svg" alt="Vivid thumbnail" width="160">
</p>

Vivid is an open-source reimplementation of Wallpaper Engine for Linux.

Vivid includes built-in scene shaders and supports loading shared assets from a Steam library or [resource directory](#scene-resources).

**THIS PROJECT USES VIBE CODING.**

## Install a release

Download from [GitHub Releases](https://github.com/ayasa520/Vivid/releases). Choose one producer (AppImage or Flatpak) and one consumer for your desktop. Use `x86_64` for Intel/AMD or `aarch64` for Arm (`uname -m`).

| Component | Release asset |
| --- | --- |
| Producer and controller (AppImage) | `Vivid-<version>-<arch>.AppImage` |
| Producer and controller (Flatpak) | `io.github.ayasa520.Vivid-<version>-<arch>.flatpak` |
| GNOME Shell | `vivid-consumer-gnome-<version>-<arch>.zip` |
| KDE Plasma | `vivid-consumer-kde-<version>-<arch>.zip` |
| Hyprland, Sway, niri and other layer-shell compositors | `vivid-layer-shell-consumer-<version>-<arch>` |
| X11 sessions on Xfce, i3, or Linux Mint (Cinnamon, MATE, Xfce) | `vivid-x11-consumer-<version>-<arch>` |

Examples below use version 1.2.2 on x86_64.

### AppImage producer

```sh
chmod +x ./Vivid-1.2.2-x86_64.AppImage
./Vivid-1.2.2-x86_64.AppImage
```

Settings are stored in `~/.config/vivid-producer`, separately from Flatpak. Quit Vivid before switching between the two packages.

### Flatpak producer

```sh
flatpak install --user ./io.github.ayasa520.Vivid-1.2.2-x86_64.flatpak
flatpak run io.github.ayasa520.Vivid
```

### GNOME Shell consumer

Supports GNOME Shell 45–51.

```sh
gnome-extensions install --force ./vivid-consumer-gnome-1.2.2-x86_64.zip
gnome-extensions enable vivid-consumer-gnome@rikka.local
```

Log out and back in if the extension has not loaded.

### KDE Plasma consumer

```sh
vivid_kde_stage="$(mktemp -d)"
unzip ./vivid-consumer-kde-1.2.2-x86_64.zip -d "${vivid_kde_stage}"
kpackagetool6 --type Plasma/Wallpaper \
  --install "${vivid_kde_stage}/dev.rikka.vivid.consumer.kde"
```

Use `--upgrade` to update an existing package. Then select **Vivid** in **Desktop and Wallpaper** settings.

### Layer-shell consumer

```sh
install -Dm755 ./vivid-layer-shell-consumer-1.2.2-x86_64 \
  "${HOME}/.local/bin/vivid-layer-shell-consumer"
```

Start the producer, then run `vivid-layer-shell-consumer`. See the [layer-shell consumer guide](consumer/layer-shell/README.md) for autostart.

### X11 consumer

Start the AppImage or Flatpak producer, then install and run the matching X11 consumer on the host. No desktop extension is required.

```sh
install -Dm755 ./vivid-x11-consumer-1.2.2-x86_64 "$HOME/.local/bin/vivid-x11-consumer"
"$HOME/.local/bin/vivid-x11-consumer"
```

If Xfce desktop icons disappear, select **None** for the background image
style and **Solid color** for the background color in Desktop Settings.
See the [X11 guide](consumer/x11/README.md) for details and login startup.

## Wallpaper library

The [controller](http://127.0.0.1:8765/) opens automatically if no wallpaper sources are configured. Go to **Settings → Library & playlists → Add source**.

- **Steam library:** select a directory containing `steamapps` to discover Wallpaper Engine projects.
- **Local folder:** add a wallpaper project or a folder containing projects and videos (non-recursive).
- **Local video file:** add MP4, M4V, MOV, MKV or WebM files.

Paths can also be entered manually. Use the system file picker to grant Flatpak access to external files. Removing a source keeps the original files and wallpaper settings.

## Playlists

Click **+** on a wallpaper, right-click it and choose **Add to playlist**, or
drag it to the bottom bar. Vivid creates and saves the first list for you.
Click **Play** to start rotation. Playback continues after you close the controller.

- Click the checkmark or the **×** on a thumbnail to remove a wallpaper.
  Drag manually added thumbnails to reorder them. Click a thumbnail to apply it.
- Click the heart to mark a favorite and **Favorites** to browse your favorites.
  Right-click or use **…** to edit personal tags. Vivid stores favorites, tags
  and lists in its settings and leaves wallpaper files unchanged.
- Choose **New** to create another playlist. Click the playlist name to switch
  lists, then **Configure** to edit the name, display, desktop appearance and
  time range. Playback order and interval apply to all playlists.
- Use the arrow at the far right of the bar to show or hide thumbnails. Your
  browser remembers this choice when you add wallpapers or switch lists.

Enable **Automatically add matching wallpapers** to filter by favorites, author
tags or personal tags. For example, choose **Favorites only**, the **Landscape**
tag, **Dark** and 18:30–08:00 for an overnight selection of favorite landscapes.
Manual choices come first, followed by matching wallpapers in title order.
Each wallpaper appears once. You can restore removed matches in **Configure**.
Rotation skips hidden content ratings and unavailable items. Searches, type
filters and the Favorites view affect browsing only.

Open **Settings → Library & playlists** to enable, disable and reorder lists
under **Smart playlists**.
Each display plays the first eligible list with available wallpapers. Cloned
displays follow the primary display. New time, appearance or display rules go
above unrestricted lists. While playback is paused, Settings still highlights
the matching list. Automatic switching resumes with playback.
When no list matches, the current wallpaper stays on screen. Times use the
local clock, including the start and excluding the end.
Vivid follows the desktop portal's color preference and uses light mode when
unspecified. A manual selection starts a fresh playback interval.

## Steam Workshop

Open **Workshop** next to **Wallpaper Library** to search by keyword, item ID or link. Filter by type, age rating, resolution and genre, or sort by popularity, rating, date and subscriptions.

1. Add the Steam library containing Wallpaper Engine in **Settings → Library & playlists**.
2. Choose **Subscribe in Steam** and subscribe on the item page.
3. Once Steam downloads the wallpaper, select **Apply** in Vivid. Refresh the library if necessary.

Vivid reads public Workshop data. Steam manages subscriptions and downloads.

## Scene resources

Under **Settings → Scene Settings**, choose **Built-in** (default) or **Resource library** as the shader source. Wallpaper-provided files take priority.

Leave **Resource directory** blank to discover Wallpaper Engine assets in configured Steam libraries, then the wallpaper's Steam library. Alternatively, select a custom directory containing `materials/`, `fonts/` or `shaders/`. A custom directory replaces automatic Steam discovery. Use the system picker for Flatpak access and **Use Steam** to restore automatic discovery.

See [scene resources and compatibility checks](docs/scene-assets.md).

## Use local video wallpapers

Add videos to the [wallpaper library](#wallpaper-library) and apply them directly. A matching image (e.g. `lake.jpg` for `lake.mp4`) supplies the cover.

Vivid prefers NVDEC or VA-API when supported and falls back to available GStreamer software decoders. NVIDIA hardware decoding requires CUDA and `libnvcuvid.so.1`; rendering requires Vulkan and DMA-BUF support.

## Features

### Wallpaper transitions

In **Settings → General Settings → Wallpaper Transition**, choose crossfade, directional slide, circular reveal/close, diagonal wipe, Random or Off. The duration is adjustable from 100 to 3000 ms (default: 600 ms crossfade). Click the thumbnail to preview. The animation starts once the new wallpaper has a frame ready; cloned displays animate together.

### Download a wallpaper screenshot

Click **Choose Display → Download Screenshot**. The PNG contains only the rendered wallpaper, including transitions or the paused frame. Clone mode uses the primary display's rendered resolution.

The local HTTP endpoint is also available for scripts:

```sh
curl --fail --silent --show-error http://127.0.0.1:8765/api/wallpaper/screenshot -o vivid-wallpaper.png
```

For a specific display, add `--get --data-urlencode 'displayKey=DP-1'`. Read display keys from `control.payload.outputs[].displayKey` in `GET /api/state`. HTTP 404 indicates a disconnected display, 409 no frame, and 429 another screenshot in progress.

### Per-wallpaper settings

Click the gear on a wallpaper card to override fit mode, mute, volume and super resolution for the selected display, or edit wallpaper-provided properties. Select **Global** to restore the defaults.

### Super resolution

In **Settings → Playback**, configure super resolution separately for video wallpapers, scene video textures and scene images (all Off by default).

| Method | Controls |
| --- | --- |
| [Anime4K](https://github.com/bloc97/Anime4K/blob/master/md/GLSL_Instructions_Advanced.md) | Modes A, B, C, A+A, B+B and C+A; Fast or HQ |
| [ArtCNN](https://github.com/Artoriuz/ArtCNN) | C4F16, C4F16 DS, C4F32 |
| [CuNNy2](https://github.com/funnyplanter/CuNNy/tree/906031b/pretrained) | veryfast-NVL to 8x32-NVL |
| [CuNNy DS](https://github.com/funnyplanter/CuNNy/tree/906031b/mpv/ds) | faster-DS to 8x32-DS |
| [FSR 1](https://gpuopen.com/fidelityfx-superresolution/) | EASU or EASU + RCAS (1.0, 0.5 or 0.2 stops; lower is sharper) |
| [NIS](https://github.com/NVIDIAGameWorks/NVIDIAImageScaling) | Sharpness: 0%, 20%, 50%, 80% |

ArtCNN and CuNNy use fixed 2× reconstruction; CuNNy DS also denoises and sharpens luma. FSR 1 and NIS scale from 1× to 2× per axis. The renderer handles additional resizing and cropping.

Experimental scene image enhancement applies to recognized primary color textures on orthographic image layers. It does not affect masks, text, particles or custom shaders. Keep **Texture resolution** at **High Quality** to use static image enhancement. If a filter cannot run, Vivid preserves the original pixels and reports the reason in the wallpaper inspector.

## Report a wallpaper issue

Click **Report issue** on the wallpaper card, properties panel or error dialog. Describe the problem and reproduction steps, review the generated diagnostics, then open a GitHub issue or email draft. **Copy report** copies the details for manual submission.

## Black wallpaper after an NVIDIA driver update

Run `flatpak update` and restart Vivid. If the old kernel module is still loaded, reboot first. Compare `flatpak --gl-drivers` with the NVIDIA extension mounted by Vivid:

```sh
flatpak run --command=cat io.github.ayasa520.Vivid /.flatpak-info |
  grep '^runtime-extensions=' | tr ';' '\n' | grep 'org.freedesktop.Platform.GL.nvidia-'
```

If the matching extension is not yet available, retry the update after publication.

## Build

Producer builds go in `producer/.build`. Each consumer has its own `.build` directory. Super resolution shaders require Python 3 and `glslangValidator`/`glslang` with `-Os` support, or `glslc`.

### AppImage

Build on x86_64 or aarch64 Arch Linux with the dependencies in the [AppImage release job](.github/workflows/release.yml).

```sh
git submodule update --init --recursive
tools/vivid.sh build appimage
```

Override the version and parallel job count with `VIVID_APPIMAGE_VERSION` and `VIVID_BUILD_JOBS`.

### Flatpak

Uses GNOME SDK and Platform 51.

```sh
tools/vivid.sh flatpak prefetch
tools/vivid.sh build flatpak
tools/vivid.sh flatpak run-appdir
```

For cached offline builds, set `VIVID_FLATPAK_DISABLE_DOWNLOAD=1`. Override the version and release date with `VIVID_FLATPAK_APP_VERSION` and `VIVID_FLATPAK_RELEASE_DATE`.

### Direct Run

```sh
tools/vivid.sh build direct-run
tools/vivid.sh direct-run run
```

For a separate Release build:

```sh
release_dir="$PWD/producer/.build/direct-run-release"
VIVID_CMAKE_BUILD_TYPE=Release VIVID_DIRECT_RUN_BUILD_DIR="$release_dir" tools/vivid.sh build direct-run
VIVID_DIRECT_RUN_BUILD_DIR="$release_dir" tools/vivid.sh direct-run run
```

Optional hardware decoding dependencies: NVDEC requires `gstreamer-cuda-1.0` 1.26+ and `ffnvcodec` 12.0+; VA-API requires `gstreamer-va-1.0` 1.22+ and `libva`. At runtime, install `nvcodec` or `va` respectively. CMake reports enabled backends under `Video decoding`.

### Desktop consumers

```sh
tools/vivid.sh gnome build
tools/vivid.sh kde build
tools/vivid.sh layer-shell build
tools/vivid.sh layer-shell run
```

See [layer-shell examples](consumer/layer-shell/examples/) for compositor-specific configuration.

For Xfce, i3, Cinnamon or MATE on Xorg, start the producer and run the [X11 consumer](consumer/x11/README.md) in another terminal.

```sh
tools/vivid.sh x11 build
tools/vivid.sh x11 run
```

### Clean

```sh
tools/vivid.sh clean appimage
tools/vivid.sh clean flatpak
tools/vivid.sh clean direct-run
```

Credits:

1. [waywallen](https://github.com/waywallen)
