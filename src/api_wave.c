#include "api.h"
#include "synth-state.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "miniz.h"
#include "util.h"
#include "synth.h"
#include "synth-internal.h"
#include "skode.h"
#ifdef SCOPE
#include "scope-ipc.h"
#endif

#define WAVE_CHUNK_SIZE 200

static const char b64_table[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

// Helper to base64 encode a buffer
static void base64_encode(const unsigned char *src, size_t len, char *out) {
    size_t i = 0, j = 0;
    for (i = 0; i < len; i += 3) {
        uint32_t octet_a = i < len ? src[i] : 0;
        uint32_t octet_b = i + 1 < len ? src[i + 1] : 0;
        uint32_t octet_c = i + 2 < len ? src[i + 2] : 0;
        uint32_t triple = (octet_a << 16) + (octet_b << 8) + octet_c;

        out[j++] = b64_table[(triple >> 18) & 0x3F];
        out[j++] = b64_table[(triple >> 12) & 0x3F];
        out[j++] = i + 1 < len ? b64_table[(triple >> 6) & 0x3F] : '=';
        out[j++] = i + 2 < len ? b64_table[triple & 0x3F] : '=';
    }
    out[j] = '\0';
}


void skred_dump_wave_base64(int wave_idx) {
    if (wave_idx < 0 || wave_idx >= SK_ENG_CFG_C(&skred_global_engine).wave_table_max) return;
    
    float *wave_data_f = SK_ENG_SW(&skred_global_engine).data[wave_idx];
    size_t wave_len = SK_ENG_SW(&skred_global_engine).size[wave_idx] * sizeof(float); 
    
    if (!wave_data_f || wave_len == 0) {
        printf("~WAVE:START\n~WAVE:END\n");
        fflush(stdout);
        return;
    }
    
    uLongf comp_len = compressBound(wave_len);
    unsigned char *comp_data = malloc(comp_len);
    
    if (compress(comp_data, &comp_len, (const unsigned char*)wave_data_f, wave_len) == MZ_OK) {
        size_t b64_len = 4 * ((comp_len + 2) / 3) + 1;
        char *b64_str = malloc(b64_len);
        base64_encode(comp_data, comp_len, b64_str);
        
        size_t remaining = strlen(b64_str);
        size_t offset = 0;
        char chunk_buf[WAVE_CHUNK_SIZE + 32];
        
        printf("~WAVE:START\n");
        
        while (remaining > 0) {
            size_t to_copy = remaining > WAVE_CHUNK_SIZE ? WAVE_CHUNK_SIZE : remaining;
            snprintf(chunk_buf, sizeof(chunk_buf), "~WAVE:%.*s\n", (int)to_copy, b64_str + offset);
            printf("%s", chunk_buf);
            offset += to_copy;
            remaining -= to_copy;
        }
        
        printf("~WAVE:END\n");
        free(b64_str);
    }
    free(comp_data);
    fflush(stdout);
}

float *skred_wave_data(int wave_idx) {
    if (wave_idx < 0 || wave_idx >= SK_ENG_CFG_C(&skred_global_engine).wave_table_max || !SK_ENG_SW(&skred_global_engine).data) return NULL;
    return SK_ENG_SW(&skred_global_engine).data[wave_idx];
}

int skred_wave_size(int wave_idx) {
    if (wave_idx < 0 || wave_idx >= SK_ENG_CFG_C(&skred_global_engine).wave_table_max || !SK_ENG_SW(&skred_global_engine).size) return 0;
    return SK_ENG_SW(&skred_global_engine).size[wave_idx];
}

float skred_wave_eval_ms(int wave_idx) {
    if (wave_idx < 0 || wave_idx >= SK_ENG_CFG_C(&skred_global_engine).wave_table_max || !SK_ENG_SW(&skred_global_engine).eval_ms) return 0.0f;
    return SK_ENG_SW(&skred_global_engine).eval_ms[wave_idx];
}

const char *skred_wave_source(int wave_idx) {
    if (wave_idx < 0 || wave_idx >= SK_ENG_CFG_C(&skred_global_engine).wave_table_max || !SK_ENG_SW(&skred_global_engine).source) return NULL;
    return SK_ENG_SW(&skred_global_engine).source[wave_idx];
}

const char *skred_wave_name(int wave_idx) {
    if (wave_idx < 0 || wave_idx >= SK_ENG_CFG_C(&skred_global_engine).wave_table_max || !SK_ENG_SW(&skred_global_engine).name) return NULL;
    return SK_ENG_SW(&skred_global_engine).name[wave_idx];
}

int skred_wave_one_shot(int wave_idx) {
    if (wave_idx < 0 || wave_idx >= SK_ENG_CFG_C(&skred_global_engine).wave_table_max || !SK_ENG_SW(&skred_global_engine).one_shot) return 0;
    return SK_ENG_SW(&skred_global_engine).one_shot[wave_idx];
}

int skred_wave_loop_enabled(int wave_idx) {
    if (wave_idx < 0 || wave_idx >= SK_ENG_CFG_C(&skred_global_engine).wave_table_max || !SK_ENG_SW(&skred_global_engine).loop_enabled) return 0;
    return SK_ENG_SW(&skred_global_engine).loop_enabled[wave_idx];
}

int skred_wave_loop_start(int wave_idx) {
    if (wave_idx < 0 || wave_idx >= SK_ENG_CFG_C(&skred_global_engine).wave_table_max || !SK_ENG_SW(&skred_global_engine).loop_start) return 0;
    return SK_ENG_SW(&skred_global_engine).loop_start[wave_idx];
}

int skred_wave_loop_end(int wave_idx) {
    if (wave_idx < 0 || wave_idx >= SK_ENG_CFG_C(&skred_global_engine).wave_table_max || !SK_ENG_SW(&skred_global_engine).loop_end) return 0;
    return SK_ENG_SW(&skred_global_engine).loop_end[wave_idx];
}

int skred_wave_readonly(int wave_idx) {
    if (wave_idx < 0 || wave_idx >= SK_ENG_CFG_C(&skred_global_engine).wave_table_max || !SK_ENG_SW(&skred_global_engine).readonly) return 1;
    return SK_ENG_SW(&skred_global_engine).readonly[wave_idx] ? 1 : 0;
}

int skred_wave_set_loop(int wave_idx, int enabled, int start, int end) {
    if (wave_idx < 0 || wave_idx >= SK_ENG_CFG_C(&skred_global_engine).wave_table_max) return -1;
    if (!SK_ENG_SW(&skred_global_engine).data || !SK_ENG_SW(&skred_global_engine).size || SK_ENG_SW(&skred_global_engine).size[wave_idx] <= 0) return -1;
    if (SK_ENG_SW(&skred_global_engine).readonly && SK_ENG_SW(&skred_global_engine).readonly[wave_idx]) return -1;
    int size = SK_ENG_SW(&skred_global_engine).size[wave_idx];
    if (start < 0) start = 0;
    if (start >= size) start = size - 1;
    if (end <= start) end = size;
    if (end > size) end = size;
    if (SK_ENG_SW(&skred_global_engine).loop_start) SK_ENG_SW(&skred_global_engine).loop_start[wave_idx] = start;
    if (SK_ENG_SW(&skred_global_engine).loop_end) SK_ENG_SW(&skred_global_engine).loop_end[wave_idx] = end;
    if (SK_ENG_SW(&skred_global_engine).loop_enabled) SK_ENG_SW(&skred_global_engine).loop_enabled[wave_idx] = enabled ? 1 : 0;
    return 0;
}

int skred_wave_set_one_shot(int wave_idx, int one_shot) {
    if (wave_idx < 0 || wave_idx >= SK_ENG_CFG_C(&skred_global_engine).wave_table_max) return -1;
    if (!SK_ENG_SW(&skred_global_engine).size || SK_ENG_SW(&skred_global_engine).size[wave_idx] <= 0) return -1;
    if (SK_ENG_SW(&skred_global_engine).readonly && SK_ENG_SW(&skred_global_engine).readonly[wave_idx]) return -1;
    if (SK_ENG_SW(&skred_global_engine).one_shot) SK_ENG_SW(&skred_global_engine).one_shot[wave_idx] = one_shot ? 1 : 0;
    return 0;
}

int skred_wave_cue_count(int wave_idx) {
    if (wave_idx < 0 || wave_idx >= SK_ENG_CFG_C(&skred_global_engine).wave_table_max || !SK_ENG_SW(&skred_global_engine).num_cues) return 0;
    return SK_ENG_SW(&skred_global_engine).num_cues[wave_idx];
}

uint32_t skred_wave_cue_start(int wave_idx, int cue_idx) {
    if (wave_idx < 0 || wave_idx >= SK_ENG_CFG_C(&skred_global_engine).wave_table_max || !SK_ENG_SW(&skred_global_engine).num_cues || !SK_ENG_SW(&skred_global_engine).cues) return 0;
    if (cue_idx < 0 || cue_idx >= SK_ENG_SW(&skred_global_engine).num_cues[wave_idx] || !SK_ENG_SW(&skred_global_engine).cues[wave_idx]) return 0;
    return SK_ENG_SW(&skred_global_engine).cues[wave_idx][cue_idx].start;
}

uint32_t skred_wave_cue_end(int wave_idx, int cue_idx) {
    if (wave_idx < 0 || wave_idx >= SK_ENG_CFG_C(&skred_global_engine).wave_table_max || !SK_ENG_SW(&skred_global_engine).num_cues || !SK_ENG_SW(&skred_global_engine).cues) return 0;
    if (cue_idx < 0 || cue_idx >= SK_ENG_SW(&skred_global_engine).num_cues[wave_idx] || !SK_ENG_SW(&skred_global_engine).cues[wave_idx]) return 0;
    return SK_ENG_SW(&skred_global_engine).cues[wave_idx][cue_idx].end;
}

const char *skred_wave_cue_label(int wave_idx, int cue_idx) {
    if (wave_idx < 0 || wave_idx >= SK_ENG_CFG_C(&skred_global_engine).wave_table_max || !SK_ENG_SW(&skred_global_engine).num_cues || !SK_ENG_SW(&skred_global_engine).cues) return "";
    if (cue_idx < 0 || cue_idx >= SK_ENG_SW(&skred_global_engine).num_cues[wave_idx] || !SK_ENG_SW(&skred_global_engine).cues[wave_idx]) return "";
    return SK_ENG_SW(&skred_global_engine).cues[wave_idx][cue_idx].label;
}

int skred_wave_cue_set(int wave_idx, int cue_idx, uint32_t start, uint32_t end, const char *label) {
    if (wave_idx < 0 || wave_idx >= SK_ENG_CFG_C(&skred_global_engine).wave_table_max) return -1;
    if (!SK_ENG_SW(&skred_global_engine).size || SK_ENG_SW(&skred_global_engine).size[wave_idx] <= 0) return -1;
    if (SK_ENG_SW(&skred_global_engine).readonly && SK_ENG_SW(&skred_global_engine).readonly[wave_idx]) return -1;
    uint32_t size = (uint32_t)SK_ENG_SW(&skred_global_engine).size[wave_idx];
    if (start >= size) start = size > 0 ? size - 1 : 0;
    if (end < start) end = start;
    if (end > size) end = size;
    if (cue_idx < 0) {
        int type = (end > start) ? SK_CUE_SLICE : SK_CUE_POINT;
        return wave_cue_add(wave_idx, start, end, label, type);
    }
    if (!SK_ENG_SW(&skred_global_engine).num_cues || !SK_ENG_SW(&skred_global_engine).cues || !SK_ENG_SW(&skred_global_engine).cues[wave_idx] || cue_idx >= SK_ENG_SW(&skred_global_engine).num_cues[wave_idx]) return -1;
    sk_cue_t *c = &SK_ENG_SW(&skred_global_engine).cues[wave_idx][cue_idx];
    c->start = start;
    c->end = end;
    c->type = (end > start) ? SK_CUE_SLICE : SK_CUE_POINT;
    if (label && label[0]) {
        snprintf(c->label, sizeof(c->label), "%s", label);
    }
    return cue_idx;
}

int skred_wave_cue_delete(int wave_idx, int cue_idx) {
    if (wave_idx < 0 || wave_idx >= SK_ENG_CFG_C(&skred_global_engine).wave_table_max) return -1;
    if (SK_ENG_SW(&skred_global_engine).readonly && SK_ENG_SW(&skred_global_engine).readonly[wave_idx]) return -1;
    if (!SK_ENG_SW(&skred_global_engine).num_cues || !SK_ENG_SW(&skred_global_engine).cues || !SK_ENG_SW(&skred_global_engine).cues[wave_idx]) return -1;
    int n = SK_ENG_SW(&skred_global_engine).num_cues[wave_idx];
    if (cue_idx < 0 || cue_idx >= n) return -1;
    for (int i = cue_idx; i + 1 < n; i++) {
        SK_ENG_SW(&skred_global_engine).cues[wave_idx][i] = SK_ENG_SW(&skred_global_engine).cues[wave_idx][i + 1];
    }
    SK_ENG_SW(&skred_global_engine).num_cues[wave_idx] = n - 1;
    if (n - 1 == 0) {
        free(SK_ENG_SW(&skred_global_engine).cues[wave_idx]);
        SK_ENG_SW(&skred_global_engine).cues[wave_idx] = NULL;
    }
    return 0;
}

int skred_scope_tap_set(int source, int index) {
    if (source < SKRED_SCOPE_TAP_MASTER || source > SKRED_SCOPE_TAP_INPUT) return -1;
    if (source == SKRED_SCOPE_TAP_VOICE) {
        int vmax = SK_ENG_CFG_C(&skred_global_engine).voice_max > 0 ? SK_ENG_CFG_C(&skred_global_engine).voice_max : VOICE_MAX;
        if (index < 0 || index >= vmax) return -1;
    } else if (source == SKRED_SCOPE_TAP_DELAY) {
        if (index < 0 || index >= DELAY_BUS_COUNT) return -1;
    } else if (source == SKRED_SCOPE_TAP_TRACK) {
        if (index < 1 || index > RECORD_TRACK_MAX) return -1;
    } else {
        index = 0;
    }
    atomic_store_int(&skred_global_engine.scope_tap_index, index);
    atomic_store_int(&skred_global_engine.scope_tap_source, source);
    return 0;
}

int skred_scope_tap_source(void) {
    return atomic_load_int(&skred_global_engine.scope_tap_source);
}

int skred_scope_tap_index(void) {
    return atomic_load_int(&skred_global_engine.scope_tap_index);
}

int skred_scope_tap_read(float *out_left, float *out_right, unsigned int frame_count) {
    if (frame_count == 0) return 0;
    if (frame_count > SKRED_SCOPE_TAP_RING_FRAMES) frame_count = SKRED_SCOPE_TAP_RING_FRAMES;
    uint64_t wp = atomic_load_uint64(&skred_global_engine.scope_tap_write_pos);
    unsigned int avail = (wp < (uint64_t)frame_count) ? (unsigned int)wp : frame_count;
    unsigned int pad = frame_count - avail;
    for (unsigned int i = 0; i < pad; i++) {
        if (out_left) out_left[i] = 0.0f;
        if (out_right) out_right[i] = 0.0f;
    }
    uint64_t start = wp - (uint64_t)avail;
    for (unsigned int i = 0; i < avail; i++) {
        uint32_t slot = (uint32_t)((start + i) & (SKRED_SCOPE_TAP_RING_FRAMES - 1u));
        if (out_left) out_left[pad + i] = skred_global_engine.scope_tap_ring_l[slot];
        if (out_right) out_right[pad + i] = skred_global_engine.scope_tap_ring_r[slot];
    }
    return (int)avail;
}
