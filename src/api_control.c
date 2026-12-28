#include "api.h"
#include "container.h"
#include "synth-state.h"
#include "sk_thread.h"

#ifdef __EMSCRIPTEN__
#include <emscripten/html5.h>
#endif

#include <ctype.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32) || defined(_WIN64)
#include <windows.h>
#include "portable_win.h"
#else
#include <fcntl.h>
#include <pthread.h>
#include <sys/select.h>
#include <unistd.h>
#endif

#include "synth.h"
#include "synth-internal.h"
#include "skode.h"
#include "portable_atomic.h"
#include "midi.h"
#include "seq.h"
#include "seq-internal.h"

#define SKRED_CONTROL_EVENT_CAPACITY 1024
#define SKRED_CONTROL_VOICE_CAPACITY VOICE_MAX_HARD_LIMIT
#define SKRED_CONTROL_RESPONSE_CAPACITY 256

typedef struct {
  skred_control_event_t event;
  atomic_int_t ready;
} skred_control_event_slot_t;

static skred_control_event_slot_t control_events[SKRED_CONTROL_EVENT_CAPACITY];
static atomic_uint64_t control_write_idx;
static atomic_uint64_t control_read_idx;
static atomic_uint64_t control_sequence;
static atomic_uint64_t control_dropped;
static int control_voice_pattern[SKRED_CONTROL_VOICE_CAPACITY];
static int control_voice_step[SKRED_CONTROL_VOICE_CAPACITY];
static int control_voice_tag[SKRED_CONTROL_VOICE_CAPACITY];
static uint32_t control_voice_opcode[SKRED_CONTROL_VOICE_CAPACITY];
static atomic_int_t control_voice_playing[SKRED_CONTROL_VOICE_CAPACITY];
static atomic_int_t control_notify_ready;
static atomic_int_t control_notify_signaled;
#if defined(_WIN32) || defined(_WIN64)
static HANDLE control_notify_event;
#elif !defined(__EMSCRIPTEN__)
static int control_notify_pipe[2] = {-1, -1};
#endif

typedef struct {
  int used;
  uint32_t type;
  int key;
  int container_id;
  uint32_t container_gen;
  char command[SKRED_CONTROL_RESPONSE_COMMAND_MAX];
} skred_control_response_binding_t;

static skred_control_response_binding_t control_response[
  SKRED_CONTROL_RESPONSE_CAPACITY];
static atomic_int_t control_response_enabled;
static atomic_int_t control_dispatch_stop_requested;
static atomic_int_t control_dispatch_running;
#if defined(__EMSCRIPTEN__)
static int control_dispatch_timer;
#else
static pthread_t control_dispatch_thread;
#endif
#if defined(_WIN32) || defined(_WIN64)
static DWORD control_dispatch_thread_id;
#endif
#if !defined(__EMSCRIPTEN__)
static int control_dispatch_thread_started;
#endif
static int control_dispatch_mutex_ready;
static simple_mutex_t control_dispatch_state_mutex;
static simple_mutex_t control_response_mutex;
static simple_mutex_t control_dispatch_exec_mutex;
static char control_response_status[4096];
static skode_t control_dispatch_ctx;
static atomic_uint64_t control_dispatch_wakes;
static atomic_uint64_t control_dispatch_pumps;
static atomic_uint64_t control_dispatch_events;
static atomic_uint64_t control_dispatch_commands;
static atomic_uint64_t control_dispatch_ns_total;
static atomic_uint64_t control_dispatch_ns_last;
static atomic_uint64_t control_dispatch_ns_worst;

typedef struct {
  skred_foreign_function_t fn;
  void *user;
} skred_foreign_binding_t;

static skred_foreign_binding_t foreign_function[SKRED_FOREIGN_FUNCTION_MAX];

static int skred_control_event_key(const skred_control_event_t *event) {
  if (!event) return -1;
  switch (event->type) {
    case SKRED_CONTROL_EVENT_USER: return event->id;
    case SKRED_CONTROL_EVENT_PATTERN_START:
    case SKRED_CONTROL_EVENT_PATTERN_END:
    case SKRED_CONTROL_EVENT_PATTERN_WAIT:
    case SKRED_CONTROL_EVENT_PATTERN_STEP:
    case SKRED_CONTROL_EVENT_PATTERN_CHANGE:
    case SKRED_CONTROL_EVENT_PATTERN_QUEUE:
    case SKRED_CONTROL_EVENT_MUTE_CHANGE:
    case SKRED_CONTROL_EVENT_ERROR:
    case SKRED_CONTROL_EVENT_PATTERN_DOWNBEAT_SWITCH:
    case SKRED_CONTROL_EVENT_SCENE_CHANGE:
    case SKRED_CONTROL_EVENT_SCENE_CUE: return event->pattern;
    case SKRED_CONTROL_EVENT_VOICE_TRIGGER:
    case SKRED_CONTROL_EVENT_VOICE_RELEASE:
    case SKRED_CONTROL_EVENT_VOICE_FINISHED:
    case SKRED_CONTROL_EVENT_CUE: return event->voice;
    case SKRED_CONTROL_EVENT_MIDI:
    case SKRED_CONTROL_EVENT_RACK_CHANGE:
    case SKRED_CONTROL_EVENT_RACK_SCENE_CHANGE:
    case SKRED_CONTROL_EVENT_RACK_SCENE_CUE:
    case SKRED_CONTROL_EVENT_SONG_CHANGE:
    case SKRED_CONTROL_EVENT_SONG_CUE: return event->id;
    default: return -1;
  }
}

static int control_dispatch_printf(skode_t *ctx, const char *fmt, ...) {
  (void)ctx;
  if (!fmt) return 0;
  va_list ap;
  va_start(ap, fmt);
  vprintf(fmt, ap);
  va_end(ap);
  fflush(stdout);
  return 0;
}

static int control_dispatch_puts(skode_t *ctx, const char *s) {
  (void)ctx;
  if (!s) return 0;
  printf("%s\n", s);
  fflush(stdout);
  return 0;
}

static void skred_control_dispatch_init(void) {
  if (control_dispatch_mutex_ready) return;
  skode_init(&control_dispatch_ctx);
  control_dispatch_ctx.printf = control_dispatch_printf;
  control_dispatch_ctx.puts = control_dispatch_puts;
  control_dispatch_ctx.log_enable = 1;
  simple_mutex_init(&control_dispatch_state_mutex);
  simple_mutex_init(&control_response_mutex);
  simple_mutex_init(&control_dispatch_exec_mutex);
  control_dispatch_mutex_ready = 1;
}

#if !defined(__EMSCRIPTEN__)
static int skred_control_dispatch_is_current_thread(void) {
#if defined(_WIN32) || defined(_WIN64)
  DWORD current = GetCurrentThreadId();
  return control_dispatch_thread_id != 0 &&
    current == control_dispatch_thread_id;
#else
  if (!control_dispatch_thread_started) return 0;
  return pthread_equal(pthread_self(), control_dispatch_thread);
#endif
}
#endif

void skred_control_dispatch_metrics_reset(void) {
  atomic_store_uint64(&control_dispatch_wakes, 0);
  atomic_store_uint64(&control_dispatch_pumps, 0);
  atomic_store_uint64(&control_dispatch_events, 0);
  atomic_store_uint64(&control_dispatch_commands, 0);
  atomic_store_uint64(&control_dispatch_ns_total, 0);
  atomic_store_uint64(&control_dispatch_ns_last, 0);
  atomic_store_uint64(&control_dispatch_ns_worst, 0);
}

int skred_control_midi_command_ctr(const char *command, int ctr_id,
    uint32_t ctr_gen) {
  char copy[SKRED_MIDI_BINDING_COMMAND_MAX];
  if (!command || !command[0] ||
      strlen(command) >= sizeof(copy)) return -1;
  skred_control_dispatch_init();
  snprintf(copy, sizeof(copy), "%s", command);
  int prev_ctr = control_dispatch_ctx.container_id;
  uint32_t prev_gen = control_dispatch_ctx.container_gen;
  struct skode_vocab *prev_vocab = control_dispatch_ctx.vocab;
  if (ctr_id >= 0) {
    if (!sk_container_valid(ctr_id, ctr_gen)) return -1;
    const sk_container_t *c = sk_container_get(ctr_id);
    control_dispatch_ctx.container_id = ctr_id;
    control_dispatch_ctx.container_gen = ctr_gen;
    control_dispatch_ctx.vocab = c ? c->vocab : NULL;
  } else {
    control_dispatch_ctx.container_id = -1;
    control_dispatch_ctx.container_gen = 0;
    control_dispatch_ctx.vocab = NULL;
  }
  int rc = skode_consume(copy, &control_dispatch_ctx);
  control_dispatch_ctx.container_id = prev_ctr;
  control_dispatch_ctx.container_gen = prev_gen;
  control_dispatch_ctx.vocab = prev_vocab;
  return rc;
}

int skred_control_midi_command(const char *command) {
  return skred_control_midi_command_ctr(command, -1, 0);
}

static int skred_control_event_notify_init(void) {
  if (atomic_load_int(&control_notify_ready)) return 0;
#if defined(_WIN32) || defined(_WIN64)
  HANDLE event = CreateEventA(NULL, TRUE, FALSE, NULL);
  if (!event) return -1;
  control_notify_event = event;
#elif !defined(__EMSCRIPTEN__)
  int p[2];
  if (pipe(p) != 0) return -1;
  for (int i = 0; i < 2; i++) {
    int flags = fcntl(p[i], F_GETFL, 0);
    if (flags >= 0) (void)fcntl(p[i], F_SETFL, flags | O_NONBLOCK);
  }
  control_notify_pipe[0] = p[0];
  control_notify_pipe[1] = p[1];
#endif
  atomic_store_int(&control_notify_signaled, 0);
  atomic_store_int(&control_notify_ready, 1);
  return 0;
}

static void skred_control_event_notify_signal(void) {
  if (!atomic_load_int(&control_notify_ready)) return;
  int expected = 0;
  if (!atomic_compare_exchange_int(&control_notify_signaled, &expected, 1))
    return;
#if defined(_WIN32) || defined(_WIN64)
  if (control_notify_event) (void)SetEvent(control_notify_event);
#elif !defined(__EMSCRIPTEN__)
  if (control_notify_pipe[1] >= 0) {
    unsigned char byte = 1;
    ssize_t written = write(control_notify_pipe[1], &byte, 1);
    (void)written;
  }
#endif
}

static void skred_control_event_notify_clear(void) {
  if (!atomic_load_int(&control_notify_ready)) return;
#if defined(_WIN32) || defined(_WIN64)
  if (control_notify_event) (void)ResetEvent(control_notify_event);
#elif !defined(__EMSCRIPTEN__)
  if (control_notify_pipe[0] >= 0) {
    unsigned char buffer[64];
    while (read(control_notify_pipe[0], buffer, sizeof(buffer)) > 0) {}
  }
#endif
  atomic_store_int(&control_notify_signaled, 0);
}

static void skred_control_event_notify_refresh(void) {
  uint64_t read = atomic_load_uint64(&control_read_idx);
  uint64_t write = atomic_load_uint64(&control_write_idx);
  if (read < write) {
    skred_control_event_notify_signal();
    return;
  }
  skred_control_event_notify_clear();
  read = atomic_load_uint64(&control_read_idx);
  write = atomic_load_uint64(&control_write_idx);
  if (read < write) skred_control_event_notify_signal();
}

extern const skred_event_sink_t g_api_dsp_event_sink;

void skred_control_event_reset(void) {
  synth_dsp_global_event_sink_set(&g_api_dsp_event_sink);
  seq_event_sink_set(&g_api_dsp_event_sink);
  seq_stream_pull_hook_set(skode_stream_pull_ctr);
  seq_global_var_ptr_set(global_var);
  atomic_store_uint64(&control_write_idx, 0);
  atomic_store_uint64(&control_read_idx, 0);
  atomic_store_uint64(&control_sequence, 0);
  atomic_store_uint64(&control_dropped, 0);
  skred_control_event_notify_clear();
  for (int i = 0; i < SKRED_CONTROL_EVENT_CAPACITY; i++)
    atomic_store_int(&control_events[i].ready, 0);
  for (int i = 0; i < SKRED_CONTROL_VOICE_CAPACITY; i++) {
    control_voice_pattern[i] = -1;
    control_voice_step[i] = -1;
    control_voice_tag[i] = -1;
    control_voice_opcode[i] = 0;
    atomic_store_int(&control_voice_playing[i], 0);
  }
}

uint64_t skred_control_event_dropped(void) {
  return atomic_load_uint64(&control_dropped);
}

static void skred_control_event_publish(uint32_t type, uint64_t sample,
    int voice, int pattern, int step, int tag, uint32_t opcode, int id,
    int value_count, const double *value) {
  if (value_count < 0) value_count = 0;
  if (value_count > 3) value_count = 3;
  while (1) {
    uint64_t write = atomic_load_uint64(&control_write_idx);
    uint64_t read = atomic_load_uint64(&control_read_idx);
    if (write - read >= SKRED_CONTROL_EVENT_CAPACITY) {
      atomic_fetch_add_uint64(&control_dropped, 1);
      return;
    }
    uint64_t next = write + 1;
    uint64_t expected = write;
    if (atomic_compare_exchange_uint64(&control_write_idx, &expected, next)) {
      skred_control_event_slot_t *slot =
        &control_events[write % SKRED_CONTROL_EVENT_CAPACITY];
      atomic_store_int(&slot->ready, 0);
      slot->event.type = type;
      slot->event.opcode = opcode;
      slot->event.sample = sample;
      slot->event.sequence = atomic_fetch_add_uint64(&control_sequence, 1);
      slot->event.voice = voice;
      slot->event.pattern = pattern;
      slot->event.step = step;
      slot->event.tag = tag;
      slot->event.id = id;
      slot->event.value_count = (uint32_t)value_count;
      for (int i = 0; i < 3; i++)
        slot->event.value[i] = i < value_count && value ? value[i] : 0.0;
      atomic_store_int(&slot->ready, 1);
      skred_control_event_notify_signal();
      return;
    }
  }
}

void skred_control_voice_source(int voice, int pattern, int step, int tag,
    uint32_t opcode) {
  if (voice < 0 || voice >= SKRED_CONTROL_VOICE_CAPACITY) return;
  control_voice_pattern[voice] = pattern;
  control_voice_step[voice] = step;
  control_voice_tag[voice] = tag;
  control_voice_opcode[voice] = opcode;
}

void skred_control_voice_reset(int voice) {
  if (voice < 0 || voice >= SKRED_CONTROL_VOICE_CAPACITY) return;
  control_voice_pattern[voice] = -1;
  control_voice_step[voice] = -1;
  control_voice_tag[voice] = -1;
  control_voice_opcode[voice] = 0;
  atomic_store_int(&control_voice_playing[voice], 0);
}

void skred_control_voice_event(uint32_t type, uint64_t sample, int voice) {
  if (voice < 0 || voice >= SKRED_CONTROL_VOICE_CAPACITY) return;
  if (!SK_ENG_SV(&skred_global_engine).control_events || !SK_ENG_SV(&skred_global_engine).control_events[voice]) {
    atomic_store_int(&control_voice_playing[voice], 0);
    return;
  }
  if (type == SKRED_CONTROL_EVENT_VOICE_TRIGGER) {
    atomic_store_int(&control_voice_playing[voice], 1);
  } else if (type == SKRED_CONTROL_EVENT_VOICE_FINISHED) {
    int expected = 1;
    if (!atomic_compare_exchange_int(&control_voice_playing[voice],
          &expected, 0)) {
      return;
    }
  }
  skred_control_event_publish(type, sample, voice, control_voice_pattern[voice],
    control_voice_step[voice], control_voice_tag[voice],
    control_voice_opcode[voice], 0, 0, NULL);
}

void skred_control_user_event(uint64_t sample, int voice, int pattern,
    int step, int tag, uint32_t opcode, int id, int value_count,
    const double *value) {
  skred_control_event_publish(SKRED_CONTROL_EVENT_USER, sample, voice,
    pattern, step, tag, opcode, id, value_count, value);
}

void skred_control_pattern_event(uint32_t type, uint64_t sample, int pattern,
    int step) {
  if (type != SKRED_CONTROL_EVENT_PATTERN_START &&
      type != SKRED_CONTROL_EVENT_PATTERN_END &&
      type != SKRED_CONTROL_EVENT_PATTERN_WAIT &&
      type != SKRED_CONTROL_EVENT_PATTERN_STEP &&
      type != SKRED_CONTROL_EVENT_PATTERN_CHANGE &&
      type != SKRED_CONTROL_EVENT_TEMPO_CHANGE &&
      type != SKRED_CONTROL_EVENT_PATTERN_QUEUE &&
      type != SKRED_CONTROL_EVENT_MUTE_CHANGE &&
      type != SKRED_CONTROL_EVENT_ERROR &&
      type != SKRED_CONTROL_EVENT_PATTERN_DOWNBEAT_SWITCH &&
      type != SKRED_CONTROL_EVENT_SCENE_CHANGE &&
      type != SKRED_CONTROL_EVENT_SCENE_CUE) return;
  skred_control_event_publish(type, sample, -1, pattern, step, -1, 0, 0, 0,
    NULL);
}

void skred_control_cue_event(uint64_t sample, int voice, int wave, int cue_index,
    uint32_t cue_start, uint32_t cue_end, uint32_t cue_type) {
  if (voice < 0 || voice >= SKRED_CONTROL_VOICE_CAPACITY) return;
  if (!SK_ENG_SV(&skred_global_engine).control_events || !SK_ENG_SV(&skred_global_engine).control_events[voice]) return;
  double values[3] = { (double)cue_start, (double)cue_end, (double)cue_type };
  skred_control_event_publish(SKRED_CONTROL_EVENT_CUE, sample, voice,
    control_voice_pattern[voice], control_voice_step[voice], wave,
    control_voice_opcode[voice], cue_index, 3, values);
}

static void api_sink_voice_reset(void *user, int voice) {
  (void)user;
  skred_control_voice_reset(voice);
}

static void api_sink_voice_event(void *user, uint32_t type, uint64_t sample, int voice) {
  (void)user;
  skred_control_voice_event(type, sample, voice);
}

static void api_sink_cue_event(void *user, uint64_t sample, int voice, int wave, int cue_index,
                               uint32_t cue_start, uint32_t cue_end, uint32_t cue_type) {
  (void)user;
  skred_control_cue_event(sample, voice, wave, cue_index, cue_start, cue_end, cue_type);
}

static void api_sink_pattern_event(void *user, uint32_t type, uint64_t sample, int pattern, int step) {
  (void)user;
  skred_control_pattern_event(type, sample, pattern, step);
}

static void api_sink_rack_event(void *user, uint32_t type, uint64_t sample, int id,
                                int step, int tag, double value) {
  (void)user;
  skred_control_rack_event(type, sample, id, step, tag, value);
}

const skred_event_sink_t g_api_dsp_event_sink = {
  .user = NULL,
  .voice_reset = api_sink_voice_reset,
  .voice_event = api_sink_voice_event,
  .pattern_event = api_sink_pattern_event,
  .cue_event = api_sink_cue_event,
  .rack_event = api_sink_rack_event,
};

#if defined(__GNUC__) || defined(__clang__)
__attribute__((constructor))
static void api_register_dsp_event_sink(void) {
  synth_dsp_global_event_sink_set(&g_api_dsp_event_sink);
  seq_event_sink_set(&g_api_dsp_event_sink);
  seq_stream_pull_hook_set(skode_stream_pull_ctr);
  seq_global_var_ptr_set(global_var);
}
#endif

void skred_control_rack_event(uint32_t type, uint64_t sample, int id,
    int step, int tag, double value) {
  if (type != SKRED_CONTROL_EVENT_RACK_CHANGE &&
      type != SKRED_CONTROL_EVENT_RACK_SCENE_CHANGE &&
      type != SKRED_CONTROL_EVENT_RACK_SCENE_CUE &&
      type != SKRED_CONTROL_EVENT_SONG_CHANGE &&
      type != SKRED_CONTROL_EVENT_SONG_CUE) return;
  double values[1] = { value };
  skred_control_event_publish(type, sample, -1, -1, step, tag, 0, id,
    (type == SKRED_CONTROL_EVENT_RACK_CHANGE) ? 1 : 0, values);
}

int skred_trigger_voice(int voice, float velocity) {
  if (voice < 0 || voice >= skred_global_engine.config.voice_max) return -1;
  if (velocity <= 0.0f) velocity = 1.0f;
  if (velocity > 1.0f) velocity = 1.0f;
  return envelope_velocity(voice, velocity);
}

int skred_set_voice_pitch(int voice, float pitch_hz_or_note) {
  if (voice < 0 || voice >= skred_global_engine.config.voice_max) return -1;
  if (pitch_hz_or_note >= 0.0f && pitch_hz_or_note <= 127.0f) {
    freq_midi(voice, pitch_hz_or_note, 0.0f);
  } else if (pitch_hz_or_note > 127.0f) {
    freq_set(voice, pitch_hz_or_note);
  }
  return 0;
}

int skred_trigger_voice_pitch_velocity(int voice, float pitch_hz_or_note, float velocity) {
  if (voice < 0 || voice >= skred_global_engine.config.voice_max) return -1;
  skred_set_voice_pitch(voice, pitch_hz_or_note);
  if (velocity <= 0.0f) velocity = 1.0f;
  if (velocity > 1.0f) velocity = 1.0f;
  return envelope_velocity(voice, velocity);
}

int skred_release_voice(int voice) {
  if (voice < 0 || voice >= skred_global_engine.config.voice_max) return -1;
  return envelope_velocity(voice, 0.0f);
}

void skred_control_midi_event_ex(int type, int channel, int data1, int data2, int routed) {
  double value[3] = {(double)channel, (double)data1, (double)data2};
  skred_control_event_publish(SKRED_CONTROL_EVENT_MIDI, SAMPLE_COUNT_GET(),
    -1, -1, -1, routed ? 1 : -1, 0, type, 3, value);
}

void skred_control_midi_event(int type, int channel, int data1, int data2) {
  skred_control_midi_event_ex(type, channel, data1, data2, 0);
}

int skred_control_event_poll(skred_control_event_t *events, int max_events) {
  if (!events || max_events <= 0) return 0;
  int count = 0;
  while (count < max_events) {
    uint64_t read = atomic_load_uint64(&control_read_idx);
    uint64_t write = atomic_load_uint64(&control_write_idx);
    if (read >= write) break;
    skred_control_event_slot_t *slot =
      &control_events[read % SKRED_CONTROL_EVENT_CAPACITY];
    if (!atomic_load_int(&slot->ready)) break;
    events[count++] = slot->event;
    atomic_store_int(&slot->ready, 0);
    atomic_store_uint64(&control_read_idx, read + 1);
  }
  skred_control_event_notify_refresh();
  return count;
}

int skred_control_event_snapshot(skred_control_event_t *events,
    int max_events) {
  if (max_events < 0) return -1;
  if (max_events > 0 && !events) return -1;
  int count = 0;
  uint64_t read = atomic_load_uint64(&control_read_idx);
  uint64_t write = atomic_load_uint64(&control_write_idx);
  while (count < max_events && read + (uint64_t)count < write) {
    skred_control_event_slot_t *slot =
      &control_events[(read + (uint64_t)count) %
        SKRED_CONTROL_EVENT_CAPACITY];
    if (!atomic_load_int(&slot->ready)) break;
    events[count] = slot->event;
    count++;
  }
  return count;
}

int skred_control_event_clear(void) {
  skred_control_event_t events[64];
  int total = 0;
  for (;;) {
    int count = skred_control_event_poll(events, 64);
    if (count <= 0) break;
    total += count;
  }
  return total;
}

int skred_control_event_wait_fd(void) {
#if defined(_WIN32) || defined(_WIN64) || defined(__EMSCRIPTEN__)
  return -1;
#else
  if (skred_control_event_notify_init() != 0) return -1;
  skred_control_event_notify_refresh();
  return control_notify_pipe[0];
#endif
}

void *skred_control_event_wait_handle(void) {
#if defined(_WIN32) || defined(_WIN64)
  if (skred_control_event_notify_init() != 0) return NULL;
  skred_control_event_notify_refresh();
  return control_notify_event;
#else
  return NULL;
#endif
}

int skred_control_event_wait(int timeout_ms) {
  skred_control_event_notify_refresh();
  if (atomic_load_uint64(&control_read_idx) <
      atomic_load_uint64(&control_write_idx)) {
    return 1;
  }
#if defined(__EMSCRIPTEN__)
  /*
   * Browser workers cannot safely block in select() on the emulated pipe.
   * WASM consumers use polling, and the automatic dispatcher is driven by
   * an Emscripten main-thread timer.
   */
  (void)timeout_ms;
  return 0;
#elif defined(_WIN32) || defined(_WIN64)
  HANDLE event = (HANDLE)skred_control_event_wait_handle();
  if (!event) return -1;
  DWORD timeout = timeout_ms < 0 ? INFINITE : (DWORD)timeout_ms;
  DWORD result = WaitForSingleObject(event, timeout);
  if (result == WAIT_OBJECT_0) return 1;
  if (result == WAIT_TIMEOUT) return 0;
  return -1;
#else
  int fd = skred_control_event_wait_fd();
  if (fd < 0) return -1;
  fd_set readfds;
  FD_ZERO(&readfds);
  FD_SET(fd, &readfds);
  struct timeval tv;
  struct timeval *tvp = NULL;
  if (timeout_ms >= 0) {
    tv.tv_sec = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;
    tvp = &tv;
  }
  int ready;
  do {
    ready = select(fd + 1, &readfds, NULL, NULL, tvp);
  } while (ready < 0 && errno == EINTR);
  if (ready > 0 && FD_ISSET(fd, &readfds)) return 1;
  if (ready == 0) return 0;
  return -1;
#endif
}

int skred_control_response_bind_ctr(uint32_t type, int key,
    const char *command, int ctr_id, uint32_t ctr_gen) {
  if (!command || command[0] == '\0') return -1;
  if (ctr_id >= 0 && !sk_container_valid(ctr_id, ctr_gen)) return -1;
  skred_control_dispatch_init();
  simple_mutex_lock(&control_response_mutex);
  int slot = -1;
  for (int i = 0; i < SKRED_CONTROL_RESPONSE_CAPACITY; i++) {
    if (control_response[i].used &&
        control_response[i].type == type &&
        control_response[i].key == key &&
        control_response[i].container_id == ctr_id) {
      slot = i;
      break;
    }
    if (slot < 0 && !control_response[i].used) slot = i;
  }
  if (slot < 0) {
    simple_mutex_unlock(&control_response_mutex);
    return -1;
  }
  control_response[slot].used = 1;
  control_response[slot].type = type;
  control_response[slot].key = key;
  control_response[slot].container_id = ctr_id;
  control_response[slot].container_gen = (ctr_id >= 0) ? ctr_gen : 0;
  snprintf(control_response[slot].command,
    sizeof(control_response[slot].command), "%s", command);
  simple_mutex_unlock(&control_response_mutex);
  return 0;
}

int skred_control_response_bind(uint32_t type, int key,
    const char *command) {
  return skred_control_response_bind_ctr(type, key, command, -1, 0);
}

int skred_control_response_remove_ctr(uint32_t type, int key, int ctr_id) {
  skred_control_dispatch_init();
  simple_mutex_lock(&control_response_mutex);
  int removed = 0;
  for (int i = 0; i < SKRED_CONTROL_RESPONSE_CAPACITY; i++) {
    if (!control_response[i].used || control_response[i].type != type)
      continue;
    if (control_response[i].key != key) continue;
    if (ctr_id >= 0 && control_response[i].container_id != ctr_id) continue;
    control_response[i].used = 0;
    removed++;
  }
  simple_mutex_unlock(&control_response_mutex);
  return removed;
}

int skred_control_response_remove(uint32_t type, int key) {
  return skred_control_response_remove_ctr(type, key, -1);
}

void skred_control_response_clear(void) {
  skred_control_dispatch_init();
  simple_mutex_lock(&control_response_mutex);
  memset(control_response, 0, sizeof(control_response));
  simple_mutex_unlock(&control_response_mutex);
}

void skred_control_response_free_ctr(int ctr_id) {
  if (ctr_id < 0) return;
  skred_control_dispatch_init();
  simple_mutex_lock(&control_response_mutex);
  for (int i = 0; i < SKRED_CONTROL_RESPONSE_CAPACITY; i++) {
    if (control_response[i].used && control_response[i].container_id == ctr_id) {
      control_response[i].used = 0;
    }
  }
  simple_mutex_unlock(&control_response_mutex);
}

void skred_control_response_set_enabled(int enabled) {
  if (enabled) (void)skred_control_dispatch_start();
  else skred_control_dispatch_stop();
}

int skred_control_response_enabled(void) {
  return atomic_load_int(&control_response_enabled);
}

int skred_control_response_snapshot(
    skred_control_response_snapshot_t *bindings, int capacity) {
  if (capacity < 0 || (capacity > 0 && !bindings)) return -1;
  skred_control_dispatch_init();
  simple_mutex_lock(&control_response_mutex);
  int total = 0;
  for (int i = 0; i < SKRED_CONTROL_RESPONSE_CAPACITY; i++) {
    if (!control_response[i].used) continue;
    if (total < capacity) {
      bindings[total].type = control_response[i].type;
      bindings[total].key = control_response[i].key;
      snprintf(bindings[total].command, sizeof(bindings[total].command),
        "%s", control_response[i].command);
    }
    total++;
  }
  simple_mutex_unlock(&control_response_mutex);
  return total;
}

int skred_control_response_restore(
    const skred_control_response_snapshot_t *bindings, int count,
    int enabled) {
  if (count < 0 || (count > 0 && !bindings) ||
      count > SKRED_CONTROL_RESPONSE_CAPACITY) return -1;
  skred_control_response_set_enabled(0);
  skred_control_response_clear();
  for (int i = 0; i < count; i++) {
    if (skred_control_response_bind(bindings[i].type, bindings[i].key,
        bindings[i].command) != 0) {
      skred_control_response_clear();
      return -1;
    }
  }
  skred_control_response_set_enabled(enabled != 0);
  return 0;
}

int skred_control_dispatch_pump(int max_events) {
  if (max_events <= 0) max_events = 256;
  if (max_events > 1024) max_events = 1024;
  skred_control_dispatch_init();
  struct timespec dispatch_start;
  clock_gettime(BENCH_CLOCK, &dispatch_start);
  simple_mutex_lock(&control_dispatch_exec_mutex);
  skred_control_event_t events[64];
  char commands[SKRED_CONTROL_RESPONSE_CAPACITY]
    [SKRED_CONTROL_RESPONSE_COMMAND_MAX];
  int executed = 0;
  int total = 0;
  while (total < max_events) {
    int request = max_events - total;
    if (request > 64) request = 64;
    int count = skred_control_event_poll(events, request);
    if (count <= 0) break;
    total += count;
    for (int e = 0; e < count; e++) {
      if (events[e].type == SKRED_CONTROL_EVENT_MIDI && events[e].tag != 1)
        (void)skred_midi_route_event(&events[e]);
      int key = skred_control_event_key(&events[e]);
      int ev_ctr = -1;
      if (events[e].voice >= 0) ev_ctr = sk_container_owner_voice(events[e].voice);
      else if (events[e].pattern >= 0) ev_ctr = sk_container_owner_pattern(events[e].pattern);
      int cmd_ctr[SKRED_CONTROL_RESPONSE_CAPACITY];
      uint32_t cmd_gen[SKRED_CONTROL_RESPONSE_CAPACITY];
      int command_count = 0;
      simple_mutex_lock(&control_response_mutex);
      for (int i = 0; i < SKRED_CONTROL_RESPONSE_CAPACITY; i++) {
        skred_control_response_binding_t *binding = &control_response[i];
        if (!binding->used || binding->type != events[e].type) continue;
        if (binding->key != -1 && binding->key != key) continue;
        if (binding->container_id >= 0) {
          if (!sk_container_valid(binding->container_id, binding->container_gen)) continue;
          if (ev_ctr >= 0 && binding->container_id != ev_ctr) continue;
        }
        snprintf(commands[command_count], sizeof(commands[command_count]),
          "%s", binding->command);
        cmd_ctr[command_count] = binding->container_id;
        cmd_gen[command_count] = binding->container_gen;
        command_count++;
      }
      simple_mutex_unlock(&control_response_mutex);
      for (int i = 0; i < command_count; i++) {
        int prev_ctr = control_dispatch_ctx.container_id;
        uint32_t prev_gen = control_dispatch_ctx.container_gen;
        struct skode_vocab *prev_vocab = control_dispatch_ctx.vocab;
        if (events[e].voice >= 0) control_dispatch_ctx.voice = events[e].voice;
        if (events[e].pattern >= 0) control_dispatch_ctx.pattern = events[e].pattern;
        control_dispatch_ctx.step = events[e].step;
        if (cmd_ctr[i] >= 0) {
          if (!sk_container_valid(cmd_ctr[i], cmd_gen[i])) continue;
          const sk_container_t *c = sk_container_get(cmd_ctr[i]);
          control_dispatch_ctx.container_id = cmd_ctr[i];
          control_dispatch_ctx.container_gen = cmd_gen[i];
          control_dispatch_ctx.vocab = c ? c->vocab : NULL;
        } else {
          control_dispatch_ctx.container_id = -1;
          control_dispatch_ctx.container_gen = 0;
          control_dispatch_ctx.vocab = NULL;
        }
        if (skode_consume(commands[i], &control_dispatch_ctx) >= 0)
          executed++;
        control_dispatch_ctx.container_id = prev_ctr;
        control_dispatch_ctx.container_gen = prev_gen;
        control_dispatch_ctx.vocab = prev_vocab;
      }
    }
  }
  simple_mutex_unlock(&control_dispatch_exec_mutex);
  struct timespec dispatch_end;
  clock_gettime(BENCH_CLOCK, &dispatch_end);
  uint64_t elapsed_ns = (uint64_t)ts_diff_ns(&dispatch_start, &dispatch_end);
  uint64_t worst_ns = atomic_load_uint64(&control_dispatch_ns_worst);
  atomic_fetch_add_uint64(&control_dispatch_pumps, 1);
  atomic_fetch_add_uint64(&control_dispatch_events, (uint64_t)total);
  atomic_fetch_add_uint64(&control_dispatch_commands, (uint64_t)executed);
  atomic_fetch_add_uint64(&control_dispatch_ns_total, elapsed_ns);
  atomic_store_uint64(&control_dispatch_ns_last, elapsed_ns);
  if (elapsed_ns > worst_ns)
    atomic_store_uint64(&control_dispatch_ns_worst, elapsed_ns);
  return executed;
}

int skred_control_response_poll(void) {
  return skred_control_dispatch_pump(256);
}

#if defined(__EMSCRIPTEN__)
#define SKRED_CONTROL_DISPATCH_INTERVAL_MS 2.0

static void skred_control_dispatch_timer_main(void *user) {
  (void)user;
  if (atomic_load_int(&control_dispatch_stop_requested)) return;
  if (atomic_load_uint64(&control_read_idx) >=
      atomic_load_uint64(&control_write_idx)) return;
  atomic_fetch_add_uint64(&control_dispatch_wakes, 1);
  (void)skred_control_dispatch_pump(256);
}
#else
static void *skred_control_dispatch_thread_main(void *user) {
  (void)user;
  sk_thread_set_name("sk3:ce");
#if defined(_WIN32) || defined(_WIN64)
  control_dispatch_thread_id = GetCurrentThreadId();
#endif
  atomic_store_int(&control_dispatch_running, 1);
  while (!atomic_load_int(&control_dispatch_stop_requested)) {
    int ready = skred_control_event_wait(20);
    if (atomic_load_int(&control_dispatch_stop_requested)) break;
    if (ready > 0) {
      atomic_fetch_add_uint64(&control_dispatch_wakes, 1);
      (void)skred_control_dispatch_pump(256);
    }
    else if (ready < 0) break;
  }
  atomic_store_int(&control_dispatch_running, 0);
#if defined(_WIN32) || defined(_WIN64)
  control_dispatch_thread_id = 0;
#endif
  return NULL;
}
#endif

int skred_control_dispatch_start(void) {
  skred_control_dispatch_init();
  simple_mutex_lock(&control_dispatch_state_mutex);
  atomic_store_int(&control_response_enabled, 1);
  atomic_store_int(&control_dispatch_stop_requested, 0);
#if defined(__EMSCRIPTEN__)
  if (control_dispatch_timer) {
    simple_mutex_unlock(&control_dispatch_state_mutex);
    return 0;
  }
  int timer = emscripten_set_interval(skred_control_dispatch_timer_main,
    SKRED_CONTROL_DISPATCH_INTERVAL_MS, NULL);
  if (timer <= 0) {
    atomic_store_int(&control_response_enabled, 0);
    atomic_store_int(&control_dispatch_running, 0);
    simple_mutex_unlock(&control_dispatch_state_mutex);
    return -1;
  }
  control_dispatch_timer = timer;
  atomic_store_int(&control_dispatch_running, 1);
  simple_mutex_unlock(&control_dispatch_state_mutex);
  return 0;
#else
  (void)skred_control_event_wait_fd();
  (void)skred_control_event_wait_handle();
  if (control_dispatch_thread_started) {
    simple_mutex_unlock(&control_dispatch_state_mutex);
    return 0;
  }
  atomic_store_int(&control_dispatch_running, 1);
  if (pthread_create(&control_dispatch_thread, NULL,
      skred_control_dispatch_thread_main, NULL) != 0) {
    atomic_store_int(&control_response_enabled, 0);
    atomic_store_int(&control_dispatch_running, 0);
    simple_mutex_unlock(&control_dispatch_state_mutex);
    return -1;
  }
  control_dispatch_thread_started = 1;
  simple_mutex_unlock(&control_dispatch_state_mutex);
  return 0;
#endif
}

void skred_control_dispatch_stop(void) {
  skred_control_dispatch_init();
  simple_mutex_lock(&control_dispatch_state_mutex);
  atomic_store_int(&control_response_enabled, 0);
  atomic_store_int(&control_dispatch_stop_requested, 1);
#if defined(__EMSCRIPTEN__)
  int timer = control_dispatch_timer;
  control_dispatch_timer = 0;
  atomic_store_int(&control_dispatch_running, 0);
  simple_mutex_unlock(&control_dispatch_state_mutex);
  if (timer > 0) emscripten_clear_interval(timer);
  return;
#else
  skred_control_event_notify_signal();
  if (control_dispatch_thread_started) {
    pthread_t thread = control_dispatch_thread;
    if (skred_control_dispatch_is_current_thread()) {
      control_dispatch_thread_started = 0;
      (void)pthread_detach(thread);
      simple_mutex_unlock(&control_dispatch_state_mutex);
      return;
    }
    control_dispatch_thread_started = 0;
    simple_mutex_unlock(&control_dispatch_state_mutex);
    (void)pthread_join(thread, NULL);
    return;
  }
  simple_mutex_unlock(&control_dispatch_state_mutex);
#endif
}

int skred_control_dispatch_running(void) {
  return atomic_load_int(&control_dispatch_running);
}

char *skred_control_response_status(void) {
  skred_control_dispatch_init();
  char *ptr = control_response_status;
  size_t left = sizeof(control_response_status);
  int written = snprintf(ptr, left, "# ce dispatcher %s running:%d\n",
    skred_control_response_enabled() ? "on" : "off",
    skred_control_dispatch_running());
  if (written < 0) {
    control_response_status[0] = '\0';
    return control_response_status;
  }
  if ((size_t)written >= left) return control_response_status;
  ptr += written;
  left -= (size_t)written;
  simple_mutex_lock(&control_response_mutex);
  for (int i = 0; i < SKRED_CONTROL_RESPONSE_CAPACITY; i++) {
    if (!control_response[i].used) continue;
    if (control_response[i].key < 0) {
      written = snprintf(ptr, left, "# [%s] /ceb %u *\n",
        control_response[i].command, control_response[i].type);
    } else {
      written = snprintf(ptr, left, "# [%s] /ceb %u %d\n",
        control_response[i].command, control_response[i].type,
        control_response[i].key);
    }
    if (written < 0) break;
    if ((size_t)written >= left) break;
    ptr += written;
    left -= (size_t)written;
  }
  simple_mutex_unlock(&control_response_mutex);
  return control_response_status;
}

int skred_foreign_function_bind(int index, skred_foreign_function_t fn,
    void *user) {
  if (index < 0 || index >= SKRED_FOREIGN_FUNCTION_MAX) return -1;
  foreign_function[index].fn = fn;
  foreign_function[index].user = user;
  return 0;
}

void skred_foreign_function_clear(int index) {
  if (index < 0 || index >= SKRED_FOREIGN_FUNCTION_MAX) return;
  foreign_function[index].fn = NULL;
  foreign_function[index].user = NULL;
}

int skred_foreign_function_call(const skred_foreign_call_t *call) {
  if (!call || call->index < 0 ||
      call->index >= SKRED_FOREIGN_FUNCTION_MAX) return -1;
  skred_foreign_function_t fn = foreign_function[call->index].fn;
  if (!fn) return 0;
  return fn(call, foreign_function[call->index].user);
}


void skred_control_dispatch_free(void) {
  skode_free(&control_dispatch_ctx);
}

void skred_control_dispatch_metrics_get(uint64_t *pumps, uint64_t *last_ns,
    uint64_t *total_ns, uint64_t *worst_ns, uint64_t *wakes,
    uint64_t *events, uint64_t *commands) {
  if (pumps) *pumps = atomic_load_uint64(&control_dispatch_pumps);
  if (last_ns) *last_ns = atomic_load_uint64(&control_dispatch_ns_last);
  if (total_ns) *total_ns = atomic_load_uint64(&control_dispatch_ns_total);
  if (worst_ns) *worst_ns = atomic_load_uint64(&control_dispatch_ns_worst);
  if (wakes) *wakes = atomic_load_uint64(&control_dispatch_wakes);
  if (events) *events = atomic_load_uint64(&control_dispatch_events);
  if (commands) *commands = atomic_load_uint64(&control_dispatch_commands);
}
