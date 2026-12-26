#include "bt_adapters.h"
#include <stdint.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

#include <ctype.h>
#include <stdlib.h>

static const char *const s_bta_role_names[BT_ROLE_COUNT] = {"ble_remote", "hid_host", "page", "adv"};

const char *bt_role_name(bt_role_t role) {
    return (int)role >= 0 && role < BT_ROLE_COUNT ? s_bta_role_names[role] : NULL;
}

int bt_role_parse(const char *name) {
    if (!name) return -1;
    for (int i = 0; i < BT_ROLE_COUNT; i++) {
        if (strcmp(name, s_bta_role_names[i]) == 0) return i;
    }
    return -1;
}

void bt_adapters_single(bt_adapters_t *c) {
    if (!c) return;
    memset(c, 0, sizeof(*c));
    c->n = 1;
    snprintf(c->a[0].id, sizeof(c->a[0].id), "%s", BT_INSTANCE_DEFAULT);
    c->a[0].hci = 0;
    c->a[0].hci_implicit = true;
    for (int i = 0; i < BT_ROLE_COUNT; i++) c->role[i] = 0;
}

int bt_adapters_norm_addr(const char *in, char out[18]) {
    if (!in || strlen(in) != 17) return 0;
    for (int i = 0; i < 17; i++) {
        char ch = in[i];
        if (i % 3 == 2) {
            if (ch != ':' && ch != '-') return 0;
            out[i] = ':';
        } else {
            if (!isxdigit((unsigned char)ch)) return 0;
            out[i] = (char)toupper((unsigned char)ch);
        }
    }
    out[17] = 0;
    return strcmp(out, "00:00:00:00:00:00") != 0;
}

/* "hciN" or N (string or number), 0 to 15; -1 when not that */
static int bta_parse_hci(const cJSON *j) {
    if (cJSON_IsNumber(j)) {
        double d = j->valuedouble;
        return d >= 0 && d <= 15 && d == (int)d ? (int)d : -1;
    }
    if (!cJSON_IsString(j) || !j->valuestring) return -1;
    const char *p = j->valuestring;
    if (strncmp(p, "hci", 3) == 0) p += 3;
    char *end = NULL;
    long v = strtol(p, &end, 10);
    if (end == p || *end || v < 0 || v > 15) return -1;
    return (int)v;
}

static int bta_fail(bt_adapters_t *out, char *err, size_t err_len, const char *msg, const char *what) {
    if (err && err_len) {
        if (what) snprintf(err, err_len, "%s: %s", msg, what);
        else snprintf(err, err_len, "%s", msg);
    }
    bt_adapters_single(out);
    return -1;
}

int bt_adapters_parse(const cJSON *root, bt_adapters_t *out, char *err, size_t err_len) {
    if (!out) return -1;
    if (err && err_len) err[0] = 0;
    bt_adapters_t c;
    memset(&c, 0, sizeof(c));
    if (!cJSON_IsObject(root)) return bta_fail(out, err, err_len, "not an object", NULL);
    const cJSON *list = cJSON_GetObjectItemCaseSensitive(root, "adapters");
    if (!cJSON_IsArray(list) || cJSON_GetArraySize(list) < 1) return bta_fail(out, err, err_len, "adapters: a list of one or more is needed", NULL);
    if (cJSON_GetArraySize(list) > BT_ADAPTERS_MAX) return bta_fail(out, err, err_len, "adapters: too many", NULL);
    const cJSON *item = NULL;
    cJSON_ArrayForEach(item, list) {
        if (!cJSON_IsObject(item)) return bta_fail(out, err, err_len, "adapters: each one is an object", NULL);
        bt_adapter_t *a = &c.a[c.n];
        const cJSON *jid = cJSON_GetObjectItemCaseSensitive(item, "id");
        if (!cJSON_IsString(jid) || !bt_adapter_id_valid(jid->valuestring))
            return bta_fail(out, err, err_len, "adapter id: 1 to 8 of a-z and 0-9", cJSON_IsString(jid) ? jid->valuestring : NULL);
        if (bt_adapters_find(&c, jid->valuestring) >= 0) return bta_fail(out, err, err_len, "adapter id used twice", jid->valuestring);
        snprintf(a->id, sizeof(a->id), "%s", jid->valuestring);
        a->hci = -1;
        const cJSON *jaddr = cJSON_GetObjectItemCaseSensitive(item, "addr");
        if (jaddr && !cJSON_IsNull(jaddr) && !(cJSON_IsString(jaddr) && !jaddr->valuestring[0])) {
            if (!cJSON_IsString(jaddr) || !bt_adapters_norm_addr(jaddr->valuestring, a->addr))
                return bta_fail(out, err, err_len, "adapter addr: not a Bluetooth address", a->id);
            for (int i = 0; i < c.n; i++) {
                if (strcmp(c.a[i].addr, a->addr) == 0) return bta_fail(out, err, err_len, "adapter addr used twice", a->addr);
            }
        }
        const cJSON *jhci = cJSON_GetObjectItemCaseSensitive(item, "hci");
        if (jhci && !cJSON_IsNull(jhci)) {
            a->hci = bta_parse_hci(jhci);
            if (a->hci < 0) return bta_fail(out, err, err_len, "adapter hci: hci0 to hci15", a->id);
        }
        const cJSON *jlabel = cJSON_GetObjectItemCaseSensitive(item, "label");
        if (cJSON_IsString(jlabel)) snprintf(a->label, sizeof(a->label), "%s", jlabel->valuestring);
        c.n++;
    }
    int def = bt_adapters_find(&c, BT_INSTANCE_DEFAULT);
    if (def < 0) return bta_fail(out, err, err_len, "one adapter must have the id \"default\"", NULL);
    /* the default adapter alone may leave both out: hci0, as without the file */
    for (int i = 0; i < c.n; i++) {
        if (i == def) continue;
        if (!c.a[i].addr[0] && c.a[i].hci < 0) return bta_fail(out, err, err_len, "adapter needs addr or hci", c.a[i].id);
    }
    /* two adapters known only by the same hciN would open one controller twice;
       an implicit default (no addr, no hci) is left out: among several it takes the UART one */
    for (int i = 0; i < c.n; i++) {
        if (c.a[i].addr[0] || c.a[i].hci < 0) continue;
        for (int j = 0; j < i; j++) {
            if (!c.a[j].addr[0] && c.a[j].hci == c.a[i].hci) return bta_fail(out, err, err_len, "adapter hci used twice", c.a[i].id);
        }
    }
    if (!c.a[def].addr[0] && c.a[def].hci < 0) {
        c.a[def].hci = 0;
        c.a[def].hci_implicit = true;
    }
    for (int r = 0; r < BT_ROLE_COUNT; r++) c.role[r] = def;
    const cJSON *roles = cJSON_GetObjectItemCaseSensitive(root, "roles");
    if (roles && !cJSON_IsNull(roles)) {
        if (!cJSON_IsObject(roles)) return bta_fail(out, err, err_len, "roles: not an object", NULL);
        const cJSON *jr = NULL;
        cJSON_ArrayForEach(jr, roles) {
            int r = bt_role_parse(jr->string);
            if (r < 0) return bta_fail(out, err, err_len, "unknown role", jr->string);
            if (cJSON_IsNull(jr)) continue;
            int idx = cJSON_IsString(jr) ? bt_adapters_find(&c, jr->valuestring) : -1;
            if (idx < 0) return bta_fail(out, err, err_len, "role names no adapter", jr->string);
            c.role[r] = idx;
        }
    }
    *out = c;
    return 0;
}

int bt_adapters_load(const char *path, bt_adapters_t *out, char *err, size_t err_len) {
    if (err && err_len) err[0] = 0;
    bt_adapters_single(out);
    FILE *f = fopen(path ? path : BT_ADAPTERS_FILE, "r");
    if (!f) return 1;
    char buf[8192];
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    int too_big = !feof(f);
    fclose(f);
    if (too_big) return bta_fail(out, err, err_len, "file too big", NULL);
    buf[n] = 0;
    cJSON *root = cJSON_Parse(buf);
    if (!root) return bta_fail(out, err, err_len, "not JSON", NULL);
    int rc = bt_adapters_parse(root, out, err, err_len);
    cJSON_Delete(root);
    return rc;
}

int bt_adapters_find(const bt_adapters_t *c, const char *id) {
    if (!c) return -1;
    if (!id || !id[0]) id = BT_INSTANCE_DEFAULT;
    for (int i = 0; i < c->n; i++) {
        if (strcmp(c->a[i].id, id) == 0) return i;
    }
    return -1;
}

const char *bt_adapters_role_id(const bt_adapters_t *c, bt_role_t role) {
    if (!c || c->n < 1 || (int)role < 0 || role >= BT_ROLE_COUNT) return BT_INSTANCE_DEFAULT;
    int idx = c->role[role];
    return idx >= 0 && idx < c->n ? c->a[idx].id : BT_INSTANCE_DEFAULT;
}

const char *bt_adapters_route(const bt_adapters_t *c, const char *want, bt_role_t role) {
    if (want && want[0]) {
        int idx = bt_adapters_find(c, want);
        if (idx >= 0) return c->a[idx].id;
    }
    return bt_adapters_role_id(c, role);
}

const char *bt_adapters_route_device(const bt_adapters_t *c, const cJSON *dev, bt_role_t role) {
    const cJSON *j = dev ? cJSON_GetObjectItemCaseSensitive(dev, "btAdapter") : NULL;
    return bt_adapters_route(c, cJSON_IsString(j) ? j->valuestring : NULL, role);
}

#ifndef AF_BLUETOOTH
#define AF_BLUETOOTH 31
#endif
#define BTA_BTPROTO_HCI 1
#define BTA_HCIGETDEVINFO _IOR('H', 211, int)

/* struct hci_dev_info of the kernel (include/net/bluetooth/hci_sock.h), natural alignment */
struct bta_hci_dev_info {
    uint16_t dev_id;
    char name[8];
    uint8_t bdaddr[6]; /* little endian: the last byte is printed first */
    uint32_t flags;
    uint8_t type; /* bus in the low four bits */
    uint8_t features[8];
    uint32_t pkt_type;
    uint32_t link_policy;
    uint32_t link_mode;
    uint16_t acl_mtu;
    uint16_t acl_pkts;
    uint16_t sco_mtu;
    uint16_t sco_pkts;
    uint32_t stat[10];
};

int bt_adapters_hci_info(int dev, char addr[18], int *bus, int *up) {
    if (dev < 0 || dev >= BT_HCI_DEV_MAX) return -1;
    int s = socket(AF_BLUETOOTH, SOCK_RAW, BTA_BTPROTO_HCI);
    if (s < 0) return -1;
    struct bta_hci_dev_info di;
    memset(&di, 0, sizeof(di));
    di.dev_id = (uint16_t)dev;
    int rc = ioctl(s, BTA_HCIGETDEVINFO, &di);
    close(s);
    if (rc != 0) return -1;
    if (addr) {
        snprintf(addr, 18, "%02X:%02X:%02X:%02X:%02X:%02X", di.bdaddr[5], di.bdaddr[4], di.bdaddr[3],
                 di.bdaddr[2], di.bdaddr[1], di.bdaddr[0]);
    }
    if (bus) *bus = di.type & 0x0f;
    if (up) *up = (di.flags & 1) != 0; /* HCI_UP */
    return 0;
}

const char *bt_adapters_bus_name(int bus) {
    static const char *const names[] = { "virtual", "usb", "pccard", "uart", "rs232", "pci", "sdio", "spi", "i2c", "smd", "virtio" };
    return bus >= 0 && bus < (int)(sizeof(names) / sizeof(names[0])) ? names[bus] : "other";
}

cJSON *bt_adapters_to_json(const bt_adapters_t *c) {
    cJSON *o = cJSON_CreateObject();
    cJSON *list = cJSON_AddArrayToObject(o, "adapters");
    cJSON *roles = cJSON_AddObjectToObject(o, "roles");
    if (!list || !roles) {
        cJSON_Delete(o);
        return NULL;
    }
    for (int i = 0; i < c->n; i++) {
        cJSON *a = cJSON_CreateObject();
        cJSON_AddStringToObject(a, "id", c->a[i].id);
        if (c->a[i].addr[0]) cJSON_AddStringToObject(a, "addr", c->a[i].addr);
        if (c->a[i].hci >= 0 && !c->a[i].hci_implicit) { /* an implicit hci0 is not saved back */
            char h[16]; /* "hci" and any int: no truncation warning */
            snprintf(h, sizeof(h), "hci%d", c->a[i].hci);
            cJSON_AddStringToObject(a, "hci", h);
        }
        if (c->a[i].label[0]) cJSON_AddStringToObject(a, "label", c->a[i].label);
        cJSON_AddItemToArray(list, a);
    }
    for (int r = 0; r < BT_ROLE_COUNT; r++) {
        cJSON_AddStringToObject(roles, bt_role_name((bt_role_t)r), bt_adapters_role_id(c, (bt_role_t)r));
    }
    return o;
}
