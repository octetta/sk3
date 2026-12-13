/*
 * synth-alloc.c — the ONLY place that calls calloc/free on synth state.
 *
 * Rules:
 *   - synth_alloc_voices() and synth_alloc_waves() are called once,
 *     from synth_init() only.
 *   - synth_free_voices() and synth_free_waves() are called once,
 *     from synth_free() only.
 *   - The audio callback must NEVER call any function in this file.
 *   - free(NULL) is defined safe by C99+; VFREE/WFREE rely on this so
 *     partial frees after a failed init are always harmless.
 *
 * Memory is 64-byte aligned (cache-line and AVX-512 safe).
 * Voice counts are rounded up to VOICE_ALIGN before allocation;
 * extra voices are zeroed and produce silence.
 */

#include <stdlib.h>
#include <stdio.h>
#include "control-events.h"
#include <string.h>
#include <stdio.h>
#include "control-events.h"
#include <time.h>

#include "synth-config.h"
#include "synth-state.h"
#include "synth-alloc.h"
#include "skode.h"

/* ------------------------------------------------------------------ */
/* Globals defined here                                                */
/* ------------------------------------------------------------------ */

skred_engine_t skred_global_engine;

/* ------------------------------------------------------------------ */
/* Allocation registry (control-thread write / /s read only)          */
/* ------------------------------------------------------------------ */

static synth_mem_rec_t s_mem_recs[SYNTH_MEM_REC_MAX];
static int             s_mem_rec_count = 0;
static size_t          s_mem_total     = 0;

void synth_mem_register(const char *name, const char *kind,
                        size_t elem_size, int count, int is_dynamic) {
    if (!name || !kind || count <= 0 || elem_size == 0) return;

    size_t bytes = (size_t)count * elem_size;

    /* Check if an entry with this name already exists; if so, update in place */
    for (int i = 0; i < s_mem_rec_count; i++) {
        if (s_mem_recs[i].name == name || strcmp(s_mem_recs[i].name, name) == 0) {
            s_mem_total -= s_mem_recs[i].bytes;
            s_mem_recs[i].kind = kind;
            s_mem_recs[i].elem_size = elem_size;
            s_mem_recs[i].count = count;
            s_mem_recs[i].bytes = bytes;
            s_mem_recs[i].is_dynamic = is_dynamic ? 1 : 0;
            s_mem_total += bytes;
            return;
        }
    }

    if (s_mem_rec_count >= SYNTH_MEM_REC_MAX) return;

    s_mem_recs[s_mem_rec_count++] = (synth_mem_rec_t){
        .name       = name,
        .kind       = kind,
        .elem_size  = elem_size,
        .count      = count,
        .bytes      = bytes,
        .is_dynamic = is_dynamic ? 1 : 0
    };
    s_mem_total += bytes;
}

void synth_mem_unregister(const char *name) {
    if (!name) return;
    for (int i = 0; i < s_mem_rec_count; i++) {
        if (s_mem_recs[i].name == name || strcmp(s_mem_recs[i].name, name) == 0) {
            s_mem_total -= s_mem_recs[i].bytes;
            for (int j = i; j < s_mem_rec_count - 1; j++) {
                s_mem_recs[j] = s_mem_recs[j + 1];
            }
            s_mem_rec_count--;
            return;
        }
    }
}

void synth_mem_clear_static(void) {
    int dst = 0;
    size_t new_total = 0;
    for (int i = 0; i < s_mem_rec_count; i++) {
        if (s_mem_recs[i].is_dynamic) {
            s_mem_recs[dst++] = s_mem_recs[i];
            new_total += s_mem_recs[i].bytes;
        }
    }
    s_mem_rec_count = dst;
    s_mem_total = new_total;
}

size_t synth_mem_total_bytes(void) {
    return s_mem_total;
}

void synth_mem_report(struct skode_s *ctx) {
    if (!ctx || !ctx->printf) return;

    ctx->printf(ctx, "# memory allocations (large static + dynamic >= 4 KiB)\n");
    ctx->printf(ctx, "# %-24s %-16s %10s %8s %8s %s\n",
                "name", "kind", "bytes", "count", "elem", "dyn");

    int shown = 0;
    for (int i = 0; i < s_mem_rec_count; i++) {
        const synth_mem_rec_t *r = &s_mem_recs[i];
        if (r->bytes < 4096) continue;
        shown++;
        ctx->printf(ctx, "# %-24s %-16s %10zu %8d %8zu %s\n",
                    r->name, r->kind, r->bytes, r->count,
                    r->elem_size, r->is_dynamic ? "dyn" : "static");
    }

    /* Also check for loaded wavetable audio sample data (sw.data) */
    size_t wave_pcm_total = 0;
    int wave_pcm_count = 0;
    if (sw.data && sw.size) {
        for (int w = 0; w < synth_config.wave_table_max; w++) {
            if (sw.data[w] && sw.size[w] > 0) {
                int ch = (sw.channels && sw.channels[w] > 1) ? sw.channels[w] : 1;
                size_t pcm_bytes = (size_t)sw.size[w] * sizeof(float) * ch;
                wave_pcm_total += pcm_bytes;
                wave_pcm_count++;
                if (pcm_bytes >= 4096) {
                    char wave_label[48];
                    snprintf(wave_label, sizeof(wave_label), "wave-pcm[%d]", w);
                    ctx->printf(ctx, "# %-24s %-16s %10zu %8d %8zu dyn\n",
                                wave_label, "wave-data", pcm_bytes, sw.size[w], sizeof(float));
                    shown++;
                }
            }
        }
    }

    size_t grand_total = s_mem_total + wave_pcm_total;
    double total_mb = (double)grand_total / (1024.0 * 1024.0);
    ctx->printf(ctx, "# total tracked: %zu bytes (%.2f MB across %d records + %d waves, %d shown >= 4 KiB)\n",
                grand_total, total_mb, s_mem_rec_count, wave_pcm_count, shown);
}

void synth_mem_summary(struct skode_s *ctx) {
    if (!ctx || !ctx->printf) return;

    size_t wave_pcm_total = 0;
    int wave_pcm_count = 0;
    if (sw.data && sw.size) {
        for (int w = 0; w < synth_config.wave_table_max; w++) {
            if (sw.data[w] && sw.size[w] > 0) {
                int ch = (sw.channels && sw.channels[w] > 1) ? sw.channels[w] : 1;
                wave_pcm_total += (size_t)sw.size[w] * sizeof(float) * ch;
                wave_pcm_count++;
            }
        }
    }

    size_t grand_total = s_mem_total + wave_pcm_total;
    double total_mb = (double)grand_total / (1024.0 * 1024.0);
    ctx->printf(ctx, "# memory: %.2f MB tracked (%d records, %d waves, /s 8 for details)\n",
                total_mb, s_mem_rec_count, wave_pcm_count);
}

/* ------------------------------------------------------------------ */
/* Internal allocator                                                  */
/* ------------------------------------------------------------------ */

static void *synth_alloc(int n, size_t sz, const char *name) {
    if (n <= 0 || sz == 0) {
        fprintf(stderr, "synth_alloc: zero-size request for '%s' (n=%d) — "
                "did you call synth_config_defaults() before synth_init()?\n", name, n);
        exit(1);
    }

    /* calloc zeroes memory and is safe with any allocator.
     * aligned_alloc was causing heap corruption on glibc when interleaved
     * with large allocations (the recording buffer). The 64-byte alignment
     * was an optimisation hint only — calloc is correct and sufficient. */
    void *p = calloc((size_t)n, sz);
    if (!p) {
        fprintf(stderr, "synth_alloc: out of memory allocating '%s' "
                "(%d x %zu = %zu bytes)\n", name, n, sz, (size_t)n * sz);
        exit(1);
    }
    synth_mem_register(name, "voice/wave-meta", sz, n, /*is_dynamic=*/0);
    return p;
}

/* Allocate one parallel array into a struct field */
#define VALLOC(field, type) \
    sv.field = synth_alloc(v, sizeof(type), #field)

#define WALLOC(field, type) \
    sw.field = synth_alloc(w, sizeof(type), #field)

/* Free and NULL one field — free(NULL) is safe so partial frees are fine */
#define VFREE(field) do { free(sv.field); sv.field = NULL; } while (0)
#define WFREE(field) do { free(sw.field); sw.field = NULL; } while (0)

/* ------------------------------------------------------------------ */
/* synth_config                                                        */
/* ------------------------------------------------------------------ */

void synth_config_defaults(void) {
    synth_config.voice_max      = VOICE_ALIGN_UP(VOICE_MAX_DEFAULT);
    synth_config.wave_table_max = WAVE_TABLE_MAX_DEFAULT;
    const char *trace = getenv("SKRED_TRACE_LATENCY");
    synth_config.trace_latency = (trace && trace[0] && strcmp(trace, "0") != 0) ? 1 : 0;
}

void synth_config_set_voices(int n) {
    if (n < 1)                    n = 1;
    if (n > VOICE_MAX_HARD_LIMIT) n = VOICE_MAX_HARD_LIMIT;
    int rounded = VOICE_ALIGN_UP(n);
    if (rounded != n)
        fprintf(stderr, "# voices rounded %d -> %d (VOICE_ALIGN=%d)\n",
                n, rounded, VOICE_ALIGN);
    synth_config.voice_max = rounded;
}

void synth_config_set_waves(int n) {
    if (n < 1)                         n = 1;
    if (n > WAVE_TABLE_MAX_HARD_LIMIT) n = WAVE_TABLE_MAX_HARD_LIMIT;
    synth_config.wave_table_max = n;
}

/* ------------------------------------------------------------------ */
/* Voice allocation                                                    */
/* ------------------------------------------------------------------ */

void synth_alloc_voices(int voice_max) {
    int v = voice_max;   /* already VOICE_ALIGN-rounded by synth_config_set_voices */

    /* oscillator / playback core */
    VALLOC(phase,            double);
    VALLOC(phase_inc,        float);
    VALLOC(table,            float *);
    VALLOC(table_right,      float *);
    VALLOC(source_type,      int);
    VALLOC(mip_level,        int);
    VALLOC(table_size,       int);
    VALLOC(table_rate,       float);
    VALLOC(table_size_rate,  float);
    VALLOC(playback_class,   int);
    VALLOC(sample_r,         float);
    VALLOC(latency_timestamp_ns, uint64_t);
    VALLOC(noise_type,       int);
    VALLOC(noise_bits,       int);
    VALLOC(noise_tap,        int);
    VALLOC(noise_dac,        int);
    VALLOC(noise_lfsr,       int);
    VALLOC(noise_sample,     float);
    VALLOC(noise_mix,        float);
    VALLOC(noise_source,     int);
    VALLOC(one_shot,         int);
    VALLOC(finished,         int);
    VALLOC(direction,        int);
    VALLOC(pingpong_reverse, int);
    VALLOC(loop_enabled,     int);
    VALLOC(loop_count,       int);
    VALLOC(loop_bounded,     int);
    VALLOC(loop_remaining,   int);
    VALLOC(loop_active,      int);
    VALLOC(loop_stop_requested, int);
    VALLOC(loop_release_tail, int);
    VALLOC(loop_ended,       int);
    VALLOC(loop_start,       int);
    VALLOC(loop_end,         int);
    VALLOC(loop_start_f,     float);
    VALLOC(loop_end_f,       float);
    VALLOC(loop_valid,       int);
    VALLOC(loop_length,      int);
    VALLOC(loop_override,    int);

    VALLOC(wave_range_start,  int);
    VALLOC(wave_range_end,    int);
    VALLOC(wave_range_start_f, float);
    VALLOC(wave_range_end_f,   float);
    VALLOC(wave_range_override, int);

    /* amplitude / pan */
    VALLOC(amp,              float);
    VALLOC(user_amp,         float);
    VALLOC(pan,              float);
    VALLOC(pan_left,         float);
    VALLOC(pan_right,        float);
    VALLOC(delay_send,       float);
    VALLOC(chorus_send,      float);
    VALLOC(reverb_send,      float);

    /* per-voice output sample */
    VALLOC(sample,           float);

    /* pitch / tuning */
    VALLOC(freq,             float);
    VALLOC(note,             float);
    VALLOC(midi_note,        float);
    VALLOC(last_midi_note,   float);
    VALLOC(last_midi_cents,  float);
    VALLOC(pitch_mode,       int);
    VALLOC(midi_transpose,   float);
    VALLOC(midi_cents,       float);
    VALLOC(offset_hz,        float);
    VALLOC(freq_scale,       float);
    for (int i = 0; i < SYNTH_VOICE_LINKS_MAX; i++) {
        VALLOC(link_midi[i], float);
        VALLOC(link_velo[i], float);
        VALLOC(link_sync[i], float);
    }
    VALLOC(sync_blep,        float);
    VALLOC(link_trig,        float);
    VALLOC(link_trig_samp,   uint64_t);
    VALLOC(freq_bend,        float);
    VALLOC(freq_bend_range,  float);
    VALLOC(freq_bend_offset, float);
    VALLOC(amp_bend,         float);
    VALLOC(amp_bend_range,   float);
    VALLOC(amp_bend_offset,  float);

    /* config flags */
    VALLOC(wave_table_index, int);
    VALLOC(disconnect,       int);
    VALLOC(control_events,   int);
    VALLOC(record,           int);
    VALLOC(record_pending,   atomic_int_t);
    VALLOC(interpolate,      int);
    VALLOC(phase_reset,      int);
    VALLOC(channel_pair,     int);
    VALLOC(paused,           int);
    VALLOC(pause_gain,       float);
    VALLOC(cue_cursor,       int);

    VALLOC(mark_go,          int);
    VALLOC(mark_a,           struct timespec);
    VALLOC(mark_b,           struct timespec);

    VALLOC(quantize,         int);

    VALLOC(cz_mode,          int);
    VALLOC(cz_distortion,    float);
    VALLOC(cz_mod_osc,       int);
    VALLOC(cz_mod_depth,     float);
    VALLOC(use_cz_envelope,  int);
    VALLOC(cz_env_depth,     float);
    
    VALLOC(use_freq_envelope,int);
    VALLOC(freq_env_depth,   float);

    VALLOC(filter_freq,      float);
    VALLOC(filter_res,       float);
    VALLOC(filter_mode,      int);
    VALLOC(filter_drive,     float);
    VALLOC(filter,           mmf_t);
    VALLOC(use_filter_envelope,   int);
    VALLOC(filter_env_depth,      float);
    VALLOC(filter_keytrack,       float);
    VALLOC(filter_update_counter, int);

    VALLOC(amp_envelope_mode, int);
    VALLOC(use_amp_envelope,  int);

    VALLOC(amp_env_val,       float);
    VALLOC(filter_env_val,    float);
    VALLOC(freq_env_val,      float);
    VALLOC(cz_env_val,        float);
    VALLOC(pwm_env_val,       float);
    VALLOC(amp_lfo_val,       float);
    VALLOC(filter_lfo_val,    float);
    VALLOC(freq_lfo_val,      float);
    VALLOC(cz_lfo_val,        float);
    VALLOC(pwm_lfo_val,       float);
    VALLOC(env_velocity,      float);
    VALLOC(amp_env_was_active,uint8_t);

    VALLOC(glissando_enable,  int);
    VALLOC(glissando_mode,    int);
    VALLOC(glissando_delta,   float);
    VALLOC(glissando_speed,   float);
    VALLOC(glissando_target,  float);
    VALLOC(glissando_time,    float);

    VALLOC(smoother_enable,    int);
    VALLOC(smoother_mode,      int);
    VALLOC(smoother_delta,     float);
    VALLOC(smoother_gain,      float);
    VALLOC(smoother_smoothing, float);

    VALLOC(sample_hold,        float);
    VALLOC(sample_hold_count,  int);
    VALLOC(sample_hold_ratio,  float);
    VALLOC(sample_hold_mode,   int);
    VALLOC(sample_hold_smooth,        float);
    VALLOC(sample_hold_jitter_target, int);

    VALLOC(freq_mod_osc,    int);
    VALLOC(freq_mod_depth,  float);
    VALLOC(freq_mod_adder,  float);
    VALLOC(freq_mod_mode,   int);
    VALLOC(freq_mod_feedback, float);
    VALLOC(freq_mod_feedback_z1, float);
    VALLOC(freq_mod_feedback_z2, float);
    
    VALLOC(pan_mod_osc,     int);
    VALLOC(pan_mod_depth,   float);
    VALLOC(pan_mod_adder,   float);
    
    VALLOC(amp_mod_osc,     int);
    VALLOC(amp_mod_depth,   float);
    VALLOC(amp_mod_adder,   float);

    VALLOC(ring_osc,        int);
    VALLOC(ring_amount,     float);

    VALLOC(pulse_width,     float);
    VALLOC(pwm_mod_osc,     int);
    VALLOC(pwm_mod_depth,   float);
    VALLOC(use_pwm_envelope,int);
    VALLOC(pwm_env_depth,   float);

    VALLOC(text,            text_t);
}

void synth_free_voices(void) {
    synth_mem_clear_static();
    VFREE(phase);            VFREE(phase_inc);       VFREE(table);
    VFREE(table_right);      VFREE(source_type);     VFREE(sample_r);
    VFREE(mip_level);
    VFREE(table_size);       VFREE(table_rate);      VFREE(table_size_rate);
    VFREE(playback_class);   VFREE(one_shot);        VFREE(latency_timestamp_ns);
    VFREE(noise_type);       VFREE(noise_bits);      VFREE(noise_tap);
    VFREE(noise_dac);        VFREE(noise_lfsr);      VFREE(noise_sample);
    VFREE(noise_mix);        VFREE(noise_source);
    VFREE(finished);         VFREE(direction);       VFREE(pingpong_reverse);
    VFREE(loop_enabled);
    VFREE(loop_count);       VFREE(loop_bounded);    VFREE(loop_remaining);
    VFREE(loop_active);
    VFREE(loop_stop_requested); VFREE(loop_release_tail); VFREE(loop_ended);
    VFREE(loop_start);       VFREE(loop_end);        VFREE(loop_start_f);
    VFREE(loop_end_f);       VFREE(loop_valid);      VFREE(loop_length);
    VFREE(loop_override);
    
    VFREE(wave_range_start);
    VFREE(wave_range_end);
    VFREE(wave_range_start_f);
    VFREE(wave_range_end_f);
    VFREE(wave_range_override);

    VFREE(amp);              VFREE(user_amp);        VFREE(pan);
    VFREE(pan_left);         VFREE(pan_right);       VFREE(delay_send);
    VFREE(chorus_send);      VFREE(reverb_send);
    VFREE(sample);
    VFREE(freq);             VFREE(note);            VFREE(midi_note);
    VFREE(last_midi_note);   VFREE(last_midi_cents); VFREE(pitch_mode);
    VFREE(midi_transpose);   VFREE(midi_cents);
    VFREE(offset_hz);        VFREE(freq_scale);
    for (int i = 0; i < SYNTH_VOICE_LINKS_MAX; i++) {
        VFREE(link_midi[i]);
        VFREE(link_velo[i]);
        VFREE(link_sync[i]);
    }
    VFREE(sync_blep);
    VFREE(link_trig);
    VFREE(link_trig_samp);
    VFREE(freq_bend);        VFREE(freq_bend_range); VFREE(freq_bend_offset);
    VFREE(amp_bend);         VFREE(amp_bend_range);  VFREE(amp_bend_offset);
    VFREE(wave_table_index); VFREE(disconnect);      VFREE(control_events);
    VFREE(record);
    free((void *)sv.record_pending);
    sv.record_pending = NULL;
    VFREE(interpolate);      VFREE(phase_reset);     VFREE(channel_pair);
    VFREE(paused);           VFREE(pause_gain);      VFREE(cue_cursor);
    VFREE(mark_go);          VFREE(mark_a);          VFREE(mark_b);

    VFREE(quantize);

    VFREE(cz_mode);          VFREE(cz_distortion);
    VFREE(cz_mod_osc);       VFREE(cz_mod_depth);
    VFREE(use_freq_envelope); VFREE(freq_env_depth); VFREE(use_cz_envelope);
    VFREE(cz_env_depth);
    VFREE(filter_freq);      VFREE(filter_res);
    VFREE(filter_mode);      VFREE(filter_drive); VFREE(filter);
    VFREE(use_filter_envelope);
    VFREE(filter_env_depth);
    VFREE(filter_keytrack);
    VFREE(filter_update_counter);
    VFREE(amp_envelope_mode); VFREE(use_amp_envelope);
    VFREE(amp_env_val);      VFREE(filter_env_val);    VFREE(freq_env_val);
    VFREE(cz_env_val);       VFREE(pwm_env_val);
    VFREE(amp_lfo_val);      VFREE(filter_lfo_val);    VFREE(freq_lfo_val);
    VFREE(cz_lfo_val);       VFREE(pwm_lfo_val);       VFREE(env_velocity);
    VFREE(amp_env_was_active);
    VFREE(glissando_enable); VFREE(glissando_mode); VFREE(glissando_delta); VFREE(glissando_speed); VFREE(glissando_target); VFREE(glissando_time);
    VFREE(smoother_enable); VFREE(smoother_mode); VFREE(smoother_delta); VFREE(smoother_gain);   VFREE(smoother_smoothing);
    VFREE(sample_hold);      VFREE(sample_hold_count); VFREE(sample_hold_ratio); VFREE(sample_hold_mode);
    VFREE(sample_hold_smooth); VFREE(sample_hold_jitter_target);
    VFREE(freq_mod_osc);     VFREE(freq_mod_depth); VFREE(freq_mod_adder); VFREE(freq_mod_mode);
    VFREE(freq_mod_feedback); VFREE(freq_mod_feedback_z1); VFREE(freq_mod_feedback_z2);
    VFREE(pan_mod_osc);      VFREE(pan_mod_depth);  VFREE(pan_mod_adder);
    VFREE(amp_mod_osc);      VFREE(amp_mod_depth);  VFREE(amp_mod_adder);
    VFREE(ring_osc); VFREE(ring_amount);
    VFREE(pulse_width); VFREE(pwm_mod_osc); VFREE(pwm_mod_depth);
    VFREE(use_pwm_envelope); VFREE(pwm_env_depth);

    VFREE(text);
}

/* ------------------------------------------------------------------ */
/* Wave table allocation                                               */
/* ------------------------------------------------------------------ */

void synth_alloc_waves(int wave_table_max) {
    int w = wave_table_max;

    WALLOC(data,         float *);
    WALLOC(data_right,   float *);
    sw.channels_data = synth_alloc(w, sizeof(float **), "channels_data");
    WALLOC(channels,     int);
    for (int lvl = 0; lvl < WAVETABLE_MIP_LEVELS; lvl++) {
        sw.mip_data[lvl] = synth_alloc(w, sizeof(float *), "mip_data");
    }
    WALLOC(mip_levels,   int);
    sw.harmonics = synth_alloc(w, sizeof(double *), "harmonics");
    WALLOC(num_harmonics, int);
    WALLOC(size,         int);
    WALLOC(rate,         float);
    WALLOC(one_shot,     int);
    WALLOC(loop_enabled, int);
    WALLOC(loop_start,   int);
    WALLOC(loop_end,     int);
    WALLOC(midi_note,    float);
    WALLOC(offset_hz,    float);
    WALLOC(direction,    float);
    WALLOC(is_heap,      int);
    WALLOC(refcount,     int);
    WALLOC(readonly,     int);
    WALLOC(name,         wave_name_t);
    WALLOC(eval_ms,      float);
    WALLOC(source,       const char *);
    WALLOC(source_is_heap, int);
    WALLOC(cues,         sk_cue_t *);
    WALLOC(num_cues,     int);
}

void synth_free_waves(void) {
    synth_mem_clear_static();
    if (sw.source && sw.source_is_heap) {
        for (int i = 0; i < synth_config.wave_table_max; i++) {
            if (sw.source_is_heap[i] && sw.source[i]) {
                free((void *)sw.source[i]);
            }
        }
    }
    for (int i = 0; i < synth_config.wave_table_max; i++) {
        if (sw.mip_levels && sw.mip_levels[i] > 0) {
            for (int lvl = 0; lvl < WAVETABLE_MIP_LEVELS; lvl++) {
                if (sw.mip_data[lvl] && sw.mip_data[lvl][i]) {
                    free(sw.mip_data[lvl][i]);
                    sw.mip_data[lvl][i] = NULL;
                }
            }
        }
    }
    for (int lvl = 0; lvl < WAVETABLE_MIP_LEVELS; lvl++) {
        if (sw.mip_data[lvl]) {
            free(sw.mip_data[lvl]);
            sw.mip_data[lvl] = NULL;
        }
    }
    if (sw.harmonics) {
        for (int i = 0; i < synth_config.wave_table_max; i++) {
            if (sw.harmonics[i]) {
                free(sw.harmonics[i]);
                sw.harmonics[i] = NULL;
            }
        }
        free(sw.harmonics);
        sw.harmonics = NULL;
    }
    for (int i = 0; i < synth_config.wave_table_max; i++) {
        if (sw.data_right && sw.data_right[i]) {
            free(sw.data_right[i]);
            sw.data_right[i] = NULL;
        }
        if (sw.channels_data && sw.channels_data[i]) {
            int chs = sw.channels ? sw.channels[i] : 0;
            for (int c = 2; c < chs; c++) {
                if (sw.channels_data[i][c]) free(sw.channels_data[i][c]);
            }
            free(sw.channels_data[i]);
            sw.channels_data[i] = NULL;
        }
    }
    if (sw.channels_data) {
        free(sw.channels_data);
        sw.channels_data = NULL;
    }
    WFREE(num_harmonics);
    WFREE(mip_levels);
    WFREE(data);         WFREE(data_right);   WFREE(channels);
    WFREE(size);         WFREE(rate);
    WFREE(one_shot);     WFREE(loop_enabled); WFREE(loop_start);
    WFREE(loop_end);     WFREE(midi_note);    WFREE(offset_hz);
    WFREE(direction);    WFREE(is_heap);      WFREE(refcount);
    WFREE(readonly);     WFREE(name);
    WFREE(eval_ms);      WFREE(source);       WFREE(source_is_heap);
    if (sw.cues) {
        for (int i = 0; i < synth_config.wave_table_max; i++) {
            if (sw.cues[i]) free(sw.cues[i]);
        }
    }
    WFREE(cues);
    WFREE(num_cues);
}

#include "../src/gen/synth_alloc_gen.c"
