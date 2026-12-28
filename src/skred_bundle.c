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
#include "synth-state.h"
#include "automation-runtime.h"
#include "miniz_tinfl.h"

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

int skred_bundle_voice_configured(const skred_bundle_player_t *player, int voice) {
    if (!player || voice < 0 || voice >= 256) return 0;
    return player->voice_configured[voice] ? 1 : 0;
}

const char *skred_bundle_voice_title(int voice) {
    if (voice < 0 || voice >= SK_ENG_CFG_C(&skred_global_engine).voice_max) return "";
    return SK_ENG_SV(&skred_global_engine).text[voice];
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
    for (uint16_t k = 0; k < st->op_count; k++) {
        if (st->ops[k].op_id == SKB_OP_GLISSANDO) {
            int v = (int)st->ops[k].voice;
            if (v >= 0 && v < SK_ENG_CFG_C(&skred_global_engine).voice_max) {
                if (st->ops[k].value <= 0.0f) {
                    SK_ENG_SV(&skred_global_engine).glissando_enable[v] = 0;
                    SK_ENG_SV(&skred_global_engine).glissando_time[v] = 0.0f;
                } else {
                    SK_ENG_SV(&skred_global_engine).glissando_enable[v] = 1;
                    SK_ENG_SV(&skred_global_engine).glissando_time[v] = st->ops[k].value;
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

int skred_bundle_load_ex(skred_bundle_player_t *player, const uint8_t *data, size_t len,
                         const skb_remap_t *remap) {
    if (!player || !data || len < 8) return -1;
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
                strncpy(skred_global_seq.text[mpid], title, sizeof(skred_global_seq.text[mpid]) - 1);
                skred_global_seq.text[mpid][sizeof(skred_global_seq.text[mpid]) - 1] = '\0';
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
                skred_dsp_begin_config(player->dsp);
                if (bpm > 0.0f) tempo_set((double)bpm);
                volume_set(vol_db);
                skred_dsp_end_config(player->dsp);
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
            if (mw < 0 || mw >= SK_ENG_CFG_C(&skred_global_engine).wave_table_max || nframes > (48000U * 60U)) {
                free(decompressed);
                return -1;
            }
            float *pcm = nframes > 0 ? (float *)calloc(nframes, sizeof(float)) : NULL;
            if (nframes > 0 && !pcm) { free(decompressed); return -1; }
            for (uint32_t i = 0; i < nframes; i++) {
                if (rd_f32(&r, &pcm[i]) != 0) { free(pcm); free(decompressed); return -1; }
            }
            skred_dsp_begin_config(player->dsp);
            wave_free_one(mw);
            if (nframes > 0) {
                SK_ENG_SW(&skred_global_engine).data[mw] = pcm;
                SK_ENG_SW(&skred_global_engine).size[mw] = (int)nframes;
                SK_ENG_SW(&skred_global_engine).rate[mw] = (sr > 0) ? (double)sr : 48000.0;
                SK_ENG_SW(&skred_global_engine).is_heap[mw] = 1;
                if (SK_ENG_SW(&skred_global_engine).one_shot) SK_ENG_SW(&skred_global_engine).one_shot[mw] = one_shot ? 1 : 0;
                if (SK_ENG_SW(&skred_global_engine).channels) SK_ENG_SW(&skred_global_engine).channels[mw] = 1;
                SK_ENG_SW(&skred_global_engine).loop_start[mw] = 0;
                SK_ENG_SW(&skred_global_engine).loop_end[mw] = (int)nframes;
                SK_ENG_SW(&skred_global_engine).loop_enabled[mw] = 0;
                if (!one_shot) wave_generate_mipmaps(mw);
            }
            skred_dsp_end_config(player->dsp);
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
            if (mw < 0 || mw >= SK_ENG_CFG_C(&skred_global_engine).wave_table_max || nframes > (48000U * 60U)) {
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
            skred_dsp_begin_config(player->dsp);
            wave_free_one(mw);
            if (nframes > 0) {
                SK_ENG_SW(&skred_global_engine).data[mw] = pcm;
                SK_ENG_SW(&skred_global_engine).size[mw] = (int)nframes;
                SK_ENG_SW(&skred_global_engine).rate[mw] = (sr > 0) ? (double)sr : 48000.0;
                SK_ENG_SW(&skred_global_engine).is_heap[mw] = 1;
                if (SK_ENG_SW(&skred_global_engine).one_shot) SK_ENG_SW(&skred_global_engine).one_shot[mw] = one_shot ? 1 : 0;
                if (SK_ENG_SW(&skred_global_engine).channels) SK_ENG_SW(&skred_global_engine).channels[mw] = 1;
                SK_ENG_SW(&skred_global_engine).loop_start[mw] = 0;
                SK_ENG_SW(&skred_global_engine).loop_end[mw] = (int)nframes;
                SK_ENG_SW(&skred_global_engine).loop_enabled[mw] = 0;
                if (!one_shot) wave_generate_mipmaps(mw);
            }
            skred_dsp_end_config(player->dsp);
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
            if (v < 0 || v >= SK_ENG_CFG_C(&skred_global_engine).voice_max) { free(decompressed); return -1; }
            int mw = map_wave(remap, (int)p.wave_slot);
            skred_dsp_begin_config(player->dsp);
            wave_set(v, mw >= 0 ? mw : (int)p.wave_slot);
            if (SK_ENG_SV(&skred_global_engine).one_shot) SK_ENG_SV(&skred_global_engine).one_shot[v] = p.one_shot ? 1 : 0;
            if (p.one_shot && SK_ENG_SV(&skred_global_engine).finished) SK_ENG_SV(&skred_global_engine).finished[v] = 1;
            if (p.freq_hz > 0.0f) freq_set(v, p.freq_hz);
            if (SK_ENG_SV(&skred_global_engine).amp) SK_ENG_SV(&skred_global_engine).amp[v] = p.amp_linear;
            envelope_set(v, p.attack, p.decay, p.sustain, p.release);
            if (p.pulse_width > 0.0f) pulse_width_set(v, p.pulse_width);
            if (SK_ENG_SV(&skred_global_engine).quantize) SK_ENG_SV(&skred_global_engine).quantize[v] = (int)p.quantize;
            if (p.cz_mode && SK_ENG_SV(&skred_global_engine).cz_mode) {
                SK_ENG_SV(&skred_global_engine).cz_mode[v] = (int)p.cz_mode;
                if (SK_ENG_SV(&skred_global_engine).cz_distortion) SK_ENG_SV(&skred_global_engine).cz_distortion[v] = p.cz_distortion;
            }
            if (p.filter_mode > 0) {
                mmf_init(&skred_global_engine, v, p.filter_freq, p.filter_res);
                SK_ENG_SV(&skred_global_engine).filter_mode[v] = (int)p.filter_mode;
                if (p.filter_drive > 0.0f) mmf_set_drive(&skred_global_engine, v, p.filter_drive);
            }
            if (p.fm_mod_osc >= 0) {
                freq_mod_mode_set(v, (int)p.fm_mode);
                freq_mod_set(v, map_voice(remap, (int)p.fm_mod_osc), p.fm_depth, p.fm_adder);
                if (p.fm_feedback > 0.0f) freq_feedback_set(v, p.fm_feedback);
            }
            if (p.am_mod_osc >= 0) amp_mod_set(v, map_voice(remap, (int)p.am_mod_osc), p.am_depth, p.am_adder);
            if (p.cz_mod_osc >= 0) cmod_set(v, map_voice(remap, (int)p.cz_mod_osc), p.cz_depth);
            if (p.glissando_time > 0.0f && SK_ENG_SV(&skred_global_engine).glissando_time) {
                SK_ENG_SV(&skred_global_engine).glissando_time[v] = p.glissando_time;
                if (SK_ENG_SV(&skred_global_engine).glissando_mode) SK_ENG_SV(&skred_global_engine).glissando_mode[v] = (int)p.glissando_mode;
            }
            if (p.filter_env_depth != 0.0f && SK_ENG_SV(&skred_global_engine).filter_env_depth) {
                SK_ENG_SV(&skred_global_engine).filter_env_depth[v] = p.filter_env_depth;
                if (SK_ENG_SV(&skred_global_engine).use_filter_envelope) SK_ENG_SV(&skred_global_engine).use_filter_envelope[v] = 1;
            }
            if (p.freq_env_depth != 0.0f && SK_ENG_SV(&skred_global_engine).freq_env_depth) {
                SK_ENG_SV(&skred_global_engine).freq_env_depth[v] = p.freq_env_depth;
                if (SK_ENG_SV(&skred_global_engine).use_freq_envelope) SK_ENG_SV(&skred_global_engine).use_freq_envelope[v] = 1;
            }
            if (p.cz_env_depth != 0.0f && SK_ENG_SV(&skred_global_engine).cz_env_depth) {
                SK_ENG_SV(&skred_global_engine).cz_env_depth[v] = p.cz_env_depth;
                if (SK_ENG_SV(&skred_global_engine).use_cz_envelope) SK_ENG_SV(&skred_global_engine).use_cz_envelope[v] = 1;
            }
            if (p.pwm_env_depth != 0.0f && SK_ENG_SV(&skred_global_engine).pwm_env_depth) {
                SK_ENG_SV(&skred_global_engine).pwm_env_depth[v] = p.pwm_env_depth;
                if (SK_ENG_SV(&skred_global_engine).use_pwm_envelope) SK_ENG_SV(&skred_global_engine).use_pwm_envelope[v] = 1;
            }
            static const uint8_t lane_dests[4] = {
                SYNTH_OP_FILTER_ENV, SYNTH_OP_FREQ_ENV, SYNTH_OP_CZ_ENV, SYNTH_OP_PWM_ENV
            };
            for (int l = 0; l < 4; l++) {
                if (p.env_lane_valid[l]) {
                    sk3_env_adsr_set(v, l + 1, lane_dests[l],
                                     p.env_lane_a[l], p.env_lane_d[l],
                                     p.env_lane_s[l], p.env_lane_r[l], 0);
                }
            }
            for (int l = 0; l < 8 && l < SYNTH_VOICE_LINKS_MAX; l++) {
                if (p.link_midi[l] >= 0) SK_ENG_SV(&skred_global_engine).link_midi[l][v] = map_voice(remap, p.link_midi[l]);
                if (p.link_velo[l] >= 0) SK_ENG_SV(&skred_global_engine).link_velo[l][v] = map_voice(remap, p.link_velo[l]);
                if (p.link_sync[l] >= 0) SK_ENG_SV(&skred_global_engine).link_sync[l][v] = map_voice(remap, p.link_sync[l]);
            }
            if (SK_ENG_SV(&skred_global_engine).link_trig) SK_ENG_SV(&skred_global_engine).link_trig[v] = (p.link_voice >= 0) ? map_voice(remap, (int)p.link_voice) : (int)p.link_voice;
            if (p.ring_osc >= 0) SK_ENG_SV(&skred_global_engine).ring_osc[v] = map_voice(remap, (int)p.ring_osc);
            if (p.muted) wave_mute(v, 1);
            if (v >= 0 && v < 256 && !p.muted) player->voice_configured[v] = 1;
            pan_set(v, p.pan);
            synth_record_track_set(v, (int)p.record_track);
            delay_send_set(&skred_global_engine, v, p.delay_send);
            if (SK_ENG_SV(&skred_global_engine).chorus_send) SK_ENG_SV(&skred_global_engine).chorus_send[v] = p.chorus_send;
            if (SK_ENG_SV(&skred_global_engine).reverb_send) SK_ENG_SV(&skred_global_engine).reverb_send[v] = p.reverb_send;
            skred_dsp_end_config(player->dsp);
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
                skred_dsp_begin_config(player->dsp);
                if (c_on) chorus_bus_set(cr, cd, cl, cf);
                if (r_on) reverb_bus_set((int)r_type, rl, rd, rr);
                synth_master_limiter_set(l_on ? 1 : 0, lceil);
            }
            for (uint8_t i = 0; i < d_cnt; i++) {
                skb_delay_bus_t d;
                if (rd_u8(&r, &d.bus) != 0 || rd_u8(&r, &d.coarse) != 0 || rd_u8(&r, &d.fine) != 0 ||
                    rd_u8(&r, &d.feedback) != 0 || rd_u8(&r, &d.mod_freq) != 0 ||
                    rd_u8(&r, &d.mod_depth) != 0 || rd_u8(&r, &d.level) != 0 ||
                    rd_u8(&r, &d.damping) != 0 || rd_u8(&r, &d.hp) != 0 ||
                    rd_u8(&r, &d.pingpong) != 0 || rd_u8(&r, &d.freeze) != 0 ||
                    rd_f32(&r, &d.sync_bpm) != 0 || rd_f32(&r, &d.sync_div) != 0) {
                    if (apply_fx) skred_dsp_end_config(player->dsp);
                    free(decompressed);
                    return -1;
                }
                if (apply_fx) {
                    delay_params_set(&skred_global_engine, d.bus, d.coarse, d.fine,
                                     d.feedback, d.mod_freq, d.mod_depth, d.level);
                    delay_damping_set(&skred_global_engine, d.bus, d.damping, d.hp);
                    delay_pingpong_set(&skred_global_engine, d.bus, d.pingpong);
                    delay_freeze_set(&skred_global_engine, d.bus, d.freeze);
                    if (d.sync_bpm > 0.0f && d.sync_div > 0.0f) {
                        delay_time_sync_set(&skred_global_engine, d.bus, d.sync_bpm, d.sync_div);
                    }
                }
            }
            if (apply_fx) skred_dsp_end_config(player->dsp);
        } else if (rec_type == SKB_REC_VOICE_NAME) {
            uint16_t v16 = 0;
            char vname[SKB_TITLE_MAX];
            if (rd_u16(&r, &v16) != 0 || rd_bytes(&r, vname, sizeof(vname)) != 0) {
                free(decompressed);
                return -1;
            }
            vname[SKB_TITLE_MAX - 1] = '\0';
            int mv = map_voice(remap, (int)v16);
            if (mv >= 0 && mv < SK_ENG_CFG_C(&skred_global_engine).voice_max) {
                strncpy(SK_ENG_SV(&skred_global_engine).text[mv], vname, sizeof(SK_ENG_SV(&skred_global_engine).text[mv]) - 1);
                SK_ENG_SV(&skred_global_engine).text[mv][sizeof(SK_ENG_SV(&skred_global_engine).text[mv]) - 1] = '\0';
            }
        } else {
            free(decompressed);
            return -1;
        }
    }
    free(decompressed);
    return 0;
}
