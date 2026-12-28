#include "skred_clock.h"
#include "seq.h"
#include "seq-internal.h"
#include "synth.h"

#include <stdlib.h>
#include <string.h>

struct skred_clock {
    double sample_rate;
    skred_clock_callbacks_t cb;
    int has_cb;
    uint64_t sample_cursor;
    sk_seq_state_t seq;
};

static _Thread_local skred_clock_t *s_active_clock = NULL;

static void clock_event_trampoline(const event_t *event) {
    (void)event;
}

static void clock_pattern_trampoline(int pattern, int step, const event_program_t *program) {
    if (s_active_clock && s_active_clock->has_cb && s_active_clock->cb.exec_step) {
        s_active_clock->cb.exec_step(s_active_clock->cb.user, pattern, step, program);
    }
}

static double clock_stream_trampoline(int container_id, int stream_id) {
    if (s_active_clock && s_active_clock->has_cb && s_active_clock->cb.pull_stream) {
        return s_active_clock->cb.pull_stream(s_active_clock->cb.user, container_id, stream_id);
    }
    return 0.0;
}

sk_seq_state_t *skred_clock_seq(skred_clock_t *clock) {
    return clock ? &clock->seq : &skred_global_seq;
}

skred_clock_t *skred_clock_bind(skred_clock_t *clock) {
    skred_clock_t *prev = s_active_clock;
    s_active_clock = clock;
    seq_bind(clock ? &clock->seq : NULL);
    return prev;
}

skred_clock_t *skred_clock_create(double sample_rate,
                                  const skred_clock_callbacks_t *callbacks) {
    skred_clock_t *clock = (skred_clock_t *)calloc(1, sizeof(skred_clock_t));
    if (!clock) return NULL;
    clock->sample_rate = (sample_rate > 0.0) ? sample_rate : 48000.0;
    if (callbacks) {
        clock->cb = *callbacks;
        clock->has_cb = 1;
    }
    clock->seq.current_pattern = -1;
    clock->seq.requested_frames_per_callback = SEQ_FRAMES_PER_CALLBACK;
    clock->seq.active_scene = -1;
    clock->seq.pending_scene = -1;
    clock->seq.sample_rate = clock->sample_rate;
    clock->seq.use_clock_cursor = 1;
    s_active_clock = clock;
    seq_bind(&clock->seq);
    if (clock->has_cb && clock->cb.event_sink) {
        seq_event_sink_set(clock->cb.event_sink);
    }
    if (clock->has_cb && clock->cb.pull_stream) {
        seq_stream_pull_hook_set(clock_stream_trampoline);
    }
    seq_init_ctx(&clock->seq);
    tempo_set_ctx(&clock->seq, 120.0f);
    return clock;
}

void skred_clock_destroy(skred_clock_t *clock) {
    if (!clock) return;
    pattern_reset_ctx(&clock->seq, -1);
    if (s_active_clock == clock) {
        s_active_clock = NULL;
        seq_bind(NULL);
    }
    free(clock);
}

void skred_clock_reset(skred_clock_t *clock) {
    if (!clock) return;
    s_active_clock = clock;
    seq_bind(&clock->seq);
    clock->sample_cursor = 0;
    clock->seq.sample_cursor = 0;
    clock->seq.sample_rate = clock->sample_rate;
    clock->seq.use_clock_cursor = 1;
    seq_init_ctx(&clock->seq);
    tempo_set_ctx(&clock->seq, 120.0f);
}

uint64_t skred_clock_sample_now(const skred_clock_t *clock) {
    return clock ? clock->sample_cursor : SAMPLE_COUNT_GET();
}

void skred_clock_process_block(skred_clock_t *clock, skred_dsp_t *dsp,
                               float *output, const float *input,
                               int frames, int out_channels, int in_channels) {
    if (!dsp || !output || frames <= 0) return;
    skred_clock_t *prev_clock = s_active_clock;
    sk_seq_state_t *prev_seq = seq_bind(clock ? &clock->seq : NULL);
    sk_seq_state_t *sq = clock ? &clock->seq : &skred_global_seq;
    if (clock) {
        s_active_clock = clock;
        clock->sample_cursor = skred_dsp_sample_count(dsp);
        clock->seq.sample_cursor = clock->sample_cursor;
        if (clock->has_cb && clock->cb.event_sink) {
            seq_event_sink_set(clock->cb.event_sink);
        }
        if (clock->has_cb && clock->cb.pull_stream) {
            seq_stream_pull_hook_set(clock_stream_trampoline);
        }
    }

    uint64_t block_end = skred_dsp_sample_count(dsp) + (uint64_t)frames;
    int offset = 0;
    while (offset < frames) {
        uint64_t now = skred_dsp_sample_count(dsp);
        if (clock) {
            clock->sample_cursor = now;
            clock->seq.sample_cursor = now;
        }
        uint64_t boundary = 0;
        int immediate_passes = 0;
        do {
            seq_ctx(sq, now, clock_event_trampoline, clock_pattern_trampoline);
            if (!seq_next_boundary_ctx(sq, now, block_end, &boundary) || boundary != now) break;
            immediate_passes++;
        } while (immediate_passes < SEQ_MAX_CATCHUP_TICKS);

        int segment_frames = frames - offset;
        if (boundary > now && boundary < block_end) {
            uint64_t until_boundary = boundary - now;
            if (until_boundary < (uint64_t)segment_frames) {
                segment_frames = (int)until_boundary;
            }
        }

        float *segment_output = output + ((size_t)offset * (size_t)out_channels);
        const float *segment_input = input ? (input + ((size_t)offset * (size_t)in_channels)) : NULL;
        skred_dsp_render(dsp, segment_output, segment_input, segment_frames,
                         out_channels, in_channels);
        offset += segment_frames;
    }
    if (clock) {
        clock->sample_cursor = skred_dsp_sample_count(dsp);
        clock->seq.sample_cursor = clock->sample_cursor;
    }
    s_active_clock = prev_clock;
    seq_bind(prev_seq);
}

void skred_clock_process_block_host(const event_t *(*unused_evt_sig),
                                    void (*event_fn)(const event_t *),
                                    void (*pattern_fn)(int, int, const event_program_t *),
                                    void *engine_ptr,
                                    float *output, const float *input,
                                    int frames, int out_channels, int in_channels,
                                    float *capture_frames, int capture_channels,
                                    void *capture_bus_tmpl,
                                    skred_clock_segment_fn on_segment, void *seg_user) {
    (void)unused_evt_sig;
    (void)capture_frames;
    (void)capture_channels;
    skred_engine_t *eng = (skred_engine_t *)engine_ptr;
    uint64_t block_end = (eng ? atomic_load_uint64(&eng->sample_count) : SAMPLE_COUNT_GET()) + (uint64_t)frames;
    int offset = 0;
    while (offset < frames) {
        uint64_t now = eng ? atomic_load_uint64(&eng->sample_count) : SAMPLE_COUNT_GET();
        uint64_t boundary = 0;
        int immediate_passes = 0;
        do {
            seq(now, event_fn, pattern_fn);
            if (!seq_next_boundary(now, block_end, &boundary) || boundary != now) break;
            immediate_passes++;
        } while (immediate_passes < SEQ_MAX_CATCHUP_TICKS);

        int segment_frames = frames - offset;
        if (boundary > now && boundary < block_end) {
            uint64_t until_boundary = boundary - now;
            if (until_boundary < (uint64_t)segment_frames) {
                segment_frames = (int)until_boundary;
            }
        }

        float *segment_output = output + ((size_t)offset * (size_t)out_channels);
        float *segment_input = input ? ((float *)input + ((size_t)offset * (size_t)in_channels)) : NULL;
        synth_record_bus_t segment_bus;
        synth_record_bus_t *segment_capture_bus = NULL;
        if (capture_bus_tmpl) {
            segment_bus = *(const synth_record_bus_t *)capture_bus_tmpl;
            segment_bus.frames += (size_t)offset * (size_t)segment_bus.channels;
            segment_capture_bus = &segment_bus;
        }
        synth_capture((skred_engine_t *)engine_ptr, segment_output, segment_input,
                      segment_frames, out_channels, in_channels, segment_capture_bus);
        if (on_segment) {
            on_segment(seg_user, segment_output, segment_frames, out_channels);
        }
        offset += segment_frames;
    }
}
