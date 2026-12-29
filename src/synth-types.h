#ifndef SKRED_SYNTH_TYPES_H
#define SKRED_SYNTH_TYPES_H

#include "portable_atomic.h"

#define SKRED_DEFAULT_SAMPLE_RATE (44100)
#define MAIN_SAMPLE_RATE (skred_global_engine.sample_rate)
#define SK_ENG_SR(eng) (((eng) && (eng)->sample_rate > 0) ? (eng)->sample_rate : skred_global_engine.sample_rate)
#define VOICE_MAX (256)
#define AUDIO_CHANNELS (2)
#define RECORD_TRACK_MAX (4)
#define RECORD_TRACK_COUNT (RECORD_TRACK_MAX + 1)
#define RECORD_CHANNELS (RECORD_TRACK_COUNT * AUDIO_CHANNELS)
#define SYNTH_FRAMES_PER_CALLBACK (128)
#define SYNTH_VOICE_LINKS_MAX (6)
#define VOICE_LINKS_MAX SYNTH_VOICE_LINKS_MAX

#define NEG_60_DB (-60.0f)
#define NEG_60_DB_AS_LINEAR (0.001)
#define SILENT NEG_60_DB

#ifndef SIZE_SINE
#define SIZE_SINE (4096)
#endif


typedef struct {
    int slot;
    const char *name;
    int size;
    float sample_rate;
    int loop_start;
    int loop_end;
    int one_shot;
    const float *data;
} static_wave_meta_t;

typedef enum {
  OSC_SOURCE_POLYBLEP = 0, /* Analytic Bandlimited (Saw, Pulse/PWM, Tri) */
  OSC_SOURCE_WAVETABLE = 1,/* Single-cycle periodic tables (DWG, ESQ-1, Sine, ksynth) */
  OSC_SOURCE_SAMPLE = 2,   /* Multi-sample PCM (Drums, external audio files) */
  OSC_SOURCE_NOISE = 3,    /* Procedural noise (clocked LFSR, white noise) */
  OSC_SOURCE_CAPTURE = 4,  /* Real-time audio line-in / ADC stream */
  OSC_SOURCE_UTILITY = 5   /* Procedural utility (silence, unity, impulse, metro, delay tap, control) */
} osc_source_type_t;

typedef enum {
  OSC_PLAYBACK_GENERAL = 0,
  OSC_PLAYBACK_CYCLE_SIMPLE = 1
} osc_playback_class_t;

typedef enum {
  PITCH_MODE_FREQ = 0,
  PITCH_MODE_NOTE = 1
} pitch_mode_t;

enum {
  WAVE_TABLE_SINE,     // 0
  WAVE_TABLE_SQR,      // 1 (PolyBLEP Pulse/PWM)
  WAVE_TABLE_SAW_DOWN, // 2 (PolyBLEP Saw Down)
  WAVE_TABLE_SAW_UP,   // 3 (PolyBLEP Saw Up)
  WAVE_TABLE_TRI,      // 4 (PolyBLEP Triangle)
  WAVE_TABLE_NOISE,    // 5 (Clocked LFSR Noise)
  WAVE_TABLE_NOISE_ALT,// 6 (White Noise)
  WAVE_TABLE_CAP_1,    // 7: input left / stereo
  WAVE_TABLE_CAP_2,    // 8: input right
  WAVE_TABLE_SILENCE,  // 9: DC 0.0 (Mute / zero reference)
  WAVE_TABLE_UNITY,    // 10: DC +1.0 (CV / envelope generator)
  WAVE_TABLE_IMPULSE,  // 11: Dirac delta click (filter ping / KS pluck)
  WAVE_TABLE_METRO,    // 12: BPM clock / metronome pulse
  WAVE_TABLE_DELAY_TAP,// 13: Delay return tap (feedback loop)
  WAVE_TABLE_CONTROL,  // 14: MIDI CC / control plane stream

  WAVE_TABLE_KRG1 = 15,
  WAVE_TABLE_KRG2,  // 16
  WAVE_TABLE_KRG3,  // 17
  WAVE_TABLE_KRG4,  // 18
  WAVE_TABLE_KRG5,  // 19
  WAVE_TABLE_KRG6,  // 20
  WAVE_TABLE_KRG7,  // 21
  WAVE_TABLE_KRG8,  // 22
  WAVE_TABLE_KRG9,  // 23
  WAVE_TABLE_KRG10, // 24
  WAVE_TABLE_KRG11, // 25
  WAVE_TABLE_KRG12, // 26
  WAVE_TABLE_KRG13, // 27
  WAVE_TABLE_KRG14, // 28
  WAVE_TABLE_KRG15, // 29
  WAVE_TABLE_KRG16, // 30
  WAVE_TABLE_KRG17, // 31
  WAVE_TABLE_KRG18, // 32
  WAVE_TABLE_KRG19, // 33
  WAVE_TABLE_KRG20, // 34
  WAVE_TABLE_KRG21, // 35
  WAVE_TABLE_KRG22, // 36
  WAVE_TABLE_KRG23, // 37
  WAVE_TABLE_KRG24, // 38
  WAVE_TABLE_KRG25, // 39
  WAVE_TABLE_KRG26, // 40
  WAVE_TABLE_KRG27, // 41
  WAVE_TABLE_KRG28, // 42
  WAVE_TABLE_KRG29, // 43
  WAVE_TABLE_KRG30, // 44
  WAVE_TABLE_KRG31, // 45
  WAVE_TABLE_KRG32, // 46
  WAVE_TABLE_COSINE = 47,
  WAVE_TABLE_CENTERED_PULSE = 48,
  WAVE_TABLE_KRG2_CENTERED = 49,

  WAVE_TABLE_ESQ1_01 = 50,
  WAVE_TABLE_ESQ1_02, WAVE_TABLE_ESQ1_03, WAVE_TABLE_ESQ1_04, WAVE_TABLE_ESQ1_05,
  WAVE_TABLE_ESQ1_06, WAVE_TABLE_ESQ1_07, WAVE_TABLE_ESQ1_08, WAVE_TABLE_ESQ1_09,
  WAVE_TABLE_ESQ1_10, WAVE_TABLE_ESQ1_11, WAVE_TABLE_ESQ1_12, WAVE_TABLE_ESQ1_13,
  WAVE_TABLE_ESQ1_14, WAVE_TABLE_ESQ1_15, WAVE_TABLE_ESQ1_16, WAVE_TABLE_ESQ1_17,
  WAVE_TABLE_ESQ1_18, WAVE_TABLE_ESQ1_19, WAVE_TABLE_ESQ1_20, WAVE_TABLE_ESQ1_21,
  WAVE_TABLE_ESQ1_22, WAVE_TABLE_ESQ1_23, WAVE_TABLE_ESQ1_24, WAVE_TABLE_ESQ1_25,
  WAVE_TABLE_ESQ1_26, WAVE_TABLE_ESQ1_27, WAVE_TABLE_ESQ1_28, WAVE_TABLE_ESQ1_29,
  WAVE_TABLE_ESQ1_30, WAVE_TABLE_ESQ1_31, WAVE_TABLE_ESQ1_32, // 81

  WAVE_TABLE_DRUM_01 = 82,
  WAVE_TABLE_DRUM_02, WAVE_TABLE_DRUM_03, WAVE_TABLE_DRUM_04, WAVE_TABLE_DRUM_05,
  WAVE_TABLE_DRUM_06, WAVE_TABLE_DRUM_07, WAVE_TABLE_DRUM_08, WAVE_TABLE_DRUM_09,
  WAVE_TABLE_DRUM_10, WAVE_TABLE_DRUM_11, WAVE_TABLE_DRUM_12, WAVE_TABLE_DRUM_13,
  WAVE_TABLE_DRUM_14, WAVE_TABLE_DRUM_15, WAVE_TABLE_DRUM_16, WAVE_TABLE_DRUM_17,
  WAVE_TABLE_DRUM_18, // 99

  EXT_SAMPLE_000 = 300,        // 300
  EXT_SAMPLE_999 = 300 + 999,  // 1299
  WAVE_TABLE_MAX
};

#define WAVE_TABLE_CAPTURE_FIRST WAVE_TABLE_CAP_1
#define WAVE_TABLE_CAPTURE_LAST WAVE_TABLE_CAP_2
#define WAVE_TABLE_CAPTURE_CHANNELS 2
#define WAVE_TABLE_CAP_LEFT WAVE_TABLE_CAP_1
#define WAVE_TABLE_CAP_RIGHT WAVE_TABLE_CAP_2

#define WAVE_TABLE_RESERVED_9  WAVE_TABLE_SILENCE
#define WAVE_TABLE_RESERVED_10 WAVE_TABLE_UNITY
#define WAVE_TABLE_RESERVED_11 WAVE_TABLE_IMPULSE
#define WAVE_TABLE_RESERVED_12 WAVE_TABLE_METRO
#define WAVE_TABLE_RESERVED_13 WAVE_TABLE_DELAY_TAP
#define WAVE_TABLE_RESERVED_14 WAVE_TABLE_CONTROL

#define WAVE_TABLE_CAP_3 WAVE_TABLE_SILENCE
#define WAVE_TABLE_CAP_4 WAVE_TABLE_UNITY
#define WAVE_TABLE_CAP_5 WAVE_TABLE_IMPULSE
#define WAVE_TABLE_CAP_6 WAVE_TABLE_METRO
#define WAVE_TABLE_CAP_7 WAVE_TABLE_DELAY_TAP
#define WAVE_TABLE_CAP_8 WAVE_TABLE_CONTROL

enum {
  FILTER_LOWPASS = 1,
  FILTER_HIGHPASS = 2,
  FILTER_BANDPASS = 3,
  FILTER_NOTCH = 4,
  FILTER_ALL_PASS = 5,
  FILTER_LP_BP = 6,
};

// TPT State-Variable Filter state structure
typedef struct {
  float ic1eq, ic2eq;  // Integrator states
  float a1, a2, a3;    // TPT SVF coefficients
  float k;             // Damping (1 / Q)
  int mode;            // Cached base mode (1..6)

  // Parameter tracking for coefficient updates
  float last_freq;
  float last_resonance;
  int last_mode;
  float drive;  // cached per-character soft-clip amount; 0 = bypass (character 0)
} mmf_t;
typedef mmf_t skred_filter_t;

#include <stdint.h> // for uint64_t

#define WAVE_NAME_MAX (16+1)
typedef char wave_name_t[WAVE_NAME_MAX];

#ifndef SKRED_TEXT_T_DEFINED
#define SKRED_TEXT_T_DEFINED
#define TEXT_MAX (32+1)
typedef char text_t[TEXT_MAX];
#endif

enum {
  SAMPLE_STATE_IDLE = 0,
  SAMPLE_STATE_ARMED,
  SAMPLE_STATE_RECORDING,
  SAMPLE_STATE_COMPLETE
};

enum {
  SAMPLE_SOURCE_DRY = 0,
  SAMPLE_SOURCE_VOICE,
  SAMPLE_SOURCE_MASTER,
  SAMPLE_SOURCE_INPUT
};

typedef struct {
  int capacity; /* frames; storage is allocated for up to stereo */
  atomic_int_t state;
  int source;
  int source_voice;
  atomic_int_t frames; /* frames remaining while recording */
  int channels;
  int ptr;      /* frames written */
  int len;      /* completed frames */
  float *where;
  int offset;
  int trim;
} synth_sample_t;

typedef struct {
  float *frames;
  int channels;
} synth_record_bus_t;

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

/* Canonical type aliases for public API and client clarity */
typedef static_wave_meta_t skred_wave_meta_t;
typedef synth_sample_t skred_sample_t;
typedef synth_record_bus_t skred_record_bus_t;

#endif /* SKRED_SYNTH_TYPES_H */
