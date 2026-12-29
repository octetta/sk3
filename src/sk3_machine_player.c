/*
 * sk3_machine_player.c - Minimal standalone Musical Machine CLI player
 * Links Layer 1 (sk3_dsp) + Layer 2 (sk3_clock / skred_bundle) only.
 * Zero Skode parser/compiler, HTTP, UDP, MIDI, recorder, scope-ipc, or audio drivers.
 */
#include "skred_bundle.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void print_usage(const char *prog) {
  fprintf(stderr, "Usage: %s <bundle.skb> [--seconds N] [--dump]\n", prog);
}

int main(int argc, char **argv) {
  const char *path = NULL;
  double seconds = 2.0;
  int dump_only = 0;

  for (int i = 1; i < argc; i++) {
    if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
      print_usage(argv[0]);
      return 0;
    } else if (strcmp(argv[i], "--dump") == 0) {
      dump_only = 1;
    } else if (strcmp(argv[i], "--seconds") == 0 && i + 1 < argc) {
      seconds = atof(argv[++i]);
      if (seconds <= 0.0 || seconds > 600.0) seconds = 2.0;
    } else if (!path) {
      path = argv[i];
    } else {
      print_usage(argv[0]);
      return 1;
    }
  }

  if (!path) {
    print_usage(argv[0]);
    return 1;
  }

  if (dump_only) {
    return skred_bundle_dump_file(path, stdout) == 0 ? 0 : 1;
  }

  FILE *f = fopen(path, "rb");
  if (!f) {
    fprintf(stderr, "sk3_machine_player: cannot open %s\n", path);
    return 1;
  }
  if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return 1; }
  long sz = ftell(f);
  if (sz <= 0 || fseek(f, 0, SEEK_SET) != 0) { fclose(f); return 1; }

  uint8_t *buf = (uint8_t *)malloc((size_t)sz);
  if (!buf || fread(buf, 1, (size_t)sz, f) != (size_t)sz) {
    fclose(f);
    free(buf);
    return 1;
  }
  fclose(f);

  const double sr = 48000.0;
  skred_dsp_config_t dsp_cfg = { .sample_rate = sr, .max_voices = 256, .max_waves = 0 };
  skred_dsp_t *dsp = skred_dsp_create(&dsp_cfg);
  skred_bundle_player_t *player = skred_bundle_player_create(dsp);
  skred_clock_callbacks_t cbs = { .user = player, .exec_step = skred_bundle_exec_step };
  skred_clock_t *clk = skred_clock_create(sr, &cbs);

  if (!dsp || !player || !clk || skred_bundle_load(player, buf, (size_t)sz) != 0) {
    fprintf(stderr, "sk3_machine_player: failed to load %s\n", path);
    if (clk) skred_clock_destroy(clk);
    if (player) skred_bundle_player_destroy(player);
    if (dsp) skred_dsp_destroy(dsp);
    free(buf);
    return 1;
  }

  const uint64_t total_frames = (uint64_t)(seconds * sr);
  const unsigned int block_frames = 4800;
  float out[4800 * 2];
  double sum_sq = 0.0;
  float peak = 0.0f;
  uint64_t rendered = 0;

  while (rendered < total_frames) {
    unsigned int n = (unsigned int)((total_frames - rendered) < block_frames
                                    ? (total_frames - rendered)
                                    : block_frames);
    memset(out, 0, (size_t)n * 2 * sizeof(float));
    skred_clock_process_block(clk, dsp, out, NULL, n, 2, 0);
    for (unsigned int i = 0; i < n * 2; i++) {
      float s = out[i];
      float a = s < 0.0f ? -s : s;
      if (a > peak) peak = a;
      sum_sq += (double)s * (double)s;
    }
    rendered += n;
  }

  double rms = sqrt(sum_sq / (double)(rendered * 2));
  printf("sk3_machine_player: %s (%ld bytes) frames=%llu rms=%.4f peak=%.4f\n",
         path, sz, (unsigned long long)rendered, rms, peak);

  skred_clock_destroy(clk);
  skred_bundle_player_destroy(player);
  skred_dsp_destroy(dsp);
  free(buf);
  return rms > 0.001 ? 0 : 1;
}
