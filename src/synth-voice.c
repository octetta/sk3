/*
 * @module       synth-voice
 * @title        Per-Voice Parameter Setters, Copy, Reset, and Formatting
 * @state        SK_ENG_SV(eng), SK_ENG_SW(eng), eng->auto_rt
 * @thread       Control thread (setters, format, copy, reset) + audio thread (env/filter)
 * @invariants   All *_ctx entry points default eng==NULL to &skred_global_engine and
 *               validate voice/wave bounds via sk_voice_invalid / sk_wave_invalid.
 */
#include "synth.h"
#include "synth-internal.h"
#include "sk_dsp.h"
#include "ands.h"
#include "util.h"
#include <math.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include "control-events.h"
#include "automation-runtime.h"

int cz_set_ctx(skred_engine_t *eng, int v, int n, float f);
int cmod_set_ctx(skred_engine_t *eng, int voice, int o, float f);
int pulse_width_set_ctx(skred_engine_t *eng, int voice, float pw);
int pwm_mod_set_ctx(skred_engine_t *eng, int voice, int o, float depth);
int amp_set_ctx(skred_engine_t *eng, int voice, float f);
int freq_bend_set_ctx(skred_engine_t *eng, int voice, float val);
int freq_bend_param_set_ctx(skred_engine_t *eng, int voice, float range, float offset);
int amp_bend_set_ctx(skred_engine_t *eng, int voice, float val);
int amp_bend_param_set_ctx(skred_engine_t *eng, int voice, float range, float offset);
int pan_set_ctx(skred_engine_t *eng, int voice, float f);
int wave_quant_ctx(skred_engine_t *eng, int voice, int n);
int freq_set_ctx(skred_engine_t *eng, int voice, float f);
int wave_mute_ctx(skred_engine_t *eng, int voice, int state);
int wave_dir_ctx(skred_engine_t *eng, int voice, int state);
int wave_set_ctx(skred_engine_t *eng, int voice, int wave);
int amp_mod_set_ctx(skred_engine_t *eng, int voice, int o, float f, float a);
int freq_mod_set_ctx(skred_engine_t *eng, int voice, int o, float f, float a);
int freq_mod_mode_set_ctx(skred_engine_t *eng, int voice, int mode);
int freq_feedback_set_ctx(skred_engine_t *eng, int voice, float amount);
int wave_loop_ctx(skred_engine_t *eng, int voice, int state);
int wave_loop_count_ctx(skred_engine_t *eng, int voice, int count);
int voice_set_ctx(skred_engine_t *eng, int n, int *old_voice);
int voice_control_events_set_ctx(skred_engine_t *eng, int voice, int enabled);
int voice_trigger_ctx(skred_engine_t *eng, int voice);
int wave_default_ctx(skred_engine_t *eng, int voice);
int freq_ratio_set_ctx(skred_engine_t *eng, int voice, float ratio, float offset_hz);
int freq_midi_ctx(skred_engine_t *eng, int voice, float note, float cents);
int voice_channel_pair_set_ctx(skred_engine_t *eng, int voice, int pair);
int voice_channel_pair_get_ctx(const skred_engine_t *eng, int voice);
int voice_jump_to_cue_ctx(skred_engine_t *eng, int voice, int cue_idx);
int voice_jump_to_cue_label_ctx(skred_engine_t *eng, int voice, const char *label);
int envelope_velocity_ctx(skred_engine_t *eng, int voice, float f);

int envelope_is_flat(int v) {
  return !auto_lane_is_attached(v, 0);
}

int cz_set_ctx(skred_engine_t *eng, int v, int n, float f) {
  if (!eng) eng = synth_active_get();
  SK_ENG_SV(eng).cz_mode[v] = n;
  SK_ENG_SV(eng).cz_distortion[v] = fmaxf(-1.0f, fminf(1.0f, f));
  return 0;
}

int cmod_set_ctx(skred_engine_t *eng, int voice, int o, float f) {
  if (!eng) eng = synth_active_get();
  if (sk_voice_invalid(eng, voice) || mod_voice_invalid_ctx(eng, o)) return SYNTH_INVALID_VOICE;
  SK_ENG_SV(eng).cz_mod_osc[voice] = o;
  SK_ENG_SV(eng).cz_mod_depth[voice] = f;
  return 0;
}

int pulse_width_set_ctx(skred_engine_t *eng, int voice, float pw) {
  if (!eng) eng = synth_active_get();
  if (sk_voice_invalid(eng, voice)) return SYNTH_INVALID_VOICE;
  if (pw > 1.0f) pw = pw / 100.0f;
  if (pw < 0.01f) pw = 0.01f;
  if (pw > 0.99f) pw = 0.99f;
  SK_ENG_SV(eng).pulse_width[voice] = pw;
  return 0;
}

int pwm_mod_set_ctx(skred_engine_t *eng, int voice, int o, float depth) {
  if (!eng) eng = synth_active_get();
  if (sk_voice_invalid(eng, voice) || mod_voice_invalid_ctx(eng, o)) return SYNTH_INVALID_VOICE;
  SK_ENG_SV(eng).pwm_mod_osc[voice] = o;
  SK_ENG_SV(eng).pwm_mod_depth[voice] = depth;
  return 0;
}

#include <stdio.h>
#include "control-events.h"

// maybe these should be in wire.[ch]?

int voice_invalid(int voice) {
  if (voice < 0 || voice >= skred_global_engine.config.voice_max) return 1;
  return 0;
}

int wave_invalid(int wave) {
  if (wave < 0 || wave >= skred_global_engine.config.wave_table_max) return 1;
  return 0;
}


static void freq_to_note_cents(float freq, float *note, float *cents) {
  double n_float = 12.0 * log2(freq / 440.0) + 69.0;
  int n_int = (int)round(n_float);
  *note = n_int;
  *cents = 100.0 * (n_float - n_int);
}

#define D_TO_S_MAX (12)
static char _d_to_s[D_TO_S_MAX][16] = {0};
int d_to_s_idx = 0;
static char *d_to_s_or_nan(int n) {
  int r = d_to_s_idx;
  if (n >= 0) sprintf(_d_to_s[d_to_s_idx++], "%d", n); else strcpy(_d_to_s[d_to_s_idx++], "-");
  if (d_to_s_idx >= D_TO_S_MAX) d_to_s_idx = 0;
  return _d_to_s[r];
}

typedef struct {
    uint8_t dest;
    int     target_id;
} env_fmt_entry_t;

static const env_fmt_entry_t s_env_fmt_table[] = {
    { SYNTH_OP_AMP_ENV,    0 },
    { SYNTH_OP_FILTER_ENV, 1 },
    { SYNTH_OP_FREQ_ENV,   2 },
    { SYNTH_OP_CZ_ENV,     3 },
    { SYNTH_OP_PWM_ENV,    4 },
    { SYNTH_OP_PAN,        5 },
    { SYNTH_OP_FILTER_RES, 6 },
    { SYNTH_OP_NOISE_MIX,  7 },
    { SYNTH_OP_DELAY_SEND, 8 },
};

static const env_fmt_entry_t *env_fmt_lookup(uint8_t dest) {
    for (size_t i = 0; i < sizeof(s_env_fmt_table) / sizeof(s_env_fmt_table[0]); i++) {
        if (s_env_fmt_table[i].dest == dest) return &s_env_fmt_table[i];
    }
    return NULL;
}

static int lfo_dest_to_target(uint8_t dest) {
    switch (dest) {
        case SYNTH_OP_AMP_LFO:    return 0;
        case SYNTH_OP_FILTER_LFO: return 1;
        case SYNTH_OP_FREQ_LFO:   return 2;
        case SYNTH_OP_CZ_LFO:     return 3;
        case SYNTH_OP_PWM_LFO:    return 4;
        case SYNTH_OP_PAN:        return 5;
        case SYNTH_OP_FILTER_RES: return 6;
        case SYNTH_OP_NOISE_MIX:  return 7;
        case SYNTH_OP_DELAY_SEND: return 8;
        default:                  return -1;
    }
}

static int format_builtin_env_lane(const auto_def_t *def, char *buf, size_t sz, int long_fmt) {
    static const char * const k_target_names[] = {
        "AMP", "FILT", "FREQ", "CZ", "PWM", "PAN", "RES", "NOISE", "DELAY"
    };
    static const char * const k_lfo_shapes[] = {
        "SIN", "SQR", "SAW", "SAW_UP", "TRI"
    };
    if (!def || def->instr_count < 2 || !buf || sz == 0) return 0;

    if (strcmp(def->name, "sk3_lfo") == 0) {
        int s = 0;
        float delay_sec = 0.0f;
        if (def->instructions[0].opcode == AUTO_INSTR_WAIT && def->instr_count >= 3) {
            delay_sec = def->instructions[0].arg1.value;
            s = 1;
        }
        const auto_instr_t *i0 = &def->instructions[s];
        const auto_instr_t *i1 = &def->instructions[s + 1];
        int target = lfo_dest_to_target(i0->dest_op);
        if (target < 0) return 0;

        int shape = 0; /* 0=SIN default, aligned with WAVE_TABLE_* */
        float rate_hz = 1.0f;
        float depth = 0.0f;

        if (i0->opcode == AUTO_INSTR_SET && i1->opcode == AUTO_INSTR_WAIT) {
            shape = 1; /* SQR */
            float T = i1->arg1.value * 2.0f;
            rate_hz = (T > 0.0f) ? (1.0f / T) : 1.0f;
            float v_max = i0->arg0.value;
            float v_min = (s + 2 < def->instr_count) ? def->instructions[s + 2].arg0.value : -v_max;
            depth = (v_max - v_min) * 0.5f;
        } else if (i0->opcode == AUTO_INSTR_SET && i1->opcode == AUTO_INSTR_RAMP) {
            float T = i1->arg1.value;
            rate_hz = (T > 0.0f) ? (1.0f / T) : 1.0f;
            float v0 = i0->arg0.value;
            float v1 = i1->arg0.value;
            if (v1 > v0) {
                shape = 3; /* SAW_UP */
                depth = (v1 - v0) * 0.5f;
            } else {
                shape = 2; /* SAW (down) */
                depth = (v0 - v1) * 0.5f;
            }
        } else if (i0->opcode == AUTO_INSTR_RAMP && i1->opcode == AUTO_INSTR_RAMP) {
            shape = (i0->curve_type == AUTO_CURVE_QUADRATIC) ? 0 : 4; /* SIN : TRI */
            float T = i0->arg1.value * 4.0f;
            rate_hz = (T > 0.0f) ? (1.0f / T) : 1.0f;
            float v_max = i0->arg0.value;
            float v_min = i1->arg0.value;
            depth = (v_max - v_min) * 0.5f;
        } else {
            return 0;
        }

        if (long_fmt && target >= 0 && target < 9 && shape >= 0 && shape < 5) {
            if (delay_sec > 0.0f) {
                snprintf(buf, sz, " lfo %s %g %g %s %g", k_target_names[target], rate_hz, depth, k_lfo_shapes[shape], delay_sec);
            } else {
                snprintf(buf, sz, " lfo %s %g %g %s", k_target_names[target], rate_hz, depth, k_lfo_shapes[shape]);
            }
        } else if (delay_sec > 0.0f) {
            snprintf(buf, sz, " lfo %d,%g,%g,%d,%g", target, rate_hz, depth, shape, delay_sec);
        } else if (shape != 0) {
            snprintf(buf, sz, " lfo %d,%g,%g,%d", target, rate_hz, depth, shape);
        } else {
            snprintf(buf, sz, " lfo %d,%g,%g", target, rate_hz, depth);
        }
        return 1;
    }

    const env_fmt_entry_t *entry = env_fmt_lookup(def->instructions[0].dest_op);
    if (!entry) return 0;

    if (strcmp(def->name, "sk3_adsr") == 0 && def->instr_count >= 4) {
        const auto_instr_t *in = def->instructions;
        float a = (in[0].opcode == AUTO_INSTR_RAMP) ? in[0].arg1.value : 0.0f;
        float d = (in[1].opcode == AUTO_INSTR_RAMP) ? in[1].arg1.value : 0.0f;
        float s = in[1].arg0.value;
        int rel_idx = (in[2].opcode == AUTO_INSTR_SUSTAIN) ? 3 : 2;
        float r = (rel_idx < def->instr_count && in[rel_idx].opcode == AUTO_INSTR_RAMP)
                      ? in[rel_idx].arg1.value : 0.0f;
        if (long_fmt && entry->target_id >= 0 && entry->target_id < 9) {
            snprintf(buf, sz, " env %s %g %g %g %g", k_target_names[entry->target_id], a, d, s, r);
        } else {
            snprintf(buf, sz, " env %d,%g,%g,%g,%g", entry->target_id, a, d, s, r);
        }
        return 1;
    }

    if (strcmp(def->name, "sk3_multistage") == 0) {
        char *p = buf;
        size_t rem = sz;
        int n = snprintf(p, rem, " (");
        if (n <= 0 || (size_t)n >= rem) return 0;
        p += n; rem -= (size_t)n;

        int first = 1;
        for (int i = 0; i < def->instr_count; i++) {
            const auto_instr_t *in = &def->instructions[i];
            if (in->opcode == AUTO_INSTR_END) break;
            if (in->opcode != AUTO_INSTR_RAMP && in->opcode != AUTO_INSTR_SET) continue;

            float dur = (in->opcode == AUTO_INSTR_RAMP) ? in->arg1.value : 0.0f;
            float lvl = in->arg0.value;
            if (i + 1 < def->instr_count && def->instructions[i + 1].opcode == AUTO_INSTR_SUSTAIN) {
                dur = -dur;
                i++;
            }
            n = snprintf(p, rem, "%s%g %g", first ? "" : " ", dur, lvl);
            if (n <= 0 || (size_t)n >= rem) return 0;
            p += n; rem -= (size_t)n;
            first = 0;
        }
        n = snprintf(p, rem, ") menv %d", entry->target_id);
        if (n <= 0 || (size_t)n >= rem) return 0;
        return 1;
    }

    return 0;
}

char *voice_format_ctx(const skred_engine_t *eng, int v, char *out, size_t out_size, int verbose) {
    if (!eng) eng = synth_active_get();
    if (out == NULL) return "(NULL)";
    if (out_size == 0) return out;
    if (sk_voice_invalid(eng, v)) {
        out[0] = '\0';
        return out;
    }

    char *ptr = out;
    size_t remaining = out_size;

#define APPEND(...) do { \
    int _n = snprintf(ptr, remaining, __VA_ARGS__); \
    if (_n > 0 && (size_t)_n < remaining) { ptr += _n; remaining -= _n; } \
    else { ptr += remaining - 1; *ptr = '\0'; remaining = 0; return out; } \
} while (0)

    /* --- always: voice number, waveform, pitch (f or n), amplitude --- */
    if (SK_ENG_SV_C(eng).pitch_mode[v] == PITCH_MODE_NOTE) {
        if (fabsf(SK_ENG_SV_C(eng).last_midi_cents[v]) > 0.0001f) {
            APPEND("v%d w%d n%g,%g a%g",
              v,
              SK_ENG_SV_C(eng).wave_table_index[v],
              SK_ENG_SV_C(eng).last_midi_note[v],
              SK_ENG_SV_C(eng).last_midi_cents[v],
              SK_ENG_SV_C(eng).user_amp[v]);
        } else {
            APPEND("v%d w%d n%g a%g",
              v,
              SK_ENG_SV_C(eng).wave_table_index[v],
              SK_ENG_SV_C(eng).last_midi_note[v],
              SK_ENG_SV_C(eng).user_amp[v]);
        }
    } else {
        APPEND("v%d w%d f%g a%g",
          v,
          SK_ENG_SV_C(eng).wave_table_index[v],
          SK_ENG_SV_C(eng).freq[v],
          SK_ENG_SV_C(eng).user_amp[v]);
    }
    if (SK_ENG_SV_C(eng).control_events[v]) APPEND(" vc1");
    if (SK_ENG_SV_C(eng).channel_pair && SK_ENG_SV_C(eng).channel_pair[v] > 0) APPEND(" cp%d", SK_ENG_SV_C(eng).channel_pair[v]);
    if (SK_ENG_SV_C(eng).wave_table_index[v] == WAVE_TABLE_NOISE) {
        if (SK_ENG_SV_C(eng).noise_type[v] == 7) {
            APPEND(" NT7,%d,%d,%d", SK_ENG_SV_C(eng).noise_bits[v], SK_ENG_SV_C(eng).noise_tap[v], SK_ENG_SV_C(eng).noise_dac[v]);
        } else if (verbose || SK_ENG_SV_C(eng).noise_type[v] != 0) {
            APPEND(" NT%d", SK_ENG_SV_C(eng).noise_type[v]);
        }
    }
    if (SK_ENG_SV_C(eng).noise_mix && SK_ENG_SV_C(eng).noise_mix[v] > 0.0f) {
        APPEND(" nm%g", SK_ENG_SV_C(eng).noise_mix[v]);
        if (SK_ENG_SV_C(eng).noise_source && SK_ENG_SV_C(eng).noise_source[v] != 0) {
            APPEND(" ns%d", SK_ENG_SV_C(eng).noise_source[v]);
        }
    }

    /* --- frequency bend (suppress if default) --- */
    if (verbose || SK_ENG_SV_C(eng).freq_bend[v] != 0.0f)
        APPEND(" fb%g", SK_ENG_SV_C(eng).freq_bend[v]);
    if (verbose || SK_ENG_SV_C(eng).freq_bend_range[v] != 2.0f || SK_ENG_SV_C(eng).freq_bend_offset[v] != 0.0f) {
        if (SK_ENG_SV_C(eng).freq_bend_offset[v] != 0.0f)
            APPEND(" fbp%g,%g", SK_ENG_SV_C(eng).freq_bend_range[v], SK_ENG_SV_C(eng).freq_bend_offset[v]);
        else
            APPEND(" fbp%g", SK_ENG_SV_C(eng).freq_bend_range[v]);
    }

    /* --- amplitude bend (suppress if default) --- */
    if (verbose || SK_ENG_SV_C(eng).amp_bend[v] != 0.0f)
        APPEND(" ab%g", SK_ENG_SV_C(eng).amp_bend[v]);
    if (verbose || SK_ENG_SV_C(eng).amp_bend_range[v] != 12.0f || SK_ENG_SV_C(eng).amp_bend_offset[v] != 0.0f) {
        if (SK_ENG_SV_C(eng).amp_bend_offset[v] != 0.0f)
            APPEND(" abp%g,%g", SK_ENG_SV_C(eng).amp_bend_range[v], SK_ENG_SV_C(eng).amp_bend_offset[v]);
        else
            APPEND(" abp%g", SK_ENG_SV_C(eng).amp_bend_range[v]);
    }

    /* --- last midi note (suppress if never set) --- */
    #if 0
    if (verbose || SK_ENG_SV_C(eng).last_midi_note[v] > 0)
        APPEND(" n%g", SK_ENG_SV_C(eng).last_midi_note[v]);
    #endif

    /* --- note detune (suppress if both zero) --- */
    if (verbose || SK_ENG_SV_C(eng).midi_transpose[v] != 0.0f || SK_ENG_SV_C(eng).midi_cents[v] != 0.0f)
        APPEND(" N%g,%g", SK_ENG_SV_C(eng).midi_transpose[v], SK_ENG_SV_C(eng).midi_cents[v]);

    if (verbose || (SK_ENG_SV_C(eng).freq_ratio && SK_ENG_SV_C(eng).freq_ratio[v] != 1.0f) ||
        (SK_ENG_SV_C(eng).freq_offset_hz && SK_ENG_SV_C(eng).freq_offset_hz[v] != 0.0f)) {
        float ratio = SK_ENG_SV_C(eng).freq_ratio ? SK_ENG_SV_C(eng).freq_ratio[v] : 1.0f;
        float off_hz = SK_ENG_SV_C(eng).freq_offset_hz ? SK_ENG_SV_C(eng).freq_offset_hz[v] : 0.0f;
        if (verbose || off_hz != 0.0f) {
            APPEND(" fr%g,%g", ratio, off_hz);
        } else {
            APPEND(" fr%g", ratio);
        }
    }

    /* --- midi note forward (suppress if all unset) --- */
    {
      int active[SYNTH_VOICE_LINKS_MAX];
      int count = 0;
      for (int i = 0; i < SYNTH_VOICE_LINKS_MAX; i++) {
        if ((int)SK_ENG_SV_C(eng).link_midi[i][v] >= 0)
          active[count++] = (int)SK_ENG_SV_C(eng).link_midi[i][v];
      }
      if (count > 0) {
        APPEND(" G%d", active[0]);
        for (int i = 1; i < count; i++)
          APPEND(",%d", active[i]);
      }
    }
    if (verbose
        || SK_ENG_SV_C(eng).ring_osc[v] >= 0)
        APPEND(" XM%d,%g",
          SK_ENG_SV_C(eng).ring_osc[v], SK_ENG_SV_C(eng).ring_amount[v]);

    /* --- velocity link (suppress if all unset) --- */
    {
      int active[SYNTH_VOICE_LINKS_MAX];
      int count = 0;
      for (int i = 0; i < SYNTH_VOICE_LINKS_MAX; i++) {
        if ((int)SK_ENG_SV_C(eng).link_velo[i][v] >= 0)
          active[count++] = (int)SK_ENG_SV_C(eng).link_velo[i][v];
      }
      if (count > 0) {
        APPEND(" H%d", active[0]);
        for (int i = 1; i < count; i++)
          APPEND(",%d", active[i]);
      }
    }
    /* --- hard-sync targets (suppress if all unset) --- */
    {
      int active[SYNTH_VOICE_LINKS_MAX];
      int count = 0;
      for (int i = 0; i < SYNTH_VOICE_LINKS_MAX; i++) {
        if ((int)SK_ENG_SV_C(eng).link_sync[i][v] >= 0)
          active[count++] = (int)SK_ENG_SV_C(eng).link_sync[i][v];
      }
      if (count > 0) {
        APPEND(" HS%d", active[0]);
        for (int i = 1; i < count; i++)
          APPEND(",%d", active[i]);
      }
    }
    /* --- trigger link (suppress if unset) --- */
    if (verbose || (int)SK_ENG_SV_C(eng).link_trig[v] >= 0)
        APPEND(" L%g", SK_ENG_SV_C(eng).link_trig[v]);

    /* --- playback direction (suppress b0 default) --- */
    if (verbose || SK_ENG_SV_C(eng).direction[v])
        APPEND(" b%d", SK_ENG_SV_C(eng).direction[v]);

    /* --- looping (suppress B0 default) --- */
    if (verbose || SK_ENG_SV_C(eng).loop_enabled[v])
        APPEND(" B%d", SK_ENG_SV_C(eng).loop_enabled[v]);
    if (verbose || SK_ENG_SV_C(eng).loop_count[v])
        APPEND(" BC%d", SK_ENG_SV_C(eng).loop_count[v]);
    if (SK_ENG_SV_C(eng).wave_range_override[v])
        APPEND(" VS%d,%d", SK_ENG_SV_C(eng).wave_range_start[v], SK_ENG_SV_C(eng).wave_range_end[v]);
    if (SK_ENG_SV_C(eng).loop_override[v])
        APPEND(" VL%d,%d", SK_ENG_SV_C(eng).loop_start[v], SK_ENG_SV_C(eng).loop_end[v]);

    /* --- pan (suppress if centre) --- */
    if (verbose || SK_ENG_SV_C(eng).pan[v] != 0.0f)
        APPEND(" p%g", SK_ENG_SV_C(eng).pan[v]);

    if (verbose || SK_ENG_SV_C(eng).delay_send[v] > 0.0f)
        APPEND(" ds%g", SK_ENG_SV_C(eng).delay_send[v]);

    if (verbose || (SK_ENG_SV_C(eng).chorus_send && SK_ENG_SV_C(eng).chorus_send[v] > 0.0f))
        APPEND(" csend%g", SK_ENG_SV_C(eng).chorus_send[v]);

    if (verbose || (SK_ENG_SV_C(eng).reverb_send && SK_ENG_SV_C(eng).reverb_send[v] > 0.0f))
        APPEND(" rsend%g", SK_ENG_SV_C(eng).reverb_send[v]);

    /* --- attached automation lanes --- */
    for (int l = 0; l < AUTO_LANES_PER_VOICE; l++) {
        const auto_lane_t *lane = auto_lane_get(v, l);
        if (lane && lane->state != AUTO_LANE_STATE_FREE && lane->def) {
            char env_buf[256];
            if (format_builtin_env_lane(lane->def, env_buf, sizeof(env_buf), 0)) {
                APPEND("%s", env_buf);
            } else {
                APPEND(" aa%d,%u", l, lane->def->def_id);
            }
        }
    }

    if (verbose || SK_ENG_SV_C(eng).filter_mode[v]) {
        int fmode = SK_ENG_SV_C(eng).filter_mode[v] % 10;
        int fchar = SK_ENG_SV_C(eng).filter_mode[v] / 10;
        if (fchar != 0)
            APPEND(" j%d,%d k%g q%g", fmode, fchar, SK_ENG_SV_C(eng).filter_freq[v], SK_ENG_SV_C(eng).filter_res[v]);
        else
            APPEND(" j%d k%g q%g", fmode, SK_ENG_SV_C(eng).filter_freq[v], SK_ENG_SV_C(eng).filter_res[v]);
    }

    if (verbose || (SK_ENG_SV_C(eng).filter_keytrack && SK_ENG_SV_C(eng).filter_keytrack[v] != 0.0f))
        APPEND(" jk%g", SK_ENG_SV_C(eng).filter_keytrack[v]);

    if (verbose || SK_ENG_SV_C(eng).use_filter_envelope[v]) {
        APPEND(" kd %g", SK_ENG_SV_C(eng).filter_env_depth[v]);
    }

    /* --- phase distortion (suppress if mode 0) --- */
    if (verbose || SK_ENG_SV_C(eng).cz_mode[v])
        APPEND(" c%d,%g", SK_ENG_SV_C(eng).cz_mode[v], SK_ENG_SV_C(eng).cz_distortion[v]);

    if (verbose || (SK_ENG_SV_C(eng).cz_mod_osc[v] >= 0 && SK_ENG_SV_C(eng).cz_mod_depth[v] != 0.0f))
        APPEND(" C%d,%g", SK_ENG_SV_C(eng).cz_mod_osc[v], SK_ENG_SV_C(eng).cz_mod_depth[v]);

    if (verbose || SK_ENG_SV_C(eng).use_freq_envelope[v]) {
        APPEND(" pd %g", SK_ENG_SV_C(eng).freq_env_depth[v]);
    }

    if (verbose || SK_ENG_SV_C(eng).use_cz_envelope[v]) {
        APPEND(" cd %g", SK_ENG_SV_C(eng).cz_env_depth[v]);
    }

    if (verbose || (SK_ENG_SV_C(eng).pulse_width[v] != 0.5f))
        APPEND(" pw %g", SK_ENG_SV_C(eng).pulse_width[v]);

    if (verbose || (SK_ENG_SV_C(eng).pwm_mod_osc[v] >= 0 && SK_ENG_SV_C(eng).pwm_mod_depth[v] != 0.0f))
        APPEND(" PW%d,%g", SK_ENG_SV_C(eng).pwm_mod_osc[v], SK_ENG_SV_C(eng).pwm_mod_depth[v]);

    if (verbose || SK_ENG_SV_C(eng).use_pwm_envelope[v]) {
        APPEND(" pwd %g", SK_ENG_SV_C(eng).pwm_env_depth[v]);
    }

    if (verbose || SK_ENG_SV_C(eng).sample_hold_ratio[v] > 0.0f) APPEND(" h%g %d", SK_ENG_SV_C(eng).sample_hold_ratio[v], SK_ENG_SV_C(eng).sample_hold_mode[v]);

    if (verbose || SK_ENG_SV_C(eng).quantize[v]) APPEND(" bc%d %d", SK_ENG_SV_C(eng).quantize[v] % 100, SK_ENG_SV_C(eng).quantize[v] / 100);

    if (verbose || (SK_ENG_SV_C(eng).amp_mod_osc[v] >= 0 && SK_ENG_SV_C(eng).amp_mod_depth[v] != 0.0f))
        APPEND(" A%d,%g,%g", SK_ENG_SV_C(eng).amp_mod_osc[v], SK_ENG_SV_C(eng).amp_mod_depth[v], SK_ENG_SV_C(eng).amp_mod_adder[v]);

    if (verbose || SK_ENG_SV_C(eng).freq_mod_mode[v] != 0)
        APPEND(" FF%d", SK_ENG_SV_C(eng).freq_mod_mode[v]);
    if (verbose || (SK_ENG_SV_C(eng).freq_mod_osc[v] >= 0 && SK_ENG_SV_C(eng).freq_mod_depth[v] != 0.0f)) {
        APPEND(" F%d,%g,%g", SK_ENG_SV_C(eng).freq_mod_osc[v], SK_ENG_SV_C(eng).freq_mod_depth[v], SK_ENG_SV_C(eng).freq_mod_adder[v]);
    }
    if (verbose || SK_ENG_SV_C(eng).freq_mod_feedback[v] > 0.0f)
        APPEND(" FB%g", SK_ENG_SV_C(eng).freq_mod_feedback[v]);

    /* --- mix / record flags (suppress if default) --- */
    if (verbose || SK_ENG_SV_C(eng).disconnect[v])
        APPEND(" m%d", SK_ENG_SV_C(eng).disconnect[v]);
    int record_track = synth_record_track_get(v);
    if (verbose || record_track)
        APPEND(" r%d", record_track);

    if (verbose || (SK_ENG_SV_C(eng).smoother_enable[v] && SK_ENG_SV_C(eng).smoother_smoothing[v] != SMOOTH_DEFAULT))
        APPEND(" s%g", SK_ENG_SV_C(eng).smoother_smoothing[v]);

    // Show the time (e.g., g0.05), and curve mode if non-default (e.g., g0.05,1)
    if (verbose || SK_ENG_SV_C(eng).glissando_time[v] > 0.0f) {
        if (SK_ENG_SV_C(eng).glissando_mode[v] != 0)
            APPEND(" g%g,%d", SK_ENG_SV_C(eng).glissando_time[v], SK_ENG_SV_C(eng).glissando_mode[v]);
        else
            APPEND(" g%g", SK_ENG_SV_C(eng).glissando_time[v]);
    }

    if (SK_ENG_SV_C(eng).amp_envelope_mode[v] != 0) {
        APPEND(" tm%d", SK_ENG_SV_C(eng).amp_envelope_mode[v]);
    }

    if (verbose || (SK_ENG_SV_C(eng).grain_enable && SK_ENG_SV_C(eng).grain_enable[v])) {
        APPEND(" grain %d gms %g gp %g gt %g gjms %g",
               SK_ENG_SV_C(eng).grain_enable ? SK_ENG_SV_C(eng).grain_enable[v] : 0,
               SK_ENG_SV_C(eng).grain_size_ms ? SK_ENG_SV_C(eng).grain_size_ms[v] : 25.0f,
               SK_ENG_SV_C(eng).grain_pitch ? SK_ENG_SV_C(eng).grain_pitch[v] : 1.0f,
               SK_ENG_SV_C(eng).grain_tempo ? SK_ENG_SV_C(eng).grain_tempo[v] : 1.0f,
               SK_ENG_SV_C(eng).grain_jitter_ms ? SK_ENG_SV_C(eng).grain_jitter_ms[v] : 0.0f);
    }

    if (SK_ENG_SV_C(eng).text[v][0] != '\0') APPEND(" [%s] vt", SK_ENG_SV_C(eng).text[v]);

    /* ----------------------------------------------------------------
     * Verbose-only: internal engine state after a # comment marker.
     * The user can read these values but they are not skode commands.
     * ---------------------------------------------------------------- */
    if (verbose) {
        APPEND("\n#");
        APPEND(" user_amp:%g amp:%g", SK_ENG_SV_C(eng).user_amp[v], SK_ENG_SV_C(eng).amp[v]);
        APPEND(" freq_scale:%g", SK_ENG_SV_C(eng).freq_scale[v]);
        APPEND(" offset_hz:%g", SK_ENG_SV_C(eng).offset_hz[v]);
        APPEND(" phase:%g phase_inc:%g", SK_ENG_SV_C(eng).phase[v], SK_ENG_SV_C(eng).phase_inc[v]);
        APPEND(" sample:%g", SK_ENG_SV_C(eng).sample[v]);
        APPEND(" finished:%d one_shot:%d", SK_ENG_SV_C(eng).finished[v], SK_ENG_SV_C(eng).one_shot[v]);
        APPEND(" loop_active:%d loop_bounded:%d loop_remaining:%d loop_stop:%d",
            SK_ENG_SV_C(eng).loop_active[v], SK_ENG_SV_C(eng).loop_bounded[v], SK_ENG_SV_C(eng).loop_remaining[v],
            SK_ENG_SV_C(eng).loop_stop_requested[v]);
        APPEND(" loop_points:%d..%d loop_override:%d",
            SK_ENG_SV_C(eng).loop_start[v], SK_ENG_SV_C(eng).loop_end[v], SK_ENG_SV_C(eng).loop_override[v]);
        APPEND(" smoother_gain:%g", SK_ENG_SV_C(eng).smoother_gain[v]);
        APPEND(" filter_update_counter:%d", SK_ENG_SV_C(eng).filter_update_counter[v]);

        int lane_count = 0;
        for (int l = 0; l < AUTO_LANES_PER_VOICE; l++) {
            const auto_lane_t *lane = auto_lane_get(v, l);
            if (lane && lane->state != AUTO_LANE_STATE_FREE && lane->def) {
                if (lane_count == 0) APPEND(" auto:[");
                else APPEND(" ");
                const char *st = lane->sustaining ? "sustain" :
                                 (lane->state == AUTO_LANE_STATE_RUNNING ? "run" :
                                  (lane->state == AUTO_LANE_STATE_PAUSED ? "pause" : "stop"));
                APPEND("L%d:%s(%u:%s)", l, st, lane->def->def_id, lane->def->name);
                lane_count++;
            }
        }
        if (lane_count > 0) APPEND("]");
        for (int l = 0; l < AUTO_LANES_PER_VOICE; l++) {
            const auto_lane_t *lane = auto_lane_get(v, l);
            if (lane && lane->state != AUTO_LANE_STATE_FREE && lane->def &&
                lane->def->def_id < 0x8100) {
                char dsl[256];
                dsl[0] = '\0';
                auto_decompile_dsl(lane->def, dsl, sizeof(dsl));
                if (dsl[0] != '\0') {
                    APPEND("\n#   aa%d,%u: %s", l, lane->def->def_id, dsl);
                }
            }
        }
        //APPEND(" latency:%.2fms",
            //(double)ts_diff_ns(&SK_ENG_SV_C(eng).mark_a[v], &SK_ENG_SV_C(eng).mark_b[v]) / 1000000.0);
    }

#undef APPEND

    return out;
}

char *voice_format_long_ctx(const skred_engine_t *eng, int v, char *out, size_t out_size) {
    if (!eng) eng = synth_active_get();
    if (out == NULL) return "(NULL)";
    if (out_size == 0) return out;
    if (sk_voice_invalid(eng, v)) {
        out[0] = '\0';
        return out;
    }
    char *ptr = out;
    size_t remaining = out_size;
#define APPEND(...) do { \
    int _n = snprintf(ptr, remaining, __VA_ARGS__); \
    if (_n > 0 && (size_t)_n < remaining) { ptr += _n; remaining -= _n; } \
    else { ptr += remaining - 1; *ptr = '\0'; remaining = 0; return out; } \
} while (0)

    if (SK_ENG_SV_C(eng).pitch_mode[v] == PITCH_MODE_NOTE) {
        APPEND("v%d wave %d note %g amp %g",
               v, SK_ENG_SV_C(eng).wave_table_index[v], SK_ENG_SV_C(eng).last_midi_note[v], SK_ENG_SV_C(eng).user_amp[v]);
    } else {
        APPEND("v%d wave %d freq %g amp %g",
               v, SK_ENG_SV_C(eng).wave_table_index[v], SK_ENG_SV_C(eng).freq[v], SK_ENG_SV_C(eng).user_amp[v]);
    }
    if (SK_ENG_SV_C(eng).channel_pair && SK_ENG_SV_C(eng).channel_pair[v] > 0) APPEND(" chan/pair %d", SK_ENG_SV_C(eng).channel_pair[v]);
    if (SK_ENG_SV_C(eng).wave_table_index[v] == WAVE_TABLE_NOISE && SK_ENG_SV_C(eng).noise_type[v] != 0) {
        APPEND(" noise/type %d", SK_ENG_SV_C(eng).noise_type[v]);
    }
    if (SK_ENG_SV_C(eng).noise_mix && SK_ENG_SV_C(eng).noise_mix[v] > 0.0f) {
        APPEND(" noise/mix %g", SK_ENG_SV_C(eng).noise_mix[v]);
        if (SK_ENG_SV_C(eng).noise_source && SK_ENG_SV_C(eng).noise_source[v] != 0) APPEND(" noise/src %d", SK_ENG_SV_C(eng).noise_source[v]);
    }
    if (SK_ENG_SV_C(eng).direction[v]) APPEND(" dir %d", SK_ENG_SV_C(eng).direction[v]);
    if (SK_ENG_SV_C(eng).loop_enabled[v]) APPEND(" loop %d", SK_ENG_SV_C(eng).loop_enabled[v]);
    if (SK_ENG_SV_C(eng).pan[v] != 0.0f) APPEND(" pan %g", SK_ENG_SV_C(eng).pan[v]);
    if (SK_ENG_SV_C(eng).delay_send[v] > 0.0f) APPEND(" delay/send %g", SK_ENG_SV_C(eng).delay_send[v]);
    if (SK_ENG_SV_C(eng).chorus_send && SK_ENG_SV_C(eng).chorus_send[v] > 0.0f) APPEND(" chorus/send %g", SK_ENG_SV_C(eng).chorus_send[v]);
    if (SK_ENG_SV_C(eng).reverb_send && SK_ENG_SV_C(eng).reverb_send[v] > 0.0f) APPEND(" reverb/send %g", SK_ENG_SV_C(eng).reverb_send[v]);

    for (int l = 0; l < AUTO_LANES_PER_VOICE; l++) {
        const auto_lane_t *lane = auto_lane_get(v, l);
        if (lane && lane->state != AUTO_LANE_STATE_FREE && lane->def) {
            char env_buf[256];
            if (format_builtin_env_lane(lane->def, env_buf, sizeof(env_buf), 1)) {
                APPEND("%s", env_buf);
            } else {
                APPEND(" auto/attach %d %u", l, lane->def->def_id);
            }
        }
    }

    if (SK_ENG_SV_C(eng).filter_mode[v]) {
        int fm = SK_ENG_SV_C(eng).filter_mode[v] % 10;
        int fc = SK_ENG_SV_C(eng).filter_mode[v] / 10;
        const char *fnames[] = {"OFF", "LP", "HP", "BP", "NOTCH", "ALLPASS", "LP+BP"};
        if (fc == 0 && fm >= 1 && fm <= 6) {
            APPEND(" filt %s cut %g res %g", fnames[fm], SK_ENG_SV_C(eng).filter_freq[v], SK_ENG_SV_C(eng).filter_res[v]);
        } else {
            APPEND(" filt %d %d cut %g res %g", fm, fc, SK_ENG_SV_C(eng).filter_freq[v], SK_ENG_SV_C(eng).filter_res[v]);
        }
    }
    if (SK_ENG_SV_C(eng).use_filter_envelope[v]) APPEND(" filt/depth %g", SK_ENG_SV_C(eng).filter_env_depth[v]);
    if (SK_ENG_SV_C(eng).use_freq_envelope[v])   APPEND(" pitch/depth %g", SK_ENG_SV_C(eng).freq_env_depth[v]);
    if (SK_ENG_SV_C(eng).use_cz_envelope[v])     APPEND(" cz/depth %g", SK_ENG_SV_C(eng).cz_env_depth[v]);
    if (SK_ENG_SV_C(eng).use_pwm_envelope[v])    APPEND(" pwd %g", SK_ENG_SV_C(eng).pwm_env_depth[v]);

    if (SK_ENG_SV_C(eng).cz_mode[v] || SK_ENG_SV_C(eng).cz_distortion[v] != 0.0f) APPEND(" cz %d %g", SK_ENG_SV_C(eng).cz_mode[v], SK_ENG_SV_C(eng).cz_distortion[v]);
    if (SK_ENG_SV_C(eng).pulse_width[v] != 0.5f) APPEND(" pw %g", SK_ENG_SV_C(eng).pulse_width[v]);
    if (SK_ENG_SV_C(eng).freq_mod_osc[v] >= 0 && SK_ENG_SV_C(eng).freq_mod_depth[v] != 0.0f) APPEND(" fm %d %g", SK_ENG_SV_C(eng).freq_mod_osc[v], SK_ENG_SV_C(eng).freq_mod_depth[v]);
    if (SK_ENG_SV_C(eng).amp_mod_osc[v] >= 0 && SK_ENG_SV_C(eng).amp_mod_depth[v] != 0.0f)  APPEND(" am %d %g", SK_ENG_SV_C(eng).amp_mod_osc[v], SK_ENG_SV_C(eng).amp_mod_depth[v]);
    if (SK_ENG_SV_C(eng).ring_osc[v] >= 0) APPEND(" ring %d %g", SK_ENG_SV_C(eng).ring_osc[v], SK_ENG_SV_C(eng).ring_amount[v]);
    {
      float * const link_arrs[3] = { SK_ENG_SV_C(eng).link_midi[0], SK_ENG_SV_C(eng).link_velo[0], SK_ENG_SV_C(eng).link_sync[0] };
      const char *link_cmds[3] = { "link/gate", "link/sync", "HS" };
      for (int k = 0; k < 3; k++) {
        int active[SYNTH_VOICE_LINKS_MAX];
        int count = 0;
        for (int i = 0; i < SYNTH_VOICE_LINKS_MAX; i++) {
          float val = (k == 0) ? SK_ENG_SV_C(eng).link_midi[i][v] : (k == 1 ? SK_ENG_SV_C(eng).link_velo[i][v] : SK_ENG_SV_C(eng).link_sync[i][v]);
          if (!isnan(val) && (int)val >= 0) active[count++] = (int)val;
        }
        if (count > 0) {
          APPEND(" %s %d", link_cmds[k], active[0]);
          for (int i = 1; i < count; i++) APPEND(",%d", active[i]);
        }
      }
      (void)link_arrs;
    }
    if (SK_ENG_SV_C(eng).link_trig[v] > 0.0f) APPEND(" trig/lag %g", SK_ENG_SV_C(eng).link_trig[v]);
    if (SK_ENG_SV_C(eng).disconnect[v]) APPEND(" mute %d", SK_ENG_SV_C(eng).disconnect[v]);

    if (SK_ENG_SV_C(eng).grain_enable && SK_ENG_SV_C(eng).grain_enable[v]) {
        APPEND(" grain %d grain/size %g grain/pitch %g grain/tempo %g grain/jitter %g",
               SK_ENG_SV_C(eng).grain_enable[v],
               SK_ENG_SV_C(eng).grain_size_ms ? SK_ENG_SV_C(eng).grain_size_ms[v] : 25.0f,
               SK_ENG_SV_C(eng).grain_pitch ? SK_ENG_SV_C(eng).grain_pitch[v] : 1.0f,
               SK_ENG_SV_C(eng).grain_tempo ? SK_ENG_SV_C(eng).grain_tempo[v] : 1.0f,
               SK_ENG_SV_C(eng).grain_jitter_ms ? SK_ENG_SV_C(eng).grain_jitter_ms[v] : 0.0f);
    }
    if (SK_ENG_SV_C(eng).text[v][0] != '\0') APPEND(" [%s] vt", SK_ENG_SV_C(eng).text[v]);

#undef APPEND
    return out;
}


char *voice_format(int v, char *out, size_t out_size, int verbose) {
    return voice_format_ctx(&skred_global_engine, v, out, out_size, verbose);
}

char *voice_format_long(int v, char *out, size_t out_size) {
    return voice_format_long_ctx(&skred_global_engine, v, out, out_size);
}

int amp_set_ctx(skred_engine_t *eng, int voice, float f) {
  if (!eng) eng = synth_active_get();
  if (sk_voice_invalid(eng, voice) || !isfinite(f)) return SYNTH_INVALID_VOICE;
  SK_ENG_SV(eng).user_amp[voice] = f;
  float total_db = f;
  if (SK_ENG_SV(eng).amp_bend) {
    total_db += SK_ENG_SV(eng).amp_bend[voice] * SK_ENG_SV(eng).amp_bend_range[voice] + SK_ENG_SV(eng).amp_bend_offset[voice];
  }
  float target = DB_TO_LINEAR(total_db);
  if (SK_ENG_SV(eng).smoother_enable[voice] && SK_ENG_SV(eng).smoother_mode[voice] == 1) {
      float samples = SK_ENG_SV(eng).smoother_smoothing[voice] * (float)SK_ENG_SR(eng);
      if (samples > 0) SK_ENG_SV(eng).smoother_delta[voice] = (target - SK_ENG_SV(eng).smoother_gain[voice]) / samples;
      else SK_ENG_SV(eng).smoother_delta[voice] = 0.0f;
  }
  SK_ENG_SV(eng).amp[voice] = target;
  return 0;
}

int freq_bend_set_ctx(skred_engine_t *eng, int voice, float val) {
  if (!eng) eng = synth_active_get();
  if (sk_voice_invalid(eng, voice) || !isfinite(val)) return SYNTH_INVALID_VOICE;
  if (val < -1.0f) val = -1.0f;
  if (val > 1.0f) val = 1.0f;
  SK_ENG_SV(eng).freq_bend[voice] = val;
  osc_set_freq(eng, voice, SK_ENG_SV(eng).freq[voice]);
  return 0;
}

int freq_bend_param_set_ctx(skred_engine_t *eng, int voice, float range, float offset) {
  if (!eng) eng = synth_active_get();
  if (sk_voice_invalid(eng, voice) || !isfinite(range) || !isfinite(offset)) return SYNTH_INVALID_VOICE;
  SK_ENG_SV(eng).freq_bend_range[voice] = range;
  SK_ENG_SV(eng).freq_bend_offset[voice] = offset;
  osc_set_freq(eng, voice, SK_ENG_SV(eng).freq[voice]);
  return 0;
}

int amp_bend_set_ctx(skred_engine_t *eng, int voice, float val) {
  if (!eng) eng = synth_active_get();
  if (sk_voice_invalid(eng, voice) || !isfinite(val)) return SYNTH_INVALID_VOICE;
  if (val < -1.0f) val = -1.0f;
  if (val > 1.0f) val = 1.0f;
  SK_ENG_SV(eng).amp_bend[voice] = val;
  amp_set_ctx(eng, voice, SK_ENG_SV(eng).user_amp[voice]);
  return 0;
}

int amp_bend_param_set_ctx(skred_engine_t *eng, int voice, float range, float offset) {
  if (!eng) eng = synth_active_get();
  if (sk_voice_invalid(eng, voice) || !isfinite(range) || !isfinite(offset)) return SYNTH_INVALID_VOICE;
  SK_ENG_SV(eng).amp_bend_range[voice] = range;
  SK_ENG_SV(eng).amp_bend_offset[voice] = offset;
  amp_set_ctx(eng, voice, SK_ENG_SV(eng).user_amp[voice]);
  return 0;
}

int pan_set_ctx(skred_engine_t *eng, int voice, float f) {
  if (!eng) eng = synth_active_get();
  if (sk_voice_invalid(eng, voice) || !isfinite(f)) return SYNTH_INVALID_VOICE;
  if (f >= -1.0f && f <= 1.0f) {
    SK_ENG_SV(eng).pan[voice] = f;
    sk_pan_linear(f, &SK_ENG_SV(eng).pan_left[voice], &SK_ENG_SV(eng).pan_right[voice]);
  } else {
    return SK_ERR_OUT_OF_RANGE;
  }
  return 0;
}

int wave_quant_ctx(skred_engine_t *eng, int voice, int n) {
  if (!eng) eng = synth_active_get();
  int curve = n / 100;
  int bits = n % 100;
  bits = clampi(bits, 0, 24);
  curve = clampi(curve, 0, 2);
  SK_ENG_SV(eng).quantize[voice] = curve * 100 + bits;
  return 0;
}

int freq_set_ctx(skred_engine_t *eng, int voice, float f) {
  if (!eng) eng = synth_active_get();
  if (sk_voice_invalid(eng, voice) || !isfinite(f)) return SYNTH_INVALID_VOICE;
  if (f < 0 || f >= (double)SK_ENG_SR(eng)) return SK_ERR_OUT_OF_RANGE;
  SK_ENG_SV(eng).pitch_mode[voice] = PITCH_MODE_FREQ;

  float target_inc = osc_get_phase_inc(eng, voice, f);

  float glide_time = SK_ENG_SV(eng).glissando_time[voice];

  // Safety: Only glide if time is set and current pitch is above a 'floor' (e.g., 20Hz)
  // This prevents the 'ratio explosion' when starting from zero.
  if (glide_time > 0.0f && SK_ENG_SV(eng).phase_inc[voice] > 0.001f) {
    SK_ENG_SV(eng).glissando_target[voice] = target_inc;
    float frames = glide_time * (float)SK_ENG_SR(eng);
    sk_glissando_calc(SK_ENG_SV(eng).glissando_mode[voice], SK_ENG_SV(eng).phase_inc[voice], target_inc, frames,
                      &SK_ENG_SV(eng).glissando_delta[voice], &SK_ENG_SV(eng).glissando_speed[voice]);
    SK_ENG_SV(eng).glissando_enable[voice] = 1;
  } else {
    // Snap immediately if no glide time or starting from silence
    SK_ENG_SV(eng).phase_inc[voice] = target_inc;
    SK_ENG_SV(eng).glissando_enable[voice] = 0;
  }

  SK_ENG_SV(eng).freq[voice] = f;
  osc_update_wavetable_mip_ctx(eng, voice);
  return 0;
}

int wave_mute_ctx(skred_engine_t *eng, int voice, int state) {
  if (!eng) eng = synth_active_get();
  if (sk_voice_invalid(eng, voice)) return SYNTH_INVALID_VOICE;
  if (state < 0) {
    if (SK_ENG_SV(eng).disconnect[voice] == 0) state = 1;
    else state = 0;
  }
  SK_ENG_SV(eng).disconnect[voice] = state;
  return 0;
}

int wave_dir_ctx(skred_engine_t *eng, int voice, int state) {
  if (!eng) eng = synth_active_get();
  if (sk_voice_invalid(eng, voice)) return SYNTH_INVALID_VOICE;
  if (state < 0) {
    if (SK_ENG_SV(eng).direction[voice] == 0) state = 1;
    else state = 0;
  }
  if (state > 2) state = 2;
  SK_ENG_SV(eng).direction[voice] = state;
  SK_ENG_SV(eng).pingpong_reverse[voice] = state == 1;
  osc_reclassify(eng, voice);
  return 0;
}

int wave_set_ctx(skred_engine_t *eng, int voice, int wave) {
  if (!eng) eng = synth_active_get();
  if (sk_voice_invalid(eng, voice)) return SYNTH_INVALID_VOICE;
  if (!sk_wave_invalid(eng, wave)) {
    osc_set_wave_table_index(eng, voice, wave);
  } else return SK_ERR_INVALID_WAVE;
  return 0;
}

int amp_mod_set_ctx(skred_engine_t *eng, int voice, int o, float f, float a) {
  if (!eng) eng = synth_active_get();
  if (sk_voice_invalid(eng, voice) || mod_voice_invalid_ctx(eng, o)) return SYNTH_INVALID_VOICE;
  SK_ENG_SV(eng).amp_mod_osc[voice] = o;
  SK_ENG_SV(eng).amp_mod_depth[voice] = f;
  SK_ENG_SV(eng).amp_mod_adder[voice] = a;
  return 0;
}

int freq_mod_set_ctx(skred_engine_t *eng, int voice, int o, float f, float a) {
  if (!eng) eng = synth_active_get();
  if (sk_voice_invalid(eng, voice) || mod_voice_invalid_ctx(eng, o)) return SYNTH_INVALID_VOICE;
  SK_ENG_SV(eng).freq_mod_osc[voice] = o;
  SK_ENG_SV(eng).freq_mod_depth[voice] = f;
  SK_ENG_SV(eng).freq_mod_adder[voice] = a;
  if (o >= 0 && SK_ENG_SV(eng).table_size[o] > 0)
    SK_ENG_SV(eng).freq_scale[voice] = (float)SK_ENG_SV(eng).table_size[voice] / (float)SK_ENG_SV(eng).table_size[o];
  else
    SK_ENG_SV(eng).freq_scale[voice] = 1.0f;
  return 0;
}

int freq_mod_mode_set_ctx(skred_engine_t *eng, int voice, int mode) {
  if (!eng) eng = synth_active_get();
  if (sk_voice_invalid(eng, voice) || mode < 0 || mode > 2)
    return SYNTH_INVALID_VOICE;
  SK_ENG_SV(eng).freq_mod_mode[voice] = mode;
  if (mode != 2) {
    SK_ENG_SV(eng).freq_mod_feedback_z1[voice] = 0.0f;
    SK_ENG_SV(eng).freq_mod_feedback_z2[voice] = 0.0f;
  }
  return 0;
}

int freq_feedback_set_ctx(skred_engine_t *eng, int voice, float amount) {
  if (!eng) eng = synth_active_get();
  if (sk_voice_invalid(eng, voice) || !isfinite(amount) ||
      amount < 0.0f || amount > 7.0f)
    return SYNTH_INVALID_VOICE;
  SK_ENG_SV(eng).freq_mod_feedback[voice] = amount;
  if (amount == 0.0f) {
    SK_ENG_SV(eng).freq_mod_feedback_z1[voice] = 0.0f;
    SK_ENG_SV(eng).freq_mod_feedback_z2[voice] = 0.0f;
  }
  return 0;
}

int wave_loop_ctx(skred_engine_t *eng, int voice, int state) {
  if (!eng) eng = synth_active_get();
  if (sk_voice_invalid(eng, voice)) return SYNTH_INVALID_VOICE;
  if (state < 0) {
    if (SK_ENG_SV(eng).loop_enabled[voice] == 0) state = 1;
    else state = 0;
  }
  SK_ENG_SV(eng).loop_enabled[voice] = state;
  SK_ENG_SV(eng).loop_active[voice] = state;
  SK_ENG_SV(eng).loop_stop_requested[voice] = 0;
  SK_ENG_SV(eng).loop_release_tail[voice] = 0;
  SK_ENG_SV(eng).loop_ended[voice] = 0;
  if (state) {
    SK_ENG_SV(eng).loop_bounded[voice] = SK_ENG_SV(eng).loop_count[voice] > 0;
    SK_ENG_SV(eng).loop_remaining[voice] = SK_ENG_SV(eng).loop_count[voice];
  } else {
    SK_ENG_SV(eng).loop_bounded[voice] = 0;
    SK_ENG_SV(eng).loop_remaining[voice] = 0;
  }
  osc_reclassify(eng, voice);
  return 0;
}

int wave_loop_count_ctx(skred_engine_t *eng, int voice, int count) {
  if (!eng) eng = synth_active_get();
  if (sk_voice_invalid(eng, voice) || count < 0) return SYNTH_INVALID_VOICE;
  SK_ENG_SV(eng).loop_count[voice] = count;
  SK_ENG_SV(eng).loop_enabled[voice] = 1;
  osc_reclassify(eng, voice);
  return 0;
}


int envelope_set_ctx(skred_engine_t *eng, int voice, float a, float d, float s, float r) {
  if (!eng) eng = &skred_global_engine;
  sk_auto_rt_t *prev_auto = eng->auto_rt ? sk_auto_rt_bind(eng->auto_rt) : NULL;
  int one_shot = (SK_ENG_SV(eng).amp_envelope_mode && SK_ENG_SV(eng).amp_envelope_mode[voice] == 1);
  int rc = sk3_env_adsr_set(voice, 0, SYNTH_OP_AMP_ENV, a, d, s, r, one_shot);
  if (eng->auto_rt) sk_auto_rt_bind(prev_auto);
  return rc;
}

int envelope_set(int voice, float a, float d, float s, float r) {
  return envelope_set_ctx(&skred_global_engine, voice, a, d, s, r);
}

// Set parameters - only recalculates coefficients if values changed
void mmf_set_params(skred_engine_t *engine, int n, float f, float resonance) {
    float max_f = (float)SK_ENG_SR(engine) * 0.45f;
    if (f > max_f) f = max_f;
    if (f < 10.0f) f = 10.0f;
    if (resonance < 0.1f) resonance = 0.1f;
    if (resonance > 20.0f) resonance = 20.0f;

    // Only recalculate if parameters changed
    if (
      f == SK_ENG_SV(engine).filter[n].last_freq &&
      resonance == SK_ENG_SV(engine).filter[n].last_resonance &&
      SK_ENG_SV(engine).filter_mode[n] == SK_ENG_SV(engine).filter[n].last_mode) {
        return;  // No work needed!
    }

    SK_ENG_SV(engine).filter[n].last_freq = f;
    SK_ENG_SV(engine).filter[n].last_resonance = resonance;
    SK_ENG_SV(engine).filter[n].last_mode = SK_ENG_SV(engine).filter_mode[n];

    int base_mode = SK_ENG_SV(engine).filter_mode[n] % 10;   // 1=LP,2=HP,3=BP,4=Notch,5=Allpass,6=LP+BP
    int character = SK_ENG_SV(engine).filter_mode[n] / 10;   // 0=clean,1=driven,2=screamer
    if (base_mode == 0) return;

    float g = tanf((float)M_PI * f / (float)SK_ENG_SR(engine));
    float k = 1.0f / resonance;
    if (character == 2) {
        k /= 1.6f;   // "screamer": pushes the resonant peak harder
    }
    float a1 = 1.0f / (1.0f + g * (g + k));
    float a2 = g * a1;
    float a3 = g * a2;

    SK_ENG_SV(engine).filter[n].a1 = a1;
    SK_ENG_SV(engine).filter[n].a2 = a2;
    SK_ENG_SV(engine).filter[n].a3 = a3;
    SK_ENG_SV(engine).filter[n].k = k;
    SK_ENG_SV(engine).filter[n].mode = base_mode;

    // Tier 2, cheap: character sets a post-filter drive amount.
    // drive == 0 lets mmf_process skip the extra work entirely.
    if (SK_ENG_SV(engine).filter_drive && SK_ENG_SV(engine).filter_drive[n] > 0.0f) {
      SK_ENG_SV(engine).filter[n].drive = SK_ENG_SV(engine).filter_drive[n];
    } else {
      switch (character) {
        case 1:  SK_ENG_SV(engine).filter[n].drive = 1.5f + resonance * 0.5f; break;  // "driven"/warm
        case 2:  SK_ENG_SV(engine).filter[n].drive = 1.2f; break;                       // a little bite on top of peak boost
        default: SK_ENG_SV(engine).filter[n].drive = 0.0f; break;                       // "clean" — zero added cost
      }
    }
}


// Initialize the filter with frequency and resonance
void mmf_init(skred_engine_t *engine, int n, float f, float resonance) {
    // Clear integrator states
    SK_ENG_SV(engine).filter[n].ic1eq = SK_ENG_SV(engine).filter[n].ic2eq = 0.0f;

    // Store parameters
    SK_ENG_SV(engine).filter[n].last_freq = -1.0f;  // Force coefficient calculation
    SK_ENG_SV(engine).filter[n].last_resonance = -1.0f;
    SK_ENG_SV(engine).filter[n].last_mode = -1;

    SK_ENG_SV(engine).filter_freq[n] = f;
    SK_ENG_SV(engine).filter_res[n] = resonance;

    // Calculate initial coefficients
    mmf_set_params(engine, n, f, resonance);
}

int voice_control_events_set(int voice, int enabled);

int voice_copy_ctx(skred_engine_t *eng, int v, int n) {
  if (!eng) eng = synth_active_get();
  if (sk_voice_invalid(eng, v) || sk_voice_invalid(eng, n)) return SYNTH_INVALID_VOICE;
#if defined(PULP_USE_MKSYNTH_GEN)
  voice_copy_gen_ctx(eng, n, v);
#endif
  wave_set_ctx(eng, n, SK_ENG_SV(eng).wave_table_index[v]);
  SK_ENG_SV(eng).source_type[n] = SK_ENG_SV(eng).source_type[v];
  SK_ENG_SV(eng).table_right[n] = SK_ENG_SV(eng).table_right[v];
  SK_ENG_SV(eng).sample_r[n] = SK_ENG_SV(eng).sample_r[v];
  SK_ENG_SV(eng).noise_type[n] = SK_ENG_SV(eng).noise_type[v];
  SK_ENG_SV(eng).noise_bits[n] = SK_ENG_SV(eng).noise_bits[v];
  SK_ENG_SV(eng).noise_tap[n] = SK_ENG_SV(eng).noise_tap[v];
  SK_ENG_SV(eng).noise_dac[n] = SK_ENG_SV(eng).noise_dac[v];
  SK_ENG_SV(eng).one_shot[n] = SK_ENG_SV(eng).one_shot[v];
  amp_set_ctx(eng, n, SK_ENG_SV(eng).user_amp[v]);
  freq_set_ctx(eng, n, SK_ENG_SV(eng).freq[v]);
  SK_ENG_SV(eng).mip_level[n] = SK_ENG_SV(eng).mip_level[v];
  SK_ENG_SV(eng).pitch_mode[n] = SK_ENG_SV(eng).pitch_mode[v];
  SK_ENG_SV(eng).last_midi_note[n] = SK_ENG_SV(eng).last_midi_note[v];
  SK_ENG_SV(eng).last_midi_cents[n] = SK_ENG_SV(eng).last_midi_cents[v];
  voice_control_events_set_ctx(eng, n, SK_ENG_SV(eng).control_events[v]);
  if (SK_ENG_SV(eng).wave_range_override[v])
    voice_wave_range_set_ctx(eng, n, SK_ENG_SV(eng).wave_range_start[v], SK_ENG_SV(eng).wave_range_end[v]);
  SK_ENG_SV(eng).loop_count[n] = SK_ENG_SV(eng).loop_count[v];
  wave_loop_ctx(eng, n, SK_ENG_SV(eng).loop_enabled[v]);
  wave_dir_ctx(eng, n, SK_ENG_SV(eng).direction[v]);
  SK_ENG_SV(eng).pingpong_reverse[n] = SK_ENG_SV(eng).pingpong_reverse[v];
  if (SK_ENG_SV(eng).loop_override[v])
    voice_loop_points_set_ctx(eng, n, SK_ENG_SV(eng).loop_start[v], SK_ENG_SV(eng).loop_end[v]);
  osc_reclassify(eng, n);
  for (int i = 0; i < SYNTH_VOICE_LINKS_MAX; i++) {
    SK_ENG_SV(eng).link_midi[i][n] = SK_ENG_SV(eng).link_midi[i][v];
  }
  SK_ENG_SV(eng).midi_transpose[n] = SK_ENG_SV(eng).midi_transpose[v];
  SK_ENG_SV(eng).midi_cents[n] = SK_ENG_SV(eng).midi_cents[v];
  if (SK_ENG_SV(eng).freq_ratio) SK_ENG_SV(eng).freq_ratio[n] = SK_ENG_SV(eng).freq_ratio[v];
  if (SK_ENG_SV(eng).grain_enable) SK_ENG_SV(eng).grain_enable[n] = SK_ENG_SV(eng).grain_enable[v];
  if (SK_ENG_SV(eng).grain_size_ms) SK_ENG_SV(eng).grain_size_ms[n] = SK_ENG_SV(eng).grain_size_ms[v];
  if (SK_ENG_SV(eng).grain_pitch) SK_ENG_SV(eng).grain_pitch[n] = SK_ENG_SV(eng).grain_pitch[v];
  if (SK_ENG_SV(eng).grain_tempo) SK_ENG_SV(eng).grain_tempo[n] = SK_ENG_SV(eng).grain_tempo[v];
  if (SK_ENG_SV(eng).grain_jitter_ms) SK_ENG_SV(eng).grain_jitter_ms[n] = SK_ENG_SV(eng).grain_jitter_ms[v];
  if (SK_ENG_SV(eng).freq_offset_hz) SK_ENG_SV(eng).freq_offset_hz[n] = SK_ENG_SV(eng).freq_offset_hz[v];
  sk3_env_copy_lane_ctx(eng, n, v, 0);
  for (int i = 0; i < SYNTH_VOICE_LINKS_MAX; i++) {
    SK_ENG_SV(eng).link_velo[i][n] = SK_ENG_SV(eng).link_velo[i][v];
    SK_ENG_SV(eng).link_sync[i][n] = SK_ENG_SV(eng).link_sync[i][v];
  }
  SK_ENG_SV(eng).link_trig[n] = SK_ENG_SV(eng).link_trig[v];
  SK_ENG_SV(eng).link_trig_samp[n] = SK_ENG_SV(eng).link_trig_samp[v];
  //
  pan_set_ctx(eng, n, SK_ENG_SV(eng).pan[v]);
  delay_send_set(eng, n, SK_ENG_SV(eng).delay_send[v]);
  if (SK_ENG_SV(eng).chorus_send) SK_ENG_SV(eng).chorus_send[n] = SK_ENG_SV(eng).chorus_send[v];
  if (SK_ENG_SV(eng).reverb_send) SK_ENG_SV(eng).reverb_send[n] = SK_ENG_SV(eng).reverb_send[v];
  amp_mod_set_ctx(eng, n, SK_ENG_SV(eng).amp_mod_osc[v], SK_ENG_SV(eng).amp_mod_depth[v], SK_ENG_SV(eng).amp_mod_adder[v]);
  freq_mod_set_ctx(eng, n, SK_ENG_SV(eng).freq_mod_osc[v], SK_ENG_SV(eng).freq_mod_depth[v], SK_ENG_SV(eng).freq_mod_adder[v]);
  freq_mod_mode_set_ctx(eng, n, SK_ENG_SV(eng).freq_mod_mode[v]);
  freq_feedback_set_ctx(eng, n, SK_ENG_SV(eng).freq_mod_feedback[v]);
  SK_ENG_SV(eng).freq_mod_feedback_z1[n] = 0.0f;
  SK_ENG_SV(eng).freq_mod_feedback_z2[n] = 0.0f;
  wave_quant_ctx(eng, n, SK_ENG_SV(eng).quantize[v]);
  SK_ENG_SV(eng).sample_hold_ratio[n] = SK_ENG_SV(eng).sample_hold_ratio[v];
  SK_ENG_SV(eng).sample_hold_mode[n] = SK_ENG_SV(eng).sample_hold_mode[v];
  SK_ENG_SV(eng).sample_hold_count[n] = SK_ENG_SV(eng).sample_hold_count[v];
  SK_ENG_SV(eng).sample_hold[n] = SK_ENG_SV(eng).sample_hold[v];
  SK_ENG_SV(eng).sample_hold_smooth[n] = SK_ENG_SV(eng).sample_hold_smooth[v];
  SK_ENG_SV(eng).sample_hold_jitter_target[n] = SK_ENG_SV(eng).sample_hold_jitter_target[v];
  cz_set_ctx(eng, n, SK_ENG_SV(eng).cz_mode[v], SK_ENG_SV(eng).cz_distortion[v]);
  cmod_set_ctx(eng, n, SK_ENG_SV(eng).cz_mod_osc[v], SK_ENG_SV(eng).cz_mod_depth[v]);
  SK_ENG_SV(eng).use_cz_envelope[n] = SK_ENG_SV(eng).use_cz_envelope[v];
  SK_ENG_SV(eng).cz_env_depth[n] = SK_ENG_SV(eng).cz_env_depth[v];
  sk3_env_copy_lane_ctx(eng, n, v, 3);
  SK_ENG_SV(eng).use_freq_envelope[n] = SK_ENG_SV(eng).use_freq_envelope[v];
  SK_ENG_SV(eng).freq_env_depth[n] = SK_ENG_SV(eng).freq_env_depth[v];
  sk3_env_copy_lane_ctx(eng, n, v, 2);
  pulse_width_set_ctx(eng, n, SK_ENG_SV(eng).pulse_width[v]);
  pwm_mod_set_ctx(eng, n, SK_ENG_SV(eng).pwm_mod_osc[v], SK_ENG_SV(eng).pwm_mod_depth[v]);
  SK_ENG_SV(eng).use_pwm_envelope[n] = SK_ENG_SV(eng).use_pwm_envelope[v];
  SK_ENG_SV(eng).pwm_env_depth[n] = SK_ENG_SV(eng).pwm_env_depth[v];
  sk3_env_copy_lane_ctx(eng, n, v, 4);
  SK_ENG_SV(eng).filter_mode[n] = SK_ENG_SV(eng).filter_mode[v];
  mmf_init(eng, n, SK_ENG_SV(eng).filter_freq[v], SK_ENG_SV(eng).filter_res[v]);
  SK_ENG_SV(eng).phase_inc[n] = SK_ENG_SV(eng).phase_inc[v];
  SK_ENG_SV(eng).glissando_enable[n] = SK_ENG_SV(eng).glissando_enable[v];
  SK_ENG_SV(eng).glissando_mode[n] = SK_ENG_SV(eng).glissando_mode[v];
  SK_ENG_SV(eng).glissando_delta[n] = SK_ENG_SV(eng).glissando_delta[v];
  SK_ENG_SV(eng).glissando_speed[n] = SK_ENG_SV(eng).glissando_speed[v];
  SK_ENG_SV(eng).glissando_target[n] = SK_ENG_SV(eng).glissando_target[v];
  SK_ENG_SV(eng).glissando_time[n] = SK_ENG_SV(eng).glissando_time[v];
  SK_ENG_SV(eng).use_filter_envelope[n] = SK_ENG_SV(eng).use_filter_envelope[v];
  SK_ENG_SV(eng).filter_env_depth[n] = SK_ENG_SV(eng).filter_env_depth[v];
  if (SK_ENG_SV(eng).filter_keytrack) SK_ENG_SV(eng).filter_keytrack[n] = SK_ENG_SV(eng).filter_keytrack[v];
  sk3_env_copy_lane_ctx(eng, n, v, 1);
  for (int l = 5; l < AUTO_LANES_PER_VOICE; l++) {
    sk3_env_copy_lane_ctx(eng, n, v, l);
  }
  SK_ENG_SV(eng).ring_osc[n] = SK_ENG_SV(eng).ring_osc[v];
  SK_ENG_SV(eng).ring_amount[n] = SK_ENG_SV(eng).ring_amount[v];
  freq_bend_param_set_ctx(eng, n, SK_ENG_SV(eng).freq_bend_range[v], SK_ENG_SV(eng).freq_bend_offset[v]);
  freq_bend_set_ctx(eng, n, SK_ENG_SV(eng).freq_bend[v]);
  amp_bend_param_set_ctx(eng, n, SK_ENG_SV(eng).amp_bend_range[v], SK_ENG_SV(eng).amp_bend_offset[v]);
  amp_bend_set_ctx(eng, n, SK_ENG_SV(eng).amp_bend[v]);
  //
  // TODO stuff is missing from here...
  //
  return 0;
}

int voice_copy(int v, int n) {
  return voice_copy_ctx(&skred_global_engine, v, n);
}

double midi2hz(float midi_note, double cents) {
    // 440Hz is the standard reference for MIDI note 69 (A4)
    const double reference_pitch = 440.0;
    const float reference_note = 69;

    // We add the cents divided by 100 to the note number 
    // to get a "fractional" MIDI note.
    double fractional_note = (double)midi_note + (cents / 100.0);

    // Calculate frequency: f = 440 * 2^((n - 69) / 12)
    return reference_pitch * pow(2.0, (fractional_note - reference_note) / 12.0);
}

int voice_set_ctx(skred_engine_t *eng, int n, int *old_voice) {
  if (!eng) eng = synth_active_get();
  if (sk_voice_invalid(eng, n)) return SYNTH_INVALID_VOICE;
  if (old_voice) *old_voice = n;
  return 0;
}

int voice_control_events_set_ctx(skred_engine_t *eng, int voice, int enabled) {
  if (!eng) eng = synth_active_get();
  if (sk_voice_invalid(eng, voice)) return SYNTH_INVALID_VOICE;
  SK_ENG_SV(eng).control_events[voice] = enabled ? 1 : 0;
  if (!SK_ENG_SV(eng).control_events[voice]) synth_emit_voice_reset(voice);
  return 0;
}

int voice_trigger_ctx(skred_engine_t *eng, int voice) {
  if (!eng) eng = synth_active_get();
  if (sk_voice_invalid(eng, voice)) return SYNTH_INVALID_VOICE;
  osc_trigger(eng, voice);
  synth_emit_voice_event(SKRED_CONTROL_EVENT_VOICE_TRIGGER,
    SAMPLE_COUNT_GET(), voice);
  return 0;
}

int wave_default_ctx(skred_engine_t *eng, int voice) {
  if (!eng) eng = synth_active_get();
  if (sk_voice_invalid(eng, voice)) return SYNTH_INVALID_VOICE;
  float g = midi2hz((float)SK_ENG_SV(eng).midi_note[voice], 0);
  SK_ENG_SV(eng).freq[voice] = g;
  SK_ENG_SV(eng).note[voice] = (float)SK_ENG_SV(eng).midi_note[voice];
  osc_set_freq(eng, voice, g);
  return 0;
}

int freq_ratio_set_ctx(skred_engine_t *eng, int voice, float ratio, float offset_hz) {
  if (!eng) eng = synth_active_get();
  if (sk_voice_invalid(eng, voice) || !isfinite(ratio) || !isfinite(offset_hz)) {
    return SYNTH_INVALID_VOICE;
  }
  if (ratio < 0.001f) ratio = 0.001f;
  if (ratio > 64.0f) ratio = 64.0f;
  if (offset_hz < -20000.0f) offset_hz = -20000.0f;
  if (offset_hz > 20000.0f) offset_hz = 20000.0f;
  if (SK_ENG_SV(eng).freq_ratio) SK_ENG_SV(eng).freq_ratio[voice] = ratio;
  if (SK_ENG_SV(eng).freq_offset_hz) SK_ENG_SV(eng).freq_offset_hz[voice] = offset_hz;
  osc_set_freq(eng, voice, SK_ENG_SV(eng).freq[voice]);
  return 0;
}

int freq_midi_ctx(skred_engine_t *eng, int voice, float note, float cents) {
  if (!eng) eng = synth_active_get();
  if (sk_voice_invalid(eng, voice) || !isfinite(note) || !isfinite(cents))
    return SYNTH_INVALID_VOICE;
  SK_ENG_SV(eng).last_midi_note[voice] = note;
  SK_ENG_SV(eng).last_midi_cents[voice] = cents;
  if (note >= 0.0 && note <= 127.0) {
    if (SK_ENG_SV(eng).midi_transpose[voice]) note += SK_ENG_SV(eng).midi_transpose[voice];
    float g = midi2hz(note, SK_ENG_SV(eng).midi_cents[voice] + cents);
    int rc = freq_set_ctx(eng, voice, g);
    SK_ENG_SV(eng).pitch_mode[voice] = PITCH_MODE_NOTE;
    return rc;
  } else if (note < 0.0) {
    int rc = freq_set_ctx(eng, voice, 0.0f);
    SK_ENG_SV(eng).pitch_mode[voice] = PITCH_MODE_NOTE;
    return rc;
  }
  return SK_ERR_OUT_OF_RANGE;
}

int envelope_velocity(int voice, float f);

void voice_reset_ctx(skred_engine_t *eng, int i) {
  if (!eng) eng = synth_active_get();
  auto_voice_reset(i);
#if defined(PULP_USE_MKSYNTH_GEN)
  wave_reset_gen_ctx(eng, i);
#endif
  SK_ENG_SV(eng).table_rate[i] = 0;
  SK_ENG_SV(eng).table_size[i] = 0;
  SK_ENG_SV(eng).sample[i] = 0;
  SK_ENG_SV(eng).finished[i] = 1;
  SK_ENG_SV(eng).noise_type[i] = 0;
  SK_ENG_SV(eng).noise_bits[i] = 23;
  SK_ENG_SV(eng).noise_tap[i] = 17;
  SK_ENG_SV(eng).noise_dac[i] = 1;
  SK_ENG_SV(eng).noise_lfsr[i] = 1;
  SK_ENG_SV(eng).noise_sample[i] = 0.0f;
  SK_ENG_SV(eng).mip_level[i] = -1;
  SK_ENG_SV(eng).amp[i] = 1.0f;
  SK_ENG_SV(eng).user_amp[i] = 0.0f;
  SK_ENG_SV(eng).use_amp_envelope[i] = 1;
  voice_control_events_set_ctx(eng, i, 0);
  SK_ENG_SV(eng).disconnect[i] = 0;
  SK_ENG_SV(eng).direction[i] = 0;
  SK_ENG_SV(eng).pingpong_reverse[i] = 0;
  SK_ENG_SV(eng).loop_enabled[i] = 0;
  SK_ENG_SV(eng).loop_count[i] = 0;
  SK_ENG_SV(eng).loop_bounded[i] = 0;
  SK_ENG_SV(eng).loop_remaining[i] = 0;
  SK_ENG_SV(eng).loop_active[i] = 0;
  SK_ENG_SV(eng).loop_stop_requested[i] = 0;
  SK_ENG_SV(eng).loop_release_tail[i] = 0;
  SK_ENG_SV(eng).loop_ended[i] = 0;
  SK_ENG_SV(eng).loop_override[i] = 0;
  SK_ENG_SV(eng).playback_class[i] = OSC_PLAYBACK_GENERAL;
  SK_ENG_SV(eng).source_type[i] = OSC_SOURCE_WAVETABLE;
  SK_ENG_SV(eng).table_right[i] = NULL;
  SK_ENG_SV(eng).sample_r[i] = 0.0f;
  if (SK_ENG_SV(eng).paused) SK_ENG_SV(eng).paused[i] = 0;
  if (SK_ENG_SV(eng).pause_gain) SK_ENG_SV(eng).pause_gain[i] = 1.0f;
  if (SK_ENG_SV(eng).cue_cursor) SK_ENG_SV(eng).cue_cursor[i] = 0;
  if (SK_ENG_SV(eng).channel_pair) SK_ENG_SV(eng).channel_pair[i] = 0;
  SK_ENG_SV(eng).amp_envelope_mode[i] = 0; // exp
  if (SK_ENG_SV(eng).amp_env_val) SK_ENG_SV(eng).amp_env_val[i] = 1.0f;
  if (SK_ENG_SV(eng).filter_env_val) SK_ENG_SV(eng).filter_env_val[i] = 0.0f;
  if (SK_ENG_SV(eng).freq_env_val) SK_ENG_SV(eng).freq_env_val[i] = 0.0f;
  if (SK_ENG_SV(eng).cz_env_val) SK_ENG_SV(eng).cz_env_val[i] = 0.0f;
  if (SK_ENG_SV(eng).pwm_env_val) SK_ENG_SV(eng).pwm_env_val[i] = 0.0f;
  if (SK_ENG_SV(eng).amp_lfo_val) SK_ENG_SV(eng).amp_lfo_val[i] = 0.0f;
  if (SK_ENG_SV(eng).filter_lfo_val) SK_ENG_SV(eng).filter_lfo_val[i] = 0.0f;
  if (SK_ENG_SV(eng).freq_lfo_val) SK_ENG_SV(eng).freq_lfo_val[i] = 0.0f;
  if (SK_ENG_SV(eng).cz_lfo_val) SK_ENG_SV(eng).cz_lfo_val[i] = 0.0f;
  if (SK_ENG_SV(eng).pwm_lfo_val) SK_ENG_SV(eng).pwm_lfo_val[i] = 0.0f;
  if (SK_ENG_SV(eng).env_velocity) SK_ENG_SV(eng).env_velocity[i] = 1.0f;
  if (SK_ENG_SV(eng).amp_env_was_active) SK_ENG_SV(eng).amp_env_was_active[i] = 0;
  sk3_env_reset_voice(i);
  SK_ENG_SV(eng).freq[i] = 440.0f;
  SK_ENG_SV(eng).midi_note[i] = 69.0f;
  SK_ENG_SV(eng).last_midi_note[i] = 69.0f;
  SK_ENG_SV(eng).last_midi_cents[i] = 0.0f;
  SK_ENG_SV(eng).pitch_mode[i] = PITCH_MODE_FREQ;
  SK_ENG_SV(eng).midi_transpose[i] = 0;
  SK_ENG_SV(eng).midi_cents[i] = 0;
  if (SK_ENG_SV(eng).freq_ratio) SK_ENG_SV(eng).freq_ratio[i] = 1.0f;
  if (SK_ENG_SV(eng).freq_offset_hz) SK_ENG_SV(eng).freq_offset_hz[i] = 0.0f;
  for (int j = 0; j < SYNTH_VOICE_LINKS_MAX; j++) {
    SK_ENG_SV(eng).link_midi[j][i] = -1;
    SK_ENG_SV(eng).link_velo[j][i] = -1;
    SK_ENG_SV(eng).link_sync[j][i] = -1;
  }
  SK_ENG_SV(eng).sync_blep[i] = 0.0f;
  SK_ENG_SV(eng).link_trig[i] = -1;
  SK_ENG_SV(eng).link_trig_samp[i] = 0;
  SK_ENG_SV(eng).freq_bend[i] = 0.0f;
  SK_ENG_SV(eng).freq_bend_range[i] = 2.0f;
  SK_ENG_SV(eng).freq_bend_offset[i] = 0.0f;
  SK_ENG_SV(eng).amp_bend[i] = 0.0f;
  SK_ENG_SV(eng).amp_bend_range[i] = 12.0f;
  SK_ENG_SV(eng).amp_bend_offset[i] = 0.0f;
  osc_set_wave_table_index(eng, i, WAVE_TABLE_SINE);
  SK_ENG_SV(eng).mip_level[i] = -1;
  if (SK_ENG_SW(eng).data) SK_ENG_SV(eng).table[i] = SK_ENG_SW(eng).data[WAVE_TABLE_SINE];
  //
  SK_ENG_SV(eng).pan[i] = 0;
  SK_ENG_SV(eng).pan_left[i] = 0.5f;
  SK_ENG_SV(eng).pan_right[i] = 0.5f;
  SK_ENG_SV(eng).delay_send[i] = 0.0f;
  if (SK_ENG_SV(eng).chorus_send) SK_ENG_SV(eng).chorus_send[i] = 0.0f;
  if (SK_ENG_SV(eng).reverb_send) SK_ENG_SV(eng).reverb_send[i] = 0.0f;
  // pan smoothing?
  SK_ENG_SV(eng).amp_mod_osc[i] = -1;
  SK_ENG_SV(eng).amp_mod_depth[i] = 0.0f;
  SK_ENG_SV(eng).amp_mod_adder[i] = 0.0f;
  SK_ENG_SV(eng).freq_mod_osc[i] = -1;
  SK_ENG_SV(eng).freq_mod_depth[i] = 0.0f;
  SK_ENG_SV(eng).freq_mod_adder[i] = 0.0f;
  SK_ENG_SV(eng).freq_mod_mode[i] = 0;
  SK_ENG_SV(eng).freq_mod_feedback[i] = 0.0f;
  SK_ENG_SV(eng).freq_mod_feedback_z1[i] = 0.0f;
  SK_ENG_SV(eng).freq_mod_feedback_z2[i] = 0.0f;
  SK_ENG_SV(eng).freq_scale[i] = 1.0f;
  SK_ENG_SV(eng).quantize[i] = 0;
  SK_ENG_SV(eng).filter_mode[i] = 0;
  SK_ENG_SV(eng).filter_update_counter[i] = FILTER_UC;
  mmf_init(eng, i, 8000.0f, 0.707f);
  SK_ENG_SV(eng).use_filter_envelope[i]   = 0;
  SK_ENG_SV(eng).filter_env_depth[i]      = 0.0f;
  if (SK_ENG_SV(eng).filter_keytrack) SK_ENG_SV(eng).filter_keytrack[i] = 0.0f;
  SK_ENG_SV(eng).use_freq_envelope[i]     = 0;
  SK_ENG_SV(eng).freq_env_depth[i]        = 0.0f;
  //
  SK_ENG_SV(eng).smoother_enable[i] = 1;
  SK_ENG_SV(eng).smoother_gain[i] = SK_ENG_SV(eng).amp[i];
  SK_ENG_SV(eng).smoother_smoothing[i] = SMOOTH_DEFAULT;
  SK_ENG_SV(eng).smoother_mode[i] = 0;
  SK_ENG_SV(eng).smoother_delta[i] = 0.0f;
  //
  SK_ENG_SV(eng).phase_inc[i] = 1e-9; // ??here??
  SK_ENG_SV(eng).glissando_enable[i] = 0;
  SK_ENG_SV(eng).glissando_mode[i] = 0;
  SK_ENG_SV(eng).glissando_delta[i] = 0.0f;
  SK_ENG_SV(eng).glissando_speed[i] = 1.0f;
  SK_ENG_SV(eng).glissando_target[i] = 0.0f; // SK_ENG_SV(eng).freq[i]; // maybe 0.0f???
  SK_ENG_SV(eng).record[i] = 0;
  atomic_store_int(&SK_ENG_SV(eng).record_pending[i], 0);
  SK_ENG_SV(eng).ring_osc[i] = -1;
  SK_ENG_SV(eng).ring_amount[i] = 0.0;
  SK_ENG_SV(eng).cz_mode[i] = 0;
  SK_ENG_SV(eng).cz_mod_osc[i] = -1;
  SK_ENG_SV(eng).cz_mod_depth[i] = 0.0f;
  SK_ENG_SV(eng).cz_distortion[i] = 0.0f;
  SK_ENG_SV(eng).use_cz_envelope[i] = 0;
  SK_ENG_SV(eng).cz_env_depth[i] = 0.0f;
  SK_ENG_SV(eng).pulse_width[i] = 0.5f;
  SK_ENG_SV(eng).pwm_mod_osc[i] = -1;
  SK_ENG_SV(eng).pwm_mod_depth[i] = 0.0f;
  SK_ENG_SV(eng).use_pwm_envelope[i] = 0;
  SK_ENG_SV(eng).pwm_env_depth[i] = 0.0f;
  SK_ENG_SV(eng).text[i][0] = '\0';
  if (SK_ENG_SV(eng).grain_enable) SK_ENG_SV(eng).grain_enable[i] = 0;
  if (SK_ENG_SV(eng).grain_size_ms) SK_ENG_SV(eng).grain_size_ms[i] = 25.0f;
  if (SK_ENG_SV(eng).grain_pitch) SK_ENG_SV(eng).grain_pitch[i] = 1.0f;
  if (SK_ENG_SV(eng).grain_tempo) SK_ENG_SV(eng).grain_tempo[i] = 1.0f;
  if (SK_ENG_SV(eng).grain_jitter_ms) SK_ENG_SV(eng).grain_jitter_ms[i] = 0.0f;
  synth_grain_voice_reset_ctx(eng, i);
}

void voice_reset(int i) {
  voice_reset_ctx(&skred_global_engine, i);
}

void voice_init_ctx(skred_engine_t *eng) {
  if (!eng) eng = synth_active_get();
  for (int i = 0; i < SK_ENG_CFG_C(eng).voice_max; i++) {
    voice_reset_ctx(eng, i);
  }
}

void voice_init(void) {
  voice_init_ctx(&skred_global_engine);
}

int wave_reset_ctx(skred_engine_t *eng, int voice) {
  if (!eng) eng = synth_active_get();
  if (voice < 0) voice_init_ctx(eng);
  else if (voice < SK_ENG_CFG_C(eng).voice_max) voice_reset_ctx(eng, voice);
  else return SYNTH_INVALID_VOICE;
  return 0;
}

int wave_reset(int voice) {
  return wave_reset_ctx(&skred_global_engine, voice);
}

int voice_channel_pair_set_ctx(skred_engine_t *eng, int voice, int pair) {
  if (!eng) eng = synth_active_get();
    if (sk_voice_invalid(eng, voice)) return SYNTH_INVALID_VOICE;
    if (pair < 0) pair = 0;
    if (SK_ENG_SV(eng).channel_pair) SK_ENG_SV(eng).channel_pair[voice] = pair;
    int wave = SK_ENG_SV(eng).wave_table_index[voice];
    if (!sk_wave_invalid(eng, wave)) {
        int ch_left = pair * 2;
        int ch_right = pair * 2 + 1;
        if (SK_ENG_SW(eng).channels_data && SK_ENG_SW(eng).channels_data[wave] && ch_right < SK_ENG_SW(eng).channels[wave]) {
            SK_ENG_SV(eng).table[voice] = SK_ENG_SW(eng).channels_data[wave][ch_left];
            if (SK_ENG_SV(eng).table_right) SK_ENG_SV(eng).table_right[voice] = SK_ENG_SW(eng).channels_data[wave][ch_right];
        } else if (SK_ENG_SW(eng).data_right && SK_ENG_SW(eng).channels && SK_ENG_SW(eng).channels[wave] == 2 && pair == 0) {
            SK_ENG_SV(eng).table[voice] = SK_ENG_SW(eng).data[wave];
            if (SK_ENG_SV(eng).table_right) SK_ENG_SV(eng).table_right[voice] = SK_ENG_SW(eng).data_right[wave];
        } else {
            SK_ENG_SV(eng).table[voice] = SK_ENG_SW(eng).data[wave];
            if (SK_ENG_SV(eng).table_right) SK_ENG_SV(eng).table_right[voice] = NULL;
        }
    }
    return 0;
}

int voice_channel_pair_get_ctx(const skred_engine_t *eng, int voice) {
  if (!eng) eng = synth_active_get();
    if (sk_voice_invalid(eng, voice) || !SK_ENG_SV_C(eng).channel_pair) return 0;
    return SK_ENG_SV_C(eng).channel_pair[voice];
}

int voice_jump_to_cue_ctx(skred_engine_t *eng, int voice, int cue_idx) {
  if (!eng) eng = synth_active_get();
    if (sk_voice_invalid(eng, voice)) return SYNTH_INVALID_VOICE;
    int wave = SK_ENG_SV(eng).wave_table_index[voice];
    if (sk_wave_invalid(eng, wave) || !SK_ENG_SW(eng).cues || !SK_ENG_SW(eng).num_cues || !SK_ENG_SW(eng).cues[wave]) {
        return -1;
    }
    if (cue_idx < 0 || cue_idx >= SK_ENG_SW(eng).num_cues[wave]) {
        return -1;
    }
    sk_cue_t *c = &SK_ENG_SW(eng).cues[wave][cue_idx];
    SK_ENG_SV(eng).phase[voice] = (double)c->start;
    if (SK_ENG_SV(eng).cue_cursor) SK_ENG_SV(eng).cue_cursor[voice] = cue_idx;
    double gpos = (double)c->start;
    if (SK_ENG_SV(eng).wave_range_override && SK_ENG_SV(eng).wave_range_override[voice]) {
        int ws = SK_ENG_SV(eng).wave_range_start[voice];
        int we = SK_ENG_SV(eng).wave_range_end[voice];
        if (ws >= 0 && we > ws) {
            gpos -= (double)ws;
            if (gpos < 0.0) gpos = 0.0;
            if (gpos >= (double)(we - ws)) gpos = 0.0;
        }
    }
    synth_grain_voice_seek_ctx(eng, voice, gpos);
    return 0;
}

int voice_jump_to_cue_label_ctx(skred_engine_t *eng, int voice, const char *label) {
  if (!eng) eng = synth_active_get();
    if (sk_voice_invalid(eng, voice) || !label) return SYNTH_INVALID_VOICE;
    int wave = SK_ENG_SV(eng).wave_table_index[voice];
    if (sk_wave_invalid(eng, wave) || !SK_ENG_SW(eng).cues || !SK_ENG_SW(eng).num_cues || !SK_ENG_SW(eng).cues[wave]) {
        return -1;
    }
    for (int i = 0; i < SK_ENG_SW(eng).num_cues[wave]; i++) {
        if (strcmp(SK_ENG_SW(eng).cues[wave][i].label, label) == 0) {
            return voice_jump_to_cue_ctx(eng, voice, i);
        }
    }
    return -1;
}

int envelope_velocity_ctx(skred_engine_t *eng, int voice, float f) {
  if (!eng) eng = synth_active_get();
    if (sk_voice_invalid(eng, voice)) return SYNTH_INVALID_VOICE;
    uint64_t sc = atomic_load_uint64(&eng->sample_count);
    sk_auto_rt_t *prev_auto = eng->auto_rt ? sk_auto_rt_bind(eng->auto_rt) : NULL;
    if (skode_float_is_tie(f)) {
        if (SK_ENG_SV(eng).paused && SK_ENG_SV(eng).paused[voice]) {
            SK_ENG_SV(eng).paused[voice] = 0;
            synth_emit_voice_event(SKRED_CONTROL_EVENT_VOICE_TRIGGER, sc, voice);
        } else {
            if (SK_ENG_SV(eng).paused) SK_ENG_SV(eng).paused[voice] = 1;
            synth_emit_voice_event(SKRED_CONTROL_EVENT_VOICE_RELEASE, sc, voice);
        }
        if (eng->auto_rt) sk_auto_rt_bind(prev_auto);
        return 0;
    }
    if (SK_ENG_SV(eng).paused) SK_ENG_SV(eng).paused[voice] = 0;
    if (isnan(f)) f = 0.0f;
    if (f < 0 && SK_ENG_SV(eng).one_shot[voice]) {
        SK_ENG_SV(eng).loop_stop_requested[voice] = 0;
        SK_ENG_SV(eng).loop_release_tail[voice] = 0;
        auto_lane_stop(voice, 0);
        auto_lane_stop(voice, 1);
        auto_lane_stop(voice, 3);
        if (SK_ENG_SV(eng).amp_env_was_active) SK_ENG_SV(eng).amp_env_was_active[voice] = 0;
        SK_ENG_SV(eng).finished[voice] = 1;
        SK_ENG_SV(eng).sample[voice] = 0.0f;
        if (SK_ENG_SV(eng).sample_r) SK_ENG_SV(eng).sample_r[voice] = 0.0f;
        synth_emit_voice_event(SKRED_CONTROL_EVENT_VOICE_RELEASE, sc, voice);
        if (eng->auto_rt) sk_auto_rt_bind(prev_auto);
        return 0;
    }
    if (f == 0) {
        int one_shot_loop_release = SK_ENG_SV(eng).one_shot[voice] && SK_ENG_SV(eng).loop_active[voice];
        if (one_shot_loop_release) {
            SK_ENG_SV(eng).loop_stop_requested[voice] = 1;
            SK_ENG_SV(eng).loop_release_tail[voice] = 1;
        }
        synth_emit_voice_event(SKRED_CONTROL_EVENT_VOICE_RELEASE, sc, voice);
        if (!one_shot_loop_release) {
            auto_voice_release(voice);
            if (envelope_is_flat(voice) && SK_ENG_SV(eng).env_velocity) {
                SK_ENG_SV(eng).env_velocity[voice] = 0.0f;
            }
        }
    } else {
      SK_ENG_SV(eng).use_amp_envelope[voice] = !envelope_is_flat(voice);
      SK_ENG_SV(eng).finished[voice] = 0;
      SK_ENG_SV(eng).freq_mod_feedback_z1[voice] = 0.0f;
      SK_ENG_SV(eng).freq_mod_feedback_z2[voice] = 0.0f;
      if (SK_ENG_SV(eng).env_velocity) SK_ENG_SV(eng).env_velocity[voice] = f;
      if (SK_ENG_SV(eng).amp_env_was_active) SK_ENG_SV(eng).amp_env_was_active[voice] = auto_lane_is_attached(voice, 0) ? 1 : 0;
      if (SK_ENG_SV(eng).one_shot[voice]) {
          osc_trigger(eng, voice);
          if (SK_ENG_SV(eng).grain_enable && SK_ENG_SV(eng).grain_enable[voice]) synth_grain_voice_reset_ctx(eng, voice);
      }
      synth_emit_voice_event(SKRED_CONTROL_EVENT_VOICE_TRIGGER, sc, voice);
      auto_voice_trigger(voice);
    }
    if (eng->auto_rt) sk_auto_rt_bind(prev_auto);
    return 0;
}

int mmf_set_freq(skred_engine_t *engine, int n, float f) {
  SK_ENG_SV(engine).filter_freq[n] = f;
  mmf_set_params(engine, n, f, SK_ENG_SV(engine).filter_res[n]);
  return 0;
}

int mmf_set_res(skred_engine_t *engine, int n, float res) {
  if (res > 0) {
    SK_ENG_SV(engine).filter_res[n] = res;
    mmf_set_params(engine, n, SK_ENG_SV(engine).filter_freq[n], res);
  }
  return 0;
}

int mmf_set_drive(skred_engine_t *engine, int n, float drive) {
  if (n < 0 || n >= SK_ENG_CFG_C(engine).voice_max) return -1;
  if (drive < 0.0f) drive = 0.0f;
  if (drive > 10.0f) drive = 10.0f;
  if (SK_ENG_SV(engine).filter_drive) SK_ENG_SV(engine).filter_drive[n] = drive;
  SK_ENG_SV(engine).filter[n].drive = drive;
  return 0;
}

void normalize_preserve_zero(float *data, int length) {
  if (length == 0) return;

  // Find the maximum absolute value
  float max_abs = 0.0f;
  for (int i = 0; i < length; i++) {
    float abs_val = fabsf(data[i]);
    if (abs_val > max_abs) {
      max_abs = abs_val;
    }
  }

  // Avoid division by zero
  if (max_abs == 0.0) {
    return;  // All values are zero, nothing to normalize
  }

  // Scale all values by the same factor
  float scale_factor = 1.0f / max_abs;
  for (int i = 0; i < length; i++) {
    data[i] *= scale_factor;
  }
}

#define SIZE_SINE (4096)


int mod_voice_invalid_ctx(const skred_engine_t *eng, int voice) {
  if (!eng) eng = &skred_global_engine;
  return voice < -1 || voice >= eng->config.voice_max;
}

int mod_voice_invalid(int voice) {
  return mod_voice_invalid_ctx(&skred_global_engine, voice);
}

int cz_set(int v, int n, float f) { return cz_set_ctx(&skred_global_engine, v, n, f); }
int cmod_set(int voice, int o, float f) { return cmod_set_ctx(&skred_global_engine, voice, o, f); }
int pulse_width_set(int voice, float pw) { return pulse_width_set_ctx(&skred_global_engine, voice, pw); }
int pwm_mod_set(int voice, int o, float depth) { return pwm_mod_set_ctx(&skred_global_engine, voice, o, depth); }
int amp_set(int voice, float f) { return amp_set_ctx(&skred_global_engine, voice, f); }
int freq_bend_set(int voice, float val) { return freq_bend_set_ctx(&skred_global_engine, voice, val); }
int freq_bend_param_set(int voice, float range, float offset) { return freq_bend_param_set_ctx(&skred_global_engine, voice, range, offset); }
int amp_bend_set(int voice, float val) { return amp_bend_set_ctx(&skred_global_engine, voice, val); }
int amp_bend_param_set(int voice, float range, float offset) { return amp_bend_param_set_ctx(&skred_global_engine, voice, range, offset); }
int pan_set(int voice, float f) { return pan_set_ctx(&skred_global_engine, voice, f); }
int wave_quant(int voice, int n) { return wave_quant_ctx(&skred_global_engine, voice, n); }
int freq_set(int voice, float f) { return freq_set_ctx(&skred_global_engine, voice, f); }
int wave_mute(int voice, int state) { return wave_mute_ctx(&skred_global_engine, voice, state); }
int wave_dir(int voice, int state) { return wave_dir_ctx(&skred_global_engine, voice, state); }
int wave_set(int voice, int wave) { return wave_set_ctx(&skred_global_engine, voice, wave); }
int amp_mod_set(int voice, int o, float f, float a) { return amp_mod_set_ctx(&skred_global_engine, voice, o, f, a); }
int freq_mod_set(int voice, int o, float f, float a) { return freq_mod_set_ctx(&skred_global_engine, voice, o, f, a); }
int freq_mod_mode_set(int voice, int mode) { return freq_mod_mode_set_ctx(&skred_global_engine, voice, mode); }
int freq_feedback_set(int voice, float amount) { return freq_feedback_set_ctx(&skred_global_engine, voice, amount); }
int wave_loop(int voice, int state) { return wave_loop_ctx(&skred_global_engine, voice, state); }
int wave_loop_count(int voice, int count) { return wave_loop_count_ctx(&skred_global_engine, voice, count); }
int voice_set(int n, int *old_voice) { return voice_set_ctx(&skred_global_engine, n, old_voice); }
int voice_control_events_set(int voice, int enabled) { return voice_control_events_set_ctx(&skred_global_engine, voice, enabled); }
int voice_trigger(int voice) { return voice_trigger_ctx(&skred_global_engine, voice); }
int wave_default(int voice) { return wave_default_ctx(&skred_global_engine, voice); }
int freq_ratio_set(int voice, float ratio, float offset_hz) { return freq_ratio_set_ctx(&skred_global_engine, voice, ratio, offset_hz); }
int freq_midi(int voice, float note, float cents) { return freq_midi_ctx(&skred_global_engine, voice, note, cents); }
int voice_channel_pair_set(int voice, int pair) { return voice_channel_pair_set_ctx(&skred_global_engine, voice, pair); }
int voice_channel_pair_get(int voice) { return voice_channel_pair_get_ctx(&skred_global_engine, voice); }
int voice_jump_to_cue(int voice, int cue_idx) { return voice_jump_to_cue_ctx(&skred_global_engine, voice, cue_idx); }
int voice_jump_to_cue_label(int voice, const char *label) { return voice_jump_to_cue_label_ctx(&skred_global_engine, voice, label); }
int envelope_velocity(int voice, float f) { return envelope_velocity_ctx(&skred_global_engine, voice, f); }

#include "../src/gen/synth_voice_ops_gen.c"
