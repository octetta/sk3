#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <assert.h>
#include "api.h"
#include "synth.h"
#include "synth-state.h"
#include "synth-ops.h"
#include "automation-runtime.h"

static int g_pass = 0;

#define TEST_ASSERT(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
        exit(1); \
    } else { \
        g_pass++; \
    } \
} while (0)

int main(void) {
    printf("Starting Shared Synth Operations (synth_op_*) Test Suite...\n");

    /* -------------------------------------------------------------
     * TEST 1: DESCRIPTOR AND METADATA AUDIT
     * ------------------------------------------------------------- */
    printf("  [1] Verifying operation descriptors and IDs...\n");
    for (int i = 0; i < SYNTH_OP_COUNT; i++) {
        const synth_op_desc_t *desc = synth_op_descriptor((synth_op_id_t)i);
        TEST_ASSERT(desc != NULL, "Descriptor exists");
        TEST_ASSERT(desc->op_id == (uint8_t)i, "Descriptor op_id matches index");
        TEST_ASSERT(desc->name != NULL && strlen(desc->name) > 0, "Descriptor name valid");
        TEST_ASSERT(desc->min_val < desc->max_val, "min_val < max_val");
        TEST_ASSERT(desc->default_val >= desc->min_val && desc->default_val <= desc->max_val, "default in range");
        TEST_ASSERT(desc->dest_mask == (1U << i), "dest_mask is exact power of 2");
        TEST_ASSERT(synth_op_id_valid((uint8_t)i), "synth_op_id_valid true for valid ID");
    }
    TEST_ASSERT(!synth_op_id_valid(SYNTH_OP_COUNT), "synth_op_id_valid false for out of bounds");
    TEST_ASSERT(synth_op_descriptor((synth_op_id_t)-1) == NULL, "NULL for negative ID");
    TEST_ASSERT(synth_op_descriptor((synth_op_id_t)SYNTH_OP_COUNT) == NULL, "NULL for overflow ID");

    /* -------------------------------------------------------------
     * TEST 2: ENGINE STARTUP
     * ------------------------------------------------------------- */
    printf("  [2] Starting headless audio engine (16 voices, 48kHz)...\n");
    int r = skred_start_headless(16, 48000);
    TEST_ASSERT(r == 0, "Headless engine started");

    /* -------------------------------------------------------------
     * TEST 3: BOUNDS, CLAMPING & NAN GUARDS FOR DIRECT OPERATIONS
     * ------------------------------------------------------------- */
    printf("  [3] Testing direct operations (pitch, amp, filter, pan, pwm, cz, trigger, release)...\n");

    // Invalid voice checks:
    TEST_ASSERT(synth_op_pitch(-1, 440.0f) == -1, "pitch rejects voice -1");
    TEST_ASSERT(synth_op_pitch(16, 440.0f) == -1, "pitch rejects voice 16 (max 16)");
    TEST_ASSERT(synth_op_pitch(0, NAN) == -1, "pitch rejects NaN");
    TEST_ASSERT(synth_op_pitch(0, INFINITY) == -1, "pitch rejects Infinity");

    // Pitch execution and clamping:
    TEST_ASSERT(synth_op_pitch(0, 440.0f) == 0, "pitch 440Hz valid");
    TEST_ASSERT(fabsf(SK_ENG_SV(&skred_global_engine).freq[0] - 440.0f) < 1e-2f, "SK_ENG_SV(&skred_global_engine).freq[0] updated to 440Hz");
    TEST_ASSERT(synth_op_pitch(0, -10.0f) == 0, "pitch clamps negative to 0.0");
    TEST_ASSERT(SK_ENG_SV(&skred_global_engine).freq[0] == 0.0f, "SK_ENG_SV(&skred_global_engine).freq[0] clamped to 0.0");
    TEST_ASSERT(synth_op_pitch(0, 30000.0f) == 0, "pitch clamps >24kHz to 24kHz");
    TEST_ASSERT(fabsf(SK_ENG_SV(&skred_global_engine).freq[0] - 24000.0f) < 1e-2f, "SK_ENG_SV(&skred_global_engine).freq[0] clamped to 24kHz");

    // Amp execution (dB) and clamping:
    TEST_ASSERT(synth_op_amp(0, -6.0f) == 0, "amp -6dB valid");
    TEST_ASSERT(fabsf(SK_ENG_SV(&skred_global_engine).user_amp[0] - (-6.0f)) < 1e-4f, "SK_ENG_SV(&skred_global_engine).user_amp[0] updated");
    TEST_ASSERT(synth_op_amp(0, -120.0f) == 0, "amp clamps <-90dB to -90dB");
    TEST_ASSERT(SK_ENG_SV(&skred_global_engine).user_amp[0] == -90.0f, "SK_ENG_SV(&skred_global_engine).user_amp[0] clamped to -90dB");
    TEST_ASSERT(synth_op_amp(0, 50.0f) == 0, "amp clamps >24dB to 24dB");
    TEST_ASSERT(SK_ENG_SV(&skred_global_engine).user_amp[0] == 24.0f, "SK_ENG_SV(&skred_global_engine).user_amp[0] clamped to 24dB");

    // Filter frequency & resonance:
    TEST_ASSERT(synth_op_filter_freq(0, 1200.0f) == 0, "filter_freq 1200Hz valid");
    TEST_ASSERT(fabsf(SK_ENG_SV(&skred_global_engine).filter_freq[0] - 1200.0f) < 1e-2f, "SK_ENG_SV(&skred_global_engine).filter_freq[0] updated");
    TEST_ASSERT(synth_op_filter_freq(0, 2.0f) == 0, "filter_freq clamps <10Hz to 10Hz");
    TEST_ASSERT(fabsf(SK_ENG_SV(&skred_global_engine).filter_freq[0] - 10.0f) < 1e-2f, "SK_ENG_SV(&skred_global_engine).filter_freq[0] clamped to 10Hz");

    TEST_ASSERT(synth_op_filter_res(0, 2.4f) == 0, "filter_res 2.4 valid");
    TEST_ASSERT(fabsf(SK_ENG_SV(&skred_global_engine).filter_res[0] - 2.4f) < 1e-3f, "SK_ENG_SV(&skred_global_engine).filter_res[0] updated");
    TEST_ASSERT(synth_op_filter_res(0, 25.0f) == 0, "filter_res clamps >20.0 to 20.0");
    TEST_ASSERT(SK_ENG_SV(&skred_global_engine).filter_res[0] == 20.0f, "SK_ENG_SV(&skred_global_engine).filter_res[0] clamped to 20.0");

    // Pan:
    TEST_ASSERT(synth_op_pan(0, -0.5f) == 0, "pan -0.5 valid");
    TEST_ASSERT(fabsf(SK_ENG_SV(&skred_global_engine).pan[0] - (-0.5f)) < 1e-3f, "SK_ENG_SV(&skred_global_engine).pan[0] updated");
    TEST_ASSERT(synth_op_pan(0, -5.0f) == 0, "pan clamps <-1.0 to -1.0");
    TEST_ASSERT(SK_ENG_SV(&skred_global_engine).pan[0] == -1.0f, "SK_ENG_SV(&skred_global_engine).pan[0] clamped to -1.0");

    // PWM:
    TEST_ASSERT(synth_op_pwm(0, 0.25f) == 0, "pwm 0.25 valid");
    TEST_ASSERT(fabsf(SK_ENG_SV(&skred_global_engine).pulse_width[0] - 0.25f) < 1e-3f, "SK_ENG_SV(&skred_global_engine).pulse_width[0] updated");
    TEST_ASSERT(synth_op_pwm(0, 0.001f) == 0, "pwm clamps <0.01 to 0.01");
    TEST_ASSERT(SK_ENG_SV(&skred_global_engine).pulse_width[0] == 0.01f, "SK_ENG_SV(&skred_global_engine).pulse_width[0] clamped to 0.01");

    // CZ Distortion:
    TEST_ASSERT(synth_op_cz_distortion(0, 0.6f) == 0, "cz_distortion 0.6 valid");
    TEST_ASSERT(fabsf(SK_ENG_SV(&skred_global_engine).cz_distortion[0] - 0.6f) < 1e-3f, "SK_ENG_SV(&skred_global_engine).cz_distortion[0] updated");

    // Pitch Bend & Amp Bend:
    TEST_ASSERT(synth_op_pitch_bend(0, 0.5f) == 0, "pitch_bend 0.5 valid");
    TEST_ASSERT(fabsf(SK_ENG_SV(&skred_global_engine).freq_bend[0] - 0.5f) < 1e-3f, "SK_ENG_SV(&skred_global_engine).freq_bend[0] updated");
    TEST_ASSERT(synth_op_pitch_bend(0, -2.5f) == 0, "pitch_bend clamps <-1.0");
    TEST_ASSERT(SK_ENG_SV(&skred_global_engine).freq_bend[0] == -1.0f, "SK_ENG_SV(&skred_global_engine).freq_bend[0] clamped to -1.0");

    TEST_ASSERT(synth_op_amp_bend(0, -0.25f) == 0, "amp_bend -0.25 valid");
    TEST_ASSERT(fabsf(SK_ENG_SV(&skred_global_engine).amp_bend[0] - (-0.25f)) < 1e-3f, "SK_ENG_SV(&skred_global_engine).amp_bend[0] updated");
    TEST_ASSERT(synth_op_amp_bend(0, 3.0f) == 0, "amp_bend clamps >1.0");
    TEST_ASSERT(SK_ENG_SV(&skred_global_engine).amp_bend[0] == 1.0f, "SK_ENG_SV(&skred_global_engine).amp_bend[0] clamped to 1.0");

    // Trigger & Release:
    envelope_set(0, 0.01f, 0.1f, 0.5f, 0.1f);
    TEST_ASSERT(synth_op_trigger(0, 0.9f) == 0, "trigger 0.9 valid");
    TEST_ASSERT(auto_voice_has_active_lanes(0), "amp envelope is active");
    TEST_ASSERT(synth_op_release(0) == 0, "release valid");

    /* -------------------------------------------------------------
     * TEST 4: GENERIC DISPATCH (synth_op_execute)
     * ------------------------------------------------------------- */
    printf("  [4] Testing generic dispatch (synth_op_execute)...\n");
    TEST_ASSERT(synth_op_execute(1, SYNTH_OP_PITCH, 523.25f) == 0, "execute pitch");
    TEST_ASSERT(fabsf(SK_ENG_SV(&skred_global_engine).freq[1] - 523.25f) < 1e-2f, "SK_ENG_SV(&skred_global_engine).freq[1] updated via execute");

    TEST_ASSERT(synth_op_execute(1, SYNTH_OP_AMP, -12.0f) == 0, "execute amp");
    TEST_ASSERT(fabsf(SK_ENG_SV(&skred_global_engine).user_amp[1] - (-12.0f)) < 1e-4f, "SK_ENG_SV(&skred_global_engine).user_amp[1] updated via execute");

    TEST_ASSERT(synth_op_noise_mix(0, 0.45f) == 0, "noise_mix 0.45 valid");
    TEST_ASSERT(fabsf(SK_ENG_SV(&skred_global_engine).noise_mix[0] - 0.45f) < 1e-4f, "SK_ENG_SV(&skred_global_engine).noise_mix[0] updated");
    TEST_ASSERT(synth_op_execute(0, SYNTH_OP_NOISE_MIX, 0.85f) == 0, "execute noise_mix");
    TEST_ASSERT(fabsf(SK_ENG_SV(&skred_global_engine).noise_mix[0] - 0.85f) < 1e-4f, "SK_ENG_SV(&skred_global_engine).noise_mix[0] updated via execute");
    TEST_ASSERT(synth_op_noise_mix(0, 2.5f) == 0, "noise_mix clamps >1.0");
    TEST_ASSERT(SK_ENG_SV(&skred_global_engine).noise_mix[0] == 1.0f, "SK_ENG_SV(&skred_global_engine).noise_mix[0] clamped to 1.0");

    TEST_ASSERT(synth_op_execute(1, (synth_op_id_t)99, 1.0f) == -1, "execute rejects invalid op_id");
    TEST_ASSERT(synth_op_execute(-1, SYNTH_OP_PITCH, 440.0f) == -1, "execute rejects negative voice");

    /* -------------------------------------------------------------
     * TEST 5: CLEAN TEARDOWN
     * ------------------------------------------------------------- */
    printf("  [5] Tearing down engine...\n");
    skred_stop();

    printf("\nAll %d shared synth operations tests passed successfully!\n", g_pass);
    return 0;
}
