/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Protocol optimization changes in this file are derived from waywallen.
 * Source: local reference tree waywallen/ and upstream https://github.com/waywallen/waywallen.
 * Copyright owner for the waywallen-derived protocol optimization code:
 * https://github.com/hypengw <hypengwip@gmail.com>.
 */

#include "vivid_web_vulkan_route.hpp"

#include <glib.h>
#include <fcntl.h>
#include <unistd.h>

#include <algorithm>

#include <drm/drm_fourcc.h>

using vivid::vulkan::vk_result_name;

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
    importer = {};
    get_image_drm_format_modifier_properties = nullptr;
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
        .fd = fcntl(fd, F_DUPFD_CLOEXEC, 0),
        .size = object_size,
        .offset = plane_offset,
        .stride = plane_stride,
    };
    const auto status = vivid_vulkan_import_dmabuf_take_fd(
        device, &importer, &source, &result_image.image, &result_image.memory);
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

    VkResult result = vivid::vulkan::begin_transfer(command_buffer);
    if (result != VK_SUCCESS) {
        g_warning("VividWebProducer: Vulkan command buffer begin failed result=%s",
                  vk_result_name(result));
        return false;
    }

    const vivid::vulkan::ExportTransfer output {
        target.image, transfer.queue_family, target.initialized
    };
    // CEF has already rendered into the DMA-BUF outside this device. Its
    // fresh Vulkan wrapper must preserve those pixels when taking ownership.
    const VkImageMemoryBarrier source_acquire {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_GENERAL,
        .newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_EXTERNAL,
        .dstQueueFamilyIndex = transfer.queue_family,
        .image = source.image,
        .subresourceRange = vivid::vulkan::kColorRange,
    };
    const VkImageMemoryBarrier acquisitions[] = { source_acquire, output.acquire() };
    vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                         0, nullptr, 0, nullptr, 2, acquisitions);

    if (can_copy_without_scaling) {
        /*
         * CEF normally hands us a full-size BGRA dmabuf for the exact output
         * size. Prefer vkCmdCopyImage for that common case: DRM modifier
         * images are guaranteed here for transfer usage, while BLIT feature
         * support is format/modifier dependent and NVIDIA can otherwise
         * accept the command stream but leave an all-zero target.
         */
        VkImageCopy copy {
            .srcSubresource = vivid::vulkan::kColorLayer,
            .srcOffset = VkOffset3D { src_x, src_y, 0 },
            .dstSubresource = vivid::vulkan::kColorLayer,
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
            .srcSubresource = vivid::vulkan::kColorLayer,
            .srcOffsets = {
                VkOffset3D { src_x, src_y, 0 },
                VkOffset3D { src_x + static_cast<int32_t>(src_width),
                             src_y + static_cast<int32_t>(src_height),
                             1 },
            },
            .dstSubresource = vivid::vulkan::kColorLayer,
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

    const VkImageMemoryBarrier source_release {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
        .newLayout = VK_IMAGE_LAYOUT_GENERAL,
        .srcQueueFamilyIndex = transfer.queue_family,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_EXTERNAL,
        .image = source.image,
        .subresourceRange = vivid::vulkan::kColorRange,
    };
    const VkImageMemoryBarrier releases[] = { source_release, output.release() };
    vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0,
                         0, nullptr, 0, nullptr, 2, releases);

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
