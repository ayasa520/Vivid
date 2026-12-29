#define _GNU_SOURCE

#include "vivid_drm_sync.h"

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>
#include <xf86drm.h>

/* Linux uses the minor number in the render node name. Check the device
 * exposed to this consumer before advertising it alongside the Vulkan UUID. */
void
vivid_drm_render_node(uint32_t render_major, uint32_t render_minor,
                      char* node, size_t size)
{
    snprintf(node, size, DRM_DIR_NAME "/" DRM_RENDER_MINOR_NAME "%u", render_minor);
    struct stat st;
    if (stat(node, &st) != 0 || !S_ISCHR(st.st_mode) ||
        major(st.st_rdev) != render_major || minor(st.st_rdev) != render_minor)
        node[0] = '\0';
}

/* Keep the DRM file open for the lifetime of the imported pool. Every frame
 * gets a distinct syncobj, but its handle only needs a live DRM file. */
int
vivid_drm_sync_open(const char* render_node)
{
    if (!render_node || !*render_node)
        return -ENODEV;

    const int fd = open(render_node, O_RDWR | O_CLOEXEC);
    if (fd < 0)
        return -errno;

    uint64_t supported = 0;
    if (drmGetCap(fd, DRM_CAP_SYNCOBJ, &supported) == 0 && supported)
        return fd;

    close(fd);
    return -ENOTSUP;
}

bool
vivid_drm_sync_supported(const char* render_node)
{
    const int fd = vivid_drm_sync_open(render_node);
    if (fd < 0)
        return false;
    close(fd);
    return true;
}

int
vivid_frame_sync_bind(const char* mode, const char* render_node, int* drm_fd)
{
    if (!drm_fd)
        return -EINVAL;
    *drm_fd = -1;
    if (mode && strcmp(mode, VIVID_DISPLAY_SYNC_MODE_SYNC_FILE) == 0)
        return 0;
    if (mode && *mode && strcmp(mode, VIVID_DISPLAY_SYNC_MODE_SYNCOBJ) != 0)
        return -EPROTO;
    const int fd = vivid_drm_sync_open(render_node);
    if (fd < 0)
        return fd;
    *drm_fd = fd;
    return 0;
}

int
vivid_frame_sync_take(VividDisplayRecvState* state, uint32_t flags,
                      int* acquire_fd, int* release_fd)
{
    if (!acquire_fd || !release_fd || acquire_fd == release_fd)
        return -EINVAL;
    *acquire_fd = -1;
    *release_fd = -1;
    if (!state || state->n_fds != vivid_display_frame_fd_count(flags))
        return -EPROTO;
    for (size_t i = 0; i < state->n_fds; ++i) {
        if (state->fds[i] < 0)
            return -EBADF;
    }
    *acquire_fd = state->n_fds == 2 ? vivid_display_recv_state_steal_fd(state, 0) : -1;
    *release_fd = vivid_display_recv_state_steal_fd(state, state->n_fds - 1);
    return 0;
}

/* Import the producer's syncobj into this DRM file just for the operation.
 * A copied frame completes with the GPU fence. A skipped frame has no GPU
 * work and passes -1 to signal immediately. All three descriptors are borrowed. */
int
vivid_frame_sync_release(int drm_fd, int token_fd, int sync_file_fd)
{
    if (drm_fd < -1 || token_fd < 0 || sync_file_fd < -1)
        return -EBADF;
    if (drm_fd == -1)
        return vivid_display_send_release(token_fd, sync_file_fd);
    uint32_t handle = 0;
    if (drmSyncobjFDToHandle(drm_fd, token_fd, &handle) != 0)
        return -errno;

    const int rc = sync_file_fd >= 0
        ? drmSyncobjImportSyncFile(drm_fd, handle, sync_file_fd)
        : drmSyncobjSignal(drm_fd, &handle, 1);
    const int result = rc == 0 ? 0 : -errno;
    drmSyncobjDestroy(drm_fd, handle);
    return result;
}

int
vivid_frame_sync_drain(int socket_fd, VividDisplayRecvState* state, int drm_fd)
{
    /* Stop new sends before draining a closing display connection. A frame
     * still in the socket never reached the GPU, but the producer already
     * waits for its release. All outputs on this connection share the same
     * synchronization device. The caller retains ownership of both files. */
    shutdown(socket_fd, SHUT_RDWR);
    int result = 0;
    while (vivid_display_recv_frame_nonblocking(socket_fd, state) ==
           VIVID_DISPLAY_CODEC_FRAME_DONE) {
        if (state->opcode == VIVID_DISPLAY_EVT_FRAME_READY) {
            uint32_t output, index, flags;
            uint64_t generation, sequence, target;
            if (vivid_display_frame_ready_body_read(state->body, state->body_len, &output,
                    &generation, &index, &sequence, &target, &flags) < 0 ||
                state->n_fds != vivid_display_frame_fd_count(flags)) {
                result = -EPROTO;
            } else {
                /* During teardown different generations may still be queued.
                 * Dispatch on the frame's token type, not the last bind. */
                const int token = state->fds[state->n_fds - 1];
                const int rc = flags & VIVID_DISPLAY_FRAME_RELEASE_SYNC_FILE
                    ? vivid_display_send_release(token, -1)
                    : (drm_fd < 0 ? -ENODEV : vivid_frame_sync_release(drm_fd, token, -1));
                if (rc < 0)
                    result = rc;
            }
        }
        vivid_display_recv_state_clear(state);
    }
    return result;
}
