#!/bin/sh
set -eu

# sharun starts this script with the bundled dash. Keep the launcher's process
# groups and signal handling identical to the Flatpak build.
unset LD_PRELOAD PYTHONPATH GST_PLUGIN_PATH GST_PLUGIN_PATH_1_0
export VIVID_PRODUCER_COMMAND="$APPDIR/bin/vivid-producer"
export VIVID_DIRECTORY_CHOOSER="$APPDIR/bin/vivid-choose-directory"
export VIVID_RENDERER_REGISTRY="$APPDIR/renderers"
export VIVID_WEBUI_ROOT="$APPDIR/share/vivid-producer/webui"
export WP_CUNNY_DIR="$APPDIR/share/vivid-producer/CuNNy2"
export VIVID_PYTHON="$APPDIR/bin/python3"
export PYTHONHOME="$APPDIR" PYTHONDONTWRITEBYTECODE=1 PYTHONNOUSERSITE=1

# Only load plugins built for our GStreamer. Plugin paths in the registry include
# the mount point, so never let the AppImage rewrite the desktop's registry.
export GST_PLUGIN_SYSTEM_PATH_1_0="$APPDIR/lib/gstreamer-1.0"
export GST_PLUGIN_SCANNER_1_0="$APPDIR/bin/gst-plugin-scanner"
export GST_REGISTRY_1_0="${XDG_CACHE_HOME:-$HOME/.cache}/vivid-producer/gstreamer-$APPIMAGE_ARCH.bin"
export LIBVA_DRIVERS_PATH="${LIBVA_DRIVERS_PATH:-/usr/lib/dri:/usr/lib64/dri:/usr/lib/$APPIMAGE_ARCH-linux-gnu/dri:/run/opengl-driver/lib/dri}"

exec "$APPDIR/bin/bash" "$APPDIR/bin/vivid" "$@"
