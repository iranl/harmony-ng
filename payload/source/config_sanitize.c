#define _GNU_SOURCE
#include "bt_adapters.h"
#include "config_sanitize.h"
#include "step_value.h"
#include "step_contract.h"
#include "step_condition.h"
#include "ha_command.h"
#include "config_store.h"
#include "cJSON.h"
#include "hw_action.h"
#include "bt_common.h"
#include "bt_identity_fields.h"
#include "json_number.h"
#include "plugin_mgr.h"
#include "cmd_range.h"
#include "cmd_ir_alt.h"
#include "cmd_icon.h"
#include "net_device.h"
#include "ble_adv_payload.h"
#include "ir_encoder.h"
#include "utf8_cut.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <strings.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdint.h>

static int input_text(const char *s) {
    if (!s || !*s || strlen(s) >= 64 || *s == ' ' || s[strlen(s)-1] == ' ') return 0;
    for (; *s; s++) if ((unsigned char)*s < 32 || *s == 127 || *s == '<' || *s == '>') return 0;
    return 1;
}

int input_index(const cJSON *inputs, const char *name) {
    const cJSON *v;
    int i = 0;
    if (!name || !cJSON_IsArray(inputs)) return -1;
    cJSON_ArrayForEach(v, inputs) {
        const char *n = cJSON_IsString(v) ? v->valuestring : cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(v, "name"));
        if (n && !strcmp(n, name)) return i;
        i++;
    }
    return -1;
}

int input_profile_valid(const cJSON *p) {
    const char *mode = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(p, "mode"));
    const cJSON *v;
    if (!cJSON_IsObject(p) || !mode) return 0;
    int cycle = !strcmp(mode, "cycle");
    if (!cycle && strcmp(mode, "fixed") && strcmp(mode, "current")) return 0;
    if (!cJSON_HasObjectItem(p, "next")) return 0;
    if (!cycle && !cJSON_HasObjectItem(p, "open")) return 0;
    cJSON_ArrayForEach(v, p) {
        const char *k = v->string;
        if (!k || cJSON_GetObjectItemCaseSensitive(p, k) != v) return 0;
        if (!strcmp(k, "mode")) continue;
        if (!strcmp(k, "menuDelayMs") || !strcmp(k, "stepDelayMs")) {
            if (!cJSON_IsNumber(v) || v->valueint != v->valuedouble || v->valueint < 100 || v->valueint > 5000) return 0;
        } else if (!strcmp(k, "next") || (!cycle && (!strcmp(k, "open") || !strcmp(k, "confirm"))) ||
                   (!strcmp(mode, "current") && !strcmp(k, "previous"))) {
            if (!input_text(cJSON_GetStringValue(v))) return 0;
        } else return 0;
    }
    return 1;
}

int input_targets_valid(const cJSON *targets) {
    if (!cJSON_IsObject(targets)) return 0;
    int count = 0;
    const cJSON *item;
    cJSON_ArrayForEach(item, targets) {
        if (++count > MAX_INPUT_TARGETS || !input_text(item->string) || strlen(item->string) >= 32 ||
            !input_text(cJSON_GetStringValue(item)) || cJSON_GetObjectItemCaseSensitive(targets, item->string) != item)
            return 0;
    }
    return 1;
}

/* Names end up in HTML (both web UIs, Home Assistant cards, other clients): keep '<', '>'
 * and control characters out of them, so a name can never become markup. Every other
 * character is kept. A name longer than out holds is cut on a UTF-8 character. Returns out. */
static const char *clean_display_name(const char *in, char *out, size_t out_sz) {
    size_t j = 0;
    if (!out || out_sz == 0) return "";
    for (const unsigned char *p = (const unsigned char *)(in ? in : ""); *p && j + 1 < out_sz; p++) {
        if (*p == '<' || *p == '>' || *p < 0x20 || *p == 0x7f) continue;
        out[j++] = (char)*p;
    }
    /* out is full (the name was cut, or fills it exactly): end on a whole character, which also
     * heals a name an older cut split */
    if (j + 1 == out_sz) j = utf8_cut_len(out, j);
    out[j] = '\0';
    return out;
}

/* Two command names are the same command for the sender: equal once cleaned as the sanitizer
 * stores them (clean_display_name), case ignored (hw_action.c looks a command up that way) */
int command_names_same(const char *a, const char *b) {
    char ca[128], cb[128];
    clean_display_name(a, ca, sizeof(ca));
    clean_display_name(b, cb, sizeof(cb));
    return ca[0] && strcasecmp(ca, cb) == 0;
}

/* How many of the device's commands carry this name (command_names_same) */
int device_command_name_count(const cJSON *dev, const char *name) {
    int n = 0;
    const cJSON *c = NULL;
    const cJSON *cmds = dev ? cJSON_GetObjectItemCaseSensitive(dev, "commands") : NULL;
    cJSON_ArrayForEach(c, (cJSON_IsArray(cmds) ? cmds : NULL)) {
        const cJSON *cn = cJSON_GetObjectItemCaseSensitive(c, "name");
        if (cJSON_IsString(cn) && command_names_same(cn->valuestring, name)) n++;
    }
    return n;
}

/* Valid command id: 1..15 chars of [A-Za-z0-9_-] so it fits all step/key/queue buffers */
int command_id_ok(const char *id) {
    if (!id || !id[0]) return 0;
    size_t n = 0;
    for (const char *p = id; *p; p++, n++) {
        char ch = *p;
        if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
              (ch >= '0' && ch <= '9') || ch == '_' || ch == '-')) return 0;
    }
    return n >= 1 && n <= 15;
}

/* Generate a short unique command id ("c_<8-hex>") not present in cmds */
void command_id_generate(const cJSON *cmds, char *out, size_t out_sz) {
    if (!out || out_sz == 0) return;
    out[0] = '\0';
    for (int attempt = 0; attempt < 64; attempt++) {
        uint32_t r = 0;
        int fd = open("/dev/urandom", O_RDONLY);
        if (fd >= 0) {
            ssize_t n = read(fd, &r, sizeof(r));
            close(fd);
            if (n != (ssize_t)sizeof(r)) r = 0;
        }
        if (r == 0) {
            static uint32_t s_seq = 0;
            s_seq = s_seq * 1664525u + 1013904223u + (uint32_t)getpid();
            r = s_seq ^ (uint32_t)rand();
        }
        snprintf(out, out_sz, "c_%08x", (unsigned)r);
        int dup = 0;
        const cJSON *c = NULL;
        cJSON_ArrayForEach(c, (cJSON_IsArray(cmds) ? cmds : NULL)) {
            const cJSON *cid = cJSON_GetObjectItemCaseSensitive(c, "id");
            if (cJSON_IsString(cid) && strcmp(cid->valuestring, out) == 0) {
                dup = 1;
                break;
            }
        }
        if (!dup) return;
    }
}

static const cJSON *find_macro_target_cmd(const cJSON *cmds, const char *cid, const char *cname,
                                          const char *tr, const char *plug) {
    if (!cJSON_IsArray(cmds)) return NULL;
    if (cid && cid[0]) {
        const cJSON *c = NULL;
        cJSON_ArrayForEach(c, cmds) {
            const char *id = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(c, "id"));
            if (id && strcmp(id, cid) == 0) return c;
        }
    }
    if (!cname || !cname[0]) return NULL;
    const cJSON *c = NULL;
    cJSON_ArrayForEach(c, cmds) {
        const char *n = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(c, "name"));
        if (!n || !command_names_same(n, cname)) continue;
        /* only a Combined device's commands name a transport (and plugin): on any other device the
         * command goes over the device's one, whatever the step says ("transport": "plugin" in a
         * plugin's manifest) */
        const char *ct = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(c, "transport"));
        if (!ct || !ct[0]) return c;
        if (tr && tr[0] && strcasecmp(ct, tr) != 0) continue;
        if (plug && plug[0]) {
            const char *cp = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(c, "plugin"));
            if (!cp || strcmp(cp, plug) != 0) continue;
        }
        return c;
    }
    return NULL;
}

int sanitize_macro_steps(const cJSON *cmds, const cJSON *raw_steps, cJSON *out_steps,
                         const char *self_id, char *err, size_t err_sz) {
    if (err && err_sz) err[0] = '\0';
    if (!cJSON_IsArray(raw_steps)) {
        if (err && err_sz) snprintf(err, err_sz, "macroSteps must be an array");
        return -1;
    }
    int count = 0;
    const cJSON *s = NULL;
    cJSON_ArrayForEach(s, raw_steps) {
        if (!cJSON_IsObject(s)) {
            if (err && err_sz) { snprintf(err, err_sz, "macro step must be an object"); return -1; }
            continue;
        }
        if (count >= MACRO_STEPS_MAX) {
            if (err && err_sz) { snprintf(err, err_sz, "macroSteps exceeds maximum of %d steps", MACRO_STEPS_MAX); return -1; }
            break;
        }
        const char *tstr = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(s, "type"));
        const cJSON *j_delay = cJSON_GetObjectItemCaseSensitive(s, "delay");
        int delay_val = 0;
        if (cJSON_IsNumber(j_delay)) delay_val = json_number_int(j_delay, 0, STEP_DELAY_MAX_MS, 0);
        else if (cJSON_IsString(j_delay) && j_delay->valuestring) delay_val = atoi(j_delay->valuestring);
        if (delay_val < 0) delay_val = 0;
        if (delay_val > STEP_DELAY_MAX_MS) delay_val = STEP_DELAY_MAX_MS;

        const char *cid = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(s, "commandId"));
        const char *cname = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(s, "command"));
        if ((tstr && strcasecmp(tstr, "delay") == 0) || ((!cid || !cid[0]) && (!cname || !cname[0]) && delay_val > 0)) {
            if (delay_val <= 0) delay_val = 500;
            if (out_steps) {
                cJSON *cs = cJSON_CreateObject();
                cJSON_AddStringToObject(cs, "type", "delay");
                cJSON_AddNumberToObject(cs, "delay", delay_val);
                cJSON_AddItemToArray(out_steps, cs);
            }
            count++;
            continue;
        }
        const char *tr = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(s, "transport"));
        const char *plug = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(s, "plugin"));
        const cJSON *tgt = find_macro_target_cmd(cmds, cid, cname, tr, plug);
        if (!tgt) {
            if (err && err_sz) {
                snprintf(err, err_sz, "macro step references unknown command '%s'",
                         (cname && cname[0]) ? cname : (cid ? cid : ""));
                return -1;
            }
            /* the steps after a stopOnError step are not to run without it */
            int guard = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(s, "stopOnError"));
            fprintf(stderr, "[!] Config: macro step left out%s, the device has no command '%s'\n",
                    guard ? " (stopOnError: with the steps after it)" : "",
                    (cname && cname[0]) ? cname : (cid ? cid : ""));
            if (guard) break;
            continue;
        }
        const char *tid = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(tgt, "id"));
        const char *tname = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(tgt, "name"));
        if ((self_id && self_id[0] && tid && strcmp(self_id, tid) == 0) || device_command_is_macro(tgt)) {
            if (err && err_sz) {
                snprintf(err, err_sz, "macro step cannot call another macro ('%s')", tname ? tname : "");
                return -1;
            }
            if (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(s, "stopOnError"))) break; /* as above */
            continue;
        }
        const cJSON *j_hold = cJSON_GetObjectItemCaseSensitive(s, "hold");
        int hold_val = 0;
        if (cJSON_IsNumber(j_hold)) hold_val = json_number_int(j_hold, 0, HW_HOLD_MAX_MS, 0);
        else if (cJSON_IsString(j_hold) && j_hold->valuestring) hold_val = atoi(j_hold->valuestring);
        if (hold_val < 0) hold_val = 0;
        if (hold_val > HW_HOLD_MAX_MS) hold_val = HW_HOLD_MAX_MS;

        if (out_steps) {
            cJSON *cs = cJSON_CreateObject();
            cJSON_AddStringToObject(cs, "type", "command");
            if (tid && tid[0]) cJSON_AddStringToObject(cs, "commandId", tid);
            if (tname && tname[0]) cJSON_AddStringToObject(cs, "command", tname);
            const char *ttr = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(tgt, "transport"));
            if (ttr && ttr[0]) cJSON_AddStringToObject(cs, "transport", ttr);
            const char *tplug = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(tgt, "plugin"));
            if (tplug && tplug[0]) cJSON_AddStringToObject(cs, "plugin", tplug);
            if (hold_val > 0) cJSON_AddNumberToObject(cs, "hold", hold_val);
            if (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(s, "stopOnError"))) {
                cJSON_AddBoolToObject(cs, "stopOnError", 1);
            }
            cJSON_AddItemToArray(out_steps, cs);
        }
        count++;
    }
    if (count == 0 && err && err_sz) {
        snprintf(err, err_sz, "macroSteps must contain at least one valid step");
        return -1;
    }
    return count;
}

/* Return 1 when two commands on dev occupy the same (name, transport, plugin) slot. */
int command_same_slot(const cJSON *dev, const cJSON *a, const cJSON *b) {
    if (!a || !b) return 0;
    const cJSON *an = cJSON_GetObjectItemCaseSensitive(a, "name");
    const cJSON *bn = cJSON_GetObjectItemCaseSensitive(b, "name");
    if (!cJSON_IsString(an) || !cJSON_IsString(bn)) return 0;
    if (!command_names_same(an->valuestring, bn->valuestring)) return 0;
    if (!device_is_combined(dev)) return 1;
    int ta = device_command_transport(dev, a);
    int tb = device_command_transport(dev, b);
    if (ta != tb) return 0;
    if (ta == DEV_TR_PLUGIN) {
        char pa[64] = {0}, pb[64] = {0};
        int ha = device_command_plugin_id(dev, a, pa, sizeof(pa));
        int hb = device_command_plugin_id(dev, b, pb, sizeof(pb));
        if (ha && hb && strcmp(pa, pb) != 0) return 0;
    }
    return 1;
}

/* Another command of dev in cmd's own (name, transport, plugin) slot: its name copied into dup,
 * returns 1. A pair elsewhere on the device does not count (command-save, API.md 3.5). */
int device_command_slot_shared(const cJSON *dev, const cJSON *cmd, char *dup, size_t dup_sz) {
    const cJSON *o = NULL;
    const cJSON *cmds = dev && cmd ? cJSON_GetObjectItemCaseSensitive(dev, "commands") : NULL;
    cJSON_ArrayForEach(o, (cJSON_IsArray(cmds) ? cmds : NULL)) {
        if (o != cmd && command_same_slot(dev, cmd, o)) {
            clean_display_name(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(o, "name")), dup, dup_sz);
            return 1;
        }
    }
    return 0;
}

/* A name two of the device's commands share in the same (transport, plugin) slot: copied into dup, returns 1 */
int device_commands_duplicate(const cJSON *dev, char *dup, size_t dup_sz) {
    const cJSON *c = NULL;
    const cJSON *cmds = dev ? cJSON_GetObjectItemCaseSensitive(dev, "commands") : NULL;
    cJSON_ArrayForEach(c, (cJSON_IsArray(cmds) ? cmds : NULL)) {
        const cJSON *cn = cJSON_GetObjectItemCaseSensitive(c, "name");
        if (!cJSON_IsString(cn)) continue;
        for (const cJSON *o = c->next; o; o = o->next) {
            if (command_same_slot(dev, c, o)) {
                clean_display_name(cn->valuestring, dup, dup_sz);
                return 1;
            }
        }
    }
    return 0;
}

/* ---- Device inputs (docs/API.md 3.2, design section 5) ---- */

int utf8_text_ok(const char *t) {
    const unsigned char *p = (const unsigned char *)(t ? t : "");
    while (*p) {
        unsigned c = *p;
        if (c < 0x20 || c == 0x7f) return 0;
        if (c < 0x80) {
            p++;
            continue;
        }
        int n;
        unsigned cp;
        if (c >= 0xc2 && c <= 0xdf) {
            n = 1;
            cp = c & 0x1f;
        } else if (c >= 0xe0 && c <= 0xef) {
            n = 2;
            cp = c & 0x0f;
        } else if (c >= 0xf0 && c <= 0xf4) {
            n = 3;
            cp = c & 0x07;
        } else {
            return 0; /* a continuation byte first, an overlong start or past U+10FFFF */
        }
        for (int i = 1; i <= n; i++) {
            if ((p[i] & 0xc0) != 0x80) return 0; /* cut, or the end of the text */
            cp = (cp << 6) | (p[i] & 0x3f);
        }
        if ((n == 2 && cp < 0x800) || (n == 3 && (cp < 0x10000 || cp > 0x10ffff)) ||
            (cp >= 0xd800 && cp <= 0xdfff) || cp < 0xa0)
            return 0; /* overlong, past U+10FFFF, a surrogate, a C1 control character */
        p += n + 1;
    }
    return 1;
}

/* The first command of the device the sender would match by this name, or NULL */
static const cJSON *device_command_matching(const cJSON *dev, const char *name) {
    const cJSON *c = NULL;
    cJSON_ArrayForEach(c, cJSON_GetObjectItemCaseSensitive(dev, "commands")) {
        const char *cn = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(c, "name"));
        if (cn && command_names_same(cn, name)) return c;
    }
    return NULL;
}

/* src cut to at most max bytes at a character boundary, into dst (an error text stays UTF-8) */
static const char *utf8_cut(char *dst, size_t dst_sz, const char *src, size_t max) {
    size_t n = strlen(src);
    if (n > max) n = max;
    if (n >= dst_sz) n = dst_sz - 1;
    while (n > 0 && ((unsigned char)src[n] & 0xC0) == 0x80) n--; /* src[n] continues a character */
    memcpy(dst, src, n);
    dst[n] = '\0';
    return dst;
}

/* One entry of a list; prev: the entries kept before it (for the unique name rule). NULL when it
 * can be stored, with name and command (as the device stores it) in *name_out and *cmd_out; else
 * the reason, written into msg. */
static const char *input_entry_check(const cJSON *e, const cJSON *dev, const cJSON *prev,
                                     const char **name_out, const char **cmd_out, char *msg, size_t msg_sz) {
    if (!cJSON_IsObject(e)) return "must be an object with name and command";
    const char *name = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(e, "name"));
    size_t nl = name ? strlen(name) : 0;
    if (nl == 0 || nl > DEVICE_INPUT_NAME_MAX || !utf8_text_ok(name) || name[0] == ' ' || name[nl - 1] == ' ')
        return "name must be 1 to 63 bytes of UTF-8 text without control characters, and not start or end with a space";
    const cJSON *o = NULL;
    cJSON_ArrayForEach(o, prev) {
        const char *on = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(o, "name"));
        if (on && strcasecmp(on, name) == 0) return "the name is used twice (case ignored)";
    }
    const cJSON *jcmd = cJSON_GetObjectItemCaseSensitive(e, "command");
    int has_profile = input_profile_valid(cJSON_GetObjectItemCaseSensitive(dev, "inputSwitching"));
    if (!jcmd || cJSON_IsNull(jcmd) || (cJSON_IsString(jcmd) && !jcmd->valuestring[0])) {
        if (!has_profile) return "command must name a command of the device";
        *name_out = name;
        *cmd_out = NULL;
        return NULL;
    }
    const char *cmd = cJSON_GetStringValue(jcmd);
    if (!cmd) return "command must be a command name or null";
    const cJSON *c = device_command_matching(dev, cmd);
    if (!c) {
        char cut[64];
        snprintf(msg, msg_sz, "command \"%s\" is not a command of the device",
                 utf8_text_ok(cmd) ? utf8_cut(cut, sizeof(cut), cmd, 63) : "?");
        return msg;
    }
    *name_out = name;
    *cmd_out = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(c, "name"));
    return NULL;
}

static cJSON *input_entry(const char *name, const char *cmd) {
    cJSON *o = cJSON_CreateObject();
    if (!o) return NULL;
    cJSON_AddStringToObject(o, "name", name);
    if (cmd && cmd[0]) cJSON_AddStringToObject(o, "command", cmd);
    return o;
}

/* "inputs[2] \"HDMI 9\": " or "inputs[2]: " when the name cannot be shown */
static void input_entry_where(const cJSON *e, int i, char *out, size_t out_sz) {
    const char *name = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(e, "name"));
    if (name && name[0] && strlen(name) <= DEVICE_INPUT_NAME_MAX && utf8_text_ok(name))
        snprintf(out, out_sz, "inputs[%d] \"%s\"", i, name);
    else
        snprintf(out, out_sz, "inputs[%d]", i);
}

int device_inputs_check(const cJSON *inputs, const cJSON *dev, cJSON **canon, char *err, size_t err_sz) {
    *canon = NULL;
    if (!inputs || cJSON_IsNull(inputs)) return 0;
    if (!cJSON_IsArray(inputs)) {
        snprintf(err, err_sz, "inputs must be a list of {\"name\", \"command\"}, or null");
        return -1;
    }
    int n = cJSON_GetArraySize(inputs);
    if (n > DEVICE_INPUTS_MAX) {
        snprintf(err, err_sz, "inputs: at most %d entries (this list has %d)", DEVICE_INPUTS_MAX, n);
        return -1;
    }
    cJSON *out = cJSON_CreateArray();
    if (!out) {
        snprintf(err, err_sz, "out of memory");
        return -1;
    }
    int i = 0;
    const cJSON *e = NULL;
    cJSON_ArrayForEach(e, inputs) {
        const char *name = NULL, *cmd = NULL;
        char msg[128];
        const char *why = input_entry_check(e, dev, out, &name, &cmd, msg, sizeof(msg));
        cJSON *entry = why ? NULL : input_entry(name, cmd);
        if (!why && !entry) why = "out of memory";
        if (why) {
            char where[96];
            input_entry_where(e, i, where, sizeof(where));
            snprintf(err, err_sz, "%s: %s", where, why);
            cJSON_Delete(out);
            return -1;
        }
        cJSON_AddItemToArray(out, entry);
        i++;
    }
    *canon = out;
    return 0;
}

/* The loader's form (sanitize_devices_json): the entries that can be stored, each other one left
 * out with one log line; NULL when none is left. *changed is set when it differs from src. */
static cJSON *device_inputs_clean(const cJSON *src, const cJSON *dev, const char *dev_id, int *changed) {
    if (!src || cJSON_IsNull(src)) return NULL;
    if (!cJSON_IsArray(src)) {
        fprintf(stderr, "[!] Config: device %s: inputs is not a list, left out\n", dev_id);
        *changed = 1;
        return NULL;
    }
    cJSON *out = cJSON_CreateArray();
    if (!out) return NULL;
    int i = 0;
    const cJSON *e = NULL;
    int has_profile = input_profile_valid(cJSON_GetObjectItemCaseSensitive(dev, "inputSwitching"));
    cJSON_ArrayForEach(e, src) {
        char where[96];
        input_entry_where(e, i, where, sizeof(where));
        const char *name = NULL, *cmd = NULL;
        char msg[128];
        const char *why = cJSON_GetArraySize(out) >= DEVICE_INPUTS_MAX
                              ? "more than 32 entries"
                              : input_entry_check(e, dev, out, &name, &cmd, msg, sizeof(msg));
        if (why && why == msg && has_profile) {
            /* Command was deleted on a device with a menu profile: keep the entry without a command. */
            const char *en = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(e, "name"));
            if (en && en[0] && strlen(en) <= DEVICE_INPUT_NAME_MAX && utf8_text_ok(en) && en[0] != ' ' && en[strlen(en) - 1] != ' ') {
                fprintf(stderr, "[!] Config: device %s: %s: %s, kept without command\n", dev_id, where, why);
                name = en;
                cmd = NULL;
                why = NULL;
            }
        }
        cJSON *entry = why ? NULL : input_entry(name, cmd);
        if (entry) {
            cJSON_AddItemToArray(out, entry);
        } else {
            fprintf(stderr, "[!] Config: device %s: %s: %s, left out\n", dev_id, where,
                    why ? why : "out of memory");
        }
        i++;
    }
    if (!cJSON_Compare(out, src, 1)) *changed = 1;
    if (cJSON_GetArraySize(out) == 0) {
        cJSON_Delete(out);
        return NULL;
    }
    return out;
}

int config_devices_check_inputs(cJSON *root, char *err, size_t err_sz) {
    cJSON *dev = NULL;
    cJSON_ArrayForEach(dev, cJSON_GetObjectItemCaseSensitive(root, "devices")) {
        cJSON *in = cJSON_GetObjectItemCaseSensitive(dev, "inputs");
        if (!in) continue;
        const char *id = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(dev, "id"));
        cJSON *canon = NULL;
        char why[200];
        if (device_inputs_check(in, dev, &canon, why, sizeof(why)) != 0) {
            char cut[33];
            snprintf(err, err_sz, "device %s: %s", id && utf8_text_ok(id) ? utf8_cut(cut, sizeof(cut), id, 32) : "?", why);
            return -1;
        }
        if (canon && cJSON_GetArraySize(canon) > 0) {
            cJSON_ReplaceItemInObjectCaseSensitive(dev, "inputs", canon);
        } else {
            cJSON_Delete(canon);
            cJSON_DeleteItemFromObjectCaseSensitive(dev, "inputs");
        }
    }
    return 0;
}

/* A HomeAssistant device's input select (12.2): its first exported command of kind select whose
 * class is input, or that has no class and whose stateField is input; NULL when it has none */
static const cJSON *ha_input_select(const cJSON *dev) {
    const cJSON *c = NULL;
    cJSON_ArrayForEach(c, cJSON_GetObjectItemCaseSensitive(dev, "commands")) {
        const char *kind = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(c, "kind"));
        if (!kind || strcmp(kind, "select") != 0) continue;
        const cJSON *ha = cJSON_GetObjectItemCaseSensitive(c, "ha");
        if (cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(ha, "exported"))) continue;
        const char *cls = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(c, "class"));
        const char *sf = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(c, "stateField"));
        if (cls ? strcmp(cls, "input") == 0 : (sf && strcmp(sf, "input") == 0)) {
            if (cJSON_IsString(cJSON_GetObjectItemCaseSensitive(c, "name"))) return c;
        }
    }
    return NULL;
}

cJSON *device_inputs_view(const cJSON *dev) {
    if (!dev) return NULL;
    if (device_is_home_assistant(dev)) {
        const cJSON *sel = ha_input_select(dev);
        const cJSON *opts = sel ? cJSON_GetObjectItemCaseSensitive(sel, "options") : NULL;
        if (!cJSON_IsArray(opts) || cJSON_GetArraySize(opts) == 0) return NULL;
        const char *cmd = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(sel, "name"));
        cJSON *out = cJSON_CreateArray();
        const cJSON *o = NULL;
        cJSON_ArrayForEach(o, opts) {
            if (!out) break;
            if (cJSON_IsString(o)) cJSON_AddItemToArray(out, input_entry(o->valuestring, cmd));
        }
        if (out && cJSON_GetArraySize(out) == 0) {
            cJSON_Delete(out);
            return NULL;
        }
        return out;
    }
    const cJSON *in = cJSON_GetObjectItemCaseSensitive(dev, "inputs");
    if (!cJSON_IsArray(in) || cJSON_GetArraySize(in) == 0) return NULL;
    return cJSON_Duplicate(in, 1);
}

const char *device_inputs_find(const cJSON *dev, const char *name) {
    if (!dev || !name || !name[0]) return NULL;
    /* the exact name first: Home Assistant options may differ only in case */
    for (int exact = 1; exact >= 0; exact--) {
        if (device_is_home_assistant(dev)) {
            const cJSON *sel = ha_input_select(dev);
            const cJSON *o = NULL;
            cJSON_ArrayForEach(o, (sel ? cJSON_GetObjectItemCaseSensitive(sel, "options") : NULL)) {
                if (cJSON_IsString(o) && (exact ? strcmp(o->valuestring, name) : strcasecmp(o->valuestring, name)) == 0)
                    return o->valuestring;
            }
            continue;
        }
        const cJSON *e = NULL;
        cJSON_ArrayForEach(e, cJSON_GetObjectItemCaseSensitive(dev, "inputs")) {
            const char *n = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(e, "name"));
            if (n && (exact ? strcmp(n, name) : strcasecmp(n, name)) == 0) return n;
        }
    }
    return NULL;
}

int device_inputs_present(const cJSON *dev) {
    if (!dev) return 0;
    if (device_is_home_assistant(dev)) {
        const cJSON *sel = ha_input_select(dev);
        const cJSON *o = NULL;
        cJSON_ArrayForEach(o, (sel ? cJSON_GetObjectItemCaseSensitive(sel, "options") : NULL)) {
            if (cJSON_IsString(o)) return 1;
        }
        return 0;
    }
    const cJSON *in = cJSON_GetObjectItemCaseSensitive(dev, "inputs");
    return cJSON_IsArray(in) && cJSON_GetArraySize(in) > 0;
}

int device_inputs_follow_renames(cJSON *dev, const cJSON *cmds_before) {
    int changed = 0;
    cJSON *e = NULL;
    cJSON_ArrayForEach(e, cJSON_GetObjectItemCaseSensitive(dev, "inputs")) {
        const char *cmd = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(e, "command"));
        if (!cmd) continue;
        /* the command the entry named before the save, by name, then the command with the same id
         * now (a swap of two names keeps the entry on its command); no id before or now: by name */
        const char *id = NULL;
        const cJSON *b = NULL;
        cJSON_ArrayForEach(b, cmds_before) {
            const char *bn = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(b, "name"));
            if (bn && command_names_same(bn, cmd)) {
                id = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(b, "id"));
                break;
            }
        }
        if (!id || !id[0]) continue;
        const cJSON *c = NULL;
        cJSON_ArrayForEach(c, cJSON_GetObjectItemCaseSensitive(dev, "commands")) {
            const char *cid = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(c, "id"));
            const char *cn = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(c, "name"));
            if (cid && cn && cn[0] && strcmp(cid, id) == 0) {
                if (strcmp(cn, cmd) != 0) {
                    cJSON_ReplaceItemInObjectCaseSensitive(e, "command", cJSON_CreateString(cn));
                    changed++;
                }
                break;
            }
        }
    }
    return changed;
}

int config_devices_have_input_views(const cJSON *root) {
    const cJSON *dev = NULL;
    cJSON_ArrayForEach(dev, cJSON_GetObjectItemCaseSensitive(root, "devices")) {
        if (!device_is_home_assistant(dev)) continue;
        const cJSON *sel = ha_input_select(dev);
        if (sel && cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(sel, "options")) > 0) return 1;
    }
    return 0;
}

int config_devices_add_input_views(cJSON *root) {
    int n = 0;
    cJSON *dev = NULL;
    cJSON_ArrayForEach(dev, cJSON_GetObjectItemCaseSensitive(root, "devices")) {
        if (!device_is_home_assistant(dev)) continue;
        cJSON *v = device_inputs_view(dev);
        if (!v) continue;
        cJSON_DeleteItemFromObjectCaseSensitive(dev, "inputs");
        cJSON_AddItemToObject(dev, "inputs", v);
        n++;
    }
    return n;
}

/* The device list as the read routes send it, without copying the shared tree: a new tree of
 * cJSON references to root's items, where each HomeAssistant device with a view is a new object
 * of references to its fields plus its "inputs" view. cJSON_Delete() of the result frees only the
 * new nodes; root must stay alive (the caller holds its snapshot) while the result is used. */
cJSON *config_devices_with_input_views(const cJSON *root) {
    cJSON *out = cJSON_CreateObject();
    if (!out) return NULL;
    const cJSON *item = NULL;
    cJSON_ArrayForEach(item, root) {
        if (!item->string) continue;
        if (strcmp(item->string, "devices") != 0 || !cJSON_IsArray(item)) {
            if (!cJSON_AddItemReferenceToObject(out, item->string, (cJSON *)item)) goto fail;
            continue;
        }
        cJSON *devs = cJSON_AddArrayToObject(out, "devices");
        if (!devs) goto fail;
        const cJSON *dev = NULL;
        cJSON_ArrayForEach(dev, item) {
            cJSON *view = device_is_home_assistant(dev) ? device_inputs_view(dev) : NULL;
            if (!view) {
                if (!cJSON_AddItemReferenceToArray(devs, (cJSON *)dev)) goto fail;
                continue;
            }
            cJSON *d = cJSON_CreateObject();
            if (!d) {
                cJSON_Delete(view);
                goto fail;
            }
            cJSON_AddItemToArray(devs, d);
            const cJSON *f = NULL;
            cJSON_ArrayForEach(f, dev) {
                if (f->string && strcmp(f->string, "inputs") != 0 && !cJSON_AddItemReferenceToObject(d, f->string, (cJSON *)f)) {
                    cJSON_Delete(view);
                    goto fail;
                }
            }
            cJSON_AddItemToObject(d, "inputs", view);
        }
    }
    return out;
fail:
    cJSON_Delete(out);
    return NULL;
}

/* ---- HTTP and TCP devices (net_device.h) ---- */

static const char *net_str(const cJSON *o, const char *key) {
    const cJSON *j = cJSON_GetObjectItemCaseSensitive(o, key);
    return cJSON_IsString(j) && j->valuestring ? j->valuestring : NULL;
}

/* Text without control characters (newlines too when !multiline), at most max bytes */
static int net_text_ok(const char *s, size_t max, int multiline) {
    if (!s || strlen(s) > max) return 0;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        if (*p == 0x7f) return 0;
        if (*p < 0x20 && !(*p == '\t' || (multiline && (*p == '\n' || *p == '\r')))) return 0;
    }
    return 1;
}

/* Host name, IPv4 or IPv6 address: letters, digits, '.', '-', '_', ':'. Not the Hub itself
 * (loopback: a device there would let a device test call the Hub's own API as admin), and not
 * starting with '-' (hub_fetch would read it as an option). */
int net_host_valid(const char *h) {
    size_t n = h ? strlen(h) : 0;
    if (n == 0 || n > 253 || h[0] == '-') return 0;
    if (strcasecmp(h, "localhost") == 0 || strcasecmp(h, "localhost.") == 0 || strncmp(h, "127.", 4) == 0 ||
            strcmp(h, "::1") == 0 || strcmp(h, "0.0.0.0") == 0 || strcmp(h, "::") == 0) {
#ifdef TEST_HARNESS
        /* the host tests run their devices on 127.0.0.1 and name their ports in
         * HARMONY_TEST_NET_LOOPBACK_PORTS; net_action.c checks the port of every send */
        const char *tp = getenv("HARMONY_TEST_NET_LOOPBACK_PORTS");
        if (!(tp && tp[0] && strcmp(h, "127.0.0.1") == 0))
#endif
        return 0;
    }
    for (const char *p = h; *p; p++) {
        if (!isalnum((unsigned char)*p) && *p != '.' && *p != '-' && *p != '_' && *p != ':') return 0;
    }
    return 1;
}

/* An HTTP header name (RFC 9110 token); the client sets Host, Connection, Content-Length */
int net_header_name_ok(const char *n) {
    size_t len = n ? strlen(n) : 0;
    if (len == 0 || len > 64) return 0;
    if (strcasecmp(n, "Host") == 0 || strcasecmp(n, "Connection") == 0 ||
            strcasecmp(n, "Content-Length") == 0 || strcasecmp(n, "Transfer-Encoding") == 0) return 0;
    for (const char *p = n; *p; p++) {
        if (!isalnum((unsigned char)*p) && !strchr("!#$%&'*+-.^_`|~", *p)) return 0;
    }
    return 1;
}

/* httpHeaders of src (a device, its "http" object or a command) as a checked copy in dst */
static void sanitize_net_headers(const cJSON *src, cJSON *dst) {
    cJSON *hdrs = cJSON_AddArrayToObject(dst, "httpHeaders");
    const cJSON *sh = cJSON_GetObjectItemCaseSensitive(src, "httpHeaders");
    const cJSON *h = NULL;
    int nh = 0;
    cJSON_ArrayForEach(h, sh) {
        const char *hn = net_str(h, "name"), *hv = net_str(h, "value");
        if (nh >= NET_MAX_HEADERS || !net_header_name_ok(hn) || !net_text_ok(hv ? hv : "", 1024, 0)) continue;
        cJSON *o = cJSON_CreateObject();
        cJSON_AddStringToObject(o, "name", hn);
        cJSON_AddStringToObject(o, "value", hv ? hv : "");
        cJSON_AddItemToArray(hdrs, o);
        nh++;
    }
}

static void sanitize_net_device(const cJSON *src, cJSON *cdev, int kind) {
    const char *host = net_str(src, "netHost");
    cJSON_AddStringToObject(cdev, "netHost", net_host_valid(host) ? host : "");

    const cJSON *jtls = cJSON_GetObjectItemCaseSensitive(src, "netTls");
    int tls = cJSON_IsTrue(jtls) || (cJSON_IsNumber(jtls) && jtls->valueint == 1);
    cJSON_AddBoolToObject(cdev, "netTls", tls);

    const cJSON *jport = cJSON_GetObjectItemCaseSensitive(src, "netPort");
    int port = cJSON_IsNumber(jport) ? json_number_int(jport, 0, 65535, 0) : 0;
    if (port <= 0 && kind == NET_KIND_HTTP) port = tls ? 443 : 80;
    cJSON_AddNumberToObject(cdev, "netPort", port > 0 ? port : 0);

    const char *verify = net_str(src, "netTlsVerify");
    if (!verify || (strcmp(verify, "pin") != 0 && strcmp(verify, "insecure") != 0)) verify = "verify";
    cJSON_AddStringToObject(cdev, "netTlsVerify", verify);

    const cJSON *jto = cJSON_GetObjectItemCaseSensitive(src, "netTimeoutMs");
    int to = cJSON_IsNumber(jto) ? json_number_int(jto, 0, NET_TIMEOUT_MAX_MS, NET_TIMEOUT_DEFAULT_MS)
                                 : NET_TIMEOUT_DEFAULT_MS;
    if (to < NET_TIMEOUT_MIN_MS) to = NET_TIMEOUT_MIN_MS;
    cJSON_AddNumberToObject(cdev, "netTimeoutMs", to);

    if (kind == NET_KIND_TCP) {
        /* absent means 0 (close at once): only a delay is stored */
        const cJSON *jcd = cJSON_GetObjectItemCaseSensitive(src, "tcpCloseDelayMs");
        int cd = cJSON_IsNumber(jcd) ? json_number_int(jcd, 0, NET_CLOSE_DELAY_MAX_MS, 0) : 0;
        if (cd > 0) cJSON_AddNumberToObject(cdev, "tcpCloseDelayMs", cd);
        return;
    }
    if (kind != NET_KIND_HTTP) return;

    sanitize_net_headers(src, cdev);

    const char *auth = net_str(src, "httpAuthType");
    if (!auth || (strcmp(auth, "basic") != 0 && strcmp(auth, "bearer") != 0)) auth = "none";
    cJSON_AddStringToObject(cdev, "httpAuthType", auth);
    const char *user = net_str(src, "httpUser");
    const char *pass = net_str(src, "httpPassword");
    const char *token = net_str(src, "httpToken");
    /* Credentials of the other auth types are dropped: only the chosen one is stored */
    if (strcmp(auth, "basic") == 0) {
        cJSON_AddStringToObject(cdev, "httpUser", net_text_ok(user, 128, 0) && !strchr(user, ':') ? user : "");
        cJSON_AddStringToObject(cdev, "httpPassword", net_text_ok(pass, 256, 0) ? pass : "");
    } else if (strcmp(auth, "bearer") == 0) {
        cJSON_AddStringToObject(cdev, "httpToken", net_text_ok(token, 1024, 0) ? token : "");
    }
}

static void set_string(cJSON *o, const char *key, const char *val) {
    if (cJSON_GetObjectItemCaseSensitive(o, key))
        cJSON_ReplaceItemInObjectCaseSensitive(o, key, cJSON_CreateString(val));
    else
        cJSON_AddStringToObject(o, key, val);
}

static int hex_payload_ok(const char *s) {
    int digits = 0;
    for (const char *p = s; *p; p++) {
        if (isxdigit((unsigned char)*p)) digits++;
        else if (*p != ' ' && *p != ':') return 0;
    }
    return digits > 0 && digits % 2 == 0;
}

static void sanitize_net_command(const cJSON *src, cJSON *ccmd, int kind, const char *name) {
    char kc[160];
    snprintf(kc, sizeof(kc), "%s:%s", kind == NET_KIND_HTTP ? "HTTP" : "TCP", name);
    set_string(ccmd, "keyCode", kc);
    set_string(ccmd, "raw", kc);
    if (kind == NET_KIND_HTTP) {
        static const char *const methods[] = { "GET", "POST", "PUT", "PATCH", "DELETE", "HEAD", NULL };
        const char *m = net_str(src, "httpMethod");
        const char *method = "GET";
        for (int i = 0; m && methods[i]; i++) {
            if (strcasecmp(m, methods[i]) == 0) method = methods[i];
        }
        cJSON_AddStringToObject(ccmd, "httpMethod", method);
        const char *path = net_str(src, "httpPath");
        int path_ok = path && path[0] == '/' && net_text_ok(path, 1024, 0) && !strchr(path, ' ');
        cJSON_AddStringToObject(ccmd, "httpPath", path_ok ? path : "/");
        const char *body = net_str(src, "httpBody");
        cJSON_AddStringToObject(ccmd, "httpBody", net_text_ok(body, NET_BODY_MAX, 1) ? body : "");
        const char *ct = net_str(src, "httpContentType");
        cJSON_AddStringToObject(ccmd, "httpContentType", net_text_ok(ct, 128, 0) ? ct : "");
        /* headers of this command only (a SOAPACTION per action); they win over the device's */
        const cJSON *ch = cJSON_GetObjectItemCaseSensitive(src, "httpHeaders");
        if (cJSON_GetArraySize(ch) > 0) sanitize_net_headers(src, ccmd);
    } else {
        const char *fmt = net_str(src, "tcpFormat");
        int hex = fmt && strcmp(fmt, "hex") == 0;
        const char *pl = net_str(src, "tcpPayload");
        int ok = hex ? (pl && strlen(pl) <= NET_BODY_MAX * 3 && hex_payload_ok(pl))
                     : net_text_ok(pl, NET_BODY_MAX, 1);
        cJSON_AddStringToObject(ccmd, "tcpFormat", hex ? "hex" : "text");
        cJSON_AddStringToObject(ccmd, "tcpPayload", ok ? pl : "");
    }
}

/* GET /api/devices and /api/inventory: stored secrets as "" plus has* flags. Returns the
 * number of devices changed (0: nothing to hide, the caller can send the original). */
int config_mask_device_secrets(cJSON *root) {
    int changed = 0;
    cJSON *devs = root ? cJSON_GetObjectItemCaseSensitive(root, "devices") : NULL;
    cJSON *d = NULL;
    cJSON_ArrayForEach(d, devs) {
        static const char *const keys[][2] = { { "httpPassword", "hasHttpPassword" },
                                               { "httpToken", "hasHttpToken" } };
        /* the device itself, and the "http" object of a combined device */
        cJSON *objs[2] = { d, cJSON_GetObjectItemCaseSensitive(d, "http") };
        for (int o = 0; o < 2; o++) {
            if (!cJSON_IsObject(objs[o])) continue;
            for (int i = 0; i < 2; i++) {
                const char *v = net_str(objs[o], keys[i][0]);
                if (!v) continue;
                int has = v[0] != '\0';
                set_string(objs[o], keys[i][0], "");
                cJSON_AddBoolToObject(objs[o], keys[i][1], has);
                changed++;
            }
        }
    }
    return changed;
}

int config_devices_have_secrets(const cJSON *root) {
    const cJSON *devs = root ? cJSON_GetObjectItemCaseSensitive(root, "devices") : NULL;
    const cJSON *d = NULL;
    cJSON_ArrayForEach(d, devs) {
        const cJSON *h = cJSON_GetObjectItemCaseSensitive(d, "http");
        if (net_str(d, "httpPassword") || net_str(d, "httpToken") ||
                net_str(h, "httpPassword") || net_str(h, "httpToken")) return 1;
    }
    return 0;
}

/* Sanitize devices JSON:
 * 1. Ensure canonical {"devices": [...]} structure
 * 2. Normalize and validate fields to clean camelCase canonical schema
 * 3. Normalize commands and power sequences
 */
_Static_assert(PRESS_MIN_REPEATS_MAX == IR_PRESS_MIN_REPEATS_MAX, "the sender's limit of pressMinRepeats");

int press_min_repeats_value(const cJSON *j, int *out) {
    double v;
    if (!j || cJSON_IsNull(j)) return 0;
    if (cJSON_IsNumber(j)) {
        v = j->valuedouble;
    } else if (cJSON_IsString(j) && j->valuestring) {
        const char *t = j->valuestring;
        while (isspace((unsigned char)*t)) t++;
        if (!*t) return 0;
        char *end = NULL;
        long l = strtol(t, &end, 10);
        while (end && isspace((unsigned char)*end)) end++;
        if (!end || end == t || *end) return -1;
        v = (double)l;
    } else {
        return -1;
    }
    if (v != v) return -1; /* NaN */
    if (v < 0) return 0;
    if (out) *out = v > PRESS_MIN_REPEATS_MAX ? PRESS_MIN_REPEATS_MAX : (int)v;
    return 1;
}

/* A HomeAssistant device (docs/API.md 12.3): what the catalog wrote and the fields a save may
 * change, nothing else; its commands keep id, name and the catalog's fields. */
static void ha_keep(const cJSON *src, cJSON *dst, const char *const *keys) {
    for (int i = 0; keys[i]; i++) {
        const cJSON *v = cJSON_GetObjectItemCaseSensitive(src, keys[i]);
        if (v) cJSON_AddItemToObject(dst, keys[i], cJSON_Duplicate(v, 1));
    }
}

static cJSON *sanitize_ha_device(const cJSON *src, const char *id, int *changed, int for_import) {
    static const char *const dev_keys[] = {
        "name", "type", "source", "group", "area", "stateSource", "ha", "icon", "hideOnRemote",
        "hideInDevicesTab", "isPowerAlwaysOn", "powerOnDelay", "interDeviceDelay", "interKeyDelay",
        "powerOnSequence", "powerOffSequence", "linkedDevices", NULL
    };
    static const char *const cmd_keys[] = {
        "name", "label", "transport", "kind", "options", "class", "stateField", "range", "step", "unit", "by", "ha", NULL
    };
    cJSON *d = cJSON_CreateObject();
    cJSON_AddStringToObject(d, "id", id);
    ha_keep(src, d, dev_keys);
    /* On load/save repair a missing or non-string name to id; on /import leave it as sent so
     * import_take() refuses it with 400 (12.3). */
    if (!for_import && !cJSON_IsString(cJSON_GetObjectItemCaseSensitive(d, "name"))) {
        cJSON_DeleteItemFromObjectCaseSensitive(d, "name");
        cJSON_AddStringToObject(d, "name", id);
    }
    cJSON *jpod = cJSON_GetObjectItemCaseSensitive(d, "powerOnDelay");
    if (jpod) {
        int pod = cJSON_IsNumber(jpod) ? json_number_int(jpod, -1, POWER_ON_DELAY_MAX_MS, 0)
                                       : (cJSON_IsString(jpod) ? atoi(jpod->valuestring) : 0);
        if (pod < 0) pod = 0;
        if (pod > POWER_ON_DELAY_MAX_MS) pod = POWER_ON_DELAY_MAX_MS;
        cJSON_ReplaceItemInObjectCaseSensitive(d, "powerOnDelay", cJSON_CreateNumber(pod));
    }
    cJSON *seqs[2] = { cJSON_GetObjectItemCaseSensitive(d, "powerOnSequence"),
                       cJSON_GetObjectItemCaseSensitive(d, "powerOffSequence") };
    for (int i = 0; i < 2; i++) {
        if (cJSON_IsArray(seqs[i])) sanitize_power_steps(seqs[i]);
    }
    cJSON *ccmds = cJSON_AddArrayToObject(d, "commands");
    const cJSON *c = NULL;
    cJSON_ArrayForEach(c, cJSON_GetObjectItemCaseSensitive(src, "commands")) {
        if (!cJSON_IsObject(c)) {
            *changed = 1;
            continue;
        }
        /* On /import keep a keyed command whose name is missing or not a string so import_take()
         * refuses it with 400 (12.3); on load/save drop nameless commands as before. */
        int keep_nameless = 0;
        if (for_import) {
            const cJSON *cha = cJSON_GetObjectItemCaseSensitive(c, "ha");
            const cJSON *ckey = cJSON_GetObjectItemCaseSensitive(cha, "key");
            keep_nameless = cJSON_IsString(ckey) && ckey->valuestring != NULL;
        }
        if (!cJSON_IsString(cJSON_GetObjectItemCaseSensitive(c, "name")) && !keep_nameless) {
            *changed = 1;
            continue;
        }
        cJSON *cc = cJSON_CreateObject();
        const char *cid = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(c, "id"));
        int dup = 0;
        const cJSON *prev = NULL;
        cJSON_ArrayForEach(prev, ccmds) {
            const char *pid = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(prev, "id"));
            if (cid && pid && strcmp(pid, cid) == 0) dup = 1;
        }
        if (command_id_ok(cid) && !dup) {
            cJSON_AddStringToObject(cc, "id", cid);
        } else {
            char new_cid[32];
            command_id_generate(ccmds, new_cid, sizeof(new_cid));
            cJSON_AddStringToObject(cc, "id", new_cid);
            *changed = 1;
        }
        ha_keep(c, cc, cmd_keys);
        cJSON_AddItemToArray(ccmds, cc);
    }
    /* anything left out, an id given or a step cleaned: the file is written again */
    if (!cJSON_Compare(d, src, 1)) *changed = 1;
    return d;
}

/* A Combined device's command on the "ha" transport: id, name, transport and ha {device, key} */
static void sanitize_ha_command(const cJSON *src, cJSON *ccmd) {
    cJSON_AddStringToObject(ccmd, "transport", "ha");
    const cJSON *ha = cJSON_GetObjectItemCaseSensitive(src, "ha");
    const cJSON *dv = cJSON_GetObjectItemCaseSensitive(ha, "device");
    char dev_id[32] = {0};
    if (cJSON_IsString(dv) && dv->valuestring) snprintf(dev_id, sizeof(dev_id), "%s", dv->valuestring);
    else if (cJSON_IsNumber(dv)) snprintf(dev_id, sizeof(dev_id), "%ld", (long)dv->valuedouble);
    const char *key = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(ha, "key"));
    cJSON *cha = cJSON_AddObjectToObject(ccmd, "ha");
    cJSON_AddStringToObject(cha, "device", dev_id);
    cJSON_AddStringToObject(cha, "key", key ? key : "");
}

/* ---- Device state: stateSource and stateProbe (docs/API.md 13.1, 13.3) ---- */

static const char *const k_state_sources[] = { "assumed", "bt_link", "probe", "ha", "plugin" };

int state_source_from_name(const char *name) {
    for (int i = 0; name && i < (int)(sizeof(k_state_sources) / sizeof(k_state_sources[0])); i++) {
        if (strcmp(name, k_state_sources[i]) == 0) return i;
    }
    return -1;
}

const char *state_source_name(int src) {
    if (src < 0 || src >= (int)(sizeof(k_state_sources) / sizeof(k_state_sources[0]))) return "assumed";
    return k_state_sources[src];
}

static int probe_set_err(char *err, size_t err_sz, const char *msg) {
    if (err && err_sz) snprintf(err, err_sz, "%s", msg);
    return -1;
}

/* A port number: 1..65535, a whole number */
static int probe_port_ok(double v) {
    return v >= 1 && v <= 65535 && v == (double)(int)v;
}

int state_probe_parse(const cJSON *probe, state_probe_t *out, char *err, size_t err_sz) {
    state_probe_t t;
    memset(&t, 0, sizeof(t));
    if (!cJSON_IsObject(probe)) return probe_set_err(err, err_sz, "stateProbe: an object with host and port, or url");
    const cJSON *ju = cJSON_GetObjectItemCaseSensitive(probe, "url");
    if (ju) {
        if (!cJSON_IsString(ju) || !ju->valuestring) return probe_set_err(err, err_sz, "stateProbe: url must be text");
        const char *u = ju->valuestring;
        size_t ul = strlen(u);
        if (ul > STATE_PROBE_URL_MAX) return probe_set_err(err, err_sz, "stateProbe: url is longer than 255 bytes");
        if (strncasecmp(u, "http://", 7) != 0)
            return probe_set_err(err, err_sz, "stateProbe: only http:// URLs (for HTTPS, probe the port with host and port)");
        /* every byte goes into the request line: no spaces, control characters or DEL */
        for (const unsigned char *c = (const unsigned char *)u; *c; c++) {
            if (*c <= 0x20 || *c >= 0x7f) return probe_set_err(err, err_sz, "stateProbe: url has a space or a control character");
        }
        const char *a = u + 7;
        size_t alen = strcspn(a, "/?#");
        if (alen == 0 || alen > STATE_PROBE_HOST_MAX + 6) return probe_set_err(err, err_sz, "stateProbe: url has no host");
        char auth[STATE_PROBE_HOST_MAX + 8];
        memcpy(auth, a, alen);
        auth[alen] = '\0';
        if (strchr(auth, '@') || auth[0] == '[') return probe_set_err(err, err_sz, "stateProbe: url host must be a name or an IPv4 address");
        t.port = 80;
        char *colon = strrchr(auth, ':');
        if (colon) {
            *colon = '\0';
            const char *ps = colon + 1;
            if (!*ps || strspn(ps, "0123456789") != strlen(ps) || strlen(ps) > 5 || !probe_port_ok(atof(ps)))
                return probe_set_err(err, err_sz, "stateProbe: url port must be 1 to 65535");
            t.port = atoi(ps);
        }
        if (strchr(auth, ':') || !net_host_valid(auth))
            return probe_set_err(err, err_sz, "stateProbe: url host cannot be used (the Hub itself, or a character a host name cannot have)");
        snprintf(t.host, sizeof(t.host), "%.253s", auth); /* net_host_valid: at most 253 */
        const char *path = a + alen;
        if (*path == '#') path = "";
        if (*path == '?') snprintf(t.path, sizeof(t.path), "/%.*s", (int)strcspn(path, "#"), path);
        else snprintf(t.path, sizeof(t.path), "%.*s", (int)strcspn(path, "#"), *path ? path : "/");
        t.http = 1;
    } else {
        const cJSON *jh = cJSON_GetObjectItemCaseSensitive(probe, "host");
        const cJSON *jp = cJSON_GetObjectItemCaseSensitive(probe, "port");
        if (!cJSON_IsString(jh) || !jh->valuestring || !jh->valuestring[0])
            return probe_set_err(err, err_sz, "stateProbe: host is missing (or give url)");
        /* no ':': the probe resolves IPv4 only (IPv6 is off unless a plugin needs it), and a port goes in port */
        if (strchr(jh->valuestring, ':') || !net_host_valid(jh->valuestring) || strlen(jh->valuestring) > STATE_PROBE_HOST_MAX)
            return probe_set_err(err, err_sz, "stateProbe: host cannot be used (the Hub itself, an IPv6 address, a port in the host, or a character a host name cannot have)");
        if (!cJSON_IsNumber(jp) || !probe_port_ok(jp->valuedouble))
            return probe_set_err(err, err_sz, "stateProbe: port must be 1 to 65535");
        snprintf(t.host, sizeof(t.host), "%.253s", jh->valuestring);
        t.port = (int)jp->valuedouble;
    }
    if (out) *out = t;
    return 0;
}

/* The default probe target: netHost:netPort of an HTTP or TCP device, or of a combined device's
 * first http or tcp transport. 0 when there is one. */
static int default_probe_target(const cJSON *dev, state_probe_t *t) {
    const cJSON *conn = NULL;
    int http = 0; /* an HTTP connection without netPort uses 80, or 443 with TLS (3.9) */
    if (net_device_kind(dev)) {
        conn = dev;
        http = net_device_kind(dev) == NET_KIND_HTTP;
    } else if (device_is_combined(dev)) {
        const cJSON *tr = NULL;
        cJSON_ArrayForEach(tr, cJSON_GetObjectItemCaseSensitive(dev, "transports")) {
            int b = cJSON_IsString(tr) ? device_transport_bit(tr->valuestring) : 0;
            if (b == DEV_TR_HTTP || b == DEV_TR_TCP) {
                conn = cJSON_GetObjectItemCaseSensitive(dev, b == DEV_TR_HTTP ? "http" : "tcp");
                http = b == DEV_TR_HTTP;
                break;
            }
        }
    }
    if (!cJSON_IsObject(conn)) return -1;
    const char *h = net_str(conn, "netHost");
    const cJSON *jp = cJSON_GetObjectItemCaseSensitive(conn, "netPort");
    int port = cJSON_IsNumber(jp) ? (int)jp->valuedouble : 0;
    if (port <= 0 && http) {
        port = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(conn, "netTls")) ? 443 : 80;
    }
    /* an IPv6 netHost (or one with a ':') cannot be probed: the probe resolves IPv4 only */
    if (!h || strchr(h, ':') || !net_host_valid(h) || strlen(h) > STATE_PROBE_HOST_MAX || port < 1 || port > 65535) return -1;
    memset(t, 0, sizeof(*t));
    snprintf(t->host, sizeof(t->host), "%.253s", h);
    t->port = port;
    return 0;
}

static int state_fallback(char *why, size_t why_sz, const char *msg) {
    if (why && why_sz) snprintf(why, why_sz, "%s", msg);
    return STATE_SRC_ASSUMED;
}

int device_state_source(const cJSON *dev, state_probe_t *target, char *why, size_t why_sz) {
    if (why && why_sz) why[0] = '\0';
    const cJSON *js = cJSON_GetObjectItemCaseSensitive(dev, "stateSource");
    if (!js || cJSON_IsNull(js)) return STATE_SRC_ASSUMED;
    if (!cJSON_IsString(js) || !js->valuestring) return state_fallback(why, why_sz, "stateSource: must be text");
    if (!js->valuestring[0]) return STATE_SRC_ASSUMED;
    int src = state_source_from_name(js->valuestring);
    if (src < 0) return state_fallback(why, why_sz, "stateSource: not bt_link, probe, ha, plugin or assumed");
    if (src == STATE_SRC_BT_LINK) {
        const char *a = net_str(dev, "bdaddr");
        if (!a || !a[0]) a = net_str(dev, "btHost");
        if (!a || !hub_valid_bdaddr(a)) return state_fallback(why, why_sz, "stateSource: bt_link needs the device's bdaddr");
    } else if (src == STATE_SRC_PLUGIN) {
        const char *pl = net_str(dev, "plugin");
        if (!pl || !pl[0]) return state_fallback(why, why_sz, "stateSource: plugin needs the device's plugin");
    } else if (src == STATE_SRC_PROBE) {
        state_probe_t t;
        const cJSON *jp = cJSON_GetObjectItemCaseSensitive(dev, "stateProbe");
        if (jp && !cJSON_IsNull(jp)) {
            char err[160];
            if (state_probe_parse(jp, &t, err, sizeof(err)) != 0) return state_fallback(why, why_sz, err);
        } else if (default_probe_target(dev, &t) != 0) {
            return state_fallback(why, why_sz, "stateProbe: a probe needs a target (stateProbe, or the device's netHost, a name or an IPv4 address, and netPort)");
        }
        if (target) *target = t;
    }
    return src;
}

/* ---- Linked devices (docs/API.md 3.12) ---- */

/* An id as text: a string or a whole number; 0 for anything else */
static int link_id_text(const cJSON *j, char *out, size_t out_sz) {
    out[0] = '\0';
    if (cJSON_IsString(j) && j->valuestring && strlen(j->valuestring) < out_sz) snprintf(out, out_sz, "%s", j->valuestring);
    else if (cJSON_IsNumber(j)) json_number_text(j, out, out_sz);
    return out[0] != '\0';
}

/* A load compares every link with every device: no copy for the usual id, a string */
static int link_id_is(const cJSON *j, const char *id) {
    char text[64];
    if (cJSON_IsString(j) && j->valuestring) return id[0] && strcmp(j->valuestring, id) == 0;
    return link_id_text(j, text, sizeof(text)) && strcmp(text, id) == 0;
}

static cJSON *link_device(const cJSON *devs, const char *id) {
    cJSON *d = NULL;
    cJSON_ArrayForEach(d, devs) {
        if (link_id_is(cJSON_GetObjectItemCaseSensitive(d, "id"), id)) return d;
    }
    return NULL;
}

static cJSON *link_find(const cJSON *list, const char *id) {
    cJSON *e = NULL;
    if (!cJSON_IsArray(list)) return NULL;
    cJSON_ArrayForEach(e, list) {
        if (link_id_is(e, id)) return e;
    }
    return NULL;
}

int device_links_has(const cJSON *dev, const char *id) {
    return id && link_find(cJSON_GetObjectItemCaseSensitive(dev, "linkedDevices"), id) != NULL;
}

static void link_add(cJSON *dev, const char *id) {
    cJSON *list = cJSON_GetObjectItemCaseSensitive(dev, "linkedDevices");
    if (!cJSON_IsArray(list)) {
        cJSON_DeleteItemFromObjectCaseSensitive(dev, "linkedDevices");
        list = cJSON_AddArrayToObject(dev, "linkedDevices");
    }
    cJSON_AddItemToArray(list, cJSON_CreateString(id));
}

/* No empty list stays: a device without links has no field */
static void link_remove(cJSON *dev, const char *id) {
    cJSON *list = cJSON_GetObjectItemCaseSensitive(dev, "linkedDevices"), *e;
    while ((e = link_find(list, id)) != NULL) cJSON_Delete(cJSON_DetachItemViaPointer(list, e));
    if (list && cJSON_GetArraySize(list) == 0) cJSON_DeleteItemFromObjectCaseSensitive(dev, "linkedDevices");
}

void device_links_drop(cJSON *devs, const char *id) {
    cJSON *d = NULL;
    cJSON_ArrayForEach(d, devs) link_remove(d, id);
}

int device_links_set(cJSON *devs, cJSON *dev, const cJSON *list, char *err, size_t err_sz) {
    char own[64], id[64];
    const cJSON *e = NULL;
    link_id_text(cJSON_GetObjectItemCaseSensitive(dev, "id"), own, sizeof(own));
    if (list && !cJSON_IsNull(list) && !cJSON_IsArray(list)) {
        snprintf(err, err_sz, "linkedDevices must be a list of device ids, or null");
        return -1;
    }
    cJSON *want = cJSON_CreateArray();
    if (!want) {
        snprintf(err, err_sz, "out of memory");
        return -1;
    }
    err[0] = '\0';
    cJSON_ArrayForEach(e, list) {
        const cJSON *other = NULL;
        if (!link_id_text(e, id, sizeof(id))) snprintf(err, err_sz, "linkedDevices must be a list of device ids");
        else if (strcmp(id, own) == 0) snprintf(err, err_sz, "linkedDevices: a device cannot be linked to itself");
        else if (!(other = link_device(devs, id))) snprintf(err, err_sz, "linkedDevices: no device %.32s", id);
        else if (link_find(want, id)) snprintf(err, err_sz, "linkedDevices: device %.32s is named twice", id);
        else if (cJSON_GetArraySize(want) >= DEVICE_LINKS_MAX) {
            snprintf(err, err_sz, "linkedDevices: a device has at most %d links", DEVICE_LINKS_MAX);
        } else if (!device_links_has(other, own) &&
                   cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(other, "linkedDevices")) >= DEVICE_LINKS_MAX) {
            snprintf(err, err_sz, "linkedDevices: device %.32s has %d links already", id, DEVICE_LINKS_MAX);
        }
        if (err[0]) {
            cJSON_Delete(want);
            return -1;
        }
        cJSON_AddItemToArray(want, cJSON_CreateString(id));
    }
    cJSON *d = NULL;
    cJSON_ArrayForEach(d, devs) {
        if (d == dev || !link_id_text(cJSON_GetObjectItemCaseSensitive(d, "id"), id, sizeof(id))) continue;
        if (!link_find(want, id)) link_remove(d, own);
        else if (!device_links_has(d, own)) link_add(d, own);
    }
    cJSON_DeleteItemFromObjectCaseSensitive(dev, "linkedDevices");
    if (cJSON_GetArraySize(want) > 0) cJSON_AddItemToObject(dev, "linkedDevices", want);
    else cJSON_Delete(want);
    return 0;
}

/* The loader's form: links that can be kept, on both devices. A hand-edited file or a backup may name a
 * device that is not there, or hold a link on one of the two only. */
void device_links_clean(cJSON *devs) {
    cJSON *d = NULL;
    const cJSON *e = NULL;
    char own[64], id[64];
    cJSON_ArrayForEach(d, devs) {
        cJSON *was = cJSON_DetachItemFromObjectCaseSensitive(d, "linkedDevices");
        if (!was) continue;
        link_id_text(cJSON_GetObjectItemCaseSensitive(d, "id"), own, sizeof(own));
        if (!cJSON_IsArray(was) && !cJSON_IsNull(was))
            fprintf(stderr, "[!] Config: device %s: linkedDevices is not a list, left out\n", own);
        const cJSON *list = cJSON_IsArray(was) ? was : NULL;
        int n = 0;
        cJSON_ArrayForEach(e, list) {
            const char *why = !link_id_text(e, id, sizeof(id)) ? "not a device id" :
                              strcmp(id, own) == 0 ? "the device itself" :
                              !link_device(devs, id) ? "no such device" : NULL;
            if (!why && device_links_has(d, id)) continue; /* twice: once is enough */
            if (!why && n >= DEVICE_LINKS_MAX) why = "too many links";
            if (why) {
                fprintf(stderr, "[!] Config: device %s: link to \"%.32s\" left out (%s)\n", own, id, why);
                continue;
            }
            link_add(d, id);
            n++;
        }
        cJSON_Delete(was);
    }
    cJSON_ArrayForEach(d, devs) {
        link_id_text(cJSON_GetObjectItemCaseSensitive(d, "id"), own, sizeof(own));
        cJSON *list = cJSON_GetObjectItemCaseSensitive(d, "linkedDevices");
        for (cJSON *l = list ? list->child : NULL, *next; l; l = next) {
            next = l->next;
            cJSON *other = link_device(devs, l->valuestring);
            if (!other || device_links_has(other, own)) continue;
            if (cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(other, "linkedDevices")) < DEVICE_LINKS_MAX) {
                link_add(other, own);
                continue;
            }
            fprintf(stderr, "[!] Config: device %s: link to \"%.32s\" left out (that device has too many)\n", own, l->valuestring);
            cJSON_Delete(cJSON_DetachItemViaPointer(list, l));
        }
        if (list && cJSON_GetArraySize(list) == 0) cJSON_DeleteItemFromObjectCaseSensitive(d, "linkedDevices");
    }
}

void device_links_agreed(cJSON *devs, cJSON *dev) {
    char own[64], id[64];
    cJSON *d = NULL;
    link_id_text(cJSON_GetObjectItemCaseSensitive(dev, "id"), own, sizeof(own));
    cJSON_ArrayForEach(d, devs) {
        if (d == dev || !link_id_text(cJSON_GetObjectItemCaseSensitive(d, "id"), id, sizeof(id))) continue;
        int there = device_links_has(d, own), here = device_links_has(dev, id);
        if (there == here) continue;
        printf("[*] Config: the link of device %s and device %s is left out: only one of them names it\n", own, id);
        if (there) link_remove(d, own);
        else link_remove(dev, id);
    }
}

static int sanitize_devices_json_impl(cJSON *root, int for_import);

void sanitize_devices_json(cJSON *root) {
    (void)sanitize_devices_json_impl(root, 0);
}

void sanitize_devices_json_for_import(cJSON *root) {
    (void)sanitize_devices_json_impl(root, 1);
}

int sanitize_devices_json_changed(cJSON *root) {
    return sanitize_devices_json_impl(root, 0);
}

static int sanitize_devices_json_impl(cJSON *root, int for_import) {
    if (!root) return 0;

    cJSON *devs = cJSON_GetObjectItemCaseSensitive(root, "devices");
    if (!devs || !cJSON_IsArray(devs)) return 0;
    int changed = 0;

    /* Before commandPorts 1 every IR command was given its device's controlPort of that time,
     * and no send read it. A command's port is now used before the device's: those copies are
     * dropped once, so a later Blaster Assignment still reaches every command. */
    cJSON *jcp_ver = cJSON_GetObjectItemCaseSensitive(root, "commandPorts");
    int own_ports = cJSON_IsNumber(jcp_ver) && jcp_ver->valuedouble >= 1;
    if (!own_ports) {
        cJSON_DeleteItemFromObjectCaseSensitive(root, "commandPorts");
        cJSON_AddNumberToObject(root, "commandPorts", 1);
    }

    cJSON *clean_devs = cJSON_CreateArray();

    cJSON *src_d = NULL;
    cJSON_ArrayForEach(src_d, devs) {
        if (!src_d || !cJSON_IsObject(src_d)) continue;

        cJSON *jid = cJSON_GetObjectItemCaseSensitive(src_d, "id");
        char id_str[64] = {0};
        if (jid && cJSON_IsNumber(jid)) json_number_text(jid, id_str, sizeof(id_str));
        else if (jid && cJSON_IsString(jid) && jid->valuestring) strncpy(id_str, jid->valuestring, sizeof(id_str) - 1);
        if (!id_str[0]) {
            /* not addressable without an id; say so, the next save no longer has it */
            cJSON *jn = cJSON_GetObjectItemCaseSensitive(src_d, "name");
            fprintf(stderr, "[!] Config: device without an id left out (name \"%s\")\n",
                    cJSON_IsString(jn) && jn->valuestring ? jn->valuestring : "");
            continue;
        }
        {
            /* every lookup takes the first device of an id: a second one cannot be reached */
            cJSON *seen = NULL;
            cJSON_ArrayForEach(seen, clean_devs) {
                const char *sid = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(seen, "id"));
                if (sid && strcmp(sid, id_str) == 0) {
                    fprintf(stderr, "[!] Config: device id \"%s\" is used twice: only the first is used\n", id_str);
                    break;
                }
            }
        }

        if (device_is_home_assistant(src_d)) {
            /* made by the Home Assistant catalog: its own fields (docs/API.md 12.3) */
            cJSON_AddItemToArray(clean_devs, sanitize_ha_device(src_d, id_str, &changed, for_import));
            continue;
        }

        cJSON *cdev = cJSON_CreateObject();
        cJSON_AddStringToObject(cdev, "id", id_str);

        cJSON *jname = cJSON_GetObjectItemCaseSensitive(src_d, "name");
        char name_buf[256];
        const char *name_str = (jname && jname->valuestring && jname->valuestring[0]) ? jname->valuestring : "Device";
        name_str = clean_display_name(name_str, name_buf, sizeof(name_buf));
        cJSON_AddStringToObject(cdev, "name", name_str[0] ? name_str : "Device");

        cJSON *jmfg = cJSON_GetObjectItemCaseSensitive(src_d, "manufacturer");
        char mfg_buf[256];
        const char *mfg_str = clean_display_name((jmfg && jmfg->valuestring) ? jmfg->valuestring : "", mfg_buf, sizeof(mfg_buf));
        cJSON_AddStringToObject(cdev, "manufacturer", mfg_str);

        cJSON *jmdl = cJSON_GetObjectItemCaseSensitive(src_d, "model");
        char mdl_buf[256];
        const char *mdl_str = clean_display_name((jmdl && jmdl->valuestring) ? jmdl->valuestring : "", mdl_buf, sizeof(mdl_buf));
        cJSON_AddStringToObject(cdev, "model", mdl_str);

        cJSON *jtype = cJSON_GetObjectItemCaseSensitive(src_d, "type");
        const char *type_str = (jtype && jtype->valuestring) ? jtype->valuestring : "IR";

        /* A plugin device only through its "plugin" field or a "plugin:<id>" type, with a safe
         * id: the free-text type of an IR device is never compared with plugin names. That
         * choice wins over the MQTT and Bluetooth guesses below: a plugin whose name says
         * "Bluetooth" (the new UI puts it in the manufacturer) lost its plugin. */
        char res_plug_id[64] = {0};
        int is_plugin = plugin_mgr_device_plugin_id(src_d, res_plug_id, sizeof(res_plug_id));

        /* Combined (net_device.h): every transport it lists keeps its settings; none of the
         * single-transport guesses below apply */
        int combined = device_is_combined(src_d);
        int tr_first = 0;
        int tr_mask = combined ? device_transports(src_d, &tr_first) : 0;
        if (combined && !tr_mask) tr_mask = tr_first = DEV_TR_IR;
        /* A transport taken off the list keeps its commands (not sent while it is off) and its
         * settings, so ticking it again restores both: keep_mask adds the transports the
         * commands still name and the HTTP / TCP connections still there */
        int keep_mask = tr_mask;
        if (combined) {
            const cJSON *kc = NULL;
            cJSON_ArrayForEach(kc, cJSON_GetObjectItemCaseSensitive(src_d, "commands")) {
                const cJSON *kt = cJSON_GetObjectItemCaseSensitive(kc, "transport");
                if (cJSON_IsString(kt)) keep_mask |= device_transport_bit(kt->valuestring);
            }
            if (cJSON_IsObject(cJSON_GetObjectItemCaseSensitive(src_d, "http"))) keep_mask |= DEV_TR_HTTP;
            if (cJSON_IsObject(cJSON_GetObjectItemCaseSensitive(src_d, "tcp"))) keep_mask |= DEV_TR_TCP;
            if (cJSON_IsObject(cJSON_GetObjectItemCaseSensitive(src_d, "plugins"))) keep_mask |= DEV_TR_PLUGIN;
            is_plugin = 0;
            if (!(keep_mask & DEV_TR_PLUGIN)) res_plug_id[0] = '\0';
        }

        /* HTTP and TCP only by their exact type names; they win over the MQTT and
         * Bluetooth guesses (a device named "MQTT bridge" that is driven over HTTP) */
        int net_kind = (is_plugin || combined) ? NET_KIND_NONE : net_device_kind(src_d);

        cJSON *jmqtt_en = cJSON_GetObjectItemCaseSensitive(src_d, "mqttEnabled");
        int is_mqtt = !combined && !is_plugin && !net_kind && (strcasecmp(type_str, "MQTT") == 0 ||
                       (jmqtt_en && (cJSON_IsTrue(jmqtt_en) || (cJSON_IsNumber(jmqtt_en) && jmqtt_en->valueint == 1))));

        cJSON *jtrans = cJSON_GetObjectItemCaseSensitive(src_d, "transport");
        int is_bt = !combined && !is_plugin && !net_kind && !is_mqtt && ((jtrans && cJSON_IsNumber(jtrans) && jtrans->valueint == 32) ||
                       strcasecmp(type_str, "BT") == 0 || strcasecmp(type_str, "Bluetooth") == 0 ||
                       strcasestr(type_str, "bluetooth") != NULL || strcasestr(mfg_str, "bluetooth") != NULL ||
                       strcasecmp(type_str, "BTHID") == 0);

        const char *final_type = "IR";
        char plug_type_buf[128] = {0};
        if (combined) {
            final_type = "Combined";
        } else if (net_kind) {
            final_type = net_kind == NET_KIND_HTTP ? "HTTP" : "TCP";
        } else if (is_mqtt) {
            final_type = (type_str && type_str[0]) ? type_str : "MQTT";
        } else if (is_bt) {
            /* A device that is Bluetooth only by "transport": 32 must say so in its type: the
             * output has no transport field, and the next pass would take it for IR and drop its
             * Bluetooth settings */
            int type_says_bt = strcasecmp(type_str, "BT") == 0 || strcasestr(type_str, "bluetooth") != NULL ||
                               strcasecmp(type_str, "BTHID") == 0 || strcasestr(mfg_str, "bluetooth") != NULL;
            final_type = (type_str && type_str[0] && type_says_bt) ? type_str : "BT";
        } else if (is_plugin) {
            if (res_plug_id[0]) {
                if (type_str && type_str[0] && strncasecmp(type_str, "plugin:", 7) != 0 && strcasecmp(type_str, "plugin") != 0) {
                    final_type = type_str; /* preserve custom device type, e.g. Roku, PS5 */
                } else {
                    snprintf(plug_type_buf, sizeof(plug_type_buf), "plugin:%s", res_plug_id);
                    final_type = plug_type_buf;
                }
            } else {
                final_type = (type_str && type_str[0]) ? type_str : "plugin";
            }
        } else if (type_str && type_str[0]) {
            final_type = type_str;
        }
        cJSON_AddStringToObject(cdev, "type", final_type);
        if (combined) {
            /* in the saved order, once each: the first is the default of a command */
            cJSON *jtr = cJSON_AddArrayToObject(cdev, "transports");
            int added = 0;
            const cJSON *t = NULL;
            cJSON_ArrayForEach(t, cJSON_GetObjectItemCaseSensitive(src_d, "transports")) {
                int b = cJSON_IsString(t) ? device_transport_bit(t->valuestring) : 0;
                if (!b || (added & b)) continue;
                added |= b;
                cJSON_AddItemToArray(jtr, cJSON_CreateString(device_transport_name(b)));
            }
            if (!added) cJSON_AddItemToArray(jtr, cJSON_CreateString(device_transport_name(tr_first)));
        }
        /* what keeps its settings: the one transport of a device, or each one a combined lists */
        int has_ir = combined ? (keep_mask & DEV_TR_IR) != 0 : (!is_bt && !is_mqtt && !is_plugin && !net_kind);
        int has_bt = combined ? (keep_mask & DEV_TR_BT) != 0 : is_bt;
        int has_mqtt = combined ? (keep_mask & DEV_TR_MQTT) != 0 : is_mqtt;
        /* Connect and Disconnect are added only while Bluetooth is on the list */
        int adds_bt_cmds = combined ? (tr_mask & DEV_TR_BT) != 0 : is_bt;

        cJSON *jicon = cJSON_GetObjectItemCaseSensitive(src_d, "icon");
        if (jicon) {
            if (cJSON_IsString(jicon) && jicon->valuestring) cJSON_AddStringToObject(cdev, "icon", jicon->valuestring);
            else if (cJSON_IsNumber(jicon)) cJSON_AddNumberToObject(cdev, "icon", jicon->valueint);
        }

        if (has_ir) {
            cJSON *jcp = cJSON_GetObjectItemCaseSensitive(src_d, "controlPort");
            /* 0x7f: every output (on a Pro jacks 3 to 6 too, issue #827); 1 to 7 keep their outputs */
            int cp_val = (jcp && cJSON_IsNumber(jcp)) ? jcp->valueint : 0x7f;
            /* bit 7 (0x80): "RF remote", the screen remote's own emitter (IR_PORT_REMOTE) */
            cJSON_AddNumberToObject(cdev, "controlPort", (cp_val >= 0 && cp_val <= 0xff) ? cp_val : 0x7f);
        }

        /* Timings */
        cJSON *jidd = cJSON_GetObjectItemCaseSensitive(src_d, "interDeviceDelay");
        int idd = (jidd && cJSON_IsNumber(jidd)) ? jidd->valueint : (jidd && cJSON_IsString(jidd) ? atoi(jidd->valuestring) : 500);
        if (idd > DEVICE_DELAY_MAX_MS) idd = DEVICE_DELAY_MAX_MS;
        cJSON_AddNumberToObject(cdev, "interDeviceDelay", idd >= 0 ? idd : 500);

        cJSON *jikd = cJSON_GetObjectItemCaseSensitive(src_d, "interKeyDelay");
        int ikd = (jikd && cJSON_IsNumber(jikd)) ? jikd->valueint : (jikd && cJSON_IsString(jikd) ? atoi(jikd->valuestring) : 100);
        if (ikd > DEVICE_DELAY_MAX_MS) ikd = DEVICE_DELAY_MAX_MS;
        cJSON_AddNumberToObject(cdev, "interKeyDelay", ikd >= 0 ? ikd : 100);

        cJSON *jhikd = cJSON_GetObjectItemCaseSensitive(src_d, "holdInterKeyDelay");
        int hikd = (jhikd && cJSON_IsNumber(jhikd)) ? jhikd->valueint : (jhikd && cJSON_IsString(jhikd) ? atoi(jhikd->valuestring) : 200);
        if (hikd > DEVICE_DELAY_MAX_MS) hikd = DEVICE_DELAY_MAX_MS;
        cJSON_AddNumberToObject(cdev, "holdInterKeyDelay", hikd >= 0 ? hikd : 200);

        cJSON *jdidd = cJSON_GetObjectItemCaseSensitive(src_d, "defaultInterDeviceDelay");
        int didd = (jdidd && cJSON_IsNumber(jdidd)) ? json_number_int(jdidd, -1, DEVICE_DELAY_MAX_MS, 500) : 500;
        cJSON_AddNumberToObject(cdev, "defaultInterDeviceDelay", didd >= 0 ? didd : 500);

        cJSON *jpod = cJSON_GetObjectItemCaseSensitive(src_d, "powerOnDelay");
        int pod = (jpod && cJSON_IsNumber(jpod)) ? json_number_int(jpod, -1, POWER_ON_DELAY_MAX_MS, 1500)
                                                 : (jpod && cJSON_IsString(jpod) ? atoi(jpod->valuestring) : 1500);
        if (pod > POWER_ON_DELAY_MAX_MS) pod = POWER_ON_DELAY_MAX_MS;
        cJSON_AddNumberToObject(cdev, "powerOnDelay", pod >= 0 ? pod : 1500);

        cJSON *jpao = cJSON_GetObjectItemCaseSensitive(src_d, "isPowerAlwaysOn");
        int pao = (jpao && (cJSON_IsTrue(jpao) || (cJSON_IsNumber(jpao) && jpao->valuedouble > 0) ||
                   (cJSON_IsString(jpao) && (strcmp(jpao->valuestring, "1") == 0 || strcasecmp(jpao->valuestring, "true") == 0))));
        cJSON_AddBoolToObject(cdev, "isPowerAlwaysOn", pao ? 1 : 0);

        /* Left out of the remote's device lists; its commands still work from activity keys */
        cJSON *jhide = cJSON_GetObjectItemCaseSensitive(src_d, "hideOnRemote");
        if (cJSON_IsTrue(jhide) || (cJSON_IsNumber(jhide) && jhide->valuedouble > 0))
            cJSON_AddTrueToObject(cdev, "hideOnRemote");

        /* Frames an infrared press sends after the first: kept only when set (no default
         * written, the Hub's default applies without it) */
        int pmr = 0;
        if (press_min_repeats_value(cJSON_GetObjectItemCaseSensitive(src_d, "pressMinRepeats"), &pmr) == 1)
            cJSON_AddNumberToObject(cdev, "pressMinRepeats", pmr);

        /* A held infrared key steps once per hold of the remote instead of streaming
         * (hw_action.c): kept only when on */
        cJSON *jrph = cJSON_GetObjectItemCaseSensitive(src_d, "repeatPerHold");
        if (cJSON_IsTrue(jrph) || (cJSON_IsNumber(jrph) && jrph->valuedouble > 0))
            cJSON_AddTrueToObject(cdev, "repeatPerHold");

        /* Left out of the web UIs' Devices tab only (not the remote) */
        cJSON *jhtab = cJSON_GetObjectItemCaseSensitive(src_d, "hideInDevicesTab");
        if (cJSON_IsTrue(jhtab) || (cJSON_IsNumber(jhtab) && jhtab->valuedouble > 0))
            cJSON_AddTrueToObject(cdev, "hideInDevicesTab");

        /* Device state (13.1, 13.3): a known source name is kept as stored, also one the device
         * cannot have (the device state then runs it as assumed and logs why); "assumed" is the
         * default and not written. A stateProbe is kept in its checked form. */
        const cJSON *profile = cJSON_GetObjectItemCaseSensitive(src_d, "inputSwitching");
        if (input_profile_valid(profile))
            cJSON_AddItemToObject(cdev, "inputSwitching", cJSON_Duplicate(profile, 1));
        const cJSON *jss = cJSON_GetObjectItemCaseSensitive(src_d, "stateSource");
        if (cJSON_IsString(jss) && jss->valuestring && jss->valuestring[0]) {
            int ss = state_source_from_name(jss->valuestring);
            if (ss > STATE_SRC_ASSUMED) cJSON_AddStringToObject(cdev, "stateSource", jss->valuestring);
            else if (ss < 0) fprintf(stderr, "[!] Config: device %s: stateSource \"%.32s\" is not a source, left out\n", id_str, jss->valuestring);
        }
        const cJSON *jsp = cJSON_GetObjectItemCaseSensitive(src_d, "stateProbe");
        if (jsp && !cJSON_IsNull(jsp)) {
            state_probe_t sp;
            char sperr[160];
            if (state_probe_parse(jsp, &sp, sperr, sizeof(sperr)) == 0) {
                cJSON *cp = cJSON_AddObjectToObject(cdev, "stateProbe");
                if (cJSON_GetObjectItemCaseSensitive(jsp, "url")) {
                    cJSON_AddStringToObject(cp, "url", cJSON_GetObjectItemCaseSensitive(jsp, "url")->valuestring);
                } else {
                    cJSON_AddStringToObject(cp, "host", sp.host);
                    cJSON_AddNumberToObject(cp, "port", sp.port);
                }
            } else {
                fprintf(stderr, "[!] Config: device %s: %s, left out\n", id_str, sperr);
            }
        }

        /* The device's Bluetooth host: bdaddr, else the older btHost key. The rebuilt object
         * keeps only bdaddr, so a btHost-only device would otherwise lose its host on save. */
        const char *host_addr = NULL;
        {
            const char *keys[] = {"bdaddr", "btHost", NULL};
            for (int k = 0; keys[k] && !host_addr; k++) {
                cJSON *jh = cJSON_GetObjectItemCaseSensitive(src_d, keys[k]);
                if (jh && cJSON_IsString(jh) && jh->valuestring && jh->valuestring[0]) host_addr = jh->valuestring;
            }
        }

        /* A device of another transport can still be linked to a Bluetooth host (a TV driven by
         * IR that pairs as a keyboard host): keep its address, it names the host and is the
         * only place the link lives (POST /api/bt-link-device). Keys still go by type. */
        if (!has_bt && host_addr) {
            cJSON_AddStringToObject(cdev, "bdaddr", host_addr);
        }

        /* The Bluetooth adapter whose hub_btstack serves the device (bt_adapters.h, docs/API.md
         * 6.10): an adapter id; left out, the adapter of the role */
        if (has_bt || host_addr) {
            const cJSON *jba = cJSON_GetObjectItemCaseSensitive(src_d, "btAdapter");
            if (cJSON_IsString(jba) && bt_adapter_id_valid(jba->valuestring)) {
                cJSON_AddStringToObject(cdev, "btAdapter", jba->valuestring);
            } else if (jba && !cJSON_IsNull(jba) && !(cJSON_IsString(jba) && !jba->valuestring[0])) {
                fprintf(stderr, "[!] Config: device %s: btAdapter is not an adapter id (1 to 8 of a-z, 0-9), left out\n", id_str);
            }
        }

        /* BT Reconnect */
        if (has_bt) {
            cJSON_AddStringToObject(cdev, "bdaddr", host_addr ? host_addr : "");

            cJSON *jrec = cJSON_GetObjectItemCaseSensitive(src_d, "btAutoReconnect");
            int rec = (jrec && cJSON_IsNumber(jrec)) ? jrec->valueint : (jrec && cJSON_IsBool(jrec) ? (cJSON_IsTrue(jrec) ? 1 : 0) : 1);
            cJSON_AddNumberToObject(cdev, "btAutoReconnect", rec);

            cJSON *jrdur = cJSON_GetObjectItemCaseSensitive(src_d, "btReconnectDurationSec");
            cJSON_AddNumberToObject(cdev, "btReconnectDurationSec", (jrdur && cJSON_IsNumber(jrdur)) ? jrdur->valueint : 0);

            cJSON *jrdel = cJSON_GetObjectItemCaseSensitive(src_d, "btReconnectDelaySec");
            cJSON_AddNumberToObject(cdev, "btReconnectDelaySec", (jrdel && cJSON_IsNumber(jrdel)) ? jrdel->valueint : -1);

            cJSON *j_btd = cJSON_GetObjectItemCaseSensitive(src_d, "btTriggerDeviceId");
            if (j_btd && cJSON_IsString(j_btd) && j_btd->valuestring) {
                cJSON_AddStringToObject(cdev, "btTriggerDeviceId", j_btd->valuestring);
            }
            cJSON *j_btc = cJSON_GetObjectItemCaseSensitive(src_d, "btTriggerCommandName");
            if (j_btc && cJSON_IsString(j_btc) && j_btc->valuestring) {
                cJSON_AddStringToObject(cdev, "btTriggerCommandName", j_btc->valuestring);
            }

            /* Identity advertised to this host (bt_identity.c): the default Logitech ids and
             * "Harmony Keyboard" when missing; a value that cannot be used is left out with a
             * note, so the default applies instead */
            const cJSON *j_bvid = cJSON_GetObjectItemCaseSensitive(src_d, "btVendorId");
            uint16_t bvid = 0;
            int bvid_rc = hub_bt_identity_json_id(j_bvid, &bvid);
            if (bvid_rc > 0) cJSON_AddNumberToObject(cdev, "btVendorId", bvid);
            else if (bvid_rc < 0) fprintf(stderr, "[!] Config: device %s: btVendorId is not a number 0 to 65535 or a 0x... string, left out\n", id_str);
            const cJSON *j_bpid = cJSON_GetObjectItemCaseSensitive(src_d, "btProductId");
            uint16_t bpid = 0;
            int bpid_rc = hub_bt_identity_json_id(j_bpid, &bpid);
            if (bpid_rc > 0) cJSON_AddNumberToObject(cdev, "btProductId", bpid);
            else if (bpid_rc < 0) fprintf(stderr, "[!] Config: device %s: btProductId is not a number 0 to 65535 or a 0x... string, left out\n", id_str);
            const cJSON *j_bname = cJSON_GetObjectItemCaseSensitive(src_d, "btName");
            char bname[HUB_BT_IDENTITY_NAME_MAX] = "";
            int bname_rc = hub_bt_identity_json_name(j_bname, bname, sizeof(bname));
            if (bname_rc > 0) cJSON_AddStringToObject(cdev, "btName", bname);
            else if (bname_rc < 0) fprintf(stderr, "[!] Config: device %s: btName is not 1 to 63 printable characters, left out\n", id_str);
        }

        /* MQTT */
        if (has_mqtt) {
            cJSON_AddBoolToObject(cdev, "mqttEnabled", 1);
            cJSON *jtop = cJSON_GetObjectItemCaseSensitive(src_d, "mqttTopic");
            cJSON_AddStringToObject(cdev, "mqttTopic", (jtop && jtop->valuestring && jtop->valuestring[0]) ?
                                    jtop->valuestring : "{base_topic}/button/{device}/{command}");
            cJSON *jpul = cJSON_GetObjectItemCaseSensitive(src_d, "mqttPulseMs");
            cJSON_AddNumberToObject(cdev, "mqttPulseMs", (jpul && cJSON_IsNumber(jpul)) ? jpul->valueint : 1000);
        }

        if (net_kind) sanitize_net_device(src_d, cdev, net_kind);
        for (int k = NET_KIND_HTTP; combined && k <= NET_KIND_TCP; k++) {
            if (!(keep_mask & (k == NET_KIND_HTTP ? DEV_TR_HTTP : DEV_TR_TCP))) continue;
            const char *key = k == NET_KIND_HTTP ? "http" : "tcp";
            const cJSON *sblk = cJSON_GetObjectItemCaseSensitive(src_d, key);
            cJSON *blk = cJSON_AddObjectToObject(cdev, key);
            sanitize_net_device(cJSON_IsObject(sblk) ? sblk : NULL, blk, k);
        }

        /* Plugin */
        cJSON *j_cfg = cJSON_GetObjectItemCaseSensitive(src_d, "config");
        cJSON *parsed_cfg = NULL;
        if (j_cfg && cJSON_IsObject(j_cfg)) {
            parsed_cfg = cJSON_Duplicate(j_cfg, 1);
        } else if (j_cfg && cJSON_IsString(j_cfg) && j_cfg->valuestring && j_cfg->valuestring[0]) {
            cJSON *p_cfg = cJSON_Parse(j_cfg->valuestring);
            if (p_cfg && cJSON_IsObject(p_cfg)) parsed_cfg = p_cfg;
            else if (p_cfg) cJSON_Delete(p_cfg);
        }

        if (combined && (keep_mask & DEV_TR_PLUGIN)) {
            cJSON *clean_plugins = cJSON_CreateObject();
            const cJSON *src_plugins = cJSON_GetObjectItemCaseSensitive(src_d, "plugins");
            if (cJSON_IsObject(src_plugins)) {
                const cJSON *pc = NULL;
                cJSON_ArrayForEach(pc, src_plugins) {
                    if (!pc->string || !plugin_mgr_is_safe_id(pc->string)) continue;
                    cJSON *dup_pc = cJSON_IsObject(pc) ? cJSON_Duplicate(pc, 1) : cJSON_CreateObject();
                    cJSON_AddItemToObject(clean_plugins, pc->string, dup_pc);
                }
            }
            if (res_plug_id[0] && !cJSON_GetObjectItemCaseSensitive(clean_plugins, res_plug_id)) {
                cJSON_AddItemToObject(clean_plugins, res_plug_id,
                                      parsed_cfg ? cJSON_Duplicate(parsed_cfg, 1) : cJSON_CreateObject());
                if (cJSON_IsObject(src_plugins)) changed = 1;
            }
            if (cJSON_GetArraySize(clean_plugins) > 0) {
                cJSON_AddItemToObject(cdev, "plugins", clean_plugins);
                const char *primary_pid = res_plug_id[0] ? res_plug_id : NULL;
                if (!primary_pid || !cJSON_GetObjectItemCaseSensitive(clean_plugins, primary_pid)) {
                    const cJSON *first = clean_plugins->child;
                    primary_pid = first ? first->string : NULL;
                }
                if (primary_pid) {
                    cJSON_AddStringToObject(cdev, "plugin", primary_pid);
                    const cJSON *pc = cJSON_GetObjectItemCaseSensitive(clean_plugins, primary_pid);
                    if (cJSON_IsObject(pc)) {
                        cJSON_AddItemToObject(cdev, "config", cJSON_Duplicate(pc, 1));
                    }
                }
            } else {
                cJSON_Delete(clean_plugins);
                if (res_plug_id[0]) cJSON_AddStringToObject(cdev, "plugin", res_plug_id);
                if (parsed_cfg) cJSON_AddItemToObject(cdev, "config", cJSON_Duplicate(parsed_cfg, 1));
            }
            cJSON_Delete(parsed_cfg);
        } else {
            if (res_plug_id[0]) {
                cJSON_AddStringToObject(cdev, "plugin", res_plug_id);
            }
            if (parsed_cfg) {
                cJSON_AddItemToObject(cdev, "config", parsed_cfg);
            }
        }

        /* Power Sequences */
        cJSON *po = cJSON_GetObjectItemCaseSensitive(src_d, "powerOnSequence");
        if (po && cJSON_IsArray(po)) {
            cJSON *po_dup = cJSON_Duplicate(po, 1);
            sanitize_power_steps(po_dup);
            cJSON_AddItemToObject(cdev, "powerOnSequence", po_dup);
        } else {
            cJSON_AddArrayToObject(cdev, "powerOnSequence");
        }

        cJSON *pf = cJSON_GetObjectItemCaseSensitive(src_d, "powerOffSequence");
        if (pf && cJSON_IsArray(pf)) {
            cJSON *pf_dup = cJSON_Duplicate(pf, 1);
            sanitize_power_steps(pf_dup);
            cJSON_AddItemToObject(cdev, "powerOffSequence", pf_dup);
        } else {
            cJSON_AddArrayToObject(cdev, "powerOffSequence");
        }

        /* Commands */
        cJSON *clean_cmds = cJSON_AddArrayToObject(cdev, "commands");
        cJSON *cmds = cJSON_GetObjectItemCaseSensitive(src_d, "commands");
        int has_connect = 0, has_disconnect = 0;

        if (cmds && cJSON_IsArray(cmds)) {
            cJSON *c = NULL;
            cJSON_ArrayForEach(c, cmds) {
                cJSON *cname = cJSON_GetObjectItemCaseSensitive(c, "name");
                if (!cname || !cname->valuestring || !cname->valuestring[0]) continue;

                if (strcasecmp(cname->valuestring, "Connect") == 0) has_connect = 1;
                if (strcasecmp(cname->valuestring, "Disconnect") == 0) has_disconnect = 1;

                char cmd_name[128];
                clean_display_name(cname->valuestring, cmd_name, sizeof(cmd_name));
                if (!cmd_name[0]) continue;
                cJSON *ccmd = cJSON_CreateObject();
                const char *cid_in = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(c, "id"));
                int cid_dup = 0;
                if (command_id_ok(cid_in)) {
                    const cJSON *prev_c = NULL;
                    cJSON_ArrayForEach(prev_c, clean_cmds) {
                        const char *pid = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(prev_c, "id"));
                        if (pid && strcmp(pid, cid_in) == 0) { cid_dup = 1; break; }
                    }
                }
                if (command_id_ok(cid_in) && !cid_dup) {
                    cJSON_AddStringToObject(ccmd, "id", cid_in);
                } else {
                    char new_cid[32];
                    command_id_generate(clean_cmds, new_cid, sizeof(new_cid));
                    cJSON_AddStringToObject(ccmd, "id", new_cid);
                    changed = 1;
                }
                cJSON_AddStringToObject(ccmd, "name", cmd_name);
                /* what the activity machine may do with it (design section 6), over its name's class */
                const char *cls = ha_command_class_id(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(c, "class")));
                if (cls) cJSON_AddStringToObject(ccmd, "class", cls);

                if (device_command_is_macro(c)) {
                    cJSON_AddStringToObject(ccmd, "keyCode", "");
                    cJSON_AddStringToObject(ccmd, "raw", "");
                    cJSON_AddStringToObject(ccmd, "transport", "macro");
                    const char *cc_str = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(c, "commandClass"));
                    int cc_val = command_class_from_name(cc_str);
                    if (cc_val == HW_CMD_CLASS_REPEATABLE || cc_val == HW_CMD_CLASS_FIRE_ONCE) {
                        cJSON_AddStringToObject(ccmd, "commandClass", command_class_name(cc_val));
                    }
                    cmd_icon_copy(ccmd, c);
                    const cJSON *ms = cJSON_GetObjectItemCaseSensitive(c, "macroSteps");
                    if (cJSON_IsArray(ms)) cJSON_AddItemToObject(ccmd, "macroSteps", cJSON_Duplicate(ms, 1));
                    cJSON_AddItemToArray(clean_cmds, ccmd);
                    continue;
                }

                if (combined) {
                    /* an "ha" command points at a Home Assistant device's command, nothing else */
                    const char *hct = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(c, "transport"));
                    if (hct && device_transport_bit(hct) == DEV_TR_HA) {
                        sanitize_ha_command(c, ccmd);
                        const char *cc_str = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(c, "commandClass"));
                        int cc_val = command_class_from_name(cc_str);
                        if (cc_val == HW_CMD_CLASS_REPEATABLE || cc_val == HW_CMD_CLASS_FIRE_ONCE) {
                            cJSON_AddStringToObject(ccmd, "commandClass", command_class_name(cc_val));
                        }
                        cmd_icon_copy(ccmd, c);
                        cJSON_AddItemToArray(clean_cmds, ccmd);
                        continue;
                    }
                }

                cJSON *ckc = cJSON_GetObjectItemCaseSensitive(c, "keyCode");
                const char *kc_str = (ckc && ckc->valuestring) ? ckc->valuestring : "";

                cJSON *craw = cJSON_GetObjectItemCaseSensitive(c, "raw");
                const char *raw_str = (craw && craw->valuestring) ? craw->valuestring : "";

                const char *raw_val = (raw_str && raw_str[0]) ? raw_str : kc_str;
                const char *kc_val = (kc_str && kc_str[0]) ? kc_str : raw_val;
                cJSON_AddStringToObject(ccmd, "keyCode", kc_val);
                cJSON_AddStringToObject(ccmd, "raw", raw_val);

                /* the command's transport on a combined device; else the device's one */
                int ctr = 0;
                if (combined) {
                    cJSON *jct = cJSON_GetObjectItemCaseSensitive(c, "transport");
                    ctr = cJSON_IsString(jct) ? device_transport_bit(jct->valuestring) : 0;
                    if (!ctr) ctr = tr_first; /* a transport off the list stays the command's */
                    if ((tr_mask & DEV_TR_BT) && (strcasecmp(cmd_name, "Connect") == 0 ||
                                                  strcasecmp(cmd_name, "Disconnect") == 0)) ctr = DEV_TR_BT;
                    cJSON_AddStringToObject(ccmd, "transport", device_transport_name(ctr));
                }
                int cmd_ir = combined ? ctr == DEV_TR_IR : has_ir;
                int cmd_net = combined ? (ctr == DEV_TR_HTTP ? NET_KIND_HTTP : ctr == DEV_TR_TCP ? NET_KIND_TCP : 0)
                                       : net_kind;


                /* The infrared alternative of a plugin device's command (cmd_ir_alt.h): irKeyCode and
                 * irWhen, each kept only when valid; with an irKeyCode the command keeps its IR
                 * fields (port, repeats) like a command of an IR device */
                int ir_alt = 0;
                if (combined ? ctr == DEV_TR_PLUGIN : is_plugin) {
                    const char *cp = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(c, "plugin"));
                    if (cp && plugin_mgr_is_safe_id(cp)) {
                        cJSON_AddStringToObject(ccmd, "plugin", cp);
                    }
                    cJSON *cikc = cJSON_GetObjectItemCaseSensitive(c, "irKeyCode");
                    cJSON *ciw = cJSON_GetObjectItemCaseSensitive(c, "irWhen");
                    if (cmd_ir_keycode_ok(cikc)) {
                        cJSON_AddStringToObject(ccmd, "irKeyCode", cikc->valuestring);
                        ir_alt = 1;
                    }
                    if (cmd_ir_when_ok(ciw)) cJSON_AddStringToObject(ccmd, "irWhen", ciw->valuestring);
                }

                if (ir_alt || cmd_ir) {
                    /* a command's own port mask 1..0xff (Emitter Port, 0x80: RF remote); none: the device's controlPort */
                    cJSON *cp_item = cJSON_GetObjectItemCaseSensitive(c, "port");
                    int port_val = (own_ports && cp_item && cJSON_IsNumber(cp_item)) ? json_number_int(cp_item, -1, 0x100, 0) : 0;
                    if (port_val >= 1 && port_val <= 0xff) cJSON_AddNumberToObject(ccmd, "port", port_val); /* 0x80: RF remote */

                    cJSON *crep = cJSON_GetObjectItemCaseSensitive(c, "repeats");
                    int rep_val = (crep && cJSON_IsNumber(crep)) ? json_number_int(crep, -1, 256, 3) : 3;
                    if (rep_val < 0 || rep_val > 255) rep_val = 3;
                    cJSON_AddNumberToObject(ccmd, "repeats", rep_val);
                }

                cJSON *cmacro = cJSON_GetObjectItemCaseSensitive(c, "isMacro");
                if (cmacro && cJSON_IsTrue(cmacro)) cJSON_AddBoolToObject(ccmd, "isMacro", 1);
                {
                    const char *cc_str = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(c, "commandClass"));
                    int cc_val = command_class_from_name(cc_str);
                    if (cc_val == HW_CMD_CLASS_REPEATABLE || cc_val == HW_CMD_CLASS_FIRE_ONCE) {
                        cJSON_AddStringToObject(ccmd, "commandClass", command_class_name(cc_val));
                    }
                }
                cmd_range_copy(ccmd, c);
                cmd_icon_copy(ccmd, c);
                if (cmd_net && !(cmacro && cJSON_IsTrue(cmacro))) sanitize_net_command(c, ccmd, cmd_net, cmd_name);

                cJSON_AddItemToArray(clean_cmds, ccmd);
            }
            /* Validate macroSteps after all commands on the device have their canonical ids */
            cJSON *mc = NULL;
            cJSON_ArrayForEach(mc, clean_cmds) {
                if (!device_command_is_macro(mc)) continue;
                const char *mc_id = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(mc, "id"));
                cJSON *raw_ms = cJSON_GetObjectItemCaseSensitive(mc, "macroSteps");
                cJSON *clean_ms = cJSON_CreateArray();
                if (cJSON_IsArray(raw_ms)) {
                    sanitize_macro_steps(clean_cmds, raw_ms, clean_ms, mc_id, NULL, 0);
                }
                cJSON_DeleteItemFromObjectCaseSensitive(mc, "macroSteps");
                cJSON_AddItemToObject(mc, "macroSteps", clean_ms);
            }
        }

        if (adds_bt_cmds) {
            if (!has_connect) {
                cJSON *cc = cJSON_CreateObject();
                char new_cid[32];
                command_id_generate(clean_cmds, new_cid, sizeof(new_cid));
                cJSON_AddStringToObject(cc, "id", new_cid);
                cJSON_AddStringToObject(cc, "name", "Connect");
                cJSON_AddStringToObject(cc, "keyCode", "CONNECT");
                cJSON_AddStringToObject(cc, "raw", "CONNECT");
                if (combined) cJSON_AddStringToObject(cc, "transport", "bt");
                cJSON_AddItemToArray(clean_cmds, cc);
                changed = 1;
            }
            if (!has_disconnect) {
                cJSON *dc = cJSON_CreateObject();
                char new_cid[32];
                command_id_generate(clean_cmds, new_cid, sizeof(new_cid));
                cJSON_AddStringToObject(dc, "id", new_cid);
                cJSON_AddStringToObject(dc, "name", "Disconnect");
                cJSON_AddStringToObject(dc, "keyCode", "DISCONNECT");
                cJSON_AddStringToObject(dc, "raw", "DISCONNECT");
                if (combined) cJSON_AddStringToObject(dc, "transport", "bt");
                cJSON_AddItemToArray(clean_cmds, dc);
                changed = 1;
            }
        }

        /* Inputs (3.2, design 5), checked against the commands as stored: an entry that cannot be
         * stored (a hand-edited file, a deleted command) is left out with one log line, never the
         * whole file. Written only when there is one, so a device without inputs is unchanged. An
         * import keeps the list as sent: config_devices_check_inputs() refuses it whole (9.2). */
        const cJSON *jin = cJSON_GetObjectItemCaseSensitive(src_d, "inputs");
        if (jin && for_import) {
            cJSON_AddItemToObject(cdev, "inputs", cJSON_Duplicate(jin, 1));
        } else if (jin) {
            cJSON *ins = device_inputs_clean(jin, cdev, id_str, &changed);
            if (ins) cJSON_AddItemToObject(cdev, "inputs", ins);
        }

        const cJSON *jld = cJSON_GetObjectItemCaseSensitive(src_d, "linkedDevices");
        if (jld) cJSON_AddItemToObject(cdev, "linkedDevices", cJSON_Duplicate(jld, 1)); /* checked below */

        cJSON_AddItemToArray(clean_devs, cdev);
    }
    device_links_clean(clean_devs); /* needs every device */

    /* Replace elements in devs with clean_devs */
    while (cJSON_GetArraySize(devs) > 0) {
        cJSON_DeleteItemFromArray(devs, 0);
    }
    while (cJSON_GetArraySize(clean_devs) > 0) {
        cJSON *item = cJSON_DetachItemFromArray(clean_devs, 0);
        cJSON_AddItemToArray(devs, item);
    }
    cJSON_Delete(clean_devs);
    return changed;
}

static void sanitize_steps(cJSON *steps, int level);

/* An If step (docs/API.md 4.6c): its two branches are lists of steps again; everything else is kept as sent,
 * also what the Hub does not know, for config_sequence_problem() to name. "id" and "order" are dropped, as
 * from any step. A branch deeper than the format allows is kept as it is, and refused. */
static cJSON *sanitize_if_step(const cJSON *s, int level) {
    cJSON *out = cJSON_CreateObject();
    const cJSON *m;
    if (!out) return NULL;
    cJSON_AddStringToObject(out, "type", "If");
    cJSON_ArrayForEach(m, s) {
        if (strcmp(m->string, "type") == 0 || strcmp(m->string, "id") == 0 || strcmp(m->string, "order") == 0 ||
            cJSON_GetObjectItemCaseSensitive(out, m->string)) continue;
        cJSON_AddItemToObject(out, m->string, cJSON_Duplicate(m, 1));
    }
    for (int b = STEP_BRANCH_THEN; b <= STEP_BRANCH_ELSE; b++) {
        cJSON *steps = cJSON_GetObjectItemCaseSensitive(out, step_branch_name(b));
        if (!steps) cJSON_AddArrayToObject(out, step_branch_name(b));
        else if (level <= STEP_IF_LEVELS) sanitize_steps(steps, level + 1); /* one If too deep: the save refuses it */
    }
    return out;
}

/* Sanitize activity step arrays (PowerOn/PowerOff sequences, startSequence, stopSequence):
 * 1. Validate fields against canonical schema (type, command, deviceId, delay, order), and keep the
 *    step contract (complete, on_fail, verify: step_contract.h) for the save's check
 * 2. Prune invalid steps without command or delay
 * 3. Normalize step types to 'Command', 'Delay', 'Switched', 'BTCommand'
 * level: in an activity's sequence, how deep in If steps (1: not in one); such a sequence keeps its If steps
 * and any step of a type the Hub does not know (config_sequence_problem() says so). 0: another sequence.
 */
static void sanitize_steps(cJSON *steps, int level) {
    if (!steps || !cJSON_IsArray(steps)) return;

    cJSON *new_arr = cJSON_CreateArray();
    cJSON *s = NULL;
    cJSON_ArrayForEach(s, steps) {
        if (!s || !cJSON_IsObject(s)) continue;
        if (level && step_is_if(s)) {
            cJSON_AddItemToArray(new_arr, sanitize_if_step(s, level));
            continue;
        }

        /* cJSON_GetStringValue() is NULL for a missing key and for any type but a string
         * (null, a number, a bool...), whose valuestring is NULL too */
        const char *tstr = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(s, "type"));
        if (!tstr) tstr = "";

        const char *cmd = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(s, "command"));
        if (!cmd) cmd = "";

        cJSON *dev_item = cJSON_GetObjectItemCaseSensitive(s, "deviceId");
        const char *dev_id = cJSON_GetStringValue(dev_item);
        char dev_num[32];
        if (!dev_id && cJSON_IsNumber(dev_item)) {
            /* A numeric device id is a valid id: keep it instead of dropping it to "0" */
            if (json_number_text(dev_item, dev_num, sizeof(dev_num))) dev_id = dev_num;
        }
        if (!dev_id) dev_id = "";

        cJSON *delay_item = cJSON_GetObjectItemCaseSensitive(s, "delay");
        int delay_val = 0;
        if (delay_item) {
            if (cJSON_IsNumber(delay_item)) delay_val = json_number_int(delay_item, -1, STEP_DELAY_MAX_MS, 0);
            else if (cJSON_IsString(delay_item) && delay_item->valuestring) delay_val = atoi(delay_item->valuestring);
        }
        if (delay_val > STEP_DELAY_MAX_MS) delay_val = STEP_DELAY_MAX_MS;

        /* How long a Command step holds its key (orchestrator.c), 0 to HW_HOLD_MAX_MS */
        cJSON *hold_item = cJSON_GetObjectItemCaseSensitive(s, "hold");
        int hold_val = 0;
        if (cJSON_IsNumber(hold_item)) hold_val = json_number_int(hold_item, 0, HW_HOLD_MAX_MS, 0);
        else if (cJSON_IsString(hold_item) && hold_item->valuestring) hold_val = atoi(hold_item->valuestring);
        if (hold_val < 0) hold_val = 0;
        if (hold_val > HW_HOLD_MAX_MS) hold_val = HW_HOLD_MAX_MS;

        /* Check for Switched pseudo-step */
        if (strcasecmp(tstr, "Switched") == 0 || strcasecmp(cmd, "Switched") == 0) {
            cJSON *clean_step = cJSON_CreateObject();
            cJSON_AddStringToObject(clean_step, "type", "Switched");
            cJSON_AddStringToObject(clean_step, "command", "Switched");
            cJSON_AddStringToObject(clean_step, "deviceId", "0");
            cJSON_AddNumberToObject(clean_step, "delay", 0);
            step_contract_copy(clean_step, s);
            cJSON_AddItemToArray(new_arr, clean_step);
            continue;
        }

        if (level && !step_type_known(s)) {
            cJSON_AddItemToArray(new_arr, cJSON_Duplicate(s, 1));
            continue;
        }

        /* Check for delay step */
        if (strcasecmp(tstr, "Delay") == 0 || (delay_val > 0 && (!cmd || !cmd[0]))) {
            cJSON *clean_step = cJSON_CreateObject();
            cJSON_AddStringToObject(clean_step, "type", "Delay");
            cJSON_AddStringToObject(clean_step, "command", "");
            cJSON_AddStringToObject(clean_step, "deviceId", "0");
            cJSON_AddNumberToObject(clean_step, "delay", delay_val > 0 ? delay_val : 1000);
            step_contract_copy(clean_step, s);
            cJSON_AddItemToArray(new_arr, clean_step);
            continue;
        }

        /* Check for BT or IR command step */
        if (cmd && cmd[0]) {
            cJSON *clean_step = cJSON_CreateObject();
            int is_bt = strcasecmp(tstr, "BTCommand") == 0 || strncmp(cmd, "HID:", 4) == 0 || strncmp(cmd, "BT:", 3) == 0;
            cJSON_AddStringToObject(clean_step, "type", is_bt ? "BTCommand" : "Command");
            cJSON_AddStringToObject(clean_step, "command", cmd);
            const char *step_cmd_id = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(s, "commandId"));
            if (step_cmd_id && step_cmd_id[0]) {
                cJSON_AddStringToObject(clean_step, "commandId", step_cmd_id);
            }
            const char *step_tr = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(s, "transport"));
            int step_tr_bit = step_tr ? device_transport_bit(step_tr) : 0;
            if (step_tr_bit) {
                cJSON_AddStringToObject(clean_step, "transport", device_transport_name(step_tr_bit));
            }
            /* The plugin a step of a device with several plugins goes to (a command name two
             * plugins share); kept for a plugin step or a step without a transport. On another
             * transport, or on a Bluetooth step, no command would match it, so it is dropped. */
            const char *step_plug = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(s, "plugin"));
            if (!is_bt && plugin_mgr_is_safe_id(step_plug) && (!step_tr_bit || step_tr_bit == DEV_TR_PLUGIN)) {
                cJSON_AddStringToObject(clean_step, "plugin", step_plug);
            }
            cJSON_AddStringToObject(clean_step, "deviceId", (dev_id && dev_id[0]) ? dev_id : "0");
            if (delay_val > 0) {
                cJSON_AddNumberToObject(clean_step, "delay", delay_val);
            }
            if (hold_val > 0 && !is_bt) {
                cJSON_AddNumberToObject(clean_step, "hold", hold_val); /* a raw BTCommand is always a tap */
            }
            /* the fixed value of a Home Assistant slider or select (12.4), at most what a stored
             * step holds (step_value.h: a number, or a text of 1 to STEP_VALUE_MAX - 2 bytes).
             * Anything else is kept as false: the save's check (hw_steps_value_check, after
             * this) answers it "value out of range", and nothing larger reaches the flash. The
             * save drops a value whose command takes none (hw_steps_drop_unused_values). */
            const cJSON *step_val = cJSON_GetObjectItemCaseSensitive(s, "value");
            if (!is_bt && step_val && !cJSON_IsNull(step_val)) {
                int fits = (cJSON_IsNumber(step_val) && step_val->valuedouble == step_val->valuedouble) ||
                           (cJSON_IsString(step_val) && step_val->valuestring && step_val->valuestring[0] &&
                            strlen(step_val->valuestring) <= STEP_VALUE_MAX - 2);
                cJSON_AddItemToObject(clean_step, "value", fits ? cJSON_Duplicate(step_val, 1) : cJSON_CreateFalse());
            }
            step_contract_copy(clean_step, s);
            cJSON_AddItemToArray(new_arr, clean_step);
        }
    }

    /* Replace elements in steps with new_arr */
    while (cJSON_GetArraySize(steps) > 0) {
        cJSON_DeleteItemFromArray(steps, 0);
    }
    while (cJSON_GetArraySize(new_arr) > 0) {
        cJSON *item = cJSON_DetachItemFromArray(new_arr, 0);
        cJSON_AddItemToArray(steps, item);
    }
    cJSON_Delete(new_arr);
}

void sanitize_activity_steps(cJSON *steps) { sanitize_steps(steps, 1); }

void sanitize_power_steps(cJSON *steps) { sanitize_steps(steps, 0); }

/* ---- what the Hub cannot run in an activity's sequence (docs/API.md 4.6c) ---- */

static int key_in(const char *key, const char *const *keys) {
    for (; *keys; keys++)
        if (strcmp(key, *keys) == 0) return 1;
    return 0;
}

static int leaf_problem(const cJSON *leaf, char *why, size_t len) {
    static const char *const keys[] = {"deviceId", "is", "value", "at", "wait_ms", "assumed", NULL};
    const cJSON *m, *is = cJSON_GetObjectItemCaseSensitive(leaf, "is");
    const cJSON *value = cJSON_GetObjectItemCaseSensitive(leaf, "value"), *at = cJSON_GetObjectItemCaseSensitive(leaf, "at");
    const cJSON *wait = cJSON_GetObjectItemCaseSensitive(leaf, "wait_ms"), *as = cJSON_GetObjectItemCaseSensitive(leaf, "assumed");
    char id[33];
    const char *text = NULL;
    cJSON_ArrayForEach(m, leaf) {
        if (key_in(m->string, keys)) continue;
        snprintf(why, len, "unknown condition key \"%.40s\"", m->string);
        return -1;
    }
    cond_device_id(cJSON_GetObjectItemCaseSensitive(leaf, "deviceId"), id, sizeof(id));
    int kind = cond_is_of(leaf);
    if (!id[0] || strcmp(id, "0") == 0 || strlen(id) > 31) text = "a condition needs a deviceId";
    else if (!is) text = "a condition needs \"is\"";
    else if (!kind) {
        snprintf(why, len, "unknown condition \"is\": \"%.40s\"", cJSON_IsString(is) ? is->valuestring : "");
        return -1;
    } else if (kind == COND_IS_INPUT && (!cJSON_IsString(value) || !value->valuestring[0]))
        text = "\"is\": \"input\" needs a value, the name of an input";
    else if (kind != COND_IS_INPUT && value) text = "a condition takes a value only with \"is\": \"input\"";
    else if (at && (!cJSON_IsString(at) || strcmp(at->valuestring, "start") != 0)) text = "at must be start";
    else if (wait && !(cJSON_IsNumber(wait) && wait->valuedouble >= 0 && wait->valuedouble <= STEP_COND_WAIT_MAX_MS &&
                       wait->valuedouble == wait->valueint))
        text = "wait_ms must be a whole number from 0 to 30000";
    else if (at && wait) text = "wait_ms cannot be used with \"at\": \"start\"";
    else if (as && !cJSON_IsBool(as)) text = "assumed must be true or false";
    else if (cJSON_IsTrue(as) && (kind == COND_IS_AVAILABLE || kind == COND_IS_LINK))
        text = "assumed is only for on, off and input";
    if (text) snprintf(why, len, "%s", text);
    return text ? -1 : 0;
}

static int cond_problem(const cJSON *when, int level, int *leaves, char *why, size_t len) {
    const cJSON *parts, *p;
    const char *text = NULL;
    if (!cJSON_IsObject(when)) text = "a condition must be an object";
    else if (level > STEP_COND_LEVELS) text = "a condition has more than 3 levels";
    if (text) {
        snprintf(why, len, "%s", text);
        return -1;
    }
    int op = cond_group_of(when, &parts);
    if (op == COND_OP_LEAF) {
        if (leaf_problem(when, why, len) != 0) return -1;
        if (++*leaves <= STEP_COND_LEAVES) return 0;
        snprintf(why, len, "a condition has more than %d parts", STEP_COND_LEAVES);
        return -1;
    }
    cJSON_ArrayForEach(p, when) {
        if (p == parts) continue;
        snprintf(why, len, "\"%s\" stands alone in a condition, not with \"%.40s\"", parts->string, p->string);
        return -1;
    }
    if (op == COND_OP_NOT) return cond_problem(parts, level + 1, leaves, why, len);
    if (!cJSON_IsArray(parts) || !parts->child) {
        snprintf(why, len, "\"%s\" needs a list of conditions", parts->string);
        return -1;
    }
    cJSON_ArrayForEach(p, parts) if (cond_problem(p, level + 1, leaves, why, len) != 0) return -1;
    return 0;
}

static int if_step_problem(const cJSON *step, int level, char *why, size_t len) {
    static const char *const keys[] = {"type", "when", "on_unknown", "then", "else", NULL};
    const cJSON *m, *when = cJSON_GetObjectItemCaseSensitive(step, "when");
    const cJSON *then = cJSON_GetObjectItemCaseSensitive(step, "then"), *other = cJSON_GetObjectItemCaseSensitive(step, "else");
    const char *u = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(step, "on_unknown"));
    const char *text = NULL;
    int leaves = 0;
    cJSON_ArrayForEach(m, step) {
        if (key_in(m->string, keys)) continue;
        if (strcmp(m->string, "complete") == 0 || strcmp(m->string, "verify") == 0 || strcmp(m->string, "on_fail") == 0)
            snprintf(why, len, "an If step takes no %s", m->string);
        else snprintf(why, len, "unknown key \"%.40s\" in an If step", m->string);
        return -1;
    }
    if (level > STEP_IF_LEVELS) text = "more than 3 If steps in each other";
    else if (!when) text = "an If step needs a condition in \"when\"";
    else if (cond_problem(when, 1, &leaves, why, len) != 0) return -1;
    else if (!u || (strcmp(u, "then") != 0 && strcmp(u, "else") != 0)) text = "on_unknown must be then or else";
    else if (!cJSON_IsArray(then) || !cJSON_IsArray(other)) text = "then and else must be lists of steps";
    else if (!then->child && !other->child) text = "both branches of an If step are empty";
    if (text) snprintf(why, len, "%s", text);
    return text ? -1 : 0;
}

typedef struct {
    char *why;
    size_t len;
    int steps, ifs;
} seq_check_t;

/* step_list_fn: one list of the sequence */
static int list_problem(cJSON *steps, const char *name, void *user) {
    seq_check_t *k = (seq_check_t *)user;
    const cJSON *st;
    char text[160] = "";
    int level = 1, i = -1;
    for (const char *c = name; (c = strchr(c, '[')); c++) level++;
    cJSON_ArrayForEach(st, steps) {
        i++;
        k->steps++;
        const char *type = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(st, "type"));
        const char *cmd = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(st, "command"));
        if (!step_type_known(st)) snprintf(text, sizeof(text), "unknown step type \"%.40s\"", type);
        else if (step_is_if(st)) {
            k->ifs++;
            if_step_problem(st, level, text, sizeof(text));
        } else if (level > 1 && ((type && (strcasecmp(type, "Switched") == 0 || strcasecmp(type, "ActivitySwitched") == 0)) ||
                                 (cmd && strcasecmp(cmd, "Switched") == 0)))
            snprintf(text, sizeof(text), "a Switched step cannot be in a branch");
        if (!text[0]) continue;
        snprintf(k->why, k->len, "%s[%d]: %s", name, i, text);
        return -1;
    }
    return 0;
}

int config_sequence_problem(const cJSON *steps, const char *seq, char *why, size_t why_len) {
    seq_check_t k = {.why = why, .len = why_len};
    if (why_len) why[0] = '\0';
    if (!cJSON_IsArray(steps)) return 0;
    if (step_lists_each((cJSON *)steps, seq, list_problem, &k) != 0) return -1;
    if (!k.ifs || k.steps <= MAX_ACTIVITY_STEPS) return 0;
    snprintf(why, why_len, "%s: more than %d steps with those of every branch", seq, MAX_ACTIVITY_STEPS);
    return -1;
}

int no_if_steps(const cJSON *steps, const char *seq, char *why, size_t why_len) {
    const cJSON *st;
    int i = -1;
    cJSON_ArrayForEach(st, steps) {
        i++;
        if (!step_is_if(st)) continue;
        snprintf(why, why_len, "%s[%d]: an If step is only for the start and stop sequence of an activity", seq, i);
        return -1;
    }
    return 0;
}

int config_activity_problem(const cJSON *activity, char *why, size_t why_len) {
    static const char *const seqs[] = {"startSequence", "stopSequence"};
    for (int i = 0; i < 2; i++)
        if (config_sequence_problem(cJSON_GetObjectItemCaseSensitive(activity, seqs[i]), seqs[i], why, why_len) != 0) return -1;
    return 0;
}

/* ---- the inputs that conditions name ---- */

typedef struct {
    const char *dev_id;
    const cJSON *was, *now; /* the device before and after a save */
    const char *list;       /* the steps looked at, and the place in them */
    int at;
    char *why;
    size_t len;
} dropped_t;

static int has_input(const cJSON *dev, const char *name) {
    const char *n = device_inputs_find(dev, name);
    return n && strcmp(n, name) == 0;
}

/* cond_leaf_fn */
static int leaf_input_dropped(const cJSON *leaf, void *user) {
    dropped_t *k = (dropped_t *)user;
    char id[32];
    const char *value = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(leaf, "value"));
    cond_device_id(cJSON_GetObjectItemCaseSensitive(leaf, "deviceId"), id, sizeof(id));
    if (cond_is_of(leaf) != COND_IS_INPUT || !value || strcmp(id, k->dev_id) != 0 || !has_input(k->was, value) ||
        has_input(k->now, value)) return 0;
    snprintf(k->why, k->len, "inputs: \"%.63s\" is used by a condition, %s[%d]", value, k->list, k->at);
    return 1;
}

/* step_list_fn */
static int list_input_dropped(cJSON *steps, const char *name, void *user) {
    dropped_t *k = (dropped_t *)user;
    const cJSON *st;
    k->list = name;
    k->at = -1;
    cJSON_ArrayForEach(st, steps) {
        k->at++;
        if (step_is_if(st) && cond_leaves_each(cJSON_GetObjectItemCaseSensitive(st, "when"), 1, leaf_input_dropped, k)) return 1;
    }
    return 0;
}

int config_input_dropped(const cJSON *activities, const char *dev_id, const cJSON *was, const cJSON *now, char *why, size_t why_len) {
    static const char *const seqs[] = {"startSequence", "stopSequence"};
    dropped_t k = {.dev_id = dev_id, .was = was, .now = now, .why = why, .len = why_len};
    const cJSON *a = NULL, *list = cJSON_IsArray(activities) ? activities : cJSON_GetObjectItemCaseSensitive(activities, "activities");
    cJSON_ArrayForEach(a, list) {
        for (int s = 0; s < 2; s++) {
            if (!step_lists_each(cJSON_GetObjectItemCaseSensitive(a, seqs[s]), seqs[s], list_input_dropped, &k)) continue;
            const char *name = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(a, "name"));
            size_t n = strlen(why);
            snprintf(why + n, why_len - n, " of activity \"%.60s\"", name ? name : "");
            return 1;
        }
    }
    return 0;
}

/* The activity's Display Order; one without a number goes after all numbered ones */
static double activity_order(const cJSON *a) {
    const cJSON *o = cJSON_IsObject(a) ? cJSON_GetObjectItemCaseSensitive(a, "order") : NULL;
    return cJSON_IsNumber(o) ? o->valuedouble : 1e18;
}

/* Every reader (both web UIs, the remotes' "yours" order, hbus, MQTT) lists the activities in
 * array order, so the array is kept sorted by Display Order. Stable: equal orders keep their
 * place. */
static int sort_activities_by_order(cJSON *acts) {
    int n = cJSON_GetArraySize(acts);
    if (n < 2) return 0;
    cJSON **items = malloc((size_t)n * sizeof(*items));
    if (!items) return 0;
    int k = 0;
    cJSON *a = NULL;
    cJSON_ArrayForEach(a, acts) items[k++] = a;
    int moved = 0;
    for (int i = 1; i < n; i++) {
        cJSON *cur = items[i];
        double ord = activity_order(cur);
        int j = i - 1;
        while (j >= 0 && activity_order(items[j]) > ord) {
            items[j + 1] = items[j];
            j--;
            moved = 1;
        }
        items[j + 1] = cur;
    }
    if (moved) {
        for (int i = 0; i < n; i++) cJSON_DetachItemViaPointer(acts, items[i]);
        for (int i = 0; i < n; i++) cJSON_AddItemToArray(acts, items[i]);
    }
    free(items);
    return moved;
}

/* An activity without a Display Order gets its own, after the highest one (99 at most, as the
 * editor's field), so both web UIs show the number the Hub sorts by. Returns how many got one. */
static int number_unordered_activities(cJSON *acts) {
    double max = 0;
    int missing = 0;
    cJSON *a = NULL;
    cJSON_ArrayForEach(a, acts) {
        if (!cJSON_IsObject(a)) continue;
        const cJSON *o = cJSON_GetObjectItemCaseSensitive(a, "order");
        if (cJSON_IsNumber(o)) {
            if (o->valuedouble > max) max = o->valuedouble;
        } else {
            missing++;
        }
    }
    if (!missing) return 0;
    cJSON_ArrayForEach(a, acts) {
        if (!cJSON_IsObject(a) || cJSON_IsNumber(cJSON_GetObjectItemCaseSensitive(a, "order"))) continue;
        if (max < 99) max = max + 1 > 99 ? 99 : max + 1;
        cJSON_DeleteItemFromObjectCaseSensitive(a, "order");
        cJSON_AddNumberToObject(a, "order", max);
    }
    return missing;
}

void sanitize_activities_json(cJSON *root) {
    (void)sanitize_activities_json_changed(root);
}

int sanitize_activities_json_changed(cJSON *root) {
    if (!root) return 0;
    cJSON *acts = cJSON_GetObjectItemCaseSensitive(root, "activities");
    if (!acts || !cJSON_IsArray(acts)) return 0;

    /* sorted first: the ones without an order are last, and keep that place with their number */
    int changed = sort_activities_by_order(acts);
    changed |= number_unordered_activities(acts) > 0;

    cJSON *a = NULL;
    cJSON_ArrayForEach(a, acts) {
        if (!a || !cJSON_IsObject(a)) continue;

        /* A start request finds the first activity of an id: say when one cannot be reached */
        char aid[32] = "";
        cJSON *jaid = cJSON_GetObjectItemCaseSensitive(a, "id");
        if (cJSON_IsString(jaid) && jaid->valuestring) snprintf(aid, sizeof(aid), "%s", jaid->valuestring);
        else json_number_text(jaid, aid, sizeof(aid));
        if (!aid[0]) {
            fprintf(stderr, "[!] Config: activity without an id cannot be started\n");
        } else {
            cJSON *prev = NULL;
            cJSON_ArrayForEach(prev, acts) {
                if (prev == a) break;
                char pid[32] = "";
                cJSON *jp = cJSON_GetObjectItemCaseSensitive(prev, "id");
                if (cJSON_IsString(jp) && jp->valuestring) snprintf(pid, sizeof(pid), "%s", jp->valuestring);
                else json_number_text(jp, pid, sizeof(pid));
                if (strcmp(pid, aid) == 0) {
                    fprintf(stderr, "[!] Config: activity id \"%s\" is used twice: only the first is used\n", aid);
                    break;
                }
            }
        }

        cJSON *aname = cJSON_GetObjectItemCaseSensitive(a, "name");
        if (cJSON_IsString(aname) && aname->valuestring) {
            char clean[256];
            clean_display_name(aname->valuestring, clean, sizeof(clean));
            if (strcmp(clean, aname->valuestring) != 0) {
                cJSON_ReplaceItemInObjectCaseSensitive(a, "name", cJSON_CreateString(clean[0] ? clean : "Activity"));
            }
        }

        cJSON *start_seq = cJSON_GetObjectItemCaseSensitive(a, "startSequence");
        if (start_seq) sanitize_activity_steps(start_seq);

        cJSON *stop_seq = cJSON_GetObjectItemCaseSensitive(a, "stopSequence");
        if (stop_seq) sanitize_activity_steps(stop_seq);
    }
    return changed;
}
