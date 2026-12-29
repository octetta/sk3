#include "synth.h"
#include "synth-internal.h"
#include "sk_dsp.h"

static inline skred_engine_t *delay_eng(skred_engine_t *engine) {
  return engine ? engine : synth_active_get();
}
#include "util.h"
#include <math.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include "control-events.h"

static float delay_quantize(const delay_bus_t *bus, float x) {
  if (bus->native) {
    // Full float precision, no bit-depth reduction. Still safety-clamped
    // well above unity so a runaway feedback setting can't produce inf/nan.
    return clampf(x, -4.0f, 4.0f);
  }
  x = clampf(x, -1.0f, 1.0f);
  return roundf(x * bus->quant_levels) * (1.0f / bus->quant_levels);
}

static int delay_bus_index(int bus) {
  if (bus < 1 || bus > DELAY_BUS_COUNT) return -1;
  return bus - 1;
}

static float delay_base_ms(const delay_bus_t *bus) {
  int coarse = bus->coarse;
  int fine = bus->fine;
  float base_ms;
  float fine_factor;

  if (coarse < 0) coarse = 0;
  if (coarse > 7) coarse = 7;
  base_ms = 8.0f * (float)(1 << (coarse > 7 ? 7 : coarse));
  fine_factor = 0.5f + ((float)fine / 15.0f) * 0.5f;
  return base_ms * fine_factor;
}

static float delay_feedback_gain(const delay_bus_t *bus) {
  return ((float)bus->feedback / 15.0f) * 0.82f;
}

static float delay_lfo_hz(const delay_bus_t *bus) {
  return ((float)bus->mod_freq / 31.0f) * 10.0f;
}

static float delay_mod_depth_frames(const skred_engine_t *engine, const delay_bus_t *bus) {
  float depth = (float)bus->mod_depth / 31.0f;
  float base_frames = delay_base_ms(bus) * (float)SK_ENG_SR(engine) * 0.001f;
  return base_frames * depth * 0.25f;
}

static float delay_stereo_offset_frames(const skred_engine_t *engine, const delay_bus_t *bus) {
  float depth = (float)bus->mod_depth / 31.0f;
  return (2.0f + depth * 8.0f) * (float)SK_ENG_SR(engine) * 0.001f;
}

static float delay_hp_coeff(const skred_engine_t *engine, const delay_bus_t *bus);
static float delay_damping_coeff(const skred_engine_t *engine, const delay_bus_t *bus);
void delay_cache_params(skred_engine_t *engine, delay_bus_t *bus) {
  float sr = (float)SK_ENG_SR(engine);
  bus->base_frames_target = delay_base_ms(bus) * sr * 0.001f;
  bus->feedback_gain = delay_feedback_gain(bus);
  bus->lfo_phase_inc = 2.0f * (float)M_PI * delay_lfo_hz(bus) / sr;
  bus->mod_depth_frames = delay_mod_depth_frames(engine, bus);
  bus->stereo_offset_frames = delay_stereo_offset_frames(engine, bus);
  bus->wet = (float)bus->level / 15.0f;
  bus->damping_coeff = delay_damping_coeff(engine, bus);
  bus->hp_coeff = delay_hp_coeff(engine, bus);
  {
    int effective_bits = bus->bits > 0 ? bus->bits : 12;
    if (effective_bits > 16) effective_bits = 16;
    bus->quant_levels = (float)((1 << (effective_bits - 1)) - 1);
    if (bus->quant_levels < 1.0f) bus->quant_levels = 1.0f;
  }
}

static float delay_read_buf(const float *buf, int write, float delay_frames) {
  return sk_delay_read_linear(buf, DELAY_MAX_FRAMES, write, delay_frames);
}

static float delay_damping_coeff(const skred_engine_t *engine, const delay_bus_t *bus) {
  return sk_delay_damping_coeff((float)bus->damping / 15.0f, (float)SK_ENG_SR(engine));
}

static float delay_hp_coeff(const skred_engine_t *engine, const delay_bus_t *bus) {
  return sk_delay_hp_coeff((float)bus->hp / 15.0f, (float)SK_ENG_SR(engine));
}

// One-pole lowpass followed by one-pole highpass on the feedback path.
// damping = tone/darkening, hp = removes low-end buildup on long feedback chains.
static float delay_filter_feedback(skred_engine_t *engine, delay_bus_t *bus, int ch, float x) {
  bus->lp_state[ch] += bus->damping_coeff * (x - bus->lp_state[ch]);
  float y = bus->hp_coeff * (bus->hp_state[ch] + bus->lp_state[ch] - bus->hp_prev[ch]);
  bus->hp_prev[ch] = bus->lp_state[ch];
  bus->hp_state[ch] = y;
  return y;
}

void delay_process(skred_engine_t *engine, delay_bus_t *bus, float in_left, float in_right, float *left, float *right) {
  float lfo = 0.0f;
  float mod_frames;
  float delayed_left;
  float delayed_right;
  float stereo_offset = 0.0f;

  bus->base_frames += DELAY_TIME_SMOOTHING * (bus->base_frames_target - bus->base_frames);

  if (bus->mod_depth > 0) {
    lfo = sinf(bus->lfo_phase);
    if (bus->mod_freq > 0) {
      bus->lfo_phase += bus->lfo_phase_inc;
      if (bus->lfo_phase >= 2.0f * (float)M_PI)
        bus->lfo_phase -= 2.0f * (float)M_PI;
    }
    stereo_offset = bus->stereo_offset_frames;
  }

  mod_frames = lfo * bus->mod_depth_frames;
  delayed_left = delay_read_buf(bus->buffer, bus->write, bus->base_frames + mod_frames);
  delayed_right = bus->pingpong
      ? delay_read_buf(bus->buffer_r, bus->write_r, bus->base_frames - mod_frames + stereo_offset)
      : delay_read_buf(bus->buffer, bus->write, bus->base_frames - mod_frames + stereo_offset);

  float fb_left  = bus->pingpong ? delayed_right : (delayed_left + delayed_right) * 0.5f;
  float fb_right = bus->pingpong ? delayed_left  : fb_left;
  fb_left = delay_filter_feedback(engine, bus, 0, fb_left);
  if (bus->pingpong) fb_right = delay_filter_feedback(engine, bus, 1, fb_right);

  float fb_gain = bus->freeze ? 1.0f : bus->feedback_gain;
  float feed_l = bus->freeze ? 0.0f : in_left;
  float feed_r = bus->freeze ? 0.0f : in_right;
  float write_left = delay_quantize(bus, feed_l + fb_left * fb_gain);
  bus->buffer[bus->write] = write_left;
  bus->write++;
  if (bus->write >= DELAY_MAX_FRAMES) bus->write = 0;

  if (bus->pingpong) {
    float write_right = delay_quantize(bus, feed_r + fb_right * fb_gain);
    bus->buffer_r[bus->write_r] = write_right;
    bus->write_r++;
    if (bus->write_r >= DELAY_MAX_FRAMES) bus->write_r = 0;
  }

  if (left) *left = delayed_left * bus->wet;
  if (right) *right = delayed_right * bus->wet;
  bus->last_out_l = left ? *left : 0.0f;
  bus->last_out_r = right ? *right : 0.0f;

  if (fabsf(in_left) + fabsf(in_right) + fabsf(delayed_left) + fabsf(delayed_right) +
      fabsf(write_left) > 0.0000001f) {
    bus->active = 1;
    bus->idle_frames = 0;
  } else if (bus->idle_frames >= DELAY_MAX_FRAMES) {
    bus->active = 0;
  } else {
    bus->idle_frames++;
  }
}

int delay_voice_can_send(skred_engine_t *engine, int voice) {
  if (sk_voice_invalid(engine ? engine : &skred_global_engine, voice)) return 0;
  return 1;
}

int delay_send_set(skred_engine_t *engine, int voice, float amount) {
  skred_engine_t *eng = engine ? engine : &skred_global_engine;
  if (voice < 0 || voice >= eng->config.voice_max || !isfinite(amount))
    return SYNTH_INVALID_VOICE;
  if (amount > 1.0f) amount /= 15.0f;
  SK_ENG_SV(eng).delay_send[voice] = clampf(amount, 0.0f, 1.0f);
  return 0;
}

int delay_params_set(skred_engine_t *engine, int bus_number, int coarse, int fine, int feedback, int mod_freq,
                     int mod_depth, int level) {
  skred_engine_t *eng = delay_eng(engine);
  int index = delay_bus_index(bus_number);
  if (index < 0) return SYNTH_INVALID_VOICE;
  delay_bus_t *bus = &eng->delay_bus[index];
  bus->coarse = clampi(coarse, 0, 7);
  bus->fine = clampi(fine, 0, 15);
  bus->feedback = clampi(feedback, 0, 15);
  bus->mod_freq = clampi(mod_freq, 0, 31);
  bus->mod_depth = clampi(mod_depth, 0, 31);
  bus->level = clampi(level, 0, 15);
  delay_cache_params(eng, bus);
  return 0;
}

void delay_params_get(skred_engine_t *engine, int bus_number, int *coarse, int *fine, int *feedback, int *mod_freq,
                      int *mod_depth, int *level) {
  skred_engine_t *eng = delay_eng(engine);
  int index = delay_bus_index(bus_number);
  if (index < 0) {
    if (coarse) *coarse = 0;
    if (fine) *fine = 0;
    if (feedback) *feedback = 0;
    if (mod_freq) *mod_freq = 0;
    if (mod_depth) *mod_depth = 0;
    if (level) *level = 0;
    return;
  }
  delay_bus_t *bus = &eng->delay_bus[index];
  if (coarse) *coarse = bus->coarse;
  if (fine) *fine = bus->fine;
  if (feedback) *feedback = bus->feedback;
  if (mod_freq) *mod_freq = bus->mod_freq;
  if (mod_depth) *mod_depth = bus->mod_depth;
  if (level) *level = bus->level;
}

int delay_damping_set(skred_engine_t *engine, int bus_number, int damping, int hp) {
  skred_engine_t *eng = delay_eng(engine);
  int index = delay_bus_index(bus_number);
  if (index < 0) return SYNTH_INVALID_VOICE;
  delay_bus_t *bus = &eng->delay_bus[index];
  bus->damping = clampi(damping, 0, 15);
  bus->hp = clampi(hp, 0, 15);
  delay_cache_params(eng, bus);
  return 0;
}

int delay_freeze_set(skred_engine_t *engine, int bus_number, int on) {
  skred_engine_t *eng = delay_eng(engine);
  int index = delay_bus_index(bus_number);
  if (index < 0) return SYNTH_INVALID_VOICE;
  eng->delay_bus[index].freeze = on ? 1 : 0;
  return 0;
}

int delay_pingpong_set(skred_engine_t *engine, int bus_number, int on) {
  skred_engine_t *eng = delay_eng(engine);
  int index = delay_bus_index(bus_number);
  if (index < 0) return SYNTH_INVALID_VOICE;
  eng->delay_bus[index].pingpong = on ? 1 : 0;
  return 0;
}

void delay_damping_get(skred_engine_t *engine, int bus_number, int *damping, int *hp) {
  skred_engine_t *eng = delay_eng(engine);
  int index = delay_bus_index(bus_number);
  if (index < 0) {
    if (damping) *damping = 0;
    if (hp) *hp = 0;
    return;
  }
  delay_bus_t *bus = &eng->delay_bus[index];
  if (damping) *damping = bus->damping;
  if (hp) *hp = bus->hp;
}

int delay_freeze_get(skred_engine_t *engine, int bus_number) {
  skred_engine_t *eng = delay_eng(engine);
  int index = delay_bus_index(bus_number);
  return index < 0 ? 0 : eng->delay_bus[index].freeze;
}

int delay_pingpong_get(skred_engine_t *engine, int bus_number) {
  skred_engine_t *eng = delay_eng(engine);
  int index = delay_bus_index(bus_number);
  return index < 0 ? 0 : eng->delay_bus[index].pingpong;
}

int delay_grit_set(skred_engine_t *engine, int bus_number, int bits, int native) {
  skred_engine_t *eng = delay_eng(engine);
  int index = delay_bus_index(bus_number);
  if (index < 0) return SYNTH_INVALID_VOICE;
  delay_bus_t *bus = &eng->delay_bus[index];
  bus->bits = clampi(bits, 0, 16);
  bus->native = native ? 1 : 0;
  delay_cache_params(eng, bus);
  return 0;
}

void delay_grit_get(skred_engine_t *engine, int bus_number, int *bits, int *native) {
  skred_engine_t *eng = delay_eng(engine);
  int index = delay_bus_index(bus_number);
  if (index < 0) {
    if (bits) *bits = 0;
    if (native) *native = 0;
    return;
  }
  delay_bus_t *bus = &eng->delay_bus[index];
  if (bits) *bits = bus->bits;
  if (native) *native = bus->native;
}

int delay_time_ms_set(skred_engine_t *engine, int bus_number, float target_ms) {
  skred_engine_t *eng = delay_eng(engine);
  int index = delay_bus_index(bus_number);
  if (index < 0) return SYNTH_INVALID_VOICE;
  delay_bus_t *bus = &eng->delay_bus[index];

  float max_ms = 8.0f * (float)(1 << 7);   // 1024ms
  if (target_ms < 4.0f) target_ms = 4.0f;
  if (target_ms > max_ms) target_ms = max_ms;

  int coarse = (int)ceilf(log2f(target_ms / 8.0f) - 1e-6f);
  coarse = clampi(coarse, 0, 7);
  float base = 8.0f * (float)(1 << coarse);
  float fine_factor = clampf(target_ms / base, 0.5f, 1.0f);
  int fine = (int)roundf((fine_factor - 0.5f) / 0.5f * 15.0f);

  bus->coarse = coarse;
  bus->fine = clampi(fine, 0, 15);
  delay_cache_params(eng, bus);
  return 0;
}

// division: 1.0 = quarter note, 0.5 = eighth, 0.75 = dotted eighth, 1.5 = dotted quarter, etc.
int delay_time_sync_set(skred_engine_t *engine, int bus_number, float bpm, float division) {
  if (bpm <= 0.0f || division <= 0.0f) return SYNTH_INVALID_VOICE;
  float quarter_ms = 60000.0f / bpm;
  return delay_time_ms_set(engine, bus_number, quarter_ms * division);
}

void delay_clear(skred_engine_t *engine) {
  skred_engine_t *eng = delay_eng(engine);
  for (int i = 0; i < DELAY_BUS_COUNT; i++) {
    delay_bus_t *bus = &eng->delay_bus[i];
    memset(bus->buffer, 0, sizeof(bus->buffer));
    memset(bus->buffer_r, 0, sizeof(bus->buffer_r));
    bus->write = 0;
    bus->write_r = 0;
    bus->active = 0;
    bus->idle_frames = 0;
    bus->lfo_phase = 0.0f;
    bus->lp_state[0] = bus->lp_state[1] = 0.0f;
    bus->hp_state[0] = bus->hp_state[1] = 0.0f;
    bus->hp_prev[0]  = bus->hp_prev[1]  = 0.0f;
  }
  chorus_bus_clear_ctx(eng);
  reverb_bus_clear_ctx(eng);
}

static void delay_format_bus(skred_engine_t *eng, char *out, size_t out_size, int index) {
  delay_bus_t *bus = &eng->delay_bus[index];
  snprintf(out, out_size,
    "DL%d,%d,%d,%d,%d,%d,%d DD%d,%d DF%d DP%d DG%d,%d\n",
    index + 1, bus->coarse, bus->fine, bus->feedback, bus->mod_freq,
    bus->mod_depth, bus->level, bus->damping, bus->hp, bus->freeze,
    bus->pingpong, bus->bits, bus->native);
}

const char *delay_bus_format_ctx(skred_engine_t *engine, int bus_number) {
  skred_engine_t *eng = delay_eng(engine);
  static _Thread_local char out[160];
  int index = delay_bus_index(bus_number);
  if (index < 0) {
    snprintf(out, sizeof(out), "# DL invalid bus=%d range=1..%d\n",
             bus_number, DELAY_BUS_COUNT);
  } else {
    delay_format_bus(eng, out, sizeof(out), index);
  }
  return out;
}

const char *delay_bus_format(int bus_number) {
  return delay_bus_format_ctx(NULL, bus_number);
}

const char *delay_format_ctx(skred_engine_t *engine) {
  skred_engine_t *eng = delay_eng(engine);
  static _Thread_local char out[640];
  size_t used = 0;
  out[0] = '\0';
  for (int i = 0; i < DELAY_BUS_COUNT; i++) {
    char line[160];
    delay_format_bus(eng, line, sizeof(line), i);
    int wrote = snprintf(out + used, sizeof(out) - used, "%s", line);
    if (wrote < 0) break;
    if ((size_t)wrote >= sizeof(out) - used) {
      used = sizeof(out) - 1;
      break;
    }
    used += (size_t)wrote;
  }
  return out;
}

const char *delay_format(void) {
  return delay_format_ctx(NULL);
}

const char *delay_status_ctx(skred_engine_t *engine) {
  skred_engine_t *eng = delay_eng(engine);
  static _Thread_local char out[96];
  int active = 0;
  int sends = 0;
  int eligible = 0;

  for (int i = 0; i < DELAY_BUS_COUNT; i++) {
    if (eng->delay_bus[i].active) active++;
  }

  for (int voice = 0; voice < eng->config.voice_max; voice++) {
    if (SK_ENG_SV(eng).delay_send[voice] <= 0.0f) continue;
    sends++;
    int track = atomic_load_int(&SK_ENG_SV(eng).record_pending[voice]);
    if (track >= 1 && track <= RECORD_TRACK_MAX &&
        delay_voice_can_send(eng, voice)) {
      eligible++;
    }
  }

  snprintf(out, sizeof(out), "delay: active %d/%d sends:%d eligible:%d\n",
           active, DELAY_BUS_COUNT, sends, eligible);
  return out;
}

const char *delay_status(void) {
  return delay_status_ctx(&skred_global_engine);
}

int volume_set_ctx(skred_engine_t *engine, float v) {
  skred_engine_t *eng = engine ? engine : &skred_global_engine;
  eng->volume_user = v;
  eng->volume_final = DB_TO_LINEAR(v);
  return 0;
}

int volume_set(float v) {
  return volume_set_ctx(&skred_global_engine, v);
}

float volume_get_ctx(const skred_engine_t *engine) {
  const skred_engine_t *eng = engine ? engine : &skred_global_engine;
  return eng->volume_user;
}

float volume_get(void) {
  return volume_get_ctx(&skred_global_engine);
}

void audio_rng_init(uint64_t *rng, uint64_t seed);
float audio_rng_float(uint64_t *rng);

/* --------------------------------------------------------------------------
 * Shared Stereo Chorus Bus (zero-alloc, sparse bypass when silent)
 * -------------------------------------------------------------------------- */

int chorus_bus_active = 0;
int reverb_bus_active = 0;

void chorus_bus_clear_ctx(skred_engine_t *eng) {
  if (!eng) eng = &skred_global_engine;
  memset(eng->chorus.buf_l, 0, sizeof(eng->chorus.buf_l));
  memset(eng->chorus.buf_r, 0, sizeof(eng->chorus.buf_r));
  eng->chorus.write_idx = 0;
  eng->chorus.lfo_phase = 0.0f;
  eng->chorus.active = 0;
  if (eng == &skred_global_engine) chorus_bus_active = 0;
  eng->chorus.silent_frames = 0;
}

void chorus_bus_clear(void) {
  chorus_bus_clear_ctx(&skred_global_engine);
}

int chorus_bus_set_ctx(skred_engine_t *eng, float rate_hz, float depth_ms, float level, float feedback) {
  if (!eng) eng = &skred_global_engine;
  if (rate_hz < 0.05f) rate_hz = 0.05f;
  if (rate_hz > 10.0f) rate_hz = 10.0f;
  if (depth_ms < 0.0f) depth_ms = 0.0f;
  if (depth_ms > 20.0f) depth_ms = 20.0f;
  if (level < 0.0f) level = 0.0f;
  if (level > 1.0f) level = 1.0f;
  if (feedback < 0.0f) feedback = 0.0f;
  if (feedback > 0.7f) feedback = 0.7f;
  eng->chorus.rate_hz = rate_hz;
  eng->chorus.depth_ms = depth_ms;
  eng->chorus.level = level;
  eng->chorus.feedback = feedback;
  return 0;
}

int chorus_bus_set(float rate_hz, float depth_ms, float level, float feedback) {
  return chorus_bus_set_ctx(&skred_global_engine, rate_hz, depth_ms, level, feedback);
}

void chorus_bus_get_ctx(const skred_engine_t *eng, float *rate_hz, float *depth_ms, float *level, float *feedback) {
  if (!eng) eng = &skred_global_engine;
  if (rate_hz) *rate_hz = eng->chorus.rate_hz;
  if (depth_ms) *depth_ms = eng->chorus.depth_ms;
  if (level) *level = eng->chorus.level;
  if (feedback) *feedback = eng->chorus.feedback;
}

void chorus_bus_get(float *rate_hz, float *depth_ms, float *level, float *feedback) {
  chorus_bus_get_ctx(&skred_global_engine, rate_hz, depth_ms, level, feedback);
}

static inline float chorus_read_linear(const float *buf, int write_idx, float delay_samples) {
  float read_pos = (float)write_idx - delay_samples;
  while (read_pos < 0.0f) read_pos += (float)CHORUS_BUF_SIZE;
  int i0 = (int)read_pos;
  float frac = read_pos - (float)i0;
  i0 &= (CHORUS_BUF_SIZE - 1);
  int i1 = (i0 + 1) & (CHORUS_BUF_SIZE - 1);
  return buf[i0] + frac * (buf[i1] - buf[i0]);
}

void chorus_bus_process_ctx(skred_engine_t *eng, float in_l, float in_r, float *out_l, float *out_r) {
  if (!eng) eng = &skred_global_engine;
  sk_chorus_state_t *ch = &eng->chorus;
  if (in_l != 0.0f || in_r != 0.0f) {
    ch->active = 1;
    if (eng == &skred_global_engine) chorus_bus_active = 1;
    ch->silent_frames = 0;
  }
  if (!ch->active || ch->level <= 0.0f) {
    *out_l = 0.0f;
    *out_r = 0.0f;
    return;
  }

  int eng_sr = SK_ENG_SR(eng);
  float sr = (float)(eng_sr > 0 ? eng_sr : 44100);
  float base_samples = 12.0f * sr * 0.001f;
  float depth_samples = ch->depth_ms * sr * 0.001f;

  float lfo_l = sinf(ch->lfo_phase);
  float lfo_r = cosf(ch->lfo_phase);
  ch->lfo_phase += 2.0f * (float)M_PI * ch->rate_hz / sr;
  if (ch->lfo_phase >= 2.0f * (float)M_PI) {
    ch->lfo_phase -= 2.0f * (float)M_PI;
  }

  float d_l = base_samples + lfo_l * depth_samples;
  float d_r = base_samples + lfo_r * depth_samples;
  if (d_l < 1.0f) d_l = 1.0f;
  if (d_r < 1.0f) d_r = 1.0f;

  float wet_l = chorus_read_linear(ch->buf_l, ch->write_idx, d_l);
  float wet_r = chorus_read_linear(ch->buf_r, ch->write_idx, d_r);

  int w = ch->write_idx;
  ch->buf_l[w] = clampf(in_l + wet_r * ch->feedback, -4.0f, 4.0f);
  ch->buf_r[w] = clampf(in_r + wet_l * ch->feedback, -4.0f, 4.0f);
  ch->write_idx = (w + 1) & (CHORUS_BUF_SIZE - 1);

  *out_l = wet_l * ch->level;
  *out_r = wet_r * ch->level;

  if (fabsf(wet_l) < 1e-6f && fabsf(wet_r) < 1e-6f && in_l == 0.0f && in_r == 0.0f) {
    ch->silent_frames++;
    if (ch->silent_frames > (int)sr) {
      ch->active = 0;
      if (eng == &skred_global_engine) chorus_bus_active = 0;
    }
  } else {
    ch->silent_frames = 0;
  }
}

void chorus_bus_process(float in_l, float in_r, float *out_l, float *out_r) {
  chorus_bus_process_ctx(&skred_global_engine, in_l, in_r, out_l, out_r);
}

/* --------------------------------------------------------------------------
 * Shared Algorithmic Reverb Bus (Schroeder/Freeverb 4-comb + 2-allpass stereo)
 * -------------------------------------------------------------------------- */
#define REVERB_STEREO_SPREAD 23

static const int s_comb_tunings[REVERB_NUM_COMBS] = { 1557, 1617, 1491, 1422 };
static const int s_ap_tunings[REVERB_NUM_ALLPASSES] = { 556, 441 };

static void reverb_update_lengths(sk_reverb_state_t *rv, int sr) {
  if (sr <= 0) sr = 44100;
  if (rv->cached_sr == sr) return;
  rv->cached_sr = sr;
  float scale = (float)sr / 44100.0f;
  for (int i = 0; i < REVERB_NUM_COMBS; i++) {
    int len_l = (int)((float)s_comb_tunings[i] * scale);
    int len_r = (int)((float)(s_comb_tunings[i] + REVERB_STEREO_SPREAD) * scale);
    if (len_l < 1) len_l = 1;
    if (len_l >= REVERB_COMB_MAX) len_l = REVERB_COMB_MAX - 1;
    if (len_r < 1) len_r = 1;
    if (len_r >= REVERB_COMB_MAX) len_r = REVERB_COMB_MAX - 1;
    rv->comb_len_l[i] = len_l;
    rv->comb_len_r[i] = len_r;
  }
  for (int i = 0; i < REVERB_NUM_ALLPASSES; i++) {
    int len_l = (int)((float)s_ap_tunings[i] * scale);
    int len_r = (int)((float)(s_ap_tunings[i] + REVERB_STEREO_SPREAD) * scale);
    if (len_l < 1) len_l = 1;
    if (len_l >= REVERB_AP_MAX) len_l = REVERB_AP_MAX - 1;
    if (len_r < 1) len_r = 1;
    if (len_r >= REVERB_AP_MAX) len_r = REVERB_AP_MAX - 1;
    rv->ap_len_l[i] = len_l;
    rv->ap_len_r[i] = len_r;
  }
}

void reverb_bus_clear_ctx(skred_engine_t *eng) {
  if (!eng) eng = &skred_global_engine;
  sk_reverb_state_t *rv = &eng->reverb;
  memset(rv->comb_l, 0, sizeof(rv->comb_l));
  memset(rv->comb_r, 0, sizeof(rv->comb_r));
  memset(rv->comb_idx_l, 0, sizeof(rv->comb_idx_l));
  memset(rv->comb_idx_r, 0, sizeof(rv->comb_idx_r));
  memset(rv->comb_lp_l, 0, sizeof(rv->comb_lp_l));
  memset(rv->comb_lp_r, 0, sizeof(rv->comb_lp_r));
  memset(rv->ap_l, 0, sizeof(rv->ap_l));
  memset(rv->ap_r, 0, sizeof(rv->ap_r));
  memset(rv->ap_idx_l, 0, sizeof(rv->ap_idx_l));
  memset(rv->ap_idx_r, 0, sizeof(rv->ap_idx_r));
  rv->active = 0;
  if (eng == &skred_global_engine) reverb_bus_active = 0;
  rv->silent_frames = 0;
}

void reverb_bus_clear(void) {
  reverb_bus_clear_ctx(&skred_global_engine);
}

int reverb_bus_set_ctx(skred_engine_t *eng, int type, float level, float damp, float room) {
  if (!eng) eng = &skred_global_engine;
  sk_reverb_state_t *rv = &eng->reverb;
  if (type < 0) type = 0;
  if (type > 3) type = 3;
  if (level < 0.0f) level = 0.0f;
  if (level > 1.0f) level = 1.0f;

  float preset_damp = 0.35f;
  float preset_room = 0.84f;
  switch (type) {
    case 0: preset_room = 0.72f; preset_damp = 0.45f; break; /* Room */
    case 1: preset_room = 0.84f; preset_damp = 0.35f; break; /* Hall */
    case 2: preset_room = 0.88f; preset_damp = 0.15f; break; /* Plate */
    case 3: preset_room = 0.93f; preset_damp = 0.55f; break; /* Cavern */
  }
  rv->type = type;
  rv->level = level;
  rv->damp = (damp >= 0.0f) ? clampf(damp, 0.0f, 0.95f) : preset_damp;
  rv->room = (room >= 0.0f) ? clampf(room, 0.0f, 0.98f) : preset_room;
  return 0;
}

int reverb_bus_set(int type, float level, float damp, float room) {
  return reverb_bus_set_ctx(&skred_global_engine, type, level, damp, room);
}

void reverb_bus_get_ctx(const skred_engine_t *eng, int *type, float *level, float *damp, float *room) {
  if (!eng) eng = &skred_global_engine;
  const sk_reverb_state_t *rv = &eng->reverb;
  if (type) *type = rv->type;
  if (level) *level = rv->level;
  if (damp) *damp = rv->damp;
  if (room) *room = rv->room;
}

void reverb_bus_get(int *type, float *level, float *damp, float *room) {
  reverb_bus_get_ctx(&skred_global_engine, type, level, damp, room);
}

static inline float reverb_comb_step(float *buf, int len, int *idx, float *lp,
                                     float input, float feedback, float damp) {
  int i = *idx;
  float output = buf[i];
  *lp = output * (1.0f - damp) + (*lp) * damp;
  buf[i] = input + (*lp) * feedback;
  i++;
  if (i >= len) i = 0;
  *idx = i;
  return output;
}

static inline float reverb_ap_step(float *buf, int len, int *idx, float input) {
  int i = *idx;
  float bufout = buf[i];
  float output = -input + bufout;
  buf[i] = input + bufout * 0.5f;
  i++;
  if (i >= len) i = 0;
  *idx = i;
  return output;
}

void reverb_bus_process_ctx(skred_engine_t *eng, float in_l, float in_r, float *out_l, float *out_r) {
  if (!eng) eng = &skred_global_engine;
  sk_reverb_state_t *rv = &eng->reverb;
  if (in_l != 0.0f || in_r != 0.0f) {
    rv->active = 1;
    if (eng == &skred_global_engine) reverb_bus_active = 1;
    rv->silent_frames = 0;
  }
  if (!rv->active || rv->level <= 0.0f) {
    *out_l = 0.0f;
    *out_r = 0.0f;
    return;
  }

  int eng_sr = SK_ENG_SR(eng);
  int sr = eng_sr > 0 ? eng_sr : 44100;
  reverb_update_lengths(rv, sr);

  float mono_in = (in_l + in_r) * 0.015f;
  float sum_l = 0.0f;
  float sum_r = 0.0f;
  for (int i = 0; i < REVERB_NUM_COMBS; i++) {
    sum_l += reverb_comb_step(rv->comb_l[i], rv->comb_len_l[i],
                              &rv->comb_idx_l[i], &rv->comb_lp_l[i],
                              mono_in, rv->room, rv->damp);
    sum_r += reverb_comb_step(rv->comb_r[i], rv->comb_len_r[i],
                              &rv->comb_idx_r[i], &rv->comb_lp_r[i],
                              mono_in, rv->room, rv->damp);
  }
  for (int i = 0; i < REVERB_NUM_ALLPASSES; i++) {
    sum_l = reverb_ap_step(rv->ap_l[i], rv->ap_len_l[i], &rv->ap_idx_l[i], sum_l);
    sum_r = reverb_ap_step(rv->ap_r[i], rv->ap_len_r[i], &rv->ap_idx_r[i], sum_r);
  }

  float wet_l = sum_l * rv->level;
  float wet_r = sum_r * rv->level;
  *out_l = wet_l;
  *out_r = wet_r;

  if (fabsf(wet_l) < 1e-6f && fabsf(wet_r) < 1e-6f && in_l == 0.0f && in_r == 0.0f) {
    rv->silent_frames++;
    if (rv->silent_frames > sr * 2) {
      rv->active = 0;
      if (eng == &skred_global_engine) reverb_bus_active = 0;
    }
  } else {
    rv->silent_frames = 0;
  }
}

void reverb_bus_process(float in_l, float in_r, float *out_l, float *out_r) {
  reverb_bus_process_ctx(&skred_global_engine, in_l, in_r, out_l, out_r);
}

