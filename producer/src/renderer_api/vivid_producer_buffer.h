/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Protocol optimization changes in this file are derived from waywallen.
 * Source: local reference tree waywallen/ and upstream https://github.com/waywallen/waywallen.
 * Copyright owner for the waywallen-derived protocol optimization code:
 * https://github.com/hypengw <hypengwip@gmail.com>.
 */

#pragma once

#include <glib.h>

#define VIVID_PRODUCER_MAX_PLANES 4u
#define VIVID_PRODUCER_MAX_BUFFERS 3u

/* Each producer duplicates its export fds into this set. The owner keeps
 * them until the producer's buffer_set_clear call. Publishing borrows the
 * plane fds and reports the backing allocation size for every plane. */
typedef struct
{
    gint    fd;
    guint32 stride;
    guint32 offset;
} VividProducerPlane;

typedef struct
{
    guint32 index;
    guint64 size;
    guint32 n_planes;
    VividProducerPlane planes[VIVID_PRODUCER_MAX_PLANES];
} VividProducerBuffer;

typedef struct
{
    guint32 width;
    guint32 height;
    guint32 fourcc;
    guint64 modifier;
    gboolean premultiplied;
    guint32 n_buffers;
    VividProducerBuffer buffers[VIVID_PRODUCER_MAX_BUFFERS];
} VividProducerBufferSet;
