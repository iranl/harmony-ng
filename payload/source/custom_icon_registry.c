#define _GNU_SOURCE
#include "custom_icon_registry.h"
#include "rf_sync.h"
#include "cJSON.h"
#include "atomic_file.h"
#include "icon_pack.h"
#include "icon_trim.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <unistd.h>
#include <pthread.h>

static const char *get_registry_file(void) {
    const char *env = getenv("HARMONY_DATA_DIR");
    if (env && env[0]) {
        static char s_reg[512];
        snprintf(s_reg, sizeof(s_reg), "%s/custom_icons_registry.json", env);
        return s_reg;
    }
    if (access("/data/harmony", W_OK) != 0) {
        static char s_tmp[512];
        const char *t = getenv("TMPDIR");
        if (!t || !t[0]) t = "/tmp";
        snprintf(s_tmp, sizeof(s_tmp), "%s/custom_icons_registry.json", t);
        return s_tmp;
    }
    return "/data/harmony/custom_icons_registry.json";
}

#define REGISTRY_FILE       get_registry_file()

static pthread_mutex_t s_reg_lock = PTHREAD_MUTEX_INITIALIZER;

static void normalize_name(const char *raw, char *out, size_t out_len) {
    if (!raw || !out || out_len == 0) return;
    const char *slash = strrchr(raw, '/');
    const char *base = slash ? slash + 1 : raw;
    size_t i = 0;
    for (; i < out_len - 1 && base[i]; i++) {
        out[i] = (char)tolower((unsigned char)base[i]);
    }
    out[i] = '\0';
    char *dot = strrchr(out, '.');
    if (dot && strcmp(dot, ".png") == 0) {
        *dot = '\0';
    }
}

static cJSON *load_json_file(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0 || sz > 262144) { fclose(f); return NULL; }
    char *buf = (char *)malloc(sz + 1);
    if (!buf) { fclose(f); return NULL; }
    size_t n = fread(buf, 1, sz, f);
    buf[n] = '\0';
    fclose(f);
    cJSON *root = cJSON_Parse(buf);
    free(buf);
    return root;
}

static void save_json_file_atomic(const char *path, cJSON *root) {
    if (!path || !root) return;
    char *txt = cJSON_PrintUnformatted(root);
    if (!txt) return;
    if (atomic_file_write_str(path, txt) != 0) {
        fprintf(stderr, "[-] Could not save %s (flash full?)\n", path);
    }
    free(txt);
}

uint16_t custom_icon_registry_get_id(const char *icon_name) {
    if (!icon_name || !icon_name[0]) return 0;
    char norm[80] = {0};
    normalize_name(icon_name, norm, sizeof(norm));
    if (!norm[0]) return 0;

    pthread_mutex_lock(&s_reg_lock);
    cJSON *root = load_json_file(REGISTRY_FILE);
    if (!root) {
        root = cJSON_CreateObject();
        cJSON_AddNumberToObject(root, "next_id", CUSTOM_ICON_BASE_ID);
        cJSON_AddItemToObject(root, "icons", cJSON_CreateObject());
    }

    cJSON *icons = cJSON_GetObjectItem(root, "icons");
    if (!icons) {
        icons = cJSON_CreateObject();
        cJSON_AddItemToObject(root, "icons", icons);
    }

    cJSON *item = cJSON_GetObjectItem(icons, norm);
    uint16_t id = 0;
    if (item && cJSON_IsNumber(item)) {
        id = (uint16_t)item->valueint;
    } else {
        cJSON *j_next = cJSON_GetObjectItem(root, "next_id");
        int next_id = (j_next && cJSON_IsNumber(j_next)) ? j_next->valueint : CUSTOM_ICON_BASE_ID;
        if (next_id < CUSTOM_ICON_BASE_ID || next_id > 0xFFFF) next_id = CUSTOM_ICON_BASE_ID;
        id = (uint16_t)next_id;

        cJSON_AddNumberToObject(icons, norm, id);
        cJSON_DeleteItemFromObject(root, "next_id");
        cJSON_AddNumberToObject(root, "next_id", next_id + 1);
        save_json_file_atomic(REGISTRY_FILE, root);
        printf("[+] Registered custom icon '%s' -> ID 0x%04X (%u)\n", norm, id, id);
    }

    cJSON_Delete(root);
    pthread_mutex_unlock(&s_reg_lock);
    return id;
}


/* Icons uploaded to the Hub come first, then the stock images: from the packed icon archive
   (*in_pack set, out_path gets the name in it) or extracted from the icon archive into /tmp.
   uploaded_only skips the stock images. */
static bool locate_custom_icon_file(const char *norm, char *out_path, size_t out_len, bool uploaded_only,
                                    bool *in_pack) {
    if (in_pack) *in_pack = false;
    if (!norm || !norm[0]) return false;
    const char *paths[] = {
        "/data/harmony/custom_icons/%s.png",
        "/data/harmony/custom_icons/%s",
        "/data/harmony/custom_icons/custom_%s.png",
        "/data/harmony/custom_icons/custom_%s",
        HARMONY_TMP_WWW "/assets/icons/%s.png",
        HARMONY_TMP_WWW "/assets/icons/%s",
        "/cache/www/assets/icons/%s.png",
        "/cache/www/assets/icons/%s",
        ICON_TRIM_STOCK_DIR "/%s.png",
        ICON_TRIM_STOCK_DIR "/%s",
        NULL
    };
    const int uploaded_paths = 4;
    for (int i = 0; paths[i] && (!uploaded_only || i < uploaded_paths); i++) {
        char candidate[256];
        if (i == uploaded_paths) {
            for (int k = 0; k < 2; k++) {
                snprintf(candidate, sizeof(candidate), k == 0 ? "%s.png" : "%s", norm);
                if (icon_pack_has(candidate)) {
                    if (out_path && out_len > 0) snprintf(out_path, out_len, "%s", candidate);
                    if (in_pack) *in_pack = true;
                    return true;
                }
            }
        }
        snprintf(candidate, sizeof(candidate), paths[i], norm);
        if (access(candidate, R_OK) == 0) {
            if (out_path && out_len > 0) {
                strncpy(out_path, candidate, out_len - 1);
                out_path[out_len - 1] = '\0';
            }
            return true;
        }
    }
    return false;
}

bool custom_icon_registry_has_file(const char *icon_name) {
    if (!icon_name || !icon_name[0]) return false;
    char norm[80] = {0};
    normalize_name(icon_name, norm, sizeof(norm));
    if (!norm[0]) return false;
    return locate_custom_icon_file(norm, NULL, 0, false, NULL);
}

bool custom_icon_registry_has_uploaded_file(const char *icon_name) {
    if (!icon_name || !icon_name[0]) return false;
    char norm[80] = {0};
    normalize_name(icon_name, norm, sizeof(norm));
    if (!norm[0]) return false;
    return locate_custom_icon_file(norm, NULL, 0, true, NULL);
}

int custom_icon_registry_sync_remote(uint8_t target_slot, uint16_t custom_id, const char *icon_name) {
    if (custom_id < CUSTOM_ICON_BASE_ID || !icon_name || !icon_name[0]) return -1;
    if (target_slot < 1 || target_slot > MAX_PAIRED_REMOTES) target_slot = 1;

    char norm[80] = {0};
    normalize_name(icon_name, norm, sizeof(norm));
    if (!norm[0]) return -1;

    pthread_mutex_lock(&s_reg_lock);

    /* Locate custom PNG on Hub */
    char candidate[256] = {0};
    bool in_pack = false;
    bool found = locate_custom_icon_file(norm, candidate, sizeof(candidate), false, &in_pack);

    /* A stock icon of the packed archive goes to the RF sender as a file of its own in /tmp,
     * removed after the transfer */
    char pack_name[256] = {0};
    if (found && in_pack) {
        snprintf(pack_name, sizeof(pack_name), "%s", candidate);
        size_t len = 0;
        unsigned char *data = icon_pack_read(pack_name, &len);
        snprintf(candidate, sizeof(candidate), "/tmp/icon_push.XXXXXX");
        int fd = data ? mkstemp(candidate) : -1;
        found = fd >= 0 && write(fd, data, len) == (ssize_t)len;
        if (fd >= 0) close(fd);
        if (fd >= 0 && !found) unlink(candidate);
        free(data);
    }

    if (!found) {
        pthread_mutex_unlock(&s_reg_lock);
        printf("[-] Custom icon file not found on Hub for '%s'\n", norm);
        return -1;
    }

    char id_str[16];
    snprintf(id_str, sizeof(id_str), "%u", (unsigned int)custom_id);

    printf("[*] Syncing custom icon '%s' (%s) with remote slot %u as %s.png...\n",
           norm, pack_name[0] ? pack_name : candidate, (unsigned int)target_slot, id_str);
    int res = rf_push_custom_icon_file((int)target_slot, candidate, id_str);
    if (pack_name[0]) unlink(candidate);
    if (res == 0) {
        printf("[+] Custom icon %s.png in sync with slot %u\n", id_str, (unsigned int)target_slot);
    } else {
        printf("[-] Failed to transfer custom icon %s.png to slot %u\n", id_str, (unsigned int)target_slot);
    }

    pthread_mutex_unlock(&s_reg_lock);
    return res;
}
