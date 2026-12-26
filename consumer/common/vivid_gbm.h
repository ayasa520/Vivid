#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct gbm_device;

/* One render node per EGL capability query. The device owns its fd here. */
struct gbm_device* vivid_gbm_open(const char* render_node);
void vivid_gbm_close(struct gbm_device* device);
int vivid_gbm_rgba_plane_count(struct gbm_device* device, uint32_t fourcc, uint64_t modifier);

#ifdef __cplusplus
}
#endif
