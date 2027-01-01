/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Protocol optimization changes in this file are derived from waywallen.
 * Source: local reference tree waywallen/ and upstream https://github.com/waywallen/waywallen.
 * Copyright owner for the waywallen-derived protocol optimization code:
 * https://github.com/hypengw <hypengwip@gmail.com>.
 */
#pragma once

#include "vivid_producer_buffer.h"
#include "vivid_vulkan_dmabuf.h"
#include "vivid_vulkan_transfer.hpp"

#include <vulkan/vulkan.h>

#include <array>
#include <cstdint>
#include <optional>

namespace vivid::vulkan
{

const char* vk_result_name(VkResult result);

// The web renderer and the wallpaper compositor both publish images with
// transfer-destination usage and the exact layout negotiated by the daemon.
enum class ExportMemory
{
    HostVisible,
    DeviceLocal,
};

struct ExportRequest
{
    uint32_t fourcc { 0 };
    uint64_t modifier { 0 };
    uint32_t plane_count { 1 };
    bool require_modifier { false };
    ExportMemory memory { ExportMemory::HostVisible };
};

struct TransferImage
{
    static constexpr uint32_t kMaxPlanes = vivid::vulkan::kMaxPlanes;

    VkDevice device { VK_NULL_HANDLE };
    VkImage image { VK_NULL_HANDLE };
    VkDeviceMemory memory { VK_NULL_HANDLE };
    VkFormat format { VK_FORMAT_UNDEFINED };
    VkFormatFeatureFlags features { 0 };
    uint32_t width { 0 };
    uint32_t height { 0 };
    uint32_t stride { 0 };
    uint32_t offset { 0 };
    uint64_t size { 0 };
    uint64_t modifier { 0 };
    int fd { -1 };
    uint32_t n_planes { 0 };
    std::array<int, kMaxPlanes> plane_fds { -1, -1, -1, -1 };
    std::array<uint32_t, kMaxPlanes> plane_strides {};
    std::array<uint32_t, kMaxPlanes> plane_offsets {};
    bool initialized { false };

    TransferImage() = default;
    TransferImage(const TransferImage&) = delete;
    TransferImage& operator=(const TransferImage&) = delete;
    TransferImage(TransferImage&& other) noexcept;
    TransferImage& operator=(TransferImage&& other) noexcept;
    ~TransferImage();

    explicit operator bool() const { return image != VK_NULL_HANDLE; }
    void reset();
};

struct TransferBuffer
{
    VkDevice device {};
    VkBuffer buffer {};
    VkDeviceMemory memory {};

    TransferBuffer() = default;
    TransferBuffer(const TransferBuffer&) = delete;
    TransferBuffer& operator=(const TransferBuffer&) = delete;
    ~TransferBuffer();
};

struct TransferRoute
{
    VkInstance instance { VK_NULL_HANDLE };
    TransferCaps transfer;
    VkFormatFeatureFlags target_features { 0 };
    VkDevice device { VK_NULL_HANDLE };
    VkQueue graphics_queue { VK_NULL_HANDLE };
    VkCommandPool command_pool { VK_NULL_HANDLE };
    VkCommandBuffer command_buffer { VK_NULL_HANDLE };
    PFN_vkGetMemoryFdKHR get_memory_fd { nullptr };
    VividVulkanDmaBufImporter importer {};
    PFN_vkGetImageDrmFormatModifierPropertiesEXT get_image_drm_format_modifier_properties { nullptr };
    TransferRoute() = default;
    TransferRoute(const TransferRoute&) = delete;
    TransferRoute& operator=(const TransferRoute&) = delete;
    ~TransferRoute();

    explicit operator bool() const { return device != VK_NULL_HANDLE; }

    bool probe(const VividGpuDevice& gpu_device);
    bool ensure_device(const VividGpuDevice& gpu_device);
    bool ensure(const VividGpuDevice& gpu_device,
                const ExportRequest& request);
    void reset();

    VkResult import_image(const VividProducerBufferSet& pool,
                          const VividProducerBuffer& buffer, TransferImage& image);
    VkResult create_buffer(TransferBuffer& buffer, VkDeviceSize size, VkBufferUsageFlags usage,
                           VkMemoryPropertyFlags required, VkMemoryPropertyFlags preferred = 0) const;
    void copy_source(VkImage image, VkBuffer destination, const VkBufferImageCopy& region) const;

    std::optional<TransferImage> create_export_image(uint32_t width,
                                                      uint32_t height,
                                                      const ExportRequest& request);
};

} // namespace vivid::vulkan
