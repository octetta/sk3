#ifndef SKRED_API_H
#define SKRED_API_H

#include <stdint.h>
#include "skred-version.h"
#include "skred_vfs.h"
#include "polyphony.h"

#ifdef __cplusplus
extern "C" {
#endif

// Initialize the audio engine, state, and networking
int skred_start(unsigned int req_audio_frames, unsigned int voices, int port);

int skred_udp_info(void);

// Optional: Start a dedicated TCP server (Raw TCP, HTTP/1.1, WebSocket)
int skred_http_start(int port);
void skred_http_stop(void);
int skred_http_info(void);
int skred_http_poll(int timeout_ms);
int skred_tcp_status(char *out, int max_len);

// Optional: Start a dedicated UDP event broadcast port for the >u command
int skred_udp_events_start(int port);
void skred_udp_events_stop(void);
int skred_udp_events_info(void);
void skred_udp_events_emit(const char *msg);

// Initialize the engine in headless mode (no audio device opened)
int skred_start_headless(unsigned int voices, int sample_rate);

// Process a chunk of stereo audio in headless mode
void skred_process_stereo(float *out_left, float *out_right, unsigned int frame_count);
void skred_process_stereo_with_input(float *out_left, float *out_right, const float *in_left, const float *in_right, unsigned int frame_count);

// Fast-path API to execute a Skode opcode instantly (bypassing text parsing)
// Note: opcode is the skode_opcode_t enum (e.g. SKODE_OP_ENVELOPE_ATTACK)
int skred_execute_opcode(int voice, int opcode, int argc, const double *args);

/* =========================================================================
 * Binary Opcode Protocol (BOP)
 * Zero-allocation, 40-byte cache-line aligned binary control interface.
 * ========================================================================= */
#define SKRED_OPCODE_MSG_MAX_ARGS 8
#define SKRED_BOP_FLAG_FIXED 0x01

#pragma pack(push, 1)
typedef struct {
    uint16_t opcode;    /* 2 bytes: Opcode ID (SKODE_OP_* or discrete opcode ID) */
    int16_t  voice;     /* 2 bytes: Target voice index (0..63) or negative for all/broadcast */
    uint8_t  argc;      /* 1 byte:  Number of float arguments (0..8) */
    uint8_t  flags;     /* 1 byte:  Flags (0x01 = fixed 40-byte record stride) */
    uint16_t reserved;  /* 2 bytes: Alignment padding / reserved */
    float    args[SKRED_OPCODE_MSG_MAX_ARGS]; /* 32 bytes: IEEE 754 32-bit float arguments */
} skred_opcode_msg_t;
#pragma pack(pop)

/* Core C dispatchers */
int skred_dispatch_opcode(int voice, uint16_t opcode, const float *args, int argc);
int skred_dispatch_word(int voice, const char *word, const float *args, int argc);
int skred_dispatch_msg(const skred_opcode_msg_t *msg);
int skred_dispatch_batch(const void *buf, size_t bytes, int *processed);

// Send an ASCII control protocol message to the engine. Audio-device commands
// (/als, /aout, /ain, /a? and /m* MIDI management) are handled here before
// other text reaches Skode.
struct skode_s;
int skred_command(char* cmd);
int skred_command_ctx(char* cmd, struct skode_s *ctx);

// Sets the ANDS scratch string buffer in the engine's default context (e.g. for drag-and-drop file paths).
// Words like 'load', 'w0', 'mount', 'cd' consume this string directly.
int skred_set_string(const char *str);
const char *skred_get_string(void);

// Safely tear down resources
void skred_stop(void);
void skred_set_quit_on_silence(double seconds, double db_threshold);
int skred_silence_triggered(void);

// RECORD feature: writes master plus four stereo stems to a 10-channel WAV (or stereo 2-channel WAV).
int skred_record_start(const char *filename, double max_seconds);
int skred_record_start_channels(const char *filename, double max_seconds, int channels);
int skred_record_stop(void);
int skred_record_state(void);
uint64_t skred_record_frames_written(void);
uint64_t skred_record_dropped_frames(void);

// SCOPE feature: publishes the 10-channel render bus through shared memory.
int skred_scope_start(const char *name, uint32_t channel_mask,
                      double buffer_seconds);
int skred_scope_stop(void);

// Lightweight real-time scope tap (Master, single Voice, Delay bus, Record Track, or Audio In)
#define SKRED_SCOPE_TAP_MASTER 0
#define SKRED_SCOPE_TAP_VOICE  1
#define SKRED_SCOPE_TAP_DELAY  2
#define SKRED_SCOPE_TAP_TRACK  3
#define SKRED_SCOPE_TAP_INPUT  4
#define SKRED_SCOPE_TAP_RING_FRAMES 4096

int skred_scope_tap_set(int source, int index);
int skred_scope_tap_source(void);
int skred_scope_tap_index(void);
int skred_scope_tap_read(float *out_left, float *out_right, unsigned int frame_count);

// list of included features
char *skred_features(void);

// Version from the repository VERSION file used at build time.
const char *skred_version(void);
const char *skred_help_as_html(const char* path);
int skred_version_major(void);
int skred_version_minor(void);
int skred_version_patch(void);

// Output classes for skred_log_poll()
#define SKRED_OUT_RESULT 0 /* Explicit user-requested output (queries, help, print) */
#define SKRED_OUT_INFO   1 /* Operational / lifecycle status (loads, saves, devices) */
#define SKRED_OUT_WARN   2 /* Non-fatal warnings */
#define SKRED_OUT_ERROR  3 /* Parse / compile / runtime errors */
#define SKRED_OUT_DEBUG  4 /* Trace, verbose, internal diagnostics */

// did skode have anything to say?
char *skred_log(void);
int skred_log_poll(int *cls_out, char *buf, int buf_cap);
void skred_log_clear(void);

// dump a wavetable as a chunked base64 stream directly to skred_log/stdout
void skred_dump_wave_base64(int wave_idx);
float *skred_wave_data(int wave_idx);
int skred_wave_size(int wave_idx);
float skred_wave_eval_ms(int wave_idx);
const char *skred_wave_source(int wave_idx);
const char *skred_wave_name(int wave_idx);
int skred_wave_one_shot(int wave_idx);
int skred_wave_loop_enabled(int wave_idx);
int skred_wave_loop_start(int wave_idx);
int skred_wave_loop_end(int wave_idx);
int skred_wave_readonly(int wave_idx);
int skred_wave_set_loop(int wave_idx, int enabled, int start, int end);
int skred_wave_set_one_shot(int wave_idx, int one_shot);
int skred_wave_cue_count(int wave_idx);
uint32_t skred_wave_cue_start(int wave_idx, int cue_idx);
uint32_t skred_wave_cue_end(int wave_idx, int cue_idx);
const char *skred_wave_cue_label(int wave_idx, int cue_idx);
int skred_wave_cue_set(int wave_idx, int cue_idx, uint32_t start, uint32_t end, const char *label);
int skred_wave_cue_delete(int wave_idx, int cue_idx);

// enable / disable logging
void skred_logger(int f);

// Audio device management. Selection values are list slots from the latest
// refresh; -1 selects the default device and -2 disables capture.
int skred_audio_refresh(void);
int skred_audio_select(int is_capture, int selection);
int skred_audio_reconnect(void);
int skred_audio_disconnect(void);
int skred_audio_running(void);
char *skred_audio_status(void);
int skred_audio_command(const char *line);
char *skred_audio_message(void);

/*
 * Optional MIDI support (build with MIDI=1). MIDI is initialized explicitly,
 * which is required from a browser user gesture for Web MIDI. Open indices
 * promptly after enumeration because device hot-plug can reorder them.
 */
enum {
  SKRED_MIDI_OK = 0,
  SKRED_MIDI_ERROR = -1,
  SKRED_MIDI_INVALID_ARG = -2,
  SKRED_MIDI_UNSUPPORTED = -3,
  SKRED_MIDI_OUT_OF_RANGE = -4,
  SKRED_MIDI_ALREADY_OPEN = -5,
  SKRED_MIDI_NOT_OPEN = -6,
  SKRED_MIDI_ALLOC_FAILED = -7,
};

enum {
  SKRED_MIDI_CAP_MIDI1 = 1u << 0,
  SKRED_MIDI_CAP_UMP = 1u << 1,
  SKRED_MIDI_CAP_MIDI2 = 1u << 2,
  SKRED_MIDI_CAP_VIRTUAL_IN = 1u << 3,
  SKRED_MIDI_CAP_VIRTUAL_OUT = 1u << 4,
  SKRED_MIDI_CAP_RAW = 1u << 5,
};

typedef enum {
  SKRED_MIDI_NOTE_OFF = 0x08,
  SKRED_MIDI_NOTE_ON = 0x09,
  SKRED_MIDI_POLY_PRESSURE = 0x0a,
  SKRED_MIDI_CONTROL_CHANGE = 0x0b,
  SKRED_MIDI_PROGRAM_CHANGE = 0x0c,
  SKRED_MIDI_CHANNEL_PRESSURE = 0x0d,
  SKRED_MIDI_PITCH_BEND = 0x0e,
  SKRED_MIDI_SYSEX = 0x10,
  SKRED_MIDI_MTC_QUARTER_FRAME = 0x11,
  SKRED_MIDI_SONG_POSITION = 0x12,
  SKRED_MIDI_SONG_SELECT = 0x13,
  SKRED_MIDI_TUNE_REQUEST = 0x14,
  SKRED_MIDI_CLOCK = 0x18,
  SKRED_MIDI_START = 0x1a,
  SKRED_MIDI_CONTINUE = 0x1b,
  SKRED_MIDI_STOP = 0x1c,
  SKRED_MIDI_ACTIVE_SENSE = 0x1e,
  SKRED_MIDI_RESET = 0x1f,
} skred_midi_message_type_t;

int skred_midi_init(const char *client_name);
void skred_midi_uninit(void);
uint32_t skred_midi_caps(void);
int skred_midi_input_count(void);
int skred_midi_output_count(void);
int skred_midi_input_name(int index, char *name, int name_size);
int skred_midi_output_name(int index, char *name, int name_size);
int skred_midi_input_open(int index);
int skred_midi_input_open_virtual(const char *name);
int skred_midi_input_close(void);
int skred_midi_output_open(int index);
int skred_midi_output_open_virtual(const char *name);
int skred_midi_output_close(void);
int skred_midi_input_running(void);
int skred_midi_output_running(void);
int skred_midi_send_raw(const uint8_t *data, int length);
int skred_midi_inject_raw(const uint8_t *data, int length);
void skred_midi_event_mask_set(uint32_t mask);
uint32_t skred_midi_event_mask(void);
char *skred_midi_status(void);
char *skred_midi_message(void);

#define SKRED_MIDI_ROUTE_MAX 32
#define SKRED_MIDI_BINDING_MAX 32
#define SKRED_MIDI_BINDING_COMMAND_MAX 256

typedef enum {
  SKRED_MIDI_ROUTE_VOICE = 0,
  /* Pools are the live note-allocation side of a poly group definition. */
  SKRED_MIDI_ROUTE_POOL = 1,
} skred_midi_route_target_t;

typedef struct {
  int channel;
  int target_type;
  int target;
  float bend_semitones;
} skred_midi_route_snapshot_t;

typedef struct {
  int type;
  int channel;
  int data1;
  char command[SKRED_MIDI_BINDING_COMMAND_MAX];
} skred_midi_binding_snapshot_t;

/* channel is 0..15, or -1 for all channels. Repeating this call for distinct
 * channels/targets installs multiple simultaneous routes. bend_semitones is
 * the symmetric full-scale pitch-bend range and must be finite and >= 0. */
int skred_midi_route_set(int channel, int target_type, int target,
                         float bend_semitones);
int skred_midi_route_set_ctr(int channel, int target_type, int target,
                             float bend_semitones, int ctr_id,
                             uint32_t ctr_gen);
int skred_midi_route_remove(int channel, int target_type, int target);
void skred_midi_route_clear(void);
void skred_midi_route_free_ctr(int ctr_id);
int skred_midi_route_count(void);
const char *skred_midi_route_status(void);
/* Snapshot returns the total number of entries, even when capacity is
 * smaller. Restore clears the current table before installing the copy. */
int skred_midi_route_snapshot(skred_midi_route_snapshot_t *routes,
                              int capacity);
int skred_midi_route_restore(const skred_midi_route_snapshot_t *routes,
                             int count);

/* Generic MIDI-to-Skode bindings. channel and data1 use -1 as a wildcard.
 * Message types are SKRED_MIDI_* values. The command template may contain
 * {ch}, {d1}, {d2}, {unit}, and {bend}; expansion happens on the control
 * dispatcher, never in the MIDI backend callback. */
int skred_midi_binding_set(int type, int channel, int data1,
                           const char *command);
int skred_midi_binding_remove(int type, int channel, int data1);
void skred_midi_binding_clear(void);
int skred_midi_binding_count(void);
const char *skred_midi_binding_status(void);
/* Commands are copied as bounded, NUL-terminated templates. */
int skred_midi_binding_snapshot(skred_midi_binding_snapshot_t *bindings,
                                int capacity);
int skred_midi_binding_restore(
    const skred_midi_binding_snapshot_t *bindings, int count);

typedef struct skred_performance_metrics {
  uint64_t callbacks;
  uint64_t frames;
  uint64_t sample_count;
  uint64_t callback_ns_total;
  uint64_t callback_ns_last;
  uint64_t callback_ns_worst;
  uint64_t callback_budget_ns_total;
  uint64_t callback_budget_ns_last;
  uint64_t callback_budget_ns_worst;
  uint64_t callback_overruns;
  uint64_t callback_late_starts;
  uint64_t callback_late_ns_worst;
  uint64_t output_discontinuities;
  uint64_t output_clipped_samples;
  uint64_t output_nonfinite_samples;
  uint64_t device_reroutes;
  uint64_t device_interruptions;
  uint32_t callback_frames_last;
  uint32_t callback_frames_worst;
} skred_performance_metrics_t;

int skred_performance_metrics(skred_performance_metrics_t *out);

/* Smoothed audio-callback load: elapsed render time / time budget, EMA over
 * recent callbacks (1.0 = exactly real time). Safe from any thread. */
float skred_render_load(void);
/* Trip when load > threshold for `blocks` consecutive callbacks. threshold<=0
 * disables. The hook runs on the audio thread: no allocation, no locking. */
void skred_overload_config(float threshold, int blocks);
uint64_t skred_overload_trips(void);
typedef void (*skred_overload_hook_t)(float load);
void skred_overload_hook_set(skred_overload_hook_t hook);
void skred_performance_reset(void);
char *skred_performance_status(void);
char *skred_thread_status(void);

typedef enum {
  SKRED_CONTROL_EVENT_NONE = 0,
  SKRED_CONTROL_EVENT_VOICE_TRIGGER = 1,
  SKRED_CONTROL_EVENT_VOICE_RELEASE = 2,
  SKRED_CONTROL_EVENT_VOICE_FINISHED = 3,
  SKRED_CONTROL_EVENT_USER = 4,
  SKRED_CONTROL_EVENT_PATTERN_START = 5,
  SKRED_CONTROL_EVENT_PATTERN_END = 6,
  SKRED_CONTROL_EVENT_MIDI = 7,
  SKRED_CONTROL_EVENT_PATTERN_WAIT = 8,
  SKRED_CONTROL_EVENT_PATTERN_STEP = 9,
  SKRED_CONTROL_EVENT_PATTERN_CHANGE = 10,
  SKRED_CONTROL_EVENT_TEMPO_CHANGE = 11,
  SKRED_CONTROL_EVENT_PATTERN_QUEUE = 12,
  SKRED_CONTROL_EVENT_MUTE_CHANGE = 13,
  SKRED_CONTROL_EVENT_ERROR = 14,
  SKRED_CONTROL_EVENT_PATTERN_DOWNBEAT_SWITCH = 15,
  SKRED_CONTROL_EVENT_CUE = 16,
  SKRED_CONTROL_EVENT_SCENE_CHANGE = 17,
  SKRED_CONTROL_EVENT_SCENE_CUE = 18,
  SKRED_CONTROL_EVENT_RACK_CHANGE = 19,
  SKRED_CONTROL_EVENT_RACK_SCENE_CHANGE = 20,
  SKRED_CONTROL_EVENT_RACK_SCENE_CUE = 21,
  SKRED_CONTROL_EVENT_SONG_CHANGE = 22,
  SKRED_CONTROL_EVENT_SONG_CUE = 23,
} skred_control_event_type_t;

/* Tag values for SKRED_CONTROL_EVENT_RACK_CHANGE (event.id = rack_id, event.value[0] = value) */
typedef enum {
  SKRED_RACK_EVT_UNLOAD = 0,
  SKRED_RACK_EVT_LOAD = 1,
  SKRED_RACK_EVT_GAIN = 2,
  SKRED_RACK_EVT_MUTE = 3,
  SKRED_RACK_EVT_RATE = 4,
  SKRED_RACK_EVT_TRACK = 5,
} skred_rack_event_tag_t;

/*
 * Control-plane notifications are emitted into a bounded ring; SKRED does not
 * call host callbacks from its audio thread. Enable voice lifecycle events
 * with Skode "vc1", pattern boundary events with "yc1", and emit host-defined
 * user events with schedulable "ce id[,a,b,c]".
 */
typedef struct skred_control_event {
  uint32_t type;
  uint32_t opcode;
  uint64_t sample;
  uint64_t sequence;
  int voice;
  int pattern;
  int step;
  int tag;
  int id;
  uint32_t value_count;
  double value[3];
} skred_control_event_t;

/* Copies and consumes up to max_events ready notifications. Nonblocking. */
int skred_control_event_poll(skred_control_event_t *events, int max_events);
/* Copies up to max_events ready notifications without consuming them. */
int skred_control_event_snapshot(skred_control_event_t *events,
                                 int max_events);
/* Consumes and discards outstanding notifications without resetting counters. */
int skred_control_event_clear(void);

/* Direct high-performance C API for live drum pads & performance triggers */
int skred_trigger_voice(int voice, float velocity);
int skred_set_voice_pitch(int voice, float pitch_hz_or_note);
int skred_trigger_voice_pitch_velocity(int voice, float pitch_hz_or_note, float velocity);
int skred_release_voice(int voice);
/*
 * POSIX: returns a selectable file descriptor that becomes readable when the
 * control-event ring is non-empty. Returns -1 when unavailable, including
 * Emscripten builds.
 */
int skred_control_event_wait_fd(void);
/*
 * Windows: returns a HANDLE waitable with WaitForSingleObject or
 * WaitForMultipleObjects. POSIX hosts receive NULL.
 */
void *skred_control_event_wait_handle(void);
/*
 * Convenience wait. timeout_ms < 0 waits forever, 0 polls, >0 waits up to
 * that many milliseconds. Returns 1 when events should be polled, 0 on
 * timeout, and -1 on error or unavailable notification support. Emscripten
 * performs only the initial nonblocking ring check and otherwise returns 0.
 */
int skred_control_event_wait(int timeout_ms);
/* Clears queued notifications, sequence numbering, and dropped count. */
void skred_control_event_reset(void);
/* Cumulative count of notifications dropped because the ring was full. */
uint64_t skred_control_event_dropped(void);

#define SKRED_CONTROL_RESPONSE_COMMAND_MAX 512
typedef struct {
  uint32_t type;
  int key;
  char command[SKRED_CONTROL_RESPONSE_COMMAND_MAX];
} skred_control_response_snapshot_t;

int skred_control_response_bind(uint32_t type, int key, const char *command);
int skred_control_response_bind_ctr(uint32_t type, int key, const char *command,
                                    int ctr_id, uint32_t ctr_gen);
int skred_control_response_remove(uint32_t type, int key);
int skred_control_response_remove_ctr(uint32_t type, int key, int ctr_id);
void skred_control_response_clear(void);
void skred_control_response_free_ctr(int ctr_id);
void skred_control_response_set_enabled(int enabled);
int skred_control_response_enabled(void);
/* Snapshot returns the total binding count. Restore keeps dispatch stopped
 * until all bindings have been installed, then applies enabled. */
int skred_control_response_snapshot(
    skred_control_response_snapshot_t *bindings, int capacity);
int skred_control_response_restore(
    const skred_control_response_snapshot_t *bindings, int count, int enabled);
int skred_control_response_poll(void);
char *skred_control_response_status(void);

/*
 * Optional built-in dispatcher for response bindings. Native builds sleep on
 * the control-event wait object in a dedicated thread. Emscripten builds use a
 * browser event-loop timer because blocking POSIX waits cannot safely run in a
 * WASM worker. Both consume matching events and run bound Skode commands from
 * a dedicated control context. Hosts that own their service loop can call
 * skred_control_dispatch_pump() instead.
 */
int skred_control_dispatch_start(void);
void skred_control_dispatch_stop(void);
int skred_control_dispatch_running(void);
int skred_control_dispatch_pump(int max_events);

#define SKRED_FOREIGN_FUNCTION_MAX 10

typedef struct skred_foreign_call {
  int index;
  int argc;
  const double *arg;
  const char *string;
  const double *data;
  int data_len;
  int voice;
  int pattern;
  int step;
} skred_foreign_call_t;

/*
 * Foreign functions are host-provided C callbacks invoked by Skode /ff0
 * through /ff9. The call pointers are valid only for the callback duration.
 * Unbound slots are silent no-ops.
 */
typedef int (*skred_foreign_function_t)(const skred_foreign_call_t *call,
                                        void *user);

int skred_foreign_function_bind(int index, skred_foreign_function_t fn,
                                void *user);
void skred_foreign_function_clear(int index);
int skred_foreign_function_call(const skred_foreign_call_t *call);

typedef struct skred_scheduled_event {
  int index;
  uint64_t timestamp;
  uint64_t id;
  int tag;
  int voice;
  uint8_t voice_var;
  uint8_t source_valid;
  int pattern;
  int step;
  uint16_t opcode;
  uint8_t opcode_argc;
  char opcode_mode;
  uint8_t opcode_var_mask;
  uint8_t opcode_stream_mask;
  float opcode_arg[8];
} skred_scheduled_event_t;

int skred_scheduled_event_count(void);
int skred_scheduled_event_snapshot(skred_scheduled_event_t *events,
                                   int max_events);

/*
 * Pattern inspection API — safe to call from any thread.
 * All functions acquire the sequencer edit lock internally.
 *
 * skred_pattern_state(p)        Returns SEQ_STOPPED(0), SEQ_RUNNING(1), or
 *                               SEQ_PAUSED(2).  Returns -1 if p is out of range.
 * skred_pattern_queued(p)       Returns 0 (none), 1 (queued start via zq1), or
 *                               2 (queued stop via zq0).  Returns -1 if p is out of range.
 * skred_pattern_step_count(p)   Returns the number of defined steps in pattern p.
 * skred_pattern_get_step(p,s,buf,size)
 *                               Copies the source text of step s into buf.
 *                               Returns 0 on success, -1 on error or empty step.
 * skred_pattern_modulo(p)       Returns the modulo (speed divisor) of pattern p.
 * skred_pattern_muted(p)        Returns 1 if the pattern is muted, 0 otherwise.
 * skred_pattern_master(void)    Returns the current master-pattern index (-1 = disabled).
 */
int skred_pattern_state(int pattern);
int skred_pattern_queued(int pattern);
int skred_pattern_step_count(int pattern);
int skred_pattern_get_step(int pattern, int step, char *buf, int buf_size);
int skred_pattern_modulo(int pattern);
int skred_pattern_muted(int pattern);
int skred_pattern_master(void);
int skred_scene_active(void);
int skred_scene_queued(void);
const char *skred_pattern_title(int pattern);
const char *skred_scene_title(int scene_id);
int skred_scene_pattern(int ctr_id, int scene_id, int lane);
int skred_scene_next(int ctr_id, int scene_id);
int skred_scene_loops(int ctr_id, int scene_id);
const char *skred_container_scene_title(int ctr_id, int scene_id);
int skred_pattern_active_steps(int ctr_id, int virt_p);

/* --- Container inspection API (lock-free) --- */
typedef struct {
  int16_t id;
  uint32_t generation;
} sk_container_handle_t;

typedef struct {
  int16_t id;
  uint32_t generation;
  int state;
  char name[32];
  uint16_t voice_limit;
  uint16_t pattern_limit;
  float gain_db;
  int muted;
  float rate_scale;
  int track_id;
  int active_scene;
  int pending_scene;
} sk_container_info_t;

typedef struct {
  int16_t virt_id;
  int16_t phys_id;
  int state;
  int queued;
  int muted;
  int step_count;
  int pointer;
  int modulo;
  float rate;
  float hz;
  char title[64];
} sk_pattern_info_t;

int skred_container_count(void);
int skred_container_list(int *out_ids, int capacity);
int skred_container_snapshot(sk_container_handle_t handle, sk_container_info_t *out);
int skred_container_snapshot_by_id(int id, sk_container_info_t *out);
int skred_container_pattern_snapshot(int ctr_id, int virt_p, sk_pattern_info_t *out);
int skred_container_pattern_step(int ctr_id, int virt_p, int step, char *buf, int buf_size);

int skred_container_create(int id, int voices, int patterns, const char *name);
int skred_container_unload(int id);
int skred_container_cue_scene(int ctr_id, int virt_scene, int immediate);
int skred_container_cue_pattern(int ctr_id, int virt_p, int state);
int skred_container_set_gain(int ctr_id, float gain_db);
int skred_container_set_mute(int ctr_id, int muted);
int skred_container_set_rate(int ctr_id, float scale);
int skred_container_set_track(int ctr_id, int track_id);

int skred_song_cue(int step, int immediate);
void skred_song_stop(void);
int skred_song_active(void);
int skred_song_step_defined(int step);

int skred_pattern_edit_begin(int ctr_id, int virt_p);
int skred_pattern_edit_step(int ctr_id, int virt_p, int step, const char *text);
int skred_pattern_edit_commit(int ctr_id, int virt_p);
int skred_pattern_edit_abort(int ctr_id, int virt_p);
int skred_pattern_set_length(int ctr_id, int virt_p, int len);
int skred_pattern_delete_step(int ctr_id, int virt_p, int step);
int skred_pattern_insert_step(int ctr_id, int virt_p, int step, const char *text);

// Compatibility enumeration API.
int skred_devices(int isCapture);
int skred_device_idx(int isCapture, int idx);
char *skred_device_str(int isCapture, int idx);
int skred_enumerate_devices(int isCapture);
void skred_set_audio_device(int playback_idx, int capture_idx);

#ifdef __cplusplus
}
#endif

#endif // SKRED_API_H
