/*
 * machine_demo_parity_tests.c - Phase 6 parity gate:
 * Exports showcase .sk demos to .skb bundles and verifies sk3_machine_player
 * renders non-zero audio matching full sk3 RMS within tolerance.
 */
#include "api.h"
#include "skred_bundle.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int measure_sk3_headless_rms(const char *sk_path, const char *skb_path,
                                    double seconds, float *out_rms) {
  if (skred_start_headless(256, 48000) != 0) return -1;
  char cmd[1024];
  snprintf(cmd, sizeof(cmd), "[%s] /ls", sk_path);
  skred_command(cmd);

  if (skred_bundle_export_file(skb_path, -1) <= 0) {
    skred_stop();
    return -1;
  }
  skred_command("0 scene/now");

  const unsigned int total_frames = (unsigned int)(seconds * 48000.0);
  const unsigned int block = 4800;
  float left[4800], right[4800];
  double sum_sq = 0.0;
  unsigned int done = 0;

  while (done < total_frames) {
    unsigned int n = (total_frames - done) < block ? (total_frames - done) : block;
    memset(left, 0, (size_t)n * sizeof(float));
    memset(right, 0, (size_t)n * sizeof(float));
    skred_process_stereo(left, right, n);
    for (unsigned int i = 0; i < n; i++) {
      sum_sq += (double)left[i] * (double)left[i] +
                (double)right[i] * (double)right[i];
    }
    done += n;
  }
  skred_stop();
  *out_rms = (float)sqrt(sum_sq / (double)(done * 2));
  return 0;
}

static int run_player_rms(const char *player_bin, const char *skb_path,
                          double seconds, float *out_rms) {
  char cmd[1200];
  snprintf(cmd, sizeof(cmd), "\"%s\" \"%s\" --seconds %.2f",
           player_bin, skb_path, seconds);
  FILE *p = popen(cmd, "r");
  if (!p) return -1;
  char line[512];
  int found = 0;
  while (fgets(line, sizeof(line), p)) {
    char *r = strstr(line, "rms=");
    if (r && sscanf(r, "rms=%f", out_rms) == 1) {
      found = 1;
    }
  }
  int rc = pclose(p);
  return (rc == 0 && found) ? 0 : -1;
}

int main(int argc, char **argv) {
  if (argc < 3) {
    fprintf(stderr, "Usage: %s <sk3_machine_player> <demos_dir>\n", argv[0]);
    return 1;
  }
  const char *player_bin = argv[1];
  const char *demos_dir = argv[2];
  const char *demos[] = {
    "run_to_the_sun.sk",
    "kontrol_808.sk",
    "i_feel_love.sk",
    "holiday_club.sk",
  };
  const double seconds = 2.0;
  int failures = 0;

  for (size_t i = 0; i < sizeof(demos) / sizeof(demos[0]); i++) {
    char sk_path[512], skb_path[512];
    snprintf(sk_path, sizeof(sk_path), "%s/%s", demos_dir, demos[i]);
    snprintf(skb_path, sizeof(skb_path), "/tmp/sk3_p6_%zu.skb", i);

    float full_rms = 0.0f, machine_rms = 0.0f;
    if (measure_sk3_headless_rms(sk_path, skb_path, seconds, &full_rms) != 0) {
      fprintf(stderr, "FAIL %s: headless export/render failed\n", demos[i]);
      failures++;
      continue;
    }
    if (run_player_rms(player_bin, skb_path, seconds, &machine_rms) != 0) {
      fprintf(stderr, "FAIL %s: sk3_machine_player failed\n", demos[i]);
      failures++;
      remove(skb_path);
      continue;
    }
    remove(skb_path);

    float diff = fabsf(full_rms - machine_rms);
    printf("PARITY %-20s full_rms=%.4f machine_rms=%.4f diff=%.4f\n",
           demos[i], full_rms, machine_rms, diff);
    if (full_rms <= 0.005f || machine_rms <= 0.005f || diff > 0.05f) {
      fprintf(stderr, "FAIL %s: parity out of bounds\n", demos[i]);
      failures++;
    }
  }

  return failures ? 1 : 0;
}
