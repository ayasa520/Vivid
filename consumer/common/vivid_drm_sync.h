#pragma once

#include "vivid_display_protocol.h"

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

void vivid_drm_render_node(uint32_t render_major, uint32_t render_minor,
                           char* node, size_t size);
int vivid_drm_sync_open(const char* render_node);
bool vivid_drm_sync_supported(const char* render_node);
/* On success the binding owns a DRM fd (>= 0), or -1 for the negotiated
 * reply transport. Keep errors separate from the no-DRM representation. */
int vivid_frame_sync_bind(const char* mode, const char* render_node, int* drm_fd);
int vivid_frame_sync_take(VividDisplayRecvState* state, uint32_t flags,
                          int* acquire_fd, int* release_fd);
/* All descriptors are borrowed. -1 means the consumer has finished or
 * skipped the frame. A real sync_file is returned or imported immediately. */
int vivid_frame_sync_release(int drm_fd, int token_fd, int sync_file_fd);
int vivid_frame_sync_drain(int socket_fd, VividDisplayRecvState* state, int drm_fd);

#ifdef __cplusplus
}
#endif
