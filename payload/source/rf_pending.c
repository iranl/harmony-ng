#define _GNU_SOURCE
#include "rf_pending.h"
#include "rf_keymap.h"
#include "rf_state.h"
#include "atomic_file.h"
#include "cJSON.h"
#include "utf8_cut.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define FLAG_FILE "/data/harmony/rf_sync_pending.flag"
#define DETAILS_FILE "/data/harmony/rf_sync_pending_details.json"
#define PUSHED_FILE "/data/harmony/rf_pushed.json"
#define PUSHED_FORMAT 1 /* raise it when a hash is made another way: the old file is then not used */
#define CONFIG_MAX_BYTES 1000000 /* as config_push_once() */
#define NAME_MAX_BYTES 64

/* A snapshot, also the format of PUSHED_FILE:
 * {"format":1, "devices":{"<id>":{"name","hash","ha"}}, "activities":{"<id>":{"name","hash"}},
 *  "slots":{"<n>":{"buttons":"<hash>","settings":{"brightness":"2",...}}}}
 * In PUSHED_FILE a part no push has delivered yet is missing. */
static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER; /* the four below; held for no big file */
static cJSON *s_pushed;       /* what the remotes have */
static char *s_pushed_text;   /* s_pushed as last written */
static bool s_pushed_loaded;
static cJSON *s_sending;      /* the files as the running push found them */

/* s_now and s_now_id. Taken before s_lock, and held while a big devices.json is read: so the thread
 * that takes the remotes' frames never waits for it (rf_pending_settings_sent()). */
static pthread_mutex_t s_files_lock = PTHREAD_MUTEX_INITIALIZER;
static cJSON *s_now;          /* the files as they are, each read again when it changed */

#define FILES_COUNT (2 + 2 * MAX_PAIRED_REMOTES)
typedef struct {
    struct { int64_t ino, size, sec, nsec; } f[FILES_COUNT]; /* no padding: compared as bytes */
} files_id_t;
static files_id_t s_now_id;

/* Settings the push sends, by their name in remote_slot<N>_config.json, with the value a file
 * without them stands for. Not remoteMode: the frame always has 0 for it. */
static const struct { const char *key, *def; } k_settings[] = {
    { "brightness", "2" }, { "timeout", "10" }, { "touchEnabled", "1" }, { "touchSensitivity", "2" },
    { "gyroEnabled", "1" }, { "navToggleKey", "139" }, { "navToggleMode", "1" }, { "confirmActivity", "1" },
    { "btnBacklight", "2" }, { "nightStart", "22" }, { "nightEnd", "7" }, { "usbEth", "0" },
    { "noScreen", "0" }, { "capButtonsEnabled", "1" }, { "powerDebug", "0" }, { "language", "en" },
    { "theme", "" }, { "layout", "" }, { "fontSize", "normal" }, { "numpadEnabled", "1" },
    { "keyAckEnabled", "0" },
};
#define SETTINGS_COUNT (sizeof(k_settings) / sizeof(k_settings[0]))

/* Fields of a device only the Hub uses: no push carries them */
static const char *const k_hub_only[] = {
    "netHost", "netPort", "netTls", "netTlsVerify", "netTimeoutMs", "tcpCloseDelayMs",
    "httpHeaders", "httpAuthType", "httpUser", "httpPassword", "httpToken", "stateSource", "stateProbe",
    "btAutoReconnect", "btReconnectDurationSec", "btReconnectDelaySec", "inputs", "inputSwitching",
    "linkedDevices", NULL
};

static const cJSON *get(const cJSON *obj, const char *key) {
    return cJSON_GetObjectItemCaseSensitive(obj, key);
}

/* ---- Hashes ---- */

static uint64_t hash_bytes(uint64_t h, const void *data, size_t len) {
    const unsigned char *p = data;
    for (size_t i = 0; i < len; i++) h = (h ^ p[i]) * 1099511628211ULL; /* FNV-1a */
    return h;
}

static uint64_t hash_text(const char *s) {
    return hash_bytes(14695981039346656037ULL, s, strlen(s));
}

/* Two texts of the same JSON value have one hash: the order of an object's members does not count */
static uint64_t hash_json(const cJSON *j, const char *const *skip) {
    uint64_t h = hash_text(cJSON_IsArray(j) ? "[" : cJSON_IsObject(j) ? "{" : cJSON_IsString(j) ? "\"" : "");
    if (cJSON_IsString(j)) return hash_bytes(h, j->valuestring, strlen(j->valuestring));
    const cJSON *it = NULL;
    if (cJSON_IsArray(j)) {
        cJSON_ArrayForEach(it, j) {
            uint64_t v = hash_json(it, NULL);
            h = hash_bytes(h, &v, sizeof(v));
        }
    } else if (cJSON_IsObject(j)) {
        cJSON_ArrayForEach(it, j) {
            int skipped = 0;
            for (int i = 0; skip && skip[i] && !skipped; i++) skipped = strcmp(skip[i], it->string) == 0;
            if (skipped) continue;
            uint64_t v = hash_json(it, NULL);
            h += hash_bytes(hash_text(it->string), &v, sizeof(v));
        }
    } else {
        /* the bytes, not a text: raw IR codes are many numbers, and the keys wait meanwhile */
        const int type = j ? j->type & 0xFF : 0;
        const double num = cJSON_IsNumber(j) ? j->valuedouble : 0.0;
        h = hash_bytes(hash_bytes(h, &type, sizeof(type)), &num, sizeof(num));
    }
    return h;
}

static void add_hash(cJSON *to, const char *key, uint64_t h) {
    char hex[17];
    snprintf(hex, sizeof(hex), "%016llx", (unsigned long long)h);
    cJSON_AddStringToObject(to, key, hex);
}

/* ---- The files ---- */

/* File <i> of a snapshot: the devices, the activities, then the buttons and settings per slot */
static void file_path(int i, char *out, size_t len) {
    if (i < 2) snprintf(out, len, "/data/harmony/config/%s.json", i ? "activities" : "devices");
    else snprintf(out, len, "/data/harmony/remote_slot%d_%s.json", i / 2, i % 2 ? "config" : "map");
}

/* Every writer replaces its file by a rename, so a saved file has another inode or time */
static files_id_t files_id(void) {
    files_id_t id;
    memset(&id, 0, sizeof(id));
    for (int i = 0; i < FILES_COUNT; i++) {
        char path[64];
        struct stat st;
        file_path(i, path, sizeof(path));
        if (stat(path, &st) != 0) continue;
        id.f[i].ino = st.st_ino;
        id.f[i].size = st.st_size;
        id.f[i].sec = st.st_mtim.tv_sec;
        id.f[i].nsec = st.st_mtim.tv_nsec;
    }
    return id;
}

/* NULL: no file (*missing set), or one that cannot be read */
static cJSON *read_json(const char *path, bool *missing) {
    FILE *f = fopen(path, "r");
    if (missing) *missing = !f;
    if (!f) return NULL;
    cJSON *j = NULL;
    long sz = fseek(f, 0, SEEK_END) == 0 ? ftell(f) : -1;
    if (sz > 0 && sz < CONFIG_MAX_BYTES && fseek(f, 0, SEEK_SET) == 0) {
        char *buf = malloc((size_t)sz + 1);
        if (buf) {
            buf[fread(buf, 1, (size_t)sz, f)] = '\0';
            j = cJSON_Parse(buf);
            free(buf);
        }
    }
    fclose(f);
    return j;
}

/* snap[group] becomes the devices or activities of root, by id */
static void set_things(cJSON *snap, int file, const char *group, const cJSON *root) {
    cJSON_DeleteItemFromObjectCaseSensitive(snap, group);
    cJSON *out = cJSON_AddObjectToObject(snap, group);
    const cJSON *it = NULL, *things = cJSON_IsArray(root) ? root : get(root, group);
    cJSON_ArrayForEach(it, things) {
        const cJSON *jid = get(it, "id");
        const char *name = cJSON_GetStringValue(get(it, "name"));
        char id[32] = "";
        if (cJSON_IsNumber(jid)) snprintf(id, sizeof(id), "%d", jid->valueint);
        else if (cJSON_IsString(jid)) snprintf(id, sizeof(id), "%s", jid->valuestring);
        /* the activity "-1" is Power Off, which no push carries */
        if (!id[0] || !name || strcmp(id, "-1") == 0 || get(out, id)) continue;
        bool ha = file == 0 && rf_is_ha_device(it);
        if (ha && cJSON_IsFalse(get(get(it, "ha"), "exported"))) continue; /* as rf_push_devices() */
        cJSON *e = cJSON_AddObjectToObject(out, id);
        char cut[NAME_MAX_BYTES + 1];
        utf8_copy(cut, sizeof(cut), name);
        cJSON_AddStringToObject(e, "name", cut);
        add_hash(e, "hash", hash_json(it, file == 0 ? k_hub_only : NULL));
        if (ha) cJSON_AddBoolToObject(e, "ha", 1);
    }
}

/* False when the file is there and cannot be read. The devices are those the keys use: with the raw
 * IR codes they are too big to have in memory twice. */
static bool read_devices(cJSON *snap, int64_t size) {
    char path[64];
    file_path(0, path, sizeof(path));
    if (size >= CONFIG_MAX_BYTES) return false;
    const bool missing = access(path, F_OK) != 0; /* the keys then go on with the last ones */
    rf_devices_cache_lock();
    const cJSON *root = missing ? NULL : rf_get_devices_cache();
    bool ok = root || missing;
    if (ok) set_things(snap, 0, "devices", root);
    rf_devices_cache_unlock();
    return ok;
}

static bool read_activities(cJSON *snap) {
    char path[64];
    bool missing;
    file_path(1, path, sizeof(path));
    cJSON *root = read_json(path, &missing);
    bool ok = root || missing;
    if (ok) set_things(snap, 1, "activities", root);
    cJSON_Delete(root);
    return ok;
}

static cJSON *read_settings(int slot) {
    char path[64];
    file_path(2 * slot + 1, path, sizeof(path));
    cJSON *root = read_json(path, NULL);
    cJSON *out = cJSON_CreateObject();
    for (size_t i = 0; i < SETTINGS_COUNT; i++) {
        const cJSON *v = get(root, k_settings[i].key);
        char num[16];
        const char *text = k_settings[i].def;
        if (cJSON_IsString(v)) {
            text = v->valuestring;
        } else if (cJSON_IsBool(v) || cJSON_IsNumber(v)) {
            snprintf(num, sizeof(num), "%d", cJSON_IsNumber(v) ? v->valueint : cJSON_IsTrue(v) ? 1 : 0);
            text = num;
        }
        cJSON_AddStringToObject(out, k_settings[i].key, text);
    }
    cJSON_Delete(root);
    return out;
}

static void read_slot(cJSON *slots, int slot) {
    char key[4], path[64];
    snprintf(key, sizeof(key), "%d", slot);
    cJSON_DeleteItemFromObjectCaseSensitive(slots, key);
    cJSON *s = cJSON_AddObjectToObject(slots, key);
    file_path(2 * slot, path, sizeof(path));
    cJSON *map = read_json(path, NULL);
    add_hash(s, "buttons", hash_json(map, NULL));
    cJSON_Delete(map);
    cJSON_AddItemToObject(s, "settings", read_settings(slot));
}

/* The files as they are now, NULL when the devices or activities cannot be read. The caller holds
 * s_files_lock. */
static const cJSON *files_now(void) {
    files_id_t id = files_id(); /* before the reads: a file saved meanwhile is read again next time */
    const bool all = !s_now;
    if (all) {
        s_now = cJSON_CreateObject();
        cJSON_AddNumberToObject(s_now, "format", PUSHED_FORMAT);
        cJSON_AddObjectToObject(s_now, "slots");
    }
    bool changed[FILES_COUNT];
    for (int i = 0; i < FILES_COUNT; i++) changed[i] = all || memcmp(&id.f[i], &s_now_id.f[i], sizeof(id.f[i])) != 0;
    s_now_id = id;
    if ((changed[0] && !read_devices(s_now, id.f[0].size)) || (changed[1] && !read_activities(s_now))) {
        cJSON_Delete(s_now);
        s_now = NULL;
        return NULL;
    }
    for (int slot = 1; slot <= MAX_PAIRED_REMOTES; slot++) {
        if (changed[2 * slot] || changed[2 * slot + 1])
            read_slot(cJSON_GetObjectItemCaseSensitive(s_now, "slots"), slot);
    }
    return s_now;
}

/* ---- What the remotes have (under s_lock) ---- */

static void load_pushed(void) {
    if (s_pushed_loaded) return;
    s_pushed_loaded = true;
    s_pushed = read_json(PUSHED_FILE, NULL);
    const cJSON *format = get(s_pushed, "format");
    if (!cJSON_IsNumber(format) || format->valueint != PUSHED_FORMAT) {
        cJSON_Delete(s_pushed);
        s_pushed = NULL;
    }
    s_pushed_text = s_pushed ? cJSON_PrintUnformatted(s_pushed) : NULL;
}

/* Written only when it changed. A full flash loses it at the next start of hub_rf, not now. */
static void save_pushed(void) {
    char *text = cJSON_PrintUnformatted(s_pushed);
    if (!text || (s_pushed_text && strcmp(text, s_pushed_text) == 0)) {
        free(text);
        return;
    }
    if (atomic_file_write_str(PUSHED_FILE, text) != 0) {
        fprintf(stderr, "[-] Could not save %s (flash full?)\n", PUSHED_FILE);
        free(text);
        return;
    }
    free(s_pushed_text);
    s_pushed_text = text;
}

/* to[key] becomes a copy of from[key] */
static void copy_member(cJSON *to, const cJSON *from, const char *key) {
    const cJSON *v = get(from, key);
    if (!to || !v) return;
    cJSON *copy = cJSON_Duplicate(v, 1);
    /* replaced in its place: save_pushed() compares texts */
    if (!get(to, key)) cJSON_AddItemToObject(to, key, copy);
    else if (copy) cJSON_ReplaceItemInObjectCaseSensitive(to, key, copy);
}

/* ---- What differs ---- */

static bool takes_push(int slot) {
    const paired_remote_t *r = &g_paired_remotes[slot - 1];
    return r->active && !is_companion_slot((uint8_t)slot) && r->model != REMOTE_MODEL_USB_DONGLE &&
           r->equad_id != RF_EQUAD_USB_DONGLE;
}

static cJSON *add_change(cJSON *list, const char *kind, const char *action) {
    cJSON *c = cJSON_CreateObject();
    cJSON_AddStringToObject(c, "kind", kind);
    cJSON_AddStringToObject(c, "action", action);
    cJSON_AddItemToArray(list, c);
    return c;
}

static void diff_things(cJSON *list, const cJSON *had, const cJSON *now, bool ha, const char *kind) {
    for (int pass = 0; pass < 2; pass++) { /* what is there now, then what is gone */
        const cJSON *it = NULL, *group = pass ? had : now, *against = pass ? now : had;
        cJSON_ArrayForEach(it, group) {
            const cJSON *other = get(against, it->string);
            if (cJSON_IsTrue(get(it, "ha")) != ha || (pass && other)) continue;
            if (other && cJSON_Compare(get(it, "hash"), get(other, "hash"), 1)) continue;
            cJSON *c = add_change(list, kind, pass ? "removed" : other ? "changed" : "added");
            cJSON_AddStringToObject(c, "id", it->string);
            copy_member(c, it, "name");
        }
    }
}

static void diff_slot(cJSON *list, int slot, const cJSON *had, const cJSON *now) {
    if (!had) return; /* its remote had no push yet: it gets everything by itself */
    if (!cJSON_Compare(get(had, "buttons"), get(now, "buttons"), 1))
        cJSON_AddNumberToObject(add_change(list, "remote_buttons", "changed"), "slot", slot);
    cJSON *fields = cJSON_CreateArray();
    const cJSON *v = NULL;
    cJSON_ArrayForEach(v, get(now, "settings")) {
        if (!cJSON_Compare(v, get(get(had, "settings"), v->string), 1))
            cJSON_AddItemToArray(fields, cJSON_CreateString(v->string));
    }
    if (cJSON_GetArraySize(fields) == 0) {
        cJSON_Delete(fields);
        return;
    }
    cJSON *c = add_change(list, "remote_settings", "changed");
    cJSON_AddNumberToObject(c, "slot", slot);
    cJSON_AddItemToObject(c, "fields", fields);
}

/* The changes the paired remotes do not have, the Home Assistant devices last (a catalog can bring
 * many); NULL while that is not known. now: files_now(). */
static cJSON *diff_pushed(const cJSON *now) {
    if (!now || !get(s_pushed, "devices")) return NULL;
    bool any = false, any_ha = false;
    for (int slot = 1; slot <= MAX_PAIRED_REMOTES; slot++) {
        if (!takes_push(slot)) continue;
        any = true;
        if (g_remote_versions[slot - 1].caps & RF_CAP_HA_DEVICES) any_ha = true;
    }
    cJSON *list = cJSON_CreateArray();
    if (!any) return list;
    diff_things(list, get(s_pushed, "devices"), get(now, "devices"), false, "device");
    diff_things(list, get(s_pushed, "activities"), get(now, "activities"), false, "activity");
    for (int slot = 1; slot <= MAX_PAIRED_REMOTES; slot++) {
        char key[4];
        snprintf(key, sizeof(key), "%d", slot);
        if (takes_push(slot)) diff_slot(list, slot, get(get(s_pushed, "slots"), key), get(get(now, "slots"), key));
    }
    if (any_ha) diff_things(list, get(s_pushed, "devices"), get(now, "devices"), true, "ha_device");
    return list;
}

/* The same for the present files. The caller holds s_files_lock. */
static cJSON *changes_left(void) {
    const cJSON *now = files_now();
    pthread_mutex_lock(&s_lock);
    load_pushed();
    cJSON *list = diff_pushed(now);
    pthread_mutex_unlock(&s_lock);
    return list;
}

/* ---- The notice ---- */

/* The notice for the changes that are left, as hub_daemon writes it: for one slot when they all are
 * that remote's, for the remotes with Home Assistant devices when they all are such devices */
static void write_notice(const cJSON *left) {
    int slot = -1;
    bool ha_only = true;
    const cJSON *c = NULL;
    cJSON_ArrayForEach(c, left) {
        const cJSON *js = get(c, "slot");
        int s = cJSON_IsNumber(js) ? js->valueint : 0;
        slot = slot == -1 || slot == s ? s : 0;
        if (strcmp(cJSON_GetStringValue(get(c, "kind")), "ha_device") != 0) ha_only = false;
    }
    char details[256], ts[32];
    if (slot > 0)
        snprintf(details, sizeof(details),
                 "{\"slot\":%d,\"diff\":\"Remote Slot %d buttons or settings updated. Push settings to sync.\"}\n", slot, slot);
    else
        snprintf(details, sizeof(details), "{\"slot\":0,%s\"diff\":\"%s updated. Push settings to sync remotes.\"}\n",
                 ha_only ? "\"ha_only\":true," : "", ha_only ? "Home Assistant devices" : "Devices and activities");
    snprintf(ts, sizeof(ts), "%ld\n", (long)time(NULL));
    if (atomic_file_write_str(DETAILS_FILE, details) != 0 || atomic_file_write_str(FLAG_FILE, ts) != 0)
        fprintf(stderr, "[-] Could not keep the notice of a pending push (flash full?)\n");
}

/* A writer saves its file first and its notice after. So when no file changed between the
 * comparison and the end of this function, a notice removed here was not a newer change's. The
 * caller holds s_files_lock. */
static void settle(void) {
    bool notice = access(FLAG_FILE, F_OK) == 0;
    for (int i = 0; i < 5; i++) {
        cJSON *left = changes_left();
        files_id_t compared = s_now_id;
        if (cJSON_GetArraySize(left) == 0) {
            unlink(FLAG_FILE);
            unlink(DETAILS_FILE);
        } else if (notice) {
            write_notice(left);
        }
        cJSON_Delete(left);
        files_id_t after = files_id();
        if (memcmp(&compared, &after, sizeof(after)) == 0) break;
        notice = true;
    }
}

/* ---- Calls from hub_rf ---- */

void rf_pending_start(void) {
    pthread_mutex_lock(&s_files_lock);
    pthread_mutex_lock(&s_lock); /* the remotes' frames are not read yet: none waits */
    load_pushed();
    const cJSON *now = s_pushed ? NULL : files_now();
    if (now && access(FLAG_FILE, F_OK) != 0) {
        s_pushed = cJSON_Duplicate(now, 1);
        save_pushed();
    }
    pthread_mutex_unlock(&s_lock);
    pthread_mutex_unlock(&s_files_lock);
}

void rf_pending_push_begin(void) {
    pthread_mutex_lock(&s_files_lock);
    const cJSON *now = files_now();
    pthread_mutex_lock(&s_lock);
    cJSON_Delete(s_sending);
    s_sending = cJSON_Duplicate(now, 1);
    pthread_mutex_unlock(&s_lock);
    pthread_mutex_unlock(&s_files_lock);
}

void rf_pending_push_end(uint32_t reached, bool complete) {
    pthread_mutex_lock(&s_lock);
    load_pushed();
    if (s_sending) {
        if (!s_pushed) {
            s_pushed = cJSON_CreateObject();
            copy_member(s_pushed, s_sending, "format");
            cJSON_AddObjectToObject(s_pushed, "slots");
        }
        if (complete) {
            copy_member(s_pushed, s_sending, "devices");
            copy_member(s_pushed, s_sending, "activities");
        }
        cJSON *slots = cJSON_GetObjectItemCaseSensitive(s_pushed, "slots");
        for (int slot = 1; slot <= MAX_PAIRED_REMOTES; slot++) {
            char key[4];
            snprintf(key, sizeof(key), "%d", slot);
            if (reached & (1u << slot)) copy_member(slots, get(s_sending, "slots"), key);
        }
        save_pushed();
        cJSON_Delete(s_sending);
        s_sending = NULL;
    }
    pthread_mutex_unlock(&s_lock);
    if (complete) rf_pending_settle();
}

void rf_pending_settings_sent(uint8_t slot) {
    char key[4];
    snprintf(key, sizeof(key), "%u", (unsigned)slot);
    cJSON *now = cJSON_CreateObject();
    cJSON_AddItemToObject(now, "settings", read_settings(slot));
    pthread_mutex_lock(&s_lock);
    load_pushed();
    cJSON *had = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(s_pushed, "slots"), key);
    /* the running push ends with these, not with those it found when it began */
    copy_member(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(s_sending, "slots"), key), now, "settings");
    if (had) {
        copy_member(had, now, "settings");
        save_pushed();
    }
    pthread_mutex_unlock(&s_lock);
    cJSON_Delete(now);
}

void rf_pending_settle(void) {
    pthread_mutex_lock(&s_files_lock);
    settle();
    pthread_mutex_unlock(&s_files_lock);
}

int rf_pending_changes_json(char *out, size_t len, int *omitted) {
    pthread_mutex_lock(&s_files_lock);
    cJSON *list = changes_left();
    pthread_mutex_unlock(&s_files_lock);
    *omitted = 0;
    if (!list || len < 3) {
        cJSON_Delete(list);
        return -1;
    }
    int listed = 0;
    size_t used = 1;
    out[0] = '[';
    const cJSON *c = NULL;
    cJSON_ArrayForEach(c, list) {
        char *text = *omitted ? NULL : cJSON_PrintUnformatted(c); /* the first ones, none skipped between */
        size_t n = text ? strlen(text) : 0;
        if (text && listed < RF_PENDING_LIST_MAX && used + n + 3 <= len) {
            if (listed++) out[used++] = ',';
            memcpy(out + used, text, n);
            used += n;
        } else {
            (*omitted)++;
        }
        cJSON_free(text);
    }
    memcpy(out + used, "]", 2);
    int total = cJSON_GetArraySize(list);
    cJSON_Delete(list);
    return total;
}
