#include "vivid_x11.h"

#include "vivid_client_log.h"
#include "vivid_client_util.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

void
vivid_x11_watch_monitors(VividX11App* app)
{
    int error, major, minor;
    if (!XRRQueryExtension(app->display, &app->randr_event, &error) ||
        !XRRQueryVersion(app->display, &major, &minor) || major < 1 || (major == 1 && minor < 5)) {
        app->randr_event = 0;
        vivid_client_warn("RandR 1.5 unavailable, using the entire X screen");
        return;
    }
    XRRSelectInput(app->display, app->root,
                   RRScreenChangeNotifyMask | RRCrtcChangeNotifyMask | RROutputChangeNotifyMask |
                       RRResourceChangeNotifyMask);
}

static int
monitor_refresh(Display* display, XRRScreenResources* resources, const XRRMonitorInfo* monitor)
{
    if (!resources)
        return 0;
    for (int i = 0; i < monitor->noutput; ++i) {
        XRROutputInfo* info = XRRGetOutputInfo(display, resources, monitor->outputs[i]);
        if (!info)
            continue;
        RRCrtc crtc = info->crtc;
        XRRFreeOutputInfo(info);
        if (crtc == None)
            continue;
        XRRCrtcInfo* current = XRRGetCrtcInfo(display, resources, crtc);
        if (!current)
            continue;
        RRMode id = current->mode;
        XRRFreeCrtcInfo(current);
        for (int j = 0; j < resources->nmode; ++j) {
            const XRRModeInfo* mode = &resources->modes[j];
            if (mode->id != id || !mode->hTotal || !mode->vTotal || !mode->dotClock)
                continue;
            double mhz = (double)mode->dotClock * 1000.0 / mode->hTotal / mode->vTotal;
            if (mode->modeFlags & RR_DoubleScan)
                mhz /= 2.0;
            if (mode->modeFlags & RR_Interlace)
                mhz *= 2.0;
            return (int)lround(mhz);
        }
    }
    return 0;
}

static int
compare_monitors(const void* a, const void* b)
{
    const VividX11Monitor* left = a;
    const VividX11Monitor* right = b;
    if (left->primary != right->primary)
        return left->primary ? -1 : 1;
    if (left->x != right->x)
        return left->x < right->x ? -1 : 1;
    if (left->y != right->y)
        return left->y < right->y ? -1 : 1;
    return strcmp(left->name, right->name);
}

uint32_t
vivid_x11_monitors(VividX11App* app, VividX11Monitor* monitors)
{
    /* A RandR monitor may group cloned connectors. Its rectangle is already
     * in root coordinates after rotation and scaling, exactly like an X window.
     * Keep virtual monitors (no connector) and collapse coincident clones. */
    Display* display = app->display;
    int count = 0;
    XRRMonitorInfo* info =
        app->randr_event ? XRRGetMonitors(display, app->root, True, &count) : NULL;
    XRRScreenResources* resources = info ? XRRGetScreenResourcesCurrent(display, app->root) : NULL;
    uint32_t n = 0;
    for (int i = 0; info && i < count; ++i) {
        if (info[i].width <= 0 || info[i].height <= 0)
            continue;
        VividX11Monitor monitor = {
            .x = info[i].x,
            .y = info[i].y,
            .width = info[i].width,
            .height = info[i].height,
            .primary = info[i].primary,
            .refresh_mhz = monitor_refresh(display, resources, &info[i]),
        };
        char* name = info[i].name != None ? XGetAtomName(display, info[i].name) : NULL;
        if (name && *name)
            vivid_client_strlcpy(monitor.name, name, sizeof(monitor.name));
        else
            snprintf(monitor.name, sizeof(monitor.name), "X11-%d-%d", app->screen, i);
        XFree(name);
        uint32_t slot = 0;
        for (; slot < n; ++slot) {
            const VividX11Monitor* old = &monitors[slot];
            if (old->x == monitor.x && old->y == monitor.y && old->width == monitor.width &&
                old->height == monitor.height)
                break;
        }
        if (slot == VIVID_CLIENT_MAX_OUTPUTS) {
            vivid_client_warn("ignoring extra monitor %s", monitor.name);
            continue;
        }
        if (slot == n)
            monitors[n++] = monitor;
        else if (compare_monitors(&monitor, &monitors[slot]) < 0)
            monitors[slot] = monitor;
    }
    if (resources)
        XRRFreeScreenResources(resources);
    if (info)
        XRRFreeMonitors(info);

    if (!n) {
        XWindowAttributes root;
        if (!XGetWindowAttributes(display, app->root, &root))
            return 0;
        monitors[0] = (VividX11Monitor){
            .width = root.width,
            .height = root.height,
            .primary = true,
        };
        snprintf(monitors[0].name, sizeof(monitors[0].name), "X11-%d", app->screen);
        return 1;
    }
    qsort(monitors, n, sizeof(*monitors), compare_monitors);
    return n;
}
