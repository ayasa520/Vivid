#include "../vivid_route_table.h"

static gboolean
unexpected_reap(gpointer data)
{
    (void)data;
    g_assert_not_reached();
}

static void
test_membership(void)
{
    g_autoptr(GPtrArray) shared = g_ptr_array_new();
    g_autoptr(GPtrArray) single = g_ptr_array_new();
    RenderRoute clone = { .outputs = shared, .clone_route = TRUE };
    RenderRoute independent = { .outputs = single };
    Output first = { 0 }, second = { 0 };

    vivid_route_attach(&clone, &first);
    vivid_route_attach(&clone, &second);
    vivid_route_attach(&clone, &first);
    g_assert_cmpuint(shared->len, ==, 2);
    g_assert_true(g_ptr_array_index(shared, 0) == &first);

    const guint timer = g_timeout_add_seconds(5, unexpected_reap, NULL);
    independent.orphan_reap_source_id = timer;
    vivid_route_attach(&independent, &first);
    g_assert_cmpuint(independent.orphan_reap_source_id, ==, 0);
    g_assert_null(g_main_context_find_source_by_id(NULL, timer));
    g_assert_true(first.route == &independent);
    g_assert_cmpuint(single->len, ==, 1);
    g_assert_cmpuint(shared->len, ==, 1);
    g_assert_true(g_ptr_array_index(shared, 0) == &second);

    vivid_route_detach(&first);
    vivid_route_detach(&second);
    g_assert_null(first.route);
    g_assert_null(second.route);
    g_assert_cmpuint(single->len, ==, 0);
    g_assert_cmpuint(shared->len, ==, 0);
}

static void
test_connector_identity(void)
{
    g_autoptr(GPtrArray) routes = g_ptr_array_new();
    g_autoptr(GPtrArray) outputs = g_ptr_array_new();
    RenderRoute first = { .display_key = "DP-1", .outputs = outputs };
    RenderRoute second = { .display_key = "DP-2" };
    g_ptr_array_add(routes, &first);
    g_ptr_array_add(routes, &second);

    Output a = { .consumer_output_id = 1, .display_key = "DP-1" };
    Output b = { .consumer_output_id = 1, .display_key = "DP-2" };
    vivid_route_attach(&first, &a);
    g_assert_true(vivid_route_find_independent(routes, &a) == &first);
    g_assert_true(vivid_route_find_independent(routes, &b) == &second);
    a.display_key = "DP-2";
    g_assert_true(vivid_route_find_independent(routes, &a) == &second);
    a.display_key = "DP-3";
    g_assert_null(vivid_route_find_independent(routes, &a));
    vivid_route_detach(&a);
}

static void
test_policy_replay(void)
{
    VividProducerConfig config;
    vivid_producer_config_init(&config, NULL);
    config.playback_on_maximize_or_fullscreen = VIVID_PLAYBACK_ACTION_PAUSE_PER_MONITOR;
    g_autoptr(GPtrArray) outputs = g_ptr_array_new();
    Output a = { .output_id = 8, .display_key = "DP-1" };
    Output b = { .output_id = 2, .display_key = "plasma-instance", .reported_display_key = "DP-2" };
    g_ptr_array_add(outputs, &a);
    g_ptr_array_add(outputs, &b);
    g_autoptr(JsonNode) report = json_from_string(
        "{\"displays\":{\"DP-2\":{\"flags\":5}},\"session\":{\"windows\":["
        "{\"displayKey\":\"DP-1\",\"identifiers\":[\"Player\"],\"focused\":true}]}}", NULL);
    JsonObject* state = json_node_get_object(report);
    vivid_window_facts_free(vivid_outputs_evaluate_policy(outputs, &config, state));
    g_assert_false(a.policy.route_pause);
    g_assert_true(b.policy.route_pause);

    config.playback_on_maximize_or_fullscreen = VIVID_PLAYBACK_ACTION_KEEP_RUNNING;
    g_ptr_array_add(config.application_rules, vivid_application_playback_rule_new(
        "player", VIVID_APPLICATION_RULE_CONDITION_FOCUSED, VIVID_PLAYBACK_ACTION_PAUSE_ALL));
    vivid_window_facts_free(vivid_outputs_evaluate_policy(outputs, &config, state));
    g_assert_true(a.policy.global_pause);
    g_assert_false(b.policy.global_pause || b.policy.route_pause);

    a.display_key = "DP-3";
    vivid_window_facts_free(vivid_outputs_evaluate_policy(outputs, &config, state));
    g_assert_false(a.policy.global_pause);
    vivid_producer_config_clear(&config);
}

static void
test_application_rules(void)
{
    VividProducerConfig config;
    vivid_producer_config_init(&config, NULL);
    g_autoptr(GPtrArray) outputs = g_ptr_array_new();
    Output a = { .output_id = 5, .display_key = "DP-1", .monitor_index = 1 };
    Output b = { .output_id = 9, .display_key = "DP-2", .monitor_index = 0 };
    g_ptr_array_add(outputs, &a);
    g_ptr_array_add(outputs, &b);
    g_autoptr(JsonNode) report = json_from_string(
        "{\"displays\":{\"DP-1\":{\"flags\":129},\"HDMI-1\":{\"flags\":8}},"
        "\"session\":{\"applicationIdentifiers\":[\" Player \"],"
        "\"mprisPlayers\":[{\"name\":\" rádio \",\"playbackStatus\":\"Playing\"}],"
        "\"windows\":[{\"monitorIndex\":0,\"identifiers\":[\" Editor \"],\"maximized\":true},"
        "{\"displayKey\":\"DP-1\",\"identifiers\":[\"GAME\"],\"fullscreen\":true}]}}", NULL);
    g_ptr_array_add(config.application_rules, vivid_application_playback_rule_new(
        "PLAYER", VIVID_APPLICATION_RULE_CONDITION_RUNNING, VIVID_PLAYBACK_ACTION_MUTE));
    g_ptr_array_add(config.application_rules, vivid_application_playback_rule_new(
        "RÁDIO", VIVID_APPLICATION_RULE_CONDITION_PLAYING_AUDIO, VIVID_PLAYBACK_ACTION_PAUSE_ALL));
    g_ptr_array_add(config.application_rules, vivid_application_playback_rule_new(
        "editor", VIVID_APPLICATION_RULE_CONDITION_MAXIMIZED, VIVID_PLAYBACK_ACTION_PAUSE_PER_MONITOR));
    g_ptr_array_add(config.application_rules, vivid_application_playback_rule_new(
        "game", VIVID_APPLICATION_RULE_CONDITION_FULLSCREEN, VIVID_PLAYBACK_ACTION_STOP));
    vivid_window_facts_free(vivid_outputs_evaluate_policy(
        outputs, &config, json_node_get_object(report)));
    g_assert_cmpuint(a.window_state_flags, ==, VIVID_WINDOW_FLAG_NON_MINIMIZED);
    g_assert_cmpuint(b.window_state_flags, ==, 0);
    g_assert_true(a.policy.global_mute && b.policy.global_mute);
    g_assert_true(a.policy.global_pause && b.policy.global_pause);
    g_assert_true(!a.policy.route_pause && b.policy.route_pause);
    g_assert_true(a.policy.global_stop && !b.policy.global_stop);
    vivid_producer_config_clear(&config);
}

static void
test_disconnect_policy(void)
{
    g_autoptr(GPtrArray) routes = g_ptr_array_new();
    g_autoptr(GPtrArray) outputs = g_ptr_array_new();
    RenderRoute route = { .outputs = outputs, .clone_route = TRUE };
    g_ptr_array_add(routes, &route);
    Output a = { .policy = { .global_mute = TRUE, .global_stop = TRUE } };
    Output b = { .policy = { .route_pause = TRUE } };
    vivid_route_attach(&route, &a);
    vivid_route_attach(&route, &b);

    VividRoutePolicy policy = vivid_route_update_policy(routes);
    g_assert_true(policy.mute && policy.stop && policy.pause);
    g_assert_true(policy.route_pause_changed);
    vivid_route_detach(&a);
    policy = vivid_route_update_policy(routes);
    g_assert_false(policy.mute || policy.stop);
    g_assert_true(policy.pause && route.policy_paused);
    g_assert_false(policy.route_pause_changed);

    vivid_route_detach(&b);
    policy = vivid_route_update_policy(routes);
    g_assert_false(policy.pause || route.policy_paused);
    g_assert_true(policy.route_pause_changed);

    route.clone_route = FALSE;
    vivid_route_attach(&route, &b);
    policy = vivid_route_update_policy(routes);
    g_assert_false(policy.pause);
    g_assert_true(route.policy_paused);
    vivid_route_detach(&b);
    policy = vivid_route_update_policy(routes);
    g_assert_false(policy.pause || route.policy_paused);
    g_assert_true(policy.route_pause_changed);
}

int
main(int argc, char** argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/routes/membership", test_membership);
    g_test_add_func("/routes/connector-identity", test_connector_identity);
    g_test_add_func("/routes/policy-replay", test_policy_replay);
    g_test_add_func("/routes/application-rules", test_application_rules);
    g_test_add_func("/routes/disconnect-policy", test_disconnect_policy);
    return g_test_run();
}
