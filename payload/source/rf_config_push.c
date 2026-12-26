#define _GNU_SOURCE
#include "rf_plugin.h"
#include "rf_config_push.h"
#include "rf_cmdstate.h"
#include "rf_ir_push.h"
#include "device_cmd_find.h"
#include "rf_spi.h"
#include "rf_keymap.h"
#include "rf_ota.h"
#include "rf_sync.h"
#include "rf_pending.h"
#include "rf_push_queue.h"
#include "rf_button_list.h"
#include "rf_ha.h"
#include "rf_ha_page.h"
#include "remote_stock_icons.h"
#include "custom_icon_registry.h"
#include "atomic_file.h"
#include "step_condition.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <pthread.h>

#include "hw_action.h" /* HW_HOLD_MAX_MS */

/* A step's hold in ms (activities.json stores it as a number), at most HW_HOLD_MAX_MS. The remote's
 * switch screen counts it in the step's delay: the Hub's next step comes after the release. */
static int step_hold_ms(const cJSON *step) {
    const cJSON *h = cJSON_GetObjectItemCaseSensitive(step, "hold");
    if (!h || !cJSON_IsNumber(h) || h->valuedouble <= 0) return 0;
    return h->valuedouble > HW_HOLD_MAX_MS ? HW_HOLD_MAX_MS : (int)h->valuedouble;
}

/* A push skipped because a remote update was being prepared or sent, or a remote plugin sent:
 * pushed once that is over (rf_config_push_retry_skipped(), from the main loop). The last reason
 * counts. */
static volatile enum { SKIPPED_NOT, SKIPPED_FOR_UPDATE, SKIPPED_FOR_PLUGIN } s_skipped;
/* The slot table and which slots hold a remote, when the running push picked its targets
 * (config_push_worker() below) */
static uint8_t s_push_table[2 * MAX_PAIRED_REMOTES];
static void slot_table_now(uint8_t *table);

/* The pages of the HomeAssistant devices the push being built sends each slot: kept as the slot's
 * once it is delivered (rf_ha_page.h) */
static rf_ha_pages_t s_push_pages[MAX_PAIRED_REMOTES];

/* Kept but no longer exported (12.3): its commands are refused, so it is not pushed (5.3) */
static int push_ha_exported(const cJSON *d) {
    return !cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(d, "ha"), "exported"));
}

int rf_push_devices(const cJSON *devs_arr, const cJSON **out, char ids[][32], int *plain_count, int *ha_left_out) {
    int n = 0, left_out = 0;
    *plain_count = 0;
    for (int pass = 0; pass < 2; pass++) {
        if (pass == 1) *plain_count = n;
        const cJSON *d = NULL;
        if (!cJSON_IsArray(devs_arr)) break;
        cJSON_ArrayForEach(d, devs_arr) {
            /* Hidden from the remote's device pages and activity cards only */
            if (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(d, "hideOnRemote"))) continue;
            int is_ha = rf_is_ha_device(d);
            if (is_ha != pass || (is_ha && !push_ha_exported(d))) continue;
            const cJSON *jid = cJSON_GetObjectItemCaseSensitive(d, "id");
            char id[32] = {0};
            if (cJSON_IsNumber(jid)) snprintf(id, sizeof(id), "%d", jid->valueint);
            else if (cJSON_IsString(jid)) snprintf(id, sizeof(id), "%s", jid->valuestring);
            if (!id[0] || !cJSON_IsString(cJSON_GetObjectItem(d, "name"))) continue;
            if (n >= RF_MAX_DEVICES) {
                left_out += is_ha;
                continue;
            }
            memcpy(ids[n], id, sizeof(id));
            out[n++] = d;
        }
    }
    if (ha_left_out) *ha_left_out = left_out;
    return n;
}

/* A device command's label in RF_MSG_DEVICE_CMD_CHUNK, cut to 22 bytes; nothing for none */
static void queue_device_cmd(push_queue_t *q, uint8_t slot, int dev, int cmd, int total, const char *label) {
    if (!label || !label[0]) return;
    uint8_t payload[25] = {0};
    rf_frame_t f;
    payload[0] = (uint8_t)dev;
    payload[1] = (uint8_t)cmd;
    payload[2] = (uint8_t)total;
    strncpy((char *)&payload[3], label, 22);
    rf_build_frame(&f, slot, RF_MSG_DEVICE_CMD_CHUNK, ++g_tx_seq, RF_FLAG_ACK_REQ, payload, 25);
    push_queue_add(q, &f);
}

/* One text in RF_MSG_HA_TEXT frames of RF_HA_TEXT_PART bytes */
static void queue_ha_text(push_queue_t *q, uint8_t slot, uint8_t what, int dev, int cmd, int opt, const char *txt) {
    size_t n = txt ? strlen(txt) : 0;
    for (size_t off = 0; off < n && off < 255; off += RF_HA_TEXT_PART) {
        uint8_t payload[25] = {0};
        payload[0] = what;
        payload[1] = (uint8_t)dev;
        payload[2] = (uint8_t)cmd;
        payload[3] = (uint8_t)opt;
        payload[4] = (uint8_t)off;
        size_t part = n - off < RF_HA_TEXT_PART ? n - off : RF_HA_TEXT_PART;
        memcpy(&payload[5], txt + off, part);
        rf_frame_t f;
        rf_build_frame(&f, slot, RF_MSG_HA_TEXT, ++g_tx_seq, RF_FLAG_ACK_REQ, payload, 25);
        push_queue_add(q, &f);
    }
}

static const char *push_str(const cJSON *o, const char *key) {
    const cJSON *j = cJSON_GetObjectItemCaseSensitive(o, key);
    return cJSON_IsString(j) && j->valuestring[0] ? j->valuestring : NULL;
}

/* A HomeAssistant device at position dev of the remote's list: its command labels, the kinds and
 * state fields in RF_MSG_HA_DEVICE, then its texts; its page's checksum goes to s_push_pages */
static void queue_ha_device(push_queue_t *q, uint8_t slot, int dev, const cJSON *map, const cJSON *d, const char *dev_id,
                            int first_select, const rf_ha_plan_t *plan) {
    rf_ha_iter_t it;
    rf_ha_entry_t e;
    int total = 0;
    rf_ha_page_begin(&it, map, d, dev_id, first_select, plan);
    while (rf_ha_page_next(&it, &e)) total++;
    rf_ha_page_begin(&it, map, d, dev_id, first_select, plan);
    while (rf_ha_page_next(&it, &e)) queue_device_cmd(q, slot, dev, it.idx, total, e.label);

    rf_ha_page_begin(&it, map, d, dev_id, first_select, plan);
    int first = 0;
    do { /* one frame also for a page without a command, so the texts follow it */
        uint8_t payload[25] = {0};
        int n = total - first < RF_HA_FRAME_CMDS ? total - first : RF_HA_FRAME_CMDS;
        payload[0] = (uint8_t)dev;
        payload[1] = it.from_sbtns ? RF_HA_DEV_OWN_ORDER : 0;
        payload[2] = (uint8_t)n;
        payload[15] = (uint8_t)first;
        for (int i = 0; i < n && rf_ha_page_next(&it, &e); i++) {
            payload[3 + i / 2] |= (uint8_t)(i % 2 ? e.kind << 4 : e.kind);
            for (int b = 0; b < 3; b++) /* 3 bits each, little-endian over payload[16..24] */
                if (e.field >> b & 1) payload[16 + (3 * i + b) / 8] |= (uint8_t)(1 << ((3 * i + b) % 8));
        }
        rf_frame_t f;
        rf_build_frame(&f, slot, RF_MSG_HA_DEVICE, ++g_tx_seq, RF_FLAG_ACK_REQ, payload, 25);
        push_queue_add(q, &f);
        first += n;
    } while (first < total);

    queue_ha_text(q, slot, RF_HA_TEXT_GROUP, dev, 0, 0, push_str(d, "group"));
    if (plan->with_area) queue_ha_text(q, slot, RF_HA_TEXT_AREA, dev, 0, 0, push_str(d, "area"));
    rf_ha_page_begin(&it, map, d, dev_id, first_select, plan);
    while (rf_ha_page_next(&it, &e)) {
        if (plan->with_label && rf_ha_label_is_long(e.label))
            queue_ha_text(q, slot, RF_HA_TEXT_LABEL, dev, it.idx, 0, e.label);
        char range[RF_HA_RANGE_TEXT_MAX];
        if (e.kind == RF_HA_KIND_SLIDER && rf_ha_range_text(e.cmd, range, sizeof(range)))
            queue_ha_text(q, slot, RF_HA_TEXT_RANGE, dev, it.idx, 0, range);
        for (int k = 0; e.kind == RF_HA_KIND_SELECT && k < RF_HA_OPTIONS_MAX; k++)
            queue_ha_text(q, slot, RF_HA_TEXT_OPTION, dev, it.idx, k, rf_ha_option(e.cmd, k));
    }

    rf_ha_pages_t *pages = &s_push_pages[slot - 1];
    if (pages->n < RF_MAX_DEVICES) {
        snprintf(pages->page[pages->n].id, sizeof(pages->page[0].id), "%.7s", dev_id);
        pages->page[pages->n++].sum = rf_ha_page_sum(map, d, dev_id, first_select, plan);
    }
}

/* An entry of a "deviceOrder" list as an id: a string as is, a whole number as its digits, read
   the same way `device_id_text` in http_api_devices.c reads ids, so the order and the reorder
   route can never disagree on an id's text. 0 for anything else. */
static int order_entry_id(const cJSON *e, char *out, size_t len) {
    if (cJSON_IsString(e) && e->valuestring && e->valuestring[0]) {
        snprintf(out, len, "%s", e->valuestring);
        return 1;
    }
    if (cJSON_IsNumber(e)) {
        snprintf(out, len, "%ld", (long)e->valuedouble);
        return 1;
    }
    return 0;
}

/* The order of a remote's device table (docs/API.md 7.6, "deviceOrder" of the slot map): the
   devices the list names first, in its order, then every other device in the order of
   devices.json. An entry that names no device of the table, or one already placed, is skipped, so
   a list that still names a deleted device keeps working. order[p] is the index of the device at
   position p. */
static void slot_device_order(const cJSON *list, char ids[][32], int count, uint8_t *order) {
    bool placed[RF_MAX_DEVICES] = {false};
    int n = 0;
    const cJSON *e = NULL;
    if (cJSON_IsArray(list)) {
        cJSON_ArrayForEach(e, list) {
            char id[32];
            if (n >= count || !order_entry_id(e, id, sizeof(id))) continue;
            for (int i = 0; i < count; i++) {
                if (!placed[i] && strcmp(ids[i], id) == 0) {
                    placed[i] = true;
                    order[n++] = (uint8_t)i;
                    break;
                }
            }
        }
    }
    for (int i = 0; i < count; i++) {
        if (!placed[i]) order[n++] = (uint8_t)i;
    }
}

int rf_push_device_order(uint8_t slot, const cJSON *map, char ids[][32], int plain_count, int dev_count, uint8_t *order) {
    uint32_t caps = (slot >= 1 && slot <= MAX_PAIRED_REMOTES) ? g_remote_versions[slot - 1].caps : 0;
    int n = (caps & RF_CAP_HA_DEVICES) ? dev_count : plain_count;
    slot_device_order(cJSON_GetObjectItemCaseSensitive(map, "deviceOrder"), ids, n, order);
    /* older remotes keep 16 devices and read RF_MSG_ACT_DEVICES_CHUNK without the append bit */
    return !(caps & RF_CAP_ACT_UI_OPTS) && n > RF_LEGACY_MAX_DEVICES ? RF_LEGACY_MAX_DEVICES : n;
}

/* The order an activity's devices are shown in on a remote (docs/API.md 7.6, "deviceOrder" of the
   activity in the slot map): the ones the list names first, then the rest of the activity's
   deviceIds in their order, which stays the power-on order. seq[k] is an index into ids; ids are
   cut to 7 characters as the activity list is read, and so are the list's entries, so two ids
   sharing their first 7 characters are one id here and could swap places on the card, the limit
   `dev_ids` already had. */
static int activity_device_order(const cJSON *list, char ids[][8], int count, int *seq) {
    bool placed[RF_MAX_DEVICES] = {false};
    int n = 0;
    const cJSON *e = NULL;
    if (cJSON_IsArray(list)) {
        cJSON_ArrayForEach(e, list) {
            char id[8];
            if (n >= count || !order_entry_id(e, id, sizeof(id))) continue;
            for (int k = 0; k < count; k++) {
                if (!placed[k] && strcmp(ids[k], id) == 0) {
                    placed[k] = true;
                    seq[n++] = k;
                    break;
                }
            }
        }
    }
    for (int k = 0; k < count; k++) {
        if (!placed[k]) seq[n++] = k;
    }
    return n;
}

/* Whether to send an icon name's image as a custom icon. An icon uploaded to the Hub always is.
   A name with a stock image is never sent: every remote has the stock asset tree (the stock
   system's own, or on Linux 6.18 the stock root volume mounted by rcS and remote_ui) and draws
   it from there, or its theme's icon for keywords such as "ps" and "switch". */
static bool send_as_custom_icon(const char *name) {
    if (custom_icon_registry_has_uploaded_file(name)) return true;
    if (lookup_stock_icon_id(name) != 0) return false;
    return !rf_activity_icon_match(name) && custom_icon_registry_has_file(name);
}

/* Placeholder names carry no image of their own: let the remote draw its icon from icon_type
   rather than overriding it with the stock default.png image (index 569). */
static bool is_placeholder_activity_icon(const char *name) {
    if (!name || !name[0]) return false;
    const char *base = strrchr(name, '/');
    base = base ? base + 1 : name;
    return strcasecmp(base, "generic.png") == 0 || strcasecmp(base, "generic") == 0 ||
           strcasecmp(base, "default.png") == 0 || strcasecmp(base, "default") == 0;
}

/* Queue the part of an activity (kind 0) or device (kind 1) name that did not fit in its
   list chunk, 22 bytes per frame, for remotes that report RF_CAP_LONG_NAMES */
static void queue_name_tail(push_queue_t *q, uint8_t slot, uint8_t kind, int idx, const char *name, size_t sent) {
    if (slot < 1 || slot > MAX_PAIRED_REMOTES || !(g_remote_versions[slot - 1].caps & RF_CAP_LONG_NAMES)) return;
    for (size_t off = sent; off < strlen(name); off += 22) {
        uint8_t payload[25] = {0};
        rf_frame_t f;
        payload[0] = kind;
        payload[1] = (uint8_t)idx;
        payload[2] = (uint8_t)off;
        strncpy((char *)&payload[3], name + off, 22);
        rf_build_frame(&f, slot, RF_MSG_NAME_TAIL_CHUNK, ++g_tx_seq, RF_FLAG_ACK_REQ, payload, 25);
        push_queue_add(q, &f);
    }
}

/* New remotes advertise RF_CAP_BUTTON_LABELS. Old remotes get exactly
 * the original 12-byte packet, no extra label frames. */
static void queue_button_label(push_queue_t *q, uint8_t slot, int idx, const char *label) {
    if (slot < 1 || slot > MAX_PAIRED_REMOTES ||
        !(g_remote_versions[slot - 1].caps & RF_CAP_BUTTON_LABELS)) return;
    char bounded[RF_BUTTON_LABEL_SIZE];
    rf_label_copy(bounded, sizeof(bounded), label);
    if (strlen(bounded) > 12) queue_name_tail(q, slot, 2, idx, bounded, 0);
}

#define RF_STEP_NAME_LEN 11 /* RF_MSG_STEP_LIST_CHUNK payload[14..24] */

/* cond_leaf_fn: the device of the condition's first part */
static int leaf_device(const cJSON *leaf, void *user) {
    cond_device_id(cJSON_GetObjectItemCaseSensitive(leaf, "deviceId"), (char *)user, 32);
    return 1;
}

/* The remote's step list has one entry for an If step, with the name of its condition's device, and none for
 * the steps of its branches: which one runs is not known here. The If steps of a sequence (our copy of the
 * file) become entries like a command's. The entry "Switched" is the marker, for the remote too: a device of
 * that name keeps the name "If". */
static void if_steps_named(cJSON *seq, char ids[][32], const char *names, size_t name_size, int count) {
    cJSON *st;
    cJSON_ArrayForEach(st, seq) {
        char id[32] = "", name[RF_STEP_NAME_LEN + 1] = "If";
        if (!step_is_if(st)) continue;
        cond_leaves_each(cJSON_GetObjectItemCaseSensitive(st, "when"), 1, leaf_device, id);
        for (int i = 0; i < count; i++)
            if (strcmp(ids[i], id) == 0 && names[(size_t)i * name_size]) rf_label_copy(name, sizeof(name), &names[(size_t)i * name_size]);
        if (strcasecmp(name, "Switched") == 0) snprintf(name, sizeof(name), "If");
        cJSON_DeleteItemFromObject(st, "command");
        cJSON_AddStringToObject(st, "command", name);
    }
}

/* A custom icon an on-screen button uses: sent after the push (8b), as the activity and device
   icons are */
typedef struct {
    uint16_t id;
    char name[64];
} btn_custom_icon_t;
#define BTN_CUSTOM_ICONS_MAX 64

/* Resolve a stock or custom icon name to its RF icon id (0x8000 set for custom), queueing any
 * custom icon once per push so activity buttons and device-page entries share the same list. */
static uint16_t resolve_icon_id_and_queue(const char *icon, btn_custom_icon_t *custom, int *custom_count) {
    if (!icon || !icon[0]) return 0;
    if (send_as_custom_icon(icon)) {
        uint16_t icon_id = custom_icon_registry_get_id(icon);
        if (icon_id) {
            bool known = false;
            for (int i = 0; i < *custom_count; i++) {
                if (custom[i].id == icon_id) { known = true; break; }
            }
            if (!known) {
                if (*custom_count < BTN_CUSTOM_ICONS_MAX) {
                    custom[*custom_count].id = icon_id;
                    snprintf(custom[*custom_count].name, sizeof(custom[0].name), "%s", icon);
                    (*custom_count)++;
                } else {
                    fprintf(stderr, "[-] Custom icon limit (%d) reached: leaving out %s\n", BTN_CUSTOM_ICONS_MAX, icon);
                }
            }
        }
        return icon_id;
    }
    return lookup_stock_icon_id(icon);
}

/* The device whose id is dev_id in devices.json (dev_root), hidden from the remote or not: a
 * hidden device's commands can still be on another device's page or an activity's buttons */
static const cJSON *find_dev_obj(const cJSON *dev_root, const char *dev_id) {
    const cJSON *devs = dev_root ? cJSON_GetObjectItemCaseSensitive(dev_root, "devices") : NULL;
    const cJSON *d = NULL;
    if (!dev_id || !dev_id[0] || !cJSON_IsArray(devs)) return NULL;
    cJSON_ArrayForEach(d, devs) {
        char id[32];
        if (order_entry_id(cJSON_GetObjectItemCaseSensitive(d, "id"), id, sizeof(id)) && strcmp(id, dev_id) == 0)
            return d;
    }
    return NULL;
}

/* The device's state is reported by Home Assistant or a plugin (docs/API.md 13.1), its commands'
 * states with it */
static int dev_state_reported(const cJSON *dev) {
    const char *ss = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(dev, "stateSource"));
    return ss && (strcmp(ss, "ha") == 0 || strcmp(ss, "plugin") == 0);
}

/* The icon of the command a binding (an on-screen button, favourite or device-page entry) sends,
 * found as the press finds it. The device: on a device page (page_dev, its id) a string
 * "deviceId", else the page's device, as get_remote_device_screen_button_ref() (rf_keymap.c);
 * elsewhere a string "deviceId", else a string "targetDevice" when there is no "deviceId", as
 * the tap (get_remote_list_button_ref()) and the hold (dispatch_screen_stage()). The command: find_device_command()
 * (device_cmd_find.h, the sender's own lookup) with the binding's "commandId", "command",
 * "transport" and "plugin". NULL if there is none or the command has no icon. */
static const char *find_entry_cmd_icon(const cJSON *item, const char *page_dev, const cJSON *dev_root) {
    if (!cJSON_IsObject(item)) return NULL;
    char dev_id[32] = {0};
    const cJSON *jdev = cJSON_GetObjectItemCaseSensitive(item, "deviceId");
    if (page_dev) {
        if (cJSON_IsString(jdev) && jdev->valuestring[0]) snprintf(dev_id, sizeof(dev_id), "%s", jdev->valuestring);
        else snprintf(dev_id, sizeof(dev_id), "%s", page_dev);
    } else {
        if (!jdev) jdev = cJSON_GetObjectItemCaseSensitive(item, "targetDevice");
        /* only a string names the device, as for the tap and the hold */
        if (!cJSON_IsString(jdev) || !jdev->valuestring[0]) return NULL;
        snprintf(dev_id, sizeof(dev_id), "%s", jdev->valuestring);
    }
    const cJSON *dev = find_dev_obj(dev_root, dev_id);
    if (!dev) return NULL;
    const cJSON *hit = find_device_command(
        dev, cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(item, "commandId")),
        cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(item, "command")),
        cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(item, "transport")),
        cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(item, "plugin")), 0, NULL);
    const char *ic = hit ? cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(hit, "icon")) : NULL;
    return (ic && ic[0]) ? ic : NULL;
}

/* The map's object of an activity on-screen button or favourite of the button list, or NULL. e->idx
 * counts only the object entries of the list, as rf_build_button_list_opts() does. */
static const cJSON *find_button_item(const cJSON *map, const rf_button_entry_t *e) {
    if (!map || !e || (e->ctype != RF_CTYPE_SCREEN_BTN && e->ctype != RF_CTYPE_FAVORITE)) return NULL;
    const cJSON *acts = cJSON_GetObjectItemCaseSensitive(map, "activities");
    const cJSON *aobj = cJSON_IsObject(acts) ? cJSON_GetObjectItemCaseSensitive(acts, e->ctx) : NULL;
    const char *key = (e->ctype == RF_CTYPE_FAVORITE) ? "favorites" : "screen_buttons";
    const cJSON *arr = cJSON_IsObject(aobj) ? cJSON_GetObjectItemCaseSensitive(aobj, key) : NULL;
    if (!cJSON_IsArray(arr)) return NULL;
    const cJSON *it = NULL;
    int n = 0;
    cJSON_ArrayForEach(it, arr) {
        if (!cJSON_IsObject(it)) continue;
        if (n++ == e->idx) return it;
    }
    return NULL;
}

/* Look up a command's own icon for an activity on-screen button or favourite that has no icon of
 * its own. Returns NULL if the binding has no device/command or the command has no icon. */
static const char *find_button_cmd_icon(const cJSON *map, const rf_button_entry_t *e, const cJSON *dev_root) {
    return find_entry_cmd_icon(find_button_item(map, e), NULL, dev_root);
}

/* Records in l that the button or row (kind, a, b) shows the reported state of the command item
 * sends (rf_cmdstate.h): the command find_device_command() finds, as for the press and the icon.
 * page_dev: the device page item is on, NULL for an activity's button. Nothing for a device whose
 * state nobody reports, and nothing for a button with a text value (one option of a select): its
 * command's state does not say which option is on. */
static void add_item_target(rf_ui_targets_t *l, uint8_t kind, uint8_t a, uint8_t b, const cJSON *item,
                            const char *page_dev, const cJSON *dev_root) {
    if (!cJSON_IsObject(item) || cJSON_IsString(cJSON_GetObjectItemCaseSensitive(item, "value"))) return;
    const cJSON *jdev = cJSON_GetObjectItemCaseSensitive(item, "deviceId");
    if (!jdev && !page_dev) jdev = cJSON_GetObjectItemCaseSensitive(item, "targetDevice");
    const char *dev_id = cJSON_IsString(jdev) && jdev->valuestring[0] ? jdev->valuestring : page_dev;
    const cJSON *dev = dev_id ? find_dev_obj(dev_root, dev_id) : NULL;
    if (!dev || !dev_state_reported(dev)) return;
    const char *name = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(item, "command"));
    const cJSON *hit = find_device_command(
        dev, cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(item, "commandId")), name,
        cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(item, "transport")),
        cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(item, "plugin")), 0, NULL);
    const char *found = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(hit, "name"));
    rf_ui_targets_add(l, kind, a, b, dev_id, found ? found : name);
}

typedef struct {
    uint16_t icon_id;
    uint8_t flags;
} dev_cmd_icon_entry_t;

static void flush_dev_cmd_icons(push_queue_t *q, uint8_t slot, uint8_t dev_idx, uint8_t first_idx,
                                const dev_cmd_icon_entry_t *run, int count) {
    if (count <= 0) return;
    if (count > RF_DEVICE_CMD_ICONS_MAX) count = RF_DEVICE_CMD_ICONS_MAX;
    uint8_t payload[25] = {0};
    payload[0] = dev_idx;
    payload[1] = first_idx;
    payload[2] = (uint8_t)count;
    for (int k = 0; k < count; k++) {
        payload[3 + 3 * k] = (uint8_t)(run[k].icon_id & 0xFF);
        payload[4 + 3 * k] = (uint8_t)((run[k].icon_id >> 8) & 0xFF);
        payload[5 + 3 * k] = run[k].flags;
    }
    rf_frame_t f;
    rf_build_frame(&f, slot, RF_MSG_DEVICE_CMD_ICONS, ++g_tx_seq, RF_FLAG_ACK_REQ, payload, 25);
    push_queue_add(q, &f);
}

/* The icons and flags of one device's page, on their way out in runs of consecutive entries */
typedef struct {
    push_queue_t *q;
    uint8_t slot, dev, first;
    int count;
    dev_cmd_icon_entry_t run[RF_DEVICE_CMD_ICONS_MAX];
    const cJSON *dev_root;
    btn_custom_icon_t *custom;
    int *custom_count;
} dev_icons_t;

static void dev_icons_flush(dev_icons_t *s) {
    flush_dev_cmd_icons(s->q, s->slot, s->dev, s->first, s->run, s->count);
    s->count = 0;
}

/* Entry c of the page: an entry of screen_buttons has its own icon, else its command's, iconOnly
 * and confirm (docs/API.md 7.6); a command only its icon */
static void dev_icons_add(dev_icons_t *s, int c, const cJSON *item, int from_sbtns, const char *dev_id) {
    const char *icon = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(item, "icon"));
    uint8_t flags = 0;
    if (icon && !icon[0]) icon = NULL;
    if (from_sbtns && cJSON_IsObject(item)) {
        if (!icon) icon = find_entry_cmd_icon(item, dev_id, s->dev_root);
        if (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(item, "iconOnly"))) flags |= RF_BTN_FLAG_ICON_ONLY;
        if (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(item, "confirm"))) flags |= RF_BTN_FLAG_CONFIRM;
    }
    uint16_t icon_id = icon ? resolve_icon_id_and_queue(icon, s->custom, s->custom_count) : 0;
    if (!icon_id && !flags) return;
    if (s->count > 0 && (c != s->first + s->count || s->count >= RF_DEVICE_CMD_ICONS_MAX)) dev_icons_flush(s);
    if (s->count == 0) s->first = (uint8_t)c;
    s->run[s->count].icon_id = icon_id;
    s->run[s->count++].flags = flags;
}

/* Queue the icon and/or layout/confirm flags of the on-screen/favorite button at index idx of the
   button list, for remotes that report RF_CAP_BUTTON_ICONS or RF_CAP_BUTTON_LAYOUT. */
static void queue_button_icon(push_queue_t *q, uint8_t slot, int idx, const char *icon, uint8_t btn_flags,
                              btn_custom_icon_t *custom, int *custom_count) {
    if (slot < 1 || slot > MAX_PAIRED_REMOTES) return;
    uint32_t caps = g_remote_versions[slot - 1].caps;
    int can_icon = (caps & RF_CAP_BUTTON_ICONS) != 0;
    int can_layout = (caps & RF_CAP_BUTTON_LAYOUT) != 0;
    if (!can_icon && !can_layout) return;

    uint16_t icon_id = can_icon ? resolve_icon_id_and_queue(icon, custom, custom_count) : 0;
    uint8_t flags_out = can_layout ? btn_flags : 0;
    if (!icon_id && !flags_out) return;
    uint8_t payload[25] = {0};
    rf_frame_t f;
    payload[0] = (uint8_t)idx;
    payload[1] = (uint8_t)(icon_id & 0xFF);
    payload[2] = (uint8_t)((icon_id >> 8) & 0xFF);
    payload[3] = flags_out;
    rf_build_frame(&f, slot, RF_MSG_BUTTON_ICON, ++g_tx_seq, RF_FLAG_ACK_REQ, payload, 25);
    push_queue_add(q, &f);
}

void rf_request_config_push(void) {
    pthread_t th;
    if (rf_create_thread(&th, 128 * 1024, config_push_worker, NULL) == 0) pthread_detach(th);
}

/* The page an activity of the remote map opens on, as RF_ACT_START_* bits of RF_MSG_ACT_FLAGS:
 * "startPage" "numpad" or "favorites" (anything else, or none, is its commands). A map saved
 * before startPage existed has "numpadFirst": true for the number pad, read the same way. */
static uint8_t act_start_page_flags(const cJSON *aobj) {
    const cJSON *jsp = cJSON_GetObjectItemCaseSensitive(aobj, "startPage");
    if (cJSON_IsString(jsp) && jsp->valuestring) {
        if (strcmp(jsp->valuestring, "numpad") == 0) return RF_ACT_START_NUMPAD;
        if (strcmp(jsp->valuestring, "favorites") == 0) return RF_ACT_START_FAVORITES;
        return RF_ACT_START_COMMANDS;
    }
    return cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(aobj, "numpadFirst")) ? RF_ACT_START_NUMPAD
                                                                              : RF_ACT_START_COMMANDS;
}

static void *config_push_once(void *arg) {
    (void)arg;
    static pthread_mutex_t push_lock = PTHREAD_MUTEX_INITIALIZER;
    /* only the holder of s_push_gate (config_push_worker()) gets here; kept as a guard */
    if (pthread_mutex_trylock(&push_lock) != 0) {
        printf("[-] Config push already in progress\n");
        return NULL;
    }
    bool update = is_ota_busy() || g_rf_ota.status_code == 3;
    if (update || rf_plugin_busy()) {
        printf("[-] Config push skipped: RF OTA or plugin transfer in progress on slot %d\n", g_rf_ota.target_slot);
        s_skipped = update ? SKIPPED_FOR_UPDATE : SKIPPED_FOR_PLUGIN;
        pthread_mutex_unlock(&push_lock);
        return NULL;
    }
    g_config_push_running = true;
    rf_pending_push_begin();
    rf_keymap_invalidate_map(0);
    rf_keymap_invalidate_devices_cache();
    rf_keymap_invalidate_activities_cache();
    printf("[*] Starting config push to remote...\n");

    if (g_config_version == 0) {
        FILE *vf = fopen("/data/harmony/config_version", "r");
        if (vf) {
            int v = 1;
            if (fscanf(vf, "%d", &v) == 1 && v > 0) g_config_version = (uint8_t)v;
            fclose(vf);
        } else {
            g_config_version = 1;
        }
    }
    uint8_t config_ver = g_config_version;
    slot_table_now(s_push_table); /* the targets below follow this table */

    rf_frame_t f;
    uint8_t target_slots[MAX_PAIRED_REMOTES] = {0};
    push_queue_t queue[MAX_PAIRED_REMOTES] = {{0}};
    int num_targets = 0;
    btn_custom_icon_t btn_custom[MAX_PAIRED_REMOTES][BTN_CUSTOM_ICONS_MAX];
    int btn_custom_count[MAX_PAIRED_REMOTES] = {0};

    /* Every slot alike: a paired touchscreen remote that spoke since hub_rf started (an old
     * pipe-table entry never speaks, and a push would wait for it). The linked ones; while all
     * of them are asleep (link lost), all of them. A remote paired but not heard yet gets the
     * push with its first frame (rf_slot_saw_protocol_frame, or the check at the end here when
     * that frame came during this push). */
    bool waiting = false;
    bool unheard[MAX_PAIRED_REMOTES] = {false};
    for (int pass = 0; pass < 2 && num_targets == 0; pass++) {
        for (int i = 0; i < MAX_PAIRED_REMOTES; i++) {
            uint8_t s = g_paired_remotes[i].slot;
            if (is_companion_slot(s) || !g_paired_remotes[i].active) continue;
            if (!g_paired_remotes[i].heard) waiting = unheard[i] = true;
            else if (pass == 1 || !g_paired_remotes[i].link_lost) target_slots[num_targets++] = s;
        }
    }
    g_rf_push_deferred = waiting;

    if (num_targets == 0) {
        if (waiting) {
            /* the pending flag stays for the remote that has not spoken yet */
            printf("[*] Config push deferred: no touchscreen remote heard since the start\n");
        } else {
            printf("[*] Config push skipped: no active touchscreen remotes\n");
            unlink("/data/harmony/rf_sync_pending.flag");
            unlink("/data/harmony/rf_sync_pending_details.json");
        }
        g_config_push_running = false;
        pthread_mutex_unlock(&push_lock);
        return NULL;
    }

    /* 2. Activities */
    struct {
        char id[13];
        char name[RF_NAME_SIZE];
        char icon_name[64];
        uint16_t icon_id;
        uint8_t icon_type;
        char dev_ids[RF_MAX_DEVICES][8];  /* deviceIds, matched to the device list in section 3a */
        int dev_id_count;
    } acts[RF_MAX_ACTIVITIES];
    int act_count = 0;

    FILE *fa = fopen("/data/harmony/config/activities.json", "r");
    if (fa) {
        fseek(fa, 0, SEEK_END);
        long sz = ftell(fa);
        fseek(fa, 0, SEEK_SET);
        if (sz > 0 && sz < 1000000) {
            char *buf = malloc(sz + 1);
            if (buf) {
                size_t n = fread(buf, 1, sz, fa);
                buf[n] = '\0';
                cJSON *root = cJSON_Parse(buf);
                free(buf);
                if (root) {
                    cJSON *acts_arr = cJSON_GetObjectItem(root, "activities");
                    if (acts_arr && cJSON_IsArray(acts_arr)) {
                        cJSON *act_obj = NULL;
                        cJSON_ArrayForEach(act_obj, acts_arr) {
                            if (act_count >= RF_MAX_ACTIVITIES) break;

                            cJSON *j_name = cJSON_GetObjectItem(act_obj, "name");
                            cJSON *j_id = cJSON_GetObjectItem(act_obj, "id");
                            cJSON *j_icon = cJSON_GetObjectItem(act_obj, "icon");
                            const char *icon_str = (j_icon && cJSON_IsString(j_icon)) ? j_icon->valuestring : "";
                            cJSON *j_type = cJSON_GetObjectItem(act_obj, "type");
                            const char *type_str = (j_type && cJSON_IsString(j_type)) ? j_type->valuestring : "";

                            if (j_name && cJSON_IsString(j_name) && j_id) {
                                char id_str[32] = {0};
                                if (cJSON_IsNumber(j_id)) snprintf(id_str, sizeof(id_str), "%d", j_id->valueint);
                                else if (cJSON_IsString(j_id)) strncpy(id_str, j_id->valuestring, sizeof(id_str) - 1);
                                if (strcmp(id_str, "-1") != 0) {
                                    strncpy(acts[act_count].id, id_str, sizeof(acts[0].id) - 1);
                                    acts[act_count].id[sizeof(acts[0].id) - 1] = '\0';
                                    rf_label_copy(acts[act_count].name, sizeof(acts[0].name), j_name->valuestring);
                                    acts[act_count].name[sizeof(acts[0].name) - 1] = '\0';
                                    acts[act_count].icon_type = rf_activity_icon_type(icon_str, j_name->valuestring, type_str);

                                    uint16_t icon_id = 0;
                                    char custom_name[64] = {0};
                                    bool icon_is_keyword = (icon_str && icon_str[0] &&
                                                            (is_placeholder_activity_icon(icon_str) ||
                                                             rf_activity_icon_from_icon(icon_str) != 0));
                                    if (icon_str && icon_str[0] && send_as_custom_icon(icon_str)) {
                                        icon_id = custom_icon_registry_get_id(icon_str);
                                        strncpy(custom_name, icon_str, sizeof(custom_name) - 1);
                                    } else if (icon_str && icon_str[0] && !icon_is_keyword) {
                                        icon_id = lookup_stock_icon_id(icon_str);
                                    }
                                    if (icon_id == 0 && j_name->valuestring && j_name->valuestring[0]) {
                                        if (send_as_custom_icon(j_name->valuestring)) {
                                            icon_id = custom_icon_registry_get_id(j_name->valuestring);
                                            strncpy(custom_name, j_name->valuestring, sizeof(custom_name) - 1);
                                        } else if (!icon_is_keyword && rf_activity_icon_match(j_name->valuestring) == 0) {
                                            icon_id = lookup_stock_icon_id(j_name->valuestring);
                                        }
                                    }
                                    if (icon_id == 0 && id_str[0]) {
                                        if (custom_icon_registry_has_uploaded_file(id_str)) {
                                            icon_id = custom_icon_registry_get_id(id_str);
                                            strncpy(custom_name, id_str, sizeof(custom_name) - 1);
                                        }
                                    }
                                    acts[act_count].icon_id = icon_id;
                                    strncpy(acts[act_count].icon_name, custom_name, sizeof(acts[0].icon_name) - 1);
                                    acts[act_count].icon_name[sizeof(acts[0].icon_name) - 1] = '\0';

                                    acts[act_count].dev_id_count = 0;
                                    cJSON *j_devs = cJSON_GetObjectItem(act_obj, "deviceIds");
                                    cJSON *j_dev = NULL;
                                    cJSON_ArrayForEach(j_dev, j_devs) {
                                        if (acts[act_count].dev_id_count >= RF_MAX_DEVICES) break;
                                        char *d = acts[act_count].dev_ids[acts[act_count].dev_id_count];
                                        if (cJSON_IsNumber(j_dev)) snprintf(d, 8, "%d", j_dev->valueint);
                                        else if (cJSON_IsString(j_dev)) snprintf(d, 8, "%s", j_dev->valuestring);
                                        else continue;
                                        acts[act_count].dev_id_count++;
                                    }

                                    act_count++;
                                }
                            }
                        }
                    }
                    cJSON_Delete(root);
                }
            }
        }
        fclose(fa);
    }

    for (int t = 0; t < num_targets; t++) {
        uint8_t target_slot = target_slots[t];
        for (int i = 0; i < act_count; i++) {
            uint8_t payload[26] = {0};
            payload[0] = (uint8_t)i;
            payload[1] = (uint8_t)act_count;
            payload[2] = acts[i].icon_type;
            size_t name_room;
            if (strlen(acts[i].id) <= 2 || strcmp(acts[i].id, "-1") == 0) {
                strncpy((char *)&payload[3], acts[i].id, 3);
                name_room = 17;
                strncpy((char *)&payload[6], acts[i].name, name_room);
            } else {
                strncpy((char *)&payload[3], acts[i].id, 8);
                name_room = 12;
                strncpy((char *)&payload[11], acts[i].name, name_room);
            }
            payload[23] = (uint8_t)(acts[i].icon_id & 0xFF);
            payload[24] = (uint8_t)((acts[i].icon_id >> 8) & 0xFF);
            rf_build_frame(&f, target_slot, RF_MSG_ACTIVITY_LIST_CHUNK, ++g_tx_seq, RF_FLAG_ACK_REQ, payload, 26);
            push_queue_add(&queue[t], &f);
            queue_name_tail(&queue[t], target_slot, 0, i, acts[i].name, name_room);
        }
    }

    /* 3. Devices */
    struct {
        char id[8];
        char name[RF_NAME_SIZE];
        char icon_name[64];
        uint16_t icon_id;
        uint8_t icon_type;
        int power_on_delay;    /* ms the Hub waits after powering it on (orchestrator warmup) */
        int always_on;         /* isPowerAlwaysOn: the Hub never powers it on, so no warmup */
    } devs[RF_MAX_DEVICES];
    const cJSON *dev_objs[RF_MAX_DEVICES] = {0}; /* each device's object, owned by dev_root */
    char dev_full_ids[RF_MAX_DEVICES][32] = {{0}};
    /* what each remote shows a reported state on (rf_cmdstate.h): the buttons and favourites first,
       the rows of the device pages in what they leave */
    rf_ui_targets_t ui_targets[MAX_PAIRED_REMOTES], ui_rows[MAX_PAIRED_REMOTES];
    memset(ui_targets, 0, sizeof(ui_targets));
    memset(ui_rows, 0, sizeof(ui_rows));
    cJSON *dev_root = NULL;
    int dev_count = 0;
    int plain_count = 0; /* the devices before the HomeAssistant ones */

    FILE *fd = fopen("/data/harmony/config/devices.json", "r");
    if (fd) {
        fseek(fd, 0, SEEK_END);
        long sz = ftell(fd);
        fseek(fd, 0, SEEK_SET);
        if (sz > 0 && sz < 1000000) {
            char *buf = malloc(sz + 1);
            if (buf) {
                size_t n = fread(buf, 1, sz, fd);
                buf[n] = '\0';
                cJSON *root = cJSON_Parse(buf);
                free(buf);
                if (root) {
                    /* the other devices, then the HomeAssistant ones (5.3): a remote without
                     * RF_CAP_HA_DEVICES gets the first plain_count */
                    int ha_left_out = 0;
                    dev_count = rf_push_devices(cJSON_GetObjectItem(root, "devices"), dev_objs, dev_full_ids, &plain_count,
                                                &ha_left_out);
                    for (int i = 0; i < dev_count; i++) {
                        const cJSON *d_obj = dev_objs[i];
                        const char *id_str = dev_full_ids[i];
                        const char *name_str = cJSON_GetObjectItem(d_obj, "name")->valuestring;
                        const cJSON *j_icon = cJSON_GetObjectItem(d_obj, "icon");
                        const char *icon_str = cJSON_IsString(j_icon) ? j_icon->valuestring : "";
                        const cJSON *j_type = cJSON_GetObjectItem(d_obj, "type");
                        const char *type_str = cJSON_IsString(j_type) ? j_type->valuestring : "";

                        if (strlen(id_str) > 4) {
                            /* the device list frame carries 4 bytes of the id: the
                             * remote's device browser cannot address this device */
                            printf("[-] Device id '%s' (%s) is longer than the 4 characters a remote "
                                   "gets: its commands cannot be sent from the remote's device pages\n",
                                   id_str, name_str);
                        }
                        snprintf(devs[i].id, sizeof(devs[i].id), "%.7s", id_str);
                        rf_label_copy(devs[i].name, sizeof(devs[0].name), name_str);
                        devs[i].name[sizeof(devs[0].name) - 1] = '\0';
                        devs[i].icon_type = rf_activity_icon_type(icon_str, name_str, type_str);
                        /* A Home Assistant device with no icon of its own and a name of no keyword: no
                           type rather than the TV default, so the remote draws its kind's icon (5.3). A
                           remote without the Home Assistant devices does not get it. */
                        if (i >= plain_count &&
                            !rf_activity_icon_from_icon(icon_str) && !rf_activity_icon_match(name_str))
                            devs[i].icon_type = 0;

                        uint16_t icon_id = 0;
                        char custom_name[64] = {0};
                        if (icon_str[0] && send_as_custom_icon(icon_str)) {
                            icon_id = custom_icon_registry_get_id(icon_str);
                            strncpy(custom_name, icon_str, sizeof(custom_name) - 1);
                        } else if (icon_str[0]) {
                            icon_id = lookup_stock_icon_id(icon_str);
                        }
                        if (icon_id == 0 && name_str[0]) {
                            if (send_as_custom_icon(name_str)) {
                                icon_id = custom_icon_registry_get_id(name_str);
                                strncpy(custom_name, name_str, sizeof(custom_name) - 1);
                            } else {
                                icon_id = lookup_stock_icon_id(name_str);
                            }
                        }
                        if (icon_id == 0 && custom_icon_registry_has_uploaded_file(id_str)) {
                            icon_id = custom_icon_registry_get_id(id_str);
                            strncpy(custom_name, id_str, sizeof(custom_name) - 1);
                        }
                        devs[i].icon_id = icon_id;
                        snprintf(devs[i].icon_name, sizeof(devs[i].icon_name), "%s", custom_name);
                        /* Same default as config_store.c */
                        const cJSON *jpod = cJSON_GetObjectItemCaseSensitive(d_obj, "powerOnDelay");
                        devs[i].power_on_delay = cJSON_IsNumber(jpod) ? jpod->valueint : 1500;
                        const cJSON *jpao = cJSON_GetObjectItemCaseSensitive(d_obj, "isPowerAlwaysOn");
                        devs[i].always_on = cJSON_IsTrue(jpao) || (cJSON_IsNumber(jpao) && jpao->valueint > 0);
                    }
                    if (ha_left_out)
                        printf("[-] %d Home Assistant device(s) left out of the push: a remote holds %d devices\n",
                               ha_left_out, RF_MAX_DEVICES);
                    dev_root = root;
                }
            }
        }
        fclose(fd);
    }

    /* Each remote's device table: position p of the push to target t is devs[dev_order[t][p]],
       and devs[i] is at dev_pos[t][i]. Every frame that names a device by its position (the device
       list, the devices of each activity, the device commands, a Warmup step) and the custom icons
       sent use it, and an older remote keeps its first RF_LEGACY_MAX_DEVICES. What a remote sends
       back names devices by id, so no position outlives the push. */
    uint8_t dev_order[MAX_PAIRED_REMOTES][RF_MAX_DEVICES];
    uint8_t dev_pos[MAX_PAIRED_REMOTES][RF_MAX_DEVICES];
    int dev_lims[MAX_PAIRED_REMOTES]; /* how many devices the remote gets */
    memset(dev_pos, 0xFF, sizeof(dev_pos)); /* a device the remote does not get: past every limit */
    pthread_mutex_lock(&g_map_lock);
    for (int t = 0; t < num_targets; t++) {
        dev_lims[t] = rf_push_device_order(target_slots[t], get_remote_map_unlocked(target_slots[t]), dev_full_ids,
                                           plain_count, dev_count, dev_order[t]);
        for (int p = 0; p < dev_lims[t]; p++) dev_pos[t][dev_order[t][p]] = (uint8_t)p;
    }
    pthread_mutex_unlock(&g_map_lock);

    for (int t = 0; t < num_targets; t++) {
        uint8_t target_slot = target_slots[t];
        int dev_lim = dev_lims[t];
        for (int i = 0; i < dev_lim; i++) {
            int d = dev_order[t][i];
            uint8_t payload[26] = {0};
            payload[0] = (uint8_t)i;
            payload[1] = (uint8_t)dev_lim;
            // cppcheck-suppress uninitvar ; dev_order only names devices read above
            payload[2] = devs[d].icon_type;
            memcpy(&payload[3], devs[d].id, 4);
            memcpy(&payload[7], devs[d].name, 16);
            payload[23] = (uint8_t)(devs[d].icon_id & 0xFF);
            payload[24] = (uint8_t)((devs[d].icon_id >> 8) & 0xFF);
            rf_build_frame(&f, target_slot, RF_MSG_DEVICE_LIST_CHUNK, ++g_tx_seq, RF_FLAG_ACK_REQ, payload, 26);
            push_queue_add(&queue[t], &f);
            queue_name_tail(&queue[t], target_slot, 1, i, devs[d].name, 16);
        }
    }

    /* 3a. The devices each activity uses, as indexes into the device list, for the activity
       screen, in the order the slot map gives the activity (its "deviceOrder"), else in the order
       of its deviceIds; only remotes that report RF_CAP_ACT_DEVICES understand this frame */
    for (int t = 0; t < num_targets; t++) {
        uint8_t target_slot = target_slots[t];
        if (target_slot < 1 || target_slot > MAX_PAIRED_REMOTES || !(g_remote_versions[target_slot - 1].caps & RF_CAP_ACT_DEVICES)) continue;
        /* a remote without RF_CAP_ACT_UI_OPTS has the first RF_LEGACY_MAX_DEVICES devices and
           does not know the append bit: at most 16 indexes, all in one frame */
        int dev_lim = dev_lims[t];
        pthread_mutex_lock(&g_map_lock);
        cJSON *map = get_remote_map_unlocked(target_slot);
        cJSON *map_acts = map ? cJSON_GetObjectItemCaseSensitive(map, "activities") : NULL;
        if (!cJSON_IsObject(map_acts)) map_acts = map; /* an older map: activities at the top level */
        for (int i = 0; i < act_count; i++) {
            const cJSON *aobj = map_acts ? cJSON_GetObjectItemCaseSensitive(map_acts, acts[i].id) : NULL;
            int seq[RF_MAX_DEVICES];
            int seq_n = activity_device_order(
                cJSON_IsObject(aobj) ? cJSON_GetObjectItemCaseSensitive(aobj, "deviceOrder") : NULL, acts[i].dev_ids,
                acts[i].dev_id_count, seq);
            uint8_t dev_idxs[RF_MAX_DEVICES];
            int total_n = 0;
            for (int s = 0; s < seq_n && total_n < RF_MAX_DEVICES; s++) {
                for (int d = 0; d < dev_count; d++) {
                    if (strcmp(acts[i].dev_ids[seq[s]], devs[d].id) == 0) {
                        if (dev_pos[t][d] < dev_lim) dev_idxs[total_n++] = dev_pos[t][d];
                        break;
                    }
                }
            }
            int first_n = total_n > 22 ? 22 : total_n;
            uint8_t payload[25] = {0};
            payload[0] = (uint8_t)i;
            payload[1] = (uint8_t)act_count;
            payload[2] = (uint8_t)first_n;
            if (first_n > 0) memcpy(&payload[3], dev_idxs, (size_t)first_n);
            rf_build_frame(&f, target_slot, RF_MSG_ACT_DEVICES_CHUNK, ++g_tx_seq, RF_FLAG_ACK_REQ, payload, 25);
            push_queue_add(&queue[t], &f);
            if (total_n > 22) {
                int rem = total_n - 22;
                if (rem > 22) rem = 22;
                memset(payload, 0, sizeof(payload));
                payload[0] = (uint8_t)i;
                payload[1] = (uint8_t)act_count;
                payload[2] = (uint8_t)(0x80 | rem);
                memcpy(&payload[3], &dev_idxs[22], (size_t)rem);
                rf_build_frame(&f, target_slot, RF_MSG_ACT_DEVICES_CHUNK, ++g_tx_seq, RF_FLAG_ACK_REQ, payload, 25);
                push_queue_add(&queue[t], &f);
            }
        }
        pthread_mutex_unlock(&g_map_lock);
    }

    memset(s_push_pages, 0, sizeof(s_push_pages));
    /* 3b. Device command names, for browsing devices on the remote */
    for (int t = 0; t < num_targets; t++) {
        uint8_t target_slot = target_slots[t];
        uint8_t caps9 = target_slot >= 1 && target_slot <= MAX_PAIRED_REMOTES ? g_remote_versions[target_slot - 1].caps9 : 0;
        int can_dev_icons = (caps9 & RF_CAP9_DEVICE_ICONS) != 0;
        pthread_mutex_lock(&g_map_lock);
        cJSON *map = get_remote_map_unlocked(target_slot);
        int dev_lim = dev_lims[t];
        rf_ha_plan_t plan;
        rf_ha_plan_make(map, dev_objs, dev_full_ids, plain_count, dev_order[t], dev_lim, caps9, &plan);
        for (int i = 0; i < dev_lim; i++) {
            int d = dev_order[t][i];
            dev_icons_t icons = { .q = &queue[t], .slot = target_slot, .dev = (uint8_t)i, .dev_root = dev_root,
                                  .custom = btn_custom[t], .custom_count = &btn_custom_count[t] };
            if (d >= plain_count) {
                queue_ha_device(&queue[t], target_slot, i, map, dev_objs[d], dev_full_ids[d], plan.first_select[d], &plan);
                rf_ha_iter_t it;
                rf_ha_entry_t e;
                rf_ha_page_begin(&it, map, dev_objs[d], dev_full_ids[d], plan.first_select[d], &plan);
                while (can_dev_icons && rf_ha_page_next(&it, &e))
                    if (e.label && e.label[0]) dev_icons_add(&icons, it.idx, e.item, it.from_sbtns, dev_full_ids[d]);
                dev_icons_flush(&icons);
                continue;
            }
            int from_sbtns = 0;
            const cJSON *cmd_list = rf_resolve_device_cmd_list(map, dev_full_ids[d], cJSON_GetObjectItem(dev_objs[d], "commands"),
                                                               &from_sbtns);
            if (!cJSON_IsArray(cmd_list)) continue;
            int total = cJSON_GetArraySize(cmd_list);
            if (total > 255) total = 255;
            int c = 0;
            const cJSON *cmd = NULL;
            cJSON_ArrayForEach(cmd, cmd_list) {
                if (c >= total) break;
                const char *lbl = rf_device_cmd_label(cmd, from_sbtns);
                if (lbl && lbl[0]) {
                    /* the device and command this row sends: a screen button names them, a
                       command of the device itself is that device's */
                    if (from_sbtns) {
                        add_item_target(&ui_rows[t], RF_UI_KIND_DEV_CMD, (uint8_t)i, (uint8_t)c, cmd,
                                        dev_full_ids[d], dev_root);
                    } else if (dev_state_reported(dev_objs[d])) {
                        rf_ui_targets_add(&ui_rows[t], RF_UI_KIND_DEV_CMD, (uint8_t)i, (uint8_t)c,
                                          dev_full_ids[d], lbl);
                    }
                }
                queue_device_cmd(&queue[t], target_slot, i, c, total, lbl);
                if (can_dev_icons && lbl && lbl[0]) dev_icons_add(&icons, c, cmd, from_sbtns, dev_full_ids[d]);
                c++;
            }
            dev_icons_flush(&icons);
        }
        pthread_mutex_unlock(&g_map_lock);
    }

    /* 4. Buttons: Direct Mode vs Activity Mode per target slot */
    int btn_count = 0;
    for (int t = 0; t < num_targets; t++) {
        uint8_t target_slot = target_slots[t];
        btn_count = 0;
        if (is_slot_direct_mode(target_slot)) {
            /* Direct Device Mode: Push Page 1 and Page 2 screen buttons + direct buttons */
            cJSON *dmap = get_remote_direct_map(target_slot);
            if (dmap) {
                const char *pages[2] = { "page1", "page2" };
                for (int p = 0; p < 2; p++) {
                    cJSON *sbtns = cJSON_GetObjectItem(dmap, pages[p]);
                    if (sbtns && cJSON_IsArray(sbtns)) {
                        int sidx = 0;
                        cJSON *sitem = NULL;
                        cJSON_ArrayForEach(sitem, sbtns) {
                            if (btn_count >= RF_BUTTON_LIST_MAX) break;
                            if (!cJSON_IsObject(sitem)) continue;
                            cJSON *jlbl = cJSON_GetObjectItem(sitem, "label");
                            const char *label = (jlbl && jlbl->valuestring) ? jlbl->valuestring : "Button";
                            uint8_t payload[26] = {0};
                            payload[0] = (uint8_t)btn_count;
                            payload[1] = (uint8_t)sidx;
                            payload[2] = 0x01; /* screen button */
                            strncpy((char *)&payload[3], pages[p], 9);
                            strncpy((char *)&payload[12], label, 12);
                            payload[24] = 0x01; /* device_cmd */

                            rf_build_frame(&f, target_slot, RF_MSG_BUTTON_LIST_CHUNK, ++g_tx_seq, RF_FLAG_ACK_REQ, payload, 25);
                            push_queue_add(&queue[t], &f);
                            add_item_target(&ui_targets[t], RF_UI_KIND_BUTTON, (uint8_t)btn_count, 0, sitem, NULL, dev_root);
                            queue_button_label(&queue[t], target_slot, btn_count, label);
                            cJSON *jicon = cJSON_GetObjectItem(sitem, "icon");
                            queue_button_icon(&queue[t], target_slot, btn_count,
                                              cJSON_IsString(jicon) ? jicon->valuestring : NULL, 0,
                                              btn_custom[t], &btn_custom_count[t]);
                            btn_count++;
                            sidx++;
                        }
                    }
                }
                cJSON_Delete(dmap);
            }
        } else {
            /* Activity mode: on-screen buttons first, then the hard keys that start or stop an
             * activity (rf_button_list.c says why nothing else is sent) */
            rf_button_entry_t *entries = (rf_button_entry_t *)calloc(RF_BUTTON_LIST_MAX, sizeof(rf_button_entry_t));
            int n = 0;
            uint32_t scaps = (target_slot >= 1 && target_slot <= MAX_PAIRED_REMOTES)
                             ? g_remote_versions[target_slot - 1].caps : 0;
            int act_ui_opts = (scaps & RF_CAP_ACT_UI_OPTS) != 0;
            int btn_layout = (scaps & RF_CAP_BUTTON_LAYOUT) != 0;
            if (entries) {
                pthread_mutex_lock(&g_map_lock);
                cJSON *map = get_remote_map_unlocked(target_slot);
                int help_keys = (scaps & RF_CAP_HELP_KEY) != 0;
                int sleep_menu = (scaps & RF_CAP_SLEEP_TIMER) != 0;
                const char *act_ids[RF_MAX_ACTIVITIES];
                for (int a = 0; a < act_count && a < RF_MAX_ACTIVITIES; a++) act_ids[a] = acts[a].id;
                n = rf_build_button_list_opts(map, entries, RF_BUTTON_LIST_MAX, help_keys, sleep_menu,
                                              act_ui_opts, act_ids, act_count);
                pthread_mutex_unlock(&g_map_lock);
            }
            for (int i = 0; i < n; i++) {
                uint8_t payload[26] = {0};
                payload[0] = (uint8_t)btn_count;
                payload[1] = entries[i].idx;
                payload[2] = entries[i].ctype;
                strncpy((char *)&payload[3], entries[i].ctx, 9);
                strncpy((char *)&payload[12], entries[i].label, 12);
                payload[24] = entries[i].atype;

                rf_build_frame(&f, target_slot, RF_MSG_BUTTON_LIST_CHUNK, ++g_tx_seq, RF_FLAG_ACK_REQ, payload, 25);
                push_queue_add(&queue[t], &f);
                if (entries[i].atype == 0x01) {
                    pthread_mutex_lock(&g_map_lock);
                    add_item_target(&ui_targets[t], RF_UI_KIND_BUTTON, (uint8_t)btn_count, 0,
                                    find_button_item(get_remote_map_unlocked(target_slot), &entries[i]), NULL, dev_root);
                    pthread_mutex_unlock(&g_map_lock);
                }
                if (entries[i].ctype == RF_CTYPE_SCREEN_BTN || entries[i].ctype == RF_CTYPE_FAVORITE) {
                    queue_button_label(&queue[t], target_slot, btn_count, entries[i].label);
                    uint8_t btn_flags = (uint8_t)((entries[i].width & RF_BTN_WIDTH_MASK) |
                                                  (entries[i].icon_only ? RF_BTN_FLAG_ICON_ONLY : 0) |
                                                  (entries[i].confirm ? RF_BTN_FLAG_CONFIRM : 0) |
                                                  (entries[i].has_long ? RF_BTN_FLAG_HAS_LONG : 0) |
                                                  (entries[i].has_double ? RF_BTN_FLAG_HAS_DOUBLE : 0));
                    const char *icon = entries[i].icon;
                    if (!icon[0]) {
                        pthread_mutex_lock(&g_map_lock);
                        icon = find_button_cmd_icon(get_remote_map_unlocked(target_slot), &entries[i], dev_root);
                        pthread_mutex_unlock(&g_map_lock);
                    }
                    queue_button_icon(&queue[t], target_slot, btn_count, icon, btn_flags,
                                      btn_custom[t], &btn_custom_count[t]);
                }
                btn_count++;
            }
            free(entries);

            /* 4b. Per-activity UI flags (numpadDisabled, startPage, favoritesEnabled, favoritesIconOnly) &
             * per-key confirm rules */
            if (act_ui_opts || btn_layout) {
                pthread_mutex_lock(&g_map_lock);
                cJSON *map = get_remote_map_unlocked(target_slot);
                cJSON *map_acts = map ? cJSON_GetObjectItemCaseSensitive(map, "activities") : NULL;
                if (!map_acts || !cJSON_IsObject(map_acts)) map_acts = map;
                const char *ctxs[1 + RF_MAX_ACTIVITIES];
                int nctx = 0;
                ctxs[nctx++] = "-1";
                for (int a = 0; a < act_count && nctx < 1 + RF_MAX_ACTIVITIES; a++) ctxs[nctx++] = acts[a].id;

                if (act_ui_opts && map_acts && cJSON_IsObject(map_acts)) {
                    for (int ci = 0; ci < nctx; ci++) {
                        cJSON *aobj = cJSON_GetObjectItemCaseSensitive(map_acts, ctxs[ci]);
                        /* the no-activity context: "-1", else the "default" entry the key lookup also takes */
                        if (ci == 0 && !aobj) aobj = cJSON_GetObjectItemCaseSensitive(map_acts, "default");
                        if (!aobj || !cJSON_IsObject(aobj)) continue;
                        uint8_t aflags = 0;
                        cJSON *jnd = cJSON_GetObjectItemCaseSensitive(aobj, "numpadDisabled");
                        cJSON *jfe = cJSON_GetObjectItemCaseSensitive(aobj, "favoritesEnabled");
                        cJSON *jfi = cJSON_GetObjectItemCaseSensitive(aobj, "favoritesIconOnly");
                        if (jnd && cJSON_IsTrue(jnd)) aflags |= RF_ACT_FLAG_NUMPAD_DISABLED;
                        /* a remote without these bits ignores them and opens the commands, as before */
                        aflags |= act_start_page_flags(aobj);
                        if (jfe && cJSON_IsTrue(jfe)) aflags |= RF_ACT_FLAG_FAVORITES_ENABLED;
                        if (jfi && cJSON_IsTrue(jfi)) aflags |= RF_ACT_FLAG_FAVORITES_ICON_ONLY;
                        uint16_t nav[RF_NAV_ROLE_COUNT];
                        if (rf_map_entry_nav_keys(aobj, nav) > 0) aflags |= RF_ACT_FLAG_NAV_KEYS;
                        if (aflags) {
                            uint8_t ap[25] = {0};
                            strncpy((char *)&ap[0], ctxs[ci], 11);
                            ap[12] = aflags;
                            size_t alen = 13;
                            if (aflags & RF_ACT_FLAG_NAV_KEYS) {
                                for (int r = 0; r < RF_NAV_ROLE_COUNT; r++) {
                                    ap[13 + 2 * r] = (uint8_t)(nav[r] >> 8);
                                    ap[14 + 2 * r] = (uint8_t)(nav[r] & 0xFF);
                                }
                                alen = 13 + 2 * RF_NAV_ROLE_COUNT;
                            }
                            rf_build_frame(&f, target_slot, RF_MSG_ACT_FLAGS, ++g_tx_seq, RF_FLAG_ACK_REQ, ap, alen);
                            push_queue_add(&queue[t], &f);
                        }
                    }
                }

                if (btn_layout && map_acts && cJSON_IsObject(map_acts)) {
                    /* the entry the Hub's key lookup falls back to: "-1", "default", or the map's
                       only activity (rf_keymap.c fallback_activity_obj()) */
                    cJSON *fb = (cJSON *)rf_map_fallback_entry(map);
                    uint8_t ckp[25] = {0};
                    int ck_in_pkt = 0, ck_total = 0, ck_dropped = 0;
                    /* the entries sent, as the remote keeps them: one per activity and code */
                    struct { int ci; uint16_t code; } ck_sent[RF_CONFIRM_KEYS_MAX];
                    /* The fallback's ("-1") confirm keys go once, in context "-1": the remote applies
                     * them in any activity with no entry of its own for the code. An activity sends
                     * only the keys it defines whose confirm differs from the fallback's: a confirm
                     * the fallback lacks, or RF_CONFIRM_KEY_OFF where it overrides a confirmed key.
                     * Then each device page ("devices" -> id) as context "d:<id>": the keys the
                     * remote sends while it browses that device, which no activity entry covers. */
                    cJSON *map_devs = cJSON_GetObjectItemCaseSensitive(map, "devices");
                    int ndev_ctx = (map_devs && cJSON_IsObject(map_devs)) ? cJSON_GetArraySize(map_devs) : 0;
                    cJSON *dev_page = (ndev_ctx > 0) ? map_devs->child : NULL;
                    for (int ci = 0; ci < nctx + ndev_ctx; ci++) {
                        char ctx[12];
                        int fb_ctx; /* sends its confirmed keys only: there is no fallback below it */
                        cJSON *src;
                        if (ci < nctx) {
                            snprintf(ctx, sizeof(ctx), "%s", ctxs[ci]);
                            fb_ctx = strcmp(ctx, "-1") == 0;
                            src = fb_ctx ? fb : cJSON_GetObjectItemCaseSensitive(map_acts, ctx);
                        } else {
                            src = dev_page;
                            dev_page = dev_page ? dev_page->next : NULL;
                            if (!src || !src->string) continue;
                            snprintf(ctx, sizeof(ctx), "d:%s", src->string);
                            fb_ctx = 1;
                        }
                        if (!src || !cJSON_IsObject(src)) continue;
                        {
                            cJSON *kitem = NULL;
                            cJSON_ArrayForEach(kitem, src) {
                                if (!kitem->string || !cJSON_IsObject(kitem)) continue;
                                if (strcmp(kitem->string, "screen_buttons") == 0 ||
                                    strcmp(kitem->string, "favorites") == 0) continue;
                                int want = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(kitem, "confirm"));
                                uint8_t ck_flags = 0;
                                if (!fb_ctx) {
                                    cJSON *fk = (fb && cJSON_IsObject(fb)) ?
                                        cJSON_GetObjectItemCaseSensitive(fb, kitem->string) : NULL;
                                    int fb_want = fk && cJSON_IsObject(fk) &&
                                                  cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(fk, "confirm"));
                                    if (want == fb_want) continue;
                                    if (!want) ck_flags = RF_CONFIRM_KEY_OFF;
                                } else if (!want) {
                                    continue;
                                }
                                uint16_t codes[3];
                                int ncodes = rf_button_name_codes(kitem->string, codes);
                                /* a code this activity already has (Back and PrevChannel share 0x0224)
                                   is not sent twice: the remote would not keep it either */
                                int nnew = 0;
                                for (int c = 0; c < ncodes; c++) {
                                    int dup = 0;
                                    for (int k = 0; k < ck_total && !dup; k++)
                                        dup = ck_sent[k].ci == ci && ck_sent[k].code == codes[c];
                                    for (int k = 0; k < nnew && !dup; k++) dup = codes[k] == codes[c];
                                    if (!dup) codes[nnew++] = codes[c];
                                }
                                /* a key whole or not at all: never one of Back's three codes alone */
                                if (ck_total + nnew > RF_CONFIRM_KEYS_MAX) { ck_dropped += nnew; continue; }
                                for (int c = 0; c < nnew; c++) {
                                    ck_sent[ck_total].ci = ci;
                                    ck_sent[ck_total].code = codes[c];
                                    ck_total++;
                                    int off = 1 + ck_in_pkt * 12;
                                    strncpy((char *)&ckp[off], ctx, 9);
                                    ckp[off + 9] = ck_flags;
                                    ckp[off + 10] = (uint8_t)(codes[c] & 0xFF);
                                    ckp[off + 11] = (uint8_t)((codes[c] >> 8) & 0xFF);
                                    ck_in_pkt++;
                                    if (ck_in_pkt == 2) {
                                        ckp[0] = 2;
                                        rf_build_frame(&f, target_slot, RF_MSG_CONFIRM_KEY, ++g_tx_seq,
                                                       RF_FLAG_ACK_REQ, ckp, 25);
                                        push_queue_add(&queue[t], &f);
                                        memset(ckp, 0, sizeof(ckp));
                                        ck_in_pkt = 0;
                                    }
                                }
                            }
                        }
                    }
                    if (ck_dropped)
                        printf("[-] Slot %d: %d confirm key entries left out (the remote keeps %d; one per "
                               "activity or device and key code)\n", target_slot, ck_dropped, RF_CONFIRM_KEYS_MAX);
                    if (ck_in_pkt > 0) {
                        ckp[0] = (uint8_t)ck_in_pkt;
                        rf_build_frame(&f, target_slot, RF_MSG_CONFIRM_KEY, ++g_tx_seq,
                                       RF_FLAG_ACK_REQ, ckp, 25);
                        push_queue_add(&queue[t], &f);
                    }
                }
                pthread_mutex_unlock(&g_map_lock);
            }
        }
    }

    cJSON_Delete(dev_root);

    /* 5. Activity Transition Steps & Delays (RF_MSG_STEP_LIST_CHUNK) */
    struct rf_step_send {
        char act_id[12];
        uint8_t step_idx;
        uint8_t total_steps;
        uint16_t delay_ms;
        char name[16];
        uint8_t warm_dev;   /* a Warmup step: 1 + index of its device in devs[]; sent as 1 + its place in the remote's list */
        uint8_t warm_count; /* this activity's Warmup steps in warm_steps[] */
        uint8_t warm_first; /* index of the first of them */
    };
    struct rf_step_send act_steps[64];
    memset(act_steps, 0, sizeof(act_steps)); /* the warm fields stay 0 outside the warmup code */
    int total_step_count = 0;
    /* Warmup steps apart: only some remotes get them, and those get them only in the room the
       other steps leave of the remote's 64 (MAX_RF_STEPS) */
    struct rf_step_send warm_steps[64];
    int warm_total = 0;

    FILE *fsteps = fopen("/data/harmony/config/activities.json", "r");
    if (fsteps) {
        fseek(fsteps, 0, SEEK_END);
        long sz = ftell(fsteps);
        fseek(fsteps, 0, SEEK_SET);
        if (sz > 0 && sz < 1000000) {
            char *buf = malloc(sz + 1);
            if (buf) {
                size_t n = fread(buf, 1, sz, fsteps);
                buf[n] = '\0';
                cJSON *root = cJSON_Parse(buf);
                free(buf);
                if (root) {
                    cJSON *acts_arr = cJSON_IsArray(root) ? root : cJSON_GetObjectItem(root, "activities");
                    if (acts_arr && cJSON_IsArray(acts_arr)) {
                        cJSON *elem = NULL;
                        cJSON_ArrayForEach(elem, acts_arr) {
                            if (total_step_count >= 60) break;
                            cJSON *act_obj = elem;

                            cJSON *j_id = cJSON_GetObjectItem(act_obj, "id");
                            char act_id[32] = {0};
                            if (j_id) {
                                if (cJSON_IsNumber(j_id)) snprintf(act_id, sizeof(act_id), "%d", j_id->valueint);
                                else if (cJSON_IsString(j_id)) strncpy(act_id, j_id->valuestring, sizeof(act_id) - 1);
                            }
                            if (!act_id[0]) continue;

                            struct rf_step_send local_steps[16];
                            memset(local_steps, 0, sizeof(local_steps)); /* the default steps below copy ids and names without a terminator */
                            int local_count = 0;

                            /* startSequence -> Modern Harmony format */
                            cJSON *start_seq = cJSON_GetObjectItem(act_obj, "startSequence");
                            if_steps_named(start_seq, dev_full_ids, devs[0].name, sizeof(devs[0]), dev_count);
                            if_steps_named(cJSON_GetObjectItem(act_obj, "stopSequence"), dev_full_ids, devs[0].name,
                                           sizeof(devs[0]), dev_count);
                            if (start_seq && cJSON_IsArray(start_seq)) {
                                cJSON *sitem = NULL;
                                cJSON_ArrayForEach(sitem, start_seq) {
                                    if (local_count >= 15) break;
                                    cJSON *cname = cJSON_GetObjectItem(sitem, "command");
                                    cJSON *ctype = cJSON_GetObjectItem(sitem, "type");
                                    cJSON *cdelay = cJSON_GetObjectItem(sitem, "delay");
                                    int d = (cdelay && cJSON_IsNumber(cdelay)) ? cdelay->valueint : 0;
                                    const char *cmd_str = (cname && cJSON_IsString(cname)) ? cname->valuestring : "";
                                    const char *type_str = (ctype && cJSON_IsString(ctype)) ? ctype->valuestring : "";
                                    int is_sw = (strcasecmp(cmd_str, "Switched") == 0 ||
                                                 strcasecmp(type_str, "Switched") == 0 ||
                                                 strcasecmp(type_str, "ActivitySwitched") == 0);

                                    if (is_sw) {
                                        strncpy(local_steps[local_count].act_id, act_id, 11);
                                        local_steps[local_count].act_id[11] = '\0';
                                        strncpy(local_steps[local_count].name, "Switched", 15);
                                        local_steps[local_count].name[15] = '\0';
                                        local_steps[local_count].delay_ms = 0;
                                        local_count++;
                                        break; /* Do not push deferred/background tail steps to remote transition */
                                    } else if (cname && cJSON_IsString(cname) && cname->valuestring[0]) {
                                        strncpy(local_steps[local_count].act_id, act_id, 11);
                                        local_steps[local_count].act_id[11] = '\0';
                                        strncpy(local_steps[local_count].name, cname->valuestring, 15);
                                        local_steps[local_count].name[15] = '\0';
                                        if (d <= 0) d = 250;
                                        if (d > 20000) d = 20000;
                                        d += step_hold_ms(sitem);
                                        local_steps[local_count].delay_ms = (uint16_t)d;
                                        local_count++;
                                    } else if (ctype && cJSON_IsString(ctype) && strcasecmp(ctype->valuestring, "Delay") == 0) {
                                        if (d > 20000) d = 20000;
                                        if (local_count > 0 && d > 0) {
                                            int sum = local_steps[local_count - 1].delay_ms + d;
                                            local_steps[local_count - 1].delay_ms = (uint16_t)(sum > 60000 ? 60000 : sum);
                                        } else if (d > 0) {
                                            /* A delay before the first command is waited for too */
                                            strncpy(local_steps[0].act_id, act_id, 11);
                                            strncpy(local_steps[0].name, "Delay", 15);
                                            local_steps[0].delay_ms = (uint16_t)d;
                                            local_count = 1;
                                        }
                                    }
                                }
                            }

                            /* Sensible default transition steps if not explicitly in JSON */
                            if (local_count == 0) {
                                strncpy(local_steps[0].act_id, act_id, 11);
                                if (strcmp(act_id, "-1") == 0) {
                                    strncpy(local_steps[0].name, "Power Off", sizeof(local_steps[0].name) - 1);
                                    local_steps[0].delay_ms = 1500;
                                    local_count = 1;
                                } else {
                                    strncpy(local_steps[0].name, "Power On", sizeof(local_steps[0].name) - 1);
                                    local_steps[0].delay_ms = 2500;
                                    strncpy(local_steps[1].act_id, act_id, 11);
                                    strncpy(local_steps[1].name, "Set Inputs", sizeof(local_steps[1].name) - 1);
                                    local_steps[1].delay_ms = 1500;
                                    local_count = 2;
                                }
                            }

                            /* The Hub waits the longest powerOnDelay of the devices it powers on
                               (orchestrator_queue.c warmup): devices that are not always on, not
                               powered on by the start sequence and not already on in the leaving
                               activity. Only the last is known at switch time, so every candidate
                               gets a Warmup step with its device; the remote keeps the longest one
                               whose device the leaving activity does not use. */
                            struct rf_step_send warm[RF_WARMUP_STEPS_MAX];
                            int warm_count = 0;
                            for (int a = 0; a < act_count && strcmp(act_id, "-1") != 0; a++) {
                                if (strcmp(acts[a].id, act_id) != 0) continue;
                                for (int k = 0; k < acts[a].dev_id_count; k++) {
                                    int dv = 0;
                                    while (dv < dev_count && strcmp(acts[a].dev_ids[k], devs[dv].id) != 0) dv++;
                                    if (dv == dev_count || devs[dv].always_on || devs[dv].power_on_delay <= 0) continue;
                                    /* not for a HomeAssistant device (after plain_count): one older
                                       remotes do not have would cost the activity all its Warmup steps */
                                    if (dv >= plain_count) continue;
                                    int powered_by_seq = 0;
                                    cJSON *sitem = NULL;
                                    cJSON_ArrayForEach(sitem, start_seq) {
                                        cJSON *sdev = cJSON_GetObjectItemCaseSensitive(sitem, "deviceId");
                                        cJSON *scmd = cJSON_GetObjectItem(sitem, "command");
                                        char sdev_id[32] = {0};
                                        if (cJSON_IsNumber(sdev)) snprintf(sdev_id, sizeof(sdev_id), "%d", sdev->valueint);
                                        else if (cJSON_IsString(sdev)) snprintf(sdev_id, sizeof(sdev_id), "%s", sdev->valuestring);
                                        if (strcmp(sdev_id, devs[dv].id) == 0 && cJSON_IsString(scmd) &&
                                            (strcasecmp(scmd->valuestring, "PowerOn") == 0 ||
                                             strcasecmp(scmd->valuestring, "PowerToggle") == 0 ||
                                             strcasecmp(scmd->valuestring, "Power") == 0)) {
                                            powered_by_seq = 1;
                                            break;
                                        }
                                    }
                                    if (powered_by_seq) continue;
                                    int delay = devs[dv].power_on_delay > 60000 ? 60000 : devs[dv].power_on_delay;
                                    /* Kept sorted, longest first: past the limit the shortest goes */
                                    int pos = warm_count;
                                    while (pos > 0 && warm[pos - 1].delay_ms < delay) pos--;
                                    if (pos >= RF_WARMUP_STEPS_MAX) continue;
                                    int keep = warm_count < RF_WARMUP_STEPS_MAX ? warm_count : RF_WARMUP_STEPS_MAX - 1;
                                    memmove(&warm[pos + 1], &warm[pos], (size_t)(keep - pos) * sizeof(warm[0]));
                                    memset(&warm[pos], 0, sizeof(warm[0]));
                                    strncpy(warm[pos].act_id, act_id, 11);
                                    strncpy(warm[pos].name, "Warmup", 15);
                                    warm[pos].delay_ms = (uint16_t)delay;
                                    warm[pos].warm_dev = (uint8_t)(dv + 1);
                                    if (warm_count < RF_WARMUP_STEPS_MAX) warm_count++;
                                }
                                break;
                            }
                            if (warm_total + warm_count > 64) warm_count = 0;
                            int warm_first = warm_total;
                            // cppcheck-suppress uninitvar ; the first warm_count entries are set
                            memcpy(&warm_steps[warm_total], warm, (size_t)warm_count * sizeof(warm[0]));
                            warm_total += warm_count;

                            for (int s = 0; s < local_count && total_step_count < 64; s++) {
                                act_steps[total_step_count] = local_steps[s];
                                act_steps[total_step_count].step_idx = (uint8_t)s;
                                act_steps[total_step_count].total_steps = (uint8_t)local_count;
                                act_steps[total_step_count].warm_count = (uint8_t)warm_count;
                                act_steps[total_step_count].warm_first = (uint8_t)warm_first;
                                total_step_count++;
                            }

                            /* Append stop/leave sequence step(s) for this activity */
                            if (total_step_count < 63) {
                                cJSON *stop_seq = cJSON_GetObjectItem(act_obj, "stopSequence");
                                int stop_cnt = 0;
                                if (stop_seq && cJSON_IsArray(stop_seq)) {
                                    cJSON *st_item = NULL;
                                    cJSON_ArrayForEach(st_item, stop_seq) {
                                        if (total_step_count >= 63 || stop_cnt >= 16) break;
                                        cJSON *cname = cJSON_GetObjectItem(st_item, "command");
                                        cJSON *ctype = cJSON_GetObjectItem(st_item, "type");
                                        cJSON *cdelay = cJSON_GetObjectItem(st_item, "delay");
                                        int d = (cdelay && cJSON_IsNumber(cdelay)) ? cdelay->valueint : 0;
                                        const char *cmd_str = (cname && cJSON_IsString(cname)) ? cname->valuestring : "";
                                        const char *type_str = (ctype && cJSON_IsString(ctype)) ? ctype->valuestring : "";
                                        int is_sw = (strcasecmp(cmd_str, "Switched") == 0 ||
                                                     strcasecmp(type_str, "Switched") == 0 ||
                                                     strcasecmp(type_str, "ActivitySwitched") == 0);

                                        if (is_sw) {
                                            strncpy(act_steps[total_step_count].act_id, act_id, 11);
                                            act_steps[total_step_count].act_id[11] = '\0';
                                            strncpy(act_steps[total_step_count].name, "Switched", 15);
                                            act_steps[total_step_count].name[15] = '\0';
                                            act_steps[total_step_count].delay_ms = 0;
                                            act_steps[total_step_count].step_idx = 0x80 | (uint8_t)stop_cnt;
                                            act_steps[total_step_count].total_steps = 1;
                                            total_step_count++;
                                            stop_cnt++;
                                            break; /* Handover point in leaving activity: tail steps run in background */
                                        } else if (cname && cJSON_IsString(cname) && cname->valuestring[0]) {
                                            if (d <= 0) d = 250;
                                            if (d > 20000) d = 20000;
                                            d += step_hold_ms(st_item);
                                            strncpy(act_steps[total_step_count].act_id, act_id, 11);
                                            act_steps[total_step_count].act_id[11] = '\0';
                                            strncpy(act_steps[total_step_count].name, cname->valuestring, 15);
                                            act_steps[total_step_count].name[15] = '\0';
                                            act_steps[total_step_count].delay_ms = (uint16_t)d;
                                            act_steps[total_step_count].step_idx = 0x80 | (uint8_t)stop_cnt;
                                            act_steps[total_step_count].total_steps = 1;
                                            total_step_count++;
                                            stop_cnt++;
                                        } else if (ctype && cJSON_IsString(ctype) && strcasecmp(ctype->valuestring, "Delay") == 0) {
                                            if (d > 20000) d = 20000;
                                            if (total_step_count > 0 && stop_cnt > 0 && d > 0) {
                                                int sum = act_steps[total_step_count - 1].delay_ms + d;
                                                act_steps[total_step_count - 1].delay_ms = (uint16_t)(sum > 60000 ? 60000 : sum);
                                            } else if (d > 0) {
                                                /* A delay before the first command is waited for too */
                                                memset(&act_steps[total_step_count], 0, sizeof(act_steps[0]));
                                                strncpy(act_steps[total_step_count].act_id, act_id, 11);
                                                strncpy(act_steps[total_step_count].name, "Delay", 15);
                                                act_steps[total_step_count].delay_ms = (uint16_t)d;
                                                act_steps[total_step_count].step_idx = 0x80 | (uint8_t)stop_cnt;
                                                act_steps[total_step_count].total_steps = 1;
                                                total_step_count++;
                                                stop_cnt++;
                                            }
                                        }
                                    }
                                }
                                if (stop_cnt == 0 && total_step_count < 63 && strcmp(act_id, "-1") != 0) {
                                    strncpy(act_steps[total_step_count].act_id, act_id, 11);
                                    act_steps[total_step_count].act_id[11] = '\0';
                                    strncpy(act_steps[total_step_count].name, "Stop", 15);
                                    act_steps[total_step_count].name[15] = '\0';
                                    act_steps[total_step_count].delay_ms = 1500;
                                    act_steps[total_step_count].step_idx = 0x80;
                                    act_steps[total_step_count].total_steps = 1;
                                    total_step_count++;
                                }
                            }
                        }
                    }

                    cJSON_Delete(root);
                }
            }
        }
        fclose(fsteps);
    }

    /* Append PowerOff sequence step for "-1" only if not explicitly defined */
    int found_minus1 = 0;
    for (int i = 0; i < total_step_count; i++) {
        if (strcmp(act_steps[i].act_id, "-1") == 0 && !(act_steps[i].step_idx & 0x80)) {
            found_minus1 = 1;
            break;
        }
    }
    if (!found_minus1 && total_step_count < 64) {
        strncpy(act_steps[total_step_count].act_id, "-1", 11);
        act_steps[total_step_count].act_id[11] = '\0';
        strncpy(act_steps[total_step_count].name, "Power Off", 15);
        act_steps[total_step_count].name[15] = '\0';
        act_steps[total_step_count].delay_ms = 1500;
        act_steps[total_step_count].step_idx = 0;
        act_steps[total_step_count].total_steps = 1;
        total_step_count++;
    }

    /* Send Step Chunks to target slots */
    for (int t = 0; t < num_targets; t++) {
        uint8_t target_slot = target_slots[t];
        if (is_slot_direct_mode(target_slot)) continue;
        /* An older remote adds up every Warmup step and opens its switch screen only at the end
           of the switch: it gets the list without them. A newer one gets an activity's Warmup
           steps, all or none, while they fit next to the other steps. */
        bool warm_ok = target_slot >= 1 && target_slot <= MAX_PAIRED_REMOTES &&
                       (g_remote_versions[target_slot - 1].caps & RF_CAP_SWITCH_START);
        struct rf_step_send out[64];
        int out_count = 0, warm_room = 64 - total_step_count;
        int dev_lim = dev_lims[t];
        uint8_t add = 0;
        for (int i = 0; i < total_step_count; i++) {
            const struct rf_step_send *s = &act_steps[i];
            if (s->step_idx == 0) { /* the first start step of an activity */
                add = (warm_ok && s->warm_count > 0 && s->warm_count <= warm_room) ? s->warm_count : 0;
                /* all or none: a remote with the first 16 devices only cannot tell whether a
                   device past them is on already, so it would count a warm-up the Hub skips */
                for (int w = 0; w < add; w++)
                    if (dev_pos[t][warm_steps[s->warm_first + w].warm_dev - 1] >= dev_lim) { add = 0; break; }
                warm_room -= add;
                for (int w = 0; w < add; w++) {
                    out[out_count] = warm_steps[s->warm_first + w];
                    /* the device's place in this remote's device list */
                    out[out_count].warm_dev = (uint8_t)(dev_pos[t][out[out_count].warm_dev - 1] + 1);
                    out[out_count].step_idx = (uint8_t)w;
                    out[out_count].total_steps = (uint8_t)(s->total_steps + add);
                    out_count++;
                }
            }
            out[out_count] = *s;
            if (!(s->step_idx & 0x80)) {
                out[out_count].step_idx = (uint8_t)(s->step_idx + add);
                out[out_count].total_steps = (uint8_t)(s->total_steps + add);
            }
            out_count++;
        }
        for (int i = 0; i < out_count; i++) {
            uint8_t payload[26] = {0};
            payload[0] = (uint8_t)i;
            payload[1] = out[i].step_idx;
            payload[2] = out[i].total_steps;
            strncpy((char *)&payload[3], out[i].act_id, 9);
            payload[12] = (uint8_t)(out[i].delay_ms & 0xFF);
            payload[13] = (uint8_t)((out[i].delay_ms >> 8) & 0xFF);
            strncpy((char *)&payload[14], out[i].name, RF_STEP_NAME_LEN);
            if (out[i].warm_dev) payload[21] = out[i].warm_dev; /* after "Warmup" and its NUL */

            rf_build_frame(&f, target_slot, RF_MSG_STEP_LIST_CHUNK, ++g_tx_seq, RF_FLAG_ACK_REQ, payload, 26);
            push_queue_add(&queue[t], &f);
        }
    }

    /* 6. Settings push */
    for (int t = 0; t < num_targets; t++) {
        uint8_t target_slot = target_slots[t];
        int bright = 2, timeout = 10, touch = 1, gyro = 1, nav_key = 139, nav_mode = 1, confirm_act = 1, touch_sens = 2, remote_mode = 0;
        int btn_backlight = 2, night_start = 22, night_end = 7, usbeth = 0, power_debug = 0;
        char spath[64];
        snprintf(spath, sizeof(spath), "/data/harmony/remote_slot%d_config.json", target_slot);
        FILE *sf = fopen(spath, "r");
        if (sf) {
            char sbuf[4096] = {0};
            size_t sn = fread(sbuf, 1, sizeof(sbuf) - 1, sf);
            sbuf[sn] = '\0';
            fclose(sf);
            cJSON *sroot = cJSON_Parse(sbuf);
            if (sroot) {
                cJSON *jb = cJSON_GetObjectItem(sroot, "brightness");
                cJSON *jt = cJSON_GetObjectItem(sroot, "timeout");
                cJSON *jtouch = cJSON_GetObjectItem(sroot, "touchEnabled");
                cJSON *jgyro = cJSON_GetObjectItem(sroot, "gyroEnabled");
                cJSON *jnk = cJSON_GetObjectItem(sroot, "navToggleKey");
                cJSON *jnm = cJSON_GetObjectItem(sroot, "navToggleMode");
                cJSON *jca = cJSON_GetObjectItem(sroot, "confirmActivity");
                cJSON *jts = cJSON_GetObjectItem(sroot, "touchSensitivity");
                cJSON *jrm = cJSON_GetObjectItem(sroot, "remoteMode");
                cJSON *jbb = cJSON_GetObjectItem(sroot, "btnBacklight");
                cJSON *jns = cJSON_GetObjectItem(sroot, "nightStart");
                cJSON *jne = cJSON_GetObjectItem(sroot, "nightEnd");
                cJSON *jue = cJSON_GetObjectItem(sroot, "usbEth");
                cJSON *jpd = cJSON_GetObjectItem(sroot, "powerDebug");
                cJSON *jnscreen = cJSON_GetObjectItem(sroot, "noScreen");
                int no_screen = 0;
                if (jnscreen) no_screen = cJSON_IsTrue(jnscreen) || (cJSON_IsNumber(jnscreen) && jnscreen->valueint != 0) ? 1 : 0;
                cJSON *jcap = cJSON_GetObjectItem(sroot, "capButtonsEnabled");
                int cap_buttons = 1;
                if (jcap) cap_buttons = (cJSON_IsFalse(jcap) || (cJSON_IsNumber(jcap) && jcap->valueint == 0)) ? 0 : 1;

                if (jb) bright = jb->valueint;
                if (jt) timeout = jt->valueint;
                if (jtouch) touch = cJSON_IsTrue(jtouch) || (cJSON_IsNumber(jtouch) && jtouch->valueint != 0) ? 1 : 0;
                if (jgyro) gyro = cJSON_IsTrue(jgyro) || (cJSON_IsNumber(jgyro) && jgyro->valueint != 0) ? 1 : 0;
                if (jnk) nav_key = jnk->valueint;
                if (jnm) nav_mode = jnm->valueint;
                if (jca) confirm_act = cJSON_IsTrue(jca) || (cJSON_IsNumber(jca) && jca->valueint != 0) ? 1 : 0;
                if (jts && jts->valueint >= 1 && jts->valueint <= 3) touch_sens = jts->valueint;
                if (jrm && jrm->valueint >= 0) remote_mode = jrm->valueint;
                if (jbb && jbb->valueint >= 0 && jbb->valueint <= 2) btn_backlight = jbb->valueint;
                if (jns && jns->valueint >= 0 && jns->valueint <= 23) night_start = jns->valueint;
                if (jne && jne->valueint >= 0 && jne->valueint <= 23) night_end = jne->valueint;
                if (jue) usbeth = cJSON_IsTrue(jue) || (cJSON_IsNumber(jue) && jue->valueint != 0) ? 1 : 0;
                if (jpd) power_debug = cJSON_IsTrue(jpd) || (cJSON_IsNumber(jpd) && jpd->valueint != 0) ? 1 : 0;
                int language = 0;
                cJSON *jlang = cJSON_GetObjectItem(sroot, "language");
                if (jlang) {
                    if (cJSON_IsNumber(jlang)) {
                        language = jlang->valueint;
                    } else if (cJSON_IsString(jlang)) {
                        if (strcmp(jlang->valuestring, "de") == 0) language = 1;
                        else if (strcmp(jlang->valuestring, "fr") == 0) language = 2;
                        else if (strcmp(jlang->valuestring, "nl") == 0) language = 3;
                        else if (strcmp(jlang->valuestring, "es") == 0) language = 4;
                        else if (strcmp(jlang->valuestring, "it") == 0) language = 5;
                        else if (strcmp(jlang->valuestring, "he") == 0) language = 6;
                        else language = 0;
                    }
                }
                if (language < 0 || language > 6) language = 0;
                cJSON *jtheme = cJSON_GetObjectItem(sroot, "theme");
                int theme = cJSON_IsString(jtheme) ? rf_theme_id(jtheme->valuestring) : 0;
                cJSON *jlayout = cJSON_GetObjectItem(sroot, "layout");
                int layout = cJSON_IsString(jlayout) ? rf_layout_id(jlayout->valuestring) : 0;
                /* the navigation keys are the map's (navKeys); with any, the home layout is the list (only for
                 * a remote that reports RF_CAP_NAV_KEYS: rf_remote_nav_mode()) */
                int physical_nav = rf_remote_nav_mode(target_slot);
                if (physical_nav) layout = rf_layout_id("list");
                int font_size = RF_FONT_NORMAL;
                cJSON *jfs = cJSON_GetObjectItem(sroot, "fontSize");
                if (!jfs) jfs = cJSON_GetObjectItem(sroot, "font_size");
                if (jfs) {
                    if (cJSON_IsNumber(jfs)) {
                        font_size = jfs->valueint;
                    } else if (cJSON_IsString(jfs)) {
                        if (strcasecmp(jfs->valuestring, "large") == 0) font_size = RF_FONT_LARGE;
                        else if (strcasecmp(jfs->valuestring, "xlarge") == 0 || strcasecmp(jfs->valuestring, "extra-large") == 0) font_size = RF_FONT_XLARGE;
                    }
                }
                if (font_size < RF_FONT_NORMAL || font_size > RF_FONT_XLARGE) font_size = RF_FONT_NORMAL;
                int numpad_enabled = 1;
                cJSON *jnp = cJSON_GetObjectItem(sroot, "numpadEnabled");
                if (jnp && (cJSON_IsFalse(jnp) || (cJSON_IsNumber(jnp) && jnp->valueint == 0))) numpad_enabled = 0;
                int key_ack = 0;
                cJSON *jka = cJSON_GetObjectItem(sroot, "keyAckEnabled");
                if (!jka) jka = cJSON_GetObjectItem(sroot, "key_ack_enabled");
                if (jka && (cJSON_IsTrue(jka) || (cJSON_IsNumber(jka) && jka->valueint != 0))) key_ack = 1;
                if (target_slot >= 1 && target_slot <= MAX_PAIRED_REMOTES) g_slot_key_ack[target_slot - 1] = key_ack;
                cJSON_Delete(sroot);
                rf_build_settings_push_ex(&f, target_slot, bright, timeout, touch, gyro, nav_key, nav_mode, confirm_act, touch_sens, remote_mode, btn_backlight, night_start, night_end, usbeth, no_screen, cap_buttons, power_debug, language, theme, layout, physical_nav, font_size, numpad_enabled);
                push_queue_add(&queue[t], &f);
            }
        }

        /* 7. CONFIG_END (complete) */
        uint8_t payload[26] = {0};
        payload[0] = 0x01; /* complete */
        payload[1] = config_ver;
        rf_build_frame(&f, target_slot, RF_MSG_CONFIG_END, ++g_tx_seq, RF_FLAG_ACK_REQ, payload, 2);
        push_queue_add(&queue[t], &f);
    }

    /* 8. Send each remote its queued config */
    int failed_count = 0;
    uint32_t reached = 0; /* bit <slot>: the remotes that have this push */
    for (int t = 0; t < num_targets; t++) {
        uint8_t target_slot = target_slots[t];
        int sent = push_queue_send(target_slot, config_ver, &queue[t]);
        free(queue[t].frames);
        if (sent < 0) {
            printf("[-] Config push to slot %d failed; remote keeps its old config and will request v%d when it wakes\n",
                   target_slot, config_ver);
            rf_cmdstate_push_failed(target_slot);
            rf_ha_states_lost(target_slot);
            failed_count++;
            continue;
        }
        printf("[+] Config v%d delivered to slot %d (%d device commands)\n", config_ver, target_slot, sent);
        /* the buttons and rows of this config that show a reported state; none for a remote that
           does not draw it, which also clears what an earlier remote of the slot left */
        int draws = target_slot >= 1 && target_slot <= MAX_PAIRED_REMOTES &&
                    (g_remote_versions[target_slot - 1].caps & RF_CAP_UI_STATE) != 0;
        if (draws) rf_ui_targets_append(&ui_targets[t], &ui_rows[t]);
        rf_cmdstate_set_targets(target_slot, config_ver, draws ? &ui_targets[t] : NULL);

        /* 8b. Wirelessly sync custom icons to the remote over RF if needed */
        uint16_t synced_ids[128];
        int synced_count = 0;
        uint16_t had_ids[128]; /* the ones that arrived */
        int had_count = 0;

        for (int i = 0; i < act_count; i++) {
            if ((acts[i].icon_id & 0x8000) && acts[i].icon_name[0]) {
                bool already = false;
                for (int p = 0; p < synced_count; p++) {
                    if (synced_ids[p] == acts[i].icon_id) { already = true; break; }
                }
                if (!already) {
                    if (synced_count < 128) synced_ids[synced_count++] = acts[i].icon_id;
                    if (custom_icon_registry_sync_remote(target_slot, acts[i].icon_id, acts[i].icon_name) == 0 &&
                        had_count < 128)
                        had_ids[had_count++] = acts[i].icon_id;
                }
            }
        }
        int icon_dev_lim = dev_lims[t]; /* devices the remote has */
        for (int pos = 0; pos < icon_dev_lim; pos++) {
            int i = dev_order[t][pos];
            if ((devs[i].icon_id & 0x8000) && devs[i].icon_name[0]) {
                bool already = false;
                for (int p = 0; p < synced_count; p++) {
                    if (synced_ids[p] == devs[i].icon_id) { already = true; break; }
                }
                if (!already) {
                    if (synced_count < 128) synced_ids[synced_count++] = devs[i].icon_id;
                    if (custom_icon_registry_sync_remote(target_slot, devs[i].icon_id, devs[i].icon_name) == 0 &&
                        had_count < 128)
                        had_ids[had_count++] = devs[i].icon_id;
                }
            }
        }
        /* the custom icons of on-screen buttons (queue_button_icon) */
        for (int i = 0; i < btn_custom_count[t]; i++) {
            bool already = false;
            for (int p = 0; p < synced_count; p++) {
                if (synced_ids[p] == btn_custom[t][i].id) { already = true; break; }
            }
            if (!already) {
                if (synced_count < 128) synced_ids[synced_count++] = btn_custom[t][i].id;
                if (custom_icon_registry_sync_remote(target_slot, btn_custom[t][i].id, btn_custom[t][i].name) == 0 &&
                    had_count < 128)
                    had_ids[had_count++] = btn_custom[t][i].id;
            }
        }
        /* 8c. The IR protocol table and IR config of a remote that sends IR itself (rf_ir_push.h):
           a failure leaves the remote without its own IR sends until the next push, nothing else */
        if (rf_ir_push_after_config(target_slot, config_ver) != 0)
            printf("[-] IR config to slot %d not delivered: the remote sends no IR by itself until the next push\n",
                   target_slot);
        if (target_slot >= 1 && target_slot <= MAX_PAIRED_REMOTES) {
            /* The remote applies the config when it receives this frame, but it only sends
               VERSION_REPORT on first link and every 24h, so record its new version here
               (with the shared writer: remote_id and skin stay in the file), with the pages of
               the HomeAssistant devices it now holds. */
            s_push_pages[target_slot - 1].valid = true;
            s_push_pages[target_slot - 1].config_version = config_ver;
            pthread_mutex_lock(&g_rf_ha_pages_lock);
            g_rf_ha_pages[target_slot - 1] = s_push_pages[target_slot - 1];
            pthread_mutex_unlock(&g_rf_ha_pages_lock);
            rf_state_note_config_pushed(target_slot, config_ver);
            reached |= 1u << target_slot;
            /* the custom icons chosen for the Home Assistant levels, RF_MSG_HA_BRIDGE and the
               devices' states (5.3) */
            rf_ha_after_push(target_slot, had_ids, had_count);
        }
    }

    /* a change saved while this push ran keeps the notice */
    rf_pending_push_end(reached, failed_count == 0 && !waiting);
    if (failed_count == 0 && waiting) {
        /* the pending flag stays for the remote that has not spoken yet */
        printf("[+] Config v%d pushed to the heard remotes; one not heard yet gets it with its first frame\n",
               config_ver);
    } else if (failed_count == 0) {
        printf("[+] Config push complete (acts=%d devs=%d btns=%d steps=%d ver=%d)\n",
               act_count, dev_count, btn_count, total_step_count, config_ver);
    } else {
        /* Update pending details to specify which slot(s) remain unsynced */
        for (int t = 0; t < num_targets; t++) {
            uint8_t target_slot = target_slots[t];
            int idx = target_slot - 1;
            if (idx >= 0 && idx < MAX_PAIRED_REMOTES && g_remote_versions[idx].config_version != config_ver) {
                char details[128];
                snprintf(details, sizeof(details), "{\"slot\":%d,\"diff\":\"Remote Slot %d unreachable/asleep. Will sync on wake.\"}\n",
                         target_slot, target_slot);
                atomic_file_write_str("/data/harmony/rf_sync_pending_details.json", details);
                break;
            }
        }
    }

    for (int t = 0; t < MAX_PAIRED_REMOTES; t++) {
        rf_ui_targets_free(&ui_targets[t]);
        rf_ui_targets_free(&ui_rows[t]);
    }
    g_config_push_running = false;
    pthread_mutex_unlock(&push_lock);
    /* A remote left out as not heard spoke while this push ran: it gets its own now */
    for (int i = 0; i < MAX_PAIRED_REMOTES && g_rf_push_deferred; i++) {
        if (unheard[i] && g_paired_remotes[i].heard) {
            g_rf_push_deferred = false;
            rf_request_config_push();
        }
    }
    return NULL;
}

/* One push at a time. The targets of a push are fixed when it starts: a remote paired into a
 * chosen slot asks for its push under its pipe's old slot, and the move to the chosen slot asks
 * again while that push runs. That request used to be dropped, and the remote kept the config of
 * its old slot (or none). Now a request that finds a push running is noted, and the running one
 * pushes once more when it ends, if a slot then holds a remote that the push did not reach
 * (slot_table_moved()). Other requests, such as a remote asking again for its config every few
 * seconds during a long push, are served by the push that runs. A flag and a trylock: a
 * request never waits for the running push. */
static pthread_mutex_t s_push_gate = PTHREAD_MUTEX_INITIALIZER;
static volatile bool s_push_again;
static volatile bool s_push_active;

/* The pipe of each slot, then whether it holds a remote: a pipe moved to a chosen slot changes
 * the table first and the slots' state a moment later (rf_slot_map_claim_pipe()), and a push can
 * pick its targets in between */
static void slot_table_now(uint8_t *table) {
    for (uint8_t s = 1; s <= MAX_PAIRED_REMOTES; s++) {
        table[s - 1] = rf_slot_to_pipe(s);
        table[MAX_PAIRED_REMOTES + s - 1] = g_paired_remotes[s - 1].active;
    }
}

/* Whether a slot holds a remote now that the push did not reach: it held none or had another
 * pipe when the push picked its targets. A slot that only lost its remote needs no push: the
 * move fills the chosen slot before it forgets the old one, and a push that picked its targets
 * in between already reached the chosen slot (it was pushed twice) */
static bool slot_table_moved(const uint8_t *before) {
    uint8_t now[2 * MAX_PAIRED_REMOTES];
    slot_table_now(now);
    for (int i = 0; i < MAX_PAIRED_REMOTES; i++) {
        if (now[MAX_PAIRED_REMOTES + i] && (!before[MAX_PAIRED_REMOTES + i] || before[i] != now[i])) return true;
    }
    return false;
}

void *config_push_worker(void *arg) {
    if (pthread_mutex_trylock(&s_push_gate) != 0) {
        s_push_again = true;
        printf("[-] Config push already in progress (noted: it runs again if a slot moved)\n");
        return NULL;
    }
    s_push_active = true;
    for (;;) {
        slot_table_now(s_push_table); /* the push may end before it picks targets */
        s_push_again = false;
        config_push_once(arg);
        if (s_push_again && slot_table_moved(s_push_table) && g_running) {
            printf("[*] Config push asked for while a slot moved: pushing again\n");
            continue;
        }
        s_push_active = false;
        pthread_mutex_unlock(&s_push_gate);
        /* a request between the check above and the unlock found the gate still taken */
        if (!s_push_again || !slot_table_moved(s_push_table) || !g_running || pthread_mutex_trylock(&s_push_gate) != 0) break;
        s_push_active = true;
        printf("[*] Config push asked for while a slot moved: pushing again\n");
    }
    return NULL;
}

/* False for a moment after rf_request_config_push(): from pthread_create() until the new thread
 * takes s_push_gate. A restart due in that window ends hub_rf before that push starts; the
 * window is tiny and the restart happens either way, so it is left as is. */
bool rf_config_push_active(void) {
    return s_push_active || g_config_push_running;
}

int rf_config_push_retry_skipped(void) {
    if (s_skipped == SKIPPED_NOT || is_ota_busy() || rf_plugin_busy()) return 0;
    int st = g_rf_ota.status_code;
    if (st == 1 || st == 3) return 0; /* still preparing or sending */
    bool update = s_skipped == SKIPPED_FOR_UPDATE;
    s_skipped = SKIPPED_NOT;
    if (st == 2 && update) { /* after a plugin transfer, 2 is from some update before it */
        /* the update was installed: the remote restarts and asks for its config itself, and
         * that push goes to every linked remote (a push now would go to a remote that is
         * restarting, and keep its own request out while it waits for it) */
        printf("[*] Skipped config push dropped: the updated remote asks for its config after its restart\n");
        return 0;
    }
    printf("[*] Config push skipped during the %s: pushing now\n", update ? "update" : "plugin transfer");
    rf_request_config_push();
    return 1;
}
