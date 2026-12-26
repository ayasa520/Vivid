#include "../vivid_json.h"

static void
test_quoted_diagnostics(void)
{
    const gchar* message = "Could not load \"雪山/Ångström\".\n\tC:\\media\x01";
    g_autofree gchar* quoted = vivid_json_quote_string(message);
    g_autoptr(JsonNode) decoded = json_from_string(quoted, NULL);
    g_assert_nonnull(decoded);
    g_assert_cmpstr(json_node_get_string(decoded), ==, message);

    g_autofree gchar* truncated = vivid_json_quote_string("scene: \xe9");
    g_assert_cmpstr(truncated, ==, "\"scene: \ufffd\"");
}

static void
test_optional_members(void)
{
    g_autoptr(JsonNode) root = json_from_string(
        "{\"enabled\":true,\"key\":\"DP-1\",\"x\":-1920,\"scale\":1.25,\"alias\":null}", NULL);
    JsonObject* output = json_node_get_object(root);
    g_assert_true(vivid_json_get_boolean(output, "enabled", FALSE));
    g_assert_cmpstr(vivid_json_get_string(output, "key", NULL), ==, "DP-1");
    g_assert_cmpstr(vivid_json_get_string(output, "alias", "unknown"), ==, "unknown");
    g_assert_cmpstr(vivid_json_get_string(output, "x", "unknown"), ==, "unknown");
    g_assert_cmpint(vivid_json_get_int(output, "x", 0), ==, -1920);
    g_assert_cmpint(vivid_json_get_int(output, "key", -1), ==, -1);
    g_assert_cmpuint(vivid_json_get_uint(output, "x", 1), ==, 0);
    g_assert_cmpuint(vivid_json_get_uint(output, "monitor", G_MAXUINT32), ==, G_MAXUINT32);
    g_assert_cmpfloat(vivid_json_get_double(output, "scale", 1), ==, 1.25);
}

static void
test_unsigned_values(void)
{
    g_autoptr(JsonNode) root = json_from_string(
        "[42, 42.0, \"0x2a\", \"18446744073709551615\", \"18446744073709551616\","
        " 18446744073709551616.0, -1, \"-1\", 0.5, \"12px\", null, true]", NULL);
    JsonArray* array = json_node_get_array(root);
    const guint64 valid[] = {42, 42, 42, G_MAXUINT64};
    guint64 value = 0;
    for (guint i = 0; i < G_N_ELEMENTS(valid); i++) {
        g_assert_true(vivid_json_read_uint64(json_array_get_element(array, i), &value));
        g_assert_cmpuint(value, ==, valid[i]);
    }
    for (guint i = G_N_ELEMENTS(valid); i < json_array_get_length(array); i++)
        g_assert_false(vivid_json_read_uint64(json_array_get_element(array, i), &value));
}

int
main(int argc, char** argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/json/quoted-diagnostics", test_quoted_diagnostics);
    g_test_add_func("/json/optional-members", test_optional_members);
    g_test_add_func("/json/unsigned-values", test_unsigned_values);
    return g_test_run();
}
