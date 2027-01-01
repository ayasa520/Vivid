#include "vivid_frame_delivery.h"

#include "../../../common/vivid_sync_file.h"
#include "../protocol/vivid_display_protocol.h"

#include <drm.h>
#include <errno.h>
#include <glib-unix.h>
#include <poll.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <unistd.h>
#include <xf86drm.h>

#define RELEASE_TIMEOUT_MSEC 500

struct _VividFrameQueue
{
    gint         render_fd;
    gint         ready_fd;
    guint32      sync_caps;
    guint32      direct_release_caps;
    GAsyncQueue* pending;
    GThread*     thread;
    gint         stopping;
    /* Only the producer main context mutates the set of displayed frames.
     * A paused monitor must never stall the blocking copy-fence reaper. */
    GList*       displayed;
    GHashTable*  direct_failures;
};

typedef struct
{
    guint32 handle;
    gint    reply_fd;
    guint32 output_id;
    guint64 generation;
    gint64  sent_usec;
} ConsumerRelease;

struct _VividFrameSlot
{
    gint busy;
    gboolean retired;
};

struct _VividFrameDelivery
{
    VividFrameQueue*           queue;
    VividProducerRenderer*     renderer;
    VividFrameSlot*            slot;
    VividProducerRendererFrame frame;
    guint                      capacity;
    guint                      count;
    guint                      copies;
    gint                       pending;
    gint                       failed;
    gint                       retired;
    ConsumerRelease            releases[];
};

typedef struct
{
    VividFrameDelivery* delivery;
    ConsumerRelease     release;
    GSource*            source;
    gint                completion_fd;
    gboolean            detached;
} DisplayedFrame;

static VividFrameDelivery shutdown_marker;

VividFrameSlot*
vivid_frame_slot_new(void)
{
    return g_atomic_rc_box_new0(VividFrameSlot);
}

void
vivid_frame_slot_retire(VividFrameSlot* slot)
{
    /* Only the main context retires slots and watches direct releases.
     * A desktop may keep its final image until another wallpaper appears.
     * That hold cannot invalidate the next pool's direct-import support. */
    slot->retired = TRUE;
    g_atomic_rc_box_release(slot);
}

gboolean
vivid_frame_slot_available(const VividFrameSlot* slot)
{
    return !slot->retired && !g_atomic_int_get(&slot->busy);
}

void
vivid_frame_delivery_track_slot(VividFrameDelivery* delivery, VividFrameSlot* slot)
{
    g_return_if_fail(!delivery->renderer && !delivery->slot && vivid_frame_slot_available(slot));
    g_atomic_int_set(&slot->busy, TRUE);
    delivery->slot = g_atomic_rc_box_acquire(slot);
}

static const gchar*
drm_error(gint result)
{
    return g_strerror(result < 0 ? (errno ? errno : -result) : result);
}

static void
destroy_syncobj(gint fd, guint32 handle)
{
    errno = 0;
    const gint result = drmSyncobjDestroy(fd, handle);
    if (result != 0)
        g_warning("VividProducer: drmSyncobjDestroy(handle=%u) failed: %s",
                  handle, drm_error(result));
}

/* Older peers require a valid acquire sync_file even for completed frames.
 * Only release objects need a producer-side handle after the FD is exported. */
static gint
export_fence(gint fd, guint32* release_handle)
{
    guint32 handle = 0;
    errno = 0;
    gint result = drmSyncobjCreate(fd, release_handle ? 0 : DRM_SYNCOBJ_CREATE_SIGNALED, &handle);
    if (result != 0) {
        g_warning("VividProducer: drmSyncobjCreate failed: %s", drm_error(result));
        return -1;
    }

    gint fence_fd = -1;
    errno = 0;
    result = release_handle
        ? drmSyncobjHandleToFD(fd, handle, &fence_fd)
        : drmSyncobjExportSyncFile(fd, handle, &fence_fd);
    if (result != 0) {
        g_warning("VividProducer: cannot export %s fence: %s",
                  release_handle ? "release" : "acquire", drm_error(result));
        destroy_syncobj(fd, handle);
        return -1;
    }
    if (release_handle)
        *release_handle = handle;
    else
        destroy_syncobj(fd, handle);
    return fence_fd;
}

static gint
wait_readable(gint fd, gint64 deadline)
{
    struct pollfd pfd = { .fd = fd, .events = POLLIN };
    for (;;) {
        /* A queued frame may already be past its deadline. Still poll once
         * with zero timeout: an earlier slow output must not poison the ring. */
        const gint64 remaining = MAX(0, deadline - g_get_monotonic_time());
        const gint rc = poll(&pfd, 1, (remaining + 999) / 1000);
        if (rc < 0 && errno == EINTR)
            continue;
        if (rc <= 0)
            return rc < 0 ? -errno : -ETIMEDOUT;
        /* SOCK_SEQPACKET reports POLLIN | POLLHUP for the last queued reply.
         * recvmsg must consume it before treating the hangup as an error. */
        return pfd.revents & POLLIN ? 0 : -EIO;
    }
}

static gint
wait_for_reply(gint reply_fd, gint64 deadline)
{
    gint rc = wait_readable(reply_fd, deadline);
    if (rc < 0)
        return rc;
    gint fence = -1;
    rc = vivid_display_recv_release(reply_fd, &fence);
    if (rc < 0 || fence < 0)
        return rc;

    /* Readability alone is not proof of GPU completion. Reject arbitrary
     * readable descriptors and distinguish failed fences from valid signals. */
    const gint64 remaining = MAX(0, deadline - g_get_monotonic_time());
    rc = vivid_sync_file_wait(fence, remaining * 1000);
    close(fence);
    return rc;
}

static void
release_clear(VividFrameQueue* queue, ConsumerRelease* release)
{
    if (release->reply_fd >= 0)
        close(release->reply_fd);
    if (release->handle)
        destroy_syncobj(queue->render_fd, release->handle);
}

static gboolean
wait_for_release(VividFrameDelivery* delivery, ConsumerRelease* release)
{
    VividFrameQueue* queue = delivery->queue;
    gint result = -ECANCELED;
    if (!g_atomic_int_get(&queue->stopping)) {
        const gint64 deadline = release->sent_usec + RELEASE_TIMEOUT_MSEC * G_TIME_SPAN_MILLISECOND;
        if (release->reply_fd >= 0) {
            result = wait_for_reply(release->reply_fd, deadline);
        } else {
            errno = 0;
            result = drmSyncobjWait(queue->render_fd, &release->handle, 1,
                                    deadline * 1000,
                                    DRM_SYNCOBJ_WAIT_FLAGS_WAIT_ALL |
                                        DRM_SYNCOBJ_WAIT_FLAGS_WAIT_FOR_SUBMIT,
                                    NULL);
            if (result && errno)
                result = -errno;
        }
        if (result != 0) {
            g_warning("VividProducer: release wait (%s) output=%u generation=%" G_GUINT64_FORMAT
                      " buffer=%u sequence=%" G_GUINT64_FORMAT " failed at age=%"
                      G_GINT64_FORMAT "ms: %s",
                      release->reply_fd >= 0 ? "sync-file" : "drm-syncobj",
                      release->output_id, release->generation, delivery->frame.buffer_index,
                      delivery->frame.sequence,
                      (g_get_monotonic_time() - release->sent_usec) / G_TIME_SPAN_MILLISECOND,
                      g_strerror(ABS(result)));
        }
    }
    release_clear(queue, release);
    return result == 0;
}

static void
complete_worker_frame(VividProducerRenderer* renderer, const VividProducerRendererFrame* frame)
{
    g_autoptr(GError) error = NULL;
    if (!vivid_producer_renderer_complete_frame_release(renderer,
                                                        frame->renderer_instance_id,
                                                        frame->release_point,
                                                        &error)) {
        g_warning("VividProducer: worker release failed instance=%" G_GUINT64_FORMAT
                  " point=%" G_GUINT64_FORMAT ": %s",
                  frame->renderer_instance_id, frame->release_point, error->message);
    }
}

void
vivid_frame_discard(VividProducerRenderer* renderer, VividProducerRendererFrame* frame)
{
    if (frame->acquire_sync_fd >= 0) {
        close(frame->acquire_sync_fd);
        frame->acquire_sync_fd = -1;
    }
    if (frame->release_point)
        complete_worker_frame(renderer, frame);
}

void
vivid_frame_queue_trim(VividProducerRenderer* renderer, guint keep)
{
    VividProducerRendererFrame frame;
    while (vivid_producer_renderer_pending_dmabuf_frame_count(renderer) > keep &&
           vivid_producer_renderer_next_dmabuf_frame(renderer, &frame))
        vivid_frame_discard(renderer, &frame);
}

void
vivid_frame_queue_discard_paused(VividFrameQueue* queue, VividProducerRenderer* renderer)
{
    /* A direct recipient may hold the oldest release point until it gets a
     * replacement. Discarding every later frame cannot free a full ring in
     * that case. Leave the newest frame (including its acquire fence) in the
     * worker FIFO so resume can publish it without waiting for another write.
     * Pool retirement already drains that FIFO if the route changes first. */
    guint keep = 0;
    for (GList* it = queue->displayed; it; it = it->next) {
        const DisplayedFrame* displayed = it->data;
        if (displayed->delivery->renderer == renderer &&
            g_source_get_ready_time(displayed->source) < 0) {
            keep = 1;
            break;
        }
    }
    vivid_frame_queue_trim(renderer, keep);
}

static void
complete_delivery(VividFrameDelivery* delivery, gboolean released)
{
    /* Each directly displayed recipient owns a reference, as does the batch
     * of ordinary copies. The last completion advances the shared slot once. */
    if (!released)
        g_atomic_int_set(&delivery->failed, TRUE);
    if (!g_atomic_int_dec_and_test(&delivery->pending))
        return;
    if (delivery->slot) {
        /* The animation can finish while a display still owns a frame.
         * Only this small token crosses threads, never the Vulkan device. */
        if (!g_atomic_int_get(&delivery->failed))
            g_atomic_int_set(&delivery->slot->busy, FALSE);
        g_atomic_rc_box_release(delivery->slot);
    }
    if (delivery->renderer) {
        /* A timeout or a malformed reply does not prove GPU completion.
         * Withhold the ordered point until the renderer's unbind barrier
         * retires this pool. Never let a failed consumer race a new writer. */
        if (!g_atomic_int_get(&delivery->failed))
            complete_worker_frame(delivery->renderer, &delivery->frame);
        else if (!g_atomic_int_get(&delivery->retired) &&
                 !g_atomic_int_get(&delivery->queue->stopping))
            vivid_producer_renderer_fail_frame_release(delivery->renderer,
                                                        delivery->frame.renderer_instance_id,
                                                        delivery->frame.release_point);
        vivid_producer_renderer_free(delivery->renderer);
    }
    g_free(delivery);
}

static gpointer
reap_frames(gpointer data)
{
    VividFrameQueue* queue = data;
    for (;;) {
        VividFrameDelivery* delivery = g_async_queue_pop(queue->pending);
        if (delivery == &shutdown_marker)
            return NULL;

        /* All consumers of this worker frame share one timeline point. Only
         * successful sends have a release fence, one per recipient. */
        gboolean released = TRUE;
        for (guint i = 0; i < delivery->copies; i++)
            released &= wait_for_release(delivery, &delivery->releases[i]);
        complete_delivery(delivery, released);
    }
}

/* Syncobj eventfd is optional even on devices with timeline support. Probe
 * the actual ioctl on this DRM file and build against older libdrm headers. */
static gint
watch_syncobj(gint fd, guint32 handle)
{
#ifdef DRM_IOCTL_SYNCOBJ_EVENTFD
    gint event_fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    if (event_fd >= 0) {
        struct drm_syncobj_eventfd args = { .handle = handle, .fd = event_fd };
        if (drmIoctl(fd, DRM_IOCTL_SYNCOBJ_EVENTFD, &args) == 0)
            return event_fd;
        close(event_fd);
    }
#else
    (void)fd;
    (void)handle;
#endif
    return -1;
}

static gboolean
supports_syncobj_notifications(gint fd)
{
    guint64 timeline = 0;
    guint32 handle = 0;
    if (drmGetCap(fd, DRM_CAP_SYNCOBJ_TIMELINE, &timeline) || !timeline ||
        drmSyncobjCreate(fd, 0, &handle))
        return FALSE;
    gint event_fd = watch_syncobj(fd, handle);
    eventfd_t value;
    const gboolean usable = event_fd >= 0 && !drmSyncobjSignal(fd, &handle, 1) &&
        !eventfd_read(event_fd, &value);
    if (event_fd >= 0)
        close(event_fd);
    destroy_syncobj(fd, handle);
    return usable;
}

static void
finish_displayed(DisplayedFrame* displayed, gboolean released)
{
    VividFrameDelivery* delivery = displayed->delivery;
    VividFrameQueue* queue = delivery->queue;
    queue->displayed = g_list_remove(queue->displayed, displayed);
    g_source_destroy(displayed->source);
    g_source_unref(displayed->source);
    if (displayed->completion_fd >= 0)
        close(displayed->completion_fd);
    release_clear(queue, &displayed->release);
    g_free(displayed);
    complete_delivery(delivery, released);
}

static gboolean display_released(gint fd, GIOCondition condition, gpointer data);

static void
watch_displayed(DisplayedFrame* frame, gint fd, gint64 deadline)
{
    if (frame->source) {
        g_source_destroy(frame->source);
        g_source_unref(frame->source);
    }
    frame->source = g_unix_fd_source_new(fd, G_IO_IN | G_IO_ERR | G_IO_HUP);
    g_source_set_callback(frame->source, G_SOURCE_FUNC(display_released), frame, NULL);
    g_source_set_ready_time(frame->source, deadline);
    g_source_attach(frame->source, NULL);
}

static gboolean
display_released(gint fd, GIOCondition condition, gpointer data)
{
    DisplayedFrame* displayed = data;
    VividFrameQueue* queue = displayed->delivery->queue;
    ConsumerRelease* release = &displayed->release;
    /* A deadline and a fence can race. The kernel's nonblocking check is
     * authoritative even when GLib dispatched the timer without POLLIN. */
    (void)fd;
    (void)condition;
    gboolean done;
    if (release->handle) {
        done = drmSyncobjWait(queue->render_fd, &release->handle, 1, 0,
            DRM_SYNCOBJ_WAIT_FLAGS_WAIT_ALL | DRM_SYNCOBJ_WAIT_FLAGS_WAIT_FOR_SUBMIT, NULL) == 0;
    } else if (release->reply_fd >= 0) {
        /* The last reply may arrive with POLLHUP. Receive it first, then
         * switch to watching its GPU fence without blocking another output
         * or extending an already running replacement deadline. */
        gint fence = -1;
        done = vivid_display_recv_release(release->reply_fd, &fence) == 0;
        if (done && fence >= 0) {
            const gint64 deadline = g_source_get_ready_time(displayed->source);
            displayed->completion_fd = fence;
            watch_displayed(displayed, fence, deadline >= 0 ? deadline :
                g_get_monotonic_time() + RELEASE_TIMEOUT_MSEC * G_TIME_SPAN_MILLISECOND);
            close(release->reply_fd);
            release->reply_fd = -1;
            return G_SOURCE_REMOVE;
        }
    } else {
        done = vivid_sync_file_check_signaled(displayed->completion_fd) == 0;
    }
    const VividFrameSlot* slot = displayed->delivery->slot;
    if (!done && (displayed->detached || (slot && slot->retired))) {
        g_debug("VividProducer: output=%u retired before release of sequence=%"
                G_GUINT64_FORMAT,
                release->output_id, displayed->delivery->frame.sequence);
    } else if (!done) {
        g_hash_table_add(queue->direct_failures, GUINT_TO_POINTER(release->output_id));
        g_warning("VividProducer: direct release stalled output=%u generation=%"
                  G_GUINT64_FORMAT " sequence=%" G_GUINT64_FORMAT
                  ", retiring pool and reverting this output to shadow-copy",
                  release->output_id, release->generation, displayed->delivery->frame.sequence);
    }
    finish_displayed(displayed, done);
    return G_SOURCE_REMOVE;
}

void
vivid_frame_queue_end_generation(VividFrameQueue* queue, guint32 output_id, guint64 generation)
{
    if (!queue)
        return;
    for (GList* it = queue->displayed; it; it = it->next) {
        DisplayedFrame* frame = it->data;
        if (frame->release.output_id == output_id &&
            frame->release.generation == generation &&
            g_source_get_ready_time(frame->source) < 0) {
            g_source_set_ready_time(frame->source, g_get_monotonic_time() +
                                    RELEASE_TIMEOUT_MSEC * G_TIME_SPAN_MILLISECOND);
        }
    }
}

void
vivid_frame_queue_forget_output(VividFrameQueue* queue, guint32 output_id)
{
    if (!queue)
        return;
    /* Output ids are connection-local lifetimes. Disconnect does not prove
     * a compositor has released the image, so keep watching its fence but
     * never retain a fallback decision for an output that no longer exists. */
    g_hash_table_remove(queue->direct_failures, GUINT_TO_POINTER(output_id));
    for (GList* it = queue->displayed; it; it = it->next) {
        DisplayedFrame* frame = it->data;
        if (frame->release.output_id == output_id)
            frame->detached = TRUE;
    }
}

void
vivid_frame_queue_retire_renderer(VividFrameQueue* queue, VividProducerRenderer* renderer)
{
    if (!queue)
        return;
    for (GList* it = queue->displayed, *next; it; it = next) {
        next = it->next;
        DisplayedFrame* frame = it->data;
        if (frame->delivery->renderer == renderer) {
            g_atomic_int_set(&frame->delivery->retired, TRUE);
            finish_displayed(frame, FALSE);
        }
    }
}

static void
track_displayed(VividFrameDelivery* delivery, ConsumerRelease* release, gint event_fd)
{
    VividFrameQueue* queue = delivery->queue;
    /* The compositor may keep the current image indefinitely, even during
     * pause. Start the timeout only after a replacement was actually sent. */
    vivid_frame_queue_end_generation(queue, release->output_id, release->generation);
    DisplayedFrame* displayed = g_new0(DisplayedFrame, 1);
    displayed->delivery = delivery;
    displayed->release = *release;
    displayed->completion_fd = event_fd;
    queue->displayed = g_list_prepend(queue->displayed, displayed);
    g_atomic_int_inc(&delivery->pending);
    watch_displayed(displayed, event_fd >= 0 ? event_fd : release->reply_fd, -1);
}

VividFrameQueue*
vivid_frame_queue_new(gint render_fd)
{
    guint64 supported = 0;
    VividFrameQueue* queue = g_new0(VividFrameQueue, 1);
    queue->sync_caps = VIVID_DMABUF_SYNC_CAP_ACQUIRE_FD |
        VIVID_DMABUF_SYNC_CAP_ACQUIRE_READY | VIVID_DMABUF_SYNC_CAP_SYNC_FILE_RELEASE;
    queue->direct_release_caps = VIVID_DMABUF_SYNC_CAP_SYNC_FILE_RELEASE;
    queue->direct_failures = g_hash_table_new(g_direct_hash, g_direct_equal);
    if (render_fd >= 0 && drmGetCap(render_fd, DRM_CAP_SYNCOBJ, &supported) == 0 && supported)
        queue->sync_caps |= VIVID_DMABUF_SYNC_CAP_SYNCOBJ_BINARY;
    if ((queue->sync_caps & VIVID_DMABUF_SYNC_CAP_SYNCOBJ_BINARY) &&
        supports_syncobj_notifications(render_fd))
        queue->direct_release_caps |= VIVID_DMABUF_SYNC_CAP_SYNCOBJ_BINARY;
    queue->render_fd = render_fd;
    queue->ready_fd = -1;
    queue->pending = g_async_queue_new();
    queue->thread = g_thread_new("vivid-release-reaper", reap_frames, queue);
    return queue;
}

guint32
vivid_frame_queue_sync_caps(const VividFrameQueue* queue)
{
    return queue->sync_caps;
}

guint32
vivid_frame_queue_direct_release_caps(const VividFrameQueue* queue, guint32 output_id)
{
    return g_hash_table_contains(queue->direct_failures, GUINT_TO_POINTER(output_id))
        ? 0 : queue->direct_release_caps;
}

void
vivid_frame_queue_free(VividFrameQueue* queue, gboolean cancel_pending)
{
    if (!queue)
        return;

    /* Device switches drain previously submitted fences on their original
     * DRM descriptor. Only shutdown can abandon waits on disconnected clients.
     * The FIFO marker keeps the descriptor valid through the final release. */
    if (cancel_pending)
        g_atomic_int_set(&queue->stopping, TRUE);
    while (queue->displayed)
        finish_displayed(queue->displayed->data, FALSE);
    g_clear_pointer(&queue->direct_failures, g_hash_table_unref);
    g_async_queue_push(queue->pending, &shutdown_marker);
    g_thread_join(queue->thread);
    g_async_queue_unref(queue->pending);
    if (queue->ready_fd >= 0)
        close(queue->ready_fd);
    g_free(queue);
}

VividFrameDelivery*
vivid_frame_delivery_begin(VividFrameQueue*            queue,
                           VividProducerRenderer*      renderer,
                           VividProducerRendererFrame* frame,
                           guint                       n_outputs)
{
    VividFrameDelivery* delivery =
        g_malloc0(sizeof(*delivery) + sizeof(ConsumerRelease) * n_outputs);
    delivery->queue = queue;
    delivery->capacity = n_outputs;
    delivery->pending = 1;
    delivery->frame = *frame;
    frame->acquire_sync_fd = -1;
    if (frame->release_point)
        delivery->renderer = vivid_producer_renderer_ref(renderer);
    return delivery;
}

/* Return the consumer's token. Only the reaper retains the peer endpoint
 * or syncobj handle. A skipped/failed send must not enqueue a phantom wait. */
static gint
prepare_release(VividFrameQueue* queue, ConsumerRelease* release, VividDmaBufSyncCap mode)
{
    *release = (ConsumerRelease){ .reply_fd = -1 };
    if (mode == VIVID_DMABUF_SYNC_CAP_SYNCOBJ_BINARY)
        return export_fence(queue->render_fd, &release->handle);
    if (mode != VIVID_DMABUF_SYNC_CAP_SYNC_FILE_RELEASE)
        return -1;

    gint pair[2];
    if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC | SOCK_NONBLOCK, 0, pair) < 0) {
        g_warning("VividProducer: cannot create release channel: %s", g_strerror(errno));
        return -1;
    }
    release->reply_fd = pair[0];
    return pair[1];
}

gboolean
vivid_frame_delivery_send(VividFrameDelivery* delivery,
                          gint                socket_fd,
                          guint32             output_id,
                          guint64             generation,
                          VividFrameSync      sync,
                          VividDmaBufRelayMode relay_mode)
{
    g_return_val_if_fail(delivery->count < delivery->capacity, FALSE);
    VividProducerRendererFrame* frame = &delivery->frame;
    VividFrameQueue* queue = delivery->queue;
    gint acquire_fd = frame->acquire_sync_fd;
    if (acquire_fd < 0 && !sync.acquire_ready) {
        /* A permanently signaled sync_file can be shared by legacy peers
         * for this queue's lifetime. Do not change the frame: another output
         * may have negotiated host completion and needs no acquire FD. */
        if (queue->ready_fd < 0)
            queue->ready_fd = export_fence(queue->render_fd, NULL);
        acquire_fd = queue->ready_fd;
        if (acquire_fd < 0)
            return FALSE;
    }

    const gboolean direct = relay_mode == VIVID_DMABUF_RELAY_MODE_DIRECT_IMPORT;
    if (direct && ((!delivery->renderer && !delivery->slot) ||
                   !(queue->direct_release_caps & sync.release)))
        return FALSE;
    /* A direct delivery moves this token into its own main-context watch.
     * Only copies occupy the array submitted to the blocking reaper. */
    ConsumerRelease token;
    ConsumerRelease* release = direct ? &token : &delivery->releases[delivery->copies];
    const gint release_fd = prepare_release(delivery->queue, release, sync.release);
    if (release_fd < 0)
        return FALSE;
    const gboolean needs_event = direct && release->handle;
    const gint event_fd = needs_event ? watch_syncobj(queue->render_fd, release->handle) : -1;
    if (needs_event && event_fd < 0) {
        close(release_fd);
        release_clear(queue, release);
        return FALSE;
    }

    /* Sharing an acquire sync_file is safe: SCM_RIGHTS transfers a reference
     * to each recipient. Release tokens are always unique per delivery. */
    guint32 flags = release->reply_fd >= 0 ? VIVID_DISPLAY_FRAME_RELEASE_SYNC_FILE : 0;
    if (acquire_fd < 0)
        flags |= VIVID_DISPLAY_FRAME_ACQUIRE_READY;
    guint8 body[VIVID_DISPLAY_FRAME_READY_BODY_BYTES];
    vivid_display_frame_ready_body_write(body, output_id, generation, frame->buffer_index,
                                         frame->sequence, frame->target_time_usec, flags);
    const gint fds[] = { acquire_fd, release_fd };
    const gsize count = vivid_display_frame_fd_count(flags);
    const gint result = vivid_display_send_frame(socket_fd, VIVID_DISPLAY_EVT_FRAME_READY,
                                                 body, sizeof(body), fds + G_N_ELEMENTS(fds) - count, count);
    close(release_fd);
    if (result < 0) {
        if (event_fd >= 0)
            close(event_fd);
        g_warning("VividProducer: FRAME_READY send failed: %s", g_strerror(-result));
        release_clear(delivery->queue, release);
        return FALSE;
    }
    release->sent_usec = g_get_monotonic_time();
    release->output_id = output_id;
    release->generation = generation;
    delivery->count++;
    if (direct)
        track_displayed(delivery, release, event_fd);
    else
        delivery->copies++;
    return TRUE;
}

void
vivid_frame_delivery_finish(VividFrameDelivery* delivery)
{
    /* All recipients share the same worker frame. Only successful sends
     * count here, before the delivery passes to the release thread. */
    if (delivery->renderer && delivery->count)
        vivid_producer_renderer_frame_forwarded(delivery->renderer, delivery->frame.release_point);
    if (delivery->frame.acquire_sync_fd >= 0)
        close(delivery->frame.acquire_sync_fd);
    if (delivery->copies == 0)
        complete_delivery(delivery, TRUE);
    else
        g_async_queue_push(delivery->queue->pending, delivery);
}
