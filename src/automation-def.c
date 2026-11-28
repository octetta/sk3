#include "automation-def.h"
#include <string.h>
#include <math.h>

static auto_def_t s_auto_registry[AUTO_MAX_DEFINITIONS];
static int        s_auto_registry_count = 0;

int auto_def_init(auto_def_t *def, uint16_t def_id, const char *name) {
    if (!def) return AUTO_ERR_NULL;
    memset(def, 0, sizeof(*def));
    def->magic = AUTO_DEF_MAGIC;
    def->def_id = def_id;
    def->version = 1;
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

void auto_registry_clear(void) {
    memset(s_auto_registry, 0, sizeof(s_auto_registry));
    s_auto_registry_count = 0;
}
