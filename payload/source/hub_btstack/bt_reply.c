/* hub_btstack's request replies and link events to hub_daemon (bt_reply.h) */
#include "bt_reply.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

uint32_t g_bt_req_cur = 0;
uint32_t g_pending_wake_req = 0;
uint32_t g_wake_key_taken_req = 0;

static uint32_t bt_reply_mono_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)((unsigned long long)ts.tv_sec * 1000ULL + (unsigned long long)ts.tv_nsec / 1000000ULL);
}
uint32_t (*bt_reply_clock)(void) = bt_reply_mono_ms;

/* ---- the socket ---- */
static int s_brq_fd = -1;
static unsigned s_brq_sent, s_brq_lost;
void (*bt_reply_log)(const char *msg);
const char *bt_reply_instance;
/* replies lost to a full hub_daemon socket: logged at once, then at most every BRQ_FULL_LOG_MS */
#define BRQ_FULL_LOG_MS 10000
static unsigned s_brq_full_quiet;
static uint32_t s_brq_full_log_ms;
static bool s_brq_full_logged;

static void brq_note_full(void) {
    s_brq_full_quiet++;
    uint32_t now = bt_reply_clock();
    if (s_brq_full_logged && (uint32_t)(now - s_brq_full_log_ms) < BRQ_FULL_LOG_MS) return;
    if (bt_reply_log) {
        char msg[128];
        snprintf(msg, sizeof(msg), "Replies to hub_daemon lost: its socket is full (%u since the last such line)",
                 s_brq_full_quiet);
        bt_reply_log(msg);
    }
    s_brq_full_quiet = 0;
    s_brq_full_log_ms = now;
    s_brq_full_logged = true;
}

static void brq_reply_send(const char *line) {
    if (s_brq_fd < 0) {
        s_brq_fd = socket(AF_UNIX, SOCK_DGRAM, 0);
        if (s_brq_fd < 0) {
            s_brq_lost++;
            return;
        }
        fcntl(s_brq_fd, F_SETFD, FD_CLOEXEC);
        fcntl(s_brq_fd, F_SETFL, fcntl(s_brq_fd, F_GETFL, 0) | O_NONBLOCK);
    }
    struct sockaddr_un sun;
    memset(&sun, 0, sizeof(sun));
    sun.sun_family = AF_UNIX;
    strncpy(sun.sun_path, BT_REPLY_SOCK, sizeof(sun.sun_path) - 1);
    /* never waits: no hub_daemon (an older one binds no socket) or a full socket loses the line.
     * A full socket is logged: hub_daemon then waits for a reply that never comes. */
    if (sendto(s_brq_fd, line, strlen(line), MSG_DONTWAIT | MSG_NOSIGNAL, (struct sockaddr *)&sun, sizeof(sun)) < 0) {
        s_brq_lost++;
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == ENOBUFS) brq_note_full();
    } else {
        s_brq_sent++;
    }
}

unsigned bt_reply_sent_count(void) { return s_brq_sent; }
unsigned bt_reply_lost_count(void) { return s_brq_lost; }

/* ---- requests ---- */
enum { BRQ_REQ_FREE = 0, BRQ_REQ_OPEN, BRQ_REQ_WAITING, BRQ_REQ_WAKE };
typedef struct {
    uint32_t id;
    uint8_t state;
    bool taken;          /* accepted without a report now (text) */
    uint16_t produced;   /* reports queued for it */
    uint16_t sent;       /* of those, taken by the stack */
    uint32_t since_ms;
    char addr[18];
} brq_bt_req_t;

static brq_bt_req_t s_brq_req[BT_REQ_MAX];
static uint32_t s_brq_next_id; /* req= of the TARGET line, for the next command line */

static brq_bt_req_t *brq_req_find(uint32_t id) {
    if (!id) return NULL;
    for (int i = 0; i < BT_REQ_MAX; i++) {
        if (s_brq_req[i].state != BRQ_REQ_FREE && s_brq_req[i].id == id) return &s_brq_req[i];
    }
    return NULL;
}

static void brq_req_free(brq_bt_req_t *r) {
    if (r->id && r->id == g_pending_wake_req) g_pending_wake_req = 0;
    if (r->id && r->id == g_wake_key_taken_req) g_wake_key_taken_req = 0;
    memset(r, 0, sizeof(*r));
}

static void brq_req_ack(brq_bt_req_t *r) {
    char line[64];
    snprintf(line, sizeof(line), "ACK %u %.17s", (unsigned)r->id, r->addr[0] ? r->addr : "-");
    brq_reply_send(line);
    brq_req_free(r);
}

static void brq_req_nack(brq_bt_req_t *r, const char *why) {
    char line[64];
    snprintf(line, sizeof(line), "NACK %u %s", (unsigned)r->id, why ? why : "not_sent");
    brq_reply_send(line);
    brq_req_free(r);
}

/* Requests waiting past their limit are answered timeout (a kept key: no_link; it is stale after
 * 10 s anyway, bt_wake_key.h, so it never goes out after that). An entry is OPEN only while its
 * line is handled: one still OPEN later was left behind and is answered not_sent. */
static void brq_req_sweep(uint32_t now) {
    for (int i = 0; i < BT_REQ_MAX; i++) {
        brq_bt_req_t *r = &s_brq_req[i];
        uint32_t age = (uint32_t)(now - r->since_ms);
        if (r->state == BRQ_REQ_WAITING && age >= BT_REQ_MAX_MS) {
            brq_req_nack(r, "timeout");
        } else if (r->state == BRQ_REQ_WAKE && age >= BT_REQ_WAKE_MAX_MS) {
            brq_req_nack(r, "no_link");
        } else if (r->state == BRQ_REQ_OPEN && r->id != g_bt_req_cur && age >= BT_REQ_MAX_MS) {
            brq_req_nack(r, "not_sent");
        }
    }
}

void bt_req_tick(void) {
    brq_req_sweep(bt_reply_clock());
}

static brq_bt_req_t *brq_req_slot(uint32_t now) {
    brq_req_sweep(now);
    brq_bt_req_t *oldest = NULL;
    for (int i = 0; i < BT_REQ_MAX; i++) {
        if (s_brq_req[i].state == BRQ_REQ_FREE) return &s_brq_req[i];
        if (s_brq_req[i].state != BRQ_REQ_OPEN && (!oldest || (int32_t)(s_brq_req[i].since_ms - oldest->since_ms) < 0)) oldest = &s_brq_req[i];
    }
    /* full: the request that waits longest is given up */
    if (!oldest) return NULL;
    brq_req_nack(oldest, "too_many");
    return oldest;
}

void bt_req_take(uint32_t id) {
    if (s_brq_next_id) {
        /* a second TARGET line before any command: the first request had no command */
        char line[48];
        snprintf(line, sizeof(line), "NACK %u not_sent", (unsigned)s_brq_next_id);
        brq_reply_send(line);
    }
    s_brq_next_id = id;
}

static void brq_req_open(uint32_t id) {
    uint32_t now = bt_reply_clock();
    /* the same id still in the table belongs to a hub_daemon that ran before (it restarted): its
     * reply would answer the new request, so it is dropped without one */
    for (brq_bt_req_t *old; (old = brq_req_find(id)) != NULL; ) brq_req_free(old);
    brq_bt_req_t *r = brq_req_slot(now);
    if (!r) {
        char line[48];
        snprintf(line, sizeof(line), "NACK %u too_many", (unsigned)id);
        brq_reply_send(line);
        return;
    }
    memset(r, 0, sizeof(*r));
    r->id = id;
    r->state = BRQ_REQ_OPEN;
    r->since_ms = now;
    g_bt_req_cur = id;
}

void bt_req_begin(void) {
    g_bt_req_cur = 0;
    uint32_t id = s_brq_next_id;
    s_brq_next_id = 0;
    if (id) brq_req_open(id);
}

void bt_req_begin_own(const char *action, const char *device, const char *command_id, const char *command,
                      const char *button) {
    static uint32_t s_own;
    uint32_t id = BT_REQ_OWN_ID | (s_own++ & ~BT_REQ_OWN_ID);
    char line[448];
    snprintf(line, sizeof(line), "KEY %u %s\t%.63s\t%.63s\t%.127s\t%.63s", (unsigned)id, action, device, command_id,
             command, button);
    brq_reply_send(line);
    brq_req_open(id);
}

void bt_req_drop_own(void) {
    brq_bt_req_t *r = brq_req_find(g_bt_req_cur);
    char line[32];
    snprintf(line, sizeof(line), "KEY %u none", (unsigned)g_bt_req_cur);
    g_bt_req_cur = 0;
    if (!r) return;
    brq_reply_send(line);
    brq_req_free(r);
}

void bt_req_end(bool known, bool link_up) {
    uint32_t id = g_bt_req_cur;
    g_bt_req_cur = 0;
    brq_bt_req_t *r = brq_req_find(id);
    if (!r || r->state != BRQ_REQ_OPEN) return; /* untracked, or answered already (a report dropped) */
    if (r->produced == 0) {
        if (r->taken) {
            brq_req_ack(r);
        } else if (g_pending_wake_req == id) {
            /* kept until the host's link opens (bt_wake_key.h): answered when it goes out */
            r->state = BRQ_REQ_WAKE;
        } else {
            brq_req_nack(r, !known ? "no_host" : !link_up ? "no_link" : "not_sent");
        }
        return;
    }
    if (r->sent >= r->produced) {
        brq_req_ack(r);
    } else {
        r->state = BRQ_REQ_WAITING;
    }
}

void bt_req_end_command(void) {
    uint32_t id = g_bt_req_cur;
    g_bt_req_cur = 0;
    brq_bt_req_t *r = brq_req_find(id);
    if (r && r->state == BRQ_REQ_OPEN) brq_req_ack(r);
}

uint32_t bt_req_note_report(bool on_target, const char *addr) {
    if (!g_bt_req_cur || !on_target) return 0;
    brq_bt_req_t *r = brq_req_find(g_bt_req_cur);
    if (!r || r->state != BRQ_REQ_OPEN) return 0;
    if (r->produced < 0xffff) r->produced++;
    if (!r->addr[0] && addr) snprintf(r->addr, sizeof(r->addr), "%s", addr);
    return r->id;
}

void bt_req_report_done(uint32_t tag, int ok, const char *why) {
    brq_bt_req_t *r = brq_req_find(tag);
    if (!r || (r->state != BRQ_REQ_OPEN && r->state != BRQ_REQ_WAITING)) return;
    if (!ok) {
        brq_req_nack(r, why);
        return;
    }
    if (r->sent < 0xffff) r->sent++;
    if (r->state == BRQ_REQ_WAITING && r->sent >= r->produced) brq_req_ack(r);
}

void bt_req_note_taken(void) {
    brq_bt_req_t *r = brq_req_find(g_bt_req_cur);
    if (r && r->state == BRQ_REQ_OPEN) r->taken = true;
}

void bt_req_nack(uint32_t id, const char *why) {
    brq_bt_req_t *r = brq_req_find(id);
    if (r) brq_req_nack(r, why);
}

void bt_req_resume(uint32_t id) {
    g_bt_req_cur = 0;
    brq_bt_req_t *r = brq_req_find(id);
    if (!r || r->state != BRQ_REQ_WAKE) return;
    r->state = BRQ_REQ_OPEN;
    r->since_ms = bt_reply_clock();
    g_bt_req_cur = id;
}

/* ---- link events ---- */
#define BRQ_LINK_HOSTS 4
static bt_reply_link_t s_brq_last[BRQ_LINK_HOSTS];
static int s_brq_nlast;
static uint32_t s_brq_seq;

static const char *brq_end_name(uint8_t end) {
    /* BT_LINK_END_* of bt_status_json.h: none, host, hub, timeout, failed */
    static const char *const names[] = {"none", "host", "hub", "timeout", "failed"};
    return end < sizeof(names) / sizeof(names[0]) ? names[end] : "none";
}

/* " inst=<id>" at the end of a link line, with more than one adapter */
static void brq_inst_tag(char *line, size_t size) {
    if (!bt_reply_instance) return;
    size_t len = strlen(line);
    if (len < size) snprintf(line + len, size - len, " inst=%.8s", bt_reply_instance);
}

static void brq_hello_send(void) {
    char line[48 + BRQ_LINK_HOSTS * 56];
    int len = snprintf(line, sizeof(line), "HELLO %ld %d %u %d", (long)getpid(), BT_REPLY_PROTO, (unsigned)++s_brq_seq, s_brq_nlast);
    for (int i = 0; i < s_brq_nlast && len > 0 && len < (int)sizeof(line); i++) {
        len += snprintf(line + len, sizeof(line) - (size_t)len, " %.17s %s %s %llu", s_brq_last[i].addr,
                        s_brq_last[i].connected ? "up" : "down", brq_end_name(s_brq_last[i].end), s_brq_last[i].ms);
    }
    if (bt_reply_instance && len > 0 && len < (int)sizeof(line))
        snprintf(line + len, sizeof(line) - (size_t)len, " inst=%.8s", bt_reply_instance);
    brq_reply_send(line);
}

void bt_reply_init(void) {
    s_brq_nlast = 0;
    brq_hello_send();
}

void bt_reply_hello(void) {
    brq_hello_send();
}

static void brq_link_send(const bt_reply_link_t *l) {
    char line[96];
    if (l->connected) {
        snprintf(line, sizeof(line), "LINK_UP %.17s %llu %u", l->addr, l->ms, (unsigned)++s_brq_seq);
    } else {
        snprintf(line, sizeof(line), "LINK_DOWN %.17s %s %llu %u", l->addr, brq_end_name(l->end), l->ms, (unsigned)++s_brq_seq);
    }
    brq_inst_tag(line, sizeof(line));
    brq_reply_send(line);
}

void bt_reply_links(const bt_reply_link_t *links, int n) {
    if (n > BRQ_LINK_HOSTS) n = BRQ_LINK_HOSTS;
    for (int i = 0; i < s_brq_nlast; i++) {
        bool kept = false;
        for (int j = 0; j < n && !kept; j++) kept = strcmp(links[j].addr, s_brq_last[i].addr) == 0;
        if (!kept) {
            char line[64];
            snprintf(line, sizeof(line), "LINK_GONE %.17s %u", s_brq_last[i].addr, (unsigned)++s_brq_seq);
            brq_inst_tag(line, sizeof(line));
            brq_reply_send(line);
        }
    }
    for (int j = 0; j < n; j++) {
        const bt_reply_link_t *prev = NULL;
        for (int i = 0; i < s_brq_nlast && !prev; i++) {
            if (strcmp(s_brq_last[i].addr, links[j].addr) == 0) prev = &s_brq_last[i];
        }
        bool changed = !prev || prev->connected != links[j].connected || prev->ms != links[j].ms ||
                       (!links[j].connected && prev->end != links[j].end);
        if (changed) brq_link_send(&links[j]);
    }
    memcpy(s_brq_last, links, sizeof(bt_reply_link_t) * (size_t)n);
    s_brq_nlast = n;
}
