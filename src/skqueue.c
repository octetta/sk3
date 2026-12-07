#define SKQUEUE_IMPLEMENTATION
#include "skqueue.h"

void queue_init(queue_t *q, int max_size) {
  skqueue_init(q, max_size);
}

void queue_free(queue_t *q) {
  skqueue_free(q);
}

bool queue_put_event(queue_t *q, uint64_t timestamp, int tag, void *data, const event_t *event) {
  if (event && event->opcode.argc > SEQ_OPCODE_ARG_MAX) return false;
  return skqueue_put_event(q, timestamp, tag, data, event);
}

bool queue_get_filtered(queue_t *q, uint64_t limit_ts, item_t *out) {
  return skqueue_get_filtered(q, limit_ts, out);
}

bool queue_peek_timestamp(queue_t *q, uint64_t *timestamp) {
  return skqueue_peek_timestamp(q, timestamp);
}

int queue_size(queue_t *q) {
  return skqueue_size(q);
}

void queue_foreach(queue_t *q, queue_foreach_cb callback, void *userdata) {
  skqueue_foreach(q, callback, userdata);
}

int queue_cancel(queue_t *q, queue_cancel_cb should_cancel, void *userdata) {
  return skqueue_cancel(q, should_cancel, userdata);
}

void queue_clear(queue_t *q) {
  skqueue_clear(q);
}
