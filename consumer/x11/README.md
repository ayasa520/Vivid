# Vivid X11 consumer

Xfce, i3, Cinnamon and MATE use the same standalone X11 consumer, including
the X11 editions of Linux Mint. No desktop extension is required. Start the
producer and run one `vivid-x11-consumer` per X screen. In a Wayland session
choose the GNOME, Plasma or layer-shell consumer for that desktop.

## Start the wallpaper

Start the producer and run `vivid-x11-consumer` as the same user in the same
session. Use the producer and consumer from the same release so web wallpapers
use the X11 backend. To run from a source checkout, use two terminals.

```sh
# Terminal 1, after building the producer
tools/vivid.sh direct-run run
```

```sh
# Terminal 2
tools/vivid.sh x11 run
```

Choose a wallpaper in the [controller](http://127.0.0.1:8765/). The consumer
waits for the first frame before showing a window. It hides the wallpaper
when the producer disconnects and reconnects automatically. You can override
the default `$XDG_RUNTIME_DIR/vivid/display-v1.sock` with the same
`VIVID_DISPLAY_SOCKET` in both processes.

For **i3**, copy the line in [i3.conf](examples/i3.conf) into
`~/.config/i3/config`. The wallpaper bypasses tiling. No floating rule is
needed. To see the wallpaper through a transparent terminal, run a compositor
such as picom or xcompmgr.

For **Xfce, Cinnamon and MATE**, add `vivid-x11-consumer` to your desktop's
startup applications or copy [the autostart entry](examples/vivid-x11-consumer.desktop)
to `~/.config/autostart/`. If the login session cannot find the executable,
use its absolute path in both `Exec` and `TryExec`. Start the producer at
login separately if desired.

## Displays, icons and input

- `vivid-x11-consumer --list-outputs` prints the active RandR monitors.
  Use the same names in the controller. The primary monitor comes first.
  One window covers each distinct rectangle, including virtual monitors.
  The consumer follows mode changes and reconnects when displays are added
  or removed. Servers without RandR 1.5 use a single window for the X screen.
- The default `--layer auto` keeps the wallpaper below applications and
  panels. It passes clicks through to the desktop and forwards desktop
  pointer motion, buttons and scrolling to interactive wallpapers. If the
  desktop captures the pointer during a drag, Vivid tracks movement over
  the original desktop and monitor until the button is released. The consumer
  reports visible, focused, maximized and fullscreen windows per monitor
  for playback rules.
- Nemo, Caja and xfdesktop keep handling icons, selection and context menus.
  If their desktop window covers the wallpaper, Vivid can composite the
  icon layer from transparency, the desktop's background pixmap or a solid
  background color. This uses X Composite, Damage and Fixes. Desktop pixels
  stay in the consumer and are excluded from producer screenshots.
- **Xfce** may draw icons and a background picture together without publishing
  the plain background. If icons are hidden, open **Desktop Settings →
  Background**, choose **None** for the image style and **Solid color** for
  the color style. Apply the setting to each affected monitor or workspace.
  Vivid leaves the desktop preferences unchanged. On an opaque background
  the edges of text can retain some of the selected color.
- Use `--layer below` to put the wallpaper behind all desktop windows.
  An opaque desktop can hide it completely. Use `--layer above` to place
  the wallpaper above desktop windows and skip icon composition. In this
  mode hidden icons can still receive clicks.

## Build and test

The consumer needs CMake 3.24 or newer, Ninja, a C11 compiler, Python 3.11+
for the protocol check, pkg-config, json-c, libdrm, EGL, GLES 2 and the
X11, Xext, Xrandr (1.5+), Xi, Xcomposite, Xdamage and Xfixes development
packages. GBM is used when available. The GPU driver must support DMA-BUF
import through EGL on X11. The producer also needs Vulkan.

```sh
tools/vivid.sh x11 build
tools/vivid.sh x11 test
tools/vivid.sh x11 release
```

The test uses `xvfb-run`, `xauth` and the Xtst development package to simulate
input on an isolated X server. It covers monitor layout, stacking, input
pass-through, missing drag and release events and playback facts without
starting a producer or requiring a GPU. To check rendering, use the two
terminals above, open an application over the wallpaper, then pause playback
and uncover the desktop. The last frame should remain visible.

The local executable is `.build/build/vivid-x11-consumer`. Release builds
link json-c statically and write `.build/dist/vivid-x11-consumer-<version>-<arch>`.
