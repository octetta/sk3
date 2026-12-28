#ifndef SKRED_CONTAINER_H
#define SKRED_CONTAINER_H

#include <stdint.h>
#include "synth-config.h"
#include "seq.h"
#include "ands.h"
#include "polyphony.h"

#define SK_CONTAINER_MAX 32
#define SK_CONTAINER_NAME_MAX 32
#define SK_CTR_USER_WAVE_BASE 100
#define SK_CTR_STREAM_MAX 128
#define SK_CTR_STREAM_POOL_MAX 512
#define SK_CTR_SCENE_MAX 128
#define SK_CTR_AUTO_MAX 256
#define SK_CTR_EVT_MAX 128
#define SK_CTR_EVT_POOL_MAX 256

typedef enum {
  SK_CTR_FREE = 0,
  SK_CTR_ACTIVE = 1,
  SK_CTR_UNLOADING = 2
} sk_container_state_t;

struct skode_vocab;

typedef struct {
  int id;
  uint32_t generation;
  sk_container_state_t state;
  char name[SK_CONTAINER_NAME_MAX];

  uint16_t voice_limit;
  uint16_t voice_count;
  uint16_t pattern_limit;
  uint16_t pattern_count;

  int16_t v_map[VOICE_MAX_HARD_LIMIT];
  int16_t p_map[PATTERNS_MAX];
  int16_t w_map[WAVE_TABLE_MAX];
  int16_t s_map[SK_CTR_STREAM_MAX];
  int16_t scene_map[SK_CTR_SCENE_MAX];
  int16_t auto_map[SK_CTR_AUTO_MAX];
  int16_t evt_map[SK_CTR_EVT_MAX];
  int16_t pg_map[SKRED_POLY_GROUP_MAX];
  int16_t pp_map[SKRED_POLY_POOL_MAX];
  double var_bank[ANDS_VAR_MAX];

  int active_scene;
  int pending_scene;
  int scene_stop_pending;
  int scene_loop_counter;
  uint64_t scene_apply_tick;
  int lane_pattern[SCENE_LANES];

  struct skode_vocab *vocab;

  float gain_db;
  float gain_linear;
  float rate_scale;
  int muted;
  int track_id;
} sk_container_t;

void sk_containers_init(void);
void sk_containers_free_all(void);

int sk_container_alloc(int id, int voices, int patterns, const char *name);
int sk_container_free(int id);
int sk_container_valid(int id, uint32_t gen);
const sk_container_t *sk_container_get(int id);
sk_container_t *sk_container_get_mut(int id);
int sk_container_owner_voice(int phys_v);
int sk_container_owner_pattern(int phys_p);
int sk_container_owner_wave(int phys_w);
int sk_container_owner_scene(int phys_s);

int sk_container_set_gain(int id, float gain_db);
int sk_container_set_mute(int id, int muted);
int sk_container_set_rate_scale(int id, float scale);
float sk_container_rate_scale(int id);
int sk_container_set_track(int id, int track_id);
struct skode_s;
int sk_container_load_buffer(struct skode_s *ctx, int id, int voices, int patterns,
                             const char *name, const char *text, size_t len,
                             const char *label, int verbose);
int sk_container_load_file(struct skode_s *ctx, int id, int voices, int patterns,
                           const char *name, const char *path, int verbose);
int sk_container_claim_delay(int ctr_id, int bus);
int sk_container_owner_delay(int bus);
int sk_container_stop(int id);
float sk_container_voice_gain(int phys_v);
int sk_container_state_all_patterns(int ctr_id, int state, int locked);

int sk_container_xlat_voice(int ctr_id, int virt_v);
int sk_container_xlat_pattern(int ctr_id, int virt_p);
int sk_container_xlat_wave(int ctr_id, int virt_w);
int sk_container_xlat_scene(int ctr_id, int virt_s, int allocate);
int sk_container_xlat_auto(int ctr_id, int virt_def, int allocate);
int sk_container_xlat_poly_group(int ctr_id, int virt_g, int allocate);
int sk_container_xlat_poly_pool(int ctr_id, int virt_p, int allocate);
int sk_container_owner_poly_group(int phys_g);
int sk_container_owner_poly_pool(int phys_p);
double *sk_container_var_bank(int ctr_id);
#ifndef SKODE_STREAM_T_DEFINED
#define SKODE_STREAM_T_DEFINED
typedef struct skode_stream_s {
  double *data;
  int cap;
  int len;       /* >0 for array table, -1 for virtual generator */
  int pos;
  int dir;
  int mode;
  double min;    /* for virtual generator */
  double max;    /* for virtual generator */
  double step;   /* for virtual generator */
  double val;    /* current generator value */
} skode_stream_t;
#endif
void *sk_container_stream_get(int ctr_id, int virt_s, int allocate);
struct event_program_s;
int sk_container_evt_set(int ctr_id, int virt_idx, const char *text);
int sk_container_evt_copy(int ctr_id, int virt_idx, char *dst, size_t dst_size);
const void *sk_container_evt_program_get(int ctr_id, int virt_idx);
void sk_container_evt_program_set(int ctr_id, int virt_idx, const void *prog);

typedef struct {
  void *(*vocab_create)(void);
  void (*vocab_destroy)(void *vocab);
  void (*const_clear_scope)(int id);
  void (*auto_source_clear)(uint16_t phys_id);
  void (*on_container_reset)(int id);
  void (*on_rack_change)(int id, uint64_t sample, int evt_type, double gen);
  void (*evt_free_ctr)(int id);
  void (*evt_free_all)(void);
} sk_container_studio_hooks_t;

void sk_container_studio_hooks_set(const sk_container_studio_hooks_t *hooks);
void sk_container_studio_init(void);

#endif /* SKRED_CONTAINER_H */
