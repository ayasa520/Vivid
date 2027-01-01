/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * Vulkan machinery for the web backend's accelerated frame path.
 *
 * The web backend publishes one Vulkan-created export ring as its DMA-BUF
 * contract. Each CEF OnAcceleratedPaint dmabuf is imported as a transient blit
 * source and copied by the GPU into one exported ring image. This route is
 * deliberately strict: if Vulkan says the CEF modifier cannot be imported for
 * the requested usage, the frame is rejected instead of publishing black or
 * stale pixels.
 */
/*
 * Protocol optimization changes in this file are derived from waywallen.
 * Source: local reference tree waywallen/ and upstream https://github.com/waywallen/waywallen.
 * Copyright owner for the waywallen-derived protocol optimization code:
 * https://github.com/hypengw <hypengwip@gmail.com>.
 */
#pragma once

#include "vivid_vulkan_route.hpp"

using VividWebVulkanImage = vivid::vulkan::TransferImage;
using VividWebVulkanExportRequest = vivid::vulkan::ExportRequest;
using VividWebVulkanExportMemory = vivid::vulkan::ExportMemory;

struct VividWebVulkanRoute : vivid::vulkan::TransferRoute
{
    void abandon_for_process_lifetime();

    /*
     * Import a single-plane RGBA/BGRA dmabuf. fd is dup'ed internally; the
     * caller keeps ownership of its descriptor for this CEF frame.
     */
    std::optional<VividWebVulkanImage> import_dmabuf_image(uint32_t width,
                                                            uint32_t height,
                                                            VkFormat format,
                                                            uint64_t modifier,
                                                            int      fd,
                                                            uint64_t object_size,
                                                            uint32_t plane_offset,
                                                            uint32_t plane_stride);

    /*
     * Blit source_rect of source into the whole target and wait for the queue
     * to finish, so the caller may release the source dmabuf (CEF reuses its
     * pool buffer as soon as OnAcceleratedPaint returns) and immediately mark
     * the ring slot ready.
     */
    bool blit_image(const VividWebVulkanImage& source,
                    int32_t  src_x,
                    int32_t  src_y,
                    uint32_t src_width,
                    uint32_t src_height,
                    VividWebVulkanImage& target);
};
