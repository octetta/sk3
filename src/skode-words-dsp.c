#include "skode-internal.h"

static inline int xlat_dsp_voice(const skode_t *ctx, int v) {
  if (v < 0) return v;
  return sk_container_xlat_voice(ctx ? ctx->container_id : -1, v);
}

static inline int xlat_dsp_wave(const skode_t *ctx, int w) {
  if (w < 0) return w;
  return sk_container_xlat_wave(ctx ? ctx->container_id : -1, w);
}
#include "scope-ipc.h"
#include "sk_dsp.h"
#include "automation-runtime.h"

static int word_exec_cte(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  (void)self; (void)atom; (void)voice; (void)arg; (void)argc;
  double *data = s ? ands_data(s) : NULL;
  int len = s ? ands_data_len(s) : 0;
  if (len > 0) {
      sk3_env_multistage_set(voice, 3, SYNTH_OP_CZ_ENV, data, len);
      SK_ENG_SV(skode_eng(ctx)).use_cz_envelope[voice] = 1;
  }
  return 0;
}

static int word_exec_ft(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;
      if (argc == 0) {
        sk3_env_adsr_set(voice, 1, SYNTH_OP_FILTER_ENV, 0.0f, 0.0f, 1.0f, 0.0f, 0);
        SK_ENG_SV(skode_eng(ctx)).use_filter_envelope[voice] = 0;
      } else if (argc >= 2) {
        float a = (float)arg[0];
        float d = (float)arg[1];
        float s = (argc > 2) ? (float)arg[2] : 0.0f;
        float r = (argc > 3) ? (float)arg[3] : 0.0f;
        sk3_env_adsr_set(voice, 1, SYNTH_OP_FILTER_ENV, a, d, s, r, 0);
        SK_ENG_SV(skode_eng(ctx)).use_filter_envelope[voice] = !(a==0 && d==0 && s==1 && r==0);
      }
      return 0;
}

static int word_exec_fte(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  (void)self; (void)atom; (void)voice; (void)arg; (void)argc;
  double *data = s ? ands_data(s) : NULL;
  int len = s ? ands_data_len(s) : 0;
  if (len > 0) {
      sk3_env_multistage_set(voice, 1, SYNTH_OP_FILTER_ENV, data, len);
      SK_ENG_SV(skode_eng(ctx)).use_filter_envelope[voice] = 1;
  }
  return 0;
}

static int word_exec_fd(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;
      if (argc) SK_ENG_SV(skode_eng(ctx)).filter_env_depth[voice] = arg[0];
      return 0;
}

static int word_exec_G(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;
      if (argc) {
        for (int i = 0; i < SYNTH_VOICE_LINKS_MAX; i++) {
          int link;
          if (i < argc && skode_double_to_int(arg[i], &link) &&
              (link = xlat_dsp_voice(ctx, link)) >= 0 && skode_voice_valid(link))
            SK_ENG_SV(skode_eng(ctx)).link_midi[i][voice] = (float)link;
          else
            SK_ENG_SV(skode_eng(ctx)).link_midi[i][voice] = -1.0f;
        }
      }
      return 0;
}

static int word_exec_h(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;
      if (argc > 0) {
        float ratio = (float)arg[0];
        int mode = SK_ENG_SV(skode_eng(ctx)).sample_hold_mode[voice];
        if (argc > 1 && isfinite(arg[1])) mode = (int)arg[1];
        SK_ENG_SV(skode_eng(ctx)).sample_hold_ratio[voice] = ratio;
        SK_ENG_SV(skode_eng(ctx)).sample_hold_mode[voice] = mode;
      }
      return 0;
}

static int word_exec_H(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;
      if (argc) {
        for (int i = 0; i < SYNTH_VOICE_LINKS_MAX; i++) {
          int link;
          if (i < argc && skode_double_to_int(arg[i], &link) &&
              (link = xlat_dsp_voice(ctx, link)) >= 0 && skode_voice_valid(link))
            SK_ENG_SV(skode_eng(ctx)).link_velo[i][voice] = (float)link;
          else
            SK_ENG_SV(skode_eng(ctx)).link_velo[i][voice] = -1.0f;
        }
      }
      return 0;
    // TODO re-allocate the data/array buffer with the arg
}

static int word_exec_L(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;
      if (argc) {
        double seconds = arg[0];
        if (!isfinite(seconds) || seconds <= 0.0) {
          SK_ENG_SV(skode_eng(ctx)).link_trig[voice] = -1.0f;
          SK_ENG_SV(skode_eng(ctx)).link_trig_samp[voice] = 0;
        } else {
          long double samples = (long double)seconds * (long double)MAIN_SAMPLE_RATE;
          SK_ENG_SV(skode_eng(ctx)).link_trig[voice] = (float)seconds;
          SK_ENG_SV(skode_eng(ctx)).link_trig_samp[voice] =
            samples >= (long double)UINT64_MAX ? UINT64_MAX : (uint64_t)samples;
        }
      }
      return 0;
}

static int word_exec_J(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;
      if (argc > 0) {
        int mode = (int)x;
        int character = SK_ENG_SV(skode_eng(ctx)).filter_mode[voice] / 10;
        if (argc > 1 && isfinite(arg[1])) character = (int)arg[1];
        SK_ENG_SV(skode_eng(ctx)).filter_mode[voice] = (character * 10) + (mode % 10);
        mmf_set_params(skode_eng(ctx), voice,
          SK_ENG_SV(skode_eng(ctx)).filter_freq[voice],
          SK_ENG_SV(skode_eng(ctx)).filter_res[voice]);
      }
      return 0;
}

static int word_exec_K(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;
      if (argc) { mmf_set_freq(skode_eng(ctx), voice, arg[0]); }
      return 0;
}

static int word_exec____l(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;
      if (argc) {
        float vel = ands_is_tie(arg[0]) ? skode_double_to_float_note(arg[0]) : (float)arg[0];
        envelope_velocity(voice, vel);
      }
      return 0;
}
static int word_exec_O(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  (void)self; (void)atom; (void)voice;
  for (int i = 0; i < SK_ENG_CFG_C(skode_eng(ctx)).voice_max; i++) {
    envelope_velocity(i, 0.0);
  }
  return 0;
}

static int word_exec_ds(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;
      if (argc) delay_send_set(skode_eng(ctx), voice, arg[0]);
      return 0;
}

static int word_exec_DG(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;
      {
        int bus = 1;
        int bits, native;
        if (argc > 0) skode_double_to_int(arg[0], &bus);
        delay_grit_get(skode_eng(ctx), bus, &bits, &native);
        if (argc > 1 && isfinite(arg[1])) skode_double_to_int(arg[1], &bits);
        if (argc > 2 && isfinite(arg[2])) skode_double_to_int(arg[2], &native);
        delay_grit_set(skode_eng(ctx), bus, bits, native);
      }
      return 0;
}

static int word_exec_DL(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;
      {
        int bus = 1;
        int coarse, fine, feedback, mod_freq, mod_depth, level;
        if (argc > 0) skode_double_to_int(arg[0], &bus);
        delay_params_get(skode_eng(ctx), bus, &coarse, &fine, &feedback, &mod_freq, &mod_depth, &level);
        if (argc > 1 && isfinite(arg[1])) skode_double_to_int(arg[1], &coarse);
        if (argc > 2 && isfinite(arg[2])) skode_double_to_int(arg[2], &fine);
        if (argc > 3 && isfinite(arg[3])) skode_double_to_int(arg[3], &feedback);
        if (argc > 4 && isfinite(arg[4])) skode_double_to_int(arg[4], &mod_freq);
        if (argc > 5 && isfinite(arg[5])) skode_double_to_int(arg[5], &mod_depth);
        if (argc > 6 && isfinite(arg[6])) skode_double_to_int(arg[6], &level);
        delay_params_set(skode_eng(ctx), bus, coarse, fine, feedback, mod_freq, mod_depth, level);
      }
      return 0;
}

static int word_exec_DL_q(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;
      if (argc) {
        int bus = 1;
        skode_double_to_int(arg[0], &bus);
        ctx->printf(ctx, "%s", delay_bus_format(bus));
      } else {
        ctx->printf(ctx, "%s", delay_format());
      }
      return 0;
}

static int word_exec_DD(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;
      {
        int bus = 1;
        int damping, hp;
        if (argc > 0) skode_double_to_int(arg[0], &bus);
        delay_damping_get(skode_eng(ctx), bus, &damping, &hp);
        if (argc > 1 && isfinite(arg[1])) skode_double_to_int(arg[1], &damping);
        if (argc > 2 && isfinite(arg[2])) skode_double_to_int(arg[2], &hp);
        delay_damping_set(skode_eng(ctx), bus, damping, hp);
      }
      return 0;
}

static int word_exec_DF(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;
      {
        int bus = 1;
        int on;
        if (argc > 0) skode_double_to_int(arg[0], &bus);
        on = delay_freeze_get(skode_eng(ctx), bus);
        if (argc > 1 && isfinite(arg[1])) skode_double_to_int(arg[1], &on);
        delay_freeze_set(skode_eng(ctx), bus, on);
      }
      return 0;
}

static int word_exec_DP(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;
      {
        int bus = 1;
        int on;
        if (argc > 0) skode_double_to_int(arg[0], &bus);
        on = delay_pingpong_get(skode_eng(ctx), bus);
        if (argc > 1 && isfinite(arg[1])) skode_double_to_int(arg[1], &on);
        delay_pingpong_set(skode_eng(ctx), bus, on);
      }
      return 0;
}

static int word_exec_DT(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;
      if (argc == 2) {
        int bus;
        if (skode_double_to_int(arg[0], &bus) && isfinite(arg[1]))
          delay_time_ms_set(skode_eng(ctx), bus, (float)arg[1]);
      }
      return 0;
}

static int word_exec_DS(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;
      if (argc == 3) {
        int bus;
        if (skode_double_to_int(arg[0], &bus) && isfinite(arg[1]) && isfinite(arg[2]))
          delay_time_sync_set(skode_eng(ctx), bus, (float)arg[1], (float)arg[2]);
      }
      return 0;
}

static int word_exec_GS(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;
      int level = (argc > 0 && x_valid && x > 0) ? x : (argc > 0 && arg[0] > 0.0 ? 1 : 0);
      global_status_show(ctx, level);
      return 0;
}

static int word_exec_q(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;
      if (argc > 0) {
        int bits = (int)x;
        int curve = SK_ENG_SV(skode_eng(ctx)).quantize[voice] / 100;
        if (argc > 1 && isfinite(arg[1])) curve = (int)arg[1];
        wave_quant(voice, (curve * 100) + (bits % 100));
      }
      return 0;
}

static int word_exec_Q(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;
      if (argc) { mmf_set_res(skode_eng(ctx), voice, arg[0]); }
      return 0;
}

static int word_exec_r(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;
      if (argc) synth_record_track_set(voice, x);
      return 0;
}

static int word_exec_rt(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;
      if (argc && x > 0 && x <= RECORD_TRACK_MAX) {
        synth_track_name_set(x, ands_string(ctx->parse));
        #ifdef SCOPE
        scope_ipc_track_metadata_set(x, synth_track_name_get(x),
          synth_track_volume_db_get(x));
        #endif
      }
      return 0;
}

static int word_exec_rv(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;
      if (argc > 1 && x > 0 && x <= RECORD_TRACK_MAX) {
        synth_track_volume_set(x, arg[1]);
        #ifdef SCOPE
        scope_ipc_track_metadata_set(x, synth_track_name_get(x),
          synth_track_volume_db_get(x));
        #endif
      }
      return 0;
}

static int word_exec_te(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  (void)self; (void)atom; (void)voice; (void)arg; (void)argc;
  double *data = s ? ands_data(s) : NULL;
  int len = s ? ands_data_len(s) : 0;
  if (len > 0) {
      SK_ENG_SV(skode_eng(ctx)).amp_envelope_mode[voice] = 0;
      sk3_env_multistage_set(voice, 0, SYNTH_OP_AMP_ENV, data, len);
      auto_lane_set_one_shot(voice, 0, false);
      SK_ENG_SV(skode_eng(ctx)).use_amp_envelope[voice] = 1;
  }
  return 0;
}

static int word_exec_vc(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;
      if (argc) voice_control_events_set(voice, x != 0);
      return 0;
}

static int word_exec_V(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;
      if (argc) {
        volume_set(arg[0]);
        #ifdef SCOPE
        scope_ipc_track_metadata_set(0, synth_track_name_get(0),
          synth_track_volume_db_get(0));
        #endif
      }
      return 0;
}

static int word_exec_vt(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;
      skode_copy_string(SK_ENG_SV(skode_eng(ctx)).text[voice], TEXT_MAX, ands_string(ctx->parse));
      return 0;
}

static int word_exec_WL(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;
      if (argc > 2 && x_valid && (x = xlat_dsp_wave(ctx, x)) >= 0 && skode_wave_valid(x)) {
        int start, end;
        if (skode_double_to_int(arg[1], &start) &&
            skode_double_to_int(arg[2], &end)) {
          wave_loop_points_set(x, start, end);
        }
      }
      return 0;
}

static int word_exec_VS(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;
      if (argc >= 2) {
        int start, end;
        if (skode_double_to_int(arg[0], &start) &&
            skode_double_to_int(arg[1], &end)) {
          if (voice_wave_range_set(voice, start, end) != 0) {
            skode_err(ctx,
              "# VS rejected for v%d: %d..%d must be within 0..%d\n",
              voice, start, end, SK_ENG_SV(skode_eng(ctx)).table_size[voice]);
          }
        }
      } else if (argc == 0) {
        voice_wave_range_reset(voice);
      }
      return 0;
}

static int word_exec_VL(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;
      if (argc >= 2) {
        int start, end;
        if (skode_double_to_int(arg[0], &start) &&
            skode_double_to_int(arg[1], &end)) {
          if (voice_loop_points_set(voice, start, end) != 0) {
            skode_err(ctx,
              "# VL rejected for v%d: %d..%d must be within VS %d..%d\n",
              voice, start, end, SK_ENG_SV(skode_eng(ctx)).wave_range_start[voice],
              SK_ENG_SV(skode_eng(ctx)).wave_range_end[voice]);
          }
        }
      } else if (argc == 0) {
        voice_loop_points_reset(voice);
      }
      return 0;
}

static int word_exec_VC(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  (void)self; (void)atom;
  int wave = SK_ENG_SV(skode_eng(ctx)).wave_table_index[voice];

  if (!skode_wave_valid(wave) || !SK_ENG_SW(skode_eng(ctx)).cues || !SK_ENG_SW(skode_eng(ctx)).num_cues || !SK_ENG_SW(skode_eng(ctx)).cues[wave]) {
    if (argc == 0) voice_wave_range_reset(voice);
    return 0;
  }

  if (argc >= 1) {
    int cue_idx;
    if (skode_double_to_int(arg[0], &cue_idx)) {
      if (cue_idx >= 0 && cue_idx < SK_ENG_SW(skode_eng(ctx)).num_cues[wave]) {
        sk_cue_t *c = &SK_ENG_SW(skode_eng(ctx)).cues[wave][cue_idx];
        int start = (int)c->start;
        int end = (int)c->end;
        if (end <= start) end = SK_ENG_SW(skode_eng(ctx)).size[wave];
        voice_wave_range_set(voice, start, end);
        if (c->type == SK_CUE_LOOP_SUSTAIN || c->type == SK_CUE_LOOP_RELEASE) {
          voice_loop_points_set(voice, (int)c->start, (int)c->end);
        }
      } else {
        skode_err(ctx, "# cue index %d out of range (0..%d)\n", cue_idx, SK_ENG_SW(skode_eng(ctx)).num_cues[wave] - 1);
      }
    }
  } else if (ands_string_fresh(ctx->parse) && strlen(ands_string(ctx->parse)) > 0) {
    const char *label = ands_string(ctx->parse);
    int found = 0;
    for (int i = 0; i < SK_ENG_SW(skode_eng(ctx)).num_cues[wave]; i++) {
      if (strcmp(SK_ENG_SW(skode_eng(ctx)).cues[wave][i].label, label) == 0) {
        sk_cue_t *c = &SK_ENG_SW(skode_eng(ctx)).cues[wave][i];
        int start = (int)c->start;
        int end = (int)c->end;
        if (end <= start) end = SK_ENG_SW(skode_eng(ctx)).size[wave];
        voice_wave_range_set(voice, start, end);
        if (c->type == SK_CUE_LOOP_SUSTAIN || c->type == SK_CUE_LOOP_RELEASE) {
          voice_loop_points_set(voice, (int)c->start, (int)c->end);
        }
        found = 1;
        break;
      }
    }
    if (!found) {
      skode_err(ctx, "# cue label '%s' not found on wave %d\n", label, wave);
    }
  } else {
    voice_wave_range_reset(voice);
  }
  return 0;
}

static int word_exec_ca(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  (void)self;
  (void)s;
  int voice = ctx->voice;
  int slot = -1;
  int start = 0;
  int end = 0;

  if (argc >= 3) {
    if (!skode_double_to_int(arg[0], &slot) ||
        !skode_double_to_int(arg[1], &start) ||
        !skode_double_to_int(arg[2], &end)) {
      return 0;
    }
  } else if (argc == 2) {
    slot = SK_ENG_SV(skode_eng(ctx)).wave_table_index[voice];
    if (!skode_double_to_int(arg[0], &start) ||
        !skode_double_to_int(arg[1], &end)) {
      return 0;
    }
  } else if (argc == 1) {
    slot = SK_ENG_SV(skode_eng(ctx)).wave_table_index[voice];
    if (!skode_double_to_int(arg[0], &start)) return 0;
    end = start;
  } else {
    return 0;
  }

  if (!skode_wave_valid(slot) || !SK_ENG_SW(skode_eng(ctx)).data[slot] || SK_ENG_SW(skode_eng(ctx)).size[slot] <= 0) {
    skode_err(ctx, "# invalid wavetable slot %d for ca\n", slot);
    return 0;
  }

  const char *label = NULL;
  if (ands_string_fresh(ctx->parse) && ands_string(ctx->parse)[0]) {
    label = ands_string(ctx->parse);
  }

  int type = (end > start) ? SK_CUE_SLICE : SK_CUE_POINT;
  int idx = wave_cue_add(slot, (uint32_t)(start < 0 ? 0 : start),
                         (uint32_t)(end < 0 ? 0 : end), label, type);
  if (idx < 0) {
    skode_err(ctx, "# failed to add cue to w%d\n", slot);
    return 0;
  }

  const char *lbl = SK_ENG_SW(skode_eng(ctx)).cues[slot][idx].label;
  if (end > start) {
    skode_info(ctx, "# cue %d added to w%d: %s@%u..%u (slice)\n",
               idx, slot, lbl, SK_ENG_SW(skode_eng(ctx)).cues[slot][idx].start, SK_ENG_SW(skode_eng(ctx)).cues[slot][idx].end);
  } else {
    skode_info(ctx, "# cue %d added to w%d: %s@%u\n",
               idx, slot, lbl, SK_ENG_SW(skode_eng(ctx)).cues[slot][idx].start);
  }
  return 0;
}

static int word_exec_cc(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  (void)self;
  (void)s;
  int voice = ctx->voice;
  int slot = SK_ENG_SV(skode_eng(ctx)).wave_table_index[voice];

  if (argc >= 1) {
    if (!skode_double_to_int(arg[0], &slot)) return 0;
  }

  if (!skode_wave_valid(slot)) {
    skode_err(ctx, "# invalid wavetable slot %d for cc\n", slot);
    return 0;
  }

  wave_cue_clear(slot);
  skode_info(ctx, "# cleared cues on w%d\n", slot);
  return 0;
}

static int word_exec_VW(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;
      {
        int target_voice = voice;
        int w = WAVE_DISPLAY_DEFAULT_WIDTH;
        int h = WAVE_DISPLAY_DEFAULT_HEIGHT;
        if (argc == 1) {
          int parsed_voice;
          if (skode_double_to_int(arg[0], &parsed_voice)) target_voice = parsed_voice;
        } else if (argc == 2) {
          w = wave_display_dim(arg[0], w, WAVE_DISPLAY_MIN_WIDTH, WAVE_DISPLAY_MAX_WIDTH);
          h = wave_display_dim(arg[1], h, WAVE_DISPLAY_MIN_HEIGHT, WAVE_DISPLAY_MAX_HEIGHT);
        } else if (argc >= 3) {
          int parsed_voice;
          if (skode_double_to_int(arg[0], &parsed_voice)) target_voice = parsed_voice;
          w = wave_display_dim(arg[1], w, WAVE_DISPLAY_MIN_WIDTH, WAVE_DISPLAY_MAX_WIDTH);
          h = wave_display_dim(arg[2], h, WAVE_DISPLAY_MIN_HEIGHT, WAVE_DISPLAY_MAX_HEIGHT);
        }
        if (target_voice >= 0 && target_voice < SK_ENG_CFG_C(skode_eng(ctx)).voice_max) {
          int wave = SK_ENG_SV(skode_eng(ctx)).wave_table_index[target_voice];
          if (skode_wave_valid(wave)) {
            // ctx->printf(ctx, "# wave [%d..%d)\n", SK_ENG_SV(skode_eng(ctx)).wave_range_start[target_voice], SK_ENG_SV(skode_eng(ctx)).wave_range_end[target_voice]);
            char label[96];
            snprintf(label, sizeof(label), "voice %d wave %d%s", target_voice, wave,
                     (SK_ENG_SV(skode_eng(ctx)).paused && SK_ENG_SV(skode_eng(ctx)).paused[target_voice]) ? " [PAUSED]" : "");
            wavetable_waveform_show_ex(ctx, wave, w, h,
              SK_ENG_SV(skode_eng(ctx)).loop_start[target_voice], SK_ENG_SV(skode_eng(ctx)).loop_end[target_voice],
              (int)SK_ENG_SV(skode_eng(ctx)).phase[target_voice], target_voice, label);
          }
        }
      }
      return 0;
}

static int word_exec_w_gtd(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;
      if (x_valid && (x = xlat_dsp_wave(ctx, x)) >= 0 && skode_wave_valid(x) && SK_ENG_SW(skode_eng(ctx)).data[x] && SK_ENG_SW(skode_eng(ctx)).size[x] > 0) {
        if (SK_ENG_SW(skode_eng(ctx)).size[x] > ands_data_cap(ctx->parse)) ands_data_resize(ctx->parse, SK_ENG_SW(skode_eng(ctx)).size[x]);
        double *data = ands_data(ctx->parse);
        if (!data || SK_ENG_SW(skode_eng(ctx)).size[x] > ands_data_cap(ctx->parse)) return 0;
        for (int i=0; i<SK_ENG_SW(skode_eng(ctx)).size[x]; i++) data[i] = SK_ENG_SW(skode_eng(ctx)).data[x][i];
        ands_data_len_set(ctx->parse, SK_ENG_SW(skode_eng(ctx)).size[x]);
      }
      return 0;
}

static int word_exec_w_gtr(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;
      if (x_valid && (x = xlat_dsp_wave(ctx, x)) >= 0 && skode_wave_valid(x) && SK_ENG_SW(skode_eng(ctx)).data[x] && SK_ENG_SW(skode_eng(ctx)).size[x] > 0) {
        int valid = 1;
        int sample_state = atomic_load_int(&sampling.state);
        if (sample_state == SAMPLE_STATE_ARMED ||
            sample_state == SAMPLE_STATE_RECORDING) {
          valid = 0;
          skode_err(ctx, "# recording buffer busy\n");
        } else if (SK_ENG_SW(skode_eng(ctx)).size[x] > sampling.capacity) {
          skode_sample_alloc(SK_ENG_SW(skode_eng(ctx)).size[x]);
          valid = sampling.where != NULL && sampling.capacity >= SK_ENG_SW(skode_eng(ctx)).size[x];
        }
        if (valid) {
          sampling.offset = 0;
          sampling.trim = 0;
          for (int i=0; i<SK_ENG_SW(skode_eng(ctx)).size[x]; i++) sampling.where[i] = SK_ENG_SW(skode_eng(ctx)).data[x][i];
          sampling.len = SK_ENG_SW(skode_eng(ctx)).size[x];
          sampling.channels = 1;
          atomic_store_int(&sampling.state, SAMPLE_STATE_COMPLETE);
        }
      }
      return 0;
}

static int word_exec_w_gtw(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;
      if (!ands_string(ctx->parse) || !ands_string(ctx->parse)[0]) {
        skode_err(ctx, "# w>w requires [filename]\n");
      } else if (!x_valid || (x = xlat_dsp_wave(ctx, x)) < 0 || !skode_wave_valid(x) ||
                 !SK_ENG_SW(skode_eng(ctx)).data[x] || SK_ENG_SW(skode_eng(ctx)).size[x] <= 0) {
        skode_err(ctx, "# invalid wavetable for w>w\n");
      } else {
        skode_export_wave_wav(ctx, ands_string(ctx->parse), x);
      }
      return 0;
}

static int word_exec_w_bang(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;
      {
        if (atomic_load_int(&sampling.state) != SAMPLE_STATE_COMPLETE ||
            !sampling.where || sampling.offset < 0 || sampling.trim < 0 ||
            sampling.offset > sampling.len ||
            sampling.trim > sampling.len - sampling.offset) {
          skode_err(ctx, "# invalid recording bounds\n");
          return 0;
        }
        int channels = sampling.channels == 2 ? 2 : 1;
        int new_len = sampling.len - sampling.offset - sampling.trim;
        memmove(sampling.where,
                sampling.where + (size_t)sampling.offset * channels,
                (size_t)new_len * channels * sizeof(float));
        sampling.len = new_len;
        sampling.trim = 0;
        sampling.offset = 0;
      }
      return 0;
}

static int word_exec_w_star(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;
      if (atomic_load_int(&sampling.state) == SAMPLE_STATE_COMPLETE) {
        sampling.offset = 0;
        sampling.trim = 0;
      } else {
        skode_err(ctx, "# recording buffer is not complete\n");
      }
      return 0;
}

static int word_exec_w_gt(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;
      if (atomic_load_int(&sampling.state) != SAMPLE_STATE_COMPLETE) {
        skode_err(ctx, "# recording buffer is not complete\n");
        return 0;
      }
      if (argc == 0) x = 1;
      if (argc == 0 || x_valid) {
        long long next = (long long)sampling.offset + x;
        if (next < 0) next = 0;
        if (next > sampling.len) next = sampling.len;
        sampling.offset = (int)next;
        if (sampling.trim > sampling.len - sampling.offset)
          sampling.trim = sampling.len - sampling.offset;
      }
      return 0;
}

static int word_exec_w_lt(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;
      if (atomic_load_int(&sampling.state) != SAMPLE_STATE_COMPLETE) {
        skode_err(ctx, "# recording buffer is not complete\n");
        return 0;
      }
      if (argc == 0) x = 1;
      if (argc == 0 || x_valid) {
        long long next = (long long)sampling.trim + x;
        int max_trim = sampling.len - sampling.offset;
        if (max_trim < 0) max_trim = 0;
        if (next < 0) next = 0;
        if (next > max_trim) next = max_trim;
        sampling.trim = (int)next;
      }
      return 0;
}

static int word_exec_w_lt_gt(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;
      {
        float arg0 = -1;
        float arg1 = -1;
        int margin = 0;
        if (argc > 0) arg0 = arg[0];
        if (argc > 1) arg1 = arg[1];
        if (argc > 2) skode_double_to_int(arg[2], &margin);
        record_find_trim(argc, arg0, arg1, margin);
      }
      return 0;
}

static int word_exec_W(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;
      if (argc) {
        int w = WAVE_DISPLAY_DEFAULT_WIDTH;
        int h = WAVE_DISPLAY_DEFAULT_HEIGHT;
        int m = 0;
        int wave_max = SK_ENG_CFG_C(skode_eng(ctx)).wave_table_max - 1;
        int show_record_buffer = (arg[0] < 0 || isnan(arg[0]));
        if (show_record_buffer) {
          if (argc > 1) {
            w = wave_display_dim(arg[1], w, WAVE_DISPLAY_MIN_WIDTH, WAVE_DISPLAY_MAX_WIDTH);
          }
          if (argc > 2) {
            h = wave_display_dim(arg[2], h, WAVE_DISPLAY_MIN_HEIGHT, WAVE_DISPLAY_MAX_HEIGHT);
          }
        } else if (argc == 2) {
          if (isnan(arg[1])) m = wave_max;
          else if (!skode_double_to_int(arg[1], &m)) m = x;
          if (m < x) m = x;
          if (m > wave_max) m = wave_max;
        } else if (argc >= 3) {
          w = wave_display_dim(arg[1], w, WAVE_DISPLAY_MIN_WIDTH, WAVE_DISPLAY_MAX_WIDTH);
          h = wave_display_dim(arg[2], h, WAVE_DISPLAY_MIN_HEIGHT, WAVE_DISPLAY_MAX_HEIGHT);
        }
        if (!show_record_buffer && skode_wave_valid(x)) {
          if (argc != 2) {
            wavetable_waveform_show_ex(ctx, x, w, h, SK_ENG_SW(skode_eng(ctx)).loop_start[x],
              SK_ENG_SW(skode_eng(ctx)).loop_end[x], -1, -1, NULL);
          } else {
            ctx->printf(ctx, "# Wavetable Summary [%d..%d]\n", x, m);
            for (int i=x; i<=m; i++) {
              wavetable_summary_show(ctx, i);
            }
          }
        } else {
          if (atomic_load_int(&sampling.state) != SAMPLE_STATE_COMPLETE) {
            skode_err(ctx, "# recording buffer is not complete\n");
          } else if (sampling.where) {
            if ((sampling.offset > sampling.len) || (sampling.len - sampling.trim <= 0)) {
              skode_debug(ctx, "NO!\n");
              skode_debug(ctx, "offset:%d\n", sampling.offset);
              skode_debug(ctx, "trim:%d\n", sampling.trim);
              skode_debug(ctx, "len:%d\n", sampling.len);
              skode_debug(ctx, "where:%p\n", sampling.where);
              skode_debug(ctx, "state:%d\n",
                          atomic_load_int(&sampling.state));
            } else {
              float *display = sampling.where;
              float *mono = NULL;
              if (sampling.channels == 2) {
                mono = malloc((size_t)sampling.len * sizeof(float));
                if (mono) {
                  for (int i = 0; i < sampling.len; i++)
                    mono[i] = record_frame_mono(i);
                  display = mono;
                }
              }
              print_wave_stats(ctx, "recording", display, sampling.len,
                               (float)MAIN_SAMPLE_RATE);
              print_audio_braille_labeled(ctx, display, sampling.len, w, h,
                sampling.offset, sampling.len - sampling.trim);
              free(mono);
              int len = sampling.len - sampling.offset - sampling.trim;
              ctx->printf(ctx, "# recording channels %d\n",
                          sampling.channels == 2 ? 2 : 1);
              ctx->printf(ctx,"# found start %d end %d |%d| %gms\n",
                sampling.offset, sampling.len - sampling.trim, len,
                SAMPLES_TO_MSEC(len));
              ctx->printf(ctx,"+offset %d -trim %d = |%d| %gms\n",
                sampling.offset, sampling.trim, len,
                SAMPLES_TO_MSEC(len));
            }
          }
        }
      } else if (argc == 0) {
        int c = 0;
        ctx->printf(ctx, "# Wavetable Summary (MAX %d)\n", SK_ENG_CFG_C(skode_eng(ctx)).wave_table_max);
        for (int i=0; i<SK_ENG_CFG_C(skode_eng(ctx)).wave_table_max; i++) {
          wavetable_summary_show(ctx, i);
          c++;
        }
      }
      return 0;
}

/* Unified voice inspection:
 * mode 0 = single voice (compact, or verbose when argc > 1 && arg[1] != 0)
 * mode 1 = single voice verbose (voice/full?)
 * mode 2 = all active voices (verbose when argc > 0 && arg[0] != 0)
 * mode 3 = active voice names index
 */
int skode_exec_voice_show(skode_t *ctx, int mode, const double *arg, int argc) {
  if (!ctx) return -1;
  int voice = ctx->voice;
  if (mode == 0 || mode == 1 || mode == 4) {
    int x = 0;
    if (argc > 0 && skode_double_to_int(arg[0], &x)) {
      int pv = xlat_dsp_voice(ctx, x);
      if (skode_voice_valid(pv)) voice = pv;
    }
    int verbose = (mode == 4) ? 2 : ((mode == 1) || ctx->verbose || (argc > 1 && arg[1] != 0.0));
    voice_show_connected(ctx, voice, verbose);
  } else if (mode == 2) {
    int verbose = ctx->verbose || (argc > 0 && arg[0] != 0.0);
    voice_show_all(ctx, voice, verbose);
  } else {
    voice_show_names(ctx, voice);
  }
  return 0;
}

static int word_exec__qr(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;
      record_tracks_show(ctx); return 0;
}

static int word_exec__slash(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;
      wave_default(voice);
      return 0;
}

static int word_exec__slashwex(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  uint32_t atom = ands_atom_num(s);
  int voice = ctx->voice;
  int x = 0;
  int x_valid = argc > 0 && skode_double_to_int(arg[0], &x);
  (void)x_valid;
  (void)voice;
  (void)self; (void)atom; (void)voice; (void)x; (void)x_valid;
      if (argc && x >= 200 && x <=999) wave_table_dynamic_expand(x);
      return 0;
}


/* 'on' and 'off' are gate-on / gate-off aliases for l1 / l0 */
static int word_exec_on(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  (void)self; (void)s;
  double vel = (argc > 0 && arg) ? arg[0] : 1.0;
  skode_linked_velocity(ctx->voice, vel, SAMPLE_COUNT_GET());
  return 0;
}
static int word_exec_off(const skode_word_t *self, skode_t *ctx, ands_t *s, double *arg, int argc) {
  (void)self; (void)s; (void)arg; (void)argc;
  skode_linked_velocity(ctx->voice, 0.0, SAMPLE_COUNT_GET());
  return 0;
}

int skode_exec_ds(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec_ds(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_DG(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec_DG(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_DL(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec_DL(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_DL_q(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec_DL_q(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_DD(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec_DD(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_DF(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec_DF(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_DP(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec_DP(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_DT(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec_DT(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_DS(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec_DS(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_GS(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec_GS(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_cte(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec_cte(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_ft(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec_ft(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_fte(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec_fte(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_fd(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec_fd(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_G(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec_G(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_h(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec_h(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_H(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec_H(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_L(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec_L(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_J(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec_J(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_K(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec_K(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec____l(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec____l(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_O(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec_O(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_on(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec_on(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_off(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec_off(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_bc(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec_q(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_Q(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec_Q(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_r(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec_r(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_rt(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec_rt(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_rv(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec_rv(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_te(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec_te(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_vc(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec_vc(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_V(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec_V(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_vt(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec_vt(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_WL(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec_WL(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_VL(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec_VL(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_VS(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec_VS(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_VC(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec_VC(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_ca(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec_ca(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_cc(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec_cc(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_VW(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec_VW(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_w_gtd(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec_w_gtd(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_w_gtr(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec_w_gtr(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_w_gtw(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec_w_gtw(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_w_bang(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec_w_bang(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_w_star(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec_w_star(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_w_gt(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec_w_gt(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_w_lt(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec_w_lt(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_w_lt_gt(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec_w_lt_gt(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_W(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec_W(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec_slashwex(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec__slashwex(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec__qr(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec__qr(NULL, ctx, s, (double*)arg, argc);
}
int skode_exec__slash(skode_t *ctx, ands_t *s, const double *arg, int argc) {
  return word_exec__slash(NULL, ctx, s, (double*)arg, argc);
}


void skode_register_words_dsp(skode_vocab_t *vocab) {
  (void)vocab;
}

static int skode_module_dsp_reg(skode_vm_t *vm, void *ctx) {
  (void)ctx;
  skode_t *sctx = (skode_t *)vm;
  skode_register_words_dsp(sctx ? sctx->vocab : NULL);
  return 0;
}

const skode_module_desc_t *skode_module_dsp(void) {
  static const skode_module_desc_t desc = {
    .name = "dsp",
    .abi_version = SKODE_MODULE_ABI_VERSION,
    .register_words = skode_module_dsp_reg,
    .ctx = NULL,
  };
  return &desc;
}
