/* SPDX-License-Identifier: GPL-2.0-only */
#include "vivid_vulkan_dmabuf.h"

#include <sys/stat.h>
#include <unistd.h>

static VkResult
dmabuf_memory_types(VkDevice device, VividVulkanDmaBufImporter* importer, int fd, guint32* types)
{
    if (!importer->get_properties)
        return VK_ERROR_EXTENSION_NOT_PRESENT;

    /* CEF and GStreamer rotate a small pool of DMA-BUFs. A duplicated fd
     * still identifies the same DMA-BUF inode, whereas the fd number can be
     * recycled immediately. Never retain a borrowed fd or an imported image. */
    struct stat st;
    const gboolean identified = fstat(fd, &st) == 0 && st.st_ino != 0;
    if (identified) {
        for (guint i = 0; i < G_N_ELEMENTS(importer->recent); ++i) {
            if (importer->recent[i].inode == st.st_ino &&
                importer->recent[i].device == st.st_dev) {
                *types = importer->recent[i].memory_types;
                return VK_SUCCESS;
            }
        }
    }

    VkMemoryFdPropertiesKHR properties = { .sType = VK_STRUCTURE_TYPE_MEMORY_FD_PROPERTIES_KHR };
    const VkResult result = importer->get_properties(
        device, VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT, fd, &properties);
    if (result != VK_SUCCESS)
        return result;

    *types = properties.memoryTypeBits;
    if (identified) {
        const guint i = importer->next;
        importer->recent[i].device = st.st_dev;
        importer->recent[i].inode = st.st_ino;
        importer->recent[i].memory_types = *types;
        importer->next = (i + 1) % G_N_ELEMENTS(importer->recent);
    }
    return VK_SUCCESS;
}

VkResult
vivid_vulkan_import_dmabuf_take_fd(VkDevice                   device,
                                   VividVulkanDmaBufImporter* importer,
                                   const VividVulkanDmaBuf*   source,
                                   VkImage*                   image,
                                   VkDeviceMemory*            memory)
{
    int fd = source->fd;
    if (fd < 0)
        return VK_ERROR_TOO_MANY_OBJECTS;

    guint32 memory_types;
    VkResult result = dmabuf_memory_types(device, importer, fd, &memory_types);
    if (result != VK_SUCCESS)
        goto close_fd;

    const VkExternalMemoryHandleTypeFlagBits handle = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT;
    /* An explicit 2D modifier layout takes only the plane offset and row
     * pitch. The DMA-BUF size belongs to the allocation, not the layout. */
    const VkSubresourceLayout plane = {
        .offset = source->offset,
        .rowPitch = source->stride,
    };
    const VkImageDrmFormatModifierExplicitCreateInfoEXT modifier = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_DRM_FORMAT_MODIFIER_EXPLICIT_CREATE_INFO_EXT,
        .drmFormatModifier = source->modifier,
        .drmFormatModifierPlaneCount = source->layouts ? source->plane_count : 1,
        .pPlaneLayouts = source->layouts ? source->layouts : &plane,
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
        goto close_fd;

    VkMemoryRequirements requirements;
    vkGetImageMemoryRequirements(device, imported, &requirements);
    const guint32 compatible = requirements.memoryTypeBits & memory_types;
    if (!compatible) {
        result = VK_ERROR_INVALID_EXTERNAL_HANDLE;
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
    if (result != VK_SUCCESS)
        goto fail;
    /* A successful allocation transfers fd ownership to Vulkan. */
    fd = -1;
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
close_fd:
    if (fd >= 0)
        close(fd);
    return result;
}
