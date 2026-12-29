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

static inline bool voice_valid_ctx(const skred_engine_t *eng, int voice) {
    int max = (eng && eng->config.voice_max > 0) ? eng->config.voice_max : VOICE_MAX_HARD_LIMIT;
    return voice >= 0 && voice < max;
}

const synth_op_desc_t *synth_op_descriptor(synth_op_id_t op_id) {
    if (op_id < 0 || op_id >= SYNTH_OP_COUNT) return NULL;
    return &s_op_descriptors[op_id];
}

bool synth_op_id_valid(uint8_t op_id) {
    return op_id < (uint8_t)SYNTH_OP_COUNT;
}

static int synth_op_pitch_ctx(skred_engine_t *eng, int voice, float freq_hz) {
    if (!voice_valid_ctx(eng, voice) || !isfinite(freq_hz)) return -1;
    float clamped = fmaxf(0.0f, fminf(24000.0f, freq_hz));
    return freq_set_ctx(eng, voice, clamped);
}

static int synth_op_amp_ctx(skred_engine_t *eng, int voice, float amp_db) {
    if (!voice_valid_ctx(eng, voice) || !isfinite(amp_db)) return -1;
    float clamped = fmaxf(-90.0f, fminf(24.0f, amp_db));
    return amp_set_ctx(eng, voice, clamped);
}

static int synth_op_filter_freq_ctx(skred_engine_t *eng, int voice, float freq_hz) {
    if (!voice_valid_ctx(eng, voice) || !isfinite(freq_hz)) return -1;
    float clamped = fmaxf(10.0f, fminf(22050.0f, freq_hz));
    if (SK_ENG_SV(eng).filter_mode && SK_ENG_SV(eng).filter_mode[voice] == 0) {
        SK_ENG_SV(eng).filter_mode[voice] = 1; /* Auto-enable lowpass mode if currently off */
    }
    return mmf_set_freq(eng, voice, clamped);
}

static int synth_op_filter_res_ctx(skred_engine_t *eng, int voice, float res) {
    if (!voice_valid_ctx(eng, voice) || !isfinite(res)) return -1;
    float clamped = fmaxf(0.1f, fminf(20.0f, res));
    if (SK_ENG_SV(eng).filter_mode && SK_ENG_SV(eng).filter_mode[voice] == 0) {
        SK_ENG_SV(eng).filter_mode[voice] = 1; /* Auto-enable lowpass mode if currently off */
    }
    return mmf_set_res(eng, voice, clamped);
}

static int synth_op_pan_ctx(skred_engine_t *eng, int voice, float pan) {
    if (!voice_valid_ctx(eng, voice) || !isfinite(pan)) return -1;
    float clamped = fmaxf(-1.0f, fminf(1.0f, pan));
    return pan_set_ctx(eng, voice, clamped);
}

static int synth_op_pwm_ctx(skred_engine_t *eng, int voice, float duty) {
    if (!voice_valid_ctx(eng, voice) || !isfinite(duty)) return -1;
    float clamped = fmaxf(0.01f, fminf(0.99f, duty));
    return pulse_width_set_ctx(eng, voice, clamped);
}

static int synth_op_cz_distortion_ctx(skred_engine_t *eng, int voice, float dist) {
    if (!voice_valid_ctx(eng, voice) || !isfinite(dist)) return -1;
    float clamped = fmaxf(-1.0f, fminf(1.0f, dist));
    int mode = SK_ENG_SV(eng).cz_mode ? SK_ENG_SV(eng).cz_mode[voice] : 1;
    if (mode == 0) mode = 1; /* Default to mode 1 if CZ was not pre-configured */
    return cz_set_ctx(eng, voice, mode, clamped);
}

static int synth_op_trigger_ctx(skred_engine_t *eng, int voice, float velocity) {
    if (!voice_valid_ctx(eng, voice) || !isfinite(velocity)) return -1;
    float clamped = fmaxf(0.0f, fminf(1.0f, velocity));
    return envelope_velocity_ctx(eng, voice, clamped);
}

static int synth_op_release_ctx(skred_engine_t *eng, int voice) {
    if (!voice_valid_ctx(eng, voice)) return -1;
    if (SK_ENG_SV(eng).one_shot && SK_ENG_SV(eng).one_shot[voice]) {
        /* One-shot samples play out naturally rather than cutting off on key-up. */
        return 0;
    }
    if (SK_ENG_SV(eng).use_amp_envelope && SK_ENG_SV(eng).use_amp_envelope[voice]) {
        sk_auto_rt_t *prev_auto = eng->auto_rt ? sk_auto_rt_bind(eng->auto_rt) : NULL;
        auto_voice_release(voice);
        if (eng->auto_rt) sk_auto_rt_bind(prev_auto);
    } else {
        SK_ENG_SV(eng).mark_go[voice] = 0;
        SK_ENG_SV(eng).finished[voice] = 1;
    }
    return 0;
}

static int synth_op_pitch_bend_ctx(skred_engine_t *eng, int voice, float val) {
    if (!voice_valid_ctx(eng, voice) || !isfinite(val)) return -1;
    float clamped = fmaxf(-1.0f, fminf(1.0f, val));
    return freq_bend_set_ctx(eng, voice, clamped);
}

static int synth_op_amp_bend_ctx(skred_engine_t *eng, int voice, float val) {
    if (!voice_valid_ctx(eng, voice) || !isfinite(val)) return -1;
    float clamped = fmaxf(-1.0f, fminf(1.0f, val));
    return amp_bend_set_ctx(eng, voice, clamped);
}

static int synth_op_delay_send_ctx(skred_engine_t *eng, int voice, float amount) {
    if (!voice_valid_ctx(eng, voice) || !isfinite(amount)) return -1;
    float clamped = fmaxf(0.0f, fminf(1.0f, amount));
    return delay_send_set(eng, voice, clamped);
}

static int synth_op_noise_mix_ctx(skred_engine_t *eng, int voice, float amount) {
    if (!voice_valid_ctx(eng, voice) || !isfinite(amount)) return -1;
    float clamped = fmaxf(0.0f, fminf(1.0f, amount));
    if (SK_ENG_SV(eng).noise_mix) SK_ENG_SV(eng).noise_mix[voice] = clamped;
    return 0;
}

static int synth_op_set_clamped(skred_engine_t *eng, int voice, float *arr, float val, float lo, float hi) {
    if (!voice_valid_ctx(eng, voice) || !isfinite(val)) return -1;
    if (arr) arr[voice] = fmaxf(lo, fminf(hi, val));
    return 0;
}

int synth_op_pitch(int voice, float freq_hz)        { return synth_op_pitch_ctx(&skred_global_engine, voice, freq_hz); }
int synth_op_amp(int voice, float amp_db)           { return synth_op_amp_ctx(&skred_global_engine, voice, amp_db); }
int synth_op_filter_freq(int voice, float freq_hz)  { return synth_op_filter_freq_ctx(&skred_global_engine, voice, freq_hz); }
int synth_op_filter_res(int voice, float res)       { return synth_op_filter_res_ctx(&skred_global_engine, voice, res); }
int synth_op_pan(int voice, float pan)              { return synth_op_pan_ctx(&skred_global_engine, voice, pan); }
int synth_op_pwm(int voice, float duty)             { return synth_op_pwm_ctx(&skred_global_engine, voice, duty); }
int synth_op_cz_distortion(int voice, float dist)   { return synth_op_cz_distortion_ctx(&skred_global_engine, voice, dist); }
int synth_op_trigger(int voice, float velocity)     { return synth_op_trigger_ctx(&skred_global_engine, voice, velocity); }
int synth_op_release(int voice)                     { return synth_op_release_ctx(&skred_global_engine, voice); }
int synth_op_pitch_bend(int voice, float val)       { return synth_op_pitch_bend_ctx(&skred_global_engine, voice, val); }
int synth_op_amp_bend(int voice, float val)         { return synth_op_amp_bend_ctx(&skred_global_engine, voice, val); }
int synth_op_delay_send(int voice, float amount)    { return synth_op_delay_send_ctx(&skred_global_engine, voice, amount); }
int synth_op_noise_mix(int voice, float amount)     { return synth_op_noise_mix_ctx(&skred_global_engine, voice, amount); }

int synth_op_execute_ctx(skred_engine_t *eng, int voice, synth_op_id_t op_id, float val) {
    if (!eng) eng = &skred_global_engine;
    switch (op_id) {
        case SYNTH_OP_PITCH:         return synth_op_pitch_ctx(eng, voice, val);
        case SYNTH_OP_AMP:           return synth_op_amp_ctx(eng, voice, val);
        case SYNTH_OP_FILTER_FREQ:   return synth_op_filter_freq_ctx(eng, voice, val);
        case SYNTH_OP_FILTER_RES:    return synth_op_filter_res_ctx(eng, voice, val);
        case SYNTH_OP_PAN:           return synth_op_pan_ctx(eng, voice, val);
        case SYNTH_OP_PWM:           return synth_op_pwm_ctx(eng, voice, val);
        case SYNTH_OP_CZ_DISTORTION: return synth_op_cz_distortion_ctx(eng, voice, val);
        case SYNTH_OP_TRIGGER:       return synth_op_trigger_ctx(eng, voice, val);
        case SYNTH_OP_RELEASE:       return synth_op_release_ctx(eng, voice);
        case SYNTH_OP_PITCH_BEND:    return synth_op_pitch_bend_ctx(eng, voice, val);
        case SYNTH_OP_AMP_BEND:      return synth_op_amp_bend_ctx(eng, voice, val);
        case SYNTH_OP_DELAY_SEND:    return synth_op_delay_send_ctx(eng, voice, val);
        case SYNTH_OP_NOISE_MIX:     return synth_op_noise_mix_ctx(eng, voice, val);
        case SYNTH_OP_AMP_ENV:       return synth_op_set_clamped(eng, voice, SK_ENG_SV(eng).amp_env_val, val, 0.0f, 1.0f);
        case SYNTH_OP_FILTER_ENV:    return synth_op_set_clamped(eng, voice, SK_ENG_SV(eng).filter_env_val, val, 0.0f, 1.0f);
        case SYNTH_OP_FREQ_ENV:      return synth_op_set_clamped(eng, voice, SK_ENG_SV(eng).freq_env_val, val, 0.0f, 1.0f);
        case SYNTH_OP_CZ_ENV:        return synth_op_set_clamped(eng, voice, SK_ENG_SV(eng).cz_env_val, val, 0.0f, 1.0f);
        case SYNTH_OP_PWM_ENV:       return synth_op_set_clamped(eng, voice, SK_ENG_SV(eng).pwm_env_val, val, 0.0f, 1.0f);
        case SYNTH_OP_AMP_LFO:       return synth_op_set_clamped(eng, voice, SK_ENG_SV(eng).amp_lfo_val, val, -1.0f, 1.0f);
        case SYNTH_OP_FILTER_LFO:    return synth_op_set_clamped(eng, voice, SK_ENG_SV(eng).filter_lfo_val, val, -22050.0f, 22050.0f);
        case SYNTH_OP_FREQ_LFO:      return synth_op_set_clamped(eng, voice, SK_ENG_SV(eng).freq_lfo_val, val, -24.0f, 24.0f);
        case SYNTH_OP_CZ_LFO:        return synth_op_set_clamped(eng, voice, SK_ENG_SV(eng).cz_lfo_val, val, -1.0f, 1.0f);
        case SYNTH_OP_PWM_LFO:       return synth_op_set_clamped(eng, voice, SK_ENG_SV(eng).pwm_lfo_val, val, -1.0f, 1.0f);
        case SYNTH_OP_GRAIN_SIZE:    return synth_op_set_clamped(eng, voice, SK_ENG_SV(eng).grain_size_ms, val, 1.0f, 500.0f);
        case SYNTH_OP_GRAIN_PITCH:   return synth_op_set_clamped(eng, voice, SK_ENG_SV(eng).grain_pitch, val, -8.0f, 8.0f);
        case SYNTH_OP_GRAIN_TEMPO:   return synth_op_set_clamped(eng, voice, SK_ENG_SV(eng).grain_tempo, val, -4.0f, 4.0f);
        case SYNTH_OP_GRAIN_JITTER:  return synth_op_set_clamped(eng, voice, SK_ENG_SV(eng).grain_jitter_ms, val, 0.0f, 500.0f);
        default:                     return -1;
    }
}

int synth_op_execute(int voice, synth_op_id_t op_id, float val) {
    return synth_op_execute_ctx(&skred_global_engine, voice, op_id, val);
}
