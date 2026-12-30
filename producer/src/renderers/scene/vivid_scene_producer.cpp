/*
 * Protocol optimization changes in this file are derived from waywallen.
 * Source: local reference tree waywallen/ and upstream https://github.com/waywallen/waywallen.
 * Copyright owner for the waywallen-derived protocol optimization code:
 * https://github.com/hypengw <hypengwip@gmail.com>.
 */

#include "vivid_scene_producer.h"
#include "vivid_gpu_devices.h"
#include "vivid_producer_frame_route.hpp"

#include <drm/drm_fourcc.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <optional>
#include <string>
#include <typeinfo>
#include <vector>

#include "vivid_scene_project.hpp"

#include "SceneWallpaper.hpp"
#include "SceneWallpaperSurface.hpp"
#include "Utils/Logging.h"
#include "Vulkan/include/Vulkan/VulkanExSwapchain.hpp"

using vivid::scene::SceneProject;
using vivid::scene::build_scene_media_state_from_json;
using vivid::scene::configure_scene_wallpaper;
using vivid::scene::ensure_scene_wallpaper;
using vivid::scene::load_scene_project_with_overrides;
using vivid::scene::sync_scene_audio_samples;
using vivid::scene::sync_scene_media_state;
using vivid::scene::sync_scene_user_properties;
using vivid::scene::to_wallpaper_fill_mode;
using vivid::producer::DmabufBufferSetView;
using vivid::producer::ProducerFrameRoute;

namespace
{

constexpr const char* CACHE_DIR_NAME = "vivid_scene_producer";
constexpr guint32     DEFAULT_SCENE_FOURCC = DRM_FORMAT_ABGR8888;
constexpr guint32     SCENE_RELEASE_GATE_TIMEOUT_MSEC = 600u;
constexpr gint64      SCENE_MISSED_FRAME_LOG_INTERVAL_USEC =
    2 * G_TIME_SPAN_SECOND;

#ifndef DRM_FORMAT_MOD_INVALID
#define DRM_FORMAT_MOD_INVALID ((1ULL << 56) - 1)
#endif

const char* bool_to_string(bool value) { return value ? "true" : "false"; }

struct SceneDmaBufRequest {
    guint32 fourcc { DEFAULT_SCENE_FOURCC };
    guint64 modifier { DRM_FORMAT_MOD_LINEAR };
    bool require_modifier { true };
    VividSceneProducerDmaBufMemoryPreference memory_preference {
        VIVID_SCENE_PRODUCER_DMABUF_MEMORY_HOST_VISIBLE
    };
};

} // namespace

struct _VividSceneProducer
{
    SceneProject project;
    std::string project_dir;
    std::string user_properties_json;
    std::string media_state_json;
    std::string render_device { "auto" };
    // The render thread receives a copy of RenderInitInfo with non-owning
    // spans. Keep both IDs alive and stable until that renderer shuts down.
    std::array<guint8, VIVID_GPU_DEVICE_UUID_BYTES> resolved_gpu_uuid {};
    std::array<guint8, VIVID_GPU_DEVICE_UUID_BYTES> resolved_driver_uuid {};
    VividGpuDevice resolved_gpu {};
    bool resolved_gpu_valid { false };
    std::shared_ptr<wallpaper::WPSceneScriptMediaState> media_state {
        std::make_shared<wallpaper::WPSceneScriptMediaState>()
    };
    std::shared_ptr<std::vector<float>> audio_samples {
        std::make_shared<std::vector<float>>()
    };

    bool scene_ready { false };
    bool render_requested { false };
    bool playing { true };
    bool muted { false };
    double volume { 1.0 };
    int fill_mode { 1 };
    int fps { 30 };
    bool reflections { true };
    int volumetrics { 2 };
    int shadows { 2 };
    int postprocessing { 1 };
    int antialiasing { 1 };
    int texture_resolution { 0 };
    int video_upscale {};
    int image_upscale {};
    VividFrameUpscaleStatus upscale_status {};
    bool use_library_shaders { false };
    bool active_library_shaders { false };
    std::optional<std::string> requested_assets_directory;
    guint32 width { 0 };
    guint32 height { 0 };
    double render_scale { 1.0 };
    SceneDmaBufRequest dmabuf_request {};
    VividSceneProducerDmaBufPrepareStatus last_dmabuf_prepare_status {
        VIVID_SCENE_PRODUCER_DMABUF_PREPARE_NOT_READY
    };
    ProducerFrameRoute frame_route { "VividSceneProducer" };
    VividRendererReleaseGate release_gate {};
    bool release_gate_valid { false };
    VividSceneProducerFrameCallback frame_callback { nullptr };
    gpointer frame_callback_user_data { nullptr };
    std::shared_ptr<wallpaper::SceneLoadErrorCallback> load_error_callback;
    bool logged_waiting_for_frame { false };
    guint64 missed_frame_count { 0 };
    gint64 last_missed_frame_summary_usec { 0 };
    bool logged_waiting_for_swapchain { false };
    bool logged_swapchain_type_mismatch { false };
    bool logged_empty_swapchain_handles { false };

    // Destroy the scene first so its workers finish while the borrowed GPU
    // identifiers and the rest of the producer state are still alive.
    std::unique_ptr<wallpaper::SceneWallpaper> scene;
};

namespace
{

void reset_scene_runtime(VividSceneProducer* self) {
    if (!self)
        return;

    self->scene.reset();
    self->scene_ready = false;
    self->render_requested = false;
    self->width = 0;
    self->height = 0;
    self->render_scale = 1.0;
    self->dmabuf_request = SceneDmaBufRequest {};
    self->last_dmabuf_prepare_status =
        VIVID_SCENE_PRODUCER_DMABUF_PREPARE_NOT_READY;
    self->frame_route.reset();
    self->logged_waiting_for_frame = false;
    self->missed_frame_count = 0;
    self->last_missed_frame_summary_usec = 0;
    self->logged_waiting_for_swapchain = false;
    self->logged_swapchain_type_mismatch = false;
    self->logged_empty_swapchain_handles = false;
}

/*
 * A project switch does not need a new Vulkan device.  SceneWallpaper already
 * treats PROPERTY_SOURCE as a long-lived backend reload: the render thread
 * replaces the parsed scene and its render graph while VulkanRender, the
 * allocator, and the exported swapchain stay alive.  Keep only the producer
 * side frame bookkeeping here; destroying self->scene would reopen the
 * NVIDIA/Vulkan device and makes every monitor wallpaper switch accumulate
 * driver-owned state in the daemon process.
 */
void reset_scene_project_frame_state(VividSceneProducer* self) {
    if (!self)
        return;

    self->frame_route.reset();
    self->logged_waiting_for_frame = false;
    self->missed_frame_count = 0;
    self->last_missed_frame_summary_usec = 0;
    self->logged_waiting_for_swapchain = false;
    self->logged_swapchain_type_mismatch = false;
    self->logged_empty_swapchain_handles = false;
}

SceneDmaBufRequest normalize_scene_dmabuf_request(
    const VividSceneProducerDmaBufRequest* request)
{
    SceneDmaBufRequest normalized {};
    if (!request)
        return normalized;

    normalized.fourcc = request->fourcc ? request->fourcc : DEFAULT_SCENE_FOURCC;
    normalized.modifier = request->require_modifier
        ? request->modifier
        : DRM_FORMAT_MOD_LINEAR;
    normalized.require_modifier = request->require_modifier;
    normalized.memory_preference = request->memory_preference;
    return normalized;
}

bool scene_dmabuf_requests_equal(const SceneDmaBufRequest& a,
                                 const SceneDmaBufRequest& b)
{
    return a.fourcc == b.fourcc &&
        a.modifier == b.modifier &&
        a.require_modifier == b.require_modifier &&
        a.memory_preference == b.memory_preference;
}

bool scene_output_extent_changed(const VividSceneProducer* self,
                                 guint32                   width,
                                 guint32                   height)
{
    return self->width != width ||
        self->height != height;
}

wallpaper::ExternalFrameMemoryPreference
to_wallpaper_memory_preference(VividSceneProducerDmaBufMemoryPreference preference)
{
    switch (preference) {
    case VIVID_SCENE_PRODUCER_DMABUF_MEMORY_DEVICE_LOCAL:
        return wallpaper::ExternalFrameMemoryPreference::DeviceLocal;
    case VIVID_SCENE_PRODUCER_DMABUF_MEMORY_HOST_VISIBLE:
        return wallpaper::ExternalFrameMemoryPreference::HostVisible;
    case VIVID_SCENE_PRODUCER_DMABUF_MEMORY_DEFAULT:
    default:
        return wallpaper::ExternalFrameMemoryPreference::Default;
    }
}

const char*
scene_memory_preference_name(VividSceneProducerDmaBufMemoryPreference preference)
{
    switch (preference) {
    case VIVID_SCENE_PRODUCER_DMABUF_MEMORY_DEVICE_LOCAL:
        return "device-local";
    case VIVID_SCENE_PRODUCER_DMABUF_MEMORY_HOST_VISIBLE:
        return "host-visible";
    case VIVID_SCENE_PRODUCER_DMABUF_MEMORY_DEFAULT:
    default:
        return "default";
    }
}

void apply_scene_runtime_properties(wallpaper::SceneWallpaper& scene,
                                    double                     volume,
                                    gboolean                   muted,
                                    int                        fill_mode,
                                    int                        fps,
                                    bool                       reflections,
                                    int                        volumetrics,
                                    int                        shadows,
                                    int                        postprocessing,
                                    int                        antialiasing,
                                    int                        texture_resolution) {
    scene.setPropertyFloat(wallpaper::PROPERTY_VOLUME, static_cast<float>(volume));
    scene.setPropertyBool(wallpaper::PROPERTY_MUTED, muted);
    scene.setPropertyInt32(
        wallpaper::PROPERTY_FILLMODE,
        static_cast<int32_t>(to_wallpaper_fill_mode(fill_mode)));
    scene.setPropertyInt32(wallpaper::PROPERTY_FPS, fps);
    scene.setPropertyBool(wallpaper::PROPERTY_REFLECTIONS, reflections);
    scene.setPropertyInt32(wallpaper::PROPERTY_VOLUMETRICS, volumetrics);
    scene.setPropertyInt32(wallpaper::PROPERTY_SHADOWS, shadows);
    scene.setPropertyInt32(wallpaper::PROPERTY_POSTPROCESSING, postprocessing);
    scene.setPropertyInt32(wallpaper::PROPERTY_ANTIALIASING, antialiasing);
    scene.setPropertyInt32(wallpaper::PROPERTY_TEXTURE_RESOLUTION, texture_resolution);
}

void apply_scene_script_runtime_objects(VividSceneProducer* self) {
    if (!self || !self->scene)
        return;

    /*
     * SceneWallpaper owns project/user properties, while media state and audio
     * samples are live desktop facts pushed by the consumer. Keep this bridge
     * explicit so scene recreation, project switches, and runtime media updates
     * all go through the same property-object synchronization path.
     */
    sync_scene_media_state(*self->scene, self->media_state);
    sync_scene_audio_samples(*self->scene, self->audio_samples);
}

bool scene_wait_release_gate(const VividRendererReleaseGate& gate, guint32 buffer_index)
{
    if (gate.abi_version != VIVID_RENDERER_RELEASE_GATE_ABI_VERSION ||
        !gate.wait_release) {
        return true;
    }

    if (gate.wait_release(gate.user_data,
                          buffer_index,
                          SCENE_RELEASE_GATE_TIMEOUT_MSEC)) {
        return true;
    }

    g_warning("VividSceneProducer: release gate timed out for offscreen "
              "slot=%u timeout-ms=%u; skipping scene frame",
              buffer_index,
              SCENE_RELEASE_GATE_TIMEOUT_MSEC);
    return false;
}

void scene_apply_release_gate_callback(VividSceneProducer* self)
{
    if (!self || !self->scene)
        return;

    if (!self->release_gate_valid) {
        self->scene->setOffscreenFrameReleaseCallback({});
        return;
    }

    const VividRendererReleaseGate gate = self->release_gate;
    self->scene->setOffscreenFrameReleaseCallback([gate](std::uint32_t buffer_index) {
        return scene_wait_release_gate(gate, buffer_index);
    });
}

void scene_apply_frame_ready_callback(VividSceneProducer* self)
{
    if (!self || !self->scene)
        return;

    if (!self->frame_callback) {
        self->scene->setOffscreenFrameReadyCallback({});
        return;
    }

    const VividSceneProducerFrameCallback callback = self->frame_callback;
    gpointer user_data = self->frame_callback_user_data;
    self->scene->setOffscreenFrameReadyCallback(
        [callback, user_data](std::uint32_t) { callback(user_data); });
}

void scene_note_missing_frame(VividSceneProducer* self)
{
    // Missing-frame summaries are development instrumentation. A production poll must
    // neither read the clock nor update counters when the ring has no new frame yet.
    if constexpr (!wallpaper::diagnostics::Enabled) return;
    if (!self)
        return;

    const gint64 now = g_get_monotonic_time();
    self->missed_frame_count++;

    if (!self->logged_waiting_for_frame) {
        LOG_INFO("VividSceneProducer: swapchain has no frame available yet");
        self->logged_waiting_for_frame = true;
        self->missed_frame_count = 0;
        self->last_missed_frame_summary_usec = now;
        return;
    }

    if (self->last_missed_frame_summary_usec == 0)
        self->last_missed_frame_summary_usec = now;

    if (now - self->last_missed_frame_summary_usec >=
        SCENE_MISSED_FRAME_LOG_INTERVAL_USEC) {
        const double elapsed_sec =
            (now - self->last_missed_frame_summary_usec) / 1000000.0;
        LOG_INFO("VividSceneProducer: still waiting for swapchain frames "
                  "missed=%" G_GUINT64_FORMAT " interval=%.2fs",
                  self->missed_frame_count,
                  elapsed_sec);
        self->missed_frame_count = 0;
        self->last_missed_frame_summary_usec = now;
    }
}

} // namespace

VividSceneProducer*
vivid_scene_producer_new(void)
{
    return new VividSceneProducer();
}

void
vivid_scene_producer_free(VividSceneProducer* self)
{
    delete self;
}

void
vivid_scene_producer_set_upscale(VividSceneProducer* self, int video, int image)
{
    g_return_if_fail(self != nullptr);
    if (self->scene && self->scene_ready) {
        if (self->video_upscale != video)
            self->scene->setPropertyInt32(wallpaper::PROPERTY_VIDEO_UPSCALE, video);
        if (self->image_upscale != image)
            self->scene->setPropertyInt32(wallpaper::PROPERTY_IMAGE_UPSCALE, image);
    }
    self->video_upscale = video;
    self->image_upscale = image;
}

void
vivid_scene_producer_set_assets(VividSceneProducer* self,
                                gboolean use_library_shaders,
                                const gchar* assets_directory)
{
    g_return_if_fail(self != nullptr);
    self->use_library_shaders = !!use_library_shaders;
    if (assets_directory)
        self->requested_assets_directory = assets_directory;
    else
        self->requested_assets_directory.reset();
}

gboolean
vivid_scene_producer_configure(VividSceneProducer* self,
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
                                const VividGpuDevice* resolved_gpu)
{
    g_return_val_if_fail(self != nullptr, FALSE);

    SceneProject project;
    if (!load_scene_project_with_overrides(project_dir,
                                           user_properties_json,
                                           project,
                                           "producer",
                                           self->requested_assets_directory
                                               ? self->requested_assets_directory->c_str()
                                               : nullptr)) {
        g_warning("VividSceneProducer: rejected project reload because project load failed: %s",
                  project_dir ? project_dir : "(null)");
        return FALSE;
    }

    const bool project_changed =
        self->active_library_shaders != self->use_library_shaders ||
        self->project.scene_path != project.scene_path ||
        self->project.assets_path != project.assets_path ||
        self->project_dir != (project_dir ? project_dir : "");
    const gboolean next_muted = !!muted;
    const double next_volume = std::clamp(volume, 0.0, 1.0);
    const int next_fill_mode = std::clamp(fill_mode, 1, 3);
    const int next_fps = std::clamp(fps, 5, 240);
    const bool next_reflections = !!reflections;
    const int next_volumetrics = std::clamp(volumetrics, 0, 4);
    const int next_shadows = std::clamp(shadows, 0, 4);
    const int next_postprocessing = std::clamp(postprocessing, 0, 3);
    const int next_antialiasing = std::clamp(antialiasing, 0, 3);
    const int next_texture_resolution = std::clamp(texture_resolution, 0, 2);
    const std::string next_render_device =
        render_device && *render_device ? render_device : "auto";
    const bool next_resolved_gpu_valid = resolved_gpu != nullptr;
    const VividGpuDevice next_resolved_gpu =
        next_resolved_gpu_valid ? *resolved_gpu : VividGpuDevice {};
    const bool user_properties_changed =
        self->user_properties_json != (user_properties_json ? user_properties_json : "");
    const bool runtime_properties_changed =
        self->muted != next_muted ||
        std::abs(self->volume - next_volume) > 0.0001 ||
        self->fill_mode != next_fill_mode ||
        self->fps != next_fps ||
        self->reflections != next_reflections ||
        self->volumetrics != next_volumetrics ||
        self->shadows != next_shadows ||
        self->postprocessing != next_postprocessing ||
        self->antialiasing != next_antialiasing ||
        self->texture_resolution != next_texture_resolution;
    const bool render_device_changed =
        self->render_device != next_render_device ||
        self->resolved_gpu_valid != next_resolved_gpu_valid ||
        (self->resolved_gpu_valid &&
         !vivid_gpu_device_runtime_equal(&self->resolved_gpu, &next_resolved_gpu));

    self->project = std::move(project);
    self->project_dir = project_dir ? project_dir : "";
    self->user_properties_json = user_properties_json ? user_properties_json : "";
    self->muted = next_muted;
    self->volume = next_volume;
    self->fill_mode = next_fill_mode;
    self->fps = next_fps;
    self->reflections = next_reflections;
    self->volumetrics = next_volumetrics;
    self->shadows = next_shadows;
    self->postprocessing = next_postprocessing;
    self->antialiasing = next_antialiasing;
    self->texture_resolution = next_texture_resolution;
    self->render_device = next_render_device;
    self->resolved_gpu = next_resolved_gpu;
    self->resolved_gpu_valid = next_resolved_gpu_valid;

    LOG_INFO("VividSceneProducer: configure project=%s project-changed=%s user-properties-changed=%s runtime-properties-changed=%s gpu-changed=%s muted=%s volume=%.3f fill-mode=%d fps=%d reflections=%s volumetrics=%d shadows=%d postprocessing=%d antialiasing=%d texture-resolution=%d render-device=%s",
              self->project_dir.c_str(),
              bool_to_string(project_changed),
              bool_to_string(user_properties_changed),
              bool_to_string(runtime_properties_changed),
              bool_to_string(render_device_changed),
              bool_to_string(self->muted),
              self->volume,
              self->fill_mode,
              self->fps,
              bool_to_string(self->reflections),
              self->volumetrics,
              self->shadows,
              self->postprocessing,
              self->antialiasing,
              self->texture_resolution,
              self->render_device.c_str());

    if (render_device_changed) {
        /*
         * Producer mode exports the scene renderer's swapchain directly as DMA-BUFs.
         * Project changes can leave the old swapchain tied to the outgoing assets,
         * while render-device changes must rebuild Vulkan and VideoTextureCache on
         * the newly selected physical device. In both cases keep the public buffer
         * contract empty until prepare_buffers() creates a fresh renderer generation.
         */
        reset_scene_runtime(self);
    } else if (project_changed) {
        /* Keep the initialized SceneWallpaper/Vulkan device across reloads. */
        reset_scene_project_frame_state(self);
    }

    if (!ensure_scene_wallpaper(self->scene,
                                CACHE_DIR_NAME,
                                "producer",
                                self->project))
        return FALSE;
    scene_apply_release_gate_callback(self);
    scene_apply_frame_ready_callback(self);

    if (project_changed || !self->scene_ready) {
        if (self->load_error_callback) {
            self->scene->setPropertyObject(wallpaper::PROPERTY_LOAD_ERROR_CALLBACK,
                                           self->load_error_callback);
        }
        // Stage the selection with the project before PROPERTY_SOURCE
        // triggers the single reparse on the existing render device.
        self->active_library_shaders = self->use_library_shaders;
        self->scene->setPropertyBool(wallpaper::PROPERTY_BUILTIN_SHADERS,
                                     !self->use_library_shaders);
        self->scene->setPropertyInt32(wallpaper::PROPERTY_VIDEO_UPSCALE, self->video_upscale);
        self->scene->setPropertyInt32(wallpaper::PROPERTY_IMAGE_UPSCALE, self->image_upscale);
        configure_scene_wallpaper(*self->scene,
                                  self->project,
                                  self->volume,
                                  self->muted,
                                  self->fill_mode,
                                  self->fps,
                                  self->reflections,
                                  self->volumetrics,
                                  self->shadows,
                                  self->postprocessing,
                                  self->antialiasing,
                                  self->texture_resolution);
        self->scene_ready = true;
    } else {
        // A failed live import leaves the previous binding in use. An explicit
        // configure with the same selection can retry once the file is available.
        if (user_properties_changed || self->scene->userTextureRetryPending())
            sync_scene_user_properties(*self->scene, self->project);
        if (runtime_properties_changed)
            apply_scene_runtime_properties(*self->scene,
                                           self->volume,
                                           self->muted,
                                           self->fill_mode,
                                           self->fps,
                                           self->reflections,
                                           self->volumetrics,
                                           self->shadows,
                                           self->postprocessing,
                                           self->antialiasing,
                                           self->texture_resolution);
    }

    apply_scene_script_runtime_objects(self);

    if (self->playing)
        self->scene->play();
    else
        self->scene->pause();

    return TRUE;
}

void
vivid_scene_producer_set_playing(VividSceneProducer* self, gboolean playing)
{
    g_return_if_fail(self != nullptr);

    self->playing = !!playing;
    if (!self->scene)
        return;

    if (self->playing)
        self->scene->play();
    else
        self->scene->pause();
}

void
vivid_scene_producer_request_frame(VividSceneProducer* self, const gchar* reason)
{
    g_return_if_fail(self != nullptr);

    (void)reason;

    if (!self->scene)
        return;

    /*
     * Producer-owned DMA-BUF handoff needs one real rendered slot before
     * BIND_BUFFERS is safe. When policy pause has stopped the scene timer,
     * posting a single draw does not change the user's playback state or
     * restart the periodic timer.
     */
    self->scene->requestFrame();
}

#if WESCENE_ENABLE_DIAGNOSTICS
// Capture entry points share the producer's scene and event plumbing, but are absent from the
// release worker. Normal playback and paused-buffer negotiation use request_frame() above.
gboolean
vivid_scene_producer_step(VividSceneProducer* self)
{
    g_return_val_if_fail(self != nullptr, FALSE);

    if (!self->scene)
        return FALSE;

    return self->scene->requestFrame() ? TRUE : FALSE;
}

gboolean
vivid_scene_producer_flush(VividSceneProducer* self, guint timeout_ms)
{
    g_return_val_if_fail(self != nullptr, FALSE);

    if (!self->scene)
        return FALSE;

    return self->scene->flush(std::chrono::milliseconds(timeout_ms)) ? TRUE : FALSE;
}

gboolean
vivid_scene_producer_wait_scene_ready(VividSceneProducer* self, guint timeout_ms)
{
    g_return_val_if_fail(self != nullptr, FALSE);

    if (!self->scene)
        return FALSE;

    /*
     * Scene installation is the tail of a chain that crosses both renderer
     * threads (Vulkan init on the render thread, parse on the main thread,
     * install on the render thread again), so a single barrier cannot wait for
     * it. Poll the installed flag, then cross the renderer barriers once it is
     * set so the install message itself has completed before capture begins.
     */
    const gint64 deadline = g_get_monotonic_time() + static_cast<gint64>(timeout_ms) * 1000;
    for (;;) {
        if (self->scene->sceneLoaded() || self->scene->sceneLoadFailed()) {
            // A second configure may already be queued while the load state
            // still describes its predecessor. Cross both queues before
            // interpreting a terminal state, then wait again if the new
            // source is still being installed.
            const gint64 remaining = deadline - g_get_monotonic_time();
            if (remaining <= 0 ||
                !self->scene->flush(std::chrono::milliseconds((remaining + 999) / 1000)))
                return FALSE;
            if (self->scene->sceneLoaded())
                return TRUE;
            if (self->scene->sceneLoadFailed())
                return FALSE;
        }
        if (g_get_monotonic_time() >= deadline)
            return FALSE;
        g_usleep(2000);
    }
}

#endif

void
vivid_scene_producer_set_pointer_motion(VividSceneProducer* self,
                                         gdouble              x,
                                         gdouble              y)
{
    g_return_if_fail(self != nullptr);

    if (!self->scene || self->width == 0 || self->height == 0)
        return;

    const double nx = std::clamp(x / static_cast<double>(self->width), 0.0, 1.0);
    const double ny = std::clamp(y / static_cast<double>(self->height), 0.0, 1.0);
    self->scene->mouseInput(nx, ny);
}

void
vivid_scene_producer_set_pointer_button(VividSceneProducer* self,
                                         guint32              button,
                                         gboolean             pressed)
{
    g_return_if_fail(self != nullptr);

    if (!self->scene)
        return;

    if (button == 1)
        self->scene->mouseLeftButton(!!pressed);
}

void
vivid_scene_producer_set_media_state_json(VividSceneProducer* self,
                                           const gchar*         media_state_json)
{
    g_return_if_fail(self != nullptr);

    self->media_state_json = media_state_json ? media_state_json : "";
    self->media_state =
        build_scene_media_state_from_json(self->media_state_json.c_str(), "producer-runtime");

    if (self->scene)
        sync_scene_media_state(*self->scene, self->media_state);

    LOG_INFO("VividSceneProducer: media state applied title='%s' artist='%s' "
              "has-thumbnail=%s thumbnail=%dx%d",
              self->media_state ? self->media_state->title.c_str() : "",
              self->media_state ? self->media_state->artist.c_str() : "",
              self->media_state && self->media_state->has_thumbnail ? "true" : "false",
              self->media_state ? self->media_state->thumbnail_width : 0,
              self->media_state ? self->media_state->thumbnail_height : 0);
}

void
vivid_scene_producer_set_audio_samples_f32(VividSceneProducer* self,
                                           const gfloat* samples,
                                           guint32 count)
{
    g_return_if_fail(self != nullptr);

    self->audio_samples = std::make_shared<std::vector<float>>(samples, samples + count);

    if (self->scene)
        sync_scene_audio_samples(*self->scene, self->audio_samples);
}

void
vivid_scene_producer_set_release_gate(VividSceneProducer*          self,
                                      const VividRendererReleaseGate* gate)
{
    g_return_if_fail(self != nullptr);

    if (gate && gate->abi_version == VIVID_RENDERER_RELEASE_GATE_ABI_VERSION &&
        gate->wait_release) {
        self->release_gate = *gate;
        self->release_gate_valid = true;
    } else {
        self->release_gate = {};
        self->release_gate_valid = false;
    }
    scene_apply_release_gate_callback(self);
}

void
vivid_scene_producer_set_load_error_callback(VividSceneProducer* self,
                                             VividSceneLoadErrorCallback callback,
                                             gpointer user_data)
{
    self->load_error_callback = std::make_shared<wallpaper::SceneLoadErrorCallback>(
        [callback, user_data](const std::string& message) {
            callback(message.c_str(), user_data);
        });
}

void
vivid_scene_producer_set_frame_callback(VividSceneProducer*             self,
                                        VividSceneProducerFrameCallback callback,
                                        gpointer                        user_data)
{
    g_return_if_fail(self != nullptr);

    self->frame_callback = callback;
    self->frame_callback_user_data = user_data;
    scene_apply_frame_ready_callback(self);
}

gboolean
vivid_scene_producer_query_dmabuf_caps(VividSceneProducer*           self,
                                       VividSceneProducerDmaBufCaps* out_caps)
{
    g_return_val_if_fail(self != nullptr, FALSE);
    g_return_val_if_fail(out_caps != nullptr, FALSE);

    memset(out_caps, 0, sizeof(*out_caps));
    if (!self->resolved_gpu_valid || self->resolved_gpu.scene_dmabuf_n_caps == 0) {
        g_warning("VividSceneProducer: resolved GPU returned no Scene DMA-BUF capabilities");
        return FALSE;
    }

    for (guint32 i = 0; i < self->resolved_gpu.scene_dmabuf_n_caps; i++) {
        if (out_caps->n_caps == VIVID_SCENE_PRODUCER_DMABUF_MAX_CAPS)
            break;
        const auto& cap = self->resolved_gpu.scene_dmabuf_caps[i];
        out_caps->caps[out_caps->n_caps++] = {
            .fourcc = cap.fourcc, .modifier = cap.modifier, .plane_count = cap.plane_count
        };
    }
    out_caps->memory_preference = vivid_gpu_device_has_scene_modifiers(&self->resolved_gpu)
        ? VIVID_SCENE_PRODUCER_DMABUF_MEMORY_DEVICE_LOCAL
        : VIVID_SCENE_PRODUCER_DMABUF_MEMORY_HOST_VISIBLE;
    LOG_INFO("VividSceneProducer: publishing %u GPU-filtered DMA-BUF capabilities "
              "render-node=%s memory-preference=%s",
              out_caps->n_caps,
              self->resolved_gpu.render_node,
              out_caps->memory_preference ==
                      VIVID_SCENE_PRODUCER_DMABUF_MEMORY_DEVICE_LOCAL
                  ? "device-local"
                  : "host-visible");
    return out_caps->n_caps > 0;
}

gboolean
vivid_scene_producer_prepare_buffers_with_request(
    VividSceneProducer*                    self,
    guint32                                width,
    guint32                                height,
    gdouble                                render_scale,
    const VividSceneProducerDmaBufRequest* request,
    VividSceneProducerBufferSet*           out_set)
{
    g_return_val_if_fail(self != nullptr, FALSE);
    g_return_val_if_fail(out_set != nullptr, FALSE);

    vivid::producer::init_dmabuf_buffer_set(*out_set);
    self->last_dmabuf_prepare_status =
        VIVID_SCENE_PRODUCER_DMABUF_PREPARE_NOT_READY;

    if (!self->scene_ready || !self->scene) {
        g_warning("VividSceneProducer: cannot prepare buffers before a scene project is configured");
        return FALSE;
    }

    width = std::clamp(width, 1u, 8192u);
    height = std::clamp(height, 1u, 8192u);
    render_scale = std::max(1.0, static_cast<double>(render_scale));
    const SceneDmaBufRequest dmabuf_request = normalize_scene_dmabuf_request(request);
    if (!self->resolved_gpu_valid || (request && request->plane_count > 1) ||
        !vivid_gpu_device_supports_scene_dmabuf(&self->resolved_gpu,
                                                dmabuf_request.fourcc,
                                                dmabuf_request.modifier)) {
        g_warning("VividSceneProducer: unsupported DMA-BUF fourcc=0x%08x "
                  "modifier=0x%016" G_GINT64_MODIFIER "x on %s",
                  dmabuf_request.fourcc, dmabuf_request.modifier, self->render_device.c_str());
        self->last_dmabuf_prepare_status =
            VIVID_SCENE_PRODUCER_DMABUF_PREPARE_UNSUPPORTED;
        return FALSE;
    }

    const bool output_extent_changed =
        self->render_requested &&
        scene_output_extent_changed(self, width, height);
    const bool dmabuf_contract_changed =
        self->render_requested &&
        !scene_dmabuf_requests_equal(self->dmabuf_request, dmabuf_request);

    if (!self->render_requested) {
        const VividGpuDevice& gpu_device = self->resolved_gpu;

        wallpaper::RenderInitInfo info {};
        info.offscreen = true;
        info.export_mode = wallpaper::ExternalFrameExportMode::DMA_BUF;
        // Multiple Vulkan drivers can expose the same physical device. Keep
        // the scene on the driver that negotiated the DMA-BUF formats.
        self->resolved_gpu_uuid = std::to_array(gpu_device.uuid);
        self->resolved_driver_uuid = std::to_array(gpu_device.driver_uuid);
        info.uuid = self->resolved_gpu_uuid;
        info.driver_uuid = self->resolved_driver_uuid;
        info.render_node = gpu_device.render_node;
        const bool explicit_non_linear_modifier =
            dmabuf_request.require_modifier &&
            dmabuf_request.modifier != DRM_FORMAT_MOD_LINEAR &&
            dmabuf_request.modifier != DRM_FORMAT_MOD_INVALID;
        info.offscreen_tiling = explicit_non_linear_modifier
            ? wallpaper::TexTiling::OPTIMAL
            : wallpaper::TexTiling::LINEAR;
        info.export_drm_fourcc = dmabuf_request.fourcc;
        info.export_drm_modifiers = explicit_non_linear_modifier
            ? std::vector<uint64_t> { dmabuf_request.modifier }
            : std::vector<uint64_t> {};
        info.export_memory_preference =
            to_wallpaper_memory_preference(dmabuf_request.memory_preference);
        info.width = static_cast<uint16_t>(width);
        info.height = static_cast<uint16_t>(height);
        info.render_scale = render_scale;

        LOG_INFO("VividSceneProducer: initVulkan offscreen DMA-BUF %ux%u render-scale=%.3f fourcc=0x%x device=%s (%s)",
                  width,
                  height,
                  render_scale,
                  dmabuf_request.fourcc,
                  gpu_device.name,
                  gpu_device.render_node[0] ? gpu_device.render_node : "unknown-node");
        self->scene->initVulkan(info);
        self->width = width;
        self->height = height;
        self->render_scale = render_scale;
        self->dmabuf_request = dmabuf_request;
        self->render_requested = true;
        self->logged_waiting_for_swapchain = false;
        self->logged_swapchain_type_mismatch = false;
        self->logged_empty_swapchain_handles = false;
        if (self->playing)
            self->scene->play();
        else
            self->scene->pause();
    }

    auto* base_swapchain = self->scene->exSwapchain();
    if (!base_swapchain) {
        if (self->scene->vulkanInitFailed()) {
            self->last_dmabuf_prepare_status = VIVID_SCENE_PRODUCER_DMABUF_PREPARE_UNSUPPORTED;
            return FALSE;
        }
        if (!self->logged_waiting_for_swapchain) {
            /*
             * SceneWallpaper::initVulkan() posts initialization to the renderer
             * thread. A producer output can ask for BIND_BUFFERS before that
             * message has created the offscreen swapchain; the producer should
             * keep retrying instead of binding a diagnostic GBM buffer.
             */
            LOG_INFO("VividSceneProducer: waiting for Vulkan DMA-BUF swapchain "
                      "after initVulkan request size=%ux%u render-scale=%.3f",
                      self->width,
                      self->height,
                      self->render_scale);
            self->logged_waiting_for_swapchain = true;
        }
        return FALSE;
    }

    auto* swapchain = dynamic_cast<wallpaper::vulkan::VulkanExSwapchain*>(base_swapchain);
    if (!swapchain) {
        if (!self->logged_swapchain_type_mismatch) {
            g_warning("VividSceneProducer: scene swapchain is not a Vulkan "
                      "DMA-BUF swapchain type=%s width=%u height=%u",
                      typeid(*base_swapchain).name(),
                      base_swapchain->width(),
                      base_swapchain->height());
            self->logged_swapchain_type_mismatch = true;
        }
        self->last_dmabuf_prepare_status =
            VIVID_SCENE_PRODUCER_DMABUF_PREPARE_UNSUPPORTED;
        return FALSE;
    }

    if (output_extent_changed || dmabuf_contract_changed) {
        const bool explicit_non_linear_modifier =
            dmabuf_request.require_modifier &&
            dmabuf_request.modifier != DRM_FORMAT_MOD_LINEAR &&
            dmabuf_request.modifier != DRM_FORMAT_MOD_INVALID;
        const wallpaper::TexTiling tiling = explicit_non_linear_modifier
            ? wallpaper::TexTiling::OPTIMAL
            : wallpaper::TexTiling::LINEAR;
        const std::vector<uint64_t> modifiers = explicit_non_linear_modifier
            ? std::vector<uint64_t> { dmabuf_request.modifier }
            : std::vector<uint64_t> {};

        /*
         * Physical output dimensions and consumer import requirements belong to
         * the exported buffer generation. Reconfigure that generation while the
         * scene retains its script instances, timers, camera path and fixed
         * private targets. Allocation runs synchronously on the render thread;
         * its successful extent handoff also refreshes screen-bound resources
         * and notifies the retained script host before rendering resumes.
         */
        /*
         * The display may still be sampling a slot from the previous export
         * generation.  Wait through the same release gate used before a scene
         * render reuses a slot; this makes it safe for VulkanExSwapchain to
         * destroy the old VkImages instead of retaining one generation for
         * every failed modifier negotiation.
         */
        for (guint buffer_index = 0; buffer_index < 3; buffer_index++) {
            if (!scene_wait_release_gate(self->release_gate, buffer_index)) {
                self->last_dmabuf_prepare_status =
                    VIVID_SCENE_PRODUCER_DMABUF_PREPARE_NOT_READY;
                return false;
            }
        }

        LOG_INFO("VividSceneProducer: output contract changed %ux%u scale=%.3f "
                  "modifier=0x%016" G_GINT64_MODIFIER "x memory=%s -> %ux%u scale=%.3f "
                  "modifier=0x%016" G_GINT64_MODIFIER "x memory=%s; "
                  "reconfiguring exported buffers",
                  self->width,
                  self->height,
                  self->render_scale,
                  static_cast<guint64>(self->dmabuf_request.modifier),
                  scene_memory_preference_name(self->dmabuf_request.memory_preference),
                  width,
                  height,
                  render_scale,
                  static_cast<guint64>(dmabuf_request.modifier),
                  scene_memory_preference_name(dmabuf_request.memory_preference));
        if (!self->scene->reconfigureOffscreenExport(
                width,
                height,
                tiling,
                wallpaper::ExternalFrameExportMode::DMA_BUF,
                dmabuf_request.fourcc,
                modifiers,
                to_wallpaper_memory_preference(dmabuf_request.memory_preference))) {
            g_warning("VividSceneProducer: failed to reconfigure scene DMA-BUF "
                      "route modifier=0x%016" G_GINT64_MODIFIER "x memory=%s",
                      static_cast<guint64>(dmabuf_request.modifier),
                      scene_memory_preference_name(dmabuf_request.memory_preference));
            self->last_dmabuf_prepare_status =
                VIVID_SCENE_PRODUCER_DMABUF_PREPARE_UNSUPPORTED;
            return FALSE;
        }
        self->width = width;
        self->height = height;
        self->dmabuf_request = dmabuf_request;
        self->logged_waiting_for_frame = false;
        self->logged_waiting_for_swapchain = false;
        self->logged_empty_swapchain_handles = false;
    }

    // Width and height already specify physical buffer pixels. The scale is
    // output metadata; changing it alone preserves buffers and authored text size.
    self->render_scale = render_scale;

    auto handles = swapchain->handlesSnapshot();
    if (handles.empty()) {
        if (!self->logged_empty_swapchain_handles) {
            g_warning("VividSceneProducer: Vulkan DMA-BUF swapchain has no handles");
            self->logged_empty_swapchain_handles = true;
        }
        self->last_dmabuf_prepare_status =
            VIVID_SCENE_PRODUCER_DMABUF_PREPARE_NOT_READY;
        return FALSE;
    }

    DmabufBufferSetView route_set;
    route_set.width = width;
    route_set.height = height;
    route_set.fourcc = dmabuf_request.fourcc;
    route_set.modifier = wallpaper::ExHandle::INVALID_DRM_MODIFIER;
    route_set.premultiplied = FALSE;

    for (const auto& frame : handles) {
        if (!frame.isDmabuf() || frame.n_planes != 1 || frame.drm_fourcc != route_set.fourcc) {
            g_warning("VividSceneProducer: exported frame id=%d is not a "
                      "supported DMA-BUF frame type=%d is-dmabuf=%s size=%dx%d "
                      "fourcc=0x%x modifier=0x%016" G_GINT64_MODIFIER
                      "x n-planes=%u primary-fd=%d",
                      frame.id(),
                      static_cast<int>(frame.handle_type),
                      bool_to_string(frame.isDmabuf()),
                      frame.width,
                      frame.height,
                      frame.drm_fourcc,
                      static_cast<guint64>(frame.drm_modifier),
                      frame.n_planes,
                      frame.primaryFd());
            vivid_scene_producer_buffer_set_clear(out_set);
            self->last_dmabuf_prepare_status =
                VIVID_SCENE_PRODUCER_DMABUF_PREPARE_UNSUPPORTED;
            return FALSE;
        }

        if (route_set.n_buffers >= vivid::producer::kFrameRouteMaxBuffers) {
            g_warning("VividSceneProducer: too many swapchain buffers limit=%u",
                      vivid::producer::kFrameRouteMaxBuffers);
            vivid_scene_producer_buffer_set_clear(out_set);
            self->last_dmabuf_prepare_status =
                VIVID_SCENE_PRODUCER_DMABUF_PREPARE_UNSUPPORTED;
            return FALSE;
        }

        const guint64 frame_modifier =
            frame.drm_modifier == wallpaper::ExHandle::INVALID_DRM_MODIFIER
                ? DRM_FORMAT_MOD_LINEAR
                : frame.drm_modifier;
        if (dmabuf_request.require_modifier && frame_modifier != dmabuf_request.modifier) {
            g_warning("VividSceneProducer: exported scene DMA-BUF modifier mismatch "
                      "frame-id=%d expected=0x%016" G_GINT64_MODIFIER
                      "x actual=0x%016" G_GINT64_MODIFIER "x",
                      frame.id(),
                      static_cast<guint64>(dmabuf_request.modifier),
                      static_cast<guint64>(frame_modifier));
            vivid_scene_producer_buffer_set_clear(out_set);
            self->last_dmabuf_prepare_status =
                VIVID_SCENE_PRODUCER_DMABUF_PREPARE_UNSUPPORTED;
            return FALSE;
        }
        if (!dmabuf_request.require_modifier && frame_modifier != DRM_FORMAT_MOD_LINEAR) {
            g_warning("VividSceneProducer: refusing non-linear scene DMA-BUF "
                      "frame-id=%d modifier=0x%016" G_GINT64_MODIFIER "x",
                      frame.id(),
                      static_cast<guint64>(frame_modifier));
            vivid_scene_producer_buffer_set_clear(out_set);
            self->last_dmabuf_prepare_status =
                VIVID_SCENE_PRODUCER_DMABUF_PREPARE_UNSUPPORTED;
            return FALSE;
        }

        if (route_set.modifier == wallpaper::ExHandle::INVALID_DRM_MODIFIER)
            route_set.modifier = frame_modifier;
        if (route_set.modifier != frame_modifier) {
            g_warning("VividSceneProducer: mixed modifiers are not supported "
                      "in one buffer generation first=0x%016" G_GINT64_MODIFIER
                      "x frame=0x%016" G_GINT64_MODIFIER "x frame-id=%d",
                      static_cast<guint64>(route_set.modifier),
                      static_cast<guint64>(frame_modifier),
                      frame.id());
            vivid_scene_producer_buffer_set_clear(out_set);
            self->last_dmabuf_prepare_status =
                VIVID_SCENE_PRODUCER_DMABUF_PREPARE_UNSUPPORTED;
            return FALSE;
        }

        auto& buffer = route_set.buffers[route_set.n_buffers++];
        buffer.index = static_cast<guint32>(frame.id());
        buffer.size = static_cast<guint64>(frame.size);
        buffer.n_planes = frame.n_planes;
        for (guint plane = 0; plane < frame.n_planes; plane++) {
            const int source_fd = frame.planes[plane].fd >= 0
                ? frame.planes[plane].fd
                : frame.primaryFd();
            buffer.planes[plane].fd = source_fd;
            buffer.planes[plane].stride = frame.planes[plane].stride;
            buffer.planes[plane].offset = frame.planes[plane].offset;
        }

        route_set.premultiplied = frame.premultiplied;
    }

    if (route_set.modifier == wallpaper::ExHandle::INVALID_DRM_MODIFIER)
        route_set.modifier = DRM_FORMAT_MOD_LINEAR;

    if (!self->frame_route.publish_buffer_set(route_set, *out_set)) {
        self->last_dmabuf_prepare_status =
            VIVID_SCENE_PRODUCER_DMABUF_PREPARE_UNSUPPORTED;
        return FALSE;
    }

    LOG_INFO("VividSceneProducer: prepared DMA-BUF buffer set %ux%u render-scale=%.3f "
              "buffers=%u modifier=0x%016" G_GINT64_MODIFIER "x",
              out_set->width,
              out_set->height,
              self->render_scale,
              out_set->n_buffers,
              static_cast<guint64>(out_set->modifier));
    if (out_set->n_buffers == 0)
        return FALSE;

    self->last_dmabuf_prepare_status =
        VIVID_SCENE_PRODUCER_DMABUF_PREPARE_OK;
    return TRUE;
}

gboolean
vivid_scene_producer_prepare_buffers(VividSceneProducer*          self,
                                      guint32                       width,
                                      guint32                       height,
                                      gdouble                       render_scale,
                                      VividSceneProducerBufferSet* out_set)
{
    return vivid_scene_producer_prepare_buffers_with_request(self,
                                                            width,
                                                            height,
                                                            render_scale,
                                                            nullptr,
                                                            out_set);
}

VividSceneProducerDmaBufPrepareStatus
vivid_scene_producer_get_last_dmabuf_prepare_status(VividSceneProducer* self)
{
    g_return_val_if_fail(self != nullptr,
                         VIVID_SCENE_PRODUCER_DMABUF_PREPARE_UNSUPPORTED);
    return self->last_dmabuf_prepare_status;
}

gboolean
vivid_scene_producer_next_frame(VividSceneProducer*      self,
                                 VividSceneProducerFrame* out_frame)
{
    g_return_val_if_fail(self != nullptr, FALSE);
    g_return_val_if_fail(out_frame != nullptr, FALSE);

    memset(out_frame, 0, sizeof(*out_frame));
    out_frame->acquire_sync_fd = -1;

    auto* swapchain = self->scene ? self->scene->exSwapchain() : nullptr;
    if (!swapchain) return FALSE;

    auto* frame = swapchain->eatFrame();
    if (!frame) {
        scene_note_missing_frame(self);
        return FALSE;
    }

    self->frame_route.write_ready_frame(static_cast<guint32>(frame->id()),
                                        frame->id(),
                                        *out_frame);
    out_frame->render_sequence = swapchain->presentedSequence();
    const auto status = [](const wallpaper::UpscaleStatus& source) -> VividUpscaleStatus {
        return { source.mode, source.upscaled, source.restored, source.skipped, source.error };
    };
    self->upscale_status = { status(frame->upscale.video), status(frame->upscale.image),
                             frame->upscale.reduced_image_resolution };
    /*
     * Pipelined offscreen rendering publishes the slot before its GPU work has
     * completed and stashes the exported acquire sync-file with the slot. When
     * the renderer fell back to synchronous fence waits this stays -1 and the
     * worker substitutes a pre-signaled fence.
     */
    out_frame->acquire_sync_fd = swapchain->takeAcquireFd(
        static_cast<std::size_t>(frame->id()));
    return TRUE;
}

VividVideoUpscaleStatus
vivid_scene_producer_upscale_status(const VividSceneProducer* self)
{
    return self->upscale_status.video;
}

VividFrameUpscaleStatus
vivid_scene_producer_frame_upscale_status(const VividSceneProducer* self)
{
    return self->upscale_status;
}

void
vivid_scene_producer_buffer_set_clear(VividSceneProducerBufferSet* set)
{
    if (!set)
        return;

    vivid::producer::clear_dmabuf_buffer_set(*set);
}
