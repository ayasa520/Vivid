/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Protocol optimization changes in this file are derived from waywallen.
 * Source: local reference tree waywallen/ and upstream https://github.com/waywallen/waywallen.
 * Copyright owner for the waywallen-derived protocol optimization code:
 * https://github.com/hypengw <hypengwip@gmail.com>.
 */

#include "vivid_web_vulkan_route.hpp"
#include "vivid_vulkan_dmabuf.h"

#include <glib.h>
#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <utility>

#include <drm/drm_fourcc.h>

namespace
{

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
    case VK_ERROR_INVALID_DRM_FORMAT_MODIFIER_PLANE_LAYOUT_EXT:
        return "VK_ERROR_INVALID_DRM_FORMAT_MODIFIER_PLANE_LAYOUT_EXT";
    case VK_ERROR_TOO_MANY_OBJECTS: return "VK_ERROR_TOO_MANY_OBJECTS";
    default: return "VK_RESULT_UNKNOWN";
    }
}

} // namespace

VividWebVulkanImage::VividWebVulkanImage(VividWebVulkanImage&& other) noexcept
{
    *this = std::move(other);
}

VividWebVulkanImage&
VividWebVulkanImage::operator=(VividWebVulkanImage&& other) noexcept
{
    if (this == &other)
        return *this;
    reset();
    device = std::exchange(other.device, VK_NULL_HANDLE);
    image = std::exchange(other.image, VK_NULL_HANDLE);
    memory = std::exchange(other.memory, VK_NULL_HANDLE);
    format = std::exchange(other.format, VK_FORMAT_UNDEFINED);
    features = std::exchange(other.features, 0);
    width = std::exchange(other.width, 0);
    height = std::exchange(other.height, 0);
    stride = std::exchange(other.stride, 0);
    offset = std::exchange(other.offset, 0);
    size = std::exchange(other.size, 0);
    modifier = std::exchange(other.modifier, 0);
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

VividWebVulkanImage::~VividWebVulkanImage()
{
    reset();
}

void
VividWebVulkanImage::reset()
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
    format = VK_FORMAT_UNDEFINED;
    features = 0;
    width = 0;
    height = 0;
    stride = 0;
    offset = 0;
    size = 0;
    modifier = 0;
    n_planes = 0;
    plane_fds.fill(-1);
    plane_strides = {};
    plane_offsets = {};
    initialized = false;
}

VividWebVulkanRoute::~VividWebVulkanRoute()
{
    reset();
}

void
VividWebVulkanRoute::reset()
{
    if (device != VK_NULL_HANDLE)
        (void)vkDeviceWaitIdle(device);
    if (command_pool != VK_NULL_HANDLE && device != VK_NULL_HANDLE) {
        vkDestroyCommandPool(device, command_pool, nullptr);
        command_pool = VK_NULL_HANDLE;
        command_buffer = VK_NULL_HANDLE;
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
    get_fd_properties = nullptr;
    get_image_drm_format_modifier_properties = nullptr;
}

void
VividWebVulkanRoute::abandon_for_process_lifetime()
{
    /*
     * Runtime GPU switching happens while CEF keeps browser, launcher, and GPU
     * recovery threads alive. On NVIDIA the Vulkan loader may dlclose the ICD
     * stack from vkDestroyInstance(); in the same process Chromium can
     * concurrently fork/exec a replacement helper. That combination has been
     * observed to crash inside libnvidia-glcore during the switch. The web
     * backend already destroys the imported dmabuf images before retiring a
     * route, so the remaining instance/device/command-pool objects are small
     * process-lifetime driver allocations. Intentionally drop Vivid's handles
     * here and let the OS reclaim them at process exit instead of running the
     * unsafe loader teardown path during an interactive device change.
     */
    instance = VK_NULL_HANDLE;
    transfer = {};
    device = VK_NULL_HANDLE;
    graphics_queue = VK_NULL_HANDLE;
    command_pool = VK_NULL_HANDLE;
    command_buffer = VK_NULL_HANDLE;
    get_memory_fd = nullptr;
    get_fd_properties = nullptr;
    get_image_drm_format_modifier_properties = nullptr;
}

bool
VividWebVulkanRoute::probe(const VividGpuDevice& gpu_device)
{
    if (!transfer.probe(instance, "VividWebProducer", gpu_device))
        return false;
    // CEF supplies explicit DRM layouts even when the target is linear.
    if (!transfer.modifiers) {
        g_warning("VividWebProducer: %s lacks Vulkan DRM modifier import", gpu_device.name);
        return false;
    }
    return true;
}

bool
VividWebVulkanRoute::ensure(const VividGpuDevice& gpu_device,
                            const VividWebVulkanExportRequest& request)
{
    if (!probe(gpu_device))
        return false;
    const auto modifier = request.require_modifier && request.modifier != DRM_FORMAT_MOD_INVALID
        ? request.modifier : DRM_FORMAT_MOD_LINEAR;
    target_features = transfer.export_features(request.fourcc, modifier, request.plane_count);
    if (!target_features) {
        g_warning("VividWebProducer: unsupported DMA-BUF request fourcc=0x%08x "
                  "modifier=0x%016" G_GINT64_MODIFIER "x planes=%u",
                  request.fourcc, static_cast<guint64>(modifier), request.plane_count);
        return false;
    }
    if (device)
        return true;

    const float queue_priority = 1.0f;
    VkDeviceQueueCreateInfo queue_info {
        .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
        .pNext = nullptr,
        .flags = 0,
        .queueFamilyIndex = transfer.queue_family,
        .queueCount = 1,
        .pQueuePriorities = &queue_priority,
    };
    VkDeviceCreateInfo device_info {
        .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
        .pNext = nullptr,
        .flags = 0,
        .queueCreateInfoCount = 1,
        .pQueueCreateInfos = &queue_info,
        .enabledLayerCount = 0,
        .ppEnabledLayerNames = nullptr,
        .enabledExtensionCount = static_cast<uint32_t>(transfer.extensions.size()),
        .ppEnabledExtensionNames = transfer.extensions.data(),
        .pEnabledFeatures = nullptr,
    };
    VkResult result = vkCreateDevice(transfer.gpu, &device_info, nullptr, &device);
    if (result != VK_SUCCESS) {
        g_warning("VividWebProducer: failed to create Vulkan device gpu=%s result=%s",
                  transfer.name.c_str(),
                  vk_result_name(result));
        reset();
        return false;
    }

    vkGetDeviceQueue(device, transfer.queue_family, 0, &graphics_queue);
    get_memory_fd =
        reinterpret_cast<PFN_vkGetMemoryFdKHR>(vkGetDeviceProcAddr(device,
                                                                    "vkGetMemoryFdKHR"));
    get_fd_properties = reinterpret_cast<PFN_vkGetMemoryFdPropertiesKHR>(
        vkGetDeviceProcAddr(device, "vkGetMemoryFdPropertiesKHR"));
    get_image_drm_format_modifier_properties =
        reinterpret_cast<PFN_vkGetImageDrmFormatModifierPropertiesEXT>(
            vkGetDeviceProcAddr(device, "vkGetImageDrmFormatModifierPropertiesEXT"));
    if (!graphics_queue || !get_memory_fd || !get_fd_properties ||
        !get_image_drm_format_modifier_properties) {
        g_warning("VividWebProducer: Vulkan device gpu=%s missing queue/getMemoryFd/getMemoryFdProperties/"
                  "getImageDrmFormatModifierProperties",
                  transfer.name.c_str());
        reset();
        return false;
    }

    VkCommandPoolCreateInfo pool_info {
        .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .pNext = nullptr,
        .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
        .queueFamilyIndex = transfer.queue_family,
    };
    result = vkCreateCommandPool(device, &pool_info, nullptr, &command_pool);
    if (result != VK_SUCCESS) {
        g_warning("VividWebProducer: failed to create Vulkan command pool result=%s",
                  vk_result_name(result));
        reset();
        return false;
    }

    VkCommandBufferAllocateInfo command_info {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .pNext = nullptr,
        .commandPool = command_pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
        .commandBufferCount = 1,
    };
    result = vkAllocateCommandBuffers(device, &command_info, &command_buffer);
    if (result != VK_SUCCESS) {
        g_warning("VividWebProducer: failed to allocate Vulkan command buffer result=%s",
                  vk_result_name(result));
        reset();
        return false;
    }

    g_message("VividWebProducer: Vulkan blit/export route ready on gpu=%s node=%s",
              transfer.name.c_str(), gpu_device.render_node);
    return true;
}

std::optional<VividWebVulkanImage>
VividWebVulkanRoute::create_export_image(uint32_t width,
                                          uint32_t height,
                                          const VividWebVulkanExportRequest& request)
{
    if (device == VK_NULL_HANDLE || get_memory_fd == nullptr || width == 0 || height == 0)
        return std::nullopt;

    const bool modifier_path = request.require_modifier &&
        request.modifier != DRM_FORMAT_MOD_LINEAR &&
        request.modifier != DRM_FORMAT_MOD_INVALID;
    const auto format = vivid::vulkan::fourcc_to_vk_format(request.fourcc);
    VividWebVulkanImage image;
    image.device = device;
    image.format = format;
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
        .format = format,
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
    VkResult result = vkCreateImage(device, &image_info, nullptr, &image.image);
    if (result != VK_SUCCESS) {
        g_warning("VividWebProducer: failed to create export image %ux%u result=%s",
                  width,
                  height,
                  vk_result_name(result));
        return std::nullopt;
    }

    VkMemoryRequirements requirements {};
    vkGetImageMemoryRequirements(device, image.image, &requirements);
    const bool prefer_device_local =
        modifier_path || request.memory == VividWebVulkanExportMemory::DeviceLocal;
    const VkMemoryPropertyFlags required_memory_flags = prefer_device_local
        ? VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT
        : static_cast<VkMemoryPropertyFlags>(VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                             VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    const VkMemoryPropertyFlags forbidden_memory_flags =
        (!prefer_device_local && transfer.discrete)
            ? VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT
            : 0;
    const auto memory_type =
        transfer.memory_type(requirements.memoryTypeBits, required_memory_flags, forbidden_memory_flags);
    if (!memory_type.has_value()) {
        g_warning("VividWebProducer: no suitable export memory type for web ring "
                  "image %ux%u modifier=0x%016" G_GINT64_MODIFIER "x "
                  "memoryTypeBits=0x%x required=0x%x forbidden=0x%x gpu=%s",
                  width,
                  height,
                  static_cast<guint64>(image.modifier),
                  requirements.memoryTypeBits,
                  required_memory_flags,
                  forbidden_memory_flags,
                  transfer.name.c_str());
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
        /*
         * Waywallen always dedicates exported DMA-BUF image memory.  The
         * cached requirement flag was queried for LINEAR tiling and cannot be
         * used to decide the allocation chain for a DRM modifier image.
         */
        .pNext = &dedicated_info,
        .handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT,
    };
    VkMemoryAllocateInfo allocate_info {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .pNext = &export_info,
        .allocationSize = requirements.size,
        .memoryTypeIndex = memory_type.value(),
    };
    result = vkAllocateMemory(device, &allocate_info, nullptr, &image.memory);
    if (result != VK_SUCCESS) {
        g_warning("VividWebProducer: failed to allocate export image memory result=%s",
                  vk_result_name(result));
        return std::nullopt;
    }

    result = vkBindImageMemory(device, image.image, image.memory, 0);
    if (result != VK_SUCCESS) {
        g_warning("VividWebProducer: failed to bind export image memory result=%s",
                  vk_result_name(result));
        return std::nullopt;
    }

    VkMemoryGetFdInfoKHR fd_info {
        .sType = VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR,
        .pNext = nullptr,
        .memory = image.memory,
        .handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT,
    };
    result = get_memory_fd(device, &fd_info, &image.fd);
    if (result != VK_SUCCESS || image.fd < 0) {
        g_warning("VividWebProducer: failed to export image DMA-BUF fd result=%s fd=%d",
                  vk_result_name(result),
                  image.fd);
        return std::nullopt;
    }

    if (modifier_path && get_image_drm_format_modifier_properties) {
        VkImageDrmFormatModifierPropertiesEXT modifier_properties {
            .sType = VK_STRUCTURE_TYPE_IMAGE_DRM_FORMAT_MODIFIER_PROPERTIES_EXT,
            .pNext = nullptr,
            .drmFormatModifier = 0,
        };
        const VkResult modifier_result =
            get_image_drm_format_modifier_properties(device,
                                                     image.image,
                                                     &modifier_properties);
        if (modifier_result != VK_SUCCESS ||
            modifier_properties.drmFormatModifier != request.modifier) {
            g_warning("VividWebProducer: export image modifier mismatch requested=0x%016"
                      G_GINT64_MODIFIER "x actual=0x%016" G_GINT64_MODIFIER
                      "x result=%s",
                      static_cast<guint64>(request.modifier),
                      static_cast<guint64>(modifier_properties.drmFormatModifier),
                      vk_result_name(modifier_result));
            return std::nullopt;
        }
        image.modifier = modifier_properties.drmFormatModifier;
    }

    const std::array<VkImageAspectFlagBits, VividWebVulkanImage::kMaxPlanes> plane_aspects {
        VK_IMAGE_ASPECT_MEMORY_PLANE_0_BIT_EXT,
        VK_IMAGE_ASPECT_MEMORY_PLANE_1_BIT_EXT,
        VK_IMAGE_ASPECT_MEMORY_PLANE_2_BIT_EXT,
        VK_IMAGE_ASPECT_MEMORY_PLANE_3_BIT_EXT,
    };
    const uint32_t plane_count = modifier_path ? request.plane_count : 1u;
    if (plane_count == 0 || plane_count > VividWebVulkanImage::kMaxPlanes) {
        g_warning("VividWebProducer: export image requested invalid plane count=%u",
                  plane_count);
        return std::nullopt;
    }

    image.n_planes = plane_count;
    image.size = static_cast<uint64_t>(requirements.size);
    for (uint32_t plane = 0; plane < plane_count; plane++) {
        const VkImageSubresource subresource {
            .aspectMask = modifier_path ? plane_aspects[plane] : VK_IMAGE_ASPECT_COLOR_BIT,
            .mipLevel = 0,
            .arrayLayer = 0,
        };
        VkSubresourceLayout actual_layout {};
        vkGetImageSubresourceLayout(device, image.image, &subresource, &actual_layout);
        if (actual_layout.rowPitch > G_MAXUINT32 || actual_layout.offset > G_MAXUINT32) {
            g_warning("VividWebProducer: export image plane=%u layout is too large "
                      "rowPitch=%llu offset=%llu",
                      plane,
                      static_cast<unsigned long long>(actual_layout.rowPitch),
                      static_cast<unsigned long long>(actual_layout.offset));
            return std::nullopt;
        }

        image.plane_strides[plane] = static_cast<uint32_t>(actual_layout.rowPitch);
        image.plane_offsets[plane] = static_cast<uint32_t>(actual_layout.offset);
        image.plane_fds[plane] = plane == 0 ? image.fd : fcntl(image.fd, F_DUPFD_CLOEXEC, 3);
        if (image.plane_fds[plane] < 0) {
            g_warning("VividWebProducer: failed to duplicate export plane fd plane=%u: %s",
                      plane,
                      g_strerror(errno));
            return std::nullopt;
        }
    }

    image.offset = image.plane_offsets[0];
    image.stride = image.plane_strides[0];
    if (!modifier_path && image.stride < width * 4u) {
        g_warning("VividWebProducer: export image has invalid stride=%u width=%u",
                  image.stride,
                  width);
        return std::nullopt;
    }

    return image;
}

std::optional<VividWebVulkanImage>
VividWebVulkanRoute::import_dmabuf_image(uint32_t width,
                                          uint32_t height,
                                          VkFormat format,
                                          uint64_t modifier,
                                          int      fd,
                                          uint64_t object_size,
                                          uint32_t plane_offset,
                                          uint32_t plane_stride)
{
    if (device == VK_NULL_HANDLE || width == 0 || height == 0 || fd < 0 ||
        plane_stride == 0)
        return std::nullopt;
    if (modifier == DRM_FORMAT_MOD_INVALID)
        modifier = DRM_FORMAT_MOD_LINEAR;

    VividWebVulkanImage result_image;
    result_image.device = device;
    result_image.format = format;
    result_image.width = width;
    result_image.height = height;

    result_image.features = transfer.import_features(format, modifier, width, height);
    if (!result_image.features)
        return std::nullopt;

    const VividVulkanDmaBuf source {
        .format = format,
        .usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
        .width = width,
        .height = height,
        .modifier = modifier,
        .fd = fd,
        .size = object_size,
        .offset = plane_offset,
        .stride = plane_stride,
    };
    const auto status = vivid_vulkan_import_dmabuf(
        device, get_fd_properties, &source, &result_image.image, &result_image.memory);
    if (status != VK_SUCCESS) {
        g_warning("VividWebProducer: Vulkan DMA-BUF import failed %ux%u stride=%u "
                  "modifier=0x%016" G_GINT64_MODIFIER "x result=%s",
                  width, height, plane_stride, static_cast<guint64>(modifier), vk_result_name(status));
        return std::nullopt;
    }
    return result_image;
}

bool
VividWebVulkanRoute::blit_image(const VividWebVulkanImage& source,
                                 int32_t  src_x,
                                 int32_t  src_y,
                                 uint32_t src_width,
                                 uint32_t src_height,
                                 VividWebVulkanImage& target)
{
    if (device == VK_NULL_HANDLE || command_buffer == VK_NULL_HANDLE || !source || !target) {
        g_warning("VividWebProducer: Vulkan blit skipped because route/source/target "
                  "is unavailable device=%p command-buffer=%p source=%p target=%p",
                  (void*)device,
                  (void*)command_buffer,
                  (void*)source.image,
                  (void*)target.image);
        return false;
    }

    src_x = std::clamp(src_x, 0, static_cast<int32_t>(source.width) - 1);
    src_y = std::clamp(src_y, 0, static_cast<int32_t>(source.height) - 1);
    src_width = std::clamp(src_width,
                           1u,
                           source.width - static_cast<uint32_t>(src_x));
    src_height = std::clamp(src_height,
                            1u,
                            source.height - static_cast<uint32_t>(src_y));

    const bool can_copy_without_scaling = source.format == target.format &&
        src_width == target.width && src_height == target.height;
    if (!can_copy_without_scaling && (!(source.features & VK_FORMAT_FEATURE_BLIT_SRC_BIT) ||
                                      !(target_features & VK_FORMAT_FEATURE_BLIT_DST_BIT)))
        return false;

    VkResult result = vkResetCommandBuffer(command_buffer, 0);
    if (result != VK_SUCCESS) {
        g_warning("VividWebProducer: Vulkan command buffer reset failed result=%s",
                  vk_result_name(result));
        return false;
    }

    VkCommandBufferBeginInfo begin_info {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .pNext = nullptr,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
        .pInheritanceInfo = nullptr,
    };
    result = vkBeginCommandBuffer(command_buffer, &begin_info);
    if (result != VK_SUCCESS) {
        g_warning("VividWebProducer: Vulkan command buffer begin failed result=%s",
                  vk_result_name(result));
        return false;
    }

    const VkImageSubresourceRange color_range {
        .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
        .baseMipLevel = 0,
        .levelCount = 1,
        .baseArrayLayer = 0,
        .layerCount = 1,
    };

    VkImageMemoryBarrier source_to_transfer {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .pNext = nullptr,
        .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT,
        /*
         * The source image is a fresh Vulkan wrapper around a DMA-BUF that CEF
         * has already rendered into outside this VkDevice. Treating it as
         * UNDEFINED lets the driver discard those external contents during the
         * layout transition, which can produce a perfectly successful black
         * blit. Acquire ownership from EXTERNAL and preserve the external
         * GENERAL layout so the browser pixels survive into TRANSFER_SRC.
         */
        .oldLayout = VK_IMAGE_LAYOUT_GENERAL,
        .newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_EXTERNAL,
        .dstQueueFamilyIndex = transfer.queue_family,
        .image = source.image,
        .subresourceRange = color_range,
    };
    vkCmdPipelineBarrier(command_buffer,
                         VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_DEPENDENCY_BY_REGION_BIT,
                         0,
                         nullptr,
                         0,
                         nullptr,
                         1,
                         &source_to_transfer);

    /*
     * Ring slots are read by the display consumer between writes; ownership
     * mirrors the video backend: acquire from EXTERNAL once the slot has been
     * published before, write, then release back to EXTERNAL before the
     * FRAME_READY index leaves the backend.
     */
    VkImageMemoryBarrier acquire {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .pNext = nullptr,
        .srcAccessMask = target.initialized
            ? static_cast<VkAccessFlags>(VK_ACCESS_MEMORY_READ_BIT)
            : static_cast<VkAccessFlags>(0),
        .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .oldLayout = target.initialized ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_UNDEFINED,
        .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .srcQueueFamilyIndex = target.initialized
            ? VK_QUEUE_FAMILY_EXTERNAL
            : VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = target.initialized
            ? transfer.queue_family
            : VK_QUEUE_FAMILY_IGNORED,
        .image = target.image,
        .subresourceRange = color_range,
    };
    vkCmdPipelineBarrier(command_buffer,
                         target.initialized ? VK_PIPELINE_STAGE_ALL_COMMANDS_BIT
                                            : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_DEPENDENCY_BY_REGION_BIT,
                         0,
                         nullptr,
                         0,
                         nullptr,
                         1,
                         &acquire);

    if (can_copy_without_scaling) {
        /*
         * CEF normally hands us a full-size BGRA dmabuf for the exact output
         * size. Prefer vkCmdCopyImage for that common case: DRM modifier
         * images are guaranteed here for transfer usage, while BLIT feature
         * support is format/modifier dependent and NVIDIA can otherwise
         * accept the command stream but leave an all-zero target.
         */
        VkImageCopy copy {
            .srcSubresource =
                VkImageSubresourceLayers {
                    .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                    .mipLevel = 0,
                    .baseArrayLayer = 0,
                    .layerCount = 1,
                },
            .srcOffset = VkOffset3D { src_x, src_y, 0 },
            .dstSubresource =
                VkImageSubresourceLayers {
                    .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                    .mipLevel = 0,
                    .baseArrayLayer = 0,
                    .layerCount = 1,
                },
            .dstOffset = VkOffset3D { 0, 0, 0 },
            .extent = VkExtent3D { target.width, target.height, 1 },
        };
        vkCmdCopyImage(command_buffer,
                       source.image,
                       VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                       target.image,
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                       1,
                       &copy);
    } else {
        VkImageBlit blit {
            .srcSubresource =
                VkImageSubresourceLayers {
                    .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                    .mipLevel = 0,
                    .baseArrayLayer = 0,
                    .layerCount = 1,
                },
            .srcOffsets = {
                VkOffset3D { src_x, src_y, 0 },
                VkOffset3D { src_x + static_cast<int32_t>(src_width),
                             src_y + static_cast<int32_t>(src_height),
                             1 },
            },
            .dstSubresource =
                VkImageSubresourceLayers {
                    .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                    .mipLevel = 0,
                    .baseArrayLayer = 0,
                    .layerCount = 1,
                },
            .dstOffsets = {
                VkOffset3D { 0, 0, 0 },
                VkOffset3D { static_cast<int32_t>(target.width),
                             static_cast<int32_t>(target.height),
                             1 },
            },
        };
        vkCmdBlitImage(command_buffer,
                       source.image,
                       VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                       target.image,
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                       1,
                       &blit,
                       VK_FILTER_NEAREST);
    }

    VkImageMemoryBarrier release_source {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .pNext = nullptr,
        .srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT,
        .dstAccessMask = VK_ACCESS_MEMORY_READ_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
        .newLayout = VK_IMAGE_LAYOUT_GENERAL,
        .srcQueueFamilyIndex = transfer.queue_family,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_EXTERNAL,
        .image = source.image,
        .subresourceRange = color_range,
    };
    vkCmdPipelineBarrier(command_buffer,
                         VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
                         VK_DEPENDENCY_BY_REGION_BIT,
                         0,
                         nullptr,
                         0,
                         nullptr,
                         1,
                         &release_source);

    VkImageMemoryBarrier release {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .pNext = nullptr,
        .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_MEMORY_READ_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .newLayout = VK_IMAGE_LAYOUT_GENERAL,
        .srcQueueFamilyIndex = transfer.queue_family,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_EXTERNAL,
        .image = target.image,
        .subresourceRange = color_range,
    };
    vkCmdPipelineBarrier(command_buffer,
                         VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
                         VK_DEPENDENCY_BY_REGION_BIT,
                         0,
                         nullptr,
                         0,
                         nullptr,
                         1,
                         &release);

    result = vkEndCommandBuffer(command_buffer);
    if (result != VK_SUCCESS) {
        g_warning("VividWebProducer: Vulkan command buffer end failed result=%s",
                  vk_result_name(result));
        return false;
    }

    VkSubmitInfo submit_info {
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
        .pNext = nullptr,
        .waitSemaphoreCount = 0,
        .pWaitSemaphores = nullptr,
        .pWaitDstStageMask = nullptr,
        .commandBufferCount = 1,
        .pCommandBuffers = &command_buffer,
        .signalSemaphoreCount = 0,
        .pSignalSemaphores = nullptr,
    };
    result = vkQueueSubmit(graphics_queue, 1, &submit_info, VK_NULL_HANDLE);
    if (result != VK_SUCCESS) {
        g_warning("VividWebProducer: Vulkan blit submit failed result=%s",
                  vk_result_name(result));
        return false;
    }
    /*
     * The CEF buffer behind `source` is returned to its pool the moment
     * OnAcceleratedPaint returns, so the copy must be complete before this
     * function does.
     */
    result = vkQueueWaitIdle(graphics_queue);
    if (result != VK_SUCCESS) {
        g_warning("VividWebProducer: Vulkan blit wait failed result=%s",
                  vk_result_name(result));
        return false;
    }

    target.initialized = true;
    return true;
}
