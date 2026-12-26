#define _GNU_SOURCE
#include "json_number.h"
#include "rf_keymap.h"
#include "rf_button_list.h"
#include "hub_key_channel.h"
#include "hub_log.h"
#include "key_disambig.h"
#include "remote_slots.h"
#include "hw_action.h" /* HW_HOLD_MAX_MS */
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <errno.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <fcntl.h>
#include <poll.h>

static cJSON *g_remote_map_cache[MAX_PAIRED_REMOTES];
pthread_mutex_t g_map_lock = PTHREAD_MUTEX_INITIALIZER;

static cJSON *g_rf_devices_cache = NULL;
static pthread_mutex_t g_rf_devices_lock = PTHREAD_MUTEX_INITIALIZER;

static cJSON *g_rf_activities_cache = NULL;
static pthread_mutex_t g_rf_activities_lock = PTHREAD_MUTEX_INITIALIZER;

/* Key layer per slot (rf_keymap.h), under g_map_lock: the activity it was turned on in, or ""
 * when off, its name ("" for the activity's own layer) and the number of activity switches the
 * Hub had begun by then. A layer is on while that activity runs and that number stands
 * (layer_on_unlocked()): every key and every read checks both, so a switch turns the layers off
 * by itself, however short it is and whatever hub_rf was doing meanwhile. */
static char s_layer_act[MAX_PAIRED_REMOTES + 1][32];
static char s_layer_name[MAX_PAIRED_REMOTES + 1][24];
static unsigned long s_layer_switches[MAX_PAIRED_REMOTES + 1];

/* Where the layers are written for hub_btstack (remote_slots.h). Tests point it at their own file. */
const char *g_rf_layer_file = RF_LAYER_FILE;
/* hub_rf is on its way out (rf_keymap_layer_file_remove()): the file is gone and stays so */
static bool s_layer_file_closed = false;

/* Writes every slot's layer there, under g_map_lock, after each change: hub_btstack reads the
 * file at a key of its Bluetooth remote and never asks. A file that cannot be written is removed:
 * a reader with no state uses the activity's keys, one with an old state the wrong layer's. */
static void layer_file_write_unlocked(void) {
    char tmp[160];
    if (s_layer_file_closed) return;
    if (snprintf(tmp, sizeof(tmp), "%s.tmp", g_rf_layer_file) >= (int)sizeof(tmp)) return;
    FILE *f = fopen(tmp, "w");
    int ok = f != NULL;
    for (int s = 1; ok && s <= MAX_PAIRED_REMOTES; s++) {
        if (!s_layer_act[s][0]) continue;
        ok = fprintf(f, "%d %lu %s%s%s\n", s, s_layer_switches[s], s_layer_act[s],
                     s_layer_name[s][0] ? " " : "", s_layer_name[s]) > 0;
    }
    if (f && fclose(f) != 0) ok = 0;
    if (ok && rename(tmp, g_rf_layer_file) == 0) return;
    printf("[-] RF key layers: cannot write %s\n", g_rf_layer_file);
    unlink(tmp);
    unlink(g_rf_layer_file);
}

void rf_keymap_layer_file_init(void) {
    pthread_mutex_lock(&g_map_lock);
    s_layer_file_closed = false;
    layer_file_write_unlocked();
    pthread_mutex_unlock(&g_map_lock);
}

void rf_keymap_layer_file_remove(void) {
    pthread_mutex_lock(&g_map_lock);
    s_layer_file_closed = true;
    unlink(g_rf_layer_file);
    pthread_mutex_unlock(&g_map_lock);
}

/* The device command a key's press resolved to, per slot and key, under g_map_lock: the key's
 * holds and its release send that same command, whatever the layer or the activity is by
 * then (a release to another device would leave the first one's key held). A press that sent
 * no command is kept too, with "": its holds and its release send nothing, and are not looked
 * up in a layer or an activity the press did not see. */
#define HELD_KEYS_PER_SLOT 4
/* A press is over once no frame of the key came for this long: its release was lost, and a
 * hold or a release that comes later belongs to a press that was lost too. A remote sends a
 * hold at least every 300 ms. An API key (rf_keymap_api_key()) is not a radio frame: its late
 * hold repeats nothing, but its release still sends the release of the command its press
 * stored, up to HW_HOLD_MAX_MS after its last press or hold (a Bluetooth key stays held on its
 * host until that release or hub_btstack's own limit). */
#define HELD_STALE_MS 2000
/* A key name with its NUL: the API takes names up to 63 bytes (api_key_name_ok()), and a press
 * of one is held under its whole name, or its release would find nothing (28 entries, 64 bytes) */
#define KEY_NAME_MAX 64
typedef struct {
    char button[KEY_NAME_MAX];
    char dev[64];
    char cmd[64];
    char cmd_id[32];
    char tr[16];
    char plug[64];
    char value[RF_VALUE_MAX]; /* the binding's fixed value (JSON text), "" for none */
    uint64_t seen_ms; /* the key's last press or hold */
} held_key_t;
static held_key_t s_held[MAX_PAIRED_REMOTES + 1][HELD_KEYS_PER_SLOT];

void rf_binding_value(const cJSON *b, char *out, size_t len) {
    if (!out || !len) return;
    out[0] = '\0';
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(b, "value"), *by = cJSON_GetObjectItemCaseSensitive(b, "by");
    char *t = NULL;
    if (cJSON_IsNumber(v) || cJSON_IsString(v)) {
        t = cJSON_PrintUnformatted(v);
    } else if (cJSON_IsNumber(by)) {
        cJSON *o = cJSON_CreateObject();
        if (cJSON_AddNumberToObject(o, "by", by->valuedouble)) t = cJSON_PrintUnformatted(o);
        cJSON_Delete(o);
    }
    if (t && strlen(t) < len) snprintf(out, len, "%s", t);
    free(t);
}

/* The same for a body written as text: ,"value":<value> or ,"by":<number>, "" for none */
static const char *value_field(char *out, size_t len, const char *value) {
    if (value[0] == '{') snprintf(out, len, ",%.*s", (int)strlen(value) - 2, value + 1);
    else snprintf(out, len, "%s%s", value[0] ? ",\"value\":" : "", value);
    return out;
}


static int layer_slot_ok(uint8_t slot) { return slot >= 1 && slot <= MAX_PAIRED_REMOTES; }

static held_key_t *held_find_unlocked(uint8_t slot, const char *button) {
    if (!layer_slot_ok(slot) || !button || !button[0]) return NULL;
    for (int i = 0; i < HELD_KEYS_PER_SLOT; i++) {
        if (strcmp(s_held[slot][i].button, button) == 0) return &s_held[slot][i];
    }
    return NULL;
}

/* The press a hold or the release of this key belongs to, NULL when there is none or it is
 * over (then it is forgotten); a hold counts as the key's last frame */
static held_key_t *held_for_frame_unlocked(uint8_t slot, const char *button, uint64_t now_ms) {
    held_key_t *h = held_find_unlocked(slot, button);
    if (!h) return NULL;
    if (now_ms > h->seen_ms && now_ms - h->seen_ms > HELD_STALE_MS) {
        h->button[0] = '\0';
        return NULL;
    }
    h->seen_ms = now_ms;
    return h;
}

static void held_keep_unlocked(uint8_t slot, const char *button, const char *dev, const char *cmd,
                               const char *cmd_id, const char *tr, const char *plug, const char *value,
                               uint64_t now_ms) {
    if (!layer_slot_ok(slot) || !button || !button[0]) return;
    held_key_t *h = held_find_unlocked(slot, button);
    if (!h) {
        for (int i = 0; i < HELD_KEYS_PER_SLOT && !h; i++) {
            if (!s_held[slot][i].button[0]) h = &s_held[slot][i];
        }
    }
    /* full of presses whose release never came: the one with the oldest frame goes (a remote's
     * held key has a frame at least every 300 ms; an API key held by its press alone may go, and
     * its release then sends nothing) */
    if (!h) {
        h = &s_held[slot][0];
        for (int i = 1; i < HELD_KEYS_PER_SLOT; i++) {
            if (s_held[slot][i].seen_ms < h->seen_ms) h = &s_held[slot][i];
        }
    }
    snprintf(h->button, sizeof(h->button), "%s", button);
    snprintf(h->dev, sizeof(h->dev), "%s", dev ? dev : "");
    snprintf(h->cmd, sizeof(h->cmd), "%s", cmd ? cmd : "");
    snprintf(h->cmd_id, sizeof(h->cmd_id), "%s", cmd_id ? cmd_id : "");
    snprintf(h->tr, sizeof(h->tr), "%s", tr ? tr : "");
    snprintf(h->plug, sizeof(h->plug), "%s", plug ? plug : "");
    snprintf(h->value, sizeof(h->value), "%s", value ? value : "");
    h->seen_ms = now_ms;
}

/* A press that sends no command: its holds and its release send nothing */
static void held_keep_nothing(uint8_t slot, const char *button, uint64_t now_ms) {
    pthread_mutex_lock(&g_map_lock);
    held_keep_unlocked(slot, button, "", "", "", "", "", "", now_ms);
    pthread_mutex_unlock(&g_map_lock);
}

static int held_for_hold(uint8_t slot, const char *button, uint64_t now_ms) {
    pthread_mutex_lock(&g_map_lock);
    int has = held_for_frame_unlocked(slot, button, now_ms) != NULL;
    pthread_mutex_unlock(&g_map_lock);
    return has;
}

/* An API key's hold: whether a press of this key is held and not stale. A stale one is not
 * forgotten here, so the key's release still finds it (rf_keymap_api_key()). */
static int held_fresh_for_api(uint8_t slot, const char *button, uint64_t now_ms) {
    pthread_mutex_lock(&g_map_lock);
    held_key_t *h = held_find_unlocked(slot, button);
    int fresh = h && !(now_ms > h->seen_ms && now_ms - h->seen_ms > HELD_STALE_MS);
    pthread_mutex_unlock(&g_map_lock);
    return fresh;
}

/* An API key's release: the command the press stored, whatever the layer or the activity is by
 * now, and the press is forgotten. 0 when no press of this key is held. Only up to
 * HW_HOLD_MAX_MS after the key's last press or hold: by then hub_btstack has released a
 * Bluetooth key by itself, and a Bluetooth release ends whatever key is held (not this one), so
 * an older release hands back nothing. */
static int held_take_for_api(uint8_t slot, const char *button, uint64_t now_ms, rf_key_result_t *out) {
    pthread_mutex_lock(&g_map_lock);
    held_key_t *h = held_find_unlocked(slot, button);
    if (h) {
        int in_time = !(now_ms > h->seen_ms && now_ms - h->seen_ms > HW_HOLD_MAX_MS);
        if (in_time && h->dev[0] && h->cmd[0]) {
            snprintf(out->dev, sizeof(out->dev), "%s", h->dev);
            snprintf(out->cmd, sizeof(out->cmd), "%s", h->cmd);
            snprintf(out->cmd_id, sizeof(out->cmd_id), "%s", h->cmd_id);
            snprintf(out->tr, sizeof(out->tr), "%s", h->tr);
            snprintf(out->plug, sizeof(out->plug), "%s", h->plug);
            snprintf(out->value, sizeof(out->value), "%s", h->value);
        }
        h->button[0] = '\0';
    }
    pthread_mutex_unlock(&g_map_lock);
    return h != NULL;
}

static void held_drop(uint8_t slot, const char *button) {
    pthread_mutex_lock(&g_map_lock);
    held_key_t *h = held_find_unlocked(slot, button);
    if (h) h->button[0] = '\0';
    pthread_mutex_unlock(&g_map_lock);
}

/* Asks hub_daemon to start the sleep timer for the running activity (minutes 1..240), or to
 * cancel it (0): the "sleep_timer" action of a key or a screen button (issue #338) */
static void post_sleep_timer(int minutes, const char *from) {
    char body[48];
    snprintf(body, sizeof(body), "{\"minutes\":%d}", minutes);
    printf("[*] RF Dispatch: sleep timer %d min (%s)\n", minutes, from);
    http_post_local(DAEMON_PORT, "/api/sleep-timer", body);
}

static void *sleep_timer_post_worker(void *arg) {
    int minutes = (int)(intptr_t)arg;
    post_sleep_timer(minutes, "screen button");
    return NULL;
}

/* The same from the RF receive thread (a screen button's DEVICE_CMD_REQUEST): on a short-lived
 * thread, so that thread never waits for HTTP */
static void post_sleep_timer_async(int minutes) {
    pthread_t th;
    if (rf_create_thread(&th, 64 * 1024, sleep_timer_post_worker, (void *)(intptr_t)minutes) == 0) {
        pthread_detach(th);
    } else {
        post_sleep_timer(minutes, "screen button");
    }
}

/* Asks hub_daemon to stop the activity. Once it took the stop, every slot's layer goes off at
 * once (the switch that follows would turn them off anyway, one request later); a stop it did
 * not take leaves them on, with the activity. */
static void stop_activity(void) {
    int st = http_post_local(DAEMON_PORT, "/api/poweroff", "{}");
    if (st < 200 || st >= 300) return;
    pthread_mutex_lock(&g_map_lock);
    int turned = 0;
    for (int s = 1; s <= MAX_PAIRED_REMOTES; s++) {
        if (s_layer_act[s][0]) {
            printf("[*] RF key layer of slot %d off: the activity is stopped\n", s);
            turned = 1;
        }
        s_layer_act[s][0] = s_layer_name[s][0] = '\0';
    }
    if (turned) layer_file_write_unlocked();
    pthread_mutex_unlock(&g_map_lock);
}

/* Whether the slot's layer is on: turned on in the activity that runs, with no switch begun
 * since. One that is not is turned off here. */
static int layer_on_unlocked(uint8_t slot, const char *act_id, unsigned long switches) {
    if (!layer_slot_ok(slot) || !s_layer_act[slot][0]) return 0;
    if (act_id && act_id[0] && strcmp(act_id, "-1") != 0 && strcmp(s_layer_act[slot], act_id) == 0 &&
        s_layer_switches[slot] == switches) {
        return 1;
    }
    printf("[*] RF key layer of slot %u off: the activity was switched (now %s)\n", slot, act_id ? act_id : "-1");
    s_layer_act[slot][0] = s_layer_name[slot][0] = '\0';
    layer_file_write_unlocked();
    return 0;
}

void rf_keymap_invalidate_devices_cache(void) {
    pthread_mutex_lock(&g_rf_devices_lock);
    if (g_rf_devices_cache) {
        cJSON_Delete(g_rf_devices_cache);
        g_rf_devices_cache = NULL;
    }
    pthread_mutex_unlock(&g_rf_devices_lock);
}

void rf_devices_cache_lock(void) {
    pthread_mutex_lock(&g_rf_devices_lock);
}

void rf_devices_cache_unlock(void) {
    pthread_mutex_unlock(&g_rf_devices_lock);
}

void rf_activities_cache_lock(void) {
    pthread_mutex_lock(&g_rf_activities_lock);
}

void rf_activities_cache_unlock(void) {
    pthread_mutex_unlock(&g_rf_activities_lock);
}

void rf_keymap_invalidate_activities_cache(void) {
    pthread_mutex_lock(&g_rf_activities_lock);
    if (g_rf_activities_cache) {
        cJSON_Delete(g_rf_activities_cache);
        g_rf_activities_cache = NULL;
    }
    pthread_mutex_unlock(&g_rf_activities_lock);
}

void rf_keymap_invalidate_map(uint8_t slot) {
    pthread_mutex_lock(&g_map_lock);
    if (slot >= 1 && slot <= MAX_PAIRED_REMOTES) {
        int idx = slot - 1;
        if (g_remote_map_cache[idx]) {
            cJSON_Delete(g_remote_map_cache[idx]);
            g_remote_map_cache[idx] = NULL;
        }
    } else {
        for (int i = 0; i < MAX_PAIRED_REMOTES; i++) {
            if (g_remote_map_cache[i]) {
                cJSON_Delete(g_remote_map_cache[i]);
                g_remote_map_cache[i] = NULL;
            }
        }
    }
    pthread_mutex_unlock(&g_map_lock);
}

/* The caller holds rf_devices_cache_lock(). hub_daemon saves the devices (a Home Assistant
 * catalog, an edit) without telling hub_rf: a new file (saved by rename) reloads the list, as
 * get_remote_map_unlocked() does for the maps. */
cJSON *rf_get_devices_cache(void) {
    static struct stat s_devs_st;
    struct stat st;
    if (g_rf_devices_cache && stat("/data/harmony/config/devices.json", &st) == 0 &&
        (st.st_ino != s_devs_st.st_ino || st.st_mtime != s_devs_st.st_mtime ||
         st.st_mtim.tv_nsec != s_devs_st.st_mtim.tv_nsec || st.st_size != s_devs_st.st_size)) {
        cJSON_Delete(g_rf_devices_cache);
        g_rf_devices_cache = NULL;
    }
    if (!g_rf_devices_cache) {
        FILE *fd = fopen("/data/harmony/config/devices.json", "r");
        if (fd) {
            if (fstat(fileno(fd), &s_devs_st) != 0) memset(&s_devs_st, 0, sizeof(s_devs_st));
            fseek(fd, 0, SEEK_END);
            long sz = ftell(fd);
            fseek(fd, 0, SEEK_SET);
            char *buf = (sz > 0 && sz < 2000000) ? malloc(sz + 1) : NULL;
            if (buf) {
                size_t n = fread(buf, 1, sz, fd);
                buf[n] = '\0';
                g_rf_devices_cache = cJSON_Parse(buf);
                free(buf);
            }
            fclose(fd);
        }
    }
    return g_rf_devices_cache;
}

/* The caller holds rf_activities_cache_lock() */
cJSON *rf_get_activities_cache(void) {
    if (!g_rf_activities_cache) {
        FILE *f = fopen("/data/harmony/config/activities.json", "r");
        if (f) {
            fseek(f, 0, SEEK_END);
            long sz = ftell(f);
            fseek(f, 0, SEEK_SET);
            if (sz > 0 && sz < 2000000) {
                char *buf = malloc(sz + 1);
                if (buf) {
                    size_t n = fread(buf, 1, sz, f);
                    buf[n] = '\0';
                    g_rf_activities_cache = cJSON_Parse(buf);
                    free(buf);
                }
            }
            fclose(f);
        }
    }
    return g_rf_activities_cache;
}

void get_current_activity(char *out, size_t outlen) {
    FILE *f = fopen("/tmp/current_activity", "r");
    if (!f) f = fopen(CURRENT_ACT_FILE, "r");
    if (f) {
        if (fgets(out, outlen, f)) {
            fclose(f);
            char *p = out + strlen(out) - 1;
            while (p >= out && (*p == '\r' || *p == '\n' || *p == ' ')) *p-- = '\0';
            if (out[0]) return;
        } else {
            fclose(f);
        }
    }
    snprintf(out, outlen, "-1");
}

int get_activity_target(char *out, size_t outlen) {
    if (!out || outlen == 0) return 0;
    out[0] = '\0';
    FILE *f = fopen("/tmp/activity_target", "r"); /* orchestrator.c: written for a switch */
    if (!f) return 0;
    if (!fgets(out, outlen, f)) out[0] = '\0';
    fclose(f);
    out[strcspn(out, "\r\n ")] = '\0';
    return out[0] != '\0';
}

unsigned long get_activity_switches(void) {
    unsigned long n = 0;
    FILE *f = fopen("/tmp/activity_switches", "r"); /* orchestrator.c: one more at every switch */
    if (!f) return 0;
    if (fscanf(f, "%lu", &n) != 1) n = 0;
    fclose(f);
    return n;
}

int is_activity_transitioning(void) {
    FILE *fs = fopen("/tmp/activity_state", "r");
    if (fs) {
        char st[32] = "";
        int r = (fscanf(fs, "%31s", st) == 1);
        fclose(fs);
        if (r && (strcmp(st, "starting") == 0 || strcmp(st, "stopping") == 0)) {
            return 1;
        }
    }
    return 0;
}

/* A switch is under way: the state says starting or stopping, and the daemon has written the
 * activity it goes to, which it does before it counts the switch (orchestrator.c). A Help
 * re-send of the running activity (repair_activity_locked()) says starting too, but writes no
 * target and counts no switch, so a layer can come on during one, and one that is on stays. */
static int switch_under_way(void) {
    char target[32];
    return is_activity_transitioning() && get_activity_target(target, sizeof(target));
}

cJSON *get_remote_map_unlocked(uint8_t slot) {
    if (slot < 1 || slot > MAX_PAIRED_REMOTES) slot = 1;
    int idx = slot - 1;

    char slot_path[64];
    snprintf(slot_path, sizeof(slot_path), "/data/harmony/remote_slot%d_map.json", slot);

    /* hub_daemon saves the map (Save All, copy) without telling hub_rf, and a remote without a
     * screen never asks for a push: a new file (saved by rename) or a new mtime reloads it.
     * A touchscreen remote sends its on-screen buttons as indexes into the list of the last
     * push, so its slot keeps the pushed map until the next push (which invalidates it). A slot
     * with no remote paired reloads too: only the API's keys use it (rf_keymap_api_key()), and
     * no push ever came to invalidate it. */
    static struct { ino_t ino; time_t mtime; off_t size; } s_map_stat[MAX_PAIRED_REMOTES];
    struct stat st;
    bool have = stat(slot_path, &st) == 0;
    if (g_remote_map_cache[idx]) {
        if (rf_slot_keeps_pushed_map(slot) ||
            (have && st.st_ino == s_map_stat[idx].ino && st.st_mtime == s_map_stat[idx].mtime &&
             st.st_size == s_map_stat[idx].size))
            return g_remote_map_cache[idx];
        cJSON_Delete(g_remote_map_cache[idx]);
        g_remote_map_cache[idx] = NULL;
    }
    if (have) {
        s_map_stat[idx].ino = st.st_ino;
        s_map_stat[idx].mtime = st.st_mtime;
        s_map_stat[idx].size = st.st_size;
    }

    const char *map_file = slot_path;
    FILE *mf = fopen(map_file, "r");
    if (mf) {
        struct stat fst; /* the file opened, for the log below */
        if (fstat(fileno(mf), &fst) != 0) memset(&fst, 0, sizeof(fst));
        fseek(mf, 0, SEEK_END);
        long sz = ftell(mf);
        fseek(mf, 0, SEEK_SET);
        if (sz > 0 && sz < REMOTE_MAP_FILE_MAX) { /* the size the API serves and saves */
            char *buf = malloc(sz + 1);
            if (buf) {
                size_t n = fread(buf, 1, sz, mf);
                buf[n] = '\0';
                g_remote_map_cache[idx] = cJSON_Parse(buf);
                free(buf);
            }
        }
        fclose(mf);
        /* a map not loaded is tried again at every key: said once per file */
        static struct { ino_t ino; time_t mtime; off_t size; } s_refused[MAX_PAIRED_REMOTES];
        if (g_remote_map_cache[idx]) {
            printf("[+] Loaded remote slot %d map cache (%s)\n", slot, map_file);
            memset(&s_refused[idx], 0, sizeof(s_refused[idx]));
        } else if (fst.st_ino != s_refused[idx].ino || fst.st_mtime != s_refused[idx].mtime ||
                   fst.st_size != s_refused[idx].size) {
            if (sz >= REMOTE_MAP_FILE_MAX)
                printf("[!] Remote slot %d map not loaded: %s is %ld bytes, hub_rf reads maps below %d bytes "
                       "(the slot has no bindings until it is made smaller)\n", slot, map_file, sz, REMOTE_MAP_FILE_MAX);
            else
                printf("[!] Remote slot %d map not loaded: %s (%ld bytes) is not valid JSON\n", slot, map_file, sz);
            s_refused[idx].ino = fst.st_ino;
            s_refused[idx].mtime = fst.st_mtime;
            s_refused[idx].size = fst.st_size;
        }
    }
    return g_remote_map_cache[idx];
}

static bool get_remote_list_button_ref(uint8_t slot, const char *act_or_dev, const char *list_key, int btn_idx,
                                       char *out_dev, size_t dev_sz, char *out_cmd, size_t cmd_sz,
                                       char *out_cmd_id, size_t cmd_id_sz,
                                       char *out_tr, size_t tr_sz, char *out_plug, size_t plug_sz,
                                       char *out_value, size_t value_sz) {
    if (out_value && value_sz) out_value[0] = '\0';
    if (!act_or_dev || !list_key || !out_dev || !out_cmd || dev_sz == 0 || cmd_sz == 0) return false;
    out_dev[0] = '\0';
    out_cmd[0] = '\0';
    if (out_cmd_id && cmd_id_sz) out_cmd_id[0] = '\0';
    if (out_tr && tr_sz) out_tr[0] = '\0';
    if (out_plug && plug_sz) out_plug[0] = '\0';
    bool handled = false;

    pthread_mutex_lock(&g_map_lock);
    cJSON *map = get_remote_map_unlocked(slot);
    if (map) {
        cJSON *acts = cJSON_GetObjectItemCaseSensitive(map, "activities");
        if (acts && cJSON_IsObject(acts)) {
            cJSON *act_obj = cJSON_GetObjectItemCaseSensitive(acts, act_or_dev);
            if (!act_obj && strcmp(act_or_dev, "-1") == 0) {
                act_obj = cJSON_GetObjectItemCaseSensitive(acts, "-1");
            }
            if (act_obj && cJSON_IsObject(act_obj)) {
                cJSON *sbtns = cJSON_GetObjectItemCaseSensitive(act_obj, list_key);
                if (sbtns && cJSON_IsArray(sbtns)) {
                    cJSON *item = cJSON_GetArrayItem(sbtns, btn_idx);
                    if (item && cJSON_IsObject(item)) {
                        /* the device as the hold finds it (dispatch_screen_stage()): deviceId,
                         * else targetDevice when there is none; only a string names one */
                        cJSON *jdev = cJSON_GetObjectItemCaseSensitive(item, "deviceId");
                        if (!jdev) jdev = cJSON_GetObjectItemCaseSensitive(item, "targetDevice");
                        cJSON *jcmd = cJSON_GetObjectItemCaseSensitive(item, "command");
                        cJSON *jcid = cJSON_GetObjectItemCaseSensitive(item, "commandId");
                        cJSON *jtr = cJSON_GetObjectItemCaseSensitive(item, "transport");
                        cJSON *jplug = cJSON_GetObjectItemCaseSensitive(item, "plugin");
                        if (cJSON_IsString(jdev) && jdev->valuestring && jcmd && jcmd->valuestring) {
                            strncpy(out_dev, jdev->valuestring, dev_sz - 1);
                            strncpy(out_cmd, jcmd->valuestring, cmd_sz - 1);
                            if (out_cmd_id && cmd_id_sz && jcid && cJSON_IsString(jcid) && jcid->valuestring) {
                                strncpy(out_cmd_id, jcid->valuestring, cmd_id_sz - 1);
                            }
                            if (out_tr && tr_sz && jtr && cJSON_IsString(jtr) && jtr->valuestring) {
                                snprintf(out_tr, tr_sz, "%s", jtr->valuestring);
                            }
                            if (out_plug && plug_sz && jplug && cJSON_IsString(jplug) && jplug->valuestring) {
                                snprintf(out_plug, plug_sz, "%s", jplug->valuestring);
                            }
                            rf_binding_value(item, out_value, value_sz);
                            handled = true;
                        }
                    }
                }
            }
        }
    }
    pthread_mutex_unlock(&g_map_lock);
    return handled;
}

bool get_remote_screen_button_ref(uint8_t slot, const char *act_or_dev, int btn_idx,
                                  char *out_dev, size_t dev_sz, char *out_cmd, size_t cmd_sz,
                                  char *out_cmd_id, size_t cmd_id_sz,
                                  char *out_tr, size_t tr_sz, char *out_plug, size_t plug_sz,
                                  char *out_value, size_t value_sz) {
    return get_remote_list_button_ref(slot, act_or_dev, "screen_buttons", btn_idx,
                                      out_dev, dev_sz, out_cmd, cmd_sz,
                                      out_cmd_id, cmd_id_sz, out_tr, tr_sz, out_plug, plug_sz,
                                      out_value, value_sz);
}

bool get_remote_favorite_button_ref(uint8_t slot, const char *act_or_dev, int btn_idx,
                                    char *out_dev, size_t dev_sz, char *out_cmd, size_t cmd_sz,
                                    char *out_cmd_id, size_t cmd_id_sz,
                                    char *out_tr, size_t tr_sz, char *out_plug, size_t plug_sz,
                                    char *out_value, size_t value_sz) {
    return get_remote_list_button_ref(slot, act_or_dev, "favorites", btn_idx,
                                      out_dev, dev_sz, out_cmd, cmd_sz,
                                      out_cmd_id, cmd_id_sz, out_tr, tr_sz, out_plug, plug_sz,
                                      out_value, value_sz);
}

bool get_remote_screen_button(uint8_t slot, const char *act_or_dev, int btn_idx, char *out_dev, size_t dev_sz, char *out_cmd, size_t cmd_sz) {
    return get_remote_screen_button_ref(slot, act_or_dev, btn_idx, out_dev, dev_sz, out_cmd, cmd_sz, NULL, 0, NULL, 0, NULL, 0, NULL, 0);
}

bool rf_label_matches_prefix(const char *label, const char *prefix) {
    if (!label || !prefix) return false;
    /* New remotes preserve the raw UTF-8 prefix, even when byte 20 cuts a
     * character. Keep the ASCII-blanked comparison for older remotes too. */
    if (strncmp(label, prefix, 20) == 0) return true;
    char san[21];
    size_t i = 0;
    for (; i < 20 && label[i] != '\0'; i++) {
        unsigned char c = (unsigned char)label[i];
        san[i] = (c >= 0x20 && c <= 0x7E) ? (char)c : ' ';
    }
    san[i] = '\0';
    return strncmp(san, prefix, 20) == 0;
}

bool rf_is_ha_device(const cJSON *dev) {
    const cJSON *jt = cJSON_GetObjectItemCaseSensitive(dev, "type");
    return cJSON_IsString(jt) && strcasecmp(jt->valuestring, "HomeAssistant") == 0 &&
           cJSON_IsString(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(dev, "ha"), "key"));
}

bool rf_device_cmd_matches_prefix(const cJSON *dev, const cJSON *cmd, const char *prefix) {
    const cJSON *jl = rf_is_ha_device(dev) ? cJSON_GetObjectItemCaseSensitive(cmd, "label") : NULL;
    if (cJSON_IsString(jl) && jl->valuestring[0]) return rf_label_matches_prefix(jl->valuestring, prefix);
    const cJSON *jn = cJSON_IsString(cmd) ? cmd : cJSON_GetObjectItemCaseSensitive(cmd, "name");
    return cJSON_IsString(jn) && rf_label_matches_prefix(jn->valuestring, prefix);
}

static const char *sbtn_display_label(const cJSON *item) {
    if (!item || !cJSON_IsObject(item)) return NULL;
    const cJSON *jl = cJSON_GetObjectItemCaseSensitive(item, "label");
    if (cJSON_IsString(jl) && jl->valuestring[0]) return jl->valuestring;
    const cJSON *jc = cJSON_GetObjectItemCaseSensitive(item, "command");
    if (cJSON_IsString(jc) && jc->valuestring[0]) return jc->valuestring;
    return "Button";
}

int get_remote_device_screen_button_ref(uint8_t slot, const char *dev_id, int btn_idx, const char *prefix,
                                        char *out_dev, size_t dev_sz, char *out_cmd, size_t cmd_sz,
                                        char *out_cmd_id, size_t cmd_id_sz,
                                        char *out_tr, size_t tr_sz, char *out_plug, size_t plug_sz,
                                        char *out_value, size_t value_sz) {
    if (!dev_id || !dev_id[0] || !out_dev || !out_cmd || dev_sz == 0 || cmd_sz == 0) return -1;
    if (out_value && value_sz) out_value[0] = '\0';
    out_dev[0] = '\0';
    out_cmd[0] = '\0';
    if (out_cmd_id && cmd_id_sz) out_cmd_id[0] = '\0';
    if (out_tr && tr_sz) out_tr[0] = '\0';
    if (out_plug && plug_sz) out_plug[0] = '\0';
    int res = -1;

    pthread_mutex_lock(&g_map_lock);
    cJSON *map = get_remote_map_unlocked(slot);
    if (map) {
        cJSON *devs = cJSON_GetObjectItemCaseSensitive(map, "devices");
        cJSON *dobj = (devs && cJSON_IsObject(devs)) ? cJSON_GetObjectItemCaseSensitive(devs, dev_id) : NULL;
        cJSON *sbtns = (dobj && cJSON_IsObject(dobj)) ? cJSON_GetObjectItemCaseSensitive(dobj, "screen_buttons") : NULL;
        if (sbtns && cJSON_IsArray(sbtns)) {
            res = 0;
            cJSON *matched = NULL;
            cJSON *at_idx = (btn_idx >= 0) ? cJSON_GetArrayItem(sbtns, btn_idx) : NULL;
            const char *at_lbl = sbtn_display_label(at_idx);
            if (at_idx && (!prefix || !prefix[0] || rf_label_matches_prefix(at_lbl, prefix))) {
                matched = at_idx;
            } else if (prefix && prefix[0]) {
                cJSON *item = NULL;
                cJSON_ArrayForEach(item, sbtns) {
                    const char *lbl = sbtn_display_label(item);
                    if (rf_label_matches_prefix(lbl, prefix)) {
                        matched = item;
                        break;
                    }
                }
            }
            if (matched && cJSON_IsObject(matched)) {
                cJSON *jcmd = cJSON_GetObjectItemCaseSensitive(matched, "command");
                cJSON *jdev = cJSON_GetObjectItemCaseSensitive(matched, "deviceId");
                cJSON *jcid = cJSON_GetObjectItemCaseSensitive(matched, "commandId");
                cJSON *jtr = cJSON_GetObjectItemCaseSensitive(matched, "transport");
                cJSON *jplug = cJSON_GetObjectItemCaseSensitive(matched, "plugin");
                const char *target_dev = (jdev && cJSON_IsString(jdev) && jdev->valuestring[0]) ? jdev->valuestring : dev_id;
                if (jcmd && cJSON_IsString(jcmd) && jcmd->valuestring[0]) {
                    snprintf(out_dev, dev_sz, "%s", target_dev);
                    snprintf(out_cmd, cmd_sz, "%s", jcmd->valuestring);
                    if (out_cmd_id && cmd_id_sz && jcid && cJSON_IsString(jcid) && jcid->valuestring) {
                        snprintf(out_cmd_id, cmd_id_sz, "%s", jcid->valuestring);
                    }
                    if (out_tr && tr_sz && jtr && cJSON_IsString(jtr) && jtr->valuestring) {
                        snprintf(out_tr, tr_sz, "%s", jtr->valuestring);
                    }
                    if (out_plug && plug_sz && jplug && cJSON_IsString(jplug) && jplug->valuestring) {
                        snprintf(out_plug, plug_sz, "%s", jplug->valuestring);
                    }
                    rf_binding_value(matched, out_value, value_sz);
                    res = 1;
                }
            }
        }
    }
    pthread_mutex_unlock(&g_map_lock);
    return res;
}

int get_remote_device_screen_button(uint8_t slot, const char *dev_id, int btn_idx, const char *prefix,
                                    char *out_dev, size_t dev_sz, char *out_cmd, size_t cmd_sz) {
    return get_remote_device_screen_button_ref(slot, dev_id, btn_idx, prefix, out_dev, dev_sz, out_cmd, cmd_sz, NULL, 0, NULL, 0, NULL, 0, NULL, 0);
}

bool get_remote_favorite_button(uint8_t slot, const char *act_or_dev, int btn_idx, char *out_dev, size_t dev_sz, char *out_cmd, size_t cmd_sz) {
    return get_remote_favorite_button_ref(slot, act_or_dev, btn_idx, out_dev, dev_sz, out_cmd, cmd_sz, NULL, 0, NULL, 0, NULL, 0, NULL, 0);
}

static bool rf_keymap_list_button_action(uint8_t slot, const char *act_or_dev, const char *list_key, int btn_idx) {
    if (!act_or_dev || !list_key) return false;
    char action[32] = {0};
    int minutes = -1;
    pthread_mutex_lock(&g_map_lock);
    cJSON *map = get_remote_map_unlocked(slot);
    cJSON *acts = map ? cJSON_GetObjectItemCaseSensitive(map, "activities") : NULL;
    cJSON *act_obj = (acts && cJSON_IsObject(acts)) ? cJSON_GetObjectItemCaseSensitive(acts, act_or_dev) : NULL;
    cJSON *sbtns = (act_obj && cJSON_IsObject(act_obj)) ? cJSON_GetObjectItemCaseSensitive(act_obj, list_key) : NULL;
    cJSON *item = (sbtns && cJSON_IsArray(sbtns)) ? cJSON_GetArrayItem(sbtns, btn_idx) : NULL;
    if (item && cJSON_IsObject(item)) {
        cJSON *ja = cJSON_GetObjectItemCaseSensitive(item, "action");
        if (cJSON_IsString(ja)) snprintf(action, sizeof(action), "%s", ja->valuestring);
        minutes = rf_sleep_binding_minutes(item);
    }
    pthread_mutex_unlock(&g_map_lock);
    if (strcmp(action, "sleep_timer") != 0) return false;
    if (minutes >= 0) post_sleep_timer_async(minutes);
    else printf("[*] Sleep Timer screen button from a remote without that screen: nothing to do\n");
    return true;
}

bool rf_keymap_screen_button_action(uint8_t slot, const char *act_or_dev, int btn_idx) {
    return rf_keymap_list_button_action(slot, act_or_dev, "screen_buttons", btn_idx);
}

bool rf_keymap_favorite_button_action(uint8_t slot, const char *act_or_dev, int btn_idx) {
    return rf_keymap_list_button_action(slot, act_or_dev, "favorites", btn_idx);
}

int is_slot_direct_mode(uint8_t slot) {
    (void)slot;
    return 0;
}

cJSON *get_remote_direct_map(int slot) {
    if (slot < 1 || slot > MAX_PAIRED_REMOTES) slot = 1;
    char path[128];
    snprintf(path, sizeof(path), "/data/harmony/remote_slot%d_direct_buttons.json", slot);
    FILE *f = fopen(path, "r");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0 || sz > 500000) { fclose(f); return NULL; }
    char *buf = malloc(sz + 1);
    if (!buf) { fclose(f); return NULL; }
    size_t n = fread(buf, 1, sz, f);
    buf[n] = '\0';
    fclose(f);
    cJSON *root = cJSON_Parse(buf);
    free(buf);
    return root;
}

int rf_keymap_layer_active(uint8_t slot, char *act_out, size_t act_len, char *name_out, size_t name_len) {
    unsigned long switches = get_activity_switches();
    char act_id[32] = "-1";
    get_current_activity(act_id, sizeof(act_id));
    pthread_mutex_lock(&g_map_lock);
    int on = layer_on_unlocked(slot, act_id, switches);
    if (act_out && act_len) snprintf(act_out, act_len, "%s", on ? s_layer_act[slot] : "");
    if (name_out && name_len) snprintf(name_out, name_len, "%s", on ? s_layer_name[slot] : "");
    pthread_mutex_unlock(&g_map_lock);
    return on;
}

/* A layer name: letters, digits, '_' and '-', at most 23, and not digits only (those are the
 * activities' own layers); NULL or "" is the activity's own layer */
static int layer_name_ok(const char *name) {
    if (!name || !name[0]) return 1;
    size_t n = strlen(name);
    if (n >= sizeof(s_layer_name[0])) return 0;
    int other = 0;
    for (size_t i = 0; i < n; i++) {
        char ch = name[i];
        if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '_' || ch == '-')) return 0;
        if (ch < '0' || ch > '9') other = 1;
    }
    return other;
}

int rf_keymap_layer_set(uint8_t slot, int on, const char *name) {
    if (!layer_slot_ok(slot) || !layer_name_ok(name)) return -1;
    /* The switch count is read before the state: a switch that begins in between is either seen
     * as one (no layer comes on), or leaves this layer with the count from before it (off). */
    unsigned long switches = get_activity_switches();
    char act_id[32] = "-1";
    get_current_activity(act_id, sizeof(act_id));
    /* No layer comes on while an activity is being started or stopped: it would stay on in the
     * activity the switch ends in */
    int running = act_id[0] && strcmp(act_id, "-1") != 0 && !switch_under_way();
    pthread_mutex_lock(&g_map_lock);
    int was_on = layer_on_unlocked(slot, act_id, switches);
    if (name && name[0]) {
        /* a named layer the slot's map does not have would change no key */
        cJSON *map = get_remote_map_unlocked(slot);
        cJSON *layers = map ? cJSON_GetObjectItemCaseSensitive(map, "layers") : NULL;
        cJSON *layer = (layers && cJSON_IsObject(layers)) ? cJSON_GetObjectItemCaseSensitive(layers, name) : NULL;
        if (!layer || !cJSON_IsObject(layer)) {
            pthread_mutex_unlock(&g_map_lock);
            return -1;
        }
    }
    if (!on && name && name[0] && !(was_on && strcmp(s_layer_name[slot], name) == 0)) {
        /* off for a named layer that is not the one on: another layer is not this caller's */
        pthread_mutex_unlock(&g_map_lock);
        return 0;
    }
    if (on && running) {
        snprintf(s_layer_act[slot], sizeof(s_layer_act[slot]), "%s", act_id);
        snprintf(s_layer_name[slot], sizeof(s_layer_name[slot]), "%s", name ? name : "");
        s_layer_switches[slot] = switches;
    } else {
        s_layer_act[slot][0] = s_layer_name[slot][0] = '\0';
    }
    printf("[*] RF key layer of slot %u %s%s%s (API)\n", slot, s_layer_act[slot][0] ? "on" : "off",
           s_layer_name[slot][0] ? ": " : "", s_layer_name[slot]);
    layer_file_write_unlocked();
    pthread_mutex_unlock(&g_map_lock);
    return 0;
}

/* The Off key stops the activity: the press is kept with no command, so its holds and its
 * release do nothing */
static void off_stops_activity(uint8_t slot, const char *button_name, uint64_t ts_ms) {
    printf("[*] RF Dispatch: PowerOffActivity -> Stopping activity\n");
    held_keep_nothing(slot, button_name, ts_ms);
    stop_activity();
}

/* The activity object for a key the current activity does not map (or with no activity running):
 * the map's "-1" object (nothing running), then "default", then the map's only activity when it
 * has exactly one (empty entries do not count). With several activities and neither "-1" nor
 * "default" the key is not sent:
 * the first activity in the file is an arbitrary pick, and its command would go to a device the
 * current activity may not use (as agreed in #220). In a map without an "activities" object the
 * activities are the top-level objects next to "devices" and "layers". */
static cJSON *fallback_activity_obj(cJSON *acts, cJSON *map) {
    cJSON *o = cJSON_GetObjectItemCaseSensitive(acts, "-1");
    if (!o) o = cJSON_GetObjectItemCaseSensitive(acts, "default");
    if (o) return o;
    cJSON *only = NULL;
    int n = 0;
    cJSON *c = NULL;
    cJSON_ArrayForEach(c, acts) {
        if (!cJSON_IsObject(c) || !c->child) continue; /* an empty entry binds nothing */
        if (acts == map && c->string &&
            (strcmp(c->string, "devices") == 0 || strcmp(c->string, "layers") == 0)) continue;
        only = c;
        n++;
    }
    return n == 1 ? only : NULL;
}

/* Remote button names that stock Logitech device configs call differently. Used only when
 * the device has no command with the button's own name. */
static const char *const k_button_aliases[][5] = {
    { "VolumeMute", "Mute", NULL, NULL, NULL },
    { "Back", "Return", NULL, NULL, NULL },
    { "Number0", "0", NULL, NULL, NULL },
    { "Number1", "1", NULL, NULL, NULL },
    { "Number2", "2", NULL, NULL, NULL },
    { "Number3", "3", NULL, NULL, NULL },
    { "Number4", "4", NULL, NULL, NULL },
    { "Number5", "5", NULL, NULL, NULL },
    { "Number6", "6", NULL, NULL, NULL },
    { "Number7", "7", NULL, NULL, NULL },
    { "Number8", "8", NULL, NULL, NULL },
    { "Number9", "9", NULL, NULL, NULL },
    { "NumberPlus", "-", ".", "Dash", NULL },
    { "NumberEnter", "Enter", "Ent", "#", NULL },
};

static bool is_numpad_key_name(const char *name) {
    if (!name || strncmp(name, "Number", 6) != 0) return false;
    const char *s = name + 6;
    return (s[0] >= '0' && s[0] <= '9' && s[1] == '\0') ||
           strcmp(s, "Plus") == 0 || strcmp(s, "Enter") == 0;
}

/* Looks up a device command by explicit devices-map override or cached device commands. */
static bool lookup_device_fallback_cmd_ref(cJSON *map, const char *dev_id, const char *button_name,
                                           char *out_cmd, size_t out_cmd_len,
                                           char *out_cid, size_t out_cid_len,
                                           char *out_tr, size_t out_tr_len,
                                           char *out_plug, size_t out_plug_len,
                                           char *out_value, size_t out_value_len) {
    if (out_value && out_value_len) out_value[0] = '\0';
    if (!dev_id || !dev_id[0] || !button_name) return false;
    out_cmd[0] = '\0';
    if (out_cid && out_cid_len) out_cid[0] = '\0';
    if (out_tr && out_tr_len) out_tr[0] = '\0';
    if (out_plug && out_plug_len) out_plug[0] = '\0';
    if (map) {
        cJSON *devs_map = cJSON_GetObjectItemCaseSensitive(map, "devices");
        cJSON *d_obj = (devs_map && cJSON_IsObject(devs_map)) ? cJSON_GetObjectItemCaseSensitive(devs_map, dev_id) : NULL;
        cJSON *b_cfg = (d_obj && cJSON_IsObject(d_obj)) ? cJSON_GetObjectItemCaseSensitive(d_obj, button_name) : NULL;
        cJSON *j_cmd = (b_cfg && cJSON_IsObject(b_cfg)) ? cJSON_GetObjectItemCaseSensitive(b_cfg, "command") : NULL;
        if (j_cmd && cJSON_IsString(j_cmd) && j_cmd->valuestring[0]) {
            snprintf(out_cmd, out_cmd_len, "%s", j_cmd->valuestring);
            cJSON *j_cid = cJSON_GetObjectItemCaseSensitive(b_cfg, "commandId");
            cJSON *j_tr = cJSON_GetObjectItemCaseSensitive(b_cfg, "transport");
            cJSON *j_plug = cJSON_GetObjectItemCaseSensitive(b_cfg, "plugin");
            if (out_cid && out_cid_len && j_cid && cJSON_IsString(j_cid)) snprintf(out_cid, out_cid_len, "%s", j_cid->valuestring);
            if (out_tr && out_tr_len && j_tr && cJSON_IsString(j_tr)) snprintf(out_tr, out_tr_len, "%s", j_tr->valuestring);
            if (out_plug && out_plug_len && j_plug && cJSON_IsString(j_plug)) snprintf(out_plug, out_plug_len, "%s", j_plug->valuestring);
            rf_binding_value(b_cfg, out_value, out_value_len);
            return true;
        }
    }
    return false;
}

/* Whether devices.json has a device with this id. Takes g_rf_devices_lock: callers may hold
 * g_map_lock (that order only, never the other). */
static bool device_known(const char *dev_id) {
    bool found = false;
    pthread_mutex_lock(&g_rf_devices_lock);
    cJSON *root = rf_get_devices_cache();
    cJSON *devs_arr = !root ? NULL : cJSON_IsArray(root) ? root : cJSON_GetObjectItem(root, "devices");
    cJSON *d = NULL;
    cJSON_ArrayForEach(d, devs_arr) {
        cJSON *jid = cJSON_GetObjectItem(d, "id");
        if (jid && cJSON_IsString(jid) && strcmp(jid->valuestring, dev_id) == 0) {
            found = true;
            break;
        }
    }
    pthread_mutex_unlock(&g_rf_devices_lock);
    return found;
}

static const char *rf_alias_command(cJSON *cmds, const char *button_name) {
    for (size_t a = 0; a < sizeof(k_button_aliases) / sizeof(k_button_aliases[0]); a++) {
        if (strcasecmp(k_button_aliases[a][0], button_name) != 0) continue;
        for (int i = 1; i < 5 && k_button_aliases[a][i]; i++) {
            cJSON *c = NULL;
            cJSON_ArrayForEach(c, cmds) {
                cJSON *jn = cJSON_IsString(c) ? c : cJSON_GetObjectItem(c, "name");
                if (jn && cJSON_IsString(jn) && strcasecmp(jn->valuestring, k_button_aliases[a][i]) == 0) {
                    return jn->valuestring;
                }
            }
        }
    }
    return NULL;
}

static bool lookup_device_cache_cmd(const char *dev_id, const char *button_name,
                                    char *out_cmd, size_t out_cmd_len) {
    if (!dev_id || !dev_id[0] || !button_name) return false;
    out_cmd[0] = '\0';
    pthread_mutex_lock(&g_rf_devices_lock);
    cJSON *root = rf_get_devices_cache();
    if (root) {
        cJSON *devs_arr = cJSON_IsArray(root) ? root : cJSON_GetObjectItem(root, "devices");
        cJSON *d = NULL;
        const char *matched_cmd = NULL;
        cJSON_ArrayForEach(d, devs_arr) {
            cJSON *jid = cJSON_GetObjectItem(d, "id");
            if (jid && cJSON_IsString(jid) && strcmp(jid->valuestring, dev_id) == 0) {
                cJSON *cmds = cJSON_GetObjectItem(d, "commands");
                cJSON *c = NULL;
                cJSON_ArrayForEach(c, cmds) {
                    cJSON *jn = cJSON_IsString(c) ? c : cJSON_GetObjectItem(c, "name");
                    if (jn && cJSON_IsString(jn) && strcasecmp(jn->valuestring, button_name) == 0) {
                        matched_cmd = jn->valuestring;
                        break;
                    }
                }
                if (!matched_cmd) matched_cmd = rf_alias_command(cmds, button_name);
                break;
            }
        }
        if (matched_cmd) snprintf(out_cmd, out_cmd_len, "%s", matched_cmd);
    }
    pthread_mutex_unlock(&g_rf_devices_lock);
    return out_cmd[0] != '\0';
}

/* Runs the button through the maps: starts or stops an activity, or, when the key is mapped to a
 * device command, writes its target to out_dev/out_cmd (dispatch_remote_button_at() sends it). */
/* A string for a JSON body built with "%s": quote, backslash and control characters escaped.
 * Ids, names and commands can come from RF frames, which can carry any byte. */
static const char *json_esc(char *out, size_t n, const char *in) {
    size_t o = 0;
    if (!n) return out;
    for (; in && *in && o + 1 < n; in++) {
        unsigned char c = (unsigned char)*in;
        if (c == '"' || c == '\\') {
            if (o + 2 >= n) break;
            out[o++] = '\\';
            out[o++] = (char)c;
        } else if (c < 0x20) {
            if (o + 6 >= n) break;
            o += (size_t)snprintf(out + o, n - o, "\\u%04x", c);
        } else {
            out[o++] = (char)c;
        }
    }
    out[o] = '\0';
    return out;
}

static kd_table_t s_kd_table;
static pthread_mutex_t s_kd_lock = PTHREAD_MUTEX_INITIALIZER;

static void get_slot_disambig_timings(uint8_t slot, const cJSON *btn_cfg, uint32_t *out_long_ms, uint32_t *out_double_ms) {
    uint32_t lms = KD_DEFAULT_LONG_MS;
    uint32_t dms = KD_DEFAULT_DOUBLE_MS;
    if (layer_slot_ok(slot)) {
        char path[64];
        snprintf(path, sizeof(path), "/data/harmony/remote_slot%u_config.json", slot);
        FILE *f = fopen(path, "r");
        if (f) {
            char buf[2048];
            size_t n = fread(buf, 1, sizeof(buf) - 1, f);
            buf[n] = '\0';
            fclose(f);
            cJSON *cfg = cJSON_Parse(buf);
            if (cfg) {
                cJSON *jl = cJSON_GetObjectItemCaseSensitive(cfg, "longPressMs");
                cJSON *jd = cJSON_GetObjectItemCaseSensitive(cfg, "doublePressMs");
                if (cJSON_IsNumber(jl) && jl->valueint > 0) lms = kd_clamp_long_ms(jl->valueint);
                if (cJSON_IsNumber(jd) && jd->valueint > 0) dms = kd_clamp_double_ms(jd->valueint);
                cJSON_Delete(cfg);
            }
        }
    }
    if (btn_cfg && cJSON_IsObject(btn_cfg)) {
        cJSON *jl = cJSON_GetObjectItemCaseSensitive(btn_cfg, "longPressMs");
        cJSON *jd = cJSON_GetObjectItemCaseSensitive(btn_cfg, "doublePressMs");
        if (cJSON_IsNumber(jl) && jl->valueint > 0) lms = kd_clamp_long_ms(jl->valueint);
        if (cJSON_IsNumber(jd) && jd->valueint > 0) dms = kd_clamp_double_ms(jd->valueint);
    }
    if (out_long_ms) *out_long_ms = lms;
    if (out_double_ms) *out_double_ms = dms;
}

/* use_layer 0: the lookup as if no layer were on, and the slot's layer is left as it is (a key
 * list of an activity that is not running, GET /api/activity-keys?activity=: layer_on_unlocked()
 * would turn the running activity's layer off) */
static cJSON *resolve_hard_btn_cfg_at_unlocked(uint8_t slot, const char *button_name, const char *dev_id,
                                               const char *act_id, unsigned long switches, int use_layer,
                                               char *out_numpad_dev, size_t numpad_sz, int *out_layer_on) {
    if (out_numpad_dev && numpad_sz) out_numpad_dev[0] = '\0';
    if (out_layer_on) *out_layer_on = 0;
    cJSON *map = get_remote_map_unlocked(slot);
    if (!map) return NULL;
    if (dev_id && dev_id[0]) {
        cJSON *devs = cJSON_GetObjectItemCaseSensitive(map, "devices");
        cJSON *dobj = (devs && cJSON_IsObject(devs)) ? cJSON_GetObjectItemCaseSensitive(devs, dev_id) : NULL;
        return (dobj && cJSON_IsObject(dobj)) ? cJSON_GetObjectItemCaseSensitive(dobj, button_name) : NULL;
    }
    cJSON *btn_cfg = NULL;
    int layer_on = use_layer ? layer_on_unlocked(slot, act_id, switches) : 0;
    if (out_layer_on) *out_layer_on = layer_on;
    if (layer_on) {
        cJSON *layers = cJSON_GetObjectItemCaseSensitive(map, "layers");
        const char *layer_key = s_layer_name[slot][0] ? s_layer_name[slot] : act_id;
        cJSON *layer = (layers && cJSON_IsObject(layers)) ? cJSON_GetObjectItemCaseSensitive(layers, layer_key) : NULL;
        if (layer && cJSON_IsObject(layer)) btn_cfg = cJSON_GetObjectItemCaseSensitive(layer, button_name);
    }
    cJSON *acts = cJSON_GetObjectItemCaseSensitive(map, "activities");
    if (!acts || !cJSON_IsObject(acts)) acts = map;
    cJSON *act_obj = (act_id[0] && strcmp(act_id, "-1") != 0)
                     ? cJSON_GetObjectItemCaseSensitive(acts, act_id) : NULL;
    if (!act_obj || !cJSON_IsObject(act_obj)) act_obj = NULL;
    if (!btn_cfg && act_obj) btn_cfg = cJSON_GetObjectItemCaseSensitive(act_obj, button_name);

    if (!btn_cfg && is_numpad_key_name(button_name)) {
        /* the activity's number pad, or the fallback's when the activity has no entry, or one that
         * holds only its navigation keys or device order (rf_map_entry_nav_only()): such an entry
         * binds nothing of its own, so a map keeps the number pad it had before they were added */
        cJSON *nd_src = (act_obj && !rf_map_entry_nav_only(act_obj)) ? act_obj : fallback_activity_obj(acts, map);
        cJSON *jnd_dis = nd_src ? cJSON_GetObjectItemCaseSensitive(nd_src, "numpadDisabled") : NULL;
        cJSON *jnd_dev = nd_src ? cJSON_GetObjectItemCaseSensitive(nd_src, "numpadDevice") : NULL;
        if (!(jnd_dis && cJSON_IsTrue(jnd_dis)) && jnd_dev && cJSON_IsString(jnd_dev) &&
            jnd_dev->valuestring[0] && device_known(jnd_dev->valuestring)) {
            if (out_numpad_dev && numpad_sz) snprintf(out_numpad_dev, numpad_sz, "%s", jnd_dev->valuestring);
        }
    }
    if (!btn_cfg && (!out_numpad_dev || !out_numpad_dev[0])) {
        cJSON *def_obj = fallback_activity_obj(acts, map);
        if (def_obj && cJSON_IsObject(def_obj)) btn_cfg = cJSON_GetObjectItemCaseSensitive(def_obj, button_name);
    }
    return btn_cfg;
}

static cJSON *resolve_hard_btn_cfg_unlocked(uint8_t slot, const char *button_name, const char *dev_id,
                                            const char *act_id, unsigned long switches,
                                            char *out_numpad_dev, size_t numpad_sz, int *out_layer_on) {
    return resolve_hard_btn_cfg_at_unlocked(slot, button_name, dev_id, act_id, switches, 1, out_numpad_dev, numpad_sz,
                                            out_layer_on);
}

static void lookup_hard_key_disambig_info_at(uint8_t slot, const char *button_name, const char *dev_id,
                                             const char *act_id, unsigned long switches,
                                             int *out_has_long, int *out_has_double,
                                             uint32_t *out_long_ms, uint32_t *out_double_ms) {
    int hl = 0, hd = 0;
    uint32_t lms = KD_DEFAULT_LONG_MS, dms = KD_DEFAULT_DOUBLE_MS;
    pthread_mutex_lock(&g_map_lock);
    char np[64] = {0};
    cJSON *btn_cfg = resolve_hard_btn_cfg_unlocked(slot, button_name, dev_id, act_id, switches, np, sizeof(np), NULL);
    if (btn_cfg && cJSON_IsObject(btn_cfg)) {
        hl = cJSON_IsObject(cJSON_GetObjectItemCaseSensitive(btn_cfg, "longPress")) ? 1 : 0;
        hd = cJSON_IsObject(cJSON_GetObjectItemCaseSensitive(btn_cfg, "doublePress")) ? 1 : 0;
    }
    get_slot_disambig_timings(slot, btn_cfg, &lms, &dms);
    pthread_mutex_unlock(&g_map_lock);
    if (out_has_long) *out_has_long = hl;
    if (out_has_double) *out_has_double = hd;
    if (out_long_ms) *out_long_ms = lms;
    if (out_double_ms) *out_double_ms = dms;
}

static int binding_has_explicit_short(const cJSON *b) {
    if (!b || !cJSON_IsObject(b)) return 0;
    const cJSON *ja = cJSON_GetObjectItemCaseSensitive(b, "action");
    if (!ja) ja = cJSON_GetObjectItemCaseSensitive(b, "type");
    if (cJSON_IsString(ja) && ja->valuestring[0]) return 1;
    if (cJSON_IsString(cJSON_GetObjectItemCaseSensitive(b, "command"))) return 1;
    if (cJSON_IsString(cJSON_GetObjectItemCaseSensitive(b, "commandId"))) return 1;
    return 0;
}

/* 1 when it turned the slot's layer on or off, 0 when it did nothing, -1 when it did nothing
 * because an activity switch is under way (the key is bound: pressed again later, it turns) */
static int apply_layer_toggle_unlocked(uint8_t slot, cJSON *btn_cfg, const char *act_id,
                                        unsigned long switches, int is_press, int layer_on,
                                        char *dev_id_buf, size_t dev_len,
                                        char *cmd_buf, size_t cmd_len,
                                        char *value_buf, size_t value_len) {
    if (value_buf && value_len) value_buf[0] = '\0';
    int running = act_id && act_id[0] && strcmp(act_id, "-1") != 0;
    if (!is_press || !layer_slot_ok(slot) || !running) return 0;

    cJSON *j_layer = cJSON_GetObjectItemCaseSensitive(btn_cfg, "layer");
    const char *target_layer = (j_layer && cJSON_IsString(j_layer)) ? j_layer->valuestring : "";
    if (!layer_name_ok(target_layer)) target_layer = "";

    int this_on = target_layer[0] ? (layer_on && strcmp(s_layer_name[slot], target_layer) == 0) : layer_on;
    if (!this_on && switch_under_way()) return -1;

    if (!this_on && target_layer[0]) {
        cJSON *map = get_remote_map_unlocked(slot);
        cJSON *layers = map ? cJSON_GetObjectItemCaseSensitive(map, "layers") : NULL;
        cJSON *lobj = (layers && cJSON_IsObject(layers)) ? cJSON_GetObjectItemCaseSensitive(layers, target_layer) : NULL;
        if (!lobj || !cJSON_IsObject(lobj)) return 0;
    }

    cJSON *send = cJSON_GetObjectItemCaseSensitive(btn_cfg, this_on ? "off" : "on");
    cJSON *j_sdev = (send && cJSON_IsObject(send)) ? cJSON_GetObjectItemCaseSensitive(send, "deviceId") : NULL;
    cJSON *j_scmd = (send && cJSON_IsObject(send)) ? cJSON_GetObjectItemCaseSensitive(send, "command") : NULL;
    if (j_sdev && cJSON_IsString(j_sdev)) snprintf(dev_id_buf, dev_len, "%s", j_sdev->valuestring);
    if (j_scmd && cJSON_IsString(j_scmd)) snprintf(cmd_buf, cmd_len, "%s", j_scmd->valuestring);
    if (!dev_id_buf[0] || !cmd_buf[0]) dev_id_buf[0] = cmd_buf[0] = '\0';
    else if (send && cJSON_IsObject(send)) rf_binding_value(send, value_buf, value_len);

    if (this_on) {
        s_layer_act[slot][0] = '\0';
        s_layer_name[slot][0] = '\0';
    } else {
        snprintf(s_layer_act[slot], sizeof(s_layer_act[slot]), "%s", act_id);
        snprintf(s_layer_name[slot], sizeof(s_layer_name[slot]), "%s", target_layer);
        s_layer_switches[slot] = switches;
    }
    printf("[*] RF key layer of slot %u %s%s%s in activity %s\n", slot,
           s_layer_act[slot][0] ? "on" : "off",
           s_layer_name[slot][0] ? ": " : "", s_layer_name[slot], act_id);
    layer_file_write_unlocked();
    return 1;
}

/* The home control keys: the Elite's lights, plugs and rocker. -1 for any other key */
static int home_key_index(const char *name) {
    static const char *const names[] = { "Ha1", "Ha2", "Ha3", "Ha4", "RockerUp", "RockerDown" };
    for (int i = 0; i < (int)(sizeof(names) / sizeof(names[0])); i++)
        if (strcmp(name, names[i]) == 0) return i;
    return -1;
}

/* Whether the page of dev_id has an entry for this home control key. It runs as it is stored, like a
 * key's outside the page: any device's command or another action, and nothing for one without. */
static int home_key_on_page(uint8_t slot, const char *button_name, const char *dev_id) {
    if (home_key_index(button_name) < 0) return 0;
    pthread_mutex_lock(&g_map_lock);
    int has = cJSON_IsObject(resolve_hard_btn_cfg_unlocked(slot, button_name, dev_id, "-1", 0, NULL, 0, NULL));
    pthread_mutex_unlock(&g_map_lock);
    return has;
}

static void run_remote_button_stage_at(uint8_t slot, const char *button_name, const char *action_state,
                                       kd_stage_t stage, const char *dev_id, uint64_t ts_ms,
                                       int has_snap, const char *snap_act_id, unsigned long snap_switches,
                                       char *out_dev, size_t out_dev_len, char *out_cmd, size_t out_cmd_len,
                                       char *out_cmd_id, size_t out_cmd_id_len,
                                       char *out_tr, size_t out_tr_len, char *out_plug, size_t out_plug_len,
                                       char *out_value, size_t out_value_len, rf_key_result_t *res) {
    if (out_value && out_value_len) out_value[0] = '\0';
    int is_press = (strcmp(action_state, "release") != 0);
    int is_tap = (strcmp(action_state, "tap") == 0);
    int first_press = (strcmp(action_state, "press") == 0 || is_tap);

    int own_entry = dev_id && dev_id[0] && home_key_on_page(slot, button_name, dev_id);
    if (strcmp(action_state, "press") == 0 || (!is_press && dev_id && dev_id[0] && !own_entry))
        held_drop(slot, button_name);

    int is_off = is_press && strcmp(button_name, "PowerOffActivity") == 0;
    if (is_off && stage == KD_STAGE_SHORT && (!first_press || (dev_id && dev_id[0]))) {
        if (first_press || !held_for_hold(slot, button_name, ts_ms)) {
            if (res) {
                held_keep_nothing(slot, button_name, ts_ms);
                res->kind = RF_KEY_ACTIVITY_STOP; /* hub_daemon stops it (rf_keymap.h) */
            } else {
                off_stops_activity(slot, button_name, ts_ms);
            }
            return;
        }
        if (dev_id && dev_id[0]) return;
    }

    if (dev_id && dev_id[0]) {
        if (stage == KD_STAGE_SHORT && !own_entry) {
            char matched_cmd_buf[64] = {0}, matched_cid_buf[32] = {0}, matched_tr_buf[16] = {0}, matched_plug_buf[64] = {0};
            char matched_value_buf[RF_VALUE_MAX] = {0};
            pthread_mutex_lock(&g_map_lock);
            cJSON *map = get_remote_map_unlocked(slot);
            bool found_map = lookup_device_fallback_cmd_ref(map, dev_id, button_name, matched_cmd_buf, sizeof(matched_cmd_buf),
                                                            matched_cid_buf, sizeof(matched_cid_buf),
                                                            matched_tr_buf, sizeof(matched_tr_buf),
                                                            matched_plug_buf, sizeof(matched_plug_buf),
                                                            matched_value_buf, sizeof(matched_value_buf));
            pthread_mutex_unlock(&g_map_lock);
            if (found_map) {
                snprintf(out_dev, out_dev_len, "%s", dev_id);
                snprintf(out_cmd, out_cmd_len, "%s", matched_cmd_buf);
                if (out_cmd_id && out_cmd_id_len) snprintf(out_cmd_id, out_cmd_id_len, "%s", matched_cid_buf);
                if (out_tr && out_tr_len) snprintf(out_tr, out_tr_len, "%s", matched_tr_buf);
                if (out_plug && out_plug_len) snprintf(out_plug, out_plug_len, "%s", matched_plug_buf);
                if (out_value && out_value_len) snprintf(out_value, out_value_len, "%s", matched_value_buf);
                return;
            }
            if (lookup_device_cache_cmd(dev_id, button_name, matched_cmd_buf, sizeof(matched_cmd_buf))) {
                snprintf(out_dev, out_dev_len, "%s", dev_id);
                snprintf(out_cmd, out_cmd_len, "%s", matched_cmd_buf);
            }
            return;
        }
        /* longPress / doublePress while browsing a device, and a home control key's own entry: look
         * up from devices.<dev_id>.<button> */
    }

    if (!first_press) {
        pthread_mutex_lock(&g_map_lock);
        held_key_t *h = held_for_frame_unlocked(slot, button_name, ts_ms);
        if (h) {
            if (h->dev[0] && h->cmd[0]) {
                HUB_LOG_DEV("RF Dispatch: IR/BT send -> dev=%s cmd=%s action=%s", h->dev, h->cmd, action_state);
                snprintf(out_dev, out_dev_len, "%s", h->dev);
                snprintf(out_cmd, out_cmd_len, "%s", h->cmd);
                if (out_cmd_id && out_cmd_id_len) snprintf(out_cmd_id, out_cmd_id_len, "%s", h->cmd_id);
                if (out_tr && out_tr_len) snprintf(out_tr, out_tr_len, "%s", h->tr);
                if (out_plug && out_plug_len) snprintf(out_plug, out_plug_len, "%s", h->plug);
                if (out_value && out_value_len) snprintf(out_value, out_value_len, "%s", h->value);
            }
            if (!is_press) h->button[0] = '\0';
            pthread_mutex_unlock(&g_map_lock);
            return;
        }
        pthread_mutex_unlock(&g_map_lock);
    }

    int pressed = is_press;
    int cache_hold = (strcmp(action_state, "press") == 0) || (strcmp(action_state, "hold") == 0);
    unsigned long switches = has_snap ? snap_switches : get_activity_switches();
    char act_id[32] = "-1";
    if (has_snap && snap_act_id) snprintf(act_id, sizeof(act_id), "%s", snap_act_id);
    else get_current_activity(act_id, sizeof(act_id));

    char act_type_buf[32] = {0}, dev_id_buf[64] = {0}, cmd_buf[64] = {0};
    char cmd_id_buf[32] = {0}, tr_buf[16] = {0}, plug_buf[64] = {0}, target_act_id_buf[64] = {0};
    char value_buf[RF_VALUE_MAX] = {0};
    char numpad_dev[64] = {0};
    int sleep_minutes = -1;
    int layer_on = 0, layer_turned = 0;

    pthread_mutex_lock(&g_map_lock);
    cJSON *btn_root = resolve_hard_btn_cfg_unlocked(slot, button_name, dev_id, act_id, switches, numpad_dev, sizeof(numpad_dev), &layer_on);
    cJSON *btn_cfg = btn_root;
    if (btn_root && stage == KD_STAGE_LONG) btn_cfg = cJSON_GetObjectItemCaseSensitive(btn_root, "longPress");
    else if (btn_root && stage == KD_STAGE_DOUBLE) btn_cfg = cJSON_GetObjectItemCaseSensitive(btn_root, "doublePress");

    if (is_off && stage == KD_STAGE_SHORT &&
        (!btn_cfg || (!binding_has_explicit_short(btn_cfg) &&
                      (cJSON_IsObject(cJSON_GetObjectItemCaseSensitive(btn_root, "longPress")) ||
                       cJSON_IsObject(cJSON_GetObjectItemCaseSensitive(btn_root, "doublePress")))))) {
        pthread_mutex_unlock(&g_map_lock);
        if (res) {
            held_keep_nothing(slot, button_name, ts_ms);
            res->kind = RF_KEY_ACTIVITY_STOP;
        } else {
            off_stops_activity(slot, button_name, ts_ms);
        }
        return;
    }

    if (stage == KD_STAGE_SHORT && numpad_dev[0] && !btn_cfg) {
        lookup_device_fallback_cmd_ref(get_remote_map_unlocked(slot), numpad_dev, button_name, cmd_buf, sizeof(cmd_buf),
                                       cmd_id_buf, sizeof(cmd_id_buf), tr_buf, sizeof(tr_buf), plug_buf, sizeof(plug_buf),
                                       value_buf, sizeof(value_buf));
    }

    if (btn_cfg && cJSON_IsObject(btn_cfg)) {
        cJSON *j_act = cJSON_GetObjectItemCaseSensitive(btn_cfg, "action");
        if (!j_act) j_act = cJSON_GetObjectItemCaseSensitive(btn_cfg, "type");
        if (j_act && cJSON_IsString(j_act)) strncpy(act_type_buf, j_act->valuestring, sizeof(act_type_buf) - 1);
    }

    if (btn_cfg && cJSON_IsObject(btn_cfg) && strcmp(act_type_buf, "layer_toggle") == 0) {
        layer_turned = apply_layer_toggle_unlocked(slot, btn_cfg, act_id, switches, pressed, layer_on,
                                    dev_id_buf, sizeof(dev_id_buf), cmd_buf, sizeof(cmd_buf),
                                    value_buf, sizeof(value_buf));
        snprintf(act_type_buf, sizeof(act_type_buf), "device_cmd");
    } else if (btn_cfg && cJSON_IsObject(btn_cfg)) {
        cJSON *j_dev = cJSON_GetObjectItemCaseSensitive(btn_cfg, "deviceId");
        if (!j_dev) j_dev = cJSON_GetObjectItemCaseSensitive(btn_cfg, "targetDevice");
        if (j_dev && cJSON_IsString(j_dev)) strncpy(dev_id_buf, j_dev->valuestring, sizeof(dev_id_buf) - 1);

        cJSON *j_cmd = cJSON_GetObjectItemCaseSensitive(btn_cfg, "command");
        if (j_cmd && cJSON_IsString(j_cmd)) strncpy(cmd_buf, j_cmd->valuestring, sizeof(cmd_buf) - 1);
        if (!dev_id_buf[0] && dev_id && dev_id[0] && cmd_buf[0]) {
            snprintf(dev_id_buf, sizeof(dev_id_buf), "%s", dev_id);
        }
        cJSON *j_cid = cJSON_GetObjectItemCaseSensitive(btn_cfg, "commandId");
        if (j_cid && cJSON_IsString(j_cid)) strncpy(cmd_id_buf, j_cid->valuestring, sizeof(cmd_id_buf) - 1);
        cJSON *j_tr = cJSON_GetObjectItemCaseSensitive(btn_cfg, "transport");
        if (j_tr && cJSON_IsString(j_tr)) strncpy(tr_buf, j_tr->valuestring, sizeof(tr_buf) - 1);
        cJSON *j_plug = cJSON_GetObjectItemCaseSensitive(btn_cfg, "plugin");
        if (j_plug && cJSON_IsString(j_plug)) strncpy(plug_buf, j_plug->valuestring, sizeof(plug_buf) - 1);
        rf_binding_value(btn_cfg, value_buf, sizeof(value_buf));

        cJSON *j_target_act = cJSON_GetObjectItemCaseSensitive(btn_cfg, "activityId");
        if (!j_target_act) j_target_act = cJSON_GetObjectItemCaseSensitive(btn_cfg, "targetActivity");
        if (j_target_act && cJSON_IsString(j_target_act)) {
            strncpy(target_act_id_buf, j_target_act->valuestring, sizeof(target_act_id_buf) - 1);
        } else if (dev_id_buf[0]) {
            snprintf(target_act_id_buf, sizeof(target_act_id_buf), "%s", dev_id_buf);
        }
        sleep_minutes = rf_sleep_binding_minutes(btn_cfg);
    }
    if (stage == KD_STAGE_SHORT && numpad_dev[0] && cmd_buf[0]) {
        snprintf(dev_id_buf, sizeof(dev_id_buf), "%s", numpad_dev);
        snprintf(act_type_buf, sizeof(act_type_buf), "device_cmd");
    }

    int is_cmd = (strcmp(act_type_buf, "device_cmd") == 0 || strcmp(act_type_buf, "command") == 0 ||
                  (act_type_buf[0] == '\0' && dev_id_buf[0] && cmd_buf[0]));
    int sends = is_cmd && dev_id_buf[0] && cmd_buf[0];
    if (cache_hold && (!numpad_dev[0] || sends)) {
        held_keep_unlocked(slot, button_name, sends ? dev_id_buf : "", sends ? cmd_buf : "",
                           sends ? cmd_id_buf : "", sends ? tr_buf : "", sends ? plug_buf : "",
                           sends ? value_buf : "", ts_ms);
    }
    pthread_mutex_unlock(&g_map_lock);

    if (stage == KD_STAGE_SHORT && numpad_dev[0] && !sends) {
        if (lookup_device_cache_cmd(numpad_dev, button_name, cmd_buf, sizeof(cmd_buf))) {
            snprintf(dev_id_buf, sizeof(dev_id_buf), "%s", numpad_dev);
            sends = 1;
        }
        if (cache_hold) {
            pthread_mutex_lock(&g_map_lock);
            held_keep_unlocked(slot, button_name, sends ? dev_id_buf : "", sends ? cmd_buf : "",
                               "", "", "", "", ts_ms);
            pthread_mutex_unlock(&g_map_lock);
        }
    }

    if (sends) {
        HUB_LOG_DEV("RF Dispatch: IR/BT send -> dev=%s cmd=%s action=%s", dev_id_buf, cmd_buf, action_state ? action_state : "press");
        snprintf(out_dev, out_dev_len, "%s", dev_id_buf);
        snprintf(out_cmd, out_cmd_len, "%s", cmd_buf);
        if (out_cmd_id && out_cmd_id_len) snprintf(out_cmd_id, out_cmd_id_len, "%s", cmd_id_buf);
        if (out_tr && out_tr_len) snprintf(out_tr, out_tr_len, "%s", tr_buf);
        if (out_plug && out_plug_len) snprintf(out_plug, out_plug_len, "%s", plug_buf);
        if (out_value && out_value_len) snprintf(out_value, out_value_len, "%s", value_buf);
    } else if (is_press && (strcmp(act_type_buf, "activity_start") == 0 || strcmp(act_type_buf, "change_activity") == 0) && target_act_id_buf[0]) {
        if (res) {
            /* an API key: hub_daemon runs what the binding asks for (rf_keymap.h) */
            res->kind = RF_KEY_ACTIVITY_START;
            snprintf(res->activity, sizeof(res->activity), "%s", target_act_id_buf);
        } else {
            char body[160], e_act[128];
            snprintf(body, sizeof(body), "{\"activity\":\"%s\"}", json_esc(e_act, sizeof(e_act), target_act_id_buf));
            printf("[*] RF Dispatch: Start activity -> id=%s\n", target_act_id_buf);
            http_post_local(DAEMON_PORT, "/api/activity", body);
        }
    } else if (is_press && (strcmp(act_type_buf, "activity_stop") == 0 || strcmp(act_type_buf, "poweroff") == 0)) {
        if (res) {
            res->kind = RF_KEY_ACTIVITY_STOP;
        } else {
            printf("[*] RF Dispatch: Stop activity (PowerOff)\n");
            http_post_local(DAEMON_PORT, "/api/poweroff", "{}");
        }
    } else if (is_press && strcmp(act_type_buf, "help") == 0) {
        if (res) {
            res->kind = RF_KEY_HELP;
        } else {
            printf("[*] RF Dispatch: Help for the running activity\n");
            http_post_local(DAEMON_PORT, "/api/activity/help", "{}");
        }
    } else if (is_press && strcmp(act_type_buf, "sleep_timer") == 0) {
        if (res && sleep_minutes >= 0) {
            res->kind = RF_KEY_SLEEP_TIMER;
            res->sleep_minutes = sleep_minutes;
        } else if (sleep_minutes >= 0) {
            post_sleep_timer(sleep_minutes, button_name);
        } else {
            printf("[*] RF Dispatch: %s opens the Sleep Timer screen on remotes that have it\n", button_name);
        }
    } else if (layer_turned > 0 && res) {
        res->kind = RF_KEY_LAYER;
    } else if (layer_turned < 0 && res) {
        res->switching = 1;
    }
}

/* Key channel to hub_daemon (hub_key_channel.h). Tests point it at their own socket. */
const char *g_rf_key_sock_path = HUB_KEY_SOCK;

/* Set by the dispatch thread while it sends a key that binds a longPress or a doublePress
 * (its "kd" on the key channel: the disambiguated path of GET /api/latency) */
static __thread int s_key_disambig;
/* The IR flags of the key frame the dispatch thread sends now (rf_event_t.ir_flags): "irSent"
 * and "irToggle" on the key channel */
static __thread uint8_t s_key_ir_flags;
/* and the key-down it decides, when that is before the decision ("kts" on the key channel: the
 * wait for the long or double press counts in the key's latency, "ts" stays the decision for
 * hub_daemon's stale check) */
static __thread uint64_t s_key_down_ms;
static uint32_t s_key_seq = 0;
static pthread_mutex_t s_key_seq_lock = PTHREAD_MUTEX_INITIALIZER;

/* One datagram to hub_daemon: 1 sent, 0 not taken (its queue stayed full for 200 ms),
 * -1 nobody reads the socket (an older hub_daemon, or none running) */
static int key_channel_send(const char *msg, size_t len) {
    int s = socket(AF_UNIX, SOCK_DGRAM, 0);
    if (s < 0) return -1;
    struct sockaddr_un sun;
    memset(&sun, 0, sizeof(sun));
    sun.sun_family = AF_UNIX;
    strncpy(sun.sun_path, g_rf_key_sock_path, sizeof(sun.sun_path) - 1);
    struct timeval tv = { .tv_sec = 0, .tv_usec = 200000 };
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    ssize_t n = sendto(s, msg, len, 0, (struct sockaddr *)&sun, sizeof(sun));
    int err = errno;
    close(s);
    if (n == (ssize_t)len) return 1;
    if (n < 0 && (err == ENOENT || err == ECONNREFUSED || err == ENOTDIR)) return -1;
    return 0;
}

/* screen_btn: the position of an on-screen button (its event's name is a command's, which may also
 * be a key's), -1 for a physical key */
static int send_key_event_ex(uint8_t slot, const char *button, const char *action,
                             const char *dev, const char *cmd, const char *cmd_id,
                             const char *tr, const char *plug, const char *value, uint64_t ts_ms,
                             int btn_event, const char *press_type, int screen_btn) {
    pthread_mutex_lock(&s_key_seq_lock);
    uint32_t seq = ++s_key_seq;
    pthread_mutex_unlock(&s_key_seq_lock);

    uint64_t dts_ms = get_monotonic_ms(); /* handed to the key channel (GET /api/latency) */
    cJSON *o = cJSON_CreateObject();
    if (!o) return -1;
    cJSON_AddNumberToObject(o, "seq", (double)seq);
    cJSON_AddNumberToObject(o, "ts", (double)ts_ms);
    cJSON_AddNumberToObject(o, "dts", (double)dts_ms);
    if (s_key_disambig) cJSON_AddNumberToObject(o, "kd", 1);
    if (s_key_down_ms && s_key_down_ms < ts_ms && (strcmp(action, "press") == 0 || strcmp(action, "tap") == 0))
        cJSON_AddNumberToObject(o, "kts", (double)s_key_down_ms);
    cJSON_AddNumberToObject(o, "slot", slot);
    cJSON_AddStringToObject(o, "button", button);
    cJSON_AddStringToObject(o, "action", action);
    if (btn_event) cJSON_AddBoolToObject(o, "buttonEvent", 1);
    if (screen_btn >= 0) cJSON_AddNumberToObject(o, "screenButton", screen_btn);
    /* the remote sent the IR code itself: hub_daemon sends on the Hub's own
     * ports only, with the toggle bit the remote sent */
    if (s_key_ir_flags & RF_FLAG_IR_SENT) {
        cJSON_AddBoolToObject(o, "irSent", 1);
        cJSON_AddNumberToObject(o, "irToggle", (s_key_ir_flags & RF_FLAG_IR_TOGGLE) ? 1 : 0);
    }
    if (press_type && press_type[0]) cJSON_AddStringToObject(o, "pressType", press_type);
    if (dev && dev[0] && ((cmd && cmd[0]) || (cmd_id && cmd_id[0]))) {
        cJSON_AddStringToObject(o, "deviceId", dev);
        if (cmd && cmd[0]) cJSON_AddStringToObject(o, "command", cmd);
        if (cmd_id && cmd_id[0]) cJSON_AddStringToObject(o, "commandId", cmd_id);
        if (tr && tr[0]) cJSON_AddStringToObject(o, "transport", tr);
        if (plug && plug[0]) cJSON_AddStringToObject(o, "plugin", plug);
        /* the binding's fixed value of a Home Assistant slider or select, or its "by" (12.4) */
        rf_value_to_json(o, value);
    }
    char *msg = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    if (!msg) return -1;
    /* hub_daemon reads at most HUB_KEY_MAX_DGRAM bytes: a longer event (long names and a value)
     * would be cut and dropped there, a release too. The caller sends it over REST instead. */
    if (strlen(msg) > HUB_KEY_MAX_DGRAM) {
        printf("[!] Key event %s %s #%u is %u bytes, over the key channel's %d: sent over REST\n",
               button, action, seq, (unsigned)strlen(msg), HUB_KEY_MAX_DGRAM);
        free(msg);
        return -1;
    }

    int is_release = (strcmp(action, "release") == 0);
    int rc = 0;
    for (int tries = 0; tries < (is_release ? 10 : 1); tries++) {
        rc = key_channel_send(msg, strlen(msg));
        if (rc != 0) break;
    }
    free(msg);
    if (rc == 1) return 0;
    if (rc == 0 && !is_release) {
        printf("[-] Key channel full: %s %s #%u dropped\n", button, action, seq);
        return 0;
    }
    return -1;
}

/* A command chosen on the remote's screen */
static int send_screen_event(uint8_t slot, const char *action, const char *dev, const char *cmd,
                             const char *cmd_id, const char *tr, const char *plug, const char *value,
                             uint64_t ts_ms, int screen_btn) {
    return send_key_event_ex(slot, cmd, action, dev, cmd, cmd_id, tr, plug, value, ts_ms, 0, NULL, screen_btn);
}

static const char *kd_out_action_str(kd_out_action_t a) {
    if (a == KD_OUT_PRESS) return "press";
    if (a == KD_OUT_HOLD) return "hold";
    if (a == KD_OUT_TAP) return "tap";
    return "release";
}

static const char *kd_stage_str(kd_stage_t st) {
    if (st == KD_STAGE_LONG) return "long";
    if (st == KD_STAGE_DOUBLE) return "double";
    return "short";
}

static void dispatch_hard_stage(uint8_t slot, const char *button_name, const char *action,
                                kd_stage_t stage, const char *dev_id, uint64_t ts_ms,
                                int has_snap, const char *snap_act_id, unsigned long snap_switches,
                                int btn_event, const char *press_type) {
    char mapped_dev[64] = {0};
    char mapped_cmd[64] = {0};
    char mapped_cid[32] = {0};
    char mapped_tr[16] = {0};
    char mapped_plug[64] = {0};
    char mapped_value[RF_VALUE_MAX] = {0};
    run_remote_button_stage_at(slot, button_name, action, stage, dev_id, ts_ms,
                               has_snap, snap_act_id, snap_switches,
                               mapped_dev, sizeof(mapped_dev),
                               mapped_cmd, sizeof(mapped_cmd), mapped_cid, sizeof(mapped_cid),
                               mapped_tr, sizeof(mapped_tr), mapped_plug, sizeof(mapped_plug),
                               mapped_value, sizeof(mapped_value), NULL);

    if (send_key_event_ex(slot, button_name, action, mapped_dev, mapped_cmd, mapped_cid,
                          mapped_tr, mapped_plug, mapped_value, ts_ms, btn_event, press_type, -1) == 0) return;

    char body[1024];
    char e_dev[128], e_cmd[128], e_act[32], e_btn[96], e_cid[64], e_tr[32], e_plug[96], e_value[RF_VALUE_MAX + 16];
    json_esc(e_dev, sizeof(e_dev), mapped_dev);
    json_esc(e_cmd, sizeof(e_cmd), mapped_cmd);
    json_esc(e_act, sizeof(e_act), action);
    json_esc(e_btn, sizeof(e_btn), button_name);
    json_esc(e_cid, sizeof(e_cid), mapped_cid);
    json_esc(e_tr, sizeof(e_tr), mapped_tr);
    json_esc(e_plug, sizeof(e_plug), mapped_plug);
    if (mapped_dev[0] && (mapped_cmd[0] || mapped_cid[0])) {
        /* origin, slot and button: the command came from this remote (12.4, 14.2) */
        snprintf(body, sizeof(body),
                 "{\"deviceId\":\"%s\",\"command\":\"%s\"%s%s%s%s%s%s%s%s%s%s,\"action\":\"%s\",\"origin\":\"remote\",\"slot\":%d,\"button\":\"%s\"}",
                 e_dev, e_cmd,
                 mapped_cid[0] ? ",\"commandId\":\"" : "", mapped_cid[0] ? e_cid : "", mapped_cid[0] ? "\"" : "",
                 mapped_tr[0] ? ",\"transport\":\"" : "", mapped_tr[0] ? e_tr : "", mapped_tr[0] ? "\"" : "",
                 mapped_plug[0] ? ",\"plugin\":\"" : "", mapped_plug[0] ? e_plug : "", mapped_plug[0] ? "\"" : "",
                 value_field(e_value, sizeof(e_value), mapped_value),
                 e_act, slot, e_btn);
        http_post_local(WEBUI_PORT, "/api/ir-send", body);
    }

    if (mapped_dev[0] && mapped_cmd[0]) {
        snprintf(body, sizeof(body),
                 "{\"button\":\"%s\",\"action\":\"%s\",\"source\":\"remote_rf\",\"slot\":%d,\"deviceId\":\"%s\",\"command\":\"%s\"}",
                 e_btn, e_act, slot, e_dev, e_cmd);
    } else {
        snprintf(body, sizeof(body),
                 "{\"button\":\"%s\",\"action\":\"%s\",\"source\":\"remote_rf\",\"slot\":%d}",
                 e_btn, e_act, slot);
    }
    http_post_local(DAEMON_PORT, "/api/button-press", body);
}

/* api NULL: a remote's screen button or favorite, its command sent on the key channel. api set
 * (rf_keymap_api_favorite()): the command is written there for the caller to send, and what the
 * button did */
static void dispatch_screen_stage(uint8_t slot, const char *act_or_dev, int btn_idx, int is_fav,
                                  kd_stage_t stage, const char *action, uint64_t ts_ms, rf_key_result_t *api) {
    char held_key[32];
    snprintf(held_key, sizeof(held_key), "#%c:%d:%.18s", is_fav ? 'F' : 'S', btn_idx, act_or_dev ? act_or_dev : "-1");
    int is_press = (strcmp(action, "release") != 0);
    int is_tap = (strcmp(action, "tap") == 0);
    int first_press = (strcmp(action, "press") == 0 || is_tap);
    int cache_hold = (strcmp(action, "press") == 0 || strcmp(action, "hold") == 0);

    if (strcmp(action, "press") == 0) held_drop(slot, held_key);

    char dev_id_buf[64] = {0}, cmd_buf[64] = {0}, cmd_id_buf[32] = {0}, tr_buf[16] = {0}, plug_buf[64] = {0};
    char value_buf[RF_VALUE_MAX] = {0};
    char act_type_buf[32] = {0}, target_act_id_buf[64] = {0};
    int sleep_minutes = -1;
    int sends = 0, layer_turned = 0;

    if (!first_press) {
        pthread_mutex_lock(&g_map_lock);
        held_key_t *h = held_for_frame_unlocked(slot, held_key, ts_ms);
        if (h) {
            if (h->dev[0] && h->cmd[0]) {
                snprintf(dev_id_buf, sizeof(dev_id_buf), "%s", h->dev);
                snprintf(cmd_buf, sizeof(cmd_buf), "%s", h->cmd);
                snprintf(cmd_id_buf, sizeof(cmd_id_buf), "%s", h->cmd_id);
                snprintf(tr_buf, sizeof(tr_buf), "%s", h->tr);
                snprintf(plug_buf, sizeof(plug_buf), "%s", h->plug);
                snprintf(value_buf, sizeof(value_buf), "%s", h->value);
                sends = 1;
            }
            if (!is_press) h->button[0] = '\0';
            pthread_mutex_unlock(&g_map_lock);
            goto emit_screen;
        }
        pthread_mutex_unlock(&g_map_lock);
    }

    pthread_mutex_lock(&g_map_lock);
    cJSON *map = get_remote_map_unlocked(slot);
    cJSON *acts = map ? cJSON_GetObjectItemCaseSensitive(map, "activities") : NULL;
    cJSON *aobj = (acts && cJSON_IsObject(acts) && act_or_dev) ? cJSON_GetObjectItemCaseSensitive(acts, act_or_dev) : NULL;
    cJSON *arr = aobj ? cJSON_GetObjectItemCaseSensitive(aobj, is_fav ? "favorites" : "screen_buttons") : NULL;
    cJSON *item = (arr && cJSON_IsArray(arr)) ? cJSON_GetArrayItem(arr, btn_idx) : NULL;
    cJSON *b = item;
    if (item && stage == KD_STAGE_LONG) b = cJSON_GetObjectItemCaseSensitive(item, "longPress");
    else if (item && stage == KD_STAGE_DOUBLE) b = cJSON_GetObjectItemCaseSensitive(item, "doublePress");

    if (b && cJSON_IsObject(b)) {
        cJSON *ja = cJSON_GetObjectItemCaseSensitive(b, "action");
        if (!ja) ja = cJSON_GetObjectItemCaseSensitive(b, "type");
        if (cJSON_IsString(ja)) snprintf(act_type_buf, sizeof(act_type_buf), "%s", ja->valuestring);

        if (strcmp(act_type_buf, "layer_toggle") == 0) {
            char cur_act[32] = "-1";
            pthread_mutex_unlock(&g_map_lock);
            get_current_activity(cur_act, sizeof(cur_act));
            unsigned long switches = get_activity_switches();
            pthread_mutex_lock(&g_map_lock);
            /* Re-resolve b after re-acquiring g_map_lock in case the map cache was invalidated. */
            map = get_remote_map_unlocked(slot);
            acts = map ? cJSON_GetObjectItemCaseSensitive(map, "activities") : NULL;
            aobj = (acts && cJSON_IsObject(acts) && act_or_dev) ? cJSON_GetObjectItemCaseSensitive(acts, act_or_dev) : NULL;
            arr = aobj ? cJSON_GetObjectItemCaseSensitive(aobj, is_fav ? "favorites" : "screen_buttons") : NULL;
            item = (arr && cJSON_IsArray(arr)) ? cJSON_GetArrayItem(arr, btn_idx) : NULL;
            b = item;
            if (item && stage == KD_STAGE_LONG) b = cJSON_GetObjectItemCaseSensitive(item, "longPress");
            else if (item && stage == KD_STAGE_DOUBLE) b = cJSON_GetObjectItemCaseSensitive(item, "doublePress");
            if (b && cJSON_IsObject(b)) {
                int layer_on = layer_on_unlocked(slot, cur_act, switches);
                layer_turned = apply_layer_toggle_unlocked(slot, b, cur_act, switches, is_press, layer_on,
                                            dev_id_buf, sizeof(dev_id_buf), cmd_buf, sizeof(cmd_buf),
                                            value_buf, sizeof(value_buf));
            }
            snprintf(act_type_buf, sizeof(act_type_buf), "device_cmd");
        } else {
            cJSON *jdev = cJSON_GetObjectItemCaseSensitive(b, "deviceId");
            if (!jdev) jdev = cJSON_GetObjectItemCaseSensitive(b, "targetDevice");
            cJSON *jcmd = cJSON_GetObjectItemCaseSensitive(b, "command");
            cJSON *jcid = cJSON_GetObjectItemCaseSensitive(b, "commandId");
            cJSON *jtr = cJSON_GetObjectItemCaseSensitive(b, "transport");
            cJSON *jplug = cJSON_GetObjectItemCaseSensitive(b, "plugin");
            cJSON *jtact = cJSON_GetObjectItemCaseSensitive(b, "activityId");
            if (!jtact) jtact = cJSON_GetObjectItemCaseSensitive(b, "targetActivity");
            if (cJSON_IsString(jdev)) snprintf(dev_id_buf, sizeof(dev_id_buf), "%s", jdev->valuestring);
            if (cJSON_IsString(jcmd)) snprintf(cmd_buf, sizeof(cmd_buf), "%s", jcmd->valuestring);
            if (cJSON_IsString(jcid)) snprintf(cmd_id_buf, sizeof(cmd_id_buf), "%s", jcid->valuestring);
            if (cJSON_IsString(jtr)) snprintf(tr_buf, sizeof(tr_buf), "%s", jtr->valuestring);
            if (cJSON_IsString(jplug)) snprintf(plug_buf, sizeof(plug_buf), "%s", jplug->valuestring);
            if (cJSON_IsString(jtact)) snprintf(target_act_id_buf, sizeof(target_act_id_buf), "%s", jtact->valuestring);
            else if (dev_id_buf[0]) snprintf(target_act_id_buf, sizeof(target_act_id_buf), "%s", dev_id_buf);
            rf_binding_value(b, value_buf, sizeof(value_buf));
            sleep_minutes = rf_sleep_binding_minutes(b);
        }
    }
    int is_cmd = (strcmp(act_type_buf, "device_cmd") == 0 || strcmp(act_type_buf, "command") == 0 ||
                  (act_type_buf[0] == '\0' && dev_id_buf[0] && cmd_buf[0]));
    sends = is_cmd && dev_id_buf[0] && cmd_buf[0];
    if (cache_hold) {
        held_keep_unlocked(slot, held_key, sends ? dev_id_buf : "", sends ? cmd_buf : "",
                           sends ? cmd_id_buf : "", sends ? tr_buf : "", sends ? plug_buf : "",
                           sends ? value_buf : "", ts_ms);
    }
    pthread_mutex_unlock(&g_map_lock);

emit_screen:
    if (sends && api) {
        api->kind = RF_KEY_COMMAND;
        snprintf(api->dev, sizeof(api->dev), "%s", dev_id_buf);
        snprintf(api->cmd, sizeof(api->cmd), "%s", cmd_buf);
        snprintf(api->cmd_id, sizeof(api->cmd_id), "%s", cmd_id_buf);
        snprintf(api->tr, sizeof(api->tr), "%s", tr_buf);
        snprintf(api->plug, sizeof(api->plug), "%s", plug_buf);
        snprintf(api->value, sizeof(api->value), "%s", value_buf);
    } else if (sends) {
        if (send_screen_event(slot, action, dev_id_buf, cmd_buf, cmd_id_buf, tr_buf, plug_buf, value_buf, ts_ms, btn_idx) != 0) {
            char body[1088], e_dev[192], e_cmd[192], e_cid[64], e_tr[32], e_plug[96], e_act[32], e_value[RF_VALUE_MAX + 16];
            snprintf(body, sizeof(body),
                     "{\"deviceId\":\"%s\",\"command\":\"%s\"%s%s%s%s%s%s%s%s%s%s,\"action\":\"%s\",\"live\":true,"
                     "\"origin\":\"remote\",\"slot\":%d,\"button\":\"%s\"}",
                     json_esc(e_dev, sizeof(e_dev), dev_id_buf),
                     json_esc(e_cmd, sizeof(e_cmd), cmd_buf),
                     cmd_id_buf[0] ? ",\"commandId\":\"" : "", cmd_id_buf[0] ? json_esc(e_cid, sizeof(e_cid), cmd_id_buf) : "", cmd_id_buf[0] ? "\"" : "",
                     tr_buf[0] ? ",\"transport\":\"" : "", tr_buf[0] ? json_esc(e_tr, sizeof(e_tr), tr_buf) : "", tr_buf[0] ? "\"" : "",
                     plug_buf[0] ? ",\"plugin\":\"" : "", plug_buf[0] ? json_esc(e_plug, sizeof(e_plug), plug_buf) : "", plug_buf[0] ? "\"" : "",
                     value_field(e_value, sizeof(e_value), value_buf),
                     json_esc(e_act, sizeof(e_act), action), slot, e_cmd);
            http_post_local(WEBUI_PORT, "/api/ir-send", body);
        }
    } else if (is_press && (strcmp(act_type_buf, "activity_start") == 0 || strcmp(act_type_buf, "change_activity") == 0) && target_act_id_buf[0]) {
        if (api) {
            api->kind = RF_KEY_ACTIVITY_START; /* hub_daemon starts it (rf_keymap.h) */
            snprintf(api->activity, sizeof(api->activity), "%s", target_act_id_buf);
        } else {
            char body[160], e_act[128];
            snprintf(body, sizeof(body), "{\"activity\":\"%s\"}", json_esc(e_act, sizeof(e_act), target_act_id_buf));
            http_post_local(DAEMON_PORT, "/api/activity", body);
        }
    } else if (is_press && (strcmp(act_type_buf, "activity_stop") == 0 || strcmp(act_type_buf, "poweroff") == 0)) {
        if (api) api->kind = RF_KEY_ACTIVITY_STOP;
        else http_post_local(DAEMON_PORT, "/api/poweroff", "{}");
    } else if (is_press && strcmp(act_type_buf, "help") == 0) {
        if (api) api->kind = RF_KEY_HELP;
        else http_post_local(DAEMON_PORT, "/api/activity/help", "{}");
    } else if (is_press && strcmp(act_type_buf, "sleep_timer") == 0 && sleep_minutes >= 0) {
        if (api) {
            api->kind = RF_KEY_SLEEP_TIMER;
            api->sleep_minutes = sleep_minutes;
        } else {
            post_sleep_timer(sleep_minutes, held_key);
        }
    } else if (layer_turned > 0 && api) {
        api->kind = RF_KEY_LAYER;
    } else if (layer_turned < 0 && api) {
        api->switching = 1;
    }
}

static rf_long_press_cb_t s_long_press_cb;
void rf_keymap_on_long_press(rf_long_press_cb_t cb) { s_long_press_cb = cb; }

/* The start of a long press, not its holds and release. Not for KD_OUT_TAP either (the key was let go
 * past the threshold before the tick saw it): the long action runs, but the pulse says "you can let
 * go now", and the key is up already. */
static void note_long_press(const kd_emit_t *em, const char *button) {
    if (s_long_press_cb && em->stage == KD_STAGE_LONG && em->action == KD_OUT_PRESS)
        s_long_press_cb(em->slot, button);
}

static void dispatch_stage_emit_run(const kd_emit_t *em, int has_snap, const char *snap_act_id,
                                    unsigned long snap_switches);

static void dispatch_stage_emit_snap(const kd_emit_t *em, int has_snap, const char *snap_act_id, unsigned long snap_switches) {
    if (!em) return;
    s_key_down_ms = em->down_ts_ms;
    dispatch_stage_emit_run(em, has_snap, snap_act_id, snap_switches);
    s_key_down_ms = 0;
}

static void dispatch_stage_emit_run(const kd_emit_t *em, int has_snap, const char *snap_act_id,
                                    unsigned long snap_switches) {
    const char *act_str = kd_out_action_str(em->action);
    if (em->ctx[0] == 'S' || em->ctx[0] == 'F') {
        int is_fav = (em->ctx[0] == 'F');
        int btn_idx = 0;
        const char *p = em->ctx + 2;
        const char *bar = strchr(p, '|');
        char act_or_dev[32] = {0};
        if (bar) {
            size_t len = (size_t)(bar - p);
            if (len >= sizeof(act_or_dev)) len = sizeof(act_or_dev) - 1;
            memcpy(act_or_dev, p, len);
            btn_idx = atoi(bar + 1);
        }
        note_long_press(em, NULL);
        dispatch_screen_stage(em->slot, act_or_dev, btn_idx, is_fav, em->stage, act_str, em->ts_ms, NULL);
        return;
    }
    const char *dev_id = (strncmp(em->ctx, "H|", 2) == 0) ? em->ctx + 2 : "";
    const char *bar = strrchr(em->key, '@');
    char btn_name[64];
    if (bar && dev_id[0]) {
        size_t len = (size_t)(bar - em->key);
        if (len >= sizeof(btn_name)) len = sizeof(btn_name) - 1;
        memcpy(btn_name, em->key, len);
        btn_name[len] = '\0';
    } else {
        snprintf(btn_name, sizeof(btn_name), "%s", em->key);
    }
    note_long_press(em, btn_name);
    int btn_event = (em->action == KD_OUT_TAP) ? 1 : 0;
    const char *press_type = (em->action == KD_OUT_TAP || em->stage != KD_STAGE_SHORT) ? kd_stage_str(em->stage) : NULL;
    dispatch_hard_stage(em->slot, btn_name, act_str, em->stage, dev_id, em->ts_ms,
                        has_snap, snap_act_id, snap_switches, btn_event, press_type);
}

static void dispatch_stage_emit(const kd_emit_t *em) {
    dispatch_stage_emit_snap(em, 0, NULL, 0);
}

void rf_keymap_tick_disambig(void) {
    kd_emit_t emits[16];
    pthread_mutex_lock(&s_kd_lock);
    int n = kd_tick(&s_kd_table, get_monotonic_ms(), emits, 16);
    pthread_mutex_unlock(&s_kd_lock);
    s_key_disambig = 1; /* only a key with a longPress or a doublePress waits for the tick */
    for (int i = 0; i < n; i++) {
        dispatch_stage_emit(&emits[i]);
    }
    s_key_disambig = 0;
}

/* Whether a home control key pressed on the page of dev_id acts as it does outside the page: the
 * page has no entry for it and the device no command of its name. A key that asks for a confirm
 * does not: on a device page the remote knows only that page's confirm keys (RF_MSG_CONFIRM_KEY
 * "d:<id>"), so it did not ask. */
static int home_key_leaves_page(uint8_t slot, const char *button_name, const char *dev_id) {
    char cmd[64], np[64], act[32] = "-1";
    if (lookup_device_cache_cmd(dev_id, button_name, cmd, sizeof(cmd))) return 0;
    unsigned long switches = get_activity_switches();
    get_current_activity(act, sizeof(act));
    pthread_mutex_lock(&g_map_lock);
    cJSON *map = get_remote_map_unlocked(slot);
    cJSON *devs = map ? cJSON_GetObjectItemCaseSensitive(map, "devices") : NULL;
    cJSON *page = devs ? cJSON_GetObjectItemCaseSensitive(devs, dev_id) : NULL;
    int leaves = !(page && cJSON_GetObjectItemCaseSensitive(page, button_name));
    if (leaves) {
        cJSON *b = resolve_hard_btn_cfg_unlocked(slot, button_name, NULL, act, switches, np, sizeof(np), NULL);
        leaves = b && !cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(b, "confirm"));
    }
    pthread_mutex_unlock(&g_map_lock);
    return leaves;
}

/* The device a key is for: dev_id, the page the remote has open, or NULL for a home control key
 * that acts as outside the page. A home control key's is decided at the press, for its hold and
 * release too, whatever page is open by then. */
static const char *key_page_device(uint8_t slot, const char *button_name, const char *dev_id, kd_ev_t ev) {
    /* the dispatch thread's own */
    static struct { bool known; char page[64]; } s_home_key[MAX_PAIRED_REMOTES + 1][6];
    int k = home_key_index(button_name);
    if (k < 0 || !layer_slot_ok(slot)) return dev_id;
    if (ev == KD_EV_PRESS || !s_home_key[slot][k].known) {
        int stays = dev_id && dev_id[0] && !home_key_leaves_page(slot, button_name, dev_id);
        snprintf(s_home_key[slot][k].page, sizeof(s_home_key[slot][k].page), "%s", stays ? dev_id : "");
    }
    s_home_key[slot][k].known = ev != KD_EV_RELEASE;
    return s_home_key[slot][k].page[0] ? s_home_key[slot][k].page : NULL;
}

/* Sends a key: the mapped device command and the button event, as one event on the key
 * channel. ts_ms is when hub_rf received the key (hub_daemon skips a stale press or hold). */
static void dispatch_remote_button_run(uint8_t slot, const char *button_name, const char *action_state,
                                       const char *dev_id, uint64_t ts_ms) {
    const char *action = action_state ? action_state : "press";
    kd_ev_t ev = (strcmp(action, "press") == 0) ? KD_EV_PRESS
               : (strcmp(action, "hold") == 0) ? KD_EV_HOLD : KD_EV_RELEASE;
    dev_id = key_page_device(slot, button_name, dev_id, ev);
    char kd_key[64];
    if (dev_id && dev_id[0]) snprintf(kd_key, sizeof(kd_key), "%.40s@%.20s", button_name, dev_id);
    else snprintf(kd_key, sizeof(kd_key), "%s", button_name);
    char ctx[128];
    snprintf(ctx, sizeof(ctx), "H|%s", dev_id ? dev_id : "");

    int has_long = 0, has_double = 0;
    uint32_t long_ms = KD_DEFAULT_LONG_MS, double_ms = KD_DEFAULT_DOUBLE_MS;
    int have_existing = 0;
    if (ev != KD_EV_PRESS) {
        pthread_mutex_lock(&s_kd_lock);
        kd_entry_t *existing = kd_find_entry(&s_kd_table, slot, kd_key);
        if (existing) {
            has_long = existing->has_long;
            has_double = existing->has_double;
            long_ms = existing->long_ms;
            double_ms = existing->double_ms;
            have_existing = 1;
        }
        pthread_mutex_unlock(&s_kd_lock);
    }

    int has_snap = 0;
    char snap_act[32] = "-1";
    unsigned long snap_switches = 0;
    if (!have_existing) {
        snap_switches = get_activity_switches();
        get_current_activity(snap_act, sizeof(snap_act));
        has_snap = 1;
        lookup_hard_key_disambig_info_at(slot, button_name, dev_id, snap_act, snap_switches,
                                          &has_long, &has_double, &long_ms, &double_ms);
    }

    s_key_disambig = has_long || has_double;
    if (!has_long && !has_double && !have_existing && ev != KD_EV_PRESS) {
        dispatch_hard_stage(slot, button_name, action, KD_STAGE_SHORT, dev_id, ts_ms,
                            has_snap, snap_act, snap_switches, 0, NULL);
        return;
    }

    kd_emit_t emits[4];
    pthread_mutex_lock(&s_kd_lock);
    int n = kd_on_event(&s_kd_table, slot, kd_key, ev, has_long, has_double, long_ms, double_ms, ts_ms, ctx, emits, 4);
    pthread_mutex_unlock(&s_kd_lock);

    if (n == 0 && ev == KD_EV_RELEASE && !has_long && !has_double) {
        dispatch_hard_stage(slot, button_name, "release", KD_STAGE_SHORT, dev_id, ts_ms,
                            has_snap, snap_act, snap_switches, 0, NULL);
        return;
    }
    for (int i = 0; i < n; i++) {
        dispatch_stage_emit_snap(&emits[i], has_snap, snap_act, snap_switches);
    }
}

static void dispatch_remote_button_at(uint8_t slot, const char *button_name, const char *action_state,
                                      const char *dev_id, uint64_t ts_ms) {
    dispatch_remote_button_run(slot, button_name, action_state, dev_id, ts_ms);
    s_key_disambig = 0;
}

void dispatch_remote_button(uint8_t slot, const char *button_name, const char *action_state, const char *dev_id) {
    dispatch_remote_button_at(slot, button_name, action_state, dev_id, get_monotonic_ms());
}

typedef enum {
    RF_EV_NONE = 0,
    RF_EV_BUTTON,
    RF_EV_DEVICE_CMD,
    RF_EV_ACTIVITY,
    RF_EV_SCREEN_BTN
} rf_ev_kind_t;

typedef struct {
    rf_ev_kind_t kind;
    uint8_t slot;
    char param1[64];
    char param2[64];
    char param3[32];
    char tr[16];
    char plug[64];
    char value[RF_VALUE_MAX]; /* a screen button's fixed value (RF_EV_DEVICE_CMD), "" for none */
    char action[12]; /* RF_EV_DEVICE_CMD action: "tap", "press", "hold", "release" */
    int btn_idx; /* the on-screen button; -1: not known (a tap, which gives no button event) */
    int is_fav;
    uint64_t ts_ms; /* when the key or the screen button came in (RF_EV_BUTTON, RF_EV_DEVICE_CMD) */
    uint8_t ir_flags; /* RF_FLAG_IR_SENT | RF_FLAG_IR_TOGGLE of the key frame (g_rf_key_ir_flags) */
} rf_event_t;

__thread uint64_t g_rf_key_rx_ms;
__thread uint8_t g_rf_key_ir_flags;

/* When the key being queued came in: the read of its RF packet on the receive thread
 * (g_rf_key_rx_ms), else now */
static uint64_t rf_key_rx_ms(void) {
    return g_rf_key_rx_ms ? g_rf_key_rx_ms : get_monotonic_ms();
}

#define RF_QUEUE_SIZE 64
static rf_event_t g_rf_queue[RF_QUEUE_SIZE];
static int g_rf_q_head = 0;
static int g_rf_q_tail = 0;
static pthread_mutex_t g_rf_q_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_rf_q_cond = PTHREAD_COND_INITIALIZER;

/* Wakes the dispatch worker when an event is queued: the worker sleeps in poll() on the read
 * end, the enqueue functions write a byte to the other end */
static int s_wake_pipe[2] = { -1, -1 };

static void rf_queue_wake_init(void) {
    if (s_wake_pipe[0] >= 0) return;
    if (pipe(s_wake_pipe) != 0) {
        s_wake_pipe[0] = s_wake_pipe[1] = -1;
        return;
    }
    for (int i = 0; i < 2; i++) {
        fcntl(s_wake_pipe[i], F_SETFL, fcntl(s_wake_pipe[i], F_GETFL, 0) | O_NONBLOCK);
        fcntl(s_wake_pipe[i], F_SETFD, FD_CLOEXEC);
    }
}

static void rf_queue_wake(void) {
    if (s_wake_pipe[1] >= 0) {
        ssize_t w = write(s_wake_pipe[1], "k", 1);
        (void)w; /* a full pipe already holds a wake-up */
    }
}

void enqueue_remote_button(uint8_t slot, const char *name, const char *action, const char *dev_id) {
    pthread_mutex_lock(&g_rf_q_mutex);
    if (action && strcmp(action, "release") == 0) {
        /* On button release, purge the queued hold repeats of this button to stop runaway
         * execution. The press stays: a quick tap whose release came in before its press was
         * sent used to lose the press, and the key did nothing. */
        int purged = 0;
        int i = g_rf_q_tail;
        while (i != g_rf_q_head) {
            if (g_rf_queue[i].kind == RF_EV_BUTTON && g_rf_queue[i].slot == slot &&
                strcmp(g_rf_queue[i].param2, "hold") == 0 &&
                strcmp(g_rf_queue[i].param1, name ? name : "") == 0) {
                g_rf_queue[i].kind = RF_EV_NONE;
                purged++;
            }
            i = (i + 1) % RF_QUEUE_SIZE;
        }
        if (purged > 0) {
            RF_LOG(LOG_LEVEL_DEV, "[*] Purged %d queued hold repeats on release of %s\n", purged, name ? name : "");
        }
    }
    int next = (g_rf_q_head + 1) % RF_QUEUE_SIZE;
    if (next != g_rf_q_tail) {
        g_rf_queue[g_rf_q_head].kind = RF_EV_BUTTON;
        g_rf_queue[g_rf_q_head].slot = slot;
        strncpy(g_rf_queue[g_rf_q_head].param1, name ? name : "", sizeof(g_rf_queue[0].param1) - 1);
        g_rf_queue[g_rf_q_head].param1[sizeof(g_rf_queue[0].param1) - 1] = '\0';
        strncpy(g_rf_queue[g_rf_q_head].param2, action ? action : "", sizeof(g_rf_queue[0].param2) - 1);
        g_rf_queue[g_rf_q_head].param2[sizeof(g_rf_queue[0].param2) - 1] = '\0';
        strncpy(g_rf_queue[g_rf_q_head].param3, dev_id ? dev_id : "", sizeof(g_rf_queue[0].param3) - 1);
        g_rf_queue[g_rf_q_head].param3[sizeof(g_rf_queue[0].param3) - 1] = '\0';
        g_rf_queue[g_rf_q_head].ts_ms = rf_key_rx_ms();
        g_rf_queue[g_rf_q_head].ir_flags = g_rf_key_ir_flags;
        g_rf_q_head = next;
        pthread_cond_signal(&g_rf_q_cond);
        rf_queue_wake();
    } else {
        printf("[-] Warning: RF dispatch queue overflow!\n");
    }
    pthread_mutex_unlock(&g_rf_q_mutex);
}

void enqueue_remote_screen_button(uint8_t slot, const char *act_or_dev, int btn_idx, int is_fav, const char *action) {
    pthread_mutex_lock(&g_rf_q_mutex);
    if (action && strcmp(action, "release") == 0) {
        int i = g_rf_q_tail;
        while (i != g_rf_q_head) {
            if (g_rf_queue[i].kind == RF_EV_SCREEN_BTN && g_rf_queue[i].slot == slot &&
                g_rf_queue[i].btn_idx == btn_idx && g_rf_queue[i].is_fav == is_fav &&
                strcmp(g_rf_queue[i].param2, "hold") == 0 &&
                strcmp(g_rf_queue[i].param1, act_or_dev ? act_or_dev : "") == 0) {
                g_rf_queue[i].kind = RF_EV_NONE;
            }
            i = (i + 1) % RF_QUEUE_SIZE;
        }
    }
    int next = (g_rf_q_head + 1) % RF_QUEUE_SIZE;
    if (next != g_rf_q_tail) {
        g_rf_queue[g_rf_q_head].kind = RF_EV_SCREEN_BTN;
        g_rf_queue[g_rf_q_head].slot = slot;
        snprintf(g_rf_queue[g_rf_q_head].param1, sizeof(g_rf_queue[0].param1), "%s", act_or_dev ? act_or_dev : "-1");
        snprintf(g_rf_queue[g_rf_q_head].param2, sizeof(g_rf_queue[0].param2), "%s", action ? action : "tap");
        g_rf_queue[g_rf_q_head].param3[0] = '\0';
        g_rf_queue[g_rf_q_head].tr[0] = '\0';
        g_rf_queue[g_rf_q_head].plug[0] = '\0';
        g_rf_queue[g_rf_q_head].btn_idx = btn_idx;
        g_rf_queue[g_rf_q_head].is_fav = is_fav;
        g_rf_queue[g_rf_q_head].ts_ms = rf_key_rx_ms();
        g_rf_queue[g_rf_q_head].ir_flags = g_rf_key_ir_flags;
        g_rf_q_head = next;
        pthread_cond_signal(&g_rf_q_cond);
        rf_queue_wake();
    }
    pthread_mutex_unlock(&g_rf_q_mutex);
}

void enqueue_remote_device_cmd_ref(const char *dev_id, const char *cmd, const char *cmd_id,
                                   const char *tr, const char *plug) {
    enqueue_remote_device_cmd_slot(1, dev_id, cmd, cmd_id, tr, plug, NULL);
}

void enqueue_remote_device_cmd_action(uint8_t slot, const char *dev_id, const char *cmd, const char *cmd_id,
                                      const char *tr, const char *plug, const char *value, const char *action,
                                      int screen_btn) {
    if (!dev_id || !cmd) return;
    const char *act = (action && action[0]) ? action : "tap";
    pthread_mutex_lock(&g_rf_q_mutex);
    if (strcmp(act, "release") == 0) {
        int i = g_rf_q_tail;
        while (i != g_rf_q_head) {
            if (g_rf_queue[i].kind == RF_EV_DEVICE_CMD && g_rf_queue[i].slot == slot &&
                strcmp(g_rf_queue[i].action, "hold") == 0 &&
                strcmp(g_rf_queue[i].param1, dev_id) == 0 &&
                strcmp(g_rf_queue[i].param2, cmd) == 0) {
                g_rf_queue[i].kind = RF_EV_NONE;
            }
            i = (i + 1) % RF_QUEUE_SIZE;
        }
    }
    int next = (g_rf_q_head + 1) % RF_QUEUE_SIZE;
    if (next != g_rf_q_tail) {
        g_rf_queue[g_rf_q_head].kind = RF_EV_DEVICE_CMD;
        g_rf_queue[g_rf_q_head].slot = slot;
        snprintf(g_rf_queue[g_rf_q_head].value, sizeof(g_rf_queue[0].value), "%s", value ? value : "");
        snprintf(g_rf_queue[g_rf_q_head].action, sizeof(g_rf_queue[0].action), "%s", act);
        g_rf_queue[g_rf_q_head].btn_idx = screen_btn;
        strncpy(g_rf_queue[g_rf_q_head].param1, dev_id, sizeof(g_rf_queue[0].param1) - 1);
        g_rf_queue[g_rf_q_head].param1[sizeof(g_rf_queue[0].param1) - 1] = '\0';
        strncpy(g_rf_queue[g_rf_q_head].param2, cmd, sizeof(g_rf_queue[0].param2) - 1);
        g_rf_queue[g_rf_q_head].param2[sizeof(g_rf_queue[0].param2) - 1] = '\0';
        strncpy(g_rf_queue[g_rf_q_head].param3, cmd_id ? cmd_id : "", sizeof(g_rf_queue[0].param3) - 1);
        g_rf_queue[g_rf_q_head].param3[sizeof(g_rf_queue[0].param3) - 1] = '\0';
        snprintf(g_rf_queue[g_rf_q_head].tr, sizeof(g_rf_queue[0].tr), "%s", tr ? tr : "");
        snprintf(g_rf_queue[g_rf_q_head].plug, sizeof(g_rf_queue[0].plug), "%s", plug ? plug : "");
        g_rf_queue[g_rf_q_head].ts_ms = rf_key_rx_ms();
        g_rf_queue[g_rf_q_head].ir_flags = g_rf_key_ir_flags;
        g_rf_q_head = next;
        pthread_cond_signal(&g_rf_q_cond);
        rf_queue_wake();
    } else {
        printf("[-] Warning: RF dispatch queue overflow on dev_cmd!\n");
    }
    pthread_mutex_unlock(&g_rf_q_mutex);
}

void enqueue_remote_device_cmd_slot(uint8_t slot, const char *dev_id, const char *cmd, const char *cmd_id,
                                    const char *tr, const char *plug, const char *value) {
    enqueue_remote_device_cmd_action(slot, dev_id, cmd, cmd_id, tr, plug, value, "tap", -1);
}

void enqueue_remote_device_cmd_id(const char *dev_id, const char *cmd, const char *cmd_id) {
    enqueue_remote_device_cmd_ref(dev_id, cmd, cmd_id, NULL, NULL);
}

void enqueue_remote_device_cmd(const char *dev_id, const char *cmd) {
    enqueue_remote_device_cmd_id(dev_id, cmd, NULL);
}

static void enqueue_activity_kind(const char *act_id, const char *how) {
    if (!act_id) return;
    pthread_mutex_lock(&g_rf_q_mutex);
    int next = (g_rf_q_head + 1) % RF_QUEUE_SIZE;
    if (next != g_rf_q_tail) {
        g_rf_queue[g_rf_q_head].kind = RF_EV_ACTIVITY;
        g_rf_queue[g_rf_q_head].slot = 1;
        strncpy(g_rf_queue[g_rf_q_head].param1, act_id, sizeof(g_rf_queue[0].param1) - 1);
        g_rf_queue[g_rf_q_head].param1[sizeof(g_rf_queue[0].param1) - 1] = '\0';
        /* "" a switch or a stop, "restart" a restart of the running activity, "resend_off" a stop
         * that sends the power offs again while off */
        snprintf(g_rf_queue[g_rf_q_head].param2, sizeof(g_rf_queue[0].param2), "%s", how);
        g_rf_q_head = next;
        pthread_cond_signal(&g_rf_q_cond);
        rf_queue_wake();
    } else {
        printf("[-] Warning: RF dispatch queue overflow on activity!\n");
    }
    pthread_mutex_unlock(&g_rf_q_mutex);
}

void enqueue_remote_activity(const char *act_id) {
    enqueue_activity_kind(act_id, "");
}

void enqueue_remote_activity_restart(const char *act_id) {
    enqueue_activity_kind(act_id, "restart");
}

void enqueue_remote_power_off_resend(void) {
    enqueue_activity_kind("-1", "resend_off");
}

static struct {
    uint16_t current_key;
    bool current_is_kb;
    char current_name[32];
    uint64_t press_start_ms;
    uint64_t last_repeat_ms;
    bool hold_sent;
    uint8_t prev_kb_keys[6];
} s_companion_state[MAX_PAIRED_REMOTES];

static bool kb_report_contains(const uint8_t *keys, size_t count, uint8_t code) {
    for (size_t i = 0; i < count; i++) {
        if (keys[i] == code) return true;
    }
    return false;
}
/* s_companion_state is written by the RF receive thread (handle_companion_packet) and read
 * by the dispatch worker (check_companion_timeouts): every access holds this lock, so the
 * worker never sees a new key with the start time of the previous one. Taken before
 * g_rf_q_mutex (enqueue_remote_button), never the other way round. */
static pthread_mutex_t s_companion_lock = PTHREAD_MUTEX_INITIALIZER;

void check_companion_timeouts(void) {
    pthread_mutex_lock(&s_companion_lock);
    uint64_t now_ms = get_monotonic_ms();
    for (int s = 0; s < MAX_PAIRED_REMOTES; s++) {
        if (s_companion_state[s].current_key != 0) {
            uint64_t held_ms = now_ms - s_companion_state[s].press_start_ms;
            /* Safety timeout: release if the key-up was lost (link lost or stuck for >30 seconds).
             * Tested before the repeat branch, which covers every hold longer than 350 ms. */
            if (held_ms > 30000) {
                printf("[*] Companion button AUTO-RELEASE (safety timeout): slot=%d name=%s\n",
                       s + 1, s_companion_state[s].current_name);
                enqueue_remote_button(s + 1, s_companion_state[s].current_name, "release", NULL);
                s_companion_state[s].current_key = 0;
                s_companion_state[s].current_is_kb = false;
                s_companion_state[s].current_name[0] = '\0';
                s_companion_state[s].hold_sent = false;
                /* the lost key-up left the key in the last report: the next press must count */
                memset(s_companion_state[s].prev_kb_keys, 0, sizeof(s_companion_state[s].prev_kb_keys));
            }
            /* Trigger continuous HOLD repeat pulses (initial hold >= 350ms, then every 140ms) */
            else if (held_ms >= 350) {
                if (now_ms - s_companion_state[s].last_repeat_ms >= 140) {
                    s_companion_state[s].last_repeat_ms = now_ms;
                    s_companion_state[s].hold_sent = true;
                    enqueue_remote_button(s + 1, s_companion_state[s].current_name, "hold", NULL);
                }
            }
        }
    }
    pthread_mutex_unlock(&s_companion_lock);
}

void handle_companion_packet(const uint8_t *pkt, size_t len) {
    if (len < 5) return;
    uint8_t slot = pkt[1] & 0x0F;
    if (slot < 1 || slot > MAX_PAIRED_REMOTES) slot = 1;
    mark_remote_slot_active(slot);
    /* a stock-protocol key packet: a Sprite remote, unless the slot is already identified */
    rf_note_slot_family(slot, REMOTE_MODEL_COMPANION);

    uint8_t sub_id = pkt[2];
    uint16_t key_code = 0;
    uint8_t mod = 0;

    if (sub_id == 0x01) {
        /* Keyboard: pkt[3] = HID modifier mask, pkt[4..9] = up to 6 simultaneous HID keycodes.
         * Some keyboards (e.g. Harmony Smart Keyboard) fill pkt[4..9] from pkt[9] down. */
        mod = pkt[3];
        uint8_t cur_keys[6] = {0};
        size_t nonzero = 0, rollover = 0;
        for (size_t i = 4; i < len && i < 10; i++) {
            cur_keys[i - 4] = pkt[i];
            if (pkt[i] != 0) {
                nonzero++;
                if (pkt[i] == 0x01) rollover++;
            }
        }
        int sidx = slot - 1;
        pthread_mutex_lock(&s_companion_lock);
        uint64_t now_ms = get_monotonic_ms();

        RF_LOG(LOG_LEVEL_DEBUG,
               "[*] Companion RX (slot=%d sub=0x01): raw=[%02X %02X %02X %02X %02X %02X %02X %02X %02X %02X] mod=0x%02X\n",
               slot, pkt[0], pkt[1], pkt[2], pkt[3],
               cur_keys[0], cur_keys[1], cur_keys[2], cur_keys[3], cur_keys[4], cur_keys[5], mod);

        /* HID ErrorRollOver (all non-zero slots are 0x01): keep current pressed state. */
        if (nonzero > 0 && rollover == nonzero) {
            pthread_mutex_unlock(&s_companion_lock);
            return;
        }

        /* Release the tracked key if it left the report (or if the report is all zeros). */
        if (s_companion_state[sidx].current_key != 0 && s_companion_state[sidx].current_is_kb) {
            uint8_t held = (uint8_t)(s_companion_state[sidx].current_key & 0xFF);
            if (!kb_report_contains(cur_keys, 6, held)) {
                uint64_t held_ms = now_ms - s_companion_state[sidx].press_start_ms;
                RF_LOG(LOG_LEVEL_DEV, "[*] Companion button RELEASE: slot=%d name=%s (held %llums, hold_sent=%d)\n",
                       slot, s_companion_state[sidx].current_name, (unsigned long long)held_ms,
                       s_companion_state[sidx].hold_sent);
                enqueue_remote_button(slot, s_companion_state[sidx].current_name, "release", NULL);
                s_companion_state[sidx].current_key = 0;
                s_companion_state[sidx].current_is_kb = false;
                s_companion_state[sidx].current_name[0] = '\0';
                s_companion_state[sidx].hold_sent = false;
            }
        }

        /* Diff against previous report so releasing a newer key never re-presses an older one. */
        bool pressed_any = false;
        for (size_t i = 0; i < 6; i++) {
            uint8_t code = cur_keys[i];
            if (code == 0) continue;
            if (kb_report_contains(cur_keys, i, code)) continue;
            if (kb_report_contains(s_companion_state[sidx].prev_kb_keys, 6, code)) continue;

            const char *name = is_smart_keyboard_slot(slot)
                ? map_smart_keyboard_code(0x01, mod, code)
                : map_button_code(0, code);
            if (!name) name = "Unknown";

            if (s_companion_state[sidx].current_key != 0) {
                enqueue_remote_button(slot, s_companion_state[sidx].current_name, "release", NULL);
            }
            s_companion_state[sidx].current_key = code;
            s_companion_state[sidx].current_is_kb = true;
            strncpy(s_companion_state[sidx].current_name, name, sizeof(s_companion_state[sidx].current_name) - 1);
            s_companion_state[sidx].current_name[sizeof(s_companion_state[sidx].current_name) - 1] = '\0';
            s_companion_state[sidx].press_start_ms = now_ms;
            s_companion_state[sidx].last_repeat_ms = now_ms;
            s_companion_state[sidx].hold_sent = false;

            if (mod != 0) {
                RF_LOG(LOG_LEVEL_DEV, "[*] Companion button PRESS: slot=%d code=0x%04X mod=0x%02X name=%s\n",
                       slot, code, mod, name);
            } else {
                RF_LOG(LOG_LEVEL_DEV, "[*] Companion button PRESS: slot=%d code=0x%04X name=%s\n", slot, code, name);
            }
            enqueue_remote_button(slot, name, "press", NULL);
            pressed_any = true;
        }

        if (!pressed_any && s_companion_state[sidx].current_key != 0 && s_companion_state[sidx].current_is_kb) {
            if (now_ms - s_companion_state[sidx].press_start_ms >= 350) {
                if (now_ms - s_companion_state[sidx].last_repeat_ms >= 140) {
                    s_companion_state[sidx].last_repeat_ms = now_ms;
                    s_companion_state[sidx].hold_sent = true;
                    enqueue_remote_button(slot, s_companion_state[sidx].current_name, "hold", NULL);
                }
            }
        }

        memcpy(s_companion_state[sidx].prev_kb_keys, cur_keys, sizeof(cur_keys));
        pthread_mutex_unlock(&s_companion_lock);
        return;
    }

    if (sub_id == 0x03) {
        /* Consumer Control / Media / Activity */
        key_code = ((uint16_t)pkt[4] << 8) | pkt[3];
    } else {
        printf("[*] Companion RX (slot=%d sub=0x%02X unknown): len=%zu\n", slot, sub_id, len);
        return;
    }

    int sidx = slot - 1;
    const char *name = NULL;
    if (key_code) {
        name = is_smart_keyboard_slot(slot)
            ? map_smart_keyboard_code(sub_id, mod, key_code)
            : map_button_code(key_code >> 8, key_code & 0xFF);
    }
    if (key_code && !name) name = "Unknown";

    pthread_mutex_lock(&s_companion_lock);
    uint64_t now_ms = get_monotonic_ms();

    RF_LOG(LOG_LEVEL_DEBUG, "[*] Companion RX (slot=%d sub=0x%02X): raw=[%02X %02X %02X %02X %02X %02X %02X] -> key=0x%04X\n",
           slot, sub_id, pkt[0], pkt[1], pkt[2], pkt[3], pkt[4], (len > 5 ? pkt[5] : 0), (len > 6 ? pkt[6] : 0), key_code);

    if (key_code == 0) {
        if (s_companion_state[sidx].current_key != 0) {
            uint64_t held_ms = now_ms - s_companion_state[sidx].press_start_ms;
            RF_LOG(LOG_LEVEL_DEV, "[*] Companion button RELEASE: slot=%d name=%s (held %llums, hold_sent=%d)\n",
                   slot, s_companion_state[sidx].current_name, (unsigned long long)held_ms, s_companion_state[sidx].hold_sent);
            enqueue_remote_button(slot, s_companion_state[sidx].current_name, "release", NULL);
            s_companion_state[sidx].current_key = 0;
            s_companion_state[sidx].current_is_kb = false;
            s_companion_state[sidx].current_name[0] = '\0';
            s_companion_state[sidx].hold_sent = false;
        }
        pthread_mutex_unlock(&s_companion_lock);
        return;
    }

    if (s_companion_state[sidx].current_key != key_code || s_companion_state[sidx].current_is_kb) {
        if (s_companion_state[sidx].current_key != 0) {
            enqueue_remote_button(slot, s_companion_state[sidx].current_name, "release", NULL);
        }
        s_companion_state[sidx].current_key = key_code;
        s_companion_state[sidx].current_is_kb = false;
        /* a consumer key took over: a keyboard key pressed next is a new press */
        memset(s_companion_state[sidx].prev_kb_keys, 0, sizeof(s_companion_state[sidx].prev_kb_keys));
        strncpy(s_companion_state[sidx].current_name, name, sizeof(s_companion_state[sidx].current_name) - 1);
        s_companion_state[sidx].current_name[sizeof(s_companion_state[sidx].current_name) - 1] = '\0';
        s_companion_state[sidx].press_start_ms = now_ms;
        s_companion_state[sidx].last_repeat_ms = now_ms;
        s_companion_state[sidx].hold_sent = false;

        if (mod != 0) {
            RF_LOG(LOG_LEVEL_DEV, "[*] Companion button PRESS: slot=%d code=0x%04X mod=0x%02X name=%s\n",
                   slot, key_code, mod, name);
        } else {
            RF_LOG(LOG_LEVEL_DEV, "[*] Companion button PRESS: slot=%d code=0x%04X name=%s\n", slot, key_code, name);
        }
        enqueue_remote_button(slot, name, "press", NULL);
    } else {
        if (now_ms - s_companion_state[sidx].press_start_ms >= 350) {
            if (now_ms - s_companion_state[sidx].last_repeat_ms >= 140) {
                s_companion_state[sidx].last_repeat_ms = now_ms;
                s_companion_state[sidx].hold_sent = true;
                enqueue_remote_button(slot, name, "hold", NULL);
            }
        }
    }
    pthread_mutex_unlock(&s_companion_lock);
}

/* How long the worker may sleep with an empty queue: 20 ms while check_companion_timeouts() or
 * the tick has a repeat, a long press or the end of a double press to time; else until a key is
 * queued. The 1 s is for g_running and for the 35 s a key without its release is kept. */
static int dispatch_wait_ms(void) {
    bool timing = false;
    pthread_mutex_lock(&s_companion_lock);
    for (int s = 0; s < MAX_PAIRED_REMOTES; s++) timing |= s_companion_state[s].current_key != 0;
    pthread_mutex_unlock(&s_companion_lock);
    pthread_mutex_lock(&s_kd_lock);
    timing |= kd_has_pending(&s_kd_table) != 0;
    pthread_mutex_unlock(&s_kd_lock);
    return timing ? 20 : 1000;
}

void *dispatch_worker(void *arg) {
    (void)arg;
    rf_queue_wake_init();
    while (g_running) {
        s_key_ir_flags = 0; /* a long or double press decided here was never sent by the remote */
        check_companion_timeouts();
        rf_keymap_tick_disambig();

        rf_event_t ev;
        bool has_event = false;

        pthread_mutex_lock(&g_rf_q_mutex);
        if (g_rf_q_head != g_rf_q_tail) {
            ev = g_rf_queue[g_rf_q_tail];
            g_rf_q_tail = (g_rf_q_tail + 1) % RF_QUEUE_SIZE;
            has_event = true;
        }
        pthread_mutex_unlock(&g_rf_q_mutex);

        if (!has_event) {
            /* Sleep until something is queued (a companion key too: its press is queued after
             * its state is set), or a key's time has to be looked at */
            struct pollfd pfd = { .fd = s_wake_pipe[0], .events = POLLIN };
            if (s_wake_pipe[0] < 0) {
                usleep(20000);
            } else if (poll(&pfd, 1, dispatch_wait_ms()) > 0) {
                char drain[32];
                while (read(s_wake_pipe[0], drain, sizeof(drain)) > 0) {}
            }
            continue;
        }

        s_key_ir_flags = ev.ir_flags;
        if (ev.kind == RF_EV_NONE) {
            continue;
        } else if (ev.kind == RF_EV_DEVICE_CMD) {
            /* A screen button or a device page command: a person's press, sent like a hard key
             * (one tap on the key channel, with the time it came in), so hub_daemon drops it when
             * it is late instead of sending it late. Without a key channel, the same as a live
             * POST /api/ir-send. */
            const char *dev_act = ev.action[0] ? ev.action : "tap";
            if (send_screen_event(ev.slot, dev_act, ev.param1, ev.param2, ev.param3,
                                  ev.tr, ev.plug, ev.value, ev.ts_ms, ev.btn_idx) == 0) continue;
            char body[1088], e_dev[192], e_cmd[192], e_cid[64], e_tr[32], e_plug[96], e_value[RF_VALUE_MAX + 16];
            snprintf(body, sizeof(body),
                     "{\"deviceId\":\"%s\",\"command\":\"%s\"%s%s%s%s%s%s%s%s%s%s,\"live\":true,\"origin\":\"remote\",\"slot\":%d,\"button\":\"%s\"}",
                     json_esc(e_dev, sizeof(e_dev), ev.param1),
                     json_esc(e_cmd, sizeof(e_cmd), ev.param2),
                     ev.param3[0] ? ",\"commandId\":\"" : "", ev.param3[0] ? json_esc(e_cid, sizeof(e_cid), ev.param3) : "", ev.param3[0] ? "\"" : "",
                     ev.tr[0] ? ",\"transport\":\"" : "", ev.tr[0] ? json_esc(e_tr, sizeof(e_tr), ev.tr) : "", ev.tr[0] ? "\"" : "",
                     ev.plug[0] ? ",\"plugin\":\"" : "", ev.plug[0] ? json_esc(e_plug, sizeof(e_plug), ev.plug) : "", ev.plug[0] ? "\"" : "",
                     value_field(e_value, sizeof(e_value), ev.value), ev.slot, e_cmd);
            http_post_local(WEBUI_PORT, "/api/ir-send", body);
        } else if (ev.kind == RF_EV_ACTIVITY) {
            if (strcmp(ev.param2, "restart") == 0) dispatch_activity_restart_to_daemon(ev.param1);
            else if (strcmp(ev.param2, "resend_off") == 0) dispatch_power_off_resend_to_daemon();
            else dispatch_activity_to_daemon(ev.param1);
        } else if (ev.kind == RF_EV_SCREEN_BTN) {
            if (strcmp(ev.param2, "tap") == 0) {
                dispatch_screen_stage(ev.slot, ev.param1, ev.btn_idx, ev.is_fav, KD_STAGE_SHORT, "tap", ev.ts_ms, NULL);
            } else {
                int has_long = 0, has_double = 0;
                uint32_t long_ms = KD_DEFAULT_LONG_MS, double_ms = KD_DEFAULT_DOUBLE_MS;
                pthread_mutex_lock(&g_map_lock);
                cJSON *map = get_remote_map_unlocked(ev.slot);
                cJSON *acts = map ? cJSON_GetObjectItemCaseSensitive(map, "activities") : NULL;
                cJSON *aobj = (acts && cJSON_IsObject(acts)) ? cJSON_GetObjectItemCaseSensitive(acts, ev.param1) : NULL;
                cJSON *arr = aobj ? cJSON_GetObjectItemCaseSensitive(aobj, ev.is_fav ? "favorites" : "screen_buttons") : NULL;
                cJSON *item = (arr && cJSON_IsArray(arr)) ? cJSON_GetArrayItem(arr, ev.btn_idx) : NULL;
                if (item && cJSON_IsObject(item)) {
                    has_long = cJSON_IsObject(cJSON_GetObjectItemCaseSensitive(item, "longPress")) ? 1 : 0;
                    has_double = cJSON_IsObject(cJSON_GetObjectItemCaseSensitive(item, "doublePress")) ? 1 : 0;
                }
                get_slot_disambig_timings(ev.slot, item, &long_ms, &double_ms);
                pthread_mutex_unlock(&g_map_lock);
                kd_ev_t kev = (strcmp(ev.param2, "press") == 0) ? KD_EV_PRESS
                            : (strcmp(ev.param2, "hold") == 0) ? KD_EV_HOLD : KD_EV_RELEASE;
                char kd_key[64], ctx[128];
                snprintf(kd_key, sizeof(kd_key), "#%c:%d:%.20s", ev.is_fav ? 'F' : 'S', ev.btn_idx, ev.param1);
                snprintf(ctx, sizeof(ctx), "%c|%s|%d", ev.is_fav ? 'F' : 'S', ev.param1, ev.btn_idx);
                kd_emit_t emits[4];
                pthread_mutex_lock(&s_kd_lock);
                int n = kd_on_event(&s_kd_table, ev.slot, kd_key, kev, has_long, has_double, long_ms, double_ms, ev.ts_ms, ctx, emits, 4);
                pthread_mutex_unlock(&s_kd_lock);
                s_key_disambig = has_long || has_double;
                for (int i = 0; i < n; i++) dispatch_stage_emit(&emits[i]);
                s_key_disambig = 0;
            }
        } else {
            dispatch_remote_button_at(ev.slot, ev.param1, ev.param2, ev.param3, ev.ts_ms);
        }
    }
    return NULL;
}

void dispatch_activity_to_daemon(const char *act_id) {
    if (strcmp(act_id, "-1") == 0) {
        printf("[*] RF Dispatching Activity Stop (PowerOff) to Hub\n");
        stop_activity();
    } else {
        printf("[*] RF Dispatching Activity Start: %s to Hub\n", act_id);
        char body[160], e_act[128];
        snprintf(body, sizeof(body), "{\"activity\":\"%s\"}", json_esc(e_act, sizeof(e_act), act_id));
        http_post_local(DAEMON_PORT, "/api/activity", body);
    }
}

void dispatch_power_off_resend_to_daemon(void) {
    printf("[*] RF Dispatching Power Off again (while off) to Hub\n");
    http_post_local(DAEMON_PORT, "/api/poweroff", "{\"resendOff\":true}");
}

void dispatch_activity_restart_to_daemon(const char *act_id) {
    printf("[*] RF Dispatching Activity Restart: %s to Hub\n", act_id);
    char body[160], e_act[128];
    snprintf(body, sizeof(body), "{\"activity\":\"%s\"}", json_esc(e_act, sizeof(e_act), act_id));
    http_post_local(DAEMON_PORT, "/api/activity-restart", body);
}

void dispatch_device_command_to_webui(const char *payload) {
    char buf[128] = {0};
    strncpy(buf, payload, sizeof(buf) - 1);
    char *colon = strchr(buf, ':');
    if (!colon) return;
    *colon = '\0';
    const char *dev = buf;
    const char *cmd = colon + 1;
    char body[512], e_dev[192], e_cmd[192];
    snprintf(body, sizeof(body), "{\"deviceId\":\"%s\",\"command\":\"%s\"}",
             json_esc(e_dev, sizeof(e_dev), dev), json_esc(e_cmd, sizeof(e_cmd), cmd));
    RF_LOG(LOG_LEVEL_DEV, "[*] RF Dispatch Device Cmd: dev=%s cmd=%s\n", dev, cmd);
    http_post_local(WEBUI_PORT, "/api/ir-send", body);
}

const char *map_smart_keyboard_code(uint8_t sub_id, uint8_t mod, uint16_t key_code) {
    if (sub_id == 0x03) {
        switch (key_code) {
            case 0x0183: return "Media";
            case 0x0223: return "Home";
            case 0x0221: return "Search";
            case 0x00B5: return "SkipForward";
            case 0x00B6: return "SkipBackward";
            case 0x00CD: return "PlayPause";
            default: break;
        }
        return map_button_code((uint8_t)(key_code >> 8), (uint8_t)(key_code & 0xFF));
    }
    if (sub_id != 0x01) {
        return map_button_code((uint8_t)(key_code >> 8), (uint8_t)(key_code & 0xFF));
    }

    /* Dedicated top-row Harmony buttons sent as modified HID keyboard shortcuts */
    if (mod != 0) {
        switch (key_code) {
            case 0x0007: return "Dvr";
            case 0x000B: return "Guide";
            case 0x000C: return "Info";
            case 0x000E: return "Menu";
            case 0x0063: return "Exit";
            default: break;
        }
    }

    /* Standard USB HID Keyboard Usage IDs (Page 0x07) */
    if (key_code >= 0x0004 && key_code <= 0x001D) {
        static const char *const k_letters[26] = {
            "KeyA", "KeyB", "KeyC", "KeyD", "KeyE", "KeyF", "KeyG", "KeyH",
            "KeyI", "KeyJ", "KeyK", "KeyL", "KeyM", "KeyN", "KeyO", "KeyP",
            "KeyQ", "KeyR", "KeyS", "KeyT", "KeyU", "KeyV", "KeyW", "KeyX",
            "KeyY", "KeyZ"
        };
        return k_letters[key_code - 0x0004];
    }
    if (key_code >= 0x003A && key_code <= 0x0045) {
        static const char *const k_fkeys[12] = {
            "F1", "F2", "F3", "F4", "F5", "F6",
            "F7", "F8", "F9", "F10", "F11", "F12"
        };
        return k_fkeys[key_code - 0x003A];
    }
    switch (key_code) {
        case 0x0029: return "Escape";
        case 0x002A: return "Back";
        case 0x002B: return "Tab";
        case 0x002C: return "Space";
        case 0x002D: return "Minus";
        case 0x002E: return "Equal";
        case 0x002F: return "BracketLeft";
        case 0x0030: return "BracketRight";
        case 0x0031: return "Backslash";
        case 0x0033: return "Semicolon";
        case 0x0034: return "Apostrophe";
        case 0x0035: return "Grave";
        case 0x0036: return "Comma";
        case 0x0037: return "Period";
        case 0x0038: return "Slash";
        case 0x0039: return "CapsLock";
        case 0x0049: return "Insert";
        case 0x004A: return "Home";
        case 0x004C: return "Delete";
        case 0x004D: return "End";
        case 0x0063: return "Exit";
        default: break;
    }
    return map_button_code((uint8_t)(key_code >> 8), (uint8_t)(key_code & 0xFF));
}

const char *map_button_code(uint8_t k0, uint8_t k1) {
    uint16_t key = ((uint16_t)k0 << 8) | k1;
    switch (key) {
        case 0x01EC: return "PowerOffActivity";
        case 0x01ED: return "WatchTVActivity";
        case 0x01E8: return "MusicActivity";
        case 0x01E9: return "MovieActivity";
        case 0x004B: return "UpArrow";
        case 0x004E: return "DownArrow";
        case 0x0052: return "DirectionUp";
        case 0x0051: return "DirectionDown";
        case 0x0050: return "DirectionLeft";
        case 0x004F: return "DirectionRight";
        case 0x0058: return "Select";
        case 0x0028: return "NumberEnter";
        case 0x0046: return "Back";
        case 0x0225: return "Back";
        case 0x0065: return "Menu";
        case 0x0094: return "Exit";
        case 0x01FF: return "Info";
        case 0x008D: return "Guide";
        case 0x0089: return "Live";
        case 0x009A: return "Dvr";
        case 0x00E9: return "VolumeUp";
        case 0x00EA: return "VolumeDown";
        case 0x00E2: return "VolumeMute";
        case 0x009C: return "ChannelUp";
        case 0x009D: return "ChannelDown";
        case 0x0224: return "Back";
        case 0x00B0: return "Play";
        case 0x00B1: return "Pause";
        case 0x00B2: return "Record";
        case 0x00B3: return "FastForward";
        case 0x00B4: return "Rewind";
        case 0x00B7: return "Stop";
        case 0x01F7: return "Red";
        case 0x01F6: return "Green";
        case 0x01F5: return "Yellow";
        case 0x01F4: return "Blue";
        case 0x001E: return "Number1";
        case 0x001F: return "Number2";
        case 0x0020: return "Number3";
        case 0x0021: return "Number4";
        case 0x0022: return "Number5";
        case 0x0023: return "Number6";
        case 0x0024: return "Number7";
        case 0x0025: return "Number8";
        case 0x0026: return "Number9";
        case 0x0027: return "Number0";
        case 0x0056: return "NumberPlus";
        case 0x0FF2: return "Ha1";
        case 0x0FF3: return "Ha2";
        case 0x0FF4: return "Ha3";
        case 0x0FF5: return "Ha4";
        case 0x0FF0: return "RockerUp";
        case 0x0FF1: return "RockerDown";
        /* The gesture screen of the touch remotes (rf_proto.h RF_KEY_SWIPE_* and RF_KEY_TAP), with
         * the stock remote's names */
        case 0x0FF6: return "SwipeUp";
        case 0x0FF7: return "SwipeDown";
        case 0x0FF8: return "SwipeLeft";
        case 0x0FF9: return "SwipeRight";
        case 0x0FFA: return "Tap";
        default: return NULL;
    }
}

void get_activity_name_by_id(const char *act_id, char *out_name, size_t out_len) {
    if (!act_id || strcmp(act_id, "-1") == 0) {
        snprintf(out_name, out_len, "PowerOff");
        return;
    }
    pthread_mutex_lock(&g_rf_activities_lock);
    cJSON *root = rf_get_activities_cache();
    if (root) {
        cJSON *acts_arr = cJSON_GetObjectItem(root, "activities");
        if (acts_arr && cJSON_IsArray(acts_arr)) {
            cJSON *elem = NULL;
            cJSON_ArrayForEach(elem, acts_arr) {
                cJSON *j_name = cJSON_GetObjectItem(elem, "name");
                cJSON *j_id = cJSON_GetObjectItem(elem, "id");
                if (j_name && cJSON_IsString(j_name) && j_id) {
                    char id_str[32] = {0};
                    if (cJSON_IsNumber(j_id)) snprintf(id_str, sizeof(id_str), "%d", j_id->valueint);
                    else if (cJSON_IsString(j_id)) strncpy(id_str, j_id->valuestring, sizeof(id_str) - 1);
                    if (strcmp(id_str, act_id) == 0) {
                        strncpy(out_name, j_name->valuestring, out_len - 1);
                        out_name[out_len - 1] = '\0';
                        pthread_mutex_unlock(&g_rf_activities_lock);
                        return;
                    }
                }
            }
        }
    }
    pthread_mutex_unlock(&g_rf_activities_lock);
    strncpy(out_name, act_id, out_len - 1);
    out_name[out_len - 1] = '\0';
}

/* ---- A client acting as a remote slot (rf_keymap.h, docs/API.md 4.12 and 4.13) ----
 * The key and the favorite go through the functions a remote's own go through
 * (run_remote_button_stage_at(), dispatch_screen_stage()), press stage only, with what the
 * binding asks for handed back instead of run: hub_daemon runs it (rf_keymap.h). */

const char *rf_api_reason_str(rf_api_reason_t r) {
    switch (r) {
    case RF_API_OK: return "ok";
    case RF_API_INVALID_SLOT: return "invalid_slot";
    case RF_API_BAD_REQUEST: return "bad_request";
    case RF_API_NO_MAP: return "no_map";
    case RF_API_NO_ACTIVITY: return "no_activity";
    case RF_API_UNBOUND: return "unbound";
    case RF_API_UNKNOWN_FAVORITE: return "unknown_favorite";
    }
    return "bad_request";
}

const char *rf_key_kind_str(rf_key_kind_t k) {
    switch (k) {
    case RF_KEY_COMMAND: return "command";
    case RF_KEY_ACTIVITY_START: return "activity_start";
    case RF_KEY_ACTIVITY_STOP: return "activity_stop";
    case RF_KEY_HELP: return "help";
    case RF_KEY_SLEEP_TIMER: return "sleep_timer";
    case RF_KEY_LAYER: return "layer";
    case RF_KEY_NONE: break;
    }
    return "none";
}

/* A key name as the maps write them: letters, digits, '_' and '-'. Leaves out the held-key
 * entries of screen buttons ("#F:..."), which share the held-key table. */
static int api_key_name_ok(const char *b) {
    if (!b || !b[0] || strlen(b) >= KEY_NAME_MAX) return 0;
    for (const char *p = b; *p; p++) {
        unsigned char c = (unsigned char)*p;
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-'))
            return 0;
    }
    return 1;
}

static int api_action_ok(const char *a) {
    return a && (strcmp(a, "tap") == 0 || strcmp(a, "press") == 0 || strcmp(a, "hold") == 0 ||
                 strcmp(a, "release") == 0);
}

static int api_running(const char *act) {
    return act[0] && strcmp(act, "-1") != 0;
}

static void api_result_init(rf_key_result_t *out) {
    memset(out, 0, sizeof(*out));
    out->kind = RF_KEY_NONE;
    out->sleep_minutes = -1;
}

static int api_have_map(uint8_t slot) {
    pthread_mutex_lock(&g_map_lock);
    int have = get_remote_map_unlocked(slot) != NULL;
    pthread_mutex_unlock(&g_map_lock);
    return have;
}

rf_api_reason_t rf_keymap_api_key(uint8_t slot, const char *button, const char *action, rf_key_result_t *out) {
    api_result_init(out);
    if (!layer_slot_ok(slot)) return RF_API_INVALID_SLOT;
    if (!api_key_name_ok(button) || !api_action_ok(action)) return RF_API_BAD_REQUEST;
    uint64_t now = get_monotonic_ms();
    /* the release of a held press needs no map: the press stored its command, and a map removed
     * or broken since must not keep a Bluetooth key held */
    int is_release = strcmp(action, "release") == 0;
    if (is_release && held_take_for_api(slot, button, now, out)) {
        if (out->dev[0] && out->cmd[0]) out->kind = RF_KEY_COMMAND;
        return RF_API_OK;
    }
    if (!api_have_map(slot)) return RF_API_NO_MAP;
    /* a hold repeats, a release ends, the key a press left held (by this client or the slot's
     * remote); without one they run nothing and refuse nothing. A release sends the release of
     * the command the press stored, up to HW_HOLD_MAX_MS after the key's last press or hold (not
     * a new lookup: the layer or the activity may have changed since); a hold more than
     * HELD_STALE_MS after the key's last press or hold repeats nothing, and leaves the press for
     * its release. */
    int follow_up = strcmp(action, "hold") == 0 || strcmp(action, "release") == 0;
    if (is_release) return RF_API_OK; /* nothing held (taken above) */
    if (follow_up && !held_fresh_for_api(slot, button, now)) return RF_API_OK;
    unsigned long switches = get_activity_switches();
    char act[32] = "-1";
    get_current_activity(act, sizeof(act));
    run_remote_button_stage_at(slot, button, action, KD_STAGE_SHORT, NULL, now,
                               1, act, switches,
                               out->dev, sizeof(out->dev), out->cmd, sizeof(out->cmd),
                               out->cmd_id, sizeof(out->cmd_id), out->tr, sizeof(out->tr),
                               out->plug, sizeof(out->plug), out->value, sizeof(out->value), out);
    if (out->dev[0] && out->cmd[0]) out->kind = RF_KEY_COMMAND;
    /* nothing to stop, no activity to repair: the remote's Off and Help would do nothing either */
    if ((out->kind == RF_KEY_ACTIVITY_STOP || out->kind == RF_KEY_HELP) && !api_running(act)) out->kind = RF_KEY_NONE;
    /* a layer key while an activity switch is under way is bound (GET /api/activity-keys lists
     * it) but does nothing yet: ok, kind none, not unbound (a client would run another key) */
    if (out->kind != RF_KEY_NONE || follow_up || out->switching) return RF_API_OK;
    return api_running(act) ? RF_API_UNBOUND : RF_API_NO_ACTIVITY;
}

/* The running activity's favorites list, NULL when it has none; g_map_lock held */
static cJSON *api_favorites_unlocked(cJSON *map, const char *act, cJSON **act_obj_out) {
    /* the screen-button lookups read only the "activities" object (dispatch_screen_stage()) */
    cJSON *acts = cJSON_GetObjectItemCaseSensitive(map, "activities");
    cJSON *aobj = (acts && cJSON_IsObject(acts)) ? cJSON_GetObjectItemCaseSensitive(acts, act) : NULL;
    if (act_obj_out) *act_obj_out = (aobj && cJSON_IsObject(aobj)) ? aobj : NULL;
    cJSON *favs = (aobj && cJSON_IsObject(aobj)) ? cJSON_GetObjectItemCaseSensitive(aobj, "favorites") : NULL;
    return cJSON_IsArray(favs) ? favs : NULL;
}

rf_api_reason_t rf_keymap_api_favorite(uint8_t slot, const char *label, rf_key_result_t *out) {
    api_result_init(out);
    if (!layer_slot_ok(slot)) return RF_API_INVALID_SLOT;
    if (!label || !label[0]) return RF_API_BAD_REQUEST;
    char act[32] = "-1";
    get_current_activity(act, sizeof(act));
    int idx = -1, have_map = 0;
    pthread_mutex_lock(&g_map_lock);
    cJSON *map = get_remote_map_unlocked(slot);
    if (map) {
        have_map = 1;
        cJSON *favs = api_running(act) ? api_favorites_unlocked(map, act, NULL) : NULL;
        int i = 0;
        cJSON *f = NULL;
        cJSON_ArrayForEach(f, favs) {
            cJSON *jl = cJSON_IsObject(f) ? cJSON_GetObjectItemCaseSensitive(f, "label") : NULL;
            if (cJSON_IsString(jl) && strcasecmp(jl->valuestring, label) == 0) {
                idx = i;
                break;
            }
            i++;
        }
    }
    pthread_mutex_unlock(&g_map_lock);
    if (!have_map) return RF_API_NO_MAP;
    if (!api_running(act)) return RF_API_NO_ACTIVITY;
    if (idx < 0) return RF_API_UNKNOWN_FAVORITE;
    dispatch_screen_stage(slot, act, idx, 1, KD_STAGE_SHORT, "tap", get_monotonic_ms(), out);
    return out->kind != RF_KEY_NONE || out->switching ? RF_API_OK : RF_API_UNBOUND;
}

static void api_copy_str(cJSON *dst, const cJSON *src, const char *name) {
    const cJSON *j = cJSON_GetObjectItemCaseSensitive(src, name);
    if (cJSON_IsString(j)) cJSON_AddStringToObject(dst, name, j->valuestring);
}

cJSON *rf_keymap_api_favorites(uint8_t slot, const char *activity, rf_api_reason_t *reason) {
    rf_api_reason_t dummy;
    if (!reason) reason = &dummy;
    *reason = RF_API_OK;
    if (!layer_slot_ok(slot)) { *reason = RF_API_INVALID_SLOT; return NULL; }
    char act[32] = "-1";
    if (activity && activity[0]) snprintf(act, sizeof(act), "%s", activity);
    else get_current_activity(act, sizeof(act));
    pthread_mutex_lock(&g_map_lock);
    cJSON *map = get_remote_map_unlocked(slot);
    if (!map) {
        pthread_mutex_unlock(&g_map_lock);
        *reason = RF_API_NO_MAP;
        return NULL;
    }
    if (!api_running(act)) {
        pthread_mutex_unlock(&g_map_lock);
        *reason = RF_API_NO_ACTIVITY;
        return NULL;
    }
    cJSON *root = cJSON_CreateObject();
    cJSON *list = root ? cJSON_AddArrayToObject(root, "favorites") : NULL;
    if (list) {
        cJSON *aobj = NULL;
        cJSON *favs = api_favorites_unlocked(map, act, &aobj);
        cJSON_AddStringToObject(root, "activity", act);
        cJSON_AddBoolToObject(root, "enabled", aobj && cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(aobj, "favoritesEnabled")));
        cJSON *f = NULL;
        cJSON_ArrayForEach(f, favs) {
            if (!cJSON_IsObject(f)) continue;
            cJSON *o = cJSON_CreateObject();
            if (!o) break;
            cJSON_AddItemToArray(list, o);
            const cJSON *jl = cJSON_GetObjectItemCaseSensitive(f, "label");
            cJSON_AddStringToObject(o, "label", cJSON_IsString(jl) ? jl->valuestring : "");
            api_copy_str(o, f, "icon");
            api_copy_str(o, f, "deviceId");
            api_copy_str(o, f, "command");
            api_copy_str(o, f, "action");
        }
    }
    pthread_mutex_unlock(&g_map_lock);
    if (!list) {
        cJSON_Delete(root);
        *reason = RF_API_BAD_REQUEST;
        return NULL;
    }
    return root;
}

/* Whether a layer_toggle's press turns a layer, as apply_layer_toggle_unlocked() decides: only
 * while an activity runs, and a named layer the map does not have never turns on. During an
 * activity switch the key stays listed (pressed again after it, it turns). layer_on and
 * layer_name: the slot's layer as the list found it. */
static int api_layer_toggle_runs(const cJSON *b, int running, const cJSON *map, int layer_on,
                                 const char *layer_name) {
    if (!running) return 0;
    const cJSON *jl = cJSON_GetObjectItemCaseSensitive(b, "layer");
    const char *target = (cJSON_IsString(jl) && layer_name_ok(jl->valuestring)) ? jl->valuestring : "";
    int this_on = target[0] ? (layer_on && strcmp(layer_name, target) == 0) : layer_on;
    if (this_on || !target[0]) return 1;
    const cJSON *layers = map ? cJSON_GetObjectItemCaseSensitive(map, "layers") : NULL;
    return cJSON_IsObject(cJSON_GetObjectItemCaseSensitive(layers, target));
}

/* Whether a key binding's press does something (the classes run_remote_button_stage_at() runs,
 * and rf_keymap_api_key() answers ok for); running: an activity runs; map, layer_on and
 * layer_name: for a layer_toggle (api_layer_toggle_runs()) */
static int api_binding_runs(const cJSON *b, int running, const cJSON *map, int layer_on,
                            const char *layer_name) {
    if (!cJSON_IsObject(b)) return 0;
    const cJSON *ja = cJSON_GetObjectItemCaseSensitive(b, "action");
    if (!ja) ja = cJSON_GetObjectItemCaseSensitive(b, "type");
    const char *a = cJSON_IsString(ja) ? ja->valuestring : "";
    const cJSON *jd = cJSON_GetObjectItemCaseSensitive(b, "deviceId");
    if (!jd) jd = cJSON_GetObjectItemCaseSensitive(b, "targetDevice");
    const cJSON *jc = cJSON_GetObjectItemCaseSensitive(b, "command");
    int has_dev = cJSON_IsString(jd) && jd->valuestring[0];
    int has_cmd = cJSON_IsString(jc) && jc->valuestring[0];
    if (!a[0] || strcmp(a, "device_cmd") == 0 || strcmp(a, "command") == 0) return has_dev && has_cmd;
    if (strcmp(a, "activity_start") == 0 || strcmp(a, "change_activity") == 0) {
        const cJSON *jt = cJSON_GetObjectItemCaseSensitive(b, "activityId");
        if (!jt) jt = cJSON_GetObjectItemCaseSensitive(b, "targetActivity");
        return (cJSON_IsString(jt) && jt->valuestring[0]) || has_dev;
    }
    if (strcmp(a, "activity_stop") == 0 || strcmp(a, "poweroff") == 0 || strcmp(a, "help") == 0) return running;
    if (strcmp(a, "layer_toggle") == 0) return api_layer_toggle_runs(b, running, map, layer_on, layer_name);
    if (strcmp(a, "sleep_timer") == 0) return rf_sleep_binding_minutes(b) >= 0;
    return 0;
}

/* A device command in the fields of POST /api/activity-key's answer (rf_api_key_run()) */
static void api_detail_command(cJSON *o, const char *dev, const char *cmd, const char *cmd_id, const char *tr,
                               const char *plug, const char *value) {
    cJSON_AddStringToObject(o, "kind", rf_key_kind_str(RF_KEY_COMMAND));
    cJSON_AddStringToObject(o, "deviceId", dev);
    cJSON_AddStringToObject(o, "command", cmd);
    if (cmd_id && cmd_id[0]) cJSON_AddStringToObject(o, "commandId", cmd_id);
    if (tr && tr[0]) cJSON_AddStringToObject(o, "transport", tr);
    if (plug && plug[0]) cJSON_AddStringToObject(o, "plugin", plug);
    rf_value_to_json(o, value);
}

static const char *api_str_of(const cJSON *b, const char *name, const char *alt) {
    const cJSON *j = cJSON_GetObjectItemCaseSensitive(b, name);
    if (!j && alt) j = cJSON_GetObjectItemCaseSensitive(b, alt);
    return cJSON_IsString(j) ? j->valuestring : "";
}

/* What a binding's press runs, in the fields of POST /api/activity-key's answer (its kind and
 * that kind's fields), NULL when it runs nothing (api_binding_runs()). Reads only: no layer
 * turns and no key is held. A layer_toggle is kind "layer", with the layer it names and the
 * command its press would send now ("on" with that layer off, "off" with it on). */
static cJSON *api_binding_detail(const cJSON *b, int running, const cJSON *map, int layer_on,
                                 const char *layer_name) {
    if (!api_binding_runs(b, running, map, layer_on, layer_name)) return NULL;
    cJSON *o = cJSON_CreateObject();
    if (!o) return NULL;
    const char *a = api_str_of(b, "action", "type");
    const char *dev = api_str_of(b, "deviceId", "targetDevice");
    char value[RF_VALUE_MAX];
    if (!a[0] || strcmp(a, "device_cmd") == 0 || strcmp(a, "command") == 0) {
        rf_binding_value(b, value, sizeof(value));
        api_detail_command(o, dev, api_str_of(b, "command", NULL), api_str_of(b, "commandId", NULL),
                           api_str_of(b, "transport", NULL), api_str_of(b, "plugin", NULL), value);
    } else if (strcmp(a, "activity_start") == 0 || strcmp(a, "change_activity") == 0) {
        const char *target = api_str_of(b, "activityId", "targetActivity");
        cJSON_AddStringToObject(o, "kind", rf_key_kind_str(RF_KEY_ACTIVITY_START));
        cJSON_AddStringToObject(o, "activity", target[0] ? target : dev);
    } else if (strcmp(a, "activity_stop") == 0 || strcmp(a, "poweroff") == 0) {
        cJSON_AddStringToObject(o, "kind", rf_key_kind_str(RF_KEY_ACTIVITY_STOP));
    } else if (strcmp(a, "help") == 0) {
        cJSON_AddStringToObject(o, "kind", rf_key_kind_str(RF_KEY_HELP));
    } else if (strcmp(a, "layer_toggle") == 0) {
        const char *target = api_str_of(b, "layer", NULL);
        if (!layer_name_ok(target)) target = "";
        int this_on = target[0] ? (layer_on && strcmp(layer_name, target) == 0) : layer_on;
        cJSON_AddStringToObject(o, "kind", rf_key_kind_str(RF_KEY_LAYER));
        if (target[0]) cJSON_AddStringToObject(o, "layer", target);
        const cJSON *send = cJSON_GetObjectItemCaseSensitive(b, this_on ? "off" : "on");
        const char *sdev = cJSON_IsObject(send) ? api_str_of(send, "deviceId", NULL) : "";
        const char *scmd = cJSON_IsObject(send) ? api_str_of(send, "command", NULL) : "";
        if (sdev[0] && scmd[0]) {
            cJSON_AddStringToObject(o, "deviceId", sdev);
            cJSON_AddStringToObject(o, "command", scmd);
            rf_binding_value(send, value, sizeof(value));
            rf_value_to_json(o, value);
        }
    } else if (strcmp(a, "sleep_timer") == 0) {
        cJSON_AddStringToObject(o, "kind", rf_key_kind_str(RF_KEY_SLEEP_TIMER));
        cJSON_AddNumberToObject(o, "minutes", rf_sleep_binding_minutes(b));
    }
    return o;
}

/* A listed key's binding as rf_keymap_api_keys_ex() found it (b, or np the numpadDevice), in the
 * fields of POST /api/activity-key's answer, with "longPress" and "doublePress" when the
 * binding has them and they run something; NULL when its press runs nothing. g_map_lock held. */
static cJSON *api_key_detail(const char *name, const cJSON *b, const char *np, cJSON *map, int running,
                             int layer_on, const char *layer_name) {
    int is_off = strcmp(name, "PowerOffActivity") == 0;
    cJSON *d = NULL;
    if (b && is_off && !binding_has_explicit_short(b) &&
        (cJSON_IsObject(cJSON_GetObjectItemCaseSensitive(b, "longPress")) ||
         cJSON_IsObject(cJSON_GetObjectItemCaseSensitive(b, "doublePress")))) {
        d = running ? cJSON_CreateObject() : NULL; /* bound to a long or double press only: its press ends the activity */
        if (d) cJSON_AddStringToObject(d, "kind", rf_key_kind_str(RF_KEY_ACTIVITY_STOP));
    } else if (b) {
        d = api_binding_detail(b, running, map, layer_on, layer_name);
    } else if (np && np[0]) {
        char c[64], ci[32], tr[16], pl[64], v[RF_VALUE_MAX];
        if (lookup_device_fallback_cmd_ref(map, np, name, c, sizeof(c), ci, sizeof(ci), tr, sizeof(tr), pl, sizeof(pl),
                                           v, sizeof(v))) {
            if ((d = cJSON_CreateObject())) api_detail_command(d, np, c, ci, tr, pl, v);
        } else if (lookup_device_cache_cmd(np, name, c, sizeof(c))) {
            if ((d = cJSON_CreateObject())) api_detail_command(d, np, c, NULL, NULL, NULL, NULL);
        }
    } else if (is_off && running) {
        d = cJSON_CreateObject(); /* Off with no binding ends the activity */
        if (d) cJSON_AddStringToObject(d, "kind", rf_key_kind_str(RF_KEY_ACTIVITY_STOP));
    }
    if (d && b) {
        static const char *const k_stages[] = { "longPress", "doublePress" };
        for (size_t i = 0; i < 2; i++) {
            const cJSON *sb = cJSON_GetObjectItemCaseSensitive(b, k_stages[i]);
            cJSON *sd = cJSON_IsObject(sb) ? api_binding_detail(sb, running, map, layer_on, layer_name) : NULL;
            if (sd) cJSON_AddItemToObject(d, k_stages[i], sd);
        }
    }
    return d;
}

static void api_add_names(cJSON *names, const cJSON *obj) {
    const cJSON *c = NULL;
    cJSON_ArrayForEach(c, obj) {
        if (!c->string || !api_key_name_ok(c->string)) continue;
        int dup = 0;
        const cJSON *n = NULL;
        cJSON_ArrayForEach(n, names) {
            if (strcmp(n->valuestring, c->string) == 0) { dup = 1; break; }
        }
        if (!dup) cJSON_AddItemToArray(names, cJSON_CreateString(c->string));
    }
}

typedef struct {
    const char *name;
    cJSON *detail;
} api_bound_key_t;

static int api_bound_cmp(const void *a, const void *b) {
    return strcmp(((const api_bound_key_t *)a)->name, ((const api_bound_key_t *)b)->name);
}

cJSON *rf_keymap_api_keys(uint8_t slot, rf_api_reason_t *reason) {
    return rf_keymap_api_keys_ex(slot, NULL, 0, reason);
}

static cJSON *api_keys_impl(uint8_t slot, const char *activity, int detail, int no_layer, rf_api_reason_t *reason);

cJSON *rf_keymap_api_keys_ex(uint8_t slot, const char *activity, int detail, rf_api_reason_t *reason) {
    return api_keys_impl(slot, activity, detail, 0, reason);
}

cJSON *rf_keymap_bindings_no_layer(uint8_t slot, const char *activity) {
    rf_api_reason_t reason;
    return api_keys_impl(slot, activity, 1, 1, &reason);
}

static cJSON *api_keys_impl(uint8_t slot, const char *activity, int detail, int no_layer, rf_api_reason_t *reason) {
    rf_api_reason_t dummy;
    if (!reason) reason = &dummy;
    *reason = RF_API_OK;
    if (!layer_slot_ok(slot)) { *reason = RF_API_INVALID_SLOT; return NULL; }
    unsigned long switches = get_activity_switches();
    char act[32] = "-1";
    get_current_activity(act, sizeof(act));
    /* another activity than the running one: its keys as they would be once it runs, with no
     * layer on (a layer is on only in the activity it was turned on in), and the slot's layer
     * left as it is */
    int use_layer = !no_layer;
    if (activity && activity[0] && strcmp(activity, act) != 0) {
        snprintf(act, sizeof(act), "%s", activity);
        use_layer = 0;
    }
    static const char *const k_numpad[] = { "Number0", "Number1", "Number2", "Number3", "Number4", "Number5",
                                            "Number6", "Number7", "Number8", "Number9", "NumberPlus",
                                            "NumberEnter" };
    cJSON *cands = cJSON_CreateArray();
    cJSON *root = cJSON_CreateObject();
    if (!cands || !root) {
        cJSON_Delete(cands);
        cJSON_Delete(root);
        *reason = RF_API_BAD_REQUEST;
        return NULL;
    }
    pthread_mutex_lock(&g_map_lock);
    cJSON *map = get_remote_map_unlocked(slot);
    if (!map) {
        pthread_mutex_unlock(&g_map_lock);
        cJSON_Delete(cands);
        cJSON_Delete(root);
        *reason = RF_API_NO_MAP;
        return NULL;
    }
    /* the names any of the entries the lookup reads binds; each one is then looked up as a key */
    int layer_on = (use_layer && api_running(act)) ? layer_on_unlocked(slot, act, switches) : 0;
    char layer_name[24] = "";
    if (layer_on) {
        snprintf(layer_name, sizeof(layer_name), "%s", s_layer_name[slot]);
        cJSON *layers = cJSON_GetObjectItemCaseSensitive(map, "layers");
        cJSON *lobj = cJSON_IsObject(layers) ? cJSON_GetObjectItemCaseSensitive(layers, layer_name[0] ? layer_name : act) : NULL;
        if (cJSON_IsObject(lobj)) api_add_names(cands, lobj);
    }
    cJSON *acts = cJSON_GetObjectItemCaseSensitive(map, "activities");
    if (!acts || !cJSON_IsObject(acts)) acts = map;
    cJSON *aobj = api_running(act) ? cJSON_GetObjectItemCaseSensitive(acts, act) : NULL;
    if (cJSON_IsObject(aobj)) api_add_names(cands, aobj);
    cJSON *fb = fallback_activity_obj(acts, map);
    if (cJSON_IsObject(fb)) api_add_names(cands, fb);
    for (size_t i = 0; i < sizeof(k_numpad) / sizeof(k_numpad[0]); i++) {
        cJSON *n = NULL;
        int dup = 0;
        cJSON_ArrayForEach(n, cands) {
            if (strcmp(n->valuestring, k_numpad[i]) == 0) { dup = 1; break; }
        }
        if (!dup) cJSON_AddItemToArray(cands, cJSON_CreateString(k_numpad[i]));
    }
    if (api_running(act)) {
        cJSON *n = NULL;
        int dup = 0;
        cJSON_ArrayForEach(n, cands) {
            if (strcmp(n->valuestring, "PowerOffActivity") == 0) { dup = 1; break; }
        }
        if (!dup) cJSON_AddItemToArray(cands, cJSON_CreateString("PowerOffActivity"));
    }

    int ncand = cJSON_GetArraySize(cands);
    api_bound_key_t *bound = ncand ? calloc((size_t)ncand, sizeof(*bound)) : NULL;
    int nbound = 0;
    cJSON *n = NULL;
    cJSON_ArrayForEach(n, cands) {
        if (!bound) break;
        const char *name = n->valuestring;
        char np[64] = "";
        cJSON *b = resolve_hard_btn_cfg_at_unlocked(slot, name, NULL, act, switches, use_layer, np, sizeof(np), NULL);
        int runs = 0;
        if (b && strcmp(name, "PowerOffActivity") == 0 && !binding_has_explicit_short(b) &&
            (cJSON_IsObject(cJSON_GetObjectItemCaseSensitive(b, "longPress")) ||
             cJSON_IsObject(cJSON_GetObjectItemCaseSensitive(b, "doublePress")))) {
            runs = api_running(act); /* Off bound only to a long or double press: its press ends the activity */
        } else if (b) {
            runs = api_binding_runs(b, api_running(act), map, layer_on, layer_name);
        } else if (np[0]) {
            char c[64], ci[32], tr[16], pl[64], v[RF_VALUE_MAX];
            runs = lookup_device_fallback_cmd_ref(map, np, name, c, sizeof(c), ci, sizeof(ci), tr, sizeof(tr),
                                                  pl, sizeof(pl), v, sizeof(v)) ||
                   lookup_device_cache_cmd(np, name, c, sizeof(c));
        } else if (strcmp(name, "PowerOffActivity") == 0) {
            runs = api_running(act); /* Off with no binding ends the activity */
        }
        if (!runs) continue;
        bound[nbound].name = name;
        if (detail) bound[nbound].detail = api_key_detail(name, b, np, map, api_running(act), layer_on, layer_name);
        nbound++;
    }
    if (bound) qsort(bound, (size_t)nbound, sizeof(*bound), api_bound_cmp);
    cJSON_AddStringToObject(root, "activity", act);
    if (layer_on) cJSON_AddStringToObject(root, "layer", layer_name[0] ? layer_name : act);
    else cJSON_AddNullToObject(root, "layer");
    cJSON *keys = cJSON_AddArrayToObject(root, "keys");
    for (int i = 0; keys && i < nbound; i++) cJSON_AddItemToArray(keys, cJSON_CreateString(bound[i].name));
    cJSON *bindings = detail ? cJSON_AddObjectToObject(root, "bindings") : NULL;
    for (int i = 0; i < nbound; i++) {
        if (bindings && bound[i].detail) cJSON_AddItemToObject(bindings, bound[i].name, bound[i].detail);
        else cJSON_Delete(bound[i].detail);
    }
    pthread_mutex_unlock(&g_map_lock);
    free(bound);
    cJSON_Delete(cands);
    return root;
}
