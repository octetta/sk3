#include "skred_clock.h"
#include "seq.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    skred_dsp_t *dsp;
    int step_callbacks;
    int pattern_events;
    int last_step;
} clock_test_ctx_t;

static void test_step_exec(void *user, int pattern, int step, const event_program_t *program) {
    (void)pattern;
    (void)program;
    clock_test_ctx_t *ctx = (clock_test_ctx_t *)user;
    ctx->step_callbacks++;
    ctx->last_step = step;
    /* Alternate pitch every step directly on the DSP kernel */
    float hz = (step % 2 == 0) ? 220.0f : 330.0f;
    skred_dsp_exec_op(ctx->dsp, 0, SYNTH_OP_PITCH, hz);
    skred_dsp_exec_op(ctx->dsp, 0, SYNTH_OP_AMP, -6.0f);
    skred_dsp_exec_op(ctx->dsp, 0, SYNTH_OP_TRIGGER, 1.0f);
}

static void test_pattern_event(void *user, uint32_t type, uint64_t sample, int pattern, int step) {
    (void)type;
    (void)sample;
    (void)pattern;
    (void)step;
    clock_test_ctx_t *ctx = (clock_test_ctx_t *)user;
    ctx->pattern_events++;
}

int main(void) {
    skred_dsp_config_t dsp_cfg = {
        .sample_rate = 48000.0,
        .max_voices = 8,
        .max_waves = 16,
        .event_sink = NULL,
    };
    skred_dsp_t *dsp = skred_dsp_create(&dsp_cfg);
    if (!dsp) {
        fprintf(stderr, "FAIL: skred_dsp_create returned NULL\n");
        return 1;
    }

    clock_test_ctx_t ctx = {
        .dsp = dsp,
        .step_callbacks = 0,
        .pattern_events = 0,
        .last_step = -1,
    };
    skred_event_sink_t sink = {
        .user = &ctx,
        .pattern_event = test_pattern_event,
    };
    skred_clock_callbacks_t cbs = {
        .user = &ctx,
        .exec_step = test_step_exec,
        .pull_stream = NULL,
        .event_sink = &sink,
    };

    skred_clock_t *clk = skred_clock_create(48000.0, &cbs);
    if (!clk) {
        fprintf(stderr, "FAIL: skred_clock_create returned NULL\n");
        return 1;
    }

    /* Populate a 4-step pattern 0 and start it without Skode or api.c */
    for (int s = 0; s < 4; s++) {
        seq_step_set(0, s, "step", NULL);
    }
    seq_modulo_set(0, 1);
    seq_pattern_length_set(0, 4);
    seq_control_events_set(0, 1);
    seq_state_set(0, SEQ_RUNNING);

    float out[4800 * 2];
    double sum_sq = 0.0;
    /* Render 0.5 seconds (24000 frames) in 256-frame blocks; at 120 BPM/16th = 6000 samples/step -> ~4 steps */
    for (int blk = 0; blk < 5; blk++) {
        memset(out, 0, sizeof(out));
        skred_clock_process_block(clk, dsp, out, NULL, 4800, 2, 0);
        for (int i = 0; i < 4800 * 2; i++) {
            sum_sq += (double)out[i] * (double)out[i];
        }
    }

    float rms = (float)sqrt(sum_sq / (double)(5 * 4800 * 2));
    if (ctx.step_callbacks < 4 || ctx.pattern_events < 4 || rms < 0.01f) {
        fprintf(stderr, "FAIL: clock_kernel_tests (steps=%d, evts=%d, rms=%f)\n",
                ctx.step_callbacks, ctx.pattern_events, rms);
        return 1;
    }
    if (skred_clock_sample_now(clk) != 24000) {
        fprintf(stderr, "FAIL: sample clock mismatch (%llu)\n",
                (unsigned long long)skred_clock_sample_now(clk));
        return 1;
    }

    skred_clock_destroy(clk);
    skred_dsp_destroy(dsp);

    /* Multi-instance clock isolation check: 120 BPM vs 240 BPM */
    skred_dsp_t *dsp_a = skred_dsp_create(&dsp_cfg);
    skred_dsp_t *dsp_b = skred_dsp_create(&dsp_cfg);
    clock_test_ctx_t ctx_a = { .dsp = dsp_a, .last_step = -1 };
    clock_test_ctx_t ctx_b = { .dsp = dsp_b, .last_step = -1 };
    skred_clock_callbacks_t cbs_a = { .user = &ctx_a, .exec_step = test_step_exec };
    skred_clock_callbacks_t cbs_b = { .user = &ctx_b, .exec_step = test_step_exec };

    skred_clock_t *clk_a = skred_clock_create(48000.0, &cbs_a);
    skred_clock_t *clk_b = skred_clock_create(48000.0, &cbs_b);
    if (!dsp_a || !dsp_b || !clk_a || !clk_b) {
        fprintf(stderr, "FAIL: multi-instance clock creation failed\n");
        return 1;
    }

    event_program_t empty_prog = { .count = 0 };

    skred_clock_bind(clk_a);
    tempo_set(120.0f);
    if (seq_step_set(0, 0, "clk_a", &empty_prog) != 0) {
        fprintf(stderr, "FAIL: clk_a seq_step_set failed\n");
        return 1;
    }
    seq_modulo_set(0, 1);
    seq_pattern_length_set(0, 4);
    seq_state_set(0, SEQ_RUNNING);

    skred_clock_bind(clk_b);
    tempo_set(240.0f);
    if (seq_step_set(0, 0, "clk_b", &empty_prog) != 0) {
        fprintf(stderr, "FAIL: clk_b seq_step_set failed\n");
        return 1;
    }
    seq_modulo_set(0, 1);
    seq_pattern_length_set(0, 4);
    seq_state_set(0, SEQ_RUNNING);

    skred_clock_bind(clk_a);
    if (strcmp(seq_step_source(0, 0), "clk_a") != 0) {
        fprintf(stderr, "FAIL: clk_a pattern storage overwritten by clk_b\n");
        return 1;
    }
    skred_clock_bind(clk_b);
    if (strcmp(seq_step_source(0, 0), "clk_b") != 0) {
        fprintf(stderr, "FAIL: clk_b pattern storage mismatch\n");
        return 1;
    }

    for (int blk = 0; blk < 5; blk++) {
        memset(out, 0, sizeof(out));
        skred_clock_process_block(clk_a, dsp_a, out, NULL, 4800, 2, 0);
        memset(out, 0, sizeof(out));
        skred_clock_process_block(clk_b, dsp_b, out, NULL, 4800, 2, 0);
    }

    if (ctx_a.step_callbacks < 4 || ctx_b.step_callbacks < 8 ||
        ctx_b.step_callbacks <= ctx_a.step_callbacks + 2) {
        fprintf(stderr, "FAIL: multi-instance clocks did not isolate tempo (a=%d, b=%d)\n",
                ctx_a.step_callbacks, ctx_b.step_callbacks);
        return 1;
    }
    if (skred_clock_sample_now(clk_a) != 24000 || skred_clock_sample_now(clk_b) != 24000) {
        fprintf(stderr, "FAIL: multi-instance sample clock mismatch\n");
        return 1;
    }

    skred_clock_destroy(clk_b);
    skred_clock_destroy(clk_a);
    skred_dsp_destroy(dsp_b);
    skred_dsp_destroy(dsp_a);

    printf("clock_kernel_tests passed (steps=%d, evts=%d, rms=%.4f, samples=24000, multi=(%d vs %d))\n",
           ctx.step_callbacks, ctx.pattern_events, rms,
           ctx_a.step_callbacks, ctx_b.step_callbacks);
    return 0;
}
