#include "vivid_producer_config.h"
#include "vivid_json.h"
#include "vivid_producer_config_schema.h"

#include "../protocol/vivid_display_protocol.h"
#include "../renderer_api/vivid_upscale_status.h"

#include <errno.h>
#include <string.h>

/*
 * SET_STATE schema: kebab-case is the canonical disk spelling; camel_key is the
 * accepted protocol alias. Unknown members log a warning; a type mismatch rejects
 * the entire patch. Table is generated from vivid_display_v1.toml.
 */
static gchar*
default_config_path(void)
{
    return g_build_filename(g_get_user_config_dir(),
                            "vivid-producer",
                            "config-v1.json",
                            NULL);
}

static gint
json_get_int_clamped(JsonObject* object,
                     const gchar* member,
                     gint         fallback,
                     gint         min_value,
                     gint         max_value)
{
    if (!object || !json_object_has_member(object, member))
        return fallback;

    JsonNode* node = json_object_get_member(object, member);
    if (!node || json_node_get_node_type(node) != JSON_NODE_VALUE)
        return fallback;

    const GType value_type = json_node_get_value_type(node);
    if (value_type == G_TYPE_INT64)
        return CLAMP((gint)json_node_get_int(node), min_value, max_value);
    if (value_type == G_TYPE_DOUBLE)
        return CLAMP((gint)json_node_get_double(node), min_value, max_value);
    if (value_type == G_TYPE_STRING) {
        const gchar* text = json_node_get_string(node);
        if (!text)
            return fallback;

        gchar* end = NULL;
        const gint64 parsed = g_ascii_strtoll(text, &end, 10);
        if (end == text)
            return fallback;
        while (end && g_ascii_isspace(*end))
            end++;
        if (end && *end != '\0')
            return fallback;
        return CLAMP((gint)parsed, min_value, max_value);
    }

    return fallback;
}

static void
load_wallpaper_transition(VividProducerConfig* config, JsonObject* settings)
{
    config->wallpaper_transition = json_get_int_clamped(
        settings, "wallpaper-transition", config->wallpaper_transition,
        VIVID_TRANSITION_NONE, VIVID_TRANSITION_RANDOM);
    config->wallpaper_transition_duration_ms = json_get_int_clamped(
        settings, "wallpaper-transition-duration", config->wallpaper_transition_duration_ms, 100, 3000);
}

static gboolean
replace_string(gchar** target, const gchar* value)
{
    const gchar* next = value ? value : "";
    if (g_strcmp0(*target, next) == 0)
        return FALSE;
    g_free(*target);
    *target = g_strdup(next);
    return TRUE;
}

static const gchar*
normalize_multi_display_mode(const gchar* value)
{
    if (g_strcmp0(value, "independent") == 0)
        return "independent";
    return "clone";
}

static VividPlaybackAction
normalize_playback_action(gint value, VividPlaybackAction fallback)
{
    if (value < VIVID_PLAYBACK_ACTION_KEEP_RUNNING ||
        value > VIVID_PLAYBACK_ACTION_STOP)
        return fallback;
    return (VividPlaybackAction)value;
}

static VividPlaybackAction
json_get_playback_action(JsonObject*         object,
                         const gchar*        member,
                         VividPlaybackAction fallback,
                         VividPlaybackAction max_value)
{
    return normalize_playback_action(
        json_get_int_clamped(object, member, (gint)fallback, 0, (gint)max_value),
        fallback);
}

static VividApplicationRuleCondition
normalize_application_rule_condition(gint value,
                                     VividApplicationRuleCondition fallback)
{
    if (value < VIVID_APPLICATION_RULE_CONDITION_RUNNING ||
        value > VIVID_APPLICATION_RULE_CONDITION_PLAYING_AUDIO)
        return fallback;
    return (VividApplicationRuleCondition)value;
}

static VividApplicationRuleCondition
json_get_application_rule_condition(JsonObject*                    object,
                                    const gchar*                   member,
                                    VividApplicationRuleCondition  fallback)
{
    return normalize_application_rule_condition(
        json_get_int_clamped(object,
                             member,
                             (gint)fallback,
                             VIVID_APPLICATION_RULE_CONDITION_RUNNING,
                             VIVID_APPLICATION_RULE_CONDITION_PLAYING_AUDIO),
        fallback);
}

static void
ensure_config_runtime_containers(VividProducerConfig* config)
{
    if (!config->application_rules)
        config->application_rules =
            g_ptr_array_new_with_free_func(vivid_application_playback_rule_free);
    if (!config->display_prefs)
        config->display_prefs =
            g_hash_table_new_full(g_str_hash,
                                  g_str_equal,
                                  g_free,
                                  (GDestroyNotify)vivid_display_prefs_free);
}

static void
replace_saved_projects(VividDisplayPrefs* prefs, JsonObject* source)
{
    if (!prefs)
        return;

    g_clear_pointer(&prefs->saved_projects, json_object_unref);
    prefs->saved_projects = json_object_new();
    if (!source)
        return;

    GList* project_paths = json_object_get_members(source);
    for (GList* iter = project_paths; iter; iter = iter->next) {
        const gchar* project_path = iter->data;
        JsonNode*    node = json_object_get_member(source, project_path);
        if (!project_path || !*project_path || !node)
            continue;

        json_object_set_member(prefs->saved_projects,
                               project_path,
                               json_node_copy(node));
    }
    g_list_free(project_paths);
}

static void
json_object_move_member(JsonObject* destination,
                        JsonObject* source,
                        const gchar* member)
{
    if (!destination || !source || !member || !json_object_has_member(source, member))
        return;

    JsonNode* node = json_object_get_member(source, member);
    if (!node)
        return;

    json_object_set_member(destination, member, json_node_copy(node));
}

static void
vivid_auto_policy_clear(VividAutoPolicy* policy)
{
    if (!policy)
        return;
    memset(policy, 0, sizeof(*policy));
}

void
vivid_producer_config_effective_auto_policy(const VividProducerConfig* config,
                                            const gchar*               display_key,
                                            VividAutoPolicy*           out)
{
    if (!config || !out)
        return;

    vivid_auto_policy_clear(out);
    out->has_playback_on_focus = TRUE;
    out->playback_on_focus = config->playback_on_focus;
    out->has_playback_on_maximize_or_fullscreen = TRUE;
    out->playback_on_maximize_or_fullscreen =
        config->playback_on_maximize_or_fullscreen;
    out->has_playback_on_audio = TRUE;
    out->playback_on_audio = config->playback_on_audio;
    out->has_playback_on_battery = TRUE;
    out->playback_on_battery = config->playback_on_battery;

    const VividDisplayPrefs* prefs =
        vivid_producer_config_display_prefs(config, display_key);
    if (!prefs)
        return;

    if (prefs->auto_policy.has_playback_on_focus)
        out->playback_on_focus = prefs->auto_policy.playback_on_focus;
    if (prefs->auto_policy.has_playback_on_maximize_or_fullscreen)
        out->playback_on_maximize_or_fullscreen =
            prefs->auto_policy.playback_on_maximize_or_fullscreen;
    if (prefs->auto_policy.has_playback_on_audio)
        out->playback_on_audio = prefs->auto_policy.playback_on_audio;
    if (prefs->auto_policy.has_playback_on_battery)
        out->playback_on_battery = prefs->auto_policy.playback_on_battery;
}

static gboolean
vivid_auto_policy_is_empty(const VividAutoPolicy* policy)
{
    if (!policy)
        return TRUE;

    return !policy->has_playback_on_focus &&
        !policy->has_playback_on_maximize_or_fullscreen &&
        !policy->has_playback_on_audio &&
        !policy->has_playback_on_battery;
}

static void
vivid_auto_policy_load(VividAutoPolicy* policy, JsonObject* object)
{
    vivid_auto_policy_clear(policy);
    if (!policy || !object || !json_object_has_member(object, "auto-policy"))
        return;

    JsonObject* auto_policy = json_object_get_object_member(object, "auto-policy");
    if (!auto_policy)
        return;

    if (json_object_has_member(auto_policy, "playback-on-focus")) {
        policy->has_playback_on_focus = TRUE;
        policy->playback_on_focus =
            json_get_playback_action(auto_policy,
                                     "playback-on-focus",
                                     VIVID_PLAYBACK_ACTION_KEEP_RUNNING,
                                     VIVID_PLAYBACK_ACTION_STOP);
    }
    if (json_object_has_member(auto_policy, "playback-on-maximize-or-fullscreen")) {
        policy->has_playback_on_maximize_or_fullscreen = TRUE;
        policy->playback_on_maximize_or_fullscreen =
            json_get_playback_action(auto_policy,
                                     "playback-on-maximize-or-fullscreen",
                                     VIVID_PLAYBACK_ACTION_KEEP_RUNNING,
                                     VIVID_PLAYBACK_ACTION_STOP);
    }
    if (json_object_has_member(auto_policy, "playback-on-audio")) {
        policy->has_playback_on_audio = TRUE;
        policy->playback_on_audio =
            json_get_playback_action(auto_policy,
                                     "playback-on-audio",
                                     VIVID_PLAYBACK_ACTION_KEEP_RUNNING,
                                     VIVID_PLAYBACK_ACTION_STOP);
    }
    if (json_object_has_member(auto_policy, "playback-on-battery")) {
        policy->has_playback_on_battery = TRUE;
        policy->playback_on_battery =
            json_get_playback_action(auto_policy,
                                     "playback-on-battery",
                                     VIVID_PLAYBACK_ACTION_KEEP_RUNNING,
                                     VIVID_PLAYBACK_ACTION_STOP);
    }
}

static void
vivid_auto_policy_save(JsonObject* entry, const VividAutoPolicy* policy)
{
    if (vivid_auto_policy_is_empty(policy))
        return;

    JsonObject* overrides = json_object_new();
    if (policy->has_playback_on_focus)
        json_object_set_int_member(overrides, "playback-on-focus", policy->playback_on_focus);
    if (policy->has_playback_on_maximize_or_fullscreen)
        json_object_set_int_member(overrides, "playback-on-maximize-or-fullscreen",
                                   policy->playback_on_maximize_or_fullscreen);
    if (policy->has_playback_on_audio)
        json_object_set_int_member(overrides, "playback-on-audio", policy->playback_on_audio);
    if (policy->has_playback_on_battery)
        json_object_set_int_member(overrides, "playback-on-battery", policy->playback_on_battery);
    json_object_set_object_member(entry, "auto-policy", overrides);
}

VividDisplayPrefs*
vivid_display_prefs_new(void)
{
    VividDisplayPrefs* prefs = g_new0(VividDisplayPrefs, 1);
    prefs->project = json_object_new();
    prefs->saved_projects = json_object_new();
    prefs->fillmode = VIVID_DISPLAY_PREFS_UNSET;
    prefs->location = VIVID_DISPLAY_PREFS_UNSET;
    prefs->rotation = VIVID_DISPLAY_PREFS_UNSET;
    vivid_auto_policy_clear(&prefs->auto_policy);
    return prefs;
}

void
vivid_display_prefs_free(VividDisplayPrefs* prefs)
{
    if (!prefs)
        return;

    if (prefs->project)
        json_object_unref(prefs->project);
    g_clear_pointer(&prefs->saved_projects, json_object_unref);
    g_free(prefs->alias);
    g_free(prefs);
}

static gboolean
display_prefs_project_is_empty(const VividDisplayPrefs* prefs)
{
    if (!prefs || !prefs->project)
        return TRUE;

    if (*vivid_display_prefs_project_path(prefs))
        return FALSE;

    if (json_object_has_member(prefs->project, "type"))
        return FALSE;
    if (json_object_has_member(prefs->project, "content-fit"))
        return FALSE;
    if (json_object_has_member(prefs->project, "mute"))
        return FALSE;

    return TRUE;
}

gboolean
vivid_display_prefs_is_empty(const VividDisplayPrefs* prefs)
{
    if (!prefs)
        return TRUE;

    if (prefs->saved_projects && json_object_get_size(prefs->saved_projects) > 0)
        return FALSE;

    return display_prefs_project_is_empty(prefs) &&
        prefs->fillmode == VIVID_DISPLAY_PREFS_UNSET &&
        prefs->location == VIVID_DISPLAY_PREFS_UNSET &&
        prefs->rotation == VIVID_DISPLAY_PREFS_UNSET &&
        vivid_auto_policy_is_empty(&prefs->auto_policy) &&
        (!prefs->alias || !*prefs->alias);
}

static void
project_move_alias(JsonObject*  project,
                   JsonObject*  entry,
                   const gchar* kebab_key,
                   const gchar* camel_key)
{
    if (!project || !entry)
        return;

    if (json_object_has_member(entry, kebab_key)) {
        json_object_move_member(project, entry, kebab_key);
        return;
    }

    if (camel_key && json_object_has_member(entry, camel_key)) {
        JsonNode* node = json_object_get_member(entry, camel_key);
        if (node)
            json_object_set_member(project, kebab_key, json_node_copy(node));
    }
}

static VividDisplayPrefs*
display_prefs_from_json_object(JsonObject* entry)
{
    VividDisplayPrefs* prefs = vivid_display_prefs_new();
    if (!entry)
        return prefs;

    project_move_alias(prefs->project, entry, "project-path", "projectPath");
    project_move_alias(prefs->project, entry, "project-type", "projectType");
    project_move_alias(prefs->project, entry, "type", NULL);
    project_move_alias(prefs->project, entry, "content-fit", "contentFit");
    if (json_object_has_member(entry, "mute"))
        json_object_move_member(prefs->project, entry, "mute");
    else if (json_object_has_member(entry, "muted")) {
        JsonNode* node = json_object_get_member(entry, "muted");
        if (node)
            json_object_set_member(prefs->project, "mute", json_node_copy(node));
    }

    if (json_object_has_member(entry, "fillmode"))
        prefs->fillmode =
            json_get_int_clamped(entry, "fillmode", VIVID_DISPLAY_PREFS_UNSET, 0, 3);
    if (json_object_has_member(entry, "location"))
        prefs->location =
            json_get_int_clamped(entry, "location", VIVID_DISPLAY_PREFS_UNSET, 0, 8);
    if (json_object_has_member(entry, "rotation"))
        prefs->rotation =
            json_get_int_clamped(entry, "rotation", VIVID_DISPLAY_PREFS_UNSET, 0, 3);
    if (json_object_has_member(entry, "alias"))
        replace_string(&prefs->alias, vivid_json_get_string(entry, "alias", ""));

    if (json_object_has_member(entry, "saved-projects"))
        replace_saved_projects(prefs,
                               json_object_get_object_member(entry, "saved-projects"));
    else if (json_object_has_member(entry, "savedProjects"))
        replace_saved_projects(prefs,
                               json_object_get_object_member(entry, "savedProjects"));
    else
        replace_saved_projects(prefs, NULL);

    vivid_auto_policy_load(&prefs->auto_policy, entry);
    return prefs;
}

static JsonObject*
display_prefs_to_json_object(const VividDisplayPrefs* prefs)
{
    JsonObject* entry = json_object_new();
    if (!prefs)
        return entry;

    GList* members = json_object_get_members(prefs->project);
    for (GList* iter = members; iter; iter = iter->next) {
        const gchar* member = iter->data;
        if (g_strcmp0(member, "user-properties") == 0 ||
            g_strcmp0(member, "userProperties") == 0)
            continue;
        JsonNode* node = json_object_get_member(prefs->project, member);
        if (node)
            json_object_set_member(entry, member, json_node_copy(node));
    }
    g_list_free(members);

    if (prefs->fillmode != VIVID_DISPLAY_PREFS_UNSET)
        json_object_set_int_member(entry, "fillmode", prefs->fillmode);
    if (prefs->location != VIVID_DISPLAY_PREFS_UNSET)
        json_object_set_int_member(entry, "location", prefs->location);
    if (prefs->rotation != VIVID_DISPLAY_PREFS_UNSET)
        json_object_set_int_member(entry, "rotation", prefs->rotation);
    if (prefs->alias && *prefs->alias)
        json_object_set_string_member(entry, "alias", prefs->alias);

    /* Saved projects are normalized on input and replaced as a whole.
     * Snapshots can retain that object until serialization is complete. */
    if (prefs->saved_projects && json_object_get_size(prefs->saved_projects) > 0)
        json_object_set_object_member(entry, "saved-projects", json_object_ref(prefs->saved_projects));

    vivid_auto_policy_save(entry, &prefs->auto_policy);
    return entry;
}

static void
config_replace_display_prefs_from_object(VividProducerConfig* config,
                                         JsonObject*          projects)
{
    ensure_config_runtime_containers(config);
    g_hash_table_remove_all(config->display_prefs);
    if (!projects)
        return;

    GList* members = json_object_get_members(projects);
    for (GList* iter = members; iter; iter = iter->next) {
        const gchar* display_key = iter->data;
        JsonObject* entry = json_object_get_object_member(projects, display_key);
        if (!display_key || !*display_key || !entry)
            continue;

        VividDisplayPrefs* prefs = display_prefs_from_json_object(entry);
        if (vivid_display_prefs_is_empty(prefs)) {
            vivid_display_prefs_free(prefs);
            continue;
        }

        g_hash_table_insert(config->display_prefs,
                            g_strdup(display_key),
                            prefs);
    }
    g_list_free(members);
}

const VividDisplayPrefs*
vivid_producer_config_display_prefs(const VividProducerConfig* config,
                                    const gchar*               display_key)
{
    if (!config || !display_key || !*display_key || !config->display_prefs)
        return NULL;

    return g_hash_table_lookup(config->display_prefs, display_key);
}

const gchar*
vivid_display_prefs_project_path(const VividDisplayPrefs* prefs)
{
    return prefs ? vivid_json_get_string(prefs->project, "project-path", "") : "";
}

void
vivid_producer_config_select_project(VividProducerConfig* config, const gchar* display_key,
                                     const gchar* path, const gchar* type)
{
    VividDisplayPrefs* prefs = g_hash_table_lookup(config->display_prefs, display_key);
    if (!prefs) {
        prefs = vivid_display_prefs_new();
        g_hash_table_insert(config->display_prefs, g_strdup(display_key), prefs);
    }
    /* Rotation changes only the pointer to the current project. In particular,
     * browsing a large library must not create a saved override for every item. */
    json_object_set_string_member(prefs->project, "project-path", path);
    json_object_set_string_member(prefs->project, "project-type", type);
}

static JsonObject*
display_prefs_saved_project(const VividDisplayPrefs* prefs)
{
    const gchar* path = vivid_display_prefs_project_path(prefs);
    if (!*path)
        return NULL;
    JsonNode* node = json_object_get_member(prefs->saved_projects, path);
    return node && JSON_NODE_HOLDS_OBJECT(node) ? json_node_get_object(node) : NULL;
}

gint
vivid_display_prefs_content_fit(const VividDisplayPrefs* prefs)
{
    if (!prefs)
        return VIVID_DISPLAY_PREFS_UNSET;
    const gint fallback = json_get_int_clamped(
        prefs->project, "content-fit", VIVID_DISPLAY_PREFS_UNSET, 1, 3);
    return json_get_int_clamped(display_prefs_saved_project(prefs), "content-fit", fallback, 1, 3);
}

static void
apply_upscale_settings(VividProducerConfig* config, JsonObject* settings)
{
    config->video_upscale = json_get_int_clamped(
        settings, "video-upscale", config->video_upscale, 0, VIVID_UPSCALE_MODE_MAX);
    config->scene_video_upscale = json_get_int_clamped(
        settings, "scene-video-upscale", config->scene_video_upscale, 0, VIVID_UPSCALE_MODE_MAX);
    config->scene_image_upscale = json_get_int_clamped(
        settings, "scene-image-upscale", config->scene_image_upscale, 0, VIVID_UPSCALE_MODE_MAX);
}

void
vivid_display_prefs_apply_settings(const VividDisplayPrefs* prefs, VividProducerConfig* config)
{
    if (!prefs)
        return;
    const gint fit = vivid_display_prefs_content_fit(prefs);
    if (fit != VIVID_DISPLAY_PREFS_UNSET)
        config->content_fit = fit;

    /* Resolve the active wallpaper on the route's copy of the global settings.
     * A display muted from the monitor menu stays silent across wallpaper
     * switches, even when a wallpaper explicitly enables its own audio. */
    JsonObject* entry = display_prefs_saved_project(prefs);
    config->mute = vivid_json_get_boolean(prefs->project, "mute", FALSE) ||
        vivid_json_get_boolean(entry, "mute", config->mute);
    config->volume = json_get_int_clamped(entry, "volume", config->volume, 0, 100);
    apply_upscale_settings(config, entry);
}

gchar*
vivid_display_prefs_user_properties_json(const VividDisplayPrefs* prefs)
{
    JsonObject* entry = display_prefs_saved_project(prefs);
    if (!entry)
        return NULL;
    JsonNode* node = json_object_get_member(entry, "user-properties");
    if (!node)
        node = json_object_get_member(entry, "userProperties");
    return node ? json_to_string(node, FALSE) : NULL;
}

static gboolean
display_prefs_render_contract_changed(const VividDisplayPrefs* previous,
                                      const VividDisplayPrefs* current)
{
    return g_strcmp0(vivid_display_prefs_project_path(previous),
                     vivid_display_prefs_project_path(current)) != 0 ||
        vivid_display_prefs_content_fit(previous) != vivid_display_prefs_content_fit(current);
}

static gboolean
display_bindings_changed(GHashTable* previous, GHashTable* current)
{
    GHashTableIter iter;
    gpointer key, value;
    g_hash_table_iter_init(&iter, previous);
    while (g_hash_table_iter_next(&iter, &key, &value)) {
        if (display_prefs_render_contract_changed(value, g_hash_table_lookup(current, key)))
            return TRUE;
    }

    g_hash_table_iter_init(&iter, current);
    while (g_hash_table_iter_next(&iter, &key, &value)) {
        if (!g_hash_table_contains(previous, key) &&
            display_prefs_render_contract_changed(NULL, value))
            return TRUE;
    }
    return FALSE;
}

static const VividConfigSchemaEntry*
schema_entry_for_member(const gchar* member)
{
    if (!member)
        return NULL;

    for (guint i = 0; i < G_N_ELEMENTS(vivid_set_state_schema); i++) {
        const VividConfigSchemaEntry* entry = &vivid_set_state_schema[i];
        if (g_strcmp0(member, entry->kebab_key) == 0)
            return entry;
        if (entry->camel_key && g_strcmp0(member, entry->camel_key) == 0)
            return entry;
    }

    return NULL;
}

static gboolean
json_node_matches_schema_type(JsonNode* node, VividConfigSchemaType type)
{
    if (!node)
        return FALSE;

    switch (type) {
    case VIVID_CONFIG_SCHEMA_BOOL:
        return JSON_NODE_HOLDS_VALUE(node) &&
            (json_node_get_value_type(node) == G_TYPE_BOOLEAN ||
             json_node_get_value_type(node) == G_TYPE_INT64 ||
             json_node_get_value_type(node) == G_TYPE_STRING);
    case VIVID_CONFIG_SCHEMA_INT:
        return JSON_NODE_HOLDS_VALUE(node) &&
            (json_node_get_value_type(node) == G_TYPE_INT64 ||
             json_node_get_value_type(node) == G_TYPE_DOUBLE ||
             json_node_get_value_type(node) == G_TYPE_STRING);
    case VIVID_CONFIG_SCHEMA_STRING:
        return JSON_NODE_HOLDS_VALUE(node) &&
            json_node_get_value_type(node) == G_TYPE_STRING;
    case VIVID_CONFIG_SCHEMA_ARRAY:
        return JSON_NODE_HOLDS_ARRAY(node);
    case VIVID_CONFIG_SCHEMA_OBJECT:
        return JSON_NODE_HOLDS_OBJECT(node);
    default:
        return FALSE;
    }
}

static gboolean
valid_wallpaper_source(JsonNode* node)
{
    if (!node || !JSON_NODE_HOLDS_OBJECT(node))
        return FALSE;
    JsonObject* source = json_node_get_object(node);
    JsonNode* type = json_object_get_member(source, "type");
    JsonNode* path = json_object_get_member(source, "path");
    if (!json_node_matches_schema_type(type, VIVID_CONFIG_SCHEMA_STRING) ||
        !json_node_matches_schema_type(path, VIVID_CONFIG_SCHEMA_STRING))
        return FALSE;
    const gchar* kind = json_node_get_string(type);
    return *json_node_get_string(path) &&
        (g_str_equal(kind, "steam") || g_str_equal(kind, "folder") || g_str_equal(kind, "video"));
}

static gboolean
optional_value(JsonObject* object, const gchar* member, GType type)
{
    JsonNode* node = json_object_get_member(object, member);
    return !node || (JSON_NODE_HOLDS_VALUE(node) && json_node_get_value_type(node) == type);
}

static gboolean
valid_string_list(JsonObject* object, const gchar* key)
{
    JsonNode* node = json_object_get_member(object, key);
    if (!node)
        return TRUE;
    if (!JSON_NODE_HOLDS_ARRAY(node))
        return FALSE;
    JsonArray* values = json_node_get_array(node);
    for (guint i = 0; i < json_array_get_length(values); ++i) {
        JsonNode* value = json_array_get_element(values, i);
        if (!json_node_matches_schema_type(value, VIVID_CONFIG_SCHEMA_STRING) ||
            !*json_node_get_string(value))
            return FALSE;
    }
    return TRUE;
}

static gboolean
valid_clock_time(const gchar* time)
{
    return strlen(time) == 5 && g_ascii_isdigit(time[0]) && g_ascii_isdigit(time[1]) &&
        time[2] == ':' && g_ascii_isdigit(time[3]) && g_ascii_isdigit(time[4]) &&
        strncmp(time, "24", 2) < 0 && time[3] < '6';
}

static gboolean
valid_smart_playlist(JsonNode* node)
{
    if (!JSON_NODE_HOLDS_OBJECT(node))
        return FALSE;
    JsonObject* rule = json_node_get_object(node);
    if (!optional_value(rule, "enabled", G_TYPE_BOOLEAN) ||
        !optional_value(rule, "auto-fill", G_TYPE_BOOLEAN) ||
        !optional_value(rule, "favorites-only", G_TYPE_BOOLEAN) ||
        !optional_value(rule, "match-all-tags", G_TYPE_BOOLEAN) ||
        !optional_value(rule, "display-key", G_TYPE_STRING) ||
        !optional_value(rule, "appearance", G_TYPE_STRING) ||
        !optional_value(rule, "start", G_TYPE_STRING) ||
        !optional_value(rule, "end", G_TYPE_STRING) ||
        !*vivid_json_get_string(rule, "name", "") || !valid_string_list(rule, "tags") ||
        !valid_string_list(rule, "items") || !valid_string_list(rule, "excluded"))
        return FALSE;
    const gchar* appearance = vivid_json_get_string(rule, "appearance", "any");
    if (!g_str_equal(appearance, "any") && !g_str_equal(appearance, "dark") &&
        !g_str_equal(appearance, "light"))
        return FALSE;
    const gchar* start = vivid_json_get_string(rule, "start", "");
    const gchar* end = vivid_json_get_string(rule, "end", "");
    return (!*start && !*end) ||
        (valid_clock_time(start) && valid_clock_time(end) && !g_str_equal(start, end));
}

static gboolean
validate_playlist_settings(JsonObject* settings, GError** error)
{
    JsonNode* metadata = json_object_get_member(settings, "wallpaper-metadata");
    JsonNode* playlists = json_object_get_member(settings, "smart-playlists");
    if ((metadata && !JSON_NODE_HOLDS_OBJECT(metadata)) ||
        (playlists && !JSON_NODE_HOLDS_ARRAY(playlists))) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, "Invalid playlist settings");
        return FALSE;
    }
    if (metadata) {
        JsonObjectIter iter;
        const gchar* id;
        JsonNode* node;
        json_object_iter_init(&iter, json_node_get_object(metadata));
        while (json_object_iter_next(&iter, &id, &node)) {
            if (!*id || !JSON_NODE_HOLDS_OBJECT(node) ||
                !optional_value(json_node_get_object(node), "favorite", G_TYPE_BOOLEAN) ||
                !valid_string_list(json_node_get_object(node), "tags")) {
                g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                                    "Invalid wallpaper favorite or tags");
                return FALSE;
            }
        }
    }
    if (playlists) {
        JsonArray* rules = json_node_get_array(playlists);
        for (guint i = 0; i < json_array_get_length(rules); ++i) {
            if (!valid_smart_playlist(json_array_get_element(rules, i))) {
                g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                            "Invalid smart playlist at index %u", i);
                return FALSE;
            }
        }
    }
    return TRUE;
}

static void
load_playlist_settings(VividProducerConfig* config, JsonObject* settings)
{
    if (json_object_has_member(settings, "wallpaper-metadata")) {
        g_clear_pointer(&config->wallpaper_metadata, json_object_unref);
        config->wallpaper_metadata = json_object_ref(json_object_get_object_member(settings, "wallpaper-metadata"));
    }
    if (json_object_has_member(settings, "smart-playlists")) {
        g_clear_pointer(&config->smart_playlists, json_array_unref);
        config->smart_playlists = json_array_ref(json_object_get_array_member(settings, "smart-playlists"));
    }
}

static gboolean
validate_set_state_payload(JsonObject* payload, GError** error)
{
    if (!payload)
        return TRUE;

    /*
     * Canonicalize camelCase aliases onto kebab-case keys before validation and
     * apply so a single read path handles every accepted spelling.
     */
    GList* alias_members = json_object_get_members(payload);
    for (GList* iter = alias_members; iter; iter = iter->next) {
        const gchar* member = iter->data;
        const VividConfigSchemaEntry* entry = schema_entry_for_member(member);
        if (!entry || g_strcmp0(member, entry->kebab_key) == 0)
            continue;
        if (!entry->camel_key || g_strcmp0(member, entry->camel_key) != 0)
            continue;

        JsonNode* node = json_object_get_member(payload, member);
        if (!node)
            continue;

        json_object_set_member(payload,
                               entry->kebab_key,
                               json_node_copy(node));
        json_object_remove_member(payload, member);
    }
    g_list_free(alias_members);

    GList* members = json_object_get_members(payload);
    for (GList* iter = members; iter; iter = iter->next) {
        const gchar* member = iter->data;
        if (g_strcmp0(member, "requestId") == 0)
            continue;
        const VividConfigSchemaEntry* entry = schema_entry_for_member(member);
        JsonNode* node = json_object_get_member(payload, member);
        if (!entry) {
            g_warning("VividProducer: SET_STATE ignored unknown key %s", member);
            continue;
        }

        if (!json_node_matches_schema_type(node, entry->type)) {
            g_set_error(error,
                        G_IO_ERROR,
                        G_IO_ERROR_INVALID_DATA,
                        "SET_STATE key %s has invalid type",
                        member);
            g_list_free(members);
            return FALSE;
        }
    }
    g_list_free(members);

    if (!validate_playlist_settings(payload, error))
        return FALSE;
    if (json_object_has_member(payload, "wallpaper-sources")) {
        JsonArray* sources = json_object_get_array_member(payload, "wallpaper-sources");
        for (guint i = 0; i < json_array_get_length(sources); ++i) {
            if (!valid_wallpaper_source(json_array_get_element(sources, i))) {
                g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                            "wallpaper-sources[%u] requires a steam, folder or video type and a nonempty path", i);
                return FALSE;
            }
        }
    }
    if (json_object_has_member(payload, "scene-shader-source") &&
        !vivid_scene_valid_shader_source(json_object_get_string_member(payload, "scene-shader-source"))) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                            "scene-shader-source must be builtin or library");
        return FALSE;
    }
    if (json_object_has_member(payload, "scene-assets-directory")) {
        const gchar* path = json_object_get_string_member(payload, "scene-assets-directory");
        g_autofree gchar* directory = vivid_scene_custom_assets_path(path);
        if (!directory) {
            g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                        "Invalid scene assets directory: %s. Select a readable absolute path "
                        "containing materials, shaders, fonts or another resource folder.", path);
            return FALSE;
        }
        json_object_set_string_member(payload, "scene-assets-directory", directory);
    }
    return TRUE;
}

static gboolean
config_debounced_save_timeout(gpointer user_data)
{
    VividProducerConfig* config = user_data;
    if (!config)
        return G_SOURCE_REMOVE;

    config->save_source_id = 0;
    vivid_producer_config_save(config);
    return G_SOURCE_REMOVE;
}

void
vivid_producer_config_schedule_save(VividProducerConfig* config)
{
    if (!config)
        return;

    if (config->save_source_id != 0)
        g_source_remove(config->save_source_id);

    config->save_source_id =
        g_timeout_add(VIVID_PRODUCER_CONFIG_SAVE_DEBOUNCE_MSEC,
                      config_debounced_save_timeout,
                      config);
}

void
vivid_producer_config_flush_save(VividProducerConfig* config)
{
    if (!config)
        return;

    if (config->save_source_id != 0) {
        g_source_remove(config->save_source_id);
        config->save_source_id = 0;
    }

    vivid_producer_config_save(config);
}

void
vivid_producer_config_reset_defaults(VividProducerConfig* config)
{
    g_return_if_fail(config != NULL);

    ensure_config_runtime_containers(config);

    config->mute = FALSE;
    config->volume = 50;
    config->change_wallpaper = FALSE;
    g_clear_pointer(&config->wallpaper_metadata, json_object_unref);
    config->wallpaper_metadata = json_object_new();
    g_clear_pointer(&config->smart_playlists, json_array_unref);
    config->smart_playlists = json_array_new();
    g_clear_pointer(&config->wallpaper_sources, json_array_unref);
    config->wallpaper_sources = json_array_new();
    g_clear_pointer(&config->scene_library_paths, g_ptr_array_unref);
    config->scene_library_paths = g_ptr_array_new_with_free_func(g_free);
    config->change_wallpaper_interval = 15;
    config->change_wallpaper_mode = 0;
    config->wallpaper_transition = VIVID_TRANSITION_FADE;
    config->wallpaper_transition_duration_ms = 600;
    config->playback_on_focus = VIVID_PLAYBACK_ACTION_KEEP_RUNNING;
    config->playback_on_maximize_or_fullscreen = VIVID_PLAYBACK_ACTION_KEEP_RUNNING;
    config->playback_on_audio = VIVID_PLAYBACK_ACTION_KEEP_RUNNING;
    config->playback_on_battery = VIVID_PLAYBACK_ACTION_KEEP_RUNNING;
    g_ptr_array_set_size(config->application_rules, 0);
    config->debug_mode = FALSE;
    replace_string(&config->render_device, "auto");
    config->content_fit = 1;
    config->scene_fps = 30;
    config->gfx_reflections = TRUE;
    config->gfx_volumetrics = 2;
    config->gfx_shadows = 2;
    config->gfx_postprocessing = 1;
    config->gfx_antialiasing = 1;
    config->gfx_texture_resolution = 0;
    config->video_upscale = 0;
    config->scene_video_upscale = 0;
    config->scene_image_upscale = 0;
    config->use_library_shaders = FALSE;
    replace_string(&config->scene_assets_directory, "");
    config->startup_delay = 1000;
    config->show_panel_menu = TRUE;
    replace_string(&config->project_browser_filter_state, "");
    replace_string(&config->project_browser_sort_key, "name");
    replace_string(&config->multi_display_mode, "clone");
    replace_string(&config->primary_display_key, "");
    replace_string(&config->current_config_display_key, "");
    g_hash_table_remove_all(config->display_prefs);
}

static void
load_string_member(JsonObject* object, const gchar* member, gchar** target)
{
    if (!object || !json_object_has_member(object, member) ||
        json_object_get_null_member(object, member))
        return;

    replace_string(target, json_object_get_string_member(object, member));
}

static void
load_wallpaper_sources(VividProducerConfig* config, JsonObject* object)
{
    JsonNode* node = json_object_get_member(object, "wallpaper-sources");
    const gchar* legacy = vivid_json_get_string(object, "change-wallpaper-directory-path", NULL);
    if (!node && !legacy)
        return;

    /* The browser classifies a legacy path using the same layout detection
     * as a scan. Keep it intact until the first list edit, including when
     * the drive is offline. An explicit empty list always clears the library. */
    g_autoptr(JsonArray) sources = json_array_new();
    g_autoptr(GPtrArray) libraries = g_ptr_array_new_with_free_func(g_free);
    if (node && JSON_NODE_HOLDS_ARRAY(node)) {
        JsonArray* array = json_node_get_array(node);
        for (guint i = 0; i < json_array_get_length(array); ++i) {
            JsonNode* item = json_array_get_element(array, i);
            if (!valid_wallpaper_source(item))
                continue;
            JsonObject* source = json_node_get_object(item);
            json_array_add_element(sources, json_node_copy(item));
            if (g_str_equal(json_object_get_string_member(source, "type"), "steam"))
                g_ptr_array_add(libraries, g_strdup(json_object_get_string_member(source, "path")));
        }
    } else if (legacy && *legacy) {
        g_clear_pointer(&sources, json_array_unref);
        g_ptr_array_add(libraries, g_strdup(legacy));
    }
    g_clear_pointer(&config->wallpaper_sources, json_array_unref);
    config->wallpaper_sources = g_steal_pointer(&sources);
    g_clear_pointer(&config->scene_library_paths, g_ptr_array_unref);
    config->scene_library_paths = g_steal_pointer(&libraries);
}

static void
load_scene_assets(VividProducerConfig* config, JsonObject* object)
{
    if (json_object_has_member(object, "scene-shader-source")) {
        const gchar* source = vivid_json_get_string(object, "scene-shader-source", "builtin");
        config->use_library_shaders = g_strcmp0(source, "library") == 0;
    }
    if (json_object_has_member(object, "scene-assets-directory")) {
        const gchar* path = vivid_json_get_string(object, "scene-assets-directory", "");
        g_autofree gchar* directory = vivid_scene_custom_assets_path(path);
        replace_string(&config->scene_assets_directory, directory ? directory : path);
    }
}

static void
load_string_array_member(JsonObject* object, const gchar* member, GPtrArray* target)
{
    if (!object || !json_object_has_member(object, member))
        return;

    JsonArray* array = json_object_get_array_member(object, member);
    if (!array)
        return;

    g_ptr_array_set_size(target, 0);
    const guint length = json_array_get_length(array);
    for (guint i = 0; i < length; i++) {
        const gchar* value = json_array_get_string_element(array, i);
        if (!value || !*value)
            continue;

        g_autofree gchar* normalized = g_utf8_strdown(value, -1);
        g_strstrip(normalized);
        if (*normalized)
            g_ptr_array_add(target, g_strdup(normalized));
    }
}

VividApplicationPlaybackRule*
vivid_application_playback_rule_new(const gchar*                  name,
                                    VividApplicationRuleCondition condition,
                                    VividPlaybackAction           playback)
{
    VividApplicationPlaybackRule* rule = g_new0(VividApplicationPlaybackRule, 1);
    rule->name = g_strdup(name ? name : "");
    g_strstrip(rule->name);
    /* Preserve the spelling in saved settings. Window and player reports
     * use the lowercase identifier for all comparisons. */
    rule->identifier = g_utf8_strdown(rule->name, -1);
    rule->condition =
        normalize_application_rule_condition((gint)condition,
                                             VIVID_APPLICATION_RULE_CONDITION_RUNNING);
    rule->playback =
        normalize_playback_action((gint)playback, VIVID_PLAYBACK_ACTION_MUTE);
    return rule;
}

void
vivid_application_playback_rule_free(gpointer data)
{
    VividApplicationPlaybackRule* rule = data;
    if (!rule)
        return;

    g_free(rule->identifier);
    g_free(rule->name);
    g_free(rule);
}

static void
load_application_rules_member(JsonObject* object,
                              const gchar* member,
                              GPtrArray* target)
{
    if (!object || !json_object_has_member(object, member))
        return;

    JsonArray* array = json_object_get_array_member(object, member);
    if (!array)
        return;

    g_ptr_array_set_size(target, 0);
    const guint length = json_array_get_length(array);
    for (guint i = 0; i < length; i++) {
        JsonObject* rule_object = json_array_get_object_element(array, i);
        if (!rule_object)
            continue;

        const gchar* name = vivid_json_get_string(rule_object, "name", "");
        if (!name || !*name)
            name = vivid_json_get_string(rule_object, "application", "");
        if (!name || !*name)
            continue;

        VividApplicationPlaybackRule* rule =
            vivid_application_playback_rule_new(
                name,
                json_get_application_rule_condition(
                    rule_object,
                    "condition",
                    VIVID_APPLICATION_RULE_CONDITION_RUNNING),
                json_get_playback_action(rule_object,
                                         "playback",
                                         VIVID_PLAYBACK_ACTION_MUTE,
                                         VIVID_PLAYBACK_ACTION_STOP));
        if (rule->name && *rule->name)
            g_ptr_array_add(target, rule);
        else
            vivid_application_playback_rule_free(rule);
    }
}

void
vivid_producer_config_init(VividProducerConfig* config, const gchar* config_path)
{
    g_return_if_fail(config != NULL);

    memset(config, 0, sizeof(*config));
    config->config_path = config_path && *config_path ? g_strdup(config_path) : default_config_path();
    vivid_producer_config_reset_defaults(config);
}

void
vivid_producer_config_clear(VividProducerConfig* config)
{
    if (!config)
        return;

    if (config->save_source_id != 0)
        g_source_remove(config->save_source_id);

    g_free(config->config_path);
    g_clear_pointer(&config->wallpaper_metadata, json_object_unref);
    g_clear_pointer(&config->smart_playlists, json_array_unref);
    g_clear_pointer(&config->wallpaper_sources, json_array_unref);
    g_clear_pointer(&config->scene_library_paths, g_ptr_array_unref);
    g_free(config->scene_assets_directory);
    g_free(config->render_device);
    g_free(config->project_browser_filter_state);
    g_free(config->project_browser_sort_key);
    g_free(config->multi_display_mode);
    g_free(config->primary_display_key);
    g_free(config->current_config_display_key);
    g_clear_pointer(&config->display_prefs, g_hash_table_unref);
    g_clear_pointer(&config->application_rules, g_ptr_array_unref);
    memset(config, 0, sizeof(*config));
}

gboolean
vivid_producer_config_load(VividProducerConfig* config)
{
    g_return_val_if_fail(config != NULL, FALSE);

    if (!g_file_test(config->config_path, G_FILE_TEST_EXISTS))
        return TRUE;

    g_autoptr(JsonParser) parser = json_parser_new();
    GError* error = NULL;
    if (!json_parser_load_from_file(parser, config->config_path, &error)) {
        g_warning("VividProducer: config load failed at %s: %s",
                  config->config_path,
                  error->message);
        g_clear_error(&error);
        return FALSE;
    }

    JsonNode* root_node = json_parser_get_root(parser);
    if (!JSON_NODE_HOLDS_OBJECT(root_node)) {
        g_warning("VividProducer: config root is not an object at %s", config->config_path);
        return FALSE;
    }

    JsonObject* root = json_node_get_object(root_node);
    JsonObject* global = json_object_has_member(root, "global")
        ? json_object_get_object_member(root, "global")
        : root;

    config->mute = vivid_json_get_boolean(global, "mute", config->mute);
    config->volume = json_get_int_clamped(global, "volume", config->volume, 0, 100);
    config->change_wallpaper = vivid_json_get_boolean(global, "change-wallpaper", config->change_wallpaper);
    if (validate_playlist_settings(global, NULL)) {
        load_playlist_settings(config, global);
    } else {
        /* Dropping an invalid constraint must never broaden automatic playback
         * to the whole library when recovering from a malformed config file. */
        g_warning("VividProducer: invalid playlist settings, disabling automatic wallpaper changes");
        config->change_wallpaper = FALSE;
    }
    load_wallpaper_sources(config, global);
    config->change_wallpaper_interval =
        json_get_int_clamped(global, "change-wallpaper-interval", config->change_wallpaper_interval, 1, 1440);
    config->change_wallpaper_mode =
        json_get_int_clamped(global, "change-wallpaper-mode", config->change_wallpaper_mode, 0, 3);
    load_wallpaper_transition(config, global);
    config->playback_on_focus =
        json_get_playback_action(global,
                                 "playback-on-focus",
                                 config->playback_on_focus,
                                 VIVID_PLAYBACK_ACTION_PAUSE_ALL);
    config->playback_on_maximize_or_fullscreen =
        json_get_playback_action(global,
                                 "playback-on-maximize-or-fullscreen",
                                 config->playback_on_maximize_or_fullscreen,
                                 VIVID_PLAYBACK_ACTION_STOP);
    config->playback_on_audio =
        json_get_playback_action(global,
                                 "playback-on-audio",
                                 config->playback_on_audio,
                                 VIVID_PLAYBACK_ACTION_PAUSE_ALL);
    config->playback_on_battery =
        json_get_playback_action(global,
                                 "playback-on-battery",
                                 config->playback_on_battery,
                                 VIVID_PLAYBACK_ACTION_STOP);
    if (vivid_json_get_boolean(global, "pause-on-focus", FALSE))
        config->playback_on_focus = VIVID_PLAYBACK_ACTION_PAUSE_ALL;
    if (json_get_int_clamped(global, "pause-on-maximize-or-fullscreen", 0, 0, 2) > 0)
        config->playback_on_maximize_or_fullscreen =
            VIVID_PLAYBACK_ACTION_PAUSE_PER_MONITOR;
    if (json_get_int_clamped(global, "pause-on-battery", 0, 0, 2) > 0)
        config->playback_on_battery = VIVID_PLAYBACK_ACTION_PAUSE_ALL;
    if (vivid_json_get_boolean(global, "pause-on-mpris-playing", FALSE))
        config->playback_on_audio = VIVID_PLAYBACK_ACTION_PAUSE_ALL;
    load_application_rules_member(global, "application-rules", config->application_rules);
    if (config->application_rules->len == 0 && json_object_has_member(global, "stop-on-applications")) {
        g_autoptr(GPtrArray) stop_on_applications = g_ptr_array_new_with_free_func(g_free);
        load_string_array_member(global, "stop-on-applications", stop_on_applications);
        for (guint i = 0; i < stop_on_applications->len; i++) {
            const gchar* name = g_ptr_array_index(stop_on_applications, i);
            g_ptr_array_add(config->application_rules,
                            vivid_application_playback_rule_new(
                                name,
                                VIVID_APPLICATION_RULE_CONDITION_RUNNING,
                                VIVID_PLAYBACK_ACTION_STOP));
        }
    }
    config->debug_mode = vivid_json_get_boolean(global, "debug-mode", config->debug_mode);
    load_string_member(global, "render-device", &config->render_device);
    config->content_fit = json_get_int_clamped(global, "content-fit", config->content_fit, 1, 3);
    config->scene_fps = json_get_int_clamped(global, "scene-fps", config->scene_fps, 5, 240);
    config->gfx_reflections = vivid_json_get_boolean(global, "gfx-reflections", config->gfx_reflections);
    config->gfx_volumetrics =
        json_get_int_clamped(global, "gfx-volumetrics", config->gfx_volumetrics, 0, 4);
    config->gfx_shadows =
        json_get_int_clamped(global, "gfx-shadows", config->gfx_shadows, 0, 4);
    config->gfx_postprocessing =
        json_get_int_clamped(global, "gfx-postprocessing", config->gfx_postprocessing, 0, 3);
    config->gfx_antialiasing =
        json_get_int_clamped(global, "gfx-antialiasing", config->gfx_antialiasing, 0, 3);
    config->gfx_texture_resolution =
        json_get_int_clamped(global, "gfx-texture-resolution", config->gfx_texture_resolution, 0, 2);
    apply_upscale_settings(config, global);
    load_scene_assets(config, global);
    config->startup_delay = json_get_int_clamped(global, "startup-delay", config->startup_delay, 0, 10000);
    config->show_panel_menu = vivid_json_get_boolean(global, "show-panel-menu", config->show_panel_menu);
    load_string_member(global, "project-browser-filter-state", &config->project_browser_filter_state);
    load_string_member(global, "project-browser-sort-key", &config->project_browser_sort_key);
    if (json_object_has_member(global, "multi-display-mode")) {
        replace_string(&config->multi_display_mode,
                       normalize_multi_display_mode(vivid_json_get_string(global,
                                                                          "multi-display-mode",
                                                                          "clone")));
    }
    load_string_member(global, "primary-display-key", &config->primary_display_key);
    load_string_member(global,
                       "current-config-display-key",
                       &config->current_config_display_key);
    if (json_object_has_member(global, "per-output-projects")) {
        JsonObject* projects = json_object_get_object_member(global, "per-output-projects");
        config_replace_display_prefs_from_object(config, projects);
    }
    return TRUE;
}

static void
builder_add_display_prefs(JsonBuilder* builder, const VividProducerConfig* config)
{
    json_builder_set_member_name(builder, "per-output-projects");
    json_builder_begin_object(builder);
    if (config && config->display_prefs) {
        GHashTableIter iter;
        gpointer key = NULL;
        gpointer value = NULL;
        g_hash_table_iter_init(&iter, config->display_prefs);
        while (g_hash_table_iter_next(&iter, &key, &value)) {
            const VividDisplayPrefs* prefs = value;
            if (!prefs || vivid_display_prefs_is_empty(prefs))
                continue;

            JsonObject* entry = display_prefs_to_json_object(prefs);
            JsonNode* node = json_node_new(JSON_NODE_OBJECT);
            json_node_take_object(node, entry);
            json_builder_set_member_name(builder, key);
            json_builder_add_value(builder, node);
        }
    }
    json_builder_end_object(builder);
}

static void
builder_add_config_global(JsonBuilder* builder, const VividProducerConfig* config)
{
    json_builder_set_member_name(builder, "global");
    json_builder_begin_object(builder);

#define ADD_STRING(member_name, value) \
    G_STMT_START { \
        json_builder_set_member_name(builder, member_name); \
        json_builder_add_string_value(builder, value ? value : ""); \
    } G_STMT_END
#define ADD_BOOL(member_name, value) \
    G_STMT_START { \
        json_builder_set_member_name(builder, member_name); \
        json_builder_add_boolean_value(builder, value); \
    } G_STMT_END
#define ADD_INT(member_name, value) \
    G_STMT_START { \
        json_builder_set_member_name(builder, member_name); \
        json_builder_add_int_value(builder, value); \
    } G_STMT_END

    ADD_BOOL("mute", config->mute);
    ADD_INT("volume", config->volume);
    ADD_BOOL("change-wallpaper", config->change_wallpaper);
    json_builder_set_member_name(builder, "wallpaper-metadata");
    json_builder_add_value(builder, json_node_init_object(json_node_alloc(), config->wallpaper_metadata));
    json_builder_set_member_name(builder, "smart-playlists");
    json_builder_add_value(builder, json_node_init_array(json_node_alloc(), config->smart_playlists));
    /* Older controllers can display one path. Prefer a Steam library so
     * they can still find shared assets in a mixed collection. */
    const gchar* legacy = config->scene_library_paths->len
        ? g_ptr_array_index(config->scene_library_paths, 0) : "";
    if (config->wallpaper_sources) {
        json_builder_set_member_name(builder, "wallpaper-sources");
        json_builder_add_value(builder, json_node_init_array(json_node_alloc(), config->wallpaper_sources));
        if (!*legacy && json_array_get_length(config->wallpaper_sources)) {
            JsonObject* first = json_array_get_object_element(config->wallpaper_sources, 0);
            legacy = json_object_get_string_member(first, "path");
        }
    }
    ADD_STRING("change-wallpaper-directory-path", legacy);
    ADD_INT("change-wallpaper-interval", config->change_wallpaper_interval);
    ADD_INT("change-wallpaper-mode", config->change_wallpaper_mode);
    ADD_INT("wallpaper-transition", config->wallpaper_transition);
    ADD_INT("wallpaper-transition-duration", config->wallpaper_transition_duration_ms);
    ADD_INT("playback-on-focus", (gint)config->playback_on_focus);
    ADD_INT("playback-on-maximize-or-fullscreen",
            (gint)config->playback_on_maximize_or_fullscreen);
    ADD_INT("playback-on-audio", (gint)config->playback_on_audio);
    ADD_INT("playback-on-battery", (gint)config->playback_on_battery);

    json_builder_set_member_name(builder, "application-rules");
    json_builder_begin_array(builder);
    for (guint i = 0; i < config->application_rules->len; i++) {
        const VividApplicationPlaybackRule* rule =
            g_ptr_array_index(config->application_rules, i);
        if (!rule || !rule->name || !*rule->name)
            continue;
        json_builder_begin_object(builder);
        ADD_STRING("name", rule->name);
        ADD_INT("condition", (gint)rule->condition);
        ADD_INT("playback", (gint)rule->playback);
        json_builder_end_object(builder);
    }
    json_builder_end_array(builder);

    ADD_BOOL("debug-mode", config->debug_mode);
    ADD_STRING("render-device", config->render_device);
    ADD_INT("content-fit", config->content_fit);
    ADD_INT("scene-fps", config->scene_fps);
    ADD_BOOL("gfx-reflections", config->gfx_reflections);
    ADD_INT("gfx-volumetrics", config->gfx_volumetrics);
    ADD_INT("gfx-shadows", config->gfx_shadows);
    ADD_INT("gfx-postprocessing", config->gfx_postprocessing);
    ADD_INT("gfx-antialiasing", config->gfx_antialiasing);
    ADD_INT("gfx-texture-resolution", config->gfx_texture_resolution);
    ADD_INT("video-upscale", config->video_upscale);
    ADD_INT("scene-video-upscale", config->scene_video_upscale);
    ADD_INT("scene-image-upscale", config->scene_image_upscale);
    ADD_STRING("scene-shader-source", vivid_scene_shader_source(config->use_library_shaders));
    ADD_STRING("scene-assets-directory", config->scene_assets_directory);
    ADD_INT("startup-delay", config->startup_delay);
    ADD_BOOL("show-panel-menu", config->show_panel_menu);
    ADD_STRING("project-browser-filter-state", config->project_browser_filter_state);
    ADD_STRING("project-browser-sort-key", config->project_browser_sort_key);
    ADD_STRING("multi-display-mode",
               normalize_multi_display_mode(config->multi_display_mode));
    ADD_STRING("primary-display-key",
               config->primary_display_key ? config->primary_display_key : "");
    ADD_STRING("current-config-display-key",
               config->current_config_display_key
                   ? config->current_config_display_key
                   : "");
    builder_add_display_prefs(builder, config);

#undef ADD_STRING
#undef ADD_BOOL
#undef ADD_INT

    json_builder_end_object(builder);
}

gboolean
vivid_producer_config_save(const VividProducerConfig* config)
{
    g_return_val_if_fail(config != NULL, FALSE);

    g_autofree gchar* parent = g_path_get_dirname(config->config_path);
    if (g_mkdir_with_parents(parent, 0700) < 0) {
        g_warning("VividProducer: failed to create config dir %s: %s",
                  parent,
                  g_strerror(errno));
        return FALSE;
    }

    JsonBuilder* builder = json_builder_new();
    json_builder_begin_object(builder);
    json_builder_set_member_name(builder, "schemaVersion");
    json_builder_add_int_value(builder, 1);
    builder_add_config_global(builder, config);
    json_builder_end_object(builder);

    JsonNode* root = json_builder_get_root(builder);
    JsonGenerator* generator = json_generator_new();
    json_generator_set_pretty(generator, TRUE);
    json_generator_set_root(generator, root);

    GError* error = NULL;
    const gboolean ok = json_generator_to_file(generator, config->config_path, &error);
    if (!ok) {
        g_warning("VividProducer: config save failed at %s: %s",
                  config->config_path,
                  error->message);
        g_clear_error(&error);
    }

    json_node_unref(root);
    g_object_unref(generator);
    g_object_unref(builder);
    return ok;
}

static const gchar*
effective_render_device(const gchar* device)
{
    return device && *device ? device : "auto";
}

static void
apply_set_state_payload(VividProducerConfig* config,
                        JsonObject* payload,
                        VividConfigChanges* changes)
{
    if (vivid_json_get_boolean(payload, "reset-defaults", FALSE)) {
        changes->rebind_outputs = TRUE;
        changes->render_device_changed =
            g_strcmp0(effective_render_device(config->render_device), "auto") != 0;
        vivid_producer_config_reset_defaults(config);
        return;
    }

    config->mute = vivid_json_get_boolean(payload, "mute", config->mute);
    config->volume = json_get_int_clamped(payload, "volume", config->volume, 0, 100);
    config->change_wallpaper = vivid_json_get_boolean(payload, "change-wallpaper", config->change_wallpaper);
    load_playlist_settings(config, payload);
    load_wallpaper_sources(config, payload);
    config->change_wallpaper_interval =
        json_get_int_clamped(payload, "change-wallpaper-interval", config->change_wallpaper_interval, 1, 1440);
    config->change_wallpaper_mode =
        json_get_int_clamped(payload, "change-wallpaper-mode", config->change_wallpaper_mode, 0, 3);
    load_wallpaper_transition(config, payload);
    config->playback_on_focus =
        json_get_playback_action(payload,
                                 "playback-on-focus",
                                 config->playback_on_focus,
                                 VIVID_PLAYBACK_ACTION_PAUSE_ALL);
    config->playback_on_maximize_or_fullscreen =
        json_get_playback_action(payload,
                                 "playback-on-maximize-or-fullscreen",
                                 config->playback_on_maximize_or_fullscreen,
                                 VIVID_PLAYBACK_ACTION_STOP);
    config->playback_on_audio =
        json_get_playback_action(payload,
                                 "playback-on-audio",
                                 config->playback_on_audio,
                                 VIVID_PLAYBACK_ACTION_PAUSE_ALL);
    config->playback_on_battery =
        json_get_playback_action(payload,
                                 "playback-on-battery",
                                 config->playback_on_battery,
                                 VIVID_PLAYBACK_ACTION_STOP);
    load_application_rules_member(payload,
                                  "application-rules",
                                  config->application_rules);
    config->debug_mode = vivid_json_get_boolean(payload, "debug-mode", config->debug_mode);
    if (json_object_has_member(payload, "render-device")) {
        const gchar* device = json_object_get_string_member(payload, "render-device");
        changes->render_device_changed =
            g_strcmp0(effective_render_device(config->render_device),
                      effective_render_device(device)) != 0;
        replace_string(&config->render_device, device);
    }
    const gint fit = json_get_int_clamped(payload, "content-fit", config->content_fit, 1, 3);
    changes->rebind_outputs = fit != config->content_fit;
    config->content_fit = fit;
    config->scene_fps = json_get_int_clamped(payload, "scene-fps", config->scene_fps, 5, 240);
    config->gfx_reflections = vivid_json_get_boolean(payload, "gfx-reflections", config->gfx_reflections);
    config->gfx_volumetrics =
        json_get_int_clamped(payload, "gfx-volumetrics", config->gfx_volumetrics, 0, 4);
    config->gfx_shadows =
        json_get_int_clamped(payload, "gfx-shadows", config->gfx_shadows, 0, 4);
    config->gfx_postprocessing =
        json_get_int_clamped(payload, "gfx-postprocessing", config->gfx_postprocessing, 0, 3);
    config->gfx_antialiasing =
        json_get_int_clamped(payload, "gfx-antialiasing", config->gfx_antialiasing, 0, 3);
    config->gfx_texture_resolution =
        json_get_int_clamped(payload, "gfx-texture-resolution", config->gfx_texture_resolution, 0, 2);
    apply_upscale_settings(config, payload);
    load_scene_assets(config, payload);
    config->startup_delay = json_get_int_clamped(payload, "startup-delay", config->startup_delay, 0, 10000);
    config->show_panel_menu = vivid_json_get_boolean(payload, "show-panel-menu", config->show_panel_menu);
    load_string_member(payload, "project-browser-filter-state", &config->project_browser_filter_state);
    load_string_member(payload, "project-browser-sort-key", &config->project_browser_sort_key);
    if (json_object_has_member(payload, "multi-display-mode")) {
        const gchar* mode = json_object_get_string_member(payload, "multi-display-mode");
        changes->rebind_outputs |=
            replace_string(&config->multi_display_mode, normalize_multi_display_mode(mode));
    }
    if (json_object_has_member(payload, "primary-display-key")) {
        changes->rebind_outputs |= replace_string(
            &config->primary_display_key, json_object_get_string_member(payload, "primary-display-key"));
    }
    load_string_member(payload, "current-config-display-key", &config->current_config_display_key);
    if (json_object_has_member(payload, "per-output-projects")) {
        /* Keep the old table alive just for the comparison. A volume or
         * playback update never needs to copy the saved wallpaper library. */
        g_autoptr(GHashTable) previous = g_steal_pointer(&config->display_prefs);
        JsonObject* projects = json_object_get_object_member(payload, "per-output-projects");
        config_replace_display_prefs_from_object(config, projects);
        if (!changes->rebind_outputs)
            changes->rebind_outputs = display_bindings_changed(previous, config->display_prefs);
    }
}

gboolean
vivid_producer_config_apply_control(VividProducerConfig* config,
                                     guint16               control_opcode,
                                     JsonObject*           payload,
                                     VividConfigChanges*   changes,
                                     GError**              error)
{
    g_return_val_if_fail(config != NULL, FALSE);
    g_return_val_if_fail(changes != NULL, FALSE);
    *changes = (VividConfigChanges) {0};

    if (!payload) {
        g_set_error(error,
                    G_IO_ERROR,
                    G_IO_ERROR_INVALID_DATA,
                    "control payload is missing");
        return FALSE;
    }

    switch (control_opcode) {
    case VIVID_DISPLAY_CONTROL_SET_MUTED:
        config->mute = vivid_json_get_boolean(payload, "mute", vivid_json_get_boolean(payload, "muted", config->mute));
        return TRUE;

    case VIVID_DISPLAY_CONTROL_SET_VOLUME:
        config->volume = json_get_int_clamped(payload, "volume", config->volume, 0, 100);
        return TRUE;

    case VIVID_DISPLAY_CONTROL_SET_CONTENT_FIT:
        config->content_fit =
            json_get_int_clamped(payload, "contentFit", config->content_fit, 1, 3);
        config->content_fit =
            json_get_int_clamped(payload, "content-fit", config->content_fit, 1, 3);
        return TRUE;

    case VIVID_DISPLAY_CONTROL_SET_SCENE_FPS:
        config->scene_fps =
            json_get_int_clamped(payload, "sceneFps", config->scene_fps, 5, 240);
        config->scene_fps =
            json_get_int_clamped(payload, "scene-fps", config->scene_fps, 5, 240);
        return TRUE;

    case VIVID_DISPLAY_CONTROL_SET_STATE:
        if (!validate_set_state_payload(payload, error))
            return FALSE;
        apply_set_state_payload(config, payload, changes);
        return TRUE;

    default:
        g_set_error(error,
                    G_IO_ERROR,
                    G_IO_ERROR_NOT_SUPPORTED,
                    "unsupported control opcode %u",
                    control_opcode);
        return FALSE;
    }
}

JsonNode*
vivid_producer_config_snapshot(const VividProducerConfig* config)
{
    g_autoptr(JsonBuilder) builder = json_builder_new();
    json_builder_begin_object(builder);
    json_builder_set_member_name(builder, "configPath");
    json_builder_add_string_value(builder, config->config_path);
    builder_add_config_global(builder, config);
    json_builder_end_object(builder);

    return json_builder_get_root(builder);
}
