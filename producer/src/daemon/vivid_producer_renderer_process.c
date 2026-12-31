#include "vivid_producer_renderer.h"

#include "vivid_renderer_manager.h"

#include <gio/gio.h>
#include <json-glib/json-glib.h>

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>

typedef enum
{
    VIVID_PROJECT_NONE,
    VIVID_PROJECT_SCENE,
    VIVID_PROJECT_WEB,
    VIVID_PROJECT_VIDEO,
} VividProjectKind;

typedef struct
{
    VividProjectKind kind;
    gchar* resource_path;
} VividProjectTarget;

struct _VividProducerRenderer
{
    gint ref_count;
    const VividRendererRegistry* registry;
    VividRendererManager* manager;
    VividRendererProcess* process;
    gchar* route_id;

    VividGpuDeviceList gpu_devices;
    VividGpuDevice resolved_gpu;
    gboolean resolved_gpu_valid;

    gchar* project_path;
    gchar* resource_path;
    gchar* user_properties_json;
    gchar* media_state_json;
    VividProducerAudioSamples audio_samples;
    gchar* render_device;
    VividProjectKind project_kind;
    const VividRendererDescriptor* descriptor;
    gboolean muted;
    gint volume;
    gint content_fit;
    gint fps;
    gboolean gfx_reflections;
    gint gfx_volumetrics;
    gint gfx_shadows;
    gint gfx_postprocessing;
    gint gfx_antialiasing;
    gint gfx_texture_resolution;
    gint video_upscale;
    gint scene_video_upscale;
    gint scene_image_upscale;
    gboolean use_library_shaders;
    gchar* scene_assets_directory;
    GPtrArray* scene_library_paths;
    gchar* resolved_assets_directory;
    gboolean playback_paused;
    gboolean playback_stopped;
    guint32 target_width;
    guint32 target_height;
    gfloat target_scale;

    gchar* desired_identity_hash;
    gchar* startup_error;
    gchar* runtime_error;
    GPtrArray* scene_errors;
    JsonObject* upscale_status;
    JsonObject* pending_upscale_status;
    guint64 pending_upscale_point;
    guint64 last_forwarded_point;
    guint64 generation;
    gboolean waiting_for_unbind;
    gboolean process_was_active;
    gboolean process_pool_published;
    gboolean process_stop_requested;
    guint32 process_width;
    guint32 process_height;

    guint64 last_published_release_point;
    guint64 last_signaled_release_point;
    GHashTable* completed_release_points;
    GMutex release_lock;
    VividProducerRendererProgressFunc progress_callback;
    gpointer progress_data;
};

static void renderer_reconcile(VividProducerRenderer* renderer,
                               const gchar* reason);
static void renderer_send_runtime_state(VividProducerRenderer* renderer);
static void renderer_send_settings(VividProducerRenderer* renderer);
static void renderer_send_playback(VividProducerRenderer* renderer);

static void
renderer_notify_progress(VividProducerRenderer* renderer)
{
    if (renderer && renderer->progress_callback)
        renderer->progress_callback(renderer, renderer->progress_data);
}

static gboolean
renderer_collect_reaped_idle(gpointer user_data)
{
    VividProducerRenderer* renderer = user_data;
    vivid_renderer_manager_collect_reaped(renderer->manager);
    return G_SOURCE_REMOVE;
}

static void
renderer_schedule_reaped_collection(VividProducerRenderer* renderer)
{
    g_idle_add_full(G_PRIORITY_DEFAULT_IDLE,
                    renderer_collect_reaped_idle,
                    vivid_producer_renderer_ref(renderer),
                    (GDestroyNotify)vivid_producer_renderer_free);
}

static const gchar*
default_media_state_json(void)
{
    return "{\"title\":\"\",\"artist\":\"\",\"albumTitle\":\"\","
           "\"albumArtist\":\"\",\"subTitle\":\"\",\"genres\":\"\","
           "\"contentType\":\"\",\"hasThumbnail\":false,"
           "\"playbackState\":0,\"primaryColor\":[0,0,0],"
           "\"secondaryColor\":[1,1,1],\"tertiaryColor\":[1,1,1],"
           "\"textColor\":[1,1,1],\"highContrastColor\":[1,1,1],"
           "\"thumbnailPath\":\"\"}";
}

static gboolean
path_has_suffix(const gchar* path, const gchar* suffix)
{
    if (!path || !suffix)
        return FALSE;
    g_autofree gchar* lower = g_ascii_strdown(path, -1);
    return g_str_has_suffix(lower, suffix);
}

static gboolean
path_is_scene_entry(const gchar* path)
{
    return path_has_suffix(path, ".scene") ||
        path_has_suffix(path, ".pkg") ||
        path_has_suffix(path, ".json");
}

static gboolean
path_is_web_entry(const gchar* path)
{
    return path_has_suffix(path, ".html") || path_has_suffix(path, ".htm");
}

static gchar*
project_entry_path(const gchar* project_dir, const gchar* entry)
{
    if (!entry || !*entry)
        return NULL;
    gchar* path = g_path_is_absolute(entry)
        ? g_strdup(entry)
        : g_build_filename(project_dir, entry, NULL);
    if (!g_file_test(path, G_FILE_TEST_IS_REGULAR)) {
        g_free(path);
        return NULL;
    }
    return path;
}

static VividProjectTarget
resolve_project_target(const gchar* project_path)
{
    VividProjectTarget target = {0};
    if (!project_path || !*project_path)
        return target;
    if (g_file_test(project_path, G_FILE_TEST_IS_REGULAR)) {
        target.kind = path_is_scene_entry(project_path)
            ? VIVID_PROJECT_SCENE
            : path_is_web_entry(project_path)
                ? VIVID_PROJECT_WEB
                : VIVID_PROJECT_VIDEO;
        target.resource_path = g_strdup(project_path);
        return target;
    }
    if (!g_file_test(project_path, G_FILE_TEST_IS_DIR))
        return target;

    g_autofree gchar* project_json =
        g_build_filename(project_path, "project.json", NULL);
    g_autoptr(JsonParser) parser = json_parser_new();
    g_autoptr(GError) error = NULL;
    if (g_file_test(project_json, G_FILE_TEST_IS_REGULAR) &&
        json_parser_load_from_file(parser, project_json, &error)) {
        JsonNode* root = json_parser_get_root(parser);
        if (JSON_NODE_HOLDS_OBJECT(root)) {
            JsonObject* object = json_node_get_object(root);
            const gchar* type = json_object_has_member(object, "type")
                ? json_object_get_string_member(object, "type")
                : NULL;
            const gchar* entry = json_object_has_member(object, "file")
                ? json_object_get_string_member(object, "file")
                : NULL;
            const gboolean infer_type = !type || !*type;
            g_autofree gchar* entry_path = project_entry_path(project_path, entry);
            if (type && g_ascii_strcasecmp(type, "video") == 0 && entry_path) {
                target.kind = VIVID_PROJECT_VIDEO;
                target.resource_path = g_steal_pointer(&entry_path);
            } else if (type && g_ascii_strcasecmp(type, "web") == 0) {
                target.kind = VIVID_PROJECT_WEB;
                target.resource_path = g_strdup(project_path);
            } else if ((type && g_ascii_strcasecmp(type, "scene") == 0) ||
                       (infer_type && entry_path && path_is_scene_entry(entry_path))) {
                target.kind = VIVID_PROJECT_SCENE;
                target.resource_path = g_strdup(project_path);
            } else if (infer_type && entry_path && path_is_web_entry(entry_path)) {
                target.kind = VIVID_PROJECT_WEB;
                target.resource_path = g_strdup(project_path);
            }
        }
    } else if (error) {
        g_warning("VividProducerRenderer: project manifest parse failed path=%s: %s",
                  project_json,
                  error->message);
    }
    if (target.kind == VIVID_PROJECT_NONE) {
        g_autofree gchar* scene_pkg =
            g_build_filename(project_path, "scene.pkg", NULL);
        if (g_file_test(scene_pkg, G_FILE_TEST_IS_REGULAR)) {
            target.kind = VIVID_PROJECT_SCENE;
            target.resource_path = g_strdup(project_path);
        }
    }
    return target;
}

static const gchar*
project_kind_name(VividProjectKind kind)
{
    switch (kind) {
    case VIVID_PROJECT_SCENE: return "scene";
    case VIVID_PROJECT_WEB: return "web";
    case VIVID_PROJECT_VIDEO: return "video";
    case VIVID_PROJECT_NONE:
    default: return "none";
    }
}

static void
renderer_resolve_gpu(VividProducerRenderer* renderer)
{
    renderer->resolved_gpu_valid = vivid_gpu_devices_resolve(
        &renderer->gpu_devices,
        renderer->render_device,
        &renderer->resolved_gpu);
    if (!renderer->resolved_gpu_valid) {
        g_warning("VividProducerRenderer: route=%s render-device='%s' did not resolve",
                  renderer->route_id,
                  renderer->render_device);
        memset(&renderer->resolved_gpu, 0, sizeof(renderer->resolved_gpu));
    }
}

static gchar*
settings_json(VividProducerRenderer* renderer,
              gboolean include_identity,
              gboolean include_properties)
{
    g_autoptr(JsonBuilder) builder = json_builder_new();
    json_builder_begin_object(builder);

    /*
     * The registry owns backend-specific settings and defaults. Keeping the
     * merge generic means a new renderer can declare its settings without
     * adding kind checks to the daemon-side process orchestration path.
     */
    const gchar* default_documents[] = {
        vivid_renderer_descriptor_runtime_defaults_json(renderer->descriptor),
        include_identity
            ? vivid_renderer_descriptor_identity_defaults_json(renderer->descriptor)
            : NULL,
    };
    for (guint document_i = 0;
         document_i < G_N_ELEMENTS(default_documents);
         document_i++) {
        const gchar* document = default_documents[document_i];
        if (!document)
            continue;
        g_autoptr(JsonParser) parser = json_parser_new();
        if (!json_parser_load_from_data(parser, document, -1, NULL))
            continue;
        JsonObject* defaults = json_node_get_object(json_parser_get_root(parser));
        g_autoptr(GList) members = json_object_get_members(defaults);
        for (const GList* item = members; item; item = item->next) {
            const gchar* name = item->data;
            json_builder_set_member_name(builder, name);
            json_builder_add_value(
                builder,
                json_node_copy(json_object_get_member(defaults, name)));
        }
    }
    if (vivid_renderer_descriptor_has_runtime_setting(renderer->descriptor,
                                                       "content-fit")) {
        json_builder_set_member_name(builder, "content-fit");
        json_builder_add_int_value(builder, renderer->content_fit);
    }
    if (vivid_renderer_descriptor_has_runtime_setting(renderer->descriptor, "fps")) {
        json_builder_set_member_name(builder, "fps");
        json_builder_add_int_value(builder, renderer->fps);
    }
    if (vivid_renderer_descriptor_has_runtime_setting(renderer->descriptor,
                                                       "gfx-reflections")) {
        json_builder_set_member_name(builder, "gfx-reflections");
        json_builder_add_boolean_value(builder, renderer->gfx_reflections);
    }
    if (vivid_renderer_descriptor_has_runtime_setting(renderer->descriptor,
                                                       "gfx-volumetrics")) {
        json_builder_set_member_name(builder, "gfx-volumetrics");
        json_builder_add_int_value(builder, renderer->gfx_volumetrics);
    }
    if (vivid_renderer_descriptor_has_runtime_setting(renderer->descriptor,
                                                       "gfx-shadows")) {
        json_builder_set_member_name(builder, "gfx-shadows");
        json_builder_add_int_value(builder, renderer->gfx_shadows);
    }
    if (vivid_renderer_descriptor_has_runtime_setting(renderer->descriptor,
                                                       "gfx-postprocessing")) {
        json_builder_set_member_name(builder, "gfx-postprocessing");
        json_builder_add_int_value(builder, renderer->gfx_postprocessing);
    }
    if (vivid_renderer_descriptor_has_runtime_setting(renderer->descriptor,
                                                       "gfx-antialiasing")) {
        json_builder_set_member_name(builder, "gfx-antialiasing");
        json_builder_add_int_value(builder, renderer->gfx_antialiasing);
    }
    if (vivid_renderer_descriptor_has_runtime_setting(renderer->descriptor,
                                                       "gfx-texture-resolution")) {
        json_builder_set_member_name(builder, "gfx-texture-resolution");
        json_builder_add_int_value(builder, renderer->gfx_texture_resolution);
    }
    if (vivid_renderer_descriptor_has_runtime_setting(renderer->descriptor, "video-upscale")) {
        json_builder_set_member_name(builder, "video-upscale");
        json_builder_add_int_value(builder, renderer->video_upscale);
    }
    if (vivid_renderer_descriptor_has_runtime_setting(renderer->descriptor, "scene-video-upscale")) {
        json_builder_set_member_name(builder, "scene-video-upscale");
        json_builder_add_int_value(builder, renderer->scene_video_upscale);
    }
    if (vivid_renderer_descriptor_has_runtime_setting(renderer->descriptor, "scene-image-upscale")) {
        json_builder_set_member_name(builder, "scene-image-upscale");
        json_builder_add_int_value(builder, renderer->scene_image_upscale);
    }
    if (include_identity &&
        vivid_renderer_descriptor_has_identity_setting(renderer->descriptor, "scene-shader-source")) {
        json_builder_set_member_name(builder, "scene-shader-source");
        json_builder_add_string_value(builder, vivid_scene_shader_source(renderer->use_library_shaders));
    }
    if (include_identity &&
        vivid_renderer_descriptor_has_identity_setting(renderer->descriptor, "scene-assets-directory")) {
        json_builder_set_member_name(builder, "scene-assets-directory");
        json_builder_add_string_value(builder, renderer->resolved_assets_directory);
    }
    if (include_properties &&
        vivid_renderer_descriptor_has_runtime_setting(renderer->descriptor,
                                                       "user-properties")) {
        g_autoptr(JsonParser) parser = json_parser_new();
        if (json_parser_load_from_data(parser,
                                       renderer->user_properties_json,
                                       -1,
                                       NULL)) {
            json_builder_set_member_name(builder, "user-properties");
            json_builder_add_value(
                builder,
                json_node_copy(json_parser_get_root(parser)));
        }
    }
    json_builder_end_object(builder);
    JsonNode* root = json_builder_get_root(builder);
    g_autofree gchar* json = json_to_string(root, FALSE);
    json_node_free(root);
    return g_steal_pointer(&json);
}

/* Videos and authored scenes render directly in physical pixels. Only web
 * content needs the desktop scale to derive its logical viewport. Keep the
 * latest output scale even while playing a video so switching to a page
 * initializes it at the current density. */
static gfloat
renderer_init_scale(const VividProducerRenderer* renderer)
{
    return renderer->project_kind == VIVID_PROJECT_WEB ? renderer->target_scale : 1.0f;
}

static gchar*
renderer_build_identity_hash(VividProducerRenderer* renderer)
{
    if (!renderer->descriptor || !renderer->resource_path ||
        !renderer->resolved_gpu_valid || renderer->target_width == 0 ||
        renderer->target_height == 0) {
        return NULL;
    }
    g_autoptr(GChecksum) checksum = g_checksum_new(G_CHECKSUM_SHA256);
#define HASH_TEXT(value) \
    g_checksum_update(checksum, (const guchar*)(value), strlen(value) + 1)
    HASH_TEXT(vivid_renderer_descriptor_id(renderer->descriptor));
    HASH_TEXT(renderer->resource_path);
    if (vivid_renderer_descriptor_has_identity_setting(renderer->descriptor, "scene-shader-source"))
        HASH_TEXT(vivid_scene_shader_source(renderer->use_library_shaders));
    if (vivid_renderer_descriptor_has_identity_setting(renderer->descriptor, "scene-assets-directory"))
        HASH_TEXT(renderer->resolved_assets_directory);
    HASH_TEXT(renderer->resolved_gpu.selector);
    g_checksum_update(checksum,
                      renderer->resolved_gpu.uuid,
                      sizeof(renderer->resolved_gpu.uuid));
    g_checksum_update(checksum,
                      renderer->resolved_gpu.driver_uuid,
                      sizeof(renderer->resolved_gpu.driver_uuid));
    /* Physical dimensions can change during buffer negotiation. */
    const gfloat scale = renderer_init_scale(renderer);
    g_checksum_update(checksum, (const guchar*)&scale, sizeof(scale));
    HASH_TEXT(vivid_renderer_descriptor_identity_defaults_json(
        renderer->descriptor));
#undef HASH_TEXT
    return g_strdup(g_checksum_get_string(checksum));
}

static gboolean
renderer_should_run(const VividProducerRenderer* renderer)
{
    return renderer && renderer->descriptor && renderer->resource_path &&
        renderer->resolved_gpu_valid && renderer->target_width != 0 &&
        renderer->target_height != 0 && !renderer->playback_stopped;
}

static gboolean
renderer_matches_process(const VividProducerRenderer* renderer)
{
    return renderer->process && renderer->desired_identity_hash &&
        g_strcmp0(vivid_renderer_process_identity_hash(renderer->process),
                  renderer->desired_identity_hash) == 0;
}

static gboolean
renderer_extent_changed(const VividProducerRenderer* renderer)
{
    return renderer->process_width != renderer->target_width ||
        renderer->process_height != renderer->target_height;
}

static guint8*
build_init_payload(VividProducerRenderer* renderer, gsize* out_length)
{
    g_autofree gchar* renderer_settings = settings_json(renderer, TRUE, FALSE);
    const gchar* renderer_id = vivid_renderer_descriptor_id(renderer->descriptor);
    const gchar* properties = renderer->user_properties_json
        ? renderer->user_properties_json
        : "{}";
    const guint32 lengths[] = {
        (guint32)strlen(renderer_id),
        (guint32)strlen(renderer->resource_path),
        (guint32)strlen(renderer->resolved_gpu.render_node),
        (guint32)strlen(renderer_settings),
        (guint32)strlen(properties),
    };
    *out_length = VIVID_RENDERER_INIT_FIXED_BYTES;
    for (guint i = 0; i < G_N_ELEMENTS(lengths); i++)
        *out_length += lengths[i];
    guint8* payload = g_malloc0(*out_length);
    vivid_renderer_wire_write_u32(payload + VIVID_RENDERER_INIT_RENDERER_KIND_OFFSET,
                                  vivid_renderer_descriptor_kind(renderer->descriptor));
    vivid_renderer_wire_write_u32(payload + VIVID_RENDERER_INIT_WIDTH_OFFSET,
                                  renderer->target_width);
    vivid_renderer_wire_write_u32(payload + VIVID_RENDERER_INIT_HEIGHT_OFFSET,
                                  renderer->target_height);
    vivid_renderer_wire_write_f32(payload + VIVID_RENDERER_INIT_SCALE_OFFSET,
                                  renderer_init_scale(renderer));
    vivid_renderer_wire_write_f32(payload + VIVID_RENDERER_INIT_FPS_OFFSET,
                                  (gfloat)renderer->fps);
    guint32 playback_flags = renderer->playback_paused
        ? 0u
        : VIVID_RENDERER_PLAYBACK_FLAG_PLAYING;
    if (renderer->muted)
        playback_flags |= VIVID_RENDERER_PLAYBACK_FLAG_MUTED;
    vivid_renderer_wire_write_u32(payload + VIVID_RENDERER_INIT_PLAYBACK_FLAGS_OFFSET,
                                  playback_flags);
    vivid_renderer_wire_write_f32(payload + VIVID_RENDERER_INIT_VOLUME_OFFSET,
                                  (gfloat)renderer->volume / 100.0f);
    memcpy(payload + VIVID_RENDERER_INIT_EXPECTED_DEVICE_UUID_OFFSET,
           renderer->resolved_gpu.uuid,
           sizeof(renderer->resolved_gpu.uuid));
    vivid_renderer_wire_write_u32(
        payload + VIVID_RENDERER_INIT_RENDERER_ID_LENGTH_OFFSET,
        lengths[0]);
    vivid_renderer_wire_write_u32(
        payload + VIVID_RENDERER_INIT_PROJECT_PATH_LENGTH_OFFSET,
        lengths[1]);
    vivid_renderer_wire_write_u32(
        payload + VIVID_RENDERER_INIT_RENDER_NODE_LENGTH_OFFSET,
        lengths[2]);
    vivid_renderer_wire_write_u32(
        payload + VIVID_RENDERER_INIT_SETTINGS_JSON_LENGTH_OFFSET,
        lengths[3]);
    vivid_renderer_wire_write_u32(
        payload + VIVID_RENDERER_INIT_PROPERTIES_JSON_LENGTH_OFFSET,
        lengths[4]);
    const gchar* strings[] = {
        renderer_id,
        renderer->resource_path,
        renderer->resolved_gpu.render_node,
        renderer_settings,
        properties,
    };
    guint8* cursor = payload + VIVID_RENDERER_INIT_FIXED_BYTES;
    for (guint i = 0; i < G_N_ELEMENTS(strings); i++) {
        memcpy(cursor, strings[i], lengths[i]);
        cursor += lengths[i];
    }
    return payload;
}

static void
renderer_process_state_changed(VividRendererProcess* process,
                               VividRendererProcessState old_state,
                               VividRendererProcessState new_state,
                               gpointer user_data)
{
    (void)old_state;
    VividProducerRenderer* renderer = user_data;
    if (renderer->process != process)
        return;
    if (new_state == VIVID_RENDERER_PROCESS_INITIALIZING) {
        gsize payload_length = 0;
        g_autofree guint8* payload = build_init_payload(renderer, &payload_length);
        g_autoptr(GError) error = NULL;
        if (!vivid_renderer_process_send_init(process,
                                              payload,
                                              payload_length,
                                              NULL,
                                              &error)) {
            g_warning("VividProducerRenderer: route=%s INIT failed: %s",
                      renderer->route_id,
                      error->message);
            vivid_renderer_process_terminate(process, error->message);
        }
    } else if (new_state == VIVID_RENDERER_PROCESS_NEGOTIATING) {
        renderer->process_width = renderer->target_width;
        renderer->process_height = renderer->target_height;
        renderer->process_pool_published = FALSE;
        renderer_send_runtime_state(renderer);
    } else if (new_state == VIVID_RENDERER_PROCESS_ACTIVE) {
        renderer->process_was_active = TRUE;
    } else if (new_state == VIVID_RENDERER_PROCESS_UNBINDING) {
        renderer->waiting_for_unbind = TRUE;
        renderer->generation++;
    } else if (new_state == VIVID_RENDERER_PROCESS_FAILED ||
               new_state == VIVID_RENDERER_PROCESS_CRASHED) {
        if ((renderer->process_was_active || renderer->process_pool_published) &&
            !renderer->waiting_for_unbind) {
            /*
             * BIND_BUFFERS publishes a renderer generation before the first
             * FRAME_READY can make the worker ACTIVE. If that worker dies in
             * WAIT_FIRST_FRAME, the committed display pool still belongs to
             * the dead process and must be invalidated exactly like an active
             * crash. Advancing the generation wakes every route output and the
             * UNBIND barrier retires those DMA-BUFs before another worker is
             * allowed to negotiate.
             */
            renderer->waiting_for_unbind = TRUE;
            renderer->generation++;
            g_message("VividProducerRenderer: route=%s instance=%" G_GUINT64_FORMAT
                      " invalidated published pool after %s generation=%"
                      G_GUINT64_FORMAT,
                      renderer->route_id,
                      vivid_renderer_process_instance_id(process),
                      vivid_renderer_process_state_name(new_state),
                      renderer->generation);
        }
    }
    if ((new_state == VIVID_RENDERER_PROCESS_FAILED ||
         new_state == VIVID_RENDERER_PROCESS_CRASHED) &&
        !renderer->process_stop_requested) {
        /* A post-start failure should be visible to a controller that
         * connects after the crash. Do not block automatic recovery by
         * treating it as a failed first frame. */
        const gchar* message = vivid_renderer_process_last_error(process);
        if (renderer->process_was_active) {
            g_free(renderer->runtime_error);
            renderer->runtime_error = g_strdup(message ? message : "renderer worker exited unexpectedly");
        } else {
            g_free(renderer->startup_error);
            renderer->startup_error = g_strdup(
                message ? message : "renderer worker exited before publishing its first frame");
        }
    }
    renderer_notify_progress(renderer);
}

static void
renderer_process_log_line(VividRendererProcess* process,
                          const gchar* line,
                          gpointer user_data)
{
    VividProducerRenderer* renderer = user_data;
    if (renderer->process != process || renderer->process_stop_requested ||
        renderer->project_kind != VIVID_PROJECT_SCENE || !g_str_has_prefix(line, "ERROR "))
        return;

    /* Script and deferred resource failures can leave the animation running.
     * Keep a bounded sample of distinct diagnostics for late controllers.
     * A broken per-frame script must not fill the control channel or trigger
     * a worker restart. Startup failures have their own structured message. */
    if (!renderer->scene_errors)
        renderer->scene_errors = g_ptr_array_new_with_free_func(g_free);
    const gchar* detail = line + strlen("ERROR ");
    if (renderer->scene_errors->len >= 6 ||
        g_ptr_array_find_with_equal_func(renderer->scene_errors, detail, g_str_equal, NULL))
        return;
    g_autofree gchar* limited = g_strndup(detail, 768);
    g_ptr_array_add(renderer->scene_errors, g_utf8_make_valid(limited, -1));
}

static void
copy_upscale_status(JsonObject* snapshot, const gchar* key, JsonNode* state)
{
    if (!state || !JSON_NODE_HOLDS_OBJECT(state))
        return;
    const gchar* fields[] = {"mode", "upscaled", "restored", "skipped", "error"};
    g_autoptr(JsonObject) status = json_object_new();
    for (guint i = 0; i < G_N_ELEMENTS(fields); ++i) {
        JsonNode* value = json_object_get_member(json_node_get_object(state), fields[i]);
        if (!value || json_node_get_value_type(value) != G_TYPE_INT64)
            return;
        json_object_set_int_member(status, fields[i], json_node_get_int(value));
    }
    JsonNode* reduced = json_object_get_member(json_node_get_object(state), "reduced");
    if (reduced && json_node_get_value_type(reduced) == G_TYPE_BOOLEAN)
        json_object_set_boolean_member(status, "reduced", json_node_get_boolean(reduced));
    json_object_set_object_member(snapshot, key, g_steal_pointer(&status));
}

static void
clear_upscale_status(VividProducerRenderer* renderer)
{
    g_clear_pointer(&renderer->upscale_status, json_object_unref);
    g_clear_pointer(&renderer->pending_upscale_status, json_object_unref);
    renderer->pending_upscale_point = 0;
    renderer->last_forwarded_point = 0;
}

static void
publish_delivered_upscale_status(VividProducerRenderer* renderer)
{
    if (!renderer->pending_upscale_status ||
        renderer->pending_upscale_point > renderer->last_forwarded_point)
        return;
    g_clear_pointer(&renderer->upscale_status, json_object_unref);
    renderer->upscale_status = g_steal_pointer(&renderer->pending_upscale_status);
}

void
vivid_producer_renderer_frame_forwarded(VividProducerRenderer* renderer, guint64 release_point)
{
    renderer->last_forwarded_point = release_point;
    publish_delivered_upscale_status(renderer);
}

static void
store_upscale_status(VividProducerRenderer* renderer, const VividRendererPacket* packet)
{
    /* The transport checked the tail length. Keep only the status fields
     * used by the controller, independent of other optional worker state. */
    const guint32 length = vivid_renderer_wire_read_u32(
        packet->payload + VIVID_RENDERER_STATE_CHANGED_STATE_JSON_LENGTH_OFFSET);
    if (!length)
        return;
    g_autoptr(JsonParser) parser = json_parser_new();
    const gchar* data = (const gchar*)packet->payload + VIVID_RENDERER_STATE_CHANGED_FIXED_BYTES;
    if (!json_parser_load_from_data(parser, data, length, NULL))
        return;
    JsonNode* root = json_parser_get_root(parser);
    if (!root || !JSON_NODE_HOLDS_OBJECT(root))
        return;
    JsonObject* state = json_node_get_object(root);
    g_autoptr(JsonObject) snapshot = json_object_new();
    copy_upscale_status(snapshot, "video", json_object_get_member(state, "video-upscale"));
    copy_upscale_status(snapshot, "image", json_object_get_member(state, "image-upscale"));
    if (!json_object_get_size(snapshot))
        return;
    /* Both workers send a changed snapshot immediately after FRAME_READY
     * on the same ordered stream. Delivery can run before or after that
     * notification. A paused route may also discard or retain the frame.
     * Keep the previous display state until this point or a later frame
     * is forwarded, since unchanged snapshots are not sent again on resume. */
    renderer->pending_upscale_point = vivid_renderer_process_last_release_point(renderer->process);
    g_clear_pointer(&renderer->pending_upscale_status, json_object_unref);
    renderer->pending_upscale_status = g_steal_pointer(&snapshot);
    publish_delivered_upscale_status(renderer);
}

static void
renderer_process_packet(VividRendererProcess* process,
                        VividRendererPacket* packet,
                        gpointer user_data)
{
    VividProducerRenderer* renderer = user_data;
    if (renderer->process != process)
        return;
    if (packet->header.opcode == VIVID_RENDERER_MSG_STATE_CHANGED) {
        if (!renderer->process_stop_requested)
            store_upscale_status(renderer, packet);
        return;
    }
    if (packet->header.opcode == VIVID_RENDERER_MSG_BIND_BUFFERS) {
        clear_upscale_status(renderer);
        renderer->process_pool_published = TRUE;
        renderer->generation++;
        g_message("VividProducerRenderer: route=%s instance=%" G_GUINT64_FORMAT
                  " accepted pool generation=%" G_GUINT64_FORMAT,
                  renderer->route_id,
                  vivid_renderer_process_instance_id(process),
                  renderer->generation);
    }

    /*
     * vivid_renderer_process has already validated and stored the packet.
     * Notify the route from the same main-context transaction.  FORMAT_CAPS
     * and BIND_BUFFERS must wake the route before a first frame can exist;
     * FRAME_READY then wakes delivery using the exact same edge-driven path.
     */
    renderer_notify_progress(renderer);
}

static void
renderer_process_reaped(VividRendererProcess* process,
                        gint wait_status,
                        gpointer user_data)
{
    VividProducerRenderer* renderer = user_data;
    if (renderer->process != process)
        return;
    g_message("VividProducerRenderer: route=%s instance=%" G_GUINT64_FORMAT
              " reaped status=0x%x waiting-unbind=%s",
              renderer->route_id,
              vivid_renderer_process_instance_id(process),
              wait_status,
              renderer->waiting_for_unbind ? "true" : "false");

    /*
     * The manager owns the process object and releases reaped entries from a
     * later main-context dispatch.  This renderer only borrows that object,
     * so detach the pointer before scheduling collection.  The consumer's
     * UNBIND_DONE may arrive after the child has already exited; its barrier
     * is represented by waiting_for_unbind and must not keep a dead process
     * address alive.
     */
    const gboolean waiting_for_unbind = renderer->waiting_for_unbind;
    g_mutex_lock(&renderer->release_lock);
    renderer->process = NULL;
    g_mutex_unlock(&renderer->release_lock);
    renderer_schedule_reaped_collection(renderer);
    renderer_notify_progress(renderer);
    if (!waiting_for_unbind)
        renderer_reconcile(renderer, "worker-reaped");
}

static void
renderer_reset_process_contract(VividProducerRenderer* renderer)
{
    renderer->process_width = renderer->target_width;
    renderer->process_height = renderer->target_height;
    renderer->process_was_active = FALSE;
    g_clear_pointer(&renderer->scene_errors, g_ptr_array_unref);
    clear_upscale_status(renderer);
    renderer->process_pool_published = FALSE;
    renderer->process_stop_requested = FALSE;
    g_mutex_lock(&renderer->release_lock);
    renderer->last_published_release_point = 0;
    renderer->last_signaled_release_point = 0;
    g_hash_table_remove_all(renderer->completed_release_points);
    g_mutex_unlock(&renderer->release_lock);
}

static void
renderer_spawn(VividProducerRenderer* renderer)
{
    if (!renderer_should_run(renderer) || renderer->process || !renderer->manager ||
        renderer->startup_error)
        return;
    renderer_reset_process_contract(renderer);
    g_autoptr(GError) error = NULL;
    VividRendererProcess* process = vivid_renderer_manager_spawn(
        renderer->manager,
        renderer->descriptor,
        renderer->resolved_gpu.vendor_id,
        renderer->route_id,
        renderer->desired_identity_hash,
        &error);
    if (!process) {
        g_free(renderer->startup_error);
        renderer->startup_error = g_strdup(error->message);
        g_warning("VividProducerRenderer: route=%s spawn failed: %s",
                  renderer->route_id,
                  error->message);
        renderer_notify_progress(renderer);
        return;
    }
    g_mutex_lock(&renderer->release_lock);
    renderer->process = process;
    g_mutex_unlock(&renderer->release_lock);
}

static void
renderer_reconcile(VividProducerRenderer* renderer, const gchar* reason)
{
    const gboolean should_run = renderer_should_run(renderer);
    g_free(renderer->desired_identity_hash);
    renderer->desired_identity_hash = renderer_build_identity_hash(renderer);

    if (!renderer->process) {
        if (should_run && !renderer->startup_error)
            renderer_spawn(renderer);
        return;
    }
    const VividRendererProcessState state =
        vivid_renderer_process_state(renderer->process);
    if (should_run && renderer_matches_process(renderer) && !renderer_extent_changed(renderer) &&
        state != VIVID_RENDERER_PROCESS_FAILED &&
        state != VIVID_RENDERER_PROCESS_CRASHED &&
        state != VIVID_RENDERER_PROCESS_EXITED) {
        renderer_send_runtime_state(renderer);
        return;
    }
    if (renderer->waiting_for_unbind ||
        state == VIVID_RENDERER_PROCESS_QUIESCING ||
        state == VIVID_RENDERER_PROCESS_SHUTTING_DOWN ||
        state == VIVID_RENDERER_PROCESS_FAILED ||
        state == VIVID_RENDERER_PROCESS_CRASHED ||
        state == VIVID_RENDERER_PROCESS_EXITED) {
        return;
    }

    g_autoptr(GError) error = NULL;
    if (state == VIVID_RENDERER_PROCESS_NEGOTIATING ||
        state == VIVID_RENDERER_PROCESS_WAIT_FIRST_FRAME ||
        state == VIVID_RENDERER_PROCESS_ACTIVE) {
        if (!vivid_renderer_process_request_quiesce(renderer->process, &error)) {
            g_warning("VividProducerRenderer: route=%s quiesce failed reason=%s: %s",
                      renderer->route_id,
                      reason,
                      error->message);
            vivid_renderer_process_terminate(renderer->process, error->message);
        }
    } else {
        g_autofree gchar* diagnostic =
            g_strdup_printf("configuration superseded during %s: %s",
                            vivid_renderer_process_state_name(state),
                            reason ? reason : "configuration update");

        /*
         * A desired-state change can arrive before the worker reaches the
         * quiesce-capable states.  Terminating that obsolete instance is an
         * owner-requested stop, not a startup failure of the desired
         * generation.  Keep this intent attached to the current process
         * until it is reaped; the next spawn resets the process contract.
         */
        renderer->process_stop_requested = TRUE;
        vivid_renderer_process_terminate(renderer->process, diagnostic);
    }
}

static VividProducerRenderer*
renderer_new_internal(const VividRendererRegistry* registry,
                      const gchar* route_id,
                      const VividProducerRenderer* root)
{
    g_return_val_if_fail(registry != NULL, NULL);
    g_return_val_if_fail(route_id != NULL && *route_id != '\0', NULL);
    VividProducerRenderer* renderer = g_new0(VividProducerRenderer, 1);
    renderer->ref_count = 1;
    renderer->registry = registry;
    renderer->route_id = g_strdup(route_id);
    renderer->render_device = g_strdup("auto");
    renderer->project_path = g_strdup("");
    renderer->user_properties_json = g_strdup("{}");
    /* A monitor may appear after the last media notification. Start with
     * the desktop's current state even if the track never changes again. */
    renderer->media_state_json = g_strdup(root ? root->media_state_json : default_media_state_json());
    if (root)
        renderer->audio_samples = root->audio_samples;
    renderer->volume = 50;
    renderer->content_fit = 1;
    renderer->fps = 30;
    renderer->gfx_reflections = TRUE;
    renderer->gfx_volumetrics = 2;
    renderer->gfx_shadows = 2;
    renderer->gfx_postprocessing = 1;
    renderer->gfx_antialiasing = 1;
    renderer->gfx_texture_resolution = 0;
    renderer->target_scale = 1.0;
    renderer->generation = 1;
    renderer->completed_release_points =
        g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, NULL);
    g_mutex_init(&renderer->release_lock);
    if (root)
        renderer->gpu_devices = root->gpu_devices;
    else if (!vivid_gpu_devices_query(&renderer->gpu_devices, NULL, VIVID_GPU_QUERY_DISPLAY_NAMES))
        g_warning("VividProducerRenderer: GPU enumeration failed for route=%s",
                  route_id);
    renderer_resolve_gpu(renderer);
    const VividRendererProcessObserver observer = {
        .state_changed = renderer_process_state_changed,
        .packet_received = renderer_process_packet,
        .log_line = renderer_process_log_line,
        .reaped = renderer_process_reaped,
    };
    g_autoptr(GError) error = NULL;
    renderer->manager = vivid_renderer_manager_new(registry,
                                                    NULL,
                                                    NULL,
                                                    &observer,
                                                    renderer,
                                                    &error);
    if (!renderer->manager) {
        g_warning("VividProducerRenderer: manager creation failed route=%s: %s",
                  route_id,
                  error->message);
    }
    return renderer;
}

VividProducerRenderer*
vivid_producer_renderer_new(const VividRendererRegistry* registry,
                            const gchar* route_id)
{
    return renderer_new_internal(registry, route_id, NULL);
}

VividProducerRenderer*
vivid_producer_renderer_new_for_output(const VividProducerRenderer* root,
                                       const gchar* route_id)
{
    return renderer_new_internal(root->registry, route_id, root);
}

VividProducerRenderer*
vivid_producer_renderer_ref(VividProducerRenderer* renderer)
{
    if (renderer)
        g_atomic_int_inc(&renderer->ref_count);
    return renderer;
}

void
vivid_producer_renderer_free(VividProducerRenderer* renderer)
{
    if (!renderer)
        return;
    if (!g_atomic_int_dec_and_test(&renderer->ref_count))
        return;
    if (renderer->process && !vivid_renderer_process_is_reaped(renderer->process))
        vivid_renderer_process_terminate(renderer->process, "renderer owner is shutting down");
    g_clear_pointer(&renderer->manager, vivid_renderer_manager_free);
    g_clear_pointer(&renderer->completed_release_points, g_hash_table_unref);
    g_mutex_clear(&renderer->release_lock);
    g_free(renderer->desired_identity_hash);
    g_free(renderer->startup_error);
    g_free(renderer->render_device);
    g_free(renderer->runtime_error);
    g_clear_pointer(&renderer->scene_errors, g_ptr_array_unref);
    clear_upscale_status(renderer);
    g_free(renderer->media_state_json);
    g_free(renderer->user_properties_json);
    g_free(renderer->resource_path);
    g_free(renderer->scene_assets_directory);
    g_clear_pointer(&renderer->scene_library_paths, g_ptr_array_unref);
    g_free(renderer->resolved_assets_directory);
    g_free(renderer->project_path);
    g_free(renderer->route_id);
    g_free(renderer);
}

static gboolean
update_setting(gint* setting, gint value)
{
    const gboolean changed = *setting != value;
    *setting = value;
    return changed;
}

static gboolean
same_scene_libraries(const GPtrArray* previous, const GPtrArray* current)
{
    if (previous == current)
        return TRUE;
    if (!previous || previous->len != current->len)
        return FALSE;
    for (guint i = 0; i < current->len; ++i) {
        if (!g_str_equal(g_ptr_array_index(previous, i), g_ptr_array_index(current, i)))
            return FALSE;
    }
    return TRUE;
}

void
vivid_producer_renderer_apply_config(VividProducerRenderer* renderer,
                                     const VividProducerConfig* config,
                                     const gchar* project_path,
                                     const gchar* user_properties_json)
{
    g_return_if_fail(renderer != NULL);
    g_return_if_fail(config != NULL);
    const gchar* next_project = project_path ? project_path : "";
    const gchar* next_properties = user_properties_json
        ? user_properties_json
        : "{}";
    const gchar* next_render_device = config->render_device && *config->render_device
        ? config->render_device
        : "auto";
    /* Resolve one library per scene, never on a running worker's playback
     * or property updates. A new worker gets a fresh lookup so a remounted
     * library can also recover after a failed start. */
    const gboolean project_changed = g_strcmp0(renderer->project_path, next_project) != 0;
    const gboolean library_changed =
        g_strcmp0(renderer->scene_assets_directory, config->scene_assets_directory) != 0 ||
        !same_scene_libraries(renderer->scene_library_paths, config->scene_library_paths);
    const gboolean identity_input_changed =
        project_changed || g_strcmp0(renderer->render_device, next_render_device) != 0 ||
        (renderer->project_kind == VIVID_PROJECT_SCENE &&
         (library_changed || renderer->use_library_shaders != config->use_library_shaders));
    renderer->use_library_shaders = config->use_library_shaders;
    if (library_changed) {
        g_free(renderer->scene_assets_directory);
        g_clear_pointer(&renderer->scene_library_paths, g_ptr_array_unref);
        renderer->scene_assets_directory = g_strdup(config->scene_assets_directory);
        renderer->scene_library_paths = g_ptr_array_ref(config->scene_library_paths);
    }

    gboolean playback_changed = update_setting(&renderer->muted, config->mute);
    playback_changed |= update_setting(&renderer->volume, CLAMP(config->volume, 0, 100));
    gboolean settings_changed = update_setting(&renderer->content_fit, CLAMP(config->content_fit, 1, 3));
    settings_changed |= update_setting(&renderer->fps, CLAMP(config->scene_fps, 5, 240));
    settings_changed |= update_setting(&renderer->gfx_reflections, config->gfx_reflections);
    settings_changed |=
        update_setting(&renderer->gfx_volumetrics, CLAMP(config->gfx_volumetrics, 0, 4));
    settings_changed |= update_setting(&renderer->gfx_shadows, CLAMP(config->gfx_shadows, 0, 4));
    settings_changed |=
        update_setting(&renderer->gfx_postprocessing, CLAMP(config->gfx_postprocessing, 0, 3));
    settings_changed |=
        update_setting(&renderer->gfx_antialiasing, CLAMP(config->gfx_antialiasing, 0, 3));
    settings_changed |=
        update_setting(&renderer->gfx_texture_resolution, CLAMP(config->gfx_texture_resolution, 0, 2));
    if (renderer->project_kind == VIVID_PROJECT_VIDEO)
        settings_changed |= renderer->video_upscale != config->video_upscale;
    renderer->video_upscale = config->video_upscale;
    if (renderer->project_kind == VIVID_PROJECT_SCENE)
        settings_changed |= renderer->scene_video_upscale != config->scene_video_upscale;
    renderer->scene_video_upscale = config->scene_video_upscale;
    if (renderer->project_kind == VIVID_PROJECT_SCENE)
        settings_changed |= renderer->scene_image_upscale != config->scene_image_upscale;
    renderer->scene_image_upscale = config->scene_image_upscale;
    if (g_strcmp0(renderer->user_properties_json, next_properties) != 0) {
        g_free(renderer->user_properties_json);
        renderer->user_properties_json = g_strdup(next_properties);
        settings_changed = TRUE;
    }

    /* A running worker already has its media state and audio samples. Send
     * only the changed controls. Negotiation replays the full state if an
     * update arrives while a worker is starting or replacing its pool. */
    if (!identity_input_changed && renderer->process) {
        if (renderer_should_run(renderer) && !renderer->waiting_for_unbind) {
            if (settings_changed)
                renderer_send_settings(renderer);
            if (playback_changed)
                renderer_send_playback(renderer);
        }
        return;
    }

    if (identity_input_changed) {
        g_clear_pointer(&renderer->startup_error, g_free);
        g_clear_pointer(&renderer->runtime_error, g_free);
        g_free(renderer->project_path);
        renderer->project_path = g_strdup(next_project);
        g_free(renderer->render_device);
        renderer->render_device = g_strdup(next_render_device);
        renderer_resolve_gpu(renderer);
        VividProjectTarget target = resolve_project_target(next_project);
        renderer->project_kind = target.kind;
        g_free(renderer->resource_path);
        renderer->resource_path = target.resource_path;
        renderer->descriptor = target.kind == VIVID_PROJECT_NONE
            ? NULL
            : vivid_renderer_registry_lookup_wallpaper_type(
                  renderer->registry,
                  project_kind_name(target.kind));
        if (target.kind != VIVID_PROJECT_NONE && !renderer->descriptor) {
            g_warning("VividProducerRenderer: route=%s registry has no renderer for type=%s",
                      renderer->route_id,
                      project_kind_name(target.kind));
        }
        g_message("VividProducerRenderer: route=%s resolved project=%s type=%s resource=%s",
                  renderer->route_id,
                  next_project,
                  project_kind_name(target.kind),
                  renderer->resource_path ? renderer->resource_path : "(none)");
    }
    if (renderer->project_kind == VIVID_PROJECT_SCENE) {
        g_free(renderer->resolved_assets_directory);
        renderer->resolved_assets_directory = vivid_scene_resolve_assets_directory(
            renderer->scene_assets_directory, renderer->scene_library_paths, next_project);
    }
    renderer_reconcile(renderer,
                       identity_input_changed ? "identity-config" : "runtime-config");
}

gboolean
vivid_producer_renderer_set_target_extent(VividProducerRenderer* renderer,
                                          guint32 width,
                                          guint32 height,
                                          gdouble scale)
{
    if (!renderer)
        return FALSE;
    const gfloat previous_scale = renderer_init_scale(renderer);
    renderer->target_scale = (gfloat)MAX(scale, 1.0);
    if (renderer->target_width == width && renderer->target_height == height &&
        previous_scale == renderer_init_scale(renderer))
        return FALSE;
    g_clear_pointer(&renderer->startup_error, g_free);
    renderer->target_width = width;
    renderer->target_height = height;
    renderer_reconcile(renderer, "target-extent");
    return TRUE;
}

static void
renderer_send_json_command(VividProducerRenderer* renderer,
                           guint16 opcode,
                           const gchar* json,
                           guint32 fixed_bytes,
                           guint32 length_offset)
{
    if (!renderer->process || !json)
        return;
    const gsize length = strlen(json);
    g_autofree guint8* payload = g_malloc0((gsize)fixed_bytes + length);
    vivid_renderer_wire_write_u32(payload + length_offset, (guint32)length);
    memcpy(payload + fixed_bytes, json, length);
    g_autoptr(GError) error = NULL;
    if (!vivid_renderer_process_send_runtime(renderer->process,
                                             opcode,
                                             payload,
                                             (gsize)fixed_bytes + length,
                                             NULL,
                                             &error)) {
        g_debug("VividProducerRenderer: route=%s runtime opcode=0x%04x deferred: %s",
                renderer->route_id,
                opcode,
                error->message);
    }
}

static void
renderer_send_playback(VividProducerRenderer* renderer)
{
    if (!renderer->process)
        return;
    guint8 payload[VIVID_RENDERER_SET_PLAYBACK_FIXED_BYTES] = {0};
    vivid_renderer_wire_write_u32(
        payload + VIVID_RENDERER_SET_PLAYBACK_PLAYING_OFFSET,
        renderer->playback_paused || renderer->playback_stopped ? 0u : 1u);
    vivid_renderer_wire_write_u32(
        payload + VIVID_RENDERER_SET_PLAYBACK_MUTED_OFFSET,
        renderer->muted ? 1u : 0u);
    vivid_renderer_wire_write_f32(
        payload + VIVID_RENDERER_SET_PLAYBACK_VOLUME_OFFSET,
        (gfloat)renderer->volume / 100.0f);
    (void)vivid_renderer_process_send_runtime(renderer->process,
                                              VIVID_RENDERER_MSG_SET_PLAYBACK,
                                              payload,
                                              sizeof(payload),
                                              NULL,
                                              NULL);
}

static void
renderer_send_audio(VividProducerRenderer* renderer)
{
    if (!renderer->process || !renderer->descriptor ||
        !vivid_renderer_descriptor_supports_event(renderer->descriptor,
                                                  "audio-samples"))
        return;
    const VividProducerAudioSamples* samples = &renderer->audio_samples;
    guint8 payload[VIVID_RENDERER_SET_AUDIO_SAMPLES_FIXED_BYTES + sizeof(samples->values)];
    vivid_renderer_wire_write_u32(payload + VIVID_RENDERER_SET_AUDIO_SAMPLES_COUNT_OFFSET,
                                  G_N_ELEMENTS(samples->values));
    vivid_renderer_wire_write_u64(payload + VIVID_RENDERER_SET_AUDIO_SAMPLES_TIME_USEC_OFFSET,
                                  samples->time_usec);
    for (gsize i = 0; i < G_N_ELEMENTS(samples->values); i++) {
        vivid_renderer_wire_write_f32(
            payload + VIVID_RENDERER_SET_AUDIO_SAMPLES_FIXED_BYTES + i * sizeof(float),
            samples->values[i]);
    }
    (void)vivid_renderer_process_send_runtime(renderer->process,
                                              VIVID_RENDERER_MSG_SET_AUDIO_SAMPLES,
                                              payload,
                                              sizeof(payload),
                                              NULL,
                                              NULL);
}

static void
renderer_send_media_state(VividProducerRenderer* renderer)
{
    if (!renderer->process || !renderer->descriptor ||
        !vivid_renderer_descriptor_supports_event(renderer->descriptor,
                                                  "media-state"))
        return;

    renderer_send_json_command(
        renderer,
        VIVID_RENDERER_MSG_SET_MEDIA_STATE,
        renderer->media_state_json,
        VIVID_RENDERER_SET_MEDIA_STATE_FIXED_BYTES,
        VIVID_RENDERER_SET_MEDIA_STATE_MEDIA_STATE_JSON_LENGTH_OFFSET);
}

static void
renderer_send_settings(VividProducerRenderer* renderer)
{
    g_autofree gchar* json = settings_json(renderer, FALSE, TRUE);
    renderer_send_json_command(renderer,
                               VIVID_RENDERER_MSG_SET_RUNTIME,
                               json,
                               VIVID_RENDERER_SET_RUNTIME_FIXED_BYTES,
                               VIVID_RENDERER_SET_RUNTIME_SETTINGS_JSON_LENGTH_OFFSET);
}

static void
renderer_send_runtime_state(VividProducerRenderer* renderer)
{
    if (!renderer->process)
        return;
    const VividRendererProcessState state =
        vivid_renderer_process_state(renderer->process);
    if (state != VIVID_RENDERER_PROCESS_NEGOTIATING &&
        state != VIVID_RENDERER_PROCESS_WAIT_FIRST_FRAME &&
        state != VIVID_RENDERER_PROCESS_ACTIVE)
        return;
    renderer_send_settings(renderer);
    renderer_send_playback(renderer);
    renderer_send_media_state(renderer);
    renderer_send_audio(renderer);
}

void
vivid_producer_renderer_set_playback_paused(VividProducerRenderer* renderer,
                                            gboolean paused)
{
    if (!renderer || renderer->playback_paused == !!paused)
        return;
    renderer->playback_paused = !!paused;
    renderer_send_playback(renderer);
    /* A full ring may have no further worker events until the retained
     * frame replaces the one currently displayed. Wake the route ourselves. */
    if (!paused && vivid_producer_renderer_pending_dmabuf_frame_count(renderer))
        renderer_notify_progress(renderer);
}

void
vivid_producer_renderer_set_playback_stopped(VividProducerRenderer* renderer,
                                             gboolean stopped)
{
    if (!renderer || renderer->playback_stopped == !!stopped)
        return;
    renderer->playback_stopped = !!stopped;
    renderer_reconcile(renderer, "playback-stop-policy");
}

void
vivid_producer_renderer_set_media_state_json(VividProducerRenderer* renderer,
                                             const gchar* media_state_json)
{
    if (!renderer)
        return;
    g_free(renderer->media_state_json);
    renderer->media_state_json = g_strdup(media_state_json
                                              ? media_state_json
                                              : default_media_state_json());
    /*
     * Media is an independent runtime event. Resending SET_RUNTIME and SET_PLAYBACK here makes the
     * scene worker configure twice with the previously committed media object before it receives
     * this new payload. Besides unnecessary configuration work, that stale replay can enqueue GPU
     * uploads for the outgoing cover immediately ahead of the real media transition.
     */
    renderer_send_media_state(renderer);
}

void
vivid_producer_renderer_set_audio_samples(VividProducerRenderer* renderer,
                                          const VividProducerAudioSamples* samples)
{
    renderer->audio_samples = *samples;
    renderer_send_audio(renderer);
}

guint64
vivid_producer_renderer_generation(VividProducerRenderer* renderer)
{
    return renderer ? renderer->generation : 0;
}

const gchar*
vivid_producer_renderer_project_path(VividProducerRenderer* renderer)
{
    return renderer ? renderer->project_path : NULL;
}

const gchar*
vivid_producer_renderer_user_properties_json(VividProducerRenderer* renderer)
{
    return renderer ? renderer->user_properties_json : NULL;
}

const VividGpuDeviceList*
vivid_producer_renderer_gpu_devices(VividProducerRenderer* renderer)
{
    return renderer ? &renderer->gpu_devices : NULL;
}

gboolean
vivid_producer_renderer_resolved_gpu(VividProducerRenderer* renderer,
                                     VividGpuDevice* out_device)
{
    if (!renderer || !renderer->resolved_gpu_valid || !out_device)
        return FALSE;
    *out_device = renderer->resolved_gpu;
    return TRUE;
}

gboolean
vivid_producer_renderer_write_frame(VividProducerRenderer* renderer,
                                    guint8* pixels,
                                    guint32 stride,
                                    guint32 width,
                                    guint32 height,
                                    guint64 sequence)
{
    (void)renderer;
    if (!pixels || stride < width * 4u)
        return FALSE;
    for (guint32 y = 0; y < height; y++) {
        guint8* row = pixels + (gsize)y * stride;
        for (guint32 x = 0; x < width; x++) {
            guint8* pixel = row + (gsize)x * 4u;
            pixel[0] = (guint8)(((x ^ y) + sequence * 7u) & 0xffu);
            pixel[1] = (guint8)((y + sequence * 5u) & 0xffu);
            pixel[2] = (guint8)((x + sequence * 3u) & 0xffu);
            pixel[3] = 0xffu;
        }
    }
    return TRUE;
}

gboolean
vivid_producer_renderer_prefers_dmabuf_buffers(VividProducerRenderer* renderer)
{
    return renderer && renderer->descriptor != NULL;
}

gboolean
vivid_producer_renderer_is_ready_for_dmabuf_negotiation(
    VividProducerRenderer* renderer)
{
    if (!renderer || renderer->waiting_for_unbind || !renderer_matches_process(renderer) ||
        renderer_extent_changed(renderer)) {
        return FALSE;
    }
    const VividRendererProcessState state =
        vivid_renderer_process_state(renderer->process);
    return state == VIVID_RENDERER_PROCESS_NEGOTIATING ||
        state == VIVID_RENDERER_PROCESS_WAIT_FIRST_FRAME ||
        state == VIVID_RENDERER_PROCESS_ACTIVE;
}

gboolean
vivid_producer_renderer_query_dmabuf_caps(
    VividProducerRenderer* renderer,
    VividProducerRendererDmaBufCaps* out_caps)
{
    if (!renderer || !out_caps || !renderer->process)
        return FALSE;
    const VividRendererProcessFormatCaps* caps =
        vivid_renderer_process_format_caps(renderer->process);
    if (!caps)
        return FALSE;
    memset(out_caps, 0, sizeof(*out_caps));
    /* A clone joining a live route must negotiate against the actual pool.
     * Its compositor may rank modifiers differently from the first output. */
    const VividRendererProcessPool* pool = vivid_renderer_process_pool(renderer->process);
    if (pool) {
        out_caps->n_caps = 1;
        out_caps->caps[0] = (VividProducerRendererDmaBufFormatCap) {
            .fourcc = pool->fourcc,
            .modifier = pool->modifier,
            .plane_count = pool->buffers[0].n_planes,
        };
        out_caps->memory_preference = pool->memory_source == VIVID_RENDERER_MEMORY_SOURCE_GPU_NATIVE
            ? VIVID_PRODUCER_DMABUF_MEMORY_DEVICE_LOCAL
            : VIVID_PRODUCER_DMABUF_MEMORY_HOST_VISIBLE;
        return TRUE;
    }
    out_caps->n_caps = MIN(caps->n_caps,
                           (guint32)VIVID_PRODUCER_RENDERER_DMABUF_MAX_CAPS);
    for (guint32 i = 0; i < out_caps->n_caps; i++) {
        out_caps->caps[i] = (VividProducerRendererDmaBufFormatCap) {
            .fourcc = caps->caps[i].fourcc,
            .modifier = caps->caps[i].modifier,
            .plane_count = caps->caps[i].plane_count,
        };
    }
    out_caps->memory_preference =
        (caps->memory_hints & VIVID_RENDERER_MEMORY_HINT_DEVICE_LOCAL) != 0
        ? VIVID_PRODUCER_DMABUF_MEMORY_DEVICE_LOCAL
        : VIVID_PRODUCER_DMABUF_MEMORY_HOST_VISIBLE;
    return out_caps->n_caps != 0;
}

static void
producer_buffer_set_init(VividProducerRendererBufferSet* set)
{
    memset(set, 0, sizeof(*set));
    for (guint32 buffer = 0; buffer < VIVID_PRODUCER_RENDERER_MAX_BUFFERS; buffer++) {
        for (guint32 plane = 0; plane < VIVID_PRODUCER_RENDERER_MAX_PLANES; plane++)
            set->buffers[buffer].planes[plane].fd = -1;
    }
}

void
vivid_producer_renderer_buffer_set_clear(VividProducerRendererBufferSet* set)
{
    if (!set)
        return;
    for (guint32 buffer = 0;
         buffer < MIN(set->n_buffers,
                      (guint32)VIVID_PRODUCER_RENDERER_MAX_BUFFERS);
         buffer++) {
        for (guint32 plane = 0;
             plane < MIN(set->buffers[buffer].n_planes,
                         (guint32)VIVID_PRODUCER_RENDERER_MAX_PLANES);
             plane++) {
            if (set->buffers[buffer].planes[plane].fd >= 0)
                close(set->buffers[buffer].planes[plane].fd);
        }
    }
    producer_buffer_set_init(set);
}

static gboolean
request_allows_fourcc(const VividProducerRendererDmaBufRequest* request,
                      guint32 fourcc)
{
    if (!request || request->n_allowed_fourccs == 0)
        return TRUE;
    for (guint32 i = 0; i < request->n_allowed_fourccs; i++) {
        if (request->allowed_fourccs[i] == fourcc)
            return TRUE;
    }
    return FALSE;
}

static guint32
memory_source_from_request(const VividProducerRendererDmaBufRequest* request,
                           const VividRendererProcessFormatCaps* caps)
{
    if (request &&
        request->memory_preference == VIVID_PRODUCER_DMABUF_MEMORY_DEVICE_LOCAL)
        return VIVID_RENDERER_MEMORY_SOURCE_GPU_NATIVE;
    if (request &&
        request->memory_preference == VIVID_PRODUCER_DMABUF_MEMORY_HOST_VISIBLE)
        return VIVID_RENDERER_MEMORY_SOURCE_GPU_LINEAR;
    return (caps->memory_hints & VIVID_RENDERER_MEMORY_HINT_DEVICE_LOCAL) != 0
        ? VIVID_RENDERER_MEMORY_SOURCE_GPU_NATIVE
        : VIVID_RENDERER_MEMORY_SOURCE_GPU_LINEAR;
}

VividProducerRendererDmaBufPrepareStatus
vivid_producer_renderer_prepare_dmabuf_buffers_ex(
    VividProducerRenderer* renderer,
    guint32 width,
    guint32 height,
    gdouble render_scale,
    const VividProducerRendererDmaBufRequest* request,
    VividProducerRendererBufferSet* out_set)
{
    if (!renderer || !out_set)
        return VIVID_PRODUCER_RENDERER_DMABUF_PREPARE_UNSUPPORTED;
    producer_buffer_set_init(out_set);
    vivid_producer_renderer_set_target_extent(renderer, width, height, render_scale);
    if (!vivid_producer_renderer_is_ready_for_dmabuf_negotiation(renderer))
        return VIVID_PRODUCER_RENDERER_DMABUF_PREPARE_NOT_READY;
    const VividRendererProcessFormatCaps* caps =
        vivid_renderer_process_format_caps(renderer->process);
    if (!caps)
        return VIVID_PRODUCER_RENDERER_DMABUF_PREPARE_NOT_READY;

    const VividRendererProcessState state =
        vivid_renderer_process_state(renderer->process);
    if (state == VIVID_RENDERER_PROCESS_NEGOTIATING) {
        guint32 fourcc = request && request->n_allowed_fourccs != 0
            ? request->allowed_fourccs[0]
            : caps->caps[0].fourcc;
        guint64 modifier = request && request->require_modifier
            ? request->required_modifier
            : caps->caps[0].modifier;
        guint32 plane_count = request && request->required_plane_count != 0
            ? request->required_plane_count
            : caps->caps[0].plane_count;
        gboolean supported = FALSE;
        for (guint32 i = 0; i < caps->n_caps; i++) {
            if (caps->caps[i].fourcc == fourcc &&
                caps->caps[i].modifier == modifier &&
                caps->caps[i].plane_count == plane_count) {
                supported = TRUE;
                break;
            }
        }
        if (!supported)
            return VIVID_PRODUCER_RENDERER_DMABUF_PREPARE_UNSUPPORTED;
        guint8 payload[VIVID_RENDERER_NEGOTIATE_BUFFERS_FIXED_BYTES] = {0};
        const guint32 memory_source = memory_source_from_request(request, caps);
        vivid_renderer_wire_write_u32(
            payload + VIVID_RENDERER_NEGOTIATE_BUFFERS_FOURCC_OFFSET,
            fourcc);
        vivid_renderer_wire_write_u32(
            payload + VIVID_RENDERER_NEGOTIATE_BUFFERS_WIDTH_OFFSET,
            width);
        vivid_renderer_wire_write_u32(
            payload + VIVID_RENDERER_NEGOTIATE_BUFFERS_HEIGHT_OFFSET,
            height);
        vivid_renderer_wire_write_u32(
            payload + VIVID_RENDERER_NEGOTIATE_BUFFERS_PLANE_COUNT_OFFSET,
            plane_count);
        vivid_renderer_wire_write_u32(
            payload + VIVID_RENDERER_NEGOTIATE_BUFFERS_POOL_SIZE_OFFSET,
            caps->pool_size_min);
        vivid_renderer_wire_write_u32(
            payload + VIVID_RENDERER_NEGOTIATE_BUFFERS_MEMORY_SOURCE_OFFSET,
            memory_source);
        vivid_renderer_wire_write_u32(
            payload + VIVID_RENDERER_NEGOTIATE_BUFFERS_SYNC_MODE_OFFSET,
            caps->sync_caps);
        vivid_renderer_wire_write_u64(
            payload + VIVID_RENDERER_NEGOTIATE_BUFFERS_MODIFIER_OFFSET,
            modifier);
        g_autoptr(GError) error = NULL;
        if (!vivid_renderer_process_send_negotiate_buffers(renderer->process,
                                                           payload,
                                                           sizeof(payload),
                                                           NULL,
                                                           &error)) {
            g_warning("VividProducerRenderer: route=%s negotiation failed: %s",
                      renderer->route_id,
                      error->message);
            return VIVID_PRODUCER_RENDERER_DMABUF_PREPARE_UNSUPPORTED;
        }
        return VIVID_PRODUCER_RENDERER_DMABUF_PREPARE_NOT_READY;
    }

    VividRendererProcessPool pool;
    g_autoptr(GError) error = NULL;
    if (!vivid_renderer_process_copy_pool(renderer->process, &pool, &error))
        return VIVID_PRODUCER_RENDERER_DMABUF_PREPARE_NOT_READY;
    if (pool.width != width || pool.height != height ||
        !request_allows_fourcc(request, pool.fourcc) ||
        (request && request->require_modifier &&
         request->required_modifier != pool.modifier) ||
        (request && request->required_plane_count != 0 &&
         request->required_plane_count != pool.buffers[0].n_planes)) {
        vivid_renderer_process_pool_clear(&pool);
        return VIVID_PRODUCER_RENDERER_DMABUF_PREPARE_UNSUPPORTED;
    }
    out_set->width = pool.width;
    out_set->height = pool.height;
    out_set->fourcc = pool.fourcc;
    out_set->modifier = pool.modifier;
    out_set->premultiplied =
        (pool.flags & VIVID_RENDERER_BUFFER_FLAG_PREMULTIPLIED) != 0;
    out_set->n_buffers = pool.n_buffers;
    for (guint32 buffer = 0; buffer < pool.n_buffers; buffer++) {
        out_set->buffers[buffer].index = pool.buffers[buffer].index;
        out_set->buffers[buffer].n_planes = pool.buffers[buffer].n_planes;
        for (guint32 plane = 0; plane < pool.buffers[buffer].n_planes; plane++) {
            out_set->buffers[buffer].planes[plane].fd =
                pool.buffers[buffer].planes[plane].fd;
            pool.buffers[buffer].planes[plane].fd = -1;
            out_set->buffers[buffer].planes[plane].stride =
                pool.buffers[buffer].planes[plane].stride;
            out_set->buffers[buffer].planes[plane].offset =
                pool.buffers[buffer].planes[plane].offset;
            out_set->buffers[buffer].size = MAX(
                out_set->buffers[buffer].size,
                pool.buffers[buffer].planes[plane].size);
        }
    }
    vivid_renderer_process_pool_clear(&pool);
    return VIVID_PRODUCER_RENDERER_DMABUF_PREPARE_OK;
}

gboolean
vivid_producer_renderer_prepare_dmabuf_buffers(
    VividProducerRenderer* renderer,
    guint32 width,
    guint32 height,
    gdouble render_scale,
    const VividProducerRendererDmaBufRequest* request,
    VividProducerRendererBufferSet* out_set)
{
    return vivid_producer_renderer_prepare_dmabuf_buffers_ex(renderer,
                                                              width,
                                                              height,
                                                              render_scale,
                                                              request,
                                                              out_set) ==
        VIVID_PRODUCER_RENDERER_DMABUF_PREPARE_OK;
}

gboolean
vivid_producer_renderer_next_dmabuf_frame(VividProducerRenderer* renderer,
                                          VividProducerRendererFrame* out_frame)
{
    if (!renderer || !renderer->process || !out_frame ||
        renderer->waiting_for_unbind)
        return FALSE;
    VividRendererProcessFrame frame = { .acquire_sync_fd = -1 };
    if (!vivid_renderer_process_take_frame(renderer->process, &frame))
        return FALSE;
    *out_frame = (VividProducerRendererFrame) {
        .buffer_index = frame.buffer_index,
        .source_frame_id = (gint32)frame.buffer_index,
        .sequence = frame.sequence,
        .target_time_usec = frame.target_time_usec,
        .acquire_sync_fd = frame.acquire_sync_fd,
        .release_point = frame.release_point,
        .renderer_instance_id =
            vivid_renderer_process_instance_id(renderer->process),
    };
    frame.acquire_sync_fd = -1;
    g_mutex_lock(&renderer->release_lock);
    renderer->last_published_release_point = MAX(
        renderer->last_published_release_point,
        out_frame->release_point);
    g_mutex_unlock(&renderer->release_lock);
    return TRUE;
}

guint
vivid_producer_renderer_pending_dmabuf_frame_count(
    VividProducerRenderer* renderer)
{
    return renderer && renderer->process
        ? vivid_renderer_process_pending_frame_count(renderer->process)
        : 0;
}

void
vivid_producer_renderer_set_progress_callback(
    VividProducerRenderer* renderer,
    VividProducerRendererProgressFunc callback,
    gpointer user_data)
{
    if (!renderer)
        return;
    renderer->progress_callback = callback;
    renderer->progress_data = user_data;
}

gboolean
vivid_producer_renderer_requires_worker(VividProducerRenderer* renderer)
{
    return renderer && renderer->project_path && *renderer->project_path &&
        renderer->target_width != 0 && renderer->target_height != 0 &&
        !renderer->playback_stopped;
}

gboolean
vivid_producer_renderer_worker_is_active(VividProducerRenderer* renderer)
{
    return renderer && !renderer->waiting_for_unbind && renderer_matches_process(renderer) &&
        !renderer_extent_changed(renderer) &&
        vivid_renderer_process_state(renderer->process) == VIVID_RENDERER_PROCESS_ACTIVE;
}

gboolean
vivid_producer_renderer_has_live_worker(VividProducerRenderer* renderer)
{
    return renderer && renderer->process &&
        !vivid_renderer_process_is_reaped(renderer->process);
}

const gchar*
vivid_producer_renderer_startup_error(VividProducerRenderer* renderer)
{
    if (!renderer)
        return "renderer is unavailable";
    if (renderer->startup_error)
        return renderer->startup_error;
    if (vivid_producer_renderer_requires_worker(renderer)) {
        if (!renderer->resource_path)
            return "configured project does not resolve to a renderer resource";
        if (!renderer->descriptor)
            return "renderer registry has no worker for the configured project type";
        if (!renderer->resolved_gpu_valid)
            return "configured render device did not resolve to a GPU";
        if (!renderer->manager)
            return "renderer process manager is unavailable";
    }
    return NULL;
}

const gchar*
vivid_producer_renderer_runtime_error(VividProducerRenderer* renderer)
{
    return renderer ? renderer->runtime_error : NULL;
}

JsonObject*
vivid_producer_renderer_dup_upscale_status(VividProducerRenderer* renderer)
{
    if (!renderer || !renderer->process || !renderer->process_was_active ||
        renderer->process_stop_requested || !renderer->upscale_status)
        return NULL;
    /* A settings change can precede the first frame rendered with that
     * preference. Keep the other texture class visible in the meantime. */
    const gboolean scene = renderer->project_kind == VIVID_PROJECT_SCENE;
    const gint video = scene ? renderer->scene_video_upscale : renderer->video_upscale;
    const gint image = scene ? renderer->scene_image_upscale : 0;
    if (!video && !image)
        return NULL;
    const struct {
        const gchar* key;
        gint mode;
    } wanted[] = {{"video", video}, {"image", image}};
    g_autoptr(JsonObject) entry = json_object_new();
    for (guint i = 0; i < G_N_ELEMENTS(wanted); ++i) {
        if (!wanted[i].mode || !json_object_has_member(renderer->upscale_status, wanted[i].key))
            continue;
        JsonObject* status = json_object_get_object_member(renderer->upscale_status, wanted[i].key);
        if (json_object_get_int_member(status, "mode") == wanted[i].mode)
            json_object_set_object_member(entry, wanted[i].key, json_object_ref(status));
    }
    return json_object_get_size(entry) ? g_steal_pointer(&entry) : NULL;
}

const GPtrArray*
vivid_producer_renderer_scene_errors(VividProducerRenderer* renderer)
{
    return renderer && renderer->process_was_active && !renderer->process_stop_requested
        ? renderer->scene_errors : NULL;
}

void
vivid_producer_renderer_clear_startup_error(VividProducerRenderer* renderer)
{
    if (renderer) {
        g_clear_pointer(&renderer->startup_error, g_free);
        g_clear_pointer(&renderer->runtime_error, g_free);
    }
}

gboolean
vivid_producer_renderer_request_dmabuf_frame(VividProducerRenderer* renderer,
                                             const gchar* reason)
{
    (void)reason;
    return renderer && renderer->process && !renderer->waiting_for_unbind;
}

gboolean
vivid_producer_renderer_get_clear_rgba(VividProducerRenderer* renderer,
                                       gfloat rgba[4])
{
    if (!renderer || !rgba)
        return FALSE;
    const gboolean web = renderer->project_kind == VIVID_PROJECT_WEB;
    rgba[0] = web ? 1.0f : 0.0f;
    rgba[1] = web ? 1.0f : 0.0f;
    rgba[2] = web ? 1.0f : 0.0f;
    rgba[3] = 1.0f;
    return TRUE;
}

static void
renderer_send_pointer(VividProducerRenderer* renderer,
                      guint16 opcode,
                      const guint8* payload,
                      gsize payload_length,
                      const gchar* event_name)
{
    if (!renderer || !renderer->process || !renderer->descriptor ||
        !vivid_renderer_descriptor_supports_event(renderer->descriptor, event_name))
        return;
    (void)vivid_renderer_process_send_runtime(renderer->process,
                                              opcode,
                                              payload,
                                              payload_length,
                                              NULL,
                                              NULL);
}

void
vivid_producer_renderer_pointer_motion(VividProducerRenderer* renderer,
                                       gdouble x,
                                       gdouble y)
{
    guint8 payload[VIVID_RENDERER_POINTER_MOTION_FIXED_BYTES] = {0};
    vivid_renderer_wire_write_f64(payload + VIVID_RENDERER_POINTER_MOTION_X_OFFSET, x);
    vivid_renderer_wire_write_f64(payload + VIVID_RENDERER_POINTER_MOTION_Y_OFFSET, y);
    renderer_send_pointer(renderer,
                          VIVID_RENDERER_MSG_POINTER_MOTION,
                          payload,
                          sizeof(payload),
                          "pointer-motion");
}

void
vivid_producer_renderer_pointer_button(VividProducerRenderer* renderer,
                                       guint32 button,
                                       gboolean pressed)
{
    guint8 payload[VIVID_RENDERER_POINTER_BUTTON_FIXED_BYTES] = {0};
    vivid_renderer_wire_write_u32(payload + VIVID_RENDERER_POINTER_BUTTON_BUTTON_OFFSET,
                                  button);
    vivid_renderer_wire_write_u32(payload + VIVID_RENDERER_POINTER_BUTTON_STATE_OFFSET,
                                  pressed ? 1u : 0u);
    renderer_send_pointer(renderer,
                          VIVID_RENDERER_MSG_POINTER_BUTTON,
                          payload,
                          sizeof(payload),
                          "pointer-button");
}

void
vivid_producer_renderer_pointer_axis(VividProducerRenderer* renderer,
                                     gdouble delta_x,
                                     gdouble delta_y)
{
    guint8 payload[VIVID_RENDERER_POINTER_AXIS_FIXED_BYTES] = {0};
    vivid_renderer_wire_write_f64(payload + VIVID_RENDERER_POINTER_AXIS_DELTA_X_OFFSET,
                                  delta_x);
    vivid_renderer_wire_write_f64(payload + VIVID_RENDERER_POINTER_AXIS_DELTA_Y_OFFSET,
                                  delta_y);
    renderer_send_pointer(renderer,
                          VIVID_RENDERER_MSG_POINTER_AXIS,
                          payload,
                          sizeof(payload),
                          "pointer-axis");
}

gboolean
vivid_producer_renderer_is_waiting_for_unbind(VividProducerRenderer* renderer)
{
    return renderer && renderer->waiting_for_unbind;
}

gboolean
vivid_producer_renderer_invalidate_dmabuf_pool(VividProducerRenderer* renderer,
                                               const gchar* reason,
                                               GError** error)
{
    if (!renderer) {
        g_set_error_literal(error,
                            G_IO_ERROR,
                            G_IO_ERROR_INVALID_ARGUMENT,
                            "renderer is required to invalidate a DMA-BUF pool");
        return FALSE;
    }
    if (renderer->waiting_for_unbind)
        return TRUE;
    if (!renderer->process) {
        g_set_error_literal(error,
                            G_IO_ERROR,
                            G_IO_ERROR_NOT_CONNECTED,
                            "renderer worker is unavailable while invalidating its DMA-BUF pool");
        return FALSE;
    }

    const VividRendererProcessState state =
        vivid_renderer_process_state(renderer->process);
    if (state == VIVID_RENDERER_PROCESS_QUIESCING ||
        state == VIVID_RENDERER_PROCESS_UNBINDING) {
        return TRUE;
    }
    if (state != VIVID_RENDERER_PROCESS_NEGOTIATING &&
        state != VIVID_RENDERER_PROCESS_WAIT_FIRST_FRAME &&
        state != VIVID_RENDERER_PROCESS_ACTIVE) {
        g_set_error(error,
                    G_IO_ERROR,
                    G_IO_ERROR_PENDING,
                    "renderer worker cannot invalidate its DMA-BUF pool while in %s",
                    vivid_renderer_process_state_name(state));
        return FALSE;
    }

    g_message("VividProducerRenderer: route=%s instance=%" G_GUINT64_FORMAT
              " retiring rejected DMA-BUF pool state=%s reason=%s",
              renderer->route_id,
              vivid_renderer_process_instance_id(renderer->process),
              vivid_renderer_process_state_name(state),
              reason && *reason ? reason : "consumer import rejected the pool");
    g_autoptr(GError) quiesce_error = NULL;
    if (vivid_renderer_process_request_quiesce(renderer->process,
                                               &quiesce_error))
        return TRUE;

    /*
     * Failure to enqueue QUIESCE leaves the worker/pool contract unusable. A
     * normal process failure advances the published generation in the state
     * observer above and drives the same route-wide UNBIND transaction.
     *
     * This termination is an owner-requested stop, not a startup failure of
     * the project: the worker may still be in WAIT_FIRST_FRAME, and without
     * this flag the FAILED transition would record a startup_error that stops
     * renderer_reconcile() from spawning the replacement worker.
     */
    g_warning("VividProducerRenderer: route=%s instance=%" G_GUINT64_FORMAT
              " failed to quiesce rejected DMA-BUF pool: %s",
              renderer->route_id,
              vivid_renderer_process_instance_id(renderer->process),
              quiesce_error ? quiesce_error->message : "unknown error");
    renderer->process_stop_requested = TRUE;
    vivid_renderer_process_terminate(
        renderer->process,
        reason && *reason ? reason : "failed to retire rejected DMA-BUF pool");
    return TRUE;
}

static gboolean
renderer_signal_point(VividProducerRenderer* renderer,
                      guint64 release_point,
                      GError** error)
{
    if (!renderer->process || vivid_renderer_process_is_reaped(renderer->process))
        return TRUE;
    return vivid_renderer_process_signal_release_point(renderer->process,
                                                       release_point,
                                                       error);
}

typedef struct
{
    VividProducerRenderer* renderer;
    guint64 instance_id;
    guint64 point;
} FailedRelease;

static gboolean
retire_failed_pool(gpointer data)
{
    FailedRelease* failure = data;
    VividProducerRenderer* renderer = failure->renderer;
    /* The control thread may already have retired or replaced this pool
     * while the reaper waited. A late failure must never stop the new one. */
    g_mutex_lock(&renderer->release_lock);
    const gboolean outstanding = renderer->process &&
        vivid_renderer_process_instance_id(renderer->process) == failure->instance_id &&
        renderer->last_signaled_release_point < failure->point;
    g_mutex_unlock(&renderer->release_lock);
    if (outstanding) {
        g_autoptr(GError) error = NULL;
        if (!vivid_producer_renderer_invalidate_dmabuf_pool(renderer,
                "consumer did not complete its frame release", &error))
            g_warning("VividProducerRenderer: cannot retire pool after release failure: %s",
                      error->message);
    }
    return G_SOURCE_REMOVE;
}

static void
failed_release_free(gpointer data)
{
    FailedRelease* failure = data;
    vivid_producer_renderer_free(failure->renderer);
    g_free(failure);
}

void
vivid_producer_renderer_fail_frame_release(VividProducerRenderer* renderer,
                                           guint64 renderer_instance_id,
                                           guint64 release_point)
{
    /* Quiescing and UNBIND are main-loop operations. Let the reaper keep
     * servicing other routes while the failed pool follows that barrier. */
    FailedRelease* failure = g_new(FailedRelease, 1);
    *failure = (FailedRelease) {
        .renderer = vivid_producer_renderer_ref(renderer),
        .instance_id = renderer_instance_id,
        .point = release_point,
    };
    g_idle_add_full(G_PRIORITY_DEFAULT, retire_failed_pool, failure, failed_release_free);
}

gboolean
vivid_producer_renderer_complete_frame_release(
    VividProducerRenderer* renderer,
    guint64 renderer_instance_id,
    guint64 release_point,
    GError** error)
{
    if (!renderer || release_point == 0)
        return FALSE;
    g_mutex_lock(&renderer->release_lock);
    if (!renderer->process ||
        vivid_renderer_process_instance_id(renderer->process) != renderer_instance_id) {
        g_mutex_unlock(&renderer->release_lock);
        return TRUE;
    }
    if (release_point <= renderer->last_signaled_release_point) {
        g_mutex_unlock(&renderer->release_lock);
        return TRUE;
    }
    /* The reaper completes frames in order. An unsent frame can finish on
     * the producer loop ahead of it and must wait for the missing point. */
    if (release_point != renderer->last_signaled_release_point + 1) {
        guint64* completed = g_new(guint64, 1);
        *completed = release_point;
        g_hash_table_add(renderer->completed_release_points, completed);
        g_mutex_unlock(&renderer->release_lock);
        return TRUE;
    }
    guint64 highest = release_point;
    if (g_hash_table_size(renderer->completed_release_points)) {
        guint64 next = highest + 1;
        while (g_hash_table_remove(renderer->completed_release_points, &next))
            highest = next++;
    }
    if (!renderer_signal_point(renderer, highest, error)) {
        g_mutex_unlock(&renderer->release_lock);
        return FALSE;
    }
    renderer->last_signaled_release_point = highest;
    g_mutex_unlock(&renderer->release_lock);
    return TRUE;
}

gboolean
vivid_producer_renderer_complete_unbind(VividProducerRenderer* renderer,
                                        GError** error)
{
    if (!renderer || !renderer->waiting_for_unbind)
        return TRUE;

    VividRendererProcess* quiesced = NULL;
    g_mutex_lock(&renderer->release_lock);
    if (renderer->process && !vivid_renderer_process_is_reaped(renderer->process)) {
        const VividRendererProcessState process_state =
            vivid_renderer_process_state(renderer->process);
        if (process_state == VIVID_RENDERER_PROCESS_FAILED ||
            process_state == VIVID_RENDERER_PROCESS_CRASHED ||
            process_state == VIVID_RENDERER_PROCESS_EXITED) {
            /*
             * A failed worker can never reuse an exported slot, so signaling
             * its release timeline is pointless, and reap destroys that
             * syncobj right after this state anyway. Complete the consumer
             * UNBIND directly so the reap callback can drive the replacement
             * worker without depending on a dying process's timeline.
             */
            renderer->waiting_for_unbind = FALSE;
            g_mutex_unlock(&renderer->release_lock);
            return TRUE;
        }

        /* QUIESCED closes the publication stream. UNBIND_DONE only retires
         * consumer imports: a compositor may still be reading the last image.
         * If any forwarded point is outstanding, leave it unsignaled and end
         * this worker. Its exported memory stays alive in the compositor.
         * Otherwise drain any unpublished tail and allow in-place resize. */
        const gboolean outstanding =
            renderer->last_signaled_release_point < renderer->last_published_release_point;
        const guint64 final_release_point = outstanding
            ? renderer->last_signaled_release_point
            : MAX(renderer->last_published_release_point,
                  vivid_renderer_process_last_release_point(renderer->process));
        if (final_release_point > renderer->last_signaled_release_point &&
            !renderer_signal_point(renderer,
                                   final_release_point,
                                   error)) {
            g_mutex_unlock(&renderer->release_lock);
            return FALSE;
        }
        renderer->last_signaled_release_point = final_release_point;
        g_hash_table_remove_all(renderer->completed_release_points);
        g_debug("VividProducerRenderer: route=%s instance=%" G_GUINT64_FORMAT
                " retired frame timeline published=%" G_GUINT64_FORMAT
                " accepted=%" G_GUINT64_FORMAT
                " signaled=%" G_GUINT64_FORMAT " queued=%u",
                renderer->route_id,
                vivid_renderer_process_instance_id(renderer->process),
                renderer->last_published_release_point,
                vivid_renderer_process_last_release_point(renderer->process),
                final_release_point,
                vivid_renderer_process_pending_frame_count(renderer->process));
        if (vivid_renderer_process_state(renderer->process) ==
            VIVID_RENDERER_PROCESS_UNBINDING) {
            quiesced = renderer->process;
        }

        /*
         * finish_unbind() transitions synchronously and invokes the process
         * observer. Clear the barrier before dropping the mutex and sending the
         * command so that observer re-entry cannot attempt to acquire this lock
         * for the same completed UNBIND transaction.
         */
        renderer->waiting_for_unbind = FALSE;
        g_mutex_unlock(&renderer->release_lock);
        const gboolean resize = !outstanding && renderer_should_run(renderer) &&
            renderer_matches_process(renderer) && renderer_extent_changed(renderer);
        if (quiesced && !vivid_renderer_process_finish_unbind(quiesced, resize, error)) {
            g_mutex_lock(&renderer->release_lock);
            if (renderer->process == quiesced &&
                vivid_renderer_process_state(quiesced) ==
                    VIVID_RENDERER_PROCESS_UNBINDING) {
                renderer->waiting_for_unbind = TRUE;
            }
            g_mutex_unlock(&renderer->release_lock);
            return FALSE;
        }
        return TRUE;
    }
    renderer->waiting_for_unbind = FALSE;
    renderer->process = NULL;
    g_mutex_unlock(&renderer->release_lock);
    renderer_reconcile(renderer, "crashed-worker-unbound");
    return TRUE;
}
