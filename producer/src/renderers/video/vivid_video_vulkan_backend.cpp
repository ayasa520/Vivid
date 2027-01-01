/*
 * Protocol optimization changes in this file are derived from waywallen.
 * Source: local reference tree waywallen/ and upstream https://github.com/waywallen/waywallen.
 * Copyright owner for the waywallen-derived protocol optimization code:
 * https://github.com/hypengw <hypengwip@gmail.com>.
 */

#include "vivid_video_vulkan_backend.hpp"
#include "vivid_video_upscale.hpp"
#include "../../../../common/vivid_sync_file.h"
#include "../../../../common/vivid_vulkan_sync.h"
#include "Video/Decode.hpp"
#include "Video/DmaBufFrame.hpp"
#include "Video/DmaBufTransfer.hpp"

#include <gst/video/video.h>
#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cmath>
#include <cstdint>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <utility>

#ifdef WP_VIDEO_HAS_CUDA
extern "C" {
CUresult CUDAAPI CuCtxSynchronize(void);
CUresult CUDAAPI CuImportExternalSemaphore(
    CUexternalSemaphore* extSem_out,
    const CUDA_EXTERNAL_SEMAPHORE_HANDLE_DESC* semHandleDesc);
CUresult CUDAAPI CuDestroyExternalSemaphore(CUexternalSemaphore extSem);
CUresult CUDAAPI CuSignalExternalSemaphoresAsync(
    const CUexternalSemaphore* extSemArray,
    const CUDA_EXTERNAL_SEMAPHORE_SIGNAL_PARAMS* paramsArray,
    unsigned int numExtSems,
    CUstream stream);
CUresult CUDAAPI CuWaitExternalSemaphoresAsync(
    const CUexternalSemaphore* extSemArray,
    const CUDA_EXTERNAL_SEMAPHORE_WAIT_PARAMS* paramsArray,
    unsigned int numExtSems,
    CUstream stream);
}
#endif

VideoPlacement
compute_video_placement(VideoFillMode mode, uint32_t src_width, uint32_t src_height,
                        uint32_t dst_width, uint32_t dst_height)
{
    const double width = src_width;
    const double height = src_height;
    VideoPlacement result { 0, 0, width, height, 0, 0, dst_width, dst_height };

    if (mode == VideoFillMode::Fill) {
        const double scale = std::min(dst_width / width, dst_height / height);
        result.draw_width = std::max(1u, static_cast<uint32_t>(std::llround(width * scale)));
        result.draw_height = std::max(1u, static_cast<uint32_t>(std::llround(height * scale)));
        result.dst_x = (dst_width - result.draw_width) / 2;
        result.dst_y = (dst_height - result.draw_height) / 2;
    } else if (mode == VideoFillMode::Cover) {
        const double aspect = static_cast<double>(dst_width) / dst_height;
        if (width / height > aspect) {
            result.sample_width = std::clamp(height * aspect, 1.0, width);
            result.src_x = (width - result.sample_width) * 0.5;
        } else {
            result.sample_height = std::clamp(width / aspect, 1.0, height);
            result.src_y = (height - result.sample_height) * 0.5;
        }
    }
    return result;
}

namespace
{

using vivid::vulkan::fourcc_to_vk_format;
using vivid::vulkan::kColorLayer;
using vivid::vulkan::kColorRange;

const char*
vk_result_name(VkResult result)
{
    switch (result) {
    case VK_SUCCESS: return "VK_SUCCESS";
    case VK_NOT_READY: return "VK_NOT_READY";
    case VK_TIMEOUT: return "VK_TIMEOUT";
    case VK_ERROR_OUT_OF_HOST_MEMORY: return "VK_ERROR_OUT_OF_HOST_MEMORY";
    case VK_ERROR_OUT_OF_DEVICE_MEMORY: return "VK_ERROR_OUT_OF_DEVICE_MEMORY";
    case VK_ERROR_INITIALIZATION_FAILED: return "VK_ERROR_INITIALIZATION_FAILED";
    case VK_ERROR_DEVICE_LOST: return "VK_ERROR_DEVICE_LOST";
    case VK_ERROR_MEMORY_MAP_FAILED: return "VK_ERROR_MEMORY_MAP_FAILED";
    case VK_ERROR_EXTENSION_NOT_PRESENT: return "VK_ERROR_EXTENSION_NOT_PRESENT";
    case VK_ERROR_FEATURE_NOT_PRESENT: return "VK_ERROR_FEATURE_NOT_PRESENT";
    case VK_ERROR_FORMAT_NOT_SUPPORTED: return "VK_ERROR_FORMAT_NOT_SUPPORTED";
    case VK_ERROR_INVALID_EXTERNAL_HANDLE: return "VK_ERROR_INVALID_EXTERNAL_HANDLE";
    case VK_ERROR_TOO_MANY_OBJECTS: return "VK_ERROR_TOO_MANY_OBJECTS";
    default: return "VK_RESULT_UNKNOWN";
    }
}

struct VideoBlitRegions
{
    VkOffset3D src0, src1;
    VkOffset3D dst0, dst1;
    uint32_t draw_width, draw_height;
};

VideoBlitRegions
compute_video_blit_regions(VideoFillMode mode, uint32_t src_width, uint32_t src_height,
                           uint32_t dst_width, uint32_t dst_height)
{
    // A unit-scale crop is a whole-pixel copy. Independently rounding its
    // fractional edges can add a column or row and force resampling.
    const bool same_size = src_width == dst_width && src_height == dst_height;
    const bool crop_only = mode == VideoFillMode::Cover &&
        ((src_height == dst_height && src_width > dst_width) ||
         (src_width == dst_width && src_height > dst_height));
    if (same_size || crop_only) {
        const auto x = static_cast<int32_t>((src_width - dst_width) / 2);
        const auto y = static_cast<int32_t>((src_height - dst_height) / 2);
        const auto w = static_cast<int32_t>(dst_width);
        const auto h = static_cast<int32_t>(dst_height);
        return { { x, y, 0 }, { x + w, y + h, 1 }, { 0, 0, 0 }, { w, h, 1 },
                 dst_width, dst_height };
    }

    const auto fit = compute_video_placement(mode, src_width, src_height, dst_width, dst_height);
    return {
        .src0 = { static_cast<int32_t>(fit.src_x), static_cast<int32_t>(fit.src_y), 0 },
        .src1 = { static_cast<int32_t>(std::ceil(fit.src_x + fit.sample_width)),
                  static_cast<int32_t>(std::ceil(fit.src_y + fit.sample_height)), 1 },
        .dst0 = { static_cast<int32_t>(fit.dst_x), static_cast<int32_t>(fit.dst_y), 0 },
        .dst1 = { static_cast<int32_t>(fit.dst_x + fit.draw_width),
                  static_cast<int32_t>(fit.dst_y + fit.draw_height), 1 },
        .draw_width = fit.draw_width,
        .draw_height = fit.draw_height,
    };
}

void clear_bars(VkCommandBuffer command_buffer, const VividVideoVulkanExportImage& target,
                const VideoBlitRegions& regions)
{
    // Only letterboxing leaves pixels outside the draw. Keep the
    // transfer writes ordered even where the copy or blit overlaps the clear.
    if (regions.draw_width != target.width || regions.draw_height != target.height) {
        VkClearColorValue black {};
        black.float32[3] = 1.0f;
        vkCmdClearColorImage(command_buffer, target.image,
                             VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black, 1, &kColorRange);
        const VkImageMemoryBarrier cleared {
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
            .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
            .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = target.image,
            .subresourceRange = kColorRange,
        };
        vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                             0, nullptr, 0, nullptr, 1, &cleared);
    }
}

} // namespace

VividVideoVulkanExportImage::VividVideoVulkanExportImage(
    VividVideoVulkanExportImage&& other) noexcept
{
    *this = std::move(other);
}

VividVideoVulkanExportImage&
VividVideoVulkanExportImage::operator=(VividVideoVulkanExportImage&& other) noexcept
{
    if (this == &other)
        return *this;
    reset();
    device = std::exchange(other.device, VK_NULL_HANDLE);
    image = std::exchange(other.image, VK_NULL_HANDLE);
    memory = std::exchange(other.memory, VK_NULL_HANDLE);
    size = std::exchange(other.size, 0);
    index = std::exchange(other.index, 0);
    width = std::exchange(other.width, 0);
    height = std::exchange(other.height, 0);
    stride = std::exchange(other.stride, 0);
    offset = std::exchange(other.offset, 0);
    modifier = std::exchange(other.modifier, DRM_FORMAT_MOD_LINEAR);
    fd = std::exchange(other.fd, -1);
    n_planes = std::exchange(other.n_planes, 0);
    plane_fds = other.plane_fds;
    plane_strides = other.plane_strides;
    plane_offsets = other.plane_offsets;
    other.plane_fds.fill(-1);
    other.plane_strides = {};
    other.plane_offsets = {};
    initialized = std::exchange(other.initialized, false);
    return *this;
}

VividVideoVulkanExportImage::~VividVideoVulkanExportImage()
{
    reset();
}

VividVideoVulkanExportImage::operator bool() const
{
    return image != VK_NULL_HANDLE && fd >= 0;
}

void
VividVideoVulkanExportImage::reset()
{
    if (fd >= 0) {
        close(fd);
        fd = -1;
    }
    for (uint32_t plane = 1; plane < n_planes && plane < plane_fds.size(); plane++) {
        if (plane_fds[plane] >= 0)
            close(plane_fds[plane]);
    }
    if (device != VK_NULL_HANDLE) {
        if (image != VK_NULL_HANDLE) {
            vkDestroyImage(device, image, nullptr);
            image = VK_NULL_HANDLE;
        }
        if (memory != VK_NULL_HANDLE) {
            vkFreeMemory(device, memory, nullptr);
            memory = VK_NULL_HANDLE;
        }
    }
    device = VK_NULL_HANDLE;
    size = 0;
    width = 0;
    height = 0;
    stride = 0;
    offset = 0;
    modifier = DRM_FORMAT_MOD_LINEAR;
    n_planes = 0;
    plane_fds.fill(-1);
    plane_strides = {};
    plane_offsets = {};
    initialized = false;
}

VividVideoVulkanImportedImage::~VividVideoVulkanImportedImage()
{
    if (image)
        vkDestroyImage(device, image, nullptr);
    if (memory)
        vkFreeMemory(device, memory, nullptr);
    gst_clear_buffer(&buffer);
}

VividVideoVulkanBackend::~VividVideoVulkanBackend()
{
    reset();
}

namespace
{

void
destroy_downsample_chain(VividVideoVulkanBackend& backend)
{
    for (auto& stage : backend.downsample_chain) {
        if (stage.image != VK_NULL_HANDLE)
            vkDestroyImage(backend.device, stage.image, nullptr);
        if (stage.memory != VK_NULL_HANDLE)
            vkFreeMemory(backend.device, stage.memory, nullptr);
    }
    backend.downsample_chain.clear();
}

} // namespace

void
VividVideoVulkanBackend::release_staging_buffer()
{
    if (staging_mapped) vkUnmapMemory(device, staging_memory);
    if (staging_buffer) vkDestroyBuffer(device, staging_buffer, nullptr);
    if (staging_memory) vkFreeMemory(device, staging_memory, nullptr);
    staging_buffer = VK_NULL_HANDLE;
    staging_memory = VK_NULL_HANDLE;
    staging_mapped = nullptr;
    staging_size = 0;
}

void
VividVideoVulkanBackend::drain_decoder_inputs()
{
    // Both a decoder switch and UNBIND can outlive the appsink sample.
    // Stop GPU readers before returning their buffers to the old decoder.
    if (device)
        uploads.front().check(vkDeviceWaitIdle(device), "vkDeviceWaitIdle");
    pending_import.reset();
    for (auto& upload : uploads)
        upload.decoded.reset();
}

void
VividVideoVulkanBackend::release_output()
{
    drain_decoder_inputs();
    upscale.reset();
    upscale_request = {};
    upscale_input = {};
    upscale_error = VK_SUCCESS;
    release_staging_buffer();
    for (auto& image : images)
        image.reset();
    destroy_downsample_chain(*this);
    last_downsample_steps = 0;
}

void
VividVideoVulkanBackend::reset()
{
    release_output();
#ifdef WP_VIDEO_HAS_CUDA
    cuda_rgba_buffer.reset();
    cuda_sync.reset();
#endif
    downsample_probe_format = VK_FORMAT_UNDEFINED;
    downsample_format_supported = false;
    for (auto& upload : uploads) {
        if (upload.completion_fd >= 0) close(upload.completion_fd);
        if (upload.fence) vkDestroyFence(device, upload.fence, nullptr);
        if (upload.acquire) vkDestroySemaphore(device, upload.acquire, nullptr);
        upload = {};
    }
    async_cuda_capable = false;
    if (command_pool != VK_NULL_HANDLE && device != VK_NULL_HANDLE) {
        vkDestroyCommandPool(device, command_pool, nullptr);
        command_pool = VK_NULL_HANDLE;
    }
    if (device != VK_NULL_HANDLE) {
        vkDestroyDevice(device, nullptr);
        device = VK_NULL_HANDLE;
    }
    if (instance != VK_NULL_HANDLE) {
        vkDestroyInstance(instance, nullptr);
        instance = VK_NULL_HANDLE;
    }
    transfer = {};
    graphics_queue = VK_NULL_HANDLE;
    get_memory_fd = nullptr;
    importer = {};
    get_semaphore_fd = nullptr;
    get_fence_fd = nullptr;
    get_image_drm_format_modifier_properties = nullptr;
    target_format = VK_FORMAT_R8G8B8A8_UNORM;
    target_fourcc = DRM_FORMAT_ABGR8888;
    target_modifier = DRM_FORMAT_MOD_LINEAR;
    in_progress_index = VIVID_VIDEO_VULKAN_EXPORT_BUFFER_COUNT - 1;
}

VividVideoVulkanExportImage&
VividVideoVulkanBackend::in_progress_image()
{
    return images[in_progress_index];
}

void
VividVideoVulkanBackend::mark_frame_ready()
{
    // The producer publishes each successful upload immediately. A failed
    // upload leaves the slot unchanged so the retry uses the same release gate.
    in_progress_image().initialized = true;
    in_progress_index = in_progress_index ? in_progress_index - 1
                                          : VIVID_VIDEO_VULKAN_EXPORT_BUFFER_COUNT - 1;
}

namespace
{

#ifdef WP_VIDEO_HAS_CUDA
// The display only needs a binary SYNC_FD. CUDA additionally needs
// exportable timelines for ordering reads and writes to its shared buffer.
bool
query_async_cuda_capability(VividVideoVulkanBackend& backend)
{
    if (!backend.transfer.timeline_fd)
        return false;

    VkPhysicalDeviceTimelineSemaphoreFeatures timeline_features {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES,
        .pNext = nullptr,
        .timelineSemaphore = VK_FALSE,
    };
    VkPhysicalDeviceFeatures2 features {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,
        .pNext = &timeline_features,
        .features = {},
    };
    vkGetPhysicalDeviceFeatures2(backend.transfer.gpu, &features);
    if (timeline_features.timelineSemaphore != VK_TRUE)
        return false;

    VkSemaphoreTypeCreateInfo timeline_type {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO,
        .pNext = nullptr,
        .semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE,
        .initialValue = 0,
    };
    VkPhysicalDeviceExternalSemaphoreInfo timeline_info {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_SEMAPHORE_INFO,
        .pNext = &timeline_type,
        .handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT,
    };
    VkExternalSemaphoreProperties timeline_props {
        .sType = VK_STRUCTURE_TYPE_EXTERNAL_SEMAPHORE_PROPERTIES,
        .pNext = nullptr,
        .exportFromImportedHandleTypes = 0,
        .compatibleHandleTypes = 0,
        .externalSemaphoreFeatures = 0,
    };
    vkGetPhysicalDeviceExternalSemaphoreProperties(backend.transfer.gpu,
                                                   &timeline_info,
                                                   &timeline_props);
    return timeline_props.externalSemaphoreFeatures & VK_EXTERNAL_SEMAPHORE_FEATURE_EXPORTABLE_BIT;
}
#endif

bool
create_vulkan_device(VividVideoVulkanBackend& backend)
{
    VkPhysicalDeviceTimelineSemaphoreFeatures timeline_features {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES,
        .pNext = nullptr,
        .timelineSemaphore = VK_TRUE,
    };
    const float queue_priority = 1.0f;
    VkDeviceQueueCreateInfo queue_info {
        .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
        .pNext = nullptr,
        .flags = 0,
        .queueFamilyIndex = backend.transfer.queue_family,
        .queueCount = 1,
        .pQueuePriorities = &queue_priority,
    };
    VkDeviceCreateInfo create_info {
        .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
        .pNext = backend.async_cuda_capable ? &timeline_features : nullptr,
        .flags = 0,
        .queueCreateInfoCount = 1,
        .pQueueCreateInfos = &queue_info,
        .enabledLayerCount = 0,
        .ppEnabledLayerNames = nullptr,
        .enabledExtensionCount = static_cast<uint32_t>(backend.transfer.extensions.size()),
        .ppEnabledExtensionNames = backend.transfer.extensions.data(),
        .pEnabledFeatures = nullptr,
    };

    VkResult result =
        vkCreateDevice(backend.transfer.gpu, &create_info, nullptr, &backend.device);
    if (result != VK_SUCCESS) {
        g_warning("VividVideoProducer: failed to create Vulkan device gpu=%s result=%s",
                  backend.transfer.name.c_str(),
                  vk_result_name(result));
        return false;
    }

    vkGetDeviceQueue(backend.device, backend.transfer.queue_family, 0, &backend.graphics_queue);
    backend.get_memory_fd =
        reinterpret_cast<PFN_vkGetMemoryFdKHR>(vkGetDeviceProcAddr(backend.device,
                                                                    "vkGetMemoryFdKHR"));
    backend.importer.get_properties = reinterpret_cast<PFN_vkGetMemoryFdPropertiesKHR>(
        vkGetDeviceProcAddr(backend.device, "vkGetMemoryFdPropertiesKHR"));
    backend.get_image_drm_format_modifier_properties =
        reinterpret_cast<PFN_vkGetImageDrmFormatModifierPropertiesEXT>(
            vkGetDeviceProcAddr(backend.device, "vkGetImageDrmFormatModifierPropertiesEXT"));
    if (!backend.graphics_queue || !backend.get_memory_fd) {
        g_warning("VividVideoProducer: Vulkan device gpu=%s missing queue/getMemoryFd",
                  backend.transfer.name.c_str());
        return false;
    }
    if (backend.transfer.sync_fd)
        backend.get_semaphore_fd = reinterpret_cast<PFN_vkGetSemaphoreFdKHR>(
            vkGetDeviceProcAddr(backend.device, "vkGetSemaphoreFdKHR"));
    else if (backend.transfer.fence_fd)
        backend.get_fence_fd = reinterpret_cast<PFN_vkGetFenceFdKHR>(
            vkGetDeviceProcAddr(backend.device, "vkGetFenceFdKHR"));

    VkCommandPoolCreateInfo pool_info {
        .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .pNext = nullptr,
        .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
        .queueFamilyIndex = backend.transfer.queue_family,
    };
    result = vkCreateCommandPool(backend.device, &pool_info, nullptr, &backend.command_pool);
    if (result != VK_SUCCESS) {
        g_warning("VividVideoProducer: failed to create Vulkan command pool result=%s",
                  vk_result_name(result));
        return false;
    }

    const uint32_t count = backend.async_cuda_capable ? VIVID_VIDEO_VULKAN_EXPORT_BUFFER_COUNT : 1;
    std::array<VkCommandBuffer, VIVID_VIDEO_VULKAN_EXPORT_BUFFER_COUNT> commands {};
    const VkCommandBufferAllocateInfo command_info {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = backend.command_pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
        .commandBufferCount = count,
    };
    result = vkAllocateCommandBuffers(backend.device, &command_info, commands.data());
    if (result != VK_SUCCESS) {
        g_warning("VividVideoProducer: failed to allocate Vulkan command buffers result=%s",
                  vk_result_name(result));
        return false;
    }

    const VkExportFenceCreateInfo export_fence {
        .sType = VK_STRUCTURE_TYPE_EXPORT_FENCE_CREATE_INFO,
        .handleTypes = VK_EXTERNAL_FENCE_HANDLE_TYPE_SYNC_FD_BIT,
    };
    const VkFenceCreateInfo fence_info {
        .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO,
        .pNext = backend.get_fence_fd ? &export_fence : nullptr,
    };
    const VkExportSemaphoreCreateInfo export_info {
        .sType = VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO,
        .handleTypes = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT,
    };
    const VkSemaphoreCreateInfo semaphore_info {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
        .pNext = &export_info,
    };
    for (uint32_t i = 0; i < count; ++i) {
        auto& upload = backend.uploads[i];
        upload.command = commands[i];
        if ((backend.get_semaphore_fd || backend.get_fence_fd) &&
            !upload.check_optional(vkCreateFence(backend.device, &fence_info, nullptr, &upload.fence),
                                   "vkCreateFence")) {
            backend.get_semaphore_fd = nullptr;
            backend.get_fence_fd = nullptr;
        }
        if (backend.get_semaphore_fd &&
            !upload.check_optional(vkCreateSemaphore(backend.device, &semaphore_info, nullptr,
                                                     &upload.acquire), "vkCreateSemaphore"))
            backend.get_semaphore_fd = nullptr;
        if (!upload.failure.empty()) {
            g_warning("VividVideoProducer: %s", upload.failure.c_str());
            return false;
        }
    }
    if (backend.get_fence_fd)
        g_message("VividVideoProducer: exporting acquire sync_file via VkFence on gpu=%s",
                  backend.transfer.name.c_str());
    else if (!backend.get_semaphore_fd)
        g_message("VividVideoProducer: SYNC_FD export unavailable on gpu=%s, using synchronous uploads",
                  backend.transfer.name.c_str());

    return true;
}

std::optional<VividVideoVulkanExportImage>
create_export_image(VividVideoVulkanBackend& backend,
                    uint32_t width,
                    uint32_t height,
                    uint32_t index,
                    const VividVideoVulkanExportRequest& request)
{
    const bool modifier_path = request.require_modifier &&
        request.modifier != DRM_FORMAT_MOD_LINEAR &&
        request.modifier != DRM_FORMAT_MOD_INVALID;
    if (modifier_path && !backend.get_image_drm_format_modifier_properties) {
        g_warning("VividVideoProducer: cannot create modifier export image without "
                  "vkGetImageDrmFormatModifierPropertiesEXT");
        return std::nullopt;
    }

    VividVideoVulkanExportImage image;
    image.device = backend.device;
    image.index = index;
    image.width = width;
    image.height = height;
    image.modifier = modifier_path ? request.modifier : DRM_FORMAT_MOD_LINEAR;

    uint64_t requested_modifier = image.modifier;
    VkImageDrmFormatModifierListCreateInfoEXT modifier_list {
        .sType = VK_STRUCTURE_TYPE_IMAGE_DRM_FORMAT_MODIFIER_LIST_CREATE_INFO_EXT,
        .pNext = nullptr,
        .drmFormatModifierCount = 1,
        .pDrmFormatModifiers = &requested_modifier,
    };
    VkExternalMemoryImageCreateInfo external_image {
        .sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO,
        .pNext = modifier_path ? static_cast<void*>(&modifier_list) : nullptr,
        .handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT,
    };
    VkImageCreateInfo image_info {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .pNext = &external_image,
        .flags = 0,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = backend.target_format,
        .extent = VkExtent3D { width, height, 1 },
        .mipLevels = 1,
        .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = modifier_path
            ? VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT
            : VK_IMAGE_TILING_LINEAR,
        .usage = vivid::vulkan::kExportImageUsage,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .queueFamilyIndexCount = 0,
        .pQueueFamilyIndices = nullptr,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    VkResult result = vkCreateImage(backend.device, &image_info, nullptr, &image.image);
    if (result != VK_SUCCESS) {
        g_warning("VividVideoProducer: failed to create export image index=%u result=%s",
                  index,
                  vk_result_name(result));
        return std::nullopt;
    }

    VkMemoryRequirements requirements {};
    vkGetImageMemoryRequirements(backend.device, image.image, &requirements);
    const bool prefer_device_local =
        modifier_path || request.memory == VividVideoVulkanExportMemory::DeviceLocal;
    const VkMemoryPropertyFlags required_memory_flags = prefer_device_local
        ? VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT
        : static_cast<VkMemoryPropertyFlags>(VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                             VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    const VkMemoryPropertyFlags forbidden_memory_flags =
        (!prefer_device_local && backend.transfer.discrete)
            ? VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT
            : 0;
    const auto memory_type =
        backend.transfer.memory_type(requirements.memoryTypeBits, required_memory_flags, forbidden_memory_flags);
    if (!memory_type.has_value()) {
        g_warning("VividVideoProducer: no suitable export memory type for export "
                  "image index=%u modifier=0x%016" G_GINT64_MODIFIER "x "
                  "memoryTypeBits=0x%x required=0x%x forbidden=0x%x gpu=%s",
                  index,
                  static_cast<guint64>(image.modifier),
                  requirements.memoryTypeBits,
                  required_memory_flags,
                  forbidden_memory_flags,
                  backend.transfer.name.c_str());
        return std::nullopt;
    }

    VkMemoryDedicatedAllocateInfo dedicated_info {
        .sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO,
        .pNext = nullptr,
        .image = image.image,
        .buffer = VK_NULL_HANDLE,
    };
    VkExportMemoryAllocateInfo export_info {
        .sType = VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO,
        // Each exported image owns its allocation for the lifetime of the DMA-BUF.
        .pNext = &dedicated_info,
        .handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT,
    };
    VkMemoryAllocateInfo allocate_info {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .pNext = &export_info,
        .allocationSize = requirements.size,
        .memoryTypeIndex = memory_type.value(),
    };
    result = vkAllocateMemory(backend.device, &allocate_info, nullptr, &image.memory);
    if (result != VK_SUCCESS) {
        g_warning("VividVideoProducer: failed to allocate export image memory index=%u result=%s",
                  index,
                  vk_result_name(result));
        return std::nullopt;
    }

    result = vkBindImageMemory(backend.device, image.image, image.memory, 0);
    if (result != VK_SUCCESS) {
        g_warning("VividVideoProducer: failed to bind export image index=%u result=%s",
                  index,
                  vk_result_name(result));
        return std::nullopt;
    }

    VkMemoryGetFdInfoKHR fd_info {
        .sType = VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR,
        .pNext = nullptr,
        .memory = image.memory,
        .handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT,
    };
    result = backend.get_memory_fd(backend.device, &fd_info, &image.fd);
    if (result != VK_SUCCESS || image.fd < 0) {
        g_warning("VividVideoProducer: failed to export image DMA-BUF index=%u result=%s",
                  index,
                  vk_result_name(result));
        return std::nullopt;
    }

    if (modifier_path) {
        VkImageDrmFormatModifierPropertiesEXT modifier_properties {
            .sType = VK_STRUCTURE_TYPE_IMAGE_DRM_FORMAT_MODIFIER_PROPERTIES_EXT,
            .pNext = nullptr,
            .drmFormatModifier = 0,
        };
        const VkResult modifier_result =
            backend.get_image_drm_format_modifier_properties(backend.device,
                                                             image.image,
                                                             &modifier_properties);
        if (modifier_result != VK_SUCCESS ||
            modifier_properties.drmFormatModifier != request.modifier) {
            g_warning("VividVideoProducer: export image modifier mismatch requested=0x%016"
                      G_GINT64_MODIFIER "x actual=0x%016" G_GINT64_MODIFIER
                      "x result=%s",
                      static_cast<guint64>(request.modifier),
                      static_cast<guint64>(modifier_properties.drmFormatModifier),
                      vk_result_name(modifier_result));
            return std::nullopt;
        }
        image.modifier = modifier_properties.drmFormatModifier;
    }

    const std::array<VkImageAspectFlagBits, VividVideoVulkanExportImage::kMaxPlanes>
        plane_aspects {
            VK_IMAGE_ASPECT_MEMORY_PLANE_0_BIT_EXT,
            VK_IMAGE_ASPECT_MEMORY_PLANE_1_BIT_EXT,
            VK_IMAGE_ASPECT_MEMORY_PLANE_2_BIT_EXT,
            VK_IMAGE_ASPECT_MEMORY_PLANE_3_BIT_EXT,
        };
    const uint32_t plane_count = modifier_path ? request.plane_count : 1u;
    if (plane_count == 0 || plane_count > VividVideoVulkanExportImage::kMaxPlanes) {
        g_warning("VividVideoProducer: export image requested invalid plane count=%u",
                  plane_count);
        return std::nullopt;
    }

    image.n_planes = plane_count;
    image.size = requirements.size;
    for (uint32_t plane = 0; plane < plane_count; plane++) {
        VkImageSubresource subresource {
            .aspectMask = modifier_path ? plane_aspects[plane] : VK_IMAGE_ASPECT_COLOR_BIT,
            .mipLevel = 0,
            .arrayLayer = 0,
        };
        VkSubresourceLayout layout {};
        vkGetImageSubresourceLayout(backend.device, image.image, &subresource, &layout);
        if (layout.rowPitch > std::numeric_limits<uint32_t>::max() ||
            layout.offset > std::numeric_limits<uint32_t>::max()) {
            g_warning("VividVideoProducer: export image layout is too large index=%u "
                      "plane=%u rowPitch=%llu offset=%llu",
                      index,
                      plane,
                      static_cast<unsigned long long>(layout.rowPitch),
                      static_cast<unsigned long long>(layout.offset));
            return std::nullopt;
        }

        image.plane_strides[plane] = static_cast<uint32_t>(layout.rowPitch);
        image.plane_offsets[plane] = static_cast<uint32_t>(layout.offset);
        image.plane_fds[plane] = plane == 0 ? image.fd : fcntl(image.fd, F_DUPFD_CLOEXEC, 3);
        if (image.plane_fds[plane] < 0) {
            g_warning("VividVideoProducer: failed to duplicate export plane fd "
                      "index=%u plane=%u: %s",
                      index,
                      plane,
                      g_strerror(errno));
            return std::nullopt;
        }
    }

    image.stride = image.plane_strides[0];
    image.offset = image.plane_offsets[0];
    return image;
}

bool
create_export_images(VividVideoVulkanBackend& backend,
                     uint32_t width,
                     uint32_t height,
                     const VividVideoVulkanExportRequest& request)
{
    for (uint32_t i = 0; i < VIVID_VIDEO_VULKAN_EXPORT_BUFFER_COUNT; i++) {
        auto image = create_export_image(backend, width, height, i, request);
        if (!image.has_value())
            return false;
        backend.images[i] = std::move(image.value());
    }

    backend.in_progress_index = VIVID_VIDEO_VULKAN_EXPORT_BUFFER_COUNT - 1;
    return true;
}


} // namespace

bool
VividVideoVulkanBackend::ensure(const VividGpuDevice& gpu_device,
                                 uint32_t width,
                                 uint32_t height,
                                 const VividVideoVulkanExportRequest& request)
{
    if (!probe(gpu_device))
        return false;

    target_modifier = request.require_modifier && request.modifier != DRM_FORMAT_MOD_INVALID
        ? request.modifier : DRM_FORMAT_MOD_LINEAR;
    target_features = transfer.export_features(request.fourcc, target_modifier, request.plane_count);
    if (!target_features) {
        g_warning("VividVideoProducer: unsupported DMA-BUF request fourcc=0x%08x "
                  "modifier=0x%016" G_GINT64_MODIFIER "x planes=%u",
                  request.fourcc, static_cast<guint64>(target_modifier), request.plane_count);
        return false;
    }
    target_fourcc = request.fourcc;
    target_format = fourcc_to_vk_format(target_fourcc);
    if (device) {
        release_output();
        if (upload_failure())
            return false;
    } else if (!create_vulkan_device(*this))
        return false;

    if (!create_export_images(*this, width, height, request))
        return false;

    g_message("VividVideoProducer: prepared video producer Vulkan route ring %ux%u "
              "fourcc=0x%08x modifier=0x%016" G_GINT64_MODIFIER "x gpu=%s buffers=%u",
              width,
              height,
              target_fourcc,
              static_cast<guint64>(target_modifier),
              transfer.name.c_str(),
              VIVID_VIDEO_VULKAN_EXPORT_BUFFER_COUNT);
    return true;
}

bool
VividVideoVulkanBackend::probe(const VividGpuDevice& gpu_device)
{
    if (transfer.gpu)
        return !transfer.exports.empty();
    if (!transfer.probe(instance, "VividVideoProducer", gpu_device))
        return false;
    if (transfer.foreign_queue)
        transfer.extensions.push_back(VK_EXT_QUEUE_FAMILY_FOREIGN_EXTENSION_NAME);
    if (transfer.sync_fd)
        transfer.extensions.push_back(VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME);
    else if (transfer.fence_fd)
        transfer.extensions.push_back(VK_KHR_EXTERNAL_FENCE_FD_EXTENSION_NAME);
#ifdef WP_VIDEO_HAS_CUDA
    async_cuda_capable = query_async_cuda_capability(*this);
    if (async_cuda_capable)
        transfer.extensions.push_back(VK_KHR_TIMELINE_SEMAPHORE_EXTENSION_NAME);
#endif
    return true;
}

namespace
{

bool
downsample_format_usable(VividVideoVulkanBackend& backend, VkFormat format)
{
    if (backend.downsample_probe_format == format)
        return backend.downsample_format_supported;

    constexpr VkFormatFeatureFlags want = VK_FORMAT_FEATURE_BLIT_SRC_BIT |
        VK_FORMAT_FEATURE_BLIT_DST_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
    VkFormatProperties properties {};
    vkGetPhysicalDeviceFormatProperties(backend.transfer.gpu, format, &properties);
    backend.downsample_probe_format = format;
    backend.downsample_format_supported =
        (properties.optimalTilingFeatures & want) == want;
    if (!backend.downsample_format_supported) {
        g_message("VividVideoProducer: optimal tiling lacks linear blit features for "
                  "format=%u; heavy minification uses a single blit",
                  static_cast<unsigned>(format));
    }
    return backend.downsample_format_supported;
}

bool
ensure_downsample_chain(VividVideoVulkanBackend& backend,
                        VkFormat format,
                        std::span<const VkExtent2D> plan)
{
    if (std::ranges::equal(backend.downsample_chain, plan, [format](const auto& image, auto extent) {
            return image.format == format && image.width == extent.width &&
                   image.height == extent.height;
        }))
        return true;

    // Switching from a decoder image to a restored RGBA frame can change
    // the format while a previous transfer still reads the old chain.
    auto& upload = backend.uploads.front();
    if (!backend.downsample_chain.empty() &&
        !upload.check(vkQueueWaitIdle(backend.graphics_queue), "vkQueueWaitIdle"))
        return false;
    destroy_downsample_chain(backend);
    if (!downsample_format_usable(backend, format))
        return false;

    backend.downsample_chain.reserve(plan.size());
    for (const VkExtent2D& extent : plan) {
        VividVideoVulkanBackend::DownsampleImage stage;
        stage.width = extent.width;
        stage.height = extent.height;
        stage.format = format;

        VkImageCreateInfo image_info {
            .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
            .pNext = nullptr,
            .flags = 0,
            .imageType = VK_IMAGE_TYPE_2D,
            .format = format,
            .extent = VkExtent3D { extent.width, extent.height, 1 },
            .mipLevels = 1,
            .arrayLayers = 1,
            .samples = VK_SAMPLE_COUNT_1_BIT,
            .tiling = VK_IMAGE_TILING_OPTIMAL,
            .usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
            .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
            .queueFamilyIndexCount = 0,
            .pQueueFamilyIndices = nullptr,
            .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        };
        VkResult result = vkCreateImage(backend.device, &image_info, nullptr, &stage.image);
        if (!upload.check_optional(result, "vkCreateImage")) {
            if (upload.failure.empty())
                g_warning("VividVideoProducer: failed to create minification image %ux%u result=%s; "
                          "heavy minification uses a single blit",
                          extent.width, extent.height, vk_result_name(result));
            destroy_downsample_chain(backend);
            backend.downsample_format_supported = false;
            return false;
        }

        VkMemoryRequirements requirements {};
        vkGetImageMemoryRequirements(backend.device, stage.image, &requirements);
        auto memory_type = backend.transfer.memory_type(requirements.memoryTypeBits,
                                                        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        if (!memory_type)
            memory_type = backend.transfer.memory_type(requirements.memoryTypeBits, 0);
        if (!memory_type.has_value()) {
            g_warning("VividVideoProducer: no memory type for minification image; heavy "
                      "minification uses a single blit");
            vkDestroyImage(backend.device, stage.image, nullptr);
            destroy_downsample_chain(backend);
            backend.downsample_format_supported = false;
            return false;
        }
        VkMemoryAllocateInfo allocate_info {
            .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
            .pNext = nullptr,
            .allocationSize = requirements.size,
            .memoryTypeIndex = memory_type.value(),
        };
        result = vkAllocateMemory(backend.device, &allocate_info, nullptr, &stage.memory);
        if (result == VK_SUCCESS)
            result = vkBindImageMemory(backend.device, stage.image, stage.memory, 0);
        if (!upload.check_optional(result, "minification image allocation")) {
            if (upload.failure.empty())
                g_warning("VividVideoProducer: failed to back minification image result=%s; heavy "
                          "minification uses a single blit", vk_result_name(result));
            vkDestroyImage(backend.device, stage.image, nullptr);
            if (stage.memory != VK_NULL_HANDLE)
                vkFreeMemory(backend.device, stage.memory, nullptr);
            destroy_downsample_chain(backend);
            backend.downsample_format_supported = false;
            return false;
        }
        backend.downsample_chain.push_back(stage);
    }

    g_message("VividVideoProducer: minification chain steps=%zu first=%ux%u last=%ux%u",
              plan.size(),
              plan.front().width,
              plan.front().height,
              plan.back().width,
              plan.back().height);
    return true;
}

std::span<const VividVideoVulkanBackend::DownsampleImage>
downsample_stages(VividVideoVulkanBackend& backend, VkFormat format,
                  uint32_t width, uint32_t height, uint32_t dst_width, uint32_t dst_height)
{
    // One linear sample covers two source texels per axis. Halve only the
    // axes beyond that ratio and reuse the matching intermediate images.
    std::array<VkExtent2D, 8> plan;
    size_t count = 0;
    while (count < plan.size() && (width > 2 * dst_width || height > 2 * dst_height)) {
        if (width > 2 * dst_width)
            width = (width + 1) / 2;
        if (height > 2 * dst_height)
            height = (height + 1) / 2;
        plan[count++] = { width, height };
    }
    if (!count || !ensure_downsample_chain(backend, format, { plan.data(), count }))
        return {};
    return backend.downsample_chain;
}

// Native-size restoration can also feed a much smaller output. Share the
// decoder's reduction chain so large reductions retain the same filtering.
bool
blit_video_frame(VividVideoVulkanBackend& backend, VkCommandBuffer command_buffer,
                 VkImage blit_source, VkFormat format, const VideoBlitRegions& regions,
                 bool linear_filter)
{
    const auto& target = backend.in_progress_image();
    const auto region_width = static_cast<uint32_t>(regions.src1.x - regions.src0.x);
    const auto region_height = static_cast<uint32_t>(regions.src1.y - regions.src0.y);
    std::span<const VividVideoVulkanBackend::DownsampleImage> stages;
    if (linear_filter)
        stages = downsample_stages(backend, format, region_width, region_height,
                                   regions.draw_width, regions.draw_height);
    if (backend.upload_failure())
        return false;
    backend.last_downsample_steps = static_cast<uint32_t>(stages.size());

    VkOffset3D src0 = regions.src0;
    VkOffset3D src1 = regions.src1;
    const auto blit = [&](VkImage dst, VkOffset3D dst0, VkOffset3D dst1) {
        const VkImageBlit step {
            .srcSubresource = kColorLayer,
            .srcOffsets = { src0, src1 },
            .dstSubresource = kColorLayer,
            .dstOffsets = { dst0, dst1 },
        };
        vkCmdBlitImage(command_buffer, blit_source, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                       dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &step,
                       linear_filter ? VK_FILTER_LINEAR : VK_FILTER_NEAREST);
    };
    for (const auto& stage : stages) {
        const VkOffset3D end {
            static_cast<int32_t>(stage.width), static_cast<int32_t>(stage.height), 1
        };
        // Finish any previous transfer reading the scratch image before
        // overwriting it. The next reduction step immediately samples it.
        VkImageMemoryBarrier barrier {
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
            .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
            .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = stage.image,
            .subresourceRange = kColorRange,
        };
        vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
        blit(stage.image, {}, end);
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
        blit_source = stage.image;
        src0 = {};
        src1 = end;
    }
    blit(target.image, regions.dst0, regions.dst1);
    return true;
}

} // namespace
#ifdef WP_VIDEO_HAS_CUDA
VkResult
VividVideoVulkanBackend::ensure_cuda_buffer(const wallpaper::video::CudaFrame& frame,
                                            VkDeviceSize size)
{
    if (cuda_rgba_buffer) {
        if (cuda_rgba_buffer->size >= size)
            return VK_SUCCESS;
        const auto result = vkQueueWaitIdle(graphics_queue);
        if (!uploads.front().check(result, "vkQueueWaitIdle"))
            return result;
    }

    VkResult status;
    auto buffer = wallpaper::video::CudaVulkanBuffer::Create(
        frame, size, device, transfer.memory,
        { vkCreateBuffer, vkDestroyBuffer, vkGetBufferMemoryRequirements2,
          vkAllocateMemory, vkFreeMemory, vkBindBufferMemory, get_memory_fd }, &status);
    if (!buffer) {
        uploads.front().check_optional(status, "CUDA transfer allocation");
        return status;
    }

    cuda_rgba_buffer = std::move(buffer);
    // A ring resize preserves the kernel and its existing semaphore timelines.
    (void)ensure_cuda_sync_interop(frame.context);
    if (upload_failure())
        return VK_ERROR_DEVICE_LOST;
    g_message("VividVideoProducer: created CUDA/Vulkan shared RGBA transfer buffer bytes=%llu",
              static_cast<unsigned long long>(size));
    return VK_SUCCESS;
}

VividVideoCudaSyncInterop::~VividVideoCudaSyncInterop()
{
    reset();
}

void
VividVideoCudaSyncInterop::reset()
{
    if (cuda_context && (cuda_kernel_done || cuda_copy_done)) {
        if (gst_cuda_context_push(cuda_context)) {
            if (cuda_kernel_done)
                (void)CuDestroyExternalSemaphore(cuda_kernel_done);
            if (cuda_copy_done)
                (void)CuDestroyExternalSemaphore(cuda_copy_done);
            CUcontext popped {};
            (void)gst_cuda_context_pop(&popped);
        }
    }
    cuda_kernel_done = {};
    cuda_copy_done = {};
    if (device != VK_NULL_HANDLE) {
        if (kernel_done != VK_NULL_HANDLE)
            vkDestroySemaphore(device, kernel_done, nullptr);
        if (copy_done != VK_NULL_HANDLE)
            vkDestroySemaphore(device, copy_done, nullptr);
    }
    kernel_done = VK_NULL_HANDLE;
    copy_done = VK_NULL_HANDLE;
    device = VK_NULL_HANDLE;
    if (cuda_context) {
        gst_object_unref(cuda_context);
        cuda_context = nullptr;
    }
    kernel_value = 0;
    copy_value = 0;
    valid = false;
}

namespace
{

VkSemaphore
create_exported_timeline_semaphore(VividVideoVulkanBackend& backend, int* out_fd)
{
    VkSemaphoreTypeCreateInfo timeline_type {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO,
        .pNext = nullptr,
        .semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE,
        .initialValue = 0,
    };
    VkExportSemaphoreCreateInfo export_info {
        .sType = VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO,
        .pNext = &timeline_type,
        .handleTypes = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT,
    };
    VkSemaphoreCreateInfo semaphore_info {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
        .pNext = &export_info,
        .flags = 0,
    };
    VkSemaphore semaphore = VK_NULL_HANDLE;
    auto& upload = backend.uploads[backend.in_progress_buffer_index()];
    if (!upload.check_optional(vkCreateSemaphore(backend.device, &semaphore_info, nullptr, &semaphore),
                               "vkCreateSemaphore"))
        return VK_NULL_HANDLE;

    VkSemaphoreGetFdInfoKHR fd_info {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_GET_FD_INFO_KHR,
        .pNext = nullptr,
        .semaphore = semaphore,
        .handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT,
    };
    if (!upload.check_optional(backend.get_semaphore_fd(backend.device, &fd_info, out_fd),
                               "vkGetSemaphoreFdKHR") || *out_fd < 0) {
        vkDestroySemaphore(backend.device, semaphore, nullptr);
        return VK_NULL_HANDLE;
    }
    return semaphore;
}

bool
import_cuda_timeline_semaphore(int fd, CUexternalSemaphore* out_semaphore)
{
    CUDA_EXTERNAL_SEMAPHORE_HANDLE_DESC desc {};
    desc.type = CU_EXTERNAL_SEMAPHORE_HANDLE_TYPE_TIMELINE_SEMAPHORE_FD;
    desc.handle.fd = fd;
    return CuImportExternalSemaphore(out_semaphore, &desc) == CUDA_SUCCESS;
}

} // namespace

bool
VividVideoVulkanBackend::ensure_cuda_sync_interop(GstCudaContext* cuda_context)
{
    auto& backend = *this;
    if (cuda_sync.valid && cuda_sync.cuda_context == cuda_context)
        return true;
    cuda_sync.reset();
    if (!backend.async_cuda_capable || !cuda_context ||
        backend.device == VK_NULL_HANDLE || !backend.get_semaphore_fd)
        return false;

    cuda_sync.device = backend.device;
    cuda_sync.cuda_context =
        reinterpret_cast<GstCudaContext*>(gst_object_ref(cuda_context));

    int kernel_fd = -1;
    int copy_fd = -1;
    cuda_sync.kernel_done = create_exported_timeline_semaphore(backend, &kernel_fd);
    if (cuda_sync.kernel_done)
        cuda_sync.copy_done = create_exported_timeline_semaphore(backend, &copy_fd);
    bool imported = cuda_sync.kernel_done != VK_NULL_HANDLE &&
        cuda_sync.copy_done != VK_NULL_HANDLE;

    if (imported && gst_cuda_context_push(cuda_context)) {
        /* CUDA takes ownership of the fds on successful import. */
        if (import_cuda_timeline_semaphore(kernel_fd, &cuda_sync.cuda_kernel_done))
            kernel_fd = -1;
        else
            imported = false;
        if (imported && import_cuda_timeline_semaphore(copy_fd, &cuda_sync.cuda_copy_done))
            copy_fd = -1;
        else
            imported = false;
        CUcontext popped {};
        (void)gst_cuda_context_pop(&popped);
    } else {
        imported = false;
    }
    if (kernel_fd >= 0)
        close(kernel_fd);
    if (copy_fd >= 0)
        close(copy_fd);

    if (!imported) {
        if (!upload_failure())
            g_message("VividVideoProducer: CUDA/Vulkan semaphore interop unavailable; "
                      "keeping synchronous uploads");
        cuda_sync.reset();
        return false;
    }

    cuda_sync.valid = true;
    g_message("VividVideoProducer: async CUDA upload path active "
              "(timeline semaphores + per-frame acquire SYNC_FD)");
    return true;
}

/*
 * Before falling back to synchronous copies, drain the queue so no async
 * submission can still read the transfer buffer or write an export slot.
 * A failed drain ends frame production and leaves cleanup to teardown.
 */
static bool
video_backend_invalidate_cuda_sync(VividVideoVulkanBackend& backend)
{
    auto& upload = backend.uploads[backend.in_progress_buffer_index()];
    if (backend.graphics_queue != VK_NULL_HANDLE &&
        !upload.check(vkQueueWaitIdle(backend.graphics_queue), "vkQueueWaitIdle"))
        return false;
    // The caller still has the source CUDA context current. On a failed
    // submit there is no Vulkan wait covering the last CUDA signal. Finish
    // the outstanding waits and signals before destroying their semaphores.
    (void)CuCtxSynchronize();
    backend.cuda_sync.reset();
    g_warning("VividVideoProducer: CUDA/Vulkan async sync failed; "
              "reverting to synchronous uploads");
    return true;
}

bool
VividVideoVulkanBackend::cuda_stream_wait_copy_done(CUstream stream)
{
    if (!cuda_sync.valid)
        return false;
    if (cuda_sync.copy_value == 0)
        return true;

    CUDA_EXTERNAL_SEMAPHORE_WAIT_PARAMS params {};
    params.params.fence.value = cuda_sync.copy_value;
    if (CuWaitExternalSemaphoresAsync(&cuda_sync.cuda_copy_done, &params, 1, stream) !=
        CUDA_SUCCESS) {
        return video_backend_invalidate_cuda_sync(*this);
    }
    return true;
}

bool
VividVideoVulkanBackend::cuda_stream_signal_kernel_done(CUstream stream)
{
    if (!cuda_sync.valid)
        return false;

    CUDA_EXTERNAL_SEMAPHORE_SIGNAL_PARAMS params {};
    params.params.fence.value = cuda_sync.kernel_value + 1;
    if (CuSignalExternalSemaphoresAsync(&cuda_sync.cuda_kernel_done, &params, 1, stream) !=
        CUDA_SUCCESS) {
        video_backend_invalidate_cuda_sync(*this);
        return false;
    }
    cuda_sync.kernel_value++;
    return true;
}
#endif

bool
VividVideoVulkanBackend::prepare_upscale(uint32_t width, uint32_t height,
                                         VkFormat format, VideoFillMode fit)
{
    if (upload_failure())
        return false;
    const UpscaleRequest next { width, height, format, upscale_mode, fit };
    if (next == upscale_request)
        return true;
    // Cache both successful and declined requests. Only a changed source
    // or preference may retire images referenced by earlier ring slots.
    if (upscale) {
        if (!uploads.front().check(vkQueueWaitIdle(graphics_queue), "vkQueueWaitIdle"))
            return false;
        upscale.reset();
    }
    upscale_request = next;
    upscale_error = VK_SUCCESS;
    if (!upscale_mode)
        return true;
    using wallpaper::video::Upscale;
    const auto& target = in_progress_image();
    const auto r = compute_video_blit_regions(fit, width, height, target.width, target.height);
    VkRect2D crop {
        { r.src0.x, r.src0.y },
        { static_cast<uint32_t>(r.src1.x - r.src0.x), static_cast<uint32_t>(r.src1.y - r.src0.y) }
    };
    const VkExtent2D draw { r.draw_width, r.draw_height };
    const auto [input, extent] =
        compute_video_upscale_plan(upscale_mode, { width, height }, crop, draw);
    upscale_input = input;
    crop.offset.x -= input.offset.x;
    crop.offset.y -= input.offset.y;
    const bool enlarge = Upscale::Enlarges(input.extent, extent);
    if (enlarge || Upscale::RunsAtNativeSize(upscale_mode)) {
        upscale_error = VK_ERROR_FORMAT_NOT_SUPPORTED;
        if (target_features & VK_FORMAT_FEATURE_BLIT_DST_BIT)
            upscale = Upscale::Create(transfer.gpu, device, transfer.queue_family, upscale_mode,
                                      enlarge, input.extent, format, upscale_error,
                                      { .target = extent, .crop = crop, .draw = draw });
        if (!upscale)
            return skip_upscale(upscale_error);
    }
    g_message("VividVideoProducer: upscale requested=%d active=%d src=%ux%u draw=%ux%u "
              "target=%ux%u bytes=%zu", upscale_mode, upscale ? upscale_mode : 0,
              width, height, r.draw_width, r.draw_height, extent.width, extent.height,
              static_cast<size_t>(upscale ? upscale->Bytes() : 0));
    return true;
}

bool
VividVideoVulkanBackend::skip_upscale(VkResult error)
{
    // Optional processing can fail independently of the decoder. A lost
    // device or failed drain invalidates the entire negotiated pool.
    auto& upload = uploads.front();
    if (error == VK_ERROR_DEVICE_LOST)
        return upload.check(error, "upscale allocation");
    // Keep this failed request cached. The next frame must not repeatedly
    // allocate the effect at the expense of the decoder transfer buffer.
    if (upscale) {
        if (!upload.check(vkQueueWaitIdle(graphics_queue), "vkQueueWaitIdle"))
            return false;
        upscale.reset();
    }
    upscale_error = error;
    g_warning("VividVideoProducer: upscale requested=%d active=0 src=%ux%u "
              "VkResult=%d, keeping original", upscale_request.mode, upscale_request.width,
              upscale_request.height, error);
    return true;
}

bool
VividVideoVulkanBackend::blit_upscaled(VkCommandBuffer cmd)
{
    const auto& target = in_progress_image();
    auto r = compute_video_blit_regions(upscale_request.fit, upscale_request.width,
                                        upscale_request.height, target.width, target.height);
    upscale->Record(cmd);
    clear_bars(cmd, target, r);
    if (upscale->Resolved() || upscale_input.extent.width != upscale_request.width ||
        upscale_input.extent.height != upscale_request.height) {
        // The upload or compute pass already selected the visible rectangle.
        r.src0 = {};
        r.src1 = { static_cast<int32_t>(r.draw_width), static_cast<int32_t>(r.draw_height), 1 };
    } else {
        // Express the existing whole-pixel crop in the actual sampling image.
        const auto extent = upscale->Extent();
        for (auto* p : {&r.src0, &r.src1}) {
            p->x = project_video_edge(p->x, upscale_request.width, extent.width);
            p->y = project_video_edge(p->y, upscale_request.height, extent.height);
        }
    }
    // Keep 1:1 transfers exact, including a crop of a larger reconstruction.
    const bool resize = static_cast<uint32_t>(r.src1.x - r.src0.x) != r.draw_width ||
                        static_cast<uint32_t>(r.src1.y - r.src0.y) != r.draw_height;
    return blit_video_frame(*this, cmd, upscale->Output(), VK_FORMAT_R8G8B8A8_UNORM, r, resize);
}

VkResult
VividVideoVulkanBackend::ensure_staging_buffer(VkDeviceSize bytes)
{
    if (staging_mapped && staging_size >= bytes)
        return VK_SUCCESS;
    release_staging_buffer();

    const VkBufferCreateInfo info {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = bytes,
        .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };
    VkResult status = vkCreateBuffer(device, &info, nullptr, &staging_buffer);
    if (status != VK_SUCCESS)
        return status;
    VkMemoryRequirements requirements;
    vkGetBufferMemoryRequirements(device, staging_buffer, &requirements);
    const auto type = transfer.memory_type(requirements.memoryTypeBits,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, 0);
    if (!type) {
        release_staging_buffer();
        return VK_ERROR_FEATURE_NOT_PRESENT;
    }
    const VkMemoryAllocateInfo alloc {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize = requirements.size,
        .memoryTypeIndex = *type,
    };
    status = vkAllocateMemory(device, &alloc, nullptr, &staging_memory);
    if (status == VK_SUCCESS)
        status = vkBindBufferMemory(device, staging_buffer, staging_memory, 0);
    if (status == VK_SUCCESS)
        status = vkMapMemory(device, staging_memory, 0, VK_WHOLE_SIZE, 0, &staging_mapped);
    if (status != VK_SUCCESS) {
        release_staging_buffer();
        return status;
    }
    staging_size = bytes;
    return VK_SUCCESS;
}

bool
VividVideoVulkanBackend::submit_software_frame(wallpaper::video::FrameFormat& format,
                                               GstBuffer* buffer, VideoFillMode mode, int& acquire_fd)
{
    using FrameFormat = wallpaper::video::FrameFormat;
    auto& upload = uploads.front();
    const auto& target = in_progress_image();
    const auto& input = format.info();
    // A single coherent buffer is shared by all software-decoded frames.
    // Retire the previous copy before resizing or overwriting the buffer.
    if (!upload.wait(device) ||
        !prepare_rgba_upload(input.width, input.height, mode, [&](VkDeviceSize bytes) {
            const auto status = ensure_staging_buffer(bytes);
            // Only the native-resolution filter input is optional. The
            // ordinary software upload needs its output-sized buffer.
            if (!upscale)
                upload.check(status, "software staging allocation");
            return status;
        }))
        return false;
    const uint32_t width = upscale ? input.width : target.width;
    const uint32_t height = upscale ? input.height : target.height;
    const auto regions = compute_video_blit_regions(mode, input.width, input.height, width, height);
    const auto rect = [](VkOffset3D a, VkOffset3D b) {
        return FrameFormat::Rect { a.x, a.y, b.x - a.x, b.y - a.y };
    };
    const FrameFormat::Target output {
        target_format == VK_FORMAT_B8G8R8A8_UNORM ? GST_VIDEO_FORMAT_BGRA : GST_VIDEO_FORMAT_RGBA,
        static_cast<int>(width), static_cast<int>(height),
        rect(regions.src0, regions.src1), rect(regions.dst0, regions.dst1)
    };
    return staging_mapped && format.convert(buffer, staging_mapped, output) &&
           submit_rgba_buffer(staging_buffer, nullptr, acquire_fd);
}

const char*
VividVideoVulkanBackend::upload_failure() const
{
    for (const auto& upload : uploads) {
        if (!upload.failure.empty())
            return upload.failure.c_str();
    }
    return nullptr;
}

bool
VividVideoVulkanBackend::Upload::check(VkResult result, const char* operation)
{
    // A decoder retry keeps this device and its submission state. Preserve
    // the first terminal error until the worker retires the whole pool.
    if (result != VK_SUCCESS && failure.empty())
        failure = std::string(operation) + " failed: " + vk_result_name(result);
    return failure.empty();
}

bool
VividVideoVulkanBackend::Upload::check_optional(VkResult result, const char* operation)
{
    // Import, export and optional processing steps have local fallbacks.
    // None of those can submit more work to a lost device.
    if (result != VK_SUCCESS && result != VK_ERROR_DEVICE_LOST)
        return false;
    return check(result, operation);
}

bool
VividVideoVulkanBackend::Upload::wait(VkDevice device)
{
    // A terminal wait error leaves the command buffer and its inputs unsafe
    // to reuse. Only backend teardown can drain and destroy this submission.
    if (!failure.empty())
        return false;
    if (!pending)
        return true;
    if (completion_fd >= 0) {
        const int rc = vivid_sync_file_wait(completion_fd, GST_SECOND);
        if (rc == -ETIMEDOUT) {
            g_debug("VividVideoProducer: upload sync_file still pending, deferring slot reuse");
            return false;
        }
        // Export reset the VkFence. A failed sync_file will never become
        // successful, and waiting on the original VkFence cannot recover it.
        close(std::exchange(completion_fd, -1));
        pending = false;
        if (rc < 0) {
            failure = std::string("upload sync_file wait failed: ") + g_strerror(-rc);
            return false;
        }
        return true;
    }
    const VkResult result = vkWaitForFences(device, 1, &fence, VK_TRUE, GST_SECOND);
    if (result == VK_TIMEOUT) {
        g_debug("VividVideoProducer: upload fence still pending, deferring slot reuse");
        return false;
    }
    if (!check(result, "vkWaitForFences") ||
        !check(vkResetFences(device, 1, &fence), "vkResetFences"))
        return false;
    pending = false;
    return true;
}

bool
VividVideoVulkanBackend::submit_upload(Upload& upload, bool from_cuda, int& acquire_fd)
{
    acquire_fd = -1;
    if (!upload.failure.empty() ||
        !upload.check(vkEndCommandBuffer(upload.command), "vkEndCommandBuffer"))
        return false;

    VkSemaphore signals[] = { upload.acquire, VK_NULL_HANDLE };
    VkSubmitInfo submit {
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
        .commandBufferCount = 1,
        .pCommandBuffers = &upload.command,
        .signalSemaphoreCount = get_semaphore_fd && !from_cuda ? 1u : 0u,
        .pSignalSemaphores = signals,
    };

#ifdef WP_VIDEO_HAS_CUDA
    // The CUDA stream must not overwrite the buffer until Vulkan finishes
    // reading it. A SYNC_FD alone orders only the display's read.
    const VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
    const uint64_t signal_values[] = { 0, cuda_sync.copy_value + 1 };
    const VkTimelineSemaphoreSubmitInfo timeline {
        .sType = VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO,
        .waitSemaphoreValueCount = 1,
        .pWaitSemaphoreValues = &cuda_sync.kernel_value,
        .signalSemaphoreValueCount = 2,
        .pSignalSemaphoreValues = signal_values,
    };
    if (from_cuda && cuda_sync.valid) {
        signals[1] = cuda_sync.copy_done;
        submit.pNext = &timeline;
        submit.waitSemaphoreCount = 1;
        submit.pWaitSemaphores = &cuda_sync.kernel_done;
        submit.pWaitDstStageMask = &wait_stage;
        submit.signalSemaphoreCount = 2;
    }
#endif

    const bool async = submit.signalSemaphoreCount != 0 || (get_fence_fd && !from_cuda);
    VkResult result = vkQueueSubmit(graphics_queue, 1, &submit, async ? upload.fence : VK_NULL_HANDLE);
    if (result != VK_SUCCESS) {
#ifdef WP_VIDEO_HAS_CUDA
        // A rejected interop submission can be retried synchronously only
        // if the device is usable and the preceding copies have drained.
        if (from_cuda && cuda_sync.valid && result != VK_ERROR_DEVICE_LOST) {
            g_warning("VividVideoProducer: upload submit failed result=%s", vk_result_name(result));
            video_backend_invalidate_cuda_sync(*this);
            return false;
        }
#endif
        return upload.check(result, "vkQueueSubmit");
    }
    upload.pending = true;
    if (!async) {
        if (!upload.check(vkQueueWaitIdle(graphics_queue), "vkQueueWaitIdle"))
            return false;
        upload.pending = false;
        return true;
    }
#ifdef WP_VIDEO_HAS_CUDA
    if (from_cuda)
        ++cuda_sync.copy_value;
#endif
    if (get_fence_fd) {
        // A successful SYNC_FD export resets the Vulkan fence. Retain the
        // original sync_file for staging/command reuse and give the worker
        // a duplicate. VK_SUCCESS with -1 means the work already completed.
        int fd = -1;
        result = vivid_vk_export_fence(get_fence_fd, device, upload.fence, &fd);
        if (!upload.check_optional(result, "vkGetFenceFdKHR")) {
            if (!upload.failure.empty())
                return false;
            g_warning("VividVideoProducer: vkGetFenceFdKHR failed: %s, waiting for upload",
                      vk_result_name(result));
            get_fence_fd = nullptr;
            return upload.wait(device);
        }
        upload.completion_fd = fd;
        upload.pending = fd >= 0;
        if (fd < 0)
            return true;
        acquire_fd = fcntl(fd, F_DUPFD_CLOEXEC, 0);
        return acquire_fd >= 0 || upload.wait(device);
    }
    // Export consumes the binary semaphore signal. Its fence protects
    // command-buffer reuse independently of the consumer's release gate.
    const VkSemaphoreGetFdInfoKHR info {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_GET_FD_INFO_KHR,
        .semaphore = upload.acquire,
        .handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT,
    };
    result = get_semaphore_fd(device, &info, &acquire_fd);
    if (upload.check_optional(result, "vkGetSemaphoreFdKHR"))
        return true;
    acquire_fd = -1;
    if (!upload.failure.empty())
        return false;

    // An unsuccessful export can leave a signaled semaphore behind.
    // Finish this frame and never signal that semaphore again.
    g_warning("VividVideoProducer: SYNC_FD export failed result=%s, using synchronous uploads",
              vk_result_name(result));
    get_semaphore_fd = nullptr;
    if (!upload.check(vkQueueWaitIdle(graphics_queue), "vkQueueWaitIdle"))
        return false;
#ifdef WP_VIDEO_HAS_CUDA
    cuda_sync.reset();
#endif
    return true;
}

bool
VividVideoVulkanBackend::submit_rgba_buffer(VkBuffer rgba_buffer, GstBuffer* cuda_source,
                                            int& acquire_fd)
{
    auto& target = in_progress_image();
    const bool from_cuda = cuda_source != nullptr;
    auto& upload = uploads[from_cuda && async_cuda_capable ? in_progress_index : 0];
    const VkCommandBuffer command_buffer = upload.command;
    if (!command_buffer || !rgba_buffer || !target || (from_cuda && !upload.wait(device)))
        return false;
    upload.decoded.reset();

    if (!upload.check(vivid::vulkan::begin_transfer(command_buffer), "vkBeginCommandBuffer"))
        return false;

    const vivid::vulkan::ExportTransfer output {
        target.image, transfer.queue_family, target.initialized
    };
    const auto acquire = output.acquire();
    // Queue submission makes coherent host writes visible. CUDA writes
    // need a buffer dependency alongside the slot ownership transfer.
    const VkBufferMemoryBarrier cuda_to_transfer {
        .sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .buffer = rgba_buffer,
        .size = VK_WHOLE_SIZE,
    };
    vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr,
                         from_cuda ? 1u : 0u, &cuda_to_transfer, 1, &acquire);

    // Both software and CUDA write a full native RGBA frame before upscaling.
    // A cropped upload starts at the selected pixel but retains that row pitch.
    const auto rect = upscale ? upscale_input : VkRect2D { {}, { target.width, target.height } };
    const uint32_t row_length = upscale ? upscale_request.width : target.width;
    const auto first = static_cast<VkDeviceSize>(rect.offset.y) * row_length +
                       static_cast<VkDeviceSize>(rect.offset.x);
    const VkBufferImageCopy copy {
        .bufferOffset = first * 4,
        .bufferRowLength = rect.extent.width == row_length ? 0u : row_length,
        .imageSubresource = kColorLayer,
        .imageExtent = { rect.extent.width, rect.extent.height, 1 },
    };
    vkCmdCopyBufferToImage(command_buffer, rgba_buffer,
                           upscale ? upscale->BeginUpload(command_buffer) : target.image,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
    if (upscale && !blit_upscaled(command_buffer))
        return false;

    const auto release = output.release();
    vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0,
                         0, nullptr, 0, nullptr, 1, &release);

    if (!submit_upload(upload, from_cuda, acquire_fd))
        return false;
    if (from_cuda && upload.pending)
        upload.decoded.reset(gst_buffer_ref(cuda_source));
    mark_frame_ready();
    return true;
}

const VividVideoVulkanImportedImage*
VividVideoVulkanBackend::submit_va_frame(const wallpaper::video::FrameFormat& format,
                                         GstBuffer* buffer, VideoFillMode fill_mode,
                                         int& acquire_fd)
{
    wallpaper::video::DmaBufFrame frame(format, buffer);
    if (!frame)
        return nullptr;
    const VkFormat vk_format = fourcc_to_vk_format(frame.fourcc);
    if (vk_format == VK_FORMAT_UNDEFINED)
        return nullptr;
    const uint64_t modifier = frame.modifier == DRM_FORMAT_MOD_INVALID
        ? DRM_FORMAT_MOD_LINEAR : frame.modifier;
    const auto features = transfer.import_features(
        vk_format, modifier, frame.width, frame.height);
    if (!(features & VK_FORMAT_FEATURE_TRANSFER_SRC_BIT))
        return nullptr;

    auto& upload = uploads.front();
    if (!upload.command || !upload.wait(device))
        return nullptr;
    auto& result = pending_import.emplace();
    result.device = device;
    result.format = vk_format;
    result.width = frame.width;
    result.height = frame.height;
    result.features = features;
    const VividVulkanDmaBuf source {
        .format = vk_format,
        .usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
        .width = frame.width,
        .height = frame.height,
        .modifier = modifier,
        .fd = frame.release_fd(),
        .size = frame.size,
        .offset = frame.offset,
        .stride = frame.stride,
    };
    const auto status = vivid_vulkan_import_dmabuf_take_fd(
        device, &importer, &source, &result.image, &result.memory);
    if (!upload.check_optional(status, "DMA-BUF import")) {
        g_warning("VividVideoProducer: Vulkan DMA-BUF import failed %ux%u stride=%u "
                  "modifier=0x%016" G_GINT64_MODIFIER "x result=%s",
                  frame.width, frame.height, frame.stride,
                  static_cast<guint64>(modifier), vk_result_name(status));
        return nullptr;
    }
    const bool submitted = submit_imported_image(result, fill_mode, acquire_fd);
    // A failed export or wait can follow a successful submission. Hold the
    // decoder's image until teardown even when no frame can be published.
    if (upload.pending)
        result.buffer = gst_buffer_ref(buffer);
    if (!submitted) {
        g_warning("VividVideoProducer: failed to submit VA frame into DMA-BUF ring");
        return nullptr;
    }
    return &result;
}

bool
VividVideoVulkanBackend::submit_imported_image(const VividVideoVulkanImportedImage& source,
                                               VideoFillMode fill_mode, int& acquire_fd)
{
    auto& upload = uploads.front();
    const VkCommandBuffer command_buffer = upload.command;
    VividVideoVulkanExportImage& target = in_progress_image();
    if (!target)
        return false;

    const VideoBlitRegions regions =
        compute_video_blit_regions(fill_mode, source.width, source.height, target.width, target.height);
    // Cropping and centering do not require blit support. A format change
    // still needs a blit since a raw copy cannot swizzle the color channels.
    const auto region_width = static_cast<uint32_t>(regions.src1.x - regions.src0.x);
    const auto region_height = static_cast<uint32_t>(regions.src1.y - regions.src0.y);
    const bool direct_copy = source.format == target_format &&
        region_width == regions.draw_width && region_height == regions.draw_height;
    if (!prepare_upscale(source.width, source.height, source.format, fill_mode))
        return false;
    if (!upscale && !direct_copy &&
        (!(source.features & VK_FORMAT_FEATURE_BLIT_SRC_BIT) ||
         !(target_features & VK_FORMAT_FEATURE_BLIT_DST_BIT)))
        return false;
    const bool linear_filter = source.supports_linear_filter();

    if (!upload.check(vivid::vulkan::begin_transfer(command_buffer), "vkBeginCommandBuffer"))
        return false;

    const vivid::vulkan::ExportTransfer output {
        target.image, transfer.queue_family, target.initialized
    };
    const wallpaper::video::DmaBufTransfer input {
        source.image, transfer.queue_family,
        transfer.foreign_queue ? VK_QUEUE_FAMILY_FOREIGN_EXT : VK_QUEUE_FAMILY_EXTERNAL,
    };
    const VkImageMemoryBarrier acquisitions[] = { input.acquire(), output.acquire() };
    vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                         0, nullptr, 0, nullptr, 2, acquisitions);

    if (upscale) {
        const VkImageCopy copy {
            .srcSubresource = kColorLayer,
            .srcOffset = { upscale_input.offset.x, upscale_input.offset.y, 0 },
            .dstSubresource = kColorLayer,
            .extent = { upscale_input.extent.width, upscale_input.extent.height, 1 },
        };
        vkCmdCopyImage(command_buffer, source.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                       upscale->BeginUpload(command_buffer), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                       1, &copy);
        if (!blit_upscaled(command_buffer))
            return false;
    } else {
        clear_bars(command_buffer, target, regions);
    }

    if (!upscale && direct_copy) {
        last_downsample_steps = 0;
        const VkImageCopy copy {
            .srcSubresource = kColorLayer,
            .srcOffset = regions.src0,
            .dstSubresource = kColorLayer,
            .dstOffset = regions.dst0,
            .extent = { regions.draw_width, regions.draw_height, 1 },
        };
        vkCmdCopyImage(command_buffer, source.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                       target.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
    } else if (!upscale &&
               !blit_video_frame(*this, command_buffer, source.image, source.format, regions,
                                 linear_filter)) {
        return false;
    }

    const VkImageMemoryBarrier releases[] = { input.release(), output.release() };
    vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0,
                         0, nullptr, 0, nullptr, 2, releases);

    if (!submit_upload(upload, false, acquire_fd))
        return false;
    mark_frame_ready();
    return true;
}
