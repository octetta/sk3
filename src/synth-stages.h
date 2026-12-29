#ifndef SKRED_SYNTH_STAGES_H
#define SKRED_SYNTH_STAGES_H

typedef struct {
    skred_engine_t *engine;
    float          *buffer;
    float          *record_frames;
    const float    *track_gain;
    const float    *capture;
    int             capture_channels;
    uint64_t       *synth_random;
    int             num_channels;
    int             frame_idx;
    uint64_t        current_sample;
    int             sample_state;
    float           sample_left;
    float           sample_right;
    float           delay_input_left[DELAY_BUS_COUNT];
    float           delay_input_right[DELAY_BUS_COUNT];
    float           chorus_input_left;
    float           chorus_input_right;
    float           reverb_input_left;
    float           reverb_input_right;
    float           record_left[RECORD_TRACK_COUNT];
    float           record_right[RECORD_TRACK_COUNT];
    float           record_dry_left;
    float           record_dry_right;
    float           record_voice_left;
    float           record_voice_right;
    int             scope_tap_source;
    int             scope_tap_index;
    float           scope_tap_left;
    float           scope_tap_right;
    uint64_t        scope_tap_write_pos;
} sk_frame_ctx_t;

static inline void stage_frame_init(sk_frame_ctx_t *fc) {
    fc->sample_left = 0.0f;
    fc->sample_right = 0.0f;
    memset(fc->delay_input_left, 0, sizeof(fc->delay_input_left));
    memset(fc->delay_input_right, 0, sizeof(fc->delay_input_right));
    fc->chorus_input_left = 0.0f;
    fc->chorus_input_right = 0.0f;
    fc->reverb_input_left = 0.0f;
    fc->reverb_input_right = 0.0f;
    memset(fc->record_left, 0, sizeof(fc->record_left));
    memset(fc->record_right, 0, sizeof(fc->record_right));
    fc->sample_state = atomic_load_int(&sampling.state);
    if (fc->sample_state == SAMPLE_STATE_ARMED) {
        sampling.ptr = 0;
        sampling.len = 0;
        sampling.offset = 0;
        sampling.trim = 0;
        atomic_store_int(&sampling.state, SAMPLE_STATE_RECORDING);
        fc->sample_state = SAMPLE_STATE_RECORDING;
    }
    fc->record_dry_left = 0.0f;
    fc->record_dry_right = 0.0f;
    fc->record_voice_left = 0.0f;
    fc->record_voice_right = 0.0f;
    fc->scope_tap_left = 0.0f;
    fc->scope_tap_right = 0.0f;
}

static inline void stage_master_delay(sk_frame_ctx_t *fc) {
    skred_engine_t *engine = fc->engine;
    for (int bus = 0; bus < DELAY_BUS_COUNT; bus++) {
        if (fc->delay_input_left[bus] != 0.0f || fc->delay_input_right[bus] != 0.0f) {
            engine->delay_bus[bus].active = 1;
        }
        if (!engine->delay_bus[bus].active) continue;
        float delay_left = 0.0f;
        float delay_right = 0.0f;
        delay_process(engine, &engine->delay_bus[bus],
                      fc->delay_input_left[bus], fc->delay_input_right[bus],
                      &delay_left, &delay_right);
        if (fc->scope_tap_source == 2 && fc->scope_tap_index == bus) {
            fc->scope_tap_left = delay_left;
            fc->scope_tap_right = delay_right;
        }
        if (engine->delay_bus[bus].level > 0) {
            fc->sample_left += delay_left;
            fc->sample_right += delay_right;
            int track = bus + 1;
            if (track <= RECORD_TRACK_MAX) {
                fc->record_left[track] += delay_left;
                fc->record_right[track] += delay_right;
            }
        }
    }

    if (fc->chorus_input_left != 0.0f || fc->chorus_input_right != 0.0f || fc->engine->chorus.active) {
        float chorus_left = 0.0f, chorus_right = 0.0f;
        chorus_bus_process_ctx(fc->engine, fc->chorus_input_left, fc->chorus_input_right,
                               &chorus_left, &chorus_right);
        fc->sample_left  += chorus_left;
        fc->sample_right += chorus_right;
    }

    if (fc->reverb_input_left != 0.0f || fc->reverb_input_right != 0.0f || fc->engine->reverb.active) {
        float reverb_left = 0.0f, reverb_right = 0.0f;
        reverb_bus_process_ctx(fc->engine, fc->reverb_input_left, fc->reverb_input_right,
                               &reverb_left, &reverb_right);
        fc->sample_left  += reverb_left;
        fc->sample_right += reverb_right;
    }
}

static inline void stage_master_volume_clip(sk_frame_ctx_t *fc) {
    skred_engine_t *engine = fc->engine;
    fc->engine->volume_smoother_gain += fc->engine->volume_smoother_smoothing * (fc->engine->volume_final - fc->engine->volume_smoother_gain);
    float volume_adjusted = fc->engine->volume_smoother_gain;
    float out_l = fc->sample_left * volume_adjusted;
    float out_r = fc->sample_right * volume_adjusted;
    master_safety_limit(engine, &out_l, &out_r);
    fc->sample_left  = master_soft_clip(out_l);
    fc->sample_right = master_soft_clip(out_r);
}

static inline void stage_master_record_bus(sk_frame_ctx_t *fc) {
    if (fc->sample_state == SAMPLE_STATE_RECORDING &&
        atomic_load_int(&sampling.frames) > 0) {
        size_t frame = (size_t)sampling.ptr * 2;
        float rec_l = 0.0f, rec_r = 0.0f;
        if (sampling.source == SAMPLE_SOURCE_MASTER) {
            rec_l = fc->sample_left;
            rec_r = fc->sample_right;
        } else if (sampling.source == SAMPLE_SOURCE_VOICE) {
            rec_l = fc->record_voice_left;
            rec_r = fc->record_voice_right;
        } else if (sampling.source == SAMPLE_SOURCE_DRY) {
            rec_l = fc->record_dry_left;
            rec_r = fc->record_dry_right;
        } else if (sampling.source == SAMPLE_SOURCE_INPUT) {
            if (fc->capture && fc->capture_channels > 0) {
                rec_l = fc->capture[(size_t)fc->frame_idx * fc->capture_channels + 0];
                rec_r = (fc->capture_channels >= 2)
                            ? fc->capture[(size_t)fc->frame_idx * fc->capture_channels + 1]
                            : rec_l;
            }
        }
        sampling.where[frame]     = rec_l;
        sampling.where[frame + 1] = rec_r;
        sampling.ptr++;
        int remaining = atomic_fetch_add_int(&sampling.frames, -1) - 1;
        if (remaining == 0) {
            sampling.len = sampling.ptr;
            atomic_store_int(&sampling.state, SAMPLE_STATE_COMPLETE);
        }
    }

    if (fc->record_frames) {
        float *record_frame = fc->record_frames + ((size_t)fc->frame_idx * RECORD_CHANNELS);
        record_frame[0] = fc->sample_left;
        record_frame[1] = fc->sample_right;
        for (int track = 1; track <= RECORD_TRACK_MAX; track++) {
            int channel = track * AUDIO_CHANNELS;
            record_frame[channel]     = fc->record_left[track] * fc->track_gain[track];
            record_frame[channel + 1] = fc->record_right[track] * fc->track_gain[track];
        }
    }

    float *output_frame = fc->buffer + ((size_t)fc->frame_idx * fc->num_channels);
    for (int channel = 0; channel < fc->num_channels; channel++) {
        output_frame[channel] = 0.0f;
    }
    if (fc->num_channels > 0) output_frame[0] = fc->sample_left;
    if (fc->num_channels > 1) output_frame[1] = fc->sample_right;
    for (int track = 1; track <= RECORD_TRACK_MAX; track++) {
        int channel = track * AUDIO_CHANNELS;
        if (channel + 1 >= fc->num_channels) break;
        output_frame[channel]     = fc->record_left[track] * fc->track_gain[track];
        output_frame[channel + 1] = fc->record_right[track] * fc->track_gain[track];
    }

    {
        skred_engine_t *engine = fc->engine;
        int tap_src = fc->scope_tap_source;
        float tap_l = fc->scope_tap_left;
        float tap_r = fc->scope_tap_right;
        if (tap_src == 0) {
            tap_l = fc->sample_left;
            tap_r = fc->sample_right;
        } else if (tap_src == 3) {
            int t = fc->scope_tap_index;
            if (t >= 1 && t <= RECORD_TRACK_MAX) {
                tap_l = fc->record_left[t] * fc->track_gain[t];
                tap_r = fc->record_right[t] * fc->track_gain[t];
            }
        } else if (tap_src == 4) {
            if (fc->capture && fc->capture_channels > 0) {
                tap_l = fc->capture[(size_t)fc->frame_idx * fc->capture_channels + 0];
                tap_r = (fc->capture_channels >= 2)
                            ? fc->capture[(size_t)fc->frame_idx * fc->capture_channels + 1]
                            : tap_l;
            }
        }
        uint32_t slot = (uint32_t)(fc->scope_tap_write_pos++ & 4095u);
        engine->scope_tap_ring_l[slot] = tap_l;
        engine->scope_tap_ring_r[slot] = tap_r;
    }
}

typedef struct {
    int             n;
    int             skip;
    uint64_t        auto_voice_mask;
    const uint8_t  *voice_active;
    uint8_t         env_block_mask;
    uint8_t         rem_lane_mask;
    const float   (*env_buf)[128];
    uint64_t        noise_raw;
    float           whiteish;
    int             whiteish_ready;
    int             was_finished;
    char            is_capture;
    float           f;
    float           amp;
    float           env;
    float           mod;
    float           final_gain;
    float           left;
    float           right;
} sk_voice_ctx_t;

static inline void stage_voice_gate_check(sk_frame_ctx_t *fc, sk_voice_ctx_t *vc) {
    skred_engine_t *engine = fc->engine;
    const int n = vc->n;
    if (SK_ENG_SV(fc->engine).mark_go[n]) {
        SK_ENG_SV(fc->engine).mark_go[n] = 0;
    }
    if (vc->rem_lane_mask != 0 && (!SK_ENG_SV(fc->engine).paused || !SK_ENG_SV(fc->engine).paused[n])) {
        auto_runtime_step_sample_mask(fc->current_sample, n, vc->rem_lane_mask);
    }
    if (!vc->voice_active[n] || SK_ENG_SV(fc->engine).finished[n]) {
        vc->skip = 1;
    }
}

static inline void stage_voice_glissando(sk_frame_ctx_t *fc, sk_voice_ctx_t *vc) {
    skred_engine_t *engine = fc->engine;
    const int n = vc->n;
    if (SK_ENG_SV(fc->engine).glissando_enable[n]) {
        if (!sk_glissando_step(&SK_ENG_SV(fc->engine).phase_inc[n], SK_ENG_SV(fc->engine).glissando_target[n],
                               SK_ENG_SV(fc->engine).glissando_mode[n], SK_ENG_SV(fc->engine).glissando_delta[n],
                               SK_ENG_SV(fc->engine).glissando_speed[n])) {
            SK_ENG_SV(fc->engine).glissando_enable[n] = 0;
        }
        osc_update_wavetable_mip_ctx(fc->engine, n);
    }
    vc->was_finished = SK_ENG_SV(fc->engine).finished[n];
    vc->is_capture = 0;
}

static inline void stage_osc_source_select(sk_frame_ctx_t *fc, sk_voice_ctx_t *vc) {
    skred_engine_t *engine = fc->engine;
    const int n = vc->n;
    const uint64_t current_sample = fc->current_sample;

    if (SK_ENG_SV(fc->engine).grain_enable && SK_ENG_SV(fc->engine).grain_enable[n]) {
        if (SK_ENG_SV(fc->engine).source_type[n] == OSC_SOURCE_CAPTURE) {
            vc->f = synth_grain_process_live_ctx(fc->engine, n, SK_ENG_SV(fc->engine).wave_table_index[n] - WAVE_TABLE_CAPTURE_FIRST);
            if (SK_ENG_SV(fc->engine).sample_r) SK_ENG_SV(fc->engine).sample_r[n] = vc->f;
            vc->is_capture = 1;
            return;
        } else if (SK_ENG_SV(fc->engine).source_type[n] == OSC_SOURCE_SAMPLE && SK_ENG_SV(fc->engine).table[n] && SK_ENG_SV(fc->engine).table_size[n] > 0) {
            const float *gsrc = SK_ENG_SV(fc->engine).table[n];
            size_t glen = (size_t)SK_ENG_SV(fc->engine).table_size[n];
            if (SK_ENG_SV(fc->engine).wave_range_override && SK_ENG_SV(fc->engine).wave_range_override[n]) {
                int ws = SK_ENG_SV(fc->engine).wave_range_start[n];
                int we = SK_ENG_SV(fc->engine).wave_range_end[n];
                if (ws >= 0 && we > ws && we <= SK_ENG_SV(fc->engine).table_size[n]) {
                    gsrc += ws;
                    glen = (size_t)(we - ws);
                }
            }
            vc->f = synth_grain_process_sample_ctx(fc->engine, n, gsrc, glen);
            if (SK_ENG_SV(fc->engine).sample_r) SK_ENG_SV(fc->engine).sample_r[n] = vc->f;
            return;
        }
    }

    switch (SK_ENG_SV(fc->engine).source_type[n]) {
        case OSC_SOURCE_CAPTURE: {
            int capture_channel = SK_ENG_SV(fc->engine).wave_table_index[n] - WAVE_TABLE_CAPTURE_FIRST;
            if (capture_channel == 0) {
                vc->f = (fc->capture_channels > 0)
                    ? fc->capture[(size_t)fc->frame_idx * fc->capture_channels + 0]
                    : 0.0f;
                if (SK_ENG_SV(fc->engine).sample_r) {
                    SK_ENG_SV(fc->engine).sample_r[n] = (fc->capture_channels >= 2)
                        ? fc->capture[(size_t)fc->frame_idx * fc->capture_channels + 1]
                        : vc->f;
                }
            } else if (capture_channel == 1) {
                vc->f = (fc->capture_channels >= 2)
                    ? fc->capture[(size_t)fc->frame_idx * fc->capture_channels + 1]
                    : (fc->capture_channels > 0 ? fc->capture[(size_t)fc->frame_idx * fc->capture_channels + 0] : 0.0f);
                if (SK_ENG_SV(fc->engine).sample_r) SK_ENG_SV(fc->engine).sample_r[n] = vc->f;
            } else {
                vc->f = 0.0f;
            }
            vc->is_capture = 1;
            break;
        }
        case OSC_SOURCE_UTILITY: {
            int util = SK_ENG_SV(fc->engine).wave_table_index[n];
            switch (util) {
                case WAVE_TABLE_SILENCE:
                    vc->f = 0.0f;
                    if (SK_ENG_SV(fc->engine).sample_r) SK_ENG_SV(fc->engine).sample_r[n] = 0.0f;
                    break;
                case WAVE_TABLE_UNITY:
                    vc->f = 1.0f;
                    if (SK_ENG_SV(fc->engine).sample_r) SK_ENG_SV(fc->engine).sample_r[n] = 1.0f;
                    break;
                case WAVE_TABLE_IMPULSE: {
                    double sinc = (double)fabsf(SK_ENG_SV(fc->engine).phase_inc[n]);
                    if (sinc < 1.0) sinc = 1.0;
                    vc->f = (SK_ENG_SV(fc->engine).phase[n] < sinc) ? 1.0f : 0.0f;
                    if (SK_ENG_SV(fc->engine).sample_r) SK_ENG_SV(fc->engine).sample_r[n] = vc->f;
                    SK_ENG_SV(fc->engine).phase[n] += sinc;
                    double table_sz = SK_ENG_SV(fc->engine).table_size[n] > 0 ? (double)SK_ENG_SV(fc->engine).table_size[n] : 4096.0;
                    if (SK_ENG_SV(fc->engine).phase[n] >= table_sz) SK_ENG_SV(fc->engine).phase[n] -= table_sz;
                    break;
                }
                case WAVE_TABLE_METRO: {
                    float bpm = synth_host_tempo_bpm();
                    if (bpm <= 0.0f) bpm = 120.0f;
                    uint64_t samples_per_beat = (uint64_t)((60.0f / bpm) * (float)SK_ENG_SR(fc->engine));
                    if (samples_per_beat < 1) samples_per_beat = 1;
                    uint64_t beat_phase = current_sample % samples_per_beat;
                    vc->f = (beat_phase < 48) ? (1.0f - ((float)beat_phase / 48.0f)) : 0.0f;
                    if (SK_ENG_SV(fc->engine).sample_r) SK_ENG_SV(fc->engine).sample_r[n] = vc->f;
                    break;
                }
                case WAVE_TABLE_DELAY_TAP:
                    vc->f = fc->engine->delay_bus[0].last_out_l;
                    if (SK_ENG_SV(fc->engine).sample_r) SK_ENG_SV(fc->engine).sample_r[n] = fc->engine->delay_bus[0].last_out_r;
                    break;
                case WAVE_TABLE_CONTROL:
                    vc->f = SK_ENG_SV(fc->engine).freq_bend ? SK_ENG_SV(fc->engine).freq_bend[n] : 0.0f;
                    if (SK_ENG_SV(fc->engine).sample_r) SK_ENG_SV(fc->engine).sample_r[n] = vc->f;
                    break;
                default:
                    vc->f = 0.0f;
                    if (SK_ENG_SV(fc->engine).sample_r) SK_ENG_SV(fc->engine).sample_r[n] = 0.0f;
                    break;
            }
            break;
        }
        case OSC_SOURCE_NOISE: {
            if (SK_ENG_SV(fc->engine).wave_table_index[n] == WAVE_TABLE_NOISE_ALT) {
                if (!vc->whiteish_ready) {
                    vc->whiteish = audio_rng_raw_float(vc->noise_raw);
                    vc->whiteish_ready = 1;
                }
                vc->f = vc->whiteish;
            } else {
                float phase_inc = SK_ENG_SV(fc->engine).phase_inc[n];
                float pitch_mod = 0.0f;
                if (SK_ENG_SV(fc->engine).use_freq_envelope[n]) {
                    float ev = (vc->env_block_mask & 4U) ? vc->env_buf[2][fc->frame_idx] : SK_ENG_SV(fc->engine).freq_env_val[n];
                    float freq_env_val = ev * SK_ENG_SV(fc->engine).env_velocity[n];
                    pitch_mod += freq_env_val * SK_ENG_SV(fc->engine).freq_env_depth[n];
                }
                if (SK_ENG_SV(fc->engine).freq_lfo_val && SK_ENG_SV(fc->engine).freq_lfo_val[n] != 0.0f) {
                    pitch_mod += SK_ENG_SV(fc->engine).freq_lfo_val[n] / 12.0f;
                }
                if (pitch_mod != 0.0f) {
                    phase_inc *= exp2f(pitch_mod);
                }
                if (SK_ENG_SV(fc->engine).freq_mod_osc[n] >= 0 && SK_ENG_SV(fc->engine).freq_mod_osc[n] != n) {
                    int mod = SK_ENG_SV(fc->engine).freq_mod_osc[n];
                    float g = SK_ENG_SV(fc->engine).sample[mod] * SK_ENG_SV(fc->engine).freq_mod_depth[n] + SK_ENG_SV(fc->engine).freq_mod_adder[n];
                    if (SK_ENG_SV(fc->engine).freq_mod_mode[n] == 1) {
                        phase_inc = (g * SK_ENG_SV(fc->engine).table_size_rate[n]);
                    } else if (SK_ENG_SV(fc->engine).freq_mod_mode[n] == 0) {
                        phase_inc += (SK_ENG_SV(fc->engine).phase_inc[mod] * SK_ENG_SV(fc->engine).freq_scale[n] * g);
                    }
                }
                double table_sz = SK_ENG_SV(fc->engine).table_size[n] > 0 ? (double)SK_ENG_SV(fc->engine).table_size[n] : 1024.0;
                double phase = SK_ENG_SV(fc->engine).phase[n] + (double)fabsf(phase_inc);
                while (phase >= table_sz) {
                    phase -= table_sz;
                    double d = (phase_inc > 0.0f) ? (phase / (double)phase_inc) : 0.0;
                    osc_hard_sync_fire_ctx(fc->engine, n, d);
                    osc_noise_step_ctx(fc->engine, n);
                }
                SK_ENG_SV(fc->engine).phase[n] = phase;
                vc->f = SK_ENG_SV(fc->engine).noise_sample[n];
            }
            break;
        }
        default: {
            float phase_inc = SK_ENG_SV(fc->engine).phase_inc[n];
            float pitch_mod = 0.0f;
            if (SK_ENG_SV(fc->engine).use_freq_envelope[n]) {
                float ev = (vc->env_block_mask & 4U) ? vc->env_buf[2][fc->frame_idx] : SK_ENG_SV(fc->engine).freq_env_val[n];
                float freq_env_val = ev * SK_ENG_SV(fc->engine).env_velocity[n];
                pitch_mod += freq_env_val * SK_ENG_SV(fc->engine).freq_env_depth[n];
            }
            if (SK_ENG_SV(fc->engine).freq_lfo_val && SK_ENG_SV(fc->engine).freq_lfo_val[n] != 0.0f) {
                pitch_mod += SK_ENG_SV(fc->engine).freq_lfo_val[n] / 12.0f;
            }
            if (pitch_mod != 0.0f) {
                phase_inc *= exp2f(pitch_mod);
            }
            if (vc->env_block_mask & 8U)  SK_ENG_SV(fc->engine).cz_env_val[n]  = vc->env_buf[3][fc->frame_idx];
            if (vc->env_block_mask & 16U) SK_ENG_SV(fc->engine).pwm_env_val[n] = vc->env_buf[4][fc->frame_idx];
            if (SK_ENG_SV(fc->engine).freq_mod_mode[n] == 2) {
                float phase_offset = 0.0f;
                if (SK_ENG_SV(fc->engine).freq_mod_osc[n] >= 0 && SK_ENG_SV(fc->engine).freq_mod_osc[n] != n) {
                    int mod = SK_ENG_SV(fc->engine).freq_mod_osc[n];
                    phase_offset += SK_ENG_SV(fc->engine).sample[mod] * SK_ENG_SV(fc->engine).freq_mod_depth[n] + SK_ENG_SV(fc->engine).freq_mod_adder[n];
                }
                if (SK_ENG_SV(fc->engine).freq_mod_feedback[n] > 0.0f) {
                    phase_offset += 0.5f * (SK_ENG_SV(fc->engine).freq_mod_feedback_z1[n] + SK_ENG_SV(fc->engine).freq_mod_feedback_z2[n]) * SK_ENG_SV(fc->engine).freq_mod_feedback[n];
                }
                vc->f = osc_next_at(engine, n, phase_inc, phase_offset, current_sample);
            } else if (SK_ENG_SV(fc->engine).freq_mod_osc[n] >= 0 && SK_ENG_SV(fc->engine).freq_mod_osc[n] != n) {
                int mod = SK_ENG_SV(fc->engine).freq_mod_osc[n];
                float g = SK_ENG_SV(fc->engine).sample[mod] * SK_ENG_SV(fc->engine).freq_mod_depth[n] + SK_ENG_SV(fc->engine).freq_mod_adder[n];
                float inc = SK_ENG_SV(fc->engine).freq_mod_mode[n]
                    ? (g * SK_ENG_SV(fc->engine).table_size_rate[n])
                    : (phase_inc + (SK_ENG_SV(fc->engine).phase_inc[mod] * SK_ENG_SV(fc->engine).freq_scale[n] * g));
                vc->f = osc_next_at(engine, n, inc, 0.0f, current_sample);
            } else {
                vc->f = osc_next_at(engine, n, phase_inc, 0.0f, current_sample);
            }
            break;
        }
    }
}

static inline void stage_voice_loop_check(sk_frame_ctx_t *fc, sk_voice_ctx_t *vc) {
    skred_engine_t *engine = fc->engine;
    const int n = vc->n;
    if (SK_ENG_SV(fc->engine).loop_ended[n]) {
        int release_tail = SK_ENG_SV(fc->engine).one_shot[n] && SK_ENG_SV(fc->engine).loop_release_tail[n];
        SK_ENG_SV(fc->engine).loop_ended[n] = 0;
        if (!release_tail) {
            auto_voice_release_audio(n);
        }
        SK_ENG_SV(fc->engine).loop_release_tail[n] = 0;
        synth_emit_voice_event(SKRED_CONTROL_EVENT_VOICE_RELEASE, fc->current_sample, n);
    }
    if (!vc->was_finished && SK_ENG_SV(fc->engine).finished[n]) {
        synth_emit_voice_event(SKRED_CONTROL_EVENT_VOICE_FINISHED, fc->current_sample, n);
    }
}

static inline void stage_voice_ring_mod(sk_frame_ctx_t *fc, sk_voice_ctx_t *vc) {
    skred_engine_t *engine = fc->engine;
    const int n = vc->n;
    if (SK_ENG_SV(fc->engine).ring_osc[n] >= 0.0) {
        vc->f *= SK_ENG_SV(fc->engine).sample[SK_ENG_SV(fc->engine).ring_osc[n]];
    }
}

static inline void stage_voice_sample_hold(sk_frame_ctx_t *fc, sk_voice_ctx_t *vc) {
    skred_engine_t *engine = fc->engine;
    const int n = vc->n;
    if (SK_ENG_SV(fc->engine).sample_hold_ratio[n] > 0.0f) {
        float f_hz = SK_ENG_SV(fc->engine).freq[n] > 0.0f ? SK_ENG_SV(fc->engine).freq[n] : 440.0f;
        int sah_period = (int)(((float)SK_ENG_SR(fc->engine) / f_hz) * SK_ENG_SV(fc->engine).sample_hold_ratio[n]);
        if (sah_period < 1) sah_period = 1;
        int sah_mode = SK_ENG_SV(fc->engine).sample_hold_mode[n];
        int sah_limit = sah_period;
        if (sah_mode == 2) {
            if (SK_ENG_SV(fc->engine).sample_hold_count[n] == 0) {
                int lo = sah_period / 2;
                if (lo < 1) lo = 1;
                float jitter = audio_rng_float(fc->synth_random);
                SK_ENG_SV(fc->engine).sample_hold_jitter_target[n] = lo + (int)(jitter * (float)sah_period);
            }
            sah_limit = SK_ENG_SV(fc->engine).sample_hold_jitter_target[n];
            if (sah_limit < 1) sah_limit = 1;
        }
        if (SK_ENG_SV(fc->engine).sample_hold_count[n] == 0) {
            SK_ENG_SV(fc->engine).sample_hold[n] = vc->f;
        }
        if (sah_mode == 1) {
            float coeff = 4.0f / (float)sah_period;
            if (coeff > 1.0f) coeff = 1.0f;
            SK_ENG_SV(fc->engine).sample_hold_smooth[n] += coeff * (SK_ENG_SV(fc->engine).sample_hold[n] - SK_ENG_SV(fc->engine).sample_hold_smooth[n]);
            SK_ENG_SV(fc->engine).sample[n] = SK_ENG_SV(fc->engine).sample_hold_smooth[n];
        } else {
            SK_ENG_SV(fc->engine).sample[n] = SK_ENG_SV(fc->engine).sample_hold[n];
        }
        SK_ENG_SV(fc->engine).sample_hold_count[n]++;
        if (SK_ENG_SV(fc->engine).sample_hold_count[n] >= sah_limit) {
            SK_ENG_SV(fc->engine).sample_hold_count[n] = 0;
        }
    } else {
        SK_ENG_SV(fc->engine).sample[n] = vc->f;
    }
}

static inline void stage_voice_noise_mix(sk_frame_ctx_t *fc, sk_voice_ctx_t *vc) {
    skred_engine_t *engine = fc->engine;
    const int n = vc->n;
    if (SK_ENG_SV(fc->engine).noise_mix && SK_ENG_SV(fc->engine).noise_mix[n] > 0.0f) {
        float n_sample;
        if (SK_ENG_SV(fc->engine).noise_source && SK_ENG_SV(fc->engine).noise_source[n] == 1) {
            if (SK_ENG_SV(fc->engine).noise_lfsr[n] == 0 || SK_ENG_SV(fc->engine).noise_sample[n] == 0.0f) {
                osc_noise_step_ctx(fc->engine, n);
            }
            n_sample = SK_ENG_SV(fc->engine).noise_sample[n];
        } else {
            if (!vc->whiteish_ready) {
                vc->whiteish = audio_rng_raw_float(vc->noise_raw);
                vc->whiteish_ready = 1;
            }
            n_sample = vc->whiteish;
        }
        float mix = SK_ENG_SV(fc->engine).noise_mix[n];
        SK_ENG_SV(fc->engine).sample[n] = (1.0f - mix) * SK_ENG_SV(fc->engine).sample[n] + mix * n_sample;
        if (SK_ENG_SV(fc->engine).sample_r && SK_ENG_SV(fc->engine).channel_pair && SK_ENG_SV(fc->engine).channel_pair[n] == 1) {
            SK_ENG_SV(fc->engine).sample_r[n] = (1.0f - mix) * SK_ENG_SV(fc->engine).sample_r[n] + mix * n_sample;
        }
    }
}

static inline void stage_voice_quantize(sk_frame_ctx_t *fc, sk_voice_ctx_t *vc) {
    skred_engine_t *engine = fc->engine;
    const int n = vc->n;
    if (SK_ENG_SV(fc->engine).quantize[n]) {
        int q_bits = SK_ENG_SV(fc->engine).quantize[n] % 100;
        int q_curve = SK_ENG_SV(fc->engine).quantize[n] / 100;
        SK_ENG_SV(fc->engine).sample[n] = quantize_bits_curve(SK_ENG_SV(fc->engine).sample[n], q_bits, q_curve, fc->synth_random);
    }
}

static inline void stage_voice_filter(sk_frame_ctx_t *fc, sk_voice_ctx_t *vc) {
    skred_engine_t *engine = fc->engine;
    const int n = vc->n;
    if (SK_ENG_SV(fc->engine).filter_mode[n]) {
        if (SK_ENG_SV(fc->engine).filter_update_counter[n] <= 0) {
            float cutoff = SK_ENG_SV(fc->engine).filter_freq[n];
            if (SK_ENG_SV(fc->engine).filter_keytrack && SK_ENG_SV(fc->engine).filter_keytrack[n] != 0.0f) {
                float note_hz = SK_ENG_SV(fc->engine).freq[n] > 0.0f ? SK_ENG_SV(fc->engine).freq[n] : 261.6256f;
                cutoff *= powf(note_hz / 261.6256f, SK_ENG_SV(fc->engine).filter_keytrack[n]);
            }
            if (SK_ENG_SV(fc->engine).use_filter_envelope[n]) {
                float ev = (vc->env_block_mask & 2U) ? vc->env_buf[1][fc->frame_idx] : SK_ENG_SV(fc->engine).filter_env_val[n];
                float env = ev * SK_ENG_SV(fc->engine).env_velocity[n];
                env = fmaxf(0.0f, fminf(1.0f, env));
                cutoff = cutoff + (env * SK_ENG_SV(fc->engine).filter_env_depth[n]);
            }
            if (SK_ENG_SV(fc->engine).filter_lfo_val && SK_ENG_SV(fc->engine).filter_lfo_val[n] != 0.0f) {
                cutoff += SK_ENG_SV(fc->engine).filter_lfo_val[n];
            }
            cutoff = fmaxf(20.0f, fminf(20000.0f, cutoff));
            mmf_set_params(engine, n, cutoff, SK_ENG_SV(fc->engine).filter_res[n]);
            SK_ENG_SV(fc->engine).filter_update_counter[n] = FILTER_UC;
        }
        SK_ENG_SV(fc->engine).filter_update_counter[n]--;
        SK_ENG_SV(fc->engine).sample[n] = mmf_process(engine, n, SK_ENG_SV(fc->engine).sample[n]);
    }
}

static inline void stage_voice_smoother(sk_frame_ctx_t *fc, sk_voice_ctx_t *vc) {
    skred_engine_t *engine = fc->engine;
    const int n = vc->n;
    float amp = SK_ENG_SV(fc->engine).amp[n];
    if (SK_ENG_SV(fc->engine).smoother_enable[n]) {
        if (SK_ENG_SV(fc->engine).smoother_mode[n] == 1) {
            if (SK_ENG_SV(fc->engine).smoother_delta[n] > 0.0f) {
                SK_ENG_SV(fc->engine).smoother_gain[n] += SK_ENG_SV(fc->engine).smoother_delta[n];
                if (SK_ENG_SV(fc->engine).smoother_gain[n] >= amp) SK_ENG_SV(fc->engine).smoother_gain[n] = amp;
            } else if (SK_ENG_SV(fc->engine).smoother_delta[n] < 0.0f) {
                SK_ENG_SV(fc->engine).smoother_gain[n] += SK_ENG_SV(fc->engine).smoother_delta[n];
                if (SK_ENG_SV(fc->engine).smoother_gain[n] <= amp) SK_ENG_SV(fc->engine).smoother_gain[n] = amp;
            }
        } else {
            SK_ENG_SV(fc->engine).smoother_gain[n] += SK_ENG_SV(fc->engine).smoother_smoothing[n] * (amp - SK_ENG_SV(fc->engine).smoother_gain[n]);
        }
        amp = SK_ENG_SV(fc->engine).smoother_gain[n];
    }
    vc->amp = amp;
}

static inline void stage_voice_amp_env(sk_frame_ctx_t *fc, sk_voice_ctx_t *vc) {
    skred_engine_t *engine = fc->engine;
    const int n = vc->n;
    float env = 1.0f;
    float mod = 1.0f;

    int amp_env_was_active = SK_ENG_SV(fc->engine).amp_env_was_active ? SK_ENG_SV(fc->engine).amp_env_was_active[n] : 0;
    const auto_lane_t *amp_lane = auto_lane_get(n, 0);
    int amp_env_now_active = (amp_lane && amp_lane->state == AUTO_LANE_STATE_RUNNING);
    if (SK_ENG_SV(fc->engine).use_amp_envelope[n]) {
        float ev = (vc->env_block_mask & 1U) ? vc->env_buf[0][fc->frame_idx] : SK_ENG_SV(fc->engine).amp_env_val[n];
        env = ev * SK_ENG_SV(fc->engine).env_velocity[n];
        if (SK_ENG_SV(fc->engine).amp_envelope_mode[n] == 2) {
            env = 1.0f - env;
        }
    } else if (SK_ENG_SV(fc->engine).amp_envelope_mode[n] == 2) {
        env = 1.0f;
    } else if (SK_ENG_SV(fc->engine).env_velocity) {
        env = SK_ENG_SV(fc->engine).env_velocity[n];
        if (env == 0.0f) {
            SK_ENG_SV(fc->engine).finished[n] = 1;
        }
    }
    if (SK_ENG_SV(fc->engine).amp_env_was_active) SK_ENG_SV(fc->engine).amp_env_was_active[n] = (uint8_t)amp_env_now_active;
    if (amp_env_was_active && !amp_env_now_active) {
        synth_emit_voice_event(SKRED_CONTROL_EVENT_VOICE_FINISHED, fc->current_sample, n);
    }

    if (SK_ENG_SV(fc->engine).amp_mod_osc[n] >= 0) {
        int m = SK_ENG_SV(fc->engine).amp_mod_osc[n];
        mod = SK_ENG_SV(fc->engine).sample[m] * SK_ENG_SV(fc->engine).amp_mod_depth[n] + SK_ENG_SV(fc->engine).amp_mod_adder[n];
    }
    if (SK_ENG_SV(fc->engine).amp_lfo_val && SK_ENG_SV(fc->engine).amp_lfo_val[n] != 0.0f) {
        float lfo_gain = 1.0f + SK_ENG_SV(fc->engine).amp_lfo_val[n];
        if (lfo_gain < 0.0f) lfo_gain = 0.0f;
        mod *= lfo_gain;
    }

    vc->env = env;
    vc->mod = mod;
    vc->final_gain = vc->amp * env * mod;
}

static inline void stage_voice_pause_fade(sk_frame_ctx_t *fc, sk_voice_ctx_t *vc) {
    skred_engine_t *engine = fc->engine;
    const int n = vc->n;
    if (SK_ENG_SV(fc->engine).paused && SK_ENG_SV(fc->engine).pause_gain) {
        float pause_target = SK_ENG_SV(fc->engine).paused[n] ? 0.0f : 1.0f;
        if (SK_ENG_SV(fc->engine).pause_gain[n] < pause_target) {
            SK_ENG_SV(fc->engine).pause_gain[n] += (1.0f / 48.0f);
            if (SK_ENG_SV(fc->engine).pause_gain[n] > pause_target) SK_ENG_SV(fc->engine).pause_gain[n] = pause_target;
        } else if (SK_ENG_SV(fc->engine).pause_gain[n] > pause_target) {
            SK_ENG_SV(fc->engine).pause_gain[n] -= (1.0f / 48.0f);
            if (SK_ENG_SV(fc->engine).pause_gain[n] < pause_target) SK_ENG_SV(fc->engine).pause_gain[n] = pause_target;
        }
        vc->final_gain *= SK_ENG_SV(fc->engine).pause_gain[n];
    }
}

static inline void stage_voice_latency_probe(sk_frame_ctx_t *fc, sk_voice_ctx_t *vc) {
    skred_engine_t *engine = fc->engine;
    const int n = vc->n;
    if (SK_ENG_CFG_C(fc->engine).trace_latency && vc->env > 0.0f && SK_ENG_SV(fc->engine).latency_timestamp_ns[n] > 0) {
        struct timespec ts;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        uint64_t now_ns = (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
        uint64_t delta_ns = now_ns - SK_ENG_SV(fc->engine).latency_timestamp_ns[n];
        fprintf(stderr, "# command latency [v%d]: %llu ns (%.3f ms)\n",
                n, (unsigned long long)delta_ns, delta_ns / 1000000.0);
        SK_ENG_SV(fc->engine).latency_timestamp_ns[n] = 0;
    }
}

static inline void stage_voice_scale_output(sk_frame_ctx_t *fc, sk_voice_ctx_t *vc) {
    skred_engine_t *engine = fc->engine;
    const int n = vc->n;
    SK_ENG_SV(fc->engine).sample[n] *= vc->final_gain;
    if (SK_ENG_SV(fc->engine).sample_r) {
        SK_ENG_SV(fc->engine).sample_r[n] *= vc->final_gain;
    }
}

static inline void stage_voice_fm_feedback(sk_frame_ctx_t *fc, sk_voice_ctx_t *vc) {
    skred_engine_t *engine = fc->engine;
    const int n = vc->n;
    if (SK_ENG_SV(fc->engine).freq_mod_mode[n] == 2 && SK_ENG_SV(fc->engine).freq_mod_feedback[n] > 0.0f) {
        SK_ENG_SV(fc->engine).freq_mod_feedback_z2[n] = SK_ENG_SV(fc->engine).freq_mod_feedback_z1[n];
        SK_ENG_SV(fc->engine).freq_mod_feedback_z1[n] = SK_ENG_SV(fc->engine).sample[n];
    }
}

static inline void stage_voice_pan(sk_frame_ctx_t *fc, sk_voice_ctx_t *vc) {
    skred_engine_t *engine = fc->engine;
    const int n = vc->n;
    float left  = SK_ENG_SV(fc->engine).sample[n];
    float right = (SK_ENG_SV(fc->engine).sample_r && (vc->is_capture || (SK_ENG_SV(fc->engine).table_right && SK_ENG_SV(fc->engine).table_right[n]) ||
                  (SK_ENG_SV(fc->engine).source_type && SK_ENG_SV(fc->engine).source_type[n] == OSC_SOURCE_UTILITY)))
                  ? SK_ENG_SV(fc->engine).sample_r[n] : left;
    vc->left  = left  * SK_ENG_SV(fc->engine).pan_left[n];
    vc->right = right * SK_ENG_SV(fc->engine).pan_right[n];
    float ctr_gain = synth_host_voice_gain(n);
    vc->left  *= ctr_gain;
    vc->right *= ctr_gain;
}

static inline void stage_voice_sample_tap(sk_frame_ctx_t *fc, sk_voice_ctx_t *vc) {
    skred_engine_t *engine = fc->engine;
    const int n = vc->n;
    if (fc->sample_state == SAMPLE_STATE_RECORDING &&
        sampling.source == SAMPLE_SOURCE_VOICE &&
        sampling.source_voice == n) {
        fc->record_voice_left = vc->left;
        fc->record_voice_right = vc->right;
    }
    if (fc->sample_state == SAMPLE_STATE_RECORDING &&
        sampling.source == SAMPLE_SOURCE_DRY &&
        (SK_ENG_SV(fc->engine).disconnect[n] == 0 || vc->is_capture)) {
        fc->record_dry_left += vc->left;
        fc->record_dry_right += vc->right;
    }
    if (fc->scope_tap_source == 1 && fc->scope_tap_index == n) {
        fc->scope_tap_left = vc->left;
        fc->scope_tap_right = vc->right;
    }
    int track = SK_ENG_SV(fc->engine).record[n];
    if (track >= 1 && track <= RECORD_TRACK_MAX) {
        fc->record_left[track] += vc->left;
        fc->record_right[track] += vc->right;
    }
}

static inline void stage_voice_delay_send_and_sum(sk_frame_ctx_t *fc, sk_voice_ctx_t *vc) {
    skred_engine_t *engine = fc->engine;
    const int n = vc->n;
    if (SK_ENG_SV(fc->engine).disconnect[n] == 0) {
        int track = SK_ENG_SV(fc->engine).record[n];
        if (SK_ENG_SV(fc->engine).delay_send[n] > 0.0f && delay_voice_can_send(engine, n)) {
            int bus = -1;
            if (track >= 1 && track <= RECORD_TRACK_MAX) bus = track - 1;
            if (bus >= 0 && bus < DELAY_BUS_COUNT) {
                int d_owner = synth_host_owner_delay(bus);
                if (d_owner < 0 || d_owner == synth_host_owner_voice(n)) {
                    float send = SK_ENG_SV(fc->engine).delay_send[n];
                    float pan = SK_ENG_SV(fc->engine).pan ? SK_ENG_SV(fc->engine).pan[n] : 0.0f;
                    float pan_l = (1.0f - pan) * 0.5f;
                    float pan_r = (1.0f + pan) * 0.5f;
                    float v_l = SK_ENG_SV(fc->engine).sample[n];
                    float v_r = (SK_ENG_SV(fc->engine).sample_r && (vc->is_capture || (SK_ENG_SV(fc->engine).table_right && SK_ENG_SV(fc->engine).table_right[n]) ||
                                  (SK_ENG_SV(fc->engine).source_type && SK_ENG_SV(fc->engine).source_type[n] == OSC_SOURCE_UTILITY)))
                                  ? SK_ENG_SV(fc->engine).sample_r[n] : v_l;
                    float ctr_gain = synth_host_voice_gain(n);
                    fc->delay_input_left[bus]  += v_l * pan_l * send * ctr_gain;
                    fc->delay_input_right[bus] += v_r * pan_r * send * ctr_gain;
                }
            }
        }
        if (SK_ENG_SV(fc->engine).chorus_send && SK_ENG_SV(fc->engine).chorus_send[n] > 0.0f) {
            float cs = SK_ENG_SV(fc->engine).chorus_send[n];
            fc->chorus_input_left  += vc->left  * cs;
            fc->chorus_input_right += vc->right * cs;
        }
        if (SK_ENG_SV(fc->engine).reverb_send && SK_ENG_SV(fc->engine).reverb_send[n] > 0.0f) {
            float rs = SK_ENG_SV(fc->engine).reverb_send[n];
            fc->reverb_input_left  += vc->left  * rs;
            fc->reverb_input_right += vc->right * rs;
        }
        fc->sample_left  += vc->left;
        fc->sample_right += vc->right;
    }
}

#endif /* SKRED_SYNTH_STAGES_H */
