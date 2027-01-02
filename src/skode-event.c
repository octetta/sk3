#include "skode.h"

#include <math.h>
#include <string.h>

#include "seq.h"
#include "synth-config.h"
#include "synth-state.h"
#include "synth.h"
#include "control-events.h"
#include "container.h"

_Static_assert(SKODE_OP_FREQ_FEEDBACK <= UINT16_MAX,
  "Skode opcodes must fit in opcode_event_t.code");
_Static_assert(SEQ_PROGRAM_OP_MAX <= UINT16_MAX,
  "Compiled program length must fit in event_program_t.count");

const char *skode_opcode_name(uint16_t opcode) {
  static const char *const names[] = {
    "NONE", "DELAY", "VOICE", "AMP", "FREQ", "MIDI_NOTE", "PAN",
    "VELOCITY", "ENVELOPE_VELOCITY", "AMP_MOD", "WAVE_DIRECTION",
    "WAVE_LOOP", "PHASE_DISTORTION", "PHASE_MOD", "FILTER_ENVELOPE",
    "FILTER_ENVELOPE_DEPTH", "FREQ_MOD", "FREQ_MOD_MODE", "GLISSANDO",
    "LINK_MIDI", "SAMPLE_HOLD", "LINK_VELOCITY", "TRIGGER_DELAY",
    "FILTER_MODE", "FILTER_FREQ", "ENVELOPE_MODE", "MUTE",
    "MIDI_DETUNE", "PAN_MOD", "QUANTIZE", "FILTER_RESONANCE",
    "RECORD_TRACK", "SMOOTHER", "VOICE_RESET", "ENVELOPE", "TRIGGER",
    "LINK_SYNC", "WAVE", "VOICE_COPY", "WAVE_DEFAULT", "VARIABLE_SET",
    "RING_MOD", "WAVE_LOOP_COUNT", "CONTROL_EVENT", "DELAY_PARAMS",
    "WAVE_RANGE_SET", "WAVE_LOOP_SET", "POLY_NOTE", "POLY_RELEASE",
    "POLY_BEND", "PHASE_ENVELOPE", "PHASE_ENVELOPE_DEPTH",
    "FREQ_FEEDBACK", "FREQ_BEND", "FREQ_BEND_PARAM",
    "AMP_BEND", "AMP_BEND_PARAM", "PATTERN_MODULO",
    "PATTERN_STATE", "PATTERN_LOOP", "PATTERN_SET",
    "PATTERN_MUTE", "PATTERN_QUEUE", "PATTERN_GOTO",
    "PATTERN_STATE_ALL", "PATTERN_REWIND",
    "STREAM_COPY", "STREAM_MODE", "STREAM_POS", "RATCHET",
    "DELAY_DAMPING", "DELAY_FREEZE", "DELAY_PINGPONG", "DELAY_TIME",
    "DELAY_SYNC", "DELAY_GRIT", "TEMPO", "INST_NOTE", "VOICE_CUE_SET",
    "JUMP_TO_CUE",
  };
  _Static_assert(sizeof(names) / sizeof(names[0]) == SKODE_OP_JUMP_TO_CUE + 1,
    "skode_opcode_name array size must match opcode enum count");
  if (opcode < sizeof(names) / sizeof(names[0])) return names[opcode];
  return skode_discrete_opcode_name(opcode);
}

static int event_voice_valid(int voice) {
  return voice >= 0 && voice < SK_ENG_CFG_C(synth_active_get()).voice_max;
}

static uint8_t voice_is_rest[VOICE_MAX];

int skode_midi_note_ctx(skred_engine_t *eng, int voice, float note, float cents) {
  if (!eng) eng = synth_active_get();
  if (sk_voice_invalid(eng, voice)) return -1;
  if (skode_float_is_tie(note)) {
    return 0;
  }
  if (isnan(note) || (note < 0.0f && note < -127.0f)) {
    voice_is_rest[voice] = 1;
    skode_linked_velocity_ctx(eng, voice, 0.0f, eng->sample_count);
    return 0;
  }
  voice_is_rest[voice] = 0;
  float pitch = note < 0.0f ? -note : note;
  int result = freq_midi_ctx(eng, voice, pitch, cents);
  for (int i = 0; i < SYNTH_VOICE_LINKS_MAX; i++) {
    if (SK_ENG_SV_C(eng).link_midi[i][voice] >= 0) freq_midi_ctx(eng, SK_ENG_SV_C(eng).link_midi[i][voice], pitch, cents);
  }
  return result;
}

int skode_midi_note(int voice, float note, float cents) {
  return skode_midi_note_ctx(synth_active_get(), voice, note, cents);
}

int skode_inst_note_ctx(skred_engine_t *eng, int voice, float note, float velocity, float cents) {
  if (!eng) eng = synth_active_get();
  if (sk_voice_invalid(eng, voice)) return -1;
  if (skode_float_is_tie(note)) {
    return 0;
  }
  if (isnan(note) || note < -127.0f) {
    voice_is_rest[voice] = 1;
    skode_linked_velocity_ctx(eng, voice, 0.0f, eng->sample_count);
    return 0;
  }
  voice_is_rest[voice] = 0;
  float pitch = note < 0.0f ? -note : note;
  freq_midi_ctx(eng, voice, pitch, cents);
  for (int i = 0; i < SYNTH_VOICE_LINKS_MAX; i++) {
    if (SK_ENG_SV_C(eng).link_midi[i][voice] >= 0) freq_midi_ctx(eng, SK_ENG_SV_C(eng).link_midi[i][voice], pitch, cents);
  }

  if (note >= 0.0f) {
    float vel = velocity > 0.0f ? velocity : 1.0f;
    skode_linked_velocity_ctx(eng, voice, vel, eng->sample_count);
  }
  return 0;
}

int skode_inst_note(int voice, float note, float velocity, float cents) {
  return skode_inst_note_ctx(synth_active_get(), voice, note, velocity, cents);
}

int skode_linked_freq_ctx(skred_engine_t *eng, int voice, float hz) {
  if (!eng) eng = synth_active_get();
  if (sk_voice_invalid(eng, voice)) return -1;
  int result = freq_set_ctx(eng, voice, hz);
  for (int i = 0; i < SYNTH_VOICE_LINKS_MAX; i++) {
    if (SK_ENG_SV_C(eng).link_midi[i][voice] >= 0) freq_set_ctx(eng, (int)SK_ENG_SV_C(eng).link_midi[i][voice], hz);
  }
  return result;
}

int skode_linked_freq(int voice, float hz) {
  return skode_linked_freq_ctx(synth_active_get(), voice, hz);
}

static inline float sk_hum_bipolar(void) {
  static uint32_t s = 0x6d2b79f5u;
  s ^= s << 13;
  s ^= s >> 17;
  s ^= s << 5;
  return ((float)(s & 0xFFFFu) / 32767.5f) - 1.0f;
}

int skode_linked_velocity_ctx(skred_engine_t *eng, int voice, float velocity, uint64_t sample) {
  if (!eng) eng = synth_active_get();
  if (sk_voice_invalid(eng, voice)) return -1;
  if (!skode_float_is_tie(velocity) && voice_is_rest[voice]) {
    velocity = 0.0f;
  }
  if (!skode_float_is_tie(velocity) && velocity > 0.0f) {
    float hv = SK_ENG_SV_C(eng).humanize_vel[voice];
    float hc = SK_ENG_SV_C(eng).humanize_cents[voice];
    if (hv > 0.0f) {
      velocity *= (1.0f + sk_hum_bipolar() * 0.44f * hv);
      if (velocity < 0.05f) velocity = 0.05f;
      if (velocity > 1.50f) velocity = 1.50f;
    }
    if (hc > 0.0f) {
      SK_ENG_SV_C(eng).midi_cents[voice] = sk_hum_bipolar() * hc;
    }
  }
  skode_envelope_velocity_ctx(eng, voice, velocity, sample);
  for (int i = 0; i < SYNTH_VOICE_LINKS_MAX; i++) {
    if (SK_ENG_SV_C(eng).link_velo[i][voice] >= 0) skode_envelope_velocity_ctx(eng, SK_ENG_SV_C(eng).link_velo[i][voice], velocity, sample);
  }
  return 0;
}

int skode_linked_velocity(int voice, float velocity, uint64_t sample) {
  return skode_linked_velocity_ctx(synth_active_get(), voice, velocity, sample);
}

extern double skode_stream_pull(void *ctx, int n);

static int execute_opcode(const event_t *event, int voice) {
  const opcode_event_t *opcode = &event->opcode;
  if (!event || !opcode || !event_voice_valid(voice)) return -1;
  
  if (opcode->argc > SEQ_OPCODE_ARG_MAX) return -1;
  int ctr_id = event->container_id;
  double *vbank = sk_container_var_bank(ctr_id);
  opcode_event_t resolved = *opcode;
  for (int i = 0; i < opcode->argc; i++) {
    if (opcode->stream_mask & (1U << i)) {
      int stream_idx = (int)opcode->arg[i];
      if (stream_idx >= 0 && stream_idx < ANDS_VAR_MAX) {
        resolved.arg[i] = skode_double_to_float_note(skode_stream_pull_ctr(ctr_id, stream_idx));
      }
    } else if (opcode->var_mask & (1U << i)) {
      int variable = (int)opcode->arg[i];
      if (variable < 0 || variable >= ANDS_VAR_MAX) return -1;
      resolved.arg[i] = skode_double_to_float_note(vbank[variable]);
    }
    if (!isfinite(resolved.arg[i]) &&
        !(isnan(resolved.arg[i]) &&
          ((uint8_t)opcode->mode & (1U << i)))) {
      return -1;
    }
  }
  resolved.var_mask = 0;
  resolved.stream_mask = 0;
  
  sk_seq_state_t *sq = seq_active_get();
  int p = event->source_valid ? event->pattern : sq->current_pattern;
  
  switch (resolved.code) {
    case SKODE_OP_PATTERN_SET:
      if (resolved.argc >= 1 && resolved.arg[0] >= 0 && resolved.arg[0] < PATTERNS_MAX) {
        sq->current_pattern = (int)resolved.arg[0];
        skred_control_pattern_event(SKRED_CONTROL_EVENT_PATTERN_CHANGE, SAMPLE_COUNT_GET(), sq->current_pattern, 0);
      }
      return 0;
    case SKODE_OP_PATTERN_STATE:
      if (resolved.argc >= 1 && p >= 0 && p < PATTERNS_MAX) {
        seq_state_set_locked(p, (int)resolved.arg[0]);
      }
      return 0;
    case SKODE_OP_PATTERN_MUTE:
      if (resolved.argc >= 1 && p >= 0 && p < PATTERNS_MAX) {
        sq->mute[p] = (int)resolved.arg[0];
        skred_control_pattern_event(SKRED_CONTROL_EVENT_MUTE_CHANGE, SAMPLE_COUNT_GET(), p, (int)resolved.arg[0]);
      }
      return 0;
    case SKODE_OP_PATTERN_QUEUE:
      if (resolved.argc >= 1 && p >= 0 && p < PATTERNS_MAX) {
        int state = (int)resolved.arg[0];
        sq->pending_state[p] = state == 1 ? 1 : (state == 0 ? 2 : 0);
        skred_control_pattern_event(SKRED_CONTROL_EVENT_PATTERN_QUEUE, SAMPLE_COUNT_GET(), p, state);
      }
      return 0;
    case SKODE_OP_PATTERN_GOTO:
      if (resolved.argc >= 1 && resolved.arg[0] >= 0 && 1 && p >= 0 && p < PATTERNS_MAX) {
        seq_step_goto_locked(p, (int)resolved.arg[0]);
      }
      return 0;
    case SKODE_OP_PATTERN_REWIND:
      seq_rewind();
      return 0;
    case SKODE_OP_PATTERN_STATE_ALL:
      if (resolved.argc >= 1) {
        if (event->container_id >= 0) {
          sk_container_state_all_patterns(event->container_id, (int)resolved.arg[0], 1);
        } else {
          for (int i = 0; i < PATTERNS_MAX; i++) {
            seq_state_set_locked(i, (int)resolved.arg[0]);
          }
        }
      }
      return 0;
    case SKODE_OP_STREAM_COPY:
      if (resolved.argc >= 2) skode_stream_copy_ctr(ctr_id, (int)resolved.arg[0], (int)resolved.arg[1]);
      return 0;
    case SKODE_OP_STREAM_MODE:
      if (resolved.argc >= 2) skode_stream_mode_ctr(ctr_id, (int)resolved.arg[0], (int)resolved.arg[1]);
      return 0;
    case SKODE_OP_STREAM_POS:
      if (resolved.argc >= 2) skode_stream_pos_ctr(ctr_id, (int)resolved.arg[0], (int)resolved.arg[1]);
      return 0;
    case SKODE_OP_VARIABLE_SET:
      if (resolved.argc >= 2) {
        int var_id = (int)resolved.arg[0];
        if (var_id >= 0 && var_id < ANDS_VAR_MAX) vbank[var_id] = resolved.arg[1];
      }
      return 0;
    case SKODE_OP_PATTERN_LOOP:
      if (resolved.argc >= 3 && p >= 0 && p < PATTERNS_MAX) {
        int var_id = (int)resolved.arg[0];
        int limit = (int)resolved.arg[1];
        int dest_step = (int)resolved.arg[2];
        if (var_id >= 0 && var_id < ANDS_VAR_MAX) {
          if (vbank[var_id] < limit - 1) {
            vbank[var_id] += 1;
            seq_step_goto_locked(p, dest_step);
          } else {
            vbank[var_id] = 0;
          }
        }
      }
      return 0;
    case SKODE_OP_AUTO_ATTACH:
      if (ctr_id >= 0 && resolved.argc >= 2 &&
          ((opcode->var_mask & (1U << 1)) || (opcode->stream_mask & (1U << 1)))) {
        int pa = sk_container_xlat_auto(ctr_id, (int)resolved.arg[1], 0);
        if (pa < 0) return -1;
        resolved.arg[1] = (float)pa;
      }
      return skode_execute_voice_opcode(&resolved, voice);
    case SKODE_OP_POLY_NOTE:
    case SKODE_OP_POLY_RELEASE:
    case SKODE_OP_POLY_BEND:
      if (ctr_id >= 0 && resolved.argc >= 1 &&
          ((opcode->var_mask & 1U) || (opcode->stream_mask & 1U))) {
        int pp = sk_container_xlat_poly_pool(ctr_id, (int)resolved.arg[0], 0);
        if (pp < 0) return -1;
        resolved.arg[0] = (float)pp;
      }
      return skode_execute_voice_opcode(&resolved, voice);
    default:
      return skode_execute_voice_opcode(&resolved, voice);
  }
}

static int skode_emit_control_event_opcode_ctr(const opcode_event_t *opcode, int voice,
    int pattern, int step, int tag, int ctr_id) {
  if (!opcode || !event_voice_valid(voice) ||
      opcode->code != SKODE_OP_CONTROL_EVENT ||
      opcode->argc < 1 || opcode->argc > 4) return -1;
  double *vbank = sk_container_var_bank(ctr_id);
  double arg[4] = {0};
  for (int i = 0; i < opcode->argc; i++) {
    if (opcode->stream_mask & (1U << i)) {
      int stream_idx = (int)opcode->arg[i];
      if (stream_idx >= 0 && stream_idx < ANDS_VAR_MAX) {
        arg[i] = skode_stream_pull_ctr(ctr_id, stream_idx);
      }
    } else if (opcode->var_mask & (1U << i)) {
      int variable = (int)opcode->arg[i];
      if (variable < 0 || variable >= ANDS_VAR_MAX) return -1;
      arg[i] = vbank[variable];
    } else {
      arg[i] = opcode->arg[i];
    }
    if (!isfinite(arg[i])) return -1;
  }
  if (floor(arg[0]) != arg[0] || arg[0] < INT32_MIN || arg[0] > INT32_MAX)
    return -1;
  skred_control_user_event(SAMPLE_COUNT_GET(), voice, pattern, step, tag,
    SKODE_OP_CONTROL_EVENT, (int)arg[0], opcode->argc - 1, &arg[1]);
  return 0;
}

int skode_emit_control_event_opcode(const opcode_event_t *opcode, int voice,
    int pattern, int step, int tag) {
  return skode_emit_control_event_opcode_ctr(opcode, voice, pattern, step, tag, -1);
}

int skode_execute_event(const event_t *event, skode_t *ctx) {
  (void)ctx;
  if (!event) return -1;
  int voice = event->voice;
  if (event->voice_var) {
    int variable = event->voice_var - 1;
    if (variable < 0 || variable >= ANDS_VAR_MAX) return -1;
    double *vbank = sk_container_var_bank(event->container_id);
    double value = vbank[variable];
    if (!isfinite(value) || value < 0.0 || floor(value) != value) {
      return -1;
    }
    int raw_v = (int)value;
    if (event->container_id >= 0) {
      if (!sk_container_valid(event->container_id, event->container_gen)) return -1;
      raw_v = sk_container_xlat_voice(event->container_id, raw_v);
    }
    if (raw_v < 0 || raw_v >= SK_ENG_CFG_C(synth_active_get()).voice_max) return -1;
    voice = raw_v;
  }
  if (event->source_valid)
    skred_control_voice_source(voice, event->pattern, event->step, event->tag,
      event->opcode.code);
  else
    skred_control_voice_source(voice, -1, -1, -1, event->opcode.code);
  if (event->opcode.code == SKODE_OP_CONTROL_EVENT) {
    return skode_emit_control_event_opcode_ctr(&event->opcode, voice,
      event->source_valid ? event->pattern : -1,
      event->source_valid ? event->step : -1,
      event->source_valid ? event->tag : -1,
      event->container_id);
  }
  return execute_opcode(event, voice);
}

static int delay_to_samples(char mode, double delay, uint64_t *samples) {
  if (!samples || !isfinite(delay)) return -1;
  if (mode != '+' && mode != '~') return -1;
  if (delay < 0.0) {
    delay = -delay * tempo_step_seconds_get();
  } else if (mode == '+') {
    delay *= tempo_step_seconds_get() * 4.0;
  }
  long double value = (long double)delay * (long double)MAIN_SAMPLE_RATE;
  if (value > (long double)UINT64_MAX) return -1;
  *samples = (uint64_t)value;
  return 0;
}

static int resolve_program_arg(const opcode_event_t *opcode, int n,
    int ctr_id, double *value) {
  if (!opcode || !value || n < 0 || n >= opcode->argc) return -1;
  if (opcode->stream_mask & (1U << n)) {
    int stream_idx = (int)opcode->arg[n];
    if (stream_idx >= 0 && stream_idx < ANDS_VAR_MAX) {
      *value = skode_stream_pull_ctr(ctr_id, stream_idx);
    }
  } else if (opcode->var_mask & (1U << n)) {
    int variable = (int)opcode->arg[n];
    if (variable < 0 || variable >= ANDS_VAR_MAX) return -1;
    *value = sk_container_var_bank(ctr_id)[variable];
  } else {
    *value = opcode->arg[n];
  }
  return isfinite(*value) ? 0 : -1;
}

static int run_program(const event_program_t *program, int voice,
    uint64_t base, uint64_t now, int tag, int execute_due,
    int *final_voice, int pattern, int step) {
  if (!program || !event_voice_valid(voice)) return -1;
  if (program->count > SEQ_PROGRAM_OP_MAX) return -1;
  if (program->container_id >= 0 &&
      !sk_container_valid(program->container_id, program->container_gen)) {
    return -1;
  }

  int ratchet_count = 1;
  for (int i = 0; i < program->count; i++) {
    if (program->op[i].opcode.code == SKODE_OP_RATCHET) {
      double r_val;
      if (resolve_program_arg(&program->op[i].opcode, 0, program->container_id, &r_val) == 0 && r_val > 1.0) {
        ratchet_count = (int)r_val;
        if (ratchet_count > 16) ratchet_count = 16;
      }
    }
  }

  uint64_t step_samples = 5512;
  double samples_per_step = (double)tempo_step_seconds_get() * (double)MAIN_SAMPLE_RATE;
  if (samples_per_step > 0.0) {
    step_samples = (uint64_t)(samples_per_step + 0.5);
  }
  uint64_t sub_samples = step_samples / (uint64_t)ratchet_count;
  if (sub_samples == 0) sub_samples = 1;

  for (int r = 0; r < ratchet_count; r++) {
    uint64_t when = base + (uint64_t)r * sub_samples;
    int current_voice = voice;
    uint8_t current_voice_var = 0;
    int r_exec_due = (r == 0) ? execute_due : 0;
    memset(voice_is_rest, 0, sizeof(voice_is_rest));

    for (int i = 0; i < program->count; i++) {
      const program_op_t *op = &program->op[i];
      if (op->opcode.code == SKODE_OP_DELAY) {
        uint64_t relative;
        double delay;
        if (op->opcode.argc != 1 ||
            resolve_program_arg(&op->opcode, 0, program->container_id, &delay) != 0)
          return -1;
        if (delay_to_samples(op->opcode.mode, delay, &relative) != 0)
          return -1;
        when = relative > UINT64_MAX - when ? UINT64_MAX : when + relative;
        continue;
      }
      if (op->opcode.code == SKODE_OP_VOICE) {
        if (op->opcode.argc != 1) return -1;
        if (op->opcode.var_mask & 1U) {
          int variable = (int)op->opcode.arg[0];
          if (variable < 0 || variable >= ANDS_VAR_MAX) return -1;
          current_voice_var = (uint8_t)(variable + 1);
          continue;
        }
        if (op->opcode.arg[0] < 0.0 ||
            op->opcode.arg[0] >= SK_ENG_CFG_C(synth_active_get()).voice_max ||
            floor(op->opcode.arg[0]) != op->opcode.arg[0]) {
          return -1;
        }
        current_voice = (int)op->opcode.arg[0];
        current_voice_var = 0;
        continue;
      }
      if (op->opcode.code == SKODE_OP_PATTERN_MODULO) {
        if (r == 0) {
          double mod;
          if (resolve_program_arg(&op->opcode, 0, program->container_id, &mod) == 0 && mod > 0.0) {
            seq_modulo_set_locked(pattern >= 0 ? pattern : 0, (int)mod);
          }
        }
        continue;
      }
      if (op->opcode.code == SKODE_OP_RATCHET) {
        continue;
      }
      if (op->opcode.code == SKODE_OP_PATTERN_SET) {
        double new_p;
        if (resolve_program_arg(&op->opcode, 0, program->container_id, &new_p) == 0 && new_p >= 0.0) {
          pattern = (int)new_p;
        }
      }

      event_t event = {
        .voice = current_voice,
        .voice_var = current_voice_var,
        .source_valid = (pattern >= 0 || step >= 0 || tag >= 0),
        .container_id = program->container_id,
        .container_gen = program->container_gen,
        .pattern = pattern,
        .step = step,
        .tag = tag,
        .opcode = op->opcode,
      };
      if (r_exec_due && when <= now) {
        if (skode_execute_event(&event, NULL) != 0) return -1;
      } else if (queue_event(when, &event, tag) != 0) {
        return -1;
      }
    }
    if (r == 0 && final_voice) {
      if (current_voice_var) {
        int variable = current_voice_var - 1;
        double value = sk_container_var_bank(program->container_id)[variable];
        if (!isfinite(value) || value < 0.0 || floor(value) != value) {
          return -1;
        }
        int raw_v = (int)value;
        if (program->container_id >= 0) {
          raw_v = sk_container_xlat_voice(program->container_id, raw_v);
        }
        if (raw_v < 0 || raw_v >= SK_ENG_CFG_C(synth_active_get()).voice_max) return -1;
        *final_voice = raw_v;
      } else {
        *final_voice = current_voice;
      }
    }
  }
  return 0;
}

int skode_queue_program(const event_program_t *program, int voice,
    uint64_t when, int tag) {
  return run_program(program, voice, when, SAMPLE_COUNT_GET(), tag, 0, NULL,
    -1, -1);
}

int skode_execute_program(const event_program_t *program, int voice,
    uint64_t now, int tag) {
  return run_program(program, voice, now, now, tag, 1, NULL, -1, -1);
}

int skode_execute_program_state(const event_program_t *program, int *voice,
    uint64_t now, int tag, int pattern, int step) {
  if (!voice) return -1;
  return run_program(program, *voice, now, now, tag, 1, voice, pattern, step);
}

int skode_queue_program_deferred(const event_program_t *program, int voice,
    uint64_t base, char mode, double delay, int tag, int pattern, int step) {
  uint64_t relative;
  if (delay_to_samples(mode, delay, &relative) != 0) return -1;
  uint64_t when = relative > UINT64_MAX - base ? UINT64_MAX : base + relative;
  return run_program(program, voice, when, SAMPLE_COUNT_GET(), tag, 0, NULL,
    pattern, step);
}
