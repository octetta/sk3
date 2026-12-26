#ifndef SKRED_SEQ_INTERNAL_H
#define SKRED_SEQ_INTERNAL_H

#include <stdint.h>
#include "seq.h"
#include "control-events.h"

/* Internal shared contract between seq.c (Layer 2 seq-core) and seq-arranger.c (Layer 4). */
extern seq_scene_t seq_scenes[SCENE_MAX];
extern float seq_pattern_rate[PATTERNS_MAX];
extern float seq_pattern_hz[PATTERNS_MAX];
extern int seq_state[PATTERNS_MAX];

void seq_edit_lock(void);
void seq_edit_unlock(void);
void seq_state_set_locked(int p, int state);
int seq_downbeat_for_pattern(int p);
uint64_t seq_master_tick_get(void);
void seq_pattern_clock_reset_locked(int p, uint64_t now);

void seq_emit_pattern_event(uint32_t type, uint64_t sample, int pattern, int step);
void seq_emit_rack_event(uint32_t type, uint64_t sample, int id, int step, int tag, double value);

void seq_arranger_hooks_set(void (*tick_fn)(uint64_t now), void (*reset_fn)(void));
void seq_container_hooks_set(int (*owner_pattern_fn)(int pattern),
                             float (*rate_scale_fn)(int ctr_id),
                             double *(*var_bank_fn)(int ctr_id));
void seq_stream_pull_hook_set(double (*pull_fn)(int ctr_id, int stream_id));
void seq_global_var_ptr_set(double *vars);
void seq_event_sink_set(const skred_event_sink_t *sink);
void seq_arranger_init(void);

#endif /* SKRED_SEQ_INTERNAL_H */
