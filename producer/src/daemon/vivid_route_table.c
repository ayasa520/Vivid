#include "vivid_route_table.h"

RenderRoute*
vivid_route_find_independent(const GPtrArray* routes, const Output* output)
{
    /* Consumer IDs are connection-local. The display key identifies the
     * configured wallpaper across connections and monitor reordering. */
    RenderRoute* current = output->route;
    if (current && !current->clone_route &&
        g_strcmp0(current->display_key, output->display_key) == 0)
        return current;

    for (guint i = 0; i < routes->len; i++) {
        RenderRoute* route = g_ptr_array_index(routes, i);
        if (!route->clone_route && g_strcmp0(route->display_key, output->display_key) == 0)
            return route;
    }
    return NULL;
}

void
vivid_route_detach(Output* output)
{
    if (!output->route)
        return;

    g_ptr_array_remove(output->route->outputs, output);
    output->route = NULL;
}

void
vivid_route_attach(RenderRoute* route, Output* output)
{
    if (output->route == route)
        return;

    vivid_route_detach(output);
    g_clear_handle_id(&route->orphan_reap_source_id, g_source_remove);
    g_ptr_array_add(route->outputs, output);
    output->route = route;
}

VividWindowFacts*
vivid_outputs_evaluate_policy(const GPtrArray*           outputs,
                              const VividProducerConfig* config,
                              JsonObject*                report)
{
    if (!report || outputs->len == 0)
        return NULL;

    g_autofree VividOutputIndexEntry* entries = g_new(VividOutputIndexEntry, outputs->len);
    for (guint i = 0; i < outputs->len; i++) {
        const Output* output = g_ptr_array_index(outputs, i);
        entries[i] = (VividOutputIndexEntry) {
            .monitor_index = output->monitor_index,
            .output_id = output->output_id,
            .display_key = output->reported_display_key
                ? output->reported_display_key : output->display_key,
        };
    }

    /* The parser returns one entry per output in input order, including
     * zero flags for displays omitted from the current report. */
    VividWindowFacts* facts = vivid_window_facts_parse(
        report, entries, outputs->len, config->application_rules->len > 0);
    for (guint i = 0; i < outputs->len; i++) {
        Output* output = g_ptr_array_index(outputs, i);
        const VividOutputWindowFacts* state =
            &g_array_index(facts->outputs, VividOutputWindowFacts, i);
        VividAutoPolicy effective;
        vivid_producer_config_effective_auto_policy(config, output->display_key, &effective);
        output->window_state_flags = state->flags;
        output->policy = vivid_auto_policy_evaluate(&effective, config->application_rules,
                                                    state, &facts->session);
    }
    return facts;
}

VividRoutePolicy
vivid_route_update_policy(const GPtrArray* routes)
{
    VividRoutePolicy policy = { 0 };
    /* Pause-per-monitor affects the whole shared renderer on a clone. Gather
     * global decisions first so route order cannot affect the result. */
    for (guint i = 0; i < routes->len; i++) {
        const RenderRoute* route = g_ptr_array_index(routes, i);
        for (guint j = 0; j < route->outputs->len; j++) {
            const Output* output = g_ptr_array_index(route->outputs, j);
            policy.mute |= output->policy.global_mute;
            policy.stop |= output->policy.global_stop;
            policy.pause |= output->policy.global_pause ||
                (route->clone_route && output->policy.route_pause);
        }
    }

    for (guint i = 0; i < routes->len; i++) {
        RenderRoute* route = g_ptr_array_index(routes, i);
        gboolean paused = policy.pause;
        VividAutoAction action = VIVID_AUTO_ACTION_NONE;
        for (guint j = 0; j < route->outputs->len; j++) {
            const Output* output = g_ptr_array_index(route->outputs, j);
            action = MAX(action, output->policy.action);
            paused |= output->policy.route_pause;
        }
        policy.route_pause_changed |= route->policy_paused != paused;
        route->policy_paused = paused;
        route->synthesized_action = action;
    }
    return policy;
}
