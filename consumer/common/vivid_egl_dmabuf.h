#pragma once

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int fd;
    uint32_t stride;
    uint32_t offset;
} VividDmaBufPlaneInfo;

typedef struct {
    uint32_t fourcc;
    uint64_t modifier;
    int32_t width;
    int32_t height;
    uint32_t n_planes;
    const VividDmaBufPlaneInfo* planes;
} VividEglDmaBuf;

/* The descriptors remain with the caller. EGL retains the storage on success. */
EGLImageKHR vivid_egl_import_dmabuf(EGLDisplay display, PFNEGLCREATEIMAGEKHRPROC create_image,
                                    const VividEglDmaBuf* buffer);

#ifdef __cplusplus
}
#endif
