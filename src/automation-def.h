#ifndef SKRED_AUTOMATION_DEF_H
#define SKRED_AUTOMATION_DEF_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "synth-ops.h"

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
    AUTO_CURVE_EXPONENTIAL  = 2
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
    uint8_t        dest_op;     /* synth_op_id_t destination */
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
int auto_def_add_set(auto_def_t *def, synth_op_id_t dest, auto_operand_t val);
int auto_def_add_ramp(auto_def_t *def, synth_op_id_t dest, auto_curve_type_t curve,
                      auto_operand_t duration_sec, auto_operand_t target_val);
int auto_def_add_wait(auto_def_t *def, auto_operand_t duration_sec);
int auto_def_add_trigger(auto_def_t *def, auto_operand_t velocity);
int auto_def_add_release(auto_def_t *def);
int auto_def_add_sustain(auto_def_t *def);
int auto_def_add_loop(auto_def_t *def, uint8_t target_instr, auto_operand_t count);
int auto_def_add_end(auto_def_t *def);

/* Convenience ADSR generator for envelope unification */
int auto_def_init_adsr(auto_def_t *def, uint16_t def_id, const char *name,
                       synth_op_id_t dest,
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
                      synth_op_id_t dest, float rate_hz, float center, float depth,
                      auto_lfo_shape_t shape);

/* Finalize and seal definition into an immutable resource */
int auto_def_seal(auto_def_t *def);

/* Text compiler frontend (Stage 6) */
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
void auto_print_registry(void (*print_fn)(void *user, const char *fmt, ...), void *user);
void auto_format_instruction(const auto_def_t *d, const auto_instr_t *in, char *buf, size_t sz);
void auto_decompile_dsl(const auto_def_t *d, char *buf, size_t sz);
void auto_print_def(const auto_def_t *d, void (*print_fn)(void *user, const char *fmt, ...), void *user);

#ifdef __cplusplus
}
#endif

#endif /* SKRED_AUTOMATION_DEF_H */
