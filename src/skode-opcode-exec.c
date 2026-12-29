#include "skode.h"
#include "skode_dict_gen.h"
#include "synth.h"
#include "synth-state.h"
#include "synth-ops.h"
#include "seq.h"
#include "control-events.h"
#include "polyphony.h"
#include "container.h"
#include "automation-def.h"
#include "automation-runtime.h"

#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#include "portable_win.h"
#endif

double global_var[ANDS_VAR_MAX];

int skode_voice_valid(int voice) {
  return voice >= 0 && voice < SK_ENG_CFG_C(synth_active_get()).voice_max;
}

int skode_wave_valid(int wave) {
  return wave >= 0 && wave < SK_ENG_CFG_C(synth_active_get()).wave_table_max;
}

int skode_double_to_int(double value, int *out) {
  if (!out || !isfinite(value) || value < INT_MIN || value > INT_MAX) return 0;
  *out = (int)value;
  return 1;
}

int skode_seconds_to_samples(double seconds, uint64_t *out) {
  if (!out || !isfinite(seconds) || seconds < 0.0) return 0;
  long double samples = (long double)seconds * (long double)MAIN_SAMPLE_RATE;
  *out = samples >= (long double)UINT64_MAX ? UINT64_MAX : (uint64_t)samples;
  return 1;
}

uint64_t skode_u64_add(uint64_t a, uint64_t b) {
  return a > UINT64_MAX - b ? UINT64_MAX : a + b;
}

static inline int skode_stream_step_count(const skode_stream_t *s) {
  double range = fabs(s->max - s->min);
  double step = s->step > 0.0 ? s->step : 1.0;
  int count = (int)floor((range / step) + 1e-7) + 1;
  return (count < 1) ? 1 : count;
}

static inline double skode_stream_step_val(const skode_stream_t *s, int pos) {
  double step = s->step > 0.0 ? s->step : 1.0;
  double base_dir = (s->min <= s->max) ? 1.0 : -1.0;
  return s->min + (double)pos * step * base_dir;
}

void skode_stream_copy_ctr(int ctr_id, int dst, int src) {
  if (dst < 0 || dst >= 128 || src < 0 || src >= 128) return;
  skode_stream_t *s_dst = (skode_stream_t *)sk_container_stream_get(ctr_id, dst, 1);
  skode_stream_t *s_src = (skode_stream_t *)sk_container_stream_get(ctr_id, src, 0);
  if (!s_dst || !s_src) return;
  s_dst->len = s_src->len;
  s_dst->mode = s_src->mode;
  s_dst->pos = s_src->pos;
  s_dst->dir = s_src->dir;
  s_dst->min = s_src->min;
  s_dst->max = s_src->max;
  s_dst->step = s_src->step;
  s_dst->val = s_src->val;
  if (s_src->len > 0 && s_src->data) {
    if (s_src->len > s_dst->cap) {
      double *new_data = (double *)realloc(s_dst->data, (size_t)s_src->len * sizeof(double));
      if (!new_data) return;
      s_dst->data = new_data;
      s_dst->cap = s_src->len;
    }
    if (s_dst->data) {
      memcpy(s_dst->data, s_src->data, (size_t)s_src->len * sizeof(double));
    }
  }
}

void skode_stream_mode_ctr(int ctr_id, int n, int mode) {
  if (n < 0 || n >= 128) return;
  skode_stream_t *s = (skode_stream_t *)sk_container_stream_get(ctr_id, n, 1);
  if (s) s->mode = mode;
}

void skode_stream_pos_ctr(int ctr_id, int n, int pos) {
  if (n < 0 || n >= 128) return;
  skode_stream_t *s = (skode_stream_t *)sk_container_stream_get(ctr_id, n, 0);
  if (!s) return;
  if (s->len == -1) {
    int count = skode_stream_step_count(s);
    if (pos >= 0 && count > 0) {
      s->pos = pos % count;
    } else {
      s->pos = 0;
    }
    s->val = skode_stream_step_val(s, s->pos);
    s->dir = 1;
    return;
  }
  s->pos = pos;
  if (pos >= 0 && s->len > 0) {
    s->pos = pos % s->len;
  } else {
    s->pos = 0; s->dir = 1;
  }
  s->dir = 1;
}

void skode_stream_gen_ctr(int ctr_id, int n, double min, double max, double step) {
  if (n < 0 || n >= 128) return;
  skode_stream_t *s = (skode_stream_t *)sk_container_stream_get(ctr_id, n, 1);
  if (!s) return;
  s->len = -1;
  s->min = min;
  s->max = max;
  s->step = fabs(step);
  s->val = min;
  s->dir = 1;
  s->pos = 0;
}

double skode_stream_pull_ctr(int ctr_id, int n) {
  if (n < 0 || n >= 128) return NAN;
  skode_stream_t *s = (skode_stream_t *)sk_container_stream_get(ctr_id, n, 0);
  if (!s) return 0.0;
  int count = 0;
  double val = 0.0;

  if (s->len == -1) {
    count = skode_stream_step_count(s);
    if (s->pos < 0) s->pos = 0;
    if (s->pos >= count) s->pos = count - 1;
    val = skode_stream_step_val(s, s->pos);
    s->val = val;
  } else {
    if (s->len <= 0 || !s->data) return 0.0;
    count = s->len;
    if (s->pos < 0) s->pos = 0;
    if (s->pos >= count) s->pos = count - 1;
    val = s->data[s->pos];
  }

  if (s->mode == 0) {
    s->pos = (s->pos + 1) % count;
  } else if (s->mode == 1) {
    s->pos = (s->pos - 1 + count) % count;
  } else if (s->mode == 2) {
    s->pos += s->dir;
    if (s->pos >= count) {
      s->pos = count > 1 ? count - 2 : 0;
      s->dir = -1;
    } else if (s->pos < 0) {
      s->pos = count > 1 ? 1 : 0;
      s->dir = 1;
    }
  } else if (s->mode == 3) {
    if (s->pos < count - 1) s->pos++;
  } else if (s->mode == 4) {
    s->pos = rand() % count;
  }
  return val;
}

void skode_envelope_velocity_ctx(skred_engine_t *eng, int voice, float x, uint64_t now) {
  if (!eng) eng = synth_active_get();
  if (sk_voice_invalid(eng, voice)) return;
  if (x > 0.0f && SK_ENG_CFG_C(eng).trace_latency) {
      struct timespec ts;
      clock_gettime(CLOCK_MONOTONIC, &ts);
      SK_ENG_SV(eng).latency_timestamp_ns[voice] = (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
  }
  uint64_t t = SK_ENG_SV_C(eng).link_trig_samp[voice];
  if (t > 0) {
    uint64_t qt = t > UINT64_MAX - now ? UINT64_MAX : t + now;
    event_t event = {0};
    event.voice = voice;
    event.opcode.code = SKODE_OP_ENVELOPE_VELOCITY;
    event.opcode.argc = 1;
    event.opcode.arg[0] = x;
    queue_event(qt, &event, 0);
  } else {
    envelope_velocity_ctx(eng, voice, x);
  }
}

void skode_envelope_velocity(int voice, float x, uint64_t now) {
  skode_envelope_velocity_ctx(synth_active_get(), voice, x, now);
}

void skode_queue_repeated(const event_program_t *program, int voice,
    int count, double seconds, int tag) {
  uint64_t dt;
  if (!program || count <= 0 || count > QUEUE_SIZE ||
      !skode_seconds_to_samples(seconds, &dt)) {
    return;
  }
  uint64_t qt = SAMPLE_COUNT_GET();
  for (int i = 0; i < count; i++) {
    if (skode_queue_program(program, voice, qt, tag) != 0) break;
    qt = skode_u64_add(qt, dt);
  }
}

int skode_opcode_supported(skode_opcode_t opcode) {
  switch (opcode) {
    case SKODE_OP_VOICE:
    case SKODE_OP_TEMPO:
    case SKODE_OP_PATTERN_STATE:
    case SKODE_OP_PATTERN_LOOP:
    case SKODE_OP_STREAM_COPY:
    case SKODE_OP_STREAM_MODE:
    case SKODE_OP_STREAM_POS:
    case SKODE_OP_AMP:
    case SKODE_OP_FREQ:
    case SKODE_OP_MIDI_NOTE:
    case SKODE_OP_INST_NOTE:
    case SKODE_OP_PAN:
    case SKODE_OP_VELOCITY:
    case SKODE_OP_ENVELOPE_VELOCITY:
    case SKODE_OP_WAVE_DIRECTION:
    case SKODE_OP_WAVE_LOOP:
    case SKODE_OP_WAVE_LOOP_COUNT:
    case SKODE_OP_LINK_MIDI:
    case SKODE_OP_LINK_VELOCITY:
    case SKODE_OP_TRIGGER_DELAY:
    case SKODE_OP_MUTE:
    case SKODE_OP_MIDI_DETUNE:
    case SKODE_OP_VOICE_RESET:
    case SKODE_OP_TRIGGER:
    case SKODE_OP_LINK_SYNC:
    case SKODE_OP_WAVE:
    case SKODE_OP_VOICE_COPY:
    case SKODE_OP_WAVE_DEFAULT:
    case SKODE_OP_VARIABLE_SET:
    case SKODE_OP_CONTROL_EVENT:
    case SKODE_OP_DELAY_PARAMS:
    case SKODE_OP_DELAY_DAMPING:
    case SKODE_OP_DELAY_FREEZE:
    case SKODE_OP_DELAY_PINGPONG:
    case SKODE_OP_DELAY_TIME:
    case SKODE_OP_DELAY_SYNC:
    case SKODE_OP_DELAY_GRIT:
      return 1;
    case SKODE_OP_AMP_MOD: return 1;
    case SKODE_OP_PHASE_DISTORTION:
    case SKODE_OP_PHASE_MOD:
    case SKODE_OP_PHASE_ENVELOPE:
    case SKODE_OP_PHASE_ENVELOPE_DEPTH:
      return 1;
    case SKODE_OP_FILTER_ENVELOPE:
    case SKODE_OP_FILTER_ENVELOPE_DEPTH:
      return 1;
    case SKODE_OP_FREQ_MOD:
    case SKODE_OP_FREQ_MOD_MODE:
    case SKODE_OP_FREQ_FEEDBACK:
      return 1;
    case SKODE_OP_GLISSANDO: return 1;
    case SKODE_OP_SAMPLE_HOLD: return 1;
    case SKODE_OP_FILTER_MODE:
    case SKODE_OP_FILTER_FREQ:
    case SKODE_OP_FILTER_RESONANCE:
      return 1;
    case SKODE_OP_ENVELOPE_MODE:
    case SKODE_OP_ENVELOPE:
      return 1;
    case SKODE_OP_PAN_MOD: return 1;
    case SKODE_OP_QUANTIZE: return 1;
    case SKODE_OP_RECORD_TRACK: return 1;
    case SKODE_OP_SMOOTHER: return 1;
    case SKODE_OP_RING_MOD: return 1;
    case SKODE_OP_WAVE_RANGE_SET:
    case SKODE_OP_WAVE_LOOP_SET:
    case SKODE_OP_VOICE_CUE_SET:
    case SKODE_OP_JUMP_TO_CUE:
    case SKODE_OP_AUTO_ATTACH:
    case SKODE_OP_AUTO_DETACH:
    case SKODE_OP_AUTO_START:
    case SKODE_OP_AUTO_STOP:
    case SKODE_OP_AUTO_PAUSE:
    case SKODE_OP_AUTO_RESUME:
    case SKODE_OP_AUTO_PARAM:
    case SKODE_OP_POLY_NOTE:
    case SKODE_OP_POLY_RELEASE:
    case SKODE_OP_POLY_BEND:
    case SKODE_OP_FREQ_BEND:
    case SKODE_OP_FREQ_BEND_PARAM:
    case SKODE_OP_AMP_BEND:
    case SKODE_OP_AMP_BEND_PARAM:
    case SKODE_OP_PATTERN_MODULO:
    case SKODE_OP_RATCHET:
      return 1;
    case SKODE_OP_NONE:
    case SKODE_OP_DELAY:
    default:
      return 0;
  }
}

static int skode_opcode_int(const opcode_event_t *opcode, int n, int *value) {
  return opcode && n >= 0 && n < opcode->argc &&
    skode_double_to_int(opcode->arg[n], value);
}

static void skode_opcode_links(skred_engine_t *eng, const opcode_event_t *opcode,
    float * restrict links[SYNTH_VOICE_LINKS_MAX], int voice) {
  for (int i = 0; i < SYNTH_VOICE_LINKS_MAX; i++) {
    int link;
    if (i < opcode->argc && skode_opcode_int(opcode, i, &link) && skode_voice_valid(link)) {
      links[i][voice] = (float)link;
    } else {
      links[i][voice] = -1.0f;
    }
  }
}

void skode_stream_copy(void *ctx, int dst, int src);
void skode_stream_mode(void *ctx, int n, int mode);
void skode_stream_pos(void *ctx, int n, int pos);

static int skode_execute_voice_opcode_inner(skred_engine_t *eng, const opcode_event_t *opcode, int voice) {
  if (!opcode || sk_voice_invalid(eng, voice) ||
      
      opcode->argc > SEQ_OPCODE_ARG_MAX || opcode->var_mask != 0) return -1;
  uint8_t default_mask =
    (opcode->code >= SKODE_OP_DISCRETE_BASE) ? (uint8_t)opcode->mode :
    (opcode->code == SKODE_OP_MIDI_NOTE ||
     opcode->code == SKODE_OP_INST_NOTE ||
     opcode->code == SKODE_OP_MIDI_DETUNE ||
     opcode->code == SKODE_OP_VELOCITY ||
     opcode->code == SKODE_OP_ENVELOPE_VELOCITY ? 1U :
     opcode->code == SKODE_OP_DELAY_PARAMS ? 0x7eU : 0U);
  if (((uint8_t)opcode->mode & ~default_mask) != 0) return -1;
  for (int i = 0; i < opcode->argc; i++) {
    if (!isfinite(opcode->arg[i]) &&
        !(isnan(opcode->arg[i]) && (default_mask & (1U << i)))) {
      return -1;
    }
  }
  int x = 0;
  int x_valid = skode_opcode_int(opcode, 0, &x);
  if (opcode->code >= SKODE_OP_DISCRETE_BASE && opcode->code < SKODE_REALTIME_OPS_CAPACITY) {
    if (g_skode_realtime_ops[opcode->code]) {
      return g_skode_realtime_ops[opcode->code](eng, voice, opcode->arg, opcode->argc);
    }
  }
  switch ((skode_opcode_t)opcode->code) {
    case SKODE_OP_POLY_NOTE:
      {
        int key;
        if (opcode->argc < 4 || opcode->argc > 5 || !x_valid ||
            !skode_opcode_int(opcode, 1, &key)) return -1;
        return skred_poly_note(x, key, opcode->arg[2], opcode->arg[3],
          opcode->argc > 4 ? opcode->arg[4] : 0);
      }
    case SKODE_OP_POLY_RELEASE:
      {
        int key;
        if (opcode->argc < 2 || opcode->argc > 3 || !x_valid ||
            !skode_opcode_int(opcode, 1, &key)) return -1;
        return skred_poly_release(x, key,
          opcode->argc > 2 ? opcode->arg[2] : 0);
      }
    case SKODE_OP_POLY_BEND:
      {
        int key;
        if (opcode->argc < 3 || opcode->argc > 4 || !x_valid ||
            !skode_opcode_int(opcode, 1, &key)) return -1;
        return skred_poly_bend(x, key, opcode->arg[2],
          opcode->argc > 3 ? opcode->arg[3] : 0);
      }
    case SKODE_OP_FREQ_BEND:
      return opcode->argc == 1 ? freq_bend_set(voice, (float)opcode->arg[0]) : -1;
    case SKODE_OP_FREQ_BEND_PARAM:
      return (opcode->argc >= 1 && opcode->argc <= 2)
        ? freq_bend_param_set(voice, (float)opcode->arg[0], opcode->argc > 1 ? (float)opcode->arg[1] : 0.0f)
        : -1;
    case SKODE_OP_AMP_BEND:
      return opcode->argc == 1 ? amp_bend_set(voice, (float)opcode->arg[0]) : -1;
    case SKODE_OP_AMP_BEND_PARAM:
      return (opcode->argc >= 1 && opcode->argc <= 2)
        ? amp_bend_param_set(voice, (float)opcode->arg[0], opcode->argc > 1 ? (float)opcode->arg[1] : 0.0f)
        : -1;
    case SKODE_OP_PATTERN_STATE:
      if (opcode->argc >= 2) {
        if (seq_active_get()->current_pattern >= 0) seq_state_set_locked((int)opcode->arg[0], (int)opcode->arg[1]);
        else seq_state_set((int)opcode->arg[0], (int)opcode->arg[1]);
      }
      return 0;
    case SKODE_OP_PATTERN_LOOP:
      if (opcode->argc >= 3) {
        int var_id = (int)opcode->arg[0];
        int limit = (int)opcode->arg[1];
        int dest_step = (int)opcode->arg[2];
        if (var_id >= 0 && var_id < ANDS_VAR_MAX) {
          if (global_var[var_id] < limit - 1) {
            global_var[var_id] += 1;
            int cur_pat = seq_active_get()->current_pattern;
            if (cur_pat >= 0) seq_step_goto_locked(cur_pat, dest_step);
            else seq_step_goto(cur_pat, dest_step); // Not used currently, but fallback
          } else {
            global_var[var_id] = 0;
          }
        }
      }
      return 0;
    case SKODE_OP_STREAM_COPY:
      if (opcode->argc >= 2) skode_stream_copy_ctr(-1, (int)opcode->arg[0], (int)opcode->arg[1]);
      return 0;
    case SKODE_OP_STREAM_MODE:
      if (opcode->argc >= 2) skode_stream_mode_ctr(-1, (int)opcode->arg[0], (int)opcode->arg[1]);
      return 0;
    case SKODE_OP_STREAM_POS:
      if (opcode->argc >= 2) skode_stream_pos_ctr(-1, (int)opcode->arg[0], (int)opcode->arg[1]);
      return 0;
    case SKODE_OP_AMP:
      return opcode->argc == 1 ? synth_op_amp(voice, opcode->arg[0]) : -1;
    case SKODE_OP_AMP_MOD:
      if (opcode->argc < 2) return amp_mod_set(voice, -1, 0, 0);
      return x_valid ? amp_mod_set(voice, x, opcode->arg[1],
        opcode->argc > 2 ? opcode->arg[2] : 0) : -1;
    case SKODE_OP_WAVE_DIRECTION:
      return opcode->argc == 0 ? wave_dir(voice, -1) :
        (x_valid ? wave_dir(voice, x) : -1);
    case SKODE_OP_WAVE_LOOP:
      return opcode->argc == 0 ? wave_loop(voice, -1) :
        (x_valid ? wave_loop(voice, x) : -1);
    case SKODE_OP_WAVE_LOOP_COUNT:
      return x_valid ? wave_loop_count(voice, x) : -1;
    case SKODE_OP_PHASE_DISTORTION:
      if (opcode->argc == 0) return cz_set(voice, 0, 0.0f);
      if (!x_valid) return -1;
      return cz_set(voice, x,
        opcode->argc > 1 ? opcode->arg[1] : 0.0f);
    case SKODE_OP_PHASE_MOD:
      if (opcode->argc < 2) return cmod_set(voice, -1, 0);
      return x_valid ? cmod_set(voice, x, opcode->arg[1]) : -1;
    case SKODE_OP_PHASE_ENVELOPE:
      if (opcode->argc == 0) {
        sk3_env_adsr_set(voice, 3, SYNTH_OP_CZ_ENV, 0.0f, 0.0f, 1.0f, 0.0f, 0);
        SK_ENG_SV(eng).use_cz_envelope[voice] = 0;
        return 0;
      }
      if (opcode->argc >= 2) {
        float a = opcode->arg[0];
        float d = opcode->arg[1];
        float s = (opcode->argc > 2) ? opcode->arg[2] : 0.0f;
        float r = (opcode->argc > 3) ? opcode->arg[3] : 0.0f;
        sk3_env_adsr_set(voice, 3, SYNTH_OP_CZ_ENV, a, d, s, r, 0);
        SK_ENG_SV(eng).use_cz_envelope[voice] = !(a == 0 && d == 0 && s == 1 && r == 0);
        return 0;
      }
      return -1;
    case SKODE_OP_PHASE_ENVELOPE_DEPTH:
      if (opcode->argc != 1) return -1;
      SK_ENG_SV(eng).cz_env_depth[voice] = opcode->arg[0];
      return 0;
    case SKODE_OP_FREQ:
      return opcode->argc == 1 ? synth_op_pitch(voice, opcode->arg[0]) : -1;
    case SKODE_OP_FILTER_ENVELOPE:
      if (opcode->argc == 0) {
        sk3_env_adsr_set(voice, 1, SYNTH_OP_FILTER_ENV, 0.0f, 0.0f, 1.0f, 0.0f, 0);
        SK_ENG_SV(eng).use_filter_envelope[voice] = 0;
        return 0;
      }
      if (opcode->argc >= 2) {
        float a = opcode->arg[0];
        float d = opcode->arg[1];
        float s = (opcode->argc > 2) ? opcode->arg[2] : 0.0f;
        float r = (opcode->argc > 3) ? opcode->arg[3] : 0.0f;
        sk3_env_adsr_set(voice, 1, SYNTH_OP_FILTER_ENV, a, d, s, r, 0);
        SK_ENG_SV(eng).use_filter_envelope[voice] = !(a == 0 && d == 0 && s == 1 && r == 0);
        return 0;
      }
      return -1;
    case SKODE_OP_FILTER_ENVELOPE_DEPTH:
      if (opcode->argc != 1) return -1;
      SK_ENG_SV(eng).filter_env_depth[voice] = opcode->arg[0];
      return 0;
    case SKODE_OP_FREQ_MOD:
      if (opcode->argc <= 1) return freq_mod_set(voice, -1, 0, 0);
      return x_valid ? freq_mod_set(voice, x, opcode->arg[1],
        opcode->argc > 2 ? opcode->arg[2] : 0) : -1;
    case SKODE_OP_FREQ_MOD_MODE:
      if (!x_valid) return -1;
      return freq_mod_mode_set(voice, x);
    case SKODE_OP_FREQ_FEEDBACK:
      if (opcode->argc != 1) return -1;
      return freq_feedback_set(voice, opcode->arg[0]);
    case SKODE_OP_GLISSANDO:
      if (opcode->argc > 2) return -1;
      if (opcode->argc == 0 || opcode->arg[0] <= 0) {
        SK_ENG_SV(eng).glissando_enable[voice] = 0;
        SK_ENG_SV(eng).glissando_time[voice] = 0;
        SK_ENG_SV(eng).glissando_mode[voice] = 0;
      } else {
        SK_ENG_SV(eng).glissando_time[voice] = opcode->arg[0];
        SK_ENG_SV(eng).glissando_mode[voice] = (opcode->argc > 1) ? (int)opcode->arg[1] : 0;
      }
      return 0;
    case SKODE_OP_LINK_MIDI:
      if (opcode->argc < 1) return -1;
      skode_opcode_links(eng, opcode, SK_ENG_SV(eng).link_midi, voice);
      return 0;
    case SKODE_OP_SAMPLE_HOLD:
      if (!x_valid) return -1;
      SK_ENG_SV(eng).sample_hold_ratio[voice] = (float)x;
      if (opcode->argc > 1) {
        int m;
        if (!skode_opcode_int(opcode, 1, &m)) SK_ENG_SV(eng).sample_hold_mode[voice] = m;
      }
      return 0;
    case SKODE_OP_LINK_VELOCITY:
      if (opcode->argc < 1) return -1;
      skode_opcode_links(eng, opcode, SK_ENG_SV(eng).link_velo, voice);
      return 0;
    case SKODE_OP_TRIGGER_DELAY:
      if (opcode->argc != 1) return -1;
      if (opcode->arg[0] <= 0) {
        SK_ENG_SV(eng).link_trig[voice] = -1;
        SK_ENG_SV(eng).link_trig_samp[voice] = 0;
      } else {
        long double samples =
          (long double)opcode->arg[0] * MAIN_SAMPLE_RATE;
        SK_ENG_SV(eng).link_trig[voice] = opcode->arg[0];
        SK_ENG_SV(eng).link_trig_samp[voice] = samples >= (long double)UINT64_MAX ?
          UINT64_MAX : (uint64_t)samples;
      }
      return 0;
    case SKODE_OP_FILTER_MODE:
      if (!x_valid) return -1;
      {
        int mode = (int)x;
        int character = SK_ENG_SV(eng).filter_mode[voice] / 10;
        if (opcode->argc > 1) {
          int c;
          if (!skode_opcode_int(opcode, 1, &c)) character = c;
        }
        SK_ENG_SV(eng).filter_mode[voice] = (character * 10) + (mode % 10);
        mmf_set_params(eng, voice, SK_ENG_SV(eng).filter_freq[voice], SK_ENG_SV(eng).filter_res[voice]);
      }
      return 0;
    case SKODE_OP_FILTER_FREQ:
      return opcode->argc == 1 ? synth_op_filter_freq(voice, opcode->arg[0]) : -1;
    case SKODE_OP_ENVELOPE_MODE:
      if (!x_valid) return -1;
      SK_ENG_SV(eng).amp_envelope_mode[voice] = x;
      auto_lane_set_one_shot(voice, 0, x == 1);
      return 0;
    case SKODE_OP_ENVELOPE_VELOCITY:
      return opcode->argc == 1 ?
        envelope_velocity_ctx(eng, voice, opcode->arg[0]) : -1;
    case SKODE_OP_VELOCITY:
      return opcode->argc == 1 ?
        skode_linked_velocity_ctx(eng, voice, opcode->arg[0], eng->sample_count) : -1;
    case SKODE_OP_MUTE:
      return x_valid ? wave_mute_ctx(eng, voice, x) : -1;
    case SKODE_OP_MIDI_NOTE:
      if (opcode->argc != 1 && opcode->argc != 2) return -1;
      return skode_midi_note_ctx(eng, voice, opcode->arg[0],
        opcode->argc == 2 ? opcode->arg[1] : 0);
    case SKODE_OP_INST_NOTE:
      if (opcode->argc < 1 || opcode->argc > 3) return -1;
      {
        float note = opcode->arg[0];
        float vel = opcode->argc > 1 ? opcode->arg[1] : 1.0f;
        float cents = opcode->argc > 2 ? opcode->arg[2] : 0.0f;
        return skode_inst_note_ctx(eng, voice, note, vel, cents);
      }
    case SKODE_OP_MIDI_DETUNE:
      if (opcode->argc < 1 || opcode->argc > 2) return -1;
      if (!isnan(opcode->arg[0]))
        SK_ENG_SV(eng).midi_transpose[voice] = opcode->arg[0];
      if (opcode->argc > 1) SK_ENG_SV(eng).midi_cents[voice] = opcode->arg[1];
      return 0;
    case SKODE_OP_PAN:
      return opcode->argc == 1 ? synth_op_pan(voice, opcode->arg[0]) : -1;
    case SKODE_OP_QUANTIZE:
      if (!x_valid) return -1;
      {
        int bits = (int)x;
        int curve = SK_ENG_SV(eng).quantize[voice] / 100;
        if (opcode->argc > 1) {
          int c;
          if (!skode_opcode_int(opcode, 1, &c)) curve = c;
        }
        wave_quant(voice, (curve * 100) + (bits % 100));
      }
      return 0;
    case SKODE_OP_FILTER_RESONANCE:
      return opcode->argc == 1 ? synth_op_filter_res(voice, opcode->arg[0]) : -1;
    case SKODE_OP_RECORD_TRACK:
      return x_valid ? synth_record_track_set(voice, x) : -1;
    case SKODE_OP_SMOOTHER:
      if (opcode->argc != 1) return -1;
      if (opcode->arg[0] <= 0) {
        SK_ENG_SV(eng).smoother_enable[voice] = 0;
      } else {
        SK_ENG_SV(eng).smoother_enable[voice] = 1;
        SK_ENG_SV(eng).smoother_smoothing[voice] = opcode->arg[0];
      }
      return 0;
    case SKODE_OP_VOICE_RESET:
      return x_valid ? wave_reset(x) : -1;
    case SKODE_OP_ENVELOPE:
      if (opcode->argc == 0) {
        return envelope_set(voice, 0.0f, 0.0f, 1.0f, 0.0f);
      }
      if (opcode->argc >= 2) {
        float a = opcode->arg[0];
        float d = opcode->arg[1];
        float s = (opcode->argc > 2) ? opcode->arg[2] : 0.0f;
        float r = (opcode->argc > 3) ? opcode->arg[3] : 0.0f;
        return envelope_set(voice, a, d, s, r);
      }
      return -1;
    case SKODE_OP_TRIGGER:
      if (opcode->argc != 0) return -1;
      envelope_velocity(voice, 1);
      for (int i = 0; i < SYNTH_VOICE_LINKS_MAX; i++) {
        if (SK_ENG_SV(eng).link_velo[i][voice] >= 0) envelope_velocity(SK_ENG_SV(eng).link_velo[i][voice], 1);
      }
      return 0;
    case SKODE_OP_LINK_SYNC:
      skode_opcode_links(eng, opcode, SK_ENG_SV(eng).link_sync, voice);
      osc_hard_sync_sanitize(voice);
      return 0;
    case SKODE_OP_WAVE:
      if (!x_valid || wave_set(voice, x) != 0) return -1;
      if (opcode->argc > 1) {
        int value;
        if (!skode_opcode_int(opcode, 1, &value)) return -1;
        SK_ENG_SV(eng).interpolate[voice] = value != 0;
      }
      if (opcode->argc > 2) {
        int value;
        if (!skode_opcode_int(opcode, 2, &value)) return -1;
        SK_ENG_SV(eng).one_shot[voice] = value != 0;
      } else SK_ENG_SV(eng).one_shot[voice] = SK_ENG_SW(eng).one_shot[x];
      osc_reclassify(eng, voice);
      return 0;
    case SKODE_OP_VOICE_COPY:
      return x_valid && skode_voice_valid(x) ? voice_copy(voice, x) : -1;
    case SKODE_OP_WAVE_DEFAULT:
      return opcode->argc == 0 ? wave_default(voice) : -1;
    case SKODE_OP_VARIABLE_SET:
      if (opcode->argc != 2 || !x_valid ||
          x < 0 || x >= ANDS_VAR_MAX) return -1;
      global_var[x] = opcode->arg[1];
      return 0;
    case SKODE_OP_CONTROL_EVENT:
      return skode_emit_control_event_opcode(opcode, voice, -1, -1, -1);
    case SKODE_OP_DELAY_PARAMS:
      {
        int bus = 1;
        int coarse, fine, feedback, mod_freq, mod_depth, level;
        if (opcode->argc < 1 || opcode->argc > 7 ||
            !skode_opcode_int(opcode, 0, &bus)) return -1;
        delay_params_get(eng, bus, &coarse, &fine, &feedback, &mod_freq,
          &mod_depth, &level);
        if (opcode->argc > 1 && isfinite(opcode->arg[1]) &&
            !skode_opcode_int(opcode, 1, &coarse)) return -1;
        if (opcode->argc > 2 && isfinite(opcode->arg[2]) &&
            !skode_opcode_int(opcode, 2, &fine)) return -1;
        if (opcode->argc > 3 && isfinite(opcode->arg[3]) &&
            !skode_opcode_int(opcode, 3, &feedback)) return -1;
        if (opcode->argc > 4 && isfinite(opcode->arg[4]) &&
            !skode_opcode_int(opcode, 4, &mod_freq)) return -1;
        if (opcode->argc > 5 && isfinite(opcode->arg[5]) &&
            !skode_opcode_int(opcode, 5, &mod_depth)) return -1;
        if (opcode->argc > 6 && isfinite(opcode->arg[6]) &&
            !skode_opcode_int(opcode, 6, &level)) return -1;
        return delay_params_set(eng, bus, coarse, fine, feedback, mod_freq,
          mod_depth, level);
      }
    case SKODE_OP_DELAY_DAMPING:
      {
        int bus = 1;
        int damping, hp;
        if (opcode->argc < 1 || opcode->argc > 3 ||
            !skode_opcode_int(opcode, 0, &bus)) return -1;
        delay_damping_get(eng, bus, &damping, &hp);
        if (opcode->argc > 1 && isfinite(opcode->arg[1]) &&
            !skode_opcode_int(opcode, 1, &damping)) return -1;
        if (opcode->argc > 2 && isfinite(opcode->arg[2]) &&
            !skode_opcode_int(opcode, 2, &hp)) return -1;
        return delay_damping_set(eng, bus, damping, hp);
      }
    case SKODE_OP_DELAY_FREEZE:
      {
        int bus = 1;
        int on;
        if (opcode->argc < 1 || opcode->argc > 2 ||
            !skode_opcode_int(opcode, 0, &bus)) return -1;
        on = delay_freeze_get(eng, bus);
        if (opcode->argc > 1 && isfinite(opcode->arg[1]) &&
            !skode_opcode_int(opcode, 1, &on)) return -1;
        return delay_freeze_set(eng, bus, on);
      }
    case SKODE_OP_DELAY_PINGPONG:
      {
        int bus = 1;
        int on;
        if (opcode->argc < 1 || opcode->argc > 2 ||
            !skode_opcode_int(opcode, 0, &bus)) return -1;
        on = delay_pingpong_get(eng, bus);
        if (opcode->argc > 1 && isfinite(opcode->arg[1]) &&
            !skode_opcode_int(opcode, 1, &on)) return -1;
        return delay_pingpong_set(eng, bus, on);
      }
    case SKODE_OP_DELAY_TIME:
      {
        int bus;
        if (opcode->argc != 2 || !skode_opcode_int(opcode, 0, &bus) ||
            !isfinite(opcode->arg[1])) return -1;
        return delay_time_ms_set(eng, bus, (float)opcode->arg[1]);
      }
    case SKODE_OP_DELAY_SYNC:
      {
        int bus;
        if (opcode->argc != 3 || !skode_opcode_int(opcode, 0, &bus) ||
            !isfinite(opcode->arg[1]) || !isfinite(opcode->arg[2])) return -1;
        return delay_time_sync_set(eng, bus, (float)opcode->arg[1],
          (float)opcode->arg[2]);
      }
    case SKODE_OP_DELAY_GRIT:
      {
        int bus = 1;
        int bits, native;
        if (opcode->argc < 1 || opcode->argc > 3 ||
            !skode_opcode_int(opcode, 0, &bus)) return -1;
        delay_grit_get(eng, bus, &bits, &native);
        if (opcode->argc > 1 && isfinite(opcode->arg[1]) &&
            !skode_opcode_int(opcode, 1, &bits)) return -1;
        if (opcode->argc > 2 && isfinite(opcode->arg[2]) &&
            !skode_opcode_int(opcode, 2, &native)) return -1;
        return delay_grit_set(eng, bus, bits, native);
      }
    case SKODE_OP_RING_MOD:
      if (opcode->argc < 1 || opcode->argc > 2) return -1;
      SK_ENG_SV(eng).ring_osc[voice] =
        x_valid && skode_voice_valid(x) ? x : -1;
      SK_ENG_SV(eng).ring_amount[voice] =
        opcode->argc > 1 ? opcode->arg[1] : 0;
      return 0;
    case SKODE_OP_WAVE_RANGE_SET:
      if (opcode->argc == 2) {
        voice_wave_range_set(voice, opcode->arg[0], opcode->arg[1]);
        return 0;
      }
      if (opcode->argc == 0) {
        voice_wave_range_reset(voice);
        return 0;
      }
      return -1;
    case SKODE_OP_WAVE_LOOP_SET:
      if (opcode->argc == 2) {
        voice_loop_points_set(voice, opcode->arg[0], opcode->arg[1]);
        return 0;
      }
      if (opcode->argc == 0) {
        voice_loop_points_reset(voice);
        return 0;
      }
      return -1;
    case SKODE_OP_VOICE_CUE_SET: {
      int wave = SK_ENG_SV(eng).wave_table_index[voice];
      if (opcode->argc >= 1) {
        int cue_idx = (int)opcode->arg[0];
        if (skode_wave_valid(wave) && SK_ENG_SW(eng).cues && SK_ENG_SW(eng).num_cues &&
            cue_idx >= 0 && cue_idx < SK_ENG_SW(eng).num_cues[wave] && SK_ENG_SW(eng).cues[wave]) {
          sk_cue_t *c = &SK_ENG_SW(eng).cues[wave][cue_idx];
          int start = (int)c->start;
          int end = (int)c->end;
          if (end <= start) end = SK_ENG_SW(eng).size[wave];
          voice_wave_range_set(voice, start, end);
          if (c->type == SK_CUE_LOOP_SUSTAIN || c->type == SK_CUE_LOOP_RELEASE) {
            voice_loop_points_set(voice, (int)c->start, (int)c->end);
          }
          return 0;
        }
      } else if (opcode->argc == 0) {
        voice_wave_range_reset(voice);
        return 0;
      }
      return -1;
    }
    case SKODE_OP_JUMP_TO_CUE: {
      int target_voice = voice;
      int cue_idx = 0;
      if (opcode->argc >= 2) {
        target_voice = (int)opcode->arg[0];
        cue_idx = (int)opcode->arg[1];
      } else if (opcode->argc == 1) {
        cue_idx = (int)opcode->arg[0];
      } else {
        return -1;
      }
      if (!skode_voice_valid(target_voice)) return -1;
      return voice_jump_to_cue(target_voice, cue_idx);
    }
    case SKODE_OP_TEMPO:
      if (opcode->argc >= 1) {
        float bpm = (float)opcode->arg[0];
        float sub = (opcode->argc >= 2 && opcode->arg[1] > 0.0) ? (float)opcode->arg[1] : 16.0f;
        tempo_set_subdivision_locked(bpm, sub, 1);
      }
      return 0;
    case SKODE_OP_AUTO_ATTACH: {
      if (opcode->argc < 2) return -1;
      int lane = (int)opcode->arg[0];
      uint16_t def_id = (uint16_t)opcode->arg[1];
      const auto_def_t *def = auto_registry_find(def_id);
      if (!def) return -1;
      auto_instance_t *inst = auto_instance_create(def);
      if (!inst) return -1;
      return auto_lane_attach(voice, lane, inst);
    }
    case SKODE_OP_AUTO_DETACH: {
      int lane = opcode->argc >= 1 ? (int)opcode->arg[0] : 0;
      return auto_lane_detach(voice, lane);
    }
    case SKODE_OP_AUTO_START: {
      int lane = opcode->argc >= 1 ? (int)opcode->arg[0] : 0;
      uint64_t epoch = (opcode->argc >= 2 && opcode->arg[1] > 0.0f) ? (uint64_t)opcode->arg[1] : SAMPLE_COUNT_GET();
      return auto_lane_start(voice, lane, epoch);
    }
    case SKODE_OP_AUTO_STOP: {
      int lane = opcode->argc >= 1 ? (int)opcode->arg[0] : 0;
      return auto_lane_stop(voice, lane);
    }
    case SKODE_OP_AUTO_PAUSE: {
      int lane = opcode->argc >= 1 ? (int)opcode->arg[0] : 0;
      return auto_lane_pause(voice, lane);
    }
    case SKODE_OP_AUTO_RESUME: {
      int lane = opcode->argc >= 1 ? (int)opcode->arg[0] : 0;
      return auto_lane_resume(voice, lane);
    }
    case SKODE_OP_AUTO_PARAM: {
      if (opcode->argc < 3) return -1;
      int lane = (int)opcode->arg[0];
      uint8_t param = (uint8_t)opcode->arg[1];
      float val = opcode->arg[2];
      const auto_lane_t *l = auto_lane_get(voice, lane);
      if (!l || !l->instance) return -1;
      if (opcode->argc >= 4 && opcode->arg[3] > 0.0f) {
        return auto_instance_schedule_param(l->instance, param, val, (uint64_t)opcode->arg[3]);
      } else {
        return auto_instance_set_param(l->instance, param, val);
      }
    }
    case SKODE_OP_NONE:
    case SKODE_OP_DELAY:
    case SKODE_OP_VOICE:
    default:
      return -1;
  }
}

int skode_execute_voice_opcode_ctx(skred_engine_t *eng, const opcode_event_t *opcode, int voice) {
  if (!eng) eng = synth_active_get();
  sk_auto_rt_t *prev_auto = eng->auto_rt ? sk_auto_rt_bind(eng->auto_rt) : NULL;
  int r = skode_execute_voice_opcode_inner(eng, opcode, voice);
  if (eng->auto_rt) sk_auto_rt_bind(prev_auto);
  return r;
}

int skode_execute_voice_opcode(const opcode_event_t *opcode, int voice) {
  return skode_execute_voice_opcode_ctx(synth_active_get(), opcode, voice);
}
