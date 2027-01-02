#define _GNU_SOURCE

#include "vivid_wayland_app.h"

#include "vivid_wayland_input.h"
#include "vivid_client_log.h"
#include "vivid_gbm.h"
#include "vivid_wayland_drm_fourcc.h"
#include "vivid_wayland_util.h"

#include <EGL/egl.h>
#include <GLES2/gl2.h>
#include <errno.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <wayland-egl.h>

#include "fractional-scale-v1-protocol.h"
#include "viewporter-protocol.h"
#include "wlr-layer-shell-unstable-v1-protocol.h"
#include "xdg-output-unstable-v1-protocol.h"

static VividWaylandApp* g_app_for_signal;

static void renumber_outputs(VividWaylandApp* app);

static void
on_signal(int signo)
{
    (void)signo;
    if (g_app_for_signal)
        g_app_for_signal->client.running = false;
}

static void
vivid_wayland_output_destroy_layer(VividWaylandOutput* output)
{
    if (!output)
        return;
    if (output->app)
        vivid_wayland_input_output_destroying(output->app, output);
    vivid_client_output_retire_generation(&output->base, "layer-destroy");
#ifdef VIVID_HAVE_WAYLAND_DIRECT
    vivid_wayland_view_clear(&output->view);
#endif
    if (output->frame_callback) {
        wl_callback_destroy(output->frame_callback);
        output->frame_callback = NULL;
    }
    output->swap_pending = false;
    output->awaiting_frame = false;
    if (output->base.egl_surface != EGL_NO_SURFACE && output->app) {
        eglMakeCurrent(output->app->client.egl.display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        eglDestroySurface(output->app->client.egl.display, output->base.egl_surface);
        output->base.egl_surface = EGL_NO_SURFACE;
    }
    if (output->egl_window) {
        wl_egl_window_destroy(output->egl_window);
        output->egl_window = NULL;
    }
    if (output->viewport) {
        wp_viewport_destroy(output->viewport);
        output->viewport = NULL;
    }
    if (output->fractional_scale) {
        wp_fractional_scale_v1_destroy(output->fractional_scale);
        output->fractional_scale = NULL;
    }
    if (output->layer_surface) {
        zwlr_layer_surface_v1_destroy(output->layer_surface);
        output->layer_surface = NULL;
    }
    if (output->surface) {
        wl_surface_destroy(output->surface);
        output->surface = NULL;
    }
    output->base.configured = false;
}

static void
apply_surface_scale(VividWaylandOutput* output)
{
    if (!output->surface)
        return;
    int32_t buffer_w = 0, buffer_h = 0;
    vivid_client_output_buffer_size(&output->base, &buffer_w, &buffer_h);
    int32_t logical_w = output->base.configured_w > 0 ? output->base.configured_w : output->base.logical_w;
    int32_t logical_h = output->base.configured_h > 0 ? output->base.configured_h : output->base.logical_h;
    if (logical_w <= 0)
        logical_w = buffer_w;
    if (logical_h <= 0)
        logical_h = buffer_h;

    if (output->viewport) {
        wp_viewport_set_destination(output->viewport, logical_w, logical_h);
        wl_surface_set_buffer_scale(output->surface, 1);
    } else {
        int32_t scale = output->base.scale_int > 0 ? output->base.scale_int : 1;
        wl_surface_set_buffer_scale(output->surface, scale);
    }
}

static void
vivid_wayland_output_ensure_egl(VividWaylandOutput* output)
{
    if (!output || !output->surface || !output->base.configured || !output->app)
        return;
    int32_t buffer_w = 0, buffer_h = 0;
    vivid_client_output_buffer_size(&output->base, &buffer_w, &buffer_h);
    if (!output->egl_window) {
        output->egl_window = wl_egl_window_create(output->surface, buffer_w, buffer_h);
        if (!output->egl_window) {
            vivid_client_error("wl_egl_window_create failed for %s", output->base.name);
            return;
        }
    } else {
        wl_egl_window_resize(output->egl_window, buffer_w, buffer_h, 0, 0);
    }

    /*
     * A layer configure can be dispatched while EGL initialization is still in
     * progress (notably with wl_output v1). In that ordering the native window
     * already exists but the first EGLSurface creation cannot succeed. Keep the
     * two lifecycles independent so every later ensure call retries the missing
     * EGLSurface instead of treating the native window as proof of success.
     */
    if (output->base.egl_surface == EGL_NO_SURFACE) {
        output->base.egl_surface =
            vivid_client_egl_create_window_surface(&output->app->client.egl, output->egl_window,
                                                   (EGLNativeWindowType)output->egl_window);
        if (output->base.egl_surface == EGL_NO_SURFACE) {
            vivid_client_error("eglCreateWindowSurface failed for %s egl=0x%x",
                               output->base.name,
                               eglGetError());
            return;
        }
        vivid_client_egl_disable_compositor_swap_throttle(&output->app->client.egl,
                                                          output->base.egl_surface);
        /* Same as linux-wallpaperengine setupLS: commit the new EGL window. */
        wl_surface_commit(output->surface);
        wl_display_flush(output->app->display);
    }
    apply_surface_scale(output);
}

static uint64_t
output_frame_period_usec(const VividWaylandOutput* output)
{
    /* refresh_mhz stores wl_output millihertz. 0/unknown → ~60 Hz. */
    int32_t millihertz = output && output->base.refresh_mhz > 0 ? output->base.refresh_mhz : 60000;
    if (millihertz < 1000)
        millihertz = 60000;
    return 1000000000ull / (uint64_t)millihertz;
}

static void
output_destroy_frame_callback(VividWaylandOutput* output)
{
    if (!output || !output->frame_callback)
        return;
    wl_callback_destroy(output->frame_callback);
    output->frame_callback = NULL;
}

static void vivid_wayland_output_commit_swap(VividWaylandOutput* output);

static void
apply_configure(VividWaylandOutput* output)
{
    apply_surface_scale(output);
    if (output->pending_configure_serial && output->layer_surface) {
        zwlr_layer_surface_v1_ack_configure(output->layer_surface,
                                            output->pending_configure_serial);
        output->pending_configure_serial = 0;
    }
}

static void
handle_surface_frame(void* data, struct wl_callback* callback, uint32_t time)
{
    VividWaylandOutput* output = data;
    (void)time;
    if (output->frame_callback == callback)
        output->frame_callback = NULL;
    wl_callback_destroy(callback);
    output->awaiting_frame = false;
    if (output->frame_pacing_timer) {
        output->frame_pacing_timer = false;
    }
    vivid_wayland_output_commit_swap(output);
}

static const struct wl_callback_listener surface_frame_listener = {
    .done = handle_surface_frame,
};

static void
damage_whole_surface(VividWaylandOutput* output)
{
    if (!output->surface)
        return;
    if (wl_proxy_get_version((struct wl_proxy*)output->surface) >= 4)
        wl_surface_damage_buffer(output->surface, 0, 0, INT32_MAX, INT32_MAX);
    else
        wl_surface_damage(output->surface, 0, 0, INT32_MAX, INT32_MAX);
}

static void
vivid_wayland_output_commit_swap(VividWaylandOutput* output)
{
    if (!output || !output->app || !output->swap_pending)
        return;
    if (output->base.egl_surface == EGL_NO_SURFACE)
        return;

    uint64_t now = vivid_client_monotonic_usec();
    if (output->awaiting_frame) {
        if (now < output->next_swap_usec)
            return;
        /*
         * Hyprland often skips wl_surface.frame on wallpaper layers. Use the
         * output refresh period to schedule another presentation attempt when
         * the callback is absent.
         */
        if (!output->frame_pacing_timer) {
            output->frame_pacing_timer = true;
            vivid_client_log("no wl_surface.frame on %s within %llums; scheduling swap attempts with a timer",
                             output->base.name[0] ? output->base.name : "(unnamed)",
                             (unsigned long long)(output_frame_period_usec(output) / 1000ull));
        }
        output->awaiting_frame = false;
        output_destroy_frame_callback(output);
    }

    if (!vivid_client_egl_make_current(&output->app->client.egl, output->base.egl_surface)) {
        /* No swap can run until the surface has a current context again.
         * Leaving this set forces present_timeout_ms() to return zero. */
        output->swap_pending = false;
        return;
    }

    apply_configure(output);

    /*
     * linux-wallpaperengine's WaylandOutputViewport::swapOutput sequence:
     * request wl_surface.frame, eglSwapBuffers, then set scale + damage the
     * whole buffer and commit again. Hyprland often ignores later EGL swaps
     * on layer-shell wallpaper unless that follow-up damage/commit lands.
     * Frame callbacks, when they arrive, pace the next swap; a refresh-period
     * timer schedules another attempt on compositors that never send them.
     * The timer cannot interrupt a synchronous native-window buffer wait.
     */
    output_destroy_frame_callback(output);
    output->frame_callback = wl_surface_frame(output->surface);
    wl_callback_add_listener(output->frame_callback, &surface_frame_listener, output);

    EGLBoolean swapped = eglSwapBuffers(output->app->client.egl.display, output->base.egl_surface);
    if (!swapped) {
        vivid_client_warn("eglSwapBuffers failed egl=0x%x on %s",
                          eglGetError(),
                          output->base.name[0] ? output->base.name : "(unnamed)");
        output_destroy_frame_callback(output);
        output->swap_pending = false;
        output->awaiting_frame = false;
        return;
    }

    apply_surface_scale(output);
    damage_whole_surface(output);
    wl_surface_commit(output->surface);

    output->swap_pending = false;
    output->awaiting_frame = true;
    output->next_swap_usec = vivid_client_monotonic_usec() + output_frame_period_usec(output);
    output->present_count++;
    wl_display_flush(output->app->display);
}

static int
present_timeout_ms(const VividWaylandApp* app)
{
    int timeout_ms = -1;
    uint64_t now = vivid_client_monotonic_usec();
    for (uint32_t i = 0; i < app->client.n_outputs; i++) {
        const VividWaylandOutput* output = &app->outputs[i];
        if (output->base.destroyed || !output->swap_pending)
            continue;
        if (!output->awaiting_frame)
            return 0;
        if (now >= output->next_swap_usec)
            return 0;
        int wait_ms = (int)((output->next_swap_usec - now + 999ull) / 1000ull);
        if (wait_ms < 1)
            wait_ms = 1;
        if (timeout_ms < 0 || wait_ms < timeout_ms)
            timeout_ms = wait_ms;
    }
    return timeout_ms;
}

/* A configured surface stays mapped so it can receive size changes even
 * without a wallpaper. Only painted content should obscure or intercept
 * input to the desktop below it. Both regions take effect on the next swap. */
static void
set_wallpaper_regions(VividWaylandOutput* output, bool visible)
{
    struct wl_region* region = wl_compositor_create_region(output->app->compositor);
    if (visible)
        wl_region_add(region, 0, 0, INT32_MAX, INT32_MAX);
    wl_surface_set_input_region(output->surface, region);
    wl_surface_set_opaque_region(output->surface, region);
    wl_region_destroy(region);
    output->showing_wallpaper = visible;
}

static void
flush_pending_swaps(VividWaylandApp* app)
{
    for (uint32_t i = 0; i < app->client.n_outputs; i++) {
        VividWaylandOutput* output = &app->outputs[i];
        if (!output->base.destroyed && output->swap_pending)
            vivid_wayland_output_commit_swap(output);
    }
}

#ifdef VIVID_HAVE_WAYLAND_DIRECT
static bool
supports_direct(VividClient* client, struct gbm_device* gbm, uint32_t fourcc,
                uint64_t modifier, int planes)
{
    VividWaylandApp* app = (VividWaylandApp*)client;
    const uint32_t opaque = vivid_wayland_opaque_fourcc(fourcc);
    return vivid_wayland_direct_supports(app->direct, opaque, modifier, true) &&
           (opaque == fourcc || vivid_gbm_rgba_plane_count(gbm, opaque, modifier) == planes);
}

static void
bind_direct(VividClientOutput* base)
{
    VividWaylandOutput* output = (VividWaylandOutput*)base;
    const VividClientGeneration* generation = &base->generation;
    VividWaylandBuffer imports[VIVID_CLIENT_MAX_BUFFERS] = {0};
    for (size_t i = 0; i < generation->n_buffers; i++) {
        const VividClientBoundBuffer* buffer = &generation->buffers[i];
        imports[i].n_planes = buffer->n_planes;
        for (size_t p = 0; p < buffer->n_planes; p++) {
            imports[i].planes[p].fd = buffer->planes[p].fd;
            imports[i].planes[p].offset = buffer->planes[p].offset;
            imports[i].planes[p].stride = buffer->planes[p].stride;
        }
    }
    output->pool = vivid_wayland_pool_import(
        output->app->direct, generation->width, generation->height,
        vivid_wayland_opaque_fourcc(generation->fourcc), generation->modifier, true,
        imports, generation->n_buffers);
    if (!output->pool)
        vivid_client_log("direct import declined on output=%u, using EGL", generation->output_id);
}

static void
retire_direct(VividClientOutput* base)
{
    VividWaylandOutput* output = (VividWaylandOutput*)base;
    vivid_wayland_pool_free(output->pool);
    output->pool = NULL;
}

static bool
present_direct(VividWaylandOutput* output)
{
    VividClientGeneration* generation = &output->base.generation;
    const VividClientLayout* layout = &generation->layout;
    int32_t width, height;
    vivid_client_output_buffer_size(&output->base, &width, &height);
    /* SET_CONFIG uses the canvas before rotation. The child must cover
     * the opaque layer after rotation, including at fractional scale. */
    const bool swap = layout->transform & 1u;
    if (layout->dest.x != 0 || layout->dest.y != 0 ||
        layout->dest.w != (swap ? height : width) || layout->dest.h != (swap ? width : height))
        return false;
    const VividWaylandRect source = {
        layout->source.x, layout->source.y, layout->source.w, layout->source.h,
    };
    const VividWaylandRect destination = {
        0, 0, swap ? output->base.configured_h : output->base.configured_w,
        swap ? output->base.configured_w : output->base.configured_h,
    };
    const size_t slot = output->base.pending_buffer - generation->buffers;
    const bool first = !output->view;
    if (!vivid_wayland_view_present(&output->view, output->surface, output->pool, slot,
                                    &source, &destination, layout->transform,
                                    output->base.pending_acquire_fd, output->base.pending_release_fd))
        return false;

    /* The compositor owns the release now. Do not signal it locally, even
     * if this output is removed before the next frame arrives. */
    vivid_client_close_fd(&output->base.pending_acquire_fd);
    vivid_client_close_fd(&output->base.pending_release_fd);
    output->base.pending_buffer = NULL;
    output->swap_pending = false;
    if (first || output->pending_configure_serial) {
        set_wallpaper_regions(output, true);
        apply_configure(output);
        wl_surface_commit(output->surface);
    }
    if (first)
        vivid_client_log("presenting direct Wayland DMA-BUF on %s", output->base.name);
    output->present_count++;
    return true;
}
#endif

static void
present_output(VividClientOutput* base)
{
    VividWaylandOutput* output = (VividWaylandOutput*)base;
    if (!output || !output->app || !output->base.pending_buffer)
        return;
#ifdef VIVID_HAVE_WAYLAND_DIRECT
    if (output->pool && output->base.configured) {
        if (present_direct(output))
            return;
        vivid_client_log("direct presentation declined on %s, using EGL", output->base.name);
        retire_direct(&output->base);
    }
#endif
    vivid_wayland_output_ensure_egl(output);
    if (!vivid_client_output_draw(&output->base))
        return;

#ifdef VIVID_HAVE_WAYLAND_DIRECT
    vivid_wayland_view_clear(&output->view);
#endif
    if (!output->showing_wallpaper)
        set_wallpaper_regions(output, true);
    output->swap_pending = true;
    vivid_wayland_output_commit_swap(output);
}

static void
draw_clear_placeholder(VividWaylandOutput* output)
{
    vivid_wayland_output_ensure_egl(output);
    if (output->base.egl_surface == EGL_NO_SURFACE)
        return;
    if (!vivid_client_egl_make_current(&output->app->client.egl, output->base.egl_surface))
        return;
    int32_t surface_w = 0, surface_h = 0;
    vivid_client_output_buffer_size(&output->base, &surface_w, &surface_h);
    const VividClientLayout placeholder = { 0 };
    vivid_client_egl_draw_frame(&output->app->client.egl, 0, GL_TEXTURE_2D,
                                surface_w, surface_h, 1, 1, &placeholder);
    output->swap_pending = true;
    vivid_wayland_output_commit_swap(output);
}

static void
clear_output(VividClientOutput* base)
{
    VividWaylandOutput* output = (VividWaylandOutput*)base;
    if (!output->showing_wallpaper)
        return;
#ifdef VIVID_HAVE_WAYLAND_DIRECT
    vivid_wayland_view_clear(&output->view);
#endif
    set_wallpaper_regions(output, false);
    draw_clear_placeholder(output);
}

static void
handle_layer_configure(void* data,
                       struct zwlr_layer_surface_v1* layer,
                       uint32_t serial,
                       uint32_t width,
                       uint32_t height)
{
    VividWaylandOutput* output = data;
    (void)layer;
    output->pending_configure_serial = serial;
    if (width > 0)
        output->base.configured_w = (int32_t)width;
    if (height > 0)
        output->base.configured_h = (int32_t)height;
    if (output->base.configured_w <= 0)
        output->base.configured_w = output->base.logical_w > 0 ? output->base.logical_w : output->base.mode_w;
    if (output->base.configured_h <= 0)
        output->base.configured_h = output->base.logical_h > 0 ? output->base.logical_h : output->base.mode_h;
    bool first = !output->base.configured;
    output->base.configured = true;
    vivid_client_log("layer configure %s %dx%d serial=%u",
                     output->base.name[0] ? output->base.name : "(unnamed)",
                     output->base.configured_w,
                     output->base.configured_h,
                     serial);
    if (first)
        draw_clear_placeholder(output);
    else
        vivid_wayland_output_ensure_egl(output);
    if (output->base.pending_buffer)
        present_output(&output->base);
    if (first && output->app && output->app->client.caps_sent)
        vivid_client_register_outputs(&output->app->client);
    else if (!first && output->base.registered)
        vivid_client_update_output(output->base.app, &output->base);
}

static void
handle_layer_closed(void* data, struct zwlr_layer_surface_v1* layer)
{
    VividWaylandOutput* output = data;
    (void)layer;
    vivid_client_warn("layer closed for %s", output->base.name[0] ? output->base.name : "(unnamed)");
    output->layer_closed = true;
    if ((output->base.configured || output->base.registered) && output->app->initial_topology_ready)
        vivid_client_restart_for_topology(&output->app->client, "layer surface closed");
    vivid_wayland_output_destroy_layer(output);
    renumber_outputs(output->app);
}

static const struct zwlr_layer_surface_v1_listener layer_listener = {
    .configure = handle_layer_configure,
    .closed = handle_layer_closed,
};

static void
handle_fractional_scale(void* data, struct wp_fractional_scale_v1* scale, uint32_t scale_120)
{
    VividWaylandOutput* output = data;
    (void)scale;
    if (output->base.fractional_120 == scale_120)
        return;
    output->base.fractional_120 = scale_120;
    if (output->base.configured) {
        vivid_wayland_output_ensure_egl(output);
        if (output->base.registered)
            vivid_client_update_output(output->base.app, &output->base);
    }
}

static const struct wp_fractional_scale_v1_listener fractional_listener = {
    .preferred_scale = handle_fractional_scale,
};

static void
setup_layer_surface(VividWaylandOutput* output)
{
    if (!output || !output->app)
        return;
    VividWaylandApp* app = output->app;
    if (output->base.destroyed || output->layer_closed || !output->wl_output || !output->wl_done ||
        !app->compositor || !app->layer_shell || output->layer_surface)
        return;
    output->surface = wl_compositor_create_surface(app->compositor);
    uint32_t layer = ZWLR_LAYER_SHELL_V1_LAYER_BOTTOM;
    switch (output->app->layer) {
    case VIVID_WAYLAND_LAYER_BACKGROUND:
        layer = ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND;
        break;
    case VIVID_WAYLAND_LAYER_TOP:
        layer = ZWLR_LAYER_SHELL_V1_LAYER_TOP;
        break;
    case VIVID_WAYLAND_LAYER_OVERLAY:
        layer = ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY;
        break;
    case VIVID_WAYLAND_LAYER_BOTTOM:
    default:
        break;
    }
    output->layer_surface = zwlr_layer_shell_v1_get_layer_surface(
        app->layer_shell, output->surface, output->wl_output, layer, VIVID_WAYLAND_SURFACE_NAMESPACE);
    zwlr_layer_surface_v1_add_listener(output->layer_surface, &layer_listener, output);
    zwlr_layer_surface_v1_set_size(output->layer_surface, 0, 0);
    zwlr_layer_surface_v1_set_anchor(output->layer_surface,
                                     ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP |
                                         ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
                                         ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT |
                                         ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
    zwlr_layer_surface_v1_set_exclusive_zone(output->layer_surface, -1);
    zwlr_layer_surface_v1_set_keyboard_interactivity(output->layer_surface, 0);

    set_wallpaper_regions(output, false);

    if (app->viewporter)
        output->viewport = wp_viewporter_get_viewport(app->viewporter, output->surface);
    if (app->fractional_manager) {
        output->fractional_scale =
            wp_fractional_scale_manager_v1_get_fractional_scale(app->fractional_manager,
                                                                output->surface);
        wp_fractional_scale_v1_add_listener(output->fractional_scale, &fractional_listener, output);
    }
    wl_surface_commit(output->surface);
    renumber_outputs(app);
}

static void
handle_xdg_logical_position(void* data, struct zxdg_output_v1* xdg, int32_t x, int32_t y)
{
    VividWaylandOutput* output = data;
    (void)xdg;
    bool changed = !output->have_xdg_position || output->base.x != x || output->base.y != y;
    output->base.x = x;
    output->base.y = y;
    output->have_xdg_position = true;
    if (changed && output->base.registered)
        vivid_client_update_output(output->base.app, &output->base);
}

static void
handle_xdg_logical_size(void* data, struct zxdg_output_v1* xdg, int32_t width, int32_t height)
{
    VividWaylandOutput* output = data;
    (void)xdg;
    bool changed = output->base.logical_w != width || output->base.logical_h != height;
    output->base.logical_w = width;
    output->base.logical_h = height;
    if (changed && output->base.registered)
        vivid_client_update_output(output->base.app, &output->base);
}

static void
handle_xdg_done(void* data, struct zxdg_output_v1* xdg)
{
    (void)data;
    (void)xdg;
}

static void
handle_xdg_name(void* data, struct zxdg_output_v1* xdg, const char* name)
{
    VividWaylandOutput* output = data;
    (void)xdg;
    char previous[sizeof(output->base.name)];
    memcpy(previous, output->base.name, sizeof(previous));
    if (name && name[0])
        vivid_client_strlcpy(output->base.name, name, sizeof(output->base.name));
    output->have_name = output->base.name[0] != '\0';
    if (output->wl_done)
        setup_layer_surface(output);
    if (output->base.registered && strcmp(previous, output->base.name) != 0)
        vivid_client_update_output(output->base.app, &output->base);
}

static void
handle_xdg_description(void* data, struct zxdg_output_v1* xdg, const char* description)
{
    VividWaylandOutput* output = data;
    (void)xdg;
    bool changed = description && strcmp(output->base.description, description) != 0;
    if (description)
        vivid_client_strlcpy(output->base.description, description, sizeof(output->base.description));
    if (changed && output->base.registered)
        vivid_client_update_output(output->base.app, &output->base);
}

static const struct zxdg_output_v1_listener xdg_output_listener = {
    .logical_position = handle_xdg_logical_position,
    .logical_size = handle_xdg_logical_size,
    .done = handle_xdg_done,
    .name = handle_xdg_name,
    .description = handle_xdg_description,
};

static void
ensure_xdg_output(VividWaylandOutput* output)
{
    if (!output || !output->app || output->base.destroyed || !output->wl_output || output->xdg_output ||
        !output->app->xdg_output_manager)
        return;
    output->xdg_output = zxdg_output_manager_v1_get_xdg_output(output->app->xdg_output_manager,
                                                               output->wl_output);
    zxdg_output_v1_add_listener(output->xdg_output, &xdg_output_listener, output);
}

static void
handle_output_geometry(void* data,
                       struct wl_output* wl_output,
                       int32_t x,
                       int32_t y,
                       int32_t physical_width,
                       int32_t physical_height,
                       int32_t subpixel,
                       const char* make,
                       const char* model,
                       int32_t transform)
{
    VividWaylandOutput* output = data;
    (void)wl_output;
    (void)physical_width;
    (void)physical_height;
    (void)subpixel;
    (void)transform;
    bool changed = false;
    if (!output->have_xdg_position) {
        changed = output->base.x != x || output->base.y != y;
        output->base.x = x;
        output->base.y = y;
    }
    output->have_geometry = true;
    if ((!output->base.description[0]) && (make || model)) {
        snprintf(output->base.description,
                 sizeof(output->base.description),
                 "%s %s",
                 make ? make : "",
                 model ? model : "");
    }
    if (changed && output->base.registered)
        vivid_client_update_output(output->base.app, &output->base);
}

static void
handle_output_mode(void* data,
                   struct wl_output* wl_output,
                   uint32_t flags,
                   int32_t width,
                   int32_t height,
                   int32_t refresh)
{
    VividWaylandOutput* output = data;
    (void)wl_output;
    if (!(flags & WL_OUTPUT_MODE_CURRENT))
        return;
    int32_t normalized_refresh = refresh > 0 ? refresh : 0;
    bool changed = output->base.mode_w != width || output->base.mode_h != height ||
                   output->base.refresh_mhz != normalized_refresh;
    output->base.mode_w = width;
    output->base.mode_h = height;
    /* wl_output.refresh is millihertz (60000 = 60 Hz). */
    output->base.refresh_mhz = normalized_refresh;
    output->have_mode = true;
    if (changed && output->base.registered)
        vivid_client_update_output(output->base.app, &output->base);
}

static void
handle_output_done(void* data, struct wl_output* wl_output)
{
    VividWaylandOutput* output = data;
    (void)wl_output;
    output->wl_done = true;
    setup_layer_surface(output);
}

static void
handle_output_scale(void* data, struct wl_output* wl_output, int32_t factor)
{
    VividWaylandOutput* output = data;
    (void)wl_output;
    int32_t normalized_scale = factor > 0 ? factor : 1;
    if (output->base.scale_int == normalized_scale)
        return;
    output->base.scale_int = normalized_scale;
    if (output->base.configured)
        vivid_wayland_output_ensure_egl(output);
    if (output->base.registered)
        vivid_client_update_output(output->base.app, &output->base);
}

static void
handle_output_name(void* data, struct wl_output* wl_output, const char* name)
{
    VividWaylandOutput* output = data;
    (void)wl_output;
    bool changed = name && name[0] && !output->base.name[0];
    if (name && name[0] && !output->base.name[0])
        vivid_client_strlcpy(output->base.name, name, sizeof(output->base.name));
    output->have_name = output->base.name[0] != '\0';
    if (output->wl_done)
        setup_layer_surface(output);
    if (changed && output->base.registered)
        vivid_client_update_output(output->base.app, &output->base);
}

static void
handle_output_description(void* data, struct wl_output* wl_output, const char* description)
{
    VividWaylandOutput* output = data;
    (void)wl_output;
    bool changed = description && !output->base.description[0];
    if (description && !output->base.description[0])
        vivid_client_strlcpy(output->base.description, description, sizeof(output->base.description));
    if (changed && output->base.registered)
        vivid_client_update_output(output->base.app, &output->base);
}

static const struct wl_output_listener output_listener = {
    .geometry = handle_output_geometry,
    .mode = handle_output_mode,
    .done = handle_output_done,
    .scale = handle_output_scale,
    .name = handle_output_name,
    .description = handle_output_description,
};

static VividWaylandOutput*
add_output(VividWaylandApp* app,
           uint32_t name,
           uint32_t advertised_version,
           struct wl_output* wl_output)
{
    uint32_t slot = app->client.n_outputs;
    for (uint32_t i = 0; i < app->client.n_outputs; i++) {
        if (app->outputs[i].base.destroyed) {
            slot = i;
            break;
        }
    }
    if (slot == app->client.n_outputs && app->client.n_outputs >= VIVID_CLIENT_MAX_OUTPUTS) {
        vivid_client_warn("ignoring extra wl_output (max %d)", VIVID_CLIENT_MAX_OUTPUTS);
        wl_output_destroy(wl_output);
        return NULL;
    }
    VividWaylandOutput* output = &app->outputs[slot];
    memset(output, 0, sizeof(*output));
    output->app = app;
    output->registry_name = name;
    output->wl_output = wl_output;
    /* Slot IDs stay stable across hotplug even when monitor indices change. */
    vivid_client_output_init(&app->client, &output->base, slot);
    /* wl_output.done was introduced in version 2; version 1 has no batch marker. */
    output->wl_done = advertised_version < 2;
    wl_output_add_listener(wl_output, &output_listener, output);
    ensure_xdg_output(output);
    if (output->wl_done)
        setup_layer_surface(output);
    return output;
}

static void
remove_output_by_name(VividWaylandApp* app, uint32_t registry_name)
{
    for (uint32_t i = 0; i < app->client.n_outputs; i++) {
        VividWaylandOutput* output = &app->outputs[i];
        if (output->registry_name != registry_name)
            continue;
        vivid_client_log("output removed %s", output->base.name[0] ? output->base.name : "(unnamed)");
        output->base.destroyed = true;
        if (app->initial_topology_ready &&
            (output->layer_surface || output->base.configured || output->base.registered))
            vivid_client_restart_for_topology(&app->client, "wl_output removed");
        vivid_wayland_output_destroy_layer(output);
        if (output->xdg_output) {
            zxdg_output_v1_destroy(output->xdg_output);
            output->xdg_output = NULL;
        }
        if (output->wl_output) {
            wl_output_destroy(output->wl_output);
            output->wl_output = NULL;
        }
        renumber_outputs(app);
        return;
    }
}

static void
handle_global(void* data,
              struct wl_registry* registry,
              uint32_t name,
              const char* interface,
              uint32_t version)
{
    VividWaylandApp* app = data;
    if (strcmp(interface, wl_compositor_interface.name) == 0) {
        app->compositor = wl_registry_bind(registry, name, &wl_compositor_interface,
                                           version < 4 ? version : 4);
    } else if (strcmp(interface, wl_shm_interface.name) == 0) {
        vivid_wayland_input_bind_shm(app, registry, name, version);
    } else if (strcmp(interface, wl_seat_interface.name) == 0) {
        vivid_wayland_input_bind_seat(app, registry, name, version);
    } else if (strcmp(interface, zwlr_layer_shell_v1_interface.name) == 0) {
        app->layer_shell = wl_registry_bind(registry, name, &zwlr_layer_shell_v1_interface, 1);
    } else if (strcmp(interface, zxdg_output_manager_v1_interface.name) == 0) {
        app->xdg_output_manager = wl_registry_bind(registry, name, &zxdg_output_manager_v1_interface,
                                                   version < 3 ? version : 3);
        /* Registry globals have no ordering guarantee; attach outputs seen earlier. */
        for (uint32_t i = 0; i < app->client.n_outputs; i++)
            ensure_xdg_output(&app->outputs[i]);
    } else if (strcmp(interface, wp_viewporter_interface.name) == 0) {
        app->viewporter = wl_registry_bind(registry, name, &wp_viewporter_interface, 1);
    } else if (strcmp(interface, wp_fractional_scale_manager_v1_interface.name) == 0) {
        app->fractional_manager =
            wl_registry_bind(registry, name, &wp_fractional_scale_manager_v1_interface, 1);
    } else if (strcmp(interface, wl_output_interface.name) == 0) {
        struct wl_output* wl_output =
            wl_registry_bind(registry, name, &wl_output_interface, version < 4 ? version : 4);
        add_output(app, name, version, wl_output);
    }
}

static void
handle_global_remove(void* data, struct wl_registry* registry, uint32_t name)
{
    (void)registry;
    if (vivid_wayland_input_handle_global_remove(data, name))
        return;
    remove_output_by_name(data, name);
}

static const struct wl_registry_listener registry_listener = {
    .global = handle_global,
    .global_remove = handle_global_remove,
};

static void
renumber_outputs(VividWaylandApp* app)
{
    uint32_t index = 0;
    for (uint32_t i = 0; i < app->client.n_outputs; i++) {
        VividWaylandOutput* output = &app->outputs[i];
        if (output->base.destroyed || output->layer_closed)
            continue;
        if (output->base.monitor_index != index) {
            output->base.monitor_index = index;
            if (output->base.registered)
                vivid_client_update_output(output->base.app, &output->base);
        }
        index++;
    }
}

static bool
bind_output_layers(VividWaylandApp* app)
{
    if (!app->layer_shell) {
        vivid_client_error("compositor does not advertise zwlr_layer_shell_v1 "
                           "(GNOME/Mutter cannot use this consumer; use consumer/gnome)");
        return false;
    }
    if (!app->compositor) {
        vivid_client_error("missing wl_compositor");
        return false;
    }
    renumber_outputs(app);
    uint32_t created = 0;
    for (uint32_t i = 0; i < app->client.n_outputs; i++) {
        VividWaylandOutput* output = &app->outputs[i];
        if (output->base.destroyed)
            continue;
        setup_layer_surface(output);
        if (output->layer_surface)
            created++;
    }
    if (created == 0) {
        vivid_client_error("no usable wl_output");
        return false;
    }
    return true;
}

static void
output_accepted(VividClientOutput* base)
{
    VividWaylandOutput* output = (VividWaylandOutput*)base;
    VividWaylandApp* app = output->app;
    if (app->pointer_output == output)
        vivid_client_send_pointer_motion(base, app->pointer_x, app->pointer_y,
                                         vivid_client_monotonic_usec());
}

static void
output_disconnected(VividClientOutput* base)
{
#ifdef VIVID_HAVE_WAYLAND_DIRECT
    /* Removing the child leaves its parent mapped. Clear the parent unless
     * it is about to close, in which case another swap would be unsafe. */
    VividWaylandOutput* output = (VividWaylandOutput*)base;
    if (output->view && output->app->client.running && !base->destroyed && base->configured &&
        !output->layer_closed && output->layer_surface)
        clear_output(&output->base);
    else
        vivid_wayland_view_clear(&output->view);
#else
    (void)base;
#endif
}

bool
vivid_wayland_app_init(VividWaylandApp* app,
                       enum VividWaylandLayer layer)
{
    memset(app, 0, sizeof(*app));
    const VividClientOps ops = {
#ifdef VIVID_HAVE_WAYLAND_DIRECT
        .supports_direct = supports_direct,
        .bind_direct = bind_direct,
        .retire_direct = retire_direct,
#endif
        .present = present_output,
        .clear = clear_output,
        .accepted = output_accepted,
        .disconnected = output_disconnected,
    };
    vivid_client_init(&app->client, ops);
    app->layer = layer;
    app->pointer_axis_source = VIVID_DISPLAY_AXIS_CONTINUOUS;

    app->display = wl_display_connect(NULL);
    if (!app->display) {
        vivid_client_error("wl_display_connect failed (is WAYLAND_DISPLAY set?)");
        return false;
    }
    app->registry = wl_display_get_registry(app->display);
    wl_registry_add_listener(app->registry, &registry_listener, app);
    wl_display_roundtrip(app->display);
    wl_display_roundtrip(app->display);
    if (!app->seat)
        vivid_client_warn("compositor advertises no wl_seat; pointer interaction is unavailable");

    if (!bind_output_layers(app))
        return false;
    if (!vivid_client_egl_init(&app->client.egl, EGL_PLATFORM_WAYLAND_EXT, app->display, NULL))
        return false;
#ifdef VIVID_HAVE_WAYLAND_DIRECT
    app->direct = vivid_wayland_direct_new(app->display, app->client.egl.identity.render_node);
#endif

    /*
     * Configure may have arrived before EGL was ready. Retry the first commit
     * so we do not sit forever with an unacked zwlr_layer_surface configure.
     */
    for (uint32_t i = 0; i < app->client.n_outputs; i++) {
        VividWaylandOutput* output = &app->outputs[i];
        if (output->base.destroyed || !output->base.configured)
            continue;
        if (output->base.egl_surface == EGL_NO_SURFACE)
            draw_clear_placeholder(output);
        if (output->base.pending_buffer)
            present_output(&output->base);
    }

    wl_display_roundtrip(app->display);
    app->initial_topology_ready = true;
    return true;
}

void
vivid_wayland_app_request_stop(VividWaylandApp* app)
{
    if (app)
        app->client.running = false;
}

void
vivid_wayland_app_finish(VividWaylandApp* app)
{
    if (!app)
        return;
    app->client.running = false;
    vivid_client_disconnect(&app->client, false);
    for (uint32_t i = 0; i < app->client.n_outputs; i++) {
        vivid_wayland_output_destroy_layer(&app->outputs[i]);
        if (app->outputs[i].xdg_output)
            zxdg_output_v1_destroy(app->outputs[i].xdg_output);
        if (app->outputs[i].wl_output)
            wl_output_destroy(app->outputs[i].wl_output);
    }
    vivid_wayland_input_finish(app);
#ifdef VIVID_HAVE_WAYLAND_DIRECT
    vivid_wayland_direct_free(app->direct);
#endif
    vivid_client_egl_finish(&app->client.egl);
    if (app->fractional_manager)
        wp_fractional_scale_manager_v1_destroy(app->fractional_manager);
    if (app->viewporter)
        wp_viewporter_destroy(app->viewporter);
    if (app->xdg_output_manager)
        zxdg_output_manager_v1_destroy(app->xdg_output_manager);
    if (app->layer_shell)
        zwlr_layer_shell_v1_destroy(app->layer_shell);
    if (app->compositor)
        wl_compositor_destroy(app->compositor);
    if (app->registry)
        wl_registry_destroy(app->registry);
    if (app->display)
        wl_display_disconnect(app->display);
    memset(app, 0, sizeof(*app));
    app->client.producer_fd = -1;
}

int
vivid_wayland_app_run(VividWaylandApp* app)
{
    g_app_for_signal = app;
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_signal;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);

    vivid_client_connect(&app->client);

    while (app->client.running) {
        while (wl_display_prepare_read(app->display) != 0) {
            if (wl_display_dispatch_pending(app->display) < 0) {
                vivid_client_error("wl_display_dispatch_pending failed");
                app->client.running = false;
                break;
            }
        }
        if (!app->client.running) {
            wl_display_cancel_read(app->display);
            break;
        }
        wl_display_flush(app->display);

        VividClientPoll set;
        int timeout_ms = vivid_client_prepare_poll(&app->client, &set,
                                                   wl_display_get_fd(app->display),
                                                   present_timeout_ms(app));
        int rc = poll(set.fds, set.count, timeout_ms);
        if (rc < 0) {
            if (errno == EINTR) {
                wl_display_cancel_read(app->display);
                continue;
            }
            vivid_client_error("poll failed: %s", strerror(errno));
            wl_display_cancel_read(app->display);
            break;
        }

        if (set.fds[0].revents & POLLIN) {
            if (wl_display_read_events(app->display) < 0) {
                vivid_client_error("wl_display_read_events failed");
                app->client.running = false;
                break;
            }
        } else {
            wl_display_cancel_read(app->display);
        }
        if (wl_display_dispatch_pending(app->display) < 0) {
            vivid_client_error("wl_display_dispatch_pending failed");
            app->client.running = false;
            break;
        }

        vivid_client_dispatch(&app->client, &set);
        flush_pending_swaps(app);
    }

    g_app_for_signal = NULL;
    return 0;
}
