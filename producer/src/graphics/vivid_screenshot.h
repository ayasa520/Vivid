/* SPDX-License-Identifier: GPL-2.0-only */
#pragma once

#include "vivid_gpu_devices.h"
#include "vivid_producer_buffer.h"

G_BEGIN_DECLS

typedef struct _VividScreenshotReader VividScreenshotReader;

/* Serialize requests on one reader. Prepare the device before retaining a
 * frame so that a cold driver start cannot stall the renderer's buffer ring. */
VividScreenshotReader* vivid_screenshot_reader_new(void);
void vivid_screenshot_reader_free(VividScreenshotReader* reader);
gboolean vivid_screenshot_reader_prepare(VividScreenshotReader* reader,
                                         const VividGpuDevice* device,
                                         guint64 modifier,
                                         GError** error);

/* Borrow one published image and its fence. Once this call returns, the
 * caller can release the slot before encoding the private, tightly packed
 * pixels. Free the result with g_free(). */
guint8* vivid_screenshot_read_pixels(VividScreenshotReader* reader,
                                     const VividProducerBufferSet* image,
                                     gint acquire_fd,
                                     GError** error);

/* Convert premultiplied pixels in place and return a sealed, rewound PNG
 * file descriptor. The caller owns the descriptor. */
gint vivid_screenshot_encode_png(const VividProducerBufferSet* image,
                                 guint8* pixels,
                                 GError** error);

G_END_DECLS
