#define _GNU_SOURCE

#include "vivid_x11.h"

#include "vivid_client_log.h"
#include "vivid_client_util.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static volatile sig_atomic_t stopping;

static void
stop(int signal_number)
{
    (void)signal_number;
    stopping = 1;
}

static int
handle_x_error(Display* display, XErrorEvent* event)
{
    /* EWMH lists and the frame tree are snapshots. A client can close
     * between any two requests, including a restack relative to its frame. */
    if (event->error_code != BadWindow) {
        char message[256];
        XGetErrorText(display, event->error_code, message, sizeof(message));
        vivid_client_warn("X request %u.%u: %s", event->request_code, event->minor_code, message);
    }
    return 0;
}

static void
clear_output(VividClientOutput* base)
{
    VividX11Output* output = (VividX11Output*)base;
    if (output->mapped) {
        XUnmapWindow(output->app->display, output->window);
        output->mapped = false;
        output->repaint = false;
        output->swap_pending_since = 0;
    }
}

static void
accepted_output(VividClientOutput* base)
{
    VividX11App* app = ((VividX11Output*)base)->app;
    app->flags_sent = false;
    app->windows_dirty = true;
}

static bool
prepare_framebuffer(VividX11Output* output)
{
    /* With no compositor, uncovering a paused wallpaper generates Expose
     * after its producer slot has already been released. Keep one private
     * GPU texture per monitor so repaint never samples a recycled slot. */
    const VividClientOutput* base = &output->base;
    if (!output->framebuffer) {
        glGenFramebuffers(1, &output->framebuffer);
        glGenTextures(1, &output->texture);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, output->framebuffer);
    if (output->texture_w == base->configured_w && output->texture_h == base->configured_h)
        return true;
    glBindTexture(GL_TEXTURE_2D, output->texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, base->configured_w, base->configured_h, 0, GL_RGBA,
                 GL_UNSIGNED_BYTE, NULL);
    glBindTexture(GL_TEXTURE_2D, 0);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, output->texture, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        return false;
    output->texture_w = base->configured_w;
    output->texture_h = base->configured_h;
    return true;
}

static void
paint_window(VividX11Output* output)
{
    VividClientOutput* base = &output->base;
    VividClientEgl* egl = &base->app->egl;
    output->repaint = false;
    if (!output->texture || !vivid_client_egl_make_current(egl, base->egl_surface))
        return;

    /* The first row of a GL framebuffer is its bottom edge. A half turn
     * followed by horizontal mirroring flips just the vertical coordinate. */
    const VividClientLayout layout = { .transform = 6 };
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (!vivid_client_egl_draw_frame(egl, output->texture, GL_TEXTURE_2D, base->configured_w,
                                     base->configured_h, output->texture_w, output->texture_h,
                                     &layout))
        return;
    vivid_x11_icons_paint(output);
    if (!eglSwapBuffers(egl->display, base->egl_surface)) {
        vivid_client_warn("eglSwapBuffers on %s failed: EGL error 0x%x", base->name, eglGetError());
        return;
    }
    vivid_x11_present_submitted(output);
    if (!output->mapped) {
        output->mapped = true;
        XMapWindow(output->app->display, output->window);
        output->app->windows_dirty = true;
        vivid_client_log("presenting wallpaper on %s", base->name);
    }
}

static void
present_output(VividClientOutput* base)
{
    VividX11Output* output = (VividX11Output*)base;
    if (!vivid_client_egl_make_current(&base->app->egl, base->egl_surface) ||
        !prepare_framebuffer(output)) {
        vivid_client_error("could not prepare a framebuffer for %s", base->name);
        vivid_client_output_discard_frame(base, "framebuffer-failed");
        base->app->running = false;
        return;
    }
    if (vivid_client_output_draw(base)) {
        if (output->mapped)
            output->repaint = true;
        else
            paint_window(output);
    }
}

static bool
create_window(VividX11Output* output)
{
    VividX11App* app = output->app;
    VividClientOutput* base = &output->base;
    /* Bypass tiling on i3. Muffin needs a managed desktop window to keep
     * the wallpaper behind applications in its compositor scene. */
    XSetWindowAttributes attrs = {
        .override_redirect = !app->managed,
        .colormap = app->colormap,
        .border_pixel = 0,
        .event_mask = ExposureMask,
    };
    output->window =
        XCreateWindow(app->display, app->root, base->x, base->y, base->configured_w,
                      base->configured_h, 0, app->visual->depth, InputOutput, app->visual->visual,
                      CWOverrideRedirect | CWColormap | CWBorderPixel | CWEventMask, &attrs);
    if (!output->window)
        return false;
    vivid_x11_configure_window(output);
    XSync(app->display, False);
    vivid_x11_present_init(output);

    VividClientEgl* egl = &app->client.egl;
    /* EXT_platform_x11 takes the address of the XID. The older EGL API
     * accepts the XID itself, even when a Window is narrower than a pointer. */
    base->egl_surface = vivid_client_egl_create_window_surface(egl, &output->window,
                                                               (EGLNativeWindowType)output->window);
    if (base->egl_surface == EGL_NO_SURFACE ||
        !vivid_client_egl_make_current(egl, base->egl_surface)) {
        vivid_client_error("EGL window creation failed on %s: 0x%x", base->name, eglGetError());
        return false;
    }
    vivid_client_egl_disable_compositor_swap_throttle(egl, base->egl_surface);
    base->configured = true;
    return true;
}

static void
destroy_outputs(VividX11App* app)
{
    VividClientEgl* egl = &app->client.egl;
    vivid_x11_icons_finish(app);
    for (uint32_t i = 0; i < app->client.n_outputs; ++i) {
        VividX11Output* output = &app->outputs[i];
        EGLSurface surface = output->base.egl_surface;
        if (surface != EGL_NO_SURFACE) {
            if (vivid_client_egl_make_current(egl, surface)) {
                glDeleteFramebuffers(1, &output->framebuffer);
                glDeleteTextures(1, &output->texture);
            }
            eglMakeCurrent(egl->display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
            eglDestroySurface(egl->display, surface);
        }
        vivid_x11_present_finish(output);
        if (output->window)
            XDestroyWindow(app->display, output->window);
        *output = (VividX11Output){ 0 };
    }
    app->client.n_outputs = 0;
}

static bool
update_layout(VividX11App* app)
{
    app->layout_dirty = false;
    VividX11Monitor monitors[VIVID_CLIENT_MAX_OUTPUTS];
    const uint32_t count = vivid_x11_monitors(app, monitors);
    if (!count)
        return false;
    bool changed = app->client.n_outputs != count;
    for (uint32_t i = 0; !changed && i < count; ++i)
        changed = strcmp(app->outputs[i].base.name, monitors[i].name) != 0;
    if (changed) {
        vivid_client_restart_for_topology(&app->client, "RandR monitor set changed");
        destroy_outputs(app);
    }

    for (uint32_t i = 0; i < count; ++i) {
        VividX11Output* output = &app->outputs[i];
        VividClientOutput* base = &output->base;
        VividX11Monitor* monitor = &monitors[i];
        if (changed) {
            vivid_client_output_init(&app->client, base, i);
            output->app = app;
            vivid_client_strlcpy(base->name, monitor->name, sizeof(base->name));
        } else if (base->x == monitor->x && base->y == monitor->y &&
                   base->configured_w == monitor->width && base->configured_h == monitor->height &&
                   base->refresh_mhz == monitor->refresh_mhz) {
            continue;
        }
        base->x = monitor->x;
        base->y = monitor->y;
        base->configured_w = monitor->width;
        base->configured_h = monitor->height;
        base->refresh_mhz = monitor->refresh_mhz;
        if (changed) {
            if (!create_window(output))
                return false;
        } else {
            XMoveResizeWindow(app->display, output->window, base->x, base->y, base->configured_w,
                              base->configured_h);
            output->repaint = output->mapped;
            vivid_client_update_output(&app->client, base);
        }
    }
    app->windows_dirty = true;
    return true;
}

static bool
init_display(VividX11App* app)
{
    if (!vivid_x11_desktop_init(app))
        return false;
    const EGLint attrs[] = { EGL_PLATFORM_X11_SCREEN_EXT, app->screen, EGL_NONE };
    VividClientEgl* egl = &app->client.egl;
    if (!vivid_client_egl_init(egl, EGL_PLATFORM_X11_EXT, app->display, attrs))
        return false;
    EGLint visual_id;
    if (!eglGetConfigAttrib(egl->display, egl->config, EGL_NATIVE_VISUAL_ID, &visual_id))
        return false;
    XVisualInfo query = { .visualid = (VisualID)visual_id, .screen = app->screen };
    int count;
    app->visual = XGetVisualInfo(app->display, VisualIDMask | VisualScreenMask, &query, &count);
    if (!app->visual) {
        vivid_client_error("no X visual for the EGL configuration");
        return false;
    }
    app->colormap = XCreateColormap(app->display, app->root, app->visual->visual, AllocNone);
    return update_layout(app);
}

static int
run(VividX11App* app)
{
    struct sigaction action = { .sa_handler = stop };
    sigaction(SIGTERM, &action, NULL);
    sigaction(SIGINT, &action, NULL);
    VividClient* client = &app->client;
    vivid_client_log("connecting to %s", client->socket_path);
    vivid_client_connect(client);
    while (!stopping && client->running) {
        /* Bound each batch so heavy window activity cannot starve the
         * producer. Xlib can buffer events internally during a round trip. */
        for (int i = 0; i < 256 && XPending(app->display); ++i) {
            XEvent event;
            XNextEvent(app->display, &event);
            if (app->randr_event && event.type == app->randr_event + RRScreenChangeNotify) {
                XRRUpdateConfiguration(&event);
                app->layout_dirty = true;
            } else if (app->randr_event && event.type == app->randr_event + RRNotify) {
                app->layout_dirty = true;
            } else {
                vivid_x11_desktop_event(app, &event);
            }
        }
        if (app->layout_dirty && !update_layout(app))
            return 1;
        if (app->windows_dirty)
            vivid_x11_update_windows(app);
        vivid_x11_icons_dispatch(app);

        /* XPending can read Present events into XCB's special queues
         * without reporting a normal X event. Drain those queues last,
         * and check both again after a swap that could also read the
         * shared connection. A paused producer may never wake us up. */
        int wait_ms = XPending(app->display) ? 0 : -1;
        for (uint32_t i = 0; i < client->n_outputs; ++i) {
            VividX11Output* output = &app->outputs[i];
            if (output->repaint && output->mapped && vivid_x11_present_ready(output, &wait_ms)) {
                paint_window(output);
                wait_ms = 0;
            }
        }

        XFlush(app->display);
        VividClientPoll set;
        const int timeout =
            vivid_client_prepare_poll(client, &set, ConnectionNumber(app->display), wait_ms);
        if (stopping || !client->running)
            break;
        if (poll(set.fds, set.count, timeout) < 0) {
            if (errno == EINTR)
                continue;
            vivid_client_error("poll failed: %s", strerror(errno));
            return 1;
        }
        if (set.fds[0].revents & (POLLERR | POLLHUP | POLLNVAL))
            return 1;
        vivid_client_dispatch(client, &set);
    }
    return stopping ? 0 : 1;
}

static void
usage(const char* program)
{
    printf("Usage: %s [--layer auto|below|above] [--list-outputs]\n"
           "X11 wallpaper consumer for Xfce, i3, Cinnamon and MATE.\n"
           "  --layer auto    Place wallpaper above opaque desktop windows (default).\n"
           "  --layer below   Keep wallpaper below all desktop windows.\n"
           "  --layer above   Place wallpaper immediately above the desktop window.\n"
           "  --list-outputs  Print monitor geometry and exit.\n"
           "  --version       Print the client version.\n",
           program);
}

int
main(int argc, char** argv)
{
    VividX11App app = { 0 };
    bool list = false;
    for (int i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "--help") || !strcmp(argv[i], "-h")) {
            usage(argv[0]);
            return 0;
        } else if (!strcmp(argv[i], "--version")) {
            puts("vivid-x11-consumer " VIVID_X11_VERSION);
            return 0;
        } else if (!strcmp(argv[i], "--list-outputs")) {
            list = true;
        } else if (!strcmp(argv[i], "--layer") && i + 1 < argc) {
            ++i;
            if (!strcmp(argv[i], "auto"))
                app.layer = VIVID_X11_AUTO;
            else if (!strcmp(argv[i], "below"))
                app.layer = VIVID_X11_BELOW;
            else if (!strcmp(argv[i], "above"))
                app.layer = VIVID_X11_ABOVE;
            else {
                vivid_client_error("unknown layer '%s'", argv[i]);
                return 2;
            }
        } else {
            usage(argv[0]);
            return 2;
        }
    }
    const char* session = getenv("XDG_SESSION_TYPE");
    if (!list && session && !strcmp(session, "wayland")) {
        vivid_client_error("use a native X11 session; Xwayland cannot set the Wayland desktop");
        return 1;
    }
    app.display = XOpenDisplay(NULL);
    if (!app.display) {
        vivid_client_error("cannot open the X11 display; check DISPLAY and XAUTHORITY");
        return 1;
    }
    XSetErrorHandler(handle_x_error);
    app.screen = DefaultScreen(app.display);
    app.root = RootWindow(app.display, app.screen);
    vivid_x11_watch_monitors(&app);
    if (list) {
        VividX11Monitor monitors[VIVID_CLIENT_MAX_OUTPUTS];
        uint32_t count = vivid_x11_monitors(&app, monitors);
        for (uint32_t i = 0; i < count; ++i) {
            const VividX11Monitor* m = &monitors[i];
            printf("%s %dx%d%+d%+d %.3f Hz%s\n", m->name, m->width, m->height, m->x, m->y,
                   m->refresh_mhz / 1000.0, m->primary ? " primary" : "");
        }
        XCloseDisplay(app.display);
        return count ? 0 : 1;
    }

    const VividClientOps ops = {
        .present = present_output,
        .clear = clear_output,
        .accepted = accepted_output,
        .disconnected = clear_output,
    };
    vivid_client_init(&app.client, ops);
    const int result = init_display(&app) ? run(&app) : 1;
    app.client.running = false;
    vivid_client_disconnect(&app.client, false);
    destroy_outputs(&app);
    vivid_client_egl_finish(&app.client.egl);
    if (app.colormap)
        XFreeColormap(app.display, app.colormap);
    XFree(app.visual);
    XCloseDisplay(app.display);
    return result;
}
