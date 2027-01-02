#include "seq-internal.h"
#include "container.h"
#include "synth.h"

#include <stdint.h>

typedef struct {
  int defined;
  int16_t scene[SK_SONG_CTRS_MAX];
  int repeats;
  int next_step;
} sk_song_step_t;

static sk_song_step_t s_song_steps[SK_SONG_STEPS_MAX];
static int s_song_active_step = -1;
static int s_song_pending_step = -1;
static int s_song_loop_counter = 0;
static uint64_t s_song_apply_tick = UINT64_MAX;

static void seq_scene_apply_ctr_locked(int ctr_id, int virt_scene, uint64_t now) {
  if (ctr_id < 0) {
    seq_scene_now_ctx(seq_active_get(), virt_scene);
    return;
  }
  sk_container_t *c = sk_container_get_mut(ctr_id);
  if (!c) return;
  int ps = sk_container_xlat_scene(ctr_id, virt_scene, 0);
  if (ps < 0 || ps >= SCENE_MAX) return;
  seq_scene_t *sc = &seq_active_get()->scenes[ps];
  for (int lane = 0; lane < SCENE_LANES; lane++) {
    int old_pat = c->lane_pattern[lane];
    int new_pat = sc->pattern[lane];
    if (old_pat != new_pat) {
      if (old_pat >= 0 && old_pat < PATTERNS_MAX) {
        seq_state_set_locked_ctx(seq_active_get(), old_pat, SEQ_STOPPED);
      }
      if (new_pat >= 0 && new_pat < PATTERNS_MAX) {
        seq_state_set_locked_ctx(seq_active_get(), new_pat, SEQ_RUNNING);
        if (seq_active_get()->pattern_rate[new_pat] > 0.0f ||
            seq_active_get()->pattern_hz[new_pat] > 0.0f ||
            seq_active_get()->pattern_swing[new_pat] > 50.0f) {
          seq_pattern_clock_reset_locked(new_pat, now);
        }
      }
      c->lane_pattern[lane] = new_pat;
    }
  }
  c->active_scene = virt_scene;
  c->pending_scene = -1;
  c->scene_loop_counter = 0;
  c->scene_apply_tick = seq_master_tick_get();
  seq_emit_rack_event(SKRED_CONTROL_EVENT_RACK_SCENE_CHANGE, now,
    ctr_id, virt_scene, -1, 0.0);
}

static void seq_song_apply_locked(int step, uint64_t now) {
  if (step < 0 || step >= SK_SONG_STEPS_MAX || !s_song_steps[step].defined) return;
  const sk_song_step_t *st = &s_song_steps[step];
  for (int cid = 0; cid < SK_SONG_CTRS_MAX; cid++) {
    int target = st->scene[cid];
    if (target == -1) continue;
    sk_container_t *c = sk_container_get_mut(cid);
    if (!c) continue;
    if (target == -2) {
      for (int vp = 0; vp < (int)c->pattern_limit; vp++) {
        int pp = c->p_map[vp];
        if (pp >= 0 && pp < PATTERNS_MAX) seq_state_set_locked_ctx(seq_active_get(), pp, SEQ_STOPPED);
      }
      c->active_scene = -1;
      c->pending_scene = -1;
      c->scene_stop_pending = 0;
      c->scene_loop_counter = 0;
      for (int l = 0; l < SCENE_LANES; l++) c->lane_pattern[l] = -1;
      seq_emit_rack_event(SKRED_CONTROL_EVENT_RACK_SCENE_CHANGE, now,
        cid, -1, -1, 0.0);
    } else if (target >= 0) {
      c->scene_stop_pending = 0;
      seq_scene_apply_ctr_locked(cid, target, now);
    }
  }
  s_song_active_step = step;
  s_song_pending_step = -1;
  s_song_loop_counter = 0;
  s_song_apply_tick = seq_master_tick_get();
  seq_emit_rack_event(SKRED_CONTROL_EVENT_SONG_CHANGE, now,
    step, step, -1, 0.0);
}

static void seq_tick_container_scenes_locked(uint64_t now) {
  uint64_t mt = seq_master_tick_get();
  for (int cid = 0; cid < SK_CONTAINER_MAX; cid++) {
    sk_container_t *c = sk_container_get_mut(cid);
    if (!c) continue;
    int ps_active = (c->active_scene >= 0) ? sk_container_xlat_scene(cid, c->active_scene, 0) : -1;
    int has_chain = (ps_active >= 0 && ps_active < SCENE_MAX &&
                     (seq_active_get()->scenes[ps_active].next_scene >= 0 || seq_active_get()->scenes[ps_active].loop_count > 0));
    if (!c->scene_stop_pending && c->pending_scene < 0 && !has_chain) continue;

    int ref_p = -1;
    for (int l = 0; l < SCENE_LANES; l++) {
      int lp = c->lane_pattern[l];
      if (lp >= 0 && lp < PATTERNS_MAX && seq_active_get()->state[lp] == SEQ_RUNNING && seq_active_get()->pattern_length[lp] > 0) {
        ref_p = lp;
        break;
      }
    }
    int trigger = (ref_p >= 0) ? seq_downbeat_for_pattern(ref_p) : ((mt % 16) == 0);
    if (!trigger) continue;

    if (c->scene_stop_pending) {
      for (int vp = 0; vp < (int)c->pattern_limit; vp++) {
        int pp = c->p_map[vp];
        if (pp >= 0 && pp < PATTERNS_MAX) seq_state_set_locked_ctx(seq_active_get(), pp, SEQ_STOPPED);
      }
      c->active_scene = -1;
      c->pending_scene = -1;
      c->scene_loop_counter = 0;
      c->scene_stop_pending = 0;
      for (int l = 0; l < SCENE_LANES; l++) c->lane_pattern[l] = -1;
      seq_emit_rack_event(SKRED_CONTROL_EVENT_RACK_SCENE_CHANGE, now,
        cid, -1, -1, 0.0);
    } else if (c->pending_scene >= 0) {
      seq_scene_apply_ctr_locked(cid, c->pending_scene, now);
    } else if (has_chain && c->scene_apply_tick != mt) {
      c->scene_loop_counter++;
      if (c->scene_loop_counter >= seq_active_get()->scenes[ps_active].loop_count) {
        if (seq_active_get()->scenes[ps_active].next_scene >= 0) {
          seq_scene_apply_ctr_locked(cid, seq_active_get()->scenes[ps_active].next_scene, now);
        } else {
          for (int vp = 0; vp < (int)c->pattern_limit; vp++) {
            int pp = c->p_map[vp];
            if (pp >= 0 && pp < PATTERNS_MAX) seq_state_set_locked_ctx(seq_active_get(), pp, SEQ_STOPPED);
          }
          c->active_scene = -1;
          c->pending_scene = -1;
          c->scene_loop_counter = 0;
          for (int l = 0; l < SCENE_LANES; l++) c->lane_pattern[l] = -1;
          seq_emit_rack_event(SKRED_CONTROL_EVENT_RACK_SCENE_CHANGE, now,
            cid, -1, -1, 0.0);
        }
      }
    }
  }

  if (s_song_pending_step >= 0 ||
      (s_song_active_step >= 0 && s_song_steps[s_song_active_step].repeats > 0)) {
    int mp = seq_master_pattern_get();
    int song_trigger = (mp >= 0 && seq_active_get()->state[mp] == SEQ_RUNNING)
      ? seq_downbeat_for_pattern(mp)
      : ((mt % 16) == 0);
    if (song_trigger) {
      if (s_song_pending_step >= 0) {
        seq_song_apply_locked(s_song_pending_step, now);
      } else if (s_song_active_step >= 0 && s_song_apply_tick != mt) {
        sk_song_step_t *st = &s_song_steps[s_song_active_step];
        s_song_loop_counter++;
        if (s_song_loop_counter >= st->repeats) {
          if (st->next_step >= 0) {
            seq_song_apply_locked(st->next_step, now);
          } else {
            s_song_active_step = -1;
            s_song_pending_step = -1;
            s_song_loop_counter = 0;
            seq_emit_rack_event(SKRED_CONTROL_EVENT_SONG_CHANGE, now,
              -1, -1, -1, 0.0);
          }
        }
      }
    }
  }
}

void seq_scene_define_ctr(int ctr_id, int scene_id, const int *patterns, int count) {
  if (ctr_id < 0) { seq_scene_define(scene_id, patterns, count); return; }
  int ps = sk_container_xlat_scene(ctr_id, scene_id, 1);
  if (ps < 0) return;
  seq_edit_lock();
  for (int l = 0; l < SCENE_LANES; l++) {
    int vp = (patterns && l < count) ? patterns[l] : -1;
    seq_active_get()->scenes[ps].pattern[l] = (vp >= 0) ? sk_container_xlat_pattern(ctr_id, vp) : -1;
  }
  seq_edit_unlock();
}

void seq_scene_cue_ctr(int ctr_id, int scene_id) {
  if (ctr_id < 0) { seq_scene_cue(scene_id); return; }
  sk_container_t *c = sk_container_get_mut(ctr_id);
  if (!c) return;
  int emitted = 0;
  seq_edit_lock();
  if (scene_id == -1) {
    c->scene_stop_pending = 1;
    c->pending_scene = -1;
    emitted = 1;
  } else if (sk_container_xlat_scene(ctr_id, scene_id, 0) >= 0) {
    c->pending_scene = scene_id;
    c->scene_stop_pending = 0;
    emitted = 1;
  }
  seq_edit_unlock();
  if (emitted) {
    seq_emit_rack_event(SKRED_CONTROL_EVENT_RACK_SCENE_CUE, SAMPLE_COUNT_GET(),
      ctr_id, scene_id, -1, 0.0);
  }
}

void seq_scene_now_ctr(int ctr_id, int scene_id) {
  if (ctr_id < 0) { seq_scene_now_ctx(seq_active_get(), scene_id); return; }
  sk_container_t *c = sk_container_get_mut(ctr_id);
  if (!c || scene_id < 0) return;
  seq_edit_lock();
  c->scene_stop_pending = 0;
  seq_scene_apply_ctr_locked(ctr_id, scene_id, SAMPLE_COUNT_GET());
  seq_edit_unlock();
}

void seq_scene_stop_ctr(int ctr_id) {
  if (ctr_id < 0) { seq_scene_stop(); return; }
  sk_container_t *c = sk_container_get_mut(ctr_id);
  if (!c) return;
  seq_edit_lock();
  c->active_scene = -1;
  c->pending_scene = -1;
  c->scene_loop_counter = 0;
  c->scene_stop_pending = 0;
  for (int l = 0; l < SCENE_LANES; l++) c->lane_pattern[l] = -1;
  seq_edit_unlock();
  seq_emit_rack_event(SKRED_CONTROL_EVENT_RACK_SCENE_CHANGE, SAMPLE_COUNT_GET(),
    ctr_id, -1, -1, 0.0);
}

void seq_scene_stop_cue_ctr(int ctr_id) {
  if (ctr_id < 0) { seq_scene_stop_cue(); return; }
  sk_container_t *c = sk_container_get_mut(ctr_id);
  if (!c) return;
  seq_edit_lock();
  c->scene_stop_pending = 1;
  c->pending_scene = -1;
  seq_edit_unlock();
  seq_emit_rack_event(SKRED_CONTROL_EVENT_RACK_SCENE_CUE, SAMPLE_COUNT_GET(),
    ctr_id, -1, -1, 0.0);
}

void seq_scene_pause_ctr(int ctr_id) {
  if (ctr_id < 0) { seq_scene_pause(); return; }
  const sk_container_t *c = sk_container_get(ctr_id);
  if (!c) return;
  seq_edit_lock();
  for (int vp = 0; vp < (int)c->pattern_limit; vp++) {
    int pp = c->p_map[vp];
    if (pp >= 0 && pp < PATTERNS_MAX && seq_active_get()->state[pp] == SEQ_RUNNING) {
      seq_state_set_locked_ctx(seq_active_get(), pp, SEQ_PAUSED);
    }
  }
  seq_edit_unlock();
}

void seq_scene_resume_ctr(int ctr_id) {
  if (ctr_id < 0) { seq_scene_resume(); return; }
  const sk_container_t *c = sk_container_get(ctr_id);
  if (!c) return;
  seq_edit_lock();
  for (int vp = 0; vp < (int)c->pattern_limit; vp++) {
    int pp = c->p_map[vp];
    if (pp >= 0 && pp < PATTERNS_MAX && seq_active_get()->state[pp] == SEQ_PAUSED) {
      seq_state_set_locked_ctx(seq_active_get(), pp, 3);
    }
  }
  seq_edit_unlock();
}

void seq_scene_copy_ctr(int ctr_id, int src, int dst) {
  if (ctr_id < 0) { seq_scene_copy(src, dst); return; }
  if (src == dst) return;
  int ps_src = sk_container_xlat_scene(ctr_id, src, 0);
  int ps_dst = sk_container_xlat_scene(ctr_id, dst, 1);
  if (ps_src < 0 || ps_dst < 0) return;
  seq_edit_lock();
  seq_active_get()->scenes[ps_dst] = seq_active_get()->scenes[ps_src];
  seq_edit_unlock();
}

void seq_scene_chain_ctr(int ctr_id, int scene_id, int repeats, int next_scene_id) {
  if (ctr_id < 0) { seq_scene_chain(scene_id, repeats, next_scene_id); return; }
  int ps = sk_container_xlat_scene(ctr_id, scene_id, 1);
  if (ps < 0) return;
  seq_edit_lock();
  seq_active_get()->scenes[ps].loop_count = repeats > 0 ? repeats : 0;
  seq_active_get()->scenes[ps].next_scene = (next_scene_id >= 0 && next_scene_id < SK_CTR_SCENE_MAX) ? next_scene_id : -1;
  seq_edit_unlock();
}

int seq_scene_next_get_ctr(int ctr_id, int scene_id) {
  if (ctr_id < 0) return seq_scene_next_get(scene_id);
  int ps = sk_container_xlat_scene(ctr_id, scene_id, 0);
  return (ps >= 0) ? seq_active_get()->scenes[ps].next_scene : -1;
}

int seq_scene_loops_get_ctr(int ctr_id, int scene_id) {
  if (ctr_id < 0) return seq_scene_loops_get(scene_id);
  int ps = sk_container_xlat_scene(ctr_id, scene_id, 0);
  return (ps >= 0) ? seq_active_get()->scenes[ps].loop_count : 0;
}

int seq_scene_active_get_ctr(int ctr_id) {
  if (ctr_id < 0) return seq_scene_active_get();
  const sk_container_t *c = sk_container_get(ctr_id);
  return c ? c->active_scene : -1;
}

int seq_scene_pending_get_ctr(int ctr_id) {
  if (ctr_id < 0) return seq_scene_pending_get();
  const sk_container_t *c = sk_container_get(ctr_id);
  if (!c) return -1;
  return c->scene_stop_pending ? -1 : c->pending_scene;
}

int seq_scene_pattern_get_ctr(int ctr_id, int scene_id, int lane) {
  if (ctr_id < 0) return seq_scene_pattern_get(scene_id, lane);
  if (lane < 0 || lane >= SCENE_LANES) return -1;
  int ps = sk_container_xlat_scene(ctr_id, scene_id, 0);
  if (ps < 0) return -1;
  int pp = seq_active_get()->scenes[ps].pattern[lane];
  if (pp < 0) return -1;
  const sk_container_t *c = sk_container_get(ctr_id);
  if (!c) return -1;
  for (int vp = 0; vp < (int)c->pattern_limit; vp++) {
    if (c->p_map[vp] == pp) return vp;
  }
  return -1;
}

void seq_scene_text_set_ctr(int ctr_id, int scene_id, const char *text) {
  if (ctr_id < 0) { seq_scene_text_set(scene_id, text); return; }
  int ps = sk_container_xlat_scene(ctr_id, scene_id, 1);
  if (ps < 0) return;
  seq_scene_text_set(ps, text);
}

const char *seq_scene_text_get_ctr(int ctr_id, int scene_id) {
  if (ctr_id < 0) return seq_scene_text_get(scene_id);
  int ps = sk_container_xlat_scene(ctr_id, scene_id, 0);
  return (ps >= 0) ? seq_scene_text_get(ps) : "";
}

void seq_song_reset(void) {
  seq_edit_lock();
  for (int i = 0; i < SK_SONG_STEPS_MAX; i++) {
    s_song_steps[i].defined = 0;
    s_song_steps[i].repeats = 0;
    s_song_steps[i].next_step = -1;
    for (int c = 0; c < SK_SONG_CTRS_MAX; c++) s_song_steps[i].scene[c] = -1;
  }
  s_song_active_step = -1;
  s_song_pending_step = -1;
  s_song_loop_counter = 0;
  s_song_apply_tick = UINT64_MAX;
  seq_edit_unlock();
}

int seq_song_step_set(int step, int ctr_id, int virt_scene) {
  if (step < 0 || step >= SK_SONG_STEPS_MAX || ctr_id < 0 || ctr_id >= SK_SONG_CTRS_MAX) return -1;
  seq_edit_lock();
  if (!s_song_steps[step].defined) {
    s_song_steps[step].defined = 1;
    s_song_steps[step].repeats = 0;
    s_song_steps[step].next_step = -1;
    for (int c = 0; c < SK_SONG_CTRS_MAX; c++) s_song_steps[step].scene[c] = -1;
  }
  s_song_steps[step].scene[ctr_id] = (int16_t)virt_scene;
  seq_edit_unlock();
  return 0;
}

int seq_song_chain(int step, int repeats, int next_step) {
  if (step < 0 || step >= SK_SONG_STEPS_MAX) return -1;
  seq_edit_lock();
  if (!s_song_steps[step].defined) {
    s_song_steps[step].defined = 1;
    for (int c = 0; c < SK_SONG_CTRS_MAX; c++) s_song_steps[step].scene[c] = -1;
  }
  s_song_steps[step].repeats = repeats > 0 ? repeats : 0;
  s_song_steps[step].next_step = (next_step >= 0 && next_step < SK_SONG_STEPS_MAX) ? next_step : -1;
  seq_edit_unlock();
  return 0;
}

int seq_song_now(int step) {
  if (step < 0 || step >= SK_SONG_STEPS_MAX || !s_song_steps[step].defined) return -1;
  seq_edit_lock();
  seq_song_apply_locked(step, SAMPLE_COUNT_GET());
  seq_edit_unlock();
  return 0;
}

int seq_song_cue(int step) {
  if (step < 0 || step >= SK_SONG_STEPS_MAX || !s_song_steps[step].defined) return -1;
  seq_edit_lock();
  s_song_pending_step = step;
  seq_edit_unlock();
  seq_emit_rack_event(SKRED_CONTROL_EVENT_SONG_CUE, SAMPLE_COUNT_GET(),
    step, step, -1, 0.0);
  return 0;
}

void seq_song_stop(void) {
  uint64_t now = SAMPLE_COUNT_GET();
  seq_edit_lock();
  s_song_active_step = -1;
  s_song_pending_step = -1;
  s_song_loop_counter = 0;
  for (int cid = 0; cid < SK_CONTAINER_MAX; cid++) {
    sk_container_t *c = sk_container_get_mut(cid);
    if (!c) continue;
    for (int vp = 0; vp < (int)c->pattern_limit; vp++) {
      int pp = c->p_map[vp];
      if (pp >= 0 && pp < PATTERNS_MAX) seq_state_set_locked_ctx(seq_active_get(), pp, SEQ_STOPPED);
    }
    c->active_scene = -1;
    c->pending_scene = -1;
    c->scene_stop_pending = 0;
    c->scene_loop_counter = 0;
    for (int l = 0; l < SCENE_LANES; l++) c->lane_pattern[l] = -1;
    seq_emit_rack_event(SKRED_CONTROL_EVENT_RACK_SCENE_CHANGE, now,
      cid, -1, -1, 0.0);
  }
  seq_edit_unlock();
  seq_emit_rack_event(SKRED_CONTROL_EVENT_SONG_CHANGE, now,
    -1, -1, -1, 0.0);
}

int seq_song_active_get(void) { return s_song_active_step; }
int seq_song_pending_get(void) { return s_song_pending_step; }
int seq_song_step_scene_get(int step, int ctr_id) {
  if (step < 0 || step >= SK_SONG_STEPS_MAX || ctr_id < 0 || ctr_id >= SK_SONG_CTRS_MAX) return -1;
  return s_song_steps[step].defined ? (int)s_song_steps[step].scene[ctr_id] : -1;
}
int seq_song_step_repeats_get(int step) {
  if (step < 0 || step >= SK_SONG_STEPS_MAX) return 0;
  return s_song_steps[step].repeats;
}
int seq_song_step_next_get(int step) {
  if (step < 0 || step >= SK_SONG_STEPS_MAX) return -1;
  return s_song_steps[step].next_step;
}

void seq_arranger_init(void) {
  seq_arranger_hooks_set(seq_tick_container_scenes_locked, seq_song_reset);
}
