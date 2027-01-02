#include "vivid_x11.h"

#include "vivid_client_log.h"
#include "vivid_client_util.h"

#include <X11/Xatom.h>
#include <X11/extensions/XInput2.h>
#include <X11/extensions/shape.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define BUTTON_CHECK_MS 16

/* Xlib expands format-32 properties to an array of longs even on LP64.
 * Windows can disappear between reading the client list and these queries. */
static unsigned long*
property(Display* display, Window window, Atom key, Atom type, unsigned long* count)
{
    Atom actual;
    int format;
    unsigned long n, remaining;
    unsigned char* data = NULL;
    if (XGetWindowProperty(display, window, key, 0, 4096, False, type, &actual, &format, &n,
                           &remaining, &data) == Success &&
        actual == type && format == 32) {
        *count = n;
        return (unsigned long*)data;
    }
    XFree(data);
    *count = 0;
    return NULL;
}

static unsigned long
first_value(Display* display, Window window, Atom key, Atom type, unsigned long fallback)
{
    unsigned long count;
    unsigned long* data = property(display, window, key, type, &count);
    const unsigned long value = count ? data[0] : fallback;
    XFree(data);
    return value;
}

static void
select_pointer(VividX11App* app, Window window)
{
    if (!app->xi_opcode)
        return;
    /* Ordinary XI2 events on desktop windows coexist with icon managers and
     * root mouse bindings. Never grab the cursor or observe raw input. */
    unsigned char bits[XIMaskLen(XI_LASTEVENT)] = { 0 };
    XISetMask(bits, XI_Motion);
    XISetMask(bits, XI_ButtonPress);
    XISetMask(bits, XI_ButtonRelease);
    XIEventMask mask = { XIAllMasterDevices, sizeof(bits), bits };
    XISelectEvents(app->display, window, &mask, 1);
}

static bool
uses_muffin(VividX11App* app)
{
    /* Muffin puts override-redirect actors in front of application windows
     * even when XQueryTree reports them below the desktop. Let it manage an
     * EWMH desktop window instead. Prefer the running WM over an inherited
     * desktop name, e.g. when i3 replaces the session's usual WM. */
    Display* display = app->display;
    Atom check = XInternAtom(display, "_NET_SUPPORTING_WM_CHECK", False);
    Window wm = first_value(display, app->root, check, XA_WINDOW, None);
    XTextProperty name = { 0 };
    if (wm && XGetTextProperty(display, wm, &name, XInternAtom(display, "_NET_WM_NAME", False))) {
        bool muffin = name.format == 8 && name.value &&
                      (strstr((const char*)name.value, "Muffin") ||
                       strstr((const char*)name.value, "Cinnamon"));
        XFree(name.value);
        return muffin;
    }
    const char* session = getenv("XDG_CURRENT_DESKTOP");
    return session && strstr(session, "Cinnamon");
}

bool
vivid_x11_desktop_init(VividX11App* app)
{
    Display* display = app->display;
    int event, error, major, minor;
    if (!XShapeQueryExtension(display, &event, &error) ||
        !XShapeQueryVersion(display, &major, &minor) || major < 1 || (major == 1 && minor < 1)) {
        vivid_client_error("X Shape 1.1 is required for click-through wallpaper windows");
        return false;
    }

    char selection[64];
    snprintf(selection, sizeof(selection), "_VIVID_X11_CONSUMER_S%d", app->screen);
    Atom owner = XInternAtom(display, selection, False);
    if (XGetSelectionOwner(display, owner) != None) {
        vivid_client_error("an X11 wallpaper consumer is already running on this screen");
        return false;
    }
    app->owner = XCreateSimpleWindow(display, app->root, 0, 0, 1, 1, 0, 0, 0);
    XSetSelectionOwner(display, owner, app->owner, CurrentTime);
    if (XGetSelectionOwner(display, owner) != app->owner)
        return false;

    snprintf(selection, sizeof(selection), "_NET_WM_CM_S%d", app->screen);
#define INTERN(name) XInternAtom(display, name, False)
    app->atoms = (VividX11Atoms){
        .type = INTERN("_NET_WM_WINDOW_TYPE"),
        .desktop = INTERN("_NET_WM_WINDOW_TYPE_DESKTOP"),
        .normal = INTERN("_NET_WM_WINDOW_TYPE_NORMAL"),
        .dialog = INTERN("_NET_WM_WINDOW_TYPE_DIALOG"),
        .state = INTERN("_NET_WM_STATE"),
        .sticky = INTERN("_NET_WM_STATE_STICKY"),
        .below = INTERN("_NET_WM_STATE_BELOW"),
        .skip_taskbar = INTERN("_NET_WM_STATE_SKIP_TASKBAR"),
        .skip_pager = INTERN("_NET_WM_STATE_SKIP_PAGER"),
        .fullscreen = INTERN("_NET_WM_STATE_FULLSCREEN"),
        .maximized_h = INTERN("_NET_WM_STATE_MAXIMIZED_HORZ"),
        .maximized_v = INTERN("_NET_WM_STATE_MAXIMIZED_VERT"),
        .hidden = INTERN("_NET_WM_STATE_HIDDEN"),
        .clients = INTERN("_NET_CLIENT_LIST"),
        .stacking = INTERN("_NET_CLIENT_LIST_STACKING"),
        .active_window = INTERN("_NET_ACTIVE_WINDOW"),
        .current_desktop = INTERN("_NET_CURRENT_DESKTOP"),
        .wm_desktop = INTERN("_NET_WM_DESKTOP"),
        .compositor = INTERN(selection),
        .pid = INTERN("_NET_WM_PID"),
        .bypass_compositor = INTERN("_NET_WM_BYPASS_COMPOSITOR"),
        .root_pixmap = INTERN("_XROOTPMAP_ID"),
    };
#undef INTERN

    app->managed = uses_muffin(app);
    vivid_x11_icons_init(app);
    major = 2;
    minor = 0;
    if (!XQueryExtension(display, "XInputExtension", &app->xi_opcode, &event, &error) ||
        XIQueryVersion(display, &major, &minor) != Success || major < 2) {
        app->xi_opcode = 0;
        vivid_client_warn("XI2 unavailable, wallpaper pointer interaction disabled");
    }
    select_pointer(app, app->root);
    XSelectInput(display, app->root,
                 StructureNotifyMask | SubstructureNotifyMask | PropertyChangeMask);
    return true;
}

void
vivid_x11_configure_window(VividX11Output* output)
{
    VividX11App* app = output->app;
    Display* display = app->display;
    Window window = output->window;
    VividX11Atoms* a = &app->atoms;
    XClassHint class_hint = { "vivid-x11-consumer", "VividWallpaper" };
    XWMHints hints = { .flags = InputHint, .input = False };
    XSetClassHint(display, window, &class_hint);
    XSetWMHints(display, window, &hints);
    XStoreName(display, window, "Vivid Wallpaper");
    Atom states[] = { a->below, a->sticky, a->skip_taskbar, a->skip_pager };
    unsigned long all_desktops = 0xffffffffUL;
    unsigned long pid = getpid();
    unsigned long keep_composited = 2;
    XSizeHints size = {
        .flags = USPosition | USSize,
        .x = output->base.x,
        .y = output->base.y,
        .width = output->base.configured_w,
        .height = output->base.configured_h,
    };
    XSetWMNormalHints(display, window, &size);
    XChangeProperty(display, window, a->type, XA_ATOM, 32, PropModeReplace,
                    (const unsigned char*)&a->desktop, 1);
    XChangeProperty(display, window, a->state, XA_ATOM, 32, PropModeReplace,
                    (const unsigned char*)states, sizeof(states) / sizeof(states[0]));
    XChangeProperty(display, window, a->wm_desktop, XA_CARDINAL, 32, PropModeReplace,
                    (const unsigned char*)&all_desktops, 1);
    XChangeProperty(display, window, a->pid, XA_CARDINAL, 32, PropModeReplace,
                    (const unsigned char*)&pid, 1);
    XChangeProperty(display, window, a->bypass_compositor, XA_CARDINAL, 32, PropModeReplace,
                    (const unsigned char*)&keep_composited, 1);
    XShapeCombineRectangles(display, window, ShapeInput, 0, 0, NULL, 0, ShapeSet, Unsorted);
    if (!app->managed || app->layer == VIVID_X11_BELOW)
        XLowerWindow(display, window);
}

static VividX11Output*
find_output(VividX11App* app, Window window)
{
    for (uint32_t i = 0; i < app->client.n_outputs; ++i) {
        if (app->outputs[i].window == window)
            return &app->outputs[i];
    }
    return NULL;
}

static Window
root_child(VividX11App* app, Window window)
{
    /* A reparenting WM such as xfwm4 lists the client in EWMH, but
     * XConfigureWindow needs its outer frame as a sibling. */
    for (unsigned int i = 0; window && i < 16; ++i) {
        Window root, parent, *children = NULL;
        unsigned int count;
        if (!XQueryTree(app->display, window, &root, &parent, &children, &count))
            return None;
        XFree(children);
        if (parent == app->root)
            return window;
        window = parent;
    }
    return None;
}

static void
stack_wallpapers(VividX11App* app, Window sibling)
{
    /* Keep the mapped outputs together, just above the desktop frame or
     * at the very bottom. Reissuing a restack on each ConfigureNotify can
     * cause a feedback loop with a reparenting WM or a second monitor. */
    Window root, parent, *children = NULL;
    unsigned count;
    if (!XQueryTree(app->display, app->root, &root, &parent, &children, &count))
        return;
    unsigned index = 0;
    if (sibling) {
        while (index < count && children[index] != sibling)
            ++index;
        if (index == count) {
            XFree(children);
            return;
        }
        ++index;
    }
    for (uint32_t i = 0; i < app->client.n_outputs; ++i) {
        VividX11Output* output = &app->outputs[i];
        if (!output->mapped)
            continue;
        if (index < count && children[index] == output->window) {
            ++index;
        } else if (sibling) {
            XWindowChanges stack = { .sibling = sibling, .stack_mode = Above };
            XConfigureWindow(app->display, output->window, CWSibling | CWStackMode, &stack);
        } else {
            XLowerWindow(app->display, output->window);
        }
        sibling = output->window;
    }
    XFree(children);
}

static void
add_window_flags(VividX11App* app, Window w, const XWindowAttributes* attrs, bool focused,
                 uint32_t* flags)
{
    VividX11Atoms* a = &app->atoms;
    unsigned long count;
    Atom* state = property(app->display, w, a->state, XA_ATOM, &count);
    bool horizontal = false, vertical = false, fullscreen = false, hidden = false;
    for (unsigned long i = 0; i < count; ++i) {
        horizontal |= state[i] == a->maximized_h;
        vertical |= state[i] == a->maximized_v;
        fullscreen |= state[i] == a->fullscreen;
        hidden |= state[i] == a->hidden;
    }
    XFree(state);
    int x, y;
    Window child;
    if (hidden || !XTranslateCoordinates(app->display, w, app->root, 0, 0, &x, &y, &child))
        return;
    for (uint32_t i = 0; i < app->client.n_outputs; ++i) {
        const VividClientOutput* output = app->client.outputs[i];
        if (x + attrs->width <= output->x || y + attrs->height <= output->y ||
            x >= output->x + output->configured_w || y >= output->y + output->configured_h)
            continue;
        flags[i] |= VIVID_WINDOW_FLAG_NON_MINIMIZED;
        if (focused)
            flags[i] |= VIVID_WINDOW_FLAG_FOCUSED;
        if (fullscreen) {
            flags[i] |= VIVID_WINDOW_FLAG_FULLSCREEN;
            flags[i] &= ~VIVID_WINDOW_FLAG_MAXIMIZED;
        } else if (horizontal && vertical && !(flags[i] & VIVID_WINDOW_FLAG_FULLSCREEN)) {
            flags[i] |= VIVID_WINDOW_FLAG_MAXIMIZED;
        }
    }
}

void
vivid_x11_update_windows(VividX11App* app)
{
    Display* display = app->display;
    VividX11Atoms* a = &app->atoms;
    app->windows_dirty = false;
    unsigned long count;
    Window* clients = property(display, app->root, a->stacking, XA_WINDOW, &count);
    const bool ordered = clients != NULL;
    if (!clients)
        clients = property(display, app->root, a->clients, XA_WINDOW, &count);
    Window active = first_value(display, app->root, a->active_window, XA_WINDOW, None);
    unsigned long workspace = first_value(display, app->root, a->current_desktop, XA_CARDINAL, 0);
    bool composited = XGetSelectionOwner(display, a->compositor) != None;
    Pixmap background = first_value(display, app->root, a->root_pixmap, XA_PIXMAP, None);
    bool mapped = false;
    for (uint32_t i = 0; i < app->client.n_outputs; ++i)
        mapped |= app->outputs[i].mapped;
    for (unsigned i = 0; i < VIVID_CLIENT_MAX_OUTPUTS; ++i)
        app->icons[i].seen = false;
    Window sibling = None;
    bool wallpaper_below = false;
    uint32_t flags[VIVID_CLIENT_MAX_OUTPUTS] = { 0 };
    for (unsigned long i = 0; i < count; ++i) {
        Window w = clients[i];
        VividX11Output* own = find_output(app, w);
        if (own) {
            wallpaper_below |= ordered && own->mapped;
            continue;
        }
        XWindowAttributes attrs;
        if (!XGetWindowAttributes(display, w, &attrs))
            continue;
        const long mask = StructureNotifyMask | PropertyChangeMask;
        if ((attrs.your_event_mask & mask) != mask)
            XSelectInput(display, w, mask);
        if (attrs.map_state != IsViewable)
            continue;
        Atom type = first_value(display, w, a->type, XA_ATOM, a->normal);
        if (type == a->desktop) {
            select_pointer(app, w);
            /* An opaque desktop hides lower windows. Muffin can also cull
             * the lower desktop while a foreground application is open. */
            if (app->layer == VIVID_X11_ABOVE ||
                (app->layer == VIVID_X11_AUTO &&
                 (app->managed || !composited || attrs.depth != 32))) {
                if (!app->managed)
                    sibling = root_child(app, w);
                if (mapped)
                    vivid_x11_icons_track(app, w, &attrs, background);
                /* A desktop click raises Nemo within Muffin's desktop
                 * layer. Muffin ignores a raise from our non-focusable
                 * window, but honors a lower of the upper desktop. Only
                 * request it when we see the reverse order in EWMH. */
                if (app->managed && wallpaper_below)
                    XLowerWindow(display, w);
            }
        } else if (type == a->normal || type == a->dialog) {
            unsigned long desktop = first_value(display, w, a->wm_desktop, XA_CARDINAL, workspace);
            if (desktop == workspace || desktop == 0xffffffffUL)
                add_window_flags(app, w, &attrs, w == active, flags);
        }
    }
    XFree(clients);

    if (mapped && (!app->managed || app->layer == VIVID_X11_BELOW))
        stack_wallpapers(app, sibling);
    if (!app->flags_sent || memcmp(app->flags, flags, sizeof(flags)) != 0) {
        memcpy(app->flags, flags, sizeof(flags));
        app->flags_sent = vivid_client_send_window_state(&app->client, flags);
    }
}

static bool
pointer_in_output(const VividX11Output* output, double x, double y)
{
    return output->mapped && x >= 0 && y >= 0 && x < output->base.configured_w &&
           y < output->base.configured_h;
}

static void
release_button(VividX11App* app, int button, uint64_t now)
{
    VividX11Button* held = &app->buttons[button - 1];
    VividX11Output* output = held->output;
    if (!output)
        return;
    held->output = NULL;
    vivid_client_send_pointer_button(&output->base, output->pointer_x, output->pointer_y,
                                     button, VIVID_DISPLAY_BUTTON_RELEASED, now);
}

int
vivid_x11_check_buttons(VividX11App* app)
{
    if (!app->button_check_usec)
        return -1;
    const uint64_t now = vivid_client_monotonic_usec();
    if (now < app->button_check_usec)
        return (int)((app->button_check_usec - now + 999) / 1000);

    /* A desktop manager's implicit grab can hide both motion and release.
     * Sample only devices whose presses we forwarded. XIQueryPointer on
     * the root identifies the outer frame, not the reparented desktop.
     * Keep the last desktop position while over another application. */
    app->button_check_usec = 0;
    for (int button = 1; button <= 3; ++button) {
        const VividX11Button* held = &app->buttons[button - 1];
        VividX11Output* output = held->output;
        if (!output)
            continue;
        Window root, child;
        double rx, ry, x, y;
        XIButtonState state = { 0 };
        XIModifierState mods;
        XIGroupState group;
        const bool same_screen = XIQueryPointer(app->display, held->device, app->root, &root,
                                                &child, &rx, &ry, &x, &y, &state, &mods, &group);
        if (same_screen && child == held->desktop_frame) {
            x = rx - output->base.x;
            y = ry - output->base.y;
            if (pointer_in_output(output, x, y) &&
                (x != output->pointer_x || y != output->pointer_y)) {
                output->pointer_x = x;
                output->pointer_y = y;
                vivid_client_send_pointer_motion(&output->base, x, y, now);
            }
        }
        if (same_screen && state.mask_len > 0 && XIMaskIsSet(state.mask, button))
            app->button_check_usec = now + BUTTON_CHECK_MS * 1000;
        else
            release_button(app, button, now);
        XFree(state.mask);
    }
    return app->button_check_usec ? BUTTON_CHECK_MS : -1;
}

static void
pointer_event(VividX11App* app, const XIDeviceEvent* event)
{
    if (event->event == app->root && event->child != None)
        return;
    for (uint32_t i = 0; i < app->client.n_outputs; ++i) {
        VividX11Output* output = &app->outputs[i];
        VividClientOutput* base = &output->base;
        double x = event->root_x - base->x;
        double y = event->root_y - base->y;
        if (!pointer_in_output(output, x, y))
            continue;
        uint64_t now = vivid_client_monotonic_usec();
        const int button = event->detail;
        const bool press = event->evtype == XI_ButtonPress;
        output->pointer_x = x;
        output->pointer_y = y;
        if (event->evtype == XI_Motion) {
            vivid_client_send_pointer_motion(base, x, y, now);
        } else if (button >= 1 && button <= 3) {
            VividX11Button* held = &app->buttons[button - 1];
            /* A quick second click can arrive before the first state check. */
            if (press || held->device == event->deviceid)
                release_button(app, button, now);
            if (press) {
                *held = (VividX11Button){
                    .output = output,
                    .desktop_frame = event->event == app->root ? None : root_child(app, event->event),
                    .device = event->deviceid,
                };
                if (!app->button_check_usec)
                    app->button_check_usec = now + BUTTON_CHECK_MS * 1000;
                vivid_client_send_pointer_button(base, x, y, button, VIVID_DISPLAY_BUTTON_PRESSED,
                                                 now);
            }
        } else if (press && button >= 4 && button <= 7) {
            const double delta = button == 4 || button == 6 ? -1.0 : 1.0;
            vivid_client_send_pointer_axis(base, x, y, button >= 6 ? delta : 0,
                                           button <= 5 ? delta : 0, VIVID_DISPLAY_AXIS_WHEEL, now);
        }
        break;
    }
}

void
vivid_x11_desktop_event(VividX11App* app, XEvent* event)
{
    VividX11Atoms* a = &app->atoms;
    if (app->damage_event && event->type == app->damage_event + XDamageNotify) {
        const XDamageNotifyEvent* damage = (const XDamageNotifyEvent*)event;
        for (unsigned i = 0; i < VIVID_CLIENT_MAX_OUTPUTS; ++i) {
            if (app->icons[i].damage == damage->damage)
                app->icons[i].dirty = true;
        }
        return;
    }
    switch (event->type) {
    case SelectionClear:
        if (event->xselectionclear.window == app->owner)
            app->client.running = false;
        break;
    case PropertyNotify: {
        Atom key = event->xproperty.atom;
        if (key == a->root_pixmap && event->xproperty.window == app->root) {
            /* Some managers repaint an existing pixmap in place. */
            for (unsigned i = 0; i < VIVID_CLIENT_MAX_OUTPUTS; ++i) {
                if (app->icons[i].window) {
                    app->icons[i].dirty = true;
                    app->icons[i].refresh = true;
                }
            }
            app->windows_dirty = true;
        } else if (key == a->clients || key == a->stacking || key == a->active_window ||
                   key == a->current_desktop || key == a->type || key == a->wm_desktop ||
                   key == a->state) {
            app->windows_dirty = true;
        }
        break;
    }
    case ConfigureNotify:
        if (event->xconfigure.window == app->root)
            app->layout_dirty = true;
        else if (!find_output(app, event->xconfigure.window))
            app->windows_dirty = true;
        break;
    case MapNotify:
    case UnmapNotify:
    case ReparentNotify:
        app->windows_dirty = true;
        break;
    case DestroyNotify:
        /* Destroying the drawable also destroys its server-side Damage
         * object. Drop the ID before processing a replacement desktop. */
        for (unsigned i = 0; i < VIVID_CLIENT_MAX_OUTPUTS; ++i) {
            if (app->icons[i].window == event->xdestroywindow.window)
                app->icons[i].damage = None;
        }
        app->windows_dirty = true;
        break;
    case Expose: {
        VividX11Output* output = find_output(app, event->xexpose.window);
        if (output && !event->xexpose.count)
            output->repaint = true;
        break;
    }
    case GenericEvent:
        if (app->xi_opcode && event->xcookie.extension == app->xi_opcode &&
            XGetEventData(app->display, &event->xcookie)) {
            int type = event->xcookie.evtype;
            if (type == XI_Motion || type == XI_ButtonPress || type == XI_ButtonRelease)
                pointer_event(app, event->xcookie.data);
            XFreeEventData(app->display, &event->xcookie);
        }
        break;
    }
}
