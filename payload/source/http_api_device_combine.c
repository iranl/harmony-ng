#include "http_api_device_combine.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "atomic_file.h"
#include "bt_common.h"
#include "bt_route.h"
#include "bt_script.h"
#include "cJSON.h"
#include "config_sanitize.h"
#include "config_store.h"
#include "device_combine.h"
#include "device_state.h"
#include "ha_bridge.h"
#include "http_api_devices.h"
#include "http_server.h"
#include "http_util.h"
#include "hub_cmd.h"
#include "hw_macro.h"
#include "orchestrator.h"
#include "ha_catalog.h"
#include "net_device.h" /* device_is_ha_typed */
#include "remote_slots.h" /* REMOTE_MAP_FILE_MAX */
#include "utf8_cut.h"

/* POST /api/devices/combine (docs/API.md 3.11): devices made into one new Combined device, and
 * everything that named them pointed at it, in one go. Written in an order that leaves a
 * configuration without dangling references at every step: the new device is added first, then
 * the activities and remote maps move to it, and the old devices go last; a failed step puts
 * back what the steps before it wrote. */

#define MAP_FILES 8
#define REMOTE_SLOTS_IN_MAPS 6   /* the first ones: remote_slot1 to 6 */
static const char *const k_map_files[MAP_FILES] = {
    "remote_slot1_map.json", "remote_slot2_map.json", "remote_slot3_map.json", "remote_slot4_map.json",
    "remote_slot5_map.json", "remote_slot6_map.json", "bt_remote_map.json", "web_remote_layouts.json",
};

struct map_change {
    char path[256];
    char *before;  /* the file as it was */
    char *after;   /* the rewritten file, NULL: unchanged */
    int changes;
    struct stat st;
    int renamed;
};

static void id_text(const cJSON *j, char *out, size_t out_sz) {
    out[0] = '\0';
    if (cJSON_IsString(j) && j->valuestring) snprintf(out, out_sz, "%s", j->valuestring);
    else if (cJSON_IsNumber(j)) snprintf(out, out_sz, "%ld", (long)j->valuedouble);
}

static void send_error(int fd, int code, const char *msg) {
    send_json_error(fd, code, msg);
    close(fd);
}

/* The smallest id no device has (and no Home Assistant device had), as device-save picks one */
static void free_device_id(const cJSON *devs, char *out, size_t out_sz) {
    for (int cand = 1;; cand++) {
        snprintf(out, out_sz, "%d", cand);
        int used = 0;
        const cJSON *d;
        cJSON_ArrayForEach(d, devs) {
            char id[64];
            id_text(cJSON_GetObjectItemCaseSensitive(d, "id"), id, sizeof(id));
            if (strcmp(id, out) == 0) {
                used = 1;
                break;
            }
        }
        if (!used && !ha_bridge_id_retired(out)) return;
    }
}

static int write_synced(const char *path, const char *text) {
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return -1;
    size_t len = strlen(text), done = 0;
    while (done < len) {
        ssize_t w = write(fd, text + done, len - done);
        if (w <= 0) break;
        done += (size_t)w;
    }
    int ok = done == len && fsync(fd) == 0;
    close(fd);
    return ok ? 0 : -1;
}

/* The remote maps and layouts with the references moved; read without the configuration lock
 * (the maps are not under it), under the maps' own. -1 with err when one cannot be read (its
 * references could not move: the old devices would leave it pointing at nothing) or would grow
 * past what the Hub reads (REMOTE_MAP_FILE_MAX). */
static int maps_prepare(struct map_change *m, const cJSON *remap, const char *new_id, char *err, size_t err_sz) {
    for (int i = 0; i < MAP_FILES; i++) {
        memset(&m[i], 0, sizeof(m[i]));
        snprintf(m[i].path, sizeof(m[i].path), "%s", config_store_path(k_map_files[i]));
    }
    for (int i = 0; i < MAP_FILES; i++) {
        if (stat(m[i].path, &m[i].st) != 0) continue;
        size_t len = 0;
        m[i].before = read_file_text_alloc(m[i].path, 512 * 1024, &len);
        cJSON *j = m[i].before ? cJSON_Parse(m[i].before) : NULL;
        if (!j) {
            snprintf(err, err_sz, "%s could not be read: fix or remove it first", k_map_files[i]);
            return -1;
        }
        m[i].changes = i == MAP_FILES - 1 ? device_combine_rewrite_layouts(j, remap, new_id)
                                          : device_combine_rewrite_map(j, remap, new_id);
        if (m[i].changes > 0) m[i].after = cJSON_PrintUnformatted(j); /* compact, as the editors save */
        cJSON_Delete(j);
        if (m[i].after && strlen(m[i].after) >= REMOTE_MAP_FILE_MAX) {
            snprintf(err, err_sz, "%s would grow to %zu bytes: the Hub reads less than %d", k_map_files[i],
                     strlen(m[i].after), REMOTE_MAP_FILE_MAX);
            return -1;
        }
    }
    return 0;
}

/* The remotes' own maps as they are, for the number pads they name; one that cannot be read is left
 * out here (maps_prepare() refuses it). The caller frees it. */
static cJSON *slot_maps(void) {
    cJSON *all = cJSON_CreateArray();
    for (int i = 0; i < REMOTE_SLOTS_IN_MAPS; i++) {
        char *txt = read_file_text_alloc(config_store_path(k_map_files[i]), 512 * 1024, NULL);
        cJSON *j = txt ? cJSON_Parse(txt) : NULL;
        if (j) cJSON_AddItemToArray(all, j);
        free(txt);
    }
    return all;
}

static void maps_free(struct map_change *m) {
    for (int i = 0; i < MAP_FILES; i++) {
        free(m[i].before);
        free(m[i].after);
    }
}

/* Writes the rewritten maps: all to temp files first, then each renamed into place. -1 when one
 * could not be written, or was saved by an editor meanwhile (then the renamed ones are put back) */
static int maps_commit(struct map_change *m) {
    char tmp[sizeof(m[0].path) + 16];
    for (int i = 0; i < MAP_FILES; i++) {
        if (!m[i].after) continue;
        snprintf(tmp, sizeof(tmp), "%.255s.combine", m[i].path);
        if (write_synced(tmp, m[i].after) != 0) goto undo;
    }
    for (int i = 0; i < MAP_FILES; i++) {
        if (!m[i].after) continue;
        struct stat now;
        snprintf(tmp, sizeof(tmp), "%.255s.combine", m[i].path);
        if (stat(m[i].path, &now) != 0 || now.st_mtime != m[i].st.st_mtime || now.st_size != m[i].st.st_size ||
            now.st_ino != m[i].st.st_ino || rename(tmp, m[i].path) != 0)
            goto undo;
        m[i].renamed = 1;
    }
    return 0;
undo:
    for (int i = 0; i < MAP_FILES; i++) {
        snprintf(tmp, sizeof(tmp), "%.255s.combine", m[i].path);
        unlink(tmp);
        if (m[i].renamed && m[i].before) atomic_file_write_str(m[i].path, m[i].before);
        m[i].renamed = 0;
    }
    return -1;
}

static void maps_undo(struct map_change *m) {
    for (int i = 0; i < MAP_FILES; i++) {
        if (m[i].renamed && m[i].before) atomic_file_write_str(m[i].path, m[i].before);
    }
}

/* A new device goes before the Home Assistant devices, as device-save stores one (API.md 3.2) */
static void add_before_ha(cJSON *devices, cJSON *dev) {
    int at = 0;
    const cJSON *d;
    cJSON_ArrayForEach(d, devices) {
        if (device_is_ha_typed(d)) {
            cJSON_InsertItemInArray(devices, at, dev);
            return;
        }
        at++;
    }
    cJSON_AddItemToArray(devices, dev);
}

/* The inputs that got another name: [{"deviceId", "from", "to"}] */
static cJSON *inputs_renamed(const cJSON *inputs) {
    cJSON *out = cJSON_CreateArray();
    const cJSON *src;
    cJSON_ArrayForEach(src, inputs) {
        const cJSON *e;
        cJSON_ArrayForEach(e, src) {
            const cJSON *to = cJSON_GetObjectItemCaseSensitive(e, "name");
            if (!e->string || !cJSON_IsString(to) || strcmp(e->string, to->valuestring) == 0) continue;
            cJSON *r = cJSON_CreateObject();
            cJSON_AddStringToObject(r, "deviceId", src->string);
            cJSON_AddStringToObject(r, "from", e->string);
            cJSON_AddStringToObject(r, "to", to->valuestring);
            cJSON_AddItemToArray(out, r);
        }
    }
    return out;
}

static int is_source(const cJSON *remap, const cJSON *dev) {
    char id[64];
    id_text(cJSON_GetObjectItemCaseSensitive(dev, "id"), id, sizeof(id));
    return id[0] && cJSON_GetObjectItemCaseSensitive(remap, id) != NULL;
}

/* What the reply tells about the new device: no connection secrets */
static cJSON *device_summary(const cJSON *dev) {
    cJSON *o = cJSON_CreateObject();
    static const char *const keys[] = { "id", "name", "type", "transports", "controlPort", "plugin", "inputs" };
    for (size_t k = 0; k < sizeof(keys) / sizeof(keys[0]); k++) {
        const cJSON *j = cJSON_GetObjectItemCaseSensitive(dev, keys[k]);
        if (j) cJSON_AddItemToObject(o, keys[k], cJSON_Duplicate(j, 1));
    }
    cJSON *cmds = cJSON_AddArrayToObject(o, "commands");
    const cJSON *c;
    cJSON_ArrayForEach(c, cJSON_GetObjectItemCaseSensitive(dev, "commands")) {
        cJSON *e = cJSON_CreateObject();
        static const char *const ck[] = { "id", "name", "transport", "plugin", "port" };
        for (size_t k = 0; k < sizeof(ck) / sizeof(ck[0]); k++) {
            const cJSON *j = cJSON_GetObjectItemCaseSensitive(c, ck[k]);
            if (j) cJSON_AddItemToObject(e, ck[k], cJSON_Duplicate(j, 1));
        }
        cJSON_AddItemToArray(cmds, e);
    }
    return o;
}

int http_api_device_combine_handle(int client_fd, const char *method, const char *clean_path, const char *body) {
    if (strcmp(clean_path, "/api/devices/combine") != 0) return 0;
    if (strcmp(method, "POST") != 0) {
        send_error(client_fd, 405, "POST only");
        return 1;
    }
    cJSON *req = body ? cJSON_Parse(body) : NULL;
    const cJSON *sources = cJSON_GetObjectItemCaseSensitive(req, "sources");
    const cJSON *jname = cJSON_GetObjectItemCaseSensitive(req, "name");
    int preview = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(req, "preview"));
    if (!cJSON_IsObject(req) || !cJSON_IsArray(sources) || !cJSON_IsString(jname)) {
        cJSON_Delete(req);
        send_error(client_fd, 400, "sources (device ids) and name are needed");
        return 1;
    }
    if (remote_maps_lock() != 0) {
        cJSON_Delete(req);
        send_error(client_fd, 409, "the remote maps are being changed: try again");
        return 1;
    }
    if (config_store_lock_for_write() != 0) {
        remote_maps_unlock();
        cJSON_Delete(req);
        send_error(client_fd, 409, CATALOG_APPLYING_MSG);
        return 1;
    }
    /* a running activity has its devices' power states: they would not follow. Under the locks,
     * so an activity started while they were awaited is seen. */
    const char *cur = orch_get_current_activity();
    if (!preview && (orch_is_busy() || (cur && cur[0] && strcmp(cur, "-1") != 0))) {
        config_store_unlock();
        remote_maps_unlock();
        cJSON_Delete(req);
        send_error(client_fd, 409, "turn the activity off first");
        return 1;
    }

    char err[200] = "";
    int code = 200;
    cJSON *resp = NULL, *remap = NULL, *inputs = NULL, *dev = NULL, *acts = NULL, *devs_root = NULL;
    cJSON *after_root = NULL, *acts_before = NULL;
    int n_acts = 0, n_devs = 0, n_steps = 0, n_power = 0, rc = 0;
    struct map_change maps[MAP_FILES];
    memset(maps, 0, sizeof(maps));
    char new_id[16];

    devs_root = config_store_devices_copy();
    acts = config_store_activities_copy();
    cJSON *devs = devs_root ? cJSON_GetObjectItemCaseSensitive(devs_root, "devices") : NULL;
    if (!devs || !acts) {
        code = 500;
        snprintf(err, sizeof(err), "the configuration could not be read");
        goto done;
    }
    if (ha_name_clash(devs_root, jname->valuestring, NULL)) {
        code = 400;
        snprintf(err, sizeof(err), "\"%.100s\" is the name or id of a Home Assistant device", jname->valuestring);
        goto done;
    }
    free_device_id(devs, new_id, sizeof(new_id));
    const cJSON *act_list = cJSON_IsArray(acts) ? acts : cJSON_GetObjectItemCaseSensitive(acts, "activities");
    cJSON *slots = slot_maps();
    dev = device_combine_build(devs, sources, slots, new_id, jname->valuestring, device_single_transport, &remap,
                               &inputs, err, sizeof(err));
    cJSON_Delete(slots);
    if (!dev) {
        code = 400;
        goto done;
    }
    if (device_combine_power_conflict(act_list, devs, remap, err, sizeof(err)) != 0) {
        code = 400;
        goto done;
    }
    device_combine_rename_inputs(dev, inputs);
    device_combine_rewrite(dev, remap, new_id); /* its power sequences, a trigger */
    if (device_state_check_save(dev, devs, err, sizeof(err)) != 0) {
        code = 400;
        goto done;
    }
    {
        cJSON *a;
        double wait = 0;
        cJSON_ArrayForEach(a, (cJSON *)act_list) {
            char why[300]; /* one that a newer Hub wrote or that was wrong before stays as it is */
            int was_ok = config_activity_problem(a, why, sizeof(why)) == 0;
            int starts = cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(a, "startSequence"));
            int stops = cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(a, "stopSequence"));
            int powered = device_combine_power_steps(a, devs, remap, &wait) > 0;
            device_combine_rename_inputs(a, inputs);
            int before = cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(a, "startSequence"));
            int moved = device_combine_move_inputs(a, inputs, new_id);
            n_power += powered;
            n_steps += cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(a, "startSequence")) - before;
            n_acts += (device_combine_rewrite(a, remap, new_id) > 0 || moved > 0);
            /* the added steps can be too many: a sequence with an If step would not start, any other one
             * would lose its last steps */
            why[0] = '\0';
            if (!was_ok || config_activity_problem(a, why, sizeof(why)) == 0) {
                why[0] = '\0';
                int now = cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(a, "startSequence"));
                int now_stops = cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(a, "stopSequence"));
                if ((now > MAX_ACTIVITY_STEPS && now > starts) || (now_stops > MAX_ACTIVITY_STEPS && now_stops > stops))
                    snprintf(why, sizeof(why), "%s: too many steps (limit %d)",
                             now > MAX_ACTIVITY_STEPS && now > starts ? "startSequence" : "stopSequence", MAX_ACTIVITY_STEPS);
            }
            if (why[0]) {
                const cJSON *name = cJSON_GetObjectItemCaseSensitive(a, "name");
                char label[25];
                utf8_copy(label, sizeof(label), cJSON_IsString(name) ? name->valuestring : "");
                code = 400;
                snprintf(err, sizeof(err), "activity %s: %.160s", label, why);
                goto done;
            }
        }
        device_combine_warm_up(dev, wait); /* the wait an activity had after its own power step */
    }
    /* the devices after: the others with their references moved, the new one, no sources */
    after_root = cJSON_Duplicate(devs_root, 1);
    cJSON *after = cJSON_GetObjectItemCaseSensitive(after_root, "devices");
    for (cJSON *d = after->child, *next; d; d = next) {
        next = d->next;
        if (is_source(remap, d)) cJSON_Delete(cJSON_DetachItemViaPointer(after, d));
        else {
            device_combine_rename_inputs(d, inputs);
            n_devs += device_combine_rewrite(d, remap, new_id) > 0;
        }
    }
    const cJSON *gone;
    cJSON_ArrayForEach(gone, remap) device_links_drop(after, gone->string); /* the save links the new one back */
    add_before_ha(after, cJSON_Duplicate(dev, 1));
    if (maps_prepare(maps, remap, new_id, err, sizeof(err)) != 0) {
        cJSON_Delete(after_root);
        code = 400;
        goto done;
    }

    resp = cJSON_CreateObject();
    cJSON_AddBoolToObject(resp, "ok", 1);
    if (preview) cJSON_AddBoolToObject(resp, "preview", 1);
    cJSON_AddStringToObject(resp, "id", new_id);
    cJSON_AddItemToObject(resp, "device", device_summary(dev));
    cJSON_AddItemToObject(resp, "renamed", device_combine_renamed(remap));
    cJSON_AddItemToObject(resp, "inputs", inputs_renamed(inputs));
    cJSON_AddNumberToObject(resp, "inputSteps", n_steps);
    cJSON_AddNumberToObject(resp, "powerSteps", n_power);
    cJSON_AddNumberToObject(resp, "activities", n_acts);
    cJSON_AddNumberToObject(resp, "devices", n_devs);
    cJSON *mo = cJSON_AddArrayToObject(resp, "maps");
    for (int i = 0; i < MAP_FILES; i++) {
        if (!maps[i].after) continue;
        cJSON *e = cJSON_CreateObject();
        cJSON_AddStringToObject(e, "file", k_map_files[i]);
        cJSON_AddNumberToObject(e, "changes", maps[i].changes);
        cJSON_AddItemToArray(mo, e);
    }
    if (preview) {
        cJSON_Delete(after_root);
        goto done;
    }

    /* 1. the new device beside the old ones */
    cJSON *step1 = cJSON_Duplicate(devs_root, 1);
    add_before_ha(cJSON_GetObjectItemCaseSensitive(step1, "devices"), cJSON_Duplicate(dev, 1));
    rc = config_store_save_devices(step1);
    if (rc != 0) {
        cJSON_Delete(step1);
        cJSON_Delete(after_root);
        code = config_store_save_http_code(rc);
        snprintf(err, sizeof(err), "%s", config_store_save_error(rc, "devices"));
        goto failed;
    }
    /* 2. the activities */
    acts_before = config_store_activities_copy();
    rc = config_store_save_activities(acts);
    if (rc != 0) {
        cJSON_Delete(after_root);
        code = config_store_save_http_code(rc);
        snprintf(err, sizeof(err), "%s", config_store_save_error(rc, "activities"));
        goto undo_devices;
    }
    acts = NULL; /* the store has it */
    /* 3. the remote maps and layouts */
    if (maps_commit(maps) != 0) {
        cJSON_Delete(after_root);
        code = 409;
        snprintf(err, sizeof(err), "a remote map could not be written, or was saved meanwhile: nothing was changed");
        goto undo_activities;
    }
    /* 4. the old devices go */
    rc = config_store_save_devices(after_root);
    if (rc != 0) {
        cJSON_Delete(after_root);
        code = config_store_save_http_code(rc);
        snprintf(err, sizeof(err), "%s", config_store_save_error(rc, "devices"));
        maps_undo(maps);
        goto undo_activities;
    }
    cJSON_Delete(acts_before);
    config_store_unlock();
    remote_maps_unlock();
    {
        const cJSON *s;
        cJSON_ArrayForEach(s, remap) {
            hw_macro_cancel_device(s->string);
            bt_script_cancel(s->string);
        }
    }
    if (maps[6].after) bt_route_send_all("reload_map");
    printf("[*] Combined %d devices into device %s\n", cJSON_GetArraySize(remap), new_id);
    send_cjson_resp(client_fd, 200, resp);
    close(client_fd);
    cJSON_Delete(resp);
    cJSON_Delete(remap);
    cJSON_Delete(inputs);
    cJSON_Delete(dev);
    cJSON_Delete(devs_root);
    cJSON_Delete(req);
    maps_free(maps);
    return 1;

undo_activities:
    if (acts_before && config_store_save_activities(acts_before) != 0) cJSON_Delete(acts_before);
    acts_before = NULL;
undo_devices: {
        cJSON *orig = cJSON_Duplicate(devs_root, 1);
        if (config_store_save_devices(orig) != 0) cJSON_Delete(orig);
    }
failed:
    cJSON_Delete(acts_before);
    cJSON_Delete(resp);
    resp = NULL;
done:
    config_store_unlock();
    remote_maps_unlock();
    if (resp) {
        send_cjson_resp(client_fd, 200, resp);
        close(client_fd);
    } else {
        send_error(client_fd, code == 200 ? 500 : code, err[0] ? err : "the devices could not be combined");
    }
    cJSON_Delete(resp);
    cJSON_Delete(remap);
    cJSON_Delete(inputs);
    cJSON_Delete(dev);
    cJSON_Delete(acts);
    cJSON_Delete(devs_root);
    cJSON_Delete(req);
    maps_free(maps);
    return 1;
}
