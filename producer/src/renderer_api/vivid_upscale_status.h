/* SPDX-License-Identifier: GPL-2.0-only */
#pragma once

#include <glib.h>

/* Persisted preset IDs are shared by the daemon and both renderer workers. */
#define VIVID_UPSCALE_MODE_MAX 32

/* A frame may contain both native-size and enlarged bindings of one texture.
 * A nonzero Vulkan result indicates that a source kept its original pixels. */
typedef struct
{
    gint mode;
    guint upscaled;
    guint restored;
    guint skipped;
    gint error;
} VividUpscaleStatus;

/* The video-only producer and the original scene getter return one status. */
typedef VividUpscaleStatus VividVideoUpscaleStatus;

typedef struct
{
    VividUpscaleStatus video;
    VividUpscaleStatus image;
    gboolean reduced_image_resolution;
} VividFrameUpscaleStatus;
