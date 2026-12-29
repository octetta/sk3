#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ands.h"
#include "api.h"
#include "automation-def.h"
#include "automation-runtime.h"
#include "container.h"
#include "control-events.h"
#include "midi.h"
#include "seq.h"
#include "skode.h"
#include "skode-dict.h"
#include "skode-internal.h"
#include "synth.h"
#include "synth-internal.h"
#include "synth-state.h"

static int failures = 0;

static void fail(const char *test, const char *msg) {
  fprintf(stderr, "FAIL %s: %s\n", test, msg);
  failures++;
}

static void expect_int(const char *test, int got, int want, const char *label) {
  if (got != want) {
    char msg[160];
    snprintf(msg, sizeof(msg), "%s expected %d, got %d", label, want, got);
    fail(test, msg);
  }
}

static void expect_float(const char *test, float got, float want, float eps, const char *label) {
  if (fabsf(got - want) > eps) {
    char msg[160];
    snprintf(msg, sizeof(msg), "%s expected %.8g, got %.8g", label, want, got);
    fail(test, msg);
  }
}

static skode_t new_ctx(void) {
  skode_t ctx = SKODE_EMPTY();
  skode_init(&ctx);
  return ctx;
}

static void exec_event_cb(const event_t *ev) {
  (void)skode_execute_event(ev, NULL);
}

static void consume(const char *test, skode_t *ctx, const char *line) {
  char buf[STEP_MAX];
  snprintf(buf, sizeof(buf), "%s", line);
  int r = skode_consume(buf, ctx);
  if (r != 0) {
    char msg[160];
    snprintf(msg, sizeof(msg), "skode_consume returned %d for [%s]", r, line);
    fail(test, msg);
  }
}

static void test_container_lifecycle_and_vocab(void) {
  const char *test = "container lifecycle and vocab isolation";
  skode_t ctx = new_ctx();
  sk_containers_init();

  consume(test, &ctx, "[drums] ctr! 0 4 4");
  consume(test, &ctx, "[bass] ctr! 1 4 4");
  const sk_container_t *c0 = sk_container_get(0);
  const sk_container_t *c1 = sk_container_get(1);
  expect_int(test, c0 != NULL ? 1 : 0, 1, "container 0 allocated");
  expect_int(test, c1 != NULL ? 1 : 0, 1, "container 1 allocated");
  expect_int(test, c0->v_map[0] != c1->v_map[0] ? 1 : 0, 1, "containers claim distinct physical voices");
  expect_int(test, c0->p_map[0] != c1->p_map[0] ? 1 : 0, 1, "containers claim distinct physical patterns");

  consume(test, &ctx, "ctr 0");
  expect_int(test, ctx.container_id, 0, "ctx selected container 0");
  consume(test, &ctx, "[zht]: n60 ;");
  expect_int(test, skode_dict_find_by_name(c0->vocab, "zht") != NULL ? 1 : 0, 1, "macro exists in ctr 0 vocab");
  expect_int(test, skode_vocab_find(c1->vocab, SKODE_DICT_ATOM("zht")) != NULL ? 1 : 0, 0, "macro isolated from ctr 1 vocab");

  consume(test, &ctx, "ctr_gain 0 -6; ctr_mute 0 1; ctr_stop 0");
  expect_float(test, c0->gain_db, -6.0f, 0.01f, "ctr_gain updated gain_db");
  expect_int(test, c0->muted, 1, "ctr_mute updated muted");

  expect_int(test, sk_container_alloc(2, 999, 4, "too_big"), -1, "oversized container rejected");
  expect_int(test, sk_container_get(2) == NULL ? 1 : 0, 1, "failed alloc leaves container 2 free");

  uint32_t old_gen = c0->generation;
  consume(test, &ctx, "ctr_free 0");
  expect_int(test, ctx.container_id, -1, "freeing active container resets ctx to -1");
  expect_int(test, sk_container_valid(0, old_gen), 0, "old generation invalidated after ctr_free");
  expect_int(test, sk_container_owner_voice(0), -1, "voice ownership released on ctr_free");

  consume(test, &ctx, "ctr_free 1");
  sk_containers_free_all();
}

static void test_container_vertical_slice(void) {
  const char *test = "container vertical slice (voice/pattern isolation + gain/mute + snapshot)";
  skode_t ctx = new_ctx();
  sk_containers_init();
  seq_init();

  consume(test, &ctx, "[deckA] ctr! 0 4 4; [deckB] ctr! 1 4 4;");
  const sk_container_t *c0 = sk_container_get(0);
  const sk_container_t *c1 = sk_container_get(1);
  expect_int(test, (c0 && c1) ? 1 : 0, 1, "both containers active");
  int pv0_a = c0->v_map[0], pv1_a = c0->v_map[1], pp0_a = c0->p_map[0];
  int pv0_b = c1->v_map[0], pp0_b = c1->p_map[0];

  /* Load independent v0/y0 and cross-voice link in deckA */
  consume(test, &ctx, "ctr 0; v1 w0 f220; v0 w0 f440 a-6 F 1,100; y0 %1 yl 2 [v0 n60 l1] x0 [v0 l0] x1 z1;");
  /* Load independent v0/y0 in deckB */
  consume(test, &ctx, "ctr 1; v0 w2 f110 a-6; y0 %1 yl 2 [v0 n48 l1] x0 [v0 l0] x1 z1;");

  expect_int(test, SK_ENG_SV(&skred_global_engine).wave_table_index[pv0_a], 0, "deckA v0 keeps wave 0");
  expect_int(test, SK_ENG_SV(&skred_global_engine).wave_table_index[pv0_b], 2, "deckB v0 has independent wave 2");
  expect_int(test, SK_ENG_SV(&skred_global_engine).freq_mod_osc[pv0_a], pv1_a, "deckA F link translated to deckA physical v1");
  expect_int(test, skred_global_seq.state[pp0_a], SEQ_RUNNING, "deckA y0 running");
  expect_int(test, skred_global_seq.state[pp0_b], SEQ_RUNNING, "deckB y0 running");

  /* Lock-free snapshot */
  sk_container_handle_t h0 = { .id = 0, .generation = c0->generation };
  sk_container_info_t info;
  expect_int(test, skred_container_snapshot(h0, &info), 0, "snapshot succeeds for valid handle");
  expect_int(test, info.voice_limit, 4, "snapshot voice_limit=4");

  /* Gain & mute isolation */
  consume(test, &ctx, "ctr_mute 0 1; ctr_gain 1 -6;");
  expect_float(test, sk_container_voice_gain(pv0_a), 0.0f, 1e-6f, "muted deckA voice gain is 0");
  expect_float(test, sk_container_voice_gain(pv0_b), c1->gain_linear, 1e-5f, "deckB gain unaffected by deckA mute");

  /* Free deckA: deckB must continue running untouched; stale handle must fail */
  consume(test, &ctx, "ctr_free 0");
  expect_int(test, skred_global_seq.state[pp0_a], SEQ_STOPPED, "deckA y0 stopped on ctr_free");
  expect_int(test, skred_global_seq.state[pp0_b], SEQ_RUNNING, "deckB y0 still running after deckA free");
  expect_int(test, skred_container_snapshot(h0, &info), -1, "stale handle rejected after ctr_free");

  consume(test, &ctx, "ctr_free 1");
  sk_containers_free_all();
  pattern_reset(-1);
}

static void test_container_wavetable_isolation(void) {
  const char *test = "container user wavetable isolation";
  skode_t ctx = new_ctx();
  sk_containers_init();
  seq_init();

  consume(test, &ctx, "[kitA] ctr! 0 4 4; [kitB] ctr! 1 4 4;");
  const sk_container_t *c0 = sk_container_get(0);
  const sk_container_t *c1 = sk_container_get(1);

  consume(test, &ctx, "ctr 0; [drum:kick] 100 gen!; v0 w100;");
  consume(test, &ctx, "ctr 1; [drum:snare] 100 gen!; v0 w100; y0 %1 yl 2; [v0 w100 l1] x0; [v0 w0 l0] x1;");

  int pw_a = c0->w_map[100];
  int pw_b = c1->w_map[100];
  expect_int(test, pw_a >= 100 ? 1 : 0, 1, "kitA w100 mapped >= 100");
  expect_int(test, pw_b >= 100 ? 1 : 0, 1, "kitB w100 mapped >= 100");
  expect_int(test, pw_a != pw_b ? 1 : 0, 1, "kitA and kitB w100 use distinct physical slots");
  expect_int(test, SK_ENG_SV(&skred_global_engine).wave_table_index[c0->v_map[0]], pw_a, "kitA v0 plays pw_a");
  expect_int(test, SK_ENG_SV(&skred_global_engine).wave_table_index[c1->v_map[0]], pw_b, "kitB v0 plays pw_b");
  expect_int(test, sk_container_xlat_wave(0, 0), 0, "ROM w0 stays global in kitA");

  /* Compiled step in kitB y0 step 0 should select pw_b when executed */
  const event_program_t *prog = seq_step_program(c1->p_map[0], 0);
  int v_tmp = c1->v_map[0];
  expect_int(test, skode_execute_program_state(prog, &v_tmp, SAMPLE_COUNT_GET(), -1, c1->p_map[0], 0), 0,
             "compiled step with w100 executes cleanly");
  expect_int(test, SK_ENG_SV(&skred_global_engine).wave_table_index[c1->v_map[0]], pw_b,
             "compiled step selected kitB pw_b");

  consume(test, &ctx, "ctr_free 0");
  expect_int(test, sk_container_owner_wave(pw_a), -1, "kitA wave slot released on ctr_free");
  expect_int(test, SK_ENG_SW(&skred_global_engine).data[pw_a] == NULL ? 1 : 0, 1, "kitA wave buffer freed on ctr_free");
  expect_int(test, SK_ENG_SW(&skred_global_engine).data[pw_b] != NULL ? 1 : 0, 1, "kitB wave buffer intact after kitA free");

  consume(test, &ctx, "ctr_free 1");
  sk_containers_free_all();
  pattern_reset(-1);
}

static void test_container_stream_and_var_isolation(void) {
  const char *test = "container stream and variable isolation";
  skode_t ctx = new_ctx();
  sk_containers_init();
  seq_init();

  double saved_g0 = global_var[0];
  global_var[0] = 999.0;

  consume(test, &ctx, "[arpA] ctr! 0 4 4; [arpB] ctr! 1 4 4;");
  const sk_container_t *c0 = sk_container_get(0);
  const sk_container_t *c1 = sk_container_get(1);

  consume(test, &ctx, "ctr 0; =0,440; (60 64 67) /SS 0; y0 %1 yl 1; [v0 n&0 l1] x0;");
  consume(test, &ctx, "ctr 1; =0,110; (36 43) /SS 0; y0 %1 yl 1; [v0 n&0 l1] x0;");

  expect_float(test, (float)sk_container_var_bank(0)[0], 440.0f, 1e-4f, "ctr 0 $0 is 440");
  expect_float(test, (float)sk_container_var_bank(1)[0], 110.0f, 1e-4f, "ctr 1 $0 is 110");
  expect_float(test, (float)global_var[0], 999.0f, 1e-4f, "global $0 untouched");

  int v0 = c0->v_map[0];
  int v1 = c1->v_map[0];
  expect_int(test, skode_execute_program_state(seq_step_program(c0->p_map[0], 0), &v0,
             SAMPLE_COUNT_GET(), -1, c0->p_map[0], 0), 0, "ctr 0 step with &0 executes");
  expect_int(test, skode_execute_program_state(seq_step_program(c1->p_map[0], 0), &v1,
             SAMPLE_COUNT_GET(), -1, c1->p_map[0], 0), 0, "ctr 1 step with &0 executes");
  expect_float(test, SK_ENG_SV(&skred_global_engine).freq[c0->v_map[0]], 261.6256f, 0.5f, "ctr 0 &0 pulled MIDI 60 (~261.6 Hz)");
  expect_float(test, SK_ENG_SV(&skred_global_engine).freq[c1->v_map[0]], 65.4064f, 0.5f, "ctr 1 &0 pulled MIDI 36 (~65.4 Hz)");

  consume(test, &ctx, "ctr_free 0");
  expect_float(test, (float)sk_container_var_bank(1)[0], 110.0f, 1e-4f, "ctr 1 $0 intact after ctr 0 free");
  expect_float(test, (float)skode_stream_pull_ctr(1, 0), 43.0f, 1e-4f, "ctr 1 &0 next note is 43");

  consume(test, &ctx, "ctr_free 1");
  global_var[0] = saved_g0;
  sk_containers_free_all();
  pattern_reset(-1);
}

static void test_container_scenes_and_song(void) {
  extern void do_pattern(uint64_t now,
      void (*program_fn)(int pattern, int step, const event_program_t *program));
  const char *test = "container scenes and global Song conductor";
  skode_t ctx = new_ctx();
  sk_containers_init();
  seq_init();

  consume(test, &ctx, "M 120 16");
  consume(test, &ctx, "[drums] ctr! 0 4 4; [bass] ctr! 1 4 4;");
  const sk_container_t *c0 = sk_container_get(0);
  const sk_container_t *c1 = sk_container_get(1);

  consume(test, &ctx, "ctr 0; y0 %1 yl 4; [v0 n60 l1] x0; y1 %1 yl 4; [v0 n62 l1] x0; (0) scene_define 0; (1) scene_define 1;");
  consume(test, &ctx, "ctr 1; y0 %1 yl 4; [v0 n36 l1] x0; y1 %1 yl 4; [v0 n38 l1] x0; (0) scene_define 0; (1) scene_define 1;");

  consume(test, &ctx, "ctr 0; scene_now 0;");
  consume(test, &ctx, "ctr 1; scene_now 0;");
  expect_int(test, seq_scene_active_get_ctr(0), 0, "ctr 0 active scene is 0");
  expect_int(test, seq_scene_active_get_ctr(1), 0, "ctr 1 active scene is 0");
  expect_int(test, skred_global_seq.state[c0->p_map[0]], SEQ_RUNNING, "ctr 0 y0 running");
  expect_int(test, skred_global_seq.state[c1->p_map[0]], SEQ_RUNNING, "ctr 1 y0 running");

  /* Switch ctr 0 to scene 1: ctr 1 must remain untouched in scene 0 */
  consume(test, &ctx, "ctr 0; scene_now 1;");
  expect_int(test, seq_scene_active_get_ctr(0), 1, "ctr 0 switched to scene 1");
  expect_int(test, seq_scene_active_get_ctr(1), 0, "ctr 1 stayed in scene 0");
  expect_int(test, skred_global_seq.state[c0->p_map[0]], SEQ_STOPPED, "ctr 0 y0 stopped");
  expect_int(test, skred_global_seq.state[c0->p_map[1]], SEQ_RUNNING, "ctr 0 y1 running");
  expect_int(test, skred_global_seq.state[c1->p_map[0]], SEQ_RUNNING, "ctr 1 y0 still running");

  /* Global Song / Conductor coordinating both containers */
  consume(test, &ctx, "ctr -1;");
  consume(test, &ctx, "song_step 0 0 0; song_step 0 1 0; song_step 1 0 1; song_step 1 1 1;");
  consume(test, &ctx, "song_chain 0 1 1; song_now 0;");
  expect_int(test, seq_song_active_get(), 0, "song step 0 active");
  expect_int(test, seq_scene_active_get_ctr(0), 0, "song step 0 put ctr 0 in scene 0");
  expect_int(test, seq_scene_active_get_ctr(1), 0, "song step 0 put ctr 1 in scene 0");

  /* Advance 16 steps (1 bar at %1) so Song step 0 repeats=1 advances to Song step 1 */
  uint64_t base = SAMPLE_COUNT_GET();
  uint64_t sps = (uint64_t)(tempo_step_seconds_get() * (double)MAIN_SAMPLE_RATE + 0.5);
  for (int st = 0; st <= 16; st++) {
    do_pattern(base + (uint64_t)st * sps, NULL);
  }
  expect_int(test, seq_song_active_get(), 1, "song advanced to step 1 at downbeat");
  expect_int(test, seq_scene_active_get_ctr(0), 1, "song step 1 put ctr 0 in scene 1");
  expect_int(test, seq_scene_active_get_ctr(1), 1, "song step 1 put ctr 1 in scene 1");

  consume(test, &ctx, "song_stop; ctr_free 0; ctr_free 1;");
  sk_containers_free_all();
  pattern_reset(-1);
}

static void test_container_auto_and_macro_isolation(void) {
  const char *test = "container auto defs and macro isolation";
  skode_t ctx = new_ctx();
  sk_containers_init();
  pattern_reset(-1);
  auto_registry_clear();

  consume(test, &ctx, "[a] ctr! 0 4 4; [b] ctr! 1 4 4;");
  const sk_container_t *c0 = sk_container_get(0);
  const sk_container_t *c1 = sk_container_get(1);
  if (!c0 || !c1) fail(test, "containers 0 and 1 should be active");

  /* Both containers define virtual auto! ID 1 and virtual macros e>0, e>1 */
  consume(test, &ctx, "ctr 0;");
  consume(test, &ctx, "[set pitch 220] 1 auto!;");
  consume(test, &ctx, "[v0 f440] e>0;");
  consume(test, &ctx, "[v0 f330] e>1;");

  consume(test, &ctx, "ctr 1;");
  consume(test, &ctx, "[set pitch 660] 1 auto!;");
  consume(test, &ctx, "[v0 f880] e>0;");
  consume(test, &ctx, "[v0 f550] e>1;");

  int pa0 = sk_container_xlat_auto(0, 1, 0);
  int pa1 = sk_container_xlat_auto(1, 1, 0);
  if (pa0 < 0 || pa1 < 0 || pa0 == pa1) {
    fail(test, "container auto def 1 should map to distinct physical IDs");
  }

  /* Verify immediate aa uses each container's own auto definition */
  consume(test, &ctx, "ctr 0; v0; 0 1 aa;");
  consume(test, &ctx, "ctr 1; v0; 0 1 aa;");
  const auto_lane_t *l0 = auto_lane_get(c0->v_map[0], 0);
  const auto_lane_t *l1 = auto_lane_get(c1->v_map[0], 0);
  if (!l0 || !l0->instance || !l0->instance->def ||
      l0->instance->def->def_id != (uint16_t)pa0) {
    fail(test, "ctr 0 aa did not attach ctr 0 physical auto def");
  }
  if (!l1 || !l1->instance || !l1->instance->def ||
      l1->instance->def->def_id != (uint16_t)pa1) {
    fail(test, "ctr 1 aa did not attach ctr 1 physical auto def");
  }

  /* Verify macro e>0 isolation via e!0 */
  consume(test, &ctx, "ctr 0; e!0;");
  consume(test, &ctx, "ctr 1; e!0;");
  seq(SAMPLE_COUNT_GET(), exec_event_cb, NULL);
  expect_float(test, SK_ENG_SV(&skred_global_engine).freq[c0->v_map[0]], 440.0f, 0.1f, "ctr 0 e!0 set 440");
  expect_float(test, SK_ENG_SV(&skred_global_engine).freq[c1->v_map[0]], 880.0f, 0.1f, "ctr 1 e!0 set 880");

  /* Verify compiled pattern step with inline e!1 and aa uses container slots */
  consume(test, &ctx, "ctr 0; y0; [e!1] x0; [v1 aa 1 1] x1;");
  consume(test, &ctx, "ctr 1; y0; [e!1] x0; [v1 aa 1 1] x1;");
  int pv0 = c0->v_map[0];
  int pv1 = c1->v_map[0];
  expect_int(test, skode_execute_program_state(seq_step_program(c0->p_map[0], 0), &pv0,
             SAMPLE_COUNT_GET(), -1, c0->p_map[0], 0), 0, "ctr 0 step 0 executes");
  expect_int(test, skode_execute_program_state(seq_step_program(c1->p_map[0], 0), &pv1,
             SAMPLE_COUNT_GET(), -1, c1->p_map[0], 0), 0, "ctr 1 step 0 executes");
  expect_float(test, SK_ENG_SV(&skred_global_engine).freq[c0->v_map[0]], 330.0f, 0.1f, "ctr 0 compiled e!1 set 330");
  expect_float(test, SK_ENG_SV(&skred_global_engine).freq[c1->v_map[0]], 550.0f, 0.1f, "ctr 1 compiled e!1 set 550");

  expect_int(test, skode_execute_program_state(seq_step_program(c0->p_map[0], 1), &pv0,
             SAMPLE_COUNT_GET(), -1, c0->p_map[0], 1), 0, "ctr 0 step 1 executes");
  expect_int(test, skode_execute_program_state(seq_step_program(c1->p_map[0], 1), &pv1,
             SAMPLE_COUNT_GET(), -1, c1->p_map[0], 1), 0, "ctr 1 step 1 executes");
  const auto_lane_t *l0_1 = auto_lane_get(c0->v_map[1], 1);
  const auto_lane_t *l1_1 = auto_lane_get(c1->v_map[1], 1);
  if (!l0_1 || !l0_1->instance || !l0_1->instance->def ||
      l0_1->instance->def->def_id != (uint16_t)pa0) {
    fail(test, "ctr 0 compiled aa did not attach ctr 0 physical auto def");
  }
  if (!l1_1 || !l1_1->instance || !l1_1->instance->def ||
      l1_1->instance->def->def_id != (uint16_t)pa1) {
    fail(test, "ctr 1 compiled aa did not attach ctr 1 physical auto def");
  }

  /* Verify ctr_free 0 unregisters pa0 and frees e>0, leaving ctr 1 intact */
  consume(test, &ctx, "ctr -1; ctr_free 0;");
  if (auto_registry_find((uint16_t)pa0) != NULL) {
    fail(test, "ctr_free 0 should unregister ctr 0 auto def");
  }
  if (auto_registry_find((uint16_t)pa1) == NULL) {
    fail(test, "ctr_free 0 should not affect ctr 1 auto def");
  }
  char buf[64];
  if (sk_container_evt_copy(0, 0, buf, sizeof(buf)) == 0) {
    fail(test, "ctr_free 0 should free ctr 0 event macros");
  }
  if (sk_container_evt_copy(1, 0, buf, sizeof(buf)) != 0 || strcmp(buf, "v0 f880") != 0) {
    fail(test, "ctr 1 event macro e>0 should remain intact");
  }

  consume(test, &ctx, "ctr_free 1;");
  sk_containers_free_all();
  pattern_reset(-1);
}

static void test_container_polyphony_isolation(void) {
  const char *test = "container polyphony group and pool isolation";
  skode_t ctx = new_ctx();
  sk_containers_init();
  skred_poly_reset();
  pattern_reset(-1);

  consume(test, &ctx, "[a] ctr! 0 4 4; [b] ctr! 1 4 4;");
  const sk_container_t *c0 = sk_container_get(0);
  const sk_container_t *c1 = sk_container_get(1);
  if (!c0 || !c1) {
    fail(test, "containers 0 and 1 should be active");
    return;
  }

  /* Both containers define virtual group 0 and virtual pool 0 */
  consume(test, &ctx, "ctr 0; v0 w2 a-6; /pg 0 0 1; /pp 0 0 1 3;");
  consume(test, &ctx, "ctr 1; v0 w4 a-10; /pg 0 0 1; /pp 0 0 1 3;");

  int pg0 = sk_container_xlat_poly_group(0, 0, 0);
  int pg1 = sk_container_xlat_poly_group(1, 0, 0);
  int pp0 = sk_container_xlat_poly_pool(0, 0, 0);
  int pp1 = sk_container_xlat_poly_pool(1, 0, 0);
  if (pg0 < 0 || pg1 < 0 || pg0 == pg1) {
    fail(test, "container poly group 0 should map to distinct physical IDs");
  }
  if (pp0 < 0 || pp1 < 0 || pp0 == pp1) {
    fail(test, "container poly pool 0 should map to distinct physical IDs");
  }
  expect_int(test, skred_global_engine.poly_group[pg0].valid, 1, "ctr 0 pg0 valid");
  expect_int(test, skred_global_engine.poly_group[pg1].valid, 1, "ctr 1 pg0 valid");
  expect_int(test, skred_global_engine.poly_pool[pp0].valid, 1, "ctr 0 pp0 valid");
  expect_int(test, skred_global_engine.poly_pool[pp1].valid, 1, "ctr 1 pp0 valid");

  /* Out-of-bounds pool allocation (base=2, count=4 exceeds 4 voices) must be rejected */
  consume(test, &ctx, "ctr 0; /pp 1 0 2 4;");
  int pp0_bad = sk_container_xlat_poly_pool(0, 1, 0);
  if (pp0_bad >= 0 && skred_global_engine.poly_pool[pp0_bad].valid) {
    fail(test, "out-of-bounds /pp should not succeed");
  }

  /* Immediate pn isolation */
  consume(test, &ctx, "ctr 0; v0; pn 0 1 60 100;");
  consume(test, &ctx, "ctr 1; v0; pn 0 1 72 100;");
  expect_float(test, SK_ENG_SV(&skred_global_engine).freq[c0->v_map[1]], 261.6256f, 0.5f, "ctr 0 immediate pn note 60");
  expect_float(test, SK_ENG_SV(&skred_global_engine).freq[c1->v_map[1]], 523.2511f, 0.5f, "ctr 1 immediate pn note 72");

  /* Compiled pattern step pn isolation */
  consume(test, &ctx, "ctr 0; y0; [pn 0 2 64 100] x0;");
  consume(test, &ctx, "ctr 1; y0; [pn 0 2 76 100] x0;");
  int pv0 = c0->v_map[0];
  int pv1 = c1->v_map[0];
  expect_int(test, skode_execute_program_state(seq_step_program(c0->p_map[0], 0), &pv0,
             SAMPLE_COUNT_GET(), -1, c0->p_map[0], 0), 0, "ctr 0 compiled pn executes");
  expect_int(test, skode_execute_program_state(seq_step_program(c1->p_map[0], 0), &pv1,
             SAMPLE_COUNT_GET(), -1, c1->p_map[0], 0), 0, "ctr 1 compiled pn executes");
  expect_float(test, SK_ENG_SV(&skred_global_engine).freq[c0->v_map[2]], 329.6276f, 0.5f, "ctr 0 compiled pn note 64");
  expect_float(test, SK_ENG_SV(&skred_global_engine).freq[c1->v_map[2]], 659.2551f, 0.5f, "ctr 1 compiled pn note 76");

  /* Freeing ctr 0 cleans up pg0 & pp0 while leaving ctr 1 intact */
  consume(test, &ctx, "ctr -1; ctr_free 0;");
  expect_int(test, skred_global_engine.poly_group[pg0].valid, 0, "ctr_free 0 clears pg0");
  expect_int(test, skred_global_engine.poly_pool[pp0].valid, 0, "ctr_free 0 clears pp0");
  expect_int(test, skred_global_engine.poly_group[pg1].valid, 1, "ctr 1 pg0 stays valid");
  expect_int(test, skred_global_engine.poly_pool[pp1].valid, 1, "ctr 1 pp0 stays valid");

  consume(test, &ctx, "ctr_free 1;");
  sk_containers_free_all();
  skred_poly_reset();
  pattern_reset(-1);
}

static void test_container_control_and_midi_isolation(void) {
  const char *test = "container control responder and MIDI route/binding isolation";
  skode_t ctx = new_ctx();
  sk_containers_init();
  skred_control_response_set_enabled(0);
  skred_control_response_clear();
  skred_midi_route_clear();
  skred_midi_binding_clear();
  pattern_reset(-1);
  skred_control_response_poll();

  consume(test, &ctx, "[a] ctr! 0 4 4; [b] ctr! 1 4 4;");
  const sk_container_t *c0 = sk_container_get(0);
  const sk_container_t *c1 = sk_container_get(1);
  if (!c0 || !c1) {
    fail(test, "containers 0 and 1 should be active");
    return;
  }

  /* 1. Control-event responder isolation (/ceb + ce) */
  consume(test, &ctx, "ctr 0; v0 f220; [v0 f440] /ceb 4 1; y0; [v0 ce 1] x0;");
  consume(test, &ctx, "ctr 1; v0 f220; [v0 f880] /ceb 4 1; y0; [v0 ce 1] x0;");

  int pv0 = c0->v_map[0];
  expect_int(test, skode_execute_program_state(seq_step_program(c0->p_map[0], 0), &pv0,
             SAMPLE_COUNT_GET(), -1, c0->p_map[0], 0), 0, "ctr 0 ce 1 executes");
  skred_control_response_poll();
  expect_float(test, SK_ENG_SV(&skred_global_engine).freq[c0->v_map[0]], 440.0f, 0.5f, "ctr 0 /ceb fired for ctr 0 ce 1");
  expect_float(test, SK_ENG_SV(&skred_global_engine).freq[c1->v_map[0]], 220.0f, 0.5f, "ctr 1 /ceb did not fire for ctr 0 ce 1");

  int pv1 = c1->v_map[0];
  expect_int(test, skode_execute_program_state(seq_step_program(c1->p_map[0], 0), &pv1,
             SAMPLE_COUNT_GET(), -1, c1->p_map[0], 0), 0, "ctr 1 ce 1 executes");
  skred_control_response_poll();
  expect_float(test, SK_ENG_SV(&skred_global_engine).freq[c1->v_map[0]], 880.0f, 0.5f, "ctr 1 /ceb fired for ctr 1 ce 1");

  /* 2. MIDI route & binding isolation (/mv + /mb) */
  skred_midi_event_mask_set(0xFFFFFFFFu);
  consume(test, &ctx, "ctr 0; v2 f110; /mv 0 1; [v2 f330] /mb 9 0 60;");
  consume(test, &ctx, "ctr 1; v2 f110; /mv 1 1; [v2 f660] /mb 9 1 60;");
  skred_control_response_set_enabled(0);
  expect_int(test, skred_midi_route_count(), 2, "two MIDI routes installed");
  expect_int(test, skred_midi_binding_count(), 2, "two MIDI bindings installed");

  skred_midi_test_inject(SKRED_MIDI_NOTE_ON, 0, 60, 100);
  skred_control_response_poll();
  expect_float(test, SK_ENG_SV(&skred_global_engine).freq[c0->v_map[1]], 261.6256f, 0.5f, "ctr 0 /mv routed ch 0 note 60");
  expect_float(test, SK_ENG_SV(&skred_global_engine).freq[c0->v_map[2]], 330.0f, 0.5f, "ctr 0 /mb fired ch 0 note 60");
  expect_float(test, SK_ENG_SV(&skred_global_engine).freq[c1->v_map[2]], 110.0f, 0.5f, "ctr 1 /mb untouched by ch 0");

  skred_midi_test_inject(SKRED_MIDI_NOTE_ON, 1, 60, 100);
  skred_control_response_poll();
  expect_float(test, SK_ENG_SV(&skred_global_engine).freq[c1->v_map[1]], 261.6256f, 0.5f, "ctr 1 /mv routed ch 1 note 60");
  expect_float(test, SK_ENG_SV(&skred_global_engine).freq[c1->v_map[2]], 660.0f, 0.5f, "ctr 1 /mb fired ch 1 note 60");

  /* 3. ctr_free 0 cleans up ctr 0 responders, routes, and bindings while keeping ctr 1 */
  int phys_c0_v2 = c0->v_map[2];
  consume(test, &ctx, "ctr -1; ctr_free 0;");
  expect_int(test, skred_midi_route_count(), 1, "ctr_free 0 removed ctr 0 MIDI route");
  expect_int(test, skred_midi_binding_count(), 1, "ctr_free 0 removed ctr 0 MIDI binding");

  SK_ENG_SV(&skred_global_engine).freq[phys_c0_v2] = 110.0f;
  skred_midi_test_inject(SKRED_MIDI_NOTE_ON, 0, 60, 100);
  skred_control_response_poll();
  expect_float(test, SK_ENG_SV(&skred_global_engine).freq[phys_c0_v2], 110.0f, 0.5f, "freed ctr 0 /mb no longer fires");

  SK_ENG_SV(&skred_global_engine).freq[c1->v_map[2]] = 110.0f;
  skred_midi_test_inject(SKRED_MIDI_NOTE_ON, 1, 60, 100);
  skred_control_response_poll();
  expect_float(test, SK_ENG_SV(&skred_global_engine).freq[c1->v_map[2]], 660.0f, 0.5f, "ctr 1 /mb still fires after ctr 0 free");

  skred_midi_event_mask_set(0);
  consume(test, &ctx, "ctr_free 1;");
  sk_containers_free_all();
  skred_control_response_set_enabled(0);
  skred_control_response_clear();
  skred_midi_route_clear();
  skred_midi_binding_clear();
  pattern_reset(-1);
}

static void test_container_track_and_delay_isolation(void) {
  const char *test = "container track binding and delay bus claim isolation";
  skode_t ctx = new_ctx();
  sk_containers_init();
  pattern_reset(-1);

  consume(test, &ctx, "[a] ctr! 0 4 4; [b] ctr! 1 4 4;");
  const sk_container_t *c0 = sk_container_get(0);
  const sk_container_t *c1 = sk_container_get(1);
  if (!c0 || !c1) {
    fail(test, "containers 0 and 1 should be active");
    return;
  }

  /* 1. ctr_track binds all voices of a container to a record track */
  consume(test, &ctx, "ctr_track 0 2; ctr_track 1 3;");
  expect_int(test, c0->track_id, 2, "ctr 0 track_id is 2");
  expect_int(test, c1->track_id, 3, "ctr 1 track_id is 3");
  expect_int(test, SK_ENG_SV(&skred_global_engine).record[c0->v_map[0]], 2, "ctr 0 v0 record track is 2");
  expect_int(test, SK_ENG_SV(&skred_global_engine).record[c0->v_map[3]], 2, "ctr 0 v3 record track is 2");
  expect_int(test, SK_ENG_SV(&skred_global_engine).record[c1->v_map[0]], 3, "ctr 1 v0 record track is 3");

  consume(test, &ctx, "ctr_track 0 -1;");
  expect_int(test, c0->track_id, -1, "ctr 0 track_id unbound");
  expect_int(test, SK_ENG_SV(&skred_global_engine).record[c0->v_map[0]], 0, "ctr 0 v0 record track cleared");
  expect_int(test, SK_ENG_SV(&skred_global_engine).record[c1->v_map[0]], 3, "ctr 1 v0 record track unaffected");

  /* 2. ctr_delay exclusive bus claim & blocking non-owner sends */
  consume(test, &ctx, "ctr_delay 0 0;");
  expect_int(test, sk_container_owner_delay(0), 0, "ctr 0 owns delay bus 0");
  expect_int(test, sk_container_claim_delay(1, 0), -1, "ctr 1 cannot steal delay bus 0");
  expect_int(test, sk_container_owner_delay(0), 0, "delay bus 0 owner remains 0");
  consume(test, &ctx, "ctr_delay 1 1;");
  expect_int(test, sk_container_owner_delay(1), 1, "ctr 1 owns delay bus 1");

  /* ctr 1 tries to send into bus 0 (track 1) while bus 0 is claimed by ctr 0 */
  delay_clear(&skred_global_engine);
  consume(test, &ctx, "ctr 1; ctr_track 1 1; v0 w1 a0 l1 ds 1;");
  float out[AUDIO_CHANNELS * 32];
  synth(&skred_global_engine, out, NULL, 32, AUDIO_CHANNELS, NULL);
  expect_int(test, skred_global_engine.delay_bus[0].active, 0,
             "ctr 1 send blocked from ctr 0 private delay bus 0");

  /* ctr_free 0 releases bus 0 so ctr 1 can claim it */
  consume(test, &ctx, "ctr -1; ctr_free 0;");
  expect_int(test, sk_container_owner_delay(0), -1, "ctr_free 0 released delay bus 0");
  consume(test, &ctx, "ctr_delay 1 0;");
  expect_int(test, sk_container_owner_delay(0), 1, "ctr 1 can claim delay bus 0 after ctr 0 free");

  consume(test, &ctx, "ctr_free 1;");
  delay_clear(&skred_global_engine);
  sk_containers_free_all();
  pattern_reset(-1);
}

static void test_container_rate_scale_and_transactional_load(void) {
  extern void do_pattern(uint64_t now,
      void (*program_fn)(int pattern, int step, const event_program_t *program));
  const char *test = "container rate_scale and transactional load/rollback";
  skode_t ctx = new_ctx();
  sk_containers_init();
  pattern_reset(-1);

  /* 1. Per-container rate_scale (2.0x vs 0.5x) */
  consume(test, &ctx, "[fast] ctr! 0 4 4; [slow] ctr! 1 4 4;");
  const sk_container_t *c0 = sk_container_get(0);
  const sk_container_t *c1 = sk_container_get(1);
  consume(test, &ctx, "ctr 0; ctr_rate 0 2; y0 %1 yl 8; [v0 f220] x0; [v0 f330] x1; z1;");
  consume(test, &ctx, "ctr 1; ctr_rate 1 0.5; y0 %1 yl 8; [v0 f220] x0; [v0 f330] x1; z1;");
  expect_float(test, sk_container_rate_scale(0), 2.0f, 1e-4f, "ctr 0 rate_scale is 2.0");
  expect_float(test, sk_container_rate_scale(1), 0.5f, 1e-4f, "ctr 1 rate_scale is 0.5");

  uint64_t base = SAMPLE_COUNT_GET();
  uint64_t sps = (uint64_t)(tempo_step_seconds_get() * (double)MAIN_SAMPLE_RATE + 0.5);
  /* Advance 2 normal steps: fast (2x) has run 4+ steps, slow (0.5x) has run 1 step */
  for (int st = 0; st <= 2; st++) {
    do_pattern(base + (uint64_t)st * sps, NULL);
  }
  if (skred_global_seq.pointer[c0->p_map[0]] <= skred_global_seq.pointer[c1->p_map[0]]) {
    fail(test, "ctr 0 (rate_scale 2.0) should advance faster than ctr 1 (rate_scale 0.5)");
  }

  consume(test, &ctx, "ctr -1; ctr_free 0; ctr_free 1;");

  /* 2. Transactional load with #!ctr manifest */
  const char *good_sk =
      "#!ctr voices=3 patterns=2 name=modA\n"
      "v0 w2 a-6\n"
      "=0,440\n"
      "y0 %1 yl 2\n"
      "[v0 f$0 l1] x0\n";
  expect_int(test, sk_container_load_buffer(&ctx, 0, 0, 0, NULL, good_sk, strlen(good_sk),
             "good.sk", 0), 0, "transactional load succeeds with manifest");
  c0 = sk_container_get(0);
  if (!c0) fail(test, "ctr 0 should be active after good load");
  else {
    expect_int(test, (int)c0->voice_limit, 3, "manifest set voices=3");
    expect_int(test, (int)c0->pattern_limit, 2, "manifest set patterns=2");
    if (strcmp(c0->name, "modA") != 0) fail(test, "manifest set name=modA");
    expect_float(test, (float)sk_container_var_bank(0)[0], 440.0f, 1e-4f, "loaded var $0=440");
  }
  expect_int(test, ctx.container_id, -1, "caller container_id restored after load");

  /* 3. Transactional rollback on parse/load error leaves zero leaked resources */
  const char *bad_sk =
      "#!ctr voices=2 patterns=2 name=badMod\n"
      "v0 w2 a-6\n"
      "nonexistent_bad_word_xyz\n";
  int rc_bad = sk_container_load_buffer(&ctx, 1, 0, 0, NULL, bad_sk, strlen(bad_sk),
                                        "bad.sk", 0);
  if (rc_bad == 0) fail(test, "bad.sk should fail transactional load");
  if (sk_container_get(1) != NULL) fail(test, "failed load must roll back container 1");
  expect_int(test, ctx.container_id, -1, "caller container_id restored after rollback");

  /* 4. Manual ctr_begin_load / ctr_rollback / ctr_commit */
  consume(test, &ctx, "[tx] ctr_begin_load 1 2 2;");
  expect_int(test, ctx.container_id, 1, "ctr_begin_load switched ctx to 1");
  consume(test, &ctx, "ctr_rollback;");
  expect_int(test, ctx.container_id, -1, "ctr_rollback restored ctx to -1");
  if (sk_container_get(1) != NULL) fail(test, "ctr_rollback must free container 1");

  consume(test, &ctx, "ctr_free 0;");
  sk_containers_free_all();
  pattern_reset(-1);
}

static void test_embedding_api_inspect_cue_edit(void) {
  const char *test = "Phase E embedding API inspect, cue, and edit-apply";
  skode_t ctx = new_ctx();
  sk_containers_init();
  pattern_reset(-1);

  expect_int(test, skred_container_create(0, 4, 4, "deckA"), 0, "create ctr 0");
  expect_int(test, skred_container_create(1, 4, 4, "deckB"), 0, "create ctr 1");
  expect_int(test, skred_container_count(), 2, "container count is 2");
  int ids[4] = {-1, -1, -1, -1};
  expect_int(test, skred_container_list(ids, 4), 2, "container list returns 2");
  expect_int(test, ids[0], 0, "first ctr id is 0");
  expect_int(test, ids[1], 1, "second ctr id is 1");

  /* Context-free mix, rate, track, and scene/pattern cue */
  expect_int(test, skred_container_set_gain(0, -6.0f), 0, "set gain -6dB");
  expect_int(test, skred_container_set_mute(0, 1), 0, "set mute 1");
  expect_int(test, skred_container_set_rate(0, 1.5f), 0, "set rate 1.5");
  expect_int(test, skred_container_set_track(0, 2), 0, "set track 2");

  consume(test, &ctx, "ctr 0; (0) scene_define 0; (1) scene_define 1; ctr -1;");
  expect_int(test, skred_container_cue_scene(0, 1, 1), 0, "cue scene 1 immediately");
  expect_int(test, skred_container_cue_pattern(0, 0, 1), 0, "start pattern 0");

  sk_container_info_t cinfo;
  expect_int(test, skred_container_snapshot_by_id(0, &cinfo), 0, "snapshot by id");
  expect_float(test, cinfo.gain_db, -6.0f, 1e-4f, "snapshot gain_db");
  expect_int(test, cinfo.muted, 1, "snapshot muted");
  expect_float(test, cinfo.rate_scale, 1.5f, 1e-4f, "snapshot rate_scale");
  expect_int(test, cinfo.track_id, 2, "snapshot track_id");
  expect_int(test, cinfo.active_scene, 1, "snapshot active_scene");

  /* Transactional edit-apply: valid step succeeds, invalid step rejects without clobbering */
  if (skred_pattern_edit_begin(0, 0) < 0) fail(test, "edit begin should succeed");
  expect_int(test, skred_pattern_edit_step(0, 0, 0, "v0 n60 l1"), 0, "edit step 0 valid");
  if (skred_pattern_edit_step(0, 0, 0, "v0 /ceb 4 1") == 0) {
    fail(test, "invalid immediate word in edit_step must fail");
  }
  char step_buf[128] = {0};
  expect_int(test, skred_container_pattern_step(0, 0, 0, step_buf, sizeof(step_buf)), 0,
             "read back pattern step 0");
  if (strcmp(step_buf, "v0 n60 l1") != 0) fail(test, "failed edit_step must not clobber step 0");
  expect_int(test, skred_pattern_edit_commit(0, 0), 0, "edit commit");

  sk_pattern_info_t pinfo;
  expect_int(test, skred_container_pattern_snapshot(0, 0, &pinfo), 0, "pattern snapshot");
  expect_int(test, pinfo.state, SEQ_RUNNING, "pattern 0 running");
  expect_int(test, pinfo.step_count, 1, "pattern 0 step count is 1");

  expect_int(test, skred_container_unload(0), 0, "unload ctr 0");
  expect_int(test, skred_container_unload(1), 0, "unload ctr 1");
  expect_int(test, skred_container_count(), 0, "container count is 0 after unload");
  pattern_reset(-1);
}

static void test_runtime_user_alias(void) {
  const char *test = "runtime user alias (two-string and single-string forms)";
  skode_t ctx = new_ctx();
  sk_containers_init();
  pattern_reset(-1);

  consume(test, &ctx, "[a] ctr! 0 4 4; [b] ctr! 1 4 4;");
  const sk_container_t *c0 = sk_container_get(0);
  const sk_container_t *c1 = sk_container_get(1);

  /* Two-string form: [target] [new_name] alias */
  consume(test, &ctx, "ctr 0; [n] [pitch] alias; v0 pitch 60;");
  expect_float(test, SK_ENG_SV(&skred_global_engine).freq[c0->v_map[0]], 261.6256f, 0.5f, "ctr 0 runtime alias pitch 60");

  /* Compiled pattern step using runtime alias */
  consume(test, &ctx, "y0; [v0 pitch 69] x0;");
  int pv0 = c0->v_map[0];
  expect_int(test, skode_execute_program_state(seq_step_program(c0->p_map[0], 0), &pv0,
             SAMPLE_COUNT_GET(), -1, c0->p_map[0], 0), 0, "compiled alias step executes");
  expect_float(test, SK_ENG_SV(&skred_global_engine).freq[c0->v_map[0]], 440.0f, 0.5f, "compiled alias pitch 69 sets 440Hz");

  /* Single-string form: [new_name target] alias; container isolation */
  consume(test, &ctx, "ctr 1; [tune n] alias; v0 tune 72;");
  expect_float(test, SK_ENG_SV(&skred_global_engine).freq[c1->v_map[0]], 523.2511f, 0.5f, "ctr 1 single-string alias tune 72");
  if (skode_dict_find_by_name(c1->vocab, "pitch") != NULL) {
    fail(test, "ctr 0 alias pitch should not leak into ctr 1");
  }

  consume(test, &ctx, "ctr -1; ctr_free 0; ctr_free 1;");
  sk_containers_free_all();
  pattern_reset(-1);
}

static void test_rack_aliases_and_manifest(void) {
  const char *test = "rack aliases and #!rack manifest";
  skode_t ctx = new_ctx();
  sk_containers_init();
  pattern_reset(-1);

  consume(test, &ctx, "[drums] rack! 0 4 4; rack 0; rack/gain 0 -3; rack/mute 0 1; rack/rate 0 1.5; rack/track 0 2;");
  const sk_container_t *c0 = sk_container_get(0);
  expect_int(test, c0 != NULL ? 1 : 0, 1, "rack! allocated rack 0");
  expect_int(test, ctx.container_id, 0, "rack 0 selected rack 0");
  expect_float(test, c0->gain_db, -3.0f, 0.01f, "rack/gain set -3dB");
  expect_int(test, c0->muted, 1, "rack/mute set 1");
  expect_float(test, c0->rate_scale, 1.5f, 0.01f, "rack/rate set 1.5");
  expect_int(test, c0->track_id, 2, "rack/track set 2");

  consume(test, &ctx, "rack -1; rack/free 0;");
  expect_int(test, sk_container_get(0) == NULL ? 1 : 0, 1, "rack/free freed rack 0");

  /* #!rack manifest parsing */
  const char *rack_sk =
      "#!rack voices=3 patterns=2 name=synthRack\n"
      "v0 w1 a-6\n";
  expect_int(test, sk_container_load_buffer(&ctx, 1, 0, 0, NULL, rack_sk, strlen(rack_sk),
             "synthRack.sk", 0), 0, "load #!rack manifest succeeds");
  const sk_container_t *c1 = sk_container_get(1);
  expect_int(test, c1 != NULL ? 1 : 0, 1, "rack 1 allocated via #!rack");
  if (c1) {
    expect_int(test, (int)c1->voice_limit, 3, "#!rack set voices=3");
    expect_int(test, (int)c1->pattern_limit, 2, "#!rack set patterns=2");
    if (strcmp(c1->name, "synthRack") != 0) fail(test, "#!rack set name=synthRack");
  }

  consume(test, &ctx, "rack/free 1;");
  sk_containers_free_all();
  pattern_reset(-1);
}

static void test_user_const_and_rack_isolation(void) {
  const char *test = "user const command and rack isolation";
  skode_t ctx = new_ctx();
  sk_containers_init();
  skode_const_clear_scope(-1);
  pattern_reset(-1);

  /* Global constant (both val [NAME] const and [NAME] val const) */
  consume(test, &ctx, "60 [MID_C] const; [CONCERT_A] 69 const;");
  consume(test, &ctx, "[a] rack! 0 4 4; [b] rack! 1 4 4;");
  const sk_container_t *c0 = sk_container_get(0);
  const sk_container_t *c1 = sk_container_get(1);

  /* Rack 0 overrides ROOT=48, Rack 1 overrides ROOT=72, both see global MID_C/CONCERT_A */
  consume(test, &ctx, "rack 0; 48 [ROOT] const; v0 note ROOT; v1 note MID_C;");
  consume(test, &ctx, "rack 1; [ROOT] 72 const; v0 note ROOT; v1 note CONCERT_A;");
  expect_float(test, SK_ENG_SV(&skred_global_engine).freq[c0->v_map[0]], 130.8128f, 0.5f, "rack 0 ROOT=48 (~130.8Hz)");
  expect_float(test, SK_ENG_SV(&skred_global_engine).freq[c0->v_map[1]], 261.6256f, 0.5f, "rack 0 inherits global MID_C=60 (~261.6Hz)");
  expect_float(test, SK_ENG_SV(&skred_global_engine).freq[c1->v_map[0]], 523.2511f, 0.5f, "rack 1 ROOT=72 (~523.3Hz)");
  expect_float(test, SK_ENG_SV(&skred_global_engine).freq[c1->v_map[1]], 440.0f, 0.5f, "rack 1 inherits global CONCERT_A=69 (440Hz)");

  /* Compiled pattern steps resolve rack-scoped ROOT at compile time */
  consume(test, &ctx, "rack 0; pat 0; [v0 note ROOT] pat/step 0;");
  consume(test, &ctx, "rack 1; pat 0; [v0 note ROOT] pat/step 0;");
  SK_ENG_SV(&skred_global_engine).freq[c0->v_map[0]] = 100.0f;
  SK_ENG_SV(&skred_global_engine).freq[c1->v_map[0]] = 100.0f;
  int pv0 = c0->v_map[0], pv1 = c1->v_map[0];
  expect_int(test, skode_execute_program_state(seq_step_program(c0->p_map[0], 0), &pv0,
             SAMPLE_COUNT_GET(), -1, c0->p_map[0], 0), 0, "rack 0 compiled ROOT executes");
  expect_int(test, skode_execute_program_state(seq_step_program(c1->p_map[0], 0), &pv1,
             SAMPLE_COUNT_GET(), -1, c1->p_map[0], 0), 0, "rack 1 compiled ROOT executes");
  expect_float(test, SK_ENG_SV(&skred_global_engine).freq[c0->v_map[0]], 130.8128f, 0.5f, "rack 0 compiled ROOT=48");
  expect_float(test, SK_ENG_SV(&skred_global_engine).freq[c1->v_map[0]], 523.2511f, 0.5f, "rack 1 compiled ROOT=72");

  /* Reject shadowing a built-in command or using digits in a constant name */
  expect_int(test, skode_const_set(-1, "note", 5.0), -2, "const rejects shadowing built-in 'note'");
  expect_int(test, skode_const_set(-1, "C4", 60.0), -4, "const rejects digits in name 'C4'");

  /* Freeing rack 0 clears rack 0's ROOT while leaving rack 1's ROOT intact */
  consume(test, &ctx, "rack -1; rack/free 0;");
  consume(test, &ctx, "rack 1; v0 note ROOT;");
  expect_float(test, SK_ENG_SV(&skred_global_engine).freq[c1->v_map[0]], 523.2511f, 0.5f, "rack 1 ROOT intact after rack 0 free");

  consume(test, &ctx, "rack -1; rack/free 1;");
  skode_const_clear_scope(-1);
  sk_containers_free_all();
  pattern_reset(-1);
}

static void test_rack_song_events_and_event_aliases(void) {
  const char *test = "6.1 rack/song control events and event/* aliases";
  skode_t ctx = new_ctx();
  sk_containers_init();
  pattern_reset(-1);
  seq_song_reset();
  skred_control_response_set_enabled(0);
  skred_control_response_clear();
  skred_control_event_reset();

  /* 1. Rack lifecycle & param events (load, gain, mute, rate, track, unload) */
  consume(test, &ctx, "[drums] rack! 0 4 4;");
  consume(test, &ctx, "rack/gain 0 -6; rack/mute 0 1; rack/rate 0 1.5; rack/track 0 2;");

  skred_control_event_t evs[32];
  int n = skred_control_event_poll(evs, 32);
  int saw_load = 0, saw_gain = 0, saw_mute = 0, saw_rate = 0, saw_track = 0;
  for (int i = 0; i < n; i++) {
    if (evs[i].type == SKRED_CONTROL_EVENT_RACK_CHANGE && evs[i].id == 0) {
      if (evs[i].tag == SKRED_RACK_EVT_LOAD) saw_load = 1;
      if (evs[i].tag == SKRED_RACK_EVT_GAIN && fabs(evs[i].value[0] - (-6.0)) < 0.01) saw_gain = 1;
      if (evs[i].tag == SKRED_RACK_EVT_MUTE && evs[i].value[0] == 1.0) saw_mute = 1;
      if (evs[i].tag == SKRED_RACK_EVT_RATE && fabs(evs[i].value[0] - 1.5) < 0.01) saw_rate = 1;
      if (evs[i].tag == SKRED_RACK_EVT_TRACK && evs[i].value[0] == 2.0) saw_track = 1;
    }
  }
  expect_int(test, saw_load, 1, "rack! emitted RACK_CHANGE LOAD");
  expect_int(test, saw_gain, 1, "rack/gain emitted RACK_CHANGE GAIN=-6");
  expect_int(test, saw_mute, 1, "rack/mute emitted RACK_CHANGE MUTE=1");
  expect_int(test, saw_rate, 1, "rack/rate emitted RACK_CHANGE RATE=1.5");
  expect_int(test, saw_track, 1, "rack/track emitted RACK_CHANGE TRACK=2");

  /* 2. Rack scene cue/change & Song Conductor cue/change events */
  consume(test, &ctx, "rack 0; pat 0; pat/len 4; [v0 f220] step 0; (0) scene/def 0; (0) scene/def 1; rack -1;");
  consume(test, &ctx, "song/step 0 0 0; song/step 1 0 1;");
  skred_control_event_clear();

  skred_container_cue_scene(0, 1, 0);
  skred_container_cue_scene(0, 0, 1);
  skred_song_cue(1, 0);
  skred_song_cue(0, 1);
  skred_song_stop();

  n = skred_control_event_poll(evs, 32);
  int saw_rcue = 0, saw_rchg = 0, saw_scue = 0, saw_schg = 0, saw_sstop = 0;
  for (int i = 0; i < n; i++) {
    if (evs[i].type == SKRED_CONTROL_EVENT_RACK_SCENE_CUE && evs[i].id == 0 && evs[i].step == 1) saw_rcue = 1;
    if (evs[i].type == SKRED_CONTROL_EVENT_RACK_SCENE_CHANGE && evs[i].id == 0 && evs[i].step == 0) saw_rchg = 1;
    if (evs[i].type == SKRED_CONTROL_EVENT_SONG_CUE && evs[i].id == 1) saw_scue = 1;
    if (evs[i].type == SKRED_CONTROL_EVENT_SONG_CHANGE && evs[i].id == 0) saw_schg = 1;
    if (evs[i].type == SKRED_CONTROL_EVENT_SONG_CHANGE && evs[i].id == -1) saw_sstop = 1;
  }
  expect_int(test, saw_rcue, 1, "rack scene cue emitted RACK_SCENE_CUE");
  expect_int(test, saw_rchg, 1, "rack scene immediate emitted RACK_SCENE_CHANGE");
  expect_int(test, saw_scue, 1, "song cue emitted SONG_CUE");
  expect_int(test, saw_schg, 1, "song immediate emitted SONG_CHANGE");
  expect_int(test, saw_sstop, 1, "song stop emitted SONG_CHANGE=-1");

  /* 3. Human-readable event/* aliases + EVT_* built-in constants (including inside compiled pattern steps) */
  const sk_container_t *c0 = sk_container_get(0);
  skred_control_event_clear();
  consume(test, &ctx, "rack 0; v0 f220; [v0 f660] event/on EVT_USER 7; event/binds?; pat 0; pat/events 1; [v0 event 7 99] step 0;");
  int pv0 = c0->v_map[0];
  expect_int(test, skode_execute_program_state(seq_step_program(c0->p_map[0], 0), &pv0,
             SAMPLE_COUNT_GET(), -1, c0->p_map[0], 0), 0, "compiled 'event 7 99' executes");
  skred_control_response_poll();
  expect_float(test, SK_ENG_SV(&skred_global_engine).freq[c0->v_map[0]], 660.0f, 0.5f, "event/on EVT_USER 7 fired from 'event 7 99'");

  consume(test, &ctx, "event/off EVT_USER 7; events?; events/drain; rack -1; rack/free 0;");
  n = skred_control_event_poll(evs, 32);
  int saw_unload = 0;
  for (int i = 0; i < n; i++) {
    if (evs[i].type == SKRED_CONTROL_EVENT_RACK_CHANGE && evs[i].id == 0 && evs[i].tag == SKRED_RACK_EVT_UNLOAD) {
      saw_unload = 1;
    }
  }
  expect_int(test, saw_unload, 1, "rack/free emitted RACK_CHANGE UNLOAD");

  sk_containers_free_all();
  skred_control_response_set_enabled(0);
  skred_control_response_clear();
  skred_control_event_reset();
  seq_song_reset();
  pattern_reset(-1);
}

static void test_ergonomic_aliases_and_canonical_pattern_compile(void) {
  const char *test = "poly/midi/wave/scene/rec/vfs aliases and canonical pattern compiler";
  skode_t ctx = new_ctx();
  sk_containers_init();
  pattern_reset(-1);

  /* 1. Polyphony aliases + POLY/MONO/STEAL/PRIO/LEGATO constants + compiled poly/note */
  consume(test, &ctx, "[poly_rack] rack! 0 6 4; rack 0;");
  consume(test, &ctx, "poly/group 0 0 1; poly/pool 0 0 0 4 STEAL_OLD; poly/mode 0 MONO PRIO_LOW;");
  consume(test, &ctx, "poly/group?; poly/pool?;");

  event_program_t prog = {0};
  expect_int(test, skode_compile_program("v0 note 64 vel 0.8", &prog),
             SKODE_COMPILE_OK, "compile readable note + vel step");
  expect_int(test, skode_compile_program("poly/note 0 1 60 0.9", &prog),
             SKODE_COMPILE_OK, "compile readable poly/note step");
  expect_int(test, skode_compile_program("poly/rel 0 1", &prog),
             SKODE_COMPILE_OK, "compile readable poly/rel step");
  expect_int(test, skode_compile_program("poly/bend 0 1 2", &prog),
             SKODE_COMPILE_OK, "compile readable poly/bend step");
  expect_int(test, skode_compile_program("pat 0 pat/mute 1 pat/div 2 pat/cue 1", &prog),
             SKODE_COMPILE_OK, "compile readable pat/* step");
  expect_int(test, skode_compile_program("cue/jump 0 wave/range 0 100 wave/loop/range 0 50 voice/cue 0", &prog),
             SKODE_COMPILE_OK, "compile readable cue/wave step");
  expect_int(test, skode_compile_program("var 0 42 stream/pos 0 1 stream/mode 0 1", &prog),
             SKODE_COMPILE_OK, "compile readable var & stream/* step");

  /* 2. Execute readable scene, midi, wave, rec, audio, macro, repeat aliases */
  consume(test, &ctx, "pat 0; pat/len 4; [v0 note 60 vel 0.8] step 0; (0) scene/def 0; scenes?; scene/now 0; scene/active?; scene/pause; scene/resume; scene/stop;");
  consume(test, &ctx, "midi?; midi/routes?; midi/binds?; cue/clear; audio?; macros?; queue?;");
  consume(test, &ctx, "rack -1; rack/free 0;");

  /* 3. Help lookup finds readable aliases (rack, cut, poly/pool, event/on) and [rack] /h does not show track */
  ctx.log_enable = 1;
  ctx.log[0] = '\0'; ctx.log_len = 0;
  consume(test, &ctx, "[rack] /h;");
  if (!strstr(ctx.log, "# help rack") || !strstr(ctx.log, "rack/load") || strstr(ctx.log, "track_route")) {
    fail(test, "[rack] /h should show rack and related rack/* without track_route");
  }
  ctx.log[0] = '\0'; ctx.log_len = 0;
  consume(test, &ctx, "[cut] /h;");
  if (!strstr(ctx.log, "# help cut") || strstr(ctx.log, "not found")) {
    fail(test, "[cut] /h should resolve cut alias");
  }
  ctx.log[0] = '\0'; ctx.log_len = 0;
  consume(test, &ctx, "[poly/pool] /h;");
  if (!strstr(ctx.log, "# help poly/pool") || strstr(ctx.log, "not found")) {
    fail(test, "[poly/pool] /h should resolve poly/pool alias");
  }
  ctx.log[0] = '\0'; ctx.log_len = 0;
  consume(test, &ctx, "[event/on] /h;");
  if (!strstr(ctx.log, "# help event/on") || strstr(ctx.log, "not found")) {
    fail(test, "[event/on] /h should resolve event/on alias");
  }

  sk_containers_free_all();
  pattern_reset(-1);
}

static void test_multi_instance_engine_isolation(void) {
  skred_engine_t eng2;
  sk_seq_state_t seq2;
  memset(&eng2, 0, sizeof(eng2));
  memset(&seq2, 0, sizeof(seq2));

  synth_init_ctx(&eng2, 8);
  wave_table_init_ctx(&eng2, 0);
  voice_init_ctx(&eng2);

  /* Global engine voice 0 stays at default 440 Hz while eng2 voice 0 is set to 220 Hz */
  float global_f0 = SK_ENG_SV_C(&skred_global_engine).freq[0];
  skode_t ctx2;
  skode_init(&ctx2);
  ctx2.eng = &eng2;
  ctx2.seq = &seq2;

  consume("multi-instance", &ctx2, "v0 w1 f220 a-6 e 0.01 0.1 0.5 0.2 g1");
  expect_float("multi-instance", SK_ENG_SV_C(&eng2).freq[0], 220.0f, 0.01f,
               "eng2 v0 freq should be 220 Hz");
  expect_float("multi-instance", SK_ENG_SV_C(&skred_global_engine).freq[0], global_f0, 0.01f,
               "global engine v0 freq should remain untouched");

  /* Render a short audio block on eng2 to verify isolated automation stepping */
  float out2[64 * 2];
  memset(out2, 0, sizeof(out2));
  synth(&eng2, out2, NULL, 64, 2, NULL);
  expect_int("multi-instance", (int)(eng2.sample_count), 64,
             "eng2 sample_count should advance by 64 frames");

  /* Independent sequencer state isolation */
  int pats[2] = {3, 5};
  seq_scene_define_ctx(&seq2, 7, pats, 2);
  expect_int("multi-instance", seq2.scenes[7].pattern[0], 3,
             "seq2 scene 7 lane 0 should be 3");
  expect_int("multi-instance", seq2.scenes[7].pattern[1], 5,
             "seq2 scene 7 lane 1 should be 5");
  if (skred_global_seq.scenes[7].pattern[0] == 3) {
    fail("multi-instance", "global seq scene 7 should remain untouched");
  }

  wave_free_ctx(&eng2);
  synth_free_ctx(&eng2);
}

int main(void) {
  synth_init(8);
  sk_containers_init();
  wave_table_init(0);
  voice_init();
  seq_init();

  test_container_lifecycle_and_vocab();
  test_container_vertical_slice();
  test_container_wavetable_isolation();
  test_container_stream_and_var_isolation();
  test_container_scenes_and_song();
  test_container_auto_and_macro_isolation();
  test_container_polyphony_isolation();
  test_container_control_and_midi_isolation();
  test_container_track_and_delay_isolation();
  test_container_rate_scale_and_transactional_load();
  test_embedding_api_inspect_cue_edit();
  test_runtime_user_alias();
  test_rack_aliases_and_manifest();
  test_user_const_and_rack_isolation();
  test_rack_song_events_and_event_aliases();
  test_ergonomic_aliases_and_canonical_pattern_compile();
  test_multi_instance_engine_isolation();

  sk_containers_free_all();
  synth_free();

  if (failures) {
    fprintf(stderr, "%d container test failure(s)\n", failures);
    return 1;
  }
  printf("Container tests passed\n");
  return 0;
}
