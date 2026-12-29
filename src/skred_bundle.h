#ifndef SKRED_BUNDLE_H
#define SKRED_BUNDLE_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include "skred_dsp.h"
#include "skred_clock.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Precompiled Musical Machine Binary Bundle ("SKB1")
 *
 * Allows Layer 1 (libsk3_dsp) + Layer 2 (libsk3_clock) — including
 * sk3_machine_player and skred_player.wasm — to load and play compiled
 * synth setups, patterns, and scene chains without the Skode text parser.
 */

#define SKB_MAGIC_0 'S'
#define SKB_MAGIC_1 'K'
#define SKB_MAGIC_2 'B'
#define SKB_MAGIC_3 '1'
#define SKB_VERSION 1U

#define SKB_MAX_OPS_PER_STEP 64
#define SKB_TITLE_MAX 64
#define SKB_OP_GLISSANDO 240

typedef enum {
    SKB_REC_INIT_OP     = 1,
    SKB_REC_PATTERN     = 2,
    SKB_REC_SCENE       = 3,
    SKB_REC_TRANSPORT   = 4,
    SKB_REC_WAVE        = 5,
    SKB_REC_VOICE_PATCH = 6,
    SKB_REC_FX          = 7,
    SKB_REC_WAVE_I16    = 8,
    SKB_REC_VOICE_NAME  = 9,
    SKB_REC_VOICE_GRAIN = 10,
} skb_rec_type_t;

typedef struct {
    uint16_t voice;
    uint8_t enable;
    float size_ms;
    float pitch;
    float tempo;
    float jitter_ms;
} skb_voice_grain_t;

typedef struct {
    uint16_t voice;
    uint16_t wave_slot;
    uint8_t one_shot;
    uint8_t filter_mode;
    uint8_t fm_mode;
    int16_t link_voice;
    int16_t fm_mod_osc;
    int16_t am_mod_osc;
    int16_t cz_mod_osc;
    float attack;
    float decay;
    float sustain;
    float release;
    float filter_freq;
    float filter_res;
    float filter_drive;
    float fm_depth;
    float am_depth;
    float cz_depth;
    float fm_feedback;
    float pan;
    float delay_send;
    float chorus_send;
    float reverb_send;
    float amp_linear;
    float freq_hz;
    uint8_t record_track;
    uint8_t muted;
    uint8_t cz_mode;
    int32_t quantize;
    float pulse_width;
    float cz_distortion;
    float fm_adder;
    float am_adder;
    uint8_t glissando_mode;
    float glissando_time;
    float filter_env_depth;
    float freq_env_depth;
    float cz_env_depth;
    float pwm_env_depth;
    uint8_t env_lane_valid[4]; /* lanes 1..4: filter, freq, cz, pwm */
    float env_lane_a[4];
    float env_lane_d[4];
    float env_lane_s[4];
    float env_lane_r[4];
    int16_t link_midi[8];
    int16_t link_velo[8];
    int16_t link_sync[8];
    int16_t ring_osc;
} skb_voice_patch_t;

typedef struct {
    uint8_t bus;
    uint8_t coarse;
    uint8_t fine;
    uint8_t feedback;
    uint8_t mod_freq;
    uint8_t mod_depth;
    uint8_t level;
    uint8_t damping;
    uint8_t hp;
    uint8_t pingpong;
    uint8_t freeze;
    float sync_bpm;
    float sync_div;
} skb_delay_bus_t;

typedef struct {
    uint8_t chorus_on;
    uint8_t reverb_on;
    uint8_t limiter_on;
    float chorus_rate;
    float chorus_depth;
    float chorus_level;
    float chorus_feedback;
    uint8_t reverb_type;
    float reverb_level;
    float reverb_damp;
    float reverb_room;
    float limiter_ceiling_db;
    uint8_t delay_count;
    const skb_delay_bus_t *delays;
} skb_fx_t;

typedef struct {
    uint16_t voice;
    uint8_t op_id;
    float value;
} skb_op_t;

typedef struct {
    uint16_t op_count;
    const skb_op_t *ops;
} skb_step_desc_t;

typedef struct {
    uint8_t *buf;
    size_t cap;
    size_t pos;
    int overflow;
} skred_bundle_writer_t;

typedef struct skred_bundle_player skred_bundle_player_t;

void skred_bundle_writer_init(skred_bundle_writer_t *w, uint8_t *buf, size_t cap);
int skred_bundle_write_init_op(skred_bundle_writer_t *w, uint16_t voice,
                                 synth_op_id_t op_id, float value);
int skred_bundle_write_pattern(skred_bundle_writer_t *w, uint16_t pattern_id,
                                 uint16_t modulo, uint16_t length,
                                 uint8_t control_events, const char *title,
                                 const skb_step_desc_t *steps);
int skred_bundle_write_scene(skred_bundle_writer_t *w, uint16_t scene_id,
                               const int16_t patterns[SCENE_LANES],
                               uint16_t loop_count, int16_t next_scene,
                               const char *title);
int skred_bundle_write_transport(skred_bundle_writer_t *w, float bpm,
                                   float volume_db, int16_t initial_scene);
int skred_bundle_write_wave(skred_bundle_writer_t *w, uint16_t wave_slot,
                              uint8_t one_shot, uint32_t sample_rate,
                              uint32_t frame_count, const float *pcm);
int skred_bundle_write_wave_i16(skred_bundle_writer_t *w, uint16_t wave_slot,
                                  uint8_t one_shot, uint32_t sample_rate,
                                  uint32_t frame_count, const float *pcm);
int skred_bundle_write_voice_patch(skred_bundle_writer_t *w,
                                     const skb_voice_patch_t *patch);
int skred_bundle_write_fx(skred_bundle_writer_t *w, const skb_fx_t *fx);
int skred_bundle_write_voice_name(skred_bundle_writer_t *w, uint16_t voice, const char *name);
int skred_bundle_write_voice_grain(skred_bundle_writer_t *w, const skb_voice_grain_t *grain);
int skred_bundle_dump(const uint8_t *data, size_t len, FILE *out);
int skred_bundle_dump_file(const char *path, FILE *out);
int skred_bundle_decompile(const uint8_t *data, size_t len, FILE *out, const char *wave_dir);
int skred_bundle_decompile_file(const char *path, FILE *out, const char *wave_dir);
int skred_bundle_voice_configured(const skred_bundle_player_t *player, int voice);
const char *skred_bundle_voice_title(int voice);
const char *skred_bundle_voice_title_ex(const skred_bundle_player_t *player, int voice);
size_t skred_bundle_writer_size(const skred_bundle_writer_t *w);

typedef struct {
    void *user;
    int (*voice)(void *user, int virt_v);
    int (*wave)(void *user, int virt_w);
    int (*pattern)(void *user, int virt_p);
    int (*scene)(void *user, int virt_s, int allocate);
    void (*scene_now)(void *user, int virt_s);
    int skip_global_transport;
    int skip_global_fx;
} skb_remap_t;

skred_bundle_player_t *skred_bundle_player_create(skred_dsp_t *dsp);
void skred_bundle_player_destroy(skred_bundle_player_t *player);
int skred_bundle_load(skred_bundle_player_t *player, const uint8_t *data, size_t len);
int skred_bundle_load_ex(skred_bundle_player_t *player, const uint8_t *data, size_t len,
                         const skb_remap_t *remap);
int skred_bundle_inspect_counts(const uint8_t *data, size_t len,
                                int *out_voices, int *out_patterns);
void skred_bundle_exec_step(void *user, int pattern, int step,
                            const event_program_t *program);

#ifdef __cplusplus
}
#endif

#endif /* SKRED_BUNDLE_H */
