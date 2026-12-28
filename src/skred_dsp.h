#ifndef SKRED_DSP_CONTRACT_H
#define SKRED_DSP_CONTRACT_H

#include <stdint.h>
#include "synth-ops.h"
#include "control-events.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Layer 1 Contract: Real-Time DSP Kernel
 *
 * Usable without Skode, sequencer, MIDI, networking, or audio drivers.
 * All render/control execution paths are deterministic, bounded, and
 * allocation-free.
 */

typedef struct skred_dsp skred_dsp_t;

typedef struct skred_dsp_config {
    double sample_rate;
    int max_voices;
    int max_waves;
    const skred_event_sink_t *event_sink;
} skred_dsp_config_t;

skred_dsp_t *skred_dsp_create(const skred_dsp_config_t *cfg);
void skred_dsp_destroy(skred_dsp_t *dsp);
void skred_dsp_reset(skred_dsp_t *dsp);
int skred_dsp_set_sample_rate(skred_dsp_t *dsp, double sample_rate);
void skred_dsp_set_event_sink(skred_dsp_t *dsp, const skred_event_sink_t *sink);

/* Real-time safe parameter & voice op dispatch */
int skred_dsp_exec_op(skred_dsp_t *dsp, int voice, synth_op_id_t op_id, float value);

/* Deterministic, allocation-free stereo/multi-channel render */
void skred_dsp_render(skred_dsp_t *dsp, float *output, const float *input,
                      int frames, int out_channels, int in_channels);

/* Bind/sync an instance for direct Layer 1 setup helpers (used by skred_bundle) */
void skred_dsp_begin_config(skred_dsp_t *dsp);
void skred_dsp_end_config(skred_dsp_t *dsp);

/* Direct engine/clock accessors for Layer 2 kernels (skred_clock, skred_bundle) */
struct skred_engine_s;
struct skred_engine_s *skred_dsp_engine(skred_dsp_t *dsp);
uint64_t skred_dsp_sample_count(const skred_dsp_t *dsp);
double skred_dsp_sample_rate(const skred_dsp_t *dsp);

#ifdef __cplusplus
}
#endif

#endif /* SKRED_DSP_CONTRACT_H */
