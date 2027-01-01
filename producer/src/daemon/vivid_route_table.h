#ifndef VIVID_ROUTE_TABLE_H
#define VIVID_ROUTE_TABLE_H

#include "vivid_auto_policy.h"
#include "vivid_dmabuf_negotiation.h"
#include "vivid_frame_delivery.h"
#include "vivid_producer_renderer.h"
#include "vivid_render_layout.h"
#include "../protocol/vivid_display_protocol.h"

#define VIVID_ROUTE_ORPHAN_REAP_TIMEOUT_MSEC 5000

typedef struct _Producer Producer;
typedef struct _Client Client;
typedef struct _Output Output;
typedef struct _RenderRoute RenderRoute;
typedef struct _VividWallpaperTransition VividWallpaperTransition;

typedef enum
{
    OUTPUT_MEMORY_GBM,
    OUTPUT_MEMORY_RENDERER_DMABUF,
} OutputMemoryKind;

typedef enum
{
    OUTPUT_DMABUF_PATH_UNNEGOTIATED,
    OUTPUT_DMABUF_PATH_OPTIMIZED_SAME_DEVICE,
    OUTPUT_DMABUF_PATH_COMPAT_LINEAR,
    OUTPUT_DMABUF_PATH_COMPAT_CPU_READBACK_RESERVED,
} OutputDmaBufPath;

typedef struct
{
    guint32 index;
    gsize   size;
    guint32 n_planes;
    gint    plane_fds[VIVID_DISPLAY_DMABUF_MAX_PLANES];
    guint32 plane_strides[VIVID_DISPLAY_DMABUF_MAX_PLANES];
    guint32 plane_offsets[VIVID_DISPLAY_DMABUF_MAX_PLANES];
} OutputBuffer;

struct _Output
{
    Client* client;
    RenderRoute* route;
    guint32 consumer_output_id;
    guint32 monitor_index;
    guint32 output_id;
    gint32 display_x;
    gint32 display_y;
    guint32 logical_width;
    guint32 logical_height;
    guint32 target_width;
    guint32 target_height;
    guint32 width;
    guint32 height;
    gdouble scale;
    guint32 refresh_rate_mhz;
    guint64 generation;
    guint64 sequence;
    guint64 next_renderer_retry_time_usec;
    guint64 renderer_generation;
    guint32 renderer_first_frame_miss_count;
    gboolean needs_renderer_rebind;
    gboolean needs_renderer_first_frame;
    gboolean transition_bound;
    VividFrameDelivery* published_frame;
    gboolean active;
    OutputMemoryKind memory_kind;
    OutputDmaBufPath dmabuf_path;
    VividDmaBufRelayMode relay_mode;
    VividFrameSync sync;
    VividProducerDmaBufMemoryPreference memory_preference;
    gboolean consumer_same_render_node;
    guint32 n_producer_blacklist;
    VividDmaBufModifierCap producer_blacklist[VIVID_DMABUF_NEGOTIATION_MAX_BLACKLIST];
    struct gbm_bo* bo;
    guint32 fourcc;
    guint64 modifier;
    gboolean premultiplied;
    guint32 stride;
    guint32 n_buffers;
    gchar* desktop;
    gchar* display_key;
    gchar* reported_display_key;
    gchar* display_name;
    guint32 register_transform;
    VividRenderLayout layout;
    guint32 window_state_flags;
    VividPolicyContribution policy;
    OutputBuffer buffers[VIVID_PRODUCER_RENDERER_MAX_BUFFERS];
};

struct _RenderRoute
{
    Producer* producer;
    /* Borrowed from clients. Membership changes only on the main loop, so a
     * frame can be dispatched directly to this list without taking a snapshot. */
    GPtrArray* outputs;
    guint32 route_id;
    gchar* display_key;
    gboolean clone_route;
    gboolean owns_renderer;
    gboolean policy_paused;
    VividAutoAction synthesized_action;
    VividProducerRenderer* renderer;
    gboolean switch_requested;
    VividWallpaperTransition* transition;
    guint32 width;
    guint32 height;
    gdouble scale;
    guint   frame_source_id;
    gboolean frame_source_is_worker_event;
    guint   orphan_reap_source_id;
};

typedef struct
{
    gboolean mute;
    gboolean pause;
    gboolean stop;
    gboolean route_pause_changed;
} VividRoutePolicy;

VividWindowFacts* vivid_outputs_evaluate_policy(const GPtrArray*           outputs,
                                               const VividProducerConfig* config,
                                               JsonObject*                report);
VividRoutePolicy vivid_route_update_policy(const GPtrArray* routes);
RenderRoute* vivid_route_find_independent(const GPtrArray* routes, const Output* output);
void vivid_route_attach(RenderRoute* route, Output* output);
void vivid_route_detach(Output* output);

#endif
