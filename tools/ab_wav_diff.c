#include <dirent.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static float *read_wav_f32(const char *path, uint32_t *out_samples) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long fsz = ftell(f);
    if (fsz < 44) { fclose(f); return NULL; }
    fseek(f, 44, SEEK_SET);
    uint32_t count = (uint32_t)((fsz - 44) / (long)sizeof(float));
    float *buf = (float *)malloc((size_t)count * sizeof(float));
    if (!buf) { fclose(f); return NULL; }
    size_t got = fread(buf, sizeof(float), count, f);
    fclose(f);
    *out_samples = (uint32_t)got;
    return buf;
}

static int ends_with_wav(const char *name) {
    size_t len = strlen(name);
    return len > 4 && strcmp(name + len - 4, ".wav") == 0;
}

static int cmp_str_ptr(const void *a, const void *b) {
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}

int main(int argc, char **argv) {
    if (argc != 3) {
        fprintf(stderr, "Usage: %s <dir_a> <dir_b>\n", argv[0]);
        return 2;
    }

    DIR *d = opendir(argv[1]);
    if (!d) { fprintf(stderr, "Cannot open %s\n", argv[1]); return 2; }
    char *names[128];
    int count = 0;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL && count < 128) {
        if (ends_with_wav(ent->d_name)) names[count++] = strdup(ent->d_name);
    }
    closedir(d);
    qsort(names, (size_t)count, sizeof(names[0]), cmp_str_ptr);

    for (int i = 0; i < count; i++) {
        char pa[1024], pb[1024];
        snprintf(pa, sizeof(pa), "%s/%s", argv[1], names[i]);
        snprintf(pb, sizeof(pb), "%s/%s", argv[2], names[i]);
        uint32_t na = 0, nb = 0;
        float *a = read_wav_f32(pa, &na);
        float *b = read_wav_f32(pb, &nb);
        if (!a || !b) {
            printf("%-32s | MISSING\n", names[i]);
            free(a); free(b); free(names[i]);
            continue;
        }
        uint32_t n = na < nb ? na : nb;
        double sum_sig = 0.0, sum_err = 0.0;
        float max_diff = 0.0f;
        for (uint32_t j = 0; j < n; j++) {
            float diff = fabsf(a[j] - b[j]);
            if (diff > max_diff) max_diff = diff;
            sum_sig += (double)a[j] * (double)a[j];
            sum_err += (double)diff * (double)diff;
        }
        double rms_err = sqrt(sum_err / (double)n);
        double snr_db = (sum_err == 0.0) ? 999.0 : 10.0 * log10(sum_sig / sum_err);
        if (sum_err == 0.0 && na == nb) {
            printf("%-32s | BIT-EXACT (max_diff=0)\n", names[i]);
        } else {
            printf("%-32s | max_diff=%.6f | rms_diff=%.6f | SNR=%.1f dB\n",
                   names[i], max_diff, rms_err, snr_db);
        }
        free(a); free(b); free(names[i]);
    }
    return 0;
}
