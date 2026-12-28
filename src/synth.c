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
#include "sk_dsp_grain.h"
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
void osc_set_freq(skred_engine_t *engine, int v, float f);
static void synth_track_defaults(void);

int synth_sample_rate_set(int sample_rate) {
  if (sample_rate < 1) sample_rate = SKRED_DEFAULT_SAMPLE_RATE;
  int old_rate = synth_sample_rate;
  synth_sample_rate = sample_rate;
  if (old_rate != sample_rate && SK_ENG_SW(&skred_global_engine).data) {
    for (int w = 0; w < synth_config.wave_table_max; w++) {
      if (SK_ENG_SW(&skred_global_engine).data[w] && (SK_ENG_SW(&skred_global_engine).rate[w] == (float)old_rate || SK_ENG_SW(&skred_global_engine).rate[w] <= 0.0f)) {
        SK_ENG_SW(&skred_global_engine).rate[w] = (float)sample_rate;
      }
    }
    for (int v = 0; v < synth_config.voice_max; v++) {
      if (SK_ENG_SV(&skred_global_engine).table_rate) {
        if (SK_ENG_SV(&skred_global_engine).table_rate[v] == (float)old_rate) SK_ENG_SV(&skred_global_engine).table_rate[v] = (float)sample_rate;
        SK_ENG_SV(&skred_global_engine).table_size_rate[v] = (float)SK_ENG_SV(&skred_global_engine).table_size[v] / (float)sample_rate;
        float f = SK_ENG_SV(&skred_global_engine).freq[v] > 0.0f ? SK_ENG_SV(&skred_global_engine).freq[v] : 440.0f;
        osc_set_freq(&skred_global_engine, v, f);
      }
    }
  }
  return synth_sample_rate;
}

int synth_sample_rate_get(void) {
  return synth_sample_rate;
}


void synth_init_ctx(skred_engine_t *eng, int vc) {
  if (!eng) eng = &skred_global_engine;
  sk_eng_reset_runtime(eng, VOLUME_DEFAULT, SYNTH_FRAMES_PER_CALLBACK, SKRED_DEFAULT_SAMPLE_RATE);

  if (SK_ENG_CFG_C(eng).wave_table_max == 0) {
    if (eng == &skred_global_engine) synth_config_defaults();
    else {
      SK_ENG_CFG(eng).voice_max = VOICE_ALIGN_UP(VOICE_MAX_DEFAULT);
      SK_ENG_CFG(eng).wave_table_max = WAVE_TABLE_MAX_DEFAULT;
    }
  }

  sk_grain_init_lut();
  if (eng == &skred_global_engine) {
    synth_config_set_voices(vc);
  } else {
    int n = vc < 1 ? 1 : (vc > VOICE_MAX_HARD_LIMIT ? VOICE_MAX_HARD_LIMIT : vc);
    SK_ENG_CFG(eng).voice_max = VOICE_ALIGN_UP(n);
  }
  if (verbose) printf("# vc = %d\n", vc);

  if (verbose) printf("# synth_config.voice_max = %d\n", SK_ENG_CFG_C(eng).voice_max);
  if (verbose) printf("# synth_config.wave_table_max = %d\n", SK_ENG_CFG_C(eng).wave_table_max);

  synth_alloc_voices_ctx(eng, SK_ENG_CFG_C(eng).voice_max);
  synth_alloc_waves_ctx(eng, SK_ENG_CFG_C(eng).wave_table_max);
  if (eng == &skred_global_engine) {
    eng->auto_rt = sk_auto_rt_default();
  } else {
    if (!eng->auto_rt) eng->auto_rt = sk_auto_rt_create(eng);
  }
  {
    sk_auto_rt_t *prev_auto = sk_auto_rt_bind(eng->auto_rt);
    auto_runtime_init(SK_ENG_CFG_C(eng).voice_max);
    sk_auto_rt_bind(prev_auto);
  }

  if (verbose) printf("# synth_config.voice_max = %d\n", SK_ENG_CFG_C(eng).voice_max);
  if (verbose) printf("# synth_config.wave_table_max = %d\n", SK_ENG_CFG_C(eng).wave_table_max);

  volume_set(VOLUME_DEFAULT);
  synth_master_limiter_set(0, -1.0f);
  memset(delay_bus, 0, sizeof(delay_bus));
  for (int bus = 0; bus < DELAY_BUS_COUNT; bus++) {
    delay_cache_params(eng, &delay_bus[bus]);
    delay_bus[bus].base_frames = delay_bus[bus].base_frames_target;
  }
  synth_track_defaults();
}

void synth_init(int vc) {
  synth_init_ctx(&skred_global_engine, vc);
}

void synth_free_ctx(skred_engine_t *eng) {
  if (!eng) eng = &skred_global_engine;
  if (eng->auto_rt || eng == &skred_global_engine) {
    sk_auto_rt_t *prev_auto = sk_auto_rt_bind(eng->auto_rt ? eng->auto_rt : sk_auto_rt_default());
    auto_runtime_free();
    sk_auto_rt_bind(prev_auto);
    if (eng != &skred_global_engine) {
      sk_auto_rt_destroy(eng->auto_rt);
      eng->auto_rt = NULL;
    }
  }
  synth_free_voices_ctx(eng);
  synth_free_waves_ctx(eng);
}

void synth_free(void) {
  synth_free_ctx(&skred_global_engine);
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
  atomic_store_int(&SK_ENG_SV(&skred_global_engine).record_pending[voice], track);
  return 0;
}

int synth_record_track_get(int voice) {
  if (voice < 0 || voice >= synth_config.voice_max) return -1;
  return atomic_load_int(&SK_ENG_SV(&skred_global_engine).record_pending[voice]);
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
  SK_ENG_SV(&skred_global_engine).mark_b[voice].tv_sec = 0;
  SK_ENG_SV(&skred_global_engine).mark_b[voice].tv_nsec = 0;
  //clock_gettime(VOICE_CLOCK, &SK_ENG_SV(&skred_global_engine).mark_a[voice]);
  SK_ENG_SV(&skred_global_engine).mark_go[voice] = 1;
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
static int   s_master_limiter_enabled    = 0;
static float s_master_limiter_ceiling_db = -1.0f;
static float s_master_limiter_ceiling    = 0.8912509f;
static float s_master_limiter_env        = 0.0f;
static float s_master_limiter_gr_db      = 0.0f;

void synth_master_limiter_set(int enabled, float ceiling_db) {
  if (!isfinite(ceiling_db)) ceiling_db = -1.0f;
  if (ceiling_db > 0.0f) ceiling_db = 0.0f;
  if (ceiling_db < -24.0f) ceiling_db = -24.0f;
  s_master_limiter_enabled = enabled ? 1 : 0;
  s_master_limiter_ceiling_db = ceiling_db;
  s_master_limiter_ceiling = powf(10.0f, ceiling_db / 20.0f);
  s_master_limiter_env = 0.0f;
  s_master_limiter_gr_db = 0.0f;
}

int synth_master_limiter_enabled(void) {
  return s_master_limiter_enabled;
}

float synth_master_limiter_ceiling_db(void) {
  return s_master_limiter_ceiling_db;
}

float synth_master_limiter_gr_db(void) {
  return s_master_limiter_gr_db;
}

static inline void master_safety_limit(skred_engine_t *engine, float *l, float *r) {
  float lv = *l;
  float rv = *r;
  if (!isfinite(lv)) lv = 0.0f;
  if (!isfinite(rv)) rv = 0.0f;
  if (s_master_limiter_enabled) {
    float pk = fabsf(lv);
    float pkr = fabsf(rv);
    if (pkr > pk) pk = pkr;
    float env = s_master_limiter_env;
    if (pk > env) {
      env = pk;
    } else {
      /* ~80ms release at 44.1/48kHz */
      float rel = 1.0f / (0.080f * (float)(MAIN_SAMPLE_RATE > 0 ? MAIN_SAMPLE_RATE : 44100));
      env += rel * (pk - env);
    }
    s_master_limiter_env = env;
    float ceil = s_master_limiter_ceiling;
    if (env > ceil && env > 1e-9f) {
      float g = ceil / env;
      lv *= g;
      rv *= g;
      s_master_limiter_gr_db = 20.0f * log10f(g);
    } else {
      s_master_limiter_gr_db = 0.0f;
    }
  }
  *l = lv;
  *r = rv;
}

static inline float master_soft_clip(float x) {
  // Cubic soft-clip: transparent near zero, rounds peaks, hard clips at 1.5
  if (x < -1.5f) return -1.0f;
  if (x > 1.5f) return 1.0f;
  return x - 0.148148148f * x * x * x;
}

#include "gen/synth_pipeline_gen.inc"
#include "synth-stages.h"

static float s_env_block_buf[VOICE_MAX_HARD_LIMIT][5][128];

void synth_capture(skred_engine_t *engine, float *buffer, float *input, int num_frames,
                   int num_channels, int input_channels, void *user) {
  if (num_frames > 128) {
    synth_record_bus_t *orig_bus = (synth_record_bus_t *)user;
    synth_record_bus_t chunk_bus;
    int offset = 0;
    while (offset < num_frames) {
      int chunk = num_frames - offset;
      if (chunk > 128) chunk = 128;
      float *out_chunk = buffer + ((size_t)offset * num_channels);
      float *in_chunk = input ? (input + ((size_t)offset * input_channels)) : NULL;
      void *chunk_user = user;
      if (orig_bus && orig_bus->frames && orig_bus->channels > 0) {
        chunk_bus = *orig_bus;
        chunk_bus.frames = orig_bus->frames + ((size_t)offset * (size_t)orig_bus->channels);
        chunk_user = &chunk_bus;
      }
      synth_capture(engine, out_chunk, in_chunk, chunk, num_channels, input_channels, chunk_user);
      offset += chunk;
    }
    return;
  }
  (void)input;
  sk_auto_rt_t *prev_auto = engine->auto_rt ? sk_auto_rt_bind(engine->auto_rt) : NULL;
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
    SK_ENG_SV(engine).record[n] = atomic_load_int(&SK_ENG_SV(engine).record_pending[n]);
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

  if (this_capture && this_capture_channels > 0) {
    extern void synth_grain_live_write(const float *in, int nframes, int inch);
    synth_grain_live_write(this_capture, num_frames, this_capture_channels);
  }

  //BEN_MARK_A(bench, benchp, num_frames, bencho);


  uint64_t callback_sample = SAMPLE_COUNT_ADD(num_frames);
  auto_runtime_process_updates(callback_sample);

  /* @stage voice_active_prepass
   * @title            Voice Activity & Cross-Modulation Dependency Pre-Pass
   * @scope            engine
   * @rate             block
   * @phase            prepass
   * @reads            [SK_ENG_SV(engine).finished, SK_ENG_SV(engine).one_shot, SK_ENG_SV(engine).use_amp_envelope, SK_ENG_SV(engine).cz_mod_osc, SK_ENG_SV(engine).freq_mod_osc, SK_ENG_SV(engine).amp_mod_osc, SK_ENG_SV(engine).ring_osc, SK_ENG_SV(engine).pwm_mod_osc, SK_ENG_SV(engine).link_sync, SK_ENG_SV(engine).mark_go]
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
    if (auto_voice_has_active_lanes(n) || SK_ENG_SV(engine).mark_go[n] ||
        (!SK_ENG_SV(engine).finished[n] && (SK_ENG_SV(engine).one_shot[n] || !SK_ENG_SV(engine).use_amp_envelope[n]))) {
      voice_active[n] = 1;
    }
  }

  for (int n = 0; n < nvoices; n++) {
    if (!voice_active[n]) continue;
    int m;
    if (SK_ENG_SV(engine).cz_mode[n] != 0 && SK_ENG_SV(engine).cz_mod_depth[n] != 0.0f) {
      m = SK_ENG_SV(engine).cz_mod_osc[n];   if (m >= 0 && m < nvoices) voice_active[m] = 1;
    }
    m = SK_ENG_SV(engine).freq_mod_osc[n]; if (m >= 0 && m < nvoices) voice_active[m] = 1;
    m = SK_ENG_SV(engine).amp_mod_osc[n];  if (m >= 0 && m < nvoices) voice_active[m] = 1;
    m = SK_ENG_SV(engine).ring_osc[n];     if (m >= 0 && m < nvoices) voice_active[m] = 1;
    m = SK_ENG_SV(engine).pwm_mod_osc[n];  if (m >= 0 && m < nvoices) voice_active[m] = 1;
  }

  /* A hard-sync master must keep running while any of its targets sounds,
     even if the master's own note has ended (it is the clock for them). */
  for (int n = 0; n < nvoices; n++) {
    for (int k = 0; k < SYNTH_VOICE_LINKS_MAX; k++) {
      int t = (int)SK_ENG_SV(engine).link_sync[k][n];
      if (SK_ENG_SV(engine).link_sync[k][n] >= 0.0f && t < nvoices && voice_active[t]) { voice_active[n] = 1; break; }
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

  uint64_t auto_voice_mask = auto_runtime_active_voice_mask();
  uint8_t env_block_mask[VOICE_MAX] = {0};
  uint8_t rem_lane_mask[VOICE_MAX] = {0};

  for (int n = 0; n < nvoices; n++) {
    if (voice_active[n] && (!SK_ENG_SV(engine).paused || !SK_ENG_SV(engine).paused[n]) &&
        ((n < 64) ? ((auto_voice_mask & (1ULL << n)) != 0) : auto_runtime_voice_is_active(n))) {
      float *ptrs[5] = {
        s_env_block_buf[n][0], s_env_block_buf[n][1], s_env_block_buf[n][2],
        s_env_block_buf[n][3], s_env_block_buf[n][4]
      };
      auto_runtime_step_env_block(callback_sample, num_frames, n, SYNTH_OP_AMP_ENV,
                                  ptrs, &env_block_mask[n], &rem_lane_mask[n]);
    }
  }

  sk_frame_ctx_t fc;
  fc.engine = engine;
  fc.buffer = buffer;
  fc.record_frames = record_frames;
  fc.track_gain = track_gain;
  fc.synth_random = &synth_random;
  fc.num_channels = num_channels;
  fc.scope_tap_source = atomic_load_int(&engine->scope_tap_source);
  fc.scope_tap_index = atomic_load_int(&engine->scope_tap_index);
  fc.scope_tap_write_pos = atomic_load_uint64(&engine->scope_tap_write_pos);

  for (int i = 0; i < num_frames; i++) {
    uint64_t current_sample = callback_sample + (uint64_t)i;
    auto_runtime_process_updates(current_sample);
    fc.frame_idx = i;
    fc.current_sample = current_sample;

#define SK3_RUN_FRAME_STAGE(id, fn, scope, rate, parent) fn(&fc);
    SK3_PIPELINE_PHASE_FRAME_SETUP(SK3_RUN_FRAME_STAGE)
#undef SK3_RUN_FRAME_STAGE

    uint64_t noise_raw = audio_rng_next(&synth_random);
    float whiteish = 0.0f;
    int whiteish_ready = 0;

    for (int block = 0; block < num_blocks; block++) {
      if (!block_active[block]) continue;
      for (int b = 0; b < VOICE_ALIGN; b++) {
        int n = block * VOICE_ALIGN + b;
        sk_voice_ctx_t vc;
        vc.n = n;
        vc.skip = 0;
        vc.auto_voice_mask = auto_voice_mask;
        vc.voice_active = voice_active;
        vc.env_block_mask = env_block_mask[n];
        vc.rem_lane_mask = rem_lane_mask[n];
        vc.env_buf = s_env_block_buf[n];
        vc.noise_raw = noise_raw;
        vc.whiteish = whiteish;
        vc.whiteish_ready = whiteish_ready;
        vc.f = 0.0f;

#define SK3_RUN_VOICE_STAGE(id, fn, scope, rate, parent) \
        fn(&fc, &vc); if (vc.skip) continue;
        SK3_PIPELINE_PHASE_VOICE_DSP_TOP(SK3_RUN_VOICE_STAGE)
#undef SK3_RUN_VOICE_STAGE

        whiteish = vc.whiteish;
        whiteish_ready = vc.whiteish_ready;
      } // end block b
    } // end block

#define SK3_RUN_FRAME_STAGE(id, fn, scope, rate, parent) fn(&fc);
    SK3_PIPELINE_PHASE_MIX_EFFECTS(SK3_RUN_FRAME_STAGE)
    SK3_PIPELINE_PHASE_OUTPUT_ROUTING(SK3_RUN_FRAME_STAGE)
#undef SK3_RUN_FRAME_STAGE
  }

  atomic_store_uint64(&engine->scope_tap_write_pos, fc.scope_tap_write_pos);

  if (engine->ping_requested && num_frames > 0) {
    for (int channel = 0; channel < num_channels; channel++) {
      buffer[channel] = 1.0f;
    }
    engine->ping_requested = 0;
  }

  //BEN_MARK_B(bench, benchp, bencho);
  if (engine->auto_rt) sk_auto_rt_bind(prev_auto);
}

void synth(skred_engine_t *engine, float *buffer, float *input, int num_frames, int num_channels,
           void *user) {
  synth_capture(engine, buffer, input, num_frames, num_channels,
                input ? AUDIO_CHANNELS : 0, user);
}

#define SK_LIVE_GRAIN_RING_SIZE 16384
static float s_live_grain_ring[2][SK_LIVE_GRAIN_RING_SIZE];
static uint32_t s_live_grain_write = 0;
static sk_grain_state_t s_voice_grain_state[VOICE_MAX_HARD_LIMIT];
static double s_voice_grain_scanned[VOICE_MAX_HARD_LIMIT];

void synth_grain_voice_reset(int voice) {
  if (voice < 0 || voice >= VOICE_MAX_HARD_LIMIT) return;
  s_voice_grain_scanned[voice] = 0.0;
  sk_grain_init(&s_voice_grain_state[voice], (uint32_t)(voice + 1) * 2654435761u);
}

void synth_grain_voice_seek(int voice, double pos) {
  if (voice < 0 || voice >= VOICE_MAX_HARD_LIMIT) return;
  double p = (isfinite(pos) && pos >= 0.0) ? pos : 0.0;
  s_voice_grain_scanned[voice] = p;
  s_voice_grain_state[voice].grain_pos = p;
  for (int h = 0; h < SK_GRAIN_HEADS; h++) {
    s_voice_grain_state[voice].start[h] = p;
  }
}

void synth_grain_live_write(const float *in, int nframes, int inch) {
  if (!in || nframes <= 0 || inch <= 0) return;
  for (int i = 0; i < nframes; i++) {
    uint32_t idx = (s_live_grain_write + (uint32_t)i) & (SK_LIVE_GRAIN_RING_SIZE - 1u);
    float l = in[(size_t)i * (size_t)inch + 0];
    float r = (inch >= 2) ? in[(size_t)i * (size_t)inch + 1] : l;
    s_live_grain_ring[0][idx] = l;
    s_live_grain_ring[1][idx] = r;
  }
  s_live_grain_write = (s_live_grain_write + (uint32_t)nframes) & (SK_LIVE_GRAIN_RING_SIZE - 1u);
}

static void synth_grain_fill_params(int voice, sk_grain_params_t *gp) {
  skred_engine_t *engine = &skred_global_engine;
  int sr = engine->sample_rate > 0 ? engine->sample_rate : 48000;
  float sr_ms = (float)sr / 1000.0f;
  float ms = SK_ENG_SV(&skred_global_engine).grain_size_ms ? SK_ENG_SV(&skred_global_engine).grain_size_ms[voice] : 25.0f;
  float jit = SK_ENG_SV(&skred_global_engine).grain_jitter_ms ? SK_ENG_SV(&skred_global_engine).grain_jitter_ms[voice] : 0.0f;
  gp->grain_size = ms * sr_ms;
  if (gp->grain_size < 1.0f) gp->grain_size = 1.0f;
  gp->pitch_ratio = SK_ENG_SV(&skred_global_engine).grain_pitch ? SK_ENG_SV(&skred_global_engine).grain_pitch[voice] : 1.0f;
  gp->tempo_ratio = SK_ENG_SV(&skred_global_engine).grain_tempo ? SK_ENG_SV(&skred_global_engine).grain_tempo[voice] : 1.0f;
  gp->jitter = jit * sr_ms;
}

float synth_grain_process_sample(int voice, const float *src, size_t src_len) {
  if (voice < 0 || voice >= VOICE_MAX_HARD_LIMIT || !src || src_len == 0) return 0.0f;
  skred_engine_t *engine = &skred_global_engine;
  if (SK_ENG_SV(&skred_global_engine).one_shot && SK_ENG_SV(&skred_global_engine).one_shot[voice] && SK_ENG_SV(&skred_global_engine).finished && SK_ENG_SV(&skred_global_engine).finished[voice]) return 0.0f;
  sk_grain_params_t gp;
  synth_grain_fill_params(voice, &gp);
  int sr = engine->sample_rate > 0 ? engine->sample_rate : 48000;
  float table_rate = (SK_ENG_SV(&skred_global_engine).table_rate && SK_ENG_SV(&skred_global_engine).table_rate[voice] > 0.0f) ? SK_ENG_SV(&skred_global_engine).table_rate[voice] : (float)sr;
  float rate_ratio = table_rate / (float)sr;
  if (rate_ratio != 1.0f) {
    gp.grain_size *= rate_ratio;
    if (gp.grain_size < 1.0f) gp.grain_size = 1.0f;
    gp.pitch_ratio *= rate_ratio;
    gp.tempo_ratio *= rate_ratio;
    gp.jitter *= rate_ratio;
  }
  float out = 0.0f;
  sk_grain_process(&s_voice_grain_state[voice], &gp, src, src_len, &out, 1);
  if (SK_ENG_SV(&skred_global_engine).one_shot && SK_ENG_SV(&skred_global_engine).one_shot[voice] && fabsf(gp.tempo_ratio) > 1e-4f) {
    s_voice_grain_scanned[voice] += (double)fabsf(gp.tempo_ratio);
    if (s_voice_grain_scanned[voice] >= (double)src_len && SK_ENG_SV(&skred_global_engine).finished) {
      SK_ENG_SV(&skred_global_engine).finished[voice] = 1;
    }
  }
  return out;
}

float synth_grain_process_live(int voice, int ch) {
  if (voice < 0 || voice >= VOICE_MAX_HARD_LIMIT) return 0.0f;
  int c = (ch == 1) ? 1 : 0;
  sk_grain_params_t gp;
  synth_grain_fill_params(voice, &gp);
  if (gp.grain_size > (float)(SK_LIVE_GRAIN_RING_SIZE / 2)) {
    gp.grain_size = (float)(SK_LIVE_GRAIN_RING_SIZE / 2);
  }
  if (fabsf(gp.tempo_ratio - 1.0f) < 1e-4f) {
    double behind = (double)s_live_grain_write - (double)gp.grain_size;
    while (behind < 0.0) behind += (double)SK_LIVE_GRAIN_RING_SIZE;
    s_voice_grain_state[voice].grain_pos = behind;
  }
  float out = 0.0f;
  sk_grain_process(&s_voice_grain_state[voice], &gp,
                   s_live_grain_ring[c], SK_LIVE_GRAIN_RING_SIZE, &out, 1);
  return out;
}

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

