#ifndef SKRED_CLOCK_CONTRACT_H
#define SKRED_CLOCK_CONTRACT_H

#include <stdint.h>
#include "control-events.h"
#include "skred_dsp.h"
#include "seq.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Layer 2 Contract: Sample-Accurate Clock & Event Kernel
 *
 * Separates sample clock, block-splitting render loop, lock-free pattern
 * publication, and container-core isolation from the Skode front end and
 * host audio/network drivers.
 */

typedef struct skred_clock skred_clock_t;
typedef struct event_program event_program_t;

typedef void (*skred_clock_step_exec_fn)(void *user, int pattern, int step,
                                         const event_program_t *program);
typedef double (*skred_clock_stream_pull_fn)(void *user, int container_id,
                                           int stream_id);

typedef struct skred_clock_callbacks {
    void *user;
    skred_clock_step_exec_fn exec_step;
    skred_clock_stream_pull_fn pull_stream;
    const skred_event_sink_t *event_sink;
} skred_clock_callbacks_t;

skred_clock_t *skred_clock_create(double sample_rate,
                                  const skred_clock_callbacks_t *callbacks);
void skred_clock_destroy(skred_clock_t *clock);
void skred_clock_reset(skred_clock_t *clock);
uint64_t skred_clock_sample_now(const skred_clock_t *clock);
sk_seq_state_t *skred_clock_seq(skred_clock_t *clock);
skred_clock_t *skred_clock_bind(skred_clock_t *clock);

/* Sample-accurate block-splitting process loop (extracted from internal_synth_process) */
void skred_clock_process_block(skred_clock_t *clock, skred_dsp_t *dsp,
                               float *output, const float *input,
                               int frames, int out_channels, int in_channels);

/* Host-adapter variant supporting capture bus & per-segment observer (used by api.c) */
typedef void (*skred_clock_segment_fn)(void *user, const float *segment_out,
                                       int segment_frames, int out_channels);
void skred_clock_process_block_host(const event_t *(*unused_evt_sig),
                                    void (*event_fn)(const event_t *),
                                    void (*pattern_fn)(int, int, const event_program_t *),
                                    void *engine_ptr,
                                    float *output, const float *input,
                                    int frames, int out_channels, int in_channels,
                                    float *capture_frames, int capture_channels,
                                    void *capture_bus_tmpl,
                                    skred_clock_segment_fn on_segment, void *seg_user);

#ifdef __cplusplus
}
#endif

#endif /* SKRED_CLOCK_CONTRACT_H */
