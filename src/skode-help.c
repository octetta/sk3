#include "skode.h"
#include "skode-internal.h"
#include "skode-dict.h"
#include "skode_dict_gen.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const skode_doc_entry_t skode_doc_entries[] = {
#if defined(__has_include)
#if __has_include("skode-doc.inc")
#include "skode-doc.inc"
#endif
#endif
  { NULL, NULL, 0, NULL }
};

#define SKODE_HELP_FIELD_MAX 96
#define SKODE_HELP_CATEGORY_MAX 64

static const char *skode_help_ltrim(const char *s) {
  while (s && *s && isspace((unsigned char)*s)) s++;
  return s ? s : "";
}

static void skode_help_copy_trimmed(char *dst, size_t dst_size,
                                    const char *src, size_t len) {
  size_t start = 0;
  if (!dst || dst_size == 0) return;
  if (!src) {
    dst[0] = '\0';
    return;
  }
  while (start < len && isspace((unsigned char)src[start])) start++;
  while (len > start && isspace((unsigned char)src[len - 1])) len--;
  len -= start;
  if (len >= dst_size) len = dst_size - 1;
  memcpy(dst, src + start, len);
  dst[len] = '\0';
}

static int skode_help_field(const skode_doc_entry_t *doc, const char *field,
                            char *out, size_t out_size) {
  const char *p;
  size_t field_len;
  if (!doc || !doc->text || !field || !out || out_size == 0) return 0;
  out[0] = '\0';
  field_len = strlen(field);
  for (p = doc->text; *p;) {
    const char *line = skode_help_ltrim(p);
    const char *end = strchr(line, '\n');
    size_t len = end ? (size_t)(end - line) : strlen(line);
    if (len > field_len && strncmp(line, field, field_len) == 0 &&
        line[field_len] == ':') {
      skode_help_copy_trimmed(out, out_size, line + field_len + 1,
                              len - field_len - 1);
      return out[0] != '\0';
    }
    p = end ? end + 1 : line + len;
  }
  return 0;
}

static int skode_help_is_command_doc(const skode_doc_entry_t *doc) {
  return doc && doc->key && strncmp(doc->key, "command.", 8) == 0;
}

static int skode_help_category_index(char categories[][SKODE_HELP_FIELD_MAX],
                                     int count, const char *category) {
  for (int i = 0; i < count; i++) {
    if (strcmp(categories[i], category) == 0) return i;
  }
  return -1;
}

int skode_help_categories(char categories[][96],
                                 int max_categories) {
  int count = 0;
  for (int i = 0; skode_doc_entries[i].key; i++) {
    char category[SKODE_HELP_FIELD_MAX];
    if (!skode_help_is_command_doc(&skode_doc_entries[i])) continue;
    if (!skode_help_field(&skode_doc_entries[i], "category", category,
                          sizeof(category))) continue;
    if (skode_help_category_index(categories, count, category) >= 0) continue;
    if (count >= max_categories) break;
    snprintf(categories[count], SKODE_HELP_FIELD_MAX, "%s", category);
    count++;
  }
  return count;
}

static int skode_ascii_strncasecmp(const char *a, const char *b, size_t n) {
  for (size_t i = 0; i < n; i++) {
    unsigned char ca = (unsigned char)a[i];
    unsigned char cb = (unsigned char)b[i];
    int da = tolower(ca);
    int db = tolower(cb);
    if (da != db || ca == '\0') return da - db;
  }
  return 0;
}

int skode_command_summary(const char *name, char *summary_out, size_t summary_cap) {
  if (!name || !name[0] || !summary_out || summary_cap == 0) return 0;
  summary_out[0] = '\0';
  for (int i = 0; skode_doc_entries[i].key; i++) {
    const skode_doc_entry_t *doc = &skode_doc_entries[i];
    if (!skode_help_is_command_doc(doc)) continue;
    const char *doc_name = doc->key + 8;
    if (strcmp(doc_name, name) == 0) {
      if (skode_help_field(doc, "summary", summary_out, summary_cap)) return 1;
      return 0;
    }
  }
  return 0;
}

typedef struct {
  const skode_doc_entry_t *doc;
  const char *name;
  int score;
} skode_enum_cand_t;

static int skode_ends_with(const char *s, const char *suffix) {
  size_t sl = strlen(s);
  size_t fl = strlen(suffix);
  return sl >= fl && strcmp(s + sl - fl, suffix) == 0;
}

static int skode_enum_rank(const char *name, const char *prefix) {
  int score = 0;
  if (prefix && prefix[0] && strcmp(name, prefix) == 0) score += 1000;
  if (strchr(name, '/') != NULL) score += 40;
  if (strchr(name, '_') == NULL) score += 30;
  if (skode_ends_with(name, "_alt") || skode_ends_with(name, "_legacy")) score -= 40;
  score -= (int)strlen(name);
  return score;
}

static int skode_enum_cmp(const void *a, const void *b) {
  const skode_enum_cand_t *ca = (const skode_enum_cand_t *)a;
  const skode_enum_cand_t *cb = (const skode_enum_cand_t *)b;
  const unsigned char *pa = (const unsigned char *)ca->name;
  const unsigned char *pb = (const unsigned char *)cb->name;
  while (*pa && *pb) {
    int la = tolower(*pa);
    int lb = tolower(*pb);
    if (la != lb) return la - lb;
    pa++;
    pb++;
  }
  if (*pa != *pb) return (int)*pa - (int)*pb;
  return strcmp(ca->name, cb->name);
}

int skode_command_enumerate(const char *prefix, skode_suggest_cb cb, void *user) {
  if (!cb) return 0;
  size_t plen = prefix ? strlen(prefix) : 0;
  int dedup_aliases = !(prefix && strchr(prefix, '_') != NULL);

  skode_enum_cand_t cands[512];
  int n = 0;

  for (int pass = 0; pass < 2 && n == 0; pass++) {
    if (pass == 1 && plen < 2) break;
    for (int i = 0; skode_doc_entries[i].key; i++) {
      const skode_doc_entry_t *doc = &skode_doc_entries[i];
      if (!skode_help_is_command_doc(doc)) continue;
      const char *name = doc->key + 8;
      if (plen > 0) {
        if (pass == 0) {
          if (strncmp(name, prefix, plen) != 0) continue;
        } else {
          if (skode_ascii_strncasecmp(name, prefix, plen) != 0) continue;
        }
      }
      if (dedup_aliases &&
          (skode_ends_with(name, "_alt") || skode_ends_with(name, "_legacy"))) {
        continue;
      }
      int score = skode_enum_rank(name, prefix);
      int dup_idx = -1;
      for (int j = 0; j < n; j++) {
        if (strcmp(cands[j].name, name) == 0) {
          dup_idx = j;
          break;
        }
        if (dedup_aliases && doc->file && cands[j].doc->file &&
            strcmp(cands[j].doc->file, doc->file) == 0) {
          dup_idx = j;
          break;
        }
      }
      if (dup_idx >= 0) {
        if (score > cands[dup_idx].score) {
          cands[dup_idx].doc = doc;
          cands[dup_idx].name = name;
          cands[dup_idx].score = score;
        }
      } else if (n < (int)(sizeof(cands) / sizeof(cands[0]))) {
        cands[n].doc = doc;
        cands[n].name = name;
        cands[n].score = score;
        n++;
      }
    }
  }

  if (n > 1) {
    qsort(cands, (size_t)n, sizeof(cands[0]), skode_enum_cmp);
  }

  int count = 0;
  for (int i = 0; i < n; i++) {
    char summary[SKODE_HELP_FIELD_MAX];
    char alias_of[SKODE_HELP_FIELD_MAX];
    summary[0] = '\0';
    alias_of[0] = '\0';
    skode_help_field(cands[i].doc, "summary", summary, sizeof(summary));
    int is_alias = skode_help_field(cands[i].doc, "alias_of", alias_of, sizeof(alias_of));
    count++;
    if (cb(cands[i].name, summary, is_alias, user) != 0) return count;
  }
  return count;
}

static const skode_doc_entry_t *skode_help_doc_for_category_command(
    const char *category, int command_number) {
  int n = 0;
  if (!category || command_number <= 0) return NULL;
  for (int i = 0; skode_doc_entries[i].key; i++) {
    char doc_category[SKODE_HELP_FIELD_MAX];
    char alias_of[SKODE_HELP_FIELD_MAX] = "";
    if (!skode_help_is_command_doc(&skode_doc_entries[i])) continue;
    if (skode_help_field(&skode_doc_entries[i], "alias_of", alias_of, sizeof(alias_of))) continue;
    if (!skode_help_field(&skode_doc_entries[i], "category", doc_category,
                          sizeof(doc_category))) continue;
    if (strcmp(doc_category, category) != 0) continue;
    n++;
    if (n == command_number) return &skode_doc_entries[i];
  }
  return NULL;
}

static void skode_help_print_prefixed_lines(skode_t *ctx, const char *text) {
  if (!ctx || !text || !text[0]) return;
  const char *p = text;
  while (*p) {
    const char *end = strchr(p, '\n');
    if (end) {
      ctx->printf(ctx, "#   %.*s\n", (int)(end - p), p);
      p = end + 1;
    } else {
      ctx->printf(ctx, "#   %s\n", p);
      break;
    }
  }
}

static void skode_help_show_doc(skode_t *ctx, const skode_doc_entry_t *doc) {
  char name[SKODE_HELP_FIELD_MAX] = "";
  char category[SKODE_HELP_FIELD_MAX] = "";
  char summary[SKODE_HELP_FIELD_MAX] = "";
  char aliases[SKODE_HELP_FIELD_MAX] = "";
  char exec_mode[SKODE_HELP_FIELD_MAX] = "";
  if (!ctx) return;
  if (!doc) {
    ctx->puts(ctx, "# help command not found");
    return;
  }
  skode_help_field(doc, "name", name, sizeof(name));
  skode_help_field(doc, "category", category, sizeof(category));
  skode_help_field(doc, "summary", summary, sizeof(summary));
  skode_help_field(doc, "aliases", aliases, sizeof(aliases));
  skode_help_field(doc, "exec", exec_mode, sizeof(exec_mode));

  const char *lookup_name = name[0] ? name : doc->key;
  if (strncmp(lookup_name, "command.", 8) == 0) lookup_name += 8;
  const skode_def_word_t *gw = skode_dict_find(lookup_name);
  if (!gw && name[0]) gw = skode_dict_find(name);

  if (gw && gw->clause_count > 1) {
    ctx->printf(ctx, "# help %s", name[0] ? name : doc->key);
    if (category[0]) ctx->printf(ctx, " [%s]", category);
    if (exec_mode[0]) ctx->printf(ctx, " [%s]", exec_mode);
    ctx->printf(ctx, " [%d clauses]:\n", gw->clause_count);
    if (aliases[0]) ctx->printf(ctx, "#   aliases: %s\n", aliases);
    for (int c = 0; c < gw->clause_count; c++) {
      const skode_clause_t *cl = &gw->clauses[c];
      if (cl->min_arity == cl->max_arity) {
        if (cl->min_arity == 0) ctx->printf(ctx, "#   clause %d [arity: 0 args]", c + 1);
        else if (cl->min_arity == 1) ctx->printf(ctx, "#   clause %d [arity: 1 arg]", c + 1);
        else ctx->printf(ctx, "#   clause %d [arity: %d args]", c + 1, cl->min_arity);
      } else {
        ctx->printf(ctx, "#   clause %d [arity: %d..%d args]", c + 1, cl->min_arity, cl->max_arity);
      }
      ctx->printf(ctx, " [%s]", cl->rt_handler ? "RT" : "IMM");
      if (cl->summary && cl->summary[0]) ctx->printf(ctx, " - %s", cl->summary);
      ctx->puts(ctx, "");
      if (cl->doc && cl->doc[0] && (!cl->summary || strcmp(cl->doc, cl->summary) != 0)) {
        skode_help_print_prefixed_lines(ctx, cl->doc);
      }
    }
  } else {
    ctx->printf(ctx, "# help %s", name[0] ? name : doc->key);
    if (category[0]) ctx->printf(ctx, " [%s]", category);
    if (exec_mode[0]) ctx->printf(ctx, " [%s]", exec_mode);

    if (gw && gw->clause_count == 1) {
      const skode_clause_t *cl = &gw->clauses[0];
      if (cl->min_arity == cl->max_arity) {
        if (cl->min_arity == 0) ctx->printf(ctx, " [arity: 0 args]");
        else if (cl->min_arity == 1) ctx->printf(ctx, " [arity: 1 arg]");
        else ctx->printf(ctx, " [arity: %d args]", cl->min_arity);
      } else {
        ctx->printf(ctx, " [arity: %d..%d args]", cl->min_arity, cl->max_arity);
      }
      ctx->printf(ctx, " [%s]", cl->rt_handler ? "RT" : "IMM");
    } else {
      const skode_word_t *word = skode_dict_find_by_name(ctx->vocab, lookup_name);
      if (word) {
        if (word->min_args == word->max_args) {
          if (word->min_args == 0) {
            ctx->printf(ctx, " [arity: 0 args]");
          } else if (word->min_args == 1) {
            ctx->printf(ctx, " [arity: 1 arg]");
          } else {
            ctx->printf(ctx, " [arity: %d args]", word->min_args);
          }
        } else {
          ctx->printf(ctx, " [arity: %d-%d args]", word->min_args, word->max_args);
        }
      }
    }
    ctx->puts(ctx, "");
    if (aliases[0]) ctx->printf(ctx, "#   aliases: %s\n", aliases);
    const char *sum = (gw && gw->clause_count == 1 && gw->clauses[0].summary && gw->clauses[0].summary[0])
                      ? gw->clauses[0].summary : summary;
    if (sum[0]) ctx->printf(ctx, "#   %s\n", sum);
    if (gw && gw->clause_count == 1 && gw->clauses[0].doc && gw->clauses[0].doc[0] &&
        strcmp(gw->clauses[0].doc, sum) != 0) {
      skode_help_print_prefixed_lines(ctx, gw->clauses[0].doc);
    }
  }

  const skode_word_t *word = skode_dict_find_by_name(ctx->vocab, lookup_name);
  if (word && word->help_detail) {
    ctx->printf(ctx, "#\n");
    skode_help_print_prefixed_lines(ctx, word->help_detail);
  }
  if (doc->file && doc->file[0]) {
    if (doc->line > 0) {
      ctx->printf(ctx, "#   %s:%d\n", doc->file, doc->line);
    } else {
      ctx->printf(ctx, "#   %s\n", doc->file);
    }
  }
}


const char *skode_help_category_for_word(const char *name) {
  if (!name) return NULL;
  for (int i = 0; skode_doc_entries[i].key; i++) {
    if (!skode_help_is_command_doc(&skode_doc_entries[i])) continue;
    char doc_name[SKODE_HELP_FIELD_MAX];
    if (!skode_help_field(&skode_doc_entries[i], "name", doc_name, sizeof(doc_name))) continue;
    if (strcmp(doc_name, name) == 0) {
      static char cat_buffer[SKODE_HELP_FIELD_MAX];
      if (skode_help_field(&skode_doc_entries[i], "category", cat_buffer, sizeof(cat_buffer))) {
        return cat_buffer;
      }
      return NULL;
    }
  }
  return NULL;
}

static int skode_help_category_command_count(const char *category) {
  int count = 0;
  for (int i = 0; skode_doc_entries[i].key; i++) {
    char doc_category[SKODE_HELP_FIELD_MAX];
    char alias_of[SKODE_HELP_FIELD_MAX] = "";
    if (!skode_help_is_command_doc(&skode_doc_entries[i])) continue;
    if (skode_help_field(&skode_doc_entries[i], "alias_of", alias_of, sizeof(alias_of))) continue;
    if (!skode_help_field(&skode_doc_entries[i], "category", doc_category, sizeof(doc_category))) continue;
    if (strcmp(doc_category, category) == 0) count++;
  }
  return count;
}

static void skode_help_show_starter(skode_t *ctx) {
  ctx->puts(ctx, "# === SK3 Starter 20 (readable name | short alias) ===");
  ctx->puts(ctx, "# Sound:");
  ctx->puts(ctx, "#   1. voice N        | vN            select voice N");
  ctx->puts(ctx, "#   2. wave W         | wW            waveform (0=SIN 1=SQR 2=SAW 3=SAW_UP 4=TRI 5=NOISE)");
  ctx->puts(ctx, "#   3. note N         | nN            MIDI note (60=C4; NOT m, m is mute!)");
  ctx->puts(ctx, "#   4. freq HZ        | fHZ           frequency in Hz");
  ctx->puts(ctx, "#   5. amp DB         | aDB           output level in dB (e.g. a-8)");
  ctx->puts(ctx, "#   6. env A,D,S,R    | eA,D,S,R      ADSR envelope (seconds, S=0..1)");
  ctx->puts(ctx, "#   7. vel V          | lV            trigger/gate with velocity 0..1 (l0=off)");
  ctx->puts(ctx, "#   8. trig           | T             retrigger envelope on current voice");
  ctx->puts(ctx, "#   9. mute 0|1       | m0|1          mute/unmute voice");
  ctx->puts(ctx, "# Patterns & Tempo:");
  ctx->puts(ctx, "#  10. tempo BPM      | bpm / M       set global tempo in BPM (e.g. tempo 120)");
  ctx->puts(ctx, "#  11. pat P          | pattern / yP  select pattern P");
  ctx->puts(ctx, "#  12. pat/len N      | yl N          set pattern step length (e.g. pat/len 8)");
  ctx->puts(ctx, "#  13. [...] step S   | pat/step / xS set pattern step S program");
  ctx->puts(ctx, "#  14. pat/run 0|1    | z0|1          stop (0) or start (1) active pattern");
  ctx->puts(ctx, "# Filter & Modulation shortcuts:");
  ctx->puts(ctx, "#   filt LP, cut 900, res/rez 3.5, drive 2, filt/key, filt/depth, glide, dsend");
  ctx->puts(ctx, "# Racks (Containers), Scenes & Song:");
  ctx->puts(ctx, "#  15. [name] rack! ID V P | ctr!     create isolated rack ID (V voices, P patterns)");
  ctx->puts(ctx, "#  16. rack ID        | rack -1       enter rack ID (or -1 for global)");
  ctx->puts(ctx, "#  17. rack/load, rack/gain, rack/mute, rack/rate, rack/track, rack/free, rack?");
  ctx->puts(ctx, "#  18. (p0 p1) scene/def S | scene/now S | scene/cue S");
  ctx->puts(ctx, "#  19. song/step, song/chain, song/now, song/stop");
  ctx->puts(ctx, "# Customization & Help:");
  ctx->puts(ctx, "#   20. [target] [new] alias | 60 [ROOT] const  custom aliases & named constants");
  ctx->puts(ctx, "# Named constants (work prefix or postfix, e.g. w SAW, j LP, lfo FILT 2 500 TRI):");
  ctx->puts(ctx, "#   Targets: AMP=0 FILT=1 PITCH=2 CZ=3 PWM=4 PAN=5 RES=6 NMIX=7 DELAY=8");
  ctx->puts(ctx, "#   Waves/LFO: SIN=0 SQR=1 SAW=2 SAW_UP=3 TRI=4 NOISE=5 | Filter: LP=1 HP=2 BP=3 NOTCH=4");
  ctx->puts(ctx, "# Tip: help (categories), help 0 (Starter 20), help <word> (search, e.g. help rack), const? (constants), -help (host/shell).");
}

static void skode_help_show_categories(skode_t *ctx) {
  char categories[SKODE_HELP_CATEGORY_MAX][SKODE_HELP_FIELD_MAX];
  int count = skode_help_categories(categories, SKODE_HELP_CATEGORY_MAX);
  ctx->puts(ctx, "# help categories");
  ctx->puts(ctx, "# 0 starter (Starter 20 everyday commands -- type: help 0)");
  for (int i = 0; i < count; i++) {
    int cmd_count = skode_help_category_command_count(categories[i]);
    ctx->printf(ctx, "# %d %s (%d commands)\n", i + 1, categories[i], cmd_count);
  }
  if (count == 0) ctx->puts(ctx, "# no embedded command docs");
  ctx->puts(ctx, "# Tip: help <num> (category), help <word> (search, e.g. help rack), -help (host/shell commands)");
}

static void skode_help_show_category(skode_t *ctx, int category_number) {
  char categories[SKODE_HELP_CATEGORY_MAX][SKODE_HELP_FIELD_MAX];
  int count = skode_help_categories(categories, SKODE_HELP_CATEGORY_MAX);
  const char *category;
  int command_number = 0;
  if (category_number <= 0 || category_number > count) {
    ctx->printf(ctx, "# help category %d not found\n", category_number);
    return;
  }
  category = categories[category_number - 1];
  ctx->printf(ctx, "# help %s\n", category);
  for (int i = 0; skode_doc_entries[i].key; i++) {
    char doc_category[SKODE_HELP_FIELD_MAX];
    char name[SKODE_HELP_FIELD_MAX] = "";
    char long_name[SKODE_HELP_FIELD_MAX] = "";
    char aliases[SKODE_HELP_FIELD_MAX] = "";
    char alias_of[SKODE_HELP_FIELD_MAX] = "";
    char exec_mode[SKODE_HELP_FIELD_MAX] = "";
    char summary[SKODE_HELP_FIELD_MAX] = "";
    if (!skode_help_is_command_doc(&skode_doc_entries[i])) continue;
    if (skode_help_field(&skode_doc_entries[i], "alias_of", alias_of, sizeof(alias_of))) continue;
    if (!skode_help_field(&skode_doc_entries[i], "category", doc_category,
                          sizeof(doc_category))) continue;
    if (strcmp(doc_category, category) != 0) continue;
    command_number++;
    skode_help_field(&skode_doc_entries[i], "name", name, sizeof(name));
    skode_help_field(&skode_doc_entries[i], "long_name", long_name, sizeof(long_name));
    skode_help_field(&skode_doc_entries[i], "aliases", aliases, sizeof(aliases));
    skode_help_field(&skode_doc_entries[i], "exec", exec_mode, sizeof(exec_mode));
    skode_help_field(&skode_doc_entries[i], "summary", summary, sizeof(summary));
    const char *disp_name = name[0] ? name : skode_doc_entries[i].key;
    const char *extra = aliases[0] ? aliases : long_name;
    const char *rt_tag = "";
    if (strcmp(exec_mode, "realtime") == 0) rt_tag = " [RT]";
    else if (strcmp(exec_mode, "hybrid") == 0) rt_tag = " [RT/IMM]";
    else if (strcmp(exec_mode, "immediate") == 0) rt_tag = " [IMM]";
    if (extra[0]) {
      ctx->printf(ctx, "# %d %s (%s)%s", command_number, disp_name, extra, rt_tag);
    } else {
      ctx->printf(ctx, "# %d %s%s", command_number, disp_name, rt_tag);
    }
    if (summary[0]) ctx->printf(ctx, " - %s", summary);
    ctx->puts(ctx, "");
  }
}

#define SKODE_HELP_MATCH_MAX 512

static void skode_help_lookup_string(skode_t *ctx, const char *query) {
  if (!query || !query[0]) {
    skode_help_show_categories(ctx);
    return;
  }

  /* 1. Check if query is an exact category name */
  char categories[SKODE_HELP_CATEGORY_MAX][SKODE_HELP_FIELD_MAX];
  int cat_count = skode_help_categories(categories, SKODE_HELP_CATEGORY_MAX);
  for (int i = 0; i < cat_count; i++) {
    if (strcmp(categories[i], query) == 0) {
      skode_help_show_category(ctx, i + 1);
      return;
    }
  }

  /* 2. Collect matching command entries */
  const skode_doc_entry_t *exact_matches[SKODE_HELP_MATCH_MAX];
  const skode_doc_entry_t *prefix_matches[SKODE_HELP_MATCH_MAX];
  const skode_doc_entry_t *sub_matches[SKODE_HELP_MATCH_MAX];
  int exact_count = 0;
  int prefix_count = 0;
  int sub_count = 0;
  size_t qlen = strlen(query);

  for (int i = 0; skode_doc_entries[i].key; i++) {
    char name[SKODE_HELP_FIELD_MAX] = "";
    if (!skode_help_is_command_doc(&skode_doc_entries[i])) continue;
    skode_help_field(&skode_doc_entries[i], "name", name, sizeof(name));
    const char *disp_name = name[0] ? name : skode_doc_entries[i].key;
    const char *cmd_key = skode_doc_entries[i].key;
    if (strncmp(cmd_key, "command.", 8) == 0) cmd_key += 8;

    /* Exact match */
    if (strcmp(disp_name, query) == 0 || strcmp(cmd_key, query) == 0) {
      if (exact_count < SKODE_HELP_MATCH_MAX)
        exact_matches[exact_count++] = &skode_doc_entries[i];
    }
    /* Prefix match (also handles leading '/' or '-' like /w or -wave) */
    else if (strncmp(disp_name, query, qlen) == 0 ||
             strncmp(cmd_key, query, qlen) == 0 ||
             ((disp_name[0] == '/' || disp_name[0] == '-') && strncmp(disp_name + 1, query, qlen) == 0) ||
             ((cmd_key[0] == '/' || cmd_key[0] == '-') && strncmp(cmd_key + 1, query, qlen) == 0)) {
      if (prefix_count < SKODE_HELP_MATCH_MAX)
        prefix_matches[prefix_count++] = &skode_doc_entries[i];
    }
    /* Substring match */
    else if (strstr(disp_name, query) != NULL || strstr(cmd_key, query) != NULL) {
      if (sub_count < SKODE_HELP_MATCH_MAX)
        sub_matches[sub_count++] = &skode_doc_entries[i];
    }
  }

  /* 3. If no name matches found, try summary search */
  if (exact_count == 0 && prefix_count == 0 && sub_count == 0) {
    for (int i = 0; skode_doc_entries[i].key; i++) {
      char summary[SKODE_HELP_FIELD_MAX] = "";
      if (!skode_help_is_command_doc(&skode_doc_entries[i])) continue;
      skode_help_field(&skode_doc_entries[i], "summary", summary, sizeof(summary));
      if (summary[0] && strstr(summary, query) != NULL) {
        if (sub_count < SKODE_HELP_MATCH_MAX)
          sub_matches[sub_count++] = &skode_doc_entries[i];
      }
    }
  }

  /* If we have exact or prefix matches, ignore the general substring noise */
  if (exact_count > 0 || prefix_count > 0) {
    sub_count = 0;
  }

  int total_matches = exact_count + prefix_count + sub_count;
  if (total_matches == 0) {
    ctx->printf(ctx, "# help [%s] not found\n", query);
    return;
  }

  /* Case A: Exactly one match (which may be exact or prefix or substring) */
  if (total_matches == 1) {
    const skode_doc_entry_t *doc = exact_count ? exact_matches[0]
                                 : (prefix_count ? prefix_matches[0] : sub_matches[0]);
    skode_help_show_doc(ctx, doc);
    return;
  }

  /* Case B: One or more exact matches; also list direct namespace siblings (e.g. rack/...) */
  if (exact_count > 0) {
    for (int i = 0; i < exact_count; i++) {
      skode_help_show_doc(ctx, exact_matches[i]);
    }
    int related_count = 0;
    for (int i = 0; i < prefix_count; i++) {
      char name[SKODE_HELP_FIELD_MAX] = "";
      skode_help_field(prefix_matches[i], "name", name, sizeof(name));
      const char *disp = name[0] ? name : prefix_matches[i]->key;
      if (strncmp(disp, query, qlen) == 0 &&
          (disp[qlen] == '/' || disp[qlen] == '!' || disp[qlen] == '?' || disp[qlen] == '_')) {
        related_count++;
      }
    }
    if (related_count > 0) {
      ctx->printf(ctx, "# related %s commands (%d):\n", query, related_count);
      for (int i = 0; i < prefix_count; i++) {
        char name[SKODE_HELP_FIELD_MAX] = "";
        char category[SKODE_HELP_FIELD_MAX] = "";
        char summary[SKODE_HELP_FIELD_MAX] = "";
        skode_help_field(prefix_matches[i], "name", name, sizeof(name));
        const char *disp = name[0] ? name : prefix_matches[i]->key;
        if (strncmp(disp, query, qlen) != 0 ||
            !(disp[qlen] == '/' || disp[qlen] == '!' || disp[qlen] == '?' || disp[qlen] == '_')) {
          continue;
        }
        skode_help_field(prefix_matches[i], "category", category, sizeof(category));
        skode_help_field(prefix_matches[i], "summary", summary, sizeof(summary));
        ctx->printf(ctx, "#   %s", disp);
        if (category[0]) ctx->printf(ctx, " [%s]", category);
        if (summary[0]) ctx->printf(ctx, " - %s", summary);
        ctx->puts(ctx, "");
      }
    }
    return;
  }

  /* Case C: Multiple matches, but no exact match */
  ctx->printf(ctx, "# help [%s] (%d matches):\n", query, total_matches);
  for (int i = 0; i < prefix_count; i++) {
    char name[SKODE_HELP_FIELD_MAX] = "";
    char category[SKODE_HELP_FIELD_MAX] = "";
    char summary[SKODE_HELP_FIELD_MAX] = "";
    skode_help_field(prefix_matches[i], "name", name, sizeof(name));
    skode_help_field(prefix_matches[i], "category", category, sizeof(category));
    skode_help_field(prefix_matches[i], "summary", summary, sizeof(summary));
    ctx->printf(ctx, "#   %s", name[0] ? name : prefix_matches[i]->key);
    if (category[0]) ctx->printf(ctx, " [%s]", category);
    if (summary[0]) ctx->printf(ctx, " - %s", summary);
    ctx->puts(ctx, "");
  }
  for (int i = 0; i < sub_count; i++) {
    char name[SKODE_HELP_FIELD_MAX] = "";
    char category[SKODE_HELP_FIELD_MAX] = "";
    char summary[SKODE_HELP_FIELD_MAX] = "";
    skode_help_field(sub_matches[i], "name", name, sizeof(name));
    skode_help_field(sub_matches[i], "category", category, sizeof(category));
    skode_help_field(sub_matches[i], "summary", summary, sizeof(summary));
    ctx->printf(ctx, "#   %s", name[0] ? name : sub_matches[i]->key);
    if (category[0]) ctx->printf(ctx, " [%s]", category);
    if (summary[0]) ctx->printf(ctx, " - %s", summary);
    ctx->puts(ctx, "");
  }
}

void skode_help(skode_t *ctx, double *arg, int argc) {
  int category_number = 0;
  int command_number = 0;
  char categories[SKODE_HELP_CATEGORY_MAX][SKODE_HELP_FIELD_MAX];
  int category_count;
  if (ands_string_fresh(ctx->parse) && strlen(ands_string(ctx->parse)) > 0) {
    const char *q = ands_string(ctx->parse);
    if (strcmp(q, "starter") == 0 || strcmp(q, "start") == 0) {
      skode_help_show_starter(ctx);
      return;
    }
    skode_help_lookup_string(ctx, q);
    return;
  }
  if (argc == 0 || !skode_double_to_int(arg[0], &category_number)) {
    skode_help_show_categories(ctx);
    return;
  }
  if (category_number == 0) {
    skode_help_show_starter(ctx);
    return;
  }
  if (argc == 1 || !skode_double_to_int(arg[1], &command_number)) {
    skode_help_show_category(ctx, category_number);
    return;
  }
  category_count = skode_help_categories(categories, SKODE_HELP_CATEGORY_MAX);
  if (category_number <= 0 || category_number > category_count) {
    ctx->printf(ctx, "# help category %d not found\n", category_number);
    return;
  }
  skode_help_show_doc(ctx, skode_help_doc_for_category_command(
    categories[category_number - 1], command_number));
}


// This function acts like a mini web server for the FLTK Fl_Help_View widget.
// The `path` parameter comes from the user clicking a link (e.g. `help://category_name`).
// - If path is empty, we return the main index containing links to each category.
// - If path matches a category, we return just the commands for that category.
//
// NOTE ON FLTK HTML SUPPORT:
// Fl_Help_View only supports a very limited subset of HTML2/HTML3.
// Supported tags: <a>, <b>, <i>, <tt>, <h1> to <h6>, <li>, <ul>, <ol>, 
// <p>, <br>, <hr>, <center>, <table>, <tr>, <th>, <td>, <font>, <img>.
// Do NOT use: <div>, <span>, CSS styles (style="..."), <details>, JavaScript, etc.
// Use old-school attributes like `align="center"`, `bgcolor="#..."`, `width="100%"`.
static char* skred_help_html_buffer = NULL;

const char* skred_help_as_html(const char* path) {
  if (!skred_help_html_buffer) {
      skred_help_html_buffer = (char*)malloc(65536);
  }
  if (!skred_help_html_buffer) return "";
  skred_help_html_buffer[0] = '\0';
  
  char categories[32][96];
  int cat_count = skode_help_categories(categories, 32);
  
  char *ptr = skred_help_html_buffer;
  size_t rem = 65536;
  int n = 0;
  
  if (!path || path[0] == '\0') {
      n = snprintf(ptr, rem, "<h3 align='center'>Skode Commands</h3><p align='center'>Select a category to view commands:</p><div align='center'><table width='60%%' border='0' cellpadding='6'>");
      if (n > 0 && n < (int)rem) { ptr += n; rem -= n; }
      
      for (int i = 0; i < cat_count; i++) {
          n = snprintf(ptr, rem, "<tr><td align='center' bgcolor='#e0e0e8'><a href='help://%s'><b>%s</b></a></td></tr>", categories[i], categories[i]);
          if (n > 0 && n < (int)rem) { ptr += n; rem -= n; }
      }
      n = snprintf(ptr, rem, "</table></div>");
      if (n > 0 && n < (int)rem) { ptr += n; rem -= n; }
  } else {
      // Path is a category name
      n = snprintf(ptr, rem, "<p align='center'><a href='help://'>&larr; Back to Categories</a></p>");
      if (n > 0 && n < (int)rem) { ptr += n; rem -= n; }
      
      n = snprintf(ptr, rem, "<h3 align='center'>Category: %s</h3><table width='100%%' border='0' cellpadding='4'>", path);
      if (n > 0 && n < (int)rem) { ptr += n; rem -= n; }
      
      for (int j = 0; skode_doc_entries[j].key; j++) {
          char doc_category[96] = "";
          char name[96] = "";
          char summary[256] = "";
          
          if (!skode_help_is_command_doc(&skode_doc_entries[j])) continue;
          if (!skode_help_field(&skode_doc_entries[j], "category", doc_category, sizeof(doc_category))) continue;
          if (strcmp(doc_category, path) != 0) continue;
          
          skode_help_field(&skode_doc_entries[j], "name", name, sizeof(name));
          skode_help_field(&skode_doc_entries[j], "summary", summary, sizeof(summary));
          
          const char* disp_name = name[0] ? name : skode_doc_entries[j].key;
          
          n = snprintf(ptr, rem, "<tr><td align='right' width='25%%'><b>%s</b></td><td>%s</td></tr>", disp_name, summary);
          if (n > 0 && n < (int)rem) { ptr += n; rem -= n; }
      }
      
      n = snprintf(ptr, rem, "</table>");
      if (n > 0 && n < (int)rem) { ptr += n; rem -= n; }
  }
  
  return skred_help_html_buffer;
}
