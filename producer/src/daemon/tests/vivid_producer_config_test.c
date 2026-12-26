#include "../vivid_producer_config.h"
#include "../../protocol/vivid_display_protocol.h"

static void
test_display_policy_round_trip(void)
{
    VividProducerConfig config;
    vivid_producer_config_init(&config, NULL);
    g_autoptr(JsonNode) patch = json_from_string(
        "{\"playback-on-focus\":1,\"per-output-projects\":{"
        "\"DP-1\":{\"auto-policy\":{\"playback-on-maximize-or-fullscreen\":0,"
        "\"playback-on-battery\":4}},\"DP-2\":{\"mute\":true}}}", NULL);
    g_assert_true(vivid_producer_config_apply_control(
        &config, VIVID_DISPLAY_CONTROL_SET_STATE, json_node_get_object(patch), NULL));

    g_autofree gchar* saved = vivid_producer_config_to_json(&config);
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
        &config, VIVID_DISPLAY_CONTROL_SET_STATE, global, NULL));
    VividAutoPolicy effective;
    vivid_producer_config_effective_auto_policy(&config, "DP-1", &effective);
    g_assert_cmpint(effective.playback_on_focus, ==, VIVID_PLAYBACK_ACTION_MUTE);
    g_assert_cmpint(effective.playback_on_maximize_or_fullscreen, ==,
                    VIVID_PLAYBACK_ACTION_KEEP_RUNNING);
    g_assert_cmpint(effective.playback_on_battery, ==, VIVID_PLAYBACK_ACTION_STOP);
    vivid_producer_config_clear(&config);
}

int
main(int argc, char** argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/config/display-policy-round-trip", test_display_policy_round_trip);
    return g_test_run();
}
