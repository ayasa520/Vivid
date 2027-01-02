#include "../vivid_playlist.h"
#include "../../protocol/vivid_display_protocol.h"

#include <glib/gstdio.h>

static gboolean
apply(VividProducerConfig* config, VividPlaylist* playlist, const gchar* json)
{
    g_autoptr(JsonNode) node = json_from_string(json, NULL);
    g_assert_nonnull(node);
    JsonObject* patch = json_node_get_object(node);
    VividConfigChanges changes;
    if (!vivid_producer_config_apply_control(config, VIVID_DISPLAY_CONTROL_SET_STATE, patch, &changes, NULL))
        return FALSE;
    g_assert_false(changes.rebind_outputs);
    if (playlist)
        vivid_playlist_configure(playlist, config, patch);
    return TRUE;
}

static void
test_config(void)
{
    g_autofree gchar* root = g_dir_make_tmp("vivid-playlist-config-XXXXXX", NULL);
    g_autofree gchar* path = g_build_filename(root, "config.json", NULL);
    VividProducerConfig config;
    vivid_producer_config_init(&config, path);
    g_assert_true(apply(&config, NULL,
        "{\"wallpaperMetadata\":{\"workshop:42\":{\"favorite\":true,\"tags\":[\"海\"]}},"
        "\"smartPlaylists\":[{\"name\":\"Dawn\",\"start\":\"05:00\",\"end\":\"07:30\","
        "\"appearance\":\"dark\",\"favorites-only\":true,\"match-all-tags\":true,\"tags\":[\"海\"]}]}"));
    g_assert_true(vivid_producer_config_save(&config));
    g_autoptr(JsonNode) original = vivid_producer_config_snapshot(&config);
    vivid_producer_config_reset_defaults(&config);
    g_assert_cmpuint(json_array_get_length(config.smart_playlists), ==, 0);
    g_assert_cmpuint(json_object_get_size(config.wallpaper_metadata), ==, 0);
    g_assert_true(vivid_producer_config_load(&config));
    g_autoptr(JsonNode) loaded = vivid_producer_config_snapshot(&config);
    g_assert_true(json_node_equal(original, loaded));
    const gchar* bad[] = {
        "\"smart-playlists\":[null]", "\"smart-playlists\":[{}]",
        "\"smart-playlists\":[{\"name\":\"x\",\"appearance\":\"black\"}]",
        "\"smart-playlists\":[{\"name\":\"x\",\"start\":\"12:00\"}]",
        "\"smart-playlists\":[{\"name\":\"x\",\"start\":\"24:00\",\"end\":\"12:00\"}]",
        "\"smart-playlists\":[{\"name\":\"x\",\"start\":\"11:60\",\"end\":\"12:00\"}]",
        "\"smart-playlists\":[{\"name\":\"x\",\"start\":\"12:00\",\"end\":\"12:00\"}]",
        "\"smart-playlists\":[{\"name\":\"x\",\"tags\":[1]}]",
        "\"smart-playlists\":[{\"name\":\"x\",\"items\":[null]}]",
        "\"smart-playlists\":[{\"name\":\"x\",\"excluded\":[\"\"]}]",
        "\"smart-playlists\":[{\"name\":\"x\",\"auto-fill\":1}]",
        "\"smart-playlists\":[{\"name\":\"x\",\"enabled\":1}]",
        "\"wallpaper-metadata\":{\"item\":{\"favorite\":1}}",
        "\"wallpaper-metadata\":{\"item\":{\"tags\":[\"\"]}}",
    };
    for (guint i = 0; i < G_N_ELEMENTS(bad); ++i) {
        g_autofree gchar* patch = g_strdup_printf("{\"mute\":true,%s}", bad[i]);
        g_assert_false(apply(&config, NULL, patch));
        g_autoptr(JsonNode) after = vivid_producer_config_snapshot(&config);
        g_assert_true(json_node_equal(loaded, after));
    }
    vivid_producer_config_clear(&config);
    g_assert_cmpint(g_remove(path), ==, 0);
    g_assert_cmpint(g_rmdir(root), ==, 0);
}

static void
test_conditions(void)
{
    g_autoptr(JsonObject) rule = json_object_new();
    g_assert_true(vivid_playlist_matches(rule, "A", "12:00", FALSE));
    json_object_set_string_member(rule, "appearance", "dark");
    json_object_set_string_member(rule, "display-key", "A");
    json_object_set_string_member(rule, "start", "18:15");
    json_object_set_string_member(rule, "end", "06:00");
    g_assert_false(vivid_playlist_matches(rule, "A", "18:14", TRUE));
    g_assert_true(vivid_playlist_matches(rule, "A", "18:15", TRUE));
    g_assert_true(vivid_playlist_matches(rule, "A", "00:00", TRUE));
    g_assert_false(vivid_playlist_matches(rule, "A", "06:00", TRUE));
    g_assert_false(vivid_playlist_matches(rule, "A", "01:00", FALSE));
    g_assert_false(vivid_playlist_matches(rule, "B", "01:00", TRUE));
    json_object_set_string_member(rule, "appearance", "light");
    json_object_set_string_member(rule, "end", "20:30");
    g_assert_true(vivid_playlist_matches(rule, "A", "18:15", FALSE));
    g_assert_false(vivid_playlist_matches(rule, "A", "20:30", FALSE));
    json_object_set_boolean_member(rule, "enabled", FALSE);
    g_assert_false(vivid_playlist_matches(rule, "A", "19:00", FALSE));
}

static void
finish_scan(VividPlaylist* playlist, const VividProducerConfig* config, const GPtrArray* keys)
{
    for (;;) {
        g_autoptr(JsonObject) status = vivid_playlist_status(playlist, config, keys, "21:00");
        g_assert_false(json_object_get_boolean_member(status, "failed"));
        if (!json_object_get_boolean_member(status, "scanning"))
            break;
        g_main_context_iteration(NULL, TRUE);
    }
}

static const gchar*
selection(VividProducerConfig* config, const gchar* key)
{
    return vivid_display_prefs_project_path(vivid_producer_config_display_prefs(config, key));
}

static void
assert_match(VividPlaylist* playlist, const VividProducerConfig* config, const GPtrArray* keys,
             const gchar* clock, const gchar* key, gint rule, guint count)
{
    g_autoptr(JsonObject) status = vivid_playlist_status(playlist, config, keys, clock);
    g_assert_false(json_object_get_boolean_member(status, "scanning"));
    g_assert_false(json_object_get_boolean_member(status, "failed"));
    JsonObject* active = json_object_get_object_member(status, "active");
    if (rule < 0) {
        g_assert_false(json_object_has_member(active, key));
        return;
    }
    JsonObject* match = json_object_get_object_member(active, key);
    g_assert_cmpint(json_object_get_int_member(match, "index"), ==, rule);
    g_assert_cmpuint(json_object_get_int_member(match, "count"), ==, count);
}

static void
test_rotation(void)
{
    g_autofree gchar* root = g_dir_make_tmp("vivid-rotation-XXXXXX", NULL);
    g_autofree gchar* a = g_build_filename(root, "A.mp4", NULL);
    g_autofree gchar* b = g_build_filename(root, "B.mp4", NULL);
    g_assert_true(g_file_set_contents(a, "", 0, NULL));
    g_assert_true(g_file_set_contents(b, "", 0, NULL));
    VividProducerConfig config;
    vivid_producer_config_init(&config, NULL);
    VividPlaylist* playlist = vivid_playlist_new();
    g_autofree gchar* patch = g_strdup_printf(
        "{\"change-wallpaper\":true,\"change-wallpaper-mode\":0,\"change-wallpaper-interval\":1,"
        "\"wallpaper-sources\":[{\"type\":\"folder\",\"path\":\"%s\"}],"
        "\"wallpaper-metadata\":{\"path:%s\":{\"favorite\":true}},"
        "\"smart-playlists\":[{\"name\":\"empty\",\"tags\":[\"missing\"]},"
        "{\"name\":\"night\",\"display-key\":\"DP-1\",\"favorites-only\":true,\"start\":\"21:00\",\"end\":\"07:00\"},"
        "{\"name\":\"fallback\"}]}", root, b);
    g_assert_true(apply(&config, playlist, patch));
    gint64 now = g_get_monotonic_time();
    const gint64 minute = 60 * G_USEC_PER_SEC;
    g_autoptr(GPtrArray) keys = g_ptr_array_new();
    g_autoptr(JsonObject) offline = vivid_playlist_status(playlist, &config, keys, NULL);
    g_assert_false(json_object_get_boolean_member(offline, "scanning"));
    g_ptr_array_add(keys, "DP-1");
    g_ptr_array_add(keys, "DP-2");

    /* Opening settings can pause every renderer before the first tick.
     * The schedule must still track time without selecting a wallpaper. */
    g_autoptr(JsonObject) initial = vivid_playlist_status(playlist, &config, keys, "20:59");
    g_assert_true(json_object_get_boolean_member(initial, "scanning"));
    vivid_playlist_refresh(playlist, &config, now);
    finish_scan(playlist, &config, keys);
    assert_match(playlist, &config, keys, "20:59", "DP-1", 2, 2);
    assert_match(playlist, &config, keys, "21:00", "DP-1", 1, 1);
    assert_match(playlist, &config, keys, "21:00", "DP-2", 2, 2);
    g_assert_cmpuint(vivid_playlist_serial(playlist), ==, 0);
    g_assert_cmpstr(selection(&config, "DP-1"), ==, "");
    g_assert_true(vivid_playlist_step(playlist, &config, "DP-1", now, "20:59", FALSE));
    g_assert_cmpstr(selection(&config, "DP-1"), ==, a);
    assert_match(playlist, &config, keys, "21:00", "DP-1", 1, 1);
    g_assert_cmpstr(selection(&config, "DP-1"), ==, a);
    g_assert_true(vivid_playlist_step(playlist, &config, "DP-1", now, "21:00", FALSE));
    g_assert_cmpstr(selection(&config, "DP-1"), ==, b);
    g_assert_false(vivid_playlist_step(playlist, &config, "DP-1", now, "21:00", TRUE));
    g_assert_true(vivid_playlist_step(playlist, &config, "DP-2", now, "21:00", FALSE));
    g_assert_cmpstr(selection(&config, "DP-2"), ==, a);
    g_assert_false(vivid_playlist_step(playlist, &config, "DP-2", now + minute - 1, "21:00", FALSE));
    now += minute;
    vivid_playlist_refresh(playlist, &config, now);
    g_assert_false(vivid_playlist_step(playlist, &config, "DP-2", now, "21:01", FALSE));
    finish_scan(playlist, &config, keys);
    g_assert_true(vivid_playlist_step(playlist, &config, "DP-2", now, "21:01", FALSE));
    g_assert_cmpstr(selection(&config, "DP-2"), ==, b);
    g_assert_false(vivid_playlist_step(playlist, &config, "DP-1", now, "21:01", FALSE));
    g_assert_true(vivid_playlist_step(playlist, &config, "DP-2", now, "21:01", TRUE));
    g_assert_cmpstr(selection(&config, "DP-2"), ==, a);
    config.change_wallpaper_mode = 1;
    g_assert_true(vivid_playlist_step(playlist, &config, "DP-2", now, "21:01", TRUE));
    g_assert_cmpstr(selection(&config, "DP-2"), ==, b);
    config.change_wallpaper_mode = 2;
    g_assert_true(vivid_playlist_step(playlist, &config, "DP-2", now, "21:01", TRUE));
    g_assert_cmpstr(selection(&config, "DP-2"), ==, a);
    vivid_producer_config_select_project(&config, "DP-1", a, "video");
    g_assert_false(vivid_playlist_step(playlist, &config, "DP-1", now, "21:01", FALSE));
    g_assert_cmpstr(selection(&config, "DP-1"), ==, a);
    g_assert_true(vivid_playlist_step(playlist, &config, "DP-1", now, "21:01", TRUE));
    g_assert_cmpstr(selection(&config, "DP-1"), ==, b);
    const VividDisplayPrefs* prefs = vivid_producer_config_display_prefs(&config, "DP-1");
    g_assert_cmpuint(json_object_get_size(prefs->saved_projects), ==, 0);

    g_assert_true(apply(&config, playlist, "{\"smart-playlists\":[{\"name\":\"off\",\"enabled\":false}]}"));
    vivid_playlist_refresh(playlist, &config, now);
    finish_scan(playlist, &config, keys);
    assert_match(playlist, &config, keys, "21:01", "DP-1", -1, 0);
    g_assert_false(vivid_playlist_step(playlist, &config, "DP-1", now, "21:01", TRUE));
    g_assert_cmpstr(selection(&config, "DP-1"), ==, b);
    g_autofree gchar* manual = g_strdup_printf(
        "{\"smart-playlists\":[{\"name\":\"manual\",\"auto-fill\":false,"
        "\"items\":[\"path:%s\",\"path:%s\"]}],\"change-wallpaper-mode\":0}", b, a);
    g_assert_true(apply(&config, playlist, manual));
    vivid_playlist_refresh(playlist, &config, now);
    finish_scan(playlist, &config, keys);
    g_assert_false(vivid_playlist_step(playlist, &config, "DP-1", now, "21:01", FALSE));
    g_assert_true(vivid_playlist_step(playlist, &config, "DP-3", now, "21:01", FALSE));
    g_assert_cmpstr(selection(&config, "DP-3"), ==, b);
    vivid_playlist_forget_display(playlist, "DP-3");
    assert_match(playlist, &config, keys, "21:01", "DP-3", -1, 0);

    /* Refreshing the index half way through an interval neither advances
     * nor postpones a wallpaper that remains in the same playlist. */
    g_assert_true(apply(&config, playlist, "{\"wallpaper-metadata\":{}}"));
    vivid_playlist_refresh(playlist, &config, now + minute / 2);
    finish_scan(playlist, &config, keys);
    assert_match(playlist, &config, keys, "21:01", "DP-1", 0, 2);
    g_assert_false(vivid_playlist_step(playlist, &config, "DP-1", now + minute / 2, "21:01", FALSE));
    g_assert_true(vivid_playlist_step(playlist, &config, "DP-1", now + minute, "21:02", FALSE));
    g_assert_cmpstr(selection(&config, "DP-1"), ==, a);
    g_assert_true(apply(&config, playlist, "{\"change-wallpaper\":false}"));
    g_assert_false(vivid_playlist_step(playlist, &config, "DP-1", now, "21:01", TRUE));
    vivid_playlist_free(playlist);
    vivid_producer_config_clear(&config);
    g_assert_cmpint(g_remove(a), ==, 0);
    g_assert_cmpint(g_remove(b), ==, 0);
    g_assert_cmpint(g_rmdir(root), ==, 0);
}

int
main(int argc, char** argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/playlist/config", test_config);
    g_test_add_func("/playlist/conditions", test_conditions);
    g_test_add_func("/playlist/rotation", test_rotation);
    return g_test_run();
}
