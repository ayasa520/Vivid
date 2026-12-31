/*
 * Protocol optimization changes in this file are derived from waywallen.
 * Source: local reference tree waywallen/ and upstream https://github.com/waywallen/waywallen.
 * Copyright owner for the waywallen-derived protocol optimization code:
 * https://github.com/hypengw <hypengwip@gmail.com>.
 */

#pragma once

#include "../../graphics/vivid_gpu_devices.h"
#include "../../renderer_api/vivid_producer_buffer.h"
#include "../../renderer_api/vivid_upscale_status.h"

#include <glib.h>

G_BEGIN_DECLS

#define VIVID_VIDEO_PRODUCER_MAX_PLANES VIVID_PRODUCER_MAX_PLANES
#define VIVID_VIDEO_PRODUCER_MAX_BUFFERS VIVID_PRODUCER_MAX_BUFFERS
#define VIVID_VIDEO_PRODUCER_DMABUF_MAX_CAPS 64u
#define VIVID_VIDEO_SAMPLE_TIMEOUT_USEC (1500 * G_TIME_SPAN_MILLISECOND)

typedef struct _VividVideoProducer VividVideoProducer;

typedef VividProducerPlane VividVideoProducerPlane;
typedef VividProducerBuffer VividVideoProducerBuffer;
typedef VividProducerBufferSet VividVideoProducerBufferSet;

typedef enum
{
    VIVID_VIDEO_PRODUCER_DMABUF_MEMORY_DEFAULT,
    VIVID_VIDEO_PRODUCER_DMABUF_MEMORY_HOST_VISIBLE,
    VIVID_VIDEO_PRODUCER_DMABUF_MEMORY_DEVICE_LOCAL,
} VividVideoProducerDmaBufMemoryPreference;

typedef struct
{
    guint32 fourcc;
    guint64 modifier;
    guint32 plane_count;
    gboolean require_modifier;
    VividVideoProducerDmaBufMemoryPreference memory_preference;
} VividVideoProducerDmaBufRequest;

typedef struct
{
    guint32 fourcc;
    guint64 modifier;
    guint32 plane_count;
} VividVideoProducerDmaBufFormatCap;

typedef struct
{
    guint32 n_caps;
    VividVideoProducerDmaBufFormatCap caps[VIVID_VIDEO_PRODUCER_DMABUF_MAX_CAPS];
    VividVideoProducerDmaBufMemoryPreference memory_preference;
} VividVideoProducerDmaBufCaps;

typedef struct
{
    guint32 buffer_index;
    gint32  source_frame_id;
    guint64 sequence;
    guint64 target_time_usec;
    gint    acquire_sync_fd;
} VividVideoProducerFrame;

VividVideoProducer* vivid_video_producer_new(void);
void                 vivid_video_producer_free(VividVideoProducer* self);

gboolean vivid_video_producer_configure(VividVideoProducer* self,
                                         const gchar*         video_path,
                                         gboolean             muted,
                                         gdouble              volume,
                                         gint                 fill_mode,
                                         gint                 fps,
                                         const gchar*         render_device,
                                         const VividGpuDevice* resolved_gpu);

void vivid_video_producer_set_audio_state(VividVideoProducer* self,
                                           gboolean             muted,
                                           gdouble              volume);
void vivid_video_producer_set_upscale(VividVideoProducer* self, int mode);
VividVideoUpscaleStatus vivid_video_producer_upscale_status(const VividVideoProducer* self);
void vivid_video_producer_set_playing(VividVideoProducer* self, gboolean playing);
void vivid_video_producer_set_looping(VividVideoProducer* self, gboolean looping);

/*
 * Invoked by GStreamer when a sample, paused preroll or pipeline message
 * is ready. Only wake the relay here. next_frame() drains the notifications
 * and handles any seek or decoder change on the relay thread.
 */
typedef void (*VividVideoProducerFrameCallback)(gpointer user_data);
void vivid_video_producer_set_frame_callback(
    VividVideoProducer*             self,
    VividVideoProducerFrameCallback callback,
    gpointer                        user_data);
void vivid_video_producer_request_frame(VividVideoProducer* self,
                                         const gchar*         reason);

gboolean vivid_video_producer_prepare_buffers(VividVideoProducer*          self,
                                               guint32                       width,
                                               guint32                       height,
                                               gdouble                       render_scale,
                                               VividVideoProducerBufferSet* out_set);
gboolean vivid_video_producer_query_dmabuf_caps(
    VividVideoProducer*             self,
    VividVideoProducerDmaBufCaps*   out_caps);
gboolean vivid_video_producer_prepare_buffers_with_request(
    VividVideoProducer*                    self,
    guint32                                width,
    guint32                                height,
    gdouble                                render_scale,
    const VividVideoProducerDmaBufRequest* request,
    VividVideoProducerBufferSet*           out_set);
/* The frame thread waits for this slot before pulling the latest sample.
 * Only a successful upload advances the ring. */
guint32 vivid_video_producer_upload_slot(const VividVideoProducer* self);
gboolean vivid_video_producer_next_frame(VividVideoProducer*      self,
                                          VividVideoProducerFrame* out_frame);
/* FALSE without an error is a temporary lack of a frame. A terminal
 * upload error requires retiring the entire published pool. */
gboolean vivid_video_producer_next_frame_with_error(VividVideoProducer*      self,
                                                     VividVideoProducerFrame* out_frame,
                                                     GError**                 error);
void vivid_video_producer_buffer_set_clear(VividVideoProducerBufferSet* set);

G_END_DECLS
