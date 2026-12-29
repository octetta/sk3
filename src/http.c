#include "http.h"
#include "skred.h"
#include "skode.h"
#include "api.h"
#include "portable_atomic.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <inttypes.h>

#if defined(__EMSCRIPTEN__) || defined(SK_NO_NETWORK)

int skred_http_start(int port) { (void)port; return -1; }
void skred_http_stop(void) {}
int skred_http_info(void) { return 0; }
int skred_http_poll(int timeout_ms) { (void)timeout_ms; return 0; }
int skred_http_metrics(skred_http_metrics_t *out) {
    if (out) memset(out, 0, sizeof(*out));
    return 0;
}
int skred_tcp_status(char *out, int max_len) {
    if (out && max_len > 0) out[0] = '\0';
    return 0;
}

#else

#define WSSK_MAX_CLIENTS SK_HTTP_MAX_CLIENTS
#define WSSK_IMPLEMENTATION
#ifdef _WIN32
#include <winsock2.h>
#endif
#include "sk_thread.h"
#include "vendor/wssk/wssk.h"

static wssk_server_t g_srv;
static atomic_uint64_t g_metric_commands;

static inline int path_match(const char *path, const char *name) {
    if (!path || !name) return 0;
    while (*path == '/') path++;
    if (*path == '-' || *path == '.') path++;
    return strcmp(path, name) == 0;
}

static skode_t *ensure_ctx(wssk_conn_t *c) {
    skode_t *ctx = (skode_t *)wssk_conn_user_data(c);
    if (!ctx) {
        ctx = (skode_t *)calloc(1, sizeof(skode_t));
        if (ctx) {
            skode_init(ctx);
            ctx->log_enable = 1;
            wssk_conn_set_user_data(c, ctx);
        }
    }
    return ctx;
}

static void reset_ctx_log(skode_t *ctx) {
    ctx->log[0] = '\0';
    ctx->log_len = 0;
    ctx->log_head = 0;
    ctx->log_count = 0;
    ctx->log_pending_len = 0;
    ctx->log_pending[0] = '\0';
    ctx->log_enable = 1;
}

static void on_close_cb(wssk_conn_t *c, void *ud) {
    (void)ud;
    skode_t *ctx = (skode_t *)wssk_conn_user_data(c);
    if (ctx) {
        skode_free(ctx);
        free(ctx);
        wssk_conn_set_user_data(c, NULL);
    }
}

static void on_raw_cb(wssk_conn_t *c, const char *line, int len, void *ud) {
    (void)ud;
    if (len <= 0) return;
    skode_t *ctx = ensure_ctx(c);
    if (!ctx) return;

    while (*line == ' ' || *line == '\t') line++;
    if (!*line) return;

    reset_ctx_log(ctx);
    atomic_fetch_add_uint64(&g_metric_commands, 1);
    if (path_match(line, "reset") || strcmp(line, "reset") == 0) {
        skode_free(ctx);
        skode_init(ctx);
        ctx->log_enable = 1;
        wssk_raw_send(c, "OK reset\n", 9);
        return;
    }
    char *mut_line = strdup(line);
    if (mut_line) {
        skred_command_ctx(mut_line, ctx);
        free(mut_line);
    }
    if (ctx->log_len > 0) {
        wssk_raw_send(c, ctx->log, ctx->log_len);
    }
}

static void on_ws_cb(wssk_conn_t *c, uint8_t opcode, const uint8_t *data, size_t len, void *ud) {
    (void)ud;
    if (opcode == WSSK_WS_TEXT) {
        skode_t *ctx = ensure_ctx(c);
        if (!ctx) return;
        char *buf = (char *)malloc(len + 1);
        if (!buf) return;
        memcpy(buf, data, len);
        buf[len] = '\0';

        reset_ctx_log(ctx);
        char *line = buf;
        while (line && *line) {
            char *next = strchr(line, '\n');
            if (next) {
                *next = '\0';
                if (next > line && *(next - 1) == '\r') *(next - 1) = '\0';
                next++;
            }
            while (*line == ' ' || *line == '\t') line++;
            if (*line) {
                atomic_fetch_add_uint64(&g_metric_commands, 1);
                if (path_match(line, "reset") || strcmp(line, "reset") == 0) {
                    skode_free(ctx);
                    skode_init(ctx);
                    ctx->log_enable = 1;
                } else {
                    char *mut_line = strdup(line);
    if (mut_line) {
        skred_command_ctx(mut_line, ctx);
        free(mut_line);
    }
                }
            }
            line = next;
        }
        free(buf);
        if (ctx->log_len > 0) {
            wssk_ws_send(c, WSSK_WS_TEXT, ctx->log, ctx->log_len);
        }
    } else if (opcode == WSSK_WS_BINARY) {
        int processed = 0;
        int r = skred_dispatch_batch(data, len, &processed);
        if (processed > 0) atomic_fetch_add_uint64(&g_metric_commands, (uint64_t)processed);
        if (r < 0) g_srv.errors++;
    }
}

static void on_http_cb(wssk_conn_t *c, const char *method, const char *path,
                       const char *headers, const char *body, int body_len, void *ud) {
    (void)headers; (void)ud;
    if (strcmp(method, "GET") == 0) {
        char get_body[1024];
        const char *ctype = "text/plain; charset=utf-8";
        if (path_match(path, "version")) {
            snprintf(get_body, sizeof(get_body), "%s\n", skred_version());
        } else if (path_match(path, "status") || path_match(path, "health") || path_match(path, "metrics")) {
            ctype = "application/json; charset=utf-8";
            skred_http_metrics_t m;
            skred_http_metrics(&m);
            snprintf(get_body, sizeof(get_body),
                "{\"status\":\"ok\",\"version\":\"%s\",\"port\":%d,\"active_connections\":%d,"
                "\"raw_clients\":%d,\"http_clients\":%d,\"ws_clients\":%d,"
                "\"total_requests\":%" PRIu64 ",\"total_commands\":%" PRIu64 ",\"errors\":%" PRIu64 "}\n",
                skred_version(), m.port, m.active_connections, m.raw_clients, m.http_clients,
                m.ws_clients, m.total_requests, m.total_commands, m.errors);
        } else {
            snprintf(get_body, sizeof(get_body),
                "sk3 v%s TCP server ready\n"
                "Protocols supported on this port:\n"
                "  WS   / (or /-ws, /-skode)   RFC 6455 bidirectional WebSocket for live streaming & Forth\n"
                "  RAW  TCP socket streaming   Direct line-based ASCII Skode commands\n"
                "  POST /                     Execute Skode commands in connection context\n"
                "  POST /-skode (or /.skode)   Execute Skode commands\n"
                "  POST /-reset (or /.reset)   Reset this connection's context\n"
                "  GET  /-status (or /.status) JSON engine & TCP metrics\n"
                "  GET  /-version (or /.version) Plaintext version string\n",
                skred_version());
        }
        wssk_http_reply(c, 200, "OK", ctype, get_body, (int)strlen(get_body));
        return;
    }

    if (strcmp(method, "POST") == 0) {
        skode_t *ctx = ensure_ctx(c);
        if (!ctx) {
            wssk_http_reply(c, 500, "Internal Server Error", "text/plain", "OOM\n", 4);
            return;
        }
        if (path_match(path, "reset")) {
            skode_free(ctx);
            skode_init(ctx);
            ctx->log_enable = 1;
            wssk_http_reply(c, 200, "OK", "text/plain; charset=utf-8", "OK reset\n", 9);
            return;
        }
        reset_ctx_log(ctx);
        if (body && body_len > 0) {
            char *copy = (char *)malloc((size_t)body_len + 1);
            if (copy) {
                memcpy(copy, body, (size_t)body_len);
                copy[body_len] = '\0';
                char *line = copy;
                while (line && *line) {
                    char *next = strchr(line, '\n');
                    if (next) {
                        *next = '\0';
                        if (next > line && *(next - 1) == '\r') *(next - 1) = '\0';
                        next++;
                    }
                    while (*line == ' ' || *line == '\t') line++;
                    if (*line) {
                        atomic_fetch_add_uint64(&g_metric_commands, 1);
                        char *mut_line = strdup(line);
    if (mut_line) {
        skred_command_ctx(mut_line, ctx);
        free(mut_line);
    }
                    }
                    line = next;
                }
                free(copy);
            }
        }
        const char *resp = ctx->log_len > 0 ? ctx->log : "OK\n";
        wssk_http_reply(c, 200, "OK", "text/plain; charset=utf-8", resp, (int)strlen(resp));
        return;
    }

    wssk_http_reply(c, 405, "Method Not Allowed", "text/plain", "", 0);
}

int skred_http_start(int port) {
    if (g_srv.running) return g_srv.port;
    if (port <= 0) port = SK_HTTP_DEFAULT_PORT;
    wssk_config_t cfg = {
        .on_http     = on_http_cb,
        .on_ws       = on_ws_cb,
        .on_raw      = on_raw_cb,
        .on_close    = on_close_cb,
        .server_name = "sk3-tcp"
    };
    int r = wssk_start_async(&g_srv, port, &cfg);
    if (r < 0) printf("# tcp thread cannot run on port %d\n", port);
    return r;
}

void skred_http_stop(void) {
    wssk_stop(&g_srv);
}

int skred_http_info(void) {
    return wssk_port(&g_srv);
}

int skred_http_poll(int timeout_ms) {
    return wssk_poll(&g_srv, timeout_ms);
}

int skred_http_metrics(skred_http_metrics_t *out) {
    if (!out) return -1;
    wssk_metrics_t m;
    wssk_metrics(&g_srv, &m);
    out->port               = m.port;
    out->running            = m.running;
    out->active_connections = m.active_connections;
    out->raw_clients        = m.raw_clients;
    out->http_clients       = m.http_clients;
    out->ws_clients         = m.ws_clients;
    out->total_requests     = m.total_requests;
    out->total_commands     = atomic_load_uint64(&g_metric_commands);
    out->errors             = m.errors;
    return 0;
}

int skred_tcp_status(char *out, int max_len) {
    if (!out || max_len <= 0) return 0;
    int port = skred_http_info();
    if (port <= 0) return snprintf(out, (size_t)max_len, "# tcp_port 0 (Off/Fail)\n");

    skred_http_metrics_t m;
    skred_http_metrics(&m);
    int o = snprintf(out, (size_t)max_len, "# tcp_port %d (OK) clients %d (raw:%d http:%d ws:%d)\n",
                     port, m.active_connections, m.raw_clients, m.http_clients, m.ws_clients);

    for (int i = 0; i < WSSK_MAX_CLIENTS && o < max_len - 64; i++) {
        wssk_conn_t *c = &g_srv.clients[i];
        if (!c->in_use) continue;
        const char *mode = "detect";
        if (c->proto == WSSK_PROTO_RAW_TCP) mode = "raw";
        else if (c->proto == WSSK_PROTO_HTTP) mode = "http";
        else if (c->proto == WSSK_PROTO_WEBSOCKET) mode = "ws";

        char ip_str[INET_ADDRSTRLEN] = "unknown";
        inet_ntop(AF_INET, &c->addr.sin_addr, ip_str, sizeof(ip_str));
        int client_port = ntohs(c->addr.sin_port);
        o += snprintf(out + o, (size_t)(max_len - o), "#   client [%d] %s:%d %s\n",
                      i, ip_str, client_port, mode);
    }
    return o;
}

#endif /* !__EMSCRIPTEN__ */
