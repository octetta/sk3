#include "synth.h"
#include "synth-internal.h"
#include "util.h"
#include "sk_dsp.h"
#include <math.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include "control-events.h"

// Process a single sample through the TPT State-Variable Filter.
// Unconditionally stable under fast cutoff/resonance modulation.
float mmf_process(skred_engine_t *engine, int n, float input) {
    mmf_t *flt = &SK_ENG_SV(&skred_global_engine).filter[n];
    float v3 = input - flt->ic2eq;
    float v1 = flt->a1 * flt->ic1eq + flt->a2 * v3;
    float v2 = flt->ic2eq + flt->a2 * flt->ic1eq + flt->a3 * v3;
    flt->ic1eq = 2.0f * v1 - flt->ic1eq;
    flt->ic2eq = 2.0f * v2 - flt->ic2eq;

    float output;
    switch (flt->mode) {
        default:
        case FILTER_LOWPASS:
            output = v2;
            break;
        case FILTER_BANDPASS:
            output = flt->k * v1;
            break;
        case FILTER_HIGHPASS:
            output = input - flt->k * v1 - v2;
            break;
        case FILTER_NOTCH:
            output = input - flt->k * v1;
            break;
        case FILTER_ALL_PASS:
            output = input - 2.0f * flt->k * v1;
            break;
        case FILTER_LP_BP:
            output = v2 + flt->k * v1;
            break;
    }

    if (flt->drive > 0.0f) {
        output = sk_softclip_cubic(output, flt->drive);
    }

    return output;
}
