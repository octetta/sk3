#ifndef SKRED_AUTOMATION_RUNTIME_H
#define SKRED_AUTOMATION_RUNTIME_H

#include "automation-def.h"

int sk3_env_adsr_set(int voice, int lane_idx, uint8_t dest,
                     float a, float d, float s, float r, int one_shot);
int sk3_env_multistage_set(int voice, int lane_idx, uint8_t dest,
                           const double *args, int count);
int sk3_env_copy_lane(int dst_voice, int src_voice, int lane_idx);

#endif /* SKRED_AUTOMATION_RUNTIME_H */
