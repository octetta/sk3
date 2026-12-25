#ifndef SKRED_CONTROL_EVENTS_H
#define SKRED_CONTROL_EVENTS_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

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

/*
 * Optional injected event sink for Layer 1 (DSP) and Layer 2 (Clock) kernels
 * so they can emit lifecycle/cue notifications without linking api.c.
 */
typedef struct skred_event_sink {
  void *user;
  void (*voice_source)(void *user, int voice, int pattern, int step, int tag, uint32_t opcode);
  void (*voice_reset)(void *user, int voice);
  void (*voice_event)(void *user, uint32_t type, uint64_t sample, int voice);
  void (*user_event)(void *user, uint64_t sample, int voice, int pattern,
                     int step, int tag, uint32_t opcode, int id,
                     int value_count, const double *value);
  void (*pattern_event)(void *user, uint32_t type, uint64_t sample, int pattern, int step);
  void (*cue_event)(void *user, uint64_t sample, int voice, int wave, int cue_index,
                    uint32_t cue_start, uint32_t cue_end, uint32_t cue_type);
  void (*rack_event)(void *user, uint32_t type, uint64_t sample, int id,
                     int step, int tag, double value);
} skred_event_sink_t;

void skred_control_voice_source(int voice, int pattern, int step, int tag,
  uint32_t opcode);
void skred_control_voice_reset(int voice);
void skred_control_voice_event(uint32_t type, uint64_t sample, int voice);
void skred_control_user_event(uint64_t sample, int voice, int pattern,
  int step, int tag, uint32_t opcode, int id, int value_count,
  const double *value);
void skred_control_pattern_event(uint32_t type, uint64_t sample, int pattern,
  int step);
void skred_control_midi_event(int type, int channel, int data1, int data2);
void skred_control_cue_event(uint64_t sample, int voice, int wave, int cue_index,
  uint32_t cue_start, uint32_t cue_end, uint32_t cue_type);
void skred_control_rack_event(uint32_t type, uint64_t sample, int id,
  int step, int tag, double value);

#ifdef __cplusplus
}
#endif

#endif
