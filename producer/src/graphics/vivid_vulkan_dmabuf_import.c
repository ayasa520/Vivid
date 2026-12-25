/* SPDX-License-Identifier: GPL-2.0-only */
#include "vivid_vulkan_dmabuf.h"

#include <unistd.h>

VkResult
vivid_vulkan_import_dmabuf(VkDevice                       device,
                           PFN_vkGetMemoryFdPropertiesKHR get_fd_properties,
                           const VividVulkanDmaBuf*       source,
                           VkImage*                       image,
                           VkDeviceMemory*                memory)
{
    if (!get_fd_properties)
        return VK_ERROR_EXTENSION_NOT_PRESENT;

    const VkExternalMemoryHandleTypeFlagBits handle = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT;
    VkMemoryFdPropertiesKHR properties = { .sType = VK_STRUCTURE_TYPE_MEMORY_FD_PROPERTIES_KHR };
    VkResult result = get_fd_properties(device, handle, source->fd, &properties);
    if (result != VK_SUCCESS)
        return result;

    /* An explicit 2D modifier layout takes only the plane offset and row
     * pitch. The DMA-BUF size belongs to the allocation, not the layout. */
    const VkSubresourceLayout plane = {
        .offset = source->offset,
        .rowPitch = source->stride,
    };
    const VkImageDrmFormatModifierExplicitCreateInfoEXT modifier = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_DRM_FORMAT_MODIFIER_EXPLICIT_CREATE_INFO_EXT,
        .drmFormatModifier = source->modifier,
        .drmFormatModifierPlaneCount = 1,
        .pPlaneLayouts = &plane,
    };
    const VkExternalMemoryImageCreateInfo external = {
        .sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO,
        .pNext = &modifier,
        .handleTypes = handle,
    };
    const VkImageCreateInfo info = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .pNext = &external,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = source->format,
        .extent = { source->width, source->height, 1 },
        .mipLevels = 1,
        .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT,
        .usage = source->usage,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    VkImage imported;
    result = vkCreateImage(device, &info, NULL, &imported);
    if (result != VK_SUCCESS)
        return result;

    VkMemoryRequirements requirements;
    vkGetImageMemoryRequirements(device, imported, &requirements);
    const guint32 compatible = requirements.memoryTypeBits & properties.memoryTypeBits;
    if (!compatible) {
        result = VK_ERROR_INVALID_EXTERNAL_HANDLE;
        goto fail;
    }

    /* CEF and GStreamer retain the input fd. Vulkan takes ownership of the
     * duplicate only when the import allocation succeeds. */
    const int fd = dup(source->fd);
    if (fd < 0) {
        result = VK_ERROR_TOO_MANY_OBJECTS;
        goto fail;
    }
    const VkMemoryDedicatedAllocateInfo dedicated = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO,
        .image = imported,
    };
    const VkImportMemoryFdInfoKHR import = {
        .sType = VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR,
        .pNext = &dedicated,
        .handleType = handle,
        .fd = fd,
    };
    const VkMemoryAllocateInfo allocation = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .pNext = &import,
        .allocationSize = MAX(requirements.size, source->size),
        .memoryTypeIndex = (guint32)g_bit_nth_lsf(compatible, -1),
    };
    VkDeviceMemory backing;
    result = vkAllocateMemory(device, &allocation, NULL, &backing);
    if (result != VK_SUCCESS) {
        close(fd);
        goto fail;
    }
    result = vkBindImageMemory(device, imported, backing, 0);
    if (result != VK_SUCCESS) {
        vkFreeMemory(device, backing, NULL);
        goto fail;
    }
    *image = imported;
    *memory = backing;
    return VK_SUCCESS;

fail:
    vkDestroyImage(device, imported, NULL);
    return result;
}
