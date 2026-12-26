#include "vivid_frame_delivery.h"

#include "../protocol/vivid_display_protocol.h"

#include <drm.h>
#include <errno.h>
#include <unistd.h>
#include <xf86drm.h>

#define RELEASE_TIMEOUT_MSEC 500

struct _VividFrameQueue
{
    gint         render_fd;
    GAsyncQueue* pending;
    GThread*     thread;
    gint         stopping;
};

typedef struct
{
    guint32 handle;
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

/* A synchronous renderer still needs a valid acquire sync_file on the wire.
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

static void
wait_for_release(VividFrameDelivery* delivery, ConsumerRelease* release)
{
    VividFrameQueue* queue = delivery->queue;
    if (!g_atomic_int_get(&queue->stopping)) {
        /* A missing client must not extend the deadline for later frames. */
        const gint64 deadline = release->sent_usec + RELEASE_TIMEOUT_MSEC * G_TIME_SPAN_MILLISECOND;
        errno = 0;
        const gint result = drmSyncobjWait(queue->render_fd, &release->handle, 1,
                                           deadline * 1000,
                                           DRM_SYNCOBJ_WAIT_FLAGS_WAIT_ALL |
                                               DRM_SYNCOBJ_WAIT_FLAGS_WAIT_FOR_SUBMIT,
                                           NULL);
        if (result != 0) {
            const gchar* reason = drm_error(result);
            g_warning("VividProducer: release reaper wait output=%u generation=%" G_GUINT64_FORMAT
                      " buffer=%u sequence=%" G_GUINT64_FORMAT " failed at age=%"
                      G_GINT64_FORMAT "ms: %s",
                      release->output_id, release->generation, delivery->frame.buffer_index,
                      delivery->frame.sequence,
                      (g_get_monotonic_time() - release->sent_usec) / G_TIME_SPAN_MILLISECOND,
                      reason);
        }
    }
    destroy_syncobj(queue->render_fd, release->handle);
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
complete_delivery(VividFrameDelivery* delivery)
{
    if (delivery->renderer) {
        complete_worker_frame(delivery->renderer, &delivery->frame);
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
        for (guint i = 0; i < delivery->count; i++)
            wait_for_release(delivery, &delivery->releases[i]);
        complete_delivery(delivery);
    }
}

VividFrameQueue*
vivid_frame_queue_new(gint render_fd)
{
    guint64 supported = 0;
    if (drmGetCap(render_fd, DRM_CAP_SYNCOBJ, &supported) != 0 || !supported) {
        g_warning("VividProducer: DRM render node lacks sync object support");
        return NULL;
    }

    VividFrameQueue* queue = g_new0(VividFrameQueue, 1);
    queue->render_fd = render_fd;
    queue->pending = g_async_queue_new();
    queue->thread = g_thread_new("vivid-release-reaper", reap_frames, queue);
    return queue;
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

gboolean
vivid_frame_delivery_send(VividFrameDelivery* delivery,
                          gint                socket_fd,
                          guint32             output_id,
                          guint64             generation)
{
    g_return_val_if_fail(delivery->count < delivery->capacity, FALSE);
    VividProducerRendererFrame* frame = &delivery->frame;
    const gint fd = delivery->queue->render_fd;
    if (frame->acquire_sync_fd < 0) {
        frame->acquire_sync_fd = export_fence(fd, NULL);
        if (frame->acquire_sync_fd < 0)
            return FALSE;
    }

    ConsumerRelease* release = &delivery->releases[delivery->count];
    const gint release_fd = export_fence(fd, &release->handle);
    if (release_fd < 0)
        return FALSE;

    /* SCM_RIGHTS duplicates the acquire fence for each receiving socket. Keep
     * the original open until all sends have completed on the main loop. */
    guint8 body[VIVID_DISPLAY_FRAME_READY_BODY_BYTES];
    vivid_display_frame_ready_body_write(body, output_id, generation, frame->buffer_index,
                                         frame->sequence, frame->target_time_usec, 0);
    const gint fds[VIVID_DISPLAY_FRAME_READY_FD_COUNT] = { frame->acquire_sync_fd, release_fd };
    const gint result = vivid_display_send_frame(socket_fd, VIVID_DISPLAY_EVT_FRAME_READY,
                                                 body, sizeof(body), fds, G_N_ELEMENTS(fds));
    close(release_fd);
    if (result < 0) {
        g_warning("VividProducer: FRAME_READY send failed: %s", g_strerror(-result));
        destroy_syncobj(fd, release->handle);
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
        complete_delivery(delivery);
    else
        g_async_queue_push(delivery->queue->pending, delivery);
}
