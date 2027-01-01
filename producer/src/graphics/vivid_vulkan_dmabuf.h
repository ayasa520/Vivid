/* SPDX-License-Identifier: GPL-2.0-only */
#pragma once

#include <glib.h>
#include <vulkan/vulkan.h>

G_BEGIN_DECLS

/* The caller owns the returned array and releases it with g_free(). */
VkDrmFormatModifierPropertiesEXT* vivid_vulkan_format_modifiers(VkPhysicalDevice    gpu,
                                                               VkFormat            format,
                                                               guint32*            count,
                                                               VkFormatProperties* properties);

/* LINEAR uses plain linear tiling. Other modifiers use explicit DRM tiling. */
gboolean vivid_vulkan_dmabuf_export_supported(VkPhysicalDevice  gpu,
                                             VkFormat          format,
                                             guint64           modifier,
                                             VkImageUsageFlags usage);

/* Transfer source imported with an explicit DRM plane layout. */
gboolean vivid_vulkan_dmabuf_import_limits(VkPhysicalDevice gpu,
                                          VkFormat         format,
                                          guint64          modifier,
                                          VkExtent3D*      max_extent);

typedef struct {
    VkFormat format;
    VkImageUsageFlags usage;
    guint32 width;
    guint32 height;
    guint64 modifier;
    int fd;
    VkDeviceSize size;
    guint32 offset;
    guint32 stride;
    /* Optional explicit layouts for modifiers with auxiliary planes in
     * the same allocation. A null pointer uses offset and stride above. */
    const VkSubresourceLayout* layouts;
    guint32 plane_count;
} VividVulkanDmaBuf;

/* One per Vulkan device. Only the memory type mask survives a frame. */
typedef struct {
    PFN_vkGetMemoryFdPropertiesKHR get_properties;
    struct {
        guint64 device;
        guint64 inode;
        guint32 memory_types;
    } recent[8];
    guint next;
} VividVulkanDmaBufImporter;

/* Consumes the source fd on every path. The caller owns both handles on success. */
VkResult vivid_vulkan_import_dmabuf_take_fd(VkDevice                   device,
                                            VividVulkanDmaBufImporter* importer,
                                            const VividVulkanDmaBuf*   source,
                                            VkImage*                   image,
                                            VkDeviceMemory*            memory);

G_END_DECLS
