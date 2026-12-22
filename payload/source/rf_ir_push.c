/* Infrared from a screen remote's own emitter, hub_rf's side: rf_ir_push.h. */
#define _GNU_SOURCE
#include "rf_ir_push.h"
#include "rf_state.h"
#include "rf_spi.h"
#include "rf_keymap.h"
#include "rf_proto.h"
#include "ir_tables.h"
#include "ir_remote_config.h"
#include "cmd_class.h"
#include "hw_action.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

/* ---- the codes: every IR command bound to "RF remote" ---- */

typedef struct {
    char dev[64];
    char cmd[64];
    char cmd_id[32];
    char *keycode;
    uint8_t pmr;     /* pressMinRepeats, IR_RPMR_UNSET */
    uint8_t repeats; /* the code header's N */
    uint8_t flags;   /* IR_RCODE_* */
} ir_code_ref_t;

static pthread_mutex_t s_codes_lock = PTHREAD_MUTEX_INITIALIZER;
static ir_code_ref_t *s_codes;
static int s_code_count;

/* What a slot holds: the IR config version it took (-1: none yet, or another one) */
static int s_slot_cfg_ver[MAX_PAIRED_REMOTES];
static uint32_t s_slot_cfg_crc[MAX_PAIRED_REMOTES];
static int s_slot_cfg_init;
static volatile uint8_t s_activity_slot; /* the remote that asked for the running activity */

static void slot_state_init(void) {
    if (s_slot_cfg_init) return;
    for (int i = 0; i < MAX_PAIRED_REMOTES; i++) s_slot_cfg_ver[i] = -1;
    s_slot_cfg_init = 1;
}

static const char *jstr(const cJSON *o, const char *name) {
    const cJSON *j = cJSON_GetObjectItemCaseSensitive(o, name);
    return cJSON_IsString(j) && j->valuestring ? j->valuestring : "";
}

static void jid(const cJSON *o, const char *name, char *out, size_t len) {
    const cJSON *j = cJSON_GetObjectItemCaseSensitive(o, name);
    if (cJSON_IsString(j) && j->valuestring) snprintf(out, len, "%s", j->valuestring);
    else if (cJSON_IsNumber(j)) snprintf(out, len, "%ld", (long)j->valuedouble);
    else if (len) out[0] = '\0';
}

/* A code the remote can send: a G: keycode of an IR protocol, a Pronto code or a Harmony raw
 * (learned) string; not MQTT, HID, a plugin's or a script */
static int code_is_ir(const char *c) {
    if (!c || !c[0]) return 0;
    if (strncmp(c, "G:", 2) == 0) {
        return strncasecmp(c, "G:MQTT", 6) != 0 && strncasecmp(c, "G:HID", 5) != 0 && strncasecmp(c, "G:PLUGIN", 8) != 0;
    }
    if ((c[0] == 'F' || c[0] == 'f') && c[1]) {
        size_t n = 1;
        while (c[n] && strchr("0123456789abcdefABCDEF", c[n])) n++;
        return n > 1 && (c[n] == 'P' || c[n] == 'p');
    }
    /* Pronto: "0000 006d ..." */
    return strlen(c) >= 20 && (strncmp(c, "0000 ", 5) == 0 || strncmp(c, "0100 ", 5) == 0);
}

/* A device whose commands go out as infrared: not a plugin, network, MQTT or Home Assistant one */
static int device_sends_ir(const cJSON *dev) {
    const char *type = jstr(dev, "type");
    if (jstr(dev, "plugin")[0] || strncasecmp(type, "plugin:", 7) == 0) return 0;
    if (jstr(dev, "mqttTopic")[0]) return 0;
    if (strcasecmp(type, "http") == 0 || strcasecmp(type, "tcp") == 0 || strcasecmp(type, "homeassistant") == 0)
        return 0;
    return 1;
}

static int effective_ports(const cJSON *dev, const cJSON *cmd) {
    const cJSON *jp = cJSON_GetObjectItemCaseSensitive(cmd, "port");
    if (cJSON_IsNumber(jp) && jp->valuedouble >= 1 && jp->valuedouble <= IR_PORT_VALID) return (int)jp->valuedouble;
    const cJSON *jc = cJSON_GetObjectItemCaseSensitive(dev, "controlPort");
    if (cJSON_IsNumber(jc) && jc->valuedouble >= 0 && jc->valuedouble <= IR_PORT_VALID) return (int)jc->valuedouble;
    return IR_PORT_ALL;
}

static void codes_free_locked(void) {
    for (int i = 0; i < s_code_count; i++) free(s_codes[i].keycode);
    free(s_codes);
    s_codes = NULL;
    s_code_count = 0;
}

/* s_codes from the devices; the same list for every slot */
static void codes_rebuild_locked(void) {
    codes_free_locked();
    rf_devices_cache_lock();
    cJSON *root = rf_get_devices_cache();
    cJSON *devs = cJSON_IsArray(root) ? root : cJSON_GetObjectItemCaseSensitive(root, "devices");
    int cap = 0;
    cJSON *dev = NULL;
    cJSON_ArrayForEach(dev, devs) {
        if (!cJSON_IsObject(dev) || !device_sends_ir(dev)) continue;
        char dev_id[64];
        jid(dev, "id", dev_id, sizeof(dev_id));
        if (!dev_id[0]) continue;
        const cJSON *jpmr = cJSON_GetObjectItemCaseSensitive(dev, "pressMinRepeats");
        uint8_t pmr = (cJSON_IsNumber(jpmr) && jpmr->valuedouble >= 0 && jpmr->valuedouble <= 20)
                      ? (uint8_t)jpmr->valuedouble : IR_RPMR_UNSET;
        int per_hold = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(dev, "repeatPerHold"));
        const cJSON *transports = cJSON_GetObjectItemCaseSensitive(dev, "transports");
        cJSON *cmd = NULL;
        cJSON_ArrayForEach(cmd, cJSON_GetObjectItemCaseSensitive(dev, "commands")) {
            if (!cJSON_IsObject(cmd)) continue;
            if (!(effective_ports(dev, cmd) & IR_PORT_REMOTE)) continue;
            /* a combined device: only its infrared commands */
            const char *tr = jstr(cmd, "transport");
            if (cJSON_IsArray(transports) && tr[0] && strcasecmp(tr, "ir") != 0) continue;
            if (cJSON_GetObjectItemCaseSensitive(cmd, "steps")) continue; /* a macro */
            const char *kc = jstr(cmd, "keyCode");
            if (!kc[0]) kc = jstr(cmd, "raw");
            if (!code_is_ir(kc) || strlen(kc) > IR_RCFG_CODE_MAX) continue;
            if (s_code_count >= IR_RCFG_MAX_CODES) break;
            if (s_code_count == cap) {
                int ncap = cap ? cap * 2 : 64;
                ir_code_ref_t *n = realloc(s_codes, (size_t)ncap * sizeof(*n));
                if (!n) break;
                s_codes = n;
                cap = ncap;
            }
            ir_code_ref_t *r = &s_codes[s_code_count];
            memset(r, 0, sizeof(*r));
            snprintf(r->dev, sizeof(r->dev), "%s", dev_id);
            snprintf(r->cmd, sizeof(r->cmd), "%s", jstr(cmd, "name"));
            jid(cmd, "id", r->cmd_id, sizeof(r->cmd_id));
            r->keycode = strdup(kc);
            if (!r->keycode) break;
            r->pmr = pmr;
            const cJSON *jrep = cJSON_GetObjectItemCaseSensitive(cmd, "repeats");
            r->repeats = (cJSON_IsNumber(jrep) && jrep->valuedouble >= 1 && jrep->valuedouble <= 20)
                         ? (uint8_t)jrep->valuedouble : 3;
            r->flags = (uint8_t)((hw_command_is_repeatable(dev, cmd) ? 0 : IR_RCODE_FIRE_ONCE) |
                                 (per_hold ? IR_RCODE_PER_HOLD : 0));
            s_code_count++;
        }
    }
    rf_devices_cache_unlock();
}

/* The index of a command in s_codes: by its id, else by its name; -1 when it is none of them */
static int code_find_locked(const char *dev, const char *cmd, const char *cmd_id) {
    if (!dev || !dev[0]) return -1;
    if (cmd_id && cmd_id[0]) {
        for (int i = 0; i < s_code_count; i++)
            if (strcmp(s_codes[i].dev, dev) == 0 && strcmp(s_codes[i].cmd_id, cmd_id) == 0) return i;
    }
    if (cmd && cmd[0]) {
        for (int i = 0; i < s_code_count; i++)
            if (strcmp(s_codes[i].dev, dev) == 0 && strcmp(s_codes[i].cmd, cmd) == 0) return i;
    }
    return -1;
}

/* ---- the config blob ---- */

typedef struct {
    uint8_t *buf;
    size_t len, cap;
    int oom;
} bbuf_t;

static void bb_put(bbuf_t *b, const void *p, size_t n) {
    if (b->oom) return;
    if (b->len + n > b->cap) {
        size_t cap = b->cap ? b->cap * 2 : 4096;
        while (cap < b->len + n) cap *= 2;
        uint8_t *nb = realloc(b->buf, cap);
        if (!nb) {
            b->oom = 1;
            return;
        }
        b->buf = nb;
        b->cap = cap;
    }
    memcpy(b->buf + b->len, p, n);
    b->len += n;
}

static void bb_u8(bbuf_t *b, uint8_t v) {
    bb_put(b, &v, 1);
}

static void bb_u16(bbuf_t *b, uint16_t v) {
    uint8_t p[2] = { (uint8_t)v, (uint8_t)(v >> 8) };
    bb_put(b, p, 2);
}

static void bb_str8(bbuf_t *b, const char *s) {
    size_t n = strlen(s);
    if (n > IR_RCFG_ID_MAX) n = IR_RCFG_ID_MAX;
    bb_u8(b, (uint8_t)n);
    bb_put(b, s, n);
}

typedef struct {
    uint8_t kind, ctx;
    uint16_t key, code;
} bind_t;

typedef struct {
    char ids[IR_RCFG_MAX_CTX][IR_RCFG_ID_MAX + 1];
    uint8_t types[IR_RCFG_MAX_CTX];
    int count;
    bind_t *binds;
    int bind_count, bind_cap;
} binds_t;

static int ctx_index(binds_t *b, uint8_t type, const char *id) {
    for (int i = 0; i < b->count; i++)
        if (b->types[i] == type && strcmp(b->ids[i], id) == 0) return i;
    if (b->count >= IR_RCFG_MAX_CTX) return -1;
    snprintf(b->ids[b->count], sizeof(b->ids[0]), "%s", id);
    b->types[b->count] = type;
    return b->count++;
}

static void bind_add(binds_t *b, uint8_t kind, int ctx, uint16_t key, int code) {
    if (ctx < 0 || code < 0 || b->bind_count >= IR_RCFG_MAX_BINDS) return;
    for (int i = 0; i < b->bind_count; i++) {
        bind_t *x = &b->binds[i];
        if (x->kind == kind && x->ctx == ctx && x->key == key) return; /* the first one counts */
    }
    if (b->bind_count == b->bind_cap) {
        int cap = b->bind_cap ? b->bind_cap * 2 : 128;
        bind_t *n = realloc(b->binds, (size_t)cap * sizeof(*n));
        if (!n) return;
        b->binds = n;
        b->bind_cap = cap;
    }
    b->binds[b->bind_count++] = (bind_t){ kind, (uint8_t)ctx, key, (uint16_t)code };
}

/* A binding the remote may send by itself: one device command, no value, no plugin, no other
 * transport than infrared, no long or double press, no action of its own */
static int plain_command(const cJSON *item) {
    const char *a = jstr(item, "action");
    if (!a[0]) a = jstr(item, "type");
    if (a[0] && strcmp(a, "device_cmd") != 0 && strcmp(a, "command") != 0) return 0;
    if (cJSON_GetObjectItemCaseSensitive(item, "longPress") || cJSON_GetObjectItemCaseSensitive(item, "doublePress"))
        return 0;
    if (cJSON_GetObjectItemCaseSensitive(item, "value") || jstr(item, "plugin")[0]) return 0;
    const char *tr = jstr(item, "transport");
    return !tr[0] || strcasecmp(tr, "ir") == 0;
}

static int item_code_locked(const cJSON *item, const char *dev_fallback) {
    if (!plain_command(item)) return -1;
    const char *dev = jstr(item, "deviceId");
    if (!dev[0]) dev = jstr(item, "targetDevice");
    if (!dev[0] && dev_fallback) dev = dev_fallback;
    return code_find_locked(dev, jstr(item, "command"), jstr(item, "commandId"));
}

/* The hard key codes that name button (map_button_code(): several codes can share a name) */
static int key_codes_for(const char *button, uint16_t *out, int max) {
    int n = 0;
    for (unsigned k = 1; k < 0x1000 && n < max; k++) {
        const char *name = map_button_code((uint8_t)(k >> 8), (uint8_t)k);
        if (name && strcmp(name, button) == 0) out[n++] = (uint16_t)k;
    }
    return n;
}

static int name_in(const char *name, char (*names)[64], int count) {
    for (int i = 0; i < count; i++)
        if (strcmp(names[i], name) == 0) return 1;
    return 0;
}

#define MAX_LAYER_KEYS 128

/* The bindings of slot: hard keys of every activity (no layer on), the activities' screen
 * buttons and favorites, the device pages. s_codes_lock held. */
static void binds_build_locked(uint8_t slot, binds_t *b) {
    /* keys any layer binds: a layer may be on, so the Hub decides those */
    static char layer_keys[MAX_LAYER_KEYS][64];
    int nlayer = 0;
    char acts[RF_MAX_ACTIVITIES + 1][32];
    int nacts = 0;
    snprintf(acts[nacts++], sizeof(acts[0]), "-1");
    cJSON *aroot = rf_get_activities_cache();
    cJSON *alist = cJSON_IsArray(aroot) ? aroot : cJSON_GetObjectItemCaseSensitive(aroot, "activities");
    cJSON *a = NULL;
    cJSON_ArrayForEach(a, alist) {
        if (nacts > RF_MAX_ACTIVITIES) break;
        jid(a, "id", acts[nacts], sizeof(acts[0]));
        if (acts[nacts][0] && strcmp(acts[nacts], "-1") != 0) nacts++;
    }

    pthread_mutex_lock(&g_map_lock);
    cJSON *map = get_remote_map_unlocked(slot);
    cJSON *layers = map ? cJSON_GetObjectItemCaseSensitive(map, "layers") : NULL;
    cJSON *lobj = NULL;
    cJSON_ArrayForEach(lobj, layers) {
        cJSON *k = NULL;
        cJSON_ArrayForEach(k, lobj) {
            if (k->string && nlayer < MAX_LAYER_KEYS && !name_in(k->string, layer_keys, nlayer))
                snprintf(layer_keys[nlayer++], sizeof(layer_keys[0]), "%s", k->string);
        }
    }
    /* screen buttons and favorites */
    cJSON *mact = map ? cJSON_GetObjectItemCaseSensitive(map, "activities") : NULL;
    for (int i = 0; i < nacts; i++) {
        cJSON *aobj = cJSON_IsObject(mact) ? cJSON_GetObjectItemCaseSensitive(mact, acts[i]) : NULL;
        if (!cJSON_IsObject(aobj)) continue;
        static const char *const lists[2] = { "screen_buttons", "favorites" };
        for (int l = 0; l < 2; l++) {
            cJSON *arr = cJSON_GetObjectItemCaseSensitive(aobj, lists[l]);
            int idx = 0;
            cJSON *item = NULL;
            cJSON_ArrayForEach(item, arr) {
                int code = cJSON_IsObject(item) ? item_code_locked(item, NULL) : -1;
                if (code >= 0 && idx < 256)
                    bind_add(b, l ? IR_RBIND_FAVORITE : IR_RBIND_SCREEN, ctx_index(b, IR_RCTX_ACTIVITY, acts[i]),
                             (uint16_t)idx, code);
                idx++;
            }
        }
    }
    /* device pages: the map's screen buttons of the device, else its commands in order
     * (enqueue_browsed_device_cmd() in rf_main.c) */
    cJSON *mdevs = map ? cJSON_GetObjectItemCaseSensitive(map, "devices") : NULL;
    rf_devices_cache_lock();
    cJSON *droot = rf_get_devices_cache();
    cJSON *devs = cJSON_IsArray(droot) ? droot : cJSON_GetObjectItemCaseSensitive(droot, "devices");
    cJSON *dev = NULL;
    cJSON_ArrayForEach(dev, devs) {
        char dev_id[64];
        jid(dev, "id", dev_id, sizeof(dev_id));
        if (!dev_id[0]) continue;
        cJSON *dobj = cJSON_IsObject(mdevs) ? cJSON_GetObjectItemCaseSensitive(mdevs, dev_id) : NULL;
        cJSON *sb = cJSON_IsObject(dobj) ? cJSON_GetObjectItemCaseSensitive(dobj, "screen_buttons") : NULL;
        int idx = 0;
        cJSON *item = NULL;
        if (cJSON_IsArray(sb)) {
            cJSON_ArrayForEach(item, sb) {
                int code = cJSON_IsObject(item) ? item_code_locked(item, dev_id) : -1;
                if (code >= 0 && idx < 256) bind_add(b, IR_RBIND_DEVCMD, ctx_index(b, IR_RCTX_DEVICE, dev_id), (uint16_t)idx, code);
                idx++;
            }
        } else {
            cJSON_ArrayForEach(item, cJSON_GetObjectItemCaseSensitive(dev, "commands")) {
                char cid[32];
                jid(item, "id", cid, sizeof(cid));
                int code = code_find_locked(dev_id, jstr(item, "name"), cid);
                if (code >= 0 && idx < 256) bind_add(b, IR_RBIND_DEVCMD, ctx_index(b, IR_RCTX_DEVICE, dev_id), (uint16_t)idx, code);
                idx++;
            }
        }
    }
    rf_devices_cache_unlock();
    pthread_mutex_unlock(&g_map_lock);

    /* hard keys, as the Hub's own lookup resolves them with no layer on */
    for (int i = 0; i < nacts; i++) {
        cJSON *keys = rf_keymap_bindings_no_layer(slot, acts[i]);
        cJSON *bl = keys ? cJSON_GetObjectItemCaseSensitive(keys, "bindings") : NULL;
        cJSON *d = NULL;
        cJSON_ArrayForEach(d, bl) {
            if (!d->string || name_in(d->string, layer_keys, nlayer)) continue;
            if (strcmp(jstr(d, "kind"), "command") != 0 || !plain_command(d)) continue;
            int code = code_find_locked(jstr(d, "deviceId"), jstr(d, "command"), jstr(d, "commandId"));
            if (code < 0) continue;
            uint16_t kc[8];
            int nk = key_codes_for(d->string, kc, 8);
            int ctx = ctx_index(b, IR_RCTX_ACTIVITY, acts[i]);
            for (int k = 0; k < nk; k++) bind_add(b, IR_RBIND_KEY, ctx, kc[k], code);
        }
        cJSON_Delete(keys);
    }
}

int rf_ir_build_config(uint8_t slot, uint8_t cfg_ver, uint8_t **out, size_t *out_len) {
    if (!out || !out_len) return -1;
    pthread_mutex_lock(&s_codes_lock);
    codes_rebuild_locked();
    binds_t *b = calloc(1, sizeof(*b));
    if (!b) {
        pthread_mutex_unlock(&s_codes_lock);
        return -1;
    }
    if (s_code_count) binds_build_locked(slot, b);

    /* the devices the codes name */
    char (*devs)[64] = calloc((size_t)(s_code_count ? s_code_count : 1), 64);
    uint16_t *dev_of = calloc((size_t)(s_code_count ? s_code_count : 1), sizeof(uint16_t));
    int ndev = 0;
    for (int i = 0; devs && dev_of && i < s_code_count; i++) {
        int d = 0;
        while (d < ndev && strcmp(devs[d], s_codes[i].dev) != 0) d++;
        if (d == ndev) snprintf(devs[ndev++], 64, "%s", s_codes[i].dev);
        dev_of[i] = (uint16_t)d;
    }
    bbuf_t bb = { 0 };
    if (!devs || !dev_of) bb.oom = 1;
    bb_u8(&bb, IR_RCFG_FORMAT);
    bb_u8(&bb, cfg_ver);
    bb_u16(&bb, (uint16_t)ndev);
    bb_u16(&bb, (uint16_t)s_code_count);
    bb_u16(&bb, (uint16_t)b->count);
    bb_u16(&bb, (uint16_t)b->bind_count);
    for (int d = 0; d < ndev; d++) bb_str8(&bb, devs[d]);
    for (int i = 0; i < s_code_count; i++) {
        bb_u16(&bb, dev_of[i]);
        bb_u8(&bb, s_codes[i].pmr);
        bb_u8(&bb, s_codes[i].repeats);
        bb_u8(&bb, s_codes[i].flags);
        size_t kl = strlen(s_codes[i].keycode);
        bb_u16(&bb, (uint16_t)kl);
        bb_put(&bb, s_codes[i].keycode, kl);
    }
    for (int c = 0; c < b->count; c++) {
        bb_u8(&bb, b->types[c]);
        bb_str8(&bb, b->ids[c]);
    }
    for (int i = 0; i < b->bind_count; i++) {
        bb_u8(&bb, b->binds[i].kind);
        bb_u8(&bb, b->binds[i].ctx);
        bb_u16(&bb, b->binds[i].key);
        bb_u16(&bb, b->binds[i].code);
    }
    int codes = s_code_count, binds = b->bind_count;
    pthread_mutex_unlock(&s_codes_lock);
    free(devs);
    free(dev_of);
    free(b->binds);
    free(b);
    if (bb.oom) {
        free(bb.buf);
        return -1;
    }
    printf("[*] IR config for slot %u: %d code(s), %d binding(s), %zu bytes\n", (unsigned)slot, codes, binds, bb.len);
    *out = bb.buf;
    *out_len = bb.len;
    return 0;
}

/* ---- the protocol table ---- */

static pthread_mutex_t s_proto_lock = PTHREAD_MUTEX_INITIALIZER;
static uint8_t *s_proto_blob;
static size_t s_proto_len;

const uint8_t *rf_ir_protocols_blob(size_t *len) {
    pthread_mutex_lock(&s_proto_lock);
    if (!s_proto_blob && ir_tables_pack(ir_tables_builtin(), &s_proto_blob, &s_proto_len) != 0) {
        s_proto_blob = NULL;
        s_proto_len = 0;
    }
    pthread_mutex_unlock(&s_proto_lock);
    if (len) *len = s_proto_len;
    return s_proto_blob;
}

/* ---- blob transfer, Hub to remote ---- */

static void put32le(uint8_t *p, uint32_t v) {
    for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i));
}

static uint32_t get32le(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int send_acked_tries(rf_frame_t *f, int timeout_ms, int tries) {
    for (int i = 0; i < tries && g_running; i++) {
        if (rf_send_frame_acked(f, timeout_ms) == 0) return 0;
        usleep(20000);
    }
    return -1;
}

/* One blob to slot: 0 delivered (or the remote had it), 1 refused, -1 no answer */
static int blob_send(uint8_t slot, uint8_t kind, uint8_t format, uint8_t cfg_ver, const uint8_t *data, size_t len) {
    if (!data || !len || len > RF_BLOB_MAX_BYTES) return 1;
    uint32_t crc = rf_crc32(data, len);
    uint8_t p[25] = { 0 };
    p[0] = kind;
    p[1] = format;
    put32le(p + 2, (uint32_t)len);
    put32le(p + 6, crc);
    p[10] = cfg_ver;
    rf_frame_t f;
    rf_build_frame(&f, slot, RF_MSG_BLOB_START, ++g_tx_seq, RF_FLAG_ACK_REQ, p, 11);
    if (send_acked_tries(&f, 800, 3) != 0) {
        printf("[-] IR blob %u to slot %u: no answer to START\n", (unsigned)kind, (unsigned)slot);
        return -1;
    }
    if (g_ack_status == RF_BLOB_ST_HAVE) return 0;
    if (g_ack_status != RF_BLOB_ST_OK) {
        printf("[-] IR blob %u to slot %u refused (status 0x%02X)\n", (unsigned)kind, (unsigned)slot, g_ack_status);
        return 1;
    }
    uint64_t t0 = get_monotonic_ms();
    rf_set_power_mode(RF_PM_TRANSFER);
    size_t off = 0;
    unsigned n = 0;
    int rc = 0;
    while (off < len && g_running) {
        size_t k = len - off < RF_BLOB_CHUNK_BYTES ? len - off : RF_BLOB_CHUNK_BYTES;
        memset(p, 0, sizeof(p));
        p[0] = kind;
        p[1] = (uint8_t)off;
        p[2] = (uint8_t)(off >> 8);
        p[3] = (uint8_t)(off >> 16);
        p[4] = (uint8_t)k;
        memcpy(p + 5, data + off, k);
        int want_ack = off + k >= len || (++n % RF_BLOB_ACK_EVERY) == 0;
        rf_build_frame(&f, slot, RF_MSG_BLOB_CHUNK, ++g_tx_seq, want_ack ? RF_FLAG_ACK_REQ : 0, p, 5 + k);
        if (!want_ack) {
            rf_send_frame(&f);
            off += k;
            usleep(3000);
            continue;
        }
        if (send_acked_tries(&f, 600, 4) != 0 || g_ack_status != RF_BLOB_ST_OK) {
            printf("[-] IR blob %u to slot %u: no answer at byte %zu of %zu\n", (unsigned)kind, (unsigned)slot, off, len);
            rc = -1;
            break;
        }
        /* the remote's count of the bytes it has in order: a lost chunk before this one is sent again */
        size_t have = get32le(g_ack_payload + 2);
        off = have <= len ? have : off + k;
    }
    if (!is_ota_busy()) rf_set_power_mode(RF_PM_ACTIVE);
    if (rc != 0) return rc;
    memset(p, 0, sizeof(p));
    p[0] = kind;
    put32le(p + 1, crc);
    rf_build_frame(&f, slot, RF_MSG_BLOB_END, ++g_tx_seq, RF_FLAG_ACK_REQ, p, 5);
    if (send_acked_tries(&f, 2000, 3) != 0 || g_ack_status != RF_BLOB_ST_OK) {
        printf("[-] IR blob %u to slot %u: END not taken (status 0x%02X)\n", (unsigned)kind, (unsigned)slot, g_ack_status);
        return -1;
    }
    printf("[+] IR blob %u to slot %u: %zu bytes in %llu ms\n", (unsigned)kind, (unsigned)slot, len,
           (unsigned long long)(get_monotonic_ms() - t0));
    return 0;
}

static int slot_can_ir(uint8_t slot) {
    return slot >= 1 && slot <= MAX_PAIRED_REMOTES && g_paired_remotes[slot - 1].active &&
           (g_remote_versions[slot - 1].caps & RF_CAP_IR_TX);
}

static pthread_mutex_t s_push_lock = PTHREAD_MUTEX_INITIALIZER; /* one IR push at a time */

static int push_locked(uint8_t slot, uint8_t cfg_ver);

int rf_ir_push_after_config(uint8_t slot, uint8_t cfg_ver) {
    slot_state_init();
    if (!slot_can_ir(slot)) return 0;
    pthread_mutex_lock(&s_push_lock);
    int rc = push_locked(slot, cfg_ver);
    pthread_mutex_unlock(&s_push_lock);
    return rc;
}

typedef struct {
    uint8_t slot, cfg_ver;
} recheck_t;

static volatile int s_rechecking[MAX_PAIRED_REMOTES];

static void *recheck_thread(void *arg) {
    recheck_t r = *(recheck_t *)arg;
    free(arg);
    rf_ir_push_after_config(r.slot, r.cfg_ver);
    s_rechecking[r.slot - 1] = 0;
    return NULL;
}

void rf_ir_note_version_report(uint8_t slot, uint8_t cfg_ver) {
    slot_state_init();
    if (!slot_can_ir(slot) || s_slot_cfg_ver[slot - 1] == cfg_ver || s_rechecking[slot - 1] || is_ota_busy()) return;
    recheck_t *r = malloc(sizeof(*r));
    if (!r) return;
    r->slot = slot;
    r->cfg_ver = cfg_ver;
    s_rechecking[slot - 1] = 1;
    pthread_t t;
    if (pthread_create(&t, NULL, recheck_thread, r) == 0) {
        pthread_detach(t);
    } else {
        free(r);
        s_rechecking[slot - 1] = 0;
    }
}

static int push_locked(uint8_t slot, uint8_t cfg_ver) {
    uint8_t *cfg = NULL;
    size_t cfg_len = 0;
    if (rf_ir_build_config(slot, cfg_ver, &cfg, &cfg_len) != 0) return -1;
    ir_rcfg_t parsed;
    int has_codes = ir_rcfg_parse(cfg, cfg_len, &parsed) == 0 && parsed.code_count > 0;
    int rc = 0;
    if (has_codes) {
        size_t plen = 0;
        const uint8_t *proto = rf_ir_protocols_blob(&plen);
        if (proto) rc = blob_send(slot, RF_BLOB_IR_PROTOCOLS, IR_TABLES_FORMAT, 0, proto, plen);
        if (rc < 0) {
            free(cfg);
            return -1;
        }
    }
    rc = blob_send(slot, RF_BLOB_IR_CONFIG, IR_RCFG_FORMAT, cfg_ver, cfg, cfg_len);
    if (rc == 0) {
        s_slot_cfg_ver[slot - 1] = cfg_ver;
        s_slot_cfg_crc[slot - 1] = rf_crc32(cfg, cfg_len);
    } else {
        s_slot_cfg_ver[slot - 1] = -1;
    }
    free(cfg);
    return rc < 0 ? -1 : 0;
}

/* ---- playing a code on a remote ---- */

void rf_ir_note_activity_slot(uint8_t slot) {
    if (slot >= 1 && slot <= MAX_PAIRED_REMOTES) s_activity_slot = slot;
}

static int slot_ready(int s) {
    return slot_can_ir((uint8_t)s) && s_slot_cfg_ver[s - 1] >= 0;
}

static int pick_slot(int slot) {
    if (slot >= 1 && slot <= MAX_PAIRED_REMOTES) return slot_ready(slot) ? slot : 0;
    if (s_activity_slot && slot_ready(s_activity_slot)) return s_activity_slot;
    int best = 0;
    uint64_t best_ms = 0;
    for (int s = 1; s <= MAX_PAIRED_REMOTES; s++) {
        if (!slot_ready(s)) continue;
        uint64_t seen = g_paired_remotes[s - 1].last_seen_ms;
        if (!best || seen > best_ms) {
            best = s;
            best_ms = seen;
        }
    }
    return best;
}

int rf_ir_play(int slot, const char *dev_id, const char *cmd, const char *cmd_id, int action, int toggle,
               int *used_slot) {
    slot_state_init();
    if (used_slot) *used_slot = 0;
    if (is_ota_busy()) return RF_IR_PLAY_BUSY;
    pthread_mutex_lock(&s_codes_lock);
    if (!s_codes) codes_rebuild_locked();
    int idx = code_find_locked(dev_id, cmd, cmd_id);
    pthread_mutex_unlock(&s_codes_lock);
    if (idx < 0) return RF_IR_PLAY_NO_CODE;
    int s = pick_slot(slot);
    if (!s) return RF_IR_PLAY_NO_REMOTE;
    if (used_slot) *used_slot = s;
    uint8_t p[5] = { (uint8_t)s_slot_cfg_ver[s - 1], (uint8_t)idx, (uint8_t)(idx >> 8), (uint8_t)action,
                     (uint8_t)(toggle < 0 ? 0xFF : (toggle ? 1 : 0)) };
    rf_frame_t f;
    rf_build_frame(&f, (uint8_t)s, RF_MSG_IR_PLAY, ++g_tx_seq, RF_FLAG_ACK_REQ, p, sizeof(p));
    /* An awake remote fetches the frame with its next own; one asleep is woken once */
    int acked = send_acked_tries(&f, 250, 2) == 0;
    if (!acked && action != RF_IR_ACT_RELEASE && rf_wake_remote((uint8_t)s, 2) > 0) acked = send_acked_tries(&f, 250, 2) == 0;
    if (!acked) {
        printf("[-] IR play on slot %d: %s/%s, the remote did not answer\n", s, dev_id, cmd ? cmd : cmd_id);
        return RF_IR_PLAY_UNREACHABLE;
    }
    switch (g_ack_status) {
        case RF_IR_ST_PLAYING: return RF_IR_PLAY_OK;
        case RF_IR_ST_UNKNOWN:
            /* it holds another IR config (or none): not asked again until the next config push
             * sends it one. No version bump here: a remote that keeps refusing the IR config
             * would otherwise start a full push at every send. */
            s_slot_cfg_ver[s - 1] = -1;
            printf("[-] IR play on slot %d: the remote does not hold IR config v%u\n", s, (unsigned)p[0]);
            return RF_IR_PLAY_NO_REMOTE;
        case RF_IR_ST_BUSY: return RF_IR_PLAY_BUSY;
        default: return RF_IR_PLAY_FAILED;
    }
}

int rf_ir_play_api(const char *body, char **out) {
    if (out) *out = NULL;
    cJSON *root = body ? cJSON_Parse(body) : NULL;
    if (!cJSON_IsObject(root)) {
        cJSON_Delete(root);
        if (out) *out = strdup("{\"ok\":false,\"error\":\"JSON body required\"}");
        return 400;
    }
    const cJSON *js = cJSON_GetObjectItemCaseSensitive(root, "slot");
    int slot = cJSON_IsNumber(js) ? js->valueint : 0;
    const char *a = jstr(root, "action");
    int action = !a[0] || strcmp(a, "tap") == 0 ? RF_IR_ACT_TAP
               : strcmp(a, "press") == 0 ? RF_IR_ACT_PRESS
               : strcmp(a, "release") == 0 ? RF_IR_ACT_RELEASE : -1;
    const cJSON *jt = cJSON_GetObjectItemCaseSensitive(root, "toggle");
    int toggle = cJSON_IsNumber(jt) && jt->valueint >= 0 ? (jt->valueint ? 1 : 0) : -1;
    char dev[64], cid[32];
    jid(root, "deviceId", dev, sizeof(dev));
    jid(root, "commandId", cid, sizeof(cid));
    char cmd[64];
    snprintf(cmd, sizeof(cmd), "%s", jstr(root, "command"));
    cJSON_Delete(root);
    if (slot < 0 || slot > MAX_PAIRED_REMOTES || action < 0 || !dev[0] || (!cmd[0] && !cid[0])) {
        if (out) *out = strdup("{\"ok\":false,\"error\":\"slot 0..6, deviceId, command or commandId, action tap, press or release\"}");
        return 400;
    }
    int used = 0;
    int rc = rf_ir_play(slot, dev, cmd, cid, action, toggle, &used);
    static const struct { int rc, status; const char *reason, *error; } k[] = {
        { RF_IR_PLAY_OK, 200, "ok", "" },
        { RF_IR_PLAY_NO_CODE, 404, "not_remote_ir", "The command is not an IR command sent from the remote" },
        { RF_IR_PLAY_NO_REMOTE, 404, "no_remote", "No remote can send this" },
        { RF_IR_PLAY_UNREACHABLE, 504, "unreachable", "Remote not reachable" },
        { RF_IR_PLAY_FAILED, 502, "failed", "The remote could not send it" },
        { RF_IR_PLAY_BUSY, 409, "busy", "The remote is busy (update or learn)" },
    };
    for (size_t i = 0; i < sizeof(k) / sizeof(k[0]); i++) {
        if (k[i].rc != rc) continue;
        if (out) {
            char buf[256];
            if (rc == RF_IR_PLAY_OK) snprintf(buf, sizeof(buf), "{\"ok\":true,\"slot\":%d}", used);
            else snprintf(buf, sizeof(buf), "{\"ok\":false,\"reason\":\"%s\",\"error\":\"%s\",\"slot\":%d}", k[i].reason,
                          k[i].error, used);
            *out = strdup(buf);
        }
        return k[i].status;
    }
    return 500;
}

/* ---- learned codes, remote to Hub ---- */

#define LEARNED_MAX_BYTES 16384

static struct {
    uint8_t *buf;
    uint32_t size, have, crc;
} s_learn[MAX_PAIRED_REMOTES];

static void send_blob_ack(uint8_t slot, uint8_t seq, uint8_t status, uint32_t have) {
    rf_frame_t ack;
    rf_build_ack(&ack, slot, seq, status);
    put32le(ack.payload + 2, have);
    rf_send_frame(&ack);
}

/* The learned code to hub_daemon, which keeps the inbox (POST /api/ir-learned, local) */
static void learned_to_daemon(uint8_t slot, const uint8_t *code, size_t len) {
    char *s = malloc(len + 1);
    if (!s) return;
    memcpy(s, code, len);
    s[len] = '\0';
    for (size_t i = 0; i < len; i++) {
        if (!strchr("0123456789abcdefABCDEFPpSs", s[i]) && !(i == 0 && (s[i] == 'F' || s[i] == 'f'))) {
            printf("[-] Learned code from slot %u is not a raw code: dropped\n", (unsigned)slot);
            free(s);
            return;
        }
    }
    cJSON *o = cJSON_CreateObject();
    if (o) {
        cJSON_AddNumberToObject(o, "slot", slot);
        cJSON_AddStringToObject(o, "code", s);
        char *body = cJSON_PrintUnformatted(o);
        if (body) {
            int st = http_request_local(DAEMON_PORT, "POST", "/api/ir-learned", body, NULL, 0, 2000);
            printf("[*] Learned code from slot %u (%zu bytes) to the inbox: HTTP %d\n", (unsigned)slot, len, st);
            free(body);
        }
        cJSON_Delete(o);
    }
    free(s);
}

void rf_ir_handle_blob_frame(uint8_t slot, uint8_t type, uint8_t seq, uint8_t flags, const uint8_t *p) {
    if (slot < 1 || slot > MAX_PAIRED_REMOTES || !p) return;
    int i = slot - 1;
    int want_ack = (flags & RF_FLAG_ACK_REQ) != 0;
    if (p[0] != RF_BLOB_IR_LEARNED) {
        if (want_ack) send_blob_ack(slot, seq, RF_BLOB_ST_REFUSED, 0);
        return;
    }
    if (type == RF_MSG_BLOB_START) {
        uint32_t size = get32le(p + 2);
        free(s_learn[i].buf);
        s_learn[i].buf = NULL;
        s_learn[i].have = 0;
        if (size == 0 || size > LEARNED_MAX_BYTES || !(s_learn[i].buf = malloc(size))) {
            if (want_ack) send_blob_ack(slot, seq, RF_BLOB_ST_REFUSED, 0);
            return;
        }
        s_learn[i].size = size;
        s_learn[i].crc = get32le(p + 6);
        if (want_ack) send_blob_ack(slot, seq, RF_BLOB_ST_OK, 0);
    } else if (type == RF_MSG_BLOB_CHUNK) {
        uint32_t off = (uint32_t)p[1] | ((uint32_t)p[2] << 8) | ((uint32_t)p[3] << 16);
        uint32_t k = p[4];
        if (s_learn[i].buf && off == s_learn[i].have && k >= 1 && k <= RF_BLOB_CHUNK_BYTES &&
            off + k <= s_learn[i].size) {
            memcpy(s_learn[i].buf + off, p + 5, k);
            s_learn[i].have += k;
        }
        if (want_ack) send_blob_ack(slot, seq, s_learn[i].buf ? RF_BLOB_ST_OK : RF_BLOB_ST_BAD, s_learn[i].have);
    } else if (type == RF_MSG_BLOB_END) {
        int ok = s_learn[i].buf && s_learn[i].have == s_learn[i].size &&
                 rf_crc32(s_learn[i].buf, s_learn[i].size) == s_learn[i].crc && get32le(p + 1) == s_learn[i].crc;
        if (want_ack) send_blob_ack(slot, seq, ok ? RF_BLOB_ST_OK : RF_BLOB_ST_BAD, s_learn[i].have);
        if (ok) learned_to_daemon(slot, s_learn[i].buf, s_learn[i].size);
        free(s_learn[i].buf);
        s_learn[i].buf = NULL;
        s_learn[i].have = 0;
    }
}

void rf_ir_status_json(uint8_t slot, cJSON *obj) {
    slot_state_init();
    if (!obj || slot < 1 || slot > MAX_PAIRED_REMOTES) return;
    uint32_t caps = g_remote_versions[slot - 1].caps;
    cJSON_AddBoolToObject(obj, "ir_tx", (caps & RF_CAP_IR_TX) ? 1 : 0);
    cJSON_AddBoolToObject(obj, "ir_rx", (caps & RF_CAP_IR_RX) ? 1 : 0);
    if (s_slot_cfg_ver[slot - 1] >= 0) cJSON_AddNumberToObject(obj, "ir_config_version", s_slot_cfg_ver[slot - 1]);
    else cJSON_AddNullToObject(obj, "ir_config_version");
}
