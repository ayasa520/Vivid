/* SPDX-License-Identifier: GPL-2.0-only */
#pragma once

#include <glib.h>

/* The last delivered frame may contain both native-size and enlarged videos.
 * A nonzero Vulkan result indicates that a source kept its original pixels. */
typedef struct
{
    gint mode;
    guint upscaled;
    guint restored;
    guint skipped;
    gint error;
} VividVideoUpscaleStatus;
