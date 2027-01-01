/* SPDX-License-Identifier: GPL-2.0-only */
#include "vivid_frame_delivery.h"
#include "vivid_display_protocol.h"
#include "vivid_renderer_release_timeline.h"
#include "vivid_renderer_sync.h"

#include <errno.h>
#include <fcntl.h>
#include <gio/gio.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <unistd.h>
#include <xf86drm.h>

/* Only the renderer callbacks are substituted. The delivery thread, message
 * framing, SCM_RIGHTS transfers, poll, and completion counter all run against
 * the kernel without requiring a specific GPU or /dev/dri mount. */
struct _VividProducerRenderer
{
    gint refs;
    gint completions;
    gint failures;
    guint64 last_forwarded_point;
    GQueue frames;
    guint64 expected_points[3];
};

VividProducerRenderer*
vivid_producer_renderer_ref(VividProducerRenderer* renderer)
{
    g_atomic_int_inc(&renderer->refs);
    return renderer;
}

void
vivid_producer_renderer_free(VividProducerRenderer* renderer)
{
    g_assert_cmpint(g_atomic_int_add(&renderer->refs, -1), >, 0);
}

guint
vivid_producer_renderer_pending_dmabuf_frame_count(VividProducerRenderer* renderer)
{
    return renderer->frames.length;
}

gboolean
vivid_producer_renderer_next_dmabuf_frame(VividProducerRenderer* renderer,
                                          VividProducerRendererFrame* frame)
{
    VividProducerRendererFrame* next = g_queue_pop_head(&renderer->frames);
    if (!next)
        return FALSE;
    *frame = *next;
    next->acquire_sync_fd = -1;
    return TRUE;
}

gboolean
vivid_producer_renderer_complete_frame_release(VividProducerRenderer* renderer,
                                                guint64 instance, guint64 point,
                                                GError** error)
{
    (void)error;
    g_assert_cmpuint(instance, ==, 42);
    const gint index = g_atomic_int_add(&renderer->completions, 1);
    g_assert_cmpuint(index, <, G_N_ELEMENTS(renderer->expected_points));
    const guint64 expected = renderer->expected_points[index];
    g_assert_cmpuint(point, ==, expected ? expected : 7);
    return TRUE;
}

void
vivid_producer_renderer_frame_forwarded(VividProducerRenderer* renderer, guint64 point)
{
    renderer->last_forwarded_point = point;
}

void
vivid_producer_renderer_fail_frame_release(VividProducerRenderer* renderer,
                                           guint64 instance, guint64 point)
{
    g_assert_cmpuint(instance, ==, 42);
    g_assert_cmpuint(point, ==, 7);
    g_atomic_int_inc(&renderer->failures);
}

static void
test_negotiation(void)
{
    const guint32 fd = VIVID_DMABUF_SYNC_CAP_ACQUIRE_FD;
    const guint32 ready = VIVID_DMABUF_SYNC_CAP_ACQUIRE_READY;
    const guint32 reply = VIVID_DMABUF_SYNC_CAP_SYNC_FILE_RELEASE;
    const guint32 binary = VIVID_DMABUF_SYNC_CAP_SYNCOBJ_BINARY;
    const guint32 legacy = fd | binary;
    const guint32 portable = fd | reply | ready;
    const guint32 both = legacy | portable;
    VividFrameSync sync;
    g_assert_true(vivid_frame_sync_negotiate(both, legacy, &sync));
    g_assert_false(sync.acquire_ready);
    g_assert_cmpuint(sync.release, ==, binary);
    g_assert_true(vivid_frame_sync_negotiate(both, both, &sync));
    g_assert_true(sync.acquire_ready);
    g_assert_cmpuint(sync.release, ==, binary);
    g_assert_true(vivid_frame_sync_negotiate(portable, both, &sync));
    g_assert_true(sync.acquire_ready);
    g_assert_cmpuint(sync.release, ==, reply);
    g_assert_true(vivid_frame_sync_negotiate(both, fd | reply, &sync));
    g_assert_false(sync.acquire_ready);
    g_assert_cmpuint(sync.release, ==, reply);
    g_assert_false(vivid_frame_sync_negotiate(portable, fd | reply, &sync));
    g_assert_false(vivid_frame_sync_negotiate(portable, legacy, &sync));
    g_assert_false(vivid_frame_sync_negotiate(both, VIVID_DMABUF_SYNC_CAP_IMPLICIT, &sync));
    g_assert_false(vivid_frame_sync_negotiate(both, reply | ready, &sync));
    g_assert_false(vivid_frame_sync_negotiate(both, fd | ready, &sync));
}

static void
test_worker_sync_modes(void)
{
    const guint32 drm = VIVID_RENDERER_SYNC_CAP_SYNCOBJ_TIMELINE;
    const guint32 counter = VIVID_RENDERER_SYNC_CAP_EVENTFD_TIMELINE;
    const guint32 ready = VIVID_RENDERER_SYNC_CAP_ACQUIRE_READY;
    const guint32 unknown = 1u << 31;
    g_assert_cmpuint(vivid_renderer_sync_mode_from_caps(0), ==, 0);
    g_assert_cmpuint(vivid_renderer_sync_mode_from_caps(ready), ==, 0);
    g_assert_cmpuint(vivid_renderer_sync_mode_from_caps(drm | counter), ==, 0);
    g_assert_cmpuint(vivid_renderer_sync_mode_from_caps(drm | unknown), ==, drm);
    g_assert_cmpuint(vivid_renderer_sync_mode_from_caps(counter), ==, counter);
    g_assert_cmpuint(vivid_renderer_sync_mode_from_caps(drm | ready), ==, drm | ready);
    g_assert_cmpuint(vivid_renderer_sync_mode_from_caps(counter | ready), ==, counter | ready);
}

static void
test_worker_fd_layout(void)
{
    guint8 body[VIVID_RENDERER_FRAME_READY_FIXED_BYTES] = {0};
    const guint16 op = VIVID_RENDERER_MSG_FRAME_READY;
    g_assert_true(vivid_renderer_fd_count_valid(op, body, sizeof(body), 1));
    g_assert_false(vivid_renderer_fd_count_valid(op, body, sizeof(body), 0));
    vivid_renderer_wire_write_u32(body + VIVID_RENDERER_FRAME_READY_FLAGS_OFFSET,
                                  VIVID_RENDERER_FRAME_ACQUIRE_READY);
    g_assert_true(vivid_renderer_fd_count_valid(op, body, sizeof(body), 0));
    g_assert_false(vivid_renderer_fd_count_valid(op, body, sizeof(body), 1));
    g_assert_false(vivid_renderer_fd_count_valid(op, body, sizeof(body) - 1, 0));
}

static gpointer
wait_for_second_point(gpointer data)
{
    g_autoptr(GError) error = NULL;
    g_assert_true(vivid_renderer_release_timeline_wait(data, 2, 1000, &error));
    g_assert_no_error(error);
    return NULL;
}

static void
test_worker_counter(void)
{
    VividRendererReleaseTimeline timeline;
    g_autoptr(GError) error = NULL;
    g_assert_true(vivid_renderer_release_timeline_init(&timeline, -1, &error));
    g_assert_cmpuint(timeline.mode, ==, VIVID_RENDERER_SYNC_CAP_EVENTFD_TIMELINE);
    int fd = -1, duplicate = -1;
    g_assert_true(vivid_renderer_release_timeline_take_export_fd(&timeline, &fd, &error));
    g_assert_cmpint(fcntl(fd, F_GETFD) & FD_CLOEXEC, !=, 0);
    g_assert_cmpint(fcntl(fd, F_GETFL) & O_NONBLOCK, !=, 0);
    g_assert_false(vivid_renderer_release_timeline_take_export_fd(&timeline, &duplicate, &error));
    g_assert_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT);
    g_clear_error(&error);
    g_assert_cmpuint(vivid_renderer_release_timeline_allocate_point(&timeline), ==, 1);
    g_assert_cmpuint(vivid_renderer_release_timeline_allocate_point(&timeline), ==, 2);
    g_assert_false(vivid_renderer_release_timeline_cancel(&timeline, 1, &error));
    g_assert_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT);
    g_clear_error(&error);
    g_assert_true(vivid_renderer_release_timeline_cancel(&timeline, 2, &error));
    g_assert_false(vivid_renderer_release_timeline_wait(&timeline, 1, 1, &error));
    g_assert_error(error, G_IO_ERROR, G_IO_ERROR_TIMED_OUT);
    g_clear_error(&error);
    g_assert_cmpuint(vivid_renderer_release_timeline_allocate_point(&timeline), ==, 2);
    GThread* first = g_thread_new("release-first", wait_for_second_point, &timeline);
    GThread* second = g_thread_new("release-second", wait_for_second_point, &timeline);
    g_assert_cmpint(eventfd_write(fd, 1), ==, 0);
    g_assert_true(vivid_renderer_release_timeline_wait(&timeline, 1, 1000, &error));
    g_assert_cmpint(eventfd_write(fd, 1), ==, 0);
    g_thread_join(first);
    g_thread_join(second);
    g_assert_true(vivid_renderer_release_timeline_wait(&timeline, 1, 0, &error));
    g_assert_cmpuint(vivid_renderer_release_timeline_allocate_point(&timeline), ==, 3);
    g_assert_cmpuint(vivid_renderer_release_timeline_allocate_point(&timeline), ==, 4);
    g_assert_cmpint(eventfd_write(fd, 2), ==, 0);
    g_assert_true(vivid_renderer_release_timeline_wait(&timeline, 4, 0, &error));
    g_assert_no_error(error);
    close(fd);
    vivid_renderer_release_timeline_clear(&timeline);
    vivid_renderer_release_timeline_clear(&timeline);
}

static void
test_reply_codec(void)
{
    int pair[2];
    g_assert_cmpint(socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, pair), ==, 0);
    int received = -1;
    g_assert_cmpint(vivid_display_recv_release(pair[1], &received), ==, -EAGAIN);
    int fd = eventfd(0, EFD_CLOEXEC);
    g_assert_cmpint(vivid_display_send_release(pair[0], fd), ==, 0);
    close(fd);
    g_assert_cmpint(vivid_display_recv_release(pair[1], &received), ==, 0);
    g_assert_cmpint(received, >=, 0);
    g_assert_cmpint(fcntl(received, F_GETFD) & FD_CLOEXEC, !=, 0);
    close(received);
    g_assert_cmpint(vivid_display_send_release(pair[0], -1), ==, 0);
    g_assert_cmpint(vivid_display_recv_release(pair[1], &received), ==, 0);
    g_assert_cmpint(received, ==, -1);
    const guint8 malformed[] = {1, 0};
    g_assert_cmpint(write(pair[0], malformed, 1), ==, 1);
    g_assert_cmpint(vivid_display_recv_release(pair[1], &received), ==, -EPROTO);
    g_assert_cmpint(write(pair[0], malformed, 2), ==, 2);
    g_assert_cmpint(vivid_display_recv_release(pair[1], &received), ==, -EPROTO);
    close(pair[0]);
    g_assert_cmpint(vivid_display_recv_release(pair[1], &received), ==, -EPIPE);
    close(pair[1]);
}

static void
test_excess_reply_fds(void)
{
    int pair[2], pipe_fds[2];
    g_assert_cmpint(socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, pair), ==, 0);
    g_assert_cmpint(pipe(pipe_fds), ==, 0);
    g_assert_cmpint(fcntl(pipe_fds[0], F_SETFL, O_NONBLOCK), ==, 0);

    /* Duplicate a pipe writer into one oversized control message. Receiving
     * a truncated SCM_RIGHTS record can still install several descriptors.
     * EOF proves that every installed writer was closed on rejection. */
    const int writers[] = {pipe_fds[1], pipe_fds[1], pipe_fds[1]};
    guint8 kind = 1;
    struct iovec iov = { .iov_base = &kind, .iov_len = 1 };
    union {
        struct cmsghdr align;
        guint8 bytes[CMSG_SPACE(sizeof(writers))];
    } control = {0};
    struct msghdr message = {
        .msg_iov = &iov, .msg_iovlen = 1,
        .msg_control = control.bytes, .msg_controllen = sizeof(control.bytes),
    };
    struct cmsghdr* cmsg = CMSG_FIRSTHDR(&message);
    cmsg->cmsg_level = SOL_SOCKET;
    cmsg->cmsg_type = SCM_RIGHTS;
    cmsg->cmsg_len = CMSG_LEN(sizeof(writers));
    memcpy(CMSG_DATA(cmsg), writers, sizeof(writers));
    g_assert_cmpint(sendmsg(pair[0], &message, 0), ==, 1);
    close(pipe_fds[1]);

    int received = -1;
    int rc = vivid_display_recv_release(pair[1], &received);
    g_assert_true(rc == -EMSGSIZE || rc == -EPROTO);
    g_assert_cmpint(received, ==, -1);
    g_assert_cmpint(read(pipe_fds[0], &kind, 1), ==, 0);
    close(pipe_fds[0]);
    close(pair[0]);
    close(pair[1]);
}

static int
take_frame_token(int socket_fd, guint32 expected_output, gboolean ready, gboolean reply,
                 guint64 expected_sequence, guint32 expected_index)
{
    VividDisplayRecvState state;
    vivid_display_recv_state_init(&state);
    g_assert_cmpint(vivid_display_recv_frame_nonblocking(socket_fd, &state), ==,
                    VIVID_DISPLAY_CODEC_FRAME_DONE);
    g_assert_cmpuint(state.opcode, ==, VIVID_DISPLAY_EVT_FRAME_READY);
    guint32 output, index, flags;
    guint64 generation, sequence, target;
    g_assert_cmpint(vivid_display_frame_ready_body_read(state.body, state.body_len,
                    &output, &generation, &index, &sequence, &target, &flags), ==, 0);
    g_assert_cmpuint(output, ==, expected_output);
    g_assert_cmpuint(generation, ==, 5);
    g_assert_cmpuint(sequence, ==, expected_sequence);
    g_assert_cmpuint(index, ==, expected_index);
    g_assert_cmpuint(flags, ==, (reply ? VIVID_DISPLAY_FRAME_RELEASE_SYNC_FILE : 0) |
                                  (ready ? VIVID_DISPLAY_FRAME_ACQUIRE_READY : 0));
    g_assert_cmpuint(state.n_fds, ==, ready ? 1 : 2);
    int token = vivid_display_recv_state_steal_fd(&state, state.n_fds - 1);
    g_assert_cmpint(token, >=, 0);
    vivid_display_recv_state_clear(&state);
    return token;
}

static int
take_token(int socket_fd, guint32 expected_output, gboolean ready, gboolean reply)
{
    return take_frame_token(socket_fd, expected_output, ready, reply, 9, 2);
}

static void
test_delivery(gconstpointer data)
{
    const gboolean ready = GPOINTER_TO_INT(data);
    VividProducerRenderer renderer = {0};
    VividFrameQueue* queue = vivid_frame_queue_new(-1);
    VividFrameSync sync;
    const guint32 caps = vivid_frame_queue_sync_caps(queue);
    g_assert_true(vivid_frame_sync_negotiate(caps, caps, &sync));
    g_assert_cmpuint(sync.release, ==, VIVID_DMABUF_SYNC_CAP_SYNC_FILE_RELEASE);
    int pair[2];
    g_assert_cmpint(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair), ==, 0);
    VividProducerRendererFrame frame = {
        .renderer_instance_id = 42, .release_point = 7, .buffer_index = 2, .sequence = 9,
        .acquire_sync_fd = ready ? -1 : eventfd(1, EFD_CLOEXEC),
    };
    VividFrameDelivery* delivery = vivid_frame_delivery_begin(queue, &renderer, &frame, 2);
    g_assert_cmpint(frame.acquire_sync_fd, ==, -1);
    g_assert_true(vivid_frame_delivery_send(delivery, pair[0], 10, 5, sync,
                                             VIVID_DMABUF_RELAY_MODE_SHADOW_COPY));
    g_assert_true(vivid_frame_delivery_send(delivery, pair[0], 11, 5, sync,
                                             VIVID_DMABUF_RELAY_MODE_SHADOW_COPY));
    vivid_frame_delivery_finish(delivery);
    int first = take_token(pair[1], 10, ready, TRUE);
    int second = take_token(pair[1], 11, ready, TRUE);
    g_assert_cmpint(vivid_display_send_release(second, -1), ==, 0);
    close(second);
    g_assert_cmpint(g_atomic_int_get(&renderer.completions), ==, 0);
    g_assert_cmpint(vivid_display_send_release(first, -1), ==, 0);
    close(first);
    vivid_frame_queue_free(queue, FALSE);
    g_assert_cmpint(renderer.completions, ==, 1);
    g_assert_cmpint(renderer.failures, ==, 0);
    g_assert_cmpint(renderer.refs, ==, 0);
    close(pair[0]);
    close(pair[1]);
}

static void
test_published_frame(void)
{
    VividProducerRenderer renderer = {0};
    VividFrameQueue* queue = vivid_frame_queue_new(-1);
    const VividFrameSync sync = {TRUE, VIVID_DMABUF_SYNC_CAP_SYNC_FILE_RELEASE};
    int pair[2];
    g_assert_cmpint(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair), ==, 0);
    const int acquire = eventfd(1, EFD_CLOEXEC);
    g_assert_cmpint(acquire, >=, 0);
    VividProducerRendererFrame frame = {
        .renderer_instance_id = 42, .release_point = 7, .buffer_index = 2, .sequence = 9,
        .acquire_sync_fd = acquire,
    };
    VividFrameDelivery* delivery = vivid_frame_delivery_begin(queue, &renderer, &frame, 1);
    g_assert_true(vivid_frame_delivery_send(delivery, pair[0], 10, 5, sync,
                                             VIVID_DMABUF_RELAY_MODE_SHADOW_COPY));
    VividFrameDelivery* published = vivid_frame_delivery_ref(delivery);
    vivid_frame_delivery_finish(delivery);
    int token = take_token(pair[1], 10, FALSE, TRUE);
    g_assert_cmpint(vivid_display_send_release(token, -1), ==, 0);
    close(token);

    /* A paused shadow-copy display may have released the slot long before
     * a download starts. The download may then outlive the display and GPU. */
    vivid_frame_queue_free(queue, FALSE);
    VividFrameDelivery* download = vivid_frame_delivery_ref(published);
    vivid_frame_delivery_unref(published);
    g_assert_cmpint(renderer.completions, ==, 0);
    g_assert_cmpuint(vivid_frame_delivery_frame(download)->buffer_index, ==, 2);
    g_assert_cmpint(vivid_frame_delivery_frame(download)->acquire_sync_fd, ==, acquire);
    g_assert_cmpint(fcntl(acquire, F_GETFD), >=, 0);
    vivid_frame_delivery_unref(download);
    g_assert_cmpint(fcntl(acquire, F_GETFD), ==, -1);
    g_assert_cmpint(errno, ==, EBADF);
    g_assert_cmpint(renderer.completions, ==, 1);
    g_assert_cmpint(renderer.failures, ==, 0);
    g_assert_cmpint(renderer.refs, ==, 0);
    close(pair[0]);
    close(pair[1]);
}

static void
test_invalid_release(void)
{
    VividProducerRenderer renderer = {0};
    VividFrameQueue* queue = vivid_frame_queue_new(-1);
    const VividFrameSync sync = {TRUE, VIVID_DMABUF_SYNC_CAP_SYNC_FILE_RELEASE};
    int pair[2];
    g_assert_cmpint(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair), ==, 0);
    VividProducerRendererFrame frame = {
        .renderer_instance_id = 42, .release_point = 7, .buffer_index = 2, .sequence = 9,
        .acquire_sync_fd = -1,
    };
    VividFrameDelivery* delivery = vivid_frame_delivery_begin(queue, &renderer, &frame, 1);
    g_assert_true(vivid_frame_delivery_send(delivery, pair[0], 10, 5, sync,
                                             VIVID_DMABUF_RELAY_MODE_SHADOW_COPY));
    int token = take_token(pair[1], 10, TRUE, TRUE);
    /* A readable eventfd is a valid SCM_RIGHTS payload but never a GPU fence.
     * The release reaper must reject it even when poll reports success. */
    int invalid = eventfd(1, EFD_CLOEXEC);
    g_assert_cmpint(vivid_display_send_release(token, invalid), ==, 0);
    close(invalid);
    close(token);
    VividFrameDelivery* published = vivid_frame_delivery_ref(delivery);
    g_test_expect_message(NULL, G_LOG_LEVEL_WARNING, "*release wait*sync-file*failed*");
    vivid_frame_delivery_finish(delivery);
    vivid_frame_queue_free(queue, FALSE);
    g_test_assert_expected_messages();
    /* Report a failed release immediately, even with a reader still active.
     * Dropping the last hold must never make this failed slot writable. */
    g_assert_cmpint(renderer.failures, ==, 1);
    vivid_frame_delivery_unref(published);
    g_assert_cmpint(renderer.completions, ==, 0);
    g_assert_cmpint(renderer.failures, ==, 1);
    g_assert_cmpint(renderer.refs, ==, 0);
    close(pair[0]);
    close(pair[1]);
}

static int
open_render_node(void)
{
    int count = drmGetDevices2(0, NULL, 0);
    if (count < 1)
        return -1;
    g_autofree drmDevicePtr* devices = g_new0(drmDevicePtr, count);
    count = drmGetDevices2(0, devices, count);
    int fd = -1;
    for (int i = 0; i < count && fd < 0; i++) {
        if (devices[i]->available_nodes & (1 << DRM_NODE_RENDER))
            fd = open(devices[i]->nodes[DRM_NODE_RENDER], O_RDWR | O_CLOEXEC);
    }
    if (count > 0)
        drmFreeDevices(devices, count);
    return fd;
}

static gboolean
stop_loop(gpointer data)
{
    g_main_loop_quit(data);
    return G_SOURCE_REMOVE;
}

static void
dispatch_for(guint milliseconds)
{
    g_autoptr(GMainLoop) loop = g_main_loop_new(NULL, FALSE);
    g_timeout_add(milliseconds, stop_loop, loop);
    g_main_loop_run(loop);
}

static void
test_display_reply(void)
{
    VividProducerRenderer renderer = {0};
    VividFrameQueue* queue = vivid_frame_queue_new(-1);
    g_assert_cmpuint(vivid_frame_queue_direct_release_caps(queue, 10), ==,
                     VIVID_DMABUF_SYNC_CAP_SYNC_FILE_RELEASE);
    const VividFrameSync reply = {TRUE, VIVID_DMABUF_SYNC_CAP_SYNC_FILE_RELEASE};
    int pair[2];
    g_assert_cmpint(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair), ==, 0);
    for (guint pass = 0; pass < 2; pass++) {
        VividProducerRendererFrame frame = {
            .renderer_instance_id = 42, .release_point = 7, .buffer_index = 2, .sequence = 9,
            .acquire_sync_fd = -1,
        };
        VividFrameDelivery* delivery = vivid_frame_delivery_begin(queue, &renderer, &frame, 2);
        for (guint32 id = 10; id <= 11; id++)
            g_assert_true(vivid_frame_delivery_send(delivery, pair[0], id, 5, reply,
                                                     VIVID_DMABUF_RELAY_MODE_DIRECT_IMPORT));
        vivid_frame_delivery_finish(delivery);
        int first = take_token(pair[1], 10, TRUE, TRUE);
        int second = take_token(pair[1], 11, TRUE, TRUE);
        g_assert_cmpint(vivid_display_send_release(second, -1), ==, 0);
        close(second);
        while (g_main_context_iteration(NULL, FALSE)) {}
        g_assert_cmpint(renderer.completions, ==, pass);
        /* The reply endpoint closes immediately after the packet. Process
         * the last message despite HUP, and verify any supplied fence. */
        int fence = pass ? eventfd(1, EFD_CLOEXEC) : -1;
        g_assert_cmpint(vivid_display_send_release(first, fence), ==, 0);
        close(first);
        if (pass) {
            close(fence);
            g_test_expect_message(NULL, G_LOG_LEVEL_WARNING, "*direct release stalled*");
        }
        while (g_main_context_iteration(NULL, FALSE)) {}
        g_test_assert_expected_messages();
        g_assert_cmpint(renderer.completions, ==, 1);
        g_assert_cmpint(renderer.failures, ==, pass);
        g_assert_cmpint(renderer.refs, ==, 0);
    }
    g_assert_cmpuint(vivid_frame_queue_direct_release_caps(queue, 10), ==, 0);
    g_assert_cmpuint(vivid_frame_queue_direct_release_caps(queue, 11), !=, 0);
    vivid_frame_queue_free(queue, FALSE);
    close(pair[0]);
    close(pair[1]);
}

static void
test_transition_slot(void)
{
    const VividFrameSync sync = {TRUE, VIVID_DMABUF_SYNC_CAP_SYNC_FILE_RELEASE};
    int pair[2];
    g_assert_cmpint(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair), ==, 0);
    VividFrameSlot* slot = vivid_frame_slot_new();
    for (guint pass = 0; pass < 2; ++pass) {
        VividFrameQueue* queue = vivid_frame_queue_new(-1);
        VividProducerRendererFrame frame = {
            .buffer_index = 2, .sequence = 9, .acquire_sync_fd = -1,
        };
        g_assert_true(vivid_frame_slot_available(slot));
        VividFrameDelivery* delivery = vivid_frame_delivery_begin(queue, NULL, &frame, 2);
        vivid_frame_delivery_track_slot(delivery, slot);
        g_assert_true(vivid_frame_delivery_send(delivery, pair[0], 10, 5, sync,
                                                 VIVID_DMABUF_RELAY_MODE_DIRECT_IMPORT));
        g_assert_true(vivid_frame_delivery_send(delivery, pair[0], 11, 5, sync,
                                                 VIVID_DMABUF_RELAY_MODE_SHADOW_COPY));
        VividFrameDelivery* download = vivid_frame_delivery_ref(delivery);
        vivid_frame_delivery_finish(delivery);
        int direct = take_token(pair[1], 10, TRUE, TRUE);
        int copy = take_token(pair[1], 11, TRUE, TRUE);

        /* A simultaneous clone copy keeps the image busy after a direct
         * release. An abandoned direct import must never become writable. */
        if (pass == 0)
            g_assert_cmpint(vivid_display_send_release(direct, -1), ==, 0);
        else
            g_test_expect_message(NULL, G_LOG_LEVEL_WARNING, "*direct release stalled*");
        close(direct);
        while (g_main_context_iteration(NULL, FALSE)) {}
        g_test_assert_expected_messages();
        g_assert_false(vivid_frame_slot_available(slot));
        g_assert_cmpint(vivid_display_send_release(copy, -1), ==, 0);
        close(copy);
        vivid_frame_queue_free(queue, FALSE);
        g_assert_false(vivid_frame_slot_available(slot));
        vivid_frame_delivery_unref(download);
        g_assert_cmpint(vivid_frame_slot_available(slot), ==, pass == 0);
    }
    vivid_frame_slot_retire(slot);

    /* A retired animation has no writable successor in its old generation.
     * Dropping the last hold after teardown must not downgrade a new pool. */
    VividFrameQueue* queue = vivid_frame_queue_new(-1);
    VividProducerRendererFrame frame = {
        .buffer_index = 2, .sequence = 9, .acquire_sync_fd = -1,
    };
    slot = vivid_frame_slot_new();
    VividFrameDelivery* delivery = vivid_frame_delivery_begin(queue, NULL, &frame, 1);
    vivid_frame_delivery_track_slot(delivery, slot);
    g_assert_true(vivid_frame_delivery_send(delivery, pair[0], 10, 5, sync,
                                             VIVID_DMABUF_RELAY_MODE_DIRECT_IMPORT));
    vivid_frame_delivery_finish(delivery);
    vivid_frame_slot_retire(slot);
    close(take_token(pair[1], 10, TRUE, TRUE));
    while (g_main_context_iteration(NULL, FALSE)) {}
    g_assert_cmpuint(vivid_frame_queue_direct_release_caps(queue, 10), !=, 0);
    vivid_frame_queue_free(queue, FALSE);
    close(pair[0]);
    close(pair[1]);
}

static void
test_display_pause(void)
{
    VividProducerRenderer renderer = { .expected_points = { 2, 1, 3 } };
    VividFrameQueue* queue = vivid_frame_queue_new(-1);
    const VividFrameSync sync = {TRUE, VIVID_DMABUF_SYNC_CAP_SYNC_FILE_RELEASE};
    int pair[2];
    g_assert_cmpint(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair), ==, 0);
    VividProducerRendererFrame frame = {
        .renderer_instance_id = 42, .release_point = 1, .sequence = 1, .acquire_sync_fd = -1,
    };
    VividFrameDelivery* delivery = vivid_frame_delivery_begin(queue, &renderer, &frame, 1);
    g_assert_true(vivid_frame_delivery_send(delivery, pair[0], 10, 5, sync,
                                             VIVID_DMABUF_RELAY_MODE_DIRECT_IMPORT));
    vivid_frame_delivery_finish(delivery);
    int first = take_frame_token(pair[1], 10, TRUE, TRUE, 1, 0);
    g_assert_cmpuint(renderer.last_forwarded_point, ==, 1);

    /* Separate worker notifications can fill the ring after PAUSE. Only
     * the superseded frame may be completed before the display replies. */
    VividProducerRendererFrame tail[2];
    for (guint i = 0; i < G_N_ELEMENTS(tail); i++) {
        tail[i] = (VividProducerRendererFrame) {
            .renderer_instance_id = 42, .release_point = i + 2, .sequence = i + 2,
            .buffer_index = i + 1, .acquire_sync_fd = eventfd(1, EFD_CLOEXEC),
        };
        g_assert_cmpint(tail[i].acquire_sync_fd, >=, 0);
        g_queue_push_tail(&renderer.frames, &tail[i]);
        vivid_frame_queue_trim(&renderer, 1);
        g_assert_cmpuint(renderer.frames.length, ==, 1);
        g_assert_cmpuint(renderer.last_forwarded_point, ==, 1);
    }
    dispatch_for(550);
    g_assert_cmpint(renderer.completions, ==, 1);
    g_assert_true(vivid_producer_renderer_next_dmabuf_frame(&renderer, &frame));
    delivery = vivid_frame_delivery_begin(queue, &renderer, &frame, 1);
    g_assert_true(vivid_frame_delivery_send(delivery, pair[0], 10, 5, sync,
                                             VIVID_DMABUF_RELAY_MODE_DIRECT_IMPORT));
    vivid_frame_delivery_finish(delivery);
    int replacement = take_frame_token(pair[1], 10, FALSE, TRUE, 3, 2);
    g_assert_cmpuint(renderer.last_forwarded_point, ==, 3);
    g_assert_cmpint(vivid_display_send_release(first, -1), ==, 0);
    close(first);
    while (g_main_context_iteration(NULL, FALSE)) {}
    g_assert_cmpint(renderer.completions, ==, 2);
    g_assert_cmpint(vivid_display_send_release(replacement, -1), ==, 0);
    close(replacement);
    while (g_main_context_iteration(NULL, FALSE)) {}
    vivid_frame_queue_free(queue, FALSE);
    g_assert_cmpint(renderer.completions, ==, 3);
    g_assert_cmpint(renderer.failures, ==, 0);
    g_assert_cmpint(renderer.refs, ==, 0);
    close(pair[0]);
    close(pair[1]);
}

static void
test_display_lifetime(void)
{
    int fd = open_render_node();
    VividFrameQueue* queue = vivid_frame_queue_new(fd);
    if (!(vivid_frame_queue_direct_release_caps(queue, 10) & VIVID_DMABUF_SYNC_CAP_SYNCOBJ_BINARY)) {
        vivid_frame_queue_free(queue, FALSE);
        if (fd >= 0)
            close(fd);
        g_test_skip("No render node with syncobj events");
        return;
    }
    VividProducerRenderer paused = {0}, active = {0};
    int pair[2];
    g_assert_cmpint(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair), ==, 0);
    const VividFrameSync binary = {TRUE, VIVID_DMABUF_SYNC_CAP_SYNCOBJ_BINARY};
    const VividFrameSync reply = {TRUE, VIVID_DMABUF_SYNC_CAP_SYNC_FILE_RELEASE};
    VividProducerRendererFrame frame = {
        .renderer_instance_id = 42, .release_point = 7, .buffer_index = 2, .sequence = 9,
        .acquire_sync_fd = -1,
    };
    VividFrameDelivery* delivery = vivid_frame_delivery_begin(queue, &paused, &frame, 2);
    g_assert_true(vivid_frame_delivery_send(delivery, pair[0], 10, 5, binary,
                                             VIVID_DMABUF_RELAY_MODE_DIRECT_IMPORT));
    g_assert_true(vivid_frame_delivery_send(delivery, pair[0], 11, 5, reply,
                                             VIVID_DMABUF_RELAY_MODE_SHADOW_COPY));
    vivid_frame_delivery_finish(delivery);
    int held = take_token(pair[1], 10, TRUE, FALSE);
    int copy = take_token(pair[1], 11, TRUE, TRUE);
    g_assert_cmpint(vivid_display_send_release(copy, -1), ==, 0);
    close(copy);
    delivery = vivid_frame_delivery_begin(queue, &active, &frame, 1);
    g_assert_true(vivid_frame_delivery_send(delivery, pair[0], 12, 5, binary,
                                             VIVID_DMABUF_RELAY_MODE_DIRECT_IMPORT));
    vivid_frame_delivery_finish(delivery);
    int released = take_token(pair[1], 12, TRUE, FALSE);
    guint32 handle;
    guint64 point = 1;
    g_assert_cmpint(drmSyncobjFDToHandle(fd, released, &handle), ==, 0);
    g_assert_cmpint(drmSyncobjTimelineSignal(fd, &handle, &point, 1), ==, 0);
    drmSyncobjDestroy(fd, handle);
    close(released);
    /* A retained frame outlives the ordinary release timeout. Other outputs
     * can still return their slots while this one remains displayed. */
    dispatch_for(550);
    g_assert_cmpint(active.completions, ==, 1);
    g_assert_cmpint(paused.completions, ==, 0);
    g_assert_cmpint(paused.failures, ==, 0);
    vivid_frame_queue_end_generation(queue, 10, 5);
    g_test_expect_message(NULL, G_LOG_LEVEL_WARNING, "*direct release stalled*");
    dispatch_for(550);
    g_test_assert_expected_messages();
    g_assert_cmpint(paused.failures, ==, 1);
    g_assert_cmpuint(vivid_frame_queue_direct_release_caps(queue, 10), ==, 0);
    g_assert_true(vivid_frame_queue_direct_release_caps(queue, 12) & VIVID_DMABUF_SYNC_CAP_SYNCOBJ_BINARY);
    vivid_frame_queue_forget_output(queue, 10);
    g_assert_true(vivid_frame_queue_direct_release_caps(queue, 10) & VIVID_DMABUF_SYNC_CAP_SYNCOBJ_BINARY);
    close(held);

    delivery = vivid_frame_delivery_begin(queue, &active, &frame, 1);
    g_assert_true(vivid_frame_delivery_send(delivery, pair[0], 12, 5, binary,
                                             VIVID_DMABUF_RELAY_MODE_DIRECT_IMPORT));
    vivid_frame_delivery_finish(delivery);
    close(take_token(pair[1], 12, TRUE, FALSE));
    vivid_frame_queue_retire_renderer(queue, &active);
    vivid_frame_queue_free(queue, FALSE);
    g_assert_cmpint(active.completions, ==, 1);
    g_assert_cmpint(active.failures, ==, 0);
    g_assert_cmpint(active.refs, ==, 0);
    g_assert_cmpint(paused.refs, ==, 0);
    close(pair[0]);
    close(pair[1]);
    close(fd);
}

int
main(int argc, char** argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/sync/negotiate", test_negotiation);
    g_test_add_func("/sync/worker/modes", test_worker_sync_modes);
    g_test_add_func("/sync/worker/fd-layout", test_worker_fd_layout);
    g_test_add_func("/sync/worker/counter", test_worker_counter);
    g_test_add_func("/sync/reply/codec", test_reply_codec);
    g_test_add_func("/sync/reply/excess-fds", test_excess_reply_fds);
    g_test_add_data_func("/sync/reply/ready", GINT_TO_POINTER(TRUE), test_delivery);
    g_test_add_data_func("/sync/reply/acquire", GINT_TO_POINTER(FALSE), test_delivery);
    g_test_add_func("/sync/display/published-frame", test_published_frame);
    g_test_add_func("/sync/reply/invalid", test_invalid_release);
    g_test_add_func("/sync/display/reply", test_display_reply);
    g_test_add_func("/sync/display/transition-slot", test_transition_slot);
    g_test_add_func("/sync/display/pause", test_display_pause);
    g_test_add_func("/sync/display/lifetime", test_display_lifetime);
    return g_test_run();
}
