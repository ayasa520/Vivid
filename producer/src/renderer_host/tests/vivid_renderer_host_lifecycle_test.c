/* SPDX-License-Identifier: GPL-2.0-only */
#include "vivid_renderer_host.h"

#include <gio/gio.h>
#include <string.h>
#include <sys/eventfd.h>
#include <unistd.h>

typedef struct {
    gint peer_fd;
    VividRendererHost* host;
    guint shutdowns;
} TestBackend;

static gboolean
disconnect_during_init(VividRendererHost* host,
                       const VividRendererHostInit* init,
                       guint64 request_id,
                       gpointer data,
                       GError** error)
{
    (void)init;
    (void)request_id;
    TestBackend* backend = data;
    backend->host = host;
    VividRendererPacket hello;
    vivid_renderer_packet_init(&hello);
    g_assert_cmpint(vivid_renderer_transport_receive(
        backend->peer_fd, 1, VIVID_RENDERER_DIRECTION_WORKER_TO_DAEMON, &hello),
        ==, VIVID_RENDERER_TRANSPORT_OK);
    g_assert_cmpuint(hello.header.opcode, ==, VIVID_RENDERER_MSG_HELLO);
    vivid_renderer_packet_clear(&hello);
    close(backend->peer_fd);
    g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED, "initialization interrupted");
    return FALSE;
}

static void
finish_backend(VividRendererHost* host, gpointer data)
{
    TestBackend* backend = data;
    g_assert_true(host == backend->host);
    backend->shutdowns++;

    /* A relay may already have taken its last frame when the peer leaves.
     * The host must still reject it and consume its fd during shutdown. */
    guint8 payload[VIVID_RENDERER_FRAME_READY_FIXED_BYTES] = {0};
    gint fd = eventfd(1, EFD_CLOEXEC);
    g_assert_cmpint(fd, >=, 0);
    g_autoptr(GError) error = NULL;
    g_assert_false(vivid_renderer_host_publish_moved(
        host, VIVID_RENDERER_MSG_FRAME_READY, 0, payload, sizeof(payload), &fd, 1, &error));
    g_assert_error(error, G_IO_ERROR, G_IO_ERROR_CLOSED);
    g_assert_cmpint(fd, ==, -1);
}

int
main(void)
{
    gint sockets[2];
    g_assert_cmpint(vivid_renderer_transport_socket_pair(sockets), ==, 0);
    TestBackend state = { .peer_fd = sockets[0] };
    const VividRendererHostBackend backend = {
        .renderer_id = "test",
        .kind = VIVID_RENDERER_KIND_VIDEO,
        .initialize = disconnect_during_init,
        .shutdown = finish_backend,
    };

    /* Queue INIT before running the host so the disconnect is deterministic. */
    guint8 payload[VIVID_RENDERER_INIT_FIXED_BYTES + 6] = {0};
    vivid_renderer_wire_write_u32(payload + VIVID_RENDERER_INIT_RENDERER_KIND_OFFSET, backend.kind);
    vivid_renderer_wire_write_u32(payload + VIVID_RENDERER_INIT_RENDERER_ID_LENGTH_OFFSET, 4);
    vivid_renderer_wire_write_u32(payload + VIVID_RENDERER_INIT_PROJECT_PATH_LENGTH_OFFSET, 1);
    vivid_renderer_wire_write_u32(payload + VIVID_RENDERER_INIT_RENDER_NODE_LENGTH_OFFSET, 1);
    memcpy(payload + VIVID_RENDERER_INIT_FIXED_BYTES, "test//", 6);
    g_assert_cmpint(vivid_renderer_transport_send_borrowed(
        sockets[0], 1, VIVID_RENDERER_DIRECTION_DAEMON_TO_WORKER, VIVID_RENDERER_MSG_INIT,
        1, payload, sizeof(payload), NULL, 0), ==, VIVID_RENDERER_TRANSPORT_OK);

    g_autofree gchar* ipc_arg = g_strdup_printf("--renderer-ipc-fd=%d", sockets[1]);
    gchar* args[] = { "worker", ipc_arg, "--renderer-id=test", "--renderer-instance-id=1", NULL };
    g_assert_cmpint(vivid_renderer_host_run(4, args, &backend, &state), ==, 1);
    g_assert_cmpuint(state.shutdowns, ==, 1);
    return 0;
}
