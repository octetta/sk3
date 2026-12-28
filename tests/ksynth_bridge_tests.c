#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ands.h"
#include "vendor/ksynth/ksynth.h"

#ifdef SKRED_TEST_KSYNTH
#include "skode.h"
#include "synth.h"
#include "synth-state.h"
#include "seq.h"
#endif

static int failures;

static void fail(const char *test, const char *message) {
  fprintf(stderr, "FAIL %s: %s\n", test, message);
  failures++;
}

static void expect_vector(const char *test, const double *got, size_t got_len,
                          const double *want, size_t want_len) {
  if (got_len != want_len) {
    char message[128];
    snprintf(message, sizeof(message), "length expected %zu, got %zu",
             want_len, got_len);
    fail(test, message);
    return;
  }
  for (size_t i = 0; i < want_len; i++) {
    if (fabs(got[i] - want[i]) > 1e-9) {
      char message[160];
      snprintf(message, sizeof(message),
               "element %zu expected %.12g, got %.12g", i, want[i], got[i]);
      fail(test, message);
      return;
    }
  }
}

static void test_owned_eval_result(void) {
  const char *test = "owned eval result";
  ks_ctx *ctx = ks_create(1024 * 1024, 1000000, 44100.0);
  if (!ctx) {
    fail(test, "ks_create failed");
    return;
  }

  K first = ks_eval(ctx, "1 2 3", strlen("1 2 3"));
  K overwrite = ks_eval(ctx, "10000#!1", strlen("10000#!1"));
  const double want[] = {1, 2, 3};
  if (!first) fail(test, "first evaluation returned null");
  else expect_vector(test, first->f, (size_t)first->n, want, 3);

  k_free(ctx, overwrite);
  k_free(ctx, first);

  for (int i = 0; i < 100; i++) {
    K rejected = ks_eval(ctx, "1000001#!1", strlen("1000001#!1"));
    if (rejected) fail(test, "invalid expression returned a result");
    if (ctx->last_status != KS_ERR_INVALID_ARGS) {
      fail(test, "invalid expression did not report invalid arguments");
    }
  }
  ks_destroy(ctx);
}

static void test_ksynth_string_interpolation_and_metadata(void) {
  const char *test = "ksynth string interpolation and metadata";
  ks_ctx *ctx = ks_create(1024 * 1024, 1000000, 48000.0);
  if (!ctx) {
    fail(test, "ks_create failed");
    return;
  }

  /* 1. Literal string evaluation */
  K s = ks_eval(ctx, "\"hello world\"", strlen("\"hello world\""));
  if (!s || !k_is_string(s)) {
    fail(test, "string literal did not produce string object");
  } else if (strcmp(k_str(s), "hello world") != 0) {
    fail(test, "string literal content mismatch");
  }
  k_free(ctx, s);

  /* 2. $A interpolation */
  bind_scalar(ctx, 'S', 48000.0);
  K a = ks_eval(ctx, "A: 12000; B: 45000; M: \"loop:$A,$B\"", strlen("A: 12000; B: 45000; M: \"loop:$A,$B\""));
  K m = k_get_var_str(ctx, "M");
  if (!m || !k_is_string(m)) {
    fail(test, "variable M did not store string");
  } else if (strcmp(k_str(m), "loop:12000,45000") != 0) {
    char msg[128];
    snprintf(msg, sizeof(msg), "expected 'loop:12000,45000', got '%s'", k_str(m));
    fail(test, msg);
  }
  k_free(ctx, a);

  /* 3. META variable with $S (sample rate) and $$ escape */
  K meta_eval = ks_eval(ctx, "META: \"rate:$S cost:$$5\"", strlen("META: \"rate:$S cost:$$5\""));
  K meta = k_get_var_str(ctx, "META");
  if (!meta || !k_is_string(meta)) {
    fail(test, "variable META did not store string");
  } else if (strcmp(k_str(meta), "rate:48000 cost:$5") != 0) {
    char msg[128];
    snprintf(msg, sizeof(msg), "expected 'rate:48000 cost:$5', got '%s'", k_str(meta));
    fail(test, msg);
  }
  k_free(ctx, meta_eval);

  ks_destroy(ctx);
}

static void test_generic_vector_binding(void) {
  const char *test = "generic vector binding";
  ks_ctx *ctx = ks_create(1024 * 1024, 1000000, 44100.0);
  if (!ctx) {
    fail(test, "ks_create failed");
    return;
  }

  const double input[] = {0.25, -0.5, 1.0};
  const double want[] = {0.25, -0.5, 1.0, 0.25, -0.5, 1.0};
  if (ks_bind_vector(ctx, 'A', input, 3) != KS_OK) {
    fail(test, "ks_bind_vector failed");
  } else {
    K result = ks_eval(ctx, "A,A", strlen("A,A"));
    if (!result) fail(test, "evaluation returned null");
    else expect_vector(test, result->f, (size_t)result->n, want, 6);
    k_free(ctx, result);
  }
  ks_destroy(ctx);
}

#ifdef SKRED_TEST_KSYNTH
static void consume(const char *test, skode_t *ctx, const char *line) {
  char buffer[256];
  snprintf(buffer, sizeof(buffer), "%s", line);
  if (skode_consume(buffer, ctx) != 0) fail(test, "skode_consume failed");
}

static void test_skode_context_isolation(void) {
  const char *test = "skode ksynth context isolation";
  skode_t a = SKODE_EMPTY();
  skode_t b = SKODE_EMPTY();
  skode_init(&a);
  skode_init(&b);

  consume(test, &a, "(1 2 3) d>k0 [A,A] ks kw>");
  consume(test, &b, "(9) d>k0 [A,A,A] ks kw>");

  const double want_a[] = {1, 2, 3, 1, 2, 3};
  const double want_b[] = {9, 9, 9};
  expect_vector(test, ands_data(a.parse), (size_t)ands_data_len(a.parse),
                want_a, 6);
  expect_vector(test, ands_data(b.parse), (size_t)ands_data_len(b.parse),
                want_b, 3);

  consume(test, &a, "[A] ks kw>");
  expect_vector(test, ands_data(a.parse), (size_t)ands_data_len(a.parse),
                (const double[]){1, 2, 3}, 3);
  consume(test, &b, "[A] ks kw>");
  expect_vector(test, ands_data(b.parse), (size_t)ands_data_len(b.parse),
                (const double[]){9}, 1);

  skode_free(&a);
  skode_free(&b);
}

static void test_skode_wave_round_trip(void) {
  const char *test = "skode wave round trip";
  skode_t ctx = SKODE_EMPTY();
  synth_init(8);
  wave_table_init(0);
  voice_init();
  skode_init(&ctx);

  consume(test, &ctx, "(0 .5 -1) d>k0 [A,A] ks kw>1000");
  const double concatenated[] = {0, 0.5, -1, 0, 0.5, -1};
  expect_vector(test, ands_data(ctx.parse),
                (size_t)ands_data_len(ctx.parse), concatenated, 6);

  consume(test, &ctx, "k>w300");
  if (!SK_ENG_SW(&skred_global_engine).data[300] || SK_ENG_SW(&skred_global_engine).size[300] != 6) {
    fail(test, "parser data was not loaded into wave 300");
  }
  if (SK_ENG_SW(&skred_global_engine).one_shot[300] || SK_ENG_SW(&skred_global_engine).loop_start[300] != 0 ||
      SK_ENG_SW(&skred_global_engine).loop_end[300] != SK_ENG_SW(&skred_global_engine).size[300]) {
    fail(test, "k>w did not install a full-range cycle");
  }
  consume(test, &ctx, "v0 w300,1");
  if (SK_ENG_SV(&skred_global_engine).playback_class[0] != OSC_PLAYBACK_CYCLE_SIMPLE)
    fail(test, "cycle wave did not select simple playback");
  consume(test, &ctx, "w300,1,1");
  if (SK_ENG_SV(&skred_global_engine).playback_class[0] != OSC_PLAYBACK_GENERAL)
    fail(test, "one-shot override did not select general playback");
  consume(test, &ctx, "w300,1");
  if (SK_ENG_SV(&skred_global_engine).one_shot[0] || SK_ENG_SV(&skred_global_engine).playback_class[0] != OSC_PLAYBACK_CYCLE_SIMPLE)
    fail(test, "wave reselection did not restore its stored cycle mode");

  consume(test, &ctx, "k>w301,22050,1");
  if (!SK_ENG_SW(&skred_global_engine).data[301] || SK_ENG_SW(&skred_global_engine).size[301] != 6 || !SK_ENG_SW(&skred_global_engine).one_shot[301] ||
      fabsf(SK_ENG_SW(&skred_global_engine).rate[301] - 22050.0f) > 0.01f) {
    fail(test, "k>w one-shot options were not applied");
  }
  consume(test, &ctx, "w301,1");
  if (!SK_ENG_SV(&skred_global_engine).one_shot[0] || SK_ENG_SV(&skred_global_engine).playback_class[0] != OSC_PLAYBACK_GENERAL)
    fail(test, "one-shot wave mode was not inherited");

  consume(test, &ctx, "w>k300,1 [i B] ks kw>1000");
  const double reversed[] = {-1, 0.5, 0, -1, 0.5, 0};
  expect_vector(test, ands_data(ctx.parse),
                (size_t)ands_data_len(ctx.parse), reversed, 6);

  skode_free(&ctx);
  wave_free();
  synth_free();
  synth_sample_rate_set(44100);
}

static void test_ksynth_sample_rate_binding_and_scaling(void) {
  const char *test = "ksynth sample rate binding and phase scaling";
  skode_t ctx = SKODE_EMPTY();
  synth_init(8);
  wave_table_init(0);
  voice_init();
  skode_init(&ctx);

  synth_sample_rate_set(48000);
  consume(test, &ctx, "[S] ks kw>");
  if (ands_data_len(ctx.parse) < 1 || fabs(ands_data(ctx.parse)[0] - 48000.0) > 1e-3) {
    fail(test, "scalar S was not bound to system sample rate 48000");
  }

  consume(test, &ctx, "k>w302,22050,1");
  consume(test, &ctx, "v0 w302,1");
  float expected_ratio = 22050.0f / 48000.0f;
  float phase_inc = osc_get_phase_inc(&skred_global_engine,0, 440.0f);
  if (fabsf(phase_inc - expected_ratio) > 0.001f) {
    fail(test, "sample playback rate ratio was not applied for table_rate != system_rate");
  }
  float phase_inc_220 = osc_get_phase_inc(&skred_global_engine,0, 220.0f);
  if (fabsf(phase_inc_220 - (expected_ratio * 0.5f)) > 0.001f) {
    fail(test, "untuned k>w drum sample did not scale phase increment proportionally with frequency");
  }

  skode_free(&ctx);
  wave_free();
  synth_free();
  synth_sample_rate_set(44100);
}

static void test_runtime_drum_wavetable_initialization(void) {
  const char *test = "runtime drum wavetable initialization";
  synth_init(8);
  wave_table_init(0);

  const struct {
    int slot;
    const char *name;
    int expected_min_samples;
  } expected_drums[] = {
    { 82, "kick", 10000 },
    { 83, "snare", 10000 },
    { 84, "chh", 5000 },
    { 85, "ohh", 20000 },
    { 86, "clap", 5000 },
    { 87, "rim", 2000 },
    { 88, "tomlo", 20000 },
    { 89, "tommid", 20000 },
    { 90, "tomhi", 15000 },
    { 91, "lotom", 20000 },
    { 92, "midtom", 15000 },
    { 93, "hitom", 15000 },
    { 94, "crash", 50000 },
    { 95, "cymbal", 40000 },
    { 96, "cowbell", 30000 },
    { 97, "clave", 3000 },
    { 98, "maracas", 2500 },
    { 99, "trigger", 20000 },
    { 0, NULL, 0 }
  };

  for (int i = 0; expected_drums[i].slot != 0; i++) {
    int w = expected_drums[i].slot;
    const char *name = expected_drums[i].name;
    if (!SK_ENG_SW(&skred_global_engine).data[w]) {
      char msg[128];
      snprintf(msg, sizeof(msg), "drum slot %d (%s) data is null", w, name);
      fail(test, msg);
      continue;
    }
    if (strcmp(SK_ENG_SW(&skred_global_engine).name[w], name) != 0) {
      char msg[128];
      snprintf(msg, sizeof(msg), "drum slot %d name expected '%s', got '%s'", w, name, SK_ENG_SW(&skred_global_engine).name[w]);
      fail(test, msg);
    }
    if (SK_ENG_SW(&skred_global_engine).size[w] < expected_drums[i].expected_min_samples) {
      char msg[128];
      snprintf(msg, sizeof(msg), "drum slot %d size %d less than expected %d",
               w, SK_ENG_SW(&skred_global_engine).size[w], expected_drums[i].expected_min_samples);
      fail(test, msg);
    }
    if (SK_ENG_SW(&skred_global_engine).rate[w] != (float)MAIN_SAMPLE_RATE) {
      char msg[128];
      snprintf(msg, sizeof(msg), "drum slot %d sample rate expected %.1f, got %.1f", w, (float)MAIN_SAMPLE_RATE, SK_ENG_SW(&skred_global_engine).rate[w]);
      fail(test, msg);
    }
    if (!SK_ENG_SW(&skred_global_engine).one_shot[w]) {
      char msg[128];
      snprintf(msg, sizeof(msg), "drum slot %d is not marked one_shot", w);
      fail(test, msg);
    }
    if (!SK_ENG_SW(&skred_global_engine).readonly[w]) {
      char msg[128];
      snprintf(msg, sizeof(msg), "drum slot %d is not marked readonly", w);
      fail(test, msg);
    }

    // Check that samples are non-zero
    double energy = 0.0;
    for (int s = 0; s < SK_ENG_SW(&skred_global_engine).size[w]; s++) {
      energy += SK_ENG_SW(&skred_global_engine).data[w][s] * SK_ENG_SW(&skred_global_engine).data[w][s];
    }
    if (energy <= 1e-6) {
      char msg[128];
      snprintf(msg, sizeof(msg), "drum slot %d has no audio energy", w);
      fail(test, msg);
    }
  }

  wave_free();
  synth_free();
}

static void test_runtime_esq1_wavetable_initialization(void) {
  const char *test = "runtime esq1 wavetable initialization";
  synth_init(8);
  wave_table_init(0);

  const struct {
    int slot;
    const char *name;
    int is_oneshot;
  } expected_esq1[] = {
    { 50, "saw", 0 },
    { 51, "bell", 0 },
    { 52, "sine", 0 },
    { 53, "square", 0 },
    { 54, "pulse", 0 },
    { 55, "noise1", 0 },
    { 56, "noise2", 0 },
    { 57, "noise3", 0 },
    { 58, "bass", 0 },
    { 59, "piano", 0 },
    { 60, "elpno", 0 },
    { 61, "voice1", 0 },
    { 62, "voice2", 0 },
    { 63, "kick", 1 },
    { 64, "reed", 0 },
    { 65, "organ", 0 },
    { 66, "synth1", 0 },
    { 67, "synth2", 0 },
    { 68, "synth3", 0 },
    { 69, "formt1", 0 },
    { 70, "formt2", 0 },
    { 71, "formt3", 0 },
    { 72, "formt4", 0 },
    { 73, "formt5", 0 },
    { 74, "pulse2", 0 },
    { 75, "sqr2", 0 },
    { 76, "4octs", 0 },
    { 77, "prime", 0 },
    { 78, "brass", 0 },
    { 79, "string", 0 },
    { 80, "octave", 0 },
    { 81, "oct5th", 0 },
    { 0, NULL, 0 }
  };

  for (int i = 0; expected_esq1[i].slot != 0; i++) {
    int w = expected_esq1[i].slot;
    const char *name = expected_esq1[i].name;
    if (!SK_ENG_SW(&skred_global_engine).data[w]) {
      char msg[128];
      snprintf(msg, sizeof(msg), "esq1 slot %d (%s) data is null", w, name);
      fail(test, msg);
      continue;
    }
    if (strcmp(SK_ENG_SW(&skred_global_engine).name[w], name) != 0) {
      char msg[128];
      snprintf(msg, sizeof(msg), "esq1 slot %d name expected '%s', got '%s'", w, name, SK_ENG_SW(&skred_global_engine).name[w]);
      fail(test, msg);
    }
    if (SK_ENG_SW(&skred_global_engine).size[w] != 4096) {
      char msg[128];
      snprintf(msg, sizeof(msg), "esq1 slot %d size expected 4096, got %d", w, SK_ENG_SW(&skred_global_engine).size[w]);
      fail(test, msg);
    }
    if (SK_ENG_SW(&skred_global_engine).rate[w] != (float)MAIN_SAMPLE_RATE) {
      char msg[128];
      snprintf(msg, sizeof(msg), "esq1 slot %d sample rate expected %.1f, got %.1f", w, (float)MAIN_SAMPLE_RATE, SK_ENG_SW(&skred_global_engine).rate[w]);
      fail(test, msg);
    }
    if (SK_ENG_SW(&skred_global_engine).one_shot[w] != expected_esq1[i].is_oneshot) {
      char msg[128];
      snprintf(msg, sizeof(msg), "esq1 slot %d one_shot expected %d, got %d",
               w, expected_esq1[i].is_oneshot, SK_ENG_SW(&skred_global_engine).one_shot[w]);
      fail(test, msg);
    }
    if (!SK_ENG_SW(&skred_global_engine).readonly[w]) {
      char msg[128];
      snprintf(msg, sizeof(msg), "esq1 slot %d is not marked readonly", w);
      fail(test, msg);
    }

    // Check that samples are non-zero
    double energy = 0.0;
    for (int s = 0; s < SK_ENG_SW(&skred_global_engine).size[w]; s++) {
      energy += SK_ENG_SW(&skred_global_engine).data[w][s] * SK_ENG_SW(&skred_global_engine).data[w][s];
    }
    if (energy <= 1e-6) {
      char msg[128];
      snprintf(msg, sizeof(msg), "esq1 slot %d has no audio energy", w);
      fail(test, msg);
    }
  }

  wave_free();
  synth_free();
}

static void test_runtime_dwg_wavetable_initialization(void) {
  const char *test = "runtime DWG wavetable initialization";
  synth_init(8);
  wave_table_init(0);

  struct {
    int slot;
    const char *name;
  } expected_dwg[] = {
    { 15, "dwg-strings" },
    { 16, "dwg-clarinet" },
    { 17, "dwg-apiano" },
    { 18, "dwg-epiano" },
    { 19, "dwg-epiano-hard" },
    { 20, "dwg-clavi" },
    { 21, "dwg-organ" },
    { 22, "dwg-brass" },
    { 23, "dwg-sax" },
    { 24, "dwg-violin" },
    { 25, "dwg-aguitar" },
    { 26, "dwg-dguitar" },
    { 27, "dwg-ebass" },
    { 28, "dwg-dbass" },
    { 29, "dwg-bell" },
    { 30, "dwg-whistle" },
    { 0, NULL }
  };

  for (int i = 0; expected_dwg[i].slot != 0; i++) {
    int w = expected_dwg[i].slot;
    const char *name = expected_dwg[i].name;
    if (!SK_ENG_SW(&skred_global_engine).data[w]) {
      char msg[128];
      snprintf(msg, sizeof(msg), "dwg slot %d (%s) data is null", w, name);
      fail(test, msg);
      continue;
    }
    if (strcmp(SK_ENG_SW(&skred_global_engine).name[w], name) != 0) {
      char msg[128];
      snprintf(msg, sizeof(msg), "dwg slot %d name expected '%s', got '%s'", w, name, SK_ENG_SW(&skred_global_engine).name[w]);
      fail(test, msg);
    }
    if (SK_ENG_SW(&skred_global_engine).size[w] != 4096) {
      char msg[128];
      snprintf(msg, sizeof(msg), "dwg slot %d size expected 4096, got %d", w, SK_ENG_SW(&skred_global_engine).size[w]);
      fail(test, msg);
    }
    if (SK_ENG_SW(&skred_global_engine).rate[w] != (float)MAIN_SAMPLE_RATE) {
      char msg[128];
      snprintf(msg, sizeof(msg), "dwg slot %d sample rate expected %.1f, got %.1f", w, (float)MAIN_SAMPLE_RATE, SK_ENG_SW(&skred_global_engine).rate[w]);
      fail(test, msg);
    }
    if (SK_ENG_SW(&skred_global_engine).one_shot[w] != 0) {
      char msg[128];
      snprintf(msg, sizeof(msg), "dwg slot %d one_shot expected 0, got %d", w, SK_ENG_SW(&skred_global_engine).one_shot[w]);
      fail(test, msg);
    }
    if (!SK_ENG_SW(&skred_global_engine).readonly[w]) {
      char msg[128];
      snprintf(msg, sizeof(msg), "dwg slot %d is not marked readonly", w);
      fail(test, msg);
    }
    if (!SK_ENG_SW(&skred_global_engine).is_heap[w]) {
      char msg[128];
      snprintf(msg, sizeof(msg), "dwg slot %d is not marked heap", w);
      fail(test, msg);
    }

    // Check that samples are non-zero
    double energy = 0.0;
    for (int s = 0; s < SK_ENG_SW(&skred_global_engine).size[w]; s++) {
      energy += SK_ENG_SW(&skred_global_engine).data[w][s] * SK_ENG_SW(&skred_global_engine).data[w][s];
    }
    if (energy <= 1e-6) {
      char msg[128];
      snprintf(msg, sizeof(msg), "dwg slot %d has no audio energy", w);
      fail(test, msg);
    }
  }

  // Test slot 49: centered krg2 (phase-rotated slot 16 dwg-clarinet)
  int centered = 49;
  if (!SK_ENG_SW(&skred_global_engine).data[centered]) {
    fail(test, "centered krg2 (slot 49) data is null");
  } else {
    if (strcmp(SK_ENG_SW(&skred_global_engine).name[centered], "centered krg2") != 0) {
      char msg[128];
      snprintf(msg, sizeof(msg), "slot 49 name expected 'centered krg2', got '%s'", SK_ENG_SW(&skred_global_engine).name[centered]);
      fail(test, msg);
    }
    if (SK_ENG_SW(&skred_global_engine).size[centered] != 4096) {
      char msg[128];
      snprintf(msg, sizeof(msg), "slot 49 size expected 4096, got %d", SK_ENG_SW(&skred_global_engine).size[centered]);
      fail(test, msg);
    }
    if (SK_ENG_SW(&skred_global_engine).rate[centered] != (float)MAIN_SAMPLE_RATE) {
      char msg[128];
      snprintf(msg, sizeof(msg), "slot 49 rate expected %.1f, got %.1f", (float)MAIN_SAMPLE_RATE, SK_ENG_SW(&skred_global_engine).rate[centered]);
      fail(test, msg);
    }
    if (SK_ENG_SW(&skred_global_engine).one_shot[centered] != 0 || !SK_ENG_SW(&skred_global_engine).readonly[centered] || !SK_ENG_SW(&skred_global_engine).is_heap[centered]) {
      fail(test, "slot 49 flags incorrect");
    }

    // Verify 3/4 cycle phase shift relative to slot 16 (offset = 3072)
    int src = 16;
    for (int off = 0; off < 4096; off++) {
      float expected_val = SK_ENG_SW(&skred_global_engine).data[src][(off + 3072) % 4096];
      if (fabsf(SK_ENG_SW(&skred_global_engine).data[centered][off] - expected_val) > 1e-6f) {
        char msg[128];
        snprintf(msg, sizeof(msg), "slot 49 mismatch at offset %d: got %f, expected %f",
                 off, SK_ENG_SW(&skred_global_engine).data[centered][off], expected_val);
        fail(test, msg);
        break;
      }
    }
  }

  wave_free();
  synth_free();
}

static void test_metadata_wave_installation_osc_and_sample(void) {
  const char *test = "metadata wave installation osc and sample";
  skode_t ctx = SKODE_EMPTY();
  synth_init(8);
  wave_table_init(0);
  voice_init();
  skode_init(&ctx);

  /* Sample with metadata: mode:sample, rate:22050, loop:10,50, one_shot:1 */
  consume(test, &ctx, "[A: 1 2 3 4; META: \"mode:sample rate:22050 loop:10,50 one_shot:1\"; 100#!1] ks kw>");
  consume(test, &ctx, "k>w305");
  if (!SK_ENG_SW(&skred_global_engine).data[305] || SK_ENG_SW(&skred_global_engine).size[305] != 100) {
    fail(test, "wave 305 size mismatch");
  }
  if (!SK_ENG_SW(&skred_global_engine).one_shot[305]) {
    fail(test, "wave 305 expected one_shot=1");
  }
  if (fabsf(SK_ENG_SW(&skred_global_engine).rate[305] - 22050.0f) > 0.01f) {
    fail(test, "wave 305 expected rate 22050");
  }
  if (!SK_ENG_SW(&skred_global_engine).loop_enabled[305] || SK_ENG_SW(&skred_global_engine).loop_start[305] != 10 || SK_ENG_SW(&skred_global_engine).loop_end[305] != 50) {
    fail(test, "wave 305 loop points mismatch");
  }
  if (SK_ENG_SW(&skred_global_engine).harmonics[305] != NULL) {
    fail(test, "wave 305 harmonics should not be hijacked under mode:sample");
  }

  /* Single-cycle osc with metadata: mode:osc */
  consume(test, &ctx, "[P: ~256; META: \"mode:osc\"; s P] ks kw>");
  consume(test, &ctx, "k>w306");
  if (!SK_ENG_SW(&skred_global_engine).data[306] || SK_ENG_SW(&skred_global_engine).size[306] != 256) {
    fail(test, "wave 306 size mismatch");
  }
  if (SK_ENG_SW(&skred_global_engine).one_shot[306] != 0) {
    fail(test, "wave 306 expected cycle (one_shot=0)");
  }
  if (!SK_ENG_SW(&skred_global_engine).mip_levels || SK_ENG_SW(&skred_global_engine).mip_levels[306] != 8) {
    fail(test, "wave 306 expected 8-level MIP tables for mode:osc");
  }

  skode_free(&ctx);
  wave_free();
  synth_free();
}

static void test_tts_word_markers_and_cues(void) {
  const char *test = "tts word markers and cues";
  skode_t ctx = SKODE_EMPTY();
  synth_init(8);
  wave_table_init(0);
  voice_init();
  skode_init(&ctx);

  consume(test, &ctx, "[|hello| HH AH0 L OW1 |world| W ER1 L D] 307 tts!");
  if (!SK_ENG_SW(&skred_global_engine).data[307] || SK_ENG_SW(&skred_global_engine).size[307] <= 0) {
    fail(test, "tts failed to render audio to wave 307");
  }
  if (!SK_ENG_SW(&skred_global_engine).num_cues || SK_ENG_SW(&skred_global_engine).num_cues[307] != 2) {
    char msg[128];
    snprintf(msg, sizeof(msg), "expected 2 cues on wave 307, got %d", SK_ENG_SW(&skred_global_engine).num_cues ? SK_ENG_SW(&skred_global_engine).num_cues[307] : -1);
    fail(test, msg);
  } else {
    if (strcmp(SK_ENG_SW(&skred_global_engine).cues[307][0].label, "hello") != 0) {
      fail(test, "cue 0 label expected 'hello'");
    }
    if (strcmp(SK_ENG_SW(&skred_global_engine).cues[307][1].label, "world") != 0) {
      fail(test, "cue 1 label expected 'world'");
    }
    if (SK_ENG_SW(&skred_global_engine).cues[307][0].start != 0) {
      fail(test, "cue 0 expected start at sample 0");
    }
    if (SK_ENG_SW(&skred_global_engine).cues[307][1].start <= SK_ENG_SW(&skred_global_engine).cues[307][0].start) {
      fail(test, "cue 1 start should be after cue 0 start");
    }
    if (SK_ENG_SW(&skred_global_engine).cues[307][1].end != (uint32_t)SK_ENG_SW(&skred_global_engine).size[307] - 1) {
      fail(test, "cue 1 end should extend to end of rendered audio");
    }
  }

  /* Verify ands_string contains metadata */
  const char *s = ands_string(ctx.parse);
  if (!s || !strstr(s, "mode:sample") || !strstr(s, "cue:0..")) {
    fail(test, "ands_string does not contain formatted cue metadata");
  }

  skode_free(&ctx);
  wave_free();
  synth_free();
}

static void test_voice_cue_opcode(void) {
  const char *test = "voice cue opcode (VC)";
  skode_t ctx = SKODE_EMPTY();
  synth_init(8);
  wave_table_init(0);
  voice_init();
  skode_init(&ctx);

  /* Render wave 307 with two cues */
  consume(test, &ctx, "[|hello| HH AH0 L OW1 |world| W ER1 L D] 307 tts!");
  if (!SK_ENG_SW(&skred_global_engine).num_cues || SK_ENG_SW(&skred_global_engine).num_cues[307] != 2) {
    fail(test, "prerequisite: wave 307 cues missing");
    skode_free(&ctx);
    wave_free();
    synth_free();
    return;
  }

  uint32_t c0_start = SK_ENG_SW(&skred_global_engine).cues[307][0].start;
  uint32_t c0_end = SK_ENG_SW(&skred_global_engine).cues[307][0].end;
  uint32_t c1_start = SK_ENG_SW(&skred_global_engine).cues[307][1].start;
  uint32_t c1_end = SK_ENG_SW(&skred_global_engine).cues[307][1].end;

  /* Select wave 307 on voice 0 */
  consume(test, &ctx, "307 w");

  /* Test 0 VC */
  consume(test, &ctx, "0 VC");
  if (SK_ENG_SV(&skred_global_engine).wave_range_start[0] != (int)c0_start || SK_ENG_SV(&skred_global_engine).wave_range_end[0] != (int)c0_end) {
    char msg[128];
    snprintf(msg, sizeof(msg), "0 VC: expected %u..%u, got %d..%d",
             c0_start, c0_end, SK_ENG_SV(&skred_global_engine).wave_range_start[0], SK_ENG_SV(&skred_global_engine).wave_range_end[0]);
    fail(test, msg);
  }

  /* Test 1 VC */
  consume(test, &ctx, "1 VC");
  if (SK_ENG_SV(&skred_global_engine).wave_range_start[0] != (int)c1_start || SK_ENG_SV(&skred_global_engine).wave_range_end[0] != (int)c1_end) {
    char msg[128];
    snprintf(msg, sizeof(msg), "1 VC: expected %u..%u, got %d..%d",
             c1_start, c1_end, SK_ENG_SV(&skred_global_engine).wave_range_start[0], SK_ENG_SV(&skred_global_engine).wave_range_end[0]);
    fail(test, msg);
  }

  /* Test [hello] VC */
  consume(test, &ctx, "[hello] VC");
  if (SK_ENG_SV(&skred_global_engine).wave_range_start[0] != (int)c0_start || SK_ENG_SV(&skred_global_engine).wave_range_end[0] != (int)c0_end) {
    char msg[128];
    snprintf(msg, sizeof(msg), "[hello] VC: expected %u..%u, got %d..%d",
             c0_start, c0_end, SK_ENG_SV(&skred_global_engine).wave_range_start[0], SK_ENG_SV(&skred_global_engine).wave_range_end[0]);
    fail(test, msg);
  }

  /* Test VC reset */
  consume(test, &ctx, "VC");
  if (SK_ENG_SV(&skred_global_engine).wave_range_start[0] != 0 || SK_ENG_SV(&skred_global_engine).wave_range_end[0] != SK_ENG_SW(&skred_global_engine).size[307]) {
    char msg[128];
    snprintf(msg, sizeof(msg), "VC reset: expected 0..%d, got %d..%d",
             SK_ENG_SW(&skred_global_engine).size[307], SK_ENG_SV(&skred_global_engine).wave_range_start[0], SK_ENG_SV(&skred_global_engine).wave_range_end[0]);
    fail(test, msg);
  }

  /* Test compilation of VC into realtime bytecode */
  event_program_t prog;
  memset(&prog, 0, sizeof(prog));
  if (skode_compile_program("1 VC", &prog) != SKODE_COMPILE_OK) {
    fail(test, "failed to compile '1 VC' to program");
  } else if (prog.count != 1 || prog.op[0].opcode.code != SKODE_OP_VOICE_CUE_SET) {
    fail(test, "program did not compile to SKODE_OP_VOICE_CUE_SET");
  } else {
    /* Test realtime execution of bytecode */
    skode_execute_voice_opcode(&prog.op[0].opcode, 0);
    if (SK_ENG_SV(&skred_global_engine).wave_range_start[0] != (int)c1_start || SK_ENG_SV(&skred_global_engine).wave_range_end[0] != (int)c1_end) {
      char msg[128];
      snprintf(msg, sizeof(msg), "realtime execute '1 VC': expected %u..%u, got %d..%d",
               c1_start, c1_end, SK_ENG_SV(&skred_global_engine).wave_range_start[0], SK_ENG_SV(&skred_global_engine).wave_range_end[0]);
      fail(test, msg);
    }
  }

  skode_free(&ctx);
  wave_free();
  synth_free();
}

static void test_ksynth_cues_metadata_output(void) {
  const char *test = "ksynth cues metadata output";
  skode_t ctx = SKODE_EMPTY();
  synth_init(8);
  wave_table_init(0);
  voice_init();
  skode_init(&ctx);

  /* Test 1: CUES vector defined in Ksynth */
  consume(test, &ctx, "[CUES: 50 150 250; 300#!1] ks kw>");
  consume(test, &ctx, "k>w308");
  if (!SK_ENG_SW(&skred_global_engine).num_cues || SK_ENG_SW(&skred_global_engine).num_cues[308] != 3) {
    fail(test, "wave 308 expected 3 cues from CUES vector");
  } else {
    if (SK_ENG_SW(&skred_global_engine).cues[308][0].start != 50 || SK_ENG_SW(&skred_global_engine).cues[308][1].start != 150 || SK_ENG_SW(&skred_global_engine).cues[308][2].start != 250) {
      fail(test, "wave 308 cue start points mismatch");
    }
  }

  /* Test 2: META string with cues:start..end (clearing previous CUES variable) */
  consume(test, &ctx, "[CUES: 0#0; META: \"cues:10..40,100..200\"; 300#!1] ks kw>");
  consume(test, &ctx, "k>w309");
  if (!SK_ENG_SW(&skred_global_engine).num_cues || SK_ENG_SW(&skred_global_engine).num_cues[309] != 2) {
    fail(test, "wave 309 expected 2 cues from META cues string");
  } else {
    if (SK_ENG_SW(&skred_global_engine).cues[309][0].start != 10 || SK_ENG_SW(&skred_global_engine).cues[309][0].end != 40 ||
        SK_ENG_SW(&skred_global_engine).cues[309][1].start != 100 || SK_ENG_SW(&skred_global_engine).cues[309][1].end != 200) {
      fail(test, "wave 309 cue start/end ranges mismatch");
    }
  }

  skode_free(&ctx);
  wave_free();
  synth_free();
}
#endif

int main(void) {
  test_owned_eval_result();
  test_ksynth_string_interpolation_and_metadata();
  test_generic_vector_binding();
#ifdef SKRED_TEST_KSYNTH
  test_skode_context_isolation();
  test_skode_wave_round_trip();
  test_ksynth_sample_rate_binding_and_scaling();
  test_runtime_dwg_wavetable_initialization();
  test_runtime_esq1_wavetable_initialization();
  test_runtime_drum_wavetable_initialization();
  test_metadata_wave_installation_osc_and_sample();
  test_tts_word_markers_and_cues();
  test_voice_cue_opcode();
  test_ksynth_cues_metadata_output();
#endif

  if (failures) {
    fprintf(stderr, "%d Ksynth bridge test failure(s)\n", failures);
    return 1;
  }
  printf("Ksynth bridge tests passed\n");
  return 0;
}
