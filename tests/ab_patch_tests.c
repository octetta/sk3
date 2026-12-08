#if !defined(__APPLE__) && !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif
#include <dirent.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if !defined(_WIN32)
#include <sys/resource.h>
#endif
#include <sys/stat.h>
#include <time.h>

#include "skode.h"
#include "seq.h"
#include "synth.h"
#include "synth-state.h"

#define AB_SAMPLE_RATE 48000
#define AB_BLOCK_FRAMES 128
#define AB_CHANNELS 2
#define AB_MAX_PATCHES 64
#define AB_MAX_VOICES 64

typedef struct {
    double seconds;
    double release_at;
    int voices[AB_MAX_VOICES];
    int voice_count;
} ab_meta_t;

static double now_sec(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

static uint64_t fnv1a_floats(const float *buf, size_t count, uint64_t h) {
    const uint8_t *p = (const uint8_t *)buf;
    size_t nbytes = count * sizeof(float);
    for (size_t i = 0; i < nbytes; i++) {
        h ^= p[i];
        h *= 1099511628211ULL;
    }
    return h;
}

static int write_wav_f32(const char *path, const float *samples, uint32_t frames, uint32_t sr) {
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    uint32_t data_bytes = frames * AB_CHANNELS * (uint32_t)sizeof(float);
    uint32_t riff_size = 36u + data_bytes;
    uint16_t fmt = 3; /* IEEE float */
    uint16_t ch = AB_CHANNELS;
    uint32_t byte_rate = sr * ch * (uint32_t)sizeof(float);
    uint16_t align = ch * (uint16_t)sizeof(float);
    uint16_t bps = 32;
    uint32_t fmt_size = 16;

    fwrite("RIFF", 1, 4, f); fwrite(&riff_size, 4, 1, f); fwrite("WAVE", 1, 4, f);
    fwrite("fmt ", 1, 4, f); fwrite(&fmt_size, 4, 1, f); fwrite(&fmt, 2, 1, f);
    fwrite(&ch, 2, 1, f);   fwrite(&sr, 4, 1, f);        fwrite(&byte_rate, 4, 1, f);
    fwrite(&align, 2, 1, f); fwrite(&bps, 2, 1, f);
    fwrite("data", 1, 4, f); fwrite(&data_bytes, 4, 1, f);
    fwrite(samples, sizeof(float), (size_t)frames * AB_CHANNELS, f);
    fclose(f);
    return 0;
}

static void parse_meta_line(const char *line, ab_meta_t *m) {
    const char *p = strstr(line, "@ab ");
    if (!p) return;
    p += 4;
    const char *s = strstr(p, "seconds=");
    if (s) m->seconds = atof(s + 8);
    const char *r = strstr(p, "release=");
    if (r) m->release_at = atof(r + 8);
    const char *v = strstr(p, "voices=");
    if (v) {
        m->voice_count = 0;
        const char *q = v + 7;
        while (*q && *q != ' ' && *q != '\t' && *q != '\n' && *q != '\r') {
            char *end = NULL;
            long val = strtol(q, &end, 10);
            if (end == q) break;
            if (val >= 0 && val < AB_MAX_VOICES && m->voice_count < AB_MAX_VOICES) {
                m->voices[m->voice_count++] = (int)val;
            }
            q = (*end == ',') ? end + 1 : end;
        }
    }
}

static int cmp_str_ptr(const void *a, const void *b) {
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}

static int ends_with_sk(const char *name) {
    size_t len = strlen(name);
    return len > 3 && strcmp(name + len - 3, ".sk") == 0;
}

static int run_patch(const char *patch_path, const char *patch_name, const char *out_dir) {
    FILE *f = fopen(patch_path, "r");
    if (!f) {
        fprintf(stderr, "FAIL %s: cannot open %s\n", patch_name, patch_path);
        return 1;
    }

    voice_init();
    seq_init();
    delay_clear(&skred_global_engine);
    skode_t ctx = SKODE_EMPTY();
    skode_init(&ctx);

    ab_meta_t meta;
    meta.seconds = 2.0;
    meta.release_at = -1.0;
    meta.voices[0] = 0;
    meta.voice_count = 1;

    char line[4096];
    while (fgets(line, sizeof(line), f)) {
        size_t len = strlen(line);
        while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) {
            line[--len] = '\0';
        }
        if (len == 0) continue;
        if (line[0] == '#') {
            parse_meta_line(line, &meta);
            continue;
        }
        int rc = skode_consume(line, &ctx);
        if (rc != 0) {
            fprintf(stderr, "FAIL %s: skode_consume returned %d on [%s]\n", patch_name, rc, line);
            fclose(f);
            return 1;
        }
    }
    fclose(f);

    if (meta.seconds <= 0.0) meta.seconds = 2.0;
    if (meta.release_at > meta.seconds) meta.release_at = meta.seconds;

    uint32_t total_frames = (uint32_t)(meta.seconds * AB_SAMPLE_RATE);
    uint32_t release_frame = (meta.release_at >= 0.0)
        ? (uint32_t)(meta.release_at * AB_SAMPLE_RATE)
        : UINT32_MAX;
    total_frames = ((total_frames + AB_BLOCK_FRAMES - 1) / AB_BLOCK_FRAMES) * AB_BLOCK_FRAMES;

    float *wav_buf = out_dir ? (float *)calloc((size_t)total_frames * AB_CHANNELS, sizeof(float)) : NULL;
    float block_out[AB_BLOCK_FRAMES * AB_CHANNELS];
    float block_in[AB_BLOCK_FRAMES * AB_CHANNELS];
    memset(block_in, 0, sizeof(block_in));

    double cpu_sec = 0.0;
    int released = 0;
    int nan_count = 0;
    double sum_sq = 0.0;
    float peak = 0.0f;
    uint64_t hash = 14695981039346656037ULL;

    for (uint32_t pos = 0; pos < total_frames; pos += AB_BLOCK_FRAMES) {
        if (!released && pos >= release_frame) {
            released = 1;
            for (int i = 0; i < meta.voice_count; i++) {
                char rel_cmd[32];
                snprintf(rel_cmd, sizeof(rel_cmd), "v%d off", meta.voices[i]);
                skode_consume(rel_cmd, &ctx);
            }
        }

        memset(block_out, 0, sizeof(block_out));
        double t0 = now_sec();
        synth_capture(&skred_global_engine, block_out, block_in, AB_BLOCK_FRAMES, AB_CHANNELS, AB_CHANNELS, NULL);
        cpu_sec += now_sec() - t0;

        for (int i = 0; i < AB_BLOCK_FRAMES * AB_CHANNELS; i++) {
            float s = block_out[i];
            if (!isfinite(s)) {
                nan_count++;
            } else {
                float a = fabsf(s);
                if (a > peak) peak = a;
                sum_sq += (double)s * (double)s;
            }
        }
        hash = fnv1a_floats(block_out, AB_BLOCK_FRAMES * AB_CHANNELS, hash);
        if (wav_buf) {
            memcpy(wav_buf + (size_t)pos * AB_CHANNELS, block_out, sizeof(block_out));
        }
    }

    double rms = sqrt(sum_sq / (double)((size_t)total_frames * AB_CHANNELS));
    double rt = (cpu_sec > 0.0) ? (meta.seconds / cpu_sec) : 0.0;

    printf("AB %-28s | %.2fs | cpu=%6.2fms (%5.1fx RT) | peak=%.4f rms=%.4f | hash=%016llx\n",
           patch_name, meta.seconds, cpu_sec * 1000.0, rt, peak, rms, (unsigned long long)hash);

    if (wav_buf && out_dir) {
        char out_path[1024];
        snprintf(out_path, sizeof(out_path), "%s/%s.wav", out_dir, patch_name);
        if (write_wav_f32(out_path, wav_buf, total_frames, AB_SAMPLE_RATE) != 0) {
            fprintf(stderr, "FAIL %s: cannot write %s\n", patch_name, out_path);
            free(wav_buf);
            return 1;
        }
    }
    free(wav_buf);

    if (nan_count > 0) {
        fprintf(stderr, "FAIL %s: %d non-finite samples\n", patch_name, nan_count);
        return 1;
    }
    if (peak < 0.001f || rms < 0.0001) {
        fprintf(stderr, "FAIL %s: silent output (peak=%.6f rms=%.6f)\n", patch_name, peak, rms);
        return 1;
    }
    if (peak > 1.05f) {
        fprintf(stderr, "FAIL %s: clipped output (peak=%.4f)\n", patch_name, peak);
        return 1;
    }
    return 0;
}

int main(int argc, char **argv) {
    const char *patch_dir = "patches/ab";
    const char *out_dir = NULL;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--out-dir") == 0 && i + 1 < argc) {
            out_dir = argv[++i];
        } else if (argv[i][0] != '-') {
            patch_dir = argv[i];
        }
    }

    if (out_dir) mkdir(out_dir, 0755);

    DIR *d = opendir(patch_dir);
    if (!d) {
        fprintf(stderr, "FAIL: cannot open patch dir %s\n", patch_dir);
        return 1;
    }

    char *names[AB_MAX_PATCHES];
    int count = 0;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL && count < AB_MAX_PATCHES) {
        if (ends_with_sk(ent->d_name)) {
            names[count++] = strdup(ent->d_name);
        }
    }
    closedir(d);

    if (count == 0) {
        fprintf(stderr, "FAIL: no .sk patches found in %s\n", patch_dir);
        return 1;
    }
    qsort(names, (size_t)count, sizeof(names[0]), cmp_str_ptr);

    synth_sample_rate_set(AB_SAMPLE_RATE);
    synth_init(64);
    wave_table_init(0);

    int failures = 0;
    for (int i = 0; i < count; i++) {
        char full[1024];
        snprintf(full, sizeof(full), "%s/%s", patch_dir, names[i]);
        failures += run_patch(full, names[i], out_dir);
        free(names[i]);
    }

    long max_rss_kb = 0;
#if !defined(_WIN32)
    struct rusage ru;
    if (getrusage(RUSAGE_SELF, &ru) == 0) {
#ifdef __APPLE__
        max_rss_kb = ru.ru_maxrss / 1024L;
#else
        max_rss_kb = ru.ru_maxrss;
#endif
    }
#endif

    if (failures > 0) {
        fprintf(stderr, "AB patch suite FAILED (%d failures) | peak_rss=%ld KB\n", failures, max_rss_kb);
        return 1;
    }
    printf("AB patch suite PASSED (%d patches) | peak_rss=%ld KB (%.2f MB)\n",
           count, max_rss_kb, (double)max_rss_kb / 1024.0);
    return 0;
}
