#ifndef SKRED_SYNTH_STATE_H
#define SKRED_SYNTH_STATE_H

/*
 * synth-state.h — heap-allocated parallel arrays for voice and wave state.
 *
 * All pointers are NULL until synth_alloc_voices() / synth_alloc_waves()
 * are called from synth_init().  They are set back to NULL by
 * synth_free_voices() / synth_free_waves() called from synth_free().
 *
 * Layout is struct-of-arrays (SoA).  This is intentional:
 *   - Contiguous same-type data lets the auto-vectorizer load full SIMD
 *     registers across voices (e.g. 4 or 8 floats at once).
 *   - Array-of-structs (AoS) would interleave fields and defeat this.
 *
 * Access:  sv.phase[v],  sw.data[w]
 * This is a direct drop-in for the old globals voice_phase[v], wave_table_data[w].
 *
 * Naming and indexing conventions throughout the DSP engine:
 *   - sv: global synthesizer voices state (synth_voices_t)
 *   - sw: global synthesizer wavetable state (synth_waves_t)
 *   - v: voice index (0 .. synth_config.voice_max - 1)
 *   - w: wavetable slot index (0 .. synth_config.wave_table_max - 1)
 *   - f: frequency in Hz (or normalized floating-point parameter)
 *   - p: sequencer pattern index (0 .. PATTERNS_MAX - 1)
 *   - s: sequencer step index (0 .. STEP_MAX - 1)
 *   - engine: active skred_engine_t context
 *
 * The audio callback must NEVER call malloc/free.  These pointers are
 * populated once at init time and then treated as plain C arrays for the
 * lifetime of the engine.
 *
 * Voice counts are always rounded to a multiple of VOICE_ALIGN (see
 * synth-config.h).  Extra voices beyond the user-requested count are
 * zeroed by calloc and produce silence without any special-casing here.
 */

#include "synth-config.h"
#include "synth-types.h"   /* mmf_t, wave_name_t */
#include "portable_atomic.h"
#include "sk_meta.h"

#include <time.h>          /* struct timespec (voice_mark_a/b) */

/* To aggregate polyphony state into the engine */
#include "polyphony.h"
#include "sk_dsp_grain.h"

#define SK_LIVE_GRAIN_RING_SIZE 16384

typedef struct {
    float live_ring[2][SK_LIVE_GRAIN_RING_SIZE];
    uint32_t live_write;
    sk_grain_state_t voice_state[VOICE_MAX_HARD_LIMIT];
    double voice_scanned[VOICE_MAX_HARD_LIMIT];
} sk_grain_engine_state_t;

#define CHORUS_BUF_SIZE 4096
#define REVERB_NUM_COMBS     4
#define REVERB_NUM_ALLPASSES 2
#define REVERB_COMB_MAX      4096
#define REVERB_AP_MAX        1024

typedef struct {
    int   write_idx;
    float lfo_phase;
    float rate_hz;
    float depth_ms;
    float level;
    float feedback;
    int   active;
    int   silent_frames;
    float buf_l[CHORUS_BUF_SIZE];
    float buf_r[CHORUS_BUF_SIZE];
} sk_chorus_state_t;

typedef struct {
    int   comb_len_l[REVERB_NUM_COMBS];
    int   comb_len_r[REVERB_NUM_COMBS];
    int   comb_idx_l[REVERB_NUM_COMBS];
    int   comb_idx_r[REVERB_NUM_COMBS];
    float comb_lp_l[REVERB_NUM_COMBS];
    float comb_lp_r[REVERB_NUM_COMBS];

    int   ap_len_l[REVERB_NUM_ALLPASSES];
    int   ap_len_r[REVERB_NUM_ALLPASSES];
    int   ap_idx_l[REVERB_NUM_ALLPASSES];
    int   ap_idx_r[REVERB_NUM_ALLPASSES];

    int   type;
    float level;
    float damp;
    float room;
    int   cached_sr;
    int   active;
    int   silent_frames;

    float comb_l[REVERB_NUM_COMBS][REVERB_COMB_MAX];
    float comb_r[REVERB_NUM_COMBS][REVERB_COMB_MAX];
    float ap_l[REVERB_NUM_ALLPASSES][REVERB_AP_MAX];
    float ap_r[REVERB_NUM_ALLPASSES][REVERB_AP_MAX];
} sk_reverb_state_t;

typedef struct {
    int   enabled;
    float ceiling_db;
    float ceiling;
    float env;
    float gr_db;
} sk_limiter_state_t;

#define DELAY_MAX_FRAMES (65536)
#define DELAY_BUS_COUNT (4)
#define DELAY_TIME_SMOOTHING (0.0008f)   // one-pole coeff, avoids zipper clicks on time changes

typedef struct {
    float buffer[DELAY_MAX_FRAMES];
    float buffer_r[DELAY_MAX_FRAMES];   // only written/read when pingpong == 1
    int write;
    int write_r;
    int active;
    int idle_frames;
    float lfo_phase;
    int coarse;
    int fine;
    int feedback;
    int mod_freq;
    int mod_depth;
    int level;
    int damping;      // 0-15, feedback lowpass amount
    int hp;           // 0-15, feedback highpass amount
    int freeze;       // 0/1, infinite repeat toggle
    int pingpong;     // 0/1, cross-channel feedback
    int bits;         // 0 = default (12-bit), else 1-16 explicit depth
    int native;       // 0 = quantize (default), 1 = bypass entirely
    float base_frames;
    float base_frames_target;   // delay_process ramps base_frames toward this
    float feedback_gain;
    float lfo_phase_inc;
    float mod_depth_frames;
    float stereo_offset_frames;
    float wet;
    float damping_coeff;
    float hp_coeff;
    float lp_state[2];    // [0]=mono/left, [1]=right (pingpong only)
    float hp_state[2];
    float hp_prev[2];
    float quant_levels;   // cached: (2^(effective_bits-1))-1, only used when !native
    float last_out_l;
    float last_out_r;
} delay_bus_t;

/* ------------------------------------------------------------------ */
/* Voice state                                                         */
/* ------------------------------------------------------------------ */

typedef struct {

    /* --- oscillator / playback core (hot path, vectorize across voices) --- */
    double * restrict phase;
    float  * restrict phase_inc;
    float ** restrict table;        /* per-voice pointer to wave data */
    float ** restrict table_right;  /* per-voice pointer to right channel (NULL if mono) */
    int    * restrict source_type;  /* osc_source_type_t */
    int    * restrict mip_level;    /* active mip level (0..7) or -1 */
    int    * restrict table_size;
    float  * restrict table_rate;
    float  * restrict table_size_rate;
    int    * restrict playback_class;
    float  * restrict sample_r;     /* voice right channel sample for stereo */

    /* Diagnostics */
    uint64_t * restrict latency_timestamp_ns;

    int    * restrict noise_type;
    int    * restrict noise_bits;
    int    * restrict noise_tap;
    int    * restrict noise_dac;
    int    * restrict noise_lfsr;
    float  * restrict noise_sample;
    float  * restrict noise_mix;
    int    * restrict noise_source;

    int    * restrict one_shot;
    int    * restrict finished;
    int    * restrict direction;          /* 0 forward, 1 backward, 2 ping-pong */
    int    * restrict pingpong_reverse;   /* runtime leg for direction 2 */
    int    * restrict loop_enabled;
    int    * restrict loop_count;          /* configured wraps; 0 = unlimited */
    int    * restrict loop_bounded;        /* active note uses loop_remaining */
    int    * restrict loop_remaining;      /* wraps left for the active note */
    int    * restrict loop_active;         /* runtime loop state */
    int    * restrict loop_stop_requested; /* leave loop at next boundary */
    int    * restrict loop_release_tail;   /* l0 exits sample loop into tail */
    int    * restrict loop_ended;           /* boundary event for envelopes */
    int    * restrict loop_start;
    int    * restrict loop_end;
    float  * restrict loop_start_f;
    float  * restrict loop_end_f;
    int    * restrict loop_valid;
    int    * restrict loop_length;
    int    * restrict loop_override;

    int    * restrict wave_range_start;
    int    * restrict wave_range_end;
    float  * restrict wave_range_start_f;
    float  * restrict wave_range_end_f;
    int    * restrict wave_range_override;

    /* --- amplitude / pan (hot path) --- */
    float  * restrict amp;
    float  * restrict user_amp;
    float  * restrict pan;
    float  * restrict pan_left;
    float  * restrict pan_right;
    float  * restrict delay_send;
    float  * restrict chorus_send;
    float  * restrict reverb_send;
    float  * restrict freq_ratio;
    float  * restrict freq_offset_hz;

    /* --- per-voice output sample --- */
    float  * restrict sample;

    /* --- pitch / tuning --- */
    float  * restrict freq;
    float  * restrict note;
    float  * restrict midi_note;
    float  * restrict last_midi_note;
    float  * restrict last_midi_cents;
    int    * restrict pitch_mode;
    float  * restrict midi_transpose;
    float  * restrict midi_cents;
    float  * restrict humanize_vel;
    float  * restrict humanize_cents;
    float  * restrict offset_hz;
    float  * restrict freq_scale;
    float  * restrict link_midi[SYNTH_VOICE_LINKS_MAX];
    float  * restrict link_velo[SYNTH_VOICE_LINKS_MAX];
    /* hard-sync targets: when this voice's oscillator wraps, the phase of
       each listed voice is reset. -1 = unused. Set with HS v1,v2,... */
    float  * restrict link_sync[SYNTH_VOICE_LINKS_MAX];
    float  * restrict sync_blep;
    float  * restrict link_trig;
    uint64_t  * restrict link_trig_samp;
    float  * restrict freq_bend;
    float  * restrict freq_bend_range;
    float  * restrict freq_bend_offset;
    float  * restrict amp_bend;
    float  * restrict amp_bend_range;
    float  * restrict amp_bend_offset;

    /* --- config flags --- */
    int    * restrict wave_table_index;
    int    * restrict disconnect;
    int    * restrict control_events;
    /* 0 = master only; 1..RECORD_TRACK_MAX = additional stereo stem. */
    int    * restrict record;
    atomic_int_t * restrict record_pending;
    int    * restrict interpolate;
    int    * restrict phase_reset;
    int    * restrict channel_pair;   /* 0 = pair 0 (ch 0+1), 1 = pair 1 (ch 2+3), etc. */
    int    * restrict paused;        /* 1 = voice playback is paused (phase frozen) */
    float  * restrict pause_gain;    /* micro-fade ramp: 1.0 (playing) <-> 0.0 (paused) */
    int    * restrict cue_cursor;    /* index of next cue point to cross (0..num_cues-1) */

    int             * restrict mark_go;
    struct timespec * restrict mark_a;
    struct timespec * restrict mark_b;

    int    * restrict quantize;

    int    * restrict cz_mode;
    float  * restrict cz_distortion;
    int    * restrict cz_mod_osc;
    float  * restrict cz_mod_depth;

    int        * restrict use_freq_envelope;
    float      * restrict freq_env_depth;
    int        * restrict use_cz_envelope;
    float      * restrict cz_env_depth;

    float  * restrict filter_freq;
    float  * restrict filter_res;
    int    * restrict filter_mode;
    float  * restrict filter_drive;
    mmf_t  * restrict filter;
    int        * restrict use_filter_envelope;
    float      * restrict filter_env_depth;
    float      * restrict filter_keytrack;
    int        * restrict filter_update_counter;

    int        * restrict amp_envelope_mode;
    int        * restrict use_amp_envelope;

    float      * restrict amp_env_val;
    float      * restrict filter_env_val;
    float      * restrict freq_env_val;
    float      * restrict cz_env_val;
    float      * restrict pwm_env_val;
    float      * restrict amp_lfo_val;
    float      * restrict filter_lfo_val;
    float      * restrict freq_lfo_val;
    float      * restrict cz_lfo_val;
    float      * restrict pwm_lfo_val;
    int        * restrict grain_enable;
    float      * restrict grain_size_ms;
    float      * restrict grain_pitch;
    float      * restrict grain_tempo;
    float      * restrict grain_jitter_ms;
    float      * restrict env_velocity;
    uint8_t    * restrict amp_env_was_active;

    int    * restrict glissando_enable;
    int    * restrict glissando_mode;
    float  * restrict glissando_delta;
    float  * restrict glissando_speed;
    float  * restrict glissando_target;
    float  * restrict glissando_time;

    int    * restrict smoother_enable;
    int    * restrict smoother_mode;
    float  * restrict smoother_delta;
    float  * restrict smoother_gain;
    float  * restrict smoother_smoothing;

    float  * restrict sample_hold;
    int    * restrict sample_hold_count;
    float  * restrict sample_hold_ratio;
    int    * restrict sample_hold_mode;
    float  * restrict sample_hold_smooth;
    int    * restrict sample_hold_jitter_target;

    int    * restrict freq_mod_osc;
    float  * restrict freq_mod_depth;
    float  * restrict freq_mod_adder;
    int    * restrict freq_mod_mode;
    float  * restrict freq_mod_feedback;
    float  * restrict freq_mod_feedback_z1;
    float  * restrict freq_mod_feedback_z2;
    int    * restrict amp_mod_osc;
    float  * restrict amp_mod_depth;
    float  * restrict amp_mod_adder;

    int    * restrict ring_osc;
    float  * restrict ring_amount;

    float  * restrict pulse_width;
    int    * restrict pwm_mod_osc;
    float  * restrict pwm_mod_depth;
    int    * restrict use_pwm_envelope;
    float  * restrict pwm_env_depth;

    text_t * restrict text;
} synth_voices_t;

/* ------------------------------------------------------------------ */
/* Wave table state                                                    */
/* ------------------------------------------------------------------ */

#define WAVETABLE_MIP_LEVELS 8

typedef struct {

    float      ** restrict data;
    float      ** restrict data_right;  /* Planar right channel (NULL for mono) */
    float     *** restrict channels_data; /* Planar channels for multi-channel waves */
    int         * restrict channels;    /* 1 = mono, 2 = stereo, N = multi-channel */
    float      ** restrict mip_data[WAVETABLE_MIP_LEVELS];
    int         * restrict mip_levels;
    double     ** restrict harmonics;
    int         * restrict num_harmonics;
    int         * restrict size;
    float       * restrict rate;
    int         * restrict one_shot;
    int         * restrict loop_enabled;
    int         * restrict loop_start;
    int         * restrict loop_end;
    float       * restrict midi_note;
    float       * restrict offset_hz;
    float       * restrict direction;
    int         * restrict is_heap;
    int         * restrict refcount;
    int         * restrict readonly;
    wave_name_t * restrict name;
    float       * restrict eval_ms;
    const char ** restrict source;
    int         * restrict source_is_heap;
    sk_cue_t   ** restrict cues;
    int         * restrict num_cues;

} synth_waves_t;

/* ------------------------------------------------------------------ */
/* Engine Context                                                      */
/* ------------------------------------------------------------------ */

typedef struct skred_engine_s {
    /* Audio configuration */
    synth_config_t config;
    int sample_rate;
    atomic_uint64_t sample_count;
    atomic_int_t active_voices_count;

    /* Allocations */
    synth_voices_t sv;
    synth_waves_t sw;

    /* Volumes and globals from synth.h */
    float volume_user;
    float volume_final;
    float volume_smoother_gain;
    float volume_smoother_smoothing;
    
    /* Diagnostics / Latency */
    int ping_requested;
    float volume_threshold;
    float volume_smoother_higher_smoothing;

    /* Polyphony state */
    poly_group_t poly_group[SKRED_POLY_GROUP_MAX];
    poly_pool_t poly_pool[SKRED_POLY_POOL_MAX];

    /* Buffer sizes */
    int requested_frames_per_callback;
    int frames_per_callback;

    /* Lightweight real-time scope tap (power-of-2 ring buffer) */
    atomic_int_t scope_tap_source;
    atomic_int_t scope_tap_index;
    atomic_uint64_t scope_tap_write_pos;
    float scope_tap_ring_l[4096];
    float scope_tap_ring_r[4096];

    /* Per-engine master FX buses & limiter */
    sk_chorus_state_t chorus;
    sk_reverb_state_t reverb;
    sk_limiter_state_t limiter;
    sk_grain_engine_state_t grain;
    delay_bus_t delay_bus[DELAY_BUS_COUNT];

    /* Per-engine automation runtime & RNG/envelope scratch */
    struct sk_auto_rt_s *auto_rt;
    void *auto_env;
    float (*env_block_buf)[5][128];
    uint64_t synth_random;
    int synth_random_inited;
} skred_engine_t;

extern skred_engine_t skred_global_engine;

// Explicit engine-context accessors (defined before legacy sv/sw/synth_config macros).
static inline synth_voices_t *sk_eng_sv(skred_engine_t *eng) { return &eng->sv; }
static inline const synth_voices_t *sk_eng_sv_c(const skred_engine_t *eng) { return &eng->sv; }
static inline synth_waves_t *sk_eng_sw(skred_engine_t *eng) { return &eng->sw; }
static inline const synth_waves_t *sk_eng_sw_c(const skred_engine_t *eng) { return &eng->sw; }
static inline synth_config_t *sk_eng_cfg(skred_engine_t *eng) { return &eng->config; }
static inline const synth_config_t *sk_eng_cfg_c(const skred_engine_t *eng) { return &eng->config; }
#define SK_ENG_SV(eng) (*sk_eng_sv(eng))
#define SK_ENG_SV_C(eng) (*sk_eng_sv_c(eng))
#define SK_ENG_SW(eng) (*sk_eng_sw(eng))
#define SK_ENG_SW_C(eng) (*sk_eng_sw_c(eng))
#define SK_ENG_CFG(eng) (*sk_eng_cfg(eng))
#define SK_ENG_CFG_C(eng) (*sk_eng_cfg_c(eng))
static inline int sk_voice_invalid(const skred_engine_t *eng, int v) {
    return v < 0 || v >= SK_ENG_CFG_C(eng).voice_max;
}
static inline int sk_wave_invalid(const skred_engine_t *eng, int w) {
    return w < 0 || w >= SK_ENG_CFG_C(eng).wave_table_max;
}

static inline void sk_eng_reset_runtime(skred_engine_t *eng, float volume_default, int frames_per_cb, int default_sr) {
    if (eng->sample_rate == 0) eng->sample_rate = default_sr;
    eng->requested_frames_per_callback = frames_per_cb;
    eng->frames_per_callback = 0;
    eng->volume_user = volume_default;
    eng->volume_final = 1.0f;
    eng->volume_smoother_gain = 0.0f;
    eng->volume_smoother_smoothing = 0.002f;
    eng->volume_threshold = 0.05f;
    eng->volume_smoother_higher_smoothing = 0.3f;
    eng->sample_count = 0;
    if (eng->chorus.rate_hz <= 0.0f) {
        eng->chorus.rate_hz = 0.65f;
        eng->chorus.depth_ms = 3.5f;
        eng->chorus.level = 0.7f;
        eng->chorus.feedback = 0.15f;
    }
    if (eng->reverb.room <= 0.0f) {
        eng->reverb.type = 1;
        eng->reverb.level = 0.6f;
        eng->reverb.damp = 0.35f;
        eng->reverb.room = 0.84f;
    }
    if (eng->limiter.ceiling <= 0.0f) {
        eng->limiter.ceiling_db = -1.0f;
        eng->limiter.ceiling = 0.8912509f;
    }
}

// Legacy global sv/sw macros have been retired; use SK_ENG_SV(&skred_global_engine) / SK_ENG_SW(&skred_global_engine).



/*
 * Use this everywhere you need the voice count inside the audio callback.
 * Loads from a local, applies an alignment hint so the compiler can emit
 * unconditional vector code without a scalar remainder loop.
 */
static inline int synth_voice_count(void) {
    int n = skred_global_engine.config.voice_max;
    /* Alignment hint — cost: zero at runtime on already-aligned data. */
#if defined(__clang__)
    __builtin_assume(n % VOICE_ALIGN == 0);
#elif defined(__GNUC__) && __GNUC__ >= 13
    __attribute__((assume(n % VOICE_ALIGN == 0)));
#else
    /* Mask forces low bits to zero; compiler infers no remainder loop needed. */
    n = n & ~(VOICE_ALIGN - 1);
#endif
    return n;
}

#endif /* SKRED_SYNTH_STATE_H */
