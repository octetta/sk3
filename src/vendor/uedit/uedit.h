#ifndef UEDIT_H
#define UEDIT_H

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
    #include <windows.h>
    #include <conio.h>
#else
    #include <errno.h>
    #include <signal.h>
    #include <sys/ioctl.h>
    #include <sys/select.h>
    #include <termios.h>
    #include <unistd.h>
#endif

#define UEDIT_MAX_LINE 8192
#define UEDIT_MAX_COMPLETIONS 64
#define CTRL_KEY(k) ((k) & 0x1f)
#define UEDIT_EVENT (-2)
#define UEDIT_KEY_LEFT (-10)
#define UEDIT_KEY_RIGHT (-11)
#define UEDIT_KEY_UP (-12)
#define UEDIT_KEY_DOWN (-13)
#define UEDIT_KEY_HOME (-14)
#define UEDIT_KEY_END (-15)
#define UEDIT_KEY_DEL (-16)
#define UEDIT_KEY_WORD_LEFT (-17)
#define UEDIT_KEY_WORD_RIGHT (-18)
#define UEDIT_KEY_RESIZE (-19)

#if defined(__GNUC__) || defined(__clang__)
#define UEDIT_UNUSED __attribute__((unused))
#else
#define UEDIT_UNUSED
#endif

#ifdef _WIN32
static int uedit_getch(void) {
    int ch = _getch();
    if (ch == 0 || ch == 224) {
        ch = _getch();
        switch (ch) {
            case 75:  return UEDIT_KEY_LEFT;
            case 77:  return UEDIT_KEY_RIGHT;
            case 72:  return UEDIT_KEY_UP;
            case 80:  return UEDIT_KEY_DOWN;
            case 71:  return UEDIT_KEY_HOME;
            case 79:  return UEDIT_KEY_END;
            case 83:  return UEDIT_KEY_DEL;
            case 115: return UEDIT_KEY_WORD_LEFT;
            case 116: return UEDIT_KEY_WORD_RIGHT;
            default:  return EOF;
        }
    }
    return ch;
}
#else
static int uedit_getch(void) {
    unsigned char ch;
    ssize_t n = read(STDIN_FILENO, &ch, 1);
    return n == 1 ? (int)ch : EOF;
}
#endif
#define GETCH() uedit_getch()

typedef void (*uedit_event_cb)(void *user);

typedef enum {
    UEDIT_EV_NONE   = 0, /* handled silently, no redraw unless output printed */
    UEDIT_EV_REDRAW = 1, /* redraw prompt / right-prompt / active line */
    UEDIT_EV_SUBMIT = 2, /* submit current buffer immediately */
    UEDIT_EV_CANCEL = 3  /* abort uedit_read with -1 */
} uedit_event_action_t;

typedef struct uedit_ctx {
    char *buf;
    int  *len;
    int  *cur;
    int   max_line;
    int   line_cleared;
    int   has_status_line;
} uedit_ctx_t;

typedef struct {
    char text[128];
    char desc[96];
} uedit_completion_t;

typedef struct {
    uedit_completion_t items[UEDIT_MAX_COMPLETIONS];
    int count;
    int replace_start; /* byte offset in buf where current token starts */
    int append_space;  /* 1 = append trailing space on unique match */
} uedit_completions_t;

typedef uedit_event_action_t (*uedit_event_ex_cb)(uedit_ctx_t *ctx, void *user);
typedef void (*uedit_prompt_cb)(char *out, size_t cap, void *user);
typedef int  (*uedit_hint_cb)(const char *buf, int cur,
                              char *accept_out, size_t accept_cap,
                              char *desc_out, size_t desc_cap, void *user);
typedef int  (*uedit_complete_cb)(const char *buf, int cur,
                                  uedit_completions_t *out, void *user);

typedef struct {
    const char       *prompt;        /* static left prompt (default "# ") */
    uedit_prompt_cb   prompt_cb;     /* optional dynamic left prompt */
    uedit_prompt_cb   rprompt_cb;    /* optional dim right-aligned status */
    uedit_prompt_cb   status_cb;     /* optional 1-line status bar below prompt */
    int               event_fd;      /* POSIX selectable fd, or -1 */
    void             *event_handle;  /* Windows waitable HANDLE, or NULL */
    uedit_event_ex_cb on_event;      /* optional async event callback */
    uedit_hint_cb     hint_cb;       /* optional inline ghost hint callback */
    uedit_complete_cb complete_cb;   /* optional Tab completion callback */
    int               history_hints; /* 1 = fallback to matching history ghost */
    void             *user;          /* opaque pointer passed to callbacks */
} uedit_opts_t;

static UEDIT_UNUSED void uedit_opts_init(uedit_opts_t *opts, const char *prompt) {
    if (!opts) return;
    memset(opts, 0, sizeof(*opts));
    opts->prompt = prompt ? prompt : "# ";
    opts->event_fd = -1;
    opts->history_hints = 1;
}

static UEDIT_UNUSED int uedit_completions_add(uedit_completions_t *c,
        const char *text, const char *desc) {
    if (!c || !text || !text[0] || c->count >= UEDIT_MAX_COMPLETIONS) return 0;
    for (int i = 0; i < c->count; i++) {
        if (strcmp(c->items[i].text, text) == 0) return 0;
    }
    uedit_completion_t *it = &c->items[c->count++];
    snprintf(it->text, sizeof(it->text), "%s", text);
    if (desc && desc[0]) snprintf(it->desc, sizeof(it->desc), "%s", desc);
    else it->desc[0] = '\0';
    return 1;
}

/* Safely prints a line above the active edit prompt (for use inside on_event). */
static UEDIT_UNUSED void uedit_println(uedit_ctx_t *ctx, const char *text) {
    if (!text) return;
    if (ctx && !ctx->line_cleared) {
        if (ctx->has_status_line) {
            printf("\r\033[K\n\r\033[K\033[1A\r");
        } else {
            printf("\r\033[K");
        }
        ctx->line_cleared = 1;
    }
    size_t n = strlen(text);
    if (n > 0) {
        fwrite(text, 1, n, stdout);
        if (text[n - 1] != '\n') putchar('\n');
    } else {
        putchar('\n');
    }
    fflush(stdout);
}

/* History State */
static char **uedit_hist = NULL;
static int uedit_h_max = 100;
static int uedit_h_cnt = 0;
static int uedit_h_head = 0;
static char uedit_h_tmp[UEDIT_MAX_LINE] = {0}; /* Saves current line during browsing */

#ifndef _WIN32
static struct termios uedit_orig_termios;
static int uedit_raw_enabled = 0;
static int uedit_atexit_registered = 0;
static volatile sig_atomic_t uedit_resized = 0;
#if defined(SIGWINCH) && (defined(_POSIX_C_SOURCE) || defined(_GNU_SOURCE) || defined(_DEFAULT_SOURCE) || defined(__APPLE__) || defined(__FreeBSD__))
#define UEDIT_USE_SIGACTION 1
static struct sigaction uedit_orig_winch;
#elif defined(SIGWINCH)
static void (*uedit_orig_winch)(int) = SIG_DFL;
#endif
static int uedit_winch_installed = 0;

static void uedit_winch_handler(int sig) {
    (void)sig;
    uedit_resized = 1;
}

static void uedit_disable_raw_mode(void) {
    if (!uedit_raw_enabled) return;
#ifdef SIGWINCH
    if (uedit_winch_installed) {
#ifdef UEDIT_USE_SIGACTION
        sigaction(SIGWINCH, &uedit_orig_winch, NULL);
#else
        signal(SIGWINCH, uedit_orig_winch);
#endif
        uedit_winch_installed = 0;
    }
#endif
    printf("\033[?2004l"); fflush(stdout);
    tcsetattr(STDIN_FILENO, TCSANOW, &uedit_orig_termios);
    uedit_raw_enabled = 0;
}
static int uedit_enable_raw_mode(void) {
    if (!isatty(STDIN_FILENO)) return -1;
    if (tcgetattr(STDIN_FILENO, &uedit_orig_termios) != 0) return -1;
    if (!uedit_atexit_registered) {
        atexit(uedit_disable_raw_mode);
        uedit_atexit_registered = 1;
    }
    struct termios raw = uedit_orig_termios;
    raw.c_lflag &= ~(ECHO | ICANON);
    raw.c_cc[VMIN] = 1;
    raw.c_cc[VTIME] = 0;
    if (tcsetattr(STDIN_FILENO, TCSANOW, &raw) != 0) return -1;
#ifdef SIGWINCH
    if (!uedit_winch_installed) {
#ifdef UEDIT_USE_SIGACTION
        struct sigaction sa;
        memset(&sa, 0, sizeof(sa));
        sa.sa_handler = uedit_winch_handler;
        sigemptyset(&sa.sa_mask);
        sa.sa_flags = 0; /* no SA_RESTART so select/read wakes immediately on resize */
        if (sigaction(SIGWINCH, &sa, &uedit_orig_winch) == 0) {
            uedit_winch_installed = 1;
        }
#else
        uedit_orig_winch = signal(SIGWINCH, uedit_winch_handler);
        uedit_winch_installed = 1;
#endif
    }
#endif
    uedit_resized = 0;
    printf("\033[?2004h"); fflush(stdout);
    uedit_raw_enabled = 1;
    return 0;
}
#else
static DWORD uedit_orig_in_mode, uedit_orig_out_mode;
static int uedit_raw_enabled = 0;
static int uedit_atexit_registered = 0;
static void uedit_disable_raw_mode(void) {
    if (!uedit_raw_enabled) return;
    printf("\033[?2004l"); fflush(stdout);
    SetConsoleMode(GetStdHandle(STD_INPUT_HANDLE),  uedit_orig_in_mode);
    SetConsoleMode(GetStdHandle(STD_OUTPUT_HANDLE), uedit_orig_out_mode);
    uedit_raw_enabled = 0;
}
static int uedit_enable_raw_mode(void) {
    HANDLE hIn = GetStdHandle(STD_INPUT_HANDLE), hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    if (hIn == INVALID_HANDLE_VALUE || hOut == INVALID_HANDLE_VALUE) return -1;
    if (!GetConsoleMode(hIn, &uedit_orig_in_mode) ||
        !GetConsoleMode(hOut, &uedit_orig_out_mode)) return -1;
    if (!uedit_atexit_registered) {
        atexit(uedit_disable_raw_mode);
        uedit_atexit_registered = 1;
    }
    SetConsoleMode(hIn, uedit_orig_in_mode & ~(ENABLE_ECHO_INPUT | ENABLE_LINE_INPUT));
    SetConsoleMode(hOut, uedit_orig_out_mode | 0x0004);
    printf("\033[?2004h"); fflush(stdout);
    uedit_raw_enabled = 1;
    return 0;
}
#endif

/* Sets history size. If called after init, it clears existing history. */
static void uedit_config_history(int n) {
    if (uedit_hist) {
        for (int i = 0; i < uedit_h_max; i++) free(uedit_hist[i]);
        free(uedit_hist);
    }
    uedit_h_max = n;
    uedit_hist = (char **)calloc((size_t)uedit_h_max, sizeof(char *));
    uedit_h_cnt = uedit_h_head = 0;
}

static void uedit_add_history(const char *line) {
    if (!uedit_hist) uedit_config_history(uedit_h_max);
    if (!line || !line[0]) return;
    /* Avoid duplicates at the end of history */
    int last = (uedit_h_head + uedit_h_max - 1) % uedit_h_max;
    if (uedit_h_cnt > 0 && strcmp(uedit_hist[last], line) == 0) return;

    if (!uedit_hist[uedit_h_head]) uedit_hist[uedit_h_head] = (char *)malloc(UEDIT_MAX_LINE);
    if (!uedit_hist[uedit_h_head]) return;
    strncpy(uedit_hist[uedit_h_head], line, UEDIT_MAX_LINE - 1);
    uedit_hist[uedit_h_head][UEDIT_MAX_LINE - 1] = '\0';
    uedit_h_head = (uedit_h_head + 1) % uedit_h_max;
    if (uedit_h_cnt < uedit_h_max) uedit_h_cnt++;
}

static int uedit_find_history_hint(const char *buf, int len, char *out, size_t cap) {
    if (!out || cap == 0 || !uedit_hist || uedit_h_cnt <= 0 || len <= 0) return 0;
    out[0] = '\0';
    for (int i = 0; i < uedit_h_cnt; i++) {
        int pos = (uedit_h_head - 1 - i + uedit_h_max) % uedit_h_max;
        const char *h = uedit_hist[pos];
        if (!h) continue;
        if (strncmp(h, buf, (size_t)len) == 0 && h[len] != '\0' && strchr(h, '\n') == NULL) {
            snprintf(out, cap, "%s", h + len);
            return 1;
        }
    }
    return 0;
}

static void uedit_cursor_visible(int visible) {
#ifdef _WIN32
    HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    CONSOLE_CURSOR_INFO info;
    if (hOut != INVALID_HANDLE_VALUE && GetConsoleCursorInfo(hOut, &info)) {
        info.bVisible = visible ? TRUE : FALSE;
        SetConsoleCursorInfo(hOut, &info);
        return;
    }
#endif
    printf("%s", visible ? "\033[?25h" : "\033[?25l");
}

static int uedit_term_width(void) {
#ifdef _WIN32
    CONSOLE_SCREEN_BUFFER_INFO csbi;
    if (GetConsoleScreenBufferInfo(GetStdHandle(STD_OUTPUT_HANDLE), &csbi))
        return csbi.dwSize.X;
    return 80;
#else
    struct winsize ws;
    if (ioctl(STDIN_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0)
        return ws.ws_col;
    return 80;
#endif
}

static void uedit_resolve_hint(const uedit_opts_t *opts, const char *buf, int len, int cur,
        char *accept_out, size_t accept_cap, char *desc_out, size_t desc_cap) {
    accept_out[0] = '\0';
    desc_out[0] = '\0';
    if (!opts || cur != len || len <= 0) return;
    if (opts->hint_cb) {
        if (opts->hint_cb(buf, cur, accept_out, accept_cap, desc_out, desc_cap, opts->user)) {
            if (accept_out[0] || desc_out[0]) return;
        }
    }
    if (opts->history_hints) {
        uedit_find_history_hint(buf, len, accept_out, accept_cap);
    }
}

/* Renders a width-limited, horizontally-scrolled window of buf centered
 * around the cursor, with optional dim inline ghost hint, right-aligned status,
 * and optional 1-line bottom status bar. */
static void uedit_refresh_line_ex(const uedit_opts_t *opts, const char *buf, int cur, int show_decor) {
    char lprompt[128];
    char rprompt[128];
    lprompt[0] = '\0';
    rprompt[0] = '\0';

    if (opts && opts->prompt_cb) {
        opts->prompt_cb(lprompt, sizeof(lprompt), opts->user);
    }
    if (!lprompt[0]) {
        snprintf(lprompt, sizeof(lprompt), "%s", (opts && opts->prompt) ? opts->prompt : "# ");
    }
    if (show_decor && opts && opts->rprompt_cb) {
        opts->rprompt_cb(rprompt, sizeof(rprompt), opts->user);
    }

    int width = uedit_term_width();
    int plen = (int)strlen(lprompt);
    int avail = width - plen - 1; /* leave 1 col margin to avoid edge wrap */
    if (avail < 1) avail = 1;

    int len = (int)strlen(buf);
    int start = 0;
    int show = len;
    int left_ind = 0;
    int right_ind = 0;

    if (len > avail) {
        if (cur < avail) {
            start = 0;
            right_ind = (avail >= 2) ? 1 : 0;
            show = avail - right_ind;
            if (cur > show) {
                /* Cursor sits at avail-1 while right edge is clipped */
                left_ind = (avail >= 3) ? 1 : 0;
                show = avail - left_ind - right_ind;
                if (show < 1) show = 1;
                start = cur - show;
            }
        } else {
            left_ind = (avail >= 3) ? 1 : 0;
            int win = avail - left_ind;
            if (cur < len && win >= 2) {
                right_ind = 1;
                show = win - 1;
                start = cur - show;
            } else {
                right_ind = 0;
                show = win;
                start = len - show;
            }
        }
        if (start < 0) start = 0;
        if (start > len) start = len;
        if (start + show > len) show = len - start;
        if (start == 0) left_ind = 0;
        if (start + show >= len) right_ind = 0;
    }

    char hint_accept[256];
    char hint_desc[256];
    hint_accept[0] = '\0';
    hint_desc[0] = '\0';
    if (show_decor && start == 0 && right_ind == 0 && cur == len && show == len) {
        uedit_resolve_hint(opts, buf, len, cur,
                hint_accept, sizeof(hint_accept), hint_desc, sizeof(hint_desc));
    }

    int rlen = (int)strlen(rprompt);
    int left_used = plen + left_ind + show + right_ind;
    int show_rprompt = (rlen > 0 && left_used + 2 + rlen <= width - 1);
    int hint_budget = (show_rprompt ? (width - 1 - rlen - 2) : (width - 1)) - left_used;

    uedit_cursor_visible(0);
    printf("\r\033[K%s", lprompt);
    if (left_ind) printf("\033[90m<\033[0m");
    printf("%.*s", show, buf + start);
    if (right_ind) printf("\033[90m>\033[0m");

    int printed_after = 0;
    if (show_decor && hint_budget > 0 && (hint_accept[0] || hint_desc[0])) {
        char combined[520];
        if (hint_accept[0] && hint_desc[0]) {
            snprintf(combined, sizeof(combined), "%s  %s", hint_accept, hint_desc);
        } else if (hint_accept[0]) {
            snprintf(combined, sizeof(combined), "%s", hint_accept);
        } else {
            snprintf(combined, sizeof(combined), " %s", hint_desc);
        }
        int hlen = (int)strlen(combined);
        if (hlen > hint_budget) hlen = hint_budget;
        if (hlen > 0) {
            printf("\033[90m%.*s\033[0m", hlen, combined);
            printed_after = hlen;
        }
    }

    if (show_rprompt) {
        int pad = (width - 1 - rlen) - (left_used + printed_after);
        if (pad >= 1) {
            printf("%*s\033[90m%s\033[0m", pad, "", rprompt);
        }
    }

    if (opts && opts->status_cb) {
        char status_line[256];
        status_line[0] = '\0';
        if (show_decor) opts->status_cb(status_line, sizeof(status_line), opts->user);
        int slen = (int)strlen(status_line);
        if (slen > width - 1) slen = width - 1;
        if (show_decor && slen > 0) {
            printf("\n\r\033[K\033[90m%.*s\033[0m\033[J\033[1A\r", slen, status_line);
        } else {
            printf("\n\r\033[K\033[J\033[1A\r");
        }
    } else {
        printf("\033[J\r");
    }

    int col = plen + left_ind + (cur - start);
    if (col > 0) printf("\033[%dC", col);
    uedit_cursor_visible(1);
    fflush(stdout);
}

static UEDIT_UNUSED void uedit_refresh_line(const char *prompt, const char *buf, int cur) {
    uedit_opts_t opts;
    uedit_opts_init(&opts, prompt);
    opts.history_hints = 0;
    uedit_refresh_line_ex(&opts, buf, cur, 0);
}

static int uedit_getch_event(int event_fd, void *event_handle) {
#ifdef _WIN32
    HANDLE hIn = GetStdHandle(STD_INPUT_HANDLE);
    if (hIn != INVALID_HANDLE_VALUE) {
        HANDLE handles[2];
        DWORD count = 1;
        handles[0] = hIn;
        if (event_handle) {
            handles[1] = (HANDLE)event_handle;
            count = 2;
        }
        while (1) {
            if (_kbhit()) return GETCH();
            DWORD result = WaitForMultipleObjects(count, handles, FALSE, INFINITE);
            if (event_handle && result == WAIT_OBJECT_0 + 1) return UEDIT_EVENT;
            if (result != WAIT_OBJECT_0) return EOF;
            if (_kbhit()) return GETCH();
            /* Drain non-key console events; wake immediately on console resize */
            INPUT_RECORD rec;
            DWORD nread = 0;
            if (!ReadConsoleInput(hIn, &rec, 1, &nread) || nread == 0) return EOF;
            if (rec.EventType == WINDOW_BUFFER_SIZE_EVENT) return UEDIT_KEY_RESIZE;
        }
    }
    return GETCH();
#else
    (void)event_handle;
    while (1) {
        if (uedit_resized) {
            uedit_resized = 0;
            return UEDIT_KEY_RESIZE;
        }
        fd_set readfds;
        FD_ZERO(&readfds);
        FD_SET(STDIN_FILENO, &readfds);
        int maxfd = STDIN_FILENO;
        if (event_fd >= 0) {
            FD_SET(event_fd, &readfds);
            if (event_fd > maxfd) maxfd = event_fd;
        }
        int ready = select(maxfd + 1, &readfds, NULL, NULL, NULL);
        if (ready < 0) {
            if (errno == EINTR) {
                if (uedit_resized) {
                    uedit_resized = 0;
                    return UEDIT_KEY_RESIZE;
                }
                continue;
            }
            return EOF;
        }
        if (event_fd >= 0 && FD_ISSET(event_fd, &readfds)) return UEDIT_EVENT;
        if (FD_ISSET(STDIN_FILENO, &readfds)) return GETCH();
    }
#endif
}

static int uedit_is_word_sep(char ch) {
    return ch == ' ' || ch == '\t' || ch == '/' || ch == ';' || ch == ',' ||
           ch == '[' || ch == ']' || ch == '(' || ch == ')';
}

static void uedit_replace_range(char *buf, int *len, int *cur, int max_line,
        int start, int end, const char *ins) {
    if (start < 0) start = 0;
    if (end < start) end = start;
    if (end > *len) end = *len;
    int ins_len = (int)strlen(ins);
    int tail_len = *len - end;
    if (start + ins_len + tail_len >= max_line) {
        ins_len = max_line - 1 - start - tail_len;
        if (ins_len < 0) ins_len = 0;
    }
    memmove(buf + start + ins_len, buf + end, (size_t)tail_len);
    if (ins_len > 0) memcpy(buf + start, ins, (size_t)ins_len);
    *len = start + ins_len + tail_len;
    buf[*len] = '\0';
    *cur = start + ins_len;
}

static void uedit_print_completions(const uedit_completions_t *comp) {
    if (!comp || comp->count <= 0) return;
    int width = uedit_term_width();
    int max_show = comp->count < 18 ? comp->count : 18;
    int has_desc = 0;
    int max_name = 0;
    for (int i = 0; i < max_show; i++) {
        int nl = (int)strlen(comp->items[i].text);
        if (nl > max_name) max_name = nl;
        if (comp->items[i].desc[0]) has_desc = 1;
    }
    printf("\r\033[K");
    if (has_desc) {
        int pad_col = max_name < 22 ? max_name : 22;
        for (int i = 0; i < max_show; i++) {
            int desc_budget = width - pad_col - 5;
            if (desc_budget < 8) desc_budget = 8;
            if (comp->items[i].desc[0]) {
                printf("  %-*s \033[90m%.*s\033[0m\n",
                        pad_col, comp->items[i].text, desc_budget, comp->items[i].desc);
            } else {
                printf("  %s\n", comp->items[i].text);
            }
        }
    } else {
        int col_w = max_name + 2;
        if (col_w < 8) col_w = 8;
        int cols = width / col_w;
        if (cols < 1) cols = 1;
        for (int i = 0; i < max_show; i++) {
            printf("%-*s", col_w, comp->items[i].text);
            if ((i + 1) % cols == 0 || i + 1 == max_show) putchar('\n');
        }
    }
    if (comp->count > max_show) {
        printf("\033[90m  ... +%d more\033[0m\n", comp->count - max_show);
    }
    fflush(stdout);
}

static int uedit_handle_tab(const uedit_opts_t *opts, char *buf, int *len, int *cur,
        int max_line, int tab_repeat) {
    if (opts && opts->complete_cb) {
        uedit_completions_t comp;
        memset(&comp, 0, sizeof(comp));
        comp.replace_start = *cur;
        comp.append_space = 1;
        opts->complete_cb(buf, *cur, &comp, opts->user);
        if (comp.count == 1) {
            char ins[136];
            const char *t = comp.items[0].text;
            size_t tl = strlen(t);
            int add_sp = comp.append_space && tl > 0 &&
                         t[tl - 1] != '/' && t[tl - 1] != ' ' && t[tl - 1] != ']';
            if (add_sp && *cur < *len && buf[*cur] == ' ') add_sp = 0;
            snprintf(ins, sizeof(ins), "%s%s", t, add_sp ? " " : "");
            uedit_replace_range(buf, len, cur, max_line, comp.replace_start, *cur, ins);
            return 1;
        } else if (comp.count > 1) {
            /* Compute longest common prefix among candidates */
            size_t lcp = strlen(comp.items[0].text);
            for (int i = 1; i < comp.count && lcp > 0; i++) {
                size_t j = 0;
                while (j < lcp && comp.items[0].text[j] == comp.items[i].text[j]) j++;
                lcp = j;
            }
            int cur_tok_len = *cur - comp.replace_start;
            if ((int)lcp > cur_tok_len) {
                char prefix[128];
                if (lcp >= sizeof(prefix)) lcp = sizeof(prefix) - 1;
                memcpy(prefix, comp.items[0].text, lcp);
                prefix[lcp] = '\0';
                uedit_replace_range(buf, len, cur, max_line, comp.replace_start, *cur, prefix);
                return 1;
            }
            if (tab_repeat || comp.count <= 12) {
                if (opts && opts->status_cb) printf("\r\033[K\n\r\033[K\033[1A\r");
                uedit_print_completions(&comp);
                return 1;
            }
            return 1;
        }
    }
    /* Fallback: accept inline ghost hint if cursor is at EOL */
    if (*cur == *len && *len > 0) {
        char accept[256], desc[256];
        uedit_resolve_hint(opts, buf, *len, *cur, accept, sizeof(accept), desc, sizeof(desc));
        if (accept[0]) {
            uedit_replace_range(buf, len, cur, max_line, *cur, *cur, accept);
            return 1;
        }
    }
    return 0;
}

static int uedit_read(const uedit_opts_t *opts_in, char *buf, int max_line) {
    uedit_opts_t opts;
    if (opts_in) opts = *opts_in;
    else uedit_opts_init(&opts, "# ");
    if (!opts.prompt) opts.prompt = "# ";

    int len = 0, cur = 0, c, h_idx = -1, last_was_tab = 0;
    if (max_line <= 0) return -1;
    memset(buf, 0, (size_t)max_line);

    if (uedit_enable_raw_mode() != 0) {
        char lprompt[128];
        lprompt[0] = '\0';
        if (opts.prompt_cb) opts.prompt_cb(lprompt, sizeof(lprompt), opts.user);
        if (!lprompt[0]) snprintf(lprompt, sizeof(lprompt), "%s", opts.prompt);
        printf("%s", lprompt); fflush(stdout);
        if (!fgets(buf, max_line, stdin)) return -1;
        len = (int)strlen(buf);
        if (len > 0 && (buf[len - 1] == '\n' || buf[len - 1] == '\r'))
            buf[--len] = '\0';
        uedit_add_history(buf);
        return len;
    }

    uedit_refresh_line_ex(&opts, buf, cur, 1);

    while (1) {
        c = uedit_getch_event(opts.event_fd, opts.event_handle);
        if (c == UEDIT_KEY_RESIZE) {
            uedit_refresh_line_ex(&opts, buf, cur, 1);
            continue;
        }
        if (c == UEDIT_EVENT) {
            uedit_ctx_t ctx;
            ctx.buf = buf;
            ctx.len = &len;
            ctx.cur = &cur;
            ctx.max_line = max_line;
            ctx.line_cleared = 0;
            ctx.has_status_line = (opts.status_cb != NULL);
            uedit_event_action_t act = UEDIT_EV_REDRAW;
            if (opts.on_event) act = opts.on_event(&ctx, opts.user);
            if (act == UEDIT_EV_CANCEL) {
                if (!ctx.line_cleared) {
                    if (ctx.has_status_line) printf("\r\033[K\n\r\033[K\033[1A\r");
                    else printf("\r\033[K");
                    fflush(stdout);
                }
                len = -1;
                break;
            }
            if (act == UEDIT_EV_SUBMIT) {
                buf[len] = '\0';
                uedit_refresh_line_ex(&opts, buf, cur, 0);
                putchar('\n');
                uedit_add_history(buf);
                break;
            }
            if (ctx.line_cleared || act == UEDIT_EV_REDRAW) {
                uedit_refresh_line_ex(&opts, buf, cur, 1);
            }
            continue;
        }
        if (c == EOF) {
            if (opts.status_cb) { printf("\n\r\033[K\033[1A\r"); fflush(stdout); }
            len = -1;
            break;
        }

        if (c == '\t') {
            uedit_handle_tab(&opts, buf, &len, &cur, max_line, last_was_tab);
            last_was_tab = 1;
            uedit_refresh_line_ex(&opts, buf, cur, 1);
            continue;
        }
        last_was_tab = 0;

        if      (c == CTRL_KEY('a') || c == UEDIT_KEY_HOME) cur = 0;
        else if (c == CTRL_KEY('e') || c == UEDIT_KEY_END) cur = len;
        else if (c == CTRL_KEY('u')) { buf[0] = '\0'; len = cur = 0; }
        else if (c == CTRL_KEY('k')) { buf[cur] = '\0'; len = cur; }
        else if (c == CTRL_KEY('l')) { printf("\033[H\033[2J"); }
        else if (c == CTRL_KEY('w')) {
            if (cur > 0) {
                int p = cur;
                while (p > 0 && buf[p - 1] == ' ') p--;
                if (p > 0 && uedit_is_word_sep(buf[p - 1])) {
                    p--;
                } else {
                    while (p > 0 && !uedit_is_word_sep(buf[p - 1])) p--;
                }
                memmove(&buf[p], &buf[cur], (size_t)(len - cur));
                len -= (cur - p);
                cur = p;
                buf[len] = '\0';
            }
        } else if (c == CTRL_KEY('f')) {
            if (cur < len) {
                cur++;
            } else if (len > 0) {
                char accept[256], desc[256];
                uedit_resolve_hint(&opts, buf, len, cur, accept, sizeof(accept), desc, sizeof(desc));
                if (accept[0]) uedit_replace_range(buf, &len, &cur, max_line, cur, cur, accept);
            }
        } else if (c == CTRL_KEY('b')) {
            if (cur > 0) cur--;
        } else if (c == '\n' || c == '\r') {
            buf[len] = '\0';
            uedit_refresh_line_ex(&opts, buf, cur, 0);
            putchar('\n');
            uedit_add_history(buf);
            break;
        } else if (c == 127 || c == 8) {
            if (cur > 0) {
                memmove(&buf[cur - 1], &buf[cur], (size_t)(len - cur));
                len--; cur--; buf[len] = '\0';
            }
        } else if (c == UEDIT_KEY_DEL) {
            if (cur < len) {
                memmove(&buf[cur], &buf[cur + 1], (size_t)(len - cur - 1));
                len--; buf[len] = '\0';
            }
        } else if (c == UEDIT_KEY_LEFT) {
            if (cur > 0) cur--;
        } else if (c == UEDIT_KEY_RIGHT) {
            if (cur < len) {
                cur++;
            } else if (len > 0) {
                char accept[256], desc[256];
                uedit_resolve_hint(&opts, buf, len, cur, accept, sizeof(accept), desc, sizeof(desc));
                if (accept[0]) uedit_replace_range(buf, &len, &cur, max_line, cur, cur, accept);
            }
        } else if (c == UEDIT_KEY_WORD_LEFT) {
            while (cur > 0 && uedit_is_word_sep(buf[cur - 1])) cur--;
            while (cur > 0 && !uedit_is_word_sep(buf[cur - 1])) cur--;
        } else if (c == UEDIT_KEY_WORD_RIGHT) {
            while (cur < len && uedit_is_word_sep(buf[cur])) cur++;
            while (cur < len && !uedit_is_word_sep(buf[cur])) cur++;
        } else if (c == UEDIT_KEY_UP || c == UEDIT_KEY_DOWN) {
            if (h_idx == -1) strncpy(uedit_h_tmp, buf, UEDIT_MAX_LINE - 1);
            if (c == UEDIT_KEY_UP) { if (h_idx < uedit_h_cnt - 1) h_idx++; }
            else { if (h_idx > -1) h_idx--; }

            if (h_idx == -1) strncpy(buf, uedit_h_tmp, (size_t)(max_line - 1));
            else {
                int pos = (uedit_h_head - 1 - h_idx + uedit_h_max) % uedit_h_max;
                strncpy(buf, uedit_hist[pos], (size_t)(max_line - 1));
            }
            buf[max_line - 1] = '\0';
            len = (int)strlen(buf); cur = len;
        } else if (c == 27) {
            c = GETCH();
            if (c == 'b' || c == 'B') {
                while (cur > 0 && uedit_is_word_sep(buf[cur - 1])) cur--;
                while (cur > 0 && !uedit_is_word_sep(buf[cur - 1])) cur--;
            } else if (c == 'f' || c == 'F') {
                while (cur < len && uedit_is_word_sep(buf[cur])) cur++;
                while (cur < len && !uedit_is_word_sep(buf[cur])) cur++;
            } else if (c == '[') {
                c = GETCH();
                if (c == '1') {
                    int c2 = GETCH();
                    if (c2 == '~') {
                        cur = 0;
                    } else if (c2 == ';') {
                        int mod = GETCH();
                        int dir = GETCH();
                        (void)mod;
                        if (dir == 'D') {
                            while (cur > 0 && uedit_is_word_sep(buf[cur - 1])) cur--;
                            while (cur > 0 && !uedit_is_word_sep(buf[cur - 1])) cur--;
                        } else if (dir == 'C') {
                            while (cur < len && uedit_is_word_sep(buf[cur])) cur++;
                            while (cur < len && !uedit_is_word_sep(buf[cur])) cur++;
                        }
                    }
                } else if (c == '3') {
                    int c2 = GETCH();
                    if (c2 == '~' && cur < len) {
                        memmove(&buf[cur], &buf[cur + 1], (size_t)(len - cur - 1));
                        len--; buf[len] = '\0';
                    }
                } else if (c == '4') {
                    int c2 = GETCH();
                    if (c2 == '~') cur = len;
                } else if (c == 'H') {
                    cur = 0;
                } else if (c == 'F') {
                    cur = len;
                } else if (c == '2') {
                    int c3 = GETCH();
                    if (c3 == '0') {
                        int c4 = GETCH();
                        int c5 = GETCH();
                        if (c4 == '0' && c5 == '~') {
                            /* Bracketed paste start (\033[200~) */
                            int has_nl = 0;
                            while (1) {
                                int ch = GETCH();
                                if (ch == EOF) break;
                                if (ch == 27) {
                                    int p1 = GETCH();
                                    if (p1 == '[') {
                                        int p2 = GETCH();
                                        if (p2 == '2') {
                                            int p3 = GETCH();
                                            int p4 = GETCH();
                                            int p5 = GETCH();
                                            if (p3 == '0' && p4 == '1' && p5 == '~') {
                                                /* Bracketed paste end (\033[201~) */
                                                break;
                                            }
                                        }
                                    }
                                    continue;
                                }
                                if (ch == '\r') ch = '\n';
                                if (ch == '\n') has_nl = 1;
                                if ((ch == '\n' || (ch >= 32 && ch <= 126) || (unsigned char)ch >= 128) && len < max_line - 1) {
                                    memmove(&buf[cur + 1], &buf[cur], (size_t)(len - cur));
                                    buf[cur] = (char)ch;
                                    len++;
                                    cur++;
                                }
                            }
                            buf[len] = '\0';
                            if (has_nl) {
                                uedit_refresh_line_ex(&opts, buf, cur, 0);
                                putchar('\n');
                                uedit_add_history(buf);
                                break;
                            }
                            uedit_refresh_line_ex(&opts, buf, cur, 1);
                            continue;
                        }
                    }
                } else if (c == 'D') {
                    if (cur > 0) cur--;
                } else if (c == 'C') {
                    if (cur < len) {
                        cur++;
                    } else if (len > 0) {
                        char accept[256], desc[256];
                        uedit_resolve_hint(&opts, buf, len, cur, accept, sizeof(accept), desc, sizeof(desc));
                        if (accept[0]) uedit_replace_range(buf, &len, &cur, max_line, cur, cur, accept);
                    }
                } else if (c == 'A' || c == 'B') { /* Up / Down */
                    if (h_idx == -1) strncpy(uedit_h_tmp, buf, UEDIT_MAX_LINE - 1);
                    if (c == 'A') { if (h_idx < uedit_h_cnt - 1) h_idx++; }
                    else { if (h_idx > -1) h_idx--; }

                    if (h_idx == -1) strncpy(buf, uedit_h_tmp, (size_t)(max_line - 1));
                    else {
                        int pos = (uedit_h_head - 1 - h_idx + uedit_h_max) % uedit_h_max;
                        strncpy(buf, uedit_hist[pos], (size_t)(max_line - 1));
                    }
                    buf[max_line - 1] = '\0';
                    len = (int)strlen(buf); cur = len;
                }
            }
        } else if (c == CTRL_KEY('d')) {
            if (len > 0 && cur < len) {
                memmove(&buf[cur], &buf[cur + 1], (size_t)(len - cur - 1));
                len--; buf[len] = '\0';
            } else if (len == 0) {
                if (opts.status_cb) { printf("\n\r\033[K\033[1A\r"); fflush(stdout); }
                len = -1;
                break;
            }
        } else if (c >= 32 && c <= 126 && len < max_line - 1) {
            memmove(&buf[cur + 1], &buf[cur], (size_t)(len - cur));
            buf[cur] = (char)c; len++; cur++;
        }
        uedit_refresh_line_ex(&opts, buf, cur, 1);
    }
    uedit_disable_raw_mode();
    return len;
}

typedef struct {
    uedit_event_cb cb;
    void *user;
} uedit_legacy_ev_t;

static uedit_event_action_t uedit_legacy_ev_adapter(uedit_ctx_t *ctx, void *user) {
    (void)ctx;
    uedit_legacy_ev_t *ev = (uedit_legacy_ev_t *)user;
    if (ev && ev->cb) ev->cb(ev->user);
    return UEDIT_EV_REDRAW;
}

static UEDIT_UNUSED int uedit_with_event(const char *prompt, char *buf, int max_line,
        int event_fd, void *event_handle, uedit_event_cb on_event,
        void *event_user) {
    uedit_opts_t opts;
    uedit_opts_init(&opts, prompt);
    opts.event_fd = event_fd;
    opts.event_handle = event_handle;
    opts.history_hints = 0;
    uedit_legacy_ev_t legacy = { on_event, event_user };
    if (on_event) {
        opts.on_event = uedit_legacy_ev_adapter;
        opts.user = &legacy;
    }
    return uedit_read(&opts, buf, max_line);
}

static UEDIT_UNUSED int uedit(const char *prompt, char *buf, int max_line) {
    return uedit_with_event(prompt, buf, max_line, -1, NULL, NULL, NULL);
}

/* Load history from a file using uedit_add_history to maintain capacity limits */
static UEDIT_UNUSED int uedit_load_history(const char *filename) {
    if (!filename) return -1;

    FILE *fp = fopen(filename, "r");
    if (!fp) return -1;

    char buf[UEDIT_MAX_LINE];
    while (fgets(buf, sizeof(buf), fp)) {
        size_t len = strlen(buf);
        while (len > 0 && (buf[len - 1] == '\n' || buf[len - 1] == '\r')) {
            buf[--len] = '\0';
        }
        if (len > 0) {
            uedit_add_history(buf);
        }
    }

    fclose(fp);
    return 0;
}

/* Save in-memory history chronologically from oldest to newest */
static UEDIT_UNUSED int uedit_save_history(const char *filename) {
    if (!filename || !uedit_hist || uedit_h_cnt <= 0) return -1;

    FILE *fp = fopen(filename, "w");
    if (!fp) return -1;

    int start = (uedit_h_head - uedit_h_cnt + uedit_h_max) % uedit_h_max;
    for (int i = 0; i < uedit_h_cnt; i++) {
        int idx = (start + i) % uedit_h_max;
        if (uedit_hist[idx]) {
            fprintf(fp, "%s\n", uedit_hist[idx]);
        }
    }

    fclose(fp);
    return 0;
}

#endif
