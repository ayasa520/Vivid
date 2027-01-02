/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Protocol optimization changes in this file are derived from waywallen.
 * Source: local reference tree waywallen/ and upstream https://github.com/waywallen/waywallen.
 * Copyright owner for the waywallen-derived protocol optimization code:
 * https://github.com/hypengw <hypengwip@gmail.com>.
 */
#include "vivid_vulkan_transfer.hpp"
#include "../../../common/vivid_vulkan_sync.h"
#include "vivid_vulkan_dmabuf.h"

#include <drm/drm_fourcc.h>

#include <algorithm>
#include <cstring>
#include <mutex>
#if defined(VIVID_REPEATED_VULKAN_INSTANCES) && defined(__GLIBC__)
#include <cstddef>
#include <dlfcn.h>
#include <link.h>
#include <memory>
#include <set>
#endif

namespace vivid::vulkan
{
namespace
{

#if defined(VIVID_REPEATED_VULKAN_INSTANCES) && defined(__GLIBC__)
// Repeatedly unloading a driver can leave holes in glibc's fixed static
// thread-local storage area. Once it fills up, the Vulkan loader can no
// longer load that driver. Only consider modules that both provide TLS and
// use the static model. The driver itself can reference another module's
// TLS without providing any of its own.
using ModulePaths = std::set<std::string>;

int collect_static_tls(dl_phdr_info* info, size_t size, void* data)
{
    if (size < offsetof(dl_phdr_info, dlpi_tls_modid) + sizeof(info->dlpi_tls_modid) ||
        !info->dlpi_tls_modid || !info->dlpi_name[0])
        return 0;
    for (ElfW(Half) i = 0; i < info->dlpi_phnum; ++i) {
        const auto& header = info->dlpi_phdr[i];
        if (header.p_type != PT_DYNAMIC)
            continue;
        const auto* entries = reinterpret_cast<const ElfW(Dyn)*>(info->dlpi_addr + header.p_vaddr);
        const auto count = header.p_memsz / sizeof(*entries);
        for (size_t j = 0; j < count && entries[j].d_tag != DT_NULL; ++j) {
            if (entries[j].d_tag == DT_FLAGS && (entries[j].d_un.d_val & DF_STATIC_TLS)) {
                static_cast<ModulePaths*>(data)->emplace(info->dlpi_name);
                return 0;
            }
        }
    }
    return 0;
}

ModulePaths static_tls_modules()
{
    ModulePaths modules;
    dl_iterate_phdr(collect_static_tls, &modules);
    return modules;
}

struct ReleaseModule {
    void operator()(void* handle) const { dlclose(handle); }
};

auto retain_driver_tls(const ModulePaths& before)
{
    std::vector<std::unique_ptr<void, ReleaseModule>> retained;
    // Acquire references outside the module walk. Never load a library that
    // has gone away, and let the Vulkan instance close unused GPU devices.
    for (const auto& path : static_tls_modules()) {
        if (before.contains(path))
            continue;
        if (auto* handle = dlopen(path.c_str(), RTLD_NOLOAD | RTLD_LAZY | RTLD_LOCAL))
            retained.emplace_back(handle);
        else
            g_debug("VividVulkan: cannot retain TLS module %s", path.c_str());
    }
    return retained;
}
#endif

bool create_instance(VkInstance& instance, const char* app_name)
{
    VkApplicationInfo app {
        .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
        .pApplicationName = app_name,
        .applicationVersion = VK_MAKE_VERSION(1, 0, 0),
        .pEngineName = "VividProducer",
        .engineVersion = VK_MAKE_VERSION(1, 0, 0),
        .apiVersion = VK_API_VERSION_1_1,
    };
    VkInstanceCreateInfo info {
        .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
        .pApplicationInfo = &app,
    };

    // Serialize loader initialization across independent output routes.
    static std::mutex mutex;
    std::lock_guard lock(mutex);
#if defined(VIVID_REPEATED_VULKAN_INSTANCES) && defined(__GLIBC__)
    // Only the daemon repeatedly creates short-lived transfer instances.
    // Defer this work until the first transition or screenshot, and bound
    // it to the dependencies introduced during the first successful load.
    static const auto before = static_tls_modules();
#endif
    const auto status = vkCreateInstance(&info, nullptr, &instance);
    if (status != VK_SUCCESS)
        g_warning("%s: vkCreateInstance failed (%d)", app_name, status);
#if defined(VIVID_REPEATED_VULKAN_INSTANCES) && defined(__GLIBC__)
    else {
        static const auto retained = retain_driver_tls(before);
    }
#endif
    return status == VK_SUCCESS;
}

VkPhysicalDevice find_device(VkInstance instance, const VividGpuDevice& device)
{
    uint32_t count = 0;
    if (vkEnumeratePhysicalDevices(instance, &count, nullptr) != VK_SUCCESS || !count)
        return VK_NULL_HANDLE;
    std::vector<VkPhysicalDevice> devices(count);
    if (vkEnumeratePhysicalDevices(instance, &count, devices.data()) != VK_SUCCESS)
        return VK_NULL_HANDLE;

    for (uint32_t i = 0; i < count; ++i) {
        VkPhysicalDeviceIDProperties id { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES };
        VkPhysicalDeviceProperties2 props {
            .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,
            .pNext = &id,
        };
        vkGetPhysicalDeviceProperties2(devices[i], &props);
        if (memcmp(id.deviceUUID, device.uuid, sizeof(device.uuid)) == 0 &&
            memcmp(id.driverUUID, device.driver_uuid, sizeof(device.driver_uuid)) == 0)
            return devices[i];
    }
    return VK_NULL_HANDLE;
}

std::optional<uint32_t> graphics_queue_family(VkPhysicalDevice gpu)
{
    uint32_t count = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(gpu, &count, nullptr);
    std::vector<VkQueueFamilyProperties> queues(count);
    vkGetPhysicalDeviceQueueFamilyProperties(gpu, &count, queues.data());
    for (uint32_t i = 0; i < count; ++i) {
        if (queues[i].queueFlags & VK_QUEUE_GRAPHICS_BIT)
            return i;
    }
    return std::nullopt;
}

} // namespace

VkResult begin_transfer(VkCommandBuffer command)
{
    // Video and web both use RESET_COMMAND_BUFFER pools and finish the
    // previous submission before reuse. Begin implicitly resets the buffer.
    const VkCommandBufferBeginInfo begin {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
    };
    return vkBeginCommandBuffer(command, &begin);
}

VkImageMemoryBarrier ExportTransfer::acquire() const
{
    return {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .oldLayout = initialized ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_UNDEFINED,
        .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .srcQueueFamilyIndex = initialized ? VK_QUEUE_FAMILY_EXTERNAL : VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = initialized ? queue_family : VK_QUEUE_FAMILY_IGNORED,
        .image = image,
        .subresourceRange = kColorRange,
    };
}

VkImageMemoryBarrier ExportTransfer::release() const
{
    return {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .newLayout = VK_IMAGE_LAYOUT_GENERAL,
        .srcQueueFamilyIndex = queue_family,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_EXTERNAL,
        .image = image,
        .subresourceRange = kColorRange,
    };
}

VkFormat fourcc_to_vk_format(uint32_t fourcc)
{
    switch (fourcc) {
    case DRM_FORMAT_ARGB8888:
        return VK_FORMAT_B8G8R8A8_UNORM;
    case DRM_FORMAT_ABGR8888:
        return VK_FORMAT_R8G8B8A8_UNORM;
    default:
        return VK_FORMAT_UNDEFINED;
    }
}

bool TransferCaps::probe(VkInstance& instance, const char* app_name, const VividGpuDevice& device)
{
    if (gpu)
        return !exports.empty();
    if (!instance && !create_instance(instance, app_name))
        return false;

    const auto selected = find_device(instance, device);
    if (!selected) {
        g_warning("%s: Vulkan device and driver for %s not found", app_name, device.selector);
        return false;
    }
    const auto family = graphics_queue_family(selected);
    if (!family) {
        g_warning("%s: no graphics queue on %s", app_name, device.name);
        return false;
    }

    uint32_t count = 0;
    if (vkEnumerateDeviceExtensionProperties(selected, nullptr, &count, nullptr) != VK_SUCCESS)
        return false;
    std::vector<VkExtensionProperties> available(count);
    if (vkEnumerateDeviceExtensionProperties(selected, nullptr, &count, available.data()) != VK_SUCCESS)
        return false;
    const auto has = [&](const char* extension) {
        return std::any_of(available.begin(), available.end(), [extension](const auto& property) {
            return strcmp(property.extensionName, extension) == 0;
        });
    };
    extensions = { VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME,
                   VK_EXT_EXTERNAL_MEMORY_DMA_BUF_EXTENSION_NAME };
    for (const char* extension : extensions) {
        if (!has(extension)) {
            g_warning("%s: %s is missing %s", app_name, device.name, extension);
            return false;
        }
    }

    gpu = selected;
    queue_family = *family;
    name = device.name;
    discrete = device.is_discrete;
    vkGetPhysicalDeviceMemoryProperties(gpu, &memory);

    // External memory and dedicated allocation are core in Vulkan 1.1.
    // Explicit DRM layouts additionally depend on the image format list.
    modifiers = has(VK_EXT_IMAGE_DRM_FORMAT_MODIFIER_EXTENSION_NAME) &&
        has(VK_KHR_IMAGE_FORMAT_LIST_EXTENSION_NAME);
    if (modifiers) {
        extensions.push_back(VK_KHR_IMAGE_FORMAT_LIST_EXTENSION_NAME);
        extensions.push_back(VK_EXT_IMAGE_DRM_FORMAT_MODIFIER_EXTENSION_NAME);
        foreign_queue = has(VK_EXT_QUEUE_FAMILY_FOREIGN_EXTENSION_NAME);
    }
    if (has(VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME)) {
        sync_fd = vivid_vk_semaphore_features(gpu, vkGetPhysicalDeviceExternalSemaphoreProperties) &
                  VK_EXTERNAL_SEMAPHORE_FEATURE_EXPORTABLE_BIT;
        timeline_fd = sync_fd && has(VK_KHR_TIMELINE_SEMAPHORE_EXTENSION_NAME);
    }
    fence_fd = has(VK_KHR_EXTERNAL_FENCE_FD_EXTENSION_NAME) &&
        vivid_vk_can_export_fence(gpu, vkGetPhysicalDeviceExternalFenceProperties);

    constexpr VkFormatFeatureFlags required = VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
    for (uint32_t fourcc : { DRM_FORMAT_ABGR8888, DRM_FORMAT_ARGB8888 }) {
        const auto format = fourcc_to_vk_format(fourcc);
        VkFormatProperties properties {};
        if (modifiers) {
            guint32 n;
            g_autofree VkDrmFormatModifierPropertiesEXT* entries =
                vivid_vulkan_format_modifiers(gpu, format, &n, &properties);
            for (guint32 i = 0; i < n; ++i) {
                const auto& entry = entries[i];
                const auto modifier = entry.drmFormatModifier;
                const auto planes = entry.drmFormatModifierPlaneCount;
                const auto features = entry.drmFormatModifierTilingFeatures;
                // Imported VA/CEF sources and the export ring can support
                // different modifiers. Preserve source-only entries as well.
                if (planes == 1 && (features & VK_FORMAT_FEATURE_TRANSFER_SRC_BIT))
                    imports.push_back({ format, modifier, features });
                if (modifier == DRM_FORMAT_MOD_LINEAR || modifier == DRM_FORMAT_MOD_INVALID ||
                    !planes || planes > kMaxPlanes || (features & required) != required)
                    continue;
                if (vivid_vulkan_dmabuf_export_supported(gpu, format, modifier, kExportImageUsage))
                    exports.push_back({ fourcc, modifier, planes, features });
            }
        } else {
            vkGetPhysicalDeviceFormatProperties(gpu, format, &properties);
        }
        if ((properties.linearTilingFeatures & required) == required &&
            vivid_vulkan_dmabuf_export_supported(gpu, format, DRM_FORMAT_MOD_LINEAR, kExportImageUsage))
            exports.push_back({ fourcc, DRM_FORMAT_MOD_LINEAR, 1, properties.linearTilingFeatures });
    }

    g_message("%s: probed Vulkan export caps gpu=%s selector=%s caps=%zu",
              app_name, device.name, device.selector, exports.size());
    return !exports.empty();
}

VkFormatFeatureFlags TransferCaps::export_features(uint32_t fourcc, uint64_t modifier,
                                                  uint32_t planes) const
{
    for (const auto& cap : exports) {
        if (cap.fourcc == fourcc && cap.modifier == modifier && cap.plane_count == planes)
            return cap.features;
    }
    return 0;
}

VkFormatFeatureFlags TransferCaps::import_features(VkFormat format, uint64_t modifier,
                                                   uint32_t width, uint32_t height)
{
    for (auto& entry : imports) {
        if (entry.format != format || entry.modifier != modifier)
            continue;
        // A modifier's feature mask alone cannot guarantee DMA-BUF import.
        // Cache the exact transfer limits without retaining any source fd.
        if (!entry.limit.width &&
            !vivid_vulkan_dmabuf_import_limits(gpu, format, modifier, &entry.limit))
            return 0;
        return width <= entry.limit.width && height <= entry.limit.height ? entry.features : 0;
    }
    return 0;
}

std::optional<uint32_t> TransferCaps::memory_type(uint32_t bits, VkMemoryPropertyFlags required,
                                                  VkMemoryPropertyFlags forbidden) const
{
    for (uint32_t i = 0; i < memory.memoryTypeCount; ++i) {
        const auto flags = memory.memoryTypes[i].propertyFlags;
        if ((bits & (1u << i)) && (flags & required) == required && !(flags & forbidden))
            return i;
    }
    return std::nullopt;
}

} // namespace vivid::vulkan
