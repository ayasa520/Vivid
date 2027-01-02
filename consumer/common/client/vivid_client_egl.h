#ifndef VIVID_CLIENT_EGL_H
#define VIVID_CLIENT_EGL_H

#include "vivid_display_protocol_ids.h"
#include "vivid_egl_dmabuf.h"
#include "vivid_client_drm.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
#include <stdbool.h>
#include <stdint.h>

struct json_object;
struct VividClient;

typedef struct {
    double x, y, w, h;
} VividClientRect;

typedef struct {
    VividClientRect source;
    VividClientRect dest;
    uint32_t transform;
    float clear_color[4];
    bool overlay;
} VividClientLayout;

typedef struct {
    EGLDisplay display;
    const char* backend;
    EGLConfig config;
    EGLContext context;
    PFNEGLCREATEPLATFORMWINDOWSURFACEEXTPROC create_window_surface;
    PFNEGLCREATEIMAGEKHRPROC create_image;
    PFNEGLDESTROYIMAGEKHRPROC destroy_image;
    PFNEGLQUERYDMABUFFORMATSEXTPROC query_dmabuf_formats;
    PFNEGLQUERYDMABUFMODIFIERSEXTPROC query_dmabuf_modifiers;
    PFNEGLCREATESYNCKHRPROC create_sync;
    PFNEGLWAITSYNCKHRPROC wait_sync;
    PFNEGLDESTROYSYNCKHRPROC destroy_sync;
    PFNEGLDUPNATIVEFENCEFDANDROIDPROC dup_native_fence_fd;
    /* EGL_ANDROID_native_fence_sync is exposed by the display, so a fence
     * inserted after the shadow draw can be exported as a sync_file. */
    bool native_fence_import;
    bool native_fence_export;
    bool native_fence_export_logged;
    PFNGLEGLIMAGETARGETTEXTURE2DOESPROC image_target_texture;
    GLuint program;
    GLuint external_program;
    bool ready;
    VividClientGpuIdentity identity;
} VividClientEgl;

bool vivid_client_egl_init(VividClientEgl* egl, EGLenum platform, void* display, const EGLint* attrs);
void vivid_client_egl_finish(VividClientEgl* egl);
EGLSurface vivid_client_egl_create_window_surface(VividClientEgl* egl,
                                                  void* window, EGLNativeWindowType native_window);
bool vivid_client_egl_make_current(VividClientEgl* egl, EGLSurface surface);
void vivid_client_egl_disable_compositor_swap_throttle(VividClientEgl* egl,
                                                       EGLSurface surface);
struct json_object* vivid_client_egl_build_dmabuf_caps(struct VividClient* client);
bool vivid_client_egl_wait_acquire(VividClientEgl* egl, int* sync_fd, const char* context);
GLuint vivid_client_egl_create_texture(VividClientEgl* egl,
                                       EGLImageKHR image,
                                       GLenum* texture_target,
                                       char* error,
                                       size_t error_size);
void vivid_client_egl_destroy_image(VividClientEgl* egl, EGLImageKHR* image);
/*
 * Records the draw of the producer texture into the current surface. The GL
 * commands are only queued; call vivid_client_egl_export_draw_fence() to
 * obtain a fence for their completion, or vivid_client_egl_wait_draw_idle()
 * to block until they have executed.
 */
bool vivid_client_egl_draw_frame(VividClientEgl* egl,
                                 GLuint texture,
                                 GLenum texture_target,
                                 int surface_w,
                                 int surface_h,
                                 int buffer_w,
                                 int buffer_h,
                                 const VividClientLayout* layout);
/*
 * Inserts a fence after everything queued on the current context and exports
 * it as a sync_file. Returns the fd (caller closes it) or -1 when native fence
 * export is unavailable or failed.
 */
int vivid_client_egl_export_draw_fence(VividClientEgl* egl, const char* context);
/* CPU wait until every queued GL command on the current context has executed. */
void vivid_client_egl_wait_draw_idle(VividClientEgl* egl);

#endif
