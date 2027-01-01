/* SPDX-License-Identifier: GPL-2.0-only */
#pragma once

#include "vivid_gpu_devices.h"
#include "vivid_producer_buffer.h"

G_BEGIN_DECLS

typedef struct _VividTransitionGpu VividTransitionGpu;

/* Inputs are borrowed during setup. The returned pool belongs to the GPU
 * compositor and may be published with the incoming display contract. */
VividTransitionGpu* vivid_transition_gpu_new(const VividGpuDevice* device,
                                              const VividProducerBufferSet* previous,
                                              const VividProducerBufferSet* current,
                                              gboolean device_local,
                                              VividProducerBufferSet* output);
void vivid_transition_gpu_free(VividTransitionGpu* gpu);

/* At most one submission is in flight. A negative input reuses the last
 * completed copy so static and paused wallpapers can animate independently.
 * Only publish the output and release the input after completion. */
gboolean vivid_transition_gpu_submit(VividTransitionGpu* gpu, gint input, guint output,
                                     gint effect, gfloat progress);
gint vivid_transition_gpu_poll(VividTransitionGpu* gpu);

G_END_DECLS
