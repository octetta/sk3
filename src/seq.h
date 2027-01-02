#ifndef SKRED_SEQ_H
#define SKRED_SEQ_H

#include <stdint.h>
#include "portable_atomic.h"

#define SEQ_FRAMES_PER_CALLBACK (128)

#define PATTERNS_MAX (4096)
#define STEP_MAX (4096)

enum {
  SEQ_STOPPED = 0,
  SEQ_RUNNING = 1,
  SEQ_PAUSED = 2,
};

#define QUEUE_SIZE (2048) // the actual queue max depth

#define SEQ_OPCODE_ARG_MAX (8)
#define SEQ_PROGRAM_OP_MAX (256)
#define SEQ_TEMPO_MIN_BPM (1.0f)
#define SEQ_TEMPO_MAX_BPM (960.0f)
#define SEQ_MAX_CATCHUP_TICKS (64)

typedef struct {
  uint16_t code;
  uint8_t argc;
  char mode;
  uint8_t var_mask;
  uint8_t stream_mask;
  float arg[SEQ_OPCODE_ARG_MAX];
} opcode_event_t;

typedef struct {
  int voice;
  uint8_t voice_var;
  uint8_t source_valid;
  int16_t container_id;
  uint32_t container_gen;
  int pattern;
  int step;
  int tag;
  opcode_event_t opcode;
} event_t;

typedef struct {
  opcode_event_t opcode;
} program_op_t;

typedef struct event_program {
  uint16_t count;
  int16_t container_id;
  uint32_t container_gen;
  program_op_t op[SEQ_PROGRAM_OP_MAX];
} event_program_t;

/* Canonical type aliases for namespacing */
typedef opcode_event_t seq_opcode_event_t;
typedef event_t seq_event_t;
typedef program_op_t seq_program_op_t;
typedef event_program_t seq_event_program_t;

struct sk_seq_state_s;
void seq(uint64_t now, void (*event_fn)(const event_t *event),
  void (*program_fn)(int pattern, int step, const event_program_t *program));
void seq_ctx(struct sk_seq_state_s *sq, uint64_t now, void (*event_fn)(const event_t *event),
  void (*program_fn)(int pattern, int step, const event_program_t *program));
int seq_next_boundary(uint64_t now, uint64_t limit, uint64_t *boundary);
int seq_next_boundary_ctx(struct sk_seq_state_s *sq, uint64_t now, uint64_t limit, uint64_t *boundary);
void seq_init(void);
void seq_init_ctx(struct sk_seq_state_s *sq);
void seq_rewind(void);
uint64_t seq_master_tick(void);
void pattern_reset(int p);
void pattern_reset_ctx(struct sk_seq_state_s *sq, int p);
int queue_event(uint64_t when, const event_t *event, int tag);
int tempo_set_subdivision(float bpm, float subdivision);
int tempo_set_subdivision_locked(float bpm, float subdivision, int in_audio_thread);
int tempo_set(float bpm);
float tempo_bpm_get(void);
float tempo_subdivision_get(void);
float tempo_step_seconds_get(void);
uint64_t seq_overhead_ns_get(uint64_t *max_ns);
void seq_overhead_reset(void);

/* The master pattern is used as the downbeat reference when queueing other
 * patterns with zq1.  While the master pattern is running, any other pattern
 * with a pending queue waits for the master pattern's step 0 before starting.
 * Default is 0.  Pass -1 to disable master-pattern sync entirely (each pattern
 * queues independently on its own step 0). */
void seq_master_pattern_set(int p);
int  seq_master_pattern_get(void);

void seq_modulo_set(int pattern, int m);
void seq_modulo_set_locked(int pattern, int m);
void seq_mute_set(int pattern, int state);
void seq_control_events_set(int pattern, int state);
int seq_step_set(int pattern, int step, const char *source,
  const event_program_t *program);
char *seq_step_get(int pattern, int step);
int seq_step_append(int pattern, const char *source,
  const event_program_t *program);
int seq_step_delete(int pattern, int step);
int seq_step_insert(int pattern, int step, const char *source,
  const event_program_t *program);
void seq_pattern_length_set(int pattern, int len);
void seq_step_goto(int pattern, int step);
void seq_step_goto_locked(int pattern, int step);
void seq_state_set(int p, int state);
void seq_state_set_ctx(struct sk_seq_state_s *sq, int p, int state);
void seq_state_set_locked(int p, int state);
void seq_state_set_locked_ctx(struct sk_seq_state_s *sq, int p, int state);
void seq_state_queue(int p, int state);
void seq_state_all(int state);
void seq_state_multi(int state, const int *patterns, int count);
int seq_pattern_generation(int pattern);
void seq_edit_lock(void);
void seq_edit_unlock(void);

#define SCENE_MAX (2048)
#define SCENE_LANES (8)
#define SCENE_TEXT_MAX (48)

#ifndef SKRED_TEXT_T_DEFINED
#define SKRED_TEXT_T_DEFINED
#define TEXT_MAX (32+1)
typedef char text_t[TEXT_MAX];
#endif

typedef struct {
  int pattern[SCENE_LANES];
  int next_scene;
  int loop_count;
  char text[SCENE_TEXT_MAX];
} seq_scene_t;

typedef struct {
  char *source;
  event_program_t *program;
} seq_step_t;

typedef struct {
  seq_step_t *steps;
  int capacity;
} seq_pattern_storage_t;

typedef struct sk_seq_state_s {
  int current_pattern;
  int requested_frames_per_callback;
  int frames_per_callback;
  int pointer[PATTERNS_MAX];
  int modulo[PATTERNS_MAX];
  int state[PATTERNS_MAX];
  int pending_state[PATTERNS_MAX];
  int mute[PATTERNS_MAX];
  int control_events[PATTERNS_MAX];
  int pattern_length[PATTERNS_MAX];
  int explicit_length[PATTERNS_MAX];
  float pattern_rate[PATTERNS_MAX];
  float pattern_hz[PATTERNS_MAX];
  float pattern_swing[PATTERNS_MAX];
  text_t text[PATTERNS_MAX];
  seq_scene_t scenes[SCENE_MAX];
  int active_scene;
  int pending_scene;
  int lane_pattern[SCENE_LANES];
  int scene_loop_counter;

  /* Per-instance clock/transport state (owned by skred_clock_t or skred_global_seq) */
  seq_pattern_storage_t storage[PATTERNS_MAX];
  atomic_uint64_t published[PATTERNS_MAX];
  atomic_int_t generation[PATTERNS_MAX];
  uint64_t pattern_start_sample[PATTERNS_MAX];
  uint64_t pattern_step_count[PATTERNS_MAX];
  int64_t offset[PATTERNS_MAX];
  uint64_t master_tick;
  uint64_t sample_origin;
  double tick_origin;
  float tempo_time_per_step;
  float tempo_subdivision_val;
  atomic_int_t tempo_step_micros;
  atomic_int_t tempo_bpm_milli;
  atomic_int_t master_pattern_idx;
  uint64_t scene_apply_tick;
  int scene_stop_pending;
  int pattern_limit;
  double sample_rate;
  uint64_t sample_cursor;
  int use_clock_cursor;
} sk_seq_state_t;

extern sk_seq_state_t skred_global_seq;
sk_seq_state_t *seq_bind(sk_seq_state_t *sq);
sk_seq_state_t *seq_active_get(void);
int tempo_set_ctx(sk_seq_state_t *sq, float bpm);
int tempo_set_subdivision_ctx(sk_seq_state_t *sq, float bpm, float subdivision);
float tempo_bpm_get_ctx(const sk_seq_state_t *sq);

/* Legacy seq_state macro retired; use sq->state or skred_global_seq.state. */

int seq_pattern_copy(int src, int dst);
void seq_scene_copy(int src, int dst);
void seq_scene_chain(int scene_id, int repeats, int next_scene_id);
int seq_scene_next_get(int scene_id);
int seq_scene_loops_get(int scene_id);

int seq_pattern_length_get(int pattern);
void seq_pattern_length_set(int pattern, int len);

float seq_pattern_rate_get(int pattern);
void seq_pattern_rate_set(int pattern, float rate);

float seq_pattern_hz_get(int pattern);
void seq_pattern_hz_set(int pattern, float hz);

float seq_pattern_swing_get(int pattern);
void seq_pattern_swing_set(int pattern, float swing);

void seq_scene_define(int scene_id, const int *patterns, int count);
void seq_scene_define_ctx(sk_seq_state_t *sq, int scene_id, const int *patterns, int count);
void seq_scene_cue(int scene_id);
void seq_scene_cue_ctx(sk_seq_state_t *sq, int scene_id);
void seq_scene_now(int scene_id);
void seq_scene_now_ctx(sk_seq_state_t *sq, int scene_id);
void seq_scene_stop(void);
void seq_scene_stop_ctx(sk_seq_state_t *sq);
void seq_scene_stop_cue(void);
void seq_scene_pause(void);
void seq_scene_pause_ctx(sk_seq_state_t *sq);
void seq_scene_resume(void);
void seq_scene_resume_ctx(sk_seq_state_t *sq);
int seq_scene_active_get(void);
int seq_scene_pending_get(void);
int seq_scene_pattern_get(int scene_id, int lane);
void seq_scene_text_set(int scene_id, const char *text);
const char *seq_scene_text_get(int scene_id);

void seq_scene_define_ctr(int ctr_id, int scene_id, const int *patterns, int count);
void seq_scene_cue_ctr(int ctr_id, int scene_id);
void seq_scene_now_ctr(int ctr_id, int scene_id);
void seq_scene_stop_ctr(int ctr_id);
void seq_scene_stop_cue_ctr(int ctr_id);
void seq_scene_pause_ctr(int ctr_id);
void seq_scene_resume_ctr(int ctr_id);
void seq_scene_copy_ctr(int ctr_id, int src, int dst);
void seq_scene_chain_ctr(int ctr_id, int scene_id, int repeats, int next_scene_id);
int seq_scene_next_get_ctr(int ctr_id, int scene_id);
int seq_scene_loops_get_ctr(int ctr_id, int scene_id);
int seq_scene_active_get_ctr(int ctr_id);
int seq_scene_pending_get_ctr(int ctr_id);
int seq_scene_pattern_get_ctr(int ctr_id, int scene_id, int lane);
void seq_scene_text_set_ctr(int ctr_id, int scene_id, const char *text);
const char *seq_scene_text_get_ctr(int ctr_id, int scene_id);

#define SK_SONG_STEPS_MAX (128)
#define SK_SONG_CTRS_MAX (32)
void seq_song_reset(void);
int seq_song_step_set(int step, int ctr_id, int virt_scene);
int seq_song_chain(int step, int repeats, int next_step);
int seq_song_now(int step);
int seq_song_cue(int step);
void seq_song_stop(void);
int seq_song_active_get(void);
int seq_song_pending_get(void);
int seq_song_step_scene_get(int step, int ctr_id);
int seq_song_step_repeats_get(int step);
int seq_song_step_next_get(int step);

const char *seq_step_source(int pattern, int step);
const event_program_t *seq_step_program(int pattern, int step);

int seq_queued(void);
int seq_capacity(void);

int seq_foreach(int (*fn)(int, uint64_t, uint64_t, int, const event_t *e, void*), void *user);

int seq_kill_by_tag(int tag);

char *seq_stats(void);

int seq_kill_all(void);

/* Canonical seq_* function aliases */
#define seq_pattern_reset pattern_reset
#define seq_queue_event queue_event
#define seq_tempo_set tempo_set
#define seq_tempo_set_subdivision tempo_set_subdivision
#define seq_tempo_bpm_get tempo_bpm_get
#define seq_tempo_subdivision_get tempo_subdivision_get
#define seq_tempo_step_seconds_get tempo_step_seconds_get

#endif /* SKRED_SEQ_H */
