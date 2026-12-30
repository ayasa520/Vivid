/*
 * Protocol optimization changes in this file are derived from waywallen.
 * Source: local reference tree waywallen/ and upstream https://github.com/waywallen/waywallen.
 * Copyright owner for the waywallen-derived protocol optimization code:
 * https://github.com/hypengw <hypengwip@gmail.com>.
 */

#define _GNU_SOURCE

#include "vivid_display_consumer_buffer_paintable.h"
#include "vivid_drm_sync.h"
#include "vivid_vulkan_backend.h"
#include "vivid_vulkan_blit.h"
#include "vivid_display_protocol_json.h"
#ifdef VIVID_HAVE_WAYLAND_DIRECT
#include "vivid_wayland_direct.h"
#include <gdk/wayland/gdkwayland.h>
#endif

#include <errno.h>
#include <graphene.h>
#include <gtk/gtk.h>
#include <json-glib/json-glib.h>
#include <math.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define VIVID_DISPLAY_CONSUMER_BUFFER_PAINTABLE_ERROR \
    (vivid_display_consumer_buffer_paintable_error_quark())

typedef enum
{
    VIVID_DISPLAY_CONSUMER_BUFFER_PAINTABLE_ERROR_PROTOCOL,
    VIVID_DISPLAY_CONSUMER_BUFFER_PAINTABLE_ERROR_DMABUF,
} VividDisplayConsumerBufferPaintableError;

enum {
    MAX_DMABUF_PLANES = 4,
};

typedef struct
{
    gint    fd;
    guint32 fd_index;
    guint32 stride;
    guint32 offset;
} VividDmaBufPlane;

typedef struct
{
    guint32 index;
    guint   slot;
    guint64 size;
    guint   n_planes;
    VividDmaBufPlane planes[MAX_DMABUF_PLANES];
    ww_vk_backend_t*       vk_backend;
    ww_vk_imported_image_t vk_image;
    gboolean               has_vk_image;
} VividDmaBufBuffer;

typedef struct
{
    guint64   generation;
    guint32   width;
    guint32   height;
    guint32   fourcc;
    guint64   modifier;
    gint      drm_fd;
    gboolean  premultiplied;
    guint8    device_uuid[VK_UUID_SIZE];
#ifdef VIVID_HAVE_WAYLAND_DIRECT
    VividWaylandPool* pool;
#endif
    GPtrArray* buffers;
    GdkDmabufTextureBuilder* shadow_builder;
    GUnixFDList* shadow_fds;
} VividDmaBufGeneration;

typedef struct
{
    gint         drm_fd;
    guint64      generation;
    guint32      buffer_index;
    const gchar* context;
} VividReleaseSignalContext;

typedef struct
{
    GdkDisplay*   display;
    guint8        uuid[VK_UUID_SIZE];
    ww_vk_owned_t vk;
} VividRelayDevice;

struct _VividDisplayConsumerBufferPaintable
{
    GObject parent_instance;

    GPtrArray*  generations;
    GdkTexture* texture;
#ifdef VIVID_HAVE_WAYLAND_DIRECT
    GdkSurface* surface;
    VividWaylandDirect* direct;
    VividWaylandView* view;
#endif

    guint32 current_width;
    guint32 current_height;

    gboolean have_config;
    gfloat   source[4];
    gfloat   dest[4];
    guint    transform;
    gfloat   clear[4];

    VividRelayDevice* relay;
    ww_vk_blitter_t   vk_blitter;
};

static void vivid_display_consumer_buffer_paintable_iface_init(
    GdkPaintableInterface* iface);
static void clear_state(VividDisplayConsumerBufferPaintable* self,
                        gboolean                             invalidate);
static gboolean ensure_vulkan_relay(VividDisplayConsumerBufferPaintable* self,
                                     const guint8 expected_device_uuid[VK_UUID_SIZE],
                                     GError**                             error);
static gboolean import_shadow_buffer(VividDisplayConsumerBufferPaintable* self,
                                     VividDmaBufGeneration*               generation,
                                     VividDmaBufBuffer*                   buffer,
                                     GError**                             error);

G_DEFINE_TYPE_WITH_CODE(
    VividDisplayConsumerBufferPaintable,
    vivid_display_consumer_buffer_paintable,
    G_TYPE_OBJECT,
    G_IMPLEMENT_INTERFACE(GDK_TYPE_PAINTABLE,
                          vivid_display_consumer_buffer_paintable_iface_init))

static GQuark
vivid_display_consumer_buffer_paintable_error_quark(void)
{
    return g_quark_from_static_string("vivid_display_consumer_buffer_paintable-error");
}

static gboolean
hex_uuid_to_bytes(const gchar* text,
                  guint8       out_uuid[VK_UUID_SIZE])
{
    if (!text || !*text || !out_uuid)
        return FALSE;

    gchar compact[(VK_UUID_SIZE * 2) + 1] = {0};
    guint cursor = 0;
    for (const gchar* p = text; *p; p++) {
        if (*p == '-')
            continue;
        if (!g_ascii_isxdigit(*p) || cursor >= sizeof(compact) - 1)
            return FALSE;
        compact[cursor++] = *p;
    }
    if (cursor != VK_UUID_SIZE * 2)
        return FALSE;

    for (guint i = 0; i < VK_UUID_SIZE; i++) {
        gchar byte_text[3] = {compact[i * 2], compact[i * 2 + 1], '\0'};
        gchar* end = NULL;
        const guint64 value = g_ascii_strtoull(byte_text, &end, 16);
        if (!end || *end != '\0' || value > 0xff)
            return FALSE;
        out_uuid[i] = (guint8)value;
    }
    return TRUE;
}

static void
uuid_bytes_to_hex(const guint8 uuid[VK_UUID_SIZE],
                  gchar        out_text[(VK_UUID_SIZE * 2) + 1])
{
    for (guint i = 0; i < VK_UUID_SIZE; i++)
        g_snprintf(out_text + (i * 2), 3, "%02x", uuid[i]);
}

static void
buffer_free(gpointer data)
{
    VividDmaBufBuffer* buffer = data;
    if (!buffer)
        return;

    for (guint i = 0; i < buffer->n_planes; i++) {
        if (buffer->planes[i].fd >= 0)
            close(buffer->planes[i].fd);
        buffer->planes[i].fd = -1;
    }
    if (buffer->has_vk_image && buffer->vk_backend && buffer->vk_backend->loaded)
        ww_vk_destroy_imported_image(buffer->vk_backend, &buffer->vk_image);
    buffer->has_vk_image = FALSE;
    g_free(buffer);
}

static void
generation_free(gpointer data)
{
    VividDmaBufGeneration* generation = data;
    if (!generation)
        return;

#ifdef VIVID_HAVE_WAYLAND_DIRECT
    vivid_wayland_pool_free(generation->pool);
#endif
    g_clear_object(&generation->shadow_builder);
    g_clear_object(&generation->shadow_fds);
    g_clear_pointer(&generation->buffers, g_ptr_array_unref);
    if (generation->drm_fd >= 0)
        close(generation->drm_fd);
    g_free(generation);
}

static const gchar*
json_object_get_string_member_default(JsonObject*  object,
                                      const gchar* member,
                                      const gchar* fallback)
{
    if (!object || !json_object_has_member(object, member))
        return fallback;

    JsonNode* node = json_object_get_member(object, member);
    if (!node || !JSON_NODE_HOLDS_VALUE(node) ||
        json_node_get_value_type(node) != G_TYPE_STRING)
        return fallback;

    const gchar* value = json_node_get_string(node);
    return value ? value : fallback;
}

static gboolean
json_member_get_uint64(JsonObject*  object,
                       const gchar* member,
                       guint64      fallback,
                       guint64*     out_value)
{
    if (!object || !out_value)
        return FALSE;
    if (!json_object_has_member(object, member)) {
        *out_value = fallback;
        return TRUE;
    }

    JsonNode* node = json_object_get_member(object, member);
    if (!node || !JSON_NODE_HOLDS_VALUE(node))
        return FALSE;

    const GType value_type = json_node_get_value_type(node);
    if (value_type == G_TYPE_STRING) {
        const gchar* text = json_node_get_string(node);
        if (!text || !*text)
            return FALSE;

        gchar* end = NULL;
        errno = 0;
        const guint64 value = g_ascii_strtoull(text, &end, 0);
        if (errno != 0 || !end || *end != '\0')
            return FALSE;

        *out_value = value;
        return TRUE;
    }

    if (value_type == G_TYPE_INT64 || value_type == G_TYPE_INT ||
        value_type == G_TYPE_LONG || value_type == G_TYPE_UINT64 ||
        value_type == G_TYPE_UINT || value_type == G_TYPE_ULONG) {
        const gint64 signed_value = json_node_get_int(node);
        if (signed_value < 0)
            return FALSE;
        *out_value = (guint64)signed_value;
        return TRUE;
    }

    if (value_type == G_TYPE_DOUBLE || value_type == G_TYPE_FLOAT) {
        const gdouble number = json_node_get_double(node);
        if (!isfinite(number) || number < 0.0)
            return FALSE;
        *out_value = (guint64)number;
        return TRUE;
    }

    return FALSE;
}

static gboolean
json_member_get_uint32(JsonObject*  object,
                       const gchar* member,
                       guint32      fallback,
                       guint32*     out_value)
{
    guint64 value = 0;
    if (!json_member_get_uint64(object, member, fallback, &value) || value > G_MAXUINT32)
        return FALSE;

    *out_value = (guint32)value;
    return TRUE;
}

static gboolean
json_member_get_boolean_default(JsonObject*  object,
                                const gchar* member,
                                gboolean     fallback)
{
    if (!object || !json_object_has_member(object, member))
        return fallback;
    return json_object_get_boolean_member(object, member);
}

static JsonArray*
json_object_get_array_member_or_null(JsonObject* object,
                                     const gchar* member)
{
    if (!object || !json_object_has_member(object, member))
        return NULL;

    JsonNode* node = json_object_get_member(object, member);
    if (!node || !JSON_NODE_HOLDS_ARRAY(node))
        return NULL;
    return json_node_get_array(node);
}

static VividDmaBufGeneration*
find_generation(VividDisplayConsumerBufferPaintable* self,
                guint64                               generation)
{
    for (guint i = 0; i < self->generations->len; i++) {
        VividDmaBufGeneration* candidate = g_ptr_array_index(self->generations, i);
        if (candidate->generation == generation)
            return candidate;
    }
    return NULL;
}

static VividDmaBufBuffer*
find_buffer(VividDmaBufGeneration* generation,
            guint32                 buffer_index)
{
    if (!generation)
        return NULL;

    for (guint i = 0; i < generation->buffers->len; i++) {
        VividDmaBufBuffer* candidate = g_ptr_array_index(generation->buffers, i);
        if (candidate->index == buffer_index)
            return candidate;
    }
    return NULL;
}

static int
finish_release(gint drm_fd, gint token_fd, gint sync_file_fd,
               guint64 generation, guint32 buffer_index, const gchar* reason)
{
    const int rc = vivid_frame_sync_release(drm_fd, token_fd, sync_file_fd);
    if (rc < 0)
        g_warning("VividDisplayConsumer: release failed generation=%" G_GUINT64_FORMAT
                  " buffer=%u context=%s: %s", generation, buffer_index, reason, g_strerror(-rc));
    return rc;
}

static int
blitter_finish_release(int release_fd, int sync_file_fd, void* user_data)
{
    const VividReleaseSignalContext* context = user_data;
    if (!context)
        return -EINVAL;

    return finish_release(context->drm_fd, release_fd, sync_file_fd, context->generation,
                          context->buffer_index, context->context);
}

/*
 * Shadow copies complete asynchronously and keep reading the imported
 * producer VkImages until their fences signal. Destroying those images while
 * a copy is still executing is undefined behaviour, so every path that frees
 * a generation's buffers waits for the ring first. This only runs on
 * generation teardown (wallpaper switch, resize, disconnect), never per frame.
 * When the wait times out the GPU is wedged; the Vulkan images are then
 * leaked deliberately instead of being destroyed under an in-flight copy.
 */
static void
drain_blitter_before_buffer_teardown(VividDisplayConsumerBufferPaintable* self,
                                     VividDmaBufGeneration*               generation)
{
    if (!self->relay || !generation || !generation->buffers)
        return;

    static const guint64 TEARDOWN_DRAIN_NS = 2ull * 1000ull * 1000ull * 1000ull;
    const int rc = ww_vk_blitter_drain(&self->vk_blitter, TEARDOWN_DRAIN_NS);
    if (rc == 0)
        return;

    g_warning("VividDisplayConsumer: shadow copies still in flight after %" G_GUINT64_FORMAT
              " ms (rc=%d); leaking imported Vulkan images of generation=%" G_GUINT64_FORMAT,
              (guint64)(TEARDOWN_DRAIN_NS / 1000000ull),
              rc,
              generation->generation);
    for (guint i = 0; i < generation->buffers->len; i++) {
        VividDmaBufBuffer* buffer = g_ptr_array_index(generation->buffers, i);
        buffer->has_vk_image = FALSE;
    }
}

static void
remove_generation(VividDisplayConsumerBufferPaintable* self,
                  guint64                               generation)
{
    for (guint i = 0; i < self->generations->len; i++) {
        VividDmaBufGeneration* candidate = g_ptr_array_index(self->generations, i);
        if (candidate->generation == generation) {
            drain_blitter_before_buffer_teardown(self, candidate);
            g_ptr_array_remove_index(self->generations, i);
            return;
        }
    }
}

/* All GTK paintables submit on the display thread. Share just the Vulkan
 * device and queue for the negotiated UUID. Command buffers, shadow images
 * and release fences stay local to each output. The display only indexes
 * active devices, so clearing the last paintable also closes the GPU. */
static const char relay_devices_key[] = "vivid-relay-devices";

static VividRelayDevice*
relay_device_acquire(const guint8 uuid[VK_UUID_SIZE], GError** error)
{
    GdkDisplay* display = gdk_display_get_default();
    if (!display) {
        g_set_error_literal(error,
                            VIVID_DISPLAY_CONSUMER_BUFFER_PAINTABLE_ERROR,
                            VIVID_DISPLAY_CONSUMER_BUFFER_PAINTABLE_ERROR_DMABUF,
                            "GDK display is unavailable for Vulkan shadow DMA-BUF import");
        return NULL;
    }

    GSList* devices = g_object_get_data(G_OBJECT(display), relay_devices_key);
    for (GSList* link = devices; link; link = link->next) {
        VividRelayDevice* relay = link->data;
        if (memcmp(relay->uuid, uuid, VK_UUID_SIZE) == 0)
            return g_rc_box_acquire(relay);
    }

    VividRelayDevice* relay = g_rc_box_new0(VividRelayDevice);
    gchar uuid_text[VK_UUID_SIZE * 2 + 1];
    uuid_bytes_to_hex(uuid, uuid_text);
    const int rc = ww_vk_create_owned_for_device_uuid(&relay->vk, uuid);
    if (rc != 0) {
        g_rc_box_release(relay);
        g_set_error(error,
                    VIVID_DISPLAY_CONSUMER_BUFFER_PAINTABLE_ERROR,
                    VIVID_DISPLAY_CONSUMER_BUFFER_PAINTABLE_ERROR_DMABUF,
                    "failed to create Vulkan relay device for consumer deviceUUID=%s rc=%d",
                    uuid_text, rc);
        return NULL;
    }

    relay->display = g_object_ref(display);
    memcpy(relay->uuid, uuid, VK_UUID_SIZE);
    g_object_set_data(G_OBJECT(display), relay_devices_key, g_slist_prepend(devices, relay));
    g_message("VividDisplayConsumer: Vulkan relay pinned to consumer deviceUUID=%s", uuid_text);
    return relay;
}

static void
relay_device_destroy(gpointer data)
{
    VividRelayDevice* relay = data;
    GObject* display = G_OBJECT(relay->display);
    GSList* devices = g_object_get_data(display, relay_devices_key);
    g_object_set_data(display, relay_devices_key, g_slist_remove(devices, relay));
    ww_vk_destroy_owned(&relay->vk);
    g_object_unref(display);
}

static gboolean
ensure_vulkan_relay(VividDisplayConsumerBufferPaintable* self,
                    const guint8 expected_device_uuid[VK_UUID_SIZE],
                    GError** error)
{
    if (self->relay) {
        if (memcmp(self->relay->uuid, expected_device_uuid, VK_UUID_SIZE) != 0) {
            g_set_error_literal(error,
                                VIVID_DISPLAY_CONSUMER_BUFFER_PAINTABLE_ERROR,
                                VIVID_DISPLAY_CONSUMER_BUFFER_PAINTABLE_ERROR_PROTOCOL,
                                "consumer deviceUUID changed within one GNOME paintable lifetime");
            return FALSE;
        }
        return TRUE;
    }

    VividRelayDevice* relay = relay_device_acquire(expected_device_uuid, error);
    if (!relay)
        return FALSE;

    const ww_vk_owned_t* vk = &relay->vk;
    const int rc = ww_vk_blitter_init(&self->vk_blitter,
                                      vk->instance,
                                      vk->physical_device,
                                      vk->device,
                                      vk->queue_family_index,
                                      vk->queue,
                                      NULL);
    if (rc != 0) {
        g_rc_box_release_full(relay, relay_device_destroy);
        g_set_error(error,
                    VIVID_DISPLAY_CONSUMER_BUFFER_PAINTABLE_ERROR,
                    VIVID_DISPLAY_CONSUMER_BUFFER_PAINTABLE_ERROR_DMABUF,
                    "failed to initialize Vulkan DMA-BUF relay blitter rc=%d",
                    rc);
        return FALSE;
    }

    self->relay = relay;
    return TRUE;
}

static gboolean
ensure_shadow_export(VividDisplayConsumerBufferPaintable* self,
                     VividDmaBufGeneration*               generation,
                     GError**                             error)
{
    VkFormat format = ww_fourcc_to_vk_format(generation->fourcc);
    if (format == VK_FORMAT_UNDEFINED) {
        g_set_error(error,
                    VIVID_DISPLAY_CONSUMER_BUFFER_PAINTABLE_ERROR,
                    VIVID_DISPLAY_CONSUMER_BUFFER_PAINTABLE_ERROR_DMABUF,
                    "unsupported fourcc for Vulkan shadow relay fourcc=0x%08x",
                    generation->fourcc);
        return FALSE;
    }

    int rc = ww_vk_blitter_ensure_shadow_exportable(&self->vk_blitter,
                                                    generation->width,
                                                    generation->height,
                                                    format);
    if (rc != 0) {
        g_set_error(error,
                    VIVID_DISPLAY_CONSUMER_BUFFER_PAINTABLE_ERROR,
                    VIVID_DISPLAY_CONSUMER_BUFFER_PAINTABLE_ERROR_DMABUF,
                    "failed to create exportable Vulkan shadow DMA-BUF rc=%d "
                    "generation=%" G_GUINT64_FORMAT " size=%ux%u fourcc=0x%08x",
                    rc,
                    generation->generation,
                    generation->width,
                    generation->height,
                    generation->fourcc);
        return FALSE;
    }

    /* The exported allocation and its layout are stable for the pool. */
    int shadow_fd = -1;
    uint32_t n_planes = 0;
    uint32_t strides[MAX_DMABUF_PLANES] = {0};
    uint64_t offsets[MAX_DMABUF_PLANES] = {0};
    uint64_t modifier = 0;
    rc = ww_vk_blitter_get_export(&self->vk_blitter,
                                  &shadow_fd,
                                  &n_planes,
                                  strides,
                                  offsets,
                                  &modifier);
    if (rc != 0 || shadow_fd < 0 || n_planes == 0 || n_planes > MAX_DMABUF_PLANES) {
        g_set_error(error,
                    VIVID_DISPLAY_CONSUMER_BUFFER_PAINTABLE_ERROR,
                    VIVID_DISPLAY_CONSUMER_BUFFER_PAINTABLE_ERROR_DMABUF,
                    "Vulkan relay has no exportable shadow DMA-BUF rc=%d",
                    rc);
        return FALSE;
    }

    generation->shadow_builder = gdk_dmabuf_texture_builder_new();
    GdkDmabufTextureBuilder* builder = generation->shadow_builder;
    gdk_dmabuf_texture_builder_set_display(builder, self->relay->display);
    gdk_dmabuf_texture_builder_set_width(builder, generation->width);
    gdk_dmabuf_texture_builder_set_height(builder, generation->height);
    gdk_dmabuf_texture_builder_set_fourcc(builder, generation->fourcc);
    gdk_dmabuf_texture_builder_set_modifier(builder, modifier);
    gdk_dmabuf_texture_builder_set_premultiplied(builder, generation->premultiplied);
    gdk_dmabuf_texture_builder_set_n_planes(builder, n_planes);

    generation->shadow_fds = g_unix_fd_list_new();
    for (guint plane = 0; plane < n_planes; plane++) {
        if (g_unix_fd_list_append(generation->shadow_fds, shadow_fd, error) < 0)
            return FALSE;
        const gint* fds = g_unix_fd_list_peek_fds(generation->shadow_fds, NULL);
        gdk_dmabuf_texture_builder_set_fd(builder, plane, fds[plane]);
        gdk_dmabuf_texture_builder_set_stride(builder, plane, strides[plane]);
        gdk_dmabuf_texture_builder_set_offset(builder, plane, offsets[plane]);
    }
    return TRUE;
}

/*
 * fdIndex identifies one descriptor in the SCM_RIGHTS payload; it does not
 * identify the underlying DMA-BUF. Non-disjoint DRM modifiers legitimately
 * describe several format planes backed by one VkDeviceMemory allocation,
 * while the producer transports a dup() of that allocation for each plane.
 * Linux assigns every DMA-BUF a stable inode, so compare device/inode pairs
 * while all descriptors are live and only reject genuinely disjoint memory.
 * Callers skip this for single-plane buffers, where nothing can disagree.
 */
static gboolean
shadow_buffer_planes_share_dmabuf(const VividDmaBufGeneration* generation,
                                  const VividDmaBufBuffer*     buffer,
                                  GError**                     error)
{
    struct stat primary_stat = {0};
    if (fstat(buffer->planes[0].fd, &primary_stat) != 0) {
        g_set_error(error,
                    VIVID_DISPLAY_CONSUMER_BUFFER_PAINTABLE_ERROR,
                    VIVID_DISPLAY_CONSUMER_BUFFER_PAINTABLE_ERROR_DMABUF,
                    "failed to identify Vulkan shadow relay DMA-BUF generation=%"
                    G_GUINT64_FORMAT " buffer=%u plane=0 fdIndex=%u fd=%d: %s",
                    generation->generation,
                    buffer->index,
                    buffer->planes[0].fd_index,
                    buffer->planes[0].fd,
                    g_strerror(errno));
        return FALSE;
    }

    for (guint plane = 1; plane < buffer->n_planes; plane++) {
        struct stat plane_stat = {0};
        if (fstat(buffer->planes[plane].fd, &plane_stat) != 0) {
            g_set_error(error,
                        VIVID_DISPLAY_CONSUMER_BUFFER_PAINTABLE_ERROR,
                        VIVID_DISPLAY_CONSUMER_BUFFER_PAINTABLE_ERROR_DMABUF,
                        "failed to identify Vulkan shadow relay DMA-BUF generation=%"
                        G_GUINT64_FORMAT " buffer=%u plane=%u fdIndex=%u fd=%d: %s",
                        generation->generation,
                        buffer->index,
                        plane,
                        buffer->planes[plane].fd_index,
                        buffer->planes[plane].fd,
                        g_strerror(errno));
            return FALSE;
        }
        if (plane_stat.st_dev != primary_stat.st_dev ||
            plane_stat.st_ino != primary_stat.st_ino) {
            g_set_error(error,
                        VIVID_DISPLAY_CONSUMER_BUFFER_PAINTABLE_ERROR,
                        VIVID_DISPLAY_CONSUMER_BUFFER_PAINTABLE_ERROR_DMABUF,
                        "Vulkan shadow relay requires one shared DMA-BUF per buffer; "
                        "generation=%" G_GUINT64_FORMAT " buffer=%u plane=%u "
                        "fdIndex=%u dev=%" G_GUINT64_FORMAT " ino=%" G_GUINT64_FORMAT
                        " fdIndex0=%u dev0=%" G_GUINT64_FORMAT " ino0=%" G_GUINT64_FORMAT,
                        generation->generation,
                        buffer->index,
                        plane,
                        buffer->planes[plane].fd_index,
                        (guint64)plane_stat.st_dev,
                        (guint64)plane_stat.st_ino,
                        buffer->planes[0].fd_index,
                        (guint64)primary_stat.st_dev,
                        (guint64)primary_stat.st_ino);
            return FALSE;
        }
    }
    return TRUE;
}

static gboolean
import_shadow_buffer(VividDisplayConsumerBufferPaintable* self,
                     VividDmaBufGeneration*               generation,
                     VividDmaBufBuffer*                   buffer,
                     GError**                             error)
{
    ww_vk_dmabuf_import_t import = {
        .fourcc = generation->fourcc,
        .width = generation->width,
        .height = generation->height,
        .modifier = generation->modifier,
        .n_planes = buffer->n_planes,
    };
    for (guint plane = 0; plane < buffer->n_planes; plane++) {
        import.fds[plane] = buffer->planes[plane].fd;
        import.strides[plane] = buffer->planes[plane].stride;
        import.offsets[plane] = buffer->planes[plane].offset;
    }

    if (buffer->n_planes > 1 &&
        !shadow_buffer_planes_share_dmabuf(generation, buffer, error))
        return FALSE;

    const int rc = ww_vk_import_dmabuf(&self->vk_blitter.backend,
                                       &import,
                                       &buffer->vk_image);
    if (rc != 0) {
        g_set_error(error,
                    VIVID_DISPLAY_CONSUMER_BUFFER_PAINTABLE_ERROR,
                    VIVID_DISPLAY_CONSUMER_BUFFER_PAINTABLE_ERROR_DMABUF,
                    "failed to import producer DMA-BUF into Vulkan relay rc=%d "
                    "generation=%" G_GUINT64_FORMAT " buffer=%u fourcc=0x%08x modifier=0x%016"
                    G_GINT64_MODIFIER "x planes=%u",
                    rc,
                    generation->generation,
                    buffer->index,
                    generation->fourcc,
                    generation->modifier,
                    buffer->n_planes);
        return FALSE;
    }

    /* The backend consumes the first plane only after a successful bind.
     * All other plane descriptors still belong to this generation. */
    buffer->planes[0].fd = -1;
    buffer->vk_backend = &self->vk_blitter.backend;
    buffer->has_vk_image = TRUE;
    return TRUE;
}

static gboolean
prepare_shadow(VividDisplayConsumerBufferPaintable* self,
               VividDmaBufGeneration* generation, GError** error)
{
    if (!ensure_vulkan_relay(self, generation->device_uuid, error) ||
        !ensure_shadow_export(self, generation, error))
        return FALSE;
    for (guint i = 0; i < generation->buffers->len; i++) {
        VividDmaBufBuffer* buffer = g_ptr_array_index(generation->buffers, i);
        if (!import_shadow_buffer(self, generation, buffer, error))
            return FALSE;
    }
    return TRUE;
}

#ifdef VIVID_HAVE_WAYLAND_DIRECT
static gboolean
prepare_direct(VividDisplayConsumerBufferPaintable* self,
               VividDmaBufGeneration* generation, const gchar* node)
{
    GdkDisplay* display = gdk_display_get_default();
    if (generation->drm_fd < 0 || !GDK_IS_WAYLAND_DISPLAY(display))
        return FALSE;
    /* Feedback and acquire timelines belong to the probed DRM device. A
     * rebind can select a different node while an older pool is still in
     * use. Keep that pool alive until UNBIND and use the relay meanwhile. */
    if (self->direct && g_strcmp0(node, vivid_wayland_direct_render_node(self->direct))) {
        if (self->generations->len)
            return FALSE;
        g_clear_pointer(&self->direct, vivid_wayland_direct_free);
    }
    if (!self->direct)
        self->direct = vivid_wayland_direct_new(gdk_wayland_display_get_wl_display(display), node);
    if (!self->direct)
        return FALSE;

    const guint count = generation->buffers->len;
    g_autofree VividWaylandBuffer* buffers = g_new0(VividWaylandBuffer, count);
    for (guint i = 0; i < count; i++) {
        VividDmaBufBuffer* buffer = g_ptr_array_index(generation->buffers, i);
        buffers[i].n_planes = buffer->n_planes;
        for (guint p = 0; p < buffer->n_planes; p++) {
            buffers[i].planes[p].fd = buffer->planes[p].fd;
            buffers[i].planes[p].stride = buffer->planes[p].stride;
            buffers[i].planes[p].offset = buffer->planes[p].offset;
        }
    }
    generation->pool = vivid_wayland_pool_import(self->direct,
        generation->width, generation->height, generation->fourcc, generation->modifier,
        generation->premultiplied, buffers, count);
    return generation->pool != NULL;
}

static gboolean
present_direct(VividDisplayConsumerBufferPaintable* self, VividDmaBufGeneration* generation,
               VividDmaBufBuffer* buffer, gint acquire_fd, gint release_fd)
{
    if (!self->have_config || !self->surface || gdk_surface_is_destroyed(self->surface))
        return FALSE;
    struct wl_surface* parent = gdk_wayland_surface_get_wl_surface(self->surface);
    const VividWaylandRect source = {
        self->source[0], self->source[1], self->source[2], self->source[3],
    };
    const VividWaylandRect dest = {
        self->dest[0], self->dest[1], self->dest[2], self->dest[3],
    };
    const gboolean first = !self->view;
    if (!vivid_wayland_view_present(&self->view, parent, generation->pool, buffer->slot,
                                    &source, &dest, self->transform, acquire_fd, release_fd))
        return FALSE;
    if (acquire_fd >= 0)
        close(acquire_fd);
    close(release_fd);
    /* GTK owns only the clear color behind the child. Do not invalidate
     * the parent on each frame: that would trigger an extra full redraw. */
    const gboolean resized = self->current_width != generation->width ||
        self->current_height != generation->height;
    g_clear_object(&self->texture);
    self->current_width = generation->width;
    self->current_height = generation->height;
    if (resized)
        gdk_paintable_invalidate_size(GDK_PAINTABLE(self));
    if (first || resized) {
        g_message("VividDisplayConsumer: presenting direct Wayland DMA-BUF generation=%"
                  G_GUINT64_FORMAT " size=%ux%u", generation->generation,
                  generation->width, generation->height);
        gdk_paintable_invalidate_contents(GDK_PAINTABLE(self));
    }
    return TRUE;
}
#endif

static gboolean
append_generation_from_json(VividDisplayConsumerBufferPaintable* self,
                            JsonObject*                           object,
                            GUnixFDList*                          fd_list,
                            GError**                              error)
{
    guint64 generation_id = 0;
    guint32 width = 0;
    guint32 height = 0;
    guint32 fourcc = 0;
    guint64 modifier = 0;
    guint8 consumer_device_uuid[VK_UUID_SIZE] = {0};
    const gchar* consumer_device_uuid_text =
        json_object_get_string_member_default(
            object,
            VIVID_JSON_BIND_BUFFERS_CONSUMER_DEVICE_UUID,
            "");
    if (!json_member_get_uint64(object, "generation", 0, &generation_id) ||
        generation_id == 0 ||
        !json_member_get_uint32(object, "width", 0, &width) ||
        width == 0 ||
        !json_member_get_uint32(object, "height", 0, &height) ||
        height == 0 ||
        !json_member_get_uint32(object, "fourcc", 0, &fourcc) ||
        fourcc == 0 ||
        !json_member_get_uint64(object, "modifier", 0, &modifier) ||
        !hex_uuid_to_bytes(consumer_device_uuid_text, consumer_device_uuid)) {
        g_set_error_literal(error,
                            VIVID_DISPLAY_CONSUMER_BUFFER_PAINTABLE_ERROR,
                            VIVID_DISPLAY_CONSUMER_BUFFER_PAINTABLE_ERROR_PROTOCOL,
                            "BIND_BUFFERS JSON is missing generation/size/fourcc/modifier/consumerDeviceUuid");
        return FALSE;
    }

    const gchar* presentation_path =
        json_object_get_string_member_default(
            object,
            VIVID_JSON_BIND_BUFFERS_PRESENTATION_PATH,
            "");
    const gboolean direct = g_strcmp0(presentation_path, VIVID_DISPLAY_PRESENTATION_DIRECT) == 0;
    if (!direct && g_strcmp0(presentation_path, VIVID_DISPLAY_PRESENTATION_SHADOW) != 0) {
        g_set_error(error,
                    VIVID_DISPLAY_CONSUMER_BUFFER_PAINTABLE_ERROR,
                    VIVID_DISPLAY_CONSUMER_BUFFER_PAINTABLE_ERROR_PROTOCOL,
                    "unsupported GNOME presentation path %s",
                    presentation_path && *presentation_path
                        ? presentation_path
                        : "(missing)");
        return FALSE;
    }

    JsonArray* buffers = json_object_get_array_member_or_null(object, "buffers");
    if (!buffers || json_array_get_length(buffers) == 0) {
        g_set_error_literal(error,
                            VIVID_DISPLAY_CONSUMER_BUFFER_PAINTABLE_ERROR,
                            VIVID_DISPLAY_CONSUMER_BUFFER_PAINTABLE_ERROR_PROTOCOL,
                            "BIND_BUFFERS JSON contains no buffers");
        return FALSE;
    }

    VividDmaBufGeneration* generation = g_new0(VividDmaBufGeneration, 1);
    generation->generation = generation_id;
    generation->width = width;
    generation->height = height;
    generation->fourcc = fourcc;
    generation->modifier = modifier;
    const gchar* render_node =
        json_object_get_string_member_default(object, VIVID_JSON_BIND_BUFFERS_RENDER_NODE, "");
    const gchar* sync_mode =
        json_object_get_string_member_default(object, VIVID_JSON_BIND_BUFFERS_SYNC_MODE, "");
    const int bind_rc = vivid_frame_sync_bind(sync_mode, render_node, &generation->drm_fd);
    if (bind_rc < 0) {
        g_set_error(error,
                    VIVID_DISPLAY_CONSUMER_BUFFER_PAINTABLE_ERROR,
                    VIVID_DISPLAY_CONSUMER_BUFFER_PAINTABLE_ERROR_DMABUF,
                    "cannot bind sync mode %s on %s: %s",
                    sync_mode, render_node, g_strerror(-bind_rc));
        generation_free(generation);
        return FALSE;
    }
    generation->premultiplied =
        json_member_get_boolean_default(object, "premultiplied", FALSE);
    generation->buffers = g_ptr_array_new_with_free_func(buffer_free);

    memcpy(generation->device_uuid, consumer_device_uuid, VK_UUID_SIZE);

    for (guint buffer_i = 0; buffer_i < json_array_get_length(buffers); buffer_i++) {
        JsonObject* buffer_object = json_array_get_object_element(buffers, buffer_i);
        if (!buffer_object) {
            g_set_error(error,
                        VIVID_DISPLAY_CONSUMER_BUFFER_PAINTABLE_ERROR,
                        VIVID_DISPLAY_CONSUMER_BUFFER_PAINTABLE_ERROR_PROTOCOL,
                        "buffer %u is not an object",
                        buffer_i);
            generation_free(generation);
            return FALSE;
        }

        JsonArray* planes = json_object_get_array_member_or_null(buffer_object, "planes");
        if (!planes ||
            json_array_get_length(planes) == 0 ||
            json_array_get_length(planes) > MAX_DMABUF_PLANES) {
            g_set_error(error,
                        VIVID_DISPLAY_CONSUMER_BUFFER_PAINTABLE_ERROR,
                        VIVID_DISPLAY_CONSUMER_BUFFER_PAINTABLE_ERROR_PROTOCOL,
                        "buffer %u has invalid plane count",
                        buffer_i);
            generation_free(generation);
            return FALSE;
        }

        VividDmaBufBuffer* buffer = g_new0(VividDmaBufBuffer, 1);
        buffer->slot = buffer_i;
        for (guint i = 0; i < MAX_DMABUF_PLANES; i++)
            buffer->planes[i].fd = -1;

        if (!json_member_get_uint32(buffer_object, "index", buffer_i, &buffer->index) ||
            !json_member_get_uint64(buffer_object, "size", 0, &buffer->size)) {
            g_set_error(error,
                        VIVID_DISPLAY_CONSUMER_BUFFER_PAINTABLE_ERROR,
                        VIVID_DISPLAY_CONSUMER_BUFFER_PAINTABLE_ERROR_PROTOCOL,
                        "buffer %u is missing index/size",
                        buffer_i);
            buffer_free(buffer);
            generation_free(generation);
            return FALSE;
        }

        buffer->n_planes = json_array_get_length(planes);
        for (guint plane_i = 0; plane_i < buffer->n_planes; plane_i++) {
            JsonObject* plane_object = json_array_get_object_element(planes, plane_i);
            if (!plane_object) {
                g_set_error(error,
                            VIVID_DISPLAY_CONSUMER_BUFFER_PAINTABLE_ERROR,
                            VIVID_DISPLAY_CONSUMER_BUFFER_PAINTABLE_ERROR_PROTOCOL,
                            "buffer %u plane %u is not an object",
                            buffer_i,
                            plane_i);
                buffer_free(buffer);
                generation_free(generation);
                return FALSE;
            }

            guint32 fd_index = plane_i;
            guint32 stride = 0;
            guint32 offset = 0;
            if (!json_member_get_uint32(plane_object, "fdIndex", plane_i, &fd_index) ||
                !json_member_get_uint32(plane_object, "stride", 0, &stride) ||
                stride == 0 ||
                !json_member_get_uint32(plane_object, "offset", 0, &offset)) {
                g_set_error(error,
                            VIVID_DISPLAY_CONSUMER_BUFFER_PAINTABLE_ERROR,
                            VIVID_DISPLAY_CONSUMER_BUFFER_PAINTABLE_ERROR_PROTOCOL,
                            "buffer %u plane %u is missing fdIndex/stride/offset",
                            buffer_i,
                            plane_i);
                buffer_free(buffer);
                generation_free(generation);
                return FALSE;
            }

            GError* fd_error = NULL;
            const gint fd = g_unix_fd_list_get(fd_list, (gint)fd_index, &fd_error);
            if (fd < 0) {
                g_set_error(error,
                            VIVID_DISPLAY_CONSUMER_BUFFER_PAINTABLE_ERROR,
                            VIVID_DISPLAY_CONSUMER_BUFFER_PAINTABLE_ERROR_PROTOCOL,
                            "failed to acquire fdIndex=%u for buffer %u plane %u: %s",
                            fd_index,
                            buffer_i,
                            plane_i,
                            fd_error ? fd_error->message : "unknown fd-list error");
                g_clear_error(&fd_error);
                buffer_free(buffer);
                generation_free(generation);
                return FALSE;
            }

            buffer->planes[plane_i].fd = fd;
            buffer->planes[plane_i].fd_index = fd_index;
            buffer->planes[plane_i].stride = stride;
            buffer->planes[plane_i].offset = offset;
        }

        g_ptr_array_add(generation->buffers, buffer);
    }

    gboolean imported = FALSE;
#ifdef VIVID_HAVE_WAYLAND_DIRECT
    if (direct)
        imported = prepare_direct(self, generation, render_node);
#endif
    if (direct && !imported)
        g_message("VividDisplayConsumer: direct import unavailable for generation=%"
                  G_GUINT64_FORMAT ", using Vulkan shadow-copy", generation_id);
    if (!imported && !prepare_shadow(self, generation, error)) {
        generation_free(generation);
        return FALSE;
    }

    remove_generation(self, generation_id);
    g_ptr_array_add(self->generations, generation);
    return TRUE;
}

static void
draw_source_to_dest(VividDisplayConsumerBufferPaintable* self,
                    GtkSnapshot*                         snapshot,
                    const gfloat                         source[4],
                    const gfloat                         dest[4])
{
    const gfloat source_width = source[2] > 0.0f
        ? source[2]
        : (gfloat)self->current_width;
    const gfloat source_height = source[3] > 0.0f
        ? source[3]
        : (gfloat)self->current_height;
    const gfloat scale_x = dest[2] / source_width;
    const gfloat scale_y = dest[3] / source_height;

    graphene_rect_t clip;
    graphene_rect_init(&clip, dest[0], dest[1], dest[2], dest[3]);
    gtk_snapshot_push_clip(snapshot, &clip);
    gtk_snapshot_save(snapshot);

    graphene_point_t offset;
    graphene_point_init(&offset, dest[0] - source[0] * scale_x, dest[1] - source[1] * scale_y);
    gtk_snapshot_translate(snapshot, &offset);
    gtk_snapshot_scale(snapshot, scale_x, scale_y);

    graphene_rect_t full;
    graphene_rect_init(&full,
                       0.0f,
                       0.0f,
                       (gfloat)self->current_width,
                       (gfloat)self->current_height);
    gtk_snapshot_append_texture(snapshot, self->texture, &full);

    gtk_snapshot_restore(snapshot);
    gtk_snapshot_pop(snapshot);
}

static void
snapshot_vfunc(GdkPaintable* paintable,
               GdkSnapshot*  snapshot,
               gdouble       width,
               gdouble       height)
{
    VividDisplayConsumerBufferPaintable* self =
        VIVID_DISPLAY_CONSUMER_BUFFER_PAINTABLE(paintable);
    GtkSnapshot* gtk_snapshot = GTK_SNAPSHOT(snapshot);

    if (!isfinite(width) || width <= 0.0)
        width = self->current_width > 0 ? (gdouble)self->current_width : 0.0;
    if (!isfinite(height) || height <= 0.0)
        height = self->current_height > 0 ? (gdouble)self->current_height : 0.0;
    if (width <= 0.0 || height <= 0.0)
        return;

    if (self->clear[3] > 0.0f) {
        GdkRGBA clear = {
            self->clear[0],
            self->clear[1],
            self->clear[2],
            self->clear[3],
        };
        graphene_rect_t full;
        graphene_rect_init(&full, 0.0f, 0.0f, (gfloat)width, (gfloat)height);
        gtk_snapshot_append_color(gtk_snapshot, &clear, &full);
    }

    if (!self->texture)
        return;

    if (!self->have_config) {
        graphene_rect_t rect;
        graphene_rect_init(&rect, 0.0f, 0.0f, (gfloat)width, (gfloat)height);
        gtk_snapshot_append_texture(gtk_snapshot, self->texture, &rect);
        return;
    }

    const gint transform = (gint)self->transform;
    const gboolean swap = transform == 1 || transform == 3 || transform == 5 || transform == 7;
    const gfloat pre_width = swap ? (gfloat)height : (gfloat)width;
    const gfloat pre_height = swap ? (gfloat)width : (gfloat)height;

    gtk_snapshot_save(gtk_snapshot);

    graphene_point_t center;
    graphene_point_init(&center, (gfloat)width / 2.0f, (gfloat)height / 2.0f);
    gtk_snapshot_translate(gtk_snapshot, &center);
    if (transform >= 4) {
        gtk_snapshot_scale(gtk_snapshot, -1.0f, 1.0f);
        gtk_snapshot_rotate(gtk_snapshot, (gfloat)((transform - 4) * 90));
    } else if (transform != 0) {
        gtk_snapshot_rotate(gtk_snapshot, (gfloat)(transform * 90));
    }
    graphene_point_init(&center, -pre_width / 2.0f, -pre_height / 2.0f);
    gtk_snapshot_translate(gtk_snapshot, &center);

    draw_source_to_dest(self, gtk_snapshot, self->source, self->dest);

    gtk_snapshot_restore(gtk_snapshot);
}

static gint
intrinsic_width_vfunc(GdkPaintable* paintable)
{
    return (gint)VIVID_DISPLAY_CONSUMER_BUFFER_PAINTABLE(paintable)->current_width;
}

static gint
intrinsic_height_vfunc(GdkPaintable* paintable)
{
    return (gint)VIVID_DISPLAY_CONSUMER_BUFFER_PAINTABLE(paintable)->current_height;
}

static gdouble
intrinsic_aspect_vfunc(GdkPaintable* paintable)
{
    VividDisplayConsumerBufferPaintable* self =
        VIVID_DISPLAY_CONSUMER_BUFFER_PAINTABLE(paintable);
    return self->current_height > 0
        ? (gdouble)self->current_width / (gdouble)self->current_height
        : 0.0;
}

static void
vivid_display_consumer_buffer_paintable_iface_init(GdkPaintableInterface* iface)
{
    iface->snapshot = snapshot_vfunc;
    iface->get_intrinsic_width = intrinsic_width_vfunc;
    iface->get_intrinsic_height = intrinsic_height_vfunc;
    iface->get_intrinsic_aspect_ratio = intrinsic_aspect_vfunc;
}

static void
vivid_display_consumer_buffer_paintable_init(
    VividDisplayConsumerBufferPaintable* self)
{
    self->generations = g_ptr_array_new_with_free_func(generation_free);
    self->clear[3] = 1.0f;
}

static void
vivid_display_consumer_buffer_paintable_finalize(GObject* object)
{
    VividDisplayConsumerBufferPaintable* self =
        VIVID_DISPLAY_CONSUMER_BUFFER_PAINTABLE(object);

    clear_state(self, FALSE);
    g_clear_pointer(&self->generations, g_ptr_array_unref);

    G_OBJECT_CLASS(vivid_display_consumer_buffer_paintable_parent_class)->finalize(object);
}

static void
vivid_display_consumer_buffer_paintable_class_init(
    VividDisplayConsumerBufferPaintableClass* klass)
{
    G_OBJECT_CLASS(klass)->finalize = vivid_display_consumer_buffer_paintable_finalize;
}

VividDisplayConsumerBufferPaintable*
vivid_display_consumer_buffer_paintable_new(void)
{
    return g_object_new(VIVID_DISPLAY_CONSUMER_TYPE_BUFFER_PAINTABLE, NULL);
}

void
vivid_display_consumer_buffer_paintable_set_surface(
    VividDisplayConsumerBufferPaintable* self, GdkSurface* surface)
{
    g_return_if_fail(VIVID_DISPLAY_CONSUMER_IS_BUFFER_PAINTABLE(self));
#ifdef VIVID_HAVE_WAYLAND_DIRECT
    if (surface && (!GDK_IS_WAYLAND_SURFACE(surface) || gdk_surface_is_destroyed(surface)))
        surface = NULL;
    if (surface != self->surface) {
        /* Realize runs before GTK maps the new parent. Reattach here so a
         * paused wallpaper is visible on its very first parent commit. */
        struct wl_surface* parent = surface ? gdk_wayland_surface_get_wl_surface(surface) : NULL;
        if (self->view && !vivid_wayland_view_set_parent(self->view, self->direct, parent))
            vivid_wayland_view_clear(&self->view);
        g_set_object(&self->surface, surface);
    }
#else
    (void)surface;
#endif
}

gboolean
vivid_display_consumer_buffer_paintable_bind_json(
    VividDisplayConsumerBufferPaintable* self,
    const gchar*                          bind_json,
    GUnixFDList*                          fd_list,
    GError**                              error)
{
    g_return_val_if_fail(VIVID_DISPLAY_CONSUMER_IS_BUFFER_PAINTABLE(self), FALSE);
    g_return_val_if_fail(bind_json != NULL, FALSE);
    g_return_val_if_fail(G_IS_UNIX_FD_LIST(fd_list), FALSE);

    JsonParser* parser = json_parser_new();
    if (!json_parser_load_from_data(parser, bind_json, -1, error)) {
        g_prefix_error(error, "invalid BIND_BUFFERS JSON: ");
        g_object_unref(parser);
        return FALSE;
    }

    JsonNode* root = json_parser_get_root(parser);
    if (!JSON_NODE_HOLDS_OBJECT(root)) {
        g_set_error_literal(error,
                            VIVID_DISPLAY_CONSUMER_BUFFER_PAINTABLE_ERROR,
                            VIVID_DISPLAY_CONSUMER_BUFFER_PAINTABLE_ERROR_PROTOCOL,
                            "BIND_BUFFERS root is not an object");
        g_object_unref(parser);
        return FALSE;
    }

    const gboolean ok =
        append_generation_from_json(self, json_node_get_object(root), fd_list, error);
    g_object_unref(parser);
    return ok;
}

gboolean
vivid_display_consumer_buffer_paintable_show_frame_with_sync(
    VividDisplayConsumerBufferPaintable* self,
    guint64                               generation_id,
    guint32                               buffer_index,
    gint                                  acquire_sync_fd,
    gint                                  release_fd,
    GError**                              error)
{
    g_return_val_if_fail(VIVID_DISPLAY_CONSUMER_IS_BUFFER_PAINTABLE(self), FALSE);

    VividDmaBufGeneration* generation = find_generation(self, generation_id);
    VividDmaBufBuffer* buffer = find_buffer(generation, buffer_index);
    if (!generation || !buffer) {
        if (generation && release_fd >= 0) {
            finish_release(generation->drm_fd, release_fd, -1, generation_id,
                           buffer_index, "shadow-copy-missing-buffer");
        }
        if (acquire_sync_fd >= 0)
            close(acquire_sync_fd);
        if (release_fd >= 0)
            close(release_fd);
        g_set_error(error,
                    VIVID_DISPLAY_CONSUMER_BUFFER_PAINTABLE_ERROR,
                    VIVID_DISPLAY_CONSUMER_BUFFER_PAINTABLE_ERROR_PROTOCOL,
                    "FRAME_READY references unknown generation=%" G_GUINT64_FORMAT " buffer=%u",
                    generation_id,
                    buffer_index);
        return FALSE;
    }
    if (acquire_sync_fd < -1 || release_fd < 0) {
        if (acquire_sync_fd >= 0)
            close(acquire_sync_fd);
        if (release_fd >= 0) {
            finish_release(generation->drm_fd, release_fd, -1, generation_id,
                           buffer_index, "missing-shadow-sync-fd");
        }
        if (release_fd >= 0)
            close(release_fd);
        g_set_error(error,
                    VIVID_DISPLAY_CONSUMER_BUFFER_PAINTABLE_ERROR,
                    VIVID_DISPLAY_CONSUMER_BUFFER_PAINTABLE_ERROR_PROTOCOL,
                    "shadow-copy FRAME_READY has invalid sync descriptors "
                    "generation=%" G_GUINT64_FORMAT " buffer=%u acquire=%d release=%d",
                    generation_id,
                    buffer_index,
                    acquire_sync_fd,
                    release_fd);
        return FALSE;
    }
#ifdef VIVID_HAVE_WAYLAND_DIRECT
    if (generation->pool) {
        if (present_direct(self, generation, buffer, acquire_sync_fd, release_fd))
            return TRUE;
        /* No commit was issued and the descriptors are still ours. Fall
         * back once for the whole generation, including the current frame. */
        g_message("VividDisplayConsumer: direct presentation unavailable for generation=%"
                  G_GUINT64_FORMAT ", using Vulkan shadow-copy", generation_id);
        g_clear_pointer(&generation->pool, vivid_wayland_pool_free);
        if (!prepare_shadow(self, generation, error)) {
            if (acquire_sync_fd >= 0)
                close(acquire_sync_fd);
            finish_release(generation->drm_fd, release_fd, -1, generation_id,
                           buffer_index, "shadow-fallback-failed");
            close(release_fd);
            return FALSE;
        }
    }
#endif
    if (!buffer->has_vk_image || buffer->vk_image.image == VK_NULL_HANDLE) {
        if (acquire_sync_fd >= 0)
            close(acquire_sync_fd);
        finish_release(generation->drm_fd, release_fd, -1, generation_id,
                       buffer_index, "shadow-copy-missing-import");
        close(release_fd);
        g_set_error(error,
                    VIVID_DISPLAY_CONSUMER_BUFFER_PAINTABLE_ERROR,
                    VIVID_DISPLAY_CONSUMER_BUFFER_PAINTABLE_ERROR_DMABUF,
                    "Vulkan relay buffer is not imported generation=%" G_GUINT64_FORMAT
                    " buffer=%u",
                    generation_id,
                    buffer_index);
        return FALSE;
    }

    VividReleaseSignalContext release_context = {
        .drm_fd = generation->drm_fd,
        .generation = generation_id,
        .buffer_index = buffer_index,
        .context = "shadow-copy-complete",
    };

    /*
     * The blitter imports the acquire on the GPU or checks the signaled
     * fence after GLib wakes the main loop. An already completed frame
     * needs no acquire FD. The copy fence orders GDK reads and slot reuse.
     */
    ww_vk_blitter_tick_pending_destroys(&self->vk_blitter);
    const int blit_rc = ww_vk_blitter_blit(&self->vk_blitter,
                                           buffer->vk_image.image,
                                           generation->width,
                                           generation->height,
                                           acquire_sync_fd,
                                           release_fd,
                                           blitter_finish_release,
                                           &release_context);
    acquire_sync_fd = -1;
    release_fd = -1;
    if (blit_rc < 0) {
        g_set_error(error,
                    VIVID_DISPLAY_CONSUMER_BUFFER_PAINTABLE_ERROR,
                    VIVID_DISPLAY_CONSUMER_BUFFER_PAINTABLE_ERROR_DMABUF,
                    "Vulkan shadow-copy blit failed rc=%d generation=%" G_GUINT64_FORMAT
                    " buffer=%u",
                    blit_rc,
                    generation_id,
                    buffer_index);
        return FALSE;
    }
    if (blit_rc == WW_VK_BLIT_DROPPED) {
        /*
         * The GPU is still busy with earlier copies; the frame was handed back
         * to the producer and the shadow keeps the newest completed frame, so
         * the current texture stays valid and nothing needs repainting.
         */
        return TRUE;
    }

    /* GDK textures are immutable. Build one per frame and keep the shared
     * descriptors open until the last snapshot releases its texture, even
     * if UNBIND has already retired the pool. */
    GUnixFDList* fds = g_object_ref(generation->shadow_fds);
    GdkTexture* texture = gdk_dmabuf_texture_builder_build(
        generation->shadow_builder, g_object_unref, fds, error);
    if (!texture) {
        g_object_unref(fds);
        return FALSE;
    }

    const gboolean size_changed =
        self->current_width != generation->width ||
        self->current_height != generation->height;

#ifdef VIVID_HAVE_WAYLAND_DIRECT
    vivid_wayland_view_clear(&self->view);
#endif
    g_clear_object(&self->texture);
    self->texture = texture;
    self->current_width = generation->width;
    self->current_height = generation->height;

    if (size_changed)
        gdk_paintable_invalidate_size(GDK_PAINTABLE(self));
    gdk_paintable_invalidate_contents(GDK_PAINTABLE(self));
    return TRUE;
}

void
vivid_display_consumer_buffer_paintable_set_config(
    VividDisplayConsumerBufferPaintable* self,
    gdouble                               source_x,
    gdouble                               source_y,
    gdouble                               source_width,
    gdouble                               source_height,
    gdouble                               dest_x,
    gdouble                               dest_y,
    gdouble                               dest_width,
    gdouble                               dest_height,
    guint                                 transform,
    gdouble                               clear_r,
    gdouble                               clear_g,
    gdouble                               clear_b,
    gdouble                               clear_a)
{
    g_return_if_fail(VIVID_DISPLAY_CONSUMER_IS_BUFFER_PAINTABLE(self));

    self->source[0] = (gfloat)source_x;
    self->source[1] = (gfloat)source_y;
    self->source[2] = (gfloat)source_width;
    self->source[3] = (gfloat)source_height;
    self->dest[0] = (gfloat)dest_x;
    self->dest[1] = (gfloat)dest_y;
    self->dest[2] = (gfloat)dest_width;
    self->dest[3] = (gfloat)dest_height;
    self->transform = transform;
    self->clear[0] = (gfloat)clear_r;
    self->clear[1] = (gfloat)clear_g;
    self->clear[2] = (gfloat)clear_b;
    self->clear[3] = (gfloat)clear_a;
    self->have_config = TRUE;

    gdk_paintable_invalidate_contents(GDK_PAINTABLE(self));
}

void
vivid_display_consumer_buffer_paintable_unbind(
    VividDisplayConsumerBufferPaintable* self,
    guint64                               generation)
{
    g_return_if_fail(VIVID_DISPLAY_CONSUMER_IS_BUFFER_PAINTABLE(self));

    /* Keep the committed child surface or GdkTexture visible until a
     * replacement frame arrives. Neither requires the retired pool. */
    remove_generation(self, generation);
}

void
vivid_display_consumer_buffer_paintable_clear(
    VividDisplayConsumerBufferPaintable* self)
{
    g_return_if_fail(VIVID_DISPLAY_CONSUMER_IS_BUFFER_PAINTABLE(self));

    clear_state(self, TRUE);
}

static void
clear_state(VividDisplayConsumerBufferPaintable* self,
            gboolean                             invalidate)
{
#ifdef VIVID_HAVE_WAYLAND_DIRECT
    vivid_wayland_view_clear(&self->view);
    g_clear_object(&self->surface);
#endif
    g_clear_object(&self->texture);
    if (self->generations) {
        for (guint i = 0; i < self->generations->len; i++) {
            drain_blitter_before_buffer_teardown(self,
                                                 g_ptr_array_index(self->generations, i));
        }
        g_ptr_array_set_size(self->generations, 0);
    }
#ifdef VIVID_HAVE_WAYLAND_DIRECT
    g_clear_pointer(&self->direct, vivid_wayland_direct_free);
#endif
    /* Unlike UNBIND, a full clear ends presentation. Drop the device after
     * its imports so a disconnected monitor does not hold GPU resources
     * until the next GJS collection. A later bind can select a new GPU. */
    if (self->relay) {
        ww_vk_blitter_shutdown(&self->vk_blitter);
        g_rc_box_release_full(self->relay, relay_device_destroy);
        self->relay = NULL;
    }
    self->current_width = 0;
    self->current_height = 0;
    self->have_config = FALSE;
    if (invalidate) {
        gdk_paintable_invalidate_contents(GDK_PAINTABLE(self));
        gdk_paintable_invalidate_size(GDK_PAINTABLE(self));
    }
}
