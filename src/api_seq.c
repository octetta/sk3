#include "api.h"
#include "container.h"
#include "synth-state.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "synth.h"
#include "skode.h"
#include "seq.h"
#include "seq-internal.h"

typedef struct {
  skred_scheduled_event_t *events;
  int max_events;
  int count;
} scheduled_event_snapshot_t;

static int skred_scheduled_event_snapshot_cb(int n, uint64_t timestamp,
    uint64_t id, int tag, const event_t *event, void *user) {
  scheduled_event_snapshot_t *snapshot =
    (scheduled_event_snapshot_t *)user;
  if (!snapshot || !event) return 0;
  if (snapshot->events && snapshot->count < snapshot->max_events) {
    skred_scheduled_event_t *out = &snapshot->events[snapshot->count];
    memset(out, 0, sizeof(*out));
    out->index = n;
    out->timestamp = timestamp;
    out->id = id;
    out->tag = tag;
    out->voice = event->voice;
    out->voice_var = event->voice_var;
    out->source_valid = event->source_valid;
    out->pattern = event->pattern;
    out->step = event->step;
    out->opcode = event->opcode.code;
    out->opcode_argc = event->opcode.argc;
    out->opcode_mode = event->opcode.mode;
    out->opcode_var_mask = event->opcode.var_mask;
    out->opcode_stream_mask = event->opcode.stream_mask;
    for (int i = 0; i < 8; i++) out->opcode_arg[i] = event->opcode.arg[i];
  }
  snapshot->count++;
  return 0;
}

int skred_scheduled_event_count(void) {
  return seq_queued();
}

int skred_scheduled_event_snapshot(skred_scheduled_event_t *events,
    int max_events) {
  if (max_events < 0) return -1;
  if (max_events > 0 && !events) return -1;
  scheduled_event_snapshot_t snapshot = {
    .events = events,
    .max_events = max_events,
    .count = 0,
  };
  seq_foreach(skred_scheduled_event_snapshot_cb, &snapshot);
  return snapshot.count;
}

/* --- Pattern inspection API --- */

int skred_pattern_state(int pattern) {
  if (pattern < 0 || pattern >= PATTERNS_MAX) return -1;
  return atomic_load_int((atomic_int_t *)&skred_global_seq.state[pattern]);
}

int skred_pattern_queued(int pattern) {
  if (pattern < 0 || pattern >= PATTERNS_MAX) return -1;
  return atomic_load_int((atomic_int_t *)&skred_global_seq.pending_state[pattern]);
}

int skred_pattern_step_count(int pattern) {
  if (pattern < 0 || pattern >= PATTERNS_MAX) return -1;
  return atomic_load_int((atomic_int_t *)&skred_global_seq.pattern_length[pattern]);
}

int skred_pattern_get_step(int pattern, int step, char *buf, int buf_size) {
  if (pattern < 0 || pattern >= PATTERNS_MAX) return -1;
  if (step < 0 || 0) return -1;
  if (!buf || buf_size <= 0) return -1;
  seq_edit_lock();
  const char *src = seq_step_source(pattern, step);
  if (src[0] == '\0') {
    seq_edit_unlock();
    buf[0] = '\0';
    return -1;
  }
  snprintf(buf, (size_t)buf_size, "%s", src);
  seq_edit_unlock();
  return 0;
}

int skred_pattern_modulo(int pattern) {
  if (pattern < 0 || pattern >= PATTERNS_MAX) return -1;
  int mod = atomic_load_int((atomic_int_t *)&skred_global_seq.modulo[pattern]);
  return mod > 0 ? mod : 1;
}

int skred_pattern_muted(int pattern) {
  if (pattern < 0 || pattern >= PATTERNS_MAX) return -1;
  return atomic_load_int((atomic_int_t *)&skred_global_seq.mute[pattern]);
}

int skred_pattern_master(void) {
  return seq_master_pattern_get();
}

int skred_scene_active(void) {
  return seq_scene_active_get();
}

int skred_scene_queued(void) {
  return seq_scene_pending_get();
}

const char *skred_pattern_title(int pattern) {
  if (pattern < 0 || pattern >= PATTERNS_MAX) return "";
  return skred_global_seq.text[pattern];
}

const char *skred_scene_title(int scene_id) {
  return seq_scene_text_get(scene_id);
}

int skred_scene_pattern(int ctr_id, int scene_id, int lane) {
  return seq_scene_pattern_get_ctr(ctr_id, scene_id, lane);
}

int skred_scene_next(int ctr_id, int scene_id) {
  return seq_scene_next_get_ctr(ctr_id, scene_id);
}

int skred_scene_loops(int ctr_id, int scene_id) {
  return seq_scene_loops_get_ctr(ctr_id, scene_id);
}

const char *skred_container_scene_title(int ctr_id, int scene_id) {
  return seq_scene_text_get_ctr(ctr_id, scene_id);
}

int skred_pattern_active_steps(int ctr_id, int virt_p) {
  int phys_p = (ctr_id >= 0) ? sk_container_xlat_pattern(ctr_id, virt_p) : virt_p;
  if (phys_p < 0 || phys_p >= PATTERNS_MAX) return -1;
  int len = skred_pattern_step_count(phys_p);
  if (len <= 0) return 0;
  int active = 0;
  seq_edit_lock();
  for (int s = 0; s < len; s++) {
    const char *src = seq_step_source(phys_p, s);
    if (!src) continue;
    while (*src == ' ' || *src == '\t' || *src == '\r' || *src == '\n') src++;
    if (*src == '\0') continue;
    if (src[0] == '-') {
      const char *p = src + 1;
      while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
      if (*p == '\0') continue;
    }
    active++;
  }
  seq_edit_unlock();
  return active;
}

int skred_container_snapshot(sk_container_handle_t handle, sk_container_info_t *out) {
  if (!out) return -1;
  memset(out, 0, sizeof(*out));
  if (!sk_container_valid(handle.id, handle.generation)) return -1;
  const sk_container_t *c = sk_container_get(handle.id);
  if (!c || c->generation != handle.generation) return -1;
  out->id = (int16_t)c->id;
  out->generation = c->generation;
  out->state = (int)c->state;
  memcpy(out->name, c->name, sizeof(out->name));
  out->voice_limit = c->voice_limit;
  out->pattern_limit = c->pattern_limit;
  out->gain_db = c->gain_db;
  out->muted = c->muted;
  out->rate_scale = c->rate_scale;
  out->track_id = c->track_id;
  out->active_scene = seq_scene_active_get_ctr(c->id);
  out->pending_scene = c->pending_scene;
  return 0;
}

int skred_container_count(void) {
  int count = 0;
  for (int i = 0; i < SK_CONTAINER_MAX; i++) {
    if (sk_container_get(i) != NULL) count++;
  }
  return count;
}

int skred_container_list(int *out_ids, int capacity) {
  if (capacity < 0 || (capacity > 0 && !out_ids)) return -1;
  int total = 0;
  for (int i = 0; i < SK_CONTAINER_MAX; i++) {
    if (sk_container_get(i) != NULL) {
      if (total < capacity) out_ids[total] = i;
      total++;
    }
  }
  return total;
}

int skred_container_snapshot_by_id(int id, sk_container_info_t *out) {
  const sk_container_t *c = sk_container_get(id);
  if (!c) return -1;
  sk_container_handle_t h = { .id = (int16_t)id, .generation = c->generation };
  return skred_container_snapshot(h, out);
}

int skred_container_pattern_snapshot(int ctr_id, int virt_p, sk_pattern_info_t *out) {
  if (!out) return -1;
  memset(out, 0, sizeof(*out));
  int phys_p = sk_container_xlat_pattern(ctr_id, virt_p);
  if (phys_p < 0 || phys_p >= PATTERNS_MAX) return -1;
  out->virt_id = (int16_t)virt_p;
  out->phys_id = (int16_t)phys_p;
  out->state = skred_pattern_state(phys_p);
  out->queued = skred_pattern_queued(phys_p);
  out->muted = skred_pattern_muted(phys_p);
  out->step_count = skred_pattern_step_count(phys_p);
  out->pointer = skred_global_seq.pointer[phys_p];
  out->modulo = skred_pattern_modulo(phys_p);
  out->rate = seq_pattern_rate_get(phys_p);
  out->hz = seq_pattern_hz_get(phys_p);
  const char *title = skred_pattern_title(phys_p);
  if (title) snprintf(out->title, sizeof(out->title), "%s", title);
  return 0;
}

int skred_container_pattern_step(int ctr_id, int virt_p, int step, char *buf, int buf_size) {
  int phys_p = sk_container_xlat_pattern(ctr_id, virt_p);
  if (phys_p < 0) return -1;
  return skred_pattern_get_step(phys_p, step, buf, buf_size);
}

int skred_container_create(int id, int voices, int patterns, const char *name) {
  return sk_container_alloc(id, voices, patterns, name);
}

int skred_container_unload(int id) {
  return sk_container_free(id);
}

int skred_container_cue_scene(int ctr_id, int virt_scene, int immediate) {
  if (!sk_container_get(ctr_id)) return -1;
  if (immediate) seq_scene_now_ctr(ctr_id, virt_scene);
  else seq_scene_cue_ctr(ctr_id, virt_scene);
  return 0;
}

int skred_container_cue_pattern(int ctr_id, int virt_p, int state) {
  int phys_p = sk_container_xlat_pattern(ctr_id, virt_p);
  if (phys_p < 0 || phys_p >= PATTERNS_MAX) return -1;
  seq_state_set(phys_p, state);
  return 0;
}

int skred_container_set_gain(int ctr_id, float gain_db) {
  return sk_container_set_gain(ctr_id, gain_db);
}

int skred_container_set_mute(int ctr_id, int muted) {
  return sk_container_set_mute(ctr_id, muted);
}

int skred_container_set_rate(int ctr_id, float scale) {
  return sk_container_set_rate_scale(ctr_id, scale);
}

int skred_container_set_track(int ctr_id, int track_id) {
  return sk_container_set_track(ctr_id, track_id);
}

int skred_song_cue(int step, int immediate) {
  if (immediate) seq_song_now(step);
  else seq_song_cue(step);
  return 0;
}

void skred_song_stop(void) {
  seq_song_stop();
}

int skred_song_active(void) {
  return seq_song_active_get();
}

int skred_song_step_defined(int step) {
  if (step < 0 || step >= SK_SONG_STEPS_MAX) return 0;
  for (int c = 0; c < SK_SONG_CTRS_MAX; c++) {
    if (seq_song_step_scene_get(step, c) >= 0) return 1;
  }
  return 0;
}

int skred_pattern_edit_begin(int ctr_id, int virt_p) {
  int phys_p = sk_container_xlat_pattern(ctr_id, virt_p);
  if (phys_p < 0 || phys_p >= PATTERNS_MAX) return -1;
  return phys_p;
}

int skred_pattern_edit_step(int ctr_id, int virt_p, int step, const char *text) {
  const sk_container_t *c = (ctr_id >= 0) ? sk_container_get(ctr_id) : NULL;
  if (ctr_id >= 0 && !c) return -1;
  int phys_p = sk_container_xlat_pattern(ctr_id, virt_p);
  if (phys_p < 0 || phys_p >= PATTERNS_MAX) return -1;
  if (step < 0 || !text) return -1;
  const char *src = text;
  while (*src == ' ' || *src == '\t' || *src == '\r' || *src == '\n') src++;
  int is_empty = (src[0] == '\0');
  int is_ctrl = (!is_empty && src[0] == '-');
  event_program_t prog = {0};
  if (!is_empty && !is_ctrl) {
    if (skode_compile_program_ctr(src, &prog, c ? c->vocab : NULL,
            ctr_id, c ? c->generation : 0) != SKODE_COMPILE_OK) {
      return -1;
    }
  }
  return seq_step_set(phys_p, step, is_empty ? "" : src,
                      (is_empty || is_ctrl) ? NULL : &prog);
}

int skred_pattern_edit_commit(int ctr_id, int virt_p) {
  int phys_p = sk_container_xlat_pattern(ctr_id, virt_p);
  if (phys_p < 0 || phys_p >= PATTERNS_MAX) return -1;
  return 0;
}

int skred_pattern_edit_abort(int ctr_id, int virt_p) {
  int phys_p = sk_container_xlat_pattern(ctr_id, virt_p);
  if (phys_p < 0 || phys_p >= PATTERNS_MAX) return -1;
  return 0;
}

int skred_pattern_set_length(int ctr_id, int virt_p, int len) {
  int phys_p = sk_container_xlat_pattern(ctr_id, virt_p);
  if (phys_p < 0 || phys_p >= PATTERNS_MAX || len < 0) return -1;
  seq_pattern_length_set(phys_p, len);
  return 0;
}

int skred_pattern_delete_step(int ctr_id, int virt_p, int step) {
  int phys_p = sk_container_xlat_pattern(ctr_id, virt_p);
  if (phys_p < 0 || phys_p >= PATTERNS_MAX) return -1;
  return seq_step_delete(phys_p, step);
}

int skred_pattern_insert_step(int ctr_id, int virt_p, int step, const char *text) {
  const sk_container_t *c = (ctr_id >= 0) ? sk_container_get(ctr_id) : NULL;
  if (ctr_id >= 0 && !c) return -1;
  int phys_p = sk_container_xlat_pattern(ctr_id, virt_p);
  if (phys_p < 0 || phys_p >= PATTERNS_MAX || step < 0) return -1;
  const char *src = text ? text : "";
  while (*src == ' ' || *src == '\t' || *src == '\r' || *src == '\n') src++;
  int is_empty = (src[0] == '\0');
  int is_ctrl = (!is_empty && src[0] == '-');
  event_program_t prog = {0};
  if (!is_empty && !is_ctrl) {
    if (skode_compile_program_ctr(src, &prog, c ? c->vocab : NULL,
            ctr_id, c ? c->generation : 0) != SKODE_COMPILE_OK) {
      return -1;
    }
  }
  return seq_step_insert(phys_p, step, is_empty ? "" : src,
                         (is_empty || is_ctrl) ? NULL : &prog);
}
