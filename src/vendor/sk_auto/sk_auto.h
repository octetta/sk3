/*
 * sk_auto.h — Single-header sample-accurate automation/modulation VM & DSL
 * Version: 0.3.0
 * Repository: https://github.com/octetta/sk_auto
 * MIT License — Copyright (c) 2026 Joseph Ellis Stewart / octetta
 *
 * Usage:
 *   In ONE C file:
 *     #define SK_AUTO_IMPLEMENTATION
 *     #include "sk_auto.h"
 */
#ifndef SK_AUTO_H
#define SK_AUTO_H

#define SK_AUTO_VERSION "0.3.0"

#ifndef AUTO_MAX_VOICES
#define AUTO_MAX_VOICES 64
#endif

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

typedef struct sk_auto_rt_s sk_auto_rt_t;
sk_auto_rt_t *sk_auto_rt_default(void);
sk_auto_rt_t *sk_auto_rt_create(void *host_user);
void sk_auto_rt_destroy(sk_auto_rt_t *rt);
sk_auto_rt_t *sk_auto_rt_bind(sk_auto_rt_t *rt);

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    bool        (*dest_valid)(uint8_t dest_op);
    uint32_t    (*dest_mask)(uint8_t dest_op);
    const char *(*dest_name)(uint8_t dest_op);
    int         (*parse_dest)(const char *tok, uint8_t *out_dest);
    float       (*get_dest)(int voice, uint8_t dest_op, void *user);
    void        (*apply_dest)(int voice, uint8_t dest_op, float val, void *user);
    void        (*trigger_voice)(int voice, float velocity, void *user);
    void        (*release_voice)(int voice, void *user);
    int         (*legacy_adsr_range)(int voice, uint8_t dest_op, float s, float *start_val,
                                     float *peak_val, float *sustain_val, float *end_val,
                                     uint8_t *curve_out);
    float       (*default_lfo_center)(uint8_t dest_op);
    uint8_t       trigger_dest_op;
    uint8_t       release_dest_op;
    uint8_t       amp_dest_op;
    uint8_t       filter_freq_dest_op;
    float         sample_rate;
    float       (*get_sample_rate)(void *user);
    uint64_t    (*get_sample_count)(void *user);
    void         *user;
} sk_auto_host_t;

void auto_set_host(const sk_auto_host_t *host);


#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>


typedef struct sk_auto_rt_s sk_auto_rt_t;
sk_auto_rt_t *sk_auto_rt_default(void);
sk_auto_rt_t *sk_auto_rt_create(void *host_user);
void sk_auto_rt_destroy(sk_auto_rt_t *rt);
sk_auto_rt_t *sk_auto_rt_bind(sk_auto_rt_t *rt);

#ifdef __cplusplus
extern "C" {
#endif

#define AUTO_DEF_MAGIC          0x41555431  /* "AUT1" */
#define AUTO_MAX_INSTRUCTIONS   32
#define AUTO_MAX_PARAMS         8
#define AUTO_MAX_DEFINITIONS    256

/* Automation Instruction Opcodes */
typedef enum {
    AUTO_INSTR_NOP      = 0,
    AUTO_INSTR_SET      = 1, /* Immediate parameter write */
    AUTO_INSTR_RAMP     = 2, /* Continuous trajectory over time */
    AUTO_INSTR_WAIT     = 3, /* Pause execution for duration */
    AUTO_INSTR_TRIGGER  = 4, /* Trigger voice gate / envelope */
    AUTO_INSTR_RELEASE  = 5, /* Release voice gate / envelope */
    AUTO_INSTR_LOOP     = 6, /* Loop to target instruction */
    AUTO_INSTR_END      = 7, /* End lane execution */
    AUTO_INSTR_SUSTAIN  = 8  /* Hold at sustain level until voice release */
} auto_instr_opcode_t;

/* Operand Types */
typedef enum {
    AUTO_OPERAND_CONST = 0,
    AUTO_OPERAND_PARAM = 1
} auto_operand_type_t;

/* Trajectory Curves */
typedef enum {
    AUTO_CURVE_LINEAR       = 0,
    AUTO_CURVE_QUADRATIC    = 1,
    AUTO_CURVE_EXPONENTIAL  = 2,
    AUTO_CURVE_RC           = 3
} auto_curve_type_t;

/* Parameter Mutability Classes */
typedef enum {
    AUTO_PARAM_START_LATCHED = 0, /* Latched at start/trigger time */
    AUTO_PARAM_LIVE          = 1, /* Live scalar, sample-accurate update */
    AUTO_PARAM_STRUCTURAL    = 2  /* Structural, cannot change live */
} auto_param_mutability_t;

/* Error Return Codes */
typedef enum {
    AUTO_OK                  =  0,
    AUTO_ERR_NULL            = -1,
    AUTO_ERR_OVERFLOW        = -2,
    AUTO_ERR_INVALID_OPCODE  = -3,
    AUTO_ERR_INVALID_DEST    = -4,
    AUTO_ERR_INVALID_PARAM   = -5,
    AUTO_ERR_ALREADY_SEALED  = -6,
    AUTO_ERR_NOT_SEALED      = -7,
    AUTO_ERR_MALFORMED       = -8,
    AUTO_ERR_DEST_CONFLICT   = -9,
    AUTO_ERR_CAPACITY        = -10
} auto_status_t;

/* Operand Specification */
typedef struct {
    uint8_t type;       /* auto_operand_type_t */
    uint8_t param_idx;  /* Parameter index (0..AUTO_MAX_PARAMS-1) */
    float   value;      /* Literal constant if type == AUTO_OPERAND_CONST */
} auto_operand_t;

/* Single Automation Instruction */
typedef struct {
    uint8_t        opcode;      /* auto_instr_opcode_t */
    uint8_t        dest_op;     /* uint8_t destination */
    uint8_t        curve_type;  /* auto_curve_type_t */
    uint8_t        flags;       /* Reserved / alignment */
    auto_operand_t arg0;        /* Target value or loop count */
    auto_operand_t arg1;        /* Duration in seconds */
} auto_instr_t;

/* Parameter Declaration */
typedef struct {
    uint8_t param_id;
    char    name[16];
    uint8_t mutability;         /* auto_param_mutability_t */
    float   default_val;
    float   min_val;
    float   max_val;
} auto_param_decl_t;

/* Immutable Compiled Automation Definition */
typedef struct {
    uint32_t          magic;       /* AUTO_DEF_MAGIC */
    uint16_t          def_id;      /* Unique registered ID */
    uint16_t          version;     /* Specification version (1) */
    char              name[32];    /* Symbolic definition name */
    uint8_t           instr_count; /* Number of instructions (1..32) */
    uint8_t           param_count; /* Number of parameters (0..8) */
    int8_t            sustain_instr; /* Index of sustain instruction, or -1 */
    uint8_t           reserved;    /* Alignment */
    uint32_t          dest_mask;   /* Union of SYNTH_DEST_MASK_* */
    bool              is_sealed;   /* True once validated and published */
    auto_instr_t      instructions[AUTO_MAX_INSTRUCTIONS];
    auto_param_decl_t params[AUTO_MAX_PARAMS];
} auto_def_t;

/* Builder & Validator API (Control Thread) */
int auto_def_init(auto_def_t *def, uint16_t def_id, const char *name);
int auto_def_add_param(auto_def_t *def, const char *name, uint8_t mutability,
                       float default_val, float min_val, float max_val);
int auto_def_add_set(auto_def_t *def, uint8_t dest, auto_operand_t val);
int auto_def_add_ramp(auto_def_t *def, uint8_t dest, auto_curve_type_t curve,
                      auto_operand_t duration_sec, auto_operand_t target_val);
int auto_def_add_wait(auto_def_t *def, auto_operand_t duration_sec);
int auto_def_add_trigger(auto_def_t *def, auto_operand_t velocity);
int auto_def_add_release(auto_def_t *def);
int auto_def_add_sustain(auto_def_t *def);
int auto_def_add_loop(auto_def_t *def, uint8_t target_instr, auto_operand_t count);
int auto_def_add_end(auto_def_t *def);

/* Convenience ADSR generator for envelope unification */
int auto_def_init_adsr(auto_def_t *def, uint16_t def_id, const char *name,
                       uint8_t dest,
                       float start_val, float peak_val, float attack_sec,
                       float sustain_val, float decay_sec,
                       float end_val, float release_sec,
                       auto_curve_type_t curve);

/* Periodic LFO Modulator Types & Generator */
typedef enum {
    AUTO_LFO_TRIANGLE = 0,
    AUTO_LFO_SINE     = 1,
    AUTO_LFO_SAW      = 2,
    AUTO_LFO_SQUARE   = 3
} auto_lfo_shape_t;

int auto_def_init_lfo(auto_def_t *def, uint16_t def_id, const char *name,
                      uint8_t dest, float rate_hz, float center, float depth,
                      auto_lfo_shape_t shape);

/* Finalize and seal definition into an immutable resource */
int auto_def_seal(auto_def_t *def);

/* Text compiler frontend (Stage 6) */
void auto_set_beat_seconds(float sec);
int auto_compile_dsl(auto_def_t *def, uint16_t def_id, const char *name,
                     const char *text, char *err_buf, size_t err_len);

/* Helper for constructing operands */
static inline auto_operand_t auto_operand_const(float val) {
    auto_operand_t op = { .type = AUTO_OPERAND_CONST, .param_idx = 0, .value = val };
    return op;
}

static inline auto_operand_t auto_operand_param(uint8_t param_idx) {
    auto_operand_t op = { .type = AUTO_OPERAND_PARAM, .param_idx = param_idx, .value = 0.0f };
    return op;
}

/* Registry of published definitions */
void auto_registry_init(void);
int auto_registry_register(const auto_def_t *def);
const auto_def_t *auto_registry_find(uint16_t def_id);
const auto_def_t *auto_registry_find_by_name(const char *name);
const auto_def_t *auto_registry_get(int index);
int auto_registry_count(void);
void auto_registry_clear(void);
void auto_registry_unregister(uint16_t def_id);
void auto_print_registry(void (*print_fn)(void *user, const char *fmt, ...), void *user);
void auto_format_instruction(const auto_def_t *d, const auto_instr_t *in, char *buf, size_t sz);
void auto_decompile_dsl(const auto_def_t *d, char *buf, size_t sz);
void auto_print_def(const auto_def_t *d, void (*print_fn)(void *user, const char *fmt, ...), void *user);

typedef struct sk_auto_rt_s sk_auto_rt_t;
sk_auto_rt_t *sk_auto_rt_default(void);
sk_auto_rt_t *sk_auto_rt_create(void *host_user);
void sk_auto_rt_destroy(sk_auto_rt_t *rt);
sk_auto_rt_t *sk_auto_rt_bind(sk_auto_rt_t *rt);

#ifdef __cplusplus
}
#endif




#include <stdint.h>
#include <stdbool.h>


#include <stdatomic.h>

typedef struct sk_auto_rt_s sk_auto_rt_t;
sk_auto_rt_t *sk_auto_rt_default(void);
sk_auto_rt_t *sk_auto_rt_create(void *host_user);
void sk_auto_rt_destroy(sk_auto_rt_t *rt);
sk_auto_rt_t *sk_auto_rt_bind(sk_auto_rt_t *rt);

#ifdef __cplusplus
extern "C" {
#endif

#ifndef AUTO_LANES_PER_VOICE
#define AUTO_LANES_PER_VOICE       4
#endif
#define AUTO_MAX_INSTANCES         1024
#define AUTO_UPDATE_QUEUE_CAPACITY 128
#define AUTO_LIFECYCLE_QUEUE_CAPACITY 1024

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
    _Atomic float     params[AUTO_MAX_PARAMS];
    bool              in_use;
} auto_instance_t;

/* Active Continuous Operation (e.g. ramp) */
typedef struct {
    bool     active;
    uint8_t  dest_op;          /* uint8_t */
    uint8_t  curve_type;       /* auto_curve_type_t */
    float    start_val;
    float    target_val;
    float    span;
    float    inv_total;
    uint64_t start_sample;
    uint64_t end_sample;
    double   start_exact;
    double   end_exact;
} auto_active_ramp_t;

/* Runtime Lane */
typedef struct {
    int                voice;
    int                lane_idx;        /* 0 .. AUTO_LANES_PER_VOICE-1 */
    auto_lane_state_t  state;
    bool               sustaining;      /* True if holding at sustain stage waiting for release */
    bool               one_shot;        /* If true, SUSTAIN instruction is bypassed */
    auto_instance_t   *instance;
    const auto_def_t  *def;
    uint32_t           instance_gen;    /* Snapshot of instance generation */
    uint32_t           pc;              /* Program counter */
    uint64_t           next_sample;     /* Sample epoch when next instruction fires */
    double             exact_sample;    /* Sub-sample-accurate epoch for chained ramps/waits */
    uint8_t            rate_div;        /* Control-rate divider (1 = audio rate, >1 = every N samples) */
    uint8_t            rate_phase;      /* Sub-sample counter for rate_div */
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
int auto_lane_set_rate_div(int voice, int lane_idx, int div);
int auto_lane_set_one_shot(int voice, int lane_idx, bool one_shot);
const auto_lane_t *auto_lane_get(int voice, int lane_idx);
bool auto_voice_has_active_lanes(int voice);
bool auto_voice_has_attached_lanes(int voice);
uint32_t auto_voice_owned_dest_mask(int voice);
uint64_t auto_runtime_active_voice_mask(void);

/* Legacy envelope adapter hook */
int auto_legacy_envelope_set(int voice, int lane_idx, uint8_t dest,
                             float a, float d, float s, float r);

/* Voice lifecycle hooks */
bool auto_lane_is_attached(int voice, int lane_idx);
const auto_def_t *auto_lane_pending_def(int voice, int lane_idx);
bool auto_lane_pending_one_shot(int voice, int lane_idx);
void auto_voice_reset(int voice);
void auto_voice_release(int voice);
void auto_voice_release_audio(int voice);
void auto_voice_trigger(int voice);
uint32_t auto_voice_generation(int voice);
void auto_voice_bump_generation(int voice);
void auto_print_lanes(int voice, void (*print_fn)(void *user, const char *fmt, ...), void *user);
void auto_print_lane_detail(int voice, int lane_idx, void (*print_fn)(void *user, const char *fmt, ...), void *user);

void auto_runtime_set_audio_active(bool active);
bool auto_runtime_is_audio_active(void);
bool auto_runtime_voice_is_active(int voice);
uint64_t auto_runtime_budget_exhausted_count(void);
uint64_t auto_runtime_lifecycle_dropped_count(void);
void auto_runtime_flush_lifecycle(void);

/* Realtime sample execution hook (Audio thread) */
void auto_runtime_process_updates(uint64_t current_sample);
void auto_runtime_step_sample(uint64_t current_sample, int voice);
void auto_runtime_step_sample_mask(uint64_t current_sample, int voice, uint32_t lane_mask);
void auto_runtime_step_block(uint64_t start_sample, int frame_count, int voice);
void auto_runtime_step_env_block(uint64_t start_sample, int frame_count, int voice,
                                 uint8_t base_env_dest, float * const env_bufs[5],
                                 uint8_t *out_env_mask, uint8_t *out_rem_mask);

typedef struct sk_auto_rt_s sk_auto_rt_t;
sk_auto_rt_t *sk_auto_rt_default(void);
sk_auto_rt_t *sk_auto_rt_create(void *host_user);
void sk_auto_rt_destroy(sk_auto_rt_t *rt);
sk_auto_rt_t *sk_auto_rt_bind(sk_auto_rt_t *rt);

#ifdef __cplusplus
}
#endif

#endif /* SK_AUTO_H */

#ifdef SK_AUTO_IMPLEMENTATION
#ifndef SK_AUTO_IMPLEMENTATION_DONE
#define SK_AUTO_IMPLEMENTATION_DONE

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static sk_auto_host_t sk_auto__host = {
    .trigger_dest_op     = 30,
    .release_dest_op     = 31,
    .amp_dest_op         = 1,
    .filter_freq_dest_op = 2,
    .sample_rate         = 48000.0f
};

void auto_set_host(const sk_auto_host_t *host) {
    if (host) {
        sk_auto__host = *host;
        if (sk_auto__host.sample_rate <= 0.0f) sk_auto__host.sample_rate = 48000.0f;
    }
}

static inline bool sk_auto__dest_valid(uint8_t d) {
    return sk_auto__host.dest_valid ? sk_auto__host.dest_valid(d) : (d < 32);
}
static inline uint32_t sk_auto__dest_mask(uint8_t d) {
    return sk_auto__host.dest_mask ? sk_auto__host.dest_mask(d) : (1u << (d & 31));
}
static inline const char *sk_auto__dest_name(uint8_t d) {
    if (sk_auto__host.dest_name) return sk_auto__host.dest_name(d);
    static const char *names[5] = {"PITCH", "AMP", "CUTOFF", "RES", "PAN"};
    return d < 5 ? names[d] : "PARAM";
}
static inline int sk_auto__parse_dest(const char *tok, uint8_t *out) {
    if (sk_auto__host.parse_dest) return sk_auto__host.parse_dest(tok, out);
    if (!tok || !out) return -1;
    if (strcasecmp(tok, "PITCH") == 0 || strcasecmp(tok, "FREQ") == 0) { *out = 0; return 0; }
    if (strcasecmp(tok, "AMP") == 0) { *out = 1; return 0; }
    if (strcasecmp(tok, "CUTOFF") == 0 || strcasecmp(tok, "FILTER_FREQ") == 0) { *out = 2; return 0; }
    if (strcasecmp(tok, "RES") == 0) { *out = 3; return 0; }
    if (strcasecmp(tok, "PAN") == 0) { *out = 4; return 0; }
    char *ep = NULL;
    long v = strtol(tok, &ep, 10);
    if (ep != tok && *ep == 0 && v >= 0 && v < 32) { *out = (uint8_t)v; return 0; }
    return -1;
}
static inline float sk_auto__default_lfo_center(uint8_t d) {
    if (sk_auto__host.default_lfo_center) return sk_auto__host.default_lfo_center(d);
    return (d == sk_auto__host.filter_freq_dest_op) ? 2500.0f : 0.5f;
}
static inline void *sk_auto__host_user(void);
static inline float sk_auto__sample_rate(void) {
    void *u = sk_auto__host_user();
    if (sk_auto__host.get_sample_rate) {
        float sr = sk_auto__host.get_sample_rate(u);
        if (sr > 0.0f) return sr;
    }
    return sk_auto__host.sample_rate > 0.0f ? sk_auto__host.sample_rate : 48000.0f;
}
static inline float sk_auto__get(int v, uint8_t d) {
    return sk_auto__host.get_dest ? sk_auto__host.get_dest(v, d, sk_auto__host_user()) : 0.0f;
}
static inline void sk_auto__apply(int v, uint8_t d, float val) {
    if (sk_auto__host.apply_dest) sk_auto__host.apply_dest(v, d, val, sk_auto__host_user());
}
static inline void sk_auto__trigger(int v, float vel) {
    if (sk_auto__host.trigger_voice) sk_auto__host.trigger_voice(v, vel, sk_auto__host_user());
}
static inline void sk_auto__release(int v) {
    if (sk_auto__host.release_voice) sk_auto__host.release_voice(v, sk_auto__host_user());
}


#include <string.h>
#include <strings.h>
#include <stdio.h>
#include <stdlib.h>
#include <ctype.h>
#include <math.h>

static auto_def_t s_auto_registry[AUTO_MAX_DEFINITIONS];
static int        s_auto_registry_count = 0;

int auto_def_init(auto_def_t *def, uint16_t def_id, const char *name) {
    if (!def) return AUTO_ERR_NULL;
    memset(def, 0, sizeof(*def));
    def->magic = AUTO_DEF_MAGIC;
    def->def_id = def_id;
    def->version = 1;
    def->sustain_instr = -1;
    if (name) {
        strncpy(def->name, name, sizeof(def->name) - 1);
        def->name[sizeof(def->name) - 1] = '\0';
    }
    return AUTO_OK;
}

int auto_def_add_param(auto_def_t *def, const char *name, uint8_t mutability,
                       float default_val, float min_val, float max_val) {
    if (!def) return AUTO_ERR_NULL;
    if (def->is_sealed) return AUTO_ERR_ALREADY_SEALED;
    if (def->param_count >= AUTO_MAX_PARAMS) return AUTO_ERR_OVERFLOW;
    if (!name || !name[0]) return AUTO_ERR_MALFORMED;
    if (!isfinite(default_val) || !isfinite(min_val) || !isfinite(max_val)) return AUTO_ERR_MALFORMED;
    if (min_val > max_val || default_val < min_val || default_val > max_val) return AUTO_ERR_MALFORMED;

    uint8_t idx = def->param_count;
    auto_param_decl_t *p = &def->params[idx];
    p->param_id = idx;
    strncpy(p->name, name, sizeof(p->name) - 1);
    p->name[sizeof(p->name) - 1] = '\0';
    p->mutability = mutability;
    p->default_val = default_val;
    p->min_val = min_val;
    p->max_val = max_val;

    def->param_count++;
    return (int)idx;
}

static inline int append_instr(auto_def_t *def, const auto_instr_t *instr) {
    if (!def || !instr) return AUTO_ERR_NULL;
    if (def->is_sealed) return AUTO_ERR_ALREADY_SEALED;
    if (def->instr_count >= AUTO_MAX_INSTRUCTIONS) return AUTO_ERR_OVERFLOW;

    def->instructions[def->instr_count++] = *instr;
    return AUTO_OK;
}

int auto_def_add_set(auto_def_t *def, uint8_t dest, auto_operand_t val) {
    if (!sk_auto__dest_valid((uint8_t)dest)) return AUTO_ERR_INVALID_DEST;
    auto_instr_t instr;
    memset(&instr, 0, sizeof(instr));
    instr.opcode = AUTO_INSTR_SET;
    instr.dest_op = (uint8_t)dest;
    instr.arg0 = val;
    return append_instr(def, &instr);
}

int auto_def_add_ramp(auto_def_t *def, uint8_t dest, auto_curve_type_t curve,
                      auto_operand_t duration_sec, auto_operand_t target_val) {
    if (!sk_auto__dest_valid((uint8_t)dest)) return AUTO_ERR_INVALID_DEST;
    auto_instr_t instr;
    memset(&instr, 0, sizeof(instr));
    instr.opcode = AUTO_INSTR_RAMP;
    instr.dest_op = (uint8_t)dest;
    instr.curve_type = (uint8_t)curve;
    instr.arg0 = target_val;
    instr.arg1 = duration_sec;
    return append_instr(def, &instr);
}

int auto_def_add_wait(auto_def_t *def, auto_operand_t duration_sec) {
    auto_instr_t instr;
    memset(&instr, 0, sizeof(instr));
    instr.opcode = AUTO_INSTR_WAIT;
    instr.arg1 = duration_sec;
    return append_instr(def, &instr);
}

int auto_def_add_trigger(auto_def_t *def, auto_operand_t velocity) {
    auto_instr_t instr;
    memset(&instr, 0, sizeof(instr));
    instr.opcode = AUTO_INSTR_TRIGGER;
    instr.dest_op = sk_auto__host.trigger_dest_op;
    instr.arg0 = velocity;
    return append_instr(def, &instr);
}

int auto_def_add_release(auto_def_t *def) {
    auto_instr_t instr;
    memset(&instr, 0, sizeof(instr));
    instr.opcode = AUTO_INSTR_RELEASE;
    instr.dest_op = sk_auto__host.release_dest_op;
    return append_instr(def, &instr);
}

int auto_def_add_sustain(auto_def_t *def) {
    if (!def) return AUTO_ERR_NULL;
    if (def->is_sealed) return AUTO_ERR_ALREADY_SEALED;
    if (def->instr_count >= AUTO_MAX_INSTRUCTIONS) return AUTO_ERR_OVERFLOW;
    if (def->sustain_instr >= 0) return AUTO_ERR_MALFORMED;
    def->sustain_instr = (int8_t)def->instr_count;
    auto_instr_t instr;
    memset(&instr, 0, sizeof(instr));
    instr.opcode = AUTO_INSTR_SUSTAIN;
    return append_instr(def, &instr);
}

int auto_def_init_adsr(auto_def_t *def, uint16_t def_id, const char *name,
                       uint8_t dest,
                       float start_val, float peak_val, float attack_sec,
                       float sustain_val, float decay_sec,
                       float end_val, float release_sec,
                       auto_curve_type_t curve) {
    if (!def) return AUTO_ERR_NULL;
    int r = auto_def_init(def, def_id, name);
    if (r != AUTO_OK) return r;
    auto_def_add_set(def, dest, auto_operand_const(start_val));
    auto_def_add_ramp(def, dest, curve, auto_operand_const(attack_sec), auto_operand_const(peak_val));
    auto_def_add_ramp(def, dest, curve, auto_operand_const(decay_sec), auto_operand_const(sustain_val));
    auto_def_add_sustain(def);
    auto_def_add_ramp(def, dest, curve, auto_operand_const(release_sec), auto_operand_const(end_val));
    auto_def_add_end(def);
    return auto_def_seal(def);
}

int auto_def_init_lfo(auto_def_t *def, uint16_t def_id, const char *name,
                      uint8_t dest, float rate_hz, float center, float depth,
                      auto_lfo_shape_t shape) {
    if (!def) return AUTO_ERR_NULL;
    if (rate_hz < 0.01f) rate_hz = 0.01f;
    if (rate_hz > 1000.0f) rate_hz = 1000.0f;
    float T = 1.0f / rate_hz;

    int r = auto_def_init(def, def_id, name);
    if (r != AUTO_OK) return r;

    float v_min = center - depth;
    float v_max = center + depth;
    float v_mid = center;

    switch (shape) {
        case AUTO_LFO_TRIANGLE:
            auto_def_add_ramp(def, dest, AUTO_CURVE_LINEAR, auto_operand_const(T * 0.25f), auto_operand_const(v_max));
            auto_def_add_ramp(def, dest, AUTO_CURVE_LINEAR, auto_operand_const(T * 0.5f),  auto_operand_const(v_min));
            auto_def_add_ramp(def, dest, AUTO_CURVE_LINEAR, auto_operand_const(T * 0.25f), auto_operand_const(v_mid));
            auto_def_add_loop(def, 0, auto_operand_const(0.0f));
            break;

        case AUTO_LFO_SINE:
            auto_def_add_ramp(def, dest, AUTO_CURVE_QUADRATIC, auto_operand_const(T * 0.25f), auto_operand_const(v_max));
            auto_def_add_ramp(def, dest, AUTO_CURVE_QUADRATIC, auto_operand_const(T * 0.5f),  auto_operand_const(v_min));
            auto_def_add_ramp(def, dest, AUTO_CURVE_QUADRATIC, auto_operand_const(T * 0.25f), auto_operand_const(v_mid));
            auto_def_add_loop(def, 0, auto_operand_const(0.0f));
            break;

        case AUTO_LFO_SAW:
            auto_def_add_set(def, dest, auto_operand_const(v_max));
            auto_def_add_ramp(def, dest, AUTO_CURVE_LINEAR, auto_operand_const(T), auto_operand_const(v_min));
            auto_def_add_loop(def, 0, auto_operand_const(0.0f));
            break;

        case AUTO_LFO_SQUARE:
            auto_def_add_set(def, dest, auto_operand_const(v_max));
            auto_def_add_wait(def, auto_operand_const(T * 0.5f));
            auto_def_add_set(def, dest, auto_operand_const(v_min));
            auto_def_add_wait(def, auto_operand_const(T * 0.5f));
            auto_def_add_loop(def, 0, auto_operand_const(0.0f));
            break;

        default:
            return AUTO_ERR_MALFORMED;
    }

    return auto_def_seal(def);
}

int auto_def_add_loop(auto_def_t *def, uint8_t target_instr, auto_operand_t count) {
    auto_instr_t instr;
    memset(&instr, 0, sizeof(instr));
    instr.opcode = AUTO_INSTR_LOOP;
    instr.flags = target_instr;
    instr.arg0 = count;
    return append_instr(def, &instr);
}

int auto_def_add_end(auto_def_t *def) {
    auto_instr_t instr;
    memset(&instr, 0, sizeof(instr));
    instr.opcode = AUTO_INSTR_END;
    return append_instr(def, &instr);
}

static inline bool validate_operand(const auto_def_t *def, auto_operand_t op) {
    if (op.type == AUTO_OPERAND_CONST) {
        return isfinite(op.value);
    } else if (op.type == AUTO_OPERAND_PARAM) {
        return op.param_idx < def->param_count;
    }
    return false;
}

int auto_def_seal(auto_def_t *def) {
    if (!def) return AUTO_ERR_NULL;
    if (def->magic != AUTO_DEF_MAGIC) return AUTO_ERR_MALFORMED;
    if (def->is_sealed) return AUTO_ERR_ALREADY_SEALED;
    if (def->instr_count == 0) return AUTO_ERR_MALFORMED;

    // Ensure ending instruction
    if (def->instructions[def->instr_count - 1].opcode != AUTO_INSTR_END) {
        if (def->instr_count >= AUTO_MAX_INSTRUCTIONS) return AUTO_ERR_OVERFLOW;
        auto_instr_t end_instr;
        memset(&end_instr, 0, sizeof(end_instr));
        end_instr.opcode = AUTO_INSTR_END;
        def->instructions[def->instr_count++] = end_instr;
    }

    uint32_t dest_mask = 0;

    for (int i = 0; i < def->instr_count; i++) {
        const auto_instr_t *in = &def->instructions[i];

        switch (in->opcode) {
            case AUTO_INSTR_NOP:
            case AUTO_INSTR_END:
                break;

            case AUTO_INSTR_SET:
                if (!sk_auto__dest_valid(in->dest_op)) return AUTO_ERR_INVALID_DEST;
                if (!validate_operand(def, in->arg0)) return AUTO_ERR_INVALID_PARAM;
                dest_mask |= (1U << in->dest_op);
                break;

            case AUTO_INSTR_RAMP:
                if (!sk_auto__dest_valid(in->dest_op)) return AUTO_ERR_INVALID_DEST;
                if (!validate_operand(def, in->arg0)) return AUTO_ERR_INVALID_PARAM;
                if (!validate_operand(def, in->arg1)) return AUTO_ERR_INVALID_PARAM;
                if (in->arg1.type == AUTO_OPERAND_CONST &&
                    (!isfinite(in->arg1.value) || in->arg1.value < 0.0f)) {
                    return AUTO_ERR_INVALID_PARAM;
                }
                dest_mask |= (1U << in->dest_op);
                break;

            case AUTO_INSTR_WAIT:
                if (!validate_operand(def, in->arg1)) return AUTO_ERR_INVALID_PARAM;
                if (in->arg1.type == AUTO_OPERAND_CONST &&
                    (!isfinite(in->arg1.value) || in->arg1.value < 0.0f)) {
                    return AUTO_ERR_INVALID_PARAM;
                }
                break;

            case AUTO_INSTR_TRIGGER:
                if (!validate_operand(def, in->arg0)) return AUTO_ERR_INVALID_PARAM;
                dest_mask |= sk_auto__dest_mask(sk_auto__host.trigger_dest_op);
                break;

            case AUTO_INSTR_RELEASE:
                dest_mask |= sk_auto__dest_mask(sk_auto__host.release_dest_op);
                break;

            case AUTO_INSTR_SUSTAIN:
                break;

            case AUTO_INSTR_LOOP: {
                if (in->flags >= i || in->flags >= def->instr_count) return AUTO_ERR_MALFORMED;
                if (!validate_operand(def, in->arg0)) return AUTO_ERR_INVALID_PARAM;
                bool advances_time = false;
                for (int j = (int)in->flags; j < i; j++) {
                    const auto_instr_t *body = &def->instructions[j];
                    if (body->opcode == AUTO_INSTR_WAIT || body->opcode == AUTO_INSTR_RAMP) {
                        if (body->arg1.type == AUTO_OPERAND_PARAM ||
                            (body->arg1.type == AUTO_OPERAND_CONST && body->arg1.value > 0.0f)) {
                            advances_time = true;
                            break;
                        }
                    }
                }
                if (!advances_time) return AUTO_ERR_MALFORMED;
                break;
            }

            default:
                return AUTO_ERR_INVALID_OPCODE;
        }
    }

    def->dest_mask = dest_mask;
    def->is_sealed = true;
    return AUTO_OK;
}

/* Registry Implementation */
void auto_registry_init(void) {
    auto_registry_clear();
}

int auto_registry_register(const auto_def_t *def) {
    if (!def) return AUTO_ERR_NULL;
    if (!def->is_sealed) return AUTO_ERR_NOT_SEALED;
    if (s_auto_registry_count >= AUTO_MAX_DEFINITIONS) return AUTO_ERR_OVERFLOW;

    // Check if ID already exists; replace if matching ID
    for (int i = 0; i < s_auto_registry_count; i++) {
        if (s_auto_registry[i].def_id == def->def_id) {
            s_auto_registry[i] = *def;
            return i;
        }
    }

    int idx = s_auto_registry_count++;
    s_auto_registry[idx] = *def;
    return idx;
}

const auto_def_t *auto_registry_find(uint16_t def_id) {
    for (int i = 0; i < s_auto_registry_count; i++) {
        if (s_auto_registry[i].def_id == def_id) {
            return &s_auto_registry[i];
        }
    }
    return NULL;
}

const auto_def_t *auto_registry_find_by_name(const char *name) {
    if (!name || !name[0]) return NULL;
    for (int i = 0; i < s_auto_registry_count; i++) {
        if (strncmp(s_auto_registry[i].name, name, sizeof(s_auto_registry[i].name)) == 0) {
            return &s_auto_registry[i];
        }
    }
    return NULL;
}

int auto_registry_count(void) {
    return s_auto_registry_count;
}

const auto_def_t *auto_registry_get(int index) {
    if (index < 0 || index >= s_auto_registry_count) return NULL;
    return &s_auto_registry[index];
}

void auto_registry_clear(void) {
    memset(s_auto_registry, 0, sizeof(s_auto_registry));
    s_auto_registry_count = 0;
}

void auto_registry_unregister(uint16_t def_id) {
    for (int i = 0; i < s_auto_registry_count; i++) {
        if (s_auto_registry[i].def_id == def_id) {
            for (int j = i; j < s_auto_registry_count - 1; j++) {
                s_auto_registry[j] = s_auto_registry[j + 1];
            }
            memset(&s_auto_registry[s_auto_registry_count - 1], 0, sizeof(s_auto_registry[0]));
            s_auto_registry_count--;
            return;
        }
    }
}

static void auto_format_operand(const auto_def_t *d, const auto_operand_t *op, char *buf, size_t sz) {
    if (!op || !buf || sz == 0) return;
    if (op->type == AUTO_OPERAND_PARAM && d && op->param_idx < d->param_count) {
        snprintf(buf, sz, "%s", d->params[op->param_idx].name);
    } else {
        snprintf(buf, sz, "%g", op->value);
    }
}

void auto_format_instruction(const auto_def_t *d, const auto_instr_t *in, char *buf, size_t sz) {
    if (!in || !buf || sz == 0) return;
    char arg0_str[32] = "";
    char arg1_str[32] = "";
    auto_format_operand(d, &in->arg0, arg0_str, sizeof(arg0_str));
    auto_format_operand(d, &in->arg1, arg1_str, sizeof(arg1_str));
    const char *dest_name = sk_auto__dest_name(in->dest_op);
    if (!dest_name) dest_name = "dest";
    const char *curve_name = (in->curve_type == AUTO_CURVE_RC) ? "rc" :
                             ((in->curve_type == AUTO_CURVE_EXPONENTIAL) ? "exp" :
                             ((in->curve_type == AUTO_CURVE_QUADRATIC) ? "quad" : "linear"));

    switch (in->opcode) {
        case AUTO_INSTR_SET:
            snprintf(buf, sz, "set %s %s", dest_name, arg0_str);
            break;
        case AUTO_INSTR_RAMP:
            if (in->curve_type == AUTO_CURVE_LINEAR)
                snprintf(buf, sz, "ramp %s %s %s", dest_name, arg0_str, arg1_str);
            else
                snprintf(buf, sz, "ramp %s %s %s %s", dest_name, arg0_str, arg1_str, curve_name);
            break;
        case AUTO_INSTR_WAIT:
            snprintf(buf, sz, "wait %s", arg0_str);
            break;
        case AUTO_INSTR_SUSTAIN:
            snprintf(buf, sz, "sustain");
            break;
        case AUTO_INSTR_TRIGGER:
            snprintf(buf, sz, "trigger %s", arg0_str);
            break;
        case AUTO_INSTR_RELEASE:
            snprintf(buf, sz, "release");
            break;
        case AUTO_INSTR_LOOP:
            snprintf(buf, sz, "loop %u %s", in->flags, arg0_str);
            break;
        case AUTO_INSTR_END:
            snprintf(buf, sz, "end");
            break;
        default:
            snprintf(buf, sz, "nop");
            break;
    }
}

void auto_decompile_dsl(const auto_def_t *d, char *buf, size_t sz) {
    if (!d || !buf || sz == 0) return;
    char *ptr = buf;
    size_t rem = sz;
#define DAPPEND(...) do { \
        int _n = snprintf(ptr, rem, __VA_ARGS__); \
        if (_n > 0 && (size_t)_n < rem) { ptr += _n; rem -= (size_t)_n; } \
        else { ptr += rem - 1; *ptr = '\0'; rem = 0; return; } \
    } while(0)

    DAPPEND("[ ");
    for (int i = 0; i < d->instr_count; i++) {
        char ibuf[128];
        auto_format_instruction(d, &d->instructions[i], ibuf, sizeof(ibuf));
        DAPPEND("%s%s", i > 0 ? ", " : "", ibuf);
    }
    DAPPEND(" ] %u auto!", d->def_id);
#undef DAPPEND
}

void auto_print_def(const auto_def_t *d, void (*print_fn)(void *user, const char *fmt, ...), void *user) {
    if (!d || !print_fn) return;
    print_fn(user, "# Automation Definition [%u] \"%s\":\n", d->def_id, d->name);

    // Destinations
    print_fn(user, "#   Destinations: ");
    if (d->dest_mask == 0) {
        print_fn(user, "none\n");
    } else {
        int first = 1;
        for (int op = 0; op < 32; op++) {
            if (d->dest_mask & (1U << op)) {
                const char *nm = sk_auto__dest_name((uint8_t)op);
                print_fn(user, "%s%s", first ? "" : ", ", nm ? nm : "unknown");
                first = 0;
            }
        }
        print_fn(user, " (mask: 0x%x)\n", d->dest_mask);
    }

    // Parameters
    print_fn(user, "#   Parameters (%d):", d->param_count);
    if (d->param_count == 0) {
        print_fn(user, " none\n");
    } else {
        print_fn(user, "\n");
        for (int p = 0; p < d->param_count; p++) {
            const auto_param_decl_t *decl = &d->params[p];
            print_fn(user, "#     [%d] \"%s\" default:%.2f range:[%.2f..%.2f] %s\n",
                     p, decl->name, decl->default_val, decl->min_val, decl->max_val,
                     decl->mutability == AUTO_PARAM_LIVE ? "live" :
                     (decl->mutability == AUTO_PARAM_START_LATCHED ? "latched" : "structural"));
        }
    }

    // Instructions (Disassembly)
    print_fn(user, "#   Instructions (%d):\n", d->instr_count);
    for (int i = 0; i < d->instr_count; i++) {
        const auto_instr_t *in = &d->instructions[i];
        char instr_str[128];
        auto_format_instruction(d, in, instr_str, sizeof(instr_str));
        print_fn(user, "#     [%2d] %s\n", i, instr_str);
    }

    // Reconstructed DSL Source
    char dsl_buf[512];
    auto_decompile_dsl(d, dsl_buf, sizeof(dsl_buf));
    print_fn(user, "#   Source: %s\n", dsl_buf);
}

void auto_print_registry(void (*print_fn)(void *user, const char *fmt, ...), void *user) {
    if (!print_fn) return;
    print_fn(user, "# Registered Automation Definitions (%d):\n", s_auto_registry_count);
    for (int i = 0; i < s_auto_registry_count; i++) {
        const auto_def_t *d = &s_auto_registry[i];
        print_fn(user, "#   [%u] \"%s\" instrs:%u params:%u dest:0x%x\n",
                 d->def_id, d->name, d->instr_count, d->param_count, d->dest_mask);
    }
}

static int parse_dest(const char *tok, uint8_t *out_dest) {
    return sk_auto__parse_dest(tok, out_dest);
}

static int parse_curve(const char *tok, auto_curve_type_t *out_curve) {
    if (!tok) return 0;
    if (strcasecmp(tok, "linear") == 0) { *out_curve = AUTO_CURVE_LINEAR; return 0; }
    if (strcasecmp(tok, "quad") == 0 || strcasecmp(tok, "quadratic") == 0) { *out_curve = AUTO_CURVE_QUADRATIC; return 0; }
    if (strcasecmp(tok, "exp") == 0 || strcasecmp(tok, "exponential") == 0) { *out_curve = AUTO_CURVE_EXPONENTIAL; return 0; }
    if (strcasecmp(tok, "rc") == 0 || strcasecmp(tok, "log") == 0) { *out_curve = AUTO_CURVE_RC; return 0; }
    return -1;
}

static float s_auto_beat_seconds = 0.5f;

void auto_set_beat_seconds(float sec) {
    if (isfinite(sec) && sec > 0.001f && sec < 60.0f) {
        s_auto_beat_seconds = sec;
    }
}

static int parse_operand(const auto_def_t *def, const char *tok, auto_operand_t *out_op) {
    if (!tok || !tok[0]) return -1;
    // Check p0..p7
    if ((tok[0] == 'p' || tok[0] == 'P') && tok[1] >= '0' && tok[1] <= '7' && tok[2] == '\0') {
        out_op->type = AUTO_OPERAND_PARAM;
        out_op->param_idx = (uint8_t)(tok[1] - '0');
        out_op->value = 0.0f;
        return 0;
    }
    // Check named params in def
    for (int p = 0; p < def->param_count; p++) {
        if (strcasecmp(def->params[p].name, tok) == 0) {
            out_op->type = AUTO_OPERAND_PARAM;
            out_op->param_idx = (uint8_t)p;
            out_op->value = 0.0f;
            return 0;
        }
    }
    // Parse as float constant
    char *endptr = NULL;
    float val = strtof(tok, &endptr);
    if (endptr == tok || !isfinite(val)) return -1;
    out_op->type = AUTO_OPERAND_CONST;
    out_op->param_idx = 0;
    out_op->value = val;
    return 0;
}

static int parse_duration_operand(const auto_def_t *def, const char *tok, auto_operand_t *out_op) {
    if (!tok || !tok[0]) return -1;
    if (parse_operand(def, tok, out_op) == 0) return 0;
    char *endptr = NULL;
    float val = strtof(tok, &endptr);
    if (endptr == tok || !isfinite(val) || val < 0.0f) return -1;
    if (strcasecmp(endptr, "s") == 0 || strcasecmp(endptr, "sec") == 0) {
        out_op->type = AUTO_OPERAND_CONST; out_op->param_idx = 0; out_op->value = val; return 0;
    }
    if (strcasecmp(endptr, "ms") == 0) {
        out_op->type = AUTO_OPERAND_CONST; out_op->param_idx = 0; out_op->value = val * 0.001f; return 0;
    }
    if (strcasecmp(endptr, "b") == 0 || strcasecmp(endptr, "beat") == 0 || strcasecmp(endptr, "beats") == 0) {
        out_op->type = AUTO_OPERAND_CONST; out_op->param_idx = 0; out_op->value = val * s_auto_beat_seconds; return 0;
    }
    if (strcasecmp(endptr, "bar") == 0 || strcasecmp(endptr, "bars") == 0) {
        out_op->type = AUTO_OPERAND_CONST; out_op->param_idx = 0; out_op->value = val * 4.0f * s_auto_beat_seconds; return 0;
    }
    return -1;
}

int auto_compile_dsl(auto_def_t *def, uint16_t def_id, const char *name,
                     const char *text, char *err_buf, size_t err_len) {
    if (!def) return AUTO_ERR_NULL;
    if (err_buf && err_len > 0) err_buf[0] = '\0';
    if (!text || !text[0]) {
        if (err_buf && err_len > 0) snprintf(err_buf, err_len, "empty DSL input");
        return AUTO_ERR_MALFORMED;
    }

    auto_def_init(def, def_id, name ? name : "unnamed_auto");

    // Copy text to writable buffer for tokenization
    char buf[2048];
    size_t len = strlen(text);
    if (len >= sizeof(buf)) len = sizeof(buf) - 1;
    memcpy(buf, text, len);
    buf[len] = '\0';

    // Strip bracket formatting if present [ ... ]
    char *p = buf;
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
    if (*p == '[') p++;
    char *end = p + strlen(p) - 1;
    while (end > p && (*end == ']' || *end == ' ' || *end == '\t' || *end == '\n' || *end == '\r')) {
        *end = '\0';
        end--;
    }

    char *saveptr = NULL;
    char *tok = strtok_r(p, " \t\r\n,;", &saveptr);
    bool has_end = false;

    while (tok) {
        if (strcasecmp(tok, "param") == 0) {
            char *pname = strtok_r(NULL, " \t\r\n,;", &saveptr);
            char *pdef = strtok_r(NULL, " \t\r\n,;", &saveptr);
            if (!pname || !pdef) {
                if (err_buf && err_len > 0) snprintf(err_buf, err_len, "param requires <name> <default>");
                return AUTO_ERR_MALFORMED;
            }
            float dval = strtof(pdef, NULL);
            float min_v = -100000.0f;
            float max_v =  100000.0f;
            // Optional min/max only if next tokens look like numbers
            char *pmin = strtok_r(NULL, " \t\r\n,;", &saveptr);
            if (pmin && (isdigit((unsigned char)pmin[0]) || ((pmin[0] == '-' || pmin[0] == '+') && isdigit((unsigned char)pmin[1])))) {
                min_v = strtof(pmin, NULL);
                char *pmax = strtok_r(NULL, " \t\r\n,;", &saveptr);
                if (pmax && (isdigit((unsigned char)pmax[0]) || ((pmax[0] == '-' || pmax[0] == '+') && isdigit((unsigned char)pmax[1])))) {
                    max_v = strtof(pmax, NULL);
                } else {
                    auto_def_add_param(def, pname, AUTO_PARAM_LIVE, dval, min_v, max_v);
                    tok = pmax;
                    continue;
                }
            } else {
                auto_def_add_param(def, pname, AUTO_PARAM_LIVE, dval, min_v, max_v);
                tok = pmin;
                continue;
            }
            int pr = auto_def_add_param(def, pname, AUTO_PARAM_LIVE, dval, min_v, max_v);
            if (pr < 0) {
                if (err_buf && err_len > 0) snprintf(err_buf, err_len, "failed to add param '%s': error %d", pname, pr);
                return pr;
            }
        } else if (strcasecmp(tok, "set") == 0) {
            char *tdest = strtok_r(NULL, " \t\r\n,;", &saveptr);
            char *tval  = strtok_r(NULL, " \t\r\n,;", &saveptr);
            uint8_t dest;
            if (parse_dest(tdest, &dest) != 0) {
                if (err_buf && err_len > 0) snprintf(err_buf, err_len, "unknown destination '%s'", tdest ? tdest : "");
                return AUTO_ERR_INVALID_DEST;
            }
            auto_operand_t op;
            if (parse_operand(def, tval, &op) != 0) {
                if (err_buf && err_len > 0) snprintf(err_buf, err_len, "invalid value operand '%s'", tval ? tval : "");
                return AUTO_ERR_MALFORMED;
            }
            auto_def_add_set(def, dest, op);
        } else if (strcasecmp(tok, "ramp") == 0) {
            char *tdest = strtok_r(NULL, " \t\r\n,;", &saveptr);
            char *ttgt  = strtok_r(NULL, " \t\r\n,;", &saveptr);
            char *tdur  = strtok_r(NULL, " \t\r\n,;", &saveptr);
            uint8_t dest;
            if (parse_dest(tdest, &dest) != 0) {
                if (err_buf && err_len > 0) snprintf(err_buf, err_len, "unknown ramp destination '%s'", tdest ? tdest : "");
                return AUTO_ERR_INVALID_DEST;
            }
            // Skip optional 'in' word (e.g. ramp pitch 880 in 0.5)
            if (tdur && strcasecmp(tdur, "in") == 0) {
                tdur = strtok_r(NULL, " \t\r\n,;", &saveptr);
            }
            auto_operand_t target_op, dur_op;
            if (parse_operand(def, ttgt, &target_op) != 0 || parse_duration_operand(def, tdur, &dur_op) != 0) {
                if (err_buf && err_len > 0) snprintf(err_buf, err_len, "invalid ramp operands for '%s'", tdest ? tdest : "");
                return AUTO_ERR_MALFORMED;
            }
            auto_curve_type_t curve = AUTO_CURVE_LINEAR;
            // Peek next token for curve
            char *tcur = strtok_r(NULL, " \t\r\n,;", &saveptr);
            if (tcur && parse_curve(tcur, &curve) == 0) {
                // matched curve
            } else {
                tok = tcur; // not a curve, process as next command
                auto_def_add_ramp(def, dest, curve, dur_op, target_op);
                continue;
            }
            auto_def_add_ramp(def, dest, curve, dur_op, target_op);
        } else if (strcasecmp(tok, "wait") == 0) {
            char *tdur = strtok_r(NULL, " \t\r\n,;", &saveptr);
            auto_operand_t dur_op;
            if (parse_duration_operand(def, tdur, &dur_op) != 0) {
                if (err_buf && err_len > 0) snprintf(err_buf, err_len, "invalid wait duration '%s'", tdur ? tdur : "");
                return AUTO_ERR_MALFORMED;
            }
            auto_def_add_wait(def, dur_op);
        } else if (strcasecmp(tok, "trig") == 0 || strcasecmp(tok, "trigger") == 0) {
            char *tvel = strtok_r(NULL, " \t\r\n,;", &saveptr);
            auto_operand_t vel_op = auto_operand_const(1.0f);
            if (tvel && parse_operand(def, tvel, &vel_op) == 0) {
                // has explicit velocity
            } else {
                tok = tvel; // next token
                auto_def_add_trigger(def, vel_op);
                continue;
            }
            auto_def_add_trigger(def, vel_op);
        } else if (strcasecmp(tok, "release") == 0 || strcasecmp(tok, "rel") == 0) {
            auto_def_add_release(def);
        } else if (strcasecmp(tok, "sustain") == 0 || strcasecmp(tok, "sus") == 0) {
            auto_def_add_sustain(def);
        } else if (strcasecmp(tok, "adsr") == 0) {
            char *tdest = strtok_r(NULL, " \t\r\n,;", &saveptr);
            uint8_t dest;
            if (parse_dest(tdest, &dest) != 0) {
                if (err_buf && err_len > 0) snprintf(err_buf, err_len, "unknown adsr destination '%s'", tdest ? tdest : "");
                return AUTO_ERR_INVALID_DEST;
            }
            char *args[8] = {0};
            int arg_count = 0;
            while (arg_count < 8) {
                char *nxt = strtok_r(NULL, " \t\r\n,;", &saveptr);
                if (!nxt) break;
                // Check if it's a curve name or another command
                auto_curve_type_t test_curve;
                if (parse_curve(nxt, &test_curve) == 0) {
                    args[arg_count++] = nxt;
                    break;
                }
                // Check if it looks like a number or parameter
                if (isdigit((unsigned char)nxt[0]) || ((nxt[0] == '-' || nxt[0] == '+') && isdigit((unsigned char)nxt[1])) ||
                    (nxt[0] == 'p' || nxt[0] == 'P')) {
                    args[arg_count++] = nxt;
                } else {
                    tok = nxt; // Put back for outer loop
                    break;
                }
            }
            auto_curve_type_t curve = AUTO_CURVE_LINEAR;
            float start_v = 0.0f, peak_v = 1.0f, a_sec = 0.01f, sus_v = 0.5f, d_sec = 0.1f, end_v = 0.0f, r_sec = 0.2f;

            if (arg_count >= 7) {
                // start peak att sus dec end rel [curve]
                start_v = strtof(args[0], NULL);
                peak_v  = strtof(args[1], NULL);
                a_sec   = strtof(args[2], NULL);
                sus_v   = strtof(args[3], NULL);
                d_sec   = strtof(args[4], NULL);
                end_v   = strtof(args[5], NULL);
                r_sec   = strtof(args[6], NULL);
                if (arg_count >= 8) parse_curve(args[7], &curve);
            } else if (arg_count >= 4) {
                // att dec sus rel [curve]
                a_sec = strtof(args[0], NULL);
                d_sec = strtof(args[1], NULL);
                sus_v = strtof(args[2], NULL);
                r_sec = strtof(args[3], NULL);
                if (arg_count >= 5) parse_curve(args[4], &curve);
                if (dest == sk_auto__host.amp_dest_op) {
                    start_v = -90.0f;
                    peak_v = 0.0f;
                    end_v = -90.0f;
                } else if (dest == sk_auto__host.filter_freq_dest_op) {
                    start_v = 200.0f;
                    peak_v = 8000.0f;
                    end_v = 200.0f;
                } else {
                    start_v = 0.0f;
                    peak_v = 1.0f;
                    end_v = 0.0f;
                }
            } else {
                if (err_buf && err_len > 0) snprintf(err_buf, err_len, "adsr requires at least 4 arguments: att dec sus rel");
                return AUTO_ERR_MALFORMED;
            }

            auto_def_add_set(def, dest, auto_operand_const(start_v));
            auto_def_add_ramp(def, dest, curve, auto_operand_const(a_sec), auto_operand_const(peak_v));
            auto_def_add_ramp(def, dest, curve, auto_operand_const(d_sec), auto_operand_const(sus_v));
            auto_def_add_sustain(def);
            auto_def_add_ramp(def, dest, curve, auto_operand_const(r_sec), auto_operand_const(end_v));
        } else if (strcasecmp(tok, "lfo") == 0) {
            char *tdest = strtok_r(NULL, " \t\r\n,;", &saveptr);
            uint8_t dest;
            if (parse_dest(tdest, &dest) != 0) {
                if (err_buf && err_len > 0) snprintf(err_buf, err_len, "unknown lfo destination '%s'", tdest ? tdest : "");
                return AUTO_ERR_INVALID_DEST;
            }
            char *args[5] = {0};
            int arg_count = 0;
            while (arg_count < 5) {
                char *nxt = strtok_r(NULL, " \t\r\n,;", &saveptr);
                if (!nxt) break;
                if (strcasecmp(nxt, "tri") == 0 || strcasecmp(nxt, "triangle") == 0 ||
                    strcasecmp(nxt, "sine") == 0 || strcasecmp(nxt, "sin") == 0 ||
                    strcasecmp(nxt, "saw") == 0 || strcasecmp(nxt, "sawtooth") == 0 ||
                    strcasecmp(nxt, "square") == 0 || strcasecmp(nxt, "sqr") == 0) {
                    args[arg_count++] = nxt;
                    break;
                }
                if (isdigit((unsigned char)nxt[0]) || ((nxt[0] == '-' || nxt[0] == '+') && isdigit((unsigned char)nxt[1]))) {
                    args[arg_count++] = nxt;
                } else {
                    tok = nxt;
                    break;
                }
            }
            float rate_hz = 5.0f, center = 0.0f, depth = 1.0f;
            auto_lfo_shape_t shape = AUTO_LFO_TRIANGLE;

            if (arg_count >= 3 && (isdigit((unsigned char)args[1][0]) || args[1][0] == '-' || args[1][0] == '+') &&
                                  (isdigit((unsigned char)args[2][0]) || args[2][0] == '-' || args[2][0] == '+')) {
                // rate center depth [shape]
                rate_hz = strtof(args[0], NULL);
                center  = strtof(args[1], NULL);
                depth   = strtof(args[2], NULL);
                if (arg_count >= 4) {
                    if (strcasecmp(args[3], "sine") == 0 || strcasecmp(args[3], "sin") == 0) shape = AUTO_LFO_SINE;
                    else if (strcasecmp(args[3], "saw") == 0 || strcasecmp(args[3], "sawtooth") == 0) shape = AUTO_LFO_SAW;
                    else if (strcasecmp(args[3], "square") == 0 || strcasecmp(args[3], "sqr") == 0) shape = AUTO_LFO_SQUARE;
                }
            } else if (arg_count >= 2) {
                // rate depth [shape] (implicit center)
                rate_hz = strtof(args[0], NULL);
                depth   = strtof(args[1], NULL);
                center = sk_auto__default_lfo_center(dest);
                if (arg_count >= 3) {
                    if (strcasecmp(args[2], "sine") == 0 || strcasecmp(args[2], "sin") == 0) shape = AUTO_LFO_SINE;
                    else if (strcasecmp(args[2], "saw") == 0 || strcasecmp(args[2], "sawtooth") == 0) shape = AUTO_LFO_SAW;
                    else if (strcasecmp(args[2], "square") == 0 || strcasecmp(args[2], "sqr") == 0) shape = AUTO_LFO_SQUARE;
                }
            } else {
                if (err_buf && err_len > 0) snprintf(err_buf, err_len, "lfo requires <dest> <rate> <depth> [shape]");
                return AUTO_ERR_MALFORMED;
            }

            if (rate_hz < 0.01f) rate_hz = 0.01f;
            float T = 1.0f / rate_hz;
            float v_min = center - depth;
            float v_max = center + depth;
            float v_mid = center;

            if (shape == AUTO_LFO_TRIANGLE) {
                auto_def_add_ramp(def, dest, AUTO_CURVE_LINEAR, auto_operand_const(T * 0.25f), auto_operand_const(v_max));
                auto_def_add_ramp(def, dest, AUTO_CURVE_LINEAR, auto_operand_const(T * 0.5f),  auto_operand_const(v_min));
                auto_def_add_ramp(def, dest, AUTO_CURVE_LINEAR, auto_operand_const(T * 0.25f), auto_operand_const(v_mid));
                auto_def_add_loop(def, 0, auto_operand_const(0.0f));
            } else if (shape == AUTO_LFO_SINE) {
                auto_def_add_ramp(def, dest, AUTO_CURVE_QUADRATIC, auto_operand_const(T * 0.25f), auto_operand_const(v_max));
                auto_def_add_ramp(def, dest, AUTO_CURVE_QUADRATIC, auto_operand_const(T * 0.5f),  auto_operand_const(v_min));
                auto_def_add_ramp(def, dest, AUTO_CURVE_QUADRATIC, auto_operand_const(T * 0.25f), auto_operand_const(v_mid));
                auto_def_add_loop(def, 0, auto_operand_const(0.0f));
            } else if (shape == AUTO_LFO_SAW) {
                auto_def_add_set(def, dest, auto_operand_const(v_max));
                auto_def_add_ramp(def, dest, AUTO_CURVE_LINEAR, auto_operand_const(T), auto_operand_const(v_min));
                auto_def_add_loop(def, 0, auto_operand_const(0.0f));
            } else if (shape == AUTO_LFO_SQUARE) {
                auto_def_add_set(def, dest, auto_operand_const(v_max));
                auto_def_add_wait(def, auto_operand_const(T * 0.5f));
                auto_def_add_set(def, dest, auto_operand_const(v_min));
                auto_def_add_wait(def, auto_operand_const(T * 0.5f));
                auto_def_add_loop(def, 0, auto_operand_const(0.0f));
            }
            has_end = true;
        } else if (strcasecmp(tok, "loop") == 0) {
            char *tstep = strtok_r(NULL, " \t\r\n,;", &saveptr);
            char *tcnt  = strtok_r(NULL, " \t\r\n,;", &saveptr);
            int step = tstep ? atoi(tstep) : 0;
            auto_operand_t cnt_op = auto_operand_const(0.0f); // 0 = infinite
            if (tcnt) parse_operand(def, tcnt, &cnt_op);
            auto_def_add_loop(def, (uint8_t)step, cnt_op);
        } else if (strcasecmp(tok, "end") == 0) {
            auto_def_add_end(def);
            has_end = true;
        } else {
            if (err_buf && err_len > 0) snprintf(err_buf, err_len, "unknown automation command '%s'", tok);
            return AUTO_ERR_MALFORMED;
        }

        tok = strtok_r(NULL, " \t\r\n,;", &saveptr);
    }

    if (!has_end) {
        auto_def_add_end(def);
    }

    return auto_def_seal(def);
}




#include <string.h>
#include <math.h>

#define AUTO_MAX_INSTR_PER_SAMPLE    64

typedef enum {
    AUTO_LCYCLE_ATTACH = 1,
    AUTO_LCYCLE_DETACH,
    AUTO_LCYCLE_START,
    AUTO_LCYCLE_STOP,
    AUTO_LCYCLE_PAUSE,
    AUTO_LCYCLE_RESUME,
    AUTO_LCYCLE_RATE_DIV,
    AUTO_LCYCLE_ONE_SHOT,
    AUTO_LCYCLE_VOICE_RESET,
    AUTO_LCYCLE_VOICE_TRIGGER,
    AUTO_LCYCLE_VOICE_RELEASE,
    AUTO_LCYCLE_DESTROY_INST
} auto_lcycle_op_t;

typedef struct {
    uint8_t          op;
    uint8_t          lane_idx;
    int16_t          voice;
    int32_t          ival;
    uint64_t         u64val;
    auto_instance_t *inst;
} auto_lcycle_cmd_t;

struct sk_auto_rt_s {
    void               *host_user;
    auto_instance_t     instances[AUTO_MAX_INSTANCES];
    auto_voice_lanes_t  voice_lanes[AUTO_MAX_VOICES];
    uint32_t            voice_generation[AUTO_MAX_VOICES];
    int                 runtime_voice_count;
    auto_def_t          legacy_envelope_defs[AUTO_MAX_VOICES][AUTO_LANES_PER_VOICE];
    auto_instance_t    *legacy_envelope_insts[AUTO_MAX_VOICES][AUTO_LANES_PER_VOICE];
    auto_param_update_t update_queue[AUTO_UPDATE_QUEUE_CAPACITY];
    atomic_int          queue_head;
    atomic_int          queue_tail;
    auto_lcycle_cmd_t   lcycle_queue[AUTO_LIFECYCLE_QUEUE_CAPACITY];
    atomic_int          lcycle_head;
    atomic_int          lcycle_tail;
    atomic_flag         lcycle_prod_lock;
    atomic_bool         audio_thread_active;
    atomic_uint_least64_t budget_exhausted_count;
    atomic_uint_least64_t lcycle_dropped_count;
    atomic_uint_least32_t lane_attached_shadow[AUTO_MAX_VOICES];
    const auto_def_t   *pending_def[AUTO_MAX_VOICES][AUTO_LANES_PER_VOICE];
    uint8_t             pending_one_shot[AUTO_MAX_VOICES][AUTO_LANES_PER_VOICE];
};

static sk_auto_rt_t s_default_auto_rt;
static _Thread_local sk_auto_rt_t *s_tls_auto_rt = NULL;

static inline sk_auto_rt_t *sk_auto__rt(void) {
    return s_tls_auto_rt ? s_tls_auto_rt : &s_default_auto_rt;
}

static inline void *sk_auto__host_user(void) {
    sk_auto_rt_t *rt = sk_auto__rt();
    return rt->host_user ? rt->host_user : sk_auto__host.user;
}

sk_auto_rt_t *sk_auto_rt_default(void) {
    return &s_default_auto_rt;
}

sk_auto_rt_t *sk_auto_rt_create(void *host_user) {
    sk_auto_rt_t *rt = (sk_auto_rt_t *)calloc(1, sizeof(sk_auto_rt_t));
    if (!rt) return NULL;
    rt->host_user = host_user;
    atomic_flag_clear(&rt->lcycle_prod_lock);
    return rt;
}

void sk_auto_rt_destroy(sk_auto_rt_t *rt) {
    if (!rt || rt == &s_default_auto_rt) return;
    if (s_tls_auto_rt == rt) s_tls_auto_rt = NULL;
    free(rt);
}

sk_auto_rt_t *sk_auto_rt_bind(sk_auto_rt_t *rt) {
    sk_auto_rt_t *prev = s_tls_auto_rt;
    s_tls_auto_rt = rt;
    return prev;
}

#define s_instances             (sk_auto__rt()->instances)
#define s_voice_lanes           (sk_auto__rt()->voice_lanes)
#define s_voice_generation      (sk_auto__rt()->voice_generation)
#define s_runtime_voice_count   (sk_auto__rt()->runtime_voice_count)
#define s_legacy_envelope_defs  (sk_auto__rt()->legacy_envelope_defs)
#define s_legacy_envelope_insts (sk_auto__rt()->legacy_envelope_insts)
#define s_update_queue          (sk_auto__rt()->update_queue)
#define s_queue_head            (sk_auto__rt()->queue_head)
#define s_queue_tail            (sk_auto__rt()->queue_tail)
#define s_lcycle_queue          (sk_auto__rt()->lcycle_queue)
#define s_lcycle_head           (sk_auto__rt()->lcycle_head)
#define s_lcycle_tail           (sk_auto__rt()->lcycle_tail)
#define s_lcycle_prod_lock      (sk_auto__rt()->lcycle_prod_lock)
#define s_audio_thread_active   (sk_auto__rt()->audio_thread_active)
#define s_budget_exhausted_count (sk_auto__rt()->budget_exhausted_count)
#define s_lcycle_dropped_count  (sk_auto__rt()->lcycle_dropped_count)
#define s_lane_attached_shadow  (sk_auto__rt()->lane_attached_shadow)
#define s_pending_def           (sk_auto__rt()->pending_def)
#define s_pending_one_shot      (sk_auto__rt()->pending_one_shot)

static inline bool voice_valid(int voice) {
    int max = (s_runtime_voice_count > 0 && s_runtime_voice_count < AUTO_MAX_VOICES)
                  ? s_runtime_voice_count : AUTO_MAX_VOICES;
    return voice >= 0 && voice < max;
}

static inline void sk_auto__prod_lock(void) {
    while (atomic_flag_test_and_set_explicit(&s_lcycle_prod_lock, memory_order_acquire)) {}
}

static inline void sk_auto__prod_unlock(void) {
    atomic_flag_clear_explicit(&s_lcycle_prod_lock, memory_order_release);
}

void auto_runtime_set_audio_active(bool active) {
    if (!active) {
        atomic_store_explicit(&s_audio_thread_active, false, memory_order_release);
        auto_runtime_flush_lifecycle();
    } else {
        atomic_store_explicit(&s_audio_thread_active, true, memory_order_release);
    }
}

bool auto_runtime_is_audio_active(void) {
    return atomic_load_explicit(&s_audio_thread_active, memory_order_acquire);
}

bool auto_runtime_voice_is_active(int voice) {
    if (!voice_valid(voice)) return false;
    return s_voice_lanes[voice].active_lane_mask != 0;
}

uint64_t auto_runtime_budget_exhausted_count(void) {
    return (uint64_t)atomic_load_explicit(&s_budget_exhausted_count, memory_order_relaxed);
}

uint64_t auto_runtime_lifecycle_dropped_count(void) {
    return (uint64_t)atomic_load_explicit(&s_lcycle_dropped_count, memory_order_relaxed);
}

void auto_runtime_init(int voice_count) {
    auto_runtime_free();
    s_runtime_voice_count = (voice_count > 0 && voice_count <= AUTO_MAX_VOICES)
        ? voice_count : AUTO_MAX_VOICES;
}

void auto_runtime_free(void) {
    memset(s_instances, 0, sizeof(s_instances));
    memset(s_voice_lanes, 0, sizeof(s_voice_lanes));
    memset(s_voice_generation, 0, sizeof(s_voice_generation));
    memset(s_legacy_envelope_defs, 0, sizeof(s_legacy_envelope_defs));
    memset(s_legacy_envelope_insts, 0, sizeof(s_legacy_envelope_insts));
    memset(s_pending_def, 0, sizeof(s_pending_def));
    memset(s_pending_one_shot, 0, sizeof(s_pending_one_shot));
    for (int v = 0; v < AUTO_MAX_VOICES; v++) {
        atomic_store_explicit(&s_lane_attached_shadow[v], 0U, memory_order_relaxed);
    }
    atomic_store(&s_queue_head, 0);
    atomic_store(&s_queue_tail, 0);
    atomic_store(&s_lcycle_head, 0);
    atomic_store(&s_lcycle_tail, 0);
    atomic_store(&s_budget_exhausted_count, 0);
    atomic_store(&s_lcycle_dropped_count, 0);
    s_runtime_voice_count = 0;
}

auto_instance_t *auto_instance_create(const auto_def_t *def) {
    if (!def || !def->is_sealed) return NULL;

    sk_auto__prod_lock();
    for (int i = 0; i < AUTO_MAX_INSTANCES; i++) {
        if (!s_instances[i].in_use) {
            auto_instance_t *inst = &s_instances[i];
            inst->instance_id = (uint16_t)i;
            inst->generation++;
            inst->def = def;
            for (int p = 0; p < def->param_count; p++) {
                atomic_store_explicit(&inst->params[p], def->params[p].default_val, memory_order_release);
            }
            atomic_thread_fence(memory_order_release);
            inst->in_use = true;
            sk_auto__prod_unlock();
            return inst;
        }
    }
    sk_auto__prod_unlock();
    return NULL;
}

int auto_instance_set_param(auto_instance_t *inst, uint8_t param_idx, float val) {
    if (!inst || !inst->in_use || !inst->def) return AUTO_ERR_NULL;
    if (param_idx >= inst->def->param_count) return AUTO_ERR_INVALID_PARAM;
    if (!isfinite(val)) return AUTO_ERR_MALFORMED;

    const auto_param_decl_t *decl = &inst->def->params[param_idx];
    float clamped = fmaxf(decl->min_val, fminf(decl->max_val, val));
    atomic_store_explicit(&inst->params[param_idx], clamped, memory_order_release);
    return AUTO_OK;
}

int auto_instance_schedule_param(auto_instance_t *inst, uint8_t param_idx, float val, uint64_t effective_sample) {
    if (!inst || !inst->in_use || !inst->def) return AUTO_ERR_NULL;
    if (param_idx >= inst->def->param_count) return AUTO_ERR_INVALID_PARAM;
    if (!isfinite(val)) return AUTO_ERR_MALFORMED;

    int tail = atomic_load_explicit(&s_queue_tail, memory_order_acquire);
    int head = atomic_load_explicit(&s_queue_head, memory_order_acquire);

    int next_tail = (tail + 1) & (AUTO_UPDATE_QUEUE_CAPACITY - 1);
    if (next_tail == head) {
        return AUTO_ERR_CAPACITY; // Queue full
    }

    const auto_param_decl_t *decl = &inst->def->params[param_idx];
    float clamped = fmaxf(decl->min_val, fminf(decl->max_val, val));

    auto_param_update_t *item = &s_update_queue[tail];
    item->instance_id = inst->instance_id;
    item->generation = inst->generation;
    item->param_idx = param_idx;
    item->val = clamped;
    item->effective_sample = effective_sample;

    atomic_thread_fence(memory_order_seq_cst);
    atomic_store_explicit(&s_queue_tail, next_tail, memory_order_release);
    return AUTO_OK;
}

float auto_instance_get_param(const auto_instance_t *inst, uint8_t param_idx) {
    if (!inst || !inst->in_use || !inst->def || param_idx >= inst->def->param_count) {
        return 0.0f;
    }
    return atomic_load_explicit(&inst->params[param_idx], memory_order_acquire);
}

static int sk_auto__detach_now(int voice, int lane_idx) {
    if (!voice_valid(voice) || lane_idx < 0 || lane_idx >= AUTO_LANES_PER_VOICE) {
        return AUTO_ERR_MALFORMED;
    }

    auto_voice_lanes_t *vl = &s_voice_lanes[voice];
    auto_lane_t *lane = &vl->lanes[lane_idx];

    vl->owned_dest_mask &= ~lane->dest_mask;
    vl->active_lane_mask &= ~(1U << lane_idx);

    memset(lane, 0, sizeof(*lane));
    lane->state = AUTO_LANE_STATE_FREE;
    return AUTO_OK;
}

static int sk_auto__attach_now(int voice, int lane_idx, auto_instance_t *inst) {
    if (!voice_valid(voice) || lane_idx < 0 || lane_idx >= AUTO_LANES_PER_VOICE) {
        return AUTO_ERR_MALFORMED;
    }
    if (!inst || !inst->in_use || !inst->def || !inst->def->is_sealed) {
        return AUTO_ERR_NULL;
    }

    auto_voice_lanes_t *vl = &s_voice_lanes[voice];
    auto_lane_t *lane = &vl->lanes[lane_idx];

    uint32_t current_held = (lane->state != AUTO_LANE_STATE_FREE) ? lane->dest_mask : 0;
    uint32_t remaining_mask = vl->owned_dest_mask & ~current_held;

    if ((remaining_mask & inst->def->dest_mask) != 0) {
        return AUTO_ERR_DEST_CONFLICT;
    }

    if (lane->state != AUTO_LANE_STATE_FREE) {
        sk_auto__detach_now(voice, lane_idx);
    }

    vl->owned_dest_mask = remaining_mask | inst->def->dest_mask;

    lane->voice = voice;
    lane->lane_idx = lane_idx;
    lane->instance = inst;
    lane->instance_gen = inst->generation;
    lane->def = inst->def;
    lane->dest_mask = inst->def->dest_mask;
    lane->voice_gen = s_voice_generation[voice];
    lane->state = AUTO_LANE_STATE_STOPPED;
    lane->pc = 0;
    lane->next_sample = 0;
    memset(&lane->active_ramp, 0, sizeof(lane->active_ramp));
    memset(lane->loop_counters, 0, sizeof(lane->loop_counters));

    return AUTO_OK;
}

static void sk_auto__destroy_inst_now(auto_instance_t *inst) {
    if (!inst) return;
    int limit = (s_runtime_voice_count > 0 && s_runtime_voice_count <= AUTO_MAX_VOICES)
                    ? s_runtime_voice_count : AUTO_MAX_VOICES;
    for (int v = 0; v < limit; v++) {
        for (int l = 0; l < AUTO_LANES_PER_VOICE; l++) {
            if (s_voice_lanes[v].lanes[l].instance == inst) {
                sk_auto__detach_now(v, l);
            }
        }
    }
    inst->in_use = false;
    inst->def = NULL;
    inst->generation++;
}

static int sk_auto__enqueue_lcycle(const auto_lcycle_cmd_t *cmd) {
    sk_auto__prod_lock();
    int tail = atomic_load_explicit(&s_lcycle_tail, memory_order_relaxed);
    int head = atomic_load_explicit(&s_lcycle_head, memory_order_acquire);
    int next_tail = (tail + 1) & (AUTO_LIFECYCLE_QUEUE_CAPACITY - 1);
    if (next_tail == head) {
        sk_auto__prod_unlock();
        atomic_fetch_add_explicit(&s_lcycle_dropped_count, 1, memory_order_relaxed);
        return AUTO_ERR_CAPACITY;
    }
    s_lcycle_queue[tail] = *cmd;
    atomic_thread_fence(memory_order_release);
    atomic_store_explicit(&s_lcycle_tail, next_tail, memory_order_release);
    sk_auto__prod_unlock();
    return AUTO_OK;
}

static void sk_auto__apply_lcycle(const auto_lcycle_cmd_t *cmd) {
    switch (cmd->op) {
        case AUTO_LCYCLE_ATTACH:
            (void)sk_auto__attach_now(cmd->voice, cmd->lane_idx, cmd->inst);
            break;
        case AUTO_LCYCLE_DETACH:
            (void)sk_auto__detach_now(cmd->voice, cmd->lane_idx);
            break;
        case AUTO_LCYCLE_START: {
            if (!voice_valid(cmd->voice) || cmd->lane_idx >= AUTO_LANES_PER_VOICE) break;
            auto_voice_lanes_t *vl = &s_voice_lanes[cmd->voice];
            auto_lane_t *lane = &vl->lanes[cmd->lane_idx];
            if (lane->state == AUTO_LANE_STATE_FREE || !lane->def || !lane->instance) break;
            lane->pc = 0;
            lane->next_sample = cmd->u64val;
            lane->exact_sample = (double)cmd->u64val;
            if (lane->rate_div == 0) lane->rate_div = 1;
            lane->rate_phase = 0;
            lane->sustaining = false;
            lane->state = AUTO_LANE_STATE_RUNNING;
            memset(&lane->active_ramp, 0, sizeof(lane->active_ramp));
            memset(lane->loop_counters, 0, sizeof(lane->loop_counters));
            vl->active_lane_mask |= (1U << cmd->lane_idx);
            break;
        }
        case AUTO_LCYCLE_STOP: {
            if (!voice_valid(cmd->voice) || cmd->lane_idx >= AUTO_LANES_PER_VOICE) break;
            auto_voice_lanes_t *vl = &s_voice_lanes[cmd->voice];
            auto_lane_t *lane = &vl->lanes[cmd->lane_idx];
            if (lane->state != AUTO_LANE_STATE_FREE) {
                lane->state = AUTO_LANE_STATE_STOPPED;
                lane->active_ramp.active = false;
                vl->active_lane_mask &= ~(1U << cmd->lane_idx);
            }
            break;
        }
        case AUTO_LCYCLE_PAUSE: {
            if (!voice_valid(cmd->voice) || cmd->lane_idx >= AUTO_LANES_PER_VOICE) break;
            auto_voice_lanes_t *vl = &s_voice_lanes[cmd->voice];
            auto_lane_t *lane = &vl->lanes[cmd->lane_idx];
            if (lane->state == AUTO_LANE_STATE_RUNNING) {
                lane->state = AUTO_LANE_STATE_PAUSED;
                vl->active_lane_mask &= ~(1U << cmd->lane_idx);
            }
            break;
        }
        case AUTO_LCYCLE_RESUME: {
            if (!voice_valid(cmd->voice) || cmd->lane_idx >= AUTO_LANES_PER_VOICE) break;
            auto_voice_lanes_t *vl = &s_voice_lanes[cmd->voice];
            auto_lane_t *lane = &vl->lanes[cmd->lane_idx];
            if (lane->state == AUTO_LANE_STATE_PAUSED) {
                lane->state = AUTO_LANE_STATE_RUNNING;
                vl->active_lane_mask |= (1U << cmd->lane_idx);
            }
            break;
        }
        case AUTO_LCYCLE_RATE_DIV: {
            if (!voice_valid(cmd->voice) || cmd->lane_idx >= AUTO_LANES_PER_VOICE) break;
            int div = cmd->ival;
            if (div < 1) div = 1;
            if (div > 64) div = 64;
            auto_lane_t *lane = &s_voice_lanes[cmd->voice].lanes[cmd->lane_idx];
            lane->rate_div = (uint8_t)div;
            lane->rate_phase = 0;
            break;
        }
        case AUTO_LCYCLE_ONE_SHOT: {
            if (!voice_valid(cmd->voice) || cmd->lane_idx >= AUTO_LANES_PER_VOICE) break;
            s_voice_lanes[cmd->voice].lanes[cmd->lane_idx].one_shot = (cmd->ival != 0);
            break;
        }
        case AUTO_LCYCLE_VOICE_RESET: {
            if (!voice_valid(cmd->voice)) break;
            s_voice_generation[cmd->voice]++;
            auto_voice_lanes_t *vl = &s_voice_lanes[cmd->voice];
            for (int l = 0; l < AUTO_LANES_PER_VOICE; l++) {
                if (vl->lanes[l].state != AUTO_LANE_STATE_FREE) {
                    sk_auto__detach_now(cmd->voice, l);
                }
            }
            vl->owned_dest_mask = 0;
            vl->active_lane_mask = 0;
            break;
        }
        case AUTO_LCYCLE_VOICE_TRIGGER: {
            if (!voice_valid(cmd->voice)) break;
            auto_voice_lanes_t *vl = &s_voice_lanes[cmd->voice];
            for (int l = 0; l < AUTO_LANES_PER_VOICE; l++) {
                auto_lane_t *lane = &vl->lanes[l];
                if (lane->state != AUTO_LANE_STATE_FREE && lane->state != AUTO_LANE_STATE_PAUSED) {
                    lane->pc = 0;
                    lane->next_sample = 0;
                    lane->exact_sample = 0.0;
                    lane->sustaining = false;
                    lane->state = AUTO_LANE_STATE_RUNNING;
                    memset(&lane->active_ramp, 0, sizeof(lane->active_ramp));
                    memset(lane->loop_counters, 0, sizeof(lane->loop_counters));
                    vl->active_lane_mask |= (1U << l);
                }
            }
            break;
        }
        case AUTO_LCYCLE_VOICE_RELEASE: {
            if (!voice_valid(cmd->voice)) break;
            auto_voice_lanes_t *vl = &s_voice_lanes[cmd->voice];
            for (int l = 0; l < AUTO_LANES_PER_VOICE; l++) {
                auto_lane_t *lane = &vl->lanes[l];
                if (lane->state != AUTO_LANE_STATE_RUNNING) continue;
                if (lane->sustaining) {
                    lane->sustaining = false;
                    lane->next_sample = 0;
                    lane->exact_sample = 0.0;
                } else if (lane->def && lane->def->sustain_instr >= 0 &&
                           lane->pc <= (uint32_t)lane->def->sustain_instr) {
                    lane->active_ramp.active = false;
                    lane->sustaining = false;
                    lane->pc = (uint32_t)lane->def->sustain_instr + 1U;
                    lane->next_sample = 0;
                    lane->exact_sample = 0.0;
                }
            }
            break;
        }
        case AUTO_LCYCLE_DESTROY_INST:
            sk_auto__destroy_inst_now(cmd->inst);
            break;
        default:
            break;
    }
}

void auto_runtime_flush_lifecycle(void) {
    int head = atomic_load_explicit(&s_lcycle_head, memory_order_acquire);
    int tail = atomic_load_explicit(&s_lcycle_tail, memory_order_acquire);
    while (head != tail) {
        auto_lcycle_cmd_t cmd = s_lcycle_queue[head];
        sk_auto__apply_lcycle(&cmd);
        head = (head + 1) & (AUTO_LIFECYCLE_QUEUE_CAPACITY - 1);
        atomic_store_explicit(&s_lcycle_head, head, memory_order_release);
    }
}

void auto_instance_destroy(auto_instance_t *inst) {
    if (!inst) return;
    if (auto_runtime_is_audio_active()) {
        auto_lcycle_cmd_t cmd = { .op = AUTO_LCYCLE_DESTROY_INST, .inst = inst };
        if (sk_auto__enqueue_lcycle(&cmd) == AUTO_OK) return;
    }
    sk_auto__destroy_inst_now(inst);
}

int auto_lane_attach(int voice, int lane_idx, auto_instance_t *inst) {
    if (!voice_valid(voice) || lane_idx < 0 || lane_idx >= AUTO_LANES_PER_VOICE) {
        return AUTO_ERR_MALFORMED;
    }
    if (!inst || !inst->in_use || !inst->def || !inst->def->is_sealed) {
        return AUTO_ERR_NULL;
    }
    if (auto_runtime_is_audio_active()) {
        auto_lcycle_cmd_t cmd = {
            .op = AUTO_LCYCLE_ATTACH, .lane_idx = (uint8_t)lane_idx,
            .voice = (int16_t)voice, .inst = inst
        };
        int rc = sk_auto__enqueue_lcycle(&cmd);
        if (rc == AUTO_OK) {
            s_pending_def[voice][lane_idx] = inst->def;
            atomic_fetch_or_explicit(&s_lane_attached_shadow[voice],
                                     (1U << lane_idx), memory_order_release);
        }
        return rc;
    }
    int rc = sk_auto__attach_now(voice, lane_idx, inst);
    if (rc == AUTO_OK) {
        s_pending_def[voice][lane_idx] = inst->def;
        atomic_fetch_or_explicit(&s_lane_attached_shadow[voice],
                                 (1U << lane_idx), memory_order_release);
    }
    return rc;
}

int auto_lane_detach(int voice, int lane_idx) {
    if (!voice_valid(voice) || lane_idx < 0 || lane_idx >= AUTO_LANES_PER_VOICE) {
        return AUTO_ERR_MALFORMED;
    }
    if (auto_runtime_is_audio_active()) {
        auto_lcycle_cmd_t cmd = {
            .op = AUTO_LCYCLE_DETACH, .lane_idx = (uint8_t)lane_idx, .voice = (int16_t)voice
        };
        int rc = sk_auto__enqueue_lcycle(&cmd);
        if (rc == AUTO_OK) {
            s_pending_def[voice][lane_idx] = NULL;
            s_pending_one_shot[voice][lane_idx] = 0;
            atomic_fetch_and_explicit(&s_lane_attached_shadow[voice],
                                      ~(1U << lane_idx), memory_order_release);
        }
        return rc;
    }
    int rc = sk_auto__detach_now(voice, lane_idx);
    if (rc == AUTO_OK) {
        s_pending_def[voice][lane_idx] = NULL;
        s_pending_one_shot[voice][lane_idx] = 0;
        atomic_fetch_and_explicit(&s_lane_attached_shadow[voice],
                                  ~(1U << lane_idx), memory_order_release);
    }
    return rc;
}

int auto_lane_start(int voice, int lane_idx, uint64_t sample_epoch) {
    if (!voice_valid(voice) || lane_idx < 0 || lane_idx >= AUTO_LANES_PER_VOICE) {
        return AUTO_ERR_MALFORMED;
    }
    if (auto_runtime_is_audio_active()) {
        auto_lcycle_cmd_t cmd = {
            .op = AUTO_LCYCLE_START, .lane_idx = (uint8_t)lane_idx,
            .voice = (int16_t)voice, .u64val = sample_epoch
        };
        return sk_auto__enqueue_lcycle(&cmd);
    }
    auto_voice_lanes_t *vl = &s_voice_lanes[voice];
    auto_lane_t *lane = &vl->lanes[lane_idx];
    if (lane->state == AUTO_LANE_STATE_FREE || !lane->def || !lane->instance) {
        return AUTO_ERR_NOT_SEALED;
    }
    auto_lcycle_cmd_t cmd = {
        .op = AUTO_LCYCLE_START, .lane_idx = (uint8_t)lane_idx,
        .voice = (int16_t)voice, .u64val = sample_epoch
    };
    sk_auto__apply_lcycle(&cmd);
    return AUTO_OK;
}

int auto_lane_stop(int voice, int lane_idx) {
    if (!voice_valid(voice) || lane_idx < 0 || lane_idx >= AUTO_LANES_PER_VOICE) {
        return AUTO_ERR_MALFORMED;
    }
    auto_lcycle_cmd_t cmd = {
        .op = AUTO_LCYCLE_STOP, .lane_idx = (uint8_t)lane_idx, .voice = (int16_t)voice
    };
    if (auto_runtime_is_audio_active()) return sk_auto__enqueue_lcycle(&cmd);
    sk_auto__apply_lcycle(&cmd);
    return AUTO_OK;
}

int auto_lane_pause(int voice, int lane_idx) {
    if (!voice_valid(voice) || lane_idx < 0 || lane_idx >= AUTO_LANES_PER_VOICE) {
        return AUTO_ERR_MALFORMED;
    }
    auto_lcycle_cmd_t cmd = {
        .op = AUTO_LCYCLE_PAUSE, .lane_idx = (uint8_t)lane_idx, .voice = (int16_t)voice
    };
    if (auto_runtime_is_audio_active()) return sk_auto__enqueue_lcycle(&cmd);
    sk_auto__apply_lcycle(&cmd);
    return AUTO_OK;
}

int auto_lane_resume(int voice, int lane_idx) {
    if (!voice_valid(voice) || lane_idx < 0 || lane_idx >= AUTO_LANES_PER_VOICE) {
        return AUTO_ERR_MALFORMED;
    }
    auto_lcycle_cmd_t cmd = {
        .op = AUTO_LCYCLE_RESUME, .lane_idx = (uint8_t)lane_idx, .voice = (int16_t)voice
    };
    if (auto_runtime_is_audio_active()) return sk_auto__enqueue_lcycle(&cmd);
    sk_auto__apply_lcycle(&cmd);
    return AUTO_OK;
}

const auto_lane_t *auto_lane_get(int voice, int lane_idx) {
    if (!voice_valid(voice) || lane_idx < 0 || lane_idx >= AUTO_LANES_PER_VOICE) {
        return NULL;
    }
    return &s_voice_lanes[voice].lanes[lane_idx];
}

bool auto_voice_has_active_lanes(int voice) {
    if (!voice_valid(voice)) return false;
    return s_voice_lanes[voice].active_lane_mask != 0;
}

bool auto_voice_has_attached_lanes(int voice) {
    if (!voice_valid(voice)) return false;
    if (atomic_load_explicit(&s_lane_attached_shadow[voice], memory_order_acquire) != 0) {
        return true;
    }
    for (int l = 0; l < AUTO_LANES_PER_VOICE; l++) {
        if (s_voice_lanes[voice].lanes[l].state != AUTO_LANE_STATE_FREE) return true;
    }
    return false;
}

uint32_t auto_voice_owned_dest_mask(int voice) {
    if (!voice_valid(voice)) return 0;
    return s_voice_lanes[voice].owned_dest_mask;
}

int auto_lane_set_rate_div(int voice, int lane_idx, int div) {
    if (!voice_valid(voice) || lane_idx < 0 || lane_idx >= AUTO_LANES_PER_VOICE) {
        return AUTO_ERR_MALFORMED;
    }
    auto_lcycle_cmd_t cmd = {
        .op = AUTO_LCYCLE_RATE_DIV, .lane_idx = (uint8_t)lane_idx,
        .voice = (int16_t)voice, .ival = div
    };
    if (auto_runtime_is_audio_active()) return sk_auto__enqueue_lcycle(&cmd);
    sk_auto__apply_lcycle(&cmd);
    return AUTO_OK;
}

int auto_lane_set_one_shot(int voice, int lane_idx, bool one_shot) {
    if (!voice_valid(voice) || lane_idx < 0 || lane_idx >= AUTO_LANES_PER_VOICE) {
        return AUTO_ERR_MALFORMED;
    }
    s_pending_one_shot[voice][lane_idx] = one_shot ? 1 : 0;
    auto_lcycle_cmd_t cmd = {
        .op = AUTO_LCYCLE_ONE_SHOT, .lane_idx = (uint8_t)lane_idx,
        .voice = (int16_t)voice, .ival = one_shot ? 1 : 0
    };
    if (auto_runtime_is_audio_active()) return sk_auto__enqueue_lcycle(&cmd);
    sk_auto__apply_lcycle(&cmd);
    return AUTO_OK;
}

uint64_t auto_runtime_active_voice_mask(void) {
    uint64_t mask = 0;
    int limit = s_runtime_voice_count < AUTO_MAX_VOICES ? s_runtime_voice_count : AUTO_MAX_VOICES;
    if (limit > 64) limit = 64;
    for (int v = 0; v < limit; v++) {
        if (s_voice_lanes[v].active_lane_mask != 0) {
            mask |= (1ULL << v);
        }
    }
    return mask;
}

int auto_legacy_envelope_set(int voice, int lane_idx, uint8_t dest,
                             float a, float d, float s, float r) {
    if (!voice_valid(voice) || lane_idx < 0 || lane_idx >= AUTO_LANES_PER_VOICE) {
        return AUTO_ERR_MALFORMED;
    }

    // Flat / bypass check: a=0, d=0, s=1, r=0
    if (a <= 0.0f && d <= 0.0f && s >= 0.999f && r <= 0.0f) {
        if (s_legacy_envelope_insts[voice][lane_idx]) {
            auto_instance_destroy(s_legacy_envelope_insts[voice][lane_idx]);
            s_legacy_envelope_insts[voice][lane_idx] = NULL;
        }
        return auto_lane_detach(voice, lane_idx);
    }

    float start_val = 0.0f, peak_val = 1.0f, sustain_val = s, end_val = 0.0f;
    auto_curve_type_t curve = AUTO_CURVE_LINEAR;

    if (sk_auto__host.legacy_adsr_range) {
        uint8_t c = (uint8_t)curve;
        int rc = sk_auto__host.legacy_adsr_range(voice, dest, s, &start_val, &peak_val, &sustain_val, &end_val, &c);
        if (rc != 0) return rc;
        curve = (auto_curve_type_t)c;
    } else {
        start_val = 0.0f; peak_val = 1.0f; sustain_val = s; end_val = 0.0f;
    }
    auto_def_t *def = &s_legacy_envelope_defs[voice][lane_idx];
    uint16_t def_id = (uint16_t)(0x8000 | (voice << 4) | lane_idx);
    int res = auto_def_init_adsr(def, def_id, "legacy_adsr", dest,
                                 start_val, peak_val, a, sustain_val, d, end_val, r, curve);
    if (res != AUTO_OK) return res;

    auto_instance_t *inst = auto_instance_create(def);
    if (!inst) return AUTO_ERR_CAPACITY;

    s_legacy_envelope_insts[voice][lane_idx] = inst;
    return auto_lane_attach(voice, lane_idx, inst);
}

bool auto_lane_is_attached(int voice, int lane_idx) {
    if (!voice_valid(voice) || lane_idx < 0 || lane_idx >= AUTO_LANES_PER_VOICE) return false;
    uint32_t mask = atomic_load_explicit(&s_lane_attached_shadow[voice], memory_order_acquire);
    if (mask & (1U << lane_idx)) return true;
    return s_voice_lanes[voice].lanes[lane_idx].state != AUTO_LANE_STATE_FREE;
}

const auto_def_t *auto_lane_pending_def(int voice, int lane_idx) {
    if (!voice_valid(voice) || lane_idx < 0 || lane_idx >= AUTO_LANES_PER_VOICE) return NULL;
    return s_pending_def[voice][lane_idx];
}

bool auto_lane_pending_one_shot(int voice, int lane_idx) {
    if (!voice_valid(voice) || lane_idx < 0 || lane_idx >= AUTO_LANES_PER_VOICE) return false;
    return s_pending_one_shot[voice][lane_idx] != 0;
}

void auto_voice_reset(int voice) {
    if (!voice_valid(voice)) return;
    for (int l = 0; l < AUTO_LANES_PER_VOICE; l++) {
        s_pending_def[voice][l] = NULL;
        s_pending_one_shot[voice][l] = 0;
    }
    atomic_store_explicit(&s_lane_attached_shadow[voice], 0U, memory_order_release);
    auto_lcycle_cmd_t cmd = { .op = AUTO_LCYCLE_VOICE_RESET, .voice = (int16_t)voice };
    if (auto_runtime_is_audio_active()) {
        (void)sk_auto__enqueue_lcycle(&cmd);
        return;
    }
    sk_auto__apply_lcycle(&cmd);
}

void auto_voice_release_audio(int voice) {
    if (!voice_valid(voice)) return;
    auto_lcycle_cmd_t cmd = { .op = AUTO_LCYCLE_VOICE_RELEASE, .voice = (int16_t)voice };
    sk_auto__apply_lcycle(&cmd);
}

void auto_voice_release(int voice) {
    if (!voice_valid(voice)) return;
    auto_lcycle_cmd_t cmd = { .op = AUTO_LCYCLE_VOICE_RELEASE, .voice = (int16_t)voice };
    if (auto_runtime_is_audio_active()) {
        (void)sk_auto__enqueue_lcycle(&cmd);
        return;
    }
    sk_auto__apply_lcycle(&cmd);
}

void auto_voice_trigger(int voice) {
    if (!voice_valid(voice)) return;
    auto_lcycle_cmd_t cmd = { .op = AUTO_LCYCLE_VOICE_TRIGGER, .voice = (int16_t)voice };
    if (auto_runtime_is_audio_active()) {
        (void)sk_auto__enqueue_lcycle(&cmd);
        return;
    }
    sk_auto__apply_lcycle(&cmd);
}

uint32_t auto_voice_generation(int voice) {
    if (!voice_valid(voice)) return 0;
    return s_voice_generation[voice];
}

void auto_voice_bump_generation(int voice) {
    if (!voice_valid(voice)) return;
    s_voice_generation[voice]++;
}

static inline float resolve_operand(const auto_lane_t *lane, auto_operand_t op) {
    if (op.type == AUTO_OPERAND_CONST) return op.value;
    if (op.type == AUTO_OPERAND_PARAM && lane->instance && lane->def &&
        op.param_idx < lane->def->param_count) {
        return atomic_load_explicit(&lane->instance->params[op.param_idx], memory_order_acquire);
    }
    return 0.0f;
}

static float get_current_dest_val(int voice, uint8_t dest) {
    return sk_auto__get(voice, dest);
}

void auto_runtime_process_updates(uint64_t current_sample) {
    auto_runtime_flush_lifecycle();

    int head = atomic_load_explicit(&s_queue_head, memory_order_acquire);
    int tail = atomic_load_explicit(&s_queue_tail, memory_order_acquire);

    while (head != tail) {
        auto_param_update_t *item = &s_update_queue[head];
        if (item->effective_sample > current_sample) {
            // Future update; wait for later sample
            break;
        }

        // Apply update to target instance if valid and generation matches
        if (item->instance_id < AUTO_MAX_INSTANCES) {
            auto_instance_t *inst = &s_instances[item->instance_id];
            if (inst->in_use && inst->generation == item->generation && inst->def &&
                item->param_idx < inst->def->param_count) {
                atomic_store_explicit(&inst->params[item->param_idx], item->val, memory_order_release);
            }
        }

        head = (head + 1) & (AUTO_UPDATE_QUEUE_CAPACITY - 1);
        atomic_store_explicit(&s_queue_head, head, memory_order_release);
    }
}

static inline void sk_auto__step_lane(uint64_t current_sample, int voice,
                                      auto_voice_lanes_t *vl, int l, auto_lane_t *lane) {
    // 1. Process active continuous ramp
    if (lane->active_ramp.active) {
        auto_active_ramp_t *ramp = &lane->active_ramp;
        if (current_sample >= ramp->end_sample) {
            sk_auto__apply(voice, (uint8_t)ramp->dest_op, ramp->target_val);
            ramp->active = false;
            lane->rate_phase = 0;
        } else {
            if (lane->rate_div > 1) {
                uint8_t phase = lane->rate_phase;
                lane->rate_phase = (uint8_t)((phase + 1U >= lane->rate_div) ? 0U : (phase + 1U));
                if (phase != 0U) {
                    return;
                }
            }

            float progress = (float)(int64_t)(current_sample - ramp->start_sample) * ramp->inv_total;
            if (progress < 0.0f) progress = 0.0f;
            else if (progress > 1.0f) progress = 1.0f;

            if (ramp->curve_type == AUTO_CURVE_QUADRATIC) {
                progress = progress * progress;
            } else if (ramp->curve_type == AUTO_CURVE_EXPONENTIAL) {
                progress = progress * progress * progress;
            } else if (ramp->curve_type == AUTO_CURVE_RC) {
                float q = 1.0f - progress;
                progress = 1.0f - q * q * q;
            }

            float cur_val = ramp->start_val + progress * ramp->span;
            sk_auto__apply(voice, (uint8_t)ramp->dest_op, cur_val);
            return;
        }
    } else if (lane->sustaining || current_sample < lane->next_sample) {
        return;
    }

    // 2. Advance instructions due at current_sample
    int budget = AUTO_MAX_INSTR_PER_SAMPLE;
    while (lane->state == AUTO_LANE_STATE_RUNNING && !lane->sustaining && current_sample >= lane->next_sample && !lane->active_ramp.active) {
        if (budget-- <= 0) {
            lane->state = AUTO_LANE_STATE_STOPPED;
            vl->active_lane_mask &= ~(1U << l);
            atomic_fetch_add_explicit(&s_budget_exhausted_count, 1, memory_order_relaxed);
            break;
        }
        if (lane->pc >= lane->def->instr_count) {
            lane->state = AUTO_LANE_STATE_COMPLETED;
            vl->active_lane_mask &= ~(1U << l);
            break;
        }

        const auto_instr_t *in = &lane->def->instructions[lane->pc];

        switch (in->opcode) {
            case AUTO_INSTR_NOP:
                lane->pc++;
                break;

            case AUTO_INSTR_SET: {
                float val = resolve_operand(lane, in->arg0);
                sk_auto__apply(voice, (uint8_t)in->dest_op, val);
                lane->pc++;
                break;
            }

            case AUTO_INSTR_RAMP: {
                float target = resolve_operand(lane, in->arg0);
                float dur_sec = resolve_operand(lane, in->arg1);
                double dur_exact = (double)dur_sec * (double)sk_auto__sample_rate();
                if (dur_sec <= 0.0f || dur_exact < 1.0) {
                    sk_auto__apply(voice, (uint8_t)in->dest_op, target);
                    lane->pc++;
                } else {
                    double start_exact = lane->exact_sample;
                    if (fabs((double)current_sample - start_exact) > 1.0) {
                        start_exact = (double)current_sample;
                    }
                    double end_exact = start_exact + dur_exact;
                    uint64_t end_sample = (uint64_t)(end_exact + 0.5);
                    float start_val = get_current_dest_val(voice, (uint8_t)in->dest_op);
                    lane->active_ramp.active = true;
                    lane->active_ramp.dest_op = in->dest_op;
                    lane->active_ramp.curve_type = in->curve_type;
                    lane->active_ramp.start_val = start_val;
                    lane->active_ramp.target_val = target;
                    lane->active_ramp.span = target - start_val;
                    lane->active_ramp.inv_total = (float)(1.0 / dur_exact);
                    lane->active_ramp.start_sample = current_sample;
                    lane->active_ramp.end_sample = end_sample;
                    lane->active_ramp.start_exact = start_exact;
                    lane->active_ramp.end_exact = end_exact;
                    lane->next_sample = end_sample;
                    lane->exact_sample = end_exact;
                    lane->rate_phase = 0;
                    lane->pc++;
                }
                break;
            }

                case AUTO_INSTR_WAIT: {
                    float dur_sec = resolve_operand(lane, in->arg1);
                    double dur_exact = (double)dur_sec * (double)sk_auto__sample_rate();
                    if (dur_sec <= 0.0f || dur_exact <= 0.0) {
                        lane->pc++;
                    } else {
                        double start_exact = lane->exact_sample;
                        if (fabs((double)current_sample - start_exact) > 1.0) {
                            start_exact = (double)current_sample;
                        }
                        double end_exact = start_exact + dur_exact;
                        lane->next_sample = (uint64_t)(end_exact + 0.5);
                        lane->exact_sample = end_exact;
                        lane->pc++;
                    }
                    break;
                }

                case AUTO_INSTR_TRIGGER: {
                    float vel = resolve_operand(lane, in->arg0);
                    sk_auto__trigger(voice, vel);
                    lane->pc++;
                    break;
                }

                case AUTO_INSTR_RELEASE:
                    sk_auto__release(voice);
                    lane->pc++;
                    break;

                case AUTO_INSTR_SUSTAIN:
                    if (!lane->one_shot) {
                        lane->sustaining = true;
                    }
                    lane->pc++;
                    break;

                case AUTO_INSTR_LOOP: {
                    int limit = (int)resolve_operand(lane, in->arg0);
                    if (limit <= 0) {
                        lane->pc = in->flags; // Infinite loop
                    } else if (lane->loop_counters[lane->pc] < limit - 1) {
                        lane->loop_counters[lane->pc]++;
                        lane->pc = in->flags;
                    } else {
                        lane->loop_counters[lane->pc] = 0;
                        lane->pc++;
                    }
                    break;
                }

                case AUTO_INSTR_END:
                default:
                    lane->state = AUTO_LANE_STATE_COMPLETED;
                    vl->active_lane_mask &= ~(1U << l);
                    break;
            }
    }
}

void auto_runtime_step_sample_mask(uint64_t current_sample, int voice, uint32_t lane_mask) {
    if (!voice_valid(voice)) return;

    auto_voice_lanes_t *vl = &s_voice_lanes[voice];
    uint32_t mask = (uint32_t)vl->active_lane_mask & lane_mask;
    if (mask == 0) return;

    while (mask) {
#if defined(__GNUC__) || defined(__clang__)
        int l = __builtin_ctz(mask);
#else
        int l = 0;
        while (((mask >> l) & 1U) == 0U) l++;
#endif
        mask &= (mask - 1U);
        auto_lane_t *lane = &vl->lanes[l];

        // Retire if voice was stolen/reallocated
        if (lane->voice_gen != s_voice_generation[voice]) {
            auto_lane_detach(voice, l);
            continue;
        }

        // Retire if instance was destroyed/recycled
        if (!lane->instance || !lane->instance->in_use || lane->instance_gen != lane->instance->generation) {
            auto_lane_detach(voice, l);
            continue;
        }

        sk_auto__step_lane(current_sample, voice, vl, l, lane);
    }
}

void auto_runtime_step_sample(uint64_t current_sample, int voice) {
    auto_runtime_step_sample_mask(current_sample, voice, 0xFFFFFFFFU);
}

void auto_runtime_step_env_block(uint64_t start_sample, int frame_count, int voice,
                                 uint8_t base_env_dest, float * const env_bufs[5],
                                 uint8_t *out_env_mask, uint8_t *out_rem_mask) {
    uint8_t env_mask = 0;
    uint8_t rem_mask = 0;
    if (frame_count <= 0 || !voice_valid(voice)) {
        if (out_env_mask) *out_env_mask = 0;
        if (out_rem_mask) *out_rem_mask = 0;
        return;
    }

    auto_voice_lanes_t *vl = &s_voice_lanes[voice];
    uint32_t mask = vl->active_lane_mask;
    if (mask == 0) {
        if (out_env_mask) *out_env_mask = 0;
        if (out_rem_mask) *out_rem_mask = 0;
        return;
    }

    const uint32_t all_env_bits = 0x1FU << base_env_dest;
    const uint64_t end_block = start_sample + (uint64_t)frame_count;

    while (mask) {
#if defined(__GNUC__) || defined(__clang__)
        int l = __builtin_ctz(mask);
#else
        int l = 0;
        while (((mask >> l) & 1U) == 0U) l++;
#endif
        mask &= (mask - 1U);
        auto_lane_t *lane = &vl->lanes[l];

        if (lane->voice_gen != s_voice_generation[voice]) {
            auto_lane_detach(voice, l);
            continue;
        }
        if (!lane->instance || !lane->instance->in_use || lane->instance_gen != lane->instance->generation) {
            auto_lane_detach(voice, l);
            continue;
        }

        uint32_t dmask = lane->def ? lane->def->dest_mask : 0U;
        if (dmask == 0U || (dmask & ~all_env_bits) != 0U || (dmask & (dmask - 1U)) != 0U) {
            rem_mask |= (uint8_t)(1U << l);
            continue;
        }

        int slot = -1;
        for (int s = 0; s < 5; s++) {
            if (dmask == (1U << (base_env_dest + s))) { slot = s; break; }
        }
        if (slot < 0 || !env_bufs[slot]) {
            rem_mask |= (uint8_t)(1U << l);
            continue;
        }

        if (!lane->active_ramp.active && (lane->sustaining || end_block <= lane->next_sample)) {
            continue;
        }

        float * restrict out = env_bufs[slot];
        const uint8_t dest = (uint8_t)(base_env_dest + slot);

        if (lane->active_ramp.active &&
            start_sample >= lane->active_ramp.start_sample &&
            end_block <= lane->active_ramp.end_sample &&
            lane->rate_div <= 1) {
            const auto_active_ramp_t *ramp = &lane->active_ramp;
            const float inv = ramp->inv_total;
            const float start_val = ramp->start_val;
            const float span = ramp->span;
            float progress = (float)(int64_t)(start_sample - ramp->start_sample) * inv;
            if (progress < 0.0f) progress = 0.0f;

            if (ramp->curve_type == AUTO_CURVE_LINEAR) {
                float cur_val = start_val + progress * span;
                const float dv = inv * span;
                for (int i = 0; i < frame_count; i++) {
                    float v = cur_val < 0.0f ? 0.0f : (cur_val > 1.0f ? 1.0f : cur_val);
                    out[i] = v;
                    cur_val += dv;
                }
            } else if (ramp->curve_type == AUTO_CURVE_QUADRATIC) {
                for (int i = 0; i < frame_count; i++) {
                    float p = progress > 1.0f ? 1.0f : progress;
                    float cur_val = start_val + (p * p) * span;
                    out[i] = cur_val < 0.0f ? 0.0f : (cur_val > 1.0f ? 1.0f : cur_val);
                    progress += inv;
                }
            } else if (ramp->curve_type == AUTO_CURVE_EXPONENTIAL) {
                for (int i = 0; i < frame_count; i++) {
                    float p = progress > 1.0f ? 1.0f : progress;
                    float cur_val = start_val + (p * p * p) * span;
                    out[i] = cur_val < 0.0f ? 0.0f : (cur_val > 1.0f ? 1.0f : cur_val);
                    progress += inv;
                }
            } else if (ramp->curve_type == AUTO_CURVE_RC) {
                for (int i = 0; i < frame_count; i++) {
                    float p = progress > 1.0f ? 1.0f : progress;
                    float q = 1.0f - p;
                    float cur_val = start_val + (1.0f - q * q * q) * span;
                    out[i] = cur_val < 0.0f ? 0.0f : (cur_val > 1.0f ? 1.0f : cur_val);
                    progress += inv;
                }
            } else {
                for (int i = 0; i < frame_count; i++) {
                    float p = progress > 1.0f ? 1.0f : progress;
                    float cur_val = start_val + p * span;
                    out[i] = cur_val < 0.0f ? 0.0f : (cur_val > 1.0f ? 1.0f : cur_val);
                    progress += inv;
                }
            }
            sk_auto__apply(voice, dest, out[frame_count - 1]);
            env_mask |= (uint8_t)(1U << slot);
            continue;
        }

        for (int i = 0; i < frame_count; i++) {
            sk_auto__step_lane(start_sample + (uint64_t)i, voice, vl, l, lane);
            out[i] = sk_auto__get(voice, dest);
        }
        env_mask |= (uint8_t)(1U << slot);
    }

    if (out_env_mask) *out_env_mask = env_mask;
    if (out_rem_mask) *out_rem_mask = rem_mask;
}

void auto_runtime_step_block(uint64_t start_sample, int frame_count, int voice) {
    if (frame_count <= 0 || !voice_valid(voice)) return;

    auto_voice_lanes_t *vl = &s_voice_lanes[voice];
    if (vl->active_lane_mask == 0) return;

    const uint64_t end_block = start_sample + (uint64_t)frame_count;

    for (int l = 0; l < AUTO_LANES_PER_VOICE; l++) {
        if (!(vl->active_lane_mask & (1U << l))) continue;
        auto_lane_t *lane = &vl->lanes[l];

        if (lane->voice_gen != s_voice_generation[voice]) {
            auto_lane_detach(voice, l);
            continue;
        }

        if (!lane->instance || !lane->instance->in_use || lane->instance_gen != lane->instance->generation) {
            auto_lane_detach(voice, l);
            continue;
        }

        if (lane->active_ramp.active) {
            const auto_active_ramp_t *ramp = &lane->active_ramp;
            if (start_sample >= ramp->start_sample && end_block <= ramp->end_sample && lane->rate_div <= 1) {
                const uint8_t dest = (uint8_t)ramp->dest_op;
                const float inv = ramp->inv_total;
                const float start_val = ramp->start_val;
                const float span = ramp->span;
                float progress = (float)((double)start_sample - ramp->start_exact) * inv;
                if (progress < 0.0f) progress = 0.0f;

                if (ramp->curve_type == AUTO_CURVE_LINEAR) {
                    float cur_val = start_val + progress * span;
                    const float dv = inv * span;
                    for (int i = 0; i < frame_count; i++) {
                        sk_auto__apply(voice, dest, cur_val);
                        cur_val += dv;
                    }
                } else if (ramp->curve_type == AUTO_CURVE_QUADRATIC) {
                    for (int i = 0; i < frame_count; i++) {
                        float p2 = progress * progress;
                        sk_auto__apply(voice, dest, start_val + p2 * span);
                        progress += inv;
                    }
                } else if (ramp->curve_type == AUTO_CURVE_EXPONENTIAL) {
                    for (int i = 0; i < frame_count; i++) {
                        float p3 = progress * progress * progress;
                        sk_auto__apply(voice, dest, start_val + p3 * span);
                        progress += inv;
                    }
                } else if (ramp->curve_type == AUTO_CURVE_RC) {
                    for (int i = 0; i < frame_count; i++) {
                        float p = progress > 1.0f ? 1.0f : progress;
                        float q = 1.0f - p;
                        sk_auto__apply(voice, dest, start_val + (1.0f - q * q * q) * span);
                        progress += inv;
                    }
                } else {
                    for (int i = 0; i < frame_count; i++) {
                        sk_auto__apply(voice, dest, start_val + progress * span);
                        progress += inv;
                    }
                }
                continue;
            }
        } else if (lane->state != AUTO_LANE_STATE_RUNNING || lane->sustaining || end_block <= lane->next_sample) {
            continue;
        }

        for (int i = 0; i < frame_count; i++) {
            sk_auto__step_lane(start_sample + (uint64_t)i, voice, vl, l, lane);
            if (!(vl->active_lane_mask & (1U << l))) break;
        }
    }
}

void auto_print_lanes(int voice, void (*print_fn)(void *user, const char *fmt, ...), void *user) {
    if (!print_fn) return;
    print_fn(user, "# Voice %d Automation Lanes:\n", voice);
    for (int l = 0; l < AUTO_LANES_PER_VOICE; l++) {
        const auto_lane_t *lane = auto_lane_get(voice, l);
        if (!lane || lane->state == AUTO_LANE_STATE_FREE) {
            print_fn(user, "#   Lane %d: [FREE]\n", l);
            continue;
        }
        const char *state_str = "UNKNOWN";
        if (lane->sustaining) {
            state_str = "SUSTAIN";
        } else {
            switch (lane->state) {
                case AUTO_LANE_STATE_STOPPED:   state_str = "STOPPED"; break;
                case AUTO_LANE_STATE_RUNNING:   state_str = "RUNNING"; break;
                case AUTO_LANE_STATE_PAUSED:    state_str = "PAUSED"; break;
                case AUTO_LANE_STATE_COMPLETED: state_str = "COMPLETED"; break;
                default: break;
            }
        }
        print_fn(user, "#   Lane %d: [%s] def:%u (\"%s\") pc:%u/%u dest:0x%x",
                 l, state_str,
                 lane->def ? lane->def->def_id : 0,
                 lane->def ? lane->def->name : "",
                 lane->pc,
                 lane->def ? lane->def->instr_count : 0,
                 lane->dest_mask);
        if (lane->instance && lane->def && lane->def->param_count > 0) {
            print_fn(user, " params:[");
            for (int p = 0; p < lane->def->param_count; p++) {
                print_fn(user, "%s%s=%.2f", p > 0 ? " " : "",
                         lane->def->params[p].name,
                         atomic_load_explicit(&lane->instance->params[p], memory_order_acquire));
            }
            print_fn(user, "]");
        }
        print_fn(user, "\n");
    }
}

void auto_print_lane_detail(int voice, int lane_idx, void (*print_fn)(void *user, const char *fmt, ...), void *user) {
    if (!print_fn) return;
    if (!voice_valid(voice) || lane_idx < 0 || lane_idx >= AUTO_LANES_PER_VOICE) {
        print_fn(user, "# Invalid voice %d or lane %d\n", voice, lane_idx);
        return;
    }
    const auto_lane_t *lane = auto_lane_get(voice, lane_idx);
    if (!lane || lane->state == AUTO_LANE_STATE_FREE) {
        print_fn(user, "# Voice %d Lane %d: [FREE] (no automation attached)\n", voice, lane_idx);
        return;
    }

    const char *state_str = lane->sustaining ? "SUSTAIN" :
        (lane->state == AUTO_LANE_STATE_RUNNING ? "RUNNING" :
         (lane->state == AUTO_LANE_STATE_PAUSED ? "PAUSED" :
          (lane->state == AUTO_LANE_STATE_STOPPED ? "STOPPED" : "COMPLETED")));

    const auto_def_t *d = lane->def;
    print_fn(user, "# Voice %d Lane %d Automation Details:\n", voice, lane_idx);
    print_fn(user, "#   State: [%s] (PC: %u/%u)\n", state_str, lane->pc, d ? d->instr_count : 0);
    if (d) {
        print_fn(user, "#   Definition: [%u] \"%s\"\n", d->def_id, d->name);

        print_fn(user, "#   Destinations: ");
        int first = 1;
        for (int op = 0; op < 32; op++) {
            if (lane->dest_mask & (1U << op)) {
                const char *nm = sk_auto__dest_name((uint8_t)op);
                print_fn(user, "%s%s", first ? "" : ", ", nm ? nm : "unknown");
                first = 0;
            }
        }
        print_fn(user, "\n");

        if (lane->active_ramp.active) {
            const char *rnm = sk_auto__dest_name((uint8_t)lane->active_ramp.dest_op);
            uint64_t now = (sk_auto__host.get_sample_count ? sk_auto__host.get_sample_count(sk_auto__host.user) : 0);
            float prog = 0.0f;
            if (lane->active_ramp.end_sample > lane->active_ramp.start_sample) {
                if (now >= lane->active_ramp.end_sample) prog = 100.0f;
                else if (now > lane->active_ramp.start_sample) {
                    prog = 100.0f * (float)(now - lane->active_ramp.start_sample) /
                           (float)(lane->active_ramp.end_sample - lane->active_ramp.start_sample);
                }
            }
            print_fn(user, "#   Active Ramp: %s %.4g -> %.4g (progress: %.1f%%)\n",
                     rnm ? rnm : "dest",
                     lane->active_ramp.start_val,
                     lane->active_ramp.target_val,
                     prog);
        }

        if (lane->instance && d->param_count > 0) {
            print_fn(user, "#   Live Parameters (%d):\n", d->param_count);
            for (int p = 0; p < d->param_count; p++) {
                print_fn(user, "#     [%d] %-12s = %.4f (default: %.4f)\n",
                         p, d->params[p].name,
                         atomic_load_explicit(&lane->instance->params[p], memory_order_acquire),
                         d->params[p].default_val);
            }
        }

        print_fn(user, "#   Instructions (%d):\n", d->instr_count);
        for (int i = 0; i < d->instr_count; i++) {
            char ibuf[128];
            auto_format_instruction(d, &d->instructions[i], ibuf, sizeof(ibuf));
            const char *marker = ((lane->state == AUTO_LANE_STATE_RUNNING || lane->sustaining) && (lane->pc == (uint32_t)i)) ? "->" : "  ";
            print_fn(user, "#    %s [%2d] %s\n", marker, i, ibuf);
        }
    }
}

#endif /* SK_AUTO_IMPLEMENTATION_DONE */
#endif /* SK_AUTO_IMPLEMENTATION */
