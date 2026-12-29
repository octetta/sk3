#include "api.h"
#include "skred.h"
#include "skred_bundle.h"
#include "synth.h"
#include "synth-state.h"
#include "host_commands.h"
#include "skode.h"
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <strings.h>
#include <stdlib.h>

#include "vendor/uedit/uedit.h"
#include "vendor/qrcodegen/qrcodegen.h"
#include "skred_link.h"
#include "miniz.h"
#include <ctype.h>
#include <math.h>
#include <sys/stat.h>

static void usage(void) {
  printf("Usage: sk3 [options] [file.sk | file.skb | file.zip | #code=... URL]\n");
  printf("  [file | #code= URL]      Load .sk script, .skb bundle, .zip archive, or #code= URL\n");
  printf("  --link <file.sk>         Encode .sk file to a serverless #code= URL + terminal QR and exit\n");
  printf("  --export-skb <in.sk> <out.skb>  Compile .sk script into a standalone SKB1 binary bundle\n");
  printf("  --inspect-skb <file.skb>        Disassemble and print SKB1/SKBZ bundle contents\n");
  printf("  --decompile-skb <file.skb> [--wave-dir <dir>]  Decompile SKB1/SKBZ bundle into runnable .sk\n");
  printf("  --inspect-bop <hex|file>        Decode and print BOP binary opcode packet(s)\n");
  printf("  -c <command>             Execute Skode command after loading file\n");
  printf("  -n                       Disable interactive line editor (for subprocess mode)\n");
  printf("  -p<udp-port>             UDP control port (default 0 = disabled, e.g. -p60440)\n");
  printf("  -e<events-port>          UDP events broadcast port (0 = disable, default 0)\n");
  printf("  -T, --tcp <tcp-port>     TCP server port (Raw TCP, HTTP/1.1, WebSocket; default 0 = disabled)\n");
  printf("  -H, --http <http-port>    Alias for -T / --tcp\n");
  printf("  -o<device-id>            Select output audio device\n");
  printf("  -i<device-id>            Select input audio device\n");
  printf("  -l                       List available audio input and output devices\n");
  printf("  -v<voice-count>          Voice count (1 to 256, default 256)\n");
  printf("  -r<frames>               Requested buffer frame size (default 128)\n");
  printf("  -Q, --quit-silence <s>[,<db>]  Quit after <s> seconds below <db> (default -60 dB)\n");
  exit(1);
}

// Standard Base64 Encoding Table
static const char b64_table[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

// Helper to base64 encode a buffer
static void base64_encode(const unsigned char *src, size_t len, char *out) {
  size_t i = 0, j = 0;
  for (i = 0; i < len; i += 3) {
    uint32_t octet_a = i < len ? src[i] : 0;
    uint32_t octet_b = i + 1 < len ? src[i + 1] : 0;
    uint32_t octet_c = i + 2 < len ? src[i + 2] : 0;
    uint32_t triple = (octet_a << 16) + (octet_b << 8) + octet_c;

    out[j++] = b64_table[(triple >> 18) & 0x3F];
    out[j++] = b64_table[(triple >> 12) & 0x3F];
    out[j++] = i + 1 < len ? b64_table[(triple >> 6) & 0x3F] : '=';
    out[j++] = i + 2 < len ? b64_table[triple & 0x3F] : '=';
  }
  out[j] = '\0';
}

#define WAVE_CHUNK_SIZE 200

static int handle_wave_command(const char *line) {
  int wave_idx = 0;
  sscanf(line, "-wave %d", &wave_idx);

  // Bounds check (assume wave_idx 0-255 is safe, or check SK_ENG_SW(&skred_global_engine).data)
  if (wave_idx < 0 || wave_idx >= skred_global_engine.config.wave_table_max) return 1;

  float *wave_data_f = SK_ENG_SW(&skred_global_engine).data[wave_idx];
  size_t wave_len = SK_ENG_SW(&skred_global_engine).size[wave_idx] * sizeof(float);

  if (!wave_data_f || wave_len == 0) {
    printf("~WAVE:START\n~WAVE:END\n");
    return 1;
  }

  uLongf comp_len = compressBound(wave_len);
  unsigned char *comp_data = malloc(comp_len);

  if (compress(comp_data, &comp_len, (const unsigned char*)wave_data_f, wave_len) == MZ_OK) {
    size_t b64_len = 4 * ((comp_len + 2) / 3) + 1;
    char *b64_str = malloc(b64_len);
    base64_encode(comp_data, comp_len, b64_str);

    size_t remaining = strlen(b64_str);
    size_t offset = 0;
    char chunk_buf[WAVE_CHUNK_SIZE + 32];

    printf("~WAVE:START\n");

    while (remaining > 0) {
      size_t to_copy = remaining > WAVE_CHUNK_SIZE ? WAVE_CHUNK_SIZE : remaining;
      snprintf(chunk_buf, sizeof(chunk_buf), "~WAVE:%.*s\n", (int)to_copy, b64_str + offset);
      printf("%s", chunk_buf);
      offset += to_copy;
      remaining -= to_copy;
    }

    printf("~WAVE:END\n");
    free(b64_str);
  }
  free(comp_data);
  return 1;
}

static int is_zip_file(const char *path) {
  if (!path) return 0;
  const char *ext = strrchr(path, '.');
  if (ext && (strcasecmp(ext, ".zip") == 0)) return 1;
  FILE *f = fopen(path, "rb");
  if (!f) return 0;
  unsigned char hdr[4];
  size_t n = fread(hdr, 1, 4, f);
  fclose(f);
  return (n >= 4 && hdr[0] == 'P' && hdr[1] == 'K' &&
          (hdr[2] == 3 || hdr[2] == 5 || hdr[2] == 7));
}

static int is_skb_file(const char *path) {
  if (!path) return 0;
  const char *ext = strrchr(path, '.');
  if (ext && (strcasecmp(ext, ".skb") == 0)) return 1;
  FILE *f = fopen(path, "rb");
  if (!f) return 0;
  unsigned char hdr[4];
  size_t n = fread(hdr, 1, 4, f);
  fclose(f);
  return (n >= 4 && hdr[0] == 'S' && hdr[1] == 'K' && hdr[2] == 'B' &&
          (hdr[3] == '1' || hdr[3] == 'Z'));
}

static void cli_host_print(void *userdata, const char *fmt, ...) {
  (void)userdata;
  va_list ap;
  va_start(ap, fmt);
  vprintf(fmt, ap);
  va_end(ap);
}

static void cli_host_clear(void *userdata) {
  (void)userdata;
  printf("\033[H\033[2J");
  fflush(stdout);
}

static void cli_host_quit(void *userdata) {
  (void)userdata;
  exit(0);
}

typedef struct {
  int show_events;
  int show_status;
  int stage_mode;
  int last_pat;
  int last_step;
} cli_repl_state_t;

static cli_repl_state_t s_cli_repl = { 0, 1, 0, -1, -1 };

static const char *cli_event_type_name(uint32_t type) {
  switch (type) {
    case SKRED_CONTROL_EVENT_VOICE_TRIGGER:         return "VOICE_TRIG";
    case SKRED_CONTROL_EVENT_VOICE_RELEASE:         return "VOICE_REL";
    case SKRED_CONTROL_EVENT_VOICE_FINISHED:        return "VOICE_END";
    case SKRED_CONTROL_EVENT_USER:                  return "USER";
    case SKRED_CONTROL_EVENT_PATTERN_START:         return "PAT_START";
    case SKRED_CONTROL_EVENT_PATTERN_END:           return "PAT_END";
    case SKRED_CONTROL_EVENT_MIDI:                  return "MIDI";
    case SKRED_CONTROL_EVENT_PATTERN_WAIT:          return "PAT_WAIT";
    case SKRED_CONTROL_EVENT_PATTERN_STEP:          return "PAT_STEP";
    case SKRED_CONTROL_EVENT_PATTERN_CHANGE:        return "PAT_CHANGE";
    case SKRED_CONTROL_EVENT_TEMPO_CHANGE:          return "TEMPO";
    case SKRED_CONTROL_EVENT_PATTERN_QUEUE:         return "PAT_QUEUE";
    case SKRED_CONTROL_EVENT_MUTE_CHANGE:           return "MUTE";
    case SKRED_CONTROL_EVENT_ERROR:                 return "ERROR";
    case SKRED_CONTROL_EVENT_PATTERN_DOWNBEAT_SWITCH: return "PAT_SWITCH";
    case SKRED_CONTROL_EVENT_CUE:                   return "CUE";
    case SKRED_CONTROL_EVENT_SCENE_CHANGE:          return "SCENE";
    case SKRED_CONTROL_EVENT_SCENE_CUE:             return "SCENE_CUE";
    case SKRED_CONTROL_EVENT_RACK_CHANGE:           return "RACK";
    case SKRED_CONTROL_EVENT_RACK_SCENE_CHANGE:     return "RACK_SCENE";
    case SKRED_CONTROL_EVENT_RACK_SCENE_CUE:        return "RACK_CUE";
    case SKRED_CONTROL_EVENT_SONG_CHANGE:           return "SONG";
    case SKRED_CONTROL_EVENT_SONG_CUE:              return "SONG_CUE";
    default:                                        return "EVT";
  }
}

static void cli_format_event(const skred_control_event_t *ev, char *out, size_t cap) {
  const char *tname = cli_event_type_name(ev->type);
  switch (ev->type) {
    case SKRED_CONTROL_EVENT_TEMPO_CHANGE:
      snprintf(out, cap, "# [evt] %s bpm=%.1f", tname, ev->value_count > 0 ? ev->value[0] : (double)tempo_bpm_get());
      break;
    case SKRED_CONTROL_EVENT_SCENE_CHANGE:
    case SKRED_CONTROL_EVENT_SCENE_CUE:
    case SKRED_CONTROL_EVENT_SONG_CHANGE:
    case SKRED_CONTROL_EVENT_SONG_CUE:
      snprintf(out, cap, "# [evt] %s id=%d", tname, ev->id);
      break;
    case SKRED_CONTROL_EVENT_RACK_CHANGE:
      snprintf(out, cap, "# [evt] %s rack=%d tag=%d val=%.2f",
               tname, ev->id, ev->tag, ev->value_count > 0 ? ev->value[0] : 0.0);
      break;
    case SKRED_CONTROL_EVENT_RACK_SCENE_CHANGE:
    case SKRED_CONTROL_EVENT_RACK_SCENE_CUE:
      snprintf(out, cap, "# [evt] %s rack=%d scene=%d", tname, ev->id, ev->tag);
      break;
    case SKRED_CONTROL_EVENT_PATTERN_STEP:
    case SKRED_CONTROL_EVENT_PATTERN_START:
    case SKRED_CONTROL_EVENT_PATTERN_END:
      snprintf(out, cap, "# [evt] %s pat=%d step=%d", tname, ev->pattern, ev->step);
      break;
    case SKRED_CONTROL_EVENT_VOICE_TRIGGER:
    case SKRED_CONTROL_EVENT_VOICE_RELEASE:
    case SKRED_CONTROL_EVENT_VOICE_FINISHED:
      snprintf(out, cap, "# [evt] %s v=%d", tname, ev->voice);
      break;
    case SKRED_CONTROL_EVENT_USER:
      if (ev->value_count > 0) {
        snprintf(out, cap, "# [evt] %s id=%d val=%.3g", tname, ev->id, ev->value[0]);
      } else {
        snprintf(out, cap, "# [evt] %s id=%d", tname, ev->id);
      }
      break;
    default:
      snprintf(out, cap, "# [evt] %s id=%d v=%d p=%d s=%d", tname, ev->id, ev->voice, ev->pattern, ev->step);
      break;
  }
}

static void cli_render_stage_sparkline(char *out, size_t cap) {
  static const char *bars[8] = {
    "\xe2\x96\x81", "\xe2\x96\x82", "\xe2\x96\x83", "\xe2\x96\x84",
    "\xe2\x96\x85", "\xe2\x96\x86", "\xe2\x96\x87", "\xe2\x96\x88"
  };
  float L[128], R[128];
  int got = skred_scope_tap_read(L, R, 128);
  size_t pos = 0;
  for (int b = 0; b < 8 && pos + 4 < cap; b++) {
    float pk = 0.0f;
    if (got >= 128) {
      int s0 = b * 16;
      for (int i = s0; i < s0 + 16; i++) {
        float a = fabsf(L[i]);
        float c = fabsf(R[i]);
        if (a > pk) pk = a;
        if (c > pk) pk = c;
      }
    }
    int lvl = (int)(pk * 10.0f);
    if (lvl < 0) lvl = 0;
    if (lvl > 7) lvl = 7;
    memcpy(out + pos, bars[lvl], 3);
    pos += 3;
  }
  out[pos] = '\0';
}

static void cli_status_cb(char *out, size_t cap, void *user) {
  cli_repl_state_t *st = (cli_repl_state_t *)user;
  if (st && !st->show_status) {
    out[0] = '\0';
    return;
  }
  float bpm = tempo_bpm_get();
  int racks = skred_container_count();
  int scene = skred_scene_active();
  int song = skred_song_active();
  int audio_on = skred_audio_running();
  float load_pct = skred_render_load() * 100.0f;
  if (load_pct < 0.0f) load_pct = 0.0f;

  char buf[320];
  int pos = 0;
  if (st && st->stage_mode) {
    char spark[40];
    cli_render_stage_sparkline(spark, sizeof(spark));
    pos = snprintf(buf, sizeof(buf), "STAGE %s | %.0fbpm",
                   spark, bpm > 0.0f ? bpm : 120.0f);
    int show_pat = st->last_pat >= 0 ? st->last_pat : 0;
    int plen = skred_pattern_step_count(show_pat);
    if (plen > 0 && pos < (int)sizeof(buf) - 24) {
      int dots = plen > 16 ? 16 : plen;
      int cur_step = (st->last_pat == show_pat && st->last_step >= 0) ? (st->last_step % dots) : -1;
      pos += snprintf(buf + pos, sizeof(buf) - (size_t)pos, " | y%d [", show_pat);
      for (int s = 0; s < dots && pos < (int)sizeof(buf) - 4; s++) {
        buf[pos++] = (s == cur_step) ? '#' : '.';
      }
      buf[pos++] = ']';
      buf[pos] = '\0';
    }
    if (racks > 0 && pos < (int)sizeof(buf) - 1) {
      pos += snprintf(buf + pos, sizeof(buf) - (size_t)pos, " | %dr", racks);
    }
    if (scene >= 0 && pos < (int)sizeof(buf) - 1) {
      pos += snprintf(buf + pos, sizeof(buf) - (size_t)pos, " | sc%d", scene);
    }
    if (pos < (int)sizeof(buf) - 1) {
      snprintf(buf + pos, sizeof(buf) - (size_t)pos, " | -link | -stage off");
    }
    snprintf(out, cap, "%s", buf);
    return;
  }

  pos = snprintf(buf, sizeof(buf), "sk3 %s | %s | %.0fbpm",
                 skred_version(), audio_on ? "ON" : "OFF",
                 bpm > 0.0f ? bpm : 120.0f);
  if (racks > 0 && pos < (int)sizeof(buf) - 1) {
    pos += snprintf(buf + pos, sizeof(buf) - (size_t)pos, " | %d rack%s",
                    racks, racks == 1 ? "" : "s");
  }
  if (song >= 0 && pos < (int)sizeof(buf) - 1) {
    pos += snprintf(buf + pos, sizeof(buf) - (size_t)pos, " | song %d", song);
  } else if (scene >= 0 && pos < (int)sizeof(buf) - 1) {
    pos += snprintf(buf + pos, sizeof(buf) - (size_t)pos, " | scene %d", scene);
  }
  if (audio_on && pos < (int)sizeof(buf) - 1) {
    pos += snprintf(buf + pos, sizeof(buf) - (size_t)pos, " | cpu %.0f%%", load_pct);
  }
  if (st && st->show_events && pos < (int)sizeof(buf) - 1) {
    pos += snprintf(buf + pos, sizeof(buf) - (size_t)pos, " | evt:on");
  }
  if (pos < (int)sizeof(buf) - 1) {
    snprintf(buf + pos, sizeof(buf) - (size_t)pos, "   [Tab: complete | ->: accept | -help]");
  }
  snprintf(out, cap, "%s", buf);
}

static int cli_stdout_is_tty(void) {
#ifdef _WIN32
  return _isatty(_fileno(stdout));
#else
  return isatty(STDOUT_FILENO);
#endif
}

static void cli_print_typed_line(int cls, const char *line, uedit_ctx_t *uctx) {
  int use_color = cli_stdout_is_tty();
  const char *pre = "";
  const char *post = "";
  if (use_color) {
    if (cls == SKRED_OUT_ERROR) { pre = "\033[31m"; post = "\033[0m"; }
    else if (cls == SKRED_OUT_WARN) { pre = "\033[33m"; post = "\033[0m"; }
    else if (cls == SKRED_OUT_DEBUG) { pre = "\033[90m"; post = "\033[0m"; }
    else if (cls == SKRED_OUT_INFO) { pre = "\033[36m"; post = "\033[0m"; }
  }
  if (uctx) {
    char fmtbuf[1152];
    snprintf(fmtbuf, sizeof(fmtbuf), "%s%s%s", pre, line, post);
    uedit_println(uctx, fmtbuf);
  } else {
    printf("%s%s%s\n", pre, line, post);
  }
}

/* CLI log verbosity filter:
 * 0 = quiet  (RESULT + ERROR)
 * 1 = normal (RESULT + WARN + ERROR) [default: suppresses noisy INFO/DEBUG on script load]
 * 2 = info   (RESULT + WARN + ERROR + INFO)
 * 3 = debug  (all classes including DEBUG)
 */
static int s_cli_log_level = 1;

static int cli_log_allows(int cls) {
  if (cls == SKRED_OUT_RESULT || cls == SKRED_OUT_ERROR) return 1;
  if (cls == SKRED_OUT_WARN) return s_cli_log_level >= 1;
  if (cls == SKRED_OUT_INFO) return s_cli_log_level >= 2;
  if (cls == SKRED_OUT_DEBUG) return s_cli_log_level >= 3;
  return 1;
}

static const char *cli_log_level_name(int lvl) {
  switch (lvl) {
    case 0: return "quiet";
    case 1: return "normal";
    case 2: return "info";
    case 3: return "debug";
    default: return "normal";
  }
}

static void cli_drain_log(uedit_ctx_t *uctx) {
  int cls = SKRED_OUT_RESULT;
  char line[1024];
  while (skred_log_poll(&cls, line, (int)sizeof(line))) {
    if (cli_log_allows(cls)) {
      cli_print_typed_line(cls, line, uctx);
    }
  }
}

static uedit_event_action_t cli_on_event(uedit_ctx_t *ctx, void *user) {
  cli_repl_state_t *st = (cli_repl_state_t *)user;
  if (!skred_control_dispatch_running()) {
    skred_control_event_t evs[32];
    int n = skred_control_event_poll(evs, 32);
    for (int i = 0; i < n; i++) {
      if (st && evs[i].type == SKRED_CONTROL_EVENT_PATTERN_STEP) {
        st->last_pat = evs[i].pattern;
        st->last_step = evs[i].step;
      }
      if (st && st->show_events) {
        char line[192];
        cli_format_event(&evs[i], line, sizeof(line));
        uedit_println(ctx, line);
      }
    }
    if (skred_control_response_enabled()) {
      skred_control_response_poll();
    }
  }
  cli_drain_log(ctx);
  return UEDIT_EV_REDRAW;
}

typedef struct {
  const char *name;
  const char *desc;
} cli_host_cmd_t;

static const cli_host_cmd_t s_cli_host_cmds[] = {
  { "-help",    "show host / shell commands" },
  { "-link",    "encode .sk file or snippet to #code= URL + terminal QR" },
  { "-open",    "decode and run a #code= share URL" },
  { "-stage",   "toggle live stage sparkline & step bar [on|off]" },
  { "-events",  "toggle live control-plane event stream" },
  { "-log",     "set CLI log level [quiet|normal|info|debug]" },
  { "-bar",     "toggle bottom status line [on|off]" },
  { "-status",  "display engine & audio telemetry" },
  { "-panic",   "silence all active voices" },
  { "-clear",   "clear terminal screen" },
  { "-restart", "restart audio engine [voices] [bufsize]" },
  { "-stop",    "halt audio output" },
  { "-start",   "resume audio output" },
  { "-als",     "list audio devices" },
  { "-aout",    "select output audio device" },
  { "-ain",     "select input audio device" },
  { "-mls",     "list MIDI ports" },
  { "-min",     "open MIDI input port" },
  { "-mout",    "open MIDI output port" },
  { "-mstatus", "show MIDI status" },
  { "-ls",      "browse disk files [filter]" },
  { "-tray",    "view session staging tray" },
  { "-files",   "view session staging tray" },
  { "-add",     "stage file(s) into tray" },
  { "-del",     "remove file(s) from tray" },
  { "-pick",    "load file into string buffer" },
  { "-zip",     "pack staging tray into .zip" },
  { "-cd",      "change working directory" },
  { "-pwd",     "print working directory" },
  { "-wave",    "dump wavetable base64" },
  { "-quit",    "exit sk3" },
  { NULL,       NULL }
};

/* Returns 1 if cursor is inside an unclosed '[...]' bracketed string. */
static int cli_find_bracket_start(const char *buf, int cur, int *start_out) {
  int open = -1;
  for (int i = 0; i < cur; i++) {
    if (buf[i] == '[') open = i;
    else if (buf[i] == ']') open = -1;
  }
  if (open >= 0) {
    if (start_out) *start_out = open + 1;
    return 1;
  }
  return 0;
}

static int cli_complete_path(const char *prefix, int replace_start, uedit_completions_t *out) {
  char dir_path[512];
  const char *slash = strrchr(prefix, '/');
  const char *bslash = strrchr(prefix, '\\');
  if (bslash && (!slash || bslash > slash)) slash = bslash;
  const char *base = prefix;
  size_t dir_len = 0;
  if (slash) {
    dir_len = (size_t)(slash - prefix + 1);
    if (dir_len >= sizeof(dir_path)) dir_len = sizeof(dir_path) - 1;
    memcpy(dir_path, prefix, dir_len);
    dir_path[dir_len] = '\0';
    base = slash + 1;
  } else {
    snprintf(dir_path, sizeof(dir_path), ".");
  }

  DIR *d = opendir(dir_path[0] ? dir_path : ".");
  if (!d) return 0;
  size_t blen = strlen(base);
  out->replace_start = replace_start;
  out->append_space = 0;

  struct dirent *ent;
  while ((ent = readdir(d)) != NULL && out->count < UEDIT_MAX_COMPLETIONS) {
    const char *name = ent->d_name;
    if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) continue;
    if (blen == 0 && name[0] == '.') continue;
    if (blen > 0 && strncmp(name, base, blen) != 0) continue;

    char full[640];
    if (slash) snprintf(full, sizeof(full), "%.*s%s", (int)dir_len, prefix, name);
    else snprintf(full, sizeof(full), "%s", name);

    struct stat st;
    int is_dir = (stat(full, &st) == 0 && S_ISDIR(st.st_mode));
    char cand[128];
    if (is_dir) snprintf(cand, sizeof(cand), "%s/", full);
    else snprintf(cand, sizeof(cand), "%s]", full);
    uedit_completions_add(out, cand, is_dir ? "dir" : "file");
  }
  closedir(d);
  return out->count;
}

typedef struct {
  uedit_completions_t *comp;
} cli_comp_sink_t;

static int cli_cmd_comp_cb(const char *name, const char *summary, int is_alias, void *user) {
  (void)is_alias;
  cli_comp_sink_t *sink = (cli_comp_sink_t *)user;
  uedit_completions_add(sink->comp, name, summary);
  return sink->comp->count >= UEDIT_MAX_COMPLETIONS ? 1 : 0;
}

typedef struct {
  uedit_completions_t *comp;
  const char *prefix;
  size_t plen;
} cli_const_sink_t;

static int cli_const_comp_cb(const char *name, double value, void *user) {
  cli_const_sink_t *sink = (cli_const_sink_t *)user;
  if (sink->plen > 0 && strncmp(name, sink->prefix, sink->plen) != 0) return 0;
  char desc[48];
  snprintf(desc, sizeof(desc), "= %g", value);
  uedit_completions_add(sink->comp, name, desc);
  return sink->comp->count >= UEDIT_MAX_COMPLETIONS ? 1 : 0;
}

static int cli_find_token_start(const char *buf, int cur) {
  int s = cur;
  while (s > 0) {
    char ch = buf[s - 1];
    if (ch == ' ' || ch == '\t' || ch == ';' || ch == ',' ||
        ch == '[' || ch == ']' || ch == '(' || ch == ')') break;
    s--;
  }
  return s;
}

static int cli_complete_cb(const char *buf, int cur, uedit_completions_t *out, void *user) {
  (void)user;
  int bstart = 0;
  if (cli_find_bracket_start(buf, cur, &bstart)) {
    char path_prefix[512];
    int plen = cur - bstart;
    if (plen < 0) plen = 0;
    if (plen >= (int)sizeof(path_prefix)) plen = (int)sizeof(path_prefix) - 1;
    memcpy(path_prefix, buf + bstart, (size_t)plen);
    path_prefix[plen] = '\0';
    return cli_complete_path(path_prefix, bstart, out);
  }

  int tstart = cli_find_token_start(buf, cur);
  int tlen = cur - tstart;
  if (tlen <= 0) return 0;

  char tok[128];
  if (tlen >= (int)sizeof(tok)) tlen = (int)sizeof(tok) - 1;
  memcpy(tok, buf + tstart, (size_t)tlen);
  tok[tlen] = '\0';

  out->replace_start = tstart;
  out->append_space = 1;

  if (tok[0] == '-' && tstart == 0) {
    for (int i = 0; s_cli_host_cmds[i].name; i++) {
      if (strncmp(s_cli_host_cmds[i].name, tok, (size_t)tlen) == 0) {
        uedit_completions_add(out, s_cli_host_cmds[i].name, s_cli_host_cmds[i].desc);
      }
    }
    return out->count;
  }

  cli_comp_sink_t sink = { out };
  skode_command_enumerate(tok, cli_cmd_comp_cb, &sink);

  if (isupper((unsigned char)tok[0])) {
    cli_const_sink_t csink = { out, tok, (size_t)tlen };
    skode_const_enumerate(-1, cli_const_comp_cb, &csink);
  }
  return out->count;
}

typedef struct {
  const char *tok;
  size_t tlen;
  char best_name[128];
  char best_desc[128];
  int best_score;
} cli_hint_pick_t;

static int cli_hint_cmd_cb(const char *name, const char *summary, int is_alias, void *user) {
  cli_hint_pick_t *p = (cli_hint_pick_t *)user;
  size_t nlen = strlen(name);
  if (nlen <= p->tlen) return 0;
  /* Prefer concise readable names; boost namespace/verb once '/' is typed */
  int score = 60 - (int)nlen * 3;
  int tok_has_slash = (strchr(p->tok, '/') != NULL);
  int name_has_slash = (strchr(name, '/') != NULL);
  if (!is_alias) score += 6;
  if (tok_has_slash && name_has_slash) score += 15;
  else if (!tok_has_slash && name_has_slash) score -= 8;
  if (strchr(name, '_')) score -= 12;
  if (!p->best_name[0] || score > p->best_score) {
    p->best_score = score;
    snprintf(p->best_name, sizeof(p->best_name), "%s", name);
    snprintf(p->best_desc, sizeof(p->best_desc), "%s", summary ? summary : "");
  }
  return 0;
}

static int cli_hint_const_cb(const char *name, double value, void *user) {
  cli_hint_pick_t *p = (cli_hint_pick_t *)user;
  size_t nlen = strlen(name);
  if (nlen <= p->tlen || strncmp(name, p->tok, p->tlen) != 0) return 0;
  int score = 40 - (int)nlen;
  if (!p->best_name[0] || score > p->best_score) {
    p->best_score = score;
    snprintf(p->best_name, sizeof(p->best_name), "%s", name);
    snprintf(p->best_desc, sizeof(p->best_desc), "= %g", value);
  }
  return 0;
}

static int cli_hint_cb(const char *buf, int cur,
                       char *accept_out, size_t accept_cap,
                       char *desc_out, size_t desc_cap, void *user) {
  (void)user;
  int bstart = 0;
  if (cli_find_bracket_start(buf, cur, &bstart)) {
    char path_prefix[512];
    int plen = cur - bstart;
    if (plen <= 0) return 0;
    if (plen >= (int)sizeof(path_prefix)) plen = (int)sizeof(path_prefix) - 1;
    memcpy(path_prefix, buf + bstart, (size_t)plen);
    path_prefix[plen] = '\0';
    uedit_completions_t comp;
    memset(&comp, 0, sizeof(comp));
    if (cli_complete_path(path_prefix, bstart, &comp) > 0) {
      size_t flen = strlen(comp.items[0].text);
      if ((int)flen > plen) {
        snprintf(accept_out, accept_cap, "%s", comp.items[0].text + plen);
        snprintf(desc_out, desc_cap, "(%s)", comp.items[0].desc);
        return 1;
      }
    }
    return 0;
  }

  /* Trailing space after a command -> show inline command summary without inserting */
  if (cur > 0 && buf[cur - 1] == ' ') {
    int end = cur - 1;
    while (end > 0 && buf[end - 1] == ' ') end--;
    int start = cli_find_token_start(buf, end);
    int wlen = end - start;
    if (wlen > 0 && wlen < 64) {
      char word[64];
      memcpy(word, buf + start, (size_t)wlen);
      word[wlen] = '\0';
      char summary[160];
      if (skode_command_summary(word, summary, sizeof(summary))) {
        accept_out[0] = '\0';
        snprintf(desc_out, desc_cap, "-- %s", summary);
        return 1;
      }
    }
    return 0;
  }

  int tstart = cli_find_token_start(buf, cur);
  int tlen = cur - tstart;
  if (tlen < 2 && !(tlen == 1 && buf[tstart] == '/')) return 0;

  char tok[128];
  if (tlen >= (int)sizeof(tok)) tlen = (int)sizeof(tok) - 1;
  memcpy(tok, buf + tstart, (size_t)tlen);
  tok[tlen] = '\0';

  if (tok[0] == '-' && tstart == 0) {
    for (int i = 0; s_cli_host_cmds[i].name; i++) {
      if (strncmp(s_cli_host_cmds[i].name, tok, (size_t)tlen) == 0 &&
          (int)strlen(s_cli_host_cmds[i].name) > tlen) {
        snprintf(accept_out, accept_cap, "%s", s_cli_host_cmds[i].name + tlen);
        snprintf(desc_out, desc_cap, "-- %s", s_cli_host_cmds[i].desc);
        return 1;
      }
    }
    return 0;
  }

  /* If token is already an exact command, show its summary instead of extending */
  char exact_sum[160];
  if (skode_command_summary(tok, exact_sum, sizeof(exact_sum)) && !strchr(tok, '/')) {
    accept_out[0] = '\0';
    snprintf(desc_out, desc_cap, "-- %s", exact_sum);
    return 1;
  }

  cli_hint_pick_t pick;
  memset(&pick, 0, sizeof(pick));
  pick.tok = tok;
  pick.tlen = (size_t)tlen;
  pick.best_score = -9999;

  skode_command_enumerate(tok, cli_hint_cmd_cb, &pick);
  if (isupper((unsigned char)tok[0])) {
    skode_const_enumerate(-1, cli_hint_const_cb, &pick);
  }
  if (pick.best_name[0] && (int)strlen(pick.best_name) > tlen) {
    snprintf(accept_out, accept_cap, "%s", pick.best_name + tlen);
    if (pick.best_desc[0]) snprintf(desc_out, desc_cap, "-- %s", pick.best_desc);
    return 1;
  }
  return 0;
}

static void cli_print_qr(const char *url) {
  if (!url || !url[0]) return;
  uint8_t qrcode[qrcodegen_BUFFER_LEN_MAX];
  uint8_t temp[qrcodegen_BUFFER_LEN_MAX];
  if (!qrcodegen_encodeText(url, temp, qrcode, qrcodegen_Ecc_LOW,
                            qrcodegen_VERSION_MIN, qrcodegen_VERSION_MAX,
                            qrcodegen_Mask_AUTO, true)) {
    printf("# (QR skipped: URL too long for QR code)\n");
    return;
  }
  int sz = qrcodegen_getSize(qrcode);
  int border = 2;
  /* Render two vertical QR rows per terminal line using Unicode half-blocks */
  for (int y = -border; y < sz + border; y += 2) {
    printf("  ");
    for (int x = -border; x < sz + border; x++) {
      int top = (x >= 0 && x < sz && y >= 0 && y < sz) ? qrcodegen_getModule(qrcode, x, y) : 0;
      int bot = (x >= 0 && x < sz && (y + 1) >= 0 && (y + 1) < sz) ? qrcodegen_getModule(qrcode, x, y + 1) : 0;
      if (top && bot)       fputs("\xe2\x96\x88", stdout); /* █ */
      else if (top && !bot) fputs("\xe2\x96\x80", stdout); /* ▀ */
      else if (!top && bot) fputs("\xe2\x96\x84", stdout); /* ▄ */
      else                  putchar(' ');
    }
    putchar('\n');
  }
  fflush(stdout);
}

static int cli_handle_link(const char *arg) {
  while (arg && (*arg == ' ' || *arg == '\t')) arg++;
  char *text = NULL;
  size_t len = 0;
  char source_desc[128] = "history";

  if (arg && arg[0]) {
    FILE *fp = fopen(arg, "rb");
    if (fp) {
      fseek(fp, 0, SEEK_END);
      long sz = ftell(fp);
      fseek(fp, 0, SEEK_SET);
      if (sz > 0 && sz < SKRED_LINK_MAX_DECODED) {
        text = (char *)malloc((size_t)sz + 1);
        if (text) {
          len = fread(text, 1, (size_t)sz, fp);
          text[len] = '\0';
          snprintf(source_desc, sizeof(source_desc), "file %s", arg);
        }
      }
      fclose(fp);
    }
    if (!text) {
      len = strlen(arg);
      text = (char *)malloc(len + 1);
      if (text) {
        memcpy(text, arg, len + 1);
        snprintf(source_desc, sizeof(source_desc), "snippet");
      }
    }
  } else {
    /* Collect recent non-host Skode lines from uedit history */
    size_t cap = 4096;
    text = (char *)malloc(cap);
    if (text) {
      text[0] = '\0';
      int take = uedit_h_cnt > 24 ? 24 : uedit_h_cnt;
      int oldest = (uedit_h_head - take + uedit_h_max) % uedit_h_max;
      for (int i = 0; i < take; i++) {
        const char *h = uedit_hist[(oldest + i) % uedit_h_max];
        if (!h || !h[0] || h[0] == '-' || h[0] == '.') continue;
        size_t hl = strlen(h);
        if (len + hl + 2 >= cap) break;
        memcpy(text + len, h, hl);
        len += hl;
        text[len++] = '\n';
      }
      text[len] = '\0';
    }
  }

  if (!text || len == 0) {
    free(text);
    printf("# usage: -link <file.sk | skode snippet> (or run some commands first)\n");
    return 0;
  }

  char url[16384];
  if (skred_link_encode(text, len, SKRED_WEB_BASE_URL, url, sizeof(url)) != 0) {
    free(text);
    printf("# error: failed to encode #code= link\n");
    return 0;
  }
  printf("# share link (%s, %zu -> %zu chars):\n%s\n", source_desc, len, strlen(url), url);
  cli_print_qr(url);
  free(text);
  return 0;
}

static int run_command(const char *line);

static int cli_handle_open_link(const char *arg) {
  while (arg && (*arg == ' ' || *arg == '\t')) arg++;
  if (!arg || !arg[0]) {
    printf("# usage: -open <https://...#code=... | #code=...>\n");
    return 0;
  }
  char *script = NULL;
  size_t slen = 0;
  if (skred_link_decode(arg, &script, &slen) != 0 || !script) {
    printf("# error: invalid or corrupt #code= link\n");
    return 0;
  }
  printf("# opened #code= link (%zu bytes)\n", slen);
  char *p = script;
  while (*p) {
    char *nl = strchr(p, '\n');
    if (nl) *nl = '\0';
    size_t ll = strlen(p);
    while (ll > 0 && (p[ll - 1] == '\r' || p[ll - 1] == ' ' || p[ll - 1] == '\t')) p[--ll] = '\0';
    char *s = p;
    while (*s == ' ' || *s == '\t') s++;
    if (*s && *s != '#') {
      run_command(s);
    }
    if (!nl) break;
    p = nl + 1;
  }
  free(script);
  return 0;
}

static int run_command(const char *line) {
  if (strncmp(line, "-wave", 5) == 0) {
    return handle_wave_command(line);
  }
  if (strcmp(line, "-link") == 0 || strncmp(line, "-link ", 6) == 0) {
    return cli_handle_link(line[5] == ' ' ? line + 6 : "");
  }
  if (strcmp(line, "-open") == 0 || strncmp(line, "-open ", 6) == 0) {
    return cli_handle_open_link(line[5] == ' ' ? line + 6 : "");
  }
  if (strcmp(line, "-stage") == 0 || strncmp(line, "-stage ", 7) == 0) {
    const char *arg = (line[6] == ' ') ? line + 7 : "";
    while (*arg == ' ') arg++;
    if (!*arg) {
      s_cli_repl.stage_mode = !s_cli_repl.stage_mode;
    } else if (strcmp(arg, "1") == 0 || strcasecmp(arg, "on") == 0) {
      s_cli_repl.stage_mode = 1;
    } else if (strcmp(arg, "0") == 0 || strcasecmp(arg, "off") == 0) {
      s_cli_repl.stage_mode = 0;
    } else {
      printf("# usage: -stage [on|off|1|0]\n");
      return 0;
    }
    if (s_cli_repl.stage_mode) s_cli_repl.show_status = 1;
    printf("# CLI stage status bar: %s\n", s_cli_repl.stage_mode ? "ON" : "OFF");
    return 0;
  }
  if (strcmp(line, "-events") == 0 || strncmp(line, "-events ", 8) == 0) {
    const char *arg = (line[7] == ' ') ? line + 8 : "";
    while (*arg == ' ') arg++;
    if (!*arg) {
      s_cli_repl.show_events = !s_cli_repl.show_events;
    } else if (strcmp(arg, "1") == 0 || strcasecmp(arg, "on") == 0) {
      s_cli_repl.show_events = 1;
    } else if (strcmp(arg, "0") == 0 || strcasecmp(arg, "off") == 0) {
      s_cli_repl.show_events = 0;
    } else {
      printf("# usage: -events [on|off|1|0]\n");
      return 0;
    }
    printf("# CLI control-plane event logging: %s\n", s_cli_repl.show_events ? "ON" : "OFF");
    return 0;
  }
  if (strcmp(line, "-log") == 0 || strncmp(line, "-log ", 5) == 0) {
    const char *arg = (line[4] == ' ') ? line + 5 : "";
    while (*arg == ' ') arg++;
    if (!*arg) {
      printf("# CLI log level: %s (options: quiet, normal, info, debug)\n",
             cli_log_level_name(s_cli_log_level));
      return 0;
    } else if (strcasecmp(arg, "quiet") == 0 || strcmp(arg, "0") == 0) {
      s_cli_log_level = 0;
    } else if (strcasecmp(arg, "normal") == 0 || strcmp(arg, "1") == 0) {
      s_cli_log_level = 1;
    } else if (strcasecmp(arg, "info") == 0 || strcmp(arg, "2") == 0) {
      s_cli_log_level = 2;
    } else if (strcasecmp(arg, "debug") == 0 || strcmp(arg, "3") == 0) {
      s_cli_log_level = 3;
    } else {
      printf("# usage: -log [quiet|normal|info|debug]\n");
      return 0;
    }
    printf("# CLI log level: %s\n", cli_log_level_name(s_cli_log_level));
    return 0;
  }
  if (strcmp(line, "-bar") == 0 || strncmp(line, "-bar ", 5) == 0) {
    const char *arg = (line[4] == ' ') ? line + 5 : "";
    while (*arg == ' ') arg++;
    if (!*arg) {
      s_cli_repl.show_status = !s_cli_repl.show_status;
    } else if (strcmp(arg, "1") == 0 || strcasecmp(arg, "on") == 0) {
      s_cli_repl.show_status = 1;
    } else if (strcmp(arg, "0") == 0 || strcasecmp(arg, "off") == 0) {
      s_cli_repl.show_status = 0;
    } else {
      printf("# usage: -bar [on|off|1|0]\n");
      return 0;
    }
    printf("# CLI status bar: %s\n", s_cli_repl.show_status ? "ON" : "OFF");
    return 0;
  }

  skred_host_env_t env = {0};
  env.print = cli_host_print;
  env.clear = cli_host_clear;
  env.quit = cli_host_quit;
  if (skred_host_execute(line, &env)) {
    return 0;
  }

  char buf[8192];
  snprintf(buf, sizeof(buf), "%s", line);
  int r = skred_command(buf);
  cli_drain_log(NULL);
  if (r > 0) printf("r = %d\n", r);
  return r;
}

int main(int argc, char **argv) {
  int use_editor = 1;
  unsigned int voice_count = 256;
  unsigned int requested_frames = 128;
  int udp_port = 0; // Default off
  int events_port = 0; // Default off
  int http_port = 0; // Default off (0 = disable TCP/HTTP/WS)
  int output_device = -1;
  int input_device = -1;
  const char *file_to_load = NULL;
  const char *cmd_to_run = NULL;
  double quit_silence_sec = 0.0;
  double quit_silence_db = -60.0;

  for (int i = 1; i < argc; i++) {
    if (argv[i][0] == '-') {
      if (strcmp(argv[i], "-n") == 0) {
        use_editor = 0;
      } else if (strcmp(argv[i], "-l") == 0) {
        skred_enumerate_devices(0);
        skred_enumerate_devices(1);
        printf("# Output Devices\n");
        for (int d = 0; d < skred_devices(0); d++) printf("%d %s\n", skred_device_idx(0, d), skred_device_str(0, d));
        printf("# Input Devices\n");
        for (int d = 0; d < skred_devices(1); d++) printf("%d %s\n", skred_device_idx(1, d), skred_device_str(1, d));
        exit(0);
      } else if (strcmp(argv[i], "--link") == 0) {
        if (i + 1 < argc) {
          cli_handle_link(argv[++i]);
          exit(0);
        } else {
          usage();
        }
      } else if (strcmp(argv[i], "--export-skb") == 0) {
        if (i + 2 < argc) {
          const char *in_sk = argv[++i];
          const char *out_skb = argv[++i];
          if (skred_start_headless(256, 48000) != 0) {
            fprintf(stderr, "Failed to initialize headless engine for --export-skb\n");
            exit(1);
          }
          char cmd[1200];
          snprintf(cmd, sizeof(cmd), "[%s] /ls", in_sk);
          skred_command(cmd);
          int bytes = skred_bundle_export_file(out_skb, -1);
          skred_stop();
          if (bytes <= 0) {
            fprintf(stderr, "Failed to export SKB1 bundle [%s]\n", out_skb);
            exit(1);
          }
          printf("# Exported SKB1 bundle [%s] (%d bytes)\n", out_skb, bytes);
          exit(0);
        } else {
          usage();
        }
      } else if (strcmp(argv[i], "--inspect-skb") == 0) {
        if (i + 1 < argc) {
          const char *in_skb = argv[++i];
          if (skred_bundle_dump_file(in_skb, stdout) != 0) {
            fprintf(stderr, "Failed to inspect SKB bundle [%s]\n", in_skb);
            exit(1);
          }
          exit(0);
        } else {
          usage();
        }
      } else if (strcmp(argv[i], "--decompile-skb") == 0) {
        if (i + 1 < argc) {
          const char *in_skb = argv[++i];
          const char *wave_dir = NULL;
          if (i + 2 < argc && strcmp(argv[i + 1], "--wave-dir") == 0) {
            wave_dir = argv[i + 2];
            i += 2;
          }
          if (skred_bundle_decompile_file(in_skb, stdout, wave_dir) != 0) {
            fprintf(stderr, "Failed to decompile SKB bundle [%s]\n", in_skb);
            exit(1);
          }
          exit(0);
        } else {
          usage();
        }
      } else if (strcmp(argv[i], "--inspect-bop") == 0) {
        if (i + 1 < argc) {
          const char *arg = argv[++i];
          FILE *bf = fopen(arg, "rb");
          if (bf) {
            fseek(bf, 0, SEEK_END);
            long bsz = ftell(bf);
            fseek(bf, 0, SEEK_SET);
            if (bsz > 0 && bsz <= 1048576L) {
              uint8_t *bbuf = (uint8_t *)malloc((size_t)bsz);
              if (bbuf && fread(bbuf, 1, (size_t)bsz, bf) == (size_t)bsz) {
                skred_bop_dump(bbuf, (size_t)bsz, stdout);
              }
              free(bbuf);
            }
            fclose(bf);
            exit(0);
          }
          size_t slen = strlen(arg);
          uint8_t *hbuf = (uint8_t *)malloc(slen / 2 + 1);
          size_t hlen = 0;
          int hi = -1;
          for (size_t k = 0; k < slen; k++) {
            char ch = arg[k];
            int v = -1;
            if (ch >= '0' && ch <= '9') v = ch - '0';
            else if (ch >= 'a' && ch <= 'f') v = 10 + (ch - 'a');
            else if (ch >= 'A' && ch <= 'F') v = 10 + (ch - 'A');
            else continue;
            if (hi < 0) hi = v;
            else { hbuf[hlen++] = (uint8_t)((hi << 4) | v); hi = -1; }
          }
          skred_bop_dump(hbuf, hlen, stdout);
          free(hbuf);
          exit(0);
        } else {
          usage();
        }
      } else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
        usage();
      } else if (strcmp(argv[i], "-c") == 0) {
        if (i + 1 < argc) {
          cmd_to_run = argv[++i];
        } else {
          usage();
        }
      } else if (strncmp(argv[i], "-c", 2) == 0 && argv[i][2] != '\0') {
        cmd_to_run = argv[i] + 2;
      } else if (strcmp(argv[i], "-v") == 0) {
        if (i + 1 < argc) voice_count = (unsigned int)atoi(argv[++i]);
        else usage();
      } else if (strncmp(argv[i], "-v", 2) == 0 && argv[i][2] != '\0') {
        voice_count = (unsigned int)atoi(&argv[i][2]);
      } else if (strcmp(argv[i], "-r") == 0) {
        if (i + 1 < argc) requested_frames = (unsigned int)atoi(argv[++i]);
        else usage();
      } else if (strncmp(argv[i], "-r", 2) == 0 && argv[i][2] != '\0') {
        requested_frames = (unsigned int)atoi(&argv[i][2]);
      } else if (strcmp(argv[i], "-p") == 0) {
        if (i + 1 < argc) udp_port = (int)strtol(argv[++i], NULL, 0);
        else usage();
      } else if (strncmp(argv[i], "-p", 2) == 0 && argv[i][2] != '\0') {
        udp_port = (int)strtol(&argv[i][2], NULL, 0);
      } else if (strcmp(argv[i], "-e") == 0) {
        if (i + 1 < argc) events_port = (int)strtol(argv[++i], NULL, 0);
        else usage();
      } else if (strncmp(argv[i], "-e", 2) == 0 && argv[i][2] != '\0') {
        events_port = (int)strtol(&argv[i][2], NULL, 0);
      } else if (strcmp(argv[i], "-T") == 0 || strcmp(argv[i], "--tcp") == 0 ||
                 strcmp(argv[i], "-H") == 0 || strcmp(argv[i], "--http") == 0) {
        if (i + 1 < argc) http_port = (int)strtol(argv[++i], NULL, 0);
        else usage();
      } else if ((strncmp(argv[i], "-T", 2) == 0 && argv[i][2] != '\0') ||
                 (strncmp(argv[i], "-H", 2) == 0 && argv[i][2] != '\0')) {
        http_port = (int)strtol(&argv[i][2], NULL, 0);
      } else if (strcmp(argv[i], "-i") == 0) {
        skred_enumerate_devices(1);
        if (i + 1 < argc) input_device = atoi(argv[++i]);
        else usage();
      } else if (strncmp(argv[i], "-i", 2) == 0 && argv[i][2] != '\0') {
        skred_enumerate_devices(1);
        input_device = atoi(&argv[i][2]);
      } else if (strcmp(argv[i], "-o") == 0) {
        skred_enumerate_devices(0);
        if (i + 1 < argc) output_device = atoi(argv[++i]);
        else usage();
      } else if (strncmp(argv[i], "-o", 2) == 0 && argv[i][2] != '\0') {
        skred_enumerate_devices(0);
        output_device = atoi(&argv[i][2]);
      } else if (strcmp(argv[i], "-Q") == 0 || strcmp(argv[i], "--quit-silence") == 0 ||
                 (strncmp(argv[i], "-Q", 2) == 0 && argv[i][2] != '\0')) {
        const char *spec = NULL;
        if (strncmp(argv[i], "-Q", 2) == 0 && argv[i][2] != '\0') {
          spec = &argv[i][2];
        } else if (i + 1 < argc) {
          spec = argv[++i];
        } else {
          usage();
        }
        char *end = NULL;
        quit_silence_sec = strtod(spec, &end);
        if (end == spec || quit_silence_sec <= 0.0) usage();
        if (*end == ',') {
          quit_silence_db = strtod(end + 1, &end);
        }
        use_editor = 0;
      } else {
        usage();
      }
    } else {
      if (!file_to_load) {
        file_to_load = argv[i];
      } else {
        usage();
      }
    }
  }

  int file_is_link = (file_to_load && skred_link_extract_payload(file_to_load, NULL, NULL));
  if (file_to_load && !file_is_link) {
    FILE *f = fopen(file_to_load, "rb");
    if (!f) {
      fprintf(stderr, "sk3: error: cannot open '%s'\n", file_to_load);
      return 1;
    }
    fclose(f);
  }

  if (!use_editor) {
    // Force line buffering: buffers are flushed at every '\n'
    setvbuf(stdin,  NULL, _IOLBF, 0);
    setvbuf(stdout, NULL, _IOLBF, 0);
  }

  skred_host_staging_init();
  atexit(skred_host_staging_cleanup);

  printf("# sk3 v%s with %s\n", skred_version(), skred_features());

  skred_set_audio_device(output_device, input_device);

  if (skred_start(requested_frames, voice_count, udp_port) != 0) {
    return 1;
  }

  synth_master_limiter_set(1, -1.0f);

  if (quit_silence_sec > 0.0) {
    skred_set_quit_on_silence(quit_silence_sec, quit_silence_db);
  }

  if (udp_port > 0) {
    int up = skred_udp_info();
    if (up > 0) {
      printf("# sk3 UDP server listening on port %d (Opcode dispatch & datagrams)\n", up);
    } else {
      printf("# sk3 UDP server FAILED on port %d (already in use or permission denied)\n", udp_port);
    }
  }

  if (events_port > 0) {
    skred_udp_events_start(events_port);
  }

  if (http_port > 0) {
    int hp = skred_http_start(http_port);
    if (hp > 0) {
      printf("# sk3 TCP server listening on port %d (Raw TCP, HTTP/1.1, WebSocket)\n", hp);
    } else {
      printf("# sk3 TCP server FAILED on port %d (already in use or permission denied)\n", http_port);
    }
  }

  skred_logger(1);

  if (file_to_load) {
    if (file_is_link) {
      cli_handle_open_link(file_to_load);
    } else if (is_skb_file(file_to_load)) {
      if (skred_bundle_load_file(file_to_load) == 0) {
        printf("# Loaded SKB bundle [%s]\n", file_to_load);
      } else {
        fprintf(stderr, "sk3: error: failed to load SKB bundle '%s'\n", file_to_load);
      }
    } else {
      char load_cmd[4096];
      if (is_zip_file(file_to_load)) {
        snprintf(load_cmd, sizeof(load_cmd), "[%s] %%z", file_to_load);
      } else {
        snprintf(load_cmd, sizeof(load_cmd), "[%s] /ls", file_to_load);
      }
      run_command(load_cmd);
    }
  }

  if (cmd_to_run) {
    run_command(cmd_to_run);
  }

  if (use_editor) {
    uedit_load_history(HISTORY_FILE);
  }

  if (quit_silence_sec > 0.0) {
    while (!skred_silence_triggered()) {
      sk_sleep(20);
    }
  } else {
    uedit_opts_t uopts;
    uedit_opts_init(&uopts, "# ");
    uopts.status_cb = cli_status_cb;
    uopts.event_fd = skred_control_event_wait_fd();
    uopts.event_handle = skred_control_event_wait_handle();
    uopts.on_event = cli_on_event;
    uopts.hint_cb = cli_hint_cb;
    uopts.complete_cb = cli_complete_cb;
    uopts.history_hints = 1;
    uopts.user = &s_cli_repl;

    while (1) {
      char line[8192];
      char *out = NULL;
      if (use_editor) {
        int r = uedit_read(&uopts, line, sizeof(line) - 1);
        if (r == 0) continue;
        if (r < 0) break;
        out = line;
      } else {
        out = fgets(line, (int)sizeof(line) - 1, stdin);
        if (out == NULL) break;
        if (strlen(line) == 0) continue;
      }
      if (strlen(out) == 0) continue;
      int r = run_command(out);
      if (r == 0) continue;
      if (r < 0) break;
    }
  }

  skred_control_dispatch_stop();
  skred_udp_events_stop();
  skred_stop();

  if (use_editor) {
    uedit_save_history(HISTORY_FILE);
  }

  return 0;
}
