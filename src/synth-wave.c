#include "synth.h"
#include "synth-internal.h"
#include "util.h"
#include <math.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include "control-events.h"
#include <time.h>
#define SIZE_SINE (4096)
#include "sk_dsp.h"
#include "dwg.h"
#include "vendor/ksynth/ksynth.h"
#include "dwg_sources.h"
#include "esq1_sources.h"
#include "drums_sources.h"

static const int s_mip_max_harmonics[WAVETABLE_MIP_LEVELS] = {
    256, 128, 64, 32, 16, 8, 4, 1
};

typedef sk_cplx_t synth_cplx_t;

static inline void synth_fft_radix2(synth_cplx_t *buf, int n, int inverse) {
    sk_fft_radix2(buf, n, inverse);
}

int wave_generate_mipmaps_ksynth_ctx(skred_engine_t *eng, int w, const double *harmonics, int num_harmonics) {
  if (!eng) eng = &skred_global_engine;
    if (sk_wave_invalid(eng, w) || !SK_ENG_SW(eng).data[w] || SK_ENG_SW(eng).size[w] <= 0 || !harmonics || num_harmonics <= 0) {
        return -1;
    }
    if (!SK_ENG_SW(eng).mip_levels || !SK_ENG_SW(eng).mip_data[0]) return -1;

    if (SK_ENG_SW(eng).mip_levels[w] > 0) {
        for (int lvl = 0; lvl < WAVETABLE_MIP_LEVELS; lvl++) {
            if (SK_ENG_SW(eng).mip_data[lvl] && SK_ENG_SW(eng).mip_data[lvl][w]) {
                free(SK_ENG_SW(eng).mip_data[lvl][w]);
                SK_ENG_SW(eng).mip_data[lvl][w] = NULL;
            }
        }
        SK_ENG_SW(eng).mip_levels[w] = 0;
    }

    int N = SK_ENG_SW(eng).size[w];
    int is_pow2 = (N >= 64) && ((N & (N - 1)) == 0);
    if (!is_pow2) {
        return wave_generate_mipmaps_fft_ctx(eng, w);
    }

    // Determine fundamental sign from quarter-cycle test without sin() calls
    int q1 = N / 4;
    int q3 = (3 * N) / 4;
    float sign = (SK_ENG_SW(eng).data[w][q1] - SK_ENG_SW(eng).data[w][q3] < 0.0f) ? -1.0f : 1.0f;

    synth_cplx_t *work = (synth_cplx_t *)calloc(N, sizeof(synth_cplx_t));
    if (!work) return -1;

    for (int lvl = 0; lvl < WAVETABLE_MIP_LEVELS; lvl++) {
        int max_h = s_mip_max_harmonics[lvl];
        int M = num_harmonics < max_h ? num_harmonics : max_h;
        if (M > N / 2 - 1) M = N / 2 - 1;
        if (M < 1) M = 1;

        memset(work, 0, N * sizeof(synth_cplx_t));
        for (int k = 1; k <= M; k++) {
            float amp = (float)harmonics[k - 1] * sign;
            work[k].im = -amp;
            work[N - k].im = amp;
        }

        synth_fft_radix2(work, N, 1);

        float *buf = (float *)malloc(N * sizeof(float));
        if (!buf) {
            free(work);
            return -1;
        }

        float pk = 0.0f;
        for (int i = 0; i < N; i++) {
            buf[i] = work[i].re;
            if (fabsf(work[i].re) > pk) pk = fabsf(work[i].re);
        }

        if (pk > 1e-10f) {
            float scale = 1.0f / pk;
            for (int i = 0; i < N; i++) buf[i] *= scale;
        }
        SK_ENG_SW(eng).mip_data[lvl][w] = buf;
    }
    free(work);
    SK_ENG_SW(eng).mip_levels[w] = WAVETABLE_MIP_LEVELS;
    return 0;
}

int wave_generate_mipmaps_fft_ctx(skred_engine_t *eng, int w) {
  if (!eng) eng = &skred_global_engine;
    if (sk_wave_invalid(eng, w) || !SK_ENG_SW(eng).data[w] || SK_ENG_SW(eng).size[w] <= 0) return -1;
    if (!SK_ENG_SW(eng).mip_levels || !SK_ENG_SW(eng).mip_data[0]) return -1;

    if (SK_ENG_SW(eng).mip_levels[w] > 0) {
        for (int lvl = 0; lvl < WAVETABLE_MIP_LEVELS; lvl++) {
            if (SK_ENG_SW(eng).mip_data[lvl] && SK_ENG_SW(eng).mip_data[lvl][w]) {
                free(SK_ENG_SW(eng).mip_data[lvl][w]);
                SK_ENG_SW(eng).mip_data[lvl][w] = NULL;
            }
        }
        SK_ENG_SW(eng).mip_levels[w] = 0;
    }

    int N = SK_ENG_SW(eng).size[w];
    int is_pow2 = (N >= 64) && ((N & (N - 1)) == 0);

    if (is_pow2) {
        synth_cplx_t *spec = (synth_cplx_t *)malloc(N * sizeof(synth_cplx_t));
        synth_cplx_t *work = (synth_cplx_t *)malloc(N * sizeof(synth_cplx_t));
        if (!spec || !work) {
            free(spec);
            free(work);
            return -1;
        }

        for (int i = 0; i < N; i++) {
            spec[i].re = SK_ENG_SW(eng).data[w][i];
            spec[i].im = 0.0f;
        }
        synth_fft_radix2(spec, N, 0);

        for (int lvl = 0; lvl < WAVETABLE_MIP_LEVELS; lvl++) {
            int max_h = s_mip_max_harmonics[lvl];
            int M = max_h < (N / 2) ? max_h : (N / 2 - 1);
            if (M < 1) M = 1;

            memcpy(work, spec, N * sizeof(synth_cplx_t));
            work[0].re = 0.0f;
            work[0].im = 0.0f;
            for (int k = M + 1; k <= N / 2; k++) {
                work[k].re = 0.0f;
                work[k].im = 0.0f;
                work[N - k].re = 0.0f;
                work[N - k].im = 0.0f;
            }

            synth_fft_radix2(work, N, 1);

            float *buf = (float *)malloc(N * sizeof(float));
            if (!buf) {
                free(spec);
                free(work);
                return -1;
            }

            float pk = 0.0f;
            for (int i = 0; i < N; i++) {
                buf[i] = work[i].re;
                if (fabsf(work[i].re) > pk) pk = fabsf(work[i].re);
            }

            if (pk > 1e-10f) {
                float scale = 1.0f / pk;
                for (int i = 0; i < N; i++) buf[i] *= scale;
            }
            SK_ENG_SW(eng).mip_data[lvl][w] = buf;
        }
        free(spec);
        free(work);
    } else {
        int max_harm = s_mip_max_harmonics[0];
        if (max_harm > N / 2) max_harm = N / 2;
        if (max_harm < 1) max_harm = 1;

        double *a_k = (double *)calloc(max_harm + 1, sizeof(double));
        double *b_k = (double *)calloc(max_harm + 1, sizeof(double));
        if (!a_k || !b_k) {
            free(a_k);
            free(b_k);
            return -1;
        }

        double inv_N = 2.0 / (double)N;
        for (int k = 1; k <= max_harm; k++) {
            double re = 0.0, im = 0.0;
            double w_k = 2.0 * M_PI * (double)k / (double)N;
            for (int i = 0; i < N; i++) {
                double ph = w_k * (double)i;
                re += (double)SK_ENG_SW(eng).data[w][i] * cos(ph);
                im += (double)SK_ENG_SW(eng).data[w][i] * sin(ph);
            }
            a_k[k] = re * inv_N;
            b_k[k] = im * inv_N;
        }

        for (int lvl = 0; lvl < WAVETABLE_MIP_LEVELS; lvl++) {
            int max_h = s_mip_max_harmonics[lvl];
            int M = max_h < max_harm ? max_h : max_harm;
            if (M < 1) M = 1;

            float *buf = (float *)malloc(N * sizeof(float));
            if (!buf) {
                free(a_k);
                free(b_k);
                return -1;
            }

            double pk = 0.0;
            for (int i = 0; i < N; i++) {
                double acc = 0.0;
                for (int k = 1; k <= M; k++) {
                    double ph = 2.0 * M_PI * (double)k * (double)i / (double)N;
                    acc += a_k[k] * cos(ph) + b_k[k] * sin(ph);
                }
                buf[i] = (float)acc;
                if (fabs(acc) > pk) pk = fabs(acc);
            }

            if (pk > 1e-10) {
                float scale = (float)(1.0 / pk);
                for (int i = 0; i < N; i++) buf[i] *= scale;
            }
            SK_ENG_SW(eng).mip_data[lvl][w] = buf;
        }
        free(a_k);
        free(b_k);
    }

    SK_ENG_SW(eng).mip_levels[w] = WAVETABLE_MIP_LEVELS;
    return 0;
}

int wave_generate_mipmaps_ctx(skred_engine_t *eng, int w) {
  if (!eng) eng = &skred_global_engine;
    if (sk_wave_invalid(eng, w)) return -1;
    if (SK_ENG_SW(eng).num_harmonics && SK_ENG_SW(eng).num_harmonics[w] > 0 && SK_ENG_SW(eng).harmonics && SK_ENG_SW(eng).harmonics[w]) {
        return wave_generate_mipmaps_ksynth_ctx(eng, w, SK_ENG_SW(eng).harmonics[w], SK_ENG_SW(eng).num_harmonics[w]);
    }
    return wave_generate_mipmaps_fft_ctx(eng, w);
}

#ifdef KSYNTH
static void synth_eval_and_register_ks_wave(skred_engine_t *eng, int w, const char *name, const char *ks_code, int is_drum) {
  if (sk_wave_invalid(eng, w)) return;

  struct timespec t0, t1;
  clock_gettime(CLOCK_MONOTONIC, &t0);

  if (is_drum) {
    // Reset PRNG seed to 1 so noise generation in ksynth ('r') is 100% deterministic
    srand(1);
  }

  size_t mem_limit = is_drum ? (16 * 1024 * 1024) : (4 * 1024 * 1024);
  double sr = (MAIN_SAMPLE_RATE > 0) ? (double)MAIN_SAMPLE_RATE : 44100.0;
  ks_ctx *ctx = ks_create(mem_limit, 1000000000, sr);
  if (!ctx) return;

  K result = NULL;
  const char *text = ks_code;
  size_t text_len = strlen(text);
  size_t pos = 0;

  while (pos < text_len) {
    char line[1024];
    size_t start = pos;
    while (pos < text_len && text[pos] != '\n' && text[pos] != '\r') pos++;
    size_t len = pos - start;
    while (pos < text_len && (text[pos] == '\n' || text[pos] == '\r')) pos++;
    if (len == 0) continue;
    if (len >= sizeof(line)) len = sizeof(line) - 1;
    memcpy(line, text + start, len);
    line[len] = '\0';
    result = ks_eval(ctx, line, len);
    if (ctx->last_status != KS_OK) {
      result = NULL;
      break;
    }
  }

  clock_gettime(CLOCK_MONOTONIC, &t1);
  float elapsed_ms = (float)((t1.tv_sec - t0.tv_sec) * 1000.0 + (t1.tv_nsec - t0.tv_nsec) * 1e-6);

  if (result && result->n > 0) {
    int size = result->n;
    float *buf = (float *)malloc(size * sizeof(float));
    if (buf) {
      for (int s = 0; s < size; s++) {
        buf[s] = (float)result->f[s];
      }

      if (SK_ENG_SW(eng).data[w] && SK_ENG_SW(eng).is_heap[w]) {
        free(SK_ENG_SW(eng).data[w]);
      }
      if (SK_ENG_SW(eng).source && SK_ENG_SW(eng).source_is_heap && SK_ENG_SW(eng).source_is_heap[w] && SK_ENG_SW(eng).source[w]) {
        free((void *)SK_ENG_SW(eng).source[w]);
      }
      if (SK_ENG_SW(eng).source) {
        SK_ENG_SW(eng).source[w] = ks_code;
      }
      if (SK_ENG_SW(eng).source_is_heap) {
        SK_ENG_SW(eng).source_is_heap[w] = 0;
      }
      if (SK_ENG_SW(eng).eval_ms) {
        SK_ENG_SW(eng).eval_ms[w] = elapsed_ms;
      }
      strncpy(SK_ENG_SW(eng).name[w], name, WAVE_NAME_MAX);
      SK_ENG_SW(eng).data[w] = buf;
      SK_ENG_SW(eng).size[w] = size;
      SK_ENG_SW(eng).rate[w] = (float)sr;
      SK_ENG_SW(eng).is_heap[w] = 1;
      SK_ENG_SW(eng).readonly[w] = 1;

      K k_o = k_get(ctx, 'O');
      int one_shot = (k_o && k_o->n == 1 && k_o->f[0] > 0) ? 1 : 0;
      SK_ENG_SW(eng).one_shot[w] = one_shot;

      K k_s = k_get(ctx, 'S');
      if (k_s && k_s->n == 1) SK_ENG_SW(eng).rate[w] = (float)k_s->f[0];

      K k_l = k_get(ctx, 'L');
      SK_ENG_SW(eng).loop_start[w] = (k_l && k_l->n == 1) ? (int)k_l->f[0] : 0;

      K k_e = k_get(ctx, 'E');
      SK_ENG_SW(eng).loop_end[w] = (k_e && k_e->n == 1) ? (int)k_e->f[0] : (one_shot ? 0 : size - 1);
      if (one_shot) {
        SK_ENG_SW(eng).loop_start[w] = 0;
        SK_ENG_SW(eng).loop_end[w] = 0;
      }

      K k_meta = k_get_var_str(ctx, "META");
      if (!k_meta) k_meta = k_get_var_str(ctx, "M");
      K k_cues = k_get_var_str(ctx, "CUES");
      if (!k_cues) k_cues = k_get_var_str(ctx, "CUE");
      int is_sample = 0;
      int is_osc = 0;
      sk_meta_info_t meta;
      sk_meta_init(&meta);
      if (k_meta && k_is_string(k_meta)) {
        sk_parse_metadata((const char *)k_meta->f, &meta);
        if (meta.has_rate && meta.rate > 0) SK_ENG_SW(eng).rate[w] = meta.rate;
        if (meta.has_loop) {
          SK_ENG_SW(eng).loop_enabled[w] = 1;
          SK_ENG_SW(eng).loop_start[w] = meta.loop_start;
          SK_ENG_SW(eng).loop_end[w] = meta.loop_end >= size ? size : meta.loop_end;
        }
        if (meta.has_one_shot) SK_ENG_SW(eng).one_shot[w] = meta.one_shot;
        if (meta.has_root_note) SK_ENG_SW(eng).midi_note[w] = meta.root_note;
        if (meta.mode == SK_WAVE_MODE_SAMPLE) is_sample = 1;
        else if (meta.mode == SK_WAVE_MODE_OSC) is_osc = 1;
      }
      if (k_cues) {
        if (k_is_string(k_cues)) {
          sk_meta_info_t c_meta;
          if (sk_parse_metadata((const char *)k_cues->f, &c_meta)) {
            for (int ci = 0; ci < c_meta.num_cues && meta.num_cues < SK_MAX_CUES; ci++) {
              meta.cues[meta.num_cues++] = c_meta.cues[ci];
            }
          }
        } else if (k_cues->n > 0) {
          for (int ci = 0; ci < (int)k_cues->n && meta.num_cues < SK_MAX_CUES; ci++) {
            sk_cue_t *c = &meta.cues[meta.num_cues++];
            c->start = (uint32_t)(k_cues->f[ci] < 0 ? 0 : k_cues->f[ci]);
            c->end = c->start;
            c->type = SK_CUE_POINT;
            snprintf(c->label, sizeof(c->label), "cue%d", meta.num_cues - 1);
          }
        }
      }

      if (meta.num_cues > 0 && SK_ENG_SW(eng).cues && SK_ENG_SW(eng).num_cues) {
        if (SK_ENG_SW(eng).cues[w]) free(SK_ENG_SW(eng).cues[w]);
        SK_ENG_SW(eng).cues[w] = (sk_cue_t *)malloc(meta.num_cues * sizeof(sk_cue_t));
        if (SK_ENG_SW(eng).cues[w]) {
          memcpy(SK_ENG_SW(eng).cues[w], meta.cues, meta.num_cues * sizeof(sk_cue_t));
          SK_ENG_SW(eng).num_cues[w] = meta.num_cues;
        }
      }

      if (is_osc) {
        wave_generate_mipmaps_ctx(eng, w);
      } else if (!is_sample && !SK_ENG_SW(eng).one_shot[w] && !is_drum) {
        K k_a = k_get(ctx, 'A');
        if (k_a && k_a->n > 0) {
          if (SK_ENG_SW(eng).harmonics) {
            if (SK_ENG_SW(eng).harmonics[w]) free(SK_ENG_SW(eng).harmonics[w]);
            SK_ENG_SW(eng).harmonics[w] = (double *)malloc(k_a->n * sizeof(double));
            if (SK_ENG_SW(eng).harmonics[w]) {
              memcpy(SK_ENG_SW(eng).harmonics[w], k_a->f, k_a->n * sizeof(double));
              if (SK_ENG_SW(eng).num_harmonics) SK_ENG_SW(eng).num_harmonics[w] = k_a->n;
            }
          }
          wave_generate_mipmaps_ksynth_ctx(eng, w, k_a->f, k_a->n);
        } else if (size >= 64) {
          wave_generate_mipmaps_fft_ctx(eng, w);
        }
      }
    }
  }

  ks_destroy(ctx);
}
#else
static void synth_eval_and_register_ks_wave(skred_engine_t *eng, int w, const char *name, const char *ks_code, int is_drum) {
  (void)eng;
  (void)w;
  (void)name;
  (void)ks_code;
  (void)is_drum;
}
#endif

static void synth_init_ksynth_dwg(skred_engine_t *eng) {
  for (int idx = 0; DWG_PATCH_SOURCES[idx].slot != 0; idx++) {
    const dwg_patch_source_t *p = &DWG_PATCH_SOURCES[idx];
    synth_eval_and_register_ks_wave(eng, p->slot, p->name, p->ks_code, 0);
  }
}

static void synth_init_centered_krg2(skred_engine_t *eng) {
  int src = WAVE_TABLE_KRG2;
  int dst = WAVE_TABLE_KRG2_CENTERED;
  int max_w = eng ? eng->config.wave_table_max : 0;
  if (src < 0 || dst < 0 || src >= max_w || dst >= max_w) return;
  if (SK_ENG_SW(eng).data[src] && SK_ENG_SW(eng).size[src] > 0) {
    int sz = SK_ENG_SW(eng).size[src];
    float *buf = (float *)malloc(sz * sizeof(float));
    if (buf) {
      for (int off = 0; off < sz; off++) {
        buf[off] = SK_ENG_SW(eng).data[src][(off + sz * 3 / 4) % sz];
      }
      strncpy(SK_ENG_SW(eng).name[dst], "centered krg2", WAVE_NAME_MAX);
      SK_ENG_SW(eng).data[dst] = buf;
      SK_ENG_SW(eng).size[dst] = sz;
      SK_ENG_SW(eng).rate[dst] = SK_ENG_SW(eng).rate[src];
      SK_ENG_SW(eng).is_heap[dst] = 1;
      SK_ENG_SW(eng).readonly[dst] = 1;
      SK_ENG_SW(eng).one_shot[dst] = 0;
      SK_ENG_SW(eng).loop_start[dst] = 0;
      SK_ENG_SW(eng).loop_end[dst] = sz - 1;
    }
  }
}

static void synth_init_ksynth_esq1(skred_engine_t *eng) {
  for (int idx = 0; ESQ1_PATCH_SOURCES[idx].slot != 0; idx++) {
    const esq1_patch_source_t *p = &ESQ1_PATCH_SOURCES[idx];
    synth_eval_and_register_ks_wave(eng, p->slot, p->name, p->ks_code, 0);
  }
}

static void synth_init_ksynth_drums(skred_engine_t *eng) {
  for (int idx = 0; DRUM_PATCH_SOURCES[idx].slot != 0; idx++) {
    const drum_patch_source_t *p = &DRUM_PATCH_SOURCES[idx];
    synth_eval_and_register_ks_wave(eng, p->slot, p->name, p->ks_code, 1);
  }
}

static void synth_init_ksynth_base_waves(void) {
  // Base waves w0..w4 are purely built-in (w0: analytic sinf table, w1..w4: PolyBLEP).
  // None of them need ksynth evaluation at startup.
}

void wave_table_init_ctx(skred_engine_t *eng, int flag) {
  if (!eng) eng = &skred_global_engine;
  (void)flag;

  for (int i = 0 ; i < SK_ENG_CFG_C(eng).wave_table_max; i++) {
    SK_ENG_SW(eng).data[i] = NULL;
    SK_ENG_SW(eng).size[i] = 0;
    SK_ENG_SW(eng).is_heap[i] = 0;
    SK_ENG_SW(eng).direction[i] = 0;
    SK_ENG_SW(eng).readonly[i] = 0;
    SK_ENG_SW(eng).refcount[i] = 0;
    if (SK_ENG_SW(eng).mip_levels) SK_ENG_SW(eng).mip_levels[i] = 0;
    for (int lvl = 0; lvl < WAVETABLE_MIP_LEVELS; lvl++) {
      if (SK_ENG_SW(eng).mip_data[lvl]) SK_ENG_SW(eng).mip_data[lvl][i] = NULL;
    }
    if (SK_ENG_SW(eng).data_right) SK_ENG_SW(eng).data_right[i] = NULL;
    if (SK_ENG_SW(eng).channels) SK_ENG_SW(eng).channels[i] = 1;
    if (SK_ENG_SW(eng).eval_ms) SK_ENG_SW(eng).eval_ms[i] = 0.0f;
    if (SK_ENG_SW(eng).source) SK_ENG_SW(eng).source[i] = NULL;
    if (SK_ENG_SW(eng).source_is_heap) SK_ENG_SW(eng).source_is_heap[i] = 0;
  }

  synth_init_ksynth_base_waves();

  uint64_t white_noise;
  audio_rng_init(&white_noise, 1);
  for (int w = WAVE_TABLE_SINE; w <= WAVE_TABLE_KRG2_CENTERED; w++) {
    if (sk_wave_invalid(eng, w)) continue;
    if (SK_ENG_SW(eng).data[w] != NULL) continue;
    if (w >= WAVE_TABLE_KRG1 && w <= WAVE_TABLE_KRG16) continue;
    if (w == WAVE_TABLE_KRG2_CENTERED) continue;
    int size = SIZE_SINE;
    char *name = "?";
    switch (w) {
      case WAVE_TABLE_SINE:  name = "sine"; break;
      case WAVE_TABLE_COSINE: name = "cosine"; break;
      case WAVE_TABLE_CENTERED_PULSE: name = "centered pulse"; break;
      case WAVE_TABLE_SQR:   name = "square"; break;
      case WAVE_TABLE_SAW_DOWN: name = "saw-down"; break;
      case WAVE_TABLE_SAW_UP: name = "saw-up"; break;
      case WAVE_TABLE_TRI:   name = "triangle"; break;
      case WAVE_TABLE_NOISE: name = "noise"; break;
      case WAVE_TABLE_NOISE_ALT: name = "noise-alt"; break; // not used, here for laziness in experiment
      case WAVE_TABLE_CAP_1: name = "input-1-left"; break;
      case WAVE_TABLE_CAP_2: name = "input-1-right"; break;
      case WAVE_TABLE_SILENCE: name = "silence"; break;
      case WAVE_TABLE_UNITY: name = "unity"; break;
      case WAVE_TABLE_IMPULSE: name = "impulse"; break;
      case WAVE_TABLE_METRO: name = "metro"; break;
      case WAVE_TABLE_DELAY_TAP: name = "delay-tap"; break;
      case WAVE_TABLE_CONTROL: name = "control"; break;
      case WAVE_TABLE_KRG17: name = "krg-17"; size = 2048; break;
      case WAVE_TABLE_KRG18: name = "krg-18"; size = 2048; break;
      case WAVE_TABLE_KRG19: name = "krg-19"; size = 2048; break;
      case WAVE_TABLE_KRG20: name = "krg-20"; size = 2048; break;
      case WAVE_TABLE_KRG21: name = "krg-21"; size = 2048; break;
      case WAVE_TABLE_KRG22: name = "krg-22"; size = 2048; break;
      case WAVE_TABLE_KRG23: name = "krg-23"; size = 2048; break;
      case WAVE_TABLE_KRG24: name = "krg-24"; size = 2048; break;
      case WAVE_TABLE_KRG25: name = "krg-25"; size = 2048; break;
      case WAVE_TABLE_KRG26: name = "krg-26"; size = 2048; break;
      case WAVE_TABLE_KRG27: name = "krg-27"; size = 2048; break;
      case WAVE_TABLE_KRG28: name = "krg-28"; size = 2048; break;
      case WAVE_TABLE_KRG29: name = "krg-29"; size = 2048; break;
      case WAVE_TABLE_KRG30: name = "krg-30"; size = 2048; break;
      case WAVE_TABLE_KRG31: name = "krg-31"; size = 2048; break;
      case WAVE_TABLE_KRG32: name = "krg-32"; size = 2048; break;
      default: name = "?"; break;
    }
    strncpy(SK_ENG_SW(eng).name[w], name, WAVE_NAME_MAX);
    if ((w >= WAVE_TABLE_SQR && w <= WAVE_TABLE_TRI) ||
        (w >= WAVE_TABLE_NOISE && w <= WAVE_TABLE_CONTROL) ||
        w == WAVE_TABLE_COSINE || w == WAVE_TABLE_CENTERED_PULSE) {
      SK_ENG_SW(eng).data[w] = NULL;
      SK_ENG_SW(eng).size[w] = 0;
      SK_ENG_SW(eng).rate[w] = MAIN_SAMPLE_RATE;
      SK_ENG_SW(eng).readonly[w] = 1;
      continue;
    }
    SK_ENG_SW(eng).data[w] = (float *)malloc(size * sizeof(float));
    if (!SK_ENG_SW(eng).data[w]) {
      SK_ENG_SW(eng).size[w] = 0;
      SK_ENG_SW(eng).is_heap[w] = 0;
      continue;
    }
    SK_ENG_SW(eng).is_heap[w] = 1;
    SK_ENG_SW(eng).size[w] = size;
    SK_ENG_SW(eng).rate[w] = MAIN_SAMPLE_RATE;
    SK_ENG_SW(eng).one_shot[w] = 0;
    SK_ENG_SW(eng).loop_start[w] = 0;
    SK_ENG_SW(eng).loop_end[w] = size-1;
    SK_ENG_SW(eng).readonly[w] = 1;
    int off = 0;
    float phase = 0;
    float delta = 1.0f / (float)size;
    while (phase < 1.0f) {
      float sine = sinf(2.0f * (float) M_PI * phase);
      float f;
      switch (w) {
        case WAVE_TABLE_SINE: f = sine; break;
        case WAVE_TABLE_COSINE: f = -cosf(2.0f * (float) M_PI * phase); break;
        case WAVE_TABLE_CENTERED_PULSE: f = (phase > 0.25f && phase < 0.75f) ? 1.0f : -1.0f; break;
        case WAVE_TABLE_SQR: f = (phase < 0.5) ? 1.0f : -1.0f; break;
        case WAVE_TABLE_SAW_DOWN: f = 2.0f * phase - 1.0f; break;
        case WAVE_TABLE_SAW_UP: f = 1.0f - 2.0f * phase; break;
        case WAVE_TABLE_TRI: f = (phase < 0.5f) ? (4.0f * phase - 1.0f) : (3.0f - 4.0f * phase); break;
        case WAVE_TABLE_NOISE: f = audio_rng_float(&white_noise); break;
        case WAVE_TABLE_NOISE_ALT: f = audio_rng_float(&white_noise); break;
        case WAVE_TABLE_KRG17: f = W17[off]; break;
        case WAVE_TABLE_KRG18: f = W18[off]; break;
        case WAVE_TABLE_KRG19: f = W19[off]; break;
        case WAVE_TABLE_KRG20: f = W20[off]; break;
        case WAVE_TABLE_KRG21: f = W21[off]; break;
        case WAVE_TABLE_KRG22: f = W22[off]; break;
        case WAVE_TABLE_KRG23: f = W23[off]; break;
        case WAVE_TABLE_KRG24: f = W24[off]; break;
        case WAVE_TABLE_KRG25: f = W25[off]; break;
        case WAVE_TABLE_KRG26: f = W26[off]; break;
        case WAVE_TABLE_KRG27: f = W27[off]; break;
        case WAVE_TABLE_KRG28: f = W28[off]; break;
        case WAVE_TABLE_KRG29: f = W29[off]; break;
        case WAVE_TABLE_KRG30: f = W30[off]; break;
        case WAVE_TABLE_KRG31: f = W31[off]; break;
        case WAVE_TABLE_KRG32: f = W32[off]; break;
        default: f = 0; break;
      }
      SK_ENG_SW(eng).data[w][off++] = f;
      phase += delta;
    }
  }

  synth_init_ksynth_dwg(eng);
  synth_init_centered_krg2(eng);
  synth_init_ksynth_esq1(eng);
  synth_init_ksynth_drums(eng);

  for (int w = WAVE_TABLE_KRG1; w <= WAVE_TABLE_KRG32; w++) {
    if (sk_wave_invalid(eng, w)) continue;
    if (w == WAVE_TABLE_NOISE || w == WAVE_TABLE_NOISE_ALT) continue;
    if (w >= WAVE_TABLE_CAP_1 && w <= WAVE_TABLE_CONTROL) continue;
    if (SK_ENG_SW(eng).data[w] && SK_ENG_SW(eng).size[w] > 0 && (!SK_ENG_SW(eng).mip_levels || SK_ENG_SW(eng).mip_levels[w] <= 0)) {
      wave_generate_mipmaps_fft_ctx(eng, w);
    }
  }
}


void wave_free_one_ctx(skred_engine_t *eng, int i) {
  if (!eng) eng = &skred_global_engine;
  if (sk_wave_invalid(eng, i)) return;
  if (SK_ENG_SW(eng).mip_levels && SK_ENG_SW(eng).mip_levels[i] > 0) {
    for (int lvl = 0; lvl < WAVETABLE_MIP_LEVELS; lvl++) {
      if (SK_ENG_SW(eng).mip_data[lvl] && SK_ENG_SW(eng).mip_data[lvl][i]) {
        free(SK_ENG_SW(eng).mip_data[lvl][i]);
        SK_ENG_SW(eng).mip_data[lvl][i] = NULL;
      }
    }
    SK_ENG_SW(eng).mip_levels[i] = 0;
  }
  if (SK_ENG_SW(eng).data[i]) {
    if (SK_ENG_SW(eng).is_heap[i]) {
      free(SK_ENG_SW(eng).data[i]);
    }
    SK_ENG_SW(eng).data[i] = NULL;
    SK_ENG_SW(eng).size[i] = 0;
    SK_ENG_SW(eng).refcount[i] = 0;
  }
  if (SK_ENG_SW(eng).data_right && SK_ENG_SW(eng).data_right[i]) {
    if (SK_ENG_SW(eng).is_heap[i]) {
      free(SK_ENG_SW(eng).data_right[i]);
    }
    SK_ENG_SW(eng).data_right[i] = NULL;
  }
  if (SK_ENG_SW(eng).channels_data && SK_ENG_SW(eng).channels_data[i]) {
    int chs = SK_ENG_SW(eng).channels ? SK_ENG_SW(eng).channels[i] : 0;
    if (SK_ENG_SW(eng).is_heap && SK_ENG_SW(eng).is_heap[i]) {
      for (int c = 2; c < chs; c++) {
        if (SK_ENG_SW(eng).channels_data[i][c]) free(SK_ENG_SW(eng).channels_data[i][c]);
      }
    }
    free(SK_ENG_SW(eng).channels_data[i]);
    SK_ENG_SW(eng).channels_data[i] = NULL;
  }
  if (SK_ENG_SW(eng).channels) SK_ENG_SW(eng).channels[i] = 1;
  if (SK_ENG_SW(eng).cues && SK_ENG_SW(eng).cues[i]) {
    free(SK_ENG_SW(eng).cues[i]);
    SK_ENG_SW(eng).cues[i] = NULL;
  }
  if (SK_ENG_SW(eng).num_cues) SK_ENG_SW(eng).num_cues[i] = 0;
  if (SK_ENG_SW(eng).eval_ms) SK_ENG_SW(eng).eval_ms[i] = 0.0f;
  if (SK_ENG_SW(eng).source) {
    if (SK_ENG_SW(eng).source_is_heap && SK_ENG_SW(eng).source_is_heap[i] && SK_ENG_SW(eng).source[i]) {
      free((void *)SK_ENG_SW(eng).source[i]);
    }
    SK_ENG_SW(eng).source[i] = NULL;
  }
  if (SK_ENG_SW(eng).source_is_heap) SK_ENG_SW(eng).source_is_heap[i] = 0;
}

void wave_free_ctx(skred_engine_t *eng) {
  if (!eng) eng = &skred_global_engine;
  for (int i = 0; i < SK_ENG_CFG_C(eng).wave_table_max; i++) wave_free_one_ctx(eng, i);
}

int wave_cue_add_ctx(skred_engine_t *eng, int wave_slot, uint32_t start, uint32_t end, const char *label, int type) {
  if (!eng) eng = &skred_global_engine;
  if (sk_wave_invalid(eng, wave_slot) || SK_ENG_SW(eng).readonly[wave_slot]) return -1;
  int size = SK_ENG_SW(eng).size[wave_slot];
  if (size <= 0) return -1;
  if (start >= (uint32_t)size) start = (uint32_t)(size > 0 ? size - 1 : 0);
  if (end < start) end = start;
  if (end > (uint32_t)size) end = (uint32_t)size;

  if (!SK_ENG_SW(eng).cues || !SK_ENG_SW(eng).num_cues) return -1;
  int idx = SK_ENG_SW(eng).num_cues[wave_slot];
  if (idx >= SK_MAX_CUES) return -1;

  sk_cue_t *new_cues = (sk_cue_t *)realloc(SK_ENG_SW(eng).cues[wave_slot], (idx + 1) * sizeof(sk_cue_t));
  if (!new_cues) return -1;
  SK_ENG_SW(eng).cues[wave_slot] = new_cues;

  sk_cue_t *c = &SK_ENG_SW(eng).cues[wave_slot][idx];
  memset(c, 0, sizeof(*c));
  c->start = start;
  c->end = end;
  c->type = type;
  if (label && label[0]) {
    snprintf(c->label, sizeof(c->label), "%s", label);
  } else {
    snprintf(c->label, sizeof(c->label), "cue%d", idx);
  }
  SK_ENG_SW(eng).num_cues[wave_slot] = idx + 1;
  return idx;
}

int wave_cue_clear_ctx(skred_engine_t *eng, int wave_slot) {
  if (!eng) eng = &skred_global_engine;
  if (sk_wave_invalid(eng, wave_slot) || SK_ENG_SW(eng).readonly[wave_slot]) return -1;
  if (!SK_ENG_SW(eng).num_cues) return -1;
  SK_ENG_SW(eng).num_cues[wave_slot] = 0;
  if (SK_ENG_SW(eng).cues && SK_ENG_SW(eng).cues[wave_slot]) {
    free(SK_ENG_SW(eng).cues[wave_slot]);
    SK_ENG_SW(eng).cues[wave_slot] = NULL;
  }
  return 0;
}


int wave_generate_mipmaps_ksynth(int w, const double *harmonics, int num_harmonics) {
  return wave_generate_mipmaps_ksynth_ctx(&skred_global_engine, w, harmonics, num_harmonics);
}
int wave_generate_mipmaps_fft(int w) {
  return wave_generate_mipmaps_fft_ctx(&skred_global_engine, w);
}
int wave_generate_mipmaps(int w) {
  return wave_generate_mipmaps_ctx(&skred_global_engine, w);
}
void wave_table_init(int flag) {
  wave_table_init_ctx(&skred_global_engine, flag);
}
void wave_free_one(int i) {
  wave_free_one_ctx(&skred_global_engine, i);
}
void wave_free(void) {
  wave_free_ctx(&skred_global_engine);
}
int wave_cue_add(int wave_slot, uint32_t start, uint32_t end, const char *label, int type) {
  return wave_cue_add_ctx(&skred_global_engine, wave_slot, start, end, label, type);
}
int wave_cue_clear(int wave_slot) {
  return wave_cue_clear_ctx(&skred_global_engine, wave_slot);
}
