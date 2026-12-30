/* SPDX-License-Identifier: GPL-2.0-only */
#include "vivid_gpu_devices.h"

static void
test_uuid_selector(void)
{
    guint8 uuid[VIVID_GPU_DEVICE_UUID_BYTES] = { 0 };
    g_assert_null(vivid_gpu_uuid_selector(uuid));
    uuid[0] = 0x0b;
    uuid[15] = 0xaf;
    g_autofree gchar* selector = vivid_gpu_uuid_selector(uuid);
    g_assert_cmpstr(selector, ==, "uuid:0b0000000000000000000000000000af");
}

static void
test_resolve_identity(void)
{
    VividGpuDeviceList list = {
        .n_devices = 2,
        .devices = {
            { .uuid = { 1 } },
            { .uuid = { 2 }, .is_discrete = TRUE,
              .selector = "/test/discrete", .render_node = "/test/discrete" },
        },
    };
    VividGpuDevice* first = &list.devices[0];
    g_autofree gchar* identity = vivid_gpu_uuid_selector(first->uuid);
    g_strlcpy(first->selector, identity, sizeof(first->selector));

    VividGpuDevice result;
    g_assert_true(vivid_gpu_devices_resolve(&list, "auto", &result));
    g_assert_true(result.is_discrete);
    g_assert_true(vivid_gpu_devices_resolve(&list, identity, &result));
    g_assert_cmpstr(result.render_node, ==, "");
    g_assert_cmpstr(result.selector, ==, identity);

    /* Persisting a UUID must keep selecting the very same GPU if the worker
     * can later verify a node that was unavailable during configuration. */
    g_strlcpy(first->render_node, "/test/integrated", sizeof(first->render_node));
    g_strlcpy(first->selector, first->render_node, sizeof(first->selector));
    g_assert_true(vivid_gpu_devices_resolve(&list, identity, &result));
    g_assert_cmpstr(result.render_node, ==, first->render_node);
    g_assert_true(vivid_gpu_devices_resolve(&list, first->render_node, &result));
    g_assert_true(vivid_gpu_device_runtime_equal(&result, first));

    /* Never silently route an explicit request to the default GPU. */
    g_test_expect_message(NULL, G_LOG_LEVEL_WARNING, "*matches no*");
    g_assert_false(vivid_gpu_devices_resolve(&list, "uuid:unknown", &result));
    g_test_assert_expected_messages();
}

int
main(int argc, char** argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/gpu/uuid-selector", test_uuid_selector);
    g_test_add_func("/gpu/resolve-identity", test_resolve_identity);
    return g_test_run();
}
