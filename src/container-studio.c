/*
 * container-studio.c - Layer 4 container studio hooks (Skode vocab, evt macros,
 * MIDI/control cleanup, rack change events).
 */
#include "container.h"
#include "api.h"
#include "control-events.h"
#include "midi.h"
#include "seq-internal.h"
#include "skode.h"
#include "skode-dict.h"
#include "skode-internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
  char *text;
  event_program_t *prog;
} sk_ctr_evt_slot_t;

static sk_ctr_evt_slot_t s_evt_pool[SK_CTR_EVT_POOL_MAX];
static int8_t s_evt_owner[SK_CTR_EVT_POOL_MAX];
static int s_evt_inited = 0;

static void evt_ensure_init(void) {
  if (s_evt_inited) return;
  for (int i = 0; i < SK_CTR_EVT_POOL_MAX; i++) {
    s_evt_pool[i].text = NULL;
    s_evt_pool[i].prog = NULL;
    s_evt_owner[i] = -1;
  }
  s_evt_inited = 1;
}

static void studio_evt_free_all(void) {
  evt_ensure_init();
  for (int e = 0; e < SK_CTR_EVT_POOL_MAX; e++) {
    if (s_evt_pool[e].text) free(s_evt_pool[e].text);
    if (s_evt_pool[e].prog) free(s_evt_pool[e].prog);
    s_evt_pool[e].text = NULL;
    s_evt_pool[e].prog = NULL;
    s_evt_owner[e] = -1;
  }
}

static void studio_evt_free_ctr(int ctr_id) {
  evt_ensure_init();
  sk_container_t *c = sk_container_get_mut(ctr_id);
  if (!c) return;
  for (int ve = 0; ve < SK_CTR_EVT_MAX; ve++) {
    int pe = c->evt_map[ve];
    if (pe >= 0 && pe < SK_CTR_EVT_POOL_MAX) {
      if (s_evt_pool[pe].text) free(s_evt_pool[pe].text);
      if (s_evt_pool[pe].prog) free(s_evt_pool[pe].prog);
      s_evt_pool[pe].text = NULL;
      s_evt_pool[pe].prog = NULL;
      s_evt_owner[pe] = -1;
    }
    c->evt_map[ve] = -1;
  }
}

static int evt_slot_ensure(int ctr_id, int virt_idx, int allocate) {
  if (ctr_id < 0 || ctr_id >= SK_CONTAINER_MAX) return -1;
  if (virt_idx < 0 || virt_idx >= SK_CTR_EVT_MAX) return -1;
  evt_ensure_init();
  sk_container_t *c = sk_container_get_mut(ctr_id);
  if (!c) return -1;
  int pe = c->evt_map[virt_idx];
  if (pe >= 0 && pe < SK_CTR_EVT_POOL_MAX) return pe;
  if (!allocate) return -1;
  for (int i = 0; i < SK_CTR_EVT_POOL_MAX; i++) {
    if (s_evt_owner[i] < 0) {
      s_evt_owner[i] = (int8_t)ctr_id;
      c->evt_map[virt_idx] = (int16_t)i;
      s_evt_pool[i].text = NULL;
      s_evt_pool[i].prog = NULL;
      return i;
    }
  }
  return -1;
}

int sk_container_evt_set(int ctr_id, int virt_idx, const char *text) {
  if (virt_idx < 0 || virt_idx >= SKODE_EXTRA_MAX) return -1;
  if (ctr_id < 0) {
    if (!text) return -1;
    size_t len = strlen(text);
    if (len >= STEP_MAX) return -1;
    simple_mutex_lock(&skode_extra_mutex);
    memcpy(EXTRA_PTR(virt_idx), text, len + 1);
    skode_extra_program_set(virt_idx, NULL);
    simple_mutex_unlock(&skode_extra_mutex);
    return 0;
  }
  if (!text) return -1;
  size_t len = strlen(text);
  if (len >= STEP_MAX) return -1;
  int pe = evt_slot_ensure(ctr_id, virt_idx, 1);
  if (pe < 0) return -1;
  char *buf = (char *)malloc(len + 1);
  if (!buf) return -1;
  memcpy(buf, text, len + 1);
  if (s_evt_pool[pe].text) free(s_evt_pool[pe].text);
  s_evt_pool[pe].text = buf;
  if (s_evt_pool[pe].prog) {
    free(s_evt_pool[pe].prog);
    s_evt_pool[pe].prog = NULL;
  }
  return 0;
}

int sk_container_evt_copy(int ctr_id, int virt_idx, char *dst, size_t dst_size) {
  if (!dst || dst_size == 0) return -1;
  dst[0] = '\0';
  if (ctr_id < 0) return skode_extra_copy(virt_idx, dst, dst_size);
  int pe = evt_slot_ensure(ctr_id, virt_idx, 0);
  if (pe < 0 || !s_evt_pool[pe].text) return -1;
  snprintf(dst, dst_size, "%s", s_evt_pool[pe].text);
  return 0;
}

const void *sk_container_evt_program_get(int ctr_id, int virt_idx) {
  if (ctr_id < 0) return skode_extra_program_get(virt_idx);
  int pe = evt_slot_ensure(ctr_id, virt_idx, 0);
  if (pe < 0) return NULL;
  return s_evt_pool[pe].prog;
}

void sk_container_evt_program_set(int ctr_id, int virt_idx, const void *prog) {
  if (ctr_id < 0) {
    skode_extra_program_set(virt_idx, (const event_program_t *)prog);
    return;
  }
  int pe = evt_slot_ensure(ctr_id, virt_idx, prog != NULL);
  if (pe < 0) return;
  if (!prog) {
    if (s_evt_pool[pe].prog) {
      free(s_evt_pool[pe].prog);
      s_evt_pool[pe].prog = NULL;
    }
    return;
  }
  if (!s_evt_pool[pe].prog) {
    s_evt_pool[pe].prog = (event_program_t *)malloc(sizeof(event_program_t));
    if (!s_evt_pool[pe].prog) return;
  }
  *s_evt_pool[pe].prog = *(const event_program_t *)prog;
}

static void *studio_vocab_create(void) {
  return skode_dict_vocab_create();
}

static void studio_vocab_destroy(void *vocab) {
  if (vocab) skode_dict_vocab_destroy((struct skode_vocab *)vocab);
}

static void studio_const_clear_scope(int id) {
  skode_const_clear_scope(id);
}

static void studio_auto_source_clear(uint16_t phys_id) {
  skode_auto_source_set(phys_id, "");
}

static void studio_on_container_reset(int id) {
  skred_control_response_free_ctr(id);
#ifdef SKRED_MIDI_ENABLED
  skred_midi_route_free_ctr(id);
  skred_midi_binding_free_ctr(id);
#endif
}

static void studio_on_rack_change(int id, uint64_t sample, int evt_type, double val) {
  skred_control_rack_event(SKRED_CONTROL_EVENT_RACK_CHANGE, sample,
    id, 0, (skred_rack_event_tag_t)evt_type, val);
}

static const sk_container_studio_hooks_t s_container_studio_hooks = {
  .vocab_create = studio_vocab_create,
  .vocab_destroy = studio_vocab_destroy,
  .const_clear_scope = studio_const_clear_scope,
  .auto_source_clear = studio_auto_source_clear,
  .on_container_reset = studio_on_container_reset,
  .on_rack_change = studio_on_rack_change,
  .evt_free_ctr = studio_evt_free_ctr,
  .evt_free_all = studio_evt_free_all,
};

void sk_container_studio_init(void) {
  sk_container_studio_hooks_set(&s_container_studio_hooks);
}
