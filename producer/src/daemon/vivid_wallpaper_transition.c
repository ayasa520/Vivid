/* SPDX-License-Identifier: GPL-2.0-only */
#include "vivid_wallpaper_transition.h"
#include "vivid_frame_clock.h"
#include "vivid_transition_gpu.h"
#include "../../../common/vivid_sync_file.h"

#include <fcntl.h>
#include <gio/gio.h>
#include <unistd.h>

struct _VividWallpaperTransition
{
    RenderRoute* route;
    VividTransitionReady ready;
    VividTransitionPresent present;
    guint64 generation;
    VividGpuDevice device;
    gboolean device_local;
    VividProducerBufferSet previous;
    VividProducerBufferSet incoming;
    VividProducerBufferSet pool;
    VividTransitionGpu* gpu;
    VividFrameSlot* slots[VIVID_PRODUCER_MAX_BUFFERS];
    VividProducerRendererFrame current;
    VividProducerRendererFrame latest;
    gint submitted;
    guint clock;
    guint64 sequence;
    gint64 first_offer_usec;
    gint64 interval_usec;
    gint64 start_usec;
    gint64 duration_usec;
    gint effect;
};

/* Only the main context adds and completes jobs. In particular, the last
 * route can disappear while its device is still being created. */
static guint pending_jobs;

void
vivid_transition_drain(void)
{
    while (pending_jobs)
        g_main_context_iteration(NULL, TRUE);
}

static void
free_thread(GTask* task, gpointer source, gpointer data, GCancellable* cancellable)
{
    (void)source;
    (void)cancellable;
    vivid_transition_gpu_free(data);
    g_task_return_boolean(task, TRUE);
}

static void
free_done(GObject* source, GAsyncResult* result, gpointer data)
{
    (void)source;
    (void)result;
    (void)data;
    --pending_jobs;
}

static void
retire_gpu(VividTransitionGpu* gpu)
{
    if (!gpu)
        return;
    /* On interruption, drain an in-flight read before returning its input
     * to the worker. In the common case the fence is already signaled and
     * device destruction can run independently of the next desktop frame. */
    if (vivid_transition_gpu_poll(gpu) != 1) {
        vivid_transition_gpu_free(gpu);
        return;
    }
    g_autoptr(GTask) task = g_task_new(NULL, NULL, free_done, NULL);
    g_task_set_task_data(task, gpu, NULL);
    ++pending_jobs;
    g_task_run_in_thread(task, free_thread);
}

static void
close_inputs(VividProducerBufferSet* set)
{
    for (guint i = 0; i < set->n_buffers; ++i)
        close(set->buffers[i].planes[0].fd);
    set->n_buffers = 0;
}

static void
transition_destroy(gpointer data)
{
    VividWallpaperTransition* t = data;
    close_inputs(&t->previous);
    close_inputs(&t->incoming);
}

static void
transition_unref(gpointer data)
{
    g_atomic_rc_box_release_full(data, transition_destroy);
}

void
vivid_transition_cancel(RenderRoute* route)
{
    VividWallpaperTransition* t = g_steal_pointer(&route->transition);
    if (!t)
        return;
    t->route = NULL;
    g_clear_handle_id(&t->clock, g_source_remove);
    for (guint i = 0; i < G_N_ELEMENTS(t->slots); ++i)
        if (t->slots[i])
            vivid_frame_slot_retire(t->slots[i]);
    retire_gpu(t->gpu);
    vivid_frame_discard(route->renderer, &t->current);
    vivid_frame_discard(route->renderer, &t->latest);
    transition_unref(t);
}

/* Each worker slot is a single allocation, including modifier metadata
 * planes. Keep one FD per image, never a reference to the retiring worker. */
static gboolean
copy_buffers(VividProducerBufferSet* set, const Output* output, gboolean last_only)
{
    set->width = output->width;
    set->height = output->height;
    set->fourcc = output->fourcc;
    set->modifier = output->modifier;
    set->premultiplied = output->premultiplied;
    const VividProducerBufferSet* temporary =
        last_only && output->transition_bound ? vivid_transition_pool(output) : NULL;
    if (last_only && output->transition_bound && !temporary)
        return FALSE;
    const guint count = temporary ? temporary->n_buffers : output->n_buffers;
    for (guint i = 0; i < count; ++i) {
        if (set->n_buffers >= G_N_ELEMENTS(set->buffers))
            return FALSE;
        VividProducerBuffer* dst = &set->buffers[set->n_buffers];
        if (temporary) {
            *dst = temporary->buffers[i];
        } else {
            const OutputBuffer* src = &output->buffers[i];
            dst->index = src->index;
            dst->size = src->size;
            dst->n_planes = src->n_planes;
            for (guint j = 0; j < src->n_planes; ++j) {
                dst->planes[j] = (VividProducerPlane) {
                    src->plane_fds[j], src->plane_strides[j], src->plane_offsets[j],
                };
            }
        }
        if (last_only && dst->index != vivid_frame_delivery_frame(output->published_frame)->buffer_index)
            continue;
        dst->planes[0].fd = fcntl(dst->planes[0].fd, F_DUPFD_CLOEXEC, 3);
        if (dst->planes[0].fd < 0)
            return FALSE;
        ++set->n_buffers;
        if (last_only)
            break;
    }
    return set->n_buffers > 0;
}

gboolean
vivid_output_dup_published_buffer(const Output* output, VividProducerBufferSet* set)
{
    return output->published_frame && output->memory_kind == OUTPUT_MEMORY_RENDERER_DMABUF &&
        copy_buffers(set, output, TRUE);
}

void
vivid_transition_unbind(RenderRoute* route, const VividProducerConfig* config)
{
    // A quiesced worker will never publish another frame. Its last slot
    // stays alive through process exit, and is first read after the new
    // worker has negotiated its own pool. Repeated UNBIND_DONE callbacks
    // must leave this snapshot intact.
    if (!config->wallpaper_transition ||
        !vivid_producer_renderer_requires_worker(route->renderer) ||
        vivid_producer_renderer_startup_error(route->renderer)) {
        route->switch_requested = FALSE;
        vivid_transition_cancel(route);
        return;
    }
    if (!route->switch_requested) {
        if (route->transition && route->transition->generation)
            vivid_transition_cancel(route);
        return;
    }
    route->switch_requested = FALSE;
    VividProducerBufferSet snapshot = {0};
    for (guint i = 0; i < route->outputs->len; ++i) {
        const Output* output = g_ptr_array_index(route->outputs, i);
        if (vivid_output_dup_published_buffer(output, &snapshot))
            break;
    }

    // A second selection during setup has no composed frame yet. Retain
    // the original snapshot until the first one actually reaches a display.
    VividWallpaperTransition* old = route->transition;
    if (!snapshot.n_buffers && old && old->previous.n_buffers) {
        snapshot = old->previous;
        VividProducerPlane* plane = &snapshot.buffers[0].planes[0];
        plane->fd = fcntl(plane->fd, F_DUPFD_CLOEXEC, 3);
        if (plane->fd < 0)
            snapshot.n_buffers = 0;
    }
    vivid_transition_cancel(route);
    if (!snapshot.n_buffers)
        return;
    VividWallpaperTransition* next = g_atomic_rc_box_new0(VividWallpaperTransition);
    next->route = route;
    next->submitted = -1;
    next->current.acquire_sync_fd = next->latest.acquire_sync_fd = -1;
    next->previous = snapshot;
    route->transition = next;
}

static void
setup_thread(GTask* task, gpointer source, gpointer data, GCancellable* cancellable)
{
    (void)source;
    (void)cancellable;
    VividWallpaperTransition* t = data;
    VividTransitionGpu* gpu = vivid_transition_gpu_new(
        &t->device, &t->previous, &t->incoming, t->device_local, &t->pool);
    g_task_return_pointer(task, gpu, (GDestroyNotify)vivid_transition_gpu_free);
}

static void
setup_done(GObject* source, GAsyncResult* result, gpointer data)
{
    (void)source;
    (void)data;
    --pending_jobs;
    VividWallpaperTransition* t = g_task_get_task_data(G_TASK(result));
    RenderRoute* route = t->route;
    VividTransitionGpu* gpu = g_task_propagate_pointer(G_TASK(result), NULL);
    if (!route) {
        retire_gpu(gpu);
        return;
    }
    VividTransitionReady ready = t->ready;
    t->gpu = gpu;
    close_inputs(&t->incoming);
    if (!t->gpu) {
        g_message("VividProducer: route=%u transition unavailable, using worker frames", route->route_id);
        vivid_transition_cancel(route);
    } else {
        for (guint i = 0; i < t->pool.n_buffers; ++i)
            t->slots[i] = vivid_frame_slot_new();
    }
    ready(route);
}

gboolean
vivid_transition_preparing(const RenderRoute* route)
{
    const VividWallpaperTransition* t = route->transition;
    return t && t->generation && !t->gpu &&
        t->generation == vivid_producer_renderer_generation(route->renderer);
}

gboolean
vivid_transition_prepare(Output* output, const VividProducerConfig* config,
                         VividTransitionReady ready, VividTransitionPresent present)
{
    RenderRoute* route = output->route;
    VividWallpaperTransition* t = route->transition;
    if (!t)
        return TRUE;
    if (t->generation && t->generation != output->renderer_generation) {
        vivid_transition_cancel(route);
        return TRUE;
    }
    if (t->generation)
        return t->gpu != NULL;
    if (!config->wallpaper_transition || output->width != t->previous.width ||
        output->height != t->previous.height ||
        !vivid_producer_renderer_resolved_gpu(route->renderer, &t->device) ||
        !copy_buffers(&t->incoming, output, FALSE)) {
        vivid_transition_cancel(route);
        return TRUE;
    }

    t->generation = output->renderer_generation;
    t->effect = config->wallpaper_transition == VIVID_TRANSITION_RANDOM
        ? g_random_int_range(VIVID_TRANSITION_FADE, VIVID_TRANSITION_RANDOM)
        : config->wallpaper_transition;
    t->duration_usec = config->wallpaper_transition_duration_ms * G_TIME_SPAN_MILLISECOND;
    t->ready = ready;
    t->present = present;
    t->device_local = output->memory_preference == VIVID_PRODUCER_DMABUF_MEMORY_DEVICE_LOCAL;

    // Device creation and shader compilation may take several refresh
    // intervals. Never block other routes or the display socket on them.
    g_autoptr(GTask) task = g_task_new(NULL, NULL, setup_done, NULL);
    g_task_set_task_data(task, g_atomic_rc_box_acquire(t), transition_unref);
    g_task_set_priority(task, G_PRIORITY_HIGH);
    ++pending_jobs;
    g_task_run_in_thread(task, setup_thread);
    return FALSE;
}

const VividProducerBufferSet*
vivid_transition_pool(const Output* output)
{
    VividWallpaperTransition* t = output->route ? output->route->transition : NULL;
    return t && t->gpu && t->generation == output->renderer_generation ? &t->pool : NULL;
}

void
vivid_transition_finish(RenderRoute* route)
{
    VividWallpaperTransition* t = route->transition;
    if (!t)
        return;
    if (!t->gpu) {
        const VividTransitionReady ready = t->ready;
        vivid_transition_cancel(route);
        if (ready)
            ready(route);
        return;
    }

    // Restore the exact worker pool even for paused wallpapers. Its last
    // frame may be the only one the backend ever sends. Preserve the
    // acquire fence when forwarding a newer, still-rendering input.
    VividProducerRendererFrame* final = t->latest.release_point ? &t->latest : &t->current;
    VividProducerRendererFrame frame = *final;
    *final = (VividProducerRendererFrame){ .acquire_sync_fd = -1 };
    const VividTransitionPresent present = t->present;
    g_debug("VividProducer: route=%u transition ended after %" G_GUINT64_FORMAT " frames",
            route->route_id, t->sequence);
    vivid_transition_cancel(route);
    present(route, frame.release_point ? &frame : NULL, NULL);
}

static gboolean
transition_tick(gpointer data)
{
    VividWallpaperTransition* t = data;
    RenderRoute* route = t->route;
    if (!route->outputs->len || !vivid_producer_renderer_worker_is_active(route->renderer) ||
        t->generation != vivid_producer_renderer_generation(route->renderer)) {
        // UNBIND or route teardown owns cancellation and any new snapshot.
        t->clock = 0;
        return G_SOURCE_REMOVE;
    }

    const gint64 now = g_get_monotonic_time();
    const gint status = vivid_transition_gpu_poll(t->gpu);
    if (status < 0 || (t->start_usec && now - t->start_usec >= t->duration_usec))
        goto finish;
    // An unsignaled first acquire must not leave a permanent animation
    // clock. Hand the frame and its fence to the ordinary display path.
    if (!t->start_usec && now - t->first_offer_usec >= 500 * G_TIME_SPAN_MILLISECOND)
        goto finish;
    if (!status)
        return G_SOURCE_CONTINUE;

    if (t->submitted >= 0) {
        if (!t->start_usec) {
            t->start_usec = now;
            close_inputs(&t->previous);
        }
        VividProducerRendererFrame frame = {
            .buffer_index = (guint)t->submitted,
            .sequence = ++t->sequence,
            .target_time_usec = now,
            .acquire_sync_fd = -1,
        };
        t->present(route, &frame, t->slots[t->submitted]);
        t->submitted = -1;
    }

    // Keep the latest input queued while all slots are on screen. Promoting
    // it early would lose the copy when a slot finally becomes available.
    guint slot = 0;
    while (slot < t->pool.n_buffers && !vivid_frame_slot_available(t->slots[slot]))
        ++slot;
    if (slot == t->pool.n_buffers)
        return G_SOURCE_CONTINUE;

    // The first submission must copy the input saved between ticks if the
    // newest frame is still rendering. Subsequent ticks can reuse the GPU
    // copy while polling new acquire fences without blocking the main loop.
    gint input = !t->start_usec && t->current.release_point
        ? (gint)t->current.buffer_index : -1;
    if (t->latest.release_point) {
        const gint rc = t->latest.acquire_sync_fd < 0
            ? 0 : vivid_sync_file_wait(t->latest.acquire_sync_fd, 0);
        if (rc != 0 && rc != -ETIMEDOUT) {
            vivid_frame_discard(route->renderer, &t->latest);
            t->latest = (VividProducerRendererFrame){ .acquire_sync_fd = -1 };
            goto finish;
        }
        if (rc == 0) {
            vivid_frame_discard(route->renderer, &t->current);
            t->current = t->latest;
            t->latest = (VividProducerRendererFrame){ .acquire_sync_fd = -1 };
            input = (gint)t->current.buffer_index;
        }
    }
    if (!t->current.release_point)
        return G_SOURCE_CONTINUE;

    // Work submitted here becomes visible on the next tick. Start the
    // duration at the first delivered image, independently of setup time.
    const gfloat progress = t->start_usec
        ? (gfloat)(now - t->start_usec + t->interval_usec) / t->duration_usec : 0.0f;
    if (!vivid_transition_gpu_submit(t->gpu, input, slot, t->effect, progress))
        goto finish;
    t->submitted = (gint)slot;
    return G_SOURCE_CONTINUE;

finish:
    t->clock = 0;
    vivid_transition_finish(route);
    return G_SOURCE_REMOVE;
}

gboolean
vivid_transition_offer(RenderRoute* route, VividProducerRendererFrame* frame)
{
    VividWallpaperTransition* t = route->transition;
    if (!t || !t->gpu || t->generation != vivid_producer_renderer_generation(route->renderer))
        return FALSE;
    // A worker running at the display rate can offer an unsignaled frame
    // just before every tick. Save the first completed input in the unused
    // current slot before replacing it. A newer ready frame still wins on
    // the tick, and finish can always forward the latest frame and fence.
    if (!t->current.release_point && t->latest.release_point &&
        (t->latest.acquire_sync_fd < 0 ||
         vivid_sync_file_wait(t->latest.acquire_sync_fd, 0) == 0)) {
        t->current = t->latest;
    } else {
        vivid_frame_discard(route->renderer, &t->latest);
    }
    t->latest = *frame;
    frame->acquire_sync_fd = -1;
    frame->release_point = 0;
    if (!t->clock) {
        guint fps = 0;
        for (guint i = 0; i < route->outputs->len; ++i) {
            const Output* output = g_ptr_array_index(route->outputs, i);
            fps = MAX(fps, output->refresh_rate_mhz / 1000);
        }
        fps = CLAMP(fps ? fps : 60, 30, 120);
        g_message("VividProducer: route=%u starting wallpaper transition effect=%d duration=%"
                  G_GINT64_FORMAT "ms fps=%u", route->route_id, t->effect,
                  t->duration_usec / G_TIME_SPAN_MILLISECOND, fps);
        t->first_offer_usec = g_get_monotonic_time();
        t->interval_usec = G_USEC_PER_SEC / fps;
        if (transition_tick(t))
            t->clock = vivid_frame_clock_start(fps, transition_tick, t);
    }
    return TRUE;
}
