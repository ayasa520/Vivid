#include "vivid_x11.h"

#include "vivid_client_util.h"

#include <X11/Xlib-xcb.h>
#include <stdlib.h>
#include <xcb/present.h>

#define PRESENT_TIMEOUT_USEC 2000000

void
vivid_x11_present_init(VividX11Output* output)
{
    xcb_connection_t* conn = XGetXCBConnection(output->app->display);
    const xcb_query_extension_reply_t* ext = xcb_get_extension_data(conn, &xcb_present_id);
    if (!ext || !ext->present)
        return;

    /* A dedicated event ID keeps the EGL driver's Present notifications
     * separate from ours. Xlib continues to own the normal event queue. */
    const xcb_present_event_t id = xcb_generate_id(conn);
    output->present_events = xcb_register_for_special_xge(conn, &xcb_present_id, id, NULL);
    if (!output->present_events)
        return;
    xcb_void_cookie_t cookie = xcb_present_select_input_checked(
        conn, id, output->window, XCB_PRESENT_EVENT_MASK_COMPLETE_NOTIFY);
    xcb_generic_error_t* error = xcb_request_check(conn, cookie);
    if (error) {
        free(error);
        vivid_x11_present_finish(output);
        return;
    }

    /* A nested Xwayland screen can be hidden before the first frame.
     * Its DRI3 swaps need pacing immediately. On native X11, wait for
     * evidence that the EGL driver actually uses the Present extension. */
    int opcode, event_base, error_base;
    output->pace_swaps = XQueryExtension(output->app->display, "XWAYLAND", &opcode, &event_base,
                                          &error_base);
}

void
vivid_x11_present_finish(VividX11Output* output)
{
    /* Destroying the window also frees its server-side event selection. */
    if (output->present_events) {
        xcb_unregister_for_special_event(XGetXCBConnection(output->app->display),
                                         output->present_events);
        output->present_events = NULL;
    }
    output->pace_swaps = false;
    output->swap_pending_since = 0;
}

void
vivid_x11_present_submitted(VividX11Output* output)
{
    if (output->pace_swaps)
        output->swap_pending_since = vivid_client_monotonic_usec();
}

bool
vivid_x11_present_ready(VividX11Output* output, int* timeout_ms)
{
    if (!output->present_events)
        return true;

    xcb_connection_t* conn = XGetXCBConnection(output->app->display);
    xcb_generic_event_t* event;
    while ((event = xcb_poll_for_special_event(conn, output->present_events))) {
        const xcb_present_complete_notify_event_t* complete = (const void*)event;
        if (complete->event_type == XCB_PRESENT_COMPLETE_NOTIFY &&
            complete->kind == XCB_PRESENT_COMPLETE_KIND_PIXMAP) {
            output->pace_swaps = true;
            output->swap_pending_since = 0;
        }
        free(event);
    }
    if (!output->swap_pending_since)
        return true;

    /* A hidden X screen can deliver completions only once per second.
     * Keep replacing the private texture and releasing producer slots
     * while the window waits. Recover if a driver changes presentation
     * paths and stops sending completions altogether. */
    const uint64_t age = vivid_client_monotonic_usec() - output->swap_pending_since;
    if (age >= PRESENT_TIMEOUT_USEC) {
        output->pace_swaps = false;
        output->swap_pending_since = 0;
        return true;
    }
    const int remaining = (int)((PRESENT_TIMEOUT_USEC - age + 999) / 1000);
    if (*timeout_ms < 0 || remaining < *timeout_ms)
        *timeout_ms = remaining;
    return false;
}
