/* SPDX-License-Identifier: GPL-2.0-only */
#pragma once

#include "vivid_frame_delivery.h"
#include "vivid_route_table.h"
#include "vivid_producer_buffer.h"

typedef void (*VividTransitionReady)(RenderRoute* route);
/* A null slot ends the temporary generation and restores the worker pool.
 * The final worker frame can be absent if the temporary bind was rejected. */
typedef void (*VividTransitionPresent)(RenderRoute* route,
                                       VividProducerRendererFrame* frame,
                                       VividFrameSlot* slot);

void vivid_transition_unbind(RenderRoute* route, const VividProducerConfig* config);
gboolean vivid_transition_preparing(const RenderRoute* route);
gboolean vivid_transition_prepare(Output* output, const VividProducerConfig* config,
                                  VividTransitionReady ready, VividTransitionPresent present);
const VividProducerBufferSet* vivid_transition_pool(const Output* output);
/* Resolve the image actually published to this output, including temporary
 * transition pools. The caller owns one duplicate FD in the first plane
 * and must hold the delivery while reading from a live pool. */
gboolean vivid_output_dup_published_buffer(const Output* output, VividProducerBufferSet* set);
gboolean vivid_transition_offer(RenderRoute* route, VividProducerRendererFrame* frame);
void vivid_transition_finish(RenderRoute* route);
void vivid_transition_cancel(RenderRoute* route);
/* After disconnecting the displays, let outstanding GPU jobs finish before
 * the process tears down the Vulkan loader. */
void vivid_transition_drain(void);
