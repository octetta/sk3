#include "container.h"
#include "seq-internal.h"
#include "synth.h"
#include "synth-internal.h"
#include "sk_dsp.h"
#include "skode.h"
#include "skode-dict.h"
#include "skode-internal.h"
#include "vendor/sk_auto/sk_auto.h"
#include "api.h"
#include "control-events.h"
#include "midi.h"
#include "portable_atomic.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
  char *text;
  event_program_t *prog;
} sk_ctr_evt_slot_t;

static sk_container_t s_containers[SK_CONTAINER_MAX];
static int8_t s_voice_owner[VOICE_MAX_HARD_LIMIT];
static int8_t s_pattern_owner[PATTERNS_MAX];
static int8_t s_wave_owner[WAVE_TABLE_MAX];
static skode_stream_t s_stream_pool[SK_CTR_STREAM_POOL_MAX];
static int8_t s_stream_owner[SK_CTR_STREAM_POOL_MAX];
static int8_t s_scene_owner[SCENE_MAX];
static int8_t s_auto_owner[SK_CTR_AUTO_MAX];
static sk_ctr_evt_slot_t s_evt_pool[SK_CTR_EVT_POOL_MAX];
static int8_t s_evt_owner[SK_CTR_EVT_POOL_MAX];
static int8_t s_pg_owner[SKRED_POLY_GROUP_MAX];
static int8_t s_pp_owner[SKRED_POLY_POOL_MAX];
static int8_t s_delay_owner[DELAY_BUS_COUNT];
static atomic_int_t s_ctr_init_done = 0;

void sk_containers_init(void) {
  synth_dsp_container_hooks_set(sk_container_voice_gain,
                                sk_container_owner_delay,
                                sk_container_owner_voice);
  seq_container_hooks_set(sk_container_owner_pattern,
                          sk_container_rate_scale,
                          sk_container_var_bank);
  seq_arranger_init();
  memset(s_containers, 0, sizeof(s_containers));
  for (int i = 0; i < SK_CONTAINER_MAX; i++) {
    s_containers[i].id = i;
    s_containers[i].generation = 1;
    s_containers[i].state = SK_CTR_FREE;
    s_containers[i].gain_db = 0.0f;
    s_containers[i].gain_linear = 1.0f;
    s_containers[i].rate_scale = 1.0f;
    s_containers[i].track_id = -1;
    for (int v = 0; v < VOICE_MAX_HARD_LIMIT; v++) s_containers[i].v_map[v] = -1;
    for (int p = 0; p < PATTERNS_MAX; p++) s_containers[i].p_map[p] = -1;
    for (int w = 0; w < WAVE_TABLE_MAX; w++) s_containers[i].w_map[w] = -1;
    for (int s = 0; s < SK_CTR_STREAM_MAX; s++) s_containers[i].s_map[s] = -1;
    for (int sc = 0; sc < SK_CTR_SCENE_MAX; sc++) s_containers[i].scene_map[sc] = -1;
    for (int a = 0; a < SK_CTR_AUTO_MAX; a++) s_containers[i].auto_map[a] = -1;
    for (int e = 0; e < SK_CTR_EVT_MAX; e++) s_containers[i].evt_map[e] = -1;
    for (int g = 0; g < SKRED_POLY_GROUP_MAX; g++) s_containers[i].pg_map[g] = -1;
    for (int p = 0; p < SKRED_POLY_POOL_MAX; p++) s_containers[i].pp_map[p] = -1;
    s_containers[i].active_scene = -1;
    s_containers[i].pending_scene = -1;
    s_containers[i].scene_apply_tick = UINT64_MAX;
    for (int l = 0; l < SCENE_LANES; l++) s_containers[i].lane_pattern[l] = -1;
  }
  for (int v = 0; v < VOICE_MAX_HARD_LIMIT; v++) s_voice_owner[v] = -1;
  for (int p = 0; p < PATTERNS_MAX; p++) s_pattern_owner[p] = -1;
  for (int w = 0; w < WAVE_TABLE_MAX; w++) s_wave_owner[w] = -1;
  memset(s_stream_pool, 0, sizeof(s_stream_pool));
  for (int s = 0; s < SK_CTR_STREAM_POOL_MAX; s++) s_stream_owner[s] = -1;
  for (int sc = 0; sc < SCENE_MAX; sc++) s_scene_owner[sc] = -1;
  for (int a = 0; a < SK_CTR_AUTO_MAX; a++) s_auto_owner[a] = -1;
  for (int e = 0; e < SK_CTR_EVT_POOL_MAX; e++) {
    if (s_evt_pool[e].text) free(s_evt_pool[e].text);
    if (s_evt_pool[e].prog) free(s_evt_pool[e].prog);
    s_evt_pool[e].text = NULL;
    s_evt_pool[e].prog = NULL;
    s_evt_owner[e] = -1;
  }
  for (int g = 0; g < SKRED_POLY_GROUP_MAX; g++) s_pg_owner[g] = -1;
  for (int p = 0; p < SKRED_POLY_POOL_MAX; p++) s_pp_owner[p] = -1;
  for (int b = 0; b < DELAY_BUS_COUNT; b++) s_delay_owner[b] = -1;
  atomic_store_int(&s_ctr_init_done, 1);
}

static void ensure_init(void) {
  if (!atomic_load_int(&s_ctr_init_done)) {
    sk_containers_init();
  }
}

void sk_containers_free_all(void) {
  if (!atomic_load_int(&s_ctr_init_done)) return;
  for (int i = 0; i < SK_CONTAINER_MAX; i++) {
    if (s_containers[i].state != SK_CTR_FREE) {
      sk_container_free(i);
    }
  }
}

int sk_container_alloc(int id, int voices, int patterns, const char *name) {
  ensure_init();
  if (id < 0 || id >= SK_CONTAINER_MAX) return -1;
  if (voices < 0 || patterns < 0) return -1;
  int vmax = skred_global_engine.config.voice_max > 0 ? skred_global_engine.config.voice_max : VOICE_MAX_DEFAULT;
  if (vmax > VOICE_MAX_HARD_LIMIT) vmax = VOICE_MAX_HARD_LIMIT;
  if (voices > vmax || patterns > PATTERNS_MAX) return -1;

  sk_container_t *c = &s_containers[id];
  if (c->state != SK_CTR_FREE) return -1;

  /* Scan availability before claiming anything (transactional) */
  int v_found = 0;
  for (int pv = 0; pv < vmax && v_found < voices; pv++) {
    if (s_voice_owner[pv] < 0) v_found++;
  }
  if (v_found < voices) return -1;

  int p_found = 0;
  for (int pp = 0; pp < PATTERNS_MAX && p_found < patterns; pp++) {
    if (s_pattern_owner[pp] < 0) p_found++;
  }
  if (p_found < patterns) return -1;

  struct skode_vocab *vocab = skode_dict_vocab_create();
  if (!vocab) return -1;

  for (int v = 0; v < VOICE_MAX_HARD_LIMIT; v++) c->v_map[v] = -1;
  for (int p = 0; p < PATTERNS_MAX; p++) c->p_map[p] = -1;
  for (int w = 0; w < WAVE_TABLE_MAX; w++) c->w_map[w] = -1;
  for (int s = 0; s < SK_CTR_STREAM_MAX; s++) c->s_map[s] = -1;
  for (int sc = 0; sc < SK_CTR_SCENE_MAX; sc++) c->scene_map[sc] = -1;
  memset(c->var_bank, 0, sizeof(c->var_bank));
  c->active_scene = -1;
  c->pending_scene = -1;
  c->scene_stop_pending = 0;
  c->scene_loop_counter = 0;
  c->scene_apply_tick = UINT64_MAX;
  for (int l = 0; l < SCENE_LANES; l++) c->lane_pattern[l] = -1;

  /* Release and unregister all container-owned automation defs */
  for (int va = 0; va < SK_CTR_AUTO_MAX; va++) {
    int pa = c->auto_map[va];
    if (pa >= 0 && pa < SK_CTR_AUTO_MAX) {
      auto_registry_unregister((uint16_t)pa);
      skode_auto_source_set((uint16_t)pa, "");
      s_auto_owner[pa] = -1;
    }
    c->auto_map[va] = -1;
  }

  /* Release and free all container-owned event macro slots */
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

  /* Release and free all container-owned poly pools first, then poly groups */
  for (int vp = 0; vp < SKRED_POLY_POOL_MAX; vp++) {
    int pp = c->pp_map[vp];
    if (pp >= 0 && pp < SKRED_POLY_POOL_MAX) {
      skred_poly_free_pool(pp);
      s_pp_owner[pp] = -1;
    }
    c->pp_map[vp] = -1;
  }
  for (int vg = 0; vg < SKRED_POLY_GROUP_MAX; vg++) {
    int pg = c->pg_map[vg];
    if (pg >= 0 && pg < SKRED_POLY_GROUP_MAX) {
      skred_poly_free_group(pg);
      s_pg_owner[pg] = -1;
    }
    c->pg_map[vg] = -1;
  }

  /* Clear container-owned control responders, MIDI routes/bindings, and delay buses */
  skred_control_response_free_ctr(id);
#ifdef SKRED_MIDI_ENABLED
  skred_midi_route_free_ctr(id);
  skred_midi_binding_free_ctr(id);
#endif
  for (int b = 0; b < DELAY_BUS_COUNT; b++) {
    if (s_delay_owner[b] == id) {
      memset(delay_bus[b].buffer, 0, sizeof(delay_bus[b].buffer));
      memset(delay_bus[b].buffer_r, 0, sizeof(delay_bus[b].buffer_r));
      delay_bus[b].write = 0;
      delay_bus[b].write_r = 0;
      delay_bus[b].active = 0;
      delay_bus[b].idle_frames = 0;
      delay_bus[b].level = 0;
      s_delay_owner[b] = -1;
    }
  }

  int vi = 0;
  for (int pv = 0; pv < vmax && vi < voices; pv++) {
    if (s_voice_owner[pv] < 0) {
      s_voice_owner[pv] = (int8_t)id;
      c->v_map[vi++] = (int16_t)pv;
    }
  }

  int pi = 0;
  for (int pp = 0; pp < PATTERNS_MAX && pi < patterns; pp++) {
    if (s_pattern_owner[pp] < 0) {
      s_pattern_owner[pp] = (int8_t)id;
      c->p_map[pi++] = (int16_t)pp;
    }
  }

  c->id = id;
  c->generation++;
  if (c->generation == 0) c->generation = 1;
  c->voice_limit = (uint16_t)voices;
  c->voice_count = (uint16_t)voices;
  c->pattern_limit = (uint16_t)patterns;
  c->pattern_count = (uint16_t)patterns;
  c->vocab = vocab;
  c->gain_db = 0.0f;
  c->gain_linear = 1.0f;
  c->rate_scale = 1.0f;
  c->muted = 0;
  c->track_id = -1;
  if (name && name[0] != '\0') {
    snprintf(c->name, sizeof(c->name), "%s", name);
  } else {
    snprintf(c->name, sizeof(c->name), "ctr%d", id);
  }
  c->state = SK_CTR_ACTIVE;
  skred_control_rack_event(SKRED_CONTROL_EVENT_RACK_CHANGE, SAMPLE_COUNT_GET(),
    id, 0, SKRED_RACK_EVT_LOAD, (double)c->generation);
  return 0;
}

int sk_container_free(int id) {
  ensure_init();
  if (id < 0 || id >= SK_CONTAINER_MAX) return -1;
  sk_container_t *c = &s_containers[id];
  if (c->state == SK_CTR_FREE) return -1;

  c->state = SK_CTR_UNLOADING;
  c->generation++;
  if (c->generation == 0) c->generation = 1;
  skode_const_clear_scope(id);

  /* Stop and reset all container-owned patterns */
  for (int vp = 0; vp < (int)c->pattern_limit; vp++) {
    int pp = c->p_map[vp];
    if (pp >= 0 && pp < PATTERNS_MAX) {
      seq_state_set(pp, SEQ_STOPPED);
      pattern_reset(pp);
      s_pattern_owner[pp] = -1;
    }
    c->p_map[vp] = -1;
  }

  /* Silence and reset all container-owned voices */
  for (int vv = 0; vv < (int)c->voice_limit; vv++) {
    int pv = c->v_map[vv];
    if (pv >= 0 && pv < VOICE_MAX_HARD_LIMIT) {
      wave_reset(pv);
      if (SK_ENG_SV(&skred_global_engine).record) SK_ENG_SV(&skred_global_engine).record[pv] = 0;
      s_voice_owner[pv] = -1;
    }
    c->v_map[vv] = -1;
  }

  /* Release and free all container-owned user wave slots (>= 100) */
  for (int vw = SK_CTR_USER_WAVE_BASE; vw < WAVE_TABLE_MAX; vw++) {
    int pw = c->w_map[vw];
    if (pw >= SK_CTR_USER_WAVE_BASE && pw < WAVE_TABLE_MAX) {
      wave_free_one(pw);
      s_wave_owner[pw] = -1;
    }
    c->w_map[vw] = -1;
  }

  /* Release and free all container-owned streams & variables */
  for (int vs = 0; vs < SK_CTR_STREAM_MAX; vs++) {
    int ps = c->s_map[vs];
    if (ps >= 0 && ps < SK_CTR_STREAM_POOL_MAX) {
      if (s_stream_pool[ps].data) free(s_stream_pool[ps].data);
      memset(&s_stream_pool[ps], 0, sizeof(s_stream_pool[ps]));
      s_stream_owner[ps] = -1;
    }
    c->s_map[vs] = -1;
  }
  memset(c->var_bank, 0, sizeof(c->var_bank));

  /* Release and clear all container-owned scenes */
  for (int vs = 0; vs < SK_CTR_SCENE_MAX; vs++) {
    int ps = c->scene_map[vs];
    if (ps >= 0 && ps < SCENE_MAX) {
      for (int l = 0; l < SCENE_LANES; l++) skred_global_seq.scenes[ps].pattern[l] = -1;
      skred_global_seq.scenes[ps].next_scene = -1;
      skred_global_seq.scenes[ps].loop_count = 0;
      skred_global_seq.scenes[ps].text[0] = '\0';
      s_scene_owner[ps] = -1;
    }
    c->scene_map[vs] = -1;
  }
  c->active_scene = -1;
  c->pending_scene = -1;
  c->scene_stop_pending = 0;
  c->scene_loop_counter = 0;
  c->scene_apply_tick = UINT64_MAX;
  for (int l = 0; l < SCENE_LANES; l++) c->lane_pattern[l] = -1;

  /* Release and unregister all container-owned automation defs */
  for (int va = 0; va < SK_CTR_AUTO_MAX; va++) {
    int pa = c->auto_map[va];
    if (pa >= 0 && pa < SK_CTR_AUTO_MAX) {
      auto_registry_unregister((uint16_t)pa);
      skode_auto_source_set((uint16_t)pa, "");
      s_auto_owner[pa] = -1;
    }
    c->auto_map[va] = -1;
  }

  /* Release and free all container-owned event macro slots */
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

  /* Release and free all container-owned poly pools first, then poly groups */
  for (int vp = 0; vp < SKRED_POLY_POOL_MAX; vp++) {
    int pp = c->pp_map[vp];
    if (pp >= 0 && pp < SKRED_POLY_POOL_MAX) {
      skred_poly_free_pool(pp);
      s_pp_owner[pp] = -1;
    }
    c->pp_map[vp] = -1;
  }
  for (int vg = 0; vg < SKRED_POLY_GROUP_MAX; vg++) {
    int pg = c->pg_map[vg];
    if (pg >= 0 && pg < SKRED_POLY_GROUP_MAX) {
      skred_poly_free_group(pg);
      s_pg_owner[pg] = -1;
    }
    c->pg_map[vg] = -1;
  }

  /* Clear container-owned control responders, MIDI routes/bindings, and delay buses */
  skred_control_response_free_ctr(id);
#ifdef SKRED_MIDI_ENABLED
  skred_midi_route_free_ctr(id);
  skred_midi_binding_free_ctr(id);
#endif
  for (int b = 0; b < DELAY_BUS_COUNT; b++) {
    if (s_delay_owner[b] == id) {
      memset(delay_bus[b].buffer, 0, sizeof(delay_bus[b].buffer));
      memset(delay_bus[b].buffer_r, 0, sizeof(delay_bus[b].buffer_r));
      delay_bus[b].write = 0;
      delay_bus[b].write_r = 0;
      delay_bus[b].active = 0;
      delay_bus[b].idle_frames = 0;
      delay_bus[b].level = 0;
      s_delay_owner[b] = -1;
    }
  }

  if (c->vocab) {
    skode_dict_vocab_destroy(c->vocab);
    c->vocab = NULL;
  }

  c->voice_limit = 0;
  c->voice_count = 0;
  c->pattern_limit = 0;
  c->pattern_count = 0;
  c->name[0] = '\0';
  c->gain_db = 0.0f;
  c->gain_linear = 1.0f;
  c->rate_scale = 1.0f;
  c->muted = 0;
  c->track_id = -1;
  c->state = SK_CTR_FREE;
  skred_control_rack_event(SKRED_CONTROL_EVENT_RACK_CHANGE, SAMPLE_COUNT_GET(),
    id, 0, SKRED_RACK_EVT_UNLOAD, (double)c->generation);
  return 0;
}

int sk_container_valid(int id, uint32_t gen) {
  ensure_init();
  if (id < 0 || id >= SK_CONTAINER_MAX) return 0;
  const sk_container_t *c = &s_containers[id];
  return c->state == SK_CTR_ACTIVE && c->generation == gen;
}

const sk_container_t *sk_container_get(int id) {
  ensure_init();
  if (id < 0 || id >= SK_CONTAINER_MAX) return NULL;
  if (s_containers[id].state != SK_CTR_ACTIVE) return NULL;
  return &s_containers[id];
}

sk_container_t *sk_container_get_mut(int id) {
  ensure_init();
  if (id < 0 || id >= SK_CONTAINER_MAX) return NULL;
  if (s_containers[id].state != SK_CTR_ACTIVE) return NULL;
  return &s_containers[id];
}

int sk_container_owner_voice(int phys_v) {
  ensure_init();
  if (phys_v < 0 || phys_v >= VOICE_MAX_HARD_LIMIT) return -1;
  return (int)s_voice_owner[phys_v];
}

int sk_container_owner_pattern(int phys_p) {
  ensure_init();
  if (phys_p < 0 || phys_p >= PATTERNS_MAX) return -1;
  return (int)s_pattern_owner[phys_p];
}

int sk_container_owner_wave(int phys_w) {
  ensure_init();
  if (phys_w < 0 || phys_w >= WAVE_TABLE_MAX) return -1;
  return (int)s_wave_owner[phys_w];
}

int sk_container_owner_scene(int phys_s) {
  ensure_init();
  if (phys_s < 0 || phys_s >= SCENE_MAX) return -1;
  return (int)s_scene_owner[phys_s];
}

int sk_container_set_gain(int id, float gain_db) {
  ensure_init();
  if (id < 0 || id >= SK_CONTAINER_MAX) return -1;
  sk_container_t *c = &s_containers[id];
  if (c->state != SK_CTR_ACTIVE || !isfinite(gain_db)) return -1;
  if (gain_db < -60.0f) gain_db = -60.0f;
  if (gain_db > 12.0f) gain_db = 12.0f;
  c->gain_db = gain_db;
  c->gain_linear = (gain_db <= -60.0f) ? 0.0f : sk_db_to_linear(gain_db);
  skred_control_rack_event(SKRED_CONTROL_EVENT_RACK_CHANGE, SAMPLE_COUNT_GET(),
    id, 0, SKRED_RACK_EVT_GAIN, (double)gain_db);
  return 0;
}

int sk_container_set_mute(int id, int muted) {
  ensure_init();
  if (id < 0 || id >= SK_CONTAINER_MAX) return -1;
  sk_container_t *c = &s_containers[id];
  if (c->state != SK_CTR_ACTIVE) return -1;
  c->muted = muted ? 1 : 0;
  skred_control_rack_event(SKRED_CONTROL_EVENT_RACK_CHANGE, SAMPLE_COUNT_GET(),
    id, 0, SKRED_RACK_EVT_MUTE, (double)c->muted);
  return 0;
}

int sk_container_stop(int id) {
  ensure_init();
  if (id < 0 || id >= SK_CONTAINER_MAX) return -1;
  sk_container_t *c = &s_containers[id];
  if (c->state != SK_CTR_ACTIVE) return -1;
  for (int vp = 0; vp < (int)c->pattern_limit; vp++) {
    int pp = c->p_map[vp];
    if (pp >= 0 && pp < PATTERNS_MAX) {
      seq_state_set(pp, SEQ_STOPPED);
    }
  }
  return 0;
}

float sk_container_voice_gain(int phys_v) {
  if (phys_v < 0 || phys_v >= VOICE_MAX_HARD_LIMIT) return 1.0f;
  int owner = (int)s_voice_owner[phys_v];
  if (owner < 0 || owner >= SK_CONTAINER_MAX) return 1.0f;
  const sk_container_t *c = &s_containers[owner];
  if (c->state != SK_CTR_ACTIVE) return 0.0f;
  return c->muted ? 0.0f : c->gain_linear;
}

int sk_container_state_all_patterns(int ctr_id, int state, int locked) {
  ensure_init();
  if (ctr_id < 0 || ctr_id >= SK_CONTAINER_MAX) return -1;
  const sk_container_t *c = &s_containers[ctr_id];
  if (c->state != SK_CTR_ACTIVE) return -1;
  for (int vp = 0; vp < (int)c->pattern_limit; vp++) {
    int pp = c->p_map[vp];
    if (pp >= 0 && pp < PATTERNS_MAX) {
      if (locked) seq_state_set_locked(pp, state);
      else seq_state_set(pp, state);
    }
  }
  return 0;
}

int sk_container_xlat_voice(int ctr_id, int virt_v) {
  if (ctr_id < 0) return virt_v;
  if (ctr_id >= SK_CONTAINER_MAX || virt_v < 0 || virt_v >= VOICE_MAX_HARD_LIMIT) return -1;
  const sk_container_t *c = &s_containers[ctr_id];
  if (c->state != SK_CTR_ACTIVE || virt_v >= (int)c->voice_limit) return -1;
  return (int)c->v_map[virt_v];
}

int sk_container_xlat_pattern(int ctr_id, int virt_p) {
  if (ctr_id < 0) return virt_p;
  if (ctr_id >= SK_CONTAINER_MAX || virt_p < 0 || virt_p >= PATTERNS_MAX) return -1;
  const sk_container_t *c = &s_containers[ctr_id];
  if (c->state != SK_CTR_ACTIVE || virt_p >= (int)c->pattern_limit) return -1;
  return (int)c->p_map[virt_p];
}

int sk_container_xlat_wave(int ctr_id, int virt_w) {
  if (ctr_id < 0 || (virt_w >= 0 && virt_w < SK_CTR_USER_WAVE_BASE)) return virt_w;
  if (ctr_id >= SK_CONTAINER_MAX || virt_w < 0 || virt_w >= WAVE_TABLE_MAX) return -1;
  sk_container_t *c = &s_containers[ctr_id];
  if (c->state != SK_CTR_ACTIVE) return -1;
  if (c->w_map[virt_w] >= SK_CTR_USER_WAVE_BASE) {
    return (int)c->w_map[virt_w];
  }
  int wmax = skred_global_engine.config.wave_table_max > 0 ? skred_global_engine.config.wave_table_max : WAVE_TABLE_MAX;
  if (wmax > WAVE_TABLE_MAX) wmax = WAVE_TABLE_MAX;
  for (int pw = SK_CTR_USER_WAVE_BASE; pw < wmax; pw++) {
    if (s_wave_owner[pw] < 0) {
      s_wave_owner[pw] = (int8_t)ctr_id;
      c->w_map[virt_w] = (int16_t)pw;
      return pw;
    }
  }
  return -1;
}

int sk_container_xlat_scene(int ctr_id, int virt_s, int allocate) {
  if (ctr_id < 0) return virt_s;
  if (ctr_id >= SK_CONTAINER_MAX || virt_s < 0 || virt_s >= SK_CTR_SCENE_MAX) return -1;
  ensure_init();
  sk_container_t *c = &s_containers[ctr_id];
  if (c->state != SK_CTR_ACTIVE) return -1;
  if (c->scene_map[virt_s] >= 0) return (int)c->scene_map[virt_s];
  if (!allocate) return -1;
  for (int ps = 0; ps < SCENE_MAX; ps++) {
    if (s_scene_owner[ps] < 0) {
      s_scene_owner[ps] = (int8_t)ctr_id;
      c->scene_map[virt_s] = (int16_t)ps;
      return ps;
    }
  }
  return -1;
}

double *sk_container_var_bank(int ctr_id) {
  if (ctr_id < 0 || ctr_id >= SK_CONTAINER_MAX) return global_var;
  ensure_init();
  sk_container_t *c = &s_containers[ctr_id];
  if (c->state != SK_CTR_ACTIVE) return global_var;
  return c->var_bank;
}

void *sk_container_stream_get(int ctr_id, int virt_s, int allocate) {
  if (virt_s < 0 || virt_s >= SK_CTR_STREAM_MAX) return NULL;
  if (ctr_id < 0) return &global_stream[virt_s];
  if (ctr_id >= SK_CONTAINER_MAX) return NULL;
  ensure_init();
  sk_container_t *c = &s_containers[ctr_id];
  if (c->state != SK_CTR_ACTIVE) return NULL;
  int ps = c->s_map[virt_s];
  if (ps >= 0 && ps < SK_CTR_STREAM_POOL_MAX) return &s_stream_pool[ps];
  if (!allocate) return NULL;
  for (int i = 0; i < SK_CTR_STREAM_POOL_MAX; i++) {
    if (s_stream_owner[i] < 0) {
      s_stream_owner[i] = (int8_t)ctr_id;
      c->s_map[virt_s] = (int16_t)i;
      memset(&s_stream_pool[i], 0, sizeof(s_stream_pool[i]));
      return &s_stream_pool[i];
    }
  }
  return NULL;
}

int sk_container_xlat_auto(int ctr_id, int virt_def, int allocate) {
  if (ctr_id < 0 || virt_def < 0 || virt_def >= SK_CTR_AUTO_MAX) return virt_def;
  if (ctr_id >= SK_CONTAINER_MAX) return -1;
  ensure_init();
  sk_container_t *c = &s_containers[ctr_id];
  if (c->state != SK_CTR_ACTIVE) return -1;
  if (c->auto_map[virt_def] >= 0) return (int)c->auto_map[virt_def];
  if (!allocate) return -1;
  /* Start at 1 when virt_def > 0 so slot 1 remains natural for globals/def? */
  int start = (virt_def > 0) ? 1 : 0;
  for (int pa = start; pa < SK_CTR_AUTO_MAX; pa++) {
    if (s_auto_owner[pa] < 0) {
      s_auto_owner[pa] = (int8_t)ctr_id;
      c->auto_map[virt_def] = (int16_t)pa;
      return pa;
    }
  }
  for (int pa = 0; pa < start; pa++) {
    if (s_auto_owner[pa] < 0) {
      s_auto_owner[pa] = (int8_t)ctr_id;
      c->auto_map[virt_def] = (int16_t)pa;
      return pa;
    }
  }
  return -1;
}

static int evt_slot_ensure(int ctr_id, int virt_idx, int allocate) {
  if (ctr_id < 0 || ctr_id >= SK_CONTAINER_MAX) return -1;
  if (virt_idx < 0 || virt_idx >= SK_CTR_EVT_MAX) return -1;
  ensure_init();
  sk_container_t *c = &s_containers[ctr_id];
  if (c->state != SK_CTR_ACTIVE) return -1;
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

int sk_container_owner_poly_group(int phys_g) {
  ensure_init();
  if (phys_g < 0 || phys_g >= SKRED_POLY_GROUP_MAX) return -1;
  return (int)s_pg_owner[phys_g];
}

int sk_container_owner_poly_pool(int phys_p) {
  ensure_init();
  if (phys_p < 0 || phys_p >= SKRED_POLY_POOL_MAX) return -1;
  return (int)s_pp_owner[phys_p];
}

int sk_container_xlat_poly_group(int ctr_id, int virt_g, int allocate) {
  if (ctr_id < 0) return virt_g;
  if (ctr_id >= SK_CONTAINER_MAX || virt_g < 0 || virt_g >= SKRED_POLY_GROUP_MAX) return -1;
  ensure_init();
  sk_container_t *c = &s_containers[ctr_id];
  if (c->state != SK_CTR_ACTIVE) return -1;
  if (c->pg_map[virt_g] >= 0) return (int)c->pg_map[virt_g];
  if (!allocate) return -1;
  for (int pg = 0; pg < SKRED_POLY_GROUP_MAX; pg++) {
    if (s_pg_owner[pg] < 0) {
      s_pg_owner[pg] = (int8_t)ctr_id;
      c->pg_map[virt_g] = (int16_t)pg;
      return pg;
    }
  }
  return -1;
}

int sk_container_xlat_poly_pool(int ctr_id, int virt_p, int allocate) {
  if (ctr_id < 0) return virt_p;
  if (ctr_id >= SK_CONTAINER_MAX || virt_p < 0 || virt_p >= SKRED_POLY_POOL_MAX) return -1;
  ensure_init();
  sk_container_t *c = &s_containers[ctr_id];
  if (c->state != SK_CTR_ACTIVE) return -1;
  if (c->pp_map[virt_p] >= 0) return (int)c->pp_map[virt_p];
  if (!allocate) return -1;
  for (int pp = 0; pp < SKRED_POLY_POOL_MAX; pp++) {
    if (s_pp_owner[pp] < 0) {
      s_pp_owner[pp] = (int8_t)ctr_id;
      c->pp_map[virt_p] = (int16_t)pp;
      return pp;
    }
  }
  return -1;
}

int sk_container_set_track(int id, int track_id) {
  sk_container_t *c = sk_container_get_mut(id);
  if (!c) return -1;
  if (track_id < -1 || track_id > RECORD_TRACK_MAX) return -1;
  c->track_id = (track_id > 0) ? track_id : -1;
  int rec_val = (track_id > 0) ? track_id : 0;
  if (SK_ENG_SV(&skred_global_engine).record) {
    for (int vv = 0; vv < (int)c->voice_limit; vv++) {
      int pv = c->v_map[vv];
      if (pv >= 0 && pv < VOICE_MAX_HARD_LIMIT) {
        SK_ENG_SV(&skred_global_engine).record[pv] = rec_val;
      }
    }
  }
  skred_control_rack_event(SKRED_CONTROL_EVENT_RACK_CHANGE, SAMPLE_COUNT_GET(),
    id, 0, SKRED_RACK_EVT_TRACK, (double)c->track_id);
  return 0;
}

int sk_container_claim_delay(int ctr_id, int bus) {
  if (!sk_container_get(ctr_id)) return -1;
  if (bus == -1) {
    for (int b = 0; b < DELAY_BUS_COUNT; b++) {
      if (s_delay_owner[b] == ctr_id) s_delay_owner[b] = -1;
    }
    return 0;
  }
  if (bus < 0 || bus >= DELAY_BUS_COUNT) return -1;
  if (s_delay_owner[bus] >= 0 && s_delay_owner[bus] != ctr_id) return -1;
  s_delay_owner[bus] = (int8_t)ctr_id;
  return 0;
}

int sk_container_owner_delay(int bus) {
  ensure_init();
  if (bus < 0 || bus >= DELAY_BUS_COUNT) return -1;
  return (int)s_delay_owner[bus];
}

int sk_container_set_rate_scale(int id, float scale) {
  sk_container_t *c = sk_container_get_mut(id);
  if (!c || !isfinite(scale) || scale <= 0.0f) return -1;
  c->rate_scale = scale;
  skred_control_rack_event(SKRED_CONTROL_EVENT_RACK_CHANGE, SAMPLE_COUNT_GET(),
    id, 0, SKRED_RACK_EVT_RATE, (double)scale);
  return 0;
}

float sk_container_rate_scale(int id) {
  if (id < 0 || id >= SK_CONTAINER_MAX) return 1.0f;
  const sk_container_t *c = &s_containers[id];
  if (c->state != SK_CTR_ACTIVE || c->rate_scale <= 0.0f) return 1.0f;
  return c->rate_scale;
}
