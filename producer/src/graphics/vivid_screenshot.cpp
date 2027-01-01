/* SPDX-License-Identifier: GPL-2.0-only */
#include "vivid_screenshot.h"
#include "vivid_vulkan_route.hpp"
#include "../../../common/vivid_sync_file.h"

#include <drm_fourcc.h>
#include <fcntl.h>
#include <gio/gio.h>
#include <linux/dma-buf.h>
#include <png.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

struct _VividScreenshotReader
{
    VividGpuDevice gpu {};
    vivid::vulkan::TransferRoute route;
};

namespace
{
using namespace vivid::vulkan;

bool sync_read(int fd, uint64_t phase)
{
    dma_buf_sync sync { phase | DMA_BUF_SYNC_READ };
    while (ioctl(fd, DMA_BUF_IOCTL_SYNC, &sync) < 0) {
        if (errno != EINTR && errno != EAGAIN)
            return false;
    }
    return true;
}

bool read_linear(const VividProducerBufferSet& image, guint8* pixels)
{
    const auto& buffer = image.buffers[0];
    const auto& plane = buffer.planes[0];
    const size_t row = size_t(image.width) * 4;
    if (image.modifier != DRM_FORMAT_MOD_LINEAR || buffer.n_planes != 1 ||
        plane.stride < row || plane.offset + uint64_t(plane.stride) * (image.height - 1) + row > buffer.size)
        return false;

    // Linear cross-device pools may be the only option on a GPU without
    // explicit modifier import. Fence completion and CPU cache coherency
    // are separate requirements for reading a mapped DMA-BUF.
    void* mapping = mmap(nullptr, buffer.size, PROT_READ, MAP_SHARED, plane.fd, 0);
    if (mapping == MAP_FAILED)
        return false;
    bool ok = sync_read(plane.fd, DMA_BUF_SYNC_START);
    if (ok) {
        const auto* src = static_cast<const guint8*>(mapping) + plane.offset;
        for (uint32_t y = 0; y < image.height; ++y)
            std::memcpy(pixels + y * row, src + size_t(y) * plane.stride, row);
        ok = sync_read(plane.fd, DMA_BUF_SYNC_END);
    }
    munmap(mapping, buffer.size);
    return ok;
}

VkResult read_vulkan(VividScreenshotReader& reader, const VividProducerBufferSet& image,
                     guint8* pixels, size_t size)
{
    auto& route = reader.route;
    if (!route.ensure_device(reader.gpu))
        return VK_ERROR_INITIALIZATION_FAILED;
    TransferImage source;
    VkResult rc = route.import_image(image, image.buffers[0], source);
    if (rc != VK_SUCCESS)
        return rc;
    TransferBuffer staging;
    rc = route.create_buffer(staging, size, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                             VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT, VK_MEMORY_PROPERTY_HOST_CACHED_BIT);
    if (rc != VK_SUCCESS)
        return rc;

    const VkDevice device = route.device;
    const auto cmd = route.command_buffer;
    rc = begin_transfer(cmd);
    if (rc != VK_SUCCESS)
        return rc;
    route.copy_source(source.image, staging.buffer, {
        .imageSubresource = kColorLayer,
        .imageExtent = { image.width, image.height, 1 },
    });
    const VkMemoryBarrier barrier {
        .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_HOST_READ_BIT,
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                         0, 1, &barrier, 0, nullptr, 0, nullptr);
    rc = vkEndCommandBuffer(cmd);
    if (rc != VK_SUCCESS)
        return rc;
    const VkSubmitInfo submit {
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
        .commandBufferCount = 1,
        .pCommandBuffers = &cmd,
    };
    rc = vkQueueSubmit(route.graphics_queue, 1, &submit, VK_NULL_HANDLE);
    if (rc != VK_SUCCESS)
        return rc;
    // Only one job uses this queue at a time. Drain it before
    // releasing the source even if the HTTP client has disconnected.
    rc = vkQueueWaitIdle(route.graphics_queue);
    if (rc != VK_SUCCESS)
        return rc;

    void* mapped = nullptr;
    rc = vkMapMemory(device, staging.memory, 0, VK_WHOLE_SIZE, 0, &mapped);
    if (rc != VK_SUCCESS)
        return rc;
    const VkMappedMemoryRange range {
        .sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE,
        .memory = staging.memory,
        .size = VK_WHOLE_SIZE,
    };
    rc = vkInvalidateMappedMemoryRanges(device, 1, &range);
    if (rc == VK_SUCCESS)
        std::memcpy(pixels, mapped, size);
    vkUnmapMemory(device, staging.memory);
    return rc;
}

void unpremultiply(guint8* pixels, size_t count)
{
    for (size_t i = 0; i < count; ++i, pixels += 4) {
        const unsigned alpha = pixels[3];
        if (alpha == 255)
            continue;
        for (int c = 0; c < 3; ++c)
            pixels[c] = alpha ? std::min(255u, (pixels[c] * 255u + alpha / 2) / alpha) : 0;
    }
}
} // namespace

VividScreenshotReader* vivid_screenshot_reader_new()
{
    return new VividScreenshotReader;
}

void vivid_screenshot_reader_free(VividScreenshotReader* reader)
{
    delete reader;
}

gboolean vivid_screenshot_reader_prepare(VividScreenshotReader* reader,
                                         const VividGpuDevice* device,
                                         guint64 modifier, GError** error)
{
    // Keep the device and command pool across downloads. Repeatedly loading
    // and unloading a Vulkan driver can exhaust its static TLS allocation.
    // Imported images and staging memory only live for a single readback.
    if (reader->route && !vivid_gpu_device_runtime_equal(&reader->gpu, device))
        reader->route.reset();
    reader->gpu = *device;
    if (modifier == DRM_FORMAT_MOD_LINEAR || reader->route.ensure_device(*device))
        return TRUE;
    reader->route.reset();
    g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED, "Cannot initialize wallpaper readback");
    return FALSE;
}

guint8* vivid_screenshot_read_pixels(VividScreenshotReader* reader,
                                     const VividProducerBufferSet* image,
                                     gint acquire_fd, GError** error)
{
    if (image->n_buffers != 1 || !image->width || !image->height ||
        image->width > G_MAXSIZE / 4 / image->height ||
        vivid::vulkan::fourcc_to_vk_format(image->fourcc) == VK_FORMAT_UNDEFINED) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED, "Unsupported wallpaper image");
        return nullptr;
    }
    const int wait = acquire_fd < 0 ? 0 : vivid_sync_file_wait(acquire_fd, 1000000000);
    if (wait) {
        g_set_error(error, G_IO_ERROR, g_io_error_from_errno(-wait),
                    "Wallpaper frame did not complete: %s", g_strerror(-wait));
        return nullptr;
    }

    const size_t size = size_t(image->width) * image->height * 4;
    g_autofree guint8* pixels = static_cast<guint8*>(g_try_malloc(size));
    if (!pixels) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_NO_SPACE, "Cannot allocate wallpaper pixels");
        return nullptr;
    }
    if (!read_linear(*image, pixels)) {
        const VkResult result = read_vulkan(*reader, *image, pixels, size);
        if (result != VK_SUCCESS) {
            if (result == VK_ERROR_DEVICE_LOST || result == VK_ERROR_INITIALIZATION_FAILED)
                reader->route.reset();
            g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "Wallpaper readback failed: %s",
                        vivid::vulkan::vk_result_name(result));
            return nullptr;
        }
    }
    return g_steal_pointer(&pixels);
}

gint vivid_screenshot_encode_png(const VividProducerBufferSet* image, guint8* pixels, GError** error)
{
    if (image->premultiplied)
        unpremultiply(pixels, size_t(image->width) * image->height);

    png_image png {};
    png.version = PNG_IMAGE_VERSION;
    png.width = image->width;
    png.height = image->height;
    png.format = image->fourcc == DRM_FORMAT_ARGB8888 ? PNG_FORMAT_BGRA : PNG_FORMAT_RGBA;
    png.flags = PNG_IMAGE_FLAG_FAST;

    const int fd = memfd_create("vivid-wallpaper.png", MFD_CLOEXEC | MFD_ALLOW_SEALING);
    FILE* stream = fd < 0 ? nullptr : fdopen(fd, "wb");
    if (!stream) {
        g_set_error(error, G_IO_ERROR, g_io_error_from_errno(errno),
                    "Cannot create screenshot: %s", g_strerror(errno));
        if (fd >= 0)
            close(fd);
        return -1;
    }

    int result = -1;
    if (!png_image_write_to_stdio(&png, stream, 0, pixels, 0, nullptr)) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "Cannot encode wallpaper: %s", png.message);
    } else {
        // Send a complete, immutable file. The controller never needs
        // access to GPU memory or a writable path inside the sandbox.
        const int seals = F_SEAL_WRITE | F_SEAL_SHRINK | F_SEAL_GROW | F_SEAL_SEAL;
        if (!fflush(stream) && fcntl(fd, F_ADD_SEALS, seals) == 0) {
            g_autofree char* path = g_strdup_printf("/proc/self/fd/%d", fd);
            result = open(path, O_RDONLY | O_CLOEXEC);
        }
        if (result < 0)
            g_set_error(error, G_IO_ERROR, g_io_error_from_errno(errno),
                        "Cannot finalize screenshot: %s", g_strerror(errno));
    }
    png_image_free(&png);
    fclose(stream);
    return result;
}
