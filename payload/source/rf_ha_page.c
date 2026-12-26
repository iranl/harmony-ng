/* The page of a HomeAssistant device as a config push sends it. See rf_ha_page.h. */
#include "rf_ha_page.h"
#include "rf_button_list.h"
#include "rf_config_push.h"
#include "rf_keymap.h"

#include <pthread.h>
#include <stdio.h>
#include <string.h>

static const char *str_of(const cJSON *o, const char *key) {
    const cJSON *j = cJSON_GetObjectItemCaseSensitive(o, key);
    return cJSON_IsString(j) && j->valuestring[0] ? j->valuestring : NULL;
}

static int is_exported(const cJSON *o) {
    return !cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(o, "ha"), "exported"));
}

/* The select whose options RF_MSG_HA_STATE's input counts (docs/API.md 12.2, the rule of
 * config_sanitize.c ha_input_select()) */
static const cJSON *input_select(const cJSON *dev) {
    const cJSON *c = NULL;
    cJSON_ArrayForEach(c, cJSON_GetObjectItemCaseSensitive(dev, "commands")) {
        const char *kind = str_of(c, "kind");
        if (!kind || strcmp(kind, "select") != 0 || !is_exported(c) || !str_of(c, "name")) continue;
        const char *cls = str_of(c, "class");
        const char *sf = str_of(c, "stateField");
        if (cls ? strcmp(cls, "input") == 0 : sf && strcmp(sf, "input") == 0) return c;
    }
    return NULL;
}

/* The command an entry sends: the command itself, or for an entry of screen_buttons the device's
 * command it names (NULL when it names another device's, or none) */
static const cJSON *entry_command(const cJSON *dev, const char *dev_id, const cJSON *item, int from_sbtns) {
    if (!from_sbtns) return cJSON_IsObject(item) ? item : NULL;
    const char *of = str_of(item, "deviceId");
    const char *name = str_of(item, "command");
    if ((of && strcmp(of, dev_id) != 0) || !name) return NULL;
    const cJSON *c = NULL;
    cJSON_ArrayForEach(c, cJSON_GetObjectItemCaseSensitive(dev, "commands")) {
        const char *n = str_of(c, "name");
        if (n && strcmp(n, name) == 0) return c;
    }
    return NULL;
}

/* A binding's fixed value or "by" (docs/API.md 12.4): the press sends it, whatever the command's kind */
static int has_fixed_value(const cJSON *item) {
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(item, "value");
    return cJSON_IsNumber(v) || cJSON_IsString(v) || cJSON_IsNumber(cJSON_GetObjectItemCaseSensitive(item, "by"));
}

static uint8_t kind_of(const cJSON *cmd) {
    const char *k = str_of(cmd, "kind");
    if (!k) return RF_HA_KIND_BUTTON;
    if (strcmp(k, "switch") == 0) return RF_HA_KIND_SWITCH;
    if (strcmp(k, "slider") == 0) return RF_HA_KIND_SLIDER;
    if (strcmp(k, "select") == 0) return RF_HA_KIND_SELECT;
    return RF_HA_KIND_BUTTON;
}

int rf_ha_range_text(const cJSON *cmd, char *buf, size_t size) {
    const cJSON *range = cJSON_GetObjectItemCaseSensitive(cmd, "range");
    const cJSON *lo = cJSON_GetArrayItem(range, 0), *hi = cJSON_GetArrayItem(range, 1);
    const cJSON *step = cJSON_GetObjectItemCaseSensitive(cmd, "step");
    if (kind_of(cmd) != RF_HA_KIND_SLIDER || !cJSON_IsNumber(step) || !cJSON_IsNumber(lo) || !cJSON_IsNumber(hi)) return 0;
    const char *unit = str_of(cmd, "unit");
    snprintf(buf, size, "%g %g %g %.15s", lo->valuedouble, hi->valuedouble, step->valuedouble, unit ? unit : "");
    return 1;
}

/* The field the command shows, only in the pairs a remote can draw (5.3), with 12.2's defaults */
static uint8_t field_of(const cJSON *cmd, uint8_t kind, const cJSON *input, int climate) {
    const char *sf = str_of(cmd, "stateField");
    switch (kind) {
        case RF_HA_KIND_BUTTON:
        case RF_HA_KIND_SWITCH:
            if (!sf) return kind == RF_HA_KIND_SWITCH ? RF_HA_FIELD_POWER : RF_HA_FIELD_NONE;
            if (strcmp(sf, "power") == 0) return RF_HA_FIELD_POWER;
            return strcmp(sf, "muted") == 0 ? RF_HA_FIELD_MUTED : RF_HA_FIELD_NONE;
        case RF_HA_KIND_SLIDER:
            if (!sf || strcmp(sf, "level") == 0) return RF_HA_FIELD_LEVEL;
            if (strcmp(sf, "volume") == 0) return RF_HA_FIELD_VOLUME;
            if (strcmp(sf, "color_temp") == 0) return RF_HA_FIELD_COLOR_TEMP;
            return strcmp(sf, "hue") == 0 ? RF_HA_FIELD_HUE : RF_HA_FIELD_NONE;
        case RF_HA_KIND_SELECT:
            if (cmd == input) return RF_HA_FIELD_INPUT;
            if (!climate || !sf) return RF_HA_FIELD_NONE; /* 6 and 7 are a light's colours to an older remote */
            if (strcmp(sf, "mode") == 0) return RF_HA_FIELD_MODE;
            return strcmp(sf, "fan_mode") == 0 ? RF_HA_FIELD_FAN_MODE : RF_HA_FIELD_NONE;
        default:
            return RF_HA_FIELD_NONE;
    }
}

/* An entry of screen_buttons keeps its own label, a command its catalog label (12.2), else its name */
static const char *entry_label(const cJSON *item, int from_sbtns) {
    const char *l = !from_sbtns && cJSON_IsObject(item) ? str_of(item, "label") : NULL;
    return l ? l : rf_device_cmd_label(item, from_sbtns);
}

const char *rf_ha_option(const cJSON *cmd, int i) {
    if (i < 0 || i >= RF_HA_OPTIONS_MAX) return NULL;
    const cJSON *o = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(cmd, "options"), i);
    return cJSON_IsString(o) ? o->valuestring : NULL;
}

int rf_ha_text_frames(const char *txt) {
    size_t n = txt ? strlen(txt) : 0;
    return (int)((n + RF_HA_TEXT_PART - 1) / RF_HA_TEXT_PART);
}

int rf_ha_label_is_long(const char *label) {
    return label && strlen(label) > 22;
}

static int options_frames(const cJSON *cmd) {
    int n = 0, i = 0;
    const cJSON *o = NULL;
    cJSON_ArrayForEach(o, cJSON_GetObjectItemCaseSensitive(cmd, "options")) {
        if (i++ >= RF_HA_OPTIONS_MAX) break;
        if (cJSON_IsString(o)) n += rf_ha_text_frames(o->valuestring);
    }
    return n;
}

void rf_ha_page_begin(rf_ha_iter_t *it, const cJSON *map, const cJSON *dev, const char *dev_id,
                      int first_select, const rf_ha_plan_t *plan) {
    memset(it, 0, sizeof(*it));
    it->dev = dev;
    it->dev_id = dev_id;
    it->input = input_select(dev);
    const cJSON *list = rf_resolve_device_cmd_list(map, dev_id, cJSON_GetObjectItemCaseSensitive(dev, "commands"),
                                                   &it->from_sbtns);
    it->item = cJSON_IsArray(list) ? list->child : NULL;
    it->idx = -1;
    it->select = first_select;
    it->plan = plan;
}

int rf_ha_page_next(rf_ha_iter_t *it, rf_ha_entry_t *e) {
    if (!it->item || it->idx + 1 >= RF_HA_PAGE_ENTRIES_MAX) return 0;
    const cJSON *item = it->item;
    it->item = item->next;
    it->idx++;
    memset(e, 0, sizeof(*e));
    e->cmd = entry_command(it->dev, it->dev_id, item, it->from_sbtns);
    e->label = entry_label(item, it->from_sbtns);
    e->item = item;
    if (!e->cmd) return 1; /* a plain button: RF_HA_KIND_BUTTON, no field */
    if (!is_exported(e->cmd)) {
        e->kind = RF_HA_KIND_NOT_SENDABLE;
    } else if (!it->from_sbtns || !has_fixed_value(item)) {
        e->kind = kind_of(e->cmd);
        char range[RF_HA_RANGE_TEXT_MAX];
        if (e->kind == RF_HA_KIND_SELECT && it->select++ >= it->plan->selects) e->kind = RF_HA_KIND_NOT_SENDABLE;
        /* without its range a remote takes it for a brightness: a key would add a quarter of the range */
        if (!it->plan->with_range && rf_ha_range_text(e->cmd, range, sizeof(range))) e->kind = RF_HA_KIND_NOT_SENDABLE;
        e->field = field_of(e->cmd, e->kind, it->input, it->plan->climate);
    }
    return 1;
}

void rf_ha_plan_make(const cJSON *map, const cJSON *const *devs, char ids[][32], int plain_count,
                     const uint8_t *order, int lim, uint8_t caps9, rf_ha_plan_t *plan) {
    memset(plan, 0, sizeof(*plan));
    plan->climate = plan->with_range = (caps9 & RF_CAP9_HA_CLIMATE) != 0;
    plan->selects = 0x7FFFFFFF; /* all of them while they are counted */
    int groups = 0, ranges = 0, areas = 0, labels = 0, options = 0;
    rf_ha_iter_t it;
    rf_ha_entry_t e;
    char range[RF_HA_RANGE_TEXT_MAX];
    for (int p = 0; p < lim; p++) {
        int d = order[p];
        if (d < plain_count) continue;
        groups += rf_ha_text_frames(str_of(devs[d], "group"));
        if (!plan->climate) continue;
        rf_ha_page_begin(&it, map, devs[d], ids[d], 0, plan);
        while (rf_ha_page_next(&it, &e))
            if (e.kind == RF_HA_KIND_SLIDER && rf_ha_range_text(e.cmd, range, sizeof(range)))
                ranges += rf_ha_text_frames(range);
    }
    if (groups + ranges > RF_HA_TEXT_FRAMES_MAX) plan->with_range = ranges = 0;
    groups += ranges; /* both go before anything else */
    int seen = 0, full = 0, selects = 0;
    for (int p = 0; p < lim; p++) {
        int d = order[p];
        if (d < plain_count) continue;
        plan->first_select[d] = seen;
        areas += rf_ha_text_frames(str_of(devs[d], "area"));
        rf_ha_page_begin(&it, map, devs[d], ids[d], seen, plan);
        while (rf_ha_page_next(&it, &e)) {
            if (rf_ha_label_is_long(e.label)) labels += rf_ha_text_frames(e.label);
            if (e.kind != RF_HA_KIND_SELECT) continue;
            /* past the limit the selects go from the last one back: the first ones that fit stay */
            int n = options_frames(e.cmd);
            if (!full && groups + options + n > RF_HA_TEXT_FRAMES_MAX) full = 1;
            if (!full) selects++;
            options += n;
        }
        seen = it.select;
    }
    plan->selects = selects;
    plan->with_area = groups + options + areas <= RF_HA_TEXT_FRAMES_MAX;
    plan->with_label = groups + options + areas + labels <= RF_HA_TEXT_FRAMES_MAX;
}

static uint32_t sum_bytes(uint32_t h, const void *p, size_t n) { /* FNV-1a */
    const uint8_t *b = p;
    for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 16777619u;
    return h;
}

static uint32_t sum_text(uint32_t h, const char *t) {
    return sum_bytes(h, t ? t : "", t ? strlen(t) + 1 : 1);
}

uint32_t rf_ha_page_sum(const cJSON *map, const cJSON *dev, const char *dev_id, int first_select,
                        const rf_ha_plan_t *plan) {
    uint32_t h = 2166136261u;
    rf_ha_iter_t it;
    rf_ha_entry_t e;
    rf_ha_page_begin(&it, map, dev, dev_id, first_select, plan);
    while (rf_ha_page_next(&it, &e)) {
        uint8_t head[2] = { e.kind, e.field };
        h = sum_text(sum_bytes(h, head, sizeof(head)), e.label);
        char range[RF_HA_RANGE_TEXT_MAX];
        if (e.kind == RF_HA_KIND_SLIDER && rf_ha_range_text(e.cmd, range, sizeof(range))) h = sum_text(h, range);
        if (e.kind != RF_HA_KIND_SELECT) continue;
        const cJSON *o = NULL;
        int i = 0;
        cJSON_ArrayForEach(o, cJSON_GetObjectItemCaseSensitive(e.cmd, "options")) {
            if (i++ >= RF_HA_OPTIONS_MAX) break;
            h = sum_text(h, cJSON_IsString(o) ? o->valuestring : NULL);
        }
        uint8_t end = 0xFF; /* no byte of a UTF-8 text: the options end here */
        h = sum_bytes(h, &end, 1);
    }
    return h;
}

/* The checksum the slot's last push kept for the device: 1 and *sum, 0 for none, or when the
 * remote reported another config version since */
static int kept_sum(uint8_t slot, const char *dev_id, uint32_t *sum) {
    const rf_ha_pages_t *k = &g_rf_ha_pages[slot - 1];
    int found = 0;
    pthread_mutex_lock(&g_rf_ha_pages_lock);
    bool same = k->valid && k->config_version == g_remote_versions[slot - 1].config_version;
    for (int i = 0; same && i < k->n && !found; i++) {
        if (strcmp(k->page[i].id, dev_id) != 0) continue;
        *sum = k->page[i].sum;
        found = 1;
    }
    pthread_mutex_unlock(&g_rf_ha_pages_lock);
    return found;
}

int rf_ha_page_open(uint8_t slot, const char *dev_id, rf_ha_page_t *pg) {
    if (slot < 1 || slot > MAX_PAIRED_REMOTES || !dev_id || !dev_id[0]) return 0;
    pthread_mutex_lock(&g_map_lock); /* before the device list's lock, as everywhere (rf_keymap.c) */
    rf_devices_cache_lock();
    const cJSON *root = rf_get_devices_cache();
    const cJSON *devs[RF_MAX_DEVICES];
    char ids[RF_MAX_DEVICES][32];
    uint8_t order[RF_MAX_DEVICES];
    int plain = 0;
    int n = rf_push_devices(cJSON_IsArray(root) ? root : cJSON_GetObjectItemCaseSensitive(root, "devices"), devs, ids,
                            &plain, NULL);
    const cJSON *map = get_remote_map_unlocked(slot);
    int lim = rf_push_device_order(slot, map, ids, plain, n, order);
    for (int p = 0; p < lim; p++) {
        int d = order[p];
        if (d < plain || strcmp(ids[d], dev_id) != 0) continue;
        rf_ha_plan_make(map, devs, ids, plain, order, lim, g_remote_versions[slot - 1].caps9, &pg->plan);
        int first = pg->plan.first_select[d];
        uint32_t kept = 0;
        pg->current = kept_sum(slot, dev_id, &kept) &&
                      kept == rf_ha_page_sum(map, devs[d], dev_id, first, &pg->plan);
        rf_ha_page_begin(&pg->it, map, devs[d], dev_id, first, &pg->plan);
        return 1;
    }
    rf_ha_page_close();
    return 0;
}

void rf_ha_page_close(void) {
    rf_devices_cache_unlock();
    pthread_mutex_unlock(&g_map_lock);
}

/* The device's commands, NULL for none. Call with the device list's lock held. */
static const cJSON *commands_of(const char *dev_id) {
    const cJSON *root = rf_get_devices_cache();
    const cJSON *devices = cJSON_IsArray(root) ? root : cJSON_GetObjectItemCaseSensitive(root, "devices");
    const cJSON *d = NULL;
    cJSON_ArrayForEach(d, devices) {
        const char *id = str_of(d, "id");
        if (id && strcmp(id, dev_id) == 0) break;
    }
    return cJSON_GetObjectItemCaseSensitive(d, "commands");
}

bool rf_ha_has_range(const char *dev_id) {
    char text[RF_HA_RANGE_TEXT_MAX];
    bool found = false;
    rf_devices_cache_lock();
    const cJSON *c = NULL, *commands = commands_of(dev_id);
    cJSON_ArrayForEach(c, commands) if (rf_ha_range_text(c, text, sizeof(text))) found = true;
    rf_devices_cache_unlock();
    return found;
}

void rf_ha_white_range(const char *dev_id, uint16_t kelvin[2]) {
    kelvin[0] = kelvin[1] = 0;
    rf_devices_cache_lock();
    const cJSON *c = NULL, *range = NULL, *commands = commands_of(dev_id);
    cJSON_ArrayForEach(c, commands) {
        if (!is_exported(c) || field_of(c, kind_of(c), NULL, 0) != RF_HA_FIELD_COLOR_TEMP) continue;
        range = cJSON_GetObjectItemCaseSensitive(c, "range");
        break;
    }
    const cJSON *lo = cJSON_GetArrayItem(range, 0), *hi = cJSON_GetArrayItem(range, 1);
    if (cJSON_IsNumber(lo) && cJSON_IsNumber(hi) && lo->valuedouble >= 1 && hi->valuedouble <= 65535 &&
        lo->valuedouble < hi->valuedouble) {
        kelvin[0] = (uint16_t)lo->valuedouble;
        kelvin[1] = (uint16_t)hi->valuedouble;
    }
    rf_devices_cache_unlock();
}
