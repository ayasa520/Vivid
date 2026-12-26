/*
 * Protocol optimization changes in this file are derived from waywallen.
 * Source: local reference tree waywallen/ and upstream https://github.com/waywallen/waywallen.
 * Copyright owner for the waywallen-derived protocol optimization code:
 * https://github.com/hypengw <hypengwip@gmail.com>.
 */

#ifndef VIVID_DMABUF_CAPS_H
#define VIVID_DMABUF_CAPS_H

#include "vivid_dmabuf_negotiation.h"
#include "../graphics/vivid_gpu_devices.h"

#include <json-glib/json-glib.h>

#define VIVID_CONSUMER_DMABUF_CAPS_VERSION 3u

typedef struct
{
    gchar* backend;
    gchar* probe;
    gchar* render_node;
    gchar* device_uuid;
    gchar* driver_uuid;
    const gchar* identity_mode;
    GArray* fourccs;                 /* guint32 */
    GArray* implicit_linear_fourccs; /* guint32 */
    GArray* modifiers;               /* VividDmaBufModifierCap */
    VividDmaBufPeerCaps peer_caps;
    gboolean skips_external_only_modifiers;
    gboolean sync_explicit_acquire;
} VividConsumerDmaBufCaps;

VividConsumerDmaBufCaps* vivid_consumer_dmabuf_caps_parse(JsonObject* root, GError** error);
void vivid_consumer_dmabuf_caps_free(VividConsumerDmaBufCaps* caps);
G_DEFINE_AUTOPTR_CLEANUP_FUNC(VividConsumerDmaBufCaps, vivid_consumer_dmabuf_caps_free)

gboolean vivid_consumer_dmabuf_caps_supports_fourcc(const VividConsumerDmaBufCaps* caps,
                                                   guint32 fourcc);
gboolean vivid_consumer_dmabuf_caps_supports_modifier(const VividConsumerDmaBufCaps* caps,
                                                     guint32 fourcc,
                                                     guint64 modifier);
void vivid_dmabuf_identity_from_gpu(VividDmaBufDeviceIdentity* identity, const VividGpuDevice* gpu);
void vivid_set_buffer_error(GError** error, const gchar* format, ...) G_GNUC_PRINTF(2, 3);

#endif
