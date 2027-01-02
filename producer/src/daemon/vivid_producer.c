/*
 * Protocol optimization changes in this file are derived from waywallen.
 * Source: local reference tree waywallen/ and upstream https://github.com/waywallen/waywallen.
 * Copyright owner for the waywallen-derived protocol optimization code:
 * https://github.com/hypengw <hypengwip@gmail.com>.
 */

#define _GNU_SOURCE

#include "vivid_auto_policy.h"
#include "vivid_frame_clock.h"
#include "vivid_frame_delivery.h"
#include "vivid_json.h"
#include "vivid_playlist.h"
#include "vivid_producer_config.h"
#include "vivid_route_table.h"
#include "vivid_screenshot.h"
#include "vivid_wallpaper_transition.h"
#include "vivid_window_facts.h"

#include "vivid_dmabuf_caps.h"
#include "vivid_producer_renderer.h"
#include "vivid_render_layout.h"
#include "vivid_unbind_ack_tracker.h"

#include "../protocol/vivid_display_protocol.h"

#include <drm_fourcc.h>
#include <errno.h>
#include <fcntl.h>
#include <gbm.h>
#include <gio/gio.h>
#include <glib-unix.h>
#include <glib.h>
#include <json-glib/json-glib.h>
#include <math.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#define DEFAULT_FPS 30u
#define OUTPUT_MAX_DIMENSION 8192u
#define RENDERER_DMABUF_RETRY_INTERVAL_USEC G_USEC_PER_SEC
#define CLIENT_SOCKET_SOURCE_PRIORITY G_PRIORITY_HIGH
#define CLIENT_OUTBOX_MAX_BYTES (256u * 1024u)
#ifndef DRM_FORMAT_MOD_INVALID
#define DRM_FORMAT_MOD_INVALID ((1ULL << 56) - 1)
#endif

typedef enum
{
    OUTPUT_REBIND_PREPARE_READY,
    OUTPUT_REBIND_PREPARE_NOT_READY,
    OUTPUT_REBIND_PREPARE_FAILED,
} OutputRebindPrepareState;

typedef enum
{
    OUTPUT_REBIND_RESULT_READY,
    OUTPUT_REBIND_RESULT_NOT_READY,
    OUTPUT_REBIND_RESULT_FAILED,
} OutputRebindResult;

typedef struct
{
    GByteArray* data;
} ClientOutboxEntry;

typedef struct
{
    Client* client;
    guint64 request_id;
    guint16 opcode;
} PendingSetState;

typedef struct
{
    Client* client;
    guint64 request_id;
    gchar* display_key;
    guint32 output_id;
    guint64 generation;
    VividGpuDevice device;
    VividScreenshotReader* reader;
    VividFrameDelivery* delivery;
    VividProducerBufferSet image;
} PendingScreenshot;

typedef enum
{
    CLIENT_PROTOCOL_EXPECT_HELLO,
    CLIENT_PROTOCOL_READY,
} ClientProtocolState;

typedef struct
{
    VividFillMode       fillmode;
    VividLayoutLocation location;
    guint32             transform;
} OutputLayoutParams;

struct _Client
{
    Producer* producer;
    gint fd;
    guint source_id;
    guint write_source_id;
    guint32 declared_output_count;
    guint32 negotiated_version;
    ClientProtocolState protocol_state;
    VividDisplayRecvState recv_state;
    GPtrArray* outputs;
    VividConsumerDmaBufCaps* dmabuf_caps;
    VividUnbindAckTracker unbind_acks;
    GQueue outbox;
    gsize outbox_pending_bytes;
    gsize outbox_offset;
    JsonObject* cached_window_facts_json;
};

struct _Producer
{
    gchar* socket_path;
    gchar* lock_path;
    gint lock_fd;
    gboolean socket_bound;
    gint listen_fd;
    gint render_fd;
    gchar* render_node_path;
    struct gbm_device* gbm_device;
    guint accept_source_id;
    guint fps;
    guint32 next_output_id;
    guint64 next_config_generation;
    GPtrArray* routes;
    guint32 next_route_id;
    GPtrArray* clients;
    GMainLoop* loop;
    VividProducerConfig config;
    VividPlaylist* playlist;
    guint playlist_timer;
    VividRendererRegistry* renderer_registry;
    VividProducerRenderer* renderer;
    const gchar* missing_nvidia_extension;
    VividFrameQueue* frame_queue;
    gboolean user_playing;
    gboolean policy_muted;
    gboolean policy_paused;
    gboolean policy_stopped;
    guint64 media_state_received;
    guint32 renderer_rebind_barrier_output_id;
    PendingSetState pending_set_state;
    PendingScreenshot* screenshot;
    VividScreenshotReader* screenshot_reader;
    gboolean shutdown_requested;
    gint64 shutdown_started_usec;
};

static void client_free(Client* client);
static void client_disconnect(Client* client, const gchar* reason);
static gboolean client_write_ready(gint fd, GIOCondition condition, gpointer user_data);
static gboolean client_queue_frame_bytes(Client* client, GByteArray* frame);
static gboolean client_send_frame(Client* client,
                                   guint16 opcode,
                                   const guint8* body,
                                   gsize body_len,
                                   const int* fds,
                                   gsize n_fds);
static const gchar* output_memory_kind_name(OutputMemoryKind kind);
static void producer_apply_playback_policy(Producer* producer);
static void producer_apply_config_to_renderers(Producer* producer);
static void producer_relayout_outputs(Producer* producer);
static void producer_rebind_all_outputs(Producer* producer);
static RenderRoute* producer_find_clone_route(Producer* producer);
static RenderRoute* producer_get_or_create_clone_route(Producer* producer);
static gboolean route_send_frame(RenderRoute* route);
static void route_ensure_frame_source(RenderRoute* route);
static void route_stop_frame_source(RenderRoute* route);
static void route_schedule_worker_progress(RenderRoute* route);
static void route_present_transition(RenderRoute* route,
                                     VividProducerRendererFrame* frame,
                                     VividFrameSlot* slot);
static void route_renderer_progress(VividProducerRenderer* renderer,
                                    gpointer user_data);
static void route_schedule_orphan_reap(RenderRoute* route);
static void producer_sync_route_frame_sources(Producer* producer);
static void producer_evaluate_pending_set_state(Producer* producer);
static void producer_maybe_finish_shutdown(Producer* producer);
static Output* producer_primary_output(Producer* producer);
static gboolean producer_clone_route_waiting_for_primary(Producer* producer);
static Output* producer_output_for_display_key(Producer* producer, const gchar* display_key);
static gboolean send_set_config(Client* client, const Output* output);
static gchar* gpu_uuid_to_hex(const guint8 uuid[VIVID_GPU_DEVICE_UUID_BYTES]);

static gboolean
client_role_supported(const gchar* role)
{
    return g_strcmp0(role, "consumer") == 0 ||
        g_strcmp0(role, "display") == 0 ||
        g_strcmp0(role, "controller") == 0 ||
        g_strcmp0(role, "consumer+controller") == 0 ||
        g_strcmp0(role, "display+controller") == 0 ||
        g_strcmp0(role, "producer") == 0;
}

static gboolean
producer_uses_clone_routes(const Producer* producer)
{
    return !producer ||
        g_strcmp0(producer->config.multi_display_mode, "independent") != 0;
}

static Output*
producer_first_output_by_id(Producer* producer)
{
    Output* best = NULL;
    for (guint client_index = 0; producer && client_index < producer->clients->len; client_index++) {
        Client* client = g_ptr_array_index(producer->clients, client_index);
        for (guint output_index = 0; client && output_index < client->outputs->len; output_index++) {
            Output* output = g_ptr_array_index(client->outputs, output_index);
            if (!output)
                continue;
            if (!best || output->output_id < best->output_id)
                best = output;
        }
    }
    return best;
}

static Output*
producer_output_for_display_key(Producer* producer, const gchar* display_key)
{
    if (!producer || !display_key || !*display_key)
        return NULL;

    for (guint client_index = 0; client_index < producer->clients->len; client_index++) {
        Client* client = g_ptr_array_index(producer->clients, client_index);
        for (guint output_index = 0; client && output_index < client->outputs->len; output_index++) {
            Output* output = g_ptr_array_index(client->outputs, output_index);
            if (output && output->display_key &&
                g_strcmp0(output->display_key, display_key) == 0) {
                return output;
            }
        }
    }

    return NULL;
}

static VividProducerRenderer*
output_renderer(const Output* output)
{
    return output && output->route ? output->route->renderer : NULL;
}

static gdouble
output_render_scale(const Output* output)
{
    if (output && output->route && output->route->scale > 0.0)
        return output->route->scale;
    return output ? output->scale : 1.0;
}

static RenderRoute*
producer_render_route_new(Producer* producer, gboolean clone_route, gboolean owns_renderer)
{
    RenderRoute* route = g_new0(RenderRoute, 1);
    route->producer = producer;
    route->outputs = g_ptr_array_new();
    route->route_id = ++producer->next_route_id;
    route->clone_route = clone_route;
    route->owns_renderer = owns_renderer;
    route->scale = 1.0;
    g_autofree gchar* renderer_route_id =
        g_strdup_printf("route-%u", route->route_id);
    route->renderer = owns_renderer
        ? vivid_producer_renderer_new_for_output(producer->renderer, renderer_route_id)
        : producer->renderer;
    vivid_producer_renderer_set_playback_paused(
        route->renderer,
        producer->policy_paused || producer->policy_stopped || !producer->user_playing);
    vivid_producer_renderer_set_progress_callback(route->renderer,
                                                  route_renderer_progress,
                                                  route);
    g_ptr_array_add(producer->routes, route);
    g_debug("VividProducer: created render route=%u clone=%s owns-renderer=%s",
            route->route_id,
            route->clone_route ? "true" : "false",
            route->owns_renderer ? "true" : "false");
    return route;
}

static void
render_route_free(RenderRoute* route)
{
    if (!route)
        return;

    route_stop_frame_source(route);
    vivid_transition_cancel(route);
    g_clear_handle_id(&route->orphan_reap_source_id, g_source_remove);
    vivid_producer_renderer_set_progress_callback(route->renderer, NULL, NULL);
    if (route->owns_renderer)
        vivid_producer_renderer_free(route->renderer);
    g_ptr_array_unref(route->outputs);
    g_free(route->display_key);
    g_free(route);
}

static void
output_resync_config(Output* output)
{
    if (output->active && output->n_buffers > 0)
        send_set_config(output->client, output);
}

static RenderRoute*
producer_independent_route_for_output(Producer* producer, Output* output)
{
    RenderRoute* route = vivid_route_find_independent(producer->routes, output);
    if (!route) {
        route = producer_render_route_new(producer, FALSE, TRUE);
        route->display_key = g_strdup(output->display_key);
    }
    return route;
}

static RenderRoute*
producer_find_clone_route(Producer* producer)
{
    if (!producer || !producer->routes)
        return NULL;

    for (guint i = 0; i < producer->routes->len; i++) {
        RenderRoute* route = g_ptr_array_index(producer->routes, i);
        if (route && route->clone_route)
            return route;
    }

    return NULL;
}

static RenderRoute*
producer_get_or_create_clone_route(Producer* producer)
{
    RenderRoute* route = producer_find_clone_route(producer);
    if (route)
        return route;

    return producer_render_route_new(producer, TRUE, FALSE);
}

static OutputLayoutParams
producer_output_layout_params(const Producer* producer, const Output* output)
{
    OutputLayoutParams params = {
        .fillmode = vivid_render_layout_fillmode_from_content_fit(
            producer->config.content_fit),
        .location = { 50.0, 50.0 },
        .transform = output->register_transform,
    };

    if (!output->display_key || !*output->display_key)
        return params;

    const VividDisplayPrefs* prefs =
        vivid_producer_config_display_prefs(&producer->config, output->display_key);
    if (!prefs)
        return params;

    if (prefs->fillmode != VIVID_DISPLAY_PREFS_UNSET)
        params.fillmode = (VividFillMode)CLAMP(prefs->fillmode, 0, 3);
    if (prefs->location != VIVID_DISPLAY_PREFS_UNSET)
        params.location = vivid_render_layout_location_from_preset(prefs->location);
    if (prefs->rotation != VIVID_DISPLAY_PREFS_UNSET)
        params.transform = (guint32)CLAMP(prefs->rotation, 0, 3);

    const gint fit = vivid_display_prefs_content_fit(prefs);
    if (fit != VIVID_DISPLAY_PREFS_UNSET)
        params.fillmode = vivid_render_layout_fillmode_from_content_fit(fit);

    return params;
}

static gboolean
output_apply_layout(Output* output, const RenderRoute* route)
{
    const OutputLayoutParams params = route->clone_route
        ? (OutputLayoutParams) {
            .fillmode = VIVID_FILL_MODE_PRESERVE_ASPECT_CROP,
            .location = { 50.0, 50.0 },
            .transform = output->register_transform,
        }
        : producer_output_layout_params(route->producer, output);
    const gboolean resized = output->width != route->width || output->height != route->height;
    if (resized)
        g_clear_pointer(&output->published_frame, vivid_frame_delivery_unref);
    output->width = route->width;
    output->height = route->height;
    const gboolean changed =
        vivid_render_layout_update(&output->layout,
                                   params.fillmode,
                                   params.location,
                                   (VividRenderSize) { output->width, output->height },
                                   (VividRenderSize) { output->target_width, output->target_height },
                                   params.transform);
    return resized || changed;
}

static gboolean
producer_output_has_wallpaper(const Producer* producer, const Output* output)
{
    const VividDisplayPrefs* prefs =
        vivid_producer_config_display_prefs(&producer->config, output->display_key);
    return *vivid_display_prefs_project_path(prefs) != '\0';
}

static void
producer_prune_unused_routes(Producer* producer)
{
    if (!producer || !producer->routes)
        return;

    for (gint i = (gint)producer->routes->len - 1; i >= 0; i--) {
        RenderRoute* route = g_ptr_array_index(producer->routes, (guint)i);
        if (route->outputs->len > 0)
            continue;

        /*
         * A detached route owns a renderer/swapchain (or references the
         * producer's clone renderer).  Keeping it as an idle cache pins its
         * exported Vulkan images and DMA-BUF descriptors across every
         * clone/independent or wallpaper switch.  Waywallen tears down the
         * retired pool instead of retaining an unused route, so schedule the
         * same bounded orphan reap for every detached route.  The route-table
         * attach path cancels this timer if the display is reattached before
         * the grace period expires.
         */
        if (route->orphan_reap_source_id == 0)
            route_schedule_orphan_reap(route);
    }
}

static const gchar*
output_dmabuf_path_name(OutputDmaBufPath path)
{
    switch (path) {
    case OUTPUT_DMABUF_PATH_OPTIMIZED_SAME_DEVICE:
        return "optimized-same-device";
    case OUTPUT_DMABUF_PATH_COMPAT_LINEAR:
        return "compat-linear";
    case OUTPUT_DMABUF_PATH_COMPAT_CPU_READBACK_RESERVED:
        return "compat-cpu-readback-reserved";
    case OUTPUT_DMABUF_PATH_UNNEGOTIATED:
    default:
        return "unnegotiated";
    }
}

static const gchar*
output_sync_mode(VividFrameSync sync)
{
    return sync.release == VIVID_DMABUF_SYNC_CAP_SYNC_FILE_RELEASE
        ? VIVID_DISPLAY_SYNC_MODE_SYNC_FILE : VIVID_DISPLAY_SYNC_MODE_SYNCOBJ;
}

static const gchar*
dmabuf_memory_preference_name(VividProducerDmaBufMemoryPreference preference)
{
    switch (preference) {
    case VIVID_PRODUCER_DMABUF_MEMORY_HOST_VISIBLE:
        return "host-visible";
    case VIVID_PRODUCER_DMABUF_MEMORY_DEVICE_LOCAL:
        return "device-local";
    case VIVID_PRODUCER_DMABUF_MEMORY_DEFAULT:
    default:
        return "default";
    }
}

static void
renderer_dmabuf_request_add_fourcc(VividProducerRendererDmaBufRequest* request,
                                   guint32                              fourcc)
{
    if (!request || request->n_allowed_fourccs >= G_N_ELEMENTS(request->allowed_fourccs))
        return;

    for (guint i = 0; i < request->n_allowed_fourccs; i++) {
        if (request->allowed_fourccs[i] == fourcc)
            return;
    }

    request->allowed_fourccs[request->n_allowed_fourccs++] = fourcc;
}

static guint32
renderer_memory_preference_to_dmabuf_hints(VividProducerDmaBufMemoryPreference preference)
{
    switch (preference) {
    case VIVID_PRODUCER_DMABUF_MEMORY_DEVICE_LOCAL:
        return VIVID_DMABUF_MEMORY_HINT_DEVICE_LOCAL;
    case VIVID_PRODUCER_DMABUF_MEMORY_HOST_VISIBLE:
        return VIVID_DMABUF_MEMORY_HINT_HOST_VISIBLE;
    case VIVID_PRODUCER_DMABUF_MEMORY_DEFAULT:
    default:
        return VIVID_DMABUF_MEMORY_HINT_DEVICE_LOCAL |
            VIVID_DMABUF_MEMORY_HINT_HOST_VISIBLE;
    }
}

static void
dmabuf_log_peer_caps(const gchar*               label,
                     const VividDmaBufPeerCaps* caps,
                     gboolean                   details)
{
    g_message("VividProducer: %s DMA-BUF caps summary modifiers=%u relay=0x%x "
              "memory-hints=0x%x sync=0x%x color=0x%x drm=%u:%u render-node=%s "
              "blacklist=%u",
              label,
              caps->formats.n_modifiers,
              caps->relay_modes,
              caps->memory_hints,
              caps->sync_caps,
              caps->color_caps,
              caps->identity.drm_render_major,
              caps->identity.drm_render_minor,
              caps->identity.render_node[0] ? caps->identity.render_node : "(unknown)",
              caps->n_blacklist);
    if (!details)
        return;

    for (guint32 i = 0; i < caps->formats.n_modifiers; i++) {
        const VividDmaBufModifierCap* cap = &caps->formats.modifiers[i];
        g_message("VividProducer: %s DMA-BUF caps[%u] fourcc=0x%08x "
                  "modifier=0x%016" G_GINT64_MODIFIER "x planes=%u linear=%s",
                  label,
                  i,
                  cap->fourcc,
                  (guint64)cap->modifier,
                  cap->plane_count,
                  vivid_dmabuf_modifier_is_linear(cap->modifier) ? "true" : "false");
    }
}

static gboolean
output_negotiate_linear_dmabuf(Output*                                output,
                               Producer*                              producer,
                               gboolean                               restrict_fourcc,
                               guint32                                fixed_fourcc,
                               gboolean                               allow_optimized_modifier,
                               VividProducerRendererDmaBufRequest*    request,
                               GError**                               error)
{
    const VividConsumerDmaBufCaps* caps = output && output->client
        ? output->client->dmabuf_caps
        : NULL;
    if (!caps) {
        vivid_set_buffer_error(error,
                               "consumer has not sent required dmabufCaps.version=%u before output registration",
                               VIVID_CONSUMER_DMABUF_CAPS_VERSION);
        return FALSE;
    }
    VividGpuDevice resolved_gpu = {0};
    if (!vivid_producer_renderer_resolved_gpu(output_renderer(output), &resolved_gpu)) {
        vivid_set_buffer_error(error,
                               "render-device '%s' has no resolved GPU identity for DMA-BUF negotiation",
                               producer->config.render_device ? producer->config.render_device : "auto");
        return FALSE;
    }

    VividProducerRendererDmaBufCaps renderer_caps = {0};
    VividDmaBufModifierCap formats[VIVID_PRODUCER_RENDERER_DMABUF_MAX_CAPS];
    VividDmaBufPeerCaps producer_caps = {
        .formats.modifiers = formats,
        .relay_modes = VIVID_DMABUF_RELAY_MODE_SHADOW_COPY |
            (request ? VIVID_DMABUF_RELAY_MODE_DIRECT_IMPORT : 0),
        .direct_release_caps = vivid_frame_queue_direct_release_caps(
            producer->frame_queue, output->output_id),
        .sync_caps = vivid_frame_queue_sync_caps(producer->frame_queue),
        .color_caps = VIVID_DMABUF_DEFAULT_COLOR_CAPS,
        .memory_hints = VIVID_DMABUF_MEMORY_HINT_HOST_VISIBLE,
    };
    vivid_dmabuf_identity_from_gpu(&producer_caps.identity, &resolved_gpu);
    if (request) {
        if (!vivid_producer_renderer_query_dmabuf_caps(output_renderer(output), &renderer_caps)) {
            vivid_set_buffer_error(error, "renderer did not publish DMA-BUF format caps");
            return FALSE;
        }
        producer_caps.memory_hints =
            renderer_memory_preference_to_dmabuf_hints(renderer_caps.memory_preference);
        for (guint32 i = 0; i < renderer_caps.n_caps; i++) {
            const VividProducerRendererDmaBufFormatCap* cap = &renderer_caps.caps[i];
            if (cap->plane_count == 0 || cap->plane_count > VIVID_DISPLAY_DMABUF_MAX_PLANES ||
                (restrict_fourcc && cap->fourcc != fixed_fourcc))
                continue;
            formats[producer_caps.formats.n_modifiers++] = (VividDmaBufModifierCap) {
                .fourcc = cap->fourcc,
                .modifier = vivid_dmabuf_modifier_is_linear(cap->modifier)
                    ? DRM_FORMAT_MOD_LINEAR : cap->modifier,
                .plane_count = cap->plane_count,
            };
        }
    } else {
        formats[0] = (VividDmaBufModifierCap) {
            .fourcc = fixed_fourcc,
            .modifier = DRM_FORMAT_MOD_LINEAR,
            .plane_count = 1,
        };
        producer_caps.formats.n_modifiers = 1;
    }

    if (!allow_optimized_modifier) {
        for (guint32 i = 0; i < producer_caps.formats.n_modifiers; i++) {
            const VividDmaBufModifierCap* cap = &producer_caps.formats.modifiers[i];
            if (!vivid_dmabuf_modifier_is_linear(cap->modifier))
                vivid_dmabuf_peer_caps_blacklist_modifier(&producer_caps,
                                                          cap->fourcc,
                                                          cap->modifier);
        }
    }

    for (guint32 i = 0; output && i < output->n_producer_blacklist; i++) {
        const VividDmaBufModifierCap* entry = &output->producer_blacklist[i];
        vivid_dmabuf_peer_caps_blacklist_modifier(&producer_caps,
                                                  entry->fourcc,
                                                  entry->modifier);
    }

    dmabuf_log_peer_caps("producer", &producer_caps, producer->config.debug_mode);
    dmabuf_log_peer_caps("consumer", &caps->peer_caps, producer->config.debug_mode);

    VividDmaBufNegotiatedScheme scheme = {0};
    VividDmaBufNegotiateError negotiate_error = VIVID_DMABUF_NEGOTIATE_ERROR_NONE;
    if (!vivid_dmabuf_negotiate_pick(&producer_caps,
                                     &caps->peer_caps,
                                     &scheme,
                                     &negotiate_error)) {
        vivid_set_buffer_error(error,
                               "DMA-BUF negotiation failed with consumer backend=%s error=%u",
                               caps->backend && *caps->backend ? caps->backend : "(unknown)",
                               negotiate_error);
        return FALSE;
    }

    output->sync = scheme.sync;
    output->relay_mode = scheme.relay_mode;
    output->consumer_same_render_node = scheme.same_device;
    output->dmabuf_path =
        scheme.path == VIVID_DMABUF_NEGOTIATED_OPTIMIZED_SAME_DEVICE
            ? OUTPUT_DMABUF_PATH_OPTIMIZED_SAME_DEVICE
            : (scheme.path == VIVID_DMABUF_NEGOTIATED_COMPAT_LINEAR
                   ? OUTPUT_DMABUF_PATH_COMPAT_LINEAR
                   : OUTPUT_DMABUF_PATH_COMPAT_CPU_READBACK_RESERVED);
    output->memory_preference =
        scheme.memory_source == VIVID_DMABUF_MEMORY_SOURCE_GPU_NATIVE
            ? VIVID_PRODUCER_DMABUF_MEMORY_DEVICE_LOCAL
            : VIVID_PRODUCER_DMABUF_MEMORY_HOST_VISIBLE;
    if (request) {
        memset(request, 0, sizeof(*request));
        request->required_modifier = scheme.modifier;
        request->required_plane_count = scheme.plane_count;
        request->require_modifier = TRUE;
        request->memory_preference = output->memory_preference;
        request->debug_label = output_dmabuf_path_name(output->dmabuf_path);
        renderer_dmabuf_request_add_fourcc(request, scheme.fourcc);
    }

    g_autofree gchar* producer_uuid = gpu_uuid_to_hex(resolved_gpu.uuid);
    g_autofree gchar* consumer_uuid =
        caps ? gpu_uuid_to_hex(caps->peer_caps.identity.device_uuid) : g_strdup("");
    g_message("VividProducer: negotiated DMA-BUF output=%u path=%s relay=%s memory=%s "
              "memory-source=%s producer-render-node=%s producer-drm=%u:%u "
              "producer-uuid=%s consumer-render-node=%s consumer-drm=%u:%u "
              "consumer-uuid=%s producer-caps=%u allowed-fourccs=%u "
              "chosen-fourcc=0x%08x chosen-modifier=0x%016"
              G_GINT64_MODIFIER "x chosen-planes=%u same-device=%s "
              "identity=%s sync=0x%x color=0x%x sync-mode=%s",
              output->output_id,
              output_dmabuf_path_name(output->dmabuf_path),
              vivid_dmabuf_relay_mode_name(scheme.relay_mode),
              dmabuf_memory_preference_name(output->memory_preference),
              vivid_dmabuf_memory_source_name(scheme.memory_source),
              resolved_gpu.render_node[0] ? resolved_gpu.render_node : "(none)",
              resolved_gpu.drm_render_major,
              resolved_gpu.drm_render_minor,
              producer_uuid && *producer_uuid ? producer_uuid : "(unknown)",
              caps && caps->render_node && caps->render_node[0]
                  ? caps->render_node
                  : "(unknown)",
              caps ? caps->peer_caps.identity.drm_render_major : 0,
              caps ? caps->peer_caps.identity.drm_render_minor : 0,
              caps && caps->device_uuid && *caps->device_uuid
                  ? caps->device_uuid
                  : (consumer_uuid && *consumer_uuid ? consumer_uuid : "(unknown)"),
              renderer_caps.n_caps,
              request ? request->n_allowed_fourccs : (restrict_fourcc ? 1u : 0u),
              scheme.fourcc,
              (guint64)scheme.modifier,
              scheme.plane_count,
              scheme.same_device ? "true" : "false",
              caps && caps->identity_mode && *caps->identity_mode
                  ? caps->identity_mode
                  : "(unknown)",
              caps ? caps->peer_caps.sync_caps : 0,
              caps ? caps->peer_caps.color_caps : 0,
              output_sync_mode(scheme.sync));
    return TRUE;
}

/*
 * A driver update can leave the sandbox with only a software Vulkan device.
 * Check what Flatpak actually mounted for this process. An old extension may
 * still be installed on the host, and the sandbox may hide /sys/module.
 * Missing metadata alone is insufficient to diagnose a driver mismatch.
 */
static gchar*
missing_flatpak_nvidia_extension(void)
{
    g_autoptr(GKeyFile) info = g_key_file_new();
    if (!g_key_file_load_from_file(info, "/.flatpak-info", G_KEY_FILE_NONE, NULL))
        return NULL;
    g_auto(GStrv) extensions =
        g_key_file_get_string_list(info, "Instance", "runtime-extensions", NULL, NULL);
    g_autofree gchar* driver = NULL;
    if (!extensions || !g_file_get_contents("/proc/driver/nvidia/version", &driver, NULL, NULL))
        return NULL;

    g_autoptr(GRegex) pattern =
        g_regex_new("^NVRM version:[^\\n]*?\\s([0-9]+(?:\\.[0-9]+)+)(?=\\s|$)", 0, 0, NULL);
    g_autoptr(GMatchInfo) match = NULL;
    if (!g_regex_match(pattern, driver, 0, &match))
        return NULL;
    g_autofree gchar* version = g_match_info_fetch(match, 1);
    g_strdelimit(version, ".", '-');
    g_autofree gchar* expected =
        g_strconcat("org.freedesktop.Platform.GL.nvidia-", version, NULL);
    const gsize length = strlen(expected);
    for (guint i = 0; extensions[i]; i++) {
        /* Entries are extension IDs followed by '=' and the mounted commit. */
        const gchar* id = extensions[i];
        if (g_str_has_prefix(id, expected) && (id[length] == '=' || id[length] == '\0'))
            return NULL;
    }
    return g_steal_pointer(&expected);
}

static gchar*
gpu_uuid_to_hex(const guint8 uuid[VIVID_GPU_DEVICE_UUID_BYTES])
{
    GString* text = g_string_sized_new(VIVID_GPU_DEVICE_UUID_BYTES * 2);
    for (guint i = 0; i < VIVID_GPU_DEVICE_UUID_BYTES; i++)
        g_string_append_printf(text, "%02x", uuid[i]);
    return g_string_free(text, FALSE);
}

static const gchar*
output_memory_source_name(const Output* output)
{
    if (!output)
        return "unknown";
    if (output->dmabuf_path == OUTPUT_DMABUF_PATH_OPTIMIZED_SAME_DEVICE)
        return "gpu-native";
    if (output->dmabuf_path == OUTPUT_DMABUF_PATH_COMPAT_LINEAR &&
        output->memory_preference == VIVID_PRODUCER_DMABUF_MEMORY_HOST_VISIBLE)
        return "gpu-linear";
    if (output->dmabuf_path == OUTPUT_DMABUF_PATH_COMPAT_CPU_READBACK_RESERVED)
        return "dmabuf-heap-reserved";
    return output->memory_preference == VIVID_PRODUCER_DMABUF_MEMORY_DEVICE_LOCAL
        ? "gpu-native"
        : "gpu-linear";
}

static JsonObject*
gpu_device_to_json_object(const VividGpuDevice* device)
{
    JsonObject* object = json_object_new();
    g_autofree gchar* uuid = gpu_uuid_to_hex(device->uuid);
    g_autofree gchar* driver_uuid = gpu_uuid_to_hex(device->driver_uuid);

    json_object_set_string_member(object, "selector", device->selector);
    json_object_set_string_member(object, "render-node", device->render_node);
    json_object_set_string_member(object, "name", device->name);
    json_object_set_string_member(object, "pci-address", device->pci_address);
    json_object_set_string_member(object, "vendor",
                                  vivid_gpu_vendor_name(device->vendor_id));
    json_object_set_int_member(object, "vendor-id", device->vendor_id);
    json_object_set_string_member(object, "uuid", uuid);
    json_object_set_string_member(object, "driver-uuid", driver_uuid);
    json_object_set_boolean_member(object, "is-discrete", device->is_discrete);
    return object;
}

static JsonArray*
build_gpu_devices_json_array(VividProducerRenderer* renderer)
{
    JsonArray* array = json_array_new();
    const VividGpuDeviceList* devices =
        vivid_producer_renderer_gpu_devices(renderer);
    if (!devices)
        return array;

    for (guint i = 0; i < devices->n_devices; i++)
        json_array_add_object_element(array,
                                      gpu_device_to_json_object(&devices->devices[i]));
    return array;
}

static JsonObject*
output_to_json_object(const Output* output, const Output* primary)
{
    JsonObject* object = json_object_new();
    json_object_set_int_member(object, "outputId", output->output_id);
    json_object_set_int_member(object, "consumerOutputId", output->consumer_output_id);
    json_object_set_int_member(object, "monitorIndex", output->monitor_index);
    json_object_set_int_member(object, "x", output->display_x);
    json_object_set_int_member(object, "y", output->display_y);
    json_object_set_int_member(object, "logicalWidth", output->logical_width);
    json_object_set_int_member(object, "logicalHeight", output->logical_height);
    json_object_set_int_member(object, "physicalWidth", output->target_width);
    json_object_set_int_member(object, "physicalHeight", output->target_height);
    json_object_set_int_member(object, "routeWidth", output->width);
    json_object_set_int_member(object, "routeHeight", output->height);
    json_object_set_double_member(object, "scale", output->scale);
    json_object_set_int_member(object, "refreshRateMhz", output->refresh_rate_mhz);
    json_object_set_boolean_member(object, "primary", output == primary);
    json_object_set_boolean_member(object, "active", output->active);
    json_object_set_string_member(object,
                                  "desktop",
                                  output->desktop ? output->desktop : "");
    json_object_set_string_member(object,
                                  "displayKey",
                                  output->display_key ? output->display_key : "");
    json_object_set_string_member(object,
                                  "displayName",
                                  output->display_name ? output->display_name : "");
    return object;
}

static JsonArray*
build_outputs_json_array(Producer* producer)
{
    JsonArray* array = json_array_new();
    Output* primary = producer_primary_output(producer);
    for (guint client_index = 0; producer && client_index < producer->clients->len; client_index++) {
        Client* client = g_ptr_array_index(producer->clients, client_index);
        for (guint output_index = 0; client && output_index < client->outputs->len; output_index++) {
            Output* output = g_ptr_array_index(client->outputs, output_index);
            json_array_add_object_element(array,
                                          output_to_json_object(output, primary));
        }
    }
    return array;
}

static gchar*
playlist_local_time(void)
{
    /* A suspend, daylight saving or time zone change can move wall time
     * independently of the monotonic playback interval. */
    g_autoptr(GDateTime) local = g_date_time_new_now_local();
    return g_date_time_format(local, "%H:%M");
}

static GPtrArray*
producer_playlist_keys(Producer* producer, gboolean playing_only)
{
    GPtrArray* keys = g_ptr_array_new();
    if (!producer->config.change_wallpaper)
        return keys;
    if (producer_uses_clone_routes(producer)) {
        const Output* primary = producer_primary_output(producer);
        if (primary && !producer_clone_route_waiting_for_primary(producer))
            g_ptr_array_add(keys, primary->display_key);
        return keys;
    }
    for (guint i = 0; i < producer->clients->len; ++i) {
        Client* client = g_ptr_array_index(producer->clients, i);
        for (guint j = 0; j < client->outputs->len; ++j) {
            Output* output = g_ptr_array_index(client->outputs, j);
            if (playing_only && output->route && output->route->policy_paused)
                continue;
            g_ptr_array_add(keys, output->display_key);
        }
    }
    return keys;
}

static void
add_renderer_status(Producer* producer, JsonObject* object)
{
    JsonArray* errors = json_array_new();
    JsonObject* error_targets = json_object_new();
    JsonObject* upscales = json_object_new();
    for (guint i = 0; producer->routes && i < producer->routes->len; ++i) {
        RenderRoute* route = g_ptr_array_index(producer->routes, i);
        if (!route || !route->renderer || !route->outputs->len ||
            !vivid_producer_renderer_requires_worker(route->renderer))
            continue;
        const gchar* startup = vivid_producer_renderer_startup_error(route->renderer);
        const gchar* runtime = vivid_producer_renderer_runtime_error(route->renderer);
        const gchar* project = vivid_producer_renderer_project_path(route->renderer);
        const GPtrArray* details = vivid_producer_renderer_scene_errors(route->renderer);
        /* A delayed error can belong to a different monitor than the one
         * being edited. Keep the existing messages and identify their source
         * once per failed route, in the same snapshot as the diagnostics. */
        if (startup || runtime || (details && details->len && json_array_get_length(errors) < 8)) {
            const Output* primary = route->clone_route ? producer_primary_output(producer) : NULL;
            const gchar* key = primary ? primary->display_key : route->display_key;
            g_autofree gchar* id = g_strdup_printf("%u", route->route_id);
            JsonObject* target = json_object_new();
            json_object_set_string_member(target, "projectPath", project ? project : "");
            json_object_set_string_member(target, "displayKey", key ? key : "");
            json_object_set_object_member(error_targets, id, target);
        }
        if (startup || runtime) {
            g_autofree gchar* message = g_strdup_printf(
                startup ? "renderer route %u failed to start: %s" : "renderer route %u failed: %s",
                route->route_id, startup ? startup : runtime);
            json_array_add_string_element(errors, message);
            continue;
        }
        g_autoptr(JsonObject) status = vivid_producer_renderer_dup_upscale_status(route->renderer);
        if (status)
            json_object_set_string_member(status, "projectPath", project);
        for (guint j = 0; status && j < route->outputs->len; ++j) {
            const Output* output = g_ptr_array_index(route->outputs, j);
            if (!output->display_key || !*output->display_key)
                continue;
            json_object_set_object_member(upscales, output->display_key, json_object_ref(status));
        }
        if (!details || !details->len)
            continue;
        g_autofree gchar* name = project && *project ? g_path_get_basename(project) : NULL;
        for (guint j = 0; j < details->len && json_array_get_length(errors) < 8; ++j) {
            g_autofree gchar* message = g_strdup_printf(
                "renderer route %u: %s%s%s", route->route_id, name ? name : "", name ? " · " : "",
                (const gchar*)g_ptr_array_index(details, j));
            json_array_add_string_element(errors, message);
        }
    }
    json_object_set_array_member(object, "renderer-errors", errors);
    json_object_set_object_member(object, "renderer-error-targets", error_targets);
    json_object_set_object_member(object, "renderer-upscaling", upscales);
    g_autoptr(GPtrArray) keys = producer_playlist_keys(producer, FALSE);
    g_autofree gchar* clock = keys->len ? playlist_local_time() : NULL;
    json_object_set_object_member(object, "playlist",
        vivid_playlist_status(producer->playlist, &producer->config, keys, clock));
}

static gchar*
build_control_state_json(Producer* producer, gboolean status_only)
{
    /* A visible controller can check for a delayed backend failure without
     * serializing every project's saved properties, probing the filesystem
     * or enumerating GPUs on each request. */
    if (status_only) {
        g_autoptr(JsonObject) status = json_object_new();
        add_renderer_status(producer, status);
        g_autoptr(JsonNode) node = json_node_init_object(json_node_alloc(), status);
        return json_to_string(node, FALSE);
    }
    g_autoptr(JsonNode) root = vivid_producer_config_snapshot(&producer->config);
    JsonObject* object = json_node_get_object(root);
    add_renderer_status(producer, object);
    const VividProducerConfig* config = &producer->config;
    const VividDisplayPrefs* prefs = vivid_producer_config_display_prefs(
        config, config->current_config_display_key);
    const gchar* project = vivid_display_prefs_project_path(prefs);
    if (!*project)
        project = vivid_producer_renderer_project_path(producer->renderer);
    g_autofree gchar* directory = vivid_scene_resolve_assets_directory(
        config->scene_assets_directory, config->scene_library_paths, project);
    json_object_set_string_member(object, "resolved-scene-assets-directory", directory);
    if (*config->scene_assets_directory && !vivid_scene_is_assets_directory(directory)) {
        g_autofree gchar* error = g_strdup_printf("Scene assets directory is unavailable: %s",
                                                 config->scene_assets_directory);
        json_object_set_string_member(object, "scene-assets-error", error);
    }

    /*
     * Config is the user's requested render-device value. The resolved fields
     * are runtime facts from the renderer after a GPU selector was
     * mapped to a concrete Vulkan physical device. WebUI and the consumer must
     * use these fields instead of re-resolving or guessing independently.
     */
    json_object_set_array_member(object,
                                 "gpu-devices",
                                 build_gpu_devices_json_array(producer->renderer));
    if (producer->missing_nvidia_extension)
        json_object_set_string_member(object, "missing-nvidia-extension",
                                      producer->missing_nvidia_extension);
    json_object_set_array_member(object,
                                 "outputs",
                                 build_outputs_json_array(producer));

    VividGpuDevice resolved_gpu;
    if (vivid_producer_renderer_resolved_gpu(producer->renderer, &resolved_gpu)) {
        g_autofree gchar* uuid = gpu_uuid_to_hex(resolved_gpu.uuid);
        g_autofree gchar* driver_uuid = gpu_uuid_to_hex(resolved_gpu.driver_uuid);
        json_object_set_string_member(object, "resolved-render-device", resolved_gpu.selector);
        json_object_set_string_member(object,
                                      "resolved-render-node",
                                      resolved_gpu.render_node);
        json_object_set_string_member(object,
                                      "resolved-vendor",
                                      vivid_gpu_vendor_name(resolved_gpu.vendor_id));
        json_object_set_int_member(object,
                                   "resolved-vendor-id",
                                   resolved_gpu.vendor_id);
        json_object_set_string_member(object,
                                      "resolved-device-name",
                                      resolved_gpu.name);
        json_object_set_string_member(object,
                                      "resolved-pci-address",
                                      resolved_gpu.pci_address);
        json_object_set_string_member(object,
                                      "resolved-device-uuid",
                                      uuid);
        json_object_set_string_member(object,
                                      "resolved-driver-uuid",
                                      driver_uuid);
    } else {
        json_object_set_string_member(object, "resolved-render-node", "");
        json_object_set_string_member(object, "resolved-vendor", "unknown");
        json_object_set_int_member(object, "resolved-vendor-id", 0);
        json_object_set_string_member(object, "resolved-device-name", "");
        json_object_set_string_member(object, "resolved-pci-address", "");
        json_object_set_string_member(object, "resolved-device-uuid", "");
        json_object_set_string_member(object, "resolved-driver-uuid", "");
    }

    return json_to_string(root, FALSE);
}

static guint64
producer_next_config_generation(Producer* producer)
{
    if (!producer)
        return 0;
    if (producer->next_config_generation == G_MAXUINT64)
        producer->next_config_generation = 0;
    return ++producer->next_config_generation;
}

static gchar*
default_socket_path(void)
{
    const gchar* env_socket = g_getenv("VIVID_DISPLAY_SOCKET");
    if (env_socket && *env_socket)
        return g_strdup(env_socket);

    const gchar* runtime_dir = g_get_user_runtime_dir();
    gchar* host_runtime_dir = NULL;

    /*
     * Flatpak sets XDG_RUNTIME_DIR to /run/user/$uid/app/$appid. The GNOME
     * Shell extension runs outside the sandbox and connects to the host runtime
     * dir, so a packaged producer must deliberately publish the socket under
     * /run/user/$uid/vivid instead of inside the app-private runtime dir.
     */
    if (g_file_test("/.flatpak-info", G_FILE_TEST_EXISTS)) {
        g_autofree gchar* parent = g_path_get_dirname(runtime_dir);
        g_autofree gchar* parent_name = g_path_get_basename(parent);
        if (g_strcmp0(parent_name, "app") == 0)
            host_runtime_dir = g_path_get_dirname(parent);
    }

    if (!host_runtime_dir)
        host_runtime_dir = g_strdup(runtime_dir);

    gchar* socket_path =
        g_build_filename(host_runtime_dir, "vivid", "display-v1.sock", NULL);
    g_free(host_runtime_dir);
    return socket_path;
}

static gboolean
set_fd_nonblocking(gint fd)
{
    const gint flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0)
        return FALSE;
    if ((flags & O_NONBLOCK) != 0)
        return TRUE;
    return fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
}

static void
client_outbox_entry_free(gpointer data)
{
    ClientOutboxEntry* entry = data;
    if (!entry)
        return;
    if (entry->data)
        g_byte_array_unref(entry->data);
    g_free(entry);
}

static void
client_outbox_clear(Client* client)
{
    if (!client)
        return;

    while (!g_queue_is_empty(&client->outbox)) {
        ClientOutboxEntry* entry = g_queue_pop_head(&client->outbox);
        client_outbox_entry_free(entry);
    }
    client->outbox_pending_bytes = 0;
    client->outbox_offset = 0;
}

static void
client_outbox_update_write_watch(Client* client)
{
    if (!client || client->fd < 0)
        return;

    if (g_queue_is_empty(&client->outbox)) {
        if (client->write_source_id != 0) {
            g_source_remove(client->write_source_id);
            client->write_source_id = 0;
        }
        return;
    }

    if (client->write_source_id != 0)
        return;

    /*
     * Client owns the socket. A GIOChannel with close-on-unref transfers that
     * ownership to the watch and closes the socket whenever the watch is
     * replaced. Rebind bursts commonly enqueue several frames before G_IO_OUT,
     * so replacing such a watch could close client->fd and let Vulkan reuse the
     * descriptor number for a non-socket before the control ACK was sent.
     */
    GSource* source =
        g_unix_fd_source_new(client->fd,
                             G_IO_OUT | G_IO_HUP | G_IO_ERR | G_IO_NVAL);
    g_source_set_callback(source, G_SOURCE_FUNC(client_write_ready), client, NULL);
    g_source_set_name(source, "vivid-producer-client-outbox");
    client->write_source_id = g_source_attach(source, NULL);
    g_source_unref(source);
}

static gboolean
client_flush_outbox(Client* client)
{
    if (!client || client->fd < 0)
        return FALSE;

    while (!g_queue_is_empty(&client->outbox)) {
        ClientOutboxEntry* entry = g_queue_peek_head(&client->outbox);
        if (!entry || !entry->data || entry->data->len == 0) {
            g_queue_pop_head(&client->outbox);
            client_outbox_entry_free(entry);
            client->outbox_offset = 0;
            continue;
        }

        const gsize remaining = entry->data->len - client->outbox_offset;
        const ssize_t sent =
            vivid_display_send_bytes_nonblocking(client->fd,
                                                  entry->data->data + client->outbox_offset,
                                                  remaining);
        if (sent < 0) {
            const gint error = (gint)-sent;
            if (error == EAGAIN || error == EWOULDBLOCK)
                return FALSE;
            g_warning("VividProducer: outbox send failed: %s", g_strerror(error));
            return FALSE;
        }
        if (sent == 0)
            return FALSE;

        client->outbox_offset += (gsize)sent;
        if (client->outbox_offset >= entry->data->len) {
            g_queue_pop_head(&client->outbox);
            client->outbox_pending_bytes -= entry->data->len;
            client_outbox_entry_free(entry);
            client->outbox_offset = 0;
        }
    }

    return TRUE;
}

static gboolean
client_prepare_fd_send(Client* client, guint16 opcode)
{
    if (!client || client->fd < 0)
        return FALSE;

    /*
     * Ancillary data cannot be resumed after a partial sendmsg(). Do not let
     * an fd-bearing event overtake an earlier plain event that is still queued
     * because the non-blocking socket was briefly full. Retrying the higher
     * level operation is safer than corrupting the consumer's frame stream.
     */
    if (g_queue_is_empty(&client->outbox))
        return TRUE;

    client_flush_outbox(client);
    if (g_queue_is_empty(&client->outbox))
        return TRUE;

    g_warning("VividProducer: fd-bearing frame opcode=%u blocked behind "
              "queued output; deferring",
              opcode);
    return FALSE;
}

static gboolean
client_write_ready(gint fd, GIOCondition condition, gpointer user_data)
{
    Client* client = user_data;
    (void)fd;
    if (!client)
        return G_SOURCE_REMOVE;

    if ((condition & (G_IO_ERR | G_IO_HUP | G_IO_NVAL)) != 0) {
        client->write_source_id = 0;
        client_disconnect(client, "socket write error");
        return G_SOURCE_REMOVE;
    }

    if (client_flush_outbox(client)) {
        client->write_source_id = 0;
        return G_SOURCE_REMOVE;
    }
    return G_SOURCE_CONTINUE;
}

static GByteArray*
client_build_frame_bytes(guint16 opcode, const guint8* body, gsize body_len)
{
    if (body_len > VIVID_DISPLAY_CODEC_MAX_BODY_BYTES)
        return NULL;

    GByteArray* frame = g_byte_array_sized_new(4 + body_len);
    const guint16 wire_len = (guint16)(body_len + 4);
    g_byte_array_append(frame, (const guint8*)&opcode, sizeof(opcode));
    g_byte_array_append(frame, (const guint8*)&wire_len, sizeof(wire_len));
    if (body_len > 0 && body)
        g_byte_array_append(frame, body, body_len);
    return frame;
}

static gboolean
client_queue_frame_bytes(Client* client, GByteArray* frame)
{
    if (!client || !frame || frame->len == 0)
        return FALSE;

    if (client->outbox_pending_bytes + frame->len > CLIENT_OUTBOX_MAX_BYTES) {
        g_warning("VividProducer: client outbox exceeded %u bytes; refusing frame",
                  (guint)CLIENT_OUTBOX_MAX_BYTES);
        g_byte_array_unref(frame);
        return FALSE;
    }

    ClientOutboxEntry* entry = g_new0(ClientOutboxEntry, 1);
    entry->data = frame;
    g_queue_push_tail(&client->outbox, entry);
    client->outbox_pending_bytes += frame->len;

    client_flush_outbox(client);
    client_outbox_update_write_watch(client);

    return TRUE;
}

static gboolean
client_send_frame(Client* client,
                  guint16 opcode,
                  const guint8* body,
                  gsize body_len,
                  const int* fds,
                  gsize n_fds)
{
    if (!client || client->fd < 0)
        return FALSE;

    if (n_fds > 0) {
        if (!client_prepare_fd_send(client, opcode))
            return FALSE;

        const gint result =
            vivid_display_send_frame(client->fd, opcode, body, body_len, fds, n_fds);
        if (result == -EAGAIN || result == -EWOULDBLOCK) {
            g_warning("VividProducer: fd-bearing frame opcode=%u blocked",
                      opcode);
            return FALSE;
        }
        if (result < 0) {
            g_warning("VividProducer: fd-bearing frame opcode=%u failed: %s",
                      opcode,
                      g_strerror(-result));
            return FALSE;
        }
        return TRUE;
    }

    g_autoptr(GByteArray) frame = client_build_frame_bytes(opcode, body, body_len);
    if (!frame)
        return FALSE;

    /* Preserve wire order whenever a previous plain frame is already queued. */
    if (!g_queue_is_empty(&client->outbox))
        return client_queue_frame_bytes(client, g_steal_pointer(&frame));

    /*
     * Try an immediate send before queueing so the common non-blocking path
     * stays hot. Any remainder is queued and drained on G_IO_OUT.
     */
    const ssize_t sent =
        vivid_display_send_bytes_nonblocking(client->fd, frame->data, frame->len);
    if (sent == (ssize_t)frame->len)
        return TRUE;
    if (sent < 0) {
        const gint error = (gint)-sent;
        if (error == EPIPE || error == ECONNRESET)
            return FALSE;
        if (error != EAGAIN && error != EWOULDBLOCK) {
            g_warning("VividProducer: frame opcode=%u send failed: %s",
                      opcode,
                      g_strerror(error));
            return FALSE;
        }
    }

    if (sent > 0) {
        g_byte_array_remove_range(frame, 0, (guint)sent);
        if (frame->len == 0)
            return TRUE;
    }

    return client_queue_frame_bytes(client, g_steal_pointer(&frame));
}

static void
client_disconnect(Client* client, const gchar* reason)
{
    if (!client)
        return;

    if (reason && *reason)
        g_message("VividProducer: disconnecting client: %s", reason);
    client_free(client);
}

static gboolean
send_json_frame(Client* client, guint16 opcode, const gchar* json)
{
    const guint8* body = (const guint8*)(json ? json : "{}");
    const gsize body_len = strlen((const gchar*)body);
    return client_send_frame(client, opcode, body, body_len, NULL, 0);
}

static gboolean
send_control_json_fd(Client* client, guint16 control_opcode, const gchar* json, gint fd)
{
    const gchar* payload = json ? json : "{}";
    const gsize json_len = strlen(payload);
    if (json_len > VIVID_DISPLAY_CODEC_MAX_BODY_BYTES - VIVID_DISPLAY_CONTROL_HEADER_BYTES) {
        g_warning("VividProducer: control payload too large: %" G_GSIZE_FORMAT, json_len);
        return FALSE;
    }

    g_autofree guint8* body = g_malloc0(VIVID_DISPLAY_CONTROL_HEADER_BYTES + json_len);
    vivid_display_control_header_encode(body,
                                         control_opcode,
                                         0,
                                         (guint32)json_len);
    memcpy(body + VIVID_DISPLAY_CONTROL_HEADER_BYTES, payload, json_len);

    return client_send_frame(client,
                              VIVID_DISPLAY_EVT_CONTROL,
                              body,
                              VIVID_DISPLAY_CONTROL_HEADER_BYTES + json_len,
                              fd < 0 ? NULL : &fd,
                              fd < 0 ? 0 : 1);
}

static gboolean
send_control_json(Client* client, guint16 control_opcode, const gchar* json)
{
    return send_control_json_fd(client, control_opcode, json, -1);
}

static gboolean
send_control_ack(Client* client,
                 guint16 request_opcode,
                 gboolean saved,
                 guint64 request_id)
{
    g_autofree gchar* json =
        g_strdup_printf("{\"ok\":true,\"requestOpcode\":%u,\"requestId\":%"
                      G_GUINT64_FORMAT ",\"configSaved\":%s}",
                      request_opcode,
                      request_id,
                      saved ? "true" : "false");
    return send_control_json(client, VIVID_DISPLAY_CONTROL_ACK, json);
}

static gboolean
send_control_error(Client* client,
                   guint16 request_opcode,
                   guint code,
                   guint64 request_id,
                   const gchar* message)
{
    g_autofree gchar* quoted =
        vivid_json_quote_string(message ? message : "invalid control request");
    g_autofree gchar* json =
        g_strdup_printf("{\"%s\":false,\"%s\":%u,\"%s\":%"
                        G_GUINT64_FORMAT ",\"%s\":%u,\"%s\":%s}",
                        VIVID_JSON_CONTROL_ENVELOPE_OK,
                        VIVID_JSON_CONTROL_ENVELOPE_REQUEST_OPCODE,
                        request_opcode,
                        VIVID_JSON_CONTROL_ENVELOPE_REQUEST_ID,
                        request_id,
                        VIVID_JSON_CONTROL_ENVELOPE_CODE,
                        code,
                        VIVID_JSON_CONTROL_ENVELOPE_MESSAGE,
                        quoted);
    return send_control_json(client, VIVID_DISPLAY_CONTROL_ERROR, json);
}

typedef enum
{
    PRODUCER_RENDERER_STARTUP_READY,
    PRODUCER_RENDERER_STARTUP_PENDING,
    PRODUCER_RENDERER_STARTUP_FAILED,
} ProducerRendererStartupState;

static ProducerRendererStartupState
producer_renderer_startup_state(Producer* producer, gchar** out_error)
{
    gboolean pending = FALSE;
    if (out_error)
        *out_error = NULL;

    for (guint i = 0; producer && producer->routes && i < producer->routes->len; i++) {
        RenderRoute* route = g_ptr_array_index(producer->routes, i);
        if (!route || !route->renderer ||
            route->outputs->len == 0 ||
            !vivid_producer_renderer_requires_worker(route->renderer)) {
            continue;
        }

        const gchar* startup_error =
            vivid_producer_renderer_startup_error(route->renderer);
        if (startup_error) {
            if (out_error) {
                *out_error = g_strdup_printf("renderer route %u failed to start: %s",
                                             route->route_id,
                                             startup_error);
            }
            return PRODUCER_RENDERER_STARTUP_FAILED;
        }
        if (!vivid_producer_renderer_worker_is_active(route->renderer))
            pending = TRUE;
    }

    return pending
        ? PRODUCER_RENDERER_STARTUP_PENDING
        : PRODUCER_RENDERER_STARTUP_READY;
}

static void
producer_supersede_pending_set_state(Producer* producer)
{
    const PendingSetState pending = producer->pending_set_state;
    if (!pending.client)
        return;

    producer->pending_set_state.client = NULL;
    send_control_error(pending.client,
                       pending.opcode,
                       VIVID_DISPLAY_ERR_CONTROL_SUPERSEDED,
                       pending.request_id,
                       "renderer startup was superseded by a newer request");
}

static void
producer_clear_renderer_startup_errors(Producer* producer)
{
    if (!producer)
        return;
    vivid_producer_renderer_clear_startup_error(producer->renderer);
    for (guint i = 0; producer->routes && i < producer->routes->len; i++) {
        RenderRoute* route = g_ptr_array_index(producer->routes, i);
        if (route && route->renderer != producer->renderer)
            vivid_producer_renderer_clear_startup_error(route->renderer);
    }
}

static void
producer_evaluate_pending_set_state(Producer* producer)
{
    const PendingSetState pending = producer->pending_set_state;
    if (!pending.client)
        return;

    g_autofree gchar* startup_error = NULL;
    const ProducerRendererStartupState state =
        producer_renderer_startup_state(producer, &startup_error);
    if (state == PRODUCER_RENDERER_STARTUP_PENDING)
        return;

    producer->pending_set_state.client = NULL;
    if (state == PRODUCER_RENDERER_STARTUP_FAILED) {
        g_warning("VividProducer: control request=%" G_GUINT64_FORMAT
                  " renderer startup failed: %s",
                  pending.request_id,
                  startup_error ? startup_error : "unknown renderer startup error");
        send_control_error(pending.client,
                           pending.opcode,
                           VIVID_DISPLAY_ERR_CONTROL_RENDERER_START_FAILED,
                           pending.request_id,
                           startup_error ? startup_error
                                         : "renderer worker failed before its first frame");
        return;
    }

    g_message("VividProducer: control request=%" G_GUINT64_FORMAT
              " completed after all required renderer workers became ACTIVE",
              pending.request_id);
    send_control_ack(pending.client, pending.opcode, TRUE, pending.request_id);
}

static gboolean G_GNUC_PRINTF(4, 5)
send_display_error(Client* client, guint code, gboolean fatal, const gchar* format, ...)
{
    va_list args;
    va_start(args, format);
    g_autofree gchar* message = g_strdup_vprintf(format, args);
    va_end(args);

    const char* error_name = vivid_display_error_name((int)code);
    g_warning("VividProducer: display error code=%u name=%s domain=%s fatal=%s: %s",
              code,
              error_name ? error_name : "UNKNOWN",
              vivid_display_error_domain((int)code),
              fatal ? "true" : "false",
              message ? message : "(none)");

    g_autofree gchar* quoted =
        vivid_json_quote_string(message ? message : "display producer error");
    g_autofree gchar* json =
        g_strdup_printf("{\"%s\":%u,\"%s\":%s,\"%s\":%s}",
                        VIVID_JSON_EVT_ERROR_CODE,
                        code,
                        VIVID_JSON_EVT_ERROR_FATAL,
                        fatal ? "true" : "false",
                        VIVID_JSON_EVT_ERROR_MESSAGE,
                        quoted);
    return send_json_frame(client, VIVID_DISPLAY_EVT_ERROR, json);
}

static gboolean G_GNUC_PRINTF(3, 4)
client_protocol_error(Client* client, guint code, const gchar* format, ...)
{
    va_list args;
    va_start(args, format);
    g_autofree gchar* message = g_strdup_vprintf(format, args);
    va_end(args);

    send_display_error(client, code, TRUE, "%s", message);
    return FALSE;
}

static gboolean
send_welcome(Client* client, guint32 negotiated_version)
{
    g_autofree gchar* json =
        g_strdup_printf("{\"%s\":\"%s\","
                        "\"%s\":%u,"
                        "\"%s\":%u,"
                        "\"%s\":[\"socket-control-v1\","
                        "\"wallpaper-screenshot-v1\","
                        "\"dmabuf-buffer-transport-v2\","
                        "\"explicit-sync-fd-v1\","
                        "\"dmabuf-bind-failed-v1\","
                        "\"dmabuf-unbind-done-v1\","
                        "\"unbind-v2\","
                        "\"producer-config-json-v1\","
                        "\"window-state-policy-v1\"]}",
                        VIVID_JSON_WELCOME_PROTOCOL,
                        VIVID_DISPLAY_PROTOCOL_NAME,
                        VIVID_JSON_WELCOME_VERSION,
                        VIVID_DISPLAY_PROTOCOL_VERSION,
                        VIVID_JSON_WELCOME_NEGOTIATED_VERSION,
                        negotiated_version,
                        VIVID_JSON_WELCOME_FEATURES);
    return send_json_frame(client, VIVID_DISPLAY_EVT_WELCOME, json);
}

static gboolean
send_output_accepted(Client* client, const Output* output)
{
    g_autofree gchar* json =
        g_strdup_printf("{\"%s\":%u,"
                        "\"%s\":%u,"
                        "\"%s\":%u,"
                        "\"%s\":%s,"
                        "\"%s\":%u,"
                        "\"%s\":%u,"
                        "\"%s\":%u,"
                        "\"%s\":%u,"
                        "\"%s\":%.6f}",
                        VIVID_JSON_OUTPUT_ACCEPTED_CONSUMER_OUTPUT_ID,
                        output->consumer_output_id,
                        VIVID_JSON_OUTPUT_ACCEPTED_OUTPUT_ID,
                        output->output_id,
                        VIVID_JSON_OUTPUT_ACCEPTED_MONITOR_INDEX,
                        output->monitor_index,
                        VIVID_JSON_OUTPUT_ACCEPTED_ACTIVE,
                        output->active ? "true" : "false",
                        VIVID_JSON_OUTPUT_ACCEPTED_LOGICAL_WIDTH,
                        output->logical_width,
                        VIVID_JSON_OUTPUT_ACCEPTED_LOGICAL_HEIGHT,
                        output->logical_height,
                        VIVID_JSON_OUTPUT_ACCEPTED_WIDTH,
                        output->width,
                        VIVID_JSON_OUTPUT_ACCEPTED_HEIGHT,
                        output->height,
                        VIVID_JSON_OUTPUT_ACCEPTED_SCALE,
                        output->scale);

    return send_json_frame(client, VIVID_DISPLAY_EVT_OUTPUT_ACCEPTED, json);
}

static void
producer_close_frame_queue(Producer* producer, gboolean cancel_pending)
{
    /* An in-flight download owns the old reader until its GPU copy ends. */
    if (producer->screenshot)
        producer->screenshot_reader = NULL;
    else
        g_clear_pointer(&producer->screenshot_reader, vivid_screenshot_reader_free);
    vivid_frame_queue_free(producer->frame_queue, cancel_pending);
    producer->frame_queue = NULL;

    if (producer->gbm_device) {
        gbm_device_destroy(producer->gbm_device);
        producer->gbm_device = NULL;
    }

    if (producer->render_fd >= 0) {
        close(producer->render_fd);
        producer->render_fd = -1;
    }

    g_clear_pointer(&producer->render_node_path, g_free);
}

static gboolean
producer_open_frame_queue(Producer* producer)
{
    const gchar* override = g_getenv("VIVID_DRM_RENDER_NODE");
    const gboolean explicit_node = override && *override;
    VividGpuDevice gpu;
    const gboolean resolved = vivid_producer_renderer_resolved_gpu(producer->renderer, &gpu);
    const gchar* path = explicit_node ? override :
        (resolved && gpu.render_node[0] ? gpu.render_node : NULL);
    if (producer->frame_queue && g_strcmp0(producer->render_node_path, path) == 0)
        return TRUE;

    /* Only the device resolver can establish which DRM node belongs to the
     * selected Vulkan GPU. A directory scan here could silently switch GPUs
     * on a multi-device host. A UUID-only producer needs no DRM descriptor
     * for DMA-BUF transport. The diagnostic GBM allocator checks separately
     * that it has an open node for the selected GPU. */
    gint fd = -1;
    if (path) {
        fd = open(path, O_RDWR | O_CLOEXEC);
        if (fd < 0) {
            g_warning("VividProducer: cannot open DRM render node %s: %s", path, g_strerror(errno));
            if (explicit_node)
                return FALSE;
            path = NULL;
        }
    }

    if (producer->frame_queue)
        producer_close_frame_queue(producer, FALSE);
    producer->frame_queue = vivid_frame_queue_new(fd);
    producer->render_fd = fd;
    producer->render_node_path = g_strdup(path);
    g_message("VividProducer: GPU=%s render-node=%s release transports=%s",
              resolved ? gpu.selector : "(unresolved)", path ? path : "(none)",
              vivid_frame_queue_sync_caps(producer->frame_queue) & VIVID_DMABUF_SYNC_CAP_SYNCOBJ_BINARY
                  ? "drm-syncobj,sync-file" : "sync-file");
    return TRUE;
}

static struct gbm_bo*
create_output_bo(Producer* producer,
                 guint32   width,
                 guint32   height,
                 GError**  error)
{
    const uint64_t linear_modifier = DRM_FORMAT_MOD_LINEAR;
    const guint32 write_flags = GBM_BO_USE_WRITE;
    g_autofree gchar* modifier_error = NULL;
    g_autofree gchar* linear_error = NULL;
    g_autofree gchar* write_error = NULL;

    /*
     * Prefer an explicitly linear DMA-BUF because it is the easiest format for
     * every consumer to import and for the current producer renderer to update
     * from the CPU. Do not mix GBM_BO_USE_RENDERING with GBM_BO_USE_WRITE here:
     * NVIDIA GBM advertises that combination as supported on some systems but
     * rejects actual allocations with EINVAL. The producer is not rendering
     * into this BO with GL/Vulkan yet, so CPU-write flags express the real
     * ownership model more accurately.
     */
    errno = 0;
    struct gbm_bo* bo =
        gbm_bo_create_with_modifiers2(producer->gbm_device,
                                      width,
                                      height,
                                      DRM_FORMAT_XRGB8888,
                                      &linear_modifier,
                                      1,
                                      write_flags);
    if (bo)
        return bo;

    modifier_error =
        g_strdup(errno != 0 ? g_strerror(errno) : "driver rejected format/modifier");
    g_message("VividProducer: linear modifier GBM BO allocation failed for %ux%u: %s",
              width,
              height,
              modifier_error);

    const guint32 linear_flags = GBM_BO_USE_WRITE | GBM_BO_USE_LINEAR;
    errno = 0;
    bo = gbm_bo_create(producer->gbm_device,
                       width,
                       height,
                       DRM_FORMAT_XRGB8888,
                       linear_flags);
    if (bo)
        return bo;

    linear_error =
        g_strdup(errno != 0 ? g_strerror(errno) : "driver rejected flags");
    g_message("VividProducer: linear GBM BO allocation failed for %ux%u flags=0x%x: %s",
              width,
              height,
              linear_flags,
              linear_error);

    errno = 0;
    bo = gbm_bo_create(producer->gbm_device,
                       width,
                       height,
                       DRM_FORMAT_XRGB8888,
                       write_flags);
    if (bo)
        return bo;

    write_error =
        g_strdup(errno != 0 ? g_strerror(errno) : "driver rejected flags");
    g_warning("VividProducer: DMA-BUF GBM BO allocation failed for %ux%u flags=0x%x: %s",
              width,
              height,
              write_flags,
              write_error);
    vivid_set_buffer_error(error,
                           "GBM BO allocation failed on render node %s for %ux%u: "
                           "with linear modifier failed: %s; "
                           "with GBM_BO_USE_LINEAR|GBM_BO_USE_WRITE failed: %s; "
                           "with GBM_BO_USE_WRITE failed: %s",
                           producer->render_node_path ? producer->render_node_path : "(none)",
                           width,
                           height,
                           modifier_error,
                           linear_error,
                           write_error);
    return NULL;
}

static gboolean
fill_output_buffer(Output* output, GError** error)
{
    if (!output->bo) {
        vivid_set_buffer_error(error, "cannot fill output=%u without a GBM BO", output->output_id);
        return FALSE;
    }

    void* map_data = NULL;
    guint32 map_stride = 0;
    errno = 0;
    guint8* pixels = gbm_bo_map(output->bo,
                                0,
                                0,
                                output->width,
                                output->height,
                                GBM_BO_TRANSFER_WRITE,
                                &map_stride,
                                &map_data);
    if (pixels) {
        if (map_stride < output->width * 4u) {
            g_warning("VividProducer: gbm_bo_map returned invalid stride=%u for output=%u",
                      map_stride,
                      output->output_id);
            gbm_bo_unmap(output->bo, map_data);
            vivid_set_buffer_error(error,
                                   "gbm_bo_map returned invalid stride=%u for output=%u size=%ux%u",
                                   map_stride,
                                   output->output_id,
                                   output->width,
                                   output->height);
            return FALSE;
        }

        vivid_producer_renderer_write_frame(output_renderer(output),
                                             pixels,
                                             map_stride,
                                             output->width,
                                             output->height,
                                             output->sequence);
        gbm_bo_unmap(output->bo, map_data);
        return TRUE;
    }

    g_message("VividProducer: gbm_bo_map failed for output=%u: %s; trying gbm_bo_write",
              output->output_id,
              errno != 0 ? g_strerror(errno) : "driver rejected CPU map");

    const gsize buffer_size = output->buffers[0].size;
    g_autofree guint8* staging = g_malloc0(buffer_size);
    vivid_producer_renderer_write_frame(output_renderer(output),
                                         staging,
                                         output->stride,
                                         output->width,
                                         output->height,
                                         output->sequence);
    errno = 0;
    if (gbm_bo_write(output->bo, staging, buffer_size) == 0)
        return TRUE;

    g_warning("VividProducer: gbm_bo_write failed for output=%u: %s",
              output->output_id,
              errno != 0 ? g_strerror(errno) : "driver rejected write transfer");
    vivid_set_buffer_error(error,
                           "gbm_bo_map and gbm_bo_write failed for output=%u: %s",
                           output->output_id,
                           errno != 0 ? g_strerror(errno) : "driver rejected write transfer");
    return FALSE;
}

static void
output_close_plane_fds(Output* output)
{
    for (guint buffer = 0; buffer < G_N_ELEMENTS(output->buffers); buffer++) {
        for (guint plane = 0; plane < VIVID_DISPLAY_DMABUF_MAX_PLANES; plane++) {
            if (output->buffers[buffer].plane_fds[plane] >= 0) {
                close(output->buffers[buffer].plane_fds[plane]);
                output->buffers[buffer].plane_fds[plane] = -1;
            }
        }
    }
}

static void
output_init_plane_fds(Output* output)
{
    for (guint buffer = 0; buffer < G_N_ELEMENTS(output->buffers); buffer++) {
        for (guint plane = 0; plane < VIVID_DISPLAY_DMABUF_MAX_PLANES; plane++)
            output->buffers[buffer].plane_fds[plane] = -1;
    }
}

static void
output_release_buffers(Output* output)
{
    if (output->n_buffers && output->relay_mode == VIVID_DMABUF_RELAY_MODE_DIRECT_IMPORT)
        vivid_frame_queue_end_generation(output->client->producer->frame_queue,
                                         output->output_id, output->generation);
    output_close_plane_fds(output);
    if (output->bo) {
        gbm_bo_destroy(output->bo);
        output->bo = NULL;
    }
    output->n_buffers = 0;
    output->transition_bound = FALSE;
    g_clear_pointer(&output->published_frame, vivid_frame_delivery_unref);
    output->stride = 0;
    output->modifier = 0;
    output->fourcc = 0;
    output->premultiplied = FALSE;
    output->dmabuf_path = OUTPUT_DMABUF_PATH_UNNEGOTIATED;
    output->relay_mode = VIVID_DMABUF_RELAY_MODE_SHADOW_COPY;
    output->memory_preference = VIVID_PRODUCER_DMABUF_MEMORY_DEFAULT;
    output->consumer_same_render_node = FALSE;
    memset(output->buffers, 0, sizeof(output->buffers));
    output_init_plane_fds(output);
}

static gboolean
output_blacklist_producer_modifier(Output* output,
                                   guint32 fourcc,
                                   guint64 modifier,
                                   guint32 plane_count)
{
    if (!output)
        return FALSE;

    if (modifier == DRM_FORMAT_MOD_INVALID)
        modifier = DRM_FORMAT_MOD_LINEAR;
    for (guint32 i = 0; i < output->n_producer_blacklist; i++) {
        const VividDmaBufModifierCap* entry = &output->producer_blacklist[i];
        if (entry->fourcc == fourcc && entry->modifier == modifier)
            return FALSE;
    }

    if (output->n_producer_blacklist >= G_N_ELEMENTS(output->producer_blacklist))
        return FALSE;

    output->producer_blacklist[output->n_producer_blacklist++] =
        (VividDmaBufModifierCap) {
            .fourcc = fourcc,
            .modifier = modifier,
            .plane_count = plane_count,
        };
    return TRUE;
}

static VividProducerRendererDmaBufPrepareStatus
output_prepare_renderer_buffers(Producer* producer, Output* output, GError** error)
{
    VividProducerRendererBufferSet set = {0};
    VividProducerRendererDmaBufRequest request = {0};
    VividGpuDevice resolved_gpu;
    if (!vivid_producer_renderer_resolved_gpu(output_renderer(output), &resolved_gpu)) {
        /* Resolve once and pass the same GPU identity to the worker and
         * BIND_BUFFERS. A missing DRM node is fine with a verified UUID. */
        g_warning("VividProducer: refusing renderer DMA-BUF output because "
                  "render-device='%s' has no resolved GPU render-node=(unresolved) "
                  "vendor=unknown device=(unknown)",
                  producer->config.render_device ? producer->config.render_device : "auto");
        vivid_set_buffer_error(error,
                               "render-device '%s' has no resolved GPU identity for renderer DMA-BUF output",
                               producer->config.render_device ? producer->config.render_device : "auto");
        return VIVID_PRODUCER_RENDERER_DMABUF_PREPARE_UNSUPPORTED;
    }

    if (!vivid_producer_renderer_prefers_dmabuf_buffers(output_renderer(output))) {
        vivid_set_buffer_error(error, "current renderer does not export DMA-BUF buffers");
        return VIVID_PRODUCER_RENDERER_DMABUF_PREPARE_UNSUPPORTED;
    }

    vivid_producer_renderer_set_target_extent(output_renderer(output),
                                              output->width,
                                              output->height,
                                              output_render_scale(output));
    if (!vivid_producer_renderer_is_ready_for_dmabuf_negotiation(
            output_renderer(output))) {
        vivid_set_buffer_error(error,
                               "renderer worker is still completing its lifecycle transaction");
        return VIVID_PRODUCER_RENDERER_DMABUF_PREPARE_NOT_READY;
    }

    for (guint retry = 0; retry <= VIVID_DMABUF_NEGOTIATION_MAX_BLACKLIST; retry++) {
        if (!output_negotiate_linear_dmabuf(output, producer, FALSE, 0, TRUE, &request, error))
            return VIVID_PRODUCER_RENDERER_DMABUF_PREPARE_UNSUPPORTED;

        VividProducerRendererDmaBufPrepareStatus prepare_status =
            vivid_producer_renderer_prepare_dmabuf_buffers_ex(output_renderer(output),
                                                               output->width,
                                                               output->height,
                                                               output_render_scale(output),
                                                               &request,
                                                               &set);
        if (prepare_status == VIVID_PRODUCER_RENDERER_DMABUF_PREPARE_OK)
            break;

        vivid_producer_renderer_buffer_set_clear(&set);
        if (prepare_status == VIVID_PRODUCER_RENDERER_DMABUF_PREPARE_NOT_READY) {
            vivid_set_buffer_error(error,
                                   "renderer-owned DMA-BUF preparation is pending for output=%u "
                                   "size=%ux%u status=%u path=%s modifier=0x%016"
                                   G_GINT64_MODIFIER "x",
                                   output->output_id,
                                   output->width,
                                   output->height,
                                   prepare_status,
                                   output_dmabuf_path_name(output->dmabuf_path),
                                   (guint64)request.required_modifier);
            return prepare_status;
        }
        if (prepare_status != VIVID_PRODUCER_RENDERER_DMABUF_PREPARE_UNSUPPORTED) {
            vivid_set_buffer_error(error,
                                   "renderer-owned DMA-BUF preparation failed for output=%u "
                                   "size=%ux%u status=%u path=%s modifier=0x%016"
                                   G_GINT64_MODIFIER "x",
                                   output->output_id,
                                   output->width,
                                   output->height,
                                   prepare_status,
                                   output_dmabuf_path_name(output->dmabuf_path),
                                   (guint64)request.required_modifier);
            return VIVID_PRODUCER_RENDERER_DMABUF_PREPARE_UNSUPPORTED;
        }

        const gboolean inserted =
            request.n_allowed_fourccs > 0 &&
            output_blacklist_producer_modifier(output,
                                               request.allowed_fourccs[0],
                                               request.required_modifier,
                                               request.required_plane_count);
        g_message("VividProducer: renderer BIND_FAILED output=%u path=%s "
                  "fourcc=0x%08x modifier=0x%016" G_GINT64_MODIFIER
                  "x planes=%u inserted-blacklist=%s retry=%u",
                  output->output_id,
                  output_dmabuf_path_name(output->dmabuf_path),
                  request.n_allowed_fourccs > 0 ? request.allowed_fourccs[0] : 0,
                  (guint64)request.required_modifier,
                  request.required_plane_count,
                  inserted ? "true" : "false",
                  retry);
        if (!inserted)
            break;
    }

    if (set.n_buffers == 0) {
        vivid_set_buffer_error(error,
                               "renderer-owned DMA-BUF preparation has no usable scheme for output=%u "
                               "after %u producer-side blacklist entries",
                               output->output_id,
                               output->n_producer_blacklist);
        return VIVID_PRODUCER_RENDERER_DMABUF_PREPARE_UNSUPPORTED;
    }

    output->memory_kind = OUTPUT_MEMORY_RENDERER_DMABUF;
    output->fourcc = set.fourcc;
    output->modifier = set.modifier;
    output->premultiplied = set.premultiplied;
    output->n_buffers = MIN(set.n_buffers, (guint32)G_N_ELEMENTS(output->buffers));
    /* A retained image needs a distinct writable successor. */
    if (output->n_buffers < 2)
        output->relay_mode = VIVID_DMABUF_RELAY_MODE_SHADOW_COPY;

    for (guint buffer = 0; buffer < output->n_buffers; buffer++) {
        OutputBuffer* dst = &output->buffers[buffer];
        const VividProducerRendererBuffer* src = &set.buffers[buffer];
        dst->index = src->index;
        dst->size = src->size;
        dst->n_planes = MIN(src->n_planes, (guint32)VIVID_DISPLAY_DMABUF_MAX_PLANES);
        for (guint plane = 0; plane < dst->n_planes; plane++) {
            dst->plane_fds[plane] = src->planes[plane].fd;
            dst->plane_strides[plane] = src->planes[plane].stride;
            dst->plane_offsets[plane] = src->planes[plane].offset;
            set.buffers[buffer].planes[plane].fd = -1;
        }
    }

    vivid_producer_renderer_buffer_set_clear(&set);
    if (output->n_buffers == 0) {
        vivid_set_buffer_error(error,
                               "renderer-owned DMA-BUF preparation returned zero buffers for output=%u",
                               output->output_id);
        return VIVID_PRODUCER_RENDERER_DMABUF_PREPARE_UNSUPPORTED;
    }

    if (!vivid_transition_prepare(output, &producer->config,
                                   route_schedule_worker_progress, route_present_transition)) {
        vivid_set_buffer_error(error, "wallpaper transition buffers are being prepared");
        return VIVID_PRODUCER_RENDERER_DMABUF_PREPARE_NOT_READY;
    }
    output->transition_bound = vivid_transition_pool(output) != NULL;
    return VIVID_PRODUCER_RENDERER_DMABUF_PREPARE_OK;
}

static gboolean
output_prepare_gbm_buffer(Producer* producer, Output* output, GError** error)
{
    VividGpuDevice resolved_gpu;
    if (!vivid_producer_renderer_resolved_gpu(output_renderer(output), &resolved_gpu)) {
        g_warning("VividProducer: refusing GBM diagnostic output because "
                  "render-device='%s' did not resolve to a Vulkan render node",
                  producer->config.render_device ? producer->config.render_device : "auto");
        vivid_set_buffer_error(error,
                               "render-device '%s' did not resolve to a Vulkan render node",
                               producer->config.render_device ? producer->config.render_device : "auto");
        return FALSE;
    }

    /*
     * The GBM path is only a local diagnostic renderer. It is allowed to export
     * DMA-BUFs when its allocator already belongs to the same DRM render node
     * as the resolved producer GPU, but it must not become a silent cross-GPU
     * fallback after the user selects a different card.
     */
    if (!resolved_gpu.render_node[0] ||
        g_strcmp0(producer->render_node_path, resolved_gpu.render_node) != 0) {
        g_warning("VividProducer: refusing GBM diagnostic output on %s because "
                  "render-device='%s' resolved to %s (%s)",
                  producer->render_node_path ? producer->render_node_path : "(none)",
                  producer->config.render_device ? producer->config.render_device : "auto",
                  resolved_gpu.render_node,
                  resolved_gpu.name);
        vivid_set_buffer_error(error,
                               "GBM diagnostic allocator is on %s but render-device '%s' "
                               "resolved to %s (%s)",
                               producer->render_node_path ? producer->render_node_path : "(none)",
                               producer->config.render_device ? producer->config.render_device : "auto",
                               resolved_gpu.render_node,
                               resolved_gpu.name);
        return FALSE;
    }

    if (!output_negotiate_linear_dmabuf(output,
                                        producer,
                                        TRUE,
                                        DRM_FORMAT_XRGB8888,
                                        FALSE,
                                        NULL,
                                        error)) {
        return FALSE;
    }

    if (!producer->gbm_device) {
        producer->gbm_device = gbm_create_device(producer->render_fd);
        if (!producer->gbm_device) {
            vivid_set_buffer_error(error, "cannot create GBM diagnostic allocator on %s",
                                   producer->render_node_path);
            return FALSE;
        }
    }

    output->bo = create_output_bo(producer, output->width, output->height, error);
    if (!output->bo)
        return FALSE;

    output->stride = gbm_bo_get_stride(output->bo);
    if (output->stride < output->width * 4u) {
        g_warning("VividProducer: GBM BO stride=%u is too small for output=%u size=%ux%u",
                  output->stride,
                  output->output_id,
                  output->width,
                  output->height);
        vivid_set_buffer_error(error,
                               "GBM BO stride=%u is too small for output=%u size=%ux%u",
                               output->stride,
                               output->output_id,
                               output->width,
                               output->height);
        return FALSE;
    }

    OutputBuffer* buffer = &output->buffers[0];
    buffer->index = 0;
    buffer->size = (gsize)output->stride * output->height;
    output->fourcc = DRM_FORMAT_XRGB8888;
    output->modifier = gbm_bo_get_modifier(output->bo);
    output->premultiplied = FALSE;
    output->memory_kind = OUTPUT_MEMORY_GBM;

    const gint plane_count = gbm_bo_get_plane_count(output->bo);
    buffer->n_planes = plane_count > 0 ? (guint32)plane_count : 1u;
    if (buffer->n_planes == 0 || buffer->n_planes > VIVID_DISPLAY_DMABUF_MAX_PLANES) {
        g_warning("VividProducer: unsupported GBM plane count=%u for output=%u",
                  buffer->n_planes,
                  output->output_id);
        vivid_set_buffer_error(error,
                               "unsupported GBM plane count=%u for output=%u",
                               buffer->n_planes,
                               output->output_id);
        return FALSE;
    }

    for (guint i = 0; i < buffer->n_planes; i++) {
        buffer->plane_fds[i] = buffer->n_planes == 1
            ? gbm_bo_get_fd(output->bo)
            : gbm_bo_get_fd_for_plane(output->bo, (int)i);
        if (buffer->plane_fds[i] < 0) {
            g_warning("VividProducer: failed to export DMA-BUF fd for output=%u plane=%u: %s",
                      output->output_id,
                      i,
                      g_strerror(errno));
            vivid_set_buffer_error(error,
                                   "failed to export DMA-BUF fd for output=%u plane=%u: %s",
                                   output->output_id,
                                   i,
                                   g_strerror(errno));
            return FALSE;
        }

        buffer->plane_strides[i] = buffer->n_planes == 1
            ? gbm_bo_get_stride(output->bo)
            : gbm_bo_get_stride_for_plane(output->bo, (int)i);
        buffer->plane_offsets[i] = buffer->n_planes == 1
            ? 0u
            : gbm_bo_get_offset(output->bo, (int)i);
    }

    output->n_buffers = 1;
    return fill_output_buffer(output, error);
}

static gboolean
output_validate_consumer_caps(Output* output, GError** error)
{
    const VividConsumerDmaBufCaps* caps = output && output->client
        ? output->client->dmabuf_caps
        : NULL;
    if (!caps)
        return TRUE;

    if (!vivid_dmabuf_peer_caps_accepts_extent(&caps->peer_caps,
                                               output->width,
                                               output->height)) {
        /*
         * extentMax is a hard import limit from the consumer. Rejecting before
         * bind avoids exporting a buffer pool the display backend already told
         * us it cannot create textures/images for, which is especially
         * important for cross-GPU CompatLinear paths where retries are costly.
         */
        vivid_set_buffer_error(error,
                               "consumer backend=%s extentMax=%ux%u cannot import output buffer=%ux%u",
                               caps->backend && *caps->backend ? caps->backend : "(unknown)",
                               caps->peer_caps.extent_max_w,
                               caps->peer_caps.extent_max_h,
                               output->width,
                               output->height);
        return FALSE;
    }

    if (!vivid_consumer_dmabuf_caps_supports_fourcc(caps, output->fourcc)) {
        vivid_set_buffer_error(error,
                               "consumer backend=%s does not advertise fourcc=0x%08x",
                               caps->backend && *caps->backend ? caps->backend : "(unknown)",
                               output->fourcc);
        return FALSE;
    }

    if (output->dmabuf_path == OUTPUT_DMABUF_PATH_COMPAT_LINEAR &&
        !output->consumer_same_render_node) {
        /*
         * Waywallen's cross-device CompatLinear path is a topology decision,
         * not a normal modifier intersection. The picker only requires a shared
         * fourcc and tells the allocation side to produce LINEAR/GPU_LINEAR
         * memory. Keep the same boundary here: verify our exported pool is
         * actually linear, then let the consumer relay import it instead of
         * rejecting early because LINEAR was not explicitly listed in the
         * modifier caps. Same-device LINEAR fallback still goes through the
         * strict modifier check below because it came from a real intersection.
         */
        if (!vivid_dmabuf_modifier_is_linear(output->modifier)) {
            vivid_set_buffer_error(error,
                                   "compat-linear output=%u produced non-linear modifier=0x%016"
                                   G_GINT64_MODIFIER "x",
                                   output->output_id,
                                   (guint64)output->modifier);
            return FALSE;
        }
        return TRUE;
    }

    if (!vivid_consumer_dmabuf_caps_supports_modifier(caps, output->fourcc, output->modifier)) {
        vivid_set_buffer_error(error,
                               "consumer backend=%s does not advertise fourcc=0x%08x modifier=0x%016"
                               G_GINT64_MODIFIER "x",
                               caps->backend && *caps->backend ? caps->backend : "(unknown)",
                               output->fourcc,
                               (guint64)output->modifier);
        return FALSE;
    }

    return TRUE;
}

static gboolean
output_rebuild_buffers(Producer* producer,
                       Output*   output,
                       gboolean  advance_generation,
                       OutputRebindPrepareState* prepare_state,
                       GError**  error)
{
    if (prepare_state)
        *prepare_state = OUTPUT_REBIND_PREPARE_FAILED;

    output_release_buffers(output);

    /*
     * Real renderers own their DMA-BUF buffer set and only send buffer indices
     * through FRAME_READY. The producer-owned GBM path is strictly diagnostic;
     * scene/video/web must not silently fall back to CPU-written GBM, because
     * that hides the renderer export failure and reintroduces the slow path.
     */
    gboolean ok = FALSE;
    if (vivid_producer_renderer_prefers_dmabuf_buffers(output_renderer(output))) {
        GError* renderer_error = NULL;
        const VividProducerRendererDmaBufPrepareStatus renderer_status =
            output_prepare_renderer_buffers(producer, output, &renderer_error);
        ok = renderer_status == VIVID_PRODUCER_RENDERER_DMABUF_PREPARE_OK;
        if (prepare_state &&
            renderer_status == VIVID_PRODUCER_RENDERER_DMABUF_PREPARE_NOT_READY)
            *prepare_state = OUTPUT_REBIND_PREPARE_NOT_READY;
        if (renderer_status == VIVID_PRODUCER_RENDERER_DMABUF_PREPARE_NOT_READY) {
            /*
             * Worker lifecycle changes and buffer negotiation complete
             * asynchronously. The caller already reports a pending output;
             * preserve the waiting reason without turning a normal retry into
             * an allocation-failure warning or wrapping it as a failed DMA-BUF.
             */
            g_propagate_error(error, g_steal_pointer(&renderer_error));
        } else if (!ok) {
            g_warning("VividProducer: renderer DMA-BUF preparation failed for output=%u: %s",
                      output->output_id,
                      renderer_error ? renderer_error->message : "unknown renderer error");
            vivid_set_buffer_error(error,
                                   "renderer DMA-BUF failed (%s)",
                                   renderer_error ? renderer_error->message : "unknown renderer error");
            g_clear_error(&renderer_error);
        }
    } else {
        ok = output_prepare_gbm_buffer(producer, output, error);
    }

    if (!ok) {
        output_release_buffers(output);
        return FALSE;
    }
    if (!output_validate_consumer_caps(output, error)) {
        output_release_buffers(output);
        return FALSE;
    }

    if (advance_generation)
        output->generation++;
    if (prepare_state)
        *prepare_state = OUTPUT_REBIND_PREPARE_READY;
    return TRUE;
}

static Output*
output_new(Client*   client,
           guint32   consumer_output_id,
           guint32   monitor_index,
           gint32    display_x,
           gint32    display_y,
           guint32   logical_width,
           guint32   logical_height,
           guint32   width,
           guint32   height,
           gdouble   scale,
           guint32   refresh_rate_mhz,
           const gchar* desktop,
           const gchar* display_key,
           const gchar* display_name)
{
    Producer* producer = client->producer;
    Output* output = g_new0(Output, 1);
    output_init_plane_fds(output);

    output->client = client;
    output->consumer_output_id = consumer_output_id;
    output->monitor_index = monitor_index;
    output->output_id = producer->next_output_id++;
    output->display_x = display_x;
    output->display_y = display_y;
    output->logical_width = CLAMP(logical_width, 1u, OUTPUT_MAX_DIMENSION);
    output->logical_height = CLAMP(logical_height, 1u, OUTPUT_MAX_DIMENSION);
    output->target_width = CLAMP(width, 1u, OUTPUT_MAX_DIMENSION);
    output->target_height = CLAMP(height, 1u, OUTPUT_MAX_DIMENSION);
    output->width = output->target_width;
    output->height = output->target_height;
    output->scale = MAX(1.0, scale);
    output->refresh_rate_mhz = refresh_rate_mhz;
    output->desktop = g_strdup(desktop ? desktop : "");
    output->display_key = g_strdup(display_key ? display_key : "");
    output->display_name = g_strdup(display_name ? display_name : "");
    output->layout.display = (VividRenderSize) { output->target_width, output->target_height };
    output->layout.source = (VividRenderRect) { 0, 0, output->width, output->height };
    output->layout.destination = output->layout.source;
    output->generation = 1;
    output->sequence = 0;
    return output;
}

static void
output_free(Output* output)
{
    if (!output)
        return;
    vivid_route_detach(output);
    output_release_buffers(output);
    vivid_frame_queue_forget_output(output->client->producer->frame_queue, output->output_id);
    vivid_playlist_forget_display(output->client->producer->playlist, output->display_key);
    g_free(output->desktop);
    g_free(output->display_key);
    g_free(output->reported_display_key);
    g_free(output->display_name);
    g_free(output);
}

static Output*
producer_find_output_by_id(Producer* producer, guint32 output_id)
{
    if (!producer || output_id == 0)
        return NULL;

    for (guint client_index = 0; client_index < producer->clients->len; client_index++) {
        Client* client = g_ptr_array_index(producer->clients, client_index);
        for (guint output_index = 0; client && output_index < client->outputs->len; output_index++) {
            Output* output = g_ptr_array_index(client->outputs, output_index);
            if (output && output->output_id == output_id)
                return output;
        }
    }

    return NULL;
}

static void
producer_set_renderer_rebind_barrier(Producer* producer, const Output* output)
{
    if (!producer || !output)
        return;

    producer->renderer_rebind_barrier_output_id = output->output_id;
}

static void
producer_resume_outputs_blocked_by_rebind_barrier(Producer* producer,
                                                  guint32   cleared_output_id)
{
    if (!producer || !producer->routes)
        return;

    /*
     * The process-wide Vulkan initialization barrier can suppress a worker edge
     * from another independent route. For example, route B may publish FORMAT_CAPS
     * while route A still owns the barrier; route B's one-shot progress source then
     * observes the barrier, performs no negotiation, and goes idle. Clearing route
     * A's barrier must therefore create a fresh edge for every still-pending route.
     * Scheduling an idle instead of re-entering the rebind transaction keeps the
     * current output's BIND/UNBIND commit atomic and preserves route-local ordering.
     */
    for (guint route_index = 0; route_index < producer->routes->len; route_index++) {
        RenderRoute* route = g_ptr_array_index(producer->routes, route_index);
        gboolean route_needs_progress = FALSE;
        if (!route)
            continue;

        const guint64 renderer_generation =
            vivid_producer_renderer_generation(route->renderer);
        for (guint i = 0; i < route->outputs->len; i++) {
            Output* pending_output = g_ptr_array_index(route->outputs, i);
            if (!pending_output->active ||
                pending_output->output_id == cleared_output_id) {
                continue;
            }
            if (!pending_output->needs_renderer_rebind &&
                pending_output->renderer_generation == renderer_generation) {
                continue;
            }

            pending_output->next_renderer_retry_time_usec = 0;
            route_needs_progress = TRUE;
        }

        if (route_needs_progress)
            route_schedule_worker_progress(route);
    }
}

static void
producer_clear_renderer_rebind_barrier(Producer* producer, const Output* output)
{
    if (!producer)
        return;

    if (!output) {
        producer->renderer_rebind_barrier_output_id = 0;
        return;
    }
    if (producer->renderer_rebind_barrier_output_id != output->output_id)
        return;

    producer->renderer_rebind_barrier_output_id = 0;
    producer_resume_outputs_blocked_by_rebind_barrier(producer,
                                                      output->output_id);
}

static gboolean
producer_renderer_rebind_barrier_blocks(Producer* producer, const Output* output)
{
    if (!producer || producer->renderer_rebind_barrier_output_id == 0)
        return FALSE;

    Output* barrier =
        producer_find_output_by_id(producer, producer->renderer_rebind_barrier_output_id);
    if (!barrier || !barrier->needs_renderer_rebind) {
        producer->renderer_rebind_barrier_output_id = 0;
        return FALSE;
    }
    if (barrier == output)
        return FALSE;

    /*
     * Vulkan ICD scanning is process-wide but wallpaper-scene-renderer starts
     * its Vulkan device on a private looper thread. When one output has already
     * asked a renderer to initialize and reported NOT_READY, do not let later
     * outputs probe their own Vulkan caps in parallel. The barrier makes the
     * frame tick retry the waiting output first; once it binds or fails with a
     * non-transient error, other outputs can continue their normal rebind path.
     */
    return TRUE;
}

static guint
producer_registered_output_count(Producer* producer)
{
    guint count = 0;
    for (guint client_index = 0; producer && client_index < producer->clients->len; client_index++) {
        Client* client = g_ptr_array_index(producer->clients, client_index);
        count += client ? client->outputs->len : 0;
    }
    return count;
}

static guint
producer_declared_output_count(Producer* producer)
{
    guint count = 0;
    for (guint client_index = 0; producer && client_index < producer->clients->len; client_index++) {
        Client* client = g_ptr_array_index(producer->clients, client_index);
        if (client && client->declared_output_count > 0)
            count += client->declared_output_count;
    }
    return count;
}

static gboolean
producer_clone_route_waiting_for_primary(Producer* producer)
{
    if (!producer || !producer_uses_clone_routes(producer))
        return FALSE;

    const gchar* primary_key = producer->config.primary_display_key;
    if (!primary_key || !*primary_key ||
        producer_output_for_display_key(producer, primary_key) != NULL) {
        return FALSE;
    }

    const guint registered = producer_registered_output_count(producer);
    const guint declared = producer_declared_output_count(producer);
    if (declared == 0)
        return registered == 0;

    /*
     * A stored primary display key is a persistent routing preference. Wait for
     * it only while the active consumer has not yet registered every declared
     * output. Once all declared outputs are present and the key is still
     * missing, clone mode falls back to the lowest output_id instead of
     * leaving the renderer unconfigured forever.
     */
    return registered < declared;
}

static Output*
producer_primary_output(Producer* producer)
{
    if (!producer)
        return NULL;

    const gchar* primary_key = producer->config.primary_display_key;
    if (primary_key && *primary_key) {
        Output* primary = producer_output_for_display_key(producer, primary_key);
        if (primary)
            return primary;
    }

    return producer_first_output_by_id(producer);
}

static void
output_select_route(Output* output, RenderRoute* route)
{
    output->active = route != NULL;
    if (output->route == route)
        return;

    g_clear_pointer(&output->published_frame, vivid_frame_delivery_unref);
    if (route)
        vivid_route_attach(route, output);
    else
        vivid_route_detach(output);
    output->needs_renderer_rebind = output->active;
    output->needs_renderer_first_frame = FALSE;
    output->next_renderer_retry_time_usec = 0;
}

static void
route_apply_layout(RenderRoute* route, const Output* reference)
{
    route->width = reference->target_width;
    route->height = reference->target_height;
    route->scale = reference->scale;
    const gboolean resized = vivid_producer_renderer_set_target_extent(
        route->renderer, route->width, route->height, route->scale);

    /* A new route or extent changes buffer ownership. Rotation, cropping and
     * placement only affect SET_CONFIG and can reuse the current pool. */
    for (guint i = 0; i < route->outputs->len; i++) {
        Output* output = g_ptr_array_index(route->outputs, i);
        const gboolean layout_changed = output_apply_layout(output, route);
        if (resized) {
            output->needs_renderer_rebind = TRUE;
            output->next_renderer_retry_time_usec = 0;
        } else if (layout_changed && !output->needs_renderer_rebind) {
            /* A new pool sends its own SET_CONFIG after BIND_BUFFERS. */
            output_resync_config(output);
        }
    }
}

static void
producer_relayout_outputs(Producer* producer)
{
    const gboolean clone = producer_uses_clone_routes(producer);
    /* Wait for the selected primary before creating a worker. Some web
     * wallpapers cache the initial viewport when the page loads. */
    if (clone && producer_clone_route_waiting_for_primary(producer)) {
        g_debug("VividProducer: clone route waiting for primary-display-key=%s "
                "registered-outputs=%u declared-outputs=%u",
                producer->config.primary_display_key,
                producer_registered_output_count(producer),
                producer_declared_output_count(producer));
        return;
    }

    Output* primary = clone ? producer_primary_output(producer) : NULL;
    RenderRoute* shared = primary && producer_output_has_wallpaper(producer, primary)
        ? producer_get_or_create_clone_route(producer)
        : NULL;
    for (guint i = 0; i < producer->clients->len; i++) {
        Client* client = g_ptr_array_index(producer->clients, i);
        for (guint j = 0; j < client->outputs->len; j++) {
            Output* output = g_ptr_array_index(client->outputs, j);
            RenderRoute* route = shared;
            if (!clone && producer_output_has_wallpaper(producer, output))
                route = producer_independent_route_for_output(producer, output);
            output_select_route(output, route);
        }
    }

    /* Set the extent once per worker. Multiple clients can subscribe to the
     * same connector, each with its own destination rectangle. */
    for (guint i = 0; i < producer->routes->len; i++) {
        RenderRoute* route = g_ptr_array_index(producer->routes, i);
        if (route->outputs->len == 0)
            continue;
        const Output* reference = route->clone_route
            ? primary
            : g_ptr_array_index(route->outputs, 0);
        route_apply_layout(route, reference);
    }
    producer_prune_unused_routes(producer);
    producer_sync_route_frame_sources(producer);
}

static const gchar*
output_fourcc_format_name(guint32 fourcc)
{
    switch (fourcc) {
    case DRM_FORMAT_XRGB8888:
        return "xrgb8888";
    case DRM_FORMAT_ARGB8888:
        return "argb8888";
    case DRM_FORMAT_XBGR8888:
        return "xbgr8888";
    case DRM_FORMAT_ABGR8888:
        return "abgr8888";
    default:
        return "unknown";
    }
}

static gchar*
build_bind_buffers_json(Producer* producer, const Output* output)
{
    const VividConsumerDmaBufCaps* caps = output->client ? output->client->dmabuf_caps : NULL;
    g_autoptr(JsonBuilder) builder = json_builder_new();

    json_builder_begin_object(builder);
    json_builder_set_member_name(builder, VIVID_JSON_BIND_BUFFERS_OUTPUT_ID);
    json_builder_add_int_value(builder, output->output_id);
    json_builder_set_member_name(builder, VIVID_JSON_BIND_BUFFERS_GENERATION);
    json_builder_add_int_value(builder, (gint64)output->generation);
    json_builder_set_member_name(builder, VIVID_JSON_BIND_BUFFERS_MEMORY_TYPE);
    json_builder_add_string_value(builder, "dmabuf");
    json_builder_set_member_name(builder, VIVID_JSON_BIND_BUFFERS_FORMAT);
    json_builder_add_string_value(builder, output_fourcc_format_name(output->fourcc));
    json_builder_set_member_name(builder, VIVID_JSON_BIND_BUFFERS_WIDTH);
    json_builder_add_int_value(builder, output->width);
    json_builder_set_member_name(builder, VIVID_JSON_BIND_BUFFERS_HEIGHT);
    json_builder_add_int_value(builder, output->height);
    json_builder_set_member_name(builder, VIVID_JSON_BIND_BUFFERS_LOGICAL_WIDTH);
    json_builder_add_int_value(builder, output->logical_width);
    json_builder_set_member_name(builder, VIVID_JSON_BIND_BUFFERS_LOGICAL_HEIGHT);
    json_builder_add_int_value(builder, output->logical_height);
    json_builder_set_member_name(builder, VIVID_JSON_BIND_BUFFERS_SCALE);
    json_builder_add_double_value(builder, output->scale);
    json_builder_set_member_name(builder, VIVID_JSON_BIND_BUFFERS_REFRESH_RATE_MHZ);
    json_builder_add_int_value(builder, output->refresh_rate_mhz);
    json_builder_set_member_name(builder, VIVID_JSON_BIND_BUFFERS_FOURCC);
    json_builder_add_int_value(builder, output->fourcc);
    json_builder_set_member_name(builder, VIVID_JSON_BIND_BUFFERS_MODIFIER);
    g_autofree gchar* modifier_text = g_strdup_printf("%" G_GUINT64_FORMAT,
                                                      output->modifier);
    json_builder_add_string_value(builder, modifier_text);
    json_builder_set_member_name(builder, VIVID_JSON_BIND_BUFFERS_PLANES_PER_BUFFER);
    json_builder_add_int_value(builder,
                               output->n_buffers > 0 ? output->buffers[0].n_planes : 0);
    json_builder_set_member_name(builder, VIVID_JSON_BIND_BUFFERS_PREMULTIPLIED);
    json_builder_add_boolean_value(builder, output->premultiplied);
    json_builder_set_member_name(builder, VIVID_JSON_BIND_BUFFERS_SYNC_MODE);
    json_builder_add_string_value(builder, output_sync_mode(output->sync));

    /* The syncobj FD carries the shared object. Its handle is imported on
     * the DRM file the consumer probed, which may be on a different GPU or
     * in a different mount namespace. Only legacy peers without a node need
     * the daemon's path. Reply tokens require no DRM file at all. */
    const gchar* release_node = NULL;
    if (output->sync.release == VIVID_DMABUF_SYNC_CAP_SYNCOBJ_BINARY)
        release_node = caps && caps->render_node && *caps->render_node
            ? caps->render_node : producer->render_node_path;
    json_builder_set_member_name(builder, VIVID_JSON_BIND_BUFFERS_RENDER_NODE);
    json_builder_add_string_value(builder, release_node ? release_node : "");

    /*
     * GPU metadata is part of the DMA-BUF semantic contract. Fields are omitted
     * when the render device cannot be resolved; consumers must treat absence as
     * "not parsed" rather than a hard requirement.
     */
    VividGpuDevice resolved_gpu;
    if (vivid_producer_renderer_resolved_gpu(output_renderer(output), &resolved_gpu)) {
        g_autofree gchar* producer_uuid = gpu_uuid_to_hex(resolved_gpu.uuid);
        g_autofree gchar* producer_driver_uuid =
            gpu_uuid_to_hex(resolved_gpu.driver_uuid);
        json_builder_set_member_name(builder, VIVID_JSON_BIND_BUFFERS_PRODUCER_RENDER_NODE);
        json_builder_add_string_value(builder, resolved_gpu.render_node);
        json_builder_set_member_name(builder, VIVID_JSON_BIND_BUFFERS_PRODUCER_VENDOR);
        json_builder_add_string_value(builder,
                                      vivid_gpu_vendor_name(resolved_gpu.vendor_id));
        json_builder_set_member_name(builder, VIVID_JSON_BIND_BUFFERS_PRODUCER_PCI_ADDRESS);
        json_builder_add_string_value(builder, resolved_gpu.pci_address);
        json_builder_set_member_name(builder, VIVID_JSON_BIND_BUFFERS_PRODUCER_DEVICE_UUID);
        json_builder_add_string_value(builder, producer_uuid);
        json_builder_set_member_name(builder, VIVID_JSON_BIND_BUFFERS_PRODUCER_DRIVER_UUID);
        json_builder_add_string_value(builder, producer_driver_uuid);
        json_builder_set_member_name(builder, VIVID_JSON_BIND_BUFFERS_PRODUCER_DRM_RENDER_MAJOR);
        json_builder_add_int_value(builder, resolved_gpu.drm_render_major);
        json_builder_set_member_name(builder, VIVID_JSON_BIND_BUFFERS_PRODUCER_DRM_RENDER_MINOR);
        json_builder_add_int_value(builder, resolved_gpu.drm_render_minor);
    }

    if (caps) {
        json_builder_set_member_name(builder, VIVID_JSON_BIND_BUFFERS_CONSUMER_BACKEND);
        json_builder_add_string_value(builder,
                                      caps->backend && *caps->backend
                                          ? caps->backend
                                          : "unknown");
        json_builder_set_member_name(builder, VIVID_JSON_BIND_BUFFERS_CONSUMER_RENDER_NODE);
        json_builder_add_string_value(builder,
                                      caps->render_node && *caps->render_node
                                          ? caps->render_node
                                          : "");
        json_builder_set_member_name(builder, VIVID_JSON_BIND_BUFFERS_CONSUMER_DEVICE_UUID);
        json_builder_add_string_value(builder,
                                      caps->device_uuid && *caps->device_uuid
                                          ? caps->device_uuid
                                          : "");
        json_builder_set_member_name(builder, VIVID_JSON_BIND_BUFFERS_CONSUMER_DRIVER_UUID);
        json_builder_add_string_value(builder,
                                      caps->driver_uuid && *caps->driver_uuid
                                          ? caps->driver_uuid
                                          : "");
        json_builder_set_member_name(builder, VIVID_JSON_BIND_BUFFERS_CONSUMER_DRM_RENDER_MAJOR);
        json_builder_add_int_value(builder, caps->peer_caps.identity.drm_render_major);
        json_builder_set_member_name(builder, VIVID_JSON_BIND_BUFFERS_CONSUMER_DRM_RENDER_MINOR);
        json_builder_add_int_value(builder, caps->peer_caps.identity.drm_render_minor);
        json_builder_set_member_name(builder, VIVID_JSON_BIND_BUFFERS_NEGOTIATED_PATH);
        json_builder_add_string_value(builder, output_dmabuf_path_name(output->dmabuf_path));
        json_builder_set_member_name(builder, VIVID_JSON_BIND_BUFFERS_PRESENTATION_PATH);
        json_builder_add_string_value(builder, vivid_dmabuf_relay_mode_name(output->relay_mode));
        json_builder_set_member_name(builder, VIVID_JSON_BIND_BUFFERS_MEMORY_HINT);
        json_builder_add_string_value(builder,
                                      dmabuf_memory_preference_name(output->memory_preference));
        json_builder_set_member_name(builder, VIVID_JSON_BIND_BUFFERS_MEMORY_SOURCE);
        json_builder_add_string_value(builder, output_memory_source_name(output));
        json_builder_set_member_name(builder, VIVID_JSON_BIND_BUFFERS_CONSUMER_IDENTITY_MODE);
        json_builder_add_string_value(builder,
                                      caps->identity_mode && *caps->identity_mode
                                          ? caps->identity_mode
                                          : "unknown");
    }

    json_builder_set_member_name(builder, VIVID_JSON_BIND_BUFFERS_BUFFERS);
    json_builder_begin_array(builder);
    guint fd_index = 0;
    for (guint buffer_index = 0; buffer_index < output->n_buffers; buffer_index++) {
        const OutputBuffer* buffer = &output->buffers[buffer_index];
        json_builder_begin_object(builder);
        json_builder_set_member_name(builder, VIVID_JSON_BIND_BUFFERS_BUFFER_INDEX);
        json_builder_add_int_value(builder, buffer->index);
        json_builder_set_member_name(builder, VIVID_JSON_BIND_BUFFERS_BUFFER_SIZE);
        json_builder_add_int_value(builder, (gint64)buffer->size);
        json_builder_set_member_name(builder, VIVID_JSON_BIND_BUFFERS_BUFFER_PLANES);
        json_builder_begin_array(builder);
        for (guint plane = 0; plane < buffer->n_planes; plane++) {
            json_builder_begin_object(builder);
            json_builder_set_member_name(builder, VIVID_JSON_BIND_BUFFERS_PLANE_FD_INDEX);
            json_builder_add_int_value(builder, fd_index++);
            json_builder_set_member_name(builder, VIVID_JSON_BIND_BUFFERS_PLANE_STRIDE);
            json_builder_add_int_value(builder, buffer->plane_strides[plane]);
            json_builder_set_member_name(builder, VIVID_JSON_BIND_BUFFERS_PLANE_OFFSET);
            json_builder_add_int_value(builder, buffer->plane_offsets[plane]);
            json_builder_end_object(builder);
        }
        json_builder_end_array(builder);
        json_builder_end_object(builder);
    }
    json_builder_end_array(builder);
    json_builder_end_object(builder);

    g_autoptr(JsonNode) root = json_builder_get_root(builder);
    return json_to_string(root, FALSE);
}

static gboolean
send_bind_buffers(Client* client, const Output* output)
{
    if (output->n_buffers == 0)
        return FALSE;

    VividGpuDevice resolved_gpu;
    if (!vivid_producer_renderer_resolved_gpu(output_renderer(output), &resolved_gpu)) {
        g_warning("VividProducer: refusing to send BIND_BUFFERS for output=%u "
                  "because render-device='%s' has no resolved GPU render-node=(unresolved) "
                  "vendor=unknown device=(unknown)",
                  output->output_id,
                  client->producer->config.render_device
                      ? client->producer->config.render_device
                      : "auto");
        return FALSE;
    }

    g_autofree gchar* json = build_bind_buffers_json(client->producer, output);
    const guint8* body = (const guint8*)json;
    gint fds[VIVID_DISPLAY_CODEC_MAX_FDS_PER_MESSAGE] = {0};
    guint n_fds = 0;

    for (guint buffer = 0; buffer < output->n_buffers; buffer++) {
        for (guint plane = 0; plane < output->buffers[buffer].n_planes; plane++) {
            if (n_fds >= G_N_ELEMENTS(fds)) {
                g_warning("VividProducer: too many DMA-BUF fds for output=%u",
                          output->output_id);
                return FALSE;
            }
            fds[n_fds++] = output->buffers[buffer].plane_fds[plane];
        }
    }

    /*
     * The descriptor is sent once when the buffer generation is bound. The
     * producer keeps its own fds open and later FRAME_READY messages only
     * select a buffer index. No pixel data is copied through the socket.
     */
    const gboolean sent = client_send_frame(client,
                                             VIVID_DISPLAY_EVT_BIND_BUFFERS,
                                             body,
                                             strlen(json),
                                             fds,
                                             n_fds);
    return sent;
}

static gchar*
build_set_config_json(Producer* producer, const Output* output)
{
    const VividRenderRect source = output->layout.source;
    const VividRenderRect dest = output->layout.destination;
    gfloat clear_rgba[4] = { 0, 0, 0, 1 };
    vivid_producer_renderer_get_clear_rgba(output_renderer(output), clear_rgba);
    g_autoptr(JsonBuilder) builder = json_builder_new();
    const guint64 config_generation = producer_next_config_generation(producer);

    json_builder_begin_object(builder);
    json_builder_set_member_name(builder, VIVID_JSON_SET_CONFIG_OUTPUT_ID);
    json_builder_add_int_value(builder, output->output_id);
    json_builder_set_member_name(builder, VIVID_JSON_SET_CONFIG_GENERATION);
    json_builder_add_int_value(builder, (gint64)output->generation);
    json_builder_set_member_name(builder, VIVID_JSON_SET_CONFIG_CONFIG_GENERATION);
    json_builder_add_int_value(builder, (gint64)config_generation);
    json_builder_set_member_name(builder, VIVID_JSON_SET_CONFIG_ACTIVE);
    json_builder_add_boolean_value(builder, output->active);
    json_builder_set_member_name(builder, VIVID_JSON_SET_CONFIG_SOURCE);
    json_builder_begin_object(builder);
    json_builder_set_member_name(builder, VIVID_JSON_RECT_X);
    json_builder_add_double_value(builder, source.x);
    json_builder_set_member_name(builder, VIVID_JSON_RECT_Y);
    json_builder_add_double_value(builder, source.y);
    json_builder_set_member_name(builder, VIVID_JSON_RECT_WIDTH);
    json_builder_add_double_value(builder, source.width);
    json_builder_set_member_name(builder, VIVID_JSON_RECT_HEIGHT);
    json_builder_add_double_value(builder, source.height);
    json_builder_end_object(builder);
    json_builder_set_member_name(builder, VIVID_JSON_SET_CONFIG_DESTINATION);
    json_builder_begin_object(builder);
    json_builder_set_member_name(builder, VIVID_JSON_RECT_X);
    json_builder_add_double_value(builder, dest.x);
    json_builder_set_member_name(builder, VIVID_JSON_RECT_Y);
    json_builder_add_double_value(builder, dest.y);
    json_builder_set_member_name(builder, VIVID_JSON_RECT_WIDTH);
    json_builder_add_double_value(builder, dest.width);
    json_builder_set_member_name(builder, VIVID_JSON_RECT_HEIGHT);
    json_builder_add_double_value(builder, dest.height);
    json_builder_end_object(builder);
    json_builder_set_member_name(builder, VIVID_JSON_SET_CONFIG_TRANSFORM);
    json_builder_add_string_value(builder,
                                  vivid_render_layout_transform_string(output->layout.transform));
    json_builder_set_member_name(builder, VIVID_JSON_SET_CONFIG_CLEAR_COLOR);
    json_builder_begin_array(builder);
    for (guint i = 0; i < G_N_ELEMENTS(clear_rgba); i++)
        json_builder_add_double_value(builder, clear_rgba[i]);
    json_builder_end_array(builder);
    json_builder_end_object(builder);

    g_autoptr(JsonNode) root = json_builder_get_root(builder);
    return json_to_string(root, FALSE);
}

static gboolean
send_set_config(Client* client, const Output* output)
{
    if (!client || !output)
        return FALSE;

    g_autofree gchar* json = build_set_config_json(client->producer, output);
    const gboolean sent = client_send_frame(client,
                                             VIVID_DISPLAY_EVT_SET_CONFIG,
                                             (const guint8*)json,
                                             strlen(json),
                                             NULL,
                                             0);
    return sent;
}

static gboolean
send_bind_with_config(Client* client, const Output* output)
{
    /*
     * waywallen's display contract treats BIND_BUFFERS as entering
     * PENDING_CONFIG: the consumer must not accept FRAME_READY for the new
     * buffer_generation until it has seen a matching SET_CONFIG. Keep this pair
     * as one producer-side operation so every initial bind and rebind follows the
     * same ordering before the frame clock can publish a buffer index.
     */
    if (output->transition_bound) {
        /* Keep the worker descriptors on Output for the handoff. Only the
         * temporary slots are visible to this generation of the consumer. */
        const VividProducerBufferSet* pool = vivid_transition_pool(output);
        if (!pool)
            return FALSE;
        Output view = *output;
        view.n_buffers = pool->n_buffers;
        for (guint i = 0; i < pool->n_buffers; ++i) {
            const VividProducerBuffer* src = &pool->buffers[i];
            OutputBuffer* dst = &view.buffers[i];
            dst->index = src->index;
            dst->size = src->size;
            dst->n_planes = src->n_planes;
            for (guint j = 0; j < src->n_planes; ++j) {
                dst->plane_fds[j] = src->planes[j].fd;
                dst->plane_strides[j] = src->planes[j].stride;
                dst->plane_offsets[j] = src->planes[j].offset;
            }
        }
        if (!send_bind_buffers(client, &view))
            return FALSE;
    } else if (!send_bind_buffers(client, output)) {
        return FALSE;
    }
    if (!send_set_config(client, output))
        return FALSE;
    return TRUE;
}

static gboolean
send_unbind(Client* client, const Output* output, guint64 generation)
{
    if (!client || !output)
        return FALSE;

    guint8 body[VIVID_DISPLAY_UNBIND_BODY_BYTES];
    vivid_display_unbind_body_write(body, output->output_id, generation);

    const gboolean sent =
        client_send_frame(client,
                          VIVID_DISPLAY_EVT_UNBIND,
                          body,
                          sizeof(body),
                          NULL,
                          0);
    if (sent) {
        const gboolean inserted =
            vivid_unbind_ack_tracker_register(&client->unbind_acks,
                                              output->output_id,
                                              generation,
                                              g_get_monotonic_time());
        g_message("VividProducer: UNBIND sent output=%u generation=%"
                  G_GUINT64_FORMAT " pending-ack=%s remaining=%u",
                  output->output_id,
                  generation,
                  inserted ? "new" : "refreshed",
                  vivid_unbind_ack_tracker_count(&client->unbind_acks));
    }
    return sent;
}

static gboolean
output_has_buffer_index(const Output* output, guint32 buffer_index)
{
    for (guint i = 0; output && i < output->n_buffers; i++) {
        if (output->buffers[i].index == buffer_index)
            return TRUE;
    }
    return FALSE;
}

static const gchar*
output_memory_kind_name(OutputMemoryKind kind)
{
    return kind == OUTPUT_MEMORY_RENDERER_DMABUF ? "renderer" : "gbm";
}

static gboolean
deliver_to_output(VividFrameDelivery* delivery, Output* output)
{
    Client* client = output->client;
    /* A failed send must not pin an old point indefinitely. The display's
     * own release token still protects any image it is sampling. */
    g_clear_pointer(&output->published_frame, vivid_frame_delivery_unref);
    if (!client_prepare_fd_send(client, VIVID_DISPLAY_EVT_FRAME_READY) ||
        !vivid_frame_delivery_send(delivery, client->fd, output->output_id, output->generation,
                                   output->sync, output->relay_mode))
        return FALSE;
    if (output->transition_bound || output->n_buffers >= 2)
        output->published_frame = vivid_frame_delivery_ref(delivery);
    return TRUE;
}

static gboolean
send_frame_ready_event(Output* output, VividProducerRendererFrame* frame)
{
    VividFrameDelivery* delivery =
        vivid_frame_delivery_begin(output->client->producer->frame_queue,
                                   output_renderer(output), frame, 1);
    const gboolean valid = output_has_buffer_index(output, frame->buffer_index);
    if (!valid)
        g_warning("VividProducer: refusing FRAME_READY for output=%u generation=%"
                  G_GUINT64_FORMAT " unknown buffer=%u",
                  output->output_id, output->generation, frame->buffer_index);
    const gboolean sent = valid && deliver_to_output(delivery, output);
    vivid_frame_delivery_finish(delivery);
    return sent;
}

static void
route_present_transition(RenderRoute* route, VividProducerRendererFrame* frame, VividFrameSlot* slot)
{
    VividFrameDelivery* delivery = frame ? vivid_frame_delivery_begin(
        route->producer->frame_queue, route->renderer, frame, route->outputs->len) : NULL;
    if (slot)
        vivid_frame_delivery_track_slot(delivery, slot);

    for (guint i = 0; i < route->outputs->len; ++i) {
        Output* output = g_ptr_array_index(route->outputs, i);
        if (!output->transition_bound || !output->n_buffers || output->needs_renderer_rebind)
            continue;
        const guint64 generation = output->generation;
        if (!slot) {
            /* Publish the real pool and its held frame before retiring the
             * temporary generation. No new worker frame is required, even
             * when the user paused playback during the animation. */
            output->transition_bound = FALSE;
            output->generation++;
            if (!(vivid_frame_queue_direct_release_caps(route->producer->frame_queue,
                                                        output->output_id) & output->sync.release))
                output->relay_mode = VIVID_DMABUF_RELAY_MODE_SHADOW_COPY;
            if (!send_bind_with_config(output->client, output)) {
                output->generation = generation;
                output->transition_bound = TRUE;
                output->needs_renderer_rebind = TRUE;
                route_schedule_worker_progress(route);
                continue;
            }
            g_clear_pointer(&output->published_frame, vivid_frame_delivery_unref);
            output->needs_renderer_first_frame = TRUE;
        }
        if (delivery && deliver_to_output(delivery, output)) {
            output->sequence = frame->sequence;
            output->needs_renderer_first_frame = FALSE;
            output->renderer_first_frame_miss_count = 0;
        }
        if (!slot) {
            send_unbind(output->client, output, generation);
            vivid_frame_queue_end_generation(route->producer->frame_queue,
                                             output->output_id, generation);
        }
    }
    if (delivery)
        vivid_frame_delivery_finish(delivery);
}

static void
output_init_rebind_candidate(const Output* current, Output* candidate)
{
    memset(candidate, 0, sizeof(*candidate));
    output_init_plane_fds(candidate);
    candidate->client = current->client;
    candidate->route = current->route;
    candidate->active = current->active;
    candidate->policy = current->policy;
    candidate->window_state_flags = current->window_state_flags;
    candidate->consumer_output_id = current->consumer_output_id;
    candidate->monitor_index = current->monitor_index;
    candidate->output_id = current->output_id;
    candidate->display_x = current->display_x;
    candidate->display_y = current->display_y;
    candidate->logical_width = current->logical_width;
    candidate->logical_height = current->logical_height;
    candidate->target_width = current->target_width;
    candidate->target_height = current->target_height;
    candidate->width = current->width;
    candidate->height = current->height;
    candidate->scale = current->scale;
    candidate->refresh_rate_mhz = current->refresh_rate_mhz;
    candidate->desktop = current->desktop;
    candidate->display_key = current->display_key;
    candidate->reported_display_key = current->reported_display_key;
    candidate->display_name = current->display_name;
    candidate->register_transform = current->register_transform;
    candidate->layout = current->layout;
    candidate->generation = current->generation + 1;
    candidate->sequence = current->sequence + 1;
    candidate->n_producer_blacklist = current->n_producer_blacklist;
    memcpy(candidate->producer_blacklist,
           current->producer_blacklist,
           sizeof(candidate->producer_blacklist));
}

static gboolean
client_prepare_rebind_candidate(Client*                     client,
                                Output*                     output,
                                Output*                     candidate,
                                VividProducerRendererFrame* first_frame,
                                OutputRebindPrepareState*   prepare_state,
                                GError**                    error)
{
    if (prepare_state)
        *prepare_state = OUTPUT_REBIND_PREPARE_FAILED;

    output_init_rebind_candidate(output, candidate);
    candidate->renderer_generation =
        vivid_producer_renderer_generation(output_renderer(candidate));

    if (vivid_producer_renderer_prefers_dmabuf_buffers(output_renderer(candidate))) {
        const VividProducerRendererDmaBufPrepareStatus renderer_status =
            output_prepare_renderer_buffers(client->producer, candidate, error);
        if (renderer_status != VIVID_PRODUCER_RENDERER_DMABUF_PREPARE_OK) {
            if (prepare_state &&
                renderer_status == VIVID_PRODUCER_RENDERER_DMABUF_PREPARE_NOT_READY)
                *prepare_state = OUTPUT_REBIND_PREPARE_NOT_READY;
            return FALSE;
        }
        if (!output_validate_consumer_caps(candidate, error))
            return FALSE;

        /*
         * Waywallen treats the renderer's BindBuffers event as sufficient to
         * bind a cold display immediately. The router publishes Bind +
         * SetConfig at that point; FrameReady remains an independent later
         * renderer event. Do the same when this output has no prior pool.
         *
         * Requiring a bootstrap frame here creates a self-resetting loop for
         * asynchronous scene swapchains: every retry rebuilds the exported
         * pool, requests a frame, polls before the render thread can publish
         * it, then discards the candidate and repeats. run15 recorded this 90
         * times without ever sending BIND_BUFFERS to KDE.
         */
        if (output->n_buffers == 0 || candidate->transition_bound) {
            candidate->sequence = output->sequence;
            output->renderer_first_frame_miss_count = 0;
            if (prepare_state)
                *prepare_state = OUTPUT_REBIND_PREPARE_READY;
            return TRUE;
        }

        /*
         * Renderer-owned DMA-BUFs are only safe to expose after the renderer has
         * produced a frame for the same exported buffer set. Binding a fresh
         * swapchain before its first frame lets consumers sample uninitialized or
         * still-transitioning GPU memory, which shows up as persistent corruption
         * after project switches. Keep the old generation on screen until a real
         * first frame can be sent immediately after BIND_BUFFERS.
         *
         * Paused playback makes that safety rule easy to deadlock: the render
         * loop may have a valid exported ring but no dirty frame, while the
         * producer refuses to publish BIND_BUFFERS until that first frame exists.
         * Ask the active renderer for a single bootstrap frame before polling
         * next_frame(); next_frame() still remains the only authority that a real
         * frame was produced for this exact buffer contract.
         */
        vivid_producer_renderer_request_dmabuf_frame(output_renderer(candidate),
                                                     "rebind-first-frame");
        if (!vivid_producer_renderer_next_dmabuf_frame(output_renderer(candidate),
                                                        first_frame)) {
            output->renderer_first_frame_miss_count++;
            if (prepare_state)
                *prepare_state = OUTPUT_REBIND_PREPARE_NOT_READY;
            vivid_set_buffer_error(error,
                                   "renderer-owned DMA-BUF first frame is not ready for output=%u "
                                   "misses=%u user-playing=%s policy-stopped=%s policy-paused=%s "
                                   "renderer-generation=%" G_GUINT64_FORMAT
                                   " output-renderer-generation=%" G_GUINT64_FORMAT,
                                   output->output_id,
                                   output->renderer_first_frame_miss_count,
                                   client->producer->user_playing ? "true" : "false",
                                   client->producer->policy_stopped ? "true" : "false",
                                   client->producer->policy_paused ? "true" : "false",
                                   candidate->renderer_generation,
                                   output->renderer_generation);
            return FALSE;
        }

        if (!output_has_buffer_index(candidate, first_frame->buffer_index)) {
            vivid_set_buffer_error(error,
                                   "renderer first frame buffer=%u is not part of output=%u generation=%"
                                   G_GUINT64_FORMAT,
                                   first_frame->buffer_index,
                                   output->output_id,
                                   candidate->generation);
            return FALSE;
        }

        candidate->sequence = first_frame->sequence;
        output->renderer_first_frame_miss_count = 0;
        if (prepare_state)
            *prepare_state = OUTPUT_REBIND_PREPARE_READY;
        return TRUE;
    }

    if (!output_prepare_gbm_buffer(client->producer, candidate, error))
        return FALSE;
    if (!output_validate_consumer_caps(candidate, error))
        return FALSE;

    first_frame->buffer_index = 0;
    first_frame->source_frame_id = 0;
    first_frame->sequence = candidate->sequence;
    first_frame->target_time_usec = (guint64)g_get_monotonic_time();
    first_frame->acquire_sync_fd = -1;
    if (prepare_state)
        *prepare_state = OUTPUT_REBIND_PREPARE_READY;
    return TRUE;
}

static OutputRebindResult
client_rebind_output(Client* client, Output* output)
{
    if (output && output->route &&
        vivid_producer_renderer_is_waiting_for_unbind(output->route->renderer)) {
        RenderRoute* route = output->route;
        vivid_transition_unbind(route, &client->producer->config);
        // A clone can span multiple clients. Notify every live output in the
        // same pass and let normal socket dispatch retire each generation.
        // A slow display must not block control requests or another monitor.
        gboolean pending = FALSE;
        for (guint i = 0; i < route->outputs->len; i++) {
            Output* peer = g_ptr_array_index(route->outputs, i);
            peer->needs_renderer_rebind = TRUE;
            peer->needs_renderer_first_frame = FALSE;
            peer->next_renderer_retry_time_usec = 0;
            if (peer->n_buffers == 0)
                continue;

            pending = TRUE;
            if (vivid_unbind_ack_tracker_contains(&peer->client->unbind_acks,
                                                   peer->output_id,
                                                   peer->generation))
                continue;
            if (!send_unbind(peer->client, peer, peer->generation)) {
                g_warning("VividProducer: route=%u could not send UNBIND "
                          "for output=%u generation=%" G_GUINT64_FORMAT,
                          route->route_id, peer->output_id, peer->generation);
                return OUTPUT_REBIND_RESULT_FAILED;
            }
        }
        if (pending)
            return OUTPUT_REBIND_RESULT_NOT_READY;

        g_autoptr(GError) stop_error = NULL;
        vivid_frame_queue_retire_renderer(route->producer->frame_queue, route->renderer);
        if (!vivid_producer_renderer_complete_unbind(route->renderer,
                                                     &stop_error)) {
            g_warning("VividProducer: route=%u could not finish renderer unbind: %s",
                      route->route_id,
                      stop_error->message);
            return OUTPUT_REBIND_RESULT_FAILED;
        }
        g_message("VividProducer: route=%u completed consumer UNBIND barrier",
                  route->route_id);
        return OUTPUT_REBIND_RESULT_NOT_READY;
    }

    Output candidate = {0};
    /*
     * File descriptors are the one field where a zeroed C struct is not a
     * safe sentinel: fd 0 is a valid, unrelated descriptor (and in a
     * running producer it can be PulseAudio's shared-memory memfd).  The
     * renderer-rebind preparation helper deliberately leaves the frame
     * untouched on the cold renderer-owned path, so initialize the acquire
     * fence to the documented "no fence" value before calling it.
     */
    VividProducerRendererFrame first_frame = { .acquire_sync_fd = -1 };
    OutputRebindPrepareState prepare_state = OUTPUT_REBIND_PREPARE_FAILED;
    GError* error = NULL;
    if (!client_prepare_rebind_candidate(client,
                                         output,
                                         &candidate,
                                         &first_frame,
                                         &prepare_state,
                                         &error)) {
        const guint64 now = (guint64)g_get_monotonic_time();
        output->needs_renderer_rebind = TRUE;
        output->next_renderer_retry_time_usec = now + RENDERER_DMABUF_RETRY_INTERVAL_USEC;
        if (prepare_state == OUTPUT_REBIND_PREPARE_NOT_READY)
            producer_set_renderer_rebind_barrier(client->producer, output);
        else
            producer_clear_renderer_rebind_barrier(client->producer, output);
        g_message("VividProducer: output=%u renderer generation=%" G_GUINT64_FORMAT
                  " is not ready to switch yet: %s",
                  output->output_id,
                  vivid_producer_renderer_generation(output_renderer(output)),
                  error ? error->message : "unknown rebind preparation error");
        vivid_frame_discard(output_renderer(output), &first_frame);
        output_release_buffers(&candidate);
        g_clear_error(&error);
        return prepare_state == OUTPUT_REBIND_PREPARE_NOT_READY
            ? OUTPUT_REBIND_RESULT_NOT_READY
            : OUTPUT_REBIND_RESULT_FAILED;
    }
    producer_clear_renderer_rebind_barrier(client->producer, output);

    const guint64 old_generation = output->generation;
    g_message("VividProducer: prepared output=%u renderer generation=%" G_GUINT64_FORMAT
              " old generation=%" G_GUINT64_FORMAT
              " new generation=%" G_GUINT64_FORMAT
              " memory=%s buffers=%u first-buffer=%u first-sequence=%"
              G_GUINT64_FORMAT " first-target=%" G_GUINT64_FORMAT,
              output->output_id,
              candidate.renderer_generation,
              old_generation,
              candidate.generation,
              output_memory_kind_name(candidate.memory_kind),
              candidate.n_buffers,
              first_frame.buffer_index,
              first_frame.sequence,
              first_frame.target_time_usec);

    if (!send_bind_with_config(client, &candidate)) {
        output->needs_renderer_rebind = TRUE;
        vivid_frame_discard(output_renderer(output), &first_frame);
        output_release_buffers(&candidate);
        return OUTPUT_REBIND_RESULT_FAILED;
    }

    /*
     * Keep the cold scene-start ordering aligned with waywallen's router. Its
     * initial dynamic-renderer BindBuffers event is enough to publish
     * BindBuffers + SetConfig; FrameReady is a separate later renderer event.
     *
     * Vivid previously sent all three messages back-to-back from this one
     * frame-clock callback. On Plasma's threaded render loop the KDE consumer
     * could dispatch SET_CONFIG and FRAME_READY before the posted scene-graph
     * update was serviced. SET_CONFIG had already marked the QQuickItem
     * content dirty, so FRAME_READY's QQuickItem::update() was coalesced and
     * did not create a second wake-up. The item remained in the window dirty
     * list while its render thread slept until plasmashell was restarted.
     *
     * Only the no-previous-pool case is split here. Warm rebinds retain the
     * existing atomic switch: their first new frame is sent before UNBIND so
     * the old visible generation remains available throughout the handoff.
     * The next frame-clock tick requests and forwards the first frame for the
     * committed generation. No frame is polled synchronously for a cold bind.
     */
    const gboolean defer_cold_first_frame =
        (output->n_buffers == 0 || candidate.transition_bound) &&
        candidate.memory_kind == OUTPUT_MEMORY_RENDERER_DMABUF;
    if (defer_cold_first_frame) {
        vivid_frame_discard(output_renderer(output), &first_frame);

        if (output->n_buffers)
            send_unbind(client, output, old_generation);
        output_release_buffers(output);
        *output = candidate;
        output->needs_renderer_rebind = FALSE;
        output->needs_renderer_first_frame = TRUE;
        output->renderer_first_frame_miss_count = 0;
        output->next_renderer_retry_time_usec = 0;

        g_message("VividProducer: committed cold pool before first FRAME_READY "
                  "output=%u generation=%" G_GUINT64_FORMAT,
                  output->output_id,
                  output->generation);
        return OUTPUT_REBIND_RESULT_READY;
    }

    if (!send_frame_ready_event(&candidate, &first_frame)) {
        output->needs_renderer_rebind = TRUE;
        send_unbind(client, &candidate, candidate.generation);
        output_release_buffers(&candidate);
        return OUTPUT_REBIND_RESULT_FAILED;
    }

    /*
     * The new frame is already queued ahead of UNBIND. Commit its generation
     * before the next socket dispatch so a late BIND_FAILED cannot blacklist
     * the new pool. Closing our old DMA-BUF descriptors leaves the consumer's
     * imports and the per-frame release fences intact.
     */
    if (output->n_buffers > 0)
        send_unbind(client, output, old_generation);
    output_release_buffers(output);
    *output = candidate;
    output->needs_renderer_rebind = FALSE;
    output->next_renderer_retry_time_usec = 0;
    return OUTPUT_REBIND_RESULT_READY;
}

static gboolean
client_try_upgrade_output_to_renderer_dmabuf(Client* client, Output* output)
{
    if (!vivid_producer_renderer_prefers_dmabuf_buffers(output_renderer(output)))
        return FALSE;
    if (output->memory_kind == OUTPUT_MEMORY_RENDERER_DMABUF)
        return FALSE;
    if (producer_renderer_rebind_barrier_blocks(client->producer, output))
        return FALSE;

    const guint64 now = (guint64)g_get_monotonic_time();
    if (output->next_renderer_retry_time_usec > now)
        return FALSE;
    return client_rebind_output(client, output) == OUTPUT_REBIND_RESULT_READY;
}

static gboolean
output_needs_renderer_rebind(const Output* output, guint64 renderer_generation)
{
    return output &&
        (output->needs_renderer_rebind ||
         output->renderer_generation != renderer_generation);
}

static gboolean
output_can_keep_current_renderer_frame(const Output* output,
                                       guint64       renderer_generation)
{
    return output &&
        output->active &&
        output->memory_kind == OUTPUT_MEMORY_RENDERER_DMABUF &&
        output->n_buffers > 0 &&
        !output->needs_renderer_first_frame &&
        output->renderer_generation == renderer_generation;
}

static void
producer_rebind_all_outputs(Producer* producer)
{
    if (!producer)
        return;

    if (producer_clone_route_waiting_for_primary(producer)) {
        g_debug("VividProducer: delaying output rebinds until configured "
                "clone primary-display-key=%s registers",
                producer->config.primary_display_key &&
                    *producer->config.primary_display_key
                    ? producer->config.primary_display_key
                    : "(auto)");
        for (guint client_index = 0; producer && client_index < producer->clients->len; client_index++) {
            Client* client = g_ptr_array_index(producer->clients, client_index);
            for (guint output_index = 0; client && output_index < client->outputs->len; output_index++) {
                Output* output = g_ptr_array_index(client->outputs, output_index);
                output->needs_renderer_rebind = TRUE;
                output->next_renderer_retry_time_usec = 0;
            }
        }
        return;
    }

    producer_clear_renderer_rebind_barrier(producer, NULL);
    for (guint client_index = 0; client_index < producer->clients->len; client_index++) {
        Client* client = g_ptr_array_index(producer->clients, client_index);
        for (guint output_index = 0; output_index < client->outputs->len; output_index++) {
            Output* output = g_ptr_array_index(client->outputs, output_index);
            if (!output->active) {
                if (output->n_buffers > 0) {
                    send_unbind(client, output, output->generation);
                    output_release_buffers(output);
                }
                /*
                 * Pool retirement also happens while replacing a renderer, so
                 * consumers keep their independent last-frame shadow through
                 * UNBIND. Explicitly end presentation when the output has no
                 * wallpaper. Send this even without a current pool: a selection
                 * can be removed while its replacement renderer is still loading.
                 */
                send_set_config(client, output);
                continue;
            }
            /*
             * Applying a config update touches every independent render route,
             * but unchanged routes keep the same renderer generation. Do not
             * force those outputs through BIND_BUFFERS again: a different
             * monitor may be waiting for its new renderer-owned DMA-BUF first
             * frame, and a needless rebind would put otherwise healthy outputs
             * behind that transient barrier.
             */
            const guint64 renderer_generation =
                vivid_producer_renderer_generation(output_renderer(output));
            if (output_needs_renderer_rebind(output, renderer_generation)) {
                output->needs_renderer_rebind = TRUE;
                output->next_renderer_retry_time_usec = 0;
            }
        }
    }

    producer_sync_route_frame_sources(producer);

    for (guint client_index = 0; client_index < producer->clients->len; client_index++) {
        Client* client = g_ptr_array_index(producer->clients, client_index);
        for (guint output_index = 0; client && output_index < client->outputs->len; output_index++) {
            Output* output = g_ptr_array_index(client->outputs, output_index);
            if (!output->active)
                continue;
            const guint64 renderer_generation =
                vivid_producer_renderer_generation(output_renderer(output));
            if (!output_needs_renderer_rebind(output, renderer_generation))
                continue;
            const OutputRebindResult result = client_rebind_output(client, output);
            if (result == OUTPUT_REBIND_RESULT_NOT_READY) {
                g_message("VividProducer: pausing batch output rebinds behind "
                          "output=%u until its renderer finishes the current "
                          "DMA-BUF initialization step",
                          output->output_id);
                return;
            }
        }
    }
}

static gboolean
send_frame_ready(Client* client, Output* output)
{
    const guint64 renderer_generation =
        vivid_producer_renderer_generation(output_renderer(output));
    if (output_needs_renderer_rebind(output, renderer_generation)) {
        const guint64 now = (guint64)g_get_monotonic_time();
        /* Another display may still be initializing its replacement. A
         * quiesced worker only needs to retire its old pool here. Delaying
         * that step past UNBIND_DONE can time out the last direct frame
         * while the compositor is correctly keeping it on screen. */
        const gboolean blocked_by_other_output =
            !vivid_producer_renderer_is_waiting_for_unbind(output_renderer(output)) &&
            producer_renderer_rebind_barrier_blocks(client->producer, output);
        if (blocked_by_other_output) {
            if (!output_can_keep_current_renderer_frame(output, renderer_generation))
                return TRUE;
        } else {
            if (output->next_renderer_retry_time_usec == 0 ||
                output->next_renderer_retry_time_usec <= now) {
                g_message("VividProducer: attempting output rebind output=%u "
                          "output-generation=%" G_GUINT64_FORMAT
                          " output-renderer-generation=%" G_GUINT64_FORMAT
                          " renderer-generation=%" G_GUINT64_FORMAT
                          " needs-rebind=%s",
                          output->output_id,
                          output->generation,
                          output->renderer_generation,
                          renderer_generation,
                          output->needs_renderer_rebind ? "true" : "false");
                client_rebind_output(client, output);
            }
            return TRUE;
        }
    }

    if (output->memory_kind == OUTPUT_MEMORY_RENDERER_DMABUF) {
        /* A renderer may return a ready frame without an acquire fence. */
        VividProducerRendererFrame frame = { .acquire_sync_fd = -1 };
        if (output->needs_renderer_first_frame) {
            vivid_producer_renderer_request_dmabuf_frame(output_renderer(output),
                                                         "initial-first-frame");
        }
        if (!vivid_producer_renderer_next_dmabuf_frame(output_renderer(output), &frame)) {
            if (output->needs_renderer_first_frame) {
                output->renderer_first_frame_miss_count++;
                if (output->renderer_first_frame_miss_count == 1 ||
                    output->renderer_first_frame_miss_count % 60 == 0) {
                    g_message("VividProducer: initial renderer-owned DMA-BUF "
                              "first frame is not ready for output=%u misses=%u "
                              "user-playing=%s policy-stopped=%s policy-paused=%s "
                              "generation=%" G_GUINT64_FORMAT
                              " renderer-generation=%" G_GUINT64_FORMAT,
                              output->output_id,
                              output->renderer_first_frame_miss_count,
                              client->producer->user_playing ? "true" : "false",
                              client->producer->policy_stopped ? "true" : "false",
                              client->producer->policy_paused ? "true" : "false",
                              output->generation,
                              output->renderer_generation);
                }
            }
            return TRUE;
        }
        if (vivid_transition_offer(output->route, &frame))
            return TRUE;
        output->sequence = frame.sequence;
        if (output->needs_renderer_first_frame) {
            g_message("VividProducer: initial renderer-owned DMA-BUF first frame "
                      "ready output=%u generation=%" G_GUINT64_FORMAT
                      " buffer=%u sequence=%" G_GUINT64_FORMAT,
                      output->output_id,
                      output->generation,
                      frame.buffer_index,
                      frame.sequence);
            output->needs_renderer_first_frame = FALSE;
            output->renderer_first_frame_miss_count = 0;
        }
        return send_frame_ready_event(output, &frame);
    }

    if (!output->bo)
        return FALSE;
    if (client_try_upgrade_output_to_renderer_dmabuf(client, output))
        return TRUE;

    output->sequence++;
    g_autoptr(GError) error = NULL;
    if (!fill_output_buffer(output, &error)) {
        g_warning("VividProducer: failed to refresh output=%u: %s",
                  output->output_id, error ? error->message : "unknown frame refresh error");
        return FALSE;
    }

    VividProducerRendererFrame frame = {
        .sequence = output->sequence,
        .target_time_usec = (guint64)g_get_monotonic_time(),
        .acquire_sync_fd = -1,
    };
    return send_frame_ready_event(output, &frame);
}

static gboolean
route_send_frame(RenderRoute* route)
{
    if (!route || !route->producer)
        return FALSE;

    Producer* producer = route->producer;
    GPtrArray* outputs = route->outputs;
    if (outputs->len == 0)
        return FALSE;

    if (outputs->len == 1 && !route->clone_route) {
        Output* output = g_ptr_array_index(outputs, 0);
        return send_frame_ready(output->client, output);
    }

    if (!vivid_producer_renderer_prefers_dmabuf_buffers(route->renderer))
        return FALSE;

    const guint64 renderer_generation =
        vivid_producer_renderer_generation(route->renderer);
    /* A single worker notification may be the last one before its frame pool
     * fills. Bind every ready recipient on that notification, regardless of
     * how many displays share the pool. Publish the frame on the next pass. */
    gboolean rebound = FALSE;
    gboolean needs_first_frame = FALSE;
    for (guint i = 0; i < outputs->len; i++) {
        Output* output = g_ptr_array_index(outputs, i);
        if (output_needs_renderer_rebind(output, renderer_generation)) {
            if (output->next_renderer_retry_time_usec > (guint64)g_get_monotonic_time())
                return TRUE;
            if (client_rebind_output(output->client, output) != OUTPUT_REBIND_RESULT_READY)
                return TRUE;
            rebound = TRUE;
        }
        if (output->memory_kind != OUTPUT_MEMORY_RENDERER_DMABUF || output->n_buffers == 0)
            return FALSE;
        needs_first_frame |= output->needs_renderer_first_frame;
    }
    if (rebound)
        return TRUE;

    if (needs_first_frame)
        vivid_producer_renderer_request_dmabuf_frame(route->renderer, "route-initial-first-frame");

    /* A renderer may return a ready frame without an acquire fence. */
    VividProducerRendererFrame frame = { .acquire_sync_fd = -1 };
    if (!vivid_producer_renderer_next_dmabuf_frame(route->renderer, &frame)) {
        if (needs_first_frame) {
            for (guint i = 0; i < outputs->len; i++) {
                Output* output = g_ptr_array_index(outputs, i);
                output->renderer_first_frame_miss_count++;
            }
        }
        /*
         * A missing renderer frame is a transient producer-side condition, not
         * a reason to destroy the route frame clock. Video pipelines can resume
         * from PAUSED before appsink has a fresh sample, and scene swapchains can
         * have an empty poll at the configured frame cadence.
         */
        return TRUE;
    }

    for (guint i = 0; i < outputs->len; i++) {
        Output* output = g_ptr_array_index(outputs, i);
        if (!output_has_buffer_index(output, frame.buffer_index)) {
            vivid_frame_discard(route->renderer, &frame);
            return FALSE;
        }
    }

    if (vivid_transition_offer(route, &frame))
        return TRUE;
    VividFrameDelivery* delivery = vivid_frame_delivery_begin(
        producer->frame_queue, route->renderer, &frame, outputs->len);
    gboolean ok = TRUE;
    for (guint i = 0; i < outputs->len; i++) {
        Output* output = g_ptr_array_index(outputs, i);
        output->sequence = frame.sequence;
        output->needs_renderer_first_frame = FALSE;
        output->renderer_first_frame_miss_count = 0;
        if (!deliver_to_output(delivery, output))
            ok = FALSE;
    }
    vivid_frame_delivery_finish(delivery);
    return ok;
}

static guint
producer_frame_rate(const Producer* producer)
{
    return MAX(1u, producer ? producer->fps : DEFAULT_FPS);
}

static guint64
producer_frame_interval_usec(const Producer* producer)
{
    const guint fps = producer_frame_rate(producer);
    return (G_USEC_PER_SEC + fps - 1u) / fps;
}

static void
route_stop_frame_source(RenderRoute* route)
{
    if (!route || route->frame_source_id == 0)
        return;
    g_source_remove(route->frame_source_id);
    route->frame_source_id = 0;
    route->frame_source_is_worker_event = FALSE;
}

static gboolean
route_orphan_reap_timeout(gpointer user_data)
{
    RenderRoute* route = user_data;
    if (!route)
        return G_SOURCE_REMOVE;

    route->orphan_reap_source_id = 0;
    if (route->outputs->len > 0)
        return G_SOURCE_REMOVE;

    /*
     * Route ownership must outlive the complete worker stop transaction. In
     * particular, Web shutdown can legitimately spend longer than the route
     * grace period draining CEF callbacks and helper processes. Re-arm the
     * route timer until pidfd/group reaping has completed so destroying the
     * route never turns a graceful shutdown into an owner-triggered SIGKILL.
     */
    if (vivid_producer_renderer_has_live_worker(route->renderer)) {
        g_message("VividProducer: retaining orphan render route=%u until worker reap",
                  route->route_id);
        route_schedule_orphan_reap(route);
        return G_SOURCE_REMOVE;
    }

    g_message("VividProducer: reaping orphan render route=%u clone=%s",
              route->route_id,
              route->clone_route ? "true" : "false");
    g_ptr_array_remove(route->producer->routes, route);
    return G_SOURCE_REMOVE;
}

static void
route_schedule_orphan_reap(RenderRoute* route)
{
    if (!route || route->orphan_reap_source_id != 0)
        return;

    route->orphan_reap_source_id =
        g_timeout_add(VIVID_ROUTE_ORPHAN_REAP_TIMEOUT_MSEC,
                      route_orphan_reap_timeout,
                      route);
}

static gboolean route_frame_tick(RenderRoute* route);
static void route_schedule_worker_progress(RenderRoute* route);

static gboolean
route_clock_tick(gpointer user_data)
{
    RenderRoute* route = user_data;
    if (route_frame_tick(route))
        return G_SOURCE_CONTINUE;

    /* A rebind can replace this clock with a worker event during the tick.
     * Only clear the handle if this clock is still attached to the route. */
    if (!g_source_is_destroyed(g_main_current_source()))
        route->frame_source_id = 0;
    return G_SOURCE_REMOVE;
}

// QUIESCED and the last output detaching can arrive in either order. Once
// both have happened no consumer remains to send UNBIND_DONE, and the
// worker cannot emit another event until we finish the barrier.
static void
route_complete_empty_unbind(RenderRoute* route)
{
    if (!vivid_producer_renderer_is_waiting_for_unbind(route->renderer))
        return;

    g_autoptr(GError) error = NULL;
    vivid_frame_queue_retire_renderer(route->producer->frame_queue, route->renderer);
    if (!vivid_producer_renderer_complete_unbind(route->renderer, &error)) {
        g_warning("VividProducer: orphan route=%u renderer UNBIND completion failed: %s",
                  route->route_id,
                  error ? error->message : "unknown error");
    } else {
        g_message("VividProducer: orphan route=%u completed empty UNBIND barrier",
                  route->route_id);
    }
}

static void
route_ensure_frame_source(RenderRoute* route)
{
    if (!route)
        return;
    if (route->outputs->len == 0) {
        route->switch_requested = FALSE;
        vivid_transition_cancel(route);
        route_stop_frame_source(route);
        route_complete_empty_unbind(route);
        return;
    }

    if (vivid_producer_renderer_prefers_dmabuf_buffers(route->renderer)) {
        if (route->frame_source_id != 0 &&
            !route->frame_source_is_worker_event) {
            route_stop_frame_source(route);
        }
        // Losing one client of a clone can satisfy the final outstanding
        // acknowledgement while the other clients remain attached.
        if (route->frame_source_id == 0 &&
            (vivid_producer_renderer_is_waiting_for_unbind(route->renderer) ||
             vivid_producer_renderer_pending_dmabuf_frame_count(route->renderer) != 0)) {
            route_schedule_worker_progress(route);
        }
        return;
    }

    /* The diagnostic GBM path has no shared pool to present to clones. */
    if (route->clone_route) {
        route_stop_frame_source(route);
        return;
    }
    if (route->frame_source_id != 0 && route->frame_source_is_worker_event)
        route_stop_frame_source(route);
    if (route->frame_source_id != 0)
        return;
    route->frame_source_id =
        vivid_frame_clock_start(producer_frame_rate(route->producer), route_clock_tick, route);
}

static void
producer_sync_route_frame_sources(Producer* producer)
{
    if (!producer || !producer->routes)
        return;

    for (guint i = 0; i < producer->routes->len; i++)
        route_ensure_frame_source(g_ptr_array_index(producer->routes, i));
}

static gboolean
route_frame_tick(RenderRoute* route)
{
    Producer* producer = route ? route->producer : NULL;
    if (!producer)
        return G_SOURCE_REMOVE;

    if (route->outputs->len == 0 ||
        (route->clone_route && producer_clone_route_waiting_for_primary(producer)))
        return G_SOURCE_CONTINUE;

    if (producer->user_playing && !producer->policy_stopped &&
        !producer->policy_paused && !route->policy_paused)
        return route_send_frame(route);

    /* A paused route still has to finish a pending pool change and supply
     * the first image. One dispatch handles all outputs sharing the worker. */
    if (vivid_producer_renderer_prefers_dmabuf_buffers(route->renderer)) {
        const guint64 generation = vivid_producer_renderer_generation(route->renderer);
        for (guint i = 0; i < route->outputs->len; i++) {
            const Output* output = g_ptr_array_index(route->outputs, i);
            if (output_needs_renderer_rebind(output, generation) ||
                (output->needs_renderer_first_frame &&
                 output->memory_kind == OUTPUT_MEMORY_RENDERER_DMABUF))
                return route_send_frame(route);
        }

        /* Every output can retain the last publication, including after
         * a shadow copy. Keep a successor in the FIFO so resume can
         * replace that point even if the worker has filled the ring. */
        vivid_frame_queue_trim(route->renderer, 1);
    }
    return G_SOURCE_CONTINUE;
}

static gboolean
route_worker_progress_dispatch(gpointer user_data)
{
    RenderRoute* route = user_data;
    if (!route)
        return G_SOURCE_REMOVE;
    route->frame_source_id = 0;
    route->frame_source_is_worker_event = FALSE;

    /* Shader compilation can outlast a worker's entire ring. Keep the
     * newest frame (possibly the only one for a static wallpaper) and
     * return superseded frames while the GPU setup callback is pending.
     * Lifecycle edges such as QUIESCED must still advance immediately. */
    if (vivid_transition_preparing(route) &&
        vivid_producer_renderer_worker_is_active(route->renderer)) {
        vivid_frame_queue_trim(route->renderer, 1);
        return G_SOURCE_REMOVE;
    }

    /*
     * The retry timestamp only throttles repeated attempts made without new
     * information. A validated worker edge is new information by definition:
     * INIT may have published caps, negotiation may have published a pool, or
     * the first frame may now be queued. Clear the per-output time gate so an
     * edge that arrives just before the old deadline cannot be lost forever in
     * an otherwise timer-free renderer route.
     */
    const guint64 generation = vivid_producer_renderer_generation(route->renderer);
    for (guint i = 0; i < route->outputs->len; i++) {
        Output* output = g_ptr_array_index(route->outputs, i);
        if (output_needs_renderer_rebind(output, generation))
            output->next_renderer_retry_time_usec = 0;
    }

    /*
     * A worker edge can make progress before a frame exists: FORMAT_CAPS lets
     * the producer negotiate, and BIND_BUFFERS lets it bind the consumer. Run
     * one unconditional transaction pass, then drain any queued frame ring
     * only while route_frame_tick demonstrably consumes entries. Since every
     * subsequent attempt is caused by a validated worker edge, lifecycle and
     * UNBIND barriers cannot turn this idle source into a polling loop.
     */
    if (route_frame_tick(route) == G_SOURCE_REMOVE)
        return G_SOURCE_REMOVE;

    guint pending = vivid_producer_renderer_pending_dmabuf_frame_count(route->renderer);
    while (pending > 0 && route_frame_tick(route)) {
        const guint after = vivid_producer_renderer_pending_dmabuf_frame_count(route->renderer);
        if (after >= pending)
            break;
        pending = after;
    }
    return G_SOURCE_REMOVE;
}

static void
route_schedule_worker_progress(RenderRoute* route)
{
    if (!route || route->frame_source_id != 0)
        return;
    GSource* source = g_idle_source_new();
    g_source_set_priority(source, G_PRIORITY_HIGH);
    g_source_set_callback(source, route_worker_progress_dispatch, route, NULL);
    g_source_set_name(source, "vivid-producer-worker-progress-event");
    route->frame_source_id = g_source_attach(source, NULL);
    route->frame_source_is_worker_event = TRUE;
    g_source_unref(source);
}

static void
route_renderer_progress(VividProducerRenderer* renderer, gpointer user_data)
{
    RenderRoute* route = user_data;
    if (!route || route->renderer != renderer || !route->producer)
        return;
    if (route->outputs->len == 0) {
        route_complete_empty_unbind(route);
        producer_maybe_finish_shutdown(route->producer);
        return;
    }
    if (route->frame_source_id != 0 && !route->frame_source_is_worker_event)
        route_stop_frame_source(route);
    route_schedule_worker_progress(route);
    producer_evaluate_pending_set_state(route->producer);
    producer_maybe_finish_shutdown(route->producer);
}

static void
producer_restart_frame_sources(Producer* producer)
{
    producer_sync_route_frame_sources(producer);
}

static void
producer_set_frame_rate(Producer* producer, guint fps, const gchar* reason)
{
    if (!producer)
        return;

    const guint next_fps = CLAMP(fps, 1u, 240u);
    if (producer->fps == next_fps)
        return;

    const guint old_fps = producer->fps;
    producer->fps = next_fps;
    g_message("VividProducer: frame-ready rate %u -> %u fps via %s",
              old_fps,
              producer->fps,
              reason ? reason : "config");
    producer_restart_frame_sources(producer);
}

static void
producer_sync_frame_rate_from_config(Producer* producer, const gchar* reason)
{
    if (!producer)
        return;
    producer_set_frame_rate(producer, (guint)producer->config.scene_fps, reason);
}

static JsonObject*
parse_json_object(const guint8* body, gsize body_len, JsonParser** out_parser)
{
    g_autoptr(JsonParser) parser = json_parser_new();
    GError* error = NULL;
    if (!json_parser_load_from_data(parser, (const gchar*)body, (gssize)body_len, &error)) {
        g_warning("VividProducer: invalid json payload: %s", error->message);
        g_clear_error(&error);
        return NULL;
    }

    JsonNode* root = json_parser_get_root(parser);
    if (!root || !JSON_NODE_HOLDS_OBJECT(root)) {
        g_warning("VividProducer: json payload root is not an object");
        return NULL;
    }

    *out_parser = g_steal_pointer(&parser);
    return json_node_get_object(root);
}

static const gchar*
vivid_auto_action_name(VividAutoAction action)
{
    switch (action) {
    case VIVID_AUTO_ACTION_MUTE:
        return "mute";
    case VIVID_AUTO_ACTION_PAUSE:
        return "pause";
    case VIVID_AUTO_ACTION_STOP:
        return "stop";
    case VIVID_AUTO_ACTION_NONE:
    default:
        return "none";
    }
}

static void
producer_log_window_state_trace(Producer* producer,
                                const VividWindowFacts* facts)
{
    static gchar* last_fingerprint = NULL;
    g_autoptr(GString) fingerprint = g_string_new(NULL);
    g_autoptr(GString) detail = g_string_new("VividProducer: window-state trace");

    if (facts)
        vivid_window_facts_describe(facts, detail);

    for (guint client_index = 0; client_index < producer->clients->len; client_index++) {
        Client* client = g_ptr_array_index(producer->clients, client_index);
        for (guint output_index = 0; client && output_index < client->outputs->len;
             output_index++) {
            Output* output = g_ptr_array_index(client->outputs, output_index);
            if (!output)
                continue;

            g_string_append_printf(fingerprint,
                                   "o%u:m%u/f=0x%x/a=%d;",
                                   output->output_id,
                                   output->monitor_index,
                                   output->window_state_flags,
                                   output->policy.action);
            g_string_append_printf(detail,
                                   " output=%u monitor=%u key=%s flags=0x%x "
                                   "action=%s",
                                   output->output_id,
                                   output->monitor_index,
                                   output->display_key && *output->display_key
                                       ? output->display_key
                                       : "(none)",
                                   output->window_state_flags,
                                   vivid_auto_action_name(output->policy.action));
        }
    }

    g_string_append_printf(fingerprint,
                           "pol=%d%d%d",
                           producer->policy_muted,
                           producer->policy_paused,
                           producer->policy_stopped);

    for (guint i = 0; producer->routes && i < producer->routes->len; i++) {
        RenderRoute* route = g_ptr_array_index(producer->routes, i);
        if (!route)
            continue;

        g_string_append_printf(fingerprint,
                               "rt%u:%d/%d;",
                               route->route_id,
                               route->synthesized_action,
                               route->policy_paused);
        g_string_append_printf(detail,
                               " route=%u clone=%s action=%s route-paused=%s",
                               route->route_id,
                               route->clone_route ? "true" : "false",
                               vivid_auto_action_name(route->synthesized_action),
                               route->policy_paused ? "true" : "false");
    }

    g_string_append_printf(detail,
                           " policy-mute=%s policy-pause=%s policy-stop=%s",
                           producer->policy_muted ? "true" : "false",
                           producer->policy_paused ? "true" : "false",
                           producer->policy_stopped ? "true" : "false");

    if (!last_fingerprint ||
        g_strcmp0(last_fingerprint, fingerprint->str) != 0) {
        g_message("%s", detail->str);
        g_free(last_fingerprint);
        last_fingerprint = g_strdup(fingerprint->str);
    }
}

typedef struct
{
    gboolean changed;
    gboolean mute_changed;
    gboolean resume;
} WindowPolicyChange;

static WindowPolicyChange
producer_update_window_policy(Producer* producer)
{
    const VividRoutePolicy policy = vivid_route_update_policy(producer->routes);
    const gboolean mute_changed = producer->policy_muted != policy.mute;
    const gboolean resume = (producer->policy_paused && !policy.pause) ||
        (producer->policy_stopped && !policy.stop);
    const gboolean changed = mute_changed || policy.route_pause_changed ||
        producer->policy_paused != policy.pause || producer->policy_stopped != policy.stop;

    if (changed) {
        producer->policy_muted = policy.mute;
        producer->policy_paused = policy.pause;
        producer->policy_stopped = policy.stop;
        g_message("VividProducer: policy state mute=%s pause=%s stop=%s",
                  policy.mute ? "true" : "false",
                  policy.pause ? "true" : "false",
                  policy.stop ? "true" : "false");
    }
    return (WindowPolicyChange) { changed, mute_changed, resume };
}

static void
producer_refresh_window_policy(Producer* producer, gboolean outputs_changed)
{
    const WindowPolicyChange change = producer_update_window_policy(producer);
    if (change.mute_changed)
        producer_apply_config_to_renderers(producer);
    if (change.changed || outputs_changed)
        producer_apply_playback_policy(producer);
    if (change.resume)
        producer_rebind_all_outputs(producer);
}

static void
client_evaluate_window_policy(Client* client)
{
    Producer* producer = client->producer;
    g_autoptr(VividWindowFacts) facts =
        vivid_outputs_evaluate_policy(client->outputs, &producer->config,
                                      client->cached_window_facts_json);
    if (!facts)
        return;
    producer_refresh_window_policy(producer, FALSE);
    producer_log_window_state_trace(producer, facts);
}

static gboolean
producer_reapply_window_policy(Producer* producer, JsonObject* payload)
{
    /* SET_STATE has already normalized aliases. Only replay reports when
     * rules can change, then aggregate all consumers before touching workers.
     * A stationary fullscreen window may never emit another state update. */
    if (json_object_has_member(payload, "reset-defaults") ||
        json_object_has_member(payload, "playback-on-focus") ||
        json_object_has_member(payload, "playback-on-maximize-or-fullscreen") ||
        json_object_has_member(payload, "playback-on-audio") ||
        json_object_has_member(payload, "playback-on-battery") ||
        json_object_has_member(payload, "application-rules") ||
        json_object_has_member(payload, "per-output-projects")) {
        for (guint i = 0; i < producer->clients->len; i++) {
            Client* client = g_ptr_array_index(producer->clients, i);
            vivid_window_facts_free(vivid_outputs_evaluate_policy(
                client->outputs, &producer->config, client->cached_window_facts_json));
        }
    }

    /* Layout changes can attach or detach an output with an existing vote. */
    return producer_update_window_policy(producer).resume;
}

static void
producer_apply_playback_policy(Producer* producer)
{
    if (!producer->renderer)
        return;

    /*
     * Policy signals are facts from the consumer; user_playing is explicit
     * controller intent. Keeping this merge point in the producer gives every
     * future consumer the same pause behavior without duplicating policy code.
     */
    RenderRoute* clone_route = producer_find_clone_route(producer);
    const gboolean clone_renderer_idle =
        !producer_uses_clone_routes(producer) ||
        !clone_route ||
        clone_route->outputs->len == 0;

    vivid_producer_renderer_set_playback_stopped(producer->renderer,
                                                 producer->policy_stopped ||
                                                     clone_renderer_idle);
    vivid_producer_renderer_set_playback_paused(
        producer->renderer,
        clone_renderer_idle || producer->policy_paused ||
        producer->policy_stopped || !producer->user_playing);
    for (guint i = 0; producer->routes && i < producer->routes->len; i++) {
        RenderRoute* route = g_ptr_array_index(producer->routes, i);
        if (!route || !route->owns_renderer || !route->renderer)
            continue;
        const gboolean route_idle = route->outputs->len == 0;
        vivid_producer_renderer_set_playback_stopped(route->renderer,
                                                     producer->policy_stopped ||
                                                         route_idle);
        vivid_producer_renderer_set_playback_paused(
            route->renderer,
            route_idle ||
            producer->policy_paused || route->policy_paused ||
            producer->policy_stopped || !producer->user_playing);
    }
}

static void
producer_configure_renderer(Producer* producer,
                            RenderRoute* route,
                            const gchar* display_key)
{
    VividProducerRenderer* renderer = route ? route->renderer : producer->renderer;
    const VividDisplayPrefs* prefs =
        vivid_producer_config_display_prefs(&producer->config, display_key);
    VividProducerConfig config = producer->config;
    vivid_display_prefs_apply_settings(prefs, &config);
    config.mute |= producer->policy_muted;

    const gchar* project = vivid_display_prefs_project_path(prefs);
    const gchar* current = vivid_producer_renderer_project_path(renderer);
    if (route && g_strcmp0(project, current) != 0) {
        /* Geometry, GPU and property changes can also replace a worker.
         * Only a change of selected wallpaper requests a transition. */
        route->switch_requested = *project && current && *current &&
            config.wallpaper_transition != VIVID_TRANSITION_NONE &&
            vivid_producer_renderer_has_live_worker(renderer);
    }
    if (route && route->transition && !config.wallpaper_transition)
        vivid_transition_finish(route);
    g_autofree gchar* properties = vivid_display_prefs_user_properties_json(prefs);
    vivid_producer_renderer_apply_config(renderer, &config, project, properties);
}

static void
producer_apply_config_to_renderers(Producer* producer)
{
    /* The root renderer resolves devices and supplies state snapshots in
     * both modes. Cloned outputs share its primary wallpaper and pool. */
    const Output* primary = producer_primary_output(producer);
    producer_configure_renderer(producer, producer_find_clone_route(producer),
                                primary ? primary->display_key : NULL);

    for (guint i = 0; i < producer->routes->len; i++) {
        RenderRoute* route = g_ptr_array_index(producer->routes, i);
        /* An idle worker must be able to quiesce while its last frames are
         * awaiting release. Apply settings once its connector is attached. */
        if (route->owns_renderer && route->outputs->len > 0)
            producer_configure_renderer(producer, route, route->display_key);
    }
}

static gboolean
handle_window_state(Client* client, const guint8* body, gsize body_len)
{
    g_autoptr(JsonParser) parser = NULL;
    JsonObject* object = parse_json_object(body, body_len, &parser);
    if (!object)
        return TRUE;

    const gchar* schema = vivid_json_get_string(object, VIVID_JSON_WINDOW_STATE_SCHEMA, "");
    if (g_strcmp0(schema, VIVID_DISPLAY_WINDOW_STATE_SCHEMA_V2) != 0) {
        send_display_error(client,
                           VIVID_DISPLAY_ERR_WINDOW_STATE_INVALID,
                           FALSE,
                           "window-state schema must be %s",
                           VIVID_DISPLAY_WINDOW_STATE_SCHEMA_V2);
        return TRUE;
    }

    if (!json_object_has_member(object, VIVID_JSON_WINDOW_STATE_DISPLAYS)) {
        send_display_error(client,
                           VIVID_DISPLAY_ERR_WINDOW_STATE_INVALID,
                           FALSE,
                           "window-state payload missing displays section");
        return TRUE;
    }

    /* Reports can precede output registration. Keep the latest payload until
     * the next report so a new display mapping can replay it without replacing
     * the reference that owns it. */
    g_clear_pointer(&client->cached_window_facts_json, json_object_unref);
    client->cached_window_facts_json = json_object_ref(object);
    client_evaluate_window_policy(client);

    return TRUE;
}

static gboolean
handle_media_state(Client* client, const guint8* body, gsize body_len)
{
    g_autoptr(JsonParser) parser = NULL;
    JsonObject* object = parse_json_object(body, body_len, &parser);
    if (!object)
        return TRUE;

    JsonNode* root = json_parser_get_root(parser);
    g_autofree gchar* compact_json = json_to_string(root, FALSE);
    vivid_producer_renderer_set_media_state_json(client->producer->renderer,
                                                  compact_json);
    for (guint i = 0; client->producer->routes && i < client->producer->routes->len; i++) {
        RenderRoute* route = g_ptr_array_index(client->producer->routes, i);
        if (!route || !route->owns_renderer || !route->renderer)
            continue;
        vivid_producer_renderer_set_media_state_json(route->renderer, compact_json);
    }

    client->producer->media_state_received++;
    const gchar* title = vivid_json_get_string(object, "title", "");
    const gchar* artist = vivid_json_get_string(object, "artist", "");
    const gchar* thumbnail_path =
        vivid_json_get_string(object, "thumbnailPath", "");
    const gboolean has_thumbnail =
        vivid_json_get_boolean(object, "hasThumbnail", FALSE);
    g_message("VividProducer: media state received #%" G_GUINT64_FORMAT
              " title='%s' artist='%s' has-thumbnail=%s thumbnail-path=%s bytes=%"
              G_GSIZE_FORMAT,
              client->producer->media_state_received,
              title,
              artist,
              has_thumbnail ? "true" : "false",
              has_thumbnail && thumbnail_path && *thumbnail_path ? thumbnail_path : "(none)",
              body_len);

    return TRUE;
}

static gboolean
handle_audio_samples_bin(Client* client, const guint8* body, gsize body_len)
{
    if (client->negotiated_version < VIVID_DISPLAY_PROTOCOL_MIN_SUPPORTED + 1)
        return TRUE;

    /* The display sends one fixed-size spectrum. Sanitize it once before
     * distributing the same timestamped values to every renderer. */
    G_STATIC_ASSERT(VIVID_DISPLAY_AUDIO_SAMPLES_BIN_MAX_COUNT == VIVID_RENDERER_MAX_AUDIO_SAMPLES);
    VividProducerAudioSamples samples;
    guint32 count;
    const int length = vivid_display_audio_samples_bin_body_read(
        body, body_len, &count, &samples.time_usec, samples.values, G_N_ELEMENTS(samples.values));
    if (length < 0 || (gsize)length != body_len || count != G_N_ELEMENTS(samples.values))
        return TRUE;

    for (guint i = 0; i < count; i++) {
        if (!isfinite(samples.values[i]) || samples.values[i] <= 0.0f)
            samples.values[i] = 0.0f;
    }

    vivid_producer_renderer_set_audio_samples(client->producer->renderer, &samples);
    for (guint i = 0; i < client->producer->routes->len; i++) {
        RenderRoute* route = g_ptr_array_index(client->producer->routes, i);
        if (route->owns_renderer)
            vivid_producer_renderer_set_audio_samples(route->renderer, &samples);
    }
    return TRUE;
}

static guint64
control_request_id_from_payload(JsonObject* payload)
{
    guint64 request_id = 0;
    if (!payload)
        return 0;
    if (vivid_json_read_uint64(json_object_get_member(payload, "requestId"), &request_id))
        return request_id;
    return 0;
}

static gboolean
send_screenshot(PendingScreenshot* job, gint fd)
{
    g_autofree gchar* key = vivid_json_quote_string(job->display_key);
    g_autofree gchar* json = g_strdup_printf(
        "{\"%s\":%" G_GUINT64_FORMAT ",\"%s\":%s,\"%s\":%u,\"%s\":%u}",
        VIVID_JSON_CONTROL_ENVELOPE_REQUEST_ID, job->request_id,
        VIVID_JSON_SCREENSHOT_DISPLAY_KEY, key,
        VIVID_JSON_SCREENSHOT_WIDTH, job->image.width,
        VIVID_JSON_SCREENSHOT_HEIGHT, job->image.height);
    return send_control_json_fd(job->client, VIVID_DISPLAY_CONTROL_SCREENSHOT, json, fd);
}

static gboolean
output_can_capture(const Output* output)
{
    return output && output->active && output->published_frame && !output->needs_renderer_rebind &&
        output->renderer_generation == vivid_producer_renderer_generation(output_renderer(output));
}

static void
screenshot_prepare_thread(GTask* task, gpointer source, gpointer data, GCancellable* cancellable)
{
    (void)source;
    (void)cancellable;
    PendingScreenshot* job = data;
    g_autoptr(GError) error = NULL;
    if (vivid_screenshot_reader_prepare(job->reader, &job->device, job->image.modifier, &error))
        g_task_return_boolean(task, TRUE);
    else
        g_task_return_error(task, g_steal_pointer(&error));
}

static void
screenshot_read_thread(GTask* task, gpointer source, gpointer data, GCancellable* cancellable)
{
    (void)source;
    (void)cancellable;
    PendingScreenshot* job = data;
    g_autoptr(GError) error = NULL;
    const gint acquire = vivid_frame_delivery_frame(job->delivery)->acquire_sync_fd;
    g_autofree guint8* pixels =
        vivid_screenshot_read_pixels(job->reader, &job->image, acquire, &error);

    /* The display can be removed, or a new wallpaper selected, during
     * readback. Only the delivery and a duplicate DMA-BUF are borrowed
     * across that boundary. Never hold the worker slot through compression. */
    close(job->image.buffers[0].planes[0].fd);
    g_clear_pointer(&job->delivery, vivid_frame_delivery_unref);
    const gint fd = pixels ? vivid_screenshot_encode_png(&job->image, pixels, &error) : -1;
    if (fd < 0)
        g_task_return_error(task, g_steal_pointer(&error));
    else
        g_task_return_int(task, fd);
}

static void
screenshot_finish(Producer* producer, gint fd, guint code, const gchar* message)
{
    PendingScreenshot* job = g_steal_pointer(&producer->screenshot);
    if (job->client) {
        const gboolean sent = fd >= 0 ? send_screenshot(job, fd) :
            send_control_error(job->client, VIVID_DISPLAY_CONTROL_GET_SCREENSHOT, code,
                               job->request_id, message);
        if (!sent)
            client_disconnect(job->client, "screenshot reply failed");
    }
    if (fd >= 0)
        close(fd);
    if (job->reader != producer->screenshot_reader)
        vivid_screenshot_reader_free(job->reader);
    g_free(job->display_key);
    g_free(job);
}

static void
screenshot_done(GObject* source, GAsyncResult* result, gpointer data)
{
    (void)source;
    g_autoptr(GError) error = NULL;
    const gint fd = g_task_propagate_int(G_TASK(result), &error);
    screenshot_finish(data, fd, VIVID_DISPLAY_ERR_CONTROL_SCREENSHOT_FAILED,
                      error ? error->message : NULL);
}

static void
screenshot_prepared(GObject* source, GAsyncResult* result, gpointer data)
{
    (void)source;
    Producer* producer = data;
    PendingScreenshot* job = producer->screenshot;
    g_autoptr(GError) error = NULL;
    if (!g_task_propagate_boolean(G_TASK(result), &error)) {
        screenshot_finish(producer, -1, VIVID_DISPLAY_ERR_CONTROL_SCREENSHOT_FAILED, error->message);
        return;
    }

    /* Only pin the latest slot once the readback device is ready. A cold
     * driver start can outlast the entire frame ring. Re-resolve the output
     * on the main context and never capture a different pool after a switch. */
    Output* output = producer_output_for_display_key(producer, job->display_key);
    if (!job->client || !output_can_capture(output) || output->output_id != job->output_id ||
        output->generation != job->generation || job->reader != producer->screenshot_reader ||
        !vivid_output_dup_published_buffer(output, &job->image)) {
        screenshot_finish(producer, -1, VIVID_DISPLAY_ERR_CONTROL_NO_FRAME,
                          "Wallpaper frame is no longer available");
        return;
    }
    job->delivery = vivid_frame_delivery_ref(output->published_frame);
    g_autoptr(GTask) task = g_task_new(NULL, NULL, screenshot_done, producer);
    g_task_set_task_data(task, job, NULL);
    g_task_run_in_thread(task, screenshot_read_thread);
}

static gboolean
handle_screenshot(Client* client, JsonObject* payload, guint64 request_id)
{
    Producer* producer = client->producer;
    const guint16 opcode = VIVID_DISPLAY_CONTROL_GET_SCREENSHOT;
    const gchar* key = vivid_json_get_string(payload, VIVID_JSON_SCREENSHOT_DISPLAY_KEY, NULL);
    if (json_object_has_member(payload, VIVID_JSON_SCREENSHOT_DISPLAY_KEY) && (!key || !*key))
        return send_control_error(client, opcode, VIVID_DISPLAY_ERR_CONTROL_INVALID, request_id,
                                  "Expected a nonempty displayKey");
    Output* output = key ? producer_output_for_display_key(producer, key) :
                           producer_primary_output(producer);
    if (key && !output)
        return send_control_error(client, opcode, VIVID_DISPLAY_ERR_OUTPUT_REJECTED, request_id,
                                  "Display is not connected");
    if (!output_can_capture(output))
        return send_control_error(client, opcode, VIVID_DISPLAY_ERR_CONTROL_NO_FRAME, request_id,
                                  "No wallpaper frame is ready on this display");
    /* Bound simultaneous staging buffers and PNG encoders independently
     * of the number of controllers connected to the display socket. */
    if (producer->screenshot)
        return send_control_error(client, opcode, VIVID_DISPLAY_ERR_CONTROL_SCREENSHOT_BUSY,
                                  request_id, "A wallpaper screenshot is in progress");

    g_autofree PendingScreenshot* job = g_new0(PendingScreenshot, 1);
    if (!vivid_producer_renderer_resolved_gpu(output_renderer(output), &job->device))
        return send_control_error(client, opcode, VIVID_DISPLAY_ERR_CONTROL_SCREENSHOT_FAILED,
                                  request_id, "No GPU available for wallpaper readback");
    if (!producer->screenshot_reader)
        producer->screenshot_reader = vivid_screenshot_reader_new();
    job->reader = producer->screenshot_reader;
    job->client = client;
    job->request_id = request_id;
    job->display_key = g_strdup(output->display_key);
    job->output_id = output->output_id;
    job->generation = output->generation;
    job->image.modifier = output->modifier;
    producer->screenshot = g_steal_pointer(&job);
    g_autoptr(GTask) task = g_task_new(NULL, NULL, screenshot_prepared, producer);
    g_task_set_task_data(task, producer->screenshot, NULL);
    g_task_run_in_thread(task, screenshot_prepare_thread);
    return TRUE;
}

static void
producer_commit_config(Producer* producer, VividConfigChanges changes, JsonObject* patch)
{
    vivid_producer_config_schedule_save(&producer->config);
    producer_relayout_outputs(producer);
    const gboolean resume = patch ? producer_reapply_window_policy(producer, patch)
                                   : changes.rebind_outputs && producer_update_window_policy(producer).resume;
    producer_apply_config_to_renderers(producer);
    if (changes.render_device_changed) {
        /* Images from the retiring device need not be importable by its
         * replacement, even when both drivers report the same modifier. */
        for (guint i = 0; i < producer->routes->len; ++i) {
            RenderRoute* route = g_ptr_array_index(producer->routes, i);
            route->switch_requested = FALSE;
            vivid_transition_cancel(route);
        }
    }
    /* The diagnostic GBM allocator borrows its original descriptor. Normal
     * wallpaper buffers belong to the workers, so the release queue can
     * follow the selected GPU without keeping the previous one open. */
    if (changes.render_device_changed && !producer->gbm_device)
        producer_open_frame_queue(producer);
    producer_sync_frame_rate_from_config(producer, "control");
    producer_apply_playback_policy(producer);

    /* Consumer capabilities describe the display GPU. The producer GPU is
     * part of each buffer generation, so a switch needs the same unbind and
     * renegotiation as a project change. Reconnecting here would tear down
     * the worker that just delivered the first frame on the new device. */
    if (changes.rebind_outputs || changes.render_device_changed || resume)
        producer_rebind_all_outputs(producer);
}

static gboolean
producer_step_playlist(Producer* producer, const Output* target)
{
    const gint64 now_usec = g_get_monotonic_time();
    /* Opening settings can trigger a focus-based pause. Refresh the shared
     * library once per tick even if all renderers are suspended. A pending
     * controller selection still owns its first frame, and paused outputs
     * retain their current wallpaper and playback cursor. */
    vivid_playlist_refresh(producer->playlist, &producer->config, now_usec);
    if (!target && (producer->pending_set_state.client || !producer->user_playing ||
                    producer->policy_paused || producer->policy_stopped))
        return FALSE;

    g_autofree gchar* clock = playlist_local_time();
    if (target && !producer_uses_clone_routes(producer))
        return vivid_playlist_step(producer->playlist, &producer->config, target->display_key,
                                   now_usec, clock, TRUE);

    g_autoptr(GPtrArray) keys = producer_playlist_keys(producer, target == NULL);
    gboolean changed = FALSE;
    for (guint i = 0; i < keys->len; ++i) {
        const gchar* key = g_ptr_array_index(keys, i);
        changed |= vivid_playlist_step(producer->playlist, &producer->config,
                                       key, now_usec, clock, target != NULL);
    }
    return changed;
}

static gboolean
producer_playlist_tick(gpointer data)
{
    Producer* producer = data;
    if (!producer->shutdown_requested && producer_registered_output_count(producer) &&
        producer_step_playlist(producer, NULL)) {
        producer_clear_renderer_startup_errors(producer);
        producer_commit_config(producer, (VividConfigChanges){ .rebind_outputs = TRUE }, NULL);
    }
    return G_SOURCE_CONTINUE;
}

static void
producer_sync_playlist(Producer* producer)
{
    if (!producer->config.change_wallpaper)
        g_clear_handle_id(&producer->playlist_timer, g_source_remove);
    else if (!producer->playlist_timer)
        producer->playlist_timer = g_timeout_add_seconds(1, producer_playlist_tick, producer);
}

static gboolean
playlist_only_patch(JsonObject* payload)
{
    JsonObjectIter iter;
    const gchar* name;
    gboolean has_setting = FALSE;
    json_object_iter_init(&iter, payload);
    while (json_object_iter_next(&iter, &name, NULL)) {
        if (g_str_equal(name, "requestId"))
            continue;
        if (!g_str_equal(name, "change-wallpaper") &&
            !g_str_equal(name, "change-wallpaper-mode") &&
            !g_str_equal(name, "change-wallpaper-interval") &&
            !g_str_equal(name, "wallpaper-metadata") &&
            !g_str_equal(name, "smart-playlists") &&
            !g_str_equal(name, "project-browser-filter-state"))
            return FALSE;
        has_setting = TRUE;
    }
    return has_setting;
}

static gboolean
handle_control(Client* client, const guint8* body, gsize body_len)
{
    if (body_len < VIVID_DISPLAY_CONTROL_HEADER_BYTES) {
        send_control_error(client,
                           0,
                           VIVID_DISPLAY_ERR_CONTROL_MALFORMED,
                           0,
                           "control frame body too small");
        return TRUE;
    }

    VividDisplayControlHeader header = {0};
    const gint decode_result =
        vivid_display_control_header_decode(body, body_len, &header);
    if (decode_result < 0) {
        send_control_error(client,
                           0,
                           VIVID_DISPLAY_ERR_CONTROL_MALFORMED,
                           0,
                           "control header decode failed");
        return TRUE;
    }

    if ((gsize)header.json_length != body_len - VIVID_DISPLAY_CONTROL_HEADER_BYTES) {
        send_control_error(client,
                           header.opcode,
                           VIVID_DISPLAY_ERR_CONTROL_MALFORMED,
                           0,
                           "control json length mismatch");
        return TRUE;
    }

    g_autoptr(JsonParser) parser = NULL;
    JsonObject* payload = parse_json_object(body + VIVID_DISPLAY_CONTROL_HEADER_BYTES,
                                            header.json_length,
                                            &parser);
    if (!payload) {
        send_control_error(client,
                           header.opcode,
                           VIVID_DISPLAY_ERR_CONTROL_MALFORMED,
                           0,
                           "control payload is not valid JSON");
        return TRUE;
    }

    const guint64 request_id = control_request_id_from_payload(payload);

    if (header.opcode == VIVID_DISPLAY_CONTROL_GET_SCREENSHOT)
        return handle_screenshot(client, payload, request_id);

    if (header.opcode == VIVID_DISPLAY_CONTROL_GET_STATE) {
        /* JSON-GLib only stores signed integers. Keep the full unsigned
         * request ID on the wire when extending the snapshot object. */
        g_autofree gchar* state = build_control_state_json(
            client->producer, vivid_json_get_boolean(payload, VIVID_JSON_CONTROL_ENVELOPE_STATUS_ONLY, FALSE));
        g_autofree gchar* json =
            g_strdup_printf("{\"requestId\":%" G_GUINT64_FORMAT ",%s",
                            request_id,
                            state + 1);
        return send_control_json(client, VIVID_DISPLAY_CONTROL_STATE_SNAPSHOT, json);
    }

    if (header.opcode == VIVID_DISPLAY_CONTROL_SET_PLAYING) {
        client->producer->user_playing =
            vivid_json_get_boolean(payload, "playing", client->producer->user_playing);
        producer_apply_playback_policy(client->producer);
        g_message("VividProducer: playback user state playing=%s",
                  client->producer->user_playing ? "true" : "false");
        send_control_ack(client, header.opcode, FALSE, request_id);
        return TRUE;
    }

    const gchar* expected = VIVID_JSON_CONTROL_ENVELOPE_IF_PLAYLIST_SERIAL;
    if (header.opcode == VIVID_DISPLAY_CONTROL_SET_STATE && json_object_has_member(payload, expected)) {
        /* A controller may be replacing the complete per-output table to edit
         * just one wallpaper. Reject a stale table before applying any part of
         * the patch, so the edit can be replayed on the latest selection. */
        guint64 serial;
        if (!vivid_json_read_uint64(json_object_get_member(payload, expected), &serial) ||
            serial != vivid_playlist_serial(client->producer->playlist))
            return send_control_error(client, header.opcode, VIVID_DISPLAY_ERR_CONTROL_PLAYLIST_CHANGED,
                                      request_id, "Playlist selection changed");
        json_object_remove_member(payload, expected);
    }
    VividConfigChanges changes = {0};
    g_autoptr(GError) apply_error = NULL;
    const gboolean next = header.opcode == VIVID_DISPLAY_CONTROL_NEXT_WALLPAPER;
    if (next) {
        const gchar* key = vivid_json_get_string(payload, "displayKey", NULL);
        if (json_object_has_member(payload, "displayKey") && (!key || !*key))
            return send_control_error(client, header.opcode, VIVID_DISPLAY_ERR_CONTROL_INVALID,
                                      request_id, "Expected a nonempty displayKey");
        Output* output = key ? producer_output_for_display_key(client->producer, key)
                             : producer_primary_output(client->producer);
        if (!output)
            return send_control_error(client, header.opcode, VIVID_DISPLAY_ERR_OUTPUT_REJECTED,
                                      request_id, "Display is not connected");
        if (!producer_step_playlist(client->producer, output)) {
            send_control_ack(client, header.opcode, FALSE, request_id);
            return TRUE;
        }
        changes.rebind_outputs = TRUE;
    } else if (!vivid_producer_config_apply_control(&client->producer->config,
                                                    header.opcode,
                                                    payload,
                                                    &changes,
                                                    &apply_error)) {
        send_control_error(client,
                           header.opcode,
                           VIVID_DISPLAY_ERR_CONTROL_INVALID,
                           request_id,
                           apply_error
                               ? apply_error->message
                               : "unsupported or invalid control request");
        return TRUE;
    }

    if (header.opcode == VIVID_DISPLAY_CONTROL_SET_STATE) {
        vivid_playlist_configure(client->producer->playlist, &client->producer->config, payload);
        producer_sync_playlist(client->producer);
        /* Library edits are independent of the current renderer. In
         * particular, a favorite click must not cancel a first-frame
         * acknowledgment or clear an existing renderer error. */
        if (playlist_only_patch(payload)) {
            vivid_producer_config_schedule_save(&client->producer->config);
            send_control_ack(client, header.opcode, TRUE, request_id);
            return TRUE;
        }
    }
    if (header.opcode == VIVID_DISPLAY_CONTROL_SET_STATE || next) {
        producer_supersede_pending_set_state(client->producer);
        producer_clear_renderer_startup_errors(client->producer);
    }

    producer_commit_config(client->producer, changes,
                           header.opcode == VIVID_DISPLAY_CONTROL_SET_STATE ? payload : NULL);
    g_message("VividProducer: control opcode=%u save=scheduled", header.opcode);

    if (header.opcode == VIVID_DISPLAY_CONTROL_SET_STATE || next) {
        /*
         * SET_STATE can replace the renderer process identity. A successful
         * config parse only records intent; the operation is complete after
         * every required route has accepted a first frame and entered ACTIVE.
         * Startup failures are reported through the same pending transaction.
         */
        client->producer->pending_set_state = (PendingSetState) { client, request_id, header.opcode };
        producer_evaluate_pending_set_state(client->producer);
    } else {
        send_control_ack(client, header.opcode, TRUE, request_id);
    }
    return TRUE;
}

static gboolean
handle_register_output(Client* client, const guint8* body, gsize body_len)
{
    g_autoptr(JsonParser) parser = NULL;
    JsonObject* object = parse_json_object(body, body_len, &parser);
    if (!object)
        return TRUE;

    const guint32 monitor_index =
        vivid_json_get_uint(object, VIVID_JSON_REGISTER_OUTPUT_MONITOR_INDEX, 0);
    const guint32 consumer_output_id =
        vivid_json_get_uint(object, VIVID_JSON_REGISTER_OUTPUT_CONSUMER_OUTPUT_ID, monitor_index + 1);
    const gint32 display_x =
        vivid_json_get_int(object, VIVID_JSON_REGISTER_OUTPUT_X, 0);
    const gint32 display_y =
        vivid_json_get_int(object, VIVID_JSON_REGISTER_OUTPUT_Y, 0);
    const guint32 width =
        vivid_json_get_uint(object, VIVID_JSON_REGISTER_OUTPUT_WIDTH, 1280);
    const guint32 height =
        vivid_json_get_uint(object, VIVID_JSON_REGISTER_OUTPUT_HEIGHT, 720);
    const gdouble scale =
        MAX(1.0, vivid_json_get_double(object, VIVID_JSON_REGISTER_OUTPUT_SCALE, 1.0));
    guint32 physical_width =
        vivid_json_get_uint(object, VIVID_JSON_REGISTER_OUTPUT_PHYSICAL_WIDTH, 0);
    guint32 physical_height =
        vivid_json_get_uint(object, VIVID_JSON_REGISTER_OUTPUT_PHYSICAL_HEIGHT, 0);
    if (physical_width == 0)
        physical_width = (guint32)MAX(1.0, floor((gdouble)width * scale + 0.5));
    if (physical_height == 0)
        physical_height = (guint32)MAX(1.0, floor((gdouble)height * scale + 0.5));
    const guint32 refresh_rate_mhz =
        vivid_json_get_uint(object, VIVID_JSON_REGISTER_OUTPUT_REFRESH_RATE_MHZ, 0);
    const gchar* desktop =
        vivid_json_get_string(object, VIVID_JSON_REGISTER_OUTPUT_DESKTOP, "");
    const gchar* display_key =
        vivid_json_get_string(object, VIVID_JSON_REGISTER_OUTPUT_DISPLAY_KEY, "");
    const gchar* display_name =
        vivid_json_get_string(object, VIVID_JSON_REGISTER_OUTPUT_DISPLAY_NAME, "");
    const guint32 layout_output_count =
        vivid_json_get_uint(object, VIVID_JSON_REGISTER_OUTPUT_LAYOUT_OUTPUT_COUNT, 0);
    if (layout_output_count > 0)
        client->declared_output_count = layout_output_count;

    if (!client->dmabuf_caps) {
        g_warning("VividProducer: refusing REGISTER_OUTPUT before dmabufCaps.version=%u",
                  VIVID_CONSUMER_DMABUF_CAPS_VERSION);
        send_display_error(client,
                           VIVID_DISPLAY_ERR_CAPS_REQUIRED,
                           FALSE,
                           "protocol error: send valid dmabufCaps.version=%u before REGISTER_OUTPUT",
                           VIVID_CONSUMER_DMABUF_CAPS_VERSION);
        return TRUE;
    }

    Output* output = output_new(client,
                                consumer_output_id,
                                monitor_index,
                                display_x,
                                display_y,
                                width,
                                height,
                                physical_width,
                                physical_height,
                                scale,
                                refresh_rate_mhz,
                                desktop,
                                display_key,
                                display_name);
    /* Plasma previously registered its instance UUID when KScreen finished
     * after the handshake. Keep that assignment if the monitor has none of
     * its own. WINDOW_STATE still uses the key supplied by the consumer. */
    const gchar* instance_id = vivid_json_get_string(object, "instanceId", NULL);
    const VividProducerConfig* config = &client->producer->config;
    if (instance_id && !vivid_producer_config_display_prefs(config, display_key) &&
        vivid_producer_config_display_prefs(config, instance_id)) {
        output->reported_display_key = output->display_key;
        output->display_key = g_strdup(instance_id);
    }
    output->register_transform =
        vivid_render_layout_transform_from_string(
            vivid_json_get_string(object, VIVID_JSON_REGISTER_OUTPUT_TRANSFORM, "normal"));
    g_ptr_array_add(client->outputs, output);
    producer_relayout_outputs(client->producer);
    producer_apply_config_to_renderers(client->producer);
    producer_apply_playback_policy(client->producer);

    GError* error = NULL;
    const gboolean waiting_for_clone_primary =
        producer_clone_route_waiting_for_primary(client->producer) && !output->route;
    if (!output->active) {
        output->memory_kind = OUTPUT_MEMORY_RENDERER_DMABUF;
        output->needs_renderer_rebind = FALSE;
        output->needs_renderer_first_frame = FALSE;
        output->renderer_generation = 0;
        g_message("VividProducer: registered inactive output=%u "
                  "consumer-output=%u display-key=%s",
                  output->output_id,
                  output->consumer_output_id,
                  output->display_key && *output->display_key ? output->display_key : "(none)");
    } else if (waiting_for_clone_primary) {
        output->memory_kind = OUTPUT_MEMORY_RENDERER_DMABUF;
        output->needs_renderer_rebind = TRUE;
        output->next_renderer_retry_time_usec = 0;
        output->renderer_generation = 0;
        g_message("VividProducer: registered pending clone output=%u "
                  "consumer-output=%u while waiting for primary-display-key=%s",
                  output->output_id,
                  output->consumer_output_id,
                  client->producer->config.primary_display_key &&
                      *client->producer->config.primary_display_key
                      ? client->producer->config.primary_display_key
                      : "(auto)");
    } else {
        output->renderer_generation = vivid_producer_renderer_generation(output_renderer(output));
        OutputRebindPrepareState prepare_state = OUTPUT_REBIND_PREPARE_FAILED;
        if (vivid_producer_renderer_prefers_dmabuf_buffers(output_renderer(output)) &&
            producer_renderer_rebind_barrier_blocks(client->producer, output)) {
            g_message("VividProducer: registered pending renderer DMA-BUF output=%u "
                      "behind output=%u rebind barrier logical=%ux%u target=%ux%u "
                      "route=%ux%u scale=%.3f",
                      output->output_id,
                      client->producer->renderer_rebind_barrier_output_id,
                      output->logical_width,
                      output->logical_height,
                      output->target_width,
                      output->target_height,
                      output->width,
                      output->height,
                      output->scale);
            output->memory_kind = OUTPUT_MEMORY_RENDERER_DMABUF;
            output->needs_renderer_rebind = TRUE;
            output->next_renderer_retry_time_usec = 0;
        } else if (!output_rebuild_buffers(client->producer,
                                           output,
                                           FALSE,
                                           &prepare_state,
                                           &error)) {
            if (vivid_producer_renderer_prefers_dmabuf_buffers(output_renderer(output))) {
                if (prepare_state == OUTPUT_REBIND_PREPARE_NOT_READY)
                    producer_set_renderer_rebind_barrier(client->producer, output);
                else
                    producer_clear_renderer_rebind_barrier(client->producer, output);
                g_message("VividProducer: registered pending renderer DMA-BUF output=%u "
                          "logical=%ux%u target=%ux%u route=%ux%u scale=%.3f refresh=%u: %s",
                          output->output_id,
                          output->logical_width,
                          output->logical_height,
                          output->target_width,
                          output->target_height,
                          output->width,
                          output->height,
                          output->scale,
                          output->refresh_rate_mhz,
                          error ? error->message : "renderer buffers are not ready yet");
                g_clear_error(&error);
                output->memory_kind = OUTPUT_MEMORY_RENDERER_DMABUF;
                output->needs_renderer_rebind = TRUE;
                output->next_renderer_retry_time_usec = 0;
                output->renderer_generation = vivid_producer_renderer_generation(output_renderer(output));
            } else {
                g_warning("VividProducer: failed to allocate DMA-BUF output buffer: %s",
                          error ? error->message : "unknown buffer allocation error");
                g_ptr_array_remove(client->outputs, output);
                producer_relayout_outputs(client->producer);
                g_autofree gchar* message =
                    g_strdup_printf("failed to allocate DMA-BUF output buffer: %s",
                                    error ? error->message : "unknown buffer allocation error");
                send_display_error(client,
                                   VIVID_DISPLAY_ERR_BUFFER_ALLOC_FAILED,
                                   FALSE,
                                   "%s",
                                   message);
                g_clear_error(&error);
                return TRUE;
            }
        } else {
            producer_clear_renderer_rebind_barrier(client->producer, output);
            output->needs_renderer_rebind = FALSE;
            if (output->memory_kind == OUTPUT_MEMORY_RENDERER_DMABUF)
                output->needs_renderer_first_frame = TRUE;
        }
    }

    g_message("VividProducer: registered monitor=%u consumer-output=%u output=%u "
              "logical=%ux%u target=%ux%u route=%ux%u scale=%.3f refresh=%u "
              "pos=%d,%d desktop=%s display-key=%s display=%s",
              monitor_index,
              consumer_output_id,
              output->output_id,
              output->logical_width,
              output->logical_height,
              output->target_width,
              output->target_height,
              output->width,
              output->height,
              output->scale,
              output->refresh_rate_mhz,
              output->display_x,
              output->display_y,
              output->desktop && *output->desktop ? output->desktop : "(unknown)",
              output->display_key && *output->display_key ? output->display_key : "(none)",
              output->display_name && *output->display_name ? output->display_name : "(unnamed)");

    send_output_accepted(client, output);
    if (!output->active) {
        return TRUE;
    }
    if (output->n_buffers > 0 && !send_bind_with_config(client, output)) {
        return FALSE;
    }

    producer_sync_route_frame_sources(client->producer);

    client_evaluate_window_policy(client);

    return TRUE;
}

static Output*
client_find_output(Client* client, guint32 output_id, guint32 consumer_output_id)
{
    for (guint i = 0; client && i < client->outputs->len; i++) {
        Output* output = g_ptr_array_index(client->outputs, i);
        if (output_id != 0 && output->output_id == output_id)
            return output;
        if (output_id == 0 &&
            consumer_output_id != 0 &&
            output->consumer_output_id == consumer_output_id)
            return output;
    }
    return NULL;
}

static gboolean
output_update_string(JsonObject* object, const gchar* key, gchar** field)
{
    const gchar* value = vivid_json_get_string(object, key, *field);
    if (g_strcmp0(*field, value) == 0)
        return FALSE;

    g_free(*field);
    *field = g_strdup(value);
    return TRUE;
}

/* Return whether routing or the metadata sent with BIND_BUFFERS changed.
 * Position, names and presentation transforms do not affect the buffer pool. */
static gboolean
output_update_from_json(Output* output, JsonObject* object)
{
    const guint32 old_consumer_output_id = output->consumer_output_id;
    const guint32 old_monitor_index = output->monitor_index;
    const guint32 old_logical_width = output->logical_width;
    const guint32 old_logical_height = output->logical_height;
    const guint32 old_target_width = output->target_width;
    const guint32 old_target_height = output->target_height;
    const gdouble old_scale = output->scale;
    const guint32 old_refresh_rate_mhz = output->refresh_rate_mhz;

    output->monitor_index =
        vivid_json_get_uint(object, VIVID_JSON_UPDATE_OUTPUT_MONITOR_INDEX, output->monitor_index);
    if (json_object_has_member(object, VIVID_JSON_UPDATE_OUTPUT_CONSUMER_OUTPUT_ID)) {
        output->consumer_output_id =
            vivid_json_get_uint(object, VIVID_JSON_UPDATE_OUTPUT_CONSUMER_OUTPUT_ID, output->consumer_output_id);
    }
    output->display_x =
        vivid_json_get_int(object, VIVID_JSON_UPDATE_OUTPUT_X, output->display_x);
    output->display_y =
        vivid_json_get_int(object, VIVID_JSON_UPDATE_OUTPUT_Y, output->display_y);
    output->logical_width =
        CLAMP(vivid_json_get_uint(object, VIVID_JSON_UPDATE_OUTPUT_WIDTH, output->logical_width),
              1u,
              OUTPUT_MAX_DIMENSION);
    output->logical_height =
        CLAMP(vivid_json_get_uint(object, VIVID_JSON_UPDATE_OUTPUT_HEIGHT, output->logical_height),
              1u,
              OUTPUT_MAX_DIMENSION);
    output->scale =
        MAX(1.0, vivid_json_get_double(object, VIVID_JSON_UPDATE_OUTPUT_SCALE, output->scale));

    guint32 physical_width =
        vivid_json_get_uint(object, VIVID_JSON_UPDATE_OUTPUT_PHYSICAL_WIDTH, 0);
    guint32 physical_height =
        vivid_json_get_uint(object, VIVID_JSON_UPDATE_OUTPUT_PHYSICAL_HEIGHT, 0);
    if (physical_width == 0 &&
        (json_object_has_member(object, VIVID_JSON_UPDATE_OUTPUT_WIDTH) ||
         json_object_has_member(object, VIVID_JSON_UPDATE_OUTPUT_SCALE))) {
        physical_width =
            (guint32)MAX(1.0, floor((gdouble)output->logical_width * output->scale + 0.5));
    }
    if (physical_height == 0 &&
        (json_object_has_member(object, VIVID_JSON_UPDATE_OUTPUT_HEIGHT) ||
         json_object_has_member(object, VIVID_JSON_UPDATE_OUTPUT_SCALE))) {
        physical_height =
            (guint32)MAX(1.0, floor((gdouble)output->logical_height * output->scale + 0.5));
    }
    if (physical_width != 0)
        output->target_width = CLAMP(physical_width, 1u, OUTPUT_MAX_DIMENSION);
    if (physical_height != 0)
        output->target_height = CLAMP(physical_height, 1u, OUTPUT_MAX_DIMENSION);

    output->refresh_rate_mhz =
        vivid_json_get_uint(object,
                            VIVID_JSON_UPDATE_OUTPUT_REFRESH_RATE_MHZ,
                            output->refresh_rate_mhz);
    output_update_string(object, VIVID_JSON_UPDATE_OUTPUT_DESKTOP, &output->desktop);
    output_update_string(object, VIVID_JSON_UPDATE_OUTPUT_DISPLAY_NAME, &output->display_name);
    const gboolean key_changed =
        output_update_string(object, VIVID_JSON_UPDATE_OUTPUT_DISPLAY_KEY, &output->display_key);
    if (key_changed)
        g_clear_pointer(&output->reported_display_key, g_free);
    if (json_object_has_member(object, VIVID_JSON_UPDATE_OUTPUT_TRANSFORM)) {
        output->register_transform = vivid_render_layout_transform_from_string(
            vivid_json_get_string(object, VIVID_JSON_UPDATE_OUTPUT_TRANSFORM, "normal"));
    }

    return key_changed ||
        old_consumer_output_id != output->consumer_output_id ||
        old_monitor_index != output->monitor_index ||
        old_logical_width != output->logical_width ||
        old_logical_height != output->logical_height ||
        old_target_width != output->target_width ||
        old_target_height != output->target_height ||
        old_scale != output->scale ||
        old_refresh_rate_mhz != output->refresh_rate_mhz;
}

static gboolean
handle_update_output(Client* client, const guint8* body, gsize body_len)
{
    g_autoptr(JsonParser) parser = NULL;
    JsonObject* object = parse_json_object(body, body_len, &parser);
    if (!object) {
        send_display_error(client,
                           VIVID_DISPLAY_ERR_UPDATE_OUTPUT_INVALID,
                           FALSE,
                           "UPDATE_OUTPUT payload is not valid JSON");
        return TRUE;
    }

    const guint32 output_id =
        vivid_json_get_uint(object, VIVID_JSON_UPDATE_OUTPUT_OUTPUT_ID, 0);
    const guint32 update_monitor_index =
        vivid_json_get_uint(object, VIVID_JSON_UPDATE_OUTPUT_MONITOR_INDEX, G_MAXUINT32);
    const guint32 update_consumer_output_id =
        vivid_json_get_uint(object, VIVID_JSON_UPDATE_OUTPUT_CONSUMER_OUTPUT_ID, 0);
    const guint32 consumer_output_id =
        update_consumer_output_id != 0
            ? update_consumer_output_id
            : (update_monitor_index != G_MAXUINT32 ? update_monitor_index + 1 : 0);
    Output* output = client_find_output(client, output_id, consumer_output_id);
    if (!output) {
        send_display_error(client,
                           VIVID_DISPLAY_ERR_UPDATE_OUTPUT_INVALID,
                           FALSE,
                           "UPDATE_OUTPUT target not found output=%u consumer-output=%u",
                           output_id,
                           consumer_output_id);
        return TRUE;
    }

    const guint32 previous_transform = output->register_transform;
    const gboolean was_active = output->active;
    const gboolean reconfigure = output_update_from_json(output, object);
    if (reconfigure) {
        producer_relayout_outputs(client->producer);
        producer_apply_config_to_renderers(client->producer);
        producer_apply_playback_policy(client->producer);
        client_evaluate_window_policy(client);
        if (was_active && !output->active)
            producer_rebind_all_outputs(client->producer);
    } else if (output->route && output->register_transform != previous_transform &&
               output_apply_layout(output, output->route)) {
        output_resync_config(output);
    }

    g_message("VividProducer: updated output=%u consumer-output=%u reconfigure=%s "
              "active=%s route-id=%u needs-rebind=%s monitor=%u "
              "logical=%ux%u target=%ux%u route=%ux%u scale=%.3f refresh=%u "
              "pos=%d,%d desktop=%s display-key=%s display=%s",
              output->output_id,
              output->consumer_output_id,
              reconfigure ? "true" : "false",
              output->active ? "true" : "false",
              output->route ? output->route->route_id : 0,
              output->needs_renderer_rebind ? "true" : "false",
              output->monitor_index,
              output->logical_width,
              output->logical_height,
              output->target_width,
              output->target_height,
              output->width,
              output->height,
              output->scale,
              output->refresh_rate_mhz,
              output->display_x,
              output->display_y,
              output->desktop && *output->desktop ? output->desktop : "(unknown)",
              output->display_key && *output->display_key ? output->display_key : "(none)",
              output->display_name && *output->display_name
                  ? output->display_name
                  : "(unnamed)");
    return TRUE;
}

static gboolean
handle_pointer_event(Client* client, guint16 opcode, const guint8* body, gsize body_len)
{
    guint32 event_output_id = body_len >= 4 ? vivid_display_codec_read_u32(body) : 0;
    gdouble pointer_x = 0.0;
    gdouble pointer_y = 0.0;
    guint32 button = 0;
    guint32 button_state = 0;
    gdouble axis_dx = 0.0;
    gdouble axis_dy = 0.0;
    uint64_t ignored_time = 0;

    if (opcode == VIVID_DISPLAY_REQ_POINTER_MOTION &&
        body_len == VIVID_DISPLAY_POINTER_MOTION_BODY_BYTES &&
        vivid_display_pointer_motion_body_read(body,
                                                body_len,
                                                &event_output_id,
                                                &pointer_x,
                                                &pointer_y,
                                                &ignored_time) < 0) {
        return TRUE;
    }

    if (opcode == VIVID_DISPLAY_REQ_POINTER_BUTTON &&
        body_len == VIVID_DISPLAY_POINTER_BUTTON_BODY_BYTES &&
        vivid_display_pointer_button_body_read(body,
                                                body_len,
                                                &event_output_id,
                                                &pointer_x,
                                                &pointer_y,
                                                &button,
                                                &button_state,
                                                &ignored_time) < 0) {
        return TRUE;
    }

    if (opcode == VIVID_DISPLAY_REQ_POINTER_AXIS &&
        body_len == VIVID_DISPLAY_POINTER_AXIS_BODY_BYTES) {
        guint32 axis_source = 0;
        if (vivid_display_pointer_axis_body_read(body,
                                                  body_len,
                                                  &event_output_id,
                                                  &pointer_x,
                                                  &pointer_y,
                                                  &axis_dx,
                                                  &axis_dy,
                                                  &axis_source,
                                                  &ignored_time) < 0)
            return TRUE;
    }

    Output* event_output = NULL;
    for (guint i = 0; i < client->outputs->len; i++) {
        Output* output = g_ptr_array_index(client->outputs, i);
        if (output->output_id == event_output_id) {
            event_output = output;
            break;
        }
    }
    if (event_output && !event_output->active)
        return TRUE;
    VividProducerRenderer* renderer =
        event_output ? output_renderer(event_output) : client->producer->renderer;
    if (!renderer)
        return TRUE;

    if (event_output) {
        vivid_render_layout_display_point_to_texture(&event_output->layout,
                                                     pointer_x,
                                                     pointer_y,
                                                     &pointer_x,
                                                     &pointer_y);
    }

    if (opcode == VIVID_DISPLAY_REQ_POINTER_MOTION &&
        body_len == VIVID_DISPLAY_POINTER_MOTION_BODY_BYTES) {
        vivid_producer_renderer_pointer_motion(renderer, pointer_x, pointer_y);
        return TRUE;
    }

    if (opcode == VIVID_DISPLAY_REQ_POINTER_BUTTON &&
        body_len == VIVID_DISPLAY_POINTER_BUTTON_BODY_BYTES) {
        vivid_producer_renderer_pointer_motion(renderer, pointer_x, pointer_y);
        vivid_producer_renderer_pointer_button(renderer,
                                                button,
                                                button_state == VIVID_DISPLAY_BUTTON_PRESSED);
        g_debug("VividProducer: pointer button output=%u button=%u state=%u",
                event_output_id,
                button,
                button_state);
        return TRUE;
    }

    if (opcode == VIVID_DISPLAY_REQ_POINTER_AXIS &&
        body_len == VIVID_DISPLAY_POINTER_AXIS_BODY_BYTES) {
        vivid_producer_renderer_pointer_motion(renderer, pointer_x, pointer_y);
        vivid_producer_renderer_pointer_axis(renderer, axis_dx, axis_dy);
        return TRUE;
    }

    g_warning("VividProducer: invalid pointer event opcode=%u body-len=%" G_GSIZE_FORMAT,
              opcode,
              body_len);
    return TRUE;
}

static gboolean
handle_hello(Client* client, const guint8* body, gsize body_len)
{
    g_autoptr(JsonParser) parser = NULL;
    JsonObject* object = parse_json_object(body, body_len, &parser);
    if (!object)
        return client_protocol_error(client,
                                     VIVID_DISPLAY_ERR_HELLO_REQUIRED,
                                     "HELLO payload must be a JSON object");

    const gchar* protocol =
        vivid_json_get_string(object, VIVID_JSON_HELLO_PROTOCOL, NULL);
    if (g_strcmp0(protocol, VIVID_DISPLAY_PROTOCOL_NAME) != 0) {
        return client_protocol_error(client,
                                     VIVID_DISPLAY_ERR_PROTO_NAME_MISMATCH,
                                     "HELLO protocol mismatch got='%s' expected='%s'",
                                     protocol ? protocol : "(missing)",
                                     VIVID_DISPLAY_PROTOCOL_NAME);
    }

    guint64 version = 0;
    if (!vivid_json_read_uint64(json_object_get_member(object, VIVID_JSON_HELLO_VERSION), &version) ||
        version < VIVID_DISPLAY_PROTOCOL_MIN_SUPPORTED ||
        version > VIVID_DISPLAY_PROTOCOL_VERSION) {
        send_display_error(client,
                           VIVID_DISPLAY_ERR_VERSION_UNSUPPORTED,
                           TRUE,
                           "HELLO version unsupported got=%" G_GUINT64_FORMAT
                           " supported=%u..%u",
                           version,
                           VIVID_DISPLAY_PROTOCOL_MIN_SUPPORTED,
                           VIVID_DISPLAY_PROTOCOL_VERSION);
        return FALSE;
    }

    const gchar* role_text =
        vivid_json_get_string(object, VIVID_JSON_HELLO_ROLE, NULL);
    if (!client_role_supported(role_text)) {
        return client_protocol_error(client,
                                     VIVID_DISPLAY_ERR_HELLO_REQUIRED,
                                     "HELLO role is missing or unsupported: %s",
                                     role_text ? role_text : "(missing)");
    }

    client->negotiated_version =
        (guint32)MIN(version, (guint64)VIVID_DISPLAY_PROTOCOL_VERSION);
    const gchar* client_name =
        vivid_json_get_string(object, VIVID_JSON_HELLO_CLIENT_NAME, "(unknown)");
    client->protocol_state = CLIENT_PROTOCOL_READY;
    g_message("VividProducer: client hello name=%s role=%s protocol=%s version=%"
              G_GUINT64_FORMAT " negotiated=%u",
              client_name,
              role_text,
              protocol,
              version,
              client->negotiated_version);
    return send_welcome(client, client->negotiated_version);
}

static gboolean
handle_consumer_caps(Client* client, const guint8* body, gsize body_len)
{
    g_autoptr(JsonParser) parser = NULL;
    JsonObject* object = parse_json_object(body, body_len, &parser);
    if (!object)
        return TRUE;

    g_autoptr(GError) parse_error = NULL;
    g_clear_pointer(&client->dmabuf_caps, vivid_consumer_dmabuf_caps_free);
    client->dmabuf_caps = vivid_consumer_dmabuf_caps_parse(object, &parse_error);
    if (!client->dmabuf_caps) {
        g_warning("VividProducer: rejected consumer caps: %s",
                  parse_error ? parse_error->message : "unknown caps parse error");
        send_display_error(client,
                           VIVID_DISPLAY_ERR_CAPS_INVALID,
                           FALSE,
                           "%s",
                           parse_error ? parse_error->message
                                       : "invalid consumer DMA-BUF caps");
        return TRUE;
    }
    const VividConsumerDmaBufCaps* caps = client->dmabuf_caps;
    VividFrameSync sync;
    const guint32 available = vivid_frame_queue_sync_caps(client->producer->frame_queue);
    if (!vivid_frame_sync_negotiate(available, caps->peer_caps.sync_caps, &sync)) {
        send_display_error(client, VIVID_DISPLAY_ERR_CAPS_INVALID, FALSE,
                           "no common frame sync mode (producer=0x%x consumer=0x%x); "
                           "without DRM syncobjs the consumer needs acquire-ready and sync-file-release",
                           available, caps->peer_caps.sync_caps);
        g_clear_pointer(&client->dmabuf_caps, vivid_consumer_dmabuf_caps_free);
        return TRUE;
    }
    g_message("VividProducer: default frame sync acquire=sync-file%s release=%s",
              sync.acquire_ready ? "/ready" : "",
              sync.release == VIVID_DMABUF_SYNC_CAP_SYNC_FILE_RELEASE ? "sync-file" : "drm-syncobj");
    g_message("VividProducer: consumer caps backend=%s probe=%s render-node=%s "
              "drm-render=%u:%u extentMax=%ux%u fourccs=%u modifiers=%u "
              "implicit-linear=%u hints=[host-visible:%s device-local:%s "
              "implicit-linear:%s] skips-external-only=%s",
              caps->backend && *caps->backend ? caps->backend : "(unknown)",
              caps->probe && *caps->probe ? caps->probe : "(unknown)",
              caps->render_node && *caps->render_node ? caps->render_node : "(unknown)",
              caps->peer_caps.identity.drm_render_major,
              caps->peer_caps.identity.drm_render_minor,
              caps->peer_caps.extent_max_w,
              caps->peer_caps.extent_max_h,
              caps->fourccs->len,
              caps->modifiers->len,
              caps->implicit_linear_fourccs->len,
              (caps->peer_caps.memory_hints & VIVID_DMABUF_MEMORY_HINT_HOST_VISIBLE) ? "true" : "false",
              (caps->peer_caps.memory_hints & VIVID_DMABUF_MEMORY_HINT_DEVICE_LOCAL) ? "true" : "false",
              (caps->peer_caps.memory_hints & VIVID_DMABUF_MEMORY_HINT_LINEAR_ONLY_RESERVED) ? "true" : "false",
              caps->skips_external_only_modifiers ? "true" : "false");

    for (guint i = 0; i < client->outputs->len; i++) {
        Output* output = g_ptr_array_index(client->outputs, i);
        output->needs_renderer_rebind = TRUE;
        output->next_renderer_retry_time_usec = 0;
    }
    for (guint i = 0; i < client->outputs->len; i++) {
        Output* output = g_ptr_array_index(client->outputs, i);
        if (producer_renderer_rebind_barrier_blocks(client->producer, output))
            break;
        const OutputRebindResult result = client_rebind_output(client, output);
        if (result == OUTPUT_REBIND_RESULT_NOT_READY)
            break;
    }

    return TRUE;
}

static gboolean
handle_bind_failed(Client* client, const guint8* body, gsize body_len)
{
    if (!client->dmabuf_caps) {
        g_warning("VividProducer: ignoring BIND_FAILED before valid dmabufCaps.version=%u",
                  VIVID_CONSUMER_DMABUF_CAPS_VERSION);
        send_display_error(client,
                           VIVID_DISPLAY_ERR_CAPS_REQUIRED,
                           FALSE,
                           "protocol error: BIND_FAILED requires prior dmabufCaps.version=%u",
                           VIVID_CONSUMER_DMABUF_CAPS_VERSION);
        return TRUE;
    }

    g_autoptr(JsonParser) parser = NULL;
    JsonObject* object = parse_json_object(body, body_len, &parser);
    if (!object)
        return TRUE;

    guint64 raw_fourcc = 0;
    guint64 modifier = DRM_FORMAT_MOD_LINEAR;
    guint64 generation = 0;
    const gboolean have_fourcc =
        vivid_json_read_uint64(json_object_get_member(object, VIVID_JSON_BIND_FAILED_FOURCC), &raw_fourcc);
    const gboolean have_modifier =
        vivid_json_read_uint64(json_object_get_member(object, VIVID_JSON_BIND_FAILED_MODIFIER), &modifier);
    const gboolean have_generation =
        vivid_json_read_uint64(json_object_get_member(object, VIVID_JSON_BIND_FAILED_GENERATION), &generation);
    if (modifier == DRM_FORMAT_MOD_INVALID)
        modifier = DRM_FORMAT_MOD_LINEAR;

    const guint32 output_id = vivid_json_get_uint(object, VIVID_JSON_BIND_FAILED_OUTPUT_ID, 0);
    const guint32 reason = vivid_json_get_uint(object, VIVID_JSON_BIND_FAILED_REASON, 0);
    const gchar* message = vivid_json_get_string(object, VIVID_JSON_BIND_FAILED_MESSAGE, "");

    if (!have_fourcc ||
        !have_modifier ||
        raw_fourcc == 0 ||
        raw_fourcc > G_MAXUINT32) {
        g_warning("VividProducer: invalid BIND_FAILED payload fourcc=%" G_GUINT64_FORMAT
                  " modifier=0x%016" G_GINT64_MODIFIER "x output=%u generation=%"
                  G_GUINT64_FORMAT " message=%s",
                  raw_fourcc,
                  (guint64)modifier,
                  output_id,
                  generation,
                  message && *message ? message : "(none)");
        send_display_error(client,
                           VIVID_DISPLAY_ERR_BIND_FAILED_INVALID,
                           FALSE,
                           "invalid BIND_FAILED payload");
        return TRUE;
    }

    /*
     * BIND_FAILED is a generation-scoped import verdict. Consumers can still be
     * processing an old BIND_BUFFERS message while the producer has already
     * switched to a newer generation; treating that stale verdict as a live
     * blacklist entry would poison the next negotiation and can create an
     * unnecessary retry loop.
     */
    gboolean targets_live_output = FALSE;
    gboolean saw_matching_output = FALSE;
    for (guint i = 0; i < client->outputs->len; i++) {
        Output* output = g_ptr_array_index(client->outputs, i);
        if (output_id != 0 && output->output_id != output_id)
            continue;
        saw_matching_output = TRUE;
        if (!have_generation || generation == output->generation) {
            /* The temporary images are allocated by the compositor. An
             * import failure here says nothing about the worker's own
             * pool, even though both use the same format and modifier. */
            if (output->transition_bound && output->route) {
                g_message("VividProducer: transition bind rejected for output=%u, "
                          "returning to worker buffers", output->output_id);
                if (!output->needs_renderer_rebind &&
                    !vivid_producer_renderer_is_waiting_for_unbind(output->route->renderer))
                    vivid_transition_finish(output->route);
                return TRUE;
            }
            targets_live_output = TRUE;
            break;
        }
    }

    if (!targets_live_output) {
        g_message("VividProducer: ignoring stale BIND_FAILED output=%u generation=%"
                  G_GUINT64_FORMAT " fourcc=0x%08x modifier=0x%016"
                  G_GINT64_MODIFIER
                  "x reason=%u matching-output=%s message=%s",
                  output_id,
                  generation,
                  (guint32)raw_fourcc,
                  (guint64)modifier,
                  reason,
                  saw_matching_output ? "true" : "false",
                  message && *message ? message : "(none)");
        return TRUE;
    }

    const guint32 fourcc = (guint32)raw_fourcc;
    const gboolean inserted =
        vivid_dmabuf_peer_caps_blacklist_modifier(&client->dmabuf_caps->peer_caps,
                                                  fourcc,
                                                  modifier);
    g_message("VividProducer: consumer BIND_FAILED output=%u generation=%"
              G_GUINT64_FORMAT " fourcc=0x%08x "
              "modifier=0x%016" G_GINT64_MODIFIER "x reason=%u [%s] inserted-blacklist=%s "
              "message=%s",
              output_id,
              generation,
              fourcc,
              (guint64)modifier,
              reason,
              vivid_display_bind_failed_reason_name(reason)
                  ? vivid_display_bind_failed_reason_name(reason)
                  : "UNKNOWN",
              inserted ? "true" : "false",
              message && *message ? message : "(none)");

    for (guint i = 0; i < client->outputs->len; i++) {
        Output* output = g_ptr_array_index(client->outputs, i);
        if (output_id != 0 && output->output_id != output_id)
            continue;
        if (have_generation && output->generation != generation)
            continue;
        output->needs_renderer_rebind = TRUE;
        output->next_renderer_retry_time_usec = 0;

        if (output->memory_kind == OUTPUT_MEMORY_RENDERER_DMABUF) {
            /*
             * A worker-owned pool has one immutable negotiation contract. Once
             * the consumer rejects that contract, asking the same worker for a
             * different modifier only compares the request with its existing
             * pool and misclassifies every remaining tuple as unsupported.
             * Retire the rejected worker through the route-wide UNBIND barrier;
             * its replacement will negotiate once against the updated peer
             * blacklist and publish a pool matching the next usable tuple.
             *
             * This runs ahead of the Vulkan-initialization rebind barrier on
             * purpose. That barrier only serializes cap probing of *other*
             * outputs; it must not defer retiring this pool, otherwise the
             * frame tick later re-enters client_rebind_output() against the
             * still-bound worker and reproduces the blacklist cascade.
             */
            g_autoptr(GError) invalidate_error = NULL;
            g_autofree gchar* invalidate_reason =
                g_strdup_printf("consumer rejected output=%u generation=%"
                                G_GUINT64_FORMAT " fourcc=0x%08x modifier=0x%016"
                                G_GINT64_MODIFIER "x",
                                output->output_id,
                                output->generation,
                                fourcc,
                                (guint64)modifier);
            if (!vivid_producer_renderer_invalidate_dmabuf_pool(
                    output_renderer(output),
                    invalidate_reason,
                    &invalidate_error)) {
                g_warning("VividProducer: could not retire rejected renderer pool "
                          "route=%u output=%u: %s",
                          output->route ? output->route->route_id : 0,
                          output->output_id,
                          invalidate_error ? invalidate_error->message : "unknown error");
            }
            continue;
        }

        if (producer_renderer_rebind_barrier_blocks(client->producer, output))
            break;

        const OutputRebindResult result = client_rebind_output(client, output);
        if (result == OUTPUT_REBIND_RESULT_FAILED) {
            g_autofree gchar* error =
                g_strdup_printf("BIND_FAILED retry has no usable DMA-BUF scheme for output=%u "
                                "after blacklisting fourcc=0x%08x modifier=0x%016"
                                G_GINT64_MODIFIER "x",
                                output->output_id,
                                fourcc,
                                (guint64)modifier);
            send_display_error(client,
                               VIVID_DISPLAY_ERR_NO_DMABUF_SCHEME,
                               FALSE,
                               "%s",
                               error);
        } else if (result == OUTPUT_REBIND_RESULT_NOT_READY) {
            break;
        }
    }

    return TRUE;
}

static gboolean
handle_unbind_done(Client* client, const guint8* body, gsize body_len)
{
    g_autoptr(JsonParser) parser = NULL;
    JsonObject* object = parse_json_object(body, body_len, &parser);
    if (!object)
        return TRUE;

    guint64 generation = 0;
    vivid_json_read_uint64(json_object_get_member(object, VIVID_JSON_UNBIND_DONE_GENERATION), &generation);
    const guint32 output_id = vivid_json_get_uint(object, VIVID_JSON_UNBIND_DONE_OUTPUT_ID, 0);
    const VividUnbindAckResult ack_result =
        vivid_unbind_ack_tracker_ack(&client->unbind_acks, output_id, generation);
    if (ack_result == VIVID_UNBIND_ACK_RESULT_MATCHED) {
        g_message("VividProducer: consumer UNBIND_DONE matched output=%u generation=%"
                  G_GUINT64_FORMAT " remaining=%u",
                  output_id,
                  generation,
                  vivid_unbind_ack_tracker_count(&client->unbind_acks));

        // A warm handoff may already have committed a different generation.
        // Only a matching, still-bound pool can advance a quiesced worker.
        for (guint i = 0; i < client->outputs->len; i++) {
            Output* output = g_ptr_array_index(client->outputs, i);
            if (!output || output->output_id != output_id ||
                output->generation != generation || !output->route ||
                !vivid_producer_renderer_is_waiting_for_unbind(output->route->renderer))
                continue;

            output_release_buffers(output);
            route_schedule_worker_progress(output->route);
            break;
        }
    } else {
        g_message("VividProducer: consumer UNBIND_DONE stale/unknown output=%u "
                  "generation=%" G_GUINT64_FORMAT " pending=%u",
                  output_id,
                  generation,
                  vivid_unbind_ack_tracker_count(&client->unbind_acks));
    }

    return TRUE;
}

static gboolean
handle_frame(Client* client, guint16 opcode, const guint8* body, gsize body_len)
{
    if (client->protocol_state == CLIENT_PROTOCOL_EXPECT_HELLO &&
        opcode != VIVID_DISPLAY_REQ_HELLO) {
        return client_protocol_error(client,
                                     VIVID_DISPLAY_ERR_HELLO_REQUIRED,
                                     "first request must be HELLO, got opcode=%u",
                                     opcode);
    }
    if (client->protocol_state == CLIENT_PROTOCOL_READY &&
        opcode == VIVID_DISPLAY_REQ_HELLO) {
        return client_protocol_error(client,
                                     VIVID_DISPLAY_ERR_DUPLICATE_HELLO,
                                     "duplicate HELLO is not allowed");
    }

    switch (opcode) {
    case VIVID_DISPLAY_REQ_HELLO:
        return handle_hello(client, body, body_len);
    case VIVID_DISPLAY_REQ_REGISTER_OUTPUT:
        return handle_register_output(client, body, body_len);
    case VIVID_DISPLAY_REQ_UPDATE_OUTPUT:
        return handle_update_output(client, body, body_len);
    case VIVID_DISPLAY_REQ_CONSUMER_CAPS:
        return handle_consumer_caps(client, body, body_len);
    case VIVID_DISPLAY_REQ_WINDOW_STATE:
        return handle_window_state(client, body, body_len);
    case VIVID_DISPLAY_REQ_MEDIA_STATE:
        return handle_media_state(client, body, body_len);
    case VIVID_DISPLAY_REQ_AUDIO_SAMPLES:
        return TRUE;
    case VIVID_DISPLAY_REQ_AUDIO_SAMPLES_BIN:
        return handle_audio_samples_bin(client, body, body_len);
    case VIVID_DISPLAY_REQ_CONTROL:
        return handle_control(client, body, body_len);
    case VIVID_DISPLAY_REQ_BIND_FAILED:
        return handle_bind_failed(client, body, body_len);
    case VIVID_DISPLAY_REQ_UNBIND_DONE:
        return handle_unbind_done(client, body, body_len);
    case VIVID_DISPLAY_REQ_POINTER_MOTION:
    case VIVID_DISPLAY_REQ_POINTER_BUTTON:
    case VIVID_DISPLAY_REQ_POINTER_AXIS:
        return handle_pointer_event(client, opcode, body, body_len);
    case VIVID_DISPLAY_REQ_BYE:
        return FALSE;
    default:
        g_debug("VividProducer: ignored request opcode=%u", opcode);
        return TRUE;
    }
}

static gboolean
client_fd_ready(gint fd, GIOCondition condition, gpointer user_data)
{
    Client* client = user_data;

    /* A controller can close immediately after its last request. Read all
     * complete frames even when the socket reports IN and HUP together. */
    while ((condition & G_IO_IN) && !(condition & G_IO_NVAL)) {
        const gint result = vivid_display_recv_frame_nonblocking(fd, &client->recv_state);
        if (result == VIVID_DISPLAY_CODEC_FRAME_NEED_IO)
            return G_SOURCE_CONTINUE;
        if (result != VIVID_DISPLAY_CODEC_FRAME_DONE) {
            if (result != -ECONNRESET)
                g_warning("VividProducer: client protocol error: %s", g_strerror(-result));
            break;
        }

        const gboolean keep = handle_frame(client,
                                           client->recv_state.opcode,
                                           client->recv_state.body,
                                           client->recv_state.body_len);
        vivid_display_recv_state_clear(&client->recv_state);
        if (!keep)
            break;
    }

    client->source_id = 0;
    client_free(client);
    return G_SOURCE_REMOVE;
}

static Client*
client_new(Producer* producer, gint fd)
{
    Client* client = g_new0(Client, 1);
    client->producer = producer;
    client->fd = fd;
    client->outputs = g_ptr_array_new_with_free_func((GDestroyNotify)output_free);
    vivid_unbind_ack_tracker_init(&client->unbind_acks);
    g_queue_init(&client->outbox);
    client->negotiated_version = VIVID_DISPLAY_PROTOCOL_VERSION;
    vivid_display_recv_state_init(&client->recv_state);
    set_fd_nonblocking(fd);

    /*
     * Pointer input reaches the scene renderer through this same client socket.
     * The display frame clock is intentionally high priority so FRAME_READY
     * cadence stays stable, but leaving the socket reader at GLib's default
     * priority lets steady frame ticks repeatedly run before pending pointer
     * packets. Under fast mouse movement that turns parallax into a queue of
     * stale positions. Keep socket reads at the frame-clock priority so input
     * and presentation progress together instead of one starving the other.
     */
    GSource* source = g_unix_fd_source_new(fd,
                                           G_IO_IN | G_IO_HUP | G_IO_ERR | G_IO_NVAL);
    g_source_set_priority(source, CLIENT_SOCKET_SOURCE_PRIORITY);
    g_source_set_callback(source, G_SOURCE_FUNC(client_fd_ready), client, NULL);
    g_source_set_name(source, "vivid-producer-client-socket");
    client->source_id = g_source_attach(source, NULL);
    g_source_unref(source);
    g_ptr_array_add(producer->clients, client);
    return client;
}

static void
client_free(Client* client)
{
    if (!client)
        return;

    Producer* producer = client->producer;
    if (producer) {
        if (producer->pending_set_state.client == client)
            producer->pending_set_state.client = NULL;
        if (producer->screenshot && producer->screenshot->client == client)
            producer->screenshot->client = NULL;
        for (guint i = 0; i < producer->clients->len; i++) {
            if (g_ptr_array_index(producer->clients, i) == client) {
                g_ptr_array_remove_index_fast(producer->clients, i);
                break;
            }
        }
    }

    if (client->source_id != 0)
        g_source_remove(client->source_id);
    if (client->write_source_id != 0)
        g_source_remove(client->write_source_id);

    client_outbox_clear(client);
    vivid_display_recv_state_clear(&client->recv_state);
    vivid_consumer_dmabuf_caps_free(client->dmabuf_caps);
    vivid_unbind_ack_tracker_clear(&client->unbind_acks);
    g_clear_pointer(&client->cached_window_facts_json, json_object_unref);
    const gboolean had_outputs = client->outputs->len > 0;
    g_ptr_array_unref(client->outputs);
    if (producer && had_outputs) {
        /* A disconnected consumer will never send a final window-state event.
         * Drop its votes before a reconnect can inherit a pause or stop. */
        if (producer->shutdown_requested)
            producer_apply_playback_policy(producer);
        else
            producer_refresh_window_policy(producer, TRUE);
        producer_prune_unused_routes(producer);
        producer_sync_route_frame_sources(producer);
    }
    if (client->fd >= 0)
        close(client->fd);

    g_message("VividProducer: client disconnected");
    g_free(client);
}

static gboolean
producer_accept_ready(gint fd, GIOCondition condition, gpointer user_data)
{
    Producer* producer = user_data;

    if ((condition & (G_IO_HUP | G_IO_ERR | G_IO_NVAL)) != 0)
        return G_SOURCE_REMOVE;

    for (;;) {
        const gint client_fd = accept4(fd, NULL, NULL, SOCK_CLOEXEC | SOCK_NONBLOCK);
        if (client_fd < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK)
                return G_SOURCE_CONTINUE;
            if (errno == EINTR)
                continue;
            g_warning("VividProducer: accept failed: %s", g_strerror(errno));
            return G_SOURCE_CONTINUE;
        }

        client_new(producer, client_fd);
        g_message("VividProducer: client connected");
    }
}

static gboolean
producer_start(Producer* producer)
{
    g_autofree gchar* socket_dir = g_path_get_dirname(producer->socket_path);
    if (g_mkdir_with_parents(socket_dir, 0700) < 0) {
        g_warning("VividProducer: failed to create socket dir %s: %s",
                  socket_dir,
                  g_strerror(errno));
        return FALSE;
    }

    g_clear_pointer(&producer->lock_path, g_free);
    producer->lock_path = g_strdup_printf("%s.lock", producer->socket_path);
    producer->lock_fd = open(producer->lock_path, O_CREAT | O_RDWR | O_CLOEXEC, 0600);
    if (producer->lock_fd < 0) {
        g_warning("VividProducer: failed to open singleton lock %s: %s",
                  producer->lock_path,
                  g_strerror(errno));
        return FALSE;
    }
    if (flock(producer->lock_fd, LOCK_EX | LOCK_NB) < 0) {
        const gint lock_error = errno;
        g_warning("VividProducer: another producer already owns %s: %s",
                  producer->socket_path,
                  g_strerror(lock_error));
        close(producer->lock_fd);
        producer->lock_fd = -1;
        return FALSE;
    }

    unlink(producer->socket_path);

    producer->listen_fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (producer->listen_fd < 0) {
        g_warning("VividProducer: socket failed: %s", g_strerror(errno));
        return FALSE;
    }

    struct sockaddr_un address;
    memset(&address, 0, sizeof(address));
    address.sun_family = AF_UNIX;
    if (strlen(producer->socket_path) >= sizeof(address.sun_path)) {
        g_warning("VividProducer: socket path is too long: %s", producer->socket_path);
        return FALSE;
    }
    g_strlcpy(address.sun_path, producer->socket_path, sizeof(address.sun_path));

    if (bind(producer->listen_fd, (struct sockaddr*)&address, sizeof(address)) < 0) {
        g_warning("VividProducer: bind %s failed: %s",
                  producer->socket_path,
                  g_strerror(errno));
        return FALSE;
    }
    producer->socket_bound = TRUE;

    if (listen(producer->listen_fd, 16) < 0) {
        g_warning("VividProducer: listen failed: %s", g_strerror(errno));
        return FALSE;
    }

    producer->accept_source_id =
        g_unix_fd_add(producer->listen_fd,
                      G_IO_IN | G_IO_HUP | G_IO_ERR | G_IO_NVAL,
                      producer_accept_ready,
                      producer);

    g_message("VividProducer: listening at %s fps=%u interval=%" G_GUINT64_FORMAT "us",
              producer->socket_path,
              producer->fps,
              producer_frame_interval_usec(producer));
    return TRUE;
}

static void
producer_stop_accepting(Producer* producer)
{
    if (producer->accept_source_id != 0) {
        g_source_remove(producer->accept_source_id);
        producer->accept_source_id = 0;
    }

    if (producer->listen_fd >= 0) {
        close(producer->listen_fd);
        producer->listen_fd = -1;
    }

    if (producer->socket_bound && producer->socket_path) {
        unlink(producer->socket_path);
        producer->socket_bound = FALSE;
    }
}

static gboolean
producer_has_live_renderer_workers(Producer* producer)
{
    if (!producer)
        return FALSE;
    if (vivid_producer_renderer_has_live_worker(producer->renderer))
        return TRUE;

    for (guint i = 0; producer->routes && i < producer->routes->len; i++) {
        RenderRoute* route = g_ptr_array_index(producer->routes, i);
        if (route && route->owns_renderer &&
            vivid_producer_renderer_has_live_worker(route->renderer)) {
            return TRUE;
        }
    }
    return FALSE;
}

static void
producer_maybe_finish_shutdown(Producer* producer)
{
    if (!producer || !producer->shutdown_requested ||
        producer_has_live_renderer_workers(producer)) {
        return;
    }

    const gdouble elapsed_ms = producer->shutdown_started_usec > 0
        ? (gdouble)(g_get_monotonic_time() - producer->shutdown_started_usec) / 1000.0
        : 0.0;
    g_message("VividProducer: all renderer workers reaped; daemon shutdown transaction "
              "complete elapsed-ms=%.3f",
              elapsed_ms);
    g_main_loop_quit(producer->loop);
}

static void
producer_begin_shutdown(Producer* producer)
{
    if (!producer || producer->shutdown_requested)
        return;

    producer->shutdown_requested = TRUE;
    producer->shutdown_started_usec = g_get_monotonic_time();
    g_message("VividProducer: daemon shutdown requested; draining clients and renderer workers");

    /*
     * Keep the singleton lock until every supervised process has been reaped,
     * but stop accepting display traffic before detaching current outputs.
     * client_free() then drives each now-unused route through the same policy,
     * QUIESCE, empty UNBIND barrier, SHUTDOWN, and pidfd path used at runtime.
     */
    producer_stop_accepting(producer);
    while (producer->clients->len > 0)
        client_free(g_ptr_array_index(producer->clients, 0));
    vivid_producer_config_flush_save(&producer->config);
    producer_maybe_finish_shutdown(producer);
}

static void
producer_stop(Producer* producer)
{
    while (producer->clients->len > 0)
        client_free(g_ptr_array_index(producer->clients, 0));

    producer_stop_accepting(producer);

    if (producer->lock_fd >= 0) {
        flock(producer->lock_fd, LOCK_UN);
        close(producer->lock_fd);
        producer->lock_fd = -1;
    }
    g_clear_pointer(&producer->lock_path, g_free);

    vivid_producer_config_flush_save(&producer->config);
}

static gboolean
quit_on_signal(gpointer user_data)
{
    Producer* producer = user_data;
    producer_begin_shutdown(producer);
    return G_SOURCE_REMOVE;
}

int
main(int argc, char** argv)
{
    /*
     * Renderer and display transports are independently supervised sockets.
     * Ignoring SIGPIPE keeps a peer exit inside the explicit GLib lifecycle
     * transaction where pidfd/socket errors can be logged with route identity.
     */
    struct sigaction ignore_sigpipe = { .sa_handler = SIG_IGN };
    sigemptyset(&ignore_sigpipe.sa_mask);
    if (sigaction(SIGPIPE, &ignore_sigpipe, NULL) < 0) {
        g_printerr("VividProducer: failed to ignore SIGPIPE: %s\n", g_strerror(errno));
        return 1;
    }

    g_autofree gchar* socket_path = NULL;
    g_autofree gchar* config_path = NULL;
    g_autofree gchar* renderer_registry_root = NULL;
    gint cli_fps = 0;

    GOptionEntry entries[] = {
        {"socket", 0, 0, G_OPTION_ARG_FILENAME, &socket_path,
         "Unix socket path", "PATH"},
        {"config", 0, 0, G_OPTION_ARG_FILENAME, &config_path,
         "Producer JSON config path", "PATH"},
        {"fps", 0, 0, G_OPTION_ARG_INT, &cli_fps,
         "Frame-ready notification rate", "FPS"},
        {"renderer-registry", 0, 0, G_OPTION_ARG_FILENAME,
         &renderer_registry_root,
         "Renderer manifest root", "PATH"},
        {0},
    };

    g_autoptr(GError) error = NULL;
    g_autoptr(GOptionContext) context = g_option_context_new("- Vivid display producer");
    g_option_context_add_main_entries(context, entries, NULL);
    if (!g_option_context_parse(context, &argc, &argv, &error)) {
        g_printerr("VividProducer: %s\n", error->message);
        return 1;
    }
    if (!renderer_registry_root || !*renderer_registry_root) {
        g_printerr("VividProducer: --renderer-registry is required\n");
        return 1;
    }

    VividRendererRegistry* registry = vivid_renderer_registry_load(renderer_registry_root, &error);
    if (!registry) {
        g_printerr("VividProducer: renderer registry load failed: %s\n", error->message);
        return 1;
    }

    if (!socket_path)
        socket_path = default_socket_path();
    Producer producer = {
        .socket_path = socket_path,
        .renderer_registry = registry,
        .lock_fd = -1,
        .listen_fd = -1,
        .render_fd = -1,
        .fps = DEFAULT_FPS,
        .next_output_id = 1,
        .user_playing = TRUE,
    };

    producer.clients = g_ptr_array_new();
    producer.routes = g_ptr_array_new_with_free_func((GDestroyNotify)render_route_free);

    vivid_producer_config_init(&producer.config, config_path);
    vivid_producer_config_load(&producer.config);
    vivid_producer_config_save(&producer.config);
    if (cli_fps > 0)
        producer_set_frame_rate(&producer, (guint)cli_fps, "cli");
    else
        producer_sync_frame_rate_from_config(&producer, "config");
    g_message("VividProducer: config path %s", producer.config.config_path);

    producer.renderer = vivid_producer_renderer_new(producer.renderer_registry,
                                                    "root");
    const VividGpuDeviceList* devices = vivid_producer_renderer_gpu_devices(producer.renderer);
    g_autofree gchar* missing_extension =
        devices && devices->n_devices == 0 ? missing_flatpak_nvidia_extension() : NULL;
    producer.missing_nvidia_extension = missing_extension;
    if (missing_extension) {
        g_warning("VividProducer: no usable Vulkan GPU. Flatpak did not mount %s "
                  "for the running NVIDIA driver. Run 'flatpak update' on the host "
                  "and restart Vivid.", missing_extension);
    }
    /* Keep a configured project dormant until at least one route is attached. */
    producer_apply_playback_policy(&producer);
    producer_apply_config_to_renderers(&producer);

    producer.loop = g_main_loop_new(NULL, FALSE);
    producer.playlist = vivid_playlist_new();
    producer_sync_playlist(&producer);

    const gboolean started = producer_open_frame_queue(&producer) && producer_start(&producer);
    if (started) {
        g_unix_signal_add(SIGINT, quit_on_signal, &producer);
        g_unix_signal_add(SIGTERM, quit_on_signal, &producer);
        g_main_loop_run(producer.loop);
    }

    g_clear_handle_id(&producer.playlist_timer, g_source_remove);
    producer_stop(&producer);
    vivid_playlist_free(producer.playlist);
    while (producer.screenshot)
        g_main_context_iteration(NULL, TRUE);
    vivid_transition_drain();
    producer_close_frame_queue(&producer, TRUE);
    g_clear_pointer(&producer.routes, g_ptr_array_unref);
    vivid_producer_renderer_free(producer.renderer);
    vivid_renderer_registry_free(producer.renderer_registry);
    g_main_loop_unref(producer.loop);
    g_clear_pointer(&producer.clients, g_ptr_array_unref);
    vivid_producer_config_clear(&producer.config);
    return started ? 0 : 1;
}
