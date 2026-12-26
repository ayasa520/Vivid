#pragma once

#include "vivid_display_protocol.h"

#ifdef __cplusplus
extern "C" {
#endif

void vivid_drm_render_node(uint32_t render_major, uint32_t render_minor,
                           char* node, size_t size);
int vivid_drm_sync_open(const char* render_node);
/* A nonnegative sync_file_fd supplies a GPU fence. Pass -1 to signal immediately. */
int vivid_drm_sync_release(int drm_fd, int syncobj_fd, int sync_file_fd);
int vivid_drm_sync_drain(int socket_fd, VividDisplayRecvState* state, int drm_fd);

#ifdef __cplusplus
}
#endif
