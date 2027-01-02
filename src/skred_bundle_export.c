#include "api.h"
#include "skred_bundle.h"
#include "synth.h"
#include "synth-state.h"
#include "synth-internal.h"
#include "seq.h"
#include "seq-internal.h"
#include "automation-runtime.h"
#include "skode.h"
#include "skode_dict_gen.h"
#include "container.h"
#include "miniz_tdef.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void append_step_op(skb_op_t *ops, uint16_t *count, uint16_t voice,
                           synth_op_id_t op_id, float val) {
    if (*count >= SKB_MAX_OPS_PER_STEP) return;
    ops[*count].voice = voice;
    ops[*count].op_id = (uint8_t)op_id;
    ops[*count].value = val;
    (*count)++;
}

static void emit_release_with_links(const skred_engine_t *eng, skb_op_t *ops, uint16_t *count, uint16_t voice) {
    append_step_op(ops, count, voice, SYNTH_OP_RELEASE, 0.0f);
    for (int li = 0; li < SYNTH_VOICE_LINKS_MAX; li++) {
        int lv = SK_ENG_SV_C(eng).link_velo[li][voice];
        if (lv >= 0) append_step_op(ops, count, (uint16_t)lv, SYNTH_OP_RELEASE, 0.0f);
    }
}

static void emit_trigger_with_links(const skred_engine_t *eng, skb_op_t *ops, uint16_t *count, uint16_t voice, float vel) {
    append_step_op(ops, count, voice, SYNTH_OP_TRIGGER, vel);
    for (int li = 0; li < SYNTH_VOICE_LINKS_MAX; li++) {
        int lv = SK_ENG_SV_C(eng).link_velo[li][voice];
        if (lv >= 0) append_step_op(ops, count, (uint16_t)lv, SYNTH_OP_TRIGGER, vel);
    }
}

static void emit_pitch_with_links(const skred_engine_t *eng, skb_op_t *ops, uint16_t *count, uint16_t voice,
                                  double note, double cents) {
    double vp = note + (double)SK_ENG_SV_C(eng).midi_transpose[voice];
    double vc = cents + (double)SK_ENG_SV_C(eng).midi_cents[voice];
    append_step_op(ops, count, voice, SYNTH_OP_PITCH, (float)midi2hz(vp, vc));
    for (int li = 0; li < SYNTH_VOICE_LINKS_MAX; li++) {
        int lm = SK_ENG_SV_C(eng).link_midi[li][voice];
        if (lm >= 0) {
            double lp = note + (double)SK_ENG_SV_C(eng).midi_transpose[lm];
            double lc = cents + (double)SK_ENG_SV_C(eng).midi_cents[lm];
            append_step_op(ops, count, (uint16_t)lm, SYNTH_OP_PITCH, (float)midi2hz(lp, lc));
        }
    }
}

int skred_bundle_export_file_ctx(skred_engine_t *eng, sk_seq_state_t *sq, const char *out_path, int initial_scene) {
    if (!eng) eng = &skred_global_engine;
    if (!sq) sq = &skred_global_seq;
    if (!out_path || !out_path[0]) return -1;

    size_t cap = 16 * 1024 * 1024;
    uint8_t *buf = (uint8_t *)malloc(cap);
    if (!buf) return -1;

    skred_bundle_writer_t w;
    skred_bundle_writer_init(&w, buf, cap);

    /* 1. Export only user/procedural wavetables referenced by a configured voice (16-bit compact PCM) */
    uint8_t wave_used[1024];
    memset(wave_used, 0, sizeof(wave_used));
    if (SK_ENG_SV(eng).wave_table_index) {
        for (int v = 0; v < SK_ENG_CFG_C(eng).voice_max; v++) {
            int wi = SK_ENG_SV(eng).wave_table_index[v];
            if (wi >= 16 && wi < 1024) wave_used[wi] = 1;
        }
    }
    if (SK_ENG_SW(eng).data && SK_ENG_SW(eng).size && SK_ENG_SW(eng).is_heap) {
        for (int wi = 16; wi < SK_ENG_CFG_C(eng).wave_table_max && wi < 1024; wi++) {
            if (wave_used[wi] && SK_ENG_SW(eng).data[wi] && SK_ENG_SW(eng).size[wi] > 0 && SK_ENG_SW(eng).is_heap[wi]) {
                uint8_t os = (SK_ENG_SW(eng).one_shot && SK_ENG_SW(eng).one_shot[wi]) ? 1 : 0;
                if (skred_bundle_write_wave_i16(&w, (uint16_t)wi, os,
                                                (uint32_t)synth_sample_rate_get(),
                                                (uint32_t)SK_ENG_SW(eng).size[wi], SK_ENG_SW(eng).data[wi]) != 0) {
                    fprintf(stderr, "skred_bundle_export_file: write_wave(%d, size=%d) overflow at pos=%zu\n",
                            wi, SK_ENG_SW(eng).size[wi], w.pos);
                    free(buf);
                    return -1;
                }
            }
        }
    }

    /* 2. Export configured voices */
    for (int v = 0; v < SK_ENG_CFG_C(eng).voice_max; v++) {
        int configured = voice_is_configured_gen_ctx(eng, v);
        if (!configured && SK_ENG_SV(eng).wave_table_index && SK_ENG_SV(eng).wave_table_index[v] != 0) configured = 1;
        if (!configured && SK_ENG_SV(eng).record_pending && atomic_load_int(&SK_ENG_SV(eng).record_pending[v]) > 0) configured = 1;
        if (!configured && SK_ENG_SV(eng).delay_send && SK_ENG_SV(eng).delay_send[v] > 0.0f) configured = 1;
        if (!configured) continue;

        skb_voice_patch_t vp;
        memset(&vp, 0, sizeof(vp));
        vp.voice = (uint16_t)v;
        vp.wave_slot = SK_ENG_SV(eng).wave_table_index ? (uint16_t)SK_ENG_SV(eng).wave_table_index[v] : 0;
        vp.one_shot = (SK_ENG_SV(eng).one_shot && SK_ENG_SV(eng).one_shot[v]) ? 1 : 0;
        vp.filter_mode = SK_ENG_SV(eng).filter_mode ? (uint8_t)SK_ENG_SV(eng).filter_mode[v] : 0;
        vp.fm_mode = SK_ENG_SV(eng).freq_mod_mode ? (uint8_t)SK_ENG_SV(eng).freq_mod_mode[v] : 0;
        vp.link_voice = SK_ENG_SV(eng).link_trig ? (int16_t)SK_ENG_SV(eng).link_trig[v] : -1;
        vp.fm_mod_osc = SK_ENG_SV(eng).freq_mod_osc ? (int16_t)SK_ENG_SV(eng).freq_mod_osc[v] : -1;
        vp.am_mod_osc = SK_ENG_SV(eng).amp_mod_osc ? (int16_t)SK_ENG_SV(eng).amp_mod_osc[v] : -1;
        vp.cz_mod_osc = SK_ENG_SV(eng).cz_mod_osc ? (int16_t)SK_ENG_SV(eng).cz_mod_osc[v] : -1;
        if (!sk3_env_adsr_get(v, 0, &vp.attack, &vp.decay, &vp.sustain, &vp.release)) {
            vp.attack = 0.0f;
            vp.decay = 0.0f;
            vp.sustain = 1.0f;
            vp.release = 0.0f;
        }
        vp.filter_freq = SK_ENG_SV(eng).filter_freq ? SK_ENG_SV(eng).filter_freq[v] : 1000.0f;
        vp.filter_res = SK_ENG_SV(eng).filter_res ? SK_ENG_SV(eng).filter_res[v] : 0.0f;
        vp.filter_drive = SK_ENG_SV(eng).filter_drive ? SK_ENG_SV(eng).filter_drive[v] : 0.0f;
        vp.fm_depth = SK_ENG_SV(eng).freq_mod_depth ? SK_ENG_SV(eng).freq_mod_depth[v] : 0.0f;
        vp.am_depth = SK_ENG_SV(eng).amp_mod_depth ? SK_ENG_SV(eng).amp_mod_depth[v] : 0.0f;
        vp.cz_depth = SK_ENG_SV(eng).cz_mod_depth ? SK_ENG_SV(eng).cz_mod_depth[v] : 0.0f;
        vp.fm_feedback = SK_ENG_SV(eng).freq_mod_feedback ? SK_ENG_SV(eng).freq_mod_feedback[v] : 0.0f;
        vp.pan = SK_ENG_SV(eng).pan ? SK_ENG_SV(eng).pan[v] : 0.0f;
        vp.delay_send = SK_ENG_SV(eng).delay_send ? SK_ENG_SV(eng).delay_send[v] : 0.0f;
        vp.chorus_send = SK_ENG_SV(eng).chorus_send ? SK_ENG_SV(eng).chorus_send[v] : 0.0f;
        vp.reverb_send = SK_ENG_SV(eng).reverb_send ? SK_ENG_SV(eng).reverb_send[v] : 0.0f;
        vp.amp_linear = SK_ENG_SV(eng).amp ? SK_ENG_SV(eng).amp[v] : 1.0f;
        vp.freq_hz = SK_ENG_SV(eng).freq ? SK_ENG_SV(eng).freq[v] : 440.0f;
        vp.record_track = SK_ENG_SV(eng).record_pending ? (uint8_t)atomic_load_int(&SK_ENG_SV(eng).record_pending[v]) : 0;
        vp.muted = (SK_ENG_SV(eng).disconnect && SK_ENG_SV(eng).disconnect[v]) ? 1 : 0;
        vp.cz_mode = SK_ENG_SV(eng).cz_mode ? (uint8_t)SK_ENG_SV(eng).cz_mode[v] : 0;
        vp.quantize = SK_ENG_SV(eng).quantize ? (int32_t)SK_ENG_SV(eng).quantize[v] : 0;
        vp.pulse_width = SK_ENG_SV(eng).pulse_width ? SK_ENG_SV(eng).pulse_width[v] : 0.5f;
        vp.cz_distortion = SK_ENG_SV(eng).cz_distortion ? SK_ENG_SV(eng).cz_distortion[v] : 0.0f;
        vp.fm_adder = SK_ENG_SV(eng).freq_mod_adder ? SK_ENG_SV(eng).freq_mod_adder[v] : 0.0f;
        vp.am_adder = SK_ENG_SV(eng).amp_mod_adder ? SK_ENG_SV(eng).amp_mod_adder[v] : 0.0f;
        vp.glissando_mode = SK_ENG_SV(eng).glissando_mode ? (uint8_t)SK_ENG_SV(eng).glissando_mode[v] : 0;
        vp.glissando_time = SK_ENG_SV(eng).glissando_time ? SK_ENG_SV(eng).glissando_time[v] : 0.0f;
        vp.filter_env_depth = (SK_ENG_SV(eng).use_filter_envelope && SK_ENG_SV(eng).use_filter_envelope[v] && SK_ENG_SV(eng).filter_env_depth) ? SK_ENG_SV(eng).filter_env_depth[v] : 0.0f;
        vp.freq_env_depth = (SK_ENG_SV(eng).use_freq_envelope && SK_ENG_SV(eng).use_freq_envelope[v] && SK_ENG_SV(eng).freq_env_depth) ? SK_ENG_SV(eng).freq_env_depth[v] : 0.0f;
        vp.cz_env_depth = (SK_ENG_SV(eng).use_cz_envelope && SK_ENG_SV(eng).use_cz_envelope[v] && SK_ENG_SV(eng).cz_env_depth) ? SK_ENG_SV(eng).cz_env_depth[v] : 0.0f;
        vp.pwm_env_depth = (SK_ENG_SV(eng).use_pwm_envelope && SK_ENG_SV(eng).use_pwm_envelope[v] && SK_ENG_SV(eng).pwm_env_depth) ? SK_ENG_SV(eng).pwm_env_depth[v] : 0.0f;
        for (int l = 0; l < 4; l++) {
            vp.env_lane_valid[l] = (uint8_t)sk3_env_adsr_get(v, l + 1,
                &vp.env_lane_a[l], &vp.env_lane_d[l], &vp.env_lane_s[l], &vp.env_lane_r[l]);
        }
        for (int l = 0; l < 8; l++) {
            vp.link_midi[l] = (l < SYNTH_VOICE_LINKS_MAX) ? (int16_t)SK_ENG_SV(eng).link_midi[l][v] : -1;
            vp.link_velo[l] = (l < SYNTH_VOICE_LINKS_MAX) ? (int16_t)SK_ENG_SV(eng).link_velo[l][v] : -1;
            vp.link_sync[l] = (l < SYNTH_VOICE_LINKS_MAX) ? (int16_t)SK_ENG_SV(eng).link_sync[l][v] : -1;
        }
        vp.ring_osc = (int16_t)SK_ENG_SV(eng).ring_osc[v];

        if (skred_bundle_write_voice_patch(&w, &vp) != 0) {
            free(buf);
            return -1;
        }
        if (SK_ENG_SV(eng).text[v][0] != '\0') {
            if (skred_bundle_write_voice_name(&w, (uint16_t)v, SK_ENG_SV(eng).text[v]) != 0) {
                free(buf);
                return -1;
            }
        }
        if (SK_ENG_SV_C(eng).grain_enable && SK_ENG_SV_C(eng).grain_enable[v]) {
            skb_voice_grain_t vg = {
                .voice = (uint16_t)v,
                .enable = 1,
                .size_ms = SK_ENG_SV_C(eng).grain_size_ms ? SK_ENG_SV_C(eng).grain_size_ms[v] : 25.0f,
                .pitch = SK_ENG_SV_C(eng).grain_pitch ? SK_ENG_SV_C(eng).grain_pitch[v] : 1.0f,
                .tempo = SK_ENG_SV_C(eng).grain_tempo ? SK_ENG_SV_C(eng).grain_tempo[v] : 1.0f,
                .jitter_ms = SK_ENG_SV_C(eng).grain_jitter_ms ? SK_ENG_SV_C(eng).grain_jitter_ms[v] : 0.0f,
            };
            if (skred_bundle_write_voice_grain(&w, &vg) != 0) {
                free(buf);
                return -1;
            }
        }
    }

    /* 3. Export global FX & active delay buses */
    skb_delay_bus_t dbuses[DELAY_BUS_COUNT];
    uint8_t dcount = 0;
    for (int b = 0; b < DELAY_BUS_COUNT; b++) {
        int coarse = 0, fine = 0, fb = 0, mf = 0, md = 0, lvl = 0;
        int damp = 0, hp = 0;
        delay_params_get(eng, b, &coarse, &fine, &fb, &mf, &md, &lvl);
        delay_damping_get(eng, b, &damp, &hp);
        if (lvl > 0 || fb > 0 || coarse > 0 || fine > 0) {
            skb_delay_bus_t *d = &dbuses[dcount++];
            memset(d, 0, sizeof(*d));
            d->bus = (uint8_t)b;
            d->coarse = (uint8_t)coarse;
            d->fine = (uint8_t)fine;
            d->feedback = (uint8_t)fb;
            d->mod_freq = (uint8_t)mf;
            d->mod_depth = (uint8_t)md;
            d->level = (uint8_t)lvl;
            d->damping = (uint8_t)damp;
            d->hp = (uint8_t)hp;
            d->pingpong = (uint8_t)delay_pingpong_get(eng, b);
            d->freeze = (uint8_t)delay_freeze_get(eng, b);
        }
    }
    float cr = 0.0f, cd = 0.0f, cl = 0.0f, cf = 0.0f;
    int rtype = 1;
    float rl = 0.0f, rd = 0.0f, rr = 0.0f;
    chorus_bus_get_ctx(eng, &cr, &cd, &cl, &cf);
    reverb_bus_get_ctx(eng, &rtype, &rl, &rd, &rr);
    skb_fx_t fx = {
        .chorus_on = (cl > 0.0f) ? 1 : 0,
        .reverb_on = (rl > 0.0f) ? 1 : 0,
        .limiter_on = synth_master_limiter_enabled_ctx(eng) ? 1 : 0,
        .chorus_rate = cr,
        .chorus_depth = cd,
        .chorus_level = cl,
        .chorus_feedback = cf,
        .reverb_type = (uint8_t)rtype,
        .reverb_level = rl,
        .reverb_damp = rd,
        .reverb_room = rr,
        .limiter_ceiling_db = synth_master_limiter_ceiling_db_ctx(eng),
        .delay_count = dcount,
        .delays = dbuses,
    };
    if (skred_bundle_write_fx(&w, &fx) != 0) {
        free(buf);
        return -1;
    }

    /* 4. Export compiled patterns */
    int skipped_ops = 0;
    int skipped_streams = 0;
    uint16_t first_skipped_op = 0;
    int poly_keys[SKRED_POLY_POOL_MAX][256];
    int poly_rr[SKRED_POLY_POOL_MAX];
    for (int pi = 0; pi < SKRED_POLY_POOL_MAX; pi++) {
        poly_rr[pi] = 0;
        for (int ki = 0; ki < 256; ki++) poly_keys[pi][ki] = -1;
    }
    for (int p = 0; p < PATTERNS_MAX; p++) {
        int plen = sq->pattern_length[p];
        if (plen <= 0 || plen > STEP_MAX) continue;

        skb_step_desc_t *steps = (skb_step_desc_t *)calloc((size_t)plen, sizeof(skb_step_desc_t));
        skb_op_t *op_pool = (skb_op_t *)calloc((size_t)plen * SKB_MAX_OPS_PER_STEP, sizeof(skb_op_t));
        if (!steps || !op_pool) {
            free(steps);
            free(op_pool);
            free(buf);
            return -1;
        }

        uint16_t cur_voice = 0;
        for (int si = 0; si < ANDS_VAR_MAX; si++) {
            skode_stream_pos_ctr(-1, si, 0);
        }
        for (int s = 0; s < plen; s++) {
            skb_op_t *s_ops = &op_pool[(size_t)s * SKB_MAX_OPS_PER_STEP];
            uint16_t cnt = 0;
            const event_program_t *prog = seq_step_program(p, s);
            if (prog) {
                double *vbank = sk_container_var_bank(-1);
                for (uint16_t k = 0; k < prog->count; k++) {
                    opcode_event_t oc_res = prog->op[k].opcode;
                    const opcode_event_t *oc = &oc_res;
                    for (int ai = 0; ai < oc_res.argc && ai < SEQ_OPCODE_ARG_MAX; ai++) {
                        if (oc_res.stream_mask & (1U << ai)) {
                            int s_idx = (int)oc_res.arg[ai];
                            if (s_idx >= 0 && s_idx < ANDS_VAR_MAX) {
                                oc_res.arg[ai] = skode_double_to_float_note(skode_stream_pull_ctr(-1, s_idx));
                                skipped_streams++;
                            }
                        } else if ((oc_res.var_mask & (1U << ai)) && vbank) {
                            int v_idx = (int)oc_res.arg[ai];
                            if (v_idx >= 0 && v_idx < ANDS_VAR_MAX) {
                                oc_res.arg[ai] = skode_double_to_float_note(vbank[v_idx]);
                            }
                        }
                    }
                    switch (oc->code) {
                        case SKODE_OP_VOICE:
                            if (oc->argc >= 1 && oc->arg[0] >= 0.0f) {
                                cur_voice = (uint16_t)oc->arg[0];
                            }
                            break;
                        case SKODE_OP_AMP:
                        case SKODE_OP_DISCRETE_skode_clause_amp_set:
                            if (oc->argc >= 1) append_step_op(s_ops, &cnt, cur_voice, SYNTH_OP_AMP, oc->arg[0]);
                            break;
                        case SKODE_OP_FREQ:
                        case SKODE_OP_DISCRETE_skode_clause_freq_set:
                            if (oc->argc >= 1) append_step_op(s_ops, &cnt, cur_voice, SYNTH_OP_PITCH, oc->arg[0]);
                            break;
                        case SKODE_OP_MIDI_NOTE:
                        case SKODE_OP_DISCRETE_skode_clause_midi_note_1:
                        case SKODE_OP_DISCRETE_skode_clause_midi_note_2:
                            if (oc->argc >= 1) {
                                float note = oc->arg[0];
                                if (!skode_float_is_tie(note) && !isnan(note) && note >= -127.0f) {
                                    double cents = (oc->argc >= 2) ? (double)oc->arg[1] : 0.0;
                                    emit_pitch_with_links(eng, s_ops, &cnt, cur_voice,
                                                          (double)(note < 0.0f ? -note : note), cents);
                                }
                            }
                            break;
                        case SKODE_OP_INST_NOTE:
                        case SKODE_OP_DISCRETE_skode_clause_inst_note_c648:
                        case SKODE_OP_DISCRETE_skode_clause_inst_note_c649:
                        case SKODE_OP_DISCRETE_skode_clause_inst_note_c650:
                            if (oc->argc >= 1) {
                                float note = oc->arg[0];
                                float vel = (oc->argc >= 2 && oc->arg[1] > 0.0f) ? oc->arg[1] : 1.0f;
                                double cents = (oc->argc >= 3) ? (double)oc->arg[2] : 0.0;
                                if (skode_float_is_tie(note)) {
                                    /* tie: hold current note */
                                } else if (isnan(note) || note < -127.0f) {
                                    emit_release_with_links(eng, s_ops, &cnt, cur_voice);
                                } else {
                                    float pitch = note < 0.0f ? -note : note;
                                    emit_pitch_with_links(eng, s_ops, &cnt, cur_voice, (double)pitch, cents);
                                    if (note >= 0.0f) {
                                        emit_trigger_with_links(eng, s_ops, &cnt, cur_voice, vel);
                                    }
                                }
                            }
                            break;
                        case SKODE_OP_PAN:
                        case SKODE_OP_DISCRETE_skode_clause_pan_set:
                            if (oc->argc >= 1) append_step_op(s_ops, &cnt, cur_voice, SYNTH_OP_PAN, oc->arg[0]);
                            break;
                        case SKODE_OP_VELOCITY:
                        case SKODE_OP_ENVELOPE_VELOCITY:
                        case SKODE_OP_DISCRETE_skode_clause_velocity:
                            if (oc->argc >= 1 && !skode_float_is_tie(oc->arg[0])) {
                                if (isnan(oc->arg[0]) || oc->arg[0] <= 0.0f) {
                                    emit_release_with_links(eng, s_ops, &cnt, cur_voice);
                                } else {
                                    emit_trigger_with_links(eng, s_ops, &cnt, cur_voice, oc->arg[0]);
                                }
                            }
                            break;
                        case SKODE_OP_TRIGGER:
                        case SKODE_OP_DISCRETE_skode_clause_trigger_full:
                            emit_trigger_with_links(eng, s_ops, &cnt, cur_voice, 1.0f);
                            break;
                        case SKODE_OP_FILTER_FREQ:
                        case SKODE_OP_DISCRETE_skode_clause_filter_freq_set:
                            if (oc->argc >= 1) append_step_op(s_ops, &cnt, cur_voice, SYNTH_OP_FILTER_FREQ, oc->arg[0]);
                            break;
                        case SKODE_OP_FILTER_RESONANCE:
                        case SKODE_OP_DISCRETE_skode_clause_filter_res_set:
                            if (oc->argc >= 1) append_step_op(s_ops, &cnt, cur_voice, SYNTH_OP_FILTER_RES, oc->arg[0]);
                            break;
                        case SKODE_OP_PHASE_DISTORTION:
                            if (oc->argc >= 1) append_step_op(s_ops, &cnt, cur_voice, SYNTH_OP_CZ_DISTORTION, oc->arg[0]);
                            break;
                        case SKODE_OP_FREQ_BEND:
                        case SKODE_OP_DISCRETE_skode_clause_freq_bend:
                            if (oc->argc >= 1) append_step_op(s_ops, &cnt, cur_voice, SYNTH_OP_PITCH_BEND, oc->arg[0]);
                            break;
                        case SKODE_OP_AMP_BEND:
                        case SKODE_OP_DISCRETE_skode_clause_amp_bend:
                            if (oc->argc >= 1) append_step_op(s_ops, &cnt, cur_voice, SYNTH_OP_AMP_BEND, oc->arg[0]);
                            break;
                        case SKODE_OP_GLISSANDO:
                        case SKODE_OP_DISCRETE_skode_clause_glissando:
                            append_step_op(s_ops, &cnt, cur_voice, (synth_op_id_t)SKB_OP_GLISSANDO,
                                           (oc->argc >= 1 && oc->arg[0] > 0.0f) ? oc->arg[0] : 0.0f);
                            break;
                        case SKODE_OP_POLY_NOTE:
                            if (oc->argc >= 4) {
                                int pidx = (int)oc->arg[0];
                                int key = (int)oc->arg[1];
                                float note = oc->arg[2];
                                float vel = oc->arg[3] > 0.0f ? oc->arg[3] : 1.0f;
                                double cents = (oc->argc >= 5) ? (double)oc->arg[4] : 0.0;
                                if (pidx >= 0 && pidx < SKRED_POLY_POOL_MAX) {
                                    const poly_pool_t *pp = &skred_global_engine.poly_pool[pidx];
                                    if (pp->valid && pp->count > 0) {
                                        const poly_group_t *pg = &skred_global_engine.poly_group[pp->group];
                                        int width = (pg->valid && pg->width > 0) ? pg->width : 1;
                                        int lim = pp->count < 256 ? pp->count : 256;
                                        int slot = -1;
                                        for (int j = 0; j < lim; j++) {
                                            if (poly_keys[pidx][j] == key) { slot = j; break; }
                                        }
                                        if (slot < 0) {
                                            for (int j = 0; j < lim; j++) {
                                                if (poly_keys[pidx][j] < 0) { slot = j; break; }
                                            }
                                        }
                                        if (slot < 0) {
                                            slot = poly_rr[pidx] % lim;
                                            poly_rr[pidx]++;
                                        }
                                        poly_keys[pidx][slot] = key;
                                        uint16_t pv = (uint16_t)(pp->base + slot * width);
                                        double pnote = (double)(note < 0.0f ? -note : note);
                                        emit_pitch_with_links(eng, s_ops, &cnt, pv, pnote, cents);
                                        emit_trigger_with_links(eng, s_ops, &cnt, pv, vel);
                                    }
                                }
                            }
                            break;
                        case SKODE_OP_POLY_RELEASE:
                            if (oc->argc >= 2) {
                                int pidx = (int)oc->arg[0];
                                int key = (int)oc->arg[1];
                                if (pidx >= 0 && pidx < SKRED_POLY_POOL_MAX) {
                                    const poly_pool_t *pp = &skred_global_engine.poly_pool[pidx];
                                    if (pp->valid && pp->count > 0) {
                                        const poly_group_t *pg = &skred_global_engine.poly_group[pp->group];
                                        int width = (pg->valid && pg->width > 0) ? pg->width : 1;
                                        int lim = pp->count < 256 ? pp->count : 256;
                                        for (int j = 0; j < lim; j++) {
                                            if (poly_keys[pidx][j] == key) {
                                                uint16_t pv = (uint16_t)(pp->base + j * width);
                                                emit_release_with_links(eng, s_ops, &cnt, pv);
                                                poly_keys[pidx][j] = -1;
                                                break;
                                            }
                                        }
                                    }
                                }
                            }
                            break;
                        default:
                            if (!skipped_ops) first_skipped_op = oc->code;
                            skipped_ops++;
                            break;
                    }
                }
            }
            steps[s].op_count = cnt;
            steps[s].ops = s_ops;
        }

        int mod = sq->modulo[p] > 0 ? sq->modulo[p] : 1;
        int ce = sq->control_events[p] ? 1 : 0;
        int rc = skred_bundle_write_pattern(&w, (uint16_t)p, (uint16_t)mod,
                                            (uint16_t)plen, (uint8_t)ce,
                                            sq->text[p], steps);
        free(steps);
        free(op_pool);
        if (rc != 0) {
            free(buf);
            return -1;
        }
    }

    /* 5. Export scenes */
    if (skipped_ops > 0 || skipped_streams > 0) {
        fprintf(stderr,
                "# SKB1 export note: baked %d stream arg(s) statically; skipped %d non-SKB1 op(s) (first: %s/%u)\n",
                skipped_streams, skipped_ops,
                skode_opcode_name(first_skipped_op) ? skode_opcode_name(first_skipped_op) : "unknown",
                first_skipped_op);
    }
    int first_scene = -1;
    for (int sc = 0; sc < SCENE_MAX; sc++) {
        int has_pat = 0;
        int16_t pats[SCENE_LANES];
        for (int l = 0; l < SCENE_LANES; l++) {
            pats[l] = (int16_t)sq->scenes[sc].pattern[l];
            if (pats[l] >= 0) has_pat = 1;
        }
        const char *stxt = seq_scene_text_get(sc);
        if (!has_pat && (!stxt || !stxt[0])) continue;
        if (first_scene < 0) first_scene = sc;
        if (skred_bundle_write_scene(&w, (uint16_t)sc, pats,
                                     (uint16_t)sq->scenes[sc].loop_count,
                                     (int16_t)sq->scenes[sc].next_scene,
                                     stxt) != 0) {
            free(buf);
            return -1;
        }
    }

    /* 6. Transport */
    if (initial_scene < 0) {
        initial_scene = seq_scene_active_get() >= 0 ? seq_scene_active_get() : first_scene;
    }
    if (skred_bundle_write_transport(&w, tempo_bpm_get(), volume_get(),
                                     (int16_t)initial_scene) != 0) {
        free(buf);
        return -1;
    }

    size_t total = skred_bundle_writer_size(&w);
    if (total == 0) {
        fprintf(stderr, "skred_bundle_export_file: writer overflow (cap=%zu, pos=%zu)\n", cap, w.pos);
        free(buf);
        return -1;
    }

    FILE *f = fopen(out_path, "wb");
    if (!f) {
        free(buf);
        return -1;
    }
    size_t comp_len = 0;
    void *comp = tdefl_compress_mem_to_heap(buf, total, &comp_len, TDEFL_WRITE_ZLIB_HEADER | 512);
    if (comp && comp_len > 0 && comp_len + 8 < total) {
        uint8_t hdr[8] = {
            'S', 'K', 'B', 'Z',
            (uint8_t)(total & 0xFF), (uint8_t)((total >> 8) & 0xFF),
            (uint8_t)((total >> 16) & 0xFF), (uint8_t)((total >> 24) & 0xFF)
        };
        size_t w1 = fwrite(hdr, 1, 8, f);
        size_t w2 = fwrite(comp, 1, comp_len, f);
        fclose(f);
        free(comp);
        free(buf);
        return (w1 == 8 && w2 == comp_len) ? (int)(8 + comp_len) : -1;
    }
    free(comp);
    size_t written = fwrite(buf, 1, total, f);
    fclose(f);
    free(buf);
    return (written == total) ? (int)total : -1;
}

int skred_bundle_export_file(const char *out_path, int initial_scene) {
    return skred_bundle_export_file_ctx(&skred_global_engine, &skred_global_seq, out_path, initial_scene);
}
