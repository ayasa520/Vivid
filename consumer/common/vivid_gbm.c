#include "vivid_gbm.h"

#include <drm_fourcc.h>
#include <stddef.h>

#ifdef VIVID_HAVE_GBM
#include <fcntl.h>
#include <gbm.h>
#include <unistd.h>
#endif

struct gbm_device*
vivid_gbm_open(const char* render_node)
{
#ifdef VIVID_HAVE_GBM
    int fd = open(render_node, O_RDWR | O_CLOEXEC);
    if (fd < 0)
        return NULL;
    struct gbm_device* device = gbm_create_device(fd);
    if (!device)
        close(fd);
    return device;
#else
    (void)render_node;
    return NULL;
#endif
}

void
vivid_gbm_close(struct gbm_device* device)
{
#ifdef VIVID_HAVE_GBM
    if (!device)
        return;
    int fd = gbm_device_get_fd(device);
    gbm_device_destroy(device);
    close(fd);
#else
    (void)device;
#endif
}

int
vivid_gbm_rgba_plane_count(struct gbm_device* device, uint32_t fourcc, uint64_t modifier)
{
    /* All packed RGBA formats in display-v1 use one plane for LINEAR. */
    if (modifier == DRM_FORMAT_MOD_LINEAR)
        return 1;
#ifdef VIVID_HAVE_GBM
    if (!device)
        return 0;
    int count = gbm_device_get_format_modifier_plane_count(device, fourcc, modifier);
    if (count > 0)
        return count;

    /* Some backends can allocate an EGL-importable layout even when the
     * modifier query cannot describe its auxiliary planes. */
    struct gbm_bo* bo = gbm_bo_create_with_modifiers(device, 64, 64, fourcc, &modifier, 1);
    if (!bo)
        return 0;
    count = gbm_bo_get_plane_count(bo);
    gbm_bo_destroy(bo);
    return count;
#else
    (void)device;
    (void)fourcc;
    return 0;
#endif
}
