/* Commands of Home Assistant devices (docs/API.md 12.4), see ha_command.h */
#define _GNU_SOURCE
#include "ha_command.h"
#include "device_command.h"
#include "hw_action.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#define TEXT_NO_BRIDGE "Home Assistant not connected"
#define TEXT_NO_ANSWER "Home Assistant did not answer"

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static ha_command_hooks_t g_h;
static uint32_t g_timeout_ms = HA_CMD_TIMEOUT_MS;

typedef struct {
    int used;
    uint32_t seq;            /* this entry's send (held keys name it) */
    char id[HA_CMD_ID_LEN + 1];
    int fd;
    unsigned int gen;
    uint64_t sent_ms;
    uint64_t deadline_ms;
    int origin;
    int waiter;              /* REST waiter, -1 */
    ha_done_fn done;         /* HA_WAIT_CALLBACK, NULL */
    void *done_arg;
    int held;                /* held key that sent it, -1 */
    dcmd_t *event;           /* its device_command event, NULL for a held key's ticks */
    ha_cmd_t cmd;
} entry_t;
static entry_t g_tab[HA_CMD_TABLE_MAX];
static uint32_t g_seq;

typedef struct {
    int used;
    int done;
    int code;
    uint64_t deadline_ms;
    char err[160];
} waiter_t;
static waiter_t g_wait[HA_CMD_REST_WAITERS];

typedef struct {
    int used;
    char device[32];
    char key[72];
    uint64_t last_ms;        /* when its last ha_command went out */
    uint32_t pending;        /* seq of that ha_command while it waits for its result, 0 */
    /* the press's value (a slider or select with class step) or "by": every tick carries it, as a
     * hold beat is not checked again (12.4) */
    int has_value;
    double num;
    char str[32];
    int has_by, by_repeats;
    double by;
} held_t;
static held_t g_held[HA_CMD_HELD_MAX];

/* Finished commands, for the main loop: the callback of a WebSocket or MQTT reply */
typedef struct done_rec {
    ha_done_fn done;
    void *arg;
    int code;
    char err[160];
    struct done_rec *next;
} done_rec_t;
static done_rec_t *g_done_head, *g_done_tail;

/* the requestId: 8 random bytes per id, checked against the table so no two waiting ids are
 * the same (12.4: unique on the connection). Without random bytes (no hook, or a source that
 * repeats) a counter through a bijective mix keeps them different; those can be predicted, which
 * does not matter: only the bridge sees the ids, and only its results count */
static uint64_t g_id_key;
static int g_id_key_set;
static uint64_t g_id_counter;

/* results ignored (another connection, unknown, late): one log line a second at most */
static uint64_t g_ignored_log_ms;
static unsigned g_ignored_quiet;
/* a bridge connection that refused a frame, closed by the next tick (main loop); -1: none */
static int g_close_fd = -1;
static unsigned int g_close_gen;

/* ------------------------------------------------------------------------------------------ */

int ha_origin_from_name(const char *name) {
    if (!name) return HA_ORIGIN_API;
    if (strcmp(name, "remote") == 0) return HA_ORIGIN_REMOTE;
    if (strcmp(name, "bt_remote") == 0) return HA_ORIGIN_BT_REMOTE;
    return HA_ORIGIN_API;
}

/* ------------------------------------------------------------------------------------------ */

void ha_command_set_hooks(const ha_command_hooks_t *hooks) {
    pthread_mutex_lock(&g_lock);
    if (hooks) g_h = *hooks;
    else memset(&g_h, 0, sizeof(g_h));
    pthread_mutex_unlock(&g_lock);
}

void ha_command_set_timeout_ms(uint32_t ms) {
    pthread_mutex_lock(&g_lock);
    g_timeout_ms = ms ? ms : HA_CMD_TIMEOUT_MS;
    pthread_mutex_unlock(&g_lock);
}

void ha_command_reset(void) {
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < HA_CMD_TABLE_MAX; i++) {
        dcmd_give(g_tab[i].event);
        dcmd_drop();
    }
    memset(g_tab, 0, sizeof(g_tab));
    memset(g_wait, 0, sizeof(g_wait));
    memset(g_held, 0, sizeof(g_held));
    while (g_done_head) {
        done_rec_t *d = g_done_head;
        g_done_head = d->next;
        free(d);
    }
    g_done_tail = NULL;
    g_timeout_ms = HA_CMD_TIMEOUT_MS;
    g_ignored_log_ms = 0;
    g_ignored_quiet = 0;
    g_close_fd = -1;
    g_close_gen = 0;
    pthread_mutex_unlock(&g_lock);
}

static uint64_t now_ms(void) {
    if (g_h.now_ms) return g_h.now_ms();
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)ts.tv_nsec / 1000000ULL;
}

static int bridge_now(int *fd, unsigned int *gen) {
    *fd = -1;
    *gen = 0;
    return g_h.bridge ? g_h.bridge(fd, gen) : 0;
}

int ha_command_bridge_connected(void) {
    int fd;
    unsigned int gen;
    return bridge_now(&fd, &gen);
}

static uint64_t mix64(uint64_t z) {
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
    return z ^ (z >> 31);
}

/* call with g_lock held: 1 when id is the id of a waiting entry */
static int id_in_table(const char *id) {
    for (int i = 0; i < HA_CMD_TABLE_MAX; i++)
        if (g_tab[i].used && strcmp(g_tab[i].id, id) == 0) return 1;
    return 0;
}

/* call with g_lock held; out is the new entry's id, empty until this returns (so the entry
 * itself never counts as a duplicate) */
static void new_request_id(char *out) {
    char id[HA_CMD_ID_LEN + 1];
    out[0] = '\0';
    if (g_h.random) {
        for (int tries = 0; tries < 4; tries++) {
            uint8_t b[8] = {0};
            g_h.random(b, sizeof(b));
            uint64_t v = 0;
            for (int i = 0; i < 8; i++) v = (v << 8) | b[i];
            snprintf(id, sizeof(id), "%016llx", (unsigned long long)v);
            if (v != 0 && !id_in_table(id)) {
                memcpy(out, id, sizeof(id));
                return;
            }
        }
    }
    if (!g_id_key_set) {
        uint8_t b[8] = {0};
        if (g_h.random) g_h.random(b, sizeof(b));
        uint64_t k = 0;
        for (int i = 0; i < 8; i++) k = (k << 8) | b[i];
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        k ^= mix64(((uint64_t)ts.tv_sec << 32) ^ (uint64_t)ts.tv_nsec ^ ((uint64_t)getpid() << 16));
        g_id_key = k;
        g_id_key_set = 1;
    }
    /* mix64 is a bijection of 64-bit values: distinct counters give distinct ids */
    do {
        uint64_t v = mix64(++g_id_counter ^ g_id_key);
        snprintf(id, sizeof(id), "%016llx", (unsigned long long)v);
    } while (id_in_table(id));
    memcpy(out, id, sizeof(id));
}

/* call with g_lock held: the 2 s of an entry (or a REST waiter) with this deadline are over.
 * Without the pending hook, at the clock. With it (the daemon), only once the bridge's socket
 * holds nothing unread: an answer that came while the main loop was busy is read first. At the
 * latest HA_CMD_LATE_CAP_MS after the deadline. */
static int expired_locked(uint64_t deadline, uint64_t now, int backlog) {
    if (now < deadline) return 0;
    if (!g_h.pending) return 1;
    return !backlog || now >= deadline + HA_CMD_LATE_CAP_MS;
}

/* 1 while the bridge's socket holds bytes the main loop has not read (results may be there) */
static int bridge_backlog(void) {
    int fd;
    unsigned int gen;
    if (!g_h.pending || !bridge_now(&fd, &gen)) return 0;
    return g_h.pending(fd) > 0;
}

/* call with g_lock held: the command is over with code; the waiter, the held key and the
 * callback learn it. The entry is free afterwards. */
static void complete_locked(entry_t *e, int code, const char *err) {
    if (!e->used) return;
    if (code != 200) {
        /* one line per failure: device, command, origin, the integration's error (12.4) */
        printf("[!] HA command '%s' of '%s' (%s, origin %s): %d %s\n", e->cmd.command,
               e->cmd.device_name[0] ? e->cmd.device_name : e->cmd.device, e->id,
               ha_origin_name(e->origin), code, err ? err : "");
        fflush(stdout);
    }
    if (e->waiter >= 0 && e->waiter < HA_CMD_REST_WAITERS && g_wait[e->waiter].used) {
        waiter_t *w = &g_wait[e->waiter];
        w->done = 1;
        w->code = code;
        snprintf(w->err, sizeof(w->err), "%s", err ? err : "");
    }
    if (e->held >= 0 && e->held < HA_CMD_HELD_MAX && g_held[e->held].used && g_held[e->held].pending == e->seq)
        g_held[e->held].pending = 0;
    /* no answer (504): the call may still have run (12.4) */
    dcmd_done(e->event, code == 200 ? DCMD_ACKED : code == 504 ? DCMD_SENT : DCMD_FAILED, err);
    if (e->done) {
        done_rec_t *d = (done_rec_t *)calloc(1, sizeof(*d));
        if (d) {
            d->done = e->done;
            d->arg = e->done_arg;
            d->code = code;
            snprintf(d->err, sizeof(d->err), "%s", err ? err : "");
            if (g_done_tail) g_done_tail->next = d;
            else g_done_head = d;
            g_done_tail = d;
        } else {
            /* no memory for the record: the reply still has to go, or its request leaks */
            e->done(e->done_arg, code, err);
        }
    }
    memset(e, 0, sizeof(*e));
    e->waiter = -1;
    e->held = -1;
}

/* Runs the callbacks of finished commands: main loop only */
static void drain_done(void) {
    pthread_mutex_lock(&g_lock);
    done_rec_t *list = g_done_head;
    g_done_head = g_done_tail = NULL;
    pthread_mutex_unlock(&g_lock);
    while (list) {
        done_rec_t *d = list;
        list = d->next;
        d->done(d->arg, d->code, d->err);
        free(d);
    }
}

/* c's held key: of its device and command and, with a "by", of that same step: "+" and "-" of one
 * slider are two keys. Call with g_lock held */
static held_t *held_find(const ha_cmd_t *c, int create, uint64_t now) {
    held_t *free_slot = NULL, *oldest = NULL;
    for (int i = 0; i < HA_CMD_HELD_MAX; i++) {
        held_t *h = &g_held[i];
        if (!h->used) {
            if (!free_slot) free_slot = h;
            continue;
        }
        if (strcmp(h->device, c->device) == 0 && strcmp(h->key, c->command_key) == 0 &&
            (!c->has_by || (h->has_by && h->by == c->by)))
            return h;
        if (!oldest || h->last_ms < oldest->last_ms) oldest = h;
    }
    if (!create) return NULL;
    held_t *h = free_slot ? free_slot : oldest;
    memset(h, 0, sizeof(*h));
    h->used = 1;
    snprintf(h->device, sizeof(h->device), "%s", c->device);
    snprintf(h->key, sizeof(h->key), "%s", c->command_key);
    h->last_ms = now;
    return h;
}

/* call with g_lock held: 1 while the entry seq still waits for its result */
static int seq_waiting(uint32_t seq) {
    if (!seq) return 0;
    for (int i = 0; i < HA_CMD_TABLE_MAX; i++)
        if (g_tab[i].used && g_tab[i].seq == seq) return 1;
    return 0;
}

static char *frame_text(const entry_t *e, int slot, long ts) {
    cJSON *o = cJSON_CreateObject();
    if (!o) return NULL;
    /* a field that could not be added (no memory) leaves no frame at all, never one without it */
    int ok = cJSON_AddStringToObject(o, "type", "ha_command") &&
             cJSON_AddStringToObject(o, "requestId", e->id) &&
             cJSON_AddNumberToObject(o, "ts", (double)ts) &&
             cJSON_AddStringToObject(o, "device", e->cmd.device) &&
             cJSON_AddStringToObject(o, "deviceKey", e->cmd.device_key) &&
             cJSON_AddStringToObject(o, "command", e->cmd.command) &&
             cJSON_AddStringToObject(o, "commandKey", e->cmd.command_key);
    if (ok && e->cmd.has_by) {
        ok = cJSON_AddNumberToObject(o, "by", e->cmd.by) != NULL;
    } else if (ok && e->cmd.has_value) {
        if (strcmp(e->cmd.kind, "select") == 0) ok = cJSON_AddStringToObject(o, "value", e->cmd.str) != NULL;
        else ok = cJSON_AddNumberToObject(o, "value", e->cmd.num) != NULL;
    }
    if (ok) ok = cJSON_AddStringToObject(o, "origin", ha_origin_name(e->origin)) != NULL;
    if (ok && e->origin == HA_ORIGIN_REMOTE && slot > 0) ok = cJSON_AddNumberToObject(o, "slot", slot) != NULL;
    char *txt = ok ? cJSON_PrintUnformatted(o) : NULL;
    cJSON_Delete(o);
    return txt;
}

int ha_command_send(const ha_cmd_t *cmd, int action) {
    if (!cmd) return HA_CMD_NO_BRIDGE;
    ha_send_ctx_t *ctx = g_ha_ctx;
    int origin = ctx ? ctx->origin : HA_ORIGIN_API;
    int slot = ctx ? ctx->slot : 0;
    if (ctx) {
        ctx->waiting = 0;
        ctx->waiter = -1;
    }
    int is_step = strcmp(cmd->cls, "step") == 0;
    uint64_t now = now_ms();

    if (action == HW_BTN_ACTION_RELEASE) {
        /* a release sends nothing; the held key is over */
        pthread_mutex_lock(&g_lock);
        held_t *h = held_find(cmd, 0, now);
        if (h) memset(h, 0, sizeof(*h));
        pthread_mutex_unlock(&g_lock);
        return 0;
    }
    if (action == HW_BTN_ACTION_REPEAT) {
        /* a hold sends again only a step command of a held key, or a "by" that repeats, one at a
         * time, at most about every 300 ms (HA_CMD_STEP_MS) */
        pthread_mutex_lock(&g_lock);
        held_t *h = held_find(cmd, 0, now);
        /* no held key (no press before it, or the release came first): nothing to step */
        int skip = !h || !(is_step || h->by_repeats) || seq_waiting(h->pending) || now - h->last_ms < HA_CMD_STEP_MS;
        pthread_mutex_unlock(&g_lock);
        if (skip) return 0;
    }

    int fd;
    unsigned int gen;
    if (!bridge_now(&fd, &gen)) {
        printf("[!] HA command '%s' of '%s' (origin %s) not sent: " TEXT_NO_BRIDGE "\n", cmd->command,
               cmd->device_name[0] ? cmd->device_name : cmd->device, ha_origin_name(origin));
        fflush(stdout);
        return HA_CMD_NO_BRIDGE;
    }
    if (g_h.simulate && g_h.simulate()) {
        printf("[DRY-RUN] Home Assistant command simulated: device=%s (%s) command=%s (%s) action=%d origin=%s\n",
               cmd->device, cmd->device_key, cmd->command, cmd->command_key, action, ha_origin_name(origin));
        fflush(stdout);
        return 0;
    }
    int wait = (ctx && action == HW_BTN_ACTION_TAP) ? ctx->wait : HA_WAIT_NONE;
    if (wait == HA_WAIT_CALLBACK && !ctx->done) wait = HA_WAIT_NONE;

    pthread_mutex_lock(&g_lock);
    int w = -1;
    if (wait == HA_WAIT_REST) {
        for (int i = 0; i < HA_CMD_REST_WAITERS && w < 0; i++)
            if (!g_wait[i].used) w = i;
        if (w < 0) {
            pthread_mutex_unlock(&g_lock);
            printf("[!] HA command '%s' of '%s' not sent: too many waiting Home Assistant commands\n",
                   cmd->command, cmd->device_name[0] ? cmd->device_name : cmd->device);
            fflush(stdout);
            return HA_CMD_TOO_MANY_WAITING;
        }
        memset(&g_wait[w], 0, sizeof(g_wait[w]));
        g_wait[w].used = 1;
    }
    entry_t *e = NULL;
    for (int i = 0; i < HA_CMD_TABLE_MAX && !e; i++)
        if (!g_tab[i].used) e = &g_tab[i];
    if (!e) {
        /* the table is full: the oldest entry is treated as if its 2 s were over (12.4) */
        e = &g_tab[0];
        for (int i = 1; i < HA_CMD_TABLE_MAX; i++)
            if (g_tab[i].sent_ms < e->sent_ms) e = &g_tab[i];
        complete_locked(e, 504, TEXT_NO_ANSWER);
    }
    memset(e, 0, sizeof(*e));
    e->used = 1;
    e->seq = ++g_seq ? g_seq : ++g_seq;
    new_request_id(e->id);
    e->fd = fd;
    e->gen = gen;
    e->sent_ms = now;
    e->deadline_ms = now + g_timeout_ms;
    e->origin = origin;
    e->waiter = w;
    e->done = wait == HA_WAIT_CALLBACK ? ctx->done : NULL;
    e->done_arg = wait == HA_WAIT_CALLBACK ? ctx->done_arg : NULL;
    e->held = -1;
    e->event = dcmd_take();
    cJSON *said = dcmd_sent_begin(e->event); /* device_command waits for the result, command_sent does not */
    e->cmd = *cmd;
    if (w >= 0) g_wait[w].deadline_ms = e->deadline_ms;
    if (action == HW_BTN_ACTION_PRESS || action == HW_BTN_ACTION_REPEAT) {
        held_t *h = held_find(cmd, 1, now);
        h->last_ms = now;
        h->pending = e->seq;
        e->held = (int)(h - g_held);
        if (action == HW_BTN_ACTION_PRESS) {
            h->has_value = cmd->has_value;
            h->num = cmd->num;
            snprintf(h->str, sizeof(h->str), "%s", cmd->str);
            h->has_by = cmd->has_by;
            h->by = cmd->by;
            h->by_repeats = cmd->has_by && cmd->by_repeats;
        } else if (h->has_by) {
            e->cmd.has_by = 1;
            e->cmd.by = h->by;
        } else if (h->has_value) {
            e->cmd.has_value = 1;
            e->cmd.num = h->num;
            snprintf(e->cmd.str, sizeof(e->cmd.str), "%s", h->str);
        }
    }
    char id[HA_CMD_ID_LEN + 1];
    snprintf(id, sizeof(id), "%s", e->id);
    long ts = g_h.wall ? g_h.wall() : (long)time(NULL);
    char *txt = frame_text(e, slot, ts);
    pthread_mutex_unlock(&g_lock);

    int oom = !txt;
    int sent = txt && g_h.send && g_h.send(fd, gen, txt) == 0;
    free(txt);
    dcmd_sent_tell(said, sent);
    if (!sent) {
        /* the connection cannot take the frame: it goes (ws_server.c drops a client that cannot
         * keep up), and the command is answered as without a bridge, nothing waits for it */
        pthread_mutex_lock(&g_lock);
        int found = 0;
        for (int i = 0; i < HA_CMD_TABLE_MAX; i++) {
            if (g_tab[i].used && strcmp(g_tab[i].id, id) == 0) {
                found = 1;
                if (g_tab[i].held >= 0 && g_held[g_tab[i].held].pending == g_tab[i].seq)
                    g_held[g_tab[i].held].pending = 0;
                dcmd_give(g_tab[i].event); /* the sender ends it with this failure */
                memset(&g_tab[i], 0, sizeof(g_tab[i]));
                g_tab[i].waiter = -1;
                g_tab[i].held = -1;
            }
        }
        if (found && w >= 0) memset(&g_wait[w], 0, sizeof(g_wait[w]));
        /* the close is the main loop's (ha_command_tick), as every other close of a client; no
         * memory for the frame is not the connection's fault: it stays */
        if (!oom) {
            g_close_fd = fd;
            g_close_gen = gen;
        }
        pthread_mutex_unlock(&g_lock);
        printf("[!] HA command '%s' of '%s' not sent: %s\n", cmd->command,
               cmd->device_name[0] ? cmd->device_name : cmd->device,
               oom ? "out of memory" : "the bridge's connection did not take it");
        fflush(stdout);
        if (!found && ctx && wait != HA_WAIT_NONE) {
            /* another thread ended the command meanwhile (the bridge left): its answer is already
             * with the waiter or queued for the callback, so the caller must wait for it and must
             * not answer itself (it would answer twice and free what the callback uses) */
            ctx->waiting = 1;
            ctx->waiter = w;
            return 0;
        }
        return HA_CMD_NO_BRIDGE;
    }
    if (ctx && wait != HA_WAIT_NONE) {
        ctx->waiting = 1;
        ctx->waiter = w;
    }
    return 0;
}

int ha_command_wait(int waiter, char *err, size_t errlen) {
    if (err && errlen) err[0] = '\0';
    if (waiter < 0 || waiter >= HA_CMD_REST_WAITERS) return 504;
    for (;;) {
        pthread_mutex_lock(&g_lock);
        waiter_t *w = &g_wait[waiter];
        if (!w->used) {
            pthread_mutex_unlock(&g_lock);
            return 504;
        }
        uint64_t wnow = now_ms();
        if (!w->done && (g_h.pending ? wnow >= w->deadline_ms + HA_CMD_LATE_CAP_MS : wnow >= w->deadline_ms)) {
            /* its 2 s are over and the tick has not seen it (no main loop, or a main loop busy
             * past the cap: the answer could still be unread, but the caller waited enough) */
            for (int i = 0; i < HA_CMD_TABLE_MAX; i++) {
                if (g_tab[i].used && g_tab[i].waiter == waiter) {
                    complete_locked(&g_tab[i], 504, TEXT_NO_ANSWER);
                    break;
                }
            }
            if (!w->done) {
                w->done = 1;
                w->code = 504;
                snprintf(w->err, sizeof(w->err), "%s", TEXT_NO_ANSWER);
            }
        }
        if (w->done) {
            int code = w->code;
            if (err && errlen) snprintf(err, errlen, "%s", w->err);
            memset(w, 0, sizeof(*w));
            pthread_mutex_unlock(&g_lock);
            return code;
        }
        pthread_mutex_unlock(&g_lock);
        usleep(5000);
    }
}

static void log_ignored(const char *why, const char *id) {
    uint64_t now = now_ms();
    if (g_ignored_log_ms && now - g_ignored_log_ms < 1000) {
        g_ignored_quiet++;
        return;
    }
    /* the id as the client sent it, printable characters only: a line break in it would write a
     * line of the sender's choice into the log */
    char safe[25];
    size_t n = 0;
    for (const char *c = id; c && *c && n < sizeof(safe) - 1; c++)
        safe[n++] = (*c >= 0x21 && *c <= 0x7e) ? *c : '?';
    safe[n] = '\0';
    printf("[!] HA command result%s%s ignored: %s", id ? " " : "", safe, why);
    if (g_ignored_quiet) printf(" (%u more ignored in the last second)", g_ignored_quiet);
    printf("\n");
    fflush(stdout);
    g_ignored_log_ms = now ? now : 1;
    g_ignored_quiet = 0;
}

/* Cuts a text that was cut at its buffer's end back to its last whole UTF-8 character, and
 * turns control characters into spaces: it goes into replies and log lines */
static void utf8_whole(char *s) {
    size_t n = strlen(s);
    size_t i = n;
    while (i > 0 && ((unsigned char)s[i - 1] & 0xC0) == 0x80) i--; /* continuation bytes */
    if (i > 0 && ((unsigned char)s[i - 1] & 0x80)) {
        unsigned char lead = (unsigned char)s[i - 1];
        size_t need = (lead & 0xE0) == 0xC0 ? 2 : (lead & 0xF0) == 0xE0 ? 3 : (lead & 0xF8) == 0xF0 ? 4 : 1;
        if (n - (i - 1) < need) s[i - 1] = '\0';
    }
    for (char *c = s; *c; c++)
        if ((unsigned char)*c < 0x20 || *c == 0x7f) *c = ' ';
}

void ha_command_result(const cJSON *req, int fd, unsigned int gen) {
    const cJSON *jid = cJSON_GetObjectItemCaseSensitive(req, "requestId");
    const char *id = cJSON_IsString(jid) ? jid->valuestring : NULL;
    int bfd;
    unsigned int bgen;
    if (!bridge_now(&bfd, &bgen) || bfd != fd || bgen != gen) {
        pthread_mutex_lock(&g_lock);
        log_ignored("not from the bridge's connection", id);
        pthread_mutex_unlock(&g_lock);
        return;
    }
    pthread_mutex_lock(&g_lock);
    entry_t *e = NULL;
    for (int i = 0; id && i < HA_CMD_TABLE_MAX && !e; i++)
        if (g_tab[i].used && g_tab[i].fd == fd && g_tab[i].gen == gen && strcmp(g_tab[i].id, id) == 0) e = &g_tab[i];
    if (!e) {
        log_ignored("unknown requestId (or answered already, or after the 2 s limit)", id);
    } else if (g_h.pending ? now_ms() >= e->deadline_ms + HA_CMD_LATE_CAP_MS : now_ms() >= e->deadline_ms) {
        /* With a main loop, an entry still in the table was not ended by the tick: the main loop
         * has not seen the socket empty since its 2 s ran out, so the answer may have come in
         * time and waited to be read; only past the cap it is late */
        complete_locked(e, 504, TEXT_NO_ANSWER);
        log_ignored("after the 2 s limit", id);
    } else if (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(req, "ok"))) {
        complete_locked(e, 200, NULL);
    } else {
        const cJSON *je = cJSON_GetObjectItemCaseSensitive(req, "error");
        char err[160];
        snprintf(err, sizeof(err), "%s", cJSON_IsString(je) && je->valuestring[0] ? je->valuestring
                                                                                  : "Home Assistant reported an error");
        utf8_whole(err);
        complete_locked(e, 502, err);
    }
    pthread_mutex_unlock(&g_lock);
    drain_done();
}

/* call with g_lock held: every command waiting on a connection that is not the bridge's now */
static void fail_orphans_locked(int connected, int fd, unsigned int gen) {
    for (int i = 0; i < HA_CMD_TABLE_MAX; i++) {
        entry_t *e = &g_tab[i];
        if (e->used && (!connected || e->fd != fd || e->gen != gen)) complete_locked(e, 503, TEXT_NO_BRIDGE);
    }
}

void ha_command_bridge_changed(void) {
    int fd;
    unsigned int gen;
    int connected = bridge_now(&fd, &gen);
    pthread_mutex_lock(&g_lock);
    fail_orphans_locked(connected, fd, gen);
    pthread_mutex_unlock(&g_lock);
}

void ha_command_tick(void) {
    int fd;
    unsigned int gen;
    pthread_mutex_lock(&g_lock);
    int cfd = g_close_fd;
    unsigned int cgen = g_close_gen;
    g_close_fd = -1;
    g_close_gen = 0;
    pthread_mutex_unlock(&g_lock);
    if (cfd >= 0 && g_h.close) g_h.close(cfd, cgen);
    int connected = bridge_now(&fd, &gen);
    int backlog = bridge_backlog();
    pthread_mutex_lock(&g_lock);
    fail_orphans_locked(connected, fd, gen);
    uint64_t now = now_ms();
    for (int i = 0; i < HA_CMD_TABLE_MAX; i++) {
        entry_t *e = &g_tab[i];
        if (e->used && expired_locked(e->deadline_ms, now, backlog)) complete_locked(e, 504, TEXT_NO_ANSWER);
    }
    pthread_mutex_unlock(&g_lock);
    drain_done();
}

int ha_command_waiting(void) {
    int n = 0;
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < HA_CMD_TABLE_MAX; i++) n += g_tab[i].used;
    pthread_mutex_unlock(&g_lock);
    return n;
}

int ha_command_rest_waiters(void) {
    int n = 0;
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < HA_CMD_REST_WAITERS; i++) n += g_wait[i].used;
    pthread_mutex_unlock(&g_lock);
    return n;
}
