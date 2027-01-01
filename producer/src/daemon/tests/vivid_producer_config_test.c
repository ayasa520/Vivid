#include <gio/gio.h>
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
test_wallpaper_transition(void)
{
    g_autofree gchar* root = g_dir_make_tmp("vivid-transition-XXXXXX", NULL);
    g_assert_nonnull(root);
    g_autofree gchar* path = g_build_filename(root, "config.json", NULL);
    VividProducerConfig config;
    VividConfigChanges changes;
    vivid_producer_config_init(&config, path);
    g_assert_cmpint(config.wallpaper_transition, ==, VIVID_TRANSITION_FADE);
    g_assert_cmpint(config.wallpaper_transition_duration_ms, ==, 600);

    g_autoptr(JsonNode) patch = json_from_string(
        "{\"wallpaperTransition\":6,\"wallpaperTransitionDuration\":850}", NULL);
    g_assert_true(vivid_producer_config_apply_control(
        &config, VIVID_DISPLAY_CONTROL_SET_STATE, json_node_get_object(patch), &changes, NULL));
    g_assert_false(changes.rebind_outputs);
    g_assert_false(changes.render_device_changed);
    g_assert_true(vivid_producer_config_save(&config));
    vivid_producer_config_reset_defaults(&config);
    g_assert_true(vivid_producer_config_load(&config));
    g_assert_cmpint(config.wallpaper_transition, ==, VIVID_TRANSITION_CIRCLE_OUT);
    g_assert_cmpint(config.wallpaper_transition_duration_ms, ==, 850);
    g_autoptr(JsonNode) snapshot = vivid_producer_config_snapshot(&config);
    JsonObject* global = json_object_get_object_member(json_node_get_object(snapshot), "global");
    g_assert_cmpint(json_object_get_int_member(global, "wallpaper-transition"), ==, 6);
    g_assert_cmpint(json_object_get_int_member(global, "wallpaper-transition-duration"), ==, 850);

    g_autoptr(JsonNode) disable = json_from_string(
        "{\"wallpaper-transition\":0,\"wallpaper-transition-duration\":-1}", NULL);
    g_assert_true(vivid_producer_config_apply_control(
        &config, VIVID_DISPLAY_CONTROL_SET_STATE, json_node_get_object(disable), &changes, NULL));
    g_assert_cmpint(config.wallpaper_transition, ==, VIVID_TRANSITION_NONE);
    g_assert_cmpint(config.wallpaper_transition_duration_ms, ==, 100);
    g_autoptr(JsonNode) long_duration = json_from_string(
        "{\"wallpaper-transition-duration\":9999}", NULL);
    g_assert_true(vivid_producer_config_apply_control(
        &config, VIVID_DISPLAY_CONTROL_SET_STATE, json_node_get_object(long_duration), &changes, NULL));
    g_assert_cmpint(config.wallpaper_transition_duration_ms, ==, 3000);
    g_assert_cmpint(config.wallpaper_transition, ==, VIVID_TRANSITION_NONE);
    vivid_producer_config_clear(&config);
    g_assert_cmpint(g_remove(path), ==, 0);
    g_assert_cmpint(g_rmdir(root), ==, 0);
}

static void
test_upscale_preferences(void)
{
    g_autofree gchar* root = g_dir_make_tmp("vivid-upscale-XXXXXX", NULL);
    g_assert_nonnull(root);
    g_autofree gchar* path = g_build_filename(root, "config.json", NULL);
    VividProducerConfig config;
    vivid_producer_config_init(&config, path);
    g_assert_cmpint(config.video_upscale, ==, 0);
    g_assert_cmpint(config.scene_video_upscale, ==, 0);
    g_assert_cmpint(config.scene_image_upscale, ==, 0);
    VividConfigChanges changes;
    g_autoptr(JsonNode) patch = json_from_string(
        "{\"videoUpscale\":1,\"scene-video-upscale\":2,\"scene-image-upscale\":1,"
        "\"per-output-projects\":{\"DP-1\":{\"project-path\":\"one\",\"saved-projects\":{"
        "\"one\":{\"scene-video-upscale\":0,\"scene-image-upscale\":2},"
        "\"two\":{\"video-upscale\":0}}}}}", NULL);
    g_assert_true(vivid_producer_config_apply_control(
        &config, VIVID_DISPLAY_CONTROL_SET_STATE, json_node_get_object(patch), &changes, NULL));
    VividProducerConfig route = config;
    vivid_display_prefs_apply_settings(vivid_producer_config_display_prefs(&config, "DP-1"), &route);
    g_assert_cmpint(route.video_upscale, ==, 1);
    g_assert_cmpint(route.scene_video_upscale, ==, 0);
    g_assert_cmpint(route.scene_image_upscale, ==, 2);
    g_autoptr(JsonNode) snapshot = vivid_producer_config_snapshot(&config);
    JsonObject* global = json_object_get_object_member(json_node_get_object(snapshot), "global");
    g_assert_cmpint(json_object_get_int_member(global, "video-upscale"), ==, 1);
    g_assert_cmpint(json_object_get_int_member(global, "scene-video-upscale"), ==, 2);
    g_assert_cmpint(json_object_get_int_member(global, "scene-image-upscale"), ==, 1);

    g_autoptr(JsonNode) restore = json_from_string(
        "{\"video-upscale\":3,\"scene-video-upscale\":4,\"scene-image-upscale\":4,"
        "\"per-output-projects\":{\"DP-1\":{\"project-path\":\"one\",\"saved-projects\":{"
        "\"one\":{\"video-upscale\":4,\"scene-video-upscale\":3,\"scene-image-upscale\":3}"
        "}}}}", NULL);
    g_assert_true(vivid_producer_config_apply_control(
        &config, VIVID_DISPLAY_CONTROL_SET_STATE, json_node_get_object(restore), &changes, NULL));
    g_assert_false(changes.rebind_outputs);
    g_assert_true(vivid_producer_config_save(&config));
    vivid_producer_config_reset_defaults(&config);
    g_assert_true(vivid_producer_config_load(&config));
    g_assert_cmpint(config.video_upscale, ==, 3);
    g_assert_cmpint(config.scene_video_upscale, ==, 4);
    g_assert_cmpint(config.scene_image_upscale, ==, 4);
    route = config;
    vivid_display_prefs_apply_settings(vivid_producer_config_display_prefs(&config, "DP-1"), &route);
    g_assert_cmpint(route.video_upscale, ==, 4);
    g_assert_cmpint(route.scene_video_upscale, ==, 3);
    g_assert_cmpint(route.scene_image_upscale, ==, 3);

    /* All three settings persist independently. A wallpaper can override
     * both scene sources without changing the global video preset. */
    g_autoptr(JsonNode) presets = json_from_string(
        "{\"video-upscale\":39,\"scene-video-upscale\":16,\"scene-image-upscale\":15,"
        "\"per-output-projects\":{\"DP-1\":{\"project-path\":\"one\",\"saved-projects\":{"
        "\"one\":{\"scene-video-upscale\":33,\"scene-image-upscale\":41}}}}}", NULL);
    g_assert_true(vivid_producer_config_apply_control(
        &config, VIVID_DISPLAY_CONTROL_SET_STATE, json_node_get_object(presets), &changes, NULL));
    g_assert_false(changes.rebind_outputs);
    g_assert_true(vivid_producer_config_save(&config));
    vivid_producer_config_reset_defaults(&config);
    g_assert_true(vivid_producer_config_load(&config));
    g_assert_cmpint(config.video_upscale, ==, 39);
    g_assert_cmpint(config.scene_video_upscale, ==, 16);
    g_assert_cmpint(config.scene_image_upscale, ==, 15);
    route = config;
    vivid_display_prefs_apply_settings(vivid_producer_config_display_prefs(&config, "DP-1"), &route);
    g_assert_cmpint(route.video_upscale, ==, 39);
    g_assert_cmpint(route.scene_video_upscale, ==, 33);
    g_assert_cmpint(route.scene_image_upscale, ==, 41);
    vivid_producer_config_clear(&config);
    g_assert_cmpint(g_remove(path), ==, 0);
    g_assert_cmpint(g_rmdir(root), ==, 0);
}

static void
test_wallpaper_playback_preferences(void)
{
    g_autofree gchar* root = g_dir_make_tmp("vivid-playback-XXXXXX", NULL);
    g_autofree gchar* path = g_build_filename(root, "config.json", NULL);
    VividProducerConfig config;
    vivid_producer_config_init(&config, path);
    VividConfigChanges changes;
    g_autoptr(JsonNode) initial = json_from_string(
        "{\"mute\":true,\"volume\":63,\"content-fit\":1,\"per-output-projects\":{"
        "\"DP-1\":{\"project-path\":\"a\",\"content-fit\":2,\"saved-projects\":{"
        "\"a\":{\"content-fit\":3,\"mute\":false,\"volume\":0,\"user-properties\":{\"volume\":82}},"
        "\"b\":{\"volume\":90}}},\"DP-2\":{\"project-path\":\"a\",\"mute\":true,"
        "\"saved-projects\":{\"a\":{\"mute\":false}}}}}", NULL);
    g_assert_true(vivid_producer_config_apply_control(
        &config, VIVID_DISPLAY_CONTROL_SET_STATE, json_node_get_object(initial), &changes, NULL));
    g_assert_true(vivid_producer_config_save(&config));
    vivid_producer_config_reset_defaults(&config);
    g_assert_true(vivid_producer_config_load(&config));

    const VividDisplayPrefs* prefs = vivid_producer_config_display_prefs(&config, "DP-1");
    VividProducerConfig route = config;
    vivid_display_prefs_apply_settings(prefs, &route);
    g_assert_cmpint(vivid_display_prefs_content_fit(prefs), ==, 3);
    g_assert_cmpint(route.content_fit, ==, 3);
    g_assert_false(route.mute);
    g_assert_cmpint(route.volume, ==, 0);
    g_autofree gchar* properties = vivid_display_prefs_user_properties_json(prefs);
    g_assert_cmpstr(properties, ==, "{\"volume\":82}");

    route = config;
    vivid_display_prefs_apply_settings(vivid_producer_config_display_prefs(&config, "DP-2"), &route);
    g_assert_true(route.mute);
    g_assert_cmpint(route.content_fit, ==, 1);
    g_assert_cmpint(route.volume, ==, 63);

    const struct {
        const gchar* patch;
        gboolean rebind;
        gint fit;
        gboolean mute;
        gint volume;
    } steps[] = {
        {"{\"per-output-projects\":{\"DP-1\":{\"project-path\":\"a\",\"content-fit\":2,\"mute\":false,"
         "\"saved-projects\":{\"a\":{\"content-fit\":1,\"volume\":100}}}}}", TRUE, 1, TRUE, 100},
        {"{\"volume\":24,\"mute\":false}", FALSE, 1, FALSE, 100},
        {"{\"per-output-projects\":{\"DP-1\":{\"project-path\":\"a\",\"content-fit\":2,"
         "\"saved-projects\":{\"a\":{\"content-fit\":1,\"mute\":true}}}}}", FALSE, 1, TRUE, 24},
        {"{\"per-output-projects\":{\"DP-1\":{\"project-path\":\"a\",\"content-fit\":2,"
         "\"saved-projects\":{\"b\":{\"content-fit\":3,\"volume\":100}}}}}", TRUE, 2, FALSE, 24},
        {"{\"per-output-projects\":{\"DP-1\":{\"project-path\":\"a\"}}}", TRUE, 1, FALSE, 24},
        {"{\"content-fit\":2,\"mute\":true,\"volume\":77}", TRUE, 2, TRUE, 77},
    };
    for (guint i = 0; i < G_N_ELEMENTS(steps); ++i) {
        g_autoptr(JsonNode) patch = json_from_string(steps[i].patch, NULL);
        g_assert_true(vivid_producer_config_apply_control(
            &config, VIVID_DISPLAY_CONTROL_SET_STATE, json_node_get_object(patch), &changes, NULL));
        g_assert_cmpint(changes.rebind_outputs, ==, steps[i].rebind);
        route = config;
        vivid_display_prefs_apply_settings(vivid_producer_config_display_prefs(&config, "DP-1"), &route);
        g_assert_cmpint(route.content_fit, ==, steps[i].fit);
        g_assert_cmpint(route.mute, ==, steps[i].mute);
        g_assert_cmpint(route.volume, ==, steps[i].volume);
    }
    vivid_producer_config_clear(&config);
    g_assert_cmpint(g_remove(path), ==, 0);
    g_assert_cmpint(g_rmdir(root), ==, 0);
}

static void
test_wallpaper_sources(void)
{
    g_autofree gchar* root = g_dir_make_tmp("vivid-library-XXXXXX", NULL);
    g_autofree gchar* path = g_build_filename(root, "config.json", NULL);
    VividProducerConfig config;
    VividConfigChanges changes;
    vivid_producer_config_init(&config, path);
    g_assert_true(g_file_set_contents(path, "{\"change-wallpaper-directory-path\":\"/old\"}", -1, NULL));
    g_assert_true(vivid_producer_config_load(&config));
    g_autoptr(JsonNode) old = vivid_producer_config_snapshot(&config);
    JsonObject* legacy = json_object_get_object_member(json_node_get_object(old), "global");
    g_assert_false(json_object_has_member(legacy, "wallpaper-sources"));
    g_assert_cmpstr(json_object_get_string_member(legacy, "change-wallpaper-directory-path"), ==, "/old");

    g_autoptr(JsonNode) patch = json_from_string(
        "{\"wallpaperSources\":[{\"type\":\"folder\",\"path\":\"/local\"},"
        "{\"type\":\"steam\",\"path\":\"/external\"},"
        "{\"type\":\"video\",\"path\":\"/海 风.mp4\"},"
        "{\"type\":\"steam\",\"path\":\"/games\"}]}", NULL);
    g_assert_true(vivid_producer_config_apply_control(
        &config, VIVID_DISPLAY_CONTROL_SET_STATE, json_node_get_object(patch), &changes, NULL));
    g_assert_false(changes.rebind_outputs);
    g_assert_true(vivid_producer_config_save(&config));
    vivid_producer_config_reset_defaults(&config);
    g_assert_cmpuint(config.scene_library_paths->len, ==, 0);
    g_assert_true(vivid_producer_config_load(&config));
    g_assert_cmpuint(config.scene_library_paths->len, ==, 2);
    g_assert_cmpstr(g_ptr_array_index(config.scene_library_paths, 0), ==, "/external");
    g_assert_cmpstr(g_ptr_array_index(config.scene_library_paths, 1), ==, "/games");
    g_autoptr(JsonNode) snapshot = vivid_producer_config_snapshot(&config);
    JsonObject* global = json_object_get_object_member(json_node_get_object(snapshot), "global");
    g_assert_true(json_array_equal(json_object_get_array_member(global, "wallpaper-sources"),
                                  json_object_get_array_member(json_node_get_object(patch), "wallpaper-sources")));
    g_assert_cmpstr(json_object_get_string_member(global, "change-wallpaper-directory-path"), ==, "/external");

    const gchar* invalid[] = {
        "{}", "[1]", "[{}]", "[{\"type\":\"video\",\"path\":42}]",
        "[{\"type\":\"web\",\"path\":\"/test\"}]", "[{\"type\":\"steam\",\"path\":\"\"}]",
    };
    for (guint i = 0; i < G_N_ELEMENTS(invalid); ++i) {
        g_autofree gchar* text = g_strdup_printf("{\"mute\":true,\"wallpaper-sources\":%s}", invalid[i]);
        g_autoptr(JsonNode) bad = json_from_string(text, NULL);
        g_autoptr(GError) error = NULL;
        g_assert_false(vivid_producer_config_apply_control(
            &config, VIVID_DISPLAY_CONTROL_SET_STATE, json_node_get_object(bad), &changes, &error));
        g_assert_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA);
        g_assert_false(config.mute);
        g_assert_cmpuint(json_array_get_length(config.wallpaper_sources), ==, 4);
    }
    g_autoptr(JsonNode) clear = json_from_string(
        "{\"wallpaper-sources\":[],\"change-wallpaper-directory-path\":\"/old\"}", NULL);
    g_assert_true(vivid_producer_config_apply_control(
        &config, VIVID_DISPLAY_CONTROL_SET_STATE, json_node_get_object(clear), &changes, NULL));
    g_assert_cmpuint(config.scene_library_paths->len, ==, 0);
    g_assert_cmpuint(json_array_get_length(config.wallpaper_sources), ==, 0);
    vivid_producer_config_clear(&config);
    g_assert_cmpint(g_remove(path), ==, 0);
    g_assert_cmpint(g_rmdir(root), ==, 0);
}

static void
test_scene_asset_sources(void)
{
    g_autofree gchar* root = g_dir_make_tmp("vivid-scene-assets-XXXXXX", NULL);
    g_assert_nonnull(root);
    g_autofree gchar* config_path = g_build_filename(root, "config.json", NULL);
    g_autofree gchar* pack = g_build_filename(root, "my pack", NULL);
    g_autofree gchar* materials = g_build_filename(pack, "materials", NULL);
    g_assert_cmpint(g_mkdir_with_parents(materials, 0700), ==, 0);
    VividProducerConfig config;
    VividConfigChanges changes;
    vivid_producer_config_init(&config, config_path);
    g_assert_false(config.use_library_shaders);
    g_assert_cmpstr(config.scene_assets_directory, ==, "");

    g_autoptr(JsonObject) patch = json_object_new();
    json_object_set_string_member(patch, "sceneShaderSource", "library");
    json_object_set_string_member(patch, "sceneAssetsDirectory", pack);
    g_assert_true(vivid_producer_config_apply_control(
        &config, VIVID_DISPLAY_CONTROL_SET_STATE, patch, &changes, NULL));
    g_assert_false(changes.rebind_outputs);
    g_assert_true(config.use_library_shaders);
    g_assert_cmpstr(config.scene_assets_directory, ==, pack);
    g_assert_true(vivid_producer_config_save(&config));
    vivid_producer_config_reset_defaults(&config);
    g_assert_true(vivid_producer_config_load(&config));
    g_assert_true(config.use_library_shaders);
    g_assert_cmpstr(config.scene_assets_directory, ==, pack);
    g_autoptr(JsonNode) snapshot = vivid_producer_config_snapshot(&config);
    JsonObject* global = json_object_get_object_member(json_node_get_object(snapshot), "global");
    g_assert_cmpstr(json_object_get_string_member(global, "scene-shader-source"), ==, "library");
    g_assert_cmpstr(json_object_get_string_member(global, "scene-assets-directory"), ==, pack);
    g_assert_false(json_object_has_member(global, "scene-texture-source"));

    g_autoptr(GError) error = NULL;
    json_object_set_string_member(patch, "scene-shader-source", "auto");
    g_assert_false(vivid_producer_config_apply_control(
        &config, VIVID_DISPLAY_CONTROL_SET_STATE, patch, &changes, &error));
    g_assert_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA);
    g_clear_error(&error);
    json_object_set_string_member(patch, "scene-shader-source", "builtin");
    json_object_set_string_member(patch, "scene-assets-directory", root);
    g_assert_false(vivid_producer_config_apply_control(
        &config, VIVID_DISPLAY_CONTROL_SET_STATE, patch, &changes, &error));
    g_assert_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT);
    g_assert_nonnull(strstr(error->message, root));
    g_assert_true(config.use_library_shaders);
    g_assert_cmpstr(config.scene_assets_directory, ==, pack);

    g_autoptr(JsonNode) reset = json_from_string("{\"resetDefaults\":true}", NULL);
    g_assert_true(vivid_producer_config_apply_control(
        &config, VIVID_DISPLAY_CONTROL_SET_STATE, json_node_get_object(reset), &changes, NULL));
    g_assert_false(config.use_library_shaders);
    g_assert_cmpstr(config.scene_assets_directory, ==, "");
    vivid_producer_config_clear(&config);

    g_autofree gchar* apps = g_build_filename(root, "steamapps", NULL);
    g_autofree gchar* common = g_build_filename(apps, "common", NULL);
    g_autofree gchar* install = g_build_filename(common, "wallpaper_engine", NULL);
    g_autofree gchar* assets = g_build_filename(install, "assets", NULL);
    g_autofree gchar* fonts = g_build_filename(assets, "fonts", NULL);
    g_autofree gchar* project = g_build_filename(apps, "workshop", "content", "431960", "1", NULL);
    g_assert_cmpint(g_mkdir_with_parents(fonts, 0700), ==, 0);
    g_autofree gchar* sibling = g_build_filename(install, "shaders", NULL);
    g_assert_cmpint(g_mkdir(sibling, 0700), ==, 0);
    g_autofree gchar* detected = vivid_scene_steam_assets_path(project);
    g_autofree gchar* selected = vivid_scene_steam_assets_path(root);
    g_autofree gchar* nested = vivid_scene_custom_assets_path(install);
    g_assert_cmpstr(detected, ==, assets);
    g_assert_cmpstr(selected, ==, assets);
    g_assert_cmpstr(nested, ==, assets);
    if (g_strcmp0(g_getenv("VIVID_SCENE_SHARED_ASSETS"), "0") != 0) {
        g_autoptr(GPtrArray) libraries = g_ptr_array_new();
        g_ptr_array_add(libraries, "/");
        g_ptr_array_add(libraries, root);
        g_autofree gchar* custom = vivid_scene_resolve_assets_directory(pack, libraries, project);
        g_assert_cmpstr(custom, ==, pack);
        if (!g_getenv("VIVID_SCENE_ASSETS_DIR")) {
            g_autofree gchar* automatic = vivid_scene_resolve_assets_directory("", libraries, NULL);
            g_assert_cmpstr(automatic, ==, assets);
        }
    }

    g_assert_cmpint(g_remove(config_path), ==, 0);
    const gchar* folders[] = {fonts, assets, sibling, install, common, apps, materials, pack, root};
    for (guint i = 0; i < G_N_ELEMENTS(folders); ++i)
        g_assert_cmpint(g_rmdir(folders[i]), ==, 0);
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
    g_test_add_func("/config/wallpaper-transition", test_wallpaper_transition);
    g_test_add_func("/config/upscale-preferences", test_upscale_preferences);
    g_test_add_func("/config/wallpaper-playback-preferences", test_wallpaper_playback_preferences);
    g_test_add_func("/config/wallpaper-sources", test_wallpaper_sources);
    g_test_add_func("/config/scene-asset-sources", test_scene_asset_sources);
    g_test_add_func("/config/output-changes", test_output_changes);
    return g_test_run();
}
