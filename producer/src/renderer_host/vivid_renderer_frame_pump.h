#ifndef VIVID_RENDERER_FRAME_PUMP_H
#define VIVID_RENDERER_FRAME_PUMP_H

#include <glib.h>

G_BEGIN_DECLS

/*
 * Wakeup gate for a renderer worker's frame-relay thread.
 *
 * The scene render thread and CEF already pace their frames. Their relays
 * sleep until a slot is published, even during active playback. A one-shot
 * draw while paused follows the same notification path.
 *
 * Video also waits for the decoder, but limits publication to the requested
 * rate and checks for a stalled pipeline after a period of inactivity.
 * A paused preroll bypasses both timers. Stopping always wakes the relay.
 *
 * Events are a coalesced "there may be a new frame" hint, not a queue: the
 * backends internally keep only the latest frame, so multiple notifications
 * between dispatches are equivalent to one.
 */
typedef struct
{
    GMutex lock;
    GCond cond;
    gboolean stopping;
    gboolean playing;
    gboolean event_pending;
} VividRendererFramePump;

void vivid_renderer_frame_pump_init(VividRendererFramePump* pump,
                                    gboolean playing);
void vivid_renderer_frame_pump_clear(VividRendererFramePump* pump);

/* Safe from any thread; coalesces into a single pending event. */
void vivid_renderer_frame_pump_notify(VividRendererFramePump* pump);

void vivid_renderer_frame_pump_set_playing(VividRendererFramePump* pump,
                                           gboolean playing);

/*
 * Re-arm the pump for a (re)started relay thread. Seed one event so the
 * first loop iteration attempts a frame immediately.
 */
void vivid_renderer_frame_pump_start(VividRendererFramePump* pump);

/* Wakes every waiter; wait() returns FALSE from now on until start(). */
void vivid_renderer_frame_pump_stop(VividRendererFramePump* pump);

/*
 * Coalesce events until the absolute monotonic time earliest_usec. Without
 * an event, wake after idle_timeout_usec of active playback. Pass zeros for
 * an untimed event wait. Returns FALSE when the pump is stopping.
 */
gboolean vivid_renderer_frame_pump_wait(VividRendererFramePump* pump,
                                        gint64 earliest_usec,
                                        gint64 idle_timeout_usec);

G_END_DECLS

#endif
