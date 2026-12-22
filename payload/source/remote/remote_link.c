/* RF link quality. Neither CC2544 exposes RSSI, so the remote measures the link from
 * two things it sees: the CC2544's link status reports, and whether the Hub answers the sync
 * queries the remote sends every 800 ms while the screen is on. */
#include "remote_link.h"
#include "remote_state.h"

#include <pthread.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>

#define LINK_WINDOW_MS   30000
#define REPLY_TIMEOUT_MS 1000
#define SILENT_MS        10000
#define SILENT_MIN_QUERIES 8  /* queries in SILENT_MS before "no reply" means the Hub is silent */
#define RING 64

static struct { uint64_t t; bool ok; } s_status[RING];
static struct { uint64_t t; uint8_t seq; bool answered; } s_query[RING];
static int s_status_n, s_status_head, s_query_n, s_query_head;
static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;

void link_note_status(bool established, uint64_t now_ms) {
    pthread_mutex_lock(&s_lock);
    s_status[s_status_head].t = now_ms;
    s_status[s_status_head].ok = established;
    s_status_head = (s_status_head + 1) % RING;
    if (s_status_n < RING) s_status_n++;
    pthread_mutex_unlock(&s_lock);
}

void link_note_query(uint8_t seq, uint64_t now_ms) {
    pthread_mutex_lock(&s_lock);
    s_query[s_query_head].t = now_ms;
    s_query[s_query_head].seq = seq;
    s_query[s_query_head].answered = false;
    s_query_head = (s_query_head + 1) % RING;
    if (s_query_n < RING) s_query_n++;
    pthread_mutex_unlock(&s_lock);
}

/* The Hub answers a sync query with ACTIVITY_SYNC carrying the query's sequence number. Frames
   carry only its low 4 bits; at one query per 800 ms they repeat every 12.8 s, well beyond the
   1 s a reply may take. */
uint64_t link_note_reply(uint8_t seq, uint64_t now_ms) {
    uint64_t sent = 0;
    pthread_mutex_lock(&s_lock);
    for (int i = 0; i < s_query_n; i++) {
        int k = (s_query_head - 1 - i + RING) % RING;
        if (ms_since(now_ms, s_query[k].t) > REPLY_TIMEOUT_MS) break;
        if ((s_query[k].seq & 0x0F) == (seq & 0x0F)) {
            s_query[k].answered = true;
            sent = s_query[k].t;
            break;
        }
    }
    pthread_mutex_unlock(&s_lock);
    return sent;
}

void link_reset(void) {
    pthread_mutex_lock(&s_lock);
    s_status_n = s_status_head = s_query_n = s_query_head = 0;
    pthread_mutex_unlock(&s_lock);
}

static int pct(int part, int total) {
    return total > 0 ? part * 100 / total : -1;
}

void link_quality(uint64_t now_ms, link_quality_t *q) {
    int st_ok = 0, st_n = 0, qr_ok = 0, qr_n = 0, recent_n = 0, recent_ok = 0;
    pthread_mutex_lock(&s_lock);
    for (int i = 0; i < s_status_n; i++) {
        if (ms_since(now_ms, s_status[i].t) > LINK_WINDOW_MS) continue;
        st_n++;
        if (s_status[i].ok) st_ok++;
    }
    for (int i = 0; i < s_query_n; i++) {
        uint64_t age = ms_since(now_ms, s_query[i].t);
        /* A query counts once its reply is due, or earlier if the reply already came */
        if (age > LINK_WINDOW_MS || (age < REPLY_TIMEOUT_MS && !s_query[i].answered)) continue;
        qr_n++;
        if (s_query[i].answered) qr_ok++;
        if (age <= SILENT_MS) {
            recent_n++;
            if (s_query[i].answered) recent_ok++;
        }
    }
    pthread_mutex_unlock(&s_lock);

    q->status_pct = pct(st_ok, st_n);
    q->reply_pct = pct(qr_ok, qr_n);
    int low = 100;
    if (q->status_pct >= 0 && q->status_pct < low) low = q->status_pct;
    if (q->reply_pct >= 0 && q->reply_pct < low) low = q->reply_pct;
    q->bars = low >= 90 ? 4 : low >= 70 ? 3 : low >= 40 ? 2 : 1;

    if (!g_rf_link_connected) {
        q->state = LINK_NO_HUB;
    } else if ((q->status_pct < 0 || q->status_pct >= 90) && recent_n >= SILENT_MIN_QUERIES && recent_ok == 0) {
        q->state = LINK_HUB_SILENT;
    } else {
        q->state = LINK_OK;
    }
}

/* The send indicator (remote_link.h) */
static struct {
    uint64_t on_since;     /* when the bars lit */
    uint64_t last_frame;   /* the last frame of a held key */
    uint64_t ack_deadline;
    uint64_t failed_until;
    bool lit, down, ack_wait;
} s_tx;
static int s_wake[2] = { -1, -1 };

static void tx_wake(void) {
    if (s_wake[1] < 0) return;
    char c = 1;
    if (write(s_wake[1], &c, 1) < 0) {} /* full: the UI loop wakes anyway */
}

/* Brings s_tx up to now_ms: a missed acknowledgement turns red. Called with s_lock held. */
static link_tx_t tx_update(uint64_t now_ms) {
    if (s_tx.ack_wait && now_ms >= s_tx.ack_deadline) {
        s_tx.ack_wait = false;
        s_tx.down = false;
        s_tx.failed_until = now_ms + LINK_TX_FAILED_MS;
    }
    if (s_tx.failed_until && now_ms >= s_tx.failed_until) s_tx.failed_until = 0;
    if (s_tx.down && ms_since(now_ms, s_tx.last_frame) >= LINK_TX_HELD_MS) s_tx.down = false;
    s_tx.lit = s_tx.ack_wait || s_tx.down || (s_tx.lit && ms_since(now_ms, s_tx.on_since) < LINK_TX_MIN_MS);
    if (s_tx.failed_until) return LINK_TX_FAILED;
    return s_tx.lit ? LINK_TX_SENDING : LINK_TX_IDLE;
}

void link_tx_sent(int value, bool ack, uint64_t now_ms) {
    pthread_mutex_lock(&s_lock);
    tx_update(now_ms);
    /* A hold only keeps the bars lit: it is no new command, and leaves a red verdict standing */
    if (value != 2 || !s_tx.failed_until) {
        if (!s_tx.lit) s_tx.on_since = now_ms;
        s_tx.lit = true;
        if (value != 2) s_tx.failed_until = 0;
    }
    s_tx.down = value == 1 || value == 2;
    s_tx.last_frame = now_ms;
    if (ack) {
        s_tx.ack_wait = true;
        /* the sender waits for the first acknowledgement itself and then calls link_tx_acked()
           or link_tx_ack_retry(): this deadline only catches a sender that does neither */
        s_tx.ack_deadline = now_ms + 3 * LINK_TX_ACK_MS;
    }
    pthread_mutex_unlock(&s_lock);
    tx_wake();
}

void link_tx_ack_retry(uint64_t now_ms) {
    pthread_mutex_lock(&s_lock);
    if (s_tx.ack_wait) s_tx.ack_deadline = now_ms + LINK_TX_ACK_MS;
    pthread_mutex_unlock(&s_lock);
}

void link_tx_acked(uint64_t now_ms) {
    pthread_mutex_lock(&s_lock);
    s_tx.ack_wait = false;
    tx_update(now_ms);
    pthread_mutex_unlock(&s_lock);
    tx_wake();
}

link_tx_t link_tx_state(uint64_t now_ms) {
    pthread_mutex_lock(&s_lock);
    link_tx_t st = tx_update(now_ms);
    pthread_mutex_unlock(&s_lock);
    return st;
}

static void tx_sooner(int *best, uint64_t at, uint64_t now_ms) {
    int ms = at > now_ms ? (int)(at - now_ms) : 0;
    if (*best < 0 || ms < *best) *best = ms;
}

int link_tx_next_ms(uint64_t now_ms) {
    int best = -1;
    pthread_mutex_lock(&s_lock);
    tx_update(now_ms);
    if (s_tx.failed_until) tx_sooner(&best, s_tx.failed_until, now_ms);
    if (s_tx.ack_wait) tx_sooner(&best, s_tx.ack_deadline, now_ms);
    if (s_tx.down) tx_sooner(&best, s_tx.last_frame + LINK_TX_HELD_MS, now_ms);
    else if (s_tx.lit && !s_tx.ack_wait) tx_sooner(&best, s_tx.on_since + LINK_TX_MIN_MS, now_ms);
    pthread_mutex_unlock(&s_lock);
    return best;
}

void link_tx_reset(void) {
    pthread_mutex_lock(&s_lock);
    memset(&s_tx, 0, sizeof(s_tx));
    pthread_mutex_unlock(&s_lock);
}

int link_tx_wake_fd(void) {
    if (s_wake[0] >= 0) return s_wake[0];
    int p[2];
    if (pipe(p) != 0) return -1;
    for (int i = 0; i < 2; i++) {
        fcntl(p[i], F_SETFD, FD_CLOEXEC);
        fcntl(p[i], F_SETFL, fcntl(p[i], F_GETFL) | O_NONBLOCK);
    }
    s_wake[1] = p[1];
    s_wake[0] = p[0];
    return s_wake[0];
}

void link_tx_wake_drain(void) {
    char buf[32];
    if (s_wake[0] >= 0) while (read(s_wake[0], buf, sizeof(buf)) > 0) {}
}
