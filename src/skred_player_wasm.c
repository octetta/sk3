#include "skred_bundle.h"
#include "seq.h"
#include "synth.h"
#include "synth-state.h"

#include <stdlib.h>
#include <string.h>

typedef struct {
    skred_dsp_t *dsp;
    skred_bundle_player_t *player;
    skred_clock_t *clk;
    int playing;
    int loaded;
    int initial_scene;
} skred_player_handle_t;

void *skred_player_open(double sample_rate) {
    skred_player_handle_t *h = (skred_player_handle_t *)calloc(1, sizeof(skred_player_handle_t));
    if (!h) return NULL;
    skred_dsp_config_t cfg = {
        .sample_rate = (sample_rate > 0.0) ? sample_rate : 48000.0,
        .max_voices = 256,
        .max_waves = 0
    };
    h->dsp = skred_dsp_create(&cfg);
    h->player = h->dsp ? skred_bundle_player_create(h->dsp) : NULL;
    skred_clock_callbacks_t cbs = {
        .user = h->player,
        .exec_step = skred_bundle_exec_step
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
        skred_dsp_render(h->dsp, out_interleaved, NULL, frames, 2, 0);
    }
}

void skred_player_set_playing(void *ptr, int playing) {
    skred_player_handle_t *h = (skred_player_handle_t *)ptr;
    if (h) h->playing = playing ? 1 : 0;
}

void skred_player_stop(void *ptr) {
    skred_player_handle_t *h = (skred_player_handle_t *)ptr;
    if (!h) return;
    h->playing = 0;
    for (int v = 0; v < synth_config.voice_max; v++) {
        skred_dsp_exec_op(h->dsp, v, SYNTH_OP_RELEASE, 0.0f);
    }
    int sc = seq_scene_active_get();
    if (sc < 0) sc = h->initial_scene;
    if (sc >= 0) seq_scene_now(sc);
}

void skred_player_panic(void *ptr) {
    skred_player_handle_t *h = (skred_player_handle_t *)ptr;
    if (!h || !h->dsp) return;
    h->playing = 0;
    for (int v = 0; v < synth_config.voice_max; v++) {
        skred_dsp_exec_op(h->dsp, v, SYNTH_OP_RELEASE, 0.0f);
        if (sv.amp_env_val) sv.amp_env_val[v] = 0.0f;
        if (sv.finished && sv.one_shot && sv.one_shot[v]) sv.finished[v] = 1;
    }
    delay_clear(&skred_global_engine);
    chorus_bus_clear();
    reverb_bus_clear();
    int sc = seq_scene_active_get();
    if (sc < 0) sc = h->initial_scene;
    if (sc >= 0) seq_scene_now(sc);
}

int skred_player_scene_now(void *ptr, int scene) {
    skred_player_handle_t *h = (skred_player_handle_t *)ptr;
    if (!h || !h->loaded) return -1;
    for (int v = 0; v < synth_config.voice_max; v++) {
        skred_dsp_exec_op(h->dsp, v, SYNTH_OP_RELEASE, 0.0f);
    }
    seq_scene_now(scene);
    return 0;
}

int skred_player_scene_cue(void *ptr, int scene) {
    skred_player_handle_t *h = (skred_player_handle_t *)ptr;
    if (!h || !h->loaded) return -1;
    seq_scene_cue(scene);
    return 0;
}

int skred_player_pending_scene(void *ptr) {
    (void)ptr;
    return seq_scene_pending_get();
}

int skred_player_active_scene(void *ptr) {
    (void)ptr;
    return seq_scene_active_get();
}

const char *skred_player_scene_title(void *ptr, int scene) {
    (void)ptr;
    return seq_scene_text_get(scene);
}

void skred_player_set_tempo(void *ptr, float bpm) {
    (void)ptr;
    if (bpm > 0.0f) tempo_set((double)bpm);
}

float skred_player_get_tempo(void *ptr) {
    (void)ptr;
    return tempo_bpm_get();
}

void skred_player_set_volume(void *ptr, float db) {
    (void)ptr;
    volume_set(db);
}

int skred_player_exec_op(void *ptr, int voice, int op_id, float val) {
    skred_player_handle_t *h = (skred_player_handle_t *)ptr;
    if (!h || !h->dsp) return -1;
    return skred_dsp_exec_op(h->dsp, voice, (synth_op_id_t)op_id, val);
}
