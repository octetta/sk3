#define AUTO_MAX_VOICES 64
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
    return -1;
}

static float sk3_auto_get_dest(int voice, uint8_t dest, void *user) {
    (void)user;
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

static void sk3_auto_apply_dest(int voice, uint8_t dest, float val, void *user) {
    (void)user;
    synth_op_execute(voice, (synth_op_id_t)dest, val);
}

static void sk3_auto_trigger(int voice, float vel, void *user) {
    (void)user;
    synth_op_trigger(voice, vel);
}

static void sk3_auto_release(int voice, void *user) {
    (void)user;
    synth_op_release(voice);
}

static int sk3_auto_legacy_adsr(int voice, uint8_t dest, float s, float *start_val,
                                float *peak_val, float *sustain_val, float *end_val,
                                uint8_t *curve_out) {
    uint8_t curve = AUTO_CURVE_LINEAR;
    if (dest == SYNTH_OP_AMP_BEND) {
        *start_val = -1.0f;
        *peak_val = 0.0f;
        *sustain_val = (s <= 0.001f) ? -1.0f : (s >= 1.0f ? 0.0f : (s - 1.0f));
        *end_val = -1.0f;
        curve = AUTO_CURVE_EXPONENTIAL;
    } else if (dest == SYNTH_OP_PITCH_BEND) {
        float depth = (sv.freq_env_depth && sv.freq_env_depth[voice] != 0.0f) ? sv.freq_env_depth[voice] : 1.0f;
        *start_val = 0.0f;
        *peak_val = depth;
        *sustain_val = depth * s;
        *end_val = 0.0f;
        curve = AUTO_CURVE_EXPONENTIAL;
    } else if (dest == SYNTH_OP_FILTER_FREQ) {
        float base_cutoff = (sv.filter_freq && sv.filter_freq[voice] > 0.0f) ? sv.filter_freq[voice] : 400.0f;
        float depth = (sv.filter_env_depth && sv.filter_env_depth[voice] != 0.0f) ? sv.filter_env_depth[voice] : 3600.0f;
        *start_val = base_cutoff;
        *peak_val = fminf(20000.0f, base_cutoff + depth);
        *sustain_val = fminf(20000.0f, base_cutoff + depth * s);
        *end_val = base_cutoff;
        curve = AUTO_CURVE_EXPONENTIAL;
        if (sv.filter_mode && sv.filter_mode[voice] == 0) sv.filter_mode[voice] = 1;
    } else if (dest == SYNTH_OP_PWM) {
        *start_val = 0.5f; *peak_val = 0.85f; *sustain_val = 0.5f + (0.35f * s); *end_val = 0.5f;
    } else if (dest == SYNTH_OP_CZ_DISTORTION) {
        *start_val = 0.0f; *peak_val = 0.8f; *sustain_val = 0.8f * s; *end_val = 0.0f;
    } else if (dest == SYNTH_OP_DELAY_SEND) {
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
    (void)user;
    return (float)MAIN_SAMPLE_RATE;
}

static uint64_t sk3_auto_sample_count(void *user) {
    (void)user;
    return SAMPLE_COUNT_GET();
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
