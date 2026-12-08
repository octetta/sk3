#include <dirent.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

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

static double env_cosine_similarity(const float *a, const float *b, uint32_t n) {
    const uint32_t hop = 960; /* 10 ms at 48 kHz stereo */
    double dot = 0.0, na = 0.0, nb = 0.0;
    for (uint32_t pos = 0; pos + hop <= n; pos += hop) {
        double sa = 0.0, sb = 0.0;
        for (uint32_t i = 0; i < hop; i++) {
            double va = a[pos + i];
            double vb = b[pos + i];
            sa += va * va;
            sb += vb * vb;
        }
        double ra = sqrt(sa / (double)hop);
        double rb = sqrt(sb / (double)hop);
        dot += ra * rb;
        na += ra * ra;
        nb += rb * rb;
    }
    if (na <= 0.0 || nb <= 0.0) return 0.0;
    return dot / (sqrt(na) * sqrt(nb));
}

static double spectral_cosine_similarity(const float *a, const float *b, uint32_t n) {
    enum { NFFT = 256, BINS = 129 };
    const uint32_t step = 4096; /* mono frames (~85 ms stride) */
    uint32_t frames = n / 2;
    if (frames < NFFT) return 1.0;

    static double hann[NFFT];
    static int hann_init = 0;
    if (!hann_init) {
        for (int k = 0; k < NFFT; k++) {
            hann[k] = 0.5 * (1.0 - cos(2.0 * M_PI * (double)k / (double)(NFFT - 1)));
        }
        hann_init = 1;
    }

    double w_sum = 0.0;
    double weighted_sim = 0.0;

    for (uint32_t f0 = 0; f0 + NFFT <= frames; f0 += step) {
        double ma[BINS], mb[BINS];
        double na = 0.0, nb = 0.0, dot = 0.0;
        for (int bin = 0; bin < BINS; bin++) {
            double rea = 0.0, ima = 0.0, reb = 0.0, imb = 0.0;
            double w = 2.0 * M_PI * (double)bin / (double)NFFT;
            for (int k = 0; k < NFFT; k++) {
                uint32_t idx = (f0 + (uint32_t)k) * 2;
                double xa = 0.5 * ((double)a[idx] + (double)a[idx + 1]) * hann[k];
                double xb = 0.5 * ((double)b[idx] + (double)b[idx + 1]) * hann[k];
                double c = cos(w * (double)k);
                double s = sin(w * (double)k);
                rea += xa * c; ima -= xa * s;
                reb += xb * c; imb -= xb * s;
            }
            ma[bin] = sqrt(rea * rea + ima * ima);
            mb[bin] = sqrt(reb * reb + imb * imb);
            dot += ma[bin] * mb[bin];
            na += ma[bin] * ma[bin];
            nb += mb[bin] * mb[bin];
        }
        double energy = sqrt(na + nb);
        if (na > 1e-12 && nb > 1e-12) {
            double sim = dot / (sqrt(na) * sqrt(nb));
            weighted_sim += sim * energy;
            w_sum += energy;
        }
    }
    return (w_sum > 0.0) ? (weighted_sim / w_sum) : 1.0;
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
        double snr_db = (sum_err == 0.0) ? 999.0 : 10.0 * log10(sum_sig / sum_err);
        if (sum_err == 0.0 && na == nb) {
            printf("%-32s | BIT-EXACT (env=1.0000 spec=1.0000)\n", names[i]);
        } else {
            double env_sim = env_cosine_similarity(a, b, n);
            double spec_sim = spectral_cosine_similarity(a, b, n);
            printf("%-32s | max_diff=%.4f SNR=%5.1fdB | env=%.4f spec=%.4f\n",
                   names[i], max_diff, snr_db, env_sim, spec_sim);
        }
        free(a); free(b); free(names[i]);
    }
    return 0;
}
