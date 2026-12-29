#include "vivid_frame_delivery.h"

#include "../../../common/vivid_sync_file.h"
#include "../protocol/vivid_display_protocol.h"

#include <drm.h>
#include <errno.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#include <xf86drm.h>

#define RELEASE_TIMEOUT_MSEC 500

struct _VividFrameQueue
{
    gint         render_fd;
    gint         ready_fd;
    guint32      sync_caps;
    GAsyncQueue* pending;
    GThread*     thread;
    gint         stopping;
};

typedef struct
{
    guint32 handle;
    gint    reply_fd;
    guint32 output_id;
    guint64 generation;
    gint64  sent_usec;
} ConsumerRelease;

struct _VividFrameDelivery
{
    VividFrameQueue*           queue;
    VividProducerRenderer*     renderer;
    VividProducerRendererFrame frame;
    guint                      capacity;
    guint                      count;
    ConsumerRelease            releases[];
};

static VividFrameDelivery shutdown_marker;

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

static void
complete_delivery(VividFrameDelivery* delivery, gboolean released)
{
    if (delivery->renderer) {
        /* A timeout or a malformed reply does not prove GPU completion.
         * Withhold the ordered point until the renderer's unbind barrier
         * retires this pool. Never let a failed consumer race a new writer. */
        if (released)
            complete_worker_frame(delivery->renderer, &delivery->frame);
        else if (!g_atomic_int_get(&delivery->queue->stopping))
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
        for (guint i = 0; i < delivery->count; i++)
            released &= wait_for_release(delivery, &delivery->releases[i]);
        complete_delivery(delivery, released);
    }
}

VividFrameQueue*
vivid_frame_queue_new(gint render_fd)
{
    guint64 supported = 0;
    VividFrameQueue* queue = g_new0(VividFrameQueue, 1);
    queue->sync_caps = VIVID_DMABUF_SYNC_CAP_ACQUIRE_FD |
        VIVID_DMABUF_SYNC_CAP_ACQUIRE_READY | VIVID_DMABUF_SYNC_CAP_SYNC_FILE_RELEASE;
    if (render_fd >= 0 && drmGetCap(render_fd, DRM_CAP_SYNCOBJ, &supported) == 0 && supported)
        queue->sync_caps |= VIVID_DMABUF_SYNC_CAP_SYNCOBJ_BINARY;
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
                          VividFrameSync      sync)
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

    ConsumerRelease* release = &delivery->releases[delivery->count];
    const gint release_fd = prepare_release(delivery->queue, release, sync.release);
    if (release_fd < 0)
        return FALSE;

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
        g_warning("VividProducer: FRAME_READY send failed: %s", g_strerror(-result));
        release_clear(delivery->queue, release);
        return FALSE;
    }
    release->sent_usec = g_get_monotonic_time();
    release->output_id = output_id;
    release->generation = generation;
    delivery->count++;
    return TRUE;
}

void
vivid_frame_delivery_finish(VividFrameDelivery* delivery)
{
    if (delivery->frame.acquire_sync_fd >= 0)
        close(delivery->frame.acquire_sync_fd);
    if (delivery->count == 0)
        complete_delivery(delivery, TRUE);
    else
        g_async_queue_push(delivery->queue->pending, delivery);
}
