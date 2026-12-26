#define _GNU_SOURCE
#include "rf_state.h"
#include "rf_spi.h"
#include "rf_keymap.h"
#include "rf_ota.h"
#include "rf_sync.h"
#include "rf_pairing.h"
#include "rf_api.h"
#include "rf_config_push.h"
#include "rf_help.h"
#include "rf_sleep.h"
#include "rf_cmdstate.h"
#include "rf_ha.h"
#include "rf_fix.h"
#include "rf_pending.h"
#include "rf_push_queue.h"
#include "rf_ir_push.h"
#include "rf_blob.h"
#include "rf_plugin.h"
#include "atomic_file.h"
#include "hub_log.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <signal.h>
#include <pthread.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <time.h>
#include "cJSON.h"

/* RF_MSG_DEVICE_CMD_INDEX payload: [0..3] device id, [4] command index, [5..24] name prefix.
   The index comes from the last config push; the name prefix guards against devices.json
   or screen_buttons having changed since then. */
static void enqueue_browsed_device_cmd(uint8_t slot, const uint8_t *payload, uint8_t flags) {
    const char *action = (flags & RF_DEV_CMD_FLAG_PRESS) ? "press"
                       : (flags & RF_DEV_CMD_FLAG_HOLD) ? "hold"
                       : (flags & RF_DEV_CMD_FLAG_RELEASE) ? "release"
                       : "tap";
    char dev_id[8] = {0};
    char prefix[22] = {0};
    memcpy(dev_id, payload, 4);
    int cmd_idx = payload[4];
    memcpy(prefix, &payload[5], 20);

    char matched_full_id[64] = {0};
    char matched_cmd_name[64] = {0};
    char matched_cmd_id[32] = {0};
    int found = 0;

    rf_devices_cache_lock();
    cJSON *root = rf_get_devices_cache();
    if (root) {
        cJSON *devs_arr = cJSON_IsArray(root) ? root : cJSON_GetObjectItem(root, "devices");
        cJSON *dev = NULL;
        cJSON_ArrayForEach(dev, devs_arr) {
            cJSON *jid = cJSON_GetObjectItem(dev, "id");
            if (!jid || !cJSON_IsString(jid) || strncmp(jid->valuestring, dev_id, 7) != 0) continue;
            strncpy(matched_full_id, jid->valuestring, sizeof(matched_full_id) - 1);
            break;
        }
    }
    rf_devices_cache_unlock();

    if (matched_full_id[0]) {
        char sbtn_dev[64] = {0};
        char sbtn_cmd[64] = {0};
        char sbtn_cid[32] = {0};
        char sbtn_tr[16] = {0};
        char sbtn_plug[64] = {0};
        char sbtn_value[RF_VALUE_MAX] = {0};
        int sbtn_res = get_remote_device_screen_button_ref(slot, matched_full_id, cmd_idx, prefix,
                                                           sbtn_dev, sizeof(sbtn_dev), sbtn_cmd, sizeof(sbtn_cmd),
                                                           sbtn_cid, sizeof(sbtn_cid),
                                                           sbtn_tr, sizeof(sbtn_tr), sbtn_plug, sizeof(sbtn_plug),
                                                           sbtn_value, sizeof(sbtn_value));
        if (sbtn_res == 1) {
            strncpy(matched_full_id, sbtn_dev, sizeof(matched_full_id) - 1);
            strncpy(matched_cmd_name, sbtn_cmd, sizeof(matched_cmd_name) - 1);
            strncpy(matched_cmd_id, sbtn_cid, sizeof(matched_cmd_id) - 1);
            found = 1;
        } else if (sbtn_res < 0) {
            rf_devices_cache_lock();
            root = rf_get_devices_cache();
            if (root) {
                cJSON *devs_arr = cJSON_IsArray(root) ? root : cJSON_GetObjectItem(root, "devices");
                cJSON *dev = NULL;
                cJSON_ArrayForEach(dev, devs_arr) {
                    cJSON *jid = cJSON_GetObjectItem(dev, "id");
                    if (!jid || !cJSON_IsString(jid) || strcmp(jid->valuestring, matched_full_id) != 0) continue;
                    cJSON *cmds = cJSON_GetObjectItem(dev, "commands");
                    int c = 0;
                    const char *cmd_name = NULL;
                    const char *cmd_id = NULL;
                    cJSON *cmd = NULL;
                    cJSON_ArrayForEach(cmd, cmds) {
                        cJSON *jn = cJSON_IsString(cmd) ? cmd : cJSON_GetObjectItem(cmd, "name");
                        cJSON *jcid = cJSON_IsObject(cmd) ? cJSON_GetObjectItem(cmd, "id") : NULL;
                        const char *cid_s = (jcid && cJSON_IsString(jcid)) ? jcid->valuestring : NULL;
                        if (jn && cJSON_IsString(jn) && rf_device_cmd_matches_prefix(dev, cmd, prefix)) {
                            if (c == cmd_idx) { cmd_name = jn->valuestring; cmd_id = cid_s; break; }
                            if (!cmd_name) { cmd_name = jn->valuestring; cmd_id = cid_s; } /* index moved: first name match */
                        }
                        c++;
                    }
                    if (cmd_name) {
                        strncpy(matched_cmd_name, cmd_name, sizeof(matched_cmd_name) - 1);
                        if (cmd_id) strncpy(matched_cmd_id, cmd_id, sizeof(matched_cmd_id) - 1);
                        found = 1;
                    }
                    break;
                }
            }
            rf_devices_cache_unlock();
        }
        if (found) {
            RF_LOG(LOG_LEVEL_DEV, "[*] Device browser command: dev=%s idx=%d action=%s -> %s\n", matched_full_id, cmd_idx, action, matched_cmd_name);
            enqueue_remote_device_cmd_action(slot, matched_full_id, matched_cmd_name, matched_cmd_id,
                                             sbtn_res == 1 ? sbtn_tr : NULL, sbtn_res == 1 ? sbtn_plug : NULL,
                                             sbtn_res == 1 ? sbtn_value : NULL, action, cmd_idx);
        }
    }

    if (!found) {
        printf("[-] Device browser command not found: dev=%s idx=%d name=%s\n", dev_id, cmd_idx, prefix);
    }
}

static void handle_rf_frame_body(const rf_frame_t *f);

/* The key frames carry RF_FLAG_IR_SENT / RF_FLAG_IR_TOGGLE when the remote sent the IR code
 * itself: g_rf_key_ir_flags hands them to the key queue for this frame only */
void handle_rf_frame(const rf_frame_t *f) {
    uint8_t t = f->msg_type;
    g_rf_key_ir_flags = (t == RF_MSG_BUTTON_PRESS || t == RF_MSG_DEVICE_CMD_REQUEST || t == RF_MSG_DEVICE_CMD_INDEX)
                        ? (uint8_t)(f->flags & (RF_FLAG_IR_SENT | RF_FLAG_IR_TOGGLE)) : 0;
    handle_rf_frame_body(f);
    g_rf_key_ir_flags = 0;
}

static void handle_rf_frame_body(const rf_frame_t *f) {
    /* hub_rf keeps state for slots 1 to MAX_PAIRED_REMOTES; a frame from any other slot number
       is refused here, so it is never applied to the remote of another slot (its version,
       battery, keys, or an unpair notice that would unpair it) */
    uint8_t fslot = f->dev_slot & 0x0F;
    if (fslot > MAX_PAIRED_REMOTES) {
        static uint16_t s_logged; /* one line per slot */
        if (!(s_logged & (1u << fslot))) {
            s_logged |= (uint16_t)(1u << fslot);
            printf("[-] RF frame type 0x%02X from slot %u ignored: only slots 1 to %d hold a remote\n", f->msg_type, fslot, MAX_PAIRED_REMOTES);
        }
        return;
    }
    if (f->dev_slot >= 1 && f->dev_slot <= MAX_PAIRED_REMOTES) {
        if (!rf_slot_takes_frames(f->dev_slot)) return; /* released: no remote on its pipe (#935) */
        mark_remote_slot_active(f->dev_slot);
        rf_slot_saw_protocol_frame(f->dev_slot);
    }
    switch (f->msg_type) {
        case RF_MSG_ACK: {
            ota_note_chunk_ack(f->dev_slot, f->payload);
            push_note_stream_ack(f->dev_slot, f->payload);
            /* a stream ACK belongs to the streamed push only: its 4-bit index would complete
             * another thread's acked send to the same remote */
            if (f->payload[4] != RF_PUSH_STREAMED)
                rf_signal_ack_from(f->dev_slot, f->payload[0], f->payload[1], f->payload);
            break;
        }

        case RF_MSG_BUTTON_PRESS: {
            uint8_t slot = (f->dev_slot & 0x0F);
            if (slot < 1 || slot > MAX_PAIRED_REMOTES) slot = 1;
            uint16_t key_code = ((uint16_t)f->payload[0] << 8) | f->payload[1];
            uint8_t state = f->payload[2];
            char btn_name[18] = {0};
            memcpy(btn_name, &f->payload[3], 16);
            char dev_id[8] = {0};
            memcpy(dev_id, &f->payload[20], 5);

            const char *action = (state == 0x01) ? "press" : ((state == 0x02) ? "hold" : "release");
            const char *name = map_button_code(key_code >> 8, key_code & 0xFF);
            if (!name) name = btn_name[0] ? btn_name : "Unknown";

            RF_LOG(LOG_LEVEL_DEV, "[*] BUTTON_PRESS: slot=%d code=0x%04X state=%s name=%s dev=%s\n",
                   slot, key_code, action, name, dev_id[0] ? dev_id : "none");
            if (f->flags & RF_FLAG_ACK_REQ) {
                rf_frame_t ack;
                rf_build_ack(&ack, slot, f->seq, 0x00);
                rf_send_frame(&ack);
            }
            /* Counts the key frames that did not arrive (rf_proto.h RF_KEY_COUNTER_OFF);
             * suppress duplicate execution when the remote retries an unacknowledged key frame. */
            if (!rf_key_note_event_dedup(slot, f->payload[RF_KEY_COUNTER_OFF], key_code, state, name)) {
                enqueue_remote_button(slot, name, action, dev_id);
            }
            if (!is_ota_busy()) {
                rf_sleep_remote_heard(slot, 0);
                rf_cmdstate_remote_heard(slot, 0);
            }
            rf_ha_heard(slot); /* awake: the Home Assistant states it missed */

            static uint32_t s_last_sync_ms = 0;
            uint32_t now_ms = (uint32_t)get_monotonic_ms();
            if (!is_ota_busy() && !is_activity_transitioning() && (now_ms - s_last_sync_ms > 5000)) {
                s_last_sync_ms = now_ms;
                char cur[32] = "-1";
                get_current_activity(cur, sizeof(cur));
                rf_send_hub_activity_sync(cur);
            }
            break;
        }

        case RF_MSG_ACTIVITY_REQUEST: {
            char act_id[13] = {0};
            memcpy(act_id, f->payload, 12);
            uint8_t req_flags = f->payload[RF_ACT_REQ_FLAGS_OFF];
            int is_off = strcmp(act_id, "-1") == 0;
            int restart = (req_flags & RF_ACT_REQ_RESTART) != 0 && !is_off;
            int resend_off = (req_flags & RF_ACT_REQ_RESEND_OFF) != 0 && is_off;
            printf("[*] ACTIVITY_REQUEST: %s%s\n", act_id, restart ? " (restart)" : resend_off ? " (resend off)" : "");
            rf_ir_note_activity_slot(f->dev_slot & 0x0F); /* it plays the activity's IR steps */
            if (restart) enqueue_remote_activity_restart(act_id);
            else if (resend_off) enqueue_remote_power_off_resend();
            else enqueue_remote_activity(act_id);
            break;
        }

        case RF_MSG_DEVICE_CMD_INDEX: {
            uint8_t slot = (f->dev_slot & 0x0F);
            if (slot < 1 || slot > MAX_PAIRED_REMOTES) slot = 1;
            enqueue_browsed_device_cmd(slot, f->payload, f->flags);
            break;
        }

        case RF_MSG_HA_VALUE: {
            uint8_t slot = (f->dev_slot & 0x0F);
            if (slot < 1 || slot > MAX_PAIRED_REMOTES) break;
            uint8_t status = rf_ha_value(slot, f->payload);
            if (f->flags & RF_FLAG_ACK_REQ) {
                rf_frame_t ack;
                rf_build_ack(&ack, slot, f->seq, status);
                rf_send_frame(&ack);
            }
            break;
        }

        case RF_MSG_HELP_REQUEST:
            rf_help_request(f);
            break;

        case RF_MSG_HELP_ANSWER:
            rf_help_answer(f);
            break;

        case RF_MSG_SLEEP_REQUEST:
            rf_sleep_request(f);
            break;

        case RF_MSG_FIX_REQUEST:
            rf_fix_request(f);
            break;

        case RF_MSG_DEVICE_CMD_REQUEST: {
            uint8_t slot = (f->dev_slot & 0x0F);
            if (slot < 1 || slot > MAX_PAIRED_REMOTES) slot = 1;
            char act_or_dev[13] = {0};
            memcpy(act_or_dev, f->payload, 10);
            uint8_t btn_idx = f->payload[10];

            bool handled = false;
            if (is_slot_direct_mode(slot)) {
                cJSON *dmap = get_remote_direct_map(slot);
                if (dmap) {
                    const char *page_key = (strcmp(act_or_dev, "page2") == 0) ? "page2" : "page1";
                    cJSON *sbtns = cJSON_GetObjectItem(dmap, page_key);
                    if (sbtns && cJSON_IsArray(sbtns)) {
                        cJSON *item = cJSON_GetArrayItem(sbtns, btn_idx);
                        if (item && cJSON_IsObject(item)) {
                            cJSON *jdev = cJSON_GetObjectItem(item, "deviceId");
                            cJSON *jcmd = cJSON_GetObjectItem(item, "command");
                            cJSON *jcid = cJSON_GetObjectItem(item, "commandId");
                            cJSON *jtr = cJSON_GetObjectItem(item, "transport");
                            cJSON *jplug = cJSON_GetObjectItem(item, "plugin");
                            /* the button's fixed value (12.4), as JSON text */
                            cJSON *jval = cJSON_GetObjectItem(item, "value");
                            char *val_txt = (jval && (cJSON_IsNumber(jval) || cJSON_IsString(jval))) ? cJSON_PrintUnformatted(jval) : NULL;
                            if (val_txt && strlen(val_txt) >= RF_VALUE_MAX) {
                                free(val_txt);
                                val_txt = NULL;
                            }
                            if (jdev && jcmd && jdev->valuestring && jcmd->valuestring) {
                                RF_LOG(LOG_LEVEL_DEV, "[*] Direct Screen button dispatch: slot=%d page=%s idx=%d -> dev=%s cmd=%s\n",
                                       slot, page_key, btn_idx, jdev->valuestring, jcmd->valuestring);
                                enqueue_remote_device_cmd_slot(slot, jdev->valuestring, jcmd->valuestring,
                                                               (jcid && cJSON_IsString(jcid)) ? jcid->valuestring : NULL,
                                                               (jtr && cJSON_IsString(jtr)) ? jtr->valuestring : NULL,
                                                               (jplug && cJSON_IsString(jplug)) ? jplug->valuestring : NULL,
                                                               val_txt);
                                handled = true;
                            }
                            free(val_txt);
                        }
                    }
                    cJSON_Delete(dmap);
                }
            } else {
                char dev_str[64] = {0};
                char cmd_str[64] = {0};
                char cmd_id_str[32] = {0};
                char tr_str[16] = {0};
                char plug_str[64] = {0};
                char value_str[RF_VALUE_MAX] = {0};
                bool is_fav = (f->flags & 0x01) && (f->payload[23] & RF_CMD_FLAG_FAVORITE);
                uint8_t cflags = (f->flags & 0x01) ? f->payload[23] : 0;
                if ((f->flags & 0x01) && (cflags & (RF_CMD_FLAG_PRESS | RF_CMD_FLAG_HOLD | RF_CMD_FLAG_RELEASE))) {
                    const char *sact = (cflags & RF_CMD_FLAG_PRESS) ? "press"
                                     : (cflags & RF_CMD_FLAG_HOLD) ? "hold" : "release";
                    enqueue_remote_screen_button(slot, act_or_dev, btn_idx, is_fav ? 1 : 0, sact);
                    handled = true;
                } else if (is_fav ? rf_keymap_favorite_button_action(slot, act_or_dev, btn_idx)
                           : rf_keymap_screen_button_action(slot, act_or_dev, btn_idx)) {
                    handled = true;
                } else if (is_fav ? get_remote_favorite_button_ref(slot, act_or_dev, btn_idx, dev_str, sizeof(dev_str), cmd_str, sizeof(cmd_str), cmd_id_str, sizeof(cmd_id_str), tr_str, sizeof(tr_str), plug_str, sizeof(plug_str), value_str, sizeof(value_str))
                                  : get_remote_screen_button_ref(slot, act_or_dev, btn_idx, dev_str, sizeof(dev_str), cmd_str, sizeof(cmd_str), cmd_id_str, sizeof(cmd_id_str), tr_str, sizeof(tr_str), plug_str, sizeof(plug_str), value_str, sizeof(value_str))) {
                    RF_LOG(LOG_LEVEL_DEV, "[*] %s dispatch: act=%s idx=%d -> dev=%s cmd=%s\n",
                           is_fav ? "Favorite" : "Screen button", act_or_dev, btn_idx, dev_str, cmd_str);
                    enqueue_remote_device_cmd_slot(slot, dev_str, cmd_str, cmd_id_str, tr_str, plug_str, value_str);
                    handled = true;
                }
            }

            if (!handled && (f->flags & 0x01)) {
                /* A screen button frame (the remote sets bit 0 of the flags): [0..9] activity id,
                 * [10] button index, [11..22] label. Not in the remote's map (the config changed
                 * since the last push): nothing to send. */
                char label[13] = {0};
                memcpy(label, &f->payload[11], 12);
                printf("[-] Screen button not found: slot=%d act=%s idx=%d label=%s\n", slot, act_or_dev, btn_idx, label);
            } else if (!handled) {
                /* A direct device command: [0..3] device id, [4..24] command name */
                char dev_id[5] = {0};
                char cmd[22] = {0};
                memcpy(dev_id, f->payload, 4);
                memcpy(cmd, &f->payload[4], sizeof(f->payload) - 4);
                RF_LOG(LOG_LEVEL_DEV, "[*] DEVICE_CMD direct: dev=%s cmd=%s\n", dev_id, cmd);
                enqueue_remote_device_cmd_slot(slot, dev_id, cmd, NULL, NULL, NULL, NULL);
            }
            break;
        }

        case RF_MSG_SYNC_REQUEST: {
            if (is_ota_busy()) {
                printf("[*] RF OTA active - suppressing SYNC_REQUEST response\n");
                break;
            }
            uint8_t req_type = f->payload[0];
            uint8_t slot = f->dev_slot ? f->dev_slot : (g_remote_slot ? g_remote_slot : 0x01);
            RF_LOG(LOG_LEVEL_DEBUG, "[*] SYNC_REQUEST: type=%d seq=%d slot=%d\n", req_type, f->seq, slot);

            rf_send_hub_activity_query_reply(f->seq, slot);
            rf_sleep_remote_heard(slot, 0);
            rf_cmdstate_remote_heard(slot, 0);
            rf_ha_heard(slot & 0x0F); /* awake: the Home Assistant states it missed */

            if (req_type == 0x02) {
                rf_sync_cache_invalidate();
                rf_keymap_invalidate_map(0);
                usleep(50000);
                pthread_t push_th;
                if (rf_create_thread(&push_th, 128 * 1024, config_push_worker, NULL) == 0) pthread_detach(push_th);
                else printf("[-] Config push not started (the remote asks again)\n");
            } else {
                usleep(10000);
                rf_send_hub_time_sync_slot_if_due(slot);
            }
            break;
        }

        case RF_MSG_BATTERY_STATUS: {
            uint8_t slot = f->dev_slot & 0x0F;
            if (slot < 1 || slot > MAX_PAIRED_REMOTES) slot = 1;
            int idx = slot - 1;
            rf_battery_note_report(slot, f->payload[0], f->payload[1],
                                   (uint16_t)f->payload[2] | ((uint16_t)f->payload[3] << 8));
            RF_LOG(LOG_LEVEL_INFO, "[*] BATTERY_STATUS: Slot %d: %d%% (chg=%d, %umV)\n",
                   slot, g_remote_batteries[idx].percent, g_remote_batteries[idx].charging, g_remote_batteries[idx].voltage_mv);
            /* Kept in memory and in /tmp only (rf_battery_note_report): the remote reports every
             * few minutes; writing it to flash cost hundreds of writes a day. hub_daemon gets it
             * with the RF status push (rf_status event, MQTT). */
            if (!is_ota_busy()) {
                rf_frame_t ack;
                rf_build_ack(&ack, slot, f->seq, 0x00);
                rf_send_frame(&ack);
            }
            break;
        }

        case RF_MSG_REMOTE_CONFIG_BACKUP: {
            uint8_t slot = f->dev_slot & 0x0F;
            if (slot < 1 || slot > MAX_PAIRED_REMOTES) slot = 1;
            printf("[*] REMOTE_CONFIG_BACKUP: Slot %d\n", slot);
            save_remote_config_backup(slot, f->payload);
            if (!is_ota_busy()) {
                rf_frame_t ack;
                rf_build_ack(&ack, slot, f->seq, 0x00);
                rf_send_frame(&ack);
            }
            break;
        }

        case RF_MSG_VERSION_REPORT: {
            uint8_t slot = f->dev_slot & 0x0F;
            if (slot < 1 || slot > MAX_PAIRED_REMOTES) slot = 1;
            uint8_t maj = f->payload[0];
            uint8_t min = f->payload[1];
            uint8_t pat = f->payload[2];
            uint8_t cfg_ver = f->payload[3];
            /* [5] and [7]: 0 from older remotes ([6] is the C library, not a capability) */
            uint32_t caps = (uint32_t)f->payload[4] | ((uint32_t)f->payload[5] << 8) | ((uint32_t)f->payload[7] << 16);
            uint8_t caps9 = f->payload[9]; /* [9]: RF_CAP9_*, 0 from older remotes */
            int idx = slot - 1;
            char new_ver[sizeof(g_remote_versions[idx].sw_version)];
            snprintf(new_ver, sizeof(new_ver), "%u.%u.%u", maj, min, pat);
            /* The file is read back at start; the remote reports every 24 h and on every link,
             * so rewrite it only when something in it changed */
            bool ver_changed = strcmp(g_remote_versions[idx].sw_version, new_ver) != 0 ||
                               g_remote_versions[idx].config_version != cfg_ver ||
                               g_remote_versions[idx].caps != caps ||
                               g_remote_versions[idx].caps9 != caps9;
            /* The push depends on the caps (Warmup steps, Help keys) and on some bits of the second byte: a remote whose caps changed
               (an update, or init.sh falling back to remote_ui.bak) keeps a list built for the old
               ones. A new config version makes it ask for the push. Not for a remote not heard
               before: its pairing pushes anyway. */
            bool caps_changed = (g_remote_versions[idx].caps != caps ||
                                 ((g_remote_versions[idx].caps9 ^ caps9) &
                                  (RF_CAP9_DEVICE_ICONS | RF_CAP9_HA_LIGHT_COLOR | RF_CAP9_HA_OWN_ORDER |
                                   RF_CAP9_HA_CLIMATE))) &&
                                strcmp(g_remote_versions[idx].sw_version, "unknown") != 0;
            snprintf(g_remote_versions[idx].sw_version, sizeof(g_remote_versions[idx].sw_version), "%s", new_ver);
            /* the version the last RF update sent counts while the report matches its first three
             * fields; another report means the remote was changed (USB): it goes */
            if (g_remote_versions[idx].ota_sent[0] && strcmp(rf_state_remote_version_full(slot), g_remote_versions[idx].ota_sent) != 0) {
                g_remote_versions[idx].ota_sent[0] = '\0';
                ver_changed = true;
            }
            g_remote_versions[idx].config_version = cfg_ver;
            g_remote_versions[idx].caps = caps;
            g_remote_versions[idx].caps9 = caps9;
            g_remote_versions[idx].libc = f->payload[6]; /* RF_LIBC_ID; 0 from older remotes */
            /* remote plugins: [10] app API, [11] theme API; 0 from older and stock-kernel remotes
             * (the frame is zero-filled) */
            g_remote_versions[idx].plugin_api = f->payload[10];
            g_remote_versions[idx].theme_api = f->payload[11];
            g_remote_versions[idx].last_report_ms = get_monotonic_ms();

            char vpath[64];
            snprintf(vpath, sizeof(vpath), "/data/harmony/remote_slot%d_version.json", slot);
            if (ver_changed || access(vpath, F_OK) != 0) rf_state_save_version_file(slot);
            printf("[*] VERSION_REPORT: Slot %d -> SW v%s, Config v%d, caps 0x%06X, caps9 0x%02X, libc %u\n", slot,
                   g_remote_versions[idx].sw_version, cfg_ver, (unsigned)caps, caps9, g_remote_versions[idx].libc);
            if (!is_ota_busy()) rf_sleep_remote_heard(slot, 1);
            /* also while another remote is updated: it draws nothing now, and the hold sends after that */
            rf_cmdstate_remote_heard(slot, 1);
            if (caps_changed && cfg_ver == g_config_version) {
                printf("[*] Slot %d capabilities changed: new config version for a push\n", slot);
                rf_config_version_bump();
            }
            rf_key_note_restart_hint(slot); /* sent when remote_ui starts: its key counter may begin at 1 again */
            rf_frame_t ack;
            rf_build_ack(&ack, slot, f->seq, 0x00);
            rf_send_frame(&ack);
            /* remote_ui started: it lost the bridge's and the devices' states (5.3) */
            rf_ha_slot_started(slot, cfg_ver == g_config_version);
            /* a remote on the current config that sends IR: its IR config checked once after a
             * hub_rf restart (rf_ir_push.h; a thread of its own) */
            if (!caps_changed && cfg_ver == g_config_version) rf_ir_note_version_report(slot, cfg_ver);

            uint8_t uflags = rf_check_update_flags(slot);
            if (uflags) {
                usleep(25000);
                rf_notify_update_available(slot);
            }
            break;
        }

        case RF_MSG_BLOB_START:
        case RF_MSG_BLOB_CHUNK:
        case RF_MSG_BLOB_END:
            /* a code learned on the remote (rf_blob.h, rf_ir_push.h) */
            rf_blob_handle_frame(f->dev_slot & 0x0F, f->msg_type, f->seq, f->flags, f->payload);
            break;

        case RF_MSG_PLUGIN_CTRL:
            /* remote plugins: the list, an app's state (rf_plugin.c) */
            rf_plugin_note_ctrl(f->dev_slot & 0x0F, f);
            break;

        case RF_MSG_PLUGIN_DATA:
            /* a gateway message from an app, in fragments (rf_plugin.c) */
            rf_plugin_note_data(f->dev_slot & 0x0F, f);
            break;

        case RF_MSG_UNIT_ID: {
            /* The remote's factory unit id and skin id (rf_proto.h), applied by rf_state.c */
            uint8_t slot = f->dev_slot & 0x0F;
            if (slot < 1 || slot > MAX_PAIRED_REMOTES) slot = 1;
            if (rf_slot_apply_unit_id(slot, f->payload)) rf_state_save_version_file(slot);
            rf_key_note_restart_hint(slot); /* follows every version report, which may have been lost */
            if (get_monotonic_ms() - g_remote_versions[slot - 1].last_report_ms > 5000) {
                rf_ha_states_lost(slot); /* it was: remote_ui may have started */
                rf_ha_heard(slot);
                rf_cmdstate_remote_heard(slot, 1);
            }
            rf_frame_t ack;
            rf_build_ack(&ack, slot, f->seq, 0x00);
            rf_send_frame(&ack);
            break;
        }

        case RF_MSG_OTA_REQUEST: {
            uint8_t slot = f->dev_slot & 0x0F;
            if (slot < 1 || slot > MAX_PAIRED_REMOTES) slot = g_remote_slot ? g_remote_slot : 1;
            printf("[*] Remote in slot %d requested RF OTA pull\n", slot);
            pthread_mutex_lock(&g_ota_lock);
            if (!g_rf_ota.in_progress && g_rf_ota.status_code != 3) {
                g_rf_ota.in_progress = false;
                g_rf_ota.target_slot = slot;
                g_rf_ota.status_code = 3;
                snprintf(g_rf_ota.error_msg, sizeof(g_rf_ota.error_msg), "Preparing OTA update...");
                pthread_t ota_th;
                if (rf_create_thread(&ota_th, 64 * 1024, rf_ota_sender_worker, (void *)(uintptr_t)slot) == 0) {
                    pthread_detach(ota_th);
                    rf_frame_t ack;
                    rf_build_ack(&ack, slot, f->seq, 0x00);
                    rf_send_frame(&ack);
                } else {
                    g_rf_ota.status_code = -1;
                    rf_frame_t ack;
                    rf_build_ack(&ack, slot, f->seq, 0x01);
                    rf_send_frame(&ack);
                }
            } else {
                rf_frame_t ack;
                rf_build_ack(&ack, slot, f->seq, 0x02); /* Busy */
                rf_send_frame(&ack);
            }
            pthread_mutex_unlock(&g_ota_lock);
            break;
        }

        case RF_MSG_UNPAIR_NOTIFY: {
            uint8_t slot = f->dev_slot & 0x0F;
            if (slot < 1 || slot > MAX_PAIRED_REMOTES) slot = 1;
            RF_LOG(LOG_LEVEL_INFO, "[*] UNPAIR_NOTIFY received from Remote Slot %d\n", slot);
            /* The ACK first: once the slot is removed from the CC2544 it cannot reach the remote */
            rf_frame_t ack;
            rf_build_ack(&ack, slot, f->seq, 0x00);
            rf_send_frame(&ack);
            usleep(30000);
            uint8_t unpair[7] = {0x10, 0xFF, 0x80, 0xB2, 0x03, rf_slot_to_pipe(slot), 0x00};
            rf_slot_map_note_table(rf_slot_to_pipe(slot), false); /* a pairing on this pipe is then a new one */
            rf_write_cmd(unpair, sizeof(unpair));
            rf_slot_release(slot); /* the same cleanup as an unpair from the Hub */
            break;
        }

        case RF_MSG_PING: {
            rf_frame_t ack;
            rf_build_ack(&ack, f->dev_slot ? f->dev_slot : (g_remote_slot ? g_remote_slot : 0x01), f->seq, 0x00);
            rf_send_frame(&ack);
            break;
        }

        default:
            RF_LOG(LOG_LEVEL_DEBUG, "[*] RF unknown type 0x%02X\n", f->msg_type);
            break;
    }
}

/* A restart was asked for (POST /api/rf/restart) and nothing runs that it would cut short */
bool rf_restart_due(void) {
    return g_restart_requested && !rf_config_push_active() && !is_ota_busy() && g_rf_ota.status_code != 3 &&
           !g_pairing_mode;
}

/* A transfer the remotes wait for: the reported states wait for its end (rf_cmdstate.h) */
static bool cmdstate_hold(void) {
    return rf_config_push_active() || is_ota_busy() || rf_plugin_busy() || rf_blob_busy();
}

/* What rf_cmdstate.c takes from the rest of hub_rf; a function of its own for the tests, which run no main() */
void hub_rf_wire_cmdstate(void) {
    g_rf_slot_forget_hook = rf_cmdstate_forget;
    rf_cmdstate_set_hold(cmdstate_hold);
}

static void sig_handler(int sig) {
    (void)sig;
    g_running = false;
}

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IONBF, 0);
    setvbuf(stderr, NULL, _IONBF, 0);

    /* Enforce single instance across the entire OS to protect AR9330 SPI arbiter */
    int lock_fd = open("/var/run/hub_rf.lock", O_CREAT | O_RDWR, 0644);
    /* close-on-exec: a helper still running after hub_rf died kept the lock, and the next hub_rf
     * refused to start */
    if (lock_fd >= 0) fcntl(lock_fd, F_SETFD, FD_CLOEXEC);
    if (lock_fd >= 0) {
        if (flock(lock_fd, LOCK_EX | LOCK_NB) < 0) {
            if (errno == EWOULDBLOCK || errno == EAGAIN) {
                fprintf(stderr, "[-] FATAL: Another hub_rf instance is already running! Exiting immediately to protect SPI arbiter.\n");
                // cppcheck-suppress resourceLeak ; the process ends here
                return 1;
            }
            fprintf(stderr, "[-] Warning: flock failed: %s (ignoring non-contention error)\n", strerror(errno));
        }
    }

    signal(SIGINT, sig_handler);
    signal(SIGTERM, sig_handler);
    signal(SIGPIPE, SIG_IGN);

    /* Load log level from persistent config */
    g_log_level = hub_log_read_saved_level();
    g_debug_logging = (g_log_level >= LOG_LEVEL_DEBUG);

    printf("[+] Starting Harmony Hub RF Daemon (hub_rf)...\n");

    /* The key layers are in memory only: every one is off now, also for hub_btstack. Before the
     * chip is opened: a hub_rf that died with a layer on and cannot come back (the exit below)
     * must not leave that layer in the file, where no toggle could turn it off. */
    rf_keymap_layer_file_init();

    /* Open SPI driver */
    if (rf_spi_open() < 0) {
        int open_err = errno;
        /* Busy (another process holds it), missing (driver not loaded) or no file can be
         * opened: exit, the supervisor restarts hub_rf */
        fprintf(stderr, "[-] Fatal: cannot open %s: %s\n", rf_spi_dev(), strerror(open_err));
        // cppcheck-suppress resourceLeak ; the process ends here
        return 1;
    }
    printf("[+] Opened %s (fd=%d)\n", rf_spi_dev(), g_rf_fd);

    FILE *vf = fopen("/data/harmony/config_version", "r");
    if (vf) {
        int v = 1;
        if (fscanf(vf, "%d", &v) == 1 && v > 0) g_config_version = (uint8_t)v;
        fclose(vf);
    } else {
        g_config_version = 1;
        if (atomic_file_write_str("/data/harmony/config_version", "1\n") != 0) {
            fprintf(stderr, "[-] Could not save /data/harmony/config_version\n");
        }
    }
    printf("[+] Hub RF config version: %d\n", g_config_version);

    /* Files of builds before the elite -> remote rename: per-slot version and config, and an
     * update image staged under the old names (an older deploy tool or update.sh) */
    rf_migrate_legacy_names();

    /* The old Physical Button Nav switch of the remote settings becomes navigation keys per
     * activity in the remote map; a new config version gives the remotes the keys */
    rf_nav_migrate_at_start();
    rf_pending_start();

    /* Load last known remote software and config versions (and unit id) from disk */
    for (int slot = 1; slot <= MAX_PAIRED_REMOTES; slot++) {
        rf_state_load_version_file(slot);

        /* The battery state is no longer kept on flash: remove a file left by older builds */
        char bpath[64];
        snprintf(bpath, sizeof(bpath), "/data/harmony/elite_slot%d_battery.json", slot);
        unlink(bpath);
    }
    /* The last battery per slot from before a hub_rf restart (RAM only) */
    rf_battery_restore();

    /* 1. Initialize CC2544 message engine */
    uint8_t pkt_init[7] = {0x10, 0xFF, 0x80, 0x00, 0x00, 0x01, 0x00};
    rf_write_cmd(pkt_init, sizeof(pkt_init));
    usleep(50000);

    /* Close pairing lock to force normal operation with already-paired devices */
    uint8_t pkt_close_lock[7] = {0x10, 0xFF, 0x80, 0xB2, 0x02, 0x00, 0x00};
    rf_write_cmd(pkt_close_lock, sizeof(pkt_close_lock));
    usleep(50000);

    /* Set CC2544 active power mode */
    uint8_t pkt_power[7] = {0x20, 0x20, 0x00, 0x00, 0x00, 0x00, 0x00};
    rf_write_cmd(pkt_power, sizeof(pkt_power));
    usleep(50000);

    /* Before the first frame is read: it names a pipe, and without the table another slot takes it */
    rf_slot_map_load();

    pthread_t rx_th;
    if (rf_create_thread(&rx_th, 64 * 1024, rx_worker, NULL) != 0) {
        perror("pthread_create rx_worker");
        rf_spi_close();
        return 1;
    }

    rf_keymap_on_long_press(rf_send_long_press_feedback);
    pthread_t disp_th;
    if (rf_create_thread(&disp_th, 64 * 1024, dispatch_worker, NULL) != 0) {
        perror("pthread_create dispatch_worker");
        rf_spi_close();
        return 1;
    }

    /* before the threads that send and forget them */
    hub_rf_wire_cmdstate();

    pthread_t sync_th;
    if (rf_create_thread(&sync_th, 64 * 1024, activity_sync_worker, NULL) != 0) {
        perror("pthread_create activity_sync_worker");
        rf_spi_close();
        return 1;
    }

    /* Query initial state */
    rf_query_fw_version();
    usleep(50000);

    g_rf_push_starter = rf_request_config_push; /* a pipe moved to a chosen slot pushes again */
    g_rf_pending_settle = rf_pending_settle;
    query_paired_devices();

    /* Start local REST API thread and Hub button listener */
    pthread_t api_th;
    rf_api_set_ir_play(rf_ir_play_api); /* POST /api/rf/ir-play (rf_ir_push.h) */
    if (rf_create_thread(&api_th, 64 * 1024, api_server_worker, NULL) != 0) {
        perror("pthread_create api_server_worker");
    } else {
        printf("[+] RF API listening on http://127.0.0.1:%d/api/rf/...\n", RF_API_PORT);
    }

    pthread_t btn_th;
    if (rf_create_thread(&btn_th, 64 * 1024, hub_button_worker, NULL) != 0) {
        perror("pthread_create hub_button_worker");
    }

    hub_led_restore();

    /* Optional CLI flags */
    if (argc > 1) {
        if (strcmp(argv[1], "--pair") == 0) {
            int slot = (argc > 2) ? atoi(argv[2]) : 0;
            start_pairing_mode(slot);
        }
        else if (strcmp(argv[1], "--unpair") == 0) {
            int slot = (argc > 2) ? atoi(argv[2]) : 0;
            unpair_device(slot);
        }
    }

    printf("[+] hub_rf ready and operational.\n");
    rf_ha_start(); /* the Home Assistant states: hub_daemon told them before hub_rf was up */

    /* Main loop: once a second, push the RF status to hub_daemon when it changed (battery,
     * charging, link state, pairing, model, version, config sync, OTA state). The daemon turns
     * it into an rf_status event; the link counters and the battery voltage are not changes. */
    char *last_key = NULL;
    int push_failing = 0;
    int fw_retries = 0;
    bool restarting = false;
    while (g_running) {
        sleep(1);
        if (g_fw_version == 0 && fw_retries < 5) {
            rf_query_fw_version();
            fw_retries++;
        } else if (g_radio_silent == g_radio_heard) {
            /* seen after a short power cut: /dev/rfspi opens and takes writes, but nothing comes */
            g_radio_silent = !g_radio_heard;
            printf(g_radio_silent ? "[-] The CC2544 radio does not answer: no remote can reach the Hub. "
                                    "Unplug the Hub for a minute (a restart does not help)\n"
                                  : "[+] The CC2544 radio answers now\n");
        }
        if (rf_restart_due()) {
            /* the same way out as SIGTERM: /dev/rfspi is closed below, init.sh starts hub_rf again */
            printf("[*] hub_rf restarts to read the restored slot table\n");
            restarting = true;
            g_running = false;
            break;
        }
        rf_config_push_retry_skipped();
        rf_ha_tick();
        rf_battery_fix_times(); /* a report from before the clock was set gets its reported_at */
        char key[RF_STATUS_JSON_MAX];
        if (rf_build_status_json(key, sizeof(key), RF_STATUS_STABLE_ONLY) < 0) continue;
        if (last_key && strcmp(last_key, key) == 0) continue;
        char body[RF_STATUS_JSON_MAX];
        int blen = rf_build_status_json(body, sizeof(body), 0);
        if (blen <= 0) continue;
        char resp[128];
        int st = http_request_local(DAEMON_PORT, "POST", "/api/rf/status-changed", body, resp, sizeof(resp), 400);
        if (st != 200) {
            /* Not delivered: keep last_key so the next second tries again, and say so once per
             * streak (the daemon may be restarting) */
            if (!push_failing) {
                printf("[-] RF status push to hub_daemon failed (%s %d, %d bytes): %.80s\n",
                       st < 0 ? "no answer," : "HTTP", st, blen, st < 0 ? "" : resp);
            }
            push_failing = 1;
            continue;
        }
        if (push_failing) printf("[+] RF status push to hub_daemon works again\n");
        push_failing = 0;
        free(last_key);
        last_key = strdup(key);
    }
    free(last_key);

    /* The process must end now, also when a thread is stuck: the receive thread sits in the
     * CC2544 driver's read(), and exit() runs libc's clean-up, which takes stdio locks a stuck
     * thread may hold (a lock that is never released blocks it for good). SIGALRM has
     * no handler here (no thread blocks it, uClibc's sleep() and usleep() use nanosleep), so the
     * kernel ends the whole process after 5 s, also when this thread is stuck in rf_spi_close();
     * only a thread asleep uninterruptibly in a driver could delay it. init.sh starts hub_rf
     * again either way; after SIGTERM, init.sh stop sends SIGKILL 3 s later anyway. */
    alarm(5);
    printf("[+] Shutting down hub_rf...\n");
    /* no layer is kept from here on: hub_btstack's Bluetooth remote uses the activity's keys */
    rf_keymap_layer_file_remove();
    rf_spi_close();
    /* The close is what can hang; the state move below only writes files. Those writes can take
     * seconds on the Hub's flash (JFFS2 garbage collection) but they finish, and a SIGALRM in the
     * middle would leave the slots half moved (two remotes swapping slots: one slot with the
     * other's files, the other never rewritten). So the move gets its own 5 s, counted from the
     * end of the close (alarm() replaces the pending alarm), and the way out stays bounded:
     * at most 5 s for the close, then 5 s for the move and exit(). */
    alarm(5);
    /* after the close: no frame is handled under the old table any more */
    if (restarting) rf_slot_map_follow_file();
    return g_rf_read_failed ? 1 : 0;
}
