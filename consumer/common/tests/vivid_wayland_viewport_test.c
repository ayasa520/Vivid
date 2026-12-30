/* SPDX-License-Identifier: GPL-2.0-only */
#include "vivid_wayland_viewport.h"

#include <glib.h>
#include <math.h>

static void
test_transform_crop(void)
{
    /* Unequal, off-center edges distinguish the two rotation directions
     * and mirroring before versus after a quarter turn. */
    const VividWaylandRect crop = { 10, 7, 32, 18 };
    const VividWaylandRect destination = { 0, 0, 160, 90 };
    const int origin[][2] = {
        { 10, 7 }, { 35, 10 }, { 58, 35 }, { 7, 58 },
        { 58, 7 }, { 7, 10 }, { 10, 35 }, { 35, 58 },
    };
    for (uint32_t i = 0; i < G_N_ELEMENTS(origin); ++i) {
        VividWaylandViewport result;
        g_assert_true(vivid_wayland_viewport(100, 60, &crop, &destination, i, &result));
        g_assert_cmpint(result.x, ==, wl_fixed_from_int(origin[i][0]));
        g_assert_cmpint(result.y, ==, wl_fixed_from_int(origin[i][1]));
        g_assert_cmpint(result.w, ==, wl_fixed_from_int(i & 1 ? 18 : 32));
        g_assert_cmpint(result.h, ==, wl_fixed_from_int(i & 1 ? 32 : 18));
        g_assert_cmpint(result.width, ==, i & 1 ? 90 : 160);
        g_assert_cmpint(result.height, ==, i & 1 ? 160 : 90);
        g_assert_cmpuint(result.transform, ==, i);
    }
}

static void
test_viewport_bounds(void)
{
    VividWaylandRect src = { 0.1, 0.5, 99.9, 59.5 };
    VividWaylandRect dst = { 0, 0, 80, 48 };
    VividWaylandViewport result;
    g_assert_true(vivid_wayland_viewport(100, 60, &src, &dst, 0, &result));
    g_assert_cmpint(result.x + result.w, ==, wl_fixed_from_int(100));
    g_assert_cmpint(result.y + result.h, ==, wl_fixed_from_int(60));
    g_assert_false(vivid_wayland_viewport(100, 60, &src, &dst, 8, &result));
    g_assert_false(vivid_wayland_viewport(INT32_MAX, 60, &src, &dst, 0, &result));
    dst.w = 79.5;
    g_assert_false(vivid_wayland_viewport(100, 60, &src, &dst, 0, &result));
    dst.w = 80;
    src.w = 100;
    g_assert_false(vivid_wayland_viewport(100, 60, &src, &dst, 0, &result));
    src.w = 0.0001;
    g_assert_false(vivid_wayland_viewport(100, 60, &src, &dst, 0, &result));
    src.x = NAN;
    g_assert_false(vivid_wayland_viewport(100, 60, &src, &dst, 0, &result));
}

int
main(int argc, char** argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/wayland/viewport/transform-crop", test_transform_crop);
    g_test_add_func("/wayland/viewport/bounds", test_viewport_bounds);
    return g_test_run();
}
