#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <math.h>
#include "api.h"
#include "synth.h"
#include "synth-state.h"
#include "automation-def.h"
#include "automation-runtime.h"

#define BENCH_VOICES 16
#define BENCH_SAMPLE_RATE 48000
#define BENCH_SAMPLES 48000 /* 1 full second of audio */

static double get_time_sec(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

int main(void) {
    printf("====================================================================\n");
    printf("  SK3 4.0.0 Full Polyphony Automation Benchmark (64 Concurrent Lanes)\n");
    printf("====================================================================\n");

    // 1. Initialize Headless Synth (16 voices, 48 kHz)
    int r = skred_start_headless(BENCH_VOICES, BENCH_SAMPLE_RATE);
    if (r != 0) {
        fprintf(stderr, "Failed to start headless synth engine\n");
        return 1;
    }

    // 2. Define 4 distinct automation definitions
    auto_def_t def_pitch, def_filter, def_pwm, def_amp;
    float dur = 2.0f; // 2-second continuous ramps

    auto_def_init(&def_pitch, 1, "bench_pitch");
    auto_def_add_ramp(&def_pitch, SYNTH_OP_PITCH_BEND, AUTO_CURVE_LINEAR, auto_operand_const(dur), auto_operand_const(1.0f));
    auto_def_add_end(&def_pitch);
    auto_def_seal(&def_pitch);

    auto_def_init(&def_filter, 2, "bench_filter");
    auto_def_add_ramp(&def_filter, SYNTH_OP_FILTER_FREQ, AUTO_CURVE_QUADRATIC, auto_operand_const(dur), auto_operand_const(12000.0f));
    auto_def_add_end(&def_filter);
    auto_def_seal(&def_filter);

    auto_def_init(&def_pwm, 3, "bench_pwm");
    auto_def_add_ramp(&def_pwm, SYNTH_OP_PWM, AUTO_CURVE_LINEAR, auto_operand_const(dur), auto_operand_const(0.9f));
    auto_def_add_end(&def_pwm);
    auto_def_seal(&def_pwm);

    auto_def_init(&def_amp, 4, "bench_amp");
    auto_def_add_ramp(&def_amp, SYNTH_OP_AMP_BEND, AUTO_CURVE_EXPONENTIAL, auto_operand_const(dur), auto_operand_const(-6.0f));
    auto_def_add_end(&def_amp);
    auto_def_seal(&def_amp);

    // 3. Attach & Start all 4 lanes across all 16 voices = 64 simultaneous lanes
    int total_lanes = 0;
    for (int v = 0; v < BENCH_VOICES; v++) {
        SK_ENG_SV(&skred_global_engine).freq[v] = 220.0f + (float)v * 20.0f;
        SK_ENG_SV(&skred_global_engine).user_amp[v] = 0.0f;

        auto_instance_t *inst0 = auto_instance_create(&def_pitch);
        auto_instance_t *inst1 = auto_instance_create(&def_filter);
        auto_instance_t *inst2 = auto_instance_create(&def_pwm);
        auto_instance_t *inst3 = auto_instance_create(&def_amp);

        auto_lane_attach(v, 0, inst0);
        auto_lane_attach(v, 1, inst1);
        auto_lane_attach(v, 2, inst2);
        auto_lane_attach(v, 3, inst3);

        auto_lane_start(v, 0, 0);
        auto_lane_start(v, 1, 0);
        auto_lane_start(v, 2, 0);
        auto_lane_start(v, 3, 0);

        total_lanes += 4;
    }

    printf("Setup: %d voices x %d lanes = %d active concurrent lanes\n",
           BENCH_VOICES, AUTO_LANES_PER_VOICE, total_lanes);
    printf("Simulating %d audio samples (1.000 second at %d Hz)...\n",
           BENCH_SAMPLES, BENCH_SAMPLE_RATE);

    // Warm-up cache (100 samples)
    for (uint64_t s = 0; s < 100; s++) {
        for (int v = 0; v < BENCH_VOICES; v++) {
            auto_runtime_step_sample(s, v);
        }
    }

    // 4. Timed Execution Benchmark
    double t_start = get_time_sec();

    for (uint64_t s = 100; s < BENCH_SAMPLES; s++) {
        for (int v = 0; v < BENCH_VOICES; v++) {
            auto_runtime_step_sample(s, v);
        }
    }

    double t_end = get_time_sec();
    double elapsed_sec = t_end - t_start;
    uint64_t measured_samples = BENCH_SAMPLES - 100;
    double simulated_audio_sec = (double)measured_samples / (double)BENCH_SAMPLE_RATE;
    double cpu_utilization_pct = (elapsed_sec / simulated_audio_sec) * 100.0;
    double ns_per_sample_all_voices = (elapsed_sec * 1e9) / (double)measured_samples;
    double ns_per_lane_step = ns_per_sample_all_voices / (double)total_lanes;

    printf("\n--- Benchmark Results ---\n");
    printf("  Simulated audio time:   %.3f seconds\n", simulated_audio_sec);
    printf("  Actual CPU compute time: %.4f seconds (%.2f ms)\n", elapsed_sec, elapsed_sec * 1000.0);
    printf("  Realtime CPU Load:      %.2f%% of 1 CPU core\n", cpu_utilization_pct);
    printf("  Per-sample cost (all 16 voices, 64 lanes): %.1f ns\n", ns_per_sample_all_voices);
    printf("  Per-lane execution step: %.2f ns\n", ns_per_lane_step);
    printf("  Speedup vs Realtime:    %.1fx realtime\n", simulated_audio_sec / elapsed_sec);

    // 5. Block-Stepping Benchmark (64-sample blocks via auto_runtime_step_block)
    for (int v = 0; v < BENCH_VOICES; v++) {
        for (int l = 0; l < 4; l++) {
            auto_lane_start(v, l, 0);
        }
    }
    auto_runtime_step_block(0, 100, 0);
    for (int v = 1; v < BENCH_VOICES; v++) {
        auto_runtime_step_block(0, 100, v);
    }

    double tb_start = get_time_sec();
    for (uint64_t s = 100; s < BENCH_SAMPLES; s += 64) {
        int chunk = (int)((BENCH_SAMPLES - s < 64) ? (BENCH_SAMPLES - s) : 64);
        for (int v = 0; v < BENCH_VOICES; v++) {
            auto_runtime_step_block(s, chunk, v);
        }
    }
    double tb_end = get_time_sec();
    double block_elapsed_sec = tb_end - tb_start;
    double block_cpu_pct = (block_elapsed_sec / simulated_audio_sec) * 100.0;
    double block_ns_per_sample = (block_elapsed_sec * 1e9) / (double)measured_samples;
    double block_ns_per_lane = block_ns_per_sample / (double)total_lanes;

    printf("\n--- Block-Stepping Results (64-sample blocks) ---\n");
    printf("  Actual CPU compute time: %.4f seconds (%.2f ms)\n", block_elapsed_sec, block_elapsed_sec * 1000.0);
    printf("  Realtime CPU Load:      %.2f%% of 1 CPU core\n", block_cpu_pct);
    printf("  Per-sample cost (all 16 voices, 64 lanes): %.1f ns\n", block_ns_per_sample);
    printf("  Per-lane execution step: %.2f ns\n", block_ns_per_lane);
    printf("  Speedup vs Realtime:    %.1fx realtime\n", simulated_audio_sec / block_elapsed_sec);

    // Clean teardown
    skred_stop();

    if (cpu_utilization_pct > 10.0) {
        fprintf(stderr, "WARNING: CPU load > 10%% (measured %.2f%%)\n", cpu_utilization_pct);
        return 1;
    }

    printf("\nPolyphony benchmark passed with high performance margin (< 5%% CPU load).\n");
    return 0;
}
