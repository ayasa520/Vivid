#define _GNU_SOURCE

#include "vivid_client.h"

#include "vivid_gbm.h"
#include "vivid_display_protocol_json.h"
#include "vivid_drm_sync.h"
#include "vivid_drm_fourcc.h"
#include "vivid_client_log.h"
#include "vivid_client_util.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
#include <json-c/json.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#ifndef EGL_SYNC_NATIVE_FENCE_ANDROID
#define EGL_SYNC_NATIVE_FENCE_ANDROID 0x3144
#endif
#ifndef EGL_SYNC_NATIVE_FENCE_FD_ANDROID
#define EGL_SYNC_NATIVE_FENCE_FD_ANDROID 0x3145
#endif
#ifndef EGL_NO_NATIVE_FENCE_FD_ANDROID
#define EGL_NO_NATIVE_FENCE_FD_ANDROID -1
#endif

static const char* k_vert_src =
    "attribute vec2 a_pos;\n"
    "attribute vec2 a_uv;\n"
    "varying vec2 v_uv;\n"
    "void main() {\n"
    "  v_uv = a_uv;\n"
    "  gl_Position = vec4(a_pos, 0.0, 1.0);\n"
    "}\n";

static const char* k_frag_src =
    "precision mediump float;\n"
    "varying vec2 v_uv;\n"
    "uniform VIVID_SAMPLER u_tex;\n"
    "void main() {\n"
    "  gl_FragColor = texture2D(u_tex, v_uv);\n"
    "}\n";

static bool
has_ext(const char* haystack, const char* needle)
{
    if (!haystack || !needle)
        return false;
    size_t nlen = strlen(needle);
    const char* p = haystack;
    while (*p) {
        while (*p == ' ')
            p++;
        if (strncmp(p, needle, nlen) == 0 && (p[nlen] == '\0' || p[nlen] == ' '))
            return true;
        while (*p && *p != ' ')
            p++;
    }
    return false;
}

static GLuint
compile_shader(GLenum type, const char* prefix, const char* src)
{
    GLuint shader = glCreateShader(type);
    const char* sources[] = { prefix, src };
    glShaderSource(shader, 2, sources, NULL);
    glCompileShader(shader);
    GLint ok = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[512];
        glGetShaderInfoLog(shader, sizeof(log), NULL, log);
        vivid_client_error("shader compile failed: %s", log);
        glDeleteShader(shader);
        return 0;
    }
    return shader;
}

static GLuint
link_program(GLenum target)
{
    const char* prefix = target == GL_TEXTURE_EXTERNAL_OES
                             ? "#extension GL_OES_EGL_image_external : require\n#define VIVID_SAMPLER samplerExternalOES\n"
                             : "#define VIVID_SAMPLER sampler2D\n";
    GLuint vs = compile_shader(GL_VERTEX_SHADER, "", k_vert_src);
    GLuint fs = compile_shader(GL_FRAGMENT_SHADER, prefix, k_frag_src);
    if (!vs || !fs) {
        if (vs)
            glDeleteShader(vs);
        if (fs)
            glDeleteShader(fs);
        return 0;
    }
    GLuint program = glCreateProgram();
    glAttachShader(program, vs);
    glAttachShader(program, fs);
    glBindAttribLocation(program, 0, "a_pos");
    glBindAttribLocation(program, 1, "a_uv");
    glLinkProgram(program);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint ok = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[512];
        glGetProgramInfoLog(program, sizeof(log), NULL, log);
        vivid_client_error("program link failed: %s", log);
        glDeleteProgram(program);
        return 0;
    }
    glUseProgram(program);
    glUniform1i(glGetUniformLocation(program, "u_tex"), 0);
    glUseProgram(0);
    return program;
}

#ifdef EGL_EXT_device_persistent_id
static void
query_device_uuid(PFNEGLQUERYDEVICEBINARYEXTPROC query, EGLDeviceEXT device,
                  EGLint name, char out[33])
{
    uint8_t bytes[16];
    EGLint size = 0;
    if (!query(device, name, sizeof(bytes), bytes, &size) || size != sizeof(bytes))
        return;

    static const char hex[] = "0123456789abcdef";
    for (size_t i = 0; i < sizeof(bytes); i++) {
        out[i * 2] = hex[bytes[i] >> 4];
        out[i * 2 + 1] = hex[bytes[i] & 0xf];
    }
    out[32] = '\0';
}
#endif

static void
fill_gpu_identity(VividClientEgl* egl)
{
    memset(&egl->identity, 0, sizeof(egl->identity));
    PFNEGLQUERYDISPLAYATTRIBEXTPROC query_display =
        (PFNEGLQUERYDISPLAYATTRIBEXTPROC)eglGetProcAddress("eglQueryDisplayAttribEXT");
    PFNEGLQUERYDEVICESTRINGEXTPROC query_device =
        (PFNEGLQUERYDEVICESTRINGEXTPROC)eglGetProcAddress("eglQueryDeviceStringEXT");
    if (query_display && query_device) {
        EGLAttrib device_attr = 0;
        if (query_display(egl->display, EGL_DEVICE_EXT, &device_attr) && device_attr != 0) {
            EGLDeviceEXT device = (EGLDeviceEXT)device_attr;
#ifdef EGL_EXT_device_persistent_id
            /* EGL identifies the importer directly. Without persistent IDs
             * the producer matches the DRM device numbers instead. */
            if (has_ext(query_device(device, EGL_EXTENSIONS), "EGL_EXT_device_persistent_id")) {
                PFNEGLQUERYDEVICEBINARYEXTPROC query =
                    (PFNEGLQUERYDEVICEBINARYEXTPROC)eglGetProcAddress("eglQueryDeviceBinaryEXT");
                if (query) {
                    query_device_uuid(query, device, EGL_DEVICE_UUID_EXT, egl->identity.device_uuid);
                    query_device_uuid(query, device, EGL_DRIVER_UUID_EXT, egl->identity.driver_uuid);
                }
            }
#endif
#ifdef EGL_DRM_RENDER_NODE_FILE_EXT
            const char* render = query_device(device, EGL_DRM_RENDER_NODE_FILE_EXT);
            if (render)
                vivid_client_strlcpy(egl->identity.render_node,
                                     render,
                                     sizeof(egl->identity.render_node));
#endif
#ifdef EGL_DRM_DEVICE_FILE_EXT
            if (!egl->identity.render_node[0]) {
                const char* drm = query_device(device, EGL_DRM_DEVICE_FILE_EXT);
                if (drm)
                    vivid_client_strlcpy(egl->identity.render_node,
                                         drm,
                                         sizeof(egl->identity.render_node));
            }
#endif
        } else {
            vivid_client_append_diag(&egl->identity,
                                     " eglQueryDisplayAttribEXT(EGL_DEVICE_EXT) failed;");
        }
    } else {
        vivid_client_append_diag(&egl->identity, " EGL device query functions unavailable;");
    }

    vivid_client_gpu_identity_from_render_node(&egl->identity);

    if (!egl->identity.vendor[0]) {
        const char* vendor = (const char*)glGetString(GL_VENDOR);
        const char* renderer = (const char*)glGetString(GL_RENDERER);
        const char* text = vendor ? vendor : renderer;
        if (text) {
            if (strcasestr(text, "nvidia"))
                vivid_client_strlcpy(egl->identity.vendor, "nvidia", sizeof(egl->identity.vendor));
            else if (strcasestr(text, "intel"))
                vivid_client_strlcpy(egl->identity.vendor, "intel", sizeof(egl->identity.vendor));
            else if (strcasestr(text, "amd") || strcasestr(text, "radeon") ||
                     strcasestr(text, "ati"))
                vivid_client_strlcpy(egl->identity.vendor, "amd", sizeof(egl->identity.vendor));
        }
    }
}

static void
init_gl_resources(VividClientEgl* egl)
{
    egl->program = link_program(GL_TEXTURE_2D);
    // Probe GLES while the context is current. A monitor can disappear and
    // detach its surface before the next producer handshake.
    if (has_ext((const char*)glGetString(GL_EXTENSIONS), "GL_OES_EGL_image")) {
        egl->image_target_texture =
            (PFNGLEGLIMAGETARGETTEXTURE2DOESPROC)eglGetProcAddress("glEGLImageTargetTexture2DOES");
    }
    fill_gpu_identity(egl);
}

bool
vivid_client_egl_init(VividClientEgl* egl, EGLenum platform, void* display, const EGLint* attrs)
{
    memset(egl, 0, sizeof(*egl));
    const bool x11 = platform == EGL_PLATFORM_X11_EXT;
    egl->backend = x11 ? "x11-egl-gles" : "wayland-egl-gles";
    egl->display = EGL_NO_DISPLAY;
    egl->context = EGL_NO_CONTEXT;
    egl->create_window_surface =
        (PFNEGLCREATEPLATFORMWINDOWSURFACEEXTPROC)eglGetProcAddress(
            "eglCreatePlatformWindowSurfaceEXT");
    egl->create_image = (PFNEGLCREATEIMAGEKHRPROC)eglGetProcAddress("eglCreateImageKHR");
    egl->destroy_image = (PFNEGLDESTROYIMAGEKHRPROC)eglGetProcAddress("eglDestroyImageKHR");
    egl->query_dmabuf_formats =
        (PFNEGLQUERYDMABUFFORMATSEXTPROC)eglGetProcAddress("eglQueryDmaBufFormatsEXT");
    egl->query_dmabuf_modifiers =
        (PFNEGLQUERYDMABUFMODIFIERSEXTPROC)eglGetProcAddress("eglQueryDmaBufModifiersEXT");
    egl->create_sync = (PFNEGLCREATESYNCKHRPROC)eglGetProcAddress("eglCreateSyncKHR");
    egl->wait_sync = (PFNEGLWAITSYNCKHRPROC)eglGetProcAddress("eglWaitSyncKHR");
    egl->destroy_sync = (PFNEGLDESTROYSYNCKHRPROC)eglGetProcAddress("eglDestroySyncKHR");
    egl->dup_native_fence_fd =
        (PFNEGLDUPNATIVEFENCEFDANDROIDPROC)eglGetProcAddress("eglDupNativeFenceFDANDROID");

    if (!display) {
        vivid_client_error("missing native display for EGL");
        return false;
    }

    PFNEGLGETPLATFORMDISPLAYEXTPROC get_platform =
        (PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");
    if (get_platform)
        egl->display = get_platform(platform, display, attrs);
    else
        egl->display = eglGetDisplay((EGLNativeDisplayType)display);

    if (egl->display == EGL_NO_DISPLAY) {
        vivid_client_error("eglGetDisplay failed");
        return false;
    }

    EGLint major = 0, minor = 0;
    if (!eglInitialize(egl->display, &major, &minor)) {
        vivid_client_error("eglInitialize failed");
        return false;
    }
    if (!eglBindAPI(EGL_OPENGL_ES_API)) {
        vivid_client_error("eglBindAPI(OpenGL ES) failed");
        return false;
    }

    const char* display_extensions = eglQueryString(egl->display, EGL_EXTENSIONS);
    egl->native_fence_import = egl->create_sync && egl->wait_sync && egl->destroy_sync &&
                               has_ext(display_extensions, "EGL_ANDROID_native_fence_sync") &&
                               has_ext(display_extensions, "EGL_KHR_wait_sync");
    egl->native_fence_export = egl->create_sync && egl->destroy_sync &&
                               egl->dup_native_fence_fd && has_ext(display_extensions, "EGL_ANDROID_native_fence_sync");

    const EGLint config_attrs[] = {
        EGL_SURFACE_TYPE, EGL_WINDOW_BIT,
        EGL_RED_SIZE, 8,
        EGL_GREEN_SIZE, 8,
        EGL_BLUE_SIZE, 8,
        EGL_ALPHA_SIZE, x11 ? 0 : 8,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
        EGL_NONE,
    };
    EGLint n_configs = 0;
    if (!eglChooseConfig(egl->display, config_attrs, &egl->config, 1, &n_configs) ||
        n_configs < 1) {
        vivid_client_error("eglChooseConfig failed");
        return false;
    }

    const EGLint context_attrs[] = {
        EGL_CONTEXT_CLIENT_VERSION, 2,
        EGL_NONE,
    };
    egl->context = eglCreateContext(egl->display, egl->config, EGL_NO_CONTEXT, context_attrs);
    if (egl->context == EGL_NO_CONTEXT) {
        vivid_client_error("eglCreateContext failed egl=0x%x", eglGetError());
        return false;
    }

    /* Surfaceless current context is enough to compile shaders and probe caps. */
    if (!eglMakeCurrent(egl->display, EGL_NO_SURFACE, EGL_NO_SURFACE, egl->context)) {
        vivid_client_warn("surfaceless eglMakeCurrent failed egl=0x%x; caps probe will retry after the first window surface",
                          eglGetError());
    } else {
        init_gl_resources(egl);
    }

    egl->ready = true;
    vivid_client_log("EGL ready version=%d.%d render-node=%s vendor=%s",
                     major,
                     minor,
                     egl->identity.render_node[0] ? egl->identity.render_node : "(unknown)",
                     egl->identity.vendor[0] ? egl->identity.vendor : "(unknown)");
    return true;
}

void
vivid_client_egl_finish(VividClientEgl* egl)
{
    if (!egl)
        return;
    if (egl->program) {
        if (egl->display != EGL_NO_DISPLAY && egl->context != EGL_NO_CONTEXT)
            eglMakeCurrent(egl->display, EGL_NO_SURFACE, EGL_NO_SURFACE, egl->context);
        glDeleteProgram(egl->program);
        glDeleteProgram(egl->external_program);
        egl->external_program = 0;
        egl->program = 0;
    }
    if (egl->display != EGL_NO_DISPLAY) {
        eglMakeCurrent(egl->display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        if (egl->context != EGL_NO_CONTEXT)
            eglDestroyContext(egl->display, egl->context);
        eglTerminate(egl->display);
    }
    memset(egl, 0, sizeof(*egl));
}

EGLSurface
vivid_client_egl_create_window_surface(VividClientEgl* egl, void* window, EGLNativeWindowType native_window)
{
    if (!egl || !window || egl->display == EGL_NO_DISPLAY)
        return EGL_NO_SURFACE;
    if (egl->create_window_surface)
        return egl->create_window_surface(egl->display, egl->config, window, NULL);
    return eglCreateWindowSurface(egl->display, egl->config, native_window, NULL);
}

bool
vivid_client_egl_make_current(VividClientEgl* egl, EGLSurface surface)
{
    if (!egl || egl->display == EGL_NO_DISPLAY)
        return false;
    /* Preparing a private framebuffer, sampling a slot and repainting its
     * window can all use the same context and surface in one dispatch. */
    if (egl->program && eglGetCurrentContext() == egl->context &&
        eglGetCurrentSurface(EGL_DRAW) == surface)
        return true;
    if (!eglMakeCurrent(egl->display, surface, surface, egl->context)) {
        vivid_client_warn("eglMakeCurrent failed egl=0x%x", eglGetError());
        return false;
    }
    if (!egl->program)
        init_gl_resources(egl);
    return egl->program != 0;
}

void
vivid_client_egl_disable_compositor_swap_throttle(VividClientEgl* egl, EGLSurface surface)
{
    static bool logged;

    if (!egl || egl->display == EGL_NO_DISPLAY || surface == EGL_NO_SURFACE)
        return;
    if (!vivid_client_egl_make_current(egl, surface))
        return;
    /*
     * Request immediate swaps so presentation is not intentionally throttled
     * to compositor refresh. EGL may still wait for an available native window
     * buffer; that native-window wait is independent of callback scheduling.
     */
    if (!eglSwapInterval(egl->display, 0) && !logged) {
        logged = true;
        vivid_client_warn("eglSwapInterval(0) failed egl=0x%x; compositor frame waits may still block",
                          eglGetError());
        return;
    }
    if (!logged) {
        logged = true;
        vivid_client_log("EGL swap interval 0 requested");
    }
}

static void
json_array_add_u32_unique(json_object* array, uint32_t value)
{
    size_t n = json_object_array_length(array);
    for (size_t i = 0; i < n; i++) {
        json_object* existing = json_object_array_get_idx(array, i);
        if (existing && json_object_get_uint64(existing) == value)
            return;
    }
    json_object_array_add(array, json_object_new_int64((int64_t)value));
}

static json_object*
modifier_entry(uint32_t fourcc, uint64_t modifier, uint32_t plane_count)
{
    json_object* obj = json_object_new_object();
    json_object_object_add(obj, "fourcc", json_object_new_int64((int64_t)fourcc));
    char mod[32];
    snprintf(mod, sizeof(mod), "%llu", (unsigned long long)modifier);
    json_object_object_add(obj, "modifier", json_object_new_string(mod));
    json_object_object_add(obj, "planeCount", json_object_new_int64((int64_t)plane_count));
    return obj;
}

static bool
dmabuf_requirements_available(VividClientEgl* egl)
{
    if (!egl || egl->display == EGL_NO_DISPLAY || !egl->program) {
        vivid_client_error("DMA-BUF capability probing requires an initialized GLES context");
        return false;
    }

    const char* egl_exts = eglQueryString(egl->display, EGL_EXTENSIONS);
    bool import_ready = has_ext(egl_exts, "EGL_EXT_image_dma_buf_import") &&
                        has_ext(egl_exts, "EGL_EXT_image_dma_buf_import_modifiers") && egl->create_image &&
                        egl->destroy_image && egl->query_dmabuf_formats && egl->query_dmabuf_modifiers &&
                        egl->image_target_texture;
    if (!import_ready)
        vivid_client_error("EGL/GLES does not provide the required DMA-BUF image import path");
    return import_ready;
}

struct json_object*
vivid_client_egl_build_dmabuf_caps(VividClient* client)
{
    VividClientEgl* egl = &client->egl;
    /*
     * display-v1 caps are authoritative: every tuple and synchronization mode
     * published here may be selected immediately by the producer. Refuse to
     * publish caps unless the exact import, acquire, and release operations
     * used by the frame path are available on this EGL display and context.
     */
    if (!dmabuf_requirements_available(egl))
        return NULL;

    json_object* caps = json_object_new_object();
    json_object* fourccs = json_object_new_array();
    json_object* modifiers = json_object_new_array();
    json_object* implicit = json_object_new_array();
    json_object* relay = json_object_new_array();
    json_object* memory = json_object_new_array();
    json_object* sync = json_object_new_array();
    json_object* color = json_object_new_array();
    json_object* extent = json_object_new_object();

    bool has_direct = false;
    json_object_array_add(relay, json_object_new_string(VIVID_DISPLAY_RELAY_CAP_SHADOW));
    json_object_array_add(memory, json_object_new_string("host-visible"));
    json_object_array_add(sync, json_object_new_string("implicit"));
    json_object_array_add(sync, json_object_new_string(VIVID_DISPLAY_SYNC_CAP_ACQUIRE_FD));
    json_object_array_add(sync, json_object_new_string(VIVID_DISPLAY_SYNC_CAP_ACQUIRE_READY));
    json_object_array_add(sync, json_object_new_string(VIVID_DISPLAY_SYNC_CAP_RELEASE_SYNC_FILE));
    if (vivid_drm_sync_supported(egl->identity.render_node))
        json_object_array_add(sync, json_object_new_string(VIVID_DISPLAY_SYNC_CAP_RELEASE_SYNCOBJ));
    json_object_array_add(color, json_object_new_string("srgb"));
    json_object_array_add(color, json_object_new_string("limited-range"));
    json_object_array_add(color, json_object_new_string("premultiplied-alpha"));
    json_object_object_add(extent, "width", json_object_new_int(0));
    json_object_object_add(extent, "height", json_object_new_int(0));

    const char* probe = "egl-query";
    struct gbm_device* gbm = vivid_gbm_open(egl->identity.render_node);
    if (!gbm)
        vivid_client_append_diag(&egl->identity, " GBM plane queries unavailable on %s;",
                                 egl->identity.render_node);
    EGLint format_count = 0;
    if (egl->query_dmabuf_formats(egl->display, 0, NULL, &format_count) && format_count > 0) {
        EGLint* formats = calloc((size_t)format_count, sizeof(EGLint));
        if (formats &&
            egl->query_dmabuf_formats(egl->display, format_count, formats, &format_count)) {
            for (EGLint i = 0; i < format_count; i++) {
                uint32_t fourcc = (uint32_t)formats[i];
                if (!vivid_client_fourcc_supported(fourcc))
                    continue;
                EGLint mod_count = 0;
                if (!egl->query_dmabuf_modifiers(
                        egl->display, formats[i], 0, NULL, NULL, &mod_count))
                    continue;
                if (mod_count <= 0) {
                    json_array_add_u32_unique(fourccs, fourcc);
                    json_array_add_u32_unique(implicit, fourcc);
                    continue;
                }
                EGLuint64KHR* mods = calloc((size_t)mod_count, sizeof(EGLuint64KHR));
                EGLBoolean* external = calloc((size_t)mod_count, sizeof(EGLBoolean));
                if (!mods || !external ||
                    !egl->query_dmabuf_modifiers(egl->display,
                                                 formats[i],
                                                 mod_count,
                                                 mods,
                                                 external,
                                                 &mod_count)) {
                    free(mods);
                    free(external);
                    continue;
                }
                for (EGLint m = 0; m < mod_count; m++) {
                    if (external[m])
                        continue;
                    uint64_t modifier = (uint64_t)mods[m];
                    int planes = vivid_gbm_rgba_plane_count(gbm, fourcc, modifier);
                    if (planes <= 0 || planes > (int)VIVID_DISPLAY_DMABUF_MAX_PLANES) {
                        if (gbm)
                            vivid_client_append_diag(
                                &egl->identity, " GBM rejected fourcc=0x%08x modifier=0x%016llx;",
                                fourcc, (unsigned long long)modifier);
                        continue;
                    }
                    json_array_add_u32_unique(fourccs, fourcc);
                    json_object* entry = modifier_entry(fourcc, modifier, (uint32_t)planes);
                    if (client->ops.supports_direct &&
                        client->ops.supports_direct(client, gbm, fourcc, modifier, planes)) {
                        json_object_object_add(entry, VIVID_JSON_DMABUF_CAPS_DIRECT,
                                               json_object_new_boolean(true));
                        has_direct = true;
                    }
                    json_object_array_add(modifiers, entry);
                }
                free(mods);
                free(external);
            }
        }
        free(formats);
    }
    vivid_gbm_close(gbm);
    if (has_direct) {
        json_object* releases = json_object_new_array();
        json_object_array_add(releases, json_object_new_string(VIVID_DISPLAY_SYNC_CAP_RELEASE_SYNCOBJ));
        json_object_object_add(caps, VIVID_JSON_DMABUF_CAPS_DIRECT_RELEASE_CAPS, releases);
        json_object_array_add(relay, json_object_new_string(VIVID_DISPLAY_RELAY_CAP_DIRECT));
        json_object_array_add(memory, json_object_new_string("device-local"));
    }

    if (json_object_array_length(implicit) > 0)
        json_object_array_add(memory, json_object_new_string("implicit-linear"));

    if (json_object_array_length(fourccs) == 0) {
        vivid_client_error("EGL DMA-BUF query returned no importable format/modifier tuples");
        json_object_put(caps);
        json_object_put(fourccs);
        json_object_put(modifiers);
        json_object_put(implicit);
        json_object_put(relay);
        json_object_put(memory);
        json_object_put(sync);
        json_object_put(color);
        json_object_put(extent);
        return NULL;
    }

    json_object_object_add(caps, "version", json_object_new_int(3));
    json_object_object_add(caps, "backend", json_object_new_string(egl->backend));
    json_object_object_add(caps, "probe", json_object_new_string(probe));
    json_object_object_add(caps, "relayModes", relay);
    json_object_object_add(caps, "renderNode", json_object_new_string(egl->identity.render_node));
    json_object_object_add(caps, "deviceUuid", json_object_new_string(egl->identity.device_uuid));
    json_object_object_add(caps, "driverUuid", json_object_new_string(egl->identity.driver_uuid));
    json_object_object_add(caps, "vendor", json_object_new_string(egl->identity.vendor));
    json_object_object_add(caps, "pciAddress", json_object_new_string(egl->identity.pci_address));
    json_object_object_add(caps, "fourccs", fourccs);
    json_object_object_add(caps, "modifiers", modifiers);
    json_object_object_add(caps, "implicitLinearFourccs", implicit);
    json_object_object_add(caps, "memoryHints", memory);
    json_object_object_add(caps, "syncCaps", sync);
    json_object_object_add(caps, "colorCaps", color);
    json_object_object_add(caps, "extentMax", extent);
    json_object_object_add(caps, "textureTarget", json_object_new_string("GL_TEXTURE_2D"));
    json_object_object_add(caps, "skipsExternalOnlyModifiers", json_object_new_boolean(1));
    json_object_object_add(caps, "diagnostics", json_object_new_string(egl->identity.diagnostics));
    return caps;
}

bool
vivid_client_egl_wait_acquire(VividClientEgl* egl, int* sync_fd, const char* context)
{
    if (!egl || !sync_fd || *sync_fd < 0) {
        vivid_client_warn("invalid EGL acquire fence fd context=%s", context ? context : "");
        return false;
    }
    if (eglGetCurrentContext() == EGL_NO_CONTEXT) {
        vivid_client_warn("EGL acquire wait without current context context=%s",
                          context ? context : "");
        return false;
    }

    if (!egl->create_sync || !egl->wait_sync || !egl->destroy_sync) {
        vivid_client_warn("EGL native-fence wait functions unavailable context=%s",
                          context ? context : "");
        return false;
    }

    EGLint attrs[] = {
        EGL_SYNC_NATIVE_FENCE_FD_ANDROID,
        *sync_fd,
        EGL_NONE,
    };
    EGLSyncKHR sync = egl->create_sync(egl->display, EGL_SYNC_NATIVE_FENCE_ANDROID, attrs);
    if (sync == EGL_NO_SYNC_KHR) {
        vivid_client_warn("eglCreateSyncKHR(acquire) failed egl=0x%x context=%s",
                          eglGetError(),
                          context ? context : "");
        return false;
    }
    /* Successful createSync takes ownership of the native fence fd. */
    *sync_fd = -1;
    EGLBoolean waited = egl->wait_sync(egl->display, sync, 0);
    egl->destroy_sync(egl->display, sync);
    if (!waited) {
        vivid_client_warn("eglWaitSyncKHR(acquire) failed egl=0x%x context=%s",
                          eglGetError(),
                          context ? context : "");
        return false;
    }
    return true;
}

static GLenum
bind_image(VividClientEgl* egl, EGLImageKHR image, GLenum target, GLuint* texture)
{
    glGenTextures(1, texture);
    glBindTexture(target, *texture);
    glTexParameteri(target, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(target, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(target, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(target, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    egl->image_target_texture(target, image);
    const GLenum result = glGetError();
    glBindTexture(target, 0);
    if (result != GL_NO_ERROR)
        glDeleteTextures(1, texture);
    return result;
}

GLuint
vivid_client_egl_create_texture(VividClientEgl* egl,
                                EGLImageKHR image,
                                GLenum* texture_target,
                                char* error,
                                size_t error_size)
{
    if (!egl || !egl->image_target_texture || image == EGL_NO_IMAGE_KHR) {
        if (error && error_size)
            snprintf(error, error_size, "glEGLImageTargetTexture2DOES unavailable");
        return 0;
    }

    /* A foreign buffer may require external sampling even when the same
     * format works as a 2D texture locally. All slots in a generation have
     * the same layout. Keep the sampler choice local to that generation. */
    GLenum target = *texture_target ? *texture_target : GL_TEXTURE_2D;
    GLuint texture = 0;
    GLenum result = bind_image(egl, image, target, &texture);
    if (result == GL_INVALID_OPERATION && !*texture_target &&
        has_ext((const char*)glGetString(GL_EXTENSIONS), "GL_OES_EGL_image_external")) {
        target = GL_TEXTURE_EXTERNAL_OES;
        if (!egl->external_program)
            egl->external_program = link_program(target);
        if (egl->external_program)
            result = bind_image(egl, image, target, &texture);
    }
    if (result != GL_NO_ERROR) {
        if (error && error_size)
            snprintf(error, error_size, "glEGLImageTargetTexture2DOES failed with GL error 0x%x",
                     result);
        return 0;
    }
    *texture_target = target;
    return texture;
}

void
vivid_client_egl_destroy_image(VividClientEgl* egl, EGLImageKHR* image)
{
    if (!egl || !image || *image == EGL_NO_IMAGE_KHR)
        return;
    if (egl->destroy_image && egl->display != EGL_NO_DISPLAY)
        egl->destroy_image(egl->display, *image);
    *image = EGL_NO_IMAGE_KHR;
}

bool
vivid_client_egl_draw_frame(VividClientEgl* egl,
                            GLuint texture,
                            GLenum texture_target,
                            int surface_w,
                            int surface_h,
                            int buffer_w,
                            int buffer_h,
                            const VividClientLayout* layout)
{
    if (!egl || !egl->program || surface_w <= 0 || surface_h <= 0)
        return false;

    glViewport(0, 0, surface_w, surface_h);
    glDisable(GL_SCISSOR_TEST);
    if (layout->overlay) {
        /* The desktop icon layer already has premultiplied alpha. */
        glEnable(GL_BLEND);
        glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    } else {
        glDisable(GL_BLEND);
        const float* clear_color = layout->clear_color;
        glClearColor(clear_color[0], clear_color[1], clear_color[2], clear_color[3]);
        glClear(GL_COLOR_BUFFER_BIT);
    }

    if (!texture || buffer_w <= 0 || buffer_h <= 0)
        return true;

    /* SET_CONFIG rectangles use top-left coordinates before rotation. Odd
     * quarter turns exchange the axes of that canvas. The first DMA-BUF row
     * is the top of the source and maps to texture coordinate v = 0. */
    const uint32_t transform = layout->transform;
    const int canvas_w = (transform & 1u) ? surface_h : surface_w;
    const int canvas_h = (transform & 1u) ? surface_w : surface_h;
    VividClientRect src = layout->source;
    VividClientRect dst = layout->dest;
    if (src.w <= 0.0 || src.h <= 0.0)
        src = (VividClientRect) { 0, 0, buffer_w, buffer_h };
    if (dst.w <= 0.0 || dst.h <= 0.0)
        dst = (VividClientRect) { 0, 0, canvas_w, canvas_h };

    const float x0 = (float)(2.0 * dst.x / canvas_w - 1.0);
    const float x1 = (float)(2.0 * (dst.x + dst.w) / canvas_w - 1.0);
    const float y_top = (float)(1.0 - 2.0 * dst.y / canvas_h);
    const float y_bot = (float)(1.0 - 2.0 * (dst.y + dst.h) / canvas_h);
    const float u0 = (float)(src.x / buffer_w);
    const float u1 = (float)((src.x + src.w) / buffer_w);
    const float v0 = (float)(src.y / buffer_h);
    const float v1 = (float)((src.y + src.h) / buffer_h);

    float pos[] = {
        x0, y_bot, x1, y_bot, x0, y_top, x1, y_top,
    };
    if (transform) {
        /* In Y-up clip space a clockwise turn maps (x,y) to (y,-x).
         * Mirror horizontally in display space after the rotation. */
        for (size_t i = 0; i < sizeof(pos) / sizeof(pos[0]); i += 2) {
            const float x = pos[i];
            const float y = pos[i + 1];
            switch (transform & 3u) {
            case 1:
                pos[i] = y;
                pos[i + 1] = -x;
                break;
            case 2:
                pos[i] = -x;
                pos[i + 1] = -y;
                break;
            case 3:
                pos[i] = -y;
                pos[i + 1] = x;
                break;
            }
            if (transform & 4u)
                pos[i] = -pos[i];
        }
    }
    const float uv[] = {
        u0, v1, u1, v1, u0, v0, u1, v0,
    };

    glUseProgram(texture_target == GL_TEXTURE_EXTERNAL_OES ? egl->external_program : egl->program);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(texture_target, texture);
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, pos);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 0, uv);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glDisableVertexAttribArray(0);
    glDisableVertexAttribArray(1);
    glBindTexture(texture_target, 0);
    glUseProgram(0);
    /*
     * Deliberately no glFinish() here. The draw is queued behind the
     * producer's acquire fence, so finishing it on the CPU would block this
     * single-threaded consumer for the producer's whole GPU frame time. The
     * caller orders the producer's release against the draw with a fence
     * exported by vivid_client_egl_export_draw_fence() instead.
     */
    return true;
}

int
vivid_client_egl_export_draw_fence(VividClientEgl* egl, const char* context)
{
    if (!egl || egl->display == EGL_NO_DISPLAY)
        return -1;
    if (!egl->native_fence_export) {
        if (!egl->native_fence_export_logged) {
            egl->native_fence_export_logged = true;
            vivid_client_warn("EGL_ANDROID_native_fence_sync export unavailable; "
                              "release fences fall back to glFinish()");
        }
        return -1;
    }
    if (eglGetCurrentContext() == EGL_NO_CONTEXT) {
        vivid_client_warn("EGL draw fence export without current context context=%s",
                          context ? context : "");
        return -1;
    }

    /*
     * Creating a native fence sync without an fd inserts a fence at the
     * current point of the command stream. The fd only becomes available once
     * that command stream has been flushed, so flush explicitly instead of
     * relying on driver-specific implicit flushes.
     */
    const EGLint attrs[] = {
        EGL_SYNC_NATIVE_FENCE_FD_ANDROID,
        EGL_NO_NATIVE_FENCE_FD_ANDROID,
        EGL_NONE,
    };
    EGLSyncKHR sync = egl->create_sync(egl->display, EGL_SYNC_NATIVE_FENCE_ANDROID, attrs);
    if (sync == EGL_NO_SYNC_KHR) {
        vivid_client_warn("eglCreateSyncKHR(draw fence) failed egl=0x%x context=%s",
                          eglGetError(),
                          context ? context : "");
        return -1;
    }
    glFlush();
    int fd = egl->dup_native_fence_fd(egl->display, sync);
    egl->destroy_sync(egl->display, sync);
    if (fd == EGL_NO_NATIVE_FENCE_FD_ANDROID) {
        vivid_client_warn("eglDupNativeFenceFDANDROID(draw fence) failed egl=0x%x context=%s",
                          eglGetError(),
                          context ? context : "");
        return -1;
    }
    return fd;
}

void
vivid_client_egl_wait_draw_idle(VividClientEgl* egl)
{
    if (!egl || egl->display == EGL_NO_DISPLAY || eglGetCurrentContext() == EGL_NO_CONTEXT)
        return;
    glFinish();
}
