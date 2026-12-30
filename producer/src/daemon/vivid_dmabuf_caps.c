/*
 * Protocol optimization changes in this file are derived from waywallen.
 * Source: local reference tree waywallen/ and upstream https://github.com/waywallen/waywallen.
 * Copyright owner for the waywallen-derived protocol optimization code:
 * https://github.com/hypengw <hypengwip@gmail.com>.
 */

#include "vivid_dmabuf_caps.h"
#include "vivid_json.h"
#include "../protocol/vivid_display_protocol.h"

#include <drm_fourcc.h>
#include <stdarg.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>

void
vivid_set_buffer_error(GError** error, const gchar* format, ...)
{
    if (!error || *error)
        return;

    va_list args;
    va_start(args, format);
    *error = g_error_new_valist(g_quark_from_static_string("vivid-producer-buffer-error"), 0, format, args);
    va_end(args);
}

void
vivid_consumer_dmabuf_caps_free(VividConsumerDmaBufCaps* caps)
{
    if (!caps)
        return;

    g_free(caps->backend);
    g_free(caps->probe);
    g_free(caps->render_node);
    g_free(caps->device_uuid);
    g_free(caps->driver_uuid);
    g_array_unref(caps->fourccs);
    g_array_unref(caps->implicit_linear_fourccs);
    g_array_unref(caps->modifiers);
    g_free(caps);
}

static gboolean
hex_uuid_to_bytes(const gchar* text, guint8 out_uuid[VIVID_DMABUF_DEVICE_UUID_BYTES])
{
    if (!text || !*text || !out_uuid)
        return FALSE;

    gchar compact[(VIVID_DMABUF_DEVICE_UUID_BYTES * 2) + 1] = {0};
    guint cursor = 0;
    for (const gchar* p = text; *p; p++) {
        if (*p == '-')
            continue;
        if (!g_ascii_isxdigit(*p) || cursor >= sizeof(compact) - 1)
            return FALSE;
        compact[cursor++] = *p;
    }
    if (cursor != VIVID_DMABUF_DEVICE_UUID_BYTES * 2)
        return FALSE;

    for (guint i = 0; i < VIVID_DMABUF_DEVICE_UUID_BYTES; i++) {
        gchar byte_text[3] = {compact[i * 2], compact[i * 2 + 1], '\0'};
        gchar* end = NULL;
        const guint64 value = g_ascii_strtoull(byte_text, &end, 16);
        if (!end || *end != '\0' || value > 0xff)
            return FALSE;
        out_uuid[i] = (guint8)value;
    }
    return TRUE;
}

static gboolean
dmabuf_identity_fill_render_node(VividDmaBufDeviceIdentity* identity, const gchar* render_node)
{
    if (!identity)
        return FALSE;

    identity->drm_render_major = 0;
    identity->drm_render_minor = 0;
    g_strlcpy(identity->render_node, render_node ? render_node : "", sizeof(identity->render_node));

    if (!render_node || !*render_node)
        return FALSE;

    struct stat st;
    if (stat(render_node, &st) != 0 || !S_ISCHR(st.st_mode))
        return FALSE;

    identity->drm_render_major = (guint32)major(st.st_rdev);
    identity->drm_render_minor = (guint32)minor(st.st_rdev);
    return TRUE;
}

void
vivid_dmabuf_identity_from_gpu(VividDmaBufDeviceIdentity* identity, const VividGpuDevice* gpu)
{
    if (!identity || !gpu)
        return;

    memcpy(identity->device_uuid,
           gpu->uuid,
           MIN((gsize)sizeof(identity->device_uuid), (gsize)sizeof(gpu->uuid)));
    memcpy(identity->driver_uuid,
           gpu->driver_uuid,
           MIN((gsize)sizeof(identity->driver_uuid), (gsize)sizeof(gpu->driver_uuid)));
    identity->drm_render_major = gpu->drm_render_major;
    identity->drm_render_minor = gpu->drm_render_minor;
    g_strlcpy(identity->render_node, gpu->render_node, sizeof(identity->render_node));

    /*
     * VK_EXT_physical_device_drm is authoritative when present, but keeping a
     * stat() fallback makes same-device negotiation robust on stacks that
     * resolve a render node yet leave the DRM properties unset. The fallback
     * records kernel device numbers only; path strings remain diagnostics.
     */
    if ((identity->drm_render_major == 0 && identity->drm_render_minor == 0) && gpu->render_node[0]) {
        (void)dmabuf_identity_fill_render_node(identity, gpu->render_node);
    }
}

static void
consumer_dmabuf_caps_parse_uuid(JsonObject* object,
                                const gchar* member,
                                gchar** out_text,
                                guint8 out_uuid[VIVID_DMABUF_DEVICE_UUID_BYTES])
{
    const gchar* text = vivid_json_get_string(object, member, "");
    *out_text = g_strdup(text);
    if (*text && !hex_uuid_to_bytes(text, out_uuid)) {
        g_warning("VividProducer: consumer caps ignored malformed %s='%s'", member, text);
        memset(out_uuid, 0, VIVID_DMABUF_DEVICE_UUID_BYTES);
    }
}

static gboolean
consumer_dmabuf_caps_parse_sync_caps(JsonObject* object, const gchar* member_name,
                                       guint32* flags, GError** error)
{
    if (!json_object_has_member(object, member_name))
        return TRUE;

    JsonNode* member = json_object_get_member(object, member_name);
    if (!member || !JSON_NODE_HOLDS_ARRAY(member)) {
        vivid_set_buffer_error(error,
                               "consumer protocol error: dmabufCaps.%s must be an array",
                               member_name);
        return FALSE;
    }

    JsonArray* values = json_node_get_array(member);
    const guint length = json_array_get_length(values);
    for (guint i = 0; i < length; i++) {
        JsonNode* node = json_array_get_element(values, i);
        if (!node || !JSON_NODE_HOLDS_VALUE(node) || json_node_get_value_type(node) != G_TYPE_STRING) {
            vivid_set_buffer_error(error,
                                   "consumer protocol error: dmabufCaps.%s[%u] must be a string",
                                   member_name,
                                   i);
            return FALSE;
        }
        const gchar* cap = json_node_get_string(node);
        if (g_strcmp0(cap, "implicit") == 0) {
            *flags |= VIVID_DMABUF_SYNC_CAP_IMPLICIT;
        } else if (g_strcmp0(cap, VIVID_DISPLAY_SYNC_CAP_ACQUIRE_FD) == 0) {
            *flags |= VIVID_DMABUF_SYNC_CAP_ACQUIRE_FD;
        } else if (g_strcmp0(cap, VIVID_DISPLAY_SYNC_CAP_ACQUIRE_READY) == 0) {
            *flags |= VIVID_DMABUF_SYNC_CAP_ACQUIRE_READY;
        } else if (g_strcmp0(cap, VIVID_DISPLAY_SYNC_CAP_RELEASE_SYNC_FILE) == 0) {
            *flags |= VIVID_DMABUF_SYNC_CAP_SYNC_FILE_RELEASE;
        } else if (g_strcmp0(cap, VIVID_DISPLAY_SYNC_CAP_RELEASE_SYNCOBJ) == 0 ||
                   g_strcmp0(cap, "release-syncobj") == 0 ||
                   g_strcmp0(cap, "syncobj-binary") == 0) {
            *flags |= VIVID_DMABUF_SYNC_CAP_SYNCOBJ_BINARY;
        } else if (g_strcmp0(cap, "syncobj-timeline") == 0) {
            *flags |= VIVID_DMABUF_SYNC_CAP_SYNCOBJ_TIMELINE;
        } else {
            g_message(
                "VividProducer: consumer caps ignored unknown %s[%u]=%s", member_name, i, cap ? cap : "(null)");
        }
    }
    return TRUE;
}

static gboolean
consumer_dmabuf_caps_parse_color_caps(VividConsumerDmaBufCaps* caps, JsonObject* object, GError** error)
{
    if (!json_object_has_member(object, VIVID_JSON_DMABUF_CAPS_COLOR_CAPS))
        return TRUE;

    JsonNode* member = json_object_get_member(object, VIVID_JSON_DMABUF_CAPS_COLOR_CAPS);
    if (!member || !JSON_NODE_HOLDS_ARRAY(member)) {
        vivid_set_buffer_error(error,
                               "consumer protocol error: dmabufCaps.%s must be an array",
                               VIVID_JSON_DMABUF_CAPS_COLOR_CAPS);
        return FALSE;
    }

    JsonArray* values = json_node_get_array(member);
    const guint length = json_array_get_length(values);
    for (guint i = 0; i < length; i++) {
        JsonNode* node = json_array_get_element(values, i);
        if (!node || !JSON_NODE_HOLDS_VALUE(node) || json_node_get_value_type(node) != G_TYPE_STRING) {
            vivid_set_buffer_error(error,
                                   "consumer protocol error: dmabufCaps.%s[%u] must be a string",
                                   VIVID_JSON_DMABUF_CAPS_COLOR_CAPS,
                                   i);
            return FALSE;
        }
        const gchar* cap = json_node_get_string(node);
        if (g_strcmp0(cap, "srgb") == 0) {
            caps->peer_caps.color_caps |= VIVID_DMABUF_COLOR_CAP_SRGB;
        } else if (g_strcmp0(cap, "linear") == 0) {
            caps->peer_caps.color_caps |= VIVID_DMABUF_COLOR_CAP_LINEAR;
        } else if (g_strcmp0(cap, "bt601") == 0) {
            caps->peer_caps.color_caps |= VIVID_DMABUF_COLOR_CAP_BT601;
        } else if (g_strcmp0(cap, "bt709") == 0) {
            caps->peer_caps.color_caps |= VIVID_DMABUF_COLOR_CAP_BT709;
        } else if (g_strcmp0(cap, "bt2020") == 0) {
            caps->peer_caps.color_caps |= VIVID_DMABUF_COLOR_CAP_BT2020;
        } else if (g_strcmp0(cap, "full-range") == 0) {
            caps->peer_caps.color_caps |= VIVID_DMABUF_COLOR_CAP_RANGE_FULL;
        } else if (g_strcmp0(cap, "limited-range") == 0) {
            caps->peer_caps.color_caps |= VIVID_DMABUF_COLOR_CAP_RANGE_LIMITED;
        } else if (g_strcmp0(cap, "premultiplied-alpha") == 0) {
            caps->peer_caps.color_caps |= VIVID_DMABUF_COLOR_CAP_ALPHA_PREMULTIPLIED;
        } else if (g_strcmp0(cap, "straight-alpha") == 0) {
            caps->peer_caps.color_caps |= VIVID_DMABUF_COLOR_CAP_ALPHA_STRAIGHT;
        } else {
            g_message(
                "VividProducer: consumer caps ignored unknown colorCaps[%u]=%s", i, cap ? cap : "(null)");
        }
    }
    return TRUE;
}

static gboolean
consumer_dmabuf_caps_parse_relay_modes(VividConsumerDmaBufCaps* caps, JsonObject* object, GError** error)
{
    if (!json_object_has_member(object, VIVID_JSON_DMABUF_CAPS_RELAY_MODES)) {
        vivid_set_buffer_error(error,
                               "consumer protocol error: dmabufCaps.%s must advertise %s",
                               VIVID_JSON_DMABUF_CAPS_RELAY_MODES,
                               VIVID_DISPLAY_RELAY_CAP_SHADOW);
        return FALSE;
    }

    JsonNode* member = json_object_get_member(object, VIVID_JSON_DMABUF_CAPS_RELAY_MODES);
    if (!member || !JSON_NODE_HOLDS_ARRAY(member)) {
        vivid_set_buffer_error(error,
                               "consumer protocol error: dmabufCaps.%s must be an array",
                               VIVID_JSON_DMABUF_CAPS_RELAY_MODES);
        return FALSE;
    }

    JsonArray* values = json_node_get_array(member);
    const guint length = json_array_get_length(values);
    for (guint i = 0; i < length; i++) {
        JsonNode* node = json_array_get_element(values, i);
        if (!node || !JSON_NODE_HOLDS_VALUE(node) || json_node_get_value_type(node) != G_TYPE_STRING) {
            vivid_set_buffer_error(error,
                                   "consumer protocol error: dmabufCaps.%s[%u] must be a string",
                                   VIVID_JSON_DMABUF_CAPS_RELAY_MODES,
                                   i);
            return FALSE;
        }

        const gchar* mode = json_node_get_string(node);
        if (g_strcmp0(mode, VIVID_DISPLAY_RELAY_CAP_SHADOW) == 0) {
            caps->peer_caps.relay_modes |= VIVID_DMABUF_RELAY_MODE_SHADOW_COPY;
        } else if (g_strcmp0(mode, VIVID_DISPLAY_RELAY_CAP_DIRECT) == 0) {
            caps->peer_caps.relay_modes |= VIVID_DMABUF_RELAY_MODE_DIRECT_IMPORT;
        } else {
            g_message("VividProducer: consumer caps ignored unknown relayModes[%u]=%s",
                      i,
                      mode ? mode : "(null)");
        }
    }

    if (!(caps->peer_caps.relay_modes & VIVID_DMABUF_RELAY_MODE_SHADOW_COPY)) {
        vivid_set_buffer_error(error,
                               "consumer protocol error: dmabufCaps.%s must contain %s",
                               VIVID_JSON_DMABUF_CAPS_RELAY_MODES,
                               VIVID_DISPLAY_RELAY_CAP_SHADOW);
        return FALSE;
    }
    return TRUE;
}

static void
consumer_dmabuf_caps_parse_render_node_identity(VividConsumerDmaBufCaps* caps)
{
    const gboolean drm_identity_known =
        dmabuf_identity_fill_render_node(&caps->peer_caps.identity, caps->render_node);

    if (vivid_dmabuf_uuid_is_known(caps->peer_caps.identity.device_uuid)) {
        caps->identity_mode = "uuid";
        return;
    }

    if (drm_identity_known) {
        caps->identity_mode = "drm-render-node";
        g_message("VividProducer: consumer backend=%s did not provide "
                  "deviceUuid; using renderNode=%s DRM identity %u:%u for "
                  "DMA-BUF same-device negotiation",
                  caps->backend && *caps->backend ? caps->backend : "(unknown)",
                  caps->render_node,
                  caps->peer_caps.identity.drm_render_major,
                  caps->peer_caps.identity.drm_render_minor);
        return;
    }

    if (caps->render_node && *caps->render_node) {
        caps->identity_mode = "render-node-only";
        g_message("VividProducer: consumer backend=%s did not provide "
                  "deviceUuid; renderNode=%s could not be resolved to a DRM "
                  "character-device identity and is diagnostic only. The "
                  "DMA-BUF picker will use the conservative cross-GPU path",
                  caps->backend && *caps->backend ? caps->backend : "(unknown)",
                  caps->render_node);
        return;
    }

    caps->identity_mode = "unknown";
}

static gboolean
consumer_dmabuf_caps_parse_extent_caps(VividConsumerDmaBufCaps* caps, JsonObject* object, GError** error)
{
    if (!json_object_has_member(object, VIVID_JSON_DMABUF_CAPS_EXTENT_MAX))
        return TRUE;

    JsonNode* member = json_object_get_member(object, VIVID_JSON_DMABUF_CAPS_EXTENT_MAX);
    if (!member || !JSON_NODE_HOLDS_OBJECT(member)) {
        vivid_set_buffer_error(error,
                               "consumer protocol error: dmabufCaps.%s must be an object",
                               VIVID_JSON_DMABUF_CAPS_EXTENT_MAX);
        return FALSE;
    }

    JsonObject* extent = json_node_get_object(member);
    guint64 width = 0;
    guint64 height = 0;
    if ((json_object_has_member(extent, VIVID_JSON_EXTENT_MAX_WIDTH) &&
         (!vivid_json_read_uint64(json_object_get_member(extent, VIVID_JSON_EXTENT_MAX_WIDTH), &width) ||
          width > G_MAXUINT32)) ||
        (json_object_has_member(extent, VIVID_JSON_EXTENT_MAX_HEIGHT) &&
         (!vivid_json_read_uint64(json_object_get_member(extent, VIVID_JSON_EXTENT_MAX_HEIGHT), &height) ||
          height > G_MAXUINT32))) {
        vivid_set_buffer_error(error,
                               "consumer protocol error: dmabufCaps.%s width/height must be uint32",
                               VIVID_JSON_DMABUF_CAPS_EXTENT_MAX);
        return FALSE;
    }

    caps->peer_caps.extent_max_w = (guint32)width;
    caps->peer_caps.extent_max_h = (guint32)height;
    return TRUE;
}

static gboolean
uint32_array_contains(GArray* array, guint32 value)
{
    if (!array)
        return FALSE;
    for (guint i = 0; i < array->len; i++) {
        if (g_array_index(array, guint32, i) == value)
            return TRUE;
    }
    return FALSE;
}

static void
uint32_array_append_unique(GArray* array, guint32 value)
{
    if (uint32_array_contains(array, value))
        return;
    g_array_append_val(array, value);
}

static gboolean
consumer_dmabuf_caps_parse_uint32_array(GArray* array,
                                        JsonObject* object,
                                        const gchar* member,
                                        GError** error)
{
    if (!json_object_has_member(object, member))
        return TRUE;

    JsonNode* array_node = json_object_get_member(object, member);
    if (!array_node || !JSON_NODE_HOLDS_ARRAY(array_node)) {
        vivid_set_buffer_error(error, "consumer protocol error: dmabufCaps.%s must be an array", member);
        return FALSE;
    }

    JsonArray* values = json_node_get_array(array_node);
    const guint length = json_array_get_length(values);
    for (guint i = 0; i < length; i++) {
        JsonNode* node = json_array_get_element(values, i);
        guint64 value = 0;
        if (!vivid_json_read_uint64(node, &value) || value > G_MAXUINT32) {
            vivid_set_buffer_error(
                error, "consumer protocol error: dmabufCaps.%s[%u] must be uint32", member, i);
            return FALSE;
        }
        uint32_array_append_unique(array, (guint32)value);
    }
    return TRUE;
}

static gboolean
consumer_dmabuf_caps_parse_memory_hints(VividConsumerDmaBufCaps* caps, JsonObject* object, GError** error)
{
    if (!json_object_has_member(object, VIVID_JSON_DMABUF_CAPS_MEMORY_HINTS))
        return TRUE;

    JsonNode* member = json_object_get_member(object, VIVID_JSON_DMABUF_CAPS_MEMORY_HINTS);
    if (!member || !JSON_NODE_HOLDS_ARRAY(member)) {
        vivid_set_buffer_error(error,
                               "consumer protocol error: dmabufCaps.%s must be an array",
                               VIVID_JSON_DMABUF_CAPS_MEMORY_HINTS);
        return FALSE;
    }

    JsonArray* hints = json_node_get_array(member);
    const guint length = json_array_get_length(hints);
    for (guint i = 0; i < length; i++) {
        JsonNode* node = json_array_get_element(hints, i);
        if (!node || !JSON_NODE_HOLDS_VALUE(node) || json_node_get_value_type(node) != G_TYPE_STRING) {
            vivid_set_buffer_error(error,
                                   "consumer protocol error: dmabufCaps.%s[%u] must be a string",
                                   VIVID_JSON_DMABUF_CAPS_MEMORY_HINTS,
                                   i);
            return FALSE;
        }
        const gchar* hint = json_node_get_string(node);
        if (g_strcmp0(hint, "host-visible") == 0) {
            caps->peer_caps.memory_hints |= VIVID_DMABUF_MEMORY_HINT_HOST_VISIBLE;
        } else if (g_strcmp0(hint, "device-local") == 0) {
            caps->peer_caps.memory_hints |= VIVID_DMABUF_MEMORY_HINT_DEVICE_LOCAL;
        } else if (g_strcmp0(hint, "implicit-linear") == 0) {
            caps->peer_caps.memory_hints |= VIVID_DMABUF_MEMORY_HINT_LINEAR_ONLY_RESERVED;
        } else {
            g_message("VividProducer: consumer caps ignored unknown memoryHints[%u]=%s",
                      i,
                      hint ? hint : "(null)");
        }
    }
    return TRUE;
}

static gboolean
consumer_dmabuf_caps_parse_modifiers(VividConsumerDmaBufCaps* caps, JsonObject* object, GError** error)
{
    if (!json_object_has_member(object, VIVID_JSON_DMABUF_CAPS_MODIFIERS))
        return TRUE;

    JsonNode* member = json_object_get_member(object, VIVID_JSON_DMABUF_CAPS_MODIFIERS);
    if (!member || !JSON_NODE_HOLDS_ARRAY(member)) {
        vivid_set_buffer_error(error,
                               "consumer protocol error: dmabufCaps.%s must be an array",
                               VIVID_JSON_DMABUF_CAPS_MODIFIERS);
        return FALSE;
    }

    JsonArray* values = json_node_get_array(member);
    const guint length = json_array_get_length(values);
    for (guint i = 0; i < length; i++) {
        JsonNode* entry_node = json_array_get_element(values, i);
        if (!entry_node || !JSON_NODE_HOLDS_OBJECT(entry_node)) {
            vivid_set_buffer_error(error,
                                   "consumer protocol error: dmabufCaps.%s[%u] must be an object",
                                   VIVID_JSON_DMABUF_CAPS_MODIFIERS,
                                   i);
            return FALSE;
        }
        JsonObject* entry = json_node_get_object(entry_node);
        guint64 fourcc = 0;
        guint64 modifier = 0;
        guint64 plane_count = 0;
        if (!vivid_json_read_uint64(json_object_get_member(entry, VIVID_JSON_DMABUF_CAPS_FOURCC),
                                    &fourcc) ||
            !vivid_json_read_uint64(json_object_get_member(entry, VIVID_JSON_DMABUF_CAPS_MODIFIER),
                                    &modifier) ||
            !vivid_json_read_uint64(json_object_get_member(entry, VIVID_JSON_DMABUF_CAPS_PLANE_COUNT),
                                    &plane_count) ||
            plane_count == 0 || plane_count > VIVID_DISPLAY_DMABUF_MAX_PLANES || fourcc > G_MAXUINT32) {
            vivid_set_buffer_error(error,
                                   "consumer protocol error: dmabufCaps.%s[%u] requires uint32 fourcc, "
                                   "uint64 modifier, and planeCount in 1..%u",
                                   VIVID_JSON_DMABUF_CAPS_MODIFIERS,
                                   i,
                                   VIVID_DISPLAY_DMABUF_MAX_PLANES);
            return FALSE;
        }
        JsonNode* direct = json_object_get_member(entry, VIVID_JSON_DMABUF_CAPS_DIRECT);
        if (direct && json_node_get_value_type(direct) != G_TYPE_BOOLEAN) {
            vivid_set_buffer_error(error, "dmabufCaps.modifiers[%u].direct must be a boolean", i);
            return FALSE;
        }
        VividDmaBufModifierCap cap = {
            .fourcc = (guint32)fourcc,
            .modifier = vivid_dmabuf_modifier_is_linear(modifier) ? DRM_FORMAT_MOD_LINEAR : modifier,
            .plane_count = (guint32)plane_count,
            .direct = direct && json_node_get_boolean(direct) && modifier != DRM_FORMAT_MOD_INVALID,
        };
        g_array_append_val(caps->modifiers, cap);
        uint32_array_append_unique(caps->fourccs, cap.fourcc);
        if (cap.modifier == DRM_FORMAT_MOD_LINEAR)
            uint32_array_append_unique(caps->implicit_linear_fourccs, cap.fourcc);
    }
    return TRUE;
}

static void
add_implicit_linear_format(GArray* modifiers, guint32 fourcc)
{
    for (guint i = 0; i < modifiers->len; i++) {
        const VividDmaBufModifierCap* cap = &g_array_index(modifiers, VividDmaBufModifierCap, i);
        if (cap->fourcc == fourcc && cap->modifier == DRM_FORMAT_MOD_LINEAR && cap->plane_count == 1)
            return;
    }
    const VividDmaBufModifierCap linear = {
        .fourcc = fourcc,
        .modifier = DRM_FORMAT_MOD_LINEAR,
        .plane_count = 1,
    };
    g_array_append_val(modifiers, linear);
}

VividConsumerDmaBufCaps*
vivid_consumer_dmabuf_caps_parse(JsonObject* root, GError** error)
{
    JsonNode* caps_node = root && json_object_has_member(root, VIVID_JSON_CONSUMER_CAPS_DMABUF_CAPS)
                              ? json_object_get_member(root, VIVID_JSON_CONSUMER_CAPS_DMABUF_CAPS)
                              : NULL;
    if (!caps_node || !JSON_NODE_HOLDS_OBJECT(caps_node)) {
        vivid_set_buffer_error(error,
                               "consumer protocol error: missing required object dmabufCaps.version=%u",
                               VIVID_CONSUMER_DMABUF_CAPS_VERSION);
        return NULL;
    }
    JsonObject* object = json_node_get_object(caps_node);

    guint64 version_value = 0;
    if (!vivid_json_read_uint64(json_object_get_member(object, VIVID_JSON_DMABUF_CAPS_VERSION),
                                &version_value) ||
        version_value > G_MAXUINT32) {
        vivid_set_buffer_error(error,
                               "consumer protocol error: dmabufCaps.%s must be uint32 and equal %u",
                               VIVID_JSON_DMABUF_CAPS_VERSION,
                               VIVID_CONSUMER_DMABUF_CAPS_VERSION);
        return NULL;
    }

    const guint32 version = (guint32)version_value;
    if (version != VIVID_CONSUMER_DMABUF_CAPS_VERSION) {
        vivid_set_buffer_error(error,
                               "consumer protocol error: dmabufCaps.version=%u is unsupported; "
                               "this producer requires version=%u",
                               version,
                               VIVID_CONSUMER_DMABUF_CAPS_VERSION);
        return NULL;
    }

    g_autoptr(VividConsumerDmaBufCaps) caps = g_new0(VividConsumerDmaBufCaps, 1);
    caps->fourccs = g_array_new(FALSE, FALSE, sizeof(guint32));
    caps->implicit_linear_fourccs = g_array_new(FALSE, FALSE, sizeof(guint32));
    caps->modifiers = g_array_new(FALSE, FALSE, sizeof(VividDmaBufModifierCap));
    caps->backend = g_strdup(vivid_json_get_string(object, VIVID_JSON_DMABUF_CAPS_BACKEND, ""));
    caps->probe = g_strdup(vivid_json_get_string(object, VIVID_JSON_DMABUF_CAPS_PROBE, ""));
    caps->render_node = g_strdup(vivid_json_get_string(object, VIVID_JSON_DMABUF_CAPS_RENDER_NODE, ""));
    caps->skips_external_only_modifiers =
        vivid_json_get_boolean(object, VIVID_JSON_DMABUF_CAPS_SKIPS_EXTERNAL_ONLY_MODIFIERS, FALSE);

    if (!consumer_dmabuf_caps_parse_uint32_array(
            caps->fourccs, object, VIVID_JSON_DMABUF_CAPS_FOURCCS, error) ||
        !consumer_dmabuf_caps_parse_uint32_array(
            caps->implicit_linear_fourccs, object, VIVID_JSON_DMABUF_CAPS_IMPLICIT_LINEAR_FOURCCS, error) ||
        !consumer_dmabuf_caps_parse_modifiers(caps, object, error) ||
        !consumer_dmabuf_caps_parse_memory_hints(caps, object, error) ||
        !consumer_dmabuf_caps_parse_sync_caps(object, VIVID_JSON_DMABUF_CAPS_SYNC_CAPS,
                                               &caps->peer_caps.sync_caps, error) ||
        !consumer_dmabuf_caps_parse_sync_caps(object, VIVID_JSON_DMABUF_CAPS_DIRECT_RELEASE_CAPS,
                                               &caps->peer_caps.direct_release_caps, error) ||
        !consumer_dmabuf_caps_parse_color_caps(caps, object, error) ||
        !consumer_dmabuf_caps_parse_relay_modes(caps, object, error) ||
        !consumer_dmabuf_caps_parse_extent_caps(caps, object, error)) {
        return NULL;
    }
    consumer_dmabuf_caps_parse_uuid(object,
                                    VIVID_JSON_DMABUF_CAPS_DEVICE_UUID,
                                    &caps->device_uuid,
                                    caps->peer_caps.identity.device_uuid);
    consumer_dmabuf_caps_parse_uuid(object,
                                    VIVID_JSON_DMABUF_CAPS_DRIVER_UUID,
                                    &caps->driver_uuid,
                                    caps->peer_caps.identity.driver_uuid);
    if (caps->peer_caps.color_caps == 0)
        caps->peer_caps.color_caps = VIVID_DMABUF_DEFAULT_COLOR_CAPS;

    consumer_dmabuf_caps_parse_render_node_identity(caps);

    for (guint i = 0; i < caps->implicit_linear_fourccs->len; i++) {
        const guint32 fourcc = g_array_index(caps->implicit_linear_fourccs, guint32, i);
        if (!uint32_array_contains(caps->fourccs, fourcc)) {
            vivid_set_buffer_error(
                error,
                "consumer protocol error: dmabufCaps.%s contains fourcc=0x%08x missing from dmabufCaps.%s",
                VIVID_JSON_DMABUF_CAPS_IMPLICIT_LINEAR_FOURCCS,
                fourcc,
                VIVID_JSON_DMABUF_CAPS_FOURCCS);
            return NULL;
        }
        add_implicit_linear_format(caps->modifiers, fourcc);
    }

    if (caps->modifiers->len == 0) {
        vivid_set_buffer_error(error,
                               "consumer backend=%s sent dmabufCaps.version=%u but no importable "
                               "(fourcc, modifier, planeCount) tuples",
                               caps->backend && *caps->backend ? caps->backend : "(unknown)",
                               version);
        return NULL;
    }

    const guint32 sync = caps->peer_caps.sync_caps;
    if (!(sync & VIVID_DMABUF_SYNC_CAP_ACQUIRE_FD) ||
        !(sync & (VIVID_DMABUF_SYNC_CAP_SYNCOBJ_BINARY | VIVID_DMABUF_SYNC_CAP_SYNC_FILE_RELEASE))) {
        vivid_set_buffer_error(error,
                               "consumer backend=%s dmabufCaps.version=%u requires explicit-sync-fd "
                               "and drm-syncobj-release or sync-file-release (syncCaps=0x%x)",
                               caps->backend && *caps->backend ? caps->backend : "(unknown)",
                               version, sync);
        return NULL;
    }

    /* Publish the view only after the last possible GArray reallocation.
     * A consumer may advertise many more formats than any one renderer. */
    caps->peer_caps.formats.modifiers = (const VividDmaBufModifierCap*)caps->modifiers->data;
    caps->peer_caps.formats.n_modifiers = caps->modifiers->len;
    return g_steal_pointer(&caps);
}

gboolean
vivid_consumer_dmabuf_caps_supports_fourcc(const VividConsumerDmaBufCaps* caps, guint32 fourcc)
{
    return uint32_array_contains(caps->fourccs, fourcc);
}

gboolean
vivid_consumer_dmabuf_caps_supports_modifier(const VividConsumerDmaBufCaps* caps,
                                             guint32 fourcc,
                                             guint64 modifier)
{
    if (vivid_dmabuf_modifier_is_linear(modifier))
        return uint32_array_contains(caps->implicit_linear_fourccs, fourcc);

    for (guint i = 0; i < caps->modifiers->len; i++) {
        const VividDmaBufModifierCap cap = g_array_index(caps->modifiers, VividDmaBufModifierCap, i);
        if (cap.fourcc == fourcc && cap.modifier == modifier)
            return TRUE;
    }
    return FALSE;
}
