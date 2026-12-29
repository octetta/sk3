/*
 * dsp_concurrent_tests.c - Concurrent multi-instance DSP isolation & parity test.
 * Exercises live capture, envelopes, RNG/noise, and polyphony across two
 * independent skred_dsp_t instances running concurrently on separate threads,
 * comparing against independently rendered single-thread references.
 */
#include "skred_dsp.h"
#include "synth.h"
#include "synth-state.h"
#include "synth-types.h"
#include "automation-runtime.h"
#include "polyphony.h"

#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BLOCK_FRAMES 512
#define NUM_BLOCKS   24
#define TOTAL_FRAMES (BLOCK_FRAMES * NUM_BLOCKS)

static void configure_instance_a(skred_dsp_t *dsp) {
  skred_engine_t *eng = skred_dsp_engine(dsp);
  skred_dsp_begin_config(dsp);
  /* Voice 0: sine + ADSR envelope + noise mix (exercises synth_random & env_block_buf) + delay bus 1 */
  wave_set_ctx(eng, 0, WAVE_TABLE_SINE);
  freq_set_ctx(eng, 0, 220.0f);
  amp_set_ctx(eng, 0, 0.4f);
  pan_set_ctx(eng, 0, -0.35f);
  SK_ENG_SV(eng).noise_mix[0] = 0.15f;
  envelope_set_ctx(eng, 0, 0.005f, 0.08f, 0.5f, 0.05f);
  envelope_velocity_ctx(eng, 0, 0.9f);
  synth_record_track_set_ctx(eng, 0, 1);
  delay_params_set(eng, 1, 2, 4, 10, 2, 4, 12);
  delay_send_set(eng, 0, 0.75f);
  skred_dsp_end_config(dsp);
}

static void configure_instance_b(skred_dsp_t *dsp, float *cap_in) {
  skred_engine_t *eng = skred_dsp_engine(dsp);
  skred_dsp_begin_config(dsp);
  /* Voice 0: saw + different ADSR envelope + polyphonic clone */
  wave_set_ctx(eng, 0, WAVE_TABLE_SAW_UP);
  freq_set_ctx(eng, 0, 330.0f);
  amp_set_ctx(eng, 0, 0.3f);
  pan_set_ctx(eng, 0, 0.4f);
  envelope_set_ctx(eng, 0, 0.020f, 0.12f, 0.3f, 0.08f);
  skred_poly_group_set_ctx(eng, 0, 0, 1, 0);
  skred_poly_pool_set_ctx(eng, 0, 0, 2, 2, 0);
  skred_poly_note_ctx(eng, 0, 60, 64.0f, 0.8f, 0.0f);

  /* Voice 1: live capture input (exercises fc->capture / fc->capture_channels) + pingpong delay bus 1 */
  wave_set_ctx(eng, 1, WAVE_TABLE_CAP_1);
  amp_set_ctx(eng, 1, 0.5f);
  pan_set_ctx(eng, 1, 0.0f);
  envelope_set_ctx(eng, 1, 0.0f, 0.0f, 1.0f, 0.0f);
  synth_record_track_set_ctx(eng, 1, 1);
  delay_params_set(eng, 1, 4, 12, 12, 5, 8, 14);
  delay_pingpong_set(eng, 1, 1);
  delay_send_set(eng, 1, 0.6f);
  skred_dsp_end_config(dsp);

  for (int i = 0; i < TOTAL_FRAMES; i++) {
    float s = 0.25f * sinf(2.0f * 3.14159265f * 110.0f * ((float)i / 48000.0f));
    cap_in[i * 2 + 0] = s;
    cap_in[i * 2 + 1] = -s;
  }
}

typedef struct {
  skred_dsp_t *dsp;
  const float *in;
  float *out;
} worker_args_t;

static void *render_worker(void *arg) {
  worker_args_t *w = (worker_args_t *)arg;
  for (int b = 0; b < NUM_BLOCKS; b++) {
    const float *in_blk = w->in ? (w->in + (size_t)b * BLOCK_FRAMES * 2) : NULL;
    float *out_blk = w->out + (size_t)b * BLOCK_FRAMES * 2;
    skred_dsp_render(w->dsp, out_blk, in_blk, BLOCK_FRAMES, 2, w->in ? 2 : 0);
  }
  return NULL;
}

int main(void) {
  skred_dsp_config_t cfg = { .sample_rate = 48000.0, .max_voices = 16, .max_waves = 128 };
  float *cap_in = (float *)calloc(TOTAL_FRAMES * 2, sizeof(float));
  float *ref_a  = (float *)calloc(TOTAL_FRAMES * 2, sizeof(float));
  float *ref_b  = (float *)calloc(TOTAL_FRAMES * 2, sizeof(float));
  float *con_a  = (float *)calloc(TOTAL_FRAMES * 2, sizeof(float));
  float *con_b  = (float *)calloc(TOTAL_FRAMES * 2, sizeof(float));
  if (!cap_in || !ref_a || !ref_b || !con_a || !con_b) return 1;

  /* 1. Render independent single-thread references */
  skred_dsp_t *dsp_ref_a = skred_dsp_create(&cfg);
  configure_instance_a(dsp_ref_a);
  worker_args_t wa_ref = { dsp_ref_a, NULL, ref_a };
  render_worker(&wa_ref);
  skred_dsp_destroy(dsp_ref_a);

  skred_dsp_t *dsp_ref_b = skred_dsp_create(&cfg);
  configure_instance_b(dsp_ref_b, cap_in);
  worker_args_t wb_ref = { dsp_ref_b, cap_in, ref_b };
  render_worker(&wb_ref);
  skred_dsp_destroy(dsp_ref_b);

  /* 2. Render two fresh instances concurrently on separate threads */
  skred_dsp_t *dsp_a = skred_dsp_create(&cfg);
  skred_dsp_t *dsp_b = skred_dsp_create(&cfg);
  configure_instance_a(dsp_a);
  configure_instance_b(dsp_b, cap_in);

  worker_args_t wa = { dsp_a, NULL, con_a };
  worker_args_t wb = { dsp_b, cap_in, con_b };
  pthread_t ta, tb;
  if (pthread_create(&ta, NULL, render_worker, &wa) != 0 ||
      pthread_create(&tb, NULL, render_worker, &wb) != 0) {
    fprintf(stderr, "FAIL: pthread_create failed\n");
    return 1;
  }
  pthread_join(ta, NULL);
  pthread_join(tb, NULL);

  float max_diff_a = 0.0f, max_diff_b = 0.0f;
  double rms_a = 0.0, rms_b = 0.0;
  for (int i = 0; i < TOTAL_FRAMES * 2; i++) {
    float da = fabsf(con_a[i] - ref_a[i]);
    float db = fabsf(con_b[i] - ref_b[i]);
    if (da > max_diff_a) max_diff_a = da;
    if (db > max_diff_b) max_diff_b = db;
    rms_a += (double)con_a[i] * (double)con_a[i];
    rms_b += (double)con_b[i] * (double)con_b[i];
  }
  rms_a = sqrt(rms_a / (double)(TOTAL_FRAMES * 2));
  rms_b = sqrt(rms_b / (double)(TOTAL_FRAMES * 2));

  skred_dsp_destroy(dsp_a);
  skred_dsp_destroy(dsp_b);
  free(cap_in);
  free(ref_a);
  free(ref_b);
  free(con_a);
  free(con_b);

  printf("Concurrent DSP isolation: rms_a=%.4f (max_diff=%.6g) rms_b=%.4f (max_diff=%.6g)\n",
         rms_a, max_diff_a, rms_b, max_diff_b);
  if (rms_a <= 0.01 || rms_b <= 0.01 || max_diff_a > 1e-5f || max_diff_b > 1e-5f) {
    fprintf(stderr, "FAIL: concurrent DSP contamination detected!\n");
    return 1;
  }
  return 0;
}
