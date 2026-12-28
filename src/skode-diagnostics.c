#ifdef _WIN32
#include <windows.h>
#include <tlhelp32.h>
#include <processthreadsapi.h>
#endif

#include "skode-internal.h"
#ifdef UDP
#include "udp.h"
#endif
#include "http.h"
#include "synth-alloc.h"
#include "automation-runtime.h"

void voice_show(skode_t *ctx, int v, char c, int verbose) {
  char s[1024];
  char e[8] = "";
  if (c != ' ') sprintf(e, " # *");
  if (verbose == 2) voice_format_long_ctx(skode_eng(ctx), v, s, sizeof(s));
  else voice_format_ctx(skode_eng(ctx), v, s, sizeof(s), verbose);
  if (strlen(s)) ctx->printf(ctx, "%s%s\n", s, e);
}

void voice_show_connected(skode_t *ctx, int root_voice, int verbose) {
  if (!ctx || !skode_voice_valid(root_voice)) return;

  uint8_t visited[VOICE_MAX] = {0};
  int queue[VOICE_MAX];
  int q_head = 0, q_tail = 0;

  voice_show(ctx, root_voice, ' ', verbose);
  visited[root_voice] = 1;
  queue[q_tail++] = root_voice;

  while (q_head < q_tail) {
    int v = queue[q_head++];

    int candidates[32];
    int cand_count = 0;

    // Modulators:
    if (SK_ENG_SV(skode_eng(ctx)).freq_mod_osc[v] >= 0) candidates[cand_count++] = SK_ENG_SV(skode_eng(ctx)).freq_mod_osc[v];
    if (SK_ENG_SV(skode_eng(ctx)).amp_mod_osc[v] >= 0)  candidates[cand_count++] = SK_ENG_SV(skode_eng(ctx)).amp_mod_osc[v];
    if (SK_ENG_SV(skode_eng(ctx)).ring_osc[v] >= 0)     candidates[cand_count++] = SK_ENG_SV(skode_eng(ctx)).ring_osc[v];
    if (SK_ENG_SV(skode_eng(ctx)).cz_mode[v] != 0 && SK_ENG_SV(skode_eng(ctx)).cz_mod_depth[v] != 0.0f && SK_ENG_SV(skode_eng(ctx)).cz_mod_osc[v] >= 0)
      candidates[cand_count++] = SK_ENG_SV(skode_eng(ctx)).cz_mod_osc[v];

    // Forward links (MIDI, Velocity, Hard Sync, Trigger):
    for (int i = 0; i < SYNTH_VOICE_LINKS_MAX; i++) {
      if (!isnan(SK_ENG_SV(skode_eng(ctx)).link_midi[i][v]) && (int)SK_ENG_SV(skode_eng(ctx)).link_midi[i][v] >= 0)
        candidates[cand_count++] = (int)SK_ENG_SV(skode_eng(ctx)).link_midi[i][v];
      if (!isnan(SK_ENG_SV(skode_eng(ctx)).link_velo[i][v]) && (int)SK_ENG_SV(skode_eng(ctx)).link_velo[i][v] >= 0)
        candidates[cand_count++] = (int)SK_ENG_SV(skode_eng(ctx)).link_velo[i][v];
      if (!isnan(SK_ENG_SV(skode_eng(ctx)).link_sync[i][v]) && (int)SK_ENG_SV(skode_eng(ctx)).link_sync[i][v] >= 0)
        candidates[cand_count++] = (int)SK_ENG_SV(skode_eng(ctx)).link_sync[i][v];
    }

    if (!isnan(SK_ENG_SV(skode_eng(ctx)).link_trig[v]) && (int)SK_ENG_SV(skode_eng(ctx)).link_trig[v] >= 0) {
      candidates[cand_count++] = (int)SK_ENG_SV(skode_eng(ctx)).link_trig[v];
    }

    for (int i = 0; i < cand_count; i++) {
      int next_v = candidates[i];
      if (skode_voice_valid(next_v) && !visited[next_v]) {
        visited[next_v] = 1;
        voice_show(ctx, next_v, ' ', verbose);
        queue[q_tail++] = next_v;
      }
    }
  }
}

int voice_show_all(skode_t *ctx, int voice, int verbose) {
  for (int i=0; i<SK_ENG_CFG_C(skode_eng(ctx)).voice_max; i++) {
    int active = (auto_voice_has_active_lanes(i) || SK_ENG_SV(skode_eng(ctx)).mark_go[i] || (!SK_ENG_SV(skode_eng(ctx)).finished[i] && SK_ENG_SV(skode_eng(ctx)).one_shot[i]));
    int configured = voice_is_configured_gen_ctx(skode_eng(ctx), i) || SK_ENG_SV(skode_eng(ctx)).text[i][0] != '\0' || auto_voice_has_attached_lanes(i);
        
    if (!active && !configured && i != voice) continue;
    
    char t = ' ';
    if (i == voice) t = '*';
    voice_show(ctx, i, t, verbose);
  }
  return 0;
}

int voice_show_names(skode_t *ctx, int voice) {
  for (int i=0; i<SK_ENG_CFG_C(skode_eng(ctx)).voice_max; i++) {
    int pool_idx = -1, inst_idx = -1, group_idx = -1;
    int in_pool = (skred_poly_voice_pool_ctx(skode_eng(ctx), i, &pool_idx, &inst_idx) >= 0);
    int in_group = (skred_poly_voice_group_ctx(skode_eng(ctx), i, &group_idx) >= 0);

    int active = (auto_voice_has_active_lanes(i) || SK_ENG_SV(skode_eng(ctx)).mark_go[i] || (!SK_ENG_SV(skode_eng(ctx)).finished[i] && SK_ENG_SV(skode_eng(ctx)).one_shot[i]));
    int configured = voice_is_configured_gen_ctx(skode_eng(ctx), i) || SK_ENG_SV(skode_eng(ctx)).text[i][0] != '\0' || in_pool || in_group;
        
    if (!active && !configured && i != voice) continue;
    
    char e[32] = "";
    int is_cur = (i == voice);
    if (is_cur && in_pool) {
      snprintf(e, sizeof(e), " # * pp%d[%d]", pool_idx, inst_idx);
    } else if (is_cur && in_group) {
      snprintf(e, sizeof(e), " # * pg%d", group_idx);
    } else if (is_cur) {
      snprintf(e, sizeof(e), " # *");
    } else if (in_pool) {
      snprintf(e, sizeof(e), " # pp%d[%d]", pool_idx, inst_idx);
    } else if (in_group) {
      snprintf(e, sizeof(e), " # pg%d", group_idx);
    }
    
    if (SK_ENG_SV(skode_eng(ctx)).text[i][0] != '\0') {
      ctx->printf(ctx, "v%d [%s] vt%s\n", i, SK_ENG_SV(skode_eng(ctx)).text[i], e);
    } else {
      const char *m = SK_ENG_SV(skode_eng(ctx)).disconnect[i] ? " m1" : "";
      ctx->printf(ctx, "v%d w%d%s%s\n", i, SK_ENG_SV(skode_eng(ctx)).wave_table_index[i], m, e);
    }
  }
  return 0;
}

void record_tracks_show(skode_t *ctx) {
  for (int track = 1; track <= RECORD_TRACK_MAX; track++) {
    const char *name = synth_track_name_get(track);
    ctx->printf(ctx, "[%s] rt%d rv%d,%g #",
      name && name[0] ? name : "",
      track, track, synth_track_volume_db_get(track));
    for (int voice = 0; voice < SK_ENG_CFG_C(skode_eng(ctx)).voice_max; voice++) {
      if (synth_record_track_get(voice) == track)
        ctx->printf(ctx, " v%d", voice);
    }
    ctx->puts(ctx, "");
  }
}

void system_show(skode_t *ctx) {
  skode_t wprime;
  if (ctx == NULL) {
    ctx = &wprime;
    skode_init(ctx);
  }
  ctx->printf(ctx, "# active_voices_rendered %d\n", atomic_load_int(&skode_eng(ctx)->active_voices_count));
  #ifdef UDP
  int u = udp_info();
  int e = skred_udp_events_info();
  ctx->printf(ctx, "# udp_port %d (%s) udp_events_port %d (%s)\n", 
              u, u > 0 ? "OK" : "Off/Fail",
              e, e > 0 ? "OK" : "Off/Fail");
  #endif
  ctx->printf(ctx, "# render_load %.3f overload_trips %llu\n",
    skred_render_load(), (unsigned long long)skred_overload_trips());
  char tcp_stat[1024];
  if (skred_tcp_status(tcp_stat, sizeof(tcp_stat)) > 0) {
    ctx->printf(ctx, "%s", tcp_stat);
  }
  synth_mem_summary(ctx);
}

void synth_mem_report(skode_t *ctx) {
  if (!ctx || !ctx->printf) return;

  ctx->printf(ctx, "# memory allocations (large static + dynamic >= 4 KiB)\n");
  ctx->printf(ctx, "# %-24s %-16s %10s %8s %8s %s\n",
              "name", "kind", "bytes", "count", "elem", "dyn");

  int shown = 0;
  int rec_count = synth_mem_record_count();
  for (int i = 0; i < rec_count; i++) {
    const synth_mem_rec_t *r = synth_mem_record_get(i);
    if (!r || r->bytes < 4096) continue;
    shown++;
    ctx->printf(ctx, "# %-24s %-16s %10zu %8d %8zu %s\n",
                r->name, r->kind, r->bytes, r->count,
                r->elem_size, r->is_dynamic ? "dyn" : "static");
  }

  size_t wave_pcm_total = 0;
  int wave_pcm_count = 0;
  if (SK_ENG_SW(skode_eng(ctx)).data && SK_ENG_SW(skode_eng(ctx)).size) {
    for (int w = 0; w < SK_ENG_CFG_C(skode_eng(ctx)).wave_table_max; w++) {
      if (SK_ENG_SW(skode_eng(ctx)).data[w] && SK_ENG_SW(skode_eng(ctx)).size[w] > 0) {
        int ch = (SK_ENG_SW(skode_eng(ctx)).channels && SK_ENG_SW(skode_eng(ctx)).channels[w] > 1) ? SK_ENG_SW(skode_eng(ctx)).channels[w] : 1;
        size_t pcm_bytes = (size_t)SK_ENG_SW(skode_eng(ctx)).size[w] * sizeof(float) * ch;
        wave_pcm_total += pcm_bytes;
        wave_pcm_count++;
        if (pcm_bytes >= 4096) {
          char wave_label[48];
          snprintf(wave_label, sizeof(wave_label), "wave-pcm[%d]", w);
          ctx->printf(ctx, "# %-24s %-16s %10zu %8d %8zu dyn\n",
                      wave_label, "wave-data", pcm_bytes, SK_ENG_SW(skode_eng(ctx)).size[w], sizeof(float));
          shown++;
        }
      }
    }
  }

  size_t grand_total = synth_mem_total_bytes() + wave_pcm_total;
  double total_mb = (double)grand_total / (1024.0 * 1024.0);
  ctx->printf(ctx, "# total tracked: %zu bytes (%.2f MB across %d records + %d waves, %d shown >= 4 KiB)\n",
              grand_total, total_mb, rec_count, wave_pcm_count, shown);
}

void synth_mem_summary(skode_t *ctx) {
  if (!ctx || !ctx->printf) return;

  size_t wave_pcm_total = 0;
  int wave_pcm_count = 0;
  if (SK_ENG_SW(skode_eng(ctx)).data && SK_ENG_SW(skode_eng(ctx)).size) {
    for (int w = 0; w < SK_ENG_CFG_C(skode_eng(ctx)).wave_table_max; w++) {
      if (SK_ENG_SW(skode_eng(ctx)).data[w] && SK_ENG_SW(skode_eng(ctx)).size[w] > 0) {
        int ch = (SK_ENG_SW(skode_eng(ctx)).channels && SK_ENG_SW(skode_eng(ctx)).channels[w] > 1) ? SK_ENG_SW(skode_eng(ctx)).channels[w] : 1;
        wave_pcm_total += (size_t)SK_ENG_SW(skode_eng(ctx)).size[w] * sizeof(float) * ch;
        wave_pcm_count++;
      }
    }
  }

  size_t grand_total = synth_mem_total_bytes() + wave_pcm_total;
  double total_mb = (double)grand_total / (1024.0 * 1024.0);
  ctx->printf(ctx, "# memory: %.2f MB tracked (%d records, %d waves, /s 8 for details)\n",
              total_mb, synth_mem_record_count(), wave_pcm_count);
}

void skode_macros_show(skode_t *ctx, int pasteable) {
  char name[ANDS_MACRO_NAME_LEN];
  char body[ANDS_MACRO_BODY_LEN];
  int arg_count = 0;
  int count = ands_macro_count(ctx->parse);
  if (count == 0) {
    if (!pasteable) ctx->printf(ctx, "# macros empty\n");
  } else {
    for (int i = 0; i < count; i++) {
      if (ands_macro_get(ctx->parse, i, name, sizeof(name),
                         body, sizeof(body), &arg_count)) {
        int status = ands_macro_status(ctx->parse, i);
        const char *status_name =
          status == ANDS_MACRO_REALTIME ? "realtime" :
          status == ANDS_MACRO_IMMEDIATE ? "immediate" :
          status == ANDS_MACRO_INVALID ? "invalid" :
          status == ANDS_MACRO_TOO_LARGE ? "too-large" : "unchecked";
        if (pasteable) {
          ctx->printf(ctx, "[%s] :%s ;\n", name, body);
        } else {
          ctx->printf(ctx, "# [%s] :%s ; # @%d %s\n",
            name, body, arg_count, status_name);
        }
      }
    }
  }
}

void wave_labels_show(skode_t *ctx) {
  for (int wave = 0; wave < SK_ENG_CFG_C(skode_eng(ctx)).wave_table_max; wave++) {
    if (!SK_ENG_SW(skode_eng(ctx)).data[wave] || SK_ENG_SW(skode_eng(ctx)).size[wave] <= 0 || SK_ENG_SW(skode_eng(ctx)).readonly[wave])
      continue;
    if (SK_ENG_SW(skode_eng(ctx)).name[wave][0] != '\0')
      ctx->printf(ctx, "[%s] wt%d\n", SK_ENG_SW(skode_eng(ctx)).name[wave], wave);
    ctx->printf(ctx, "WL%d,%d,%d\n",
      wave, SK_ENG_SW(skode_eng(ctx)).loop_start[wave], SK_ENG_SW(skode_eng(ctx)).loop_end[wave]);
  }
}

/* DSL source for each registered automation definition, so GS snapshots can
 * replay `auto!` and re-attach lanes. Control thread only. */
#define SKODE_AUTO_SRC_MAX 256
static char *skode_auto_src[SKODE_AUTO_SRC_MAX];

void skode_auto_source_set(uint16_t def_id, const char *dsl) {
  if (def_id >= SKODE_AUTO_SRC_MAX || !dsl) return;
  char *copy = strdup(dsl);
  if (!copy) return;
  free(skode_auto_src[def_id]);
  skode_auto_src[def_id] = copy;
}

const char *skode_auto_source_get(uint16_t def_id) {
  return def_id < SKODE_AUTO_SRC_MAX ? skode_auto_src[def_id] : NULL;
}

static void auto_defs_snapshot_show(skode_t *ctx) {
  int emitted[SKODE_AUTO_SRC_MAX];
  memset(emitted, 0, sizeof(emitted));
  for (int id = 0; id < SKODE_AUTO_SRC_MAX; id++) {
    if (skode_auto_src[id]) {
      ctx->printf(ctx, "auto! %d [%s]\n", id, skode_auto_src[id]);
      emitted[id] = 1;
    }
  }
  for (int v = 0; v < SK_ENG_CFG_C(skode_eng(ctx)).voice_max; v++) {
    if (!auto_voice_has_attached_lanes(v)) continue;
    for (int l = 0; l < AUTO_LANES_PER_VOICE; l++) {
      const auto_lane_t *lane = auto_lane_get(v, l);
      if (!lane || lane->state == AUTO_LANE_STATE_FREE || !lane->def) continue;
      if (lane->def->def_id >= 0x8100) continue;
      uint16_t did = lane->def->def_id;
      if (did < SKODE_AUTO_SRC_MAX && emitted[did]) continue;
      char dsl[256];
      dsl[0] = '\0';
      auto_decompile_dsl(lane->def, dsl, sizeof(dsl));
      if (dsl[0] != '\0') {
        ctx->printf(ctx, "auto! %d [%s]\n", (int)did, dsl);
        if (did < SKODE_AUTO_SRC_MAX) emitted[did] = 1;
      }
    }
  }
}

static void auto_snapshot_show(skode_t *ctx) {
  int restore = ctx->voice;
  for (int v = 0; v < SK_ENG_CFG_C(skode_eng(ctx)).voice_max; v++) {
    if (!auto_voice_has_attached_lanes(v)) continue;
    for (int l = 0; l < AUTO_LANES_PER_VOICE; l++) {
      const auto_lane_t *lane = auto_lane_get(v, l);
      if (!lane || lane->state == AUTO_LANE_STATE_FREE || !lane->def) continue;
      /* Built-in env/lfo lanes (>= 0x8100) are serialized by voice_format_ctx(skode_eng(ctx), ). */
      if (lane->def->def_id >= 0x8100) continue;
      if (!skode_auto_source_get(lane->def->def_id)) {
        char dsl[256];
        dsl[0] = '\0';
        auto_decompile_dsl(lane->def, dsl, sizeof(dsl));
        if (dsl[0] == '\0') {
          ctx->printf(ctx, "# v%d lane %d def %d not replayable (no stored source)\n",
            v, l, (int)lane->def->def_id);
          continue;
        }
      }
      ctx->printf(ctx, "v%d ; aa %d %d\n", v, l, (int)lane->def->def_id);
      if (lane->state == AUTO_LANE_STATE_RUNNING)
        ctx->printf(ctx, "as %d\n", l);
    }
  }
  ctx->printf(ctx, "v%d ;\n", restore);
}

static void data_item_show(skode_t *ctx, double n) {
  if (ands_is_tie(n)) {
    ctx->printf(ctx, ". ");
  } else if (isnan(n)) {
    ctx->printf(ctx, "- ");
  } else {
    ctx->printf(ctx, "%g ", n);
  }
}

void global_status_show(skode_t *ctx, int full) {
  skode_t wprime;
  if (ctx == NULL) {
    ctx = &wprime;
    skode_init(ctx);
  }
  ctx->printf(ctx, "# skred_version %s\n", skred_version());
  if (full == 2) {
    ctx->printf(ctx, "vol %g\n", volume_get());
    ctx->printf(ctx, "tempo %g %g\n", tempo_bpm_get(), tempo_subdivision_get());
  } else {
    ctx->printf(ctx, "V%g\n", volume_get());
    ctx->printf(ctx, "M%g %g\n", tempo_bpm_get(), tempo_subdivision_get());
  }
  ctx->printf(ctx, "# sample_rate %d voices %d waves %d\n",
    synth_sample_rate_get(), SK_ENG_CFG_C(skode_eng(ctx)).voice_max, SK_ENG_CFG_C(skode_eng(ctx)).wave_table_max);
  ctx->printf(ctx, "%s", delay_format());
  if (!full) return;

  ctx->printf(ctx, "# skred_text_state 1\n");
  ctx->printf(ctx, "# wavetable sample data is not embedded in this text snapshot\n");
  skode_macros_show(ctx, 1);
  wave_labels_show(ctx);
  record_tracks_show(ctx);
  auto_defs_snapshot_show(ctx);
  voice_show_all(ctx, ctx->voice, full == 2 ? 2 : 0);
  auto_snapshot_show(ctx);
  ctx->printf(ctx, "%s", skred_poly_group_status_ctx(skode_eng(ctx), -1));
  ctx->printf(ctx, "%s", skred_poly_pool_status_ctx(skode_eng(ctx), -1));
  for (int pattern = 0; pattern < PATTERNS_MAX; pattern++) {
    if (skode_seq(ctx)->pattern_length[pattern] > 0 || skode_seq(ctx)->state[pattern] != 0)
      pattern_show(ctx, pattern, 1);
  }
  for (int i = 0; i < ANDS_VAR_MAX; i++) {
    if (global_var[i] != 0.0) {
      ctx->printf(ctx, "%d %g =\n", i, global_var[i]);
    }
  }
  for (int i = 0; i < ANDS_VAR_MAX; i++) {
    if (global_stream[i].len > 0) {
      ctx->printf(ctx, "( ");
      for (int j = 0; j < global_stream[i].len; j++) {
        data_item_show(ctx, global_stream[i].data[j]);
      }
      ctx->printf(ctx, ") /SS %d ", i);
      if (global_stream[i].mode != 0) {
        ctx->printf(ctx, "/SM %d %d ", i, global_stream[i].mode);
      }
      if (global_stream[i].pos != 0) {
        ctx->printf(ctx, "/SP %d %d ", i, global_stream[i].pos);
      }
      ctx->printf(ctx, "# len=%d\n", global_stream[i].len);
    } else if (global_stream[i].len == -1) {
      ctx->printf(ctx, "/SG %d %g %g %g ", i, global_stream[i].min, global_stream[i].max, global_stream[i].step);
      if (global_stream[i].mode != 0) {
        ctx->printf(ctx, "/SM %d %d ", i, global_stream[i].mode);
      }
      ctx->printf(ctx, "# generator (val=%g)\n", global_stream[i].val);
    }
  }

  for (int i = 0; i < SKODE_STRING_SLOT_MAX; i++) {
    if (ctx->string_slot[i][0]) {
      ctx->printf(ctx, "[%s] s> %d\n", ctx->string_slot[i], i);
    }
  }
  if (ctx->parse && ands_data_len(ctx->parse) > 0) {
    ctx->printf(ctx, "( ");
    double *d = ands_data(ctx->parse);
    for (int j = 0; j < ands_data_len(ctx->parse); j++) {
      data_item_show(ctx, d[j]);
    }
    ctx->printf(ctx, ")\n");
  }
  {
    skred_control_response_snapshot_t responses[64];
    int response_count = skred_control_response_snapshot(responses, 64);
    for (int i = 0; i < response_count; i++) {
      ctx->printf(ctx, "[%s] /ceb%d,%d\n", responses[i].command, responses[i].type, responses[i].key);
    }
    if (skred_control_response_enabled()) {
      ctx->printf(ctx, "1 /ce!\n");
    }
  }
  {
    skred_midi_route_snapshot_t routes[SKRED_MIDI_ROUTE_MAX];
    int route_count = skred_midi_route_snapshot(routes, SKRED_MIDI_ROUTE_MAX);
    for (int i = 0; i < route_count; i++) {
      ctx->printf(ctx, "/m%c%d,%d,%d,%g\n", routes[i].target_type == SKRED_MIDI_ROUTE_VOICE ? 'v' : 'p', routes[i].channel, routes[i].target_type, routes[i].target, routes[i].bend_semitones);
    }
    skred_midi_binding_snapshot_t bindings[SKRED_MIDI_BINDING_MAX];
    int binding_count = skred_midi_binding_snapshot(bindings, SKRED_MIDI_BINDING_MAX);
    for (int i = 0; i < binding_count; i++) {
      ctx->printf(ctx, "[%s] /mb%d,%d,%d\n", bindings[i].command, bindings[i].type, bindings[i].channel, bindings[i].data1);
    }
  }
}


int show_stats_cb(int n, uint64_t timestamp, uint64_t id, int tag, const event_t *e, void *user) {
  uint64_t now = SAMPLE_COUNT_GET();
  uint64_t then = timestamp - now;
  double ms = (double)then / (double)MAIN_SAMPLE_RATE * 1000.0;
  skode_t *ctx = user;
  ctx->printf(ctx, "# (%d,%ld,%d) %ld +%g ms %d opcode:%u argc:%u\n",
    n,
    id,
    tag,
    timestamp,
    ms,
    e->voice,
    e->opcode.code,
    (unsigned)e->opcode.argc);
  return 0;
}

void show_stats(skode_t *ctx) {
  ctx->printf(ctx, "# synth frames per callback %d : %gms\n",
    skred_global_engine.frames_per_callback, SAMPLES_TO_MSEC(skred_global_engine.frames_per_callback));
  ctx->printf(ctx, "# seq frames per callback %d : %gms\n",
    skode_seq(ctx)->frames_per_callback, SAMPLES_TO_MSEC(skode_seq(ctx)->frames_per_callback));
  ctx->printf(ctx, "# queue_size %d\n", seq_queued());
  seq_foreach(show_stats_cb, ctx);
}

const char *control_event_type_name(uint32_t type) {
  switch (type) {
    case SKRED_CONTROL_EVENT_VOICE_TRIGGER: return "VOICE_TRIGGER";
    case SKRED_CONTROL_EVENT_VOICE_RELEASE: return "VOICE_RELEASE";
    case SKRED_CONTROL_EVENT_VOICE_FINISHED: return "VOICE_FINISHED";
    case SKRED_CONTROL_EVENT_USER: return "USER";
    case SKRED_CONTROL_EVENT_PATTERN_START: return "PATTERN_START";
    case SKRED_CONTROL_EVENT_PATTERN_END: return "PATTERN_END";
    case SKRED_CONTROL_EVENT_PATTERN_WAIT: return "PATTERN_WAIT";
    case SKRED_CONTROL_EVENT_PATTERN_STEP: return "PATTERN_STEP";
    case SKRED_CONTROL_EVENT_PATTERN_CHANGE: return "PATTERN_CHANGE";
    case SKRED_CONTROL_EVENT_TEMPO_CHANGE: return "TEMPO_CHANGE";
    case SKRED_CONTROL_EVENT_PATTERN_QUEUE: return "PATTERN_QUEUE";
    case SKRED_CONTROL_EVENT_MUTE_CHANGE: return "MUTE_CHANGE";
    case SKRED_CONTROL_EVENT_ERROR: return "ERROR";
    case SKRED_CONTROL_EVENT_PATTERN_DOWNBEAT_SWITCH: return "PATTERN_DOWNBEAT_SWITCH";
    case SKRED_CONTROL_EVENT_MIDI: return "MIDI";
    case SKRED_CONTROL_EVENT_CUE: return "CUE";
    case SKRED_CONTROL_EVENT_SCENE_CHANGE: return "SCENE_CHANGE";
    case SKRED_CONTROL_EVENT_SCENE_CUE: return "SCENE_CUE";
    case SKRED_CONTROL_EVENT_RACK_CHANGE: return "RACK_CHANGE";
    case SKRED_CONTROL_EVENT_RACK_SCENE_CHANGE: return "RACK_SCENE_CHANGE";
    case SKRED_CONTROL_EVENT_RACK_SCENE_CUE: return "RACK_SCENE_CUE";
    case SKRED_CONTROL_EVENT_SONG_CHANGE: return "SONG_CHANGE";
    case SKRED_CONTROL_EVENT_SONG_CUE: return "SONG_CUE";
    default: return "UNKNOWN";
  }
}

void control_event_show(skode_t *ctx, int consume) {
  skred_control_event_t events[128];
  int count = consume ?
    skred_control_event_poll(events, 128) :
    skred_control_event_snapshot(events, 128);
  if (count <= 0) {
    ctx->puts(ctx, "# control events empty");
    return;
  }
  ctx->printf(ctx, "# control events:%d dropped:%" PRIu64 "%s\n",
    count, skred_control_event_dropped(),
    consume ? "" : " snapshot");
  for (int i = 0; i < count; i++) {
    skred_control_event_t *event = &events[i];
    ctx->printf(ctx,
      "# control %02d seq:%" PRIu64 " type:%s sample:%" PRIu64
      " voice:%d pattern:%d step:%d tag:%d opcode:%d%s%s\n",
      i,
      event->sequence,
      control_event_type_name(event->type),
      event->sample,
      event->voice,
      event->pattern,
      event->step,
      event->tag,
      (int)event->opcode,
      skode_opcode_name(event->opcode) ? " " : "",
      skode_opcode_name(event->opcode) ? skode_opcode_name(event->opcode) : "");
    if (event->type == SKRED_CONTROL_EVENT_USER ||
        event->type == SKRED_CONTROL_EVENT_RACK_CHANGE ||
        event->type == SKRED_CONTROL_EVENT_RACK_SCENE_CHANGE ||
        event->type == SKRED_CONTROL_EVENT_RACK_SCENE_CUE ||
        event->type == SKRED_CONTROL_EVENT_SONG_CHANGE ||
        event->type == SKRED_CONTROL_EVENT_SONG_CUE) {
      ctx->printf(ctx, "#   id:%d", event->id);
      for (uint32_t a = 0; a < event->value_count && a < 3; a++)
        ctx->printf(ctx, " value%u:%g", (unsigned)a, event->value[a]);
      ctx->puts(ctx, "");
    }
  }
}

void opcode_arg_show(skode_t *ctx, const opcode_event_t *opcode,
    int n) {
  if (opcode->stream_mask & (1U << n)) {
    ctx->printf(ctx, " &%d", (int)opcode->arg[n]);
  } else if (opcode->var_mask & (1U << n)) {
    ctx->printf(ctx, " $%d", (int)opcode->arg[n]);
  } else if (skode_float_is_tie(opcode->arg[n])) {
    ctx->printf(ctx, " .");
  } else if (isnan(opcode->arg[n]) &&
      ((uint8_t)opcode->mode & (1U << n))) {
    ctx->printf(ctx, " -");
  } else {
    ctx->printf(ctx, " %g", opcode->arg[n]);
  }
}

void opcode_show(skode_t *ctx, int index,
    const opcode_event_t *opcode) {
  const char *name = skode_opcode_name(opcode->code);
  ctx->printf(ctx, "#   %02d %d%s%s", index,
    opcode->code, name ? " " : "", name ? name : "");
  if (opcode->code == SKODE_OP_DELAY)
    ctx->printf(ctx, " %c", opcode->mode);
  for (int i = 0; i < opcode->argc; i++)
    opcode_arg_show(ctx, opcode, i);
  ctx->puts(ctx, "");
}

void opcode_queue_show(skode_t *ctx) {
  int total = skred_scheduled_event_count();
  skred_scheduled_event_t events[128];
  int count = skred_scheduled_event_snapshot(events, 128);
  if (count < 0) {
    ctx->puts(ctx, "# opcode queue snapshot failed");
    return;
  }
  ctx->printf(ctx, "# opcode queue size:%d\n", total);
  int shown = count < 128 ? count : 128;
  for (int n = 0; n < shown; n++) {
    skred_scheduled_event_t *event = &events[n];
    uint64_t now = SAMPLE_COUNT_GET();
    double ms = event->timestamp >= now ?
      (double)(event->timestamp - now) * 1000.0 / MAIN_SAMPLE_RATE :
      -(double)(now - event->timestamp) * 1000.0 / MAIN_SAMPLE_RATE;
    ctx->printf(ctx, "# queue %02d id:%" PRIu64 " tag:%d at:%" PRIu64
      " %+.3fms voice:", event->index, event->id, event->tag,
      event->timestamp, ms);
    if (event->voice_var)
      ctx->printf(ctx, "$%u", (unsigned)event->voice_var - 1);
    else
      ctx->printf(ctx, "%d", event->voice);
    opcode_event_t opcode = {
      .code = event->opcode,
      .argc = event->opcode_argc,
      .mode = event->opcode_mode,
      .var_mask = event->opcode_var_mask,
      .stream_mask = event->opcode_stream_mask,
    };
    for (int i = 0; i < SEQ_OPCODE_ARG_MAX; i++)
      opcode.arg[i] = event->opcode_arg[i];
    const char *name = skode_opcode_name(opcode.code);
    ctx->printf(ctx, " %d%s%s", opcode.code, name ? " " : "", name ? name : "");
    for (int i = 0; i < opcode.argc; i++)
      opcode_arg_show(ctx, &opcode, i);
    ctx->puts(ctx, "");
  }
  if (count > shown)
    ctx->printf(ctx, "# queue snapshot truncated: %d shown of %d\n",
      shown, count);
}

void opcode_pattern_step_show(skode_t *ctx, int pattern, int step) {
  const event_program_t *program = &(*seq_step_program(pattern, step));
  ctx->printf(ctx, "# pattern:%d step:%d source:[%s]\n",
    pattern, step, seq_step_source(pattern, step));
  if (program->count == 0) {
    ctx->puts(ctx, "#   (no-op)");
    return;
  }
  for (int i = 0; i < program->count; i++)
    opcode_show(ctx, i, &program->op[i].opcode);
}

void opcode_pattern_show(skode_t *ctx, int pattern, int step) {
  if (pattern < 0 || pattern >= PATTERNS_MAX) {
    ctx->printf(ctx, "# invalid opcode pattern:%d\n", pattern);
    return;
  }
  seq_edit_lock();
  if (step >= 0) {
    if (0) {
      ctx->printf(ctx, "# invalid opcode step:%d\n", step);
      seq_edit_unlock();
      return;
    }
    opcode_pattern_step_show(ctx, pattern, step);
    seq_edit_unlock();
    return;
  }
  ctx->printf(ctx, "# opcode pattern:%d length:%d\n",
    pattern, skode_seq(ctx)->pattern_length[pattern]);
  for (int s = 0; s < skode_seq(ctx)->pattern_length[pattern]; s++)
    opcode_pattern_step_show(ctx, pattern, s);
  seq_edit_unlock();
}

void show_threads(skode_t *ctx) {
  skode_t wprime;
  if (ctx == NULL) {
    ctx = &wprime;
    skode_init(ctx);
  }
#ifdef _WIN32
  DWORD processId = GetCurrentProcessId();
  HANDLE hSnapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
  if (hSnapshot == INVALID_HANDLE_VALUE) {
      return;
  }

  THREADENTRY32 te32;
  te32.dwSize = sizeof(THREADENTRY32);

  if (Thread32First(hSnapshot, &te32)) {
    do {
      if (te32.th32OwnerProcessID == processId) {
        HANDLE hThread = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, te32.th32ThreadID);
        if (hThread) {
          PWSTR threadName = NULL;
          HRESULT hr = GetThreadDescription(hThread, &threadName);
          if (FAILED(hr)) {
            ctx->printf(ctx, "# %lu <GetThreadDescription failed>\n", te32.th32ThreadID);
          } else if (threadName == NULL || wcslen(threadName) == 0) {
            ctx->printf(ctx, "# %lu <unnamed>\n", te32.th32ThreadID);
          } else {
            char narrowName[256];
            WideCharToMultiByte(CP_UTF8, 0, threadName, -1, narrowName, sizeof(narrowName), NULL, NULL);
            ctx->printf(ctx, "# %lu %s\n", te32.th32ThreadID, narrowName);
            LocalFree(threadName);
          }
          CloseHandle(hThread);
        } else {
          ctx->printf(ctx, "# %lu <cannot open thread>\n", te32.th32ThreadID);
        }
      }
    } while (Thread32Next(hSnapshot, &te32));
  }

  CloseHandle(hSnapshot);
#else
#ifndef __APPLE__
  DIR* dir = opendir("/proc/self/task");
  struct dirent* entry;
  if (dir == NULL) {
    perror("# failed to open /proc/self/task");
    return;
  }

  // Iterate through each thread directory
  while ((entry = readdir(dir)) != NULL) {
    if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) continue;
    char path[4096], name[4096];
    name[0] = '\0';
    snprintf(path, sizeof(path), "/proc/self/task/%s/comm", entry->d_name);
    FILE* f = fopen(path, "r");
    if (f) {
      if (fgets(name, sizeof(name), f)) {
        unsigned long n = strlen(name);
        if (name[n-1] == '\r' || name[n-1] == '\n') {
          name[n-1] = '\0';
        }
      }
      fclose(f);
    }
    ctx->printf(ctx, "# %s %s\n", entry->d_name, name);
  }

  closedir(dir);
#endif
#endif
}

void pattern_show(skode_t *ctx, int pattern_pointer, int verbose);
















void pattern_show(skode_t *ctx, int pattern_pointer, int verbose) {
  if (pattern_pointer < 0 || pattern_pointer >= PATTERNS_MAX) return;
  seq_edit_lock();
  int len = skode_seq(ctx)->pattern_length[pattern_pointer];
  if (len == 0 && skode_seq(ctx)->state[pattern_pointer] == 0 && skode_seq(ctx)->mute[pattern_pointer] == 0 && verbose == 0) {
    seq_edit_unlock();
    return;
  }
  ctx->printf(ctx, "y%d %%%d z%d ym%d",
    pattern_pointer,
    skode_seq(ctx)->modulo[pattern_pointer] > 0 ? skode_seq(ctx)->modulo[pattern_pointer] : 1,
    skode_seq(ctx)->state[pattern_pointer],
    skode_seq(ctx)->mute[pattern_pointer]);
  if (skode_seq(ctx)->explicit_length[pattern_pointer] > 0) {
    ctx->printf(ctx, " yl %d", skode_seq(ctx)->explicit_length[pattern_pointer]);
  }
  if (skode_seq(ctx)->control_events[pattern_pointer]) ctx->printf(ctx, " yc1");
  if (seq_master_pattern_get() == pattern_pointer) ctx->printf(ctx, " yp%d", pattern_pointer);
  if (skode_seq(ctx)->text[pattern_pointer][0] != '\0') ctx->printf(ctx, " [%s] yt", skode_seq(ctx)->text[pattern_pointer]);
  ctx->printf(ctx, " # used:%d step:%d\n", skode_seq(ctx)->pattern_length[pattern_pointer], skode_seq(ctx)->pointer[pattern_pointer]);
  if (verbose) {
    int s = 0;
    while (s < len) {
      const char *line = seq_step_source(pattern_pointer, s);
      
      int is_blank = (line == NULL || line[0] == '\0' || strcmp(line, "-") == 0 || strcmp(line, "---") == 0);
      if (is_blank) {
        int count = 1;
        int end_s = s;
        while (end_s + 1 < len) {
          const char *next_line = seq_step_source(pattern_pointer, end_s + 1);
          if (next_line == NULL || next_line[0] == '\0' || strcmp(next_line, "-") == 0 || strcmp(next_line, "---") == 0) {
            count++;
            end_s++;
          } else {
            break;
          }
        }
        if (count > 1) {
          ctx->printf(ctx, "[] x%d # .. x%d", s, end_s);
          ctx->puts(ctx, "");
          s = end_s + 1;
          continue;
        }
      }      
      ctx->printf(ctx, "[%s] x%d", line, s);
      ctx->puts(ctx, "");
      s++;
    }
  }
  seq_edit_unlock();
}

#include "util.h"
static sben_t bench[BENLEN] = {};
static char _stats[65536] = "";

char *synth_stats(void) {
  char *ptr = _stats;
  *ptr = '\0';
  for (int i = 0; i < BENLEN; i++) {
    if (bench[i].state != BEN_B) continue;
    double dms = ts_diff_ns(&bench[i].a, &bench[i].b) / (double)NS_TO_MS;
    int n = sprintf(ptr, "# @%d %gms\n", bench[i].order, dms);
    ptr += n;
    bench[i].state = BEN_0;
  }
  return _stats;
}

