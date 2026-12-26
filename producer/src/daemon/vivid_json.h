#ifndef VIVID_JSON_H
#define VIVID_JSON_H

#include <json-glib/json-glib.h>

gchar* vivid_json_quote_string(const gchar* text);
const gchar* vivid_json_get_string(const JsonObject* object, const gchar* key, const gchar* fallback);
gboolean vivid_json_get_boolean(const JsonObject* object, const gchar* key, gboolean fallback);
gint32 vivid_json_get_int(const JsonObject* object, const gchar* key, gint32 fallback);
guint32 vivid_json_get_uint(const JsonObject* object, const gchar* key, guint32 fallback);
gdouble vivid_json_get_double(const JsonObject* object, const gchar* key, gdouble fallback);

gboolean vivid_json_read_uint64(JsonNode* node, guint64* value);

#endif
