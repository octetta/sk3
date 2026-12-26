#include "skred_dsp.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    int triggers;
    int releases;
} test_sink_stats_t;

static void on_voice_event(void *user, uint32_t type, uint64_t sample, int voice) {
    (void)sample;
    (void)voice;
    test_sink_stats_t *st = (test_sink_stats_t *)user;
    if (type == SKRED_CONTROL_EVENT_VOICE_TRIGGER) st->triggers++;
    else if (type == SKRED_CONTROL_EVENT_VOICE_RELEASE) st->releases++;
}

static float rms_stereo(const float *buf, int frames) {
    double sum = 0.0;
    for (int i = 0; i < frames * 2; i++) {
        sum += (double)buf[i] * (double)buf[i];
    }
    return (float)sqrt(sum / (double)(frames * 2));
}

int main(void) {
    test_sink_stats_t stats = {0, 0};
    skred_event_sink_t sink = {
        .user = &stats,
        .voice_event = on_voice_event,
    };

    skred_dsp_config_t cfg = {
        .sample_rate = 48000.0,
        .max_voices = 8,
        .max_waves = 16,
        .event_sink = &sink,
    };

    skred_dsp_t *dsp_a = skred_dsp_create(&cfg);
    skred_dsp_t *dsp_b = skred_dsp_create(&cfg);
    if (!dsp_a || !dsp_b) {
        fprintf(stderr, "FAIL: skred_dsp_create returned NULL\n");
        return 1;
    }

    /* Configure two independent instances at different pitches */
    skred_dsp_exec_op(dsp_a, 0, SYNTH_OP_PITCH, 220.0f);
    skred_dsp_exec_op(dsp_a, 0, SYNTH_OP_AMP, -6.0f);
    skred_dsp_exec_op(dsp_a, 0, SYNTH_OP_TRIGGER, 1.0f);

    skred_dsp_exec_op(dsp_b, 0, SYNTH_OP_PITCH, 440.0f);
    skred_dsp_exec_op(dsp_b, 0, SYNTH_OP_AMP, -6.0f);
    skred_dsp_exec_op(dsp_b, 0, SYNTH_OP_TRIGGER, 1.0f);

    float out_a[512 * 2];
    float out_b[512 * 2];
    memset(out_a, 0, sizeof(out_a));
    memset(out_b, 0, sizeof(out_b));

    skred_dsp_render(dsp_a, out_a, NULL, 512, 2, 0);
    skred_dsp_render(dsp_b, out_b, NULL, 512, 2, 0);

    float rms_a = rms_stereo(out_a, 512);
    float rms_b = rms_stereo(out_b, 512);
    if (rms_a < 0.01f || rms_b < 0.01f) {
        fprintf(stderr, "FAIL: expected audible render (rms_a=%f, rms_b=%f)\n", rms_a, rms_b);
        return 1;
    }

    double diff = 0.0;
    for (int i = 0; i < 512 * 2; i++) {
        diff += fabs((double)out_a[i] - (double)out_b[i]);
    }
    if (diff < 1.0) {
        fprintf(stderr, "FAIL: two instances rendered identical output (diff=%f)\n", diff);
        return 1;
    }

    skred_dsp_exec_op(dsp_a, 0, SYNTH_OP_TRIGGER, 0.0f);
    if (stats.triggers < 2 || stats.releases < 1) {
        fprintf(stderr, "FAIL: event sink missed lifecycle events (t=%d, r=%d)\n",
                stats.triggers, stats.releases);
        return 1;
    }

    /* Deterministic bit-exact comparison on fresh instance */
    skred_dsp_t *dsp_c = skred_dsp_create(&cfg);
    skred_dsp_exec_op(dsp_c, 0, SYNTH_OP_PITCH, 220.0f);
    skred_dsp_exec_op(dsp_c, 0, SYNTH_OP_AMP, -6.0f);
    skred_dsp_exec_op(dsp_c, 0, SYNTH_OP_TRIGGER, 1.0f);
    float out_c[512 * 2];
    memset(out_c, 0, sizeof(out_c));
    skred_dsp_render(dsp_c, out_c, NULL, 512, 2, 0);
    if (memcmp(out_a, out_c, sizeof(out_a)) != 0) {
        fprintf(stderr, "FAIL: non-deterministic render between identical instances\n");
        return 1;
    }

    /* Granular RT ops check */
    if (skred_dsp_exec_op(dsp_c, 0, SYNTH_OP_GRAIN_SIZE, 30.0f) != 0 ||
        skred_dsp_exec_op(dsp_c, 0, SYNTH_OP_GRAIN_PITCH, 1.5f) != 0 ||
        skred_dsp_exec_op(dsp_c, 0, SYNTH_OP_GRAIN_TEMPO, 0.5f) != 0 ||
        skred_dsp_exec_op(dsp_c, 0, SYNTH_OP_GRAIN_JITTER, 15.0f) != 0) {
        fprintf(stderr, "FAIL: granular synth_op_execute failed\n");
        return 1;
    }
    skred_dsp_render(dsp_c, out_c, NULL, 512, 2, 0);

    skred_dsp_destroy(dsp_c);
    skred_dsp_destroy(dsp_b);
    skred_dsp_destroy(dsp_a);
    printf("dsp_kernel_tests passed (rms_a=%.4f, rms_b=%.4f, triggers=%d, releases=%d)\n",
           rms_a, rms_b, stats.triggers, stats.releases);
    return 0;
}
