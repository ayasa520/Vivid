#ifndef VIVID_WAYLAND_UTIL_H
#define VIVID_WAYLAND_UTIL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "vivid_client_util.h"
#define VIVID_WAYLAND_SURFACE_NAMESPACE "vivid"

enum VividWaylandCompositor {
    VIVID_WAYLAND_COMPOSITOR_UNKNOWN = 0,
    VIVID_WAYLAND_COMPOSITOR_HYPRLAND,
    VIVID_WAYLAND_COMPOSITOR_SWAY,
    VIVID_WAYLAND_COMPOSITOR_NIRI,
};

const char* vivid_wayland_compositor_name(enum VividWaylandCompositor compositor);
enum VividWaylandCompositor vivid_wayland_detect_compositor(void);
enum VividWaylandCompositor vivid_wayland_detect_compositor_from_env(
    const char* xdg_current_desktop,
    const char* hyprland_instance_signature,
    const char* swaysock,
    const char* niri_socket);
bool vivid_wayland_prefer_background_layer(enum VividWaylandCompositor compositor);

#endif
