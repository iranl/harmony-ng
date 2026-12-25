#define _GNU_SOURCE
#include "config_store.h"
#include "step_value.h"
#include "step_contract.h"
#include "step_condition.h"
#include "ota_source.h"
#include "atomic_file.h"
#include "bt_migrate.h"
#include "config_sanitize.h"
#include "config_snap.h"
#include "utf8_cut.h"
#include "hub_led.h"
#include "bt_common.h"
#include "bt_route.h"
#include "state_watch.h"
#include "cJSON.h"
#include "json_number.h"
#include "net_device.h"
#include "ha_command.h"
#include "remote_slots.h"
#include "rf_proto.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <pthread.h>
#include <strings.h>
#include <time.h>

extern int g_dry_run;

/* The cached trees, as shared read-only snapshots (config_snap.h) */
static struct cfg_snap_slot g_devices_snap;
static struct cfg_snap_slot g_activities_snap;
static pthread_mutex_t g_cfg_lock = PTHREAD_RECURSIVE_MUTEX_INITIALIZER_NP;
/* The slots' current pointers and reference counts, nothing else: never held over a file, so a key
 * press does not wait for a save. Taken inside g_cfg_lock, or alone. A slot's current version only
 * changes with both locks held, so either one is enough to read it. */
static pthread_mutex_t g_snap_lock = PTHREAD_MUTEX_INITIALIZER;
static int g_cfg_depth = 0;        /* nesting of config_store_lock() by the thread holding it */
static unsigned g_cfg_changed = 0; /* change notices to send at the outermost unlock */
static size_t g_devices_bytes = 0; /* devices.json as last read or written (config_store_devices_bytes) */
static void (*g_devices_listener)(void); /* config_store_set_devices_listener */
#define CFG_CHANGED_DEVICES 1u
#define CFG_CHANGED_ACTIVITIES 2u
#define CFG_CHANGED_DEVICES_HA 4u /* only Home Assistant devices: config_changed, a sync only for remotes that take them */

/* The id is local to this Hub. Device ids can be reused after deletion, so forget a
 * position when the device disappears, its menu changes, or a backup is restored.
 * The config lock protects both the published tree and these RAM-only estimates. */
static struct input_position {
    char id[32];
    int index;
    unsigned revision;
} positions[MAX_IR_DEVICES];
static unsigned input_revision;

/* The two changes of a slot's current version, for a caller that holds g_cfg_lock */
static int snap_publish(struct cfg_snap_slot *slot, cJSON *tree) {
    pthread_mutex_lock(&g_snap_lock);
    int rc = cfg_snap_publish(slot, tree);
    pthread_mutex_unlock(&g_snap_lock);
    return rc;
}

static void snap_unpublish(struct cfg_snap_slot *slot) {
    pthread_mutex_lock(&g_snap_lock);
    cfg_snap_unpublish(slot);
    pthread_mutex_unlock(&g_snap_lock);
}

static cfg_snap_t *snap_acquire(struct cfg_snap_slot *slot) {
    pthread_mutex_lock(&g_snap_lock);
    cfg_snap_t *snap = cfg_snap_acquire(slot);
    pthread_mutex_unlock(&g_snap_lock);
    return snap;
}

static const cJSON *find_device_node(const cJSON *tree, const char *id) {
    const cJSON *dev;
    cJSON_ArrayForEach(dev, cJSON_GetObjectItemCaseSensitive(tree, "devices")) {
        const char *key = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(dev, "id"));
        if (key && !strcmp(key, id)) return dev;
    }
    return NULL;
}

static void forget_changed_inputs(const cJSON *tree) {
    for (int i = 0; i < MAX_IR_DEVICES; i++) {
        struct input_position *p = &positions[i];
        if (!p->id[0]) continue;
        const cJSON *old_dev = g_devices_snap.current ? find_device_node(g_devices_snap.current->tree, p->id) : NULL;
        const cJSON *new_dev = find_device_node(tree, p->id);
        const cJSON *old_p = old_dev ? cJSON_GetObjectItemCaseSensitive(old_dev, "inputSwitching") : NULL;
        const cJSON *new_p = new_dev ? cJSON_GetObjectItemCaseSensitive(new_dev, "inputSwitching") : NULL;
        const cJSON *old_i = old_dev ? cJSON_GetObjectItemCaseSensitive(old_dev, "inputs") : NULL;
        const cJSON *new_i = new_dev ? cJSON_GetObjectItemCaseSensitive(new_dev, "inputs") : NULL;
        if (!old_dev || !new_dev || !cJSON_Compare(old_p, new_p, 1) || !cJSON_Compare(old_i, new_i, 1))
            p->id[0] = 0;
    }
}

const cJSON *config_input_profile(const char *id, unsigned *revision, int *position, const cJSON **inputs_out) {
    if (inputs_out) *inputs_out = NULL;
    if (!id || !*id || strlen(id) >= sizeof(positions[0].id)) return NULL;
    if (!g_devices_snap.current) config_store_init();
    const cJSON *dev = g_devices_snap.current ? find_device_node(g_devices_snap.current->tree, id) : NULL;
    const cJSON *profile = dev ? cJSON_GetObjectItemCaseSensitive(dev, "inputSwitching") : NULL;
    const cJSON *inputs = dev ? cJSON_GetObjectItemCaseSensitive(dev, "inputs") : NULL;
    if (!profile && !inputs) return NULL;
    struct input_position *slot = NULL;
    for (int i = 0; i < MAX_IR_DEVICES; i++) {
        if (!strcmp(positions[i].id, id)) { slot = &positions[i]; break; }
        if (!positions[i].id[0]) slot = &positions[i];
    }
    if (!slot) return NULL;
    if (!slot->id[0]) {
        snprintf(slot->id, sizeof(slot->id), "%s", id);
        slot->index = -1;
        slot->revision = ++input_revision;
    }
    *revision = slot->revision;
    *position = slot->index;
    if (inputs_out) *inputs_out = inputs;
    return profile;
}

int config_input_position(const char *id, unsigned revision, int position) {
    int found = 0;
    config_store_lock();
    for (int i = 0; i < MAX_IR_DEVICES; i++) {
        if (positions[i].revision == revision && !strcmp(positions[i].id, id)) {
            positions[i].index = position;
            found = 1;
            break;
        }
    }
    config_store_unlock();
    return found;
}

/* The device has an input of exactly that name (of a Home Assistant device: an option of its input select) */
int config_input_exists(const char *id, const char *name) {
    cfg_snap_t *snap = NULL;
    const cJSON *root = config_store_devices_acquire(&snap);
    const char *n = root ? device_inputs_find(find_device_node(root, id), name) : NULL;
    int has = n && strcmp(n, name) == 0;
    config_store_release(&snap);
    return has;
}

/* The Hub's estimate of the device's input moves to the entry of its "inputs" with this key (sr_input_key()),
 * 0: to unknown. Nothing for a device without inputs. */
void config_input_note(const char *id, uint32_t key) {
    unsigned revision;
    int index, to = -1, i = 0;
    const cJSON *inputs = NULL, *e;
    config_store_lock();
    (void)config_input_profile(id, &revision, &index, &inputs);
    cJSON_ArrayForEach(e, inputs) {
        if (key && sr_input_key(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(e, "name"))) == key) to = i;
        i++;
    }
    if (inputs) config_input_position(id, revision, to);
    config_store_unlock();
}

/* The estimate goes to unknown when it is at the entry with this key. Returns 1 when it did. */
int config_input_lost(const char *id, uint32_t key) {
    char name[64];
    config_store_lock();
    config_input_estimate(id, name);
    int lost = key && name[0] && sr_input_key(name) == key;
    if (lost) config_input_note(id, 0);
    config_store_unlock();
    return lost;
}

/* The name of the input the Hub's estimate has the device on, "" unknown */
void config_input_estimate(const char *id, char name[64]) {
    unsigned revision;
    int index = -1;
    const cJSON *inputs = NULL;
    name[0] = '\0';
    config_store_lock();
    (void)config_input_profile(id, &revision, &index, &inputs);
    const cJSON *e = inputs && index >= 0 ? cJSON_GetArrayItem(inputs, index) : NULL;
    const char *n = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(e, "name"));
    if (n) snprintf(name, 64, "%s", n);
    config_store_unlock();
}

int config_sync_input(const char *id, const char *set, char current[64]) {
    unsigned revision;
    int index;
    const cJSON *inputs = NULL;
    config_store_lock();
    const cJSON *profile = config_input_profile(id, &revision, &index, &inputs);
    int ok = profile != NULL && cJSON_IsArray(inputs);
    if (ok && set) {
        index = input_index(inputs, set);
        ok = (!*set || index >= 0) && config_input_position(id, revision, index);
    }
    current[0] = 0;
    if (ok && index >= 0) {
        const cJSON *item = cJSON_GetArrayItem(inputs, index);
        const char *name = item ? cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(item, "name")) : NULL;
        if (name) snprintf(current, 64, "%s", name);
    }
    config_store_unlock();
    return ok;
}

char *read_file_text(const char *path, size_t max_bytes) {
    if (!path) return NULL;
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    long sz = ftell(f);
    if (sz <= 0 || (size_t)sz > max_bytes) { fclose(f); return NULL; }
    rewind(f);
    char *buf = (char *)malloc((size_t)sz + 1);
    if (!buf) { fclose(f); return NULL; }
    size_t nr = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    buf[nr] = '\0';
    return buf;
}

/* Synced temporary file renamed over the old one; -1 (old file kept) when anything fails */
int write_file_atomic(const char *path, const char *content) {
    return atomic_file_write_str(path, content);
}

const char *config_store_path(const char *rel_path) {
    static __thread char s_buf[256];
    if (!rel_path) return "/data/harmony";
    if (rel_path[0] == '/') return rel_path;
    snprintf(s_buf, sizeof(s_buf), "/data/harmony/%s", rel_path);
    return s_buf;
}

static void config_store_migrate_log(const char *msg) {
    printf("[*] %s\n", msg);
}

/* A configuration file that is there but could not be read or parsed (cut by a full flash, empty,
 * too large) loads as an empty configuration, and the first save then printed that over it. The
 * file is moved aside instead, so a person can still repair it. */
static void keep_unreadable_config(const char *path) {
    struct stat st;
    if (stat(path, &st) != 0) return; /* no file: a first start, nothing to keep */
    char aside[256];
    snprintf(aside, sizeof(aside), "%s.corrupt-%ld", path, (long)time(NULL));
    if (rename(path, aside) == 0) {
        fprintf(stderr, "[!] %s could not be read (%ld bytes): kept as %s, starting with an empty list\n",
                path, (long)st.st_size, aside);
    } else {
        fprintf(stderr, "[!] %s could not be read (%ld bytes), starting with an empty list\n", path, (long)st.st_size);
    }
}

int config_store_init(void) {
    mkdir(HARMONY_DIR, 0755);
    mkdir(HARMONY_CONFIG_DIR, 0755);

    /* Fold the legacy Bluetooth host files (bt-devices.json, bthid_target) into devices.json
     * before it is loaded: hub_daemon caches devices.json and writes the cache back on every
     * edit, so a change made behind its back would be lost. A restored backup that carries
     * bt-devices.json is folded in here too, since the restore calls config_store_init(). */
    bt_migrate_legacy_state(HARMONY_DIR, config_store_migrate_log);

    pthread_mutex_lock(&g_cfg_lock);
    /* a reader still holding the old trees keeps them until its release */
    memset(positions, 0, sizeof(positions));
    snap_unpublish(&g_devices_snap);
    snap_unpublish(&g_activities_snap);

    const char *dev_path = HARMONY_DEVICES_FILE;
    cJSON *devices = NULL;
    char *dev_raw = read_file_text(dev_path, 4 * 1024 * 1024);
    g_devices_bytes = dev_raw ? strlen(dev_raw) : 0;
    if (dev_raw) {
        devices = cJSON_Parse(dev_raw);
        free(dev_raw);
        if (devices) {
            if (sanitize_devices_json_changed(devices)) {
                char *migrated = cJSON_Print(devices);
                if (migrated) {
                    if (write_file_atomic(dev_path, migrated) != 0)
                        fprintf(stderr, "[-] Could not persist command IDs to %s (flash full?)\n", dev_path);
                    free(migrated);
                }
            }
            /* the size the next save writes: a file the Hub did not write (by hand, another
             * tool) can be in another layout, and the status then shows a Hub already over */
            char *out = cJSON_Print(devices);
            if (out) g_devices_bytes = strlen(out);
            free(out);
        }
    }
    if (!devices) {
        keep_unreadable_config(dev_path);
        devices = cJSON_CreateObject();
        cJSON_AddArrayToObject(devices, "devices");
    }
    if (snap_publish(&g_devices_snap, devices) != 0) cJSON_Delete(devices);

    const char *act_path = HARMONY_ACTIVITIES_FILE;
    cJSON *activities = NULL;
    char *act_raw = read_file_text(act_path, 2 * 1024 * 1024);
    int reordered = 0;
    if (act_raw) {
        activities = cJSON_Parse(act_raw);
        free(act_raw);
        /* sorted by Display Order here: written back once, because hub_rf (the remotes' list)
         * and MQTT read the file, not this copy */
        if (activities && sanitize_activities_json_changed(activities)) {
            char *out = cJSON_Print(activities);
            if (!out || write_file_atomic(act_path, out) != 0)
                fprintf(stderr, "[-] Could not save %s in Display Order (flash full?)\n", act_path);
            else
                reordered = 1;
            free(out);
        }
    }
    if (!activities) {
        keep_unreadable_config(act_path);
        activities = cJSON_CreateObject();
        cJSON_AddArrayToObject(activities, "activities");
    }
    if (snap_publish(&g_activities_snap, activities) != 0) cJSON_Delete(activities);
    pthread_mutex_unlock(&g_cfg_lock);
    /* the remotes still have the old order: offer the push once */
    if (reordered) notify_rf_push_config();
    return 0;
}

void config_store_lock(void) {
    pthread_mutex_lock(&g_cfg_lock);
    g_cfg_depth++;
}

/* While the Home Assistant catalog thread applies a catalog (ha_bridge.c) it works on its own
 * copy without the lock: a writer that asks through config_store_lock_for_write() meanwhile is
 * refused at once (docs/API.md 12.1). The gate says whether one is being applied. */
static int (*g_write_gate)(void);

void config_store_set_write_gate(int (*busy)(void)) {
    g_write_gate = busy;
}

int config_store_write_refused(void) {
    return g_write_gate && g_write_gate();
}

int config_store_lock_for_write(void) {
    for (;;) {
        if (config_store_write_refused()) return -1;
        if (pthread_mutex_trylock(&g_cfg_lock) == 0) {
            /* the gate may have gone up between the look and the lock: the catalog thread then
             * copies devices.json once this writer is done and works without the lock, so a
             * writer that got the lock after that must not change anything */
            if (config_store_write_refused()) {
                pthread_mutex_unlock(&g_cfg_lock);
                return -1;
            }
            g_cfg_depth++;
            return 0;
        }
        /* another writer (or the catalog thread, which sets the gate before it takes the lock):
         * look again shortly. Not a blocking lock: the gate can go up while this writer waits,
         * and the writer must then be refused at once, not wait out the whole catalog. A
         * condition variable would need every unlock and the gate to signal it, for a wait that
         * lasts one save; a 2 ms look costs nothing next to that save. */
        struct timespec ts = {0, 2 * 1000 * 1000};
        nanosleep(&ts, NULL);
    }
}

void config_store_unlock(void) {
    unsigned changed = 0;
    if (--g_cfg_depth == 0) {
        changed = g_cfg_changed;
        g_cfg_changed = 0;
    }
    pthread_mutex_unlock(&g_cfg_lock);
    /* sent with the lock released: the event sinks may read the configuration themselves */
    if (changed & (CFG_CHANGED_DEVICES | CFG_CHANGED_ACTIVITIES)) notify_rf_push_config();
    else if (changed & CFG_CHANGED_DEVICES_HA) notify_rf_push_config_ha();
    if (changed & (CFG_CHANGED_DEVICES | CFG_CHANGED_DEVICES_HA)) {
        state_watch_notify_config_changed("devices");
        void (*listener)(void) = __atomic_load_n(&g_devices_listener, __ATOMIC_ACQUIRE);
        if (listener) listener();
    }
    if (changed & CFG_CHANGED_ACTIVITIES) state_watch_notify_config_changed("activities");
}

/* A deep copy of one cached tree for a writer, made under the lock; loads the files after an
 * invalidation */
static cJSON *config_store_copy(struct cfg_snap_slot *slot) {
    config_store_lock();
    if (!slot->current) config_store_init();
    cJSON *res = slot->current ? cJSON_Duplicate(slot->current->tree, 1) : NULL;
    config_store_unlock();
    return res;
}

cJSON *config_store_devices_copy(void) {
    return config_store_copy(&g_devices_snap);
}

cJSON *config_store_activities_copy(void) {
    return config_store_copy(&g_activities_snap);
}

/* One more reference on the current version of one cached tree; loads the files after an
 * invalidation */
static const cJSON *config_store_acquire(struct cfg_snap_slot *slot, cfg_snap_t **snap) {
    config_store_lock();
    if (!slot->current) config_store_init();
    *snap = snap_acquire(slot);
    config_store_unlock();
    return *snap ? (*snap)->tree : NULL;
}

const cJSON *config_store_devices_acquire(cfg_snap_t **snap) {
    return config_store_acquire(&g_devices_snap, snap);
}

const cJSON *config_store_devices_acquire_now(cfg_snap_t **snap) {
    *snap = snap_acquire(&g_devices_snap);
    /* none before the first load and after an invalidation: the file is read, which takes the lock */
    return *snap ? (*snap)->tree : config_store_devices_acquire(snap);
}

const cJSON *config_store_activities_acquire(cfg_snap_t **snap) {
    return config_store_acquire(&g_activities_snap, snap);
}

void config_store_release(cfg_snap_t **snap) {
    if (!snap || !*snap) return;
    pthread_mutex_lock(&g_snap_lock);
    cfg_snap_release(snap);
    pthread_mutex_unlock(&g_snap_lock);
}

int config_store_snapshots_held(void) {
    pthread_mutex_lock(&g_snap_lock);
    int held = g_devices_snap.held + g_activities_snap.held;
    pthread_mutex_unlock(&g_snap_lock);
    return held;
}

/* Sanitize, print, write and publish in one locked step: a published tree is never changed */
static int config_store_save(struct cfg_snap_slot *slot, cJSON *tree, void (*sanitize)(cJSON *),
                             const char *path, unsigned changed) {
    if (!tree) return -1;
    config_store_lock();
    sanitize(tree);
    char *out = cJSON_Print(tree);
    if (!out) {
        config_store_unlock();
        return -1;
    }
    size_t len = strlen(out);
    size_t old_len = 0;
    if (len >= CONFIG_FILE_MAX_BYTES && slot->current) {
        /* the tree it replaces, printed the same way: a file restored or written by hand in
         * another layout may still shrink one change at a time */
        char *old = cJSON_Print(slot->current->tree);
        if (old) old_len = strlen(old);
        free(old);
    }
    if (len >= CONFIG_FILE_MAX_BYTES && old_len < len) {
        /* a file the readers cannot load: the Hub would start with no devices */
        fprintf(stderr, "[-] Not saved: %s would be %zu bytes (the limit is %d)\n", path, len,
                CONFIG_FILE_MAX_BYTES);
        free(out);
        config_store_unlock();
        return -2;
    }
    int rc = write_file_atomic(path, out);
    free(out);
    if (rc != 0) {
        /* Not on flash: keep the cache as it was, the caller keeps the tree and reports the error */
        fprintf(stderr, "[-] Could not save %s (flash full?)\n", path);
        config_store_unlock();
        return -1;
    }
    if (slot == &g_devices_snap) {
        forget_changed_inputs(tree);
        g_devices_bytes = len;
    }
    if (snap_publish(slot, tree) != 0) {
        /* out of memory: the file is saved, the next reader loads it again */
        snap_unpublish(slot);
        cJSON_Delete(tree);
    }
    g_cfg_changed |= changed;
    config_store_unlock();
    return 0;
}

int config_store_save_devices(cJSON *devices_json) {
    return config_store_save(&g_devices_snap, devices_json, sanitize_devices_json,
                             HARMONY_DEVICES_FILE, CFG_CHANGED_DEVICES);
}

int config_store_save_devices_ha(cJSON *devices_json) {
    return config_store_save(&g_devices_snap, devices_json, sanitize_devices_json,
                             HARMONY_DEVICES_FILE, CFG_CHANGED_DEVICES_HA);
}

int config_store_save_devices_ha_gated(cJSON *tree) {
    if (!tree) return -1;
    sanitize_devices_json(tree); /* the caller's own copy: no lock needed */
    char *out = cJSON_Print(tree);
    if (!out) return -1;
    size_t len = strlen(out);
    if (len >= CONFIG_FILE_MAX_BYTES) {
        /* as config_store_save(): a file that only shrinks may stay over the limit */
        size_t old_len = 0;
        cfg_snap_t *snap = NULL;
        const cJSON *cur = config_store_devices_acquire(&snap);
        char *old = cur ? cJSON_Print(cur) : NULL;
        config_store_release(&snap);
        if (old) old_len = strlen(old);
        free(old);
        if (old_len < len) {
            fprintf(stderr, "[-] Not saved: %s would be %zu bytes (the limit is %d)\n", HARMONY_DEVICES_FILE, len,
                    CONFIG_FILE_MAX_BYTES);
            free(out);
            return -2;
        }
    }
    /* every other writer of devices.json is refused while the gate is up: the file and the
     * published tree cannot change under this write */
    int rc = write_file_atomic(HARMONY_DEVICES_FILE, out);
    free(out);
    if (rc != 0) {
        fprintf(stderr, "[-] Could not save %s (flash full?)\n", HARMONY_DEVICES_FILE);
        return -1;
    }
    config_store_lock();
    g_devices_bytes = len;
    if (snap_publish(&g_devices_snap, tree) != 0) {
        snap_unpublish(&g_devices_snap);
        cJSON_Delete(tree);
    }
    g_cfg_changed |= CFG_CHANGED_DEVICES_HA;
    config_store_unlock();
    return 0;
}

int config_store_save_activities(cJSON *activities_json) {
    return config_store_save(&g_activities_snap, activities_json, sanitize_activities_json,
                             HARMONY_ACTIVITIES_FILE, CFG_CHANGED_ACTIVITIES);
}

int config_store_widen_pro_ports(void) {
    if (config_store_lock_for_write() != 0) return -1;
    cJSON *root = config_store_devices_copy();
    if (!root) {
        config_store_unlock();
        return -1;
    }
    if (cJSON_IsNumber(cJSON_GetObjectItemCaseSensitive(root, "proPorts"))) {
        cJSON_Delete(root);
        config_store_unlock();
        return 0;
    }
    int widened = 0;
    cJSON *d = NULL;
    cJSON_ArrayForEach(d, cJSON_GetObjectItemCaseSensitive(root, "devices")) {
        cJSON *cp = cJSON_GetObjectItemCaseSensitive(d, "controlPort");
        if (cJSON_IsNumber(cp) && cp->valueint == 7) {
            cJSON_SetNumberValue(cp, 0x7f);
            widened++;
        }
        cJSON *c = NULL;
        cJSON_ArrayForEach(c, cJSON_GetObjectItemCaseSensitive(d, "commands")) {
            cJSON *port = cJSON_GetObjectItemCaseSensitive(c, "port");
            if (cJSON_IsNumber(port) && port->valueint == 7) {
                cJSON_SetNumberValue(port, 0x7f);
                widened++;
            }
        }
    }
    cJSON_AddNumberToObject(root, "proPorts", 1);
    int rc = config_store_save_devices(root);
    if (rc != 0) cJSON_Delete(root);
    config_store_unlock();
    if (rc != 0) {
        fprintf(stderr, "[-] Hub Pro 2400: could not save devices.json with every output for \"All\"\n");
        return -1;
    }
    printf("[+] Hub Pro 2400: %d IR port setting(s) of \"All\" (7) now take every output (127)\n", widened);
    return 1;
}

size_t config_store_devices_bytes(void) {
    config_store_lock();
    if (!g_devices_snap.current) config_store_init();
    size_t n = g_devices_bytes;
    config_store_unlock();
    return n;
}

int config_store_save_http_code(int rc) {
    return rc == -2 ? 413 : 500;
}

const char *config_store_save_error(int rc, const char *what) {
    int act = what && strcmp(what, "activities") == 0;
    if (rc == -2)
        return act ? "Not saved: the activities would take 1 MB or more, more than the Hub can read back."
                   : "Not saved: the devices would take 1 MB or more, more than the Hub can read back. "
                     "Import fewer commands or delete unused ones.";
    return act ? "Could not save the activities (flash full?)" : "Could not save the devices (flash full?)";
}

/* The remote the pending notice is for, 0 for all of them, -1 when it cannot be read; *ha_only: only
 * for those that take HomeAssistant devices */
static int pending_sync_slot(int *ha_only) {
    char buf[512];
    *ha_only = 0;
    FILE *f = fopen("/data/harmony/rf_sync_pending_details.json", "r");
    if (!f) return -1;
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = '\0';
    cJSON *j = cJSON_Parse(buf);
    const cJSON *js = cJSON_GetObjectItemCaseSensitive(j, "slot");
    int slot = cJSON_IsNumber(js) ? js->valueint : -1;
    *ha_only = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(j, "ha_only"));
    cJSON_Delete(j);
    return slot;
}

/* A notice for every remote that is pending already is kept: each save would write the same two
 * files to the flash again. A push that ends compares the configuration before it removes one. */
void notify_rf_push_config(void) {
    int ha_only;
    if (access("/data/harmony/rf_sync_pending.flag", F_OK) == 0 && pending_sync_slot(&ha_only) == 0 && !ha_only) return;
    write_file_atomic("/data/harmony/rf_sync_pending_details.json",
                      "{\"slot\":0,\"diff\":\"Devices and activities updated. Push settings to sync remotes.\"}\n");
    char ts[32];
    snprintf(ts, sizeof(ts), "%ld\n", (long)time(NULL));
    write_file_atomic("/data/harmony/rf_sync_pending.flag", ts);
}

/* Whether a paired remote takes HomeAssistant devices, from the capabilities hub_rf keeps in
 * remote_slot<N>_version.json (an unpair sets them to 0) */
static int a_remote_takes_ha_devices(void) {
    for (int slot = 1; slot <= REMOTE_SLOT_MAX; slot++) {
        char name[40], buf[2048];
        snprintf(name, sizeof(name), "remote_slot%d_version.json", slot);
        FILE *f = fopen(config_store_path(name), "r");
        if (!f) continue;
        size_t n = fread(buf, 1, sizeof(buf) - 1, f);
        fclose(f);
        buf[n] = '\0';
        cJSON *j = cJSON_Parse(buf);
        const cJSON *caps = cJSON_GetObjectItemCaseSensitive(j, "caps");
        int takes = cJSON_IsNumber(caps) && caps->valuedouble >= 0 && caps->valuedouble <= 0xFFFFFFFFu &&
                    ((uint32_t)caps->valuedouble & RF_CAP_HA_DEVICES);
        cJSON_Delete(j);
        if (takes) return 1;
    }
    return 0;
}

/* Only HomeAssistant devices changed: a sync pending only for the remotes that take them
 * (RF_CAP_HA_DEVICES); hub_rf reads "ha_only" (rf_sync_pending_ha_only()). A notice for every
 * remote that is pending already covers this change and is kept. One for a single remote does not:
 * it goes once that remote has its settings. There is one notice only, and that remote may take no
 * Home Assistant devices, so both changes together become a notice for every remote; with no
 * remote that takes them, there is nothing to add to it. */
void notify_rf_push_config_ha(void) {
    if (access("/data/harmony/rf_sync_pending.flag", F_OK) == 0) {
        int ha_only;
        if (pending_sync_slot(&ha_only) > 0 && a_remote_takes_ha_devices()) notify_rf_push_config();
        return;
    }
    write_file_atomic("/data/harmony/rf_sync_pending_details.json",
                      "{\"slot\":0,\"ha_only\":true,"
                      "\"diff\":\"Home Assistant devices updated. Push settings to sync remotes.\"}\n");
    char ts[32];
    snprintf(ts, sizeof(ts), "%ld\n", (long)time(NULL));
    write_file_atomic("/data/harmony/rf_sync_pending.flag", ts);
}

void config_store_invalidate_cache(void) {
    pthread_mutex_lock(&g_cfg_lock);
    memset(positions, 0, sizeof(positions));
    snap_unpublish(&g_devices_snap);
    snap_unpublish(&g_activities_snap);
    pthread_mutex_unlock(&g_cfg_lock);
    /* an import wrote the files: the next reader loads them */
    void (*listener)(void) = __atomic_load_n(&g_devices_listener, __ATOMIC_ACQUIRE);
    if (listener) listener();
}

void config_store_set_devices_listener(void (*fn)(void)) {
    __atomic_store_n(&g_devices_listener, fn, __ATOMIC_RELEASE);
}

static void parse_steps(const cJSON *arr, const char *dev_id, struct activity_step **steps_out, int *count_out) {
    *steps_out = NULL;
    *count_out = 0;
    if (!arr || !cJSON_IsArray(arr)) return;
    int sz = cJSON_GetArraySize(arr);
    if (sz <= 0) return;
    struct activity_step *steps = (struct activity_step *)calloc((size_t)sz, sizeof(*steps));
    if (!steps) return;
    int cnt = 0;
    const cJSON *item = NULL;
    cJSON_ArrayForEach(item, arr) {
        if (dev_id && dev_id[0]) {
            strncpy(steps[cnt].device_id, dev_id, sizeof(steps[cnt].device_id) - 1);
        }
        const cJSON *order = cJSON_GetObjectItemCaseSensitive(item, "order");
        if (order && cJSON_IsNumber(order)) steps[cnt].order = order->valueint;
        const cJSON *cmd = cJSON_GetObjectItemCaseSensitive(item, "command");
        if (cmd && cJSON_IsString(cmd) && cmd->valuestring) {
            utf8_copy(steps[cnt].command, sizeof(steps[cnt].command), cmd->valuestring);
        }
        const char *cid = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(item, "commandId"));
        if (cid && cid[0]) strncpy(steps[cnt].command_id, cid, sizeof(steps[cnt].command_id) - 1);
        const char *tr = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(item, "transport"));
        if (tr && tr[0]) strncpy(steps[cnt].transport, tr, sizeof(steps[cnt].transport) - 1);
        const char *plug = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(item, "plugin"));
        if (plug && plug[0]) strncpy(steps[cnt].plugin, plug, sizeof(steps[cnt].plugin) - 1);
        step_value_store(cJSON_GetObjectItemCaseSensitive(item, "value"), steps[cnt].value, sizeof(steps[cnt].value));
        steps[cnt].complete = step_complete_load(item);
        steps[cnt].on_fail = step_on_fail_load(item);
        steps[cnt].verify = step_verify_load(item, &steps[cnt].verify_input, &steps[cnt].verify_ms);
        const cJSON *type = cJSON_GetObjectItemCaseSensitive(item, "type");
        if (type && cJSON_IsString(type) && type->valuestring) {
            strncpy(steps[cnt].type, type->valuestring, sizeof(steps[cnt].type) - 1);
        } else {
            strncpy(steps[cnt].type, "IRCommand", sizeof(steps[cnt].type) - 1);
        }
        const cJSON *del = cJSON_GetObjectItemCaseSensitive(item, "delay");
        if (del && cJSON_IsNumber(del)) steps[cnt].delay_ms = del->valueint;
        const cJSON *hold = cJSON_GetObjectItemCaseSensitive(item, "hold");
        if (hold && cJSON_IsNumber(hold)) steps[cnt].hold_ms = json_number_int(hold, 0, INT_MAX, 0);
        cnt++;
    }
    *steps_out = steps;
    *count_out = cnt;
}

int load_ir_inventory(struct ir_inventory *inv) {
    if (!inv) return -1;
    memset(inv, 0, sizeof(*inv));

    cfg_snap_t *snap = NULL;
    const cJSON *root = config_store_devices_acquire(&snap);
    if (!root) return -1;

    /* Check clean format: { "devices": [ ... ] } */
    cJSON *clean_devs = cJSON_GetObjectItemCaseSensitive(root, "devices");
    if (clean_devs && cJSON_IsArray(clean_devs)) {
        const cJSON *d = NULL;
        cJSON_ArrayForEach(d, clean_devs) {
            if (inv->device_count >= MAX_IR_DEVICES) {
                fprintf(stderr, "[!] Config: more than %d devices, the rest get no power steps\n", MAX_IR_DEVICES);
                break;
            }
            /* The id as the rest of the daemon sees it (steps, deviceIds, the dispatcher compare
             * strings): a device imported from the Harmony database has "d_<number>", which
             * atol() turned into 0 and the device was left out of the automatic power steps */
            const cJSON *jid = cJSON_GetObjectItemCaseSensitive(d, "id");
            char id_str[32] = "";
            if (jid && cJSON_IsString(jid) && jid->valuestring) snprintf(id_str, sizeof(id_str), "%s", jid->valuestring);
            else if (jid && cJSON_IsNumber(jid)) json_number_text(jid, id_str, sizeof(id_str));
            if (!id_str[0] || strcmp(id_str, "0") == 0) continue; /* "0" means no device / activity */
            long id = atol(id_str);

            struct ir_device *dev = &inv->devices[inv->device_count];
            snprintf(dev->id, sizeof(dev->id), "%s", id_str);
            if (id > inv->max_device_id) inv->max_device_id = id;

            const cJSON *name = cJSON_GetObjectItemCaseSensitive(d, "name");
            if (name && cJSON_IsString(name) && name->valuestring) {
                utf8_copy(dev->name, sizeof(dev->name), name->valuestring);
            }
            const cJSON *mfg = cJSON_GetObjectItemCaseSensitive(d, "manufacturer");
            if (mfg && cJSON_IsString(mfg) && mfg->valuestring) {
                utf8_copy(dev->manufacturer, sizeof(dev->manufacturer), mfg->valuestring);
            }
            const cJSON *model = cJSON_GetObjectItemCaseSensitive(d, "model");
            if (model && cJSON_IsString(model) && model->valuestring) {
                utf8_copy(dev->model, sizeof(dev->model), model->valuestring);
            }
            const cJSON *type = cJSON_GetObjectItemCaseSensitive(d, "type");
            if (type && cJSON_IsString(type) && type->valuestring) {
                strncpy(dev->type, type->valuestring, sizeof(dev->type) - 1);
            }

            const cJSON *cp = cJSON_GetObjectItemCaseSensitive(d, "controlPort");
            dev->control_port = (cp && cJSON_IsNumber(cp)) ? cp->valueint : 0x7f;
            const cJSON *tr = cJSON_GetObjectItemCaseSensitive(d, "transport");
            dev->transport = (tr && cJSON_IsNumber(tr)) ? tr->valueint : 1;
            const cJSON *idd = cJSON_GetObjectItemCaseSensitive(d, "interDeviceDelay");
            dev->inter_device_delay = (idd && cJSON_IsNumber(idd)) ? idd->valueint : 500;
            const cJSON *ikd = cJSON_GetObjectItemCaseSensitive(d, "interKeyDelay");
            dev->inter_key_delay = (ikd && cJSON_IsNumber(ikd)) ? ikd->valueint : 100;
            const cJSON *hikd = cJSON_GetObjectItemCaseSensitive(d, "holdInterKeyDelay");
            dev->hold_inter_key_delay = (hikd && cJSON_IsNumber(hikd)) ? hikd->valueint : 200;
            const cJSON *didd = cJSON_GetObjectItemCaseSensitive(d, "defaultInterDeviceDelay");
            dev->default_inter_device_delay = (didd && cJSON_IsNumber(didd)) ? didd->valueint : 500;
            const cJSON *pod = cJSON_GetObjectItemCaseSensitive(d, "powerOnDelay");
            dev->power_on_delay = (pod && cJSON_IsNumber(pod)) ? pod->valueint : 1500;
            const cJSON *pao = cJSON_GetObjectItemCaseSensitive(d, "isPowerAlwaysOn");
            dev->is_power_always_on = (pao && (cJSON_IsTrue(pao) || (cJSON_IsNumber(pao) && pao->valueint > 0))) ? 1 : 0;

            const cJSON *bar = cJSON_GetObjectItemCaseSensitive(d, "btAutoReconnect");
            if (bar) {
                if (cJSON_IsNumber(bar)) dev->bt_auto_reconnect = bar->valueint;
                else if (cJSON_IsBool(bar)) dev->bt_auto_reconnect = cJSON_IsTrue(bar) ? 1 : 0;
                else dev->bt_auto_reconnect = 1;
            } else {
                dev->bt_auto_reconnect = 1;
            }

            const cJSON *brdur = cJSON_GetObjectItemCaseSensitive(d, "btReconnectDurationSec");
            dev->bt_reconnect_duration_sec = (brdur && cJSON_IsNumber(brdur)) ? brdur->valueint : 0;

            const cJSON *brdel = cJSON_GetObjectItemCaseSensitive(d, "btReconnectDelaySec");
            dev->bt_reconnect_delay_sec = (brdel && cJSON_IsNumber(brdel)) ? brdel->valueint : -1;

            const cJSON *j_btd = cJSON_GetObjectItemCaseSensitive(d, "btTriggerDeviceId");
            if (j_btd && cJSON_IsString(j_btd) && j_btd->valuestring) {
                strncpy(dev->bt_trigger_device_id, j_btd->valuestring, sizeof(dev->bt_trigger_device_id) - 1);
            }
            const cJSON *j_btc = cJSON_GetObjectItemCaseSensitive(d, "btTriggerCommandName");
            if (j_btc && cJSON_IsString(j_btc) && j_btc->valuestring) {
                const char *colon = strchr(j_btc->valuestring, ':');
                if (colon && !dev->bt_trigger_device_id[0]) {
                    size_t did_len = (size_t)(colon - j_btc->valuestring);
                    if (did_len >= sizeof(dev->bt_trigger_device_id)) did_len = sizeof(dev->bt_trigger_device_id) - 1;
                    strncpy(dev->bt_trigger_device_id, j_btc->valuestring, did_len);
                    dev->bt_trigger_device_id[did_len] = '\0';
                    strncpy(dev->bt_trigger_command_name, colon + 1, sizeof(dev->bt_trigger_command_name) - 1);
                } else {
                    strncpy(dev->bt_trigger_command_name, j_btc->valuestring, sizeof(dev->bt_trigger_command_name) - 1);
                }
            }

            const cJSON *po = cJSON_GetObjectItemCaseSensitive(d, "powerOnSequence");
            if (po) parse_steps(po, dev->id, &dev->power_on_steps, &dev->power_on_count);

            const cJSON *pf = cJSON_GetObjectItemCaseSensitive(d, "powerOffSequence");
            if (pf) parse_steps(pf, dev->id, &dev->power_off_steps, &dev->power_off_count);

            const cJSON *mqe = cJSON_GetObjectItemCaseSensitive(d, "mqttEnabled");
            const cJSON *mqt = cJSON_GetObjectItemCaseSensitive(d, "mqttTopic");
            const cJSON *mqp = cJSON_GetObjectItemCaseSensitive(d, "mqttPulseMs");
            if (mqe || mqt || mqp) {
                dev->mqtt_enabled = (mqe && (cJSON_IsTrue(mqe) || (cJSON_IsNumber(mqe) && mqe->valueint > 0))) ? 1 : 0;
                if (mqt && cJSON_IsString(mqt) && mqt->valuestring) strncpy(dev->mqtt_topic, mqt->valuestring, sizeof(dev->mqtt_topic) - 1);
                dev->mqtt_pulse_ms = (mqp && cJSON_IsNumber(mqp) && mqp->valueint > 0) ? mqp->valueint : 1000;
            }

            dev->is_ha = device_is_home_assistant(d);
            const cJSON *cmds = cJSON_GetObjectItemCaseSensitive(d, "commands");
            if (cmds && cJSON_IsArray(cmds)) {
                int csz = cJSON_GetArraySize(cmds);
                if (csz > 0) {
                    dev->commands = (struct ir_command *)calloc((size_t)csz, sizeof(struct ir_command));
                    if (dev->commands) {
                        dev->command_cap = csz;
                        const cJSON *c = NULL;
                        cJSON_ArrayForEach(c, cmds) {
                            if (dev->command_count >= dev->command_cap) break;
                            struct ir_command *cmd = &dev->commands[dev->command_count];
                            const cJSON *cname = cJSON_GetObjectItemCaseSensitive(c, "name");
                            if (cname && cJSON_IsString(cname) && cname->valuestring) {
                                strncpy(cmd->name, cname->valuestring, sizeof(cmd->name) - 1);
                            }
                            const cJSON *ckey = cJSON_GetObjectItemCaseSensitive(c, "keyCode");
                            if (ckey && cJSON_IsString(ckey) && ckey->valuestring) {
                                strncpy(cmd->keycode, ckey->valuestring, sizeof(cmd->keycode) - 1);
                            }
                            const cJSON *craw = cJSON_GetObjectItemCaseSensitive(c, "raw");
                            if (craw && cJSON_IsString(craw) && craw->valuestring) {
                                strncpy(cmd->raw, craw->valuestring, sizeof(cmd->raw) - 1);
                                cmd->has_raw = 1;
                            }
                            const cJSON *ccls = cJSON_GetObjectItemCaseSensitive(c, "class");
                            ha_command_class(cJSON_IsString(ccls) ? ccls->valuestring : NULL, cmd->name, cmd->cls,
                                             sizeof(cmd->cls));
                            cmd->cls_set = cJSON_IsString(ccls) && ha_command_class_id(ccls->valuestring) != NULL;
                            cmd->unexported = cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(
                                cJSON_GetObjectItemCaseSensitive(c, "ha"), "exported"));
                            dev->command_count++;
                        }
                    }
                }
            }

            inv->device_count++;
        }
        config_store_release(&snap);
        return 0;
    }

    config_store_release(&snap);
    return 0;
}

void free_ir_inventory(struct ir_inventory *inv) {
    if (!inv) return;
    for (int i = 0; i < inv->device_count; i++) {
        if (inv->devices[i].commands) free(inv->devices[i].commands);
        if (inv->devices[i].power_on_steps) free(inv->devices[i].power_on_steps);
        if (inv->devices[i].power_off_steps) free(inv->devices[i].power_off_steps);
    }
    memset(inv, 0, sizeof(*inv));
}

static void parse_activity_step(const cJSON *item, struct activity_step *st) {
    memset(st, 0, sizeof(*st));

    const cJSON *jid = cJSON_GetObjectItemCaseSensitive(item, "deviceId");
    if (jid) {
        if (cJSON_IsNumber(jid)) json_number_text(jid, st->device_id, sizeof(st->device_id));
        else if (cJSON_IsString(jid) && jid->valuestring) strncpy(st->device_id, jid->valuestring, sizeof(st->device_id) - 1);
    }

    const cJSON *cmd = cJSON_GetObjectItemCaseSensitive(item, "command");
    if (cmd && cJSON_IsString(cmd) && cmd->valuestring) {
        utf8_copy(st->command, sizeof(st->command), cmd->valuestring);
    }
    const char *cid = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(item, "commandId"));
    if (cid && cid[0]) strncpy(st->command_id, cid, sizeof(st->command_id) - 1);
    const char *tr = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(item, "transport"));
    if (tr && tr[0]) strncpy(st->transport, tr, sizeof(st->transport) - 1);
    const char *plug = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(item, "plugin"));
    if (plug && plug[0]) strncpy(st->plugin, plug, sizeof(st->plugin) - 1);
    step_value_store(cJSON_GetObjectItemCaseSensitive(item, "value"), st->value, sizeof(st->value));
    st->complete = step_complete_load(item);
    st->on_fail = step_on_fail_load(item);
    st->verify = step_verify_load(item, &st->verify_input, &st->verify_ms);

    const cJSON *type = cJSON_GetObjectItemCaseSensitive(item, "type");
    if (type && cJSON_IsString(type) && type->valuestring) {
        strncpy(st->type, type->valuestring, sizeof(st->type) - 1);
    } else {
        strncpy(st->type, "IRCommand", sizeof(st->type) - 1);
    }
    if (strcasecmp(st->type, "Switched") == 0 || strcasecmp(st->command, "Switched") == 0) {
        strncpy(st->type, "Switched", sizeof(st->type) - 1);
        if (!st->command[0]) strncpy(st->command, "Switched", sizeof(st->command) - 1);
    }

    const cJSON *del = cJSON_GetObjectItemCaseSensitive(item, "delay");
    if (del) {
        if (cJSON_IsNumber(del)) st->delay_ms = json_number_int(del, INT_MIN, INT_MAX, 0);
        else if (cJSON_IsString(del) && del->valuestring) st->delay_ms = atoi(del->valuestring);
    }

    const cJSON *hold = cJSON_GetObjectItemCaseSensitive(item, "hold");
    if (hold) {
        if (cJSON_IsNumber(hold)) st->hold_ms = json_number_int(hold, 0, INT_MAX, 0);
        else if (cJSON_IsString(hold) && hold->valuestring) st->hold_ms = atoi(hold->valuestring);
        if (st->hold_ms < 0) st->hold_ms = 0;
    }

    const cJSON *order = cJSON_GetObjectItemCaseSensitive(item, "order");
    if (order && cJSON_IsNumber(order)) st->order = json_number_int(order, INT_MIN, INT_MAX, 0);
}

static void parse_activity_steps_array(const cJSON *arr, struct activity_step *steps, int max_steps, int *count_out) {
    *count_out = 0;
    if (!arr || !cJSON_IsArray(arr) || !steps || max_steps <= 0) return;
    int cnt = 0;
    const cJSON *item = NULL;
    cJSON_ArrayForEach(item, arr) {
        if (cnt >= max_steps) {
            fprintf(stderr, "[!] Config: a sequence has more than %d steps, the rest are not sent\n", max_steps);
            break;
        }
        parse_activity_step(item, &steps[cnt++]);
    }
    *count_out = cnt;
}

/* An activity's sequence: its If steps with their branches, in one list (struct activity_step) */
typedef struct {
    struct activity_inventory *inv; /* takes the conditions */
    struct activity_step *steps;
    int max, count;
} seq_load_t;

/* The If step's condition, its place in inv->conds from 1; 0 without memory */
static unsigned short cond_store(struct activity_inventory *inv, const cJSON *step) {
    step_cond_t *grown = (step_cond_t *)realloc(inv->conds, (size_t)(inv->cond_count + 1) * sizeof(*grown));
    if (!grown) return 0;
    inv->conds = grown;
    if (step_cond_load(step, &grown[inv->cond_count]) != 0) return 0;
    return (unsigned short)++inv->cond_count;
}

static void load_branch(seq_load_t *l, const cJSON *arr, int level, int branch, int parent) {
    const cJSON *item;
    cJSON_ArrayForEach(item, arr) {
        if (l->count == l->max) return;
        struct activity_step *st = &l->steps[l->count];
        unsigned short cond = 0;
        if (step_is_if(item)) {
            if (!(cond = cond_store(l->inv, item))) continue;
            memset(st, 0, sizeof(*st));
            snprintf(st->type, sizeof(st->type), "If");
        } else {
            parse_activity_step(item, st);
        }
        st->cond = cond;
        st->level = (unsigned char)level;
        st->branch = (unsigned char)branch;
        st->parent = (unsigned char)parent;
        int nr = ++l->count;
        for (int b = STEP_BRANCH_THEN; cond && b <= STEP_BRANCH_ELSE; b++)
            load_branch(l, cJSON_GetObjectItemCaseSensitive(item, step_branch_name(b)), level + 1, b, nr);
    }
}

/* A sequence without If steps is loaded as it always was. In one that the Hub cannot run as stored
 * (config_sequence_problem(): the activity's start is refused) the steps it knows are left, without the If
 * steps: leaving the activity and Power Off still send them. */
static void load_sequence(struct activity_inventory *inv, const char *activity, const cJSON *arr, const char *seq,
                          struct activity_step *steps, int *count) {
    char why[160];
    const cJSON *item;
    int ifs = 0, bad = config_sequence_problem(arr, seq, why, sizeof(why)) != 0;
    cJSON_ArrayForEach(item, arr) ifs += step_is_if(item);
    *count = 0;
    if (!ifs && !bad) {
        parse_activity_steps_array(arr, steps, MAX_ACTIVITY_STEPS, count);
        return;
    }
    if (!bad) {
        seq_load_t l = {.inv = inv, .steps = steps, .max = MAX_ACTIVITY_STEPS};
        load_branch(&l, arr, 0, STEP_BRANCH_NONE, 0);
        *count = l.count;
        return;
    }
    fprintf(stderr, "[!] Config: activity %s: %s\n", activity, why);
    cJSON *known = cJSON_CreateArray();
    cJSON_ArrayForEach(item, arr)
        if (step_type_known(item) && !step_is_if(item)) cJSON_AddItemReferenceToArray(known, (cJSON *)item);
    parse_activity_steps_array(known, steps, MAX_ACTIVITY_STEPS, count);
    cJSON_Delete(known);
}

void free_activity_inventory(struct activity_inventory *inv) {
    if (!inv) return;
    free(inv->conds);
    inv->conds = NULL;
    inv->cond_count = 0;
}

int load_activity_inventory(struct activity_inventory *inv) {
    if (!inv) return -1;
    memset(inv, 0, sizeof(*inv));
    strncpy(inv->current_id, "-1", sizeof(inv->current_id) - 1);
    strncpy(inv->current_name, "PowerOff", sizeof(inv->current_name) - 1);

    FILE *cf = fopen("/tmp/current_activity", "r");
    if (!cf) cf = fopen("/data/harmony/current_activity", "r");
    if (cf) {
        if (fscanf(cf, "%31s", inv->current_id) != 1) strncpy(inv->current_id, "-1", sizeof(inv->current_id) - 1);
        fclose(cf);
    }

    cfg_snap_t *snap = NULL;
    const cJSON *root = config_store_activities_acquire(&snap);
    if (!root) return -1;

    cJSON *arr = cJSON_GetObjectItemCaseSensitive(root, "activities");
    if (arr && cJSON_IsArray(arr)) {
        const cJSON *a = NULL;
        cJSON_ArrayForEach(a, arr) {
            if (inv->count >= MAX_ACTIVITIES) {
                fprintf(stderr, "[!] Config: more than %d activities, the rest start with no steps\n", MAX_ACTIVITIES);
                break;
            }

            /* the id as stored, like activity_known() and the requests see it ("movie", "007") */
            const cJSON *jid = cJSON_GetObjectItemCaseSensitive(a, "id");
            char id_str[32] = "";
            if (jid && cJSON_IsString(jid) && jid->valuestring) snprintf(id_str, sizeof(id_str), "%s", jid->valuestring);
            else if (jid && cJSON_IsNumber(jid)) json_number_text(jid, id_str, sizeof(id_str));
            if (!id_str[0] || strcmp(id_str, "0") == 0) continue; /* "0" means no device / activity */
            long id = atol(id_str);

            struct activity_item *act = &inv->items[inv->count];
            snprintf(act->id, sizeof(act->id), "%s", id_str);
            if (id > 0 && id > inv->max_id) inv->max_id = id;

            const cJSON *name = cJSON_GetObjectItemCaseSensitive(a, "name");
            if (name && cJSON_IsString(name) && name->valuestring) {
                utf8_copy(act->name, sizeof(act->name), name->valuestring);
            } else if (id == -1) {
                strncpy(act->name, "PowerOff", sizeof(act->name) - 1);
            }
            const cJSON *type = cJSON_GetObjectItemCaseSensitive(a, "type");
            if (type && cJSON_IsString(type) && type->valuestring) {
                strncpy(act->type, type->valuestring, sizeof(act->type) - 1);
            }

            const cJSON *targets = cJSON_GetObjectItemCaseSensitive(a, "inputTargets");
            if (input_targets_valid(targets)) {
                const cJSON *t;
                cJSON_ArrayForEach(t, targets) {
                    int j = act->input_count++;
                    snprintf(act->input_targets[j].id, sizeof(act->input_targets[j].id), "%s", t->string);
                    snprintf(act->input_targets[j].name, sizeof(act->input_targets[j].name), "%s", t->valuestring);
                }
            }
            const cJSON *devs = cJSON_GetObjectItemCaseSensitive(a, "deviceIds");
            if (devs && cJSON_IsArray(devs)) {
                const cJSON *d = NULL;
                cJSON_ArrayForEach(d, devs) {
                    if (act->device_count >= MAX_IR_DEVICES) {
                        fprintf(stderr, "[!] Config: activity %s lists more than %d devices, the rest are not powered\n", id_str, MAX_IR_DEVICES);
                        break;
                    }
                    if (cJSON_IsString(d) && d->valuestring) {
                        strncpy(act->device_ids[act->device_count++], d->valuestring, 31);
                    } else if (cJSON_IsNumber(d) && json_number_text(d, act->device_ids[act->device_count], 31)) {
                        act->device_count++;
                    }
                }
            }

            const cJSON *start_arr = cJSON_GetObjectItemCaseSensitive(a, "startSequence");
            load_sequence(inv, id_str, start_arr, "startSequence", act->start_steps, &act->start_count);

            const cJSON *stop_arr = cJSON_GetObjectItemCaseSensitive(a, "stopSequence");
            load_sequence(inv, id_str, stop_arr, "stopSequence", act->stop_steps, &act->stop_count);

            /* Extract any devices present in actions if not yet recorded */
            for (int s = 0; s < act->start_count && act->device_count < MAX_IR_DEVICES; s++) {
                if (act->start_steps[s].device_id[0] && strcmp(act->start_steps[s].device_id, "0") != 0) {
                    int dup = 0;
                    for (int di = 0; di < act->device_count; di++) {
                        if (strcmp(act->device_ids[di], act->start_steps[s].device_id) == 0) { dup = 1; break; }
                    }
                    if (!dup) strncpy(act->device_ids[act->device_count++], act->start_steps[s].device_id, 31);
                }
            }

            if (strcmp(act->id, inv->current_id) == 0 && act->name[0]) {
                strncpy(inv->current_name, act->name, sizeof(inv->current_name) - 1);
            }

            inv->count++;
        }
    }
    config_store_release(&snap);
    return 0;
}

int run_bt_saved_script(const char *type, const char *bdaddr, const char *script,
                        int gap_ms, char *out, size_t outlen) {
    (void)type;
    if (out && outlen) out[0] = '\0';
    if (!script || !script[0]) return -1;

    if (g_dry_run) {
        printf("[DRY-RUN] BT Send simulated: type=%s bdaddr=%s script=%s\n", type ? type : "", bdaddr ? bdaddr : "", script);
        if (out && outlen) snprintf(out, outlen, "[DRY-RUN] Sent key %s", script);
        return 0;
    }

    /* the hub_btstack of the host's adapter: the device with that address decides (bt_route.h) */
    bt_inst_id_t inst;
    cfg_snap_t *snap = NULL;
    bt_route_addr(config_store_devices_acquire(&snap), bdaddr, BT_ROLE_HID_HOST, inst);
    config_store_release(&snap);
    char fifo[108];
    int fd = bt_instance_path(fifo, sizeof(fifo), inst, BT_TEXT_FIFO) == 0 ? open(fifo, O_WRONLY | O_NONBLOCK) : -1;
    if (fd < 0) {
        if (bdaddr && bdaddr[0]) {
            char cmd[128];
            snprintf(cmd, sizeof(cmd), "connect_host %s\n", bdaddr);
            hub_send_btstack_cmd_to(inst, cmd);
        } else {
            hub_send_btstack_cmd_to(inst, "connect_host\n");
        }
        if (out && outlen) snprintf(out, outlen, "Bluetooth host not connected; initiating connection");
        return -1;
    }

    /* With a host address, the TARGET line goes in the same write as the key: the key reaches
     * that host, and no other writer's line can come between the two */
    char buf[1024];
    int len;
    if (bdaddr && hub_valid_bdaddr(bdaddr)) len = snprintf(buf, sizeof(buf), "TARGET %s\nKEY %s\n", bdaddr, script);
    else len = snprintf(buf, sizeof(buf), "KEY %s\n", script);
    if (len > 0 && len < (int)sizeof(buf)) write(fd, buf, (size_t)len);
    close(fd);

    if (gap_ms > 0) usleep((useconds_t)gap_ms * 1000);
    if (out && outlen) snprintf(out, outlen, "Sent key %s", script);
    return 0;
}

int config_store_get_settings(struct hub_settings *settings) {
    if (!settings) return -1;
    settings->dry_run = 0;
    strncpy(settings->hub_name, "Harmony Hub", sizeof(settings->hub_name) - 1);
    settings->hub_name[sizeof(settings->hub_name) - 1] = '\0';
    settings->ntp_server[0] = '\0';
    strncpy(settings->timezone, "UTC", sizeof(settings->timezone) - 1);
    strncpy(settings->led_mode, HUB_LED_DEFAULT_MODE, sizeof(settings->led_mode) - 1);
    settings->led_ack = 0;
    settings->led_night_enabled = 0;
    snprintf(settings->led_night_start, sizeof(settings->led_night_start), "22:00");
    snprintf(settings->led_night_end, sizeof(settings->led_night_end), "07:00");
    settings->mdns_enabled = 1;
    settings->legacy_enabled = 0;
    settings->update_repo[0] = '\0';
    settings->auto_update_check = 1;
    settings->custom_icon_max_bytes = 0;
    settings->custom_icon_max_count = 0;
    settings->custom_icon_max_total_bytes = 0;

    const char *settings_path = HARMONY_SETTINGS_FILE;
    char *raw = read_file_text(settings_path, 64 * 1024);
    if (!raw) return 0;
    cJSON *root = cJSON_Parse(raw);
    free(raw);
    if (!root) return 0;

    /* dry_run is runtime-only; never loaded from disk so it always reverts on reboot */
    settings->dry_run = 0;

    cJSON *item = cJSON_GetObjectItemCaseSensitive(root, "hub_name");
    if (item && cJSON_IsString(item) && item->valuestring && item->valuestring[0]) {
        utf8_copy(settings->hub_name, sizeof(settings->hub_name), item->valuestring);
    }

    item = cJSON_GetObjectItemCaseSensitive(root, "ntp_server");
    if (item && cJSON_IsString(item) && item->valuestring) {
        strncpy(settings->ntp_server, item->valuestring, sizeof(settings->ntp_server) - 1);
        settings->ntp_server[sizeof(settings->ntp_server) - 1] = '\0';
    }

    item = cJSON_GetObjectItemCaseSensitive(root, "timezone");
    if (item && cJSON_IsString(item) && item->valuestring) {
        strncpy(settings->timezone, item->valuestring, sizeof(settings->timezone) - 1);
        settings->timezone[sizeof(settings->timezone) - 1] = '\0';
    }

    item = cJSON_GetObjectItemCaseSensitive(root, "led_mode");
    if (item && cJSON_IsString(item) && item->valuestring) {
        strncpy(settings->led_mode, item->valuestring, sizeof(settings->led_mode) - 1);
        settings->led_mode[sizeof(settings->led_mode) - 1] = '\0';
    }
    item = cJSON_GetObjectItemCaseSensitive(root, "led_ack");
    if (item) {
        if (cJSON_IsBool(item)) settings->led_ack = cJSON_IsTrue(item) ? 1 : 0;
        else if (cJSON_IsNumber(item)) settings->led_ack = item->valueint ? 1 : 0;
    }
    item = cJSON_GetObjectItemCaseSensitive(root, "led_night_enabled");
    if (cJSON_IsBool(item)) settings->led_night_enabled = cJSON_IsTrue(item) ? 1 : 0;
    /* a time that is not HH:MM keeps the default */
    item = cJSON_GetObjectItemCaseSensitive(root, "led_night_start");
    if (cJSON_IsString(item) && hub_led_hhmm(item->valuestring) >= 0)
        snprintf(settings->led_night_start, sizeof(settings->led_night_start), "%s", item->valuestring);
    item = cJSON_GetObjectItemCaseSensitive(root, "led_night_end");
    if (cJSON_IsString(item) && hub_led_hhmm(item->valuestring) >= 0)
        snprintf(settings->led_night_end, sizeof(settings->led_night_end), "%s", item->valuestring);
    item = cJSON_GetObjectItemCaseSensitive(root, "mdns_enabled");
    if (item) {
        if (cJSON_IsBool(item)) settings->mdns_enabled = cJSON_IsTrue(item) ? 1 : 0;
        else if (cJSON_IsNumber(item)) settings->mdns_enabled = item->valueint ? 1 : 0;
    }
    item = cJSON_GetObjectItemCaseSensitive(root, "legacy_enabled");
    if (item) {
        if (cJSON_IsBool(item)) settings->legacy_enabled = cJSON_IsTrue(item) ? 1 : 0;
        else if (cJSON_IsNumber(item)) settings->legacy_enabled = item->valueint ? 1 : 0;
    }
    item = cJSON_GetObjectItemCaseSensitive(root, "auto_update_check");
    if (item) {
        if (cJSON_IsBool(item)) settings->auto_update_check = cJSON_IsTrue(item) ? 1 : 0;
        else if (cJSON_IsNumber(item)) settings->auto_update_check = item->valueint ? 1 : 0;
    }
    item = cJSON_GetObjectItemCaseSensitive(root, "update_repo");
    if (item && cJSON_IsString(item) && ota_source_url_ok(item->valuestring)) {
        snprintf(settings->update_repo, sizeof(settings->update_repo), "%s", item->valuestring);
        /* a settings.json from a backup or an import did not pass the API's normalisation */
        ota_source_normalize(settings->update_repo);
        if (!ota_source_url_ok(settings->update_repo)) settings->update_repo[0] = '\0';
    }
    item = cJSON_GetObjectItemCaseSensitive(root, "custom_icon_max_bytes");
    if (item && cJSON_IsNumber(item) && item->valueint > 0) {
        settings->custom_icon_max_bytes = item->valueint;
    }
    item = cJSON_GetObjectItemCaseSensitive(root, "custom_icon_max_count");
    if (item && cJSON_IsNumber(item) && item->valueint > 0) {
        settings->custom_icon_max_count = item->valueint;
    }
    item = cJSON_GetObjectItemCaseSensitive(root, "custom_icon_max_total_bytes");
    if (item && cJSON_IsNumber(item) && item->valueint > 0) {
        settings->custom_icon_max_total_bytes = item->valueint;
    }

    cJSON_Delete(root);
    return 0;
}

static pthread_mutex_t g_settings_lock = PTHREAD_MUTEX_INITIALIZER;

void config_store_settings_lock(void) { pthread_mutex_lock(&g_settings_lock); }
void config_store_settings_unlock(void) { pthread_mutex_unlock(&g_settings_lock); }

int config_store_save_settings(const struct hub_settings *settings) {
    if (!settings) return -1;
    cJSON *root = cJSON_CreateObject();
    if (!root) return -1;

    /* dry_run is runtime-only; never persist dry_run=true to disk so it always reverts on reboot */
    cJSON_AddBoolToObject(root, "dry_run", 0);
    cJSON_AddStringToObject(root, "hub_name", settings->hub_name[0] ? settings->hub_name : "Harmony Hub");
    cJSON_AddStringToObject(root, "ntp_server", settings->ntp_server);
    cJSON_AddStringToObject(root, "timezone", settings->timezone[0] ? settings->timezone : "UTC");
    cJSON_AddStringToObject(root, "led_mode", settings->led_mode[0] ? settings->led_mode : HUB_LED_DEFAULT_MODE);
    cJSON_AddBoolToObject(root, "led_ack", settings->led_ack ? 1 : 0);
    cJSON_AddBoolToObject(root, "led_night_enabled", settings->led_night_enabled ? 1 : 0);
    cJSON_AddStringToObject(root, "led_night_start", settings->led_night_start[0] ? settings->led_night_start : "22:00");
    cJSON_AddStringToObject(root, "led_night_end", settings->led_night_end[0] ? settings->led_night_end : "07:00");
    cJSON_AddBoolToObject(root, "mdns_enabled", settings->mdns_enabled ? 1 : 0);
    cJSON_AddBoolToObject(root, "legacy_enabled", settings->legacy_enabled ? 1 : 0);
    cJSON_AddStringToObject(root, "update_repo", settings->update_repo);
    cJSON_AddBoolToObject(root, "auto_update_check", settings->auto_update_check ? 1 : 0);
    if (settings->custom_icon_max_bytes > 0) {
        cJSON_AddNumberToObject(root, "custom_icon_max_bytes", settings->custom_icon_max_bytes);
    }
    if (settings->custom_icon_max_count > 0) {
        cJSON_AddNumberToObject(root, "custom_icon_max_count", settings->custom_icon_max_count);
    }
    if (settings->custom_icon_max_total_bytes > 0) {
        cJSON_AddNumberToObject(root, "custom_icon_max_total_bytes", settings->custom_icon_max_total_bytes);
    }

    char *out = cJSON_Print(root);
    cJSON_Delete(root);
    if (!out) return -1;

    int rc = write_file_atomic(HARMONY_SETTINGS_FILE, out);
    free(out);
    if (rc == 0) state_watch_notify_config_changed("settings");
    return rc;
}

cJSON *config_store_get_mqtt_json(void) {
    char *raw = read_file_text(HARMONY_MQTT_FILE, 64 * 1024);
    if (!raw) return NULL;
    cJSON *root = cJSON_Parse(raw);
    free(raw);
    return root;
}

int config_store_save_mqtt_json(cJSON *mqtt_json) {
    if (!mqtt_json) return -1;
    char *out_json = cJSON_Print(mqtt_json);
    if (!out_json) return -1;
    int rc = write_file_atomic(HARMONY_MQTT_FILE, out_json);
    free(out_json);
    return rc;
}

/* ---- "verify" of a sequence about to be saved --------------------------------------------- */

static const char *step_text(const cJSON *o, const char *k) {
    const char *s = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(o, k));
    return s ? s : "";
}

/* The device as a save leaves it, for its state source and its inputs: each field from own (the
 * save's), else from dev (the stored one). References: valid as long as both */
static cJSON *device_after_save(const cJSON *dev, const cJSON *own) {
    static const char *const fields[] = {"type", "stateSource", "stateProbe", "bdaddr", "btHost", "plugin",
                                         "netHost", "netPort", "inputs", "ha", "commands"};
    cJSON *out = cJSON_CreateObject();
    for (size_t i = 0; out && i < sizeof(fields) / sizeof(fields[0]); i++) {
        cJSON *f = cJSON_GetObjectItemCaseSensitive(own, fields[i]);
        if (!f) f = cJSON_GetObjectItemCaseSensitive(dev, fields[i]);
        if (f) cJSON_AddItemReferenceToObject(out, fields[i], f);
    }
    return out;
}

/* Why the device's state can never show the condition of a verified step, NULL when it can */
static const char *verify_problem(const cJSON *dev, const cJSON *step) {
    const char *input = "";
    int cond = step_verify_of(cJSON_GetObjectItemCaseSensitive(step, "verify"), &input);
    int src = device_state_source(dev, NULL, NULL, 0);
    if (src == STATE_SRC_ASSUMED) return "complete cannot be verified: the device has no state source";
    if (cond == STEP_VERIFY_LINK && src != STATE_SRC_BT_LINK)
        return "verify.condition link_up needs a device whose state source is bt_link";
    if (cond != STEP_VERIFY_INPUT) return NULL;
    if (src != STATE_SRC_PLUGIN && src != STATE_SRC_HA)
        return "verify.condition input needs a state source that reports the input (plugin, ha)";
    const char *name = device_inputs_find(dev, input);
    if (!name || strcmp(name, input) != 0) return "verify.condition names an input the device does not have";
    /* an input the step's own command does not select would never show */
    const cJSON *e;
    int other = 0;
    cJSON_ArrayForEach(e, cJSON_GetObjectItemCaseSensitive(dev, "inputs")) {
        if (strcasecmp(step_text(e, "command"), step_text(step, "command")) != 0) continue;
        if (strcmp(step_text(e, "name"), input) == 0) return NULL;
        other = 1;
    }
    return other ? "verify.condition names another input than the command selects" : NULL;
}

int config_steps_verify_check(const cJSON *steps, const char *own_device, const cJSON *own, const char *seq, char *why,
                              size_t why_len) {
    cfg_snap_t *snap = NULL;
    const cJSON *root = config_store_devices_acquire(&snap);
    const cJSON *st;
    int i = -1, rc = 0;
    cJSON_ArrayForEach(st, steps) {
        i++;
        if (!cJSON_IsObject(st) || step_complete_of(st) != STEP_COMPLETE_VERIFIED) continue;
        const cJSON *j = cJSON_GetObjectItemCaseSensitive(st, "deviceId");
        char id[32] = "";
        if (own_device) snprintf(id, sizeof(id), "%s", own_device);
        else if (cJSON_IsNumber(j)) json_number_text(j, id, sizeof(id));
        else snprintf(id, sizeof(id), "%s", step_text(st, "deviceId"));
        const cJSON *dev = root && id[0] ? find_device_node(root, id) : NULL;
        cJSON *after = dev || own ? device_after_save(dev, own) : NULL;
        const char *problem = after ? verify_problem(after, st) : NULL;
        cJSON_Delete(after);
        if (!problem) continue;
        snprintf(why, why_len, "%s[%d]: %s", seq, i, problem);
        rc = -1;
        break;
    }
    config_store_release(&snap);
    return rc;
}
