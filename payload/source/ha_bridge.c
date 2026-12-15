/* Home Assistant bridge: connection, catalog thread, stored instance, status, forget.
 * See ha_bridge.h and docs/API.md section 12. */
#define _GNU_SOURCE
#include "ha_bridge.h"
#include "ha_catalog.h"
#include "atomic_file.h"
#include "utf8_cut.h"

#include <ctype.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define ROLE_ADMIN_VALUE 2 /* enum http_role ROLE_ADMIN (http_auth.h), not included: tests link this file alone */

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
/* HA_BRIDGE_STATE_FILE is written under this one, never under g_lock: the main loop takes g_lock
 * and must not wait for the flash (12.1) */
static pthread_mutex_t g_save_lock = PTHREAD_MUTEX_INITIALIZER;
static unsigned long g_state_seq;   /* under g_lock: the version of the state last built */
static unsigned long g_written_seq; /* under g_save_lock: the version last written */
static ha_bridge_hooks_t g_h;
static char g_path[256] = HA_BRIDGE_STATE_FILE;

/* stored (HA_BRIDGE_STATE_FILE) */
static int g_have_instance;
static char g_instance[40];
static char g_name[HA_TEXT_MAX + 1];
static long g_left;         /* when the bridge last left (wall clock), 0: never since stored */
static long g_next_id;      /* haNextId */
static int g_import_pending; /* an import took Home Assistant devices; no catalog since (12.3) */
static cJSON *g_retired;    /* haRetiredIds */

/* runtime */
static int g_bridge_fd = -1;
static unsigned int g_bridge_gen;
static long g_since;        /* when the bridge connected (wall clock) */
static int g_applying;      /* set and cleared under g_lock, read atomically (the write gate) */
static int g_have_last_change;
static double g_last_change; /* monotonic seconds of the last catalog that changed something */
static double g_next_auth_check; /* monotonic seconds of the next 1 s auth/role recheck */
static double (*g_clock)(void);
static void (*g_change_listener)(void); /* the bridge's connection changed (ha_command.c, 12.4) */
static int g_later_writes;  /* state_write_later threads not done yet (atomic) */

/* frames and closes for the main loop (ha_bridge_tick) */
typedef struct out {
    int fd;
    unsigned int gen;
    char *text;   /* NULL: close the connection */
    struct out *next;
} out_t;
static out_t *g_out_head, *g_out_tail;

/* ids of HomeAssistant devices removed whose remote-map pages are still to drop (under g_lock) */
static cJSON *g_drop_ids;

static double mono_now(void) {
    if (g_clock) return g_clock();
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

void ha_bridge_set_hooks(const ha_bridge_hooks_t *hooks) {
    pthread_mutex_lock(&g_lock);
    if (hooks) g_h = *hooks;
    else memset(&g_h, 0, sizeof(g_h));
    pthread_mutex_unlock(&g_lock);
}

void ha_bridge_set_state_path(const char *path) {
    pthread_mutex_lock(&g_lock);
    snprintf(g_path, sizeof(g_path), "%s", path && path[0] ? path : HA_BRIDGE_STATE_FILE);
    pthread_mutex_unlock(&g_lock);
}

void ha_bridge_set_clock(double (*now)(void)) {
    g_clock = now;
}

/* call with g_lock held */
static void queue_out(int fd, unsigned int gen, char *text) {
    out_t *o = (out_t *)calloc(1, sizeof(*o));
    if (!o) {
        free(text);
        return;
    }
    o->fd = fd;
    o->gen = gen;
    o->text = text;
    if (g_out_tail) g_out_tail->next = o;
    else g_out_head = o;
    g_out_tail = o;
}

/* ------------------------------------------------------------------------------------------ */
/* The stored state */

/* call with g_lock held */
static void state_clear(void) {
    g_have_instance = 0;
    g_instance[0] = g_name[0] = '\0';
    g_left = 0;
    g_next_id = 0;
    g_import_pending = 0;
    cJSON_Delete(g_retired);
    g_retired = cJSON_CreateArray();
}

/* call with g_lock held: the stored state as text (to write with state_write once g_lock is
 * released), and its version in *seq */
static char *state_text(unsigned long *seq) {
    cJSON *o = cJSON_CreateObject();
    if (!o) return NULL;
    if (g_have_instance) {
        cJSON_AddStringToObject(o, "instance", g_instance);
        cJSON_AddStringToObject(o, "name", g_name);
    } else {
        cJSON_AddNullToObject(o, "instance");
        cJSON_AddNullToObject(o, "name");
    }
    if (g_left) cJSON_AddNumberToObject(o, "left", (double)g_left);
    else cJSON_AddNullToObject(o, "left");
    cJSON_AddNumberToObject(o, "haNextId", (double)g_next_id);
    if (g_import_pending) cJSON_AddTrueToObject(o, "haImportPending");
    cJSON_AddItemToObject(o, "haRetiredIds", g_retired ? cJSON_Duplicate(g_retired, 1) : cJSON_CreateArray());
    char *txt = cJSON_Print(o);
    cJSON_Delete(o);
    *seq = ++g_state_seq;
    return txt;
}

/* call WITHOUT g_lock: writes (and frees) a text from state_text, unless a newer one was written
 * already. 0 when written or superseded. */
static int state_write(char *txt, unsigned long seq) {
    if (!txt) return -1;
    pthread_mutex_lock(&g_save_lock);
    int rc = 0;
    if (seq > g_written_seq) {
        char path[sizeof(g_path)];
        pthread_mutex_lock(&g_lock);
        snprintf(path, sizeof(path), "%s", g_path);
        pthread_mutex_unlock(&g_lock);
        rc = atomic_file_write_str(path, txt);
        if (rc == 0) g_written_seq = seq;
        else printf("[-] HA bridge: could not write %s\n", path);
    }
    pthread_mutex_unlock(&g_save_lock);
    free(txt);
    return rc;
}

/* call with g_lock held: remember the removed devices of ids->removed for ha_bridge_drop_pages */
static void queue_drops(const cJSON *removed) {
    const cJSON *e;
    cJSON_ArrayForEach(e, removed) {
        if (!cJSON_IsString(e)) continue;
        if (!g_drop_ids) g_drop_ids = cJSON_CreateArray();
        if (g_drop_ids) cJSON_AddItemToArray(g_drop_ids, cJSON_CreateString(e->valuestring));
    }
}

/* The stored state as it was, to put back when its write (or the devices.json write after it)
 * failed: ha_bridge.json is written BEFORE devices.json, so devices.json never names an id or an
 * instance the state file does not have (12.1) */
typedef struct {
    int have_instance;
    char instance[sizeof(g_instance)];
    char name[sizeof(g_name)];
    long left;
    long next_id;
    int import_pending;
    cJSON *retired;
} state_saved_t;

/* call with g_lock held */
static void state_keep(state_saved_t *s) {
    s->have_instance = g_have_instance;
    memcpy(s->instance, g_instance, sizeof(s->instance));
    memcpy(s->name, g_name, sizeof(s->name));
    s->left = g_left;
    s->next_id = g_next_id;
    s->import_pending = g_import_pending;
    s->retired = cJSON_Duplicate(g_retired, 1);
}

/* call with g_lock held: back to s (s->retired is taken) */
static void state_put_back(state_saved_t *s) {
    g_have_instance = s->have_instance;
    memcpy(g_instance, s->instance, sizeof(g_instance));
    memcpy(g_name, s->name, sizeof(g_name));
    g_left = s->left;
    g_next_id = s->next_id;
    g_import_pending = s->import_pending;
    if (s->retired) {
        cJSON_Delete(g_retired);
        g_retired = s->retired;
        s->retired = NULL;
    }
}

/* a devices.json write after the state's failed: the state goes back as it was, in memory and
 * (as far as the flash lets it) in the file */
static void state_undo(state_saved_t *s) {
    pthread_mutex_lock(&g_lock);
    state_put_back(s);
    unsigned long seq = 0;
    char *st = state_text(&seq);
    pthread_mutex_unlock(&g_lock);
    state_write(st, seq);
}

void ha_bridge_drop_pages(void) {
    pthread_mutex_lock(&g_lock);
    cJSON *ids = g_drop_ids;
    g_drop_ids = NULL;
    void (*drop)(const char *) = g_h.drop_page;
    pthread_mutex_unlock(&g_lock);
    const cJSON *e;
    cJSON_ArrayForEach(e, ids) {
        if (drop && cJSON_IsString(e)) drop(e->valuestring);
    }
    cJSON_Delete(ids);
}

int ha_bridge_init(void) {
    pthread_mutex_lock(&g_lock);
    state_clear();
    FILE *f = fopen(g_path, "rb");
    char *buf = NULL;
    if (f) {
        buf = (char *)calloc(1, 64 * 1024);
        if (buf && fread(buf, 1, 64 * 1024 - 1, f) == 0) buf[0] = '\0';
        fclose(f);
    }
    cJSON *o = buf ? cJSON_Parse(buf) : NULL;
    free(buf);
    if (o) {
        const cJSON *ji = cJSON_GetObjectItemCaseSensitive(o, "instance");
        const cJSON *jn = cJSON_GetObjectItemCaseSensitive(o, "name");
        if (cJSON_IsString(ji) && strlen(ji->valuestring) == 32 && cJSON_IsString(jn)) {
            g_have_instance = 1;
            snprintf(g_instance, sizeof(g_instance), "%s", ji->valuestring);
            snprintf(g_name, sizeof(g_name), "%s", jn->valuestring);
        }
        const cJSON *jl = cJSON_GetObjectItemCaseSensitive(o, "left");
        if (cJSON_IsNumber(jl) && jl->valuedouble > 0) g_left = (long)jl->valuedouble;
        const cJSON *jx = cJSON_GetObjectItemCaseSensitive(o, "haNextId");
        if (cJSON_IsNumber(jx) && jx->valuedouble > 0 && jx->valuedouble <= (double)HA_ID_MAX) g_next_id = (long)jx->valuedouble;
        g_import_pending = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(o, "haImportPending"));
        const cJSON *jr = cJSON_GetObjectItemCaseSensitive(o, "haRetiredIds");
        const cJSON *e;
        cJSON_ArrayForEach(e, jr) {
            if (cJSON_IsString(e)) ha_retire_id(g_retired, e->valuestring);
        }
        cJSON_Delete(o);
    }
    int have = g_have_instance;
    pthread_mutex_unlock(&g_lock);
    return have;
}

void ha_bridge_reset(void) {
    pthread_mutex_lock(&g_lock);
    g_bridge_fd = -1;
    g_bridge_gen = 0;
    g_since = 0;
    __atomic_store_n(&g_applying, 0, __ATOMIC_RELEASE);
    g_have_last_change = 0;
    g_next_auth_check = 0;
    cJSON_Delete(g_drop_ids);
    g_drop_ids = NULL;
    while (g_out_head) {
        out_t *o = g_out_head;
        g_out_head = o->next;
        free(o->text);
        free(o);
    }
    g_out_tail = NULL;
    state_clear();
    pthread_mutex_unlock(&g_lock);
}

int ha_bridge_id_retired(const char *id) {
    pthread_mutex_lock(&g_lock);
    int r = ha_id_retired(g_retired, id);
    pthread_mutex_unlock(&g_lock);
    return r;
}

cJSON *ha_bridge_retired_copy(void) {
    pthread_mutex_lock(&g_lock);
    cJSON *r = g_retired ? cJSON_Duplicate(g_retired, 1) : cJSON_CreateArray();
    pthread_mutex_unlock(&g_lock);
    return r;
}

int ha_bridge_retire_id(const char *id) {
    char *st = NULL;
    unsigned long seq = 0;
    state_saved_t old = {0};
    pthread_mutex_lock(&g_lock);
    if (!ha_id_retired(g_retired, id)) {
        state_keep(&old);
        ha_retire_id(g_retired, id);
        st = state_text(&seq);
    }
    pthread_mutex_unlock(&g_lock);
    int rc = 0;
    if (st && state_write(st, seq) != 0) {
        pthread_mutex_lock(&g_lock);
        state_put_back(&old);
        pthread_mutex_unlock(&g_lock);
        rc = -1;
    }
    cJSON_Delete(old.retired);
    return rc;
}

int ha_bridge_import_took(long above) {
    if (above >= HA_ID_MAX) above = HA_ID_MAX - 1;
    state_saved_t old = {0};
    pthread_mutex_lock(&g_lock);
    state_keep(&old);
    if (above > 0 && g_next_id < above + 1) g_next_id = above + 1;
    g_import_pending = 1;
    unsigned long seq = 0;
    char *st = state_text(&seq);
    pthread_mutex_unlock(&g_lock);
    int rc = 0;
    if (state_write(st, seq) != 0) {
        pthread_mutex_lock(&g_lock);
        state_put_back(&old);
        pthread_mutex_unlock(&g_lock);
        rc = -1;
    }
    cJSON_Delete(old.retired);
    return rc;
}

int ha_bridge_have_instance(void) {
    pthread_mutex_lock(&g_lock);
    int r = g_have_instance;
    pthread_mutex_unlock(&g_lock);
    return r;
}

int ha_bridge_applying(void) {
    /* no lock: every writer's lock_for_write asks, on the main loop too */
    return __atomic_load_n(&g_applying, __ATOMIC_ACQUIRE);
}

void ha_bridge_set_change_listener(void (*fn)(void)) {
    pthread_mutex_lock(&g_lock);
    g_change_listener = fn;
    pthread_mutex_unlock(&g_lock);
}

/* the listener, called without g_lock: it reads the bridge through ha_bridge_current() */
static void notify_change(void) {
    pthread_mutex_lock(&g_lock);
    void (*fn)(void) = g_change_listener;
    pthread_mutex_unlock(&g_lock);
    if (fn) fn();
}

int ha_bridge_current(int *fd, unsigned int *gen) {
    pthread_mutex_lock(&g_lock);
    int r = g_bridge_fd >= 0;
    if (fd) *fd = r ? g_bridge_fd : -1;
    if (gen) *gen = r ? g_bridge_gen : 0;
    pthread_mutex_unlock(&g_lock);
    return r;
}

int ha_bridge_is_bridge(int fd, unsigned int gen) {
    pthread_mutex_lock(&g_lock);
    int r = g_bridge_fd >= 0 && g_bridge_fd == fd && g_bridge_gen == gen;
    pthread_mutex_unlock(&g_lock);
    return r;
}

/* ------------------------------------------------------------------------------------------ */
/* Status (12.6) */

/* call with g_lock held */
static cJSON *status_locked(int devices, int not_exported) {
    cJSON *s = cJSON_CreateObject();
    if (!s) return NULL;
    int connected = g_bridge_fd >= 0;
    cJSON_AddBoolToObject(s, "connected", connected);
    if (g_have_instance) {
        cJSON_AddStringToObject(s, "instance", g_instance);
        cJSON_AddStringToObject(s, "name", g_name);
    } else {
        cJSON_AddNullToObject(s, "instance");
        cJSON_AddNullToObject(s, "name");
    }
    long since = connected ? g_since : (g_have_instance ? g_left : 0);
    if (since > 0) cJSON_AddNumberToObject(s, "since", (double)since);
    else cJSON_AddNullToObject(s, "since");
    cJSON_AddNumberToObject(s, "devices", devices);
    cJSON_AddNumberToObject(s, "notExported", not_exported);
    return s;
}

static void counts_of(const cJSON *root, int *devices, int *not_exported) {
    *devices = *not_exported = 0;
    if (root) {
        ha_counts(root, devices, not_exported);
        return;
    }
    if (g_h.counts) {
        g_h.counts(devices, not_exported);
        return;
    }
    cJSON *copy = g_h.devices_copy ? g_h.devices_copy() : NULL;
    ha_counts(copy, devices, not_exported);
    cJSON_Delete(copy);
}

cJSON *ha_bridge_status(const cJSON *devices_root) {
    int n, ne;
    counts_of(devices_root, &n, &ne);
    pthread_mutex_lock(&g_lock);
    cJSON *s = status_locked(n, ne);
    pthread_mutex_unlock(&g_lock);
    return s;
}

static void emit_status(const cJSON *devices_root) {
    if (!g_h.emit) return;
    cJSON *s = ha_bridge_status(devices_root);
    if (s) g_h.emit(s);
}

/* ------------------------------------------------------------------------------------------ */
/* The catalog */

static cJSON *ack_base(const cJSON *req) {
    cJSON *r = cJSON_CreateObject();
    cJSON_AddStringToObject(r, "type", "ack");
    cJSON_AddStringToObject(r, "action", "ha_catalog");
    const cJSON *mid = cJSON_GetObjectItemCaseSensitive(req, "msgId");
    if (cJSON_IsNumber(mid)) cJSON_AddNumberToObject(r, "msgId", mid->valuedouble);
    const cJSON *id = cJSON_GetObjectItemCaseSensitive(req, "id");
    if (cJSON_IsString(id) && id->valuestring[0]) {
        char idbuf[65];
        utf8_copy(idbuf, sizeof(idbuf), id->valuestring);
        cJSON_AddStringToObject(r, "id", idbuf);
    }
    return r;
}

static cJSON *refusal(const cJSON *req, int code, const char *reason, const char *error) {
    cJSON *r = ack_base(req);
    cJSON_AddFalseToObject(r, "ok");
    cJSON_AddNumberToObject(r, "code", code);
    if (reason) cJSON_AddStringToObject(r, "reason", reason);
    cJSON_AddStringToObject(r, "error", error);
    return r;
}

/* 409 "instance": the stored instance and name (call with g_lock held) */
static cJSON *refusal_instance(const cJSON *req) {
    char msg[160];
    snprintf(msg, sizeof(msg), "Home Assistant instance %s (%s) is stored", g_name, g_instance);
    cJSON *r = refusal(req, 409, "instance", msg);
    cJSON_AddStringToObject(r, "instance", g_instance);
    cJSON_AddStringToObject(r, "name", g_name);
    return r;
}

typedef struct {
    cJSON *req;
    int fd;
    unsigned int gen;
} job_t;

/* When the references cannot be read, every HomeAssistant device and command counts as used so
 * nothing is removed by mistake */
static cJSON *refs_all_ha(const cJSON *root) {
    cJSON *refs = ha_refs_new();
    const cJSON *d;
    cJSON_ArrayForEach(d, cJSON_GetObjectItemCaseSensitive(root, "devices")) {
        char id[32];
        ha_id_text(d, id, sizeof(id));
        if (!ha_is_device(d) || !id[0]) continue;
        cJSON *one = cJSON_CreateObject();
        cJSON_AddItemToObject(one, "deviceId", cJSON_CreateString(id));
        ha_refs_add_tree(refs, one);
        cJSON_Delete(one);
        const cJSON *c;
        cJSON_ArrayForEach(c, cJSON_GetObjectItemCaseSensitive(d, "commands")) {
            cJSON *step = cJSON_CreateObject();
            cJSON_AddStringToObject(step, "deviceId", id);
            const cJSON *cn = cJSON_GetObjectItemCaseSensitive(c, "name");
            if (cJSON_IsString(cn)) cJSON_AddStringToObject(step, "command", cn->valuestring);
            ha_refs_add_tree(refs, step);
            cJSON_Delete(step);
        }
    }
    return refs;
}

/* The catalog, applied; returns the ack. Runs on the catalog thread with g_applying set. */
static cJSON *apply_catalog(const cJSON *req, int fd, unsigned int gen) {
    char err[HA_ERR_MAX];
    int rc = ha_catalog_check(req, err, sizeof(err));
    if (rc) return refusal(req, rc, NULL, err);
    /* the instance id in either case (12.2), stored and compared in lower case */
    char inst[sizeof(g_instance)];
    {
        const char *ri = cJSON_GetObjectItemCaseSensitive(req, "instance")->valuestring;
        size_t i = 0;
        for (; ri[i] && i + 1 < sizeof(inst); i++) inst[i] = (char)tolower((unsigned char)ri[i]);
        inst[i] = '\0';
    }
    const char *name = cJSON_GetObjectItemCaseSensitive(req, "name")->valuestring;

    /* A writer that holds the config store's lock now makes this thread wait for its save; the
     * writers that come later are refused (the gate, set before this thread started), so the
     * copy stays the stored tree while this thread works on it without the lock: the readers on
     * the main loop never wait for a catalog (12.1). The lock is taken again only to publish
     * (save_devices_gated). */
    if (g_h.lock) g_h.lock();
    cJSON *root = g_h.devices_copy ? g_h.devices_copy() : NULL;
    if (g_h.unlock) g_h.unlock();
    if (!root) return refusal(req, 500, NULL, "devices.json could not be read");
    int n_ha = 0;
    ha_counts(root, &n_ha, NULL);

    pthread_mutex_lock(&g_lock);
    if (g_have_instance && n_ha > 0 && strcmp(g_instance, inst) != 0) {
        cJSON *r = refusal_instance(req);
        pthread_mutex_unlock(&g_lock);
        cJSON_Delete(root);
        return r;
    }
    ha_ids_t ids = {g_next_id, cJSON_Duplicate(g_retired, 1), cJSON_CreateArray()};
    int name_changed = !g_have_instance || strcmp(g_instance, inst) != 0 || strcmp(g_name, name) != 0;
    pthread_mutex_unlock(&g_lock);

    cJSON *refs = g_h.refs ? g_h.refs(root) : NULL;
    if (!refs) refs = refs_all_ha(root);
    ha_merge_result_t res;
    rc = ha_catalog_merge(root, req, refs, &ids, &res);
    cJSON_Delete(refs);
    cJSON *ack = NULL;
    if (rc) {
        ack = refusal(req, rc, NULL, res.error);
        if (res.clashes) cJSON_AddItemToObject(ack, "clashes", cJSON_Duplicate(res.clashes, 1));
        if (res.over) cJSON_AddItemToObject(ack, "devices", cJSON_Duplicate(res.over, 1));
        goto done;
    }

    int any_change = res.changed || name_changed;
    pthread_mutex_lock(&g_lock);
    double now = mono_now();
    double since_last = now - g_last_change;
    int too_soon = any_change && g_have_last_change && since_last < HA_CATALOG_INTERVAL_S;
    pthread_mutex_unlock(&g_lock);
    if (too_soon) {
        int wait = (int)ceil(HA_CATALOG_INTERVAL_S - since_last);
        if (wait < 1) wait = 1;
        ack = refusal(req, 429, NULL, "too soon after the last catalog");
        cJSON_AddNumberToObject(ack, "retry_after", wait);
        goto done;
    }
    /* ha_bridge.json first (its ids and instance), devices.json after: a devices.json that names
     * an id the state file lacks could give that id again after a restart */
    pthread_mutex_lock(&g_lock);
    int state_changed = name_changed || g_import_pending || ids.next_id != g_next_id ||
                        !cJSON_Compare(ids.retired, g_retired, 1);
    state_saved_t old = {0};
    unsigned long seq = 0;
    char *st = NULL;
    if (state_changed) {
        state_keep(&old);
        if (!g_have_instance || strcmp(g_instance, inst) != 0) g_left = 0; /* a new instance never connected */
        g_have_instance = 1;
        snprintf(g_instance, sizeof(g_instance), "%s", inst);
        snprintf(g_name, sizeof(g_name), "%s", name);
        g_next_id = ids.next_id;
        g_import_pending = 0; /* the catalog took the imported devices back (or let them leave) */
        cJSON_Delete(g_retired);
        g_retired = ids.retired;
        ids.retired = NULL;
        st = state_text(&seq);
    }
    pthread_mutex_unlock(&g_lock);
    if (st && state_write(st, seq) != 0) {
        pthread_mutex_lock(&g_lock);
        state_put_back(&old);
        pthread_mutex_unlock(&g_lock);
        cJSON_Delete(old.retired);
        ack = refusal(req, 500, NULL, "ha_bridge.json could not be written (flash full?)");
        goto done;
    }
    if (res.changed) {
        int src = -1;
        if (g_h.save_devices_gated) {
            src = g_h.save_devices_gated(root);
        } else if (g_h.save_devices) {
            if (g_h.lock) g_h.lock();
            src = g_h.save_devices(root);
            if (g_h.unlock) g_h.unlock();
        }
        if (src == 0) {
            root = NULL; /* the store took it */
        } else {
            if (state_changed) state_undo(&old);
            cJSON_Delete(old.retired);
            ack = refusal(req, src == -2 ? 413 : 500, NULL,
                          src == -2 ? "devices.json would reach 1000000 bytes"
                                    : "devices.json could not be written (flash full?)");
            goto done;
        }
    }
    cJSON_Delete(old.retired);

    pthread_mutex_lock(&g_lock);
    if (any_change) {
        g_have_last_change = 1;
        g_last_change = now;
    }
    queue_drops(ids.removed);

    /* this connection takes the place (12.1); the old one is closed */
    int became = 0;
    int alive = g_h.alive ? g_h.alive(fd, gen) : 1;
    if (alive && !(g_bridge_fd == fd && g_bridge_gen == gen)) {
        if (g_bridge_fd >= 0) queue_out(g_bridge_fd, g_bridge_gen, NULL);
        g_bridge_fd = fd;
        g_bridge_gen = gen;
        g_since = (long)time(NULL);
        became = 1;
    }
    pthread_mutex_unlock(&g_lock);
    ha_bridge_drop_pages();
    if (became) {
        /* commands still waiting for the old connection's results are answered 503 (12.1) */
        notify_change();
        if (g_h.ping_every) g_h.ping_every(fd, gen, HA_BRIDGE_PING_S);
        printf("[*] HA bridge: %s (instance %s) connected\n", name, inst);
    }
    if (any_change) printf("[*] HA bridge: catalog applied, %d devices%s\n", cJSON_GetArraySize(res.devices),
                           res.removed ? ", unused ones removed" : "");

    ack = ack_base(req);
    cJSON_AddTrueToObject(ack, "ok");
    cJSON_AddBoolToObject(ack, "changed", any_change);
    cJSON_AddItemToObject(ack, "devices", res.devices);
    cJSON_AddItemToObject(ack, "keptNames", res.kept_names);
    res.devices = res.kept_names = NULL;
    if (became || any_change) emit_status(NULL);
done:
    cJSON_Delete(root);
    cJSON_Delete(ids.retired);
    cJSON_Delete(ids.removed);
    ha_merge_result_free(&res);
    return ack;
}

static void *catalog_thread(void *arg) {
    job_t *job = (job_t *)arg;
    cJSON *ack = apply_catalog(job->req, job->fd, job->gen);
    char *txt = ack ? cJSON_PrintUnformatted(ack) : NULL;
    cJSON_Delete(ack);
    pthread_mutex_lock(&g_lock);
    if (txt) queue_out(job->fd, job->gen, txt);
    __atomic_store_n(&g_applying, 0, __ATOMIC_RELEASE);
    pthread_mutex_unlock(&g_lock);
    cJSON_Delete(job->req);
    free(job);
    return NULL;
}

cJSON *ha_bridge_catalog(const cJSON *req, int fd, unsigned int gen, int may_bridge) {
    if (!may_bridge || (g_h.auth_enabled && !g_h.auth_enabled()))
        return refusal(req, 403, NULL, "the bridge needs an admin token while authentication is on");
    pthread_mutex_lock(&g_lock);
    if (g_applying) {
        pthread_mutex_unlock(&g_lock);
        return refusal(req, 409, "applying", CATALOG_APPLYING_TEXT);
    }
    __atomic_store_n(&g_applying, 1, __ATOMIC_RELEASE);
    pthread_mutex_unlock(&g_lock);

    job_t *job = (job_t *)calloc(1, sizeof(*job));
    if (job) job->req = cJSON_Duplicate(req, 1);
    pthread_t th;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    pthread_attr_setstacksize(&attr, 256 * 1024);
    int ok = job && job->req;
    if (ok) {
        job->fd = fd;
        job->gen = gen;
        ok = pthread_create(&th, &attr, catalog_thread, job) == 0;
    }
    pthread_attr_destroy(&attr);
    if (!ok) {
        if (job) cJSON_Delete(job->req);
        free(job);
        pthread_mutex_lock(&g_lock);
        __atomic_store_n(&g_applying, 0, __ATOMIC_RELEASE);
        pthread_mutex_unlock(&g_lock);
        return refusal(req, 500, NULL, "could not start applying the catalog");
    }
    return NULL;
}

static int busy(void) {
    return ha_bridge_applying() || __atomic_load_n(&g_later_writes, __ATOMIC_ACQUIRE) > 0;
}

int ha_bridge_wait_idle(int ms) {
    for (int i = 0; i < ms; i += 5) {
        if (!busy()) return 0;
        usleep(5000);
    }
    return busy() ? -1 : 0;
}

/* ------------------------------------------------------------------------------------------ */
/* Main loop */

typedef struct {
    char *text;
    unsigned long seq;
} later_write_t;

static void *later_write_thread(void *arg) {
    later_write_t *w = (later_write_t *)arg;
    state_write(w->text, w->seq);
    free(w);
    __atomic_sub_fetch(&g_later_writes, 1, __ATOMIC_ACQ_REL);
    return NULL;
}

/* The state written off the main loop (the flash's fsync can take long): on a thread of its own;
 * state_write's numbering keeps a newer text from being overwritten by this one. Written here
 * when no thread can be started. */
static void state_write_later(char *text, unsigned long seq) {
    later_write_t *w = (later_write_t *)calloc(1, sizeof(*w));
    pthread_t th;
    pthread_attr_t attr;
    int ok = 0;
    if (w && pthread_attr_init(&attr) == 0) {
        w->text = text;
        w->seq = seq;
        pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
        pthread_attr_setstacksize(&attr, 64 * 1024);
        __atomic_add_fetch(&g_later_writes, 1, __ATOMIC_ACQ_REL);
        ok = pthread_create(&th, &attr, later_write_thread, w) == 0;
        if (!ok) __atomic_sub_fetch(&g_later_writes, 1, __ATOMIC_ACQ_REL);
        pthread_attr_destroy(&attr);
    }
    if (!ok) {
        free(w);
        state_write(text, seq);
    }
}

/* The bridge fd/gen left (connection closed or closed by the Hub): the place is free, the time
 * is stored with the instance (once per disconnect). Nothing happens when fd/gen no longer holds
 * the place: a catalog from another connection may have taken it since the caller read it. */
static void bridge_left(int fd, unsigned int gen, const char *why) {
    pthread_mutex_lock(&g_lock);
    if (g_bridge_fd < 0 || g_bridge_fd != fd || g_bridge_gen != gen) {
        pthread_mutex_unlock(&g_lock);
        return;
    }
    g_bridge_fd = -1;
    g_bridge_gen = 0;
    g_since = 0;
    char *st = NULL;
    unsigned long seq = 0;
    if (g_have_instance) {
        g_left = (long)time(NULL);
        st = state_text(&seq);
    }
    pthread_mutex_unlock(&g_lock);
    if (st) state_write_later(st, seq); /* the main loop does not wait for the flash */
    /* its commands still waiting for a result, and every later send, answer 503 (12.5) */
    notify_change();
    printf("[*] HA bridge: the bridge left (%s)\n", why);
    emit_status(NULL);
}

void ha_bridge_tick(void) {
    pthread_mutex_lock(&g_lock);
    out_t *list = g_out_head;
    g_out_head = g_out_tail = NULL;
    pthread_mutex_unlock(&g_lock);
    while (list) {
        out_t *o = list;
        list = o->next;
        if (o->text) {
            if (!g_h.alive || g_h.alive(o->fd, o->gen)) {
                if (g_h.send && g_h.send(o->fd, o->gen, o->text) != 0 && g_h.close) g_h.close(o->fd, o->gen);
            }
            free(o->text);
        } else if (g_h.close) {
            g_h.close(o->fd, o->gen);
        }
        free(o);
    }

    pthread_mutex_lock(&g_lock);
    int fd = g_bridge_fd;
    unsigned int gen = g_bridge_gen;
    pthread_mutex_unlock(&g_lock);
    if (fd < 0) return;
    if (g_h.alive && !g_h.alive(fd, gen)) {
        bridge_left(fd, gen, "connection closed");
        return;
    }
    /* authentication turned off, or the account demoted: the Hub closes it (12.1). Checked
     * once a second (the account file is read). A token revoked or an account deleted closes
     * the socket itself (hub_ws.c, ws_recheck_clients). */
    double now = mono_now();
    if (now < g_next_auth_check) return;
    g_next_auth_check = now + 1.0;
    const char *why = NULL;
    if (g_h.auth_enabled && !g_h.auth_enabled()) why = "authentication turned off";
    else if (g_h.role && g_h.role(fd, gen) < ROLE_ADMIN_VALUE) why = "its account is no longer an admin";
    if (why) {
        if (g_h.close) g_h.close(fd, gen);
        bridge_left(fd, gen, why);
    }
}

/* ------------------------------------------------------------------------------------------ */
/* Forget and removals */

int ha_bridge_forget(cJSON **reply) {
    *reply = cJSON_CreateObject();
    if (!g_h.lock_for_write || g_h.lock_for_write() != 0) {
        cJSON_AddFalseToObject(*reply, "ok");
        cJSON_AddStringToObject(*reply, "error", CATALOG_APPLYING_TEXT);
        return 409;
    }
    cJSON *root = g_h.devices_copy ? g_h.devices_copy() : NULL;
    if (!root) {
        if (g_h.unlock) g_h.unlock();
        cJSON_AddFalseToObject(*reply, "ok");
        cJSON_AddStringToObject(*reply, "error", "devices.json could not be read");
        return 500;
    }
    cJSON *refs = g_h.refs ? g_h.refs(root) : NULL;
    pthread_mutex_lock(&g_lock);
    ha_ids_t ids = {g_next_id, cJSON_Duplicate(g_retired, 1), cJSON_CreateArray()};
    pthread_mutex_unlock(&g_lock);
    int removed = 0, kept = 0, changed = 0;
    if (refs) {
        changed = ha_unexport_all(root, refs, &ids, &removed, &kept);
    } else {
        /* the references could not be read: nothing is removed, everything leaves the export */
        cJSON *all = refs_all_ha(root);
        changed = ha_unexport_all(root, all, &ids, &removed, &kept);
        cJSON_Delete(all);
    }
    cJSON_Delete(refs);
    /* no HomeAssistant device left: no integration can still address the retired ids (12.2) */
    if (kept == 0) {
        cJSON_Delete(ids.retired);
        ids.retired = cJSON_CreateArray();
    }

    /* ha_bridge.json first, devices.json after (as a catalog) */
    pthread_mutex_lock(&g_lock);
    state_saved_t old = {0};
    state_keep(&old);
    int had = g_have_instance;
    g_have_instance = 0;
    g_instance[0] = g_name[0] = '\0';
    g_left = 0;
    g_next_id = ids.next_id;
    g_import_pending = 0;
    cJSON_Delete(g_retired);
    g_retired = ids.retired;
    ids.retired = NULL;
    unsigned long seq = 0;
    char *st = state_text(&seq);
    pthread_mutex_unlock(&g_lock);
    int code = 200;
    const char *why = NULL;
    if (state_write(st, seq) != 0) {
        pthread_mutex_lock(&g_lock);
        state_put_back(&old);
        pthread_mutex_unlock(&g_lock);
        code = 500;
        why = "ha_bridge.json could not be written (flash full?)";
    } else if (changed) {
        int src = g_h.save_devices ? g_h.save_devices(root) : -1;
        if (src == 0) {
            root = NULL;
        } else {
            state_undo(&old);
            code = src == -2 ? 413 : 500;
            why = src == -2 ? "devices.json would reach 1000000 bytes" : "devices.json could not be written (flash full?)";
        }
    }
    cJSON_Delete(old.retired);
    if (code != 200) {
        cJSON_Delete(root);
        cJSON_Delete(ids.removed);
        if (g_h.unlock) g_h.unlock();
        cJSON_AddFalseToObject(*reply, "ok");
        cJSON_AddStringToObject(*reply, "error", why);
        return code;
    }
    pthread_mutex_lock(&g_lock);
    queue_drops(ids.removed);
    cJSON_Delete(ids.removed);
    int bfd = g_bridge_fd;
    unsigned int bgen = g_bridge_gen;
    g_bridge_fd = -1;
    g_bridge_gen = 0;
    g_since = 0;
    if (bfd >= 0) queue_out(bfd, bgen, NULL); /* closed by the main loop */
    pthread_mutex_unlock(&g_lock);
    if (bfd >= 0) notify_change();
    cJSON_Delete(root);
    if (g_h.unlock) g_h.unlock();
    ha_bridge_drop_pages();
    printf("[*] HA bridge: instance forgotten%s: %d devices removed, %d kept\n", had ? "" : " (none stored)", removed, kept);
    emit_status(NULL);
    cJSON_AddTrueToObject(*reply, "ok");
    cJSON_AddNumberToObject(*reply, "removed", removed);
    cJSON_AddNumberToObject(*reply, "kept", kept);
    return 200;
}

int ha_bridge_prune_after_save(void) {
    /* devices an import took wait for the first catalog, referenced or not (12.3 "Import on a
     * Hub without them") */
    pthread_mutex_lock(&g_lock);
    int waiting = g_import_pending;
    pthread_mutex_unlock(&g_lock);
    if (waiting) return 0;
    /* most saves, and every save on a Hub without Home Assistant devices, end here without a copy */
    if (g_h.any_unexported) {
        if (!g_h.any_unexported()) return 0;
    }
    cJSON *root = g_h.devices_copy ? g_h.devices_copy() : NULL;
    if (!root || !ha_any_unexported(root)) {
        cJSON_Delete(root);
        return 0;
    }
    cJSON *refs = g_h.refs ? g_h.refs(root) : NULL;
    if (!refs) {
        cJSON_Delete(root);
        return 0;
    }
    pthread_mutex_lock(&g_lock);
    ha_ids_t ids = {g_next_id, cJSON_Duplicate(g_retired, 1), cJSON_CreateArray()};
    pthread_mutex_unlock(&g_lock);
    int removed = ha_prune(root, refs, &ids);
    cJSON_Delete(refs);
    if (removed <= 0) {
        cJSON_Delete(root);
        cJSON_Delete(ids.retired);
        cJSON_Delete(ids.removed);
        return 0;
    }
    /* ha_bridge.json first (the removed ids retired), devices.json after */
    pthread_mutex_lock(&g_lock);
    int retired_changed = !cJSON_Compare(ids.retired, g_retired, 1);
    state_saved_t old = {0};
    unsigned long seq = 0;
    char *st = NULL;
    if (retired_changed) {
        state_keep(&old);
        cJSON_Delete(g_retired);
        g_retired = ids.retired;
        ids.retired = NULL;
        st = state_text(&seq);
    }
    pthread_mutex_unlock(&g_lock);
    int src = -1;
    if (st && state_write(st, seq) != 0) {
        pthread_mutex_lock(&g_lock);
        state_put_back(&old);
        pthread_mutex_unlock(&g_lock);
    } else {
        src = g_h.save_devices ? g_h.save_devices(root) : -1;
        if (src == 0) root = NULL;
        else if (retired_changed) state_undo(&old);
    }
    cJSON_Delete(old.retired);
    cJSON_Delete(ids.retired);
    if (src != 0) {
        cJSON_Delete(root);
        cJSON_Delete(ids.removed);
        printf("[-] HA bridge: %d unused Home Assistant devices or commands not removed (%s not written)\n", removed,
               retired_changed ? "ha_bridge.json or devices.json" : "devices.json");
        return -1;
    }
    pthread_mutex_lock(&g_lock);
    queue_drops(ids.removed); /* their map pages: ha_bridge_drop_pages, once the caller unlocks */
    pthread_mutex_unlock(&g_lock);
    cJSON_Delete(ids.removed);
    printf("[*] HA bridge: %d Home Assistant devices or commands no longer used, removed\n", removed);
    emit_status(NULL); /* devices and notExported changed (12.6) */
    return removed;
}

void ha_bridge_changed(void) {
    emit_status(NULL);
}
