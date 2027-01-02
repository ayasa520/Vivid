#ifndef VIVID_CLIENT_DRM_H
#define VIVID_CLIENT_DRM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define VIVID_CLIENT_DRM_FORMAT_MOD_INVALID ((1ull << 56) - 1ull)

typedef struct {
    char render_node[128];
    char vendor[32];
    char pci_address[32];
    char device_uuid[64];
    char driver_uuid[64];
    char diagnostics[2048];
} VividClientGpuIdentity;

bool vivid_client_fourcc_supported(uint32_t fourcc);
void vivid_client_signal_release(int drm_fd, int token_fd, const char* context);
bool vivid_client_finish_release(int drm_fd, int token_fd, int sync_file_fd, const char* context);
void vivid_client_gpu_identity_from_render_node(VividClientGpuIdentity* identity);
void vivid_client_append_diag(VividClientGpuIdentity* identity, const char* fmt, ...);

#endif
