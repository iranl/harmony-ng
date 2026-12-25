/* Stock configuration object, see hbus_config.h. */
#define _GNU_SOURCE
#include "hbus_config.h"
#include "config_store.h"
#include "sha256.h"
#include "json_number.h"
#include "step_condition.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>

/* ------------------------------------------------------------------------------------------ */

static uint32_t crc32_of(const char *s) {
    uint32_t crc = 0xFFFFFFFFu;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        crc ^= *p;
        for (int k = 0; k < 8; k++) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

static int is_numeric_id(const char *id) {
    if (!id || !id[0]) return 0;
    const char *p = id;
    if (*p == '-') p++;
    if (!*p) return 0;
    for (; *p; p++) if (!isdigit((unsigned char)*p)) return 0;
    return 1;
}

void hbus_numeric_id(const char *id, char *out, size_t cap) {
    if (!id) id = "";
    if (is_numeric_id(id)) snprintf(out, cap, "%s", id);
    else snprintf(out, cap, "%u", (unsigned)(crc32_of(id) & 0x7FFFFFFFu));
}

static const char *obj_str(const cJSON *o, const char *k) {
    const cJSON *j = cJSON_GetObjectItemCaseSensitive(o, k);
    return (j && cJSON_IsString(j) && j->valuestring) ? j->valuestring : "";
}

static void id_of(const cJSON *d, char *out, size_t cap) {
    const cJSON *j = cJSON_GetObjectItemCaseSensitive(d, "id");
    if (j && cJSON_IsString(j) && j->valuestring) snprintf(out, cap, "%s", j->valuestring);
    else if (!json_number_text(j, out, cap)) out[0] = '\0';
}

static const cJSON *list_of(const cJSON *root, const char *key) {
    if (!root) return NULL;
    return cJSON_IsArray(root) ? root : cJSON_GetObjectItemCaseSensitive(root, key);
}

int hbus_resolve_id(const char *numeric, char *out, size_t cap) {
    if (!numeric) return 0;
    const char *keys[2] = { "devices", "activities" };
    cfg_snap_t *snaps[2] = { NULL, NULL };
    const cJSON *roots[2] = { config_store_devices_acquire(&snaps[0]), config_store_activities_acquire(&snaps[1]) };
    int found = 0;
    for (int r = 0; r < 2 && !found; r++) {
        const cJSON *list = list_of(roots[r], keys[r]);
        cJSON *it = NULL;
        cJSON_ArrayForEach(it, list) {
            char id[32], num[32];
            id_of(it, id, sizeof(id));
            if (!id[0]) continue;
            hbus_numeric_id(id, num, sizeof(num));
            if (strcmp(num, numeric) == 0) {
                snprintf(out, cap, "%s", id);
                found = 1;
                break;
            }
        }
    }
    config_store_release(&snaps[0]);
    config_store_release(&snaps[1]);
    if (!found) snprintf(out, cap, "%s", numeric);
    return found;
}

static char *read_text(const char *path, size_t *len_out) {
    FILE *f = fopen(path, "r");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz < 0 || sz > 1024 * 1024) {
        fclose(f);
        return NULL;
    }
    char *buf = (char *)malloc((size_t)sz + 1);
    if (!buf) {
        fclose(f);
        return NULL;
    }
    size_t n = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    buf[n] = '\0';
    if (len_out) *len_out = n;
    return buf;
}

void hbus_inventory_version(char out[9]) {
    size_t dlen = 0, alen = 0;
    char *dtxt = read_text(HARMONY_DEVICES_FILE, &dlen);
    char *atxt = read_text(HARMONY_ACTIVITIES_FILE, &alen);
    sha256_ctx_t ctx;
    sha256_init(&ctx);
    if (dtxt) sha256_update(&ctx, (const uint8_t *)dtxt, dlen);
    if (atxt) sha256_update(&ctx, (const uint8_t *)atxt, alen);
    uint8_t digest[32];
    sha256_final(digest, &ctx);
    snprintf(out, 9, "%02x%02x%02x%02x", digest[0], digest[1], digest[2], digest[3]);
    free(dtxt);
    free(atxt);
}

/* ------------------------------------------------------------------------------------------ */

const char *hbus_control_group(const char *c) {
    if (!c || !c[0]) return "Miscellaneous";
    if (strncasecmp(c, "Power", 5) == 0) return "Power";
    if (strncasecmp(c, "Volume", 6) == 0 || strcasecmp(c, "Mute") == 0) return "Volume";
    if (strncasecmp(c, "Channel", 7) == 0 || strcasecmp(c, "PrevChannel") == 0) return "Channel";
    if (strlen(c) == 1 && isdigit((unsigned char)c[0])) return "NumericBasic";
    if (strcasecmp(c, "Play") == 0 || strcasecmp(c, "Pause") == 0 || strcasecmp(c, "Stop") == 0 ||
        strcasecmp(c, "Rewind") == 0 || strcasecmp(c, "FastForward") == 0 || strcasecmp(c, "Record") == 0 ||
        strcasecmp(c, "SkipForward") == 0 || strcasecmp(c, "SkipBackward") == 0 || strcasecmp(c, "PlayPause") == 0) return "TransportBasic";
    if (strncasecmp(c, "Direction", 9) == 0 || strcasecmp(c, "Select") == 0 || strcasecmp(c, "OK") == 0 ||
        strcasecmp(c, "Back") == 0 || strcasecmp(c, "Menu") == 0 || strcasecmp(c, "Exit") == 0 ||
        strcasecmp(c, "Home") == 0 || strcasecmp(c, "Guide") == 0 || strcasecmp(c, "Info") == 0) return "NavigationBasic";
    return "Miscellaneous";
}

/* {"name","label","action":"{\"command\":...,\"type\":\"IRCommand\",\"deviceId\":...}"} */
static cJSON *make_function(const char *cmd, const char *dev_numeric) {
    cJSON *f = cJSON_CreateObject();
    cJSON_AddStringToObject(f, "name", cmd);
    cJSON_AddStringToObject(f, "label", cmd);
    cJSON *act = cJSON_CreateObject();
    cJSON_AddStringToObject(act, "command", cmd);
    cJSON_AddStringToObject(act, "type", "IRCommand");
    cJSON_AddStringToObject(act, "deviceId", dev_numeric);
    char *txt = cJSON_PrintUnformatted(act);
    cJSON_Delete(act);
    cJSON_AddStringToObject(f, "action", txt ? txt : "");
    free(txt);
    return f;
}

/* Adds (cmd, device) to the group array, creating the group when needed */
static void add_to_groups(cJSON *groups, const char *cmd, const char *dev_numeric) {
    const char *gname = hbus_control_group(cmd);
    cJSON *g = NULL;
    cJSON *it = NULL;
    cJSON_ArrayForEach(it, groups) {
        if (strcmp(obj_str(it, "name"), gname) == 0) { g = it; break; }
    }
    if (!g) {
        g = cJSON_CreateObject();
        cJSON_AddStringToObject(g, "name", gname);
        cJSON_AddArrayToObject(g, "function");
        cJSON_AddItemToArray(groups, g);
    }
    cJSON *fn = cJSON_GetObjectItemCaseSensitive(g, "function");
    /* one entry per command name */
    cJSON *f = NULL;
    cJSON_ArrayForEach(f, fn) {
        if (strcmp(obj_str(f, "name"), cmd) == 0) return;
    }
    cJSON_AddItemToArray(fn, make_function(cmd, dev_numeric));
}

static cJSON *device_control_groups(const cJSON *dev, const char *dev_numeric) {
    cJSON *groups = cJSON_CreateArray();
    const cJSON *c = NULL;
    cJSON_ArrayForEach(c, cJSON_GetObjectItemCaseSensitive(dev, "commands")) {
        const char *nm = cJSON_IsString(c) ? c->valuestring : obj_str(c, "name");
        if (nm && nm[0]) add_to_groups(groups, nm, dev_numeric);
    }
    return groups;
}

/* Home Assistant devices are not listed on port 8088 (docs/API.md 12.1, 1.12): type
 * HomeAssistant with ha.key (net_device.h device_is_home_assistant); without ha.key (a downgrade
 * dropped it, 12.3) the device is a plain one and listed */
static int is_home_assistant(const cJSON *d) {
    const cJSON *ha = cJSON_GetObjectItemCaseSensitive(d, "ha");
    return strcasecmp(obj_str(d, "type"), "HomeAssistant") == 0 &&
           cJSON_IsString(cJSON_GetObjectItemCaseSensitive(ha, "key"));
}

static const cJSON *find_device(const cJSON *devs, const char *id) {
    cJSON *d = NULL;
    cJSON_ArrayForEach(d, devs) {
        char did[32];
        id_of(d, did, sizeof(did));
        if (strcmp(did, id) == 0) return d;
    }
    return NULL;
}

typedef struct {
    char (*ids)[32];
    int n;
} act_ids_t;

/* step_list_fn: the devices of its steps */
static int ids_of_list(cJSON *steps, const char *name, void *user) {
    act_ids_t *a = (act_ids_t *)user;
    const cJSON *st = NULL;
    (void)name;
    cJSON_ArrayForEach(st, steps) {
        char did[32];
        const cJSON *j = cJSON_GetObjectItemCaseSensitive(st, "deviceId");
        if (j && cJSON_IsString(j) && j->valuestring) snprintf(did, sizeof(did), "%s", j->valuestring);
        else if (!json_number_text(j, did, sizeof(did))) continue;
        int dup = 0;
        for (int i = 0; i < a->n; i++) if (strcmp(a->ids[i], did) == 0) dup = 1;
        if (!dup && a->n < 16) snprintf(a->ids[a->n++], 32, "%s", did);
    }
    return 0;
}

/* Device ids an activity uses: its sequences' steps, those in the branches of an If step included (a device
 * that only a condition names is not switched on with it), plus an optional deviceIds list */
int hbus_activity_devices(const cJSON *act, char ids[16][32]) {
    act_ids_t of_steps = {.ids = ids};
    const char *seqs[2] = { "startSequence", "stopSequence" };
    for (int s = 0; s < 2; s++)
        step_lists_each(cJSON_GetObjectItemCaseSensitive(act, seqs[s]), seqs[s], ids_of_list, &of_steps);
    int n = of_steps.n;
    const cJSON *extra = NULL;
    cJSON_ArrayForEach(extra, cJSON_GetObjectItemCaseSensitive(act, "deviceIds")) {
        if (!cJSON_IsString(extra) || !extra->valuestring) continue;
        int dup = 0;
        for (int i = 0; i < n; i++) if (strcmp(ids[i], extra->valuestring) == 0) dup = 1;
        if (!dup && n < 16) snprintf(ids[n++], 32, "%s", extra->valuestring);
    }
    return n;
}

static cJSON *make_activity(const cJSON *act, const cJSON *devs, int is_power_off) {
    cJSON *a = cJSON_CreateObject();
    char id[32], num[32];
    if (is_power_off) {
        snprintf(num, sizeof(num), "-1");
        cJSON_AddStringToObject(a, "id", "-1");
        cJSON_AddStringToObject(a, "label", "PowerOff");
        cJSON_AddStringToObject(a, "type", "PowerOff");
        cJSON_AddNumberToObject(a, "activityOrder", 0);
    } else {
        id_of(act, id, sizeof(id));
        hbus_numeric_id(id, num, sizeof(num));
        cJSON_AddStringToObject(a, "id", num);
        cJSON_AddStringToObject(a, "label", obj_str(act, "name"));
        const char *type = obj_str(act, "type");
        cJSON_AddStringToObject(a, "type", type[0] ? type : "VirtualGeneric");
        const cJSON *ord = cJSON_GetObjectItemCaseSensitive(act, "order");
        cJSON_AddNumberToObject(a, "activityOrder", (ord && cJSON_IsNumber(ord)) ? ord->valueint : 0);
    }
    cJSON_AddBoolToObject(a, "isTuningDefault", 0);
    cJSON *groups = cJSON_AddArrayToObject(a, "controlGroup");
    cJSON *fixit = cJSON_AddObjectToObject(a, "fixit");
    if (!is_power_off) {
        char ids[16][32];
        int n = hbus_activity_devices(act, ids);
        for (int i = 0; i < n; i++) {
            const cJSON *dev = find_device(devs, ids[i]);
            if (!dev || is_home_assistant(dev)) continue;
            char dnum[32];
            hbus_numeric_id(ids[i], dnum, sizeof(dnum));
            const cJSON *c = NULL;
            cJSON_ArrayForEach(c, cJSON_GetObjectItemCaseSensitive(dev, "commands")) {
                const char *nm = cJSON_IsString(c) ? c->valuestring : obj_str(c, "name");
                if (nm && nm[0]) add_to_groups(groups, nm, dnum);
            }
            cJSON *fx = cJSON_CreateObject();
            cJSON_AddStringToObject(fx, "id", dnum);
            cJSON_AddStringToObject(fx, "Power", "On");
            cJSON_AddStringToObject(fx, "Input", "");
            cJSON_AddBoolToObject(fx, "isRelativePower", 0);
            cJSON_AddStringToObject(fx, "isManualPower", "false");
            cJSON_AddItemToObject(fixit, dnum, fx);
        }
    }
    cJSON_AddArrayToObject(a, "sequences");
    cJSON_AddArrayToObject(a, "rules");
    return a;
}

cJSON *hbus_build_config(const char *remote_id, const char *inventory_version) {
    cfg_snap_t *dsnap = NULL, *asnap = NULL;
    const cJSON *droot = config_store_devices_acquire(&dsnap);
    const cJSON *aroot = config_store_activities_acquire(&asnap);
    const cJSON *devs = list_of(droot, "devices");
    const cJSON *acts = list_of(aroot, "activities");
    cJSON *root = cJSON_CreateObject();
    cJSON *activity = cJSON_AddArrayToObject(root, "activity");
    cJSON *a = NULL;
    cJSON_ArrayForEach(a, acts) {
        char id[32];
        id_of(a, id, sizeof(id));
        if (!id[0]) continue;
        cJSON_AddItemToArray(activity, make_activity(a, devs, 0));
    }
    cJSON_AddItemToArray(activity, make_activity(NULL, devs, 1));

    cJSON *device = cJSON_AddArrayToObject(root, "device");
    cJSON *d = NULL;
    cJSON_ArrayForEach(d, devs) {
        char id[32], num[32];
        id_of(d, id, sizeof(id));
        if (!id[0] || is_home_assistant(d)) continue;
        hbus_numeric_id(id, num, sizeof(num));
        cJSON *o = cJSON_CreateObject();
        cJSON_AddStringToObject(o, "id", num);
        cJSON_AddStringToObject(o, "label", obj_str(d, "name"));
        const char *type = obj_str(d, "type");
        cJSON_AddStringToObject(o, "type", type[0] ? type : "Other");
        cJSON_AddStringToObject(o, "manufacturer", obj_str(d, "manufacturer"));
        cJSON_AddStringToObject(o, "model", obj_str(d, "model"));
        cJSON_AddStringToObject(o, "deviceTypeDisplayName", type[0] ? type : "Other");
        cJSON_AddItemToObject(o, "controlGroup", device_control_groups(d, num));
        cJSON_AddStringToObject(o, "isManualPower", "false");
        cJSON_AddBoolToObject(o, "IsKeyboardAssociated", 0);
        cJSON_AddArrayToObject(o, "Capabilities");
        cJSON_AddNumberToObject(o, "DongleRFID", 0);
        cJSON_AddItemToArray(device, o);
    }

    cJSON *global = cJSON_AddObjectToObject(root, "global");
    char ts[80];
    snprintf(ts, sizeof(ts), "%s;%s", inventory_version ? inventory_version : "", remote_id ? remote_id : "");
    cJSON_AddStringToObject(global, "timeStampHash", ts);
    cJSON_AddStringToObject(global, "locale", "en-US");
    cJSON_AddObjectToObject(root, "content");
    cJSON_AddArrayToObject(root, "sequence");
    config_store_release(&dsnap);
    config_store_release(&asnap);
    return root;
}

/* The running activity's channel device: the first of its devices with a digit command */
int hbus_channel_device_in(const cJSON *aroot, const cJSON *droot, const char *cur, char *out, size_t cap) {
    const cJSON *acts = aroot ? (cJSON_IsArray(aroot) ? aroot : cJSON_GetObjectItemCaseSensitive(aroot, "activities")) : NULL;
    const cJSON *devs = droot ? (cJSON_IsArray(droot) ? droot : cJSON_GetObjectItemCaseSensitive(droot, "devices")) : NULL;
    cJSON *a = NULL;
    cJSON_ArrayForEach(a, acts) {
        const cJSON *j = cJSON_GetObjectItemCaseSensitive(a, "id");
        char aid[32] = "";
        if (j && cJSON_IsString(j) && j->valuestring) snprintf(aid, sizeof(aid), "%s", j->valuestring);
        else if (j && cJSON_IsNumber(j)) json_number_text(j, aid, sizeof(aid));
        if (strcmp(aid, cur) != 0) continue;
        /* the same device list as the configuration object: sequence steps plus deviceIds */
        char ids[16][32];
        int nids = hbus_activity_devices(a, ids);
        for (int s = 0; s < nids; s++) {
            const char *did = ids[s];
            cJSON *d = NULL;
            cJSON_ArrayForEach(d, devs) {
                const cJSON *ij = cJSON_GetObjectItemCaseSensitive(d, "id");
                char xid[32] = "";
                if (ij && cJSON_IsString(ij) && ij->valuestring) snprintf(xid, sizeof(xid), "%s", ij->valuestring);
                else if (ij && cJSON_IsNumber(ij)) json_number_text(ij, xid, sizeof(xid));
                if (strcmp(xid, did) != 0) continue;
                if (is_home_assistant(d)) continue; /* not on 8088 (12.1) */
                const cJSON *c = NULL;
                cJSON_ArrayForEach(c, cJSON_GetObjectItemCaseSensitive(d, "commands")) {
                    const char *nm = cJSON_IsString(c) ? c->valuestring : NULL;
                    if (!nm) {
                        const cJSON *nj = cJSON_GetObjectItemCaseSensitive(c, "name");
                        nm = (nj && cJSON_IsString(nj)) ? nj->valuestring : NULL;
                    }
                    if (nm && strlen(nm) == 1 && nm[0] >= '0' && nm[0] <= '9') {
                        snprintf(out, cap, "%s", did);
                        return 1;
                    }
                }
            }
        }
        return 0;
    }
    return 0;
}
