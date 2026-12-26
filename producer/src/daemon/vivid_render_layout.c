#include "vivid_render_layout.h"

static VividRenderSize
normalize_size(VividRenderSize size)
{
    size.width = MAX(size.width, 1u);
    size.height = MAX(size.height, 1u);
    return size;
}

VividFillMode
vivid_render_layout_fillmode_from_content_fit(gint content_fit)
{
    switch (CLAMP(content_fit, 1, 3)) {
    case 1:
        return VIVID_FILL_MODE_PRESERVE_ASPECT_CROP;
    case 2:
        return VIVID_FILL_MODE_PRESERVE_ASPECT_FIT;
    case 3:
        return VIVID_FILL_MODE_STRETCHED;
    default:
        return VIVID_FILL_MODE_PRESERVE_ASPECT_CROP;
    }
}

VividLayoutLocation
vivid_render_layout_location_from_preset(gint preset)
{
    static const VividLayoutLocation anchors[9] = {
        { 0.0, 0.0 },
        { 50.0, 0.0 },
        { 100.0, 0.0 },
        { 0.0, 50.0 },
        { 50.0, 50.0 },
        { 100.0, 50.0 },
        { 0.0, 100.0 },
        { 50.0, 100.0 },
        { 100.0, 100.0 },
    };

    if (preset < 0)
        return (VividLayoutLocation) { 50.0, 50.0 };

    const guint index = (guint)CLAMP(preset, 0, 8);
    return anchors[index];
}

const gchar*
vivid_render_layout_transform_string(guint32 wl_transform)
{
    switch (wl_transform) {
    case 1:
        return "90";
    case 2:
        return "180";
    case 3:
        return "270";
    case 4:
        return "flipped";
    case 5:
        return "flipped-90";
    case 6:
        return "flipped-180";
    case 7:
        return "flipped-270";
    case 0:
    default:
        return "normal";
    }
}

guint32
vivid_render_layout_transform_from_string(const gchar* text)
{
    if (!text || !*text)
        return 0;

    if (g_strcmp0(text, "90") == 0)
        return 1;
    if (g_strcmp0(text, "180") == 0)
        return 2;
    if (g_strcmp0(text, "270") == 0)
        return 3;
    if (g_strcmp0(text, "flipped") == 0)
        return 4;
    if (g_strcmp0(text, "flipped-90") == 0)
        return 5;
    if (g_strcmp0(text, "flipped-180") == 0)
        return 6;
    if (g_strcmp0(text, "flipped-270") == 0)
        return 7;

    return 0;
}

static void
set_full_texture(VividRenderSize tex_size, VividRenderRect* out_src)
{
    out_src->x = 0.0;
    out_src->y = 0.0;
    out_src->width = tex_size.width;
    out_src->height = tex_size.height;
}

static void
anchor_dst_rect(VividLayoutLocation location,
                gdouble             draw_width,
                gdouble             draw_height,
                gdouble             display_width,
                gdouble             display_height,
                VividRenderRect*    out_dst)
{
    const gdouble anchor_x = CLAMP(location.x, 0.0, 100.0) / 100.0;
    const gdouble anchor_y = CLAMP(location.y, 0.0, 100.0) / 100.0;
    out_dst->x = anchor_x * display_width - draw_width * anchor_x;
    out_dst->y = anchor_y * display_height - draw_height * anchor_y;
    out_dst->width = draw_width;
    out_dst->height = draw_height;
}

static void
compute_rects(VividFillMode       fillmode,
              VividLayoutLocation location,
              VividRenderSize     tex_size,
              VividRenderSize     display_size,
              VividRenderRect*    out_src,
              VividRenderRect*    out_dst)
{
    const gdouble tex_w = tex_size.width;
    const gdouble tex_h = tex_size.height;
    const gdouble disp_w = display_size.width;
    const gdouble disp_h = display_size.height;
    const gdouble tex_aspect = tex_w / tex_h;
    const gdouble disp_aspect = disp_w / disp_h;

    switch (fillmode) {
    case VIVID_FILL_MODE_STRETCHED:
        set_full_texture(tex_size, out_src);
        out_dst->x = 0.0;
        out_dst->y = 0.0;
        out_dst->width = disp_w;
        out_dst->height = disp_h;
        return;

    case VIVID_FILL_MODE_PRESERVE_ASPECT_FIT: {
        gdouble draw_w = disp_w;
        gdouble draw_h = disp_h;
        if (disp_aspect > tex_aspect) {
            draw_w = disp_h * tex_aspect;
        } else {
            draw_h = disp_w / tex_aspect;
        }
        set_full_texture(tex_size, out_src);
        anchor_dst_rect(location, draw_w, draw_h, disp_w, disp_h, out_dst);
        return;
    }

    case VIVID_FILL_MODE_CENTERED: {
        gdouble draw_w = MIN(tex_w, disp_w);
        gdouble draw_h = MIN(tex_h, disp_h);
        if (tex_w > disp_w || tex_h > disp_h) {
            if (tex_aspect > disp_aspect) {
                draw_w = disp_w;
                draw_h = disp_w / tex_aspect;
            } else {
                draw_h = disp_h;
                draw_w = disp_h * tex_aspect;
            }
            out_src->x = (tex_w - draw_w) * 0.5;
            out_src->y = (tex_h - draw_h) * 0.5;
            out_src->width = draw_w;
            out_src->height = draw_h;
        } else {
            out_src->x = 0.0;
            out_src->y = 0.0;
            out_src->width = tex_w;
            out_src->height = tex_h;
        }
        anchor_dst_rect(location, draw_w, draw_h, disp_w, disp_h, out_dst);
        return;
    }

    case VIVID_FILL_MODE_PRESERVE_ASPECT_CROP:
    default:
        set_full_texture(tex_size, out_src);
        out_dst->x = 0.0;
        out_dst->y = 0.0;
        out_dst->width = disp_w;
        out_dst->height = disp_h;
        if (tex_aspect > disp_aspect) {
            out_src->width = tex_h * disp_aspect;
            out_src->x = (tex_w - out_src->width) * 0.5;
        } else if (tex_aspect < disp_aspect) {
            out_src->height = tex_w / disp_aspect;
            out_src->y = (tex_h - out_src->height) * 0.5;
        }
        return;
    }
}

static gboolean
rect_equal(VividRenderRect a, VividRenderRect b)
{
    return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height;
}

gboolean
vivid_render_layout_update(VividRenderLayout*  layout,
                           VividFillMode       fillmode,
                           VividLayoutLocation location,
                           VividRenderSize     texture,
                           VividRenderSize     display,
                           guint32             transform)
{
    display = normalize_size(display);
    /* Consumers draw the destination rectangle before rotating about the
     * display center. Both mirrored and regular quarter turns swap axes. */
    const VividRenderSize canvas = (transform & 1u)
        ? (VividRenderSize) { display.height, display.width }
        : display;
    VividRenderLayout next = { .display = display, .transform = transform };
    compute_rects(fillmode, location, normalize_size(texture), canvas,
                  &next.source, &next.destination);

    const gboolean changed = layout->transform != next.transform ||
        layout->display.width != display.width || layout->display.height != display.height ||
        !rect_equal(layout->source, next.source) ||
        !rect_equal(layout->destination, next.destination);
    *layout = next;
    return changed;
}

void
vivid_render_layout_display_point_to_texture(const VividRenderLayout* layout,
                                             gdouble                  display_x,
                                             gdouble                  display_y,
                                             gdouble*                 out_tex_x,
                                             gdouble*                 out_tex_y)
{
    /* Undo the consumer's mirror and clockwise rotation in display pixels
     * before normalizing within the (possibly offset) destination rectangle. */
    const gdouble width = layout->display.width;
    const gdouble height = layout->display.height;
    const gdouble x = (layout->transform & 4u) ? width - display_x : display_x;
    const gdouble y = display_y;
    gdouble u = x;
    gdouble v = y;
    switch (layout->transform & 3u) {
    case 1:
        u = y;
        v = width - x;
        break;
    case 2:
        u = width - x;
        v = height - y;
        break;
    case 3:
        u = height - y;
        v = x;
        break;
    }

    const VividRenderRect* dst = &layout->destination;
    const VividRenderRect* src = &layout->source;
    const gdouble nx = (u - dst->x) / MAX(dst->width, 1.0);
    const gdouble ny = (v - dst->y) / MAX(dst->height, 1.0);
    *out_tex_x = src->x + CLAMP(nx, 0.0, 1.0) * src->width;
    *out_tex_y = src->y + CLAMP(ny, 0.0, 1.0) * src->height;
}

VividRenderSize
vivid_render_layout_clone_route_size(VividRenderSize        primary,
                                     const VividRenderSize* outputs,
                                     guint                  n_outputs,
                                     guint32                max_dimension)
{
    (void)outputs;
    (void)n_outputs;

    max_dimension = MAX(max_dimension, 1u);
    primary.width = CLAMP(primary.width, 1u, max_dimension);
    primary.height = CLAMP(primary.height, 1u, max_dimension);
    return primary;
}
