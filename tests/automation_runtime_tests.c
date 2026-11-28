#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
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
    sv.freq[voice] = 100.0f;
    sv.filter_freq[voice] = 200.0f;
    sv.pulse_width[voice] = 0.5f;
    sv.user_amp[voice] = 0.0f;

    auto_runtime_step_sample(99, voice);
    TEST_ASSERT(sv.freq[voice] == 100.0f);

    // At sample 100, all 4 instructions fire simultaneously
    auto_runtime_step_sample(100, voice);
    TEST_ASSERT(sv.freq[voice] == 330.0f);
    TEST_ASSERT(sv.filter_freq[voice] == 1500.0f);
    TEST_ASSERT(fabsf(sv.pulse_width[voice] - 0.75f) < 1e-5f);
    TEST_ASSERT(fabsf(sv.user_amp[voice] - (-6.0f)) < 1e-5f);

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

    TEST_ASSERT(sv.freq[0] == 220.0f);
    TEST_ASSERT(sv.freq[1] == 880.0f);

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
    TEST_ASSERT(sv.freq[voice] == 100.0f);

    // Halfway at sample 500: (500 - 0) / 1000 = 0.5 -> 100 + 0.5 * 400 = 300 Hz
    auto_runtime_step_sample(500, voice);
    TEST_ASSERT(fabsf(sv.freq[voice] - 300.0f) < 1.0f);

    // At sample 1000: ramp completes at 500 Hz
    auto_runtime_step_sample(1000, voice);
    TEST_ASSERT(fabsf(sv.freq[voice] - 500.0f) < 1e-4f);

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
    sv.freq[voice] = 123.0f;
    auto_runtime_step_sample(0, voice);
    TEST_ASSERT(sv.freq[voice] == 123.0f); // Did not overwrite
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
    TEST_ASSERT(sv.filter_freq[voice] == 2400.0f);

    auto_runtime_free();
    printf("PASS: test_scheduled_parameter_update\n");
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

    synth_free();
    printf("ALL AUTOMATION RUNTIME TESTS PASSED!\n");
    return 0;
}
