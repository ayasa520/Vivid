#include "vivid_x11.h"

#include <X11/Xatom.h>
#include <X11/extensions/XTest.h>
#include <X11/extensions/shape.h>
#include <json-c/json.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#undef NDEBUG
#include <assert.h>

static void
test_icons(void)
{
    /* Nemo supplies premultiplied ARGB. Preserve its partial alpha while
     * converting little-endian BGRA bytes to the GLES texture order. */
    VividX11Icons source = { .depth = 32 };
    uint32_t transparent[] = { 0, 0x80302010, 0, 0xff123456 };
    assert(vivid_x11_icons_extract(&source, transparent, NULL, 4, true));
    assert(transparent[1] == 0x80102030 && transparent[3] == 0xff563412);

    source.depth = 24;
    const uint32_t wallpaper[] = { 0x012345, 0x123456, 0x234567, 0x345678 };
    uint32_t opaque[] = { 0x012345, 0xffffff, 0x234567, 0x345678 };
    assert(vivid_x11_icons_extract(&source, opaque, wallpaper, 4, true));
    assert(opaque[0] == 0 && opaque[1] == 0xffffffffu && opaque[2] == 0 && opaque[3] == 0);

    /* Xfdesktop may omit the background pixmap. An icon in the center
     * must not become the color key, even for a one-row damage region. */
    uint32_t solid[32];
    for (unsigned i = 0; i < 32; ++i)
        solid[i] = 0x123456;
    solid[16] = 0x102030;
    assert(vivid_x11_icons_extract(&source, solid, NULL, 32, true));
    assert(source.solid == 0x123456 && solid[0] == 0 && solid[16] == 0xff302010);
    source.visible = true;
    uint32_t changed = 0x112233;
    assert(vivid_x11_icons_extract(&source, &changed, NULL, 1, false));
    assert(changed == 0xff332211);
    uint32_t picture[] = { 0x010203, 0x020304, 0x030405 };
    assert(!vivid_x11_icons_extract(&source, picture, NULL, 3, true));
}

static void
test_monitors(VividX11App* app)
{
    Display* display = app->display;
    VividX11Monitor monitors[VIVID_CLIENT_MAX_OUTPUTS];
    vivid_x11_watch_monitors(app);
    assert(app->randr_event);
    assert(vivid_x11_monitors(app, monitors) == 1);
    XRRScreenResources* resources = XRRGetScreenResourcesCurrent(display, app->root);
    assert(resources && resources->noutput == 1);
    const int half = monitors[0].width / 2;
    XRRMonitorInfo left = {
        .name = XInternAtom(display, "left", False),
        .width = half,
        .height = monitors[0].height,
        .mwidth = 160,
        .mheight = 200,
        .noutput = 1,
        .outputs = resources->outputs,
    };
    XRRMonitorInfo right = left;
    right.name = XInternAtom(display, "right", False);
    right.noutput = 0;
    right.outputs = NULL;
    right.x = half;
    right.primary = True;
    XRRSetMonitor(display, app->root, &left);
    XRRSetMonitor(display, app->root, &right);
    assert(vivid_x11_monitors(app, monitors) == 2);
    assert(!strcmp(monitors[0].name, "right") && monitors[0].primary);
    assert(monitors[0].x == half && monitors[0].width == half);
    assert(!strcmp(monitors[1].name, "left") && monitors[1].x == 0);

    XRRMonitorInfo clone = right;
    clone.primary = False;
    clone.name = XInternAtom(display, "clone", False);
    XRRSetMonitor(display, app->root, &clone);
    assert(vivid_x11_monitors(app, monitors) == 2);
    assert(!strcmp(monitors[0].name, "right"));
    XRRDeleteMonitor(display, app->root, clone.name);
    XRRDeleteMonitor(display, app->root, left.name);
    XRRDeleteMonitor(display, app->root, right.name);
    XRRFreeScreenResources(resources);
    assert(vivid_x11_monitors(app, monitors) == 1);
    assert(monitors[0].width == 2 * half);
}

static void
set_property(Display* display, Window window, Atom name, Atom type, const unsigned long* data,
             int length)
{
    XChangeProperty(display, window, name, type, 32, PropModeReplace, (const unsigned char*)data,
                    length);
}

static void
check_stack(VividX11App* app, Window bottom, Window middle, Window top)
{
    Window root, parent, *children;
    unsigned n;
    assert(XQueryTree(app->display, app->root, &root, &parent, &children, &n));
    int low = -1, mid = -1, high = -1;
    for (unsigned i = 0; i < n; ++i) {
        if (children[i] == bottom)
            low = (int)i;
        if (children[i] == middle)
            mid = (int)i;
        if (children[i] == top)
            high = (int)i;
    }
    XFree(children);
    assert(low >= 0 && low < mid && mid < high);
}

static VividDisplayRecvState
receive(int fd, uint16_t opcode)
{
    VividDisplayRecvState frame;
    vivid_display_recv_state_init(&frame);
    assert(vivid_display_recv_frame_nonblocking(fd, &frame) == VIVID_DISPLAY_CODEC_FRAME_DONE);
    assert(frame.opcode == opcode);
    return frame;
}

static void
check_flags(VividX11App* app, int fd, uint32_t expected)
{
    vivid_x11_update_windows(app);
    VividDisplayRecvState frame = receive(fd, VIVID_DISPLAY_REQ_WINDOW_STATE);
    json_tokener* parser = json_tokener_new();
    json_object* json = json_tokener_parse_ex(parser, (const char*)frame.body, (int)frame.body_len);
    assert(json && !strcmp(json_object_get_string(json_object_object_get(json, "source")), "x11"));
    json_object* displays = json_object_object_get(json, "displays");
    json_object* facts = json_object_object_get(displays, "monitor");
    assert(facts && json_object_get_int64(json_object_object_get(facts, "flags")) == expected);
    json_object_put(json);
    json_tokener_free(parser);
    vivid_display_recv_state_clear(&frame);
}

static void
dispatch_events(VividX11App* app)
{
    XSync(app->display, False);
    while (XPending(app->display)) {
        XEvent event;
        XNextEvent(app->display, &event);
        vivid_x11_desktop_event(app, &event);
    }
}

static void
check_motion(int fd, double expected_x, double expected_y)
{
    VividDisplayRecvState frame = receive(fd, VIVID_DISPLAY_REQ_POINTER_MOTION);
    uint32_t output;
    double x, y;
    uint64_t time;
    assert(vivid_display_pointer_motion_body_read(frame.body, frame.body_len, &output, &x, &y,
                                                  &time) == 0);
    assert(output == 7 && x == expected_x && y == expected_y && time > 0);
    vivid_display_recv_state_clear(&frame);
}

static void
check_button(int fd, uint32_t button, uint32_t state, double expected_x, double expected_y)
{
    VividDisplayRecvState frame = receive(fd, VIVID_DISPLAY_REQ_POINTER_BUTTON);
    uint32_t output, actual_button, actual_state;
    double x, y;
    uint64_t time;
    assert(vivid_display_pointer_button_body_read(frame.body, frame.body_len, &output, &x, &y,
                                                  &actual_button, &actual_state, &time) == 0);
    assert(output == 7 && x == expected_x && y == expected_y && time > 0);
    assert(button == actual_button && state == actual_state);
    vivid_display_recv_state_clear(&frame);
}

static int
sample_during_grab(VividX11App* app)
{
    /* Discard the events xfdesktop would have received exclusively and
     * advance the check without depending on the wall clock. */
    XSync(app->display, True);
    app->button_check_usec = 1;
    return vivid_x11_check_buttons(app);
}

static void
check_pointer(VividX11App* app, int fd, Window frame)
{
    Display* display = app->display;
    XWarpPointer(display, None, app->root, 0, 0, 0, 0, 123, 94);
    Window root, child;
    int x, y, relative_x, relative_y;
    unsigned mask;
    assert(
        XQueryPointer(display, app->root, &root, &child, &x, &y, &relative_x, &relative_y, &mask));
    assert(child == frame);
    dispatch_events(app);
    check_motion(fd, 103, 84);

    struct pollfd peer = { .fd = fd, .events = POLLIN };
    assert(vivid_x11_check_buttons(app) == -1);
    for (unsigned button = 1; button <= 3; ++button) {
        assert(XTestFakeButtonEvent(display, button, True, CurrentTime));
        dispatch_events(app);
        check_button(fd, button, VIVID_DISPLAY_BUTTON_PRESSED, 103, 84);
        app->button_check_usec = 1;
        assert(vivid_x11_check_buttons(app) > 0);
        assert(poll(&peer, 1, 0) == 0);

        assert(XTestFakeButtonEvent(display, button, False, CurrentTime));
        XSync(display, False);
        /* On the first click the server has released the button but the
         * consumer has seen no release event. Deliver the queued event late
         * to verify it cannot send a second release. */
        if (button != 1)
            dispatch_events(app);
        app->button_check_usec = 1;
        assert(vivid_x11_check_buttons(app) == -1);
        check_button(fd, button, VIVID_DISPLAY_BUTTON_RELEASED, 103, 84);
        dispatch_events(app);
        assert(poll(&peer, 1, 0) == 0);
    }

    /* Recover each new desktop position once, even with a WM frame and
     * an output whose origin differs from the root's. */
    assert(XTestFakeButtonEvent(display, 1, True, CurrentTime));
    dispatch_events(app);
    check_button(fd, 1, VIVID_DISPLAY_BUTTON_PRESSED, 103, 84);
    XWarpPointer(display, None, app->root, 0, 0, 0, 0, 160, 120);
    assert(sample_during_grab(app) > 0);
    check_motion(fd, 140, 110);
    assert(sample_during_grab(app) > 0);
    assert(poll(&peer, 1, 0) == 0);

    /* A final move and release can both happen between two checks. */
    XWarpPointer(display, None, app->root, 0, 0, 0, 0, 190, 140);
    assert(XTestFakeButtonEvent(display, 1, False, CurrentTime));
    assert(sample_during_grab(app) == -1);
    check_motion(fd, 170, 130);
    check_button(fd, 1, VIVID_DISPLAY_BUTTON_RELEASED, 170, 130);

    /* Crossing an application must not send its coordinates to the wallpaper. */
    assert(XTestFakeButtonEvent(display, 1, True, CurrentTime));
    dispatch_events(app);
    check_button(fd, 1, VIVID_DISPLAY_BUTTON_PRESSED, 170, 130);
    XWarpPointer(display, None, app->root, 0, 0, 0, 0, 40, 35);
    assert(sample_during_grab(app) > 0);
    assert(poll(&peer, 1, 0) == 0);
    assert(XTestFakeButtonEvent(display, 1, False, CurrentTime));
    assert(sample_during_grab(app) == -1);
    check_button(fd, 1, VIVID_DISPLAY_BUTTON_RELEASED, 170, 130);

    /* A root event over an application must not reach the wallpaper. */
    XWarpPointer(display, None, app->root, 0, 0, 0, 0, 41, 35);
    dispatch_events(app);
    assert(poll(&peer, 1, 0) == 0);
}

static void
test_desktop(VividX11App* app)
{
    Display* display = app->display;
    const VividX11Atoms* a = &app->atoms;
    const Window root = app->root;
    const int width = DisplayWidth(display, app->screen);
    const int height = DisplayHeight(display, app->screen);
    /* Model a reparented desktop, an overlapping application, and an
     * override-redirect wallpaper. Only the inner client is listed in EWMH. */
    Window frame = XCreateSimpleWindow(display, root, 0, 0, width, height, 0, 0, 0);
    Window desktop = XCreateSimpleWindow(display, frame, 0, 0, width, height, 0, 0, 0);
    Window normal = XCreateSimpleWindow(display, root, 15, 20, 70, 40, 0, 0, 0);
    XClassHint hint = { "xfdesktop", "Xfdesktop" };
    XSetClassHint(display, desktop, &hint);
    set_property(display, desktop, a->type, XA_ATOM, &a->desktop, 1);
    Window clients[] = { desktop, normal };
    set_property(display, root, a->stacking, XA_WINDOW, clients, 2);
    set_property(display, root, a->active_window, XA_WINDOW, &normal, 1);
    XMapWindow(display, frame);
    XMapWindow(display, desktop);
    XMapWindow(display, normal);

    VividX11Output* output = &app->outputs[0];
    vivid_client_output_init(&app->client, &output->base, 0);
    output->app = app;
    output->base.x = 20;
    output->base.y = 10;
    output->base.configured_w = width - output->base.x;
    output->base.configured_h = height - output->base.y;
    output->base.configured = output->base.registered = true;
    output->base.producer_output_id = 7;
    strcpy(output->base.name, "monitor");
    XSetWindowAttributes attrs = { .override_redirect = True };
    output->window =
        XCreateWindow(display, root, 20, 10, width - 20, height - 10, 0, CopyFromParent,
                      InputOutput, CopyFromParent, CWOverrideRedirect, &attrs);
    vivid_x11_configure_window(output);
    XMapWindow(display, output->window);
    output->mapped = true;
    XWMHints* wm_hints = XGetWMHints(display, output->window);
    assert(wm_hints && (wm_hints->flags & InputHint) && !wm_hints->input);
    XFree(wm_hints);
    int n, order;
    XFree(XShapeGetRectangles(display, output->window, ShapeInput, &n, &order));
    assert(n == 0);

    int pair[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0, pair) == 0);
    app->client.producer_fd = pair[0];
    app->client.handshake_complete = true;
    const uint32_t visible = VIVID_WINDOW_FLAG_NON_MINIMIZED | VIVID_WINDOW_FLAG_FOCUSED;
    check_flags(app, pair[1], visible);
    check_stack(app, frame, output->window, normal);
    assert(app->icons[0].window == desktop && app->icons[0].damage);
    check_pointer(app, pair[1], frame);
    Atom states[] = { a->maximized_h, a->maximized_v, a->fullscreen };
    set_property(display, normal, a->state, XA_ATOM, states, 2);
    check_flags(app, pair[1], visible | VIVID_WINDOW_FLAG_MAXIMIZED);
    set_property(display, normal, a->state, XA_ATOM, states, 3);
    check_flags(app, pair[1], visible | VIVID_WINDOW_FLAG_FULLSCREEN);
    set_property(display, normal, a->state, XA_ATOM, &a->hidden, 1);
    check_flags(app, pair[1], 0);
    app->layer = VIVID_X11_BELOW;
    vivid_x11_update_windows(app);
    check_stack(app, output->window, frame, normal);
    XDestroyWindow(display, desktop);
    dispatch_events(app);
    assert(!app->icons[0].damage);
    vivid_x11_icons_finish(app);
    vivid_client_disconnect(&app->client, false);
    close(pair[1]);
}

int
main(void)
{
    /* These tests own the virtual root window and its monitor definitions. */
    assert(getenv("VIVID_TEST_XVFB"));
    VividX11App app = { .display = XOpenDisplay(NULL) };
    assert(app.display);
    app.screen = DefaultScreen(app.display);
    app.root = RootWindow(app.display, app.screen);
    assert(XInternAtom(app.display, "_NET_SUPPORTING_WM_CHECK", True) == None);
    vivid_client_init(&app.client, (VividClientOps){ 0 });
    assert(vivid_x11_desktop_init(&app));
    assert(!app.managed && app.xi_opcode != 0);
    VividX11App duplicate = { .display = app.display, .screen = app.screen, .root = app.root };
    assert(!vivid_x11_desktop_init(&duplicate));
    test_icons();
    test_monitors(&app);
    test_desktop(&app);
    XCloseDisplay(app.display);
    return 0;
}
