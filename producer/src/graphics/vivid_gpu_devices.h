/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * Single source of truth for GPU device selection across the producer stack.
 *
 * The configurable selector is a verified DRM path, a Vulkan UUID when
 * no node can be verified, or "auto". The identity used to pick the
 * exact Vulkan physical device includes the deviceUUID and driverUUID. Multiple
 * Vulkan drivers can expose the same render node. The decoder route (NVDEC vs VA) is
 * derived from the Vulkan vendorID instead of being a separate user-facing knob.
 * The core renderer, the scene backend and the video backend all resolve
 * devices through this module so they can never pick different cards for the
 * same configuration value.
 *
 * Plain C on purpose: the producer core is built with a C compiler while the
 * scene/video bridges are C++ CMake targets, and both compile this same file.
 */
/*
 * Protocol optimization changes in this file are derived from waywallen.
 * Source: local reference tree waywallen/ and upstream https://github.com/waywallen/waywallen.
 * Copyright owner for the waywallen-derived protocol optimization code:
 * https://github.com/hypengw <hypengwip@gmail.com>.
 */
#ifndef VIVID_GPU_DEVICES_H
#define VIVID_GPU_DEVICES_H

#include <glib.h>

G_BEGIN_DECLS

#define VIVID_GPU_DEVICE_UUID_BYTES 16u
#define VIVID_GPU_DEVICES_MAX 16u
#define VIVID_GPU_DEVICE_RENDER_NODE_MAX 64u
#define VIVID_GPU_DEVICE_NAME_MAX 256u
#define VIVID_GPU_DEVICE_PCI_ADDRESS_MAX 32u
#define VIVID_GPU_DEVICE_DMABUF_CAPS_MAX 64u

#define VIVID_GPU_VENDOR_ID_AMD 0x1002u
#define VIVID_GPU_VENDOR_ID_NVIDIA 0x10deu
#define VIVID_GPU_VENDOR_ID_INTEL 0x8086u

typedef struct
{
    guint32 fourcc;
    guint64 modifier;
    guint32 plane_count;
} VividGpuDmaBufFormatCap;

typedef struct
{
    /* DRM render node verified by device numbers or an exact PCI address. */
    gchar    render_node[VIVID_GPU_DEVICE_RENDER_NODE_MAX];
    /* Never pass a UUID selector to a DRM, GBM or decoder API as a path. */
    gchar    selector[VIVID_GPU_DEVICE_RENDER_NODE_MAX];
    gchar    name[VIVID_GPU_DEVICE_NAME_MAX];
    gchar    pci_address[VIVID_GPU_DEVICE_PCI_ADDRESS_MAX];
    guint32  vendor_id;
    guint32  drm_render_major;
    guint32  drm_render_minor;
    guint8   uuid[VIVID_GPU_DEVICE_UUID_BYTES];
    guint8   driver_uuid[VIVID_GPU_DEVICE_UUID_BYTES];
    gboolean is_discrete;
    /*
     * VkDriverId from VkPhysicalDeviceDriverProperties. 0 when the ICD did
     * not report one. Only used to prefer NVIDIA proprietary over NVK when
     * two drivers expose the same DRM render node. Not user-facing.
     */
    guint32  vulkan_driver_id;
    guint32  scene_dmabuf_n_caps;
    VividGpuDmaBufFormatCap scene_dmabuf_caps[VIVID_GPU_DEVICE_DMABUF_CAPS_MAX];
} VividGpuDevice;

typedef struct
{
    guint           n_devices;
    VividGpuDevice devices[VIVID_GPU_DEVICES_MAX];
} VividGpuDeviceList;

/*
 * Enumerate Vulkan physical devices. CPU/software implementations (llvmpipe)
 * are skipped. Loader/ICD duplicates that share a deviceUUID or DRM render
 * node are collapsed to one entry. Returns FALSE when Vulkan is unavailable
 * or no device remains.
 */
gboolean vivid_gpu_devices_enumerate(VividGpuDeviceList* out_list);

/*
 * Resolve a configured render-device value against an enumerated list.
 * NULL/""/"auto" picks the first discrete device, else the first device.
 * Any other value must match a selector. Unknown explicit values fail
 * instead of falling back to another GPU, preserving the same-card invariant.
 */
gboolean vivid_gpu_devices_resolve(const VividGpuDeviceList* list,
                                    const gchar*               render_device_value,
                                    VividGpuDevice*           out_device);

typedef enum {
    VIVID_GPU_QUERY_IDENTITY = 0,
    VIVID_GPU_QUERY_DISPLAY_NAMES = 1 << 0,
    VIVID_GPU_QUERY_SCENE_CAPS = 1 << 1,
} VividGpuQuery;

/* Caller owns the result. An all-zero UUID has no usable identity. */
gchar* vivid_gpu_uuid_selector(const guint8 uuid[VIVID_GPU_DEVICE_UUID_BYTES]);

/* NULL or "auto" includes all devices. Workers only need their assigned
 * selector, and only the scene backend consumes the scene export formats. */
gboolean vivid_gpu_devices_query(VividGpuDeviceList* out_list,
                                 const gchar*        selector,
                                 VividGpuQuery       query);

/* A scene worker can keep the Vulkan loader active between discovery and
 * backend initialization. The probe owns no logical device or image resources. */
typedef struct VividGpuProbe VividGpuProbe;
gboolean vivid_gpu_devices_query_with_probe(VividGpuDeviceList* out_list,
                                            const gchar*        selector,
                                            VividGpuQuery       query,
                                            VividGpuProbe**     out_probe);
void vivid_gpu_probe_free(VividGpuProbe* probe);

/* Display names do not affect the lifetime of renderer resources. */
gboolean vivid_gpu_device_runtime_equal(const VividGpuDevice* a, const VividGpuDevice* b);

gboolean vivid_gpu_device_has_scene_modifiers(const VividGpuDevice* device);
gboolean vivid_gpu_device_supports_scene_dmabuf(const VividGpuDevice* device,
                                                guint32               fourcc,
                                                guint64               modifier);

/* Stable lowercase vendor tag for protocol JSON: nvidia/intel/amd/unknown. */
const gchar* vivid_gpu_vendor_name(guint32 vendor_id);

G_END_DECLS

#endif
