/*
 * ws_send_text_gen() (ws_server.c), used by the Home Assistant commands of API.md 12.4 from
 * threads other than the main loop: a client that goes between the sender's look-up and its
 * queueing, and a new connection that takes its fd number right there, must get nothing.
 * The removers close under the queue's lock and the sender checks again under it.
 */
#include "ws_server.h"

#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

static int g_fail = 0;

static void check(const char *name, int ok) {
    printf("  %s %s\n", ok ? "PASS" : "FAIL", name);
    if (!ok) g_fail++;
}

static const char *UPG = "GET /ws HTTP/1.1\r\nUpgrade: websocket\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n\r\n";

static int read_101(int peer) {
    char resp[256];
    ssize_t rn = read(peer, resp, sizeof(resp) - 1);
    return rn > 12 && strncmp(resp, "HTTP/1.1 101", 12) == 0;
}

/* bytes the peer got within ms */
static ssize_t peer_bytes(int peer, int ms) {
    struct pollfd p = {peer, POLLIN, 0};
    if (poll(&p, 1, ms) <= 0) return 0;
    char b[256];
    return read(peer, b, sizeof(b));
}

static int g_victim = -1;
static int g_new_peer = -1;
static unsigned int g_new_gen;
static int g_ran;

/* in the sender, after its look-up: the client goes, and a new connection takes its fd number */
static void swap_client(int fd) {
    if (g_ran || fd != g_victim) return;
    g_ran = 1;
    ws_remove_client(fd);
    int sv[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) != 0) return;
    /* the new socket may already have the number (the close freed it); else move it there */
    if (sv[0] != fd) {
        if (dup2(sv[0], fd) < 0) return;
        close(sv[0]);
    }
    g_new_peer = sv[1];
    if (ws_handle_upgrade(fd, UPG, 2, 0) != 0) return;
    if (!read_101(g_new_peer)) return;
    g_new_gen = ws_client_gen(fd);
}

int main(void) {
    ws_server_init();
    printf("[-] ws_server: a frame for a client never reaches the one that took its fd\n");

    int a[2];
    check("client registered", socketpair(AF_UNIX, SOCK_STREAM, 0, a) == 0 &&
                                   ws_handle_upgrade(a[0], UPG, 2, 0) == 0 && read_101(a[1]));
    unsigned int gen = ws_client_gen(a[0]);
    check("a frame to it while it is there", ws_send_text_gen(a[0], gen, "{\"x\":1}") == 0 && peer_bytes(a[1], 300) > 0);

    g_victim = a[0];
    ws_test_after_lookup = swap_client;
    int rc = ws_send_text_gen(a[0], gen, "{\"type\":\"ha_command\"}");
    ws_test_after_lookup = NULL;
    check("the swap ran inside the send", g_ran && g_new_peer >= 0 && g_new_gen != 0 && g_new_gen != gen);
    check("the send for the old client fails", rc == -1);
    check("the connection that took the fd number got nothing", peer_bytes(g_new_peer, 300) == 0);
    check("the new client still gets its own frames",
          ws_send_text_gen(a[0], g_new_gen, "{\"y\":2}") == 0 && peer_bytes(g_new_peer, 300) > 0);

    ws_close_all();
    printf("\n%s\n", g_fail ? "ws_send_text_gen checks FAILED" : "all ws_send_text_gen checks passed");
    return g_fail ? 1 : 0;
}
