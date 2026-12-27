#include "api.h"
#include "container.h"
#include "automation-runtime.h"
#include "skred_dsp.h"
#include "skred_bundle.h"
#include "synth-state.h"
#include "sk_thread.h"

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(__EMSCRIPTEN__)
#include <emscripten/eventloop.h>
#endif

#if defined(_WIN32) || defined(_WIN64)
#include <windows.h>
#include "portable_win.h"
#else
#include <fcntl.h>
#include <pthread.h>
#include <sys/select.h>
#include <unistd.h>
#endif

// Include your other internal headers here 
// (e.g., miniaudio.h, udp.h, seq.h, etc.)
#include "miniz.h"

#include "util.h"
#include "miniaudio.h"
#include "synth-types.h"
#include "synth.h"
#include "synth-internal.h"
#include "skode.h"
#include "skode_dict_gen.h"
#include "polyphony.h"
#include "portable_atomic.h"
#include "midi.h"
#include "seq.h"
#include "seq-internal.h"
#include "skred_clock.h"
#ifdef UDP
#include "udp.h"
#endif
#include "http.h"
#include "recorder.h"
#ifdef SCOPE
#include "scope-ipc.h"
#endif

#define ONE_FRAME_MAX (64 * 1024)
#define SKRED_CONTROL_EVENT_CAPACITY 1024
#define SKRED_CONTROL_VOICE_CAPACITY VOICE_MAX_HARD_LIMIT
#define SKRED_CONTROL_RESPONSE_CAPACITY 256

static skode_t w;
static int w_initialized = 0;
static skode_t ui_w;
static int ui_w_initialized = 0;

static inline void ensure_global_skode(void) {
  if (!w_initialized) {
    skode_init(&w);
    w_initialized = 1;
  }
}

static inline void ensure_ui_skode(void) {
  if (!ui_w_initialized) {
    skode_init(&ui_w);
    ui_w_initialized = 1;
  }
}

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

static void skred_control_dispatch_metrics_reset(void) {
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

static const skred_event_sink_t g_api_dsp_event_sink;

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
  if (!sv.control_events || !sv.control_events[voice]) {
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
  if (!sv.control_events || !sv.control_events[voice]) return;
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

static const skred_event_sink_t g_api_dsp_event_sink = {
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
  if (voice < 0 || voice >= synth_config.voice_max) return -1;
  if (velocity <= 0.0f) velocity = 1.0f;
  if (velocity > 1.0f) velocity = 1.0f;
  return envelope_velocity(voice, velocity);
}

int skred_set_voice_pitch(int voice, float pitch_hz_or_note) {
  if (voice < 0 || voice >= synth_config.voice_max) return -1;
  if (pitch_hz_or_note >= 0.0f && pitch_hz_or_note <= 127.0f) {
    freq_midi(voice, pitch_hz_or_note, 0.0f);
  } else if (pitch_hz_or_note > 127.0f) {
    freq_set(voice, pitch_hz_or_note);
  }
  return 0;
}

int skred_trigger_voice_pitch_velocity(int voice, float pitch_hz_or_note, float velocity) {
  if (voice < 0 || voice >= synth_config.voice_max) return -1;
  skred_set_voice_pitch(voice, pitch_hz_or_note);
  if (velocity <= 0.0f) velocity = 1.0f;
  if (velocity > 1.0f) velocity = 1.0f;
  return envelope_velocity(voice, velocity);
}

int skred_release_voice(int voice) {
  if (voice < 0 || voice >= synth_config.voice_max) return -1;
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

typedef struct {
  skred_scheduled_event_t *events;
  int max_events;
  int count;
} scheduled_event_snapshot_t;

static int skred_scheduled_event_snapshot_cb(int n, uint64_t timestamp,
    uint64_t id, int tag, const event_t *event, void *user) {
  scheduled_event_snapshot_t *snapshot =
    (scheduled_event_snapshot_t *)user;
  if (!snapshot || !event) return 0;
  if (snapshot->events && snapshot->count < snapshot->max_events) {
    skred_scheduled_event_t *out = &snapshot->events[snapshot->count];
    memset(out, 0, sizeof(*out));
    out->index = n;
    out->timestamp = timestamp;
    out->id = id;
    out->tag = tag;
    out->voice = event->voice;
    out->voice_var = event->voice_var;
    out->source_valid = event->source_valid;
    out->pattern = event->pattern;
    out->step = event->step;
    out->opcode = event->opcode.code;
    out->opcode_argc = event->opcode.argc;
    out->opcode_mode = event->opcode.mode;
    out->opcode_var_mask = event->opcode.var_mask;
    out->opcode_stream_mask = event->opcode.stream_mask;
    for (int i = 0; i < 8; i++) out->opcode_arg[i] = event->opcode.arg[i];
  }
  snapshot->count++;
  return 0;
}

int skred_scheduled_event_count(void) {
  return seq_queued();
}

int skred_scheduled_event_snapshot(skred_scheduled_event_t *events,
    int max_events) {
  if (max_events < 0) return -1;
  if (max_events > 0 && !events) return -1;
  scheduled_event_snapshot_t snapshot = {
    .events = events,
    .max_events = max_events,
    .count = 0,
  };
  seq_foreach(skred_scheduled_event_snapshot_cb, &snapshot);
  return snapshot.count;
}

/* --- Pattern inspection API --- */

int skred_pattern_state(int pattern) {
  if (pattern < 0 || pattern >= PATTERNS_MAX) return -1;
  return atomic_load_int((atomic_int_t *)&seq_state[pattern]);
}

int skred_pattern_queued(int pattern) {
  if (pattern < 0 || pattern >= PATTERNS_MAX) return -1;
  return atomic_load_int((atomic_int_t *)&seq_pending_state[pattern]);
}

int skred_pattern_step_count(int pattern) {
  if (pattern < 0 || pattern >= PATTERNS_MAX) return -1;
  return atomic_load_int((atomic_int_t *)&seq_pattern_length[pattern]);
}

int skred_pattern_get_step(int pattern, int step, char *buf, int buf_size) {
  if (pattern < 0 || pattern >= PATTERNS_MAX) return -1;
  if (step < 0 || 0) return -1;
  if (!buf || buf_size <= 0) return -1;
  seq_edit_lock();
  const char *src = seq_step_source(pattern, step);
  if (src[0] == '\0') {
    seq_edit_unlock();
    buf[0] = '\0';
    return -1;
  }
  snprintf(buf, (size_t)buf_size, "%s", src);
  seq_edit_unlock();
  return 0;
}

int skred_pattern_modulo(int pattern) {
  if (pattern < 0 || pattern >= PATTERNS_MAX) return -1;
  int mod = atomic_load_int((atomic_int_t *)&seq_modulo[pattern]);
  return mod > 0 ? mod : 1;
}

int skred_pattern_muted(int pattern) {
  if (pattern < 0 || pattern >= PATTERNS_MAX) return -1;
  return atomic_load_int((atomic_int_t *)&seq_mute[pattern]);
}

int skred_pattern_master(void) {
  return seq_master_pattern_get();
}

int skred_scene_active(void) {
  return seq_scene_active_get();
}

int skred_scene_queued(void) {
  return seq_scene_pending_get();
}

const char *skred_pattern_title(int pattern) {
  if (pattern < 0 || pattern >= PATTERNS_MAX) return "";
  return seq_text[pattern];
}

const char *skred_scene_title(int scene_id) {
  return seq_scene_text_get(scene_id);
}

int skred_scene_pattern(int ctr_id, int scene_id, int lane) {
  return seq_scene_pattern_get_ctr(ctr_id, scene_id, lane);
}

int skred_scene_next(int ctr_id, int scene_id) {
  return seq_scene_next_get_ctr(ctr_id, scene_id);
}

int skred_scene_loops(int ctr_id, int scene_id) {
  return seq_scene_loops_get_ctr(ctr_id, scene_id);
}

const char *skred_container_scene_title(int ctr_id, int scene_id) {
  return seq_scene_text_get_ctr(ctr_id, scene_id);
}

int skred_pattern_active_steps(int ctr_id, int virt_p) {
  int phys_p = (ctr_id >= 0) ? sk_container_xlat_pattern(ctr_id, virt_p) : virt_p;
  if (phys_p < 0 || phys_p >= PATTERNS_MAX) return -1;
  int len = skred_pattern_step_count(phys_p);
  if (len <= 0) return 0;
  int active = 0;
  seq_edit_lock();
  for (int s = 0; s < len; s++) {
    const char *src = seq_step_source(phys_p, s);
    if (!src) continue;
    while (*src == ' ' || *src == '\t' || *src == '\r' || *src == '\n') src++;
    if (*src == '\0') continue;
    if (src[0] == '-') {
      const char *p = src + 1;
      while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
      if (*p == '\0') continue;
    }
    active++;
  }
  seq_edit_unlock();
  return active;
}

int skred_container_snapshot(sk_container_handle_t handle, sk_container_info_t *out) {
  if (!out) return -1;
  memset(out, 0, sizeof(*out));
  if (!sk_container_valid(handle.id, handle.generation)) return -1;
  const sk_container_t *c = sk_container_get(handle.id);
  if (!c || c->generation != handle.generation) return -1;
  out->id = (int16_t)c->id;
  out->generation = c->generation;
  out->state = (int)c->state;
  memcpy(out->name, c->name, sizeof(out->name));
  out->voice_limit = c->voice_limit;
  out->pattern_limit = c->pattern_limit;
  out->gain_db = c->gain_db;
  out->muted = c->muted;
  out->rate_scale = c->rate_scale;
  out->track_id = c->track_id;
  out->active_scene = seq_scene_active_get_ctr(c->id);
  out->pending_scene = c->pending_scene;
  return 0;
}

int skred_container_count(void) {
  int count = 0;
  for (int i = 0; i < SK_CONTAINER_MAX; i++) {
    if (sk_container_get(i) != NULL) count++;
  }
  return count;
}

int skred_container_list(int *out_ids, int capacity) {
  if (capacity < 0 || (capacity > 0 && !out_ids)) return -1;
  int total = 0;
  for (int i = 0; i < SK_CONTAINER_MAX; i++) {
    if (sk_container_get(i) != NULL) {
      if (total < capacity) out_ids[total] = i;
      total++;
    }
  }
  return total;
}

int skred_container_snapshot_by_id(int id, sk_container_info_t *out) {
  const sk_container_t *c = sk_container_get(id);
  if (!c) return -1;
  sk_container_handle_t h = { .id = (int16_t)id, .generation = c->generation };
  return skred_container_snapshot(h, out);
}

int skred_container_pattern_snapshot(int ctr_id, int virt_p, sk_pattern_info_t *out) {
  if (!out) return -1;
  memset(out, 0, sizeof(*out));
  int phys_p = sk_container_xlat_pattern(ctr_id, virt_p);
  if (phys_p < 0 || phys_p >= PATTERNS_MAX) return -1;
  out->virt_id = (int16_t)virt_p;
  out->phys_id = (int16_t)phys_p;
  out->state = skred_pattern_state(phys_p);
  out->queued = skred_pattern_queued(phys_p);
  out->muted = skred_pattern_muted(phys_p);
  out->step_count = skred_pattern_step_count(phys_p);
  out->pointer = seq_pointer[phys_p];
  out->modulo = skred_pattern_modulo(phys_p);
  out->rate = seq_pattern_rate_get(phys_p);
  out->hz = seq_pattern_hz_get(phys_p);
  const char *title = skred_pattern_title(phys_p);
  if (title) snprintf(out->title, sizeof(out->title), "%s", title);
  return 0;
}

int skred_container_pattern_step(int ctr_id, int virt_p, int step, char *buf, int buf_size) {
  int phys_p = sk_container_xlat_pattern(ctr_id, virt_p);
  if (phys_p < 0) return -1;
  return skred_pattern_get_step(phys_p, step, buf, buf_size);
}

int skred_container_create(int id, int voices, int patterns, const char *name) {
  return sk_container_alloc(id, voices, patterns, name);
}

int skred_container_unload(int id) {
  return sk_container_free(id);
}

int skred_container_cue_scene(int ctr_id, int virt_scene, int immediate) {
  if (!sk_container_get(ctr_id)) return -1;
  if (immediate) seq_scene_now_ctr(ctr_id, virt_scene);
  else seq_scene_cue_ctr(ctr_id, virt_scene);
  return 0;
}

int skred_container_cue_pattern(int ctr_id, int virt_p, int state) {
  int phys_p = sk_container_xlat_pattern(ctr_id, virt_p);
  if (phys_p < 0 || phys_p >= PATTERNS_MAX) return -1;
  seq_state_set(phys_p, state);
  return 0;
}

int skred_container_set_gain(int ctr_id, float gain_db) {
  return sk_container_set_gain(ctr_id, gain_db);
}

int skred_container_set_mute(int ctr_id, int muted) {
  return sk_container_set_mute(ctr_id, muted);
}

int skred_container_set_rate(int ctr_id, float scale) {
  return sk_container_set_rate_scale(ctr_id, scale);
}

int skred_container_set_track(int ctr_id, int track_id) {
  return sk_container_set_track(ctr_id, track_id);
}

int skred_song_cue(int step, int immediate) {
  if (immediate) seq_song_now(step);
  else seq_song_cue(step);
  return 0;
}

void skred_song_stop(void) {
  seq_song_stop();
}

int skred_song_active(void) {
  return seq_song_active_get();
}

int skred_song_step_defined(int step) {
  if (step < 0 || step >= SK_SONG_STEPS_MAX) return 0;
  for (int c = 0; c < SK_SONG_CTRS_MAX; c++) {
    if (seq_song_step_scene_get(step, c) >= 0) return 1;
  }
  return 0;
}

int skred_pattern_edit_begin(int ctr_id, int virt_p) {
  int phys_p = sk_container_xlat_pattern(ctr_id, virt_p);
  if (phys_p < 0 || phys_p >= PATTERNS_MAX) return -1;
  return phys_p;
}

int skred_pattern_edit_step(int ctr_id, int virt_p, int step, const char *text) {
  const sk_container_t *c = (ctr_id >= 0) ? sk_container_get(ctr_id) : NULL;
  if (ctr_id >= 0 && !c) return -1;
  int phys_p = sk_container_xlat_pattern(ctr_id, virt_p);
  if (phys_p < 0 || phys_p >= PATTERNS_MAX) return -1;
  if (step < 0 || !text) return -1;
  const char *src = text;
  while (*src == ' ' || *src == '\t' || *src == '\r' || *src == '\n') src++;
  int is_empty = (src[0] == '\0');
  int is_ctrl = (!is_empty && src[0] == '-');
  event_program_t prog = {0};
  if (!is_empty && !is_ctrl) {
    if (skode_compile_program_ctr(src, &prog, c ? c->vocab : NULL,
            ctr_id, c ? c->generation : 0) != SKODE_COMPILE_OK) {
      return -1;
    }
  }
  return seq_step_set(phys_p, step, is_empty ? "" : src,
                      (is_empty || is_ctrl) ? NULL : &prog);
}

int skred_pattern_edit_commit(int ctr_id, int virt_p) {
  int phys_p = sk_container_xlat_pattern(ctr_id, virt_p);
  if (phys_p < 0 || phys_p >= PATTERNS_MAX) return -1;
  return 0;
}

int skred_pattern_edit_abort(int ctr_id, int virt_p) {
  int phys_p = sk_container_xlat_pattern(ctr_id, virt_p);
  if (phys_p < 0 || phys_p >= PATTERNS_MAX) return -1;
  return 0;
}

int skred_pattern_set_length(int ctr_id, int virt_p, int len) {
  int phys_p = sk_container_xlat_pattern(ctr_id, virt_p);
  if (phys_p < 0 || phys_p >= PATTERNS_MAX || len < 0) return -1;
  seq_pattern_length_set(phys_p, len);
  return 0;
}

int skred_pattern_delete_step(int ctr_id, int virt_p, int step) {
  int phys_p = sk_container_xlat_pattern(ctr_id, virt_p);
  if (phys_p < 0 || phys_p >= PATTERNS_MAX) return -1;
  return seq_step_delete(phys_p, step);
}

int skred_pattern_insert_step(int ctr_id, int virt_p, int step, const char *text) {
  const sk_container_t *c = (ctr_id >= 0) ? sk_container_get(ctr_id) : NULL;
  if (ctr_id >= 0 && !c) return -1;
  int phys_p = sk_container_xlat_pattern(ctr_id, virt_p);
  if (phys_p < 0 || phys_p >= PATTERNS_MAX || step < 0) return -1;
  const char *src = text ? text : "";
  while (*src == ' ' || *src == '\t' || *src == '\r' || *src == '\n') src++;
  int is_empty = (src[0] == '\0');
  int is_ctrl = (!is_empty && src[0] == '-');
  event_program_t prog = {0};
  if (!is_empty && !is_ctrl) {
    if (skode_compile_program_ctr(src, &prog, c ? c->vocab : NULL,
            ctr_id, c ? c->generation : 0) != SKODE_COMPILE_OK) {
      return -1;
    }
  }
  return seq_step_insert(phys_p, step, is_empty ? "" : src,
                         (is_empty || is_ctrl) ? NULL : &prog);
}

static atomic_uint64_t perf_callbacks;
static atomic_uint64_t perf_frames;
static atomic_uint64_t perf_callback_ns_total;
static atomic_uint64_t perf_callback_ns_last;
static atomic_uint64_t perf_callback_ns_worst;
static atomic_uint64_t perf_callback_budget_ns_total;
static atomic_uint64_t perf_callback_budget_ns_last;
static atomic_uint64_t perf_callback_budget_ns_worst;
static atomic_uint64_t perf_callback_overruns;
static atomic_uint64_t perf_load_ppm = 0;            /* EMA load, millionths */
static atomic_uint64_t perf_overload_trips = 0;
static atomic_uint64_t perf_overload_thr_ppm = 900000; /* default 0.90 */
static atomic_uint64_t perf_overload_blocks = 8;
static uint64_t perf_overload_run = 0;               /* audio thread only */
static skred_overload_hook_t perf_overload_hook = NULL;

float skred_render_load(void) {
  return (float)atomic_load_uint64(&perf_load_ppm) / 1e6f;
}
uint64_t skred_overload_trips(void) {
  return atomic_load_uint64(&perf_overload_trips);
}
void skred_overload_config(float threshold, int blocks) {
  atomic_store_uint64(&perf_overload_thr_ppm,
    threshold > 0.0f ? (uint64_t)(threshold * 1e6f) : 0);
  atomic_store_uint64(&perf_overload_blocks, blocks > 0 ? (uint64_t)blocks : 1);
}
void skred_overload_hook_set(skred_overload_hook_t hook) {
  perf_overload_hook = hook;
}
static atomic_uint64_t perf_callback_late_starts;
static atomic_uint64_t perf_callback_late_ns_worst;
static atomic_uint64_t perf_output_discontinuities;
static atomic_uint64_t perf_output_clipped_samples;
static atomic_uint64_t perf_output_nonfinite_samples;
static atomic_uint64_t perf_device_reroutes;
static atomic_uint64_t perf_device_interruptions;
static atomic_uint64_t perf_callback_begin_ns;
static atomic_uint64_t perf_callback_expected_ns;
static atomic_uint64_t perf_callback_frames_last;
static atomic_uint64_t perf_callback_frames_worst;
static char perf_status[1024];
static char thread_status[4096];

void skred_performance_reset(void) {
  atomic_store_uint64(&perf_callbacks, 0);
  atomic_store_uint64(&perf_frames, 0);
  atomic_store_uint64(&perf_callback_ns_total, 0);
  atomic_store_uint64(&perf_callback_ns_last, 0);
  atomic_store_uint64(&perf_load_ppm, 0);
  atomic_store_uint64(&perf_overload_trips, 0);
  atomic_store_uint64(&perf_callback_ns_worst, 0);
  atomic_store_uint64(&perf_callback_budget_ns_total, 0);
  atomic_store_uint64(&perf_callback_budget_ns_last, 0);
  atomic_store_uint64(&perf_callback_budget_ns_worst, 0);
  atomic_store_uint64(&perf_callback_overruns, 0);
  atomic_store_uint64(&perf_callback_late_starts, 0);
  atomic_store_uint64(&perf_callback_late_ns_worst, 0);
  atomic_store_uint64(&perf_output_discontinuities, 0);
  atomic_store_uint64(&perf_output_clipped_samples, 0);
  atomic_store_uint64(&perf_output_nonfinite_samples, 0);
  atomic_store_uint64(&perf_device_reroutes, 0);
  atomic_store_uint64(&perf_device_interruptions, 0);
  atomic_store_uint64(&perf_callback_begin_ns, 0);
  atomic_store_uint64(&perf_callback_expected_ns, 0);
  atomic_store_uint64(&perf_callback_frames_last, 0);
  atomic_store_uint64(&perf_callback_frames_worst, 0);
}

int skred_performance_metrics(skred_performance_metrics_t *out) {
  if (!out) return -1;
  out->callbacks = atomic_load_uint64(&perf_callbacks);
  out->frames = atomic_load_uint64(&perf_frames);
  out->sample_count = SAMPLE_COUNT_GET();
  out->callback_ns_total = atomic_load_uint64(&perf_callback_ns_total);
  out->callback_ns_last = atomic_load_uint64(&perf_callback_ns_last);
  out->callback_ns_worst = atomic_load_uint64(&perf_callback_ns_worst);
  out->callback_budget_ns_total =
    atomic_load_uint64(&perf_callback_budget_ns_total);
  out->callback_budget_ns_last =
    atomic_load_uint64(&perf_callback_budget_ns_last);
  out->callback_budget_ns_worst =
    atomic_load_uint64(&perf_callback_budget_ns_worst);
  out->callback_overruns = atomic_load_uint64(&perf_callback_overruns);
  out->callback_late_starts = atomic_load_uint64(&perf_callback_late_starts);
  out->callback_late_ns_worst = atomic_load_uint64(&perf_callback_late_ns_worst);
  out->output_discontinuities = atomic_load_uint64(&perf_output_discontinuities);
  out->output_clipped_samples = atomic_load_uint64(&perf_output_clipped_samples);
  out->output_nonfinite_samples = atomic_load_uint64(&perf_output_nonfinite_samples);
  out->device_reroutes = atomic_load_uint64(&perf_device_reroutes);
  out->device_interruptions = atomic_load_uint64(&perf_device_interruptions);
  out->callback_frames_last =
    (uint32_t)atomic_load_uint64(&perf_callback_frames_last);
  out->callback_frames_worst =
    (uint32_t)atomic_load_uint64(&perf_callback_frames_worst);
  return 0;
}

char *skred_performance_status(void) {
  skred_performance_metrics_t m;
  skred_performance_metrics(&m);
  double avg_ms = m.callbacks
    ? (double)m.callback_ns_total / (double)m.callbacks / 1000000.0 : 0.0;
  double last_ms = (double)m.callback_ns_last / 1000000.0;
  double worst_ms = (double)m.callback_ns_worst / 1000000.0;
  double budget_ms = (double)m.callback_budget_ns_last / 1000000.0;
  double worst_budget_ms = (double)m.callback_budget_ns_worst / 1000000.0;
  double avg_load = m.callback_budget_ns_total
    ? (double)m.callback_ns_total / (double)m.callback_budget_ns_total * 100.0
    : 0.0;
  double last_load = m.callback_budget_ns_last
    ? (double)m.callback_ns_last / (double)m.callback_budget_ns_last * 100.0
    : 0.0;
  double worst_load = m.callback_budget_ns_worst
    ? (double)m.callback_ns_worst / (double)m.callback_budget_ns_worst * 100.0
    : 0.0;
  snprintf(perf_status, sizeof(perf_status),
           "perf:\n"
           "  callbacks: %llu frames: %llu samples: %llu overruns: %llu\n"
           "  callback-ms: last %.3f avg %.3f worst %.3f budget %.3f worst-budget %.3f\n"
           "  callback-load: last %.1f%% avg %.1f%% worst %.1f%%\n"
           "  suspected-glitches: late-starts %llu worst-late-ms %.3f discontinuities %llu\n"
           "  output: clipped-samples %llu nonfinite-samples %llu reroutes %llu interruptions %llu\n"
           "  callback-frames: last %u worst %u",
           (unsigned long long)m.callbacks,
           (unsigned long long)m.frames,
           (unsigned long long)m.sample_count,
           (unsigned long long)m.callback_overruns,
           last_ms, avg_ms, worst_ms, budget_ms, worst_budget_ms,
           last_load, avg_load, worst_load,
           (unsigned long long)m.callback_late_starts,
           (double)m.callback_late_ns_worst / 1000000.0,
           (unsigned long long)m.output_discontinuities,
           (unsigned long long)m.output_clipped_samples,
           (unsigned long long)m.output_nonfinite_samples,
           (unsigned long long)m.device_reroutes,
           (unsigned long long)m.device_interruptions,
           m.callback_frames_last, m.callback_frames_worst);
  return perf_status;
}

static const char *skred_recorder_state_name(int state) {
  switch (state) {
    case RECORDER_STOPPED: return "stopped";
    case RECORDER_RECORDING: return "recording";
    case RECORDER_STOPPING: return "stopping";
    case RECORDER_ERROR: return "error";
    default: return "unavailable";
  }
}

char *skred_thread_status(void) {
  skred_performance_metrics_t m;
  skred_performance_metrics(&m);
  double last_load = m.callback_budget_ns_last
    ? (double)m.callback_ns_last / (double)m.callback_budget_ns_last * 100.0
    : 0.0;
  double avg_load = m.callback_budget_ns_total
    ? (double)m.callback_ns_total / (double)m.callback_budget_ns_total * 100.0
    : 0.0;
  double worst_load = m.callback_budget_ns_worst
    ? (double)m.callback_ns_worst / (double)m.callback_budget_ns_worst * 100.0
    : 0.0;
  uint64_t dispatch_pumps = atomic_load_uint64(&control_dispatch_pumps);
  uint64_t dispatch_last_ns =
    atomic_load_uint64(&control_dispatch_ns_last);
  uint64_t dispatch_total_ns =
    atomic_load_uint64(&control_dispatch_ns_total);
  uint64_t dispatch_worst_ns =
    atomic_load_uint64(&control_dispatch_ns_worst);
  double dispatch_last_ms = (double)dispatch_last_ns / 1000000.0;
  double dispatch_avg_ms = dispatch_pumps
    ? (double)dispatch_total_ns / (double)dispatch_pumps / 1000000.0 : 0.0;
  double dispatch_worst_ms = (double)dispatch_worst_ns / 1000000.0;
  char *ptr = thread_status;
  size_t left = sizeof(thread_status);
  int written = snprintf(ptr, left,
    "# threads:\n"
    "#   audio: %s callbacks:%llu load:last %.1f%% avg %.1f%% worst %.1f%% overruns:%llu\n"
    "#   control-ce: %s enabled:%d wakes:%llu pumps:%llu events:%llu commands:%llu dispatch-ms:last %.3f avg %.3f worst %.3f dropped:%llu",
    skred_audio_running() ? "running" : "stopped",
    (unsigned long long)m.callbacks,
    last_load, avg_load, worst_load,
    (unsigned long long)m.callback_overruns,
    skred_control_dispatch_running() ? "running" : "stopped",
    skred_control_response_enabled(),
    (unsigned long long)atomic_load_uint64(&control_dispatch_wakes),
    (unsigned long long)dispatch_pumps,
    (unsigned long long)atomic_load_uint64(&control_dispatch_events),
    (unsigned long long)atomic_load_uint64(&control_dispatch_commands),
    dispatch_last_ms, dispatch_avg_ms, dispatch_worst_ms,
    (unsigned long long)skred_control_event_dropped());
  if (written < 0) {
    thread_status[0] = '\0';
    return thread_status;
  }
  if ((size_t)written >= left) return thread_status;
  ptr += written;
  left -= (size_t)written;

  written = snprintf(ptr, left,
    "\n#   %s",
    skred_midi_status());
  if (written < 0) return thread_status;
  if ((size_t)written >= left) return thread_status;
  ptr += written;
  left -= (size_t)written;

  #ifdef UDP
  skred_udp_metrics_t udp;
  if (udp_metrics(&udp) == 0) {
    written = snprintf(ptr, left,
      "\n#   udp: %s port:%d packets:%llu commands:%llu errors:%llu",
      udp.running ? "running" : (udp.port > 0 ? "stopped" : "off"),
      udp.port,
      (unsigned long long)udp.packets,
      (unsigned long long)udp.commands,
      (unsigned long long)udp.errors);
    if (written < 0) return thread_status;
    if ((size_t)written >= left) return thread_status;
    ptr += written;
    left -= (size_t)written;
  }
  #else
  written = snprintf(ptr, left, "\n#   udp: unavailable");
  if (written < 0) return thread_status;
  if ((size_t)written >= left) return thread_status;
  ptr += written;
  left -= (size_t)written;
  #endif

  int recorder = recorder_state();
  written = snprintf(ptr, left,
    "\n#   recorder: %s frames:%llu dropped:%llu",
    skred_recorder_state_name(recorder),
    (unsigned long long)recorder_frames_written(),
    (unsigned long long)recorder_dropped_frames());
  if (written < 0) return thread_status;
  if ((size_t)written >= left) return thread_status;
  ptr += written;
  left -= (size_t)written;

  #ifdef SCOPE
  skred_scope_status_t scope;
  scope_ipc_status(&scope);
  written = snprintf(ptr, left,
    "\n#   scope: %s name:%s write-frame:%llu capacity:%u",
    scope.active ? "active" : "inactive",
    scope.name,
    (unsigned long long)scope.write_frame,
    scope.capacity_frames);
  if (written < 0) return thread_status;
  if ((size_t)written >= left) return thread_status;
  ptr += written;
  left -= (size_t)written;
  #else
  written = snprintf(ptr, left, "\n#   scope: unavailable");
  if (written < 0) return thread_status;
  if ((size_t)written >= left) return thread_status;
  ptr += written;
  left -= (size_t)written;
  #endif

  snprintf(ptr, left, "\n");
  return thread_status;
}

static struct timespec perf_callback_begin(ma_device *device,
    ma_uint32 frame_count) {
  struct timespec start;
  clock_gettime(BENCH_CLOCK, &start);
  uint64_t now_ns = (uint64_t)start.tv_sec * 1000000000ULL +
                    (uint64_t)start.tv_nsec;
  uint64_t previous_ns = atomic_load_uint64(&perf_callback_begin_ns);
  uint64_t expected_ns = atomic_load_uint64(&perf_callback_expected_ns);
  if (previous_ns && expected_ns && now_ns > previous_ns) {
    uint64_t interval_ns = now_ns - previous_ns;
    uint64_t tolerance_ns = expected_ns / 2;
    if (tolerance_ns < 1000000ULL) tolerance_ns = 1000000ULL;
    if (interval_ns > expected_ns + tolerance_ns) {
      uint64_t late_ns = interval_ns - expected_ns;
      uint64_t worst_ns = atomic_load_uint64(&perf_callback_late_ns_worst);
      atomic_fetch_add_uint64(&perf_callback_late_starts, 1);
      if (late_ns > worst_ns)
        atomic_store_uint64(&perf_callback_late_ns_worst, late_ns);
    }
  }
  uint32_t sample_rate = device && device->sampleRate
    ? device->sampleRate : (uint32_t)MAIN_SAMPLE_RATE;
  uint64_t next_expected_ns = sample_rate
    ? ((uint64_t)frame_count * 1000000000ULL) / sample_rate : 0;
  atomic_store_uint64(&perf_callback_begin_ns, now_ns);
  atomic_store_uint64(&perf_callback_expected_ns, next_expected_ns);
  return start;
}

static void perf_inspect_output(float *output, ma_uint32 frame_count,
    ma_uint32 channels) {
  static float previous[2];
  static int previous_valid = 0;
  if (!output || frame_count == 0 || channels == 0) return;

  int discontinuity = 0;
  ma_uint32 inspected_channels = channels < 2 ? channels : 2;
  if (previous_valid) {
    for (ma_uint32 channel = 0; channel < inspected_channels; channel++) {
      float first = output[channel];
      if (isfinite(first) && fabsf(first - previous[channel]) > 0.5f)
        discontinuity = 1;
    }
  }

  uint64_t clipped = 0;
  uint64_t nonfinite = 0;
  size_t samples = (size_t)frame_count * channels;
  for (size_t i = 0; i < samples; i++) {
    if (!isfinite(output[i])) {
      output[i] = 0.0f;
      nonfinite++;
    } else if (fabsf(output[i]) > 1.0f) {
      clipped++;
    }
  }
  size_t last = (size_t)(frame_count - 1) * channels;
  for (ma_uint32 channel = 0; channel < inspected_channels; channel++)
    previous[channel] = output[last + channel];
  previous_valid = 1;

  if (discontinuity) atomic_fetch_add_uint64(&perf_output_discontinuities, 1);
  if (clipped) atomic_fetch_add_uint64(&perf_output_clipped_samples, clipped);
  if (nonfinite)
    atomic_fetch_add_uint64(&perf_output_nonfinite_samples, nonfinite);
}

static void perf_callback_end(const struct timespec *start,
    ma_device *device, ma_uint32 frame_count) {
  struct timespec end;
  clock_gettime(BENCH_CLOCK, &end);
  uint64_t elapsed_ns = (uint64_t)ts_diff_ns(start, &end);
  uint32_t sample_rate = device && device->sampleRate
    ? device->sampleRate : (uint32_t)MAIN_SAMPLE_RATE;
  uint64_t budget_ns = sample_rate
    ? ((uint64_t)frame_count * 1000000000ULL) / sample_rate : 0;
  uint64_t worst_ns = atomic_load_uint64(&perf_callback_ns_worst);

  atomic_fetch_add_uint64(&perf_callbacks, 1);
  atomic_fetch_add_uint64(&perf_frames, frame_count);
  atomic_fetch_add_uint64(&perf_callback_ns_total, elapsed_ns);
  atomic_fetch_add_uint64(&perf_callback_budget_ns_total, budget_ns);
  atomic_store_uint64(&perf_callback_ns_last, elapsed_ns);
  atomic_store_uint64(&perf_callback_budget_ns_last, budget_ns);
  atomic_store_uint64(&perf_callback_frames_last, frame_count);
  if (elapsed_ns > worst_ns) {
    atomic_store_uint64(&perf_callback_ns_worst, elapsed_ns);
    atomic_store_uint64(&perf_callback_budget_ns_worst, budget_ns);
    atomic_store_uint64(&perf_callback_frames_worst, frame_count);
  } else if (worst_ns > 0) {
    uint64_t decayed_worst = worst_ns - (worst_ns >> 10);
    if (decayed_worst < elapsed_ns) decayed_worst = elapsed_ns;
    atomic_store_uint64(&perf_callback_ns_worst, decayed_worst);
  }
  if (budget_ns > 0 && elapsed_ns > budget_ns)
    atomic_fetch_add_uint64(&perf_callback_overruns, 1);

  if (budget_ns > 0) {
    uint64_t ppm = (elapsed_ns * 1000000ULL) / budget_ns;
    uint64_t prev = atomic_load_uint64(&perf_load_ppm);
    /* EMA, alpha = 1/16; seed with first sample */
    atomic_store_uint64(&perf_load_ppm, prev ? prev - (prev >> 4) + (ppm >> 4) : ppm);
    uint64_t thr = atomic_load_uint64(&perf_overload_thr_ppm);
    if (thr && ppm > thr) {
      if (++perf_overload_run == atomic_load_uint64(&perf_overload_blocks)) {
        atomic_fetch_add_uint64(&perf_overload_trips, 1);
        if (perf_overload_hook)
          perf_overload_hook((float)ppm / 1e6f);
      }
    } else {
      perf_overload_run = 0;
    }
  }
}

static int skred_env_enabled(const char *name) {
  const char *value = getenv(name);
  return value && value[0] && strcmp(value, "0") != 0;
}

static void skred_startup_trace(const char *phase) {
  if (skred_env_enabled("SKRED_TRACE_STARTUP"))
    fprintf(stderr, "# startup: %s\n", phase);
}

static int pattern_voice[PATTERNS_MAX];
static int pattern_voice_generation[PATTERNS_MAX];

static void event_cb(const event_t *event) {
  static skode_t w;
  static int event_w_ready = 0;
  if (!event_w_ready) {
    skode_init(&w);
    event_w_ready = 1;
  }
  skode_execute_event(event, &w);
}
static skred_bundle_player_t *s_api_bundle_player = NULL;
static int s_api_bundle_active = 0;

int skred_bundle_load_file(const char *path) {
  if (!path || !path[0]) return -1;
  FILE *f = fopen(path, "rb");
  if (!f) return -1;
  fseek(f, 0, SEEK_END);
  long sz = ftell(f);
  fseek(f, 0, SEEK_SET);
  if (sz <= 0 || sz > 64L * 1024L * 1024L) { fclose(f); return -1; }
  uint8_t *buf = (uint8_t *)malloc((size_t)sz);
  if (!buf || fread(buf, 1, (size_t)sz, f) != (size_t)sz) {
    fclose(f);
    free(buf);
    return -1;
  }
  fclose(f);
  if (!s_api_bundle_player) {
    s_api_bundle_player = skred_bundle_player_create(NULL);
  }
  if (!s_api_bundle_player) {
    free(buf);
    return -1;
  }
  int rc = skred_bundle_load(s_api_bundle_player, buf, (size_t)sz);
  free(buf);
  s_api_bundle_active = (rc == 0) ? 1 : 0;
  return rc;
}

static int api_ctr_xlat_voice(void *u, int v) { return sk_container_xlat_voice((int)(intptr_t)u, v); }
static int api_ctr_xlat_wave(void *u, int w) { return sk_container_xlat_wave((int)(intptr_t)u, w); }
static int api_ctr_xlat_pattern(void *u, int p) { return sk_container_xlat_pattern((int)(intptr_t)u, p); }
static int api_ctr_xlat_scene(void *u, int s, int a) { return sk_container_xlat_scene((int)(intptr_t)u, s, a); }
static void api_ctr_scene_now(void *u, int s) { seq_scene_now_ctr((int)(intptr_t)u, s); }

int skred_bundle_load_into_container(int ctr_id, const uint8_t *data, size_t len) {
  if (!data || len < 8 || ctr_id < 0) return -1;
  if (!s_api_bundle_player) {
    s_api_bundle_player = skred_bundle_player_create(NULL);
  }
  if (!s_api_bundle_player) return -1;
  skb_remap_t rm = {
    .user = (void *)(intptr_t)ctr_id,
    .voice = api_ctr_xlat_voice,
    .wave = api_ctr_xlat_wave,
    .pattern = api_ctr_xlat_pattern,
    .scene = api_ctr_xlat_scene,
    .scene_now = api_ctr_scene_now,
    .skip_global_transport = 1,
    .skip_global_fx = 1,
  };
  int rc = skred_bundle_load_ex(s_api_bundle_player, data, len, &rm);
  if (rc == 0) s_api_bundle_active = 1;
  return rc;
}

static void pattern_cb(int pattern, int step, const event_program_t *program) {
  if (pattern < 0 || pattern >= PATTERNS_MAX) return;
  if (s_api_bundle_active && s_api_bundle_player && (!program || program->count == 0)) {
    skred_bundle_exec_step(s_api_bundle_player, pattern, step, program);
    return;
  }
  int generation = seq_pattern_generation(pattern);
  if (pattern_voice_generation[pattern] != generation) {
    int owner = sk_container_owner_pattern(pattern);
    int def_v = (owner >= 0) ? sk_container_xlat_voice(owner, 0) : 0;
    pattern_voice[pattern] = (def_v >= 0) ? def_v : 0;
    pattern_voice_generation[pattern] = generation;
  }
  skode_execute_program_state(program, &pattern_voice[pattern],
    SAMPLE_COUNT_GET(), -1, pattern, step);
}

static uint64_t s_silence_target_frames = 0;
static uint64_t s_silence_run_frames = 0;
static float    s_silence_threshold_lin = 0.0f;
static atomic_int_t s_silence_triggered = 0;

void skred_set_quit_on_silence(double seconds, double db_threshold) {
    if (seconds <= 0.0) {
        s_silence_target_frames = 0;
        s_silence_run_frames = 0;
        atomic_store_int(&s_silence_triggered, 0);
        return;
    }
    int sr = synth_sample_rate_get();
    if (sr <= 0) sr = SKRED_DEFAULT_SAMPLE_RATE;
    s_silence_threshold_lin = powf(10.0f, (float)db_threshold / 20.0f);
    s_silence_run_frames = 0;
    s_silence_target_frames = (uint64_t)(seconds * (double)sr);
    if (s_silence_target_frames == 0) s_silence_target_frames = 1;
    atomic_store_int(&s_silence_triggered, 0);
}

int skred_silence_triggered(void) {
    return atomic_load_int(&s_silence_triggered);
}

static void skred_silence_observe(const float *buf, int frames, int channels) {
    if (s_silence_target_frames == 0 || !buf || frames <= 0 || channels <= 0) return;
    if (atomic_load_int(&s_silence_triggered)) return;
    float thr = s_silence_threshold_lin;
    int total = frames * channels;
    int silent = 1;
    for (int i = 0; i < total; i++) {
        if (fabsf(buf[i]) > thr) {
            silent = 0;
            break;
        }
    }
    if (silent) {
        s_silence_run_frames += (uint64_t)frames;
        if (s_silence_run_frames >= s_silence_target_frames) {
            atomic_store_int(&s_silence_triggered, 1);
        }
    } else {
        s_silence_run_frames = 0;
    }
}

#ifdef SKRED_USE_MA_ENGINE
static ma_engine synth_engine;
static const float* current_capture_input = NULL;

typedef struct {
    ma_data_source_base base;
} skred_ma_data_source;

static ma_result skred_ma_data_source_read(ma_data_source* pDataSource, void* pFramesOut, ma_uint64 frameCount, ma_uint64* pFramesRead)
{
    (void)pDataSource;
    
    synth_capture(&skred_global_engine, (float *)pFramesOut, (float *)current_capture_input, (int)frameCount,
                  AUDIO_CHANNELS, current_capture_input ? AUDIO_CHANNELS : 0, NULL);
    skred_silence_observe((const float *)pFramesOut, (int)frameCount, AUDIO_CHANNELS);

    if (pFramesRead) *pFramesRead = frameCount;
    return MA_SUCCESS;
}

static ma_result skred_ma_data_source_get_data_format(ma_data_source* pDataSource, ma_format* pFormat, ma_uint32* pChannels, ma_uint32* pSampleRate, ma_channel* pChannelMap, size_t channelMapCapacity)
{
    (void)pDataSource;
    (void)pChannelMap;
    (void)channelMapCapacity;
    if (pFormat) *pFormat = ma_format_f32;
    if (pChannels) *pChannels = 2;
    if (pSampleRate) *pSampleRate = synth_sample_rate_get();
    return MA_SUCCESS;
}

static ma_data_source_vtable skred_ma_data_source_vtable = {
    skred_ma_data_source_read,
    NULL,
    skred_ma_data_source_get_data_format,
    NULL,
    NULL,
    NULL,
    0
};

static skred_ma_data_source synth_data_source;
#endif

static void api_on_clock_segment(void *user, const float *segment_output,
                                 int segment_frames, int out_channels) {
  (void)user;
  skred_silence_observe(segment_output, segment_frames, out_channels);
}

static void internal_synth_process(float* output, const float* input, int frame_count, int out_channels, int in_channels, void* userData) {
  (void)userData;
  synth_record_bus_t *capture_bus = NULL;
  synth_record_bus_t *record_bus = recorder_begin_block((int)frame_count);
  if (record_bus) capture_bus = record_bus;
  #ifdef SCOPE
  synth_record_bus_t *scope_bus = scope_ipc_begin_block((int)frame_count);
  if (!capture_bus && scope_bus) capture_bus = scope_bus;
  #endif
  skred_clock_process_block_host(NULL, event_cb, pattern_cb, &skred_global_engine,
                                 output, input, (int)frame_count, out_channels, in_channels,
                                 capture_bus ? capture_bus->frames : NULL,
                                 capture_bus ? capture_bus->channels : 0,
                                 capture_bus, api_on_clock_segment, NULL);
  #ifdef SCOPE
  if (scope_bus && capture_bus)
    scope_ipc_publish(capture_bus->frames, (int)frame_count);
  #endif
  recorder_end_block((int)frame_count);
}

static void synth_callback(ma_device* pDevice, void* output, const void* input, ma_uint32 frame_count) {
  static int thread_named = 0;
  if (!thread_named) {
    thread_named = 1;
    sk_thread_set_name("sk3:audio");
  }
  struct timespec perf_start = perf_callback_begin(pDevice, frame_count);
  static int traced_callback = 0;
  if (!traced_callback && skred_env_enabled("SKRED_TRACE_CALLBACK")) {
    traced_callback = 1;
    fprintf(stderr, "# callback: frames=%u playback_channels=%u capture_channels=%u input=%s\n",
            frame_count, pDevice->playback.channels, pDevice->capture.channels,
            input ? "yes" : "no");
  }

  internal_synth_process((float*)output, (const float*)input, (int)frame_count, 
                         (int)pDevice->playback.channels, (int)pDevice->capture.channels, 
                         pDevice->pUserData);

#ifdef SKRED_USE_MA_ENGINE
  /* Option 3 test: tick the engine into a scratch buffer so we can measure its overhead without destroying our duplex output. */
  float scratch[8192];
  if (frame_count * pDevice->playback.channels <= 8192) {
      ma_engine_read_pcm_frames(&synth_engine, scratch, frame_count, NULL);
  }
#endif

  recorder_end_block((int)frame_count);
  perf_inspect_output((float *)output, frame_count, pDevice->playback.channels);
  perf_callback_end(&perf_start, pDevice, frame_count);
}

// Audio context and device state
static ma_context synth_context;
static int context_initialized = 0;
static ma_device synth_device;
static int device_initialized = 0;
static int engine_started = 0;

#ifdef UDP
static int udp_port = 60440;
#endif

static int ensure_context_initialized(void) {
    if (!context_initialized) {
        if (ma_context_init(NULL, 0, NULL, &synth_context) == MA_SUCCESS) {
            context_initialized = 1;
        } else {
            return -1;
        }
    }
    return 0;
}

#define SKRED_AUDIO_DEVICE_MAX 64
#define SKRED_AUDIO_NAME_MAX 256
#define SKRED_AUDIO_MESSAGE_MAX 32768
#define SKRED_AUDIO_DEFAULT (-1)
#define SKRED_AUDIO_OFF (-2)

typedef struct {
  ma_device_id id;
  int is_default;
  ma_uint32 native_data_format_count;
  ma_uint32 preferred_channels;
  ma_uint32 preferred_sample_rate;
  char name[SKRED_AUDIO_NAME_MAX];
  char formats[512];
} skred_audio_device_t;

typedef struct {
  int mode;
  ma_device_id id;
  char name[SKRED_AUDIO_NAME_MAX];
} skred_audio_selection_t;

static skred_audio_device_t indev[SKRED_AUDIO_DEVICE_MAX];
static skred_audio_device_t outdev[SKRED_AUDIO_DEVICE_MAX];
static int n_indev = 0;
static int n_outdev = 0;
static skred_audio_selection_t selected_input = {
  .mode = SKRED_AUDIO_OFF,
  .name = "off"
};
static skred_audio_selection_t selected_output = {
  .mode = SKRED_AUDIO_DEFAULT,
  .name = "default"
};
static char active_input[SKRED_AUDIO_NAME_MAX] = "off";
static char active_output[SKRED_AUDIO_NAME_MAX] = "stopped";
static char audio_status[2048];
static char audio_message[SKRED_AUDIO_MESSAGE_MAX];

static void audio_device_notification(const ma_device_notification *notification) {
  if (!notification) return;
  if (notification->type == ma_device_notification_type_rerouted)
    atomic_fetch_add_uint64(&perf_device_reroutes, 1);
  else if (notification->type == ma_device_notification_type_interruption_began)
    atomic_fetch_add_uint64(&perf_device_interruptions, 1);
}

static void audio_copy_name(char *dst, size_t dst_size, const char *src) {
  if (!dst || dst_size == 0) return;
  snprintf(dst, dst_size, "%s", src ? src : "");
}

static const char *audio_format_name(ma_format format) {
  switch (format) {
    case ma_format_unknown: return "any";
    case ma_format_u8: return "u8";
    case ma_format_s16: return "s16";
    case ma_format_s24: return "s24";
    case ma_format_s32: return "s32";
    case ma_format_f32: return "f32";
    default: return "?";
  }
}

static void audio_copy_device_info(skred_audio_device_t *dst,
    const ma_device_info *src) {
  if (!dst || !src) return;
  memset(dst, 0, sizeof(*dst));
  dst->id = src->id;
  dst->is_default = src->isDefault ? 1 : 0;
  dst->native_data_format_count = src->nativeDataFormatCount;
  audio_copy_name(dst->name, sizeof(dst->name), src->name);

  size_t used = 0;
  int count = src->nativeDataFormatCount > 64
    ? 64 : (int)src->nativeDataFormatCount;
  for (int i = 0; i < count && used < sizeof(dst->formats); i++) {
    ma_uint32 channels = src->nativeDataFormats[i].channels;
    ma_uint32 rate = src->nativeDataFormats[i].sampleRate;
    const char *format = audio_format_name(src->nativeDataFormats[i].format);
    if (dst->preferred_channels == 0 && channels != 0)
      dst->preferred_channels = channels;
    if (dst->preferred_sample_rate == 0 && rate != 0)
      dst->preferred_sample_rate = rate;

    int written = snprintf(dst->formats + used, sizeof(dst->formats) - used,
      "%s%s/%uch/%uHz",
      used ? " " : "", format, channels, rate);
    if (written < 0) break;
    if ((size_t)written >= sizeof(dst->formats) - used) {
      used = sizeof(dst->formats);
    } else {
      used += (size_t)written;
    }
  }
  if (dst->formats[0] == '\0')
    snprintf(dst->formats, sizeof(dst->formats), "unknown");
}

static void audio_list_device(char *dst, size_t dst_size, size_t *used,
    int index, const skred_audio_device_t *device) {
  if (!dst || !used || !device || *used >= dst_size) return;
  char channels[32];
  char rate[32];
  if (device->preferred_channels)
    snprintf(channels, sizeof(channels), "%u", device->preferred_channels);
  else
    snprintf(channels, sizeof(channels), "unknown");
  if (device->preferred_sample_rate)
    snprintf(rate, sizeof(rate), "%u", device->preferred_sample_rate);
  else
    snprintf(rate, sizeof(rate), "unknown");
  *used += (size_t)snprintf(dst + *used, dst_size - *used,
    "%d%s = %s\n"
    "  channels: %s rate: %s native-formats: %u %s\n",
    index,
    device->is_default ? "*" : "",
    device->name,
    channels,
    rate,
    device->native_data_format_count,
    device->formats);
}

int skred_audio_refresh(void) {
  ma_device_info *playback_infos = NULL;
  ma_device_info *capture_infos = NULL;
  ma_uint32 playback_count = 0;
  ma_uint32 capture_count = 0;
  if (ensure_context_initialized() != 0) return -1;
  if (ma_context_get_devices(&synth_context,
                             &playback_infos, &playback_count,
                             &capture_infos, &capture_count) != MA_SUCCESS) {
    return -1;
  }

  n_outdev = (playback_count > SKRED_AUDIO_DEVICE_MAX)
               ? SKRED_AUDIO_DEVICE_MAX : (int)playback_count;
  for (int i = 0; i < n_outdev; i++) {
    audio_copy_device_info(&outdev[i], &playback_infos[i]);
  }
  n_indev = (capture_count > SKRED_AUDIO_DEVICE_MAX)
              ? SKRED_AUDIO_DEVICE_MAX : (int)capture_count;
  for (int i = 0; i < n_indev; i++) {
    audio_copy_device_info(&indev[i], &capture_infos[i]);
  }
  return 0;
}

int skred_devices(int isCapture) {
  return isCapture ? n_indev : n_outdev;
}

int skred_device_idx(int isCapture, int idx) {
  int count = isCapture ? n_indev : n_outdev;
  return (idx >= 0 && idx < count) ? idx : -1;
}

char *skred_device_str(int isCapture, int idx) {
  int count = isCapture ? n_indev : n_outdev;
  if (idx < 0 || idx >= count) return "";
  return isCapture ? indev[idx].name : outdev[idx].name;
}

int skred_enumerate_devices(int isCapture) {
  if (skred_audio_refresh() != 0) return -1;
  return skred_devices(isCapture);
}

static int audio_init_selected_device(unsigned int sample_rate) {
  ma_device_type type = selected_input.mode == SKRED_AUDIO_OFF
                          ? ma_device_type_playback : ma_device_type_duplex;
  ma_device_config config = ma_device_config_init(type);
  if (selected_output.mode >= 0) {
    config.playback.pDeviceID = &selected_output.id;
  }
  if (selected_input.mode >= 0) {
    config.capture.pDeviceID = &selected_input.id;
  }
  config.playback.format = ma_format_f32;
  config.playback.channels = 0;
  config.capture.format = ma_format_f32;
  config.capture.channels = 0;
  config.sampleRate = sample_rate;
  config.dataCallback = synth_callback;
  config.notificationCallback = audio_device_notification;
  config.periodSizeInFrames = requested_synth_frames_per_callback;
  
  /* Disable miniaudio's internal ringbuffer. Skred can handle arbitrary frame counts, 
     so we can eliminate the intermediate buffer and drop latency significantly on all platforms. */
  config.noFixedSizedCallback = MA_TRUE;
  
  /* Force double-buffering (default is often 3) */
  config.periods = 2;
  
  config.performanceProfile = ma_performance_profile_low_latency;
  config.wasapi.usage = ma_wasapi_usage_pro_audio;
  
  /* Disable OS-level software resampling/format conversions which add hidden latency */
  config.alsa.noAutoFormat = MA_TRUE;
  config.alsa.noAutoChannels = MA_TRUE;
  config.alsa.noAutoResample = MA_TRUE;
  config.wasapi.noAutoConvertSRC = MA_TRUE;
  config.wasapi.noDefaultQualitySRC = MA_TRUE;

  config.pUserData = NULL;

  if (ma_device_init(&synth_context, &config, &synth_device) != MA_SUCCESS) {
    return -1;
  }
  device_initialized = 1;

#ifdef SKRED_USE_MA_ENGINE
  ma_engine_config engineConfig = ma_engine_config_init();
  engineConfig.noDevice = MA_TRUE;
  engineConfig.channels = synth_device.playback.channels;
  engineConfig.sampleRate = synth_device.sampleRate;
  if (ma_engine_init(&engineConfig, &synth_engine) != MA_SUCCESS) {
      ma_device_uninit(&synth_device);
      return -1;
  }
  
  ma_data_source_config sourceConfig = ma_data_source_config_init();
  sourceConfig.vtable = &skred_ma_data_source_vtable;
  if (ma_data_source_init(&sourceConfig, &synth_data_source.base) != MA_SUCCESS) {
      ma_engine_uninit(&synth_engine);
      ma_device_uninit(&synth_device);
      return -1;
  }
  // Currently the sound source is just standing by; we will need a ma_sound or node to connect it later
#endif

  ma_device_info info;
  if (ma_device_get_info(&synth_device, ma_device_type_playback, &info) == MA_SUCCESS) {
    audio_copy_name(active_output, sizeof(active_output), info.name);
  } else {
    audio_copy_name(active_output, sizeof(active_output), selected_output.name);
  }
  if (selected_input.mode != SKRED_AUDIO_OFF &&
      ma_device_get_info(&synth_device, ma_device_type_capture, &info) == MA_SUCCESS) {
    audio_copy_name(active_input, sizeof(active_input), info.name);
  } else {
    audio_copy_name(active_input, sizeof(active_input), selected_input.name);
  }
  return 0;
}

static int audio_start_selected_device(void) {
  if (!device_initialized) return -1;
  if (ma_device_start(&synth_device) != MA_SUCCESS) {
    ma_device_uninit(&synth_device);
    device_initialized = 0;
    audio_copy_name(active_output, sizeof(active_output), "stopped");
    audio_copy_name(active_input, sizeof(active_input), "stopped");
    return -1;
  }
  return 0;
}

int skred_audio_disconnect(void) {
  if (device_initialized) {
    ma_device_uninit(&synth_device);
    device_initialized = 0;
  }
  audio_copy_name(active_output, sizeof(active_output), "stopped");
  audio_copy_name(active_input, sizeof(active_input), "stopped");
  return 0;
}

int skred_audio_reconnect(void) {
  if (!engine_started) return 0;
  if (ensure_context_initialized() != 0) return -1;
  skred_audio_disconnect();
  if (audio_init_selected_device((unsigned int)MAIN_SAMPLE_RATE) != 0) return -1;
  return audio_start_selected_device();
}

int skred_audio_select(int is_capture, int selection) {
  skred_audio_device_t *devices = is_capture ? indev : outdev;
  int count = is_capture ? n_indev : n_outdev;
  skred_audio_selection_t *selected =
    is_capture ? &selected_input : &selected_output;
  skred_audio_selection_t previous = *selected;

  if (selection == SKRED_AUDIO_OFF && !is_capture) return -1;
  if (selection < SKRED_AUDIO_OFF || selection >= count) return -1;
  if (selection >= 0) {
    selected->mode = selection;
    selected->id = devices[selection].id;
    audio_copy_name(selected->name, sizeof(selected->name),
                    devices[selection].name);
  } else {
    selected->mode = selection;
    audio_copy_name(selected->name, sizeof(selected->name),
                    selection == SKRED_AUDIO_OFF ? "off" : "default");
  }
  if (skred_audio_reconnect() == 0) return 0;

  *selected = previous;
  skred_audio_reconnect();
  return -1;
}

int skred_audio_running(void) {
  return device_initialized && ma_device_is_started(&synth_device);
}

char *skred_audio_status(void) {
  int running = skred_audio_running();
  unsigned int output_channels = device_initialized ? synth_device.playback.channels : 0;
  unsigned int input_channels =
    (device_initialized && selected_input.mode != SKRED_AUDIO_OFF)
      ? synth_device.capture.channels : 0;
  unsigned int usable_input_channels = input_channels;
  if (usable_input_channels > WAVE_TABLE_CAPTURE_CHANNELS)
    usable_input_channels = WAVE_TABLE_CAPTURE_CHANNELS;
  unsigned int sample_rate = device_initialized
    ? synth_device.sampleRate : (unsigned int)synth_sample_rate_get();
  unsigned int period_frames = device_initialized
    ? synth_device.playback.internalPeriodSizeInFrames : 0;
  unsigned int periods = device_initialized
    ? synth_device.playback.internalPeriods : 0;
  unsigned int buffer_frames = period_frames * periods;
  double buffer_ms = sample_rate
    ? (double)buffer_frames * 1000.0 / (double)sample_rate : 0.0;
  unsigned int output_pairs = output_channels / AUDIO_CHANNELS;
  unsigned int skred_pairs = RECORD_TRACK_COUNT;
  unsigned int stem_pairs = output_pairs > 0 ? output_pairs - 1 : 0;
  if (stem_pairs > RECORD_TRACK_MAX) stem_pairs = RECORD_TRACK_MAX;
  snprintf(audio_status, sizeof(audio_status),
           "audio: %s\n"
           "out: [%s]\n"
           "  requested: [%s]\n"
           "  channels: %u pairs: %u"
           " skred-pairs: %u stem-pairs: %u"
           "\n"
           "in: [%s]\n"
           "  requested: [%s]\n"
           "  channels: %u\n"
           "  capture-waves: w7..w14 usable-channels: %u/%u\n"
           "rate: %u requested-callback-frames: %d\n"
           "device-buffer: period-frames %u periods %u total-frames %u %.3fms\n"
           "%s"
           "%s",
           running ? "running" : "stopped",
           active_output, selected_output.name,
           output_channels, output_pairs
           , skred_pairs, stem_pairs
           , active_input, selected_input.name,
           input_channels, usable_input_channels,
           (unsigned int)WAVE_TABLE_CAPTURE_CHANNELS,
           sample_rate, requested_synth_frames_per_callback,
           period_frames, periods, buffer_frames, buffer_ms,
           delay_status(),
           skred_performance_status());
  return audio_status;
}

char *skred_audio_message(void) {
  return audio_message;
}

static int audio_parse_selection(const char *arg, int is_capture, int *selection) {
  char *end = NULL;
  long value;
  if (!arg || arg[0] == '\0') return -1;
  if (strcmp(arg, "default") == 0) {
    *selection = SKRED_AUDIO_DEFAULT;
    return 0;
  }
  if (is_capture && strcmp(arg, "off") == 0) {
    *selection = SKRED_AUDIO_OFF;
    return 0;
  }
  value = strtol(arg, &end, 10);
  if (!end || end == arg || *end != '\0' || value < 0 || value > INT32_MAX) {
    return -1;
  }
  *selection = (int)value;
  return 0;
}

int skred_audio_command(const char *line) {
  char command[16] = {0};
  char argument[64] = {0};
  const char *p = line;
  int selection;
  int fields;
  audio_message[0] = '\0';
  if (!p) return 0;
  while (isspace((unsigned char)*p)) p++;
  fields = sscanf(p, "%15s %63s", command, argument);

  if (strcmp(command, "/als") == 0) {
    if (fields != 1) {
      snprintf(audio_message, sizeof(audio_message), "# usage: /als");
      return -1;
    }
    if (skred_audio_refresh() != 0) {
      snprintf(audio_message, sizeof(audio_message),
               "# audio device refresh failed");
      return -1;
    }
    size_t used = (size_t)snprintf(audio_message, sizeof(audio_message),
                                   "# output devices\n");
    for (int i = 0; i < n_outdev && used < sizeof(audio_message); i++) {
      audio_list_device(audio_message, sizeof(audio_message), &used,
                        i, &outdev[i]);
    }
    if (used < sizeof(audio_message)) {
      used += (size_t)snprintf(audio_message + used,
                               sizeof(audio_message) - used,
                               "# input devices\n");
    }
    for (int i = 0; i < n_indev && used < sizeof(audio_message); i++) {
      audio_list_device(audio_message, sizeof(audio_message), &used,
                        i, &indev[i]);
    }
    return 1;
  }

  if (strcmp(command, "/a?") == 0) {
    if (fields != 1) {
      snprintf(audio_message, sizeof(audio_message), "# usage: /a?");
      return -1;
    }
    snprintf(audio_message, sizeof(audio_message), "# %s",
             skred_audio_status());
    return 1;
  }

  if (strcmp(command, "/png") == 0) {
    if (fields != 1) {
      snprintf(audio_message, sizeof(audio_message), "# usage: /png");
      return -1;
    }
    skred_global_engine.ping_requested = 1;
    snprintf(audio_message, sizeof(audio_message), "# ping queued for next audio callback");
    return 1;
  }

  int is_capture;
  if (strcmp(command, "/aout") == 0) is_capture = 0;
  else if (strcmp(command, "/ain") == 0) is_capture = 1;
  else return 0;

  if (fields != 2 ||
      audio_parse_selection(argument, is_capture, &selection) != 0) {
    snprintf(audio_message, sizeof(audio_message),
             "# usage: %s <device|default%s>",
             command, is_capture ? "|off" : "");
    return -1;
  }
  if (selection >= 0 &&
      (is_capture ? n_indev : n_outdev) == 0 &&
      skred_audio_refresh() != 0) {
    snprintf(audio_message, sizeof(audio_message),
             "# audio device refresh failed");
    return -1;
  }
  if (skred_audio_select(is_capture, selection) != 0) {
    snprintf(audio_message, sizeof(audio_message),
             "# audio selection failed: %s %s", command, argument);
    return -1;
  }
  snprintf(audio_message, sizeof(audio_message), "# %s",
           skred_audio_status());
  return 1;
}

void skred_set_audio_device(int playback_idx, int capture_idx) {
  if (n_outdev == 0 || n_indev == 0) skred_audio_refresh();
  skred_audio_select(0, playback_idx < 0 ? SKRED_AUDIO_DEFAULT : playback_idx);
  skred_audio_select(1, capture_idx < 0 ? SKRED_AUDIO_OFF : capture_idx);
}

static unsigned int saved_req = 128;
static unsigned int saved_voices = 256;
static int saved_port = 60440;

int skred_start(unsigned int req_audio_frames, unsigned int voices, int port) {
  saved_req = req_audio_frames;
  saved_voices = voices;
  saved_port = port;
  #ifndef UDP
  (void)port;
  #endif
    // 1. Initialize synth state
  skred_startup_trace("begin");
  int req = req_audio_frames;
  int vc = voices;
  requested_synth_frames_per_callback = req;
  skred_performance_reset();
  skred_control_dispatch_metrics_reset();
  skred_control_event_reset();

  int audio_disabled = skred_env_enabled("SKRED_NO_AUDIO");
  if (audio_disabled) {
    synth_sample_rate_set(SKRED_DEFAULT_SAMPLE_RATE);
  } else {
    skred_startup_trace("audio_context");
    if (ensure_context_initialized() != 0) return -1;
    skred_startup_trace("audio_init");
    if (audio_init_selected_device(0) != 0) return -1;
    synth_sample_rate_set((int)synth_device.sampleRate);
  }

  skred_startup_trace("synth_init");
  synth_dsp_global_event_sink_set(&g_api_dsp_event_sink);
  synth_init(vc);
  sk_containers_init();
  skred_startup_trace("wave_table_init");
  wave_table_init(0);
  skred_startup_trace("voice_init");
  voice_init();
  skred_poly_reset();
  skred_startup_trace("seq_init");
  seq_event_sink_set(&g_api_dsp_event_sink);
  seq_stream_pull_hook_set(skode_stream_pull_ctr);
  seq_global_var_ptr_set(global_var);
  seq_init();
  skred_startup_trace("tempo_set");
  tempo_set(120.0);
  memset(pattern_voice, 0, sizeof(pattern_voice));
  for (int p = 0; p < PATTERNS_MAX; p++)
    pattern_voice_generation[p] = seq_pattern_generation(p);

    // 2. Start UDP listening thread
  #ifdef UDP
  skred_startup_trace("udp_start");
  udp_port = port;
  if (udp_port > 0) {
    int r = udp_start(udp_port);
    if (r != udp_port) udp_port = 0;
  }
  #endif

  skred_startup_trace("recorder_init");
  if (recorder_init(ONE_FRAME_MAX, MAIN_SAMPLE_RATE) != 0) {
    if (!audio_disabled) skred_audio_disconnect();
    return -1;
  }
  #ifdef SCOPE
  skred_startup_trace("scope_ipc_init");
  if (scope_ipc_init(ONE_FRAME_MAX, MAIN_SAMPLE_RATE) != 0) {
    if (!audio_disabled) skred_audio_disconnect();
    return -1;
  }
  #endif

  if (audio_disabled) {
    audio_copy_name(active_output, sizeof(active_output), "disabled");
    audio_copy_name(active_input, sizeof(active_input), "disabled");
    engine_started = 1;
    skred_startup_trace("audio skipped");
    return 0;
  }

  engine_started = 1;
  skred_startup_trace("audio_start");
  if (audio_start_selected_device() != 0) {
    engine_started = 0;
    return -1;
  }
  auto_runtime_set_audio_active(true);
  skred_startup_trace("started");

  return 0;
}

int skred_start_headless(unsigned int voices, int sample_rate) {
  saved_voices = voices;
  saved_req = 128;
  saved_port = 0;
  
  skred_performance_reset();
  skred_control_dispatch_metrics_reset();
  skred_control_event_reset();
  
  synth_sample_rate_set(sample_rate);
  
  synth_dsp_global_event_sink_set(&g_api_dsp_event_sink);
  synth_init(voices);
  sk_containers_init();
  wave_table_init(0);
  voice_init();
  skred_poly_reset();
  
  seq_event_sink_set(&g_api_dsp_event_sink);
  seq_stream_pull_hook_set(skode_stream_pull_ctr);
  seq_global_var_ptr_set(global_var);
  seq_init();
  tempo_set(120.0);
  memset(pattern_voice, 0, sizeof(pattern_voice));
  for (int p = 0; p < PATTERNS_MAX; p++)
    pattern_voice_generation[p] = seq_pattern_generation(p);

  audio_copy_name(active_output, sizeof(active_output), "headless");
  audio_copy_name(active_input, sizeof(active_input), "headless");
  engine_started = 1;
  return 0;
}

#define HEADLESS_MAX_CHUNK 256
void skred_process_stereo(float *out_left, float *out_right, unsigned int frame_count) {
  skred_process_stereo_with_input(out_left, out_right, NULL, NULL, frame_count);
}

void skred_process_stereo_with_input(float *out_left, float *out_right, const float *in_left, const float *in_right, unsigned int frame_count) {
  if (!engine_started) return;
  float buffer[HEADLESS_MAX_CHUNK * 2];
  float in_buffer[HEADLESS_MAX_CHUNK * 2];
  unsigned int offset = 0;
  while (offset < frame_count) {
      unsigned int chunk = frame_count - offset;
      if (chunk > HEADLESS_MAX_CHUNK) chunk = HEADLESS_MAX_CHUNK;
      
      int in_channels = 0;
      if (in_left || in_right) {
          in_channels = 2;
          for (unsigned int i = 0; i < chunk; i++) {
              in_buffer[i * 2] = in_left ? in_left[offset + i] : 0.0f;
              in_buffer[i * 2 + 1] = in_right ? in_right[offset + i] : 0.0f;
          }
      }
      
      internal_synth_process(buffer, in_channels ? in_buffer : NULL, (int)chunk, 2, in_channels, NULL);
      
      for (unsigned int i = 0; i < chunk; i++) {
          if (out_left) out_left[offset + i] = buffer[i * 2];
          if (out_right) out_right[offset + i] = buffer[i * 2 + 1];
      }
      offset += chunk;
  }
}

int skred_execute_opcode(int voice, int opcode, int argc, const double *args) {
  if (!engine_started) return -1;
  if (!skode_opcode_is_realtime((skode_opcode_t)opcode)) return -1;
  
  opcode_event_t event;
  memset(&event, 0, sizeof(event));
  event.code = (uint16_t)opcode;
  event.argc = argc > SEQ_OPCODE_ARG_MAX ? SEQ_OPCODE_ARG_MAX : argc;
  event.mode = 0;
  event.var_mask = 0;
  event.stream_mask = 0;
  
  for (int i = 0; i < event.argc; i++) {
    event.arg[i] = (float)args[i];
    if (isnan(event.arg[i])) {
      event.mode |= (char)(1U << i);
    }
  }
  
  return skode_execute_voice_opcode(&event, voice);
}

/* =========================================================================
 * Binary Opcode Protocol (BOP) Implementations
 * ========================================================================= */

int skred_dispatch_opcode(int voice, uint16_t opcode, const float *args, int argc) {
  if (!engine_started) return -1;
  if (argc < 0 || argc > SKRED_OPCODE_MSG_MAX_ARGS) return -1;
  if (!skode_opcode_is_realtime((skode_opcode_t)opcode)) return -1;

  opcode_event_t event;
  memset(&event, 0, sizeof(event));
  event.code = opcode;
  event.argc = (uint8_t)argc;
  event.mode = 0;
  event.var_mask = 0;
  event.stream_mask = 0;

  for (int i = 0; i < argc; i++) {
    event.arg[i] = args ? args[i] : 0.0f;
    if (isnan(event.arg[i])) {
      event.mode |= (char)(1U << i);
    }
  }

  if (voice < 0) {
    int ret = 0;
    for (int v = 0; v < synth_config.voice_max; v++) {
      int r = skode_execute_voice_opcode(&event, v);
      if (r < 0) ret = r;
    }
    return ret;
  }

  if (!skode_voice_valid(voice)) return -1;
  return skode_execute_voice_opcode(&event, voice);
}

int skred_dispatch_word(int voice, const char *word, const float *args, int argc) {
  if (!engine_started) return -1;
  if (!word || !word[0] || argc < 0 || argc > SKRED_OPCODE_MSG_MAX_ARGS) return -1;

  const skode_def_word_t *gw = skode_dict_find(word);
  if (!gw) return -1;

  double dargs[SKRED_OPCODE_MSG_MAX_ARGS];
  for (int i = 0; i < argc; i++) {
    dargs[i] = (double)(args ? args[i] : 0.0f);
  }

  const skode_clause_t *c = skode_clause_match(gw, argc, dargs);
  if (!c) return -1;

  if (c->opcode_id != 0) {
    return skred_dispatch_opcode(voice, c->opcode_id, args, argc);
  }

  if (c->rt_handler) {
    if (voice < 0) {
      int ret = 0;
      for (int v = 0; v < synth_config.voice_max; v++) {
        int r = c->rt_handler(v, args, argc);
        if (r < 0) ret = r;
      }
      return ret;
    }
    if (!skode_voice_valid(voice)) return -1;
    return c->rt_handler(voice, args, argc);
  }

  return -1;
}

int skred_dispatch_msg(const skred_opcode_msg_t *msg) {
  if (!msg) return -1;
  if (msg->argc > SKRED_OPCODE_MSG_MAX_ARGS) return -1;
  return skred_dispatch_opcode(msg->voice, msg->opcode, msg->args, msg->argc);
}

int skred_dispatch_batch(const void *buf, size_t bytes, int *processed) {
  if (processed) *processed = 0;
  if (!buf || bytes < 8) return -1;

  const uint8_t *ptr = (const uint8_t *)buf;
  size_t rem = bytes;
  int count = 0;
  int err = 0;

  while (rem >= 8) {
    skred_opcode_msg_t local_msg;
    memset(&local_msg, 0, sizeof(local_msg));
    memcpy(&local_msg, ptr, 8);

    if (local_msg.argc > SKRED_OPCODE_MSG_MAX_ARGS) {
      err = -1;
      break;
    }

    size_t record_len = (local_msg.flags & SKRED_BOP_FLAG_FIXED)
      ? sizeof(skred_opcode_msg_t)
      : (8 + (size_t)local_msg.argc * sizeof(float));

    if (rem < record_len) {
      err = -2;
      break;
    }

    if (local_msg.argc > 0) {
      memcpy(local_msg.args, ptr + 8, (size_t)local_msg.argc * sizeof(float));
    }

    int r = skred_dispatch_opcode(local_msg.voice, local_msg.opcode, local_msg.args, local_msg.argc);
    if (r < 0) {
      err = r;
    }
    count++;

    ptr += record_len;
    rem -= record_len;
  }

  if (processed) *processed = count;
  return (err < 0) ? err : 0;
}

static size_t base64_decode(const char *src, unsigned char *out);

int skred_command_ctx(char* line, skode_t* ctx) {
  if (strncmp(line, "-restart", 8) == 0) {
      char *v_ptr = strstr(line, "voices=");
      if (v_ptr) saved_voices = atoi(v_ptr + 7);
      char *f_ptr = strstr(line, "frames=");
      if (f_ptr) saved_req = atoi(f_ptr + 7);
      char *p_ptr = strstr(line, "port=");
      if (p_ptr) saved_port = atoi(p_ptr + 5);
      
      skred_stop();
      skred_start(saved_req, saved_voices, saved_port);
      return 1;
  }

  if (strncmp(line, "-upwave ", 8) == 0) {
      char *arg = line + 8;
      if (strncmp(arg, "START ", 6) == 0) {
          int expected_comp = 0;
          int expected_uncomp = 0;
          if (sscanf(arg + 6, "%d %d", &expected_comp, &expected_uncomp) == 2) {
              if (expected_comp > 0 && expected_comp < 1024*1024*64 && expected_uncomp > 0) {
                  if (ctx->upload_buffer) free(ctx->upload_buffer);
                  // We'll store both uncompressed size expectation and the buffer
                  ctx->upload_buffer = malloc(expected_comp);
                  ctx->upload_cap = expected_comp;
                  ctx->upload_len = 0;
                  ctx->flag = expected_uncomp; // Hack: reuse flag for uncompressed bytes
                  skode_info(ctx, "# upload started: %d comp, %d uncomp\n", expected_comp, expected_uncomp);
              } else {
                  skode_err(ctx, "# upload start failed: invalid size\n");
              }
          }
      } else if (strncmp(arg, "DATA ", 5) == 0) {
          if (ctx->upload_buffer) {
              size_t dec_len = base64_decode(arg + 5, ctx->upload_buffer + ctx->upload_len);
              ctx->upload_len += dec_len;
          }
      } else if (strncmp(arg, "CANCEL", 6) == 0) {
          if (ctx->upload_buffer) {
              free(ctx->upload_buffer);
              ctx->upload_buffer = NULL;
              ctx->upload_len = 0;
              skode_info(ctx, "# upload cancelled\n");
          }
      } else if (strncmp(arg, "COMMIT ", 7) == 0) {
          int slot = atoi(arg + 7);
          if (slot < 0 || slot >= synth_config.wave_table_max) {
              skode_err(ctx, "# invalid slot\n");
          } else if (sw.refcount[slot] > 0) {
              skode_err(ctx, "# slot %d is busy\n", slot);
          } else if (ctx->upload_buffer && ctx->upload_len > 0 && ctx->flag > 0) {
              uLongf decomp_len = ctx->flag;
              float *decomp_data = malloc(decomp_len);
              if (decomp_data) {
                  if (uncompress((unsigned char*)decomp_data, &decomp_len, ctx->upload_buffer, ctx->upload_len) == MZ_OK) {
                      wave_free_one(slot);
                      sw.data[slot] = decomp_data;
                      sw.size[slot] = decomp_len / sizeof(float);
                      sw.is_heap[slot] = 1;
                      sw.rate[slot] = MAIN_SAMPLE_RATE;
                      sw.one_shot[slot] = 1;
                      sw.loop_enabled[slot] = 0;
                      sw.loop_start[slot] = 0;
                      sw.loop_end[slot] = sw.size[slot];
                      sw.direction[slot] = 0.0f;
                      strncpy(sw.name[slot], "upload", WAVE_NAME_MAX);
                      sw.name[slot][WAVE_NAME_MAX-1] = '\0';
                      skode_info(ctx, "# upload committed to slot %d (%d frames)\n", slot, sw.size[slot]);
                      
                      free(ctx->upload_buffer);
                      ctx->upload_buffer = NULL;
                      ctx->upload_len = 0;
                  } else {
                      free(decomp_data);
                      skode_err(ctx, "# decompression failed\n");
                  }
              } else {
                  skode_err(ctx, "# out of memory for decompression\n");
              }
          }
      }
      return 1;
  }

    /*
     * Device commands are runtime operations, not schedulable Skode
     * programs. Route them at the common API boundary and mirror their
     * response into the ordinary command log. The dedicated audio command
     * API retains its handled/error return value for hosts that need it;
     * skred_command() keeps its historical zero-on-command behavior.
     */
    int audio_result = skred_audio_command(line);
    if (audio_result != 0) {
      int cls = SK_OUT_ERROR;
      if (audio_result > 0) {
        char cmd[16] = {0};
        const char *p = line;
        while (*p && isspace((unsigned char)*p)) p++;
        sscanf(p, "%15s", cmd);
        int is_query = (strcmp(cmd, "/als") == 0 || strcmp(cmd, "/a?") == 0);
        cls = is_query ? SK_OUT_RESULT : SK_OUT_INFO;
      }
      skode_log_message_cls(ctx, cls, skred_audio_message());
      return 0;
    }
    int midi_result = skred_midi_command(line);
    if (midi_result != 0) {
      int cls = SK_OUT_ERROR;
      if (midi_result > 0) {
        char cmd[16] = {0};
        const char *p = line;
        while (*p && isspace((unsigned char)*p)) p++;
        sscanf(p, "%15s", cmd);
        int is_query = (strcmp(cmd, "/ml") == 0 || strcmp(cmd, "/m?") == 0 ||
                        strcmp(cmd, "/mR") == 0 || strcmp(cmd, "/mb?") == 0);
        cls = is_query ? SK_OUT_RESULT : SK_OUT_INFO;
      }
      skode_log_message_cls(ctx, cls, skred_midi_message());
      return 0;
    }

    // Inject a command directly into the skqueue or seq parser
    // This allows local control without hitting the UDP layer
    int n = skode_consume(line, ctx);
    // if (ctx->log_len) printf("%s", ctx->log);
    // if (n < 0) break; // request to stop or error
    // if (n > 0) printf("# ERR:%d\n", n);
    return n;
}

int skred_command(char* line) {
  ensure_global_skode();
  return skred_command_ctx(line, &w);
}

int skred_ui_command(char* line) {
  ensure_ui_skode();
  return skred_command_ctx(line, &ui_w);
}

const char *skred_voice_status(int voice) {
  static char buf[2048];
  buf[0] = '\0';
  return voice_format(voice, buf, sizeof(buf), 0);
}

int skred_set_string(const char *str) {
  ensure_global_skode();
  return skode_set_string(&w, str);
}

const char *skred_get_string(void) {
  ensure_global_skode();
  return skode_get_string(&w);
}

void skred_stop(void) {
  skred_control_dispatch_stop();
  skred_midi_uninit();
  skred_http_stop();
  #ifdef UDP
  udp_stop();
  #endif
  // turn down volume smoothly to avoid clicks
  volume_set(-90);
  skred_audio_disconnect();
  auto_runtime_set_audio_active(false);
  engine_started = 0;
  recorder_uninit();
  #ifdef SCOPE
  scope_ipc_uninit();
  #endif
  if (context_initialized) {
    ma_context_uninit(&synth_context);
    context_initialized = 0;
  }
  skode_free(&control_dispatch_ctx);
  skode_free(&w);
  w_initialized = 0;
  if (ui_w_initialized) {
    skode_free(&ui_w);
    ui_w_initialized = 0;
  }
  wave_free();
  sk_containers_free_all();
  synth_free();
}

int skred_record_start(const char *filename, double max_seconds) {
  return recorder_start(filename, max_seconds);
}

int skred_record_start_channels(const char *filename, double max_seconds, int channels) {
  return recorder_start_channels(filename, max_seconds, channels);
}

int skred_record_stop(void) {
  return recorder_stop();
}

int skred_record_state(void) {
  return recorder_state();
}

uint64_t skred_record_frames_written(void) {
  return recorder_frames_written();
}

uint64_t skred_record_dropped_frames(void) {
  return recorder_dropped_frames();
}

int skred_scope_start(const char *name, uint32_t channel_mask,
                      double buffer_seconds) {
  #ifdef SCOPE
  return scope_ipc_start(name, channel_mask, buffer_seconds);
  #else
  (void)name;
  (void)channel_mask;
  (void)buffer_seconds;
  return -1;
  #endif
}

int skred_scope_stop(void) {
  #ifdef SCOPE
  return scope_ipc_stop();
  #else
  return -1;
  #endif
}

static char _features_[65536] = {0};
#define CAT(x) {strcat(_features_, #x);strcat(_features_," ");}
char *skred_features(void) {
_features_[0] = '\0';
#ifdef UDP
CAT(UDP)
#endif
#ifdef KSYNTH
CAT(KSYNTH)
#endif
//CAT(MIDI)
//CAT(RECORD)
#ifdef SCOPE
CAT(SCOPE)
#endif
return _features_;
}

const char *skred_version(void) {
  return SKRED_VERSION;
}

int skred_version_major(void) {
  return SKRED_VERSION_MAJOR;
}

int skred_version_minor(void) {
  return SKRED_VERSION_MINOR;
}

int skred_version_patch(void) {
  return SKRED_VERSION_PATCH;
}

char *skred_log(void) {
  ensure_global_skode();
  return w.log;
}

int skred_log_poll(int *cls_out, char *buf, int buf_cap) {
  ensure_global_skode();
  return skode_log_poll(&w, cls_out, buf, buf_cap);
}

void skred_log_clear(void) {
  ensure_global_skode();
  skode_log_clear(&w);
}

void skred_logger(int f) {
  ensure_global_skode();
  w.log_enable = f;
}

// Standard Base64 Encoding Table
static const char b64_table[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

// Helper to base64 encode a buffer
static void base64_encode(const unsigned char *src, size_t len, char *out) {
    size_t i = 0, j = 0;
    for (i = 0; i < len; i += 3) {
        uint32_t octet_a = i < len ? src[i] : 0;
        uint32_t octet_b = i + 1 < len ? src[i + 1] : 0;
        uint32_t octet_c = i + 2 < len ? src[i + 2] : 0;
        uint32_t triple = (octet_a << 16) + (octet_b << 8) + octet_c;

        out[j++] = b64_table[(triple >> 18) & 0x3F];
        out[j++] = b64_table[(triple >> 12) & 0x3F];
        out[j++] = i + 1 < len ? b64_table[(triple >> 6) & 0x3F] : '=';
        out[j++] = i + 2 < len ? b64_table[triple & 0x3F] : '=';
    }
    out[j] = '\0';
}

static int b64_rev(char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

static size_t base64_decode(const char *src, unsigned char *out) {
    size_t len = 0;
    size_t srclen = strlen(src);
    for (size_t i = 0; i < srclen; i += 4) {
        int n[4] = {0,0,0,0};
        for (int j=0; j<4; j++) {
            if (i+j < srclen && src[i+j] != '=') {
                n[j] = b64_rev(src[i+j]);
                if (n[j] < 0) n[j] = 0;
            }
        }
        if (i < srclen) out[len++] = (n[0] << 2) | (n[1] >> 4);
        if (i+2 < srclen && src[i+2] != '=') out[len++] = ((n[1] & 15) << 4) | (n[2] >> 2);
        if (i+3 < srclen && src[i+3] != '=') out[len++] = ((n[2] & 3) << 6) | n[3];
    }
    return len;
}

#define WAVE_CHUNK_SIZE 200 

void skred_dump_wave_base64(int wave_idx) {
    if (wave_idx < 0 || wave_idx >= synth_config.wave_table_max) return;
    
    float *wave_data_f = sw.data[wave_idx];
    size_t wave_len = sw.size[wave_idx] * sizeof(float); 
    
    if (!wave_data_f || wave_len == 0) {
        printf("~WAVE:START\n~WAVE:END\n");
        fflush(stdout);
        return;
    }
    
    uLongf comp_len = compressBound(wave_len);
    unsigned char *comp_data = malloc(comp_len);
    
    if (compress(comp_data, &comp_len, (const unsigned char*)wave_data_f, wave_len) == MZ_OK) {
        size_t b64_len = 4 * ((comp_len + 2) / 3) + 1;
        char *b64_str = malloc(b64_len);
        base64_encode(comp_data, comp_len, b64_str);
        
        size_t remaining = strlen(b64_str);
        size_t offset = 0;
        char chunk_buf[WAVE_CHUNK_SIZE + 32];
        
        printf("~WAVE:START\n");
        
        while (remaining > 0) {
            size_t to_copy = remaining > WAVE_CHUNK_SIZE ? WAVE_CHUNK_SIZE : remaining;
            snprintf(chunk_buf, sizeof(chunk_buf), "~WAVE:%.*s\n", (int)to_copy, b64_str + offset);
            printf("%s", chunk_buf);
            offset += to_copy;
            remaining -= to_copy;
        }
        
        printf("~WAVE:END\n");
        free(b64_str);
    }
    free(comp_data);
    fflush(stdout);
}

float *skred_wave_data(int wave_idx) {
    if (wave_idx < 0 || wave_idx >= synth_config.wave_table_max || !sw.data) return NULL;
    return sw.data[wave_idx];
}

int skred_wave_size(int wave_idx) {
    if (wave_idx < 0 || wave_idx >= synth_config.wave_table_max || !sw.size) return 0;
    return sw.size[wave_idx];
}

float skred_wave_eval_ms(int wave_idx) {
    if (wave_idx < 0 || wave_idx >= synth_config.wave_table_max || !sw.eval_ms) return 0.0f;
    return sw.eval_ms[wave_idx];
}

const char *skred_wave_source(int wave_idx) {
    if (wave_idx < 0 || wave_idx >= synth_config.wave_table_max || !sw.source) return NULL;
    return sw.source[wave_idx];
}

const char *skred_wave_name(int wave_idx) {
    if (wave_idx < 0 || wave_idx >= synth_config.wave_table_max || !sw.name) return NULL;
    return sw.name[wave_idx];
}

int skred_wave_one_shot(int wave_idx) {
    if (wave_idx < 0 || wave_idx >= synth_config.wave_table_max || !sw.one_shot) return 0;
    return sw.one_shot[wave_idx];
}

int skred_wave_loop_enabled(int wave_idx) {
    if (wave_idx < 0 || wave_idx >= synth_config.wave_table_max || !sw.loop_enabled) return 0;
    return sw.loop_enabled[wave_idx];
}

int skred_wave_loop_start(int wave_idx) {
    if (wave_idx < 0 || wave_idx >= synth_config.wave_table_max || !sw.loop_start) return 0;
    return sw.loop_start[wave_idx];
}

int skred_wave_loop_end(int wave_idx) {
    if (wave_idx < 0 || wave_idx >= synth_config.wave_table_max || !sw.loop_end) return 0;
    return sw.loop_end[wave_idx];
}

int skred_wave_readonly(int wave_idx) {
    if (wave_idx < 0 || wave_idx >= synth_config.wave_table_max || !sw.readonly) return 1;
    return sw.readonly[wave_idx] ? 1 : 0;
}

int skred_wave_set_loop(int wave_idx, int enabled, int start, int end) {
    if (wave_idx < 0 || wave_idx >= synth_config.wave_table_max) return -1;
    if (!sw.data || !sw.size || sw.size[wave_idx] <= 0) return -1;
    if (sw.readonly && sw.readonly[wave_idx]) return -1;
    int size = sw.size[wave_idx];
    if (start < 0) start = 0;
    if (start >= size) start = size - 1;
    if (end <= start) end = size;
    if (end > size) end = size;
    if (sw.loop_start) sw.loop_start[wave_idx] = start;
    if (sw.loop_end) sw.loop_end[wave_idx] = end;
    if (sw.loop_enabled) sw.loop_enabled[wave_idx] = enabled ? 1 : 0;
    return 0;
}

int skred_wave_set_one_shot(int wave_idx, int one_shot) {
    if (wave_idx < 0 || wave_idx >= synth_config.wave_table_max) return -1;
    if (!sw.size || sw.size[wave_idx] <= 0) return -1;
    if (sw.readonly && sw.readonly[wave_idx]) return -1;
    if (sw.one_shot) sw.one_shot[wave_idx] = one_shot ? 1 : 0;
    return 0;
}

int skred_wave_cue_count(int wave_idx) {
    if (wave_idx < 0 || wave_idx >= synth_config.wave_table_max || !sw.num_cues) return 0;
    return sw.num_cues[wave_idx];
}

uint32_t skred_wave_cue_start(int wave_idx, int cue_idx) {
    if (wave_idx < 0 || wave_idx >= synth_config.wave_table_max || !sw.num_cues || !sw.cues) return 0;
    if (cue_idx < 0 || cue_idx >= sw.num_cues[wave_idx] || !sw.cues[wave_idx]) return 0;
    return sw.cues[wave_idx][cue_idx].start;
}

uint32_t skred_wave_cue_end(int wave_idx, int cue_idx) {
    if (wave_idx < 0 || wave_idx >= synth_config.wave_table_max || !sw.num_cues || !sw.cues) return 0;
    if (cue_idx < 0 || cue_idx >= sw.num_cues[wave_idx] || !sw.cues[wave_idx]) return 0;
    return sw.cues[wave_idx][cue_idx].end;
}

const char *skred_wave_cue_label(int wave_idx, int cue_idx) {
    if (wave_idx < 0 || wave_idx >= synth_config.wave_table_max || !sw.num_cues || !sw.cues) return "";
    if (cue_idx < 0 || cue_idx >= sw.num_cues[wave_idx] || !sw.cues[wave_idx]) return "";
    return sw.cues[wave_idx][cue_idx].label;
}

int skred_wave_cue_set(int wave_idx, int cue_idx, uint32_t start, uint32_t end, const char *label) {
    if (wave_idx < 0 || wave_idx >= synth_config.wave_table_max) return -1;
    if (!sw.size || sw.size[wave_idx] <= 0) return -1;
    if (sw.readonly && sw.readonly[wave_idx]) return -1;
    uint32_t size = (uint32_t)sw.size[wave_idx];
    if (start >= size) start = size > 0 ? size - 1 : 0;
    if (end < start) end = start;
    if (end > size) end = size;
    if (cue_idx < 0) {
        int type = (end > start) ? SK_CUE_SLICE : SK_CUE_POINT;
        return wave_cue_add(wave_idx, start, end, label, type);
    }
    if (!sw.num_cues || !sw.cues || !sw.cues[wave_idx] || cue_idx >= sw.num_cues[wave_idx]) return -1;
    sk_cue_t *c = &sw.cues[wave_idx][cue_idx];
    c->start = start;
    c->end = end;
    c->type = (end > start) ? SK_CUE_SLICE : SK_CUE_POINT;
    if (label && label[0]) {
        snprintf(c->label, sizeof(c->label), "%s", label);
    }
    return cue_idx;
}

int skred_wave_cue_delete(int wave_idx, int cue_idx) {
    if (wave_idx < 0 || wave_idx >= synth_config.wave_table_max) return -1;
    if (sw.readonly && sw.readonly[wave_idx]) return -1;
    if (!sw.num_cues || !sw.cues || !sw.cues[wave_idx]) return -1;
    int n = sw.num_cues[wave_idx];
    if (cue_idx < 0 || cue_idx >= n) return -1;
    for (int i = cue_idx; i + 1 < n; i++) {
        sw.cues[wave_idx][i] = sw.cues[wave_idx][i + 1];
    }
    sw.num_cues[wave_idx] = n - 1;
    if (n - 1 == 0) {
        free(sw.cues[wave_idx]);
        sw.cues[wave_idx] = NULL;
    }
    return 0;
}

int skred_scope_tap_set(int source, int index) {
    if (source < SKRED_SCOPE_TAP_MASTER || source > SKRED_SCOPE_TAP_INPUT) return -1;
    if (source == SKRED_SCOPE_TAP_VOICE) {
        int vmax = synth_config.voice_max > 0 ? synth_config.voice_max : VOICE_MAX;
        if (index < 0 || index >= vmax) return -1;
    } else if (source == SKRED_SCOPE_TAP_DELAY) {
        if (index < 0 || index >= DELAY_BUS_COUNT) return -1;
    } else if (source == SKRED_SCOPE_TAP_TRACK) {
        if (index < 1 || index > RECORD_TRACK_MAX) return -1;
    } else {
        index = 0;
    }
    atomic_store_int(&skred_global_engine.scope_tap_index, index);
    atomic_store_int(&skred_global_engine.scope_tap_source, source);
    return 0;
}

int skred_scope_tap_source(void) {
    return atomic_load_int(&skred_global_engine.scope_tap_source);
}

int skred_scope_tap_index(void) {
    return atomic_load_int(&skred_global_engine.scope_tap_index);
}

int skred_scope_tap_read(float *out_left, float *out_right, unsigned int frame_count) {
    if (frame_count == 0) return 0;
    if (frame_count > SKRED_SCOPE_TAP_RING_FRAMES) frame_count = SKRED_SCOPE_TAP_RING_FRAMES;
    uint64_t wp = atomic_load_uint64(&skred_global_engine.scope_tap_write_pos);
    unsigned int avail = (wp < (uint64_t)frame_count) ? (unsigned int)wp : frame_count;
    unsigned int pad = frame_count - avail;
    for (unsigned int i = 0; i < pad; i++) {
        if (out_left) out_left[i] = 0.0f;
        if (out_right) out_right[i] = 0.0f;
    }
    uint64_t start = wp - (uint64_t)avail;
    for (unsigned int i = 0; i < avail; i++) {
        uint32_t slot = (uint32_t)((start + i) & (SKRED_SCOPE_TAP_RING_FRAMES - 1u));
        if (out_left) out_left[pad + i] = skred_global_engine.scope_tap_ring_l[slot];
        if (out_right) out_right[pad + i] = skred_global_engine.scope_tap_ring_r[slot];
    }
    return (int)avail;
}
