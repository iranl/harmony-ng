#define _GNU_SOURCE
#include <ctype.h>
#include "net_device.h"
#include "http_api_commands.h"
#include "http_util.h"
#include "config_store.h"
#include "config_sanitize.h"
#include "ble_adv_payload.h"
#include "plugin_mgr.h"
#include "cmd_range.h"
#include "cmd_ir_alt.h"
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
 * keeps the stored value, a new command gets 3. port: 1..7 is the command's own port mask, used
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
    } else if (port >= 1 && port <= 7) {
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
 * G:HID, BT:SCRIPT:), HTTP: or TCP: keyCode, or an infrared code */
static int code_transport(const char *raw) {
    if (strncasecmp(raw, "PLUGIN:", 7) == 0) return DEV_TR_PLUGIN;
    if (strncmp(raw, "G:MQTT", 6) == 0) return DEV_TR_MQTT;
    if (strncasecmp(raw, "HID:", 4) == 0 || strncasecmp(raw, "G:HID", 5) == 0 || strncmp(raw, "BT:SCRIPT:", 10) == 0)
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
    int mask = device_transports(dev, NULL);
    const cJSON *jst = stored ? cJSON_GetObjectItemCaseSensitive(stored, "transport") : NULL;
    int stored_tr = cJSON_IsString(jst) ? device_transport_bit(jst->valuestring) : 0;
    const cJSON *jt = cJSON_GetObjectItemCaseSensitive(req, "transport");
    if (jt && !cJSON_IsNull(jt) && !(cJSON_IsString(jt) && !jt->valuestring[0])) {
        int tr = cJSON_IsString(jt) ? device_transport_bit(jt->valuestring) : 0;
        if (tr && ((tr & mask) || tr == stored_tr)) return tr;
        return -1;
    }
    int code_tr = code_transport(raw);
    if (stored_tr) return (code_tr && code_tr != stored_tr && (code_tr & mask)) ? code_tr : stored_tr;
    if (code_tr & mask) return code_tr;
    return device_command_transport(dev, NULL);
}

#define BAD_TRANSPORT_MSG "transport must be one the device lists (or the command's own): ir, bt, http, tcp, mqtt or plugin"

#define DUP_NAME_MSG "Another command of the device has that name: a name must be unique on a device"

static void cmd_set_transport(cJSON *cmd, int tr) {
    cJSON_DeleteItemFromObjectCaseSensitive(cmd, "transport");
    if (tr) cJSON_AddStringToObject(cmd, "transport", device_transport_name(tr));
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
        int success = 0;
        int save_failed = 0; /* the device was updated but devices.json could not be written */
        int bad_transport = 0; /* a "transport" the device does not list or does not know: 400 */
        int dup_name = 0; /* a rename onto the name of another command of a combined device: 400 */
        if (p) {
            cJSON *j_dev = cJSON_GetObjectItemCaseSensitive(p, "deviceId");
            if (!j_dev) j_dev = cJSON_GetObjectItemCaseSensitive(p, "id");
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
            const char *name = (j_name && cJSON_IsString(j_name)) ? j_name->valuestring : "";
            const char *old_name = (j_old && cJSON_IsString(j_old)) ? j_old->valuestring : "";
            const char *raw_data = (j_raw && cJSON_IsString(j_raw)) ? j_raw->valuestring : "";
            char macro_buf[1024] = {0};
            int is_macro = 0;
            if (j_script && cJSON_IsString(j_script) && j_script->valuestring[0]) {
                snprintf(macro_buf, sizeof(macro_buf), "BT:SCRIPT:%s", j_script->valuestring);
                raw_data = macro_buf;
                is_macro = 1;
            }

            if (dev_id[0] && name[0]) {
                config_store_lock();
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
                                cJSON *cmds = cJSON_GetObjectItemCaseSensitive(dev_item, "commands");
                                if (!cmds) {
                                    cmds = cJSON_CreateArray();
                                    cJSON_AddItemToObject(dev_item, "commands", cmds);
                                }
                                /* a combined device matches names as its sender does (case
                                 * ignored, names as stored): "hdmi 2" saved next to "HDMI 2" is
                                 * that command, not a second one only the first of could be sent */
                                int combined_dev = device_is_combined(dev_item);
                                cJSON *cmd_match = NULL;
                                cJSON *ci = NULL;
                                /* there, a rename takes the command it names first (a rename onto
                                 * another command's name is refused below, whatever the order) */
                                cJSON_ArrayForEach(ci, (combined_dev && old_name[0] ? cmds : NULL)) {
                                    cJSON *cn = cJSON_GetObjectItemCaseSensitive(ci, "name");
                                    if (cJSON_IsString(cn) && command_names_same(cn->valuestring, old_name)) {
                                        cmd_match = ci;
                                        break;
                                    }
                                }
                                if (!cmd_match) cJSON_ArrayForEach(ci, cmds) {
                                    cJSON *cn = cJSON_GetObjectItemCaseSensitive(ci, "name");
                                    if (cn && cJSON_IsString(cn) && cn->valuestring) {
                                        if (combined_dev ? ((old_name[0] && command_names_same(cn->valuestring, old_name)) ||
                                                            command_names_same(cn->valuestring, name))
                                                         : ((old_name[0] && strcmp(cn->valuestring, old_name) == 0) ||
                                                            strcmp(cn->valuestring, name) == 0)) {
                                            cmd_match = ci;
                                            break;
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
                                int cmd_tr = 0;
                                if (device_is_combined(dev_item)) {
                                    cmd_tr = combined_cmd_transport(dev_item, p, cmd_match, raw_data);
                                    if (cmd_tr < 0) {
                                        bad_transport = 1;
                                        break;
                                    }
                                    dev_net = cmd_tr == DEV_TR_HTTP ? NET_KIND_HTTP : cmd_tr == DEV_TR_TCP ? NET_KIND_TCP : 0;
                                    is_bt_cmd = cmd_tr == DEV_TR_BT;
                                    is_mqtt_cmd = cmd_tr == DEV_TR_MQTT;
                                    is_plugin_cmd = cmd_tr == DEV_TR_PLUGIN;
                                    if (cmd_tr == DEV_TR_IR) is_ble_cmd = 0;
                                    /* the plugin's manifest (ranges, infrared alternative) only for a plugin command */
                                    dev_is_plugin = cmd_tr == DEV_TR_PLUGIN;
                                }

                                if (cmd_match) {
                                    cJSON_DeleteItemFromObjectCaseSensitive(cmd_match, "name");
                                    cJSON_AddStringToObject(cmd_match, "name", name);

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
                                    cmd_set_transport(cmd_match, cmd_tr);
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
                                } else {
                                    cJSON *new_cmd = cJSON_CreateObject();
                                    cJSON_AddStringToObject(new_cmd, "name", name);
                                    cJSON_AddStringToObject(new_cmd, "keyCode", raw_data);
                                    cJSON_AddStringToObject(new_cmd, "raw", raw_data);
                                    if (is_macro) {
                                        cJSON_AddBoolToObject(new_cmd, "isMacro", 1);
                                    }
                                    cmd_range_copy(new_cmd, p);
                                    if (dev_is_plugin) cmd_ir_alt_copy(new_cmd, p);
                                    /* a new plugin command without "range" (or infrared alternative):
                                     * the manifest's (the legacy UI's single preset Add sends none) */
                                    if (dev_is_plugin && (!cJSON_GetObjectItemCaseSensitive(p, "range") ||
                                                          !cmd_ir_alt_in_request(p))) {
                                        char pid[64];
                                        plugin_mgr_device_plugin_id(dev_item, pid, sizeof(pid));
                                        cJSON *dd = plugin_mgr_get_device_definition(pid);
                                        if (!cJSON_GetObjectItemCaseSensitive(p, "range")) cmd_range_fill_from_manifest(new_cmd, dd);
                                        if (!cmd_ir_alt_in_request(p)) cmd_ir_alt_fill_from_manifest(new_cmd, dd);
                                        cJSON_Delete(dd);
                                    }
                                    cmd_set_transport(new_cmd, cmd_tr);
                                    if (dev_net) copy_net_cmd_fields(p, new_cmd);
                                    if ((dev_is_plugin && cmd_has_ir_alt(new_cmd)) ||
                                        (!is_bt_cmd && !is_mqtt_cmd && !is_ble_cmd && !is_plugin_cmd && !dev_net)) {
                                        cmd_set_ir_fields(new_cmd, j_rep, j_port, 1);
                                    }
                                    cJSON_AddItemToArray(cmds, new_cmd);
                                }
                                /* a rename onto another command's name would make a pair */
                                if (combined_dev && device_command_name_count(dev_item, name) > 1) {
                                    dup_name = 1;
                                } else if (config_store_save_devices(root) == 0) {
                                    root = NULL;
                                    success = 1;
                                } else {
                                    save_failed = 1;
                                }
                                break;
                            }
                        }
                    }
                    cJSON_Delete(root); /* NULL once the store took it */
                }
                config_store_unlock();
            }
            cJSON_Delete(p);
        }
        cJSON *resp = cJSON_CreateObject();
        cJSON_AddBoolToObject(resp, "ok", success);
        if (save_failed) cJSON_AddStringToObject(resp, "error", "Could not save the devices (flash full?)");
        else if (bad_transport) cJSON_AddStringToObject(resp, "error", BAD_TRANSPORT_MSG);
        else if (dup_name) cJSON_AddStringToObject(resp, "error", DUP_NAME_MSG);
        send_cjson_resp(client_fd, save_failed ? 500 : (bad_transport || dup_name) ? 400 : 200, resp);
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
        }
        int saved_count = 0;
        int success = 0;
        int save_failed = 0; /* the device was updated but devices.json could not be written */
        int too_large = 0; /* devices.json would reach CONFIG_FILE_MAX_BYTES: nothing saved */
        int bad_transport = 0; /* one command names a transport the device does not list: nothing saved */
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
                config_store_lock();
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
                                    int is_ble_cmd = (strncmp(raw_data, BLE_ADV_KEYCODE_PREFIX, BLE_ADV_KEYCODE_PREFIX_LEN) == 0);
                                    int is_plugin_cmd = dev_has_plugin || (strncmp(raw_data, "PLUGIN:", 7) == 0 || strncmp(raw_data, "plugin:", 7) == 0);

                                    cJSON *cmd_match = NULL;
                                    cJSON *ci = NULL;
                                    cJSON_ArrayForEach(ci, cmds) {
                                        cJSON *cn = cJSON_GetObjectItemCaseSensitive(ci, "name");
                                        if (cn && cJSON_IsString(cn) && cn->valuestring &&
                                            (device_is_combined(dev_item) ? command_names_same(cn->valuestring, name)
                                                                          : strcmp(cn->valuestring, name) == 0)) {
                                            cmd_match = ci;
                                            break;
                                        }
                                    }
                                    /* combined device: IR fields only on an IR command */
                                    int cmd_tr = 0;
                                    if (device_is_combined(dev_item)) {
                                        cmd_tr = combined_cmd_transport(dev_item, cmd_in, cmd_match, raw_data);
                                        if (cmd_tr < 0) {
                                            bad_transport = 1;
                                            break;
                                        }
                                        is_plugin_cmd = cmd_tr != DEV_TR_IR;
                                        if (cmd_tr == DEV_TR_IR) is_ble_cmd = 0;
                                        /* only an HTTP or TCP command goes without a code */
                                        if (!raw_data[0] && cmd_tr != DEV_TR_HTTP && cmd_tr != DEV_TR_TCP) continue;
                                    }
                                    /* the plugin's manifest (ranges, infrared alternative) only for a plugin command */
                                    int dev_is_plugin = cmd_tr ? cmd_tr == DEV_TR_PLUGIN : dev_has_plugin;
                                    if (cmd_match) {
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
                                        cmd_set_transport(cmd_match, cmd_tr);
                                        if (cmd_tr == DEV_TR_HTTP || cmd_tr == DEV_TR_TCP) copy_net_cmd_fields(cmd_in, cmd_match);
                                    } else {
                                        cJSON *new_cmd = cJSON_CreateObject();
                                        cJSON_AddStringToObject(new_cmd, "name", name);
                                        cJSON_AddStringToObject(new_cmd, "keyCode", raw_data);
                                        cJSON_AddStringToObject(new_cmd, "raw", raw_data);
                                        cmd_range_copy(new_cmd, cmd_in);
                                        cmd_set_transport(new_cmd, cmd_tr);
                                        if (cmd_tr == DEV_TR_HTTP || cmd_tr == DEV_TR_TCP) copy_net_cmd_fields(cmd_in, new_cmd);
                                        if (dev_is_plugin) cmd_ir_alt_copy(new_cmd, cmd_in);
                                        if (dev_is_plugin && (!cJSON_GetObjectItemCaseSensitive(cmd_in, "range") ||
                                                              !cmd_ir_alt_in_request(cmd_in))) {
                                            char pid[64];
                                            plugin_mgr_device_plugin_id(dev_item, pid, sizeof(pid));
                                            cJSON *dd = plugin_mgr_get_device_definition(pid);
                                            if (!cJSON_GetObjectItemCaseSensitive(cmd_in, "range")) cmd_range_fill_from_manifest(new_cmd, dd);
                                            if (!cmd_ir_alt_in_request(cmd_in)) cmd_ir_alt_fill_from_manifest(new_cmd, dd);
                                            cJSON_Delete(dd);
                                        }
                                        if ((dev_is_plugin && cmd_has_ir_alt(new_cmd)) || (!is_ble_cmd && !is_plugin_cmd)) {
                                            cmd_set_ir_fields(new_cmd, jrep, jport, 1);
                                        }
                                        cJSON_AddItemToArray(cmds, new_cmd);
                                    }
                                    saved_count++;
                                }
                                if (bad_transport) break;
                                int src = config_store_save_devices(root);
                                if (src == 0) {
                                    root = NULL;
                                    success = 1;
                                } else if (src == -2) {
                                    too_large = 1;
                                } else {
                                    save_failed = 1;
                                }
                                break;
                            }
                        }
                    }
                    cJSON_Delete(root); /* NULL once the store took it */
                }
                config_store_unlock();
            }
            cJSON_Delete(p);
        }
        cJSON *resp = cJSON_CreateObject();
        cJSON_AddBoolToObject(resp, "ok", success);
        /* nothing was stored when the save failed: count only what reached the flash */
        cJSON_AddNumberToObject(resp, "count", success ? saved_count : 0);
        if (save_failed) cJSON_AddStringToObject(resp, "error", "Could not save the devices (flash full?)");
        else if (too_large) cJSON_AddStringToObject(resp, "error", "Not saved: the devices would take 1 MB or more, "
                                                    "more than the Hub can read back. Import fewer commands.");
        else if (bad_transport) cJSON_AddStringToObject(resp, "error", BAD_TRANSPORT_MSG);
        send_cjson_resp(client_fd, save_failed ? 500 : too_large ? 413 : bad_transport ? 400 : 200, resp);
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
        if (p) {
            cJSON *j_dev = cJSON_GetObjectItemCaseSensitive(p, "deviceId");
            if (!j_dev) j_dev = cJSON_GetObjectItemCaseSensitive(p, "id");
            cJSON *j_cmd = cJSON_GetObjectItemCaseSensitive(p, "command");
            if (!j_cmd) j_cmd = cJSON_GetObjectItemCaseSensitive(p, "name");

            const char *dev_id = j_dev ? (cJSON_IsString(j_dev) ? j_dev->valuestring : "") : "";
            char dev_buf[32] = {0};
            if (!dev_id[0] && j_dev && cJSON_IsNumber(j_dev)) {
                snprintf(dev_buf, sizeof(dev_buf), "%ld", (long)j_dev->valuedouble);
                dev_id = dev_buf;
            }
            const char *cmd_name = (j_cmd && cJSON_IsString(j_cmd)) ? j_cmd->valuestring : "";

            if (dev_id[0] && cmd_name[0]) {
                config_store_lock();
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
                                cJSON *cmds = cJSON_GetObjectItemCaseSensitive(dev_item, "commands");
                                if (cmds && cJSON_IsArray(cmds)) {
                                    int c_count = cJSON_GetArraySize(cmds);
                                    for (int ci = 0; ci < c_count; ci++) {
                                        cJSON *c_item = cJSON_GetArrayItem(cmds, ci);
                                        cJSON *cn = cJSON_GetObjectItemCaseSensitive(c_item, "name");
                                        if (cn && cJSON_IsString(cn) && strcmp(cn->valuestring, cmd_name) == 0) {
                                            cJSON_DeleteItemFromArray(cmds, ci);
                                            if (config_store_save_devices(root) == 0) {
                                                root = NULL;
                                                success = 1;
                                            } else {
                                                save_failed = 1;
                                            }
                                            break;
                                        }
                                    }
                                }
                                break;
                            }
                        }
                    }
                    cJSON_Delete(root); /* NULL once the store took it */
                }
                config_store_unlock();
            }
            cJSON_Delete(p);
        }
        cJSON *resp = cJSON_CreateObject();
        cJSON_AddBoolToObject(resp, "ok", success);
        if (save_failed) cJSON_AddStringToObject(resp, "error", "Could not save the devices (flash full?)");
        send_cjson_resp(client_fd, save_failed ? 500 : 200, resp);
        cJSON_Delete(resp);
        close(client_fd);
        return 1;
    }

    return 0;
}
