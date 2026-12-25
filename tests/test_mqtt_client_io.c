/*
 * Socket handling of mqtt_client.c against a local listener that plays the broker:
 *  - the connection is announced (mqtt_is_connected) only after the subscriptions and the birth
 *    message went out, so the main loop never writes to the socket while the connecting thread
 *    still does, and its packets come after them
 *  - a packet larger than the 4 KB stack buffer goes out whole, also when the broker reads slowly
 *    (the non-blocking send fills the socket buffer)
 *  - a partial packet left from a connection that was closed by mqtt_disconnect() does not
 *    prefix the next connection's packets
 *  - mqtt_end_session() publishes the last will before the DISCONNECT, and does not wait when the
 *    broker takes nothing any more (send buffer full)
 *  - a received packet larger than the receive buffer (also one with a 4-byte length) is dropped
 *    whole: its PUBLISH is acknowledged, nothing inside its payload is parsed as a packet, and the
 *    next packet is delivered; an invalid length field ends the connection
 *  - a broker that stops answering without closing the connection (power cut) is given up at the
 *    second keepalive; an answer that waited in the socket while the main loop was busy counts
 */
#include "mqtt_client.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

int g_dry_run = 0; /* defined by hub_daemon.c in the product */

/* the client's clock, moved on by the test (-Wl,--wrap=clock_gettime) */
static long g_skip_s;
int __real_clock_gettime(clockid_t id, struct timespec *ts);
int __wrap_clock_gettime(clockid_t id, struct timespec *ts);
int __wrap_clock_gettime(clockid_t id, struct timespec *ts) {
    int rc = __real_clock_gettime(id, ts);
    ts->tv_sec += g_skip_s;
    return rc;
}

static int g_listen = -1;
static int g_port = 0;
static int g_fail = 0;

static void check(const char *name, int ok) {
    printf("%s %s\n", ok ? "PASS" : "FAIL", name);
    if (!ok) g_fail++;
}

/* Reads one MQTT packet (blocking); returns its total length, 0 on close */
static size_t read_packet(int c, uint8_t *buf, size_t cap) {
    size_t have = 0;
    while (have < 2) {
        ssize_t n = recv(c, buf + have, 2 - have, 0);
        if (n <= 0) return 0;
        have += (size_t)n;
    }
    size_t rem = 0, mult = 1, i = 1;
    for (;;) {
        rem += (size_t)(buf[i] & 127) * mult;
        mult *= 128;
        if (!(buf[i] & 128)) break;
        i++;
        while (have <= i) {
            ssize_t n = recv(c, buf + have, 1, 0);
            if (n <= 0) return 0;
            have += (size_t)n;
        }
    }
    size_t total = i + 1 + rem;
    if (total > cap) return 0;
    while (have < total) {
        ssize_t n = recv(c, buf + have, total - have, 0);
        if (n <= 0) return 0;
        have += (size_t)n;
    }
    return total;
}

static int accept_and_connack(void) {
    int c = accept(g_listen, NULL, NULL);
    if (c < 0) return -1;
    struct timeval tv = {3, 0}; /* a test that fails must not hang */
    setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    uint8_t buf[512];
    if (!read_packet(c, buf, sizeof(buf)) || buf[0] != 0x10) {
        close(c);
        return -1;
    }
    const uint8_t ack[4] = {0x20, 0x02, 0x00, 0x00};
    send(c, ack, sizeof(ack), 0);
    return c;
}

/* ---- 1. order: SUBSCRIBE, birth PUBLISH, then what the main loop publishes ---- */
static uint8_t g_types[8];
static int g_ntypes;

static void *broker_order(void *arg) {
    (void)arg;
    int c = accept_and_connack();
    if (c < 0) return NULL;
    static uint8_t buf[8192];
    while (g_ntypes < 3) {
        size_t n = read_packet(c, buf, sizeof(buf));
        if (!n) break;
        g_types[g_ntypes++] = buf[0] & 0xF0;
    }
    usleep(100000);
    close(c);
    return NULL;
}

/* ---- 2. a 40 KB publish read slowly by the broker ---- */
static size_t g_big_len;
static int g_big_ok;

static void *broker_big(void *arg) {
    size_t want = *(size_t *)arg;
    int c = accept_and_connack();
    if (c < 0) return NULL;
    usleep(300000); /* let the client's send buffer fill up */
    uint8_t *buf = malloc(want + 64);
    size_t n = buf ? read_packet(c, buf, want + 64) : 0;
    g_big_len = n;
    if (n && (buf[0] & 0xF0) == 0x30) {
        size_t tl = ((size_t)buf[4] << 8) | buf[5]; /* 3 length bytes for this size */
        const uint8_t *pl = buf + 6 + tl + 2;        /* QoS 1: packet id */
        size_t plen = n - (size_t)(pl - buf);
        g_big_ok = plen == want;
        for (size_t i = 0; g_big_ok && i < plen; i++) g_big_ok = pl[i] == (uint8_t)('a' + i % 26);
    }
    free(buf);
    usleep(100000);
    close(c);
    return NULL;
}

/* ---- 3. stale partial packet after mqtt_disconnect() ---- */
static char g_got_topic[128];
static void on_msg(const char *topic, const char *payload, size_t len, void *ud) {
    (void)payload;
    (void)len;
    (void)ud;
    snprintf(g_got_topic, sizeof(g_got_topic), "%s", topic);
}

static int g_stage;

static void *broker_partial(void *arg) {
    (void)arg;
    /* first connection: CONNACK, the SUBSCRIBE, then 3 bytes of a PUBLISH that never completes */
    int c = accept_and_connack();
    if (c < 0) return NULL;
    uint8_t buf[512];
    read_packet(c, buf, sizeof(buf));
    const uint8_t partial[3] = {0x30, 0x7F, 0x00};
    send(c, partial, sizeof(partial), 0);
    for (int i = 0; i < 300 && g_stage < 1; i++) usleep(10000);
    close(c);
    /* second connection: CONNACK, the SUBSCRIBE, then one whole PUBLISH on t/x */
    c = accept_and_connack();
    if (c < 0) return NULL;
    read_packet(c, buf, sizeof(buf));
    const uint8_t pub[] = {0x30, 0x07, 0x00, 0x03, 't', '/', 'x', 'h', 'i'};
    send(c, pub, sizeof(pub), 0);
    for (int i = 0; i < 300 && g_stage < 2; i++) usleep(10000);
    close(c);
    return NULL;
}

/* ---- 4. the end of a session ---- */
static volatile int g_deaf_done;
static char g_end[4][32]; /* the packets after the SUBSCRIBE: "will" or the type in hex */
static int g_nend;

static void *broker_end(void *arg) {
    (void)arg;
    int c = accept_and_connack();
    if (c < 0) return NULL;
    uint8_t buf[512];
    read_packet(c, buf, sizeof(buf));
    size_t n;
    while (g_nend < 4 && (n = read_packet(c, buf, sizeof(buf))) > 0) {
        const uint8_t will[] = {0x31, 0x11, 0x00, 0x08, 't', '/', 's', 't', 'a', 't', 'u', 's',
                                'o', 'f', 'f', 'l', 'i', 'n', 'e'};
        if (n == sizeof(will) && memcmp(buf, will, n) == 0) snprintf(g_end[g_nend++], sizeof(g_end[0]), "will");
        else snprintf(g_end[g_nend++], sizeof(g_end[0]), "%02x", buf[0]);
    }
    close(c);
    return NULL;
}

static void *broker_deaf(void *arg) {
    (void)arg;
    int c = accept_and_connack();
    if (c < 0) return NULL;
    for (int i = 0; i < 500 && !g_deaf_done; i++) usleep(10000);
    close(c);
    return NULL;
}

/* Fills the send buffer of the client's socket, found by its peer (the listener's port) */
static int fill_client_socket(void) {
    for (int fd = 3; fd < 64; fd++) {
        struct sockaddr_in a;
        socklen_t al = sizeof(a);
        if (getpeername(fd, (struct sockaddr *)&a, &al) != 0 || ntohs(a.sin_port) != g_port) continue;
        static const uint8_t junk[4096];
        while (send(fd, junk, sizeof(junk), MSG_DONTWAIT | MSG_NOSIGNAL) > 0) {}
        usleep(200000); /* what the broker's side still takes */
        while (send(fd, junk, sizeof(junk), MSG_DONTWAIT | MSG_NOSIGNAL) > 0) {}
        return 1;
    }
    return 0;
}

/* ---- 5. received packets larger than the receive buffer ---- */
#define MAX_GOT 8
static char g_got[MAX_GOT][64];
static int g_ngot;
static void on_any(const char *topic, const char *payload, size_t len, void *ud) {
    (void)ud;
    if (g_ngot < MAX_GOT) snprintf(g_got[g_ngot++], sizeof(g_got[0]), "%s=%.*s", topic, (int)(len < 16 ? len : 16), payload);
}

static int g_puback_id = -1;
static volatile int g_big_stage;

/* A QoS 1 PUBLISH on t/x with plen payload bytes from fill(); returns its length */
static size_t build_publish(uint8_t *out, size_t plen, uint8_t fill) {
    size_t rem = 2 + 3 + 2 + plen; /* topic length, "t/x", packet id, payload */
    uint8_t *p = out;
    *p++ = 0x32;
    size_t r = rem;
    do {
        uint8_t d = (uint8_t)(r % 128);
        r /= 128;
        if (r) d |= 0x80;
        *p++ = d;
    } while (r);
    *p++ = 0; *p++ = 3; *p++ = 't'; *p++ = '/'; *p++ = 'x';
    *p++ = 0x12; *p++ = 0x34; /* packet id 0x1234 */
    memset(p, fill, plen);
    return (size_t)(p - out) + plen;
}

static void send_all_test(int c, const uint8_t *b, size_t n) {
    while (n > 0) {
        ssize_t w = send(c, b, n, MSG_NOSIGNAL);
        if (w <= 0) return;
        b += w;
        n -= (size_t)w;
    }
}

static void *broker_oversize(void *arg) {
    size_t plen = *(size_t *)arg;
    int c = accept_and_connack();
    if (c < 0) return NULL;
    uint8_t small[512];
    read_packet(c, small, sizeof(small)); /* SUBSCRIBE */
    uint8_t *big = malloc(plen + 16);
    size_t blen = build_publish(big, plen, 'a');
    /* a whole PUBLISH (topic t/i) where the 8 KB buffer ends: it is payload, not a packet */
    const uint8_t inj[] = {0x30, 0x07, 0x00, 0x03, 't', '/', 'i', 'n', 'j'};
    if (blen > 8192 + sizeof(inj)) memcpy(big + 8192, inj, sizeof(inj));
    send_all_test(c, big, blen);
    free(big);
    const uint8_t ok[] = {0x30, 0x07, 0x00, 0x03, 't', '/', 'x', 'o', 'k'};
    send_all_test(c, ok, sizeof(ok));
    struct timeval tv = {0, 300000};
    setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    for (int i = 0; i < 20 && g_puback_id < 0; i++) {
        size_t n = read_packet(c, small, sizeof(small));
        if (n == 4 && small[0] == 0x40) g_puback_id = (small[2] << 8) | small[3];
    }
    for (int i = 0; i < 300 && !g_big_stage; i++) usleep(10000);
    close(c);
    return NULL;
}

static void *broker_badlen(void *arg) {
    (void)arg;
    int c = accept_and_connack();
    if (c < 0) return NULL;
    uint8_t small[512];
    read_packet(c, small, sizeof(small));
    const uint8_t bad[] = {0x30, 0xFF, 0xFF, 0xFF, 0xFF, 0x01, 0x00};
    send_all_test(c, bad, sizeof(bad));
    for (int i = 0; i < 300 && !g_big_stage; i++) usleep(10000);
    close(c);
    return NULL;
}

static void run_oversize(const char *name, size_t plen) {
    pthread_t t;
    g_ngot = 0;
    g_puback_id = -1;
    g_big_stage = 0;
    pthread_create(&t, NULL, broker_oversize, &plen);
    mqtt_init("127.0.0.1", g_port, "io-test", "", "");
    mqtt_subscribe("t/#", on_any, NULL);
    mqtt_set_birth("", NULL, 0);
    mqtt_connect();
    for (int i = 0; i < 2000 && g_ngot == 0; i++) {
        if (mqtt_tick() == 0) usleep(1000);
    }
    for (int i = 0; i < 20; i++) { /* anything else that would follow */
        mqtt_tick();
        usleep(5000);
    }
    char what[160];
    snprintf(what, sizeof(what), "%s: only the next message delivered (got %d: %s)", name, g_ngot,
             g_ngot ? g_got[0] : "nothing");
    check(what, g_ngot == 1 && strcmp(g_got[0], "t/x=ok") == 0);
    snprintf(what, sizeof(what), "%s: dropped QoS 1 publish acknowledged", name);
    for (int i = 0; i < 100 && g_puback_id < 0; i++) usleep(10000);
    check(what, g_puback_id == 0x1234);
    snprintf(what, sizeof(what), "%s: still connected", name);
    check(what, mqtt_is_connected());
    g_big_stage = 1;
    pthread_join(t, NULL);
    mqtt_disconnect();
}

/* ---- 5. the broker answers one ping, then nothing more ---- */
static volatile int g_pings;

static void *broker_vanishes(void *arg) {
    (void)arg;
    int c = accept_and_connack();
    if (c < 0) return NULL;
    uint8_t buf[512];
    read_packet(c, buf, sizeof(buf)); /* SUBSCRIBE */
    while (g_pings < 2 && read_packet(c, buf, sizeof(buf))) {
        if (buf[0] != 0xC0) continue;
        const uint8_t pong[2] = {0xD0, 0x00};
        if (g_pings == 0) send(c, pong, sizeof(pong), 0);
        g_pings++;
    }
    for (int i = 0; i < 300 && !g_big_stage; i++) usleep(10000);
    close(c);
    return NULL;
}

static void wait_pings(int n) {
    for (int i = 0; i < 200 && g_pings < n; i++) usleep(10000);
    usleep(50000); /* the answer reaches the client's socket */
}

int main(void) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    g_listen = socket(AF_INET, SOCK_STREAM, 0);
    int small = 2048;
    setsockopt(g_listen, SOL_SOCKET, SO_RCVBUF, &small, sizeof(small)); /* inherited by accept */
    socklen_t al = sizeof(a);
    if (g_listen < 0 || bind(g_listen, (struct sockaddr *)&a, sizeof(a)) < 0 || listen(g_listen, 4) < 0 ||
        getsockname(g_listen, (struct sockaddr *)&a, &al) < 0) {
        perror("listener");
        return 1;
    }
    g_port = ntohs(a.sin_port);

    /* 1 */
    pthread_t t;
    pthread_create(&t, NULL, broker_order, NULL);
    mqtt_init("127.0.0.1", g_port, "io-test", "", "");
    mqtt_subscribe("t/cmd", on_msg, NULL);
    mqtt_set_birth("t/status", "online", 1);
    mqtt_connect_async();
    for (int i = 0; i < 200 && !mqtt_is_connected(); i++) usleep(5000);
    check("connection announced", mqtt_is_connected());
    mqtt_publish("t/state", "x", 0); /* what the main loop sends as soon as it sees the connection */
    pthread_join(t, NULL);
    check("broker got SUBSCRIBE, then the birth, then the main loop's publish",
          g_ntypes == 3 && g_types[0] == 0x80 && g_types[1] == 0x30 && g_types[2] == 0x30);
    mqtt_disconnect();

    /* 2 */
    size_t want = 40000;
    char *payload = malloc(want);
    for (size_t i = 0; i < want; i++) payload[i] = (char)('a' + i % 26);
    pthread_create(&t, NULL, broker_big, &want);
    mqtt_init("127.0.0.1", g_port, "io-test", "", "");
    mqtt_set_birth("", NULL, 0);
    check("connect for the large publish", mqtt_connect() == 0 && mqtt_is_connected());
    int rc = mqtt_publish_ex("t/big", payload, want, 1, 1);
    pthread_join(t, NULL);
    check("40 KB publish sent whole to a slow reader", rc == 0 && g_big_ok);
    check("still connected after the large publish", mqtt_is_connected());
    mqtt_disconnect();
    free(payload);

    /* 3 */
    pthread_create(&t, NULL, broker_partial, NULL);
    mqtt_init("127.0.0.1", g_port, "io-test", "", "");
    mqtt_subscribe("t/x", on_msg, NULL);
    mqtt_connect();
    for (int i = 0; i < 20; i++) {
        mqtt_tick();
        usleep(10000);
    }
    mqtt_disconnect(); /* e.g. the settings were saved: the partial packet stays behind */
    g_stage = 1;
    mqtt_connect();
    for (int i = 0; i < 50 && !g_got_topic[0]; i++) {
        mqtt_tick();
        usleep(10000);
    }
    g_stage = 2;
    pthread_join(t, NULL);
    check("message after a reconnect delivered (no stale bytes in front)", strcmp(g_got_topic, "t/x") == 0);
    mqtt_disconnect();

    /* 4 */
    pthread_create(&t, NULL, broker_end, NULL);
    mqtt_init("127.0.0.1", g_port, "io-test", "", "");
    mqtt_subscribe("t/x", on_msg, NULL);
    mqtt_set_lwt("t/status", "offline", 1);
    mqtt_connect();
    mqtt_end_session();
    pthread_join(t, NULL);
    check("the end of a session: the last will, then DISCONNECT",
          g_nend == 2 && strcmp(g_end[0], "will") == 0 && strcmp(g_end[1], "e0") == 0);
    check("the end of a session disconnects", !mqtt_is_connected());

    pthread_create(&t, NULL, broker_deaf, NULL);
    mqtt_connect();
    int filled = mqtt_is_connected() && fill_client_socket();
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    mqtt_end_session();
    clock_gettime(CLOCK_MONOTONIC, &t1);
    long ms = (long)(t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_nsec - t0.tv_nsec) / 1000000;
    check("the end of a session does not wait for a broker that takes nothing", filled && ms < 1000 && !mqtt_is_connected());
    g_deaf_done = 1;
    pthread_join(t, NULL);

    /* 5 */
    run_oversize("11 KB publish (2048-timing raw IR command)", 11300);
    run_oversize("2.1 MB publish (4-byte length)", 2100000);
    g_big_stage = 0;
    pthread_create(&t, NULL, broker_badlen, NULL);
    mqtt_init("127.0.0.1", g_port, "io-test", "", "");
    mqtt_set_birth("", NULL, 0);
    mqtt_subscribe("t/#", on_any, NULL);
    mqtt_connect();
    for (int i = 0; i < 100 && mqtt_is_connected(); i++) {
        mqtt_tick();
        usleep(5000);
    }
    check("invalid length field ends the connection", !mqtt_is_connected());
    g_big_stage = 1;
    pthread_join(t, NULL);
    mqtt_disconnect();

    /* 5 */
    g_big_stage = 0;
    pthread_create(&t, NULL, broker_vanishes, NULL);
    mqtt_init("127.0.0.1", g_port, "io-test", "", "");
    mqtt_subscribe("t/#", on_any, NULL);
    mqtt_connect();
    g_skip_s += 31;
    mqtt_tick();
    wait_pings(1);
    g_skip_s += 31; /* the main loop was busy: the answer waits in the socket */
    mqtt_tick();
    check("an answered ping keeps the connection", g_pings == 1 && mqtt_is_connected());
    mqtt_tick();
    wait_pings(2);
    g_skip_s += 20;
    mqtt_tick();
    check("a ping may take a while", g_pings == 2 && mqtt_is_connected());
    g_skip_s += 11;
    mqtt_tick();
    check("a broker that no longer answers is given up", !mqtt_is_connected());
    g_big_stage = 1;
    pthread_join(t, NULL);
    mqtt_disconnect();

    close(g_listen);
    printf("%s\n", g_fail ? "MQTT client I/O: FAILED" : "MQTT client I/O: all passed");
    return g_fail ? 1 : 0;
}
