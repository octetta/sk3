/*
 * skode-compile.c - Layer 3B Skode text compiler (ands parser -> event_program_t)
 */
#include "skode-internal.h"
#include "skode-dict.h"
#include "seq.h"
#include "synth-config.h"
#include "synth-state.h"
#include "synth.h"
#include "control-events.h"
#include "container.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

typedef struct {
  event_program_t *program;
  skode_compile_result_t result;
  int depth;
  uint64_t *macro_active;
  int accepts_empty;
  skode_vocab_t *private_vocab;
  int container_id;
  uint32_t container_gen;
  char offending_name[32];
} skode_compile_t;

int skode_program_push_ex(event_program_t *program, skode_opcode_t code,
    ands_t *parser, const double *arg, int argc, int arg_offset, char mode,
    uint8_t default_mask) {
  if (program->count >= SEQ_PROGRAM_OP_MAX) return -1;
  if (!skode_opcode_is_realtime(code)) return -1;
  program_op_t *op = &program->op[program->count];
  memset(op, 0, sizeof(*op));
  op->opcode.code = code;
  op->opcode.argc = (uint8_t)argc;
  op->opcode.mode = mode;
  for (int i = 0; i < argc; i++) {
    int variable = parser ? ands_arg_var(parser, i + arg_offset) : -1;
    if (variable >= 0) {
      if (variable & ANDS_STREAM_FLAG) {
        op->opcode.stream_mask |= (uint8_t)(1U << i);
        op->opcode.arg[i] = (float)(variable & ~ANDS_STREAM_FLAG);
      } else {
        op->opcode.var_mask |= (uint8_t)(1U << i);
        op->opcode.arg[i] = (float)variable;
      }
    } else {
      op->opcode.arg[i] = skode_double_to_float_note(arg[i]);
      if (!isfinite(op->opcode.arg[i]) &&
          !(isnan(op->opcode.arg[i]) && (default_mask & (1U << i)))) {
        return -1;
      }
    }
  }
  if (code != SKODE_OP_DELAY) op->opcode.mode = (char)default_mask;
  program->count++;
  return 0;
}

int skode_program_push(event_program_t *program, skode_opcode_t code,
    ands_t *parser, const double *arg, int argc, char mode,
    uint8_t default_mask) {
  return skode_program_push_ex(program, code, parser, arg, argc, 0, mode, default_mask);
}

static skode_compile_result_t compile_program_inner(const char *text,
  event_program_t *program, int depth, uint64_t *macro_active,
  skode_vocab_t *vocab, int container_id, uint32_t container_gen,
  char *offending_name_out, size_t offending_name_size);

static int program_append(event_program_t *program,
    const event_program_t *nested) {
  if (!program || !nested ||
      nested->count > SEQ_PROGRAM_OP_MAX - program->count) {
    return -1;
  }
  for (int i = 0; i < nested->count; i++)
    program->op[program->count++] = nested->op[i];
  return 0;
}

static int skode_compile_callback(ands_t *s, int info) {
  skode_compile_t *compile = ands_user(s);
  if (compile->result != SKODE_COMPILE_OK) return 0;

  if (info == GOT_STRING || info == GOT_ARRAY || info == GOT_RETURN_REF) {
    compile->result = SKODE_COMPILE_IMMEDIATE_ONLY;
    const char *name = ands_atom_name(s);
    if (name) snprintf(compile->offending_name, sizeof(compile->offending_name), "%s", name);
    return 0;
  }
  if (info == DEFER) {
    double delay = ands_defer_num(s);
    if (!isfinite(delay) || compile->depth >= SKODE_COMPILE_DEPTH_MAX) {
      compile->result = SKODE_COMPILE_INVALID;
      return 0;
    }
    double delay_arg[] = {delay};
    if (skode_program_push(compile->program, SKODE_OP_DELAY, NULL, delay_arg, 1,
        ands_defer_mode(s), 0) != 0) {
      compile->result = SKODE_COMPILE_TOO_LARGE;
      return 0;
    }
    int delay_var = ands_defer_var(s);
    if (delay_var >= 0) {
      program_op_t *delay_op =
        &compile->program->op[compile->program->count - 1];
      if (delay_var & ANDS_STREAM_FLAG) {
        delay_op->opcode.stream_mask = 1;
        delay_op->opcode.arg[0] = (float)(delay_var & ~ANDS_STREAM_FLAG);
      } else {
        delay_op->opcode.var_mask = 1;
        delay_op->opcode.arg[0] = (float)delay_var;
      }
    }
    event_program_t nested = {0};
    compile->result = compile_program_inner(ands_defer_string(s), &nested,
      compile->depth + 1, compile->macro_active, compile->private_vocab,
      -1, 0, compile->offending_name, sizeof(compile->offending_name));
    if (compile->result != SKODE_COMPILE_OK) return 0;
    if (program_append(compile->program, &nested) != 0)
      compile->result = SKODE_COMPILE_TOO_LARGE;
    return 0;
  }
  if (info != FUNCTION) return 0;

  uint32_t atom = ands_atom_num(s);
  const char *name = ands_atom_name(s);
  int argc = ands_arg_len(s);
  double *arg = ands_arg(s);

  if (name && strcmp(name, "e!") == 0) {
    if (argc != 1 || ands_arg_var(s, 0) >= 0) {
      compile->result = SKODE_COMPILE_IMMEDIATE_ONLY;
      snprintf(compile->offending_name, sizeof(compile->offending_name), "e!");
      return 0;
    }
    if (!isfinite(arg[0]) || floor(arg[0]) != arg[0] || arg[0] < 0 ||
        arg[0] >= SKODE_EXTRA_MAX) {
      compile->result = SKODE_COMPILE_INVALID;
      return 0;
    }
    int index = (int)arg[0];
    char macro[STEP_MAX];
    if (sk_container_evt_copy(compile->container_id, index, macro, sizeof(macro)) != 0 ||
        macro[0] == '\0') {
      compile->result = SKODE_COMPILE_INVALID;
      return 0;
    }
    uint64_t bit = UINT64_C(1) << (index % 64);
    uint64_t *active = &compile->macro_active[index / 64];
    if (*active & bit) {
      compile->result = SKODE_COMPILE_INVALID;
      return 0;
    }
    *active |= bit;
    event_program_t nested = {0};
    compile->result = compile_program_inner(macro, &nested,
      compile->depth + 1, compile->macro_active, compile->private_vocab,
      compile->container_id, compile->container_gen,
      compile->offending_name, sizeof(compile->offending_name));
    *active &= ~bit;
    if (compile->result == SKODE_COMPILE_OK &&
        program_append(compile->program, &nested) != 0) {
      compile->result = SKODE_COMPILE_TOO_LARGE;
    }
    if (compile->result == SKODE_COMPILE_OK && nested.count == 0)
      compile->accepts_empty = 1;
    return 0;
  }

  int dict_compile_result = 0;
  if (skode_compile_word(s, atom, arg, argc, compile->program,
      compile->private_vocab, &dict_compile_result)) {
    compile->result = (skode_compile_result_t)dict_compile_result;
    if (compile->result == SKODE_COMPILE_IMMEDIATE_ONLY) {
      if (name) snprintf(compile->offending_name, sizeof(compile->offending_name), "%s", name);
    }
    return 0;
  }

  compile->result = SKODE_COMPILE_IMMEDIATE_ONLY;
  if (name) snprintf(compile->offending_name, sizeof(compile->offending_name), "%s", name);
  return 0;
}

static int relocate_voice_arg(opcode_event_t *op, int idx, int container_id) {
  if (idx >= op->argc) return 0;
  if ((op->var_mask & (1U << idx)) || (op->stream_mask & (1U << idx))) return 0;
  if (op->arg[idx] < 0.0f) return 0; /* -1 disables link */
  int pv = sk_container_xlat_voice(container_id, (int)op->arg[idx]);
  if (pv < 0) return -1;
  op->arg[idx] = (float)pv;
  return 0;
}

static int relocate_pattern_arg(opcode_event_t *op, int idx, int container_id) {
  if (idx >= op->argc) return 0;
  if ((op->var_mask & (1U << idx)) || (op->stream_mask & (1U << idx))) return 0;
  if (op->arg[idx] < 0.0f) return 0;
  int pp = sk_container_xlat_pattern(container_id, (int)op->arg[idx]);
  if (pp < 0) return -1;
  op->arg[idx] = (float)pp;
  return 0;
}

static int relocate_wave_arg(opcode_event_t *op, int idx, int container_id) {
  if (idx >= op->argc) return 0;
  if ((op->var_mask & (1U << idx)) || (op->stream_mask & (1U << idx))) return 0;
  if (op->arg[idx] < 0.0f) return 0;
  int pw = sk_container_xlat_wave(container_id, (int)op->arg[idx]);
  if (pw < 0) return -1;
  op->arg[idx] = (float)pw;
  return 0;
}

static int relocate_auto_arg(opcode_event_t *op, int idx, int container_id) {
  if (idx >= op->argc) return 0;
  if ((op->var_mask & (1U << idx)) || (op->stream_mask & (1U << idx))) return 0;
  if (op->arg[idx] < 0.0f) return 0;
  int pa = sk_container_xlat_auto(container_id, (int)op->arg[idx], 0);
  if (pa < 0) return -1;
  op->arg[idx] = (float)pa;
  return 0;
}

static int relocate_poly_pool_arg(opcode_event_t *op, int idx, int container_id) {
  if (idx >= op->argc) return 0;
  if ((op->var_mask & (1U << idx)) || (op->stream_mask & (1U << idx))) return 0;
  if (op->arg[idx] < 0.0f) return 0;
  int pp = sk_container_xlat_poly_pool(container_id, (int)op->arg[idx], 0);
  if (pp < 0) return -1;
  op->arg[idx] = (float)pp;
  return 0;
}

static int relocate_program_ops(event_program_t *program, int container_id) {
  if (!program || container_id < 0) return 0;
  for (int i = 0; i < (int)program->count; i++) {
    opcode_event_t *op = &program->op[i].opcode;
    switch (op->code) {
      case SKODE_OP_VOICE:
        if (relocate_voice_arg(op, 0, container_id) != 0) return -1;
        break;
      case SKODE_OP_LINK_MIDI:
      case SKODE_OP_LINK_VELOCITY:
      case SKODE_OP_LINK_SYNC:
        for (int a = 0; a < (int)op->argc; a++) {
          if (relocate_voice_arg(op, a, container_id) != 0) return -1;
        }
        break;
      case SKODE_OP_AMP_MOD:
      case SKODE_OP_FREQ_MOD:
      case SKODE_OP_PHASE_MOD:
      case SKODE_OP_RING_MOD:
      case SKODE_OP_VOICE_COPY:
      case SKODE_OP_VOICE_RESET:
      case SKODE_OP_JUMP_TO_CUE:
        if (op->code != SKODE_OP_JUMP_TO_CUE || op->argc >= 2) {
          if (relocate_voice_arg(op, 0, container_id) != 0) return -1;
        }
        break;
      case SKODE_OP_WAVE:
        if (relocate_wave_arg(op, 0, container_id) != 0) return -1;
        break;
      case SKODE_OP_AUTO_ATTACH:
        if (relocate_auto_arg(op, 1, container_id) != 0) return -1;
        break;
      case SKODE_OP_POLY_NOTE:
      case SKODE_OP_POLY_RELEASE:
      case SKODE_OP_POLY_BEND:
        if (relocate_poly_pool_arg(op, 0, container_id) != 0) return -1;
        break;
      case SKODE_OP_PATTERN_SET:
        if (relocate_pattern_arg(op, 0, container_id) != 0) return -1;
        break;
      case SKODE_OP_PATTERN_STATE:
      case SKODE_OP_PATTERN_MUTE:
      case SKODE_OP_PATTERN_QUEUE:
        if (op->argc >= 2) {
          if (relocate_pattern_arg(op, 0, container_id) != 0) return -1;
        }
        break;
      default:
        break;
    }
  }
  return 0;
}

static skode_compile_result_t compile_program_inner(const char *text,
    event_program_t *program, int depth, uint64_t *macro_active,
    skode_vocab_t *vocab, int container_id, uint32_t container_gen,
    char *offending_name_out, size_t offending_name_size) {
  if (!text || !program || depth > SKODE_COMPILE_DEPTH_MAX)
    return SKODE_COMPILE_INVALID;
  size_t len = strnlen(text, STEP_MAX);
  if (len == 0 || len >= STEP_MAX)
    return SKODE_COMPILE_INVALID;

  char input[STEP_MAX];
  memcpy(input, text, len + 1);
  skode_compile_t compile = {
    .program = program,
    .result = SKODE_COMPILE_OK,
    .depth = depth,
    .macro_active = macro_active,
    .private_vocab = vocab,
    .container_id = container_id,
    .container_gen = container_gen,
  };
  ands_t *parser = ands_new(skode_compile_callback, &compile);
  if (!parser) return SKODE_COMPILE_INVALID;
  ands_set_global(parser, sk_container_var_bank(container_id));
  ands_set_const_scope(parser, container_id);
  ands_set_stream_pull(parser, skode_stream_pull);
  int result = ands_consume(parser, input);
  ands_free(parser);
  if (result != 0) return SKODE_COMPILE_INVALID;
  if (compile.result == SKODE_COMPILE_OK && program->count == 0 &&
      strchr(text, '#') == NULL && !compile.accepts_empty)
    return SKODE_COMPILE_INVALID;
  if (offending_name_out && offending_name_size > 0) {
    offending_name_out[0] = '\0';
    if (compile.offending_name[0]) {
      snprintf(offending_name_out, offending_name_size, "%s", compile.offending_name);
    }
  }
  if (depth == 0) {
    program->container_id = (int16_t)container_id;
    program->container_gen = container_gen;
    if (compile.result == SKODE_COMPILE_OK && container_id >= 0) {
      if (relocate_program_ops(program, container_id) != 0) {
        return SKODE_COMPILE_INVALID;
      }
    }
  }
  return compile.result;
}

skode_compile_result_t skode_compile_program(const char *text,
    event_program_t *program) {
  return skode_compile_program_ctr(text, program, NULL, -1, 0);
}

skode_compile_result_t skode_compile_program_ex(const char *text,
    event_program_t *program, skode_vocab_t *vocab) {
  return skode_compile_program_ctr(text, program, vocab, -1, 0);
}

skode_compile_result_t skode_compile_program_ctr(const char *text,
    event_program_t *program, skode_vocab_t *vocab,
    int container_id, uint32_t container_gen) {
  if (!program) return SKODE_COMPILE_INVALID;
  memset(program, 0, sizeof(*program));
  uint64_t macro_active[(SKODE_EXTRA_MAX + 63) / 64] = {0};
  return compile_program_inner(text, program, 0, macro_active, vocab,
    container_id, container_gen, NULL, 0);
}

/* Like skode_compile_program but, on SKODE_COMPILE_IMMEDIATE_ONLY, writes the
 * offending atom as a printable string into hint_buf (up to hint_size bytes).
 * Returns the same result code as skode_compile_program. */
skode_compile_result_t skode_compile_program_describe(const char *text,
    event_program_t *program, char *hint_buf, size_t hint_size) {
  return skode_compile_program_describe_ctr(text, program, NULL, -1, 0,
    hint_buf, hint_size);
}

skode_compile_result_t skode_compile_program_describe_ctr(const char *text,
    event_program_t *program, skode_vocab_t *vocab,
    int container_id, uint32_t container_gen,
    char *hint_buf, size_t hint_size) {
  if (!program) return SKODE_COMPILE_INVALID;
  memset(program, 0, sizeof(*program));
  if (hint_buf && hint_size > 0) hint_buf[0] = '\0';
  uint64_t macro_active[(SKODE_EXTRA_MAX + 63) / 64] = {0};
  return compile_program_inner(text, program, 0, macro_active, vocab,
    container_id, container_gen, hint_buf, hint_size);
}

int skode_compile_scheduled(skode_t *ctx, const char *text,
    event_program_t *program) {
  skode_compile_result_t result =
    skode_compile_program_ctr(text, program, ctx ? ctx->vocab : NULL,
      ctx ? ctx->container_id : -1, ctx ? ctx->container_gen : 0);
  if (result == SKODE_COMPILE_OK) return 1;
  skode_err(ctx, "# command is not schedulable (%d)\n", result);
  return 0;
}

void skode_repeat_macro(skode_t *ctx, const double *arg, int argc,
    int tempo_relative) {
  int macro_index;
  int count;
  if (!ctx || !arg || argc < 3 ||
      !skode_double_to_int(arg[0], &macro_index) ||
      !skode_extra_valid(macro_index) ||
      !skode_double_to_int(arg[1], &count) ||
      count <= 0 || count > QUEUE_SIZE ||
      !isfinite(arg[2]) || arg[2] < 0.0) {
    return;
  }

  int tag = 0;
  if (argc > 3 && !skode_double_to_int(arg[3], &tag)) return;

  const event_program_t *cached =
    (const event_program_t *)sk_container_evt_program_get(ctx->container_id, macro_index);
  if (cached && cached->count > 0) {
    double seconds = arg[2];
    if (tempo_relative) seconds *= tempo_step_seconds_get() * 4.0f;
    skode_queue_repeated(cached, ctx->voice, count, seconds, tag);
    return;
  }

  char macro[STRING_BUF_LEN];
  if (sk_container_evt_copy(ctx->container_id, macro_index, macro, sizeof(macro)) != 0 ||
      macro[0] == '\0') {
    return;
  }
  event_program_t program;
  if (!skode_compile_scheduled(ctx, macro, &program)) return;

  double seconds = arg[2];
  if (tempo_relative) seconds *= tempo_step_seconds_get() * 4.0f;
  skode_queue_repeated(&program, ctx->voice, count, seconds, tag);
}

int skode_foreign_function(skode_t *ctx, int index,
    const double *arg, int argc) {
  if (!ctx || !ctx->parse) return -1;
  skred_foreign_call_t call = {
    .index = index,
    .argc = argc,
    .arg = arg,
    .string = ands_string(ctx->parse),
    .data = ands_data(ctx->parse),
    .data_len = ands_data_len(ctx->parse),
    .voice = ctx->voice,
    .pattern = ctx->pattern,
    .step = ctx->step,
  };
  return skred_foreign_function_call(&call);
}
