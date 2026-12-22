/* Bluetooth acknowledgements, hub_daemon's side (bt_ack.h) */
#include "bt_ack.h"
#include "hw_action.h" /* HW_BTN_ACTION_* */
#include "mono_cond.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>


/* Requests kept for a reply: one per Bluetooth line in flight. A remote key's request lives until
 * its reply (milliseconds; a kept wake key a few seconds); the oldest is reused when all are taken. */
#define REQ_MAX 32
/* A request kept by a waiter that never released it is reused after this long (a test build sets
 * a short one) */
#ifndef REQ_KEPT_MAX_MS
#define REQ_KEPT_MAX_MS 60000
#endif

typedef struct {
    uint32_t id;
    int used;
    int kept;      /* a caller waits or will read it (bt_ack_track_begin) */
    int log_nack;
    bt_ack_state_t state;
    long long start_ms;
    char label[64];
    char reason[16];
    char addr[18];
    bt_ack_done_fn done; /* NULL: none, or called */
    void *done_arg;
} req_t;

static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t s_cond;
static pthread_once_t s_cond_once = PTHREAD_ONCE_INIT;
static void cond_init(void) { mono_cond_init(&s_cond); }
static req_t s_req[REQ_MAX];
static uint32_t s_next_id;

/* the hub_btstack that said HELLO */
static int s_fd = -1;
static long s_pid;          /* 0: none (no HELLO, or it is gone) */
static unsigned long s_seq; /* sequence number of its last HELLO or link event */
/* link_sync (the reader thread alone uses these): wanted after a lost event, sent at most once a
 * second; every 5 s while no HELLO is known (one missed at a start), every 30 s anyway (a lost
 * last event shows no gap) */
static long long s_sync_ms;
static int s_sync_wanted;
#define SYNC_MIN_MS 1000
static long long s_sync_no_hello_ms = 5000;
static long long s_sync_every_ms = 30000;
/* NACK log lines: at most one per 5 s, the others counted (reader thread only) */
static long long s_nack_every_ms = 5000;
static long long s_nack_log_ms;
static int s_nack_quiet;
static char s_nack_line[192];
static bt_ack_link_t s_links[BT_ACK_LINKS_MAX];
static int s_nlinks;
static bt_ack_links_fn s_listener;
static bt_ack_key_fn s_key_listener;
static bt_ack_done_fn s_key_done;
static long long s_reply_max_ms = BT_ACK_REPLY_MAX_MS;

static __thread int t_keep_next;
static __thread uint32_t t_last_id;

static long long mono_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000LL + ts.tv_nsec / 1000000;
}

void bt_ack_set_links_listener(bt_ack_links_fn fn) {
    s_listener = fn;
}

void bt_ack_set_key_listener(bt_ack_key_fn listener, bt_ack_done_fn fn) {
    s_key_listener = listener;
    s_key_done = fn;
}

int bt_ack_active(void) {
    pthread_mutex_lock(&s_lock);
    int on = s_pid != 0;
    pthread_mutex_unlock(&s_lock);
    return on;
}

/* ---- requests ---- */

static req_t *find_req(uint32_t id) {
    if (!id) return NULL;
    for (int i = 0; i < REQ_MAX; i++) {
        if (s_req[i].used && s_req[i].id == id) return &s_req[i];
    }
    return NULL;
}

static void copy_result(const req_t *r, bt_ack_result_t *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    if (!r) {
        out->state = BT_ACK_GONE;
        return;
    }
    out->state = r->state;
    snprintf(out->reason, sizeof(out->reason), "%s", r->reason);
    snprintf(out->addr, sizeof(out->addr), "%s", r->addr);
}

/* The request is over as far as its fn is concerned. Called with s_lock held. */
static void req_done(req_t *r) {
    bt_ack_done_fn fn = r->done;
    if (!fn) return;
    bt_ack_result_t res;
    copy_result(r, &res);
    r->done = NULL;
    fn(r->done_arg, &res);
}

/* An empty slot; NULL: every request is kept by a waiter. Called with s_lock held. */
static req_t *req_slot(long long now) {
    req_t *oldest = NULL;
    for (int i = 0; i < REQ_MAX; i++) {
        req_t *r = &s_req[i];
        if (!r->used) return r;
        /* reusable: nobody reads it (it waits for a reply only for the log and its fn), or a
         * reader forgot it long ago */
        if ((!r->kept || now - r->start_ms >= REQ_KEPT_MAX_MS) && (!oldest || r->start_ms < oldest->start_ms)) oldest = r;
    }
    if (oldest) {
        req_done(oldest);
        memset(oldest, 0, sizeof(*oldest));
    }
    return oldest;
}

const char *bt_ack_reason_text(const char *r) {
    if (!r) return "not sent";
    if (strcmp(r, "no_host") == 0) return "its host cannot be used";
    if (strcmp(r, "no_link") == 0) return "host not connected";
    if (strcmp(r, "link_closed") == 0) return "the host's link closed before it went out";
    if (strcmp(r, "queue_full") == 0) return "the host's report queue was full";
    if (strcmp(r, "refused") == 0) return "refused by the Bluetooth stack";
    if (strcmp(r, "not_sent") == 0) return "nothing to send for it";
    if (strcmp(r, "timeout") == 0) return "still waiting after 5 s";
    if (strcmp(r, "too_many") == 0) return "too many Bluetooth requests waiting";
    return "not sent";
}

uint32_t bt_ack_begin(const char *label, int log_nack) {
    int keep = t_keep_next;
    t_keep_next = 0;
    pthread_mutex_lock(&s_lock);
    if (!s_pid) {
        pthread_mutex_unlock(&s_lock);
        return 0;
    }
    long long now = mono_ms();
    req_t *slot = req_slot(now);
    if (!slot) {
        /* every request is kept by a waiter: this one goes untracked */
        pthread_mutex_unlock(&s_lock);
        return 0;
    }
    s_next_id = (s_next_id + 1) & ~BT_ACK_OWN_ID;
    if (s_next_id == 0) s_next_id = 1;
    slot->id = s_next_id;
    slot->used = 1;
    slot->kept = keep;
    slot->log_nack = log_nack;
    slot->state = BT_ACK_PENDING;
    slot->start_ms = now;
    snprintf(slot->label, sizeof(slot->label), "%s", label ? label : "");
    uint32_t id = slot->id;
    pthread_mutex_unlock(&s_lock);
    /* only the line that took the keep flag is the tracked call's request: a later line of the
     * same call is not kept, and its slot goes with its reply */
    if (keep) t_last_id = id;
    return id;
}

void bt_ack_on_done(uint32_t id, bt_ack_done_fn fn, void *arg) {
    pthread_mutex_lock(&s_lock);
    req_t *r = find_req(id);
    if (r) {
        r->done = fn;
        r->done_arg = arg;
    }
    pthread_mutex_unlock(&s_lock);
    if (!r && fn) { /* its slot is taken already, or hub_btstack is gone */
        bt_ack_result_t res;
        copy_result(NULL, &res);
        fn(arg, &res);
    }
}

int bt_ack_cancel(uint32_t id) {
    pthread_mutex_lock(&s_lock);
    req_t *r = find_req(id);
    int open = r && r->done;
    if (r) memset(r, 0, sizeof(*r));
    pthread_mutex_unlock(&s_lock);
    if (t_last_id == id) t_last_id = 0;
    return open;
}

void bt_ack_track_begin(void) {
    t_keep_next = 1;
    t_last_id = 0;
}

uint32_t bt_ack_track_end(void) {
    t_keep_next = 0;
    uint32_t id = t_last_id;
    t_last_id = 0;
    return id;
}

bt_ack_state_t bt_ack_wait(uint32_t id, int timeout_ms, bt_ack_result_t *out) {
    pthread_once(&s_cond_once, cond_init);
    struct timespec until = mono_deadline(timeout_ms < 0 ? 0 : timeout_ms);
    pthread_mutex_lock(&s_lock);
    req_t *r = find_req(id);
    while (r && r->state == BT_ACK_PENDING) {
        int rc = pthread_cond_timedwait(&s_cond, &s_lock, &until);
        r = find_req(id); /* the lock was let go: the slot may have changed */
        if (rc == ETIMEDOUT) break;
    }
    copy_result(r, out);
    bt_ack_state_t st = r ? r->state : BT_ACK_GONE;
    pthread_mutex_unlock(&s_lock);
    return st;
}

bt_ack_state_t bt_ack_peek(uint32_t id, bt_ack_result_t *out) {
    pthread_mutex_lock(&s_lock);
    req_t *r = find_req(id);
    copy_result(r, out);
    bt_ack_state_t st = r ? r->state : BT_ACK_GONE;
    pthread_mutex_unlock(&s_lock);
    return st;
}

void bt_ack_release(uint32_t id) {
    pthread_mutex_lock(&s_lock);
    req_t *r = find_req(id);
    if (r) {
        if (r->state == BT_ACK_PENDING) {
            r->kept = 0; /* the reply still comes for the log, then the slot goes */
        } else {
            memset(r, 0, sizeof(*r));
        }
    }
    pthread_mutex_unlock(&s_lock);
}

/* A reply. Called with s_lock held. */
static void resolve(uint32_t id, bt_ack_state_t st, const char *reason, const char *addr) {
    pthread_once(&s_cond_once, cond_init);
    req_t *r = find_req(id);
    /* a kept request marked gone by a new hub_btstack's HELLO may still be answered by it: a key
     * written to the new process just before its HELLO was read (a few ms after a restart) */
    if (!r || (r->state != BT_ACK_PENDING && !(r->state == BT_ACK_GONE && r->kept))) return;
    r->state = st;
    snprintf(r->reason, sizeof(r->reason), "%s", reason ? reason : "");
    snprintf(r->addr, sizeof(r->addr), "%s", addr ? addr : "");
    if (st == BT_ACK_NACKED && r->log_nack && !s_nack_line[0]) {
        /* printed by the reader once the lock is let go (handle_line) */
        snprintf(s_nack_line, sizeof(s_nack_line), "Bluetooth key %s not sent: %s (%s)",
                 r->label[0] ? r->label : "(unnamed)", bt_ack_reason_text(r->reason), r->reason);
    }
    req_done(r);
    if (!r->kept) memset(r, 0, sizeof(*r));
    pthread_cond_broadcast(&s_cond);
}

/* hub_btstack stopped or restarted: its requests get no reply. Called with s_lock held. */
static void requests_gone(void) {
    pthread_once(&s_cond_once, cond_init);
    for (int i = 0; i < REQ_MAX; i++) {
        req_t *r = &s_req[i];
        if (!r->used || r->state != BT_ACK_PENDING) continue;
        r->state = BT_ACK_GONE;
        req_done(r);
        if (!r->kept) memset(r, 0, sizeof(*r));
    }
    pthread_cond_broadcast(&s_cond);
}

/* The requests whose reply does not come (reader thread): the slot stays for a late one */
static void replies_overdue(void) {
    long long now = mono_ms();
    pthread_mutex_lock(&s_lock);
    for (int i = 0; i < REQ_MAX; i++) {
        if (s_req[i].used && now - s_req[i].start_ms >= s_reply_max_ms) req_done(&s_req[i]);
    }
    pthread_mutex_unlock(&s_lock);
}

/* "KEY <id> <press|release|tap>\t<device>\t<commandId>\t<command>\t<button>", then the ACK or
 * NACK of <id> as for a request of hub_daemon; "KEY <id> none": the key goes another way */
static void own_key(char *line) {
    char *f[5];
    int n = 0;
    line[strcspn(line, "\r\n")] = '\0';
    for (char *p = line; p && n < 5; n++) {
        f[n] = p;
        p = strchr(p, '\t');
        if (p) *p++ = '\0';
    }
    char *end = NULL;
    uint32_t id = (uint32_t)strtoul(f[0] + 4, &end, 10);
    if (!(id & BT_ACK_OWN_ID) || *end != ' ') return;
    const char *act = end + 1;
    if (n < 5) {
        if (strcmp(act, "none") == 0) {
            void *arg = NULL;
            pthread_mutex_lock(&s_lock);
            req_t *r = find_req(id);
            if (r) {
                if (r->done) arg = r->done_arg;
                memset(r, 0, sizeof(*r));
            }
            pthread_mutex_unlock(&s_lock);
            if (arg && s_key_done) s_key_done(arg, NULL);
        }
        return;
    }
    int action = strcmp(act, "release") == 0 ? HW_BTN_ACTION_RELEASE :
                 strcmp(act, "press") == 0 ? HW_BTN_ACTION_PRESS : HW_BTN_ACTION_TAP;
    void *arg = s_key_listener ? s_key_listener(f[1], f[2], f[3], f[4], action) : NULL;
    if (!arg) return;
    pthread_mutex_lock(&s_lock);
    long long now = mono_ms();
    req_t *r = req_slot(now);
    if (r) {
        r->id = id;
        r->used = 1;
        r->state = BT_ACK_PENDING;
        r->start_ms = now;
        r->done = s_key_done;
        r->done_arg = arg;
    }
    pthread_mutex_unlock(&s_lock);
    if (!r) {
        bt_ack_result_t res;
        copy_result(NULL, &res);
        s_key_done(arg, &res);
    }
}

/* ---- link events ---- */

static const char *btstack_sock_path(void) {
#ifdef TEST_HARNESS
    const char *e = getenv("HARMONY_TEST_BTSTACK_SOCK");
    if (e && e[0]) return e;
#endif
    return HUB_BTSTACK_SOCK;
}

/* link_sync to hub_btstack: HELLO with every host's link comes back. Reader thread only, never
 * under s_lock. A send that fails (its socket full or not there) keeps the wish: it is tried again
 * a second later. */
static void send_sync(long long now) {
    s_sync_ms = now;
    int s = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (s < 0) return;
    struct sockaddr_un sun;
    memset(&sun, 0, sizeof(sun));
    sun.sun_family = AF_UNIX;
    strncpy(sun.sun_path, btstack_sock_path(), sizeof(sun.sun_path) - 1);
    /* an older hub_btstack ignores the word */
    if (sendto(s, "link_sync", 9, MSG_DONTWAIT | MSG_NOSIGNAL, (struct sockaddr *)&sun, sizeof(sun)) == 9) s_sync_wanted = 0;
    close(s);
}

static int end_code(const char *s) {
    if (!s) return BT_ACK_END_NONE;
    if (strcmp(s, "host") == 0) return BT_ACK_END_HOST;
    if (strcmp(s, "hub") == 0) return BT_ACK_END_HUB;
    if (strcmp(s, "timeout") == 0) return BT_ACK_END_TIMEOUT;
    if (strcmp(s, "failed") == 0) return BT_ACK_END_FAILED;
    return BT_ACK_END_NONE;
}

static int valid_addr(const char *a) {
    if (!a || strlen(a) != 17) return 0;
    for (int i = 0; i < 17; i++) {
        char c = a[i];
        if (i % 3 == 2) {
            if (c != ':') return 0;
        } else if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) {
            return 0;
        }
    }
    return 1;
}

static bt_ack_link_t *find_link(const char *addr) {
    for (int i = 0; i < s_nlinks; i++) {
        if (strcasecmp(s_links[i].addr, addr) == 0) return &s_links[i];
    }
    return NULL;
}

int bt_ack_host_linked(const char *addr) {
    pthread_mutex_lock(&s_lock);
    const bt_ack_link_t *l = s_pid && addr ? find_link(addr) : NULL;
    int up = l && l->connected;
    pthread_mutex_unlock(&s_lock);
    return up;
}

/* One host's link from an event or a HELLO. Called with s_lock held. */
static void set_link(const char *addr, int connected, int end, long long ms) {
    if (!valid_addr(addr)) return;
    bt_ack_link_t *l = find_link(addr);
    if (!l) {
        if (s_nlinks >= BT_ACK_LINKS_MAX) return;
        l = &s_links[s_nlinks++];
        snprintf(l->addr, sizeof(l->addr), "%s", addr);
    }
    l->connected = connected;
    l->end = connected ? BT_ACK_END_NONE : end;
    l->ms = ms > 0 ? ms : 0;
}

static void drop_link(const char *addr) {
    bt_ack_link_t *l = find_link(addr);
    if (!l) return;
    *l = s_links[--s_nlinks];
}

/* A new sequence number: a gap means a lost event, so the whole state is asked for again */
static void check_seq(unsigned long seq) {
    if (seq != s_seq + 1) s_sync_wanted = 1;
    s_seq = seq;
}

/* Sends the link_sync that is due (reader thread) */
static void sync_due(void) {
    long long now = mono_ms();
    pthread_mutex_lock(&s_lock);
    long pid = s_pid;
    pthread_mutex_unlock(&s_lock);
    long long since = now - s_sync_ms;
    if ((s_sync_wanted && since >= SYNC_MIN_MS) || (!pid && since >= s_sync_no_hello_ms) || since >= s_sync_every_ms) {
        send_sync(now);
    }
}

/* The NACK line resolve() left, at most one per s_nack_every_ms (reader thread) */
static void log_nack_due(void) {
    if (!s_nack_line[0]) return;
    long long now = mono_ms();
    if (s_nack_log_ms && now - s_nack_log_ms < s_nack_every_ms) {
        s_nack_quiet++;
    } else {
        if (s_nack_quiet) {
            printf("[!] %s (and %d more Bluetooth keys not sent since the last such line)\n", s_nack_line, s_nack_quiet);
        } else {
            printf("[!] %s\n", s_nack_line);
        }
        s_nack_quiet = 0;
        s_nack_log_ms = now;
    }
    s_nack_line[0] = '\0';
}

static void notify(int alive) {
    bt_ack_links_fn fn = s_listener;
    if (!fn) return;
    bt_ack_link_t copy[BT_ACK_LINKS_MAX];
    int n;
    pthread_mutex_lock(&s_lock);
    n = alive ? s_nlinks : 0;
    memcpy(copy, s_links, sizeof(copy));
    pthread_mutex_unlock(&s_lock);
    fn(copy, n, alive);
}

static void handle_line(char *line) {
    if (strncmp(line, "KEY ", 4) == 0) {
        own_key(line);
        return;
    }
    char *save = NULL;
    char *w = strtok_r(line, " \r\n", &save);
    if (!w) return;
    if (strcmp(w, "ACK") == 0 || strcmp(w, "NACK") == 0) {
        char *id = strtok_r(NULL, " \r\n", &save);
        char *arg = strtok_r(NULL, " \r\n", &save);
        if (!id) return;
        uint32_t rid = (uint32_t)strtoul(id, NULL, 10);
        pthread_mutex_lock(&s_lock);
        if (w[0] == 'A') resolve(rid, BT_ACK_ACKED, NULL, arg);
        else resolve(rid, BT_ACK_NACKED, arg ? arg : "not_sent", NULL);
        pthread_mutex_unlock(&s_lock);
        log_nack_due();
        return;
    }
    if (strcmp(w, "HELLO") == 0) {
        char *pid = strtok_r(NULL, " \r\n", &save);
        char *proto = strtok_r(NULL, " \r\n", &save);
        char *seq = strtok_r(NULL, " \r\n", &save);
        char *n = strtok_r(NULL, " \r\n", &save);
        if (!pid || !proto || !seq || !n || atol(pid) <= 0 || atoi(proto) < 1) return;
        pthread_mutex_lock(&s_lock);
        if (s_pid && s_pid != atol(pid)) requests_gone(); /* a new hub_btstack: nobody answers the old requests */
        s_pid = atol(pid);
        s_seq = strtoul(seq, NULL, 10);
        s_nlinks = 0;
        int count = atoi(n);
        for (int i = 0; i < count; i++) {
            char *a = strtok_r(NULL, " \r\n", &save);
            char *st = strtok_r(NULL, " \r\n", &save);
            char *end = strtok_r(NULL, " \r\n", &save);
            char *ms = strtok_r(NULL, " \r\n", &save);
            if (!a || !st || !end || !ms) break;
            set_link(a, strcmp(st, "up") == 0, end_code(end), atoll(ms));
        }
        pthread_mutex_unlock(&s_lock);
        notify(1);
        return;
    }
    if (strcmp(w, "LINK_UP") == 0 || strcmp(w, "LINK_DOWN") == 0 || strcmp(w, "LINK_GONE") == 0) {
        char *a = strtok_r(NULL, " \r\n", &save);
        char *end = w[5] == 'D' ? strtok_r(NULL, " \r\n", &save) : NULL;
        char *ms = w[5] != 'G' ? strtok_r(NULL, " \r\n", &save) : NULL;
        char *seq = strtok_r(NULL, " \r\n", &save);
        if (!a || !seq || (w[5] != 'G' && !ms) || (w[5] == 'D' && !end)) return;
        pthread_mutex_lock(&s_lock);
        if (!s_pid) {
            /* events of a hub_btstack whose HELLO was missed: ask for it */
            s_sync_wanted = 1;
            pthread_mutex_unlock(&s_lock);
            return;
        }
        check_seq(strtoul(seq, NULL, 10));
        if (w[5] == 'U') set_link(a, 1, BT_ACK_END_NONE, atoll(ms));
        else if (w[5] == 'D') set_link(a, 0, end_code(end), atoll(ms));
        else drop_link(a);
        pthread_mutex_unlock(&s_lock);
        notify(1);
    }
}

/* hub_btstack killed (kill -9 sends no event): its links are unknown, its requests unanswered */
static void check_alive(void) {
    pthread_mutex_lock(&s_lock);
    long pid = s_pid;
    pthread_mutex_unlock(&s_lock);
    if (!pid) return;
    if (kill((pid_t)pid, 0) == 0 || errno == EPERM) return;
    pthread_mutex_lock(&s_lock);
    if (s_pid != pid) {
        pthread_mutex_unlock(&s_lock);
        return;
    }
    s_pid = 0;
    s_nlinks = 0;
    requests_gone();
    pthread_mutex_unlock(&s_lock);
    printf("[*] hub_btstack (pid %ld) is gone: Bluetooth links unknown until it starts again\n", pid);
    notify(0);
}

static void *reader_thread(void *arg) {
    (void)arg;
    char buf[512];
    for (;;) {
        sync_due(); /* first at once: the link_sync of the start */
        ssize_t n = recv(s_fd, buf, sizeof(buf) - 1, 0);
        if (n > 0) {
            buf[n] = '\0';
            handle_line(buf);
        } else if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
            usleep(100000);
        }
        check_alive();
        replies_overdue();
    }
    return NULL;
}

int bt_ack_start(const char *path) {
    if (!path || !path[0]) return -1;
    pthread_once(&s_cond_once, cond_init);

    int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    struct sockaddr_un sun;
    memset(&sun, 0, sizeof(sun));
    sun.sun_family = AF_UNIX;
    if (strlen(path) >= sizeof(sun.sun_path)) {
        close(fd);
        return -1;
    }
    strncpy(sun.sun_path, path, sizeof(sun.sun_path) - 1);
    unlink(path);
    if (bind(fd, (struct sockaddr *)&sun, sizeof(sun)) != 0) {
        fprintf(stderr, "[-] Bluetooth reply socket %s: %s\n", path, strerror(errno));
        close(fd);
        return -1;
    }
    /* the reader also checks every second that hub_btstack is still alive */
    struct timeval tv = {1, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    s_fd = fd;
    /* ids differ per run: a reply to a hub_daemon that ran before must not answer a new request */
    s_next_id = (uint32_t)mono_ms() ^ ((uint32_t)getpid() << 16);
    /* a hub_btstack already running (hub_daemon restarted) says HELLO when asked: the reader
     * thread asks at once */
    s_sync_wanted = 1;
#ifdef TEST_HARNESS
    const char *e = getenv("HARMONY_TEST_BT_NACK_LOG_MS");
    if (e && atoi(e) > 0) s_nack_every_ms = atoi(e);
    e = getenv("HARMONY_TEST_BT_REPLY_MAX_MS");
    if (e && atoi(e) > 0) s_reply_max_ms = atoi(e);
    e = getenv("HARMONY_TEST_BT_SYNC_MS"); /* the no-HELLO period; the every-time one 10 times it */
    if (e && atoi(e) > 0) {
        s_sync_no_hello_ms = atoi(e);
        s_sync_every_ms = 10LL * atoi(e);
    }
#endif

    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 64 * 1024);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    pthread_t th;
    int rc = pthread_create(&th, &attr, reader_thread, NULL);
    pthread_attr_destroy(&attr);
    if (rc != 0) {
        close(fd);
        s_fd = -1;
        return -1;
    }
    return 0;
}
