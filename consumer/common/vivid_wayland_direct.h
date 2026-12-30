/* SPDX-License-Identifier: GPL-2.0-only */
#pragma once

#include "vivid_display_protocol_ids.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct wl_display;
struct wl_surface;

typedef struct VividWaylandDirect VividWaylandDirect;
typedef struct VividWaylandPool VividWaylandPool;
typedef struct VividWaylandView VividWaylandView;

typedef struct {
    uint32_t n_planes;
    struct {
        int fd;
        uint32_t stride, offset;
    } planes[VIVID_DISPLAY_DMABUF_MAX_PLANES];
} VividWaylandBuffer;

typedef struct {
    double x, y, w, h;
} VividWaylandRect;

/* A NULL render node discovers the compositor GPU for device selection.
 * An explicit node must identify that GPU. Keep the snapshot alive while
 * using its pools. These calls belong on the Wayland dispatch thread. */
VividWaylandDirect* vivid_wayland_direct_new(struct wl_display* display, const char* render_node);
const char* vivid_wayland_direct_render_node(const VividWaylandDirect* direct);
void vivid_wayland_direct_free(VividWaylandDirect* direct);
bool vivid_wayland_direct_supports(const VividWaylandDirect* direct, uint32_t fourcc,
                                    uint64_t modifier, bool premultiplied);

/* The descriptors are borrowed for the duration of the import. Import the
 * entire generation before selecting it so a rejected buffer is recoverable. */
VividWaylandPool* vivid_wayland_pool_import(VividWaylandDirect* direct, int width, int height,
                                            uint32_t fourcc, uint64_t modifier, bool premultiplied,
                                            const VividWaylandBuffer* buffers, size_t count);
void vivid_wayland_pool_free(VividWaylandPool* pool);

/* The view outlives individual pools. Detach or clear it before destroying
 * the parent. Both sync FDs are borrowed. Only a successful commit transfers
 * the obligation to signal release to the compositor. */
bool vivid_wayland_view_present(VividWaylandView** view, struct wl_surface* parent,
                                VividWaylandPool* pool, size_t slot,
                                const VividWaylandRect* source, const VividWaylandRect* destination,
                                uint32_t transform, int acquire_fd, int release_fd);
/* NULL detaches the view. Set its new parent before the parent's first commit
 * to map the existing image without another buffer attachment or sync token. */
bool vivid_wayland_view_set_parent(VividWaylandView* view, VividWaylandDirect* direct,
                                   struct wl_surface* parent);
void vivid_wayland_view_clear(VividWaylandView** view);
