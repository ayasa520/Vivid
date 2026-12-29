/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef VIVID_RENDERER_SYNC_H
#define VIVID_RENDERER_SYNC_H

#include "vivid_renderer_protocol.h"

/*
 * The worker exports one timeline descriptor before NEGOTIATE_BUFFERS.
 * Exactly one timeline bit must describe that descriptor. Acquire-ready
 * is an independent opt-in and may accompany either timeline. Ignore new
 * optional capabilities in an offer, but never echo unrecognized bits in
 * the selected mode or accept them in a negotiation request.
 */
static inline uint32_t
vivid_renderer_sync_mode_from_caps(uint32_t caps)
{
    const uint32_t timeline = caps & (VIVID_RENDERER_SYNC_CAP_SYNCOBJ_TIMELINE |
                                      VIVID_RENDERER_SYNC_CAP_EVENTFD_TIMELINE);
    if (timeline == 0 || (timeline & (timeline - 1)) != 0)
        return 0;
    return timeline | (caps & VIVID_RENDERER_SYNC_CAP_ACQUIRE_READY);
}

#endif
