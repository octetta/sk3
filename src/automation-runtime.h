#ifndef SKRED_AUTOMATION_RUNTIME_H
#define SKRED_AUTOMATION_RUNTIME_H

#include <stdint.h>
#include <stdbool.h>
#include "automation-def.h"
#include "synth-ops.h"
#include "portable_atomic.h"

#ifdef __cplusplus
extern "C" {
#endif

#define AUTO_LANES_PER_VOICE       4
#define AUTO_MAX_INSTANCES         1024
#define AUTO_UPDATE_QUEUE_CAPACITY 128

typedef enum {
    AUTO_LANE_STATE_FREE        = 0,
    AUTO_LANE_STATE_STOPPED     = 1,
    AUTO_LANE_STATE_RUNNING     = 2,
    AUTO_LANE_STATE_PAUSED      = 3,
    AUTO_LANE_STATE_COMPLETED   = 4
} auto_lane_state_t;

/* Mutable Instance */
typedef struct {
    uint16_t          instance_id;
    uint32_t          generation;   /* Stale handle protection */
    const auto_def_t *def;          /* Immutable definition */
    volatile float    params[AUTO_MAX_PARAMS];
    bool              in_use;
} auto_instance_t;

/* Active Continuous Operation (e.g. ramp) */
typedef struct {
    bool     active;
    uint8_t  dest_op;          /* synth_op_id_t */
    uint8_t  curve_type;       /* auto_curve_type_t */
    float    start_val;
    float    target_val;
    uint64_t start_sample;
    uint64_t end_sample;
} auto_active_ramp_t;

/* Runtime Lane */
typedef struct {
    int                voice;
    int                lane_idx;        /* 0 .. AUTO_LANES_PER_VOICE-1 */
    auto_lane_state_t  state;
    bool               sustaining;      /* True if holding at sustain stage waiting for release */
    auto_instance_t   *instance;
    const auto_def_t  *def;
    uint32_t           instance_gen;    /* Snapshot of instance generation */
    uint32_t           pc;              /* Program counter */
    uint64_t           next_sample;     /* Sample epoch when next instruction fires */
    uint32_t           voice_gen;       /* Stored voice generation */
    uint32_t           dest_mask;       /* Controlled destinations */
    int                loop_counters[AUTO_MAX_INSTRUCTIONS]; /* Loop counters */
    auto_active_ramp_t active_ramp;     /* Active continuous ramp */
} auto_lane_t;

/* Per-Voice Automation Collection */
typedef struct {
    auto_lane_t lanes[AUTO_LANES_PER_VOICE];
    uint32_t    owned_dest_mask;        /* Bitmask of destinations owned by active lanes */
    uint8_t     active_lane_mask;       /* Bitmask of running lanes (bits 0..3) */
} auto_voice_lanes_t;

/* Parameter Update for Sample-Exact Handoff */
typedef struct {
    uint16_t instance_id;
    uint32_t generation;
    uint8_t  param_idx;
    float    val;
    uint64_t effective_sample;
} auto_param_update_t;

/* System lifecycle */
void auto_runtime_init(int voice_count);
void auto_runtime_free(void);

/* Instance management (Control thread) */
auto_instance_t *auto_instance_create(const auto_def_t *def);
int auto_instance_set_param(auto_instance_t *inst, uint8_t param_idx, float val);
int auto_instance_schedule_param(auto_instance_t *inst, uint8_t param_idx, float val, uint64_t effective_sample);
float auto_instance_get_param(const auto_instance_t *inst, uint8_t param_idx);
void auto_instance_destroy(auto_instance_t *inst);

/* Lane management & execution control */
int auto_lane_attach(int voice, int lane_idx, auto_instance_t *inst);
int auto_lane_detach(int voice, int lane_idx);
int auto_lane_start(int voice, int lane_idx, uint64_t sample_epoch);
int auto_lane_stop(int voice, int lane_idx);
int auto_lane_pause(int voice, int lane_idx);
int auto_lane_resume(int voice, int lane_idx);
const auto_lane_t *auto_lane_get(int voice, int lane_idx);
bool auto_voice_has_active_lanes(int voice);
bool auto_voice_has_attached_lanes(int voice);
uint32_t auto_voice_owned_dest_mask(int voice);

/* Legacy envelope adapter hook */
int auto_legacy_envelope_set(int voice, int lane_idx, synth_op_id_t dest,
                             float a, float d, float s, float r);

/* Voice lifecycle hooks */
void auto_voice_reset(int voice);
void auto_voice_release(int voice);
void auto_voice_trigger(int voice);
uint32_t auto_voice_generation(int voice);
void auto_voice_bump_generation(int voice);
void auto_print_lanes(int voice, void (*print_fn)(void *user, const char *fmt, ...), void *user);
void auto_print_lane_detail(int voice, int lane_idx, void (*print_fn)(void *user, const char *fmt, ...), void *user);

/* Realtime sample execution hook (Audio thread) */
void auto_runtime_process_updates(uint64_t current_sample);
void auto_runtime_step_sample(uint64_t current_sample, int voice);

#ifdef __cplusplus
}
#endif

#endif /* SKRED_AUTOMATION_RUNTIME_H */
