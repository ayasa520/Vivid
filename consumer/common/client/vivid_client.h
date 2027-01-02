#pragma once

#include "vivid_client_egl.h"
#include "vivid_display_protocol.h"

#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>

#define VIVID_CLIENT_MAX_OUTPUTS 16
#define VIVID_CLIENT_MAX_BUFFERS 8

typedef struct {
    uint32_t index;
    uint64_t size;
    uint32_t n_planes;
    VividDmaBufPlaneInfo planes[VIVID_DISPLAY_DMABUF_MAX_PLANES];
    EGLImageKHR egl_image;
    GLuint gl_texture;
    bool import_attempted;
} VividClientBoundBuffer;

typedef struct {
    uint64_t id;
    uint32_t output_id;
    int32_t width;
    int32_t height;
    uint32_t fourcc;
    uint64_t modifier;
    uint32_t planes_per_buffer;
    int drm_fd;
    char presentation_path[64];
    bool premultiplied;
    bool has_config;
    VividClientLayout layout;
    GLenum texture_target;
    uint32_t n_buffers;
    VividClientBoundBuffer buffers[VIVID_CLIENT_MAX_BUFFERS];
} VividClientGeneration;

typedef struct VividClient VividClient;
struct gbm_device;

/* Each backend embeds this as the first member of its own output. Slots
 * stay at stable addresses while the native display dispatches events. */
typedef struct {
    VividClient* app;
    EGLSurface egl_surface;
    int32_t x, y;
    int32_t logical_w, logical_h;
    int32_t configured_w, configured_h;
    int32_t mode_w, mode_h;
    int32_t refresh_mhz;
    int32_t scale_int;
    uint32_t fractional_120;
    char name[64];
    char description[256];
    bool configured;
    bool registered;
    bool update_pending;
    bool destroyed;
    uint32_t consumer_output_id;
    uint32_t monitor_index;
    uint32_t producer_output_id;

    /* Return the pending slot before BIND_BUFFERS replaces its pool. */
    VividClientGeneration generation;
    VividClientBoundBuffer* pending_buffer;
    int pending_acquire_fd;
    int pending_release_fd;
} VividClientOutput;

typedef struct {
    /* A backend can opt into direct presentation per format. The native
     * pool borrows the generation's descriptors until retire_direct. */
    bool (*supports_direct)(VividClient* client, struct gbm_device* gbm,
                            uint32_t fourcc, uint64_t modifier, int planes);
    void (*bind_direct)(VividClientOutput* output);
    void (*retire_direct)(VividClientOutput* output);
    void (*present)(VividClientOutput* output);
    void (*clear)(VividClientOutput* output);
    void (*accepted)(VividClientOutput* output);
    void (*disconnected)(VividClientOutput* output);
} VividClientOps;

struct VividClient {
    VividClientOps ops;
    VividClientEgl egl;
    VividClientOutput* outputs[VIVID_CLIENT_MAX_OUTPUTS];
    uint32_t n_outputs;
    volatile sig_atomic_t running;
    char socket_path[512];
    int producer_fd;
    bool producer_connecting;
    VividDisplayRecvState recv_state;
    uint32_t reconnect_delay_ms;
    uint64_t next_reconnect_usec;
    uint32_t negotiated_version;
    bool caps_sent;
    bool handshake_complete;
    uint8_t* outbox;
    size_t outbox_len;
    size_t outbox_off;
};

typedef struct {
    /* Slot zero belongs to the native display, slot one to the socket.
     * Any remaining descriptors are per-output acquire fences. */
    struct pollfd fds[2 + VIVID_CLIENT_MAX_OUTPUTS];
    VividClientOutput* waiting[VIVID_CLIENT_MAX_OUTPUTS];
    nfds_t count;
} VividClientPoll;

void vivid_client_init(VividClient* app, VividClientOps ops);
void vivid_client_output_init(VividClient* app, VividClientOutput* output, uint32_t slot);
int vivid_client_prepare_poll(VividClient* app, VividClientPoll* set, int display_fd, int timeout_ms);
void vivid_client_dispatch(VividClient* app, VividClientPoll* set);
bool vivid_client_output_draw(VividClientOutput* output);
void vivid_client_output_discard_frame(VividClientOutput* output, const char* reason);
void vivid_client_output_retire_generation(VividClientOutput* output, const char* reason);

bool vivid_client_connect(VividClient* app);
void vivid_client_disconnect(VividClient* app, bool schedule_reconnect);
void vivid_client_restart_for_topology(VividClient* app, const char* reason);
bool vivid_client_send_window_state(VividClient* app, const uint32_t* flags);
void vivid_client_register_outputs(VividClient* app);
void vivid_client_update_output(VividClient* app, VividClientOutput* output);
void vivid_client_send_pointer_motion(VividClientOutput* output,
                                      double x,
                                      double y,
                                      uint64_t time_usec);
void vivid_client_send_pointer_button(VividClientOutput* output,
                                      double x,
                                      double y,
                                      uint32_t button,
                                      uint32_t state,
                                      uint64_t time_usec);
void vivid_client_send_pointer_axis(VividClientOutput* output,
                                    double x,
                                    double y,
                                    double delta_x,
                                    double delta_y,
                                    uint32_t source,
                                    uint64_t time_usec);

double vivid_client_output_scale(const VividClientOutput* output);
void vivid_client_output_buffer_size(const VividClientOutput* output, int32_t* w, int32_t* h);
