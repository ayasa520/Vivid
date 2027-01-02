/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Protocol optimization changes in this file are derived from waywallen.
 * Source: local reference tree waywallen/ and upstream https://github.com/waywallen/waywallen.
 * Copyright owner for the waywallen-derived protocol optimization code:
 * https://github.com/hypengw <hypengwip@gmail.com>.
 */

#include "vivid_gpu_devices.h"
#include "vivid_vulkan_dmabuf.h"

#include <drm/drm_fourcc.h>
#include <xf86drm.h>

#include <string.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>

#ifndef DRM_FORMAT_MOD_INVALID
#define DRM_FORMAT_MOD_INVALID ((1ULL << 56) - 1)
#endif

static gboolean
render_device_value_is_auto(const gchar* value)
{
    return !value || !*value || g_ascii_strcasecmp(value, "auto") == 0;
}

static gboolean
bracket_text_looks_like_pci_id(const gchar* start, const gchar* end)
{
    if (!start || !end || end <= start)
        return FALSE;

    gboolean saw_colon = FALSE;
    for (const gchar* p = start; p < end; p++) {
        if (*p == ':') {
            saw_colon = TRUE;
            continue;
        }
        if (!g_ascii_isxdigit(*p))
            return FALSE;
    }
    return saw_colon;
}

static void
fill_lspci_name_for_pci_address(const gchar* pci_address,
                                gchar*       out_name,
                                gsize        out_size)
{
    if (!pci_address || !*pci_address || out_size == 0)
        return;

    gchar* argv[] = {
        (gchar*)"lspci",
        (gchar*)"-nn",
        (gchar*)"-s",
        (gchar*)pci_address,
        NULL,
    };
    g_autofree gchar* stdout_text = NULL;
    g_autofree gchar* stderr_text = NULL;
    gint exit_status = 0;
    GError* error = NULL;
    if (!g_spawn_sync(NULL,
                      argv,
                      NULL,
                      G_SPAWN_SEARCH_PATH,
                      NULL,
                      NULL,
                      &stdout_text,
                      &stderr_text,
                      &exit_status,
                      &error)) {
        g_debug("VividGpuDevices: lspci lookup failed for pci=%s: %s",
                pci_address,
                error ? error->message : "unknown error");
        g_clear_error(&error);
        return;
    }
    if (exit_status != 0 || !stdout_text || !*stdout_text) {
        g_debug("VividGpuDevices: lspci lookup returned no GPU name for pci=%s stderr=%s",
                pci_address,
                stderr_text && *stderr_text ? stderr_text : "(none)");
        return;
    }

    /*
     * Match the user-facing format from the WebUI discovery command:
     *
     *   /dev/dri/renderD128 : NVIDIA Corporation AD107M [GeForce ...]
     *
     * lspci includes both the PCI class ("[0300]") and the vendor/device ID
     * ("[10de:28e0]"). Keep the descriptive middle section, including product
     * brackets such as "[GeForce ...]", but trim the trailing numeric PCI ID.
     */
    gchar** lines = g_strsplit(stdout_text, "\n", 0);
    for (guint i = 0; lines && lines[i]; i++) {
        if (!strstr(lines[i], "[03"))
            continue;

        gchar* class_end = strstr(lines[i], "]:");
        if (!class_end)
            continue;

        g_autofree gchar* name = g_strdup(class_end + 2);
        g_strstrip(name);
        gchar* last_open = strrchr(name, '[');
        gchar* last_close = strrchr(name, ']');
        if (last_open && last_close && last_close > last_open &&
            bracket_text_looks_like_pci_id(last_open + 1, last_close)) {
            *last_open = '\0';
            g_strstrip(name);
        }

        if (*name) {
            g_strlcpy(out_name, name, out_size);
            break;
        }
    }
    g_strfreev(lines);
}

static gboolean
match_render_node(const gchar* path,
                  const VkPhysicalDeviceDrmPropertiesEXT* drm,
                  VividGpuDevice* device)
{
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISCHR(st.st_mode))
        return FALSE;

    const guint node_major = major(st.st_rdev);
    const guint node_minor = minor(st.st_rdev);
    if (drm->hasRender &&
        (node_major != drm->renderMajor || node_minor != drm->renderMinor))
        return FALSE;

    /* Without DRM properties, require the full PCI address, including the
     * domain and function. Without PCI properties, keep the sysfs identity. */
    if (!drm->hasRender || !device->pci_address[0]) {
        g_autofree gchar* sysfs =
            g_strdup_printf("/sys/dev/char/%u:%u/device", node_major, node_minor);
        g_autofree gchar* link = g_file_read_link(sysfs, NULL);
        g_autofree gchar* bus_id = link ? g_path_get_basename(link) : NULL;
        if (!drm->hasRender && g_strcmp0(bus_id, device->pci_address) != 0)
            return FALSE;
        if (!device->pci_address[0] && bus_id)
            g_strlcpy(device->pci_address, bus_id, sizeof(device->pci_address));
    }

    device->drm_render_major = node_major;
    device->drm_render_minor = node_minor;
    g_strlcpy(device->render_node, path, sizeof(device->render_node));
    return TRUE;
}

static void
find_render_node(const VkPhysicalDeviceDrmPropertiesEXT*         drm,
                 const VkPhysicalDevicePCIBusInfoPropertiesEXT* pci,
                 VividGpuDevice*                                device)
{
    if (!drm->hasRender && !pci)
        return;

    if (pci)
        g_snprintf(device->pci_address, sizeof(device->pci_address), "%04x:%02x:%02x.%x",
                   pci->pciDomain, pci->pciBus, pci->pciDevice, pci->pciFunction);

    /* The kernel names render nodes by minor number. Only scan the directory
     * for PCI-only drivers or a container with remapped device names. */
    gchar path[VIVID_GPU_DEVICE_RENDER_NODE_MAX];
    if (drm->hasRender) {
        g_snprintf(path, sizeof(path), DRM_DIR_NAME "/" DRM_RENDER_MINOR_NAME "%" G_GINT64_FORMAT,
                   (gint64)drm->renderMinor);
        if (match_render_node(path, drm, device))
            return;
    }

    g_autoptr(GDir) dir = g_dir_open(DRM_DIR_NAME, 0, NULL);
    const gchar* entry;
    while (dir && (entry = g_dir_read_name(dir))) {
        if (!g_str_has_prefix(entry, DRM_RENDER_MINOR_NAME))
            continue;
        g_snprintf(path, sizeof(path), DRM_DIR_NAME "/%s", entry);
        if (match_render_node(path, drm, device))
            return;
    }
}

static gint
compare_gpu_devices_by_selector(gconstpointer left, gconstpointer right)
{
    const VividGpuDevice* lhs = left;
    const VividGpuDevice* rhs = right;
    return g_strcmp0(lhs->selector, rhs->selector);
}

typedef struct {
    gboolean driver_properties;
    gboolean drm_properties;
    gboolean pci_bus_info;
    gboolean external_memory_fd;
    gboolean dma_buf;
    gboolean modifiers;
} DeviceExtensions;

static DeviceExtensions
query_device_extensions(VkPhysicalDevice gpu)
{
    DeviceExtensions support = {0};
    gboolean image_format_list = FALSE;
    uint32_t count = 0;
    if (vkEnumerateDeviceExtensionProperties(gpu, NULL, &count, NULL) != VK_SUCCESS ||
        count == 0)
        return support;

    g_autofree VkExtensionProperties* extensions = g_new(VkExtensionProperties, count);
    if (vkEnumerateDeviceExtensionProperties(gpu, NULL, &count, extensions) != VK_SUCCESS)
        return support;

    for (uint32_t i = 0; i < count; i++) {
        const char* name = extensions[i].extensionName;
        if (g_str_equal(name, VK_KHR_DRIVER_PROPERTIES_EXTENSION_NAME))
            support.driver_properties = TRUE;
        else if (g_str_equal(name, VK_EXT_PHYSICAL_DEVICE_DRM_EXTENSION_NAME))
            support.drm_properties = TRUE;
        else if (g_str_equal(name, VK_EXT_PCI_BUS_INFO_EXTENSION_NAME))
            support.pci_bus_info = TRUE;
        else if (g_str_equal(name, VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME))
            support.external_memory_fd = TRUE;
        else if (g_str_equal(name, VK_EXT_EXTERNAL_MEMORY_DMA_BUF_EXTENSION_NAME))
            support.dma_buf = TRUE;
        else if (g_str_equal(name, VK_KHR_IMAGE_FORMAT_LIST_EXTENSION_NAME))
            image_format_list = TRUE;
        else if (g_str_equal(name, VK_EXT_IMAGE_DRM_FORMAT_MODIFIER_EXTENSION_NAME))
            support.modifiers = TRUE;
    }
    support.modifiers = support.modifiers && image_format_list;
    return support;
}

static gboolean
dmabuf_caps_contains(const VividGpuDmaBufFormatCap* caps,
                     guint32                         n_caps,
                     guint32                         fourcc,
                     guint64                         modifier,
                     guint32                         plane_count)
{
    for (guint32 i = 0; i < n_caps; i++) {
        if (caps[i].fourcc == fourcc &&
            caps[i].modifier == modifier &&
            caps[i].plane_count == plane_count) {
            return TRUE;
        }
    }
    return FALSE;
}

static void
dmabuf_caps_append(VividGpuDmaBufFormatCap* caps,
                   guint32*                  n_caps,
                   guint32                   fourcc,
                   guint64                   modifier,
                   guint32                   plane_count)
{
    if (!caps || !n_caps || *n_caps >= VIVID_GPU_DEVICE_DMABUF_CAPS_MAX ||
        plane_count == 0 ||
        dmabuf_caps_contains(caps, *n_caps, fourcc, modifier, plane_count)) {
        return;
    }

    caps[*n_caps].fourcc = fourcc;
    caps[*n_caps].modifier = modifier;
    caps[*n_caps].plane_count = plane_count;
    *n_caps += 1;
}

VkDrmFormatModifierPropertiesEXT*
vivid_vulkan_format_modifiers(VkPhysicalDevice    gpu,
                              VkFormat            format,
                              guint32*            count,
                              VkFormatProperties* properties)
{
    /* All required features fit the original DRM modifier query, which
     * also works on Vulkan 1.1/1.2 drivers without format_feature_flags2. */
    VkDrmFormatModifierPropertiesListEXT modifier_list = {
        .sType = VK_STRUCTURE_TYPE_DRM_FORMAT_MODIFIER_PROPERTIES_LIST_EXT,
    };
    VkFormatProperties2 format_properties = {
        .sType = VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_2,
        .pNext = &modifier_list,
    };
    vkGetPhysicalDeviceFormatProperties2(gpu, format, &format_properties);
    *properties = format_properties.formatProperties;
    *count = modifier_list.drmFormatModifierCount;
    if (!*count)
        return NULL;

    VkDrmFormatModifierPropertiesEXT* modifiers =
        g_new(VkDrmFormatModifierPropertiesEXT, *count);
    modifier_list.pDrmFormatModifierProperties = modifiers;
    vkGetPhysicalDeviceFormatProperties2(gpu, format, &format_properties);
    *count = modifier_list.drmFormatModifierCount;
    return modifiers;
}

static gboolean
query_dmabuf_image(VkPhysicalDevice             gpu,
                   VkFormat                     format,
                   guint64                      modifier,
                   VkImageTiling                tiling,
                   VkImageUsageFlags            usage,
                   VkExternalMemoryFeatureFlags required,
                   VkExtent3D*                  max_extent)
{
    VkPhysicalDeviceExternalImageFormatInfo external_info = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO,
        .handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT,
    };
    VkPhysicalDeviceImageDrmFormatModifierInfoEXT modifier_info = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_DRM_FORMAT_MODIFIER_INFO_EXT,
        .pNext = &external_info,
        .drmFormatModifier = modifier,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };
    const void* image_info_pnext = tiling == VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT
        ? (const void*)&modifier_info
        : (const void*)&external_info;
    VkPhysicalDeviceImageFormatInfo2 image_info = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2,
        .pNext = image_info_pnext,
        .format = format,
        .type = VK_IMAGE_TYPE_2D,
        .tiling = tiling,
        .usage = usage,
    };
    VkExternalImageFormatProperties external_properties = {
        .sType = VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES,
    };
    VkImageFormatProperties2 image_properties = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2,
        .pNext = &external_properties,
    };
    const VkResult result =
        vkGetPhysicalDeviceImageFormatProperties2(gpu, &image_info, &image_properties);
    const VkExternalMemoryProperties* external =
        &external_properties.externalMemoryProperties;
    if (result != VK_SUCCESS ||
        (external->externalMemoryFeatures & required) != required ||
        !(external->compatibleHandleTypes & VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT)) {
        g_debug("VividGpuDevices: unsupported DMA-BUF format=%u usage=0x%x tiling=%u "
                "modifier=0x%016" G_GINT64_MODIFIER "x result=%d features=0x%x required=0x%x",
                format, usage, tiling, modifier, (int)result,
                external->externalMemoryFeatures, required);
        return FALSE;
    }
    if (max_extent)
        *max_extent = image_properties.imageFormatProperties.maxExtent;
    return TRUE;
}

gboolean
vivid_vulkan_dmabuf_export_supported(VkPhysicalDevice  gpu,
                                     VkFormat          format,
                                     guint64           modifier,
                                     VkImageUsageFlags usage)
{
    const VkImageTiling tiling = modifier == DRM_FORMAT_MOD_LINEAR
        ? VK_IMAGE_TILING_LINEAR
        : VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT;
    return query_dmabuf_image(gpu, format, modifier, tiling, usage,
                              VK_EXTERNAL_MEMORY_FEATURE_EXPORTABLE_BIT, NULL);
}

gboolean
vivid_vulkan_dmabuf_import_limits(VkPhysicalDevice gpu,
                                  VkFormat         format,
                                  guint64          modifier,
                                  VkExtent3D*      max_extent)
{
    /* The importer supplies explicit plane layouts even for a linear modifier. */
    return query_dmabuf_image(gpu, format, modifier, VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT,
                              VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                              VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT, max_extent);
}

static void
append_scene_format(VkPhysicalDevice gpu,
                    VividGpuDevice*  device,
                    gboolean         has_modifiers,
                    guint32          fourcc,
                    VkFormat         format,
                    gboolean         needs_blit)
{
    VkFormatFeatureFlags required = VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
    VkFormatProperties properties = {0};
    guint32 count = 0;
    g_autofree VkDrmFormatModifierPropertiesEXT* modifiers = NULL;
    if (has_modifiers)
        modifiers = vivid_vulkan_format_modifiers(gpu, format, &count, &properties);
    else if (needs_blit)
        vkGetPhysicalDeviceFormatProperties(gpu, format, &properties);
    if (needs_blit)
        required |= VK_FORMAT_FEATURE_BLIT_DST_BIT;
    if ((!needs_blit || (properties.linearTilingFeatures & required) == required) &&
        vivid_vulkan_dmabuf_export_supported(gpu, format, DRM_FORMAT_MOD_LINEAR,
                                             VK_IMAGE_USAGE_TRANSFER_DST_BIT)) {
        dmabuf_caps_append(device->scene_dmabuf_caps, &device->scene_dmabuf_n_caps,
                           fourcc, DRM_FORMAT_MOD_LINEAR, 1);
    }

    for (guint32 i = 0; i < count; i++) {
        const VkDrmFormatModifierPropertiesEXT* entry = &modifiers[i];
        const guint64 modifier = entry->drmFormatModifier;
        if (modifier == DRM_FORMAT_MOD_LINEAR || modifier == DRM_FORMAT_MOD_INVALID ||
            entry->drmFormatModifierPlaneCount != 1 ||
            (entry->drmFormatModifierTilingFeatures & required) != required)
            continue;
        if (vivid_vulkan_dmabuf_export_supported(gpu, format, modifier,
                                                 VK_IMAGE_USAGE_TRANSFER_DST_BIT)) {
            dmabuf_caps_append(device->scene_dmabuf_caps, &device->scene_dmabuf_n_caps,
                               fourcc, modifier, 1);
        }
    }
}

typedef struct {
    VkPhysicalDevice gpu;
    DeviceExtensions extensions;
} SceneCapsProbe;

static void
probe_scene_caps(SceneCapsProbe* probe, VividGpuDevice* device)
{
    VkPhysicalDevice gpu = probe->gpu;
    if (!gpu)
        return;
    probe->gpu = VK_NULL_HANDLE;
    const DeviceExtensions* extensions = &probe->extensions;
    if (!extensions->external_memory_fd || !extensions->dma_buf)
        return;

    /* Preserve native RGBA first. BGRA requires a format-converting blit
     * from the scene's optimal-tiled RGBA target, even at the same size. */
    append_scene_format(gpu, device, extensions->modifiers, DRM_FORMAT_ABGR8888,
                        VK_FORMAT_R8G8B8A8_UNORM, FALSE);
    VkFormatProperties source;
    vkGetPhysicalDeviceFormatProperties(gpu, VK_FORMAT_R8G8B8A8_UNORM, &source);
    if (source.optimalTilingFeatures & VK_FORMAT_FEATURE_BLIT_SRC_BIT)
        append_scene_format(gpu, device, extensions->modifiers, DRM_FORMAT_ARGB8888,
                            VK_FORMAT_B8G8R8A8_UNORM, TRUE);
}

gboolean
vivid_gpu_device_has_scene_modifiers(const VividGpuDevice* device)
{
    for (guint32 i = 0; i < device->scene_dmabuf_n_caps; i++) {
        if (device->scene_dmabuf_caps[i].modifier != DRM_FORMAT_MOD_LINEAR)
            return TRUE;
    }
    return FALSE;
}

gboolean
vivid_gpu_device_supports_scene_dmabuf(const VividGpuDevice* device,
                                       guint32               fourcc,
                                       guint64               modifier)
{
    return dmabuf_caps_contains(device->scene_dmabuf_caps, device->scene_dmabuf_n_caps,
                                fourcc, modifier, 1);
}

static gboolean
uuid_is_zero(const guint8* uuid)
{
    static const guint8 zeros[VIVID_GPU_DEVICE_UUID_BYTES] = {0};
    return memcmp(uuid, zeros, VIVID_GPU_DEVICE_UUID_BYTES) == 0;
}

gchar*
vivid_gpu_uuid_selector(const guint8 uuid[VIVID_GPU_DEVICE_UUID_BYTES])
{
    if (uuid_is_zero(uuid))
        return NULL;

    GString* selector = g_string_new("uuid:");
    for (guint i = 0; i < VIVID_GPU_DEVICE_UUID_BYTES; i++)
        g_string_append_printf(selector, "%02x", uuid[i]);
    return g_string_free(selector, FALSE);
}

static gboolean
gpu_matches_selector(const VividGpuDevice* gpu, const gchar* selector)
{
    if (g_str_equal(gpu->selector, selector))
        return TRUE;
    /* A persisted UUID remains valid when a DRM node subsequently becomes
     * visible. Keep the verified node as the preferred display label. */
    if (!g_str_has_prefix(selector, "uuid:"))
        return FALSE;
    g_autofree gchar* identity = vivid_gpu_uuid_selector(gpu->uuid);
    return g_strcmp0(identity, selector) == 0;
}

static gboolean
uuid_equal(const guint8* left, const guint8* right)
{
    return memcmp(left, right, VIVID_GPU_DEVICE_UUID_BYTES) == 0;
}

static gboolean
gpu_devices_share_driver(const VividGpuDevice* left,
                         const VividGpuDevice* right)
{
    return !uuid_is_zero(left->uuid) &&
        uuid_equal(left->uuid, right->uuid) &&
        uuid_equal(left->driver_uuid, right->driver_uuid);
}

/*
 * Prefer the ICD that actually owns DMA-BUF export and the vendor decoder
 * (NVDEC / VA). NVK is a second NVIDIA ICD for the same render node and
 * must not win over the proprietary driver.
 */
static int
gpu_driver_rank(guint32 driver_id)
{
    switch (driver_id) {
    case VK_DRIVER_ID_NVIDIA_PROPRIETARY:
    case VK_DRIVER_ID_INTEL_OPEN_SOURCE_MESA:
    case VK_DRIVER_ID_MESA_RADV:
        return 3;
#ifdef VK_DRIVER_ID_MESA_NVK
    case VK_DRIVER_ID_MESA_NVK:
        return 1;
#endif
    default:
        return 2;
    }
}

static gint
gpu_devices_find_duplicate(const VividGpuDeviceList* list,
                           const VividGpuDevice*     device)
{
    gint uuid_match = -1;
    gint node_match = -1;

    for (guint i = 0; i < list->n_devices; i++) {
        const VividGpuDevice* existing = &list->devices[i];
        if (!uuid_is_zero(device->uuid) && uuid_equal(existing->uuid, device->uuid))
            uuid_match = (gint)i;
        if (device->render_node[0] &&
            g_strcmp0(existing->render_node, device->render_node) == 0) {
            node_match = (gint)i;
        }
    }

    /*
     * deviceUUID is the Vulkan physical-device identity. Use it first so a
     * loader that lists one ICD twice (same UUID, same driver) collapses
     * even if render-node lookup somehow diverged.
     */
    if (uuid_match >= 0)
        return uuid_match;
    return node_match;
}

static void
gpu_device_merge_caps(VividGpuDevice* dest, const VividGpuDevice* src)
{
    for (guint32 i = 0; i < src->scene_dmabuf_n_caps; i++) {
        dmabuf_caps_append(dest->scene_dmabuf_caps,
                           &dest->scene_dmabuf_n_caps,
                           src->scene_dmabuf_caps[i].fourcc,
                           src->scene_dmabuf_caps[i].modifier,
                           src->scene_dmabuf_caps[i].plane_count);
    }
}

static gboolean
gpu_device_should_replace(const VividGpuDevice* existing,
                          const VividGpuDevice* candidate)
{
    const int existing_rank = gpu_driver_rank(existing->vulkan_driver_id);
    const int candidate_rank = gpu_driver_rank(candidate->vulkan_driver_id);
    if (candidate_rank != existing_rank)
        return candidate_rank > existing_rank;

    return candidate->scene_dmabuf_n_caps > existing->scene_dmabuf_n_caps;
}

static void
gpu_devices_add(VividGpuDeviceList* list, SceneCapsProbe* pending,
                VividGpuDevice* device, SceneCapsProbe probe)
{
    g_return_if_fail(list != NULL);
    g_return_if_fail(device != NULL);

    const gint existing_index = gpu_devices_find_duplicate(list, device);
    if (existing_index >= 0) {
        VividGpuDevice* existing = &list->devices[existing_index];
        /* Competing ICDs use the number of exportable formats as a tie-breaker.
         * Resolve both now, even for an identity-only caller, so every process
         * chooses the same driver. A duplicate has no outstanding probe. */
        probe_scene_caps(&pending[existing_index], existing);
        probe_scene_caps(&probe, device);
        if (gpu_devices_share_driver(existing, device)) {
            gpu_device_merge_caps(existing, device);
        } else if (gpu_device_should_replace(existing, device)) {
            /*
             * One DRM render node can be exposed by multiple Vulkan ICDs.
             * Capabilities belong to the selected ICD and must not be unioned:
             * advertising a modifier reported only by the discarded ICD would
             * make the renderer negotiate an image contract it cannot create.
             */
            *existing = *device;
        }
        return;
    }

    if (list->n_devices >= VIVID_GPU_DEVICES_MAX) {
        g_warning("VividGpuDevices: ignoring extra GPU '%s' node=%s; list is full",
                  device->name,
                  device->render_node);
        return;
    }

    pending[list->n_devices] = probe;
    list->devices[list->n_devices++] = *device;
}

static void
log_gpu_device(guint index, const VividGpuDevice* device)
{
    g_message("VividGpuDevices: device[%u] selector=%s pci=%s name=%s "
              "vendor=%s (0x%04x) discrete=%s",
              index,
              device->selector,
              device->pci_address[0] ? device->pci_address : "(unknown)",
              device->name,
              vivid_gpu_vendor_name(device->vendor_id),
              device->vendor_id,
              device->is_discrete ? "true" : "false");
    for (guint32 cap_index = 0; cap_index < device->scene_dmabuf_n_caps; cap_index++) {
        const VividGpuDmaBufFormatCap* cap = &device->scene_dmabuf_caps[cap_index];
        g_debug("VividGpuDevices: device[%u] dmabuf-cap[%u] fourcc=0x%08x "
                "modifier=0x%016" G_GINT64_MODIFIER "x planes=%u",
                index,
                cap_index,
                cap->fourcc,
                cap->modifier,
                cap->plane_count);
    }
}

struct VividGpuProbe {
    VkInstance instance;
};

void
vivid_gpu_probe_free(VividGpuProbe* probe)
{
    if (!probe)
        return;
    vkDestroyInstance(probe->instance, NULL);
    g_free(probe);
}

gboolean
vivid_gpu_devices_query_with_probe(VividGpuDeviceList* out_list,
                                   const gchar*        selector,
                                   VividGpuQuery       query,
                                   VividGpuProbe**     out_probe)
{
    g_return_val_if_fail(out_list != NULL, FALSE);

    if (out_probe)
        *out_probe = NULL;
    memset(out_list, 0, sizeof(*out_list));

    const VkApplicationInfo app_info = {
        .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
        .pApplicationName = "Vivid GPU enumeration",
        .applicationVersion = VK_MAKE_VERSION(1, 0, 0),
        .pEngineName = "VividProducer",
        .engineVersion = VK_MAKE_VERSION(1, 0, 0),
        /* 1.1 makes vkGetPhysicalDeviceProperties2 core. */
        .apiVersion = VK_API_VERSION_1_1,
    };
    const VkInstanceCreateInfo create_info = {
        .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
        .pApplicationInfo = &app_info,
    };

    VkInstance instance = VK_NULL_HANDLE;
    VkResult result = vkCreateInstance(&create_info, NULL, &instance);
    if (result != VK_SUCCESS) {
        g_warning("VividGpuDevices: failed to create Vulkan instance result=%d",
                  (int)result);
        return FALSE;
    }

    uint32_t count = 0;
    result = vkEnumeratePhysicalDevices(instance, &count, NULL);
    if (result != VK_SUCCESS || count == 0) {
        g_warning("VividGpuDevices: no Vulkan physical devices result=%d", (int)result);
        vkDestroyInstance(instance, NULL);
        return FALSE;
    }

    VkPhysicalDevice* gpus = g_new0(VkPhysicalDevice, count);
    result = vkEnumeratePhysicalDevices(instance, &count, gpus);
    if (result != VK_SUCCESS) {
        g_warning("VividGpuDevices: failed to enumerate Vulkan devices result=%d",
                  (int)result);
        g_free(gpus);
        vkDestroyInstance(instance, NULL);
        return FALSE;
    }

    const gboolean filter = !render_device_value_is_auto(selector);
    SceneCapsProbe pending[VIVID_GPU_DEVICES_MAX] = {0};
    for (uint32_t i = 0; i < count; i++) {
        VkPhysicalDeviceDriverProperties driver_props = {
            .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES,
        };
        VkPhysicalDeviceDrmPropertiesEXT drm_props = {
            .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRM_PROPERTIES_EXT,
        };
        VkPhysicalDevicePCIBusInfoPropertiesEXT pci = {
            .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PCI_BUS_INFO_PROPERTIES_EXT,
        };
        VkPhysicalDeviceIDProperties id_props = {
            .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES,
        };
        VkPhysicalDeviceProperties2 props2 = {
            .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,
            .pNext = &id_props,
        };

        const DeviceExtensions extensions = query_device_extensions(gpus[i]);
        if (extensions.driver_properties) {
            driver_props.pNext = id_props.pNext;
            id_props.pNext = &driver_props;
        }
        if (extensions.drm_properties) {
            drm_props.pNext = id_props.pNext;
            id_props.pNext = &drm_props;
        }

        if (extensions.pci_bus_info) {
            pci.pNext = id_props.pNext;
            id_props.pNext = &pci;
        }

        vkGetPhysicalDeviceProperties2(gpus[i], &props2);

        /*
         * Software rasterizers (llvmpipe) cannot back the DMA-BUF producer path
         * and would only confuse the device picker exposed to the user.
         */
        if (props2.properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU)
            continue;

        VividGpuDevice device = {0};
        g_strlcpy(device.name, props2.properties.deviceName, sizeof(device.name));
        device.vendor_id = props2.properties.vendorID;
        device.is_discrete =
            props2.properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU;
        device.vulkan_driver_id = (guint32)driver_props.driverID;
        memcpy(device.uuid, id_props.deviceUUID, VIVID_GPU_DEVICE_UUID_BYTES);
        memcpy(device.driver_uuid,
               id_props.driverUUID,
               VIVID_GPU_DEVICE_UUID_BYTES);

        find_render_node(&drm_props, extensions.pci_bus_info ? &pci : NULL, &device);
        /* A DRM path is optional for Vulkan external memory. An unverified
         * path must stay empty: guessing from the first visible render node
         * could bind an unrelated GPU in a container or multi-device system.
         * Require a stable UUID and the DMA-BUF transport capabilities when
         * a PCI/DRM mapping is unavailable. */
        if (device.render_node[0]) {
            g_strlcpy(device.selector, device.render_node, sizeof(device.selector));
        } else {
            g_autofree gchar* identity = vivid_gpu_uuid_selector(device.uuid);
            if (!identity || !extensions.external_memory_fd || !extensions.dma_buf) {
                g_debug("VividGpuDevices: skipping '%s' without DRM mapping or "
                        "UUID-addressable DMA-BUF support", device.name);
                continue;
            }
            g_strlcpy(device.selector, identity, sizeof(device.selector));
            g_debug("VividGpuDevices: no verified node for %s drm-properties=%d "
                    "has-render=%d pci-properties=%d",
                    identity, extensions.drm_properties, drm_props.hasRender, extensions.pci_bus_info);
        }

        if (filter && !gpu_matches_selector(&device, selector))
            continue;

        gpu_devices_add(out_list, pending, &device, (SceneCapsProbe){gpus[i], extensions});
    }

    if (query & VIVID_GPU_QUERY_SCENE_CAPS) {
        for (guint i = 0; i < out_list->n_devices; i++)
            probe_scene_caps(&pending[i], &out_list->devices[i]);
    }
    g_free(gpus);
    if (out_probe && out_list->n_devices != 0) {
        *out_probe = g_new(VividGpuProbe, 1);
        (*out_probe)->instance = instance;
    } else {
        vkDestroyInstance(instance, NULL);
    }

    qsort(out_list->devices,
          out_list->n_devices,
          sizeof(out_list->devices[0]),
          compare_gpu_devices_by_selector);

    if (out_list->n_devices == 0) {
        g_warning("VividGpuDevices: Vulkan reported devices but none is usable");
        return FALSE;
    }
    if (query & VIVID_GPU_QUERY_DISPLAY_NAMES) {
        for (guint i = 0; i < out_list->n_devices; i++) {
            VividGpuDevice* device = &out_list->devices[i];
            fill_lspci_name_for_pci_address(device->pci_address, device->name, sizeof(device->name));
            log_gpu_device(i, device);
        }
    }
    return TRUE;
}

gboolean
vivid_gpu_devices_query(VividGpuDeviceList* out_list,
                        const gchar*        selector,
                        VividGpuQuery       query)
{
    return vivid_gpu_devices_query_with_probe(out_list, selector, query, NULL);
}

gboolean
vivid_gpu_devices_enumerate(VividGpuDeviceList* out_list)
{
    return vivid_gpu_devices_query(out_list, NULL,
                                   VIVID_GPU_QUERY_DISPLAY_NAMES | VIVID_GPU_QUERY_SCENE_CAPS);
}

gboolean
vivid_gpu_devices_resolve(const VividGpuDeviceList* list,
                           const gchar*               render_device_value,
                           VividGpuDevice*           out_device)
{
    g_return_val_if_fail(out_device != NULL, FALSE);

    if (!list || list->n_devices == 0)
        return FALSE;

    if (!render_device_value_is_auto(render_device_value)) {
        for (guint i = 0; i < list->n_devices; i++) {
            if (gpu_matches_selector(&list->devices[i], render_device_value)) {
                *out_device = list->devices[i];
                return TRUE;
            }
        }
        g_warning("VividGpuDevices: configured render-device '%s' matches no "
                  "enumerated Vulkan render device; refusing to choose a "
                  "different GPU",
                  render_device_value);
        return FALSE;
    }

    for (guint i = 0; i < list->n_devices; i++) {
        if (list->devices[i].is_discrete) {
            *out_device = list->devices[i];
            return TRUE;
        }
    }

    *out_device = list->devices[0];
    return TRUE;
}

gboolean
vivid_gpu_device_runtime_equal(const VividGpuDevice* a, const VividGpuDevice* b)
{
    if (!uuid_equal(a->uuid, b->uuid) || !uuid_equal(a->driver_uuid, b->driver_uuid) ||
        a->vulkan_driver_id != b->vulkan_driver_id || a->vendor_id != b->vendor_id ||
        a->is_discrete != b->is_discrete ||
        a->drm_render_major != b->drm_render_major || a->drm_render_minor != b->drm_render_minor ||
        !g_str_equal(a->render_node, b->render_node) || !g_str_equal(a->pci_address, b->pci_address) ||
        a->scene_dmabuf_n_caps != b->scene_dmabuf_n_caps)
        return FALSE;

    /* Tuple order affects negotiation. Compare fields rather than struct padding. */
    for (guint i = 0; i < a->scene_dmabuf_n_caps; i++) {
        const VividGpuDmaBufFormatCap* lhs = &a->scene_dmabuf_caps[i];
        const VividGpuDmaBufFormatCap* rhs = &b->scene_dmabuf_caps[i];
        if (lhs->fourcc != rhs->fourcc || lhs->modifier != rhs->modifier ||
            lhs->plane_count != rhs->plane_count)
            return FALSE;
    }
    return TRUE;
}

const gchar*
vivid_gpu_vendor_name(guint32 vendor_id)
{
    switch (vendor_id) {
    case VIVID_GPU_VENDOR_ID_NVIDIA:
        return "nvidia";
    case VIVID_GPU_VENDOR_ID_INTEL:
        return "intel";
    case VIVID_GPU_VENDOR_ID_AMD:
        return "amd";
    default:
        return "unknown";
    }
}
