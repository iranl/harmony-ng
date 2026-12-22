/*
 * ws_server.c side of the WebSocket recheck (PR 414) on socket pairs, with a fake role source:
 *  - a client is checked again only when the auth generation moved since its last check (or on a
 *    forced pass), and its stored generation follows each check;
 *  - a client whose credential ended is closed with a 1008 close frame;
 *  - a lower role is taken over, a higher one never (no role is raised in place);
 *  - a client registered with a credential checked against an older generation than the last pass
 *    stays pending (no snapshot, no broadcast) until a pass checked it.
 */
#include "ws_server.h"

#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#include <poll.h>

static int g_fail = 0;

static void check(const char *name, int ok) {
    printf("  %s %s\n", ok ? "PASS" : "FAIL", name);
    if (!ok) g_fail++;
}

static int g_calls;     /* credentials checked by the fake */
static int g_role = 2;  /* role the fake gives every credential */

static void fake_roles(const char *const *creds, int n, int *roles) {
    for (int k = 0; k < n; k++) {
        g_calls++;
        roles[k] = creds[k] && creds[k][0] ? g_role : 0;
    }
}

static const char *UPG = "GET /ws HTTP/1.1\r\nUpgrade: websocket\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n\r\n";

/* a registered client on sv[0]; the 101 is read off sv[1] */
static int client(int sv[2], int role, const char *cred, unsigned int gen) {
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) < 0) return -1;
    if (ws_handle_upgrade_cred(sv[0], UPG, role, cred, gen) != 0) return -1;
    char resp[256];
    ssize_t rn = read(sv[1], resp, sizeof(resp) - 1);
    return rn > 12 && strncmp(resp, "HTTP/1.1 101", 12) == 0 ? 0 : -1;
}

/* the close code the peer received, -1 when nothing came */
static int peer_close_code(int peer) {
    struct pollfd p = {peer, POLLIN, 0};
    if (poll(&p, 1, 500) <= 0) return -1;
    unsigned char b[8];
    ssize_t n = read(peer, b, sizeof(b));
    if (n >= 4 && b[0] == 0x88 && b[1] == 2) return (b[2] << 8) | b[3];
    return n == 0 ? 0 : -1;
}

static int is_pending_taken(int fd, unsigned int gen) {
    int fds[WS_MAX_CLIENTS];
    int n = ws_take_pending_clients(fds, WS_MAX_CLIENTS, gen);
    for (int i = 0; i < n; i++)
        if (fds[i] == fd) return 1;
    return 0;
}

int main(void) {
    ws_server_init();
    printf("[-] ws_server recheck\n");

    /* 1. checked only when the generation moved, and the stored generation follows the check */
    int a[2];
    check("client registered at generation 5", client(a, 2, "Sone", 5) == 0);
    check("taken for its snapshot at generation 5", is_pending_taken(a[0], 5));
    g_calls = 0;
    ws_recheck_clients(5, 0, fake_roles);
    check("same generation: not checked", g_calls == 0);
    ws_recheck_clients(6, 0, fake_roles);
    check("generation moved: checked once", g_calls == 1);
    ws_recheck_clients(6, 0, fake_roles);
    check("no new check at the generation it was checked against", g_calls == 1);
    ws_recheck_clients(6, 1, fake_roles);
    check("a forced pass checks it", g_calls == 2);

    /* 2. a lower role is taken over, a higher one is not */
    g_role = 1;
    ws_recheck_clients(7, 0, fake_roles);
    check("lowered in place to user", ws_get_client_role(a[0]) == 1);
    g_role = 2;
    ws_recheck_clients(8, 0, fake_roles);
    check("never raised in place (stays user)", ws_get_client_role(a[0]) == 1);

    /* 3. a credential that ended: closed with 1008 */
    g_role = 0;
    int closed = ws_recheck_clients(9, 0, fake_roles);
    check("one client closed", closed == 1);
    check("the peer got the close frame 1008", peer_close_code(a[1]) == 1008);
    check("no longer a client", ws_client_gen(a[0]) == 0);
    check("its kept credential is wiped", ws_test_creds_left() == 0);
    close(a[1]);
    g_role = 2;

    /* 4. registered after the last pass with a credential checked against an older generation */
    int b[2];
    ws_recheck_clients(10, 0, fake_roles); /* last pass: generation 10 */
    check("client registered with a check against generation 9", client(b, 2, "Stwo", 9) == 0);
    check("not taken for its snapshot before a pass checked it", !is_pending_taken(b[0], 10));
    g_calls = 0;
    ws_recheck_clients(10, 0, fake_roles);
    check("the next pass checks it", g_calls == 1);
    check("then it is taken", is_pending_taken(b[0], 10));
    /* a client without a kept credential (8088) is never held back */
    int c[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, c) == 0 && ws_handle_upgrade(c[0], UPG, 2, 0) == 0) {
        char resp[256];
        (void)!read(c[1], resp, sizeof(resp));
        check("an 8089 client without a kept credential is taken at once", is_pending_taken(c[0], 99));
    } else {
        check("socket pair for the client without credential", 0);
    }

    check("a kept credential is held while the client is open", ws_test_creds_left() == 1);
    ws_close_all();
    check("ws_close_all() wipes the kept credentials", ws_test_creds_left() == 0);
    printf("\n%s\n", g_fail ? "ws_server recheck checks FAILED" : "all ws_server recheck checks passed");
    return g_fail ? 1 : 0;
}
