#ifndef SKRED_SYNTH_INTERNAL_H
#define SKRED_SYNTH_INTERNAL_H

#include "synth.h"
#include "synth-state.h"
#include "sk_dsp.h"
#include "util.h"
#include <math.h>
#include <limits.h>

#define FM_TWO_PI (2.0f * (float)M_PI)

void audio_rng_init(uint64_t *rng, uint64_t seed);
uint64_t audio_rng_next(uint64_t *rng);
float audio_rng_float(uint64_t *rng);
float audio_rng_raw_float(uint64_t raw);

float osc_next_at(skred_engine_t *engine, int voice, float phase_inc, float phase_offset, uint64_t current_sample);
void osc_hard_sync_fire(int master, double d);
void osc_hard_sync_fire_ctx(skred_engine_t *engine, int master, double d);
float quantize_bits_curve(float v, int bits, int curve, uint64_t *rng);
float mmf_process(skred_engine_t *engine, int n, float input);
int delay_voice_can_send(skred_engine_t *engine, int voice);
void delay_process(skred_engine_t *engine, delay_bus_t *bus, float in_left, float in_right, float *left, float *right);

int voice_invalid(int voice);
int wave_invalid(int wave);
void delay_cache_params(skred_engine_t *engine, delay_bus_t *bus);

float clampf(float value, float min_value, float max_value);
int osc_loop_crossings(double distance, double loop_length);
int clampi(int value, int min_value, int max_value);

#define VOLUME_DEFAULT (-6.0f)
#define DB_TO_LINEAR(v) sk_db_to_linear(v)
#define SYNTH_INVALID_VOICE SK_ERR_INVALID_VOICE
#define SMOOTH_DEFAULT (0.02f)
#define FILTER_UC (16)
int mod_voice_invalid(int voice);
int mod_voice_invalid_ctx(const skred_engine_t *eng, int voice);

#endif /* SKRED_SYNTH_INTERNAL_H */
