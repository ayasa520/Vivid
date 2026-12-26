#include "../vivid_render_layout.h"

static void
assert_pointer(const VividRenderLayout* layout, gdouble x, gdouble y, gdouble tx, gdouble ty)
{
    gdouble u, v;
    vivid_render_layout_display_point_to_texture(layout, x, y, &u, &v);
    g_assert_cmpfloat_with_epsilon(u, tx, 1e-6);
    g_assert_cmpfloat_with_epsilon(v, ty, 1e-6);
}

static void
test_transform(void)
{
    const VividRenderSize texture = { 320, 180 };
    const VividRenderSize display = { 800, 480 };
    const VividLayoutLocation center = { 50, 50 };
    /* Physical positions of the same texture point after each transform. */
    const struct { const gchar* name; gdouble x, y; } cases[] = {
        { "normal",      200,  96 },
        { "90",          640, 120 },
        { "180",         600, 384 },
        { "270",         160, 360 },
        { "flipped",     600,  96 },
        { "flipped-90",  160, 120 },
        { "flipped-180", 200, 384 },
        { "flipped-270", 640, 360 },
    };
    VividRenderLayout layout = { 0 };
    for (guint i = 0; i < G_N_ELEMENTS(cases); i++) {
        const guint32 transform = vivid_render_layout_transform_from_string(cases[i].name);
        g_assert_cmpstr(vivid_render_layout_transform_string(transform), ==, cases[i].name);
        g_assert_true(vivid_render_layout_update(&layout, VIVID_FILL_MODE_STRETCHED,
                                                 center, texture, display, transform));
        g_assert_false(vivid_render_layout_update(&layout, VIVID_FILL_MODE_STRETCHED,
                                                  center, texture, display, transform));
        g_assert_cmpfloat(layout.destination.width, ==, (i % 2) ? 480 : 800);
        g_assert_cmpfloat(layout.destination.height, ==, (i % 2) ? 800 : 480);
        assert_pointer(&layout, cases[i].x, cases[i].y, 80, 36);
    }
}

static void
test_rotated_aspect(void)
{
    const VividRenderSize texture = { 1600, 900 };
    const VividRenderSize display = { 600, 800 };
    const VividLayoutLocation bottom = { 50, 100 };
    VividRenderLayout layout = { 0 };
    vivid_render_layout_update(&layout, VIVID_FILL_MODE_PRESERVE_ASPECT_CROP,
                               bottom, texture, display, 1);
    g_assert_cmpfloat(layout.source.x, ==, 200);
    g_assert_cmpfloat(layout.source.width, ==, 1200);
    assert_pointer(&layout, 0, 0, 200, 900);
    assert_pointer(&layout, 600, 800, 1400, 0);

    vivid_render_layout_update(&layout, VIVID_FILL_MODE_PRESERVE_ASPECT_FIT,
                               bottom, texture, display, 1);
    g_assert_cmpfloat(layout.destination.y, ==, 150);
    g_assert_cmpfloat(layout.destination.height, ==, 450);
    assert_pointer(&layout, 225, 400, 800, 450);
    assert_pointer(&layout, 550, 400, 800, 0);
}

int
main(int argc, char** argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/render-layout/transform", test_transform);
    g_test_add_func("/render-layout/rotated-aspect", test_rotated_aspect);
    return g_test_run();
}
