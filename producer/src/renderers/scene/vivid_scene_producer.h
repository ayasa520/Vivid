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
#include "../../renderer_api/vivid_renderer_release_gate.h"

#include <glib.h>

G_BEGIN_DECLS

#define VIVID_SCENE_PRODUCER_MAX_PLANES VIVID_PRODUCER_MAX_PLANES
#define VIVID_SCENE_PRODUCER_MAX_BUFFERS VIVID_PRODUCER_MAX_BUFFERS
#define VIVID_SCENE_PRODUCER_DMABUF_MAX_CAPS 64u

typedef struct _VividSceneProducer VividSceneProducer;

typedef VividProducerPlane VividSceneProducerPlane;
typedef VividProducerBuffer VividSceneProducerBuffer;
typedef VividProducerBufferSet VividSceneProducerBufferSet;

typedef enum
{
    VIVID_SCENE_PRODUCER_DMABUF_MEMORY_DEFAULT,
    VIVID_SCENE_PRODUCER_DMABUF_MEMORY_HOST_VISIBLE,
    VIVID_SCENE_PRODUCER_DMABUF_MEMORY_DEVICE_LOCAL,
} VividSceneProducerDmaBufMemoryPreference;

typedef struct
{
    guint32 fourcc;
    guint64 modifier;
    guint32 plane_count;
    gboolean require_modifier;
    VividSceneProducerDmaBufMemoryPreference memory_preference;
} VividSceneProducerDmaBufRequest;

typedef struct
{
    guint32 fourcc;
    guint64 modifier;
    guint32 plane_count;
} VividSceneProducerDmaBufFormatCap;

typedef struct
{
    guint32 n_caps;
    VividSceneProducerDmaBufFormatCap caps[VIVID_SCENE_PRODUCER_DMABUF_MAX_CAPS];
    VividSceneProducerDmaBufMemoryPreference memory_preference;
} VividSceneProducerDmaBufCaps;

typedef enum
{
    VIVID_SCENE_PRODUCER_DMABUF_PREPARE_OK = 0,
    VIVID_SCENE_PRODUCER_DMABUF_PREPARE_NOT_READY = 1,
    VIVID_SCENE_PRODUCER_DMABUF_PREPARE_UNSUPPORTED = 2,
} VividSceneProducerDmaBufPrepareStatus;

typedef struct
{
    guint32 buffer_index;
    gint32  source_frame_id;
    guint64 sequence;
    guint64 target_time_usec;
    gint    acquire_sync_fd;
    /*
     * Renderer-side publish number of this frame (1-based, increments once per
     * draw that reached the exported ring). Unlike `sequence`, which counts
     * frames this producer handed out, it skips when the ring overwrote an
     * unread slot, so consecutive values that differ by more than one prove a
     * frame was dropped.
     */
    guint64 render_sequence;
} VividSceneProducerFrame;

VividSceneProducer* vivid_scene_producer_new(void);
void                 vivid_scene_producer_free(VividSceneProducer* self);

void vivid_scene_producer_set_upscale(VividSceneProducer* self, int video, int image);
VividVideoUpscaleStatus vivid_scene_producer_upscale_status(const VividSceneProducer* self);
VividFrameUpscaleStatus vivid_scene_producer_frame_upscale_status(const VividSceneProducer* self);

/* Stage the library for the next project load. NULL enables discovery
 * from the project path, while an empty path disables shared files. */
void vivid_scene_producer_set_assets(VividSceneProducer* self,
                                     gboolean use_library_shaders,
                                     const gchar* assets_directory);

gboolean vivid_scene_producer_configure(VividSceneProducer* self,
                                         const gchar*         project_dir,
                                         const gchar*         user_properties_json,
                                         gboolean             muted,
                                         gdouble              volume,
                                         gint                 fill_mode,
                                         gint                 fps,
                                         gboolean             reflections,
                                         gint                 volumetrics,
                                         gint                 shadows,
                                         gint                 postprocessing,
                                         gint                 antialiasing,
                                         gint                 texture_resolution,
                                         const gchar*         render_device,
                                         const VividGpuDevice* resolved_gpu);

void vivid_scene_producer_set_playing(VividSceneProducer* self, gboolean playing);
void vivid_scene_producer_set_pointer_motion(VividSceneProducer* self,
                                              gdouble              x,
                                              gdouble              y);
void vivid_scene_producer_set_pointer_button(VividSceneProducer* self,
                                              guint32              button,
                                              gboolean             pressed);
void vivid_scene_producer_set_media_state_json(VividSceneProducer* self,
                                                const gchar*         media_state_json);
void vivid_scene_producer_set_audio_samples_f32(VividSceneProducer* self,
                                                const gfloat* samples,
                                                guint32 count);
void vivid_scene_producer_set_release_gate(VividSceneProducer*          self,
                                            const VividRendererReleaseGate* gate);

/* Register before configuration. Scene loading continues on the scene looper
 * after configure returns, so the callback must remain valid until teardown. */
typedef void (*VividSceneLoadErrorCallback)(const gchar* message, gpointer user_data);
void vivid_scene_producer_set_load_error_callback(VividSceneProducer* self,
                                                  VividSceneLoadErrorCallback callback,
                                                  gpointer user_data);

/*
 * Invoked from the scene render thread whenever a new frame becomes visible
 * to next_frame(). The callback must only wake the relay thread and return.
 */
typedef void (*VividSceneProducerFrameCallback)(gpointer user_data);
void vivid_scene_producer_set_frame_callback(
    VividSceneProducer*             self,
    VividSceneProducerFrameCallback callback,
    gpointer                        user_data);
void vivid_scene_producer_request_frame(VividSceneProducer* self,
                                          const gchar*         reason);

#if WESCENE_ENABLE_DIAGNOSTICS
/*
 * Debug-only capture support. These let the offscreen driver own the frame
 * clock in lockstep mode: the periodic timer is disabled and each requested
 * draw advances the scene by a fixed step.
 *
 *   step             Post exactly one draw. Returns FALSE when the previous draw
 *                    has not finished yet, in which case nothing was queued.
 *   flush            Block until every message queued on the renderer's main
 *                    and render threads at call time has been handled, so input
 *                    or property changes applied before the call take effect on
 *                    the next stepped draw and not on a later one.
 *   wait_scene_ready Block until the parsed scene is installed on the render
 *                    thread (scripts initialized, first render graph compiled).
 *                    prepare_buffers only guarantees the swapchain exists.
 */
gboolean vivid_scene_producer_step(VividSceneProducer* self);
gboolean vivid_scene_producer_flush(VividSceneProducer* self, guint timeout_ms);
gboolean vivid_scene_producer_wait_scene_ready(VividSceneProducer* self,
                                                guint                timeout_ms);
#endif

gboolean vivid_scene_producer_query_dmabuf_caps(
    VividSceneProducer*             self,
    VividSceneProducerDmaBufCaps*   out_caps);

gboolean vivid_scene_producer_prepare_buffers(VividSceneProducer*          self,
                                               guint32                       width,
                                               guint32                       height,
                                               gdouble                       render_scale,
                                               VividSceneProducerBufferSet* out_set);
gboolean vivid_scene_producer_prepare_buffers_with_request(
    VividSceneProducer*                    self,
    guint32                                width,
    guint32                                height,
    gdouble                                render_scale,
    const VividSceneProducerDmaBufRequest* request,
    VividSceneProducerBufferSet*           out_set);
VividSceneProducerDmaBufPrepareStatus
vivid_scene_producer_get_last_dmabuf_prepare_status(VividSceneProducer* self);
gboolean vivid_scene_producer_next_frame(VividSceneProducer*      self,
                                          VividSceneProducerFrame* out_frame);
void vivid_scene_producer_buffer_set_clear(VividSceneProducerBufferSet* set);

G_END_DECLS
