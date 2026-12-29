#ifndef SKRED_AUTOMATION_RUNTIME_H
#define SKRED_AUTOMATION_RUNTIME_H

#include "automation-def.h"

/* Unified modulation target IDs for env, menv, and lfo */
enum {
    SK3_MOD_TARGET_AMP        = 0,
    SK3_MOD_TARGET_FILTER     = 1,
    SK3_MOD_TARGET_PITCH      = 2,
    SK3_MOD_TARGET_CZ         = 3,
    SK3_MOD_TARGET_PWM        = 4,
    SK3_MOD_TARGET_PAN        = 5,
    SK3_MOD_TARGET_RES        = 6,
    SK3_MOD_TARGET_NOISE      = 7,
    SK3_MOD_TARGET_DELAY_SEND = 8,
    SK3_MOD_TARGET_COUNT      = 9
};

int sk3_env_adsr_set(int voice, int lane_idx, uint8_t dest,
                     float a, float d, float s, float r, int one_shot);
int sk3_env_adsr_get(int voice, int lane_idx,
                     float *a, float *d, float *s, float *r);
int sk3_env_multistage_set(int voice, int lane_idx, uint8_t dest,
                           const double *args, int count);
int sk3_env_target_set(int voice, int target,
                       float a, float d, float s, float r, int one_shot);
int sk3_menv_target_set(int voice, int target, const double *args, int count);
int sk3_lfo_target_set(int voice, int target,
                       float rate_hz, float depth, int shape, float delay_sec);
int sk3_env_copy_lane(int dst_voice, int src_voice, int lane_idx);
int sk3_env_copy_lane_ctx(struct skred_engine_s *eng, int dst_voice, int src_voice, int lane_idx);
void sk3_env_reset_voice(int voice);
void sk3_env_reset_voice_ctx(struct skred_engine_s *eng, int voice);
void sk3_auto_env_init_ctx(struct skred_engine_s *eng);
void sk3_auto_env_free_ctx(struct skred_engine_s *eng);

#endif /* SKRED_AUTOMATION_RUNTIME_H */
