/* The command channel of the Home Assistant bridge (docs/API.md 12.4), see ha_command.h */
#define _GNU_SOURCE
#include "ha_command.h"

#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

typedef struct {
    int used;
    char id[HA_CMD_ID_LEN + 1];
    uint64_t serial;   /* order of the sends: the oldest entry has the lowest */
    uint64_t sent_ms;
    ha_waiter_t *w;    /* the sender waiting for it, or NULL */
    char what[96];     /* device and command, for the log */
} entry_t;

typedef struct {
    int used;
    char key[160];     /* origin, slot, device, command key */
    uint64_t sent_ms;  /* its last command */
    uint64_t serial;   /* the entry of its last command */
    uint64_t touched;  /* the newest is kept when the list is full */
} hold_t;

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static ha_cmd_hooks_t g_h;
static int g_fd = -1;
static unsigned int g_gen;
static entry_t g_tab[HA_CMD_TABLE];
static hold_t g_holds[HA_HOLDS_MAX];
static uint64_t g_serial;
static int g_rest_waiting;
/* the connections whose ignored results were logged: one line per connection (12.4), also when
 * the results of two connections arrive in turn. A connection is (fd, generation); the oldest of
 * HA_IGN_LOGGED_MAX is forgotten past that. */
#define HA_IGN_LOGGED_MAX 16
static struct { int fd; unsigned int gen; } g_ign[HA_IGN_LOGGED_MAX];
static int g_ign_count, g_ign_next;
static unsigned int g_ign_lines;

static int ign_seen_locked(int fd, unsigned int gen) {
    for (int i = 0; i < g_ign_count; i++)
        if (g_ign[i].fd == fd && g_ign[i].gen == gen) return 1;
    g_ign[g_ign_next].fd = fd;
    g_ign[g_ign_next].gen = gen;
    g_ign_next = (g_ign_next + 1) % HA_IGN_LOGGED_MAX;
    if (g_ign_count < HA_IGN_LOGGED_MAX) g_ign_count++;
    return 0;
}

static const char *const g_origin_names[HA_ORIGIN_COUNT] = {
    "api", "remote", "bt_remote", "activity", "repair", "mqtt",
};

const char *ha_origin_name(int origin) {
    return (origin >= 0 && origin < HA_ORIGIN_COUNT) ? g_origin_names[origin] : "api";
}

int ha_origin_from_name(const char *name) {
    for (int i = 0; name && i < HA_ORIGIN_COUNT; i++) {
        if (strcmp(name, g_origin_names[i]) == 0) return i;
    }
    return -1;
}

static uint64_t now_ms(void) {
    if (g_h.now_ms) return g_h.now_ms();
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)ts.tv_nsec / 1000000ULL;
}

static void random_bytes(unsigned char *buf, size_t n) {
    if (g_h.random_bytes) {
        g_h.random_bytes(buf, n);
        return;
    }
    int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    size_t got = 0;
    if (fd >= 0) {
        while (got < n) {
            ssize_t r = read(fd, buf + got, n - got);
            if (r <= 0) break;
            got += (size_t)r;
        }
        close(fd);
    }
    for (; got < n; got++) buf[got] = (unsigned char)rand();
}

void ha_cmd_set_hooks(const ha_cmd_hooks_t *hooks) {
    pthread_mutex_lock(&g_lock);
    if (hooks) g_h = *hooks;
    else memset(&g_h, 0, sizeof(g_h));
    pthread_mutex_unlock(&g_lock);
}

/* g_lock held: e's sender (if one waits) gets code; the entry is freed */
static void finish_locked(entry_t *e, int code, const char *error) {
    if (e->w) {
        e->w->done = 1;
        e->w->code = code;
        snprintf(e->w->error, sizeof(e->w->error), "%s", error ? error : "");
    }
    memset(e, 0, sizeof(*e));
}

/* g_lock held: every entry answered code, the held keys forgotten */
static void clear_locked(int code, const char *error) {
    for (int i = 0; i < HA_CMD_TABLE; i++) {
        if (g_tab[i].used) finish_locked(&g_tab[i], code, error);
    }
    memset(g_holds, 0, sizeof(g_holds));
}

void ha_cmd_reset(void) {
    pthread_mutex_lock(&g_lock);
    clear_locked(503, "Home Assistant not connected");
    g_fd = -1;
    g_gen = 0;
    g_rest_waiting = 0;
    g_ign_count = 0;
    g_ign_next = 0;
    g_ign_lines = 0;
    pthread_mutex_unlock(&g_lock);
}

void ha_cmd_set_bridge(int fd, unsigned int gen) {
    pthread_mutex_lock(&g_lock);
    if (fd < 0) gen = 0;
    if (fd != g_fd || gen != g_gen) {
        int n = 0;
        for (int i = 0; i < HA_CMD_TABLE; i++) n += g_tab[i].used;
        /* the commands sent to the old connection get no result now: 503 at once (12.1, 12.5) */
        clear_locked(503, "Home Assistant not connected");
        if (n) printf("[*] HA command: %d command(s) waiting for a result answered 503: the bridge's connection changed\n", n);
        g_fd = fd;
        g_gen = gen;
    }
    pthread_mutex_unlock(&g_lock);
}

int ha_cmd_connected(void) {
    pthread_mutex_lock(&g_lock);
    int r = g_fd >= 0;
    pthread_mutex_unlock(&g_lock);
    return r;
}

/* g_lock held: the entries whose time is over are dropped, their waiters get 504 */
static void expire_locked(uint64_t now) {
    for (int i = 0; i < HA_CMD_TABLE; i++) {
        entry_t *e = &g_tab[i];
        if (e->used && now - e->sent_ms >= HA_CMD_TIMEOUT_MS) {
            printf("[!] HA command %s (%s): no result within %d ms\n", e->id, e->what, HA_CMD_TIMEOUT_MS);
            finish_locked(e, 504, "Home Assistant did not answer");
        }
    }
}

void ha_cmd_expire(void) {
    pthread_mutex_lock(&g_lock);
    expire_locked(now_ms());
    pthread_mutex_unlock(&g_lock);
}

static entry_t *find_id_locked(const char *id) {
    for (int i = 0; i < HA_CMD_TABLE; i++) {
        if (g_tab[i].used && strcmp(g_tab[i].id, id) == 0) return &g_tab[i];
    }
    return NULL;
}

static entry_t *find_serial_locked(uint64_t serial) {
    for (int i = 0; serial && i < HA_CMD_TABLE; i++) {
        if (g_tab[i].used && g_tab[i].serial == serial) return &g_tab[i];
    }
    return NULL;
}

/* g_lock held: a free entry, or the oldest one dropped as if its time were over (12.4) */
static entry_t *take_entry_locked(void) {
    entry_t *oldest = NULL;
    for (int i = 0; i < HA_CMD_TABLE; i++) {
        if (!g_tab[i].used) return &g_tab[i];
        if (!oldest || g_tab[i].serial < oldest->serial) oldest = &g_tab[i];
    }
    printf("[!] HA command %s (%s) dropped: %d commands wait for a result\n", oldest->id, oldest->what, HA_CMD_TABLE);
    finish_locked(oldest, 504, "Home Assistant did not answer");
    return oldest;
}

static void new_id_locked(char *out) {
    static const char alphabet[] = "0123456789abcdefghijklmnopqrstuvwxyz";
    for (;;) {
        unsigned char rnd[HA_CMD_ID_LEN];
        random_bytes(rnd, sizeof(rnd));
        for (int i = 0; i < HA_CMD_ID_LEN; i++) out[i] = alphabet[rnd[i] % (sizeof(alphabet) - 1)];
        out[HA_CMD_ID_LEN] = '\0';
        if (!find_id_locked(out)) return; /* unique among those waiting (12.4) */
    }
}

static hold_t *hold_find_locked(const char *key) {
    for (int i = 0; i < HA_HOLDS_MAX; i++) {
        if (g_holds[i].used && strcmp(g_holds[i].key, key) == 0) return &g_holds[i];
    }
    return NULL;
}

static hold_t *hold_take_locked(const char *key) {
    hold_t *h = hold_find_locked(key);
    if (h) return h;
    hold_t *oldest = NULL;
    for (int i = 0; i < HA_HOLDS_MAX; i++) {
        if (!g_holds[i].used) {
            oldest = &g_holds[i];
            break;
        }
        if (!oldest || g_holds[i].touched < oldest->touched) oldest = &g_holds[i];
    }
    memset(oldest, 0, sizeof(*oldest));
    oldest->used = 1;
    snprintf(oldest->key, sizeof(oldest->key), "%s", key);
    return oldest;
}

static void add_value(cJSON *o, const char *value) {
    if (!value || !value[0]) return;
    cJSON *v = cJSON_Parse(value);
    if (v && (cJSON_IsNumber(v) || cJSON_IsString(v))) cJSON_AddItemToObject(o, "value", v);
    else cJSON_Delete(v);
}

int ha_cmd_send(const ha_cmd_t *c, ha_waiter_t *w) {
    if (!c || !c->device || !c->command) return HA_SEND_FAILED;
    char hkey[160];
    snprintf(hkey, sizeof(hkey), "%d/%d/%s/%s", c->origin, c->slot, c->device, c->command_key ? c->command_key : c->command);

    pthread_mutex_lock(&g_lock);
    uint64_t now = now_ms();
    expire_locked(now);
    if (c->action == HA_ACT_RELEASE) {
        /* a release sends nothing; the held key is over */
        hold_t *h = hold_find_locked(hkey);
        if (h) memset(h, 0, sizeof(*h));
        pthread_mutex_unlock(&g_lock);
        return HA_SKIPPED;
    }
    if (g_fd < 0) {
        pthread_mutex_unlock(&g_lock);
        if (w) {
            w->done = 1;
            w->code = 503;
            snprintf(w->error, sizeof(w->error), "Home Assistant not connected");
        }
        return HA_NO_BRIDGE;
    }
    hold_t *h = NULL;
    if (c->action == HA_ACT_REPEAT) {
        /* a hold sends again only for a step command, at most every 300 ms, and only once the
         * previous command of this key has its result or its time is over (12.4) */
        if (!c->step) {
            pthread_mutex_unlock(&g_lock);
            return HA_SKIPPED;
        }
        h = hold_find_locked(hkey);
        if (h && (now - h->sent_ms < HA_HOLD_INTERVAL_MS || find_serial_locked(h->serial))) {
            pthread_mutex_unlock(&g_lock);
            return HA_SKIPPED;
        }
        /* no press seen (it was lost): this hold is taken for it */
    }

    entry_t *e = take_entry_locked();
    new_id_locked(e->id); /* before e counts as used: it is not compared with itself */
    e->used = 1;
    e->serial = ++g_serial;
    e->sent_ms = now;
    e->w = w;
    snprintf(e->what, sizeof(e->what), "device %s, %s, %s", c->device, c->command, ha_origin_name(c->origin));
    if (w) {
        memset(w, 0, sizeof(*w));
        w->deadline_ms = now + HA_CMD_TIMEOUT_MS;
        snprintf(w->request_id, sizeof(w->request_id), "%s", e->id);
    }
    if (c->step && (c->action == HA_ACT_PRESS || c->action == HA_ACT_REPEAT)) {
        if (!h) h = hold_take_locked(hkey);
        h->sent_ms = now;
        h->serial = e->serial;
        h->touched = e->serial;
    }
    uint64_t serial = e->serial;
    int fd = g_fd;
    unsigned int gen = g_gen;

    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "type", "ha_command");
    cJSON_AddStringToObject(o, "requestId", e->id);
    cJSON_AddNumberToObject(o, "ts", (double)(g_h.wall_s ? g_h.wall_s() : (long)time(NULL)));
    cJSON_AddStringToObject(o, "device", c->device);
    cJSON_AddStringToObject(o, "deviceKey", c->device_key ? c->device_key : "");
    cJSON_AddStringToObject(o, "command", c->command);
    cJSON_AddStringToObject(o, "commandKey", c->command_key ? c->command_key : "");
    add_value(o, c->value);
    cJSON_AddStringToObject(o, "origin", ha_origin_name(c->origin));
    if (c->origin == HA_ORIGIN_REMOTE && c->slot > 0) cJSON_AddNumberToObject(o, "slot", c->slot);
    char *text = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    int (*send_fn)(int, unsigned int, const char *) = g_h.send; /* read under the lock */
    pthread_mutex_unlock(&g_lock);

    /* outside the lock: the WebSocket server has its own */
    int sent = text && send_fn && send_fn(fd, gen, text) == 0;
    free(text);
    if (!sent) {
        pthread_mutex_lock(&g_lock);
        entry_t *mine = find_serial_locked(serial);
        if (mine) finish_locked(mine, 503, "Home Assistant not connected");
        pthread_mutex_unlock(&g_lock);
        return HA_NO_BRIDGE;
    }
    return HA_SENT;
}

int ha_cmd_result(const cJSON *msg, int fd, unsigned int gen) {
    const char *id = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(msg, "requestId"));
    const cJSON *ok = cJSON_GetObjectItemCaseSensitive(msg, "ok");
    const char *err = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(msg, "error"));
    pthread_mutex_lock(&g_lock);
    expire_locked(now_ms());
    const char *why = NULL;
    entry_t *e = NULL;
    if (fd < 0 || fd != g_fd || gen != g_gen) why = "not from the bridge's connection";
    else if (!id || !(e = find_id_locked(id))) why = "unknown requestId, or its 2 s are over";
    if (why) {
        if (!ign_seen_locked(fd, gen)) {
            g_ign_lines++;
            printf("[!] HA command: ha_command_result for %s ignored: %s (once per connection)\n", id ? id : "(none)", why);
        }
        pthread_mutex_unlock(&g_lock);
        return 0;
    }
    if (cJSON_IsTrue(ok)) {
        finish_locked(e, 200, NULL);
    } else {
        char error[HA_CMD_ERROR_MAX];
        snprintf(error, sizeof(error), "%s", err && err[0] ? err : "Home Assistant refused the command");
        /* remote keys, screen buttons and steps show the failure nowhere else (12.4) */
        printf("[!] HA command %s (%s) failed: %s\n", e->id, e->what, error);
        finish_locked(e, 502, error);
    }
    pthread_mutex_unlock(&g_lock);
    return 1;
}

/* g_lock held */
static void unlink_locked(ha_waiter_t *w) {
    for (int i = 0; i < HA_CMD_TABLE; i++) {
        if (g_tab[i].used && g_tab[i].w == w) g_tab[i].w = NULL;
    }
}

int ha_waiter_check(ha_waiter_t *w) {
    if (!w) return 0;
    pthread_mutex_lock(&g_lock);
    if (!w->done) {
        uint64_t now = now_ms();
        expire_locked(now);
        if (!w->done && now >= w->deadline_ms) {
            /* not linked to an entry any more (it cannot be: the entry's time is the same), or
             * never sent: its time is over */
            unlink_locked(w);
            w->done = 1;
            w->code = 504;
            snprintf(w->error, sizeof(w->error), "Home Assistant did not answer");
        }
    }
    int code = w->done ? w->code : 0;
    pthread_mutex_unlock(&g_lock);
    return code;
}

void ha_waiter_drop(ha_waiter_t *w) {
    if (!w) return;
    pthread_mutex_lock(&g_lock);
    unlink_locked(w);
    pthread_mutex_unlock(&g_lock);
}

int ha_cmd_wait(ha_waiter_t *w) {
    int code;
    while ((code = ha_waiter_check(w)) == 0) {
        pthread_mutex_lock(&g_lock);
        void (*sleep_fn)(int) = g_h.sleep_ms;
        pthread_mutex_unlock(&g_lock);
        if (sleep_fn) sleep_fn(10);
        else usleep(10000);
    }
    return code;
}

int ha_cmd_rest_take(void) {
    pthread_mutex_lock(&g_lock);
    int ok = g_rest_waiting < HA_CMD_REST_WAITERS;
    if (ok) g_rest_waiting++;
    pthread_mutex_unlock(&g_lock);
    return ok;
}

void ha_cmd_rest_give(void) {
    pthread_mutex_lock(&g_lock);
    if (g_rest_waiting > 0) g_rest_waiting--;
    pthread_mutex_unlock(&g_lock);
}

int ha_cmd_pending(void) {
    pthread_mutex_lock(&g_lock);
    int n = 0;
    for (int i = 0; i < HA_CMD_TABLE; i++) n += g_tab[i].used;
    pthread_mutex_unlock(&g_lock);
    return n;
}

int ha_cmd_holds(void) {
    pthread_mutex_lock(&g_lock);
    int n = 0;
    for (int i = 0; i < HA_HOLDS_MAX; i++) n += g_holds[i].used;
    pthread_mutex_unlock(&g_lock);
    return n;
}

unsigned int ha_cmd_ignored_lines(void) {
    pthread_mutex_lock(&g_lock);
    unsigned int n = g_ign_lines;
    pthread_mutex_unlock(&g_lock);
    return n;
}
