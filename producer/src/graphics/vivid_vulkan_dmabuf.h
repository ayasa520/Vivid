/* SPDX-License-Identifier: GPL-2.0-only */
#pragma once

#include <glib.h>
#include <vulkan/vulkan.h>

G_BEGIN_DECLS

/* The caller owns the returned array and releases it with g_free(). */
VkDrmFormatModifierPropertiesEXT* vivid_vulkan_format_modifiers(VkPhysicalDevice gpu,
                                                               VkFormat         format,
                                                               guint32*         count);

/* LINEAR uses plain linear tiling. Other modifiers use explicit DRM tiling. */
gboolean vivid_vulkan_dmabuf_export_supported(VkPhysicalDevice  gpu,
                                             VkFormat          format,
                                             guint64           modifier,
                                             VkImageUsageFlags usage);

G_END_DECLS
