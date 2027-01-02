#include "vivid_renderer_worker_common.h"
#include "vivid_renderer_sync.h"

#include <gio/gio.h>
#include <xf86drm.h>

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <string.h>
#include <unistd.h>

static gchar*
byte_view_dup(const VividRendererByteView* view)
{
    return view ? g_strndup((const gchar*)view->data, view->length) : NULL;
}

static gboolean
resolve_expected_gpu(const VividRendererHostInit* init,
                     VividRendererWorkerCommon* common,
                     GError** error)
{
    g_autofree gchar* render_node = byte_view_dup(&init->render_node);
    g_autofree gchar* uuid = render_node && *render_node ? NULL :
        vivid_gpu_uuid_selector(init->expected_device_uuid);
    const gchar* selector = uuid ? uuid : render_node;
    VividGpuDeviceList devices;
    const gboolean scene = init->renderer_kind == VIVID_RENDERER_KIND_SCENE;
    if (!selector || !*selector ||
        !vivid_gpu_devices_query_with_probe(&devices, selector,
                                            scene ? VIVID_GPU_QUERY_SCENE_CAPS : VIVID_GPU_QUERY_IDENTITY,
                                            scene ? &common->gpu_probe : NULL) ||
        !vivid_gpu_devices_resolve(&devices, selector, &common->gpu)) {
        g_set_error(error,
                    G_IO_ERROR,
                    G_IO_ERROR_NOT_FOUND,
                    "worker cannot resolve expected GPU '%s'",
                    selector ? selector : "(unspecified)");
        return FALSE;
    }
    if (memcmp(common->gpu.uuid,
               init->expected_device_uuid,
               VIVID_RENDERER_UUID_BYTES) != 0) {
        g_set_error(error,
                    G_IO_ERROR,
                    G_IO_ERROR_FAILED,
                    "worker GPU UUID does not match INIT selector '%s'",
                    selector);
        return FALSE;
    }
    return TRUE;
}

gboolean
vivid_renderer_worker_common_init(VividRendererWorkerCommon* common,
                                  VividRendererHost* host,
                                  const VividRendererHostInit* init,
                                  GError** error)
{
    if (!common || !host || !init) {
        g_set_error_literal(error,
                            G_IO_ERROR,
                            G_IO_ERROR_INVALID_ARGUMENT,
                            "worker common initialization requires host and INIT data");
        return FALSE;
    }
    memset(common, 0, sizeof(*common));
    common->drm_fd = -1;
    common->signaled_sync_fd = -1;
    common->host = host;
    g_mutex_init(&common->release_lock);
    if (!resolve_expected_gpu(init, common, error)) {
        vivid_renderer_worker_common_clear(common);
        return FALSE;
    }

    common->project_path = byte_view_dup(&init->project_path);
    common->settings_json = byte_view_dup(&init->settings_json);
    common->properties_json = byte_view_dup(&init->properties_json);
    /* INIT names the node the daemon can reopen to signal a DRM timeline.
     * With UUID-only INIT a locally discovered node is still useful to the
     * renderer, but the shared release timeline must use eventfd. */
    if (init->render_node.length) {
        common->drm_fd = open(common->gpu.render_node, O_RDWR | O_CLOEXEC);
        if (common->drm_fd < 0)
            g_warning("VividRendererWorkerCommon: cannot open %s for release timeline: %s",
                      common->gpu.render_node, g_strerror(errno));
    }
    if (!vivid_renderer_release_timeline_init(&common->release_timeline,
                                              common->drm_fd,
                                              error)) {
        vivid_renderer_worker_common_clear(common);
        return FALSE;
    }
    g_message("VividRendererWorkerCommon: renderer=%s instance=%" G_GUINT64_FORMAT
              " selector=%s drm=%u:%u project=%s",
              vivid_renderer_host_renderer_id(host),
              vivid_renderer_host_instance_id(host),
              common->gpu.selector,
              common->gpu.drm_render_major,
              common->gpu.drm_render_minor,
              common->project_path);
    return TRUE;
}

static gboolean
publish_ready(VividRendererWorkerCommon* common,
              guint64 request_id,
              GError** error)
{
    const gsize render_node_length = strlen(common->gpu.render_node);
    const gsize payload_length = VIVID_RENDERER_READY_FIXED_BYTES +
        render_node_length;
    g_autofree guint8* payload = g_malloc0(payload_length);
    memcpy(payload + VIVID_RENDERER_READY_DEVICE_UUID_OFFSET,
           common->gpu.uuid,
           VIVID_RENDERER_UUID_BYTES);
    memcpy(payload + VIVID_RENDERER_READY_DRIVER_UUID_OFFSET,
           common->gpu.driver_uuid,
           VIVID_RENDERER_UUID_BYTES);
    vivid_renderer_wire_write_u32(payload +
                                      VIVID_RENDERER_READY_DRM_RENDER_MAJOR_OFFSET,
                                  common->gpu.drm_render_major);
    vivid_renderer_wire_write_u32(payload +
                                      VIVID_RENDERER_READY_DRM_RENDER_MINOR_OFFSET,
                                  common->gpu.drm_render_minor);
    vivid_renderer_wire_write_u32(payload +
                                      VIVID_RENDERER_READY_RENDER_NODE_LENGTH_OFFSET,
                                  (guint32)render_node_length);
    memcpy(payload + VIVID_RENDERER_READY_FIXED_BYTES,
           common->gpu.render_node,
           render_node_length);
    return vivid_renderer_host_publish_borrowed(common->host,
                                                VIVID_RENDERER_MSG_READY,
                                                request_id,
                                                payload,
                                                payload_length,
                                                NULL,
                                                0,
                                                error);
}

static gboolean
publish_format_caps(VividRendererWorkerCommon* common,
                    guint64 request_id,
                    const VividRendererWorkerFormatCap* caps,
                    guint32 n_caps,
                    guint32 memory_hints,
                    guint32 color_caps,
                    guint32 relay_modes,
                    guint32 extent_max_width,
                    guint32 extent_max_height,
                    guint32 pool_size_min,
                    guint32 pool_size_max,
                    GError** error)
{
    if (!caps || n_caps == 0 || n_caps > VIVID_RENDERER_MAX_FORMAT_CAPS) {
        g_set_error_literal(error,
                            G_IO_ERROR,
                            G_IO_ERROR_INVALID_ARGUMENT,
                            "worker must publish at least one bounded format capability");
        return FALSE;
    }
    const gsize payload_length = VIVID_RENDERER_FORMAT_CAPS_FIXED_BYTES +
        (gsize)n_caps * VIVID_RENDERER_FORMAT_CAPABILITY_BYTES;
    g_autofree guint8* payload = g_malloc0(payload_length);
    vivid_renderer_wire_write_u32(payload +
                                      VIVID_RENDERER_FORMAT_CAPS_MEMORY_HINTS_OFFSET,
                                  memory_hints);
    vivid_renderer_wire_write_u32(payload +
                                      VIVID_RENDERER_FORMAT_CAPS_SYNC_CAPS_OFFSET,
                                  common->release_timeline.mode |
                                      VIVID_RENDERER_SYNC_CAP_ACQUIRE_READY);
    vivid_renderer_wire_write_u32(payload +
                                      VIVID_RENDERER_FORMAT_CAPS_COLOR_CAPS_OFFSET,
                                  color_caps);
    vivid_renderer_wire_write_u32(payload +
                                      VIVID_RENDERER_FORMAT_CAPS_RELAY_MODES_OFFSET,
                                  relay_modes);
    vivid_renderer_wire_write_u32(payload +
                                      VIVID_RENDERER_FORMAT_CAPS_EXTENT_MAX_WIDTH_OFFSET,
                                  extent_max_width);
    vivid_renderer_wire_write_u32(payload +
                                      VIVID_RENDERER_FORMAT_CAPS_EXTENT_MAX_HEIGHT_OFFSET,
                                  extent_max_height);
    vivid_renderer_wire_write_u32(payload +
                                      VIVID_RENDERER_FORMAT_CAPS_POOL_SIZE_MIN_OFFSET,
                                  pool_size_min);
    vivid_renderer_wire_write_u32(payload +
                                      VIVID_RENDERER_FORMAT_CAPS_POOL_SIZE_MAX_OFFSET,
                                  pool_size_max);
    vivid_renderer_wire_write_u32(payload +
                                      VIVID_RENDERER_FORMAT_CAPS_CAPABILITY_COUNT_OFFSET,
                                  n_caps);
    for (guint32 i = 0; i < n_caps; i++) {
        guint8* record = payload + VIVID_RENDERER_FORMAT_CAPS_FIXED_BYTES +
            (gsize)i * VIVID_RENDERER_FORMAT_CAPABILITY_BYTES;
        vivid_renderer_wire_write_u32(
            record + VIVID_RENDERER_FORMAT_CAPABILITY_FOURCC_OFFSET,
            caps[i].fourcc);
        vivid_renderer_wire_write_u32(
            record + VIVID_RENDERER_FORMAT_CAPABILITY_PLANE_COUNT_OFFSET,
            caps[i].plane_count);
        vivid_renderer_wire_write_u64(
            record + VIVID_RENDERER_FORMAT_CAPABILITY_MODIFIER_OFFSET,
            caps[i].modifier);
    }
    return vivid_renderer_host_publish_borrowed(common->host,
                                                VIVID_RENDERER_MSG_FORMAT_CAPS,
                                                request_id,
                                                payload,
                                                payload_length,
                                                NULL,
                                                0,
                                                error);
}

gboolean
vivid_renderer_worker_common_publish_handshake(
    VividRendererWorkerCommon* common,
    guint64 request_id,
    const VividRendererWorkerFormatCap* caps,
    guint32 n_caps,
    guint32 memory_hints,
    guint32 color_caps,
    guint32 relay_modes,
    guint32 extent_max_width,
    guint32 extent_max_height,
    guint32 pool_size_min,
    guint32 pool_size_max,
    GError** error)
{
    if (!common || !common->release_timeline.mode ||
        !publish_ready(common, request_id, error) ||
        !publish_format_caps(common,
                             request_id,
                             caps,
                             n_caps,
                             memory_hints,
                             color_caps,
                             relay_modes,
                             extent_max_width,
                             extent_max_height,
                             pool_size_min,
                             pool_size_max,
                             error)) {
        return FALSE;
    }
    gint timeline_fd = -1;
    if (!vivid_renderer_release_timeline_take_export_fd(&common->release_timeline,
                                                        &timeline_fd,
                                                        error)) {
        return FALSE;
    }
    return vivid_renderer_host_publish_moved(common->host,
                                             VIVID_RENDERER_MSG_RELEASE_TIMELINE,
                                             request_id,
                                             NULL,
                                             0,
                                             &timeline_fd,
                                             1,
                                             error);
}

guint32
vivid_renderer_worker_common_read_audio_samples(
    const VividRendererPacket* packet,
    gfloat samples[VIVID_RENDERER_MAX_AUDIO_SAMPLES],
    GError** error)
{
    /* The transport has validated the count and payload length. Reject a
     * malformed spectrum before passing any of it to the renderer. */
    const guint32 count = vivid_renderer_wire_read_u32(
        packet->payload + VIVID_RENDERER_SET_AUDIO_SAMPLES_COUNT_OFFSET);
    const guint8* values = packet->payload + VIVID_RENDERER_SET_AUDIO_SAMPLES_FIXED_BYTES;
    for (guint32 i = 0; i < count; i++) {
        samples[i] = vivid_renderer_wire_read_f32(values + i * sizeof(float));
        if (!isfinite(samples[i]) || samples[i] < 0.0f) {
            g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                                "SET_AUDIO_SAMPLES contains an invalid sample");
            return 0;
        }
    }
    return count;
}

gboolean
vivid_renderer_worker_common_parse_negotiation(
    const VividRendererPacket* packet,
    VividRendererWorkerNegotiation* negotiation,
    GError** error)
{
    if (!packet || !negotiation ||
        packet->header.opcode != VIVID_RENDERER_MSG_NEGOTIATE_BUFFERS) {
        g_set_error_literal(error,
                            G_IO_ERROR,
                            G_IO_ERROR_INVALID_ARGUMENT,
                            "worker expected NEGOTIATE_BUFFERS");
        return FALSE;
    }
    *negotiation = (VividRendererWorkerNegotiation) {
        .fourcc = vivid_renderer_wire_read_u32(
            packet->payload + VIVID_RENDERER_NEGOTIATE_BUFFERS_FOURCC_OFFSET),
        .width = vivid_renderer_wire_read_u32(
            packet->payload + VIVID_RENDERER_NEGOTIATE_BUFFERS_WIDTH_OFFSET),
        .height = vivid_renderer_wire_read_u32(
            packet->payload + VIVID_RENDERER_NEGOTIATE_BUFFERS_HEIGHT_OFFSET),
        .plane_count = vivid_renderer_wire_read_u32(
            packet->payload + VIVID_RENDERER_NEGOTIATE_BUFFERS_PLANE_COUNT_OFFSET),
        .pool_size = vivid_renderer_wire_read_u32(
            packet->payload + VIVID_RENDERER_NEGOTIATE_BUFFERS_POOL_SIZE_OFFSET),
        .memory_source = (VividRendererMemorySource)vivid_renderer_wire_read_u32(
            packet->payload + VIVID_RENDERER_NEGOTIATE_BUFFERS_MEMORY_SOURCE_OFFSET),
        .sync_mode = vivid_renderer_wire_read_u32(
            packet->payload + VIVID_RENDERER_NEGOTIATE_BUFFERS_SYNC_MODE_OFFSET),
        .modifier = vivid_renderer_wire_read_u64(
            packet->payload + VIVID_RENDERER_NEGOTIATE_BUFFERS_MODIFIER_OFFSET),
    };
    if (negotiation->width == 0 || negotiation->height == 0 ||
        negotiation->plane_count == 0 ||
        negotiation->plane_count > VIVID_RENDERER_MAX_PLANES ||
        negotiation->pool_size == 0 ||
        negotiation->pool_size > VIVID_RENDERER_MAX_POOL_BUFFERS ||
        negotiation->memory_source > VIVID_RENDERER_MEMORY_SOURCE_DMABUF_HEAP_RESERVED ||
        !negotiation->sync_mode ||
        negotiation->sync_mode != vivid_renderer_sync_mode_from_caps(negotiation->sync_mode)) {
        g_set_error_literal(error,
                            G_IO_ERROR,
                            G_IO_ERROR_INVALID_DATA,
                            "NEGOTIATE_BUFFERS contains an unsupported bounded scheme");
        return FALSE;
    }
    negotiation->acquire_ready = !!(negotiation->sync_mode & VIVID_RENDERER_SYNC_CAP_ACQUIRE_READY);
    negotiation->sync_mode &= ~VIVID_RENDERER_SYNC_CAP_ACQUIRE_READY;
    return TRUE;
}

gboolean
vivid_renderer_worker_common_publish_pool(
    VividRendererWorkerCommon* common,
    guint64 request_id,
    const VividRendererWorkerNegotiation* negotiation,
    const VividProducerBufferSet* pool,
    gboolean renegotiable,
    GError** error)
{
    if (!common || !negotiation || !pool || pool->n_buffers == 0 ||
        negotiation->sync_mode != common->release_timeline.mode ||
        pool->n_buffers > G_N_ELEMENTS(pool->buffers) ||
        pool->n_buffers != negotiation->pool_size ||
        pool->width != negotiation->width || pool->height != negotiation->height ||
        pool->fourcc != negotiation->fourcc || pool->modifier != negotiation->modifier) {
        g_set_error_literal(error,
                            G_IO_ERROR,
                            G_IO_ERROR_INVALID_DATA,
                            "backend pool does not match the negotiated scheme");
        return FALSE;
    }
    /* The backend now owns a live instance. Dropping the probe earlier
     * would let the loader unload and reload drivers during negotiation. */
    g_clear_pointer(&common->gpu_probe, vivid_gpu_probe_free);
    const guint32 plane_count = pool->buffers[0].n_planes;
    if (plane_count == 0 || plane_count > G_N_ELEMENTS(pool->buffers[0].planes) ||
        plane_count != negotiation->plane_count) {
        g_set_error(error,
                    G_IO_ERROR,
                    G_IO_ERROR_INVALID_DATA,
                    "backend pool plane count does not match negotiation pool=%u negotiated=%u",
                    plane_count,
                    negotiation->plane_count);
        return FALSE;
    }
    const gsize flat_count = (gsize)pool->n_buffers * plane_count;
    if (flat_count > VIVID_RENDERER_MAX_FDS_PER_MESSAGE) {
        g_set_error(error,
                    G_IO_ERROR,
                    G_IO_ERROR_NO_SPACE,
                    "backend pool requires %zu DMA-BUF fds but protocol limit is %u",
                    flat_count,
                    VIVID_RENDERER_MAX_FDS_PER_MESSAGE);
        return FALSE;
    }

    const gsize payload_length = VIVID_RENDERER_BIND_BUFFERS_FIXED_BYTES +
        flat_count * VIVID_RENDERER_BUFFER_PLANE_BYTES;
    g_autofree guint8* payload = g_malloc0(payload_length);
    const guint64 generation = common->pool_generation + 1;
    vivid_renderer_wire_write_u64(payload +
                                      VIVID_RENDERER_BIND_BUFFERS_POOL_GENERATION_OFFSET,
                                  generation);
    vivid_renderer_wire_write_u32(payload + VIVID_RENDERER_BIND_BUFFERS_FOURCC_OFFSET,
                                  pool->fourcc);
    vivid_renderer_wire_write_u32(payload + VIVID_RENDERER_BIND_BUFFERS_WIDTH_OFFSET,
                                  pool->width);
    vivid_renderer_wire_write_u32(payload + VIVID_RENDERER_BIND_BUFFERS_HEIGHT_OFFSET,
                                  pool->height);
    vivid_renderer_wire_write_u32(payload +
                                      VIVID_RENDERER_BIND_BUFFERS_BUFFER_COUNT_OFFSET,
                                  pool->n_buffers);
    vivid_renderer_wire_write_u32(payload +
                                      VIVID_RENDERER_BIND_BUFFERS_PLANE_COUNT_OFFSET,
                                  plane_count);
    vivid_renderer_wire_write_u32(payload +
                                      VIVID_RENDERER_BIND_BUFFERS_MEMORY_SOURCE_OFFSET,
                                  negotiation->memory_source);
    const guint32 flags =
        (pool->premultiplied ? VIVID_RENDERER_BUFFER_FLAG_PREMULTIPLIED : 0u) |
        (renegotiable ? VIVID_RENDERER_BUFFER_FLAG_RENEGOTIABLE : 0u);
    vivid_renderer_wire_write_u32(payload + VIVID_RENDERER_BIND_BUFFERS_FLAGS_OFFSET, flags);
    vivid_renderer_wire_write_u64(payload + VIVID_RENDERER_BIND_BUFFERS_MODIFIER_OFFSET,
                                  pool->modifier);

    gint fds[VIVID_RENDERER_MAX_FDS_PER_MESSAGE];
    size_t fd_count = 0;
    for (guint32 buffer_i = 0; buffer_i < pool->n_buffers; buffer_i++) {
        const VividProducerBuffer* buffer = &pool->buffers[buffer_i];
        if (buffer->index != buffer_i || buffer->n_planes != plane_count) {
            g_set_error(error,
                        G_IO_ERROR,
                        G_IO_ERROR_INVALID_DATA,
                        "backend pool buffer=%u metadata mismatch index=%u planes=%u expected-planes=%u",
                        buffer_i,
                        buffer->index,
                        buffer->n_planes,
                        plane_count);
            return FALSE;
        }
        for (guint32 plane_i = 0; plane_i < plane_count; plane_i++) {
            const VividProducerPlane* plane = &buffer->planes[plane_i];
            if (plane->fd < 0 || plane->stride == 0 || buffer->size == 0) {
                g_set_error(error,
                            G_IO_ERROR,
                            G_IO_ERROR_INVALID_DATA,
                            "backend pool buffer=%u plane=%u is invalid fd=%d stride=%u size=%" G_GUINT64_FORMAT,
                            buffer_i,
                            plane_i,
                            plane->fd,
                            plane->stride,
                            buffer->size);
                return FALSE;
            }
            guint8* record = payload + VIVID_RENDERER_BIND_BUFFERS_FIXED_BYTES +
                fd_count * VIVID_RENDERER_BUFFER_PLANE_BYTES;
            vivid_renderer_wire_write_u32(
                record + VIVID_RENDERER_BUFFER_PLANE_STRIDE_OFFSET,
                plane->stride);
            vivid_renderer_wire_write_u32(
                record + VIVID_RENDERER_BUFFER_PLANE_OFFSET_OFFSET,
                plane->offset);
            vivid_renderer_wire_write_u64(
                record + VIVID_RENDERER_BUFFER_PLANE_SIZE_OFFSET,
                buffer->size);
            fds[fd_count++] = plane->fd;
        }
    }
    if (!vivid_renderer_host_publish_borrowed(common->host,
                                              VIVID_RENDERER_MSG_BIND_BUFFERS,
                                              request_id,
                                              payload,
                                              payload_length,
                                              fds,
                                              fd_count,
                                              error)) {
        return FALSE;
    }
    g_mutex_lock(&common->release_lock);
    common->pool_generation = generation;
    common->reported_upscale = (VividFrameUpscaleStatus){0};
    common->acquire_ready = negotiation->acquire_ready;
    common->pool_buffer_count = pool->n_buffers;
    memset(common->buffer_release_points,
           0,
           sizeof(common->buffer_release_points));
    g_mutex_unlock(&common->release_lock);
    g_message("VividRendererWorkerCommon: renderer=%s instance=%" G_GUINT64_FORMAT
              " pool-generation=%" G_GUINT64_FORMAT " buffers=%u planes=%u"
              " fourcc=0x%08x modifier=0x%016" G_GINT64_MODIFIER "x fds=%zu",
              vivid_renderer_host_renderer_id(common->host),
              vivid_renderer_host_instance_id(common->host),
              generation,
              pool->n_buffers,
              plane_count,
              pool->fourcc,
              pool->modifier,
              fd_count);
    return TRUE;
}

static gboolean
create_signaled_sync_file(VividRendererWorkerCommon* common,
                          gint* out_fd,
                          GError** error)
{
    guint32 handle = 0;
    errno = 0;
    gint result = drmSyncobjCreate(common->drm_fd,
                                   DRM_SYNCOBJ_CREATE_SIGNALED,
                                   &handle);
    if (result != 0) {
        const gint saved_error = errno != 0 ? errno : -result;
        g_set_error(error,
                    G_IO_ERROR,
                    g_io_error_from_errno(saved_error),
                    "failed to create explicit signaled acquire fence: %s",
                    g_strerror(saved_error));
        return FALSE;
    }
    errno = 0;
    result = drmSyncobjExportSyncFile(common->drm_fd, handle, out_fd);
    const gint saved_error = result == 0 ? 0 : (errno != 0 ? errno : -result);
    (void)drmSyncobjDestroy(common->drm_fd, handle);
    if (result != 0 || *out_fd < 0) {
        g_set_error(error,
                    G_IO_ERROR,
                    g_io_error_from_errno(saved_error),
                    "failed to export explicit signaled acquire fence: %s",
                    g_strerror(saved_error));
        return FALSE;
    }
    return TRUE;
}

static gboolean
upscale_status_equal(VividUpscaleStatus a, VividUpscaleStatus b)
{
    return a.mode == b.mode && a.upscaled == b.upscaled && a.restored == b.restored &&
        a.skipped == b.skipped && a.error == b.error;
}

void
vivid_renderer_worker_common_report_upscale(VividRendererWorkerCommon* common,
                                            VividFrameUpscaleStatus state)
{
    /* Only the frame thread publishes these snapshots. Never block delivery
     * or restart a worker on an optional state notification during quiesce. */
    const VividUpscaleStatus video = state.video;
    const VividUpscaleStatus image = state.image;
    if (upscale_status_equal(video, common->reported_upscale.video) &&
        upscale_status_equal(image, common->reported_upscale.image) &&
        state.reduced_image_resolution == common->reported_upscale.reduced_image_resolution)
        return;

    enum { json_capacity = 384 };
    guint8 payload[VIVID_RENDERER_STATE_CHANGED_FIXED_BYTES + json_capacity] = {0};
    const gint length = g_snprintf(
        (gchar*)payload + VIVID_RENDERER_STATE_CHANGED_FIXED_BYTES, json_capacity,
        "{\"video-upscale\":{\"mode\":%d,\"upscaled\":%u,\"restored\":%u,"
        "\"skipped\":%u,\"error\":%d},"
        "\"image-upscale\":{\"mode\":%d,\"upscaled\":%u,\"restored\":%u,"
        "\"skipped\":%u,\"error\":%d,\"reduced\":%s}}",
        video.mode, video.upscaled, video.restored, video.skipped, video.error,
        image.mode, image.upscaled, image.restored, image.skipped, image.error,
        state.reduced_image_resolution ? "true" : "false");
    if (length < 0 || length >= json_capacity)
        return;
    vivid_renderer_wire_write_f32(payload + VIVID_RENDERER_STATE_CHANGED_CLEAR_ALPHA_OFFSET, 1.0f);
    vivid_renderer_wire_write_u32(payload + VIVID_RENDERER_STATE_CHANGED_STATE_JSON_LENGTH_OFFSET,
                                  (guint32)length);
    if (vivid_renderer_host_publish_borrowed(common->host, VIVID_RENDERER_MSG_STATE_CHANGED, 0,
                                              payload, VIVID_RENDERER_STATE_CHANGED_FIXED_BYTES + length,
                                              NULL, 0, NULL))
        common->reported_upscale = state;
}

gboolean
vivid_renderer_worker_common_publish_frame(
    VividRendererWorkerCommon* common,
    guint32 buffer_index,
    guint64 target_time_usec,
    gint* acquire_sync_fd,
    GError** error)
{
    if (!common || !acquire_sync_fd || common->pool_generation == 0 ||
        buffer_index >= common->pool_buffer_count) {
        if (acquire_sync_fd)
            vivid_renderer_transport_close_fds(acquire_sync_fd, 1);
        g_set_error_literal(error,
                            G_IO_ERROR,
                            G_IO_ERROR_INVALID_ARGUMENT,
                            "worker frame does not reference the active pool");
        return FALSE;
    }
    /* Only a legacy daemon requires an already-signaled acquire sync_file.
     * The reply to FORMAT_CAPS tells us whether it accepts host completion,
     * independently of how it returns release points to this worker. */
    const gint* fence = acquire_sync_fd;
    if (*acquire_sync_fd < 0 && !common->acquire_ready) {
        if (common->signaled_sync_fd < 0 &&
            !create_signaled_sync_file(common, &common->signaled_sync_fd, error))
            return FALSE;
        fence = &common->signaled_sync_fd;
    }
    const guint64 release_point =
        vivid_renderer_release_timeline_allocate_point(&common->release_timeline);
    if (release_point == 0) {
        vivid_renderer_transport_close_fds(acquire_sync_fd, 1);
        g_set_error_literal(error,
                            G_IO_ERROR,
                            G_IO_ERROR_NO_SPACE,
                            "worker release timeline exhausted its point space");
        return FALSE;
    }
    const guint64 sequence = ++common->next_frame_sequence;
    guint8 payload[VIVID_RENDERER_FRAME_READY_FIXED_BYTES] = {0};
    vivid_renderer_wire_write_u64(payload +
                                      VIVID_RENDERER_FRAME_READY_POOL_GENERATION_OFFSET,
                                  common->pool_generation);
    vivid_renderer_wire_write_u32(payload +
                                      VIVID_RENDERER_FRAME_READY_BUFFER_INDEX_OFFSET,
                                  buffer_index);
    vivid_renderer_wire_write_u32(payload + VIVID_RENDERER_FRAME_READY_FLAGS_OFFSET,
                                  *fence < 0 ? VIVID_RENDERER_FRAME_ACQUIRE_READY : 0);
    vivid_renderer_wire_write_u64(payload + VIVID_RENDERER_FRAME_READY_SEQUENCE_OFFSET,
                                  sequence);
    vivid_renderer_wire_write_u64(payload +
                                      VIVID_RENDERER_FRAME_READY_TARGET_TIME_USEC_OFFSET,
                                  target_time_usec);
    vivid_renderer_wire_write_u64(payload +
                                      VIVID_RENDERER_FRAME_READY_RELEASE_POINT_OFFSET,
                                  release_point);

    const gboolean published = vivid_renderer_host_publish_borrowed(
        common->host, VIVID_RENDERER_MSG_FRAME_READY, 0,
        payload, sizeof(payload), fence, *fence < 0 ? 0 : 1, error);
    vivid_renderer_transport_close_fds(acquire_sync_fd, 1);
    if (!published) {
        g_autoptr(GError) signal_error = NULL;
        if (!vivid_renderer_release_timeline_cancel(&common->release_timeline,
                                                    release_point,
                                                    &signal_error)) {
            g_warning("VividRendererWorkerCommon: failed to cancel rejected"
                      " release-point=%" G_GUINT64_FORMAT ": %s",
                      release_point,
                      signal_error->message);
        }
        return FALSE;
    }
    g_mutex_lock(&common->release_lock);
    common->buffer_release_points[buffer_index] = release_point;
    g_mutex_unlock(&common->release_lock);
    return TRUE;
}

static gboolean
wait_release(gpointer user_data, guint32 buffer_index, guint32 timeout_ms)
{
    VividRendererWorkerCommon* common = user_data;
    if (!common || buffer_index >= VIVID_RENDERER_MAX_POOL_BUFFERS)
        return FALSE;
    g_mutex_lock(&common->release_lock);
    const guint64 release_point = common->buffer_release_points[buffer_index];
    g_mutex_unlock(&common->release_lock);
    g_autoptr(GError) error = NULL;
    if (vivid_renderer_release_timeline_wait(&common->release_timeline,
                                             release_point,
                                             timeout_ms,
                                             &error)) {
        return TRUE;
    }
    g_warning("VividRendererWorkerCommon: renderer=%s instance=%" G_GUINT64_FORMAT
              " buffer=%u release-point=%" G_GUINT64_FORMAT " wait failed: %s",
              vivid_renderer_host_renderer_id(common->host),
              vivid_renderer_host_instance_id(common->host),
              buffer_index,
              release_point,
              error->message);
    return FALSE;
}

VividRendererReleaseGate
vivid_renderer_worker_common_release_gate(VividRendererWorkerCommon* common)
{
    return (VividRendererReleaseGate) {
        .abi_version = VIVID_RENDERER_RELEASE_GATE_ABI_VERSION,
        .user_data = common,
        .wait_release = wait_release,
    };
}

void
vivid_renderer_worker_common_clear(VividRendererWorkerCommon* common)
{
    if (!common)
        return;
    g_clear_pointer(&common->gpu_probe, vivid_gpu_probe_free);
    vivid_renderer_release_timeline_clear(&common->release_timeline);
    vivid_renderer_transport_close_fds(&common->signaled_sync_fd, 1);
    if (common->drm_fd >= 0) {
        close(common->drm_fd);
        common->drm_fd = -1;
    }
    g_free(common->properties_json);
    g_free(common->settings_json);
    g_free(common->project_path);
    common->properties_json = NULL;
    common->settings_json = NULL;
    common->project_path = NULL;
    common->host = NULL;
    g_mutex_clear(&common->release_lock);
}
