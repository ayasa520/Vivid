#include "vivid_egl_dmabuf.h"
#include "vivid_display_protocol_ids.h"

#include <drm_fourcc.h>
#include <stdbool.h>
#include <stddef.h>

/* Plane 3 was added with the modifier extension and has a separate range. */
static const struct {
    EGLint fd, offset, pitch, mod_lo, mod_hi;
} plane_keys[] = {
    { EGL_DMA_BUF_PLANE0_FD_EXT, EGL_DMA_BUF_PLANE0_OFFSET_EXT, EGL_DMA_BUF_PLANE0_PITCH_EXT,
      EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT, EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT },
    { EGL_DMA_BUF_PLANE1_FD_EXT, EGL_DMA_BUF_PLANE1_OFFSET_EXT, EGL_DMA_BUF_PLANE1_PITCH_EXT,
      EGL_DMA_BUF_PLANE1_MODIFIER_LO_EXT, EGL_DMA_BUF_PLANE1_MODIFIER_HI_EXT },
    { EGL_DMA_BUF_PLANE2_FD_EXT, EGL_DMA_BUF_PLANE2_OFFSET_EXT, EGL_DMA_BUF_PLANE2_PITCH_EXT,
      EGL_DMA_BUF_PLANE2_MODIFIER_LO_EXT, EGL_DMA_BUF_PLANE2_MODIFIER_HI_EXT },
    { EGL_DMA_BUF_PLANE3_FD_EXT, EGL_DMA_BUF_PLANE3_OFFSET_EXT, EGL_DMA_BUF_PLANE3_PITCH_EXT,
      EGL_DMA_BUF_PLANE3_MODIFIER_LO_EXT, EGL_DMA_BUF_PLANE3_MODIFIER_HI_EXT },
};

_Static_assert(sizeof(plane_keys) / sizeof(plane_keys[0]) == VIVID_DISPLAY_DMABUF_MAX_PLANES,
               "Each display plane needs EGL import attributes");

EGLImageKHR
vivid_egl_import_dmabuf(EGLDisplay display, PFNEGLCREATEIMAGEKHRPROC create_image,
                        const VividEglDmaBuf* buffer)
{
    /* Keep the implicit LINEAR path used by cross-device imports. Tiled and
     * compressed layouts need the modifier on every plane, including metadata. */
    const bool explicit_layout = buffer->modifier != DRM_FORMAT_MOD_INVALID &&
                                 buffer->modifier != DRM_FORMAT_MOD_LINEAR;
    EGLint attrs[7 + 10 * VIVID_DISPLAY_DMABUF_MAX_PLANES];
    size_t n = 0;
    attrs[n++] = EGL_WIDTH;
    attrs[n++] = buffer->width;
    attrs[n++] = EGL_HEIGHT;
    attrs[n++] = buffer->height;
    attrs[n++] = EGL_LINUX_DRM_FOURCC_EXT;
    attrs[n++] = (EGLint)buffer->fourcc;
    for (uint32_t i = 0; i < buffer->n_planes; i++) {
        const VividDmaBufPlaneInfo* plane = &buffer->planes[i];
        attrs[n++] = plane_keys[i].fd;
        attrs[n++] = plane->fd;
        attrs[n++] = plane_keys[i].offset;
        attrs[n++] = (EGLint)plane->offset;
        attrs[n++] = plane_keys[i].pitch;
        attrs[n++] = (EGLint)plane->stride;
        if (explicit_layout) {
            attrs[n++] = plane_keys[i].mod_lo;
            attrs[n++] = (EGLint)buffer->modifier;
            attrs[n++] = plane_keys[i].mod_hi;
            attrs[n++] = (EGLint)(buffer->modifier >> 32);
        }
    }
    attrs[n] = EGL_NONE;
    return create_image(display, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT, NULL, attrs);
}
