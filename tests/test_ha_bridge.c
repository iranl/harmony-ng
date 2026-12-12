/* The Home Assistant bridge (payload/source/ha_bridge.c, docs/API.md 12.1 and 12.6) through its
 * hooks: who may be the bridge (403), one catalog at a time (409 "applying") and the gate for
 * the other writers, the stored instance (409 "instance", kept across a restart), the 5 s rule
 * (429), an unchanged catalog, the place taken by a new connection of the same instance and freed
 * when it closes or loses admin, forget, and the removal after a save. Review of #423:
 * ha_bridge.json written before devices.json (a failed state write changes nothing), the tick's
 * race with a take-over, a forget that keeps nothing clearing haRetiredIds, the instance in either
 * case. The WebSocket, the config
 * store and the event bus are fakes. Links with ha_catalog.c and cJSON. */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "cJSON.h"
#include "ha_bridge.h"
#include "ha_catalog.h"

int g_log_level = 3;

static int g_fail;

#define CHECK(cond) do { if (!(cond)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); g_fail = 1; } } while (0)

#define INST_A "8a0c5bd3e2c14b8f9d7e6a5b4c3d2e1f"
#define INST_B "0123456789abcdef0123456789abcdef"

/* ---- fakes ------------------------------------------------------------------------------- */

static pthread_mutex_t g_store_lock;
static cJSON *g_devices;    /* devices.json */
static cJSON *g_acts;       /* activities.json */
static int g_saves;
static int g_copies;              /* f_copy calls */
static int g_in_save;             /* the gated save is writing (atomic) */
static int g_slow_ms;             /* how long the gated save "writes" */
static int g_save_fails;          /* the gated save fails (devices.json not written) */
static char g_dropped[256];       /* drop_page ids, comma separated */
static int g_unexported_asked;
static int g_auth = 1;
static int g_role = 2;

#define MAX_FD 8
static int g_alive[MAX_FD];
static unsigned int g_gen[MAX_FD];
static char g_last[MAX_FD][4096];
static int g_closed[MAX_FD];
static int g_ping[MAX_FD];
static int g_events;
static cJSON *g_last_event;
static double g_now = 1000.0;
static int g_write_locks;         /* f_lock_for_write calls */
static char g_state_path[512];
static long g_next_at_save = -1;  /* haNextId in the state file when devices.json was "written" */
static int g_race_fd = -1;        /* f_alive: a catalog from fd 6 takes the place first */

static int f_send(int fd, unsigned int gen, const char *text) {
    if (!g_alive[fd] || g_gen[fd] != gen) return -1;
    snprintf(g_last[fd], sizeof(g_last[fd]), "%s", text);
    return 0;
}
static cJSON *J(const char *txt);
static char *catalog_text(const char *inst, const char *name, const char *dev_name, int with_scenes);
static int f_alive(int fd, unsigned int gen) {
    if (fd == g_race_fd) {
        /* the tick read the bridge (g_race_fd) and is asking whether it is still there: a catalog
         * from fd 6 takes the place meanwhile, then the old connection is found closed */
        g_race_fd = -1;
        cJSON *req = J(catalog_text(INST_B, "Other", "Lamp three", 0));
        cJSON *r = ha_bridge_catalog(req, 6, g_gen[6], 1);
        cJSON_Delete(req);
        cJSON_Delete(r);
        ha_bridge_wait_idle(5000);
        return 0;
    }
    return g_alive[fd] && g_gen[fd] == gen;
}
static void f_close(int fd, unsigned int gen) {
    if (g_gen[fd] != gen) return;
    g_closed[fd]++;
    g_alive[fd] = 0;
}
static int f_role(int fd, unsigned int gen) { (void)fd; (void)gen; return g_role; }
static void f_ping(int fd, unsigned int gen, int secs) { (void)gen; g_ping[fd] = secs; }
static int f_auth(void) { return g_auth; }
static void f_lock(void) { pthread_mutex_lock(&g_store_lock); }

static cJSON *state_read(void) {
    FILE *f = fopen(g_state_path, "rb");
    if (!f) return NULL;
    char buf[8192];
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = '\0';
    return cJSON_Parse(buf);
}

static long state_next_id(void) {
    cJSON *o = state_read();
    long v = cJSON_IsNumber(cJSON_GetObjectItem(o, "haNextId")) ? (long)cJSON_GetObjectItem(o, "haNextId")->valuedouble : -1;
    cJSON_Delete(o);
    return v;
}

static int state_import_pending(void) {
    cJSON *o = state_read();
    int v = cJSON_IsTrue(cJSON_GetObjectItem(o, "haImportPending"));
    cJSON_Delete(o);
    return v;
}

static int f_lock_for_write(void) {
    __atomic_add_fetch(&g_write_locks, 1, __ATOMIC_SEQ_CST);
    for (;;) {
        if (ha_bridge_applying()) return -1;
        if (pthread_mutex_trylock(&g_store_lock) == 0) return 0;
        usleep(2000);
    }
}
static void f_unlock(void) { pthread_mutex_unlock(&g_store_lock); }
static cJSON *f_copy(void) {
    g_copies++;
    f_lock();
    cJSON *c = cJSON_Duplicate(g_devices, 1);
    f_unlock();
    return c;
}
static int f_save(cJSON *root) {
    g_next_at_save = state_next_id();
    f_lock();
    cJSON_Delete(g_devices);
    g_devices = root;
    g_saves++;
    f_unlock();
    return 0;
}
/* the catalog thread's save: "writes" without the store's lock, takes it only to publish */
static int f_save_gated(cJSON *root) {
    g_next_at_save = state_next_id();
    if (g_save_fails) return -1; /* root stays the caller's */
    __atomic_store_n(&g_in_save, 1, __ATOMIC_SEQ_CST);
    usleep((useconds_t)g_slow_ms * 1000);
    f_lock();
    cJSON_Delete(g_devices);
    g_devices = root;
    g_saves++;
    f_unlock();
    __atomic_store_n(&g_in_save, 0, __ATOMIC_SEQ_CST);
    return 0;
}
static int f_any_unexported(void) {
    g_unexported_asked++;
    f_lock();
    int r = ha_any_unexported(g_devices);
    f_unlock();
    return r;
}
static void f_drop_page(const char *id) {
    size_t n = strlen(g_dropped);
    snprintf(g_dropped + n, sizeof(g_dropped) - n, "%s%s", n ? "," : "", id);
}
static double wall_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6;
}
static cJSON *f_refs(const cJSON *root) {
    cJSON *r = ha_refs_new();
    ha_refs_add_devices(r, root);
    ha_refs_add_tree(r, g_acts);
    return r;
}
static void f_emit(cJSON *status) {
    g_events++;
    cJSON_Delete(g_last_event);
    g_last_event = status;
}
static double f_clock(void) { return g_now; }

/* ---- helpers ----------------------------------------------------------------------------- */

static cJSON *J(const char *txt) {
    cJSON *j = cJSON_Parse(txt);
    if (!j) {
        fprintf(stderr, "bad JSON in test: %s\n", txt);
        exit(2);
    }
    return j;
}

static char *catalog_text(const char *inst, const char *name, const char *dev_name, int with_scenes) {
    static char buf[2048];
    snprintf(buf, sizeof(buf),
             "{\"action\":\"ha_catalog\",\"msgId\":5,\"instance\":\"%s\",\"name\":\"%s\",\"devices\":["
             "{\"key\":\"lights\",\"name\":\"%s\",\"group\":\"light\",\"area\":\"Living room\",\"state\":true,\"commands\":["
             "{\"key\":\"toggle\",\"name\":\"PowerToggle\",\"label\":\"Toggle\",\"kind\":\"switch\",\"class\":\"power_toggle\"},"
             "{\"key\":\"on\",\"name\":\"PowerOn\",\"label\":\"On\",\"kind\":\"button\",\"class\":\"power_on\"}]}%s]}",
             inst, name, dev_name,
             with_scenes ? ",{\"key\":\"scenes\",\"name\":\"Scenes\",\"group\":\"scene\",\"area\":null,\"state\":false,\"commands\":["
                           "{\"key\":\"movie\",\"name\":\"Movie\",\"label\":\"Movie\",\"kind\":\"button\",\"class\":\"action\"}]}"
                         : "");
    return buf;
}

static void open_conn(int fd) {
    g_alive[fd] = 1;
    g_gen[fd]++;
    g_last[fd][0] = '\0';
}

/* sends a catalog from fd and returns the answer (the immediate refusal or the ack after the
 * thread and a tick); the caller frees it */
static cJSON *send_catalog(int fd, const char *text, int may) {
    cJSON *req = J(text);
    cJSON *r = ha_bridge_catalog(req, fd, g_gen[fd], may);
    cJSON_Delete(req);
    if (r) return r;
    CHECK(ha_bridge_wait_idle(5000) == 0);
    g_last[fd][0] = '\0';
    ha_bridge_tick();
    return g_last[fd][0] ? cJSON_Parse(g_last[fd]) : NULL;
}

static int num(const cJSON *o, const char *k) {
    const cJSON *v = cJSON_GetObjectItem(o, k);
    return cJSON_IsNumber(v) ? v->valueint : -999;
}

static const char *str(const cJSON *o, const char *k) {
    const cJSON *v = cJSON_GetObjectItem(o, k);
    return cJSON_IsString(v) ? v->valuestring : "";
}

static void setup(const char *state_path) {
    ha_bridge_hooks_t h;
    memset(&h, 0, sizeof(h));
    h.send = f_send;
    h.alive = f_alive;
    h.close = f_close;
    h.role = f_role;
    h.ping_every = f_ping;
    h.auth_enabled = f_auth;
    h.lock = f_lock;
    h.lock_for_write = f_lock_for_write;
    h.unlock = f_unlock;
    h.devices_copy = f_copy;
    h.save_devices = f_save;
    h.refs = f_refs;
    h.emit = f_emit;
    ha_bridge_set_hooks(&h);
    ha_bridge_set_state_path(state_path);
    ha_bridge_set_clock(f_clock);
    ha_bridge_reset();
    ha_bridge_init();
}

/* ---- tests ------------------------------------------------------------------------------- */

static void test_refusals_403(void) {
    open_conn(1);
    cJSON *r = send_catalog(1, catalog_text(INST_A, "Home", "Living lights", 1), 0);
    CHECK(r && num(r, "code") == 403);
    CHECK(strstr(str(r, "error"), "admin token") != NULL);
    cJSON_Delete(r);
    g_auth = 0;
    r = send_catalog(1, catalog_text(INST_A, "Home", "Living lights", 1), 1);
    CHECK(r && num(r, "code") == 403);
    cJSON_Delete(r);
    g_auth = 1;
    CHECK(g_saves == 0);
}

static void test_accept_and_unchanged(void) {
    int ev = g_events;
    cJSON *r = send_catalog(1, catalog_text(INST_A, "Home", "Living lights", 1), 1);
    CHECK(r && cJSON_IsTrue(cJSON_GetObjectItem(r, "ok")));
    CHECK(strcmp(str(r, "type"), "ack") == 0 && num(r, "msgId") == 5);
    CHECK(cJSON_IsTrue(cJSON_GetObjectItem(r, "changed")));
    CHECK(cJSON_GetArraySize(cJSON_GetObjectItem(r, "devices")) == 2);
    CHECK(cJSON_IsArray(cJSON_GetObjectItem(r, "keptNames")));
    cJSON_Delete(r);
    CHECK(g_saves == 1);
    CHECK(g_ping[1] == 10);
    CHECK(g_events == ev + 1);
    CHECK(cJSON_IsTrue(cJSON_GetObjectItem(g_last_event, "connected")));
    CHECK(strcmp(str(g_last_event, "instance"), INST_A) == 0);
    CHECK(num(g_last_event, "devices") == 2 && num(g_last_event, "notExported") == 0);
    CHECK(ha_bridge_is_bridge(1, g_gen[1]));

    /* the same catalog: answered, nothing written, no event, not held by the 5 s rule */
    ev = g_events;
    r = send_catalog(1, catalog_text(INST_A, "Home", "Living lights", 1), 1);
    CHECK(r && cJSON_IsTrue(cJSON_GetObjectItem(r, "ok")) && cJSON_IsFalse(cJSON_GetObjectItem(r, "changed")));
    cJSON_Delete(r);
    CHECK(g_saves == 1);
    CHECK(g_events == ev);
}

static void test_too_soon(void) {
    cJSON *r = send_catalog(1, catalog_text(INST_A, "Home", "Lights", 1), 1);
    CHECK(r && num(r, "code") == 429);
    CHECK(num(r, "retry_after") >= 1 && num(r, "retry_after") <= 5);
    cJSON_Delete(r);
    CHECK(g_saves == 1);
    g_now += 6;
    r = send_catalog(1, catalog_text(INST_A, "Home", "Lights", 1), 1);
    CHECK(r && cJSON_IsTrue(cJSON_GetObjectItem(r, "changed")));
    cJSON_Delete(r);
    CHECK(g_saves == 2);
}

static void test_other_instance(void) {
    open_conn(2);
    g_now += 6;
    cJSON *r = send_catalog(2, catalog_text(INST_B, "Other", "Lamp", 0), 1);
    CHECK(r && num(r, "code") == 409);
    CHECK(strcmp(str(r, "reason"), "instance") == 0);
    CHECK(strcmp(str(r, "instance"), INST_A) == 0 && strcmp(str(r, "name"), "Home") == 0);
    CHECK(strcmp(str(r, "error"), "Home Assistant instance Home (" INST_A ") is stored") == 0);
    cJSON_Delete(r);
    CHECK(ha_bridge_is_bridge(1, g_gen[1]));
}

typedef struct { int fd; cJSON *ans; } bg_t;
static void *bg_catalog(void *arg) {
    bg_t *b = (bg_t *)arg;
    cJSON *req = J(catalog_text(INST_A, "Home", "Lights", 1));
    b->ans = ha_bridge_catalog(req, b->fd, g_gen[b->fd], 1);
    cJSON_Delete(req);
    return NULL;
}

static void test_applying_and_gate(void) {
    /* a writer holds the store: the catalog thread waits for it, a second catalog is refused at
     * once, and a writer that asks now is refused too (the gate) */
    f_lock();
    bg_t b = {1, NULL};
    pthread_t th;
    pthread_create(&th, NULL, bg_catalog, &b);
    pthread_join(th, NULL);
    CHECK(b.ans == NULL);
    CHECK(ha_bridge_applying());
    cJSON *req = J(catalog_text(INST_A, "Home", "Lights", 1));
    cJSON *r = ha_bridge_catalog(req, 1, g_gen[1], 1);
    cJSON_Delete(req);
    CHECK(r && num(r, "code") == 409 && strcmp(str(r, "reason"), "applying") == 0);
    CHECK(strcmp(str(r, "error"), "catalog being applied") == 0);
    cJSON_Delete(r);
    cJSON *fr = NULL;
    CHECK(ha_bridge_forget(&fr) == 409);
    cJSON_Delete(fr);
    f_unlock();
    CHECK(ha_bridge_wait_idle(5000) == 0);
    ha_bridge_tick();
    cJSON *ack = cJSON_Parse(g_last[1]);
    CHECK(ack && cJSON_IsTrue(cJSON_GetObjectItem(ack, "ok")));
    cJSON_Delete(ack);
    CHECK(!ha_bridge_applying());
}

static void test_new_connection_and_leaving(void) {
    /* the same instance on a new connection takes the place; the old one is closed */
    open_conn(3);
    cJSON *r = send_catalog(3, catalog_text(INST_A, "Home", "Lights", 1), 1);
    CHECK(r && cJSON_IsTrue(cJSON_GetObjectItem(r, "ok")));
    cJSON_Delete(r);
    CHECK(ha_bridge_is_bridge(3, g_gen[3]));
    CHECK(g_closed[1] == 1);
    CHECK(g_ping[3] == 10);

    /* its connection closes: the place is free, since = the time it left */
    int ev = g_events;
    g_alive[3] = 0;
    ha_bridge_tick();
    CHECK(!ha_bridge_is_bridge(3, g_gen[3]));
    CHECK(g_events == ev + 1);
    CHECK(cJSON_IsFalse(cJSON_GetObjectItem(g_last_event, "connected")));
    CHECK(cJSON_IsNumber(cJSON_GetObjectItem(g_last_event, "since")));
    CHECK(strcmp(str(g_last_event, "instance"), INST_A) == 0);

    /* demoted: closed by the Hub */
    open_conn(4);
    r = send_catalog(4, catalog_text(INST_A, "Home", "Lights", 1), 1);
    cJSON_Delete(r);
    CHECK(ha_bridge_is_bridge(4, g_gen[4]));
    g_role = 1;
    g_now += 2;
    ha_bridge_tick();
    CHECK(g_closed[4] == 1);
    CHECK(!ha_bridge_is_bridge(4, g_gen[4]));
    g_role = 2;

    /* authentication off: closed too */
    open_conn(5);
    r = send_catalog(5, catalog_text(INST_A, "Home", "Lights", 1), 1);
    cJSON_Delete(r);
    g_auth = 0;
    g_now += 2;
    ha_bridge_tick();
    CHECK(g_closed[5] == 1);
    g_auth = 1;
}

static void test_restart_keeps_instance(const char *state_path) {
    /* the instance is stored: after a restart another instance is still refused. The time the
     * bridge left is written off the main loop: on the flash once the helper is done. */
    CHECK(ha_bridge_wait_idle(5000) == 0);
    setup(state_path);
    cJSON *st = ha_bridge_status(NULL);
    CHECK(strcmp(str(st, "instance"), INST_A) == 0);
    CHECK(cJSON_IsFalse(cJSON_GetObjectItem(st, "connected")));
    CHECK(cJSON_IsNumber(cJSON_GetObjectItem(st, "since")));
    cJSON_Delete(st);
    open_conn(2);
    cJSON *r = send_catalog(2, catalog_text(INST_B, "Other", "Lamp", 0), 1);
    CHECK(r && num(r, "code") == 409 && strcmp(str(r, "reason"), "instance") == 0);
    cJSON_Delete(r);
}

static void test_removal_and_forget(void) {
    /* an activity names the scenes; the lights are named by nothing */
    cJSON_Delete(g_acts);
    g_acts = NULL;
    const cJSON *e;
    char scenes_id[32] = "", lights_id[32] = "";
    cJSON_ArrayForEach(e, cJSON_GetObjectItem(g_devices, "devices")) {
        if (!ha_is_device(e)) continue;
        if (strcmp(ha_key_of(e), "scenes") == 0) ha_id_text(e, scenes_id, sizeof(scenes_id));
        if (strcmp(ha_key_of(e), "lights") == 0) ha_id_text(e, lights_id, sizeof(lights_id));
    }
    CHECK(scenes_id[0] && lights_id[0]);
    char acts[256];
    snprintf(acts, sizeof(acts), "{\"activities\":[{\"id\":\"100\",\"startSequence\":[{\"deviceId\":\"%s\",\"command\":\"Movie\"}]}]}", scenes_id);
    g_acts = J(acts);

    /* forget: the lights go at once, the scenes stay with exported false */
    int ev = g_events;
    int locks = g_write_locks;
    cJSON *reply = NULL;
    CHECK(ha_bridge_forget(&reply) == 200);
    CHECK(g_write_locks == locks + 1); /* through the gate (lock_for_write), not the plain lock */
    CHECK(cJSON_IsTrue(cJSON_GetObjectItem(reply, "ok")));
    CHECK(num(reply, "removed") == 1 && num(reply, "kept") == 1);
    cJSON_Delete(reply);
    CHECK(g_events == ev + 1);
    CHECK(cJSON_IsNull(cJSON_GetObjectItem(g_last_event, "instance")));
    CHECK(num(g_last_event, "notExported") == 1);
    CHECK(ha_bridge_id_retired(lights_id)); /* one device kept: the retired ids stay */

    /* the activity drops its step: the save that dropped it removes the scenes */
    cJSON_Delete(g_acts);
    g_acts = J("{\"activities\":[]}");
    ev = g_events;
    f_lock();
    CHECK(ha_bridge_prune_after_save() == 1);
    f_unlock();
    CHECK(g_events == ev + 1); /* devices and notExported changed (12.6) */
    CHECK(num(g_last_event, "devices") == 0 && num(g_last_event, "notExported") == 0);
    int n = 0, ne = 0;
    ha_counts(g_devices, &n, &ne);
    CHECK(n == 0);
    CHECK(ha_bridge_id_retired(scenes_id));

    /* the place is free: another instance may send its catalog (new ids, not the retired ones) */
    g_now += 6;
    open_conn(6);
    cJSON *r = send_catalog(6, catalog_text(INST_B, "Other", "Lamp", 0), 1);
    CHECK(r && cJSON_IsTrue(cJSON_GetObjectItem(r, "ok")));
    const cJSON *d0 = cJSON_GetArrayItem(cJSON_GetObjectItem(r, "devices"), 0);
    CHECK(d0 && strcmp(str(d0, "deviceId"), lights_id) != 0 && strcmp(str(d0, "deviceId"), scenes_id) != 0);
    cJSON_Delete(r);
}

/* Review of PR 8: with the daemon's kind of save, the catalog thread holds the store's lock only
 * to copy and to publish: while it "writes" for 400 ms the lock is free for the readers on the main
 * loop (12.1), and a writer is still refused at once */
static void test_store_free_while_applying(void) {
    ha_bridge_hooks_t h;
    memset(&h, 0, sizeof(h));
    h.send = f_send;
    h.alive = f_alive;
    h.close = f_close;
    h.role = f_role;
    h.ping_every = f_ping;
    h.auth_enabled = f_auth;
    h.lock = f_lock;
    h.lock_for_write = f_lock_for_write;
    h.unlock = f_unlock;
    h.devices_copy = f_copy;
    h.save_devices = f_save;
    h.save_devices_gated = f_save_gated;
    h.any_unexported = f_any_unexported;
    h.drop_page = f_drop_page;
    h.refs = f_refs;
    h.emit = f_emit;
    ha_bridge_set_hooks(&h);

    g_now += 6;
    g_slow_ms = 400;
    int saves = g_saves;
    cJSON *req = J(catalog_text(INST_B, "Other", "Lamp two", 0));
    CHECK(ha_bridge_catalog(req, 6, g_gen[6], 1) == NULL);
    cJSON_Delete(req);
    for (int i = 0; i < 400 && !__atomic_load_n(&g_in_save, __ATOMIC_SEQ_CST); i++) usleep(5000);
    CHECK(__atomic_load_n(&g_in_save, __ATOMIC_SEQ_CST));
    double t0 = wall_ms();
    f_lock(); /* a reader on the main loop (config_store_devices_acquire) */
    f_unlock();
    double waited = wall_ms() - t0;
    CHECK(waited < 100.0);
    CHECK(ha_bridge_applying());
    CHECK(f_lock_for_write() == -1);
    CHECK(__atomic_load_n(&g_in_save, __ATOMIC_SEQ_CST)); /* all of the above happened during the save */
    CHECK(ha_bridge_wait_idle(5000) == 0);
    ha_bridge_tick();
    cJSON *ack = cJSON_Parse(g_last[6]);
    CHECK(ack && cJSON_IsTrue(cJSON_GetObjectItem(ack, "ok")) && cJSON_IsTrue(cJSON_GetObjectItem(ack, "changed")));
    cJSON_Delete(ack);
    CHECK(g_saves == saves + 1);
    g_slow_ms = 0;

    /* a save on a Hub whose Home Assistant devices are all exported: no copy of devices.json */
    int copies = g_copies, asked = g_unexported_asked;
    f_lock();
    CHECK(ha_bridge_prune_after_save() == 0);
    f_unlock();
    CHECK(g_unexported_asked == asked + 1);
    CHECK(g_copies == copies);

    /* forget: the lamp, named by nothing, goes, and its remote-map page with it */
    char lamp[32] = "";
    const cJSON *e;
    cJSON_ArrayForEach(e, cJSON_GetObjectItem(g_devices, "devices")) {
        if (ha_is_device(e)) ha_id_text(e, lamp, sizeof(lamp));
    }
    CHECK(lamp[0]);
    g_dropped[0] = '\0';
    cJSON *reply = NULL;
    CHECK(ha_bridge_forget(&reply) == 200);
    CHECK(num(reply, "removed") == 1);
    cJSON_Delete(reply);
    CHECK(strcmp(g_dropped, lamp) == 0);

    /* forget when references cannot be read: devices AND their commands stay (exported false) */
    g_now += 6;
    req = J(catalog_text(INST_B, "Other", "Lamp three", 0));
    CHECK(ha_bridge_catalog(req, 6, g_gen[6], 1) == NULL);
    cJSON_Delete(req);
    CHECK(ha_bridge_wait_idle(5000) == 0);
    ha_bridge_tick();
    h.refs = NULL;
    ha_bridge_set_hooks(&h);
    reply = NULL;
    CHECK(ha_bridge_forget(&reply) == 200);
    CHECK(num(reply, "removed") == 0 && num(reply, "kept") == 1);
    cJSON_Delete(reply);
    const cJSON *kept_dev = NULL;
    cJSON_ArrayForEach(e, cJSON_GetObjectItem(g_devices, "devices")) {
        if (ha_is_device(e)) kept_dev = e;
    }
    CHECK(kept_dev && !ha_is_exported(kept_dev));
    CHECK(cJSON_GetArraySize(cJSON_GetObjectItem(kept_dev, "commands")) == 2);
    h.refs = f_refs;
    ha_bridge_set_hooks(&h);
}

/* Review of #423: ha_bridge.json is written before devices.json, and a failed state write
 * changes nothing (500) */
static void test_write_order(const char *state_path) {
    /* a new entry: when devices.json is written, the state file already has haNextId past it */
    open_conn(6); /* the forget before closed it */
    g_now += 6;
    g_next_at_save = -1;
    cJSON *r = send_catalog(6, catalog_text(INST_B, "Other", "Lamp four", 1), 1);
    CHECK(r && cJSON_IsTrue(cJSON_GetObjectItem(r, "ok")));
    long top = 0;
    const cJSON *d;
    cJSON_ArrayForEach(d, cJSON_GetObjectItem(r, "devices")) {
        long v = atol(str(d, "deviceId"));
        if (v > top) top = v;
    }
    cJSON_Delete(r);
    CHECK(top > 0 && g_next_at_save > top);

    /* the state cannot be written: 500, devices.json untouched, the instance and ids as before */
    char bad[sizeof(g_state_path) - 64];
    snprintf(bad, sizeof(bad), "%s.missing/ha_bridge.json", state_path);
    ha_bridge_set_state_path(bad);
    snprintf(g_state_path, sizeof(g_state_path), "%s", bad);
    g_now += 6;
    int saves = g_saves;
    r = send_catalog(6, catalog_text(INST_B, "Renamed", "Lamp five", 0), 1);
    CHECK(r && num(r, "code") == 500 && strstr(str(r, "error"), "ha_bridge.json") != NULL);
    cJSON_Delete(r);
    CHECK(g_saves == saves);
    cJSON *st = ha_bridge_status(NULL);
    CHECK(strcmp(str(st, "name"), "Other") == 0);
    cJSON_Delete(st);
    cJSON *reply = NULL;
    CHECK(ha_bridge_forget(&reply) == 500);
    cJSON_Delete(reply);
    CHECK(g_saves == saves);
    st = ha_bridge_status(NULL);
    CHECK(strcmp(str(st, "instance"), INST_B) == 0);
    cJSON_Delete(st);
    CHECK(ha_bridge_import_took(500) == -1);
    ha_bridge_set_state_path(state_path);
    snprintf(g_state_path, sizeof(g_state_path), "%s", state_path);
    CHECK(!state_import_pending());
    CHECK(ha_bridge_import_took(500) == 0);
    CHECK(state_next_id() == 501);
    CHECK(state_import_pending());
    /* review of #423 (Linux run): the devices an import took stay until the first catalog, even
     * unreferenced: no save removes them */
    f_lock();
    CHECK(ha_bridge_prune_after_save() == 0);
    f_unlock();
    /* the first catalog ends the wait */
    g_now += 6;
    r = send_catalog(6, catalog_text(INST_B, "Other", "Lamp", 0), 1);
    CHECK(r && cJSON_IsTrue(cJSON_GetObjectItem(r, "ok")));
    cJSON_Delete(r);
    CHECK(!state_import_pending());
    ha_bridge_wait_idle(2000);

    /* second review of #423: the state file is written, then devices.json fails: the state file
     * is put back (state_undo), not left with the catalog's name and haNextId */
    cJSON *before = state_read();
    char *before_text = cJSON_PrintUnformatted(before);
    g_now += 6;
    g_save_fails = 1;
    saves = g_saves;
    r = send_catalog(6, catalog_text(INST_B, "Failing", "Lamp six", 1), 1);
    g_save_fails = 0;
    CHECK(r && num(r, "code") == 500 && strstr(str(r, "error"), "devices.json") != NULL);
    cJSON_Delete(r);
    CHECK(g_saves == saves && g_next_at_save > state_next_id()); /* the state was written, then undone */
    cJSON *after = state_read();
    char *after_text = cJSON_PrintUnformatted(after);
    CHECK(before_text && after_text && strcmp(before_text, after_text) == 0);
    st = ha_bridge_status(NULL);
    CHECK(strcmp(str(st, "name"), "Other") == 0);
    cJSON_Delete(st);
    free(before_text);
    free(after_text);
    cJSON_Delete(before);
    cJSON_Delete(after);
    ha_bridge_wait_idle(2000);
}

/* Review of #423: the tick reads the bridge, then finds its connection closed; a catalog from
 * another connection took the place in between. The new bridge keeps the place. */
static void test_left_race(void) {
    open_conn(7);
    g_now += 6;
    cJSON *r = send_catalog(7, catalog_text(INST_B, "Other", "Lamp four", 1), 1);
    CHECK(r && cJSON_IsTrue(cJSON_GetObjectItem(r, "ok")));
    cJSON_Delete(r);
    CHECK(ha_bridge_is_bridge(7, g_gen[7]));
    open_conn(6);
    g_now += 6; /* not a take-over too soon after 7's */
    g_race_fd = 7;
    ha_bridge_tick(); /* f_alive(7) lets fd 6 take the place, then says 7 is gone */
    CHECK(g_race_fd == -1);
    CHECK(ha_bridge_is_bridge(6, g_gen[6]));
    cJSON *st = ha_bridge_status(NULL);
    CHECK(cJSON_IsTrue(cJSON_GetObjectItem(st, "connected")));
    cJSON_Delete(st);
    ha_bridge_tick(); /* the ack to 6, the close of 7 */
}

/* 12.2: a forget that keeps no Home Assistant device clears haRetiredIds (haNextId stays), so a
 * backup whose plain devices use those ids can be restored */
static void test_forget_clears_retired(void) {
    char some_id[32] = "";
    const cJSON *e;
    cJSON_ArrayForEach(e, cJSON_GetObjectItem(g_devices, "devices")) {
        if (ha_is_device(e)) ha_id_text(e, some_id, sizeof(some_id));
    }
    CHECK(some_id[0]);
    cJSON_Delete(g_acts);
    g_acts = J("{\"activities\":[]}");
    long next_before = state_next_id();
    cJSON *reply = NULL;
    CHECK(ha_bridge_forget(&reply) == 200);
    CHECK(num(reply, "kept") == 0);
    cJSON_Delete(reply);
    cJSON *ret = ha_bridge_retired_copy();
    CHECK(cJSON_GetArraySize(ret) == 0);
    CHECK(!ha_bridge_id_retired(some_id));
    CHECK(state_next_id() == next_before);
    /* an import on that id now succeeds */
    char imp_txt[200];
    snprintf(imp_txt, sizeof(imp_txt), "{\"devices\":[{\"id\":\"%s\",\"name\":\"Old box\",\"type\":\"IR\"}]}", some_id);
    cJSON *imp = J(imp_txt);
    char err[HA_ERR_MAX] = "";
    CHECK(ha_import_merge(imp, g_devices, ret, ha_bridge_have_instance(), NULL, err, sizeof(err)) == 0);
    cJSON_Delete(imp);
    cJSON_Delete(ret);
}

/* The instance id in either case: the same instance, stored in lower case */
static void test_instance_upper_case(void) {
    char up[40];
    snprintf(up, sizeof(up), "%s", INST_A);
    for (char *p = up; *p; p++) if (*p >= 'a' && *p <= 'f') *p = (char)(*p - 'a' + 'A');
    g_now += 6;
    open_conn(2);
    cJSON *r = send_catalog(2, catalog_text(up, "Home", "Lights", 0), 1);
    CHECK(r && cJSON_IsTrue(cJSON_GetObjectItem(r, "ok")));
    cJSON_Delete(r);
    cJSON *st = ha_bridge_status(NULL);
    CHECK(strcmp(str(st, "instance"), INST_A) == 0);
    cJSON_Delete(st);
    g_now += 6;
    r = send_catalog(2, catalog_text(INST_A, "Home", "Lights", 0), 1); /* the same one */
    CHECK(r && cJSON_IsTrue(cJSON_GetObjectItem(r, "ok")) && cJSON_IsFalse(cJSON_GetObjectItem(r, "changed")));
    cJSON_Delete(r);
}

int main(void) {
    pthread_mutexattr_t a;
    pthread_mutexattr_init(&a);
    pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(&g_store_lock, &a);
    g_devices = J("{\"devices\":[{\"id\":\"1\",\"name\":\"TV\",\"type\":\"IR\",\"commands\":[]}]}");
    g_acts = J("{\"activities\":[]}");

    char dir[] = "/tmp/test_ha_bridge_XXXXXX";
    if (!mkdtemp(dir)) return 2;
    char state_path[256];
    snprintf(state_path, sizeof(state_path), "%s/ha_bridge.json", dir);
    snprintf(g_state_path, sizeof(g_state_path), "%s", state_path);
    setup(state_path);

    test_refusals_403();
    test_accept_and_unchanged();
    test_too_soon();
    test_other_instance();
    test_applying_and_gate();
    test_new_connection_and_leaving();
    test_restart_keeps_instance(state_path);
    test_removal_and_forget();
    test_store_free_while_applying();
    test_write_order(state_path);
    test_left_race();
    test_forget_clears_retired();
    test_instance_upper_case();
    CHECK(ha_bridge_wait_idle(5000) == 0);

    unlink(state_path);
    rmdir(dir);
    cJSON_Delete(g_devices);
    cJSON_Delete(g_acts);
    cJSON_Delete(g_last_event);
    if (g_fail) {
        fprintf(stderr, "test_ha_bridge: FAILED\n");
        return 1;
    }
    printf("test_ha_bridge: all passed\n");
    return 0;
}
