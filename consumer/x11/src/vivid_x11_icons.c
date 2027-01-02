#include "vivid_x11.h"

#include "vivid_client_log.h"

#include <X11/extensions/Xcomposite.h>
#include <X11/extensions/Xfixes.h>
#include <strings.h>

/*
 * Some desktop managers paint icons and wallpaper into the same X window.
 * Also, Muffin can omit all but the upper desktop actor when another window
 * is visible. Composite the icon layer into our own presentation in these
 * cases. The original desktop keeps all input and drag-and-drop handling.
 *
 * Only read the named pixmap of a recognized desktop window, never the
 * screen or an application window. XDamage limits updates to desktop changes.
 * Animation frames stay on the GPU and do not require X image transfers.
 */
void
vivid_x11_icons_init(VividX11App* app)
{
    int event, error, major, minor;
    if (app->layer != VIVID_X11_AUTO)
        return;
    if (!XCompositeQueryExtension(app->display, &event, &error) ||
        !XCompositeQueryVersion(app->display, &major, &minor) || (!major && minor < 2) ||
        !XFixesQueryExtension(app->display, &event, &error) ||
        !XDamageQueryExtension(app->display, &app->damage_event, &error)) {
        app->damage_event = 0;
        vivid_client_warn("desktop icon composition needs X Composite, Fixes and Damage");
    }
}

static bool
known_desktop(Display* display, Window window)
{
    XClassHint hint = { 0 };
    if (!XGetClassHint(display, window, &hint))
        return false;
    const bool match =
        hint.res_class &&
        (!strcasecmp(hint.res_class, "Xfdesktop") || !strcasecmp(hint.res_class, "Caja") ||
         !strcasecmp(hint.res_class, "Nemo-desktop") || !strcasecmp(hint.res_class, "Nemo"));
    XFree(hint.res_name);
    XFree(hint.res_class);
    return match;
}

void
vivid_x11_icons_track(VividX11App* app, Window window, const XWindowAttributes* attrs,
                      Pixmap background)
{
    if (!app->damage_event || (attrs->depth != 24 && attrs->depth != 32) ||
        attrs->visual->red_mask != 0xff0000 || attrs->visual->green_mask != 0xff00 ||
        attrs->visual->blue_mask != 0xff)
        return;
    VividX11Icons* source = NULL;
    for (unsigned i = 0; i < VIVID_CLIENT_MAX_OUTPUTS; ++i) {
        if (app->icons[i].window == window) {
            source = &app->icons[i];
            break;
        }
        if (!source && !app->icons[i].window)
            source = &app->icons[i];
    }
    if (!source)
        return;

    int x, y;
    Window child;
    if (!XTranslateCoordinates(app->display, window, app->root, 0, 0, &x, &y, &child))
        return;
    if (!source->window) {
        if (!known_desktop(app->display, window))
            return;
        /* Automatic redirection works for reparented desktop clients and
         * for Xfce sessions with compositing disabled. It does not take
         * over the compositor selection or redirect any other windows. */
        XCompositeRedirectWindow(app->display, window, CompositeRedirectAutomatic);
        source->window = window;
        source->damage = XDamageCreate(app->display, window, XDamageReportNonEmpty);
    }
    source->seen = true;
    if (source->x != x || source->y != y || source->width != attrs->width ||
        source->height != attrs->height || source->background != background) {
        source->x = x;
        source->y = y;
        source->width = attrs->width;
        source->height = attrs->height;
        source->depth = attrs->depth;
        source->background = background;
        source->refresh = true;
        source->dirty = true;
    }
}

static void
release_source(VividX11App* app, VividX11Icons* source)
{
    /* Nemo recreates its desktop windows during a mode switch. The WM
     * can drop a client from its list before we dispatch DestroyNotify.
     * A dead drawable has already released both server-side resources. */
    XWindowAttributes attrs;
    if (source->damage && XGetWindowAttributes(app->display, source->window, &attrs)) {
        XDamageDestroy(app->display, source->damage);
        XCompositeUnredirectWindow(app->display, source->window, CompositeRedirectAutomatic);
    }
    if (source->texture)
        glDeleteTextures(1, &source->texture);
    *source = (VividX11Icons){ 0 };
}

void
vivid_x11_icons_finish(VividX11App* app)
{
    for (unsigned i = 0; i < VIVID_CLIENT_MAX_OUTPUTS; ++i)
        release_source(app, &app->icons[i]);
}

static XImage*
read_pixels(Display* display, Pixmap pixmap, int x, int y, int width, int height)
{
    if (!pixmap)
        return NULL;
    XImage* image = XGetImage(display, pixmap, x, y, width, height, AllPlanes, ZPixmap);
    if (image && (image->bits_per_pixel != 32 || image->byte_order != LSBFirst ||
                  image->bytes_per_line != width * 4)) {
        XDestroyImage(image);
        return NULL;
    }
    return image;
}

bool
vivid_x11_icons_extract(VividX11Icons* source, uint32_t* pixels, const uint32_t* reference,
                        size_t count, bool full)
{
    if (full && !reference && source->depth == 24) {
        /* A label or drag selection can cover any single sample. Find a
         * majority color across the window, then verify it on all pixels
         * below before using it as a transparency key. */
        size_t votes = 0;
        for (size_t i = 0; i < count; i += count / 4096 + 1) {
            const uint32_t rgb = pixels[i] & 0xffffffu;
            if (!votes)
                source->solid = rgb;
            if (rgb == source->solid)
                ++votes;
            else
                --votes;
        }
    }
    size_t transparent = 0;
    for (size_t i = 0; i < count; ++i) {
        uint32_t pixel = pixels[i];
        if (source->depth == 24) {
            const uint32_t base = reference ? reference[i] : source->solid;
            pixel = ((pixel ^ base) & 0xffffffu) == 0 ? 0 : pixel | 0xff000000u;
        }
        transparent += (pixel >> 24) != 0xff;
        /* Convert X's native B,G,R,A bytes to GLES2's portable RGBA order. */
        pixels[i] = (pixel & 0xff00ff00u) | ((pixel & 0xffu) << 16) | ((pixel >> 16) & 0xffu);
    }

    /* A damage rectangle may be entirely inside an icon. Only change
     * the decision to show the layer on a full-window snapshot. Require
     * a close match when the only available reference is a color key. */
    if (!full)
        return source->visible;
    if (source->depth == 24 && !reference)
        return transparent > count * 9 / 10;
    return transparent > count / 2;
}

static bool
update_texture(VividX11App* app, VividX11Icons* source, XRectangle area)
{
    Display* display = app->display;
    /* An ARGB desktop may be mapped before its first transparent paint.
     * Recheck the whole pixmap on its first subsequent damage. */
    const bool full = source->refresh || (source->depth == 32 && !source->visible) ||
                      (area.width == source->width && area.height == source->height);
    if (full)
        area = (XRectangle){ 0, 0, source->width, source->height };
    if (!area.width || !area.height || area.x < 0 || area.y < 0 ||
        area.x + area.width > source->width || area.y + area.height > source->height)
        return source->visible;
    if (!full && !source->visible)
        return false;
    if (full) {
        GLint limit = 0;
        glGetIntegerv(GL_MAX_TEXTURE_SIZE, &limit);
        if (area.width > limit || area.height > limit)
            return false;
    }

    Pixmap pixmap = XCompositeNameWindowPixmap(display, source->window);
    XImage* image = read_pixels(display, pixmap, area.x, area.y, area.width, area.height);
    XFreePixmap(display, pixmap);
    if (!image)
        return false;

    /* Caja publishes the unadorned background pixmap. Some Xfdesktop
     * versions publish None. A plain solid background also gives an exact
     * color key. If neither matches, avoid copying a static photograph
     * over the entire animation. */
    XImage* background = NULL;
    if (source->depth == 24 && source->background) {
        background = read_pixels(display, source->background, source->x + area.x,
                                 source->y + area.y, area.width, area.height);
    }
    uint32_t* pixels = (uint32_t*)image->data;
    const uint32_t* reference = background ? (uint32_t*)background->data : NULL;
    const size_t count = (size_t)area.width * area.height;
    const bool visible = vivid_x11_icons_extract(source, pixels, reference, count, full);
    if (full && (visible != source->visible || source->refresh)) {
        if (visible)
            vivid_client_log("compositing desktop icons");
        else if (source->depth == 24)
            vivid_client_warn("cannot separate icons from the desktop image. "
                              "Select a solid desktop color to show icons");
    }
    if (visible) {
        if (!source->texture)
            glGenTextures(1, &source->texture);
        glBindTexture(GL_TEXTURE_2D, source->texture);
        if (full) {
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, area.width, area.height, 0, GL_RGBA,
                         GL_UNSIGNED_BYTE, pixels);
        } else {
            glTexSubImage2D(GL_TEXTURE_2D, 0, area.x, area.y, area.width, area.height, GL_RGBA,
                            GL_UNSIGNED_BYTE, pixels);
        }
        glBindTexture(GL_TEXTURE_2D, 0);
    }
    if (background)
        XDestroyImage(background);
    XDestroyImage(image);
    return visible;
}

void
vivid_x11_icons_dispatch(VividX11App* app)
{
    bool repaint = false;
    for (unsigned i = 0; i < VIVID_CLIENT_MAX_OUTPUTS; ++i) {
        VividX11Icons* source = &app->icons[i];
        if (!source->window)
            continue;
        if (!source->seen || !source->damage) {
            repaint |= source->visible;
            release_source(app, source);
        } else if (source->dirty) {
            /* Subtract before taking a snapshot. Changes made while we
             * upload it must trigger another notification. */
            XserverRegion region = XFixesCreateRegion(app->display, NULL, 0);
            XDamageSubtract(app->display, source->damage, None, region);
            XRectangle area = { 0 };
            int count;
            XFree(XFixesFetchRegionAndBounds(app->display, region, &count, &area));
            XFixesDestroyRegion(app->display, region);
            const bool visible = update_texture(app, source, area);
            repaint |= source->visible || visible;
            source->visible = visible;
            source->refresh = false;
            source->dirty = false;
        }
    }
    if (repaint) {
        for (unsigned i = 0; i < app->client.n_outputs; ++i)
            app->outputs[i].repaint = app->outputs[i].mapped;
    }
}

void
vivid_x11_icons_paint(VividX11Output* output)
{
    const VividClientOutput* base = &output->base;
    for (unsigned i = 0; i < VIVID_CLIENT_MAX_OUTPUTS; ++i) {
        const VividX11Icons* source = &output->app->icons[i];
        if (!source->visible)
            continue;
        const VividClientLayout layout = {
            .overlay = true,
            .dest = { source->x - base->x, source->y - base->y, source->width, source->height },
        };
        vivid_client_egl_draw_frame(&base->app->egl, source->texture, GL_TEXTURE_2D,
                                    base->configured_w, base->configured_h, source->width,
                                    source->height, &layout);
    }
}
