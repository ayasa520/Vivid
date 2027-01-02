#include "vivid_playlist.h"
#include "vivid_json.h"

#include <gio/gio.h>
#include <string.h>

#define PORTAL "org.freedesktop.portal.Desktop"
#define PORTAL_PATH "/org/freedesktop/portal/desktop"
#define PORTAL_SETTINGS "org.freedesktop.portal.Settings"
#define APPEARANCE "org.freedesktop.appearance"

typedef struct
{
    gchar* path;
    gint64 since_usec;
    gint rule;
    gboolean check_membership;
    gboolean manual;
} PlaylistCursor;

struct _VividPlaylist
{
    GHashTable* cursors;
    JsonObject* index;
    JsonNode* ratings;
    GSubprocess* scan;
    guint group_count;
    guint timeout_id;
    gint64 refresh_usec;
    gboolean failed;
    guint serial;
    guint watch_id;
    GDBusConnection* bus;
    GCancellable* appearance_request;
    guint subscription;
    gboolean dark;
    gboolean appearance_ready;
};

static void
cursor_free(gpointer data)
{
    PlaylistCursor* cursor = data;
    g_free(cursor->path);
    g_free(cursor);
}

static void
appearance_changed(GDBusConnection* bus, const gchar* sender, const gchar* path,
                   const gchar* interface, const gchar* signal, GVariant* parameters,
                   gpointer data)
{
    (void)bus;
    (void)sender;
    (void)path;
    (void)interface;
    (void)signal;
    VividPlaylist* playlist = data;
    if (!g_variant_is_of_type(parameters, G_VARIANT_TYPE("(ssv)")))
        return;
    const gchar* key;
    g_autoptr(GVariant) value = NULL;
    g_variant_get(parameters, "(&s&sv)", NULL, &key, &value);
    if (g_str_equal(key, "color-scheme") && g_variant_is_of_type(value, G_VARIANT_TYPE_UINT32)) {
        playlist->dark = g_variant_get_uint32(value) == 1;
        playlist->appearance_ready = TRUE;
    }
}

static void
appearance_read(GObject* source, GAsyncResult* result, gpointer data)
{
    VividPlaylist* playlist = data;
    g_autoptr(GError) error = NULL;
    g_autoptr(GVariant) reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source), result, &error);
    /* The portal can signal a newer preference before the initial reply. */
    if (!g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED) &&
        !playlist->appearance_ready && playlist->bus == G_DBUS_CONNECTION(source)) {
        g_autoptr(GVariant) namespaces = reply ? g_variant_get_child_value(reply, 0) : NULL;
        g_autoptr(GVariant) settings = namespaces
            ? g_variant_lookup_value(namespaces, APPEARANCE, G_VARIANT_TYPE_VARDICT) : NULL;
        guint32 scheme = 0;
        if (settings)
            g_variant_lookup(settings, "color-scheme", "u", &scheme);
        playlist->dark = scheme == 1;
        playlist->appearance_ready = TRUE;
    }
    g_rc_box_release(playlist);
}

static void
portal_appeared(GDBusConnection* bus, const gchar* name, const gchar* owner, gpointer data)
{
    (void)name;
    VividPlaylist* playlist = data;
    playlist->bus = g_object_ref(bus);
    playlist->appearance_ready = FALSE;
    playlist->appearance_request = g_cancellable_new();
    playlist->subscription = g_dbus_connection_signal_subscribe(
        bus, owner, PORTAL_SETTINGS, "SettingChanged", PORTAL_PATH, APPEARANCE,
        G_DBUS_SIGNAL_FLAGS_NONE, appearance_changed, playlist, NULL);
    /* ReadAll works with both versions of the settings portal and avoids
     * depending on a particular desktop's settings schema inside Flatpak. */
    const gchar* namespaces[] = {APPEARANCE, NULL};
    g_dbus_connection_call(bus, owner, PORTAL_PATH, PORTAL_SETTINGS, "ReadAll",
                           g_variant_new("(^as)", namespaces), G_VARIANT_TYPE("(a{sa{sv}})"),
                           G_DBUS_CALL_FLAGS_NONE, 3000, playlist->appearance_request,
                           appearance_read, g_rc_box_acquire(playlist));
}

static void
portal_vanished(GDBusConnection* bus, const gchar* name, gpointer data)
{
    (void)bus;
    (void)name;
    VividPlaylist* playlist = data;
    if (playlist->bus) {
        g_cancellable_cancel(playlist->appearance_request);
        g_clear_object(&playlist->appearance_request);
        g_dbus_connection_signal_unsubscribe(playlist->bus, playlist->subscription);
        g_clear_object(&playlist->bus);
    }
    playlist->dark = FALSE;
    playlist->appearance_ready = TRUE;
}

VividPlaylist*
vivid_playlist_new(void)
{
    VividPlaylist* playlist = g_rc_box_new0(VividPlaylist);
    playlist->cursors = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, cursor_free);
    playlist->watch_id = g_bus_watch_name(G_BUS_TYPE_SESSION, PORTAL, G_BUS_NAME_WATCHER_FLAGS_AUTO_START,
                                          portal_appeared, portal_vanished, playlist, NULL);
    return playlist;
}

static void
discard_index(VividPlaylist* playlist)
{
    if (playlist->scan) {
        g_subprocess_force_exit(playlist->scan);
        g_clear_object(&playlist->scan);
    }
    g_clear_handle_id(&playlist->timeout_id, g_source_remove);
    g_clear_pointer(&playlist->index, json_object_unref);
    g_clear_pointer(&playlist->ratings, json_node_unref);
    playlist->refresh_usec = 0;
    playlist->failed = FALSE;
}

void
vivid_playlist_free(VividPlaylist* playlist)
{
    g_bus_unwatch_name(playlist->watch_id);
    portal_vanished(NULL, NULL, playlist);
    discard_index(playlist);
    g_hash_table_unref(playlist->cursors);
    /* A cancelled scan or portal read can still complete during shutdown.
     * Both callbacks check the source before touching any released state. */
    g_rc_box_release(playlist);
}

static JsonNode*
rating_filter(const VividProducerConfig* config)
{
    const gchar* state = config->project_browser_filter_state;
    g_autoptr(JsonNode) filters = state && *state ? json_from_string(state, NULL) : NULL;
    JsonNode* ratings = filters && JSON_NODE_HOLDS_OBJECT(filters)
        ? json_object_get_member(json_node_get_object(filters), "contentrating") : NULL;
    return ratings ? json_node_copy(ratings) : json_node_new(JSON_NODE_NULL);
}

void
vivid_playlist_forget_display(VividPlaylist* playlist, const gchar* key)
{
    if (key)
        g_hash_table_remove(playlist->cursors, key);
}

void
vivid_playlist_configure(VividPlaylist* playlist, const VividProducerConfig* config, JsonObject* patch)
{
    if (!config->change_wallpaper) {
        discard_index(playlist);
        g_hash_table_remove_all(playlist->cursors);
        return;
    }
    if (json_object_has_member(patch, "multi-display-mode") ||
        json_object_has_member(patch, "primary-display-key"))
        g_hash_table_remove_all(playlist->cursors);
    if (json_object_has_member(patch, "change-wallpaper-interval"))
        playlist->refresh_usec = 0;

    /* Searches and the favorites view do not control unattended playback.
     * Only a rating change invalidates an otherwise current browser filter. */
    gboolean ratings_changed = FALSE;
    if (playlist->ratings && json_object_has_member(patch, "project-browser-filter-state")) {
        g_autoptr(JsonNode) ratings = rating_filter(config);
        ratings_changed = !json_node_equal(playlist->ratings, ratings);
    }
    if (ratings_changed || json_object_has_member(patch, "smart-playlists") ||
        json_object_has_member(patch, "wallpaper-metadata") ||
        json_object_has_member(patch, "wallpaper-sources") ||
        json_object_has_member(patch, "change-wallpaper-directory-path"))
        discard_index(playlist);
}

static void
scan_failed(VividPlaylist* playlist, const gchar* message)
{
    if (!playlist->failed)
        g_warning("VividProducer: playlist scan failed: %s", message);
    playlist->failed = TRUE;
    playlist->refresh_usec = g_get_monotonic_time() + 30 * G_USEC_PER_SEC;
}

static gboolean
scan_timeout(gpointer data)
{
    VividPlaylist* playlist = data;
    playlist->timeout_id = 0;
    g_subprocess_force_exit(playlist->scan);
    return G_SOURCE_REMOVE;
}

static gboolean
valid_index(JsonObject* index, guint group_count)
{
    if (!index)
        return FALSE;
    JsonNode* items_node = json_object_get_member(index, "items");
    JsonNode* groups_node = json_object_get_member(index, "groups");
    if (!items_node || !JSON_NODE_HOLDS_ARRAY(items_node) ||
        !groups_node || !JSON_NODE_HOLDS_ARRAY(groups_node))
        return FALSE;
    JsonArray* items = json_node_get_array(items_node);
    JsonArray* groups = json_node_get_array(groups_node);
    if (json_array_get_length(groups) != group_count)
        return FALSE;
    for (guint i = 0; i < json_array_get_length(items); ++i) {
        JsonNode* node = json_array_get_element(items, i);
        if (!JSON_NODE_HOLDS_OBJECT(node))
            return FALSE;
        JsonObject* item = json_node_get_object(node);
        if (!*vivid_json_get_string(item, "path", "") || !*vivid_json_get_string(item, "type", ""))
            return FALSE;
    }
    for (guint i = 0; i < group_count; ++i) {
        JsonNode* node = json_array_get_element(groups, i);
        if (!JSON_NODE_HOLDS_ARRAY(node))
            return FALSE;
        JsonArray* group = json_node_get_array(node);
        for (guint j = 0; j < json_array_get_length(group); ++j) {
            JsonNode* value = json_array_get_element(group, j);
            if (json_node_get_value_type(value) != G_TYPE_INT64 ||
                json_node_get_int(value) < 0 || json_node_get_int(value) >= json_array_get_length(items))
                return FALSE;
        }
    }
    return TRUE;
}

static void
scan_finished(GObject* source, GAsyncResult* result, gpointer data)
{
    VividPlaylist* playlist = data;
    g_autofree gchar* output = NULL;
    g_autoptr(GError) error = NULL;
    GSubprocess* process = G_SUBPROCESS(source);
    gboolean ok = g_subprocess_communicate_utf8_finish(process, result, &output, NULL, &error);
    if (playlist->scan == process) {
        g_clear_handle_id(&playlist->timeout_id, g_source_remove);
        g_clear_object(&playlist->scan);
        g_autoptr(JsonNode) root = ok && g_subprocess_get_successful(process)
            ? json_from_string(output, &error) : NULL;
        JsonObject* index = root && JSON_NODE_HOLDS_OBJECT(root) ? json_node_get_object(root) : NULL;
        if (!valid_index(index, playlist->group_count)) {
            scan_failed(playlist, error ? error->message : "the library scanner returned no index");
        } else {
            g_clear_pointer(&playlist->index, json_object_unref);
            playlist->index = json_object_ref(index);
            playlist->failed = FALSE;
            GHashTableIter iter;
            gpointer value;
            g_hash_table_iter_init(&iter, playlist->cursors);
            while (g_hash_table_iter_next(&iter, NULL, &value))
                ((PlaylistCursor*)value)->check_membership = TRUE;
        }
    }
    g_rc_box_release(playlist);
}

static void
start_scan(VividPlaylist* playlist, const VividProducerConfig* config, gint64 now_usec)
{
    const gchar* root = g_getenv("VIVID_WEBUI_ROOT");
    const gchar* python = g_getenv("VIVID_PYTHON");
    g_autofree gchar* script = g_build_filename(root && *root ? root : VIVID_WEBUI_DIR,
                                               "vivid_playlist.py", NULL);
    g_autoptr(GError) error = NULL;
    playlist->scan = g_subprocess_new(G_SUBPROCESS_FLAGS_STDIN_PIPE | G_SUBPROCESS_FLAGS_STDOUT_PIPE,
                                       &error, python && *python ? python : "python3", script, NULL);
    if (!playlist->scan) {
        scan_failed(playlist, error->message);
        return;
    }

    /* Only the library index crosses the process boundary. The scanner never
     * connects to the producer or writes config. The main loop always resolves
     * the live target, selected path and overrides after a scan completes. */
    g_autoptr(JsonObject) input = json_object_new();
    if (config->wallpaper_sources)
        json_object_set_array_member(input, "wallpaper-sources", json_array_ref(config->wallpaper_sources));
    else if (config->scene_library_paths->len)
        json_object_set_string_member(input, "change-wallpaper-directory-path",
                                      g_ptr_array_index(config->scene_library_paths, 0));
    json_object_set_object_member(input, "wallpaper-metadata", json_object_ref(config->wallpaper_metadata));
    json_object_set_array_member(input, "smart-playlists", json_array_ref(config->smart_playlists));
    json_object_set_string_member(input, "project-browser-filter-state", config->project_browser_filter_state);
    g_autoptr(JsonNode) node = json_node_init_object(json_node_alloc(), input);
    g_autofree gchar* json = json_to_string(node, FALSE);
    playlist->group_count = MAX(1u, json_array_get_length(config->smart_playlists));
    g_clear_pointer(&playlist->ratings, json_node_unref);
    playlist->ratings = rating_filter(config);
    playlist->refresh_usec = now_usec + (gint64)config->change_wallpaper_interval * 60 * G_USEC_PER_SEC;
    playlist->timeout_id = g_timeout_add_seconds(60, scan_timeout, playlist);
    g_subprocess_communicate_utf8_async(playlist->scan, json, NULL, scan_finished, g_rc_box_acquire(playlist));
}

void
vivid_playlist_refresh(VividPlaylist* playlist, const VividProducerConfig* config, gint64 now_usec)
{
    if (config->change_wallpaper && !playlist->scan && now_usec >= playlist->refresh_usec)
        start_scan(playlist, config, now_usec);
}

gboolean
vivid_playlist_matches(JsonObject* rule, const gchar* key, const gchar* clock, gboolean dark)
{
    const gchar* display = vivid_json_get_string(rule, "display-key", "");
    const gchar* appearance = vivid_json_get_string(rule, "appearance", "any");
    if (!vivid_json_get_boolean(rule, "enabled", TRUE) || (*display && !g_str_equal(display, key)) ||
        (!g_str_equal(appearance, "any") && !g_str_equal(appearance, dark ? "dark" : "light")))
        return FALSE;

    /* Validated HH:MM strings sort in local civil time. The end is exclusive
     * so adjacent playlists switch once, including across midnight. */
    const gchar* start = vivid_json_get_string(rule, "start", "");
    const gchar* end = vivid_json_get_string(rule, "end", "");
    if (!*start)
        return TRUE;
    gboolean after_start = strcmp(clock, start) >= 0;
    gboolean before_end = strcmp(clock, end) < 0;
    return strcmp(start, end) < 0 ? after_start && before_end : after_start || before_end;
}

static gint
active_rule(const VividPlaylist* playlist, JsonArray* rules, const gchar* key, const gchar* clock)
{
    JsonArray* groups = json_object_get_array_member(playlist->index, "groups");
    for (guint i = 0; i < json_array_get_length(groups); ++i) {
        if (!json_array_get_length(json_array_get_array_element(groups, i)))
            continue;
        if (!json_array_get_length(rules) ||
            vivid_playlist_matches(json_array_get_object_element(rules, i), key, clock, playlist->dark))
            return (gint)i;
    }
    return -1;
}

static JsonObject*
pick_project(JsonObject* index, gint rule, const gchar* current, gint mode, gboolean advance)
{
    JsonArray* items = json_object_get_array_member(index, "items");
    JsonArray* group = json_array_get_array_element(json_object_get_array_member(index, "groups"), rule);
    const guint count = json_array_get_length(group);
    guint position = 0;
    for (; position < count; ++position) {
        JsonObject* item = json_array_get_object_element(items, json_array_get_int_element(group, position));
        if (g_str_equal(current, json_object_get_string_member(item, "path")))
            break;
    }
    if (position < count && (!advance || count == 1))
        return NULL;
    if (mode == 2) {
        /* Draw uniformly from all other entries without retrying or
         * introducing a bias toward the first item after the current one. */
        guint next = g_random_int_range(0, count - (position < count));
        position = next >= position ? next + 1 : next;
    } else if (mode == 1) {
        position = position ? position - 1 : count - 1;
    } else {
        position = position < count ? (position + 1) % count : 0;
    }
    return json_array_get_object_element(items, json_array_get_int_element(group, position));
}

gboolean
vivid_playlist_step(VividPlaylist* playlist, VividProducerConfig* config,
                    const gchar* key, gint64 now_usec, const gchar* clock, gboolean force)
{
    if (!config->change_wallpaper || !key || !*key)
        return FALSE;
    const gchar* path = vivid_display_prefs_project_path(vivid_producer_config_display_prefs(config, key));
    PlaylistCursor* cursor = g_hash_table_lookup(playlist->cursors, key);
    if (!cursor) {
        cursor = g_new0(PlaylistCursor, 1);
        cursor->path = g_strdup(path);
        cursor->rule = -1;
        cursor->since_usec = now_usec;
        cursor->check_membership = TRUE;
        g_hash_table_insert(playlist->cursors, g_strdup(key), cursor);
    } else if (!g_str_equal(cursor->path, path)) {
        /* A manual selection, including a removal, owns the next interval.
         * Property edits never affect this clock. */
        g_free(cursor->path);
        cursor->path = g_strdup(path);
        cursor->since_usec = now_usec;
        cursor->check_membership = FALSE;
        cursor->manual = TRUE;
    }
    if (playlist->failed || !playlist->index || !playlist->appearance_ready || (playlist->scan && !force))
        return FALSE;

    gint rule = active_rule(playlist, config->smart_playlists, key, clock);
    const gboolean advance = force ||
        now_usec - cursor->since_usec >= (gint64)config->change_wallpaper_interval * 60 * G_USEC_PER_SEC;
    const gboolean changed = rule != cursor->rule;
    if (!advance && !changed && !cursor->check_membership)
        return FALSE;
    cursor->rule = rule;
    cursor->check_membership = FALSE;
    if (!advance && cursor->manual)
        return FALSE;
    cursor->manual = FALSE;
    if (advance || changed)
        cursor->since_usec = now_usec;
    if (rule < 0)
        return FALSE;

    /* Updating metadata or rescanning the library must not restart an
     * eligible wallpaper's interval. A replacement gets a full interval. */
    JsonObject* item = pick_project(playlist->index, rule, path, config->change_wallpaper_mode, advance);
    if (!item)
        return FALSE;
    cursor->since_usec = now_usec;
    const gchar* next = json_object_get_string_member(item, "path");
    vivid_producer_config_select_project(config, key, next, json_object_get_string_member(item, "type"));
    g_free(cursor->path);
    cursor->path = g_strdup(next);
    ++playlist->serial;
    g_message("VividProducer: playlist advanced display=%s rule=%d project=%s", key, rule, next);
    return TRUE;
}

guint
vivid_playlist_serial(const VividPlaylist* playlist)
{
    return playlist->serial;
}

JsonObject*
vivid_playlist_status(const VividPlaylist* playlist, const VividProducerConfig* config,
                      const GPtrArray* display_keys, const gchar* clock)
{
    const gboolean ready = playlist->index && playlist->appearance_ready && !playlist->failed;
    JsonObject* status = json_object_new();
    json_object_set_int_member(status, "serial", playlist->serial);
    json_object_set_string_member(status, "appearance", playlist->dark ? "dark" : "light");
    json_object_set_boolean_member(status, "scanning", config->change_wallpaper && !playlist->failed &&
                                   (playlist->scan || (display_keys->len && !ready)));
    json_object_set_boolean_member(status, "failed", playlist->failed);
    JsonObject* active = json_object_new();
    /* A playback cursor describes the last selection. A paused display may
     * have no cursor yet, or its time range or appearance may have changed
     * while the renderer was idle. Match the current schedule read-only. */
    if (config->change_wallpaper && ready) {
        JsonArray* groups = json_object_get_array_member(playlist->index, "groups");
        for (guint i = 0; i < display_keys->len; ++i) {
            const gchar* key = g_ptr_array_index(display_keys, i);
            const gint rule = active_rule(playlist, config->smart_playlists, key, clock);
            if (rule < 0)
                continue;
            JsonObject* entry = json_object_new();
            json_object_set_int_member(entry, "index", rule);
            json_object_set_int_member(entry, "count",
                json_array_get_length(json_array_get_array_element(groups, rule)));
            json_object_set_object_member(active, key, entry);
        }
    }
    json_object_set_object_member(status, "active", active);
    return status;
}
