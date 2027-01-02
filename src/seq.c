#include "synth-types.h"
#include "synth.h"
#include "seq.h"
#include "seq-internal.h"
#include "control-events.h"

#include "skqueue.h"
#include "portable_atomic.h"

static const skred_event_sink_t *s_seq_event_sink = NULL;
static void (*s_arranger_tick_fn)(uint64_t now) = NULL;
static void (*s_arranger_reset_fn)(void) = NULL;
static int (*s_ctr_owner_pattern_fn)(int pattern) = NULL;
static float (*s_ctr_rate_scale_fn)(int ctr_id) = NULL;
static double *(*s_ctr_var_bank_fn)(int ctr_id) = NULL;
static double (*s_stream_pull_fn)(int ctr_id, int stream_id) = NULL;
static uint64_t (*s_clock_sample_now_fn)(void) = NULL;
static double s_clock_sample_rate = 0.0;
static _Thread_local sk_seq_state_t *s_active_seq = NULL;
static double s_seq_fallback_vars[64];
static double *s_seq_global_vars = s_seq_fallback_vars;

static inline sk_seq_state_t *seq_active(void) {
  return s_active_seq ? s_active_seq : &skred_global_seq;
}

sk_seq_state_t *seq_bind(sk_seq_state_t *sq) {
  sk_seq_state_t *prev = s_active_seq;
  s_active_seq = sq;
  return prev;
}

sk_seq_state_t *seq_active_get(void) {
  return seq_active();
}

void seq_clock_hooks_set(uint64_t (*sample_now_fn)(void), double sample_rate) {
  s_clock_sample_now_fn = sample_now_fn;
  s_clock_sample_rate = sample_rate;
}

static inline uint64_t seq_sample_now_ctx(const sk_seq_state_t *sq) {
  if (sq && sq->use_clock_cursor) return sq->sample_cursor;
  return s_clock_sample_now_fn ? s_clock_sample_now_fn() : SAMPLE_COUNT_GET();
}

static inline double seq_sample_rate_ctx(const sk_seq_state_t *sq) {
  if (sq && sq->sample_rate > 0.0) return sq->sample_rate;
  return (s_clock_sample_rate > 0.0) ? s_clock_sample_rate : (double)MAIN_SAMPLE_RATE;
}

static inline uint64_t seq_sample_now(void) {
  return seq_sample_now_ctx(seq_active());
}

static inline double seq_sample_rate(void) {
  return seq_sample_rate_ctx(seq_active());
}

void seq_event_sink_set(const skred_event_sink_t *sink) {
  s_seq_event_sink = sink;
}

void seq_arranger_hooks_set(void (*tick_fn)(uint64_t now), void (*reset_fn)(void)) {
  s_arranger_tick_fn = tick_fn;
  s_arranger_reset_fn = reset_fn;
}

void seq_container_hooks_set(int (*owner_pattern_fn)(int pattern),
                             float (*rate_scale_fn)(int ctr_id),
                             double *(*var_bank_fn)(int ctr_id)) {
  s_ctr_owner_pattern_fn = owner_pattern_fn;
  s_ctr_rate_scale_fn = rate_scale_fn;
  s_ctr_var_bank_fn = var_bank_fn;
}

void seq_stream_pull_hook_set(double (*pull_fn)(int ctr_id, int stream_id)) {
  s_stream_pull_fn = pull_fn;
}

void seq_global_var_ptr_set(double *vars) {
  s_seq_global_vars = vars ? vars : s_seq_fallback_vars;
}

void seq_emit_pattern_event(uint32_t type, uint64_t sample, int pattern, int step) {
  if (s_seq_event_sink && s_seq_event_sink->pattern_event) {
    s_seq_event_sink->pattern_event(s_seq_event_sink->user, type, sample, pattern, step);
  }
}

void seq_emit_rack_event(uint32_t type, uint64_t sample, int id, int step, int tag, double value) {
  if (s_seq_event_sink && s_seq_event_sink->rack_event) {
    s_seq_event_sink->rack_event(s_seq_event_sink->user, type, sample, id, step, tag, value);
  }
}

static inline int seq_owner_pattern(int p) {
  return s_ctr_owner_pattern_fn ? s_ctr_owner_pattern_fn(p) : -1;
}

static inline float seq_owner_rate_scale(int ctr_id) {
  return (ctr_id >= 0 && s_ctr_rate_scale_fn) ? s_ctr_rate_scale_fn(ctr_id) : 1.0f;
}

static inline double *seq_owner_var_bank(int ctr_id) {
  if (ctr_id >= 0 && s_ctr_var_bank_fn) {
    double *vb = s_ctr_var_bank_fn(ctr_id);
    if (vb) return vb;
  }
  return s_seq_global_vars;
}

static inline double seq_pull_stream(int ctr_id, int stream_id) {
  return s_stream_pull_fn ? s_stream_pull_fn(ctr_id, stream_id) : 0.0;
}

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#include "portable_win.h"
#endif

sk_seq_state_t skred_global_seq = {
  .current_pattern = -1,
  .requested_frames_per_callback = SEQ_FRAMES_PER_CALLBACK,
  .active_scene = -1,
  .pending_scene = -1,
  .tempo_time_per_step = 240.0f / (120.0f * 16.0f),
  .tempo_subdivision_val = 16.0f,
  .scene_apply_tick = UINT64_MAX,
};

#include <stdlib.h>
#include <string.h>

typedef struct {
    int capacity;
    seq_step_t steps[];
} seq_step_snapshot_t;

typedef struct {
    void *ptr;
    uint64_t wait_epoch;
} seq_retire_entry_t;

#define SEQ_RETIRE_CAP (4096)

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

static void seq_publish_pattern_locked_ctx(sk_seq_state_t *sq, int pattern) {
    if (!sq) sq = seq_active();
    if (pattern < 0 || pattern >= PATTERNS_MAX) return;
    seq_pattern_storage_t *st = &sq->storage[pattern];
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
        (seq_step_snapshot_t *)(uintptr_t)atomic_load_uint64(&sq->published[pattern]);
    atomic_store_uint64(&sq->published[pattern], (uint64_t)(uintptr_t)new_snap);
    seq_retire_ptr_locked(old_snap);
}

static void seq_publish_pattern_locked(int pattern) {
    seq_publish_pattern_locked_ctx(seq_active(), pattern);
}

static const char *seq_step_source_ctx(const sk_seq_state_t *sq, int pattern, int step) {
    if (!sq) sq = seq_active();
    if (pattern < 0 || pattern >= PATTERNS_MAX || step < 0 || step >= sq->pattern_length[pattern]) {
        return "";
    }
    seq_step_snapshot_t *snap =
        (seq_step_snapshot_t *)(uintptr_t)atomic_load_uint64(&((sk_seq_state_t *)sq)->published[pattern]);
    if (!snap || step >= snap->capacity) return "";
    const char *s = snap->steps[step].source;
    return s ? s : "";
}

const char *seq_step_source(int pattern, int step) {
    return seq_step_source_ctx(seq_active(), pattern, step);
}

static const event_program_t *seq_step_program_ctx(const sk_seq_state_t *sq, int pattern, int step) {
    if (!sq) sq = seq_active();
    if (pattern < 0 || pattern >= PATTERNS_MAX || step < 0 || step >= sq->pattern_length[pattern]) {
        return &empty_program;
    }
    seq_step_snapshot_t *snap =
        (seq_step_snapshot_t *)(uintptr_t)atomic_load_uint64(&((sk_seq_state_t *)sq)->published[pattern]);
    if (!snap || step >= snap->capacity) return &empty_program;
    event_program_t *p = snap->steps[step].program;
    return p ? p : &empty_program;
}

const event_program_t *seq_step_program(int pattern, int step) {
    return seq_step_program_ctx(seq_active(), pattern, step);
}

char *seq_step_get(int pattern, int step) {
    return (char *)seq_step_source(pattern, step);
}

int scope_pattern_pointer = 0;
static simple_mutex_t seq_edit_mutex;
static int seq_edit_mutex_ready = 0;

static inline void seq_touch_pattern_locked_ctx(sk_seq_state_t *sq, int p) {
  if (!sq) sq = seq_active();
  if (p >= 0 && p < PATTERNS_MAX && p + 1 > sq->pattern_limit) {
    sq->pattern_limit = p + 1;
  }
}

static inline void seq_touch_pattern_locked(int p) {
  seq_touch_pattern_locked_ctx(seq_active(), p);
}

void seq_master_pattern_set(int p) {
  if (p < -1 || p >= PATTERNS_MAX) return;
  atomic_store_int(&seq_active()->master_pattern_idx, p);
}

int seq_master_pattern_get(void) {
  return atomic_load_int(&seq_active()->master_pattern_idx);
}

void seq_edit_lock(void) {
  simple_mutex_lock(&seq_edit_mutex);
}

void seq_edit_unlock(void) {
  simple_mutex_unlock(&seq_edit_mutex);
}

int tempo_set_subdivision_locked_ctx(sk_seq_state_t *sq, float bpm, float subdivision, int in_audio_thread) {
  if (!sq) sq = seq_active();
  if (!isfinite(bpm) || bpm < SEQ_TEMPO_MIN_BPM ||
      bpm > SEQ_TEMPO_MAX_BPM) return -1;
  if (!isfinite(subdivision) || subdivision <= 0.0f) subdivision = 16.0f;

  uint64_t now = seq_sample_now_ctx(sq);
  double samples_per_step = sq->tempo_time_per_step * seq_sample_rate_ctx(sq);
  double tick_origin = (double)sq->master_tick;

  if (samples_per_step > 0.0 && now > sq->sample_origin) {
    if (in_audio_thread) {
      double exact_sample = (double)sq->sample_origin +
                            ((double)(sq->master_tick - sq->tick_origin) * samples_per_step);
      sq->sample_origin = (uint64_t)exact_sample;
      tick_origin = (double)sq->master_tick;
    } else {
      tick_origin = sq->tick_origin +
        ((double)(now - sq->sample_origin) / samples_per_step);
      if (tick_origin < (double)sq->master_tick) tick_origin = (double)sq->master_tick;
      sq->sample_origin = now;
    }
  } else {
    sq->sample_origin = now;
  }

  sq->tick_origin = tick_origin;
  sq->tempo_subdivision_val = subdivision;
  float step_freq_hz = (bpm * subdivision) / 240.0f;
  float time_per_step = 1.0f / step_freq_hz;
  sq->tempo_time_per_step = time_per_step;
  atomic_store_int(&sq->tempo_step_micros, (int)(time_per_step * 1000000.0f + 0.5f));
  atomic_store_int(&sq->tempo_bpm_milli, (int)(bpm * 1000.0f + 0.5f));

  return 0;
}

int tempo_set_subdivision_locked(float bpm, float subdivision, int in_audio_thread) {
  return tempo_set_subdivision_locked_ctx(seq_active(), bpm, subdivision, in_audio_thread);
}

int tempo_set_subdivision_ctx(sk_seq_state_t *sq, float bpm, float subdivision) {
  seq_edit_lock();
  int res = tempo_set_subdivision_locked_ctx(sq, bpm, subdivision, 0);
  seq_edit_unlock();
  return res;
}

int tempo_set_subdivision(float bpm, float subdivision) {
  return tempo_set_subdivision_ctx(seq_active(), bpm, subdivision);
}

int tempo_set_ctx(sk_seq_state_t *sq, float bpm) {
  return tempo_set_subdivision_ctx(sq, bpm, 16.0f);
}

int tempo_set(float bpm) {
  return tempo_set_ctx(seq_active(), bpm);
}

float tempo_bpm_get_ctx(const sk_seq_state_t *sq) {
  if (!sq) sq = seq_active();
  return (float)atomic_load_int(&((sk_seq_state_t *)sq)->tempo_bpm_milli) / 1000.0f;
}

float tempo_bpm_get(void) {
  return tempo_bpm_get_ctx(seq_active());
}

float tempo_subdivision_get(void) {
  return seq_active()->tempo_subdivision_val;
}

float tempo_step_seconds_get(void) {
  return (float)atomic_load_int(&seq_active()->tempo_step_micros) / 1000000.0f;
}

void seq_rewind(void) {
  sk_seq_state_t *sq = seq_active();
  seq_edit_lock();
  sq->sample_origin = seq_sample_now_ctx(sq);
  sq->tick_origin = 0.0;
  sq->master_tick = 0;
  for (int p = 0; p < sq->pattern_limit; p++) {
    sq->pattern_start_sample[p] = sq->sample_origin;
    sq->pattern_step_count[p] = 0;
  }
  seq_edit_unlock();
}

uint64_t seq_master_tick(void) {
  seq_edit_lock();
  uint64_t tick = seq_active()->master_tick;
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
  for (int s = seq_active()->storage[p].capacity - 1; s >= 0; s--) {
    if (seq_active()->storage[p].steps[s].source && seq_active()->storage[p].steps[s].source[0] != '\0') return s + 1;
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

static void seq_scene_apply_locked(sk_seq_state_t *sq, int scene_id, uint64_t now) {
  if (!sq) sq = seq_active();
  if (scene_id < 0 || scene_id >= SCENE_MAX) return;
  seq_scene_t *sc = &sq->scenes[scene_id];
  for (int lane = 0; lane < SCENE_LANES; lane++) {
    int old_pat = sq->lane_pattern[lane];
    int new_pat = sc->pattern[lane];
    if (old_pat != new_pat) {
      if (old_pat >= 0 && old_pat < PATTERNS_MAX) {
        seq_state_set_locked_ctx(sq, old_pat, SEQ_STOPPED);
      }
      if (new_pat >= 0 && new_pat < PATTERNS_MAX) {
        seq_state_set_locked_ctx(sq, new_pat, SEQ_RUNNING);
        if (sq->pattern_rate[new_pat] > 0.0f || sq->pattern_hz[new_pat] > 0.0f || sq->pattern_swing[new_pat] > 50.0f) {
          sq->pattern_start_sample[new_pat] = now;
          sq->pattern_step_count[new_pat] = 0;
        }
      }
      sq->lane_pattern[lane] = new_pat;
    }
  }
  sq->active_scene = scene_id;
  sq->pending_scene = -1;
  sq->scene_loop_counter = 0;
  sq->scene_apply_tick = sq->master_tick;
  seq_emit_pattern_event(SKRED_CONTROL_EVENT_SCENE_CHANGE, now, scene_id, 0);
}

uint64_t seq_master_tick_get(void) {
  return seq_active()->master_tick;
}

void seq_pattern_clock_reset_locked_ctx(sk_seq_state_t *sq, int p, uint64_t now) {
  if (!sq) sq = seq_active();
  if (p < 0 || p >= PATTERNS_MAX) return;
  sq->pattern_start_sample[p] = now;
  sq->pattern_step_count[p] = 0;
}

void seq_pattern_clock_reset_locked(int p, uint64_t now) {
  seq_pattern_clock_reset_locked_ctx(seq_active(), p, now);
}

int seq_downbeat_for_pattern(int p) {
  sk_seq_state_t *sq = seq_active();
  if (p < 0 || p >= PATTERNS_MAX || sq->state[p] != SEQ_RUNNING || sq->pattern_length[p] <= 0)
    return 0;
  int m = sq->modulo[p] > 0 ? sq->modulo[p] : 1;
  if ((sq->master_tick % (uint64_t)m) != 0) return 0;
  int64_t t0 = (int64_t)(sq->master_tick / (uint64_t)m);
  int len = sq->pattern_length[p];
  int step0 = (int)(((t0 - sq->offset[p]) % (int64_t)len + (int64_t)len) % (int64_t)len);
  return step0 == 0;
}

static void seq_step_goto_locked_ctx(sk_seq_state_t *sq, int pattern, int step) {
  if (!sq) sq = seq_active();
  if (pattern < 0 || pattern >= PATTERNS_MAX) return;
  int len = sq->pattern_length[pattern];
  if (len == 0 || step < 0 || step >= len) return;
  int mod = sq->modulo[pattern] > 0 ? sq->modulo[pattern] : 1;
  int64_t ticks_so_far = (int64_t)(sq->master_tick / (uint64_t)mod);
  sq->offset[pattern] = (ticks_so_far + 1) - (int64_t)step;
}

/* @stage seq_pattern_clock
 * @title            Pattern Timeline Clock, Downbeat Sync, & Step Dispatch
 * @scope            engine
 * @rate             sample
 * @phase            sequencer
 * @reads            [tempo_time_per_step, seq_sample_origin, seq_tick_origin, master_tick, seq_active()->state, seq_active()->modulo, seq_active()->pattern_length, seq_active()->pointer, seq_offset, seq_active()->pending_state, seq_active()->control_events, seq_active()->mute]
 * @writes           [master_tick, seq_active()->pointer, seq_offset, seq_active()->state, seq_active()->pending_state, seq_active()->current_pattern]
 * @configures       [bpm, tempo, pat, play, stop]
 * @consumes         [now, program_fn]
 * @produces         []
 * @depends          []
 * @early_exit       simple_mutex_trylock(&seq_edit_mutex) == 0
 */
static void do_pattern_ctx(sk_seq_state_t *sq, uint64_t now,
    void (*program_fn)(int pattern, int step, const event_program_t *program)) {
  if (!sq) sq = seq_active();
  atomic_fetch_add_uint64(&seq_audio_epoch, 1);
  // Advance the master clock from the absolute sample timeline rather than
  // callback cadence so larger buffers do not smear beat timing.
  double samples_per_step = sq->tempo_time_per_step * seq_sample_rate_ctx(sq);
  if (samples_per_step > 0.0 && now >= sq->sample_origin) {
    uint64_t target_tick = (uint64_t)(sq->tick_origin +
      ((double)(now - sq->sample_origin) / samples_per_step));
    if (target_tick > sq->master_tick &&
        target_tick - sq->master_tick >= SEQ_MAX_CATCHUP_TICKS)
      sq->master_tick = target_tick - (SEQ_MAX_CATCHUP_TICKS - 1);
    while (sq->master_tick <= target_tick) {
      if (sq->scene_stop_pending || sq->pending_scene >= 0 || (sq->active_scene >= 0 && (sq->scenes[sq->active_scene].next_scene >= 0 || sq->scenes[sq->active_scene].loop_count > 0))) {
        int mp = atomic_load_int(&sq->master_pattern_idx);
        int mp_running = (mp >= 0 && mp < PATTERNS_MAX &&
                          sq->state[mp] == SEQ_RUNNING);
        int scene_trigger = 0;
        if (mp_running) {
          int mp_mod = sq->modulo[mp] > 0 ? sq->modulo[mp] : 1;
          if ((sq->master_tick % (uint64_t)mp_mod) == 0) {
            int64_t t0 = (int64_t)(sq->master_tick / (uint64_t)mp_mod);
            int mp_len = sq->pattern_length[mp] > 0 ? sq->pattern_length[mp] : 1;
            int step0 = (int)((((t0 - sq->offset[mp]) % (int64_t)mp_len) +
                               (int64_t)mp_len) % (int64_t)mp_len);
            scene_trigger = (step0 == 0);
          }
        } else {
          int ref_p = -1;
          if (sq->active_scene >= 0) {
            for (int l = 0; l < SCENE_LANES; l++) {
              int lp = sq->lane_pattern[l];
              if (lp >= 0 && lp < PATTERNS_MAX &&
                  sq->state[lp] == SEQ_RUNNING && sq->pattern_length[lp] > 0) {
                ref_p = lp;
                break;
              }
            }
          }
          if (ref_p >= 0) {
            int ref_mod = sq->modulo[ref_p] > 0 ? sq->modulo[ref_p] : 1;
            if ((sq->master_tick % (uint64_t)ref_mod) == 0) {
              int64_t t0 = (int64_t)(sq->master_tick / (uint64_t)ref_mod);
              int ref_len = sq->pattern_length[ref_p];
              int step0 = (int)((((t0 - sq->offset[ref_p]) % (int64_t)ref_len) +
                                 (int64_t)ref_len) % (int64_t)ref_len);
              scene_trigger = (step0 == 0);
            }
          } else {
            int any_running = 0;
            for (int p = 0; p < sq->pattern_limit; p++) {
              if (sq->state[p] == SEQ_RUNNING) {
                any_running = 1;
                break;
              }
            }
            if (any_running) {
              scene_trigger = (sq->master_tick % 16 == 0);
            }
          }
        }
        if (scene_trigger) {
          if (sq->scene_stop_pending) {
            /* Outro / scene_stop reached downbeat: clean musical stop */
            for (int p = 0; p < sq->pattern_limit; p++) {
              seq_state_set_locked_ctx(sq, p, SEQ_STOPPED);
            }
            sq->active_scene = -1;
            sq->pending_scene = -1;
            sq->scene_loop_counter = 0;
            sq->scene_stop_pending = 0;
            for (int l = 0; l < SCENE_LANES; l++) {
              sq->lane_pattern[l] = -1;
            }
          } else if (sq->pending_scene >= 0) {
            seq_scene_apply_locked(sq, sq->pending_scene, now);
          } else if (sq->active_scene >= 0 && sq->scenes[sq->active_scene].loop_count > 0) {
            if (sq->scene_apply_tick != sq->master_tick) {
              sq->scene_loop_counter++;
              if (sq->scene_loop_counter >= sq->scenes[sq->active_scene].loop_count) {
                if (sq->scenes[sq->active_scene].next_scene >= 0) {
                  seq_scene_apply_locked(sq, sq->scenes[sq->active_scene].next_scene, now);
                } else {
                  /* Outro reached end of repeat count without a next scene: clean musical stop */
                  for (int p = 0; p < sq->pattern_limit; p++) {
                    seq_state_set_locked_ctx(sq, p, SEQ_STOPPED);
                  }
                  sq->active_scene = -1;
                  sq->pending_scene = -1;
                  sq->scene_loop_counter = 0;
                  for (int l = 0; l < SCENE_LANES; l++) {
                    sq->lane_pattern[l] = -1;
                  }
                  seq_emit_pattern_event(SKRED_CONTROL_EVENT_SCENE_CHANGE, now, -1, 0);
                }
              }
            }
          }
        }
      }
      if (s_arranger_tick_fn) s_arranger_tick_fn(now);
      for (int p = 0; p < sq->pattern_limit; p++) {
        if (sq->pending_state[p] > 0) {
          int mod = sq->modulo[p] > 0 ? sq->modulo[p] : 1;
          int len = sq->pattern_length[p] > 0 ? sq->pattern_length[p] : 1;
          int mp = atomic_load_int(&sq->master_pattern_idx);
          int mp_running = (mp >= 0 && mp < PATTERNS_MAX &&
                            sq->state[mp] == SEQ_RUNNING);
          int trigger = 0;

          if (mp_running && mp != p) {
            /* Wait for the master pattern's step 0 tick before starting */
            int mp_mod = sq->modulo[mp] > 0 ? sq->modulo[mp] : 1;
            if ((sq->master_tick % (uint64_t)mp_mod) == 0) {
              int64_t t0 = (int64_t)(sq->master_tick / (uint64_t)mp_mod);
              int mp_len = sq->pattern_length[mp] > 0 ? sq->pattern_length[mp] : 1;
              int step0 = (int)((((t0 - sq->offset[mp]) % (int64_t)mp_len) +
                                 (int64_t)mp_len) % (int64_t)mp_len);
              trigger = (step0 == 0);
            }
          } else {
            /* No master pattern active: wait for THIS pattern's own step 0 */
            if ((sq->master_tick % (uint64_t)mod) == 0) {
              int64_t tp = (int64_t)(sq->master_tick / (uint64_t)mod);
              int64_t raw = tp - sq->offset[p];
              int cur_step = (int)(((raw % (int64_t)len) + (int64_t)len) % (int64_t)len);
              trigger = (cur_step == 0);
            }
          }

          if (trigger) {
            if (sq->pending_state[p] == 1) {
              sq->state[p] = SEQ_RUNNING;
              int64_t ticks_so_far = (int64_t)(sq->master_tick / (uint64_t)mod);
              sq->offset[p] = ticks_so_far;
              sq->pointer[p] = 0;
              if (sq->control_events[p]) {
                seq_emit_pattern_event(SKRED_CONTROL_EVENT_PATTERN_DOWNBEAT_SWITCH, now, p, 1);
              }
            } else if (sq->pending_state[p] == 2) {
              sq->state[p] = SEQ_STOPPED;
              sq->pointer[p] = 0;
              sq->offset[p] = 0;
              if (sq->control_events[p]) {
                seq_emit_pattern_event(SKRED_CONTROL_EVENT_PATTERN_DOWNBEAT_SWITCH, now, p, 0);
              }
            }
            sq->pending_state[p] = 0;
          }
        }
      }
      if (s_arranger_tick_fn) s_arranger_tick_fn(now);
      for (int p = 0; p < sq->pattern_limit; p++) {
        if (sq->state[p] != SEQ_RUNNING) continue;
        if (sq->pattern_rate[p] > 0.0f || sq->pattern_hz[p] > 0.0f || sq->pattern_swing[p] > 50.0f) continue;
      int p_ctr_m = seq_owner_pattern(p);
      if (p_ctr_m >= 0 && seq_owner_rate_scale(p_ctr_m) != 1.0f) continue;
        if ((sq->master_tick % (uint64_t)sq->modulo[p]) != 0) continue;

        int len = sq->pattern_length[p];
        if (len == 0) continue;

        int64_t ticks_so_far = (int64_t)(sq->master_tick / (uint64_t)sq->modulo[p]);
        int64_t raw = ticks_so_far - sq->offset[p];
        int step = (int)(((raw % (int64_t)len) + (int64_t)len) % (int64_t)len);

        sq->pointer[p] = step;

        if (sq->control_events[p]) {
          if (step == 0)
            seq_emit_pattern_event(SKRED_CONTROL_EVENT_PATTERN_START, now, p, step);
          seq_emit_pattern_event(SKRED_CONTROL_EVENT_PATTERN_STEP, now, p, step);
        }
        sq->current_pattern = p;
        const char *step_str = seq_step_source_ctx(sq, p, step);
        if (step_str[0] == '-') {
          if (step_str[0] == '-' && step_str[1] == 'j') {
            int jump_step = 0;
            if (step_str[2] == '$') {
              int var_id = atoi(&step_str[3]);
              if (var_id >= 0 && var_id < 64) {
                double *vbank = seq_owner_var_bank(seq_owner_pattern(p));
                jump_step = (int)vbank[var_id];
              }
            } else if (step_str[2] == '&') {
              int stream_id = atoi(&step_str[3]);
              if (stream_id >= 0 && stream_id < 128) {
                jump_step = (int)seq_pull_stream(seq_owner_pattern(p), stream_id);
              }
            } else {
              jump_step = atoi(&step_str[2]);
            }
            if (jump_step >= 0) {
              seq_step_goto_locked_ctx(sq, p, jump_step);
            }
          } else if (step_str[1] == 's') {
            double condition_val = 0.0;
            if (step_str[2] == '$') {
              int var_id = atoi(&step_str[3]);
              if (var_id >= 0 && var_id < 64) {
                double *vbank = seq_owner_var_bank(seq_owner_pattern(p));
                condition_val = vbank[var_id];
              }
            } else if (step_str[2] == '&') {
              int stream_id = atoi(&step_str[3]);
              if (stream_id >= 0 && stream_id < 128) {
                condition_val = seq_pull_stream(seq_owner_pattern(p), stream_id);
              }
            } else {
              condition_val = atof(&step_str[2]);
            }
            if (condition_val != 0.0) {
              if (sq->control_events[p])
                seq_emit_pattern_event(SKRED_CONTROL_EVENT_PATTERN_END, now, p, step);
              sq->state[p] = SEQ_STOPPED;
              sq->pointer[p] = 0;
              sq->offset[p] = 0;
            }
          } else if (step_str[1] >= '0' && step_str[1] <= '9') {
            int target_p = atoi(&step_str[1]);
            if (target_p >= 0 && target_p < PATTERNS_MAX &&
                (target_p == p || (sq->state[target_p] == SEQ_RUNNING && sq->pointer[target_p] == 0))) {
              sq->offset[p] = ticks_so_far;
              step = 0;
              sq->pointer[p] = 0;
              if (program_fn && sq->mute[p] == 0) program_fn(p, step, seq_step_program_ctx(sq, p, step));
            } else {
              sq->offset[p] = ticks_so_far - step;
              if (sq->control_events[p])
                seq_emit_pattern_event(SKRED_CONTROL_EVENT_PATTERN_WAIT, now,
                  p, step);
            }
          } else {
            if (sq->control_events[p])
              seq_emit_pattern_event(SKRED_CONTROL_EVENT_PATTERN_END, now,
                p, step);
            sq->state[p] = SEQ_STOPPED;
            sq->pointer[p] = 0;
            sq->offset[p] = 0;
          }
        } else {
          if (program_fn && sq->mute[p] == 0) program_fn(p, step, seq_step_program_ctx(sq, p, step));
          if (sq->control_events[p] &&
              (step == len - 1 || (seq_step_source_ctx(sq, p, step + 1)[0] == '-'))) {
            seq_emit_pattern_event(SKRED_CONTROL_EVENT_PATTERN_END, now,
              p, step);
          }
        }
        sq->current_pattern = -1;
      }
      sq->master_tick++;
    }
    for (int p = 0; p < sq->pattern_limit; p++) {
      if (sq->state[p] != SEQ_RUNNING || sq->pattern_length[p] == 0) continue;
      int p_ctr = seq_owner_pattern(p);
      float rs = (p_ctr >= 0) ? seq_owner_rate_scale(p_ctr) : 1.0f;
      if (sq->pattern_rate[p] <= 0.0f && sq->pattern_hz[p] <= 0.0f && sq->pattern_swing[p] <= 50.0f && rs == 1.0f) continue;

      double sps = 0.0;
      if (sq->pattern_hz[p] > 0.0f) {
        sps = (seq_sample_rate_ctx(sq) / (double)sq->pattern_hz[p]) / (double)rs;
      } else if (sq->pattern_rate[p] > 0.0f) {
        double bpm = (double)tempo_bpm_get_ctx(sq);
        if (bpm <= 0.0) bpm = 120.0;
        double seconds_per_bar = 240.0 / bpm;
        sps = ((seconds_per_bar / (double)sq->pattern_rate[p]) * seq_sample_rate_ctx(sq)) / (double)rs;
      } else {
        double samples_per_step = sq->tempo_time_per_step * seq_sample_rate_ctx(sq);
        double mod = (double)(sq->modulo[p] > 0 ? sq->modulo[p] : 1);
        sps = (samples_per_step * mod) / (double)rs;
      }
      if (sps <= 0.0 || now < sq->pattern_start_sample[p]) continue;

      double sw = (sq->pattern_swing[p] > 50.0f) ? (((double)sq->pattern_swing[p] - 50.0) / 50.0) : 0.0;
      uint64_t approx_step = (uint64_t)((double)(now - sq->pattern_start_sample[p]) / sps);
      if (approx_step > sq->pattern_step_count[p] &&
          approx_step - sq->pattern_step_count[p] >= SEQ_MAX_CATCHUP_TICKS) {
        sq->pattern_step_count[p] = approx_step - (SEQ_MAX_CATCHUP_TICKS - 1);
      }
      for (;;) {
        uint64_t k = sq->pattern_step_count[p];
        double step_pos = (double)k + ((k & 1ULL) ? sw : 0.0);
        uint64_t fire_sample = sq->pattern_start_sample[p] + (uint64_t)(step_pos * sps);
        if (fire_sample > now) break;
        int len = sq->pattern_length[p];
        int step = (int)(k % (uint64_t)len);
        sq->pointer[p] = step;
        if (sq->control_events[p]) {
          if (step == 0)
            seq_emit_pattern_event(SKRED_CONTROL_EVENT_PATTERN_START, now, p, step);
          seq_emit_pattern_event(SKRED_CONTROL_EVENT_PATTERN_STEP, now, p, step);
        }
        sq->current_pattern = p;
        if (program_fn && sq->mute[p] == 0) {
          program_fn(p, step, seq_step_program_ctx(sq, p, step));
        }
        sq->current_pattern = -1;
        sq->pattern_step_count[p]++;
      }
    }
  }
  atomic_fetch_add_uint64(&seq_audio_epoch, 1);
}
/* @end seq_pattern_clock */

int seq_next_boundary_ctx(sk_seq_state_t *sq, uint64_t now, uint64_t limit, uint64_t *boundary) {
  if (!sq) sq = seq_active();
  if (!boundary || limit < now) return 0;
  uint64_t next = UINT64_MAX;
  uint64_t queued;
  if (queue_peek_timestamp(&seq_q, &queued)) {
    if (queued <= now) next = now;
    else if (queued <= limit) next = queued;
  }

  atomic_fetch_add_uint64(&seq_audio_epoch, 1);
  {
    double samples_per_step = sq->tempo_time_per_step * seq_sample_rate_ctx(sq);
    uint64_t pattern_tick = UINT64_MAX;
    for (int p = 0; p < sq->pattern_limit; p++) {
      if (sq->state[p] != SEQ_RUNNING || sq->pattern_length[p] == 0) continue;
      int p_ctr = seq_owner_pattern(p);
      float rs = (p_ctr >= 0) ? seq_owner_rate_scale(p_ctr) : 1.0f;
      if (sq->pattern_rate[p] > 0.0f || sq->pattern_hz[p] > 0.0f || sq->pattern_swing[p] > 50.0f || rs != 1.0f) {
        double sps = 0.0;
        if (sq->pattern_hz[p] > 0.0f) {
          sps = (seq_sample_rate_ctx(sq) / (double)sq->pattern_hz[p]) / (double)rs;
        } else if (sq->pattern_rate[p] > 0.0f) {
          double bpm = (double)tempo_bpm_get_ctx(sq);
          if (bpm <= 0.0) bpm = 120.0;
          double seconds_per_bar = 240.0 / bpm;
          sps = ((seconds_per_bar / (double)sq->pattern_rate[p]) * seq_sample_rate_ctx(sq)) / (double)rs;
        } else {
          double mod = (double)(sq->modulo[p] > 0 ? sq->modulo[p] : 1);
          sps = (samples_per_step * mod) / (double)rs;
        }
        if (sps > 0.0) {
          double sw = (sq->pattern_swing[p] > 50.0f) ? (((double)sq->pattern_swing[p] - 50.0) / 50.0) : 0.0;
          uint64_t k = sq->pattern_step_count[p];
          double step_pos = (double)k + ((k & 1ULL) ? sw : 0.0);
          uint64_t cand = sq->pattern_start_sample[p] + (uint64_t)(step_pos * sps);
          if (cand <= now) cand = now;
          if (cand <= limit && cand < next) next = cand;
        }
        continue;
      }
      uint64_t modulo = (uint64_t)sq->modulo[p];
      uint64_t remainder = sq->master_tick % modulo;
      uint64_t candidate = sq->master_tick + (remainder ? modulo - remainder : 0);
      if (candidate < pattern_tick) pattern_tick = candidate;
    }
    if (samples_per_step > 0.0 && pattern_tick != UINT64_MAX) {
      double sample = (double)sq->sample_origin +
        (((double)pattern_tick - sq->tick_origin) * samples_per_step);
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

void seq_ctx(sk_seq_state_t *sq, uint64_t now, void (*event_fn)(const event_t *event),
    void (*program_fn)(int pattern, int step,
      const event_program_t *program)) {
  if (!sq) sq = seq_active();
  struct timespec ts1, ts2;
  clock_gettime(CLOCK_MONOTONIC, &ts1);

  //BEN_MARK_A(bench, benchp, 0, bencho);

  do_event(now, event_fn);
  do_pattern_ctx(sq, now, program_fn);

  //BEN_MARK_B(bench, benchp, bencho);

  clock_gettime(CLOCK_MONOTONIC, &ts2);
  uint64_t ns = (uint64_t)(ts2.tv_sec - ts1.tv_sec) * 1000000000ULL + (uint64_t)(ts2.tv_nsec - ts1.tv_nsec);
  atomic_store_int(&seq_last_overhead_ns, (int)ns);
  int cur_max = atomic_load_int(&seq_max_overhead_ns);
  if ((int)ns > cur_max) atomic_store_int(&seq_max_overhead_ns, (int)ns);
}

int seq_next_boundary(uint64_t now, uint64_t limit, uint64_t *boundary) {
  return seq_next_boundary_ctx(seq_active(), now, limit, boundary);
}

void do_pattern(uint64_t now,
    void (*program_fn)(int pattern, int step, const event_program_t *program)) {
  do_pattern_ctx(seq_active(), now, program_fn);
}

void seq(uint64_t now, void (*event_fn)(const event_t *event),
    void (*program_fn)(int pattern, int step,
      const event_program_t *program)) {
  seq_ctx(seq_active(), now, event_fn, program_fn);
}

static void pattern_reset_locked_ctx(sk_seq_state_t *sq, int p) {
  if (p < 0 || p >= PATTERNS_MAX) return;
  sq->pointer[p] = 0;
  sq->state[p] = SEQ_STOPPED;
  sq->modulo[p] = 1;
  sq->mute[p] = 0;
  sq->control_events[p] = 0;
  sq->pattern_length[p] = 0;
  sq->explicit_length[p] = 0;
  sq->pattern_rate[p] = 0.0f;
  sq->pattern_hz[p] = 0.0f;
  sq->pattern_swing[p] = 50.0f;
  sq->pattern_start_sample[p] = 0;
  sq->pattern_step_count[p] = 0;
  sq->offset[p] = 0;
  seq_step_t *old_steps = sq->storage[p].steps;
  int old_cap = sq->storage[p].capacity;
  sq->storage[p].steps = NULL;
  sq->storage[p].capacity = 0;
  seq_publish_pattern_locked_ctx(sq, p);
  for (int s = 0; s < old_cap; s++) {
    seq_retire_ptr_locked(old_steps[s].source);
    seq_retire_ptr_locked(old_steps[s].program);
  }
  free(old_steps);
  sq->text[p][0] = '\0';
  atomic_fetch_add_int(&sq->generation[p], 1);
  seq_reclaim_retired_locked();
}

void pattern_reset_ctx(sk_seq_state_t *sq, int p) {
  if (!sq) sq = seq_active();
  seq_edit_lock();
  if (p < 0) {
    for (int i = 0; i < sq->pattern_limit; i++) {
      pattern_reset_locked_ctx(sq, i);
    }
    sq->pattern_limit = 0;
  } else {
    pattern_reset_locked_ctx(sq, p);
  }
  seq_edit_unlock();
}

void pattern_reset(int p) {
  pattern_reset_ctx(seq_active(), p);
}

void seq_init_ctx(sk_seq_state_t *sq) {
  if (!sq) sq = seq_active();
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
  atomic_store_int(&sq->tempo_step_micros, 125000);
  atomic_store_int(&sq->tempo_bpm_milli, 120000);
  atomic_store_int(&sq->master_pattern_idx, 0); /* pattern 0 is master by default */
  sq->tempo_subdivision_val = 16.0f;
  sq->tempo_time_per_step = 0.125f;
  sq->scene_apply_tick = UINT64_MAX;
  sq->scene_stop_pending = 0;
  seq_edit_lock();
  sq->sample_origin = seq_sample_now_ctx(sq);
  sq->tick_origin = 0.0;
  sq->master_tick = 0;
  for (int s = 0; s < SCENE_MAX; s++) {
    for (int l = 0; l < SCENE_LANES; l++) {
      sq->scenes[s].pattern[l] = -1;
    }
    sq->scenes[s].next_scene = -1;
    sq->scenes[s].loop_count = 0;
  }
  for (int l = 0; l < SCENE_LANES; l++) {
    sq->lane_pattern[l] = -1;
  }
  sq->active_scene = -1;
  sq->pending_scene = -1;
  sq->scene_loop_counter = 0;
  if (s_arranger_reset_fn) s_arranger_reset_fn();
  for (int p = 0; p < PATTERNS_MAX; p++) {
    atomic_store_int(&sq->generation[p], 0);
    pattern_reset_locked_ctx(sq, p);
  }
  sq->pattern_limit = 0;
  seq_edit_unlock();
}

void seq_init(void) {
  seq_init_ctx(seq_active());
}

int queue_event(uint64_t when, const event_t *event, int tag) {
  return queue_put_event(&seq_q, when, tag, NULL, event) ? 0 : -1;
}

void seq_modulo_set_locked(int pattern, int m) {
  if (pattern < 0 || pattern >= PATTERNS_MAX) return;
  seq_touch_pattern_locked(pattern);
  if (m < 1) m = 1;
  if (seq_active()->modulo[pattern] != m) {
    int cur_step = seq_active()->pointer[pattern];
    seq_active()->modulo[pattern] = m;
    int64_t ticks_so_far = (int64_t)(seq_active()->master_tick / (uint64_t)m);
    seq_active()->offset[pattern] = ticks_so_far - (int64_t)cur_step;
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
  seq_active()->mute[pattern] = state;
  seq_edit_unlock();
}

void seq_control_events_set(int pattern, int state) {
  if (pattern < 0 || pattern >= PATTERNS_MAX) return;
  seq_edit_lock();
  seq_active()->control_events[pattern] = state != 0;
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
      size_t prog_size = offsetof(event_program_t, op) + (size_t)program->count * sizeof(program_op_t);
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

  seq_pattern_storage_t *st = &seq_active()->storage[pattern];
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

  int prev_len = seq_active()->pattern_length[pattern];
  char *old_source = st->steps[step].source;
  event_program_t *old_program = st->steps[step].program;

  st->steps[step].source = new_source;
  st->steps[step].program = new_program;

  if (seq_active()->explicit_length[pattern] > 0) {
    if (step >= seq_active()->explicit_length[pattern]) {
      seq_active()->explicit_length[pattern] = step + 1;
      seq_active()->pattern_length[pattern] = step + 1;
    } else {
      seq_active()->pattern_length[pattern] = seq_active()->explicit_length[pattern];
    }
  } else if (is_empty && prev_len > 0 && step < prev_len) {
    /* Clearing a step inside an implicit-length pattern keeps its length intact */
    seq_active()->explicit_length[pattern] = prev_len;
    seq_active()->pattern_length[pattern] = prev_len;
  } else {
    int computed = pattern_length_compute(pattern);
    if (is_empty && step >= prev_len) {
      seq_active()->explicit_length[pattern] = step + 1;
      seq_active()->pattern_length[pattern] = step + 1;
    } else {
      seq_active()->pattern_length[pattern] = computed;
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
  int step = seq_active()->pattern_length[pattern];
  seq_edit_unlock();
  return seq_step_set(pattern, step, source, program);
}

int seq_step_delete(int pattern, int step) {
  if (pattern < 0 || pattern >= PATTERNS_MAX || step < 0) return -1;
  seq_edit_lock();
  seq_touch_pattern_locked(pattern);
  int cur_len = seq_active()->pattern_length[pattern];
  if (step >= cur_len) {
    seq_edit_unlock();
    return -1;
  }
  seq_pattern_storage_t *st = &seq_active()->storage[pattern];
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
  if (seq_active()->explicit_length[pattern] > 0) {
    seq_active()->explicit_length[pattern] = new_len;
    seq_active()->pattern_length[pattern] = new_len;
  } else {
    seq_active()->pattern_length[pattern] = new_len > 0 ? new_len : 0;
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
  int cur_len = seq_active()->pattern_length[pattern];
  if (step > cur_len) step = cur_len;
  int need = cur_len + 1;
  seq_pattern_storage_t *st = &seq_active()->storage[pattern];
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
  seq_active()->pattern_length[pattern] = need;
  if (seq_active()->explicit_length[pattern] > 0) {
    seq_active()->explicit_length[pattern] = need;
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
    if (len < seq_active()->pattern_length[pattern]) {
      for (int i = len; i < seq_active()->storage[pattern].capacity; i++) {
        seq_retire_ptr_locked(seq_active()->storage[pattern].steps[i].source);
        seq_active()->storage[pattern].steps[i].source = NULL;
        seq_retire_ptr_locked(seq_active()->storage[pattern].steps[i].program);
        seq_active()->storage[pattern].steps[i].program = NULL;
      }
      seq_publish_pattern_locked(pattern);
      seq_reclaim_retired_locked();
    }
    seq_active()->explicit_length[pattern] = len;
    seq_active()->pattern_length[pattern] = len;
  } else {
    seq_active()->explicit_length[pattern] = 0;
    seq_active()->pattern_length[pattern] = pattern_length_compute(pattern);
  }
  seq_edit_unlock();
}

int seq_pattern_length_get(int pattern) {
  if (pattern < 0 || pattern >= PATTERNS_MAX) return 0;
  return seq_active()->pattern_length[pattern];
}

// Jump to a specific step on the next tick. Adjusts seq_offset so that
// (ticks_so_far + 1 - offset) % len == step.
void seq_step_goto_locked(int pattern, int step) {
  seq_step_goto_locked_ctx(seq_active(), pattern, step);
}

void seq_step_goto(int pattern, int step) {
  seq_edit_lock();
  seq_step_goto_locked(pattern, step);
  seq_edit_unlock();
}

void seq_state_set_locked_ctx(sk_seq_state_t *sq, int p, int state) {
  if (!sq) sq = seq_active();
  if (p < 0 || p >= PATTERNS_MAX) return;
  seq_touch_pattern_locked_ctx(sq, p);
  switch (state) {
    case 0: // stop
      sq->state[p] = SEQ_STOPPED;
      sq->pointer[p] = 0;
      sq->offset[p] = 0;
      sq->pattern_step_count[p] = 0;
      break;
    case 1: // start
      sq->state[p] = SEQ_RUNNING;
      sq->pattern_start_sample[p] = seq_sample_now_ctx(sq);
      sq->pattern_step_count[p] = 0;
      if (sq->pattern_rate[p] > 0.0f || sq->pattern_hz[p] > 0.0f || sq->pattern_swing[p] > 50.0f) {
        sq->pointer[p] = 0;
      } else {
        int modulo = sq->modulo[p] > 0 ? sq->modulo[p] : 1;
        int64_t next_tick = (int64_t)((sq->master_tick + (uint64_t)modulo - 1) / (uint64_t)modulo);
        sq->offset[p] = next_tick;
        sq->pointer[p] = 0;
      }
      break;
    case 2: // pause
      sq->state[p] = SEQ_PAUSED;
      break;
    case 3: // resume
      sq->state[p] = SEQ_RUNNING;
      {
        int modulo = sq->modulo[p] > 0 ? sq->modulo[p] : 1;
        int64_t ticks_so_far = (int64_t)(sq->master_tick / (uint64_t)modulo);
        sq->offset[p] = (ticks_so_far + 1) - (int64_t)sq->pointer[p];
      }
      break;
  }
}

void seq_state_set_locked(int p, int state) {
  seq_state_set_locked_ctx(seq_active(), p, state);
}

void seq_state_set_ctx(sk_seq_state_t *sq, int p, int state) {
  if (!sq) sq = seq_active();
  seq_edit_lock();
  seq_state_set_locked_ctx(sq, p, state);
  seq_edit_unlock();
}

void seq_state_set(int p, int state) {
  seq_state_set_ctx(seq_active(), p, state);
}

void seq_state_queue(int p, int state) {
  if (p < 0 || p >= PATTERNS_MAX) return;
  sk_seq_state_t *sq = seq_active();
  seq_edit_lock();
  seq_touch_pattern_locked_ctx(sq, p);
  sq->pending_state[p] = state == 1 ? 1 : (state == 0 ? 2 : 0);
  seq_edit_unlock();
}

void seq_state_all(int state) {
  sk_seq_state_t *sq = seq_active();
  seq_edit_lock();
  int saved_limit = sq->pattern_limit;
  for (int p = 0; p < PATTERNS_MAX; p++) {
    seq_state_set_locked_ctx(sq, p, state);
  }
  sq->pattern_limit = saved_limit;
  if (state == SEQ_STOPPED) {
    sq->active_scene = -1;
    sq->pending_scene = -1;
    sq->scene_loop_counter = 0;
    sq->scene_stop_pending = 0;
    for (int l = 0; l < SCENE_LANES; l++) {
      sq->lane_pattern[l] = -1;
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
  return atomic_load_int(&seq_active()->generation[pattern]);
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
  seq_active()->pattern_rate[pattern] = rate > 0.0f ? rate : 0.0f;
  seq_active()->pattern_hz[pattern] = 0.0f;
  seq_active()->pattern_start_sample[pattern] = seq_sample_now();
  seq_active()->pattern_step_count[pattern] = 0;
  seq_edit_unlock();
}

float seq_pattern_rate_get(int pattern) {
  if (pattern < 0 || pattern >= PATTERNS_MAX) return 0.0f;
  return seq_active()->pattern_rate[pattern];
}

void seq_pattern_hz_set(int pattern, float hz) {
  if (pattern < 0 || pattern >= PATTERNS_MAX) return;
  seq_edit_lock();
  seq_touch_pattern_locked(pattern);
  seq_active()->pattern_hz[pattern] = hz > 0.0f ? hz : 0.0f;
  seq_active()->pattern_rate[pattern] = 0.0f;
  seq_active()->pattern_start_sample[pattern] = seq_sample_now();
  seq_active()->pattern_step_count[pattern] = 0;
  seq_edit_unlock();
}

float seq_pattern_hz_get(int pattern) {
  if (pattern < 0 || pattern >= PATTERNS_MAX) return 0.0f;
  return seq_active()->pattern_hz[pattern];
}

void seq_pattern_swing_set(int pattern, float swing) {
  if (pattern < 0 || pattern >= PATTERNS_MAX) return;
  float clamped = swing < 50.0f ? 50.0f : (swing > 75.0f ? 75.0f : swing);
  seq_edit_lock();
  seq_touch_pattern_locked(pattern);
  seq_active()->pattern_swing[pattern] = clamped;
  seq_active()->pattern_start_sample[pattern] = seq_sample_now();
  seq_active()->pattern_step_count[pattern] = 0;
  seq_edit_unlock();
}

float seq_pattern_swing_get(int pattern) {
  if (pattern < 0 || pattern >= PATTERNS_MAX) return 50.0f;
  float v = seq_active()->pattern_swing[pattern];
  return v >= 50.0f ? v : 50.0f;
}

void seq_scene_define_ctx(sk_seq_state_t *sq, int scene_id, const int *patterns, int count) {
  if (!sq) sq = seq_active();
  if (scene_id < 0 || scene_id >= SCENE_MAX) return;
  seq_edit_lock();
  for (int l = 0; l < SCENE_LANES; l++) {
    sq->scenes[scene_id].pattern[l] = (patterns && l < count) ? patterns[l] : -1;
  }
  seq_edit_unlock();
}

void seq_scene_define(int scene_id, const int *patterns, int count) {
  seq_scene_define_ctx(seq_active(), scene_id, patterns, count);
}

void seq_scene_cue_ctx(sk_seq_state_t *sq, int scene_id) {
  if (!sq) sq = seq_active();
  if (scene_id < -1 || scene_id >= SCENE_MAX) return;
  seq_edit_lock();
  if (scene_id == -1) {
    sq->scene_stop_pending = 1;
    sq->pending_scene = -1;
  } else {
    sq->pending_scene = scene_id;
    sq->scene_stop_pending = 0;
  }
  seq_edit_unlock();
  seq_emit_pattern_event(SKRED_CONTROL_EVENT_SCENE_CUE, seq_sample_now_ctx(sq), scene_id, 0);
}

void seq_scene_cue(int scene_id) {
  seq_scene_cue_ctx(seq_active(), scene_id);
}

void seq_scene_now_ctx(sk_seq_state_t *sq, int scene_id) {
  if (!sq) sq = seq_active();
  if (scene_id < 0 || scene_id >= SCENE_MAX) return;
  seq_edit_lock();
  sq->scene_stop_pending = 0;
  seq_scene_apply_locked(sq, scene_id, seq_sample_now_ctx(sq));
  seq_edit_unlock();
}

void seq_scene_now(int scene_id) {
  seq_scene_now_ctx(seq_active(), scene_id);
}

void seq_scene_stop_ctx(sk_seq_state_t *sq) {
  if (!sq) sq = seq_active();
  seq_edit_lock();
  sq->active_scene = -1;
  sq->pending_scene = -1;
  sq->scene_loop_counter = 0;
  if (s_arranger_reset_fn) s_arranger_reset_fn();
  sq->scene_stop_pending = 0;
  for (int l = 0; l < SCENE_LANES; l++) {
    sq->lane_pattern[l] = -1;
  }
  seq_edit_unlock();
  seq_emit_pattern_event(SKRED_CONTROL_EVENT_SCENE_CHANGE, seq_sample_now_ctx(sq), -1, 0);
}

void seq_scene_stop(void) {
  seq_scene_stop_ctx(seq_active());
}

void seq_scene_stop_cue(void) {
  sk_seq_state_t *sq = seq_active();
  seq_edit_lock();
  sq->scene_stop_pending = 1;
  sq->pending_scene = -1;
  seq_edit_unlock();
  seq_emit_pattern_event(SKRED_CONTROL_EVENT_SCENE_CUE, seq_sample_now_ctx(sq), -1, 0);
}

void seq_scene_pause_ctx(sk_seq_state_t *sq) {
  if (!sq) sq = seq_active();
  seq_edit_lock();
  for (int p = 0; p < sq->pattern_limit; p++) {
    if (sq->state[p] == SEQ_RUNNING) {
      seq_state_set_locked_ctx(sq, p, SEQ_PAUSED);
    }
  }
  seq_edit_unlock();
}

void seq_scene_pause(void) {
  seq_scene_pause_ctx(seq_active());
}

void seq_scene_resume_ctx(sk_seq_state_t *sq) {
  if (!sq) sq = seq_active();
  seq_edit_lock();
  for (int p = 0; p < sq->pattern_limit; p++) {
    if (sq->state[p] == SEQ_PAUSED) {
      seq_state_set_locked_ctx(sq, p, 3);
    }
  }
  seq_edit_unlock();
}

void seq_scene_resume(void) {
  seq_scene_resume_ctx(seq_active());
}

int seq_scene_active_get(void) {
  return seq_active()->active_scene;
}

int seq_scene_pending_get(void) {
  sk_seq_state_t *sq = seq_active();
  return sq->scene_stop_pending ? -1 : sq->pending_scene;
}

int seq_scene_pattern_get(int scene_id, int lane) {
  if (scene_id < 0 || scene_id >= SCENE_MAX || lane < 0 || lane >= SCENE_LANES) return -1;
  return seq_active()->scenes[scene_id].pattern[lane];
}

void seq_scene_text_set(int scene_id, const char *text) {
  if (scene_id < 0 || scene_id >= SCENE_MAX) return;
  seq_edit_lock();
  if (!text || !text[0]) {
    seq_active()->scenes[scene_id].text[0] = '\0';
  } else {
    snprintf(seq_active()->scenes[scene_id].text, SCENE_TEXT_MAX, "%s", text);
  }
  seq_edit_unlock();
}

const char *seq_scene_text_get(int scene_id) {
  if (scene_id < 0 || scene_id >= SCENE_MAX) return "";
  return seq_active()->scenes[scene_id].text;
}

int seq_pattern_copy(int src, int dst) {
  if (src < 0 || src >= PATTERNS_MAX || dst < 0 || dst >= PATTERNS_MAX) return -1;
  if (src == dst) return 0;
  seq_edit_lock();
  seq_touch_pattern_locked(dst);
  pattern_reset_locked_ctx(seq_active(), dst);

  seq_pattern_storage_t *s_src = &seq_active()->storage[src];
  seq_pattern_storage_t *s_dst = &seq_active()->storage[dst];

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

  seq_active()->modulo[dst] = seq_active()->modulo[src];
  seq_active()->mute[dst] = seq_active()->mute[src];
  seq_active()->control_events[dst] = seq_active()->control_events[src];
  seq_active()->pattern_length[dst] = seq_active()->pattern_length[src];
  seq_active()->explicit_length[dst] = seq_active()->explicit_length[src];
  seq_active()->pattern_rate[dst] = seq_active()->pattern_rate[src];
  seq_active()->pattern_hz[dst] = seq_active()->pattern_hz[src];
  seq_active()->pattern_swing[dst] = seq_active()->pattern_swing[src];
  strncpy(seq_active()->text[dst], seq_active()->text[src], sizeof(seq_active()->text[dst]) - 1);
  seq_active()->text[dst][sizeof(seq_active()->text[dst]) - 1] = '\0';
  seq_publish_pattern_locked(dst);
  seq_reclaim_retired_locked();
  atomic_fetch_add_int(&seq_active()->generation[dst], 1);

  seq_edit_unlock();
  return 0;
}

void seq_scene_copy(int src, int dst) {
  if (src < 0 || src >= SCENE_MAX || dst < 0 || dst >= SCENE_MAX) return;
  if (src == dst) return;
  seq_edit_lock();
  seq_active()->scenes[dst] = seq_active()->scenes[src];
  seq_edit_unlock();
}

void seq_scene_chain(int scene_id, int repeats, int next_scene_id) {
  if (scene_id < 0 || scene_id >= SCENE_MAX) return;
  seq_edit_lock();
  seq_active()->scenes[scene_id].loop_count = repeats > 0 ? repeats : 0;
  seq_active()->scenes[scene_id].next_scene = (next_scene_id >= 0 && next_scene_id < SCENE_MAX) ? next_scene_id : -1;
  seq_edit_unlock();
}

int seq_scene_next_get(int scene_id) {
  if (scene_id < 0 || scene_id >= SCENE_MAX) return -1;
  return seq_active()->scenes[scene_id].next_scene;
}

int seq_scene_loops_get(int scene_id) {
  if (scene_id < 0 || scene_id >= SCENE_MAX) return 0;
  return seq_active()->scenes[scene_id].loop_count;
}

