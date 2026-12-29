#include "skred_dsp.h"
#include "synth.h"
#include "synth-internal.h"
#include "synth-alloc.h"
#include "synth-config.h"
#include "automation-runtime.h"

#include <stdlib.h>
#include <string.h>

struct skred_dsp {
    skred_engine_t engine;
    skred_event_sink_t sink;
    int has_sink;
    int initialized;
};

static const skred_event_sink_t *s_dsp_event_sink = NULL;
static _Thread_local skred_dsp_t *s_active_dsp = NULL;
static float (*s_tempo_bpm_fn)(void) = NULL;
static float (*s_container_voice_gain_fn)(int voice) = NULL;
static int (*s_container_owner_delay_fn)(int bus) = NULL;
static int (*s_container_owner_voice_fn)(int voice) = NULL;

void synth_dsp_tempo_hook_set(float (*get_bpm_fn)(void)) {
    s_tempo_bpm_fn = get_bpm_fn;
}

void synth_dsp_container_hooks_set(float (*voice_gain_fn)(int voice),
                                   int (*owner_delay_fn)(int bus),
                                   int (*owner_voice_fn)(int voice)) {
    s_container_voice_gain_fn = voice_gain_fn;
    s_container_owner_delay_fn = owner_delay_fn;
    s_container_owner_voice_fn = owner_voice_fn;
}

float synth_host_tempo_bpm(void) {
    return s_tempo_bpm_fn ? s_tempo_bpm_fn() : 120.0f;
}

float synth_host_voice_gain(int voice) {
    return s_container_voice_gain_fn ? s_container_voice_gain_fn(voice) : 1.0f;
}

int synth_host_owner_delay(int bus) {
    return s_container_owner_delay_fn ? s_container_owner_delay_fn(bus) : -1;
}

int synth_host_owner_voice(int voice) {
    return s_container_owner_voice_fn ? s_container_owner_voice_fn(voice) : -1;
}

void synth_dsp_global_event_sink_set(const skred_event_sink_t *sink) {
    s_dsp_event_sink = sink;
}

void synth_emit_voice_reset(int voice) {
    const skred_event_sink_t *sink = (s_active_dsp && s_active_dsp->has_sink)
                                         ? &s_active_dsp->sink
                                         : s_dsp_event_sink;
    if (sink && sink->voice_reset) {
        sink->voice_reset(sink->user, voice);
    }
}

void synth_emit_voice_event(uint32_t type, uint64_t sample, int voice) {
    const skred_event_sink_t *sink = (s_active_dsp && s_active_dsp->has_sink)
                                         ? &s_active_dsp->sink
                                         : s_dsp_event_sink;
    if (sink && sink->voice_event) {
        sink->voice_event(sink->user, type, sample, voice);
    }
}

void synth_emit_cue_event(uint64_t sample, int voice, int wave, int cue_index,
                          uint32_t cue_start, uint32_t cue_end, uint32_t cue_type) {
    const skred_event_sink_t *sink = (s_active_dsp && s_active_dsp->has_sink)
                                         ? &s_active_dsp->sink
                                         : s_dsp_event_sink;
    if (sink && sink->cue_event) {
        sink->cue_event(sink->user, sample, voice, wave, cue_index,
                        cue_start, cue_end, cue_type);
    }
}

skred_dsp_t *skred_dsp_create(const skred_dsp_config_t *cfg) {
    skred_dsp_t *dsp = (skred_dsp_t *)calloc(1, sizeof(skred_dsp_t));
    if (!dsp) return NULL;

    double sr = (cfg && cfg->sample_rate > 0.0) ? cfg->sample_rate : (double)SKRED_DEFAULT_SAMPLE_RATE;
    int voices = (cfg && cfg->max_voices > 0) ? cfg->max_voices : 8;

    if (cfg && cfg->event_sink) {
        dsp->sink = *cfg->event_sink;
        dsp->has_sink = 1;
    }

    s_active_dsp = dsp;
    synth_active_bind(&dsp->engine);
    synth_config_defaults_ctx(&dsp->engine);
    if (cfg && cfg->max_waves > 0) {
        dsp->engine.config.wave_table_max = cfg->max_waves;
    }
    synth_init_ctx(&dsp->engine, voices);
    synth_sample_rate_set_ctx(&dsp->engine, (int)sr);
    wave_table_init_ctx(&dsp->engine, 0);
    voice_init_ctx(&dsp->engine);
    dsp->initialized = 1;
    return dsp;
}

void skred_dsp_destroy(skred_dsp_t *dsp) {
    if (!dsp) return;
    if (dsp->initialized) {
        wave_free_ctx(&dsp->engine);
        synth_free_ctx(&dsp->engine);
        if (s_active_dsp == dsp) {
            s_active_dsp = NULL;
            synth_active_bind(NULL);
        }
    }
    free(dsp);
}

void skred_dsp_reset(skred_dsp_t *dsp) {
    if (!dsp || !dsp->initialized) return;
    skred_dsp_t *prev_dsp = s_active_dsp;
    skred_engine_t *prev_eng = synth_active_bind(&dsp->engine);
    s_active_dsp = dsp;
    voice_init_ctx(&dsp->engine);
    delay_clear(&dsp->engine);
    chorus_bus_clear_ctx(&dsp->engine);
    reverb_bus_clear_ctx(&dsp->engine);
    synth_active_bind(prev_eng);
    s_active_dsp = prev_dsp;
}

int skred_dsp_set_sample_rate(skred_dsp_t *dsp, double sample_rate) {
    if (!dsp || sample_rate <= 0.0) return -1;
    return synth_sample_rate_set_ctx(&dsp->engine, (int)sample_rate);
}

void skred_dsp_set_event_sink(skred_dsp_t *dsp, const skred_event_sink_t *sink) {
    if (!dsp) {
        synth_dsp_global_event_sink_set(sink);
        return;
    }
    if (sink) {
        dsp->sink = *sink;
        dsp->has_sink = 1;
    } else {
        memset(&dsp->sink, 0, sizeof(dsp->sink));
        dsp->has_sink = 0;
    }
}

int skred_dsp_exec_op(skred_dsp_t *dsp, int voice, synth_op_id_t op_id, float value) {
    if (!dsp || !dsp->initialized) return -1;
    skred_dsp_t *prev_dsp = s_active_dsp;
    skred_engine_t *prev_eng = synth_active_bind(&dsp->engine);
    s_active_dsp = dsp;
    int r = synth_op_execute_ctx(&dsp->engine, voice, op_id, value);
    synth_active_bind(prev_eng);
    s_active_dsp = prev_dsp;
    return r;
}

void skred_dsp_render(skred_dsp_t *dsp, float *output, const float *input,
                      int frames, int out_channels, int in_channels) {
    if (!dsp || !dsp->initialized || !output || frames <= 0) return;
    skred_dsp_t *prev_dsp = s_active_dsp;
    skred_engine_t *prev_eng = synth_active_bind(&dsp->engine);
    s_active_dsp = dsp;
    synth_capture(&dsp->engine, output, (float *)input, frames,
                  out_channels, in_channels, NULL);
    synth_active_bind(prev_eng);
    s_active_dsp = prev_dsp;
}

void skred_dsp_begin_config(skred_dsp_t *dsp) {
    if (!dsp || !dsp->initialized) return;
    s_active_dsp = dsp;
    synth_active_bind(&dsp->engine);
}

void skred_dsp_end_config(skred_dsp_t *dsp) {
    (void)dsp;
}

struct skred_engine_s *skred_dsp_engine(skred_dsp_t *dsp) {
    return dsp ? &dsp->engine : NULL;
}

uint64_t skred_dsp_sample_count(const skred_dsp_t *dsp) {
    if (!dsp) return 0;
    return atomic_load_uint64(&((skred_dsp_t *)dsp)->engine.sample_count);
}

double skred_dsp_sample_rate(const skred_dsp_t *dsp) {
    if (!dsp) return 0.0;
    return (double)dsp->engine.sample_rate;
}
