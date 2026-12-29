/*
 * @module       polyphony
 * @title        Polyphonic Voice Groups, Stealing Pools, Mono Held Stack, and Voice Graphs
 * @state        eng->poly_group[], eng->poly_pool[], SK_ENG_SV(eng)
 * @thread       Control / MIDI / Sequencer thread
 * @invariants   Group cloning remaps intra-group modulation/link indices relative to dest_base
 *               while leaving external modulation sources intact.
 */
#include "polyphony.h"

#include <float.h>
#include <limits.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "skode.h"
#include "automation-runtime.h"
#include "synth.h"
#include "synth-config.h"
#include "synth-state.h"

enum {
  POLY_INSTANCE_FREE = 0,
  POLY_INSTANCE_HELD = 1,
  POLY_INSTANCE_RELEASING = 2,
};


/* Sized for a status line for every hard-limit instance and a complete
   machine graph containing every possible per-voice relationship. */
static char poly_status[131072];
static char graph_status[262144];

static void release_instance(skred_engine_t *eng, poly_pool_t *pool, int index, uint64_t now);

static int poly_voice_valid(const skred_engine_t *eng, int voice) {
  return voice >= 0 && voice < SK_ENG_CFG_C(eng).voice_max;
}

static int poly_int_valid(int value, int limit) {
  return value >= 0 && value < limit;
}

static int poly_key_in_range(int key) {
  return key >= -16777216 && key <= 16777216;
}

static int poly_note_key_valid(int key) {
  return poly_key_in_range(key) && key != -1;
}

static void append_text(char *out, size_t size, size_t *used,
    const char *format, ...) {
  if (!out || !used || *used >= size) return;
  va_list ap;
  va_start(ap, format);
  int written = vsnprintf(out + *used, size - *used, format, ap);
  va_end(ap);
  if (written < 0) return;
  if ((size_t)written >= size - *used) *used = size;
  else *used += (size_t)written;
}

void skred_poly_reset_ctx(skred_engine_t *eng) {
  if (!eng) eng = synth_active_get();
  memset(eng->poly_group, 0, sizeof(eng->poly_group));
  memset(eng->poly_pool, 0, sizeof(eng->poly_pool));
  for (int p = 0; p < SKRED_POLY_POOL_MAX; p++)
    eng->poly_pool[p].mono_active_key = INT_MIN;
}

static int remap_voice(int voice, const poly_group_t *group, int dest_base) {
  if (!group || voice < group->source ||
      voice >= group->source + group->width) return voice;
  return dest_base + (voice - group->source);
}

static float remap_link(float link, const poly_group_t *group, int dest_base) {
  int voice = (int)link;
  if (link < 0 || (float)voice != link) return link;
  return (float)remap_voice(voice, group, dest_base);
}

static void remap_dependencies(skred_engine_t *eng, int voice, const poly_group_t *group,
    int dest_base) {
  for (int i = 0; i < SYNTH_VOICE_LINKS_MAX; i++) {
    SK_ENG_SV(eng).link_midi[i][voice] = remap_link(SK_ENG_SV(eng).link_midi[i][voice], group, dest_base);
    SK_ENG_SV(eng).link_velo[i][voice] = remap_link(SK_ENG_SV(eng).link_velo[i][voice], group, dest_base);
    SK_ENG_SV(eng).link_sync[i][voice] = remap_link(SK_ENG_SV(eng).link_sync[i][voice], group, dest_base);
  }
  if (SK_ENG_SV(eng).amp_mod_osc[voice] >= 0)
    SK_ENG_SV(eng).amp_mod_osc[voice] = remap_voice(SK_ENG_SV(eng).amp_mod_osc[voice], group, dest_base);
  if (SK_ENG_SV(eng).freq_mod_osc[voice] >= 0)
    SK_ENG_SV(eng).freq_mod_osc[voice] = remap_voice(SK_ENG_SV(eng).freq_mod_osc[voice], group, dest_base);
  if (SK_ENG_SV(eng).cz_mod_osc[voice] >= 0)
    SK_ENG_SV(eng).cz_mod_osc[voice] = remap_voice(SK_ENG_SV(eng).cz_mod_osc[voice], group, dest_base);
  if (SK_ENG_SV(eng).ring_osc[voice] >= 0)
    SK_ENG_SV(eng).ring_osc[voice] = remap_voice(SK_ENG_SV(eng).ring_osc[voice], group, dest_base);
  if (SK_ENG_SV(eng).pwm_mod_osc[voice] >= 0)
    SK_ENG_SV(eng).pwm_mod_osc[voice] = remap_voice(SK_ENG_SV(eng).pwm_mod_osc[voice], group, dest_base);
}

static int clone_voice(skred_engine_t *eng, const poly_group_t *group, int source, int dest,
    int dest_base) {
  if (!group || !poly_voice_valid(eng, source) || !poly_voice_valid(eng, dest)) return -1;
  float delay_send = SK_ENG_SV(eng).delay_send[dest];
  int control_events = SK_ENG_SV(eng).control_events[dest];
  int track = synth_record_track_get_ctx(eng, dest);
  if (source != dest) {
    /* voice_copy_ctx(eng, ) intentionally leaves a destination override in place when
       the source uses its wave defaults. Clear those two sticky settings so a
       pool instance is an exact copy of the prototype. */
    if (0) printf("# clone voice %d -> %d: wave=%d\n", source, dest, SK_ENG_SV(eng).wave_table_index[source]); voice_wave_range_reset_ctx(eng, dest);
    voice_loop_points_reset_ctx(eng, dest);
    if (voice_copy_ctx(eng, source, dest) != 0) return -1;
  }
  SK_ENG_SV(eng).one_shot[dest] = SK_ENG_SV(eng).one_shot[source];
  SK_ENG_SV(eng).interpolate[dest] = SK_ENG_SV(eng).interpolate[source];
  SK_ENG_SV(eng).disconnect[dest] = SK_ENG_SV(eng).disconnect[source];
  SK_ENG_SV(eng).phase_reset[dest] = SK_ENG_SV(eng).phase_reset[source];
  sk3_env_copy_lane_ctx(eng, dest, source, 0);
  SK_ENG_SV(eng).amp_envelope_mode[dest] = SK_ENG_SV(eng).amp_envelope_mode[source];
  memcpy(SK_ENG_SV(eng).text[dest], SK_ENG_SV(eng).text[source], sizeof(SK_ENG_SV(eng).text[dest]));
  SK_ENG_SV(eng).use_filter_envelope[dest] = SK_ENG_SV(eng).use_filter_envelope[source];
  SK_ENG_SV(eng).filter_env_depth[dest] = SK_ENG_SV(eng).filter_env_depth[source];
  sk3_env_copy_lane_ctx(eng, dest, source, 1);
  SK_ENG_SV(eng).use_cz_envelope[dest] = SK_ENG_SV(eng).use_cz_envelope[source];
  SK_ENG_SV(eng).cz_env_depth[dest] = SK_ENG_SV(eng).cz_env_depth[source];
  sk3_env_copy_lane_ctx(eng, dest, source, 3);
  SK_ENG_SV(eng).use_freq_envelope[dest] = SK_ENG_SV(eng).use_freq_envelope[source];
  SK_ENG_SV(eng).freq_env_depth[dest] = SK_ENG_SV(eng).freq_env_depth[source];
  sk3_env_copy_lane_ctx(eng, dest, source, 2);
  SK_ENG_SV(eng).pulse_width[dest] = SK_ENG_SV(eng).pulse_width[source];
  SK_ENG_SV(eng).pwm_mod_osc[dest] = SK_ENG_SV(eng).pwm_mod_osc[source];
  SK_ENG_SV(eng).pwm_mod_depth[dest] = SK_ENG_SV(eng).pwm_mod_depth[source];
  SK_ENG_SV(eng).use_pwm_envelope[dest] = SK_ENG_SV(eng).use_pwm_envelope[source];
  SK_ENG_SV(eng).pwm_env_depth[dest] = SK_ENG_SV(eng).pwm_env_depth[source];
  sk3_env_copy_lane_ctx(eng, dest, source, 4);
  for (int l = 5; l < AUTO_LANES_PER_VOICE; l++) {
    sk3_env_copy_lane_ctx(eng, dest, source, l);
  }
  SK_ENG_SV(eng).freq_mod_mode[dest] = SK_ENG_SV(eng).freq_mod_mode[source];
  SK_ENG_SV(eng).smoother_enable[dest] = SK_ENG_SV(eng).smoother_enable[source];
  SK_ENG_SV(eng).smoother_smoothing[dest] = SK_ENG_SV(eng).smoother_smoothing[source];
  SK_ENG_SV(eng).smoother_gain[dest] = SK_ENG_SV(eng).amp[dest];
  /* Glide enable/time are configuration; phase, target and speed belong to
     the currently sounding note and must start clean in a new instance. */
  SK_ENG_SV(eng).glissando_enable[dest] = SK_ENG_SV(eng).glissando_enable[source];
  SK_ENG_SV(eng).glissando_mode[dest] = SK_ENG_SV(eng).glissando_mode[source];
  SK_ENG_SV(eng).glissando_delta[dest] = SK_ENG_SV(eng).glissando_delta[source];
  SK_ENG_SV(eng).glissando_time[dest] = SK_ENG_SV(eng).glissando_time[source];
  SK_ENG_SV(eng).phase_inc[dest] = osc_get_phase_inc(eng, dest, SK_ENG_SV(eng).freq[dest]);
  SK_ENG_SV(eng).glissando_target[dest] = SK_ENG_SV(eng).phase_inc[dest];
  SK_ENG_SV(eng).glissando_speed[dest] = 1.0f;
  SK_ENG_SV(eng).delay_send[dest] = delay_send;
  voice_control_events_set_ctx(eng, dest, control_events);
  synth_record_track_set(dest, track);
  SK_ENG_SV(eng).pingpong_reverse[dest] = 0;
  SK_ENG_SV(eng).loop_bounded[dest] = 0;
  SK_ENG_SV(eng).loop_remaining[dest] = 0;
  SK_ENG_SV(eng).loop_active[dest] = 0;
  SK_ENG_SV(eng).loop_stop_requested[dest] = 0;
  SK_ENG_SV(eng).loop_release_tail[dest] = 0;
  SK_ENG_SV(eng).loop_ended[dest] = 0;
  SK_ENG_SV(eng).finished[dest] = 0;
  SK_ENG_SV(eng).sample[dest] = 0;
  osc_reclassify(eng, dest);
  SK_ENG_SV(eng).sample_hold[dest] = 0;
  SK_ENG_SV(eng).sample_hold_count[dest] = 0;
  remap_dependencies(eng, dest, group, dest_base);
  return 0;
}

static int clone_instance(skred_engine_t *eng, const poly_group_t *group, int dest_base) {
  if (!group || !group->valid || !poly_voice_valid(eng, dest_base) ||
      dest_base + group->width > SK_ENG_CFG_C(eng).voice_max) return -1;
  for (int i = 0; i < group->width; i++) {
    if (clone_voice(eng, group, group->source + i, dest_base + i, dest_base) != 0)
      return -1;
  }
  return 0;
}

int skred_poly_group_set_ctx(skred_engine_t *eng, int group, int source, int width, int root_offset) {
  if (!eng) eng = synth_active_get();
  if (!poly_int_valid(group, SKRED_POLY_GROUP_MAX) ||
      !poly_voice_valid(eng, source) || width < 1 ||
      width > SKRED_POLY_GROUP_VOICE_MAX ||
      source + width > SK_ENG_CFG_C(eng).voice_max ||
      root_offset < 0 || root_offset >= width) return -1;
  if (eng->poly_group[group].valid &&
      (eng->poly_group[group].source != source || eng->poly_group[group].width != width ||
       eng->poly_group[group].root_offset != root_offset)) {
    for (int p = 0; p < SKRED_POLY_POOL_MAX; p++)
      if (eng->poly_pool[p].valid && eng->poly_pool[p].group == group) return -1;
  }
  eng->poly_group[group].valid = 1;
  eng->poly_group[group].source = source;
  eng->poly_group[group].width = width;
  eng->poly_group[group].root_offset = root_offset;
  eng->poly_group[group].generation++;
  return 0;
}

static int pool_layout_valid(const skred_engine_t *eng, const poly_group_t *group, int base, int count) {
  if (!group || !group->valid || count < 1 || count > VOICE_MAX_HARD_LIMIT)
    return 0;
  if (!poly_voice_valid(eng, base) || base + count * group->width > SK_ENG_CFG_C(eng).voice_max)
    return 0;
  int source_end = group->source + group->width;
  int dest_end = base + count * group->width;
  int overlaps = base < source_end && group->source < dest_end;
  return !overlaps || base == group->source;
}

static int policy_valid(int policy) {
  return policy >= SKRED_POLY_STEAL_RELEASE_OLDEST &&
    policy <= SKRED_POLY_STEAL_NONE;
}

int skred_poly_pool_set_ctx(skred_engine_t *eng, int pool, int group, int base, int count, int policy) {
  if (!eng) eng = synth_active_get();
  if (!poly_int_valid(pool, SKRED_POLY_POOL_MAX) ||
      !poly_int_valid(group, SKRED_POLY_GROUP_MAX) ||
      !policy_valid(policy) || !pool_layout_valid(eng, &eng->poly_group[group], base, count))
    return -1;
  int end = base + count * eng->poly_group[group].width;
  for (int p = 0; p < SKRED_POLY_POOL_MAX; p++) {
    if (p == pool || !eng->poly_pool[p].valid) continue;
    poly_group_t *other_group = &eng->poly_group[eng->poly_pool[p].group];
    int other_end = eng->poly_pool[p].base + eng->poly_pool[p].count * other_group->width;
    if (base < other_end && eng->poly_pool[p].base < end) return -1;
  }
  if (eng->poly_pool[pool].valid) {
    uint64_t now = SAMPLE_COUNT_GET();
    for (int i = 0; i < eng->poly_pool[pool].count; i++)
      if (eng->poly_pool[pool].instance[i].state != POLY_INSTANCE_FREE)
        release_instance(eng, &eng->poly_pool[pool], i, now);
  }
  poly_pool_t fresh;
  memset(&fresh, 0, sizeof(fresh));
  fresh.valid = 1;
  fresh.group = group;
  fresh.base = base;
  fresh.count = count;
  fresh.policy = policy;
  fresh.mode = SKRED_POLY_MODE_POLY;
  fresh.priority = SKRED_POLY_PRIORITY_LAST;
  fresh.articulation = SKRED_POLY_ARTICULATION_RETRIGGER;
  fresh.mono_active_key = INT_MIN;
  for (int i = 0; i < count; i++) {
    int dest = base + i * eng->poly_group[group].width;
    if (clone_instance(eng, &eng->poly_group[group], dest) != 0) return -1;
  }
  eng->poly_pool[pool] = fresh;
  return 0;
}

static int group_instance_inactive(const skred_engine_t *eng, const poly_group_t *group, int base) {
  if (!group || !group->valid) return 1;
  for (int i = 0; i < group->width; i++) {
    int voice = base + i;
    if (poly_voice_valid(eng, voice) && (auto_voice_has_active_lanes(voice) || !SK_ENG_SV_C(eng).finished[voice])) return 0;
  }
  return 1;
}

static void pool_reap(const skred_engine_t *eng, poly_pool_t *pool) {
  if (!pool || !pool->valid) return;
  const poly_group_t *group = &eng->poly_group[pool->group];
  for (int i = 0; i < pool->count; i++) {
    if (pool->instance[i].state == POLY_INSTANCE_RELEASING &&
        group_instance_inactive(eng, group, pool->base + i * group->width)) {
      memset(&pool->instance[i], 0, sizeof(pool->instance[i]));
    }
  }
}

int skred_poly_pool_refresh_ctx(skred_engine_t *eng, int pool) {
  if (!eng) eng = synth_active_get();
  if (!poly_int_valid(pool, SKRED_POLY_POOL_MAX) || !eng->poly_pool[pool].valid)
    return -1;
  poly_pool_t *p = &eng->poly_pool[pool];
  poly_group_t *group = &eng->poly_group[p->group];
  pool_reap(eng, p);
  for (int i = 0; i < p->count; i++) {
    if (p->instance[i].state == POLY_INSTANCE_FREE &&
        clone_instance(eng, group, p->base + i * group->width) != 0) return -1;
  }
  return 0;
}

int skred_poly_group_refresh_ctx(skred_engine_t *eng, int group) {
  if (!eng) eng = synth_active_get();
  if (!poly_int_valid(group, SKRED_POLY_GROUP_MAX) || !eng->poly_group[group].valid)
    return -1;
  eng->poly_group[group].generation++;
  for (int p = 0; p < SKRED_POLY_POOL_MAX; p++) {
    if (eng->poly_pool[p].valid && eng->poly_pool[p].group == group &&
        skred_poly_pool_refresh_ctx(eng, p) != 0) return -1;
  }
  return 0;
}

static void release_instance(skred_engine_t *eng, poly_pool_t *pool, int index, uint64_t now) {
  if (!pool || index < 0 || index >= pool->count) return;
  const poly_group_t *group = &eng->poly_group[pool->group];
  int root = pool->base + index * group->width + group->root_offset;
  skode_envelope_velocity(root, 0, now);
  for (int i = 0; i < SYNTH_VOICE_LINKS_MAX; i++) {
    if (SK_ENG_SV(eng).link_velo[i][root] >= 0) skode_envelope_velocity(SK_ENG_SV(eng).link_velo[i][root], 0, now);
  }
  pool->instance[index].state = POLY_INSTANCE_RELEASING;
  pool->instance[index].released = now;
}

static void pitch_instance(const skred_engine_t *eng, poly_pool_t *pool, int index, float note,
    float cents) {
  const poly_group_t *group = &eng->poly_group[pool->group];
  int root = pool->base + index * group->width + group->root_offset;
  skode_midi_note(root, note, cents + pool->bend_cents);
}

static void gate_instance(const skred_engine_t *eng, poly_pool_t *pool, int index, float velocity,
    uint64_t now) {
  const poly_group_t *group = &eng->poly_group[pool->group];
  int root = pool->base + index * group->width + group->root_offset;
  skode_envelope_velocity(root, velocity, now);
  for (int i = 0; i < SYNTH_VOICE_LINKS_MAX; i++) {
    if (SK_ENG_SV_C(eng).link_velo[i][root] >= 0) skode_envelope_velocity(SK_ENG_SV_C(eng).link_velo[i][root], velocity, now);
  }
}

static int find_instance_key(poly_pool_t *pool, int key) {
  if (!pool) return -1;
  for (int i = 0; i < pool->count; i++)
    if (pool->instance[i].state != POLY_INSTANCE_FREE &&
        pool->instance[i].key == key) return i;
  return -1;
}

static float instance_level(const skred_engine_t *eng, poly_pool_t *pool, int index) {
  const poly_group_t *group = &eng->poly_group[pool->group];
  float level = 0;
  for (int i = 0; i < group->width; i++) {
    float value = SK_ENG_SV_C(eng).amp_env_val ? fabsf(SK_ENG_SV_C(eng).amp_env_val[pool->base + index * group->width + i]) : 0.0f;
    if (value > level) level = value;
  }
  return level;
}

static int choose_instance(const skred_engine_t *eng, poly_pool_t *pool) {
  pool_reap(eng, pool);
  for (int i = 0; i < pool->count; i++)
    if (pool->instance[i].state == POLY_INSTANCE_FREE) return i;
  if (pool->policy == SKRED_POLY_STEAL_NONE) return -1;
  if (pool->policy == SKRED_POLY_STEAL_ROUND_ROBIN) {
    int selected = pool->round_robin++ % pool->count;
    return selected;
  }
  int selected = -1;
  uint64_t oldest = UINT64_MAX;
  float quietest = FLT_MAX;
  if (pool->policy == SKRED_POLY_STEAL_RELEASE_OLDEST) {
    for (int i = 0; i < pool->count; i++) {
      if (pool->instance[i].state == POLY_INSTANCE_RELEASING &&
          pool->instance[i].released < oldest) {
        oldest = pool->instance[i].released;
        selected = i;
      }
    }
    if (selected >= 0) return selected;
  }
  for (int i = 0; i < pool->count; i++) {
    if (pool->policy == SKRED_POLY_STEAL_QUIETEST) {
      float level = instance_level(eng, pool, i);
      if (level < quietest) {
        quietest = level;
        selected = i;
      }
    } else if (pool->instance[i].started < oldest) {
      oldest = pool->instance[i].started;
      selected = i;
    }
  }
  return selected;
}

static int held_find(poly_pool_t *pool, int key) {
  for (int i = 0; i < SKRED_POLY_HELD_MAX; i++)
    if (pool->held[i].used && pool->held[i].key == key) return i;
  return -1;
}

static int held_select(poly_pool_t *pool) {
  int selected = -1;
  for (int i = 0; i < SKRED_POLY_HELD_MAX; i++) {
    if (!pool->held[i].used) continue;
    if (selected < 0) {
      selected = i;
      continue;
    }
    poly_held_t *a = &pool->held[i];
    poly_held_t *b = &pool->held[selected];
    if ((pool->priority == SKRED_POLY_PRIORITY_LAST && a->order > b->order) ||
        (pool->priority == SKRED_POLY_PRIORITY_FIRST && a->order < b->order) ||
        (pool->priority == SKRED_POLY_PRIORITY_HIGH && a->note > b->note) ||
        (pool->priority == SKRED_POLY_PRIORITY_LOW && a->note < b->note))
      selected = i;
  }
  return selected;
}

static int mono_note(skred_engine_t *eng, poly_pool_t *pool, int key, float note, float velocity,
    float cents, uint64_t now) {
  int held = held_find(pool, key);
  int new_key = held < 0;
  if (held < 0) {
    for (int i = 0; i < SKRED_POLY_HELD_MAX; i++) {
      if (!pool->held[i].used) { held = i; break; }
    }
  }
  if (held < 0) return -1;
  int was_empty = held_select(pool) < 0;
  pool->held[held].used = 1;
  pool->held[held].key = key;
  pool->held[held].note = note;
  pool->held[held].cents = cents;
  pool->held[held].velocity = velocity;
  if (new_key) pool->held[held].bend_cents = 0;
  pool->held[held].order = ++pool->order;
  int active = held_select(pool);
  if (active < 0) return -1;
  poly_held_t *current = &pool->held[active];
  int changed = pool->mono_active_key != current->key;
  pool->mono_active_key = current->key;
  pitch_instance(eng, pool, 0, current->note,
    current->cents + current->bend_cents);
  if (was_empty || (changed && pool->articulation == SKRED_POLY_ARTICULATION_RETRIGGER))
    gate_instance(eng, pool, 0, current->velocity, now);
  poly_instance_t *instance = &pool->instance[0];
  instance->state = POLY_INSTANCE_HELD;
  instance->key = current->key;
  instance->note = current->note;
  instance->cents = current->cents;
  instance->velocity = current->velocity;
  instance->started = now;
  instance->generation++;
  return 0;
}

int skred_poly_note_ctx(skred_engine_t *eng, int pool_index, int key, float note, float velocity,
    float cents) {
  if (!eng) eng = synth_active_get();
  if (!poly_int_valid(pool_index, SKRED_POLY_POOL_MAX) ||
      !eng->poly_pool[pool_index].valid || !poly_note_key_valid(key) ||
      !isfinite(note) || note < 0 || note > 127 || !isfinite(velocity) ||
      velocity <= 0 || !isfinite(cents)) return -1;
  if (velocity > 1.0f) velocity = 1.0f;
  poly_pool_t *pool = &eng->poly_pool[pool_index];
  uint64_t now = SAMPLE_COUNT_GET();
  if (pool->mode == SKRED_POLY_MODE_MONO)
    return mono_note(eng, pool, key, note, velocity, cents, now);
  if (pool->mode != SKRED_POLY_MODE_POLY) return -1;
  int index = find_instance_key(pool, key);
  if (index < 0) index = choose_instance(eng, pool);
  if (index < 0) return 1;
  if (pool->instance[index].state != POLY_INSTANCE_FREE)
    release_instance(eng, pool, index, now);
  pitch_instance(eng, pool, index, note, cents);
  gate_instance(eng, pool, index, velocity, now);
  poly_instance_t *instance = &pool->instance[index];
  instance->state = POLY_INSTANCE_HELD;
  instance->key = key;
  instance->note = note;
  instance->cents = cents;
  instance->velocity = velocity;
  instance->bend_cents = 0;
  instance->started = now;
  instance->generation++;
  return 0;
}

static int mono_release(skred_engine_t *eng, poly_pool_t *pool, int key, uint64_t now) {
  int held = held_find(pool, key);
  if (held < 0) return 0;
  int was_active = pool->mono_active_key == key;
  memset(&pool->held[held], 0, sizeof(pool->held[held]));
  if (!was_active) return 0;
  int active = held_select(pool);
  if (active < 0) {
    release_instance(eng, pool, 0, now);
    pool->mono_active_key = INT_MIN;
    return 0;
  }
  poly_held_t *current = &pool->held[active];
  pool->mono_active_key = current->key;
  pitch_instance(eng, pool, 0, current->note,
    current->cents + current->bend_cents);
  if (pool->articulation == SKRED_POLY_ARTICULATION_RETRIGGER)
    gate_instance(eng, pool, 0, current->velocity, now);
  pool->instance[0].key = current->key;
  pool->instance[0].note = current->note;
  pool->instance[0].cents = current->cents;
  pool->instance[0].velocity = current->velocity;
  return 0;
}

int skred_poly_release_ctx(skred_engine_t *eng, int pool_index, int key, float release_velocity) {
  if (!eng) eng = synth_active_get();
  (void)release_velocity;
  if (!poly_int_valid(pool_index, SKRED_POLY_POOL_MAX) ||
      !eng->poly_pool[pool_index].valid || !poly_note_key_valid(key)) return -1;
  poly_pool_t *pool = &eng->poly_pool[pool_index];
  uint64_t now = SAMPLE_COUNT_GET();
  if (pool->mode == SKRED_POLY_MODE_MONO) return mono_release(eng, pool, key, now);
  int index = find_instance_key(pool, key);
  if (index < 0) return 0;
  release_instance(eng, pool, index, now);
  return 0;
}

int skred_poly_bend_ctx(skred_engine_t *eng, int pool_index, int key, float semitones, float cents) {
  if (!eng) eng = synth_active_get();
  if (!poly_int_valid(pool_index, SKRED_POLY_POOL_MAX) ||
      !eng->poly_pool[pool_index].valid || !poly_key_in_range(key) ||
      !isfinite(semitones) || !isfinite(cents)) return -1;
  poly_pool_t *pool = &eng->poly_pool[pool_index];
  float bend = semitones * 100.0f + cents;
  if (key == -1) {
    pool->bend_cents = bend;
    for (int i = 0; i < pool->count; i++) {
      if (pool->instance[i].state == POLY_INSTANCE_HELD)
        pitch_instance(eng, pool, i, pool->instance[i].note,
          pool->instance[i].cents + pool->instance[i].bend_cents);
    }
    return 0;
  }
  if (pool->mode == SKRED_POLY_MODE_MONO) {
    int held = held_find(pool, key);
    if (held < 0) return -1;
    pool->held[held].bend_cents = bend;
    if (pool->mono_active_key == key)
      skode_midi_note(pool->base + eng->poly_group[pool->group].root_offset,
        pool->held[held].note,
        pool->held[held].cents + bend + pool->bend_cents);
    return 0;
  }
  int index = find_instance_key(pool, key);
  if (index < 0) return -1;
  const poly_group_t *group = &eng->poly_group[pool->group];
  int root = pool->base + index * group->width + group->root_offset;
  pool->instance[index].bend_cents = bend;
  skode_midi_note(root, pool->instance[index].note,
    pool->instance[index].cents + bend + pool->bend_cents);
  return 0;
}

int skred_poly_pool_mode_ctx(skred_engine_t *eng, int pool_index, int mode, int priority,
    int articulation) {
  if (!eng) eng = synth_active_get();
  if (!poly_int_valid(pool_index, SKRED_POLY_POOL_MAX) ||
      !eng->poly_pool[pool_index].valid || mode < SKRED_POLY_MODE_POLY ||
      mode > SKRED_POLY_MODE_MONO || priority < SKRED_POLY_PRIORITY_LAST ||
      priority > SKRED_POLY_PRIORITY_FIRST ||
      articulation < SKRED_POLY_ARTICULATION_RETRIGGER ||
      articulation > SKRED_POLY_ARTICULATION_LEGATO) return -1;
  poly_pool_t *pool = &eng->poly_pool[pool_index];
  uint64_t now = SAMPLE_COUNT_GET();
  for (int i = 0; i < pool->count; i++)
    if (pool->instance[i].state != POLY_INSTANCE_FREE)
      release_instance(eng, pool, i, now);
  memset(pool->held, 0, sizeof(pool->held));
  pool->mono_active_key = INT_MIN;
  pool->mode = mode;
  pool->priority = priority;
  pool->articulation = articulation;
  return 0;
}

static const char *policy_name(int policy) {
  static const char *name[] = {
    "release-oldest", "oldest", "round-robin", "quietest", "no-steal"
  };
  return policy_valid(policy) ? name[policy] : "invalid";
}

const char *skred_poly_group_status_ctx(const skred_engine_t *eng, int requested) {
  if (!eng) eng = synth_active_get();
  size_t used = 0;
  poly_status[0] = '\0';
  for (int g = 0; g < SKRED_POLY_GROUP_MAX; g++) {
    if (requested >= 0 && g != requested) continue;
    if (!eng->poly_group[g].valid) continue;
    append_text(poly_status, sizeof(poly_status), &used,
      "/pg %d,%d,%d,%d # generation %u root v%d\n", g,
      eng->poly_group[g].source, eng->poly_group[g].width, eng->poly_group[g].root_offset,
      eng->poly_group[g].generation,
      eng->poly_group[g].source + eng->poly_group[g].root_offset);
  }
  if (used == 0) append_text(poly_status, sizeof(poly_status), &used,
    "# no voice groups\n");
  return poly_status;
}

const char *skred_poly_pool_status_ctx(skred_engine_t *eng, int requested) {
  if (!eng) eng = synth_active_get();
  size_t used = 0;
  poly_status[0] = '\0';
  for (int p = 0; p < SKRED_POLY_POOL_MAX; p++) {
    if (requested >= 0 && p != requested) continue;
    if (!eng->poly_pool[p].valid) continue;
    pool_reap(eng, &eng->poly_pool[p]);
    append_text(poly_status, sizeof(poly_status), &used,
      "/pp %d,%d,%d,%d,%d # policy %s\n"
      "/pm %d,%d,%d,%d # mode %s\n",
      p, eng->poly_pool[p].group, eng->poly_pool[p].base, eng->poly_pool[p].count,
      eng->poly_pool[p].policy, policy_name(eng->poly_pool[p].policy), p,
      eng->poly_pool[p].mode, eng->poly_pool[p].priority,
      eng->poly_pool[p].articulation,
      eng->poly_pool[p].mode == SKRED_POLY_MODE_MONO ? "mono" : "poly");
    for (int i = 0; i < eng->poly_pool[p].count; i++) {
      const poly_instance_t *instance = &eng->poly_pool[p].instance[i];
      const char *state = instance->state == POLY_INSTANCE_HELD ? "held" :
        instance->state == POLY_INSTANCE_RELEASING ? "releasing" : "free";
      append_text(poly_status, sizeof(poly_status), &used,
        "#   instance %d root v%d state %s", i,
        eng->poly_pool[p].base + i * eng->poly_group[eng->poly_pool[p].group].width +
          eng->poly_group[eng->poly_pool[p].group].root_offset, state);
      if (instance->state != POLY_INSTANCE_FREE)
        append_text(poly_status, sizeof(poly_status), &used,
          " key %d note %g velocity %g", instance->key, instance->note,
          instance->velocity);
      append_text(poly_status, sizeof(poly_status), &used, "\n");
    }
  }
  if (used == 0) append_text(poly_status, sizeof(poly_status), &used,
    "# no voice pools\n");
  return poly_status;
}

typedef struct {
  int to;
  int type;
  const char *name;
} graph_edge_t;

static int graph_add(const skred_engine_t *eng, graph_edge_t *edge, int count, int max, int to,
    int type, const char *name) {
  if (to < 0 || !poly_voice_valid(eng, to) || count >= max) return count;
  edge[count].to = to;
  edge[count].type = type;
  edge[count].name = name;
  return count + 1;
}

static int graph_edges(const skred_engine_t *eng, int voice, graph_edge_t *edge, int max) {
  int count = 0;
  for (int i = 0; i < SYNTH_VOICE_LINKS_MAX; i++)
    count = graph_add(eng, edge, count, max, (int)SK_ENG_SV_C(eng).link_midi[i][voice],
      SKRED_VOICE_EDGE_PITCH, "pitch");
  for (int i = 0; i < SYNTH_VOICE_LINKS_MAX; i++)
    count = graph_add(eng, edge, count, max, (int)SK_ENG_SV_C(eng).link_velo[i][voice],
      SKRED_VOICE_EDGE_GATE, "gate");
  count = graph_add(eng, edge, count, max, SK_ENG_SV_C(eng).amp_mod_osc[voice],
    SKRED_VOICE_EDGE_AMP_MOD, "amp-mod");
  count = graph_add(eng, edge, count, max, SK_ENG_SV_C(eng).freq_mod_osc[voice],
    SKRED_VOICE_EDGE_FREQ_MOD, "freq-mod");
  if (SK_ENG_SV_C(eng).cz_mode[voice] != 0 && SK_ENG_SV_C(eng).cz_mod_depth[voice] != 0.0f)
    count = graph_add(eng, edge, count, max, SK_ENG_SV_C(eng).cz_mod_osc[voice],
      SKRED_VOICE_EDGE_PHASE_MOD, "phase-mod");
  count = graph_add(eng, edge, count, max, SK_ENG_SV_C(eng).ring_osc[voice],
    SKRED_VOICE_EDGE_RING_MOD, "ring-mod");
  for (int i = 0; i < SYNTH_VOICE_LINKS_MAX; i++)
    count = graph_add(eng, edge, count, max, (int)SK_ENG_SV_C(eng).link_sync[i][voice],
      SKRED_VOICE_EDGE_HARD_SYNC, "hard-sync");
  return count;
}

static void graph_ascii_walk(const skred_engine_t *eng, int voice, int level, int depth,
    unsigned char *seen, size_t *used) {
  if (level >= depth) return;
  graph_edge_t edge[24];
  int count = graph_edges(eng, voice, edge, 24);
  for (int i = 0; i < count; i++) {
    for (int n = 0; n < level; n++)
      append_text(graph_status, sizeof(graph_status), used, "|  ");
    append_text(graph_status, sizeof(graph_status), used, "%s- %s -> v%d%s\n",
      i == count - 1 ? "`" : "|", edge[i].name, edge[i].to,
      seen[edge[i].to] ? " (seen)" : "");
    if (!seen[edge[i].to]) {
      seen[edge[i].to] = 1;
      graph_ascii_walk(eng, edge[i].to, level + 1, depth, seen, used);
    }
  }
}

static void graph_machine_walk(const skred_engine_t *eng, int voice, int level, int depth,
    unsigned char *seen, size_t *used) {
  if (level >= depth) return;
  graph_edge_t edge[24];
  int count = graph_edges(eng, voice, edge, 24);
  for (int i = 0; i < count; i++) {
    append_text(graph_status, sizeof(graph_status), used,
      "edge %d %d %d %s\n", voice, edge[i].to, edge[i].type,
      edge[i].name);
    if (!seen[edge[i].to]) {
      seen[edge[i].to] = 1;
      append_text(graph_status, sizeof(graph_status), used,
        "node %d\n", edge[i].to);
      graph_machine_walk(eng, edge[i].to, level + 1, depth, seen, used);
    }
  }
}

const char *skred_voice_graph_ctx(const skred_engine_t *eng, int voice, int format, int depth) {
  if (!eng) eng = synth_active_get();
  graph_status[0] = '\0';
  if (!poly_voice_valid(eng, voice) || (format != 0 && format != 1)) {
    snprintf(graph_status, sizeof(graph_status), "# invalid voice graph request\n");
    return graph_status;
  }
  if (depth <= 0 || depth > SK_ENG_CFG_C(eng).voice_max) depth = SK_ENG_CFG_C(eng).voice_max;
  unsigned char seen[VOICE_MAX_HARD_LIMIT] = {0};
  seen[voice] = 1;
  size_t used = 0;
  if (format == 0) {
    append_text(graph_status, sizeof(graph_status), &used, "voice v%d\n", voice);
    graph_ascii_walk(eng, voice, 0, depth, seen, &used);
  } else {
    append_text(graph_status, sizeof(graph_status), &used,
      "skred-voice-graph 1\nroot %d\nnode %d\n", voice, voice);
    graph_machine_walk(eng, voice, 0, depth, seen, &used);
    append_text(graph_status, sizeof(graph_status), &used, "end\n");
  }
  return graph_status;
}

int skred_poly_voice_pool_ctx(const skred_engine_t *eng, int voice, int *out_pool, int *out_instance) {
  if (!eng) eng = synth_active_get();
  if (!poly_voice_valid(eng, voice)) return -1;
  for (int p = 0; p < SKRED_POLY_POOL_MAX; p++) {
    if (!eng->poly_pool[p].valid) continue;
    int g = eng->poly_pool[p].group;
    int width = (eng->poly_group[g].valid && eng->poly_group[g].width > 0) ? eng->poly_group[g].width : 1;
    int base = eng->poly_pool[p].base;
    int count = eng->poly_pool[p].count;
    int end = base + count * width;
    if (voice >= base && voice < end) {
      if (out_pool) *out_pool = p;
      if (out_instance) *out_instance = (voice - base) / width;
      return p;
    }
  }
  return -1;
}

int skred_poly_voice_group_ctx(const skred_engine_t *eng, int voice, int *out_group) {
  if (!eng) eng = synth_active_get();
  if (!poly_voice_valid(eng, voice)) return -1;
  for (int g = 0; g < SKRED_POLY_GROUP_MAX; g++) {
    if (!eng->poly_group[g].valid) continue;
    int src = eng->poly_group[g].source;
    int width = eng->poly_group[g].width;
    if (voice >= src && voice < src + width) {
      if (out_group) *out_group = g;
      return g;
    }
  }
  return -1;
}

void skred_poly_free_pool_ctx(skred_engine_t *eng, int pool) {
  if (!eng) eng = synth_active_get();
  if (!poly_int_valid(pool, SKRED_POLY_POOL_MAX)) return;
  if (eng->poly_pool[pool].valid) {
    uint64_t now = SAMPLE_COUNT_GET();
    for (int i = 0; i < eng->poly_pool[pool].count; i++) {
      if (eng->poly_pool[pool].instance[i].state != POLY_INSTANCE_FREE) {
        release_instance(eng, &eng->poly_pool[pool], i, now);
      }
    }
  }
  memset(&eng->poly_pool[pool], 0, sizeof(eng->poly_pool[pool]));
  eng->poly_pool[pool].mono_active_key = INT_MIN;
}

void skred_poly_free_group_ctx(skred_engine_t *eng, int group) {
  if (!eng) eng = synth_active_get();
  if (!poly_int_valid(group, SKRED_POLY_GROUP_MAX)) return;
  memset(&eng->poly_group[group], 0, sizeof(eng->poly_group[group]));
}


void skred_poly_reset(void) { skred_poly_reset_ctx(&skred_global_engine); }
int skred_poly_group_set(int group, int source, int width, int root_offset) { return skred_poly_group_set_ctx(&skred_global_engine, group, source, width, root_offset); }
int skred_poly_pool_set(int pool, int group, int base, int count, int policy) { return skred_poly_pool_set_ctx(&skred_global_engine, pool, group, base, count, policy); }
int skred_poly_pool_refresh(int pool) { return skred_poly_pool_refresh_ctx(&skred_global_engine, pool); }
int skred_poly_group_refresh(int group) { return skred_poly_group_refresh_ctx(&skred_global_engine, group); }
int skred_poly_note(int pool_index, int key, float note, float velocity,
    float cents) { return skred_poly_note_ctx(&skred_global_engine, pool_index, key, note, velocity, cents); }
int skred_poly_release(int pool_index, int key, float release_velocity) { return skred_poly_release_ctx(&skred_global_engine, pool_index, key, release_velocity); }
int skred_poly_bend(int pool_index, int key, float semitones, float cents) { return skred_poly_bend_ctx(&skred_global_engine, pool_index, key, semitones, cents); }
int skred_poly_pool_mode(int pool_index, int mode, int priority,
    int articulation) { return skred_poly_pool_mode_ctx(&skred_global_engine, pool_index, mode, priority, articulation); }
void skred_poly_free_pool(int pool) { skred_poly_free_pool_ctx(&skred_global_engine, pool); }
void skred_poly_free_group(int group) { skred_poly_free_group_ctx(&skred_global_engine, group); }
const char *skred_poly_group_status(int requested) { return skred_poly_group_status_ctx(&skred_global_engine, requested); }
const char *skred_poly_pool_status(int requested) { return skred_poly_pool_status_ctx(&skred_global_engine, requested); }
const char *skred_voice_graph(int voice, int format, int depth) { return skred_voice_graph_ctx(&skred_global_engine, voice, format, depth); }
int skred_poly_voice_pool(int voice, int *out_pool, int *out_instance) { return skred_poly_voice_pool_ctx(&skred_global_engine, voice, out_pool, out_instance); }
int skred_poly_voice_group(int voice, int *out_group) { return skred_poly_voice_group_ctx(&skred_global_engine, voice, out_group); }
