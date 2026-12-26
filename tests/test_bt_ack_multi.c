/* hub_daemon's reader of hub_btstack's replies (bt_ack.c) with one hub_btstack per Bluetooth
 * adapter (bt_adapters.h, docs/API.md 6.10): each instance's HELLO and link events (" inst=<id>"
 * at the end, none for the default one), link_sync to each configured instance's own socket,
 * requests to one instance, and one instance that dies: only its links become unknown and only
 * its requests end; the other keeps going. The hub_btstack processes are forked children that do
 * nothing: their pids are what the HELLOs name, killing one is a hub_btstack that is gone.
 * Built in tests/suite.d/40-bluetooth.sh with -DBT_REPLY_SOCK=MULTI_REPLY_SOCK. */
#ifndef MULTI_CMD_SOCK
#define MULTI_CMD_SOCK "/tmp/hng_bt_ack_multi_cmd.sock"
#endif
#define MULTI_CMD_SOCK_USB1 "/tmp/hng_bt_ack_multi_cmd-usb1.sock"
#include "bt_ack.h"
#include "wait_until.h"

#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

static pthread_mutex_t lk = PTHREAD_MUTEX_INITIALIZER;
static bt_ack_link_t g_links[BT_ACK_LINKS_MAX];
static int g_n = -1, g_alive = -1;
static int failed;

#define CHECK(c, ...) do { if (c) printf("  ok   "); else { printf("  FAIL "); failed++; } printf(__VA_ARGS__); printf("\n"); } while (0)
#define SETTLE_MS 3000
#define WAIT_LOCKED(cond) WAIT_UNTIL(__extension__({ pthread_mutex_lock(&lk); int wl_ = !!(cond); pthread_mutex_unlock(&lk); wl_; }), SETTLE_MS)

#define HOST_A "00:11:22:33:44:0A" /* on the default adapter */
#define HOST_B "00:11:22:33:44:0B" /* on usb1 */

static void links_cb(const bt_ack_link_t *links, int n, int alive) {
    pthread_mutex_lock(&lk);
    memcpy(g_links, links, sizeof(bt_ack_link_t) * (size_t)(n > 0 ? n : 0));
    g_n = n;
    g_alive = alive;
    pthread_mutex_unlock(&lk);
}

/* the link of addr in the last call (lk held), NULL when it is not there */
static const bt_ack_link_t *link_of(const char *addr) {
    for (int i = 0; i < g_n; i++) {
        if (strcmp(g_links[i].addr, addr) == 0) return &g_links[i];
    }
    return NULL;
}

static int bind_at(const char *path) {
    int fd = socket(AF_UNIX, SOCK_DGRAM, 0);
    struct sockaddr_un sun;
    memset(&sun, 0, sizeof(sun));
    sun.sun_family = AF_UNIX;
    snprintf(sun.sun_path, sizeof(sun.sun_path), "%s", path);
    unlink(sun.sun_path);
    bind(fd, (struct sockaddr *)&sun, sizeof(sun));
    return fd;
}

static int got_sync(int fd) {
    char buf[64];
    ssize_t n = -1;
    WAIT_UNTIL((n = recv(fd, buf, sizeof(buf) - 1, MSG_DONTWAIT)) > 0, SETTLE_MS);
    if (n <= 0) return 0;
    buf[n] = '\0';
    return strcmp(buf, "link_sync") == 0;
}

static void raw_line(const char *line) {
    int fd = socket(AF_UNIX, SOCK_DGRAM, 0);
    struct sockaddr_un sun;
    memset(&sun, 0, sizeof(sun));
    sun.sun_family = AF_UNIX;
    snprintf(sun.sun_path, sizeof(sun.sun_path), "%s", BT_REPLY_SOCK);
    sendto(fd, line, strlen(line), 0, (struct sockaddr *)&sun, sizeof(sun));
    close(fd);
}

/* a process that stands for one hub_btstack */
static pid_t fake_btstack(void) {
    pid_t p = fork();
    if (p == 0) {
        for (;;) pause();
    }
    return p;
}

static void kill_btstack(pid_t p) {
    kill(p, SIGKILL);
    waitpid(p, NULL, 0);
}

static uint32_t request_to(const char *inst) {
    bt_ack_track_begin();
    uint32_t id = bt_ack_begin_to(inst, "'Home' (Box)", 1);
    uint32_t tid = bt_ack_track_end();
    if (id != tid) failed++;
    return id;
}

int main(void) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    setenv("HARMONY_TEST_BTSTACK_SOCK", MULTI_CMD_SOCK, 1);
    int cmd_def = bind_at(MULTI_CMD_SOCK);
    int cmd_usb1 = bind_at(MULTI_CMD_SOCK_USB1);

    static const char *const ids[] = {"usb1"};
    bt_ack_set_instances(ids, 1);
    bt_ack_set_links_listener(links_cb);
    if (bt_ack_start(BT_REPLY_SOCK) != 0) {
        printf("bt_ack_start failed\n");
        return 2;
    }
    printf("[-] link_sync to each configured instance\n");
    CHECK(got_sync(cmd_def), "the default instance's socket gets link_sync");
    CHECK(got_sync(cmd_usb1), "usb1's own socket (-usb1) gets link_sync");
    CHECK(!bt_ack_active() && !bt_ack_active_inst("usb1"), "no HELLO yet: none active");

    printf("[-] two HELLOs\n");
    pid_t pa = fake_btstack(), pb = fake_btstack();
    char line[256];
    snprintf(line, sizeof(line), "HELLO %ld 1 1 1 " HOST_A " up none 100", (long)pa);
    raw_line(line);
    snprintf(line, sizeof(line), "HELLO %ld 1 1 1 " HOST_B " up none 200 inst=usb1", (long)pb);
    raw_line(line);
    WAIT_LOCKED(g_n == 2);
    pthread_mutex_lock(&lk);
    CHECK(g_n == 2 && g_alive == 1 && link_of(HOST_A) && link_of(HOST_B), "the listener gets both instances' hosts (n=%d)", g_n);
    pthread_mutex_unlock(&lk);
    CHECK(bt_ack_active() && bt_ack_active_inst(NULL) && bt_ack_active_inst("default") && bt_ack_active_inst("usb1"),
          "both active");
    CHECK(!bt_ack_active_inst("usb2") && !bt_ack_active_inst("Bad!"), "an unknown instance is not");
    CHECK(bt_ack_host_linked(HOST_A) && bt_ack_host_linked(HOST_B), "both hosts linked");

    printf("[-] requests per instance\n");
    uint32_t ra = request_to(NULL), rb = request_to("usb1");
    CHECK(ra && rb && ra != rb, "a request to each (%u, %u)", ra, rb);
    CHECK(request_to("usb2") == 0, "an instance that never said HELLO: no request id");

    printf("[-] link events carry their instance\n");
    raw_line("LINK_DOWN " HOST_B " host 300 2 inst=usb1");
    WAIT_LOCKED(link_of(HOST_B) && !link_of(HOST_B)->connected);
    pthread_mutex_lock(&lk);
    CHECK(link_of(HOST_B) && !link_of(HOST_B)->connected && link_of(HOST_B)->end == BT_ACK_END_HOST && link_of(HOST_B)->ms == 300,
          "usb1's host down");
    CHECK(link_of(HOST_A) && link_of(HOST_A)->connected, "the default's host untouched");
    pthread_mutex_unlock(&lk);
    raw_line("LINK_UP " HOST_A " 400 2");
    WAIT_LOCKED(link_of(HOST_A) && link_of(HOST_A)->ms == 400);
    pthread_mutex_lock(&lk);
    CHECK(link_of(HOST_A) && link_of(HOST_A)->ms == 400 && g_n == 2, "a line without inst= is the default's");
    pthread_mutex_unlock(&lk);
    /* usb1's HELLO again (a link_sync answer): its own hosts replaced, the default's kept */
    snprintf(line, sizeof(line), "HELLO %ld 1 3 0 inst=usb1", (long)pb);
    raw_line(line);
    WAIT_LOCKED(g_n == 1);
    pthread_mutex_lock(&lk);
    CHECK(g_n == 1 && link_of(HOST_A) && !link_of(HOST_B), "usb1's HELLO with no hosts drops only its own");
    pthread_mutex_unlock(&lk);
    snprintf(line, sizeof(line), "HELLO %ld 1 4 1 " HOST_B " up none 500 inst=usb1", (long)pb);
    raw_line(line);
    WAIT_LOCKED(g_n == 2);

    printf("[-] usb1's hub_btstack dies\n");
    kill_btstack(pb);
    WAIT_LOCKED(g_n == 1);
    pthread_mutex_lock(&lk);
    CHECK(g_n == 1 && g_alive == 1 && link_of(HOST_A) && !link_of(HOST_B), "its host leaves the list, the other stays, alive");
    pthread_mutex_unlock(&lk);
    bt_ack_result_t res;
    CHECK(bt_ack_wait(rb, SETTLE_MS, &res) == BT_ACK_GONE, "its request ends: gone");
    CHECK(bt_ack_peek(ra, &res) == BT_ACK_PENDING, "the default's request still waits for its reply");
    CHECK(!bt_ack_active_inst("usb1") && bt_ack_active_inst(NULL), "usb1 not active, default still is");
    CHECK(!bt_ack_host_linked(HOST_B), "usb1's host no longer linked");
    snprintf(line, sizeof(line), "ACK %u " HOST_A, (unsigned)ra);
    raw_line(line);
    CHECK(bt_ack_wait(ra, SETTLE_MS, &res) == BT_ACK_ACKED, "the default's request is answered");
    bt_ack_release(ra);
    bt_ack_release(rb);
    CHECK(got_sync(cmd_usb1), "usb1 still configured: asked again while no HELLO comes");

    printf("[-] the default's hub_btstack dies too\n");
    kill_btstack(pa);
    WAIT_LOCKED(g_alive == 0);
    pthread_mutex_lock(&lk);
    CHECK(g_alive == 0 && g_n == 0, "none runs: alive 0, no hosts");
    pthread_mutex_unlock(&lk);
    CHECK(!bt_ack_active(), "not active");

    printf("[-] an instance taken out of the configuration\n");
    bt_ack_set_instances(NULL, 0);
    char buf[64];
    while (recv(cmd_usb1, buf, sizeof(buf), MSG_DONTWAIT) > 0) {
    }
    usleep(2500 * 1000); /* the default asks again within its no-HELLO period; usb1 must not be asked */
    CHECK(recv(cmd_usb1, buf, sizeof(buf), MSG_DONTWAIT) <= 0, "usb1 is no longer asked");

    close(cmd_def);
    close(cmd_usb1);
    unlink(MULTI_CMD_SOCK);
    unlink(MULTI_CMD_SOCK_USB1);
    if (failed) {
        printf("[-] test_bt_ack_multi: %d FAILED\n", failed);
        return 1;
    }
    printf("[+] test_bt_ack_multi: one hub_btstack per adapter, each one's links and requests on their own\n");
    return 0;
}
