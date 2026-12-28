#include "skode-internal.h"
#include "recorder.h"

static int word_exec_DQ(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  int x = 0;
  if (argc > 0 && skode_double_to_int(arg[0], &x)) {
    seq_kill_by_tag(x);
  } else {
    seq_kill_all();
  }
  return 0;
}

static int word_exec_DO_q(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;
      if (argc && x>0) {
        event_program_t program;
        if (!skode_compile_scheduled(ctx, ands_string(ctx->parse), &program))
          return 0;
        int tag = 0;
        if (argc > 1) skode_double_to_int(arg[1], &tag);
        uint64_t qt = SAMPLE_COUNT_GET();
        skode_queue_program(&program, ctx->voice, qt, tag);
      } return 0;
}

static int word_exec_xg(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;

  return 0;
}

static int word_exec_y(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;
      if (argc && x >= 0 && x < PATTERNS_MAX) {
        int px = sk_container_xlat_pattern(ctx->container_id, x);
        if (px < 0) return -1;
        int old_p = ctx->pattern;
        ctx->pattern = px;
        scope_pattern_pointer = px;
        if (old_p != px && old_p >= 0 && skred_global_seq.control_events[px]) {
          skred_control_pattern_event(SKRED_CONTROL_EVENT_PATTERN_CHANGE, SAMPLE_COUNT_GET(), px, 0);
        }
      }
      return 0;
}

static int word_exec_ys_q(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;
      {
        int p = (argc && x >= 0 && x < PATTERNS_MAX) ? x : ctx->pattern;
        pattern_show(ctx, p, 1);
      }
      return 0;
}

static int word_exec_yt(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;
      if (ctx->pattern >= 0 && ctx->pattern < PATTERNS_MAX) {
        seq_edit_lock();
        skode_copy_string(skred_global_seq.text[ctx->pattern], TEXT_MAX, ands_string(ctx->parse));
        seq_edit_unlock();
      }
      return 0;
}

static int word_exec_ym(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;
      if (argc) {
        seq_mute_set(ctx->pattern, x);
        skred_control_pattern_event(SKRED_CONTROL_EVENT_MUTE_CHANGE, SAMPLE_COUNT_GET(), ctx->pattern, x);
      }
      return 0;
}

static int word_exec_yp(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;
      if (argc) {
        /* yp N  — set pattern N as master (use -1 to disable sync) */
        seq_master_pattern_set(x);
        // ctx->printf(ctx, "# master pattern: %d\n", seq_master_pattern_get());
      } else {
        /* yp    — query current master pattern */
        int mp = seq_master_pattern_get();
        if (mp < 0)
          ctx->printf(ctx, "# master pattern: disabled\n");
        else
          ctx->printf(ctx, "# master pattern: %d\n", mp);
      }
      return 0;
}

static int word_exec_Y(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;
      if (argc && x_valid && (x < 0 || x < PATTERNS_MAX)) {
        if (ctx->container_id >= 0) {
          if (x < 0) {
            const sk_container_t *c = sk_container_get(ctx->container_id);
            if (c) {
              for (int vp = 0; vp < (int)c->pattern_limit; vp++) {
                if (c->p_map[vp] >= 0) pattern_reset(c->p_map[vp]);
              }
            }
          } else {
            int px = sk_container_xlat_pattern(ctx->container_id, x);
            if (px < 0) return -1;
            pattern_reset(px);
          }
        } else {
          pattern_reset(x);
        }
      }
      return 0;
}

static int word_exec_z(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;
      if (argc) {
        seq_state_set(ctx->pattern, x);
      } else pattern_show(ctx, ctx->pattern, 1);
      return 0;
}

static int word_exec_zg(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;
      if (argc && x >= 0 && 1) {
        seq_step_goto(ctx->pattern, x);
      }
      return 0;
}

static int word_exec_zq(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;
      if (argc) {
        seq_state_queue(ctx->pattern, x);
        skred_control_pattern_event(SKRED_CONTROL_EVENT_PATTERN_QUEUE, SAMPLE_COUNT_GET(), ctx->pattern, x);
      }
      return 0;
}

static int word_exec_z_q(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;
      pattern_show(ctx, ctx->pattern, 1);
      return 0;
}

static int word_exec_Z(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;
      if (argc) {
        if (ctx->container_id >= 0) {
          sk_container_state_all_patterns(ctx->container_id, x, 0);
        } else {
          seq_state_all(x);
        }
      } else {
        ctx->printf(ctx, "M%g %g\n", tempo_bpm_get(), tempo_subdivision_get());
        for (int p = 0; p < PATTERNS_MAX; p++) {
          if (skred_global_seq.pattern_length[p] > 0 || skred_global_seq.text[p][0] != '\0')
            pattern_show(ctx, p, 0);
        }
      }
      return 0;
}

static int word_exec_Z_bang(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  (void)self; (void)ctx; (void)s; (void)arg; (void)argc;
  seq_rewind();
  return 0;
}

static int word_exec_z_q_bs_q(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;
  int count = 0;
  for (int p = 0; p < PATTERNS_MAX; p++) {
    int st = skode_seq(ctx)->state[p];
    int pend = skred_global_seq.pending_state[p];
    if (st != 0 || pend != 0) {
      count++;
      const char *lbl = skred_global_seq.text[p];
      if (pend != 0) {
        ctx->printf(ctx, "# y%d %%%d z%d (zq %d) ym%d yl%d%s%s%s\n",
          p, skred_global_seq.modulo[p] > 0 ? skred_global_seq.modulo[p] : 1, st, pend == 1 ? 1 : 0,
          skred_global_seq.mute[p], skred_global_seq.pattern_length[p],
          lbl[0] ? " [" : "", lbl[0] ? lbl : "", lbl[0] ? "]" : "");
      } else {
        ctx->printf(ctx, "# y%d %%%d z%d ym%d yl%d%s%s%s\n",
          p, skred_global_seq.modulo[p] > 0 ? skred_global_seq.modulo[p] : 1, st,
          skred_global_seq.mute[p], skred_global_seq.pattern_length[p],
          lbl[0] ? " [" : "", lbl[0] ? lbl : "", lbl[0] ? "]" : "");
      }
    }
  }
  if (!count) {
    ctx->printf(ctx, "# no running patterns\n");
  }
  return 0;
}

static int word_exec_Z_q(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;
      ctx->printf(ctx, "M%g %g\n", tempo_bpm_get(), tempo_subdivision_get());
      for (int p = 0; p < PATTERNS_MAX; p++) {
        if (skred_global_seq.pattern_length[p] > 0 || skred_global_seq.text[p][0] != '\0')
          pattern_show(ctx, p, 1);
      }
      return 0;
}

static int word_exec__qce(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;
      control_event_show(ctx, 0);
      return 0;
}

static int word_exec__qce_bang(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;
      skode_info(ctx, "# control events cleared:%d\n",
        skred_control_event_clear());
      return 0;
}

static int word_exec__qq(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;
      opcode_queue_show(ctx);
      return 0;
}

static int word_exec__qo(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;
      if (argc == 0) {
        opcode_queue_show(ctx);
      } else {
        if (!x_valid) {
          skode_err(ctx, "# invalid opcode pattern\n");
          return 0;
        }
        int pattern = x;
        int step = -1;
        if (pattern == -1) pattern = ctx->pattern;
        if (argc > 1 && !skode_double_to_int(arg[1], &step)) {
          skode_err(ctx, "# invalid opcode step\n");
          return 0;
        }
        opcode_pattern_show(ctx, pattern, step);
      }
      return 0;
}

static int word_exec__slashrg(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;
      {
        const char *filename = ands_string(ctx->parse);
        double max_seconds = argc ? arg[0] : 0.0;
        int channels = 0;
        if (argc > 1) {
          skode_double_to_int(arg[1], &channels);
        }
        if (!filename || filename[0] == '\0') {
          skode_err(ctx, "# /rg requires [filename]\n");
        } else if (!isfinite(max_seconds) || max_seconds < 0.0) {
          skode_err(ctx, "# /rg duration must be >= 0\n");
        } else if (channels != 0 && channels != 2 && channels != RECORD_CHANNELS) {
          skode_err(ctx, "# /rg channels must be 2 (stereo) or %d (multitrack)\n", RECORD_CHANNELS);
        } else if (recorder_start_channels(filename, max_seconds, channels) == 0) {
          const char *mode = (channels == 2) ? "stereo" : "multitrack";
          if (max_seconds > 0.0) {
            skode_info(ctx, "# recording [%s] (%s) max=%g seconds\n",
                       filename, mode, max_seconds);
          } else {
            skode_info(ctx, "# recording [%s] (%s)\n", filename, mode);
          }
        } else {
          skode_err(ctx, "# recording start failed [%s]\n", filename);
        }
      }
      return 0;
}

static int word_exec__slashrw(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;
      {
        const char *filename = ands_string(ctx->parse);
        double max_seconds = argc ? arg[0] : 0.0;
        if (!filename || filename[0] == '\0') {
          skode_err(ctx, "# /rw requires [filename]\n");
        } else if (!isfinite(max_seconds) || max_seconds < 0.0) {
          skode_err(ctx, "# /rw duration must be >= 0\n");
        } else if (recorder_start_channels(filename, max_seconds, 2) == 0) {
          if (max_seconds > 0.0) {
            skode_info(ctx, "# recording [%s] (stereo) max=%g seconds\n",
                       filename, max_seconds);
          } else {
            skode_info(ctx, "# recording [%s] (stereo)\n", filename);
          }
        } else {
          skode_err(ctx, "# recording start failed [%s]\n", filename);
        }
      }
      return 0;
}

static int word_exec__slashrs(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;
      if (recorder_stop() == 0) {
        skode_info(ctx, "# recording stopped\n");
      } else {
        skode_err(ctx, "# recording stop failed\n");
      }
      return 0;
}

static int word_exec__slashr_q(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;
      {
        const char *state = "unknown";
        switch (recorder_state()) {
          case RECORDER_STOPPED: state = "stopped"; break;
          case RECORDER_RECORDING: state = "recording"; break;
          case RECORDER_STOPPING: state = "stopping"; break;
          case RECORDER_ERROR: state = "error"; break;
        }
        ctx->printf(ctx, "# recorder state=%s channels=%d frames=%llu dropped=%llu\n",
                    state,
                    recorder_channels(),
                    (unsigned long long)recorder_frames_written(),
                    (unsigned long long)recorder_dropped_frames());
      }
      return 0;
}

static int word_exec__slashr(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;
      {
        int wave_slot = EXT_SAMPLE_000;
        int one_shot = 1;
        int channel = -1;
        if (argc && !skode_double_to_int(arg[0], &wave_slot)) return 0;
        if (argc > 1 &&
            (!skode_double_to_int(arg[1], &one_shot) ||
             (one_shot != 0 && one_shot != 1))) {
          skode_err(ctx, "# /r mode must be 0=cycle or 1=one-shot\n");
          return 0;
        }
        if (argc > 2 && !skode_double_to_int(arg[2], &channel)) return 0;
        if (argc > 3) {
          skode_err(ctx, "# usage: /r slot[,mode[,channel]]\n");
          return 0;
        }
        rec_load(ctx, wave_slot, one_shot, channel, 0);
      }
      return 0;
                        //              x/0  1     2        3
                        //              300  rate one-shot offset
}

static int word_exec__slashcer(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;
      if (argc && x_valid) skred_control_response_set_enabled(x != 0);
      ctx->printf(ctx, "%s", skred_control_response_status());
      return 0;
}

static int word_exec__slashce_q(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;
      ctx->printf(ctx, "%s", skred_control_response_status());
      return 0;
}

static int word_exec__slashce_bang(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;
      if (argc == 0) {
        if (ctx->container_id >= 0) {
          skred_control_response_free_ctr(ctx->container_id);
        } else {
          skred_control_response_clear();
        }
        skode_info(ctx, "# ce bindings cleared\n");
      } else if (argc > 1 && x_valid) {
        int key;
        if (skode_double_to_int(arg[1], &key)) {
          int removed = skred_control_response_remove_ctr((uint32_t)x, key,
              ctx->container_id);
          skode_info(ctx, "# ce bindings removed %d\n", removed);
        }
      }
      return 0;
}

static int word_exec__slashceb(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;
      if (argc > 1 && x_valid && ands_string_len(ctx->parse) > 0) {
        int key;
        if (skode_double_to_int(arg[1], &key) &&
            skred_control_response_bind_ctr((uint32_t)x, key,
              ands_string(ctx->parse), ctx->container_id, ctx->container_gen) == 0) {
          (void)skred_control_dispatch_start();
          skode_debug(ctx, "# ce bound %d,%d -> %s\n", x, key, ands_string(ctx->parse));
        } else {
          skode_err(ctx, "# ce binding failed\n");
        }
      } else {
        skode_err(ctx, "# usage: [skode-command] /ceb type key\n");
      }
      return 0;
}

static int word_exec__slashcex(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;
      if (argc > 2 && x_valid) {
        int index, type, key;
        char command[STRING_BUF_LEN];
        if (skode_double_to_int(arg[0], &index) &&
            skode_double_to_int(arg[1], &type) &&
            skode_double_to_int(arg[2], &key) &&
            sk_container_evt_copy(ctx->container_id, index, command, sizeof(command)) == 0 &&
            command[0] != '\0' &&
            skred_control_response_bind_ctr((uint32_t)type, key, command,
              ctx->container_id, ctx->container_gen) == 0) {
          (void)skred_control_dispatch_start();
          skode_debug(ctx, "# ce bound %d,%d -> %s\n", type, key, command);
        } else {
          skode_err(ctx, "# ce binding failed\n");
        }
      } else {
        skode_err(ctx, "# usage: /cex external type key\n");
      }
      return 0;
}

static int word_exec__gtr(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;
      if (!ands_string_fresh(ctx->parse) ||
          !ands_string(ctx->parse)[0]) {
        skode_err(ctx, "# >r requires [filename]\n");
      } else {
        int state = atomic_load_int(&sampling.state);
        if (state != SAMPLE_STATE_COMPLETE) {
          skode_err(ctx, "# recording buffer is not complete\n");
        } else {
          skode_write_wav(ctx, ands_string(ctx->parse),
                          sampling.where, sampling.len,
                          sampling.channels == 2 ? 2 : 1,
                          MAIN_SAMPLE_RATE, 1);
        }
      }
      return 0;
}

static int word_exec__hatr(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;

  return 0;
}

static int word_exec__ltr(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;
      if (argc && isfinite(arg[0]) && arg[0] > 0.0 &&
          arg[0] <= (double)(INT_MAX / AUDIO_CHANNELS) / MAIN_SAMPLE_RATE) {
        int source = SAMPLE_SOURCE_DRY;
        int sample_voice = -1;
        if (argc > 1 && !skode_double_to_int(arg[1], &source)) {
          skode_err(ctx, "# <r source must be 0=dry, 1=voice, 2=master, or 3=input\n");
          return 0;
        }
        if (source < SAMPLE_SOURCE_DRY || source > SAMPLE_SOURCE_INPUT) {
          skode_err(ctx, "# <r source must be 0=dry, 1=voice, 2=master, or 3=input\n");
          return 0;
        }
        if (source == SAMPLE_SOURCE_VOICE) {
          if (argc != 3 ||
              !skode_double_to_int(arg[2], &sample_voice) ||
              !skode_voice_valid(sample_voice)) {
            skode_err(ctx, "# usage: <r seconds,1,voice\n");
            return 0;
          }
        } else if (argc > 2) {
          skode_err(ctx, "# usage: <r seconds[,source[,voice]]\n");
          return 0;
        }
        if (!skode_sample_go((int)(arg[0] * (double)MAIN_SAMPLE_RATE),
                             source, sample_voice)) {
          skode_err(ctx, "# recording buffer busy or allocation failed\n");
        }
      } else {
        int state = atomic_load_int(&sampling.state);
        ctx->printf(ctx, "# sample state=%d source=%d voice=%d remaining=%d frames=%d channels=%d\n",
                    state, sampling.source, sampling.source_voice,
                    atomic_load_int(&sampling.frames),
                    state == SAMPLE_STATE_COMPLETE ? sampling.len : 0,
                    sampling.channels);
      }
      return 0;
}

static int word_exec__pct(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;
      if (argc) seq_modulo_set(ctx->pattern, x);
      return 0;
}

int skode_exec_DO_q(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec_DO_q(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_DQ(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec_DQ(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_xg(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec_xg(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_ys_q(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec_ys_q(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_yt(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec_yt(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_z_q(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec_z_q(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_z_q_bs_q(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec_z_q_bs_q(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_Z_q(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec_Z_q(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_qce(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec__qce(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_qce_bang(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec__qce_bang(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_qq(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec__qq(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_qo(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec__qo(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_slashrg(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec__slashrg(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_slashrw(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec__slashrw(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_slashrs(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec__slashrs(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_slashr_q(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec__slashr_q(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_slashr(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec__slashr(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_slashcer(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec__slashcer(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_slashce_q(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec__slashce_q(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_slashce_bang(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec__slashce_bang(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_slashceb(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec__slashceb(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_slashcex(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec__slashcex(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_gtr(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec__gtr(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_hatr(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec__hatr(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_ltr(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec__ltr(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_y(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec_y(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_ym(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec_ym(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_zg(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec_zg(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_zq(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec_zq(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_Z_bang(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec_Z_bang(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_pct(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec__pct(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_z(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec_z(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_Z(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec_Z(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_yp(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec_yp(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_Y(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec_Y(NULL, ctx, s, (double*)arg, argc);
}

void skode_register_words_seq(skode_vocab_t *vocab) {
  (void)vocab;
  /* All sequencer/recording words migrated to .def files in schema/opcodes/ */
}

static int skode_module_seq_reg(skode_vm_t *vm, void *ctx) {
  (void)ctx;
  skode_t *sctx = (skode_t *)vm;
  skode_register_words_seq(sctx ? sctx->vocab : NULL);
  return 0;
}

const skode_module_desc_t *skode_module_seq(void) {
  static const skode_module_desc_t desc = {
    .name = "seq",
    .abi_version = SKODE_MODULE_ABI_VERSION,
    .register_words = skode_module_seq_reg,
    .ctx = NULL,
  };
  return &desc;
}
