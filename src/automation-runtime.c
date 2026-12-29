#define SK_AUTO_IMPLEMENTATION
#include "automation-runtime.h"
#include "synth.h"
#include "synth-state.h"

#include <strings.h>

static bool sk3_auto_dest_valid(uint8_t dest) {
    return synth_op_id_valid(dest);
}

static uint32_t sk3_auto_dest_mask(uint8_t dest) {
    const synth_op_desc_t *desc = synth_op_descriptor((synth_op_id_t)dest);
    return desc ? desc->dest_mask : 0u;
}

static const char *sk3_auto_dest_name(uint8_t dest) {
    const synth_op_desc_t *desc = synth_op_descriptor((synth_op_id_t)dest);
    return desc ? desc->name : NULL;
}

static int sk3_auto_parse_dest(const char *tok, uint8_t *out_dest) {
    if (!tok || !out_dest) return -1;
    if (strcasecmp(tok, "pitch") == 0 || strcasecmp(tok, "freq") == 0) {
        *out_dest = SYNTH_OP_PITCH; return 0;
    }
    if (strcasecmp(tok, "amp") == 0 || strcasecmp(tok, "gain") == 0 || strcasecmp(tok, "vol") == 0) {
        *out_dest = SYNTH_OP_AMP; return 0;
    }
    if (strcasecmp(tok, "filter") == 0 || strcasecmp(tok, "cutoff") == 0 ||
        strcasecmp(tok, "fc") == 0 || strcasecmp(tok, "filter_freq") == 0) {
        *out_dest = SYNTH_OP_FILTER_FREQ; return 0;
    }
    if (strcasecmp(tok, "res") == 0 || strcasecmp(tok, "resonance") == 0 ||
        strcasecmp(tok, "q") == 0 || strcasecmp(tok, "filter_res") == 0) {
        *out_dest = SYNTH_OP_FILTER_RES; return 0;
    }
    if (strcasecmp(tok, "pan") == 0) {
        *out_dest = SYNTH_OP_PAN; return 0;
    }
    if (strcasecmp(tok, "pwm") == 0 || strcasecmp(tok, "pulse_width") == 0) {
        *out_dest = SYNTH_OP_PWM; return 0;
    }
    if (strcasecmp(tok, "cz") == 0 || strcasecmp(tok, "distortion") == 0 ||
        strcasecmp(tok, "c1") == 0 || strcasecmp(tok, "cz_distortion") == 0) {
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
    if (strcasecmp(tok, "grain/size") == 0 || strcasecmp(tok, "grain_size") == 0 || strcasecmp(tok, "gms") == 0) {
        *out_dest = SYNTH_OP_GRAIN_SIZE; return 0;
    }
    if (strcasecmp(tok, "grain/pitch") == 0 || strcasecmp(tok, "grain_pitch") == 0 || strcasecmp(tok, "gp") == 0) {
        *out_dest = SYNTH_OP_GRAIN_PITCH; return 0;
    }
    if (strcasecmp(tok, "grain/tempo") == 0 || strcasecmp(tok, "grain_tempo") == 0 || strcasecmp(tok, "gt") == 0) {
        *out_dest = SYNTH_OP_GRAIN_TEMPO; return 0;
    }
    if (strcasecmp(tok, "grain/jitter") == 0 || strcasecmp(tok, "grain_jitter") == 0 || strcasecmp(tok, "gjms") == 0) {
        *out_dest = SYNTH_OP_GRAIN_JITTER; return 0;
    }
    return -1;
}

static float sk3_auto_get_dest(int voice, uint8_t dest, void *user) {
    const skred_engine_t *eng = user ? (const skred_engine_t *)user : &skred_global_engine;
    switch (dest) {
        case SYNTH_OP_PITCH:         return SK_ENG_SV_C(eng).freq ? SK_ENG_SV_C(eng).freq[voice] : 440.0f;
        case SYNTH_OP_AMP:           return SK_ENG_SV_C(eng).user_amp ? SK_ENG_SV_C(eng).user_amp[voice] : 0.0f;
        case SYNTH_OP_FILTER_FREQ:   return SK_ENG_SV_C(eng).filter_freq ? SK_ENG_SV_C(eng).filter_freq[voice] : 8000.0f;
        case SYNTH_OP_FILTER_RES:    return SK_ENG_SV_C(eng).filter_res ? SK_ENG_SV_C(eng).filter_res[voice] : 0.707f;
        case SYNTH_OP_PAN:           return SK_ENG_SV_C(eng).pan ? SK_ENG_SV_C(eng).pan[voice] : 0.0f;
        case SYNTH_OP_PWM:           return SK_ENG_SV_C(eng).pulse_width ? SK_ENG_SV_C(eng).pulse_width[voice] : 0.5f;
        case SYNTH_OP_CZ_DISTORTION: return SK_ENG_SV_C(eng).cz_distortion ? SK_ENG_SV_C(eng).cz_distortion[voice] : 0.0f;
        case SYNTH_OP_PITCH_BEND:    return SK_ENG_SV_C(eng).freq_bend ? SK_ENG_SV_C(eng).freq_bend[voice] : 0.0f;
        case SYNTH_OP_AMP_BEND:      return SK_ENG_SV_C(eng).amp_bend ? SK_ENG_SV_C(eng).amp_bend[voice] : 0.0f;
        case SYNTH_OP_DELAY_SEND:    return SK_ENG_SV_C(eng).delay_send ? SK_ENG_SV_C(eng).delay_send[voice] : 0.0f;
        case SYNTH_OP_GRAIN_SIZE:    return SK_ENG_SV_C(eng).grain_size_ms ? SK_ENG_SV_C(eng).grain_size_ms[voice] : 25.0f;
        case SYNTH_OP_GRAIN_PITCH:   return SK_ENG_SV_C(eng).grain_pitch ? SK_ENG_SV_C(eng).grain_pitch[voice] : 1.0f;
        case SYNTH_OP_GRAIN_TEMPO:   return SK_ENG_SV_C(eng).grain_tempo ? SK_ENG_SV_C(eng).grain_tempo[voice] : 1.0f;
        case SYNTH_OP_GRAIN_JITTER:  return SK_ENG_SV_C(eng).grain_jitter_ms ? SK_ENG_SV_C(eng).grain_jitter_ms[voice] : 0.0f;
        case SYNTH_OP_AMP_ENV:       return SK_ENG_SV_C(eng).amp_env_val ? SK_ENG_SV_C(eng).amp_env_val[voice] : 0.0f;
        case SYNTH_OP_FILTER_ENV:    return SK_ENG_SV_C(eng).filter_env_val ? SK_ENG_SV_C(eng).filter_env_val[voice] : 0.0f;
        case SYNTH_OP_FREQ_ENV:      return SK_ENG_SV_C(eng).freq_env_val ? SK_ENG_SV_C(eng).freq_env_val[voice] : 0.0f;
        case SYNTH_OP_CZ_ENV:        return SK_ENG_SV_C(eng).cz_env_val ? SK_ENG_SV_C(eng).cz_env_val[voice] : 0.0f;
        case SYNTH_OP_PWM_ENV:       return SK_ENG_SV_C(eng).pwm_env_val ? SK_ENG_SV_C(eng).pwm_env_val[voice] : 0.0f;
        case SYNTH_OP_AMP_LFO:       return SK_ENG_SV_C(eng).amp_lfo_val ? SK_ENG_SV_C(eng).amp_lfo_val[voice] : 0.0f;
        case SYNTH_OP_FILTER_LFO:    return SK_ENG_SV_C(eng).filter_lfo_val ? SK_ENG_SV_C(eng).filter_lfo_val[voice] : 0.0f;
        case SYNTH_OP_FREQ_LFO:      return SK_ENG_SV_C(eng).freq_lfo_val ? SK_ENG_SV_C(eng).freq_lfo_val[voice] : 0.0f;
        case SYNTH_OP_CZ_LFO:        return SK_ENG_SV_C(eng).cz_lfo_val ? SK_ENG_SV_C(eng).cz_lfo_val[voice] : 0.0f;
        case SYNTH_OP_PWM_LFO:       return SK_ENG_SV_C(eng).pwm_lfo_val ? SK_ENG_SV_C(eng).pwm_lfo_val[voice] : 0.0f;
        default:                     return 0.0f;
    }
}

static void sk3_auto_apply_dest(int voice, uint8_t dest, float val, void *user) {
    skred_engine_t *eng = user ? (skred_engine_t *)user : &skred_global_engine;
    if (dest >= SYNTH_OP_AMP_ENV && dest <= SYNTH_OP_PWM_ENV) {
        if (voice < 0 || voice >= SK_ENG_CFG_C(eng).voice_max || !isfinite(val)) return;
        float clamped = val < 0.0f ? 0.0f : (val > 1.0f ? 1.0f : val);
        switch (dest) {
            case SYNTH_OP_AMP_ENV:    if (SK_ENG_SV(eng).amp_env_val) SK_ENG_SV(eng).amp_env_val[voice] = clamped; return;
            case SYNTH_OP_FILTER_ENV: if (SK_ENG_SV(eng).filter_env_val) SK_ENG_SV(eng).filter_env_val[voice] = clamped; return;
            case SYNTH_OP_FREQ_ENV:   if (SK_ENG_SV(eng).freq_env_val) SK_ENG_SV(eng).freq_env_val[voice] = clamped; return;
            case SYNTH_OP_CZ_ENV:     if (SK_ENG_SV(eng).cz_env_val) SK_ENG_SV(eng).cz_env_val[voice] = clamped; return;
            case SYNTH_OP_PWM_ENV:    if (SK_ENG_SV(eng).pwm_env_val) SK_ENG_SV(eng).pwm_env_val[voice] = clamped; return;
            default: break;
        }
    }
    if (dest >= SYNTH_OP_AMP_LFO && dest <= SYNTH_OP_PWM_LFO) {
        if (voice < 0 || voice >= SK_ENG_CFG_C(eng).voice_max || !isfinite(val)) return;
        switch (dest) {
            case SYNTH_OP_AMP_LFO:    if (SK_ENG_SV(eng).amp_lfo_val) SK_ENG_SV(eng).amp_lfo_val[voice] = fmaxf(-1.0f, fminf(1.0f, val)); return;
            case SYNTH_OP_FILTER_LFO: if (SK_ENG_SV(eng).filter_lfo_val) SK_ENG_SV(eng).filter_lfo_val[voice] = fmaxf(-22050.0f, fminf(22050.0f, val)); return;
            case SYNTH_OP_FREQ_LFO:   if (SK_ENG_SV(eng).freq_lfo_val) SK_ENG_SV(eng).freq_lfo_val[voice] = fmaxf(-24.0f, fminf(24.0f, val)); return;
            case SYNTH_OP_CZ_LFO:     if (SK_ENG_SV(eng).cz_lfo_val) SK_ENG_SV(eng).cz_lfo_val[voice] = fmaxf(-1.0f, fminf(1.0f, val)); return;
            case SYNTH_OP_PWM_LFO:    if (SK_ENG_SV(eng).pwm_lfo_val) SK_ENG_SV(eng).pwm_lfo_val[voice] = fmaxf(-1.0f, fminf(1.0f, val)); return;
            default: break;
        }
    }
    synth_op_execute_ctx(eng, voice, (synth_op_id_t)dest, val);
}

static inline skred_engine_t *sk3_auto_eng(void) {
    void *u = sk_auto__host_user();
    return u ? (skred_engine_t *)u : &skred_global_engine;
}

static void sk3_auto_trigger(int voice, float vel, void *user) {
    skred_engine_t *eng = user ? (skred_engine_t *)user : sk3_auto_eng();
    synth_op_execute_ctx(eng, voice, SYNTH_OP_TRIGGER, vel);
}

static void sk3_auto_release(int voice, void *user) {
    skred_engine_t *eng = user ? (skred_engine_t *)user : sk3_auto_eng();
    synth_op_execute_ctx(eng, voice, SYNTH_OP_RELEASE, 0.0f);
}

static int sk3_auto_legacy_adsr(int voice, uint8_t dest, float s, float *start_val,
                                float *peak_val, float *sustain_val, float *end_val,
                                uint8_t *curve_out) {
    skred_engine_t *eng = sk3_auto_eng();
    uint8_t curve = AUTO_CURVE_LINEAR;
    if (dest == SYNTH_OP_AMP_BEND) {
        *start_val = -1.0f;
        *peak_val = 0.0f;
        *sustain_val = (s <= 0.001f) ? -1.0f : (s >= 1.0f ? 0.0f : (s - 1.0f));
        *end_val = -1.0f;
        curve = AUTO_CURVE_EXPONENTIAL;
    } else if (dest == SYNTH_OP_PITCH_BEND) {
        float depth = (SK_ENG_SV(eng).freq_env_depth && SK_ENG_SV(eng).freq_env_depth[voice] != 0.0f) ? SK_ENG_SV(eng).freq_env_depth[voice] : 1.0f;
        *start_val = 0.0f;
        *peak_val = depth;
        *sustain_val = depth * s;
        *end_val = 0.0f;
        curve = AUTO_CURVE_EXPONENTIAL;
    } else if (dest == SYNTH_OP_FILTER_FREQ) {
        float base_cutoff = (SK_ENG_SV(eng).filter_freq && SK_ENG_SV(eng).filter_freq[voice] > 0.0f) ? SK_ENG_SV(eng).filter_freq[voice] : 400.0f;
        float depth = (SK_ENG_SV(eng).filter_env_depth && SK_ENG_SV(eng).filter_env_depth[voice] != 0.0f) ? SK_ENG_SV(eng).filter_env_depth[voice] : 3600.0f;
        *start_val = base_cutoff;
        *peak_val = fminf(20000.0f, base_cutoff + depth);
        *sustain_val = fminf(20000.0f, base_cutoff + depth * s);
        *end_val = base_cutoff;
        curve = AUTO_CURVE_EXPONENTIAL;
        if (SK_ENG_SV(eng).filter_mode && SK_ENG_SV(eng).filter_mode[voice] == 0) SK_ENG_SV(eng).filter_mode[voice] = 1;
    } else if (dest == SYNTH_OP_PWM) {
        *start_val = 0.5f; *peak_val = 0.85f; *sustain_val = 0.5f + (0.35f * s); *end_val = 0.5f;
    } else if (dest == SYNTH_OP_CZ_DISTORTION) {
        *start_val = 0.0f; *peak_val = 0.8f; *sustain_val = 0.8f * s; *end_val = 0.0f;
    } else if (dest == SYNTH_OP_DELAY_SEND) {
        *start_val = 0.0f; *peak_val = 1.0f; *sustain_val = s; *end_val = 0.0f;
    } else if (dest >= SYNTH_OP_AMP_ENV && dest <= SYNTH_OP_PWM_ENV) {
        *start_val = 0.0f; *peak_val = 1.0f; *sustain_val = s; *end_val = 0.0f;
    } else {
        return AUTO_ERR_INVALID_DEST;
    }
    if (curve_out) *curve_out = curve;
    return AUTO_OK;
}

static float sk3_auto_lfo_center(uint8_t dest) {
    if (dest == SYNTH_OP_FILTER_FREQ) return 2500.0f;
    if (dest == SYNTH_OP_PWM) return 0.5f;
    return 0.0f;
}

static float sk3_auto_sample_rate(void *user) {
    const skred_engine_t *eng = user ? (const skred_engine_t *)user : &skred_global_engine;
    return eng->sample_rate > 0 ? (float)eng->sample_rate : (float)MAIN_SAMPLE_RATE;
}

static uint64_t sk3_auto_sample_count(void *user) {
    const skred_engine_t *eng = user ? (const skred_engine_t *)user : &skred_global_engine;
    return eng->sample_count;
}

#if defined(__GNUC__) || defined(__clang__)
__attribute__((constructor))
#endif
static void sk3_auto_register_host(void) {
    sk_auto_host_t h = {
        .dest_valid          = sk3_auto_dest_valid,
        .dest_mask           = sk3_auto_dest_mask,
        .dest_name           = sk3_auto_dest_name,
        .parse_dest          = sk3_auto_parse_dest,
        .get_dest            = sk3_auto_get_dest,
        .apply_dest          = sk3_auto_apply_dest,
        .trigger_voice       = sk3_auto_trigger,
        .release_voice       = sk3_auto_release,
        .legacy_adsr_range   = sk3_auto_legacy_adsr,
        .default_lfo_center  = sk3_auto_lfo_center,
        .trigger_dest_op     = SYNTH_OP_TRIGGER,
        .release_dest_op     = SYNTH_OP_RELEASE,
        .amp_dest_op         = SYNTH_OP_AMP,
        .filter_freq_dest_op = SYNTH_OP_FILTER_FREQ,
        .sample_rate         = 44100.0f,
        .get_sample_rate     = sk3_auto_sample_rate,
        .get_sample_count    = sk3_auto_sample_count,
        .user                = NULL
    };
    auto_set_host(&h);
}

_Static_assert(AUTO_MAX_VOICES == VOICE_MAX, "AUTO_MAX_VOICES must match VOICE_MAX");
_Static_assert(AUTO_LANES_PER_VOICE >= 5, "AUTO_LANES_PER_VOICE must cover 5 built-in envelopes");

static inline bool sk3_env_voice_valid(int voice) {
    const skred_engine_t *eng = sk3_auto_eng();
    int max = (eng->config.voice_max > 0 && eng->config.voice_max < AUTO_MAX_VOICES)
                  ? eng->config.voice_max : AUTO_MAX_VOICES;
    return voice >= 0 && voice < max;
}

typedef struct sk_auto_env_state_s {
    auto_def_t       defs[2][AUTO_MAX_VOICES][AUTO_LANES_PER_VOICE];
    uint8_t          def_slot[AUTO_MAX_VOICES][AUTO_LANES_PER_VOICE];
    auto_instance_t *insts[AUTO_MAX_VOICES][AUTO_LANES_PER_VOICE];
    float            adsr_cache[AUTO_MAX_VOICES][AUTO_LANES_PER_VOICE][4];
    uint8_t          adsr_valid[AUTO_MAX_VOICES][AUTO_LANES_PER_VOICE];
} sk_auto_env_state_t;

static sk_auto_env_state_t s_sk3_env_fallback;

static inline sk_auto_env_state_t *sk3_env_state(void) {
    skred_engine_t *eng = sk3_auto_eng();
    return (eng && eng->auto_env) ? (sk_auto_env_state_t *)eng->auto_env : &s_sk3_env_fallback;
}

void sk3_auto_env_init_ctx(skred_engine_t *eng) {
    if (!eng) return;
    if (!eng->auto_env) {
        eng->auto_env = calloc(1, sizeof(sk_auto_env_state_t));
    } else {
        sk_auto_env_state_t *st = (sk_auto_env_state_t *)eng->auto_env;
        for (int v = 0; v < AUTO_MAX_VOICES; v++) {
            for (int l = 0; l < AUTO_LANES_PER_VOICE; l++) {
                if (st->insts[v][l]) {
                    auto_instance_destroy(st->insts[v][l]);
                    st->insts[v][l] = NULL;
                }
            }
        }
        memset(st, 0, sizeof(*st));
    }
}

void sk3_auto_env_free_ctx(skred_engine_t *eng) {
    if (!eng || !eng->auto_env) return;
    sk_auto_env_state_t *st = (sk_auto_env_state_t *)eng->auto_env;
    for (int v = 0; v < AUTO_MAX_VOICES; v++) {
        for (int l = 0; l < AUTO_LANES_PER_VOICE; l++) {
            if (st->insts[v][l]) {
                auto_instance_destroy(st->insts[v][l]);
                st->insts[v][l] = NULL;
            }
        }
    }
    free(st);
    eng->auto_env = NULL;
}

static inline auto_def_t *sk3_env_next_def(int voice, int lane_idx, uint8_t *out_slot) {
    sk_auto_env_state_t *st = sk3_env_state();
    uint8_t next = (uint8_t)(st->def_slot[voice][lane_idx] ^ 1U);
    if (out_slot) *out_slot = next;
    return &st->defs[next][voice][lane_idx];
}

static int sk3_env_attach_def(int voice, int lane_idx, auto_def_t *def, uint8_t slot) {
    sk_auto_env_state_t *st = sk3_env_state();
    if (!def->is_sealed && auto_def_seal(def) != AUTO_OK) return AUTO_ERR_MALFORMED;
    auto_lane_detach(voice, lane_idx);
    if (st->insts[voice][lane_idx]) {
        auto_instance_destroy(st->insts[voice][lane_idx]);
        st->insts[voice][lane_idx] = NULL;
    }
    auto_instance_t *inst = auto_instance_create(def);
    if (!inst) return AUTO_ERR_CAPACITY;
    st->def_slot[voice][lane_idx] = slot;
    st->insts[voice][lane_idx] = inst;
    return auto_lane_attach(voice, lane_idx, inst);
}

void sk3_env_reset_voice(int voice) {
    if (!sk3_env_voice_valid(voice)) return;
    sk_auto_env_state_t *st = sk3_env_state();
    for (int l = 0; l < AUTO_LANES_PER_VOICE; l++) {
        auto_lane_detach(voice, l);
        if (st->insts[voice][l]) {
            auto_instance_destroy(st->insts[voice][l]);
            st->insts[voice][l] = NULL;
        }
        st->adsr_valid[voice][l] = 0;
    }
}

void sk3_env_reset_voice_ctx(skred_engine_t *eng, int voice) {
    if (!eng) { sk3_env_reset_voice(voice); return; }
    sk_auto_rt_t *prev = eng->auto_rt ? sk_auto_rt_bind(eng->auto_rt) : NULL;
    sk3_env_reset_voice(voice);
    if (eng->auto_rt) sk_auto_rt_bind(prev);
}

int sk3_env_copy_lane(int dst_voice, int src_voice, int lane_idx) {
    if (!sk3_env_voice_valid(dst_voice) ||
        !sk3_env_voice_valid(src_voice) ||
        lane_idx < 0 || lane_idx >= AUTO_LANES_PER_VOICE) {
        return AUTO_ERR_MALFORMED;
    }
    const auto_lane_t *src_lane = auto_lane_get(src_voice, lane_idx);
    const auto_def_t *src_def = NULL;
    bool src_one_shot = false;
    if (src_lane && src_lane->state != AUTO_LANE_STATE_FREE && src_lane->def) {
        src_def = src_lane->def;
        src_one_shot = src_lane->one_shot;
    } else if (auto_lane_is_attached(src_voice, lane_idx)) {
        src_def = auto_lane_pending_def(src_voice, lane_idx);
        src_one_shot = auto_lane_pending_one_shot(src_voice, lane_idx);
    }
    if (!src_def) {
        sk_auto_env_state_t *st = sk3_env_state();
        if (st->insts[dst_voice][lane_idx]) {
            auto_instance_destroy(st->insts[dst_voice][lane_idx]);
            st->insts[dst_voice][lane_idx] = NULL;
        }
        st->adsr_valid[dst_voice][lane_idx] = 0;
        return auto_lane_detach(dst_voice, lane_idx);
    }
    uint8_t next_slot = 0;
    auto_def_t *dst_def = sk3_env_next_def(dst_voice, lane_idx, &next_slot);
    *dst_def = *src_def;
    if (src_def->def_id >= 0x8100) {
        dst_def->def_id = (uint16_t)(0x8100 | (dst_voice << 3) | lane_idx);
    }
    int rc = sk3_env_attach_def(dst_voice, lane_idx, dst_def, next_slot);
    if (rc == AUTO_OK) {
        sk_auto_env_state_t *st = sk3_env_state();
        auto_lane_set_one_shot(dst_voice, lane_idx, src_one_shot);
        if (lane_idx == 0 && SK_ENG_SV(sk3_auto_eng()).amp_env_val) SK_ENG_SV(sk3_auto_eng()).amp_env_val[dst_voice] = 0.0f;
        st->adsr_valid[dst_voice][lane_idx] = st->adsr_valid[src_voice][lane_idx];
        if (st->adsr_valid[src_voice][lane_idx]) {
            memcpy(st->adsr_cache[dst_voice][lane_idx],
                   st->adsr_cache[src_voice][lane_idx],
                   sizeof(st->adsr_cache[dst_voice][lane_idx]));
        }
    }
    return rc;
}

int sk3_env_copy_lane_ctx(skred_engine_t *eng, int dst_voice, int src_voice, int lane_idx) {
    if (!eng) return sk3_env_copy_lane(dst_voice, src_voice, lane_idx);
    sk_auto_rt_t *prev = eng->auto_rt ? sk_auto_rt_bind(eng->auto_rt) : NULL;
    int rc = sk3_env_copy_lane(dst_voice, src_voice, lane_idx);
    if (eng->auto_rt) sk_auto_rt_bind(prev);
    return rc;
}

int sk3_env_adsr_set(int voice, int lane_idx, uint8_t dest,
                     float a, float d, float s, float r, int one_shot) {
    if (!sk3_env_voice_valid(voice) || lane_idx < 0 || lane_idx >= AUTO_LANES_PER_VOICE) {
        return AUTO_ERR_MALFORMED;
    }
    sk_auto_env_state_t *st = sk3_env_state();
    if (a <= 0.0f && d <= 0.0f && s >= 0.999f && r <= 0.0f) {
        if (st->insts[voice][lane_idx]) {
            auto_instance_destroy(st->insts[voice][lane_idx]);
            st->insts[voice][lane_idx] = NULL;
        }
        if (dest == SYNTH_OP_AMP_ENV && SK_ENG_SV(sk3_auto_eng()).amp_env_val) {
            SK_ENG_SV(sk3_auto_eng()).amp_env_val[voice] = 1.0f;
        }
        st->adsr_valid[voice][lane_idx] = 0;
        return auto_lane_detach(voice, lane_idx);
    }

    if (dest == SYNTH_OP_AMP_ENV && SK_ENG_SV(sk3_auto_eng()).amp_env_val) {
        const auto_lane_t *cur = auto_lane_get(voice, lane_idx);
        if (!cur || cur->state != AUTO_LANE_STATE_RUNNING) {
            SK_ENG_SV(sk3_auto_eng()).amp_env_val[voice] = 0.0f;
        }
    }
    uint8_t next_slot = 0;
    auto_def_t *def = sk3_env_next_def(voice, lane_idx, &next_slot);
    uint16_t def_id = (uint16_t)(0x8100 | (voice << 3) | lane_idx);
    auto_def_init(def, def_id, "sk3_adsr");
    if (a > 0.0f) {
        auto_def_add_ramp(def, dest, AUTO_CURVE_LINEAR,
                          auto_operand_const(a), auto_operand_const(1.0f));
    } else {
        auto_def_add_set(def, dest, auto_operand_const(1.0f));
    }
    if (d > 0.0f) {
        auto_def_add_ramp(def, dest, AUTO_CURVE_RC,
                          auto_operand_const(d), auto_operand_const(s));
    } else {
        auto_def_add_set(def, dest, auto_operand_const(s));
    }
    if (!one_shot && s > 0.0f) {
        auto_def_add_sustain(def);
    }
    if (r > 0.0f) {
        auto_def_add_ramp(def, dest, AUTO_CURVE_RC,
                          auto_operand_const(r), auto_operand_const(0.0f));
    } else {
        auto_def_add_set(def, dest, auto_operand_const(0.0f));
    }
    auto_def_add_end(def);
    int rc = sk3_env_attach_def(voice, lane_idx, def, next_slot);
    if (rc == AUTO_OK) {
        auto_lane_set_one_shot(voice, lane_idx, one_shot != 0);
        st->adsr_cache[voice][lane_idx][0] = a;
        st->adsr_cache[voice][lane_idx][1] = d;
        st->adsr_cache[voice][lane_idx][2] = s;
        st->adsr_cache[voice][lane_idx][3] = r;
        st->adsr_valid[voice][lane_idx] = 1;
    }
    return rc;
}

int sk3_env_adsr_get(int voice, int lane_idx, float *a, float *d, float *s, float *r) {
    if (!sk3_env_voice_valid(voice) || lane_idx < 0 || lane_idx >= AUTO_LANES_PER_VOICE) {
        return 0;
    }
    sk_auto_env_state_t *st = sk3_env_state();
    if (!st->adsr_valid[voice][lane_idx]) {
        return 0;
    }
    if (a) *a = st->adsr_cache[voice][lane_idx][0];
    if (d) *d = st->adsr_cache[voice][lane_idx][1];
    if (s) *s = st->adsr_cache[voice][lane_idx][2];
    if (r) *r = st->adsr_cache[voice][lane_idx][3];
    return 1;
}

int sk3_env_multistage_set(int voice, int lane_idx, uint8_t dest,
                           const double *args, int count) {
    if (!sk3_env_voice_valid(voice) || lane_idx < 0 || lane_idx >= AUTO_LANES_PER_VOICE || !args) {
        return AUTO_ERR_MALFORMED;
    }
    int pairs = count / 2;
    if (pairs > 16) pairs = 16;

    if (dest == SYNTH_OP_AMP_ENV && SK_ENG_SV(sk3_auto_eng()).amp_env_val) {
        const auto_lane_t *cur = auto_lane_get(voice, lane_idx);
        if (!cur || cur->state != AUTO_LANE_STATE_RUNNING) {
            SK_ENG_SV(sk3_auto_eng()).amp_env_val[voice] = 0.0f;
        }
    }
    uint8_t next_slot = 0;
    auto_def_t *def = sk3_env_next_def(voice, lane_idx, &next_slot);
    uint16_t def_id = (uint16_t)(0x8100 | (voice << 3) | lane_idx);
    auto_def_init(def, def_id, "sk3_multistage");

    for (int i = 0; i < pairs; i++) {
        float time_sec = (float)args[i * 2];
        float level = (float)args[i * 2 + 1];
        int is_sustain = 0;
        if (time_sec < 0.0f) {
            is_sustain = 1;
            time_sec = -time_sec;
            if (time_sec < 0.0001f) time_sec = 0.0001f;
        }
        if (time_sec > 0.0f) {
            auto_def_add_ramp(def, dest, AUTO_CURVE_LINEAR,
                              auto_operand_const(time_sec), auto_operand_const(level));
        } else {
            auto_def_add_set(def, dest, auto_operand_const(level));
        }
        if (is_sustain) {
            auto_def_add_sustain(def);
        }
    }
    auto_def_add_end(def);
    return sk3_env_attach_def(voice, lane_idx, def, next_slot);
}

static uint8_t sk3_target_env_dest(int target) {
    switch (target) {
        case SK3_MOD_TARGET_AMP:        return SYNTH_OP_AMP_ENV;
        case SK3_MOD_TARGET_FILTER:     return SYNTH_OP_FILTER_ENV;
        case SK3_MOD_TARGET_PITCH:      return SYNTH_OP_FREQ_ENV;
        case SK3_MOD_TARGET_CZ:         return SYNTH_OP_CZ_ENV;
        case SK3_MOD_TARGET_PWM:        return SYNTH_OP_PWM_ENV;
        case SK3_MOD_TARGET_PAN:        return SYNTH_OP_PAN;
        case SK3_MOD_TARGET_RES:        return SYNTH_OP_FILTER_RES;
        case SK3_MOD_TARGET_NOISE:      return SYNTH_OP_NOISE_MIX;
        case SK3_MOD_TARGET_DELAY_SEND: return SYNTH_OP_DELAY_SEND;
        default:                        return 255;
    }
}

static uint8_t sk3_target_lfo_dest(int target) {
    switch (target) {
        case SK3_MOD_TARGET_AMP:        return SYNTH_OP_AMP_LFO;
        case SK3_MOD_TARGET_FILTER:     return SYNTH_OP_FILTER_LFO;
        case SK3_MOD_TARGET_PITCH:      return SYNTH_OP_FREQ_LFO;
        case SK3_MOD_TARGET_CZ:         return SYNTH_OP_CZ_LFO;
        case SK3_MOD_TARGET_PWM:        return SYNTH_OP_PWM_LFO;
        case SK3_MOD_TARGET_PAN:        return SYNTH_OP_PAN;
        case SK3_MOD_TARGET_RES:        return SYNTH_OP_FILTER_RES;
        case SK3_MOD_TARGET_NOISE:      return SYNTH_OP_NOISE_MIX;
        case SK3_MOD_TARGET_DELAY_SEND: return SYNTH_OP_DELAY_SEND;
        default:                        return 255;
    }
}

static int sk3_find_extra_lane(int voice, uint8_t dest) {
    int free_lane = -1;
    for (int l = 5; l < AUTO_LANES_PER_VOICE; l++) {
        const auto_lane_t *lane = auto_lane_get(voice, l);
        if (lane && lane->state != AUTO_LANE_STATE_FREE && lane->def) {
            if (lane->def->instructions[0].dest_op == dest ||
                (lane->def->instr_count > 1 &&
                 lane->def->instructions[0].opcode == AUTO_INSTR_WAIT &&
                 lane->def->instructions[1].dest_op == dest)) {
                return l;
            }
        } else if (auto_lane_is_attached(voice, l)) {
            const auto_def_t *pdef = auto_lane_pending_def(voice, l);
            if (pdef && (pdef->instructions[0].dest_op == dest ||
                         (pdef->instr_count > 1 &&
                          pdef->instructions[0].opcode == AUTO_INSTR_WAIT &&
                          pdef->instructions[1].dest_op == dest))) {
                return l;
            }
        } else if (free_lane < 0) {
            free_lane = l;
        }
    }
    return free_lane;
}

static void sk3_set_target_env_flag(int voice, int target, int enabled) {
    skred_engine_t *eng = sk3_auto_eng();
    switch (target) {
        case SK3_MOD_TARGET_FILTER:
            if (SK_ENG_SV(eng).use_filter_envelope) SK_ENG_SV(eng).use_filter_envelope[voice] = enabled;
            break;
        case SK3_MOD_TARGET_PITCH:
            if (SK_ENG_SV(eng).use_freq_envelope) SK_ENG_SV(eng).use_freq_envelope[voice] = enabled;
            break;
        case SK3_MOD_TARGET_CZ:
            if (SK_ENG_SV(eng).use_cz_envelope) SK_ENG_SV(eng).use_cz_envelope[voice] = enabled;
            break;
        case SK3_MOD_TARGET_PWM:
            if (SK_ENG_SV(eng).use_pwm_envelope) SK_ENG_SV(eng).use_pwm_envelope[voice] = enabled;
            break;
        default:
            break;
    }
}

int sk3_env_target_set(int voice, int target,
                       float a, float d, float s, float r, int one_shot) {
    if (!sk3_env_voice_valid(voice)) return AUTO_ERR_MALFORMED;
    uint8_t dest = sk3_target_env_dest(target);
    if (dest == 255) return AUTO_ERR_INVALID_DEST;
    int lane_idx = (target >= 0 && target <= 4) ? target : sk3_find_extra_lane(voice, dest);
    if (lane_idx < 0) return AUTO_ERR_OVERFLOW;
    int rc = sk3_env_adsr_set(voice, lane_idx, dest, a, d, s, r, one_shot);
    if (rc == AUTO_OK) {
        int enabled = !(a <= 0.0f && d <= 0.0f && s >= 0.999f && r <= 0.0f);
        sk3_set_target_env_flag(voice, target, enabled);
    }
    return rc;
}

int sk3_menv_target_set(int voice, int target, const double *args, int count) {
    if (!sk3_env_voice_valid(voice) || !args || count <= 0) return AUTO_ERR_MALFORMED;
    uint8_t dest = sk3_target_env_dest(target);
    if (dest == 255) return AUTO_ERR_INVALID_DEST;
    int lane_idx = (target >= 0 && target <= 4) ? target : sk3_find_extra_lane(voice, dest);
    if (lane_idx < 0) return AUTO_ERR_OVERFLOW;
    int rc = sk3_env_multistage_set(voice, lane_idx, dest, args, count);
    if (rc == AUTO_OK) {
        sk3_set_target_env_flag(voice, target, 1);
    }
    return rc;
}

int sk3_lfo_target_set(int voice, int target,
                       float rate_hz, float depth, int shape, float delay_sec) {
    if (!sk3_env_voice_valid(voice)) return AUTO_ERR_MALFORMED;
    uint8_t dest = sk3_target_lfo_dest(target);
    if (dest == 255) return AUTO_ERR_INVALID_DEST;

    int lane_idx = sk3_find_extra_lane(voice, dest);
    if (rate_hz <= 0.0f || depth == 0.0f) {
        if (dest >= SYNTH_OP_AMP_LFO && dest <= SYNTH_OP_PWM_LFO) {
            sk3_auto_apply_dest(voice, dest, 0.0f, NULL);
        }
        if (lane_idx >= 0) {
            sk_auto_env_state_t *st = sk3_env_state();
            if (st->insts[voice][lane_idx]) {
                auto_instance_destroy(st->insts[voice][lane_idx]);
                st->insts[voice][lane_idx] = NULL;
            }
            return auto_lane_detach(voice, lane_idx);
        }
        return AUTO_OK;
    }

    if (lane_idx < 0) return AUTO_ERR_OVERFLOW;
    if (rate_hz < 0.01f) rate_hz = 0.01f;
    if (rate_hz > 100.0f) rate_hz = 100.0f;
    if (shape < 0 || shape > 4) shape = 0; /* 0=SIN default, aligned with WAVE_TABLE_* */
    if (delay_sec < 0.0f) delay_sec = 0.0f;

    float center = 0.0f;
    if (dest >= SYNTH_OP_AMP_LFO && dest <= SYNTH_OP_PWM_LFO) {
        center = 0.0f;
    } else if (dest == SYNTH_OP_PAN) {
        center = 0.0f;
    } else {
        center = sk3_auto_get_dest(voice, dest, NULL);
    }

    uint8_t next_slot = 0;
    auto_def_t *def = sk3_env_next_def(voice, lane_idx, &next_slot);
    uint16_t def_id = (uint16_t)(0x8100 | (voice << 3) | lane_idx);
    auto_def_init(def, def_id, "sk3_lfo");

    uint8_t loop_target = 0;
    if (delay_sec > 0.0f) {
        auto_def_add_wait(def, auto_operand_const(delay_sec));
        loop_target = 1;
    }

    float T = 1.0f / rate_hz;
    float v_min = center - depth;
    float v_max = center + depth;
    float v_mid = center;

    /* Shapes aligned with WAVE_TABLE_* (0=SIN, 1=SQR, 2=SAW/down, 3=SAW_UP, 4=TRI) */
    switch (shape) {
        case 4: /* TRI */
            auto_def_add_ramp(def, dest, AUTO_CURVE_LINEAR, auto_operand_const(T * 0.25f), auto_operand_const(v_max));
            auto_def_add_ramp(def, dest, AUTO_CURVE_LINEAR, auto_operand_const(T * 0.5f),  auto_operand_const(v_min));
            auto_def_add_ramp(def, dest, AUTO_CURVE_LINEAR, auto_operand_const(T * 0.25f), auto_operand_const(v_mid));
            break;
        case 2: /* SAW (down) */
            auto_def_add_set(def, dest, auto_operand_const(v_max));
            auto_def_add_ramp(def, dest, AUTO_CURVE_LINEAR, auto_operand_const(T), auto_operand_const(v_min));
            break;
        case 3: /* SAW_UP */
            auto_def_add_set(def, dest, auto_operand_const(v_min));
            auto_def_add_ramp(def, dest, AUTO_CURVE_LINEAR, auto_operand_const(T), auto_operand_const(v_max));
            break;
        case 1: /* SQR */
            auto_def_add_set(def, dest, auto_operand_const(v_max));
            auto_def_add_wait(def, auto_operand_const(T * 0.5f));
            auto_def_add_set(def, dest, auto_operand_const(v_min));
            auto_def_add_wait(def, auto_operand_const(T * 0.5f));
            break;
        case 0: /* SIN */
        default:
            auto_def_add_ramp(def, dest, AUTO_CURVE_QUADRATIC, auto_operand_const(T * 0.25f), auto_operand_const(v_max));
            auto_def_add_ramp(def, dest, AUTO_CURVE_QUADRATIC, auto_operand_const(T * 0.5f),  auto_operand_const(v_min));
            auto_def_add_ramp(def, dest, AUTO_CURVE_QUADRATIC, auto_operand_const(T * 0.25f), auto_operand_const(v_mid));
            break;
    }
    auto_def_add_loop(def, loop_target, auto_operand_const(0.0f));

    int rc = sk3_env_attach_def(voice, lane_idx, def, next_slot);
    if (rc == AUTO_OK) {
        auto_lane_start(voice, lane_idx, SAMPLE_COUNT_GET());
    }
    return rc;
}

/* end */
