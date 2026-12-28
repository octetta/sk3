/*
 * mkpipeline.c — Zero-dependency build-time render pipeline generator for SK3.
 *
 * Reads .def files from schema/pipeline, validates stage metadata and cycle-free @depends
 * DAG, topologically sorts stages within each phase, and emits
 * src/gen/synth_pipeline_gen.inc.
 *
 * Usage:
 *   ./tools/mkpipeline [pipeline_dir] [out_inc_path]
 *   ./tools/mkpipeline --mermaid [pipeline_dir]
 *   ./tools/mkpipeline --dot [pipeline_dir]
 *   ./tools/mkpipeline --pikchr [pipeline_dir]
 */

#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_STAGES 128
#define MAX_DEPS   16
#define MAX_NAME   64

typedef struct {
    char id[MAX_NAME];
    char title[128];
    char scope[32];
    char rate[32];
    char phase[32];
    char parent[MAX_NAME];
    char fn[MAX_NAME];
    char produces[256];
    char configures[128];
    char guard[128];
    char deps[MAX_DEPS][MAX_NAME];
    int  dep_count;
} stage_t;

static stage_t g_stages[MAX_STAGES];
static int     g_stage_count = 0;

static const char *PHASE_ORDER[] = {
    "prepass",
    "frame_setup",
    "voice_dsp",
    "mix_effects",
    "output_routing",
};
static const int PHASE_COUNT = 5;

static char *trim(char *s) {
    while (*s && isspace((unsigned char)*s)) s++;
    size_t len = strlen(s);
    while (len > 0 && isspace((unsigned char)s[len - 1])) s[--len] = '\0';
    return s;
}

static void copy_str(char *dst, size_t cap, const char *src) {
    if (!src) { dst[0] = '\0'; return; }
    snprintf(dst, cap, "%s", src);
}

static void parse_deps_list(stage_t *st, const char *raw) {
    char buf[512];
    copy_str(buf, sizeof(buf), raw);
    char *p = trim(buf);
    if (*p == '[') p++;
    size_t len = strlen(p);
    if (len > 0 && p[len - 1] == ']') p[len - 1] = '\0';

    char *tok = strtok(p, ",");
    while (tok) {
        char *t = trim(tok);
        if (*t && st->dep_count < MAX_DEPS) {
            copy_str(st->deps[st->dep_count++], MAX_NAME, t);
        }
        tok = strtok(NULL, ",");
    }
}

static int find_stage(const char *id) {
    for (int i = 0; i < g_stage_count; i++) {
        if (strcmp(g_stages[i].id, id) == 0) return i;
    }
    return -1;
}

static int parse_def_file(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) {
        fprintf(stderr, "mkpipeline: cannot open %s\n", path);
        return -1;
    }

    char line[1024];
    stage_t *cur = NULL;
    int lineno = 0;

    while (fgets(line, sizeof(line), f)) {
        lineno++;
        char *p = trim(line);
        if (*p == '\0' || *p == '#') continue;
        if (*p != '@') {
            fprintf(stderr, "mkpipeline: %s:%d: expected '@' directive\n", path, lineno);
            fclose(f);
            return -1;
        }
        p++;
        char *tag = p;
        while (*p && !isspace((unsigned char)*p)) p++;
        if (*p) *p++ = '\0';
        char *val = trim(p);

        if (strcmp(tag, "stage") == 0) {
            if (g_stage_count >= MAX_STAGES) {
                fprintf(stderr, "mkpipeline: too many stages (max %d)\n", MAX_STAGES);
                fclose(f);
                return -1;
            }
            cur = &g_stages[g_stage_count++];
            memset(cur, 0, sizeof(*cur));
            copy_str(cur->id, sizeof(cur->id), val);
        } else {
            if (!cur) {
                fprintf(stderr, "mkpipeline: %s:%d: @%s before @stage\n", path, lineno, tag);
                fclose(f);
                return -1;
            }
            if (strcmp(tag, "title") == 0) copy_str(cur->title, sizeof(cur->title), val);
            else if (strcmp(tag, "scope") == 0) copy_str(cur->scope, sizeof(cur->scope), val);
            else if (strcmp(tag, "rate") == 0) copy_str(cur->rate, sizeof(cur->rate), val);
            else if (strcmp(tag, "phase") == 0) copy_str(cur->phase, sizeof(cur->phase), val);
            else if (strcmp(tag, "parent") == 0) copy_str(cur->parent, sizeof(cur->parent), val);
            else if (strcmp(tag, "fn") == 0) copy_str(cur->fn, sizeof(cur->fn), val);
            else if (strcmp(tag, "produces") == 0) copy_str(cur->produces, sizeof(cur->produces), val);
            else if (strcmp(tag, "configures") == 0) copy_str(cur->configures, sizeof(cur->configures), val);
            else if (strcmp(tag, "guard") == 0 || strcmp(tag, "branch") == 0) copy_str(cur->guard, sizeof(cur->guard), val);
            else if (strcmp(tag, "depends") == 0) parse_deps_list(cur, val);
        }
    }

    fclose(f);
    return 0;
}

static int cmp_str(const void *a, const void *b) {
    const char *sa = *(const char *const *)a;
    const char *sb = *(const char *const *)b;
    return strcmp(sa, sb);
}

static int load_pipeline_dir(const char *dir_path) {
    DIR *d = opendir(dir_path);
    if (!d) {
        fprintf(stderr, "mkpipeline: cannot open directory %s\n", dir_path);
        return -1;
    }

    char *files[64];
    int nfiles = 0;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        size_t len = strlen(ent->d_name);
        if (len > 4 && strcmp(ent->d_name + len - 4, ".def") == 0 && nfiles < 64) {
            size_t full_len = strlen(dir_path) + 1 + len + 1;
            char *full = (char *)malloc(full_len);
            snprintf(full, full_len, "%s/%s", dir_path, ent->d_name);
            files[nfiles++] = full;
        }
    }
    closedir(d);

    qsort(files, (size_t)nfiles, sizeof(char *), cmp_str);
    int rc = 0;
    for (int i = 0; i < nfiles; i++) {
        if (rc == 0) rc = parse_def_file(files[i]);
        free(files[i]);
    }
    return rc;
}

static int topo_sort(int order_out[MAX_STAGES]) {
    int in_deg[MAX_STAGES] = {0};
    int adj[MAX_STAGES][MAX_STAGES];
    int adj_count[MAX_STAGES] = {0};
    int used[MAX_STAGES] = {0};

    for (int i = 0; i < g_stage_count; i++) {
        const stage_t *st = &g_stages[i];
        if (!st->id[0] || !st->title[0] || !st->scope[0] ||
            !st->rate[0] || !st->phase[0] || !st->fn[0]) {
            fprintf(stderr, "mkpipeline: stage '%s' missing required metadata\n", st->id);
            return -1;
        }
        for (int j = 0; j < i; j++) {
            if (strcmp(g_stages[j].id, st->id) == 0) {
                fprintf(stderr, "mkpipeline: duplicate stage '%s'\n", st->id);
                return -1;
            }
        }
        for (int d = 0; d < st->dep_count; d++) {
            int dep_idx = find_stage(st->deps[d]);
            if (dep_idx < 0) {
                fprintf(stderr, "mkpipeline: stage '%s' depends on unknown stage '%s'\n",
                        st->id, st->deps[d]);
                return -1;
            }
            adj[dep_idx][adj_count[dep_idx]++] = i;
            in_deg[i]++;
        }
    }

    int out_n = 0;
    while (out_n < g_stage_count) {
        int pick = -1;
        for (int i = 0; i < g_stage_count; i++) {
            if (!used[i] && in_deg[i] == 0) {
                pick = i;
                break;
            }
        }
        if (pick < 0) {
            fprintf(stderr, "mkpipeline: dependency cycle detected!\n");
            return -1;
        }
        used[pick] = 1;
        order_out[out_n++] = pick;
        for (int k = 0; k < adj_count[pick]; k++) {
            in_deg[adj[pick][k]]--;
        }
    }
    return 0;
}

static void upper_str(char *dst, size_t cap, const char *src) {
    size_t i = 0;
    for (; src[i] && i + 1 < cap; i++) {
        dst[i] = (char)toupper((unsigned char)src[i]);
    }
    dst[i] = '\0';
}

static int emit_header(const int order[MAX_STAGES], const char *out_path) {
    FILE *f = fopen(out_path, "w");
    if (!f) {
        fprintf(stderr, "mkpipeline: cannot write %s\n", out_path);
        return -1;
    }

    fprintf(f, "/* Auto-generated by tools/mkpipeline — DO NOT EDIT */\n");
    fprintf(f, "#ifndef SK3_SYNTH_PIPELINE_GEN_INC\n");
    fprintf(f, "#define SK3_SYNTH_PIPELINE_GEN_INC\n\n");
    fprintf(f, "#define SK3_PIPELINE_STAGE_COUNT %d\n\n", g_stage_count);

    for (int p = 0; p < PHASE_COUNT; p++) {
        const char *phase = PHASE_ORDER[p];
        char upper[64];
        upper_str(upper, sizeof(upper), phase);

        int count = 0;
        for (int i = 0; i < g_stage_count; i++) {
            if (strcmp(g_stages[order[i]].phase, phase) == 0) count++;
        }

        fprintf(f, "/* Phase: %s (%d stages) */\n", phase, count);
        fprintf(f, "#define SK3_PIPELINE_PHASE_%s(X) \\\n", upper);
        for (int i = 0; i < g_stage_count; i++) {
            const stage_t *st = &g_stages[order[i]];
            if (strcmp(st->phase, phase) != 0) continue;
            const char *parent = st->parent[0] ? st->parent : "none";
            fprintf(f, "    X(%s, %s, %s, %s, %s) \\\n",
                    st->id, st->fn, st->scope, st->rate, parent);
        }
        fprintf(f, "    /* end phase */\n\n");

        if (strcmp(phase, "voice_dsp") == 0) {
            fprintf(f, "/* Top-level voice_dsp stages (sub-stages dispatched by parent) */\n");
            fprintf(f, "#define SK3_PIPELINE_PHASE_VOICE_DSP_TOP(X) \\\n");
            for (int i = 0; i < g_stage_count; i++) {
                const stage_t *st = &g_stages[order[i]];
                if (strcmp(st->phase, phase) != 0 || st->parent[0] != '\0') continue;
                fprintf(f, "    X(%s, %s, %s, %s, none) \\\n",
                        st->id, st->fn, st->scope, st->rate);
            }
            fprintf(f, "    /* end phase */\n\n");
        }
    }

    fprintf(f, "#endif /* SK3_SYNTH_PIPELINE_GEN_INC */\n");
    fclose(f);
    return 0;
}

static void emit_mermaid(const int order[MAX_STAGES]) {
    printf("flowchart TD\n");
    for (int p = 0; p < PHASE_COUNT; p++) {
        const char *phase = PHASE_ORDER[p];
        printf("    subgraph %s[\"%s\"]\n", phase, phase);
        for (int i = 0; i < g_stage_count; i++) {
            const stage_t *st = &g_stages[order[i]];
            if (strcmp(st->phase, phase) != 0) continue;
            if (st->configures[0] && strcmp(st->configures, "[]") != 0) {
                printf("        %s[\"%s<br/>opcodes: %s\"]\n", st->id, st->id, st->configures);
            } else {
                printf("        %s[\"%s\"]\n", st->id, st->id);
            }
        }
        printf("    end\n");
    }
    for (int i = 0; i < g_stage_count; i++) {
        const stage_t *st = &g_stages[order[i]];
        if (st->parent[0]) {
            printf("    %s --> %s\n", st->parent, st->id);
        }
        for (int d = 0; d < st->dep_count; d++) {
            const stage_t *src = &g_stages[find_stage(st->deps[d])];
            if (src->produces[0] && strcmp(src->produces, "[]") != 0) {
                printf("    %s -->|\"%s\"| %s\n", st->deps[d], src->produces, st->id);
            } else {
                printf("    %s --> %s\n", st->deps[d], st->id);
            }
        }
    }
}

static void emit_dot(const int order[MAX_STAGES]) {
    printf("digraph sk3_pipeline {\n");
    printf("    rankdir=TB;\n    node [shape=box, fontname=\"monospace\"];\n");
    for (int p = 0; p < PHASE_COUNT; p++) {
        const char *phase = PHASE_ORDER[p];
        printf("    subgraph cluster_%s {\n        label=\"%s\";\n", phase, phase);
        for (int i = 0; i < g_stage_count; i++) {
            const stage_t *st = &g_stages[order[i]];
            if (strcmp(st->phase, phase) != 0) continue;
            printf("        %s [label=\"%s\\n(%s/%s)\"];\n", st->id, st->id, st->scope, st->rate);
        }
        printf("    }\n");
    }
    for (int i = 0; i < g_stage_count; i++) {
        const stage_t *st = &g_stages[order[i]];
        if (st->parent[0]) printf("    %s -> %s [style=dashed];\n", st->parent, st->id);
        for (int d = 0; d < st->dep_count; d++) {
            printf("    %s -> %s;\n", st->deps[d], st->id);
        }
    }
    printf("}\n");
}

static void emit_pikchr_ident(const char *s) {
    for (const char *p = s; *p; p++) {
        putchar(isalnum((unsigned char)*p) ? *p : '_');
    }
}

static void emit_pikchr(const int order[MAX_STAGES]) {
    printf("scale = 0.85\n");
    printf("boxht = 0.34; boxwid = 2.15\n");
    printf("down\n");
    int prev_phase_id = -1;
    for (int p = 0; p < PHASE_COUNT; p++) {
        const char *phase = PHASE_ORDER[p];
        int count = 0;
        for (int i = 0; i < g_stage_count; i++) {
            if (strcmp(g_stages[order[i]].phase, phase) == 0) count++;
        }
        if (count == 0) continue;

        int cols = (count > 8) ? 2 : 1;
        int rows = (count + cols - 1) / cols;
        double phase_wid = (cols == 2) ? 6.6 : 4.6;
        double phase_ht  = 0.42 + rows * 0.40;

        if (prev_phase_id >= 0) {
            printf("P_%s: box wid %.2f ht %.2f fill 0xf8fafc rad 0.08 with .n at P_%s.s + (0, -0.35)\n",
                   phase, phase_wid, phase_ht, PHASE_ORDER[prev_phase_id]);
            printf("arrow from P_%s.s to P_%s.n\n", PHASE_ORDER[prev_phase_id], phase);
        } else {
            printf("P_%s: box wid %.2f ht %.2f fill 0xf8fafc rad 0.08\n",
                   phase, phase_wid, phase_ht);
        }
        printf("text \"%s (%d)\" bold small at P_%s.n + (0, -0.18)\n",
               phase, count, phase);

        int idx = 0;
        for (int i = 0; i < g_stage_count; i++) {
            const stage_t *st = &g_stages[order[i]];
            if (strcmp(st->phase, phase) != 0) continue;
            int col = (cols == 2) ? (idx / rows) : 0;
            int row = (cols == 2) ? (idx % rows) : idx;
            double xoff = (cols == 2) ? ((col == 0) ? -1.58 : 1.58) : 0.0;
            double box_w = (cols == 2) ? 2.95 : 4.10;
            printf("S_");
            emit_pikchr_ident(st->id);
            printf(": box \"%s\" mono small wid %.2f ht 0.30 fill 0xffffff at P_%s.n + (%.2f, %.2f)\n",
                   st->id, box_w, phase, xoff, -0.48 - row * 0.40);
            idx++;
        }
        prev_phase_id = p;
    }
}

int main(int argc, char **argv) {
    int mode = 0; /* 0: gen inc, 1: mermaid, 2: dot, 3: pikchr */
    int argi = 1;
    if (argc > 1 && strcmp(argv[1], "--mermaid") == 0) {
        mode = 1; argi = 2;
    } else if (argc > 1 && strcmp(argv[1], "--dot") == 0) {
        mode = 2; argi = 2;
    } else if (argc > 1 && strcmp(argv[1], "--pikchr") == 0) {
        mode = 3; argi = 2;
    }

    const char *pipeline_dir = (argc > argi) ? argv[argi] : "schema/pipeline";
    const char *out_path = (argc > argi + 1) ? argv[argi + 1] : "src/gen/synth_pipeline_gen.inc";

    if (load_pipeline_dir(pipeline_dir) != 0) return 1;
    int order[MAX_STAGES];
    if (topo_sort(order) != 0) return 1;

    if (mode == 1) {
        emit_mermaid(order);
        return 0;
    }
    if (mode == 2) {
        emit_dot(order);
        return 0;
    }
    if (mode == 3) {
        emit_pikchr(order);
        return 0;
    }

    if (emit_header(order, out_path) != 0) return 1;

    printf("mkpipeline: validated %d stages -> %s\n", g_stage_count, out_path);
    return 0;
}
