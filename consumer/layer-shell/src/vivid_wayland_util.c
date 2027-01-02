#define _GNU_SOURCE

#include "vivid_wayland_util.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

static bool
env_contains_ci(const char* haystack, const char* needle)
{
    if (!haystack || !needle || !needle[0])
        return false;
    size_t nlen = strlen(needle);
    for (const char* p = haystack; *p; p++) {
        size_t i = 0;
        while (i < nlen && p[i] &&
               tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i]))
            i++;
        if (i == nlen)
            return true;
    }
    return false;
}

const char*
vivid_wayland_compositor_name(enum VividWaylandCompositor compositor)
{
    switch (compositor) {
    case VIVID_WAYLAND_COMPOSITOR_HYPRLAND:
        return "hyprland";
    case VIVID_WAYLAND_COMPOSITOR_SWAY:
        return "sway";
    case VIVID_WAYLAND_COMPOSITOR_NIRI:
        return "niri";
    case VIVID_WAYLAND_COMPOSITOR_UNKNOWN:
    default:
        return "unknown";
    }
}

enum VividWaylandCompositor
vivid_wayland_detect_compositor_from_env(const char* xdg_current_desktop,
                                         const char* hyprland_instance_signature,
                                         const char* swaysock,
                                         const char* niri_socket)
{
    /*
     * Session sockets beat XDG_CURRENT_DESKTOP: a nested Sway under Hyprland
     * still inherits HYPRLAND_INSTANCE_SIGNATURE, but SWAYSOCK is the compositor
     * that owns WAYLAND_DISPLAY.
     */
    if (niri_socket && niri_socket[0])
        return VIVID_WAYLAND_COMPOSITOR_NIRI;
    if (swaysock && swaysock[0])
        return VIVID_WAYLAND_COMPOSITOR_SWAY;
    if (hyprland_instance_signature && hyprland_instance_signature[0])
        return VIVID_WAYLAND_COMPOSITOR_HYPRLAND;
    if (env_contains_ci(xdg_current_desktop, "niri"))
        return VIVID_WAYLAND_COMPOSITOR_NIRI;
    if (env_contains_ci(xdg_current_desktop, "hyprland"))
        return VIVID_WAYLAND_COMPOSITOR_HYPRLAND;
    if (env_contains_ci(xdg_current_desktop, "sway"))
        return VIVID_WAYLAND_COMPOSITOR_SWAY;
    return VIVID_WAYLAND_COMPOSITOR_UNKNOWN;
}

enum VividWaylandCompositor
vivid_wayland_detect_compositor(void)
{
    return vivid_wayland_detect_compositor_from_env(getenv("XDG_CURRENT_DESKTOP"),
                                                    getenv("HYPRLAND_INSTANCE_SIGNATURE"),
                                                    getenv("SWAYSOCK"),
                                                    getenv("NIRI_SOCKET"));
}

bool
vivid_wayland_prefer_background_layer(enum VividWaylandCompositor compositor)
{
    return compositor == VIVID_WAYLAND_COMPOSITOR_NIRI;
}
