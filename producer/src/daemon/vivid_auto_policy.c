#include "vivid_auto_policy.h"

#include <string.h>

VividAutoAction
vivid_playback_action_to_auto_action(VividPlaybackAction action)
{
    switch (action) {
    case VIVID_PLAYBACK_ACTION_MUTE:
        return VIVID_AUTO_ACTION_MUTE;
    case VIVID_PLAYBACK_ACTION_PAUSE_PER_MONITOR:
    case VIVID_PLAYBACK_ACTION_PAUSE_ALL:
        return VIVID_AUTO_ACTION_PAUSE;
    case VIVID_PLAYBACK_ACTION_STOP:
        return VIVID_AUTO_ACTION_STOP;
    case VIVID_PLAYBACK_ACTION_KEEP_RUNNING:
    default:
        return VIVID_AUTO_ACTION_NONE;
    }
}

VividAutoAction
vivid_auto_action_max(VividAutoAction left, VividAutoAction right)
{
    return (VividAutoAction)MAX((gint)left, (gint)right);
}

VividAutoAction
vivid_auto_action_min(VividAutoAction left, VividAutoAction right)
{
    return (VividAutoAction)MIN((gint)left, (gint)right);
}

void
vivid_auto_policy_contribution_clear(VividPolicyContribution* contribution)
{
    if (!contribution)
        return;

    memset(contribution, 0, sizeof(*contribution));
}

void
vivid_auto_policy_apply_playback_action(VividPlaybackAction    action,
                                        VividPolicyContribution* contribution)
{
    if (!contribution)
        return;

    contribution->action = vivid_auto_action_max(
        contribution->action,
        vivid_playback_action_to_auto_action(action));

    switch (action) {
    case VIVID_PLAYBACK_ACTION_MUTE:
        contribution->global_mute = TRUE;
        break;
    case VIVID_PLAYBACK_ACTION_PAUSE_PER_MONITOR:
        contribution->route_pause = TRUE;
        break;
    case VIVID_PLAYBACK_ACTION_PAUSE_ALL:
        contribution->global_pause = TRUE;
        break;
    case VIVID_PLAYBACK_ACTION_STOP:
        contribution->global_stop = TRUE;
        break;
    case VIVID_PLAYBACK_ACTION_KEEP_RUNNING:
    default:
        break;
    }
}

static void
auto_policy_contribute_from_flags(const VividAutoPolicy*     effective,
                                  guint32                    flags,
                                  VividPolicyContribution*   contribution)
{
    if (!effective || !contribution)
        return;

    if ((flags & VIVID_WINDOW_STATE_FLAG_MAXIMIZED) ||
        (flags & VIVID_WINDOW_STATE_FLAG_FULLSCREEN)) {
        vivid_auto_policy_apply_playback_action(
            effective->playback_on_maximize_or_fullscreen,
            contribution);
    }

    if (flags & VIVID_WINDOW_STATE_FLAG_FOCUSED) {
        vivid_auto_policy_apply_playback_action(effective->playback_on_focus,
                                                contribution);
    }
}

static void
auto_policy_contribute_session_overlay(const VividAutoPolicy*   effective,
                                       const VividSessionFacts* session,
                                       VividPolicyContribution* contribution)
{
    if (!effective || !session || !contribution)
        return;

    if (session->on_battery) {
        vivid_auto_policy_apply_playback_action(effective->playback_on_battery,
                                                contribution);
    }

    if (session->mpris_playing) {
        vivid_auto_policy_apply_playback_action(effective->playback_on_audio,
                                                contribution);
    }
}

static gboolean
application_rule_matches(const VividApplicationPlaybackRule* rule,
                         const VividSessionFacts* session,
                         guint32 output_id)
{
    const gchar* identifier = rule->identifier;
    if (rule->condition == VIVID_APPLICATION_RULE_CONDITION_RUNNING) {
        return session->application_identifiers &&
            g_ptr_array_find_with_equal_func(session->application_identifiers,
                                             identifier, g_str_equal, NULL);
    }
    if (rule->condition == VIVID_APPLICATION_RULE_CONDITION_PLAYING_AUDIO) {
        for (guint i = 0; session->mpris_players && i < session->mpris_players->len; i++) {
            const VividMprisPlayerFact* player = g_ptr_array_index(session->mpris_players, i);
            if (player->playing && g_strcmp0(player->name, identifier) == 0)
                return TRUE;
        }
        return FALSE;
    }

    for (guint i = 0; session->windows && i < session->windows->len; i++) {
        const VividWindowFact* window = g_ptr_array_index(session->windows, i);
        if (window->output_id != output_id)
            continue;
        const gboolean matched =
            (rule->condition == VIVID_APPLICATION_RULE_CONDITION_FOCUSED && window->focused) ||
            (rule->condition == VIVID_APPLICATION_RULE_CONDITION_MAXIMIZED && window->maximized) ||
            (rule->condition == VIVID_APPLICATION_RULE_CONDITION_FULLSCREEN && window->fullscreen);
        if (matched && g_ptr_array_find_with_equal_func(window->identifiers, identifier, g_str_equal, NULL))
            return TRUE;
    }
    return FALSE;
}

VividPolicyContribution
vivid_auto_policy_evaluate(const VividAutoPolicy*        effective,
                           const GPtrArray*              app_rules,
                           const VividOutputWindowFacts* output_facts,
                           const VividSessionFacts*      session)
{
    VividPolicyContribution contribution;
    vivid_auto_policy_contribution_clear(&contribution);

    if (!effective || !output_facts)
        return contribution;

    auto_policy_contribute_from_flags(effective,
                                      output_facts->flags,
                                      &contribution);
    if (session)
        auto_policy_contribute_session_overlay(effective, session, &contribution);
    for (guint i = 0; session && app_rules && i < app_rules->len; i++) {
        const VividApplicationPlaybackRule* rule = g_ptr_array_index(app_rules, i);
        if (application_rule_matches(rule, session, output_facts->output_id))
            vivid_auto_policy_apply_playback_action(rule->playback, &contribution);
    }

    return contribution;
}
