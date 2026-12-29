#ifndef VIVID_FRAME_DELIVERY_H
#define VIVID_FRAME_DELIVERY_H

#include "vivid_producer_renderer.h"
#include "vivid_dmabuf_negotiation.h"

typedef struct _VividFrameQueue VividFrameQueue;
typedef struct _VividFrameDelivery VividFrameDelivery;

VividFrameQueue* vivid_frame_queue_new(gint render_fd);
guint32 vivid_frame_queue_sync_caps(const VividFrameQueue* queue);
void vivid_frame_queue_free(VividFrameQueue* queue, gboolean cancel_pending);

/* Return an unpublished frame directly to the worker's ordered timeline. */
void vivid_frame_discard(VividProducerRenderer* renderer, VividProducerRendererFrame* frame);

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
                                   VividFrameSync      sync);
void vivid_frame_delivery_finish(VividFrameDelivery* delivery);

#endif
