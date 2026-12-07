#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "skred.h"
#include "skode.h"
#include "udp.h"
#include "api.h"
#include "util.h"
#include "portable_atomic.h"

#define UDPSK_MAX_PEERS 127
#define UDPSK_RX_BUF_SIZE 1024
#define UDPSK_IMPLEMENTATION
#include "vendor/udpsk/udpsk.h"

typedef struct {
    skode_t w;
    int in_use;
    int last_use;
} udp_state_t;

static udpsk_server_t g_udp_srv;
static udp_state_t   *g_udp_users = NULL;
static int            g_use_counter = 0;
static atomic_uint64_t udp_commands;

static skode_t *udp_context_for(udp_state_t *user, const struct sockaddr_in *client, int now) {
    int base = udpsk_peer_slot(client, UDPSK_MAX_PEERS);
    int empty = -1;
    for (int offset = 0; offset < UDPSK_MAX_PEERS; offset++) {
        int which = (base + offset) % UDPSK_MAX_PEERS;
        udp_state_t *slot = &user[which];
        if (slot->in_use) {
            if (slot->w.ip == client->sin_addr.s_addr && slot->w.port == client->sin_port) {
                slot->last_use = now;
                return &slot->w;
            }
        } else if (empty < 0) {
            empty = which;
        }
    }

    int which = empty >= 0 ? empty : base;
    udp_state_t *slot = &user[which];
    if (slot->in_use) {
        skode_free(&slot->w);
        skode_init(&slot->w);
    }
    slot->in_use = 1;
    slot->last_use = now;
    slot->w.udp = 1;
    slot->w.which = which;
    slot->w.ip = client->sin_addr.s_addr;
    slot->w.port = client->sin_port;
    return &slot->w;
}

static void on_udp_datagram(udpsk_server_t *srv,
                            const struct sockaddr_in *peer, socklen_t plen,
                            int peer_slot, const uint8_t *data, int len, void *ud) {
    (void)peer_slot; (void)ud;
    if (!g_udp_users || len <= 0) return;
    char line[UDPSK_RX_BUF_SIZE];
    int copy_len = len < (int)sizeof(line) - 1 ? len : (int)sizeof(line) - 1;
    memcpy(line, data, (size_t)copy_len);
    line[copy_len] = '\0';

    skode_t *w = udp_context_for(g_udp_users, peer, ++g_use_counter);
    int handled = 0;
    int processed = 0;

    if (copy_len >= 8 && (uint8_t)line[4] <= SKRED_OPCODE_MSG_MAX_ARGS &&
        ((uint8_t)line[0] < 0x20 || (uint8_t)line[0] >= 0x80 || line[1] == '\0')) {
        if (skred_dispatch_batch(line, (size_t)copy_len, &processed) == 0 && processed > 0) {
            handled = 1;
            atomic_fetch_add_uint64(&udp_commands, (uint64_t)processed);
        }
    }

    if (!handled && (line[0] == '-' || line[0] == '.')) {
        handled = skred_command_ctx(line, w);
    }
    if (handled) {
        if (!processed) atomic_fetch_add_uint64(&udp_commands, 1);
    } else if (skode_consume(line, w) >= 0) {
        atomic_fetch_add_uint64(&udp_commands, 1);
    } else {
        srv->errors++;
    }

    if (w->log_len) {
        udpsk_sendto(srv, peer, plen, w->log, w->log_len);
    }
}

int udp_start(int port) {
    if (port == 0) return 0;
    if (g_udp_srv.running) return g_udp_srv.port;

    g_udp_users = (udp_state_t *)calloc(UDPSK_MAX_PEERS, sizeof(*g_udp_users));
    if (!g_udp_users) return -1;
    for (int i = 0; i < UDPSK_MAX_PEERS; i++) skode_init(&g_udp_users[i].w);
    g_use_counter = 0;
    atomic_store_uint64(&udp_commands, 0);

    udpsk_config_t cfg = {
        .on_datagram = on_udp_datagram,
        .max_peers   = UDPSK_MAX_PEERS,
        .reuse_addr  = 1
    };
    if (udpsk_start_async(&g_udp_srv, port, &cfg) < 0) {
        printf("# udp thread cannot run on port %d\n", port);
        for (int i = 0; i < UDPSK_MAX_PEERS; i++) skode_free(&g_udp_users[i].w);
        free(g_udp_users);
        g_udp_users = NULL;
        return -1;
    }
    return port;
}

void udp_stop(void) {
    udpsk_stop(&g_udp_srv);
    if (g_udp_users) {
        for (int i = 0; i < UDPSK_MAX_PEERS; i++) skode_free(&g_udp_users[i].w);
        free(g_udp_users);
        g_udp_users = NULL;
    }
}

int udp_info(void) {
    return udpsk_port(&g_udp_srv);
}

int udp_metrics(skred_udp_metrics_t *out) {
    if (!out) return -1;
    udpsk_metrics_t m;
    udpsk_metrics(&g_udp_srv, &m);
    out->port     = m.port;
    out->running  = m.running;
    out->packets  = m.packets;
    out->commands = atomic_load_uint64(&udp_commands);
    out->errors   = m.errors;
    return 0;
}

int skred_udp_start(int port) { return udp_start(port); }
void skred_udp_stop(void) { udp_stop(); }
int skred_udp_info(void) { return udp_info(); }
int skred_udp_metrics(skred_udp_metrics_t *out) { return udp_metrics(out); }

int udp_send_to(int fd, void *c, int len, void *addr, unsigned int client_len) {
    int n = (int)sendto(fd, c, (size_t)len, 0, (struct sockaddr *)addr, (socklen_t)client_len);
    if (n < 0) perror("# sendto()");
    return n;
}
