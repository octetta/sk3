/*
 * sk_speech.h - Single-header C99 Klatt/Holmes formant & phoneme speech engine
 *
 * Extracted from octetta/sk3 (src/sk_dsp.h Sections 10, 11, 15).
 * Includes:
 *   - 5-pole parallel formant bank + Rosenberg-Klatt glottal pulse
 *   - ARPAbet phoneme DSL compiler + 6 voice personas (Paul, Harry, Betty, SAM, Robot, Elf)
 *   - Pure-C 10th-order LPC speech-to-phoneme analyzer (sk_speech_analyze_pcm)
 *
 * MIT License - Copyright (c) 2026 octetta (Joseph E. Stewart)
 */
#ifndef SK_SPEECH_H
#define SK_SPEECH_H

#define SK_SPEECH_VERSION "0.1.0"

#include <ctype.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#define strcasecmp _stricmp
#else
#include <strings.h>
#endif

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#ifndef SK_META_H
#define SK_MAX_CUES 256
typedef enum {
    SK_CUE_POINT = 0,
    SK_CUE_LOOP_SUSTAIN = 1,
    SK_CUE_LOOP_RELEASE = 2,
    SK_CUE_SLICE = 3,
    SK_CUE_WORD = 4
} sk_cue_type_t;
typedef struct {
    uint32_t start;
    uint32_t end;
    uint16_t type;
    char label[32];
} sk_cue_t;
#endif

#ifndef SK_DSP_H
static inline float sk_clampf(float val, float min_val, float max_val) {
    if (isnan(val)) return min_val;
    return fmaxf(min_val, fminf(val, max_val));
}

/* 64-bit Knuth MMIX Linear Congruential Generator */
typedef struct {
    uint64_t state;
} sk_rng_t;

static inline void sk_rng_init(sk_rng_t *rng, uint64_t seed) {
    rng->state = seed ? seed : 1ULL;
}

static inline uint64_t sk_rng_next(sk_rng_t *rng) {
    rng->state = rng->state * 6364136223846793005ULL + 1442695040888963407ULL;
    return rng->state;
}

static inline float sk_rng_float(sk_rng_t *rng) {
    uint32_t val = (uint32_t)(sk_rng_next(rng) >> 32);
    return (float)((int32_t)val) / 2147483648.0f;
}

typedef enum {
    SK_BIQUAD_LOWPASS,
    SK_BIQUAD_HIGHPASS,
    SK_BIQUAD_BANDPASS,
    SK_BIQUAD_NOTCH,
    SK_BIQUAD_ALLPASS,
    SK_BIQUAD_LP_BP
} sk_biquad_type_t;

typedef struct {
    float b0, b1, b2, a1, a2;
    float x1, x2, y1, y2;
    float drive;
} sk_biquad_t;

static inline void sk_biquad_set(sk_biquad_t *b, sk_biquad_type_t type, float f, float q, float sr) {
    if (!b) return;
    if (sr <= 0.0f || f <= 0.0f) {
        b->b0 = 1.0f; b->b1 = b->b2 = b->a1 = b->a2 = 0.0f;
        return;
    }
    float omega = 2.0f * (float)M_PI * f / sr;
    float sin_omega = sinf(omega);
    float cos_omega = cosf(omega);
    float q_val = q < 0.01f ? 0.01f : q;
    float alpha = sin_omega / (2.0f * q_val);

    float a0 = 1.0f, a1 = 0.0f, a2 = 0.0f, b0 = 1.0f, b1 = 0.0f, b2 = 0.0f;

    switch (type) {
        case SK_BIQUAD_LOWPASS:
            b0 = (1.0f - cos_omega) * 0.5f;
            b1 = 1.0f - cos_omega;
            b2 = (1.0f - cos_omega) * 0.5f;
            a0 = 1.0f + alpha;
            a1 = -2.0f * cos_omega;
            a2 = 1.0f - alpha;
            break;
        case SK_BIQUAD_HIGHPASS:
            b0 = (1.0f + cos_omega) * 0.5f;
            b1 = -(1.0f + cos_omega);
            b2 = (1.0f + cos_omega) * 0.5f;
            a0 = 1.0f + alpha;
            a1 = -2.0f * cos_omega;
            a2 = 1.0f - alpha;
            break;
        case SK_BIQUAD_BANDPASS:
            b0 = alpha;
            b1 = 0.0f;
            b2 = -alpha;
            a0 = 1.0f + alpha;
            a1 = -2.0f * cos_omega;
            a2 = 1.0f - alpha;
            break;
        case SK_BIQUAD_NOTCH:
            b0 = 1.0f;
            b1 = -2.0f * cos_omega;
            b2 = 1.0f;
            a0 = 1.0f + alpha;
            a1 = -2.0f * cos_omega;
            a2 = 1.0f - alpha;
            break;
        case SK_BIQUAD_ALLPASS:
            b0 = 1.0f - alpha;
            b1 = -2.0f * cos_omega;
            b2 = 1.0f + alpha;
            a0 = 1.0f + alpha;
            a1 = -2.0f * cos_omega;
            a2 = 1.0f - alpha;
            break;
        case SK_BIQUAD_LP_BP:
            b0 = ((1.0f - cos_omega) * 0.5f) + alpha;
            b1 = 1.0f - cos_omega;
            b2 = ((1.0f - cos_omega) * 0.5f) - alpha;
            a0 = 1.0f + alpha;
            a1 = -2.0f * cos_omega;
            a2 = 1.0f - alpha;
            break;
    }

    float inv_a0 = 1.0f / a0;
    b->b0 = b0 * inv_a0;
    b->b1 = b1 * inv_a0;
    b->b2 = b2 * inv_a0;
    b->a1 = a1 * inv_a0;
    b->a2 = a2 * inv_a0;
}

static inline void sk_biquad_init(sk_biquad_t *b, sk_biquad_type_t type, float f, float q, float sr) {
    if (!b) return;
    b->x1 = b->x2 = b->y1 = b->y2 = 0.0f;
    b->drive = 0.0f;
    sk_biquad_set(b, type, f, q, sr);
}

static inline float sk_biquad_step(sk_biquad_t *b, float in) {
    float out = b->b0 * in + b->b1 * b->x1 + b->b2 * b->x2 - b->a1 * b->y1 - b->a2 * b->y2;
    b->x2 = b->x1;
    b->x1 = in;
    b->y2 = b->y1;
    b->y1 = out;
    return out;
}

/* Cubic soft-clipping with C1-continuous boundary at peak unity */
static inline float sk_softclip_cubic(float in, float drive) {
    if (drive <= 0.0f) return in;
    float d = in * drive;
    if (d > 1.0f) d = 1.0f;
    else if (d < -1.0f) d = -1.0f;
    return (d - (d * d * d) * (1.0f / 3.0f)) * 1.5f;
}

static inline float sk_lerp(float a, float b, float frac) {
    return a + frac * (b - a);
}


#endif /* !SK_DSP_H */

/* =========================================================================
 * 10. Vocal Tract & Formant Synthesis
 * ========================================================================= */

#define SK_FORMANTS_COUNT 5

typedef enum {
    SK_VOWEL_A = 0, /* /ɑ/ father */
    SK_VOWEL_E = 1, /* /e/ bed */
    SK_VOWEL_I = 2, /* /i/ meet */
    SK_VOWEL_O = 3, /* /o/ boat */
    SK_VOWEL_U = 4, /* /u/ boot */
    SK_VOWEL_COUNT = 5
} sk_vowel_id_t;

/* Single formant bandpass resonator (constant 0 dB peak) */
typedef struct {
    float freq;
    float bandwidth;
    float gain;
    float a1, a2, b0;
    float x1, x2;
    float y1, y2;
} sk_formant_resonator_t;

typedef struct {
    sk_formant_resonator_t formants[SK_FORMANTS_COUNT];
    float sample_rate;
    float current_x;
    float current_y;
} sk_formant_bank_t;

/* Rosenberg-Klatt C1-continuous glottal pulse generator for natural voiced excitation without clicks.
 * Uses an asymmetric shape with rapid closing phase to produce natural high-frequency harmonic brilliance. */
static inline float sk_glottal_pulse(float phase, float open_quotient) {
    phase = sk_clampf(phase, 0.0f, 1.0f);
    open_quotient = sk_clampf(open_quotient, 0.2f, 0.85f);

    if (phase >= open_quotient) {
        return 0.0f; /* Glottis closed */
    }

    /* Asymmetric glottal pulse: 80% opening rise, 20% rapid closing snap */
    float t_open = open_quotient * 0.80f;
    float t_close = open_quotient - t_open;

    if (phase < t_open) {
        /* Opening phase: smooth raised-cosine rise from 0.0 to 1.0 */
        float theta = (float)M_PI * (phase / t_open);
        return 0.5f * (1.0f - cosf(theta));
    } else {
        /* Closing phase: rapid cosine fall from 1.0 to 0.0 (C0 and C1 continuous at closure) */
        float theta = ((float)M_PI * 0.5f) * ((phase - t_open) / t_close);
        return cosf(theta);
    }
}

/* Initialize single formant resonator */
static inline void sk_formant_resonator_set(sk_formant_resonator_t *res, float freq, float bw, float gain, float sample_rate) {
    if (!res) return;
    if (sample_rate < 1000.0f) sample_rate = 48000.0f;
    if (freq < 50.0f) freq = 50.0f;
    if (freq > sample_rate * 0.45f) freq = sample_rate * 0.45f;
    if (bw < 10.0f) bw = 10.0f;

    res->freq = freq;
    res->bandwidth = bw;
    res->gain = gain;

    float r = expf(-(float)M_PI * bw / sample_rate);
    float omega = 2.0f * (float)M_PI * freq / sample_rate;

    res->a1 = -2.0f * r * cosf(omega);
    res->a2 = r * r;
    res->b0 = (1.0f - r) * 0.5f;
}

static inline float sk_formant_resonator_step(sk_formant_resonator_t *res, float in) {
    if (!res) return 0.0f;
    /* 2-pole 2-zero constant-peak bandpass: y[n] = b0*(x[n] - x[n-2]) - a1*y[n-1] - a2*y[n-2]
     * Rejects DC/sub-bass thrum completely while normalizing peak formant resonance to 0 dB */
    float y = res->b0 * (in - res->x2) - res->a1 * res->y1 - res->a2 * res->y2;
    res->x2 = res->x1;
    res->x1 = in;
    res->y2 = res->y1;
    res->y1 = y;
    return y * res->gain;
}

/* Initialize formant filter bank */
static inline void sk_formant_bank_init(sk_formant_bank_t *fb, float sample_rate) {
    if (!fb) return;
    memset(fb, 0, sizeof(*fb));
    fb->sample_rate = sample_rate > 1000.0f ? sample_rate : 48000.0f;
}

/* Configure formant bank to standard canonical vowel */
static inline void sk_formant_bank_set_vowel(sk_formant_bank_t *fb, sk_vowel_id_t vowel) {
    if (!fb) return;

    /* Formant frequencies (Hz) for A, E, I, O, U: F1, F2, F3, F4, F5 */
    static const float F[5][5] = {
        { 730.0f, 1090.0f, 2440.0f, 3500.0f, 4500.0f }, /* A */
        { 530.0f, 1840.0f, 2480.0f, 3500.0f, 4500.0f }, /* E */
        { 270.0f, 2290.0f, 3010.0f, 3500.0f, 4500.0f }, /* I */
        { 500.0f,  850.0f, 2250.0f, 3500.0f, 4500.0f }, /* O */
        { 300.0f,  870.0f, 2240.0f, 3500.0f, 4500.0f }  /* U */
    };
    /* Bandwidths (Hz) */
    static const float B[5][5] = {
        { 130.0f,  100.0f, 170.0f, 250.0f, 300.0f }, /* A */
        { 100.0f,  100.0f, 150.0f, 250.0f, 300.0f }, /* E */
        {  60.0f,  100.0f, 200.0f, 250.0f, 300.0f }, /* I */
        {  80.0f,   80.0f, 100.0f, 250.0f, 300.0f }, /* O */
        {  60.0f,   80.0f, 100.0f, 250.0f, 300.0f }  /* U */
    };
    /* Calibrated Relative Gains for crisp high-end brilliance */
    static const float G[5][5] = {
        { 1.0f, 0.70f, 0.55f, 0.38f, 0.28f }, /* A */
        { 1.0f, 0.75f, 0.60f, 0.40f, 0.30f }, /* E */
        { 1.0f, 0.65f, 0.55f, 0.38f, 0.28f }, /* I */
        { 1.0f, 0.65f, 0.35f, 0.25f, 0.20f }, /* O */
        { 1.0f, 0.55f, 0.30f, 0.25f, 0.20f }  /* U */
    };

    int v = (int)vowel;
    if (v < 0 || v >= SK_VOWEL_COUNT) v = 0;

    for (int i = 0; i < SK_FORMANTS_COUNT; i++) {
        sk_formant_resonator_set(&fb->formants[i], F[v][i], B[v][i], G[v][i], fb->sample_rate);
    }
}

/* Continuous 2D Vowel Morphing:
 * X in [-1.0, 1.0]: Back (-1 = /u/, /o/) to Front (+1 = /i/, /e/)
 * Y in [-1.0, 1.0]: Close (-1 = /i/, /u/) to Open (+1 = /a/)
 */
static inline void sk_formant_bank_set_xy(sk_formant_bank_t *fb, float x, float y) {
    if (!fb) return;
    x = sk_clampf(x, -1.0f, 1.0f);
    y = sk_clampf(y, -1.0f, 1.0f);
    fb->current_x = x;
    fb->current_y = y;

    /* Normalize to [0, 1] */
    float nx = (x + 1.0f) * 0.5f;
    float ny = (y + 1.0f) * 0.5f;

    /* F1 mainly controlled by Openness (Y): 250 Hz (closed) to 750 Hz (open) */
    float f1 = 250.0f + 500.0f * ny;
    /* F2 mainly controlled by Frontness (X): 800 Hz (back) to 2300 Hz (front) */
    float f2 = 800.0f + 1500.0f * nx;
    /* F3 influenced by both: 2200 Hz to 3000 Hz */
    float f3 = 2200.0f + 800.0f * nx;
    float f4 = 3500.0f;
    float f5 = 4500.0f;

    sk_formant_resonator_set(&fb->formants[0], f1, 100.0f, 1.00f, fb->sample_rate);
    sk_formant_resonator_set(&fb->formants[1], f2, 110.0f, 0.70f, fb->sample_rate);
    sk_formant_resonator_set(&fb->formants[2], f3, 170.0f, 0.55f, fb->sample_rate);
    sk_formant_resonator_set(&fb->formants[3], f4, 250.0f, 0.35f, fb->sample_rate);
    sk_formant_resonator_set(&fb->formants[4], f5, 300.0f, 0.25f, fb->sample_rate);
}

/* Step formant bank: processes input through parallel resonators with alternating signs
 * (+F1 - F2 + F3 - F4 + F5) per Klatt/Holmes standard to eliminate destructive phase cancellation in inter-formant valleys */
static inline float sk_formant_bank_step(sk_formant_bank_t *fb, float in) {
    if (!fb) return in;
    float s1 = sk_formant_resonator_step(&fb->formants[0], in);
    float s2 = sk_formant_resonator_step(&fb->formants[1], in);
    float s3 = sk_formant_resonator_step(&fb->formants[2], in);
    float s4 = sk_formant_resonator_step(&fb->formants[3], in);
    float s5 = sk_formant_resonator_step(&fb->formants[4], in);
    return s1 - s2 + s3 - s4 + s5;
}

/* =========================================================================
 * 11. Phoneme DSL & Standalone Speech Synthesis Engine
 * ========================================================================= */

#define SK_PHONEME_MAX_TOKENS 512

typedef enum {
    SK_PHO_VOICED   = (1 << 0),
    SK_PHO_FRIC     = (1 << 1),
    SK_PHO_STOP     = (1 << 2),
    SK_PHO_NASAL    = (1 << 3),
    SK_PHO_ASP      = (1 << 4)
} sk_phoneme_flags_t;

typedef struct {
    char code[4];          /* ARPAbet code: "AA", "S", "K", "R", "EH", "D", etc. */
    uint16_t flags;
    float default_ms;      /* Default duration in milliseconds */
    float voice_gain;      /* Glottal pulse level (0.0 to 1.0) */
    float noise_gain;      /* Aspiration/frication noise level (0.0 to 1.0) */
    float noise_freq;      /* Frication filter center frequency in Hz */
    float noise_bw;        /* Frication filter bandwidth in Hz */
    float f1, f2, f3, f4, f5;  /* Formant target frequencies in Hz */
    float b1, b2, b3, b4, b5;  /* Formant bandwidths in Hz */
    float g1, g2, g3, g4, g5;  /* Formant relative gains */
} sk_phoneme_def_t;

/* Acoustic parameter frame (compiled from DSL token) */
typedef struct {
    float duration_ms;
    float pitch_hz;
    float pitch_end_hz;    /* Optional pitch glide target (0 or == pitch_hz for steady; != for inflection) */
    float voice_gain;
    float noise_gain;
    float noise_freq;
    float noise_bw;
    float vibrato_depth;   /* Vibrato modulation depth (e.g. 0.02 = 2%) */
    float vibrato_rate;    /* Vibrato speed in Hz (e.g. 5.5 Hz) */
    uint16_t flags;
    float f1, f2, f3, f4, f5;
    float b1, b2, b3, b4, b5;
    float g1, g2, g3, g4, g5;
} sk_phoneme_frame_t;

/* Static ARPAbet acoustic reference table */
static inline const sk_phoneme_def_t *sk_phoneme_lookup(const char *code) {
    static const sk_phoneme_def_t TABLE[] = {
        /* VOWELS (F1..F5, B1..B5, G1..G5) */
        { "AA", SK_PHO_VOICED, 140.0f, 1.0f, 0.0f, 0.0f, 0.0f, 730, 1090, 2440, 3500, 4500, 130, 100, 170, 250, 300, 1.0f, 0.70f, 0.55f, 0.38f, 0.28f },
        { "AE", SK_PHO_VOICED, 140.0f, 1.0f, 0.0f, 0.0f, 0.0f, 660, 1720, 2410, 3500, 4500, 100, 100, 200, 250, 300, 1.0f, 0.75f, 0.60f, 0.40f, 0.30f },
        { "AH", SK_PHO_VOICED, 120.0f, 1.0f, 0.0f, 0.0f, 0.0f, 640, 1190, 2390, 3500, 4500, 100, 100, 180, 250, 300, 1.0f, 0.70f, 0.55f, 0.38f, 0.28f },
        { "AO", SK_PHO_VOICED, 140.0f, 1.0f, 0.0f, 0.0f, 0.0f, 570,  840, 2410, 3500, 4500, 100,  90, 160, 250, 300, 1.0f, 0.65f, 0.45f, 0.30f, 0.22f },
        { "EH", SK_PHO_VOICED, 120.0f, 1.0f, 0.0f, 0.0f, 0.0f, 530, 1840, 2480, 3500, 4500, 100, 100, 150, 250, 300, 1.0f, 0.75f, 0.60f, 0.40f, 0.30f },
        { "ER", SK_PHO_VOICED, 150.0f, 1.0f, 0.0f, 0.0f, 0.0f, 490, 1350, 1690, 3500, 4500, 100, 100, 150, 250, 300, 1.0f, 0.70f, 0.65f, 0.38f, 0.28f },
        { "EY", SK_PHO_VOICED, 150.0f, 1.0f, 0.0f, 0.0f, 0.0f, 480, 2000, 2600, 3500, 4500,  90, 100, 160, 250, 300, 1.0f, 0.75f, 0.55f, 0.38f, 0.28f },
        { "IH", SK_PHO_VOICED, 110.0f, 1.0f, 0.0f, 0.0f, 0.0f, 390, 1990, 2550, 3500, 4500,  90, 100, 180, 250, 300, 1.0f, 0.70f, 0.55f, 0.38f, 0.28f },
        { "IY", SK_PHO_VOICED, 130.0f, 1.0f, 0.0f, 0.0f, 0.0f, 270, 2290, 3010, 3500, 4500,  60, 100, 200, 250, 300, 1.0f, 0.65f, 0.55f, 0.38f, 0.28f },
        { "OW", SK_PHO_VOICED, 150.0f, 1.0f, 0.0f, 0.0f, 0.0f, 500,  850, 2250, 3500, 4500,  80,  80, 100, 250, 300, 1.0f, 0.65f, 0.35f, 0.25f, 0.20f },
        { "UH", SK_PHO_VOICED, 110.0f, 1.0f, 0.0f, 0.0f, 0.0f, 440, 1020, 2240, 3500, 4500,  80,  80, 100, 250, 300, 1.0f, 0.65f, 0.35f, 0.25f, 0.20f },
        { "UW", SK_PHO_VOICED, 130.0f, 1.0f, 0.0f, 0.0f, 0.0f, 300,  870, 2240, 3500, 4500,  60,  80, 100, 250, 300, 1.0f, 0.55f, 0.30f, 0.25f, 0.20f },
        /* DIPHTHONGS */
        { "AY", SK_PHO_VOICED, 160.0f, 1.0f, 0.0f, 0.0f, 0.0f, 650, 1700, 2500, 3500, 4500, 100, 100, 160, 250, 300, 1.0f, 0.70f, 0.55f, 0.38f, 0.28f },
        { "AW", SK_PHO_VOICED, 160.0f, 1.0f, 0.0f, 0.0f, 0.0f, 680, 1150, 2400, 3500, 4500, 100, 100, 160, 250, 300, 1.0f, 0.65f, 0.45f, 0.35f, 0.25f },
        { "OY", SK_PHO_VOICED, 160.0f, 1.0f, 0.0f, 0.0f, 0.0f, 520, 1600, 2400, 3500, 4500,  90, 100, 160, 250, 300, 1.0f, 0.70f, 0.55f, 0.38f, 0.28f },

        /* FRICATIVES */
        { "S",  SK_PHO_FRIC,   80.0f, 0.0f, 0.35f, 6500, 2400, 300, 1500, 2500, 3500, 4500,  80, 100, 150, 250, 300, 0.1f, 0.10f, 0.10f, 0.05f, 0.05f },
        { "SH", SK_PHO_FRIC,   90.0f, 0.0f, 0.32f, 3600, 1800, 300, 1800, 2800, 3500, 4500,  80, 100, 150, 250, 300, 0.1f, 0.10f, 0.10f, 0.05f, 0.05f },
        { "Z",  SK_PHO_VOICED|SK_PHO_FRIC, 80.0f, 0.6f, 0.25f, 6500, 2400, 300, 1500, 2500, 3500, 4500, 80, 100, 150, 250, 300, 0.6f, 0.10f, 0.10f, 0.05f, 0.05f },
        { "ZH", SK_PHO_VOICED|SK_PHO_FRIC, 90.0f, 0.6f, 0.25f, 3600, 1800, 300, 1800, 2800, 3500, 4500, 80, 100, 150, 250, 300, 0.6f, 0.10f, 0.10f, 0.05f, 0.05f },
        { "F",  SK_PHO_FRIC,   70.0f, 0.0f, 0.22f, 4500, 3000, 300, 1200, 2400, 3500, 4500,  80, 100, 150, 250, 300, 0.1f, 0.10f, 0.10f, 0.05f, 0.05f },
        { "V",  SK_PHO_VOICED|SK_PHO_FRIC, 70.0f, 0.7f, 0.18f, 4500, 3000, 300, 1200, 2400, 3500, 4500, 80, 100, 150, 250, 300, 0.7f, 0.10f, 0.10f, 0.05f, 0.05f },
        { "TH", SK_PHO_FRIC,   70.0f, 0.0f, 0.18f, 5000, 2800, 300, 1400, 2400, 3500, 4500,  80, 100, 150, 250, 300, 0.1f, 0.10f, 0.10f, 0.05f, 0.05f },
        { "DH", SK_PHO_VOICED|SK_PHO_FRIC, 60.0f, 0.65f, 0.18f, 4000, 2500, 300, 1400, 2400, 3500, 4500, 80, 100, 150, 250, 300, 0.65f, 0.10f, 0.10f, 0.05f, 0.05f },
        { "HH", SK_PHO_ASP,    60.0f, 0.0f, 0.25f, 2200, 2000, 500, 1500, 2500, 3500, 4500, 100, 100, 150, 250, 300, 0.2f, 0.20f, 0.10f, 0.05f, 0.05f },

        /* AFFRICATES */
        { "CH", SK_PHO_STOP|SK_PHO_FRIC, 80.0f, 0.0f, 0.35f, 3800, 1800, 300, 1800, 2800, 3500, 4500, 80, 100, 150, 250, 300, 0.1f, 0.10f, 0.10f, 0.05f, 0.05f },
        { "JH", SK_PHO_VOICED|SK_PHO_STOP|SK_PHO_FRIC, 80.0f, 0.6f, 0.25f, 3800, 1800, 300, 1800, 2800, 3500, 4500, 80, 100, 150, 250, 300, 0.6f, 0.10f, 0.10f, 0.05f, 0.05f },

        /* STOPS / PLOSIVES (with closure & crisp transient release burst) */
        { "P",  SK_PHO_STOP,   60.0f, 0.0f, 0.30f, 1500,  800, 300,  800, 2200, 3500, 4500,  80, 100, 150, 250, 300, 0.1f, 0.10f, 0.05f, 0.02f, 0.02f },
        { "B",  SK_PHO_VOICED|SK_PHO_STOP, 60.0f, 0.5f, 0.25f, 1500, 800, 250,  800, 2200, 3500, 4500,  80, 100, 150, 250, 300, 0.5f, 0.10f, 0.05f, 0.02f, 0.02f },
        { "T",  SK_PHO_STOP,   60.0f, 0.0f, 0.38f, 5200, 1800, 300, 1800, 2600, 3500, 4500,  80, 100, 150, 250, 300, 0.1f, 0.10f, 0.05f, 0.02f, 0.02f },
        { "D",  SK_PHO_VOICED|SK_PHO_STOP, 60.0f, 0.6f, 0.28f, 4500, 1800, 250, 1800, 2600, 3500, 4500,  80, 100, 150, 250, 300, 0.6f, 0.10f, 0.05f, 0.02f, 0.02f },
        { "K",  SK_PHO_STOP,   70.0f, 0.0f, 0.34f, 2800, 1200, 300, 2400, 2700, 3500, 4500,  80, 100, 150, 250, 300, 0.1f, 0.10f, 0.05f, 0.02f, 0.02f },
        { "G",  SK_PHO_VOICED|SK_PHO_STOP, 70.0f, 0.6f, 0.26f, 2500, 1200, 250, 2400, 2700, 3500, 4500,  80, 100, 150, 250, 300, 0.6f, 0.10f, 0.05f, 0.02f, 0.02f },

        /* NASALS */
        { "M",  SK_PHO_VOICED|SK_PHO_NASAL, 90.0f, 0.85f, 0.0f, 0.0f, 0.0f, 250, 1100, 2200, 3500, 4500, 50, 100, 150, 250, 300, 1.0f, 0.25f, 0.12f, 0.05f, 0.02f },
        { "N",  SK_PHO_VOICED|SK_PHO_NASAL, 90.0f, 0.85f, 0.0f, 0.0f, 0.0f, 250, 1500, 2200, 3500, 4500, 50, 100, 150, 250, 300, 1.0f, 0.25f, 0.12f, 0.05f, 0.02f },
        { "NG", SK_PHO_VOICED|SK_PHO_NASAL, 90.0f, 0.85f, 0.0f, 0.0f, 0.0f, 250, 1800, 2200, 3500, 4500, 50, 100, 150, 250, 300, 1.0f, 0.25f, 0.12f, 0.05f, 0.02f },

        /* GLIDES & LIQUIDS */
        { "L",  SK_PHO_VOICED, 80.0f, 0.90f, 0.0f, 0.0f, 0.0f, 380, 1200, 2700, 3500, 4500, 60, 100, 150, 250, 300, 0.9f, 0.50f, 0.35f, 0.15f, 0.10f },
        { "R",  SK_PHO_VOICED, 80.0f, 0.90f, 0.0f, 0.0f, 0.0f, 420, 1300, 1600, 3500, 4500, 60, 100, 120, 250, 300, 0.9f, 0.55f, 0.45f, 0.20f, 0.10f },
        { "W",  SK_PHO_VOICED, 80.0f, 0.90f, 0.0f, 0.0f, 0.0f, 300,  800, 2200, 3500, 4500, 60,  80, 100, 250, 300, 0.9f, 0.40f, 0.25f, 0.15f, 0.10f },
        { "Y",  SK_PHO_VOICED, 80.0f, 0.90f, 0.0f, 0.0f, 0.0f, 280, 2200, 3000, 3500, 4500, 60,  90, 150, 250, 300, 0.9f, 0.45f, 0.35f, 0.15f, 0.10f },

        /* PAUSE / SILENCE */
        { "_",  0,             80.0f, 0.0f, 0.0f, 0.0f, 0.0f, 300, 1200, 2400, 3500, 4500, 100, 100, 150, 250, 300, 0.0f, 0.0f,  0.0f,  0.0f,  0.0f }
    };
    static const int COUNT = sizeof(TABLE) / sizeof(TABLE[0]);

    if (!code || !code[0]) return NULL;

    /* Clean code: strip any trailing stress digit ('0', '1', '2') */
    char clean[8];
    int len = 0;
    while (code[len] && len < 7) {
        clean[len] = code[len];
        len++;
    }
    clean[len] = '\0';
    if (len > 1 && (clean[len - 1] >= '0' && clean[len - 1] <= '2')) {
        clean[len - 1] = '\0';
    }

    for (int i = 0; i < COUNT; i++) {
        if (strcasecmp(TABLE[i].code, clean) == 0) {
            return &TABLE[i];
        }
    }
    return NULL;
}

/* Compile a phonetic DSL string (e.g. "[|hello| HH:50 AH:60 |world| W:70 ER:90]") into flat frame array.
   Optional err_token captures the first unrecognized phoneme token for diagnostics.
   Optional out_cues captures word/phrase markers demarcated with |label|. */
static inline int sk_phoneme_compile_dsl_markers(const char *dsl, sk_phoneme_frame_t *out_frames, int max_frames,
                                                float default_pitch, char *err_token, size_t err_token_sz,
                                                sk_cue_t *out_cues, int max_cues, int *out_num_cues) {
    if (!dsl || !out_frames || max_frames <= 0) return 0;
    if (default_pitch < 40.0f) default_pitch = 120.0f;
    if (err_token && err_token_sz > 0) err_token[0] = '\0';
    if (out_num_cues) *out_num_cues = 0;

    int frame_count = 0;
    const char *p = dsl;

    while (*p && frame_count < max_frames) {
        /* Skip brackets, spaces, commas */
        while (*p && (*p == '[' || *p == ']' || *p == ' ' || *p == '\t' || *p == '\n' || *p == '\r' || *p == ',')) {
            p++;
        }
        if (!*p) break;

        /* Marker tokens: |word| or |phrase| */
        if (*p == '|') {
            p++;
            const char *m_start = p;
            while (*p && *p != '|' && *p != ']' && *p != '\n' && *p != '\r') p++;
            int m_len = (int)(p - m_start);
            if (*p == '|') p++; /* skip closing '|' */
            if (m_len > 0 && out_cues && out_num_cues && *out_num_cues < max_cues) {
                sk_cue_t *c = &out_cues[*out_num_cues];
                memset(c, 0, sizeof(*c));
                c->type = SK_CUE_WORD;
                int clen = m_len < (int)sizeof(c->label) - 1 ? m_len : (int)sizeof(c->label) - 1;
                memcpy(c->label, m_start, clen);
                c->label[clen] = '\0';
                c->start = (uint32_t)frame_count; /* temporary frame index */
                (*out_num_cues)++;
            }
            continue;
        }

        /* Read phoneme code */
        char code[8];
        int c_idx = 0;
        int stress = -1; /* -1 = none, 0 = unstressed, 1 = primary, 2 = secondary */
        while (*p && *p != ':' && *p != '@' && *p != '~' && *p != '*' && *p != ' ' && *p != '\t' && *p != ',' && *p != ']' && *p != '|' && c_idx < 7) {
            code[c_idx++] = *p++;
        }
        code[c_idx] = '\0';
        if (c_idx == 0) break;

        /* Detect ARPAbet numeric stress suffix (e.g. "EH1", "AA0", "UW2") */
        if (c_idx > 1 && (code[c_idx - 1] >= '0' && code[c_idx - 1] <= '2')) {
            stress = code[c_idx - 1] - '0';
        }

        const sk_phoneme_def_t *def = sk_phoneme_lookup(code);
        if (!def) {
            /* Record unknown token for caller diagnostic */
            if (err_token && err_token[0] == '\0' && err_token_sz > 0) {
                snprintf(err_token, err_token_sz, "%s", code);
            }
            /* Fallback to pause if unknown */
            def = sk_phoneme_lookup("_");
        }

        float dur = def ? def->default_ms : 80.0f;
        float pitch = default_pitch;
        float pitch_end = 0.0f;
        float vib_depth = 0.0f;
        float vib_rate = 5.5f;
        float amp_scale = 1.0f;

        /* Linguistic stress factors (applied to both default and explicit durations/pitches) */
        float stress_dur_mult = 1.0f;
        float stress_pitch_mult = 1.0f;
        if (stress == 1) {
            stress_dur_mult = 1.25f;       /* Primary stress: +25% duration */
            stress_pitch_mult = 1.15f;     /* +15% pitch accent */
            amp_scale *= 1.20f;            /* +20% voice intensity */
        } else if (stress == 0) {
            stress_dur_mult = 0.75f;       /* Unstressed: -25% duration */
            stress_pitch_mult = 0.95f;
            amp_scale *= 0.80f;            /* -20% voice intensity */
        } else if (stress == 2) {
            stress_dur_mult = 1.10f;       /* Secondary stress: +10% duration */
            stress_pitch_mult = 1.05f;
            amp_scale *= 1.05f;
        }

        /* Parse optional modifiers in any order (:dur, @pitch, @start>end, ~rate, *amp) */
        while (*p && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r' && *p != ',' && *p != ']' && *p != '|') {
            if (*p == ':') {
                p++;
                char *end;
                float parsed_dur = strtof(p, &end);
                if (end > p && parsed_dur > 0.0f) {
                    dur = parsed_dur;
                    p = end;
                }
            } else if (*p == '@') {
                p++;
                char *end;
                float parsed_pitch = strtof(p, &end);
                if (end > p && parsed_pitch > 20.0f) {
                    pitch = parsed_pitch;
                    p = end;
                    if (*p == '>' || *p == '<') {
                        p++;
                        float parsed_end = strtof(p, &end);
                        if (end > p && parsed_end > 20.0f) {
                            pitch_end = parsed_end;
                            p = end;
                        }
                    }
                }
            } else if (*p == '~') {
                p++;
                vib_depth = 0.035f; /* 3.5% clear audible vocal vibrato wobble */
                vib_rate = 5.5f;
                char *end;
                float parsed_rate = strtof(p, &end);
                if (end > p && parsed_rate > 0.5f) {
                    vib_rate = parsed_rate;
                    p = end;
                }
            } else if (*p == '*') {
                p++;
                char *end;
                float parsed_amp = strtof(p, &end);
                if (end > p && parsed_amp >= 0.0f) {
                    amp_scale *= parsed_amp;
                    p = end;
                }
            } else {
                p++;
            }
        }

        dur *= stress_dur_mult;
        if (pitch == default_pitch) {
            pitch *= stress_pitch_mult;
        }

        /* Fill frame */
        sk_phoneme_frame_t *f = &out_frames[frame_count++];
        memset(f, 0, sizeof(*f));
        f->duration_ms = dur;
        f->pitch_hz = pitch;
        f->pitch_end_hz = pitch_end > 20.0f ? pitch_end : pitch;
        f->vibrato_depth = vib_depth;
        f->vibrato_rate = vib_rate;

        if (def) {
            f->flags = def->flags;
            f->voice_gain = def->voice_gain * amp_scale;
            f->noise_gain = def->noise_gain * amp_scale;
            f->noise_freq = def->noise_freq;
            f->noise_bw = def->noise_bw;
            f->f1 = def->f1; f->f2 = def->f2; f->f3 = def->f3; f->f4 = def->f4; f->f5 = def->f5;
            f->b1 = def->b1; f->b2 = def->b2; f->b3 = def->b3; f->b4 = def->b4; f->b5 = def->b5;
            f->g1 = def->g1; f->g2 = def->g2; f->g3 = def->g3; f->g4 = def->g4; f->g5 = def->g5;
        }
    }

    return frame_count;
}

/* Backward-compatible wrapper */
static inline int sk_phoneme_compile_dsl_ex(const char *dsl, sk_phoneme_frame_t *out_frames, int max_frames,
                                            float default_pitch, char *err_token, size_t err_token_sz) {
    return sk_phoneme_compile_dsl_markers(dsl, out_frames, max_frames, default_pitch, err_token, err_token_sz, NULL, 0, NULL);
}

/* Convert frame-relative cues to sample offsets and slice ranges */
static inline void sk_phoneme_cues_to_samples(sk_cue_t *cues, int num_cues,
                                              const sk_phoneme_frame_t *frames, int num_frames,
                                              float sample_rate, uint32_t total_samples) {
    if (!cues || num_cues <= 0 || !frames || num_frames <= 0 || sample_rate <= 0.0f) return;
    for (int i = 0; i < num_cues; i++) {
        int f_idx = (int)cues[i].start;
        if (f_idx > num_frames) f_idx = num_frames;
        double ms = 0.0;
        for (int f = 0; f < f_idx; f++) {
            ms += frames[f].duration_ms;
        }
        uint32_t start_samp = (uint32_t)(ms * 0.001 * sample_rate);
        if (start_samp > total_samples) start_samp = total_samples;
        cues[i].start = start_samp;
    }
    for (int i = 0; i < num_cues; i++) {
        if (i + 1 < num_cues) {
            cues[i].end = cues[i + 1].start > cues[i].start ? cues[i + 1].start - 1 : cues[i].start;
        } else {
            cues[i].end = total_samples > 0 ? total_samples - 1 : 0;
        }
    }
}

static inline int sk_phoneme_compile_dsl(const char *dsl, sk_phoneme_frame_t *out_frames, int max_frames, float default_pitch) {
    return sk_phoneme_compile_dsl_ex(dsl, out_frames, max_frames, default_pitch, NULL, 0);
}

/* Voice configuration parameters (inspired by DECtalk, SAM, & Kraftwerk) */
typedef struct {
    float pitch_scale;        /* Fundamental frequency multiplier (1.0 = normal, 1.6 = female, 0.75 = deep) */
    float formant_scale;      /* Vocal tract length / throat scale (1.0 = normal, 1.25 = child/elf, 0.88 = giant) */
    float speed_scale;        /* Tempo / cadence multiplier (1.0 = normal, 1.2 = fast, 0.8 = slow) */
    float breathiness;        /* Glottal aspiration noise mixed with voiced sounds (0.0 = clean, 0.08 = breathy) */
    float pitch_declination;  /* Sentence pitch downdrift in Hz over phrase (e.g. 10.0 Hz) */
    float vowel_level;        /* Vowel voiced resonance gain knob (default 1.0) */
    float consonant_level;    /* Frication / noise consonant gain knob (default 1.0) */
    float robot_buzz;         /* 0.0 = natural human glottal pulse, 1.0 = Kraftwerk / Speak & Spell buzz */
} sk_speech_voice_t;

static inline sk_speech_voice_t sk_speech_voice_default(void) {
    sk_speech_voice_t v = { 1.0f, 1.0f, 1.0f, 0.0f, 6.0f, 1.0f, 1.0f, 0.0f };
    return v;
}

static inline sk_speech_voice_t sk_speech_voice_paul(void) {
    /* DECtalk 'Perfect Paul' standard adult male */
    sk_speech_voice_t v = { 1.0f, 1.0f, 1.0f, 0.0f, 8.0f, 1.05f, 0.70f, 0.0f };
    return v;
}

static inline sk_speech_voice_t sk_speech_voice_harry(void) {
    /* DECtalk 'Huge Harry' deep resonant male */
    sk_speech_voice_t v = { 0.72f, 0.88f, 0.95f, 0.0f, 6.0f, 1.20f, 0.70f, 0.0f };
    return v;
}

static inline sk_speech_voice_t sk_speech_voice_betty(void) {
    /* DECtalk 'Beautiful Betty' female voice */
    sk_speech_voice_t v = { 1.60f, 1.15f, 1.05f, 0.0f, 10.0f, 1.0f, 0.70f, 0.0f };
    return v;
}

static inline sk_speech_voice_t sk_speech_voice_sam(void) {
    /* Retro 1982 SAM (Software Automatic Mouth) / C64 voice */
    sk_speech_voice_t v = { 1.12f, 1.05f, 1.15f, 0.0f, 0.0f, 1.10f, 0.80f, 0.35f };
    return v;
}

static inline sk_speech_voice_t sk_speech_voice_elf(void) {
    /* High-pitched child / elf / 'Kit the Kid' */
    sk_speech_voice_t v = { 1.85f, 1.30f, 1.15f, 0.0f, 12.0f, 0.95f, 0.70f, 0.0f };
    return v;
}

static inline sk_speech_voice_t sk_speech_voice_robot(void) {
    /* Pure robotic monotone (Kraftwerk - The Robots / Computer World) */
    sk_speech_voice_t v = { 0.92f, 1.0f, 1.0f, 0.0f, 0.0f, 1.15f, 0.95f, 0.85f };
    return v;
}

/* Standalone renderer: renders compiled phoneme frames into PCM float audio buffer with voice persona */
static inline int sk_phoneme_render_frames_voice(const sk_phoneme_frame_t *frames, int num_frames,
                                                float *out_audio, int max_samples, float sample_rate,
                                                const sk_speech_voice_t *voice, sk_rng_t *rng) {
    if (!frames || num_frames <= 0 || !out_audio || max_samples <= 0) return 0;
    if (sample_rate < 1000.0f) sample_rate = 48000.0f;

    sk_speech_voice_t v = voice ? *voice : sk_speech_voice_default();
    if (v.pitch_scale <= 0.0f) v.pitch_scale = 1.0f;
    if (v.formant_scale <= 0.0f) v.formant_scale = 1.0f;
    if (v.speed_scale <= 0.0f) v.speed_scale = 1.0f;
    if (v.vowel_level <= 0.0f) v.vowel_level = 1.0f;
    if (v.consonant_level <= 0.0f) v.consonant_level = 1.0f;

    sk_formant_bank_t fb;
    sk_formant_bank_init(&fb, sample_rate);

    sk_biquad_t noise_filter;
    sk_biquad_init(&noise_filter, SK_BIQUAD_BANDPASS, 4000.0f, 1.5f, sample_rate);

    float current_f1 = frames[0].f1 * v.formant_scale;
    float current_f2 = frames[0].f2 * v.formant_scale;
    float current_f3 = frames[0].f3 * v.formant_scale;
    float current_f4 = frames[0].f4 * v.formant_scale;
    float current_f5 = frames[0].f5 * v.formant_scale;
    float current_b1 = frames[0].b1;
    float current_b2 = frames[0].b2;
    float current_b3 = frames[0].b3;
    float current_b4 = frames[0].b4;
    float current_b5 = frames[0].b5;
    float current_g1 = frames[0].g1;
    float current_g2 = frames[0].g2;
    float current_g3 = frames[0].g3;
    float current_g4 = frames[0].g4;
    float current_g5 = frames[0].g5;
    float current_vg = 0.0f;
    float current_ng = 0.0f;
    float current_pitch = frames[0].pitch_hz * v.pitch_scale;

    float phase = 0.0f;
    float prev_glottal = 0.0f;
    float prev_voiced = 0.0f;
    float prev_noise = 0.0f;
    int out_idx = 0;

    for (int fi = 0; fi < num_frames && out_idx < max_samples; fi++) {
        const sk_phoneme_frame_t *fr = &frames[fi];
        int frame_samples = (int)(fr->duration_ms * 0.001f * sample_rate / v.speed_scale);
        if (frame_samples < 1) frame_samples = 1;

        int is_stop = (fr->flags & SK_PHO_STOP) != 0;
        int closure_samples = is_stop ? (int)(frame_samples * 0.70f) : 0;
        int burst_samples = frame_samples - closure_samples;

        /* Sentence declination: natural gentle pitch drop over phrase */
        float sentence_declination = v.pitch_declination * (1.0f - (float)fi / (float)num_frames);

        /* Update noise filter center frequency smoothly without zeroing delay registers */
        if (fr->noise_freq > 200.0f) {
            float n_freq = fr->noise_freq * v.formant_scale;
            if (n_freq > sample_rate * 0.45f) n_freq = sample_rate * 0.45f;
            float q = n_freq / (fr->noise_bw > 50.0f ? fr->noise_bw : 50.0f);
            if (q < 0.5f) q = 0.5f;
            if (q > 8.0f) q = 8.0f;
            sk_biquad_set(&noise_filter, SK_BIQUAD_BANDPASS, n_freq, q, sample_rate);
        }

        /* Coarticulation slew coefficient: ~8ms fast natural transition time */
        float slew = 1.0f - expf(-1.0f / (0.008f * sample_rate));

        /* Target formants scaled by vocal tract length */
        float target_f1 = fr->f1 * v.formant_scale;
        float target_f2 = fr->f2 * v.formant_scale;
        float target_f3 = fr->f3 * v.formant_scale;
        float target_f4 = fr->f4 * v.formant_scale;
        float target_f5 = (fr->f5 > 1000.0f ? fr->f5 : 4500.0f) * v.formant_scale;

        for (int i = 0; i < frame_samples && out_idx < max_samples; i++) {
            float progress = (float)i / (float)frame_samples;

            /* Compute pitch target with optional inflection glide and declination */
            float target_pitch = fr->pitch_hz;
            if (fr->pitch_end_hz > 20.0f && fr->pitch_end_hz != fr->pitch_hz) {
                target_pitch = sk_lerp(fr->pitch_hz, fr->pitch_end_hz, progress);
            }
            target_pitch = (target_pitch * v.pitch_scale) + sentence_declination;

            /* Apply vibrato if enabled */
            if (fr->vibrato_depth > 0.0f) {
                float t = (float)out_idx / sample_rate;
                float vib = sinf(2.0f * (float)M_PI * fr->vibrato_rate * t) * fr->vibrato_depth;
                target_pitch *= (1.0f + vib);
            }

            /* Slew formant frequencies, bandwidths, gains, and pitch */
            current_f1 += slew * (target_f1 - current_f1);
            current_f2 += slew * (target_f2 - current_f2);
            current_f3 += slew * (target_f3 - current_f3);
            current_f4 += slew * (target_f4 - current_f4);
            current_f5 += slew * (target_f5 - current_f5);

            current_b1 += slew * (fr->b1 - current_b1);
            current_b2 += slew * (fr->b2 - current_b2);
            current_b3 += slew * (fr->b3 - current_b3);
            current_b4 += slew * (fr->b4 - current_b4);
            current_b5 += slew * ((fr->b5 > 50.0f ? fr->b5 : 300.0f) - current_b5);

            current_g1 += slew * (fr->g1 - current_g1);
            current_g2 += slew * (fr->g2 - current_g2);
            current_g3 += slew * (fr->g3 - current_g3);
            current_g4 += slew * (fr->g4 - current_g4);
            current_g5 += slew * ((fr->g5 > 0.01f ? fr->g5 : 0.25f) - current_g5);

            current_pitch += slew * (target_pitch - current_pitch);

            float target_vg = fr->voice_gain;
            float target_ng = fr->noise_gain;

            /* Stop consonant handling: silence during closure, snappy exponential attack on burst release */
            if (is_stop) {
                if (i < closure_samples) {
                    target_ng = 0.0f;
                    if (!(fr->flags & SK_PHO_VOICED)) target_vg = 0.0f;
                    current_ng = 0.0f;
                } else {
                    float burst_frac = burst_samples > 0 ? (float)(i - closure_samples) / (float)burst_samples : 1.0f;
                    float burst_env = expf(-burst_frac * 6.0f); /* Fast exponential transient decay */
                    target_ng = fr->noise_gain * 1.6f * burst_env;
                    current_ng = target_ng; /* Instantaneous attack pop */
                }
            } else {
                current_ng += slew * (target_ng - current_ng);
            }

            current_vg += slew * (target_vg - current_vg);

            /* Update formant resonators with continuously slewed parameters */
            sk_formant_resonator_set(&fb.formants[0], current_f1, current_b1, current_g1, sample_rate);
            sk_formant_resonator_set(&fb.formants[1], current_f2, current_b2, current_g2, sample_rate);
            sk_formant_resonator_set(&fb.formants[2], current_f3, current_b3, current_g3, sample_rate);
            sk_formant_resonator_set(&fb.formants[3], current_f4, current_b4, current_g4, sample_rate);
            sk_formant_resonator_set(&fb.formants[4], current_f5, current_b5, current_g5, sample_rate);

            /* Glottal / carrier excitation */
            float phase_inc = current_pitch / sample_rate;
            phase += phase_inc;
            if (phase >= 1.0f) phase -= 1.0f;

            float glottal = sk_glottal_pulse(phase, 0.65f);

            /* Kraftwerk / Speak & Spell robotic impulse buzz */
            if (v.robot_buzz > 0.0f) {
                float buzz = 0.0f;
                if (phase < 0.08f) {
                    buzz = 1.0f - (phase / 0.08f);
                } else if (phase < 0.14f) {
                    buzz = -0.4f * (1.0f - (phase - 0.08f) / 0.06f);
                }
                glottal = sk_lerp(glottal, buzz, v.robot_buzz);
            }
            glottal *= current_vg;

            /* Random noise generator */
            float raw_noise = rng ? sk_rng_float(rng) : (((float)rand() / (float)RAND_MAX) * 2.0f - 1.0f);

            /* Add glottal breathiness if voice has aspiration */
            if (v.breathiness > 0.0f && current_vg > 0.0f) {
                glottal += raw_noise * v.breathiness * current_vg;
            }

            /* Differentiate glottal volume velocity: U'(t) physically excites acoustic resonances with ZERO DC */
            float glottal_diff = (glottal - prev_glottal);
            prev_glottal = glottal;

            /* Direct aspiration coupling for "HH" into formant bank */
            float formant_in = glottal_diff * 26.0f;
            if (fr->flags & SK_PHO_ASP) {
                formant_in += raw_noise * current_ng * 0.35f;
            }

            /* Resonate glottal flow derivative through 5-pole DC-rejecting formant bank */
            float voiced_raw = sk_formant_bank_step(&fb, formant_in);

            /* Acoustic lip radiation pre-emphasis filter (+6 dB/octave presence shelf) */
            float lip_rad = (voiced_raw - prev_voiced);
            prev_voiced = voiced_raw;
            float voiced = (voiced_raw * 0.70f + lip_rad * 3.5f) * v.vowel_level;

            /* Shaped noise for consonants: tuned bandpass + high-pass air shelf for crisp, natural sibilance without harsh hiss */
            float consonant_noise = 0.0f;
            if (fr->flags & (SK_PHO_FRIC | SK_PHO_STOP)) {
                float bp_noise = sk_biquad_step(&noise_filter, raw_noise);
                float hp_noise = (raw_noise - prev_noise) * 0.5f;
                consonant_noise = (bp_noise * 0.88f + hp_noise * 0.12f) * current_ng * 0.16f * v.consonant_level;
            }
            prev_noise = raw_noise;

            /* Mix articulate resonant vowels + lip presence + crisp consonants */
            float sample = voiced + consonant_noise;

            /* Soft-clip to prevent clipping */
            out_audio[out_idx++] = sk_softclip_cubic(sample, 1.0f);
        }
    }

    return out_idx;
}

/* Standalone renderer: renders compiled phoneme frames into PCM float audio buffer with default voice */
static inline int sk_phoneme_render_frames(const sk_phoneme_frame_t *frames, int num_frames,
                                          float *out_audio, int max_samples, float sample_rate, sk_rng_t *rng) {
    return sk_phoneme_render_frames_voice(frames, num_frames, out_audio, max_samples, sample_rate, NULL, rng);
}


/* =========================================================================
 * 15. Acoustic-Phonetic Speech-to-Phoneme Analyzer (Pure C, Zero Dependencies)
 * =========================================================================
 *
 * Real-time / offline acoustic-phonetic analyzer that transcribes raw PCM
 * audio into ARPAbet phonetic DSL tokens without machine learning or Python.
 *
 * Architecture:
 * 1. Pre-emphasis & decimation: Input audio is decimated 3:1 to ~16 kHz
 *    to place the formant frequencies F1..F3 into optimal LPC pole range.
 * 2. 25ms Hamming-windowed frames with 10ms hop.
 * 3. Feature Extraction:
 *    - Short-time RMS energy (detects silence / pause).
 *    - Zero-Crossing Rate (ZCR) (discriminates voiced vowels from unvoiced fricatives).
 *    - Normalized autocorrelation peak in pitch range [70 Hz, 400 Hz] (F0 & periodicity).
 * 4. 10-Pole Linear Predictive Coding (Levinson-Durbin recursion):
 *    - Inverts the speech spectral envelope into all-pole vocal tract transfer function.
 *    - Peak-picking extracts formant frequencies F1, F2, F3.
 * 5. Nearest-Codebook Classifier:
 *    - Voiced frames: computes weighted Euclidean distance to all ARPAbet vowels in TABLE:
 *      d = 2.0*(F1 - target_F1)^2 + 1.2*(F2 - target_F2)^2 + 0.3*(F3 - target_F3)^2
 *    - Unvoiced frames: classifies high-frequency vs mid-frequency energy into S, SH, F, T.
 * 6. Temporal Run-Length Segmentation:
 *    - Merges consecutive identical frame classifications into timed DSL tokens:
 *      "[S:80 EH:140@125 D:60]".
 * ========================================================================= */

#define SK_LPC_ORDER 10
#define SK_ANALYSIS_SR 16000.0f

/* Solve 10th-order all-pole filter via Levinson-Durbin recursion */
static inline void sk_lpc_levinson(const float *r, int order, float *out_a) {
    if (!r || order <= 0 || !out_a) return;
    out_a[0] = 1.0f;
    for (int i = 1; i <= order; i++) out_a[i] = 0.0f;
    float e = r[0];
    if (e < 1e-12f) return;

    float a_prev[SK_LPC_ORDER + 1];
    for (int i = 1; i <= order; i++) {
        float s = 0.0f;
        for (int j = 1; j < i; j++) {
            s += out_a[j] * r[i - j];
        }
        float k = -(r[i] + s) / e;
        if (k > 0.999f) k = 0.999f;
        if (k < -0.999f) k = -0.999f;

        memcpy(a_prev, out_a, (order + 1) * sizeof(float));
        for (int j = 1; j < i; j++) {
            out_a[j] = a_prev[j] + k * a_prev[i - j];
        }
        out_a[i] = k;
        e *= (1.0f - k * k);
        if (e < 1e-12f) break;
    }
}

/* Extract F1, F2, F3 formant peaks from LPC polynomial coefficients at sample rate sr */
static inline int sk_lpc_extract_formants(const float *a, int order, float sr, float *f1, float *f2, float *f3) {
    if (!a || order < 2 || !f1 || !f2 || !f3) return 0;
    *f1 = 500.0f; *f2 = 1500.0f; *f3 = 2500.0f;

    /* Evaluate |A(e^jw)| at 128 discrete frequencies from 200 Hz to 3500 Hz */
    float spectrum[128];
    float freqs[128];
    int num_pts = 128;
    float f_min = 200.0f;
    float f_max = 3500.0f;
    float df = (f_max - f_min) / (float)(num_pts - 1);

    for (int i = 0; i < num_pts; i++) {
        float f = f_min + (float)i * df;
        freqs[i] = f;
        float omega = 2.0f * (float)M_PI * f / sr;
        float re = 1.0f;
        float im = 0.0f;
        for (int k = 1; k <= order; k++) {
            float phase = omega * (float)k;
            re += a[k] * cosf(phase);
            im -= a[k] * sinf(phase);
        }
        float mag_sq = re * re + im * im;
        spectrum[i] = (mag_sq > 1e-12f) ? (1.0f / sqrtf(mag_sq)) : 0.0f;
    }

    /* Peak picking */
    float peak_f[8];
    int num_peaks = 0;
    for (int i = 1; i < num_pts - 1 && num_peaks < 8; i++) {
        if (spectrum[i] > spectrum[i - 1] && spectrum[i] > spectrum[i + 1] && spectrum[i] > 1.2f) {
            peak_f[num_peaks] = freqs[i];
            num_peaks++;
        }
    }

    if (num_peaks >= 1) *f1 = peak_f[0];
    if (num_peaks >= 2) *f2 = peak_f[1];
    else *f2 = *f1 * 2.2f;
    if (num_peaks >= 3) *f3 = peak_f[2];
    else *f3 = *f2 * 1.5f;

    return num_peaks;
}

/* Transcribe raw PCM float audio into phoneme DSL string */
static inline int sk_speech_analyze_pcm(const float *pcm, int num_samples, float sample_rate,
                                       char *out_dsl, int max_dsl_len) {
    if (!pcm || num_samples <= 0 || !out_dsl || max_dsl_len <= 16) return 0;
    out_dsl[0] = '\0';

    /* Step 1: Pre-emphasis filter: y[n] = x[n] - 0.95*x[n-1] and decimation to ~16 kHz */
    int decimation = (int)(sample_rate / SK_ANALYSIS_SR);
    if (decimation < 1) decimation = 1;
    float analysis_sr = sample_rate / (float)decimation;

    int decimated_len = num_samples / decimation;
    if (decimated_len < 400) return 0; /* Too short to analyze */

    /* Local fixed buffers for framing */
    #define SK_WIN_LEN 400 /* 25 ms @ 16 kHz */
    #define SK_HOP_LEN 160 /* 10 ms @ 16 kHz */

    int num_frames = (decimated_len - SK_WIN_LEN) / SK_HOP_LEN;
    if (num_frames < 1) return 0;

    /* Classify frame by frame into compact token list */
    typedef struct {
        char code[4];
        float pitch;
        int is_voiced;
    } sk_frame_tag_t;

    int max_tags = num_frames < 2048 ? num_frames : 2048;
    sk_frame_tag_t *tags = (sk_frame_tag_t *)calloc(max_tags, sizeof(sk_frame_tag_t));
    if (!tags) return 0;

    float hamming[SK_WIN_LEN];
    for (int i = 0; i < SK_WIN_LEN; i++) {
        hamming[i] = 0.54f - 0.46f * cosf(2.0f * (float)M_PI * (float)i / (float)(SK_WIN_LEN - 1));
    }

    for (int fi = 0; fi < max_tags; fi++) {
        int start_idx = fi * SK_HOP_LEN * decimation;
        float frame[SK_WIN_LEN];
        float energy = 0.0f;
        int zcr_count = 0;
        float prev_sample = 0.0f;

        /* Decimate and pre-emphasize frame */
        for (int i = 0; i < SK_WIN_LEN; i++) {
            int src_idx = start_idx + i * decimation;
            float raw = (src_idx < num_samples) ? pcm[src_idx] : 0.0f;
            float filtered = raw - 0.95f * prev_sample;
            prev_sample = raw;

            float w_sample = filtered * hamming[i];
            frame[i] = w_sample;
            energy += w_sample * w_sample;
            if (i > 0 && ((frame[i] >= 0.0f && frame[i - 1] < 0.0f) || (frame[i] < 0.0f && frame[i - 1] >= 0.0f))) {
                zcr_count++;
            }
        }
        float rms = sqrtf(energy / (float)SK_WIN_LEN);
        float zcr = (float)zcr_count / (float)SK_WIN_LEN;

        /* Autocorrelation for pitch and LPC */
        float r[SK_LPC_ORDER + 1];
        for (int lag = 0; lag <= SK_LPC_ORDER; lag++) {
            float sum = 0.0f;
            for (int i = 0; i < SK_WIN_LEN - lag; i++) {
                sum += frame[i] * frame[i + lag];
            }
            r[lag] = sum;
        }

        /* Pitch search via autocorrelation in range [70 Hz, 350 Hz] */
        int min_lag = (int)(analysis_sr / 350.0f);
        int max_lag = (int)(analysis_sr / 70.0f);
        if (max_lag >= SK_WIN_LEN) max_lag = SK_WIN_LEN - 1;

        float best_r = 0.0f;
        int best_lag = 0;
        for (int lag = min_lag; lag <= max_lag; lag++) {
            float sum = 0.0f;
            for (int i = 0; i < SK_WIN_LEN - lag; i++) {
                sum += frame[i] * frame[i + lag];
            }
            if (sum > best_r) {
                best_r = sum;
                best_lag = lag;
            }
        }

        float norm_pitch_corr = (r[0] > 1e-8f) ? (best_r / r[0]) : 0.0f;
        float pitch_hz = (best_lag > 0) ? (analysis_sr / (float)best_lag) : 120.0f;
        int is_voiced = (norm_pitch_corr > 0.35f && zcr < 0.22f && rms > 0.008f);

        /* Decision logic */
        if (rms < 0.006f) {
            strcpy(tags[fi].code, "_");
            tags[fi].pitch = 0.0f;
            tags[fi].is_voiced = 0;
        } else if (is_voiced) {
            /* 10-th order LPC formant extraction */
            float lpc_a[SK_LPC_ORDER + 1];
            sk_lpc_levinson(r, SK_LPC_ORDER, lpc_a);

            float f1 = 500.0f, f2 = 1500.0f, f3 = 2500.0f;
            sk_lpc_extract_formants(lpc_a, SK_LPC_ORDER, analysis_sr, &f1, &f2, &f3);

            /* Match against vowel ARPAbet codebook */
            static const char *VOWELS[] = { "AA", "AE", "AH", "AO", "EH", "ER", "EY", "IH", "IY", "OW", "UH", "UW" };
            int num_vowels = sizeof(VOWELS) / sizeof(VOWELS[0]);
            float min_dist = 1e12f;
            const char *best_vowel = "AH";

            for (int v = 0; v < num_vowels; v++) {
                const sk_phoneme_def_t *d = sk_phoneme_lookup(VOWELS[v]);
                if (!d) continue;
                float df1 = (f1 - d->f1);
                float df2 = (f2 - d->f2);
                float df3 = (f3 - d->f3);
                float dist = 2.0f * (df1 * df1) + 1.2f * (df2 * df2) + 0.3f * (df3 * df3);
                if (dist < min_dist) {
                    min_dist = dist;
                    best_vowel = VOWELS[v];
                }
            }
            strcpy(tags[fi].code, best_vowel);
            tags[fi].pitch = pitch_hz;
            tags[fi].is_voiced = 1;
        } else {
            /* Unvoiced consonant */
            if (zcr > 0.32f) {
                strcpy(tags[fi].code, "S");
            } else if (zcr > 0.22f) {
                strcpy(tags[fi].code, "SH");
            } else if (rms > 0.04f) {
                strcpy(tags[fi].code, "T");
            } else {
                strcpy(tags[fi].code, "F");
            }
            tags[fi].pitch = 0.0f;
            tags[fi].is_voiced = 0;
        }
    }

    /* Step 2: Temporal Run-Length Grouping into DSL Syntax */
    int dsl_pos = 0;
    out_dsl[0] = '\0';

    int cur_start = 0;
    while (cur_start < max_tags && dsl_pos < max_dsl_len - 32) {
        int cur_end = cur_start + 1;
        float pitch_sum = tags[cur_start].pitch;
        int pitch_count = tags[cur_start].is_voiced ? 1 : 0;

        while (cur_end < max_tags && strcmp(tags[cur_end].code, tags[cur_start].code) == 0) {
            if (tags[cur_end].is_voiced) {
                pitch_sum += tags[cur_end].pitch;
                pitch_count++;
            }
            cur_end++;
        }

        int duration_ms = (cur_end - cur_start) * 10;
        float avg_pitch = (pitch_count > 0) ? (pitch_sum / (float)pitch_count) : 0.0f;

        char token[64];
        if (strcmp(tags[cur_start].code, "_") == 0) {
            snprintf(token, sizeof(token), "[_:%d] ", duration_ms);
        } else if (tags[cur_start].is_voiced && avg_pitch > 40.0f) {
            snprintf(token, sizeof(token), "[%s:%d@%d] ", tags[cur_start].code, duration_ms, (int)(avg_pitch + 0.5f));
        } else {
            snprintf(token, sizeof(token), "[%s:%d] ", tags[cur_start].code, duration_ms);
        }

        int tok_len = (int)strlen(token);
        if (dsl_pos + tok_len < max_dsl_len - 2) {
            strcpy(out_dsl + dsl_pos, token);
            dsl_pos += tok_len;
        }

        cur_start = cur_end;
    }

    free(tags);
    #undef SK_WIN_LEN
    #undef SK_HOP_LEN

    return dsl_pos;
}

#ifdef __cplusplus
}
#endif

#endif /* SK_SPEECH_H */
