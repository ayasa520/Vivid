#pragma once

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <unistd.h>
#include <xf86drm.h>

/* Keep the DRM file open for the lifetime of the imported pool. Every frame
 * gets a distinct syncobj, but its handle only needs a live DRM file. */
static inline int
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
static inline int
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
