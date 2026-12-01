#include "automation-def.h"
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

int auto_def_add_set(auto_def_t *def, synth_op_id_t dest, auto_operand_t val) {
    if (!synth_op_id_valid((uint8_t)dest)) return AUTO_ERR_INVALID_DEST;
    auto_instr_t instr;
    memset(&instr, 0, sizeof(instr));
    instr.opcode = AUTO_INSTR_SET;
    instr.dest_op = (uint8_t)dest;
    instr.arg0 = val;
    return append_instr(def, &instr);
}

int auto_def_add_ramp(auto_def_t *def, synth_op_id_t dest, auto_curve_type_t curve,
                      auto_operand_t duration_sec, auto_operand_t target_val) {
    if (!synth_op_id_valid((uint8_t)dest)) return AUTO_ERR_INVALID_DEST;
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
    instr.dest_op = SYNTH_OP_TRIGGER;
    instr.arg0 = velocity;
    return append_instr(def, &instr);
}

int auto_def_add_release(auto_def_t *def) {
    auto_instr_t instr;
    memset(&instr, 0, sizeof(instr));
    instr.opcode = AUTO_INSTR_RELEASE;
    instr.dest_op = SYNTH_OP_RELEASE;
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
                       synth_op_id_t dest,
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
                      synth_op_id_t dest, float rate_hz, float center, float depth,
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
                if (!synth_op_id_valid(in->dest_op)) return AUTO_ERR_INVALID_DEST;
                if (!validate_operand(def, in->arg0)) return AUTO_ERR_INVALID_PARAM;
                dest_mask |= (1U << in->dest_op);
                break;

            case AUTO_INSTR_RAMP:
                if (!synth_op_id_valid(in->dest_op)) return AUTO_ERR_INVALID_DEST;
                if (!validate_operand(def, in->arg0)) return AUTO_ERR_INVALID_PARAM;
                if (!validate_operand(def, in->arg1)) return AUTO_ERR_INVALID_PARAM;
                dest_mask |= (1U << in->dest_op);
                break;

            case AUTO_INSTR_WAIT:
                if (!validate_operand(def, in->arg1)) return AUTO_ERR_INVALID_PARAM;
                break;

            case AUTO_INSTR_TRIGGER:
                if (!validate_operand(def, in->arg0)) return AUTO_ERR_INVALID_PARAM;
                dest_mask |= SYNTH_DEST_MASK_TRIGGER;
                break;

            case AUTO_INSTR_RELEASE:
                dest_mask |= SYNTH_DEST_MASK_RELEASE;
                break;

            case AUTO_INSTR_SUSTAIN:
                break;

            case AUTO_INSTR_LOOP:
                if (in->flags >= def->instr_count) return AUTO_ERR_MALFORMED;
                if (!validate_operand(def, in->arg0)) return AUTO_ERR_INVALID_PARAM;
                break;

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
    const synth_op_desc_t *desc = synth_op_descriptor((synth_op_id_t)in->dest_op);
    const char *dest_name = desc ? desc->name : "dest";
    const char *curve_name = (in->curve_type == AUTO_CURVE_EXPONENTIAL) ? "exp" :
                             ((in->curve_type == AUTO_CURVE_QUADRATIC) ? "quad" : "linear");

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
        for (int op = 0; op < SYNTH_OP_COUNT; op++) {
            if (d->dest_mask & (1U << op)) {
                const synth_op_desc_t *desc = synth_op_descriptor((synth_op_id_t)op);
                print_fn(user, "%s%s", first ? "" : ", ", desc ? desc->name : "unknown");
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

static int parse_dest(const char *tok, synth_op_id_t *out_dest) {
    if (!tok) return -1;
    if (strcasecmp(tok, "pitch") == 0 || strcasecmp(tok, "freq") == 0) {
        *out_dest = SYNTH_OP_PITCH; return 0;
    }
    if (strcasecmp(tok, "amp") == 0 || strcasecmp(tok, "gain") == 0 || strcasecmp(tok, "vol") == 0) {
        *out_dest = SYNTH_OP_AMP; return 0;
    }
    if (strcasecmp(tok, "filter") == 0 || strcasecmp(tok, "cutoff") == 0 || strcasecmp(tok, "fc") == 0 || strcasecmp(tok, "filter_freq") == 0) {
        *out_dest = SYNTH_OP_FILTER_FREQ; return 0;
    }
    if (strcasecmp(tok, "res") == 0 || strcasecmp(tok, "resonance") == 0 || strcasecmp(tok, "q") == 0 || strcasecmp(tok, "filter_res") == 0) {
        *out_dest = SYNTH_OP_FILTER_RES; return 0;
    }
    if (strcasecmp(tok, "pan") == 0) {
        *out_dest = SYNTH_OP_PAN; return 0;
    }
    if (strcasecmp(tok, "pwm") == 0 || strcasecmp(tok, "pulse_width") == 0) {
        *out_dest = SYNTH_OP_PWM; return 0;
    }
    if (strcasecmp(tok, "cz") == 0 || strcasecmp(tok, "distortion") == 0 || strcasecmp(tok, "c1") == 0) {
        *out_dest = SYNTH_OP_CZ_DISTORTION; return 0;
    }
    if (strcasecmp(tok, "bend") == 0 || strcasecmp(tok, "pitch_bend") == 0 || strcasecmp(tok, "pb") == 0) {
        *out_dest = SYNTH_OP_PITCH_BEND; return 0;
    }
    if (strcasecmp(tok, "amp_bend") == 0 || strcasecmp(tok, "ab") == 0) {
        *out_dest = SYNTH_OP_AMP_BEND; return 0;
    }
    if (strcasecmp(tok, "delay_send") == 0 || strcasecmp(tok, "dsend") == 0 ||
        strcasecmp(tok, "delay") == 0 || strcasecmp(tok, "echo") == 0) {
        *out_dest = SYNTH_OP_DELAY_SEND; return 0;
    }
    if (strcasecmp(tok, "noise") == 0 || strcasecmp(tok, "noise_mix") == 0 || strcasecmp(tok, "nm") == 0) {
        *out_dest = SYNTH_OP_NOISE_MIX; return 0;
    }
    return -1;
}

static int parse_curve(const char *tok, auto_curve_type_t *out_curve) {
    if (!tok) return 0;
    if (strcasecmp(tok, "linear") == 0) { *out_curve = AUTO_CURVE_LINEAR; return 0; }
    if (strcasecmp(tok, "quad") == 0 || strcasecmp(tok, "quadratic") == 0) { *out_curve = AUTO_CURVE_QUADRATIC; return 0; }
    if (strcasecmp(tok, "exp") == 0 || strcasecmp(tok, "exponential") == 0) { *out_curve = AUTO_CURVE_EXPONENTIAL; return 0; }
    return -1;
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
            synth_op_id_t dest;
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
            synth_op_id_t dest;
            if (parse_dest(tdest, &dest) != 0) {
                if (err_buf && err_len > 0) snprintf(err_buf, err_len, "unknown ramp destination '%s'", tdest ? tdest : "");
                return AUTO_ERR_INVALID_DEST;
            }
            // Skip optional 'in' word (e.g. ramp pitch 880 in 0.5)
            if (tdur && strcasecmp(tdur, "in") == 0) {
                tdur = strtok_r(NULL, " \t\r\n,;", &saveptr);
            }
            auto_operand_t target_op, dur_op;
            if (parse_operand(def, ttgt, &target_op) != 0 || parse_operand(def, tdur, &dur_op) != 0) {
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
            if (parse_operand(def, tdur, &dur_op) != 0) {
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
            synth_op_id_t dest;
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
                if (dest == SYNTH_OP_AMP) {
                    start_v = -90.0f;
                    peak_v = 0.0f;
                    end_v = -90.0f;
                } else if (dest == SYNTH_OP_FILTER_FREQ) {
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
            synth_op_id_t dest;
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
                if (dest == SYNTH_OP_FILTER_FREQ) center = 2500.0f;
                else if (dest == SYNTH_OP_PWM) center = 0.5f;
                else center = 0.0f; // relative bend, amp_bend, pan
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
