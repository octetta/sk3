#ifndef SKRED_SKODE_H
#define SKRED_SKODE_H

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

#include <dirent.h>
#include <sys/types.h>
#include "sk_error.h"

#define VOICE_STACK_LEN (8)

typedef struct {
  float s[VOICE_STACK_LEN];
  int ptr;
} voice_stack_t;

#include "ands.h"
#include "seq.h"

enum {
  SKODE_OP_NONE = 0,
  SKODE_OP_DELAY,
  SKODE_OP_VOICE,
  SKODE_OP_AMP,
  SKODE_OP_FREQ,
  SKODE_OP_MIDI_NOTE,
  SKODE_OP_PAN,
  SKODE_OP_VELOCITY,
  SKODE_OP_ENVELOPE_VELOCITY,
  SKODE_OP_AMP_MOD,
  SKODE_OP_WAVE_DIRECTION,
  SKODE_OP_WAVE_LOOP,
  SKODE_OP_PHASE_DISTORTION,
  SKODE_OP_PHASE_MOD,
  SKODE_OP_FILTER_ENVELOPE,
  SKODE_OP_FILTER_ENVELOPE_DEPTH,
  SKODE_OP_FREQ_MOD,
  SKODE_OP_FREQ_MOD_MODE,
  SKODE_OP_GLISSANDO,
  SKODE_OP_LINK_MIDI,
  SKODE_OP_SAMPLE_HOLD,
  SKODE_OP_LINK_VELOCITY,
  SKODE_OP_TRIGGER_DELAY,
  SKODE_OP_FILTER_MODE,
  SKODE_OP_FILTER_FREQ,
  SKODE_OP_ENVELOPE_MODE,
  SKODE_OP_MUTE,
  SKODE_OP_MIDI_DETUNE,
  SKODE_OP_PAN_MOD,
  SKODE_OP_QUANTIZE,
  SKODE_OP_FILTER_RESONANCE,
  SKODE_OP_RECORD_TRACK,
  SKODE_OP_SMOOTHER,
  SKODE_OP_VOICE_RESET,
  SKODE_OP_ENVELOPE,
  SKODE_OP_TRIGGER,
  SKODE_OP_LINK_SYNC,
  SKODE_OP_WAVE,
  SKODE_OP_VOICE_COPY,
  SKODE_OP_WAVE_DEFAULT,
  SKODE_OP_VARIABLE_SET,
  SKODE_OP_RING_MOD,
  SKODE_OP_WAVE_LOOP_COUNT,
  SKODE_OP_CONTROL_EVENT,
  SKODE_OP_DELAY_PARAMS,
  SKODE_OP_WAVE_RANGE_SET,
  SKODE_OP_WAVE_LOOP_SET,
  SKODE_OP_POLY_NOTE,
  SKODE_OP_POLY_RELEASE,
  SKODE_OP_POLY_BEND,
  SKODE_OP_PHASE_ENVELOPE,
  SKODE_OP_PHASE_ENVELOPE_DEPTH,
  SKODE_OP_FREQ_FEEDBACK,
  SKODE_OP_FREQ_BEND,
  SKODE_OP_FREQ_BEND_PARAM,
  SKODE_OP_AMP_BEND,
  SKODE_OP_AMP_BEND_PARAM,
  SKODE_OP_PATTERN_MODULO,
  SKODE_OP_PATTERN_STATE,
  SKODE_OP_PATTERN_LOOP,
  SKODE_OP_PATTERN_SET,
  SKODE_OP_PATTERN_MUTE,
  SKODE_OP_PATTERN_QUEUE,
  SKODE_OP_PATTERN_GOTO,
  SKODE_OP_PATTERN_STATE_ALL,
  SKODE_OP_PATTERN_REWIND,
  SKODE_OP_STREAM_COPY,
  SKODE_OP_STREAM_MODE,
  SKODE_OP_STREAM_POS,
  SKODE_OP_RATCHET,
  SKODE_OP_DELAY_DAMPING,
  SKODE_OP_DELAY_FREEZE,
  SKODE_OP_DELAY_PINGPONG,
  SKODE_OP_DELAY_TIME,
  SKODE_OP_DELAY_SYNC,
  SKODE_OP_DELAY_GRIT,
  SKODE_OP_TEMPO,
  SKODE_OP_INST_NOTE,
  SKODE_OP_VOICE_CUE_SET,
  SKODE_OP_JUMP_TO_CUE,
  SKODE_OP_AUTO_ATTACH,
  SKODE_OP_AUTO_DETACH,
  SKODE_OP_AUTO_START,
  SKODE_OP_AUTO_STOP,
  SKODE_OP_AUTO_PAUSE,
  SKODE_OP_AUTO_RESUME,
  SKODE_OP_AUTO_PARAM,
};

typedef uint16_t skode_opcode_t;
typedef uint16_t skode_realtime_opcode_t;

#define SKODE_OPCODE_REALTIME_MAX 65535

static inline int skode_opcode_is_realtime(skode_opcode_t code) {
  return (uint32_t)code <= SKODE_OPCODE_REALTIME_MAX;
}

typedef enum {
  SKODE_COMPILE_OK = 0,
  SKODE_COMPILE_IMMEDIATE_ONLY,
  SKODE_COMPILE_INVALID,
  SKODE_COMPILE_TOO_LARGE,
} skode_compile_result_t;

#define SKODE_LOG_MAX (16384)
#define SKODE_LOG_LINES (128)
#define SKODE_LOG_LINE_MAX (1024)
#define SKODE_EXTRA_MAX (128)
#define SKODE_COMPILE_DEPTH_MAX (16)
#define SKODE_STRING_SLOT_MAX (16)
#define SKODE_STRING_SLOT_LEN (256)

#define SPECTRO_LOG_LINE_BUDGET SKODE_LOG_LINE_MAX - 32


#ifndef SKODE_STREAM_T_DEFINED
#define SKODE_STREAM_T_DEFINED
typedef struct skode_stream_s {
  double *data;
  int cap;
  int len;       /* >0 for array table, -1 for virtual generator */
  int pos;
  int dir;
  int mode;
  double min;    /* for virtual generator */
  double max;    /* for virtual generator */
  double step;   /* for virtual generator */
  double val;    /* current generator value */
} skode_stream_t;
#endif

extern skode_stream_t global_stream[128];

typedef enum {
  SK_OUT_RESULT = 0, /* Explicit user-requested output (queries, help, print) */
  SK_OUT_INFO   = 1, /* Operational / lifecycle status (loads, saves, devices) */
  SK_OUT_WARN   = 2, /* Non-fatal warnings */
  SK_OUT_ERROR  = 3, /* Parse / compile / runtime errors */
  SK_OUT_DEBUG  = 4  /* Trace, verbose, internal diagnostics */
} sk_out_class_t;

struct skred_engine_s;
struct sk_seq_state_s;

typedef struct skode_s {
  struct skred_engine_s *eng;
  struct sk_seq_state_s *seq;
  int voice;
  voice_stack_t stack;
  uint64_t defer_sample_time;
  double defer_last;
  int pattern;
  int step;
  int trace;
  int verbose;
  ands_t *parse;
  struct skode_vocab *vocab;
  int container_id;
  uint32_t container_gen;
  int quit;
  int (*puts)(struct skode_s *w, const char *s);
  int (*printf)(struct skode_s *w, const char *fmt, ...);
  void *output_user;
  int log_enable;
  char log[SKODE_LOG_MAX + 1024];
  int log_max;
  int log_len;
  char log_ring[SKODE_LOG_LINES][SKODE_LOG_LINE_MAX];
  uint8_t log_ring_class[SKODE_LOG_LINES];
  int log_head;
  int log_count;
  int log_dropped;
  int log_poll_tail;
  int log_poll_count;
  char log_pending[SKODE_LOG_LINE_MAX];
  int log_pending_len;
  uint8_t log_pending_class;
  char string_slot[SKODE_STRING_SLOT_MAX][SKODE_STRING_SLOT_LEN];
  unsigned char *upload_buffer;
  int upload_len;
  int upload_cap;
  int flag;
  struct ks_ctx *ks;
  void *ks_result;
  float ks_last_eval_ms;
  char *ks_last_source;
  //
  int udp;
  int which;
  uint32_t ip;
  uint16_t port;
  int last_error;
  char last_error_msg[128];
} skode_t;

int skode_set_error(skode_t *ctx, int err, const char *fmt, ...);
int skode_last_error(const skode_t *ctx);
const char *skode_last_error_msg(const skode_t *ctx);
void skode_clear_error(skode_t *ctx);

int skode_consume(char *line, skode_t *w);
int skode_set_string(skode_t *ctx, const char *str);
const char *skode_get_string(const skode_t *ctx);
int skode_execute_event(const event_t *event, skode_t *ctx);
int skode_program_push_ex(event_program_t *program, skode_opcode_t code,
    struct ands_s *parser, const double *arg, int argc, int arg_offset, char mode,
    uint8_t default_mask);
int skode_execute_voice_opcode(const opcode_event_t *opcode, int voice);
int skode_execute_voice_opcode_ctx(struct skred_engine_s *eng, const opcode_event_t *opcode, int voice);
int skode_voice_valid(int voice);
int skode_emit_control_event_opcode(const opcode_event_t *opcode, int voice,
  int pattern, int step, int tag);
int skode_opcode_supported(skode_opcode_t opcode);
const char *skode_opcode_name(uint16_t opcode);
const char *skode_discrete_opcode_name(uint16_t opcode);
int skode_execute_program(const event_program_t *program, int voice,
  uint64_t now, int tag);
int skode_execute_program_state(const event_program_t *program, int *voice,
  uint64_t now, int tag, int pattern, int step);
skode_compile_result_t skode_compile_program(const char *text,
  event_program_t *program);
struct skode_vocab;
skode_compile_result_t skode_compile_program_ex(const char *text,
  event_program_t *program, struct skode_vocab *vocab);
skode_compile_result_t skode_compile_program_ctr(const char *text,
  event_program_t *program, struct skode_vocab *vocab,
  int container_id, uint32_t container_gen);
skode_compile_result_t skode_compile_program_describe(const char *text,
  event_program_t *program, char *hint_buf, size_t hint_size);
skode_compile_result_t skode_compile_program_describe_ctr(const char *text,
  event_program_t *program, struct skode_vocab *vocab,
  int container_id, uint32_t container_gen,
  char *hint_buf, size_t hint_size);
int skode_extra_copy(int index, char *dst, size_t dst_size);
void skode_extra_program_set(int index, const event_program_t *prog);
const event_program_t *skode_extra_program_get(int index);
int skode_queue_program(const event_program_t *program, int voice,
  uint64_t when, int tag);
int skode_queue_program_deferred(const event_program_t *program, int voice,
  uint64_t base, char mode, double delay, int tag, int pattern, int step);
int skode_midi_note(int voice, float note, float cents);
int skode_midi_note_ctx(struct skred_engine_s *eng, int voice, float note, float cents);
int skode_inst_note(int voice, float note, float velocity, float cents);
int skode_inst_note_ctx(struct skred_engine_s *eng, int voice, float note, float velocity, float cents);
int skode_linked_freq(int voice, float hz);
int skode_linked_freq_ctx(struct skred_engine_s *eng, int voice, float hz);
int skode_linked_velocity(int voice, float velocity, uint64_t sample);
int skode_linked_velocity_ctx(struct skred_engine_s *eng, int voice, float velocity, uint64_t sample);
void skode_envelope_velocity(int voice, float x, uint64_t now);
void skode_envelope_velocity_ctx(struct skred_engine_s *eng, int voice, float x, uint64_t now);
extern double global_var[ANDS_VAR_MAX];
void skode_stream_gen(void *ctx, int n, double min, double max, double step);
double skode_stream_pull(void *ctx, int n);
double skode_stream_pull_ctr(int ctr_id, int n);
void skode_stream_copy_ctr(int ctr_id, int dst, int src);
void skode_stream_mode_ctr(int ctr_id, int n, int mode);
void skode_stream_pos_ctr(int ctr_id, int n, int pos);
void skode_stream_gen_ctr(int ctr_id, int n, double min, double max, double step);
void show_threads(skode_t *w);
void system_show(skode_t *w);
int audio_show(skode_t *w);
int skode_load(skode_t *w, int voice, int n, int verbose);
int skode_load_name(skode_t *w, const char *name, int verbose);
int skode_is_text(const void *data, size_t size, char *diag, size_t diag_size);
int wavetable_show(skode_t *w, int n);
int wavetable_summary_show(skode_t *w, int n);
char *skode_err_str(int n);

int skode_puts(skode_t *, const char *s);
int skode_printf(skode_t *, const char *fmt, ...);
void skode_log_message(skode_t *ctx, const char *message);
void skode_log_message_cls(skode_t *ctx, sk_out_class_t cls, const char *message);
int skode_emit(skode_t *ctx, sk_out_class_t cls, const char *fmt, ...);
int skode_emit_puts(skode_t *ctx, sk_out_class_t cls, const char *s);
int skode_log_poll(skode_t *ctx, int *cls_out, char *buf, int buf_cap);
void skode_log_clear(skode_t *ctx);

#define skode_info(ctx, ...)  skode_emit((ctx), SK_OUT_INFO,  __VA_ARGS__)
#define skode_warn(ctx, ...)  skode_emit((ctx), SK_OUT_WARN,  __VA_ARGS__)
#define skode_err(ctx, ...)   skode_emit((ctx), SK_OUT_ERROR, __VA_ARGS__)
#define skode_debug(ctx, ...) skode_emit((ctx), SK_OUT_DEBUG, __VA_ARGS__)

int null_puts(const char *s);
int null_printf(const char *fmt, ...);

#define SKODE_EMPTY() { \
  .voice = 0, \
  .pattern = 0, \
  .step = -1, \
  .trace = 0, \
  .verbose = 0, \
  .parse = NULL, \
  .vocab = NULL, \
  .container_id = -1, \
  .container_gen = 0, \
  .quit = 0, \
  .puts = skode_puts, \
  .printf = skode_printf, \
  .output_user = NULL, \
  .log_enable = 0, \
  .log_len = 0, \
  .log_max = SKODE_LOG_MAX, \
  .ks = NULL, \
  .ks_result = NULL, \
  .last_error = SK_OK, \
  .last_error_msg = {0}, \
}

int skode_double_to_int(double value, int *out);
void sk_sleep(int milliseconds);

typedef int (*skode_suggest_cb)(const char *name, const char *summary,
                                int is_alias, void *user);
int skode_command_enumerate(const char *prefix, skode_suggest_cb cb, void *user);
int skode_command_summary(const char *name, char *summary_out, size_t summary_cap);
int skode_const_enumerate(int scope,
                          int (*cb)(const char *name, double value, void *user),
                          void *user);

void skode_init(skode_t *w);
void skode_free(skode_t *w);

#endif /* SKRED_SKODE_H */
