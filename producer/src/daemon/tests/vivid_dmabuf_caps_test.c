#include "../vivid_dmabuf_caps.h"

#include <drm_fourcc.h>
#include <string.h>

static VividConsumerDmaBufCaps*
parse_caps(const gchar* fields, GError** error)
{
    g_autofree gchar* json = g_strdup_printf("{\"dmabufCaps\":{%s}}", fields);
    g_autoptr(JsonNode) root = json_from_string(json, NULL);
    g_assert_nonnull(root);
    return vivid_consumer_dmabuf_caps_parse(json_node_get_object(root), error);
}

static void
test_linear_import(void)
{
    g_autoptr(GError) error = NULL;
    g_autoptr(VividConsumerDmaBufCaps) caps =
        parse_caps("\"version\":3,\"relayModes\":[\"shadow-copy-v1\"],"
                   "\"syncCaps\":[\"explicit-sync-fd\",\"drm-syncobj-release\"],"
                   "\"fourccs\":[875713112],\"implicitLinearFourccs\":[875713112],"
                   "\"memoryHints\":[\"host-visible\"],\"extentMax\":{\"width\":1920,\"height\":1080}",
                   &error);
    g_assert_no_error(error);
    g_assert_nonnull(caps);
    g_assert_true(vivid_consumer_dmabuf_caps_supports_fourcc(caps, DRM_FORMAT_XRGB8888));
    g_assert_false(vivid_consumer_dmabuf_caps_supports_fourcc(caps, DRM_FORMAT_ARGB8888));
    g_assert_true(
        vivid_consumer_dmabuf_caps_supports_modifier(caps, DRM_FORMAT_XRGB8888, DRM_FORMAT_MOD_LINEAR));
    g_assert_false(vivid_consumer_dmabuf_caps_supports_modifier(caps, DRM_FORMAT_XRGB8888, 99));
    g_assert_cmpuint(caps->peer_caps.formats.n_modifiers, ==, 1);
    g_assert_cmpuint(caps->peer_caps.color_caps, ==, VIVID_DMABUF_DEFAULT_COLOR_CAPS);
    g_assert_cmpuint(caps->peer_caps.memory_hints, ==, VIVID_DMABUF_MEMORY_HINT_HOST_VISIBLE);
    g_assert_true(vivid_dmabuf_peer_caps_accepts_extent(&caps->peer_caps, 1920, 1080));
    g_assert_false(vivid_dmabuf_peer_caps_accepts_extent(&caps->peer_caps, 3840, 2160));
}

static void
test_sync_file_release(void)
{
    g_autoptr(GError) error = NULL;
    g_autoptr(VividConsumerDmaBufCaps) caps = parse_caps(
        "\"version\":3,\"relayModes\":[\"shadow-copy-v1\"],"
        "\"syncCaps\":[\"explicit-sync-fd\",\"sync-file-release\",\"acquire-ready\"],"
        "\"fourccs\":[875713112],\"implicitLinearFourccs\":[875713112]", &error);
    g_assert_no_error(error);
    g_assert_nonnull(caps);
    g_assert_cmpuint(caps->peer_caps.sync_caps, ==,
                     VIVID_DMABUF_SYNC_CAP_ACQUIRE_FD |
                     VIVID_DMABUF_SYNC_CAP_ACQUIRE_READY |
                     VIVID_DMABUF_SYNC_CAP_SYNC_FILE_RELEASE);
}

static void
test_explicit_modifier(void)
{
    g_autoptr(GError) error = NULL;
    g_autoptr(VividConsumerDmaBufCaps) caps = parse_caps(
        "\"version\":3,\"relayModes\":[\"shadow-copy-v1\"],"
        "\"syncCaps\":[\"explicit-sync-fd\",\"release-syncobj\"],"
        "\"deviceUuid\":\"12345678-90ab-cdef-1234-567890abcdef\","
        "\"modifiers\":[{\"fourcc\":875713112,\"modifier\":\"0x0300000000000001\",\"planeCount\":1}]",
        &error);
    g_assert_no_error(error);
    g_assert_nonnull(caps);
    g_assert_cmpstr(caps->identity_mode, ==, "uuid");
    g_assert_cmpuint(caps->peer_caps.identity.device_uuid[0], ==, 0x12);
    g_assert_cmpuint(caps->peer_caps.identity.device_uuid[15], ==, 0xef);
    g_assert_true(vivid_consumer_dmabuf_caps_supports_modifier(
        caps, DRM_FORMAT_XRGB8888, G_GUINT64_CONSTANT(0x0300000000000001)));
    g_assert_false(
        vivid_consumer_dmabuf_caps_supports_modifier(caps, DRM_FORMAT_XRGB8888, DRM_FORMAT_MOD_LINEAR));
}

static void
test_direct_modifier(void)
{
    g_autoptr(GError) error = NULL;
    g_autoptr(VividConsumerDmaBufCaps) caps = parse_caps(
        "\"version\":3,\"relayModes\":[\"shadow-copy-v1\",\"direct-import-v1\"],"
        "\"directReleaseCaps\":[\"drm-syncobj-release\"],"
        "\"syncCaps\":[\"explicit-sync-fd\",\"drm-syncobj-release\"],"
        "\"modifiers\":[{\"fourcc\":875713112,\"modifier\":\"0\",\"planeCount\":1,\"direct\":true},"
        "{\"fourcc\":875713112,\"modifier\":\"1\",\"planeCount\":1}]", &error);
    g_assert_no_error(error);
    g_assert_nonnull(caps);
    g_assert_cmpuint(caps->peer_caps.relay_modes, ==,
                     VIVID_DMABUF_RELAY_MODE_SHADOW_COPY | VIVID_DMABUF_RELAY_MODE_DIRECT_IMPORT);
    g_assert_cmpuint(caps->peer_caps.formats.n_modifiers, ==, 2);
    g_assert_cmpuint(caps->peer_caps.direct_release_caps, ==, VIVID_DMABUF_SYNC_CAP_SYNCOBJ_BINARY);
    g_assert_true(caps->peer_caps.formats.modifiers[0].direct);
    g_assert_false(caps->peer_caps.formats.modifiers[1].direct);
}

static void
test_large_format_list(void)
{
    g_autoptr(GString) fields = g_string_new(
        "\"version\":3,\"relayModes\":[\"shadow-copy-v1\"],"
        "\"syncCaps\":[\"explicit-sync-fd\",\"drm-syncobj-release\"],"
        "\"implicitLinearFourccs\":[875713112],\"modifiers\":[");
    for (guint i = 1; i <= 144; i++) {
        g_string_append_printf(fields,
                               "%s{\"fourcc\":875713112,\"modifier\":\"%u\",\"planeCount\":1}",
                               i == 1 ? "" : ",", i);
    }
    g_string_append_c(fields, ']');

    g_autoptr(GError) error = NULL;
    g_autoptr(VividConsumerDmaBufCaps) caps = parse_caps(fields->str, &error);
    g_assert_no_error(error);
    g_assert_nonnull(caps);
    const VividDmaBufModifierCap linear = {DRM_FORMAT_XRGB8888, DRM_FORMAT_MOD_LINEAR, 1};
    VividDmaBufPeerCaps producer = {
        .formats = {.modifiers = &linear, .n_modifiers = 1},
        .sync_caps = VIVID_DMABUF_LEGACY_SYNC_CAPS,
    };
    producer.identity.device_uuid[0] = 1;
    caps->peer_caps.identity = producer.identity;

    VividDmaBufNegotiatedScheme scheme = {0};
    g_assert_true(vivid_dmabuf_negotiate_pick(&producer, &caps->peer_caps, &scheme, NULL));
    g_assert_cmpuint(scheme.modifier, ==, DRM_FORMAT_MOD_LINEAR);
    g_assert_true(scheme.same_device);
}

static void
test_reject_incomplete_caps(void)
{
    const gchar* cases[] = {
        "\"version\":2",
        "\"version\":3,\"syncCaps\":[1]",
        "\"version\":3,\"relayModes\":[],\"fourccs\":[875713112]",
        "\"version\":3,\"relayModes\":[\"shadow-copy-v1\"],\"implicitLinearFourccs\":[875713112]",
        ("\"version\":3,\"relayModes\":[\"shadow-copy-v1\"],\"syncCaps\":[\"explicit-sync-fd\"],"
         "\"fourccs\":[875713112],\"implicitLinearFourccs\":[875713112]"),
        "\"version\":3,\"modifiers\":[{\"fourcc\":875713112,\"modifier\":\"0\",\"planeCount\":0}]",
        "\"version\":3,\"relayModes\":[\"shadow-copy-v1\",\"direct-import-v1\"],"
        "\"syncCaps\":[\"explicit-sync-fd\",\"drm-syncobj-release\"],"
        "\"modifiers\":[{\"fourcc\":875713112,\"modifier\":\"0\",\"planeCount\":1,\"direct\":\"yes\"}]",
    };
    for (guint i = 0; i < G_N_ELEMENTS(cases); i++) {
        g_autoptr(GError) error = NULL;
        g_assert_null(parse_caps(cases[i], &error));
        g_assert_nonnull(error);
        g_assert_nonnull(strstr(error->message, "dmabufCaps"));
    }
}

int
main(int argc, char** argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/dmabuf-caps/linear", test_linear_import);
    g_test_add_func("/dmabuf-caps/sync-file", test_sync_file_release);
    g_test_add_func("/dmabuf-caps/explicit", test_explicit_modifier);
    g_test_add_func("/dmabuf-caps/direct", test_direct_modifier);
    g_test_add_func("/dmabuf-caps/large-formats", test_large_format_list);
    g_test_add_func("/dmabuf-caps/incomplete", test_reject_incomplete_caps);
    return g_test_run();
}
