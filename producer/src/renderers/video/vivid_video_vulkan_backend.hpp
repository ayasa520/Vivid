/*
 * Protocol optimization changes in this file are derived from waywallen.
 * Source: local reference tree waywallen/ and upstream https://github.com/waywallen/waywallen.
 * Copyright owner for the waywallen-derived protocol optimization code:
 * https://github.com/hypengw <hypengwip@gmail.com>.
 */

#pragma once

#include "vivid_vulkan_dmabuf.h"
#include "vivid_vulkan_transfer.hpp"
#include "vivid_video_producer.h"
#include "Video/Upscale.hpp"
#ifdef WP_VIDEO_HAS_CUDA
#include "Video/CudaVulkanBuffer.hpp"
#endif

#include <drm/drm_fourcc.h>
#include <gst/gst.h>
#include <vulkan/vulkan.h>

#include <array>
#include <memory>
#include <optional>
#include <string>
#include <vector>

constexpr guint64 VIVID_VIDEO_DMABUF_MODIFIER = DRM_FORMAT_MOD_LINEAR;
constexpr guint VIVID_VIDEO_VULKAN_EXPORT_BUFFER_COUNT =
    VIVID_VIDEO_PRODUCER_MAX_BUFFERS;

enum class VividVideoVulkanExportMemory
{
    HostVisible,
    DeviceLocal,
};

struct VividVideoVulkanExportRequest
{
    uint32_t fourcc { 0 };
    uint64_t modifier { 0 };
    uint32_t plane_count { 1 };
    bool require_modifier { false };
    VividVideoVulkanExportMemory memory { VividVideoVulkanExportMemory::HostVisible };
};

namespace wallpaper::video {
class FrameFormat;
}

enum class VideoFillMode
{
    Cover = 1,
    Fill = 2,
    Stretch = 3,
};

// The CUDA sampler accepts fractional source coordinates. Vulkan blits and
// CPU conversion round the same placement to whole pixels at the boundary.
struct VideoPlacement
{
    double src_x, src_y;
    double sample_width, sample_height;
    uint32_t dst_x, dst_y;
    uint32_t draw_width, draw_height;
};

VideoPlacement
compute_video_placement(VideoFillMode mode, uint32_t src_width, uint32_t src_height,
                        uint32_t dst_width, uint32_t dst_height);

/*
 * The direct-video path owns its Vulkan runtime because it can run without any
 * scene renderer. Keeping every Vulkan object that can destroy or wait on that
 * device in this backend makes runtime ownership explicit, while the producer
 * publishes exported slots through the same route contract used by scene.
 */
struct VividVideoVulkanExportImage
{
    static constexpr uint32_t kMaxPlanes = vivid::vulkan::kMaxPlanes;

    VkDevice device { VK_NULL_HANDLE };
    VkImage image { VK_NULL_HANDLE };
    VkDeviceMemory memory { VK_NULL_HANDLE };
    VkDeviceSize size { 0 };
    uint32_t index { 0 };
    uint32_t width { 0 };
    uint32_t height { 0 };
    uint32_t stride { 0 };
    uint32_t offset { 0 };
    uint64_t modifier { DRM_FORMAT_MOD_LINEAR };
    int fd { -1 };
    uint32_t n_planes { 0 };
    std::array<int, kMaxPlanes> plane_fds { -1, -1, -1, -1 };
    std::array<uint32_t, kMaxPlanes> plane_strides {};
    std::array<uint32_t, kMaxPlanes> plane_offsets {};
    bool initialized { false };

    VividVideoVulkanExportImage() = default;
    VividVideoVulkanExportImage(const VividVideoVulkanExportImage&) = delete;
    VividVideoVulkanExportImage& operator=(const VividVideoVulkanExportImage&) = delete;
    VividVideoVulkanExportImage(VividVideoVulkanExportImage&& other) noexcept;
    VividVideoVulkanExportImage& operator=(VividVideoVulkanExportImage&& other) noexcept;
    ~VividVideoVulkanExportImage();

    explicit operator bool() const;
    void reset();
};

#ifdef WP_VIDEO_HAS_CUDA
/*
 * GPU-side ordering between the CUDA YUV420->RGBA kernel and the Vulkan
 * buffer->image copy, replacing the historical CuStreamSynchronize +
 * vkQueueWaitIdle CPU stalls:
 *
 *   kernel_done  timeline: CUDA signals value N after kernel N,
 *                          Vulkan submit N waits value N.
 *   copy_done    timeline: Vulkan submit N signals value N,
 *                          the CUDA stream waits value N before kernel N+1
 *                          rewrites the shared transfer buffer.
 *
 * Both semaphores are Vulkan-created, exported as OPAQUE_FD and imported into
 * the GStreamer CUDA context. Interop can fall back to synchronous uploads
 * as long as the Vulkan queue is still usable and prior copies have drained.
 */
struct VividVideoCudaSyncInterop
{
    VkDevice device { VK_NULL_HANDLE };
    VkSemaphore kernel_done { VK_NULL_HANDLE };
    VkSemaphore copy_done { VK_NULL_HANDLE };
    CUexternalSemaphore cuda_kernel_done {};
    CUexternalSemaphore cuda_copy_done {};
    GstCudaContext* cuda_context { nullptr };
    uint64_t kernel_value { 0 };
    uint64_t copy_value { 0 };
    bool valid { false };

    VividVideoCudaSyncInterop() = default;
    VividVideoCudaSyncInterop(const VividVideoCudaSyncInterop&) = delete;
    VividVideoCudaSyncInterop& operator=(const VividVideoCudaSyncInterop&) = delete;
    ~VividVideoCudaSyncInterop();

    void reset();
};
#endif

struct VividVideoVulkanImportedImage
{
    GstBuffer* buffer { nullptr };
    VkDevice device { VK_NULL_HANDLE };
    VkImage image { VK_NULL_HANDLE };
    VkDeviceMemory memory { VK_NULL_HANDLE };
    VkFormat format { VK_FORMAT_UNDEFINED };
    uint32_t width { 0 };
    uint32_t height { 0 };
    VkFormatFeatureFlags features { 0 };

    bool supports_linear_filter() const
    {
        constexpr auto required = VK_FORMAT_FEATURE_BLIT_SRC_BIT |
            VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
        return (features & required) == required;
    }

    VividVideoVulkanImportedImage() = default;
    VividVideoVulkanImportedImage(const VividVideoVulkanImportedImage&) = delete;
    VividVideoVulkanImportedImage& operator=(const VividVideoVulkanImportedImage&) = delete;
    ~VividVideoVulkanImportedImage();
};

struct VividVideoVulkanBackend
{
    VkInstance instance { VK_NULL_HANDLE };
    vivid::vulkan::TransferCaps transfer;
    VkDevice device { VK_NULL_HANDLE };
    VkQueue graphics_queue { VK_NULL_HANDLE };
    VkCommandPool command_pool { VK_NULL_HANDLE };
    PFN_vkGetMemoryFdKHR get_memory_fd { nullptr };
    VividVulkanDmaBufImporter importer {};
    PFN_vkGetSemaphoreFdKHR get_semaphore_fd { nullptr };
    PFN_vkGetFenceFdKHR get_fence_fd { nullptr };
    PFN_vkGetImageDrmFormatModifierPropertiesEXT get_image_drm_format_modifier_properties {
        nullptr
    };
    // The CPU converter reuses one mapped buffer, so it also reuses one
    // submission. CUDA can order successive writes on the GPU and records
    // a separate submission per export slot.
    struct Upload
    {
        VkCommandBuffer command { VK_NULL_HANDLE };
        VkFence fence { VK_NULL_HANDLE };
        VkSemaphore acquire { VK_NULL_HANDLE };
        bool pending { false };
        int completion_fd { -1 };
        std::string failure;
        // A CUDA mapping can point into the decoder's own surface pool.
        // The upload fence follows the kernel on the interop timeline.
        std::unique_ptr<GstBuffer, decltype(&gst_buffer_unref)> decoded { nullptr, gst_buffer_unref };

        bool check(VkResult result, const char* operation);
        bool check_optional(VkResult result, const char* operation);
        bool wait(VkDevice device);
    };
    std::array<Upload, VIVID_VIDEO_VULKAN_EXPORT_BUFFER_COUNT> uploads {};
    bool async_cuda_capable { false };
#ifdef WP_VIDEO_HAS_CUDA
    VividVideoCudaSyncInterop cuda_sync;
    std::unique_ptr<wallpaper::video::CudaVulkanBuffer> cuda_rgba_buffer;
#endif

    // The import and the decoder slot share the upload fence lifetime.
    std::optional<VividVideoVulkanImportedImage> pending_import;

    // Allocated only for software decoding, shared across export slots.
    VkDeviceSize staging_size {};
    VkBuffer staging_buffer { VK_NULL_HANDLE };
    VkDeviceMemory staging_memory { VK_NULL_HANDLE };
    void* staging_mapped { nullptr };
    std::array<VividVideoVulkanExportImage, VIVID_VIDEO_VULKAN_EXPORT_BUFFER_COUNT> images {};
    VkFormatFeatureFlags target_features { 0 };
    VkFormat target_format { VK_FORMAT_R8G8B8A8_UNORM };
    guint32 target_fourcc { DRM_FORMAT_ABGR8888 };
    uint64_t target_modifier { DRM_FORMAT_MOD_LINEAR };
    uint32_t in_progress_index { VIVID_VIDEO_VULKAN_EXPORT_BUFFER_COUNT - 1 };
    /*
     * Minification chain for imported VA frames. A linear blit only reaches two
     * source texels per output pixel, so a downscale beyond 2x is split into
     * halving steps through these device-local optimal-tiled images; they are
     * sized for the current source region and re-created when it changes.
     */
    struct DownsampleImage
    {
        VkImage image { VK_NULL_HANDLE };
        VkDeviceMemory memory { VK_NULL_HANDLE };
        uint32_t width { 0 };
        uint32_t height { 0 };
        VkFormat format { VK_FORMAT_UNDEFINED };
    };
    std::vector<DownsampleImage> downsample_chain;
    VkFormat downsample_probe_format { VK_FORMAT_UNDEFINED };
    bool downsample_format_supported { false };
    uint32_t last_downsample_steps { 0 };

    VividVideoVulkanBackend() = default;
    VividVideoVulkanBackend(const VividVideoVulkanBackend&) = delete;
    VividVideoVulkanBackend& operator=(const VividVideoVulkanBackend&) = delete;
    ~VividVideoVulkanBackend();

    bool probe(const VividGpuDevice& gpu_device);
    bool ensure(const VividGpuDevice& gpu_device,
                uint32_t width,
                uint32_t height,
                const VividVideoVulkanExportRequest& request);
    void release_output();
    void release_staging_buffer();
    VkResult ensure_staging_buffer(VkDeviceSize bytes);
    void reset();

    VividVideoVulkanExportImage& in_progress_image();
    guint32 in_progress_buffer_index() const { return in_progress_index; }
    void mark_frame_ready();
    const char* upload_failure() const;

    const auto& export_images() const { return images; }
    guint32 drm_fourcc() const { return target_fourcc; }
    guint64 drm_modifier() const { return target_modifier; }

#ifdef WP_VIDEO_HAS_CUDA
    VkResult ensure_cuda_buffer(const wallpaper::video::CudaFrame& frame, VkDeviceSize size);

    /*
     * Async CUDA/Vulkan ordering helpers. ensure_cuda_sync_interop() may fail
     * on a driver without the required extensions. Synchronous transfers
     * remain available unless upload_failure() reports a terminal error.
     * Call the stream helpers with the GStreamer CUDA context pushed.
     */
    bool ensure_cuda_sync_interop(GstCudaContext* cuda_context);
    bool cuda_sync_interop_valid() const { return cuda_sync.valid; }
    bool cuda_stream_wait_copy_done(CUstream stream);
    bool cuda_stream_signal_kernel_done(CUstream stream);
#endif

    // Success transfers ownership of the acquire SYNC_FD to the caller.
    // Synchronous uploads leave it at -1 for the worker's signaled fence.
    bool submit_upload(Upload& upload, bool from_cuda, int& acquire_fd);
    void drain_decoder_inputs();

    int upscale_mode {};
    struct UpscaleRequest {
        uint32_t width, height;
        VkFormat format;
        int mode;
        VideoFillMode fit;
        bool operator==(const UpscaleRequest&) const = default;
    } upscale_request {};
    VkRect2D upscale_input {};
    std::shared_ptr<wallpaper::video::Upscale> upscale;
    VkResult upscale_error { VK_SUCCESS };
    bool prepare_upscale(uint32_t width, uint32_t height, VkFormat format, VideoFillMode fit);
    bool skip_upscale(VkResult error);
    // CUDA and the CPU converter both need a native-size input when a
    // filter runs. On allocation failure release the filter and retry this
    // same frame through the normal output-size conversion path.
    template <typename Allocate>
    bool prepare_rgba_upload(uint32_t width, uint32_t height, VideoFillMode fit, Allocate allocate)
    {
        if (!prepare_upscale(width, height, target_format, fit))
            return false;
        if (upscale) {
            const auto status = allocate(static_cast<VkDeviceSize>(width) * height * 4);
            if (upload_failure())
                return false;
            if (status == VK_SUCCESS)
                return true;
            if (!skip_upscale(status))
                return false;
        }
        const auto& target = in_progress_image();
        return allocate(static_cast<VkDeviceSize>(target.width) * target.height * 4) == VK_SUCCESS &&
               !upload_failure();
    }

    bool blit_upscaled(VkCommandBuffer cmd);
    bool submit_rgba_buffer(VkBuffer rgba_buffer, GstBuffer* cuda_source, int& acquire_fd);
    bool submit_software_frame(wallpaper::video::FrameFormat& format,
                               GstBuffer* buffer, VideoFillMode mode, int& acquire_fd);

    const VividVideoVulkanImportedImage*
    submit_va_frame(const wallpaper::video::FrameFormat& format,
                    GstBuffer* buffer, VideoFillMode fill_mode, int& acquire_fd);

private:
    bool submit_imported_image(const VividVideoVulkanImportedImage& source,
                               VideoFillMode fill_mode, int& acquire_fd);
};
