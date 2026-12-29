#define _GNU_SOURCE

#include "vivid_wayland_drm.h"

#include "vivid_drm_sync.h"
#include "vivid_wayland_drm_fourcc.h"
#include "vivid_wayland_log.h"
#include "vivid_wayland_util.h"

#include <ctype.h>
#include <errno.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>

bool
vivid_wayland_fourcc_supported(uint32_t fourcc)
{
    return ww_drm_fourcc_supported(fourcc);
}

/* The wallpaper layer is opaque and the EGL path disables blending. Use
 * the corresponding packed RGB view so a compositor need not interpret
 * straight alpha. Check modifier and plane compatibility before offering it. */
uint32_t
vivid_wayland_opaque_fourcc(uint32_t fourcc)
{
    switch (fourcc) {
    case WW_DRM_FORMAT_ABGR8888: return WW_DRM_FORMAT_XBGR8888;
    case WW_DRM_FORMAT_ARGB8888: return WW_DRM_FORMAT_XRGB8888;
    case WW_DRM_FORMAT_RGBA8888: return WW_DRM_FORMAT_RGBX8888;
    case WW_DRM_FORMAT_BGRA8888: return WW_DRM_FORMAT_BGRX8888;
    default: return fourcc;
    }
}

void
vivid_wayland_append_diag(VividWaylandGpuIdentity* identity, const char* fmt, ...)
{
    if (!identity || !fmt)
        return;
    size_t used = strlen(identity->diagnostics);
    if (used + 1 >= sizeof(identity->diagnostics))
        return;
    va_list args;
    va_start(args, fmt);
    vsnprintf(identity->diagnostics + used,
              sizeof(identity->diagnostics) - used,
              fmt,
              args);
    va_end(args);
}

bool
vivid_wayland_finish_release(int drm_fd, int token_fd, int sync_file_fd, const char* context)
{
    const int rc = vivid_frame_sync_release(drm_fd, token_fd, sync_file_fd);
    if (rc < 0)
        vivid_wayland_warn("frame release failed context=%s: %s", context, strerror(-rc));
    return rc == 0;
}

void
vivid_wayland_signal_release(int drm_fd, int token_fd, const char* context)
{
    vivid_wayland_finish_release(drm_fd, token_fd, -1, context);
}

static char*
read_sysfs_text(const char* path, char* buffer, size_t buffer_size)
{
    FILE* file = fopen(path, "r");
    if (!file)
        return NULL;
    if (!fgets(buffer, (int)buffer_size, file)) {
        fclose(file);
        return NULL;
    }
    fclose(file);
    size_t len = strlen(buffer);
    while (len > 0 && (buffer[len - 1] == '\n' || buffer[len - 1] == '\r'))
        buffer[--len] = '\0';
    return buffer;
}

static const char*
vendor_from_id_text(const char* text)
{
    if (!text || !text[0])
        return NULL;
    unsigned long id = strtoul(text, NULL, 0);
    switch (id) {
    case 0x10de:
        return "nvidia";
    case 0x8086:
        return "intel";
    case 0x1002:
    case 0x1022:
        return "amd";
    default:
        return NULL;
    }
}

void
vivid_wayland_gpu_identity_from_render_node(VividWaylandGpuIdentity* identity)
{
    if (!identity || !identity->render_node[0])
        return;

    struct stat st;
    if (stat(identity->render_node, &st) != 0) {
        vivid_wayland_append_diag(identity,
                                  " stat(%s) failed: %s;",
                                  identity->render_node,
                                  strerror(errno));
        return;
    }

    char device_path[256];
    snprintf(device_path,
             sizeof(device_path),
             "/sys/dev/char/%u:%u/device",
             major(st.st_rdev),
             minor(st.st_rdev));

    char resolved[256];
    if (realpath(device_path, resolved)) {
        const char* slash = strrchr(resolved, '/');
        if (slash && slash[1])
            vivid_wayland_strlcpy(identity->pci_address, slash + 1, sizeof(identity->pci_address));
    }

    if (!identity->vendor[0]) {
        char vendor_path[300];
        char vendor_text[64];
        snprintf(vendor_path, sizeof(vendor_path), "%s/vendor", device_path);
        if (read_sysfs_text(vendor_path, vendor_text, sizeof(vendor_text))) {
            const char* vendor = vendor_from_id_text(vendor_text);
            if (vendor)
                vivid_wayland_strlcpy(identity->vendor, vendor, sizeof(identity->vendor));
        }
    }
}
