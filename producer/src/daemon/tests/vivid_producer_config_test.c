#include "../vivid_producer_config.h"
#include "../../protocol/vivid_display_protocol.h"

static void
test_display_policy_round_trip(void)
{
    VividProducerConfig config;
    VividConfigChanges changes;
    vivid_producer_config_init(&config, NULL);
    g_autoptr(JsonNode) patch = json_from_string(
        "{\"playback-on-focus\":1,\"per-output-projects\":{"
        "\"DP-1\":{\"auto-policy\":{\"playback-on-maximize-or-fullscreen\":0,"
        "\"playback-on-battery\":4}},\"DP-2\":{\"mute\":true}}}", NULL);
    g_assert_true(vivid_producer_config_apply_control(
        &config, VIVID_DISPLAY_CONTROL_SET_STATE, json_node_get_object(patch), &changes, NULL));

    g_autoptr(JsonNode) snapshot = vivid_producer_config_snapshot(&config);
    g_autofree gchar* saved = json_to_string(snapshot, FALSE);
    g_autoptr(JsonNode) root = json_from_string(saved, NULL);
    JsonObject* global = json_object_get_object_member(json_node_get_object(root), "global");
    JsonObject* projects = json_object_get_object_member(global, "per-output-projects");
    JsonObject* display = json_object_get_object_member(projects, "DP-1");
    JsonObject* policy = json_object_get_object_member(display, "auto-policy");
    g_assert_cmpuint(json_object_get_size(policy), ==, 2);
    g_assert_false(json_object_has_member(json_object_get_object_member(projects, "DP-2"),
                                          "auto-policy"));

    vivid_producer_config_reset_defaults(&config);
    g_assert_true(vivid_producer_config_apply_control(
        &config, VIVID_DISPLAY_CONTROL_SET_STATE, global, &changes, NULL));
    VividAutoPolicy effective;
    vivid_producer_config_effective_auto_policy(&config, "DP-1", &effective);
    g_assert_cmpint(effective.playback_on_focus, ==, VIVID_PLAYBACK_ACTION_MUTE);
    g_assert_cmpint(effective.playback_on_maximize_or_fullscreen, ==,
                    VIVID_PLAYBACK_ACTION_KEEP_RUNNING);
    g_assert_cmpint(effective.playback_on_battery, ==, VIVID_PLAYBACK_ACTION_STOP);
    vivid_producer_config_clear(&config);
}

static void
test_display_project(void)
{
    VividProducerConfig config;
    vivid_producer_config_init(&config, NULL);
    VividConfigChanges changes;
    g_autoptr(JsonNode) patch = json_from_string(
        "{\"perOutputProjects\":{\"DP-1\":{\"projectPath\":\"one\",\"contentFit\":\"2\","
        "\"savedProjects\":{\"one\":{\"userProperties\":{\"speed\":4}},"
        "\"two\":{\"user-properties\":{\"speed\":5}}}},\"DP-2\":{\"project-path\":\"one\"}}}", NULL);
    g_assert_true(vivid_producer_config_apply_control(
        &config, VIVID_DISPLAY_CONTROL_SET_STATE, json_node_get_object(patch), &changes, NULL));
    const VividDisplayPrefs* first = vivid_producer_config_display_prefs(&config, "DP-1");
    const VividDisplayPrefs* second = vivid_producer_config_display_prefs(&config, "DP-2");
    g_assert_cmpstr(vivid_display_prefs_project_path(first), ==, "one");
    g_assert_cmpint(vivid_display_prefs_content_fit(first), ==, 2);
    g_autofree gchar* properties = vivid_display_prefs_user_properties_json(first);
    g_assert_cmpstr(properties, ==, "{\"speed\":4}");
    g_assert_null(vivid_display_prefs_user_properties_json(second));
    g_assert_cmpint(vivid_display_prefs_content_fit(second), ==, VIVID_DISPLAY_PREFS_UNSET);
    g_autoptr(JsonNode) snapshot = vivid_producer_config_snapshot(&config);
    vivid_producer_config_clear(&config);

    JsonObject* global = json_object_get_object_member(json_node_get_object(snapshot), "global");
    JsonObject* projects = json_object_get_object_member(global, "per-output-projects");
    JsonObject* display = json_object_get_object_member(projects, "DP-1");
    JsonObject* saved = json_object_get_object_member(display, "saved-projects");
    g_assert_cmpuint(json_object_get_size(saved), ==, 2);
    JsonObject* other = json_object_get_object_member(saved, "two");
    JsonObject* values = json_object_get_object_member(other, "user-properties");
    g_assert_cmpint(json_object_get_int_member(values, "speed"), ==, 5);
}

static void
test_output_changes(void)
{
    VividProducerConfig config;
    vivid_producer_config_init(&config, NULL);
    const struct {
        const gchar* patch;
        gboolean rebind;
        gboolean device;
    } steps[] = {
        {"{\"perOutputProjects\":{\"DP-1\":{\"projectPath\":\"a\"}}}", TRUE, FALSE},
        {"{\"per-output-projects\":{\"DP-1\":{\"project-path\":\"a\",\"rotation\":1}}}", FALSE, FALSE},
        {"{\"perOutputProjects\":{\"DP-1\":{\"projectPath\":\"a\",\"contentFit\":2}}}", TRUE, FALSE},
        {"{\"perOutputProjects\":{}}", TRUE, FALSE},
        {"{\"perOutputProjects\":{\"DP-2\":{\"mute\":true}}}", FALSE, FALSE},
        {"{\"multiDisplayMode\":\"independent\",\"primaryDisplayKey\":\"DP-2\"}", TRUE, FALSE},
        {"{\"primary-display-key\":\"DP-2\",\"currentConfigDisplayKey\":\"DP-1\"}", FALSE, FALSE},
        {"{\"primary-display-key\":\"DP-1\"}", TRUE, FALSE},
        {"{\"contentFit\":3}", TRUE, FALSE},
        {"{\"renderDevice\":\"\"}", FALSE, FALSE},
        {"{\"renderDevice\":\"gpu\"}", FALSE, TRUE},
        {"{\"resetDefaults\":true}", TRUE, TRUE},
    };
    for (guint i = 0; i < G_N_ELEMENTS(steps); i++) {
        g_autoptr(JsonNode) patch = json_from_string(steps[i].patch, NULL);
        VividConfigChanges changes;
        g_assert_true(vivid_producer_config_apply_control(
            &config, VIVID_DISPLAY_CONTROL_SET_STATE, json_node_get_object(patch), &changes, NULL));
        g_assert_cmpint(changes.rebind_outputs, ==, steps[i].rebind);
        g_assert_cmpint(changes.render_device_changed, ==, steps[i].device);
    }
    vivid_producer_config_clear(&config);
}

int
main(int argc, char** argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/config/display-policy-round-trip", test_display_policy_round_trip);
    g_test_add_func("/config/display-project", test_display_project);
    g_test_add_func("/config/output-changes", test_output_changes);
    return g_test_run();
}
