#define _GNU_SOURCE
#include "rf_sync.h"
#include "rf_sleep.h"
#include "rf_receiver.h"
#include "rf_spi.h"
#include "rf_keymap.h"
#include "rf_ota.h"
#include "rf_config_push.h"
#include "timezone_db.h"
#include "harmony_version.h"
#include "ota_channel.h"
#include "atomic_file.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <ctype.h>
#include <time.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>

#define SYNC_DEDUP_MS 2000
static char g_last_sync_act[32] = "";
static uint64_t g_last_sync_ms = 0;

void record_config_diff(int slot, const char *old_json_str, cJSON *norm) {
    if (is_companion_slot((uint8_t)slot)) return;
    char diff[256] = {0};
    int diff_len = 0;
    cJSON *old_root = (old_json_str && *old_json_str) ? cJSON_Parse(old_json_str) : NULL;

    const char *keys[] = {
        "brightness", "timeout", "touch", "gyro", "nav_key", "nav_mode",
        "btn_backlight", "night_start", "night_end", "remote_mode", "no_screen",
        "cap_buttons"
    };
    for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
        cJSON *nitem = cJSON_GetObjectItemCaseSensitive(norm, keys[i]);
        if (!nitem) continue;
        int nval = nitem->valueint;
        int oval = -999;
        if (old_root) {
            cJSON *oitem = cJSON_GetObjectItemCaseSensitive(old_root, keys[i]);
            if (oitem) oval = oitem->valueint;
        }
        if (oval != nval && oval != -999) {
            char chunk[64];
            snprintf(chunk, sizeof(chunk), "%s%s: %d->%d", diff_len ? ", " : "", keys[i], oval, nval);
            strncat(diff, chunk, sizeof(diff) - diff_len - 1);
            diff_len = strlen(diff);
        }
    }
    const char *str_keys[] = { "theme", "layout" };
    for (size_t i = 0; i < sizeof(str_keys) / sizeof(str_keys[0]); i++) {
        const char *nval = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(norm, str_keys[i]));
        const char *oval = old_root ? cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(old_root, str_keys[i])) : NULL;
        if (nval && oval && strcmp(nval, oval) != 0) {
            char chunk[64];
            snprintf(chunk, sizeof(chunk), "%s%s: %s->%s", diff_len ? ", " : "", str_keys[i], oval, nval);
            strncat(diff, chunk, sizeof(diff) - diff_len - 1);
            diff_len = strlen(diff);
        }
    }
    if (old_root) cJSON_Delete(old_root);

    if (diff_len == 0) {
        snprintf(diff, sizeof(diff), "Remote Slot %d settings modified", slot);
    }

    char details[sizeof(diff) + 32];
    snprintf(details, sizeof(details), "{\"slot\":%d,\"diff\":\"%s\"}\n", slot, diff);
    atomic_file_write_str("/data/harmony/rf_sync_pending_details.json", details);
    char ts[32];
    snprintf(ts, sizeof(ts), "%ld\n", (long)time(NULL));
    atomic_file_write_str("/data/harmony/rf_sync_pending.flag", ts);
}

int rf_nav_migrate_at_start(void) {
    int changed = rf_migrate_physical_nav();
    if (changed > 0) rf_config_version_bump();
    return changed;
}

void save_remote_config_backup(uint8_t slot, const uint8_t *p) {
    if (slot < 1 || slot > MAX_PAIRED_REMOTES) slot = 1;
    char path[64];
    snprintf(path, sizeof(path), "/data/harmony/remote_slot%d_config.json", slot);
    cJSON *root = cJSON_CreateObject();
    if (!root) return;

    int timeout = (int)p[1] | ((int)p[16] << 8);
    if (timeout <= 0) timeout = (int)p[1];
    if (timeout <= 0) timeout = 10;

    int gyro = (p[11] != 0);
    int btn_backlight = p[13];
    int night_start = p[14];
    int night_end = p[15];

    cJSON_AddNumberToObject(root, "slot", slot);
    cJSON_AddNumberToObject(root, "brightness", p[0]);
    cJSON_AddNumberToObject(root, "timeout", timeout);
    cJSON_AddBoolToObject(root, "touchEnabled", p[2] != 0);
    uint16_t nk = (uint16_t)p[3] | ((uint16_t)p[4] << 8);
    cJSON_AddNumberToObject(root, "navToggleKey", nk);
    cJSON_AddNumberToObject(root, "navToggleMode", p[5]);
    cJSON_AddBoolToObject(root, "usbEth", p[6] != 0);
    cJSON_AddBoolToObject(root, "confirmActivity", p[7] != 0);
    cJSON_AddNumberToObject(root, "version", p[8]);
    int ts = (p[9] >= 1 && p[9] <= 3) ? p[9] : 2;
    cJSON_AddNumberToObject(root, "touchSensitivity", ts);
    cJSON_AddNumberToObject(root, "remoteMode", 0);
    cJSON_AddBoolToObject(root, "gyroEnabled", gyro != 0);
    cJSON_AddNumberToObject(root, "btnBacklight", btn_backlight);
    cJSON_AddNumberToObject(root, "nightStart", night_start);
    cJSON_AddNumberToObject(root, "nightEnd", night_end);
    int cap_buttons = (p[17] == 0) ? 0 : 1;
    cJSON_AddBoolToObject(root, "capButtonsEnabled", cap_buttons != 0);
    /* p[18]: 1 on, 2 off, 0 not reported (what remotes send today): then the stored value stays */
    if (p[18] == 1 || p[18] == 2) cJSON_AddBoolToObject(root, "powerDebug", p[18] == 1);

    int lang_id = (p[19] <= 6) ? p[19] : 0;
    const char *lang_str = "en";
    if (lang_id == 1) lang_str = "de";
    else if (lang_id == 2) lang_str = "fr";
    else if (lang_id == 3) lang_str = "nl";
    else if (lang_id == 4) lang_str = "es";
    else if (lang_id == 5) lang_str = "it";
    else if (lang_id == 6) lang_str = "he";
    cJSON_AddStringToObject(root, "language", lang_str);
    if (rf_theme_name(p[20])) cJSON_AddStringToObject(root, "theme", rf_theme_name(p[20]));
    if (rf_layout_name(p[21])) cJSON_AddStringToObject(root, "layout", rf_layout_name(p[21]));
    /* p[22]: the remote's navigation keys. RF_NAV_KEYS_LEGACY is the old Physical Button Nav switch
     * on (an older remote's own setting, or a remote that has not had its keys from this Hub yet):
     * with no navigation keys in the map, every activity gets the switch's keys */
    int legacy_rc = p[22] == RF_NAV_KEYS_LEGACY ? rf_nav_keys_apply_legacy(slot) : 0;
    if (legacy_rc > 0) rf_config_version_bump();

    int has_ui_opts = (slot >= 1 && slot <= MAX_PAIRED_REMOTES &&
                       (g_remote_versions[slot - 1].caps & RF_CAP_ACT_UI_OPTS));
    if (has_ui_opts) {
        int fsz = p[23] & RF_SET_FONT_MASK;
        if (fsz > RF_FONT_XLARGE) fsz = RF_FONT_NORMAL;
        const char *fsz_str = (fsz == RF_FONT_LARGE) ? "large" : (fsz == RF_FONT_XLARGE ? "xlarge" : "normal");
        cJSON_AddStringToObject(root, "fontSize", fsz_str);
        cJSON_AddNumberToObject(root, "font_size", fsz);
        cJSON_AddBoolToObject(root, "numpadEnabled", (p[23] & RF_SET_NUMPAD_DISABLED) == 0);
    }

    int has_key_ack = (slot >= 1 && slot <= MAX_PAIRED_REMOTES &&
                       (g_remote_versions[slot - 1].caps & RF_CAP_KEY_ACK));
    if (has_key_ack) {
        cJSON_AddBoolToObject(root, "keyAckEnabled", (p[23] & RF_SET_KEY_ACK_ENABLED) != 0);
    }

    /* The remote answers every settings push with this backup, which has no no-screen byte and
     * no power debug value: keep what the settings API stored for them. Replacing the file with
     * the frame's view lost both, and the next config push turned no-screen mode and power
     * logging off again. */
    FILE *of = fopen(path, "r");
    if (of) {
        char old_txt[4096];
        size_t on = fread(old_txt, 1, sizeof(old_txt) - 1, of);
        fclose(of);
        old_txt[on] = '\0';
        cJSON *old = cJSON_Parse(old_txt);
        static const char *const keep[] = { "noScreen", "no_screen", "powerDebug", "power_debug",
                                            "debugLogging", "debug_logging", "fontSize", "font_size",
                                            "numpadEnabled", "keyAckEnabled",
                                            "longPressMs", "doublePressMs", NULL };
        for (int k = 0; old && keep[k]; k++) {
            if (k >= 2 && k <= 5 && (p[18] == 1 || p[18] == 2)) continue; /* the frame carried power debug */
            if (k >= 6 && k <= 8 && has_ui_opts) continue; /* the frame carried fontSize + numpadEnabled */
            if (k == 9 && has_key_ack) continue; /* the frame carried keyAckEnabled */
            cJSON *ov = cJSON_GetObjectItem(old, keep[k]);
            if (ov) cJSON_AddItemToObject(root, keep[k], cJSON_Duplicate(ov, 1));
        }
        cJSON_Delete(old);
    }
    if (!cJSON_GetObjectItem(root, "powerDebug")) cJSON_AddBoolToObject(root, "powerDebug", 0);
    if (!cJSON_GetObjectItem(root, "fontSize")) cJSON_AddStringToObject(root, "fontSize", "normal");
    if (!cJSON_GetObjectItem(root, "numpadEnabled")) cJSON_AddBoolToObject(root, "numpadEnabled", 1);
    if (!cJSON_GetObjectItem(root, "keyAckEnabled")) cJSON_AddBoolToObject(root, "keyAckEnabled", 0);
    /* the switch stays stored while its keys are not in the map: reported on now with a map that
     * cannot be read or saved (as the settings route does), or one the start's migration kept */
    if (legacy_rc < 0) cJSON_AddBoolToObject(root, "physicalNavEnabled", 1);
    rf_nav_keep_legacy_switch(slot, root);

    char *txt = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (txt) {
        int need_write = 1;
        FILE *ef = fopen(path, "r");
        if (ef) {
            fseek(ef, 0, SEEK_END);
            long sz = ftell(ef);
            fseek(ef, 0, SEEK_SET);
            if (sz == (long)strlen(txt)) {
                char *cur = (char *)malloc((size_t)sz + 1);
                if (cur) {
                    if (fread(cur, 1, (size_t)sz, ef) == (size_t)sz) {
                        cur[sz] = '\0';
                        if (strcmp(cur, txt) == 0) {
                            need_write = 0;
                        }
                    }
                    free(cur);
                }
            }
            fclose(ef);
        }
        if (need_write) {
            if (atomic_file_write_str(path, txt) == 0) {
                printf("[*] Saved remote config backup to %s\n", path);
            } else {
                fprintf(stderr, "[-] Could not save %s (flash full?)\n", path);
            }
        }
        free(txt);
    }
}

void rf_build_settings_push_ex(rf_frame_t *f, uint8_t slot, int bright, int timeout, int touch, int gyro,
                               int nav_key, int nav_mode, int confirm_act, int touch_sens,
                               int remote_mode, int btn_backlight,
                               int night_start, int night_end, int usbeth, int no_screen,
                               int cap_buttons, int power_debug, int language, int theme, int layout,
                               int physical_nav, int font_size, int numpad_enabled) {
    uint8_t payload[26] = {0};
    payload[0] = (uint8_t)(bright < 1 ? 1 : (bright > 5 ? 5 : bright));
    payload[1] = (uint8_t)(touch ? 1 : 0);
    payload[2] = (uint8_t)(gyro ? 1 : 0);
    payload[3] = (uint8_t)((timeout >> 8) & 0xFF);
    payload[4] = (uint8_t)(timeout & 0xFF);
    payload[5] = (uint8_t)(nav_key & 0xFF);
    payload[6] = (uint8_t)((nav_key >> 8) & 0xFF);
    payload[7] = (uint8_t)nav_mode;
    payload[8] = (uint8_t)(confirm_act ? 1 : 0);
    payload[9] = (uint8_t)(touch_sens >= 1 && touch_sens <= 3 ? touch_sens : 2);
    payload[10] = 0; /* remote_mode: always 0 (activity mode) */
    /* Older remotes take this byte as an accelerometer rate: 50 makes them write the stock
     * data_rate. Newer remotes ignore it and always use the stock LIS3DH setup. */
    payload[11] = 50;
    payload[12] = (uint8_t)(btn_backlight >= 0 && btn_backlight <= 2 ? btn_backlight : 2);
    payload[13] = (uint8_t)(night_start >= 0 && night_start <= 23 ? night_start : 22);
    payload[14] = (uint8_t)(night_end >= 0 && night_end <= 23 ? night_end : 7);
    payload[15] = (uint8_t)(usbeth ? 1 : 0);
    payload[16] = (uint8_t)g_config_version;
    payload[17] = (uint8_t)(no_screen ? 1 : 0);
    payload[18] = (uint8_t)(cap_buttons ? 1 : 2);
    payload[19] = (uint8_t)(power_debug ? 1 : 2);
    payload[20] = (uint8_t)(language >= 0 && language <= 6 ? language : 0);
    payload[21] = (uint8_t)(rf_theme_name((uint8_t)theme) ? theme : 0);
    payload[22] = (uint8_t)(rf_layout_name((uint8_t)layout) ? layout : 0);
    payload[23] = (uint8_t)((physical_nav >= RF_NAV_KEYS_NONE && physical_nav <= RF_NAV_KEYS_PER_ACTIVITY) ? physical_nav : RF_NAV_KEYS_NONE); /* RF_NAV_KEYS_* */
    int fsz = (font_size >= RF_FONT_NORMAL && font_size <= RF_FONT_XLARGE) ? font_size : RF_FONT_NORMAL;
    int key_ack = (slot >= 1 && slot <= MAX_PAIRED_REMOTES && g_slot_key_ack[slot - 1]) ? RF_SET_KEY_ACK_ENABLED : 0;
    payload[24] = (uint8_t)((fsz & RF_SET_FONT_MASK) | (numpad_enabled ? 0 : RF_SET_NUMPAD_DISABLED) |
                            key_ack | RF_SET_UI_OPTS_VALID);
    rf_build_frame(f, slot, RF_MSG_SETTINGS_PUSH, ++g_tx_seq, RF_FLAG_ACK_REQ, payload, 25);
}

void rf_build_settings_push(rf_frame_t *f, uint8_t slot, int bright, int timeout, int touch, int gyro,
                            int nav_key, int nav_mode, int confirm_act, int touch_sens,
                            int remote_mode, int btn_backlight,
                            int night_start, int night_end, int usbeth, int no_screen,
                            int cap_buttons, int power_debug, int language, int theme, int layout,
                            int physical_nav) {
    rf_build_settings_push_ex(f, slot, bright, timeout, touch, gyro, nav_key, nav_mode, confirm_act,
                              touch_sens, remote_mode, btn_backlight, night_start, night_end, usbeth,
                              no_screen, cap_buttons, power_debug, language, theme, layout,
                              physical_nav, RF_FONT_NORMAL, 1);
}

int rf_send_settings_push_slot_ex(uint8_t slot, int bright, int timeout, int touch, int gyro,
                                  int nav_key, int nav_mode, int confirm_act, int touch_sens,
                                  int remote_mode, int btn_backlight,
                                  int night_start, int night_end, int usbeth, int no_screen,
                                  int cap_buttons, int power_debug, int language, int theme, int layout,
                                  int physical_nav, int font_size, int numpad_enabled) {
    if (g_rf_fd < 0 || !g_has_paired_device) return -1;
    rf_frame_t f;
    rf_build_settings_push_ex(&f, slot, bright, timeout, touch, gyro, nav_key, nav_mode, confirm_act, touch_sens,
                              remote_mode, btn_backlight, night_start, night_end, usbeth, no_screen,
                              cap_buttons, power_debug, language, theme, layout, physical_nav,
                              font_size, numpad_enabled);
    return rf_send_frame_acked(&f, 300);
}

int rf_send_settings_push_slot(uint8_t slot, int bright, int timeout, int touch, int gyro,
                               int nav_key, int nav_mode, int confirm_act, int touch_sens,
                               int remote_mode, int btn_backlight,
                               int night_start, int night_end, int usbeth, int no_screen,
                               int cap_buttons, int power_debug, int language, int theme, int layout,
                               int physical_nav) {
    return rf_send_settings_push_slot_ex(slot, bright, timeout, touch, gyro, nav_key, nav_mode, confirm_act,
                                         touch_sens, remote_mode, btn_backlight, night_start, night_end,
                                         usbeth, no_screen, cap_buttons, power_debug, language, theme, layout,
                                         physical_nav, RF_FONT_NORMAL, 1);
}

void rf_send_hub_activity_sync_slot(const char *act_id, uint8_t seq, uint8_t slot, uint8_t state) {
    if (g_rf_fd < 0 || !g_has_paired_device) return;
    if (is_companion_slot(slot)) return;

    char act_name[24] = {0};
    get_activity_name_by_id(act_id, act_name, sizeof(act_name));

    rf_frame_t f;
    uint8_t payload[25] = {0};
    if (strlen(act_id) <= 2 || strcmp(act_id, "-1") == 0) {
        strncpy((char *)&payload[0], act_id, 3);
        strncpy((char *)&payload[3], act_name, 21);
    } else {
        strncpy((char *)&payload[0], act_id, 10);
        strncpy((char *)&payload[10], act_name, 14);
    }
    payload[24] = state; /* RF_ACT_SYNC_COMPLETE, _QUERY or _STARTING */

    rf_build_frame(&f, slot ? slot : 0x01, RF_MSG_ACTIVITY_SYNC, seq, 0, payload, 25);
    rf_send_frame(&f);
}

void rf_send_hub_activity_sync_seq(const char *act_id, uint8_t seq) {
    rf_send_hub_activity_sync_state(act_id, seq, RF_ACT_SYNC_COMPLETE);
}

void rf_send_hub_activity_sync_state(const char *act_id, uint8_t seq, uint8_t state) {
    if (g_rf_fd < 0 || !g_has_paired_device) return;

    for (int i = 0; i < MAX_PAIRED_REMOTES; i++) {
        if (g_paired_remotes[i].active && !g_paired_remotes[i].link_lost) {
            if (is_companion_slot(g_paired_remotes[i].slot)) continue;
            uint8_t slot = g_paired_remotes[i].slot;
            /* An older remote takes a start notice for the end and closes its switch screen */
            if (state == RF_ACT_SYNC_STARTING &&
                (slot < 1 || slot > MAX_PAIRED_REMOTES || !(g_remote_versions[slot - 1].caps & RF_CAP_SWITCH_START)))
                continue;
            rf_send_hub_activity_sync_slot(act_id, seq, slot, state);
            usleep(10000);
        }
    }
}

void rf_send_hub_activity_query_reply(uint8_t seq, uint8_t slot) {
    char act[32] = "";
    if (slot >= 1 && slot <= MAX_PAIRED_REMOTES && (g_remote_versions[slot - 1].caps & RF_CAP_SWITCH_START) &&
        is_activity_transitioning() && get_activity_target(act, sizeof(act))) {
        /* The remote keeps its switch screen; a plain reply after this tells it the switch is over */
        rf_send_hub_activity_sync_slot(act, seq, slot, RF_ACT_SYNC_QUERY_SWITCHING);
        return;
    }
    snprintf(act, sizeof(act), "-1");
    get_current_activity(act, sizeof(act));
    rf_send_hub_activity_sync_slot(act, seq, slot, RF_ACT_SYNC_QUERY);
}

void rf_send_hub_activity_sync(const char *act_id) {
    if (g_rf_fd < 0 || !g_has_paired_device) return;

    /* Dedup */
    uint64_t now = get_monotonic_ms();
    if (strcmp(act_id, g_last_sync_act) == 0 && (now - g_last_sync_ms) < SYNC_DEDUP_MS) return;
    strncpy(g_last_sync_act, act_id, sizeof(g_last_sync_act) - 1);
    g_last_sync_act[sizeof(g_last_sync_act) - 1] = '\0';
    g_last_sync_ms = now;

    rf_send_hub_activity_sync_seq(act_id, ++g_tx_seq);
}

static size_t np_utf8_len(const char *src, size_t max_bytes) {
    if (!src || !max_bytes) return 0;
    size_t len = strlen(src);
    if (len > max_bytes) {
        len = max_bytes;
        while (len > 0 && ((unsigned char)src[len] & 0xC0) == 0x80) len--;
    }
    return len;
}

static size_t np_utf8_copy(char *dst, size_t max_bytes, const char *src) {
    if (!src || !max_bytes) { if (dst) memset(dst, 0, max_bytes); return 0; }
    size_t len = np_utf8_len(src, max_bytes);
    if (len) memcpy(dst, src, len);
    if (len < max_bytes) memset(dst + len, 0, max_bytes - len);
    return len;
}

static void np_put_u32_le(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)((v >> 8) & 0xFF);
    p[2] = (uint8_t)((v >> 16) & 0xFF);
    p[3] = (uint8_t)((v >> 24) & 0xFF);
}

typedef struct {
    uint8_t state;
    uint8_t seq;
    int seq_valid;
    char device_id[8];
    char title[48];
    char artist[48];
    char app[20];
    uint32_t elapsed_s;
    uint32_t duration_s;
    uint64_t updated_ms;
} rf_np_cache_t;

static pthread_mutex_t s_np_lock = PTHREAD_MUTEX_INITIALIZER;
static rf_np_cache_t s_np_cache;
static uint8_t s_np_slot_seq[MAX_PAIRED_REMOTES + 1];
static uint64_t s_np_slot_sent_ms[MAX_PAIRED_REMOTES + 1];

static bool np_slot_eligible(uint8_t slot) {
    if (slot < 1 || slot > MAX_PAIRED_REMOTES || is_companion_slot(slot)) return false;
    if (!(g_remote_versions[slot - 1].caps & RF_CAP_NOW_PLAYING)) return false;
    for (int i = 0; i < MAX_PAIRED_REMOTES; i++) {
        if (g_paired_remotes[i].slot == slot && g_paired_remotes[i].active && !g_paired_remotes[i].link_lost)
            return true;
    }
    return false;
}

static uint32_t np_cache_elapsed_at(const rf_np_cache_t *c, uint64_t now_ms) {
    uint32_t el = c->elapsed_s;
    if (c->state == RF_NP_PLAYING && c->updated_ms > 0 && now_ms > c->updated_ms) {
        el += (uint32_t)((now_ms - c->updated_ms) / 1000);
    }
    if (c->duration_s > 0 && el > c->duration_s) el = c->duration_s;
    return el;
}

static void np_send_full_to_slot(uint8_t slot, const rf_np_cache_t *c, uint32_t elapsed_s) {
    size_t tlen = (c->state != RF_NP_STOPPED) ? np_utf8_len(c->title, 45) : 0;
    size_t t1len = (tlen > 22) ? np_utf8_len(c->title, 22) : tlen;
    size_t t2len = (tlen > t1len) ? np_utf8_len(c->title + t1len, 23) : 0;
    size_t alen = (c->state != RF_NP_STOPPED) ? np_utf8_len(c->artist, 46) : 0;
    size_t a1len = (alen > 23) ? np_utf8_len(c->artist, 23) : alen;
    size_t a2len = (alen > a1len) ? np_utf8_len(c->artist + a1len, 23) : 0;
    int has_app_or_dev = (c->state != RF_NP_STOPPED) && (c->app[0] || c->device_id[0]);

    uint8_t flags = 0;
    if (c->state != RF_NP_STOPPED) {
        if (t2len > 0) flags |= RF_NP_FLAG_HAS_TITLE2;
        if (a1len > 0) flags |= RF_NP_FLAG_HAS_ARTIST;
        if (a2len > 0) flags |= RF_NP_FLAG_HAS_ARTIST2;
        if (has_app_or_dev) flags |= RF_NP_FLAG_HAS_APP;
        if (c->duration_s > 0 || elapsed_s > 0) flags |= RF_NP_FLAG_HAS_TIME;
    }

    rf_frame_t f;
    uint8_t payload[25];

    /* PART_TITLE (0) */
    memset(payload, 0, sizeof(payload));
    payload[0] = (uint8_t)((RF_NP_PART_TITLE << 4) | (c->state & 0x03));
    payload[1] = c->seq;
    payload[2] = flags;
    if (t1len > 0) memcpy(&payload[3], c->title, t1len);
    rf_build_frame(&f, slot, RF_MSG_NOW_PLAYING, ++g_tx_seq, 0, payload, 25);
    rf_send_frame(&f);

    if (flags & RF_NP_FLAG_HAS_TITLE2) {
        usleep(6000);
        memset(payload, 0, sizeof(payload));
        payload[0] = (uint8_t)((RF_NP_PART_TITLE2 << 4) | (c->state & 0x03));
        payload[1] = c->seq;
        memcpy(&payload[2], c->title + t1len, t2len);
        rf_build_frame(&f, slot, RF_MSG_NOW_PLAYING, ++g_tx_seq, 0, payload, 25);
        rf_send_frame(&f);
    }
    if (flags & RF_NP_FLAG_HAS_ARTIST) {
        usleep(6000);
        memset(payload, 0, sizeof(payload));
        payload[0] = (uint8_t)((RF_NP_PART_ARTIST << 4) | (c->state & 0x03));
        payload[1] = c->seq;
        memcpy(&payload[2], c->artist, a1len);
        rf_build_frame(&f, slot, RF_MSG_NOW_PLAYING, ++g_tx_seq, 0, payload, 25);
        rf_send_frame(&f);
    }
    if (flags & RF_NP_FLAG_HAS_ARTIST2) {
        usleep(6000);
        memset(payload, 0, sizeof(payload));
        payload[0] = (uint8_t)((RF_NP_PART_ARTIST2 << 4) | (c->state & 0x03));
        payload[1] = c->seq;
        memcpy(&payload[2], c->artist + a1len, a2len);
        rf_build_frame(&f, slot, RF_MSG_NOW_PLAYING, ++g_tx_seq, 0, payload, 25);
        rf_send_frame(&f);
    }
    if (flags & RF_NP_FLAG_HAS_APP) {
        usleep(6000);
        memset(payload, 0, sizeof(payload));
        payload[0] = (uint8_t)((RF_NP_PART_APP << 4) | (c->state & 0x03));
        payload[1] = c->seq;
        if (c->device_id[0]) {
            size_t dl = strlen(c->device_id);
            if (dl > 6) dl = 6;
            memcpy(&payload[2], c->device_id, dl);
        }
        np_utf8_copy((char *)&payload[8], 17, c->app);
        rf_build_frame(&f, slot, RF_MSG_NOW_PLAYING, ++g_tx_seq, 0, payload, 25);
        rf_send_frame(&f);
    }
    if (flags & RF_NP_FLAG_HAS_TIME) {
        usleep(6000);
        memset(payload, 0, sizeof(payload));
        payload[0] = (uint8_t)((RF_NP_PART_TIME << 4) | (c->state & 0x03));
        payload[1] = c->seq;
        np_put_u32_le(&payload[3], elapsed_s);
        np_put_u32_le(&payload[7], c->duration_s);
        rf_build_frame(&f, slot, RF_MSG_NOW_PLAYING, ++g_tx_seq, 0, payload, 12);
        rf_send_frame(&f);
    }
}

static void np_send_time_only_to_slot(uint8_t slot, uint8_t state, uint8_t seq,
                                      uint32_t elapsed_s, uint32_t duration_s) {
    uint8_t payload[12] = {0};
    payload[0] = (uint8_t)((RF_NP_PART_TIME << 4) | (state & 0x03));
    payload[1] = seq;
    payload[2] = RF_NP_TIME_ONLY;
    np_put_u32_le(&payload[3], elapsed_s);
    np_put_u32_le(&payload[7], duration_s);
    rf_frame_t f;
    rf_build_frame(&f, slot, RF_MSG_NOW_PLAYING, ++g_tx_seq, 0, payload, 12);
    rf_send_frame(&f);
}

void rf_send_now_playing(uint8_t state, const char *device_id, const char *title,
                         const char *artist, const char *app,
                         uint32_t elapsed_s, uint32_t duration_s, int time_only) {
    if (g_rf_fd < 0 || !g_has_paired_device) return;
    if (is_ota_busy() || rf_config_push_active()) return;
    if (state > RF_NP_PAUSED) state = RF_NP_STOPPED;

    uint64_t now_ms = get_monotonic_ms();
    rf_np_cache_t snap;
    int do_time_only = 0;

    pthread_mutex_lock(&s_np_lock);
    if (time_only && s_np_cache.seq_valid && state != RF_NP_STOPPED) {
        s_np_cache.state = state;
        s_np_cache.elapsed_s = elapsed_s;
        s_np_cache.duration_s = duration_s;
        s_np_cache.updated_ms = now_ms;
        snap = s_np_cache;
        do_time_only = 1;
    } else {
        uint8_t next_seq = (uint8_t)(s_np_cache.seq + 1);
        if (next_seq == 0) next_seq = 1;
        memset(&s_np_cache, 0, sizeof(s_np_cache));
        s_np_cache.state = state;
        s_np_cache.seq = next_seq;
        s_np_cache.seq_valid = (state != RF_NP_STOPPED);
        if (state != RF_NP_STOPPED) {
            if (device_id && device_id[0]) snprintf(s_np_cache.device_id, sizeof(s_np_cache.device_id), "%.6s", device_id);
            np_utf8_copy(s_np_cache.title, 45, title);
            np_utf8_copy(s_np_cache.artist, 46, artist);
            np_utf8_copy(s_np_cache.app, 17, app);
            s_np_cache.elapsed_s = elapsed_s;
            s_np_cache.duration_s = duration_s;
        }
        s_np_cache.updated_ms = now_ms;
        snap = s_np_cache;
    }
    pthread_mutex_unlock(&s_np_lock);

    for (uint8_t slot = 1; slot <= MAX_PAIRED_REMOTES; slot++) {
        if (!np_slot_eligible(slot)) continue;
        if (do_time_only) {
            np_send_time_only_to_slot(slot, snap.state, snap.seq, snap.elapsed_s, snap.duration_s);
        } else {
            np_send_full_to_slot(slot, &snap, snap.elapsed_s);
        }
        pthread_mutex_lock(&s_np_lock);
        if (snap.state == RF_NP_STOPPED) s_np_slot_seq[slot] = 0;
        else s_np_slot_seq[slot] = snap.seq;
        s_np_slot_sent_ms[slot] = now_ms;
        pthread_mutex_unlock(&s_np_lock);
    }
}

void rf_resend_now_playing_slot(uint8_t slot, int force) {
    if (g_rf_fd < 0 || !g_has_paired_device) return;
    if (is_ota_busy() || rf_config_push_active()) return;
    if (!np_slot_eligible(slot)) return;

    uint64_t now_ms = get_monotonic_ms();
    rf_np_cache_t snap;
    int send_mode = 0; /* 0 = none, 1 = full, 2 = time_only */

    pthread_mutex_lock(&s_np_lock);
    if (force) s_np_slot_seq[slot] = 0;
    if (s_np_cache.state != RF_NP_STOPPED && s_np_cache.seq_valid) {
        if (s_np_slot_seq[slot] != s_np_cache.seq) {
            snap = s_np_cache;
            send_mode = 1;
        } else if (s_np_cache.state == RF_NP_PLAYING && now_ms - s_np_slot_sent_ms[slot] >= 15000) {
            snap = s_np_cache;
            send_mode = 2;
        }
    }
    pthread_mutex_unlock(&s_np_lock);

    if (send_mode == 0) return;
    uint32_t el = np_cache_elapsed_at(&snap, now_ms);
    if (send_mode == 1) {
        np_send_full_to_slot(slot, &snap, el);
    } else {
        np_send_time_only_to_slot(slot, snap.state, snap.seq, el, snap.duration_s);
    }
    pthread_mutex_lock(&s_np_lock);
    s_np_slot_seq[slot] = snap.seq;
    s_np_slot_sent_ms[slot] = now_ms;
    pthread_mutex_unlock(&s_np_lock);
}

#define TZ_CACHE_TTL_S       86400  /* 24 hours */
#define OTA_CACHE_TTL_S      86400  /* 24 hours */

static char s_cached_tz_prefix[TZ_MAX_RF_PREFIX_LEN + 1];
static uint8_t s_cached_tz_len = 0;
static uint32_t s_tz_cache_epoch = 0;

static char s_cached_ota_ver[32] = {0};
static bool s_cached_ota_avail = false;
static uint32_t s_ota_cache_epoch = 0;

void rf_sync_cache_invalidate(void) {
    s_tz_cache_epoch = 0;
    s_ota_cache_epoch = 0;
}

void rf_config_version_bump(void) {
    g_config_version++;
    if (g_config_version == 0) g_config_version = 1;
    char vline[16];
    snprintf(vline, sizeof(vline), "%d\n", g_config_version);
    if (atomic_file_write_str("/data/harmony/config_version", vline) != 0) {
        fprintf(stderr, "[-] Could not save /data/harmony/config_version\n");
    }
}

static void get_cached_tz_prefix(uint32_t now, char *out_prefix, uint8_t *out_len) {
    if (s_tz_cache_epoch == 0 || now < s_tz_cache_epoch || now - s_tz_cache_epoch >= TZ_CACHE_TTL_S) {
        FILE *ftz = fopen("/etc/TZ", "r");
        char tz[64] = TZ_DEFAULT_POSIX;
        if (ftz) {
            if (fgets(tz, sizeof(tz), ftz)) {
                char *nl = strchr(tz, '\n'); if (nl) *nl = '\0';
                char *cr = strchr(tz, '\r'); if (cr) *cr = '\0';
            }
            fclose(ftz);
        }
        timezone_get_rf_prefix(tz, s_cached_tz_prefix, sizeof(s_cached_tz_prefix));
        s_cached_tz_len = (uint8_t)strlen(s_cached_tz_prefix);
        if (s_cached_tz_len > TZ_MAX_RF_PREFIX_LEN) s_cached_tz_len = TZ_MAX_RF_PREFIX_LEN;
        s_tz_cache_epoch = now;
    }
    memcpy(out_prefix, s_cached_tz_prefix, s_cached_tz_len);
    out_prefix[s_cached_tz_len] = '\0';
    *out_len = s_cached_tz_len;
}

/* The Hub's remote image version (remote_ui.version, else VERSION), cached for 24 h */
static void ota_version_cache_refresh(void) {
    uint32_t now = (uint32_t)time(NULL);
    if (s_ota_cache_epoch == 0 || now < s_ota_cache_epoch || now - s_ota_cache_epoch >= OTA_CACHE_TTL_S) {
        const char *vdir = g_rf_version_dir ? g_rf_version_dir : "/data/harmony";
        char vpath[256];
        snprintf(vpath, sizeof(vpath), "%s/remote_ui.version", vdir);
        FILE *vf = fopen(vpath, "r");
        if (!vf) {
            snprintf(vpath, sizeof(vpath), "%s/VERSION", vdir);
            vf = fopen(vpath, "r");
        }
        if (vf) {
            char ota_ver[32] = {0};
            if (fgets(ota_ver, sizeof(ota_ver), vf)) {
                char *nl = strchr(ota_ver, '\r'); if (nl) *nl = '\0';
                nl = strchr(ota_ver, '\n'); if (nl) *nl = '\0';
                const char *clean = (ota_ver[0] == 'v' || ota_ver[0] == 'V') ? ota_ver + 1 : ota_ver;
                strncpy(s_cached_ota_ver, clean, sizeof(s_cached_ota_ver) - 1);
                s_cached_ota_ver[sizeof(s_cached_ota_ver) - 1] = '\0';
                s_cached_ota_avail = true;
            }
            fclose(vf);
        } else {
            s_cached_ota_avail = false;
            s_cached_ota_ver[0] = '\0';
        }
        s_ota_cache_epoch = now;
    }
}

uint8_t rf_check_update_flags(uint8_t slot) {
    uint8_t flags = 0;
    int idx = (slot >= 1 && slot <= MAX_PAIRED_REMOTES) ? slot - 1 : 0;

    /* 1. Config update check (pure in-memory): Hub config_version differs from remote */
    if (g_config_version > 0 && g_config_version != g_remote_versions[idx].config_version) {
        flags |= 0x01;
    }

    /* 2. OTA update check (cached from version metadata with 24h TTL; binary is fetched on-demand to /tmp) */
    if (rf_remote_ota_available(idx + 1)) flags |= 0x02;
    return flags;
}

/* The Hub's remote image (remote_ui.version) against the version the remote runs (its report,
 * or the full version the last RF update sent while the report matches it). Newer, as for every
 * release; "differs" when either side is a development build (four fields): a remote on 4.0.0.57
 * under a Hub back on 4.0.0 is offered the release image, and the same development build on both
 * sides is not offered again. The remote itself compares the Hub's three fields with its own
 * version and shows no mark for a development build (RF carries three fields). */
bool rf_remote_ota_available(uint8_t slot) {
    ota_version_cache_refresh();
    if (slot < 1 || slot > MAX_PAIRED_REMOTES || !s_cached_ota_avail || !s_cached_ota_ver[0]) return false;
    if (!rf_remote_can_run_image(slot)) return false;   /* no update mark it could never install */
    if (rf_remote_needs_usb_update(slot)) return false; /* not offered: it cannot install it over RF */
    const char *rv = rf_state_remote_version_full(slot);
    int cmp = harmony_version_compare(s_cached_ota_ver, rv);
    if (ota_version_is_dev(s_cached_ota_ver) || ota_version_is_dev(rv)) return cmp != 0;
    return cmp > 0;
}

void rf_notify_update_available(uint8_t target_slot) {
    if (g_rf_fd < 0 || !g_has_paired_device) return;
    uint8_t flags = rf_check_update_flags(target_slot);
    if (!flags) return;

    rf_frame_t f;
    uint8_t payload[25] = {0};
    payload[0] = flags;
    payload[1] = g_config_version;
    if (s_cached_ota_avail && s_cached_ota_ver[0]) {
        unsigned int maj = 0, min = 0, pat = 0;
        if (sscanf(s_cached_ota_ver, "%u.%u.%u", &maj, &min, &pat) >= 2) {
            payload[2] = (uint8_t)maj;
            payload[3] = (uint8_t)min;
            payload[4] = (uint8_t)pat;
        }
    }
    rf_build_frame(&f, target_slot ? target_slot : 0x01, RF_MSG_UPDATE_NOTIFY, ++g_tx_seq, 0, payload, 8);
    rf_send_frame(&f);
}

#define TIME_SYNC_PAYLOAD_LEN 25
/* A remote with its screen on sends SYNC_REQUEST every 800 ms. The time itself only needs
 * a refresh every few minutes (the remote keeps time with its RTC), but the timezone,
 * update flags, config version and Hub address in the same frame must reach it as soon as
 * they change. */
#define TIME_SYNC_REFRESH_S 300

static uint32_t s_time_sync_last_epoch[MAX_PAIRED_REMOTES + 1];
static uint8_t s_time_sync_last_payload[MAX_PAIRED_REMOTES + 1][TIME_SYNC_PAYLOAD_LEN];

static void build_time_sync_payload(uint8_t slot, uint8_t *payload) {
    uint32_t now_epoch = (uint32_t)time(NULL);

    /* 4 bytes epoch seconds (little-endian) */
    payload[0] = (uint8_t)(now_epoch & 0xFF);
    payload[1] = (uint8_t)((now_epoch >> 8) & 0xFF);
    payload[2] = (uint8_t)((now_epoch >> 16) & 0xFF);
    payload[3] = (uint8_t)((now_epoch >> 24) & 0xFF);

    /* Timezone prefix string (cached with 24h TTL) */
    char rf_prefix[TZ_MAX_RF_PREFIX_LEN + 1] = {0};
    uint8_t tz_len = 0;
    get_cached_tz_prefix(now_epoch, rf_prefix, &tz_len);
    payload[4] = tz_len;
    memcpy(&payload[5], rf_prefix, tz_len);

    /* Byte 19: Update notification flags */
    payload[19] = rf_check_update_flags(slot ? slot : 0x01);

    /* Config version embedded at byte 20 */
    payload[20] = g_config_version;

    /* Embed Hub RF address in bytes 21..24 */
    if (g_hub_rf_addr[0] || g_hub_rf_addr[1] || g_hub_rf_addr[2] || g_hub_rf_addr[3]) {
        memcpy(&payload[21], g_hub_rf_addr, 4);
    } else if (g_paired_addr[0] || g_paired_addr[1] || g_paired_addr[2] || g_paired_addr[3]) {
        memcpy(&payload[21], g_paired_addr, 4);
    }
}

void rf_send_long_press_feedback(uint8_t slot, const char *button) {
    if (slot < 1 || slot > MAX_PAIRED_REMOTES) return;
    if (!(g_remote_versions[slot - 1].caps & RF_CAP_KEY_FEEDBACK) || is_ota_busy()) return;
    uint16_t code = button ? rf_button_name_to_code(button) : 0;
    uint8_t payload[3] = { RF_KEY_FEEDBACK_LONG, (uint8_t)(code & 0xFF), (uint8_t)(code >> 8) };
    rf_frame_t f;
    rf_build_frame(&f, slot, RF_MSG_KEY_FEEDBACK, ++g_tx_seq, 0, payload, sizeof(payload));
    rf_send_frame(&f);
}

static void send_time_sync_payload(uint8_t slot, const uint8_t *payload) {
    rf_frame_t f;
    rf_build_frame(&f, slot ? slot : 0x01, RF_MSG_TIME_SYNC, ++g_tx_seq, 0, payload, TIME_SYNC_PAYLOAD_LEN);
    rf_send_frame(&f);
    printf("[*] TIME_SYNC -> slot %d (cfg=%d flags=0x%02X)\n", slot ? slot : 1, payload[20], payload[19]);
    int idx = (slot >= 1 && slot <= MAX_PAIRED_REMOTES) ? slot : 0;
    s_time_sync_last_epoch[idx] = (uint32_t)time(NULL);
    memcpy(s_time_sync_last_payload[idx], payload, TIME_SYNC_PAYLOAD_LEN);
}

void rf_send_hub_time_sync_slot_if_due(uint8_t slot) {
    if (g_rf_fd < 0 || !g_has_paired_device) return;
    if (is_companion_slot(slot)) return;

    uint8_t payload[26] = {0};
    build_time_sync_payload(slot, payload);
    int idx = (slot >= 1 && slot <= MAX_PAIRED_REMOTES) ? slot : 0;
    uint32_t now = (uint32_t)time(NULL);
    bool due = s_time_sync_last_epoch[idx] == 0 ||
               now < s_time_sync_last_epoch[idx] ||
               now - s_time_sync_last_epoch[idx] >= TIME_SYNC_REFRESH_S ||
               /* bytes 4.. (timezone, flags, config version, Hub address); 0..3 is the time */
               memcmp(&payload[4], &s_time_sync_last_payload[idx][4], TIME_SYNC_PAYLOAD_LEN - 4) != 0;
    if (due) send_time_sync_payload(slot, payload);
}

static int icon_push_file_unlocked(int target_slot, const char *file_path, const char *id_str) {
    if (target_slot < 1 || target_slot > MAX_PAIRED_REMOTES) target_slot = 1;
    if (!id_str || !id_str[0] || !file_path || !file_path[0]) return -1;
    if (!rf_icon_id_valid(id_str)) {
        printf("[-] Icon push: id refused (only A-Z a-z 0-9 _ -, 1..%d characters)\n", RF_ICON_ID_MAX);
        return -1;
    }
    if (access(file_path, R_OK) != 0) {
        printf("[-] Icon push: file not found %s\n", file_path);
        return -1;
    }

    FILE *f = fopen(file_path, "rb");
    if (!f) return -1;
    fseek(f, 0, SEEK_END);
    long fsz = ftell(f);
    fseek(f, 0, SEEK_SET);

    if (fsz <= 0 || fsz > RF_ICON_MAX_BYTES) {
        fclose(f);
        printf("[-] Icon push: invalid file size %ld for %s\n", fsz, file_path);
        return -1;
    }

    uint8_t *img_buf = (uint8_t *)malloc((size_t)fsz);
    if (!img_buf) { fclose(f); return -1; }
    if (fread(img_buf, 1, (size_t)fsz, f) != (size_t)fsz) {
        free(img_buf);
        fclose(f);
        return -1;
    }
    fclose(f);

    uint16_t crc = rf_crc16(img_buf, (size_t)fsz);
    uint32_t tot_bytes = (uint32_t)fsz;
    uint16_t tot_chunks = (uint16_t)((tot_bytes + 21) / 22);

    printf("[*] Starting RF Custom Icon push to slot %d: %s (%u bytes, %u chunks, CRC16=0x%04X)\n",
           target_slot, id_str, tot_bytes, tot_chunks, crc);

    /* 1. RF_MSG_ICON_START */
    rf_frame_t frame;
    uint8_t start_payload[25] = {0};
    uint8_t type_code = 0;
    start_payload[0] = type_code;
    start_payload[1] = (uint8_t)(tot_bytes & 0xFF);
    start_payload[2] = (uint8_t)((tot_bytes >> 8) & 0xFF);
    start_payload[3] = (uint8_t)(tot_chunks & 0xFF);
    start_payload[4] = (uint8_t)((tot_chunks >> 8) & 0xFF);
    strncpy((char *)&start_payload[5], id_str, 19);

    int ack_res = -1;
    for (int attempt = 1; attempt <= 3 && g_running; attempt++) {
        rf_build_frame(&frame, (uint8_t)target_slot, RF_MSG_ICON_START, ++g_tx_seq, RF_FLAG_ACK_REQ, start_payload, 25);
        ack_res = rf_send_frame_acked(&frame, 800);
        if (ack_res == 0) break;
        usleep(100000);
    }

    if (ack_res != 0) {
        free(img_buf);
        printf("[-] Remote in slot %d did not ACK ICON_START (sleeping?)\n", target_slot);
        return -1;
    }

    if (g_ack_status == RF_ICON_STATUS_ALREADY_EXISTS) {
        printf("[*] Remote in slot %d already has custom icon %s (skip stream)\n", target_slot, id_str);
        free(img_buf);
        return 0;
    }
    if (g_ack_status != RF_ICON_STATUS_OK) {
        printf("[-] Remote in slot %d refused ICON_START for %s (status=0x%02X)\n", target_slot, id_str, g_ack_status);
        free(img_buf);
        return -1;
    }

    /* 2. Stream chunks */
    uint16_t c_idx = 0;
    uint32_t sent = 0;
    while (c_idx < tot_chunks && g_running) {
        uint32_t rem = tot_bytes - sent;
        uint8_t chunk_len = (rem > 22) ? 22 : (uint8_t)rem;

        uint8_t chunk_payload[25] = {0};
        chunk_payload[0] = (uint8_t)(c_idx & 0xFF);
        chunk_payload[1] = (uint8_t)((c_idx >> 8) & 0xFF);
        chunk_payload[2] = chunk_len;
        memcpy(&chunk_payload[3], img_buf + sent, chunk_len);

        bool need_ack = ((c_idx + 1 == tot_chunks) || (c_idx % 4 == 0));
        uint8_t flags = need_ack ? RF_FLAG_ACK_REQ : 0;
        rf_build_frame(&frame, (uint8_t)target_slot, RF_MSG_ICON_CHUNK, ++g_tx_seq, flags, chunk_payload, (uint8_t)(3 + chunk_len));

        if (need_ack) {
            int retries = 0, ack_ok = -1;
            while (retries < 3) {
                if (rf_send_frame_acked(&frame, 800) == 0 && g_ack_status == 0x00) {
                    ack_ok = 0;
                    break;
                }
                retries++;
                usleep(25000);
            }
            if (ack_ok != 0) {
                free(img_buf);
                printf("[-] Icon chunk %u ACK timeout\n", c_idx);
                return -1;
            }
        } else {
            rf_send_frame(&frame);
        }

        sent += chunk_len;
        c_idx++;
        usleep(15000); /* 15 ms pace */
    }
    free(img_buf);

    /* 3. RF_MSG_ICON_END */
    uint8_t end_payload[25] = {0};
    end_payload[0] = (uint8_t)(crc & 0xFF);
    end_payload[1] = (uint8_t)((crc >> 8) & 0xFF);
    rf_build_frame(&frame, (uint8_t)target_slot, RF_MSG_ICON_END, ++g_tx_seq, RF_FLAG_ACK_REQ, end_payload, 2);

    if (rf_send_frame_acked(&frame, 2000) != 0 || g_ack_status != 0x00) {
        printf("[-] ICON_END verification failed on remote slot %d (status=0x%02X)\n", target_slot, g_ack_status);
        return -1;
    }

    printf("[+] RF Custom Icon %s transferred successfully to slot %d!\n", id_str, target_slot);
    return 0;
}

/* One icon transfer at a time: the remote keeps one icon receiver, and the config push and the
 * RF API both send icons. A transfer takes seconds; the next one waits on the lock. */
static pthread_mutex_t s_icon_tx_lock = PTHREAD_MUTEX_INITIALIZER;

int rf_push_custom_icon_file(int target_slot, const char *file_path, const char *id_str) {
    pthread_mutex_lock(&s_icon_tx_lock);
    int rc = icon_push_file_unlocked(target_slot, file_path, id_str);
    pthread_mutex_unlock(&s_icon_tx_lock);
    return rc;
}

int rf_push_custom_icon(int target_slot, const char *type_str, const char *id_str) {
    if (!type_str || !type_str[0]) type_str = "activity";
    if (!rf_icon_id_valid(type_str) || !rf_icon_id_valid(id_str)) {
        printf("[-] Icon push: type or id refused (only A-Z a-z 0-9 _ -, 1..%d characters)\n", RF_ICON_ID_MAX);
        return -1;
    }
    char file_path[256];
    snprintf(file_path, sizeof(file_path), "/data/harmony/custom_icons/%s_%s.png", type_str, id_str ? id_str : "");
    return rf_push_custom_icon_file(target_slot, file_path, id_str);
}

void *activity_sync_worker(void *arg) {
    (void)arg;
    char last_act[32] = "";

    /* Wait for pairing response from CC2544 */
    for (int i = 0; i < 20 && g_running && !g_has_paired_device; i++) {
        usleep(100000);
    }

    /* Seed last_act on startup to prevent unsolicited TX into empty air */
    get_current_activity(last_act, sizeof(last_act));
    char started[32] = ""; /* target of the switch the remotes were told about */

    while (g_running) {
        if (!is_ota_busy()) {
            char target[32] = "";
            if (is_activity_transitioning()) {
                /* The target file follows the state file: no notice until it is there */
                if (get_activity_target(target, sizeof(target)) && strcmp(target, started) != 0) {
                    snprintf(started, sizeof(started), "%s", target);
                    printf("[*] RF activity switch starting: target=%s\n", target);
                    rf_send_hub_activity_sync_state(target, ++g_tx_seq, RF_ACT_SYNC_STARTING);
                }
            } else {
                char cur_act[32] = "-1";
                get_current_activity(cur_act, sizeof(cur_act));
                /* Also after a switch that ended on the same activity: it closes the remotes'
                   switch screen */
                if (started[0] || strcmp(cur_act, last_act) != 0) {
                    started[0] = '\0';
                    snprintf(last_act, sizeof(last_act), "%s", cur_act);
                    rf_send_hub_activity_sync_state(cur_act, ++g_tx_seq, RF_ACT_SYNC_COMPLETE);
                }
            }
            rf_sleep_poll(); /* the sleep timer icon on the remotes */
            rf_receiver_poll(); /* the volume and sound mode on the remotes */
        }
        usleep(200000);
    }
    return NULL;
}
