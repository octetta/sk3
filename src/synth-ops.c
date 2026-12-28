#include "synth-ops.h"
#include "synth.h"
#include "synth-state.h"
#include "automation-runtime.h"
#include <math.h>
#include <string.h>

static const synth_op_desc_t s_op_descriptors[SYNTH_OP_COUNT] = {
    {
        .op_id       = SYNTH_OP_PITCH,
        .name        = "pitch",
        .unit        = "Hz",
        .min_val     = 0.0f,
        .max_val     = 24000.0f,
        .default_val = 440.0f,
        .dest_mask   = SYNTH_DEST_MASK_PITCH
    },
    {
        .op_id       = SYNTH_OP_AMP,
        .name        = "amp",
        .unit        = "dB",
        .min_val     = -90.0f,
        .max_val     = 24.0f,
        .default_val = 0.0f,
        .dest_mask   = SYNTH_DEST_MASK_AMP
    },
    {
        .op_id       = SYNTH_OP_FILTER_FREQ,
        .name        = "filter_freq",
        .unit        = "Hz",
        .min_val     = 10.0f,
        .max_val     = 22050.0f,
        .default_val = 8000.0f,
        .dest_mask   = SYNTH_DEST_MASK_FILTER_FREQ
    },
    {
        .op_id       = SYNTH_OP_FILTER_RES,
        .name        = "filter_res",
        .unit        = "Q",
        .min_val     = 0.1f,
        .max_val     = 20.0f,
        .default_val = 0.707f,
        .dest_mask   = SYNTH_DEST_MASK_FILTER_RES
    },
    {
        .op_id       = SYNTH_OP_PAN,
        .name        = "pan",
        .unit        = "pos",
        .min_val     = -1.0f,
        .max_val     = 1.0f,
        .default_val = 0.0f,
        .dest_mask   = SYNTH_DEST_MASK_PAN
    },
    {
        .op_id       = SYNTH_OP_PWM,
        .name        = "pwm",
        .unit        = "duty",
        .min_val     = 0.01f,
        .max_val     = 0.99f,
        .default_val = 0.5f,
        .dest_mask   = SYNTH_DEST_MASK_PWM
    },
    {
        .op_id       = SYNTH_OP_CZ_DISTORTION,
        .name        = "cz_distortion",
        .unit        = "amount",
        .min_val     = -1.0f,
        .max_val     = 1.0f,
        .default_val = 0.0f,
        .dest_mask   = SYNTH_DEST_MASK_CZ_DISTORTION
    },
    {
        .op_id       = SYNTH_OP_TRIGGER,
        .name        = "trigger",
        .unit        = "velocity",
        .min_val     = 0.0f,
        .max_val     = 1.0f,
        .default_val = 1.0f,
        .dest_mask   = SYNTH_DEST_MASK_TRIGGER
    },
    {
        .op_id       = SYNTH_OP_RELEASE,
        .name        = "release",
        .unit        = "gate",
        .min_val     = 0.0f,
        .max_val     = 1.0f,
        .default_val = 0.0f,
        .dest_mask   = SYNTH_DEST_MASK_RELEASE
    },
    {
        .op_id       = SYNTH_OP_PITCH_BEND,
        .name        = "pitch_bend",
        .unit        = "norm",
        .min_val     = -1.0f,
        .max_val     = 1.0f,
        .default_val = 0.0f,
        .dest_mask   = SYNTH_DEST_MASK_PITCH_BEND
    },
    {
        .op_id       = SYNTH_OP_AMP_BEND,
        .name        = "amp_bend",
        .unit        = "norm",
        .min_val     = -1.0f,
        .max_val     = 1.0f,
        .default_val = 0.0f,
        .dest_mask   = SYNTH_DEST_MASK_AMP_BEND
    },
    {
        .op_id       = SYNTH_OP_DELAY_SEND,
        .name        = "delay_send",
        .unit        = "gain",
        .min_val     = 0.0f,
        .max_val     = 1.0f,
        .default_val = 0.0f,
        .dest_mask   = SYNTH_DEST_MASK_DELAY_SEND
    },
    {
        .op_id       = SYNTH_OP_NOISE_MIX,
        .name        = "noise_mix",
        .unit        = "gain",
        .min_val     = 0.0f,
        .max_val     = 1.0f,
        .default_val = 0.0f,
        .dest_mask   = SYNTH_DEST_MASK_NOISE_MIX
    },
    { .op_id = SYNTH_OP_AMP_ENV,    .name = "amp_env",    .unit = "norm", .min_val = 0.0f, .max_val = 1.0f, .default_val = 0.0f, .dest_mask = SYNTH_DEST_MASK_AMP_ENV },
    { .op_id = SYNTH_OP_FILTER_ENV, .name = "filter_env", .unit = "norm", .min_val = 0.0f, .max_val = 1.0f, .default_val = 0.0f, .dest_mask = SYNTH_DEST_MASK_FILTER_ENV },
    { .op_id = SYNTH_OP_FREQ_ENV,   .name = "freq_env",   .unit = "norm", .min_val = 0.0f, .max_val = 1.0f, .default_val = 0.0f, .dest_mask = SYNTH_DEST_MASK_FREQ_ENV },
    { .op_id = SYNTH_OP_CZ_ENV,     .name = "cz_env",     .unit = "norm", .min_val = 0.0f, .max_val = 1.0f, .default_val = 0.0f, .dest_mask = SYNTH_DEST_MASK_CZ_ENV },
    { .op_id = SYNTH_OP_PWM_ENV,    .name = "pwm_env",    .unit = "norm", .min_val = 0.0f, .max_val = 1.0f, .default_val = 0.0f, .dest_mask = SYNTH_DEST_MASK_PWM_ENV },
    { .op_id = SYNTH_OP_AMP_LFO,    .name = "amp_lfo",    .unit = "norm", .min_val = -1.0f, .max_val = 1.0f, .default_val = 0.0f, .dest_mask = SYNTH_DEST_MASK_AMP_LFO },
    { .op_id = SYNTH_OP_FILTER_LFO, .name = "filter_lfo", .unit = "Hz",   .min_val = -22050.0f, .max_val = 22050.0f, .default_val = 0.0f, .dest_mask = SYNTH_DEST_MASK_FILTER_LFO },
    { .op_id = SYNTH_OP_FREQ_LFO,   .name = "freq_lfo",   .unit = "semi", .min_val = -24.0f, .max_val = 24.0f, .default_val = 0.0f, .dest_mask = SYNTH_DEST_MASK_FREQ_LFO },
    { .op_id = SYNTH_OP_CZ_LFO,     .name = "cz_lfo",     .unit = "norm", .min_val = -1.0f, .max_val = 1.0f, .default_val = 0.0f, .dest_mask = SYNTH_DEST_MASK_CZ_LFO },
    { .op_id = SYNTH_OP_PWM_LFO,    .name = "pwm_lfo",    .unit = "norm", .min_val = -1.0f, .max_val = 1.0f, .default_val = 0.0f, .dest_mask = SYNTH_DEST_MASK_PWM_LFO },
    { .op_id = SYNTH_OP_GRAIN_SIZE,   .name = "grain_size",   .unit = "ms",    .min_val = 1.0f,  .max_val = 500.0f, .default_val = 25.0f, .dest_mask = SYNTH_DEST_MASK_GRAIN_SIZE },
    { .op_id = SYNTH_OP_GRAIN_PITCH,  .name = "grain_pitch",  .unit = "ratio", .min_val = -8.0f, .max_val = 8.0f,   .default_val = 1.0f,  .dest_mask = SYNTH_DEST_MASK_GRAIN_PITCH },
    { .op_id = SYNTH_OP_GRAIN_TEMPO,  .name = "grain_tempo",  .unit = "ratio", .min_val = -4.0f, .max_val = 4.0f,   .default_val = 1.0f,  .dest_mask = SYNTH_DEST_MASK_GRAIN_TEMPO },
    { .op_id = SYNTH_OP_GRAIN_JITTER, .name = "grain_jitter", .unit = "ms",    .min_val = 0.0f,  .max_val = 500.0f, .default_val = 0.0f,  .dest_mask = SYNTH_DEST_MASK_GRAIN_JITTER }
};

static inline bool voice_valid(int voice) {
    int max = skred_global_engine.config.voice_max > 0 ? skred_global_engine.config.voice_max : VOICE_MAX_HARD_LIMIT;
    return voice >= 0 && voice < max;
}

const synth_op_desc_t *synth_op_descriptor(synth_op_id_t op_id) {
    if (op_id < 0 || op_id >= SYNTH_OP_COUNT) return NULL;
    return &s_op_descriptors[op_id];
}

bool synth_op_id_valid(uint8_t op_id) {
    return op_id < (uint8_t)SYNTH_OP_COUNT;
}

int synth_op_pitch(int voice, float freq_hz) {
    if (!voice_valid(voice) || !isfinite(freq_hz)) return -1;
    float clamped = fmaxf(0.0f, fminf(24000.0f, freq_hz));
    return freq_set(voice, clamped);
}

int synth_op_amp(int voice, float amp_db) {
    if (!voice_valid(voice) || !isfinite(amp_db)) return -1;
    float clamped = fmaxf(-90.0f, fminf(24.0f, amp_db));
    return amp_set(voice, clamped);
}

int synth_op_filter_freq(int voice, float freq_hz) {
    if (!voice_valid(voice) || !isfinite(freq_hz)) return -1;
    float clamped = fmaxf(10.0f, fminf(22050.0f, freq_hz));
    if (SK_ENG_SV(&skred_global_engine).filter_mode && SK_ENG_SV(&skred_global_engine).filter_mode[voice] == 0) {
        SK_ENG_SV(&skred_global_engine).filter_mode[voice] = 1; // Auto-enable lowpass mode if currently off
    }
    return mmf_set_freq(&skred_global_engine, voice, clamped);
}

int synth_op_filter_res(int voice, float res) {
    if (!voice_valid(voice) || !isfinite(res)) return -1;
    float clamped = fmaxf(0.1f, fminf(20.0f, res));
    if (SK_ENG_SV(&skred_global_engine).filter_mode && SK_ENG_SV(&skred_global_engine).filter_mode[voice] == 0) {
        SK_ENG_SV(&skred_global_engine).filter_mode[voice] = 1; // Auto-enable lowpass mode if currently off
    }
    return mmf_set_res(&skred_global_engine, voice, clamped);
}

int synth_op_pan(int voice, float pan) {
    if (!voice_valid(voice) || !isfinite(pan)) return -1;
    float clamped = fmaxf(-1.0f, fminf(1.0f, pan));
    return pan_set(voice, clamped);
}

int synth_op_pwm(int voice, float duty) {
    if (!voice_valid(voice) || !isfinite(duty)) return -1;
    float clamped = fmaxf(0.01f, fminf(0.99f, duty));
    return pulse_width_set(voice, clamped);
}

int synth_op_cz_distortion(int voice, float dist) {
    if (!voice_valid(voice) || !isfinite(dist)) return -1;
    float clamped = fmaxf(-1.0f, fminf(1.0f, dist));
    int mode = SK_ENG_SV(&skred_global_engine).cz_mode ? SK_ENG_SV(&skred_global_engine).cz_mode[voice] : 1;
    if (mode == 0) mode = 1; /* Default to mode 1 if CZ was not pre-configured */
    return cz_set(voice, mode, clamped);
}

int synth_op_trigger(int voice, float velocity) {
    if (!voice_valid(voice) || !isfinite(velocity)) return -1;
    float clamped = fmaxf(0.0f, fminf(1.0f, velocity));
    return envelope_velocity(voice, clamped);
}

int synth_op_release(int voice) {
    if (!voice_valid(voice)) return -1;
    auto_voice_release(voice);
    return 0;
}

int synth_op_pitch_bend(int voice, float val) {
    if (!voice_valid(voice) || !isfinite(val)) return -1;
    float clamped = fmaxf(-1.0f, fminf(1.0f, val));
    return freq_bend_set(voice, clamped);
}

int synth_op_amp_bend(int voice, float val) {
    if (!voice_valid(voice) || !isfinite(val)) return -1;
    float clamped = fmaxf(-1.0f, fminf(1.0f, val));
    return amp_bend_set(voice, clamped);
}

int synth_op_delay_send(int voice, float amount) {
    if (!voice_valid(voice) || !isfinite(amount)) return -1;
    float clamped = fmaxf(0.0f, fminf(1.0f, amount));
    return delay_send_set(&skred_global_engine, voice, clamped);
}

int synth_op_noise_mix(int voice, float amount) {
    if (!voice_valid(voice) || !isfinite(amount)) return -1;
    float clamped = fmaxf(0.0f, fminf(1.0f, amount));
    if (SK_ENG_SV(&skred_global_engine).noise_mix) SK_ENG_SV(&skred_global_engine).noise_mix[voice] = clamped;
    return 0;
}

int synth_op_execute(int voice, synth_op_id_t op_id, float val) {
    switch (op_id) {
        case SYNTH_OP_PITCH:         return synth_op_pitch(voice, val);
        case SYNTH_OP_AMP:           return synth_op_amp(voice, val);
        case SYNTH_OP_FILTER_FREQ:   return synth_op_filter_freq(voice, val);
        case SYNTH_OP_FILTER_RES:    return synth_op_filter_res(voice, val);
        case SYNTH_OP_PAN:           return synth_op_pan(voice, val);
        case SYNTH_OP_PWM:           return synth_op_pwm(voice, val);
        case SYNTH_OP_CZ_DISTORTION: return synth_op_cz_distortion(voice, val);
        case SYNTH_OP_TRIGGER:       return synth_op_trigger(voice, val);
        case SYNTH_OP_RELEASE:       return synth_op_release(voice);
        case SYNTH_OP_PITCH_BEND:    return synth_op_pitch_bend(voice, val);
        case SYNTH_OP_AMP_BEND:      return synth_op_amp_bend(voice, val);
        case SYNTH_OP_DELAY_SEND:    return synth_op_delay_send(voice, val);
        case SYNTH_OP_NOISE_MIX:     return synth_op_noise_mix(voice, val);
        case SYNTH_OP_AMP_ENV:
            if (!voice_valid(voice) || !isfinite(val)) return -1;
            if (SK_ENG_SV(&skred_global_engine).amp_env_val) SK_ENG_SV(&skred_global_engine).amp_env_val[voice] = fmaxf(0.0f, fminf(1.0f, val));
            return 0;
        case SYNTH_OP_FILTER_ENV:
            if (!voice_valid(voice) || !isfinite(val)) return -1;
            if (SK_ENG_SV(&skred_global_engine).filter_env_val) SK_ENG_SV(&skred_global_engine).filter_env_val[voice] = fmaxf(0.0f, fminf(1.0f, val));
            return 0;
        case SYNTH_OP_FREQ_ENV:
            if (!voice_valid(voice) || !isfinite(val)) return -1;
            if (SK_ENG_SV(&skred_global_engine).freq_env_val) SK_ENG_SV(&skred_global_engine).freq_env_val[voice] = fmaxf(0.0f, fminf(1.0f, val));
            return 0;
        case SYNTH_OP_CZ_ENV:
            if (!voice_valid(voice) || !isfinite(val)) return -1;
            if (SK_ENG_SV(&skred_global_engine).cz_env_val) SK_ENG_SV(&skred_global_engine).cz_env_val[voice] = fmaxf(0.0f, fminf(1.0f, val));
            return 0;
        case SYNTH_OP_PWM_ENV:
            if (!voice_valid(voice) || !isfinite(val)) return -1;
            if (SK_ENG_SV(&skred_global_engine).pwm_env_val) SK_ENG_SV(&skred_global_engine).pwm_env_val[voice] = fmaxf(0.0f, fminf(1.0f, val));
            return 0;
        case SYNTH_OP_AMP_LFO:
            if (!voice_valid(voice) || !isfinite(val)) return -1;
            if (SK_ENG_SV(&skred_global_engine).amp_lfo_val) SK_ENG_SV(&skred_global_engine).amp_lfo_val[voice] = fmaxf(-1.0f, fminf(1.0f, val));
            return 0;
        case SYNTH_OP_FILTER_LFO:
            if (!voice_valid(voice) || !isfinite(val)) return -1;
            if (SK_ENG_SV(&skred_global_engine).filter_lfo_val) SK_ENG_SV(&skred_global_engine).filter_lfo_val[voice] = fmaxf(-22050.0f, fminf(22050.0f, val));
            return 0;
        case SYNTH_OP_FREQ_LFO:
            if (!voice_valid(voice) || !isfinite(val)) return -1;
            if (SK_ENG_SV(&skred_global_engine).freq_lfo_val) SK_ENG_SV(&skred_global_engine).freq_lfo_val[voice] = fmaxf(-24.0f, fminf(24.0f, val));
            return 0;
        case SYNTH_OP_CZ_LFO:
            if (!voice_valid(voice) || !isfinite(val)) return -1;
            if (SK_ENG_SV(&skred_global_engine).cz_lfo_val) SK_ENG_SV(&skred_global_engine).cz_lfo_val[voice] = fmaxf(-1.0f, fminf(1.0f, val));
            return 0;
        case SYNTH_OP_PWM_LFO:
            if (!voice_valid(voice) || !isfinite(val)) return -1;
            if (SK_ENG_SV(&skred_global_engine).pwm_lfo_val) SK_ENG_SV(&skred_global_engine).pwm_lfo_val[voice] = fmaxf(-1.0f, fminf(1.0f, val));
            return 0;
        case SYNTH_OP_GRAIN_SIZE:
            if (!voice_valid(voice) || !isfinite(val)) return -1;
            if (SK_ENG_SV(&skred_global_engine).grain_size_ms) SK_ENG_SV(&skred_global_engine).grain_size_ms[voice] = fmaxf(1.0f, fminf(500.0f, val));
            return 0;
        case SYNTH_OP_GRAIN_PITCH:
            if (!voice_valid(voice) || !isfinite(val)) return -1;
            if (SK_ENG_SV(&skred_global_engine).grain_pitch) SK_ENG_SV(&skred_global_engine).grain_pitch[voice] = fmaxf(-8.0f, fminf(8.0f, val));
            return 0;
        case SYNTH_OP_GRAIN_TEMPO:
            if (!voice_valid(voice) || !isfinite(val)) return -1;
            if (SK_ENG_SV(&skred_global_engine).grain_tempo) SK_ENG_SV(&skred_global_engine).grain_tempo[voice] = fmaxf(-4.0f, fminf(4.0f, val));
            return 0;
        case SYNTH_OP_GRAIN_JITTER:
            if (!voice_valid(voice) || !isfinite(val)) return -1;
            if (SK_ENG_SV(&skred_global_engine).grain_jitter_ms) SK_ENG_SV(&skred_global_engine).grain_jitter_ms[voice] = fmaxf(0.0f, fminf(500.0f, val));
            return 0;
        default:                     return -1;
    }
}
