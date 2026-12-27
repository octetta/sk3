#define ANDS_IMPLEMENTATION
#include "ands.h"
#include "skode-dict.h"
#include "skode_dict_gen.h"
#include <ctype.h>

typedef struct {
    const char *name;
    double value;
} sk3_named_const_t;

static const sk3_named_const_t s_sk3_consts[] = {
    /* Modulation targets (env, lfo, menv) */
    { "AMP",    0.0 },
    { "FILT",   1.0 },
    { "PITCH",  2.0 },
    { "CZ",     3.0 },
    { "PWM",    4.0 },
    { "PAN",    5.0 },
    { "RES",    6.0 },
    { "NMIX",   7.0 },
    { "DELAY",  8.0 },
    /* Waveforms & LFO shapes (aligned 0..4 with WAVE_TABLE_*) */
    { "SIN",    0.0 },
    { "SINE",   0.0 },
    { "SQR",    1.0 },
    { "PULSE",  1.0 },
    { "SAW",    2.0 },
    { "SAW_UP", 3.0 },
    { "TRI",    4.0 },
    { "NOISE",  5.0 },
    /* Filter modes & character (j / filt) */
    { "LP",     1.0 },
    { "HP",     2.0 },
    { "BP",     3.0 },
    { "NOTCH",  4.0 },
    { "ALLPASS",5.0 },
    { "LPBP",   6.0 },
    { "CLEAN",  0.0 },
    { "DRIVEN", 1.0 },
    { "SCREAMER",2.0 },
    /* Control event types (event/on, event/off, event/ext) */
    { "EVT_TRIG",       1.0 },
    { "EVT_REL",        2.0 },
    { "EVT_END",        3.0 },
    { "EVT_USER",       4.0 },
    { "EVT_PAT_START",  5.0 },
    { "EVT_PAT_END",    6.0 },
    { "EVT_MIDI",       7.0 },
    { "EVT_PAT_STEP",   9.0 },
    { "EVT_TEMPO",     11.0 },
    { "EVT_MUTE",      13.0 },
    { "EVT_CUE",       16.0 },
    { "EVT_SCENE",     17.0 },
    { "EVT_SCENE_CUE", 18.0 },
    { "EVT_RACK",      19.0 },
    { "EVT_RACK_SCENE",20.0 },
    { "EVT_RACK_CUE",  21.0 },
    { "EVT_SONG",      22.0 },
    { "EVT_SONG_CUE",  23.0 },
    /* Polyphony pool modes, steal policies, priorities, articulation */
    { "POLY",           0.0 },
    { "MONO",           1.0 },
    { "STEAL_REL",      0.0 },
    { "STEAL_OLD",      1.0 },
    { "STEAL_RR",       2.0 },
    { "STEAL_QUIET",    3.0 },
    { "STEAL_NONE",     4.0 },
    { "PRIO_LAST",      0.0 },
    { "PRIO_HIGH",      1.0 },
    { "PRIO_LOW",       2.0 },
    { "PRIO_FIRST",     3.0 },
    { "RETRIG",         0.0 },
    { "LEGATO",         1.0 },
    /* Boolean / toggle & wildcard constants */
    { "ON",             1.0 },
    { "OFF",            0.0 },
    { "TRUE",           1.0 },
    { "FALSE",          0.0 },
    { "ALL",           -1.0 },
    /* Stereo pan positions */
    { "LEFT",          -1.0 },
    { "CENTER",         0.0 },
    { "RIGHT",          1.0 },
    /* Math constants */
    { "PI",             3.14159265358979323846 },
    { "TAU",            6.28318530717958647692 },
    { NULL,     0.0 }
};

#define SK3_USER_CONST_MAX 128

typedef struct {
    int in_use;
    int scope; /* -1 = global, 0..15 = rack/container */
    char name[32];
    double value;
} sk3_user_const_t;

static sk3_user_const_t s_user_consts[SK3_USER_CONST_MAX];
static int s_user_const_count = 0;

int skode_const_set(int scope, const char *name, double value) {
    if (!name || !name[0]) return -1;
    size_t len = strlen(name);
    if (len >= sizeof(s_user_consts[0].name)) return -1;
    /* Must start with a letter and contain no digits/whitespace/separators
       (digits terminate atoms in ANDS so compact forms like v0/n60 work). */
    if (!isalpha((unsigned char)name[0])) return -1;
    for (size_t i = 0; i < len; i++) {
        unsigned char ch = (unsigned char)name[i];
        if (isdigit(ch)) return -4;
        if (isspace(ch) || ch == ',' || ch == ';' || ch == '[' || ch == ']' ||
            ch == '(' || ch == ')' || ch == '#' || ch == '$' || ch == '&') {
            return -1;
        }
    }
    /* Do not allow shadowing built-in Skode commands */
    if (skode_dict_find(name) != NULL) return -2;

    int free_idx = -1;
    for (int i = 0; i < SK3_USER_CONST_MAX; i++) {
        if (s_user_consts[i].in_use) {
            if (s_user_consts[i].scope == scope &&
                strcmp(s_user_consts[i].name, name) == 0) {
                s_user_consts[i].value = value;
                return 0;
            }
        } else if (free_idx < 0) {
            free_idx = i;
        }
    }
    if (free_idx < 0) return -3;
    s_user_consts[free_idx].in_use = 1;
    s_user_consts[free_idx].scope = scope;
    memcpy(s_user_consts[free_idx].name, name, len + 1);
    s_user_consts[free_idx].value = value;
    s_user_const_count++;
    return 0;
}

void skode_const_clear_scope(int scope) {
    for (int i = 0; i < SK3_USER_CONST_MAX; i++) {
        if (s_user_consts[i].in_use && s_user_consts[i].scope == scope) {
            s_user_consts[i].in_use = 0;
            if (s_user_const_count > 0) s_user_const_count--;
        }
    }
}

void skode_const_list(skode_t *ctx, int scope) {
    if (!ctx) return;
    ctx->puts(ctx, "# built-in constants:");
    ctx->puts(ctx, "#   targets: AMP=0 FILT=1 PITCH=2 CZ=3 PWM=4 PAN=5 RES=6 NMIX=7 DELAY=8");
    ctx->puts(ctx, "#   waves/lfo: SIN/SINE=0 SQR/PULSE=1 SAW=2 SAW_UP=3 TRI=4 NOISE=5");
    ctx->puts(ctx, "#   filter: LP=1 HP=2 BP=3 NOTCH=4");
    ctx->puts(ctx, "#   events: EVT_TRIG=1 EVT_REL=2 EVT_END=3 EVT_USER=4 EVT_PAT_START=5 EVT_PAT_END=6");
    ctx->puts(ctx, "#           EVT_MIDI=7 EVT_PAT_STEP=9 EVT_TEMPO=11 EVT_MUTE=13 EVT_CUE=16");
    ctx->puts(ctx, "#           EVT_SCENE=17 EVT_SCENE_CUE=18 EVT_RACK=19 EVT_RACK_SCENE=20 EVT_RACK_CUE=21");
    ctx->puts(ctx, "#           EVT_SONG=22 EVT_SONG_CUE=23");
    ctx->puts(ctx, "#   poly:   POLY=0 MONO=1 | STEAL_REL=0 STEAL_OLD=1 STEAL_RR=2 STEAL_QUIET=3 STEAL_NONE=4");
    ctx->puts(ctx, "#           PRIO_LAST=0 PRIO_HIGH=1 PRIO_LOW=2 PRIO_FIRST=3 | RETRIG=0 LEGATO=1");
    int printed = 0;
    for (int i = 0; i < SK3_USER_CONST_MAX; i++) {
        if (!s_user_consts[i].in_use) continue;
        if (s_user_consts[i].scope == scope || s_user_consts[i].scope == -1) {
            if (!printed) {
                ctx->puts(ctx, "# user constants:");
                printed = 1;
            }
            if (s_user_consts[i].scope >= 0) {
                ctx->printf(ctx, "#   %s = %g (rack %d)\n",
                            s_user_consts[i].name, s_user_consts[i].value,
                            s_user_consts[i].scope);
            } else {
                ctx->printf(ctx, "#   %s = %g (global)\n",
                            s_user_consts[i].name, s_user_consts[i].value);
            }
        }
    }
}

static int sk3_ands_const_resolve(int scope, const char *atom, double *out_val) {
    if (!atom || !atom[0]) return 0;
    if (s_user_const_count > 0) {
        if (scope >= 0) {
            for (int i = 0; i < SK3_USER_CONST_MAX; i++) {
                if (s_user_consts[i].in_use && s_user_consts[i].scope == scope &&
                    strcmp(s_user_consts[i].name, atom) == 0) {
                    if (out_val) *out_val = s_user_consts[i].value;
                    return 1;
                }
            }
        }
        for (int i = 0; i < SK3_USER_CONST_MAX; i++) {
            if (s_user_consts[i].in_use && s_user_consts[i].scope == -1 &&
                strcmp(s_user_consts[i].name, atom) == 0) {
                if (out_val) *out_val = s_user_consts[i].value;
                return 1;
            }
        }
    }
    if (atom[0] < 'A' || atom[0] > 'Z') return 0;
    for (int i = 0; s_sk3_consts[i].name != NULL; i++) {
        if (strcmp(atom, s_sk3_consts[i].name) == 0) {
            if (out_val) *out_val = s_sk3_consts[i].value;
            return 1;
        }
    }
    return 0;
}

int skode_const_enumerate(int scope,
                          int (*cb)(const char *name, double value, void *user),
                          void *user) {
    if (!cb) return 0;
    int n = 0;
    for (int i = 0; s_sk3_consts[i].name != NULL; i++) {
        n++;
        if (cb(s_sk3_consts[i].name, s_sk3_consts[i].value, user) != 0) return n;
    }
    if (s_user_const_count > 0) {
        for (int i = 0; i < SK3_USER_CONST_MAX; i++) {
            if (!s_user_consts[i].in_use) continue;
            if (s_user_consts[i].scope == scope || s_user_consts[i].scope == -1) {
                n++;
                if (cb(s_user_consts[i].name, s_user_consts[i].value, user) != 0) return n;
            }
        }
    }
    return n;
}

static int sk3_ands_builtin_lookup(const char *atom) {
    const skode_word_t *w = skode_dict_find_by_name(skode_dict_global_vocab(), atom);
    return (w && strcmp(w->name, atom) == 0);
}

#if defined(__GNUC__) || defined(__clang__)
__attribute__((constructor))
#endif
static void sk3_ands_init_builtins(void) {
    ands_set_builtin_lookup(sk3_ands_builtin_lookup);
    ands_set_const_resolver(sk3_ands_const_resolve);
}
