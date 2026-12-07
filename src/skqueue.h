#ifndef SKRED_SKQUEUE_H
#define SKRED_SKQUEUE_H

#include "seq.h"

#define SKQUEUE_EVENT_TYPE event_t
#include "vendor/skqueue/skqueue.h"

typedef skqueue_item_t item_t;
typedef skqueue_ring_buffer_t ring_buffer_t;
typedef skqueue_priority_queue_t priority_queue_t;
typedef skqueue_t queue_t;
typedef skqueue_foreach_cb queue_foreach_cb;
typedef skqueue_cancel_cb queue_cancel_cb;

void queue_init(queue_t *q, int max_size);
void queue_free(queue_t *q);
bool queue_put_event(queue_t *q, uint64_t timestamp, int tag, void *data, const event_t *event);
bool queue_get_filtered(queue_t *q, uint64_t limit_ts, item_t *out);
bool queue_peek_timestamp(queue_t *q, uint64_t *timestamp);
int queue_size(queue_t *q);
void queue_foreach(queue_t *q, queue_foreach_cb callback, void *userdata);
int queue_cancel(queue_t *q, queue_cancel_cb should_cancel, void *userdata);
void queue_clear(queue_t *q);

#endif /* SKRED_SKQUEUE_H */
