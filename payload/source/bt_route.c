/* hub_daemon's routing of Bluetooth jobs to the hub_btstack of each adapter (bt_route.h) */
#include "bt_route.h"
#include "bt_common.h"

#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>

static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;
static bt_adapters_t s_cfg;
static int s_loaded;
static time_t s_checked;   /* the last look at the file (once a second at most) */
static time_t s_mtime;
static off_t s_size;
static int s_have_file;
static bt_route_instances_fn s_listener;

void bt_route_set_instances_listener(bt_route_instances_fn fn) {
    s_listener = fn;
}

#ifdef TEST_HARNESS
static const char *adapters_path(void) {
    const char *e = getenv("HARMONY_TEST_BT_ADAPTERS");
    return e && e[0] ? e : BT_ADAPTERS_FILE;
}
#else
static const char *adapters_path(void) { return BT_ADAPTERS_FILE; }
#endif

const char *bt_route_file(void) {
    return adapters_path();
}

/* Reads the file; called with s_lock held. The ids for bt_ack in ids, n returned. */
static int load_locked(bt_inst_id_t ids[BT_ADAPTERS_MAX]) {
    char err[160];
    int rc = bt_adapters_load(adapters_path(), &s_cfg, err, sizeof(err));
    if (rc < 0) printf("[!] Bluetooth adapters: %s not used (%s): one adapter\n", adapters_path(), err);
    struct stat st;
    s_have_file = stat(adapters_path(), &st) == 0;
    s_mtime = s_have_file ? st.st_mtime : 0;
    s_size = s_have_file ? st.st_size : 0;
    s_loaded = 1;
    for (int i = 0; i < s_cfg.n; i++) snprintf(ids[i], sizeof(ids[i]), "%s", s_cfg.a[i].id);
    return s_cfg.n;
}

static void tell_ack(bt_inst_id_t ids[BT_ADAPTERS_MAX], int n) {
    if (!s_listener) return;
    const char *ptrs[BT_ADAPTERS_MAX];
    int k = 0;
    for (int i = 0; i < n; i++) {
        if (!bt_instance_is_default(ids[i])) ptrs[k++] = ids[i];
    }
    s_listener(ptrs, k);
}

void bt_route_reload(void) {
    bt_inst_id_t ids[BT_ADAPTERS_MAX];
    pthread_mutex_lock(&s_lock);
    int n = load_locked(ids);
    s_checked = time(NULL);
    pthread_mutex_unlock(&s_lock);
    tell_ack(ids, n);
}

/* Reads the file again when it changed; called with s_lock held. 1 when it did (bt_ack is then
 * told after the lock is let go). */
static int follow_locked(bt_inst_id_t ids[BT_ADAPTERS_MAX], int *n) {
    time_t now = time(NULL);
    if (s_loaded && now == s_checked) return 0;
    s_checked = now;
    struct stat st;
    int have = stat(adapters_path(), &st) == 0;
    if (s_loaded && have == s_have_file && (!have || (st.st_mtime == s_mtime && st.st_size == s_size))) return 0;
    *n = load_locked(ids);
    return 1;
}

/* s_cfg up to date, then s_lock held; bt_ack told of a change */
static void enter(void) {
    bt_inst_id_t ids[BT_ADAPTERS_MAX];
    int n = 0;
    pthread_mutex_lock(&s_lock);
    if (follow_locked(ids, &n)) {
        pthread_mutex_unlock(&s_lock);
        tell_ack(ids, n);
        pthread_mutex_lock(&s_lock);
    }
}

void bt_route_get(bt_adapters_t *out) {
    enter();
    *out = s_cfg;
    pthread_mutex_unlock(&s_lock);
}

int bt_route_multi(void) {
    enter();
    int m = bt_adapters_multi(&s_cfg);
    pthread_mutex_unlock(&s_lock);
    return m;
}

void bt_route_role(bt_role_t role, bt_inst_id_t out) {
    enter();
    snprintf(out, sizeof(bt_inst_id_t), "%s", bt_adapters_role_id(&s_cfg, role));
    pthread_mutex_unlock(&s_lock);
}

void bt_route_device(const cJSON *dev, bt_role_t role, bt_inst_id_t out) {
    enter();
    snprintf(out, sizeof(bt_inst_id_t), "%s", bt_adapters_route_device(&s_cfg, dev, role));
    pthread_mutex_unlock(&s_lock);
}

void bt_route_addr(const cJSON *devices_root, const char *bdaddr, bt_role_t role, bt_inst_id_t out) {
    const cJSON *found = NULL;
    char want[18];
    const cJSON *list = devices_root ? cJSON_GetObjectItemCaseSensitive(devices_root, "devices") : NULL;
    if (bdaddr && bt_adapters_norm_addr(bdaddr, want)) {
        const cJSON *dev = NULL;
        cJSON_ArrayForEach(dev, list) {
            const cJSON *ja = cJSON_GetObjectItemCaseSensitive(dev, "bdaddr");
            char have[18];
            if (cJSON_IsString(ja) && bt_adapters_norm_addr(ja->valuestring, have) && strcmp(have, want) == 0) {
                found = dev;
                break;
            }
        }
    }
    bt_route_device(found, role, out);
}

int bt_route_instances(bt_inst_id_t ids[BT_ADAPTERS_MAX]) {
    enter();
    int n = s_cfg.n;
    for (int i = 0; i < n; i++) snprintf(ids[i], sizeof(ids[i]), "%s", s_cfg.a[i].id);
    pthread_mutex_unlock(&s_lock);
    return n;
}

int bt_route_send_all(const char *cmd) {
    bt_inst_id_t ids[BT_ADAPTERS_MAX];
    int n = bt_route_instances(ids);
    int took = 0;
    for (int i = 0; i < n; i++) took += hub_send_btstack_cmd_to(ids[i], cmd) == 0;
    return took;
}

cJSON *bt_route_status_of(const char *inst, int *missing) {
    char path[108];
    if (missing) *missing = 0;
    if (bt_instance_path(path, sizeof(path), inst, BT_ROUTE_STATUS_FILE) != 0) return NULL;
    FILE *f = fopen(path, "r");
    if (!f) {
        if (missing) *missing = errno == ENOENT;
        return NULL;
    }
    cJSON *j = NULL;
    long sz = fseek(f, 0, SEEK_END) == 0 ? ftell(f) : -1;
    if (sz > 0 && sz < BT_ROUTE_STATUS_MAX && fseek(f, 0, SEEK_SET) == 0) {
        char *buf = (char *)malloc((size_t)sz + 1);
        if (buf) {
            size_t n = fread(buf, 1, (size_t)sz, f);
            buf[n] = '\0';
            j = cJSON_Parse(buf);
            free(buf);
        }
    }
    fclose(f);
    if (j && !cJSON_IsObject(j)) {
        cJSON_Delete(j);
        j = NULL;
    }
    return j;
}

/* The pid in a status file is alive */
static int status_running(const cJSON *st) {
    const cJSON *pid = cJSON_GetObjectItemCaseSensitive(st, "pid");
    if (!cJSON_IsNumber(pid) || pid->valueint <= 0) return 0;
    return kill((pid_t)pid->valueint, 0) == 0 || errno == EPERM;
}

static void copy_item(cJSON *to, const cJSON *from, const char *key) {
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(from, key);
    if (v) cJSON_AddItemToObject(to, key, cJSON_Duplicate(v, 1));
}

/* hosts[] of st, each with "adapter": id, moved to out (none twice by addr) */
static void merge_hosts(cJSON *out_hosts, cJSON *st, const char *id) {
    cJSON *hosts = cJSON_GetObjectItemCaseSensitive(st, "hosts");
    if (!cJSON_IsArray(hosts)) return;
    while (cJSON_GetArraySize(hosts) > 0) {
        cJSON *h = cJSON_DetachItemFromArray(hosts, 0);
        const cJSON *addr = cJSON_GetObjectItemCaseSensitive(h, "addr");
        int at = -1, i = 0;
        const cJSON *o = NULL;
        cJSON_ArrayForEach(o, out_hosts) {
            const cJSON *oa = cJSON_GetObjectItemCaseSensitive(o, "addr");
            if (at < 0 && cJSON_IsString(addr) && cJSON_IsString(oa) &&
                strcasecmp(addr->valuestring, oa->valuestring) == 0)
                at = i;
            i++;
        }
        cJSON_DeleteItemFromObjectCaseSensitive(h, "adapter");
        cJSON_AddStringToObject(h, "adapter", id);
        if (at >= 0) {
            /* A host paired with two adapters: an open link on either is enough (bt_ack_host_linked),
             * so a connected entry takes the place of a disconnected one */
            const cJSON *kept = cJSON_GetArrayItem(out_hosts, at);
            if (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(h, "connected")) &&
                !cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(kept, "connected")))
                cJSON_ReplaceItemInArray(out_hosts, at, h);
            else
                cJSON_Delete(h);
            continue;
        }
        cJSON_AddItemToArray(out_hosts, h);
    }
}

/* key of out as st has it, or gone when st has none */
static void take_item(cJSON *out, const cJSON *st, const char *key) {
    cJSON_DeleteItemFromObjectCaseSensitive(out, key);
    copy_item(out, st, key);
}

/* The Classic HID input of st is registered or being paired: 2 connected or pairing, 1 only known */
static int classic_input_rank(const cJSON *st) {
    const cJSON *ci = cJSON_GetObjectItemCaseSensitive(st, "classic_input");
    if (!cJSON_IsObject(ci)) return 0;
    return cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(ci, "connected")) ||
           cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(ci, "pairing")) ? 2 : 1;
}

static int pin_waiting(const cJSON *st) {
    const cJSON *ps = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(st, "pin"), "state");
    return cJSON_IsString(ps) && strcmp(ps->valuestring, "waiting") == 0;
}

cJSON *bt_route_status_merged(int *missing) {
    bt_adapters_t cfg;
    bt_route_get(&cfg);
    if (!bt_adapters_multi(&cfg)) return bt_route_status_of(BT_INSTANCE_DEFAULT, missing);

    cJSON *st[BT_ADAPTERS_MAX] = {0};
    int base = -1, all_missing = 1;
    const char *hid = bt_adapters_role_id(&cfg, BT_ROLE_HID_HOST);
    for (int i = 0; i < cfg.n; i++) {
        int m = 0;
        st[i] = bt_route_status_of(cfg.a[i].id, &m);
        if (!m) all_missing = 0;
        if (st[i] && (base < 0 || strcmp(cfg.a[i].id, hid) == 0)) base = i;
    }
    if (missing) *missing = base < 0 && all_missing;
    if (base < 0) return NULL;

    cJSON *out = st[base];
    st[base] = NULL;
    cJSON *base_hosts = cJSON_DetachItemFromObjectCaseSensitive(out, "hosts");
    cJSON *hosts = cJSON_CreateArray();
    cJSON *wrap = cJSON_CreateObject();
    if (base_hosts) cJSON_AddItemToObject(wrap, "hosts", base_hosts);
    merge_hosts(hosts, wrap, cfg.a[base].id);
    cJSON_Delete(wrap);

    int pairing = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(out, "host"), "pairing"));
    cJSON *adapters = cJSON_CreateArray();
    for (int i = 0; i < cfg.n; i++) {
        const cJSON *s = i == base ? out : st[i];
        cJSON *a = cJSON_CreateObject();
        cJSON_AddStringToObject(a, "id", cfg.a[i].id);
        if (cfg.a[i].label[0]) cJSON_AddStringToObject(a, "label", cfg.a[i].label);
        if (cfg.a[i].addr[0]) cJSON_AddStringToObject(a, "addr", cfg.a[i].addr);
        cJSON_AddBoolToObject(a, "running", s && status_running(s));
        if (s) {
            copy_item(a, s, "state");
            copy_item(a, s, "hci");
            copy_item(a, s, "manufacturer");
            copy_item(a, s, "roles");
            /* the controller's own address (its "addr"): "addr" here is the configured one */
            const cJSON *la = cJSON_GetObjectItemCaseSensitive(s, "addr");
            if (la) cJSON_AddItemToObject(a, "local_addr", cJSON_Duplicate(la, 1));
        }
        cJSON_AddItemToArray(adapters, a);
        if (i == base || !st[i]) continue;
        merge_hosts(hosts, st[i], cfg.a[i].id);
        if (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(st[i], "host"), "pairing"))) pairing = 1;
        if (pin_waiting(st[i]) && !pin_waiting(out)) {
            cJSON_DeleteItemFromObjectCaseSensitive(out, "pin");
            copy_item(out, st[i], "pin");
        }
        if (classic_input_rank(st[i]) > classic_input_rank(out)) take_item(out, st[i], "classic_input");
    }
    /* the Bluetooth LE remote's link belongs to the ble_remote instance (after the loop: adapters[]
     * takes the base instance's own state from out) */
    const char *ble = bt_adapters_role_id(&cfg, BT_ROLE_BLE_REMOTE);
    for (int i = 0; i < cfg.n; i++) {
        static const char *const keys[] = { "state", "target", "last_button", "last_seen", "remote" };
        if (!st[i] || strcmp(cfg.a[i].id, ble) != 0) continue; /* st[base] is NULL: out has its own */
        for (size_t k = 0; k < sizeof(keys) / sizeof(keys[0]); k++) take_item(out, st[i], keys[k]);
    }
    cJSON_AddItemToObject(out, "hosts", hosts);
    if (pairing && !cJSON_GetObjectItemCaseSensitive(out, "pairing")) cJSON_AddBoolToObject(out, "pairing", 1);
    cJSON_AddItemToObject(out, "adapters", adapters);
    for (int i = 0; i < cfg.n; i++) cJSON_Delete(st[i]);
    return out;
}
