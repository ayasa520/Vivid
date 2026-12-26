#include "vivid_window_facts.h"
#include "vivid_json.h"

static void
window_fact_free(gpointer data)
{
    VividWindowFact* fact = data;
    if (!fact)
        return;

    if (fact->identifiers)
        g_ptr_array_unref(fact->identifiers);
    g_free(fact);
}

static void
mpris_player_fact_free(gpointer data)
{
    VividMprisPlayerFact* fact = data;
    if (!fact)
        return;

    g_free(fact->name);
    g_free(fact);
}

static JsonObject*
json_object_member_or_null(JsonObject* object, const gchar* member)
{
    if (!object || !json_object_has_member(object, member))
        return NULL;
    JsonNode* node = json_object_get_member(object, member);
    if (!node || !JSON_NODE_HOLDS_OBJECT(node))
        return NULL;
    return json_node_get_object(node);
}

static JsonArray*
json_array_member_or_null(JsonObject* object, const gchar* member)
{
    if (!object || !json_object_has_member(object, member))
        return NULL;
    JsonNode* node = json_object_get_member(object, member);
    if (!node || !JSON_NODE_HOLDS_ARRAY(node))
        return NULL;
    return json_node_get_array(node);
}

static guint32
lookup_output_id_for_display_key(const VividOutputIndexEntry* entries,
                                 guint                        n_entries,
                                 const gchar*                 display_key)
{
    if (!display_key || !*display_key)
        return 0;

    for (guint i = 0; i < n_entries; i++) {
        if (entries[i].display_key &&
            g_strcmp0(entries[i].display_key, display_key) == 0)
            return entries[i].output_id;
    }

    return 0;
}

static guint32
lookup_output_id_for_monitor(const VividOutputIndexEntry* entries,
                             guint                        n_entries,
                             gint                         monitor_index)
{
    if (monitor_index < 0)
        return 0;

    for (guint i = 0; i < n_entries; i++) {
        if (entries[i].monitor_index == (guint32)monitor_index)
            return entries[i].output_id;
    }

    return 0;
}

static gchar*
normalize_identifier(const gchar* identifier)
{
    if (!identifier || !*identifier)
        return NULL;

    g_autofree gchar* normalized = g_utf8_strdown(identifier, -1);
    g_strstrip(normalized);
    if (!*normalized)
        return NULL;

    return g_steal_pointer(&normalized);
}

static GPtrArray*
parse_identifier_array(JsonArray* identifiers)
{
    const guint length = identifiers ? json_array_get_length(identifiers) : 0;
    GPtrArray* result = g_ptr_array_new_full(length, g_free);
    for (guint i = 0; i < length; i++) {
        const gchar* identifier = json_array_get_string_element(identifiers, i);
        gchar* normalized = normalize_identifier(identifier);
        if (normalized)
            g_ptr_array_add(result, normalized);
    }

    return result;
}

static VividWindowFact*
parse_window_fact(JsonObject*                  window,
                  const VividOutputIndexEntry* entries,
                  guint                        n_entries)
{
    if (!window)
        return NULL;

    VividWindowFact* fact = g_new0(VividWindowFact, 1);
    fact->identifiers =
        parse_identifier_array(json_array_member_or_null(window, "identifiers"));

    const gchar* display_key = vivid_json_get_string(window, "displayKey", NULL);
    if (display_key && *display_key) {
        fact->output_id =
            lookup_output_id_for_display_key(entries, n_entries, display_key);
    } else {
        fact->output_id =
            lookup_output_id_for_monitor(entries,
                                         n_entries,
                                         vivid_json_get_int(window, "monitorIndex", -1));
    }

    fact->focused = vivid_json_get_boolean(window, "focused", FALSE);
    fact->maximized = vivid_json_get_boolean(window, "maximized", FALSE);
    fact->fullscreen = vivid_json_get_boolean(window, "fullscreen", FALSE);
    return fact;
}

static void
parse_session_facts(JsonObject*                  session,
                    const VividOutputIndexEntry* entries,
                    guint                        n_entries,
                    gboolean                     include_applications,
                    VividSessionFacts*           out_session)
{
    if (!session || !out_session)
        return;

    out_session->on_battery = vivid_json_get_boolean(session, "onBattery", FALSE);
    out_session->mpris_playing = vivid_json_get_boolean(session, "mprisPlaying", FALSE);

    /* The raw report remains available for replay when rules change. */
    if (!include_applications)
        return;

    JsonArray* players = json_array_member_or_null(session, "mprisPlayers");
    const guint player_count = players ? json_array_get_length(players) : 0;
    out_session->mpris_players = g_ptr_array_new_full(player_count, mpris_player_fact_free);
    for (guint i = 0; i < player_count; i++) {
        JsonObject* player = json_array_get_object_element(players, i);
        if (!player)
            continue;

        VividMprisPlayerFact* fact = g_new0(VividMprisPlayerFact, 1);
        fact->name = normalize_identifier(vivid_json_get_string(player, "name", NULL));
        fact->playing =
            g_strcmp0(vivid_json_get_string(player, "playbackStatus", NULL), "Playing") == 0;
        g_ptr_array_add(out_session->mpris_players, fact);
    }

    JsonArray* windows = json_array_member_or_null(session, "windows");
    const guint window_count = windows ? json_array_get_length(windows) : 0;
    out_session->windows = g_ptr_array_new_full(window_count, window_fact_free);
    for (guint i = 0; i < window_count; i++) {
        VividWindowFact* window_fact =
            parse_window_fact(json_array_get_object_element(windows, i),
                              entries,
                              n_entries);
        if (window_fact)
            g_ptr_array_add(out_session->windows, window_fact);
    }

    out_session->application_identifiers =
        parse_identifier_array(json_array_member_or_null(session, "applicationIdentifiers"));
}

VividWindowFacts*
vivid_window_facts_parse(JsonObject*                  payload,
                         const VividOutputIndexEntry* entries,
                         guint                        n_entries,
                         gboolean                     include_applications)
{
    if (!payload || !entries || n_entries == 0)
        return NULL;

    VividWindowFacts* facts = g_new0(VividWindowFacts, 1);
    facts->outputs = g_array_sized_new(FALSE, FALSE, sizeof(VividOutputWindowFacts), n_entries);

    JsonObject* displays = json_object_member_or_null(payload, "displays");
    const guint32 mask = VIVID_WINDOW_FLAG_NON_MINIMIZED | VIVID_WINDOW_FLAG_FOCUSED |
        VIVID_WINDOW_FLAG_MAXIMIZED | VIVID_WINDOW_FLAG_FULLSCREEN;
    for (guint i = 0; i < n_entries; i++) {
        const gchar* key = entries[i].display_key;
        JsonObject* display = key && *key ? json_object_member_or_null(displays, key) : NULL;
        const VividOutputWindowFacts entry = {
            .output_id = entries[i].output_id,
            .flags = vivid_json_get_int(display, "flags", 0) & mask,
        };
        g_array_append_val(facts->outputs, entry);
    }

    JsonObject* session = json_object_member_or_null(payload, "session");
    if (session)
        parse_session_facts(session, entries, n_entries, include_applications, &facts->session);
    return facts;
}

void
vivid_window_facts_free(VividWindowFacts* facts)
{
    if (!facts)
        return;

    if (facts->outputs)
        g_array_free(facts->outputs, TRUE);
    g_clear_pointer(&facts->session.mpris_players, g_ptr_array_unref);
    g_clear_pointer(&facts->session.windows, g_ptr_array_unref);
    g_clear_pointer(&facts->session.application_identifiers, g_ptr_array_unref);
    g_free(facts);
}

void
vivid_window_facts_describe(const VividWindowFacts* facts, GString* detail)
{
    if (!detail)
        return;

    if (!facts) {
        g_string_append(detail, " facts=(none)");
        return;
    }

    gboolean focused = FALSE;
    gboolean covering = FALSE;

    if (facts->outputs) {
        for (guint i = 0; i < facts->outputs->len; i++) {
            const VividOutputWindowFacts* output =
                &g_array_index(facts->outputs, VividOutputWindowFacts, i);
            if (output->flags & VIVID_WINDOW_STATE_FLAG_FOCUSED)
                focused = TRUE;
            if (output->flags & (VIVID_WINDOW_STATE_FLAG_MAXIMIZED |
                                 VIVID_WINDOW_STATE_FLAG_FULLSCREEN))
                covering = TRUE;
        }
    }

    g_string_append_printf(detail,
                           " facts.focused=%s max-or-fullscreen=%s",
                           focused ? "true" : "false",
                           covering ? "true" : "false");
    g_string_append_printf(detail,
                           " session.onBattery=%s mprisPlaying=%s",
                           facts->session.on_battery ? "true" : "false",
                           facts->session.mpris_playing ? "true" : "false");
}
