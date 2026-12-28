#include "skred_clock.h"
#include "seq.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * Verify zero dynamic heap allocation on the real-time audio path.
 * Linked with -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=free.
 */

extern void *__real_malloc(size_t size);
extern void *__real_calloc(size_t nmemb, size_t size);
extern void *__real_realloc(void *ptr, size_t size);
extern void  __real_free(void *ptr);

static volatile int g_rt_guard = 0;
static int g_rt_allocs = 0;
static int g_rt_frees = 0;

void *__wrap_malloc(size_t size) {
    if (g_rt_guard) g_rt_allocs++;
    return __real_malloc(size);
}

void *__wrap_calloc(size_t nmemb, size_t size) {
    if (g_rt_guard) g_rt_allocs++;
    return __real_calloc(nmemb, size);
}

void *__wrap_realloc(void *ptr, size_t size) {
    if (g_rt_guard) g_rt_allocs++;
    return __real_realloc(ptr, size);
}

void __wrap_free(void *ptr) {
    if (g_rt_guard && ptr != NULL) g_rt_frees++;
    __real_free(ptr);
}

typedef struct {
    skred_dsp_t *dsp;
    int step_callbacks;
} rt_test_ctx_t;

static void rt_step_exec(void *user, int pattern, int step, const event_program_t *program) {
    (void)pattern;
    (void)program;
    rt_test_ctx_t *ctx = (rt_test_ctx_t *)user;
    ctx->step_callbacks++;
    skred_dsp_exec_op(ctx->dsp, 0, SYNTH_OP_PITCH, (step % 2 == 0) ? 220.0f : 330.0f);
    skred_dsp_exec_op(ctx->dsp, 0, SYNTH_OP_AMP, -6.0f);
    skred_dsp_exec_op(ctx->dsp, 0, SYNTH_OP_TRIGGER, 1.0f);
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

    rt_test_ctx_t ctx = { .dsp = dsp, .step_callbacks = 0 };
    skred_clock_callbacks_t cbs = {
        .user = &ctx,
        .exec_step = rt_step_exec,
        .pull_stream = NULL,
        .event_sink = NULL,
    };
    skred_clock_t *clk = skred_clock_create(48000.0, &cbs);
    if (!clk) {
        fprintf(stderr, "FAIL: skred_clock_create returned NULL\n");
        skred_dsp_destroy(dsp);
        return 1;
    }

    for (int s = 0; s < 4; s++) {
        seq_step_set(0, s, "step", NULL);
    }
    seq_modulo_set(0, 1);
    seq_pattern_length_set(0, 4);
    seq_control_events_set(0, 1);
    seq_state_set(0, SEQ_RUNNING);

    float out[512 * 2];

    /* 48 blocks * 512 frames = 24,576 samples (>4 pattern steps at 120 BPM) */
    g_rt_guard = 1;
    for (int b = 0; b < 48; b++) {
        memset(out, 0, sizeof(out));
        skred_clock_process_block(clk, dsp, out, NULL, 512, 2, 0);
    }
    g_rt_guard = 0;

    if (ctx.step_callbacks < 4) {
        fprintf(stderr, "FAIL: expected >= 4 pattern steps during RT test (got %d)\n",
                ctx.step_callbacks);
        skred_clock_destroy(clk);
        skred_dsp_destroy(dsp);
        return 1;
    }
    if (g_rt_allocs != 0 || g_rt_frees != 0) {
        fprintf(stderr, "FAIL: audio thread performed heap ops (allocs=%d frees=%d)\n",
                g_rt_allocs, g_rt_frees);
        skred_clock_destroy(clk);
        skred_dsp_destroy(dsp);
        return 1;
    }

    skred_clock_destroy(clk);
    skred_dsp_destroy(dsp);
    printf("PASS: rt.zero-alloc-audio-thread (48 blocks, %d steps, 0 allocs, 0 frees)\n",
           ctx.step_callbacks);
    return 0;
}
