/*
 * The remote maps and the web remote layouts are read below REMOTE_MAP_FILE_MAX (remote_slots.h).
 * Before, hub_rf and hub_btstack loaded them up to 500000 bytes, and the slot copy to a remote
 * without a screen, the Bluetooth pair and unpair and tools/migrate_hub_configs.py wrote them
 * indented: a Hub updated from then can hold a map over the limit only because of its
 * indentation (about 1.7 times the compact size). hub_daemon rewrites such a file compact at its
 * start, so the remote keeps its bindings after the update. A file that does not fit even compact
 * is left as it is and logged: the Hub does not load it (GET /api/rf-mapping answers 500).
 *
 * Cheap when there is nothing to do: one stat() per file.
 */
#include "remote_map_compact.h"
#include "remote_slots.h"
#include "atomic_file.h"
#include "cJSON.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

/* What hub_rf and hub_btstack took before (hub_rf below it, hub_btstack up to it; GET
 * /api/ui-remote-layout served the layouts only up to 262144 bytes): a larger file was never
 * loaded, so it is not read here either */
#define REMOTE_MAP_OLD_READ_MAX 500000

static void mlog(remote_map_compact_log_fn log_fn, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void mlog(remote_map_compact_log_fn log_fn, const char *fmt, ...) {
    char buf[384];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (log_fn) log_fn(buf);
    else printf("[!] %s\n", buf);
}

int remote_map_compact_file(const char *path, remote_map_compact_log_fn log_fn) {
    struct stat st;
    if (!path || stat(path, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < REMOTE_MAP_FILE_MAX) return 0;
    long sz = (long)st.st_size;
    if (sz > REMOTE_MAP_OLD_READ_MAX) {
        mlog(log_fn, "%s is %ld bytes: the Hub reads it only below %d bytes and does not load it; "
             "left as it is (make it smaller and restore it)", path, sz, REMOTE_MAP_FILE_MAX);
        return -1;
    }
    char *buf = (char *)malloc((size_t)sz + 1);
    FILE *f = buf ? fopen(path, "rb") : NULL;
    size_t rd = f ? fread(buf, 1, (size_t)sz, f) : 0;
    if (f) fclose(f);
    if (!f || rd != (size_t)sz) {
        free(buf);
        mlog(log_fn, "%s (%ld bytes) could not be read: left as it is", path, sz);
        return -1;
    }
    buf[rd] = '\0';
    cJSON *j = cJSON_Parse(buf); /* as hub_rf and hub_btstack parse it: text after the map is ignored */
    free(buf);
    char *out = j ? cJSON_PrintUnformatted(j) : NULL;
    cJSON_Delete(j);
    if (!out) {
        mlog(log_fn, "%s (%ld bytes) is not valid JSON: left as it is", path, sz);
        return -1;
    }
    size_t len = strlen(out);
    if (len >= REMOTE_MAP_FILE_MAX) {
        mlog(log_fn, "%s is %ld bytes, %lu compact: the Hub reads it only below %d bytes and does not "
             "load it; left as it is (make it smaller and restore it)", path, sz, (unsigned long)len,
             REMOTE_MAP_FILE_MAX);
        cJSON_free(out);
        return -1;
    }
    int rc = atomic_file_write(path, out, len);
    cJSON_free(out);
    if (rc != 0) {
        mlog(log_fn, "%s (%ld bytes) could not be rewritten compact (flash full?): left as it is", path, sz);
        return -1;
    }
    mlog(log_fn, "%s rewritten compact, %ld to %lu bytes: the Hub reads it only below %d bytes", path, sz,
         (unsigned long)len, REMOTE_MAP_FILE_MAX);
    return 1;
}

void remote_maps_compact_stored(const char *harmony_dir, remote_map_compact_log_fn log_fn) {
    if (!harmony_dir) return;
    char path[512];
    for (int slot = 1; slot <= REMOTE_SLOT_MAX; slot++) {
        snprintf(path, sizeof(path), "%s/remote_slot%d_map.json", harmony_dir, slot);
        remote_map_compact_file(path, log_fn);
    }
    snprintf(path, sizeof(path), "%s/bt_remote_map.json", harmony_dir);
    remote_map_compact_file(path, log_fn);
    snprintf(path, sizeof(path), "%s/web_remote_layouts.json", harmony_dir);
    remote_map_compact_file(path, log_fn);
}
