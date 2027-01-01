#ifndef VIVID_FRAME_DELIVERY_H
#define VIVID_FRAME_DELIVERY_H

#include "vivid_producer_renderer.h"
#include "vivid_dmabuf_negotiation.h"

typedef struct _VividFrameQueue VividFrameQueue;
typedef struct _VividFrameDelivery VividFrameDelivery;
typedef struct _VividFrameSlot VividFrameSlot;

/* A daemon-owned DMA-BUF has no worker release timeline. The slot remains
 * unavailable until all direct and copy recipients have finished reading.
 * A failed release permanently retires that slot. Retire drops the owner's
 * reference and lets the release watches finish on their own. */
VividFrameSlot* vivid_frame_slot_new(void);
void vivid_frame_slot_retire(VividFrameSlot* slot);
gboolean vivid_frame_slot_available(const VividFrameSlot* slot);
void vivid_frame_delivery_track_slot(VividFrameDelivery* delivery, VividFrameSlot* slot);

VividFrameQueue* vivid_frame_queue_new(gint render_fd);
guint32 vivid_frame_queue_sync_caps(const VividFrameQueue* queue);
guint32 vivid_frame_queue_direct_release_caps(const VividFrameQueue* queue, guint32 output_id);
/* Called on the producer context. A retired output cannot replace its last
 * frame. When the worker quiesces, abandon any remaining holds on that pool. */
void vivid_frame_queue_end_generation(VividFrameQueue* queue, guint32 output_id, guint64 generation);
void vivid_frame_queue_forget_output(VividFrameQueue* queue, guint32 output_id);
void vivid_frame_queue_retire_renderer(VividFrameQueue* queue, VividProducerRenderer* renderer);
void vivid_frame_queue_free(VividFrameQueue* queue, gboolean cancel_pending);

/* Return an unpublished frame directly to the worker's ordered timeline. */
void vivid_frame_discard(VividProducerRenderer* renderer, VividProducerRendererFrame* frame);
void vivid_frame_queue_trim(VividProducerRenderer* renderer, guint keep);

/* Begin takes ownership of the acquire fence. Finish once after attempting
 * every send, including when no output could accept the frame. */
VividFrameDelivery* vivid_frame_delivery_begin(VividFrameQueue*            queue,
                                              VividProducerRenderer*      renderer,
                                              VividProducerRendererFrame* frame,
                                              guint                       n_outputs);
gboolean vivid_frame_delivery_send(VividFrameDelivery* delivery,
                                   gint                socket_fd,
                                   guint32             output_id,
                                   guint64             generation,
                                   VividFrameSync      sync,
                                   VividDmaBufRelayMode relay_mode);
void vivid_frame_delivery_finish(VividFrameDelivery* delivery);

/* The last published image must remain readable even after a shadow-copy
 * consumer returns its token. Each reference holds both the acquire fence
 * and the slot until its reader finishes. Only retain multi-buffer pools. */
VividFrameDelivery* vivid_frame_delivery_ref(VividFrameDelivery* delivery);
void vivid_frame_delivery_unref(VividFrameDelivery* delivery);
const VividProducerRendererFrame* vivid_frame_delivery_frame(const VividFrameDelivery* delivery);

#endif
