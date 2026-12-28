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

int envelope_is_flat(int v) {
  return !auto_lane_is_attached(v, 0);
}

int cz_set(int v, int n, float f) {
  sv.cz_mode[v] = n;
  sv.cz_distortion[v] = fmaxf(-1.0f, fminf(1.0f, f));
  return 0;
}

int cmod_set(int voice, int o, float f) {
  if (voice_invalid(voice) || mod_voice_invalid(o)) return SYNTH_INVALID_VOICE;
  sv.cz_mod_osc[voice] = o;
  sv.cz_mod_depth[voice] = f;
  return 0;
}

int pulse_width_set(int voice, float pw) {
  if (voice_invalid(voice)) return SYNTH_INVALID_VOICE;
  if (pw > 1.0f) pw = pw / 100.0f;
  if (pw < 0.01f) pw = 0.01f;
  if (pw > 0.99f) pw = 0.99f;
  sv.pulse_width[voice] = pw;
  return 0;
}

int pwm_mod_set(int voice, int o, float depth) {
  if (voice_invalid(voice) || mod_voice_invalid(o)) return SYNTH_INVALID_VOICE;
  sv.pwm_mod_osc[voice] = o;
  sv.pwm_mod_depth[voice] = depth;
  return 0;
}

#include <stdio.h>
#include "control-events.h"

// maybe these should be in wire.[ch]?

int voice_invalid(int voice) {
  if (voice < 0 || voice >= synth_config.voice_max) return 1;
  return 0;
}

int wave_invalid(int wave) {
  if (wave < 0 || wave >= synth_config.wave_table_max) return 1;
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

char *voice_format(int v, char *out, size_t out_size, int verbose) {
    if (out == NULL) return "(NULL)";
    if (out_size == 0) return out;
    if (voice_invalid(v)) {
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
    if (sv.pitch_mode[v] == PITCH_MODE_NOTE) {
        if (fabsf(sv.last_midi_cents[v]) > 0.0001f) {
            APPEND("v%d w%d n%g,%g a%g",
              v,
              sv.wave_table_index[v],
              sv.last_midi_note[v],
              sv.last_midi_cents[v],
              sv.user_amp[v]);
        } else {
            APPEND("v%d w%d n%g a%g",
              v,
              sv.wave_table_index[v],
              sv.last_midi_note[v],
              sv.user_amp[v]);
        }
    } else {
        APPEND("v%d w%d f%g a%g",
          v,
          sv.wave_table_index[v],
          sv.freq[v],
          sv.user_amp[v]);
    }
    if (sv.control_events[v]) APPEND(" vc1");
    if (sv.channel_pair && sv.channel_pair[v] > 0) APPEND(" cp%d", sv.channel_pair[v]);
    if (sv.wave_table_index[v] == WAVE_TABLE_NOISE) {
        if (sv.noise_type[v] == 7) {
            APPEND(" NT7,%d,%d,%d", sv.noise_bits[v], sv.noise_tap[v], sv.noise_dac[v]);
        } else if (verbose || sv.noise_type[v] != 0) {
            APPEND(" NT%d", sv.noise_type[v]);
        }
    }
    if (sv.noise_mix && sv.noise_mix[v] > 0.0f) {
        APPEND(" nm%g", sv.noise_mix[v]);
        if (sv.noise_source && sv.noise_source[v] != 0) {
            APPEND(" ns%d", sv.noise_source[v]);
        }
    }

    /* --- frequency bend (suppress if default) --- */
    if (verbose || sv.freq_bend[v] != 0.0f)
        APPEND(" fb%g", sv.freq_bend[v]);
    if (verbose || sv.freq_bend_range[v] != 2.0f || sv.freq_bend_offset[v] != 0.0f) {
        if (sv.freq_bend_offset[v] != 0.0f)
            APPEND(" fbp%g,%g", sv.freq_bend_range[v], sv.freq_bend_offset[v]);
        else
            APPEND(" fbp%g", sv.freq_bend_range[v]);
    }

    /* --- amplitude bend (suppress if default) --- */
    if (verbose || sv.amp_bend[v] != 0.0f)
        APPEND(" ab%g", sv.amp_bend[v]);
    if (verbose || sv.amp_bend_range[v] != 12.0f || sv.amp_bend_offset[v] != 0.0f) {
        if (sv.amp_bend_offset[v] != 0.0f)
            APPEND(" abp%g,%g", sv.amp_bend_range[v], sv.amp_bend_offset[v]);
        else
            APPEND(" abp%g", sv.amp_bend_range[v]);
    }

    /* --- last midi note (suppress if never set) --- */
    #if 0
    if (verbose || sv.last_midi_note[v] > 0)
        APPEND(" n%g", sv.last_midi_note[v]);
    #endif

    /* --- note detune (suppress if both zero) --- */
    if (verbose || sv.midi_transpose[v] != 0.0f || sv.midi_cents[v] != 0.0f)
        APPEND(" N%g,%g", sv.midi_transpose[v], sv.midi_cents[v]);

    if (verbose || (sv.freq_ratio && sv.freq_ratio[v] != 1.0f) ||
        (sv.freq_offset_hz && sv.freq_offset_hz[v] != 0.0f)) {
        float ratio = sv.freq_ratio ? sv.freq_ratio[v] : 1.0f;
        float off_hz = sv.freq_offset_hz ? sv.freq_offset_hz[v] : 0.0f;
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
        if ((int)sv.link_midi[i][v] >= 0)
          active[count++] = (int)sv.link_midi[i][v];
      }
      if (count > 0) {
        APPEND(" G%d", active[0]);
        for (int i = 1; i < count; i++)
          APPEND(",%d", active[i]);
      }
    }
    if (verbose
        || sv.ring_osc[v] >= 0)
        APPEND(" XM%d,%g",
          sv.ring_osc[v], sv.ring_amount[v]);

    /* --- velocity link (suppress if all unset) --- */
    {
      int active[SYNTH_VOICE_LINKS_MAX];
      int count = 0;
      for (int i = 0; i < SYNTH_VOICE_LINKS_MAX; i++) {
        if ((int)sv.link_velo[i][v] >= 0)
          active[count++] = (int)sv.link_velo[i][v];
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
        if ((int)sv.link_sync[i][v] >= 0)
          active[count++] = (int)sv.link_sync[i][v];
      }
      if (count > 0) {
        APPEND(" HS%d", active[0]);
        for (int i = 1; i < count; i++)
          APPEND(",%d", active[i]);
      }
    }
    /* --- trigger link (suppress if unset) --- */
    if (verbose || (int)sv.link_trig[v] >= 0)
        APPEND(" L%g", sv.link_trig[v]);

    /* --- playback direction (suppress b0 default) --- */
    if (verbose || sv.direction[v])
        APPEND(" b%d", sv.direction[v]);

    /* --- looping (suppress B0 default) --- */
    if (verbose || sv.loop_enabled[v])
        APPEND(" B%d", sv.loop_enabled[v]);
    if (verbose || sv.loop_count[v])
        APPEND(" BC%d", sv.loop_count[v]);
    if (sv.wave_range_override[v])
        APPEND(" VS%d,%d", sv.wave_range_start[v], sv.wave_range_end[v]);
    if (sv.loop_override[v])
        APPEND(" VL%d,%d", sv.loop_start[v], sv.loop_end[v]);

    /* --- pan (suppress if centre) --- */
    if (verbose || sv.pan[v] != 0.0f)
        APPEND(" p%g", sv.pan[v]);

    if (verbose || sv.delay_send[v] > 0.0f)
        APPEND(" ds%g", sv.delay_send[v]);

    if (verbose || (sv.chorus_send && sv.chorus_send[v] > 0.0f))
        APPEND(" csend%g", sv.chorus_send[v]);

    if (verbose || (sv.reverb_send && sv.reverb_send[v] > 0.0f))
        APPEND(" rsend%g", sv.reverb_send[v]);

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

    if (verbose || sv.filter_mode[v]) {
        int fmode = sv.filter_mode[v] % 10;
        int fchar = sv.filter_mode[v] / 10;
        if (fchar != 0)
            APPEND(" j%d,%d k%g q%g", fmode, fchar, sv.filter_freq[v], sv.filter_res[v]);
        else
            APPEND(" j%d k%g q%g", fmode, sv.filter_freq[v], sv.filter_res[v]);
    }

    if (verbose || (sv.filter_keytrack && sv.filter_keytrack[v] != 0.0f))
        APPEND(" jk%g", sv.filter_keytrack[v]);

    if (verbose || sv.use_filter_envelope[v]) {
        APPEND(" kd %g", sv.filter_env_depth[v]);
    }

    /* --- phase distortion (suppress if mode 0) --- */
    if (verbose || sv.cz_mode[v])
        APPEND(" c%d,%g", sv.cz_mode[v], sv.cz_distortion[v]);

    if (verbose || (sv.cz_mod_osc[v] >= 0 && sv.cz_mod_depth[v] != 0.0f))
        APPEND(" C%d,%g", sv.cz_mod_osc[v], sv.cz_mod_depth[v]);

    if (verbose || sv.use_freq_envelope[v]) {
        APPEND(" pd %g", sv.freq_env_depth[v]);
    }

    if (verbose || sv.use_cz_envelope[v]) {
        APPEND(" cd %g", sv.cz_env_depth[v]);
    }

    if (verbose || (sv.pulse_width[v] != 0.5f))
        APPEND(" pw %g", sv.pulse_width[v]);

    if (verbose || (sv.pwm_mod_osc[v] >= 0 && sv.pwm_mod_depth[v] != 0.0f))
        APPEND(" PW%d,%g", sv.pwm_mod_osc[v], sv.pwm_mod_depth[v]);

    if (verbose || sv.use_pwm_envelope[v]) {
        APPEND(" pwd %g", sv.pwm_env_depth[v]);
    }

    if (verbose || sv.sample_hold_ratio[v] > 0.0f) APPEND(" h%g %d", sv.sample_hold_ratio[v], sv.sample_hold_mode[v]);

    if (verbose || sv.quantize[v]) APPEND(" bc%d %d", sv.quantize[v] % 100, sv.quantize[v] / 100);

    if (verbose || (sv.amp_mod_osc[v] >= 0 && sv.amp_mod_depth[v] != 0.0f))
        APPEND(" A%d,%g,%g", sv.amp_mod_osc[v], sv.amp_mod_depth[v], sv.amp_mod_adder[v]);

    if (verbose || sv.freq_mod_mode[v] != 0)
        APPEND(" FF%d", sv.freq_mod_mode[v]);
    if (verbose || (sv.freq_mod_osc[v] >= 0 && sv.freq_mod_depth[v] != 0.0f)) {
        APPEND(" F%d,%g,%g", sv.freq_mod_osc[v], sv.freq_mod_depth[v], sv.freq_mod_adder[v]);
    }
    if (verbose || sv.freq_mod_feedback[v] > 0.0f)
        APPEND(" FB%g", sv.freq_mod_feedback[v]);

    /* --- mix / record flags (suppress if default) --- */
    if (verbose || sv.disconnect[v])
        APPEND(" m%d", sv.disconnect[v]);
    int record_track = synth_record_track_get(v);
    if (verbose || record_track)
        APPEND(" r%d", record_track);

    if (verbose || (sv.smoother_enable[v] && sv.smoother_smoothing[v] != SMOOTH_DEFAULT))
        APPEND(" s%g", sv.smoother_smoothing[v]);

    // Show the time (e.g., g0.05), and curve mode if non-default (e.g., g0.05,1)
    if (verbose || sv.glissando_time[v] > 0.0f) {
        if (sv.glissando_mode[v] != 0)
            APPEND(" g%g,%d", sv.glissando_time[v], sv.glissando_mode[v]);
        else
            APPEND(" g%g", sv.glissando_time[v]);
    }

    if (sv.amp_envelope_mode[v] != 0) {
        APPEND(" tm%d", sv.amp_envelope_mode[v]);
    }

    if (verbose || (sv.grain_enable && sv.grain_enable[v])) {
        APPEND(" grain %d gms %g gp %g gt %g gjms %g",
               sv.grain_enable ? sv.grain_enable[v] : 0,
               sv.grain_size_ms ? sv.grain_size_ms[v] : 25.0f,
               sv.grain_pitch ? sv.grain_pitch[v] : 1.0f,
               sv.grain_tempo ? sv.grain_tempo[v] : 1.0f,
               sv.grain_jitter_ms ? sv.grain_jitter_ms[v] : 0.0f);
    }

    if (sv.text[v][0] != '\0') APPEND(" [%s] vt", sv.text[v]);

    /* ----------------------------------------------------------------
     * Verbose-only: internal engine state after a # comment marker.
     * The user can read these values but they are not skode commands.
     * ---------------------------------------------------------------- */
    if (verbose) {
        APPEND("\n#");
        APPEND(" user_amp:%g amp:%g", sv.user_amp[v], sv.amp[v]);
        APPEND(" freq_scale:%g", sv.freq_scale[v]);
        APPEND(" offset_hz:%g", sv.offset_hz[v]);
        APPEND(" phase:%g phase_inc:%g", sv.phase[v], sv.phase_inc[v]);
        APPEND(" sample:%g", sv.sample[v]);
        APPEND(" finished:%d one_shot:%d", sv.finished[v], sv.one_shot[v]);
        APPEND(" loop_active:%d loop_bounded:%d loop_remaining:%d loop_stop:%d",
            sv.loop_active[v], sv.loop_bounded[v], sv.loop_remaining[v],
            sv.loop_stop_requested[v]);
        APPEND(" loop_points:%d..%d loop_override:%d",
            sv.loop_start[v], sv.loop_end[v], sv.loop_override[v]);
        APPEND(" smoother_gain:%g", sv.smoother_gain[v]);
        APPEND(" filter_update_counter:%d", sv.filter_update_counter[v]);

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
            //(double)ts_diff_ns(&sv.mark_a[v], &sv.mark_b[v]) / 1000000.0);
    }

#undef APPEND

    return out;
}

char *voice_format_long(int v, char *out, size_t out_size) {
    if (out == NULL) return "(NULL)";
    if (out_size == 0) return out;
    if (voice_invalid(v)) {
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

    if (sv.pitch_mode[v] == PITCH_MODE_NOTE) {
        APPEND("v%d wave %d note %g amp %g",
               v, sv.wave_table_index[v], sv.last_midi_note[v], sv.user_amp[v]);
    } else {
        APPEND("v%d wave %d freq %g amp %g",
               v, sv.wave_table_index[v], sv.freq[v], sv.user_amp[v]);
    }
    if (sv.channel_pair && sv.channel_pair[v] > 0) APPEND(" chan/pair %d", sv.channel_pair[v]);
    if (sv.wave_table_index[v] == WAVE_TABLE_NOISE && sv.noise_type[v] != 0) {
        APPEND(" noise/type %d", sv.noise_type[v]);
    }
    if (sv.noise_mix && sv.noise_mix[v] > 0.0f) {
        APPEND(" noise/mix %g", sv.noise_mix[v]);
        if (sv.noise_source && sv.noise_source[v] != 0) APPEND(" noise/src %d", sv.noise_source[v]);
    }
    if (sv.direction[v]) APPEND(" dir %d", sv.direction[v]);
    if (sv.loop_enabled[v]) APPEND(" loop %d", sv.loop_enabled[v]);
    if (sv.pan[v] != 0.0f) APPEND(" pan %g", sv.pan[v]);
    if (sv.delay_send[v] > 0.0f) APPEND(" delay/send %g", sv.delay_send[v]);
    if (sv.chorus_send && sv.chorus_send[v] > 0.0f) APPEND(" chorus/send %g", sv.chorus_send[v]);
    if (sv.reverb_send && sv.reverb_send[v] > 0.0f) APPEND(" reverb/send %g", sv.reverb_send[v]);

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

    if (sv.filter_mode[v]) {
        int fm = sv.filter_mode[v] % 10;
        int fc = sv.filter_mode[v] / 10;
        const char *fnames[] = {"OFF", "LP", "HP", "BP", "NOTCH", "ALLPASS", "LP+BP"};
        if (fc == 0 && fm >= 1 && fm <= 6) {
            APPEND(" filt %s cut %g res %g", fnames[fm], sv.filter_freq[v], sv.filter_res[v]);
        } else {
            APPEND(" filt %d %d cut %g res %g", fm, fc, sv.filter_freq[v], sv.filter_res[v]);
        }
    }
    if (sv.use_filter_envelope[v]) APPEND(" filt/depth %g", sv.filter_env_depth[v]);
    if (sv.use_freq_envelope[v])   APPEND(" pitch/depth %g", sv.freq_env_depth[v]);
    if (sv.use_cz_envelope[v])     APPEND(" cz/depth %g", sv.cz_env_depth[v]);
    if (sv.use_pwm_envelope[v])    APPEND(" pwd %g", sv.pwm_env_depth[v]);

    if (sv.cz_mode[v] || sv.cz_distortion[v] != 0.0f) APPEND(" cz %d %g", sv.cz_mode[v], sv.cz_distortion[v]);
    if (sv.pulse_width[v] != 0.5f) APPEND(" pw %g", sv.pulse_width[v]);
    if (sv.freq_mod_osc[v] >= 0 && sv.freq_mod_depth[v] != 0.0f) APPEND(" fm %d %g", sv.freq_mod_osc[v], sv.freq_mod_depth[v]);
    if (sv.amp_mod_osc[v] >= 0 && sv.amp_mod_depth[v] != 0.0f)  APPEND(" am %d %g", sv.amp_mod_osc[v], sv.amp_mod_depth[v]);
    if (sv.ring_osc[v] >= 0) APPEND(" ring %d %g", sv.ring_osc[v], sv.ring_amount[v]);
    {
      float * const link_arrs[3] = { sv.link_midi[0], sv.link_velo[0], sv.link_sync[0] };
      const char *link_cmds[3] = { "link/gate", "link/sync", "HS" };
      for (int k = 0; k < 3; k++) {
        int active[SYNTH_VOICE_LINKS_MAX];
        int count = 0;
        for (int i = 0; i < SYNTH_VOICE_LINKS_MAX; i++) {
          float val = (k == 0) ? sv.link_midi[i][v] : (k == 1 ? sv.link_velo[i][v] : sv.link_sync[i][v]);
          if (!isnan(val) && (int)val >= 0) active[count++] = (int)val;
        }
        if (count > 0) {
          APPEND(" %s %d", link_cmds[k], active[0]);
          for (int i = 1; i < count; i++) APPEND(",%d", active[i]);
        }
      }
      (void)link_arrs;
    }
    if (sv.link_trig[v] > 0.0f) APPEND(" trig/lag %g", sv.link_trig[v]);
    if (sv.disconnect[v]) APPEND(" mute %d", sv.disconnect[v]);

    if (sv.grain_enable && sv.grain_enable[v]) {
        APPEND(" grain %d grain/size %g grain/pitch %g grain/tempo %g grain/jitter %g",
               sv.grain_enable[v],
               sv.grain_size_ms ? sv.grain_size_ms[v] : 25.0f,
               sv.grain_pitch ? sv.grain_pitch[v] : 1.0f,
               sv.grain_tempo ? sv.grain_tempo[v] : 1.0f,
               sv.grain_jitter_ms ? sv.grain_jitter_ms[v] : 0.0f);
    }
    if (sv.text[v][0] != '\0') APPEND(" [%s] vt", sv.text[v]);

#undef APPEND
    return out;
}


int amp_set(int voice, float f) {
  if (voice_invalid(voice) || !isfinite(f)) return SYNTH_INVALID_VOICE;
  sv.user_amp[voice] = f;
  float total_db = f;
  if (sv.amp_bend) {
    total_db += sv.amp_bend[voice] * sv.amp_bend_range[voice] + sv.amp_bend_offset[voice];
  }
  float target = DB_TO_LINEAR(total_db);
  if (sv.smoother_enable[voice] && sv.smoother_mode[voice] == 1) {
      float samples = sv.smoother_smoothing[voice] * MAIN_SAMPLE_RATE;
      if (samples > 0) sv.smoother_delta[voice] = (target - sv.smoother_gain[voice]) / samples;
      else sv.smoother_delta[voice] = 0.0f;
  }
  sv.amp[voice] = target;
  return 0;
}

int freq_bend_set(int voice, float val) {
  if (voice_invalid(voice) || !isfinite(val)) return SYNTH_INVALID_VOICE;
  if (val < -1.0f) val = -1.0f;
  if (val > 1.0f) val = 1.0f;
  sv.freq_bend[voice] = val;
  osc_set_freq(&skred_global_engine, voice, sv.freq[voice]);
  return 0;
}

int freq_bend_param_set(int voice, float range, float offset) {
  if (voice_invalid(voice) || !isfinite(range) || !isfinite(offset)) return SYNTH_INVALID_VOICE;
  sv.freq_bend_range[voice] = range;
  sv.freq_bend_offset[voice] = offset;
  osc_set_freq(&skred_global_engine, voice, sv.freq[voice]);
  return 0;
}

int amp_bend_set(int voice, float val) {
  if (voice_invalid(voice) || !isfinite(val)) return SYNTH_INVALID_VOICE;
  if (val < -1.0f) val = -1.0f;
  if (val > 1.0f) val = 1.0f;
  sv.amp_bend[voice] = val;
  amp_set(voice, sv.user_amp[voice]);
  return 0;
}

int amp_bend_param_set(int voice, float range, float offset) {
  if (voice_invalid(voice) || !isfinite(range) || !isfinite(offset)) return SYNTH_INVALID_VOICE;
  sv.amp_bend_range[voice] = range;
  sv.amp_bend_offset[voice] = offset;
  amp_set(voice, sv.user_amp[voice]);
  return 0;
}

int pan_set(int voice, float f) {
  if (voice_invalid(voice) || !isfinite(f)) return SYNTH_INVALID_VOICE;
  if (f >= -1.0f && f <= 1.0f) {
    sv.pan[voice] = f;
    sk_pan_linear(f, &sv.pan_left[voice], &sv.pan_right[voice]);
  } else {
    return SK_ERR_OUT_OF_RANGE;
  }
  return 0;
}

int wave_quant(int voice, int n) {
  int curve = n / 100;
  int bits = n % 100;
  bits = clampi(bits, 0, 24);
  curve = clampi(curve, 0, 2);
  sv.quantize[voice] = curve * 100 + bits;
  return 0;
}

int freq_set(int voice, float f) {
  if (voice_invalid(voice) || !isfinite(f)) return SYNTH_INVALID_VOICE;
  if (f < 0 || f >= (double)MAIN_SAMPLE_RATE) return SK_ERR_OUT_OF_RANGE;
  sv.pitch_mode[voice] = PITCH_MODE_FREQ;

  float target_inc = osc_get_phase_inc(&skred_global_engine, voice, f);

  float glide_time = sv.glissando_time[voice];

  // Safety: Only glide if time is set and current pitch is above a 'floor' (e.g., 20Hz)
  // This prevents the 'ratio explosion' when starting from zero.
  if (glide_time > 0.0f && sv.phase_inc[voice] > 0.001f) {
    sv.glissando_target[voice] = target_inc;
    float frames = glide_time * MAIN_SAMPLE_RATE;
    sk_glissando_calc(sv.glissando_mode[voice], sv.phase_inc[voice], target_inc, frames,
                      &sv.glissando_delta[voice], &sv.glissando_speed[voice]);
    sv.glissando_enable[voice] = 1;
  } else {
    // Snap immediately if no glide time or starting from silence
    sv.phase_inc[voice] = target_inc;
    sv.glissando_enable[voice] = 0;
  }

  sv.freq[voice] = f;
  osc_update_wavetable_mip(voice);
  return 0;
}

int wave_mute(int voice, int state) {
  if (voice_invalid(voice)) return SYNTH_INVALID_VOICE;
  if (state < 0) {
    if (sv.disconnect[voice] == 0) state = 1;
    else state = 0;
  }
  sv.disconnect[voice] = state;
  return 0;
}

int wave_dir(int voice, int state) {
  if (voice_invalid(voice)) return SYNTH_INVALID_VOICE;
  if (state < 0) {
    if (sv.direction[voice] == 0) state = 1;
    else state = 0;
  }
  if (state > 2) state = 2;
  sv.direction[voice] = state;
  sv.pingpong_reverse[voice] = state == 1;
  osc_reclassify(&skred_global_engine, voice);
  return 0;
}

int wave_set(int voice, int wave) {
  if (voice_invalid(voice)) return SYNTH_INVALID_VOICE;
  if (!wave_invalid(wave)) {
    osc_set_wave_table_index(&skred_global_engine, voice, wave);
  } else return SK_ERR_INVALID_WAVE;
  return 0;
}

int amp_mod_set(int voice, int o, float f, float a) {
  if (voice_invalid(voice) || mod_voice_invalid(o)) return SYNTH_INVALID_VOICE;
  sv.amp_mod_osc[voice] = o;
  sv.amp_mod_depth[voice] = f;
  sv.amp_mod_adder[voice] = a;
  return 0;
}

int freq_mod_set(int voice, int o, float f, float a) {
  if (voice_invalid(voice) || mod_voice_invalid(o)) return SYNTH_INVALID_VOICE;
  sv.freq_mod_osc[voice] = o;
  sv.freq_mod_depth[voice] = f;
  sv.freq_mod_adder[voice] = a;
  if (o >= 0 && sv.table_size[o] > 0)
    sv.freq_scale[voice] = (float)sv.table_size[voice] / (float)sv.table_size[o];
  else
    sv.freq_scale[voice] = 1.0f;
  return 0;
}

int freq_mod_mode_set(int voice, int mode) {
  if (voice_invalid(voice) || mode < 0 || mode > 2)
    return SYNTH_INVALID_VOICE;
  sv.freq_mod_mode[voice] = mode;
  if (mode != 2) {
    sv.freq_mod_feedback_z1[voice] = 0.0f;
    sv.freq_mod_feedback_z2[voice] = 0.0f;
  }
  return 0;
}

int freq_feedback_set(int voice, float amount) {
  if (voice_invalid(voice) || !isfinite(amount) ||
      amount < 0.0f || amount > 7.0f)
    return SYNTH_INVALID_VOICE;
  sv.freq_mod_feedback[voice] = amount;
  if (amount == 0.0f) {
    sv.freq_mod_feedback_z1[voice] = 0.0f;
    sv.freq_mod_feedback_z2[voice] = 0.0f;
  }
  return 0;
}

int wave_loop(int voice, int state) {
  if (voice_invalid(voice)) return SYNTH_INVALID_VOICE;
  if (state < 0) {
    if (sv.loop_enabled[voice] == 0) state = 1;
    else state = 0;
  }
  sv.loop_enabled[voice] = state;
  sv.loop_active[voice] = state;
  sv.loop_stop_requested[voice] = 0;
  sv.loop_release_tail[voice] = 0;
  sv.loop_ended[voice] = 0;
  if (state) {
    sv.loop_bounded[voice] = sv.loop_count[voice] > 0;
    sv.loop_remaining[voice] = sv.loop_count[voice];
  } else {
    sv.loop_bounded[voice] = 0;
    sv.loop_remaining[voice] = 0;
  }
  osc_reclassify(&skred_global_engine, voice);
  return 0;
}

int wave_loop_count(int voice, int count) {
  if (voice_invalid(voice) || count < 0) return SYNTH_INVALID_VOICE;
  sv.loop_count[voice] = count;
  sv.loop_enabled[voice] = 1;
  osc_reclassify(&skred_global_engine, voice);
  return 0;
}


int envelope_set(int voice, float a, float d, float s, float r) {
  int one_shot = (sv.amp_envelope_mode && sv.amp_envelope_mode[voice] == 1);
  return sk3_env_adsr_set(voice, 0, SYNTH_OP_AMP_ENV, a, d, s, r, one_shot);
}

// Set parameters - only recalculates coefficients if values changed
void mmf_set_params(skred_engine_t *engine, int n, float f, float resonance) {
    float max_f = (float)MAIN_SAMPLE_RATE * 0.45f;
    if (f > max_f) f = max_f;
    if (f < 10.0f) f = 10.0f;
    if (resonance < 0.1f) resonance = 0.1f;
    if (resonance > 20.0f) resonance = 20.0f;

    // Only recalculate if parameters changed
    if (
      f == sv.filter[n].last_freq &&
      resonance == sv.filter[n].last_resonance &&
      sv.filter_mode[n] == sv.filter[n].last_mode) {
        return;  // No work needed!
    }

    sv.filter[n].last_freq = f;
    sv.filter[n].last_resonance = resonance;
    sv.filter[n].last_mode = sv.filter_mode[n];

    int base_mode = sv.filter_mode[n] % 10;   // 1=LP,2=HP,3=BP,4=Notch,5=Allpass,6=LP+BP
    int character = sv.filter_mode[n] / 10;   // 0=clean,1=driven,2=screamer
    if (base_mode == 0) return;

    float g = tanf((float)M_PI * f / (float)MAIN_SAMPLE_RATE);
    float k = 1.0f / resonance;
    if (character == 2) {
        k /= 1.6f;   // "screamer": pushes the resonant peak harder
    }
    float a1 = 1.0f / (1.0f + g * (g + k));
    float a2 = g * a1;
    float a3 = g * a2;

    sv.filter[n].a1 = a1;
    sv.filter[n].a2 = a2;
    sv.filter[n].a3 = a3;
    sv.filter[n].k = k;
    sv.filter[n].mode = base_mode;

    // Tier 2, cheap: character sets a post-filter drive amount.
    // drive == 0 lets mmf_process skip the extra work entirely.
    if (sv.filter_drive && sv.filter_drive[n] > 0.0f) {
      sv.filter[n].drive = sv.filter_drive[n];
    } else {
      switch (character) {
        case 1:  sv.filter[n].drive = 1.5f + resonance * 0.5f; break;  // "driven"/warm
        case 2:  sv.filter[n].drive = 1.2f; break;                       // a little bite on top of peak boost
        default: sv.filter[n].drive = 0.0f; break;                       // "clean" — zero added cost
      }
    }
}


// Initialize the filter with frequency and resonance
void mmf_init(skred_engine_t *engine, int n, float f, float resonance) {
    // Clear integrator states
    sv.filter[n].ic1eq = sv.filter[n].ic2eq = 0.0f;

    // Store parameters
    sv.filter[n].last_freq = -1.0f;  // Force coefficient calculation
    sv.filter[n].last_resonance = -1.0f;
    sv.filter[n].last_mode = -1;

    sv.filter_freq[n] = f;
    sv.filter_res[n] = resonance;

    // Calculate initial coefficients
    mmf_set_params(engine, n, f, resonance);
}

int voice_control_events_set(int voice, int enabled);

int voice_copy_ctx(skred_engine_t *eng, int v, int n) {
  if (!eng) eng = &skred_global_engine;
  if (voice_invalid(v) || voice_invalid(n)) return SYNTH_INVALID_VOICE;
#if defined(PULP_USE_MKSYNTH_GEN)
  voice_copy_gen_ctx(eng, n, v);
#endif
  wave_set(n, sv.wave_table_index[v]);
  sv.source_type[n] = sv.source_type[v];
  sv.table_right[n] = sv.table_right[v];
  sv.sample_r[n] = sv.sample_r[v];
  sv.noise_type[n] = sv.noise_type[v];
  sv.noise_bits[n] = sv.noise_bits[v];
  sv.noise_tap[n] = sv.noise_tap[v];
  sv.noise_dac[n] = sv.noise_dac[v];
  sv.one_shot[n] = sv.one_shot[v];
  amp_set(n, sv.user_amp[v]);
  freq_set(n, sv.freq[v]);
  sv.mip_level[n] = sv.mip_level[v];
  sv.pitch_mode[n] = sv.pitch_mode[v];
  sv.last_midi_note[n] = sv.last_midi_note[v];
  sv.last_midi_cents[n] = sv.last_midi_cents[v];
  voice_control_events_set(n, sv.control_events[v]);
  if (sv.wave_range_override[v])
    voice_wave_range_set(n, sv.wave_range_start[v], sv.wave_range_end[v]);
  sv.loop_count[n] = sv.loop_count[v];
  wave_loop(n, sv.loop_enabled[v]);
  wave_dir(n, sv.direction[v]);
  sv.pingpong_reverse[n] = sv.pingpong_reverse[v];
  if (sv.loop_override[v])
    voice_loop_points_set(n, sv.loop_start[v], sv.loop_end[v]);
  osc_reclassify(eng, n);
  for (int i = 0; i < SYNTH_VOICE_LINKS_MAX; i++) {
    sv.link_midi[i][n] = sv.link_midi[i][v];
  }
  sv.midi_transpose[n] = sv.midi_transpose[v];
  sv.midi_cents[n] = sv.midi_cents[v];
  if (sv.freq_ratio) sv.freq_ratio[n] = sv.freq_ratio[v];
  if (sv.grain_enable) sv.grain_enable[n] = sv.grain_enable[v];
  if (sv.grain_size_ms) sv.grain_size_ms[n] = sv.grain_size_ms[v];
  if (sv.grain_pitch) sv.grain_pitch[n] = sv.grain_pitch[v];
  if (sv.grain_tempo) sv.grain_tempo[n] = sv.grain_tempo[v];
  if (sv.grain_jitter_ms) sv.grain_jitter_ms[n] = sv.grain_jitter_ms[v];
  if (sv.freq_offset_hz) sv.freq_offset_hz[n] = sv.freq_offset_hz[v];
  sk3_env_copy_lane(n, v, 0);
  for (int i = 0; i < SYNTH_VOICE_LINKS_MAX; i++) {
    sv.link_velo[i][n] = sv.link_velo[i][v];
    sv.link_sync[i][n] = sv.link_sync[i][v];
  }
  sv.link_trig[n] = sv.link_trig[v];
  sv.link_trig_samp[n] = sv.link_trig_samp[v];
  //
  pan_set(n, sv.pan[v]);
  delay_send_set(eng, n, sv.delay_send[v]);
  if (sv.chorus_send) sv.chorus_send[n] = sv.chorus_send[v];
  if (sv.reverb_send) sv.reverb_send[n] = sv.reverb_send[v];
  amp_mod_set(n, sv.amp_mod_osc[v], sv.amp_mod_depth[v], sv.amp_mod_adder[v]);
  freq_mod_set(n, sv.freq_mod_osc[v], sv.freq_mod_depth[v], sv.freq_mod_adder[v]);
  freq_mod_mode_set(n, sv.freq_mod_mode[v]);
  freq_feedback_set(n, sv.freq_mod_feedback[v]);
  sv.freq_mod_feedback_z1[n] = 0.0f;
  sv.freq_mod_feedback_z2[n] = 0.0f;
  wave_quant(n, sv.quantize[v]);
  sv.sample_hold_ratio[n] = sv.sample_hold_ratio[v];
  sv.sample_hold_mode[n] = sv.sample_hold_mode[v];
  sv.sample_hold_count[n] = sv.sample_hold_count[v];
  sv.sample_hold[n] = sv.sample_hold[v];
  sv.sample_hold_smooth[n] = sv.sample_hold_smooth[v];
  sv.sample_hold_jitter_target[n] = sv.sample_hold_jitter_target[v];
  cz_set(n, sv.cz_mode[v], sv.cz_distortion[v]);
  cmod_set(n, sv.cz_mod_osc[v], sv.cz_mod_depth[v]);
  sv.use_cz_envelope[n] = sv.use_cz_envelope[v];
  sv.cz_env_depth[n] = sv.cz_env_depth[v];
  sk3_env_copy_lane(n, v, 3);
  sv.use_freq_envelope[n] = sv.use_freq_envelope[v];
  sv.freq_env_depth[n] = sv.freq_env_depth[v];
  sk3_env_copy_lane(n, v, 2);
  pulse_width_set(n, sv.pulse_width[v]);
  pwm_mod_set(n, sv.pwm_mod_osc[v], sv.pwm_mod_depth[v]);
  sv.use_pwm_envelope[n] = sv.use_pwm_envelope[v];
  sv.pwm_env_depth[n] = sv.pwm_env_depth[v];
  sk3_env_copy_lane(n, v, 4);
  sv.filter_mode[n] = sv.filter_mode[v];
  mmf_init(eng, n, sv.filter_freq[v], sv.filter_res[v]);
  sv.phase_inc[n] = sv.phase_inc[v];
  sv.glissando_enable[n] = sv.glissando_enable[v];
  sv.glissando_mode[n] = sv.glissando_mode[v];
  sv.glissando_delta[n] = sv.glissando_delta[v];
  sv.glissando_speed[n] = sv.glissando_speed[v];
  sv.glissando_target[n] = sv.glissando_target[v];
  sv.glissando_time[n] = sv.glissando_time[v];
  sv.use_filter_envelope[n] = sv.use_filter_envelope[v];
  sv.filter_env_depth[n] = sv.filter_env_depth[v];
  if (sv.filter_keytrack) sv.filter_keytrack[n] = sv.filter_keytrack[v];
  sk3_env_copy_lane(n, v, 1);
  for (int l = 5; l < AUTO_LANES_PER_VOICE; l++) {
    sk3_env_copy_lane(n, v, l);
  }
  sv.ring_osc[n] = sv.ring_osc[v];
  sv.ring_amount[n] = sv.ring_amount[v];
  freq_bend_param_set(n, sv.freq_bend_range[v], sv.freq_bend_offset[v]);
  freq_bend_set(n, sv.freq_bend[v]);
  amp_bend_param_set(n, sv.amp_bend_range[v], sv.amp_bend_offset[v]);
  amp_bend_set(n, sv.amp_bend[v]);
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

int voice_set(int n, int *old_voice) {
  if (voice_invalid(n)) return SYNTH_INVALID_VOICE;
  if (old_voice) *old_voice = n;
  return 0;
}

int voice_control_events_set(int voice, int enabled) {
  if (voice_invalid(voice)) return SYNTH_INVALID_VOICE;
  sv.control_events[voice] = enabled ? 1 : 0;
  if (!sv.control_events[voice]) synth_emit_voice_reset(voice);
  return 0;
}

int voice_trigger(int voice) {
  if (voice_invalid(voice)) return SYNTH_INVALID_VOICE;
  osc_trigger(&skred_global_engine, voice);
  synth_emit_voice_event(SKRED_CONTROL_EVENT_VOICE_TRIGGER,
    SAMPLE_COUNT_GET(), voice);
  return 0;
}

int wave_default(int voice) {
  if (voice_invalid(voice)) return SYNTH_INVALID_VOICE;
  float g = midi2hz((float)sv.midi_note[voice], 0);
  sv.freq[voice] = g;
  sv.note[voice] = (float)sv.midi_note[voice];
  osc_set_freq(&skred_global_engine, voice, g);
  return 0;
}

int freq_ratio_set(int voice, float ratio, float offset_hz) {
  if (voice_invalid(voice) || !isfinite(ratio) || !isfinite(offset_hz)) {
    return SYNTH_INVALID_VOICE;
  }
  if (ratio < 0.001f) ratio = 0.001f;
  if (ratio > 64.0f) ratio = 64.0f;
  if (offset_hz < -20000.0f) offset_hz = -20000.0f;
  if (offset_hz > 20000.0f) offset_hz = 20000.0f;
  if (sv.freq_ratio) sv.freq_ratio[voice] = ratio;
  if (sv.freq_offset_hz) sv.freq_offset_hz[voice] = offset_hz;
  osc_set_freq(&skred_global_engine, voice, sv.freq[voice]);
  return 0;
}

int freq_midi(int voice, float note, float cents) {
  if (voice_invalid(voice) || !isfinite(note) || !isfinite(cents))
    return SYNTH_INVALID_VOICE;
  sv.last_midi_note[voice] = note;
  sv.last_midi_cents[voice] = cents;
  if (note >= 0.0 && note <= 127.0) {
    if (sv.midi_transpose[voice]) note += sv.midi_transpose[voice];
    float g = midi2hz(note, sv.midi_cents[voice] + cents);
    int rc = freq_set(voice, g);
    sv.pitch_mode[voice] = PITCH_MODE_NOTE;
    return rc;
  } else if (note < 0.0) {
    int rc = freq_set(voice, 0.0f);
    sv.pitch_mode[voice] = PITCH_MODE_NOTE;
    return rc;
  }
  return SK_ERR_OUT_OF_RANGE;
}

int envelope_velocity(int voice, float f);

void voice_reset_ctx(skred_engine_t *eng, int i) {
  if (!eng) eng = &skred_global_engine;
  auto_voice_reset(i);
#if defined(PULP_USE_MKSYNTH_GEN)
  wave_reset_gen_ctx(eng, i);
#endif
  sv.table_rate[i] = 0;
  sv.table_size[i] = 0;
  sv.sample[i] = 0;
  sv.finished[i] = 1;
  sv.noise_type[i] = 0;
  sv.noise_bits[i] = 23;
  sv.noise_tap[i] = 17;
  sv.noise_dac[i] = 1;
  sv.noise_lfsr[i] = 1;
  sv.noise_sample[i] = 0.0f;
  sv.mip_level[i] = -1;
  sv.amp[i] = 1.0f;
  sv.user_amp[i] = 0.0f;
  sv.use_amp_envelope[i] = 1;
  voice_control_events_set(i, 0);
  sv.disconnect[i] = 0;
  sv.direction[i] = 0;
  sv.pingpong_reverse[i] = 0;
  sv.loop_enabled[i] = 0;
  sv.loop_count[i] = 0;
  sv.loop_bounded[i] = 0;
  sv.loop_remaining[i] = 0;
  sv.loop_active[i] = 0;
  sv.loop_stop_requested[i] = 0;
  sv.loop_release_tail[i] = 0;
  sv.loop_ended[i] = 0;
  sv.loop_override[i] = 0;
  sv.playback_class[i] = OSC_PLAYBACK_GENERAL;
  sv.source_type[i] = OSC_SOURCE_WAVETABLE;
  sv.table_right[i] = NULL;
  sv.sample_r[i] = 0.0f;
  if (sv.paused) sv.paused[i] = 0;
  if (sv.pause_gain) sv.pause_gain[i] = 1.0f;
  if (sv.cue_cursor) sv.cue_cursor[i] = 0;
  if (sv.channel_pair) sv.channel_pair[i] = 0;
  sv.amp_envelope_mode[i] = 0; // exp
  if (sv.amp_env_val) sv.amp_env_val[i] = 1.0f;
  if (sv.filter_env_val) sv.filter_env_val[i] = 0.0f;
  if (sv.freq_env_val) sv.freq_env_val[i] = 0.0f;
  if (sv.cz_env_val) sv.cz_env_val[i] = 0.0f;
  if (sv.pwm_env_val) sv.pwm_env_val[i] = 0.0f;
  if (sv.amp_lfo_val) sv.amp_lfo_val[i] = 0.0f;
  if (sv.filter_lfo_val) sv.filter_lfo_val[i] = 0.0f;
  if (sv.freq_lfo_val) sv.freq_lfo_val[i] = 0.0f;
  if (sv.cz_lfo_val) sv.cz_lfo_val[i] = 0.0f;
  if (sv.pwm_lfo_val) sv.pwm_lfo_val[i] = 0.0f;
  if (sv.env_velocity) sv.env_velocity[i] = 1.0f;
  if (sv.amp_env_was_active) sv.amp_env_was_active[i] = 0;
  sk3_env_reset_voice(i);
  sv.freq[i] = 440.0f;
  sv.midi_note[i] = 69.0f;
  sv.last_midi_note[i] = 69.0f;
  sv.last_midi_cents[i] = 0.0f;
  sv.pitch_mode[i] = PITCH_MODE_FREQ;
  sv.midi_transpose[i] = 0;
  sv.midi_cents[i] = 0;
  if (sv.freq_ratio) sv.freq_ratio[i] = 1.0f;
  if (sv.freq_offset_hz) sv.freq_offset_hz[i] = 0.0f;
  for (int j = 0; j < SYNTH_VOICE_LINKS_MAX; j++) {
    sv.link_midi[j][i] = -1;
    sv.link_velo[j][i] = -1;
    sv.link_sync[j][i] = -1;
  }
  sv.sync_blep[i] = 0.0f;
  sv.link_trig[i] = -1;
  sv.link_trig_samp[i] = 0;
  sv.freq_bend[i] = 0.0f;
  sv.freq_bend_range[i] = 2.0f;
  sv.freq_bend_offset[i] = 0.0f;
  sv.amp_bend[i] = 0.0f;
  sv.amp_bend_range[i] = 12.0f;
  sv.amp_bend_offset[i] = 0.0f;
  osc_set_wave_table_index(eng, i, WAVE_TABLE_SINE);
  sv.mip_level[i] = -1;
  if (sw.data) sv.table[i] = sw.data[WAVE_TABLE_SINE];
  //
  sv.pan[i] = 0;
  sv.pan_left[i] = 0.5f;
  sv.pan_right[i] = 0.5f;
  sv.delay_send[i] = 0.0f;
  if (sv.chorus_send) sv.chorus_send[i] = 0.0f;
  if (sv.reverb_send) sv.reverb_send[i] = 0.0f;
  // pan smoothing?
  sv.amp_mod_osc[i] = -1;
  sv.amp_mod_depth[i] = 0.0f;
  sv.amp_mod_adder[i] = 0.0f;
  sv.freq_mod_osc[i] = -1;
  sv.freq_mod_depth[i] = 0.0f;
  sv.freq_mod_adder[i] = 0.0f;
  sv.freq_mod_mode[i] = 0;
  sv.freq_mod_feedback[i] = 0.0f;
  sv.freq_mod_feedback_z1[i] = 0.0f;
  sv.freq_mod_feedback_z2[i] = 0.0f;
  sv.freq_scale[i] = 1.0f;
  sv.quantize[i] = 0;
  sv.filter_mode[i] = 0;
  sv.filter_update_counter[i] = FILTER_UC;
  mmf_init(eng, i, 8000.0f, 0.707f);
  sv.use_filter_envelope[i]   = 0;
  sv.filter_env_depth[i]      = 0.0f;
  if (sv.filter_keytrack) sv.filter_keytrack[i] = 0.0f;
  sv.use_freq_envelope[i]     = 0;
  sv.freq_env_depth[i]        = 0.0f;
  //
  sv.smoother_enable[i] = 1;
  sv.smoother_gain[i] = sv.amp[i];
  sv.smoother_smoothing[i] = SMOOTH_DEFAULT;
  sv.smoother_mode[i] = 0;
  sv.smoother_delta[i] = 0.0f;
  //
  sv.phase_inc[i] = 1e-9; // ??here??
  sv.glissando_enable[i] = 0;
  sv.glissando_mode[i] = 0;
  sv.glissando_delta[i] = 0.0f;
  sv.glissando_speed[i] = 1.0f;
  sv.glissando_target[i] = 0.0f; // sv.freq[i]; // maybe 0.0f???
  sv.record[i] = 0;
  atomic_store_int(&sv.record_pending[i], 0);
  sv.ring_osc[i] = -1;
  sv.ring_amount[i] = 0.0;
  sv.cz_mode[i] = 0;
  sv.cz_mod_osc[i] = -1;
  sv.cz_mod_depth[i] = 0.0f;
  sv.cz_distortion[i] = 0.0f;
  sv.use_cz_envelope[i] = 0;
  sv.cz_env_depth[i] = 0.0f;
  sv.pulse_width[i] = 0.5f;
  sv.pwm_mod_osc[i] = -1;
  sv.pwm_mod_depth[i] = 0.0f;
  sv.use_pwm_envelope[i] = 0;
  sv.pwm_env_depth[i] = 0.0f;
  sv.text[i][0] = '\0';
  if (sv.grain_enable) sv.grain_enable[i] = 0;
  if (sv.grain_size_ms) sv.grain_size_ms[i] = 25.0f;
  if (sv.grain_pitch) sv.grain_pitch[i] = 1.0f;
  if (sv.grain_tempo) sv.grain_tempo[i] = 1.0f;
  if (sv.grain_jitter_ms) sv.grain_jitter_ms[i] = 0.0f;
  synth_grain_voice_reset(i);
}

void voice_reset(int i) {
  voice_reset_ctx(&skred_global_engine, i);
}

void voice_init_ctx(skred_engine_t *eng) {
  if (!eng) eng = &skred_global_engine;
  for (int i = 0; i < SK_ENG_CFG_C(eng).voice_max; i++) {
    voice_reset_ctx(eng, i);
  }
}

void voice_init(void) {
  voice_init_ctx(&skred_global_engine);
}

int wave_reset_ctx(skred_engine_t *eng, int voice) {
  if (!eng) eng = &skred_global_engine;
  if (voice < 0) voice_init_ctx(eng);
  else if (voice < SK_ENG_CFG_C(eng).voice_max) voice_reset_ctx(eng, voice);
  else return SYNTH_INVALID_VOICE;
  return 0;
}

int wave_reset(int voice) {
  return wave_reset_ctx(&skred_global_engine, voice);
}

int voice_channel_pair_set(int voice, int pair) {
    if (voice_invalid(voice)) return SYNTH_INVALID_VOICE;
    if (pair < 0) pair = 0;
    if (sv.channel_pair) sv.channel_pair[voice] = pair;
    int wave = sv.wave_table_index[voice];
    if (!wave_invalid(wave)) {
        int ch_left = pair * 2;
        int ch_right = pair * 2 + 1;
        if (sw.channels_data && sw.channels_data[wave] && ch_right < sw.channels[wave]) {
            sv.table[voice] = sw.channels_data[wave][ch_left];
            if (sv.table_right) sv.table_right[voice] = sw.channels_data[wave][ch_right];
        } else if (sw.data_right && sw.channels && sw.channels[wave] == 2 && pair == 0) {
            sv.table[voice] = sw.data[wave];
            if (sv.table_right) sv.table_right[voice] = sw.data_right[wave];
        } else {
            sv.table[voice] = sw.data[wave];
            if (sv.table_right) sv.table_right[voice] = NULL;
        }
    }
    return 0;
}

int voice_channel_pair_get(int voice) {
    if (voice_invalid(voice) || !sv.channel_pair) return 0;
    return sv.channel_pair[voice];
}

int voice_jump_to_cue(int voice, int cue_idx) {
    if (voice_invalid(voice)) return SYNTH_INVALID_VOICE;
    int wave = sv.wave_table_index[voice];
    if (wave_invalid(wave) || !sw.cues || !sw.num_cues || !sw.cues[wave]) {
        return -1;
    }
    if (cue_idx < 0 || cue_idx >= sw.num_cues[wave]) {
        return -1;
    }
    sk_cue_t *c = &sw.cues[wave][cue_idx];
    sv.phase[voice] = (double)c->start;
    if (sv.cue_cursor) sv.cue_cursor[voice] = cue_idx;
    double gpos = (double)c->start;
    if (sv.wave_range_override && sv.wave_range_override[voice]) {
        int ws = sv.wave_range_start[voice];
        int we = sv.wave_range_end[voice];
        if (ws >= 0 && we > ws) {
            gpos -= (double)ws;
            if (gpos < 0.0) gpos = 0.0;
            if (gpos >= (double)(we - ws)) gpos = 0.0;
        }
    }
    synth_grain_voice_seek(voice, gpos);
    return 0;
}

int voice_jump_to_cue_label(int voice, const char *label) {
    if (voice_invalid(voice) || !label) return SYNTH_INVALID_VOICE;
    int wave = sv.wave_table_index[voice];
    if (wave_invalid(wave) || !sw.cues || !sw.num_cues || !sw.cues[wave]) {
        return -1;
    }
    for (int i = 0; i < sw.num_cues[wave]; i++) {
        if (strcmp(sw.cues[wave][i].label, label) == 0) {
            return voice_jump_to_cue(voice, i);
        }
    }
    return -1;
}

int envelope_velocity(int voice, float f) {
    if (voice_invalid(voice)) return SYNTH_INVALID_VOICE;
    if (skode_float_is_tie(f)) {
        if (sv.paused && sv.paused[voice]) {
            sv.paused[voice] = 0;
            synth_emit_voice_event(SKRED_CONTROL_EVENT_VOICE_TRIGGER,
              SAMPLE_COUNT_GET(), voice);
        } else {
            if (sv.paused) sv.paused[voice] = 1;
            synth_emit_voice_event(SKRED_CONTROL_EVENT_VOICE_RELEASE,
              SAMPLE_COUNT_GET(), voice);
        }
        return 0;
    }
    if (sv.paused) sv.paused[voice] = 0;
    if (isnan(f)) f = 0.0f;
    if (f < 0 && sv.one_shot[voice]) {
        sv.loop_stop_requested[voice] = 0;
        sv.loop_release_tail[voice] = 0;
        auto_lane_stop(voice, 0);
        auto_lane_stop(voice, 1);
        auto_lane_stop(voice, 3);
        if (sv.amp_env_was_active) sv.amp_env_was_active[voice] = 0;
        sv.finished[voice] = 1;
        sv.sample[voice] = 0.0f;
        if (sv.sample_r) sv.sample_r[voice] = 0.0f;
        synth_emit_voice_event(SKRED_CONTROL_EVENT_VOICE_RELEASE,
          SAMPLE_COUNT_GET(), voice);
        return 0;
    }
    if (f == 0) {
        int one_shot_loop_release = sv.one_shot[voice] && sv.loop_active[voice];
        if (one_shot_loop_release) {
            sv.loop_stop_requested[voice] = 1;
            sv.loop_release_tail[voice] = 1;
        }
        synth_emit_voice_event(SKRED_CONTROL_EVENT_VOICE_RELEASE,
          SAMPLE_COUNT_GET(), voice);
        if (!one_shot_loop_release) {
            auto_voice_release(voice);
            if (envelope_is_flat(voice) && sv.env_velocity) {
                sv.env_velocity[voice] = 0.0f;
            }
        }
    } else {
      sv.use_amp_envelope[voice] = !envelope_is_flat(voice);
      sv.finished[voice] = 0;
      sv.freq_mod_feedback_z1[voice] = 0.0f;
      sv.freq_mod_feedback_z2[voice] = 0.0f;
      if (sv.env_velocity) sv.env_velocity[voice] = f;
      if (sv.amp_env_was_active) sv.amp_env_was_active[voice] = auto_lane_is_attached(voice, 0) ? 1 : 0;
      if (sv.one_shot[voice]) {
          osc_trigger(&skred_global_engine, voice);
          if (sv.grain_enable && sv.grain_enable[voice]) synth_grain_voice_reset(voice);
      }
      synth_emit_voice_event(SKRED_CONTROL_EVENT_VOICE_TRIGGER,
        SAMPLE_COUNT_GET(), voice);
      auto_voice_trigger(voice);
    }
    return 0;
}

int mmf_set_freq(skred_engine_t *engine, int n, float f) {
  sv.filter_freq[n] = f;
  mmf_set_params(engine, n, f, sv.filter_res[n]);
  return 0;
}

int mmf_set_res(skred_engine_t *engine, int n, float res) {
  if (res > 0) {
    sv.filter_res[n] = res;
    mmf_set_params(engine, n, sv.filter_freq[n], res);
  }
  return 0;
}

int mmf_set_drive(skred_engine_t *engine, int n, float drive) {
  if (n < 0 || n >= synth_config.voice_max) return -1;
  if (drive < 0.0f) drive = 0.0f;
  if (drive > 10.0f) drive = 10.0f;
  if (sv.filter_drive) sv.filter_drive[n] = drive;
  sv.filter[n].drive = drive;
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


int mod_voice_invalid(int voice) {
  return voice < -1 || voice >= synth_config.voice_max;
}

#include "../src/gen/synth_voice_ops_gen.c"
