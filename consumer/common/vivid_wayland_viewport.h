/* SPDX-License-Identifier: GPL-2.0-only */
#pragma once

#include "vivid_wayland_direct.h"

#include <limits.h>
#include <wayland-client.h>

typedef struct {
    wl_fixed_t x, y, w, h;
    int32_t width, height;
    uint32_t transform;
} VividWaylandViewport;

/* display-v1 crops the original buffer, rotates clockwise, then mirrors in
 * display space. Wayland applies the inverse buffer transform before cropping.
 * Work with the two rounded edges of each interval, so a fractional crop at
 * the far edge cannot extend past the buffer and cause a protocol error. */
static inline bool
vivid_wayland_viewport(int width, int height, const VividWaylandRect* src,
                        const VividWaylandRect* dst, uint32_t transform,
                        VividWaylandViewport* out)
{
    if (!src || !dst || !out || transform > WL_OUTPUT_TRANSFORM_FLIPPED_270 ||
        width <= 0 || height <= 0 || width > INT32_MAX / 256 || height > INT32_MAX / 256 ||
        !(src->x >= 0 && src->y >= 0 && src->w > 0 && src->h > 0 &&
          src->x + src->w <= width && src->y + src->h <= height) ||
        dst->x != 0 || dst->y != 0 ||
        !(dst->w >= 1 && dst->w <= INT32_MAX && dst->h >= 1 && dst->h <= INT32_MAX) ||
        (int32_t)dst->w != dst->w || (int32_t)dst->h != dst->h)
        return false;

    wl_fixed_t x = wl_fixed_from_double(src->x), y = wl_fixed_from_double(src->y);
    wl_fixed_t w = wl_fixed_from_double(src->x + src->w) - x;
    wl_fixed_t h = wl_fixed_from_double(src->y + src->h) - y;
    if (w <= 0 || h <= 0)
        return false;

    wl_fixed_t bw = wl_fixed_from_int(width), bh = wl_fixed_from_int(height);
    for (uint32_t i = 0; i < (transform & 3u); ++i) {
        const wl_fixed_t old_x = x, old_w = w, old_bw = bw;
        x = bh - y - h;
        y = old_x;
        w = h;
        h = old_w;
        bw = bh;
        bh = old_bw;
    }
    if (transform & WL_OUTPUT_TRANSFORM_FLIPPED)
        x = bw - x - w;

    *out = (VividWaylandViewport) {
        .x = x, .y = y, .w = w, .h = h,
        .width = (int32_t)((transform & 1u) ? dst->h : dst->w),
        .height = (int32_t)((transform & 1u) ? dst->w : dst->h),
        .transform = transform,
    };
    return true;
}
