/*
 * context_api_tests.c - Verifies *_ctx NULL-fallback, non-global isolation,
 * voice copy/clone/loop-point/envelope lane isolation, and voice bounds.
 */
#include "skred_dsp.h"
#include "synth.h"
#include "synth-state.h"
#include "automation-runtime.h"
#include "polyphony.h"

#include <math.h>
#include <stdio.h>

static int failures = 0;

static void check(int cond, const char *msg) {
  if (!cond) {
    fprintf(stderr, "FAIL: %s\n", msg);
    failures++;
  }
}

int main(void) {
  skred_dsp_config_t cfg = { .sample_rate = 48000.0, .max_voices = 16, .max_waves = 128 };
  skred_dsp_t *dsp_a = skred_dsp_create(&cfg);
  skred_dsp_t *dsp_b = skred_dsp_create(&cfg);
  check(dsp_a != NULL && dsp_b != NULL, "create dsp_a and dsp_b");
  skred_engine_t *ea = skred_dsp_engine(dsp_a);
  skred_engine_t *eb = skred_dsp_engine(dsp_b);

  /* 1. NULL eng falls back to synth_active_get() without crashing */
  synth_active_bind(ea);
  check(amp_set_ctx(NULL, 0, -12.0f) == 0, "amp_set_ctx(NULL) succeeds");
  float expected_amp = powf(10.0f, -12.0f / 20.0f);
  check(fabsf(SK_ENG_SV_C(ea).amp[0] - expected_amp) < 1e-4f, "amp_set_ctx(NULL) updates active engine A");
  check(fabsf(SK_ENG_SV_C(eb).amp[0] - expected_amp) > 1e-2f, "amp_set_ctx(NULL) does not touch engine B");

  /* 2. Boundary checks on voice indices */
  check(amp_set_ctx(ea, -1, 0.5f) != 0, "reject negative voice");
  check(amp_set_ctx(ea, 16, 0.5f) != 0, "reject voice >= voice_max");
  check(skred_poly_group_set_ctx(ea, 0, 15, 2, 0) != 0, "reject poly group overflowing voice_max");
  check(skred_poly_group_set_ctx(ea, -1, 0, 1, 0) != 0, "reject negative poly group");

  /* 3. Loop-point, envelope lane, and poly clone isolation on engine B vs engine A */
  wave_set_ctx(ea, 0, WAVE_TABLE_SINE);
  wave_set_ctx(ea, 1, WAVE_TABLE_SINE);
  voice_loop_points_set_ctx(ea, 0, 10, 100);
  voice_loop_points_set_ctx(ea, 1, 20, 200);
  sk_auto_rt_t *prev = sk_auto_rt_bind(ea->auto_rt);
  sk3_env_adsr_set(0, 0, SYNTH_OP_AMP_ENV, 0.01f, 0.1f, 0.5f, 0.2f, 0);
  sk_auto_rt_bind(prev);

  /* Mutate and clone on engine B while synth_active_get() still points to ea */
  wave_set_ctx(eb, 0, WAVE_TABLE_SAW_UP);
  voice_loop_points_set_ctx(eb, 0, 5, 50);
  voice_loop_points_set_ctx(eb, 2, 77, 88);
  prev = sk_auto_rt_bind(eb->auto_rt);
  sk3_env_adsr_set(0, 0, SYNTH_OP_AMP_ENV, 0.03f, 0.2f, 0.7f, 0.4f, 0);
  sk_auto_rt_bind(prev);

  check(skred_poly_group_set_ctx(eb, 0, 0, 1, 0) == 0, "poly group set on B");
  check(skred_poly_pool_set_ctx(eb, 0, 0, 2, 2, 0) == 0, "poly pool set on B");
  check(skred_poly_note_ctx(eb, 0, 60, 60.0f, 0.8f, 0.0f) == 0, "poly note on B");

  /* Verify engine A's voice 0, voice 1, voice 2 loop points and ADSR were untouched */
  check(SK_ENG_SV_C(ea).loop_start[0] == 10 && SK_ENG_SV_C(ea).loop_end[0] == 100,
        "engine A voice 0 loop points untouched by engine B");
  check(SK_ENG_SV_C(ea).loop_start[1] == 20 && SK_ENG_SV_C(ea).loop_end[1] == 200,
        "engine A voice 1 loop points untouched by engine B");
  check(SK_ENG_SV_C(eb).loop_start[2] != 77,
        "engine B clone reset dest voice 2 loop points via _ctx");

  float a = 0, d = 0, s = 0, r = 0;
  prev = sk_auto_rt_bind(ea->auto_rt);
  check(sk3_env_adsr_get(0, 0, &a, &d, &s, &r) == 1 && fabsf(a - 0.01f) < 1e-5f,
        "engine A ADSR untouched by engine B");
  sk_auto_rt_bind(prev);

  prev = sk_auto_rt_bind(eb->auto_rt);
  check(sk3_env_adsr_get(2, 0, &a, &d, &s, &r) == 1 && fabsf(a - 0.03f) < 1e-5f,
        "engine B cloned ADSR to voice 2");
  sk_auto_rt_bind(prev);

  synth_active_bind(NULL);
  skred_dsp_destroy(dsp_a);
  skred_dsp_destroy(dsp_b);
  if (failures == 0) {
    printf("Context API & polyphony isolation PASS\n");
  }
  return failures ? 1 : 0;
}
