/* SPDX-License-Identifier: GPL-2.0-only */
#include "vivid_wayland_direct.h"

#ifdef VIVID_HAVE_WAYLAND_DIRECT

#include "vivid_drm_sync.h"
#include "vivid_wayland_viewport.h"
#include "linux-dmabuf-v1-protocol.h"
#include "linux-drm-syncobj-v1-protocol.h"
#include "viewporter-protocol.h"
#ifdef VIVID_HAVE_COLOR_REPRESENTATION
#include "color-representation-v1-protocol.h"
#endif

#include <drm_fourcc.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <xf86drm.h>

/* The feedback table is native-endian, with four reserved bytes between
 * the DRM format and its modifier. Only indices from a matching device
 * tranche qualify. The global table alone includes other GPUs' formats. */
typedef struct {
    uint32_t fourcc, padding;
    uint64_t modifier;
} Format;

struct VividWaylandDirect {
    struct wl_display* display;
    struct wl_event_queue* queue;
    struct wl_compositor* compositor;
    struct wl_subcompositor* subcompositor;
    struct wp_viewporter* viewporter;
    struct zwp_linux_dmabuf_v1* dmabuf;
    struct wp_linux_drm_syncobj_manager_v1* sync;
#ifdef VIVID_HAVE_COLOR_REPRESENTATION
    struct wp_color_representation_manager_v1* color;
#endif
    bool straight_alpha;
    int fd;
    drmDevicePtr device;
    const Format* formats;
    size_t count;
    bool* supported;
    bool tranche_matches, complete;
};

typedef struct {
    struct zwp_linux_buffer_params_v1* params;
    struct wl_buffer* buffer;
    struct wp_linux_drm_syncobj_timeline_v1* acquire;
    uint32_t handle;
    uint64_t point;
} Slot;

struct VividWaylandPool {
    VividWaylandDirect* direct;
    int width, height;
    bool straight_alpha;
    uint32_t import_handle;
    size_t count;
    Slot slots[];
};

struct VividWaylandView {
    struct wl_surface* parent;
    struct wl_surface* surface;
    struct wl_subsurface* child;
    struct wp_viewport* viewport;
    VividWaylandViewport geometry;
    struct wp_linux_drm_syncobj_surface_v1* sync;
#ifdef VIVID_HAVE_COLOR_REPRESENTATION
    struct wp_color_representation_surface_v1* color;
#endif
    bool straight_alpha;
};

static drmDevicePtr
feedback_device(struct wl_array* bytes)
{
    /* Feedback may refer to the primary node even when Vulkan and EGL use
     * the render node. Compare the underlying DRM devices, not node numbers. */
    dev_t id;
    drmDevicePtr device = NULL;
    if (bytes->size != sizeof(id))
        return NULL;
    memcpy(&id, bytes->data, sizeof(id));
    return drmGetDeviceFromDevId(id, 0, &device) == 0 ? device : NULL;
}

static void
clear_table(VividWaylandDirect* direct)
{
    if (direct->formats)
        munmap((void*)direct->formats, direct->count * sizeof(Format));
    free(direct->supported);
    direct->formats = NULL;
    direct->supported = NULL;
    direct->count = 0;
}

static void
format_table(void* data, struct zwp_linux_dmabuf_feedback_v1* feedback, int fd, uint32_t size)
{
    (void)feedback;
    VividWaylandDirect* direct = data;
    struct stat st;
    clear_table(direct);
    if (size && size % sizeof(Format) == 0 && !fstat(fd, &st) && st.st_size >= size) {
        void* table = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
        if (table != MAP_FAILED) {
            direct->formats = table;
            direct->count = size / sizeof(Format);
            direct->supported = calloc(direct->count, sizeof(bool));
        }
    }
    close(fd);
}

static void
main_device(void* data, struct zwp_linux_dmabuf_feedback_v1* feedback, struct wl_array* bytes)
{
    (void)feedback;
    VividWaylandDirect* direct = data;
    if (direct->device)
        drmFreeDevice(&direct->device);
    direct->device = feedback_device(bytes);
}

static void
tranche_device(void* data, struct zwp_linux_dmabuf_feedback_v1* feedback, struct wl_array* bytes)
{
    (void)feedback;
    VividWaylandDirect* direct = data;
    drmDevicePtr device = feedback_device(bytes);
    direct->tranche_matches = device && direct->device && drmDevicesEqual(device, direct->device);
    if (device)
        drmFreeDevice(&device);
}

static void
tranche_formats(void* data, struct zwp_linux_dmabuf_feedback_v1* feedback, struct wl_array* indices)
{
    (void)feedback;
    VividWaylandDirect* direct = data;
    if (!direct->tranche_matches || !direct->supported || indices->size % sizeof(uint16_t))
        return;
    uint16_t* index;
    wl_array_for_each(index, indices) {
        if (*index < direct->count)
            direct->supported[*index] = true;
    }
}

static void
tranche_flags(void* data, struct zwp_linux_dmabuf_feedback_v1* feedback, uint32_t flags)
{
    (void)data;
    (void)feedback;
    (void)flags;
}

static void
tranche_done(void* data, struct zwp_linux_dmabuf_feedback_v1* feedback)
{
    (void)feedback;
    ((VividWaylandDirect*)data)->tranche_matches = false;
}

static void
feedback_done(void* data, struct zwp_linux_dmabuf_feedback_v1* feedback)
{
    (void)feedback;
    ((VividWaylandDirect*)data)->complete = true;
}

static const struct zwp_linux_dmabuf_feedback_v1_listener feedback_listener = {
    .format_table = format_table,
    .main_device = main_device,
    .tranche_target_device = tranche_device,
    .tranche_formats = tranche_formats,
    .tranche_flags = tranche_flags,
    .tranche_done = tranche_done,
    .done = feedback_done,
};

#ifdef VIVID_HAVE_COLOR_REPRESENTATION
static void
alpha_mode(void* data, struct wp_color_representation_manager_v1* manager, uint32_t mode)
{
    (void)manager;
    if (mode == WP_COLOR_REPRESENTATION_SURFACE_V1_ALPHA_MODE_STRAIGHT)
        ((VividWaylandDirect*)data)->straight_alpha = true;
}

static void
color_ranges(void* data, struct wp_color_representation_manager_v1* manager,
             uint32_t coefficients, uint32_t range)
{
    (void)data;
    (void)manager;
    (void)coefficients;
    (void)range;
}

static void
color_done(void* data, struct wp_color_representation_manager_v1* manager)
{
    (void)data;
    (void)manager;
}

static const struct wp_color_representation_manager_v1_listener color_listener = {
    .supported_alpha_mode = alpha_mode,
    .supported_coefficients_and_ranges = color_ranges,
    .done = color_done,
};
#endif

static void
registry_global(void* data, struct wl_registry* registry, uint32_t name,
                const char* interface, uint32_t version)
{
    VividWaylandDirect* direct = data;
    if (!strcmp(interface, wl_compositor_interface.name) && !direct->compositor) {
        uint32_t surface_version = WL_SURFACE_SET_BUFFER_TRANSFORM_SINCE_VERSION;
        direct->compositor = wl_registry_bind(registry, name, &wl_compositor_interface,
                                              version < surface_version ? version : surface_version);
    } else if (!strcmp(interface, wl_subcompositor_interface.name) && !direct->subcompositor) {
        direct->subcompositor = wl_registry_bind(registry, name, &wl_subcompositor_interface, 1);
    } else if (!strcmp(interface, wp_viewporter_interface.name) && !direct->viewporter) {
        direct->viewporter = wl_registry_bind(registry, name, &wp_viewporter_interface, 1);
    } else if (!strcmp(interface, zwp_linux_dmabuf_v1_interface.name) && !direct->dmabuf &&
               version >= ZWP_LINUX_DMABUF_V1_GET_DEFAULT_FEEDBACK_SINCE_VERSION) {
        direct->dmabuf = wl_registry_bind(registry, name, &zwp_linux_dmabuf_v1_interface,
                                          ZWP_LINUX_DMABUF_V1_GET_DEFAULT_FEEDBACK_SINCE_VERSION);
    } else if (!strcmp(interface, wp_linux_drm_syncobj_manager_v1_interface.name) && !direct->sync) {
        direct->sync = wl_registry_bind(registry, name, &wp_linux_drm_syncobj_manager_v1_interface, 1);
#ifdef VIVID_HAVE_COLOR_REPRESENTATION
    } else if (!strcmp(interface, wp_color_representation_manager_v1_interface.name) && !direct->color) {
        direct->color = wl_registry_bind(registry, name, &wp_color_representation_manager_v1_interface, 1);
        wp_color_representation_manager_v1_add_listener(direct->color, &color_listener, direct);
#endif
    }
}

static void
registry_remove(void* data, struct wl_registry* registry, uint32_t name)
{
    (void)data;
    (void)registry;
    (void)name;
}

static const struct wl_registry_listener registry_listener = {
    .global = registry_global,
    .global_remove = registry_remove,
};

const char*
vivid_wayland_direct_render_node(const VividWaylandDirect* direct)
{
    if (!direct || !direct->device || !(direct->device->available_nodes & (1 << DRM_NODE_RENDER)))
        return NULL;
    return direct->device->nodes[DRM_NODE_RENDER];
}

VividWaylandDirect*
vivid_wayland_direct_new(struct wl_display* display, const char* render_node)
{
    if (!display)
        return NULL;
    VividWaylandDirect* direct = calloc(1, sizeof(*direct));
    if (!direct)
        return NULL;
    direct->display = display;
    direct->fd = -1;

    /* A private queue prevents roundtrips during discovery and pool import
     * from dispatching unrelated GTK or layer-shell callbacks recursively.
     * There are no roundtrips on the frame path. */
    direct->queue = wl_display_create_queue(display);
    if (!direct->queue)
        goto failed;
    struct wl_display* wrapper = wl_proxy_create_wrapper(display);
    if (!wrapper)
        goto failed;
    wl_proxy_set_queue((struct wl_proxy*)wrapper, direct->queue);
    struct wl_registry* registry = wl_display_get_registry(wrapper);
    wl_proxy_wrapper_destroy(wrapper);
    if (!registry)
        goto failed;
    wl_registry_add_listener(registry, &registry_listener, direct);
    int rc = wl_display_roundtrip_queue(display, direct->queue);
    wl_registry_destroy(registry);
    if (rc < 0 || !direct->compositor || !direct->subcompositor || !direct->viewporter ||
        !direct->sync || !direct->dmabuf)
        goto failed;

    struct zwp_linux_dmabuf_feedback_v1* feedback =
        zwp_linux_dmabuf_v1_get_default_feedback(direct->dmabuf);
    if (!feedback)
        goto failed;
    zwp_linux_dmabuf_feedback_v1_add_listener(feedback, &feedback_listener, direct);
    rc = wl_display_roundtrip_queue(display, direct->queue);
    zwp_linux_dmabuf_feedback_v1_destroy(feedback);
    if (rc < 0 || !direct->complete || !direct->device || !direct->supported)
        goto failed;

    direct->fd = vivid_drm_sync_open(render_node ? render_node :
                                      vivid_wayland_direct_render_node(direct));
    drmDevicePtr opened = NULL;
    uint64_t timeline = 0;
    if (direct->fd < 0 || drmGetCap(direct->fd, DRM_CAP_SYNCOBJ_TIMELINE, &timeline) ||
        !timeline || drmGetDevice2(direct->fd, 0, &opened))
        goto failed;
    const bool matches = drmDevicesEqual(opened, direct->device);
    drmFreeDevice(&opened);
    if (!matches)
        goto failed;
    /* Surface events belong to the application's normal dispatch queue. */
    wl_proxy_set_queue((struct wl_proxy*)direct->compositor, NULL);
    return direct;

failed:
    vivid_wayland_direct_free(direct);
    return NULL;
}

void
vivid_wayland_direct_free(VividWaylandDirect* direct)
{
    if (!direct)
        return;
    clear_table(direct);
    if (direct->device)
        drmFreeDevice(&direct->device);
    if (direct->fd >= 0)
        close(direct->fd);
#ifdef VIVID_HAVE_COLOR_REPRESENTATION
    if (direct->color)
        wp_color_representation_manager_v1_destroy(direct->color);
#endif
    if (direct->sync)
        wp_linux_drm_syncobj_manager_v1_destroy(direct->sync);
    if (direct->dmabuf)
        zwp_linux_dmabuf_v1_destroy(direct->dmabuf);
    if (direct->viewporter)
        wp_viewporter_destroy(direct->viewporter);
    if (direct->subcompositor)
        wl_subcompositor_destroy(direct->subcompositor);
    if (direct->compositor)
        wl_compositor_destroy(direct->compositor);
    if (direct->queue)
        wl_event_queue_destroy(direct->queue);
    free(direct);
}

static bool
has_alpha(uint32_t fourcc)
{
    return fourcc != DRM_FORMAT_XRGB8888 && fourcc != DRM_FORMAT_XBGR8888 &&
           fourcc != DRM_FORMAT_RGBX8888 && fourcc != DRM_FORMAT_BGRX8888;
}

bool
vivid_wayland_direct_supports(const VividWaylandDirect* direct, uint32_t fourcc,
                              uint64_t modifier, bool premultiplied)
{
    if (!direct || modifier == DRM_FORMAT_MOD_INVALID ||
        (!premultiplied && has_alpha(fourcc) && !direct->straight_alpha))
        return false;
    for (size_t i = 0; i < direct->count; i++) {
        if (direct->supported[i] && direct->formats[i].fourcc == fourcc &&
            direct->formats[i].modifier == modifier)
            return true;
    }
    return false;
}

static void
buffer_created(void* data, struct zwp_linux_buffer_params_v1* params, struct wl_buffer* buffer)
{
    (void)params;
    Slot* slot = data;
    slot->buffer = buffer;
    wl_proxy_set_queue((struct wl_proxy*)buffer, NULL);
}

static void
buffer_failed(void* data, struct zwp_linux_buffer_params_v1* params)
{
    (void)params;
    ((Slot*)data)->buffer = NULL;
}

static const struct zwp_linux_buffer_params_v1_listener buffer_listener = {
    .created = buffer_created,
    .failed = buffer_failed,
};

static bool
import_slot(VividWaylandPool* pool, Slot* slot, const VividWaylandBuffer* buffer,
            uint32_t fourcc, uint64_t modifier)
{
    VividWaylandDirect* direct = pool->direct;
    if (!buffer->n_planes || buffer->n_planes > VIVID_DISPLAY_DMABUF_MAX_PLANES ||
        drmSyncobjCreate(direct->fd, 0, &slot->handle))
        return false;
    int fd;
    if (drmSyncobjHandleToFD(direct->fd, slot->handle, &fd))
        return false;
    slot->acquire = wp_linux_drm_syncobj_manager_v1_import_timeline(direct->sync, fd);
    close(fd);
    if (!slot->acquire)
        return false;

    slot->params = zwp_linux_dmabuf_v1_create_params(direct->dmabuf);
    if (!slot->params)
        return false;
    zwp_linux_buffer_params_v1_add_listener(slot->params, &buffer_listener, slot);
    for (size_t i = 0; i < buffer->n_planes; i++) {
        if (buffer->planes[i].fd < 0 || !buffer->planes[i].stride)
            return false;
        zwp_linux_buffer_params_v1_add(slot->params, buffer->planes[i].fd, i,
                                       buffer->planes[i].offset, buffer->planes[i].stride,
                                       modifier >> 32, (uint32_t)modifier);
    }
    /* create_immed may disconnect the entire GTK client if the compositor
     * rejects the allocation despite advertising this format. */
    zwp_linux_buffer_params_v1_create(slot->params, pool->width, pool->height, fourcc, 0);
    return true;
}

VividWaylandPool*
vivid_wayland_pool_import(VividWaylandDirect* direct, int width, int height, uint32_t fourcc,
                          uint64_t modifier, bool premultiplied,
                          const VividWaylandBuffer* buffers, size_t count)
{
    bool straight = !premultiplied && has_alpha(fourcc);
    if (!buffers || count < 2 || count > (SIZE_MAX - sizeof(VividWaylandPool)) / sizeof(Slot) ||
        width <= 0 || height <= 0 ||
        !vivid_wayland_direct_supports(direct, fourcc, modifier, premultiplied))
        return NULL;
    VividWaylandPool* pool = calloc(1, sizeof(*pool) + count * sizeof(Slot));
    if (!pool)
        return NULL;
    pool->direct = direct;
    pool->width = width;
    pool->height = height;
    pool->straight_alpha = straight;
    pool->count = count;
    if (drmSyncobjCreate(direct->fd, 0, &pool->import_handle))
        goto failed;
    for (size_t i = 0; i < count; i++) {
        if (!import_slot(pool, &pool->slots[i], &buffers[i], fourcc, modifier))
            goto failed;
    }
    if (wl_display_roundtrip_queue(direct->display, direct->queue) < 0)
        goto failed;
    for (size_t i = 0; i < count; i++) {
        Slot* slot = &pool->slots[i];
        if (!slot->buffer)
            goto failed;
        zwp_linux_buffer_params_v1_destroy(slot->params);
        slot->params = NULL;
    }
    return pool;

failed:
    vivid_wayland_pool_free(pool);
    return NULL;
}

void
vivid_wayland_pool_free(VividWaylandPool* pool)
{
    if (!pool)
        return;
    for (size_t i = 0; i < pool->count; i++) {
        Slot* slot = &pool->slots[i];
        if (slot->params)
            zwp_linux_buffer_params_v1_destroy(slot->params);
        if (slot->buffer)
            wl_buffer_destroy(slot->buffer);
        if (slot->acquire)
            wp_linux_drm_syncobj_timeline_v1_destroy(slot->acquire);
        if (slot->handle)
            drmSyncobjDestroy(pool->direct->fd, slot->handle);
    }
    if (pool->import_handle)
        drmSyncobjDestroy(pool->direct->fd, pool->import_handle);
    free(pool);
}

void
vivid_wayland_view_clear(VividWaylandView** out)
{
    VividWaylandView* view = *out;
    if (!view)
        return;
#ifdef VIVID_HAVE_COLOR_REPRESENTATION
    if (view->color)
        wp_color_representation_surface_v1_destroy(view->color);
#endif
    if (view->sync)
        wp_linux_drm_syncobj_surface_v1_destroy(view->sync);
    if (view->viewport)
        wp_viewport_destroy(view->viewport);
    if (view->child)
        wl_subsurface_destroy(view->child);
    if (view->surface)
        wl_surface_destroy(view->surface);
    free(view);
    *out = NULL;
}

bool
vivid_wayland_view_set_parent(VividWaylandView* view, VividWaylandDirect* direct,
                              struct wl_surface* parent)
{
    if (view->parent == parent)
        return true;
    /* The subsurface role object owns only the link to the parent. Keep the
     * wl_surface and its committed buffer, viewport and explicit sync state
     * across window remaps, even after the original pool was unbound. */
    if (view->child)
        wl_subsurface_destroy(view->child);
    view->child = NULL;
    view->parent = NULL;
    if (!parent)
        return true;
    if (!direct)
        return false;
    view->child = wl_subcompositor_get_subsurface(direct->subcompositor, view->surface, parent);
    if (!view->child)
        return false;
    wl_subsurface_set_desync(view->child);
    view->parent = parent;
    return true;
}

static VividWaylandView*
create_view(VividWaylandPool* pool, struct wl_surface* parent)
{
    /* GTK and EGL own all commits and any explicit synchronization on the
     * parent. Keep our buffer, viewport and sync state on a separate surface.
     * Its empty input region leaves pointer routing with the original window. */
    VividWaylandDirect* direct = pool->direct;
    VividWaylandView* view = calloc(1, sizeof(*view));
    if (!view)
        return NULL;
    view->surface = wl_compositor_create_surface(direct->compositor);
    if (!view->surface || !vivid_wayland_view_set_parent(view, direct, parent))
        goto failed;
    view->viewport = wp_viewporter_get_viewport(direct->viewporter, view->surface);
    view->sync = wp_linux_drm_syncobj_manager_v1_get_surface(direct->sync, view->surface);
    if (!view->viewport || !view->sync)
        goto failed;
    struct wl_region* empty = wl_compositor_create_region(direct->compositor);
    if (!empty)
        goto failed;
    wl_surface_set_input_region(view->surface, empty);
    wl_region_destroy(empty);
    view->straight_alpha = pool->straight_alpha;
#ifdef VIVID_HAVE_COLOR_REPRESENTATION
    if (view->straight_alpha) {
        view->color = wp_color_representation_manager_v1_get_surface(direct->color, view->surface);
        if (!view->color)
            goto failed;
        wp_color_representation_surface_v1_set_alpha_mode(
            view->color, WP_COLOR_REPRESENTATION_SURFACE_V1_ALPHA_MODE_STRAIGHT);
    }
#endif
    return view;

failed:
    vivid_wayland_view_clear(&view);
    return NULL;
}

static bool
prepare_acquire(VividWaylandPool* pool, Slot* slot, int acquire_fd)
{
    /* Only reuse a timeline when reusing its own buffer. The temporary
     * binary handle can be overwritten immediately after transfer: each
     * timeline point then owns an independent reference to the dma_fence. */
    int fd = pool->direct->fd;
    if (++slot->point == 0)
        return false;
    if (acquire_fd < 0)
        return drmSyncobjTimelineSignal(fd, &slot->handle, &slot->point, 1) == 0;
    return !drmSyncobjImportSyncFile(fd, pool->import_handle, acquire_fd) &&
           !drmSyncobjTransfer(fd, slot->handle, slot->point, pool->import_handle, 0, 0);
}

bool
vivid_wayland_view_present(VividWaylandView** out, struct wl_surface* parent,
                           VividWaylandPool* pool, size_t index,
                           const VividWaylandRect* src, const VividWaylandRect* dst,
                           uint32_t transform, int acquire_fd, int release_fd)
{
    VividWaylandViewport geometry;
    if (!out || !parent || !pool || index >= pool->count || acquire_fd < -1 || release_fd < 0 ||
        (transform && wl_compositor_get_version(pool->direct->compositor) <
                          WL_SURFACE_SET_BUFFER_TRANSFORM_SINCE_VERSION) ||
        !vivid_wayland_viewport(pool->width, pool->height, src, dst, transform, &geometry))
        return false;
    Slot* slot = &pool->slots[index];
    if (!prepare_acquire(pool, slot, acquire_fd))
        return false;

    VividWaylandView* view = *out;
    if (!view || view->parent != parent || view->straight_alpha != pool->straight_alpha) {
        view = create_view(pool, parent);
        if (!view)
            return false;
    }

    /* Each display-v1 token is a fresh empty syncobj. Import it as a
     * one-point timeline so out-of-order compositor releases can never
     * signal another delivery. The producer watches its binary fence. */
    struct wp_linux_drm_syncobj_timeline_v1* release =
        wp_linux_drm_syncobj_manager_v1_import_timeline(pool->direct->sync, release_fd);
    if (!release) {
        if (view != *out)
            vivid_wayland_view_clear(&view);
        return false;
    }
    // Viewport and transform state persist across attachments. Only the
    // fences, buffer and damage change on an ordinary animation frame.
    const VividWaylandViewport* old = &view->geometry;
    if (old->transform != geometry.transform)
        wl_surface_set_buffer_transform(view->surface, (int32_t)geometry.transform);
    if (old->x != geometry.x || old->y != geometry.y || old->w != geometry.w || old->h != geometry.h)
        wp_viewport_set_source(view->viewport, geometry.x, geometry.y, geometry.w, geometry.h);
    if (old->width != geometry.width || old->height != geometry.height)
        wp_viewport_set_destination(view->viewport, geometry.width, geometry.height);
    view->geometry = geometry;
    wp_linux_drm_syncobj_surface_v1_set_acquire_point(view->sync, slot->acquire,
                                                      slot->point >> 32, (uint32_t)slot->point);
    wp_linux_drm_syncobj_surface_v1_set_release_point(view->sync, release, 0, 1);
    wl_surface_attach(view->surface, slot->buffer, 0, 0);
    wl_surface_damage(view->surface, 0, 0, geometry.width, geometry.height);
    wl_surface_commit(view->surface);
    wp_linux_drm_syncobj_timeline_v1_destroy(release);
    if (*out != view) {
        vivid_wayland_view_clear(out);
        *out = view;
    }
    return true;
}

#endif
