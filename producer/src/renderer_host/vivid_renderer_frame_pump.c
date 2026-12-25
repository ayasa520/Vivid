#include "vivid_renderer_frame_pump.h"

void
vivid_renderer_frame_pump_init(VividRendererFramePump* pump, gboolean playing)
{
    g_return_if_fail(pump != NULL);

    g_mutex_init(&pump->lock);
    g_cond_init(&pump->cond);
    pump->stopping = FALSE;
    pump->playing = !!playing;
    pump->event_pending = FALSE;
}

void
vivid_renderer_frame_pump_clear(VividRendererFramePump* pump)
{
    if (!pump)
        return;
    g_cond_clear(&pump->cond);
    g_mutex_clear(&pump->lock);
}

void
vivid_renderer_frame_pump_notify(VividRendererFramePump* pump)
{
    g_return_if_fail(pump != NULL);

    g_mutex_lock(&pump->lock);
    if (!pump->event_pending) {
        pump->event_pending = TRUE;
        g_cond_broadcast(&pump->cond);
    }
    g_mutex_unlock(&pump->lock);
}

void
vivid_renderer_frame_pump_set_playing(VividRendererFramePump* pump,
                                      gboolean playing)
{
    g_return_if_fail(pump != NULL);

    g_mutex_lock(&pump->lock);
    pump->playing = !!playing;
    g_cond_broadcast(&pump->cond);
    g_mutex_unlock(&pump->lock);
}

void
vivid_renderer_frame_pump_start(VividRendererFramePump* pump)
{
    g_return_if_fail(pump != NULL);

    g_mutex_lock(&pump->lock);
    pump->stopping = FALSE;
    pump->event_pending = TRUE;
    g_cond_broadcast(&pump->cond);
    g_mutex_unlock(&pump->lock);
}

void
vivid_renderer_frame_pump_stop(VividRendererFramePump* pump)
{
    g_return_if_fail(pump != NULL);

    g_mutex_lock(&pump->lock);
    pump->stopping = TRUE;
    g_cond_broadcast(&pump->cond);
    g_mutex_unlock(&pump->lock);
}

gboolean
vivid_renderer_frame_pump_wait(VividRendererFramePump* pump,
                               gint64 earliest_usec,
                               gint64 idle_timeout_usec)
{
    g_return_val_if_fail(pump != NULL, FALSE);

    const gint64 idle_deadline = idle_timeout_usec > 0
        ? g_get_monotonic_time() + idle_timeout_usec : 0;
    g_mutex_lock(&pump->lock);
    while (!pump->stopping) {
        if (pump->event_pending) {
            if (!pump->playing || !earliest_usec || g_get_monotonic_time() >= earliest_usec)
                break;
            g_cond_wait_until(&pump->cond, &pump->lock, earliest_usec);
        } else if (pump->playing && idle_deadline) {
            if (!g_cond_wait_until(&pump->cond, &pump->lock, idle_deadline))
                break;
        } else {
            g_cond_wait(&pump->cond, &pump->lock);
        }
    }
    pump->event_pending = FALSE;
    const gboolean running = !pump->stopping;
    g_mutex_unlock(&pump->lock);
    return running;
}
