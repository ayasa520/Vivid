/* SPDX-License-Identifier: GPL-2.0-only */
#include "vivid_renderer_frame_pump.h"

int
main(void)
{
    VividRendererFramePump pump;
    vivid_renderer_frame_pump_init(&pump, TRUE);
    vivid_renderer_frame_pump_start(&pump);
    g_assert_true(vivid_renderer_frame_pump_wait(&pump, 0, 0));

    /* A rate limit is not a request to poll the decoder. In the absence
     * of new samples, only the longer stall timeout should wake the relay. */
    gint64 start = g_get_monotonic_time();
    g_assert_true(vivid_renderer_frame_pump_wait(&pump, start + 1000, 10000));
    g_assert_cmpint(g_get_monotonic_time() - start, >=, 10000);

    /* Multiple decoded samples yield a single dispatch at the deadline. */
    vivid_renderer_frame_pump_notify(&pump);
    vivid_renderer_frame_pump_notify(&pump);
    const gint64 deadline = g_get_monotonic_time() + 5000;
    g_assert_true(vivid_renderer_frame_pump_wait(&pump, deadline, 0));
    g_assert_cmpint(g_get_monotonic_time(), >=, deadline);
    start = g_get_monotonic_time();
    g_assert_true(vivid_renderer_frame_pump_wait(&pump, 0, 5000));
    g_assert_cmpint(g_get_monotonic_time() - start, >=, 5000);

    /* A paused resize must deliver its preroll without waiting for the
     * previous playback deadline. */
    vivid_renderer_frame_pump_set_playing(&pump, FALSE);
    vivid_renderer_frame_pump_notify(&pump);
    g_assert_true(vivid_renderer_frame_pump_wait(&pump, G_MAXINT64, 0));
    vivid_renderer_frame_pump_stop(&pump);
    g_assert_false(vivid_renderer_frame_pump_wait(&pump, 0, 0));
    vivid_renderer_frame_pump_start(&pump);
    g_assert_true(vivid_renderer_frame_pump_wait(&pump, 0, 0));
    vivid_renderer_frame_pump_clear(&pump);
    return 0;
}
