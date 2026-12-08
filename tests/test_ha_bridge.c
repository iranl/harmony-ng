/* The Home Assistant bridge (payload/source/ha_bridge.c, docs/API.md 12.1 and 12.6) through its
 * hooks: who may be the bridge (403), one catalog at a time (409 "applying") and the gate for
 * the other writers, the stored instance (409 "instance", kept across a restart), the 5 s rule
 * (429), an unchanged catalog, the place taken by a new connection of the same instance and freed
 * when it closes or loses admin, forget, and the removal after a save. The WebSocket, the config
 * store and the event bus are fakes. Links with ha_catalog.c and cJSON. */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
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

static int f_send(int fd, unsigned int gen, const char *text) {
    if (!g_alive[fd] || g_gen[fd] != gen) return -1;
    snprintf(g_last[fd], sizeof(g_last[fd]), "%s", text);
    return 0;
}
static int f_alive(int fd, unsigned int gen) { return g_alive[fd] && g_gen[fd] == gen; }
static void f_close(int fd, unsigned int gen) {
    if (g_gen[fd] != gen) return;
    g_closed[fd]++;
    g_alive[fd] = 0;
}
static int f_role(int fd, unsigned int gen) { (void)fd; (void)gen; return g_role; }
static void f_ping(int fd, unsigned int gen, int secs) { (void)gen; g_ping[fd] = secs; }
static int f_auth(void) { return g_auth; }
static void f_lock(void) { pthread_mutex_lock(&g_store_lock); }
static int f_lock_for_write(void) {
    for (;;) {
        if (ha_bridge_applying()) return -1;
        if (pthread_mutex_trylock(&g_store_lock) == 0) return 0;
        usleep(2000);
    }
}
static void f_unlock(void) { pthread_mutex_unlock(&g_store_lock); }
static cJSON *f_copy(void) {
    f_lock();
    cJSON *c = cJSON_Duplicate(g_devices, 1);
    f_unlock();
    return c;
}
static int f_save(cJSON *root) {
    f_lock();
    cJSON_Delete(g_devices);
    g_devices = root;
    g_saves++;
    f_unlock();
    return 0;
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
    /* the instance is stored: after a restart another instance is still refused */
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
    cJSON *reply = NULL;
    CHECK(ha_bridge_forget(&reply) == 200);
    CHECK(cJSON_IsTrue(cJSON_GetObjectItem(reply, "ok")));
    CHECK(num(reply, "removed") == 1 && num(reply, "kept") == 1);
    cJSON_Delete(reply);
    CHECK(g_events == ev + 1);
    CHECK(cJSON_IsNull(cJSON_GetObjectItem(g_last_event, "instance")));
    CHECK(num(g_last_event, "notExported") == 1);
    CHECK(ha_bridge_id_retired(lights_id));

    /* the activity drops its step: the save that dropped it removes the scenes */
    cJSON_Delete(g_acts);
    g_acts = J("{\"activities\":[]}");
    f_lock();
    CHECK(ha_bridge_prune_after_save() == 1);
    f_unlock();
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
    setup(state_path);

    test_refusals_403();
    test_accept_and_unchanged();
    test_too_soon();
    test_other_instance();
    test_applying_and_gate();
    test_new_connection_and_leaving();
    test_restart_keeps_instance(state_path);
    test_removal_and_forget();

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
