#include "skred_bundle.h"
#include "control-events.h"
#include "seq.h"
#include "synth.h"
#include "synth-state.h"
#include "automation-runtime.h"
#include "vendor/sk_auto/sk_auto.h"

#include <stdlib.h>
#include <string.h>

#define SKRED_PLAYER_EVT_CAP 256

typedef struct {
    int32_t type;
    int32_t voice;
    int32_t pattern;
    int32_t step;
    int32_t id;
    int32_t tag;
    double value[3];
} skred_player_evt_t;

typedef struct {
    skred_dsp_t *dsp;
    skred_bundle_player_t *player;
    skred_clock_t *clk;
    skred_event_sink_t sink;
    skred_player_evt_t evt_ring[SKRED_PLAYER_EVT_CAP];
    uint32_t evt_head;
    uint32_t evt_tail;
    int playing;
    int loaded;
    int initial_scene;
} skred_player_handle_t;

static void player_evt_push(skred_player_handle_t *h, int32_t type,
                            int32_t voice, int32_t pattern, int32_t step,
                            int32_t id, int32_t tag,
                            int value_count, const double *vals) {
    if (!h) return;
    uint32_t next = (h->evt_head + 1u) & (SKRED_PLAYER_EVT_CAP - 1u);
    if (next == h->evt_tail) {
        h->evt_tail = (h->evt_tail + 1u) & (SKRED_PLAYER_EVT_CAP - 1u);
    }
    skred_player_evt_t *e = &h->evt_ring[h->evt_head];
    e->type = type;
    e->voice = voice;
    e->pattern = pattern;
    e->step = step;
    e->id = id;
    e->tag = tag;
    e->value[0] = (vals && value_count > 0) ? vals[0] : 0.0;
    e->value[1] = (vals && value_count > 1) ? vals[1] : 0.0;
    e->value[2] = (vals && value_count > 2) ? vals[2] : 0.0;
    h->evt_head = next;
}

static void on_player_voice_event(void *user, uint32_t type, uint64_t sample, int voice) {
    (void)sample;
    player_evt_push((skred_player_handle_t *)user, (int32_t)type, voice, -1, -1, 0, 0, 0, NULL);
}

static void on_player_pattern_event(void *user, uint32_t type, uint64_t sample, int pattern, int step) {
    (void)sample;
    player_evt_push((skred_player_handle_t *)user, (int32_t)type, -1, pattern, step, 0, 0, 0, NULL);
}

static void on_player_user_event(void *user, uint64_t sample, int voice, int pattern,
                                 int step, int tag, uint32_t opcode, int id,
                                 int value_count, const double *value) {
    (void)sample; (void)opcode;
    player_evt_push((skred_player_handle_t *)user, SKRED_CONTROL_EVENT_USER,
                    voice, pattern, step, id, tag, value_count, value);
}

static void on_player_rack_event(void *user, uint32_t type, uint64_t sample, int id,
                                 int step, int tag, double value) {
    (void)sample;
    player_evt_push((skred_player_handle_t *)user, (int32_t)type, -1, -1, step, id, tag, 1, &value);
}

void *skred_player_open(double sample_rate) {
    skred_player_handle_t *h = (skred_player_handle_t *)calloc(1, sizeof(skred_player_handle_t));
    if (!h) return NULL;
    h->sink.user = h;
    h->sink.voice_event = on_player_voice_event;
    h->sink.pattern_event = on_player_pattern_event;
    h->sink.user_event = on_player_user_event;
    h->sink.rack_event = on_player_rack_event;

    skred_dsp_config_t cfg = {
        .sample_rate = (sample_rate > 0.0) ? sample_rate : 48000.0,
        .max_voices = 256,
        .max_waves = 0,
        .event_sink = &h->sink
    };
    h->dsp = skred_dsp_create(&cfg);
    h->player = h->dsp ? skred_bundle_player_create(h->dsp) : NULL;
    skred_clock_callbacks_t cbs = {
        .user = h->player,
        .exec_step = skred_bundle_exec_step,
        .event_sink = &h->sink
    };
    h->clk = h->player ? skred_clock_create(cfg.sample_rate, &cbs) : NULL;
    if (!h->dsp || !h->player || !h->clk) {
        if (h->clk) skred_clock_destroy(h->clk);
        if (h->player) skred_bundle_player_destroy(h->player);
        if (h->dsp) skred_dsp_destroy(h->dsp);
        free(h);
        return NULL;
    }
    h->playing = 0;
    h->loaded = 0;
    return h;
}

void skred_player_close(void *ptr) {
    skred_player_handle_t *h = (skred_player_handle_t *)ptr;
    if (!h) return;
    if (h->clk) skred_clock_destroy(h->clk);
    if (h->player) skred_bundle_player_destroy(h->player);
    if (h->dsp) skred_dsp_destroy(h->dsp);
    free(h);
}

int skred_player_load_skb(void *ptr, const uint8_t *data, int len) {
    skred_player_handle_t *h = (skred_player_handle_t *)ptr;
    if (!h || !data || len <= 0) return -1;
    skred_dsp_reset(h->dsp);
    skred_clock_reset(h->clk);
    int rc = skred_bundle_load(h->player, data, (size_t)len);
    h->loaded = (rc == 0) ? 1 : 0;
    h->initial_scene = (rc == 0) ? seq_scene_active_get() : -1;
    return rc;
}

void skred_player_render(void *ptr, float *out_interleaved, int frames) {
    skred_player_handle_t *h = (skred_player_handle_t *)ptr;
    if (!out_interleaved || frames <= 0) return;
    memset(out_interleaved, 0, (size_t)frames * 2u * sizeof(float));
    if (!h || !h->loaded) return;
    if (h->playing) {
        skred_clock_process_block(h->clk, h->dsp, out_interleaved, NULL, frames, 2, 0);
    } else {
        skred_engine_t *eng = skred_dsp_engine(h->dsp);
        uint64_t saved_sc = skred_dsp_sample_count(h->dsp);
        skred_dsp_render(h->dsp, out_interleaved, NULL, frames, 2, 0);
        if (eng) atomic_store_uint64(&eng->sample_count, saved_sc);
    }
}

void skred_player_set_playing(void *ptr, int playing) {
    skred_player_handle_t *h = (skred_player_handle_t *)ptr;
    if (h) h->playing = playing ? 1 : 0;
}

static void player_silence_all(skred_player_handle_t *h) {
    skred_engine_t *eng = (h && h->dsp) ? skred_dsp_engine(h->dsp) : &skred_global_engine;
    sk_auto_rt_t *prev_auto = eng->auto_rt ? sk_auto_rt_bind(eng->auto_rt) : NULL;
    for (int v = 0; v < eng->config.voice_max; v++) {
        for (int l = 0; l < AUTO_LANES_PER_VOICE; l++) {
            auto_lane_stop(v, l);
        }
        if (SK_ENG_SV(eng).amp_env_val && (!SK_ENG_SV(eng).one_shot || !SK_ENG_SV(eng).one_shot[v])) {
            SK_ENG_SV(eng).amp_env_val[v] = 0.0f;
        }
        if (SK_ENG_SV(eng).finished && SK_ENG_SV(eng).one_shot && SK_ENG_SV(eng).one_shot[v]) {
            SK_ENG_SV(eng).finished[v] = 1;
        }
    }
    if (eng->auto_rt) sk_auto_rt_bind(prev_auto);
    delay_clear(eng);
    chorus_bus_clear_ctx(eng);
    reverb_bus_clear_ctx(eng);
}

void skred_player_stop(void *ptr) {
    skred_player_handle_t *h = (skred_player_handle_t *)ptr;
    if (!h) return;
    h->playing = 0;
    player_silence_all(h);
    skred_clock_t *prev_clk = skred_clock_bind(h->clk);
    int sc = seq_scene_active_get();
    if (sc < 0) sc = h->initial_scene;
    if (sc >= 0) seq_scene_now(sc);
    skred_clock_bind(prev_clk);
}

void skred_player_panic(void *ptr) {
    skred_player_handle_t *h = (skred_player_handle_t *)ptr;
    if (!h || !h->dsp) return;
    h->playing = 0;
    player_silence_all(h);
    skred_clock_t *prev_clk = skred_clock_bind(h->clk);
    if (h->initial_scene >= 0) {
        seq_scene_now(h->initial_scene);
    } else {
        int sc = seq_scene_active_get();
        if (sc >= 0) seq_scene_now(sc);
    }
    skred_clock_bind(prev_clk);
}

int skred_player_scene_now(void *ptr, int scene) {
    skred_player_handle_t *h = (skred_player_handle_t *)ptr;
    if (!h || !h->loaded) return -1;
    skred_engine_t *eng = skred_dsp_engine(h->dsp);
    int nvoices = eng ? eng->config.voice_max : 0;
    for (int v = 0; v < nvoices; v++) {
        skred_dsp_exec_op(h->dsp, v, SYNTH_OP_RELEASE, 0.0f);
    }
    skred_clock_t *prev_clk = skred_clock_bind(h->clk);
    seq_scene_now(scene);
    skred_clock_bind(prev_clk);
    return 0;
}

int skred_player_scene_cue(void *ptr, int scene) {
    skred_player_handle_t *h = (skred_player_handle_t *)ptr;
    if (!h || !h->loaded) return -1;
    skred_clock_t *prev_clk = skred_clock_bind(h->clk);
    seq_scene_cue(scene);
    skred_clock_bind(prev_clk);
    return 0;
}

int skred_player_pending_scene(void *ptr) {
    skred_player_handle_t *h = (skred_player_handle_t *)ptr;
    if (!h || !h->clk) return seq_scene_pending_get();
    skred_clock_t *prev = skred_clock_bind(h->clk);
    int res = seq_scene_pending_get();
    skred_clock_bind(prev);
    return res;
}

int skred_player_active_scene(void *ptr) {
    skred_player_handle_t *h = (skred_player_handle_t *)ptr;
    if (!h || !h->clk) return seq_scene_active_get();
    skred_clock_t *prev = skred_clock_bind(h->clk);
    int res = seq_scene_active_get();
    skred_clock_bind(prev);
    return res;
}

const char *skred_player_scene_title(void *ptr, int scene) {
    skred_player_handle_t *h = (skred_player_handle_t *)ptr;
    if (!h || !h->clk) return seq_scene_text_get(scene);
    skred_clock_t *prev = skred_clock_bind(h->clk);
    const char *res = seq_scene_text_get(scene);
    skred_clock_bind(prev);
    return res;
}

void skred_player_set_tempo(void *ptr, float bpm) {
    skred_player_handle_t *h = (skred_player_handle_t *)ptr;
    if (bpm <= 0.0f) return;
    if (!h || !h->clk) {
        tempo_set((double)bpm);
        return;
    }
    skred_clock_t *prev = skred_clock_bind(h->clk);
    tempo_set((double)bpm);
    skred_clock_bind(prev);
}

float skred_player_get_tempo(void *ptr) {
    skred_player_handle_t *h = (skred_player_handle_t *)ptr;
    if (!h || !h->clk) return tempo_bpm_get();
    skred_clock_t *prev = skred_clock_bind(h->clk);
    float res = tempo_bpm_get();
    skred_clock_bind(prev);
    return res;
}

void skred_player_set_volume(void *ptr, float db) {
    skred_player_handle_t *h = (skred_player_handle_t *)ptr;
    skred_engine_t *eng = (h && h->dsp) ? skred_dsp_engine(h->dsp) : &skred_global_engine;
    volume_set_ctx(eng, db);
}

int skred_player_exec_op(void *ptr, int voice, int op_id, float val) {
    skred_player_handle_t *h = (skred_player_handle_t *)ptr;
    if (!h || !h->dsp) return -1;
    return skred_dsp_exec_op(h->dsp, voice, (synth_op_id_t)op_id, val);
}

int skred_player_poll_event(void *ptr, int32_t *out_i6, double *out_d3) {
    skred_player_handle_t *h = (skred_player_handle_t *)ptr;
    if (!h || h->evt_tail == h->evt_head) return 0;
    const skred_player_evt_t *e = &h->evt_ring[h->evt_tail];
    if (out_i6) {
        out_i6[0] = e->type;
        out_i6[1] = e->voice;
        out_i6[2] = e->pattern;
        out_i6[3] = e->step;
        out_i6[4] = e->id;
        out_i6[5] = e->tag;
    }
    if (out_d3) {
        out_d3[0] = e->value[0];
        out_d3[1] = e->value[1];
        out_d3[2] = e->value[2];
    }
    h->evt_tail = (h->evt_tail + 1u) & (SKRED_PLAYER_EVT_CAP - 1u);
    return 1;
}

int skred_player_voice_configured(void *ptr, int voice) {
    skred_player_handle_t *h = (skred_player_handle_t *)ptr;
    if (!h || !h->player) return 0;
    return skred_bundle_voice_configured(h->player, voice);
}

const char *skred_player_voice_title(void *ptr, int voice) {
    skred_player_handle_t *h = (skred_player_handle_t *)ptr;
    return skred_bundle_voice_title_ex(h ? h->player : NULL, voice);
}

int skred_player_voice_one_shot(void *ptr, int voice) {
    skred_player_handle_t *h = (skred_player_handle_t *)ptr;
    skred_engine_t *eng = (h && h->dsp) ? skred_dsp_engine(h->dsp) : &skred_global_engine;
    if (voice < 0 || voice >= eng->config.voice_max || !SK_ENG_SV(eng).one_shot) return 0;
    return SK_ENG_SV(eng).one_shot[voice] ? 1 : 0;
}
