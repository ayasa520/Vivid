#ifndef VIVID_WAYLAND_APP_H
#define VIVID_WAYLAND_APP_H

#include "vivid_client.h"
#include "vivid_wayland_direct.h"

#include <stdbool.h>
#include <stdint.h>
#include <wayland-client.h>

enum VividWaylandLayer {
    VIVID_WAYLAND_LAYER_BACKGROUND = 0,
    VIVID_WAYLAND_LAYER_BOTTOM = 1,
    VIVID_WAYLAND_LAYER_TOP = 2,
    VIVID_WAYLAND_LAYER_OVERLAY = 3,
};

struct zwlr_layer_shell_v1;
struct zwlr_layer_surface_v1;
struct wl_cursor;
struct wl_cursor_theme;
struct wl_pointer;
struct wl_seat;
struct wl_shm;
struct zxdg_output_manager_v1;
struct zxdg_output_v1;
struct wp_viewporter;
struct wp_viewport;
struct wp_fractional_scale_manager_v1;
struct wp_fractional_scale_v1;

typedef struct VividWaylandOutput {
    VividClientOutput base;
    struct VividWaylandApp* app;
    uint32_t registry_name;
    struct wl_output* wl_output;
    struct zxdg_output_v1* xdg_output;
    struct wl_surface* surface;
    VividWaylandView* view;
    VividWaylandPool* pool;
    struct zwlr_layer_surface_v1* layer_surface;
    struct wp_viewport* viewport;
    struct wp_fractional_scale_v1* fractional_scale;
    struct wl_egl_window* egl_window;
    bool have_geometry;
    bool have_mode;
    bool have_xdg_position;
    bool have_name;
    bool wl_done;
    bool showing_wallpaper;
    bool layer_closed;

    uint32_t pending_configure_serial;

    /*
     * Producer DMA-BUF shadow-copy is independent of compositor vsync.
     * The EGL native window can still wait for a compositor-released buffer
     * even with swap interval zero; callback scheduling cannot interrupt it.
     * swap_pending = GLES back-buffer has a new frame to post.
     * awaiting_frame = waiting for wl_surface.frame or the refresh timer.
     */
    struct wl_callback* frame_callback;
    bool swap_pending;
    bool awaiting_frame;
    bool frame_pacing_timer;
    uint32_t present_count;
    uint64_t next_swap_usec;
} VividWaylandOutput;

typedef struct VividWaylandApp {
    /* Direct import callbacks receive the address of this first member. */
    VividClient client;
    VividWaylandDirect* direct;
    struct wl_display* display;
    struct wl_registry* registry;
    struct wl_compositor* compositor;
    struct wl_shm* shm;
    struct wl_seat* seat;
    struct wl_pointer* pointer;
    struct zwlr_layer_shell_v1* layer_shell;
    struct zxdg_output_manager_v1* xdg_output_manager;
    struct wp_viewporter* viewporter;
    struct wp_fractional_scale_manager_v1* fractional_manager;

    VividWaylandOutput outputs[VIVID_CLIENT_MAX_OUTPUTS];

    uint32_t seat_registry_name;
    uint32_t seat_version;
    VividWaylandOutput* pointer_output;
    double pointer_x;
    double pointer_y;
    double pointer_axis_dx;
    double pointer_axis_dy;
    double pointer_axis_discrete_dx;
    double pointer_axis_discrete_dy;
    uint32_t pointer_axis_source;
    struct wl_cursor_theme* cursor_theme;
    struct wl_cursor* cursor;
    struct wl_surface* cursor_surface;
    int32_t cursor_theme_scale;

    enum VividWaylandLayer layer;
    bool initial_topology_ready;
} VividWaylandApp;

bool vivid_wayland_app_init(VividWaylandApp* app,
                            enum VividWaylandLayer layer);
int vivid_wayland_app_run(VividWaylandApp* app);
void vivid_wayland_app_finish(VividWaylandApp* app);

void vivid_wayland_app_request_stop(VividWaylandApp* app);

#endif
