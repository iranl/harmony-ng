#include "bt_instance.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "bt_paths.h"

#ifndef BT_INSTANCE_DEVICES_FILE
#define BT_INSTANCE_DEVICES_FILE "/data/harmony/config/devices.json"
#endif
#ifndef BT_INSTANCE_MAP_FILE
#define BT_INSTANCE_MAP_FILE "/data/harmony/bt_remote_map.json"
#endif

#ifndef AF_BLUETOOTH
#define AF_BLUETOOTH 31
#endif
#define BT_I_BTPROTO_HCI 1
#define BT_I_HCIGETDEVINFO _IOR('H', 211, int)
#define BT_I_HCI_UART 3 /* hci_dev_info.type & 0x0f: the bus (linux/hci.h HCI_UART) */

/* struct hci_dev_info of the kernel (include/net/bluetooth/hci_sock.h), natural alignment */
struct bt_i_hci_dev_info {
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

static bt_adapters_t s_bti_cfg;
static int s_bti_idx; /* this instance in s_bti_cfg */
static bool s_bti_ready;
static int s_bti_hci = -1;

static void bti_ensure_cfg(void) {
    if (!s_bti_ready) {
        bt_adapters_single(&s_bti_cfg);
        s_bti_idx = 0;
        s_bti_ready = true;
    }
}

static void bti_caches_reset(void);

int bt_instance_init(const char *id, char *err, size_t err_len) {
    if (err && err_len) err[0] = 0;
    s_bti_ready = true;
    s_bti_hci = -1;
    bti_caches_reset();
    char why[128];
    int rc = bt_adapters_load(BT_ADAPTERS_FILE, &s_bti_cfg, why, sizeof(why));
    if (rc < 0 && err && err_len) snprintf(err, err_len, "%s not used (%s): one adapter", BT_ADAPTERS_FILE, why);
    if (!id || !id[0]) id = BT_INSTANCE_DEFAULT;
    s_bti_idx = bt_adapters_find(&s_bti_cfg, id);
    if (s_bti_idx < 0) {
        if (err && err_len) snprintf(err, err_len, "instance \"%s\" is not an adapter of %s", id, BT_ADAPTERS_FILE);
        s_bti_idx = 0;
        return -1;
    }
    if (bt_paths_set_instance(id) != 0) {
        if (err && err_len) snprintf(err, err_len, "instance \"%s\": no paths", id);
        return -1;
    }
    return 0;
}

const char *bt_instance_id(void) {
    bti_ensure_cfg();
    return s_bti_cfg.a[s_bti_idx].id;
}

bool bt_instance_multi(void) {
    bti_ensure_cfg();
    return bt_adapters_multi(&s_bti_cfg);
}

const bt_adapters_t *bt_instance_config(void) {
    bti_ensure_cfg();
    return &s_bti_cfg;
}

int bt_instance_hci_info(int dev, char addr[18], int *bus) {
    if (dev < 0 || dev > 15) return -1;
    int s = socket(AF_BLUETOOTH, SOCK_RAW, BT_I_BTPROTO_HCI);
    if (s < 0) return -1;
    struct bt_i_hci_dev_info di;
    memset(&di, 0, sizeof(di));
    di.dev_id = (uint16_t)dev;
    int rc = ioctl(s, BT_I_HCIGETDEVINFO, &di);
    close(s);
    if (rc != 0) return -1;
    if (addr) {
        snprintf(addr, 18, "%02X:%02X:%02X:%02X:%02X:%02X", di.bdaddr[5], di.bdaddr[4], di.bdaddr[3],
                 di.bdaddr[2], di.bdaddr[1], di.bdaddr[0]);
    }
    if (bus) *bus = di.type & 0x0f;
    return 0;
}

int bt_instance_hci(void) {
    return s_bti_hci;
}

static int bti_resolve_hci(char *why, size_t why_len);

int bt_instance_resolve_hci(char *why, size_t why_len) {
    s_bti_hci = bti_resolve_hci(why, why_len);
    return s_bti_hci;
}

static int bti_resolve_hci(char *why, size_t why_len) {
    bti_ensure_cfg();
    const bt_adapter_t *a = &s_bti_cfg.a[s_bti_idx];
    const char *env = getenv("BT_HCI_DEV");
    if (env && env[0]) {
        const char *p = strncmp(env, "hci", 3) == 0 ? env + 3 : env;
        char *end = NULL;
        long v = strtol(p, &end, 10);
        if (end && end != p && *end == '\0' && v >= 0 && v <= 15) {
            if (why) snprintf(why, why_len, "HCI device selected: hci%ld (BT_HCI_DEV)", v);
            return (int)v;
        }
        if (why) snprintf(why, why_len, "Invalid BT_HCI_DEV='%.16s', not used", env);
    }
    if (a->addr[0]) {
        for (int dev = 0; dev <= 15; dev++) {
            char have[18];
            if (bt_instance_hci_info(dev, have, NULL) == 0 && strcmp(have, a->addr) == 0) {
                if (why) snprintf(why, why_len, "HCI device selected: hci%d (adapter %s, %s)", dev, a->id, a->addr);
                return dev;
            }
        }
    }
    if (a->hci_implicit && bt_adapters_multi(&s_bti_cfg)) {
        /* the Hub's own radio is on the UART; btusb may have numbered a USB adapter hci0 first */
        for (int dev = 0; dev <= 15; dev++) {
            int bus = -1;
            if (bt_instance_hci_info(dev, NULL, &bus) == 0 && bus == BT_I_HCI_UART) {
                if (why) snprintf(why, why_len, "HCI device selected: hci%d (adapter %s, the UART controller)", dev, a->id);
                return dev;
            }
        }
        /* none (yet: hciattach is slower than a USB adapter at boot): a controller no other
         * adapter claims, never another's, which it would hold for itself (HCI user channel) */
        for (int dev = 0; dev <= 15; dev++) {
            char have[18];
            if (bt_instance_hci_info(dev, have, NULL) != 0) continue;
            bool claimed = false;
            for (int i = 0; i < s_bti_cfg.n && !claimed; i++) {
                const bt_adapter_t *o = &s_bti_cfg.a[i];
                if (o == a) continue;
                claimed = o->addr[0] ? strcmp(o->addr, have) == 0 : o->hci == dev;
            }
            if (!claimed) {
                if (why) snprintf(why, why_len, "HCI device selected: hci%d (adapter %s, no UART controller)", dev, a->id);
                return dev;
            }
        }
        if (why) snprintf(why, why_len, "adapter %s: no UART controller yet, and the others belong to other adapters", a->id);
        return -1;
    }
    if (a->hci >= 0) {
        char have[18];
        /* the address is known and hciN has another one: that is another adapter */
        if (a->addr[0] && bt_instance_hci_info(a->hci, have, NULL) == 0 && strcmp(have, "00:00:00:00:00:00") != 0 &&
            strcmp(have, a->addr) != 0) {
            if (why) snprintf(why, why_len, "adapter %s (%s) not found; hci%d is %s, not used", a->id, a->addr, a->hci, have);
            return -1;
        }
        if (why) snprintf(why, why_len, "HCI device selected: hci%d (adapter %s)", a->hci, a->id);
        return a->hci;
    }
    if (bt_instance_is_default(a->id) && !a->addr[0]) return 0;
    if (why) snprintf(why, why_len, "adapter %s (%s) not found", a->id, a->addr[0] ? a->addr : "no address");
    return -1;
}

bool bt_instance_has_role(bt_role_t role) {
    bti_ensure_cfg();
    if (!bt_adapters_multi(&s_bti_cfg)) return true;
    return strcmp(bt_adapters_role_id(&s_bti_cfg, role), s_bti_cfg.a[s_bti_idx].id) == 0;
}

void bt_instance_roles(char *out, size_t out_len) {
    if (!out || !out_len) return;
    out[0] = 0;
    size_t len = 0;
    for (int r = 0; r < BT_ROLE_COUNT; r++) {
        if (!bt_instance_has_role((bt_role_t)r)) continue;
        int n = snprintf(out + len, out_len - len, "%s%s", len ? "," : "", bt_role_name((bt_role_t)r));
        if (n < 0 || (size_t)n >= out_len - len) break;
        len += (size_t)n;
    }
}

bool bt_instance_owns_device(const cJSON *dev) {
    bti_ensure_cfg();
    if (!bt_adapters_multi(&s_bti_cfg)) return true;
    return strcmp(bt_adapters_route_device(&s_bti_cfg, dev, BT_ROLE_HID_HOST), s_bti_cfg.a[s_bti_idx].id) == 0;
}

/* ---- devices.json and bt_remote_map.json, read again when they change ---- */

typedef struct {
    time_t mtime;
    long mtime_ns; /* JFFS2 keeps none: 0 there */
    off_t size;
    bool have;
} bti_file_sig_t;

static bool bti_file_changed(const char *path, bti_file_sig_t *sig) {
    struct stat st;
    if (stat(path, &st) != 0) {
        bool was = sig->have;
        memset(sig, 0, sizeof(*sig));
        return was;
    }
    if (sig->have && sig->mtime == st.st_mtime && sig->mtime_ns == (long)st.st_mtim.tv_nsec && sig->size == st.st_size) return false;
    sig->have = true;
    sig->mtime = st.st_mtime;
    sig->mtime_ns = (long)st.st_mtim.tv_nsec;
    sig->size = st.st_size;
    return true;
}

static cJSON *bti_read_json(const char *path, long max) {
    FILE *f = fopen(path, "r");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    cJSON *root = NULL;
    if (sz > 0 && sz < max) {
        char *buf = malloc((size_t)sz + 1);
        if (buf) {
            size_t n = fread(buf, 1, (size_t)sz, f);
            buf[n] = 0;
            root = cJSON_Parse(buf);
            free(buf);
        }
    }
    fclose(f);
    return root;
}

#define BTI_HOSTS_MAX 64
static struct {
    char addr[18];
    bool mine;
} s_bti_hosts[BTI_HOSTS_MAX];
static int s_bti_nhosts;
static bti_file_sig_t s_bti_dev_sig;

static void bti_hosts_reload(void) {
    s_bti_nhosts = 0;
    cJSON *root = bti_read_json(BT_INSTANCE_DEVICES_FILE, 1000000);
    const cJSON *devs = root ? cJSON_GetObjectItemCaseSensitive(root, "devices") : NULL;
    const cJSON *dev = NULL;
    cJSON_ArrayForEach(dev, devs) {
        const cJSON *ja = cJSON_GetObjectItemCaseSensitive(dev, "bdaddr");
        if (!cJSON_IsString(ja)) ja = cJSON_GetObjectItemCaseSensitive(dev, "btHost");
        char addr[18];
        if (!cJSON_IsString(ja) || !bt_adapters_norm_addr(ja->valuestring, addr)) continue;
        if (s_bti_nhosts >= BTI_HOSTS_MAX) break;
        snprintf(s_bti_hosts[s_bti_nhosts].addr, sizeof(s_bti_hosts[s_bti_nhosts].addr), "%s", addr);
        s_bti_hosts[s_bti_nhosts].mine = bt_instance_owns_device(dev);
        s_bti_nhosts++;
    }
    cJSON_Delete(root);
}

bool bt_instance_owns_host_addr(const uint8_t addr[6]) {
    bti_ensure_cfg();
    if (!bt_adapters_multi(&s_bti_cfg)) return true;
    if (!addr) return false;
    if (bti_file_changed(BT_INSTANCE_DEVICES_FILE, &s_bti_dev_sig)) bti_hosts_reload();
    char want[18];
    snprintf(want, sizeof(want), "%02X:%02X:%02X:%02X:%02X:%02X", addr[0], addr[1], addr[2], addr[3], addr[4], addr[5]);
    /* two devices on one host may name two adapters: one of them mine is enough */
    bool found = false;
    for (int i = 0; i < s_bti_nhosts; i++) {
        if (strcmp(s_bti_hosts[i].addr, want) != 0) continue;
        if (s_bti_hosts[i].mine) return true;
        found = true;
    }
    return !found && bt_instance_has_role(BT_ROLE_HID_HOST);
}

static bti_file_sig_t s_bti_map_sig;
static char s_bti_map_adapter[BT_ADAPTER_ID_MAX + 1];
static time_t s_bti_map_checked;

bool bt_instance_owns_ble_remote(void) {
    bti_ensure_cfg();
    if (!bt_adapters_multi(&s_bti_cfg)) return true;
    /* asked at every advertising report: the file is looked at once a second at most */
    time_t now = time(NULL);
    if (now != s_bti_map_checked) {
        s_bti_map_checked = now;
        if (bti_file_changed(BT_INSTANCE_MAP_FILE, &s_bti_map_sig)) {
            s_bti_map_adapter[0] = 0;
            cJSON *root = bti_read_json(BT_INSTANCE_MAP_FILE, 1000000);
            const cJSON *rem = root ? cJSON_GetObjectItemCaseSensitive(root, "remote") : NULL;
            const cJSON *ja = rem ? cJSON_GetObjectItemCaseSensitive(rem, "btAdapter") : NULL;
            if (cJSON_IsString(ja) && bt_adapter_id_valid(ja->valuestring))
                snprintf(s_bti_map_adapter, sizeof(s_bti_map_adapter), "%s", ja->valuestring);
            cJSON_Delete(root);
        }
    }
    return strcmp(bt_adapters_route(&s_bti_cfg, s_bti_map_adapter, BT_ROLE_BLE_REMOTE), s_bti_cfg.a[s_bti_idx].id) == 0;
}

static void bti_caches_reset(void) {
    memset(&s_bti_dev_sig, 0, sizeof(s_bti_dev_sig));
    memset(&s_bti_map_sig, 0, sizeof(s_bti_map_sig));
    s_bti_nhosts = 0;
    s_bti_map_adapter[0] = 0;
    s_bti_map_checked = 0;
}

void bt_instance_list(FILE *out) {
    bti_ensure_cfg();
    for (int i = 0; i < s_bti_cfg.n; i++) fprintf(out, "%s\n", s_bti_cfg.a[i].id);
}
