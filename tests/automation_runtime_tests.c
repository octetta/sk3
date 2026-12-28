#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
#if !defined(_WIN32)
#include <pthread.h>
#include <unistd.h>
#endif
#include "automation-def.h"
#include "automation-runtime.h"
#include "synth-state.h"
#include "synth.h"

#define TEST_ASSERT(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "ASSERTION FAILED: %s at %s:%d\n", #cond, __FILE__, __LINE__); \
        return 1; \
    } \
} while(0)

static int test_attach_detach_and_conflict(void) {
    auto_runtime_init(4);

    // Def 1 controls Pitch
    auto_def_t def_pitch;
    auto_def_init(&def_pitch, 1, "pitch_mod");
    auto_def_add_set(&def_pitch, SYNTH_OP_PITCH, (auto_operand_t){.type = AUTO_OPERAND_CONST, .value = 440.0f});
    auto_def_add_end(&def_pitch);
    TEST_ASSERT(auto_def_seal(&def_pitch) == AUTO_OK);

    // Def 2 controls Filter Cutoff
    auto_def_t def_filter;
    auto_def_init(&def_filter, 2, "filter_mod");
    auto_def_add_set(&def_filter, SYNTH_OP_FILTER_FREQ, (auto_operand_t){.type = AUTO_OPERAND_CONST, .value = 1200.0f});
    auto_def_add_end(&def_filter);
    TEST_ASSERT(auto_def_seal(&def_filter) == AUTO_OK);

    // Def 3 also controls Pitch (conflict with Def 1)
    auto_def_t def_pitch_conflict;
    auto_def_init(&def_pitch_conflict, 3, "pitch_conflict");
    auto_def_add_set(&def_pitch_conflict, SYNTH_OP_PITCH, (auto_operand_t){.type = AUTO_OPERAND_CONST, .value = 880.0f});
    auto_def_add_end(&def_pitch_conflict);
    TEST_ASSERT(auto_def_seal(&def_pitch_conflict) == AUTO_OK);

    auto_instance_t *inst1 = auto_instance_create(&def_pitch);
    auto_instance_t *inst2 = auto_instance_create(&def_filter);
    auto_instance_t *inst3 = auto_instance_create(&def_pitch_conflict);
    TEST_ASSERT(inst1 && inst2 && inst3);

    // Attach lane 0 to pitch on voice 0
    TEST_ASSERT(auto_lane_attach(0, 0, inst1) == AUTO_OK);
    TEST_ASSERT(auto_voice_owned_dest_mask(0) == SYNTH_DEST_MASK_PITCH);

    // Attach lane 1 to filter on voice 0
    TEST_ASSERT(auto_lane_attach(0, 1, inst2) == AUTO_OK);
    TEST_ASSERT(auto_voice_owned_dest_mask(0) == (SYNTH_DEST_MASK_PITCH | SYNTH_DEST_MASK_FILTER_FREQ));

    // Try to attach lane 2 to pitch on voice 0 -> Destination conflict!
    TEST_ASSERT(auto_lane_attach(0, 2, inst3) == AUTO_ERR_DEST_CONFLICT);

    // Detach lane 0
    TEST_ASSERT(auto_lane_detach(0, 0) == AUTO_OK);
    TEST_ASSERT(auto_voice_owned_dest_mask(0) == SYNTH_DEST_MASK_FILTER_FREQ);

    // Now attaching lane 2 to pitch should succeed!
    TEST_ASSERT(auto_lane_attach(0, 2, inst3) == AUTO_OK);
    TEST_ASSERT(auto_voice_owned_dest_mask(0) == (SYNTH_DEST_MASK_FILTER_FREQ | SYNTH_DEST_MASK_PITCH));

    auto_runtime_free();
    printf("PASS: test_attach_detach_and_conflict\n");
    return 0;
}

static int test_four_concurrent_lanes_one_voice(void) {
    auto_runtime_init(4);

    // Lane 0: Pitch
    auto_def_t def_pitch;
    auto_def_init(&def_pitch, 1, "lane_pitch");
    auto_def_add_set(&def_pitch, SYNTH_OP_PITCH, (auto_operand_t){.type = AUTO_OPERAND_CONST, .value = 330.0f});
    auto_def_add_end(&def_pitch);
    auto_def_seal(&def_pitch);

    // Lane 1: Filter
    auto_def_t def_filter;
    auto_def_init(&def_filter, 2, "lane_filter");
    auto_def_add_set(&def_filter, SYNTH_OP_FILTER_FREQ, (auto_operand_t){.type = AUTO_OPERAND_CONST, .value = 1500.0f});
    auto_def_add_end(&def_filter);
    auto_def_seal(&def_filter);

    // Lane 2: PWM
    auto_def_t def_pwm;
    auto_def_init(&def_pwm, 3, "lane_pwm");
    auto_def_add_set(&def_pwm, SYNTH_OP_PWM, (auto_operand_t){.type = AUTO_OPERAND_CONST, .value = 0.75f});
    auto_def_add_end(&def_pwm);
    auto_def_seal(&def_pwm);

    // Lane 3: Amp
    auto_def_t def_amp;
    auto_def_init(&def_amp, 4, "lane_amp");
    auto_def_add_set(&def_amp, SYNTH_OP_AMP, (auto_operand_t){.type = AUTO_OPERAND_CONST, .value = -6.0f});
    auto_def_add_end(&def_amp);
    auto_def_seal(&def_amp);

    auto_instance_t *inst0 = auto_instance_create(&def_pitch);
    auto_instance_t *inst1 = auto_instance_create(&def_filter);
    auto_instance_t *inst2 = auto_instance_create(&def_pwm);
    auto_instance_t *inst3 = auto_instance_create(&def_amp);

    int voice = 0;
    TEST_ASSERT(auto_lane_attach(voice, 0, inst0) == AUTO_OK);
    TEST_ASSERT(auto_lane_attach(voice, 1, inst1) == AUTO_OK);
    TEST_ASSERT(auto_lane_attach(voice, 2, inst2) == AUTO_OK);
    TEST_ASSERT(auto_lane_attach(voice, 3, inst3) == AUTO_OK);

    // Start all 4 lanes
    TEST_ASSERT(auto_lane_start(voice, 0, 100) == AUTO_OK);
    TEST_ASSERT(auto_lane_start(voice, 1, 100) == AUTO_OK);
    TEST_ASSERT(auto_lane_start(voice, 2, 100) == AUTO_OK);
    TEST_ASSERT(auto_lane_start(voice, 3, 100) == AUTO_OK);
    TEST_ASSERT(auto_voice_has_active_lanes(voice) == true);

    // Before sample 100, parameters shouldn't have been set yet
    SK_ENG_SV(&skred_global_engine).freq[voice] = 100.0f;
    SK_ENG_SV(&skred_global_engine).filter_freq[voice] = 200.0f;
    SK_ENG_SV(&skred_global_engine).pulse_width[voice] = 0.5f;
    SK_ENG_SV(&skred_global_engine).user_amp[voice] = 0.0f;

    auto_runtime_step_sample(99, voice);
    TEST_ASSERT(SK_ENG_SV(&skred_global_engine).freq[voice] == 100.0f);

    // At sample 100, all 4 instructions fire simultaneously
    auto_runtime_step_sample(100, voice);
    TEST_ASSERT(SK_ENG_SV(&skred_global_engine).freq[voice] == 330.0f);
    TEST_ASSERT(SK_ENG_SV(&skred_global_engine).filter_freq[voice] == 1500.0f);
    TEST_ASSERT(fabsf(SK_ENG_SV(&skred_global_engine).pulse_width[voice] - 0.75f) < 1e-5f);
    TEST_ASSERT(fabsf(SK_ENG_SV(&skred_global_engine).user_amp[voice] - (-6.0f)) < 1e-5f);

    auto_runtime_free();
    printf("PASS: test_four_concurrent_lanes_one_voice\n");
    return 0;
}

static int test_independent_parameters_shared_def(void) {
    auto_runtime_init(4);

    // Def uses Param 0 for pitch target
    auto_def_t def;
    auto_def_init(&def, 1, "param_pitch");
    TEST_ASSERT(auto_def_add_param(&def, "pitch", AUTO_PARAM_LIVE, 440.0f, 20.0f, 20000.0f) == AUTO_OK);
    auto_def_add_set(&def, SYNTH_OP_PITCH, (auto_operand_t){.type = AUTO_OPERAND_PARAM, .param_idx = 0});
    auto_def_add_end(&def);
    TEST_ASSERT(auto_def_seal(&def) == AUTO_OK);

    // Two instances sharing the same definition
    auto_instance_t *instA = auto_instance_create(&def);
    auto_instance_t *instB = auto_instance_create(&def);
    TEST_ASSERT(instA && instB);

    // Set different parameter values
    TEST_ASSERT(auto_instance_set_param(instA, 0, 220.0f) == AUTO_OK);
    TEST_ASSERT(auto_instance_set_param(instB, 0, 880.0f) == AUTO_OK);

    // Attach to voice 0 and voice 1
    TEST_ASSERT(auto_lane_attach(0, 0, instA) == AUTO_OK);
    TEST_ASSERT(auto_lane_attach(1, 0, instB) == AUTO_OK);

    TEST_ASSERT(auto_lane_start(0, 0, 0) == AUTO_OK);
    TEST_ASSERT(auto_lane_start(1, 0, 0) == AUTO_OK);

    auto_runtime_step_sample(0, 0);
    auto_runtime_step_sample(0, 1);

    TEST_ASSERT(SK_ENG_SV(&skred_global_engine).freq[0] == 220.0f);
    TEST_ASSERT(SK_ENG_SV(&skred_global_engine).freq[1] == 880.0f);

    auto_runtime_free();
    printf("PASS: test_independent_parameters_shared_def\n");
    return 0;
}

static int test_ramp_interpolation(void) {
    auto_runtime_init(4);

    auto_def_t def;
    auto_def_init(&def, 1, "ramp_test");
    // Initial pitch 100 Hz
    auto_def_add_set(&def, SYNTH_OP_PITCH, (auto_operand_t){.type = AUTO_OPERAND_CONST, .value = 100.0f});
    // Ramp to 500 Hz over 1000 samples (at MAIN_SAMPLE_RATE 44100, 1000 samples = 1000/44100 s)
    float dur_sec = 1000.0f / (float)MAIN_SAMPLE_RATE;
    auto_def_add_ramp(&def, SYNTH_OP_PITCH, AUTO_CURVE_LINEAR,
                      (auto_operand_t){.type = AUTO_OPERAND_CONST, .value = dur_sec},
                      (auto_operand_t){.type = AUTO_OPERAND_CONST, .value = 500.0f});
    auto_def_add_end(&def);
    TEST_ASSERT(auto_def_seal(&def) == AUTO_OK);

    auto_instance_t *inst = auto_instance_create(&def);
    int voice = 0;
    TEST_ASSERT(auto_lane_attach(voice, 0, inst) == AUTO_OK);
    TEST_ASSERT(auto_lane_start(voice, 0, 0) == AUTO_OK);

    // Sample 0: Sets initial 100 Hz and starts ramp towards 500 Hz
    auto_runtime_step_sample(0, voice);
    TEST_ASSERT(SK_ENG_SV(&skred_global_engine).freq[voice] == 100.0f);

    // Halfway at sample 500: (500 - 0) / 1000 = 0.5 -> 100 + 0.5 * 400 = 300 Hz
    auto_runtime_step_sample(500, voice);
    TEST_ASSERT(fabsf(SK_ENG_SV(&skred_global_engine).freq[voice] - 300.0f) < 1.0f);

    // At sample 1000: ramp completes at 500 Hz
    auto_runtime_step_sample(1000, voice);
    TEST_ASSERT(fabsf(SK_ENG_SV(&skred_global_engine).freq[voice] - 500.0f) < 1e-4f);

    auto_runtime_free();
    printf("PASS: test_ramp_interpolation\n");
    return 0;
}

static int test_voice_reset_and_generation(void) {
    auto_runtime_init(4);

    auto_def_t def;
    auto_def_init(&def, 1, "voice_test");
    auto_def_add_set(&def, SYNTH_OP_PITCH, (auto_operand_t){.type = AUTO_OPERAND_CONST, .value = 440.0f});
    auto_def_add_end(&def);
    TEST_ASSERT(auto_def_seal(&def) == AUTO_OK);

    auto_instance_t *inst = auto_instance_create(&def);
    int voice = 0;
    TEST_ASSERT(auto_lane_attach(voice, 0, inst) == AUTO_OK);
    TEST_ASSERT(auto_lane_start(voice, 0, 0) == AUTO_OK);

    // Simulating voice stealing / reset: auto_voice_bump_generation
    auto_voice_bump_generation(voice);

    // Step sample should notice generation mismatch, detach lane and NOT fire writes
    SK_ENG_SV(&skred_global_engine).freq[voice] = 123.0f;
    auto_runtime_step_sample(0, voice);
    TEST_ASSERT(SK_ENG_SV(&skred_global_engine).freq[voice] == 123.0f); // Did not overwrite
    TEST_ASSERT(auto_lane_get(voice, 0)->state == AUTO_LANE_STATE_FREE);

    auto_runtime_free();
    printf("PASS: test_voice_reset_and_generation\n");
    return 0;
}

static int test_scheduled_parameter_update(void) {
    auto_runtime_init(4);

    auto_def_t def;
    auto_def_init(&def, 1, "sched_param");
    TEST_ASSERT(auto_def_add_param(&def, "cutoff", AUTO_PARAM_LIVE, 500.0f, 20.0f, 20000.0f) == AUTO_OK);
    // Instruction at sample 100 sets filter cutoff to param 0
    auto_def_add_wait(&def, (auto_operand_t){.type = AUTO_OPERAND_CONST, .value = 100.0f / (float)MAIN_SAMPLE_RATE});
    auto_def_add_set(&def, SYNTH_OP_FILTER_FREQ, (auto_operand_t){.type = AUTO_OPERAND_PARAM, .param_idx = 0});
    auto_def_add_end(&def);
    TEST_ASSERT(auto_def_seal(&def) == AUTO_OK);

    auto_instance_t *inst = auto_instance_create(&def);
    int voice = 0;
    TEST_ASSERT(auto_lane_attach(voice, 0, inst) == AUTO_OK);
    TEST_ASSERT(auto_lane_start(voice, 0, 0) == AUTO_OK);

    // Schedule param update to 2400 Hz at effective sample 50
    TEST_ASSERT(auto_instance_schedule_param(inst, 0, 2400.0f, 50) == AUTO_OK);

    // Before sample 50, update has not taken effect
    auto_runtime_process_updates(49);
    TEST_ASSERT(auto_instance_get_param(inst, 0) == 500.0f);

    // At sample 50, update takes effect
    auto_runtime_process_updates(50);
    TEST_ASSERT(auto_instance_get_param(inst, 0) == 2400.0f);

    // When the instruction fires at sample 100, it applies the updated parameter
    auto_runtime_step_sample(0, voice);
    auto_runtime_step_sample(100, voice);
    TEST_ASSERT(SK_ENG_SV(&skred_global_engine).filter_freq[voice] == 2400.0f);

    auto_runtime_free();
    printf("PASS: test_scheduled_parameter_update\n");
    return 0;
}

static int test_pitch_bend_relative_modulation(void) {
    auto_runtime_init(4);

    auto_def_t def;
    auto_def_init(&def, 1, "vibrato_bend");
    // Ramp pitch_bend from 0.0 to 1.0 over 1000 samples
    auto_def_add_ramp(&def, SYNTH_OP_PITCH_BEND, AUTO_CURVE_LINEAR,
                      (auto_operand_t){.type = AUTO_OPERAND_CONST, .value = 1000.0f / (float)MAIN_SAMPLE_RATE},
                      (auto_operand_t){.type = AUTO_OPERAND_CONST, .value = 1.0f});
    auto_def_add_end(&def);
    TEST_ASSERT(auto_def_seal(&def) == AUTO_OK);

    auto_instance_t *inst = auto_instance_create(&def);
    int voice = 0;
    SK_ENG_SV(&skred_global_engine).freq[voice] = 440.0f; // User's played note
    SK_ENG_SV(&skred_global_engine).freq_bend[voice] = 0.0f;

    TEST_ASSERT(auto_lane_attach(voice, 0, inst) == AUTO_OK);
    TEST_ASSERT(auto_lane_start(voice, 0, 0) == AUTO_OK);

    // Initial state
    auto_runtime_step_sample(0, voice);
    TEST_ASSERT(SK_ENG_SV(&skred_global_engine).freq[voice] == 440.0f); // Base pitch preserved!

    // Midpoint at sample 500: bend should be ~0.5
    auto_runtime_step_sample(500, voice);
    TEST_ASSERT(SK_ENG_SV(&skred_global_engine).freq[voice] == 440.0f); // Base pitch NEVER clobbered!
    TEST_ASSERT(fabsf(SK_ENG_SV(&skred_global_engine).freq_bend[voice] - 0.5f) < 0.05f);

    // End at sample 1000: bend is 1.0
    auto_runtime_step_sample(1000, voice);
    TEST_ASSERT(SK_ENG_SV(&skred_global_engine).freq[voice] == 440.0f);
    TEST_ASSERT(fabsf(SK_ENG_SV(&skred_global_engine).freq_bend[voice] - 1.0f) < 1e-4f);

    auto_runtime_free();
    printf("PASS: test_pitch_bend_relative_modulation\n");
    return 0;
}

static int test_adsr_sustain_and_release(void) {
    auto_runtime_init(4);

    auto_def_t def;
    // Attack 100 samples (from 0 to 1.0)
    // Decay 100 samples (from 1.0 to 0.4)
    // Sustain
    // Release 100 samples (from 0.4 to 0.0)
    float dt = 100.0f / (float)MAIN_SAMPLE_RATE;
    TEST_ASSERT(auto_def_init_adsr(&def, 2, "adsr_test", SYNTH_OP_AMP_BEND,
                                   0.0f, 1.0f, dt, 0.4f, dt, 0.0f, dt, AUTO_CURVE_LINEAR) == AUTO_OK);

    auto_instance_t *inst = auto_instance_create(&def);
    int voice = 0;
    SK_ENG_SV(&skred_global_engine).amp_bend[voice] = 0.0f;

    TEST_ASSERT(auto_lane_attach(voice, 0, inst) == AUTO_OK);
    TEST_ASSERT(auto_lane_start(voice, 0, 0) == AUTO_OK);

    // Sample 0: starts at 0.0
    auto_runtime_step_sample(0, voice);
    TEST_ASSERT(SK_ENG_SV(&skred_global_engine).amp_bend[voice] == 0.0f);

    // Sample 100: peak at 1.0 (end of attack)
    auto_runtime_step_sample(100, voice);
    TEST_ASSERT(fabsf(SK_ENG_SV(&skred_global_engine).amp_bend[voice] - 1.0f) < 1e-4f);

    // Sample 200: reaches sustain level 0.4 and enters sustain
    auto_runtime_step_sample(200, voice);
    TEST_ASSERT(fabsf(SK_ENG_SV(&skred_global_engine).amp_bend[voice] - 0.4f) < 1e-4f);
    const auto_lane_t *lane = auto_lane_get(voice, 0);
    TEST_ASSERT(lane->sustaining == true);

    // Sample 300, 400, 500: holds steadily at sustain 0.4
    auto_runtime_step_sample(300, voice);
    TEST_ASSERT(fabsf(SK_ENG_SV(&skred_global_engine).amp_bend[voice] - 0.4f) < 1e-4f);
    auto_runtime_step_sample(500, voice);
    TEST_ASSERT(fabsf(SK_ENG_SV(&skred_global_engine).amp_bend[voice] - 0.4f) < 1e-4f);
    TEST_ASSERT(lane->sustaining == true);

    // Release key at sample 500
    auto_voice_release(voice);
    TEST_ASSERT(lane->sustaining == false);

    // Step sample 550 (halfway through release ramp: 500 + 50)
    auto_runtime_step_sample(500, voice); // Trigger release ramp start
    auto_runtime_step_sample(550, voice);
    TEST_ASSERT(fabsf(SK_ENG_SV(&skred_global_engine).amp_bend[voice] - 0.2f) < 0.05f);

    // Step sample 600 (end of release)
    auto_runtime_step_sample(600, voice);
    TEST_ASSERT(fabsf(SK_ENG_SV(&skred_global_engine).amp_bend[voice] - 0.0f) < 1e-4f);
    TEST_ASSERT(lane->state == AUTO_LANE_STATE_COMPLETED);

    // Note retrigger on same voice
    auto_voice_trigger(voice);
    TEST_ASSERT(lane->state == AUTO_LANE_STATE_RUNNING);
    TEST_ASSERT(lane->pc == 0);

    auto_runtime_free();
    printf("PASS: test_adsr_sustain_and_release\n");
    return 0;
}

static int test_early_release_interrupt(void) {
    auto_runtime_init(4);

    auto_def_t def;
    float dt = 100.0f / (float)MAIN_SAMPLE_RATE;
    TEST_ASSERT(auto_def_init_adsr(&def, 3, "adsr_interrupt", SYNTH_OP_AMP_BEND,
                                   0.0f, 1.0f, dt, 0.5f, dt, 0.0f, dt, AUTO_CURVE_LINEAR) == AUTO_OK);

    auto_instance_t *inst = auto_instance_create(&def);
    int voice = 0;
    SK_ENG_SV(&skred_global_engine).amp_bend[voice] = 0.0f;

    TEST_ASSERT(auto_lane_attach(voice, 0, inst) == AUTO_OK);
    TEST_ASSERT(auto_lane_start(voice, 0, 0) == AUTO_OK);

    // Run to sample 50 (halfway through attack, amp_bend is ~0.5)
    auto_runtime_step_sample(0, voice);
    auto_runtime_step_sample(50, voice);
    TEST_ASSERT(fabsf(SK_ENG_SV(&skred_global_engine).amp_bend[voice] - 0.5f) < 0.05f);

    // Early release while attack is still underway
    auto_voice_release(voice);
    const auto_lane_t *lane = auto_lane_get(voice, 0);
    TEST_ASSERT(!lane->sustaining);
    // pc is now moved past sustain to release ramp
    TEST_ASSERT(lane->pc == 4);

    // Start release ramp at sample 50
    auto_runtime_step_sample(50, voice);
    // Halfway through release ramp (50 + 50 = 100 samples): halfway from 0.5 to 0.0 is 0.25
    auto_runtime_step_sample(100, voice);
    TEST_ASSERT(fabsf(SK_ENG_SV(&skred_global_engine).amp_bend[voice] - 0.25f) < 0.05f);

    // End of release ramp (50 + 100 = 150 samples): reaches 0.0
    auto_runtime_step_sample(150, voice);
    TEST_ASSERT(fabsf(SK_ENG_SV(&skred_global_engine).amp_bend[voice] - 0.0f) < 1e-4f);
    TEST_ASSERT(lane->state == AUTO_LANE_STATE_COMPLETED);

    auto_runtime_free();
    printf("PASS: test_early_release_interrupt\n");
    return 0;
}

static int test_lfo_continuous_cycling(void) {
    auto_runtime_init(4);

    auto_def_t def;
    float rate = 100.0f;
    uint64_t T_samples = (uint64_t)((double)MAIN_SAMPLE_RATE / rate);
    uint64_t q1 = T_samples / 4;
    uint64_t q3 = (T_samples * 3) / 4;

    TEST_ASSERT(auto_def_init_lfo(&def, 10, "test_lfo", SYNTH_OP_PITCH_BEND,
                                  rate, 0.0f, 0.5f, AUTO_LFO_TRIANGLE) == AUTO_OK);

    auto_instance_t *inst = auto_instance_create(&def);
    int voice = 0;
    SK_ENG_SV(&skred_global_engine).freq_bend[voice] = 0.0f;

    TEST_ASSERT(auto_lane_attach(voice, 0, inst) == AUTO_OK);
    TEST_ASSERT(auto_lane_start(voice, 0, 0) == AUTO_OK);

    // Quarter period: peak at +0.5
    for (uint64_t s = 0; s <= q1; s += 10) auto_runtime_step_sample(s, voice);
    TEST_ASSERT(fabsf(SK_ENG_SV(&skred_global_engine).freq_bend[voice] - 0.5f) < 0.05f);

    // Three-quarter period: trough at -0.5
    for (uint64_t s = q1 + 10; s <= q3; s += 10) auto_runtime_step_sample(s, voice);
    TEST_ASSERT(fabsf(SK_ENG_SV(&skred_global_engine).freq_bend[voice] - (-0.5f)) < 0.05f);

    // Full period: returns to 0.0
    for (uint64_t s = q3 + 10; s <= T_samples; s += 10) auto_runtime_step_sample(s, voice);
    TEST_ASSERT(fabsf(SK_ENG_SV(&skred_global_engine).freq_bend[voice] - 0.0f) < 0.05f);

    // Second period quarter: peak at +0.5 again (proves loop succeeded)
    for (uint64_t s = T_samples + 10; s <= T_samples + q1; s += 10) auto_runtime_step_sample(s, voice);
    TEST_ASSERT(fabsf(SK_ENG_SV(&skred_global_engine).freq_bend[voice] - 0.5f) < 0.05f);

    auto_runtime_free();
    printf("PASS: test_lfo_continuous_cycling\n");
    return 0;
}

static int test_legacy_envelope_adaptation_and_delay_send(void) {
    auto_runtime_init(4);
    int voice = 0;

    // 1. Configure legacy amp envelope (A: 0.02s, D: 0.04s, S: 0.6, R: 0.05s)
    TEST_ASSERT(auto_legacy_envelope_set(voice, 0, SYNTH_OP_AMP_BEND, 0.02f, 0.04f, 0.6f, 0.05f) == AUTO_OK);
    TEST_ASSERT(auto_lane_get(voice, 0)->state == AUTO_LANE_STATE_STOPPED);
    TEST_ASSERT(auto_voice_owned_dest_mask(voice) == SYNTH_DEST_MASK_AMP_BEND);

    // Note-on trigger
    auto_voice_trigger(voice);
    TEST_ASSERT(auto_voice_has_active_lanes(voice));
    uint64_t att_samples = (uint64_t)(0.02 * MAIN_SAMPLE_RATE);
    uint64_t dec_samples = (uint64_t)(0.04 * MAIN_SAMPLE_RATE);
    uint64_t rel_samples = (uint64_t)(0.05 * MAIN_SAMPLE_RATE);

    // Step through attack to peak (0.0 dB)
    for (uint64_t s = 0; s <= att_samples; s += 10) auto_runtime_step_sample(s, voice);
    auto_runtime_step_sample(att_samples, voice);
    TEST_ASSERT(fabsf(SK_ENG_SV(&skred_global_engine).amp_bend[voice] - 0.0f) < 0.05f);

    // Step through decay to sustain (-0.4)
    for (uint64_t s = att_samples + 10; s <= att_samples + dec_samples; s += 10) auto_runtime_step_sample(s, voice);
    auto_runtime_step_sample(att_samples + dec_samples, voice);
    TEST_ASSERT(fabsf(SK_ENG_SV(&skred_global_engine).amp_bend[voice] - (-0.4f)) < 0.05f);
    TEST_ASSERT(auto_lane_get(voice, 0)->sustaining == true);

    // Note-off release
    uint64_t rel_start = att_samples + dec_samples + 500;
    auto_voice_release(voice);
    auto_runtime_step_sample(rel_start, voice);
    for (uint64_t s = rel_start + 10; s <= rel_start + rel_samples; s += 10) auto_runtime_step_sample(s, voice);
    auto_runtime_step_sample(rel_start + rel_samples, voice);
    TEST_ASSERT(fabsf(SK_ENG_SV(&skred_global_engine).amp_bend[voice] - (-1.0f)) < 0.05f);

    // 2. Reset envelope to flat (bypass) -> should detach lane
    TEST_ASSERT(auto_legacy_envelope_set(voice, 0, SYNTH_OP_AMP_BEND, 0.0f, 0.0f, 1.0f, 0.0f) == AUTO_OK);
    TEST_ASSERT(!auto_voice_has_active_lanes(voice));
    TEST_ASSERT(auto_voice_owned_dest_mask(voice) == 0);

    // 3. Delay send direct operation and clamping
    TEST_ASSERT(synth_op_delay_send(voice, 0.85f) == 0);
    TEST_ASSERT(fabsf(SK_ENG_SV(&skred_global_engine).delay_send[voice] - 0.85f) < 0.001f);
    TEST_ASSERT(synth_op_delay_send(voice, 1.5f) == 0);
    TEST_ASSERT(fabsf(SK_ENG_SV(&skred_global_engine).delay_send[voice] - 1.0f) < 0.001f);
    TEST_ASSERT(synth_op_delay_send(voice, -0.2f) == 0);
    TEST_ASSERT(fabsf(SK_ENG_SV(&skred_global_engine).delay_send[voice] - 0.0f) < 0.001f);
    TEST_ASSERT(synth_op_delay_send(-1, 0.5f) == -1);
    TEST_ASSERT(synth_op_delay_send(voice, NAN) == -1);

    // 4. Delay send envelope via legacy adapter on Lane 1
    TEST_ASSERT(auto_legacy_envelope_set(voice, 1, SYNTH_OP_DELAY_SEND, 0.01f, 0.02f, 0.3f, 0.03f) == AUTO_OK);
    TEST_ASSERT(auto_lane_get(voice, 1)->state == AUTO_LANE_STATE_STOPPED);
    TEST_ASSERT(auto_voice_owned_dest_mask(voice) == SYNTH_DEST_MASK_DELAY_SEND);
    auto_voice_trigger(voice);
    TEST_ASSERT(auto_voice_has_active_lanes(voice));
    uint64_t ds_att = (uint64_t)(0.01 * MAIN_SAMPLE_RATE);
    for (uint64_t s = 0; s <= ds_att; s += 10) auto_runtime_step_sample(s, voice);
    TEST_ASSERT(fabsf(SK_ENG_SV(&skred_global_engine).delay_send[voice] - 1.0f) < 0.05f);

    auto_runtime_free();
    printf("PASS: test_legacy_envelope_adaptation_and_delay_send\n");
    return 0;
}

static void dummy_print(void *user, const char *fmt, ...) {
    (void)user; (void)fmt;
}

static int test_lane_and_def_inspection(void) {
    auto_registry_clear();
    auto_runtime_init(4);
    int voice = 0;

    TEST_ASSERT(!auto_voice_has_attached_lanes(voice));

    auto_def_t def;
    auto_def_init(&def, 1, "test_insp");
    auto_def_add_set(&def, SYNTH_OP_FILTER_FREQ, auto_operand_const(500.0f));
    auto_def_add_ramp(&def, SYNTH_OP_FILTER_FREQ, AUTO_CURVE_EXPONENTIAL, auto_operand_const(0.2f), auto_operand_const(3000.0f));
    auto_def_add_end(&def);
    TEST_ASSERT(auto_def_seal(&def) == AUTO_OK);
    TEST_ASSERT(auto_registry_register(&def) == AUTO_OK);
    TEST_ASSERT(auto_registry_get(0) != NULL);
    TEST_ASSERT(auto_registry_get(0)->def_id == 1);

    char dsl[256];
    auto_decompile_dsl(&def, dsl, sizeof(dsl));
    TEST_ASSERT(strstr(dsl, "set filter_freq 500") != NULL);
    TEST_ASSERT(strstr(dsl, "ramp filter_freq 3000 0.2 exp") != NULL);

    auto_instance_t *inst = auto_instance_create(&def);
    TEST_ASSERT(inst != NULL);
    TEST_ASSERT(auto_lane_attach(voice, 0, inst) == AUTO_OK);
    TEST_ASSERT(auto_voice_has_attached_lanes(voice));

    // Verify voice_format produces lane attachment command
    char vfmt[256];
    voice_format(voice, vfmt, sizeof(vfmt), 0);
    TEST_ASSERT(strstr(vfmt, "aa0,1") != NULL);

    // Verify diagnostics output without crash
    auto_print_def(&def, dummy_print, NULL);
    auto_print_lane_detail(voice, 0, dummy_print, NULL);

    auto_runtime_free();
    printf("PASS: test_lane_and_def_inspection\n");
    return 0;
}

static int test_p1_1_zero_time_loop_validation_and_budget(void) {
    synth_free();
    synth_config_defaults();
    synth_init(4);
    auto_runtime_init(4);

    /* 1. Reject unconditional zero-time backward loop */
    auto_def_t bad_loop;
    auto_def_init(&bad_loop, 200, "zero_loop");
    auto_def_add_set(&bad_loop, SYNTH_OP_PITCH, auto_operand_const(440.0f));
    auto_def_add_loop(&bad_loop, 0, auto_operand_const(0.0f));
    TEST_ASSERT(auto_def_seal(&bad_loop) == AUTO_ERR_MALFORMED);

    /* 2. Reject zero-duration wait loop */
    auto_def_t bad_wait_loop;
    auto_def_init(&bad_wait_loop, 201, "zero_wait_loop");
    auto_def_add_set(&bad_wait_loop, SYNTH_OP_PITCH, auto_operand_const(440.0f));
    auto_def_add_wait(&bad_wait_loop, auto_operand_const(0.0f));
    auto_def_add_loop(&bad_wait_loop, 0, auto_operand_const(5.0f));
    TEST_ASSERT(auto_def_seal(&bad_wait_loop) == AUTO_ERR_MALFORMED);

    /* 3. Reject self-loop (flags == i) */
    auto_def_t self_loop;
    auto_def_init(&self_loop, 202, "self_loop");
    auto_def_add_set(&self_loop, SYNTH_OP_PITCH, auto_operand_const(440.0f));
    auto_def_add_loop(&self_loop, 1, auto_operand_const(0.0f));
    TEST_ASSERT(auto_def_seal(&self_loop) == AUTO_ERR_MALFORMED);

    /* 4. Reject sustain-only loop (bypassed when one_shot == true) */
    auto_def_t sustain_loop;
    auto_def_init(&sustain_loop, 203, "sustain_loop");
    auto_def_add_set(&sustain_loop, SYNTH_OP_PITCH, auto_operand_const(440.0f));
    auto_def_add_sustain(&sustain_loop);
    auto_def_add_loop(&sustain_loop, 0, auto_operand_const(0.0f));
    TEST_ASSERT(auto_def_seal(&sustain_loop) == AUTO_ERR_MALFORMED);

    /* 5. Accept finite and infinite loops whose body advances time */
    auto_def_t good_finite;
    auto_def_init(&good_finite, 204, "good_finite_loop");
    auto_def_add_set(&good_finite, SYNTH_OP_PITCH, auto_operand_const(440.0f));
    auto_def_add_wait(&good_finite, auto_operand_const(0.001f));
    auto_def_add_loop(&good_finite, 0, auto_operand_const(3.0f));
    auto_def_add_end(&good_finite);
    TEST_ASSERT(auto_def_seal(&good_finite) == AUTO_OK);

    auto_def_t good_inf;
    auto_def_init(&good_inf, 205, "good_inf_loop");
    auto_def_add_ramp(&good_inf, SYNTH_OP_PITCH, AUTO_CURVE_LINEAR,
                      auto_operand_const(0.01f), auto_operand_const(880.0f));
    auto_def_add_loop(&good_inf, 0, auto_operand_const(0.0f));
    TEST_ASSERT(auto_def_seal(&good_inf) == AUTO_OK);

    /* 6. Param-based wait=0 hits runtime budget cleanly without hanging and leaves voice 1 unaffected */
    auto_def_t param_loop;
    auto_def_init(&param_loop, 206, "param_zero_loop");
    int pidx = auto_def_add_param(&param_loop, "dt", AUTO_PARAM_LIVE, 0.0f, 0.0f, 1.0f);
    TEST_ASSERT(pidx == 0);
    auto_def_add_set(&param_loop, SYNTH_OP_AMP_ENV, auto_operand_const(0.5f));
    auto_def_add_wait(&param_loop, auto_operand_param((uint8_t)pidx));
    auto_def_add_loop(&param_loop, 0, auto_operand_const(0.0f));
    TEST_ASSERT(auto_def_seal(&param_loop) == AUTO_OK);

    auto_instance_t *inst0 = auto_instance_create(&param_loop);
    auto_instance_t *inst1 = auto_instance_create(&good_inf);
    TEST_ASSERT(inst0 != NULL && inst1 != NULL);
    TEST_ASSERT(auto_lane_attach(0, 0, inst0) == AUTO_OK);
    TEST_ASSERT(auto_lane_attach(1, 0, inst1) == AUTO_OK);
    TEST_ASSERT(auto_lane_start(0, 0, 0) == AUTO_OK);
    TEST_ASSERT(auto_lane_start(1, 0, 0) == AUTO_OK);

    uint64_t before_budget = auto_runtime_budget_exhausted_count();
    auto_runtime_step_sample(0, 0);
    auto_runtime_step_sample(0, 1);
    TEST_ASSERT(auto_runtime_budget_exhausted_count() == before_budget + 1);
    TEST_ASSERT(auto_lane_get(0, 0)->state == AUTO_LANE_STATE_STOPPED);
    TEST_ASSERT(auto_lane_get(1, 0)->state == AUTO_LANE_STATE_RUNNING);

    auto_runtime_free();
    printf("PASS: test_p1_1_zero_time_loop_validation_and_budget\n");
    return 0;
}

static int test_p1_2_lane_bounds_validation(void) {
    synth_free();
    synth_config_defaults();
    synth_init(4);
    auto_runtime_init(4);

    auto_def_t def;
    auto_def_init(&def, 210, "lane_bounds");
    auto_def_add_set(&def, SYNTH_OP_PITCH, auto_operand_const(330.0f));
    auto_def_add_end(&def);
    TEST_ASSERT(auto_def_seal(&def) == AUTO_OK);
    auto_instance_t *inst = auto_instance_create(&def);
    TEST_ASSERT(inst != NULL);

    /* Attach valid lane 0 first and verify invalid indices do not disturb it */
    TEST_ASSERT(auto_lane_attach(0, 0, inst) == AUTO_OK);
    TEST_ASSERT(auto_lane_attach(0, AUTO_LANES_PER_VOICE - 1, inst) == AUTO_ERR_DEST_CONFLICT);

    int bad_lanes[] = { -1, AUTO_LANES_PER_VOICE, AUTO_LANES_PER_VOICE + 1, 100 };
    for (size_t i = 0; i < sizeof(bad_lanes) / sizeof(bad_lanes[0]); i++) {
        int l = bad_lanes[i];
        TEST_ASSERT(auto_lane_attach(0, l, inst) == AUTO_ERR_MALFORMED);
        TEST_ASSERT(auto_lane_detach(0, l) == AUTO_ERR_MALFORMED);
        TEST_ASSERT(auto_lane_start(0, l, 0) == AUTO_ERR_MALFORMED);
        TEST_ASSERT(auto_lane_stop(0, l) == AUTO_ERR_MALFORMED);
        TEST_ASSERT(auto_lane_pause(0, l) == AUTO_ERR_MALFORMED);
        TEST_ASSERT(auto_lane_resume(0, l) == AUTO_ERR_MALFORMED);
        TEST_ASSERT(auto_lane_set_rate_div(0, l, 2) == AUTO_ERR_MALFORMED);
        TEST_ASSERT(auto_lane_set_one_shot(0, l, true) == AUTO_ERR_MALFORMED);
        TEST_ASSERT(auto_lane_get(0, l) == NULL);
        TEST_ASSERT(sk3_env_adsr_set(0, l, SYNTH_OP_AMP_ENV, 0.01f, 0.1f, 0.5f, 0.2f, 0) == AUTO_ERR_MALFORMED);
        double ms[4] = { 0.01, 1.0, 0.1, 0.0 };
        TEST_ASSERT(sk3_env_multistage_set(0, l, SYNTH_OP_AMP_ENV, ms, 4) == AUTO_ERR_MALFORMED);
        TEST_ASSERT(sk3_env_copy_lane(1, 0, l) == AUTO_ERR_MALFORMED);
    }

    /* Neighboring valid lane 0 must remain intact */
    const auto_lane_t *l0 = auto_lane_get(0, 0);
    TEST_ASSERT(l0 != NULL && l0->state != AUTO_LANE_STATE_FREE && l0->instance == inst);

    /* Last valid lane index must succeed */
    TEST_ASSERT(sk3_env_adsr_set(1, AUTO_LANES_PER_VOICE - 1, SYNTH_OP_FILTER_ENV, 0.01f, 0.1f, 0.5f, 0.2f, 0) == AUTO_OK);
    TEST_ASSERT(auto_lane_get(1, AUTO_LANES_PER_VOICE - 1) != NULL);

    auto_runtime_free();
    printf("PASS: test_p1_2_lane_bounds_validation\n");
    return 0;
}

static int test_p1_3_voice_capacity_256_and_runtime_limit(void) {
    /* 1. Runtime count < compile-time max (4 < 256): voice 3 ok, voice 4 & 64 rejected */
    synth_free();
    synth_config_defaults();
    synth_init(4);
    auto_runtime_init(4);

    TEST_ASSERT(sk3_env_adsr_set(0, 0, SYNTH_OP_AMP_ENV, 0.01f, 0.1f, 0.5f, 0.2f, 0) == AUTO_OK);
    TEST_ASSERT(sk3_env_adsr_set(3, 0, SYNTH_OP_AMP_ENV, 0.01f, 0.1f, 0.5f, 0.2f, 0) == AUTO_OK);
    TEST_ASSERT(sk3_env_adsr_set(4, 0, SYNTH_OP_AMP_ENV, 0.01f, 0.1f, 0.5f, 0.2f, 0) == AUTO_ERR_MALFORMED);
    TEST_ASSERT(sk3_env_adsr_set(64, 0, SYNTH_OP_AMP_ENV, 0.01f, 0.1f, 0.5f, 0.2f, 0) == AUTO_ERR_MALFORMED);

    /* 2. Full 256-voice configuration: voices 63, 64, and 255 all work; 256 rejected */
    synth_free();
    synth_config_defaults();
    synth_init(VOICE_MAX);
    wave_table_init(0);
    voice_init();

    int test_voices[] = { 0, 63, 64, VOICE_MAX - 1 };
    for (size_t i = 0; i < sizeof(test_voices) / sizeof(test_voices[0]); i++) {
        int v = test_voices[i];
        TEST_ASSERT(sk3_env_adsr_set(v, 0, SYNTH_OP_AMP_ENV, 0.005f, 0.05f, 0.5f, 0.1f, 0) == AUTO_OK);
        TEST_ASSERT(auto_lane_get(v, 0) != NULL);
        TEST_ASSERT(auto_lane_start(v, 0, 0) == AUTO_OK);
        TEST_ASSERT(auto_runtime_voice_is_active(v));
    }
    TEST_ASSERT(sk3_env_adsr_set(VOICE_MAX, 0, SYNTH_OP_AMP_ENV, 0.01f, 0.1f, 0.5f, 0.2f, 0) == AUTO_ERR_MALFORMED);
    TEST_ASSERT(!auto_runtime_voice_is_active(VOICE_MAX));

    /* Step audio via synth_capture for voice 255 and verify amp_env advances */
    SK_ENG_SV(&skred_global_engine).user_amp[VOICE_MAX - 1] = 0.5f;
    SK_ENG_SV(&skred_global_engine).amp[VOICE_MAX - 1] = 0.5f;
    SK_ENG_SV(&skred_global_engine).finished[VOICE_MAX - 1] = 0;
    float out[128 * 2];
    float in[128 * 2];
    memset(in, 0, sizeof(in));
    synth_capture(&skred_global_engine, out, in, 128, 2, 2, NULL);
    TEST_ASSERT(SK_ENG_SV(&skred_global_engine).amp_env_val[VOICE_MAX - 1] > 0.0f);

    synth_free();
    synth_config_defaults();
    synth_init(4);
    printf("PASS: test_p1_3_voice_capacity_256_and_runtime_limit\n");
    return 0;
}

#if !defined(_WIN32)
typedef struct {
    _Atomic int stop;
} lifecycle_stress_ctx_t;

static void *lifecycle_audio_worker(void *arg) {
    lifecycle_stress_ctx_t *ctx = (lifecycle_stress_ctx_t *)arg;
    float out[128 * 2];
    float in[128 * 2];
    memset(in, 0, sizeof(in));
    while (!atomic_load_explicit(&ctx->stop, memory_order_acquire)) {
        synth_capture(&skred_global_engine, out, in, 128, 2, 2, NULL);
    }
    return NULL;
}
#endif

static int test_p1_4_concurrent_lifecycle_and_saturation(void) {
    synth_free();
    synth_config_defaults();
    synth_init(16);
    wave_table_init(0);
    voice_init();

    auto_def_t def;
    auto_def_init(&def, 220, "concurrent_env");
    auto_def_add_ramp(&def, SYNTH_OP_FILTER_ENV, AUTO_CURVE_LINEAR,
                      auto_operand_const(0.05f), auto_operand_const(1.0f));
    auto_def_add_end(&def);
    TEST_ASSERT(auto_def_seal(&def) == AUTO_OK);

    /* 1. Queue saturation test while audio_active == true without draining */
    auto_runtime_set_audio_active(true);
    int saturated = 0;
    for (int i = 0; i < AUTO_LIFECYCLE_QUEUE_CAPACITY + 16; i++) {
        if (auto_lane_detach(i % 16, 1) == AUTO_ERR_CAPACITY) {
            saturated = 1;
            break;
        }
    }
    TEST_ASSERT(saturated == 1);
    auto_runtime_set_audio_active(false); /* flushes queue */

#if !defined(_WIN32)
    /* 2. Concurrent audio thread + control thread attach/detach/create/destroy stress */
    lifecycle_stress_ctx_t ctx = { .stop = 0 };
    auto_runtime_set_audio_active(true);
    pthread_t th;
    TEST_ASSERT(pthread_create(&th, NULL, lifecycle_audio_worker, &ctx) == 0);

    for (int iter = 0; iter < 500; iter++) {
        int v = iter % 16;
        auto_instance_t *inst = auto_instance_create(&def);
        if (inst) {
            (void)auto_lane_attach(v, 1, inst);
            (void)auto_lane_start(v, 1, 0);
            (void)sk3_env_adsr_set(v, 0, SYNTH_OP_AMP_ENV, 0.005f, 0.02f, 0.5f, 0.05f, 0);
            (void)auto_lane_detach(v, 1);
            auto_instance_destroy(inst);
        }
        if ((iter % 32) == 0) usleep(100);
    }

    atomic_store_explicit(&ctx.stop, 1, memory_order_release);
    pthread_join(th, NULL);
    auto_runtime_set_audio_active(false);
#endif

    synth_free();
    synth_config_defaults();
    synth_init(4);
    printf("PASS: test_p1_4_concurrent_lifecycle_and_saturation\n");
    return 0;
}

static int test_p1_4_audio_active_attach_copy_trigger_release(void) {
    printf("Running test_p1_4_audio_active_attach_copy_trigger_release...\n");
    synth_free();
    synth_config_defaults();
    synth_init(8);
    wave_table_init(0);
    voice_init();

    /* Simulate live audio active while script sets ADSR, copies to pool clone,
       triggers, and releases before/across audio callbacks. */
    auto_runtime_set_audio_active(true);

    TEST_ASSERT(sk3_env_adsr_set(0, 0, SYNTH_OP_AMP_ENV,
                                 0.004f, 0.02f, 0.5f, 0.05f, 0) == AUTO_OK);
    TEST_ASSERT(sk3_env_copy_lane(1, 0, 0) == AUTO_OK);
    TEST_ASSERT(envelope_is_flat(0) == 0);
    TEST_ASSERT(envelope_is_flat(1) == 0);

    /* Trigger clone voice 1 before any audio block drains the queue */
    TEST_ASSERT(envelope_velocity(1, 0.75f) == 0);
    TEST_ASSERT(SK_ENG_SV(&skred_global_engine).use_amp_envelope[1] == 1);

    float out[128 * 2];
    int blocks_hold = (48000 / 10) / 128; /* 100ms -> should reach sustain ~0.5 */
    for (int b = 0; b < blocks_hold; b++) {
        synth_capture(&skred_global_engine, out, NULL, 128, 2, 0, NULL);
    }
    TEST_ASSERT(SK_ENG_SV(&skred_global_engine).amp_env_val[1] > 0.35f && SK_ENG_SV(&skred_global_engine).amp_env_val[1] < 0.65f);

    /* Release clone voice 1 and verify it decays cleanly to 0 */
    TEST_ASSERT(envelope_velocity(1, 0.0f) == 0);
    int blocks_rel = (48000 / 5) / 128; /* 200ms > 50ms release */
    for (int b = 0; b < blocks_rel; b++) {
        synth_capture(&skred_global_engine, out, NULL, 128, 2, 0, NULL);
    }
    TEST_ASSERT(SK_ENG_SV(&skred_global_engine).amp_env_val[1] < 0.01f);
    const auto_lane_t *l1 = auto_lane_get(1, 0);
    TEST_ASSERT(l1 && l1->state == AUTO_LANE_STATE_COMPLETED);

    auto_runtime_set_audio_active(false);
    synth_free();
    synth_config_defaults();
    synth_init(4);
    printf("PASS: test_p1_4_audio_active_attach_copy_trigger_release\n");
    return 0;
}

int main(void) {
    printf("Running automation runtime tests...\n");
    synth_config_defaults();
    synth_init(4);

    if (test_attach_detach_and_conflict() != 0) return 1;
    if (test_four_concurrent_lanes_one_voice() != 0) return 1;
    if (test_independent_parameters_shared_def() != 0) return 1;
    if (test_ramp_interpolation() != 0) return 1;
    if (test_voice_reset_and_generation() != 0) return 1;
    if (test_scheduled_parameter_update() != 0) return 1;
    if (test_pitch_bend_relative_modulation() != 0) return 1;
    if (test_adsr_sustain_and_release() != 0) return 1;
    if (test_early_release_interrupt() != 0) return 1;
    if (test_lfo_continuous_cycling() != 0) return 1;
    if (test_legacy_envelope_adaptation_and_delay_send() != 0) return 1;
    if (test_lane_and_def_inspection() != 0) return 1;
    if (test_p1_1_zero_time_loop_validation_and_budget() != 0) return 1;
    if (test_p1_2_lane_bounds_validation() != 0) return 1;
    if (test_p1_3_voice_capacity_256_and_runtime_limit() != 0) return 1;
    if (test_p1_4_concurrent_lifecycle_and_saturation() != 0) return 1;
    if (test_p1_4_audio_active_attach_copy_trigger_release() != 0) return 1;

    synth_free();
    printf("ALL AUTOMATION RUNTIME TESTS PASSED!\n");
    return 0;
}
