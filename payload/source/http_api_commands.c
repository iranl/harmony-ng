#define _GNU_SOURCE
#include <ctype.h>
#include "bt_script.h"
#include "net_device.h"
#include "ha_bridge.h"
#include "ha_catalog.h"
#include "ha_command.h"
#include "http_api_commands.h"
#include "http_util.h"
#include "config_store.h"
#include "config_sanitize.h"
#include "ble_adv_payload.h"
#include "plugin_mgr.h"
#include "cmd_range.h"
#include "cmd_ir_alt.h"
#include "cmd_icon.h"
#include "cJSON.h"
#include "json_number.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <strings.h>

/* port or repeats of a saved command: a JSON number, or the numeric text of a form post (both
 * web UIs post this dialog as a form, where every value is text). -1 when absent or not a whole
 * number 0..1000 */
static int cmd_int_field(const cJSON *j) {
    if (cJSON_IsNumber(j)) {
        int v = json_number_int(j, -1, 1001, -1);
        return v > 1000 ? -1 : v;
    }
    if (cJSON_IsString(j) && j->valuestring && j->valuestring[0]) {
        char *end = NULL;
        long v = strtol(j->valuestring, &end, 10);
        if (end && *end == '\0' && v >= 0 && v <= 1000) return (int)v;
    }
    return -1;
}

/* Sets a command's repeats and IR port from a save. repeats: 1..20 (the sender's range), absent
 * keeps the stored value, a new command gets 3. port: 1..0x7f is the command's own port mask, used
 * instead of the device's controlPort; 0 is "Default (Device Setting)" and removes it; absent
 * keeps the stored one. */
static void cmd_set_ir_fields(cJSON *cmd, const cJSON *j_rep, const cJSON *j_port, int is_new) {
    int rep = cmd_int_field(j_rep);
    if (rep > 20) rep = 20;
    if (rep < 1 && (is_new || !cJSON_GetObjectItemCaseSensitive(cmd, "repeats"))) rep = 3;
    if (rep >= 1) {
        cJSON_DeleteItemFromObjectCaseSensitive(cmd, "repeats");
        cJSON_AddNumberToObject(cmd, "repeats", rep);
    }
    int port = cmd_int_field(j_port);
    if (port == 0) {
        cJSON_DeleteItemFromObjectCaseSensitive(cmd, "port");
    } else if (port >= 1 && port <= 0xff) { /* bit 0x80: "RF remote" (IR_PORT_REMOTE) */
        cJSON_DeleteItemFromObjectCaseSensitive(cmd, "port");
        cJSON_AddNumberToObject(cmd, "port", port);
    }
}

/* The request fields of an HTTP or TCP command (net_device.h); config_sanitize.c checks them
 * and sets the keyCode */
static void copy_net_cmd_fields(const cJSON *p, cJSON *cmd) {
    static const char *const keys[] = { "httpMethod", "httpPath", "httpBody", "httpContentType",
                                        "tcpPayload", "tcpFormat" };
    for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
        const cJSON *j = cJSON_GetObjectItemCaseSensitive(p, keys[i]);
        if (!cJSON_IsString(j)) continue;
        cJSON_DeleteItemFromObjectCaseSensitive(cmd, keys[i]);
        cJSON_AddStringToObject(cmd, keys[i], j->valuestring);
    }
    /* the command's own headers (an empty array removes them) */
    const cJSON *h = cJSON_GetObjectItemCaseSensitive(p, "httpHeaders");
    if (cJSON_IsArray(h)) {
        cJSON_DeleteItemFromObjectCaseSensitive(cmd, "httpHeaders");
        if (cJSON_GetArraySize(h) > 0) cJSON_AddItemToObject(cmd, "httpHeaders", cJSON_Duplicate(h, 1));
    }
}

/* An infrared code, as the IR path reads one: a Harmony code ("G:<protocol>:..." other than
 * G:MQTT and G:HID), learned raw timings ("F<carrier hex>" then P<hex> and S<hex> parts, nothing
 * else) or Pronto hex (6 or more words of 4 hex digits). "FADE_UP" or "CAFE mode" is none. */
static int code_is_ir(const char *raw) {
    if (strncmp(raw, "G:", 2) == 0) return strncmp(raw, "G:MQTT", 6) != 0 && strncasecmp(raw, "G:HID", 5) != 0;
    if (raw[0] == 'F' || raw[0] == 'f') {
        const char *p = raw + 1;
        int marks = 0, spaces = 0;
        if (!isxdigit((unsigned char)*p)) return 0;
        while (isxdigit((unsigned char)*p)) p++;
        while (*p) {
            char k = (char)toupper((unsigned char)*p++);
            if ((k != 'P' && k != 'S') || !isxdigit((unsigned char)*p)) return 0;
            while (isxdigit((unsigned char)*p)) p++;
            if (k == 'P') marks++;
            else spaces++;
        }
        return marks > 0 && spaces > 0;
    }
    int words = 0;
    for (const char *p = raw; *p;) {
        while (*p == ' ') p++;
        if (!*p) break;
        for (int i = 0; i < 4; i++, p++) {
            if (!isxdigit((unsigned char)*p)) return 0;
        }
        if (*p && *p != ' ') return 0;
        words++;
    }
    return words >= 6;
}

/* The DEV_TR_* a code plainly belongs to (0: cannot tell): a PLUGIN:, G:MQTT, Bluetooth (HID:,
 * G:HID, BT:SCRIPT:, PS3:), HTTP: or TCP: keyCode, or an infrared code */
static int code_transport(const char *raw) {
    if (strncasecmp(raw, "PLUGIN:", 7) == 0) return DEV_TR_PLUGIN;
    if (strncmp(raw, "G:MQTT", 6) == 0) return DEV_TR_MQTT;
    if (strncasecmp(raw, "HID:", 4) == 0 || strncasecmp(raw, "G:HID", 5) == 0 || strncmp(raw, "BT:SCRIPT:", 10) == 0 ||
        strncasecmp(raw, "PS3:", 4) == 0)
        return DEV_TR_BT;
    if (strncmp(raw, "HTTP:", 5) == 0) return DEV_TR_HTTP;
    if (strncmp(raw, "TCP:", 4) == 0) return DEV_TR_TCP;
    if (code_is_ir(raw)) return DEV_TR_IR;
    return 0;
}

/* The DEV_TR_* a command saved on a combined device goes over, -1 for a bad "transport":
 * - the request's "transport" when the device lists it, or when it is the stored command's own
 *   (a command kept while its transport is off the list, edited as it is); any other name, or one
 *   the device does not list, is refused (-1);
 * - without one, the stored command's transport, unless the code plainly belongs to another
 *   transport the device lists (a learned infrared code saved over a plugin command goes on IR);
 * - a new command without one: its code's transport when listed, else the device's first */
static int combined_cmd_transport(const cJSON *dev, const cJSON *req, const cJSON *stored, const char *raw) {
    if (device_command_is_macro(req)) return DEV_TR_MACRO;
    int mask = device_transports(dev, NULL);
    const cJSON *jst = stored ? cJSON_GetObjectItemCaseSensitive(stored, "transport") : NULL;
    int stored_tr = cJSON_IsString(jst) ? device_command_transport_bit(jst->valuestring) : 0;
    const cJSON *jt = cJSON_GetObjectItemCaseSensitive(req, "transport");
    if (jt && !cJSON_IsNull(jt) && !(cJSON_IsString(jt) && !jt->valuestring[0])) {
        int tr = cJSON_IsString(jt) ? device_command_transport_bit(jt->valuestring) : 0;
        if (tr && ((tr & mask) || tr == stored_tr)) return tr;
        return -1;
    }
    if (stored_tr == DEV_TR_MACRO) return DEV_TR_MACRO;
    int code_tr = code_transport(raw);
    if (stored_tr) return (code_tr && code_tr != stored_tr && (code_tr & mask)) ? code_tr : stored_tr;
    if (code_tr & mask) return code_tr;
    return device_command_transport(dev, NULL);
}

#define BAD_TRANSPORT_MSG "transport must be one the device lists (or the command's own): ir, bt, http, tcp, mqtt, plugin, ha or macro"

static void cmd_set_transport(cJSON *cmd, int tr) {
    cJSON_DeleteItemFromObjectCaseSensitive(cmd, "transport");
    if (tr) cJSON_AddStringToObject(cmd, "transport", device_transport_name(tr));
}

static void cmd_resolve_plugin(const cJSON *dev, const cJSON *req, const cJSON *stored, const char *raw,
                               char *out, size_t out_sz) {
    if (out && out_sz) out[0] = '\0';
    const char *rp = req ? cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(req, "plugin")) : NULL;
    if (rp && net_safe_plugin_id(rp)) {
        net_copy_id(rp, out, out_sz);
        return;
    }
    if (raw && net_parse_plugin_keycode(raw, out, out_sz)) return;
    /* the stored command's plugin field, else its PLUGIN:<id> code (as the sender reads it), else
     * the device's: a save without raw (a rename) kept a code-only command on its plugin */
    device_command_plugin_id(dev, stored, out, out_sz);
}

static void cmd_set_plugin(cJSON *cmd, int tr, const char *pid) {
    cJSON_DeleteItemFromObjectCaseSensitive(cmd, "plugin");
    if (tr == DEV_TR_PLUGIN && pid && pid[0] && net_safe_plugin_id(pid)) {
        cJSON_AddStringToObject(cmd, "plugin", pid);
    }
}

static cJSON *find_cmd_by_id(cJSON *cmds, const char *cmd_id) {
    if (!cmds || !cmd_id || !cmd_id[0]) return NULL;
    cJSON *ci = NULL;
    cJSON_ArrayForEach(ci, cmds) {
        const char *cid = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(ci, "id"));
        if (cid && strcmp(cid, cmd_id) == 0) return ci;
    }
    return NULL;
}

/* The request's "commandClass" (while its key is held) and "class" (what the activity machine may do
 * with it): stored, or removed with auto, null or "" */
static void cmd_set_command_class(cJSON *cmd, const cJSON *req) {
    const cJSON *jm = req ? cJSON_GetObjectItemCaseSensitive(req, "class") : NULL;
    if (jm) {
        const char *id = ha_command_class_id(cJSON_GetStringValue(jm));
        cJSON_DeleteItemFromObjectCaseSensitive(cmd, "class");
        if (id) cJSON_AddStringToObject(cmd, "class", id);
    }
    const cJSON *jc = req ? cJSON_GetObjectItemCaseSensitive(req, "commandClass") : NULL;
    if (!jc) return;
    if (cJSON_IsNull(jc)) {
        cJSON_DeleteItemFromObjectCaseSensitive(cmd, "commandClass");
        return;
    }
    const char *s = cJSON_IsString(jc) ? jc->valuestring : NULL;
    int cls = command_class_from_name(s);
    if (cls == HW_CMD_CLASS_AUTO) {
        cJSON_DeleteItemFromObjectCaseSensitive(cmd, "commandClass");
    } else if (cls == HW_CMD_CLASS_REPEATABLE || cls == HW_CMD_CLASS_FIRE_ONCE) {
        cJSON_DeleteItemFromObjectCaseSensitive(cmd, "commandClass");
        cJSON_AddStringToObject(cmd, "commandClass", command_class_name(cls));
    }
}

/* The refusal of a request's "commandClass" or "class", NULL when both are fine */
static const char *cmd_class_problem(const cJSON *req) {
    const cJSON *jc = cJSON_GetObjectItemCaseSensitive(req, "commandClass");
    if (jc && !cJSON_IsNull(jc) && (!cJSON_IsString(jc) || command_class_from_name(jc->valuestring) < 0))
        return "commandClass must be auto, repeatable or fire_once";
    const cJSON *jm = cJSON_GetObjectItemCaseSensitive(req, "class");
    if (jm && !cJSON_IsNull(jm) &&
        (!cJSON_IsString(jm) || (jm->valuestring[0] && !ha_command_class_id(jm->valuestring))))
        return "class must be power_on, power_off, power_toggle, input, wake, toggle, step or action, or null to remove it";
    return NULL;
}

static int cmd_matches_combined_slot(const cJSON *dev, const cJSON *ci, const char *name, int tr, const char *pid) {
    const char *cn = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(ci, "name"));
    if (!cn || !command_names_same(cn, name)) return 0;
    const cJSON *jct = cJSON_GetObjectItemCaseSensitive(ci, "transport");
    int ci_tr = cJSON_IsString(jct) ? device_command_transport_bit(jct->valuestring) : device_command_transport(dev, ci);
    if (tr && ci_tr != tr) return 0;
    if (tr == DEV_TR_PLUGIN && pid && pid[0]) {
        char cpid[64] = {0};
        if (device_command_plugin_id(dev, ci, cpid, sizeof(cpid)) && strcmp(cpid, pid) != 0) return 0;
    }
    return 1;
}

/* The one plugin command of that name (any plugin), else NULL: a save by name without a plugin in
 * the request or its code keeps that command on its plugin, as a save by commandId does */
static cJSON *cmd_one_plugin_cmd(const cJSON *dev, cJSON *cmds, const char *name) {
    cJSON *ci = NULL, *found = NULL;
    int count = 0;
    cJSON_ArrayForEach(ci, cmds) {
        if (cmd_matches_combined_slot(dev, ci, name, DEV_TR_PLUGIN, NULL)) {
            found = ci;
            count++;
        }
    }
    return count == 1 ? found : NULL;
}

int http_api_commands_handle(int client_fd, const char *method, const char *clean_path,
                             const char *query, const char *body, const char *req) {
    (void)query;
    (void)req;

    /* Route: POST /ir/command, POST /api/command-save, or POST /bt/command */
    if ((strcmp(clean_path, "/ir/command") == 0 || strcmp(clean_path, "/api/command-save") == 0 ||
         strcmp(clean_path, "/bt/command") == 0) && strcmp(method, "POST") == 0) {
        cJSON *p = parse_request_params(body);
        if (p && !cmd_range_request_ok(p)) {
            cJSON_Delete(p);
            send_json_error(client_fd, 400, "range must be [min, max] (integers, min <= max), or null / [] to remove it");
            close(client_fd);
            return 1;
        }
        /* a name the sanitizer cleans to nothing (only '<', '>' and control characters): the
         * command would be dropped at the save. command_names_same() is 0 for such a name. */
        const char *req_name = p ? cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(p, "name")) : NULL;
        if (req_name && req_name[0] && !command_names_same(req_name, req_name)) {
            cJSON_Delete(p);
            send_json_error(client_fd, 400, "name must have a character other than <, > and control characters");
            close(client_fd);
            return 1;
        }
        const char *cls_why = p ? cmd_class_problem(p) : NULL;
        if (cls_why) {
            cJSON_Delete(p);
            send_json_error(client_fd, 400, cls_why);
            close(client_fd);
            return 1;
        }
        if (p && !cmd_icon_request_ok(p)) {
            cJSON_Delete(p);
            send_json_error(client_fd, 400, "icon must be a valid icon name (1-63 chars: letters, digits, _, -, .), or null / \"\" to remove it");
            close(client_fd);
            return 1;
        }
        int success = 0;
        int save_failed = 0; /* the device was updated but devices.json could not be written */
        int bad_transport = 0; /* a "transport" the device does not list or does not know: 400 */
        int dup_name = 0; /* the saved command's slot holds another command (a rename onto its name): 400 */
        char dup_slot_name[128] = ""; /* that command's name */
        int ambiguous = 0; /* multiple commands match oldName without commandId/transport: 409 */
        int not_found = 0; /* commandId was given but not found: 404 */
        char saved_cmd_id[32] = {0};
        char ha_err[192] = ""; /* a Home Assistant rule broken (API.md 12.3): 400 */
        char macro_err[192] = ""; /* invalid macroSteps: 400 */
        if (p) {
            cJSON *j_dev = cJSON_GetObjectItemCaseSensitive(p, "deviceId");
            if (!j_dev) j_dev = cJSON_GetObjectItemCaseSensitive(p, "id");
            cJSON *j_cmd_id = cJSON_GetObjectItemCaseSensitive(p, "commandId");
            cJSON *j_name = cJSON_GetObjectItemCaseSensitive(p, "name");
            cJSON *j_old = cJSON_GetObjectItemCaseSensitive(p, "oldName");
            cJSON *j_raw = cJSON_GetObjectItemCaseSensitive(p, "raw");
            if (!j_raw) j_raw = cJSON_GetObjectItemCaseSensitive(p, "code");
            cJSON *j_script = cJSON_GetObjectItemCaseSensitive(p, "script");
            cJSON *j_rep = cJSON_GetObjectItemCaseSensitive(p, "repeats");
            cJSON *j_port = cJSON_GetObjectItemCaseSensitive(p, "port");

            const char *dev_id = j_dev ? (cJSON_IsString(j_dev) ? j_dev->valuestring : "") : "";
            char dev_buf[32] = {0};
            if (!dev_id[0] && j_dev && cJSON_IsNumber(j_dev)) {
                snprintf(dev_buf, sizeof(dev_buf), "%ld", (long)j_dev->valuedouble);
                dev_id = dev_buf;
            }
            const char *req_cmd_id = (j_cmd_id && cJSON_IsString(j_cmd_id)) ? j_cmd_id->valuestring : "";
            const char *name = (j_name && cJSON_IsString(j_name)) ? j_name->valuestring : "";
            const char *old_name = (j_old && cJSON_IsString(j_old)) ? j_old->valuestring : "";
            const char *raw_data = (j_raw && cJSON_IsString(j_raw)) ? j_raw->valuestring : "";
            char macro_buf[BT_SCRIPT_PREFIX_LEN + BT_SCRIPT_MAX_LEN + 1] = {0};
            int is_macro = 0;
            if (j_script && cJSON_IsString(j_script) && j_script->valuestring[0]) {
                /* a longer one is refused below, not cut */
                if (bt_script_check_save(j_script->valuestring, macro_err, sizeof(macro_err)) == 0)
                    snprintf(macro_buf, sizeof(macro_buf), "%s%s", BT_SCRIPT_PREFIX, j_script->valuestring);
                raw_data = macro_buf;
                is_macro = 1;
            } else if (strncmp(raw_data, BT_SCRIPT_PREFIX, BT_SCRIPT_PREFIX_LEN) == 0) {
                bt_script_check_save(raw_data + BT_SCRIPT_PREFIX_LEN, macro_err, sizeof(macro_err));
            }
            if (macro_err[0]) {
                cJSON_Delete(p);
                send_json_error(client_fd, 400, macro_err);
                close(client_fd);
                return 1;
            }

            if (dev_id[0] && name[0]) {
                if (config_store_lock_for_write() != 0) {
                    /* a Home Assistant catalog is being applied (API.md 12.1) */
                    cJSON_Delete(p);
                    send_json_error(client_fd, 409, CATALOG_APPLYING_MSG);
                    close(client_fd);
                    return 1;
                }
                cJSON *root = config_store_devices_copy();
                if (root) {
                    cJSON *devs = cJSON_GetObjectItemCaseSensitive(root, "devices");
                    if (devs && cJSON_IsArray(devs)) {
                        cJSON *dev_item = NULL;
                        cJSON *ha_old = NULL;
                        cJSON_ArrayForEach(dev_item, devs) {
                            cJSON *jid = cJSON_GetObjectItemCaseSensitive(dev_item, "id");
                            char d_id_str[32] = {0};
                            if (jid && cJSON_IsNumber(jid)) snprintf(d_id_str, sizeof(d_id_str), "%ld", (long)jid->valuedouble);
                            else if (jid && cJSON_IsString(jid)) strncpy(d_id_str, jid->valuestring, sizeof(d_id_str) - 1);
                            if (strcmp(d_id_str, dev_id) == 0) {
                                if (device_is_home_assistant(dev_item)) {
                                    snprintf(ha_err, sizeof(ha_err), "the commands of a Home Assistant device come from its catalog");
                                    break;
                                }
                                cJSON *cmds = cJSON_GetObjectItemCaseSensitive(dev_item, "commands");
                                if (!cmds) {
                                    cmds = cJSON_CreateArray();
                                    cJSON_AddItemToObject(dev_item, "commands", cmds);
                                }
                                /* a combined device matches names as its sender does (case
                                 * ignored, names as stored): "hdmi 2" saved next to "HDMI 2" is
                                 * that command, not a second one only the first of could be sent */
                                int combined_dev = device_is_combined(dev_item);
                                if (combined_dev) ha_old = cJSON_Duplicate(dev_item, 1);
                                cJSON *cmd_match = NULL;
                                cJSON *ci = NULL;
                                int cmd_tr = 0;
                                char target_pid[64] = {0};

                                if (req_cmd_id[0]) {
                                    cmd_match = find_cmd_by_id(cmds, req_cmd_id);
                                    if (!cmd_match) {
                                        not_found = 1;
                                        break;
                                    }
                                    if (combined_dev) {
                                        cmd_tr = combined_cmd_transport(dev_item, p, cmd_match, raw_data);
                                        if (cmd_tr < 0) {
                                            bad_transport = 1;
                                            break;
                                        }
                                    }
                                } else if (combined_dev) {
                                    const cJSON *j_tr = cJSON_GetObjectItemCaseSensitive(p, "transport");
                                    int tr_given = j_tr && !cJSON_IsNull(j_tr) && !(cJSON_IsString(j_tr) && !j_tr->valuestring[0]);
                                    const char *req_pid = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(p, "plugin"));
                                    if (old_name[0]) {
                                        int req_tr = tr_given ? (cJSON_IsString(j_tr) ? device_command_transport_bit(j_tr->valuestring) : -1) : 0;
                                        if (tr_given && req_tr <= 0) {
                                            bad_transport = 1;
                                            break;
                                        }
                                        int matches = 0;
                                        cJSON_ArrayForEach(ci, cmds) {
                                            if (cmd_matches_combined_slot(dev_item, ci, old_name, req_tr, req_pid)) {
                                                cmd_match = ci;
                                                matches++;
                                            }
                                        }
                                        if (matches > 1) {
                                            ambiguous = 1;
                                            break;
                                        }
                                        cmd_tr = combined_cmd_transport(dev_item, p, cmd_match, raw_data);
                                        if (cmd_tr < 0) {
                                            bad_transport = 1;
                                            break;
                                        }
                                    } else {
                                        int req_tr = tr_given ? (cJSON_IsString(j_tr) ? device_command_transport_bit(j_tr->valuestring) : -1) : 0;
                                        if (tr_given && req_tr <= 0) {
                                            bad_transport = 1;
                                            break;
                                        }
                                        if (req_tr == DEV_TR_PLUGIN)
                                            cmd_resolve_plugin(dev_item, p, cmd_one_plugin_cmd(dev_item, cmds, name), raw_data, target_pid, sizeof(target_pid));
                                        cJSON *stored_cand = NULL;
                                        int cand_count = 0;
                                        cJSON_ArrayForEach(ci, cmds) {
                                            if (cmd_matches_combined_slot(dev_item, ci, name, req_tr, target_pid)) {
                                                stored_cand = ci;
                                                cand_count++;
                                            }
                                        }
                                        cmd_tr = combined_cmd_transport(dev_item, p, cand_count == 1 ? stored_cand : NULL, raw_data);
                                        if (cmd_tr < 0) {
                                            bad_transport = 1;
                                            break;
                                        }
                                        if (cmd_tr == DEV_TR_PLUGIN && !target_pid[0]) {
                                            cmd_resolve_plugin(dev_item, p, cand_count == 1 ? stored_cand : cmd_one_plugin_cmd(dev_item, cmds, name), raw_data, target_pid, sizeof(target_pid));
                                        }
                                        cJSON_ArrayForEach(ci, cmds) {
                                            if (cmd_matches_combined_slot(dev_item, ci, name, cmd_tr, target_pid)) {
                                                cmd_match = ci;
                                                break;
                                            }
                                        }
                                    }
                                } else {
                                    cJSON_ArrayForEach(ci, cmds) {
                                        cJSON *cn = cJSON_GetObjectItemCaseSensitive(ci, "name");
                                        if (cn && cJSON_IsString(cn) && cn->valuestring) {
                                            if ((old_name[0] && strcmp(cn->valuestring, old_name) == 0) ||
                                                strcmp(cn->valuestring, name) == 0) {
                                                cmd_match = ci;
                                                break;
                                            }
                                        }
                                    }
                                }
                                cJSON *dtype = cJSON_GetObjectItemCaseSensitive(dev_item, "type");
                                const char *tstr = (dtype && dtype->valuestring) ? dtype->valuestring : "";
                                cJSON *dmfg = cJSON_GetObjectItemCaseSensitive(dev_item, "manufacturer");
                                const char *mstr = (dmfg && dmfg->valuestring) ? dmfg->valuestring : "";
                                int dev_net = net_device_kind(dev_item);
                                int dev_is_bt = !dev_net && (strcasestr(tstr, "bluetooth") != NULL || strcasestr(tstr, "bt") != NULL || strcasestr(mstr, "bluetooth") != NULL);
                                int dev_is_mqtt = (strcasestr(tstr, "mqtt") != NULL || strcasestr(mstr, "mqtt") != NULL);
                                int dev_is_plugin = plugin_mgr_device_plugin_id(dev_item, NULL, 0);
                                int is_bt_cmd = dev_is_bt || (strncmp(raw_data, "G:HID", 5) == 0) || (strncmp(raw_data, "HID:", 4) == 0) || (strncmp(raw_data, "hid:", 4) == 0) || is_macro;
                                int is_mqtt_cmd = dev_is_mqtt || (strncmp(raw_data, "G:MQTT", 6) == 0);
                                int is_ble_cmd = (strncmp(raw_data, BLE_ADV_KEYCODE_PREFIX, BLE_ADV_KEYCODE_PREFIX_LEN) == 0);
                                int is_plugin_cmd = dev_is_plugin || (strncmp(raw_data, "PLUGIN:", 7) == 0 || strncmp(raw_data, "plugin:", 7) == 0);
                                /* combined device: the command's own transport decides */
                                if (combined_dev) {
                                    dev_net = cmd_tr == DEV_TR_HTTP ? NET_KIND_HTTP : cmd_tr == DEV_TR_TCP ? NET_KIND_TCP : 0;
                                    is_bt_cmd = cmd_tr == DEV_TR_BT;
                                    is_mqtt_cmd = cmd_tr == DEV_TR_MQTT;
                                    is_plugin_cmd = cmd_tr == DEV_TR_PLUGIN;
                                    if (cmd_tr == DEV_TR_IR) is_ble_cmd = 0;
                                    /* the plugin's manifest (ranges, infrared alternative) only for a plugin command */
                                    dev_is_plugin = cmd_tr == DEV_TR_PLUGIN;
                                }
                                if (dev_is_plugin) {
                                    cmd_resolve_plugin(dev_item, p, cmd_match, raw_data, target_pid, sizeof(target_pid));
                                }

                                const cJSON *j_req_tr = cJSON_GetObjectItemCaseSensitive(p, "transport");
                                int req_has_other_tr = j_req_tr && cJSON_IsString(j_req_tr) && j_req_tr->valuestring[0] &&
                                                       strcasecmp(j_req_tr->valuestring, "macro") != 0;
                                int keep_existing_macro = cmd_match && device_command_is_macro(cmd_match) &&
                                                          (combined_dev ? (cmd_tr == DEV_TR_MACRO) : (!raw_data[0] && !req_has_other_tr));
                                int is_seq_macro = device_command_is_macro(p) || keep_existing_macro;
                                cJSON *clean_macro_steps = NULL;
                                if (is_seq_macro) {
                                    const cJSON *j_ms = cJSON_GetObjectItemCaseSensitive(p, "macroSteps");
                                    if (!j_ms && cmd_match) j_ms = cJSON_GetObjectItemCaseSensitive(cmd_match, "macroSteps");
                                    const char *self_cid = cmd_match ? cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(cmd_match, "id")) : NULL;
                                    clean_macro_steps = cJSON_CreateArray();
                                    if (sanitize_macro_steps(cmds, j_ms, clean_macro_steps, self_cid, macro_err, sizeof(macro_err)) < 0) {
                                        cJSON_Delete(clean_macro_steps);
                                        clean_macro_steps = NULL;
                                        break;
                                    }
                                    cmd_tr = DEV_TR_MACRO;
                                }

                                if (cmd_match) {
                                    const char *existing_id = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(cmd_match, "id"));
                                    if (!existing_id || !existing_id[0]) {
                                        command_id_generate(cmds, saved_cmd_id, sizeof(saved_cmd_id));
                                        cJSON_AddStringToObject(cmd_match, "id", saved_cmd_id);
                                    } else {
                                        snprintf(saved_cmd_id, sizeof(saved_cmd_id), "%s", existing_id);
                                    }
                                    /* the commands as they were, for the device's inputs (3.2): an
                                     * entry follows the command it names to its new name. The whole
                                     * list, not only this command: on a Combined device two commands
                                     * may share a name, and an entry means the first of them, which
                                     * keeps its name when the second is renamed. */
                                    cJSON *renamed_from = cJSON_CreateArray();
                                    const cJSON *bc = NULL;
                                    const cJSON *cmds_before = renamed_from ? cmds : NULL;
                                    cJSON_ArrayForEach(bc, cmds_before) {
                                        const char *bid = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(bc, "id"));
                                        const char *bn = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(bc, "name"));
                                        cJSON *rf_item = cJSON_CreateObject();
                                        if (!rf_item) break;
                                        cJSON_AddStringToObject(rf_item, "id", bid ? bid : "");
                                        cJSON_AddStringToObject(rf_item, "name", bn ? bn : "");
                                        cJSON_AddItemToArray(renamed_from, rf_item);
                                    }
                                    cJSON_DeleteItemFromObjectCaseSensitive(cmd_match, "name");
                                    cJSON_AddStringToObject(cmd_match, "name", name);
                                    device_inputs_follow_renames(dev_item, renamed_from);
                                    cJSON_Delete(renamed_from);

                                    if (is_seq_macro) {
                                        cJSON_DeleteItemFromObjectCaseSensitive(cmd_match, "keyCode");
                                        cJSON_AddStringToObject(cmd_match, "keyCode", "");
                                        cJSON_DeleteItemFromObjectCaseSensitive(cmd_match, "raw");
                                        cJSON_AddStringToObject(cmd_match, "raw", "");
                                        cJSON_DeleteItemFromObjectCaseSensitive(cmd_match, "macroSteps");
                                        cJSON_AddItemToObject(cmd_match, "macroSteps", clean_macro_steps);
                                        clean_macro_steps = NULL;
                                        cJSON_DeleteItemFromObjectCaseSensitive(cmd_match, "repeats");
                                        cJSON_DeleteItemFromObjectCaseSensitive(cmd_match, "port");
                                        cJSON_DeleteItemFromObjectCaseSensitive(cmd_match, "isMacro");
                                        cJSON_DeleteItemFromObjectCaseSensitive(cmd_match, "plugin");
                                        cJSON_DeleteItemFromObjectCaseSensitive(cmd_match, "irKeyCode");
                                        cJSON_DeleteItemFromObjectCaseSensitive(cmd_match, "irWhen");
                                        cJSON_DeleteItemFromObjectCaseSensitive(cmd_match, "range");
                                        cmd_set_transport(cmd_match, DEV_TR_MACRO);
                                        cmd_set_command_class(cmd_match, p);
                                        cmd_set_icon(cmd_match, p);
                                    } else {
                                        cJSON_DeleteItemFromObjectCaseSensitive(cmd_match, "macroSteps");
                                        if (raw_data[0]) {
                                            cJSON_DeleteItemFromObjectCaseSensitive(cmd_match, "keyCode");
                                            cJSON_AddStringToObject(cmd_match, "keyCode", raw_data);

                                            cJSON_DeleteItemFromObjectCaseSensitive(cmd_match, "raw");
                                            cJSON_AddStringToObject(cmd_match, "raw", raw_data);
                                        }
                                        if (is_macro) {
                                            cJSON_DeleteItemFromObjectCaseSensitive(cmd_match, "isMacro");
                                            cJSON_AddBoolToObject(cmd_match, "isMacro", 1);
                                        }
                                        cmd_range_copy(cmd_match, p);
                                        cmd_set_command_class(cmd_match, p);
                                        cmd_set_icon(cmd_match, p);
                                        cmd_set_transport(cmd_match, cmd_tr);
                                        cmd_set_plugin(cmd_match, cmd_tr, target_pid);
                                        if (dev_is_plugin) cmd_ir_alt_copy(cmd_match, p);
                                        if (dev_net) copy_net_cmd_fields(p, cmd_match);
                                        if (dev_is_plugin && cmd_has_ir_alt(cmd_match)) {
                                            /* a plugin command with an infrared alternative keeps its IR fields */
                                            cmd_set_ir_fields(cmd_match, j_rep, j_port, 0);
                                        } else if (is_bt_cmd || is_mqtt_cmd || is_ble_cmd || is_plugin_cmd || dev_net) {
                                            cJSON_DeleteItemFromObjectCaseSensitive(cmd_match, "repeats");
                                            cJSON_DeleteItemFromObjectCaseSensitive(cmd_match, "port");
                                        } else {
                                            cmd_set_ir_fields(cmd_match, j_rep, j_port, 0);
                                        }
                                    }
                                } else {
                                    cJSON *new_cmd = cJSON_CreateObject();
                                    command_id_generate(cmds, saved_cmd_id, sizeof(saved_cmd_id));
                                    cJSON_AddStringToObject(new_cmd, "id", saved_cmd_id);
                                    cJSON_AddStringToObject(new_cmd, "name", name);
                                    if (is_seq_macro) {
                                        cJSON_AddStringToObject(new_cmd, "keyCode", "");
                                        cJSON_AddStringToObject(new_cmd, "raw", "");
                                        cJSON_AddItemToObject(new_cmd, "macroSteps", clean_macro_steps);
                                        clean_macro_steps = NULL;
                                        cmd_set_transport(new_cmd, DEV_TR_MACRO);
                                        cmd_set_command_class(new_cmd, p);
                                        cmd_set_icon(new_cmd, p);
                                    } else {
                                        cJSON_AddStringToObject(new_cmd, "keyCode", raw_data);
                                        cJSON_AddStringToObject(new_cmd, "raw", raw_data);
                                        if (is_macro) {
                                            cJSON_AddBoolToObject(new_cmd, "isMacro", 1);
                                        }
                                        cmd_range_copy(new_cmd, p);
                                        cmd_set_command_class(new_cmd, p);
                                        cmd_set_icon(new_cmd, p);
                                        if (dev_is_plugin) cmd_ir_alt_copy(new_cmd, p);
                                        /* a new plugin command without "range" (or infrared alternative):
                                         * the manifest's (the legacy UI's single preset Add sends none) */
                                        if (dev_is_plugin && (!cJSON_GetObjectItemCaseSensitive(p, "range") ||
                                                              !cmd_ir_alt_in_request(p))) {
                                            cJSON *dd = target_pid[0] ? plugin_mgr_get_device_definition(target_pid) : NULL;
                                            if (!cJSON_GetObjectItemCaseSensitive(p, "range")) cmd_range_fill_from_manifest(new_cmd, dd);
                                            if (!cmd_ir_alt_in_request(p)) cmd_ir_alt_fill_from_manifest(new_cmd, dd);
                                            cJSON_Delete(dd);
                                        }
                                        cmd_set_transport(new_cmd, cmd_tr);
                                        cmd_set_plugin(new_cmd, cmd_tr, target_pid);
                                        if (dev_net) copy_net_cmd_fields(p, new_cmd);
                                        if ((dev_is_plugin && cmd_has_ir_alt(new_cmd)) ||
                                            (!is_bt_cmd && !is_mqtt_cmd && !is_ble_cmd && !is_plugin_cmd && !dev_net)) {
                                            cmd_set_ir_fields(new_cmd, j_rep, j_port, 1);
                                        }
                                    }
                                    cJSON_AddItemToArray(cmds, new_cmd);
                                }
                                cJSON_Delete(clean_macro_steps);
                                /* an "ha" command keeps only its pointer (API.md 12.3) */
                                if (combined_dev && cmd_tr == DEV_TR_HA) ha_command_shape(find_cmd_by_id(cmds, saved_cmd_id), p);
                                /* the saved command's own (name, transport, plugin) slot must hold no other command;
                                 * a pair the device holds from before elsewhere does not block this save */
                                if (combined_dev &&
                                    device_command_slot_shared(dev_item, find_cmd_by_id(cmds, saved_cmd_id), dup_slot_name, sizeof(dup_slot_name))) {
                                    dup_name = 1;
                                } else if (combined_dev && ha_combined_check(root, dev_item, ha_old, ha_err, sizeof(ha_err)) != 0) {
                                    /* refused: ha_err says why */
                                } else if ((save_failed = config_store_save_devices(root)) == 0) {
                                    root = NULL;
                                    success = 1;
                                }
                                break;
                            }
                        }
                        cJSON_Delete(ha_old);
                    }
                    cJSON_Delete(root); /* NULL once the store took it */
                }
                /* a Home Assistant device or command nothing names any more goes with this save (12.3) */
                if (success) ha_bridge_prune_after_save();
                config_store_unlock();
                ha_bridge_drop_pages();
            }
            cJSON_Delete(p);
        }
        cJSON *resp = cJSON_CreateObject();
        cJSON_AddBoolToObject(resp, "ok", success);
        if (success && saved_cmd_id[0]) cJSON_AddStringToObject(resp, "commandId", saved_cmd_id);
        if (save_failed) cJSON_AddStringToObject(resp, "error", config_store_save_error(save_failed, "devices"));
        else if (ha_err[0]) cJSON_AddStringToObject(resp, "error", ha_err);
        else if (macro_err[0]) cJSON_AddStringToObject(resp, "error", macro_err);
        else if (bad_transport) cJSON_AddStringToObject(resp, "error", BAD_TRANSPORT_MSG);
        else if (dup_name) {
            char dup_msg[224];
            snprintf(dup_msg, sizeof(dup_msg), "Another command of the device is named \"%s\": a name must be unique per transport and plugin", dup_slot_name);
            cJSON_AddStringToObject(resp, "error", dup_msg);
        }
        else if (ambiguous) cJSON_AddStringToObject(resp, "error", "Multiple commands match that name; specify commandId or transport");
        else if (not_found) cJSON_AddStringToObject(resp, "error", "Command not found");
        int code = save_failed ? config_store_save_http_code(save_failed)
                 : ambiguous ? 409
                 : not_found ? 404
                 : (bad_transport || dup_name || ha_err[0] || macro_err[0]) ? 400 : 200;
        send_cjson_resp(client_fd, code, resp);
        cJSON_Delete(resp);
        close(client_fd);
        return 1;
    }

    /* Route: POST /api/commands-batch or POST /ir/commands-batch */
    if ((strcmp(clean_path, "/api/commands-batch") == 0 || strcmp(clean_path, "/ir/commands-batch") == 0) && strcmp(method, "POST") == 0) {
        cJSON *p = parse_request_params(body);
        const cJSON *rc_in = NULL;
        cJSON_ArrayForEach(rc_in, (p ? cJSON_GetObjectItemCaseSensitive(p, "commands") : NULL)) {
            if (cJSON_IsObject(rc_in) && !cmd_range_request_ok(rc_in)) {
                cJSON_Delete(p);
                send_json_error(client_fd, 400, "range must be [min, max] (integers, min <= max), or null / [] to remove it");
                close(client_fd);
                return 1;
            }
            const char *cls_why = cJSON_IsObject(rc_in) ? cmd_class_problem(rc_in) : NULL;
            if (cls_why) {
                cJSON_Delete(p);
                send_json_error(client_fd, 400, cls_why);
                close(client_fd);
                return 1;
            }
            if (cJSON_IsObject(rc_in) && !cmd_icon_request_ok(rc_in)) {
                cJSON_Delete(p);
                send_json_error(client_fd, 400, "icon must be a valid icon name (1-63 chars: letters, digits, _, -, .), or null / \"\" to remove it");
                close(client_fd);
                return 1;
            }
            const char *code = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(rc_in, "raw"));
            if (!code) code = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(rc_in, "code"));
            char script_err[128];
            if (code && strncmp(code, BT_SCRIPT_PREFIX, BT_SCRIPT_PREFIX_LEN) == 0 &&
                bt_script_check_save(code + BT_SCRIPT_PREFIX_LEN, script_err, sizeof(script_err)) != 0) {
                cJSON_Delete(p);
                send_json_error(client_fd, 400, script_err);
                close(client_fd);
                return 1;
            }
        }
        int saved_count = 0;
        int success = 0;
        int save_failed = 0; /* the device was updated but devices.json could not be written */
        int bad_transport = 0; /* one command names a transport the device does not list: nothing saved */
        char ha_err[192] = ""; /* a Home Assistant rule broken (API.md 12.3): 400, nothing saved */
        if (p) {
            cJSON *j_dev = cJSON_GetObjectItemCaseSensitive(p, "deviceId");
            if (!j_dev) j_dev = cJSON_GetObjectItemCaseSensitive(p, "id");
            cJSON *j_cmds = cJSON_GetObjectItemCaseSensitive(p, "commands");

            const char *dev_id = j_dev ? (cJSON_IsString(j_dev) ? j_dev->valuestring : "") : "";
            char dev_buf[32] = {0};
            if (!dev_id[0] && j_dev && cJSON_IsNumber(j_dev)) {
                snprintf(dev_buf, sizeof(dev_buf), "%ld", (long)j_dev->valuedouble);
                dev_id = dev_buf;
            }

            if (dev_id[0] && j_cmds && cJSON_IsArray(j_cmds)) {
                if (config_store_lock_for_write() != 0) {
                    /* a Home Assistant catalog is being applied (API.md 12.1) */
                    cJSON_Delete(p);
                    send_json_error(client_fd, 409, CATALOG_APPLYING_MSG);
                    close(client_fd);
                    return 1;
                }
                cJSON *root = config_store_devices_copy();
                if (root) {
                    cJSON *devs = cJSON_GetObjectItemCaseSensitive(root, "devices");
                    if (devs && cJSON_IsArray(devs)) {
                        cJSON *dev_item = NULL;
                        cJSON_ArrayForEach(dev_item, devs) {
                            cJSON *jid = cJSON_GetObjectItemCaseSensitive(dev_item, "id");
                            char d_id_str[32] = {0};
                            if (jid && cJSON_IsNumber(jid)) snprintf(d_id_str, sizeof(d_id_str), "%ld", (long)jid->valuedouble);
                            else if (jid && cJSON_IsString(jid)) strncpy(d_id_str, jid->valuestring, sizeof(d_id_str) - 1);
                            if (strcmp(d_id_str, dev_id) == 0) {
                                if (device_is_home_assistant(dev_item)) {
                                    snprintf(ha_err, sizeof(ha_err), "the commands of a Home Assistant device come from its catalog");
                                    break;
                                }
                                cJSON *ha_old = device_is_combined(dev_item) ? cJSON_Duplicate(dev_item, 1) : NULL;
                                cJSON *cmds = cJSON_GetObjectItemCaseSensitive(dev_item, "commands");
                                if (!cmds) {
                                    cmds = cJSON_CreateArray();
                                    cJSON_AddItemToObject(dev_item, "commands", cmds);
                                }
                                int dev_has_plugin = plugin_mgr_device_plugin_id(dev_item, NULL, 0);
                                cJSON *cmd_in = NULL;
                                cJSON_ArrayForEach(cmd_in, j_cmds) {
                                    cJSON *jn = cJSON_GetObjectItemCaseSensitive(cmd_in, "name");
                                    cJSON *jr = cJSON_GetObjectItemCaseSensitive(cmd_in, "raw");
                                    if (!jr) jr = cJSON_GetObjectItemCaseSensitive(cmd_in, "code");
                                    cJSON *jrep = cJSON_GetObjectItemCaseSensitive(cmd_in, "repeats");
                                    cJSON *jport = cJSON_GetObjectItemCaseSensitive(cmd_in, "port");
                                    const char *name = (jn && cJSON_IsString(jn)) ? jn->valuestring : "";
                                    const char *raw_data = (jr && cJSON_IsString(jr)) ? jr->valuestring : "";
                                    /* an HTTP or TCP command of a combined device has no code */
                                    if (!name[0] || (!raw_data[0] && !device_is_combined(dev_item))) continue;
                                    /* a name the sanitizer cleans to nothing: skipped as one without a
                                     * name (it was counted, then dropped at the save) */
                                    if (!command_names_same(name, name)) continue;
                                    int is_ble_cmd = (strncmp(raw_data, BLE_ADV_KEYCODE_PREFIX, BLE_ADV_KEYCODE_PREFIX_LEN) == 0);
                                    int is_plugin_cmd = dev_has_plugin || (strncmp(raw_data, "PLUGIN:", 7) == 0 || strncmp(raw_data, "plugin:", 7) == 0);

                                    cJSON *cmd_match = NULL;
                                    cJSON *ci = NULL;
                                    const char *in_cid = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(cmd_in, "commandId"));
                                    int combined_dev = device_is_combined(dev_item);
                                    int cmd_tr = 0;
                                    char target_pid[64] = {0};

                                    if (in_cid && in_cid[0]) {
                                        cmd_match = find_cmd_by_id(cmds, in_cid);
                                    }
                                    if (combined_dev) {
                                        cmd_tr = combined_cmd_transport(dev_item, cmd_in, cmd_match, raw_data);
                                        if (cmd_tr < 0) {
                                            bad_transport = 1;
                                            break;
                                        }
                                        if (cmd_tr == DEV_TR_PLUGIN)
                                            cmd_resolve_plugin(dev_item, cmd_in, (cmd_match || (in_cid && in_cid[0])) ? cmd_match : cmd_one_plugin_cmd(dev_item, cmds, name),
                                                               raw_data, target_pid, sizeof(target_pid));
                                        if (!cmd_match && !(in_cid && in_cid[0])) {
                                            cJSON_ArrayForEach(ci, cmds) {
                                                if (cmd_matches_combined_slot(dev_item, ci, name, cmd_tr, target_pid)) {
                                                    cmd_match = ci;
                                                    break;
                                                }
                                            }
                                        }
                                        is_plugin_cmd = cmd_tr != DEV_TR_IR;
                                        if (cmd_tr == DEV_TR_IR) is_ble_cmd = 0;
                                        /* only an HTTP, TCP or Home Assistant command goes without a code */
                                        if (!raw_data[0] && cmd_tr != DEV_TR_HTTP && cmd_tr != DEV_TR_TCP && cmd_tr != DEV_TR_HA) continue;
                                    } else if (!cmd_match && !(in_cid && in_cid[0])) {
                                        cJSON_ArrayForEach(ci, cmds) {
                                            cJSON *cn = cJSON_GetObjectItemCaseSensitive(ci, "name");
                                            if (cn && cJSON_IsString(cn) && cn->valuestring &&
                                                strcmp(cn->valuestring, name) == 0) {
                                                cmd_match = ci;
                                                break;
                                            }
                                        }
                                    }
                                    /* the plugin's manifest (ranges, infrared alternative) only for a plugin command */
                                    int dev_is_plugin = cmd_tr ? cmd_tr == DEV_TR_PLUGIN : dev_has_plugin;
                                    if (dev_is_plugin && !target_pid[0]) {
                                        cmd_resolve_plugin(dev_item, cmd_in, cmd_match, raw_data, target_pid, sizeof(target_pid));
                                    }
                                    if (cmd_match) {
                                        if (!cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(cmd_match, "id"))) {
                                            char new_cid[32];
                                            command_id_generate(cmds, new_cid, sizeof(new_cid));
                                            cJSON_AddStringToObject(cmd_match, "id", new_cid);
                                        }
                                        cJSON_DeleteItemFromObjectCaseSensitive(cmd_match, "keyCode");
                                        cJSON_AddStringToObject(cmd_match, "keyCode", raw_data);

                                        cJSON_DeleteItemFromObjectCaseSensitive(cmd_match, "raw");
                                        cJSON_AddStringToObject(cmd_match, "raw", raw_data);

                                        if (dev_is_plugin) cmd_ir_alt_copy(cmd_match, cmd_in);
                                        if (dev_is_plugin && cmd_has_ir_alt(cmd_match)) {
                                            cmd_set_ir_fields(cmd_match, jrep, jport, 0);
                                        } else if (is_ble_cmd || is_plugin_cmd) {
                                            cJSON_DeleteItemFromObjectCaseSensitive(cmd_match, "repeats");
                                            cJSON_DeleteItemFromObjectCaseSensitive(cmd_match, "port");
                                        } else {
                                            cmd_set_ir_fields(cmd_match, jrep, jport, 0);
                                        }
                                        cmd_range_copy(cmd_match, cmd_in);
                                        cmd_set_command_class(cmd_match, cmd_in);
                                        cmd_set_icon(cmd_match, cmd_in);
                                        cmd_set_transport(cmd_match, cmd_tr);
                                        cmd_set_plugin(cmd_match, cmd_tr, target_pid);
                                        if (cmd_tr == DEV_TR_HTTP || cmd_tr == DEV_TR_TCP) copy_net_cmd_fields(cmd_in, cmd_match);
                                        if (cmd_tr == DEV_TR_HA) ha_command_shape(cmd_match, cmd_in);
                                    } else {
                                        cJSON *new_cmd = cJSON_CreateObject();
                                        char new_cid[32];
                                        command_id_generate(cmds, new_cid, sizeof(new_cid));
                                        cJSON_AddStringToObject(new_cmd, "id", new_cid);
                                        cJSON_AddStringToObject(new_cmd, "name", name);
                                        cJSON_AddStringToObject(new_cmd, "keyCode", raw_data);
                                        cJSON_AddStringToObject(new_cmd, "raw", raw_data);
                                        cmd_range_copy(new_cmd, cmd_in);
                                        cmd_set_command_class(new_cmd, cmd_in);
                                        cmd_set_icon(new_cmd, cmd_in);
                                        cmd_set_transport(new_cmd, cmd_tr);
                                        cmd_set_plugin(new_cmd, cmd_tr, target_pid);
                                        if (cmd_tr == DEV_TR_HTTP || cmd_tr == DEV_TR_TCP) copy_net_cmd_fields(cmd_in, new_cmd);
                                        if (dev_is_plugin) cmd_ir_alt_copy(new_cmd, cmd_in);
                                        if (dev_is_plugin && (!cJSON_GetObjectItemCaseSensitive(cmd_in, "range") ||
                                                              !cmd_ir_alt_in_request(cmd_in))) {
                                            cJSON *dd = target_pid[0] ? plugin_mgr_get_device_definition(target_pid) : NULL;
                                            if (!cJSON_GetObjectItemCaseSensitive(cmd_in, "range")) cmd_range_fill_from_manifest(new_cmd, dd);
                                            if (!cmd_ir_alt_in_request(cmd_in)) cmd_ir_alt_fill_from_manifest(new_cmd, dd);
                                            cJSON_Delete(dd);
                                        }
                                        if ((dev_is_plugin && cmd_has_ir_alt(new_cmd)) || (!is_ble_cmd && !is_plugin_cmd)) {
                                            cmd_set_ir_fields(new_cmd, jrep, jport, 1);
                                        }
                                        if (cmd_tr == DEV_TR_HA) ha_command_shape(new_cmd, cmd_in);
                                        cJSON_AddItemToArray(cmds, new_cmd);
                                    }
                                    saved_count++;
                                }
                                if (!bad_transport && device_is_combined(dev_item))
                                    ha_combined_check(root, dev_item, ha_old, ha_err, sizeof(ha_err));
                                cJSON_Delete(ha_old);
                                if (bad_transport || ha_err[0]) break;
                                if ((save_failed = config_store_save_devices(root)) == 0) {
                                    root = NULL;
                                    success = 1;
                                }
                                break;
                            }
                        }
                    }
                    cJSON_Delete(root); /* NULL once the store took it */
                }
                /* a Home Assistant device or command nothing names any more goes with this save (12.3) */
                if (success) ha_bridge_prune_after_save();
                config_store_unlock();
                ha_bridge_drop_pages();
            }
            cJSON_Delete(p);
        }
        cJSON *resp = cJSON_CreateObject();
        cJSON_AddBoolToObject(resp, "ok", success);
        /* nothing was stored when the save failed: count only what reached the flash */
        cJSON_AddNumberToObject(resp, "count", success ? saved_count : 0);
        if (save_failed) cJSON_AddStringToObject(resp, "error", config_store_save_error(save_failed, "devices"));
        else if (ha_err[0]) cJSON_AddStringToObject(resp, "error", ha_err);
        else if (bad_transport) cJSON_AddStringToObject(resp, "error", BAD_TRANSPORT_MSG);
        send_cjson_resp(client_fd, save_failed ? config_store_save_http_code(save_failed) : (bad_transport || ha_err[0]) ? 400 : 200, resp);
        cJSON_Delete(resp);
        close(client_fd);
        return 1;
    }

    /* Route: POST /ir/delete-command, POST /api/command-delete, or POST /bt/delete-command */
    if ((strcmp(clean_path, "/ir/delete-command") == 0 || strcmp(clean_path, "/api/command-delete") == 0 ||
         strcmp(clean_path, "/bt/delete-command") == 0) && strcmp(method, "POST") == 0) {
        cJSON *p = parse_request_params(body);
        int success = 0;
        int save_failed = 0; /* the command was removed but devices.json could not be written */
        int ambiguous = 0;
        int ha_refused = 0; /* a command of a Home Assistant device (API.md 12.3): 400 */
        if (p) {
            cJSON *j_dev = cJSON_GetObjectItemCaseSensitive(p, "deviceId");
            if (!j_dev) j_dev = cJSON_GetObjectItemCaseSensitive(p, "id");
            cJSON *j_cmd_id = cJSON_GetObjectItemCaseSensitive(p, "commandId");
            cJSON *j_cmd = cJSON_GetObjectItemCaseSensitive(p, "command");
            if (!j_cmd) j_cmd = cJSON_GetObjectItemCaseSensitive(p, "name");
            cJSON *j_tr = cJSON_GetObjectItemCaseSensitive(p, "transport");
            cJSON *j_plug = cJSON_GetObjectItemCaseSensitive(p, "plugin");

            const char *dev_id = j_dev ? (cJSON_IsString(j_dev) ? j_dev->valuestring : "") : "";
            char dev_buf[32] = {0};
            if (!dev_id[0] && j_dev && cJSON_IsNumber(j_dev)) {
                snprintf(dev_buf, sizeof(dev_buf), "%ld", (long)j_dev->valuedouble);
                dev_id = dev_buf;
            }
            const char *req_cmd_id = (j_cmd_id && cJSON_IsString(j_cmd_id)) ? j_cmd_id->valuestring : "";
            const char *cmd_name = (j_cmd && cJSON_IsString(j_cmd)) ? j_cmd->valuestring : "";
            const char *tr_str = (j_tr && cJSON_IsString(j_tr)) ? j_tr->valuestring : "";
            const char *plug_str = (j_plug && cJSON_IsString(j_plug)) ? j_plug->valuestring : "";
            int tr_filter = tr_str[0] ? device_command_transport_bit(tr_str) : 0;

            if (dev_id[0] && (req_cmd_id[0] || cmd_name[0])) {
                if (config_store_lock_for_write() != 0) {
                    /* a Home Assistant catalog is being applied (API.md 12.1) */
                    cJSON_Delete(p);
                    send_json_error(client_fd, 409, CATALOG_APPLYING_MSG);
                    close(client_fd);
                    return 1;
                }
                cJSON *root = config_store_devices_copy();
                if (root) {
                    cJSON *devs = cJSON_GetObjectItemCaseSensitive(root, "devices");
                    if (devs && cJSON_IsArray(devs)) {
                        cJSON *dev_item = NULL;
                        cJSON_ArrayForEach(dev_item, devs) {
                            cJSON *jid = cJSON_GetObjectItemCaseSensitive(dev_item, "id");
                            char d_id_str[32] = {0};
                            if (jid && cJSON_IsNumber(jid)) snprintf(d_id_str, sizeof(d_id_str), "%ld", (long)jid->valuedouble);
                            else if (jid && cJSON_IsString(jid)) strncpy(d_id_str, jid->valuestring, sizeof(d_id_str) - 1);
                            if (strcmp(d_id_str, dev_id) == 0) {
                                if (device_is_home_assistant(dev_item)) {
                                    ha_refused = 1;
                                    break;
                                }
                                cJSON *cmds = cJSON_GetObjectItemCaseSensitive(dev_item, "commands");
                                if (cmds && cJSON_IsArray(cmds)) {
                                    int c_count = cJSON_GetArraySize(cmds);
                                    int del_idx = -1;
                                    int match_count = 0;
                                    int combined_dev = device_is_combined(dev_item);
                                    for (int ci = 0; ci < c_count; ci++) {
                                        cJSON *c_item = cJSON_GetArrayItem(cmds, ci);
                                        if (req_cmd_id[0]) {
                                            const char *cid = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(c_item, "id"));
                                            if (cid && strcmp(cid, req_cmd_id) == 0) {
                                                del_idx = ci;
                                                match_count = 1;
                                                break;
                                            }
                                            continue;
                                        }
                                        cJSON *cn = cJSON_GetObjectItemCaseSensitive(c_item, "name");
                                        if (!cn || !cJSON_IsString(cn)) continue;
                                        int name_ok = combined_dev ? command_names_same(cn->valuestring, cmd_name)
                                                                   : (strcmp(cn->valuestring, cmd_name) == 0);
                                        if (!name_ok) continue;
                                        if (combined_dev && tr_str[0] && device_command_transport(dev_item, c_item) != tr_filter) continue;
                                        if (combined_dev && plug_str[0]) {
                                            char cpid[64] = {0};
                                            if (!device_command_plugin_id(dev_item, c_item, cpid, sizeof(cpid)) ||
                                                strcmp(cpid, plug_str) != 0) continue;
                                        }
                                        del_idx = ci;
                                        match_count++;
                                    }
                                    if (match_count > 1) {
                                        ambiguous = 1;
                                    } else if (match_count == 1 && del_idx >= 0) {
                                        cJSON_DeleteItemFromArray(cmds, del_idx);
                                        if ((save_failed = config_store_save_devices(root)) == 0) {
                                            root = NULL;
                                            success = 1;
                                        }
                                    }
                                }
                                break;
                            }
                        }
                    }
                    cJSON_Delete(root); /* NULL once the store took it */
                }
                /* a Home Assistant device or command nothing names any more goes with this save (12.3) */
                if (success) ha_bridge_prune_after_save();
                config_store_unlock();
                ha_bridge_drop_pages();
            }
            cJSON_Delete(p);
        }
        cJSON *resp = cJSON_CreateObject();
        cJSON_AddBoolToObject(resp, "ok", success);
        if (save_failed) cJSON_AddStringToObject(resp, "error", config_store_save_error(save_failed, "devices"));
        else if (ha_refused) cJSON_AddStringToObject(resp, "error", "the commands of a Home Assistant device come from its catalog");
        else if (ambiguous) cJSON_AddStringToObject(resp, "error", "Multiple commands match that name; specify commandId or transport");
        send_cjson_resp(client_fd, save_failed ? config_store_save_http_code(save_failed) : ha_refused ? 400 : ambiguous ? 409 : 200, resp);
        cJSON_Delete(resp);
        close(client_fd);
        return 1;
    }

    return 0;
}
