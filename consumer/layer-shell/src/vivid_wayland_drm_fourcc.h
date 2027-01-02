/*
 * Protocol optimization changes in this file are derived from waywallen.
 * Source: local reference tree waywallen/ and upstream https://github.com/waywallen/waywallen.
 * Copyright owner for the waywallen-derived protocol optimization code:
 * https://github.com/hypengw <hypengwip@gmail.com>.
 */

#ifndef VIVID_WAYLAND_DRM_FOURCC_H
#define VIVID_WAYLAND_DRM_FOURCC_H

#include "vivid_drm_fourcc.h"

/* The wallpaper layer is opaque and the EGL path disables blending. Use
 * the corresponding packed RGB view so a compositor need not interpret
 * straight alpha. Check modifier and plane compatibility before offering it. */
static inline uint32_t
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

#endif
