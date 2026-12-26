#include "vivid_json.h"

#include <errno.h>
#include <math.h>

gchar*
vivid_json_quote_string(const gchar* text)
{
    /* Diagnostics can contain filenames and byte-limited worker messages.
     * C string escapes for those bytes are not valid in a JSON response. */
    g_autofree gchar* valid = g_utf8_make_valid(text, -1);
    g_autoptr(JsonNode) node = json_node_init_string(json_node_alloc(), valid);
    return json_to_string(node, FALSE);
}

static JsonNode*
value_member(const JsonObject* object, const gchar* key)
{
    JsonNode* node = object ? json_object_get_member((JsonObject*)object, key) : NULL;
    return node && JSON_NODE_HOLDS_VALUE(node) ? node : NULL;
}

const gchar*
vivid_json_get_string(const JsonObject* object, const gchar* key, const gchar* fallback)
{
    JsonNode* node = value_member(object, key);
    const gchar* text = node ? json_node_get_string(node) : NULL;
    return text ? text : fallback;
}

gboolean
vivid_json_get_boolean(const JsonObject* object, const gchar* key, gboolean fallback)
{
    JsonNode* node = value_member(object, key);
    return node ? json_node_get_boolean(node) : fallback;
}

static JsonNode*
number_member(const JsonObject* object, const gchar* key)
{
    JsonNode* node = value_member(object, key);
    if (!node)
        return NULL;
    const GType type = json_node_get_value_type(node);
    return type == G_TYPE_INT64 || type == G_TYPE_DOUBLE ? node : NULL;
}

gint32
vivid_json_get_int(const JsonObject* object, const gchar* key, gint32 fallback)
{
    JsonNode* node = number_member(object, key);
    return node ? (gint32)json_node_get_int(node) : fallback;
}

guint32
vivid_json_get_uint(const JsonObject* object, const gchar* key, guint32 fallback)
{
    JsonNode* node = number_member(object, key);
    if (!node)
        return fallback;
    const gint64 value = json_node_get_int(node);
    return (guint32)CLAMP(value, 0, G_MAXUINT32);
}

gdouble
vivid_json_get_double(const JsonObject* object, const gchar* key, gdouble fallback)
{
    JsonNode* node = number_member(object, key);
    return node ? json_node_get_double(node) : fallback;
}

gboolean
vivid_json_read_uint64(JsonNode* node, guint64* value)
{
    if (!node || !JSON_NODE_HOLDS_VALUE(node))
        return FALSE;

    /* Modifiers and request IDs may be strings to preserve all 64 bits
     * across JSON implementations that store numbers as doubles. */
    const GType type = json_node_get_value_type(node);
    if (type == G_TYPE_STRING) {
        const gchar* text = json_node_get_string(node);
        if (!text || !g_ascii_isdigit(*text))
            return FALSE;
        gchar* end = NULL;
        errno = 0;
        const guint64 parsed = g_ascii_strtoull(text, &end, 0);
        if (errno == ERANGE || *end != '\0')
            return FALSE;
        *value = parsed;
        return TRUE;
    }
    if (type == G_TYPE_DOUBLE) {
        const gdouble number = json_node_get_double(node);
        /* G_MAXUINT64 rounds up to 2^64 as a double. */
        if (!isfinite(number) || number < 0 || number >= 0x1p64 || floor(number) != number)
            return FALSE;
        *value = (guint64)number;
        return TRUE;
    }
    if (type != G_TYPE_INT64)
        return FALSE;
    const gint64 number = json_node_get_int(node);
    if (number < 0)
        return FALSE;
    *value = (guint64)number;
    return TRUE;
}
