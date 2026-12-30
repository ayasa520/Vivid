/* SPDX-License-Identifier: GPL-2.0-only */
#include "vivid_drm_sync.h"
#include "../../../common/vivid_sync_file.h"

#include <errno.h>
#include <fcntl.h>
#include <glib.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <unistd.h>

static void
test_binding(void)
{
    int drm_fd = 123;
    g_assert_cmpint(vivid_frame_sync_bind(VIVID_DISPLAY_SYNC_MODE_SYNC_FILE, NULL, &drm_fd), ==, 0);
    g_assert_cmpint(drm_fd, ==, -1);
    g_assert_cmpint(vivid_frame_sync_bind(VIVID_DISPLAY_SYNC_MODE_SYNCOBJ, "", &drm_fd), ==, -ENODEV);
    g_assert_cmpint(vivid_frame_sync_bind(NULL, "", &drm_fd), ==, -ENODEV);
    g_assert_cmpint(vivid_frame_sync_bind("unsupported", NULL, &drm_fd), ==, -EPROTO);
}

static void
test_take(void)
{
    VividDisplayRecvState state;
    vivid_display_recv_state_init(&state);
    int acquire_fd, token_fd;
    const uint32_t reply = VIVID_DISPLAY_FRAME_RELEASE_SYNC_FILE;
    const uint32_t ready = VIVID_DISPLAY_FRAME_ACQUIRE_READY;
    int channel[2];
    g_assert_cmpint(socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, channel), ==, 0);
    state.fds[0] = channel[0];
    state.n_fds = 1;
    /* A missing acquire FD must not silently become a host-complete frame.
     * Failed validation leaves all descriptors owned by the receive state. */
    g_assert_cmpint(vivid_frame_sync_take(&state, reply, &acquire_fd, &token_fd), ==, -EPROTO);
    g_assert_cmpint(state.fds[0], ==, channel[0]);
    g_assert_cmpint(vivid_frame_sync_take(&state, reply | ready, &acquire_fd, &token_fd), ==, 0);
    g_assert_cmpint(acquire_fd, ==, -1);
    g_assert_cmpint(token_fd, ==, channel[0]);
    vivid_display_recv_state_clear(&state);
    int fence = -1;
    g_assert_cmpint(vivid_frame_sync_release(-1, token_fd, -EBADF), ==, -EBADF);
    g_assert_cmpint(vivid_display_recv_release(channel[1], &fence), ==, -EAGAIN);
    g_assert_cmpint(vivid_frame_sync_release(-1, token_fd, -1), ==, 0);
    g_assert_cmpint(vivid_display_recv_release(channel[1], &fence), ==, 0);
    g_assert_cmpint(fence, ==, -1);

    // Exercise the two-FD layout and verify that the wait remains pollable.
    int pending = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    state.fds[0] = pending;
    state.fds[1] = channel[0];
    state.n_fds = 2;
    g_assert_cmpint(vivid_frame_sync_take(&state, reply | ready, &acquire_fd, &token_fd), ==, -EPROTO);
    g_assert_cmpint(vivid_frame_sync_take(&state, reply, &acquire_fd, &token_fd), ==, 0);
    vivid_display_recv_state_clear(&state);
    g_assert_cmpint(acquire_fd, ==, pending);
    g_assert_cmpint(token_fd, ==, channel[0]);
    g_assert_cmpint(vivid_sync_file_wait(acquire_fd, 0), ==, -ETIMEDOUT);
    g_assert_cmpint(eventfd_write(pending, 1), ==, 0);
    /* Readability by itself does not turn an eventfd into a GPU fence. */
    g_assert_cmpint(vivid_sync_file_wait(acquire_fd, 0), ==, -ENOTTY);
    close(acquire_fd);
    close(token_fd);
    close(channel[1]);
}

static void
test_drain(void)
{
    int display[2], replies[2];
    g_assert_cmpint(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, display), ==, 0);
    // Teardown can see different generations and both acquire layouts. The
    // unsignaled first acquire must not delay a skip that submits no work.
    int acquire = eventfd(0, EFD_CLOEXEC);
    for (unsigned i = 0; i < G_N_ELEMENTS(replies); i++) {
        int channel[2];
        g_assert_cmpint(socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, channel), ==, 0);
        replies[i] = channel[1];
        uint8_t body[VIVID_DISPLAY_FRAME_READY_BODY_BYTES];
        uint32_t flags = VIVID_DISPLAY_FRAME_RELEASE_SYNC_FILE |
                         (i ? VIVID_DISPLAY_FRAME_ACQUIRE_READY : 0);
        vivid_display_frame_ready_body_write(body, 1, i + 1, 0, i + 1, 0, flags);
        const int fds[] = {acquire, channel[0]};
        g_assert_cmpint(vivid_display_send_frame(display[0], VIVID_DISPLAY_EVT_FRAME_READY,
                        body, sizeof(body), fds + i, 2 - i), ==, 0);
        close(channel[0]);
    }
    close(acquire);
    VividDisplayRecvState state;
    vivid_display_recv_state_init(&state);
    g_assert_cmpint(vivid_frame_sync_drain(display[1], &state, -1), ==, 0);
    vivid_display_recv_state_clear(&state);
    for (unsigned i = 0; i < G_N_ELEMENTS(replies); i++) {
        int fence = -1;
        g_assert_cmpint(vivid_display_recv_release(replies[i], &fence), ==, 0);
        g_assert_cmpint(fence, ==, -1);
        g_assert_cmpint(vivid_display_recv_release(replies[i], &fence), ==, -EPIPE);
        close(replies[i]);
    }
    close(display[0]);
    close(display[1]);
}

int
main(int argc, char** argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/frame-sync/binding", test_binding);
    g_test_add_func("/frame-sync/take", test_take);
    g_test_add_func("/frame-sync/drain", test_drain);
    return g_test_run();
}
