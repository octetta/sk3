#ifndef SKRED_SYNTH_OPS_H
#define SKRED_SYNTH_OPS_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Stable Synthesizer Operation / Destination Identifiers
 * Shared across the Automation Runtime and BOP.
 */
typedef enum {
    SYNTH_OP_PITCH          = 0,  /* Frequency in Hz (scalar >= 0.0) */
    SYNTH_OP_AMP            = 1,  /* Amplitude in decibels (-90.0 dB .. +24.0 dB) */
    SYNTH_OP_FILTER_FREQ    = 2,  /* Filter cutoff in Hz (10.0 .. 22050.0) */
    SYNTH_OP_FILTER_RES     = 3,  /* Filter resonance (0.0 .. 0.999) */
    SYNTH_OP_PAN            = 4,  /* Bipolar pan (-1.0 left .. +1.0 right) */
    SYNTH_OP_PWM            = 5,  /* Pulse width duty cycle (0.01 .. 0.99) */
    SYNTH_OP_CZ_DISTORTION  = 6,  /* Casio CZ phase distortion (-1.0 .. +1.0) */
    SYNTH_OP_TRIGGER        = 7,  /* Trigger envelope (velocity 0.0 .. 1.0) */
    SYNTH_OP_RELEASE        = 8,  /* Release envelope */
    SYNTH_OP_PITCH_BEND     = 9,  /* Relative frequency bend normalized (-1.0 .. +1.0) */
    SYNTH_OP_AMP_BEND       = 10, /* Relative amplitude bend normalized (-1.0 .. +1.0) */
    SYNTH_OP_DELAY_SEND     = 11, /* Per-voice send to delay bus (0.0 .. 1.0) */
    SYNTH_OP_NOISE_MIX      = 12, /* Intra-voice noise mix (0.0 .. 1.0) */
    SYNTH_OP_AMP_ENV        = 13, /* Normalized amp envelope output (0.0 .. 1.0) */
    SYNTH_OP_FILTER_ENV     = 14, /* Normalized filter envelope output (0.0 .. 1.0) */
    SYNTH_OP_FREQ_ENV       = 15, /* Normalized pitch envelope output (0.0 .. 1.0) */
    SYNTH_OP_CZ_ENV         = 16, /* Normalized CZ phase envelope output (0.0 .. 1.0) */
    SYNTH_OP_PWM_ENV        = 17, /* Normalized PWM envelope output (0.0 .. 1.0) */
    SYNTH_OP_AMP_LFO        = 18, /* Bipolar amplitude LFO offset (-1.0 .. +1.0) */
    SYNTH_OP_FILTER_LFO     = 19, /* Bipolar filter cutoff LFO offset (Hz) */
    SYNTH_OP_FREQ_LFO       = 20, /* Bipolar pitch LFO offset (semitones) */
    SYNTH_OP_CZ_LFO         = 21, /* Bipolar CZ distortion LFO offset */
    SYNTH_OP_PWM_LFO        = 22, /* Bipolar PWM LFO offset */
    SYNTH_OP_GRAIN_SIZE     = 23, /* Granular window size in ms (1.0 .. 500.0) */
    SYNTH_OP_GRAIN_PITCH    = 24, /* Granular pitch ratio (-8.0 .. 8.0) */
    SYNTH_OP_GRAIN_TEMPO    = 25, /* Granular scan tempo ratio (-4.0 .. 4.0) */
    SYNTH_OP_GRAIN_JITTER   = 26, /* Granular latch jitter in ms (0.0 .. 500.0) */
    SYNTH_OP_COUNT          = 27
} synth_op_id_t;

/* Destination bitmasks for lane exclusivity validation */
#define SYNTH_DEST_MASK_PITCH         (1U << SYNTH_OP_PITCH)
#define SYNTH_DEST_MASK_AMP           (1U << SYNTH_OP_AMP)
#define SYNTH_DEST_MASK_FILTER_FREQ   (1U << SYNTH_OP_FILTER_FREQ)
#define SYNTH_DEST_MASK_FILTER_RES    (1U << SYNTH_OP_FILTER_RES)
#define SYNTH_DEST_MASK_PAN           (1U << SYNTH_OP_PAN)
#define SYNTH_DEST_MASK_PWM           (1U << SYNTH_OP_PWM)
#define SYNTH_DEST_MASK_CZ_DISTORTION (1U << SYNTH_OP_CZ_DISTORTION)
#define SYNTH_DEST_MASK_TRIGGER       (1U << SYNTH_OP_TRIGGER)
#define SYNTH_DEST_MASK_RELEASE       (1U << SYNTH_OP_RELEASE)
#define SYNTH_DEST_MASK_PITCH_BEND    (1U << SYNTH_OP_PITCH_BEND)
#define SYNTH_DEST_MASK_AMP_BEND      (1U << SYNTH_OP_AMP_BEND)
#define SYNTH_DEST_MASK_DELAY_SEND    (1U << SYNTH_OP_DELAY_SEND)
#define SYNTH_DEST_MASK_NOISE_MIX     (1U << SYNTH_OP_NOISE_MIX)
#define SYNTH_DEST_MASK_AMP_ENV       (1U << SYNTH_OP_AMP_ENV)
#define SYNTH_DEST_MASK_FILTER_ENV    (1U << SYNTH_OP_FILTER_ENV)
#define SYNTH_DEST_MASK_FREQ_ENV      (1U << SYNTH_OP_FREQ_ENV)
#define SYNTH_DEST_MASK_CZ_ENV        (1U << SYNTH_OP_CZ_ENV)
#define SYNTH_DEST_MASK_PWM_ENV       (1U << SYNTH_OP_PWM_ENV)
#define SYNTH_DEST_MASK_AMP_LFO       (1U << SYNTH_OP_AMP_LFO)
#define SYNTH_DEST_MASK_FILTER_LFO    (1U << SYNTH_OP_FILTER_LFO)
#define SYNTH_DEST_MASK_FREQ_LFO      (1U << SYNTH_OP_FREQ_LFO)
#define SYNTH_DEST_MASK_CZ_LFO        (1U << SYNTH_OP_CZ_LFO)
#define SYNTH_DEST_MASK_PWM_LFO       (1U << SYNTH_OP_PWM_LFO)
#define SYNTH_DEST_MASK_GRAIN_SIZE    (1U << SYNTH_OP_GRAIN_SIZE)
#define SYNTH_DEST_MASK_GRAIN_PITCH   (1U << SYNTH_OP_GRAIN_PITCH)
#define SYNTH_DEST_MASK_GRAIN_TEMPO   (1U << SYNTH_OP_GRAIN_TEMPO)
#define SYNTH_DEST_MASK_GRAIN_JITTER  (1U << SYNTH_OP_GRAIN_JITTER)

/* Information descriptor for an operation */
typedef struct {
    uint8_t     op_id;
    const char *name;
    const char *unit;
    float       min_val;
    float       max_val;
    float       default_val;
    uint32_t    dest_mask;
} synth_op_desc_t;

const synth_op_desc_t *synth_op_descriptor(synth_op_id_t op_id);
bool synth_op_id_valid(uint8_t op_id);

/* Core real-time safe dispatchers */
struct skred_engine_s;
int synth_op_execute_ctx(struct skred_engine_s *eng, int voice, synth_op_id_t op_id, float val);
int synth_op_execute(int voice, synth_op_id_t op_id, float val);

int synth_op_pitch(int voice, float freq_hz);
int synth_op_amp(int voice, float amp);
int synth_op_filter_freq(int voice, float freq_hz);
int synth_op_filter_res(int voice, float res);
int synth_op_pan(int voice, float pan);
int synth_op_pwm(int voice, float duty);
int synth_op_cz_distortion(int voice, float dist);
int synth_op_trigger(int voice, float velocity);
int synth_op_release(int voice);
int synth_op_pitch_bend(int voice, float val);
int synth_op_amp_bend(int voice, float val);
int synth_op_delay_send(int voice, float amount);
int synth_op_noise_mix(int voice, float amount);

#ifdef __cplusplus
}
#endif

#endif /* SKRED_SYNTH_OPS_H */
