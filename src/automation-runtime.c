#include "automation-runtime.h"
#include "synth.h"
#include "synth-state.h"
#include <string.h>
#include <math.h>

static auto_instance_t    s_instances[AUTO_MAX_INSTANCES];
static auto_voice_lanes_t s_voice_lanes[VOICE_MAX_HARD_LIMIT];
static uint32_t           s_voice_generation[VOICE_MAX_HARD_LIMIT];
static int                s_runtime_voice_count = 0;

static auto_def_t         s_legacy_envelope_defs[VOICE_MAX_HARD_LIMIT][AUTO_LANES_PER_VOICE];
static auto_instance_t   *s_legacy_envelope_insts[VOICE_MAX_HARD_LIMIT][AUTO_LANES_PER_VOICE];

/* Lock-free SPSC queue for parameter updates */
static auto_param_update_t s_update_queue[AUTO_UPDATE_QUEUE_CAPACITY];
static atomic_int_t        s_queue_head = 0; // Consumer (audio thread)
static atomic_int_t        s_queue_tail = 0; // Producer (control thread)

static inline bool voice_valid(int voice) {
    int max = synth_config.voice_max > 0 ? synth_config.voice_max : VOICE_MAX_HARD_LIMIT;
    return voice >= 0 && voice < max;
}

void auto_runtime_init(int voice_count) {
    auto_runtime_free();
    s_runtime_voice_count = (voice_count > 0 && voice_count <= VOICE_MAX_HARD_LIMIT)
        ? voice_count : VOICE_MAX_HARD_LIMIT;
}

void auto_runtime_free(void) {
    memset(s_instances, 0, sizeof(s_instances));
    memset(s_voice_lanes, 0, sizeof(s_voice_lanes));
    memset(s_voice_generation, 0, sizeof(s_voice_generation));
    memset(s_legacy_envelope_defs, 0, sizeof(s_legacy_envelope_defs));
    memset(s_legacy_envelope_insts, 0, sizeof(s_legacy_envelope_insts));
    atomic_store_int(&s_queue_head, 0);
    atomic_store_int(&s_queue_tail, 0);
    s_runtime_voice_count = 0;
}

auto_instance_t *auto_instance_create(const auto_def_t *def) {
    if (!def || !def->is_sealed) return NULL;

    for (int i = 0; i < AUTO_MAX_INSTANCES; i++) {
        if (!s_instances[i].in_use) {
            auto_instance_t *inst = &s_instances[i];
            inst->instance_id = (uint16_t)i;
            inst->generation++;
            inst->def = def;
            inst->in_use = true;
            for (int p = 0; p < def->param_count; p++) {
                atomic_store_float(&inst->params[p], def->params[p].default_val);
            }
            return inst;
        }
    }
    return NULL;
}

int auto_instance_set_param(auto_instance_t *inst, uint8_t param_idx, float val) {
    if (!inst || !inst->in_use || !inst->def) return AUTO_ERR_NULL;
    if (param_idx >= inst->def->param_count) return AUTO_ERR_INVALID_PARAM;
    if (!isfinite(val)) return AUTO_ERR_MALFORMED;

    const auto_param_decl_t *decl = &inst->def->params[param_idx];
    float clamped = fmaxf(decl->min_val, fminf(decl->max_val, val));
    atomic_store_float(&inst->params[param_idx], clamped);
    return AUTO_OK;
}

int auto_instance_schedule_param(auto_instance_t *inst, uint8_t param_idx, float val, uint64_t effective_sample) {
    if (!inst || !inst->in_use || !inst->def) return AUTO_ERR_NULL;
    if (param_idx >= inst->def->param_count) return AUTO_ERR_INVALID_PARAM;
    if (!isfinite(val)) return AUTO_ERR_MALFORMED;

    int tail = atomic_load_int(&s_queue_tail);
    int head = atomic_load_int(&s_queue_head);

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

    MEMORY_BARRIER();
    atomic_store_int(&s_queue_tail, next_tail);
    return AUTO_OK;
}

float auto_instance_get_param(const auto_instance_t *inst, uint8_t param_idx) {
    if (!inst || !inst->in_use || !inst->def || param_idx >= inst->def->param_count) {
        return 0.0f;
    }
    return atomic_load_float(&inst->params[param_idx]);
}

void auto_instance_destroy(auto_instance_t *inst) {
    if (!inst) return;
    // Detach from any lanes using this instance
    for (int v = 0; v < s_runtime_voice_count; v++) {
        for (int l = 0; l < AUTO_LANES_PER_VOICE; l++) {
            if (s_voice_lanes[v].lanes[l].instance == inst) {
                auto_lane_detach(v, l);
            }
        }
    }
    inst->in_use = false;
    inst->def = NULL;
    inst->generation++;
}

int auto_lane_attach(int voice, int lane_idx, auto_instance_t *inst) {
    if (!voice_valid(voice) || lane_idx < 0 || lane_idx >= AUTO_LANES_PER_VOICE) {
        return AUTO_ERR_MALFORMED;
    }
    if (!inst || !inst->in_use || !inst->def || !inst->def->is_sealed) {
        return AUTO_ERR_NULL;
    }

    auto_voice_lanes_t *vl = &s_voice_lanes[voice];
    auto_lane_t *lane = &vl->lanes[lane_idx];

    // If this lane is currently holding a destination, release it first
    uint32_t current_held = (lane->state != AUTO_LANE_STATE_FREE) ? lane->dest_mask : 0;
    uint32_t remaining_mask = vl->owned_dest_mask & ~current_held;

    // Option A: Strict destination conflict check against other active lanes
    if ((remaining_mask & inst->def->dest_mask) != 0) {
        return AUTO_ERR_DEST_CONFLICT;
    }

    // Detach prior configuration
    if (lane->state != AUTO_LANE_STATE_FREE) {
        auto_lane_detach(voice, lane_idx);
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

int auto_lane_detach(int voice, int lane_idx) {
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

int auto_lane_start(int voice, int lane_idx, uint64_t sample_epoch) {
    if (!voice_valid(voice) || lane_idx < 0 || lane_idx >= AUTO_LANES_PER_VOICE) {
        return AUTO_ERR_MALFORMED;
    }

    auto_voice_lanes_t *vl = &s_voice_lanes[voice];
    auto_lane_t *lane = &vl->lanes[lane_idx];

    if (lane->state == AUTO_LANE_STATE_FREE || !lane->def || !lane->instance) {
        return AUTO_ERR_NOT_SEALED;
    }

    lane->pc = 0;
    lane->next_sample = sample_epoch;
    lane->sustaining = false;
    lane->state = AUTO_LANE_STATE_RUNNING;
    memset(&lane->active_ramp, 0, sizeof(lane->active_ramp));
    memset(lane->loop_counters, 0, sizeof(lane->loop_counters));
    vl->active_lane_mask |= (1U << lane_idx);

    return AUTO_OK;
}

int auto_lane_stop(int voice, int lane_idx) {
    if (!voice_valid(voice) || lane_idx < 0 || lane_idx >= AUTO_LANES_PER_VOICE) {
        return AUTO_ERR_MALFORMED;
    }

    auto_voice_lanes_t *vl = &s_voice_lanes[voice];
    auto_lane_t *lane = &vl->lanes[lane_idx];

    if (lane->state == AUTO_LANE_STATE_FREE) return AUTO_OK;

    lane->state = AUTO_LANE_STATE_STOPPED;
    lane->active_ramp.active = false;
    vl->active_lane_mask &= ~(1U << lane_idx);
    return AUTO_OK;
}

int auto_lane_pause(int voice, int lane_idx) {
    if (!voice_valid(voice) || lane_idx < 0 || lane_idx >= AUTO_LANES_PER_VOICE) {
        return AUTO_ERR_MALFORMED;
    }

    auto_voice_lanes_t *vl = &s_voice_lanes[voice];
    auto_lane_t *lane = &vl->lanes[lane_idx];

    if (lane->state == AUTO_LANE_STATE_RUNNING) {
        lane->state = AUTO_LANE_STATE_PAUSED;
        vl->active_lane_mask &= ~(1U << lane_idx);
    }
    return AUTO_OK;
}

int auto_lane_resume(int voice, int lane_idx) {
    if (!voice_valid(voice) || lane_idx < 0 || lane_idx >= AUTO_LANES_PER_VOICE) {
        return AUTO_ERR_MALFORMED;
    }

    auto_voice_lanes_t *vl = &s_voice_lanes[voice];
    auto_lane_t *lane = &vl->lanes[lane_idx];

    if (lane->state == AUTO_LANE_STATE_PAUSED) {
        lane->state = AUTO_LANE_STATE_RUNNING;
        vl->active_lane_mask |= (1U << lane_idx);
    }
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
    for (int l = 0; l < AUTO_LANES_PER_VOICE; l++) {
        if (s_voice_lanes[voice].lanes[l].state != AUTO_LANE_STATE_FREE) return true;
    }
    return false;
}

uint32_t auto_voice_owned_dest_mask(int voice) {
    if (!voice_valid(voice)) return 0;
    return s_voice_lanes[voice].owned_dest_mask;
}

int auto_legacy_envelope_set(int voice, int lane_idx, synth_op_id_t dest,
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

    if (dest == SYNTH_OP_AMP_BEND) {
        start_val = -1.0f;
        peak_val = 0.0f;
        sustain_val = (s <= 0.001f) ? -1.0f : (s >= 1.0f ? 0.0f : (s - 1.0f));
        end_val = -1.0f;
        curve = AUTO_CURVE_EXPONENTIAL;
    } else if (dest == SYNTH_OP_PITCH_BEND) {
        start_val = 0.0f;
        float depth = (sv.freq_env_depth && sv.freq_env_depth[voice] != 0.0f) ? sv.freq_env_depth[voice] : 1.0f;
        peak_val = depth;
        sustain_val = depth * s;
        end_val = 0.0f;
        curve = AUTO_CURVE_EXPONENTIAL;
    } else if (dest == SYNTH_OP_FILTER_FREQ) {
        float base_cutoff = (sv.filter_freq && sv.filter_freq[voice] > 0.0f) ? sv.filter_freq[voice] : 400.0f;
        float depth = (sv.filter_env_depth && sv.filter_env_depth[voice] != 0.0f) ? sv.filter_env_depth[voice] : 3600.0f;
        start_val = base_cutoff;
        peak_val = fminf(20000.0f, base_cutoff + depth);
        sustain_val = fminf(20000.0f, base_cutoff + depth * s);
        end_val = base_cutoff;
        curve = AUTO_CURVE_EXPONENTIAL;
        if (sv.filter_mode && sv.filter_mode[voice] == 0) sv.filter_mode[voice] = 1;
    } else if (dest == SYNTH_OP_PWM) {
        start_val = 0.5f;
        peak_val = 0.85f;
        sustain_val = 0.5f + (0.35f * s);
        end_val = 0.5f;
    } else if (dest == SYNTH_OP_CZ_DISTORTION) {
        start_val = 0.0f;
        peak_val = 0.8f;
        sustain_val = 0.8f * s;
        end_val = 0.0f;
    } else if (dest == SYNTH_OP_DELAY_SEND) {
        start_val = 0.0f;
        peak_val = 1.0f;
        sustain_val = s;
        end_val = 0.0f;
    } else {
        return AUTO_ERR_INVALID_DEST;
    }

    auto_lane_detach(voice, lane_idx);
    if (s_legacy_envelope_insts[voice][lane_idx]) {
        auto_instance_destroy(s_legacy_envelope_insts[voice][lane_idx]);
        s_legacy_envelope_insts[voice][lane_idx] = NULL;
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

void auto_voice_reset(int voice) {
    if (!voice_valid(voice)) return;
    s_voice_generation[voice]++;
    auto_voice_lanes_t *vl = &s_voice_lanes[voice];
    for (int l = 0; l < AUTO_LANES_PER_VOICE; l++) {
        if (vl->lanes[l].state != AUTO_LANE_STATE_FREE) {
            auto_lane_detach(voice, l);
        }
    }
    vl->owned_dest_mask = 0;
    vl->active_lane_mask = 0;
}

void auto_voice_release(int voice) {
    if (!voice_valid(voice)) return;
    auto_voice_lanes_t *vl = &s_voice_lanes[voice];
    for (int l = 0; l < AUTO_LANES_PER_VOICE; l++) {
        auto_lane_t *lane = &vl->lanes[l];
        if (lane->state != AUTO_LANE_STATE_RUNNING) continue;
        if (lane->sustaining) {
            lane->sustaining = false;
            lane->next_sample = 0;
        } else if (lane->def && lane->def->sustain_instr >= 0 &&
                   lane->pc <= (uint32_t)lane->def->sustain_instr) {
            lane->active_ramp.active = false;
            lane->sustaining = false;
            lane->pc = (uint32_t)(lane->def->sustain_instr + 1);
            lane->next_sample = 0;
        }
    }
}

void auto_voice_trigger(int voice) {
    if (!voice_valid(voice)) return;
    auto_voice_lanes_t *vl = &s_voice_lanes[voice];
    for (int l = 0; l < AUTO_LANES_PER_VOICE; l++) {
        auto_lane_t *lane = &vl->lanes[l];
        if (lane->state != AUTO_LANE_STATE_FREE && lane->state != AUTO_LANE_STATE_PAUSED) {
            lane->pc = 0;
            lane->next_sample = 0;
            lane->sustaining = false;
            lane->active_ramp.active = false;
            lane->state = AUTO_LANE_STATE_RUNNING;
            vl->active_lane_mask |= (1U << l);
        }
    }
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
        return atomic_load_float(&lane->instance->params[op.param_idx]);
    }
    return 0.0f;
}

static float get_current_dest_val(int voice, synth_op_id_t dest) {
    switch (dest) {
        case SYNTH_OP_PITCH:         return sv.freq ? sv.freq[voice] : 440.0f;
        case SYNTH_OP_AMP:           return sv.user_amp ? sv.user_amp[voice] : 0.0f;
        case SYNTH_OP_FILTER_FREQ:   return sv.filter_freq ? sv.filter_freq[voice] : 8000.0f;
        case SYNTH_OP_FILTER_RES:    return sv.filter_res ? sv.filter_res[voice] : 0.707f;
        case SYNTH_OP_PAN:           return sv.pan ? sv.pan[voice] : 0.0f;
        case SYNTH_OP_PWM:           return sv.pulse_width ? sv.pulse_width[voice] : 0.5f;
        case SYNTH_OP_CZ_DISTORTION: return sv.cz_distortion ? sv.cz_distortion[voice] : 0.0f;
        case SYNTH_OP_PITCH_BEND:    return sv.freq_bend ? sv.freq_bend[voice] : 0.0f;
        case SYNTH_OP_AMP_BEND:      return sv.amp_bend ? sv.amp_bend[voice] : 0.0f;
        case SYNTH_OP_DELAY_SEND:    return sv.delay_send ? sv.delay_send[voice] : 0.0f;
        default:                     return 0.0f;
    }
}

void auto_runtime_process_updates(uint64_t current_sample) {
    int head = atomic_load_int(&s_queue_head);
    int tail = atomic_load_int(&s_queue_tail);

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
                atomic_store_float(&inst->params[item->param_idx], item->val);
            }
        }

        head = (head + 1) & (AUTO_UPDATE_QUEUE_CAPACITY - 1);
        atomic_store_int(&s_queue_head, head);
    }
}

void auto_runtime_step_sample(uint64_t current_sample, int voice) {
    if (!voice_valid(voice)) return;

    auto_voice_lanes_t *vl = &s_voice_lanes[voice];
    if (vl->active_lane_mask == 0) return;

    for (int l = 0; l < AUTO_LANES_PER_VOICE; l++) {
        if (!(vl->active_lane_mask & (1U << l))) continue;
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

        // 1. Process active continuous ramp
        if (lane->active_ramp.active) {
            auto_active_ramp_t *ramp = &lane->active_ramp;
            if (current_sample >= ramp->end_sample) {
                synth_op_execute(voice, (synth_op_id_t)ramp->dest_op, ramp->target_val);
                ramp->active = false;
            } else {
                uint64_t elapsed = current_sample - ramp->start_sample;
                uint64_t total = ramp->end_sample - ramp->start_sample;
                float progress = total > 0 ? (float)elapsed / (float)total : 1.0f;

                if (ramp->curve_type == AUTO_CURVE_QUADRATIC) {
                    progress = progress * progress;
                } else if (ramp->curve_type == AUTO_CURVE_EXPONENTIAL) {
                    progress = progress * progress * progress;
                }

                float cur_val = ramp->start_val + progress * (ramp->target_val - ramp->start_val);
                synth_op_execute(voice, (synth_op_id_t)ramp->dest_op, cur_val);
            }
        }

        // 2. Advance instructions due at current_sample
        while (lane->state == AUTO_LANE_STATE_RUNNING && !lane->sustaining && current_sample >= lane->next_sample && !lane->active_ramp.active) {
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
                    synth_op_execute(voice, (synth_op_id_t)in->dest_op, val);
                    lane->pc++;
                    break;
                }

                case AUTO_INSTR_RAMP: {
                    float target = resolve_operand(lane, in->arg0);
                    float dur_sec = resolve_operand(lane, in->arg1);
                    if (dur_sec <= 0.0f) {
                        synth_op_execute(voice, (synth_op_id_t)in->dest_op, target);
                        lane->pc++;
                    } else {
                        lane->active_ramp.active = true;
                        lane->active_ramp.dest_op = in->dest_op;
                        lane->active_ramp.curve_type = in->curve_type;
                        lane->active_ramp.start_val = get_current_dest_val(voice, (synth_op_id_t)in->dest_op);
                        lane->active_ramp.target_val = target;
                        lane->active_ramp.start_sample = current_sample;
                        uint64_t dur_samples = (uint64_t)((double)dur_sec * MAIN_SAMPLE_RATE);
                        lane->active_ramp.end_sample = current_sample + dur_samples;
                        lane->next_sample = lane->active_ramp.end_sample;
                        lane->pc++;
                    }
                    break;
                }

                case AUTO_INSTR_WAIT: {
                    float dur_sec = resolve_operand(lane, in->arg1);
                    uint64_t dur_samples = (uint64_t)((double)dur_sec * MAIN_SAMPLE_RATE);
                    lane->next_sample = current_sample + dur_samples;
                    lane->pc++;
                    break;
                }

                case AUTO_INSTR_TRIGGER: {
                    float vel = resolve_operand(lane, in->arg0);
                    synth_op_trigger(voice, vel);
                    lane->pc++;
                    break;
                }

                case AUTO_INSTR_RELEASE:
                    synth_op_release(voice);
                    lane->pc++;
                    break;

                case AUTO_INSTR_SUSTAIN:
                    lane->sustaining = true;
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
                         atomic_load_float(&lane->instance->params[p]));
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
        for (int op = 0; op < SYNTH_OP_COUNT; op++) {
            if (lane->dest_mask & (1U << op)) {
                const synth_op_desc_t *desc = synth_op_descriptor((synth_op_id_t)op);
                print_fn(user, "%s%s", first ? "" : ", ", desc ? desc->name : "unknown");
                first = 0;
            }
        }
        print_fn(user, "\n");

        if (lane->active_ramp.active) {
            const synth_op_desc_t *rdesc = synth_op_descriptor((synth_op_id_t)lane->active_ramp.dest_op);
            uint64_t now = SAMPLE_COUNT_GET();
            float prog = 0.0f;
            if (lane->active_ramp.end_sample > lane->active_ramp.start_sample) {
                if (now >= lane->active_ramp.end_sample) prog = 100.0f;
                else if (now > lane->active_ramp.start_sample) {
                    prog = 100.0f * (float)(now - lane->active_ramp.start_sample) /
                           (float)(lane->active_ramp.end_sample - lane->active_ramp.start_sample);
                }
            }
            print_fn(user, "#   Active Ramp: %s %.4g -> %.4g (progress: %.1f%%)\n",
                     rdesc ? rdesc->name : "dest",
                     lane->active_ramp.start_val,
                     lane->active_ramp.target_val,
                     prog);
        }

        if (lane->instance && d->param_count > 0) {
            print_fn(user, "#   Live Parameters (%d):\n", d->param_count);
            for (int p = 0; p < d->param_count; p++) {
                print_fn(user, "#     [%d] %-12s = %.4f (default: %.4f)\n",
                         p, d->params[p].name,
                         atomic_load_float(&lane->instance->params[p]),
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
