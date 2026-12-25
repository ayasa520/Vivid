/* SPDX-License-Identifier: GPL-2.0-only */
#pragma once

#include "vivid_gpu_devices.h"

#include <vulkan/vulkan.h>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace vivid::vulkan
{

constexpr uint32_t kMaxPlanes = 4;
constexpr VkImageUsageFlags kExportImageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT;

VkFormat fourcc_to_vk_format(uint32_t fourcc);

// Video and web both transfer single-plane sources into an exported image
// ring. Each backend owns its instance and resets this snapshot on GPU change.
struct TransferCaps
{
    VkPhysicalDevice gpu { VK_NULL_HANDLE };
    uint32_t queue_family { 0 };
    std::string name;
    VkPhysicalDeviceMemoryProperties memory {};
    bool discrete { false };
    bool modifiers { false };
    bool foreign_queue { false };
    bool sync_fd { false };
    bool timeline_fd { false };
    std::vector<const char*> extensions;
    struct ExportFormat
    {
        uint32_t fourcc;
        uint64_t modifier;
        uint32_t plane_count;
        VkFormatFeatureFlags features;
    };
    std::vector<ExportFormat> exports;

    bool probe(VkInstance& instance, const char* app_name, const VividGpuDevice& device);
    VkFormatFeatureFlags export_features(uint32_t fourcc, uint64_t modifier, uint32_t planes) const;
    VkFormatFeatureFlags import_features(VkFormat format, uint64_t modifier,
                                         uint32_t width, uint32_t height);
    std::optional<uint32_t> memory_type(uint32_t bits, VkMemoryPropertyFlags required,
                                        VkMemoryPropertyFlags forbidden = 0) const;

private:
    struct ImportFormat
    {
        VkFormat format;
        uint64_t modifier;
        VkFormatFeatureFlags features;
        VkExtent3D limit {};
    };
    std::vector<ImportFormat> imports;
};

} // namespace vivid::vulkan
