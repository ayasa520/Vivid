#pragma once

#include "vivid_client.h"

#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/Xdamage.h>
#include <X11/extensions/Xrandr.h>
#include <xcb/xcb.h>

typedef struct {
    char name[64];
    int x, y, width, height;
    int refresh_mhz;
    bool primary;
} VividX11Monitor;

typedef enum {
    VIVID_X11_AUTO,
    VIVID_X11_BELOW,
    VIVID_X11_ABOVE,
} VividX11Layer;

typedef struct VividX11App VividX11App;

typedef struct {
    Window window;
    Damage damage;
    Pixmap background;
    GLuint texture;
    int x, y, width, height;
    int depth;
    uint32_t solid;
    bool seen, dirty, refresh, visible;
} VividX11Icons;

typedef struct {
    VividClientOutput base;
    VividX11App* app;
    Window window;
    bool mapped;
    bool repaint;
    xcb_special_event_t* present_events;
    bool pace_swaps;
    uint64_t swap_pending_since;
    GLuint texture;
    GLuint framebuffer;
    int texture_w, texture_h;
} VividX11Output;

typedef struct {
    Atom type, desktop, normal, dialog;
    Atom state, sticky, below, skip_taskbar, skip_pager;
    Atom fullscreen, maximized_h, maximized_v, hidden;
    Atom clients, stacking, active_window, current_desktop, wm_desktop;
    Atom compositor, pid, bypass_compositor;
    Atom root_pixmap;
} VividX11Atoms;

struct VividX11App {
    Display* display;
    Window root;
    Window owner;
    int screen;
    XVisualInfo* visual;
    Colormap colormap;
    VividX11Atoms atoms;
    VividX11Layer layer;
    int randr_event;
    int xi_opcode;
    int damage_event;
    bool managed;
    bool layout_dirty;
    bool windows_dirty;
    bool flags_sent;
    uint32_t flags[VIVID_CLIENT_MAX_OUTPUTS];
    VividClient client;
    VividX11Output outputs[VIVID_CLIENT_MAX_OUTPUTS];
    VividX11Icons icons[VIVID_CLIENT_MAX_OUTPUTS];
};

void vivid_x11_watch_monitors(VividX11App* app);
uint32_t vivid_x11_monitors(VividX11App* app, VividX11Monitor* monitors);
bool vivid_x11_desktop_init(VividX11App* app);
void vivid_x11_configure_window(VividX11Output* output);
void vivid_x11_update_windows(VividX11App* app);
void vivid_x11_desktop_event(VividX11App* app, XEvent* event);
void vivid_x11_icons_init(VividX11App* app);
void vivid_x11_icons_track(VividX11App* app, Window window, const XWindowAttributes* attrs,
                           Pixmap background);
bool vivid_x11_icons_extract(VividX11Icons* source, uint32_t* pixels, const uint32_t* reference,
                             size_t count, bool full);
void vivid_x11_icons_dispatch(VividX11App* app);
void vivid_x11_icons_paint(VividX11Output* output);
void vivid_x11_icons_finish(VividX11App* app);
void vivid_x11_present_init(VividX11Output* output);
void vivid_x11_present_finish(VividX11Output* output);
bool vivid_x11_present_ready(VividX11Output* output, int* timeout_ms);
void vivid_x11_present_submitted(VividX11Output* output);
