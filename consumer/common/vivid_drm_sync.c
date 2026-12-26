#define _GNU_SOURCE

#include "vivid_drm_sync.h"

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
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

/* Import the producer's syncobj into this DRM file just for the operation.
 * A copied frame completes with the GPU fence. A skipped frame has no GPU
 * work and passes -1 to signal immediately. All three descriptors are borrowed. */
int
vivid_drm_sync_release(int drm_fd, int syncobj_fd, int sync_file_fd)
{
    uint32_t handle = 0;
    if (drmSyncobjFDToHandle(drm_fd, syncobj_fd, &handle) != 0)
        return -errno;

    const int rc = sync_file_fd >= 0
        ? drmSyncobjImportSyncFile(drm_fd, handle, sync_file_fd)
        : drmSyncobjSignal(drm_fd, &handle, 1);
    const int result = rc == 0 ? 0 : -errno;
    drmSyncobjDestroy(drm_fd, handle);
    return result;
}

int
vivid_drm_sync_drain(int socket_fd, VividDisplayRecvState* state, int drm_fd)
{
    /* Stop new sends before draining a closing display connection. A frame
     * still in the socket never reached the GPU, but the producer already
     * waits for its release. All outputs on this connection share the same
     * synchronization device. The caller retains ownership of both files. */
    shutdown(socket_fd, SHUT_RDWR);
    int result = 0;
    while (vivid_display_recv_frame_nonblocking(socket_fd, state) ==
           VIVID_DISPLAY_CODEC_FRAME_DONE) {
        if (state->opcode == VIVID_DISPLAY_EVT_FRAME_READY &&
            state->n_fds == VIVID_DISPLAY_FRAME_READY_FD_COUNT && state->fds[1] >= 0) {
            const int rc = vivid_drm_sync_release(drm_fd, state->fds[1], -1);
            if (rc < 0)
                result = rc;
        }
        vivid_display_recv_state_clear(state);
    }
    return result;
}
