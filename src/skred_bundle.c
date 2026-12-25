#include "skred_bundle.h"
#include "synth.h"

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
    if (!player || !player->dsp) return;
    if (pattern < 0 || pattern >= PATTERNS_MAX) return;
    const skb_compiled_pattern_t *pat = &player->patterns[pattern];
    if (!pat->steps || step < 0 || step >= (int)pat->length) return;
    const skb_compiled_step_t *st = &pat->steps[step];
    for (uint16_t k = 0; k < st->op_count; k++) {
        skred_dsp_exec_op(player->dsp, (int)st->ops[k].voice,
                          (synth_op_id_t)st->ops[k].op_id, st->ops[k].value);
    }
}

int skred_bundle_load(skred_bundle_player_t *player, const uint8_t *data, size_t len) {
    if (!player || !player->dsp || !data || len < 8) return -1;
    if (data[0] != SKB_MAGIC_0 || data[1] != SKB_MAGIC_1 ||
        data[2] != SKB_MAGIC_2 || data[3] != SKB_MAGIC_3 ||
        data[4] != SKB_VERSION) {
        return -1;
    }

    skb_reader_t r = { .data = data, .len = len, .pos = 8 };
    while (r.pos < r.len) {
        uint8_t rec_type = 0;
        if (rd_u8(&r, &rec_type) != 0) return -1;

        if (rec_type == SKB_REC_INIT_OP) {
            uint16_t voice = 0;
            uint8_t op_id = 0;
            float val = 0.0f;
            if (rd_u16(&r, &voice) != 0 || rd_u8(&r, &op_id) != 0 || rd_f32(&r, &val) != 0) {
                return -1;
            }
            skred_dsp_exec_op(player->dsp, (int)voice, (synth_op_id_t)op_id, val);
        } else if (rec_type == SKB_REC_PATTERN) {
            uint16_t pid = 0, mod = 1, plen = 0;
            uint8_t ce = 0;
            char title[SKB_TITLE_MAX];
            if (rd_u16(&r, &pid) != 0 || rd_u16(&r, &mod) != 0 ||
                rd_u16(&r, &plen) != 0 || rd_u8(&r, &ce) != 0 ||
                rd_bytes(&r, title, sizeof(title)) != 0) {
                return -1;
            }
            title[SKB_TITLE_MAX - 1] = '\0';
            if (pid >= PATTERNS_MAX || plen > STEP_MAX) return -1;

            skb_compiled_step_t *steps = NULL;
            if (plen > 0) {
                steps = (skb_compiled_step_t *)calloc(plen, sizeof(skb_compiled_step_t));
                if (!steps) return -1;
            }
            for (uint16_t s = 0; s < plen; s++) {
                uint16_t cnt = 0;
                if (rd_u16(&r, &cnt) != 0) { free(steps); return -1; }
                uint16_t store = cnt > SKB_MAX_OPS_PER_STEP ? SKB_MAX_OPS_PER_STEP : cnt;
                steps[s].op_count = store;
                for (uint16_t k = 0; k < cnt; k++) {
                    uint16_t v = 0; uint8_t op = 0; float val = 0.0f;
                    if (rd_u16(&r, &v) != 0 || rd_u8(&r, &op) != 0 || rd_f32(&r, &val) != 0) {
                        free(steps);
                        return -1;
                    }
                    if (k < store) {
                        steps[s].ops[k].voice = v;
                        steps[s].ops[k].op_id = op;
                        steps[s].ops[k].value = val;
                    }
                }
                seq_step_set((int)pid, (int)s, store > 0 ? "op" : "", NULL);
            }
            free(player->patterns[pid].steps);
            player->patterns[pid].steps = steps;
            player->patterns[pid].length = plen;
            seq_modulo_set((int)pid, mod > 0 ? (int)mod : 1);
            seq_pattern_length_set((int)pid, (int)plen);
            seq_control_events_set((int)pid, ce ? 1 : 0);
            if (title[0]) {
                strncpy(seq_text[pid], title, sizeof(seq_text[pid]) - 1);
                seq_text[pid][sizeof(seq_text[pid]) - 1] = '\0';
            }
        } else if (rec_type == SKB_REC_SCENE) {
            uint16_t sid = 0, loops = 0;
            int16_t next_s = -1;
            int16_t pats16[SCENE_LANES];
            int pats[SCENE_LANES];
            char title[SKB_TITLE_MAX];
            if (rd_u16(&r, &sid) != 0) return -1;
            for (int l = 0; l < SCENE_LANES; l++) {
                if (rd_i16(&r, &pats16[l]) != 0) return -1;
                pats[l] = (int)pats16[l];
            }
            if (rd_u16(&r, &loops) != 0 || rd_i16(&r, &next_s) != 0 ||
                rd_bytes(&r, title, sizeof(title)) != 0) {
                return -1;
            }
            title[SKB_TITLE_MAX - 1] = '\0';
            if (sid >= SCENE_MAX) return -1;
            seq_scene_define((int)sid, pats, SCENE_LANES);
            seq_scene_chain((int)sid, (int)loops, (int)next_s);
            if (title[0]) seq_scene_text_set((int)sid, title);
        } else if (rec_type == SKB_REC_TRANSPORT) {
            float bpm = 120.0f, vol_db = -3.0f;
            int16_t init_scene = -1;
            if (rd_f32(&r, &bpm) != 0 || rd_f32(&r, &vol_db) != 0 || rd_i16(&r, &init_scene) != 0) {
                return -1;
            }
            if (bpm > 0.0f) tempo_set((double)bpm);
            volume_set(vol_db);
            if (init_scene >= 0) seq_scene_now((int)init_scene);
        } else {
            return -1;
        }
    }
    return 0;
}
