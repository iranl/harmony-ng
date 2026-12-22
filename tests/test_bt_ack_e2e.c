/* The two real ends of hub_btstack's replies in one process (roadmap 3.3, docs/API.md 6.9):
 * hub_btstack's sender (hub_btstack/bt_reply.c) talks to hub_daemon's reader (bt_ack.c), so the
 * line formats cannot drift apart while each side's own test (test_bt_reply.c with literal lines,
 * test_bt_ack.py with a Python fake) still passes. HELLO, LINK_UP, LINK_DOWN with every end,
 * LINK_GONE, ACK, NACK with every reason, link_sync.
 *
 * Started from the independent review's probe (release/tools/bt-acks/independent-review/probe_e2e.c).
 * Built in tests/suite.d/40-bluetooth.sh with -DBT_REPLY_SOCK=E2E_REPLY_SOCK; hub_btstack's command
 * socket is E2E_CMD_SOCK (HARMONY_TEST_BTSTACK_SOCK). Each suite group has its own /tmp. */
#ifndef REQ_KEPT_MAX_MS
#define REQ_KEPT_MAX_MS 400 /* bt_ack.c's 60 s reuse of a kept slot, short here (the build sets it too) */
#endif
#ifndef E2E_CMD_SOCK
#define E2E_CMD_SOCK "/tmp/hng_bt_ack_e2e_cmd.sock"
#endif
#include "bt_ack.h"
#include "bt_reply.h"
#include "wait_until.h"

#include <pthread.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

static pthread_mutex_t lk = PTHREAD_MUTEX_INITIALIZER;
static bt_ack_link_t g_links[BT_ACK_LINKS_MAX];
static int g_n = -1, g_alive = -1, g_calls;
static int failed;

#define CHECK(c, ...) do { if (c) printf("  ok   "); else { printf("  FAIL "); failed++; } printf(__VA_ARGS__); printf("\n"); } while (0)

static void links_cb(const bt_ack_link_t *links, int n, int alive) {
    pthread_mutex_lock(&lk);
    memcpy(g_links, links, sizeof(g_links));
    g_n = n;
    g_alive = alive;
    g_calls++;
    pthread_mutex_unlock(&lk);
}

/* the keys hub_btstack sends itself */
static char g_own_key[128];
static int g_own_done, g_own_state;
static void *own_key_cb(const char *device, const char *command_id, const char *command, const char *button, int action) {
    (void)action;
    snprintf(g_own_key, sizeof(g_own_key), "%s|%s|%s|%s", device, command_id, command, button);
    return g_own_key;
}
static void own_key_done(void *arg, const bt_ack_result_t *res) {
    CHECK(arg == g_own_key, "the listener's argument comes back");
    pthread_mutex_lock(&lk);
    g_own_state = res ? (int)res->state : -1;
    g_own_done++;
    pthread_mutex_unlock(&lk);
}

static const bt_ack_link_t *link_of(const char *addr) {
    for (int i = 0; i < g_n; i++) {
        if (strcmp(g_links[i].addr, addr) == 0) return &g_links[i];
    }
    return NULL;
}

/* bt_ack's reader thread handles each line: wait for what it must have done (ASan build, a loaded
 * runner can hold that thread for a while), with a deadline */
#define SETTLE_MS 3000
#define WAIT_LOCKED(cond) WAIT_UNTIL(__extension__({ pthread_mutex_lock(&lk); int wl_ = !!(cond); pthread_mutex_unlock(&lk); wl_; }), SETTLE_MS)

static int calls_now(void) {
    pthread_mutex_lock(&lk);
    int c = g_calls;
    pthread_mutex_unlock(&lk);
    return c;
}

/* the next datagram on the command socket, up to ms */
static void recv_line(int fd, char *buf, size_t size, int ms) {
    buf[0] = '\0';
    ssize_t n = -1;
    WAIT_UNTIL((n = recv(fd, buf, size - 1, MSG_DONTWAIT)) > 0, ms);
    buf[n > 0 ? n : 0] = '\0';
}

/* hub_btstack's command socket, played by the test (link_sync arrives here) */
static int bind_cmd(void) {
    int fd = socket(AF_UNIX, SOCK_DGRAM, 0);
    struct sockaddr_un sun;
    memset(&sun, 0, sizeof(sun));
    sun.sun_family = AF_UNIX;
    strcpy(sun.sun_path, E2E_CMD_SOCK);
    unlink(sun.sun_path);
    bind(fd, (struct sockaddr *)&sun, sizeof(sun));
    return fd;
}

/* one line to hub_daemon's reply socket, as a hub_btstack would send it */
static void raw_line(const char *line) {
    int fd = socket(AF_UNIX, SOCK_DGRAM, 0);
    struct sockaddr_un sun;
    memset(&sun, 0, sizeof(sun));
    sun.sun_family = AF_UNIX;
    strcpy(sun.sun_path, BT_REPLY_SOCK);
    sendto(fd, line, strlen(line), 0, (struct sockaddr *)&sun, sizeof(sun));
    close(fd);
}

/* one tracked request as hw_action.c makes it, answered by bt_reply.c as bt_cmd.c / bt_hid.c drive it */
static uint32_t request(void) {
    bt_ack_track_begin();
    uint32_t id = bt_ack_begin("'Home' (Box)", 1);
    uint32_t tid = bt_ack_track_end();
    if (id != tid) failed++;
    return id;
}

int main(void) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    setenv("HARMONY_TEST_BTSTACK_SOCK", E2E_CMD_SOCK, 1);
    /* hub_btstack's command socket, to see link_sync arrive */
    int cmd = bind_cmd();

    bt_ack_set_links_listener(links_cb);
    if (bt_ack_start(BT_REPLY_SOCK) != 0) {
        printf("bt_ack_start failed\n");
        return 2;
    }
    char buf[64] = "";
    recv_line(cmd, buf, sizeof(buf), SETTLE_MS);
    CHECK(strcmp(buf, "link_sync") == 0, "hub_daemon's first word on the command socket is link_sync ('%s')", buf);
    CHECK(!bt_ack_active(), "no HELLO yet: not active");

    printf("[-] HELLO at start\n");
    bt_reply_init();
    WAIT_LOCKED(g_alive == 1 && bt_ack_active());
    CHECK(bt_ack_active() && g_alive == 1 && g_n == 0, "bt_reply_init's HELLO is read: active, no hosts (n %d)", g_n);

    printf("[-] link events\n");
    bt_reply_link_t l[3];
    memset(l, 0, sizeof(l));
    strcpy(l[0].addr, "00:11:22:33:44:01"); l[0].connected = true; l[0].end = 0; l[0].ms = 123456789012ULL;
    strcpy(l[1].addr, "00:11:22:33:44:02"); l[1].connected = false; l[1].end = 1; l[1].ms = 5000;
    strcpy(l[2].addr, "00:11:22:33:44:03"); l[2].connected = false; l[2].end = 0; l[2].ms = 0;
    bt_reply_links(l, 3);
    WAIT_LOCKED(g_n == 3 && link_of(l[0].addr) && link_of(l[1].addr) && link_of(l[2].addr));
    pthread_mutex_lock(&lk);
    const bt_ack_link_t *a = link_of(l[0].addr), *b = link_of(l[1].addr), *c = link_of(l[2].addr);
    CHECK(g_n == 3 && a && b && c, "three hosts arrive (n %d)", g_n);
    CHECK(a && a->connected && a->ms == 123456789012LL, "LINK_UP: connected, ms kept over 32 bits (%lld)", a ? a->ms : -1);
    CHECK(bt_ack_host_linked(l[0].addr) && !bt_ack_host_linked(l[1].addr) && !bt_ack_host_linked("00:11:22:33:44:09"),
          "bt_ack_host_linked: only the connected host");
    CHECK(b && !b->connected && b->end == BT_ACK_END_HOST && b->ms == 5000, "LINK_DOWN host with its time");
    CHECK(c && !c->connected && c->end == BT_ACK_END_NONE && c->ms == 0, "LINK_DOWN none 0 for a host with no event");
    pthread_mutex_unlock(&lk);
    static const int want[] = {BT_ACK_END_HUB, BT_ACK_END_TIMEOUT, BT_ACK_END_FAILED};
    for (int e = 2; e <= 4; e++) {
        l[1].end = (uint8_t)e;
        l[1].ms += 1000;
        bt_reply_links(l, 3);
        WAIT_LOCKED((b = link_of(l[1].addr)) && b->end == want[e - 2]);
        pthread_mutex_lock(&lk);
        b = link_of(l[1].addr);
        CHECK(b && b->end == want[e - 2], "end %d of hub_btstack arrives as BT_ACK_END %d", e, b ? b->end : -1);
        pthread_mutex_unlock(&lk);
    }
    bt_reply_links(l, 2);
    WAIT_LOCKED(g_n == 2);
    pthread_mutex_lock(&lk);
    CHECK(g_n == 2 && !link_of(l[2].addr), "LINK_GONE: the third host left (n %d)", g_n);
    pthread_mutex_unlock(&lk);

    printf("[-] link_sync answered by a HELLO with the hosts\n");
    int calls = calls_now();
    bt_reply_hello();
    WAIT_LOCKED(g_calls > calls);
    pthread_mutex_lock(&lk);
    a = link_of(l[0].addr);
    b = link_of(l[1].addr);
    CHECK(g_calls > calls && g_n == 2 && a && a->connected && a->ms == 123456789012LL && b && b->end == BT_ACK_END_FAILED,
          "the HELLO carries both hosts as last sent (n %d)", g_n);
    pthread_mutex_unlock(&lk);

    printf("[-] requests\n");
    bt_ack_result_t res;
    uint32_t id = request();
    CHECK(id != 0, "an id once active (%u)", (unsigned)id);
    bt_req_take(id);
    bt_req_begin();
    uint32_t tag = bt_req_note_report(true, "00:11:22:33:44:01");
    bt_req_report_done(tag, 1, NULL);
    bt_req_end(true, true);
    CHECK(bt_ack_wait(id, 1000, &res) == BT_ACK_ACKED && strcmp(res.addr, "00:11:22:33:44:01") == 0, "ACK with the host (%s)", res.addr);
    bt_ack_release(id);

    id = request();
    bt_req_take(id);
    bt_req_begin();
    bt_req_end(true, false);
    CHECK(bt_ack_wait(id, 1000, &res) == BT_ACK_NACKED && strcmp(res.reason, "no_link") == 0, "NACK no_link (%s)", res.reason);
    bt_ack_release(id);

    id = request();
    bt_req_take(id);
    bt_req_begin();
    bt_req_end_command();
    CHECK(bt_ack_wait(id, 1000, &res) == BT_ACK_ACKED && strcmp(res.addr, "-") == 0, "ACK - for a command line (%s)", res.addr);
    bt_ack_release(id);

    static const char *const why[] = {"no_host", "link_closed", "queue_full", "refused", "not_sent", "timeout", "too_many"};
    for (unsigned i = 0; i < sizeof(why) / sizeof(why[0]); i++) {
        id = request();
        bt_req_take(id);
        bt_req_begin();
        bt_req_nack(id, why[i]);
        bt_ack_state_t st = bt_ack_wait(id, 1000, &res);
        CHECK(st == BT_ACK_NACKED && strcmp(res.reason, why[i]) == 0, "NACK %s arrives whole ('%s', text: %s)", why[i], res.reason,
              bt_ack_reason_text(res.reason));
        bt_ack_release(id);
    }
    printf("[-] keys hub_btstack sends itself\n");
    bt_ack_set_key_listener(own_key_cb, own_key_done);
    bt_req_begin_own("press", "6", "c_1", "Home", "HomeKey");
    bt_req_report_done(bt_req_note_report(true, "00:11:22:33:44:01"), 1, NULL);
    bt_req_end(true, true);
    WAIT_LOCKED(g_own_done == 1);
    CHECK(strcmp(g_own_key, "6|c_1|Home|HomeKey") == 0 && g_own_state == BT_ACK_ACKED, "the key and its ACK ('%s', %d)",
          g_own_key, g_own_state);
    /* a request of hub_daemon whose key line has not come yet is not touched */
    id = request();
    bt_req_take(id);
    bt_req_begin_own("tap", "6", "", "Down", "DownKey");
    bt_req_end(true, false);
    WAIT_LOCKED(g_own_done == 2);
    CHECK(strcmp(g_own_key, "6||Down|DownKey") == 0 && g_own_state == BT_ACK_NACKED, "no link: its NACK ('%s', %d)", g_own_key,
          g_own_state);
    bt_req_begin();
    bt_req_end_command();
    CHECK(bt_ack_wait(id, 1000, &res) == BT_ACK_ACKED, "a request that waited for its line is still answered");
    bt_ack_release(id);
    bt_req_begin_own("tap", "6", "", "Mute", "MuteKey");
    bt_req_drop_own();
    WAIT_LOCKED(g_own_done == 3);
    CHECK(g_own_state == -1, "a key that goes another way is forgotten (%d)", g_own_state);

    printf("[-] two key lines in one tracked call: the first is the tracked one\n");
    bt_ack_track_begin();
    uint32_t first = bt_ack_begin("'Home' (Box)", 1);
    uint32_t second = bt_ack_begin("'Down' (Box)", 1);
    uint32_t tracked = bt_ack_track_end();
    CHECK(first && second && tracked == first, "track_end returns the first line's request (%u, %u: %u)",
          (unsigned)first, (unsigned)second, (unsigned)tracked);
    for (uint32_t r = first; r; r = (r == first ? second : 0)) {
        bt_req_take(r);
        bt_req_begin();
        bt_req_end_command();
    }
    CHECK(bt_ack_wait(tracked, 1000, &res) == BT_ACK_ACKED, "and its reply is kept for the waiter (state %d)", res.state);
    bt_ack_release(tracked);

    printf("[-] a link_sync that could not be sent is tried again\n");
    close(cmd);
    unlink(E2E_CMD_SOCK); /* hub_btstack's command socket not there (or full) for a moment */
    raw_line("LINK_UP 00:11:22:33:44:01 1000 999999"); /* a sequence gap: a lost event */
    usleep(1300000); /* the first try finds no socket */
    cmd = bind_cmd();
    /* tried again at most once a second, when the reader's 1 s receive timeout ends */
    recv_line(cmd, buf, sizeof(buf), 5000);
    CHECK(strcmp(buf, "link_sync") == 0, "the gap's link_sync arrives once the socket is back ('%s')", buf);

    printf("[-] a reply from a new hub_btstack for a request its HELLO marked gone\n");
    id = request();
    raw_line("HELLO 1 1 7 0"); /* another process (pid 1 runs) said HELLO: the open requests end */
    WAIT_UNTIL(bt_ack_peek(id, &res) == BT_ACK_GONE, SETTLE_MS);
    CHECK(bt_ack_peek(id, &res) == BT_ACK_GONE, "the HELLO of another process: gone (state %d)", res.state);
    bt_req_take(id); /* the new process got the key before its HELLO was read, and sent it */
    bt_req_begin();
    bt_req_end_command();
    WAIT_UNTIL(bt_ack_peek(id, &res) == BT_ACK_ACKED, SETTLE_MS);
    CHECK(bt_ack_peek(id, &res) == BT_ACK_ACKED, "its ACK still counts for the kept request (state %d)", res.state);
    bt_ack_release(id);

    printf("[-] a full table (32 requests): the oldest is reused\n");
    uint32_t ids[40];
    int all = 1;
    for (int i = 0; i < 33; i++) {
        ids[i] = bt_ack_begin("'Home' (Box)", 0); /* no reply ever comes for these */
        if (!ids[i]) all = 0;
    }
    CHECK(all && ids[32] != ids[0], "33 unanswered requests: the 33rd still gets an id (%u)", (unsigned)ids[32]);
    for (int i = 0; i < 32; i++) {
        bt_ack_track_begin();
        bt_ack_begin("'Home' (Box)", 0);
        ids[i] = bt_ack_track_end(); /* kept, never released */
    }
    bt_ack_track_begin();
    bt_ack_begin("'Home' (Box)", 0);
    uint32_t none = bt_ack_track_end();
    CHECK(ids[0] && ids[31] && none == 0, "32 kept and never released: the next goes untracked (%u)", (unsigned)none);
    usleep((REQ_KEPT_MAX_MS + 100) * 1000);
    bt_ack_track_begin();
    bt_ack_begin("'Home' (Box)", 0);
    uint32_t reused = bt_ack_track_end();
    CHECK(reused != 0, "a kept slot older than %d ms is reused (%u)", REQ_KEPT_MAX_MS, (unsigned)reused);

    printf("replies sent %u, lost %u\n", bt_reply_sent_count(), bt_reply_lost_count());
    if (failed) {
        printf("[-] test_bt_ack_e2e: %d check(s) FAILED\n", failed);
        return 1;
    }
    printf("[+] test_bt_ack_e2e: hub_btstack's sender and hub_daemon's reader agree\n");
    return 0;
}
