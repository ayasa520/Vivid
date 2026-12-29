/*
 * Protocol optimization changes in this file are derived from waywallen.
 * Source: local reference tree waywallen/ and upstream https://github.com/waywallen/waywallen.
 * Copyright owner for the waywallen-derived protocol optimization code:
 * https://github.com/hypengw <hypengwip@gmail.com>.
 */

#include "../vivid_dmabuf_negotiation.h"

#include <assert.h>
#include <drm_fourcc.h>
#include <string.h>

static VividDmaBufPeerCaps
make_caps(guint8 uuid_byte, const VividDmaBufModifierCap* formats, guint32 count)
{
    VividDmaBufPeerCaps caps = {
        .formats = {.modifiers = formats, .n_modifiers = count},
    };
    memset(caps.identity.device_uuid, uuid_byte, sizeof(caps.identity.device_uuid));
    caps.memory_hints =
        VIVID_DMABUF_MEMORY_HINT_DEVICE_LOCAL | VIVID_DMABUF_MEMORY_HINT_HOST_VISIBLE;
    caps.sync_caps = VIVID_DMABUF_LEGACY_SYNC_CAPS;
    caps.color_caps = VIVID_DMABUF_DEFAULT_COLOR_CAPS;
    caps.relay_modes = VIVID_DMABUF_RELAY_MODE_SHADOW_COPY;
    return caps;
}

static void
set_drm_identity(VividDmaBufPeerCaps* caps, guint32 major, guint32 minor)
{
    caps->identity.drm_render_major = major;
    caps->identity.drm_render_minor = minor;
}

static void
test_same_device_prefers_non_linear(void)
{
    const guint64 tiled = 0x0100000000000001ull;
    const VividDmaBufModifierCap formats[] = {
        {DRM_FORMAT_ABGR8888, DRM_FORMAT_MOD_LINEAR, 1},
        {DRM_FORMAT_ABGR8888, tiled, 1},
    };
    VividDmaBufPeerCaps producer = make_caps(0x42, formats, G_N_ELEMENTS(formats));
    VividDmaBufPeerCaps consumer = make_caps(0x42, formats, G_N_ELEMENTS(formats));

    VividDmaBufNegotiatedScheme scheme = {0};
    assert(vivid_dmabuf_negotiate_pick(&producer, &consumer, &scheme, NULL));
    assert(scheme.path == VIVID_DMABUF_NEGOTIATED_OPTIMIZED_SAME_DEVICE);
    assert(scheme.memory_source == VIVID_DMABUF_MEMORY_SOURCE_GPU_NATIVE);
    assert(scheme.modifier == tiled);
}

static void
test_direct_requires_exact_capabilities(void)
{
    const VividDmaBufModifierCap formats[] = {
        {DRM_FORMAT_ABGR8888, DRM_FORMAT_MOD_LINEAR, 1, TRUE},
        {DRM_FORMAT_ABGR8888, 1, 1, FALSE},
        {DRM_FORMAT_ABGR8888, 2, 2, TRUE},
    };
    VividDmaBufModifierCap display[G_N_ELEMENTS(formats)];
    memcpy(display, formats, sizeof(formats));
    VividDmaBufPeerCaps producer = make_caps(1, formats, G_N_ELEMENTS(formats));
    VividDmaBufPeerCaps consumer = make_caps(1, display, G_N_ELEMENTS(display));
    VividDmaBufNegotiatedScheme scheme;
    consumer.relay_modes |= VIVID_DMABUF_RELAY_MODE_DIRECT_IMPORT;
    producer.direct_release_caps = consumer.direct_release_caps =
        VIVID_DMABUF_SYNC_CAP_SYNCOBJ_BINARY;
    assert(vivid_dmabuf_negotiate_pick(&producer, &consumer, &scheme, NULL));
    assert(scheme.relay_mode == VIVID_DMABUF_RELAY_MODE_SHADOW_COPY && scheme.modifier == 1);
    producer.relay_modes |= VIVID_DMABUF_RELAY_MODE_DIRECT_IMPORT;
    assert(vivid_dmabuf_negotiate_pick(&producer, &consumer, &scheme, NULL));
    assert(scheme.relay_mode == VIVID_DMABUF_RELAY_MODE_DIRECT_IMPORT && scheme.modifier == 2);
    display[2].plane_count = 1;
    assert(vivid_dmabuf_negotiate_pick(&producer, &consumer, &scheme, NULL));
    assert(scheme.relay_mode == VIVID_DMABUF_RELAY_MODE_SHADOW_COPY && scheme.modifier == 1);
    vivid_dmabuf_peer_caps_blacklist_modifier(&consumer, DRM_FORMAT_ABGR8888, 1);
    assert(vivid_dmabuf_negotiate_pick(&producer, &consumer, &scheme, NULL));
    assert(scheme.relay_mode == VIVID_DMABUF_RELAY_MODE_DIRECT_IMPORT &&
           scheme.modifier == DRM_FORMAT_MOD_LINEAR);
    consumer.identity.device_uuid[0]++;
    assert(vivid_dmabuf_negotiate_pick(&producer, &consumer, &scheme, NULL));
    assert(!scheme.same_device && scheme.relay_mode == VIVID_DMABUF_RELAY_MODE_SHADOW_COPY);
    consumer.identity = producer.identity;
    consumer.sync_caps = producer.sync_caps = VIVID_DMABUF_SYNC_CAP_ACQUIRE_READY |
        VIVID_DMABUF_SYNC_CAP_ACQUIRE_FD | VIVID_DMABUF_SYNC_CAP_SYNC_FILE_RELEASE;
    assert(vivid_dmabuf_negotiate_pick(&producer, &consumer, &scheme, NULL));
    assert(scheme.same_device && scheme.relay_mode == VIVID_DMABUF_RELAY_MODE_SHADOW_COPY);
    producer.direct_release_caps = VIVID_DMABUF_SYNC_CAP_SYNC_FILE_RELEASE;
    consumer.direct_release_caps |= VIVID_DMABUF_SYNC_CAP_SYNC_FILE_RELEASE;
    /* Both peers support binary releases for copies. Only the reply
     * transport supports retained frames on this producer. */
    producer.sync_caps |= VIVID_DMABUF_SYNC_CAP_SYNCOBJ_BINARY;
    consumer.sync_caps |= VIVID_DMABUF_SYNC_CAP_SYNCOBJ_BINARY;
    assert(vivid_dmabuf_negotiate_pick(&producer, &consumer, &scheme, NULL));
    assert(scheme.relay_mode == VIVID_DMABUF_RELAY_MODE_DIRECT_IMPORT);
    assert(scheme.sync.release == VIVID_DMABUF_SYNC_CAP_SYNC_FILE_RELEASE);
    consumer.direct_release_caps = VIVID_DMABUF_SYNC_CAP_SYNCOBJ_BINARY;
    assert(vivid_dmabuf_negotiate_pick(&producer, &consumer, &scheme, NULL));
    assert(scheme.relay_mode == VIVID_DMABUF_RELAY_MODE_SHADOW_COPY);
    assert(scheme.sync.release == VIVID_DMABUF_SYNC_CAP_SYNCOBJ_BINARY);
}

static void
test_cross_device_forces_compat_linear(void)
{
    const guint64 tiled = 0x0100000000000001ull;
    const VividDmaBufModifierCap producer_formats[] = {{DRM_FORMAT_ABGR8888, tiled, 1}};
    const VividDmaBufModifierCap consumer_formats[] = {{DRM_FORMAT_ABGR8888, DRM_FORMAT_MOD_LINEAR, 1}};
    VividDmaBufPeerCaps producer = make_caps(0xaa, producer_formats, G_N_ELEMENTS(producer_formats));
    VividDmaBufPeerCaps consumer = make_caps(0xbb, consumer_formats, G_N_ELEMENTS(consumer_formats));

    VividDmaBufNegotiatedScheme scheme = {0};
    assert(vivid_dmabuf_negotiate_pick(&producer, &consumer, &scheme, NULL));
    assert(scheme.path == VIVID_DMABUF_NEGOTIATED_COMPAT_LINEAR);
    assert(scheme.memory_source == VIVID_DMABUF_MEMORY_SOURCE_GPU_LINEAR);
    assert(scheme.modifier == DRM_FORMAT_MOD_LINEAR);
    assert(scheme.plane_count == 1);
}

static void
test_cross_device_ignores_modifier_intersection(void)
{
    const guint64 producer_tiled = 0x0100000000000001ull;
    const guint64 consumer_tiled = 0x0200000000000002ull;
    const VividDmaBufModifierCap producer_formats[] = {{DRM_FORMAT_ABGR8888, producer_tiled, 1}};
    const VividDmaBufModifierCap consumer_formats[] = {{DRM_FORMAT_ABGR8888, consumer_tiled, 1}};
    VividDmaBufPeerCaps producer = make_caps(0xaa, producer_formats, G_N_ELEMENTS(producer_formats));
    VividDmaBufPeerCaps consumer = make_caps(0xbb, consumer_formats, G_N_ELEMENTS(consumer_formats));

    VividDmaBufNegotiatedScheme scheme = {0};
    assert(vivid_dmabuf_negotiate_pick(&producer, &consumer, &scheme, NULL));
    assert(scheme.path == VIVID_DMABUF_NEGOTIATED_COMPAT_LINEAR);
    assert(scheme.memory_source == VIVID_DMABUF_MEMORY_SOURCE_GPU_LINEAR);
    assert(scheme.modifier == DRM_FORMAT_MOD_LINEAR);
    assert(scheme.plane_count == 1);
    assert(!scheme.same_device);
}

static void
test_blacklist_retries_to_linear(void)
{
    const guint64 tiled = 0x0100000000000001ull;
    const VividDmaBufModifierCap formats[] = {
        {DRM_FORMAT_ABGR8888, tiled, 1},
        {DRM_FORMAT_ABGR8888, DRM_FORMAT_MOD_LINEAR, 1},
    };
    VividDmaBufPeerCaps producer = make_caps(0x42, formats, G_N_ELEMENTS(formats));
    VividDmaBufPeerCaps consumer = make_caps(0x42, formats, G_N_ELEMENTS(formats));
    vivid_dmabuf_peer_caps_blacklist_modifier(&producer, DRM_FORMAT_ABGR8888, tiled);

    VividDmaBufNegotiatedScheme scheme = {0};
    assert(vivid_dmabuf_negotiate_pick(&producer, &consumer, &scheme, NULL));
    assert(scheme.path == VIVID_DMABUF_NEGOTIATED_COMPAT_LINEAR);
    assert(scheme.modifier == DRM_FORMAT_MOD_LINEAR);
}

static void
test_plane_count_mismatch_is_no_intersection(void)
{
    const guint64 tiled = 0x0100000000000001ull;
    const VividDmaBufModifierCap producer_formats[] = {{DRM_FORMAT_ABGR8888, tiled, 2}};
    const VividDmaBufModifierCap consumer_formats[] = {{DRM_FORMAT_ABGR8888, tiled, 1}};
    VividDmaBufPeerCaps producer = make_caps(0x42, producer_formats, G_N_ELEMENTS(producer_formats));
    VividDmaBufPeerCaps consumer = make_caps(0x42, consumer_formats, G_N_ELEMENTS(consumer_formats));

    VividDmaBufNegotiateError error = VIVID_DMABUF_NEGOTIATE_ERROR_NONE;
    VividDmaBufNegotiatedScheme scheme = {0};
    assert(!vivid_dmabuf_negotiate_pick(&producer, &consumer, &scheme, &error));
    assert(error == VIVID_DMABUF_NEGOTIATE_ERROR_NO_FORMAT_INTERSECTION);
}

static void
test_unknown_uuid_same_drm_identity_prefers_non_linear(void)
{
    const guint64 tiled = 0x0100000000000001ull;
    const VividDmaBufModifierCap formats[] = {{DRM_FORMAT_ABGR8888, tiled, 1}};
    VividDmaBufPeerCaps producer = make_caps(0x00, formats, G_N_ELEMENTS(formats));
    VividDmaBufPeerCaps consumer = make_caps(0x00, formats, G_N_ELEMENTS(formats));
    set_drm_identity(&producer, 226, 128);
    set_drm_identity(&consumer, 226, 128);

    VividDmaBufNegotiatedScheme scheme = {0};
    assert(vivid_dmabuf_negotiate_pick(&producer, &consumer, &scheme, NULL));
    assert(scheme.path == VIVID_DMABUF_NEGOTIATED_OPTIMIZED_SAME_DEVICE);
    assert(scheme.modifier == tiled);
    assert(scheme.same_device);
}

static void
test_uuid_mismatch_overrides_same_drm_identity(void)
{
    const guint64 tiled = 0x0100000000000001ull;
    const VividDmaBufModifierCap producer_formats[] = {{DRM_FORMAT_ABGR8888, tiled, 1}};
    const VividDmaBufModifierCap consumer_formats[] = {{DRM_FORMAT_ABGR8888, DRM_FORMAT_MOD_LINEAR, 1}};
    VividDmaBufPeerCaps producer = make_caps(0x42, producer_formats, G_N_ELEMENTS(producer_formats));
    VividDmaBufPeerCaps consumer = make_caps(0x99, consumer_formats, G_N_ELEMENTS(consumer_formats));
    set_drm_identity(&producer, 226, 128);
    set_drm_identity(&consumer, 226, 128);

    VividDmaBufNegotiatedScheme scheme = {0};
    assert(vivid_dmabuf_negotiate_pick(&producer, &consumer, &scheme, NULL));
    assert(scheme.path == VIVID_DMABUF_NEGOTIATED_COMPAT_LINEAR);
    assert(scheme.modifier == DRM_FORMAT_MOD_LINEAR);
    assert(!scheme.same_device);
}

static void
test_unknown_uuid_without_drm_identity_is_cross_device(void)
{
    const guint64 tiled = 0x0100000000000001ull;
    const VividDmaBufModifierCap producer_formats[] = {{DRM_FORMAT_ABGR8888, tiled, 1}};
    const VividDmaBufModifierCap consumer_formats[] = {{DRM_FORMAT_ABGR8888, DRM_FORMAT_MOD_LINEAR, 1}};
    VividDmaBufPeerCaps producer = make_caps(0x00, producer_formats, G_N_ELEMENTS(producer_formats));
    VividDmaBufPeerCaps consumer = make_caps(0x00, consumer_formats, G_N_ELEMENTS(consumer_formats));
    g_strlcpy(producer.identity.render_node,
              "/dev/dri/renderD128",
              sizeof(producer.identity.render_node));
    g_strlcpy(consumer.identity.render_node,
              "/dev/dri/renderD128",
              sizeof(consumer.identity.render_node));

    VividDmaBufNegotiatedScheme scheme = {0};
    assert(vivid_dmabuf_negotiate_pick(&producer, &consumer, &scheme, NULL));
    assert(scheme.path == VIVID_DMABUF_NEGOTIATED_COMPAT_LINEAR);
    assert(scheme.modifier == DRM_FORMAT_MOD_LINEAR);
    assert(!scheme.same_device);
}

static void
test_missing_shadow_copy_rejects(void)
{
    const guint64 tiled = 0x0100000000000001ull;
    const VividDmaBufModifierCap producer_formats[] = {{DRM_FORMAT_ABGR8888, tiled, 1}};
    const VividDmaBufModifierCap consumer_formats[] = {{DRM_FORMAT_ABGR8888, DRM_FORMAT_MOD_LINEAR, 1}};
    VividDmaBufPeerCaps producer = make_caps(0xaa, producer_formats, G_N_ELEMENTS(producer_formats));
    VividDmaBufPeerCaps consumer = make_caps(0xbb, consumer_formats, G_N_ELEMENTS(consumer_formats));
    consumer.relay_modes = 0;

    VividDmaBufNegotiateError error = VIVID_DMABUF_NEGOTIATE_ERROR_NONE;
    VividDmaBufNegotiatedScheme scheme = {0};
    assert(!vivid_dmabuf_negotiate_pick(&producer, &consumer, &scheme, &error));
    assert(error == VIVID_DMABUF_NEGOTIATE_ERROR_NO_RELAY_MODE);
}

static void
test_same_device_shadow_copy_prefers_non_linear(void)
{
    const guint64 tiled = 0x0100000000000001ull;
    const VividDmaBufModifierCap formats[] = {
        {DRM_FORMAT_ABGR8888, DRM_FORMAT_MOD_LINEAR, 1},
        {DRM_FORMAT_ABGR8888, tiled, 1},
    };
    VividDmaBufPeerCaps producer = make_caps(0x42, formats, G_N_ELEMENTS(formats));
    VividDmaBufPeerCaps consumer = make_caps(0x42, formats, G_N_ELEMENTS(formats));
    consumer.relay_modes = VIVID_DMABUF_RELAY_MODE_SHADOW_COPY;

    VividDmaBufNegotiatedScheme scheme = {0};
    assert(vivid_dmabuf_negotiate_pick(&producer, &consumer, &scheme, NULL));
    assert(scheme.path == VIVID_DMABUF_NEGOTIATED_OPTIMIZED_SAME_DEVICE);
    assert(scheme.memory_source == VIVID_DMABUF_MEMORY_SOURCE_GPU_NATIVE);
    assert(scheme.relay_mode == VIVID_DMABUF_RELAY_MODE_SHADOW_COPY);
    assert(scheme.modifier == tiled);
    assert(scheme.same_device);
}

static void
test_same_device_shadow_copy_allows_linear(void)
{
    const VividDmaBufModifierCap formats[] = {{DRM_FORMAT_ABGR8888, DRM_FORMAT_MOD_LINEAR, 1}};
    VividDmaBufPeerCaps producer = make_caps(0x42, formats, G_N_ELEMENTS(formats));
    VividDmaBufPeerCaps consumer = make_caps(0x42, formats, G_N_ELEMENTS(formats));
    consumer.relay_modes = VIVID_DMABUF_RELAY_MODE_SHADOW_COPY;

    VividDmaBufNegotiatedScheme scheme = {0};
    assert(vivid_dmabuf_negotiate_pick(&producer, &consumer, &scheme, NULL));
    assert(scheme.path == VIVID_DMABUF_NEGOTIATED_COMPAT_LINEAR);
    assert(scheme.memory_source == VIVID_DMABUF_MEMORY_SOURCE_GPU_LINEAR);
    assert(scheme.relay_mode == VIVID_DMABUF_RELAY_MODE_SHADOW_COPY);
    assert(scheme.modifier == DRM_FORMAT_MOD_LINEAR);
    assert(scheme.same_device);
}

static void
test_kde_egl_shadow_copy_caps_remain_host_visible(void)
{
    const guint64 tiled = 0x0100000000000001ull;
    const VividDmaBufModifierCap formats[] = {{DRM_FORMAT_ABGR8888, tiled, 1}};
    VividDmaBufPeerCaps producer = make_caps(0x42, formats, G_N_ELEMENTS(formats));
    VividDmaBufPeerCaps consumer = make_caps(0x42, formats, G_N_ELEMENTS(formats));
    consumer.memory_hints = VIVID_DMABUF_MEMORY_HINT_HOST_VISIBLE;
    consumer.relay_modes = VIVID_DMABUF_RELAY_MODE_SHADOW_COPY;

    VividDmaBufNegotiatedScheme scheme = {0};
    assert(vivid_dmabuf_negotiate_pick(&producer, &consumer, &scheme, NULL));
    assert(scheme.memory_hint == VIVID_DMABUF_MEMORY_HINT_HOST_VISIBLE);
    assert(scheme.relay_mode == VIVID_DMABUF_RELAY_MODE_SHADOW_COPY);
}

static void
test_kde_vulkan_shadow_copy_uses_device_local_only_when_both_advertise(void)
{
    const guint64 tiled = 0x0100000000000001ull;
    const VividDmaBufModifierCap formats[] = {{DRM_FORMAT_ABGR8888, tiled, 1}};
    VividDmaBufPeerCaps producer = make_caps(0x42, formats, G_N_ELEMENTS(formats));
    VividDmaBufPeerCaps consumer = make_caps(0x42, formats, G_N_ELEMENTS(formats));
    consumer.memory_hints = VIVID_DMABUF_MEMORY_HINT_HOST_VISIBLE;
    consumer.relay_modes = VIVID_DMABUF_RELAY_MODE_SHADOW_COPY;

    VividDmaBufNegotiatedScheme scheme = {0};
    assert(vivid_dmabuf_negotiate_pick(&producer, &consumer, &scheme, NULL));
    assert(scheme.memory_hint == VIVID_DMABUF_MEMORY_HINT_HOST_VISIBLE);
    assert(scheme.relay_mode == VIVID_DMABUF_RELAY_MODE_SHADOW_COPY);

    consumer.memory_hints =
        VIVID_DMABUF_MEMORY_HINT_HOST_VISIBLE |
        VIVID_DMABUF_MEMORY_HINT_DEVICE_LOCAL;
    memset(&scheme, 0, sizeof(scheme));
    assert(vivid_dmabuf_negotiate_pick(&producer, &consumer, &scheme, NULL));
    assert(scheme.memory_hint == VIVID_DMABUF_MEMORY_HINT_DEVICE_LOCAL);
    assert(scheme.relay_mode == VIVID_DMABUF_RELAY_MODE_SHADOW_COPY);
}

static void
test_missing_sync_caps_rejects(void)
{
    const VividDmaBufModifierCap formats[] = {{DRM_FORMAT_ABGR8888, DRM_FORMAT_MOD_LINEAR, 1}};
    VividDmaBufPeerCaps producer = make_caps(0x42, formats, G_N_ELEMENTS(formats));
    VividDmaBufPeerCaps consumer = make_caps(0x42, formats, G_N_ELEMENTS(formats));
    consumer.sync_caps = 0;

    VividDmaBufNegotiateError error = VIVID_DMABUF_NEGOTIATE_ERROR_NONE;
    VividDmaBufNegotiatedScheme scheme = {0};
    assert(!vivid_dmabuf_negotiate_pick(&producer, &consumer, &scheme, &error));
    assert(error == VIVID_DMABUF_NEGOTIATE_ERROR_NO_SYNC_INTERSECTION);
}

static void
test_extent_zero_is_unbounded(void)
{
    VividDmaBufPeerCaps caps = make_caps(0x42, NULL, 0);

    caps.extent_max_w = 0;
    caps.extent_max_h = 0;

    assert(vivid_dmabuf_peer_caps_accepts_extent(&caps, 7680, 4320));
}

static void
test_extent_limit_rejects_oversized_buffer(void)
{
    VividDmaBufPeerCaps caps = make_caps(0x42, NULL, 0);

    caps.extent_max_w = 1920;
    caps.extent_max_h = 1080;

    assert(vivid_dmabuf_peer_caps_accepts_extent(&caps, 1920, 1080));
    assert(!vivid_dmabuf_peer_caps_accepts_extent(&caps, 1921, 1080));
    assert(!vivid_dmabuf_peer_caps_accepts_extent(&caps, 1920, 1081));
}

int
main(void)
{
    test_same_device_prefers_non_linear();
    test_direct_requires_exact_capabilities();
    test_cross_device_forces_compat_linear();
    test_cross_device_ignores_modifier_intersection();
    test_blacklist_retries_to_linear();
    test_plane_count_mismatch_is_no_intersection();
    test_unknown_uuid_same_drm_identity_prefers_non_linear();
    test_uuid_mismatch_overrides_same_drm_identity();
    test_unknown_uuid_without_drm_identity_is_cross_device();
    test_missing_shadow_copy_rejects();
    test_same_device_shadow_copy_prefers_non_linear();
    test_same_device_shadow_copy_allows_linear();
    test_kde_egl_shadow_copy_caps_remain_host_visible();
    test_kde_vulkan_shadow_copy_uses_device_local_only_when_both_advertise();
    test_missing_sync_caps_rejects();
    test_extent_zero_is_unbounded();
    test_extent_limit_rejects_oversized_buffer();
    return 0;
}
