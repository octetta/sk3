#include "skred_bundle.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int run_skb_file(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) { fprintf(stderr, "FAIL: cannot open %s\n", path); return 1; }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *buf = (uint8_t *)malloc((size_t)sz);
    if (!buf || fread(buf, 1, (size_t)sz, f) != (size_t)sz) {
        fclose(f); free(buf); return 1;
    }
    fclose(f);

    skred_dsp_config_t dsp_cfg = { .sample_rate = 48000.0, .max_voices = 256, .max_waves = 0 };
    skred_dsp_t *dsp = skred_dsp_create(&dsp_cfg);
    skred_bundle_player_t *player = skred_bundle_player_create(dsp);
    skred_clock_callbacks_t cbs = { .user = player, .exec_step = skred_bundle_exec_step };
    skred_clock_t *clk = skred_clock_create(48000.0, &cbs);
    if (!dsp || !player || !clk || skred_bundle_load(player, buf, (size_t)sz) != 0) {
        fprintf(stderr, "FAIL: load %s\n", path);
        return 1;
    }
    float out[4800 * 2];
    double sum_sq = 0.0;
    for (int b = 0; b < 10; b++) {
        memset(out, 0, sizeof(out));
        skred_clock_process_block(clk, dsp, out, NULL, 4800, 2, 0);
        for (int i = 0; i < 4800 * 2; i++) sum_sq += (double)out[i] * (double)out[i];
    }
    float rms = (float)sqrt(sum_sq / (double)(10 * 4800 * 2));
    printf("SKB1 [%s] (%ld bytes): scene=%d p0_len=%d p4_len=%d p4_state=%d rms=%.4f\n",
           path, sz, seq_scene_active_get(), skred_global_seq.pattern_length[0], skred_global_seq.pattern_length[4], skred_global_seq.state[4], rms);
    skred_clock_destroy(clk);
    skred_bundle_player_destroy(player);
    skred_dsp_destroy(dsp);
    free(buf);
    return rms > 0.001f ? 0 : 1;
}

int main(int argc, char **argv) {
    if (argc >= 2) return run_skb_file(argv[1]);
    uint8_t buf[32768];
    skred_bundle_writer_t w;
    skred_bundle_writer_init(&w, buf, sizeof(buf));

    /* 1. Synthesize a 1024-sample procedural kick drum waveform into slot 100 */
    float kick_pcm[1024];
    for (int i = 0; i < 1024; i++) {
        float t = (float)i / 48000.0f;
        float freq = 180.0f * expf(-t * 95.0f) + 48.0f;
        float env = expf(-t * 40.0f);
        kick_pcm[i] = sinf(2.0f * 3.14159265f * freq * t) * env;
    }
    skred_bundle_write_wave(&w, 100, 1, 48000, 1024, kick_pcm);

    /* 2. Voice 0: Drum kick; Voice 1: Resonant acid synth */
    skb_voice_patch_t v_kick = {
        .voice = 0, .wave_slot = 100, .one_shot = 1,
        .link_voice = -1, .fm_mod_osc = -1, .am_mod_osc = -1, .cz_mod_osc = -1,
        .link_midi = {-1,-1,-1,-1,-1,-1,-1,-1},
        .link_velo = {-1,-1,-1,-1,-1,-1,-1,-1},
        .link_sync = {-1,-1,-1,-1,-1,-1,-1,-1},
        .ring_osc = -1,
        .attack = 0.001f, .decay = 0.12f, .sustain = 0.0f, .release = 0.02f,
        .pan = 0.0f, .delay_send = 0.15f, .reverb_send = 0.20f, .record_track = 1,
    };
    skb_voice_patch_t v_acid = {
        .voice = 1, .wave_slot = 2, .one_shot = 0, .filter_mode = 1,
        .link_voice = -1, .fm_mod_osc = -1, .am_mod_osc = -1, .cz_mod_osc = -1,
        .link_midi = {-1,-1,-1,-1,-1,-1,-1,-1},
        .link_velo = {-1,-1,-1,-1,-1,-1,-1,-1},
        .link_sync = {-1,-1,-1,-1,-1,-1,-1,-1},
        .ring_osc = -1,
        .attack = 0.002f, .decay = 0.14f, .sustain = 0.25f, .release = 0.06f,
        .filter_freq = 1400.0f, .filter_res = 0.65f, .filter_drive = 1.2f,
        .pan = -0.15f, .delay_send = 0.35f, .chorus_send = 0.25f, .reverb_send = 0.18f,
        .record_track = 1,
    };
    skred_bundle_write_voice_patch(&w, &v_kick);
    skred_bundle_write_voice_patch(&w, &v_acid);

    /* 3. Global Chorus, Reverb, Limiter, and Tempo-Synced Delay */
    const skb_delay_bus_t d0 = {
        .bus = 0, .coarse = 0, .fine = 0, .feedback = 5, .mod_freq = 0, .mod_depth = 0,
        .level = 10, .damping = 4, .hp = 2, .pingpong = 1, .freeze = 0,
        .sync_bpm = 124.0f, .sync_div = 0.75f,
    };
    const skb_fx_t fx = {
        .chorus_on = 1, .reverb_on = 1, .limiter_on = 1,
        .chorus_rate = 0.5f, .chorus_depth = 1.5f, .chorus_level = 0.4f, .chorus_feedback = 0.05f,
        .reverb_type = 2, .reverb_level = 0.30f, .reverb_damp = 0.25f, .reverb_room = 0.50f,
        .limiter_ceiling_db = -1.0f,
        .delay_count = 1, .delays = &d0,
    };
    skred_bundle_write_fx(&w, &fx);

    /* 4. 2-step Drum + Synth Groove */
    const skb_op_t step0_ops[] = {
        { 0, SYNTH_OP_AMP, -1.0f },
        { 0, SYNTH_OP_TRIGGER, 1.0f },
        { 1, SYNTH_OP_PITCH, 110.0f },
        { 1, SYNTH_OP_AMP, -4.0f },
        { 1, SYNTH_OP_TRIGGER, 1.0f },
    };
    const skb_op_t step1_ops[] = {
        { 1, SYNTH_OP_PITCH, 165.0f },
        { 1, SYNTH_OP_AMP, -5.0f },
        { 1, SYNTH_OP_TRIGGER, 0.9f },
    };
    const skb_step_desc_t steps[2] = {
        { 5, step0_ops },
        { 3, step1_ops },
    };
    skred_bundle_write_pattern(&w, 0, 1, 2, 1, "Drum + Acid", steps);

    const int16_t sc0[SCENE_LANES] = { 0, -1, -1, -1, -1, -1, -1, -1 };
    skred_bundle_write_scene(&w, 0, sc0, 0, -1, "808 Acid");
    skred_bundle_write_transport(&w, 124.0f, -3.0f, 0);

    size_t bundle_sz = skred_bundle_writer_size(&w);
    if (bundle_sz == 0) {
        fprintf(stderr, "FAIL: bundle writer overflow\n");
        return 1;
    }

    skred_dsp_config_t dsp_cfg = {
        .sample_rate = 48000.0,
        .max_voices = 8,
        .max_waves = 128,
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
    if (seq_scene_active_get() != 0 || strcmp(skred_clock_seq(clk)->text[0], "Drum + Acid") != 0) {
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
        fprintf(stderr, "FAIL: silent drum+synth bundle render (rms=%f)\n", rms);
        return 1;
    }

    skred_clock_destroy(clk);
    skred_bundle_player_destroy(player);
    skred_dsp_destroy(dsp);
    printf("bundle_player_tests passed (bundle=%zu bytes, rms=%.4f)\n", bundle_sz, rms);
    return 0;
}
