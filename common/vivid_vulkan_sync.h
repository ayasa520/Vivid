/* SPDX-License-Identifier: GPL-2.0-only */
#pragma once

#include <vulkan/vulkan.h>

/* SYNC_FD support is specific to both the handle type and the operation.
 * Extension presence alone does not guarantee import or export. These
 * queries use Vulkan 1.1 entry points supplied by the owning device loader. */
static inline VkExternalSemaphoreFeatureFlags
vivid_vk_semaphore_features(VkPhysicalDevice gpu, PFN_vkGetPhysicalDeviceExternalSemaphoreProperties query)
{
    if (!query)
        return 0;
    VkPhysicalDeviceExternalSemaphoreInfo info = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_SEMAPHORE_INFO,
        .handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT,
    };
    VkExternalSemaphoreProperties properties = {
        .sType = VK_STRUCTURE_TYPE_EXTERNAL_SEMAPHORE_PROPERTIES,
    };
    query(gpu, &info, &properties);
    return properties.externalSemaphoreFeatures;
}

static inline VkBool32
vivid_vk_can_export_fence(VkPhysicalDevice gpu, PFN_vkGetPhysicalDeviceExternalFenceProperties query)
{
    if (!query)
        return VK_FALSE;
    VkPhysicalDeviceExternalFenceInfo info = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_FENCE_INFO,
        .handleType = VK_EXTERNAL_FENCE_HANDLE_TYPE_SYNC_FD_BIT,
    };
    VkExternalFenceProperties properties = {
        .sType = VK_STRUCTURE_TYPE_EXTERNAL_FENCE_PROPERTIES,
    };
    query(gpu, &info, &properties);
    return (properties.externalFenceFeatures & VK_EXTERNAL_FENCE_FEATURE_EXPORTABLE_BIT) != 0;
}

static inline VkResult
vivid_vk_export_fence(PFN_vkGetFenceFdKHR get_fd, VkDevice device, VkFence fence, int* fd)
{
    const VkFenceGetFdInfoKHR info = {
        .sType = VK_STRUCTURE_TYPE_FENCE_GET_FD_INFO_KHR,
        .fence = fence,
        .handleType = VK_EXTERNAL_FENCE_HANDLE_TYPE_SYNC_FD_BIT,
    };
    *fd = -1;
    return get_fd(device, &info, fd);
}
