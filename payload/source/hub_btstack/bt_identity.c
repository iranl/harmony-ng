#define _GNU_SOURCE
#include "bt_identity.h"
#include "../bt_identity_fields.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#define BT_IDENTITY_MAX 32

typedef struct {
    bool used;
    uint8_t addr[6];
    bool has_vendor, has_product, has_name;
    uint16_t vendor_id, product_id;
    char name[64];
} bt_identity_entry_t;

static bt_identity_entry_t s_entries[BT_IDENTITY_MAX];
static char s_path[256];
static bool s_loaded;
static bool s_stat_ok;
static dev_t s_dev;
static ino_t s_ino;
static off_t s_size;
static time_t s_mtime;

static int hex_nibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int parse_addr(const char *s, uint8_t out[6]) {
    if (!s || strlen(s) != 17) return 0;
    for (int i = 0; i < 17; i++) {
        if (i % 3 == 2) {
            if (s[i] != ':') return 0;
        } else if (hex_nibble(s[i]) < 0) {
            return 0;
        }
    }
    for (int i = 0; i < 6; i++) {
        out[i] = (uint8_t)(hex_nibble(s[i * 3]) << 4 | hex_nibble(s[i * 3 + 1]));
    }
    return 1;
}

void bt_identity_defaults(bt_identity_t *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    out->vendor_id = HUB_BT_IDENTITY_VID_DEFAULT;
    out->product_id = HUB_BT_IDENTITY_PID_DEFAULT;
    snprintf(out->name, sizeof(out->name), "%s", HUB_BT_IDENTITY_NAME_DEFAULT);
}

void bt_identity_clear(void) {
    memset(s_entries, 0, sizeof(s_entries));
    s_path[0] = '\0';
    s_loaded = false;
    s_stat_ok = false;
    s_dev = 0;
    s_ino = 0;
    s_size = 0;
    s_mtime = 0;
}

static void read_devices_file(void) {
    memset(s_entries, 0, sizeof(s_entries));
    FILE *f = fopen(s_path, "r");
    if (!f) return;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0 || sz > 1000000) {
        fclose(f);
        return;
    }
    char *buf = (char *)malloc((size_t)sz + 1);
    if (!buf) {
        fclose(f);
        return;
    }
    size_t r = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    buf[r] = '\0';
    cJSON *root = cJSON_Parse(buf);
    free(buf);
    if (!root) return;
    const cJSON *devs = cJSON_GetObjectItemCaseSensitive(root, "devices");
    if (cJSON_IsArray(devs)) {
        const cJSON *item = NULL;
        cJSON_ArrayForEach(item, devs) {
            const cJSON *ja = cJSON_GetObjectItemCaseSensitive(item, "bdaddr");
            if (!ja) ja = cJSON_GetObjectItemCaseSensitive(item, "btHost");
            if (!cJSON_IsString(ja) || !ja->valuestring) continue;
            uint8_t addr[6];
            if (!parse_addr(ja->valuestring, addr)) continue;
            uint16_t vid = 0, pid = 0;
            char name[64] = "";
            int rv = hub_bt_identity_json_id(cJSON_GetObjectItemCaseSensitive(item, "btVendorId"), &vid);
            int rp = hub_bt_identity_json_id(cJSON_GetObjectItemCaseSensitive(item, "btProductId"), &pid);
            int rn = hub_bt_identity_json_name(cJSON_GetObjectItemCaseSensitive(item, "btName"), name, sizeof(name));
            bt_identity_entry_t *e = NULL;
            for (int i = 0; i < BT_IDENTITY_MAX; i++) {
                if (s_entries[i].used && memcmp(s_entries[i].addr, addr, 6) == 0) {
                    e = &s_entries[i];
                    break;
                }
            }
            if (!e) {
                for (int i = 0; i < BT_IDENTITY_MAX; i++) {
                    if (!s_entries[i].used) {
                        e = &s_entries[i];
                        break;
                    }
                }
            }
            if (!e) continue;
            memset(e, 0, sizeof(*e));
            e->used = true;
            memcpy(e->addr, addr, 6);
            if (rv > 0) {
                e->has_vendor = true;
                e->vendor_id = vid;
            }
            if (rp > 0) {
                e->has_product = true;
                e->product_id = pid;
            }
            if (rn > 0) {
                e->has_name = true;
                snprintf(e->name, sizeof(e->name), "%s", name);
            }
        }
    }
    cJSON_Delete(root);
}

/* The file is read again when config_store has saved a new devices.json (a new file: another
 * inode, size or modification time), so a setting changed in the WebUI is served at the next
 * connect without restarting hub_btstack */
static void refresh(void) {
    if (!s_path[0]) return;
    struct stat st;
    bool ok = stat(s_path, &st) == 0;
    if (ok && s_loaded && s_stat_ok && st.st_dev == s_dev && st.st_ino == s_ino &&
        st.st_size == s_size && st.st_mtime == s_mtime) {
        return;
    }
    s_loaded = true;
    s_stat_ok = ok;
    if (ok) {
        s_dev = st.st_dev;
        s_ino = st.st_ino;
        s_size = st.st_size;
        s_mtime = st.st_mtime;
        read_devices_file();
    } else {
        memset(s_entries, 0, sizeof(s_entries));
    }
}

void bt_identity_load(const char *path) {
    bt_identity_clear();
    if (!path || !path[0]) return;
    snprintf(s_path, sizeof(s_path), "%s", path);
    refresh();
}

bool bt_identity_for(const char *addr, const bt_identity_t *in, bt_identity_t *out) {
    bt_identity_defaults(out);
    if (in) *out = *in;
    if (!s_path[0]) bt_identity_load(BT_IDENTITY_DEVICES_FILE);
    else refresh();
    uint8_t a[6];
    if (!addr || !parse_addr(addr, a)) return false;
    for (int i = 0; i < BT_IDENTITY_MAX; i++) {
        const bt_identity_entry_t *e = &s_entries[i];
        if (!e->used || memcmp(e->addr, a, 6) != 0) continue;
        if (e->has_vendor) out->vendor_id = e->vendor_id;
        if (e->has_product) out->product_id = e->product_id;
        if (e->has_name) snprintf(out->name, sizeof(out->name), "%s", e->name);
        return true;
    }
    return false;
}
