#include "sk_dsp_grain.h"
#include "sk_dsp.h"
#include <math.h>
#include <string.h>

static float hann_lut[SK_GRAIN_LUT_SIZE];
static int hann_lut_ready = 0;

void sk_grain_init_lut(void) {
    for (int i = 0; i < SK_GRAIN_LUT_SIZE; i++) {
        hann_lut[i] = sk_hann_window(i, SK_GRAIN_LUT_SIZE + 1);
    }
    hann_lut_ready = 1;
}

static inline float sk_grain_lut_lookup(double phase) {
    double p = phase - floor(phase);
    double pos = p * (double)SK_GRAIN_LUT_SIZE;
    int idx0 = (int)pos;
    if (idx0 < 0) idx0 = 0;
    if (idx0 >= SK_GRAIN_LUT_SIZE) idx0 %= SK_GRAIN_LUT_SIZE;
    int idx1 = (idx0 + 1) % SK_GRAIN_LUT_SIZE;
    float frac = (float)(pos - floor(pos));
    return sk_lerp(hann_lut[idx0], hann_lut[idx1], frac);
}

static inline uint32_t sk_grain_xorshift32(uint32_t *state) {
    uint32_t x = *state;
    if (x == 0) x = 0x6D2B79F5u;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *state = x;
    return x;
}

static inline float sk_grain_rand_bipolar(uint32_t *state) {
    uint32_t r = sk_grain_xorshift32(state);
    /* Map top 24 bits to [-1.0f, 1.0f] */
    float u = (float)(r >> 8) * (1.0f / 8388608.0f);
    return u - 1.0f;
}

static inline double sk_grain_wrap_pos(double pos, double len) {
    double r = pos - floor(pos / len) * len;
    if (r < 0.0) r += len;
    if (r >= len) r -= len;
    return r;
}

static inline float sk_grain_read_linear(const float *src, size_t src_len, double pos) {
    double len_d = (double)src_len;
    double w = sk_grain_wrap_pos(pos, len_d);
    size_t i0 = (size_t)w;
    if (i0 >= src_len) i0 = src_len - 1;
    size_t i1 = (i0 + 1 < src_len) ? (i0 + 1) : 0;
    float frac = (float)(w - floor(w));
    return sk_lerp(src[i0], src[i1], frac);
}

void sk_grain_init(sk_grain_state_t *st, uint32_t seed) {
    if (!st) return;
    if (!hann_lut_ready) {
        sk_grain_init_lut();
    }
    st->grain_pos = 0.0;
    st->rng_state = seed ? seed : 0x6D2B79F5u;
    for (int h = 0; h < SK_GRAIN_HEADS; h++) {
        st->phase[h] = (double)h / (double)SK_GRAIN_HEADS;
        st->start[h] = 0.0;
    }
}

void sk_grain_process(sk_grain_state_t *st, const sk_grain_params_t *p,
                      const float *src, size_t src_len,
                      float *out, int frames) {
    if (!st || !p || !out || frames <= 0) return;
    if (!src || src_len == 0 || p->grain_size < 1.0f) {
        memset(out, 0, (size_t)frames * sizeof(float));
        return;
    }
    if (!hann_lut_ready) {
        sk_grain_init_lut();
    }

    const double gsize = (double)p->grain_size;
    const double dphase = (double)p->pitch_ratio / gsize;
    const double dpos = (double)p->tempo_ratio;
    const double len_d = (double)src_len;
    const float gain = 2.0f / (float)SK_GRAIN_HEADS;

    for (int n = 0; n < frames; n++) {
        float sum = 0.0f;
        for (int h = 0; h < SK_GRAIN_HEADS; h++) {
            double ph = st->phase[h];
            double read_pos = st->start[h] + ph * gsize;
            float w = sk_grain_lut_lookup(ph);
            sum += sk_grain_read_linear(src, src_len, read_pos) * w;
        }
        out[n] = sum * gain;
        st->grain_pos = sk_grain_wrap_pos(st->grain_pos + dpos, len_d);

        for (int h = 0; h < SK_GRAIN_HEADS; h++) {
            double next_ph = st->phase[h] + dphase;
            if (next_ph >= 1.0 || next_ph < 0.0) {
                next_ph -= floor(next_ph);
                double jit = (p->jitter > 0.0f)
                    ? ((double)sk_grain_rand_bipolar(&st->rng_state) * (double)p->jitter)
                    : 0.0;
                st->start[h] = sk_grain_wrap_pos(st->grain_pos + jit, len_d);
            }
            st->phase[h] = next_ph;
        }
    }
}
