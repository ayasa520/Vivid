#define _GNU_SOURCE

#include "vivid_client.h"

#include "vivid_drm_sync.h"
#include "../../../common/vivid_sync_file.h"
#include "vivid_client_log.h"
#include "vivid_client_util.h"

#include <errno.h>
#include <fcntl.h>
#include <json-c/json.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#define VIVID_CLIENT_RECONNECT_INITIAL_MS 1200u
#define VIVID_CLIENT_RECONNECT_MAX_MS 30000u

static void vivid_client_on_readable(VividClient* app);

void
vivid_client_init(VividClient* app, VividClientOps ops)
{
    *app = (VividClient) {
        .ops = ops,
        .producer_fd = -1,
        .running = true,
        .reconnect_delay_ms = VIVID_CLIENT_RECONNECT_INITIAL_MS,
    };
    vivid_client_default_socket_path(app->socket_path, sizeof(app->socket_path));
}

void
vivid_client_output_init(VividClient* app, VividClientOutput* output, uint32_t slot)
{
    *output = (VividClientOutput) {
        .app = app,
        .scale_int = 1,
        .consumer_output_id = slot + 1,
        .monitor_index = slot,
        .pending_acquire_fd = -1,
        .pending_release_fd = -1,
        .generation.drm_fd = -1,
    };
    app->outputs[slot] = output;
    if (slot == app->n_outputs)
        app->n_outputs++;
}

double
vivid_client_output_scale(const VividClientOutput* output)
{
    if (!output)
        return 1.0;
    if (output->fractional_120 > 0)
        return (double)output->fractional_120 / 120.0;
    if (output->scale_int > 0)
        return (double)output->scale_int;
    return 1.0;
}

void
vivid_client_output_buffer_size(const VividClientOutput* output, int32_t* w, int32_t* h)
{
    int32_t logical_w = output->configured_w > 0 ? output->configured_w : output->logical_w;
    int32_t logical_h = output->configured_h > 0 ? output->configured_h : output->logical_h;
    if (logical_w <= 0)
        logical_w = output->mode_w > 0 ? output->mode_w : 1280;
    if (logical_h <= 0)
        logical_h = output->mode_h > 0 ? output->mode_h : 720;
    double scale = vivid_client_output_scale(output);
    if (w)
        *w = (int32_t)(logical_w * scale + 0.5);
    if (h)
        *h = (int32_t)(logical_h * scale + 0.5);
    if (w && *w < 1)
        *w = 1;
    if (h && *h < 1)
        *h = 1;
}

static VividClientOutput*
find_output_by_producer_id(VividClient* app, uint32_t output_id)
{
    if (!app || output_id == 0)
        return NULL;
    for (uint32_t i = 0; i < app->n_outputs; i++) {
        if (!app->outputs[i]->destroyed && app->outputs[i]->producer_output_id == output_id)
            return app->outputs[i];
    }
    return NULL;
}

static VividClientOutput*
find_output_by_consumer_id(VividClient* app, uint32_t consumer_id)
{
    if (!app || consumer_id == 0)
        return NULL;
    for (uint32_t i = 0; i < app->n_outputs; i++) {
        if (!app->outputs[i]->destroyed && app->outputs[i]->consumer_output_id == consumer_id)
            return app->outputs[i];
    }
    return NULL;
}

void
vivid_client_output_discard_frame(VividClientOutput* output, const char* reason)
{
    if (!output->pending_buffer)
        return;
    vivid_client_signal_release(output->generation.drm_fd, output->pending_release_fd, reason);
    vivid_client_close_fd(&output->pending_acquire_fd);
    vivid_client_close_fd(&output->pending_release_fd);
    output->pending_buffer = NULL;
}

void
vivid_client_output_retire_generation(VividClientOutput* output, const char* reason)
{
    VividClientGeneration* generation = &output->generation;
    if (!generation->id)
        return;

    vivid_client_output_discard_frame(output, reason);
    if (output->app->ops.retire_direct)
        output->app->ops.retire_direct(output);
    if (output->egl_surface != EGL_NO_SURFACE)
        vivid_client_egl_make_current(&output->app->egl, output->egl_surface);
    vivid_client_close_fd(&generation->drm_fd);
    for (uint32_t i = 0; i < generation->n_buffers; i++) {
        VividClientBoundBuffer* buffer = &generation->buffers[i];
        for (uint32_t p = 0; p < buffer->n_planes; p++)
            vivid_client_close_fd(&buffer->planes[p].fd);
        if (buffer->gl_texture) {
            glDeleteTextures(1, &buffer->gl_texture);
            buffer->gl_texture = 0;
        }
        vivid_client_egl_destroy_image(&output->app->egl, &buffer->egl_image);
    }
    *generation = (VividClientGeneration) { .drm_fd = -1 };
}

static uint64_t
json_u64(json_object* object, const char* key, uint64_t fallback)
{
    json_object* member = NULL;
    if (!object || !json_object_object_get_ex(object, key, &member) || !member)
        return fallback;
    if (json_object_is_type(member, json_type_string)) {
        const char* text = json_object_get_string(member);
        if (!text || !text[0])
            return fallback;
        char* end = NULL;
        unsigned long long value = strtoull(text, &end, 0);
        if (end == text)
            return fallback;
        return (uint64_t)value;
    }
    if (json_object_is_type(member, json_type_int) || json_object_is_type(member, json_type_double))
        return json_object_get_uint64(member);
    return fallback;
}

static uint32_t
json_u32(json_object* object, const char* key, uint32_t fallback)
{
    return (uint32_t)json_u64(object, key, fallback);
}

static const char*
json_str(json_object* object, const char* key, const char* fallback)
{
    json_object* member = NULL;
    if (!object || !json_object_object_get_ex(object, key, &member) || !member)
        return fallback;
    const char* text = json_object_get_string(member);
    return text ? text : fallback;
}

static bool
json_bool_default(json_object* object, const char* key, bool fallback)
{
    json_object* member = NULL;
    if (!object || !json_object_object_get_ex(object, key, &member) || !member)
        return fallback;
    return json_object_get_boolean(member);
}

static double
json_member_double(json_object* object, const char* key, double fallback)
{
    json_object* member = NULL;
    if (!object || !json_object_object_get_ex(object, key, &member) || !member)
        return fallback;
    return json_object_get_double(member);
}

static void
outbox_clear(VividClient* app)
{
    free(app->outbox);
    app->outbox = NULL;
    app->outbox_len = 0;
    app->outbox_off = 0;
}

static bool
queue_bytes(VividClient* app, const uint8_t* data, size_t len)
{
    uint8_t* next = realloc(app->outbox, app->outbox_len + len);
    if (!next)
        return false;
    memcpy(next + app->outbox_len, data, len);
    app->outbox = next;
    app->outbox_len += len;
    return true;
}

static bool
flush_outbox(VividClient* app)
{
    if (app->producer_fd < 0 || app->producer_connecting || !app->outbox)
        return true;
    while (app->outbox_off < app->outbox_len) {
        ssize_t sent = vivid_display_send_bytes_nonblocking(
            app->producer_fd,
            app->outbox + app->outbox_off,
            app->outbox_len - app->outbox_off);
        if (sent < 0) {
            vivid_client_error("producer write failed: %s", strerror((int)-sent));
            vivid_client_disconnect(app, true);
            return false;
        }
        if (sent == 0)
            return true;
        app->outbox_off += (size_t)sent;
    }
    outbox_clear(app);
    return true;
}

static bool
send_json(VividClient* app, uint16_t opcode, json_object* object)
{
    if (!object || app->producer_fd < 0)
        return false;
    const char* text = json_object_to_json_string_ext(object, JSON_C_TO_STRING_PLAIN);
    if (!text)
        return false;
    size_t body_len = strlen(text);
    uint8_t header[4];
    if (body_len > UINT16_MAX - sizeof(header)) {
        vivid_client_error("message %u exceeds the display protocol frame size", opcode);
        app->running = false;
        return false;
    }
    uint16_t total = (uint16_t)(4u + body_len);
    header[0] = (uint8_t)(opcode & 0xffu);
    header[1] = (uint8_t)((opcode >> 8) & 0xffu);
    header[2] = (uint8_t)(total & 0xffu);
    header[3] = (uint8_t)((total >> 8) & 0xffu);
    if (!queue_bytes(app, header, sizeof(header)) ||
        !queue_bytes(app, (const uint8_t*)text, body_len)) {
        vivid_client_error("outbox OOM");
        app->running = false;
        return false;
    }
    return flush_outbox(app);
}

static bool
send_pointer_frame(VividClient* app, uint16_t opcode, const uint8_t* body, size_t body_len)
{
    if (!app || app->producer_fd < 0 || !app->handshake_complete || !body ||
        body_len > VIVID_DISPLAY_POINTER_AXIS_BODY_BYTES) {
        return false;
    }

    /*
     * Pointer frames never carry file descriptors. Queue one contiguous frame
     * so an allocation failure cannot leave a header without its body in the
     * stream outbox. The axis body is the largest pointer message.
     */
    uint8_t frame[VIVID_DISPLAY_FRAME_HEADER_BYTES + VIVID_DISPLAY_POINTER_AXIS_BODY_BYTES];
    const uint16_t total = (uint16_t)(VIVID_DISPLAY_FRAME_HEADER_BYTES + body_len);
    frame[0] = (uint8_t)(opcode & 0xffu);
    frame[1] = (uint8_t)((opcode >> 8) & 0xffu);
    frame[2] = (uint8_t)(total & 0xffu);
    frame[3] = (uint8_t)((total >> 8) & 0xffu);
    memcpy(frame + VIVID_DISPLAY_FRAME_HEADER_BYTES, body, body_len);
    if (!queue_bytes(app, frame, (size_t)total)) {
        vivid_client_error("pointer outbox OOM");
        return false;
    }
    return flush_outbox(app);
}

static json_object*
make_hello(void)
{
    json_object* object = json_object_new_object();
    json_object* features = json_object_new_array();
    json_object_object_add(object, VIVID_JSON_HELLO_PROTOCOL,
                           json_object_new_string(VIVID_DISPLAY_PROTOCOL_NAME));
    json_object_object_add(object, VIVID_JSON_HELLO_VERSION,
                           json_object_new_int((int)VIVID_DISPLAY_PROTOCOL_VERSION));
    json_object_object_add(object, VIVID_JSON_HELLO_CLIENT_NAME,
                           json_object_new_string(VIVID_CLIENT_NAME));
    json_object_object_add(object, VIVID_JSON_HELLO_ROLE, json_object_new_string("consumer"));
    json_object_array_add(features, json_object_new_string("dmabuf-egl-image-v1"));
    json_object_array_add(features, json_object_new_string("dmabuf-caps-v3"));
    json_object_array_add(features, json_object_new_string("explicit-sync-fd-v1"));
    json_object_array_add(features, json_object_new_string("dmabuf-bind-failed-v1"));
    json_object_array_add(features, json_object_new_string("dmabuf-unbind-done-v1"));
    json_object_array_add(features, json_object_new_string("unbind-v2"));
    json_object_array_add(features, json_object_new_string("dmabuf-shadow-copy-v1"));
    json_object_object_add(object, VIVID_JSON_HELLO_FEATURES, features);
    return object;
}

static bool
send_hello_and_caps(VividClient* app)
{
    json_object* caps = vivid_client_egl_build_dmabuf_caps(app);
    if (!caps) {
        vivid_client_error("consumer DMA-BUF capabilities are incomplete; stopping");
        app->running = false;
        return false;
    }

    json_object* hello = make_hello();
    bool hello_sent = send_json(app, VIVID_DISPLAY_REQ_HELLO, hello);
    json_object_put(hello);

    json_object* envelope = json_object_new_object();
    json_object_object_add(envelope, VIVID_JSON_CONSUMER_CAPS_DMABUF_CAPS, caps);
    vivid_client_log("sending consumer caps backend=%s render-node=%s", app->egl.backend,
                     app->egl.identity.render_node[0] ? app->egl.identity.render_node : "(unknown)");
    bool caps_sent = hello_sent && send_json(app, VIVID_DISPLAY_REQ_CONSUMER_CAPS, envelope);
    json_object_put(envelope);
    app->caps_sent = caps_sent;
    return caps_sent;
}

static json_object*
output_payload(const VividClientOutput* output, uint32_t layout_count, bool is_update)
{
    json_object* object = json_object_new_object();
    double scale = vivid_client_output_scale(output);
    int32_t physical_w = 0;
    int32_t physical_h = 0;
    vivid_client_output_buffer_size(output, &physical_w, &physical_h);
    int32_t logical_w = output->configured_w > 0 ? output->configured_w : output->logical_w;
    int32_t logical_h = output->configured_h > 0 ? output->configured_h : output->logical_h;
    if (logical_w <= 0)
        logical_w = output->mode_w > 0 ? output->mode_w : 1280;
    if (logical_h <= 0)
        logical_h = output->mode_h > 0 ? output->mode_h : 720;

    if (is_update) {
        json_object_object_add(object,
                               VIVID_JSON_UPDATE_OUTPUT_OUTPUT_ID,
                               json_object_new_int64(output->producer_output_id));
    }
    json_object_object_add(object,
                           is_update ? VIVID_JSON_UPDATE_OUTPUT_CONSUMER_OUTPUT_ID
                                     : VIVID_JSON_REGISTER_OUTPUT_CONSUMER_OUTPUT_ID,
                           json_object_new_int64(output->consumer_output_id));
    json_object_object_add(object,
                           is_update ? VIVID_JSON_UPDATE_OUTPUT_MONITOR_INDEX
                                     : VIVID_JSON_REGISTER_OUTPUT_MONITOR_INDEX,
                           json_object_new_int64(output->monitor_index));
    json_object_object_add(object,
                           is_update ? VIVID_JSON_UPDATE_OUTPUT_LAYOUT_OUTPUT_COUNT
                                     : VIVID_JSON_REGISTER_OUTPUT_LAYOUT_OUTPUT_COUNT,
                           json_object_new_int64(layout_count));
    json_object_object_add(object,
                           is_update ? VIVID_JSON_UPDATE_OUTPUT_X : VIVID_JSON_REGISTER_OUTPUT_X,
                           json_object_new_int(output->x));
    json_object_object_add(object,
                           is_update ? VIVID_JSON_UPDATE_OUTPUT_Y : VIVID_JSON_REGISTER_OUTPUT_Y,
                           json_object_new_int(output->y));
    json_object_object_add(object,
                           is_update ? VIVID_JSON_UPDATE_OUTPUT_WIDTH
                                     : VIVID_JSON_REGISTER_OUTPUT_WIDTH,
                           json_object_new_int(logical_w));
    json_object_object_add(object,
                           is_update ? VIVID_JSON_UPDATE_OUTPUT_HEIGHT
                                     : VIVID_JSON_REGISTER_OUTPUT_HEIGHT,
                           json_object_new_int(logical_h));
    json_object_object_add(object,
                           is_update ? VIVID_JSON_UPDATE_OUTPUT_PHYSICAL_WIDTH
                                     : VIVID_JSON_REGISTER_OUTPUT_PHYSICAL_WIDTH,
                           json_object_new_int(physical_w));
    json_object_object_add(object,
                           is_update ? VIVID_JSON_UPDATE_OUTPUT_PHYSICAL_HEIGHT
                                     : VIVID_JSON_REGISTER_OUTPUT_PHYSICAL_HEIGHT,
                           json_object_new_int(physical_h));
    json_object_object_add(object,
                           is_update ? VIVID_JSON_UPDATE_OUTPUT_SCALE
                                     : VIVID_JSON_REGISTER_OUTPUT_SCALE,
                           json_object_new_double(scale));
    /* Both native backends report upright window dimensions. SET_CONFIG
     * describes any additional transform in those coordinates. */
    json_object_object_add(object,
                           is_update ? VIVID_JSON_UPDATE_OUTPUT_TRANSFORM
                                     : VIVID_JSON_REGISTER_OUTPUT_TRANSFORM,
                           json_object_new_string("normal"));
    json_object_object_add(object,
                           is_update ? VIVID_JSON_UPDATE_OUTPUT_REFRESH_RATE_MHZ
                                     : VIVID_JSON_REGISTER_OUTPUT_REFRESH_RATE_MHZ,
                           json_object_new_int(output->refresh_mhz));
    json_object_object_add(object,
                           is_update ? VIVID_JSON_UPDATE_OUTPUT_DESKTOP
                                     : VIVID_JSON_REGISTER_OUTPUT_DESKTOP,
                           json_object_new_string(VIVID_CLIENT_NAME));
    json_object_object_add(object,
                           is_update ? VIVID_JSON_UPDATE_OUTPUT_DISPLAY_KEY
                                     : VIVID_JSON_REGISTER_OUTPUT_DISPLAY_KEY,
                           json_object_new_string(output->name[0] ? output->name : "unknown"));
    json_object_object_add(object,
                           is_update ? VIVID_JSON_UPDATE_OUTPUT_DISPLAY_NAME
                                     : VIVID_JSON_REGISTER_OUTPUT_DISPLAY_NAME,
                           json_object_new_string(output->description[0] ? output->description
                                                                         : output->name));
    return object;
}

static bool
output_is_publishable(const VividClientOutput* output)
{
    return output && !output->destroyed && output->configured;
}

void
vivid_client_register_outputs(VividClient* app)
{
    if (app->producer_fd < 0 || !app->caps_sent)
        return;
    uint32_t count = 0;
    for (uint32_t i = 0; i < app->n_outputs; i++) {
        if (output_is_publishable(app->outputs[i]))
            count++;
    }
    for (uint32_t i = 0; i < app->n_outputs; i++) {
        VividClientOutput* output = app->outputs[i];
        if (!output_is_publishable(output) || output->registered)
            continue;
        json_object* payload = output_payload(output, count, false);
        vivid_client_log(
            "REGISTER_OUTPUT monitor=%u consumerOutputId=%u logical=%dx%d scale=%.3f name=%s",
            output->monitor_index,
            output->consumer_output_id,
            output->configured_w,
            output->configured_h,
            vivid_client_output_scale(output),
            output->name[0] ? output->name : "(unnamed)");
        output->registered = send_json(app, VIVID_DISPLAY_REQ_REGISTER_OUTPUT, payload);
        json_object_put(payload);
        if (!output->registered)
            break;
    }
}

void
vivid_client_update_output(VividClient* app, VividClientOutput* output)
{
    if (!app || !output_is_publishable(output) || app->producer_fd < 0 || !output->registered)
        return;
    /* A resize or scale event can race the reply to REGISTER_OUTPUT.
     * Coalesce changes until the producer assigns its output ID. */
    output->update_pending = output->producer_output_id == 0;
    if (output->update_pending)
        return;
    uint32_t count = 0;
    for (uint32_t i = 0; i < app->n_outputs; i++) {
        if (output_is_publishable(app->outputs[i]))
            count++;
    }
    json_object* payload = output_payload(output, count, true);
    send_json(app, VIVID_DISPLAY_REQ_UPDATE_OUTPUT, payload);
    json_object_put(payload);
}

static void
vivid_client_send_bind_failed(VividClient* app,
                              const VividClientGeneration* generation,
                              uint32_t reason,
                              const char* message)
{
    if (!app || !generation || generation->fourcc == 0)
        return;
    json_object* object = json_object_new_object();
    char generation_text[32];
    char modifier_text[32];
    snprintf(generation_text, sizeof(generation_text), "%llu", (unsigned long long)generation->id);
    snprintf(modifier_text, sizeof(modifier_text), "%llu", (unsigned long long)generation->modifier);
    json_object_object_add(object, VIVID_JSON_BIND_FAILED_OUTPUT_ID,
                           json_object_new_int64(generation->output_id));
    json_object_object_add(object, VIVID_JSON_BIND_FAILED_GENERATION,
                           json_object_new_string(generation_text));
    json_object_object_add(object, VIVID_JSON_BIND_FAILED_FOURCC,
                           json_object_new_int64(generation->fourcc));
    json_object_object_add(object, VIVID_JSON_BIND_FAILED_MODIFIER,
                           json_object_new_string(modifier_text));
    json_object_object_add(object, VIVID_JSON_BIND_FAILED_REASON, json_object_new_int((int)reason));
    json_object_object_add(object, VIVID_JSON_BIND_FAILED_MESSAGE,
                           json_object_new_string(message ? message : "DMA-BUF import failed"));
    vivid_client_warn("BIND_FAILED output=%u generation=%llu fourcc=0x%08x reason=%u: %s",
                      generation->output_id,
                      (unsigned long long)generation->id,
                      generation->fourcc,
                      reason,
                      message ? message : "");
    send_json(app, VIVID_DISPLAY_REQ_BIND_FAILED, object);
    json_object_put(object);
}

static void
vivid_client_send_unbind_done(VividClient* app,
                              uint32_t output_id,
                              uint64_t generation)
{
    json_object* object = json_object_new_object();
    char generation_text[32];
    snprintf(generation_text, sizeof(generation_text), "%llu", (unsigned long long)generation);
    json_object_object_add(object, VIVID_JSON_UNBIND_DONE_OUTPUT_ID,
                           json_object_new_int64(output_id));
    json_object_object_add(object, VIVID_JSON_UNBIND_DONE_GENERATION,
                           json_object_new_string(generation_text));
    send_json(app, VIVID_DISPLAY_REQ_UNBIND_DONE, object);
    json_object_put(object);
}

static bool
pointer_output_ready(const VividClientOutput* output)
{
    return output && output->app && output->registered && output->producer_output_id != 0;
}

void
vivid_client_send_pointer_motion(VividClientOutput* output,
                                 double x,
                                 double y,
                                 uint64_t time_usec)
{
    if (!pointer_output_ready(output))
        return;
    uint8_t body[VIVID_DISPLAY_POINTER_MOTION_BODY_BYTES];
    vivid_display_pointer_motion_body_write(body,
                                            output->producer_output_id,
                                            x,
                                            y,
                                            time_usec);
    send_pointer_frame(output->app, VIVID_DISPLAY_REQ_POINTER_MOTION, body, sizeof(body));
}

void
vivid_client_send_pointer_button(VividClientOutput* output,
                                 double x,
                                 double y,
                                 uint32_t button,
                                 uint32_t state,
                                 uint64_t time_usec)
{
    if (!pointer_output_ready(output))
        return;
    uint8_t body[VIVID_DISPLAY_POINTER_BUTTON_BODY_BYTES];
    vivid_display_pointer_button_body_write(body,
                                            output->producer_output_id,
                                            x,
                                            y,
                                            button,
                                            state,
                                            time_usec);
    send_pointer_frame(output->app, VIVID_DISPLAY_REQ_POINTER_BUTTON, body, sizeof(body));
}

void
vivid_client_send_pointer_axis(VividClientOutput* output,
                               double x,
                               double y,
                               double delta_x,
                               double delta_y,
                               uint32_t source,
                               uint64_t time_usec)
{
    if (!pointer_output_ready(output))
        return;
    uint8_t body[VIVID_DISPLAY_POINTER_AXIS_BODY_BYTES];
    vivid_display_pointer_axis_body_write(body,
                                          output->producer_output_id,
                                          x,
                                          y,
                                          delta_x,
                                          delta_y,
                                          source,
                                          time_usec);
    send_pointer_frame(output->app, VIVID_DISPLAY_REQ_POINTER_AXIS, body, sizeof(body));
}

static void
close_recv_fds(VividDisplayRecvState* state)
{
    if (!state)
        return;
    for (size_t i = 0; i < state->n_fds; i++) {
        int fd = vivid_display_recv_state_steal_fd(state, i);
        vivid_client_close_fd(&fd);
    }
}

static void
close_generation_fds(VividClientGeneration* generation)
{
    if (!generation)
        return;
    vivid_client_close_fd(&generation->drm_fd);
    /*
     * Scan every slot rather than only generation->n_buffers. The buffer being
     * decoded can already own one or more stolen SCM_RIGHTS descriptors before
     * it is complete enough to increment n_buffers.
     */
    for (uint32_t i = 0; i < VIVID_CLIENT_MAX_BUFFERS; i++) {
        VividClientBoundBuffer* buffer = &generation->buffers[i];
        for (uint32_t p = 0; p < buffer->n_planes; p++)
            vivid_client_close_fd(&buffer->planes[p].fd);
        buffer->n_planes = 0;
    }
}

static VividClientBoundBuffer*
find_buffer(VividClientGeneration* generation, uint32_t index)
{
    if (!generation)
        return NULL;
    for (uint32_t i = 0; i < generation->n_buffers; i++) {
        if (generation->buffers[i].index == index)
            return &generation->buffers[i];
    }
    return NULL;
}

static void
handle_welcome(VividClient* app, json_object* object)
{
    app->negotiated_version = json_u32(object, VIVID_JSON_WELCOME_NEGOTIATED_VERSION,
                                       VIVID_DISPLAY_PROTOCOL_VERSION);
    app->handshake_complete = true;
    app->reconnect_delay_ms = VIVID_CLIENT_RECONNECT_INITIAL_MS;
    vivid_client_log("welcome negotiatedVersion=%u", app->negotiated_version);
}

static void
handle_output_accepted(VividClient* app, json_object* object)
{
    uint32_t consumer_id = json_u32(object, VIVID_JSON_OUTPUT_ACCEPTED_CONSUMER_OUTPUT_ID, 0);
    uint32_t output_id = json_u32(object, VIVID_JSON_OUTPUT_ACCEPTED_OUTPUT_ID, 0);
    VividClientOutput* output = find_output_by_consumer_id(app, consumer_id);
    if (!output || output_id == 0) {
        vivid_client_warn("invalid OUTPUT_ACCEPTED consumer=%u output=%u", consumer_id, output_id);
        return;
    }
    output->producer_output_id = output_id;
    if (output->update_pending)
        vivid_client_update_output(app, output);
    if (!json_bool_default(object, VIVID_JSON_OUTPUT_ACCEPTED_ACTIVE, true))
        app->ops.clear(output);
    vivid_client_log("output accepted consumer=%u output=%u name=%s",
                     consumer_id,
                     output_id,
                     output->name);
    if (app->ops.accepted)
        app->ops.accepted(output);
}

static void
handle_bind_buffers(VividClient* app, json_object* object, VividDisplayRecvState* state)
{
    uint32_t output_id = json_u32(object, VIVID_JSON_BIND_BUFFERS_OUTPUT_ID, 0);
    VividClientOutput* output = find_output_by_producer_id(app, output_id);
    if (!output) {
        vivid_client_warn("BIND_BUFFERS for unknown output=%u", output_id);
        close_recv_fds(state);
        return;
    }

    VividClientGeneration generation = { .drm_fd = -1 };
    generation.output_id = output_id;
    generation.id = json_u64(object, VIVID_JSON_BIND_BUFFERS_GENERATION, 0);
    generation.width = (int32_t)json_u32(object, VIVID_JSON_BIND_BUFFERS_WIDTH, 0);
    generation.height = (int32_t)json_u32(object, VIVID_JSON_BIND_BUFFERS_HEIGHT, 0);
    generation.fourcc = json_u32(object, VIVID_JSON_BIND_BUFFERS_FOURCC, 0);
    generation.modifier = json_u64(object, VIVID_JSON_BIND_BUFFERS_MODIFIER,
                                   VIVID_CLIENT_DRM_FORMAT_MOD_INVALID);
    generation.planes_per_buffer = json_u32(object, VIVID_JSON_BIND_BUFFERS_PLANES_PER_BUFFER, 0);
    const char* release_node = json_str(object, VIVID_JSON_BIND_BUFFERS_RENDER_NODE,
                                        json_str(object, VIVID_JSON_BIND_BUFFERS_PRODUCER_RENDER_NODE, ""));
    vivid_client_strlcpy(generation.presentation_path,
                         json_str(object, VIVID_JSON_BIND_BUFFERS_PRESENTATION_PATH, ""),
                         sizeof(generation.presentation_path));
    generation.premultiplied = json_bool_default(object, VIVID_JSON_BIND_BUFFERS_PREMULTIPLIED, true);

    json_object* buffers = NULL;
    json_object_object_get_ex(object, VIVID_JSON_BIND_BUFFERS_BUFFERS, &buffers);
    if (generation.output_id == 0 || generation.id == 0 || generation.width <= 0 ||
        generation.height <= 0 || generation.fourcc == 0 || !buffers ||
        json_object_array_length(buffers) == 0) {
        const char* message = "BIND_BUFFERS is missing output/generation/size/format/buffers";
        close_recv_fds(state);
        vivid_client_send_bind_failed(app, &generation, 1, message);
        return;
    }
    size_t n_buffers = json_object_array_length(buffers);
    if (n_buffers > VIVID_CLIENT_MAX_BUFFERS) {
        close_recv_fds(state);
        vivid_client_send_bind_failed(
            app, &generation, 1, "BIND_BUFFERS exceeds the consumer buffer limit");
        return;
    }
    const bool direct = strcmp(generation.presentation_path, VIVID_DISPLAY_PRESENTATION_DIRECT) == 0;
    if (!direct && strcmp(generation.presentation_path, VIVID_DISPLAY_PRESENTATION_SHADOW) != 0) {
        char message[160];
        snprintf(message,
                 sizeof(message),
                 "unsupported presentation path '%s'",
                 generation.presentation_path[0] ? generation.presentation_path : "(missing)");
        close_recv_fds(state);
        vivid_client_send_bind_failed(app, &generation, 1, message);
        return;
    }
    const char* mode = json_str(object, VIVID_JSON_BIND_BUFFERS_SYNC_MODE, "");
    if (vivid_frame_sync_bind(mode, release_node, &generation.drm_fd) < 0) {
        close_recv_fds(state);
        vivid_client_send_bind_failed(
            app, &generation, 1, "unsupported frame synchronization mode");
        return;
    }

    for (size_t i = 0; i < n_buffers; i++) {
        json_object* buffer_obj = json_object_array_get_idx(buffers, i);
        VividClientBoundBuffer* buffer = &generation.buffers[generation.n_buffers];
        memset(buffer, 0, sizeof(*buffer));
        buffer->egl_image = EGL_NO_IMAGE_KHR;
        buffer->index = json_u32(buffer_obj, VIVID_JSON_BIND_BUFFERS_BUFFER_INDEX, (uint32_t)i);
        buffer->size = json_u64(buffer_obj, VIVID_JSON_BIND_BUFFERS_BUFFER_SIZE, 0);
        json_object* planes = NULL;
        json_object_object_get_ex(buffer_obj, VIVID_JSON_BIND_BUFFERS_BUFFER_PLANES, &planes);
        if (!planes || json_object_array_length(planes) == 0) {
            close_recv_fds(state);
            close_generation_fds(&generation);
            vivid_client_send_bind_failed(app, &generation, 1,
                                          "BIND_BUFFERS buffer has no planes");
            return;
        }
        size_t n_planes = json_object_array_length(planes);
        if (n_planes > VIVID_DISPLAY_DMABUF_MAX_PLANES) {
            close_recv_fds(state);
            close_generation_fds(&generation);
            vivid_client_send_bind_failed(
                app, &generation, 1, "BIND_BUFFERS exceeds the display-v1 plane limit");
            return;
        }
        for (size_t p = 0; p < n_planes; p++) {
            json_object* plane_obj = json_object_array_get_idx(planes, p);
            uint32_t fd_index = json_u32(plane_obj, VIVID_JSON_BIND_BUFFERS_PLANE_FD_INDEX, 0);
            int fd = vivid_display_recv_state_steal_fd(state, fd_index);
            if (fd < 0) {
                close_recv_fds(state);
                close_generation_fds(&generation);
                vivid_client_send_bind_failed(app, &generation, 1,
                                              "BIND_BUFFERS references missing fd index");
                return;
            }
            buffer->planes[p].fd = fd;
            buffer->planes[p].stride = json_u32(plane_obj, VIVID_JSON_BIND_BUFFERS_PLANE_STRIDE, 0);
            buffer->planes[p].offset = json_u32(plane_obj, VIVID_JSON_BIND_BUFFERS_PLANE_OFFSET, 0);
            buffer->n_planes++;
        }
        if (generation.planes_per_buffer != 0 &&
            buffer->n_planes != generation.planes_per_buffer) {
            close_recv_fds(state);
            close_generation_fds(&generation);
            vivid_client_send_bind_failed(app, &generation, 1,
                                          "BIND_BUFFERS planes_per_buffer mismatch");
            return;
        }
        generation.n_buffers++;
    }
    close_recv_fds(state);

    /*
     * Keep the current generation alive until the replacement message owns a
     * complete, internally consistent set of DMA-BUF descriptors. This makes
     * BIND_BUFFERS transactional from the output's point of view: rejecting a
     * malformed replacement cannot blank an otherwise usable wallpaper.
     */
    vivid_client_output_retire_generation(output, "bind-replaced");
    output->generation = generation;
    if (direct && generation.drm_fd >= 0 && app->ops.bind_direct)
        app->ops.bind_direct(output);
    vivid_client_log(
        "bound output=%u generation=%llu size=%dx%d fourcc=0x%08x modifier=0x%016llx "
        "planes=%u buffers=%u presentation=%s release-node=%s",
        generation.output_id,
        (unsigned long long)generation.id,
        generation.width,
        generation.height,
        generation.fourcc,
        (unsigned long long)generation.modifier,
        generation.planes_per_buffer,
        generation.n_buffers,
        generation.presentation_path,
        release_node);
}

static uint32_t
config_transform(const char* name)
{
    static const char* const names[] = {
        "normal", "90", "180", "270", "flipped", "flipped-90", "flipped-180", "flipped-270",
    };
    for (uint32_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        if (strcmp(name, names[i]) == 0)
            return i;
    }
    return 0;
}

static VividClientRect
config_rect(json_object* object)
{
    return (VividClientRect) {
        .x = json_member_double(object, "x", 0.0),
        .y = json_member_double(object, "y", 0.0),
        .w = json_member_double(object, "width", 0.0),
        .h = json_member_double(object, "height", 0.0),
    };
}

static void
handle_set_config(VividClient* app, json_object* object)
{
    uint32_t output_id = json_u32(object, VIVID_JSON_SET_CONFIG_OUTPUT_ID, 0);
    uint64_t generation_id = json_u64(object, VIVID_JSON_SET_CONFIG_GENERATION, 0);
    VividClientOutput* output = find_output_by_producer_id(app, output_id);
    if (!output) {
        vivid_client_warn("SET_CONFIG for unknown output=%u", output_id);
        return;
    }
    /* Keep the last frame across pool replacement. Explicit deactivation
     * ends presentation even if UNBIND has already retired the generation. */
    if (!json_bool_default(object, VIVID_JSON_SET_CONFIG_ACTIVE, true)) {
        app->ops.clear(output);
        return;
    }

    VividClientGeneration* generation = &output->generation;
    if (!generation->id || (generation_id && generation_id != generation->id)) {
        vivid_client_warn("SET_CONFIG unknown generation=%llu output=%u",
                          (unsigned long long)generation_id,
                          output_id);
        return;
    }

    json_object* source = NULL;
    json_object* dest = NULL;
    json_object* clear = NULL;
    json_object_object_get_ex(object, VIVID_JSON_SET_CONFIG_SOURCE, &source);
    json_object_object_get_ex(object, VIVID_JSON_SET_CONFIG_DESTINATION, &dest);
    json_object_object_get_ex(object, VIVID_JSON_SET_CONFIG_CLEAR_COLOR, &clear);

    generation->layout = (VividClientLayout) {
        .source = config_rect(source),
        .dest = config_rect(dest),
        .transform = config_transform(json_str(object, VIVID_JSON_SET_CONFIG_TRANSFORM, "normal")),
        .clear_color = { 0.0f, 0.0f, 0.0f, 1.0f },
    };
    if (clear && json_object_array_length(clear) >= 4) {
        for (size_t i = 0; i < 4; i++)
            generation->layout.clear_color[i] =
                (float)json_object_get_double(json_object_array_get_idx(clear, i));
    }
    generation->has_config = true;
}

static void
handle_frame_ready(VividClient* app, const uint8_t* body, size_t body_len,
                   VividDisplayRecvState* state)
{
    if (body_len != VIVID_DISPLAY_FRAME_READY_BODY_BYTES) {
        vivid_client_warn("invalid FRAME_READY body length %zu", body_len);
        close_recv_fds(state);
        return;
    }
    int acquire_fd, release_fd;
    uint32_t output_id = 0;
    uint64_t generation_id = 0;
    uint32_t buffer_index = 0;
    uint64_t sequence = 0;
    uint64_t target_time = 0;
    uint32_t flags = 0;
    if (vivid_display_frame_ready_body_read(body, body_len, &output_id, &generation_id,
                                            &buffer_index, &sequence, &target_time, &flags) < 0 ||
        vivid_frame_sync_take(state, flags, &acquire_fd, &release_fd) < 0) {
        vivid_client_warn("FRAME_READY invalid synchronization descriptors");
        close_recv_fds(state);
        return;
    }

    VividClientOutput* output = find_output_by_producer_id(app, output_id);
    VividClientGeneration* generation =
        output && output->generation.id == generation_id ? &output->generation : NULL;
    VividClientBoundBuffer* buffer = find_buffer(generation, buffer_index);
    const bool reply = (flags & VIVID_DISPLAY_FRAME_RELEASE_SYNC_FILE) != 0;
    if (!generation || !buffer || reply != (generation->drm_fd < 0)) {
        if (reply || (generation && generation->drm_fd >= 0))
            vivid_client_signal_release(reply ? -1 : generation->drm_fd, release_fd,
                                        "unknown-or-retired-generation");
        vivid_client_close_fd(&acquire_fd);
        vivid_client_close_fd(&release_fd);
        return;
    }
    if (!generation->has_config) {
        vivid_client_warn("FRAME_READY rejected before SET_CONFIG output=%u generation=%llu",
                          output_id,
                          (unsigned long long)generation_id);
        vivid_client_signal_release(generation->drm_fd, release_fd, "pending-config");
        vivid_client_close_fd(&acquire_fd);
        vivid_client_close_fd(&release_fd);
        return;
    }

    vivid_client_output_discard_frame(output, "superseded");
    output->pending_acquire_fd = acquire_fd;
    output->pending_release_fd = release_fd;
    output->pending_buffer = buffer;
    app->ops.present(output);
}

static void
handle_unbind(VividClient* app, const uint8_t* body, size_t body_len)
{
    if (body_len != VIVID_DISPLAY_UNBIND_BODY_BYTES)
        return;
    uint32_t output_id = 0;
    uint64_t generation = 0;
    if (vivid_display_unbind_body_read(body, body_len, &output_id, &generation) < 0)
        return;
    VividClientOutput* output = find_output_by_producer_id(app, output_id);
    if (output && output->generation.id == generation)
        vivid_client_output_retire_generation(output, "unbind");
    vivid_client_send_unbind_done(app, output_id, generation);
}

static void
handle_incoming(VividClient* app, uint16_t opcode, const uint8_t* body, size_t body_len,
                VividDisplayRecvState* state)
{
    json_object* object = NULL;
    if (opcode == VIVID_DISPLAY_EVT_WELCOME || opcode == VIVID_DISPLAY_EVT_OUTPUT_ACCEPTED ||
        opcode == VIVID_DISPLAY_EVT_BIND_BUFFERS || opcode == VIVID_DISPLAY_EVT_SET_CONFIG ||
        opcode == VIVID_DISPLAY_EVT_ERROR) {
        char* text = malloc(body_len + 1);
        if (text) {
            memcpy(text, body, body_len);
            text[body_len] = '\0';
            object = json_tokener_parse(text);
            free(text);
        }
    }

    switch (opcode) {
    case VIVID_DISPLAY_EVT_WELCOME:
        handle_welcome(app, object);
        break;
    case VIVID_DISPLAY_EVT_OUTPUT_ACCEPTED:
        handle_output_accepted(app, object);
        break;
    case VIVID_DISPLAY_EVT_BIND_BUFFERS:
        handle_bind_buffers(app, object, state);
        break;
    case VIVID_DISPLAY_EVT_SET_CONFIG:
        handle_set_config(app, object);
        break;
    case VIVID_DISPLAY_EVT_FRAME_READY:
        handle_frame_ready(app, body, body_len, state);
        break;
    case VIVID_DISPLAY_EVT_UNBIND:
        handle_unbind(app, body, body_len);
        break;
    case VIVID_DISPLAY_EVT_ERROR: {
        uint32_t code = json_u32(object, VIVID_JSON_EVT_ERROR_CODE, 0);
        bool fatal = json_bool_default(object, VIVID_JSON_EVT_ERROR_FATAL, false);
        const char* message = json_str(object, VIVID_JSON_EVT_ERROR_MESSAGE, "");
        vivid_client_warn("producer error %u fatal=%s: %s",
                          code,
                          fatal ? "true" : "false",
                          message);
        if (fatal)
            vivid_client_disconnect(app, true);
        break;
    }
    default:
        close_recv_fds(state);
        break;
    }
    if (object)
        json_object_put(object);
}

void
vivid_client_disconnect(VividClient* app, bool schedule_reconnect)
{
    if (!app)
        return;
    if (app->producer_fd >= 0) {
        for (uint32_t i = 0; i < app->n_outputs; i++) {
            const VividClientGeneration* pool = &app->outputs[i]->generation;
            if (!pool->id)
                continue;
            const int rc = vivid_frame_sync_drain(app->producer_fd, &app->recv_state, pool->drm_fd);
            if (rc < 0)
                vivid_client_warn("failed to release queued frames: %s", strerror(-rc));
            break;
        }
        close(app->producer_fd);
        app->producer_fd = -1;
    }
    app->producer_connecting = false;
    app->caps_sent = false;
    app->handshake_complete = false;
    outbox_clear(app);
    vivid_display_recv_state_clear(&app->recv_state);
    for (uint32_t i = 0; i < app->n_outputs; i++) {
        VividClientOutput* output = app->outputs[i];
        output->registered = false;
        output->update_pending = false;
        output->producer_output_id = 0;
        vivid_client_output_retire_generation(output, "transport-close");
        if (app->ops.disconnected)
            app->ops.disconnected(output);
    }
    if (schedule_reconnect) {
        if (app->reconnect_delay_ms < VIVID_CLIENT_RECONNECT_INITIAL_MS)
            app->reconnect_delay_ms = VIVID_CLIENT_RECONNECT_INITIAL_MS;
        app->next_reconnect_usec =
            vivid_client_monotonic_usec() + (uint64_t)app->reconnect_delay_ms * 1000ull;
        if (app->reconnect_delay_ms < VIVID_CLIENT_RECONNECT_MAX_MS)
            app->reconnect_delay_ms *= 2;
    }
}

void
vivid_client_restart_for_topology(VividClient* app, const char* reason)
{
    if (!app || app->producer_fd < 0)
        return;

    /*
     * display-v1 has no consumer-side UNREGISTER_OUTPUT request. Reconnecting
     * is therefore the only authoritative way to replace the producer's
     * output set after a hotplug or a closed native surface.
     * Reconnect immediately: transport backoff is reserved for connection
     * failures, not for a topology change initiated by this consumer.
     */
    vivid_client_log("restarting producer transport for output topology change: %s",
                     reason ? reason : "unspecified");
    vivid_client_disconnect(app, false);
    app->reconnect_delay_ms = VIVID_CLIENT_RECONNECT_INITIAL_MS;
    app->next_reconnect_usec = vivid_client_monotonic_usec();
}

bool
vivid_client_connect(VividClient* app)
{
    if (app->producer_fd >= 0)
        return true;

    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (fd < 0) {
        vivid_client_warn("socket() failed: %s", strerror(errno));
        app->next_reconnect_usec =
            vivid_client_monotonic_usec() + (uint64_t)app->reconnect_delay_ms * 1000ull;
        return false;
    }

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    vivid_client_strlcpy(addr.sun_path, app->socket_path, sizeof(addr.sun_path));
    int rc = connect(fd, (struct sockaddr*)&addr, sizeof(addr));
    int err = errno;
    if (rc != 0 && err != EINPROGRESS) {
        close(fd);
        if (err != ENOENT && err != ECONNREFUSED)
            vivid_client_warn("connect(%s) failed: %s", app->socket_path, strerror(err));
        app->next_reconnect_usec =
            vivid_client_monotonic_usec() + (uint64_t)app->reconnect_delay_ms * 1000ull;
        return false;
    }

    app->producer_fd = fd;
    app->producer_connecting = (rc != 0);
    if (!app->producer_connecting) {
        vivid_display_recv_state_init(&app->recv_state);
        if (!send_hello_and_caps(app)) {
            vivid_client_disconnect(app, app->running);
            return false;
        }
        vivid_client_register_outputs(app);
        vivid_client_log("connected to %s", app->socket_path);
    }
    return true;
}

static void
vivid_client_on_writable(VividClient* app)
{
    if (!app || app->producer_fd < 0)
        return;
    if (app->producer_connecting) {
        vivid_client_on_readable(app);
        return;
    }
    flush_outbox(app);
}

static void
vivid_client_on_readable(VividClient* app)
{
    if (app->producer_fd < 0)
        return;
    if (app->producer_connecting) {
        int error = 0;
        socklen_t len = sizeof(error);
        if (getsockopt(app->producer_fd, SOL_SOCKET, SO_ERROR, &error, &len) < 0)
            error = errno;
        if (error != 0) {
            vivid_client_disconnect(app, true);
            return;
        }
        app->producer_connecting = false;
        vivid_display_recv_state_init(&app->recv_state);
        if (!send_hello_and_caps(app)) {
            vivid_client_disconnect(app, app->running);
            return;
        }
        vivid_client_register_outputs(app);
        vivid_client_log("connected to %s", app->socket_path);
        return;
    }

    /* Leave time for native window events even if another frame arrived
     * while the previous one was being drawn. */
    for (int i = 0; i < 64 && app->producer_fd >= 0; ++i) {
        int result = vivid_display_recv_frame_nonblocking(app->producer_fd, &app->recv_state);
        if (result == VIVID_DISPLAY_CODEC_FRAME_NEED_IO)
            return;
        if (result != VIVID_DISPLAY_CODEC_FRAME_DONE) {
            vivid_client_warn("producer read failed: %s", strerror(-result));
            vivid_client_disconnect(app, true);
            return;
        }
        handle_incoming(app, app->recv_state.opcode, app->recv_state.body,
                        app->recv_state.body_len, &app->recv_state);
        vivid_display_recv_state_clear(&app->recv_state);
    }
}

bool
vivid_client_output_draw(VividClientOutput* output)
{
    if (!output->pending_buffer || output->egl_surface == EGL_NO_SURFACE)
        return false;
    if (!vivid_client_egl_make_current(&output->app->egl, output->egl_surface)) {
        /* No draw has referenced the source. Return its slot now and
         * remove the acquire FD from poll, since a signaled fence stays
         * readable. A later frame will retry with the current surface. */
        vivid_client_output_discard_frame(output, "make-current-failed");
        return false;
    }

    VividClientGeneration* generation = &output->generation;
    VividClientBoundBuffer* buffer = output->pending_buffer;
    char context[128];
    snprintf(context,
             sizeof(context),
             "output=%u generation=%llu buffer=%u",
             generation->output_id,
             (unsigned long long)generation->id,
             buffer->index);
    bool acquired = output->pending_acquire_fd < 0;
    if (!acquired && output->app->egl.native_fence_import) {
        acquired = vivid_client_egl_wait_acquire(&output->app->egl,
                                                 &output->pending_acquire_fd, context);
    } else if (!acquired) {
        const int status = vivid_sync_file_wait(output->pending_acquire_fd, 0);
        if (status == -ETIMEDOUT)
            return false; /* The main poll set watches this pending frame. */
        acquired = status == 0;
    }
    if (!acquired) {
        vivid_client_output_discard_frame(output, "acquire-wait-failed");
        return false;
    }
    vivid_client_close_fd(&output->pending_acquire_fd);

    if (!buffer->import_attempted) {
        buffer->import_attempted = true;
        const VividEglDmaBuf import = {
            .fourcc = generation->fourcc,
            .modifier = generation->modifier,
            .width = generation->width,
            .height = generation->height,
            .n_planes = buffer->n_planes,
            .planes = buffer->planes,
        };
        VividClientEgl* egl = &output->app->egl;
        buffer->egl_image = vivid_egl_import_dmabuf(egl->display, egl->create_image, &import);
        char error[256];
        if (buffer->egl_image == EGL_NO_IMAGE_KHR) {
            snprintf(error, sizeof(error), "eglCreateImageKHR failed with EGL error 0x%x",
                     eglGetError());
            vivid_client_send_bind_failed(output->app, generation, 1, error);
            vivid_client_output_retire_generation(output, "import-failed");
            return false;
        }
        /* EGL retains the dma-buf; protocol fds can close. */
        for (uint32_t p = 0; p < buffer->n_planes; p++)
            vivid_client_close_fd(&buffer->planes[p].fd);
        buffer->gl_texture =
            vivid_client_egl_create_texture(egl, buffer->egl_image,
                                            &generation->texture_target, error, sizeof(error));
        if (!buffer->gl_texture) {
            vivid_client_send_bind_failed(output->app, generation, 1, error);
            vivid_client_output_retire_generation(output, "texture-failed");
            return false;
        }
    }

    int32_t surface_w = 0, surface_h = 0;
    vivid_client_output_buffer_size(output, &surface_w, &surface_h);
    bool drawn = vivid_client_egl_draw_frame(&output->app->egl,
                                             buffer->gl_texture,
                                             generation->texture_target,
                                             surface_w,
                                             surface_h,
                                             generation->width,
                                             generation->height,
                                             &generation->layout);
    if (!drawn) {
        vivid_client_send_bind_failed(output->app, generation, 2,
                                      "EGL shadow-copy draw failed");
        vivid_client_output_discard_frame(output, "draw-failed");
        return false;
    }

    /* The source is reusable when GLES finishes reading it. Forward a
     * native draw fence through the negotiated release transport when
     * possible. Otherwise finish the commands locally. The compositor's
     * frame callback only controls presentation, never source ownership. */
    int draw_fence_fd = vivid_client_egl_export_draw_fence(&output->app->egl, context);
    bool released = false;
    if (draw_fence_fd >= 0) {
        released = vivid_client_finish_release(generation->drm_fd,
                                               output->pending_release_fd,
                                               draw_fence_fd,
                                               "shadow-copy-fence");
        vivid_client_close_fd(&draw_fence_fd);
    }
    if (!released) {
        vivid_client_egl_wait_draw_idle(&output->app->egl);
        vivid_client_signal_release(generation->drm_fd, output->pending_release_fd,
                                    "shadow-copy-complete");
    }
    vivid_client_close_fd(&output->pending_release_fd);
    output->pending_buffer = NULL;
    return true;
}

int
vivid_client_prepare_poll(VividClient* app, VividClientPoll* set, int display_fd, int timeout_ms)
{
    set->fds[0] = (struct pollfd){ .fd = display_fd, .events = POLLIN };
    set->fds[1] = (struct pollfd){ .fd = app->producer_fd, .events = POLLIN };
    if (app->outbox_off < app->outbox_len || app->producer_connecting)
        set->fds[1].events |= POLLOUT;
    set->count = 2;

    /* A sync_file can be polled when EGL cannot import native fences.
     * Keep processing the display, other outputs and UNBIND while waiting. */
    if (!app->egl.native_fence_import) {
        for (uint32_t i = 0; i < app->n_outputs; ++i) {
            VividClientOutput* output = app->outputs[i];
            if (!output->destroyed && output->pending_buffer &&
                output->egl_surface != EGL_NO_SURFACE && output->pending_acquire_fd >= 0) {
                set->waiting[set->count - 2] = output;
                set->fds[set->count++] = (struct pollfd) {
                    .fd = output->pending_acquire_fd, .events = POLLIN,
                };
            }
        }
    }

    if (app->producer_fd < 0) {
        uint64_t now = vivid_client_monotonic_usec();
        int reconnect_ms = now < app->next_reconnect_usec
            ? (int)((app->next_reconnect_usec - now + 999) / 1000) : 0;
        if (timeout_ms < 0 || reconnect_ms < timeout_ms)
            timeout_ms = reconnect_ms;
    }
    return timeout_ms;
}

void
vivid_client_dispatch(VividClient* app, VividClientPoll* set)
{
    for (nfds_t i = 2; i < set->count; ++i) {
        VividClientOutput* output = set->waiting[i - 2];
        if (set->fds[i].revents && !output->destroyed &&
            output->pending_acquire_fd == set->fds[i].fd)
            app->ops.present(output);
    }

    const struct pollfd* socket = &set->fds[1];
    if (app->producer_fd >= 0 && app->producer_fd == socket->fd) {
        if (socket->revents & (POLLIN | POLLERR | POLLHUP))
            vivid_client_on_readable(app);
        if (app->producer_fd >= 0 && (socket->revents & POLLOUT))
            vivid_client_on_writable(app);
    }
    if (app->running && app->producer_fd < 0 &&
        vivid_client_monotonic_usec() >= app->next_reconnect_usec)
        vivid_client_connect(app);
}

bool
vivid_client_send_window_state(VividClient* app, const uint32_t* flags)
{
    if (!app->handshake_complete)
        return false;
    json_object* state = json_object_new_object();
    json_object* displays = json_object_new_object();
    json_object_object_add(state, VIVID_JSON_WINDOW_STATE_SCHEMA,
                           json_object_new_string(VIVID_DISPLAY_WINDOW_STATE_SCHEMA_V2));
    json_object_object_add(state, VIVID_JSON_WINDOW_STATE_SOURCE,
                           json_object_new_string(VIVID_CLIENT_NAME));
    for (uint32_t i = 0; i < app->n_outputs; ++i) {
        const VividClientOutput* output = app->outputs[i];
        if (!output->registered || !output->name[0])
            continue;
        json_object* facts = json_object_new_object();
        json_object_object_add(facts, VIVID_JSON_WINDOW_STATE_FLAGS, json_object_new_int64(flags[i]));
        json_object_object_add(displays, output->name, facts);
    }
    json_object_object_add(state, VIVID_JSON_WINDOW_STATE_DISPLAYS, displays);
    json_object_object_add(state, VIVID_JSON_WINDOW_STATE_SESSION, json_object_new_object());
    const bool sent = send_json(app, VIVID_DISPLAY_REQ_WINDOW_STATE, state);
    json_object_put(state);
    return sent;
}
