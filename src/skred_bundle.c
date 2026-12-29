/*
 * @module       skred_bundle
 * @title        SKB1 Cartridge Reader, Remapper, and Standalone Player
 * @state        skred_bundle_player_t, SK_ENG_SV / SK_ENG_SW
 * @thread       Load time (allocates waves) + audio thread (skred_bundle_exec_step, allocation-free)
 * @invariants   Executes precompiled skb_op_t steps directly against sk3_dsp and sk3_clock
 *               without text parsing or OS dependencies.
 */
#include "skred_bundle.h"
#include "synth.h"
#include "synth-ops.h"
#include "synth-state.h"
#include "automation-runtime.h"
#include "miniz_tinfl.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    uint16_t op_count;
    skb_op_t ops[SKB_MAX_OPS_PER_STEP];
} skb_compiled_step_t;

typedef struct {
    uint16_t length;
    skb_compiled_step_t *steps;
} skb_compiled_pattern_t;

struct skred_bundle_player {
    skred_dsp_t *dsp;
    skb_compiled_pattern_t patterns[PATTERNS_MAX];
    uint8_t voice_configured[256];
};

static int wr_bytes(skred_bundle_writer_t *w, const void *src, size_t n) {
    if (!w || w->overflow || w->pos + n > w->cap) {
        if (w) w->overflow = 1;
        return -1;
    }
    memcpy(w->buf + w->pos, src, n);
    w->pos += n;
    return 0;
}

static int wr_u8(skred_bundle_writer_t *w, uint8_t v) {
    return wr_bytes(w, &v, 1);
}

static int wr_u16(skred_bundle_writer_t *w, uint16_t v) {
    uint8_t b[2] = { (uint8_t)(v & 0xFF), (uint8_t)((v >> 8) & 0xFF) };
    return wr_bytes(w, b, 2);
}

static int wr_i16(skred_bundle_writer_t *w, int16_t v) {
    return wr_u16(w, (uint16_t)v);
}

static int wr_u32(skred_bundle_writer_t *w, uint32_t v) {
    uint8_t b[4] = {
        (uint8_t)(v & 0xFF),
        (uint8_t)((v >> 8) & 0xFF),
        (uint8_t)((v >> 16) & 0xFF),
        (uint8_t)((v >> 24) & 0xFF)
    };
    return wr_bytes(w, b, 4);
}

static int wr_f32(skred_bundle_writer_t *w, float v) {
    uint32_t u = 0;
    memcpy(&u, &v, 4);
    uint8_t b[4] = {
        (uint8_t)(u & 0xFF),
        (uint8_t)((u >> 8) & 0xFF),
        (uint8_t)((u >> 16) & 0xFF),
        (uint8_t)((u >> 24) & 0xFF)
    };
    return wr_bytes(w, b, 4);
}

static int wr_title(skred_bundle_writer_t *w, const char *title) {
    char tmp[SKB_TITLE_MAX];
    memset(tmp, 0, sizeof(tmp));
    if (title) {
        size_t n = strlen(title);
        if (n >= sizeof(tmp)) n = sizeof(tmp) - 1;
        memcpy(tmp, title, n);
    }
    return wr_bytes(w, tmp, sizeof(tmp));
}

void skred_bundle_writer_init(skred_bundle_writer_t *w, uint8_t *buf, size_t cap) {
    if (!w) return;
    w->buf = buf;
    w->cap = cap;
    w->pos = 0;
    w->overflow = 0;
    uint8_t hdr[8] = {
        SKB_MAGIC_0, SKB_MAGIC_1, SKB_MAGIC_2, SKB_MAGIC_3,
        SKB_VERSION, 0, 0, 0
    };
    wr_bytes(w, hdr, sizeof(hdr));
}

int skred_bundle_write_init_op(skred_bundle_writer_t *w, uint16_t voice,
                                 synth_op_id_t op_id, float value) {
    if (wr_u8(w, SKB_REC_INIT_OP) != 0) return -1;
    if (wr_u16(w, voice) != 0) return -1;
    if (wr_u8(w, (uint8_t)op_id) != 0) return -1;
    return wr_f32(w, value);
}

int skred_bundle_write_pattern(skred_bundle_writer_t *w, uint16_t pattern_id,
                                 uint16_t modulo, uint16_t length,
                                 uint8_t control_events, const char *title,
                                 const skb_step_desc_t *steps) {
    if (wr_u8(w, SKB_REC_PATTERN) != 0) return -1;
    if (wr_u16(w, pattern_id) != 0) return -1;
    if (wr_u16(w, modulo) != 0) return -1;
    if (wr_u16(w, length) != 0) return -1;
    if (wr_u8(w, control_events) != 0) return -1;
    if (wr_title(w, title) != 0) return -1;
    for (uint16_t s = 0; s < length; s++) {
        uint16_t cnt = steps ? steps[s].op_count : 0;
        if (cnt > SKB_MAX_OPS_PER_STEP) cnt = SKB_MAX_OPS_PER_STEP;
        if (wr_u16(w, cnt) != 0) return -1;
        for (uint16_t k = 0; k < cnt; k++) {
            if (wr_u16(w, steps[s].ops[k].voice) != 0) return -1;
            if (wr_u8(w, steps[s].ops[k].op_id) != 0) return -1;
            if (wr_f32(w, steps[s].ops[k].value) != 0) return -1;
        }
    }
    return 0;
}

int skred_bundle_write_scene(skred_bundle_writer_t *w, uint16_t scene_id,
                               const int16_t patterns[SCENE_LANES],
                               uint16_t loop_count, int16_t next_scene,
                               const char *title) {
    if (wr_u8(w, SKB_REC_SCENE) != 0) return -1;
    if (wr_u16(w, scene_id) != 0) return -1;
    for (int l = 0; l < SCENE_LANES; l++) {
        if (wr_i16(w, patterns ? patterns[l] : -1) != 0) return -1;
    }
    if (wr_u16(w, loop_count) != 0) return -1;
    if (wr_i16(w, next_scene) != 0) return -1;
    return wr_title(w, title);
}

int skred_bundle_write_transport(skred_bundle_writer_t *w, float bpm,
                                   float volume_db, int16_t initial_scene) {
    if (wr_u8(w, SKB_REC_TRANSPORT) != 0) return -1;
    if (wr_f32(w, bpm) != 0) return -1;
    if (wr_f32(w, volume_db) != 0) return -1;
    return wr_i16(w, initial_scene);
}

int skred_bundle_write_wave(skred_bundle_writer_t *w, uint16_t wave_slot,
                              uint8_t one_shot, uint32_t sample_rate,
                              uint32_t frame_count, const float *pcm) {
    if (!pcm && frame_count > 0) return -1;
    if (wr_u8(w, SKB_REC_WAVE) != 0) return -1;
    if (wr_u16(w, wave_slot) != 0) return -1;
    if (wr_u8(w, one_shot) != 0) return -1;
    if (wr_u32(w, sample_rate) != 0) return -1;
    if (wr_u32(w, frame_count) != 0) return -1;
    for (uint32_t i = 0; i < frame_count; i++) {
        if (wr_f32(w, pcm[i]) != 0) return -1;
    }
    return 0;
}

int skred_bundle_write_wave_i16(skred_bundle_writer_t *w, uint16_t wave_slot,
                                  uint8_t one_shot, uint32_t sample_rate,
                                  uint32_t frame_count, const float *pcm) {
    if (!pcm && frame_count > 0) return -1;
    float peak = 0.0f;
    for (uint32_t i = 0; i < frame_count; i++) {
        float a = pcm[i] < 0.0f ? -pcm[i] : pcm[i];
        if (a > peak) peak = a;
    }
    if (peak <= 1e-12f) peak = 1.0f;
    if (wr_u8(w, SKB_REC_WAVE_I16) != 0) return -1;
    if (wr_u16(w, wave_slot) != 0) return -1;
    if (wr_u8(w, one_shot) != 0) return -1;
    if (wr_u32(w, sample_rate) != 0) return -1;
    if (wr_f32(w, peak) != 0) return -1;
    if (wr_u32(w, frame_count) != 0) return -1;
    float inv = 32767.0f / peak;
    for (uint32_t i = 0; i < frame_count; i++) {
        float scaled = pcm[i] * inv;
        if (scaled > 32767.0f) scaled = 32767.0f;
        if (scaled < -32767.0f) scaled = -32767.0f;
        int16_t q = (int16_t)(scaled >= 0.0f ? (scaled + 0.5f) : (scaled - 0.5f));
        if (wr_i16(w, q) != 0) return -1;
    }
    return 0;
}

int skred_bundle_write_voice_patch(skred_bundle_writer_t *w,
                                     const skb_voice_patch_t *p) {
    if (!p) return -1;
    if (wr_u8(w, SKB_REC_VOICE_PATCH) != 0) return -1;
    if (wr_u16(w, p->voice) != 0 || wr_u16(w, p->wave_slot) != 0 ||
        wr_u8(w, p->one_shot) != 0 || wr_u8(w, p->filter_mode) != 0 ||
        wr_u8(w, p->fm_mode) != 0 || wr_i16(w, p->link_voice) != 0 ||
        wr_i16(w, p->fm_mod_osc) != 0 || wr_i16(w, p->am_mod_osc) != 0 ||
        wr_i16(w, p->cz_mod_osc) != 0) return -1;
    if (wr_f32(w, p->attack) != 0 || wr_f32(w, p->decay) != 0 ||
        wr_f32(w, p->sustain) != 0 || wr_f32(w, p->release) != 0) return -1;
    if (wr_f32(w, p->filter_freq) != 0 || wr_f32(w, p->filter_res) != 0 ||
        wr_f32(w, p->filter_drive) != 0) return -1;
    if (wr_f32(w, p->fm_depth) != 0 || wr_f32(w, p->am_depth) != 0 ||
        wr_f32(w, p->cz_depth) != 0 || wr_f32(w, p->fm_feedback) != 0) return -1;
    if (wr_f32(w, p->pan) != 0 || wr_f32(w, p->delay_send) != 0 ||
        wr_f32(w, p->chorus_send) != 0 || wr_f32(w, p->reverb_send) != 0 ||
        wr_f32(w, p->amp_linear) != 0 || wr_f32(w, p->freq_hz) != 0) return -1;
    if (wr_u8(w, p->record_track) != 0 || wr_u8(w, p->muted) != 0 ||
        wr_u8(w, p->cz_mode) != 0 || wr_u32(w, (uint32_t)p->quantize) != 0) return -1;
    if (wr_f32(w, p->pulse_width) != 0 || wr_f32(w, p->cz_distortion) != 0 ||
        wr_f32(w, p->fm_adder) != 0 || wr_f32(w, p->am_adder) != 0) return -1;
    if (wr_u8(w, p->glissando_mode) != 0 || wr_f32(w, p->glissando_time) != 0 ||
        wr_f32(w, p->filter_env_depth) != 0 || wr_f32(w, p->freq_env_depth) != 0 ||
        wr_f32(w, p->cz_env_depth) != 0 || wr_f32(w, p->pwm_env_depth) != 0) return -1;
    for (int i = 0; i < 4; i++) {
        if (wr_u8(w, p->env_lane_valid[i]) != 0 || wr_f32(w, p->env_lane_a[i]) != 0 ||
            wr_f32(w, p->env_lane_d[i]) != 0 || wr_f32(w, p->env_lane_s[i]) != 0 ||
            wr_f32(w, p->env_lane_r[i]) != 0) return -1;
    }
    for (int i = 0; i < 8; i++) {
        if (wr_i16(w, p->link_midi[i]) != 0 || wr_i16(w, p->link_velo[i]) != 0 ||
            wr_i16(w, p->link_sync[i]) != 0) return -1;
    }
    return wr_i16(w, p->ring_osc);
}

int skred_bundle_write_fx(skred_bundle_writer_t *w, const skb_fx_t *fx) {
    if (!fx) return -1;
    if (wr_u8(w, SKB_REC_FX) != 0) return -1;
    if (wr_u8(w, fx->chorus_on) != 0 || wr_u8(w, fx->reverb_on) != 0 ||
        wr_u8(w, fx->limiter_on) != 0) return -1;
    if (wr_f32(w, fx->chorus_rate) != 0 || wr_f32(w, fx->chorus_depth) != 0 ||
        wr_f32(w, fx->chorus_level) != 0 || wr_f32(w, fx->chorus_feedback) != 0) return -1;
    if (wr_u8(w, fx->reverb_type) != 0 || wr_f32(w, fx->reverb_level) != 0 ||
        wr_f32(w, fx->reverb_damp) != 0 || wr_f32(w, fx->reverb_room) != 0) return -1;
    if (wr_f32(w, fx->limiter_ceiling_db) != 0) return -1;
    uint8_t n = fx->delays ? fx->delay_count : 0;
    if (wr_u8(w, n) != 0) return -1;
    for (uint8_t i = 0; i < n; i++) {
        const skb_delay_bus_t *d = &fx->delays[i];
        if (wr_u8(w, d->bus) != 0 || wr_u8(w, d->coarse) != 0 || wr_u8(w, d->fine) != 0 ||
            wr_u8(w, d->feedback) != 0 || wr_u8(w, d->mod_freq) != 0 ||
            wr_u8(w, d->mod_depth) != 0 || wr_u8(w, d->level) != 0 ||
            wr_u8(w, d->damping) != 0 || wr_u8(w, d->hp) != 0 ||
            wr_u8(w, d->pingpong) != 0 || wr_u8(w, d->freeze) != 0 ||
            wr_f32(w, d->sync_bpm) != 0 || wr_f32(w, d->sync_div) != 0) return -1;
    }
    return 0;
}

int skred_bundle_write_voice_name(skred_bundle_writer_t *w, uint16_t voice, const char *name) {
    if (!name || !name[0]) return 0;
    if (wr_u8(w, SKB_REC_VOICE_NAME) != 0) return -1;
    if (wr_u16(w, voice) != 0) return -1;
    return wr_title(w, name);
}

int skred_bundle_write_voice_grain(skred_bundle_writer_t *w, const skb_voice_grain_t *g) {
    if (!g) return -1;
    if (wr_u8(w, SKB_REC_VOICE_GRAIN) != 0) return -1;
    if (wr_u16(w, g->voice) != 0 || wr_u8(w, g->enable) != 0) return -1;
    if (wr_f32(w, g->size_ms) != 0 || wr_f32(w, g->pitch) != 0 ||
        wr_f32(w, g->tempo) != 0 || wr_f32(w, g->jitter_ms) != 0) return -1;
    return 0;
}

int skred_bundle_voice_configured(const skred_bundle_player_t *player, int voice) {
    if (!player || voice < 0 || voice >= 256) return 0;
    return player->voice_configured[voice] ? 1 : 0;
}

const char *skred_bundle_voice_title_ex(const skred_bundle_player_t *player, int voice) {
    skred_engine_t *eng = (player && player->dsp) ? skred_dsp_engine(player->dsp) : &skred_global_engine;
    if (voice < 0 || voice >= SK_ENG_CFG_C(eng).voice_max) return "";
    return SK_ENG_SV_C(eng).text[voice];
}

const char *skred_bundle_voice_title(int voice) {
    return skred_bundle_voice_title_ex(NULL, voice);
}

size_t skred_bundle_writer_size(const skred_bundle_writer_t *w) {
    if (!w || w->overflow) return 0;
    return w->pos;
}

typedef struct {
    const uint8_t *data;
    size_t len;
    size_t pos;
} skb_reader_t;

static int rd_bytes(skb_reader_t *r, void *dst, size_t n) {
    if (!r || r->pos + n > r->len) return -1;
    memcpy(dst, r->data + r->pos, n);
    r->pos += n;
    return 0;
}

static int rd_u8(skb_reader_t *r, uint8_t *out) {
    return rd_bytes(r, out, 1);
}

static int rd_u16(skb_reader_t *r, uint16_t *out) {
    uint8_t b[2];
    if (rd_bytes(r, b, 2) != 0) return -1;
    *out = (uint16_t)b[0] | ((uint16_t)b[1] << 8);
    return 0;
}

static int rd_i16(skb_reader_t *r, int16_t *out) {
    uint16_t u = 0;
    if (rd_u16(r, &u) != 0) return -1;
    *out = (int16_t)u;
    return 0;
}

static int rd_u32(skb_reader_t *r, uint32_t *out) {
    uint8_t b[4];
    if (rd_bytes(r, b, 4) != 0) return -1;
    *out = (uint32_t)b[0] | ((uint32_t)b[1] << 8) |
           ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24);
    return 0;
}

static int rd_f32(skb_reader_t *r, float *out) {
    uint8_t b[4];
    if (rd_bytes(r, b, 4) != 0) return -1;
    uint32_t u = (uint32_t)b[0] | ((uint32_t)b[1] << 8) |
                 ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24);
    memcpy(out, &u, 4);
    return 0;
}

skred_bundle_player_t *skred_bundle_player_create(skred_dsp_t *dsp) {
    skred_bundle_player_t *p = (skred_bundle_player_t *)calloc(1, sizeof(skred_bundle_player_t));
    if (!p) return NULL;
    p->dsp = dsp;
    return p;
}

void skred_bundle_player_destroy(skred_bundle_player_t *player) {
    if (!player) return;
    for (int i = 0; i < PATTERNS_MAX; i++) {
        free(player->patterns[i].steps);
        player->patterns[i].steps = NULL;
        player->patterns[i].length = 0;
    }
    free(player);
}

void skred_bundle_exec_step(void *user, int pattern, int step,
                            const event_program_t *program) {
    (void)program;
    skred_bundle_player_t *player = (skred_bundle_player_t *)user;
    if (!player) return;
    if (pattern < 0 || pattern >= PATTERNS_MAX) return;
    const skb_compiled_pattern_t *pat = &player->patterns[pattern];
    if (!pat->steps || step < 0 || step >= (int)pat->length) return;
    const skb_compiled_step_t *st = &pat->steps[step];
    skred_engine_t *eng = player->dsp ? skred_dsp_engine(player->dsp) : &skred_global_engine;
    for (uint16_t k = 0; k < st->op_count; k++) {
        if (st->ops[k].op_id == SKB_OP_GLISSANDO) {
            int v = (int)st->ops[k].voice;
            if (v >= 0 && v < SK_ENG_CFG_C(eng).voice_max) {
                if (st->ops[k].value <= 0.0f) {
                    SK_ENG_SV(eng).glissando_enable[v] = 0;
                    SK_ENG_SV(eng).glissando_time[v] = 0.0f;
                } else {
                    SK_ENG_SV(eng).glissando_enable[v] = 1;
                    SK_ENG_SV(eng).glissando_time[v] = st->ops[k].value;
                }
            }
        } else if (player->dsp) {
            skred_dsp_exec_op(player->dsp, (int)st->ops[k].voice,
                              (synth_op_id_t)st->ops[k].op_id, st->ops[k].value);
        } else {
            synth_op_execute((int)st->ops[k].voice,
                             (synth_op_id_t)st->ops[k].op_id, st->ops[k].value);
        }
    }
}

static int map_voice(const skb_remap_t *r, int v) {
    return (r && r->voice) ? r->voice(r->user, v) : v;
}

static int map_wave(const skb_remap_t *r, int w) {
    return (r && r->wave) ? r->wave(r->user, w) : w;
}

static int map_pattern(const skb_remap_t *r, int p) {
    return (r && r->pattern) ? r->pattern(r->user, p) : p;
}

static int map_scene(const skb_remap_t *r, int s, int allocate) {
    return (r && r->scene) ? r->scene(r->user, s, allocate) : s;
}

int skred_bundle_inspect_counts(const uint8_t *data, size_t len,
                                int *out_voices, int *out_patterns) {
    if (!data || len < 8) return -1;
    uint8_t *decompressed = NULL;
    if (data[0] == 'S' && data[1] == 'K' && data[2] == 'B' && data[3] == 'Z') {
        size_t out_len = 0;
        decompressed = (uint8_t *)tinfl_decompress_mem_to_heap(
            data + 8, len - 8, &out_len, TINFL_FLAG_PARSE_ZLIB_HEADER);
        if (!decompressed || out_len < 8) {
            free(decompressed);
            return -1;
        }
        data = decompressed;
        len = out_len;
    }
    if (data[0] != SKB_MAGIC_0 || data[1] != SKB_MAGIC_1 ||
        data[2] != SKB_MAGIC_2 || data[3] != SKB_MAGIC_3 ||
        data[4] != SKB_VERSION) {
        free(decompressed);
        return -1;
    }

    int max_v = -1;
    int max_p = -1;
    skb_reader_t r = { .data = data, .len = len, .pos = 8 };
    while (r.pos < r.len) {
        uint8_t rec_type = 0;
        if (rd_u8(&r, &rec_type) != 0) { free(decompressed); return -1; }

        if (rec_type == SKB_REC_INIT_OP) {
            uint16_t voice = 0; uint8_t op_id = 0; float val = 0.0f;
            if (rd_u16(&r, &voice) != 0 || rd_u8(&r, &op_id) != 0 || rd_f32(&r, &val) != 0) {
                free(decompressed); return -1;
            }
            if ((int)voice > max_v) max_v = (int)voice;
        } else if (rec_type == SKB_REC_PATTERN) {
            uint16_t pid = 0, mod = 1, plen = 0; uint8_t ce = 0; char title[SKB_TITLE_MAX];
            if (rd_u16(&r, &pid) != 0 || rd_u16(&r, &mod) != 0 ||
                rd_u16(&r, &plen) != 0 || rd_u8(&r, &ce) != 0 ||
                rd_bytes(&r, title, sizeof(title)) != 0) {
                free(decompressed); return -1;
            }
            if ((int)pid > max_p) max_p = (int)pid;
            for (uint16_t s = 0; s < plen; s++) {
                uint16_t cnt = 0;
                if (rd_u16(&r, &cnt) != 0) { free(decompressed); return -1; }
                for (uint16_t k = 0; k < cnt; k++) {
                    uint16_t v = 0; uint8_t op = 0; float val = 0.0f;
                    if (rd_u16(&r, &v) != 0 || rd_u8(&r, &op) != 0 || rd_f32(&r, &val) != 0) {
                        free(decompressed); return -1;
                    }
                    if ((int)v > max_v) max_v = (int)v;
                }
            }
        } else if (rec_type == SKB_REC_SCENE) {
            uint16_t sid = 0, loops = 0; int16_t next_s = -1;
            int16_t pats16[SCENE_LANES]; char title[SKB_TITLE_MAX];
            if (rd_u16(&r, &sid) != 0) { free(decompressed); return -1; }
            for (int l = 0; l < SCENE_LANES; l++) {
                if (rd_i16(&r, &pats16[l]) != 0) { free(decompressed); return -1; }
                if ((int)pats16[l] > max_p) max_p = (int)pats16[l];
            }
            if (rd_u16(&r, &loops) != 0 || rd_i16(&r, &next_s) != 0 ||
                rd_bytes(&r, title, sizeof(title)) != 0) {
                free(decompressed); return -1;
            }
        } else if (rec_type == SKB_REC_TRANSPORT) {
            float bpm = 0.0f, vol_db = 0.0f; int16_t init_scene = -1;
            if (rd_f32(&r, &bpm) != 0 || rd_f32(&r, &vol_db) != 0 || rd_i16(&r, &init_scene) != 0) {
                free(decompressed); return -1;
            }
        } else if (rec_type == SKB_REC_WAVE) {
            uint16_t wslot = 0; uint8_t one_shot = 0; uint32_t sr = 0, nframes = 0;
            if (rd_u16(&r, &wslot) != 0 || rd_u8(&r, &one_shot) != 0 ||
                rd_u32(&r, &sr) != 0 || rd_u32(&r, &nframes) != 0) {
                free(decompressed); return -1;
            }
            size_t skip = (size_t)nframes * 4;
            if (nframes > (48000U * 60U) || r.pos + skip > r.len) {
                free(decompressed); return -1;
            }
            r.pos += skip;
        } else if (rec_type == SKB_REC_WAVE_I16) {
            uint16_t wslot = 0; uint8_t one_shot = 0; uint32_t sr = 0, nframes = 0; float peak = 1.0f;
            if (rd_u16(&r, &wslot) != 0 || rd_u8(&r, &one_shot) != 0 ||
                rd_u32(&r, &sr) != 0 || rd_f32(&r, &peak) != 0 ||
                rd_u32(&r, &nframes) != 0) {
                free(decompressed); return -1;
            }
            size_t skip = (size_t)nframes * 2;
            if (nframes > (48000U * 60U) || r.pos + skip > r.len) {
                free(decompressed); return -1;
            }
            r.pos += skip;
        } else if (rec_type == SKB_REC_VOICE_PATCH) {
            uint16_t voice = 0, wave_slot = 0; uint8_t u8 = 0;
            int16_t link_v = -1, fm_osc = -1, am_osc = -1, cz_osc = -1, ring_osc = -1;
            float f32 = 0.0f; uint32_t u32 = 0;
            if (rd_u16(&r, &voice) != 0 || rd_u16(&r, &wave_slot) != 0 ||
                rd_u8(&r, &u8) != 0 || rd_u8(&r, &u8) != 0 || rd_u8(&r, &u8) != 0 ||
                rd_i16(&r, &link_v) != 0 || rd_i16(&r, &fm_osc) != 0 ||
                rd_i16(&r, &am_osc) != 0 || rd_i16(&r, &cz_osc) != 0) {
                free(decompressed); return -1;
            }
            if ((int)voice > max_v) max_v = (int)voice;
            if ((int)link_v > max_v) max_v = (int)link_v;
            if ((int)fm_osc > max_v) max_v = (int)fm_osc;
            if ((int)am_osc > max_v) max_v = (int)am_osc;
            if ((int)cz_osc > max_v) max_v = (int)cz_osc;
            for (int i = 0; i < 11; i++) {
                if (rd_f32(&r, &f32) != 0) { free(decompressed); return -1; }
            }
            for (int i = 0; i < 6; i++) {
                if (rd_f32(&r, &f32) != 0) { free(decompressed); return -1; }
            }
            for (int i = 0; i < 3; i++) {
                if (rd_u8(&r, &u8) != 0) { free(decompressed); return -1; }
            }
            if (rd_u32(&r, &u32) != 0) { free(decompressed); return -1; }
            for (int i = 0; i < 4; i++) {
                if (rd_f32(&r, &f32) != 0) { free(decompressed); return -1; }
            }
            if (rd_u8(&r, &u8) != 0) { free(decompressed); return -1; }
            for (int i = 0; i < 5; i++) {
                if (rd_f32(&r, &f32) != 0) { free(decompressed); return -1; }
            }
            for (int i = 0; i < 4; i++) {
                if (rd_u8(&r, &u8) != 0) { free(decompressed); return -1; }
                for (int j = 0; j < 4; j++) {
                    if (rd_f32(&r, &f32) != 0) { free(decompressed); return -1; }
                }
            }
            for (int i = 0; i < 8; i++) {
                int16_t lm = -1, lv = -1, ls = -1;
                if (rd_i16(&r, &lm) != 0 || rd_i16(&r, &lv) != 0 || rd_i16(&r, &ls) != 0) {
                    free(decompressed); return -1;
                }
                if ((int)lm > max_v) max_v = (int)lm;
                if ((int)lv > max_v) max_v = (int)lv;
                if ((int)ls > max_v) max_v = (int)ls;
            }
            if (rd_i16(&r, &ring_osc) != 0) { free(decompressed); return -1; }
            if ((int)ring_osc > max_v) max_v = (int)ring_osc;
        } else if (rec_type == SKB_REC_FX) {
            uint8_t u8 = 0, d_cnt = 0; float f32 = 0.0f;
            if (rd_u8(&r, &u8) != 0 || rd_u8(&r, &u8) != 0 || rd_u8(&r, &u8) != 0) {
                free(decompressed); return -1;
            }
            for (int i = 0; i < 4; i++) {
                if (rd_f32(&r, &f32) != 0) { free(decompressed); return -1; }
            }
            if (rd_u8(&r, &u8) != 0) { free(decompressed); return -1; }
            for (int i = 0; i < 4; i++) {
                if (rd_f32(&r, &f32) != 0) { free(decompressed); return -1; }
            }
            if (rd_u8(&r, &d_cnt) != 0) { free(decompressed); return -1; }
            size_t skip = (size_t)d_cnt * 19;
            if (r.pos + skip > r.len) { free(decompressed); return -1; }
            r.pos += skip;
        } else if (rec_type == SKB_REC_VOICE_NAME) {
            uint16_t v16 = 0; char vname[SKB_TITLE_MAX];
            if (rd_u16(&r, &v16) != 0 || rd_bytes(&r, vname, sizeof(vname)) != 0) {
                free(decompressed); return -1;
            }
            if ((int)v16 > max_v) max_v = (int)v16;
        } else if (rec_type == SKB_REC_VOICE_GRAIN) {
            uint16_t v16 = 0; uint8_t en = 0; float f32 = 0.0f;
            if (rd_u16(&r, &v16) != 0 || rd_u8(&r, &en) != 0 ||
                rd_f32(&r, &f32) != 0 || rd_f32(&r, &f32) != 0 ||
                rd_f32(&r, &f32) != 0 || rd_f32(&r, &f32) != 0) {
                free(decompressed); return -1;
            }
            if ((int)v16 > max_v) max_v = (int)v16;
        } else {
            free(decompressed);
            return -1;
        }
    }

    if (out_voices) *out_voices = (max_v >= 0) ? (max_v + 1) : 1;
    if (out_patterns) *out_patterns = (max_p >= 0) ? (max_p + 1) : 1;
    free(decompressed);
    return 0;
}

int skred_bundle_load(skred_bundle_player_t *player, const uint8_t *data, size_t len) {
    return skred_bundle_load_ex(player, data, len, NULL);
}

static void bundle_install_wave(skred_engine_t *eng, int mw, uint8_t one_shot,
                                uint32_t sr, uint32_t nframes, float *pcm) {
    wave_free_one_ctx(eng, mw);
    if (nframes > 0) {
        SK_ENG_SW(eng).data[mw] = pcm;
        SK_ENG_SW(eng).size[mw] = (int)nframes;
        SK_ENG_SW(eng).rate[mw] = (sr > 0) ? (double)sr : 48000.0;
        SK_ENG_SW(eng).is_heap[mw] = 1;
        if (SK_ENG_SW(eng).one_shot) SK_ENG_SW(eng).one_shot[mw] = one_shot ? 1 : 0;
        if (SK_ENG_SW(eng).channels) SK_ENG_SW(eng).channels[mw] = 1;
        SK_ENG_SW(eng).loop_start[mw] = 0;
        SK_ENG_SW(eng).loop_end[mw] = (int)nframes;
        SK_ENG_SW(eng).loop_enabled[mw] = 0;
        if (!one_shot) wave_generate_mipmaps_ctx(eng, mw);
    }
}

int skred_bundle_load_ex(skred_bundle_player_t *player, const uint8_t *data, size_t len,
                         const skb_remap_t *remap) {
    if (!player || !data || len < 8) return -1;
    skred_engine_t *eng = player->dsp ? skred_dsp_engine(player->dsp) : &skred_global_engine;
    uint8_t *decompressed = NULL;
    if (data[0] == 'S' && data[1] == 'K' && data[2] == 'B' && data[3] == 'Z') {
        size_t out_len = 0;
        decompressed = (uint8_t *)tinfl_decompress_mem_to_heap(
            data + 8, len - 8, &out_len, TINFL_FLAG_PARSE_ZLIB_HEADER);
        if (!decompressed || out_len < 8) {
            free(decompressed);
            return -1;
        }
        data = decompressed;
        len = out_len;
    }
    if (data[0] != SKB_MAGIC_0 || data[1] != SKB_MAGIC_1 ||
        data[2] != SKB_MAGIC_2 || data[3] != SKB_MAGIC_3 ||
        data[4] != SKB_VERSION) {
        free(decompressed);
        return -1;
    }

    memset(player->voice_configured, 0, sizeof(player->voice_configured));
    skb_reader_t r = { .data = data, .len = len, .pos = 8 };
    while (r.pos < r.len) {
        uint8_t rec_type = 0;
        if (rd_u8(&r, &rec_type) != 0) { free(decompressed); return -1; }

        if (rec_type == SKB_REC_INIT_OP) {
            uint16_t voice = 0;
            uint8_t op_id = 0;
            float val = 0.0f;
            if (rd_u16(&r, &voice) != 0 || rd_u8(&r, &op_id) != 0 || rd_f32(&r, &val) != 0) {
                free(decompressed);
                return -1;
            }
            int mv = map_voice(remap, (int)voice);
            if (mv >= 0) skred_dsp_exec_op(player->dsp, mv, (synth_op_id_t)op_id, val);
        } else if (rec_type == SKB_REC_PATTERN) {
            uint16_t pid = 0, mod = 1, plen = 0;
            uint8_t ce = 0;
            char title[SKB_TITLE_MAX];
            if (rd_u16(&r, &pid) != 0 || rd_u16(&r, &mod) != 0 ||
                rd_u16(&r, &plen) != 0 || rd_u8(&r, &ce) != 0 ||
                rd_bytes(&r, title, sizeof(title)) != 0) {
                free(decompressed);
                return -1;
            }
            title[SKB_TITLE_MAX - 1] = '\0';
            int mpid = map_pattern(remap, (int)pid);
            if (mpid < 0 || mpid >= PATTERNS_MAX || plen > STEP_MAX) {
                free(decompressed);
                return -1;
            }

            skb_compiled_step_t *steps = NULL;
            if (plen > 0) {
                steps = (skb_compiled_step_t *)calloc(plen, sizeof(skb_compiled_step_t));
                if (!steps) { free(decompressed); return -1; }
            }
            for (uint16_t s = 0; s < plen; s++) {
                uint16_t cnt = 0;
                if (rd_u16(&r, &cnt) != 0) { free(steps); free(decompressed); return -1; }
                uint16_t store = cnt > SKB_MAX_OPS_PER_STEP ? SKB_MAX_OPS_PER_STEP : cnt;
                steps[s].op_count = store;
                for (uint16_t k = 0; k < cnt; k++) {
                    uint16_t v = 0; uint8_t op = 0; float val = 0.0f;
                    if (rd_u16(&r, &v) != 0 || rd_u8(&r, &op) != 0 || rd_f32(&r, &val) != 0) {
                        free(steps);
                        free(decompressed);
                        return -1;
                    }
                    if (k < store) {
                        int mv = map_voice(remap, (int)v);
                        steps[s].ops[k].voice = (mv >= 0) ? (uint16_t)mv : v;
                        steps[s].ops[k].op_id = op;
                        steps[s].ops[k].value = val;
                    }
                }
                seq_step_set(mpid, (int)s, store > 0 ? "op" : "", NULL);
            }
            free(player->patterns[mpid].steps);
            player->patterns[mpid].steps = steps;
            player->patterns[mpid].length = plen;
            seq_modulo_set(mpid, mod > 0 ? (int)mod : 1);
            seq_pattern_length_set(mpid, (int)plen);
            seq_control_events_set(mpid, ce ? 1 : 0);
            if (title[0]) {
                sk_seq_state_t *sq = seq_active_get();
                strncpy(sq->text[mpid], title, sizeof(sq->text[mpid]) - 1);
                sq->text[mpid][sizeof(sq->text[mpid]) - 1] = '\0';
            }
        } else if (rec_type == SKB_REC_SCENE) {
            uint16_t sid = 0, loops = 0;
            int16_t next_s = -1;
            int16_t pats16[SCENE_LANES];
            int pats[SCENE_LANES];
            char title[SKB_TITLE_MAX];
            if (rd_u16(&r, &sid) != 0) { free(decompressed); return -1; }
            for (int l = 0; l < SCENE_LANES; l++) {
                if (rd_i16(&r, &pats16[l]) != 0) { free(decompressed); return -1; }
                pats[l] = (pats16[l] >= 0) ? map_pattern(remap, (int)pats16[l]) : -1;
            }
            if (rd_u16(&r, &loops) != 0 || rd_i16(&r, &next_s) != 0 ||
                rd_bytes(&r, title, sizeof(title)) != 0) {
                free(decompressed);
                return -1;
            }
            title[SKB_TITLE_MAX - 1] = '\0';
            int msid = map_scene(remap, (int)sid, 1);
            if (msid < 0 || msid >= SCENE_MAX) { free(decompressed); return -1; }
            int mnext = (next_s >= 0) ? map_scene(remap, (int)next_s, 1) : -1;
            seq_scene_define(msid, pats, SCENE_LANES);
            seq_scene_chain(msid, (int)loops, mnext);
            if (title[0]) seq_scene_text_set(msid, title);
        } else if (rec_type == SKB_REC_TRANSPORT) {
            float bpm = 120.0f, vol_db = -3.0f;
            int16_t init_scene = -1;
            if (rd_f32(&r, &bpm) != 0 || rd_f32(&r, &vol_db) != 0 || rd_i16(&r, &init_scene) != 0) {
                free(decompressed);
                return -1;
            }
            if (!(remap && remap->skip_global_transport)) {
                if (bpm > 0.0f) tempo_set((double)bpm);
                volume_set_ctx(eng, vol_db);
            }
            if (init_scene >= 0) {
                if (remap && remap->scene_now) {
                    remap->scene_now(remap->user, (int)init_scene);
                } else {
                    seq_scene_now((int)init_scene);
                }
            }
        } else if (rec_type == SKB_REC_WAVE) {
            uint16_t wslot = 0;
            uint8_t one_shot = 0;
            uint32_t sr = 48000, nframes = 0;
            if (rd_u16(&r, &wslot) != 0 || rd_u8(&r, &one_shot) != 0 ||
                rd_u32(&r, &sr) != 0 || rd_u32(&r, &nframes) != 0) {
                free(decompressed);
                return -1;
            }
            int mw = map_wave(remap, (int)wslot);
            if (mw < 0 || mw >= SK_ENG_CFG_C(eng).wave_table_max || nframes > (48000U * 60U)) {
                free(decompressed);
                return -1;
            }
            float *pcm = nframes > 0 ? (float *)calloc(nframes, sizeof(float)) : NULL;
            if (nframes > 0 && !pcm) { free(decompressed); return -1; }
            for (uint32_t i = 0; i < nframes; i++) {
                if (rd_f32(&r, &pcm[i]) != 0) { free(pcm); free(decompressed); return -1; }
            }
            bundle_install_wave(eng, mw, one_shot, sr, nframes, pcm);
        } else if (rec_type == SKB_REC_WAVE_I16) {
            uint16_t wslot = 0;
            uint8_t one_shot = 0;
            uint32_t sr = 48000, nframes = 0;
            float peak = 1.0f;
            if (rd_u16(&r, &wslot) != 0 || rd_u8(&r, &one_shot) != 0 ||
                rd_u32(&r, &sr) != 0 || rd_f32(&r, &peak) != 0 ||
                rd_u32(&r, &nframes) != 0) {
                free(decompressed);
                return -1;
            }
            int mw = map_wave(remap, (int)wslot);
            if (mw < 0 || mw >= SK_ENG_CFG_C(eng).wave_table_max || nframes > (48000U * 60U)) {
                free(decompressed);
                return -1;
            }
            float *pcm = nframes > 0 ? (float *)calloc(nframes, sizeof(float)) : NULL;
            if (nframes > 0 && !pcm) { free(decompressed); return -1; }
            float scale = peak / 32767.0f;
            for (uint32_t i = 0; i < nframes; i++) {
                int16_t q = 0;
                if (rd_i16(&r, &q) != 0) { free(pcm); free(decompressed); return -1; }
                pcm[i] = (float)q * scale;
            }
            bundle_install_wave(eng, mw, one_shot, sr, nframes, pcm);
        } else if (rec_type == SKB_REC_VOICE_PATCH) {
            skb_voice_patch_t p;
            memset(&p, 0, sizeof(p));
            if (rd_u16(&r, &p.voice) != 0 || rd_u16(&r, &p.wave_slot) != 0 ||
                rd_u8(&r, &p.one_shot) != 0 || rd_u8(&r, &p.filter_mode) != 0 ||
                rd_u8(&r, &p.fm_mode) != 0 || rd_i16(&r, &p.link_voice) != 0 ||
                rd_i16(&r, &p.fm_mod_osc) != 0 || rd_i16(&r, &p.am_mod_osc) != 0 ||
                rd_i16(&r, &p.cz_mod_osc) != 0) return -1;
            if (rd_f32(&r, &p.attack) != 0 || rd_f32(&r, &p.decay) != 0 ||
                rd_f32(&r, &p.sustain) != 0 || rd_f32(&r, &p.release) != 0) return -1;
            if (rd_f32(&r, &p.filter_freq) != 0 || rd_f32(&r, &p.filter_res) != 0 ||
                rd_f32(&r, &p.filter_drive) != 0) return -1;
            if (rd_f32(&r, &p.fm_depth) != 0 || rd_f32(&r, &p.am_depth) != 0 ||
                rd_f32(&r, &p.cz_depth) != 0 || rd_f32(&r, &p.fm_feedback) != 0) return -1;
            uint32_t q_u32 = 0;
            if (rd_f32(&r, &p.pan) != 0 || rd_f32(&r, &p.delay_send) != 0 ||
                rd_f32(&r, &p.chorus_send) != 0 || rd_f32(&r, &p.reverb_send) != 0 ||
                rd_f32(&r, &p.amp_linear) != 0 || rd_f32(&r, &p.freq_hz) != 0 ||
                rd_u8(&r, &p.record_track) != 0 || rd_u8(&r, &p.muted) != 0 ||
                rd_u8(&r, &p.cz_mode) != 0 || rd_u32(&r, &q_u32) != 0 ||
                rd_f32(&r, &p.pulse_width) != 0 || rd_f32(&r, &p.cz_distortion) != 0 ||
                rd_f32(&r, &p.fm_adder) != 0 || rd_f32(&r, &p.am_adder) != 0 ||
                rd_u8(&r, &p.glissando_mode) != 0 || rd_f32(&r, &p.glissando_time) != 0 ||
                rd_f32(&r, &p.filter_env_depth) != 0 || rd_f32(&r, &p.freq_env_depth) != 0 ||
                rd_f32(&r, &p.cz_env_depth) != 0 || rd_f32(&r, &p.pwm_env_depth) != 0) return -1;
            for (int i = 0; i < 4; i++) {
                if (rd_u8(&r, &p.env_lane_valid[i]) != 0 || rd_f32(&r, &p.env_lane_a[i]) != 0 ||
                    rd_f32(&r, &p.env_lane_d[i]) != 0 || rd_f32(&r, &p.env_lane_s[i]) != 0 ||
                    rd_f32(&r, &p.env_lane_r[i]) != 0) return -1;
            }
            for (int i = 0; i < 8; i++) {
                if (rd_i16(&r, &p.link_midi[i]) != 0 || rd_i16(&r, &p.link_velo[i]) != 0 ||
                    rd_i16(&r, &p.link_sync[i]) != 0) return -1;
            }
            if (rd_i16(&r, &p.ring_osc) != 0) return -1;
            p.quantize = (int32_t)q_u32;
            int v = map_voice(remap, (int)p.voice);
            if (v < 0 || v >= SK_ENG_CFG_C(eng).voice_max) { free(decompressed); return -1; }
            int mw = map_wave(remap, (int)p.wave_slot);
            wave_set_ctx(eng, v, mw >= 0 ? mw : (int)p.wave_slot);
            if (SK_ENG_SV(eng).one_shot) SK_ENG_SV(eng).one_shot[v] = p.one_shot ? 1 : 0;
            if (p.one_shot && SK_ENG_SV(eng).finished) SK_ENG_SV(eng).finished[v] = 1;
            if (p.freq_hz > 0.0f) freq_set_ctx(eng, v, p.freq_hz);
            if (SK_ENG_SV(eng).amp) SK_ENG_SV(eng).amp[v] = p.amp_linear;
            envelope_set_ctx(eng, v, p.attack, p.decay, p.sustain, p.release);
            if (p.pulse_width > 0.0f) pulse_width_set_ctx(eng, v, p.pulse_width);
            if (SK_ENG_SV(eng).quantize) SK_ENG_SV(eng).quantize[v] = (int)p.quantize;
            if (p.cz_mode && SK_ENG_SV(eng).cz_mode) {
                SK_ENG_SV(eng).cz_mode[v] = (int)p.cz_mode;
                if (SK_ENG_SV(eng).cz_distortion) SK_ENG_SV(eng).cz_distortion[v] = p.cz_distortion;
            }
            if (p.filter_mode > 0) {
                mmf_init(eng, v, p.filter_freq, p.filter_res);
                SK_ENG_SV(eng).filter_mode[v] = (int)p.filter_mode;
                if (p.filter_drive > 0.0f) mmf_set_drive(eng, v, p.filter_drive);
            }
            if (p.fm_mod_osc >= 0) {
                freq_mod_mode_set_ctx(eng, v, (int)p.fm_mode);
                freq_mod_set_ctx(eng, v, map_voice(remap, (int)p.fm_mod_osc), p.fm_depth, p.fm_adder);
                if (p.fm_feedback > 0.0f) freq_feedback_set_ctx(eng, v, p.fm_feedback);
            }
            if (p.am_mod_osc >= 0) amp_mod_set_ctx(eng, v, map_voice(remap, (int)p.am_mod_osc), p.am_depth, p.am_adder);
            if (p.cz_mod_osc >= 0) cmod_set_ctx(eng, v, map_voice(remap, (int)p.cz_mod_osc), p.cz_depth);
            if (p.glissando_time > 0.0f && SK_ENG_SV(eng).glissando_time) {
                SK_ENG_SV(eng).glissando_time[v] = p.glissando_time;
                if (SK_ENG_SV(eng).glissando_mode) SK_ENG_SV(eng).glissando_mode[v] = (int)p.glissando_mode;
            }
            if (p.filter_env_depth != 0.0f && SK_ENG_SV(eng).filter_env_depth) {
                SK_ENG_SV(eng).filter_env_depth[v] = p.filter_env_depth;
                if (SK_ENG_SV(eng).use_filter_envelope) SK_ENG_SV(eng).use_filter_envelope[v] = 1;
            }
            if (p.freq_env_depth != 0.0f && SK_ENG_SV(eng).freq_env_depth) {
                SK_ENG_SV(eng).freq_env_depth[v] = p.freq_env_depth;
                if (SK_ENG_SV(eng).use_freq_envelope) SK_ENG_SV(eng).use_freq_envelope[v] = 1;
            }
            if (p.cz_env_depth != 0.0f && SK_ENG_SV(eng).cz_env_depth) {
                SK_ENG_SV(eng).cz_env_depth[v] = p.cz_env_depth;
                if (SK_ENG_SV(eng).use_cz_envelope) SK_ENG_SV(eng).use_cz_envelope[v] = 1;
            }
            if (p.pwm_env_depth != 0.0f && SK_ENG_SV(eng).pwm_env_depth) {
                SK_ENG_SV(eng).pwm_env_depth[v] = p.pwm_env_depth;
                if (SK_ENG_SV(eng).use_pwm_envelope) SK_ENG_SV(eng).use_pwm_envelope[v] = 1;
            }
            static const uint8_t lane_dests[4] = {
                SYNTH_OP_FILTER_ENV, SYNTH_OP_FREQ_ENV, SYNTH_OP_CZ_ENV, SYNTH_OP_PWM_ENV
            };
            {
                sk_auto_rt_t *prev_auto = eng->auto_rt ? sk_auto_rt_bind(eng->auto_rt) : NULL;
                for (int l = 0; l < 4; l++) {
                    if (p.env_lane_valid[l]) {
                        sk3_env_adsr_set(v, l + 1, lane_dests[l],
                                         p.env_lane_a[l], p.env_lane_d[l],
                                         p.env_lane_s[l], p.env_lane_r[l], 0);
                    }
                }
                if (eng->auto_rt) sk_auto_rt_bind(prev_auto);
            }
            for (int l = 0; l < 8 && l < SYNTH_VOICE_LINKS_MAX; l++) {
                if (p.link_midi[l] >= 0) SK_ENG_SV(eng).link_midi[l][v] = map_voice(remap, p.link_midi[l]);
                if (p.link_velo[l] >= 0) SK_ENG_SV(eng).link_velo[l][v] = map_voice(remap, p.link_velo[l]);
                if (p.link_sync[l] >= 0) SK_ENG_SV(eng).link_sync[l][v] = map_voice(remap, p.link_sync[l]);
            }
            if (SK_ENG_SV(eng).link_trig) SK_ENG_SV(eng).link_trig[v] = (p.link_voice >= 0) ? map_voice(remap, (int)p.link_voice) : (int)p.link_voice;
            if (p.ring_osc >= 0) SK_ENG_SV(eng).ring_osc[v] = map_voice(remap, (int)p.ring_osc);
            if (p.muted) wave_mute_ctx(eng, v, 1);
            if (v >= 0 && v < 256 && !p.muted) player->voice_configured[v] = 1;
            pan_set_ctx(eng, v, p.pan);
            synth_record_track_set_ctx(eng, v, (int)p.record_track);
            delay_send_set(eng, v, p.delay_send);
            if (SK_ENG_SV(eng).chorus_send) SK_ENG_SV(eng).chorus_send[v] = p.chorus_send;
            if (SK_ENG_SV(eng).reverb_send) SK_ENG_SV(eng).reverb_send[v] = p.reverb_send;
        } else if (rec_type == SKB_REC_FX) {
            uint8_t c_on = 0, r_on = 0, l_on = 0, r_type = 0, d_cnt = 0;
            float cr = 0, cd = 0, cl = 0, cf = 0, rl = 0, rd = 0, rr = 0, lceil = -1.0f;
            if (rd_u8(&r, &c_on) != 0 || rd_u8(&r, &r_on) != 0 || rd_u8(&r, &l_on) != 0) { free(decompressed); return -1; }
            if (rd_f32(&r, &cr) != 0 || rd_f32(&r, &cd) != 0 ||
                rd_f32(&r, &cl) != 0 || rd_f32(&r, &cf) != 0) { free(decompressed); return -1; }
            if (rd_u8(&r, &r_type) != 0 || rd_f32(&r, &rl) != 0 ||
                rd_f32(&r, &rd) != 0 || rd_f32(&r, &rr) != 0) { free(decompressed); return -1; }
            if (rd_f32(&r, &lceil) != 0 || rd_u8(&r, &d_cnt) != 0) { free(decompressed); return -1; }
            int apply_fx = !(remap && remap->skip_global_fx);
            if (apply_fx) {
                if (c_on) chorus_bus_set_ctx(eng, cr, cd, cl, cf);
                if (r_on) reverb_bus_set_ctx(eng, (int)r_type, rl, rd, rr);
                synth_master_limiter_set_ctx(eng, l_on ? 1 : 0, lceil);
            }
            for (uint8_t i = 0; i < d_cnt; i++) {
                skb_delay_bus_t d;
                if (rd_u8(&r, &d.bus) != 0 || rd_u8(&r, &d.coarse) != 0 || rd_u8(&r, &d.fine) != 0 ||
                    rd_u8(&r, &d.feedback) != 0 || rd_u8(&r, &d.mod_freq) != 0 ||
                    rd_u8(&r, &d.mod_depth) != 0 || rd_u8(&r, &d.level) != 0 ||
                    rd_u8(&r, &d.damping) != 0 || rd_u8(&r, &d.hp) != 0 ||
                    rd_u8(&r, &d.pingpong) != 0 || rd_u8(&r, &d.freeze) != 0 ||
                    rd_f32(&r, &d.sync_bpm) != 0 || rd_f32(&r, &d.sync_div) != 0) {
                    free(decompressed);
                    return -1;
                }
                if (apply_fx) {
                    delay_params_set(eng, d.bus, d.coarse, d.fine,
                                     d.feedback, d.mod_freq, d.mod_depth, d.level);
                    delay_damping_set(eng, d.bus, d.damping, d.hp);
                    delay_pingpong_set(eng, d.bus, d.pingpong);
                    delay_freeze_set(eng, d.bus, d.freeze);
                    if (d.sync_bpm > 0.0f && d.sync_div > 0.0f) {
                        delay_time_sync_set(eng, d.bus, d.sync_bpm, d.sync_div);
                    }
                }
            }
        } else if (rec_type == SKB_REC_VOICE_NAME) {
            uint16_t v16 = 0;
            char vname[SKB_TITLE_MAX];
            if (rd_u16(&r, &v16) != 0 || rd_bytes(&r, vname, sizeof(vname)) != 0) {
                free(decompressed);
                return -1;
            }
            vname[SKB_TITLE_MAX - 1] = '\0';
            int mv = map_voice(remap, (int)v16);
            if (mv >= 0 && mv < SK_ENG_CFG_C(eng).voice_max) {
                strncpy(SK_ENG_SV(eng).text[mv], vname, sizeof(SK_ENG_SV(eng).text[mv]) - 1);
                SK_ENG_SV(eng).text[mv][sizeof(SK_ENG_SV(eng).text[mv]) - 1] = '\0';
            }
        } else if (rec_type == SKB_REC_VOICE_GRAIN) {
            skb_voice_grain_t g;
            memset(&g, 0, sizeof(g));
            if (rd_u16(&r, &g.voice) != 0 || rd_u8(&r, &g.enable) != 0 ||
                rd_f32(&r, &g.size_ms) != 0 || rd_f32(&r, &g.pitch) != 0 ||
                rd_f32(&r, &g.tempo) != 0 || rd_f32(&r, &g.jitter_ms) != 0) {
                free(decompressed);
                return -1;
            }
            int mv = map_voice(remap, (int)g.voice);
            if (mv >= 0 && mv < SK_ENG_CFG_C(eng).voice_max) {
                if (SK_ENG_SV(eng).grain_enable) SK_ENG_SV(eng).grain_enable[mv] = g.enable ? 1 : 0;
                if (SK_ENG_SV(eng).grain_size_ms) SK_ENG_SV(eng).grain_size_ms[mv] = g.size_ms;
                if (SK_ENG_SV(eng).grain_pitch) SK_ENG_SV(eng).grain_pitch[mv] = g.pitch;
                if (SK_ENG_SV(eng).grain_tempo) SK_ENG_SV(eng).grain_tempo[mv] = g.tempo;
                if (SK_ENG_SV(eng).grain_jitter_ms) SK_ENG_SV(eng).grain_jitter_ms[mv] = g.jitter_ms;
            }
        } else {
            free(decompressed);
            return -1;
        }
    }
    free(decompressed);
    return 0;
}

static const char *skb_op_name_str(uint8_t op_id) {
    if (op_id == SKB_OP_GLISSANDO) return "glissando";
    const synth_op_desc_t *d = synth_op_descriptor((synth_op_id_t)op_id);
    return (d && d->name) ? d->name : "unknown";
}

int skred_bundle_dump(const uint8_t *data, size_t len, FILE *out) {
    if (!data || len < 8) return -1;
    if (!out) out = stdout;

    uint8_t *decompressed = NULL;
    int was_compressed = 0;
    if (data[0] == 'S' && data[1] == 'K' && data[2] == 'B' && data[3] == 'Z') {
        uint32_t raw_size = (uint32_t)data[4] | ((uint32_t)data[5] << 8) |
                            ((uint32_t)data[6] << 16) | ((uint32_t)data[7] << 24);
        if (raw_size < 8 || raw_size > 128U * 1024U * 1024U) return -1;
        decompressed = (uint8_t *)malloc(raw_size);
        if (!decompressed) return -1;
        size_t out_len = tinfl_decompress_mem_to_mem(
            decompressed, raw_size, data + 8, len - 8, TINFL_FLAG_PARSE_ZLIB_HEADER);
        if (out_len != raw_size) { free(decompressed); return -1; }
        data = decompressed;
        len = out_len;
        was_compressed = 1;
    }

    if (len < 8 || data[0] != SKB_MAGIC_0 || data[1] != SKB_MAGIC_1 ||
        data[2] != SKB_MAGIC_2 || data[3] != SKB_MAGIC_3 || data[4] != SKB_VERSION) {
        free(decompressed);
        return -1;
    }

    fprintf(out, "SKB1 bundle (%s, %zu bytes raw)\n",
            was_compressed ? "SKBZ compressed" : "uncompressed", len);

    skb_reader_t r = { data, len, 8 };
    while (r.pos < r.len) {
        uint8_t rec_type = 0;
        if (rd_u8(&r, &rec_type) != 0) { free(decompressed); return -1; }

        if (rec_type == SKB_REC_INIT_OP) {
            skb_op_t op;
            if (rd_u16(&r, &op.voice) != 0 || rd_u8(&r, &op.op_id) != 0 ||
                rd_f32(&r, &op.value) != 0) { free(decompressed); return -1; }
            fprintf(out, "  INIT_OP   v=%u op=%s(%u) val=%.4f\n",
                    op.voice, skb_op_name_str(op.op_id), op.op_id, op.value);
        } else if (rec_type == SKB_REC_WAVE) {
            uint16_t slot = 0; uint8_t one_shot = 0; uint32_t sr = 0, nframes = 0;
            if (rd_u16(&r, &slot) != 0 || rd_u8(&r, &one_shot) != 0 ||
                rd_u32(&r, &sr) != 0 || rd_u32(&r, &nframes) != 0) {
                free(decompressed); return -1;
            }
            if (r.pos + (size_t)nframes * 4 > r.len) { free(decompressed); return -1; }
            r.pos += (size_t)nframes * 4;
            fprintf(out, "  WAVE_F32  w=%u one_shot=%u sr=%u frames=%u\n",
                    slot, one_shot, sr, nframes);
        } else if (rec_type == SKB_REC_WAVE_I16) {
            uint16_t slot = 0; uint8_t one_shot = 0; uint32_t sr = 0, nframes = 0; float peak = 0.0f;
            if (rd_u16(&r, &slot) != 0 || rd_u8(&r, &one_shot) != 0 ||
                rd_u32(&r, &sr) != 0 || rd_f32(&r, &peak) != 0 ||
                rd_u32(&r, &nframes) != 0) {
                free(decompressed); return -1;
            }
            if (r.pos + (size_t)nframes * 2 > r.len) { free(decompressed); return -1; }
            r.pos += (size_t)nframes * 2;
            fprintf(out, "  WAVE_I16  w=%u one_shot=%u sr=%u peak=%.4f frames=%u\n",
                    slot, one_shot, sr, peak, nframes);
        } else if (rec_type == SKB_REC_VOICE_PATCH) {
            skb_voice_patch_t p;
            memset(&p, 0, sizeof(p));
            uint32_t q_u32 = 0;
            if (rd_u16(&r, &p.voice) != 0 || rd_u16(&r, &p.wave_slot) != 0 ||
                rd_u8(&r, &p.one_shot) != 0 || rd_u8(&r, &p.filter_mode) != 0 ||
                rd_u8(&r, &p.fm_mode) != 0 || rd_i16(&r, &p.link_voice) != 0 ||
                rd_i16(&r, &p.fm_mod_osc) != 0 || rd_i16(&r, &p.am_mod_osc) != 0 ||
                rd_i16(&r, &p.cz_mod_osc) != 0 ||
                rd_f32(&r, &p.attack) != 0 || rd_f32(&r, &p.decay) != 0 ||
                rd_f32(&r, &p.sustain) != 0 || rd_f32(&r, &p.release) != 0 ||
                rd_f32(&r, &p.filter_freq) != 0 || rd_f32(&r, &p.filter_res) != 0 ||
                rd_f32(&r, &p.filter_drive) != 0 ||
                rd_f32(&r, &p.fm_depth) != 0 || rd_f32(&r, &p.am_depth) != 0 ||
                rd_f32(&r, &p.cz_depth) != 0 || rd_f32(&r, &p.fm_feedback) != 0 ||
                rd_f32(&r, &p.pan) != 0 || rd_f32(&r, &p.delay_send) != 0 ||
                rd_f32(&r, &p.chorus_send) != 0 || rd_f32(&r, &p.reverb_send) != 0 ||
                rd_f32(&r, &p.amp_linear) != 0 || rd_f32(&r, &p.freq_hz) != 0 ||
                rd_u8(&r, &p.record_track) != 0 || rd_u8(&r, &p.muted) != 0 ||
                rd_u8(&r, &p.cz_mode) != 0 || rd_u32(&r, &q_u32) != 0 ||
                rd_f32(&r, &p.pulse_width) != 0 || rd_f32(&r, &p.cz_distortion) != 0 ||
                rd_f32(&r, &p.fm_adder) != 0 || rd_f32(&r, &p.am_adder) != 0 ||
                rd_u8(&r, &p.glissando_mode) != 0 || rd_f32(&r, &p.glissando_time) != 0 ||
                rd_f32(&r, &p.filter_env_depth) != 0 || rd_f32(&r, &p.freq_env_depth) != 0 ||
                rd_f32(&r, &p.cz_env_depth) != 0 || rd_f32(&r, &p.pwm_env_depth) != 0) {
                free(decompressed); return -1;
            }
            for (int i = 0; i < 4; i++) {
                if (rd_u8(&r, &p.env_lane_valid[i]) != 0 || rd_f32(&r, &p.env_lane_a[i]) != 0 ||
                    rd_f32(&r, &p.env_lane_d[i]) != 0 || rd_f32(&r, &p.env_lane_s[i]) != 0 ||
                    rd_f32(&r, &p.env_lane_r[i]) != 0) { free(decompressed); return -1; }
            }
            for (int i = 0; i < 8; i++) {
                if (rd_i16(&r, &p.link_midi[i]) != 0 || rd_i16(&r, &p.link_velo[i]) != 0 ||
                    rd_i16(&r, &p.link_sync[i]) != 0) { free(decompressed); return -1; }
            }
            if (rd_i16(&r, &p.ring_osc) != 0) { free(decompressed); return -1; }
            fprintf(out, "  VOICE     v=%u w=%u amp=%.4f freq=%.1f pan=%.2f cut=%.1f res=%.2f env=(%.3f,%.3f,%.2f,%.3f)\n",
                    p.voice, p.wave_slot, p.amp_linear, p.freq_hz, p.pan,
                    p.filter_freq, p.filter_res, p.attack, p.decay, p.sustain, p.release);
        } else if (rec_type == SKB_REC_VOICE_NAME) {
            uint16_t v16 = 0; char vname[SKB_TITLE_MAX];
            if (rd_u16(&r, &v16) != 0 || rd_bytes(&r, vname, sizeof(vname)) != 0) {
                free(decompressed); return -1;
            }
            vname[SKB_TITLE_MAX - 1] = '\0';
            fprintf(out, "  VNAME     v=%u \"%s\"\n", v16, vname);
        } else if (rec_type == SKB_REC_VOICE_GRAIN) {
            skb_voice_grain_t g;
            if (rd_u16(&r, &g.voice) != 0 || rd_u8(&r, &g.enable) != 0 ||
                rd_f32(&r, &g.size_ms) != 0 || rd_f32(&r, &g.pitch) != 0 ||
                rd_f32(&r, &g.tempo) != 0 || rd_f32(&r, &g.jitter_ms) != 0) {
                free(decompressed); return -1;
            }
            fprintf(out, "  VGRAIN    v=%u en=%u size_ms=%.2f pitch=%.4f tempo=%.3f jitter_ms=%.2f\n",
                    g.voice, g.enable, g.size_ms, g.pitch, g.tempo, g.jitter_ms);
        } else if (rec_type == SKB_REC_FX) {
            uint8_t c_on = 0, r_on = 0, l_on = 0, r_type = 0, d_cnt = 0;
            float cr = 0, cd = 0, cl = 0, cf = 0, rl = 0, rd_ = 0, rr = 0, lceil = 0;
            if (rd_u8(&r, &c_on) != 0 || rd_u8(&r, &r_on) != 0 || rd_u8(&r, &l_on) != 0 ||
                rd_f32(&r, &cr) != 0 || rd_f32(&r, &cd) != 0 ||
                rd_f32(&r, &cl) != 0 || rd_f32(&r, &cf) != 0 ||
                rd_u8(&r, &r_type) != 0 || rd_f32(&r, &rl) != 0 ||
                rd_f32(&r, &rd_) != 0 || rd_f32(&r, &rr) != 0 ||
                rd_f32(&r, &lceil) != 0 || rd_u8(&r, &d_cnt) != 0) {
                free(decompressed); return -1;
            }
            fprintf(out, "  FX        chorus=%u reverb=%u limiter=%u(%.1fdB) delays=%u\n",
                    c_on, r_on, l_on, lceil, d_cnt);
            for (uint8_t i = 0; i < d_cnt; i++) {
                skb_delay_bus_t d;
                if (rd_u8(&r, &d.bus) != 0 || rd_u8(&r, &d.coarse) != 0 || rd_u8(&r, &d.fine) != 0 ||
                    rd_u8(&r, &d.feedback) != 0 || rd_u8(&r, &d.mod_freq) != 0 ||
                    rd_u8(&r, &d.mod_depth) != 0 || rd_u8(&r, &d.level) != 0 ||
                    rd_u8(&r, &d.damping) != 0 || rd_u8(&r, &d.hp) != 0 ||
                    rd_u8(&r, &d.pingpong) != 0 || rd_u8(&r, &d.freeze) != 0 ||
                    rd_f32(&r, &d.sync_bpm) != 0 || rd_f32(&r, &d.sync_div) != 0) {
                    free(decompressed); return -1;
                }
                fprintf(out, "    DELAY   bus=%u coarse=%u fine=%u fb=%u lvl=%u ping=%u sync=%.1f/%.3f\n",
                        d.bus, d.coarse, d.fine, d.feedback, d.level, d.pingpong, d.sync_bpm, d.sync_div);
            }
        } else if (rec_type == SKB_REC_PATTERN) {
            uint16_t pid = 0, mod = 0, plen = 0; uint8_t ce = 0;
            char title[SKB_TITLE_MAX];
            if (rd_u16(&r, &pid) != 0 || rd_u16(&r, &mod) != 0 ||
                rd_u16(&r, &plen) != 0 || rd_u8(&r, &ce) != 0 ||
                rd_bytes(&r, title, sizeof(title)) != 0) {
                free(decompressed); return -1;
            }
            title[SKB_TITLE_MAX - 1] = '\0';
            fprintf(out, "  PATTERN   y=%u len=%u mod=%u ce=%u \"%s\"\n", pid, plen, mod, ce, title);
            for (uint16_t s = 0; s < plen; s++) {
                uint16_t cnt = 0;
                if (rd_u16(&r, &cnt) != 0) { free(decompressed); return -1; }
                if (cnt > 0) fprintf(out, "    x%u:", s);
                for (uint16_t k = 0; k < cnt; k++) {
                    uint16_t ov = 0; uint8_t oop = 0; float oval = 0.0f;
                    if (rd_u16(&r, &ov) != 0 || rd_u8(&r, &oop) != 0 ||
                        rd_f32(&r, &oval) != 0) { free(decompressed); return -1; }
                    fprintf(out, " [v%u %s=%.4g]", ov, skb_op_name_str(oop), oval);
                }
                if (cnt > 0) fprintf(out, "\n");
            }
        } else if (rec_type == SKB_REC_SCENE) {
            uint16_t sid = 0, loops = 0; int16_t next_s = -1;
            int16_t lanes[SCENE_LANES]; char stxt[SKB_TITLE_MAX];
            if (rd_u16(&r, &sid) != 0) { free(decompressed); return -1; }
            for (int l = 0; l < SCENE_LANES; l++) {
                if (rd_i16(&r, &lanes[l]) != 0) { free(decompressed); return -1; }
            }
            if (rd_u16(&r, &loops) != 0 || rd_i16(&r, &next_s) != 0 ||
                rd_bytes(&r, stxt, sizeof(stxt)) != 0) { free(decompressed); return -1; }
            stxt[SKB_TITLE_MAX - 1] = '\0';
            fprintf(out, "  SCENE     s=%u loops=%u next=%d \"%s\" pats=[", sid, loops, next_s, stxt);
            int first = 1;
            for (int l = 0; l < SCENE_LANES; l++) {
                if (lanes[l] >= 0) {
                    fprintf(out, "%s%d", first ? "" : ",", lanes[l]);
                    first = 0;
                }
            }
            fprintf(out, "]\n");
        } else if (rec_type == SKB_REC_TRANSPORT) {
            float bpm = 0.0f, vol = 0.0f; int16_t init_sc = -1;
            if (rd_f32(&r, &bpm) != 0 || rd_f32(&r, &vol) != 0 ||
                rd_i16(&r, &init_sc) != 0) { free(decompressed); return -1; }
            fprintf(out, "  TRANSPORT bpm=%.2f vol=%.2fdB initial_scene=%d\n", bpm, vol, init_sc);
        } else {
            fprintf(out, "  UNKNOWN   rec_type=%u at offset %zu\n", rec_type, r.pos - 1);
            free(decompressed);
            return -1;
        }
    }

    free(decompressed);
    return 0;
}

static int skb_read_file_bytes(const char *path, uint8_t **out_buf, size_t *out_len) {
    if (!path || !path[0] || !out_buf || !out_len) return -1;
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return -1; }
    long sz = ftell(f);
    if (sz <= 0 || sz > 64L * 1024L * 1024L || fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return -1;
    }
    uint8_t *buf = (uint8_t *)malloc((size_t)sz);
    if (!buf || fread(buf, 1, (size_t)sz, f) != (size_t)sz) {
        fclose(f);
        free(buf);
        return -1;
    }
    fclose(f);
    *out_buf = buf;
    *out_len = (size_t)sz;
    return 0;
}

int skred_bundle_dump_file(const char *path, FILE *out) {
    uint8_t *buf = NULL;
    size_t sz = 0;
    if (skb_read_file_bytes(path, &buf, &sz) != 0) return -1;
    int rc = skred_bundle_dump(buf, sz, out);
    free(buf);
    return rc;
}

static void skb_emit_op(FILE *out, uint16_t voice, uint8_t op_id, float val) {
    fprintf(out, "v%u ", voice);
    switch (op_id) {
        case SYNTH_OP_PITCH:         fprintf(out, "f%.6g", val); break;
        case SYNTH_OP_AMP:           fprintf(out, "a%.4g", val); break;
        case SYNTH_OP_FILTER_FREQ:   fprintf(out, "k%.6g", val); break;
        case SYNTH_OP_FILTER_RES:    fprintf(out, "q%.4g", val); break;
        case SYNTH_OP_PAN:           fprintf(out, "p%.4g", val); break;
        case SYNTH_OP_PWM:           fprintf(out, "pw %.4g", val); break;
        case SYNTH_OP_CZ_DISTORTION: fprintf(out, "cd%.4g", val); break;
        case SYNTH_OP_TRIGGER:
            if (fabsf(val - 1.0f) < 1e-4f) fprintf(out, "l1");
            else fprintf(out, "l%.4g", val);
            break;
        case SYNTH_OP_RELEASE:       fprintf(out, "l0"); break;
        case SYNTH_OP_DELAY_SEND:    fprintf(out, "ds%.4g", val); break;
        case SYNTH_OP_NOISE_MIX:     fprintf(out, "nm %.4g", val); break;
        case SYNTH_OP_GRAIN_SIZE:    fprintf(out, "gsz %.4g", val); break;
        case SYNTH_OP_GRAIN_PITCH:   fprintf(out, "gp %.4g", val); break;
        case SYNTH_OP_GRAIN_TEMPO:   fprintf(out, "gt %.4g", val); break;
        case SYNTH_OP_GRAIN_JITTER:  fprintf(out, "gj %.4g", val); break;
        case SKB_OP_GLISSANDO:       fprintf(out, "g%.4g", val); break;
        default:                     fprintf(out, "# op%u=%.4g", op_id, val); break;
    }
}

static int skb_write_pcm16_wav(const char *path, uint32_t sr, uint32_t nframes,
                               const int16_t *pcm) {
    FILE *wf = fopen(path, "wb");
    if (!wf) return -1;
    uint32_t data_bytes = nframes * 2U;
    uint32_t riff_size = 36U + data_bytes;
    uint32_t byte_rate = sr * 2U;
    uint8_t hdr[44] = {
        'R','I','F','F',
        (uint8_t)(riff_size), (uint8_t)(riff_size >> 8), (uint8_t)(riff_size >> 16), (uint8_t)(riff_size >> 24),
        'W','A','V','E',
        'f','m','t',' ', 16,0,0,0, 1,0, 1,0,
        (uint8_t)(sr), (uint8_t)(sr >> 8), (uint8_t)(sr >> 16), (uint8_t)(sr >> 24),
        (uint8_t)(byte_rate), (uint8_t)(byte_rate >> 8), (uint8_t)(byte_rate >> 16), (uint8_t)(byte_rate >> 24),
        2,0, 16,0,
        'd','a','t','a',
        (uint8_t)(data_bytes), (uint8_t)(data_bytes >> 8), (uint8_t)(data_bytes >> 16), (uint8_t)(data_bytes >> 24)
    };
    fwrite(hdr, 1, sizeof(hdr), wf);
    fwrite(pcm, 2, nframes, wf);
    fclose(wf);
    return 0;
}

int skred_bundle_decompile(const uint8_t *data, size_t len, FILE *out, const char *wave_dir) {
    if (!data || len < 8) return -1;
    if (!out) out = stdout;

    uint8_t *decompressed = NULL;
    if (data[0] == 'S' && data[1] == 'K' && data[2] == 'B' && data[3] == 'Z') {
        uint32_t raw_size = (uint32_t)data[4] | ((uint32_t)data[5] << 8) |
                            ((uint32_t)data[6] << 16) | ((uint32_t)data[7] << 24);
        if (raw_size < 8 || raw_size > 128U * 1024U * 1024U) return -1;
        decompressed = (uint8_t *)malloc(raw_size);
        if (!decompressed) return -1;
        size_t out_len = tinfl_decompress_mem_to_mem(
            decompressed, raw_size, data + 8, len - 8, TINFL_FLAG_PARSE_ZLIB_HEADER);
        if (out_len != raw_size) { free(decompressed); return -1; }
        data = decompressed;
        len = out_len;
    }

    if (len < 8 || data[0] != SKB_MAGIC_0 || data[1] != SKB_MAGIC_1 ||
        data[2] != SKB_MAGIC_2 || data[3] != SKB_MAGIC_3 || data[4] != SKB_VERSION) {
        free(decompressed);
        return -1;
    }

    fprintf(out, "# Decompiled from SKB1 bundle (%zu bytes)\n", len);
    fprintf(out, "Z0 O DQ\n");

    int16_t initial_scene = -1;
    int first_pattern = -1;
    skb_reader_t r = { data, len, 8 };

    while (r.pos < r.len) {
        uint8_t rec_type = 0;
        if (rd_u8(&r, &rec_type) != 0) { free(decompressed); return -1; }

        if (rec_type == SKB_REC_INIT_OP) {
            skb_op_t op;
            if (rd_u16(&r, &op.voice) != 0 || rd_u8(&r, &op.op_id) != 0 ||
                rd_f32(&r, &op.value) != 0) { free(decompressed); return -1; }
            skb_emit_op(out, op.voice, op.op_id, op.value);
            fputc('\n', out);
        } else if (rec_type == SKB_REC_WAVE) {
            uint16_t slot = 0; uint8_t one_shot = 0; uint32_t sr = 0, nframes = 0;
            if (rd_u16(&r, &slot) != 0 || rd_u8(&r, &one_shot) != 0 ||
                rd_u32(&r, &sr) != 0 || rd_u32(&r, &nframes) != 0) {
                free(decompressed); return -1;
            }
            if (r.pos + (size_t)nframes * 4 > r.len) { free(decompressed); return -1; }
            if (wave_dir && wave_dir[0]) {
                int16_t *i16 = (int16_t *)malloc((size_t)nframes * sizeof(int16_t));
                if (!i16) { free(decompressed); return -1; }
                for (uint32_t i = 0; i < nframes; i++) {
                    float s = 0.0f;
                    rd_f32(&r, &s);
                    if (s > 1.0f) s = 1.0f;
                    if (s < -1.0f) s = -1.0f;
                    i16[i] = (int16_t)lrintf(s * 32767.0f);
                }
                char wpath[512];
                snprintf(wpath, sizeof(wpath), "%s/skb_w%u.wav", wave_dir, slot);
                if (skb_write_pcm16_wav(wpath, sr ? sr : 48000, nframes, i16) == 0) {
                    fprintf(out, "[%s] %u /ws\n", wpath, slot);
                }
                free(i16);
            } else {
                r.pos += (size_t)nframes * 4;
                fprintf(out, "# WAVE_F32 w=%u one_shot=%u sr=%u frames=%u (pass --wave-dir <dir> to extract)\n",
                        slot, one_shot, sr, nframes);
            }
        } else if (rec_type == SKB_REC_WAVE_I16) {
            uint16_t slot = 0; uint8_t one_shot = 0; uint32_t sr = 0, nframes = 0; float peak = 0.0f;
            if (rd_u16(&r, &slot) != 0 || rd_u8(&r, &one_shot) != 0 ||
                rd_u32(&r, &sr) != 0 || rd_f32(&r, &peak) != 0 ||
                rd_u32(&r, &nframes) != 0) {
                free(decompressed); return -1;
            }
            if (r.pos + (size_t)nframes * 2 > r.len) { free(decompressed); return -1; }
            if (wave_dir && wave_dir[0]) {
                int16_t *i16 = (int16_t *)malloc((size_t)nframes * sizeof(int16_t));
                if (!i16) { free(decompressed); return -1; }
                for (uint32_t i = 0; i < nframes; i++) {
                    int16_t v = 0;
                    rd_i16(&r, &v);
                    i16[i] = v;
                }
                char wpath[512];
                snprintf(wpath, sizeof(wpath), "%s/skb_w%u.wav", wave_dir, slot);
                if (skb_write_pcm16_wav(wpath, sr ? sr : 48000, nframes, i16) == 0) {
                    fprintf(out, "[%s] %u /ws\n", wpath, slot);
                }
                free(i16);
            } else {
                r.pos += (size_t)nframes * 2;
                fprintf(out, "# WAVE_I16 w=%u one_shot=%u sr=%u peak=%.4f frames=%u (pass --wave-dir <dir> to extract)\n",
                        slot, one_shot, sr, peak, nframes);
            }
        } else if (rec_type == SKB_REC_VOICE_PATCH) {
            skb_voice_patch_t p;
            memset(&p, 0, sizeof(p));
            uint32_t q_u32 = 0;
            if (rd_u16(&r, &p.voice) != 0 || rd_u16(&r, &p.wave_slot) != 0 ||
                rd_u8(&r, &p.one_shot) != 0 || rd_u8(&r, &p.filter_mode) != 0 ||
                rd_u8(&r, &p.fm_mode) != 0 || rd_i16(&r, &p.link_voice) != 0 ||
                rd_i16(&r, &p.fm_mod_osc) != 0 || rd_i16(&r, &p.am_mod_osc) != 0 ||
                rd_i16(&r, &p.cz_mod_osc) != 0 ||
                rd_f32(&r, &p.attack) != 0 || rd_f32(&r, &p.decay) != 0 ||
                rd_f32(&r, &p.sustain) != 0 || rd_f32(&r, &p.release) != 0 ||
                rd_f32(&r, &p.filter_freq) != 0 || rd_f32(&r, &p.filter_res) != 0 ||
                rd_f32(&r, &p.filter_drive) != 0 ||
                rd_f32(&r, &p.fm_depth) != 0 || rd_f32(&r, &p.am_depth) != 0 ||
                rd_f32(&r, &p.cz_depth) != 0 || rd_f32(&r, &p.fm_feedback) != 0 ||
                rd_f32(&r, &p.pan) != 0 || rd_f32(&r, &p.delay_send) != 0 ||
                rd_f32(&r, &p.chorus_send) != 0 || rd_f32(&r, &p.reverb_send) != 0 ||
                rd_f32(&r, &p.amp_linear) != 0 || rd_f32(&r, &p.freq_hz) != 0 ||
                rd_u8(&r, &p.record_track) != 0 || rd_u8(&r, &p.muted) != 0 ||
                rd_u8(&r, &p.cz_mode) != 0 || rd_u32(&r, &q_u32) != 0 ||
                rd_f32(&r, &p.pulse_width) != 0 || rd_f32(&r, &p.cz_distortion) != 0 ||
                rd_f32(&r, &p.fm_adder) != 0 || rd_f32(&r, &p.am_adder) != 0 ||
                rd_u8(&r, &p.glissando_mode) != 0 || rd_f32(&r, &p.glissando_time) != 0 ||
                rd_f32(&r, &p.filter_env_depth) != 0 || rd_f32(&r, &p.freq_env_depth) != 0 ||
                rd_f32(&r, &p.cz_env_depth) != 0 || rd_f32(&r, &p.pwm_env_depth) != 0) {
                free(decompressed); return -1;
            }
            p.quantize = (int32_t)q_u32;
            for (int i = 0; i < 4; i++) {
                if (rd_u8(&r, &p.env_lane_valid[i]) != 0 || rd_f32(&r, &p.env_lane_a[i]) != 0 ||
                    rd_f32(&r, &p.env_lane_d[i]) != 0 || rd_f32(&r, &p.env_lane_s[i]) != 0 ||
                    rd_f32(&r, &p.env_lane_r[i]) != 0) { free(decompressed); return -1; }
            }
            for (int i = 0; i < 8; i++) {
                if (rd_i16(&r, &p.link_midi[i]) != 0 || rd_i16(&r, &p.link_velo[i]) != 0 ||
                    rd_i16(&r, &p.link_sync[i]) != 0) { free(decompressed); return -1; }
            }
            if (rd_i16(&r, &p.ring_osc) != 0) { free(decompressed); return -1; }

            float amp_db = p.amp_linear > 1e-6f ? 20.0f * log10f(p.amp_linear) : -90.0f;
            fprintf(out, "v%u w%u,1,%u f%.6g a%.4g p%.4g",
                    p.voice, p.wave_slot, p.one_shot ? 1 : 0, p.freq_hz, amp_db, p.pan);
            if (!(p.one_shot && p.attack == 0.0f && p.decay == 0.0f &&
                  fabsf(p.sustain - 1.0f) < 1e-4f && p.release == 0.0f)) {
                fprintf(out, " t%.4g,%.4g,%.4g,%.4g",
                        p.attack, p.decay, p.sustain, p.release);
            }
            if (p.filter_mode > 0) {
                int f_mode = p.filter_mode % 10;
                int f_char = p.filter_mode / 10;
                if (f_char > 0) fprintf(out, " j%d,%d", f_mode, f_char);
                else fprintf(out, " j%d", f_mode);
                fprintf(out, " k%.6g q%.4g", p.filter_freq, p.filter_res);
                if (fabsf(p.filter_drive) > 1e-4f) fprintf(out, " jd %.4g", p.filter_drive);
            }
            if (p.record_track > 0) fprintf(out, " r%u", p.record_track);
            if (p.delay_send > 0.0f) fprintf(out, " ds%.4g", p.delay_send);
            if (p.chorus_send > 0.0f) fprintf(out, " csend %.4g", p.chorus_send);
            if (p.reverb_send > 0.0f) fprintf(out, " rsend %.4g", p.reverb_send);
            if (p.quantize != 0) fprintf(out, " bc%d", p.quantize);
            if (p.pulse_width > 0.0f && fabsf(p.pulse_width - 0.5f) > 1e-4f) fprintf(out, " pw %.4g", p.pulse_width);
            if (p.fm_mod_osc >= 0) fprintf(out, " F%d fm %.4g", p.fm_mod_osc, p.fm_depth);
            if (p.fm_feedback > 0.0f) fprintf(out, " fb %.4g", p.fm_feedback);
            if (p.am_mod_osc >= 0) fprintf(out, " A%d", p.am_mod_osc);
            if (p.cz_mod_osc >= 0) fprintf(out, " C%d", p.cz_mod_osc);
            if (p.ring_osc >= 0) fprintf(out, " R%d", p.ring_osc);
            if (p.link_voice >= 0) fprintf(out, " H%d", p.link_voice);
            if (p.env_lane_valid[0]) {
                fprintf(out, " ft%.4g,%.4g,%.4g,%.4g fd%.4g",
                        p.env_lane_a[0], p.env_lane_d[0], p.env_lane_s[0], p.env_lane_r[0], p.filter_env_depth);
            }
            if (p.env_lane_valid[1]) {
                fprintf(out, " pt%.4g,%.4g,%.4g,%.4g pd%.4g",
                        p.env_lane_a[1], p.env_lane_d[1], p.env_lane_s[1], p.env_lane_r[1], p.freq_env_depth);
            }
            if (p.muted) fprintf(out, " m1");
            fputc('\n', out);
        } else if (rec_type == SKB_REC_VOICE_NAME) {
            uint16_t v16 = 0; char vname[SKB_TITLE_MAX];
            if (rd_u16(&r, &v16) != 0 || rd_bytes(&r, vname, sizeof(vname)) != 0) {
                free(decompressed); return -1;
            }
            vname[SKB_TITLE_MAX - 1] = '\0';
            if (vname[0]) fprintf(out, "v%u [%s] vt\n", v16, vname);
        } else if (rec_type == SKB_REC_VOICE_GRAIN) {
            skb_voice_grain_t g;
            if (rd_u16(&r, &g.voice) != 0 || rd_u8(&r, &g.enable) != 0 ||
                rd_f32(&r, &g.size_ms) != 0 || rd_f32(&r, &g.pitch) != 0 ||
                rd_f32(&r, &g.tempo) != 0 || rd_f32(&r, &g.jitter_ms) != 0) {
                free(decompressed); return -1;
            }
            if (g.enable) {
                fprintf(out, "v%u gr 1 gsz %.4g gp %.4g gt %.4g gj %.4g\n",
                        g.voice, g.size_ms, g.pitch, g.tempo, g.jitter_ms);
            }
        } else if (rec_type == SKB_REC_FX) {
            uint8_t c_on = 0, r_on = 0, l_on = 0, r_type = 0, d_cnt = 0;
            float cr = 0, cd = 0, cl = 0, cf = 0, rl = 0, rd_ = 0, rr = 0, lceil = 0;
            if (rd_u8(&r, &c_on) != 0 || rd_u8(&r, &r_on) != 0 || rd_u8(&r, &l_on) != 0 ||
                rd_f32(&r, &cr) != 0 || rd_f32(&r, &cd) != 0 ||
                rd_f32(&r, &cl) != 0 || rd_f32(&r, &cf) != 0 ||
                rd_u8(&r, &r_type) != 0 || rd_f32(&r, &rl) != 0 ||
                rd_f32(&r, &rd_) != 0 || rd_f32(&r, &rr) != 0 ||
                rd_f32(&r, &lceil) != 0 || rd_u8(&r, &d_cnt) != 0) {
                free(decompressed); return -1;
            }
            if (c_on) fprintf(out, "chorus %.4g %.4g %.4g %.4g\n", cr, cd, cl, cf);
            if (r_on) fprintf(out, "reverb %u %.4g %.4g %.4g\n", r_type, rl, rd_, rr);
            if (l_on) fprintf(out, "limiter 1\n");
            for (uint8_t i = 0; i < d_cnt; i++) {
                skb_delay_bus_t d;
                if (rd_u8(&r, &d.bus) != 0 || rd_u8(&r, &d.coarse) != 0 || rd_u8(&r, &d.fine) != 0 ||
                    rd_u8(&r, &d.feedback) != 0 || rd_u8(&r, &d.mod_freq) != 0 ||
                    rd_u8(&r, &d.mod_depth) != 0 || rd_u8(&r, &d.level) != 0 ||
                    rd_u8(&r, &d.damping) != 0 || rd_u8(&r, &d.hp) != 0 ||
                    rd_u8(&r, &d.pingpong) != 0 || rd_u8(&r, &d.freeze) != 0 ||
                    rd_f32(&r, &d.sync_bpm) != 0 || rd_f32(&r, &d.sync_div) != 0) {
                    free(decompressed); return -1;
                }
                if (d.sync_bpm > 0.0f && d.sync_div > 0.0f) {
                    fprintf(out, "DS %u %.4g %.4g\n", d.bus, d.sync_bpm, d.sync_div);
                    fprintf(out, "DL %u - - %u %u %u %u\n",
                            d.bus, d.feedback, d.mod_freq, d.mod_depth, d.level);
                } else {
                    fprintf(out, "DL %u %u %u %u %u %u %u\n",
                            d.bus, d.coarse, d.fine, d.feedback, d.mod_freq, d.mod_depth, d.level);
                }
                fprintf(out, "DD %u %u %u\n", d.bus, d.damping, d.hp);
                fprintf(out, "DP %u %u\n", d.bus, d.pingpong);
                fprintf(out, "DF %u %u\n", d.bus, d.freeze);
            }
        } else if (rec_type == SKB_REC_PATTERN) {
            uint16_t pid = 0, mod = 0, plen = 0; uint8_t ce = 0;
            char title[SKB_TITLE_MAX];
            if (rd_u16(&r, &pid) != 0 || rd_u16(&r, &mod) != 0 ||
                rd_u16(&r, &plen) != 0 || rd_u8(&r, &ce) != 0 ||
                rd_bytes(&r, title, sizeof(title)) != 0) {
                free(decompressed); return -1;
            }
            title[SKB_TITLE_MAX - 1] = '\0';
            if (first_pattern < 0) first_pattern = (int)pid;
            fprintf(out, "y%u yl %u", pid, plen);
            if (mod > 1) fprintf(out, " ym %u", mod);
            if (title[0]) fprintf(out, " [%s] yt", title);
            fputc('\n', out);
            for (uint16_t s = 0; s < plen; s++) {
                uint16_t cnt = 0;
                if (rd_u16(&r, &cnt) != 0) { free(decompressed); return -1; }
                if (cnt > 0) {
                    fprintf(out, "[");
                    for (uint16_t k = 0; k < cnt; k++) {
                        uint16_t ov = 0; uint8_t oop = 0; float oval = 0.0f;
                        if (rd_u16(&r, &ov) != 0 || rd_u8(&r, &oop) != 0 ||
                            rd_f32(&r, &oval) != 0) { free(decompressed); return -1; }
                        if (k > 0) fputc(' ', out);
                        skb_emit_op(out, ov, oop, oval);
                    }
                    fprintf(out, "] x%u\n", s);
                }
            }
        } else if (rec_type == SKB_REC_SCENE) {
            uint16_t sid = 0, loops = 0; int16_t next_s = -1;
            int16_t lanes[SCENE_LANES]; char stxt[SKB_TITLE_MAX];
            if (rd_u16(&r, &sid) != 0) { free(decompressed); return -1; }
            for (int l = 0; l < SCENE_LANES; l++) {
                if (rd_i16(&r, &lanes[l]) != 0) { free(decompressed); return -1; }
            }
            if (rd_u16(&r, &loops) != 0 || rd_i16(&r, &next_s) != 0 ||
                rd_bytes(&r, stxt, sizeof(stxt)) != 0) { free(decompressed); return -1; }
            stxt[SKB_TITLE_MAX - 1] = '\0';
            fprintf(out, "(");
            for (int l = 0; l < SCENE_LANES; l++) fprintf(out, " %d", lanes[l]);
            fprintf(out, " ) scene/def %u\n", sid);
            if (stxt[0]) fprintf(out, "[%s] scene/text %u\n", stxt, sid);
            fprintf(out, "%u %u %d scene/chain\n", sid, loops, next_s);
        } else if (rec_type == SKB_REC_TRANSPORT) {
            float bpm = 0.0f, vol = 0.0f; int16_t init_sc = -1;
            if (rd_f32(&r, &bpm) != 0 || rd_f32(&r, &vol) != 0 ||
                rd_i16(&r, &init_sc) != 0) { free(decompressed); return -1; }
            initial_scene = init_sc;
            fprintf(out, "V %.4g\nM %.4g 16\n", vol, bpm);
        } else {
            free(decompressed);
            return -1;
        }
    }

    if (initial_scene >= 0) {
        fprintf(out, "Z! scene/now %d\n", initial_scene);
    } else if (first_pattern >= 0) {
        fprintf(out, "y%d z1 Z!\n", first_pattern);
    }

    free(decompressed);
    return 0;
}

int skred_bundle_decompile_file(const char *path, FILE *out, const char *wave_dir) {
    uint8_t *buf = NULL;
    size_t sz = 0;
    if (skb_read_file_bytes(path, &buf, &sz) != 0) return -1;
    int rc = skred_bundle_decompile(buf, sz, out, wave_dir);
    free(buf);
    return rc;
}
