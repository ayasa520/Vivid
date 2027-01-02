# Vivid

[English](README.md) | [简体中文](README.zh-CN.md)

<p align="center">
  <img src="producer/resources/io.github.ayasa520.Vivid.svg" alt="Vivid thumbnail" width="160">
</p>

Vivid is an open-source reimplementation of Wallpaper Engine for Linux.

Vivid includes a shader implementation for scene wallpapers. For other shared
resources, select a Steam library or a [resource directory](#scene-resources).

**THIS PROJECT USES VIBE CODING.**

## Install a release

Download files from the [GitHub Releases](https://github.com/ayasa520/Vivid/releases)
page. Use the assets attached to a release, not the artifact ZIPs from the
Actions page. Release assets are already unpacked into installable files.

Choose `x86_64` for 64-bit Intel/AMD systems or `aarch64` for 64-bit Arm
systems. `uname -m` prints the architecture of the current system. Choose one
producer (AppImage or Flatpak) and one consumer matching the desktop.

| Desktop | Release asset |
| --- | --- |
| Producer and controller (AppImage) | `Vivid-<version>-<arch>.AppImage` |
| Producer and controller (Flatpak) | `io.github.ayasa520.Vivid-<version>-<arch>.flatpak` |
| GNOME Shell | `vivid-consumer-gnome-<version>-<arch>.zip` |
| KDE Plasma | `vivid-consumer-kde-<version>-<arch>.zip` |
| Hyprland, Sway, niri, and other layer-shell compositors | `vivid-layer-shell-consumer-<version>-<arch>` |
| X11 sessions on Xfce, i3, or Linux Mint (Cinnamon, MATE, Xfce) | `vivid-x11-consumer-<version>-<arch>` |

The commands below use the `1.0.6` x86_64 assets as examples. Run them from the
directory containing the downloaded files.

### AppImage producer

Quit any running Vivid producer first, as both packages use the same display
socket and WebUI port. Make the downloaded file executable and run it.

```sh
chmod +x ./Vivid-1.0.6-x86_64.AppImage
./Vivid-1.0.6-x86_64.AppImage
```

The AppImage uses the host GPU drivers and stores settings in
`~/.config/vivid-producer` by default, separately from Flatpak.

For MP4 files and videos embedded in scenes, Vivid prefers a compatible
NVDEC or VA-API decoder on the selected GPU. NVIDIA hardware decoding needs
CUDA and `libnvcuvid.so.1`. If the stream or device is unsupported, Vivid
tries a software decoder, including on Jetson systems with only V4L2 decoding.
Rendering still requires Vulkan and DMA-BUF support.

### Wallpaper transitions

In **Settings → General Settings → Wallpaper Transition**, choose a crossfade,
a slide in any of four directions, a circular reveal, a circular close or a
diagonal wipe. **Random** picks a new effect on each switch. **Off** switches
directly. The default is a 600 ms crossfade. Set **Transition Duration** from
100 to 3000 ms. Click the thumbnail to replay a sample without changing the
desktop wallpaper.

The animation starts when the new wallpaper has a frame ready. Cloned displays
share the same animation. In independent mode, only displays whose wallpaper
changes animate.

### Download a wallpaper screenshot

Open **Choose Display**, select a display and click **Download Screenshot**.
The PNG contains the current wallpaper frame, including any transition in
progress. Windows, panels and the pointer are excluded. Pausing playback
keeps the last frame available. In clone mode all displays share the
primary display's rendered resolution.

With Vivid and the local controller running, a script can download the
primary display's frame over HTTP.

```sh
curl --fail --silent --show-error http://127.0.0.1:8765/api/wallpaper/screenshot -o vivid-wallpaper.png
```

For a specific display, pass `--get --data-urlencode 'displayKey=DP-1'`
to curl. Use the actual key from `control.payload.outputs[].displayKey`
in `GET /api/state`. The endpoint accepts local requests only. HTTP 404
means the display is disconnected, 409 means no frame is ready yet, and
429 means another screenshot is in progress.

### Per-wallpaper settings

Click the gear on a wallpaper card to open two sections, both collapsed by default.
**Playback and display** lets you set fit mode, mute, volume and supported super
resolution options for this wallpaper on the selected display. Each setting
follows the global default until you change it. Choose **Global** to restore
that link. For volume, drag the slider to set a level or check **Global** to
follow the global volume again. **Wallpaper properties** contains the controls
provided by the wallpaper author.

### Super resolution

Choose a method separately for each source in **Settings → Playback**. Video
wallpapers, scene video textures and scene images all default to **Off**.
The controls below each menu change with the method. In the wallpaper inspector
you can override any of these settings for the selected display or choose
**Global** to follow the default again.

| Method | Controls |
| --- | --- |
| [Anime4K](https://github.com/bloc97/Anime4K/blob/master/md/GLSL_Instructions_Advanced.md) | Mode A, Mode B, Mode C, Mode A+A, Mode B+B or Mode C+A. Each has Fast and HQ variants. |
| [ArtCNN](https://github.com/Artoriuz/ArtCNN) | C4F16, C4F16 DS or C4F32. |
| [CuNNy2](https://github.com/funnyplanter/CuNNy/tree/906031b/pretrained) | veryfast-NVL, faster-NVL, fast-NVL, 3x12-NVL, 4x12-NVL, 4x16-NVL, 4x24-NVL, 4x32-NVL or 8x32-NVL. |
| [CuNNy DS](https://github.com/funnyplanter/CuNNy/tree/906031b/mpv/ds) | faster-DS, fast-DS, 2x12-DS, 3x12-DS, 4x12-DS, 4x16-DS, 4x24-DS, 4x32-DS or 8x32-DS. |
| [FSR 1](https://gpuopen.com/fidelityfx-superresolution/) | EASU or EASU + RCAS. Lower RCAS values sharpen more strongly (1.0, 0.5 or 0.2 stops). |
| [NIS](https://github.com/NVIDIAGameWorks/NVIDIAImageScaling) | Sharpness of 0%, 20%, 50% or 80%. |

Anime4K follows the upstream Fast and HQ shader sequences and their scaling
conditions. ArtCNN, CuNNy2 and CuNNy DS reconstruct at 2×. The DS models
denoise and sharpen luma during reconstruction. FSR 1 and NIS process each
axis from 1× to 2×. The renderer handles any remaining resize and crop.

Video wallpapers feed native frames to the selected filter. For fixed 2×
models, Vivid uses Lanczos2 to reduce the reconstructed crop when both display
dimensions fall between the original crop size and 2×. An exact match needs
no further scaling. The fit mode still controls cropping and letterboxing.

Scene video textures and images are sampled at the size of the drawn layer.
Built-in color materials use Lanczos2 for small reductions and prefer mipmaps
for larger ones. A video needs a new reconstruction only when a new frame
arrives. Static layers can reuse the result after Vivid releases the temporary
GPU buffers.

The wallpaper inspector reports image and video processing separately. Vivid
reuses GPU memory across horizontal bands and retries with narrower bands if
scratch allocation fails. If the selected model cannot run, Vivid keeps the
original pixels and displays the reason in the inspector.

Scene image enhancement targets recognized primary color textures on orthographic
image layers. For padded textures, only the visible area is processed.
Masks, text, particles and custom shaders keep their
normal rendering paths. Reduced texture resolution disables static image enhancement.
Choose High Quality under Texture resolution to keep it enabled.

### Flatpak producer

Install the Flatpak bundle for the current user, then start Vivid from the
application launcher or the command line:

```sh
flatpak install --user ./io.github.ayasa520.Vivid-1.0.6-x86_64.flatpak
flatpak run io.github.ayasa520.Vivid
```

### GNOME Shell consumer

The release ZIP is ready for `gnome-extensions` and supports GNOME Shell 45
through 51:

```sh
gnome-extensions install --force ./vivid-consumer-gnome-1.0.6-x86_64.zip
gnome-extensions enable vivid-consumer-gnome@rikka.local
```

Log out and back in if GNOME Shell has not loaded the newly installed
extension.

### KDE Plasma consumer

Extract the package, install it with KPackage, then select **Vivid** in
**Desktop and Wallpaper** settings:

```sh
vivid_kde_stage="$(mktemp -d)"
unzip ./vivid-consumer-kde-1.0.6-x86_64.zip -d "${vivid_kde_stage}"
kpackagetool6 --type Plasma/Wallpaper \
  --install "${vivid_kde_stage}/dev.rikka.vivid.consumer.kde"
```

Use `--upgrade` instead of `--install` when updating an existing KDE package.

### Layer-shell consumer

Install the executable in the user-local binary directory:

```sh
install -Dm755 ./vivid-layer-shell-consumer-1.0.6-x86_64 \
  "${HOME}/.local/bin/vivid-layer-shell-consumer"
```

Start the producer first, then run `vivid-layer-shell-consumer`. See the
[layer-shell consumer guide](consumer/layer-shell/README.md) for compositor
autostart configuration.

### X11 consumer

For an X11 session, download the X11 executable and the producer from the same
release. Start the producer, then run the following in the download directory.

```sh
install -Dm755 ./vivid-x11-consumer-*-"$(uname -m)" "$HOME/.local/bin/vivid-x11-consumer"
"$HOME/.local/bin/vivid-x11-consumer"
```

If Xfce desktop icons disappear, select **None** for the background image
style and **Solid color** for the background color in Desktop Settings.
See the [X11 guide](consumer/x11/README.md) for details and login startup.

## Wallpaper library

When you start the producer with no wallpaper sources configured, Vivid opens
the controller in your default browser. If any source is configured, even an
offline one, you can [open the controller manually](http://127.0.0.1:8765/).

Open **Settings → Library & playlists** and choose **Add source**. The list
shows sources in the order you added them.

- **Steam library** opens a folder picker for Steam libraries. Choose the folder
  containing `steamapps`. Vivid finds Workshop, default and custom Wallpaper
  Engine projects there.
- **Local folder** lists a local wallpaper project or the projects and videos
  directly inside a folder.
- **Local video file** selects individual MP4, M4V, MOV, MKV or WebM files.

Select several items at once in the system picker, or choose **Enter path
manually** from the **Add source** menu. Select a source type and enter an
absolute path or a path starting with `~/`. Use the system picker to grant Flatpak
access. Changes are saved immediately. Browse combines the sources and
lists each project path once. The × next to a path removes it from the
library and keeps the files and wallpaper settings.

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

Choose **Workshop** next to **Wallpaper Library**. Enter a keyword, item ID or
Steam Workshop link and press Enter. By default, public listings show scene,
video and web wallpapers rated Everyone. Select a card to preview it and check its size.

Use **Filter** to narrow results by type, age rating, resolution and genre.
Select **Only** beside a choice to isolate it, then check other choices to
include them. Wallpapers must match every selected feature, such as Approved
and Audio responsive. Choose a popularity period or sort by rating, publication
date, last update or subscriptions. The filters apply across pages. An item ID
or link opens an exact search without changing your filters.

1. Add the Steam library containing Wallpaper Engine in **Settings → Library & playlists**.
2. Choose **Subscribe in Steam**, allow the browser to open Steam, then click
   **Subscribe** on the item page in the client. If you're already signed in to Steam,
   you can usually skip browser sign-in. Use **Open in browser** if your system
   has no handler for `steam://` links.
3. Steam handles the download. Once you open an item link in Vivid, Vivid checks
   your configured libraries and refreshes the list when the wallpaper appears.
   Choose **Apply** to use it. For long downloads, use the toolbar's refresh
   button to rescan manually.

Vivid reads public Workshop data and local wallpaper files. Manage subscriptions
and check download progress in Steam.

## Scene resources

In **Settings → Scene Settings**, set **Shader source** to **Built-in**
(the default) or **Resource library**. Files supplied by the wallpaper take
priority. Textures, fonts, materials, effects, models and particles come
from the wallpaper or one external directory.

Leave **Resource directory** blank to discover Wallpaper Engine's assets
in the Steam libraries listed under **Wallpaper Library**, in order, then
in the wallpaper's own Steam location. Click **Choose directory** to select a
folder containing subfolders like `materials/`, `fonts/` or `shaders/`. The
selection takes effect immediately. In Flatpak the system picker can grant
access to a folder outside the sandbox. You can also enter a readable
absolute path and click **Apply directory**. Click **Use Steam** to return
to automatic discovery. The settings page shows the resolved path.

If loading fails, the controller displays a dialog with the diagnostic.
See [scene resources and compatibility checks](docs/scene-assets.md).

## Report a wallpaper issue

Hover over a wallpaper card and click the **Report issue** icon in the upper
left. This leaves the current wallpaper running. You can also choose **Report
issue** in the wallpaper properties panel or a wallpaper error dialog.

Describe what happened and how to reproduce it. Review the Workshop link if
available, Vivid version, system, GPU, display settings and relevant errors.
You can edit or remove these details. Choose **Draft email** to open your
email client or **New GitHub issue** to open a public issue draft for Vivid.
Send or submit it there. If the report is too long for a link or you have
no email client configured, use **Copy report** to copy the body.

## Use local video wallpapers

After adding a video or folder to the [wallpaper library](#wallpaper-library),
return to Browse and select a video. Vivid plays the file
in place, so you can keep it on a Linux drive without mounting a Steam library.
Only files directly inside the selected folder are listed. A matching image such
as `lake.jpg` supplies the cover for `lake.mp4`.

Playback requires a GStreamer decoder that supports the video's codec and
profile. If hardware decoding is unavailable, Vivid tries a software decoder
such as one from `gst-libav`.

## Black wallpaper after an NVIDIA driver update

If Vivid reports that Flatpak did not mount the matching NVIDIA extension, run
`flatpak update` on the host, then quit and restart Vivid. If the old kernel
module is still running after a system upgrade, reboot before checking the extension.

Run `flatpak --gl-drivers` to see the detected driver version. Compare it with
the NVIDIA extension mounted when Vivid starts.

```sh
flatpak run --command=cat io.github.ayasa520.Vivid /.flatpak-info |
  grep '^runtime-extensions=' | tr ';' '\n' | grep 'org.freedesktop.Platform.GL.nvidia-'
```

If the matching extension is still unavailable from your Flatpak remote, retry
the update after publication. Vivid leaves driver and extension management to the host.

## Build

Producer build artifacts are written under `producer/.build`. Building the
upscale shaders requires Python 3 and a shader compiler. The build uses
`glslangValidator` or `glslang` with `-Os` support and falls back to `glslc`.

### AppImage

Build natively on x86_64 or aarch64 Arch Linux with the dependencies in the
[AppImage release job](.github/workflows/release.yml).

```sh
git submodule update --init --recursive
tools/vivid.sh build appimage
```

The default output is `producer/.build/appimage/Vivid-1.0.0-<arch>.AppImage`.
Set `VIVID_APPIMAGE_VERSION` and `VIVID_BUILD_JOBS` to override the version
and parallel job count. The build downloads CEF, AnyLinux sharun, appimagetool
and DwarFS. When the distribution omits the GStreamer `nvcodec` plugin, the
build compiles it from the matching upstream release.

### Flatpak

The Flatpak build uses `org.gnome.Sdk//51` and targets `org.gnome.Platform//51`.

```sh
tools/vivid.sh flatpak prefetch
tools/vivid.sh build flatpak
tools/vivid.sh flatpak run-appdir
```

`tools/vivid.sh flatpak prefetch` downloads and pins the Flatpak sources first.
After that, an offline/cached build can be run with:

```sh
VIVID_FLATPAK_DISABLE_DOWNLOAD=1 tools/vivid.sh build flatpak
```

The Flatpak manifest is rendered from
`producer/packaging/flatpak/io.github.ayasa520.Vivid.yml` into
`producer/.build/flatpak-manifest`. The bundle is written to
`producer/.build/io.github.ayasa520.Vivid-1.0.0-<arch>.flatpak` by default.

Set the Flatpak software version with:

```sh
VIVID_FLATPAK_APP_VERSION=1.0.0 \
VIVID_FLATPAK_RELEASE_DATE=2026-06-18 \
  tools/vivid.sh build flatpak
```

Useful cache locations:

- `producer/.build/flatpak-builder-state`
- `producer/.build/flatpak-builder-state/ccache`
- `producer/.build/flatpak-native-cache/native-build`
- `producer/.build/flatpak-repo/vivid-producer`

### Direct Run

```sh
tools/vivid.sh build direct-run
tools/vivid.sh direct-run run
```

The default Debug build uses `producer/.build/direct-run`. To keep a separate
native Release build, use the same output directory for both commands.

```sh
release_dir="$PWD/producer/.build/direct-run-release"
VIVID_CMAKE_BUILD_TYPE=Release VIVID_DIRECT_RUN_BUILD_DIR="$release_dir" tools/vivid.sh build direct-run
VIVID_DIRECT_RUN_BUILD_DIR="$release_dir" tools/vivid.sh direct-run run
```

The video and scene builds detect hardware decoders independently of the
software path. NVDEC needs `gstreamer-cuda-1.0` 1.26+ and `ffnvcodec` 12.0+
at build time. VA-API needs `gstreamer-va-1.0` 1.22+ and `libva`. CMake lists
the enabled backends under `Video decoding`. At runtime, install the matching
GStreamer plugins (`nvcodec` or `va`) for hardware decoding.

### Desktop consumers

GNOME Shell and KDE Plasma have dedicated plugins:

```sh
tools/vivid.sh gnome build
tools/vivid.sh kde build
```

Other Wayland compositors that speak `zwlr_layer_shell_v1` (Sway, Hyprland, labwc, river, wayfire, niri, …) use the catch-all client:

```sh
tools/vivid.sh layer-shell build
tools/vivid.sh layer-shell run
```

See `consumer/layer-shell/README.md` and `consumer/layer-shell/examples/` for Hyprland Lua autostart / `hl.layer_rule`, Sway `exec`, and niri autostart. GNOME still needs the Shell extension; Mutter does not implement layer-shell.

Use the [X11 consumer](consumer/x11/README.md) for Xfce, i3, Cinnamon or MATE
on Xorg. In a second terminal with the producer running, run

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
