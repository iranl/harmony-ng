/* Bluetooth acknowledgements, hub_daemon's side (bt_ack.h) */
#include "bt_ack.h"
#include "bt_adapters.h" /* instances: one hub_btstack per adapter */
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
    int inst; /* the instance (s_inst) it went to: its stop ends it */
} req_t;

static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t s_cond;
static pthread_once_t s_cond_once = PTHREAD_ONCE_INIT;
static void cond_init(void) { mono_cond_init(&s_cond); }
static req_t s_req[REQ_MAX];
static uint32_t s_next_id;

static int s_fd = -1;
/* The hub_btstack instances, one per Bluetooth adapter (bt_adapters.h); [0] is "default", the
 * only one with one adapter. A slot is taken by a configured instance (bt_ack_set_instances) or
 * by one that said HELLO; pid and seq under s_lock.
 * link_sync (sync_ms and sync_wanted under s_lock too, but for the start): wanted
 * after a lost event, sent at most once a second; every 5 s while no HELLO is known (one missed
 * at a start), every 30 s anyway (a lost last event shows no gap) */
typedef struct {
    char id[BT_ADAPTER_ID_MAX + 1]; /* "": a free slot */
    int configured;
    long pid;          /* 0: none (no HELLO, or it is gone) */
    unsigned long seq; /* sequence number of its last HELLO or link event */
    long long sync_ms;
    int sync_wanted;
} inst_t;
static inst_t s_inst[BT_ADAPTERS_MAX] = {{BT_INSTANCE_DEFAULT, 1, 0, 0, 0, 0}};
#define SYNC_MIN_MS 1000
static long long s_sync_no_hello_ms = 5000;
static long long s_sync_every_ms = 30000;
/* NACK log lines: at most one per 5 s, the others counted (reader thread only) */
static long long s_nack_every_ms = 5000;
static long long s_nack_log_ms;
static int s_nack_quiet;
static char s_nack_line[192];
static bt_ack_link_t s_links[BT_ACK_LINKS_MAX];
static int s_link_inst[BT_ACK_LINKS_MAX]; /* the instance each host is on */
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

/* The slot of instance id (NULL, "": default); create: a free slot for an id not seen yet. -1:
 * none (or not a valid id). Called with s_lock held. */
static int inst_index(const char *id, int create) {
    if (bt_instance_is_default(id)) return 0;
    if (!bt_adapter_id_valid(id)) return -1;
    int free_slot = -1;
    for (int i = 1; i < BT_ADAPTERS_MAX; i++) {
        if (strcmp(s_inst[i].id, id) == 0) return i;
        if (!s_inst[i].id[0] && free_slot < 0) free_slot = i;
    }
    if (!create || free_slot < 0) return -1;
    memset(&s_inst[free_slot], 0, sizeof(s_inst[free_slot]));
    snprintf(s_inst[free_slot].id, sizeof(s_inst[free_slot].id), "%s", id);
    s_inst[free_slot].sync_wanted = 1; /* its HELLO may have come before anyone asked */
    return free_slot;
}

/* The slot's name for the log: "" for the default, " (usb1)" for another */
static const char *inst_tag(int idx, char *buf, size_t n) {
    if (idx <= 0 || idx >= BT_ADAPTERS_MAX) return "";
    snprintf(buf, n, " (%s)", s_inst[idx].id);
    return buf;
}

int bt_ack_active(void) {
    pthread_mutex_lock(&s_lock);
    int on = 0;
    for (int i = 0; i < BT_ADAPTERS_MAX; i++) on |= s_inst[i].pid != 0;
    pthread_mutex_unlock(&s_lock);
    return on;
}

int bt_ack_active_inst(const char *inst) {
    pthread_mutex_lock(&s_lock);
    int idx = inst_index(inst, 0);
    int on = idx >= 0 && s_inst[idx].pid != 0;
    pthread_mutex_unlock(&s_lock);
    return on;
}

void bt_ack_set_instances(const char *const *ids, int n) {
    pthread_mutex_lock(&s_lock);
    for (int i = 1; i < BT_ADAPTERS_MAX; i++) s_inst[i].configured = 0;
    for (int k = 0; k < n; k++) {
        int idx = ids ? inst_index(ids[k], 1) : -1;
        if (idx > 0) s_inst[idx].configured = 1;
    }
    /* an instance no longer configured and not running frees its slot */
    for (int i = 1; i < BT_ADAPTERS_MAX; i++) {
        if (s_inst[i].id[0] && !s_inst[i].configured && !s_inst[i].pid) memset(&s_inst[i], 0, sizeof(s_inst[i]));
    }
    pthread_mutex_unlock(&s_lock);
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
    return bt_ack_begin_to(NULL, label, log_nack);
}

uint32_t bt_ack_begin_to(const char *inst, const char *label, int log_nack) {
    int keep = t_keep_next;
    t_keep_next = 0;
    pthread_mutex_lock(&s_lock);
    int idx = inst_index(inst, 0);
    if (idx < 0 || !s_inst[idx].pid) {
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
    slot->inst = idx;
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

/* Instance idx's hub_btstack stopped or restarted: its requests get no reply. Called with s_lock
 * held. */
static void requests_gone(int idx) {
    pthread_once(&s_cond_once, cond_init);
    for (int i = 0; i < REQ_MAX; i++) {
        req_t *r = &s_req[i];
        if (!r->used || r->state != BT_ACK_PENDING || r->inst != idx) continue;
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

/* link_sync to the hub_btstack of instance id: HELLO with every host's link comes back. Reader
 * thread only, never under s_lock. 1 when the socket took it; a send that fails (its socket full
 * or not there) keeps the wish: it is tried again a second later. */
static int send_sync(const char *id) {
    char path[108];
    if (bt_instance_path(path, sizeof(path), id, btstack_sock_path()) != 0) return 0;
    int s = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (s < 0) return 0;
    struct sockaddr_un sun;
    memset(&sun, 0, sizeof(sun));
    sun.sun_family = AF_UNIX;
    strncpy(sun.sun_path, path, sizeof(sun.sun_path) - 1);
    /* an older hub_btstack ignores the word */
    int ok = sendto(s, "link_sync", 9, MSG_DONTWAIT | MSG_NOSIGNAL, (struct sockaddr *)&sun, sizeof(sun)) == 9;
    close(s);
    return ok;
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

static bt_ack_link_t *find_link(int idx, const char *addr) {
    for (int i = 0; i < s_nlinks; i++) {
        if (s_link_inst[i] == idx && strcasecmp(s_links[i].addr, addr) == 0) return &s_links[i];
    }
    return NULL;
}

int bt_ack_host_linked(const char *addr) {
    pthread_mutex_lock(&s_lock);
    int up = 0;
    /* a host can be paired with two adapters: an open link on either is enough */
    for (int i = 0; addr && i < s_nlinks && !up; i++) {
        up = s_inst[s_link_inst[i]].pid && s_links[i].connected && strcasecmp(s_links[i].addr, addr) == 0;
    }
    pthread_mutex_unlock(&s_lock);
    return up;
}

/* One host's link from an event or a HELLO of instance idx. Called with s_lock held. */
static void set_link(int idx, const char *addr, int connected, int end, long long ms) {
    if (!valid_addr(addr)) return;
    bt_ack_link_t *l = find_link(idx, addr);
    if (!l) {
        if (s_nlinks >= BT_ACK_LINKS_MAX) return;
        s_link_inst[s_nlinks] = idx;
        l = &s_links[s_nlinks++];
        snprintf(l->addr, sizeof(l->addr), "%s", addr);
    }
    l->connected = connected;
    l->end = connected ? BT_ACK_END_NONE : end;
    l->ms = ms > 0 ? ms : 0;
}

static void drop_at(int k) {
    s_nlinks--;
    s_links[k] = s_links[s_nlinks];
    s_link_inst[k] = s_link_inst[s_nlinks];
}

static void drop_link(int idx, const char *addr) {
    bt_ack_link_t *l = find_link(idx, addr);
    if (l) drop_at((int)(l - s_links));
}

/* Every host of instance idx. Called with s_lock held. */
static void drop_inst_links(int idx) {
    for (int k = s_nlinks - 1; k >= 0; k--) {
        if (s_link_inst[k] == idx) drop_at(k);
    }
}

/* A new sequence number of instance idx: a gap means a lost event, so its whole state is asked
 * for again */
static void check_seq(int idx, unsigned long seq) {
    if (seq != s_inst[idx].seq + 1) s_inst[idx].sync_wanted = 1;
    s_inst[idx].seq = seq;
}

/* Sends the link_sync that is due to each instance (reader thread) */
static void sync_due(void) {
    long long now = mono_ms();
    for (int i = 0; i < BT_ADAPTERS_MAX; i++) {
        char id[BT_ADAPTER_ID_MAX + 1];
        /* decided under the lock, sent after it: bt_ack_set_instances() may clear the slot or
         * give it to another id meanwhile */
        pthread_mutex_lock(&s_lock);
        inst_t *in = &s_inst[i];
        long pid = in->pid;
        int used = in->id[0] && (in->configured || pid);
        long long since = now - in->sync_ms;
        int due = used && ((in->sync_wanted && since >= SYNC_MIN_MS) || (!pid && since >= s_sync_no_hello_ms) ||
                           since >= s_sync_every_ms);
        if (due) in->sync_ms = now;
        snprintf(id, sizeof(id), "%s", in->id);
        pthread_mutex_unlock(&s_lock);
        if (!due || !send_sync(id)) continue;
        pthread_mutex_lock(&s_lock);
        if (strcmp(in->id, id) == 0) in->sync_wanted = 0; /* still the same instance */
        pthread_mutex_unlock(&s_lock);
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

/* The listener gets the hosts of every running instance; alive 0 when none runs */
static void notify(void) {
    bt_ack_links_fn fn = s_listener;
    if (!fn) return;
    bt_ack_link_t copy[BT_ACK_LINKS_MAX];
    int n = 0, alive = 0;
    pthread_mutex_lock(&s_lock);
    for (int i = 0; i < BT_ADAPTERS_MAX; i++) alive |= s_inst[i].pid != 0;
    for (int k = 0; k < s_nlinks; k++) {
        if (s_inst[s_link_inst[k]].pid) copy[n++] = s_links[k];
    }
    pthread_mutex_unlock(&s_lock);
    fn(copy, n, alive);
}

/* " inst=<id>" at the end of a line (more than one adapter, docs/API.md 6.9): id gets it ("" when
 * none: the default instance) and the line is cut before it */
static void take_inst(char *line, char *id, size_t n) {
    id[0] = '\0';
    char *p = strstr(line, " inst=");
    if (!p) return;
    size_t len = strcspn(p + 6, " \r\n");
    if (len < n) {
        memcpy(id, p + 6, len);
        id[len] = '\0';
    }
    *p = '\0';
}

static void handle_line(char *line) {
    if (strncmp(line, "KEY ", 4) == 0) {
        own_key(line);
        return;
    }
    char inst[BT_ADAPTER_ID_MAX + 2];
    take_inst(line, inst, sizeof(inst));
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
        int idx = inst_index(inst, 1);
        if (idx < 0) {
            pthread_mutex_unlock(&s_lock);
            return;
        }
        inst_t *in = &s_inst[idx];
        if (in->pid && in->pid != atol(pid)) requests_gone(idx); /* a new hub_btstack: nobody answers the old requests */
        in->pid = atol(pid);
        in->seq = strtoul(seq, NULL, 10);
        drop_inst_links(idx);
        int count = atoi(n);
        for (int i = 0; i < count; i++) {
            char *a = strtok_r(NULL, " \r\n", &save);
            char *st = strtok_r(NULL, " \r\n", &save);
            char *end = strtok_r(NULL, " \r\n", &save);
            char *ms = strtok_r(NULL, " \r\n", &save);
            if (!a || !st || !end || !ms) break;
            set_link(idx, a, strcmp(st, "up") == 0, end_code(end), atoll(ms));
        }
        pthread_mutex_unlock(&s_lock);
        notify();
        return;
    }
    if (strcmp(w, "LINK_UP") == 0 || strcmp(w, "LINK_DOWN") == 0 || strcmp(w, "LINK_GONE") == 0) {
        char *a = strtok_r(NULL, " \r\n", &save);
        char *end = w[5] == 'D' ? strtok_r(NULL, " \r\n", &save) : NULL;
        char *ms = w[5] != 'G' ? strtok_r(NULL, " \r\n", &save) : NULL;
        char *seq = strtok_r(NULL, " \r\n", &save);
        if (!a || !seq || (w[5] != 'G' && !ms) || (w[5] == 'D' && !end)) return;
        pthread_mutex_lock(&s_lock);
        int idx = inst_index(inst, 1);
        if (idx < 0 || !s_inst[idx].pid) {
            /* events of a hub_btstack whose HELLO was missed: ask for it */
            if (idx >= 0) s_inst[idx].sync_wanted = 1;
            pthread_mutex_unlock(&s_lock);
            return;
        }
        check_seq(idx, strtoul(seq, NULL, 10));
        if (w[5] == 'U') set_link(idx, a, 1, BT_ACK_END_NONE, atoll(ms));
        else if (w[5] == 'D') set_link(idx, a, 0, end_code(end), atoll(ms));
        else drop_link(idx, a);
        pthread_mutex_unlock(&s_lock);
        notify();
    }
}

/* A hub_btstack killed (kill -9 sends no event): its links are unknown, its requests unanswered */
static void check_alive(void) {
    for (int i = 0; i < BT_ADAPTERS_MAX; i++) {
        pthread_mutex_lock(&s_lock);
        long pid = s_inst[i].pid;
        pthread_mutex_unlock(&s_lock);
        if (!pid) continue;
        if (kill((pid_t)pid, 0) == 0 || errno == EPERM) continue;
        char tagbuf[16];
        const char *tag = "";
        pthread_mutex_lock(&s_lock);
        if (s_inst[i].pid != pid) {
            pthread_mutex_unlock(&s_lock);
            continue;
        }
        s_inst[i].pid = 0;
        drop_inst_links(i);
        requests_gone(i);
        tag = inst_tag(i, tagbuf, sizeof(tagbuf));
        if (i > 0 && !s_inst[i].configured) memset(&s_inst[i], 0, sizeof(s_inst[i])); /* removed from the configuration */
        pthread_mutex_unlock(&s_lock);
        printf("[*] hub_btstack%s (pid %ld) is gone: Bluetooth links unknown until it starts again\n", tag, pid);
        notify();
    }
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
    s_inst[0].sync_wanted = 1;
    for (int i = 1; i < BT_ADAPTERS_MAX; i++) s_inst[i].sync_wanted = s_inst[i].id[0] != 0;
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
