/*
 * @module       synth-osc
 * @title        Wavetable, PolyBLEP, CZ Phase-Distortion, and LFSR Noise Oscillators
 * @state        SK_ENG_SV(engine), SK_ENG_SW(engine), SK_ENG_CFG_C(engine)
 * @thread       Audio thread (osc_next_at, osc_trigger, hard-sync) + control thread (ranges/loops)
 * @invariants   Allocation-free in hot path; mip selection and hard-sync PolyBLEP operate solely
 *               on the passed skred_engine_t *engine.
 */
#include "synth.h"
#include "synth-internal.h"
#include "util.h"
#include "sk_dsp.h"
#include <math.h>
#include <stdbool.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include "control-events.h"

void audio_rng_init(uint64_t *rng, uint64_t seed) {
  sk_rng_init((sk_rng_t *)rng, seed);
}

// Generate next random number (full 64-bit range)
uint64_t audio_rng_next(uint64_t *rng) {
  return sk_rng_next((sk_rng_t *)rng);
}

// Generate random float in range [-1.0, 1.0] for audio
float audio_rng_float(uint64_t *rng) {
  return sk_rng_float((sk_rng_t *)rng);
}

float audio_rng_raw_float(uint64_t raw) {
  uint32_t val = (uint32_t)(raw >> 32);
  return (float)((int32_t)val) / 2147483648.0f;
}

float osc_get_phase_inc(skred_engine_t *engine, int v, float f) {
  float g = f;
  if (SK_ENG_SV(engine).freq_ratio) g *= SK_ENG_SV(engine).freq_ratio[v];
  if (SK_ENG_SV(engine).freq_offset_hz) g += SK_ENG_SV(engine).freq_offset_hz[v];
  if (g < 0.0f) g = 0.0f;
  if (SK_ENG_SV(engine).freq_bend) {
    float semitones = SK_ENG_SV(engine).freq_bend[v] * SK_ENG_SV(engine).freq_bend_range[v] + SK_ENG_SV(engine).freq_bend_offset[v];
    if (semitones != 0.0f) {
      g *= powf(2.0f, semitones / 12.0f);
    }
  }
  if (SK_ENG_SV(engine).one_shot[v]) {
    float sr = (float)SK_ENG_SR(engine);
    if (SK_ENG_SV(engine).offset_hz[v] > 0.0f) {
      g /= SK_ENG_SV(engine).offset_hz[v];
      return (g * (float)SK_ENG_SV(engine).table_size[v]) / sr;
    }
    float rate = SK_ENG_SV(engine).table_rate[v] > 0.0f ? SK_ENG_SV(engine).table_rate[v] : sr;
    return (g / 440.0f) * (rate / sr);
  }
  return (g * (float)SK_ENG_SV(engine).table_size[v]) / (float)SK_ENG_SR(engine);
}

static const float s_mip_freq_thresholds[WAVETABLE_MIP_LEVELS - 1] = {
    55.0f,    /* Level 0: <= 55 Hz (A1) -> 256 harmonics */
    110.0f,   /* Level 1: <= 110 Hz (A2) -> 128 harmonics */
    220.0f,   /* Level 2: <= 220 Hz (A3) -> 64 harmonics */
    440.0f,   /* Level 3: <= 440 Hz (A4) -> 32 harmonics */
    880.0f,   /* Level 4: <= 880 Hz (A5) -> 16 harmonics */
    1760.0f,  /* Level 5: <= 1760 Hz (A6) -> 8 harmonics */
    3520.0f   /* Level 6: <= 3520 Hz (A7) -> 4 harmonics */
              /* Level 7: > 3520 Hz -> 1 harmonic (fundamental) */
};

void osc_update_wavetable_mip_ctx(skred_engine_t *engine, int voice) {
  if (!engine) engine = &skred_global_engine;
  if (sk_voice_invalid(engine, voice)) return;
  int w = SK_ENG_SV(engine).wave_table_index[voice];
  if (w < 0 || w >= SK_ENG_CFG_C(engine).wave_table_max) return;

  if (!SK_ENG_SW(engine).mip_levels || SK_ENG_SW(engine).mip_levels[w] <= 0 || SK_ENG_SV(engine).one_shot[voice] || SK_ENG_SW(engine).one_shot[w]) {
    SK_ENG_SV(engine).mip_level[voice] = -1;
    SK_ENG_SV(engine).table[voice] = SK_ENG_SW(engine).data[w];
    return;
  }

  float freq = SK_ENG_SV(engine).freq[voice];
  if (SK_ENG_SV(engine).table_size[voice] > 0 && fabsf(SK_ENG_SV(engine).phase_inc[voice]) > 0.0f) {
    freq = (fabsf(SK_ENG_SV(engine).phase_inc[voice]) * (float)SK_ENG_SR(engine)) / (float)SK_ENG_SV(engine).table_size[voice];
  }
  if (freq < 0.0f) freq = 0.0f;

  int cur_level = SK_ENG_SV(engine).mip_level[voice];
  int level;
  if (cur_level < 0 || cur_level >= WAVETABLE_MIP_LEVELS) {
    level = 0;
    while (level < WAVETABLE_MIP_LEVELS - 1 && freq > s_mip_freq_thresholds[level]) {
      level++;
    }
  } else {
    level = cur_level;
    while (level < WAVETABLE_MIP_LEVELS - 1 && freq > s_mip_freq_thresholds[level] * 1.05f) {
      level++;
    }
    while (level > 0 && freq < s_mip_freq_thresholds[level - 1] * 0.95f) {
      level--;
    }
  }

  SK_ENG_SV(engine).mip_level[voice] = level;
  if (SK_ENG_SW(engine).mip_data[level] && SK_ENG_SW(engine).mip_data[level][w]) {
    SK_ENG_SV(engine).table[voice] = SK_ENG_SW(engine).mip_data[level][w];
  } else {
    SK_ENG_SV(engine).table[voice] = SK_ENG_SW(engine).data[w];
  }
}

void osc_set_freq(skred_engine_t *engine, int v, float f) {
  if (!engine) engine = &skred_global_engine;
  SK_ENG_SV(engine).phase_inc[v] = osc_get_phase_inc(engine, v, f);
  osc_update_wavetable_mip_ctx(engine, v);
}

void osc_update_wavetable_mip(int voice) {
  osc_update_wavetable_mip_ctx(&skred_global_engine, voice);
}

// Fast power approximation using bit manipulation (delegates to sk_dsp)
static inline float fast_pow(float a, float b) {
    return sk_fast_pow(a, b);
}

float cz_phasor(int n, float p, float d, float active_start, float active_end) {
    return sk_cz_phasor(n, p, d, active_start, active_end);
}

int osc_loop_crossings(double distance, double loop_length) {
    double crossings = distance / loop_length;
    return crossings >= (double)(INT_MAX - 1) ?
        INT_MAX : (int)crossings + 1;
}

void osc_reclassify(skred_engine_t *engine, int voice) {
    if (sk_voice_invalid(engine, voice)) return;
    SK_ENG_SV(engine).playback_class[voice] =
        SK_ENG_SV(engine).table[voice] != NULL &&
        SK_ENG_SV(engine).table_size[voice] > 0 &&
        !SK_ENG_SV(engine).one_shot[voice] &&
        SK_ENG_SV(engine).direction[voice] == 0 &&
        !SK_ENG_SV(engine).loop_active[voice] &&
        SK_ENG_SV(engine).wave_range_start[voice] == 0 &&
        SK_ENG_SV(engine).wave_range_end[voice] == SK_ENG_SV(engine).table_size[voice]
        ? OSC_PLAYBACK_CYCLE_SIMPLE
        : OSC_PLAYBACK_GENERAL;
}

/*
 * Hard sync: when voice `master` wraps its oscillator, every voice listed in
 * its link_sync_0..5 slots has its phase put back where a fresh note-on would
 * start it (same rules as osc_trigger, minus the envelope/loop bookkeeping).
 * The voice mix loop is single-threaded, so writing the slave's phase here is
 * safe.  A slave rendered earlier in the same sample than its master simply
 * picks the reset up one sample later.
 */
static inline double osc_sync_start_phase(skred_engine_t *engine, int v) {
    if (SK_ENG_SV(engine).one_shot[v]) {
        return SK_ENG_SV(engine).direction[v] == 1 ? (double)SK_ENG_SV(engine).wave_range_end_f[v] - 1e-6
                                    : (double)SK_ENG_SV(engine).wave_range_start_f[v];
    }
    if (SK_ENG_SV(engine).direction[v] == 1)
        return SK_ENG_SV(engine).loop_active[v] ? (double)SK_ENG_SV(engine).loop_end[v] - 1e-6
                                 : (double)SK_ENG_SV(engine).wave_range_end_f[v] - 1e-6;
    return SK_ENG_SV(engine).loop_active[v] ? (double)SK_ENG_SV(engine).loop_start[v]
                             : (double)SK_ENG_SV(engine).wave_range_start_f[v];
}

static inline float osc_lookup_value(skred_engine_t *engine, int v, double phase) {
    if (!SK_ENG_SV(engine).table[v] || SK_ENG_SV(engine).table_size[v] <= 0) return 0.0f;
    const bool one_shot = SK_ENG_SV(engine).one_shot[v];
    const float wave_range_start = SK_ENG_SV(engine).wave_range_start_f[v];
    const float wave_range_end = SK_ENG_SV(engine).wave_range_end_f[v];
    const double span = (double)wave_range_end - (double)wave_range_start;
    double p = phase;
    if (span > 0.0) {
        if (p < (double)wave_range_start) {
            p = (double)wave_range_end - fmod((double)wave_range_start - p, span);
        } else if (p >= (double)wave_range_end) {
            p = (double)wave_range_start + fmod(p - (double)wave_range_start, span);
        }
    }
    int idx = (int)p;
    if (idx >= (int)wave_range_end) idx = (int)wave_range_end - 1;
    if (idx < (int)wave_range_start) idx = (int)wave_range_start;

    if (SK_ENG_SV(engine).interpolate[v]) {
        float frac = (float)(p - (double)idx);
        int next_idx = idx + 1;
        if (next_idx >= (int)wave_range_end)
            next_idx = one_shot ? (int)wave_range_end - 1 : (int)wave_range_start;
        float s1 = SK_ENG_SV(engine).table[v][idx];
        float s2 = SK_ENG_SV(engine).table[v][next_idx];
        return s1 + frac * (s2 - s1);
    }
    return SK_ENG_SV(engine).table[v][idx];
}

void osc_hard_sync_fire_ctx(skred_engine_t *engine, int master, double d) {
    if (!engine) engine = &skred_global_engine;
    if (d < 0.0) d = 0.0;
    else if (d >= 1.0) d = 1.0 - 1e-6;

    for (int i = 0; i < SYNTH_VOICE_LINKS_MAX; i++) {
        if (SK_ENG_SV(engine).link_sync[i][master] < 0.0f) continue;
        int v = (int)SK_ENG_SV(engine).link_sync[i][master];
        if (v == master || sk_voice_invalid(engine, v) || SK_ENG_SV(engine).finished[v] || !SK_ENG_SV(engine).table[v]) continue;

        double start = osc_sync_start_phase(engine, v);
        double sinc = (double)SK_ENG_SV(engine).phase_inc[v];

        /* Sub-sample phase before reset at the instant of wrap (elapsed time 1 - d): */
        double phase_prior = SK_ENG_SV(engine).phase[v] + (1.0 - d) * sinc;
        float y_prior = osc_lookup_value(engine, v, phase_prior);
        float y_start = osc_lookup_value(engine, v, start);
        float delta = y_start - y_prior;

        /* PolyBLEP residual: smooths step discontinuity */
        float blep = (float)(delta * (d - 0.5 * d * d - 0.5));

        /* Sub-sample phase after reset advanced by fraction d to sample end: */
        SK_ENG_SV(engine).phase[v] = start + d * sinc;
        SK_ENG_SV(engine).sync_blep[v] += blep;
        SK_ENG_SV(engine).pingpong_reverse[v] = SK_ENG_SV(engine).direction[v] == 1;
    }
}

void osc_hard_sync_fire(int master, double d) {
    osc_hard_sync_fire_ctx(&skred_global_engine, master, d);
}

/* drop self-links so a voice can never sync itself */
void osc_hard_sync_sanitize_ctx(skred_engine_t *engine, int voice) {
    if (!engine) engine = &skred_global_engine;
    if (sk_voice_invalid(engine, voice)) return;
    for (int i = 0; i < SYNTH_VOICE_LINKS_MAX; i++) {
        if ((int)SK_ENG_SV(engine).link_sync[i][voice] == voice) SK_ENG_SV(engine).link_sync[i][voice] = -1.0f;
    }
}

void osc_hard_sync_sanitize(int voice) {
    osc_hard_sync_sanitize_ctx(&skred_global_engine, voice);
}

static inline double osc_cycle_phase_next(skred_engine_t *engine, int voice, float phase_inc) {
    const double end = (double)SK_ENG_SV(engine).table_size[voice];
    double phase = SK_ENG_SV(engine).phase[voice] + (double)phase_inc;

    if (phase >= end) {
        phase -= end;
        if (phase >= end) phase = fmod(phase, end);
        double d = (phase_inc > 0.0f) ? (phase / (double)phase_inc) : 0.0;
        osc_hard_sync_fire_ctx(engine, voice, d);
        if (SK_ENG_SV(engine).noise_mix && SK_ENG_SV(engine).noise_mix[voice] > 0.0f && SK_ENG_SV(engine).noise_source && SK_ENG_SV(engine).noise_source[voice] == 1) {
            osc_noise_step_ctx(engine, voice);
        }
    } else if (phase < 0.0) {
        phase += end;
        if (phase < 0.0) {
            phase = fmod(phase, end);
            if (phase < 0.0) phase += end;
        }
        double d = (phase_inc < 0.0f) ? ((end - phase) / (double)(-phase_inc)) : 0.0;
        osc_hard_sync_fire_ctx(engine, voice, d);
        if (SK_ENG_SV(engine).noise_mix && SK_ENG_SV(engine).noise_mix[voice] > 0.0f && SK_ENG_SV(engine).noise_source && SK_ENG_SV(engine).noise_source[voice] == 1) {
            osc_noise_step_ctx(engine, voice);
        }
    }
    return phase;
}

static inline float osc_sample_at_phase(skred_engine_t *engine, int voice, double phase, float phase_offset,
    uint64_t current_sample, int table_size, float wave_range_start,
    float wave_range_end, bool one_shot, float active_start, float active_end) {
    double final_phase;
    (void)current_sample;

    /* @stage osc_cz_phase_distort
     * @title            Casio CZ Cosine Phase Distortion
     * @scope            voice
     * @rate             sample
     * @phase            osc_eval
     * @reads            [SK_ENG_SV(engine).cz_mode[voice], SK_ENG_SV(engine).cz_distortion[voice], SK_ENG_SV(engine).cz_mod_osc[voice], SK_ENG_SV(engine).cz_mod_depth[voice], SK_ENG_SV(engine).cz_envelope[voice], SK_ENG_SV(engine).cz_env_depth[voice], SK_ENG_SV(engine).sample]
     * @writes           []
     * @configures       [c, C, ct, cd]
     * @consumes         [phase, current_sample, active_start, active_end]
     * @produces         [final_phase]
     * @depends          []
     * @branch           SK_ENG_SV(engine).cz_mode[voice] != 0
     */
    if (SK_ENG_SV(engine).cz_mode[voice]) {
      float amount = SK_ENG_SV(engine).cz_distortion[voice];
      int dv = SK_ENG_SV(engine).cz_mod_osc[voice];
      if (dv >= 0)
        amount += SK_ENG_SV(engine).sample[dv] * SK_ENG_SV(engine).cz_mod_depth[voice];
      if (SK_ENG_SV(engine).use_cz_envelope && SK_ENG_SV(engine).use_cz_envelope[voice])
        amount += (SK_ENG_SV(engine).cz_env_val[voice] * SK_ENG_SV(engine).env_velocity[voice]) *
          SK_ENG_SV(engine).cz_env_depth[voice];
      if (SK_ENG_SV(engine).cz_lfo_val)
        amount += SK_ENG_SV(engine).cz_lfo_val[voice];
      amount = fmaxf(-1.0f, fminf(1.0f, amount));
      final_phase = cz_phasor(SK_ENG_SV(engine).cz_mode[voice], (float)phase, amount,
        active_start, active_end);
    } else {
      final_phase = phase;
    }
    /* @end osc_cz_phase_distort */

    /* @stage osc_phase_mod_offset
     * @title            Frequency/Phase Modulation Offset Wrapping
     * @scope            voice
     * @rate             sample
     * @phase            osc_eval
     * @reads            []
     * @writes           []
     * @configures       [F, FF]
     * @consumes         [final_phase, phase_offset, wave_range_start, wave_range_end]
     * @produces         [final_phase]
     * @depends          [osc_cz_phase_distort]
     * @guard            phase_offset != 0.0f
     */
    /*
     * FF2 phase modulation changes only the wavetable lookup position. The
     * persistent oscillator phase continues at phase_inc, so bipolar
     * modulation and feedback do not pull the operator off pitch.
     * phase_offset is expressed in radians (the conventional FM index unit).
     */
    if (phase_offset != 0.0f) {
      const double span = (double)wave_range_end - (double)wave_range_start;
      double offset = (double)phase_offset * span / (double)FM_TWO_PI;
      final_phase = (double)wave_range_start +
        fmod(final_phase - (double)wave_range_start + offset, span);
      if (final_phase < (double)wave_range_start) final_phase += span;
    }
    /* @end osc_phase_mod_offset */

    /* @stage osc_polyblep_core
     * @title            PolyBLEP Band-Limited Procedural Oscillator
     * @scope            voice
     * @rate             sample
     * @phase            osc_eval
     * @reads            [SK_ENG_SV(engine).source_type[voice], SK_ENG_SV(engine).wave_table_index[voice], SK_ENG_SV(engine).phase_inc[voice], SK_ENG_SV(engine).pulse_width[voice], SK_ENG_SV(engine).use_pwm_envelope[voice], SK_ENG_SV(engine).pwm_envelope[voice], SK_ENG_SV(engine).pwm_env_depth[voice], SK_ENG_SV(engine).pwm_mod_osc[voice], SK_ENG_SV(engine).pwm_mod_depth[voice], SK_ENG_SV(engine).sample, SK_ENG_SV(engine).sample_r]
     * @writes           [SK_ENG_SV(engine).sample_r[voice]]
     * @configures       [pw, PW, pwt, pwd]
     * @consumes         [final_phase, table_size, current_sample]
     * @produces         [s, SK_ENG_SV(engine).sample_r[voice]]
     * @depends          [osc_phase_mod_offset]
     * @guard            SK_ENG_SV(engine).source_type && SK_ENG_SV(engine).source_type[voice] == OSC_SOURCE_POLYBLEP && table_size > 0
     */
    if (SK_ENG_SV(engine).source_type && SK_ENG_SV(engine).source_type[voice] == OSC_SOURCE_POLYBLEP && table_size > 0) {
        int w = SK_ENG_SV(engine).wave_table_index[voice];
        if (w == WAVE_TABLE_SQR || w == WAVE_TABLE_SAW_DOWN || w == WAVE_TABLE_SAW_UP ||
            w == WAVE_TABLE_TRI || w == WAVE_TABLE_COSINE || w == WAVE_TABLE_CENTERED_PULSE) {
            float p = (float)(final_phase / (double)table_size);
            while (p >= 1.0f) p -= 1.0f;
            while (p < 0.0f) p += 1.0f;
            float dt = fabsf(SK_ENG_SV(engine).phase_inc[voice]) / (float)table_size;
            if (dt <= 0.0f) dt = 1e-6f;
            float s = 0.0f;
            switch (w) {
                case WAVE_TABLE_SQR:
                case WAVE_TABLE_CENTERED_PULSE: {
                    float pwm = SK_ENG_SV(engine).pulse_width ? SK_ENG_SV(engine).pulse_width[voice] : 0.5f;
                    if (SK_ENG_SV(engine).use_pwm_envelope && SK_ENG_SV(engine).use_pwm_envelope[voice]) {
                        float env_val = SK_ENG_SV(engine).pwm_env_val[voice] * SK_ENG_SV(engine).env_velocity[voice];
                        pwm += env_val * SK_ENG_SV(engine).pwm_env_depth[voice];
                    }
                    if (SK_ENG_SV(engine).pwm_lfo_val) {
                        pwm += SK_ENG_SV(engine).pwm_lfo_val[voice];
                    }
                    if (SK_ENG_SV(engine).pwm_mod_osc && SK_ENG_SV(engine).pwm_mod_osc[voice] >= 0 && SK_ENG_SV(engine).sample) {
                        int mod_v = SK_ENG_SV(engine).pwm_mod_osc[voice];
                        pwm += SK_ENG_SV(engine).sample[mod_v] * SK_ENG_SV(engine).pwm_mod_depth[voice];
                    }
                    if (pwm < 0.01f) pwm = 0.01f;
                    if (pwm > 0.99f) pwm = 0.99f;
                    s = sk_polyblep_pulse(p, dt, pwm);
                    break;
                }
                case WAVE_TABLE_SAW_DOWN:
                    s = -sk_polyblep_saw(p, dt);
                    break;
                case WAVE_TABLE_SAW_UP:
                    s = sk_polyblep_saw(p, dt);
                    break;
                case WAVE_TABLE_TRI:
                    s = 2.0f * fabsf(2.0f * p - 1.0f) - 1.0f;
                    break;
                case WAVE_TABLE_COSINE:
                    s = cosf(6.28318530717958647692f * p);
                    break;
                default:
                    break;
            }
            if (SK_ENG_SV(engine).sample_r) SK_ENG_SV(engine).sample_r[voice] = s;
            return s;
        }
    }
    /* @end osc_polyblep_core */

    /* @stage osc_wavetable_lookup
     * @title            Wavetable Interpolation & Stereo Right Channel Lookup
     * @scope            voice
     * @rate             sample
     * @phase            osc_eval
     * @reads            [SK_ENG_SV(engine).interpolate[voice], SK_ENG_SV(engine).table[voice], SK_ENG_SV(engine).table_right[voice], SK_ENG_SV(engine).sample_r]
     * @writes           [SK_ENG_SV(engine).sample_r[voice]]
     * @configures       [w, int]
     * @consumes         [final_phase, wave_range_start, wave_range_end, one_shot]
     * @produces         [s_left, s_right, SK_ENG_SV(engine).sample_r[voice]]
     * @depends          [osc_phase_mod_offset]
     * @branch           SK_ENG_SV(engine).interpolate[voice]
     */
    if (!SK_ENG_SV(engine).table[voice]) {
        if (SK_ENG_SV(engine).sample_r) SK_ENG_SV(engine).sample_r[voice] = 0.0f;
        return 0.0f;
    }
    int idx = (int)final_phase;
    if (idx >= (int)wave_range_end) idx = (int)wave_range_end - 1;
    if (idx < (int)wave_range_start) idx = (int)wave_range_start;

    float s_left;
    float s_right;
    if (SK_ENG_SV(engine).interpolate[voice]) {
        float frac = (float)(final_phase - (double)idx);
        int next_idx = idx + 1;
        if (next_idx >= (int)wave_range_end)
            next_idx = one_shot ? (int)wave_range_end - 1 :
                (int)wave_range_start;
        float sample1 = SK_ENG_SV(engine).table[voice][idx];
        float sample2 = SK_ENG_SV(engine).table[voice][next_idx];
        s_left = sample1 + frac * (sample2 - sample1);
        if (SK_ENG_SV(engine).table_right && SK_ENG_SV(engine).table_right[voice]) {
            float r1 = SK_ENG_SV(engine).table_right[voice][idx];
            float r2 = SK_ENG_SV(engine).table_right[voice][next_idx];
            s_right = r1 + frac * (r2 - r1);
        } else {
            s_right = s_left;
        }
    } else {
        s_left = SK_ENG_SV(engine).table[voice][idx];
        if (SK_ENG_SV(engine).table_right && SK_ENG_SV(engine).table_right[voice]) {
            s_right = SK_ENG_SV(engine).table_right[voice][idx];
        } else {
            s_right = s_left;
        }
    }
    if (SK_ENG_SV(engine).sample_r) SK_ENG_SV(engine).sample_r[voice] = s_right;
    return s_left;
    /* @end osc_wavetable_lookup */
}

float osc_next_at(skred_engine_t *engine, int voice, float phase_inc, float phase_offset,
    uint64_t current_sample) {
    if (SK_ENG_SV(engine).finished[voice]) return 0.0f;
    if (SK_ENG_SV(engine).paused && SK_ENG_SV(engine).paused[voice]) {
        double phase = SK_ENG_SV(engine).phase[voice];
        float s = osc_sample_at_phase(engine, voice, phase, phase_offset, current_sample,
            SK_ENG_SV(engine).table_size[voice], 0.0f, (float)SK_ENG_SV(engine).table_size[voice], SK_ENG_SV(engine).one_shot[voice],
            SK_ENG_SV(engine).loop_start_f[voice], SK_ENG_SV(engine).loop_end_f[voice]);
        return s;
    }

    if (SK_ENG_SV(engine).playback_class[voice] == OSC_PLAYBACK_CYCLE_SIMPLE) {
        double phase = osc_cycle_phase_next(engine, voice, phase_inc);
        if (!isfinite(phase)) {
            SK_ENG_SV(engine).phase[voice] = 0.0;
            return 0.0f;
        }
        SK_ENG_SV(engine).phase[voice] = phase;
        float s = osc_sample_at_phase(engine, voice, phase, phase_offset, current_sample,
            SK_ENG_SV(engine).table_size[voice], 0.0f, (float)SK_ENG_SV(engine).table_size[voice], false,
            0.0f, (float)SK_ENG_SV(engine).table_size[voice]);
        if (SK_ENG_SV(engine).sync_blep[voice] != 0.0f) {
            s += SK_ENG_SV(engine).sync_blep[voice];
            if (SK_ENG_SV(engine).sample_r) SK_ENG_SV(engine).sample_r[voice] += SK_ENG_SV(engine).sync_blep[voice];
            SK_ENG_SV(engine).sync_blep[voice] = 0.0f;
        }
        return s;
    }

    const int table_size = SK_ENG_SV(engine).table_size[voice];
    const bool one_shot = SK_ENG_SV(engine).one_shot[voice];
    const bool loop_active = SK_ENG_SV(engine).loop_active[voice];
    const float wave_range_start = SK_ENG_SV(engine).wave_range_start_f[voice];
    const float wave_range_end = SK_ENG_SV(engine).wave_range_end_f[voice];
    
    const bool pingpong = SK_ENG_SV(engine).direction[voice] == 2;
    bool pingpong_reverse = pingpong && SK_ENG_SV(engine).pingpong_reverse[voice];
    double phase_step = phase_inc;
    if (pingpong) phase_step = pingpong_reverse ? -fabs(phase_step) : fabs(phase_step);
    else if (SK_ENG_SV(engine).direction[voice]) phase_step = -phase_step;
    bool reverse_step = phase_step < 0.0;

    double phase = SK_ENG_SV(engine).phase[voice] + phase_step;
    
    if (!isfinite(phase)) {
        SK_ENG_SV(engine).phase[voice] = wave_range_start;
        SK_ENG_SV(engine).finished[voice] = one_shot;
        return 0.0f;
    }
    
    // Get loop boundaries (precomputed if available)
    const bool valid_loop = loop_active && SK_ENG_SV(engine).loop_valid[voice];
    const double loop_start = valid_loop ? (double)SK_ENG_SV(engine).loop_start_f[voice] : (double)wave_range_start;
    const double loop_end = valid_loop ? (double)SK_ENG_SV(engine).loop_end_f[voice] : (double)wave_range_end;
    const double loop_length = valid_loop ? (double)SK_ENG_SV(engine).loop_length[voice] : (double)(wave_range_end - wave_range_start);

    bool sync_wrap = false;   /* oscillator completed a cycle this sample */
    double wrap_fraction = 0.0;

    // Wrap phase
    if (!one_shot) {
        if (pingpong && loop_length > 0.0 && (phase >= loop_end || phase < loop_start)) {
            double offset = fmod(phase - loop_start, loop_length * 2.0);
            if (offset < 0.0) offset += loop_length * 2.0;
            if (offset >= loop_length) {
                phase = loop_end - (offset - loop_length);
                SK_ENG_SV(engine).pingpong_reverse[voice] = 1;
            } else {
                phase = loop_start + offset;
                SK_ENG_SV(engine).pingpong_reverse[voice] = 0;
            }
        } else if (phase >= loop_end) {
            double excess = phase - loop_end;
            phase = loop_start + fmod(excess, loop_length);
            sync_wrap = true;
            wrap_fraction = (fabs(phase_step) > 0.0) ? (fmod(excess, loop_length) / fabs(phase_step)) : 0.0;
        } else if (phase < loop_start) {
            double excess = loop_start - phase;
            phase = loop_end - fmod(excess, loop_length);
            sync_wrap = true;
            wrap_fraction = (fabs(phase_step) > 0.0) ? (fmod(excess, loop_length) / fabs(phase_step)) : 0.0;
        }
    } else if (pingpong && loop_active &&
               ((!reverse_step && phase >= loop_end) ||
                (reverse_step && phase < loop_start))) {
        int guard = 32;
        while (guard-- > 0 &&
               ((!reverse_step && phase >= loop_end) ||
                (reverse_step && phase < loop_start))) {
            if (SK_ENG_SV(engine).loop_stop_requested[voice]) {
                SK_ENG_SV(engine).loop_active[voice] = 0;
                SK_ENG_SV(engine).loop_stop_requested[voice] = 0;
                SK_ENG_SV(engine).loop_release_tail[voice] = 0;
                if (!reverse_step && phase >= (double)wave_range_end) {
                    phase = (double)wave_range_end - 1e-6;
                    SK_ENG_SV(engine).finished[voice] = 1;
                } else if (reverse_step && phase < (double)wave_range_start) {
                    phase = (double)wave_range_start;
                    SK_ENG_SV(engine).finished[voice] = 1;
                }
                break;
            }
            if (SK_ENG_SV(engine).loop_bounded[voice] && SK_ENG_SV(engine).loop_remaining[voice] <= 0) {
                SK_ENG_SV(engine).loop_active[voice] = 0;
                SK_ENG_SV(engine).loop_stop_requested[voice] = 0;
                SK_ENG_SV(engine).loop_release_tail[voice] = 1;
                SK_ENG_SV(engine).loop_ended[voice] = 1;
                if (!reverse_step && phase >= (double)wave_range_end) {
                    phase = (double)wave_range_end - 1e-6;
                    SK_ENG_SV(engine).finished[voice] = 1;
                } else if (reverse_step && phase < (double)wave_range_start) {
                    phase = (double)wave_range_start;
                    SK_ENG_SV(engine).finished[voice] = 1;
                }
                break;
            }
            if (SK_ENG_SV(engine).loop_bounded[voice]) SK_ENG_SV(engine).loop_remaining[voice]--;
            if (!reverse_step) {
                phase = loop_end - (phase - loop_end);
                SK_ENG_SV(engine).pingpong_reverse[voice] = 1;
            } else {
                phase = loop_start + (loop_start - phase);
                SK_ENG_SV(engine).pingpong_reverse[voice] = 0;
            }
            pingpong_reverse = SK_ENG_SV(engine).pingpong_reverse[voice] != 0;
            phase_step = pingpong_reverse ? -fabs(phase_step) : fabs(phase_step);
            reverse_step = phase_step < 0.0;
        }
    } else if (!reverse_step && phase >= loop_end) {
        if (!loop_active) {
            phase = loop_end - 1e-6;
            SK_ENG_SV(engine).finished[voice] = 1;
        } else if (SK_ENG_SV(engine).loop_stop_requested[voice]) {
            SK_ENG_SV(engine).loop_active[voice] = 0;
            SK_ENG_SV(engine).loop_stop_requested[voice] = 0;
            SK_ENG_SV(engine).loop_release_tail[voice] = 0;
            if (phase >= (double)wave_range_end) {
                phase = (double)wave_range_end - 1e-6;
                SK_ENG_SV(engine).finished[voice] = 1;
            }
        } else if (SK_ENG_SV(engine).loop_bounded[voice]) {
            int crossings = osc_loop_crossings(phase - loop_end, loop_length);
            int wraps = crossings < SK_ENG_SV(engine).loop_remaining[voice] ?
                crossings : SK_ENG_SV(engine).loop_remaining[voice];
            phase -= (double)wraps * loop_length;
            SK_ENG_SV(engine).loop_remaining[voice] -= wraps;
            if (wraps > 0) sync_wrap = true;
            if (wraps < crossings) {
                SK_ENG_SV(engine).loop_active[voice] = 0;
                SK_ENG_SV(engine).loop_stop_requested[voice] = 0;
                SK_ENG_SV(engine).loop_release_tail[voice] = 1;
                SK_ENG_SV(engine).loop_ended[voice] = 1;
                if (phase >= (double)wave_range_end) {
                    phase = (double)wave_range_end - 1e-6;
                    SK_ENG_SV(engine).finished[voice] = 1;
                }
            }
        } else {
            double excess = phase - loop_start;
            phase = loop_start + fmod(excess, loop_length);
            sync_wrap = true;
            wrap_fraction = (fabs(phase_step) > 0.0) ? (fmod(excess, loop_length) / fabs(phase_step)) : 0.0;
        }
    } else if (reverse_step && phase < loop_start) {
        if (!loop_active) {
            phase = loop_start;
            SK_ENG_SV(engine).finished[voice] = 1;
        } else if (SK_ENG_SV(engine).loop_stop_requested[voice]) {
            SK_ENG_SV(engine).loop_active[voice] = 0;
            SK_ENG_SV(engine).loop_stop_requested[voice] = 0;
            SK_ENG_SV(engine).loop_release_tail[voice] = 0;
            if (phase < (double)wave_range_start) {
                phase = (double)wave_range_start;
                SK_ENG_SV(engine).finished[voice] = 1;
            }
        } else if (SK_ENG_SV(engine).loop_bounded[voice]) {
            int crossings = osc_loop_crossings(loop_start - phase, loop_length);
            int wraps = crossings < SK_ENG_SV(engine).loop_remaining[voice] ?
                crossings : SK_ENG_SV(engine).loop_remaining[voice];
            phase += (double)wraps * loop_length;
            SK_ENG_SV(engine).loop_remaining[voice] -= wraps;
            if (wraps > 0) {
                sync_wrap = true;
                wrap_fraction = 0.0;
            }
            if (wraps < crossings) {
                SK_ENG_SV(engine).loop_active[voice] = 0;
                SK_ENG_SV(engine).loop_stop_requested[voice] = 0;
                SK_ENG_SV(engine).loop_release_tail[voice] = 1;
                SK_ENG_SV(engine).loop_ended[voice] = 1;
                if (phase < (double)wave_range_start) {
                    phase = (double)wave_range_start;
                    SK_ENG_SV(engine).finished[voice] = 1;
                }
            }
        } else {
            double excess = loop_end - phase;
            phase = loop_end - fmod(excess, loop_length);
            sync_wrap = true;
            wrap_fraction = (fabs(phase_step) > 0.0) ? (fmod(excess, loop_length) / fabs(phase_step)) : 0.0;
        }
    }
    
    double old_phase = SK_ENG_SV(engine).phase[voice];
    if (sync_wrap) {
        osc_hard_sync_fire_ctx(engine, voice, wrap_fraction);
        if (SK_ENG_SV(engine).noise_mix && SK_ENG_SV(engine).noise_mix[voice] > 0.0f && SK_ENG_SV(engine).noise_source && SK_ENG_SV(engine).noise_source[voice] == 1) {
            osc_noise_step_ctx(engine, voice);
        }
    }
    SK_ENG_SV(engine).phase[voice] = phase;

    int wave = SK_ENG_SV(engine).wave_table_index[voice];
    if (SK_ENG_SW(engine).num_cues && SK_ENG_SW(engine).num_cues[wave] > 0 && SK_ENG_SW(engine).cues && SK_ENG_SW(engine).cues[wave]) {
        int n_cues = SK_ENG_SW(engine).num_cues[wave];
        const sk_cue_t *cues = SK_ENG_SW(engine).cues[wave];
        int cursor = (SK_ENG_SV(engine).cue_cursor ? SK_ENG_SV(engine).cue_cursor[voice] : 0);
        if (cursor < 0) cursor = 0;
        while (cursor < n_cues) {
            uint32_t c_start = cues[cursor].start;
            if (old_phase < (double)c_start && phase >= (double)c_start) {
                synth_emit_cue_event(current_sample, voice, wave, cursor,
                                     c_start, cues[cursor].end, cues[cursor].type);
                cursor++;
            } else if (phase < (double)c_start) {
                break;
            } else {
                cursor++;
            }
        }
        if (sync_wrap || phase < old_phase) {
            cursor = 0;
            while (cursor < n_cues && cues[cursor].start < (uint32_t)phase) cursor++;
        }
        if (SK_ENG_SV(engine).cue_cursor) SK_ENG_SV(engine).cue_cursor[voice] = cursor;
    }
    float s = osc_sample_at_phase(engine, voice, phase, phase_offset, current_sample,
        table_size, wave_range_start, wave_range_end, one_shot,
        (float)loop_start, (float)loop_end);
    if (SK_ENG_SV(engine).sync_blep[voice] != 0.0f) {
        s += SK_ENG_SV(engine).sync_blep[voice];
        if (SK_ENG_SV(engine).sample_r) SK_ENG_SV(engine).sample_r[voice] += SK_ENG_SV(engine).sync_blep[voice];
        SK_ENG_SV(engine).sync_blep[voice] = 0.0f;
    }
    return s;
}

float osc_next(skred_engine_t *engine, int voice, float phase_inc) {
    return osc_next_at(engine, voice, phase_inc, 0.0f, SAMPLE_COUNT_GET());
}

void osc_set_wave_table_index(skred_engine_t *engine, int voice, int wave) {
  // if we were using a r/w wave table, adjust ref count
  int old = SK_ENG_SV(engine).wave_table_index[voice];
  // old == -1 means voice was never assigned a wave table yet (e.g. first
  // call from voice_reset).  Guard before indexing to avoid SK_ENG_SW(engine).readonly[-1].
  if (old != wave) {
    if (old >= 0 && SK_ENG_SW(engine).refcount) SK_ENG_SW(engine).refcount[old]--;
    if (wave >= 0 && SK_ENG_SW(engine).refcount) SK_ENG_SW(engine).refcount[wave]++;
  }

  if (wave >= WAVE_TABLE_CAP_1 && wave <= WAVE_TABLE_CAP_2) {
    SK_ENG_SV(engine).wave_table_index[voice] = wave;
    if (SK_ENG_SV(engine).source_type) SK_ENG_SV(engine).source_type[voice] = OSC_SOURCE_CAPTURE;
    SK_ENG_SV(engine).finished[voice] = 0;
    SK_ENG_SV(engine).table[voice] = NULL;
    if (SK_ENG_SV(engine).table_right) SK_ENG_SV(engine).table_right[voice] = NULL;
    return;
  }
  if (wave >= WAVE_TABLE_SILENCE && wave <= WAVE_TABLE_CONTROL) {
    SK_ENG_SV(engine).wave_table_index[voice] = wave;
    if (SK_ENG_SV(engine).source_type) SK_ENG_SV(engine).source_type[voice] = OSC_SOURCE_UTILITY;
    SK_ENG_SV(engine).finished[voice] = 0;
    SK_ENG_SV(engine).table[voice] = NULL;
    if (SK_ENG_SV(engine).table_right) SK_ENG_SV(engine).table_right[voice] = NULL;
    return;
  }
  if (wave == WAVE_TABLE_NOISE || wave == WAVE_TABLE_NOISE_ALT) {
    SK_ENG_SV(engine).wave_table_index[voice] = wave;
    if (SK_ENG_SV(engine).source_type) SK_ENG_SV(engine).source_type[voice] = OSC_SOURCE_NOISE;
    SK_ENG_SV(engine).finished[voice] = 0;
    SK_ENG_SV(engine).table[voice] = NULL;
    if (SK_ENG_SV(engine).table_right) SK_ENG_SV(engine).table_right[voice] = NULL;
    return;
  }
  if ((wave >= WAVE_TABLE_SQR && wave <= WAVE_TABLE_TRI) ||
      wave == WAVE_TABLE_COSINE || wave == WAVE_TABLE_CENTERED_PULSE) {
    SK_ENG_SV(engine).wave_table_index[voice] = wave;
    if (SK_ENG_SV(engine).source_type) SK_ENG_SV(engine).source_type[voice] = OSC_SOURCE_POLYBLEP;
    SK_ENG_SV(engine).finished[voice] = 0;
    SK_ENG_SV(engine).table[voice] = NULL;
    if (SK_ENG_SV(engine).table_right) SK_ENG_SV(engine).table_right[voice] = NULL;
    SK_ENG_SV(engine).table_rate[voice] = (float)SK_ENG_SR(engine);
    SK_ENG_SV(engine).table_size[voice] = SIZE_SINE;
    SK_ENG_SV(engine).table_size_rate[voice] = (float)SIZE_SINE / (float)SK_ENG_SR(engine);
    SK_ENG_SV(engine).one_shot[voice] = 0;
    SK_ENG_SV(engine).loop_override[voice] = 0;
    SK_ENG_SV(engine).wave_range_override[voice] = 0;
    SK_ENG_SV(engine).wave_range_start[voice] = 0;
    SK_ENG_SV(engine).wave_range_end[voice]   = SIZE_SINE;
    SK_ENG_SV(engine).wave_range_start_f[voice] = 0.0f;
    SK_ENG_SV(engine).wave_range_end_f[voice]   = (float)SIZE_SINE;
    SK_ENG_SV(engine).loop_start[voice] = 0;
    SK_ENG_SV(engine).loop_enabled[voice] = 1;
    SK_ENG_SV(engine).loop_active[voice] = 1;
    SK_ENG_SV(engine).loop_bounded[voice] = 0;
    SK_ENG_SV(engine).loop_remaining[voice] = 0;
    SK_ENG_SV(engine).loop_stop_requested[voice] = 0;
    SK_ENG_SV(engine).loop_release_tail[voice] = 0;
    SK_ENG_SV(engine).loop_ended[voice] = 0;
    SK_ENG_SV(engine).loop_valid[voice] = 1;
    SK_ENG_SV(engine).loop_start_f[voice] = 0.0f;
    SK_ENG_SV(engine).loop_end_f[voice] = (float)SIZE_SINE;
    SK_ENG_SV(engine).loop_length[voice] = (float)SIZE_SINE;
    SK_ENG_SV(engine).phase_inc[voice] = osc_get_phase_inc(engine, voice, SK_ENG_SV(engine).freq[voice]);
    return;
  }

  if (SK_ENG_SW(engine).data[wave] && SK_ENG_SW(engine).size[wave] && SK_ENG_SW(engine).rate[wave] > 0.0) {
    SK_ENG_SV(engine).wave_table_index[voice] = wave;
    if (SK_ENG_SV(engine).source_type) {
      if ((wave >= WAVE_TABLE_SQR && wave <= WAVE_TABLE_TRI) || wave == WAVE_TABLE_CENTERED_PULSE) {
        SK_ENG_SV(engine).source_type[voice] = OSC_SOURCE_POLYBLEP;
      } else if (SK_ENG_SW(engine).one_shot[wave] || (wave >= WAVE_TABLE_DRUM_01 && wave <= WAVE_TABLE_DRUM_18) || wave >= EXT_SAMPLE_000) {
        SK_ENG_SV(engine).source_type[voice] = OSC_SOURCE_SAMPLE;
      } else {
        SK_ENG_SV(engine).source_type[voice] = OSC_SOURCE_WAVETABLE;
      }
    }
    int update_freq = 0;
    if (SK_ENG_SW(engine).one_shot[wave]) SK_ENG_SV(engine).finished[voice] = 1;
    else SK_ENG_SV(engine).finished[voice] = 0;
    if (
      SK_ENG_SV(engine).table_rate[voice] != SK_ENG_SW(engine).rate[wave] ||
      SK_ENG_SV(engine).table_size[voice] != SK_ENG_SW(engine).size[wave]
      ) update_freq = 1;
    SK_ENG_SV(engine).table_rate[voice] = SK_ENG_SW(engine).rate[wave];
    SK_ENG_SV(engine).table_size[voice] = SK_ENG_SW(engine).size[wave];
    SK_ENG_SV(engine).table_size_rate[voice] = (float)SK_ENG_SV(engine).table_size[voice] / (float)SK_ENG_SR(engine);
    int pair = SK_ENG_SV(engine).channel_pair ? SK_ENG_SV(engine).channel_pair[voice] : 0;
    int ch_left = pair * 2;
    int ch_right = pair * 2 + 1;
    if (SK_ENG_SW(engine).channels_data && SK_ENG_SW(engine).channels_data[wave] && ch_right < SK_ENG_SW(engine).channels[wave]) {
      SK_ENG_SV(engine).table[voice] = SK_ENG_SW(engine).channels_data[wave][ch_left];
      if (SK_ENG_SV(engine).table_right) SK_ENG_SV(engine).table_right[voice] = SK_ENG_SW(engine).channels_data[wave][ch_right];
    } else if (SK_ENG_SW(engine).data_right && SK_ENG_SW(engine).channels && SK_ENG_SW(engine).channels[wave] == 2 && pair == 0) {
      SK_ENG_SV(engine).table[voice] = SK_ENG_SW(engine).data[wave];
      if (SK_ENG_SV(engine).table_right) SK_ENG_SV(engine).table_right[voice] = SK_ENG_SW(engine).data_right[wave];
    } else {
      SK_ENG_SV(engine).table[voice] = SK_ENG_SW(engine).data[wave];
      if (SK_ENG_SV(engine).table_right) SK_ENG_SV(engine).table_right[voice] = NULL;
    }
    SK_ENG_SV(engine).one_shot[voice] = SK_ENG_SW(engine).one_shot[wave];
    SK_ENG_SV(engine).loop_override[voice] = 0;
    SK_ENG_SV(engine).wave_range_override[voice] = 0;
    SK_ENG_SV(engine).wave_range_start[voice] = 0;
    SK_ENG_SV(engine).wave_range_end[voice]   = SK_ENG_SV(engine).table_size[voice];
    SK_ENG_SV(engine).wave_range_start_f[voice] = 0.0f;
    SK_ENG_SV(engine).wave_range_end_f[voice]   = (float)SK_ENG_SV(engine).table_size[voice];
    SK_ENG_SV(engine).loop_start[voice] = SK_ENG_SW(engine).loop_start[wave];
    SK_ENG_SV(engine).loop_enabled[voice] = SK_ENG_SW(engine).loop_enabled[wave];
    SK_ENG_SV(engine).loop_active[voice] = SK_ENG_SV(engine).loop_enabled[voice];
    SK_ENG_SV(engine).loop_bounded[voice] = SK_ENG_SV(engine).loop_count[voice] > 0;
    SK_ENG_SV(engine).loop_remaining[voice] = SK_ENG_SV(engine).loop_count[voice];
    SK_ENG_SV(engine).loop_stop_requested[voice] = 0;
    SK_ENG_SV(engine).loop_release_tail[voice] = 0;
    SK_ENG_SV(engine).loop_ended[voice] = 0;
    SK_ENG_SV(engine).loop_end[voice] = SK_ENG_SW(engine).loop_end[wave];
    SK_ENG_SV(engine).midi_note[voice] = SK_ENG_SW(engine).midi_note[wave];
    SK_ENG_SV(engine).offset_hz[voice] = SK_ENG_SW(engine).offset_hz[wave];
    SK_ENG_SV(engine).direction[voice] = SK_ENG_SW(engine).direction[wave];
    //
    int start = SK_ENG_SV(engine).loop_start[voice];
    int end = SK_ENG_SV(engine).loop_end[voice];
    SK_ENG_SV(engine).loop_start_f[voice] = (float)start;
    SK_ENG_SV(engine).loop_end_f[voice] = (float)end;
    if (end > start) {
      SK_ENG_SV(engine).loop_valid[voice] = 1;
      SK_ENG_SV(engine).loop_length[voice] = (float)(end - start);
    } else {
      SK_ENG_SV(engine).loop_valid[voice] = 0;
      SK_ENG_SV(engine).loop_length[voice] = (float)SK_ENG_SV(engine).table_size[voice];
    }
    if (update_freq) {
      osc_set_freq(engine, voice, SK_ENG_SV(engine).freq[voice]);
    }
    osc_update_wavetable_mip_ctx(engine, voice);
    osc_reclassify(engine, voice);
  }
}

static void voice_loop_points_apply(skred_engine_t *engine, int voice, int start, int end);

static void voice_wave_range_apply(skred_engine_t *engine, int voice, int start, int end) {
  SK_ENG_SV(engine).wave_range_start[voice] = start;
  SK_ENG_SV(engine).wave_range_end[voice]   = end;
  SK_ENG_SV(engine).wave_range_start_f[voice] = (float)start;
  SK_ENG_SV(engine).wave_range_end_f[voice]   = (float)end;
}

int voice_wave_range_set_ctx(skred_engine_t *engine, int voice, int start, int end) {
    if (!engine) engine = &skred_global_engine;
    if (sk_voice_invalid(engine, voice) || SK_ENG_SV(engine).table_size[voice] < 2 ||
        start < 0 || end <= start || end > SK_ENG_SV(engine).table_size[voice]) {
        return SYNTH_INVALID_VOICE;
    }
    voice_wave_range_apply(engine, voice, start, end);
    if (SK_ENG_SV(engine).loop_start[voice] < start || SK_ENG_SV(engine).loop_end[voice] > end ||
        SK_ENG_SV(engine).loop_end[voice] <= SK_ENG_SV(engine).loop_start[voice]) {
      voice_loop_points_apply(engine, voice, start, end);
    }
    SK_ENG_SV(engine).wave_range_override[voice] = 1;
    synth_grain_voice_reset_ctx(engine, voice);
    osc_reclassify(engine, voice);
    return 0;
}

int voice_wave_range_set(int voice, int start, int end) {
    return voice_wave_range_set_ctx(&skred_global_engine, voice, start, end);
}

int voice_wave_range_reset_ctx(skred_engine_t *engine, int voice) {
    if (!engine) engine = &skred_global_engine;
    if (sk_voice_invalid(engine, voice)) return SYNTH_INVALID_VOICE;
    voice_wave_range_apply(engine, voice, 0, SK_ENG_SV(engine).table_size[voice]);
    SK_ENG_SV(engine).wave_range_override[voice] = 0;
    synth_grain_voice_reset_ctx(engine, voice);
    osc_reclassify(engine, voice);
    return 0;
}

int voice_wave_range_reset(int voice) {
    return voice_wave_range_reset_ctx(&skred_global_engine, voice);
}

static void voice_loop_points_apply(skred_engine_t *engine, int voice, int start, int end) {
  SK_ENG_SV(engine).loop_start[voice] = start;
  SK_ENG_SV(engine).loop_end[voice] = end;
  SK_ENG_SV(engine).loop_start_f[voice] = (float)start;
  SK_ENG_SV(engine).loop_end_f[voice] = (float)end;
  if (end > start) {
    SK_ENG_SV(engine).loop_valid[voice] = 1;
    SK_ENG_SV(engine).loop_length[voice] = end - start;
  } else {
    SK_ENG_SV(engine).loop_valid[voice] = 0;
    SK_ENG_SV(engine).loop_length[voice] = SK_ENG_SV(engine).wave_range_end[voice] - SK_ENG_SV(engine).wave_range_start[voice];
  }
}

static void voice_loop_points_apply_default(skred_engine_t *engine, int voice, int start, int end) {
  if (start < SK_ENG_SV(engine).wave_range_start[voice] || end <= start ||
      end > SK_ENG_SV(engine).wave_range_end[voice]) {
    start = SK_ENG_SV(engine).wave_range_start[voice];
    end = SK_ENG_SV(engine).wave_range_end[voice];
  }
  voice_loop_points_apply(engine, voice, start, end);
}

int voice_loop_points_set_ctx(skred_engine_t *engine, int voice, int start, int end) {
  if (!engine) engine = &skred_global_engine;
  if (sk_voice_invalid(engine, voice) || SK_ENG_SV(engine).table_size[voice] < 2 ||
      start < SK_ENG_SV(engine).wave_range_start[voice] || end <= start ||
      end > SK_ENG_SV(engine).wave_range_end[voice]) {
    return SYNTH_INVALID_VOICE;
  }
  voice_loop_points_apply(engine, voice, start, end);
  SK_ENG_SV(engine).loop_override[voice] = 1;
  osc_reclassify(engine, voice);
  return 0;
}

int voice_loop_points_set(int voice, int start, int end) {
  return voice_loop_points_set_ctx(&skred_global_engine, voice, start, end);
}

int voice_loop_points_reset_ctx(skred_engine_t *engine, int voice) {
  if (!engine) engine = &skred_global_engine;
  if (sk_voice_invalid(engine, voice)) return SYNTH_INVALID_VOICE;
  int wave = SK_ENG_SV(engine).wave_table_index[voice];
  if (sk_wave_invalid(engine, wave) || !SK_ENG_SW(engine).data[wave])
    return SYNTH_INVALID_VOICE;
  voice_loop_points_apply_default(engine, voice, SK_ENG_SW(engine).loop_start[wave], SK_ENG_SW(engine).loop_end[wave]);
  SK_ENG_SV(engine).loop_override[voice] = 0;
  osc_reclassify(engine, voice);
  return 0;
}

int voice_loop_points_reset(int voice) {
  return voice_loop_points_reset_ctx(&skred_global_engine, voice);
}

int wave_loop_points_set_ctx(skred_engine_t *engine, int wave, int start, int end) {
  if (!engine) engine = &skred_global_engine;
  if (sk_wave_invalid(engine, wave) || !SK_ENG_SW(engine).data[wave] ||
      SK_ENG_SW(engine).size[wave] < 2 || start < 0 || end <= start ||
      end > SK_ENG_SW(engine).size[wave]) {
    return -1;
  }
  SK_ENG_SW(engine).loop_start[wave] = start;
  SK_ENG_SW(engine).loop_end[wave] = end;
  for (int voice = 0; voice < SK_ENG_CFG_C(engine).voice_max; voice++) {
    if (SK_ENG_SV(engine).wave_table_index[voice] == wave && !SK_ENG_SV(engine).loop_override[voice])
      voice_loop_points_apply_default(engine, voice, start, end);
  }
  return 0;
}

int wave_loop_points_set(int wave, int start, int end) {
  return wave_loop_points_set_ctx(&skred_global_engine, wave, start, end);
}

void osc_trigger(skred_engine_t *engine, int voice) {
    SK_ENG_SV(engine).finished[voice] = 0;
    if (SK_ENG_SV(engine).paused) SK_ENG_SV(engine).paused[voice] = 0;
    if (SK_ENG_SV(engine).pause_gain) SK_ENG_SV(engine).pause_gain[voice] = 1.0f;
    if (SK_ENG_SV(engine).cue_cursor) SK_ENG_SV(engine).cue_cursor[voice] = 0;
    SK_ENG_SV(engine).loop_active[voice] = SK_ENG_SV(engine).loop_enabled[voice];
    SK_ENG_SV(engine).loop_bounded[voice] = SK_ENG_SV(engine).loop_count[voice] > 0;
    SK_ENG_SV(engine).loop_remaining[voice] = SK_ENG_SV(engine).loop_count[voice];
    SK_ENG_SV(engine).loop_stop_requested[voice] = 0;
    SK_ENG_SV(engine).loop_release_tail[voice] = 0;
    SK_ENG_SV(engine).loop_ended[voice] = 0;
    SK_ENG_SV(engine).pingpong_reverse[voice] = SK_ENG_SV(engine).direction[voice] == 1;
    osc_update_wavetable_mip_ctx(engine, voice);
    osc_reclassify(engine, voice);
    
    if (SK_ENG_SV(engine).one_shot[voice]) {
        if (SK_ENG_SV(engine).direction[voice] == 1) {
            SK_ENG_SV(engine).phase[voice] = (double)SK_ENG_SV(engine).wave_range_end_f[voice] - 1e-6;
        } else {
            SK_ENG_SV(engine).phase[voice] = (double)SK_ENG_SV(engine).wave_range_start_f[voice];
        }
    } else {
        // Preserve direction, but start at appropriate boundary
        if (SK_ENG_SV(engine).direction[voice] == 1) {
            // Backward playback: start at loop end
            SK_ENG_SV(engine).phase[voice] = SK_ENG_SV(engine).loop_active[voice]
                ? (double)SK_ENG_SV(engine).loop_end[voice] - 1e-6  // or SK_ENG_SV(engine).loop_end_f[voice]
                : (double)SK_ENG_SV(engine).wave_range_end_f[voice] - 1e-6;
        } else {
            // Forward playback: start at loop start
            SK_ENG_SV(engine).phase[voice] = SK_ENG_SV(engine).loop_active[voice]
                ? (double)SK_ENG_SV(engine).loop_start[voice]  // or SK_ENG_SV(engine).loop_start_f[voice]
                : (double)SK_ENG_SV(engine).wave_range_start_f[voice];
        }
    }
    if (SK_ENG_SV(engine).wave_table_index[voice] == WAVE_TABLE_NOISE) {
        if (SK_ENG_SV(engine).noise_lfsr[voice] == 0) {
            SK_ENG_SV(engine).noise_lfsr[voice] = (SK_ENG_SV(engine).noise_type[voice] == 0) ? 0x7FFFFF : 1;
        }
        osc_noise_step_ctx(engine, voice);
    }
}

float quantize_bits_curve(float v, int bits, int curve, uint64_t *rng) {
  return sk_quantize_bits_curve(v, bits, curve, rng);
}

int osc_noise_set_type_ctx(skred_engine_t *engine, int voice, int type) {
    if (!engine) engine = &skred_global_engine;
    if (sk_voice_invalid(engine, voice) || type < 0 || type > 7) return -1;
    SK_ENG_SV(engine).noise_type[voice] = type;
    sk_lfsr_noise_t n;
    sk_lfsr_noise_init(&n, type);
    SK_ENG_SV(engine).noise_bits[voice] = n.bits;
    SK_ENG_SV(engine).noise_tap[voice] = n.tap;
    SK_ENG_SV(engine).noise_dac[voice] = n.dac;
    if (SK_ENG_SV(engine).noise_lfsr[voice] == 0) {
        SK_ENG_SV(engine).noise_lfsr[voice] = (int)n.lfsr;
    }
    return 0;
}

int osc_noise_set_type(int voice, int type) {
    return osc_noise_set_type_ctx(&skred_global_engine, voice, type);
}

int osc_noise_set_custom_ctx(skred_engine_t *engine, int voice, int bits, int tap, int dac) {
    if (!engine) engine = &skred_global_engine;
    if (sk_voice_invalid(engine, voice)) return -1;
    sk_lfsr_noise_t n;
    n.lfsr = (uint32_t)SK_ENG_SV(engine).noise_lfsr[voice];
    sk_lfsr_noise_set_custom(&n, bits, tap, dac);
    SK_ENG_SV(engine).noise_type[voice] = n.type;
    SK_ENG_SV(engine).noise_bits[voice] = n.bits;
    SK_ENG_SV(engine).noise_tap[voice] = n.tap;
    SK_ENG_SV(engine).noise_dac[voice] = n.dac;
    if (SK_ENG_SV(engine).noise_lfsr[voice] == 0) {
        SK_ENG_SV(engine).noise_lfsr[voice] = (int)n.lfsr;
    }
    return 0;
}

int osc_noise_set_custom(int voice, int bits, int tap, int dac) {
    return osc_noise_set_custom_ctx(&skred_global_engine, voice, bits, tap, dac);
}

void osc_noise_step_ctx(skred_engine_t *engine, int voice) {
    if (!engine) engine = &skred_global_engine;
    sk_lfsr_noise_t n;
    n.lfsr = (uint32_t)SK_ENG_SV(engine).noise_lfsr[voice];
    n.type = SK_ENG_SV(engine).noise_type[voice];
    n.bits = SK_ENG_SV(engine).noise_bits[voice];
    n.tap = SK_ENG_SV(engine).noise_tap[voice];
    n.dac = SK_ENG_SV(engine).noise_dac[voice];

    SK_ENG_SV(engine).noise_sample[voice] = sk_lfsr_noise_step(&n);
    SK_ENG_SV(engine).noise_lfsr[voice] = (int)n.lfsr;
}

void osc_noise_step(int voice) {
    osc_noise_step_ctx(&skred_global_engine, voice);
}

