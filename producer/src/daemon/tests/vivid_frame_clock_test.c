#include "../vivid_frame_clock.h"

static void
test_deadlines(void)
{
    const gint64 start = 123456789;
    const gint64 day = G_GINT64_CONSTANT(86400) * G_USEC_PER_SEC;
    const guint rates[] = {1, 24, 30, 59, 60, 144, 240};

    for (guint i = 0; i < G_N_ELEMENTS(rates); i++) {
        const guint fps = rates[i];
        gint64 now = start;
        for (guint tick = 1; tick <= fps; tick++) {
            const gint64 due = vivid_frame_clock_next_deadline(start, now, fps);
            g_assert_cmpint(due, >, now);
            g_assert_cmpint(vivid_frame_clock_next_deadline(start, due - 1, fps), ==, due);
            now = due;
        }
        g_assert_cmpint(now, ==, start + G_USEC_PER_SEC);
        g_assert_cmpint(vivid_frame_clock_next_deadline(start, start + day, fps),
                        ==, start + day + (G_USEC_PER_SEC + fps - 1) / fps);
    }
}

static gboolean
on_tick(gpointer data)
{
    guint* count = data;
    return ++*count < 2;
}

static void
test_dispatch(void)
{
    guint ticks = 0;
    const guint id = vivid_frame_clock_start(240, on_tick, &ticks);
    while (ticks < 2)
        g_main_context_iteration(NULL, TRUE);
    g_assert_null(g_main_context_find_source_by_id(NULL, id));
}

int
main(int argc, char** argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/frame-clock/deadlines", test_deadlines);
    g_test_add_func("/frame-clock/dispatch", test_dispatch);
    return g_test_run();
}
