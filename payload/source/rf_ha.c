/* Home Assistant devices on the remote (docs/HARMONY_RF_PROTOCOL.md 5.3): RF_MSG_HA_BRIDGE,
 * RF_MSG_HA_STATE and RF_MSG_HA_VALUE. See rf_ha.h. */
#include "rf_ha.h"
#include "rf_ha_page.h"
#include "rf_state.h"
#include "rf_spi.h"
#include "rf_keymap.h"
#include "rf_config_push.h"
#include "rf_plugin.h"
#include "rf_blob.h"
#include "remote_stock_icons.h"
#include "custom_icon_registry.h"
#include "cJSON.h"

#include <errno.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define DEVICES_FILE "/data/harmony/config/devices.json"
#define HA_ICONS_FILE "/data/harmony/config/ha_icons.json"
#define STATES_MAX 64            /* HomeAssistant devices the Hub keeps (ha_catalog.h HA_MAX_DEVICES) */
#define STATES_BODY_MAX (128 * 1024) /* GET /api/device-state: about 500 bytes a device */
#define SEND_TRIES 3
#define ICON_TRIES 3             /* rounds a custom image that does not arrive is sent again */

typedef struct {
    char id[8];                  /* "" a free entry */
    uint8_t available, power, muted;
    uint16_t level, volume, color_temp, hue; /* 0..RF_HA_SLIDER_SCALE, RF_HA_LEVEL_NONE */
    char input[64];              /* the input's name, "" none */
    char mode[32], fan_mode[32]; /* a thermostat's, "" none */
    int16_t temperature;         /* its room's in tenths, RF_HA_TEMP_NONE */
} ha_state_t;

typedef struct {
    int pushed;                  /* the last push since hub_rf started carried HomeAssistant devices; -1 no push */
    bool hold;                   /* it reported another config version: a push follows (5.3) */
    bool try_now;                /* something may be due and the remote may be awake */
    bool asleep;                 /* it ACKed no try: no image goes until it ACKs or is heard */
    unsigned heard;              /* counts rf_ha_heard() */
    unsigned gen;                /* counts forget_acks_locked(): an ACK from before one says nothing */
    int icon_tries;              /* rounds left for the custom images of the chosen icons */
    bool bridge_acked;
    uint8_t bridge[1 + 2 * RF_HA_ICON_COUNT];
    bool pending[STATES_MAX], acked[STATES_MAX];
    uint8_t last[STATES_MAX][20]; /* RF_MSG_HA_STATE payload[4..23] it ACKed last */
} ha_slot_t;

static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t s_send_lock = PTHREAD_MUTEX_INITIALIZER; /* one of these frames in flight at a time */
static ha_slot_t s_slot[MAX_PAIRED_REMOTES] = {
    { .pushed = -1 }, { .pushed = -1 }, { .pushed = -1 }, { .pushed = -1 }, { .pushed = -1 }, { .pushed = -1 }
};
_Static_assert(MAX_PAIRED_REMOTES == 6, "s_slot starts every slot with pushed -1");
static ha_state_t s_states[STATES_MAX];
static int s_bridge = -1;
static bool s_states_read, s_icons_read;
static unsigned s_icons_gen; /* counts the choices of icons: a file read before the last one is old */
static char s_icon_names[RF_HA_ICON_COUNT][64];
static uint16_t s_icon_ids[RF_HA_ICON_COUNT];
static bool s_sender_running, s_sender_again;
static uint64_t s_next_read_ms;
static int s_read_retry_ms = 5000;
static struct stat s_devices_st;

void rf_ha_set_read_retry_ms(int ms) {
    s_read_retry_ms = ms;
}

void rf_ha_reset(void) {
    pthread_mutex_lock(&s_lock);
    memset(s_slot, 0, sizeof(s_slot));
    for (int i = 0; i < MAX_PAIRED_REMOTES; i++) s_slot[i].pushed = -1;
    memset(s_states, 0, sizeof(s_states));
    s_bridge = -1;
    s_states_read = s_icons_read = false;
    s_next_read_ms = 0;
    memset(&s_devices_st, 0, sizeof(s_devices_st));
    pthread_mutex_unlock(&s_lock);
}

int rf_ha_bridge_state(void) {
    pthread_mutex_lock(&s_lock);
    int st = s_bridge;
    pthread_mutex_unlock(&s_lock);
    return st;
}

/* ---- the table: call with s_lock held ---- */

static bool ready_locked(void) {
    return s_bridge >= 0 && s_states_read && s_icons_read;
}

/* The remotes RF_MSG_HA_BRIDGE and RF_MSG_HA_STATE go to (5.3) */
static bool is_recipient_locked(int idx) {
    return g_paired_remotes[idx].active && (g_remote_versions[idx].caps & RF_CAP_HA_DEVICES) &&
           s_slot[idx].pushed != 0 && !s_slot[idx].hold;
}

/* The slot's last push carried the device; before the first push every device counts */
static bool slot_has_locked(int idx, const char *id) {
    if (s_slot[idx].pushed < 0) return true;
    const rf_ha_pages_t *p = &g_rf_ha_pages[idx];
    bool has = false;
    pthread_mutex_lock(&g_rf_ha_pages_lock);
    for (int i = 0; i < p->n && !has; i++) has = strcmp(p->page[i].id, id) == 0;
    pthread_mutex_unlock(&g_rf_ha_pages_lock);
    return has;
}

static bool slot_has_pages(int idx) {
    pthread_mutex_lock(&g_rf_ha_pages_lock);
    bool has = g_rf_ha_pages[idx].n > 0;
    pthread_mutex_unlock(&g_rf_ha_pages_lock);
    return has;
}

static void forget_acks_locked(ha_slot_t *s) {
    s->gen++;
    s->bridge_acked = false;
    memset(s->acked, 0, sizeof(s->acked));
    memset(s->pending, 1, sizeof(s->pending));
}

static void state_changed_locked(int i) {
    for (int k = 0; k < MAX_PAIRED_REMOTES; k++) {
        s_slot[k].pending[i] = true;
        s_slot[k].try_now = true;
    }
}

/* The device is gone: its entry is free */
static void drop_state_locked(int i) {
    memset(&s_states[i], 0, sizeof(s_states[i]));
    for (int k = 0; k < MAX_PAIRED_REMOTES; k++) s_slot[k].acked[i] = false;
}

static uint16_t thousandths(const cJSON *j) {
    if (!cJSON_IsNumber(j) || !(j->valuedouble >= 0 && j->valuedouble <= 1)) return RF_HA_LEVEL_NONE;
    return (uint16_t)(j->valuedouble * RF_HA_SLIDER_SCALE + 0.5);
}

static int16_t tenths(const cJSON *j) {
    if (!cJSON_IsNumber(j) || !(j->valuedouble > -3276 && j->valuedouble < 3276)) return RF_HA_TEMP_NONE;
    return (int16_t)(j->valuedouble * 10 + (j->valuedouble < 0 ? -0.5 : 0.5));
}

static void copy_text(char *buf, size_t size, const cJSON *j) {
    if (cJSON_IsString(j)) snprintf(buf, size, "%s", j->valuestring);
}

/* One device of hub_daemon's state list (docs/API.md 13.4, 13.5): 1 when its entry changed. Only
 * the source "ha"; an entry without a source is taken as one (POST /api/rf/ha-state). only_new:
 * an entry a post gave already is newer than the list. */
static int apply_state_locked(const cJSON *it, bool only_new) {
    const cJSON *jd = cJSON_GetObjectItemCaseSensitive(it, "device");
    const cJSON *js = cJSON_GetObjectItemCaseSensitive(it, "source");
    if (!cJSON_IsString(jd) || !jd->valuestring[0] || strlen(jd->valuestring) >= sizeof(s_states[0].id)) return 0;
    if (js && (!cJSON_IsString(js) || strcmp(js->valuestring, "ha") != 0)) return 0;
    int at = -1, unused = -1;
    for (int i = 0; i < STATES_MAX && at < 0; i++) {
        if (strcmp(s_states[i].id, jd->valuestring) == 0) at = i;
        else if (!s_states[i].id[0] && unused < 0) unused = i;
    }
    if (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(it, "removed"))) {
        if (at < 0) return 0;
        drop_state_locked(at);
        return 1;
    }
    if (at >= 0 && only_new) return 0;
    ha_state_t n;
    memset(&n, 0, sizeof(n));
    snprintf(n.id, sizeof(n.id), "%s", jd->valuestring);
    n.available = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(it, "available"));
    const cJSON *jp = cJSON_GetObjectItemCaseSensitive(it, "power");
    n.power = !cJSON_IsString(jp) ? RF_HA_STATE_UNKNOWN : strcmp(jp->valuestring, "on") == 0 ? 1
              : strcmp(jp->valuestring, "off") == 0 ? 0 : RF_HA_STATE_UNKNOWN;
    const cJSON *jm = cJSON_GetObjectItemCaseSensitive(it, "muted");
    n.muted = !cJSON_IsBool(jm) ? RF_HA_STATE_UNKNOWN : cJSON_IsTrue(jm) ? 1 : 0;
    n.level = thousandths(cJSON_GetObjectItemCaseSensitive(it, "level"));
    n.volume = thousandths(cJSON_GetObjectItemCaseSensitive(it, "volume"));
    n.color_temp = thousandths(cJSON_GetObjectItemCaseSensitive(it, "color_temp"));
    n.hue = thousandths(cJSON_GetObjectItemCaseSensitive(it, "hue"));
    n.temperature = tenths(cJSON_GetObjectItemCaseSensitive(it, "temperature"));
    copy_text(n.input, sizeof(n.input), cJSON_GetObjectItemCaseSensitive(it, "input"));
    copy_text(n.mode, sizeof(n.mode), cJSON_GetObjectItemCaseSensitive(it, "mode"));
    copy_text(n.fan_mode, sizeof(n.fan_mode), cJSON_GetObjectItemCaseSensitive(it, "fan_mode"));
    if (at < 0) {
        if (unused < 0) return 0;
        at = unused;
        for (int k = 0; k < MAX_PAIRED_REMOTES; k++) s_slot[k].acked[at] = false;
    } else if (memcmp(&s_states[at], &n, sizeof(n)) == 0) {
        return 0;
    }
    s_states[at] = n;
    state_changed_locked(at);
    return 1;
}

/* ---- what hub_rf reads when it starts ---- */

static cJSON *get_daemon(const char *path, size_t max) {
    char *resp = malloc(max);
    if (!resp) return NULL;
    cJSON *j = NULL;
    if (http_request_local(DAEMON_PORT, "GET", path, NULL, resp, max, 1000) == 200) j = cJSON_Parse(resp);
    free(resp);
    return j;
}

/* As a config push sends a device's icon (rf_config_push.c, send_as_custom_icon): an uploaded
   icon as a custom one, a stock image by its id, another file of the Hub as a custom one */
static uint16_t ha_icon_id(const char *name) {
    if (custom_icon_registry_has_uploaded_file(name)) return custom_icon_registry_get_id(name);
    uint16_t id = lookup_stock_icon_id(name);
    if (id) return id;
    return custom_icon_registry_has_file(name) ? custom_icon_registry_get_id(name) : 0;
}

/* The icons chosen for the Home Assistant levels (docs/API.md 12.6). A missing file: none. */
static bool read_icons(void) {
    char names[RF_HA_ICON_COUNT][64];
    uint16_t ids[RF_HA_ICON_COUNT] = {0};
    memset(names, 0, sizeof(names));
    pthread_mutex_lock(&s_lock);
    unsigned gen = s_icons_gen;
    pthread_mutex_unlock(&s_lock);
    FILE *fp = fopen(HA_ICONS_FILE, "r");
    if (!fp && errno != ENOENT) return false;
    if (fp) {
        char buf[2048];
        size_t n = fread(buf, 1, sizeof(buf) - 1, fp);
        int bad = ferror(fp);
        fclose(fp);
        if (bad) return false;
        buf[n] = '\0';
        cJSON *root = cJSON_Parse(buf);
        for (int i = 0; root && i < RF_HA_ICON_COUNT; i++) {
            const cJSON *it = cJSON_GetObjectItemCaseSensitive(root, rf_ha_icon_id(i));
            if (!cJSON_IsString(it) || !it->valuestring[0]) continue;
            snprintf(names[i], sizeof(names[i]), "%s", it->valuestring);
            ids[i] = ha_icon_id(names[i]);
        }
        cJSON_Delete(root);
    }
    pthread_mutex_lock(&s_lock);
    bool latest = gen == s_icons_gen;
    if (latest) {
        memcpy(s_icon_names, names, sizeof(names));
        memcpy(s_icon_ids, ids, sizeof(ids));
        s_icons_read = true;
    }
    pthread_mutex_unlock(&s_lock);
    return latest;
}

/* Reads what is not known yet. False: something is still missing, and is tried again later. */
static bool read_missing(void) {
    pthread_mutex_lock(&s_lock);
    bool bridge = s_bridge < 0, states = !s_states_read, icons = !s_icons_read;
    pthread_mutex_unlock(&s_lock);
    if (bridge) {
        cJSON *j = get_daemon("/api/ha-bridge", 3072);
        const cJSON *jc = cJSON_GetObjectItemCaseSensitive(j, "connected");
        pthread_mutex_lock(&s_lock);
        if (cJSON_IsBool(jc) && s_bridge < 0) s_bridge = cJSON_IsTrue(jc); /* a post meanwhile is newer */
        pthread_mutex_unlock(&s_lock);
        cJSON_Delete(j);
    }
    if (states) {
        cJSON *j = get_daemon("/api/device-state", STATES_BODY_MAX);
        const cJSON *devs = cJSON_GetObjectItemCaseSensitive(j, "devices");
        if (cJSON_IsArray(devs)) {
            const cJSON *it = NULL;
            pthread_mutex_lock(&s_lock);
            cJSON_ArrayForEach(it, devs) apply_state_locked(it, true);
            s_states_read = true;
            pthread_mutex_unlock(&s_lock);
        }
        cJSON_Delete(j);
    }
    if (icons) read_icons();
    pthread_mutex_lock(&s_lock);
    bool ok = ready_locked();
    if (!ok) s_next_read_ms = get_monotonic_ms() + (uint64_t)s_read_retry_ms;
    pthread_mutex_unlock(&s_lock);
    return ok;
}

/* ---- the frames ---- */

/* A push, a remote update, a remote plugin's transfer or another blob (the IR tables, rf_blob.h)
 * has the radio: these frames wait and go after it. The push's own thread sends them at the end of
 * each remote's push. */
static bool radio_taken(bool from_push) {
    return is_ota_busy() || g_rf_ota.status_code == 3 || rf_plugin_busy() || rf_blob_busy() ||
           (!from_push && rf_config_push_active());
}

static void put16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)(v >> 8);
}

static uint8_t option_index(const cJSON *select, const char *text) {
    for (int i = 0; text[0] && i < RF_HA_OPTIONS_MAX; i++) {
        const char *o = rf_ha_option(select, i);
        if (o && strcmp(o, text) == 0) return (uint8_t)i;
    }
    return RF_HA_INPUT_NONE;
}

/* What of the state depends on the page the remote holds: the index of the input, the mode and the
 * fan mode among its options, and the level of a range, which stands for other degrees when the
 * range changed since the push. Not known when the page is not the one the last push sent. */
static void put_page_values(uint8_t slot, const ha_state_t *st, uint8_t *p) {
    p[11] = p[20] = p[21] = RF_HA_INPUT_NONE;
    rf_ha_page_t pg;
    if (!st->input[0] && !st->mode[0] && !st->fan_mode[0] &&
        (st->level == RF_HA_LEVEL_NONE || !rf_ha_has_range(st->id))) return; /* most states: no page to plan */
    if (!rf_ha_page_open(slot, st->id, &pg)) return;
    const cJSON *c = NULL;
    char range[RF_HA_RANGE_TEXT_MAX];
    if (!pg.current) cJSON_ArrayForEach(c, cJSON_GetObjectItemCaseSensitive(pg.it.dev, "commands"))
        if (rf_ha_range_text(c, range, sizeof(range))) put16(&p[6], RF_HA_LEVEL_NONE);
    rf_ha_entry_t e;
    while (pg.current && rf_ha_page_next(&pg.it, &e)) {
        if (e.kind != RF_HA_KIND_SELECT) continue;
        if (e.field == RF_HA_FIELD_INPUT) p[11] = option_index(e.cmd, st->input);
        else if (e.field == RF_HA_FIELD_MODE) p[20] = option_index(e.cmd, st->mode);
        else if (e.field == RF_HA_FIELD_FAN_MODE) p[21] = option_index(e.cmd, st->fan_mode);
    }
    rf_ha_page_close();
}

typedef enum { SENT, NO_ACK, WAIT, NOT_DUE } send_result_t;

static bool build_bridge(uint8_t slot, uint8_t *p) {
    pthread_mutex_lock(&s_lock);
    ha_slot_t *s = &s_slot[slot - 1];
    memset(p, 0, 25);
    p[0] = s_bridge == 1;
    for (int i = 0; i < RF_HA_ICON_COUNT; i++) {
        p[1 + 2 * i] = (uint8_t)(s_icon_ids[i] & 0xFF);
        p[2 + 2 * i] = (uint8_t)(s_icon_ids[i] >> 8);
    }
    bool due = is_recipient_locked(slot - 1) && (!s->bridge_acked || memcmp(s->bridge, p, sizeof(s->bridge)) != 0);
    pthread_mutex_unlock(&s_lock);
    return due;
}

/* Entry i for slot from the latest state. Clears the pending flag: a change from here on sets it
 * again. */
static bool build_state(uint8_t slot, int i, uint8_t *p) {
    pthread_mutex_lock(&s_lock);
    ha_slot_t *s = &s_slot[slot - 1];
    ha_state_t st = s_states[i];
    bool due = s->pending[i] && st.id[0] && is_recipient_locked(slot - 1) && slot_has_locked(slot - 1, st.id);
    s->pending[i] = false;
    pthread_mutex_unlock(&s_lock);
    if (!due) return false;
    memset(p, 0, 25);
    memcpy(p, st.id, strnlen(st.id, 4));
    p[4] = st.available;
    p[5] = st.power;
    put16(&p[6], st.level);
    put16(&p[8], st.volume);
    p[10] = st.muted;
    put_page_values(slot, &st, p);
    put16(&p[12], st.color_temp);
    put16(&p[14], st.hue);
    uint16_t kelvin[2]; /* also while it shows a colour: a drag on the white shows its kelvin */
    rf_ha_white_range(st.id, kelvin);
    put16(&p[16], kelvin[0]);
    put16(&p[18], kelvin[1]);
    put16(&p[22], (uint16_t)st.temperature);
    pthread_mutex_lock(&s_lock);
    due = !s->acked[i] || memcmp(s->last[i], &p[4], sizeof(s->last[i])) != 0;
    pthread_mutex_unlock(&s_lock);
    return due;
}

/* Sends the bridge's frame (i < 0) or entry i's state, built again for each try: a newer state
 * replaces the older one, under a new sequence number so a late ACK of the older does not count */
static send_result_t send_frame(uint8_t slot, int i, bool from_push) {
    ha_slot_t *s = &s_slot[slot - 1];
    uint8_t p[25], sent[25];
    rf_frame_t f;
    pthread_mutex_lock(&s_lock);
    unsigned heard = s->heard;
    int tries = s->asleep ? 1 : SEND_TRIES; /* one is enough to find a sleeper awake */
    pthread_mutex_unlock(&s_lock);
    for (int attempt = 0; attempt < tries; attempt++) {
        if (i >= 0 && attempt) { /* not ACKed yet, also when nothing changed since */
            pthread_mutex_lock(&s_lock);
            s->pending[i] = true;
            pthread_mutex_unlock(&s_lock);
        }
        if (radio_taken(from_push)) return WAIT;
        if (!(i < 0 ? build_bridge(slot, p) : build_state(slot, i, p))) return NOT_DUE;
        if (!attempt || memcmp(p, sent, sizeof(p)) != 0) {
            rf_build_frame(&f, slot, i < 0 ? RF_MSG_HA_BRIDGE : RF_MSG_HA_STATE, ++g_tx_seq, RF_FLAG_ACK_REQ, p,
                           sizeof(p));
            memcpy(sent, p, sizeof(sent));
        }
        /* Until its ACK it is not known what the remote shows: also a change back to what it
         * ACKed last must go again */
        pthread_mutex_lock(&s_lock);
        if (i < 0) s->bridge_acked = false;
        else s->acked[i] = false;
        unsigned gen = s->gen;
        pthread_mutex_unlock(&s_lock);
        if (rf_send_frame_acked(&f, 300) != 0) continue;
        pthread_mutex_lock(&s_lock);
        if (s->asleep) {
            s->asleep = false;
            if (s->icon_tries > 0) s->try_now = true;
        }
        if (gen != s->gen) { /* it started again meanwhile: all of it is due */
            s->try_now = true;
        } else if (i < 0) {
            s->bridge_acked = true;
            memcpy(s->bridge, p, sizeof(s->bridge));
        } else {
            s->acked[i] = true;
            memcpy(s->last[i], &p[4], sizeof(s->last[i]));
        }
        pthread_mutex_unlock(&s_lock);
        return SENT;
    }
    pthread_mutex_lock(&s_lock);
    if (i >= 0) s->pending[i] = true;
    if (heard == s->heard) s->asleep = true;
    else s->try_now = true; /* it woke up meanwhile */
    pthread_mutex_unlock(&s_lock);
    printf("[-] HA: no ACK for RF_MSG_HA_%s from slot %d\n", i < 0 ? "BRIDGE" : "STATE", slot);
    return NO_ACK;
}

/* The custom images of the chosen icons, before the frame that names them. SENT also when none is
 * due, NO_ACK when one did not arrive, WAIT when the radio went to a push or a remote update. */
static send_result_t sync_icons(uint8_t slot, bool from_push, const uint16_t *synced, int synced_count) {
    char names[RF_HA_ICON_COUNT][64];
    uint16_t ids[RF_HA_ICON_COUNT];
    pthread_mutex_lock(&s_lock);
    ha_slot_t *s = &s_slot[slot - 1];
    bool due = s->icon_tries > 0 && !s->asleep;
    unsigned gen = s_icons_gen;
    memcpy(names, s_icon_names, sizeof(names));
    memcpy(ids, s_icon_ids, sizeof(ids));
    pthread_mutex_unlock(&s_lock);
    if (!due) return SENT;
    bool all = true;
    for (int i = 0; i < RF_HA_ICON_COUNT; i++) {
        if (ids[i] < CUSTOM_ICON_BASE_ID) continue; /* none, or a stock image every remote has */
        bool already = false;
        for (int k = 0; k < synced_count && !already; k++) already = synced[k] == ids[i];
        for (int k = 0; k < i && !already; k++) already = ids[k] == ids[i];
        if (already) continue;
        if (radio_taken(from_push)) return WAIT; /* all of them again then; the remote keeps what it has */
        if (custom_icon_registry_sync_remote(slot, ids[i], names[i]) != 0) all = false;
    }
    pthread_mutex_lock(&s_lock);
    if (gen != s_icons_gen) s->try_now = true; /* others were chosen meanwhile: they are due */
    else if (all) s->icon_tries = 0;
    else s->bridge_acked = false; /* sent next: its ACK tells whether the remote was awake */
    pthread_mutex_unlock(&s_lock);
    return all ? SENT : NO_ACK;
}

/* Everything due for the slot: the bridge first, then the devices. Stops at the first frame it
 * does not ACK (asleep): the rest goes when it is next heard. */
static void send_slot(uint8_t slot, bool from_push, const uint16_t *synced, int synced_count) {
    ha_slot_t *s = &s_slot[slot - 1];
    pthread_mutex_lock(&s_send_lock);
    pthread_mutex_lock(&s_lock);
    bool go = ready_locked() && is_recipient_locked(slot - 1);
    bool wait = !ready_locked(); /* sent once everything is read */
    if (from_push) s->asleep = false;
    if (!wait) s->try_now = false;
    pthread_mutex_unlock(&s_lock);
    send_result_t r = NOT_DUE;
    if (go && radio_taken(from_push)) r = WAIT;
    if (go && r != WAIT) {
        send_result_t icons = sync_icons(slot, from_push, synced, synced_count);
        r = icons == WAIT ? WAIT : send_frame(slot, -1, from_push);
        if (icons == NO_ACK && r == SENT) { /* awake, so this round counts; one in its sleep does not */
            pthread_mutex_lock(&s_lock);
            if (s->icon_tries > 0) s->icon_tries--;
            pthread_mutex_unlock(&s_lock);
        }
        for (int i = 0; i < STATES_MAX && r != NO_ACK && r != WAIT; i++) r = send_frame(slot, i, from_push);
    }
    if (r == WAIT) {
        pthread_mutex_lock(&s_lock);
        s->try_now = true;
        pthread_mutex_unlock(&s_lock);
    }
    pthread_mutex_unlock(&s_send_lock);
}

static void *sender_worker(void *arg) {
    (void)arg;
    for (;;) {
        if (read_missing()) {
            /* the awake ones first: a sleeper answers nothing and would only make them wait */
            for (int k = 0; k < 2 * MAX_PAIRED_REMOTES; k++) {
                int i = k % MAX_PAIRED_REMOTES;
                pthread_mutex_lock(&s_lock);
                bool go = s_slot[i].try_now && (k >= MAX_PAIRED_REMOTES || !s_slot[i].asleep);
                pthread_mutex_unlock(&s_lock);
                if (go) send_slot((uint8_t)(i + 1), false, NULL, 0);
            }
        }
        pthread_mutex_lock(&s_lock);
        bool again = s_sender_again;
        s_sender_again = false;
        if (!again) s_sender_running = false;
        pthread_mutex_unlock(&s_lock);
        if (!again) return NULL;
    }
}

/* The callers are the RF API thread (hub_daemon waits for its answer), the RF receive thread
 * (which alone gets the ACKs) and the main loop: the frames go from a thread of their own */
static void sender_start(void) {
    pthread_mutex_lock(&s_lock);
    bool start = !s_sender_running;
    if (start) s_sender_running = true;
    else s_sender_again = true;
    pthread_mutex_unlock(&s_lock);
    if (!start) return;
    pthread_t th;
    if (rf_create_thread(&th, 64 * 1024, sender_worker, NULL) == 0) {
        pthread_detach(th);
    } else { /* rf_ha_tick() tries again */
        pthread_mutex_lock(&s_lock);
        s_sender_running = false;
        pthread_mutex_unlock(&s_lock);
    }
}

/* ---- what changed ---- */

void rf_ha_start(void) {
    pthread_mutex_lock(&s_lock);
    for (int i = 0; i < MAX_PAIRED_REMOTES; i++) {
        forget_acks_locked(&s_slot[i]);
        /* an image chosen while the remote slept may not have reached it */
        s_slot[i].icon_tries = slot_has_pages(i) ? ICON_TRIES : 0;
        s_slot[i].try_now = true;
    }
    pthread_mutex_unlock(&s_lock);
    sender_start();
}

void rf_ha_tick(void) {
    struct stat st;
    bool have = stat(DEVICES_FILE, &st) == 0;
    pthread_mutex_lock(&s_lock);
    if (have && (st.st_ino != s_devices_st.st_ino || st.st_mtime != s_devices_st.st_mtime ||
                 st.st_size != s_devices_st.st_size)) {
        /* a page may have changed: the index of its device's input or mode and the level of a range
         * go to none, or come back; or the range of a white. Only a frame that differs from the last
         * one goes out. */
        s_devices_st = st;
        for (int i = 0; i < STATES_MAX; i++)
            if (s_states[i].id[0]) state_changed_locked(i);
    }
    bool due = false;
    if (!ready_locked()) due = get_monotonic_ms() >= s_next_read_ms;
    else for (int i = 0; i < MAX_PAIRED_REMOTES; i++) due = due || s_slot[i].try_now;
    pthread_mutex_unlock(&s_lock);
    if (due && !radio_taken(false)) sender_start();
}

int rf_ha_bridge_set(int connected) {
    connected = connected ? 1 : 0;
    pthread_mutex_lock(&s_lock);
    int changed = s_bridge != connected;
    s_bridge = connected;
    for (int i = 0; changed && i < MAX_PAIRED_REMOTES; i++) s_slot[i].try_now = true;
    pthread_mutex_unlock(&s_lock);
    if (changed) sender_start();
    return changed;
}

int rf_ha_states_set(const cJSON *devices, const cJSON *all) {
    if (!cJSON_IsArray(devices)) return -1;
    int changed = 0;
    const cJSON *it = NULL;
    pthread_mutex_lock(&s_lock);
    for (int i = 0; i < STATES_MAX && cJSON_IsArray(all); i++) {
        if (!s_states[i].id[0]) continue;
        bool named = false;
        cJSON_ArrayForEach(it, all) named = named || (cJSON_IsString(it) && strcmp(it->valuestring, s_states[i].id) == 0);
        if (!named) {
            drop_state_locked(i);
            changed++;
        }
    }
    cJSON_ArrayForEach(it, devices) changed += apply_state_locked(it, false);
    pthread_mutex_unlock(&s_lock);
    if (changed) sender_start();
    return changed;
}

void rf_ha_icons_changed(void) {
    pthread_mutex_lock(&s_lock);
    s_icons_read = false;
    s_icons_gen++;
    s_next_read_ms = 0;
    for (int i = 0; i < MAX_PAIRED_REMOTES; i++) {
        s_slot[i].icon_tries = ICON_TRIES;
        s_slot[i].try_now = true;
    }
    pthread_mutex_unlock(&s_lock);
    sender_start();
}

void rf_ha_heard(uint8_t slot) {
    if (slot < 1 || slot > MAX_PAIRED_REMOTES) return;
    pthread_mutex_lock(&s_lock);
    ha_slot_t *s = &s_slot[slot - 1];
    s->asleep = false;
    s->heard++;
    bool due = is_recipient_locked(slot - 1) && (!s->bridge_acked || s->icon_tries > 0);
    for (int i = 0; i < STATES_MAX && !due && is_recipient_locked(slot - 1); i++)
        due = s->pending[i] && s_states[i].id[0] && slot_has_locked(slot - 1, s_states[i].id);
    if (due) s->try_now = true;
    pthread_mutex_unlock(&s_lock);
    if (due) sender_start();
}

void rf_ha_slot_started(uint8_t slot, int same_config) {
    if (slot < 1 || slot > MAX_PAIRED_REMOTES) return;
    pthread_mutex_lock(&s_lock);
    ha_slot_t *s = &s_slot[slot - 1];
    s->hold = !same_config;
    s->asleep = false;
    forget_acks_locked(s);
    s->try_now = true;
    pthread_mutex_unlock(&s_lock);
    if (same_config) sender_start();
}

void rf_ha_states_lost(uint8_t slot) {
    if (slot < 1 || slot > MAX_PAIRED_REMOTES) return;
    pthread_mutex_lock(&s_lock);
    forget_acks_locked(&s_slot[slot - 1]);
    pthread_mutex_unlock(&s_lock);
}

void rf_ha_after_push(uint8_t slot, const uint16_t *synced, int synced_count) {
    if (slot < 1 || slot > MAX_PAIRED_REMOTES) return;
    pthread_mutex_lock(&s_lock);
    ha_slot_t *s = &s_slot[slot - 1];
    s->pushed = slot_has_pages(slot - 1);
    s->hold = false;
    forget_acks_locked(s); /* the remote emptied its tables */
    s->icon_tries = s->pushed ? ICON_TRIES : 0;
    s->try_now = true;
    bool pushed = s->pushed;
    pthread_mutex_unlock(&s_lock);
    if (!pushed) return;
    read_missing(); /* when it fails, rf_ha_tick() sends them after the next read */
    send_slot(slot, true, synced, synced_count);
}

/* ---- RF_MSG_HA_VALUE ---- */

uint8_t rf_ha_value(uint8_t slot, const uint8_t *payload) {
    char dev_id[5] = {0};
    char prefix[18] = {0};
    memcpy(dev_id, payload, 4);
    int cmd_idx = payload[4];
    uint8_t kind = payload[5];
    unsigned value = (unsigned)payload[6] | ((unsigned)payload[7] << 8);
    memcpy(prefix, &payload[8], 17);

    char cmd_name[64] = {0}, cmd_id[32] = {0}, value_txt[RF_VALUE_MAX] = {0};
    uint8_t status = RF_HA_VALUE_NO_COMMAND;
    rf_ha_page_t pg;
    if ((kind == RF_HA_KIND_SLIDER || kind == RF_HA_KIND_SELECT) && rf_ha_page_open(slot, dev_id, &pg)) {
        /* the command at the index, on the page the remote holds and with the label it shows: no
           other command with that label, two sliders may share its first bytes */
        rf_ha_entry_t e;
        bool hit = false;
        while (pg.current && !hit && rf_ha_page_next(&pg.it, &e)) hit = pg.it.idx == cmd_idx;
        const cJSON *jn = hit ? cJSON_GetObjectItemCaseSensitive(e.cmd, "name") : NULL;
        const cJSON *jc = hit ? cJSON_GetObjectItemCaseSensitive(e.cmd, "id") : NULL;
        if (hit && e.label && strncmp(e.label, prefix, 17) == 0 && e.kind == kind && cJSON_IsString(jn) &&
            jn->valuestring[0]) {
            snprintf(cmd_name, sizeof(cmd_name), "%s", jn->valuestring);
            if (cJSON_IsString(jc)) snprintf(cmd_id, sizeof(cmd_id), "%s", jc->valuestring);
            status = RF_HA_VALUE_OUT_OF_RANGE;
            if (kind == RF_HA_KIND_SLIDER && value <= RF_HA_SLIDER_SCALE) {
                /* docs/API.md 12.4: a slider's value is a number from 0 to 1 */
                snprintf(value_txt, sizeof(value_txt), "%g", value / (double)RF_HA_SLIDER_SCALE);
                status = RF_HA_VALUE_SENT;
            } else if (kind == RF_HA_KIND_SELECT && value < RF_HA_OPTIONS_MAX) {
                const cJSON *opt = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(e.cmd, "options"), (int)value);
                char *txt = cJSON_IsString(opt) ? cJSON_PrintUnformatted(opt) : NULL;
                if (txt && strlen(txt) < sizeof(value_txt)) {
                    snprintf(value_txt, sizeof(value_txt), "%s", txt);
                    status = RF_HA_VALUE_SENT;
                }
                cJSON_free(txt);
            }
        }
        rf_ha_page_close();
    }

    if (status == RF_HA_VALUE_SENT && rf_ha_bridge_state() != 1) {
        status = RF_HA_VALUE_NO_BRIDGE;
        if (rf_ha_bridge_state() < 0) sender_start(); /* read for the next frame */
        else rf_ha_heard(slot); /* it missed that the bridge went away */
    }
    if (status != RF_HA_VALUE_SENT) {
        printf("[-] HA value refused (status %u): slot=%d dev=%s idx=%d kind=%u value=%u\n", status, slot, dev_id,
               cmd_idx, kind, value);
        return status;
    }
    RF_LOG(LOG_LEVEL_DEV, "[*] HA value: slot=%d dev=%s cmd=%s value=%s\n", slot, dev_id, cmd_name, value_txt);
    enqueue_remote_device_cmd_slot(slot, dev_id, cmd_name, cmd_id[0] ? cmd_id : NULL, NULL, NULL, value_txt);
    return RF_HA_VALUE_SENT;
}
