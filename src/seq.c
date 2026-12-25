#include "synth-types.h"
#include "synth.h"
#include "seq.h"
#include "container.h"

extern double global_var[ANDS_VAR_MAX];
extern double skode_stream_pull_ctr(int ctr_id, int n);
#include "control-events.h"

#include "skqueue.h"
#include "portable_atomic.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#include "portable_win.h"
#endif

int requested_seq_frames_per_callback = SEQ_FRAMES_PER_CALLBACK;
int seq_frames_per_callback = 0;

#include <stdlib.h>
#include <string.h>

typedef struct {
    char *source;
    event_program_t *program;
} seq_step_t;

typedef struct {
    seq_step_t *steps;
    int capacity;
} seq_pattern_storage_t;

typedef struct {
    int capacity;
    seq_step_t steps[];
} seq_step_snapshot_t;

typedef struct {
    void *ptr;
    uint64_t wait_epoch;
} seq_retire_entry_t;

#define SEQ_RETIRE_CAP (4096)

static seq_pattern_storage_t seq_storage[PATTERNS_MAX];
static atomic_uint64_t seq_published[PATTERNS_MAX];
static atomic_uint64_t seq_audio_epoch;
static seq_retire_entry_t seq_retire_buf[SEQ_RETIRE_CAP];
static int seq_retire_count = 0;
static const event_program_t empty_program = {0};

static void seq_reclaim_retired_locked(void) {
    uint64_t cur = atomic_load_uint64(&seq_audio_epoch);
    int keep = 0;
    for (int i = 0; i < seq_retire_count; i++) {
        if ((cur & 1ULL) == 0 || cur != seq_retire_buf[i].wait_epoch) {
            free(seq_retire_buf[i].ptr);
        } else {
            seq_retire_buf[keep++] = seq_retire_buf[i];
        }
    }
    seq_retire_count = keep;
}

static void seq_retire_ptr_locked(void *ptr) {
    if (!ptr) return;
    uint64_t e = atomic_load_uint64(&seq_audio_epoch);
    if ((e & 1ULL) == 0) {
        free(ptr);
        return;
    }
    seq_reclaim_retired_locked();
    if (seq_retire_count >= SEQ_RETIRE_CAP) {
        while (atomic_load_uint64(&seq_audio_epoch) == e) {
            /* wait for current audio callback tick to exit do_pattern */
        }
        seq_reclaim_retired_locked();
    }
    if (seq_retire_count < SEQ_RETIRE_CAP) {
        seq_retire_buf[seq_retire_count++] = (seq_retire_entry_t){
            .ptr = ptr,
            .wait_epoch = e
        };
    } else {
        free(ptr);
    }
}

static void seq_publish_pattern_locked(int pattern) {
    if (pattern < 0 || pattern >= PATTERNS_MAX) return;
    seq_pattern_storage_t *st = &seq_storage[pattern];
    seq_step_snapshot_t *new_snap = NULL;
    if (st->capacity > 0 && st->steps) {
        size_t sz = sizeof(seq_step_snapshot_t) + (size_t)st->capacity * sizeof(seq_step_t);
        new_snap = malloc(sz);
        if (new_snap) {
            new_snap->capacity = st->capacity;
            memcpy(new_snap->steps, st->steps, (size_t)st->capacity * sizeof(seq_step_t));
        }
    }
    seq_step_snapshot_t *old_snap =
        (seq_step_snapshot_t *)(uintptr_t)atomic_load_uint64(&seq_published[pattern]);
    atomic_store_uint64(&seq_published[pattern], (uint64_t)(uintptr_t)new_snap);
    seq_retire_ptr_locked(old_snap);
}

const char *seq_step_source(int pattern, int step) {
    if (pattern < 0 || pattern >= PATTERNS_MAX || step < 0 || step >= seq_pattern_length[pattern]) {
        return "";
    }
    seq_step_snapshot_t *snap =
        (seq_step_snapshot_t *)(uintptr_t)atomic_load_uint64(&seq_published[pattern]);
    if (!snap || step >= snap->capacity) return "";
    const char *s = snap->steps[step].source;
    return s ? s : "";
}

const event_program_t *seq_step_program(int pattern, int step) {
    if (pattern < 0 || pattern >= PATTERNS_MAX || step < 0 || step >= seq_pattern_length[pattern]) {
        return &empty_program;
    }
    seq_step_snapshot_t *snap =
        (seq_step_snapshot_t *)(uintptr_t)atomic_load_uint64(&seq_published[pattern]);
    if (!snap || step >= snap->capacity) return &empty_program;
    event_program_t *p = snap->steps[step].program;
    return p ? p : &empty_program;
}

char *seq_step_get(int pattern, int step) {
    return (char *)seq_step_source(pattern, step);
}

int seq_pattern_length[PATTERNS_MAX] = {0};
int seq_explicit_length[PATTERNS_MAX] = {0};
float seq_pattern_rate[PATTERNS_MAX] = {0.0f};
float seq_pattern_hz[PATTERNS_MAX] = {0.0f};
static uint64_t seq_pattern_start_sample[PATTERNS_MAX] = {0};
static uint64_t seq_pattern_step_count[PATTERNS_MAX] = {0};

seq_scene_t seq_scenes[SCENE_MAX];
int seq_active_scene = -1;
int seq_pending_scene = -1;
int seq_scene_stop_pending = 0;
int seq_lane_pattern[SCENE_LANES];
int seq_scene_loop_counter = 0;

int scope_pattern_pointer = 0;
int seq_pointer[PATTERNS_MAX] = {0};  // read-only derived value, kept for external inspection
int seq_current_pattern = -1;
int seq_state[PATTERNS_MAX] = {0};
int seq_pending_state[PATTERNS_MAX] = {0};
int seq_modulo[PATTERNS_MAX] = {0};
int seq_mute[PATTERNS_MAX] = {0};
int seq_control_events[PATTERNS_MAX] = {0};
static atomic_int_t seq_generation[PATTERNS_MAX];
static simple_mutex_t seq_edit_mutex;
static int seq_edit_mutex_ready = 0;
static int seq_pattern_limit = 0;

static inline void seq_touch_pattern_locked(int p) {
  if (p >= 0 && p < PATTERNS_MAX && p + 1 > seq_pattern_limit) {
    seq_pattern_limit = p + 1;
  }
}

text_t seq_text[PATTERNS_MAX] = {{0}};

// Per-pattern offset applied to the master clock when deriving step position:
//   step = ((master_tick / modulo) - seq_offset[p]) % length
// Normally zero. seq_step_goto() writes this to force a specific step next tick.
static int64_t seq_offset[PATTERNS_MAX];

// Master clock tick — ever-incrementing, never reset unless seq_rewind() is called.
// All pattern positions are derived from this value so stop/start is always phase-coherent.
static uint64_t master_tick = 0;
static uint64_t seq_sample_origin = 0;
static double seq_tick_origin = 0.0;

static float tempo_time_per_step = 240.0f / (120.0f * 16.0f);
static float tempo_subdivision_val = 16.0f;
static atomic_int_t tempo_step_micros;
static atomic_int_t tempo_bpm_milli;

/* Master-pattern index used for downbeat-sync queuing (-1 = disabled). */
static atomic_int_t seq_master_pattern_idx;

void seq_master_pattern_set(int p) {
  if (p < -1 || p >= PATTERNS_MAX) return;
  atomic_store_int(&seq_master_pattern_idx, p);
}

int seq_master_pattern_get(void) {
  return atomic_load_int(&seq_master_pattern_idx);
}

void seq_edit_lock(void) {
  simple_mutex_lock(&seq_edit_mutex);
}

void seq_edit_unlock(void) {
  simple_mutex_unlock(&seq_edit_mutex);
}

int tempo_set_subdivision_locked(float bpm, float subdivision, int in_audio_thread) {
  if (!isfinite(bpm) || bpm < SEQ_TEMPO_MIN_BPM ||
      bpm > SEQ_TEMPO_MAX_BPM) return -1;
  if (!isfinite(subdivision) || subdivision <= 0.0f) subdivision = 16.0f;
  
  uint64_t now = SAMPLE_COUNT_GET();
  double samples_per_step = tempo_time_per_step * (double)MAIN_SAMPLE_RATE;
  double tick_origin = (double)master_tick;
  
  if (samples_per_step > 0.0 && now > seq_sample_origin) {
    if (in_audio_thread) {
      double exact_sample = (double)seq_sample_origin + 
                            ((double)(master_tick - seq_tick_origin) * samples_per_step);
      seq_sample_origin = (uint64_t)exact_sample;
      tick_origin = (double)master_tick;
    } else {
      tick_origin = seq_tick_origin +
        ((double)(now - seq_sample_origin) / samples_per_step);
      if (tick_origin < (double)master_tick) tick_origin = (double)master_tick;
      seq_sample_origin = now;
    }
  } else {
    seq_sample_origin = now;
  }
  
  seq_tick_origin = tick_origin;
  tempo_subdivision_val = subdivision;
  float step_freq_hz = (bpm * subdivision) / 240.0f;
  float time_per_step = 1.0f / step_freq_hz;
  tempo_time_per_step = time_per_step;
  atomic_store_int(&tempo_step_micros, (int)(time_per_step * 1000000.0f + 0.5f));
  atomic_store_int(&tempo_bpm_milli, (int)(bpm * 1000.0f + 0.5f));
  
  return 0;
}

int tempo_set_subdivision(float bpm, float subdivision) {
  seq_edit_lock();
  int res = tempo_set_subdivision_locked(bpm, subdivision, 0);
  seq_edit_unlock();
  return res;
}

int tempo_set(float bpm) {
  return tempo_set_subdivision(bpm, 16.0f);
}

float tempo_bpm_get(void) {
  return (float)atomic_load_int(&tempo_bpm_milli) / 1000.0f;
}

float tempo_subdivision_get(void) {
  return tempo_subdivision_val;
}

float tempo_step_seconds_get(void) {
  return (float)atomic_load_int(&tempo_step_micros) / 1000000.0f;
}

void seq_rewind(void) {
  seq_edit_lock();
  seq_sample_origin = SAMPLE_COUNT_GET();
  seq_tick_origin = 0.0;
  master_tick = 0;
  for (int p = 0; p < seq_pattern_limit; p++) {
    seq_pattern_start_sample[p] = seq_sample_origin;
    seq_pattern_step_count[p] = 0;
  }
  seq_edit_unlock();
}

uint64_t seq_master_tick(void) {
  seq_edit_lock();
  uint64_t tick = master_tick;
  seq_edit_unlock();
  return tick;
}

#include "util.h"

static sben_t bench[BENLEN] = {};
static char _stats[65536] = "";

char *seq_stats(void) {
  char *ptr = _stats;
  *ptr = '\0';
  int n = 0;
  for (int i = 0; i < BENLEN; i++) {
    if (bench[i].state != BEN_B) continue;
    double dms = ts_diff_ns(&bench[i].a, &bench[i].b) / (double)NS_TO_MS;
    n = sprintf(ptr, "# @%d %gms\n", bench[i].order, dms);
    ptr += n;
    bench[i].state = BEN_0;
  }
  return _stats;
}

static int pattern_length_compute(int p) {
  for (int s = seq_storage[p].capacity - 1; s >= 0; s--) {
    if (seq_storage[p].steps[s].source && seq_storage[p].steps[s].source[0] != '\0') return s + 1;
  }
  return 0;
}

static queue_t seq_q;
static int seq_q_ready = 0;

/* @stage seq_event_dispatch
 * @title            Timestamped Sequencer Event Queue Dispatch
 * @scope            engine
 * @rate             event
 * @phase            sequencer
 * @reads            [seq_q]
 * @writes           [seq_q]
 * @configures       [sched]
 * @consumes         [now, event_fn]
 * @produces         []
 * @depends          []
 * @early_exit       queue_get_filtered(&seq_q, now, &item) == 0
 */
void do_event(uint64_t now, void (*event_fn)(const event_t *event)) {
  // Run expired (ready) queued events.
  item_t item;
  while (1) {
    if (queue_get_filtered(&seq_q, now, &item)) {
      event_fn(&item.event);
    } else {
      break;
    }
  }
}
/* @end seq_event_dispatch */

static uint64_t seq_scene_apply_tick = UINT64_MAX;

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

static void seq_scene_apply_locked(int scene_id, uint64_t now) {
  if (scene_id < 0 || scene_id >= SCENE_MAX) return;
  seq_scene_t *sc = &seq_scenes[scene_id];
  for (int lane = 0; lane < SCENE_LANES; lane++) {
    int old_pat = seq_lane_pattern[lane];
    int new_pat = sc->pattern[lane];
    if (old_pat != new_pat) {
      if (old_pat >= 0 && old_pat < PATTERNS_MAX) {
        seq_state_set_locked(old_pat, SEQ_STOPPED);
      }
      if (new_pat >= 0 && new_pat < PATTERNS_MAX) {
        seq_state_set_locked(new_pat, SEQ_RUNNING);
        if (seq_pattern_rate[new_pat] > 0.0f || seq_pattern_hz[new_pat] > 0.0f) {
          seq_pattern_start_sample[new_pat] = now;
          seq_pattern_step_count[new_pat] = 0;
        }
      }
      seq_lane_pattern[lane] = new_pat;
    }
  }
  seq_active_scene = scene_id;
  seq_pending_scene = -1;
  seq_scene_loop_counter = 0;
  seq_scene_apply_tick = master_tick;
  skred_control_pattern_event(SKRED_CONTROL_EVENT_SCENE_CHANGE, now, scene_id, 0);
}

static void seq_scene_apply_ctr_locked(int ctr_id, int virt_scene, uint64_t now) {
  if (ctr_id < 0) {
    seq_scene_apply_locked(virt_scene, now);
    return;
  }
  sk_container_t *c = sk_container_get_mut(ctr_id);
  if (!c) return;
  int ps = sk_container_xlat_scene(ctr_id, virt_scene, 0);
  if (ps < 0 || ps >= SCENE_MAX) return;
  seq_scene_t *sc = &seq_scenes[ps];
  for (int lane = 0; lane < SCENE_LANES; lane++) {
    int old_pat = c->lane_pattern[lane];
    int new_pat = sc->pattern[lane];
    if (old_pat != new_pat) {
      if (old_pat >= 0 && old_pat < PATTERNS_MAX) {
        seq_state_set_locked(old_pat, SEQ_STOPPED);
      }
      if (new_pat >= 0 && new_pat < PATTERNS_MAX) {
        seq_state_set_locked(new_pat, SEQ_RUNNING);
        if (seq_pattern_rate[new_pat] > 0.0f || seq_pattern_hz[new_pat] > 0.0f) {
          seq_pattern_start_sample[new_pat] = now;
          seq_pattern_step_count[new_pat] = 0;
        }
      }
      c->lane_pattern[lane] = new_pat;
    }
  }
  c->active_scene = virt_scene;
  c->pending_scene = -1;
  c->scene_loop_counter = 0;
  c->scene_apply_tick = master_tick;
  skred_control_rack_event(SKRED_CONTROL_EVENT_RACK_SCENE_CHANGE, now,
    ctr_id, virt_scene, -1, 0.0);
}

static void seq_song_apply_locked(int step, uint64_t now) {
  if (step < 0 || step >= SK_SONG_STEPS_MAX || !s_song_steps[step].defined) return;
  const sk_song_step_t *st = &s_song_steps[step];
  for (int cid = 0; cid < SK_SONG_CTRS_MAX; cid++) {
    int target = st->scene[cid];
    if (target == -1) continue; /* unchanged */
    sk_container_t *c = sk_container_get_mut(cid);
    if (!c) continue;
    if (target == -2) {
      for (int vp = 0; vp < (int)c->pattern_limit; vp++) {
        int pp = c->p_map[vp];
        if (pp >= 0 && pp < PATTERNS_MAX) seq_state_set_locked(pp, SEQ_STOPPED);
      }
      c->active_scene = -1;
      c->pending_scene = -1;
      c->scene_stop_pending = 0;
      c->scene_loop_counter = 0;
      for (int l = 0; l < SCENE_LANES; l++) c->lane_pattern[l] = -1;
      skred_control_rack_event(SKRED_CONTROL_EVENT_RACK_SCENE_CHANGE, now,
        cid, -1, -1, 0.0);
    } else if (target >= 0) {
      c->scene_stop_pending = 0;
      seq_scene_apply_ctr_locked(cid, target, now);
    }
  }
  s_song_active_step = step;
  s_song_pending_step = -1;
  s_song_loop_counter = 0;
  s_song_apply_tick = master_tick;
  skred_control_rack_event(SKRED_CONTROL_EVENT_SONG_CHANGE, now,
    step, step, -1, 0.0);
}

static int seq_downbeat_for_pattern(int p) {
  if (p < 0 || p >= PATTERNS_MAX || seq_state[p] != SEQ_RUNNING || seq_pattern_length[p] <= 0)
    return 0;
  int m = seq_modulo[p] > 0 ? seq_modulo[p] : 1;
  if ((master_tick % (uint64_t)m) != 0) return 0;
  int64_t t0 = (int64_t)(master_tick / (uint64_t)m);
  int len = seq_pattern_length[p];
  int step0 = (int)((((t0 - seq_offset[p]) % (int64_t)len) + (int64_t)len) % (int64_t)len);
  return step0 == 0;
}

static void seq_tick_container_scenes_locked(uint64_t now) {
  for (int cid = 0; cid < SK_CONTAINER_MAX; cid++) {
    sk_container_t *c = sk_container_get_mut(cid);
    if (!c) continue;
    int ps_active = (c->active_scene >= 0) ? sk_container_xlat_scene(cid, c->active_scene, 0) : -1;
    int has_chain = (ps_active >= 0 && ps_active < SCENE_MAX &&
                     (seq_scenes[ps_active].next_scene >= 0 || seq_scenes[ps_active].loop_count > 0));
    if (!c->scene_stop_pending && c->pending_scene < 0 && !has_chain) continue;

    int ref_p = -1;
    for (int l = 0; l < SCENE_LANES; l++) {
      int lp = c->lane_pattern[l];
      if (lp >= 0 && lp < PATTERNS_MAX && seq_state[lp] == SEQ_RUNNING && seq_pattern_length[lp] > 0) {
        ref_p = lp;
        break;
      }
    }
    int trigger = (ref_p >= 0) ? seq_downbeat_for_pattern(ref_p) : ((master_tick % 16) == 0);
    if (!trigger) continue;

    if (c->scene_stop_pending) {
      for (int vp = 0; vp < (int)c->pattern_limit; vp++) {
        int pp = c->p_map[vp];
        if (pp >= 0 && pp < PATTERNS_MAX) seq_state_set_locked(pp, SEQ_STOPPED);
      }
      c->active_scene = -1;
      c->pending_scene = -1;
      c->scene_loop_counter = 0;
      c->scene_stop_pending = 0;
      for (int l = 0; l < SCENE_LANES; l++) c->lane_pattern[l] = -1;
      skred_control_rack_event(SKRED_CONTROL_EVENT_RACK_SCENE_CHANGE, now,
        cid, -1, -1, 0.0);
    } else if (c->pending_scene >= 0) {
      seq_scene_apply_ctr_locked(cid, c->pending_scene, now);
    } else if (has_chain && c->scene_apply_tick != master_tick) {
      c->scene_loop_counter++;
      if (c->scene_loop_counter >= seq_scenes[ps_active].loop_count) {
        if (seq_scenes[ps_active].next_scene >= 0) {
          seq_scene_apply_ctr_locked(cid, seq_scenes[ps_active].next_scene, now);
        } else {
          for (int vp = 0; vp < (int)c->pattern_limit; vp++) {
            int pp = c->p_map[vp];
            if (pp >= 0 && pp < PATTERNS_MAX) seq_state_set_locked(pp, SEQ_STOPPED);
          }
          c->active_scene = -1;
          c->pending_scene = -1;
          c->scene_loop_counter = 0;
          for (int l = 0; l < SCENE_LANES; l++) c->lane_pattern[l] = -1;
          skred_control_rack_event(SKRED_CONTROL_EVENT_RACK_SCENE_CHANGE, now,
            cid, -1, -1, 0.0);
        }
      }
    }
  }

  /* Global Song / Conductor layer */
  if (s_song_pending_step >= 0 ||
      (s_song_active_step >= 0 && s_song_steps[s_song_active_step].repeats > 0)) {
    int mp = seq_master_pattern_get();
    int song_trigger = (mp >= 0 && seq_state[mp] == SEQ_RUNNING)
      ? seq_downbeat_for_pattern(mp)
      : ((master_tick % 16) == 0);
    if (song_trigger) {
      if (s_song_pending_step >= 0) {
        seq_song_apply_locked(s_song_pending_step, now);
      } else if (s_song_active_step >= 0 && s_song_apply_tick != master_tick) {
        sk_song_step_t *st = &s_song_steps[s_song_active_step];
        s_song_loop_counter++;
        if (s_song_loop_counter >= st->repeats) {
          if (st->next_step >= 0) {
            seq_song_apply_locked(st->next_step, now);
          } else {
            s_song_active_step = -1;
            s_song_pending_step = -1;
            s_song_loop_counter = 0;
            skred_control_rack_event(SKRED_CONTROL_EVENT_SONG_CHANGE, now,
              -1, -1, -1, 0.0);
          }
        }
      }
    }
  }
}

/* @stage seq_pattern_clock
 * @title            Pattern Timeline Clock, Downbeat Sync, & Step Dispatch
 * @scope            engine
 * @rate             sample
 * @phase            sequencer
 * @reads            [tempo_time_per_step, seq_sample_origin, seq_tick_origin, master_tick, seq_state, seq_modulo, seq_pattern_length, seq_pointer, seq_offset, seq_pending_state, seq_control_events, seq_mute]
 * @writes           [master_tick, seq_pointer, seq_offset, seq_state, seq_pending_state, seq_current_pattern]
 * @configures       [bpm, tempo, pat, play, stop]
 * @consumes         [now, program_fn]
 * @produces         []
 * @depends          []
 * @early_exit       simple_mutex_trylock(&seq_edit_mutex) == 0
 */
void do_pattern(uint64_t now,
    void (*program_fn)(int pattern, int step, const event_program_t *program)) {
  atomic_fetch_add_uint64(&seq_audio_epoch, 1);
  // Advance the master clock from the absolute sample timeline rather than
  // callback cadence so larger buffers do not smear beat timing.
  double samples_per_step = tempo_time_per_step * (double)MAIN_SAMPLE_RATE;
  if (samples_per_step > 0.0 && now >= seq_sample_origin) {
    uint64_t target_tick = (uint64_t)(seq_tick_origin +
      ((double)(now - seq_sample_origin) / samples_per_step));
    if (target_tick > master_tick &&
        target_tick - master_tick >= SEQ_MAX_CATCHUP_TICKS)
      master_tick = target_tick - (SEQ_MAX_CATCHUP_TICKS - 1);
    while (master_tick <= target_tick) {
      if (seq_scene_stop_pending || seq_pending_scene >= 0 || (seq_active_scene >= 0 && (seq_scenes[seq_active_scene].next_scene >= 0 || seq_scenes[seq_active_scene].loop_count > 0))) {
        int mp = seq_master_pattern_get();
        int mp_running = (mp >= 0 && mp < PATTERNS_MAX &&
                          seq_state[mp] == SEQ_RUNNING);
        int scene_trigger = 0;
        if (mp_running) {
          int mp_mod = seq_modulo[mp] > 0 ? seq_modulo[mp] : 1;
          if ((master_tick % (uint64_t)mp_mod) == 0) {
            int64_t t0 = (int64_t)(master_tick / (uint64_t)mp_mod);
            int mp_len = seq_pattern_length[mp] > 0 ? seq_pattern_length[mp] : 1;
            int step0 = (int)((((t0 - seq_offset[mp]) % (int64_t)mp_len) +
                               (int64_t)mp_len) % (int64_t)mp_len);
            scene_trigger = (step0 == 0);
          }
        } else {
          int ref_p = -1;
          if (seq_active_scene >= 0) {
            for (int l = 0; l < SCENE_LANES; l++) {
              int lp = seq_lane_pattern[l];
              if (lp >= 0 && lp < PATTERNS_MAX &&
                  seq_state[lp] == SEQ_RUNNING && seq_pattern_length[lp] > 0) {
                ref_p = lp;
                break;
              }
            }
          }
          if (ref_p >= 0) {
            int ref_mod = seq_modulo[ref_p] > 0 ? seq_modulo[ref_p] : 1;
            if ((master_tick % (uint64_t)ref_mod) == 0) {
              int64_t t0 = (int64_t)(master_tick / (uint64_t)ref_mod);
              int ref_len = seq_pattern_length[ref_p];
              int step0 = (int)((((t0 - seq_offset[ref_p]) % (int64_t)ref_len) +
                                 (int64_t)ref_len) % (int64_t)ref_len);
              scene_trigger = (step0 == 0);
            }
          } else {
            int any_running = 0;
            for (int p = 0; p < seq_pattern_limit; p++) {
              if (seq_state[p] == SEQ_RUNNING) {
                any_running = 1;
                break;
              }
            }
            if (any_running) {
              scene_trigger = (master_tick % 16 == 0);
            }
          }
        }
        if (scene_trigger) {
          if (seq_scene_stop_pending) {
            /* Outro / scene_stop reached downbeat: clean musical stop */
            for (int p = 0; p < seq_pattern_limit; p++) {
              seq_state_set_locked(p, SEQ_STOPPED);
            }
            seq_active_scene = -1;
            seq_pending_scene = -1;
            seq_scene_loop_counter = 0;
            seq_scene_stop_pending = 0;
            for (int l = 0; l < SCENE_LANES; l++) {
              seq_lane_pattern[l] = -1;
            }
          } else if (seq_pending_scene >= 0) {
            seq_scene_apply_locked(seq_pending_scene, now);
          } else if (seq_active_scene >= 0 && seq_scenes[seq_active_scene].loop_count > 0) {
            if (seq_scene_apply_tick != master_tick) {
              seq_scene_loop_counter++;
              if (seq_scene_loop_counter >= seq_scenes[seq_active_scene].loop_count) {
                if (seq_scenes[seq_active_scene].next_scene >= 0) {
                  seq_scene_apply_locked(seq_scenes[seq_active_scene].next_scene, now);
                } else {
                  /* Outro reached end of repeat count without a next scene: clean musical stop */
                  for (int p = 0; p < seq_pattern_limit; p++) {
                    seq_state_set_locked(p, SEQ_STOPPED);
                  }
                  seq_active_scene = -1;
                  seq_pending_scene = -1;
                  seq_scene_loop_counter = 0;
                  for (int l = 0; l < SCENE_LANES; l++) {
                    seq_lane_pattern[l] = -1;
                  }
                  skred_control_pattern_event(SKRED_CONTROL_EVENT_SCENE_CHANGE, now, -1, 0);
                }
              }
            }
          }
        }
      }
      seq_tick_container_scenes_locked(now);
      for (int p = 0; p < seq_pattern_limit; p++) {
        if (seq_pending_state[p] > 0) {
          int mod = seq_modulo[p] > 0 ? seq_modulo[p] : 1;
          int len = seq_pattern_length[p] > 0 ? seq_pattern_length[p] : 1;
          int mp = seq_master_pattern_get();
          int mp_running = (mp >= 0 && mp < PATTERNS_MAX &&
                            seq_state[mp] == SEQ_RUNNING);
          int trigger = 0;

          if (mp_running && mp != p) {
            /* Wait for the master pattern's step 0 tick before starting */
            int mp_mod = seq_modulo[mp] > 0 ? seq_modulo[mp] : 1;
            if ((master_tick % (uint64_t)mp_mod) == 0) {
              int64_t t0 = (int64_t)(master_tick / (uint64_t)mp_mod);
              int mp_len = seq_pattern_length[mp] > 0 ? seq_pattern_length[mp] : 1;
              int step0 = (int)((((t0 - seq_offset[mp]) % (int64_t)mp_len) +
                                 (int64_t)mp_len) % (int64_t)mp_len);
              trigger = (step0 == 0);
            }
          } else {
            /* No master pattern active: wait for THIS pattern's own step 0 */
            if ((master_tick % (uint64_t)mod) == 0) {
              int64_t tp = (int64_t)(master_tick / (uint64_t)mod);
              int64_t raw = tp - seq_offset[p];
              int cur_step = (int)(((raw % (int64_t)len) + (int64_t)len) % (int64_t)len);
              trigger = (cur_step == 0);
            }
          }

          if (trigger) {
            if (seq_pending_state[p] == 1) {
              seq_state[p] = SEQ_RUNNING;
              int64_t ticks_so_far = (int64_t)(master_tick / (uint64_t)mod);
              seq_offset[p] = ticks_so_far;
              seq_pointer[p] = 0;
              if (seq_control_events[p]) {
                skred_control_pattern_event(SKRED_CONTROL_EVENT_PATTERN_DOWNBEAT_SWITCH, now, p, 1);
              }
            } else if (seq_pending_state[p] == 2) {
              seq_state[p] = SEQ_STOPPED;
              seq_pointer[p] = 0;
              seq_offset[p] = 0;
              if (seq_control_events[p]) {
                skred_control_pattern_event(SKRED_CONTROL_EVENT_PATTERN_DOWNBEAT_SWITCH, now, p, 0);
              }
            }
            seq_pending_state[p] = 0;
          }
        }
      }
      seq_tick_container_scenes_locked(now);
      for (int p = 0; p < seq_pattern_limit; p++) {
        if (seq_state[p] != SEQ_RUNNING) continue;
        if (seq_pattern_rate[p] > 0.0f || seq_pattern_hz[p] > 0.0f) continue;
      int p_ctr_m = sk_container_owner_pattern(p);
      if (p_ctr_m >= 0 && sk_container_rate_scale(p_ctr_m) != 1.0f) continue;
        if ((master_tick % (uint64_t)seq_modulo[p]) != 0) continue;

        int len = seq_pattern_length[p];
        if (len == 0) continue;

        int64_t ticks_so_far = (int64_t)(master_tick / (uint64_t)seq_modulo[p]);
        int64_t raw = ticks_so_far - seq_offset[p];
        int step = (int)(((raw % (int64_t)len) + (int64_t)len) % (int64_t)len);

        seq_pointer[p] = step;

        if (seq_control_events[p]) {
          if (step == 0)
            skred_control_pattern_event(SKRED_CONTROL_EVENT_PATTERN_START, now, p, step);
          skred_control_pattern_event(SKRED_CONTROL_EVENT_PATTERN_STEP, now, p, step);
        }
        seq_current_pattern = p;
        const char *step_str = seq_step_source(p, step);
        if (step_str[0] == '-') {
          if (step_str[0] == '-' && step_str[1] == 'j') {
            int jump_step = 0;
            if (step_str[2] == '$') {
              int var_id = atoi(&step_str[3]);
              if (var_id >= 0 && var_id < ANDS_VAR_MAX) {
                double *vbank = sk_container_var_bank(sk_container_owner_pattern(p));
                jump_step = (int)vbank[var_id];
              }
            } else if (step_str[2] == '&') {
              int stream_id = atoi(&step_str[3]);
              if (stream_id >= 0 && stream_id < 128) {
                jump_step = (int)skode_stream_pull_ctr(sk_container_owner_pattern(p), stream_id);
              }
            } else {
              jump_step = atoi(&step_str[2]);
            }
            if (jump_step >= 0) {
              seq_step_goto_locked(p, jump_step);
            }
          } else if (step_str[1] == 's') {
            double condition_val = 0.0;
            if (step_str[2] == '$') {
              int var_id = atoi(&step_str[3]);
              if (var_id >= 0 && var_id < ANDS_VAR_MAX) {
                double *vbank = sk_container_var_bank(sk_container_owner_pattern(p));
                condition_val = vbank[var_id];
              }
            } else if (step_str[2] == '&') {
              int stream_id = atoi(&step_str[3]);
              if (stream_id >= 0 && stream_id < 128) {
                condition_val = skode_stream_pull_ctr(sk_container_owner_pattern(p), stream_id);
              }
            } else {
              condition_val = atof(&step_str[2]);
            }
            if (condition_val != 0.0) {
              if (seq_control_events[p])
                skred_control_pattern_event(SKRED_CONTROL_EVENT_PATTERN_END, now, p, step);
              seq_state[p] = SEQ_STOPPED;
              seq_pointer[p] = 0;
              seq_offset[p] = 0;
            }
          } else if (step_str[1] >= '0' && step_str[1] <= '9') {
            int target_p = atoi(&step_str[1]);
            if (target_p >= 0 && target_p < PATTERNS_MAX &&
                (target_p == p || (seq_state[target_p] == SEQ_RUNNING && seq_pointer[target_p] == 0))) {
              seq_offset[p] = ticks_so_far;
              step = 0;
              seq_pointer[p] = 0;
              if (program_fn && seq_mute[p] == 0) program_fn(p, step, seq_step_program(p, step));
            } else {
              seq_offset[p] = ticks_so_far - step;
              if (seq_control_events[p])
                skred_control_pattern_event(SKRED_CONTROL_EVENT_PATTERN_WAIT, now,
                  p, step);
            }
          } else {
            if (seq_control_events[p])
              skred_control_pattern_event(SKRED_CONTROL_EVENT_PATTERN_END, now,
                p, step);
            seq_state[p] = SEQ_STOPPED;
            seq_pointer[p] = 0;
            seq_offset[p] = 0;
          }
        } else {
          if (program_fn && seq_mute[p] == 0) program_fn(p, step, seq_step_program(p, step));
          if (seq_control_events[p] &&
              (step == len - 1 || (seq_step_source(p, step + 1)[0] == '-'))) {
            skred_control_pattern_event(SKRED_CONTROL_EVENT_PATTERN_END, now,
              p, step);
          }
        }
        seq_current_pattern = -1;
      }
      master_tick++;
    }
    for (int p = 0; p < seq_pattern_limit; p++) {
      if (seq_state[p] != SEQ_RUNNING || seq_pattern_length[p] == 0) continue;
      int p_ctr = sk_container_owner_pattern(p);
      float rs = (p_ctr >= 0) ? sk_container_rate_scale(p_ctr) : 1.0f;
      if (seq_pattern_rate[p] <= 0.0f && seq_pattern_hz[p] <= 0.0f && rs == 1.0f) continue;

      double sps = 0.0;
      if (seq_pattern_hz[p] > 0.0f) {
        sps = ((double)MAIN_SAMPLE_RATE / (double)seq_pattern_hz[p]) / (double)rs;
      } else if (seq_pattern_rate[p] > 0.0f) {
        double bpm = (double)tempo_bpm_get();
        if (bpm <= 0.0) bpm = 120.0;
        double seconds_per_bar = 240.0 / bpm;
        sps = ((seconds_per_bar / (double)seq_pattern_rate[p]) * (double)MAIN_SAMPLE_RATE) / (double)rs;
      } else {
        double samples_per_step = tempo_time_per_step * (double)MAIN_SAMPLE_RATE;
        double mod = (double)(seq_modulo[p] > 0 ? seq_modulo[p] : 1);
        sps = (samples_per_step * mod) / (double)rs;
      }
      if (sps <= 0.0 || now < seq_pattern_start_sample[p]) continue;

      uint64_t target_step = (uint64_t)((double)(now - seq_pattern_start_sample[p]) / sps);
      if (target_step > seq_pattern_step_count[p] &&
          target_step - seq_pattern_step_count[p] >= SEQ_MAX_CATCHUP_TICKS) {
        seq_pattern_step_count[p] = target_step - (SEQ_MAX_CATCHUP_TICKS - 1);
      }
      while (seq_pattern_step_count[p] <= target_step) {
        int len = seq_pattern_length[p];
        int step = (int)(seq_pattern_step_count[p] % (uint64_t)len);
        seq_pointer[p] = step;
        seq_current_pattern = p;
        if (program_fn && seq_mute[p] == 0) {
          program_fn(p, step, seq_step_program(p, step));
        }
        seq_current_pattern = -1;
        seq_pattern_step_count[p]++;
      }
    }
  }
  atomic_fetch_add_uint64(&seq_audio_epoch, 1);
}
/* @end seq_pattern_clock */

int seq_next_boundary(uint64_t now, uint64_t limit, uint64_t *boundary) {
  if (!boundary || limit < now) return 0;
  uint64_t next = UINT64_MAX;
  uint64_t queued;
  if (queue_peek_timestamp(&seq_q, &queued)) {
    if (queued <= now) next = now;
    else if (queued <= limit) next = queued;
  }

  atomic_fetch_add_uint64(&seq_audio_epoch, 1);
  {
    double samples_per_step = tempo_time_per_step * (double)MAIN_SAMPLE_RATE;
    uint64_t pattern_tick = UINT64_MAX;
    for (int p = 0; p < seq_pattern_limit; p++) {
      if (seq_state[p] != SEQ_RUNNING || seq_pattern_length[p] == 0) continue;
      int p_ctr = sk_container_owner_pattern(p);
      float rs = (p_ctr >= 0) ? sk_container_rate_scale(p_ctr) : 1.0f;
      if (seq_pattern_rate[p] > 0.0f || seq_pattern_hz[p] > 0.0f || rs != 1.0f) {
        double sps = 0.0;
        if (seq_pattern_hz[p] > 0.0f) {
          sps = ((double)MAIN_SAMPLE_RATE / (double)seq_pattern_hz[p]) / (double)rs;
        } else if (seq_pattern_rate[p] > 0.0f) {
          double bpm = (double)tempo_bpm_get();
          if (bpm <= 0.0) bpm = 120.0;
          double seconds_per_bar = 240.0 / bpm;
          sps = ((seconds_per_bar / (double)seq_pattern_rate[p]) * (double)MAIN_SAMPLE_RATE) / (double)rs;
        } else {
          double mod = (double)(seq_modulo[p] > 0 ? seq_modulo[p] : 1);
          sps = (samples_per_step * mod) / (double)rs;
        }
        if (sps > 0.0) {
          uint64_t cand = seq_pattern_start_sample[p] + (uint64_t)((double)seq_pattern_step_count[p] * sps);
          if (cand <= now) cand = now;
          if (cand <= limit && cand < next) next = cand;
        }
        continue;
      }
      uint64_t modulo = (uint64_t)seq_modulo[p];
      uint64_t remainder = master_tick % modulo;
      uint64_t candidate = master_tick + (remainder ? modulo - remainder : 0);
      if (candidate < pattern_tick) pattern_tick = candidate;
    }
    if (samples_per_step > 0.0 && pattern_tick != UINT64_MAX) {
      double sample = (double)seq_sample_origin +
        (((double)pattern_tick - seq_tick_origin) * samples_per_step);
      uint64_t tick_sample;
      if (sample <= (double)now) {
        tick_sample = now;
      } else if (sample >= (double)UINT64_MAX) {
        tick_sample = UINT64_MAX;
      } else {
        tick_sample = (uint64_t)ceil(sample);
      }
      if (tick_sample <= limit && tick_sample < next) next = tick_sample;
    }
    atomic_fetch_add_uint64(&seq_audio_epoch, 1);
  }

  if (next == UINT64_MAX) return 0;
  *boundary = next;
  return 1;
}

static atomic_int_t seq_last_overhead_ns;
static atomic_int_t seq_max_overhead_ns;

uint64_t seq_overhead_ns_get(uint64_t *max_ns) {
  if (max_ns) *max_ns = (uint64_t)atomic_load_int(&seq_max_overhead_ns);
  return (uint64_t)atomic_load_int(&seq_last_overhead_ns);
}

void seq_overhead_reset(void) {
  atomic_store_int(&seq_last_overhead_ns, 0);
  atomic_store_int(&seq_max_overhead_ns, 0);
}

void seq(uint64_t now, void (*event_fn)(const event_t *event),
    void (*program_fn)(int pattern, int step,
      const event_program_t *program)) {
  struct timespec ts1, ts2;
  clock_gettime(CLOCK_MONOTONIC, &ts1);

  //BEN_MARK_A(bench, benchp, 0, bencho);

  do_event(now, event_fn);
  do_pattern(now, program_fn);

  //BEN_MARK_B(bench, benchp, bencho);

  clock_gettime(CLOCK_MONOTONIC, &ts2);
  uint64_t ns = (uint64_t)(ts2.tv_sec - ts1.tv_sec) * 1000000000ULL + (uint64_t)(ts2.tv_nsec - ts1.tv_nsec);
  atomic_store_int(&seq_last_overhead_ns, (int)ns);
  int cur_max = atomic_load_int(&seq_max_overhead_ns);
  if ((int)ns > cur_max) atomic_store_int(&seq_max_overhead_ns, (int)ns);
}

static void pattern_reset_locked(int p) {
  if (p < 0 || p >= PATTERNS_MAX) return;
  seq_pointer[p] = 0;
  seq_state[p] = SEQ_STOPPED;
  seq_modulo[p] = 1;
  seq_mute[p] = 0;
  seq_control_events[p] = 0;
  seq_pattern_length[p] = 0;
  seq_explicit_length[p] = 0;
  seq_pattern_rate[p] = 0.0f;
  seq_pattern_hz[p] = 0.0f;
  seq_pattern_start_sample[p] = 0;
  seq_pattern_step_count[p] = 0;
  seq_offset[p] = 0;
  seq_step_t *old_steps = seq_storage[p].steps;
  int old_cap = seq_storage[p].capacity;
  seq_storage[p].steps = NULL;
  seq_storage[p].capacity = 0;
  seq_publish_pattern_locked(p);
  for (int s = 0; s < old_cap; s++) {
    seq_retire_ptr_locked(old_steps[s].source);
    seq_retire_ptr_locked(old_steps[s].program);
  }
  free(old_steps);
  seq_text[p][0] = '\0';
  atomic_fetch_add_int(&seq_generation[p], 1);
  seq_reclaim_retired_locked();
}

void pattern_reset(int p) {
  seq_edit_lock();
  if (p < 0) {
    for (int i = 0; i < seq_pattern_limit; i++) {
      pattern_reset_locked(i);
    }
    seq_pattern_limit = 0;
  } else {
    pattern_reset_locked(p);
  }
  seq_edit_unlock();
}

void seq_init(void) {
  synth_dsp_tempo_hook_set(tempo_bpm_get);
  if (!seq_edit_mutex_ready) {
    simple_mutex_init(&seq_edit_mutex);
    seq_edit_mutex_ready = 1;
  }
  if (seq_q_ready) {
    queue_clear(&seq_q);
  } else {
    queue_init(&seq_q, QUEUE_SIZE);
    seq_q_ready = 1;
  }
  atomic_store_int(&tempo_step_micros, 125000);
  atomic_store_int(&tempo_bpm_milli, 120000);
  atomic_store_int(&seq_master_pattern_idx, 0); /* pattern 0 is master by default */
  tempo_subdivision_val = 16.0f;
  tempo_time_per_step = 0.125f;
  seq_edit_lock();
  seq_sample_origin = SAMPLE_COUNT_GET();
  seq_tick_origin = 0.0;
  master_tick = 0;
  for (int s = 0; s < SCENE_MAX; s++) {
    for (int l = 0; l < SCENE_LANES; l++) {
      seq_scenes[s].pattern[l] = -1;
    }
    seq_scenes[s].next_scene = -1;
    seq_scenes[s].loop_count = 0;
  }
  for (int l = 0; l < SCENE_LANES; l++) {
    seq_lane_pattern[l] = -1;
  }
  seq_active_scene = -1;
  seq_pending_scene = -1;
  seq_scene_loop_counter = 0;
  seq_song_reset();
  for (int p = 0; p < PATTERNS_MAX; p++) {
    atomic_store_int(&seq_generation[p], 0);
    pattern_reset_locked(p);
  }
  seq_pattern_limit = 0;
  seq_edit_unlock();
}

int queue_event(uint64_t when, const event_t *event, int tag) {
  return queue_put_event(&seq_q, when, tag, NULL, event) ? 0 : -1;
}

void seq_modulo_set_locked(int pattern, int m) {
  if (pattern < 0 || pattern >= PATTERNS_MAX) return;
  seq_touch_pattern_locked(pattern);
  if (m < 1) m = 1;
  if (seq_modulo[pattern] != m) {
    int cur_step = seq_pointer[pattern];
    seq_modulo[pattern] = m;
    int64_t ticks_so_far = (int64_t)(master_tick / (uint64_t)m);
    seq_offset[pattern] = ticks_so_far - (int64_t)cur_step;
  }
}

void seq_modulo_set(int pattern, int m) {
  seq_edit_lock();
  seq_modulo_set_locked(pattern, m);
  seq_edit_unlock();
}

void seq_mute_set(int pattern, int state) {
  if (pattern < 0 || pattern >= PATTERNS_MAX) return;
  seq_edit_lock();
  seq_mute[pattern] = state;
  seq_edit_unlock();
}

void seq_control_events_set(int pattern, int state) {
  if (pattern < 0 || pattern >= PATTERNS_MAX) return;
  seq_edit_lock();
  seq_control_events[pattern] = state != 0;
  seq_edit_unlock();
}

int seq_step_set(int pattern, int step, const char *source,
    const event_program_t *program) {
  if (pattern < 0 || pattern >= PATTERNS_MAX) return -1;
  if (step < 0) return -1;
  if (source && strnlen(source, STEP_MAX) >= STEP_MAX) return -1;

  char *new_source = NULL;
  event_program_t *new_program = NULL;

  int is_empty = (!source || source[0] == '\0');
  if (!is_empty) {
      new_source = strdup(source);
      if (!new_source) return -1;
  }

  if (!is_empty && source[0] != '-' && program && program->count > 0 && program->count <= SEQ_PROGRAM_OP_MAX) {
      size_t prog_size = sizeof(uint16_t) + (size_t)program->count * sizeof(program_op_t);
      new_program = malloc(prog_size);
      if (!new_program) {
          free(new_source);
          return -1;
      }
      memcpy(new_program, program, prog_size);
  } else if (!is_empty && source[0] != '-' && (!program || program->count > SEQ_PROGRAM_OP_MAX)) {
      free(new_source);
      return -1;
  }

  seq_edit_lock();
  seq_touch_pattern_locked(pattern);

  seq_pattern_storage_t *st = &seq_storage[pattern];
  if (step >= st->capacity) {
      int new_cap = st->capacity == 0 ? 16 : st->capacity;
      while (new_cap <= step) {
          new_cap *= 2;
          if (new_cap <= 0) { // overflow
              seq_edit_unlock();
              free(new_source);
              free(new_program);
              return -1;
          }
      }
      seq_step_t *new_steps = realloc(st->steps, new_cap * sizeof(seq_step_t));
      if (!new_steps) {
          seq_edit_unlock();
          free(new_source);
          free(new_program);
          return -1;
      }
      memset(&new_steps[st->capacity], 0, (new_cap - st->capacity) * sizeof(seq_step_t));
      st->steps = new_steps;
      st->capacity = new_cap;
  }

  int prev_len = seq_pattern_length[pattern];
  char *old_source = st->steps[step].source;
  event_program_t *old_program = st->steps[step].program;

  st->steps[step].source = new_source;
  st->steps[step].program = new_program;

  if (seq_explicit_length[pattern] > 0) {
    if (step >= seq_explicit_length[pattern]) {
      seq_explicit_length[pattern] = step + 1;
      seq_pattern_length[pattern] = step + 1;
    } else {
      seq_pattern_length[pattern] = seq_explicit_length[pattern];
    }
  } else if (is_empty && prev_len > 0 && step < prev_len) {
    /* Clearing a step inside an implicit-length pattern keeps its length intact */
    seq_explicit_length[pattern] = prev_len;
    seq_pattern_length[pattern] = prev_len;
  } else {
    int computed = pattern_length_compute(pattern);
    if (is_empty && step >= prev_len) {
      seq_explicit_length[pattern] = step + 1;
      seq_pattern_length[pattern] = step + 1;
    } else {
      seq_pattern_length[pattern] = computed;
    }
  }
  seq_publish_pattern_locked(pattern);
  seq_retire_ptr_locked(old_source);
  seq_retire_ptr_locked(old_program);
  seq_reclaim_retired_locked();
  seq_edit_unlock();

  return 0;
}

int seq_step_append(int pattern, const char *source,
    const event_program_t *program) {
  if (pattern < 0 || pattern >= PATTERNS_MAX) return -1;
  seq_edit_lock();
  int step = seq_pattern_length[pattern];
  seq_edit_unlock();
  return seq_step_set(pattern, step, source, program);
}

int seq_step_delete(int pattern, int step) {
  if (pattern < 0 || pattern >= PATTERNS_MAX || step < 0) return -1;
  seq_edit_lock();
  seq_touch_pattern_locked(pattern);
  int cur_len = seq_pattern_length[pattern];
  if (step >= cur_len) {
    seq_edit_unlock();
    return -1;
  }
  seq_pattern_storage_t *st = &seq_storage[pattern];
  if (step < st->capacity) {
    seq_retire_ptr_locked(st->steps[step].source);
    seq_retire_ptr_locked(st->steps[step].program);
    int tail = st->capacity - step - 1;
    if (tail > 0) {
      memmove(&st->steps[step], &st->steps[step + 1], (size_t)tail * sizeof(seq_step_t));
    }
    st->steps[st->capacity - 1].source = NULL;
    st->steps[st->capacity - 1].program = NULL;
  }
  int new_len = cur_len - 1;
  if (seq_explicit_length[pattern] > 0) {
    seq_explicit_length[pattern] = new_len;
    seq_pattern_length[pattern] = new_len;
  } else {
    seq_pattern_length[pattern] = new_len > 0 ? new_len : 0;
  }
  seq_publish_pattern_locked(pattern);
  seq_reclaim_retired_locked();
  seq_edit_unlock();
  return 0;
}

int seq_step_insert(int pattern, int step, const char *source,
    const event_program_t *program) {
  if (pattern < 0 || pattern >= PATTERNS_MAX || step < 0) return -1;
  if (source && strnlen(source, STEP_MAX) >= STEP_MAX) return -1;

  char *new_source = NULL;
  event_program_t *new_program = NULL;
  int is_empty = (!source || source[0] == '\0');
  if (!is_empty) {
    new_source = strdup(source);
    if (!new_source) return -1;
  }
  if (!is_empty && source[0] != '-' && program && program->count > 0 && program->count <= SEQ_PROGRAM_OP_MAX) {
    size_t prog_size = sizeof(uint16_t) + (size_t)program->count * sizeof(program_op_t);
    new_program = malloc(prog_size);
    if (!new_program) {
      free(new_source);
      return -1;
    }
    memcpy(new_program, program, prog_size);
  } else if (!is_empty && source[0] != '-' && (!program || program->count > SEQ_PROGRAM_OP_MAX)) {
    free(new_source);
    return -1;
  }

  seq_edit_lock();
  seq_touch_pattern_locked(pattern);
  int cur_len = seq_pattern_length[pattern];
  if (step > cur_len) step = cur_len;
  int need = cur_len + 1;
  seq_pattern_storage_t *st = &seq_storage[pattern];
  if (need > st->capacity) {
    int new_cap = st->capacity == 0 ? 16 : st->capacity;
    while (new_cap < need) {
      new_cap *= 2;
      if (new_cap <= 0) {
        seq_edit_unlock();
        free(new_source);
        free(new_program);
        return -1;
      }
    }
    seq_step_t *new_steps = realloc(st->steps, (size_t)new_cap * sizeof(seq_step_t));
    if (!new_steps) {
      seq_edit_unlock();
      free(new_source);
      free(new_program);
      return -1;
    }
    memset(&new_steps[st->capacity], 0, (size_t)(new_cap - st->capacity) * sizeof(seq_step_t));
    st->steps = new_steps;
    st->capacity = new_cap;
  }
  if (step < cur_len) {
    memmove(&st->steps[step + 1], &st->steps[step], (size_t)(cur_len - step) * sizeof(seq_step_t));
  }
  st->steps[step].source = new_source;
  st->steps[step].program = new_program;
  seq_pattern_length[pattern] = need;
  if (seq_explicit_length[pattern] > 0) {
    seq_explicit_length[pattern] = need;
  }
  seq_publish_pattern_locked(pattern);
  seq_reclaim_retired_locked();
  seq_edit_unlock();
  return 0;
}

void seq_pattern_length_set(int pattern, int len) {
  if (pattern < 0 || pattern >= PATTERNS_MAX) return;
  if (len < 0) len = 0;
  seq_edit_lock();
  seq_touch_pattern_locked(pattern);
  if (len > 0) {
    if (len < seq_pattern_length[pattern]) {
      for (int i = len; i < seq_storage[pattern].capacity; i++) {
        seq_retire_ptr_locked(seq_storage[pattern].steps[i].source);
        seq_storage[pattern].steps[i].source = NULL;
        seq_retire_ptr_locked(seq_storage[pattern].steps[i].program);
        seq_storage[pattern].steps[i].program = NULL;
      }
      seq_publish_pattern_locked(pattern);
      seq_reclaim_retired_locked();
    }
    seq_explicit_length[pattern] = len;
    seq_pattern_length[pattern] = len;
  } else {
    seq_explicit_length[pattern] = 0;
    seq_pattern_length[pattern] = pattern_length_compute(pattern);
  }
  seq_edit_unlock();
}

int seq_pattern_length_get(int pattern) {
  if (pattern < 0 || pattern >= PATTERNS_MAX) return 0;
  return seq_pattern_length[pattern];
}

// Jump to a specific step on the next tick. Adjusts seq_offset so that
// (ticks_so_far + 1 - offset) % len == step.
void seq_step_goto_locked(int pattern, int step) {
  if (pattern < 0 || pattern >= PATTERNS_MAX) return;
  int len = seq_pattern_length[pattern];
  if (len == 0 || step < 0 || step >= len) return;
  int64_t ticks_so_far = (int64_t)(master_tick / (uint64_t)seq_modulo[pattern]);
  seq_offset[pattern] = (ticks_so_far + 1) - (int64_t)step;
}

void seq_step_goto(int pattern, int step) {
  seq_edit_lock();
  seq_step_goto_locked(pattern, step);
  seq_edit_unlock();
}

void seq_state_set_locked(int p, int state) {
  if (p < 0 || p >= PATTERNS_MAX) return;
  seq_touch_pattern_locked(p);
  switch (state) {
    case 0: // stop
      seq_state[p] = SEQ_STOPPED;
      seq_pointer[p] = 0;
      seq_offset[p] = 0;
      seq_pattern_step_count[p] = 0;
      break;
    case 1: // start
      seq_state[p] = SEQ_RUNNING;
      seq_pattern_start_sample[p] = SAMPLE_COUNT_GET();
      seq_pattern_step_count[p] = 0;
      if (seq_pattern_rate[p] > 0.0f || seq_pattern_hz[p] > 0.0f) {
        seq_pointer[p] = 0;
      } else {
        int modulo = seq_modulo[p] > 0 ? seq_modulo[p] : 1;
        int64_t next_tick = (int64_t)((master_tick + (uint64_t)modulo - 1) / (uint64_t)modulo);
        seq_offset[p] = next_tick;
        seq_pointer[p] = 0;
      }
      break;
    case 2: // pause
      seq_state[p] = SEQ_PAUSED;
      break;
    case 3: // resume
      seq_state[p] = SEQ_RUNNING;
      {
        int modulo = seq_modulo[p] > 0 ? seq_modulo[p] : 1;
        int64_t ticks_so_far = (int64_t)(master_tick / (uint64_t)modulo);
        seq_offset[p] = (ticks_so_far + 1) - (int64_t)seq_pointer[p];
      }
      break;
  }
}

void seq_state_set(int p, int state) {
  seq_edit_lock();
  seq_state_set_locked(p, state);
  seq_edit_unlock();
}

void seq_state_queue(int p, int state) {
  if (p < 0 || p >= PATTERNS_MAX) return;
  seq_edit_lock();
  seq_touch_pattern_locked(p);
  seq_pending_state[p] = state == 1 ? 1 : (state == 0 ? 2 : 0);
  seq_edit_unlock();
}

void seq_state_all(int state) {
  seq_edit_lock();
  int saved_limit = seq_pattern_limit;
  for (int p = 0; p < PATTERNS_MAX; p++) {
    seq_state_set_locked(p, state);
  }
  seq_pattern_limit = saved_limit;
  if (state == SEQ_STOPPED) {
    seq_active_scene = -1;
    seq_pending_scene = -1;
    seq_scene_loop_counter = 0;
    seq_scene_stop_pending = 0;
    for (int l = 0; l < SCENE_LANES; l++) {
      seq_lane_pattern[l] = -1;
    }
  }
  seq_edit_unlock();
}

void seq_state_multi(int state, const int *patterns, int count) {
  if (!patterns || count <= 0) return;
  seq_edit_lock();
  for (int i = 0; i < count; i++) {
    int p = patterns[i];
    if (p >= 0 && p < PATTERNS_MAX) {
      seq_state_set_locked(p, state);
    }
  }
  seq_edit_unlock();
}

int seq_pattern_generation(int pattern) {
  if (pattern < 0 || pattern >= PATTERNS_MAX) return -1;
  return atomic_load_int(&seq_generation[pattern]);
}

int seq_queued(void) { return queue_size(&seq_q); }
int seq_capacity(void) { return seq_q.max_size; }

typedef struct {
  int (*fn)(int, uint64_t, uint64_t, int, const event_t *e, void*);
  void *user;
  int count;
} bridge_t;

int seq_foreach_cb(const item_t *item, void *user) {
  bridge_t *b = (bridge_t *)user;
  b->fn(b->count++, item->timestamp, item->id, item->tag,
    &item->event, b->user);
  return 0;
}

int seq_foreach(int (*fn)(int, uint64_t, uint64_t, int, const event_t *e, void*), void *user) {
  bridge_t b;
  b.fn = fn;
  b.user = user;
  b.count = 0;
  queue_foreach(&seq_q, seq_foreach_cb, &b);
  return 0;
}

bool kill_by_tag(const item_t *item, void *user) {
  int *tag = (int *)user;
  if (item->tag == *tag) return true;
  return false;
}

int seq_kill_by_tag(int tag) {
  queue_cancel(&seq_q, kill_by_tag, &tag);
  return 0;
}

int seq_kill_all(void) {
  queue_clear(&seq_q);
  return 0;
}

void seq_pattern_rate_set(int pattern, float rate) {
  if (pattern < 0 || pattern >= PATTERNS_MAX) return;
  seq_edit_lock();
  seq_touch_pattern_locked(pattern);
  seq_pattern_rate[pattern] = rate > 0.0f ? rate : 0.0f;
  seq_pattern_hz[pattern] = 0.0f;
  seq_pattern_start_sample[pattern] = SAMPLE_COUNT_GET();
  seq_pattern_step_count[pattern] = 0;
  seq_edit_unlock();
}

float seq_pattern_rate_get(int pattern) {
  if (pattern < 0 || pattern >= PATTERNS_MAX) return 0.0f;
  return seq_pattern_rate[pattern];
}

void seq_pattern_hz_set(int pattern, float hz) {
  if (pattern < 0 || pattern >= PATTERNS_MAX) return;
  seq_edit_lock();
  seq_touch_pattern_locked(pattern);
  seq_pattern_hz[pattern] = hz > 0.0f ? hz : 0.0f;
  seq_pattern_rate[pattern] = 0.0f;
  seq_pattern_start_sample[pattern] = SAMPLE_COUNT_GET();
  seq_pattern_step_count[pattern] = 0;
  seq_edit_unlock();
}

float seq_pattern_hz_get(int pattern) {
  if (pattern < 0 || pattern >= PATTERNS_MAX) return 0.0f;
  return seq_pattern_hz[pattern];
}

void seq_scene_define(int scene_id, const int *patterns, int count) {
  if (scene_id < 0 || scene_id >= SCENE_MAX) return;
  seq_edit_lock();
  for (int l = 0; l < SCENE_LANES; l++) {
    seq_scenes[scene_id].pattern[l] = (patterns && l < count) ? patterns[l] : -1;
  }
  seq_edit_unlock();
}

void seq_scene_cue(int scene_id) {
  if (scene_id < -1 || scene_id >= SCENE_MAX) return;
  seq_edit_lock();
  if (scene_id == -1) {
    seq_scene_stop_pending = 1;
    seq_pending_scene = -1;
  } else {
    seq_pending_scene = scene_id;
    seq_scene_stop_pending = 0;
  }
  seq_edit_unlock();
  skred_control_pattern_event(SKRED_CONTROL_EVENT_SCENE_CUE, SAMPLE_COUNT_GET(), scene_id, 0);
}

void seq_scene_now(int scene_id) {
  if (scene_id < 0 || scene_id >= SCENE_MAX) return;
  seq_edit_lock();
  seq_scene_stop_pending = 0;
  seq_scene_apply_locked(scene_id, SAMPLE_COUNT_GET());
  seq_edit_unlock();
}

void seq_scene_stop(void) {
  seq_edit_lock();
  seq_active_scene = -1;
  seq_pending_scene = -1;
  seq_scene_loop_counter = 0;
  seq_song_reset();
  seq_scene_stop_pending = 0;
  for (int l = 0; l < SCENE_LANES; l++) {
    seq_lane_pattern[l] = -1;
  }
  seq_edit_unlock();
  skred_control_pattern_event(SKRED_CONTROL_EVENT_SCENE_CHANGE, SAMPLE_COUNT_GET(), -1, 0);
}

void seq_scene_stop_cue(void) {
  seq_edit_lock();
  seq_scene_stop_pending = 1;
  seq_pending_scene = -1;
  seq_edit_unlock();
  skred_control_pattern_event(SKRED_CONTROL_EVENT_SCENE_CUE, SAMPLE_COUNT_GET(), -1, 0);
}

void seq_scene_pause(void) {
  seq_edit_lock();
  for (int p = 0; p < seq_pattern_limit; p++) {
    if (seq_state[p] == SEQ_RUNNING) {
      seq_state_set_locked(p, SEQ_PAUSED);
    }
  }
  seq_edit_unlock();
}

void seq_scene_resume(void) {
  seq_edit_lock();
  for (int p = 0; p < seq_pattern_limit; p++) {
    if (seq_state[p] == SEQ_PAUSED) {
      seq_state_set_locked(p, 3);
    }
  }
  seq_edit_unlock();
}

int seq_scene_active_get(void) {
  return seq_active_scene;
}

int seq_scene_pending_get(void) {
  return seq_scene_stop_pending ? -1 : seq_pending_scene;
}

int seq_scene_pattern_get(int scene_id, int lane) {
  if (scene_id < 0 || scene_id >= SCENE_MAX || lane < 0 || lane >= SCENE_LANES) return -1;
  return seq_scenes[scene_id].pattern[lane];
}

void seq_scene_text_set(int scene_id, const char *text) {
  if (scene_id < 0 || scene_id >= SCENE_MAX) return;
  seq_edit_lock();
  if (!text || !text[0]) {
    seq_scenes[scene_id].text[0] = '\0';
  } else {
    snprintf(seq_scenes[scene_id].text, SCENE_TEXT_MAX, "%s", text);
  }
  seq_edit_unlock();
}

const char *seq_scene_text_get(int scene_id) {
  if (scene_id < 0 || scene_id >= SCENE_MAX) return "";
  return seq_scenes[scene_id].text;
}

int seq_pattern_copy(int src, int dst) {
  if (src < 0 || src >= PATTERNS_MAX || dst < 0 || dst >= PATTERNS_MAX) return -1;
  if (src == dst) return 0;
  seq_edit_lock();
  seq_touch_pattern_locked(dst);
  pattern_reset_locked(dst);

  seq_pattern_storage_t *s_src = &seq_storage[src];
  seq_pattern_storage_t *s_dst = &seq_storage[dst];

  if (s_src->capacity > 0 && s_src->steps) {
    s_dst->steps = calloc(s_src->capacity, sizeof(seq_step_t));
    if (s_dst->steps) {
      s_dst->capacity = s_src->capacity;
      for (int s = 0; s < s_src->capacity; s++) {
        if (s_src->steps[s].source) {
          s_dst->steps[s].source = strdup(s_src->steps[s].source);
        }
        if (s_src->steps[s].program && s_src->steps[s].program->count > 0) {
          size_t prog_bytes = sizeof(uint16_t) + (size_t)s_src->steps[s].program->count * sizeof(program_op_t);
          s_dst->steps[s].program = malloc(prog_bytes);
          if (s_dst->steps[s].program) {
            memcpy(s_dst->steps[s].program, s_src->steps[s].program, prog_bytes);
          }
        }
      }
    }
  }

  seq_modulo[dst] = seq_modulo[src];
  seq_mute[dst] = seq_mute[src];
  seq_control_events[dst] = seq_control_events[src];
  seq_pattern_length[dst] = seq_pattern_length[src];
  seq_explicit_length[dst] = seq_explicit_length[src];
  seq_pattern_rate[dst] = seq_pattern_rate[src];
  seq_pattern_hz[dst] = seq_pattern_hz[src];
  strncpy(seq_text[dst], seq_text[src], sizeof(seq_text[dst]) - 1);
  seq_text[dst][sizeof(seq_text[dst]) - 1] = '\0';
  seq_publish_pattern_locked(dst);
  seq_reclaim_retired_locked();
  atomic_fetch_add_int(&seq_generation[dst], 1);

  seq_edit_unlock();
  return 0;
}

void seq_scene_copy(int src, int dst) {
  if (src < 0 || src >= SCENE_MAX || dst < 0 || dst >= SCENE_MAX) return;
  if (src == dst) return;
  seq_edit_lock();
  seq_scenes[dst] = seq_scenes[src];
  seq_edit_unlock();
}

void seq_scene_chain(int scene_id, int repeats, int next_scene_id) {
  if (scene_id < 0 || scene_id >= SCENE_MAX) return;
  seq_edit_lock();
  seq_scenes[scene_id].loop_count = repeats > 0 ? repeats : 0;
  seq_scenes[scene_id].next_scene = (next_scene_id >= 0 && next_scene_id < SCENE_MAX) ? next_scene_id : -1;
  seq_edit_unlock();
}

int seq_scene_next_get(int scene_id) {
  if (scene_id < 0 || scene_id >= SCENE_MAX) return -1;
  return seq_scenes[scene_id].next_scene;
}

int seq_scene_loops_get(int scene_id) {
  if (scene_id < 0 || scene_id >= SCENE_MAX) return 0;
  return seq_scenes[scene_id].loop_count;
}

void seq_scene_define_ctr(int ctr_id, int scene_id, const int *patterns, int count) {
  if (ctr_id < 0) { seq_scene_define(scene_id, patterns, count); return; }
  int ps = sk_container_xlat_scene(ctr_id, scene_id, 1);
  if (ps < 0) return;
  seq_edit_lock();
  for (int l = 0; l < SCENE_LANES; l++) {
    int vp = (patterns && l < count) ? patterns[l] : -1;
    seq_scenes[ps].pattern[l] = (vp >= 0) ? sk_container_xlat_pattern(ctr_id, vp) : -1;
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
    skred_control_rack_event(SKRED_CONTROL_EVENT_RACK_SCENE_CUE, SAMPLE_COUNT_GET(),
      ctr_id, scene_id, -1, 0.0);
  }
}

void seq_scene_now_ctr(int ctr_id, int scene_id) {
  if (ctr_id < 0) { seq_scene_now(scene_id); return; }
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
  skred_control_rack_event(SKRED_CONTROL_EVENT_RACK_SCENE_CHANGE, SAMPLE_COUNT_GET(),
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
  skred_control_rack_event(SKRED_CONTROL_EVENT_RACK_SCENE_CUE, SAMPLE_COUNT_GET(),
    ctr_id, -1, -1, 0.0);
}

void seq_scene_pause_ctr(int ctr_id) {
  if (ctr_id < 0) { seq_scene_pause(); return; }
  const sk_container_t *c = sk_container_get(ctr_id);
  if (!c) return;
  seq_edit_lock();
  for (int vp = 0; vp < (int)c->pattern_limit; vp++) {
    int pp = c->p_map[vp];
    if (pp >= 0 && pp < PATTERNS_MAX && seq_state[pp] == SEQ_RUNNING) {
      seq_state_set_locked(pp, SEQ_PAUSED);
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
    if (pp >= 0 && pp < PATTERNS_MAX && seq_state[pp] == SEQ_PAUSED) {
      seq_state_set_locked(pp, 3);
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
  seq_scenes[ps_dst] = seq_scenes[ps_src];
  seq_edit_unlock();
}

void seq_scene_chain_ctr(int ctr_id, int scene_id, int repeats, int next_scene_id) {
  if (ctr_id < 0) { seq_scene_chain(scene_id, repeats, next_scene_id); return; }
  int ps = sk_container_xlat_scene(ctr_id, scene_id, 1);
  if (ps < 0) return;
  seq_edit_lock();
  seq_scenes[ps].loop_count = repeats > 0 ? repeats : 0;
  seq_scenes[ps].next_scene = (next_scene_id >= 0 && next_scene_id < SK_CTR_SCENE_MAX) ? next_scene_id : -1;
  seq_edit_unlock();
}

int seq_scene_next_get_ctr(int ctr_id, int scene_id) {
  if (ctr_id < 0) return seq_scene_next_get(scene_id);
  int ps = sk_container_xlat_scene(ctr_id, scene_id, 0);
  return (ps >= 0) ? seq_scenes[ps].next_scene : -1;
}

int seq_scene_loops_get_ctr(int ctr_id, int scene_id) {
  if (ctr_id < 0) return seq_scene_loops_get(scene_id);
  int ps = sk_container_xlat_scene(ctr_id, scene_id, 0);
  return (ps >= 0) ? seq_scenes[ps].loop_count : 0;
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
  int pp = seq_scenes[ps].pattern[lane];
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
  skred_control_rack_event(SKRED_CONTROL_EVENT_SONG_CUE, SAMPLE_COUNT_GET(),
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
      if (pp >= 0 && pp < PATTERNS_MAX) seq_state_set_locked(pp, SEQ_STOPPED);
    }
    c->active_scene = -1;
    c->pending_scene = -1;
    c->scene_stop_pending = 0;
    c->scene_loop_counter = 0;
    for (int l = 0; l < SCENE_LANES; l++) c->lane_pattern[l] = -1;
    skred_control_rack_event(SKRED_CONTROL_EVENT_RACK_SCENE_CHANGE, now,
      cid, -1, -1, 0.0);
  }
  seq_edit_unlock();
  skred_control_rack_event(SKRED_CONTROL_EVENT_SONG_CHANGE, now,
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
