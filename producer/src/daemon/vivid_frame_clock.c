#include "vivid_frame_clock.h"

typedef struct
{
    GSource source;
    gint64 start_usec;
    guint fps;
} FrameClockSource;

gint64
vivid_frame_clock_next_deadline(gint64 start_usec, gint64 now_usec, guint fps)
{
    /*
     * Advance directly to the first slot strictly after now, even if the
     * main loop missed many frames. Round the cumulative time up once so
     * fractional periods such as 1/60 second never accumulate drift.
     */
    const guint64 elapsed_usec = now_usec - start_usec;
    const guint64 next_tick = elapsed_usec * fps / G_USEC_PER_SEC + 1;
    return start_usec + (gint64)((next_tick * G_USEC_PER_SEC + fps - 1) / fps);
}

static gboolean
frame_clock_dispatch(GSource* source, GSourceFunc callback, gpointer user_data)
{
    if (!callback(user_data))
        return G_SOURCE_REMOVE;

    const FrameClockSource* clock = (const FrameClockSource*)source;
    const gint64 due = vivid_frame_clock_next_deadline(clock->start_usec,
                                                      g_get_monotonic_time(),
                                                      clock->fps);
    g_source_set_ready_time(source, due);
    return G_SOURCE_CONTINUE;
}

guint
vivid_frame_clock_start(guint fps, GSourceFunc callback, gpointer user_data)
{
    static GSourceFuncs funcs = {.dispatch = frame_clock_dispatch};
    GSource* source = g_source_new(&funcs, sizeof(FrameClockSource));
    FrameClockSource* clock = (FrameClockSource*)source;
    clock->fps = fps;
    clock->start_usec = g_get_monotonic_time();
    g_source_set_ready_time(source, vivid_frame_clock_next_deadline(clock->start_usec,
                                                                   clock->start_usec,
                                                                   fps));
    g_source_set_priority(source, G_PRIORITY_HIGH);
    g_source_set_callback(source, callback, user_data, NULL);
    g_source_set_name(source, "vivid-producer-route-frame-clock");
    const guint source_id = g_source_attach(source, NULL);
    g_source_unref(source);
    return source_id;
}
