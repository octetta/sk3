/*
 * skqueue.h - Single-header C11 lock-free MPSC + timestamp min-heap event queue
 *
 * Extracted from octetta/sk3 (src/skqueue.h/.c).
 * Multiple producer threads enqueue timestamped events lock-free into an
 * atomic ring buffer; the real-time consumer drains into a min-heap via
 * non-blocking trylock (skqueue_get_filtered), with generation-based clear
 * and predicate tombstone cancellation (skqueue_cancel).
 *
 * USAGE
 *     // Optional: define custom payload type before including
 *     // #define SKQUEUE_EVENT_TYPE my_event_t
 *     #define SKQUEUE_IMPLEMENTATION
 *     #include "skqueue.h"
 *
 * MIT License - Copyright (c) 2026 octetta (Joseph E. Stewart)
 */
#ifndef SKQUEUE_H
#define SKQUEUE_H

#define SKQUEUE_VERSION "0.1.0"

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>

#ifndef _WIN32
#include <pthread.h>
#else
#include <windows.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

#ifndef SKQUEUE_EVENT_TYPE
typedef struct {
    uint32_t kind;
    uint32_t code;
    int64_t  arg;
    double   value;
} skqueue_default_event_t;
#define SKQUEUE_EVENT_TYPE skqueue_default_event_t
#endif

typedef struct {
    uint64_t           timestamp;
    uint64_t           id;
    int                tag;
    void              *data;
    SKQUEUE_EVENT_TYPE event;
    atomic_int         cancelled;
    atomic_int         ready;
    int                generation;
} skqueue_item_t;

typedef struct {
    skqueue_item_t *items;
    atomic_int      write_idx;
    atomic_int      read_idx;
    int             capacity;
} skqueue_ring_buffer_t;

typedef struct {
    skqueue_item_t *heap;
    int             size;
    int             capacity;
} skqueue_priority_queue_t;

typedef struct {
    skqueue_ring_buffer_t    incoming;
    skqueue_priority_queue_t sorted;
    int                      max_size;
    atomic_int               generation;
#ifndef _WIN32
    pthread_mutex_t          sorted_mutex;
#else
    CRITICAL_SECTION         sorted_mutex;
#endif
} skqueue_t;

typedef int  (*skqueue_foreach_cb)(const skqueue_item_t *item, void *userdata);
typedef bool (*skqueue_cancel_cb)(const skqueue_item_t *item, void *userdata);

void skqueue_init(skqueue_t *q, int max_size);
void skqueue_free(skqueue_t *q);
bool skqueue_put_event(skqueue_t *q, uint64_t timestamp, int tag, void *data, const SKQUEUE_EVENT_TYPE *event);
bool skqueue_get_filtered(skqueue_t *q, uint64_t limit_ts, skqueue_item_t *out);
bool skqueue_peek_timestamp(skqueue_t *q, uint64_t *timestamp);
int  skqueue_size(skqueue_t *q);
void skqueue_foreach(skqueue_t *q, skqueue_foreach_cb callback, void *userdata);
int  skqueue_cancel(skqueue_t *q, skqueue_cancel_cb should_cancel, void *userdata);
void skqueue_clear(skqueue_t *q);

#ifdef __cplusplus
}
#endif
#endif /* SKQUEUE_H */

/* ========================================================================= */
#ifdef SKQUEUE_IMPLEMENTATION
#ifndef SKQUEUE_IMPLEMENTATION_DONE
#define SKQUEUE_IMPLEMENTATION_DONE

#include <stdlib.h>
#include <string.h>

static atomic_uint_fast64_t skqueue__global_qid = 0;

static void skq__lock_init(skqueue_t *q) {
#ifndef _WIN32
    pthread_mutex_init(&q->sorted_mutex, NULL);
#else
    InitializeCriticalSection(&q->sorted_mutex);
#endif
}
static void skq__lock_destroy(skqueue_t *q) {
#ifndef _WIN32
    pthread_mutex_destroy(&q->sorted_mutex);
#else
    DeleteCriticalSection(&q->sorted_mutex);
#endif
}
static void skq__lock(skqueue_t *q) {
#ifndef _WIN32
    pthread_mutex_lock(&q->sorted_mutex);
#else
    EnterCriticalSection(&q->sorted_mutex);
#endif
}
static bool skq__trylock(skqueue_t *q) {
#ifndef _WIN32
    return pthread_mutex_trylock(&q->sorted_mutex) == 0;
#else
    return TryEnterCriticalSection(&q->sorted_mutex) != 0;
#endif
}
static void skq__unlock(skqueue_t *q) {
#ifndef _WIN32
    pthread_mutex_unlock(&q->sorted_mutex);
#else
    LeaveCriticalSection(&q->sorted_mutex);
#endif
}

static bool skq__before(const skqueue_item_t *a, const skqueue_item_t *b) {
    if (a->timestamp != b->timestamp) return a->timestamp < b->timestamp;
    return a->id < b->id;
}

static void skq__sift_down(skqueue_priority_queue_t *pq, int idx) {
    skqueue_item_t temp = pq->heap[idx];
    while (2 * idx + 1 < pq->size) {
        int child = 2 * idx + 1;
        if (child + 1 < pq->size && skq__before(&pq->heap[child + 1], &pq->heap[child])) child++;
        if (!skq__before(&pq->heap[child], &temp)) break;
        pq->heap[idx] = pq->heap[child];
        idx = child;
    }
    pq->heap[idx] = temp;
}

static void skq__remove_root(skqueue_priority_queue_t *pq) {
    pq->heap[0] = pq->heap[--pq->size];
    if (pq->size > 0) skq__sift_down(pq, 0);
}

static void skq__prepare_locked(skqueue_t *q) {
    skqueue_ring_buffer_t *rb = &q->incoming;
    skqueue_priority_queue_t *pq = &q->sorted;
    int read  = atomic_load(&rb->read_idx);
    int write = atomic_load(&rb->write_idx);
    int avail = write - read;
    if (avail < 0) avail = 0;
    if (avail > rb->capacity) avail = rb->capacity;

    int published = 0;
    while (published < avail) {
        int slot = (read + published) % rb->capacity;
        if (atomic_load(&rb->items[slot].ready) == 0) break;
        published++;
    }
    if (published > 0) {
        int old_size = pq->size;
        int gen = atomic_load(&q->generation);
        for (int i = 0; i < published && pq->size < pq->capacity; i++) {
            skqueue_item_t *it = &rb->items[(read + i) % rb->capacity];
            if (it->generation == gen && atomic_load(&it->cancelled) == 0) {
                pq->heap[pq->size++] = *it;
            }
            atomic_store(&it->ready, 0);
        }
        atomic_store(&rb->read_idx, read + published);
        if (pq->size > old_size) {
            for (int i = (pq->size / 2) - 1; i >= 0; i--) skq__sift_down(pq, i);
        }
    }
    while (pq->size > 0 && atomic_load(&pq->heap[0].cancelled) != 0) {
        skq__remove_root(pq);
    }
}

void skqueue_init(skqueue_t *q, int max_size) {
    if (!q) return;
    int cap = 16;
    while (cap < max_size && max_size > 0) cap *= 2;
    if (max_size <= 0) cap = 1024;
    q->incoming.items = (skqueue_item_t *)calloc((size_t)cap, sizeof(skqueue_item_t));
    q->incoming.capacity = cap;
    atomic_init(&q->incoming.write_idx, 0);
    atomic_init(&q->incoming.read_idx, 0);
    q->sorted.heap = (skqueue_item_t *)malloc(sizeof(skqueue_item_t) * (size_t)cap);
    q->sorted.size = 0;
    q->sorted.capacity = cap;
    q->max_size = max_size;
    skq__lock_init(q);
    atomic_init(&q->generation, 0);
}

void skqueue_free(skqueue_t *q) {
    if (!q) return;
    skq__lock(q);
    free(q->incoming.items); q->incoming.items = NULL;
    free(q->sorted.heap);   q->sorted.heap = NULL;
    skq__unlock(q);
    skq__lock_destroy(q);
}

int skqueue_size(skqueue_t *q) {
    if (!q) return 0;
    skq__lock(q);
    int gen = atomic_load(&q->generation);
    int size = 0;
    for (int i = 0; i < q->sorted.size; i++) {
        if (q->sorted.heap[i].generation == gen && atomic_load(&q->sorted.heap[i].cancelled) == 0) size++;
    }
    int read = atomic_load(&q->incoming.read_idx);
    int write = atomic_load(&q->incoming.write_idx);
    int count = write - read;
    if (count < 0) count = 0;
    if (count > q->incoming.capacity) count = q->incoming.capacity;
    for (int i = 0; i < count; i++) {
        skqueue_item_t *it = &q->incoming.items[(read + i) % q->incoming.capacity];
        if (atomic_load(&it->ready) != 0 && it->generation == gen && atomic_load(&it->cancelled) == 0) size++;
    }
    skq__unlock(q);
    return size;
}

bool skqueue_put_event(skqueue_t *q, uint64_t timestamp, int tag, void *data, const SKQUEUE_EVENT_TYPE *event) {
    if (!q || !q->incoming.items || q->incoming.capacity <= 1 || !event) return false;
    skqueue_ring_buffer_t *rb = &q->incoming;
    int cap = rb->capacity;
    for (;;) {
        int gen = atomic_load(&q->generation);
        int cw = atomic_load(&rb->write_idx);
        int cr = atomic_load(&rb->read_idx);
        int sz = cw - cr;
        if (sz < 0) sz = 0;
        if (sz >= cap - 1) return false;
        int exp = cw;
        if (atomic_compare_exchange_weak(&rb->write_idx, &exp, cw + 1)) {
            int slot = cw % cap;
            if (slot < 0 || slot >= cap) return false;
            skqueue_item_t *it = &rb->items[slot];
            atomic_store(&it->ready, 0);
            it->timestamp  = timestamp;
            it->id         = atomic_fetch_add(&skqueue__global_qid, 1);
            it->tag        = tag;
            it->data       = data;
            it->event      = *event;
            it->generation = gen;
            atomic_store(&it->cancelled, 0);
            atomic_store(&it->ready, 1);
            return true;
        }
    }
}

bool skqueue_get_filtered(skqueue_t *q, uint64_t limit_ts, skqueue_item_t *out) {
    if (!q || !out || !q->incoming.items || !q->sorted.heap) return false;
    if (!skq__trylock(q)) return false;
    skq__prepare_locked(q);
    while (q->sorted.size > 0) {
        if (q->sorted.heap[0].timestamp > limit_ts) { skq__unlock(q); return false; }
        *out = q->sorted.heap[0];
        skq__remove_root(&q->sorted);
        skq__unlock(q);
        return true;
    }
    skq__unlock(q);
    return false;
}

bool skqueue_peek_timestamp(skqueue_t *q, uint64_t *timestamp) {
    if (!q || !timestamp || !q->incoming.items || !q->sorted.heap) return false;
    if (!skq__trylock(q)) return false;
    skq__prepare_locked(q);
    bool found = q->sorted.size > 0;
    if (found) *timestamp = q->sorted.heap[0].timestamp;
    skq__unlock(q);
    return found;
}

void skqueue_foreach(skqueue_t *q, skqueue_foreach_cb callback, void *userdata) {
    if (!q || !callback) return;
    skq__lock(q);
    int gen = atomic_load(&q->generation);
    int hs = q->sorted.size < q->sorted.capacity ? q->sorted.size : q->sorted.capacity;
    for (int i = 0; i < hs; i++) {
        if (q->sorted.heap[i].generation == gen && atomic_load(&q->sorted.heap[i].cancelled) == 0) {
            if (callback(&q->sorted.heap[i], userdata) != 0) { skq__unlock(q); return; }
        }
    }
    skqueue_ring_buffer_t *rb = &q->incoming;
    int read = atomic_load(&rb->read_idx), write = atomic_load(&rb->write_idx);
    int count = write - read;
    if (count < 0) count = 0;
    if (count > rb->capacity) count = rb->capacity;
    for (int i = 0; i < count; i++) {
        int idx = (read + i) % rb->capacity;
        if (atomic_load(&rb->items[idx].ready) != 0 &&
            rb->items[idx].generation == gen &&
            atomic_load(&rb->items[idx].cancelled) == 0) {
            if (callback(&rb->items[idx], userdata) != 0) { skq__unlock(q); return; }
        }
    }
    skq__unlock(q);
}

int skqueue_cancel(skqueue_t *q, skqueue_cancel_cb should_cancel, void *userdata) {
    if (!q || !should_cancel) return 0;
    skq__lock(q);
    int cancelled = 0, gen = atomic_load(&q->generation);
    int hs = q->sorted.size < q->sorted.capacity ? q->sorted.size : q->sorted.capacity;
    for (int i = 0; i < hs; i++) {
        if (q->sorted.heap[i].generation == gen && atomic_load(&q->sorted.heap[i].cancelled) == 0) {
            if (should_cancel(&q->sorted.heap[i], userdata)) {
                atomic_store(&q->sorted.heap[i].cancelled, 1);
                cancelled++;
            }
        }
    }
    skqueue_ring_buffer_t *rb = &q->incoming;
    int read = atomic_load(&rb->read_idx), write = atomic_load(&rb->write_idx);
    int count = write - read;
    if (count < 0) count = 0;
    if (count > rb->capacity) count = rb->capacity;
    for (int i = 0; i < count; i++) {
        int idx = (read + i) % rb->capacity;
        if (atomic_load(&rb->items[idx].ready) != 0 &&
            rb->items[idx].generation == gen &&
            atomic_load(&rb->items[idx].cancelled) == 0) {
            if (should_cancel(&rb->items[idx], userdata)) {
                atomic_store(&rb->items[idx].cancelled, 1);
                cancelled++;
            }
        }
    }
    skq__unlock(q);
    return cancelled;
}

void skqueue_clear(skqueue_t *q) {
    if (!q) return;
    skq__lock(q);
    q->sorted.size = 0;
    atomic_fetch_add(&q->generation, 1);
    skq__unlock(q);
}

#endif /* SKQUEUE_IMPLEMENTATION_DONE */
#endif /* SKQUEUE_IMPLEMENTATION */
