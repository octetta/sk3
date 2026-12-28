/*
 * skode-dict-macros.c — macro safety analysis, RT macro promotion, and user aliases.
 */
#include "skode-dict.h"
#include "skode_dict_gen.h"
#include "synth.h"

#include <ctype.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int skode_program_push(event_program_t *program, skode_opcode_t code,
  ands_t *parser, const double *arg, int argc, char mode,
  uint8_t default_mask);
skode_compile_result_t skode_compile_program_ex(const char *text,
  event_program_t *program, skode_vocab_t *vocab);
void skode_print_clause_usage(skode_t *ctx, const skode_def_word_t *gw);

static void resolve_macro_placeholders(const char *body, char *out,
    size_t out_size) {
  size_t oi = 0;
  for (size_t i = 0; body[i] && oi + 1 < out_size; ) {
    if (body[i] == '$' && body[i + 1] == '$' &&
        isdigit((unsigned char)body[i + 2])) {
      out[oi++] = '0';
      i += 2;
      while (isdigit((unsigned char)body[i])) i++;
    } else {
      out[oi++] = body[i++];
    }
  }
  out[oi] = '\0';
}

word_safety_t compute_macro_safety(skode_vocab_t *vocab, const char *body) {
  skode_compile_result_t result =
    skode_dict_macro_compile_status(vocab, body);
  switch (result) {
    case SKODE_COMPILE_OK:
      return WORD_REAL_TIME_SAFE;
    case SKODE_COMPILE_IMMEDIATE_ONLY:
      return WORD_IMMEDIATE_ONLY;
    case SKODE_COMPILE_INVALID:
    case SKODE_COMPILE_TOO_LARGE:
    default:
      return WORD_MAY_QUEUE;
  }
}

skode_compile_result_t skode_dict_macro_compile_status(
    skode_vocab_t *vocab, const char *body) {
  event_program_t program;
  if (!body || !body[0]) return SKODE_COMPILE_IMMEDIATE_ONLY;
  char resolved[ANDS_MACRO_BODY_LEN];
  resolve_macro_placeholders(body, resolved, sizeof(resolved));
  return skode_compile_program_ex(resolved, &program, vocab);
}

void skode_dict_report_macro_safety(skode_t *ctx, const char *name,
    const char *body) {
  if (!ctx) return;
  word_safety_t safety = compute_macro_safety(ctx->vocab, body);
  const char *label =
    safety == WORD_REAL_TIME_SAFE ? "real-time-safe (compiles cleanly)" :
    safety == WORD_MAY_QUEUE ? "may-queue (unverified: compile was ambiguous)" :
    "immediate-only (contains strings/arrays or other non-schedulable content)";
  ctx->printf(ctx, "# macro [%s] classified %s\n", name, label);
}


/* ===================================================================
 * Macro promotion: turning a verified real-time-safe macro into a
 * pre-compiled dictionary word
 * ===================================================================
 *
 * DESIGN NOTE -- preserving parameter identity:
 *
 * $$N placeholders are resolved by TEXT substitution before
 * skode_compile_program() ever runs (see resolve_macro_placeholders()
 * above); once compiled, an opcode_event_t's arg[] is just plain floats --
 * there's no way to tell "this came from $$0" apart from "the macro author
 * wrote this literal" after the fact. Promotion substitutes each placeholder
 * with an out-of-range variable reference ($128..$135). The normal compiler
 * preserves those references in var_mask; extract_program_params() then
 * moves them into explicit per-operand parameter metadata and clears the
 * temporary variable reference. Valid user variables stop at $127, so no
 * legal source value or variable can collide with this representation.
 */

#define MACRO_PARAM_VAR_BASE (ANDS_VAR_MAX)
#define MACRO_PARAM_NONE UINT8_MAX

/* Same substitution shape as resolve_macro_placeholders() above, but tags
   each placeholder with a reserved out-of-range variable reference.
   Returns 1 on success, 0 if a placeholder index >= SKODE_DICT_MACRO_PARAM_MAX
   was found (promotion must refuse such a macro). *max_param_seen is set
   to the highest placeholder index found, or -1 if none were found. */
static int resolve_macro_placeholders_tagged(const char *body, char *out,
    size_t out_size, int *max_param_seen) {
  size_t oi = 0;
  int max_seen = -1;
  int overflow = 0;
  for (size_t i = 0; body[i] && oi + 1 < out_size; ) {
    int is_param = 0, n = -1, skip = 0;
    if (body[i] == '$' && body[i + 1] == '$' &&
        isdigit((unsigned char)body[i + 2])) {
      size_t j = i + 2;
      n = 0;
      while (isdigit((unsigned char)body[j])) { n = n * 10 + (body[j] - '0'); j++; }
      is_param = 1;
      skip = (int)(j - i);
    }
    if (is_param) {
      if (n >= SKODE_DICT_MACRO_PARAM_MAX) overflow = 1;
      if (n > max_seen) max_seen = n;
      int written = snprintf(out + oi, out_size - oi, "$%d",
        MACRO_PARAM_VAR_BASE + n);
      if (written < 0 || (size_t)written >= out_size - oi) break;
      oi += (size_t)written;
      i += (size_t)skip;
    } else {
      out[oi++] = body[i++];
    }
  }
  out[oi] = '\0';
  if (max_param_seen) *max_param_seen = max_seen;
  return overflow ? 0 : 1;
}

/* Moves reserved variable references into explicit template metadata. */
static void extract_program_params(event_program_t *program,
    uint8_t param[SEQ_PROGRAM_OP_MAX][SEQ_OPCODE_ARG_MAX]) {
  for (int i = 0; i < program->count; i++) {
    opcode_event_t *op = &program->op[i].opcode;
    for (int j = 0; j < op->argc; j++) {
      param[i][j] = MACRO_PARAM_NONE;
      if (op->var_mask & (1U << j)) {
        int variable = (int)op->arg[j];
        if (variable >= MACRO_PARAM_VAR_BASE &&
            variable < MACRO_PARAM_VAR_BASE + SKODE_DICT_MACRO_PARAM_MAX) {
          param[i][j] = (uint8_t)(variable - MACRO_PARAM_VAR_BASE);
          op->var_mask &= (uint8_t)~(1U << j);
          op->arg[j] = 0;
        }
      }
    }
  }
}

/* Returns a copy of `tmpl_op` with every parameter slot replaced by the
   corresponding invocation argument or variable reference. */
static opcode_event_t resolve_template_op(const opcode_event_t *tmpl_op,
    const uint8_t *param, ands_t *parser, const double *arg, int argc) {
  opcode_event_t resolved = *tmpl_op;
  for (int j = 0; j < resolved.argc; j++) {
    int param_index = param[j];
    if (param_index != MACRO_PARAM_NONE && param_index < argc) {
      int variable = parser ? ands_arg_var(parser, param_index) : -1;
      if (variable >= 0) {
        resolved.var_mask |= (uint8_t)(1U << j);
        resolved.arg[j] = (float)variable;
      } else {
        resolved.arg[j] = (float)arg[param_index];
      }
    }
  }
  return resolved;
}

typedef struct skode_macro_template {
  event_program_t program;
  uint8_t param[SEQ_PROGRAM_OP_MAX][SEQ_OPCODE_ARG_MAX];
  char name[ANDS_MACRO_NAME_LEN];  /* owns word.name's storage too */
  skode_word_t word;               /* the registered word; word.data == this */
} skode_macro_template_t;

/* Recovers the enclosing template from a promoted-macro word pointer.
   Only valid when skode_dict_word_is_promoted_macro(word) is true. */
static skode_macro_template_t *template_of(const skode_word_t *word) {
  return (skode_macro_template_t *)((const char *)word -
    offsetof(skode_macro_template_t, word));
}

static int word_exec_promoted_macro(const skode_word_t *self, skode_t *ctx,
    ands_t *s, double *arg, int argc) {
  (void)s;
  const skode_macro_template_t *tmpl = template_of(self);
  if (argc < self->min_args || argc > self->max_args) {
    if (ctx->printf) ctx->printf(ctx,
      "# promoted macro %s: expected %d args, got %d\n",
      self->name, self->min_args, argc);
    return 0;
  }
  event_program_t resolved = tmpl->program;
  for (int i = 0; i < resolved.count; i++)
    resolved.op[i].opcode = resolve_template_op(
      &tmpl->program.op[i].opcode, tmpl->param[i], NULL, arg, argc);
  if (skode_execute_program_state(&resolved, &ctx->voice,
      SAMPLE_COUNT_GET(), -1, ctx->pattern, ctx->step) != 0 && ctx->printf)
    ctx->printf(ctx, "# promoted macro %s failed\n", self->name);
  return 0;
}

static int word_compile_promoted_macro(const skode_word_t *self,
    ands_t *parser, double *arg, int argc, event_program_t *program) {
  const skode_macro_template_t *tmpl = template_of(self);
  if (argc < self->min_args || argc > self->max_args)
    return SKODE_COMPILE_INVALID;
  for (int i = 0; i < tmpl->program.count; i++) {
    if (program->count >= SEQ_PROGRAM_OP_MAX) return SKODE_COMPILE_TOO_LARGE;
    opcode_event_t resolved =
      resolve_template_op(&tmpl->program.op[i].opcode, tmpl->param[i],
        parser, arg, argc);
    program->op[program->count].opcode = resolved;
    program->count++;
  }
  return SKODE_COMPILE_OK;
}

/* Packs an up-to-4-character name into the same 32-bit encoding ATOM4()
   produces for compile-time literals. Multichar-literal byte order is
   implementation-defined; this has been verified empirically (MSB-first,
   matching gcc on this toolchain -- see the startup self-check in
   skode_dict_init()) rather than assumed. Names shorter than 4 characters
   are right-padded with '-', matching how word_table[]'s literals are
   written (e.g. ATOM4('v---')). */
const skode_word_t *skode_dict_find_by_name(skode_vocab_t *vocab, const char *name) {
  return skode_dict_lookup(vocab, skode_dict_pack_atom(name, (int)strlen(name)));
}

int skode_dict_unpromote_macro(skode_vocab_t *vocab, const char *name) {
  if (!vocab || !name || !name[0]) return 0;
  uint32_t atom = skode_dict_pack_atom(name, (int)strlen(name));
  skode_word_t *current = (skode_word_t *)skode_vocab_find(vocab, atom);
  if (!skode_dict_word_is_promoted_macro(current)) return 0;
  if (strcmp(current->name, name) != 0) return 0;
  skode_word_t *removed = current->shadow ?
    skode_dict_revert(vocab, atom) : skode_dict_remove(vocab, atom);
  skode_dict_free_promoted_macro(removed);
  return 1;
}

skode_word_t *skode_dict_promote_macro(skode_vocab_t *vocab,
    const char *name, const char *body) {
  if (!vocab) { printf("v\n"); return NULL; } if (!name) { printf("n\n"); return NULL; } if (!name[0]) { printf("n0\n"); return NULL; } if (!body) { printf("b\n"); return NULL; } if (!body[0]) { printf("b0\n"); return NULL; }

  skode_dict_unpromote_macro(vocab, name);

  char tagged[ANDS_MACRO_BODY_LEN];
  int max_param = -1;
  if (!resolve_macro_placeholders_tagged(body, tagged, sizeof(tagged),
      &max_param)) {
    printf("Failed tags\n");
    return NULL; /* uses more than SKODE_DICT_MACRO_PARAM_MAX parameters */
  }

  event_program_t compiled;
  skode_compile_result_t result =
    skode_compile_program_ex(tagged, &compiled, vocab);
  if (result != SKODE_COMPILE_OK) {
    printf("Failed compile! result=%d\n", result);
    /* Not fully, cleanly compilable -- exactly the condition
       compute_macro_safety() would report as something other than
       WORD_REAL_TIME_SAFE. Refuse rather than partially promote. */
    return NULL;
  }

  skode_macro_template_t *tmpl = malloc(sizeof(*tmpl));
  if (!tmpl) { printf("Failed alloc\n"); return NULL; }
  memset(tmpl, 0, sizeof(*tmpl));
  tmpl->program = compiled;
  memset(tmpl->param, MACRO_PARAM_NONE, sizeof(tmpl->param));
  extract_program_params(&tmpl->program, tmpl->param);
  strncpy(tmpl->name, name, ANDS_MACRO_NAME_LEN - 1);
  tmpl->name[ANDS_MACRO_NAME_LEN - 1] = '\0';

  int param_count = (max_param >= 0) ? (max_param + 1) : 0;
  tmpl->word.atom = skode_dict_pack_atom(tmpl->name, (int)strlen(tmpl->name));
  tmpl->word.name = tmpl->name;
  tmpl->word.execute = word_exec_promoted_macro;
  tmpl->word.compile = word_compile_promoted_macro;
  tmpl->word.opcode_id = SKODE_OP_NONE; /* compile is always via compile_fn */
  tmpl->word.min_args = (uint8_t)param_count;
  tmpl->word.max_args = (uint8_t)param_count;
  tmpl->word.default_mask = 0;
  tmpl->word.safety = WORD_REAL_TIME_SAFE;
  tmpl->word.category = "macro";
  tmpl->word.summary = "promoted macro (auto-compiled)";
  tmpl->word.next = NULL;
  tmpl->word.shadow = NULL;
  tmpl->word.data = tmpl;

  skode_dict_override(vocab, &tmpl->word);
  return &tmpl->word;
}

int skode_dict_word_is_promoted_macro(const skode_word_t *word) {
  return word && word->execute == word_exec_promoted_macro;
}

skode_word_t *skode_dict_free_promoted_macro(skode_word_t *word) {
  if (!skode_dict_word_is_promoted_macro(word)) return word;
  skode_macro_template_t *tmpl = template_of(word);
  free(tmpl);
  return NULL;
}

static uint32_t pack_atom4(const char *s) {
  uint8_t b[4] = {'-', '-', '-', '-'};
  for (int i = 0; i < 4 && s[i] != '\0'; i++) {
    b[i] = (uint8_t)s[i];
  }
  return ((uint32_t)b[0] << 24) | ((uint32_t)b[1] << 16) |
         ((uint32_t)b[2] << 8) | (uint32_t)b[3];
}

static int user_alias_exec_def(const skode_word_t *self, skode_t *ctx,
                               ands_t *s, double *arg, int argc) {
  const skode_def_word_t *gw = (const skode_def_word_t *)self->data;
  if (!gw) return -1;
  unsigned var_mask = 0;
  if (s) {
    for (int i = 0; i < argc && i < SEQ_OPCODE_ARG_MAX; i++) {
      if (ands_arg_var(s, i) >= 0) var_mask |= (1U << i);
    }
  }
  const skode_clause_t *c = skode_clause_match_ex(gw, argc, arg, var_mask);
  if (!c) {
    char reason[128];
    skode_clause_explain_mismatch(gw, argc, arg, reason, sizeof(reason));
    if (ctx && ctx->printf) {
      skode_err(ctx, "# SKODE_NO_MATCHING_CLAUSE %s (argc=%d: %s)\n", self->name, argc, reason);
      skode_print_clause_usage(ctx, gw);
    }
    return -1;
  }
  if (c->imm_handler) {
    return c->imm_handler(ctx, s, arg, argc);
  }
  if (c->rt_handler) {
    float fargs[SKODE_CLAUSE_MAX_ARGS];
    for (int i = 0; i < argc && i < SKODE_CLAUSE_MAX_ARGS; i++) {
      fargs[i] = skode_double_to_float_note(arg[i]);
    }
    return c->rt_handler(ctx ? ctx->eng : NULL, ctx ? ctx->voice : 0, fargs, argc);
  }
  if (c->opcode_id != 0) {
    opcode_event_t op;
    memset(&op, 0, sizeof(op));
    op.code = c->opcode_id;
    op.argc = (uint8_t)argc;
    for (int i = 0; i < argc && i < SEQ_OPCODE_ARG_MAX; i++) {
      op.arg[i] = ands_is_tie(arg[i]) ? skode_double_to_float_note(arg[i]) : (float)arg[i];
    }
    return skode_execute_voice_opcode_ctx(ctx ? ctx->eng : NULL, &op, ctx ? ctx->voice : 0);
  }
  return -1;
}

static int user_alias_compile_def(const skode_word_t *self, ands_t *parser,
                                  double *arg, int argc, event_program_t *program) {
  const skode_def_word_t *gw = (const skode_def_word_t *)self->data;
  if (!gw) return SKODE_COMPILE_INVALID;
  unsigned var_mask = 0;
  if (parser) {
    for (int i = 0; i < argc && i < SEQ_OPCODE_ARG_MAX; i++) {
      if (ands_arg_var(parser, i) >= 0) var_mask |= (1U << i);
    }
  }
  const skode_clause_t *c = skode_clause_match_ex(gw, argc, arg, var_mask);
  if (!c) return SKODE_COMPILE_INVALID;
  if (!c->rt_handler || c->opcode_id == 0) return SKODE_COMPILE_IMMEDIATE_ONLY;
  uint8_t dmask = 0;
  for (int i = 0; i < argc && i < SEQ_OPCODE_ARG_MAX; i++) {
    if (ands_is_tie(arg[i])) dmask |= (uint8_t)(1U << i);
  }
  int rc = skode_program_push_ex(program, (skode_opcode_t)c->opcode_id, parser,
                                 arg, argc, 0, 0, dmask);
  return (rc == 0) ? SKODE_COMPILE_OK : SKODE_COMPILE_TOO_LARGE;
}

int skode_dict_define_alias(skode_vocab_t *vocab, const char *new_name,
                            const char *target_name) {
  if (!new_name || !new_name[0] || !target_name || !target_name[0]) return -1;
  skode_vocab_t *dest = vocab ? vocab : skode_dict_global_vocab();
  const skode_def_word_t *gw = skode_dict_find(target_name);
  const skode_word_t *tw = NULL;
  if (!gw) {
    tw = skode_dict_find_by_name(dest, target_name);
    if (!tw && dest != skode_dict_global_vocab()) {
      tw = skode_dict_find_by_name(skode_dict_global_vocab(), target_name);
    }
    if (!tw) return -1;
  }
  skode_word_t *nw = (skode_word_t *)calloc(1, sizeof(*nw));
  if (!nw) return -1;
  size_t nlen = strlen(new_name);
  char *name_copy = (char *)malloc(nlen + 1);
  if (!name_copy) { free(nw); return -1; }
  memcpy(name_copy, new_name, nlen + 1);
  nw->atom = pack_atom4(new_name);
  nw->name = name_copy;
  nw->category = "user_alias";
  if (gw) {
    nw->data = (void *)gw;
    nw->execute = user_alias_exec_def;
    nw->compile = user_alias_compile_def;
    nw->safety = WORD_REAL_TIME_SAFE;
  } else {
    nw->execute = tw->execute;
    nw->compile = tw->compile;
    nw->opcode_id = tw->opcode_id;
    nw->min_args = tw->min_args;
    nw->max_args = tw->max_args;
    nw->default_mask = tw->default_mask;
    nw->safety = tw->safety;
    nw->data = tw->data;
  }
  if (skode_dict_register(dest, nw) != 0) {
    free(name_copy);
    free(nw);
    return -1;
  }
  return 0;
}
