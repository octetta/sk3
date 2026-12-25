#include "skred_bundle.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

int main(void) {
    uint8_t buf[4096];
    skred_bundle_writer_t w;
    skred_bundle_writer_init(&w, buf, sizeof(buf));

    /* Write initial DSP setup */
    skred_bundle_write_init_op(&w, 0, SYNTH_OP_FILTER_FREQ, 1800.0f);
    skred_bundle_write_init_op(&w, 0, SYNTH_OP_FILTER_RES, 0.35f);

    /* Write 2-step pattern 0: alternating 220 Hz and 330 Hz */
    const skb_op_t step0_ops[] = {
        { 0, SYNTH_OP_PITCH, 220.0f },
        { 0, SYNTH_OP_AMP, -6.0f },
        { 0, SYNTH_OP_TRIGGER, 1.0f },
    };
    const skb_op_t step1_ops[] = {
        { 0, SYNTH_OP_PITCH, 330.0f },
        { 0, SYNTH_OP_AMP, -6.0f },
        { 0, SYNTH_OP_TRIGGER, 1.0f },
    };
    const skb_step_desc_t steps[2] = {
        { 3, step0_ops },
        { 3, step1_ops },
    };
    skred_bundle_write_pattern(&w, 0, 1, 2, 1, "Bass Pulse", steps);

    /* Write scene 0 -> pattern 0 */
    const int16_t sc0[SCENE_LANES] = { 0, -1, -1, -1, -1, -1, -1, -1 };
    skred_bundle_write_scene(&w, 0, sc0, 0, -1, "Intro");
    skred_bundle_write_transport(&w, 120.0f, -3.0f, 0);

    size_t bundle_sz = skred_bundle_writer_size(&w);
    if (bundle_sz == 0) {
        fprintf(stderr, "FAIL: bundle writer overflow\n");
        return 1;
    }

    skred_dsp_config_t dsp_cfg = {
        .sample_rate = 48000.0,
        .max_voices = 8,
        .max_waves = 16,
        .event_sink = NULL,
    };
    skred_dsp_t *dsp = skred_dsp_create(&dsp_cfg);
    skred_bundle_player_t *player = skred_bundle_player_create(dsp);
    if (!dsp || !player) {
        fprintf(stderr, "FAIL: dsp/player create\n");
        return 1;
    }

    skred_clock_callbacks_t cbs = {
        .user = player,
        .exec_step = skred_bundle_exec_step,
        .pull_stream = NULL,
        .event_sink = NULL,
    };
    skred_clock_t *clk = skred_clock_create(48000.0, &cbs);
    if (!clk) {
        fprintf(stderr, "FAIL: clock create\n");
        return 1;
    }

    if (skred_bundle_load(player, buf, bundle_sz) != 0) {
        fprintf(stderr, "FAIL: skred_bundle_load\n");
        return 1;
    }
    if (seq_scene_active_get() != 0 || strcmp(seq_text[0], "Bass Pulse") != 0) {
        fprintf(stderr, "FAIL: scene/pattern metadata mismatch\n");
        return 1;
    }

    float out[4800 * 2];
    double sum_sq = 0.0;
    for (int b = 0; b < 4; b++) {
        memset(out, 0, sizeof(out));
        skred_clock_process_block(clk, dsp, out, NULL, 4800, 2, 0);
        for (int i = 0; i < 4800 * 2; i++) sum_sq += (double)out[i] * (double)out[i];
    }
    float rms = (float)sqrt(sum_sq / (double)(4 * 4800 * 2));
    if (rms < 0.01f) {
        fprintf(stderr, "FAIL: silent bundle render (rms=%f)\n", rms);
        return 1;
    }

    skred_clock_destroy(clk);
    skred_bundle_player_destroy(player);
    skred_dsp_destroy(dsp);
    printf("bundle_player_tests passed (bundle=%zu bytes, rms=%.4f)\n", bundle_sz, rms);
    return 0;
}
