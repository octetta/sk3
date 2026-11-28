#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "automation-def.h"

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
    printf("Starting Automation Definition (auto_def_*) Test Suite...\n");

    /* -------------------------------------------------------------
     * TEST 1: VALID DEFINITION & SEALING
     * ------------------------------------------------------------- */
    printf("  [1] Building valid definition with parameters and instructions...\n");
    auto_def_t def;
    TEST_ASSERT(auto_def_init(&def, 101, "filter_sweep") == AUTO_OK, "def_init valid");
    TEST_ASSERT(def.magic == AUTO_DEF_MAGIC, "magic set");
    TEST_ASSERT(!def.is_sealed, "not sealed initially");

    // Add 2 parameters: start_freq, target_freq
    int p0 = auto_def_add_param(&def, "start_freq", AUTO_PARAM_START_LATCHED, 200.0f, 20.0f, 20000.0f);
    TEST_ASSERT(p0 == 0, "param 0 added");
    int p1 = auto_def_add_param(&def, "target_freq", AUTO_PARAM_LIVE, 2000.0f, 20.0f, 20000.0f);
    TEST_ASSERT(p1 == 1, "param 1 added");
    TEST_ASSERT(def.param_count == 2, "param_count == 2");

    // Add instructions: SET filter_freq, WAIT 0.1s, RAMP filter_freq to target over 0.5s, END
    TEST_ASSERT(auto_def_add_set(&def, SYNTH_OP_FILTER_FREQ, auto_operand_param(0)) == AUTO_OK, "add_set param 0");
    TEST_ASSERT(auto_def_add_wait(&def, auto_operand_const(0.1f)) == AUTO_OK, "add_wait 0.1s");
    TEST_ASSERT(auto_def_add_ramp(&def, SYNTH_OP_FILTER_FREQ, AUTO_CURVE_QUADRATIC,
                                  auto_operand_const(0.5f), auto_operand_param(1)) == AUTO_OK, "add_ramp param 1");
    TEST_ASSERT(auto_def_add_end(&def) == AUTO_OK, "add_end");
    TEST_ASSERT(def.instr_count == 4, "instr_count == 4");

    // Seal definition
    TEST_ASSERT(auto_def_seal(&def) == AUTO_OK, "def_seal succeeded");
    TEST_ASSERT(def.is_sealed, "def is sealed");
    TEST_ASSERT(def.dest_mask == SYNTH_DEST_MASK_FILTER_FREQ, "dest_mask has filter_freq");

    // Attempt mutation after seal
    TEST_ASSERT(auto_def_add_wait(&def, auto_operand_const(1.0f)) == AUTO_ERR_ALREADY_SEALED, "mutation rejected after seal");
    TEST_ASSERT(auto_def_add_param(&def, "p", AUTO_PARAM_LIVE, 1, 0, 10) == AUTO_ERR_ALREADY_SEALED, "add_param rejected after seal");
    TEST_ASSERT(auto_def_seal(&def) == AUTO_ERR_ALREADY_SEALED, "reseal rejected");

    /* -------------------------------------------------------------
     * TEST 2: PARAMETER VALIDATION & BOUNDS
     * ------------------------------------------------------------- */
    printf("  [2] Testing parameter validation and errors...\n");
    auto_def_t def_bad;
    auto_def_init(&def_bad, 102, "bad_params");

    TEST_ASSERT(auto_def_add_param(&def_bad, NULL, AUTO_PARAM_LIVE, 0, 0, 10) == AUTO_ERR_MALFORMED, "reject NULL name");
    TEST_ASSERT(auto_def_add_param(&def_bad, "", AUTO_PARAM_LIVE, 0, 0, 10) == AUTO_ERR_MALFORMED, "reject empty name");
    TEST_ASSERT(auto_def_add_param(&def_bad, "p", AUTO_PARAM_LIVE, 15, 0, 10) == AUTO_ERR_MALFORMED, "reject default > max");
    TEST_ASSERT(auto_def_add_param(&def_bad, "p", AUTO_PARAM_LIVE, -5, 0, 10) == AUTO_ERR_MALFORMED, "reject default < min");
    TEST_ASSERT(auto_def_add_param(&def_bad, "p", AUTO_PARAM_LIVE, 5, 10, 0) == AUTO_ERR_MALFORMED, "reject min > max");
    TEST_ASSERT(auto_def_add_param(&def_bad, "p", AUTO_PARAM_LIVE, NAN, 0, 10) == AUTO_ERR_MALFORMED, "reject NaN default");

    // Fill to capacity (8 params)
    for (int i = 0; i < AUTO_MAX_PARAMS; i++) {
        char name[16];
        snprintf(name, sizeof(name), "p%d", i);
        TEST_ASSERT(auto_def_add_param(&def_bad, name, AUTO_PARAM_LIVE, 1.0f, 0.0f, 10.0f) == i, "add param up to max");
    }
    TEST_ASSERT(auto_def_add_param(&def_bad, "overflow", AUTO_PARAM_LIVE, 1, 0, 10) == AUTO_ERR_OVERFLOW, "9th param overflow");

    /* -------------------------------------------------------------
     * TEST 3: INSTRUCTION CAPACITY OVERFLOW
     * ------------------------------------------------------------- */
    printf("  [3] Testing instruction capacity overflow...\n");
    auto_def_t def_instr_cap;
    auto_def_init(&def_instr_cap, 103, "cap_test");

    for (int i = 0; i < AUTO_MAX_INSTRUCTIONS; i++) {
        TEST_ASSERT(auto_def_add_wait(&def_instr_cap, auto_operand_const(0.01f)) == AUTO_OK, "fill instruction capacity");
    }
    TEST_ASSERT(auto_def_add_wait(&def_instr_cap, auto_operand_const(0.01f)) == AUTO_ERR_OVERFLOW, "33rd instruction overflow");

    /* -------------------------------------------------------------
     * TEST 4: INVALID OPERAND & DESTINATION ON SEAL
     * ------------------------------------------------------------- */
    printf("  [4] Testing invalid operand reference and destination checks...\n");
    auto_def_t def_invalid;
    auto_def_init(&def_invalid, 104, "invalid_ops");
    // Reference parameter 5 when 0 parameters declared
    auto_def_add_set(&def_invalid, SYNTH_OP_PITCH, auto_operand_param(5));
    TEST_ASSERT(auto_def_seal(&def_invalid) == AUTO_ERR_INVALID_PARAM, "seal rejects out-of-bounds param reference");

    // Invalid destination
    auto_def_t def_dest;
    auto_def_init(&def_dest, 105, "invalid_dest");
    TEST_ASSERT(auto_def_add_set(&def_dest, (synth_op_id_t)99, auto_operand_const(1.0f)) == AUTO_ERR_INVALID_DEST, "add_set rejects invalid dest");

    /* -------------------------------------------------------------
     * TEST 5: REGISTRY LIFECYCLE
     * ------------------------------------------------------------- */
    printf("  [5] Testing definition registry...\n");
    auto_registry_init();
    TEST_ASSERT(auto_registry_count() == 0, "registry empty initially");

    // Cannot register unsealed definition
    auto_def_t unsealed;
    auto_def_init(&unsealed, 201, "unsealed");
    auto_def_add_wait(&unsealed, auto_operand_const(1.0f));
    TEST_ASSERT(auto_registry_register(&unsealed) == AUTO_ERR_NOT_SEALED, "reject unsealed in registry");

    // Register sealed definition
    TEST_ASSERT(auto_registry_register(&def) >= 0, "registered def 101");
    TEST_ASSERT(auto_registry_count() == 1, "registry count is 1");

    // Find by ID and name
    const auto_def_t *found_id = auto_registry_find(101);
    TEST_ASSERT(found_id != NULL && found_id->def_id == 101, "found by ID");
    const auto_def_t *found_name = auto_registry_find_by_name("filter_sweep");
    TEST_ASSERT(found_name != NULL && strcmp(found_name->name, "filter_sweep") == 0, "found by name");
    TEST_ASSERT(auto_registry_find(999) == NULL, "find non-existent ID returns NULL");
    TEST_ASSERT(auto_registry_find_by_name("ghost") == NULL, "find non-existent name returns NULL");

    // Clear registry
    auto_registry_clear();
    TEST_ASSERT(auto_registry_count() == 0, "registry cleared");

    /* -------------------------------------------------------------
     * TEST 6: TEXT COMPILER FRONTEND (auto_compile_dsl)
     * ------------------------------------------------------------- */
    printf("  [6] Testing text compiler frontend (auto_compile_dsl)...\n");
    auto_def_t dsl_def;
    char err_buf[256];
    const char *dsl_valid = "[ param freq 440 20 20000, set pitch freq, ramp filter 2000 in 0.25 quad, wait 0.1, trig 0.8, release, loop 0 2 ]";
    int compile_res = auto_compile_dsl(&dsl_def, 301, "dsl_test", dsl_valid, err_buf, sizeof(err_buf));
    TEST_ASSERT(compile_res == AUTO_OK, "compile valid DSL succeeded");
    TEST_ASSERT(dsl_def.is_sealed, "compiled def is sealed");
    TEST_ASSERT(dsl_def.param_count == 1, "1 param declared");
    TEST_ASSERT((dsl_def.dest_mask & SYNTH_DEST_MASK_PITCH) != 0, "pitch in dest_mask");
    TEST_ASSERT((dsl_def.dest_mask & SYNTH_DEST_MASK_FILTER_FREQ) != 0, "filter in dest_mask");

    // Diagnostic on unknown destination
    auto_def_t dsl_bad;
    int err_res = auto_compile_dsl(&dsl_bad, 302, "bad_dest", "[ set fluxcapacitor 9000 ]", err_buf, sizeof(err_buf));
    TEST_ASSERT(err_res == AUTO_ERR_INVALID_DEST, "rejects unknown destination");
    TEST_ASSERT(strlen(err_buf) > 0, "populates error diagnostic message");

    /* -------------------------------------------------------------
     * TEST 7: SECTION 9 SUSTAIN & ADSR GENERATOR TESTS
     * ------------------------------------------------------------- */
    printf("  [7] Testing Section 9 sustain opcode and ADSR generator...\n");
    auto_def_t adsr_def;
    int adsr_res = auto_def_init_adsr(&adsr_def, 401, "auto_adsr", SYNTH_OP_AMP,
                                      -90.0f, 0.0f, 0.05f, -6.0f, 0.1f, -90.0f, 0.2f, AUTO_CURVE_EXPONENTIAL);
    TEST_ASSERT(adsr_res == AUTO_OK, "auto_def_init_adsr succeeded");
    TEST_ASSERT(adsr_def.is_sealed, "adsr_def is sealed");
    TEST_ASSERT(adsr_def.sustain_instr == 3, "sustain_instr points to index 3");
    TEST_ASSERT(adsr_def.instructions[3].opcode == AUTO_INSTR_SUSTAIN, "opcode is AUTO_INSTR_SUSTAIN");
    TEST_ASSERT(adsr_def.dest_mask == SYNTH_DEST_MASK_AMP, "dest_mask is amp");

    // DSL compilation with sustain and bend
    auto_def_t dsl_adsr;
    int dsl_res = auto_compile_dsl(&dsl_adsr, 402, "dsl_bend_env",
                                   "[ ramp bend 1.0 0.02, ramp bend 0.2 0.08, sustain, ramp bend 0.0 0.15 ]",
                                   err_buf, sizeof(err_buf));
    TEST_ASSERT(dsl_res == AUTO_OK, "compile DSL with sustain and bend succeeded");
    TEST_ASSERT(dsl_adsr.sustain_instr == 2, "dsl sustain_instr is at index 2");
    TEST_ASSERT((dsl_adsr.dest_mask & SYNTH_DEST_MASK_PITCH_BEND) != 0, "dest_mask has pitch_bend");

    // DSL compilation with adsr macro
    auto_def_t dsl_macro;
    int macro_res = auto_compile_dsl(&dsl_macro, 403, "dsl_macro_env",
                                     "[ adsr filter 200 8000 0.03 1500 0.1 200 0.3 exp ]",
                                     err_buf, sizeof(err_buf));
    TEST_ASSERT(macro_res == AUTO_OK, "compile DSL with adsr macro succeeded");
    TEST_ASSERT(dsl_macro.sustain_instr == 3, "macro sustain_instr is at index 3");
    TEST_ASSERT((dsl_macro.dest_mask & SYNTH_DEST_MASK_FILTER_FREQ) != 0, "dest_mask has filter_freq");

    /* -------------------------------------------------------------
     * TEST 8: SECTION 9 PHASE 2 LFO PERIODIC MODULATOR TESTS
     * ------------------------------------------------------------- */
    printf("  [8] Testing Section 9 Phase 2 LFO generator and DSL...\n");
    auto_def_t lfo_def;
    int lfo_res = auto_def_init_lfo(&lfo_def, 501, "vibrato_lfo", SYNTH_OP_PITCH_BEND,
                                    5.0f, 0.0f, 0.25f, AUTO_LFO_SINE);
    TEST_ASSERT(lfo_res == AUTO_OK, "auto_def_init_lfo succeeded");
    TEST_ASSERT(lfo_def.is_sealed, "lfo_def is sealed");
    TEST_ASSERT(lfo_def.dest_mask == SYNTH_DEST_MASK_PITCH_BEND, "dest_mask is pitch_bend");
    TEST_ASSERT(lfo_def.instructions[3].opcode == AUTO_INSTR_LOOP, "loop opcode at end of LFO cycle");

    // DSL compilation of LFO
    auto_def_t dsl_lfo;
    int dsl_lfo_res = auto_compile_dsl(&dsl_lfo, 502, "filter_wah_lfo",
                                       "[ lfo filter 2.0 2500 1200 quad ]",
                                       err_buf, sizeof(err_buf));
    TEST_ASSERT(dsl_lfo_res == AUTO_OK, "compile DSL lfo succeeded");
    TEST_ASSERT(dsl_lfo.is_sealed, "dsl_lfo is sealed");
    TEST_ASSERT((dsl_lfo.dest_mask & SYNTH_DEST_MASK_FILTER_FREQ) != 0, "dest_mask has filter_freq");
    TEST_ASSERT(dsl_lfo.instructions[3].opcode == AUTO_INSTR_LOOP, "loop instruction present");

    // DSL square LFO
    auto_def_t dsl_sqr;
    int sqr_res = auto_compile_dsl(&dsl_sqr, 503, "sqr_lfo",
                                   "[ lfo pwm 1.0 0.5 0.3 square ]",
                                   err_buf, sizeof(err_buf));
    TEST_ASSERT(sqr_res == AUTO_OK, "compile square lfo succeeded");
    TEST_ASSERT(dsl_sqr.is_sealed, "dsl_sqr is sealed");
    TEST_ASSERT((dsl_sqr.dest_mask & SYNTH_DEST_MASK_PWM) != 0, "dest_mask has pwm");
    TEST_ASSERT(dsl_sqr.instructions[4].opcode == AUTO_INSTR_LOOP, "loop instruction present for square LFO");

    // DSL Delay Send ADSR & LFO
    auto_def_t dsl_delay;
    int del_res = auto_compile_dsl(&dsl_delay, 504, "echo_throw",
                                   "[ adsr delay_send 0.01 0.05 0.3 0.1 ]",
                                   err_buf, sizeof(err_buf));
    TEST_ASSERT(del_res == AUTO_OK, "compile delay_send adsr succeeded");
    TEST_ASSERT(dsl_delay.is_sealed, "dsl_delay is sealed");
    TEST_ASSERT((dsl_delay.dest_mask & SYNTH_DEST_MASK_DELAY_SEND) != 0, "dest_mask has delay_send");

    auto_def_t dsl_delay_lfo;
    int del_lfo_res = auto_compile_dsl(&dsl_delay_lfo, 505, "echo_lfo",
                                       "[ lfo dsend 0.5 0.5 0.4 sine ]",
                                       err_buf, sizeof(err_buf));
    TEST_ASSERT(del_lfo_res == AUTO_OK, "compile dsend lfo succeeded");
    TEST_ASSERT(dsl_delay_lfo.is_sealed, "dsl_delay_lfo is sealed");
    TEST_ASSERT((dsl_delay_lfo.dest_mask & SYNTH_DEST_MASK_DELAY_SEND) != 0, "dest_mask has dsend");

    printf("\nAll %d automation definition tests passed successfully!\n", g_pass);
    return 0;
}
