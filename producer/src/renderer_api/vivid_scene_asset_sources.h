#pragma once

#include <glib.h>
#include <glib/gstdio.h>
#include <unistd.h>

G_BEGIN_DECLS

static inline const gchar*
vivid_scene_shader_source(gboolean use_library)
{
    return use_library ? "library" : "builtin";
}

static inline gboolean
vivid_scene_valid_shader_source(const gchar* value)
{
    return g_strcmp0(value, "builtin") == 0 || g_strcmp0(value, "library") == 0;
}

static inline gboolean
vivid_scene_assets_readable(const gchar* directory)
{
    return directory && *directory && g_file_test(directory, G_FILE_TEST_IS_DIR) &&
        g_access(directory, R_OK | X_OK) == 0;
}

/* A partial library is useful too. Required files are checked when a scene
 * actually requests them. Never fill holes in a custom library from Steam. */
static inline gboolean
vivid_scene_is_assets_directory(const gchar* directory)
{
    static const gchar* const groups[] = {
        "materials", "shaders", "fonts", "effects", "models", "particles",
        "scripts", "presets", "scenes", "datasets", "quickeffects", "zcompat",
    };
    if (!vivid_scene_assets_readable(directory))
        return FALSE;
    for (guint i = 0; i < G_N_ELEMENTS(groups); ++i) {
        g_autofree gchar* group = g_build_filename(directory, groups[i], NULL);
        if (vivid_scene_assets_readable(group))
            return TRUE;
    }
    return FALSE;
}

static inline gchar*
vivid_scene_custom_assets_path(const gchar* input)
{
    if (!input || !*input)
        return g_strdup("");
    g_autofree gchar* expanded = g_str_has_prefix(input, "~/")
        ? g_build_filename(g_get_home_dir(), input + 2, NULL)
        : g_strdup(input);
    if (!g_path_is_absolute(expanded))
        return NULL;
    g_autofree gchar* path = g_canonicalize_filename(expanded, NULL);
    /* The installation directory may also have an unrelated shaders
     * folder, so test the conventional assets root before the parent. */
    g_autofree gchar* child = g_build_filename(path, "assets", NULL);
    if (vivid_scene_is_assets_directory(child))
        return g_steal_pointer(&child);
    return vivid_scene_is_assets_directory(path) ? g_steal_pointer(&path) : NULL;
}

/* Both a Steam library root and a folder inside it are accepted. */
static inline gchar*
vivid_scene_steam_assets_path(const gchar* input)
{
    if (!input || !*input)
        return NULL;
    g_autofree gchar* current = g_str_has_prefix(input, "~/")
        ? g_build_filename(g_get_home_dir(), input + 2, NULL)
        : g_canonicalize_filename(input, NULL);
    static const gchar* const names[] = {"steamapps", "SteamApps", "Steamapps"};
    while (g_strcmp0(current, G_DIR_SEPARATOR_S) != 0) {
        for (guint i = 0; i < G_N_ELEMENTS(names); ++i) {
            g_autofree gchar* directory = g_build_filename(
                current, names[i], "common", "wallpaper_engine", "assets", NULL);
            if (vivid_scene_assets_readable(directory))
                return g_steal_pointer(&directory);
        }
        gchar* parent = g_path_get_dirname(current);
        g_free(current);
        current = parent;
    }
    return NULL;
}

static inline gchar*
vivid_scene_resolve_assets_directory(const gchar* custom,
                                     const GPtrArray* libraries,
                                     const gchar* project)
{
    if (g_strcmp0(g_getenv("VIVID_SCENE_SHARED_ASSETS"), "0") == 0)
        return g_strdup("");
    /* A saved path may be temporarily unavailable. Keep it explicit so
     * remounting the drive can recover without switching sources. */
    if (custom && *custom)
        return g_strdup(custom);
    const gchar* override_dir = g_getenv("VIVID_SCENE_ASSETS_DIR");
    if (vivid_scene_assets_readable(override_dir))
        return g_strdup(override_dir);
    for (guint i = 0; libraries && i < libraries->len; ++i) {
        const gchar* library = (const gchar*)g_ptr_array_index(libraries, i);
        gchar* directory = vivid_scene_steam_assets_path(library);
        if (directory)
            return directory;
    }
    gchar* directory = vivid_scene_steam_assets_path(project);
    return directory ? directory : g_strdup("");
}

G_END_DECLS
