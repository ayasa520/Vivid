#include "vivid_scene_producer.h"
#include "../../renderer_api/vivid_scene_asset_sources.h"

#include "vivid_renderer_frame_pump.h"
#include "vivid_renderer_host.h"
#include "vivid_renderer_worker_common.h"
#include "Utils/Logging.h"

#include <gio/gio.h>
#include <json-glib/json-glib.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <optional>
#include <string>

namespace {

struct SceneWorker {
    VividRendererWorkerCommon common {};
    bool common_initialized { false };
    VividSceneProducer* producer { nullptr };
    VividSceneProducerBufferSet pool {};
    GThread* frame_thread { nullptr };
    GMutex backend_lock;
    VividRendererFramePump pump;
    bool playing { true };
    bool muted { false };
    double volume { 1.0 };
    double render_scale { 1.0 };
    int content_fit { 1 };
    int fps { 30 };
    bool gfx_reflections { true };
    int gfx_volumetrics { 2 };
    int gfx_shadows { 2 };
    int gfx_postprocessing { 1 };
    int gfx_antialiasing { 1 };
    int gfx_texture_resolution { 0 };
    int video_upscale {};
    int image_upscale {};
    bool use_library_shaders { false };
    std::optional<std::string> assets_directory;
};

void scene_frame_event(gpointer user_data);

bool json_int_member(JsonObject* object, const char* name, int& value)
{
    if (!json_object_has_member(object, name))
        return true;
    JsonNode* node = json_object_get_member(object, name);
    if (!JSON_NODE_HOLDS_VALUE(node) ||
        json_node_get_value_type(node) != G_TYPE_INT64) {
        return false;
    }
    value = static_cast<int>(json_node_get_int(node));
    return true;
}

bool json_bool_member(JsonObject* object, const char* name, bool& value)
{
    if (!json_object_has_member(object, name))
        return true;
    JsonNode* node = json_object_get_member(object, name);
    if (!JSON_NODE_HOLDS_VALUE(node) ||
        json_node_get_value_type(node) != G_TYPE_BOOLEAN) {
        return false;
    }
    value = json_node_get_boolean(node);
    return true;
}

bool apply_settings_json(SceneWorker* worker,
                         const char* json,
                         bool allow_properties,
                         GError** error)
{
    if (!json || !*json)
        return true;
    g_autoptr(JsonParser) parser = json_parser_new();
    if (!json_parser_load_from_data(parser, json, -1, error))
        return false;
    JsonNode* root = json_parser_get_root(parser);
    if (!JSON_NODE_HOLDS_OBJECT(root)) {
        g_set_error_literal(error,
                            G_IO_ERROR,
                            G_IO_ERROR_INVALID_DATA,
                            "scene runtime settings must be a JSON object");
        return false;
    }
    JsonObject* object = json_node_get_object(root);
    int fps = worker->fps;
    int content_fit = worker->content_fit;
    bool gfx_reflections = worker->gfx_reflections;
    int gfx_volumetrics = worker->gfx_volumetrics;
    int gfx_shadows = worker->gfx_shadows;
    int gfx_postprocessing = worker->gfx_postprocessing;
    int gfx_antialiasing = worker->gfx_antialiasing;
    int gfx_texture_resolution = worker->gfx_texture_resolution;
    int video_upscale = worker->video_upscale;
    int image_upscale = worker->image_upscale;
    auto* source = json_object_get_member(object, "scene-shader-source");
    auto* directory = json_object_get_member(object, "scene-assets-directory");
    if (source && (!JSON_NODE_HOLDS_VALUE(source) ||
                   json_node_get_value_type(source) != G_TYPE_STRING ||
                   !vivid_scene_valid_shader_source(json_node_get_string(source)))) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                            "scene-shader-source must be builtin or library");
        return false;
    }
    if (directory && (!JSON_NODE_HOLDS_VALUE(directory) ||
                      json_node_get_value_type(directory) != G_TYPE_STRING ||
                      (*json_node_get_string(directory) &&
                       !g_path_is_absolute(json_node_get_string(directory))))) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                            "scene-assets-directory must be empty or an absolute path");
        return false;
    }
    if (!json_int_member(object, "fps", fps) ||
        !json_int_member(object, "content-fit", content_fit) ||
        !json_bool_member(object, "gfx-reflections", gfx_reflections) ||
        !json_int_member(object, "gfx-volumetrics", gfx_volumetrics) ||
        !json_int_member(object, "gfx-shadows", gfx_shadows) ||
        !json_int_member(object, "gfx-postprocessing", gfx_postprocessing) ||
        !json_int_member(object, "gfx-antialiasing", gfx_antialiasing) ||
        !json_int_member(object, "gfx-texture-resolution", gfx_texture_resolution) ||
        !json_int_member(object, "scene-video-upscale", video_upscale) ||
        !json_int_member(object, "scene-image-upscale", image_upscale) ||
        video_upscale < 0 || video_upscale > VIVID_UPSCALE_MODE_MAX ||
        image_upscale < 0 || image_upscale > VIVID_UPSCALE_MODE_MAX ||
        fps < 5 || fps > 240 || content_fit < 1 || content_fit > 3 ||
        gfx_volumetrics < 0 || gfx_volumetrics > 4 ||
        gfx_shadows < 0 || gfx_shadows > 4 ||
        gfx_postprocessing < 0 || gfx_postprocessing > 3 ||
        gfx_antialiasing < 0 || gfx_antialiasing > 3 ||
        gfx_texture_resolution < 0 || gfx_texture_resolution > 2) {
        g_set_error_literal(error,
                            G_IO_ERROR,
                            G_IO_ERROR_INVALID_DATA,
                            "scene runtime settings are outside their declared ranges");
        return false;
    }
    worker->fps = fps;
    worker->content_fit = content_fit;
    worker->gfx_reflections = gfx_reflections;
    worker->gfx_volumetrics = gfx_volumetrics;
    worker->gfx_shadows = gfx_shadows;
    worker->gfx_postprocessing = gfx_postprocessing;
    worker->gfx_antialiasing = gfx_antialiasing;
    worker->gfx_texture_resolution = gfx_texture_resolution;
    worker->video_upscale = video_upscale;
    worker->image_upscale = image_upscale;
    if (source)
        worker->use_library_shaders = g_strcmp0(json_node_get_string(source), "library") == 0;
    if (directory)
        worker->assets_directory = json_node_get_string(directory);
    if (allow_properties && json_object_has_member(object, "user-properties")) {
        JsonNode* properties = json_object_get_member(object, "user-properties");
        g_autofree gchar* serialized = json_to_string(properties, FALSE);
        g_free(worker->common.properties_json);
        worker->common.properties_json = g_steal_pointer(&serialized);
    }
    return true;
}

bool configure_scene(SceneWorker* worker, GError** error)
{
    g_mutex_lock(&worker->backend_lock);
    vivid_scene_producer_set_upscale(worker->producer, worker->video_upscale, worker->image_upscale);
    vivid_scene_producer_set_assets(worker->producer, worker->use_library_shaders,
                                    worker->assets_directory ? worker->assets_directory->c_str()
                                                             : nullptr);
    const gboolean configured = vivid_scene_producer_configure(
        worker->producer,
        worker->common.project_path,
        worker->common.properties_json,
        worker->muted,
        worker->volume,
        worker->content_fit,
        worker->fps,
        worker->gfx_reflections,
        worker->gfx_volumetrics,
        worker->gfx_shadows,
        worker->gfx_postprocessing,
        worker->gfx_antialiasing,
        worker->gfx_texture_resolution,
        worker->common.gpu.selector,
        &worker->common.gpu);
    if (configured)
        vivid_scene_producer_set_playing(worker->producer, worker->playing);
    g_mutex_unlock(&worker->backend_lock);
    if (!configured) {
        g_set_error(error,
                    G_IO_ERROR,
                    G_IO_ERROR_FAILED,
                    "scene backend rejected project '%s'",
                    worker->common.project_path);
        return false;
    }
    return true;
}

bool publish_scene_caps(SceneWorker* worker,
                        guint64 request_id,
                        GError** error)
{
    const VividGpuDevice& gpu = worker->common.gpu;
    if (gpu.scene_dmabuf_n_caps == 0) {
        g_set_error_literal(error,
                            G_IO_ERROR,
                            G_IO_ERROR_FAILED,
                            "resolved GPU returned no Scene DMA-BUF capabilities");
        return false;
    }

    /*
     * Keep modifier ownership at the renderer-process boundary. Worker-common
     * has already enumerated the exact render node from INIT and rejected a
     * deviceUUID mismatch, so these cached tuples describe the same physical
     * device that SceneWallpaper will receive during configure and pool
     * creation. vivid_gpu_devices also filters every tuple by the Vulkan image
     * features required by the Scene producer before it reaches this point.
     *
     * This restores the historical in-process contract and follows waywallen's
     * pool model: the renderer publishes immutable capabilities from its own
     * resolved GPU, the daemon selects an exact tuple, and the renderer creates
     * that tuple when handling NEGOTIATE_BUFFERS. Calling the Scene module's
     * pre-pool query here would collapse the declaration to LINEAR because the
     * module deliberately cannot inspect its internal Vulkan device until the
     * negotiated pool is created.
     */
    VividRendererWorkerFormatCap caps[VIVID_GPU_DEVICE_DMABUF_CAPS_MAX] {};
    for (guint32 i = 0; i < gpu.scene_dmabuf_n_caps; i++) {
        caps[i] = {
            .fourcc = gpu.scene_dmabuf_caps[i].fourcc,
            .modifier = gpu.scene_dmabuf_caps[i].modifier,
            .plane_count = gpu.scene_dmabuf_caps[i].plane_count,
        };
    }
    const guint32 memory_hints = vivid_gpu_device_has_scene_modifiers(&gpu)
        ? VIVID_RENDERER_MEMORY_HINT_DEVICE_LOCAL
        : VIVID_RENDERER_MEMORY_HINT_HOST_VISIBLE;
    LOG_INFO("VividSceneRenderer: publishing %u GPU-filtered DMA-BUF capabilities "
              "render-node=%s memory-hints=0x%x",
              gpu.scene_dmabuf_n_caps,
              worker->common.gpu.selector,
              memory_hints);
    return vivid_renderer_worker_common_publish_handshake(
        &worker->common,
        request_id,
        caps,
        gpu.scene_dmabuf_n_caps,
        memory_hints,
        VIVID_RENDERER_COLOR_CAP_SRGB |
            VIVID_RENDERER_COLOR_CAP_RANGE_LIMITED |
            VIVID_RENDERER_COLOR_CAP_ALPHA_STRAIGHT,
        VIVID_RENDERER_RELAY_MODE_SHADOW_COPY,
        8192,
        8192,
        VIVID_SCENE_PRODUCER_MAX_BUFFERS,
        VIVID_SCENE_PRODUCER_MAX_BUFFERS,
        error);
}

void scene_load_error(const gchar* message, gpointer user_data)
{
    vivid_renderer_host_report_error(static_cast<VividRendererHost*>(user_data),
                                     VIVID_RENDERER_ERROR_BACKEND_INIT,
                                     VIVID_RENDERER_STAGE_BACKEND_INIT,
                                     message);
}

gboolean scene_initialize(VividRendererHost* host,
                          const VividRendererHostInit* init,
                          guint64 request_id,
                          gpointer backend_data,
                          GError** error)
{
    auto* worker = static_cast<SceneWorker*>(backend_data);
    g_mutex_init(&worker->backend_lock);
    worker->playing =
        (init->playback_flags & VIVID_RENDERER_PLAYBACK_FLAG_PLAYING) != 0;
    vivid_renderer_frame_pump_init(&worker->pump, worker->playing);
    worker->muted =
        (init->playback_flags & VIVID_RENDERER_PLAYBACK_FLAG_MUTED) != 0;
    worker->volume = std::clamp(static_cast<double>(init->volume), 0.0, 1.0);
    worker->render_scale = std::max(1.0, static_cast<double>(init->scale));
    worker->fps = std::clamp(static_cast<int>(std::lround(init->fps)), 5, 240);

    if (!vivid_renderer_worker_common_init(&worker->common, host, init, error))
        return FALSE;
    worker->common_initialized = true;
    if (!apply_settings_json(worker,
                             worker->common.settings_json,
                             false,
                             error)) {
        return FALSE;
    }
    worker->producer = vivid_scene_producer_new();
    if (!worker->producer) {
        g_set_error_literal(error,
                            G_IO_ERROR,
                            G_IO_ERROR_NO_SPACE,
                            "scene backend allocation failed");
        return FALSE;
    }
    const VividRendererReleaseGate gate =
        vivid_renderer_worker_common_release_gate(&worker->common);
    vivid_scene_producer_set_release_gate(worker->producer, &gate);
    vivid_scene_producer_set_load_error_callback(worker->producer, scene_load_error, host);
    vivid_scene_producer_set_frame_callback(worker->producer,
                                            scene_frame_event,
                                            worker);
    if (!configure_scene(worker, error))
        return FALSE;
    return publish_scene_caps(worker, request_id, error);
}

VividSceneProducerDmaBufMemoryPreference memory_preference(
    VividRendererMemorySource source)
{
    return source == VIVID_RENDERER_MEMORY_SOURCE_GPU_NATIVE
        ? VIVID_SCENE_PRODUCER_DMABUF_MEMORY_DEVICE_LOCAL
        : VIVID_SCENE_PRODUCER_DMABUF_MEMORY_HOST_VISIBLE;
}

bool prepare_scene_pool(SceneWorker* worker,
                        const VividRendererWorkerNegotiation& negotiation,
                        GError** error)
{
    vivid_scene_producer_buffer_set_clear(&worker->pool);
    const VividSceneProducerDmaBufRequest request {
        .fourcc = negotiation.fourcc,
        .modifier = negotiation.modifier,
        .plane_count = negotiation.plane_count,
        .require_modifier = TRUE,
        .memory_preference = memory_preference(negotiation.memory_source),
    };
    const gint64 deadline = g_get_monotonic_time() +
        static_cast<gint64>(VIVID_RENDERER_LIFECYCLE_INIT_TIMEOUT_MS) * 1000;
    while (g_get_monotonic_time() < deadline) {
        g_mutex_lock(&worker->backend_lock);
        const gboolean prepared = vivid_scene_producer_prepare_buffers_with_request(
            worker->producer,
            negotiation.width,
            negotiation.height,
            worker->render_scale,
            &request,
            &worker->pool);
        const VividSceneProducerDmaBufPrepareStatus status =
            vivid_scene_producer_get_last_dmabuf_prepare_status(worker->producer);
        g_mutex_unlock(&worker->backend_lock);
        if (prepared)
            return true;
        if (status == VIVID_SCENE_PRODUCER_DMABUF_PREPARE_UNSUPPORTED) {
            g_set_error(error,
                        G_IO_ERROR,
                        G_IO_ERROR_NOT_SUPPORTED,
                        "scene cannot create a Vulkan DMA-BUF pool for %ux%u modifier=0x%016"
                        G_GINT64_MODIFIER "x",
                        negotiation.width,
                        negotiation.height,
                        negotiation.modifier);
            return false;
        }
        g_usleep(static_cast<gulong>(VIVID_RENDERER_BACKEND_READY_POLL_INTERVAL_MS) *
                  1000u);
    }
    g_set_error(error,
                G_IO_ERROR,
                G_IO_ERROR_TIMED_OUT,
                "scene DMA-BUF pool did not become ready for %ux%u modifier=0x%016"
                G_GINT64_MODIFIER "x",
                negotiation.width,
                negotiation.height,
                negotiation.modifier);
    return false;
}

void scene_frame_event(gpointer user_data)
{
    auto* worker = static_cast<SceneWorker*>(user_data);
    vivid_renderer_frame_pump_notify(&worker->pump);
}

gpointer scene_frame_thread(gpointer user_data)
{
    auto* worker = static_cast<SceneWorker*>(user_data);
    // The render thread already enforces the scene FPS. A second clock
    // would let an empty poll delay a completed slot by an entire frame.
    while (vivid_renderer_frame_pump_wait(&worker->pump, 0, 0)) {
        VividSceneProducerFrame frame {};
        frame.acquire_sync_fd = -1;
        g_mutex_lock(&worker->backend_lock);
        const gboolean ready =
            vivid_scene_producer_next_frame(worker->producer, &frame);
        const auto upscale = vivid_scene_producer_frame_upscale_status(worker->producer);
        g_mutex_unlock(&worker->backend_lock);
        if (ready) {
            g_autoptr(GError) error = nullptr;
            if (!vivid_renderer_worker_common_publish_frame(
                    &worker->common,
                    frame.buffer_index,
                    frame.target_time_usec,
                    &frame.acquire_sync_fd,
                    &error)) {
                g_warning("VividSceneRenderer: frame publish stopped: %s",
                          error->message);
                vivid_renderer_frame_pump_stop(&worker->pump);
                break;
            }
            vivid_renderer_worker_common_report_upscale(&worker->common, upscale);
        }
    }
    return nullptr;
}

void stop_frame_thread(SceneWorker* worker)
{
    vivid_renderer_frame_pump_stop(&worker->pump);
    if (worker->frame_thread) {
        g_thread_join(worker->frame_thread);
        worker->frame_thread = nullptr;
    }
}

gboolean scene_negotiate(VividRendererHost* host,
                         const VividRendererPacket* packet,
                         gpointer backend_data,
                         GError** error)
{
    (void)host;
    auto* worker = static_cast<SceneWorker*>(backend_data);
    stop_frame_thread(worker);
    VividRendererWorkerNegotiation negotiation {};
    if (!vivid_renderer_worker_common_parse_negotiation(packet,
                                                        &negotiation,
                                                        error) ||
        negotiation.memory_source ==
            VIVID_RENDERER_MEMORY_SOURCE_DMABUF_HEAP_RESERVED ||
        !prepare_scene_pool(worker, negotiation, error)) {
        return FALSE;
    }
    if (!vivid_renderer_worker_common_publish_pool(&worker->common,
                                                   packet->header.request_id,
                                                   &negotiation,
                                                   &worker->pool,
                                                   TRUE,
                                                   error)) {
        return FALSE;
    }
    vivid_renderer_frame_pump_start(&worker->pump);
    worker->frame_thread =
        g_thread_new("vivid-scene-ipc", scene_frame_thread, worker);
    g_mutex_lock(&worker->backend_lock);
    vivid_scene_producer_request_frame(worker->producer, "worker-first-frame");
    g_mutex_unlock(&worker->backend_lock);
    return TRUE;
}

bool parse_runtime_json(const VividRendererPacket* packet, gchar** out_json)
{
    const guint32 length = vivid_renderer_wire_read_u32(
        packet->payload + VIVID_RENDERER_SET_RUNTIME_SETTINGS_JSON_LENGTH_OFFSET);
    *out_json = g_strndup(
        reinterpret_cast<const gchar*>(packet->payload) +
            VIVID_RENDERER_SET_RUNTIME_FIXED_BYTES,
        length);
    return true;
}

gboolean scene_runtime(VividRendererHost* host,
                       const VividRendererPacket* packet,
                       gpointer backend_data,
                       GError** error)
{
    (void)host;
    auto* worker = static_cast<SceneWorker*>(backend_data);
    switch (packet->header.opcode) {
    case VIVID_RENDERER_MSG_SET_RUNTIME: {
        g_autofree gchar* json = nullptr;
        parse_runtime_json(packet, &json);
        if (!apply_settings_json(worker, json, true, error) ||
            !configure_scene(worker, error))
            return FALSE;
        break;
    }
    case VIVID_RENDERER_MSG_SET_PLAYBACK: {
        const guint32 playing = vivid_renderer_wire_read_u32(
            packet->payload + VIVID_RENDERER_SET_PLAYBACK_PLAYING_OFFSET);
        const guint32 muted = vivid_renderer_wire_read_u32(
            packet->payload + VIVID_RENDERER_SET_PLAYBACK_MUTED_OFFSET);
        const float volume = vivid_renderer_wire_read_f32(
            packet->payload + VIVID_RENDERER_SET_PLAYBACK_VOLUME_OFFSET);
        if (playing > 1 || muted > 1 || !std::isfinite(volume) ||
            volume < 0.0f || volume > 1.0f) {
            g_set_error_literal(error,
                                G_IO_ERROR,
                                G_IO_ERROR_INVALID_DATA,
                                "SET_PLAYBACK contains invalid scene state");
            return FALSE;
        }
        worker->playing = playing != 0;
        worker->muted = muted != 0;
        worker->volume = volume;
        if (!configure_scene(worker, error))
            return FALSE;
        vivid_renderer_frame_pump_set_playing(&worker->pump, worker->playing);
        break;
    }
    case VIVID_RENDERER_MSG_SET_MEDIA_STATE: {
        const guint32 length = vivid_renderer_wire_read_u32(
            packet->payload +
                VIVID_RENDERER_SET_MEDIA_STATE_MEDIA_STATE_JSON_LENGTH_OFFSET);
        g_autofree gchar* json = g_strndup(
            reinterpret_cast<const gchar*>(packet->payload) +
                VIVID_RENDERER_SET_MEDIA_STATE_FIXED_BYTES,
            length);
        g_mutex_lock(&worker->backend_lock);
        vivid_scene_producer_set_media_state_json(worker->producer, json);
        g_mutex_unlock(&worker->backend_lock);
        break;
    }
    case VIVID_RENDERER_MSG_SET_AUDIO_SAMPLES: {
        gfloat samples[VIVID_RENDERER_MAX_AUDIO_SAMPLES];
        const guint32 count =
            vivid_renderer_worker_common_read_audio_samples(packet, samples, error);
        if (count == 0)
            return FALSE;
        g_mutex_lock(&worker->backend_lock);
        vivid_scene_producer_set_audio_samples_f32(worker->producer, samples, count);
        g_mutex_unlock(&worker->backend_lock);
        break;
    }
    case VIVID_RENDERER_MSG_POINTER_MOTION: {
        const double x = vivid_renderer_wire_read_f64(
            packet->payload + VIVID_RENDERER_POINTER_MOTION_X_OFFSET);
        const double y = vivid_renderer_wire_read_f64(
            packet->payload + VIVID_RENDERER_POINTER_MOTION_Y_OFFSET);
        g_mutex_lock(&worker->backend_lock);
        vivid_scene_producer_set_pointer_motion(worker->producer, x, y);
        g_mutex_unlock(&worker->backend_lock);
        break;
    }
    case VIVID_RENDERER_MSG_POINTER_BUTTON: {
        const guint32 button = vivid_renderer_wire_read_u32(
            packet->payload + VIVID_RENDERER_POINTER_BUTTON_BUTTON_OFFSET);
        const guint32 state = vivid_renderer_wire_read_u32(
            packet->payload + VIVID_RENDERER_POINTER_BUTTON_STATE_OFFSET);
        if (state > 1) {
            g_set_error_literal(error,
                                G_IO_ERROR,
                                G_IO_ERROR_INVALID_DATA,
                                "POINTER_BUTTON contains an invalid state");
            return FALSE;
        }
        g_mutex_lock(&worker->backend_lock);
        vivid_scene_producer_set_pointer_button(worker->producer,
                                                button,
                                                state != 0);
        g_mutex_unlock(&worker->backend_lock);
        break;
    }
    default:
        g_set_error_literal(error,
                            G_IO_ERROR,
                            G_IO_ERROR_NOT_SUPPORTED,
                            "scene renderer does not support this runtime opcode");
        return FALSE;
    }
    return TRUE;
}

gboolean scene_quiesce(VividRendererHost* host,
                       gpointer backend_data,
                       GError** error)
{
    (void)host;
    (void)error;
    auto* worker = static_cast<SceneWorker*>(backend_data);
    stop_frame_thread(worker);
    g_mutex_lock(&worker->backend_lock);
    if (worker->producer)
        vivid_scene_producer_set_playing(worker->producer, FALSE);
    g_mutex_unlock(&worker->backend_lock);
    return TRUE;
}

void scene_shutdown(VividRendererHost* host, gpointer backend_data)
{
    (void)host;
    auto* worker = static_cast<SceneWorker*>(backend_data);
    stop_frame_thread(worker);
    if (worker->producer) {
        g_mutex_lock(&worker->backend_lock);
        vivid_scene_producer_buffer_set_clear(&worker->pool);
        vivid_scene_producer_free(worker->producer);
        worker->producer = nullptr;
        g_mutex_unlock(&worker->backend_lock);
    }
    if (worker->common_initialized) {
        vivid_renderer_worker_common_clear(&worker->common);
        worker->common_initialized = false;
    }
    vivid_renderer_frame_pump_clear(&worker->pump);
    g_mutex_clear(&worker->backend_lock);
}

} // namespace

int main(int argc, char** argv)
{
    SceneWorker worker;
    const VividRendererHostBackend backend {
        .renderer_id = "vivid.scene",
        .kind = VIVID_RENDERER_KIND_SCENE,
        .initialize = scene_initialize,
        .negotiate_buffers = scene_negotiate,
        .runtime_command = scene_runtime,
        .quiesce = scene_quiesce,
        .shutdown = scene_shutdown,
    };
    return vivid_renderer_host_run(argc, argv, &backend, &worker);
}
