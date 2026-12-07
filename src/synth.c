#include <float.h>
#include <limits.h>
#include <string.h>
#include <stdbool.h>
#include <stdio.h>

#include "synth-types.h"

#include "synth-config.h"
#include "synth-state.h"
#include "synth.h"
#include "synth-internal.h"
#include "synth-alloc.h"

#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>

#include "portable_atomic.h"
#include "control-events.h"
#include "sk_dsp.h"
#include "seq.h"
#include "automation-runtime.h"

#define SAMPLE_COUNT_PUT(n) atomic_store_uint64(&synth_sample_count, n)
#define SAMPLE_COUNT_GET() atomic_load_uint64(&synth_sample_count)
#define SAMPLE_COUNT_ADD(n) atomic_fetch_add_uint64(&synth_sample_count, n)

#define VOLUME_DEFAULT (-6.0f)
#define DB_TO_LINEAR(v) sk_db_to_linear(v)
#define SYNTH_INVALID_VOICE SK_ERR_INVALID_VOICE

static int verbose = 0;

int volume_set(float v);
float volume_get(void);
float envelope_step_e(envelope_t *e, uint64_t current_sample);
void osc_set_freq(skred_engine_t *engine, int v, float f);
static void synth_track_defaults(void);

int synth_sample_rate_set(int sample_rate) {
  if (sample_rate < 1) sample_rate = SKRED_DEFAULT_SAMPLE_RATE;
  int old_rate = synth_sample_rate;
  synth_sample_rate = sample_rate;
  if (old_rate != sample_rate && sw.data) {
    for (int w = 0; w < synth_config.wave_table_max; w++) {
      if (sw.data[w] && (sw.rate[w] == (float)old_rate || sw.rate[w] <= 0.0f)) {
        sw.rate[w] = (float)sample_rate;
      }
    }
    for (int v = 0; v < synth_config.voice_max; v++) {
      if (sv.table_rate) {
        if (sv.table_rate[v] == (float)old_rate) sv.table_rate[v] = (float)sample_rate;
        sv.table_size_rate[v] = (float)sv.table_size[v] / (float)sample_rate;
        float f = sv.freq[v] > 0.0f ? sv.freq[v] : 440.0f;
        osc_set_freq(&skred_global_engine, v, f);
      }
    }
  }
  return synth_sample_rate;
}

int synth_sample_rate_get(void) {
  return synth_sample_rate;
}


void synth_init(int vc) {
  if (synth_sample_rate == 0) synth_sample_rate = SKRED_DEFAULT_SAMPLE_RATE;
  requested_synth_frames_per_callback = SYNTH_FRAMES_PER_CALLBACK;
  synth_frames_per_callback = 0;
  volume_user = VOLUME_DEFAULT;
  volume_final = 1.0f;
  volume_smoother_gain = 0.0f;
  volume_smoother_smoothing = 0.002f;
  volume_threshold = 0.05f;
  volume_smoother_higher_smoothing = 0.3f;

  SAMPLE_COUNT_PUT(0);

  if (synth_config.wave_table_max == 0)
    synth_config_defaults();

  synth_config_set_voices(vc);
  if (verbose) printf("# vc = %d\n", vc);

  if (verbose) printf("# synth_config.voice_max = %d\n", synth_config.voice_max);
  if (verbose) printf("# synth_config.wave_table_max = %d\n", synth_config.wave_table_max);

  synth_alloc_voices(synth_config.voice_max);
  synth_alloc_waves(synth_config.wave_table_max);
  auto_runtime_init(synth_config.voice_max);

  if (verbose) printf("# synth_config.voice_max = %d\n", synth_config.voice_max);
  if (verbose) printf("# synth_config.wave_table_max = %d\n", synth_config.wave_table_max);

  volume_set(VOLUME_DEFAULT);
  memset(delay_bus, 0, sizeof(delay_bus));
  for (int bus = 0; bus < DELAY_BUS_COUNT; bus++) {
    delay_cache_params(&skred_global_engine, &delay_bus[bus]);
    delay_bus[bus].base_frames = delay_bus[bus].base_frames_target;
  }
  synth_track_defaults();
}


void synth_free(void) {
  auto_runtime_free();
  synth_free_voices();
  synth_free_waves();
}

static float track_volume_db[RECORD_TRACK_COUNT];
static float track_volume_linear[RECORD_TRACK_COUNT];
static text_t track_name[RECORD_TRACK_COUNT];
static int track_defaults_loaded;

static int synth_track_invalid(int track) {
  return track < 0 || track > RECORD_TRACK_MAX;
}

static void synth_track_defaults(void) {
  for (int track = 0; track <= RECORD_TRACK_MAX; track++) {
    track_volume_db[track] = VOLUME_DEFAULT;
    track_volume_linear[track] = DB_TO_LINEAR(VOLUME_DEFAULT);
    track_name[track][0] = '\0';
  }
  snprintf(track_name[0], TEXT_MAX, "master");
  track_defaults_loaded = 1;
}

static void synth_track_ensure_defaults(void) {
  if (!track_defaults_loaded) synth_track_defaults();
}

int synth_record_track_set(int voice, int track) {
  if (voice < 0 || voice >= synth_config.voice_max ||
      track < 0 || track > RECORD_TRACK_MAX) {
    return -1;
  }
  atomic_store_int(&sv.record_pending[voice], track);
  return 0;
}

int synth_record_track_get(int voice) {
  if (voice < 0 || voice >= synth_config.voice_max) return -1;
  return atomic_load_int(&sv.record_pending[voice]);
}

int synth_track_volume_set(int track, float db) {
  if (synth_track_invalid(track) || !isfinite(db)) return -1;
  synth_track_ensure_defaults();
  track_volume_db[track] = db;
  track_volume_linear[track] = DB_TO_LINEAR(db);
  return 0;
}

float synth_track_volume_db_get(int track) {
  if (synth_track_invalid(track)) return 0.0f;
  synth_track_ensure_defaults();
  if (track == 0) return volume_user;
  return track_volume_db[track];
}

float synth_track_volume_linear_get(int track) {
  if (synth_track_invalid(track)) return 0.0f;
  synth_track_ensure_defaults();
  if (track == 0) return volume_final;
  return track_volume_linear[track];
}

int synth_track_name_set(int track, const char *name) {
  if (synth_track_invalid(track) || !name) return -1;
  synth_track_ensure_defaults();
  snprintf(track_name[track], TEXT_MAX, "%s", name);
  return 0;
}

const char *synth_track_name_get(int track) {
  if (synth_track_invalid(track)) return "";
  synth_track_ensure_defaults();
  return track_name[track];
}



float clampf(float value, float min_value, float max_value) {
  if (value < min_value) return min_value;
  if (value > max_value) return max_value;
  return value;
}

int clampi(int value, int min_value, int max_value) {
  if (value < min_value) return min_value;
  if (value > max_value) return max_value;
  return value;
}

void synth_voice_bench(int voice) {
  sv.mark_b[voice].tv_sec = 0;
  sv.mark_b[voice].tv_nsec = 0;
  //clock_gettime(VOICE_CLOCK, &sv.mark_a[voice]);
  sv.mark_go[voice] = 1;
}



void mmf_set_params(skred_engine_t *engine, int n, float f, float resonance);

static float *this_capture;
static int this_capture_channels;

synth_sample_t sampling = {
  .state = SAMPLE_STATE_IDLE,
  .source = SAMPLE_SOURCE_DRY,
  .source_voice = -1,
  .channels = 1
};

#undef sv
#define sv (engine->sv)
#undef sw
#define sw (engine->sw)
#undef synth_config
#define synth_config (engine->config)
#undef synth_sample_rate
#define synth_sample_rate (engine->sample_rate)
#undef synth_sample_count
#define synth_sample_count (engine->sample_count)
#undef requested_synth_frames_per_callback
#define requested_synth_frames_per_callback (engine->requested_frames_per_callback)
#undef synth_frames_per_callback
#define synth_frames_per_callback (engine->frames_per_callback)
#undef volume_user
#define volume_user (engine->volume_user)
#undef volume_final
#define volume_final (engine->volume_final)
#undef volume_smoother_gain
#define volume_smoother_gain (engine->volume_smoother_gain)
#undef volume_smoother_smoothing
#define volume_smoother_smoothing (engine->volume_smoother_smoothing)
#undef volume_threshold
#define volume_threshold (engine->volume_threshold)
#undef volume_smoother_higher_smoothing
#define volume_smoother_higher_smoothing (engine->volume_smoother_higher_smoothing)
static inline float master_soft_clip(float x) {
  // Cubic soft-clip: transparent near zero, rounds peaks, hard clips at 1.5
  if (x < -1.5f) return -1.0f;
  if (x > 1.5f) return 1.0f;
  return x - 0.148148148f * x * x * x;
}

void synth_capture(skred_engine_t *engine, float *buffer, float *input, int num_frames,
                   int num_channels, int input_channels, void *user) {
  (void)input;
  synth_record_bus_t *record_bus = (synth_record_bus_t *)user;
  float *record_frames = NULL;
  if (record_bus && record_bus->channels == RECORD_CHANNELS) {
    record_frames = record_bus->frames;
  }
  const int nvoices = synth_voice_count();
  float track_gain[RECORD_TRACK_COUNT];
  for (int track = 1; track <= RECORD_TRACK_MAX; track++)
    track_gain[track] = synth_track_volume_linear_get(track);
  for (int n = 0; n < nvoices; n++) {
    sv.record[n] = atomic_load_int(&sv.record_pending[n]);
  }
  static uint64_t synth_random;
  static int first = 1;
  if (first) {
    synth_frames_per_callback = num_frames;
    audio_rng_init(&synth_random, 1);
    first = 0;
  }

  this_capture = input;
  this_capture_channels = input && input_channels > 0 ? input_channels : 0;

  //BEN_MARK_A(bench, benchp, num_frames, bencho);


  /* @stage voice_active_prepass
   * @title            Voice Activity & Cross-Modulation Dependency Pre-Pass
   * @scope            engine
   * @rate             block
   * @phase            prepass
   * @reads            [sv.amp_envelope, sv.finished, sv.one_shot, sv.use_amp_envelope, sv.cz_mod_osc, sv.freq_mod_osc, sv.pan_mod_osc, sv.amp_mod_osc, sv.ring_osc, sv.pwm_mod_osc, sv.link_sync, sv.mark_go]
   * @writes           [skred_global_engine.active_voices_count]
   * @configures       [v, gate, trig, c, C, F, P, A, XM, PW, sync]
   * @consumes         [nvoices]
   * @produces         [voice_active, block_active, current_active_voices]
   * @depends          []
   * @guard            nvoices > 0
   */
  int block_active[VOICE_MAX_HARD_LIMIT / VOICE_ALIGN] = {0};
  int num_blocks = nvoices / VOICE_ALIGN;
  int current_active_voices = 0;
  uint8_t voice_active[VOICE_MAX] = {0};
  for (int n = 0; n < nvoices; n++) {
    if (sv.amp_envelope[n].is_active || sv.mark_go[n] ||
        (!sv.finished[n] && (sv.one_shot[n] || !sv.use_amp_envelope[n]))) {
      voice_active[n] = 1;
    }
  }

  for (int n = 0; n < nvoices; n++) {
    if (auto_voice_has_active_lanes(n)) {
      voice_active[n] = 1;
    }
  }

  for (int n = 0; n < nvoices; n++) {
    if (!voice_active[n]) continue;
    int m;
    if (sv.cz_mode[n] != 0 && sv.cz_mod_depth[n] != 0.0f) {
      m = sv.cz_mod_osc[n];   if (m >= 0 && m < nvoices) voice_active[m] = 1;
    }
    m = sv.freq_mod_osc[n]; if (m >= 0 && m < nvoices) voice_active[m] = 1;
    m = sv.pan_mod_osc[n];  if (m >= 0 && m < nvoices) voice_active[m] = 1;
    m = sv.amp_mod_osc[n];  if (m >= 0 && m < nvoices) voice_active[m] = 1;
    m = sv.ring_osc[n];     if (m >= 0 && m < nvoices) voice_active[m] = 1;
    m = sv.pwm_mod_osc[n];  if (m >= 0 && m < nvoices) voice_active[m] = 1;
  }

  /* A hard-sync master must keep running while any of its targets sounds,
     even if the master's own note has ended (it is the clock for them). */
  for (int n = 0; n < nvoices; n++) {
    for (int k = 0; k < SYNTH_VOICE_LINKS_MAX; k++) {
      int t = (int)sv.link_sync[k][n];
      if (sv.link_sync[k][n] >= 0.0f && t < nvoices && voice_active[t]) { voice_active[n] = 1; break; }
    }
  }

  for (int n = 0; n < nvoices; n++) {
    if (voice_active[n]) {
      block_active[n / VOICE_ALIGN] = 1;
      current_active_voices++;
    }
  }
  /* @end voice_active_prepass */
  atomic_store_int(&skred_global_engine.active_voices_count, current_active_voices);

  uint64_t callback_sample = SAMPLE_COUNT_ADD(num_frames);
  uint64_t auto_voice_mask = auto_runtime_active_voice_mask();

  for (int i = 0; i < num_frames; i++) {
    /* @stage frame_init
     * @title            Per-Frame Accumulator Initialization & Sampling Arm Check
     * @scope            engine
     * @rate             sample
     * @phase            frame_setup
     * @reads            [sampling.state, synth_random]
     * @writes           [sampling.ptr, sampling.len, sampling.offset, sampling.trim, sampling.state]
     * @configures       [rec, rec!]
     * @consumes         [callback_sample, i]
     * @produces         [current_sample, sample_left, sample_right, delay_input_left, delay_input_right, record_left, record_right, noise_raw, whiteish, whiteish_ready]
     * @depends          [voice_active_prepass]
     */
    uint64_t current_sample = callback_sample + (uint64_t)i;
    auto_runtime_process_updates(current_sample);
    float sample_left = 0.0f;
    float sample_right = 0.0f;
    float delay_input_left[DELAY_BUS_COUNT] = {0};
    float delay_input_right[DELAY_BUS_COUNT] = {0};
    float record_left[RECORD_TRACK_COUNT] = {0};
    float record_right[RECORD_TRACK_COUNT] = {0};
    
    int sample_state = atomic_load_int(&sampling.state);
    if (sample_state == SAMPLE_STATE_ARMED) {
      sampling.ptr = 0;
      sampling.len = 0;
      sampling.offset = 0;
      sampling.trim = 0;
      atomic_store_int(&sampling.state, SAMPLE_STATE_RECORDING);
      sample_state = SAMPLE_STATE_RECORDING;
    }
    float record_dry_left = 0.0f;
    float record_dry_right = 0.0f;
    float record_voice_left = 0.0f;
    float record_voice_right = 0.0f;
    
    float f = 0.0f;
    uint64_t noise_raw = audio_rng_next(&synth_random);
    float whiteish = 0.0f;
    int whiteish_ready = 0;
    /* @end frame_init */

    for (int block = 0; block < num_blocks; block++) {
      if (!block_active[block]) continue;
      for (int b = 0; b < VOICE_ALIGN; b++) {
        int n = block * VOICE_ALIGN + b;
      /* @stage voice_gate_check
       * @title            Voice Active & Finished Early-Exit Gate
       * @scope            voice
       * @rate             sample
       * @phase            voice_dsp
       * @reads            [sv.mark_go[n], sv.finished[n]]
       * @writes           [sv.mark_go[n]]
       * @configures       [v, gate, trig]
       * @consumes         [voice_active[n], sv.finished[n]]
       * @produces         []
       * @depends          [voice_active_prepass]
       * @early_exit       [!voice_active[n], sv.finished[n]]
       */
      if (sv.mark_go[n]) {
        //clock_gettime(VOICE_CLOCK, &sv.mark_b[n]);
        sv.mark_go[n] = 0;
      }
      if (n >= 64 || (auto_voice_mask & (1ULL << n))) {
        auto_runtime_step_sample(current_sample, n);
      }
      if (!voice_active[n]) {
        continue;
      }
      if (sv.finished[n]) {
        //sv.sample[n] = 0.0f; // remove to try the below
        // hold last value to modulator consumers see statle output after one-shot ends
        continue;
      }  
      /* @end voice_gate_check */

      /* @stage voice_glissando
       * @title            Portamento / Glissando Pitch Glide
       * @scope            voice
       * @rate             sample
       * @phase            voice_dsp
       * @reads            [sv.glissando_enable[n], sv.phase_inc[n], sv.glissando_target[n], sv.glissando_mode[n], sv.glissando_delta[n], sv.glissando_speed[n]]
       * @writes           [sv.phase_inc[n], sv.glissando_enable[n]]
       * @configures       [g, s]
       * @consumes         [n]
       * @produces         [sv.phase_inc[n]]
       * @depends          [voice_gate_check]
       * @guard            sv.glissando_enable[n]
       */
      if (sv.glissando_enable[n]) {
        if (!sk_glissando_step(&sv.phase_inc[n], sv.glissando_target[n],
                               sv.glissando_mode[n], sv.glissando_delta[n],
                               sv.glissando_speed[n])) {
          sv.glissando_enable[n] = 0;
        }
        osc_update_wavetable_mip(n);
      }
      /* @end voice_glissando */
      int was_finished = sv.finished[n];
      char is_capture = 0;
      /* @stage osc_source_select
       * @title            Primary Oscillator Source Dispatch
       * @scope            voice
       * @rate             sample
       * @phase            voice_dsp
       * @reads            [sv.source_type[n], sv.wave_table_index[n], sv.phase_inc[n], sv.sample_r]
       * @writes           [sv.sample_r[n]]
       * @configures       [w, f, pt, pd, F, FF, fb, cap, metro, tap]
       * @consumes         [n, current_sample, noise_raw]
       * @produces         [f, is_capture, sv.sample_r[n]]
       * @depends          [voice_glissando]
       * @branch           sv.source_type[n]
       */
      switch (sv.source_type[n]) {
      case OSC_SOURCE_CAPTURE: {
        /* @stage osc_source_capture
         * @title            Audio Input Capture Stream Source
         * @scope            voice
         * @rate             sample
         * @phase            voice_dsp
         * @reads            [sv.source_type[n], sv.wave_table_index[n], sv.sample_r]
         * @writes           [sv.sample_r[n]]
         * @configures       [cap]
         * @consumes         [this_capture, this_capture_channels, i]
         * @produces         [f, sv.sample_r[n], is_capture]
         * @depends          []
         * @guard            sv.source_type[n] == OSC_SOURCE_CAPTURE
         */
        int capture_channel = sv.wave_table_index[n] - WAVE_TABLE_CAPTURE_FIRST;
        if (capture_channel == 0) {
          f = (this_capture_channels > 0) ? this_capture[(size_t)i * this_capture_channels + 0] : 0.0f;
          if (sv.sample_r) {
            sv.sample_r[n] = (this_capture_channels >= 2)
              ? this_capture[(size_t)i * this_capture_channels + 1]
              : f;
          }
        } else if (capture_channel == 1) {
          f = (this_capture_channels >= 2)
            ? this_capture[(size_t)i * this_capture_channels + 1]
            : (this_capture_channels > 0 ? this_capture[(size_t)i * this_capture_channels + 0] : 0.0f);
          if (sv.sample_r) sv.sample_r[n] = f;
        } else {
          f = 0.0f;
        }
        is_capture = 1;
        break;
        /* @end osc_source_capture */
      }
      case OSC_SOURCE_UTILITY: {
        /* @stage osc_source_utility
         * @title            Utility Signal Sources (DC, Impulse, Metronome, Delay Tap, Control)
         * @scope            voice
         * @rate             sample
         * @phase            voice_dsp
         * @reads            [sv.source_type[n], sv.wave_table_index[n], sv.phase_inc[n], sv.sample_r, sv.phase[n], sv.table_size[n], sv.freq_bend[n], delay_bus[0]]
         * @writes           [sv.sample_r[n], sv.phase[n]]
         * @configures       [w]
         * @consumes         [current_sample]
         * @produces         [f, sv.sample_r[n], sv.phase[n]]
         * @depends          []
         * @guard            sv.source_type[n] == OSC_SOURCE_UTILITY
         */
        int util = sv.wave_table_index[n];
        switch (util) {
          case WAVE_TABLE_SILENCE:
            f = 0.0f;
            if (sv.sample_r) sv.sample_r[n] = 0.0f;
            break;
          case WAVE_TABLE_UNITY:
            f = 1.0f;
            if (sv.sample_r) sv.sample_r[n] = 1.0f;
            break;
          case WAVE_TABLE_IMPULSE: {
            double sinc = (double)fabsf(sv.phase_inc[n]);
            if (sinc < 1.0) sinc = 1.0;
            f = (sv.phase[n] < sinc) ? 1.0f : 0.0f;
            if (sv.sample_r) sv.sample_r[n] = f;
            sv.phase[n] += sinc;
            double table_sz = sv.table_size[n] > 0 ? (double)sv.table_size[n] : 4096.0;
            if (sv.phase[n] >= table_sz) sv.phase[n] -= table_sz;
            break;
          }
          case WAVE_TABLE_METRO: {
            float bpm = tempo_bpm_get();
            if (bpm <= 0.0f) bpm = 120.0f;
            uint64_t samples_per_beat = (uint64_t)((60.0f / bpm) * (float)MAIN_SAMPLE_RATE);
            if (samples_per_beat < 1) samples_per_beat = 1;
            uint64_t beat_phase = current_sample % samples_per_beat;
            if (beat_phase < 48) {
              f = 1.0f - ((float)beat_phase / 48.0f);
            } else {
              f = 0.0f;
            }
            if (sv.sample_r) sv.sample_r[n] = f;
            break;
          }
          case WAVE_TABLE_DELAY_TAP: {
            f = delay_bus[0].last_out_l;
            if (sv.sample_r) sv.sample_r[n] = delay_bus[0].last_out_r;
            break;
          }
          case WAVE_TABLE_CONTROL: {
            f = sv.freq_bend ? sv.freq_bend[n] : 0.0f;
            if (sv.sample_r) sv.sample_r[n] = f;
            break;
          }
          default:
            f = 0.0f;
            if (sv.sample_r) sv.sample_r[n] = 0.0f;
            break;
        }
        break;
        /* @end osc_source_utility */
      }
      case OSC_SOURCE_NOISE: {
        /* @stage osc_source_noise
         * @title            Pitched LFSR or White Noise Generator
         * @scope            voice
         * @rate             sample
         * @phase            voice_dsp
         * @reads            [sv.source_type[n], sv.wave_table_index[n], sv.phase_inc[n], sv.use_freq_envelope[n], sv.freq_envelope[n], sv.freq_env_depth[n], sv.freq_mod_osc[n], sv.freq_mod_depth[n], sv.freq_mod_adder[n], sv.freq_mod_mode[n], sv.table_size_rate[n], sv.freq_scale[n], sv.table_size[n], sv.phase[n], sv.noise_sample[n], sv.sample]
         * @writes           [sv.phase[n], sv.noise_sample[n]]
         * @configures       [w, f, pt, pd, F, noise]
         * @consumes         [noise_raw, current_sample, whiteish, whiteish_ready]
         * @produces         [f, sv.phase[n], sv.noise_sample[n]]
         * @depends          []
         * @guard            sv.source_type[n] == OSC_SOURCE_NOISE
         */
        if (sv.wave_table_index[n] == WAVE_TABLE_NOISE_ALT) {
          if (!whiteish_ready) {
            whiteish = audio_rng_raw_float(noise_raw);
            whiteish_ready = 1;
          }
          f = whiteish;
        } else {
          float phase_inc = sv.phase_inc[n];
          if (sv.use_freq_envelope[n]) {
              float freq_env_val = envelope_step_e(&sv.freq_envelope[n], current_sample);
              phase_inc *= exp2f(freq_env_val * sv.freq_env_depth[n]);
          }
          if (sv.freq_mod_osc[n] >= 0 && sv.freq_mod_osc[n] != n) {
              int mod = sv.freq_mod_osc[n];
              float g = sv.sample[mod] * sv.freq_mod_depth[n] + sv.freq_mod_adder[n];
              if (sv.freq_mod_mode[n] == 1) {
                  phase_inc = (g * sv.table_size_rate[n]);
              } else if (sv.freq_mod_mode[n] == 0) {
                  phase_inc += (sv.phase_inc[mod] * sv.freq_scale[n] * g);
              }
          }
          double table_sz = sv.table_size[n] > 0 ? (double)sv.table_size[n] : 1024.0;
          double phase = sv.phase[n] + (double)fabsf(phase_inc);
          while (phase >= table_sz) {
              phase -= table_sz;
              double d = (phase_inc > 0.0f) ? (phase / (double)phase_inc) : 0.0;
              osc_hard_sync_fire(n, d);
              osc_noise_step(n);
          }
          sv.phase[n] = phase;
          f = sv.noise_sample[n];
        }
        break;
        /* @end osc_source_noise */
      }
      default: {
        /* @stage osc_source_wavetable_fm
         * @title            Wavetable / PolyBLEP Oscillator with Pitch Envelope & FM / Phase Modulation
         * @scope            voice
         * @rate             sample
         * @phase            voice_dsp
         * @reads            [sv.source_type[n], sv.phase_inc[n], sv.use_freq_envelope[n], sv.freq_envelope[n], sv.freq_env_depth[n], sv.freq_mod_mode[n], sv.freq_mod_osc[n], sv.sample, sv.freq_mod_depth[n], sv.freq_mod_adder[n], sv.freq_mod_feedback[n], sv.freq_mod_feedback_z1[n], sv.freq_mod_feedback_z2[n], sv.table_size_rate[n], sv.freq_scale[n]]
         * @writes           []
         * @configures       [w, f, pt, pd, F, FF, fb]
         * @consumes         [current_sample, engine]
         * @produces         [f]
         * @depends          []
         * @guard            sv.source_type[n] != OSC_SOURCE_CAPTURE && sv.source_type[n] != OSC_SOURCE_UTILITY && sv.source_type[n] != OSC_SOURCE_NOISE
         */
        float phase_inc = sv.phase_inc[n];
        if (sv.use_freq_envelope[n]) {
            float freq_env_val = envelope_step_e(&sv.freq_envelope[n], current_sample);
            phase_inc *= exp2f(freq_env_val * sv.freq_env_depth[n]);
        }
        
        if (sv.freq_mod_mode[n] == 2) {
          float phase_offset = 0.0f;
          if (sv.freq_mod_osc[n] >= 0 && sv.freq_mod_osc[n] != n) {
            int mod = sv.freq_mod_osc[n];
            phase_offset += sv.sample[mod] * sv.freq_mod_depth[n] +
              sv.freq_mod_adder[n];
          }
          if (sv.freq_mod_feedback[n] > 0.0f) {
            phase_offset +=
              0.5f * (sv.freq_mod_feedback_z1[n] +
                      sv.freq_mod_feedback_z2[n]) *
              sv.freq_mod_feedback[n];
          }
          f = osc_next_at(engine, n, phase_inc, phase_offset, current_sample);
        } else if (sv.freq_mod_osc[n] >= 0 && sv.freq_mod_osc[n] != n) {
          int mod = sv.freq_mod_osc[n];
          float g = sv.sample[mod] * sv.freq_mod_depth[n] + sv.freq_mod_adder[n];
          float inc;
          if (sv.freq_mod_mode[n]) {
            inc = (g * sv.table_size_rate[n]);
          } else {
            inc = phase_inc + (sv.phase_inc[mod] * sv.freq_scale[n] * g);
          }
          f = osc_next_at(engine, n, inc, 0.0f, current_sample);
        } else {
          f = osc_next_at(engine, n, phase_inc, 0.0f, current_sample);
        }
        break;
        /* @end osc_source_wavetable_fm */
      }
      }
      /* @end osc_source_select */
      /* @stage voice_loop_check
       * @title            Sample Loop Points & Envelope Release Trigger
       * @scope            voice
       * @rate             sample
       * @phase            voice_dsp
       * @reads            [sv.loop_ended[n], sv.one_shot[n], sv.loop_release_tail[n], sv.amp_envelope[n], sv.filter_envelope[n], sv.cz_envelope[n], sv.freq_envelope[n], sv.pwm_envelope[n], sv.finished[n]]
       * @writes           [sv.loop_ended[n], sv.loop_release_tail[n], sv.amp_envelope[n], sv.filter_envelope[n], sv.cz_envelope[n], sv.freq_envelope[n], sv.pwm_envelope[n]]
       * @configures       [lp, rl]
       * @consumes         [n, current_sample, was_finished]
       * @produces         []
       * @depends          [osc_source_select]
       * @guard            sv.loop_ended[n] || (!was_finished && sv.finished[n])
       */
      if (sv.loop_ended[n]) {
        int release_tail = sv.one_shot[n] && sv.loop_release_tail[n];
        sv.loop_ended[n] = 0;
        if (!release_tail)
          envelope_release_e_at(&sv.amp_envelope[n], current_sample);
        if (!release_tail)
          envelope_release_e_at(&sv.filter_envelope[n], current_sample);
        if (!release_tail)
          envelope_release_e_at(&sv.cz_envelope[n], current_sample);
        if (!release_tail)
          envelope_release_e_at(&sv.freq_envelope[n], current_sample);
        if (!release_tail)
          envelope_release_e_at(&sv.pwm_envelope[n], current_sample);
        sv.loop_release_tail[n] = 0;
        skred_control_voice_event(SKRED_CONTROL_EVENT_VOICE_RELEASE,
          current_sample, n);
      }
      if (!was_finished && sv.finished[n]) {
        skred_control_voice_event(SKRED_CONTROL_EVENT_VOICE_FINISHED,
          current_sample, n);
      }
      /* @end voice_loop_check */

      /* @stage voice_ring_mod
       * @title            Ring Modulation (Four-Quadrant Multiplier)
       * @scope            voice
       * @rate             sample
       * @phase            voice_dsp
       * @reads            [sv.ring_osc[n], sv.sample]
       * @writes           []
       * @configures       [XM]
       * @consumes         [f, sv.ring_osc[n]]
       * @produces         [f]
       * @depends          [osc_source_select]
       * @guard            sv.ring_osc[n] >= 0.0
       */
      if (sv.ring_osc[n] >= 0.0) {
        f *= sv.sample[sv.ring_osc[n]];
      }
      /* @end voice_ring_mod */

      /* @stage voice_sample_hold
       * @title            Sample & Hold / Clock Jitter / Linear Decimation
       * @scope            voice
       * @rate             sample
       * @phase            voice_dsp
       * @reads            [sv.sample_hold_ratio[n], sv.freq[n], sv.sample_hold_mode[n], sv.sample_hold_count[n], sv.sample_hold_jitter_target[n], sv.sample_hold[n], sv.sample_hold_smooth[n], synth_random]
       * @writes           [sv.sample[n], sv.sample_hold_count[n], sv.sample_hold[n], sv.sample_hold_jitter_target[n], sv.sample_hold_smooth[n]]
       * @configures       [h]
       * @consumes         [f]
       * @produces         [sv.sample[n]]
       * @depends          [voice_ring_mod]
       * @branch           sv.sample_hold_ratio[n] > 0.0f
       */
      if (sv.sample_hold_ratio[n] > 0.0f) {
        float f_hz = sv.freq[n] > 0.0f ? sv.freq[n] : 440.0f;
        int sah_period = (int)(((float)MAIN_SAMPLE_RATE / f_hz) * sv.sample_hold_ratio[n]);
        if (sah_period < 1) sah_period = 1;
        int sah_mode = sv.sample_hold_mode[n];

        int sah_limit = sah_period;
        if (sah_mode == 2) {
          if (sv.sample_hold_count[n] == 0) {
            int lo = sah_period / 2;
            if (lo < 1) lo = 1;
            float jitter = audio_rng_float(&synth_random);
            sv.sample_hold_jitter_target[n] = lo + (int)(jitter * (float)sah_period);
          }
          sah_limit = sv.sample_hold_jitter_target[n];
          if (sah_limit < 1) sah_limit = 1;
        }

        if (sv.sample_hold_count[n] == 0) {
          sv.sample_hold[n] = f;
        }

        if (sah_mode == 1) {
          float coeff = 4.0f / (float)sah_period;
          if (coeff > 1.0f) coeff = 1.0f;
          sv.sample_hold_smooth[n] +=
            coeff * (sv.sample_hold[n] - sv.sample_hold_smooth[n]);
          sv.sample[n] = sv.sample_hold_smooth[n];
        } else {
          sv.sample[n] = sv.sample_hold[n];
        }

        sv.sample_hold_count[n]++;
        if (sv.sample_hold_count[n] >= sah_limit) {
          sv.sample_hold_count[n] = 0;
        }
      } else {
        sv.sample[n] = f;
      }
      /* @end voice_sample_hold */

      /* @stage voice_noise_mix
       * @title            Intra-Voice Oscillator Noise Mixer
       * @scope            voice
       * @rate             sample
       * @phase            voice_dsp
       * @reads            [sv.noise_mix[n], sv.noise_source[n], sv.noise_sample[n], sv.sample[n], whiteish, whiteish_ready, noise_raw]
       * @writes           [sv.sample[n], whiteish, whiteish_ready]
       * @configures       [nm, ns]
       * @consumes         [sv.sample[n], noise_raw, whiteish, whiteish_ready]
       * @produces         [sv.sample[n]]
       * @depends          [voice_sample_hold]
       * @guard            sv.noise_mix && sv.noise_mix[n] > 0.0f
       */
      if (sv.noise_mix && sv.noise_mix[n] > 0.0f) {
        float n_sample;
        if (sv.noise_source && sv.noise_source[n] == 1) {
          if (sv.noise_lfsr[n] == 0 || sv.noise_sample[n] == 0.0f) {
            osc_noise_step(n);
          }
          n_sample = sv.noise_sample[n];
        } else {
          if (!whiteish_ready) {
            whiteish = audio_rng_raw_float(noise_raw);
            whiteish_ready = 1;
          }
          n_sample = whiteish;
        }
        float mix = sv.noise_mix[n];
        sv.sample[n] = (1.0f - mix) * sv.sample[n] + mix * n_sample;
        if (sv.sample_r && sv.channel_pair && sv.channel_pair[n] == 1) {
          sv.sample_r[n] = (1.0f - mix) * sv.sample_r[n] + mix * n_sample;
        }
      }
      /* @end voice_noise_mix */

      /* @stage voice_quantize
       * @title            Bit Crusher & Non-linear Curve Quantization
       * @scope            voice
       * @rate             sample
       * @phase            voice_dsp
       * @reads            [sv.quantize[n], sv.sample[n], synth_random]
       * @writes           [sv.sample[n]]
       * @configures       [bc]
       * @consumes         [sv.sample[n]]
       * @produces         [sv.sample[n]]
       * @depends          [voice_sample_hold]
       * @guard            sv.quantize[n] != 0
       */
      if (sv.quantize[n]) {
        int q_bits = sv.quantize[n] % 100;
        int q_curve = sv.quantize[n] / 100;
        sv.sample[n] = quantize_bits_curve(sv.sample[n], q_bits, q_curve, &synth_random);
      }
      /* @end voice_quantize */

      /* @stage voice_filter
       * @title            Biquad Multi-Mode Filter & Cutoff Envelope
       * @scope            voice
       * @rate             sample
       * @phase            voice_dsp
       * @reads            [sv.filter_mode[n], sv.filter_update_counter[n], sv.filter_freq[n], sv.filter_envelope[n], sv.filter_env_depth[n], sv.filter_res[n], sv.sample[n]]
       * @writes           [sv.sample[n], sv.filter_update_counter[n]]
       * @configures       [j, k, q, ft, fd]
       * @consumes         [sv.sample[n], current_sample, engine]
       * @produces         [sv.sample[n]]
       * @depends          [voice_quantize]
       * @guard            sv.filter_mode[n] != 0
       */
      if (sv.filter_mode[n]) {
        if (sv.filter_update_counter[n] <= 0) {
          float cutoff = sv.filter_freq[n];
          if (sv.filter_envelope[n].is_active) {
            float env = envelope_step_e(&sv.filter_envelope[n], current_sample);
            env = fmaxf(0.0f, fminf(1.0f, env));
            cutoff = cutoff + (env * sv.filter_env_depth[n]);
          }
          cutoff = fmaxf(20.0f, fminf(20000.0f, cutoff));
          mmf_set_params(engine, n, cutoff, sv.filter_res[n]);
          sv.filter_update_counter[n] = FILTER_UC;
        }
        sv.filter_update_counter[n]--;
        sv.sample[n] = mmf_process(engine, n, sv.sample[n]);
      }
      /* @end voice_filter */

      /* @stage voice_smoother
       * @title            One-Pole Gain Smoother & Exponential Decoupler
       * @scope            voice
       * @rate             sample
       * @phase            voice_dsp
       * @reads            [sv.amp[n], sv.smoother_enable[n], sv.smoother_mode[n], sv.smoother_delta[n], sv.smoother_gain[n], sv.smoother_smoothing[n]]
       * @writes           [sv.smoother_gain[n]]
       * @configures       [a, s]
       * @consumes         [sv.amp[n]]
       * @produces         [amp]
       * @depends          []
       * @branch           sv.smoother_enable[n]
       */
      float amp = sv.amp[n];
#if 1
      if (sv.smoother_enable[n]) {
        if (sv.smoother_mode[n] == 1) {
            if (sv.smoother_delta[n] > 0.0f) {
                sv.smoother_gain[n] += sv.smoother_delta[n];
                if (sv.smoother_gain[n] >= amp) sv.smoother_gain[n] = amp;
            } else if (sv.smoother_delta[n] < 0.0f) {
                sv.smoother_gain[n] += sv.smoother_delta[n];
                if (sv.smoother_gain[n] <= amp) sv.smoother_gain[n] = amp;
            }
        } else {
            sv.smoother_gain[n] += sv.smoother_smoothing[n] * (amp - sv.smoother_gain[n]);
        }
        amp = sv.smoother_gain[n];
      }
#endif
      /* @end voice_smoother */

      /* @stage voice_amp_env
       * @title            Amplitude Envelope (ADSR / Multistage) & Amplitude Modulation
       * @scope            voice
       * @rate             sample
       * @phase            voice_dsp
       * @reads            [sv.paused, sv.amp_envelope[n], sv.filter_envelope[n], sv.cz_envelope[n], sv.freq_envelope[n], sv.pwm_envelope[n], sv.use_amp_envelope[n], sv.amp_envelope_mode[n], sv.amp_mod_osc[n], sv.amp_mod_depth[n], sv.amp_mod_adder[n], sv.sample]
       * @writes           [sv.amp_envelope[n], sv.filter_envelope[n], sv.cz_envelope[n], sv.freq_envelope[n], sv.pwm_envelope[n]]
       * @configures       [t, te, A]
       * @consumes         [current_sample, amp, sv.sample[n]]
       * @produces         [final, env, mod]
       * @depends          [voice_smoother, voice_filter]
       */
      if (sv.paused && sv.paused[n]) {
        if (sv.amp_envelope[n].is_active) sv.amp_envelope[n].sample_start++;
        if (sv.filter_envelope[n].is_active) sv.filter_envelope[n].sample_start++;
        if (sv.cz_envelope[n].is_active) sv.cz_envelope[n].sample_start++;
        if (sv.freq_envelope[n].is_active) sv.freq_envelope[n].sample_start++;
        if (sv.pwm_envelope[n].is_active) sv.pwm_envelope[n].sample_start++;
      }
      float env = 1.0f;
      float mod = 1.0f;

      int amp_env_was_active = sv.amp_envelope[n].is_active;
      if (sv.use_amp_envelope[n]) {
        env = amp_envelope_step(n, current_sample);
        if (sv.amp_envelope_mode[n] == 2) {
          env = 1.0f - env;
        }
      } else if (sv.amp_envelope_mode[n] == 2) {
        env = 1.0f;
      }
      if (amp_env_was_active && !sv.amp_envelope[n].is_active) {
        skred_control_voice_event(SKRED_CONTROL_EVENT_VOICE_FINISHED,
          current_sample, n);
      }

      if (sv.amp_mod_osc[n] >= 0) {
        int m = sv.amp_mod_osc[n];
        mod = sv.sample[m] * sv.amp_mod_depth[n] + sv.amp_mod_adder[n];
      }
      
      float final = amp * env * mod;
      /* @end voice_amp_env */
      /* @stage voice_pause_fade
       * @title            Voice Pause Gain Ramp
       * @scope            voice
       * @rate             sample
       * @phase            voice_dsp
       * @reads            [sv.paused, sv.pause_gain[n]]
       * @writes           [sv.pause_gain[n]]
       * @configures       [pause]
       * @consumes         [final]
       * @produces         [final]
       * @depends          [voice_amp_env]
       * @guard            sv.paused && sv.pause_gain
       */
      if (sv.paused && sv.pause_gain) {
        float pause_target = sv.paused[n] ? 0.0f : 1.0f;
        if (sv.pause_gain[n] < pause_target) {
          sv.pause_gain[n] += (1.0f / 48.0f);
          if (sv.pause_gain[n] > pause_target) sv.pause_gain[n] = pause_target;
        } else if (sv.pause_gain[n] > pause_target) {
          sv.pause_gain[n] -= (1.0f / 48.0f);
          if (sv.pause_gain[n] < pause_target) sv.pause_gain[n] = pause_target;
        }
        final *= sv.pause_gain[n];
      }
      /* @end voice_pause_fade */
      
      /* @stage voice_latency_probe
       * @title            Command-to-Audio Latency Telemetry Probe
       * @scope            voice
       * @rate             sample
       * @phase            voice_dsp
       * @reads            [sv.latency_timestamp_ns[n], synth_config.trace_latency]
       * @writes           [sv.latency_timestamp_ns[n]]
       * @consumes         [env]
       * @produces         []
       * @depends          [voice_amp_env]
       * @guard            synth_config.trace_latency && env > 0.0f && sv.latency_timestamp_ns[n] > 0
       */
      if (synth_config.trace_latency && env > 0.0f && sv.latency_timestamp_ns[n] > 0) {
        struct timespec ts;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        uint64_t now_ns = (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
        uint64_t delta_ns = now_ns - sv.latency_timestamp_ns[n];
        fprintf(stderr, "# command latency [v%d]: %llu ns (%.3f ms)\n", n, (unsigned long long)delta_ns, delta_ns / 1000000.0);
        sv.latency_timestamp_ns[n] = 0;
      }
      /* @end voice_latency_probe */

      /* @stage voice_scale_output
       * @title            Voice Output Scaling
       * @scope            voice
       * @rate             sample
       * @phase            voice_dsp
       * @reads            [sv.sample[n], sv.sample_r]
       * @writes           [sv.sample[n], sv.sample_r[n]]
       * @consumes         [final]
       * @produces         [sv.sample[n], sv.sample_r[n]]
       * @depends          [voice_pause_fade]
       */
      sv.sample[n] *= final;
      if (sv.sample_r) {
        sv.sample_r[n] *= final;
      }
      /* @end voice_scale_output */

      /* @stage voice_fm_feedback
       * @title            FM Feedback Shift Registers
       * @scope            voice
       * @rate             sample
       * @phase            voice_dsp
       * @reads            [sv.freq_mod_mode[n], sv.freq_mod_feedback[n], sv.sample[n], sv.freq_mod_feedback_z1[n]]
       * @writes           [sv.freq_mod_feedback_z1[n], sv.freq_mod_feedback_z2[n]]
       * @configures       [fb]
       * @consumes         [sv.sample[n]]
       * @produces         []
       * @depends          [voice_scale_output]
       * @guard            sv.freq_mod_mode[n] == 2 && sv.freq_mod_feedback[n] > 0.0f
       */
      if (sv.freq_mod_mode[n] == 2 && sv.freq_mod_feedback[n] > 0.0f) {
        sv.freq_mod_feedback_z2[n] = sv.freq_mod_feedback_z1[n];
        sv.freq_mod_feedback_z1[n] = sv.sample[n];
      }
      /* @end voice_fm_feedback */

      /* @stage voice_pan
       * @title            Stereo Panning & Pan Modulation
       * @scope            voice
       * @rate             sample
       * @phase            voice_dsp
       * @reads            [sv.sample[n], sv.sample_r, sv.pan_mod_osc[n], sv.pan_mod_depth[n], sv.pan_mod_adder[n], sv.pan_left[n], sv.pan_right[n], sv.table_right, sv.source_type]
       * @writes           [sv.pan_left[n], sv.pan_right[n]]
       * @configures       [p, P, PP]
       * @consumes         [sv.sample[n], sv.sample_r[n], is_capture]
       * @produces         [left, right]
       * @depends          [voice_scale_output]
       */
      float left  = sv.sample[n];
      float right = (sv.sample_r && (is_capture || (sv.table_right && sv.table_right[n]) || (sv.source_type && sv.source_type[n] == OSC_SOURCE_UTILITY))) ? sv.sample_r[n] : left;
      if (sv.pan_mod_osc[n] >= 0) {
        float q = sv.sample[sv.pan_mod_osc[n]] * sv.pan_mod_depth[n] +
          sv.pan_mod_adder[n];
        sv.pan_left[n]  = (1.0f - q) / 2.0f;
        sv.pan_right[n] = (1.0f + q) / 2.0f;
      }
      left  *= sv.pan_left[n];
      right *= sv.pan_right[n];
      /* @end voice_pan */

      /* @stage voice_sample_tap
       * @title            Internal Voice/Dry Sampling & Multitrack Tap Accumulation
       * @scope            voice
       * @rate             sample
       * @phase            voice_dsp
       * @reads            [sampling.source, sampling.source_voice, sv.disconnect[n], sv.record[n]]
       * @writes           []
       * @configures       [rec, rec!]
       * @consumes         [left, right, sample_state]
       * @produces         [record_voice_left, record_voice_right, record_dry_left, record_dry_right, record_left, record_right]
       * @depends          [voice_pan]
       * @branch           sample_state == SAMPLE_STATE_RECORDING
       */
      if (sample_state == SAMPLE_STATE_RECORDING &&
          sampling.source == SAMPLE_SOURCE_VOICE &&
          sampling.source_voice == n) {
        record_voice_left = left;
        record_voice_right = right;
      }
      if (sample_state == SAMPLE_STATE_RECORDING &&
          sampling.source == SAMPLE_SOURCE_DRY &&
          (sv.disconnect[n] == 0 || is_capture)) {
        record_dry_left += left;
        record_dry_right += right;
      }

      int track = sv.record[n];
      if (track >= 1 && track <= RECORD_TRACK_MAX) {
        record_left[track] += left;
        record_right[track] += right;
      }
      /* @end voice_sample_tap */

      /* @stage voice_delay_send_and_sum
       * @title            Delay Bus Send Accumulation & Master Mix Summation
       * @scope            voice
       * @rate             sample
       * @phase            voice_dsp
       * @reads            [sv.disconnect[n], sv.delay_send[n], sv.record[n], sv.pan, sv.sample[n], sv.sample_r, sv.table_right, sv.source_type]
       * @writes           []
       * @configures       [d, D, off]
       * @consumes         [left, right, is_capture]
       * @produces         [delay_input_left, delay_input_right, sample_left, sample_right]
       * @depends          [voice_pan]
       * @guard            sv.disconnect[n] == 0
       */
      if (sv.disconnect[n] == 0) {
        if (sv.delay_send[n] > 0.0f && delay_voice_can_send(engine, n)) {
          int bus = -1;
          if (track >= 1 && track <= RECORD_TRACK_MAX)
            bus = track - 1;
          if (bus >= 0 && bus < DELAY_BUS_COUNT) {
            float send = sv.delay_send[n];
            float pan = sv.pan ? sv.pan[n] : 0.0f;
            float pan_l = (1.0f - pan) * 0.5f;
            float pan_r = (1.0f + pan) * 0.5f;
            float v_l = sv.sample[n];
            float v_r = (sv.sample_r && (is_capture || (sv.table_right && sv.table_right[n]) || (sv.source_type && sv.source_type[n] == OSC_SOURCE_UTILITY))) ? sv.sample_r[n] : v_l;
            delay_input_left[bus]  += v_l * pan_l * send;
            delay_input_right[bus] += v_r * pan_r * send;
          }
        }
        sample_left  += left;
        sample_right += right;
      }
      /* @end voice_delay_send_and_sum */
      } // end block b
    } // end block

    /* @stage master_delay
     * @title            Master Delay Bus Process & Wet Return Summation
     * @scope            engine
     * @rate             sample
     * @phase            mix_effects
     * @reads            [delay_bus]
     * @writes           [delay_bus]
     * @configures       [d, D]
     * @consumes         [delay_input_left, delay_input_right, engine]
     * @produces         [sample_left, sample_right, record_left, record_right]
     * @depends          [voice_delay_send_and_sum]
     * @branch           delay_bus[bus].active
     */
    for (int bus = 0; bus < DELAY_BUS_COUNT; bus++) {
      if (delay_input_left[bus] != 0.0f || delay_input_right[bus] != 0.0f) delay_bus[bus].active = 1;
      if (!delay_bus[bus].active) continue;
      float delay_left = 0.0f;
      float delay_right = 0.0f;
      delay_process(engine, &delay_bus[bus], delay_input_left[bus], delay_input_right[bus], &delay_left, &delay_right);
      if (delay_bus[bus].level > 0) {
        sample_left += delay_left;
        sample_right += delay_right;
        int track = bus + 1;
        if (track <= RECORD_TRACK_MAX) {
          record_left[track] += delay_left;
          record_right[track] += delay_right;
        }
      }
    }
    /* @end master_delay */

    /* @stage master_volume_clip
     * @title            Master Volume Smoothing & Soft Clipping
     * @scope            engine
     * @rate             sample
     * @phase            mix_effects
     * @reads            [volume_smoother_gain, volume_smoother_smoothing, volume_final]
     * @writes           [volume_smoother_gain]
     * @configures       [vol, V]
     * @consumes         [sample_left, sample_right]
     * @produces         [sample_left, sample_right]
     * @depends          [master_delay]
     */
    // Adjust to main volume: smooth it otherwise is sounds crummy with realtime changes
    volume_smoother_gain += volume_smoother_smoothing * (volume_final - volume_smoother_gain);
    float volume_adjusted = volume_smoother_gain;

    sample_left  = master_soft_clip(sample_left * volume_adjusted);
    sample_right = master_soft_clip(sample_right * volume_adjusted);
    /* @end master_volume_clip */

    /* @stage master_record_bus
     * @title            Sample Buffer Recording Write & Multichannel Output Mirror
     * @scope            engine
     * @rate             sample
     * @phase            output_routing
     * @reads            [sampling.state, sampling.frames, sampling.source, sampling.where, sampling.ptr, track_gain]
     * @writes           [sampling.where, sampling.ptr, sampling.frames, sampling.len, sampling.state]
     * @configures       [rec, rec!]
     * @consumes         [sample_left, sample_right, record_left, record_right, record_frames, buffer, num_channels, i, this_capture, this_capture_channels]
     * @produces         [buffer, record_frames]
     * @depends          [master_volume_clip]
     * @branch           sample_state == SAMPLE_STATE_RECORDING && atomic_load_int(&sampling.frames) > 0
     */
    if (sample_state == SAMPLE_STATE_RECORDING &&
        atomic_load_int(&sampling.frames) > 0) {
      size_t frame = (size_t)sampling.ptr * 2;
      float rec_l = 0.0f, rec_r = 0.0f;
      if (sampling.source == SAMPLE_SOURCE_MASTER) {
        rec_l = sample_left;
        rec_r = sample_right;
      } else if (sampling.source == SAMPLE_SOURCE_VOICE) {
        rec_l = record_voice_left;
        rec_r = record_voice_right;
      } else if (sampling.source == SAMPLE_SOURCE_DRY) {
        rec_l = record_dry_left;
        rec_r = record_dry_right;
      } else if (sampling.source == SAMPLE_SOURCE_INPUT) {
        if (this_capture && this_capture_channels > 0) {
          rec_l = this_capture[(size_t)i * this_capture_channels + 0];
          rec_r = (this_capture_channels >= 2) ? this_capture[(size_t)i * this_capture_channels + 1] : rec_l;
        }
      }
      sampling.where[frame]     = rec_l;
      sampling.where[frame + 1] = rec_r;
      sampling.ptr++;
      int remaining = atomic_fetch_add_int(&sampling.frames, -1) - 1;
      if (remaining == 0) {
        sampling.len = sampling.ptr;
        atomic_store_int(&sampling.state, SAMPLE_STATE_COMPLETE);
      }
    }

    if (record_frames) {
      float *record_frame = record_frames + ((size_t)i * RECORD_CHANNELS);
      record_frame[0] = sample_left;
      record_frame[1] = sample_right;
      for (int track = 1; track <= RECORD_TRACK_MAX; track++) {
        int channel = track * AUDIO_CHANNELS;
        record_frame[channel] = record_left[track] * track_gain[track];
        record_frame[channel + 1] = record_right[track] * track_gain[track];
      }
    }

    // Mirror the record/scope bus onto multichannel devices when available.
    float *output_frame = buffer + ((size_t)i * num_channels);
    for (int channel = 0; channel < num_channels; channel++) {
      output_frame[channel] = 0.0f;
    }
    if (num_channels > 0) output_frame[0] = sample_left;
    if (num_channels > 1) output_frame[1] = sample_right;
    for (int track = 1; track <= RECORD_TRACK_MAX; track++) {
      int channel = track * AUDIO_CHANNELS;
      if (channel + 1 >= num_channels) break;
      output_frame[channel] = record_left[track] * track_gain[track];
      output_frame[channel + 1] = record_right[track] * track_gain[track];
    }
    /* @end master_record_bus */
  }

  if (engine->ping_requested && num_frames > 0) {
    for (int channel = 0; channel < num_channels; channel++) {
      buffer[channel] = 1.0f;
    }
    engine->ping_requested = 0;
  }

  //BEN_MARK_B(bench, benchp, bencho);
}

void synth(skred_engine_t *engine, float *buffer, float *input, int num_frames, int num_channels,
           void *user) {
  synth_capture(engine, buffer, input, num_frames, num_channels,
                input ? AUDIO_CHANNELS : 0, user);
}

#undef sv
#define sv (skred_global_engine.sv)
#undef sw
#define sw (skred_global_engine.sw)
#undef synth_config
#define synth_config (skred_global_engine.config)
#undef synth_sample_rate
#define synth_sample_rate (skred_global_engine.sample_rate)
#undef synth_sample_count
#define synth_sample_count (skred_global_engine.sample_count)
#undef requested_synth_frames_per_callback
#define requested_synth_frames_per_callback (skred_global_engine.requested_frames_per_callback)
#undef synth_frames_per_callback
#define synth_frames_per_callback (skred_global_engine.frames_per_callback)
#undef volume_user
#define volume_user (skred_global_engine.volume_user)
#undef volume_final
#define volume_final (skred_global_engine.volume_final)
#undef volume_smoother_gain
#define volume_smoother_gain (skred_global_engine.volume_smoother_gain)
#undef volume_smoother_smoothing
#define volume_smoother_smoothing (skred_global_engine.volume_smoother_smoothing)
#undef volume_threshold
#define volume_threshold (skred_global_engine.volume_threshold)
#undef volume_smoother_higher_smoothing
#define volume_smoother_higher_smoothing (skred_global_engine.volume_smoother_higher_smoothing)

