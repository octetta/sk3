/*
 * sk_dsp_grain.h - Zero-Allocation 4-Head Eltro-Style Granular / Rate-Changer
 *
 * Pure C99 module for sk_dsp, reusable by sk3 (native and WebAssembly).
 * Zero heap allocations, zero audio-thread trigonometric calls.
 */

#ifndef SK_DSP_GRAIN_H
#define SK_DSP_GRAIN_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SK_GRAIN_HEADS 4
#define SK_GRAIN_LUT_SIZE 512

typedef struct sk_grain_params {
    float grain_size;  /* Grain length in samples (e.g. 512.0f - 4096.0f) */
    float pitch_ratio; /* Read speed inside grain; negative = reverse */
    float tempo_ratio; /* Scan speed through source buffer; 0.0f = freeze */
    float jitter;      /* Random latch offset in samples; 0.0f = Eltro mode */
} sk_grain_params_t;

typedef struct sk_grain_state {
    double grain_pos;
    double phase[SK_GRAIN_HEADS];
    double start[SK_GRAIN_HEADS];
    uint32_t rng_state;
} sk_grain_state_t;

/* One-time initialization of the shared 512-entry Hann window LUT */
void sk_grain_init_lut(void);

/* Initialize/reset granular state with staggered 4-head phases (0, 0.25, 0.5, 0.75) */
void sk_grain_init(sk_grain_state_t *st, uint32_t seed);

/* Process a mono block from src[0..src_len-1] into out[0..frames-1] */
void sk_grain_process(sk_grain_state_t *st, const sk_grain_params_t *p,
                      const float *src, size_t src_len,
                      float *out, int frames);

#ifdef __cplusplus
}
#endif

#endif /* SK_DSP_GRAIN_H */
