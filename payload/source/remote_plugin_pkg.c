#include "remote_plugin_pkg.h"
#include "cJSON.h"

#include <dirent.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define SET_ERR(...) do { if (err && err_sz) snprintf(err, err_sz, __VA_ARGS__); } while (0)

const char *rpkg_err_text(int code) {
    switch (code) {
        case 0: return "ok";
        case RF_PLUGIN_ERR_ARCHIVE: return "not a valid package archive";
        case RF_PLUGIN_ERR_MANIFEST: return "manifest.json missing or wrong";
        case RF_PLUGIN_ERR_BAD_ID: return "invalid plugin id";
        case RF_PLUGIN_ERR_RESERVED: return "the name of a built-in theme";
        case RF_PLUGIN_ERR_NEEDS: return "the theme needs a feature this remote lacks";
        case RF_PLUGIN_ERR_FILES: return "a file of the package failed its check";
        case RF_PLUGIN_ERR_SPACE: return "not enough space on the remote";
        case RF_PLUGIN_ERR_TYPE: return "this remote does not install this type of plugin";
        case RF_PLUGIN_ERR_API: return "made for a newer plugin or theme API";
        case RF_PLUGIN_ERR_NOT_FOUND: return "not installed";
        case RF_PLUGIN_ERR_BUSY: return "busy";
        case RF_PLUGIN_ERR_CHECK: return "the app did not start its check";
        case RF_PLUGIN_ERR_IO: return "a write failed on the remote";
        case RF_PLUGIN_ERR_PLATFORM: return "built for another platform or C library";
        default: return "unknown error";
    }
}

int rpkg_parse_version(const char *s, uint8_t out[3]) {
    unsigned a, b, c;
    char tail;
    if (!s || sscanf(s, "%u.%u.%u%c", &a, &b, &c, &tail) != 3) return -1;
    if (a > 255 || b > 255 || c > 255) return -1;
    if (out) { out[0] = (uint8_t)a; out[1] = (uint8_t)b; out[2] = (uint8_t)c; }
    return 0;
}

int rpkg_rel_path_ok(const char *p) {
    if (!p || !p[0] || p[0] == '/' || strlen(p) > 96) return 0;
    const char *c = p;
    while (*c) {
        size_t len = strcspn(c, "/");
        if (len == 0) return 0;                                  /* "//" */
        if (c[0] == '.') return 0;                               /* ".", "..", hidden names */
        for (size_t i = 0; i < len; i++) {
            char ch = c[i];
            if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') ||
                  ch == '.' || ch == '_' || ch == '-')) return 0;
        }
        c += len;
        if (*c == '/' && !*++c) return 0;                     /* a trailing "/" */
    }
    return 1;
}

int rpkg_theme_reserved(const char *id) {
    /* The firmware's own themes, "classic" (drawn without files) and the shared folders. The
     * firmware's bundled themes (aurora, dusk, tide and the original-* variants, a manifest.json
     * with "bundled": true) are plugin themes: a package of the same id updates or replaces
     * them, and they can be removed. So are dark and light, which the firmware no longer ships
     * (an older update left them without manifest.json). "colourful" and "original" stay: the
     * bundled variants take their assets. */
    static const char *const names[] = {
        "classic", "colourful", "original", "icons", "custom", "default",
        "harmony", "logitech", NULL
    };
    if (!id) return 1;
    for (int i = 0; names[i]; i++) {
        if (strcmp(id, names[i]) == 0) return 1;
    }
    return 0;
}

int rpkg_theme_bundled_id(const char *id) {
    /* dark and light: built-in until the firmware stopped shipping them, now catalog plugins */
    static const char *const names[] = {
        "aurora", "dusk", "tide", "original-aurora", "original-dusk", "original-tide", "dark", "light", NULL
    };
    for (int i = 0; id && names[i]; i++) {
        if (strcmp(id, names[i]) == 0) return 1;
    }
    return 0;
}

static const char *json_str(const cJSON *o, const char *key) {
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, key);
    return cJSON_IsString(v) ? v->valuestring : NULL;
}

/* UTF-8 characters of s, or -1 when it is not valid UTF-8 or holds a control character */
static int utf8_chars(const char *s) {
    int n = 0;
    const unsigned char *p = (const unsigned char *)s;
    while (*p) {
        int extra = 0;
        if (*p < 0x20 || *p == 0x7F) return -1;
        else if (*p < 0x80) extra = 0;
        else if ((*p & 0xE0) == 0xC0 && *p >= 0xC2) extra = 1;
        else if ((*p & 0xF0) == 0xE0) extra = 2;
        else if ((*p & 0xF8) == 0xF0 && *p <= 0xF4) extra = 3;
        else return -1;
        p++;
        for (int i = 0; i < extra; i++, p++) {
            if ((*p & 0xC0) != 0x80) return -1;
        }
        n++;
    }
    return n;
}

static unsigned mask_from(const cJSON *arr, const char *const *names, const unsigned *bits, int *bad) {
    unsigned mask = 0;
    const cJSON *v;
    *bad = 0;
    if (!arr) return 0;
    if (!cJSON_IsArray(arr)) { *bad = 1; return 0; }
    cJSON_ArrayForEach(v, arr) {
        int known = 0;
        if (cJSON_IsString(v)) {
            for (int i = 0; names[i]; i++) {
                if (strcmp(v->valuestring, names[i]) == 0) { mask |= bits[i]; known = 1; }
            }
        }
        if (!known) { *bad = 1; return 0; }
    }
    return mask;
}

/* A permission name: lowercase words joined by dots (devices.read, bt.pair, mqtt) */
static int permission_ok(const char *p) {
    size_t n = strlen(p);
    if (n == 0 || n >= 32 || p[0] == '.' || p[n - 1] == '.') return 0;
    for (size_t i = 0; i < n; i++) {
        char c = p[i];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '_')) return 0;
        if (c == '.' && p[i + 1] == '.') return 0;
    }
    return 1;
}

/* "bundled", blanks, ':', blanks and true anywhere in the text (what a grep for it finds) */
static bool bundled_text(const char *json) {
    for (const char *p = strstr(json, "\"bundled\""); p; p = strstr(p + 1, "\"bundled\"")) {
        const char *q = p + 9;
        while (*q == ' ' || *q == '\t' || *q == '\r' || *q == '\n') q++;
        if (*q++ != ':') continue;
        while (*q == ' ' || *q == '\t' || *q == '\r' || *q == '\n') q++;
        if (strncmp(q, "true", 4) == 0) return true;
    }
    return false;
}

int rpkg_parse_manifest(const char *json, rpkg_manifest_t *m, char *err, size_t err_sz) {
    memset(m, 0, sizeof(*m));
    if (!json) { SET_ERR("manifest.json missing"); return RF_PLUGIN_ERR_MANIFEST; }
    cJSON *root = cJSON_Parse(json);
    int rc = RF_PLUGIN_ERR_MANIFEST;
    if (!cJSON_IsObject(root)) { SET_ERR("manifest.json is not a JSON object"); goto out; }

    const char *target = json_str(root, "target");
    if (!target || strcmp(target, "remote") != 0) {
        SET_ERR("manifest.json: \"target\" must be \"remote\"");
        goto out;
    }
    const char *type = json_str(root, "type");
    if (type && strcmp(type, "theme") == 0) m->type = RF_PLUGIN_TYPE_THEME;
    else if (type && strcmp(type, "app") == 0) m->type = RF_PLUGIN_TYPE_APP;
    else { SET_ERR("manifest.json: unknown \"type\" (app or theme)"); rc = RF_PLUGIN_ERR_TYPE; goto out; }

    const cJSON *api = cJSON_GetObjectItemCaseSensitive(root, "api");
    if (!cJSON_IsNumber(api) || api->valueint < 1 || api->valuedouble != api->valueint) {
        SET_ERR("manifest.json: \"api\" must be a whole number from 1");
        goto out;
    }
    m->api = api->valueint;
    if (m->api > RPKG_API) { SET_ERR("manifest.json: api %d is newer than %d", m->api, RPKG_API); rc = RF_PLUGIN_ERR_API; goto out; }

    const char *id = json_str(root, "id");
    if (!rf_plugin_id_valid(id)) {
        SET_ERR("manifest.json: \"id\" must be 1..%d of a-z 0-9 -", RF_PLUGIN_ID_MAX);
        rc = RF_PLUGIN_ERR_BAD_ID;
        goto out;
    }
    snprintf(m->id, sizeof(m->id), "%s", id);
    if (m->type == RF_PLUGIN_TYPE_THEME && rpkg_theme_reserved(id)) {
        SET_ERR("manifest.json: \"%s\" is the name of a built-in theme", id);
        rc = RF_PLUGIN_ERR_RESERVED;
        goto out;
    }

    const char *name = json_str(root, "name");
    int chars = name ? utf8_chars(name) : -1;
    if (chars < 1 || chars > RPKG_NAME_MAX || strlen(name) >= sizeof(m->name)) {
        SET_ERR("manifest.json: \"name\" must be 1..%d characters of UTF-8 text", RPKG_NAME_MAX);
        goto out;
    }
    snprintf(m->name, sizeof(m->name), "%s", name);

    const char *ver = json_str(root, "version");
    if (rpkg_parse_version(ver, m->ver) != 0) { SET_ERR("manifest.json: \"version\" must be x.y.z (0..255 each)"); goto out; }
    snprintf(m->version, sizeof(m->version), "%s", ver);

    const char *minv = json_str(root, "min_harmony_version");
    if (minv) {
        uint8_t tmp[3];
        if (rpkg_parse_version(minv, tmp) != 0) { SET_ERR("manifest.json: \"min_harmony_version\" must be x.y.z"); goto out; }
        snprintf(m->min_harmony_version, sizeof(m->min_harmony_version), "%s", minv);
    }

    m->bundled = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(root, "bundled"));
    if (m->bundled && m->type != RF_PLUGIN_TYPE_THEME) { SET_ERR("manifest.json: only a theme can be bundled"); goto out; }
    /* a firmware update keeps or replaces a theme folder by grepping its manifest for
     * "bundled": true (RPLUGIN_OTA_THEME_SYNC_SH): the text appears nowhere but as that mark */
    if (!m->bundled && bundled_text(json)) {
        SET_ERR("manifest.json: \"bundled\": true is only the firmware's own mark");
        goto out;
    }

    if (m->type == RF_PLUGIN_TYPE_THEME) {
        const cJSON *ta = cJSON_GetObjectItemCaseSensitive(root, "theme_api");
        m->theme_api = 1;
        if (ta) {
            if (!cJSON_IsNumber(ta) || ta->valueint < 1 || ta->valuedouble != ta->valueint) {
                SET_ERR("manifest.json: \"theme_api\" must be a whole number from 1");
                goto out;
            }
            m->theme_api = ta->valueint;
        }
        if (m->theme_api > RF_REMOTE_THEME_API) {
            SET_ERR("manifest.json: theme_api %d is newer than %d", m->theme_api, RF_REMOTE_THEME_API);
            rc = RF_PLUGIN_ERR_API;
            goto out;
        }
        if (cJSON_GetObjectItemCaseSensitive(root, "entrypoint") || cJSON_GetObjectItemCaseSensitive(root, "permissions")) {
            SET_ERR("manifest.json: a theme has no entrypoint and no permissions");
            goto out;
        }
    } else {
        const char *ep = json_str(root, "entrypoint");
        if (!rpkg_rel_path_ok(ep) || strncmp(ep, "bin/", 4) != 0 || strlen(ep) >= sizeof(m->entrypoint)) {
            SET_ERR("manifest.json: \"entrypoint\" must be a file in bin/");
            goto out;
        }
        snprintf(m->entrypoint, sizeof(m->entrypoint), "%s", ep);
        const char *plat = json_str(root, "platform");
        if (!plat || strlen(plat) >= sizeof(m->platform)) { SET_ERR("manifest.json: \"platform\" missing"); goto out; }
        snprintf(m->platform, sizeof(m->platform), "%s", plat);
        const char *libc = json_str(root, "libc");
        if (libc) {
            uint8_t tmp[3];
            if (strcmp(libc, "static") != 0 && rpkg_parse_version(libc, tmp) != 0) {
                SET_ERR("manifest.json: \"libc\" must be \"static\" or a uClibc-ng version");
                goto out;
            }
            snprintf(m->libc, sizeof(m->libc), "%s", libc);
        } else {
            snprintf(m->libc, sizeof(m->libc), "static");
        }
        const cJSON *mem = cJSON_GetObjectItemCaseSensitive(root, "memory_kb");
        m->memory_kb = RPKG_MEMORY_KB_DEFAULT;
        if (mem) {
            if (!cJSON_IsNumber(mem) || mem->valuedouble < 256 || mem->valuedouble > RPKG_MEMORY_KB_MAX ||
                mem->valuedouble != mem->valueint) {
                SET_ERR("manifest.json: \"memory_kb\" must be 256..%d", RPKG_MEMORY_KB_MAX);
                goto out;
            }
            m->memory_kb = (unsigned)mem->valueint;
        }
        static const char *const entry_names[] = { "apps", "settings", "device", "activity", NULL };
        static const unsigned entry_bits[] = { RPKG_ENTRY_APPS, RPKG_ENTRY_SETTINGS, RPKG_ENTRY_DEVICE, RPKG_ENTRY_ACTIVITY };
        int bad = 0;
        const cJSON *entries = cJSON_GetObjectItemCaseSensitive(root, "entries");
        m->entries = entries ? mask_from(entries, entry_names, entry_bits, &bad) : RPKG_ENTRY_APPS;
        if (bad || !m->entries) { SET_ERR("manifest.json: \"entries\": apps, settings, device, activity"); goto out; }
        static const char *const key_names[] = { "dpad", "ok", "back", "digits", "media", "colours", "channel", "touch", NULL };
        static const unsigned key_bits[] = { RPKG_KEY_DPAD, RPKG_KEY_OK, RPKG_KEY_BACK, RPKG_KEY_DIGITS,
                                             RPKG_KEY_MEDIA, RPKG_KEY_COLOURS, RPKG_KEY_CHANNEL, RPKG_KEY_TOUCH };
        m->keys = mask_from(cJSON_GetObjectItemCaseSensitive(root, "keys"), key_names, key_bits, &bad);
        if (bad) { SET_ERR("manifest.json: \"keys\": dpad, ok, back, digits, media, colours, channel, touch"); goto out; }
        const char *draw = json_str(root, "draw");
        if (!draw || strcmp(draw, "canvas") == 0) m->draw = RPKG_DRAW_CANVAS;
        else if (strcmp(draw, "view") == 0) m->draw = RPKG_DRAW_VIEW;
        else { SET_ERR("manifest.json: \"draw\" must be canvas or view"); goto out; }
        const cJSON *perms = cJSON_GetObjectItemCaseSensitive(root, "permissions");
        if (perms && !cJSON_IsArray(perms)) { SET_ERR("manifest.json: \"permissions\" must be a list"); goto out; }
        const cJSON *p;
        cJSON_ArrayForEach(p, perms) {
            if (!cJSON_IsString(p) || !permission_ok(p->valuestring)) {
                SET_ERR("manifest.json: a permission is not a name like devices.read");
                goto out;
            }
            if (m->permission_count == RPKG_PERMISSIONS_MAX) { SET_ERR("manifest.json: more than %d permissions", RPKG_PERMISSIONS_MAX); goto out; }
            snprintf(m->permissions[m->permission_count++], sizeof(m->permissions[0]), "%s", p->valuestring);
        }
    }
    rc = 0;
out:
    cJSON_Delete(root);
    return rc;
}

static char *read_small(const char *path, size_t max, size_t *len_out) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    long sz = ftell(f);
    if (sz < 0 || (size_t)sz > max) { fclose(f); return NULL; }
    rewind(f);
    char *buf = malloc((size_t)sz + 1);
    if (buf && fread(buf, 1, (size_t)sz, f) != (size_t)sz) { free(buf); buf = NULL; }
    fclose(f);
    if (buf) {
        buf[sz] = '\0';
        if (len_out) *len_out = (size_t)sz;
    }
    return buf;
}

int rpkg_read_manifest(const char *dir, rpkg_manifest_t *m, char *err, size_t err_sz) {
    char path[256];
    snprintf(path, sizeof(path), "%s/manifest.json", dir);
    char *json = read_small(path, RPKG_MAX_JSON, NULL);
    int rc = rpkg_parse_manifest(json, m, err, err_sz);
    free(json);
    return rc;
}

int rpkg_png_size(const char *path, unsigned *w, unsigned *h) {
    static const unsigned char sig[8] = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n' };
    unsigned char b[24];
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    size_t n = fread(b, 1, sizeof(b), f);
    fclose(f);
    if (n != sizeof(b) || memcmp(b, sig, 8) != 0 || memcmp(b + 12, "IHDR", 4) != 0) return -1;
    *w = (unsigned)b[16] << 24 | (unsigned)b[17] << 16 | (unsigned)b[18] << 8 | b[19];
    *h = (unsigned)b[20] << 24 | (unsigned)b[21] << 16 | (unsigned)b[22] << 8 | b[23];
    return 0;
}

int rpkg_faa_ok(const char *path) {
    size_t size = 0;
    unsigned char *file = (unsigned char *)read_small(path, RPKG_MAX_FONT, &size);
    const size_t head = 4 + 2 + 4, glyphs = 95 * 7;
    int ok = 0;
    if (file && size >= head + glyphs && memcmp(file, "FAA1", 4) == 0) {
        uint32_t data_len = file[6] | file[7] << 8 | (uint32_t)file[8] << 16 | (uint32_t)file[9] << 24;
        ok = data_len <= size - head - glyphs && file[4] > 0 && file[4] <= 96 && file[5] <= file[4];
        for (int i = 0; ok && i < 95; i++) {
            const unsigned char *r = file + head + i * 7;
            uint32_t off = (uint32_t)(r[5] | r[6] << 8);
            if (r[0] && r[1] && off + (uint32_t)r[0] * r[1] > data_len) ok = 0;
        }
    }
    free(file);
    return ok;
}

static int ends_with(const char *s, const char *suffix) {
    size_t a = strlen(s), b = strlen(suffix);
    return a >= b && strcmp(s + a - b, suffix) == 0;
}

typedef struct {
    int count;
    uint64_t total;
    char *err;
    size_t err_sz;
} walk_t;

static int walk(const char *root, const char *rel, int depth, walk_t *w) {
    char *err = w->err;
    size_t err_sz = w->err_sz;
    char path[320];
    snprintf(path, sizeof(path), "%s%s%s", root, rel[0] ? "/" : "", rel);
    DIR *d = opendir(path);
    if (!d) { SET_ERR("cannot read %s", rel[0] ? rel : "the package"); return RF_PLUGIN_ERR_FILES; }
    struct dirent *e;
    int rc = 0;
    while (!rc && (e = readdir(d)) != NULL) {
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
        char sub[160];
        int n = snprintf(sub, sizeof(sub), "%s%s%s", rel, rel[0] ? "/" : "", e->d_name);
        if (n <= 0 || (size_t)n >= sizeof(sub) || !rpkg_rel_path_ok(sub)) {
            SET_ERR("file name not allowed: %s", e->d_name);
            rc = RF_PLUGIN_ERR_FILES;
            break;
        }
        if (++w->count > RPKG_MAX_FILES) {
            SET_ERR("more than %d files", RPKG_MAX_FILES);
            rc = RF_PLUGIN_ERR_FILES;
            break;
        }
        char full[320];
        snprintf(full, sizeof(full), "%s/%s", root, sub);
        struct stat st;
        if (lstat(full, &st) != 0) { SET_ERR("cannot read %s", sub); rc = RF_PLUGIN_ERR_FILES; break; }
        if (S_ISDIR(st.st_mode)) {
            if (depth >= RPKG_MAX_DEPTH) { SET_ERR("folders nested deeper than %d", RPKG_MAX_DEPTH); rc = RF_PLUGIN_ERR_FILES; break; }
            rc = walk(root, sub, depth + 1, w);
            continue;
        }
        if (!S_ISREG(st.st_mode) || st.st_nlink > 1) {
            SET_ERR("%s is not a plain file", sub);
            rc = RF_PLUGIN_ERR_ARCHIVE;
            break;
        }
        w->total += (uint64_t)st.st_size;
        if (w->total > RPKG_MAX_UNPACKED) {
            SET_ERR("larger than %u KB unpacked", RPKG_MAX_UNPACKED / 1024);
            rc = RF_PLUGIN_ERR_FILES;
            break;
        }
        if (ends_with(sub, ".png")) {
            unsigned pw = 0, ph = 0;
            if (rpkg_png_size(full, &pw, &ph) != 0 || pw == 0 || ph == 0 ||
                pw > RPKG_MAX_PNG_W || ph > RPKG_MAX_PNG_H) {
                SET_ERR("%s: not a PNG of at most %dx%d", sub, RPKG_MAX_PNG_W, RPKG_MAX_PNG_H);
                rc = RF_PLUGIN_ERR_FILES;
            }
        } else if (ends_with(sub, ".faa")) {
            if (!rpkg_faa_ok(full)) { SET_ERR("%s: not a font the remote can read", sub); rc = RF_PLUGIN_ERR_FILES; }
        } else if (ends_with(sub, ".json")) {
            char *txt = read_small(full, RPKG_MAX_JSON, NULL);
            cJSON *j = txt ? cJSON_Parse(txt) : NULL;
            if (!j) { SET_ERR("%s: not JSON, or larger than %d KB", sub, RPKG_MAX_JSON / 1024); rc = RF_PLUGIN_ERR_FILES; }
            else if (strncmp(sub, "locale/", 7) == 0 && strlen(txt) >= RPKG_MAX_LOCALE) {
                SET_ERR("%s: larger than %d KB", sub, RPKG_MAX_LOCALE / 1024);
                rc = RF_PLUGIN_ERR_FILES;
            }
            cJSON_Delete(j);
            free(txt);
        }
    }
    closedir(d);
    return rc;
}

/* A file theme.json names: a safe path to a plain file of the package */
static int theme_file_ok(const char *dir, const char *rel, const char *suffix) {
    if (!rpkg_rel_path_ok(rel) || (suffix && !ends_with(rel, suffix))) return 0;
    char full[320];
    snprintf(full, sizeof(full), "%s/%s", dir, rel);
    struct stat st;
    return lstat(full, &st) == 0 && S_ISREG(st.st_mode);
}

static int check_theme_json(const char *dir, const char *id, char *err, size_t err_sz) {
    char path[320];
    snprintf(path, sizeof(path), "%s/theme.json", dir);
    char *txt = read_small(path, RPKG_MAX_JSON, NULL);
    cJSON *root = txt ? cJSON_Parse(txt) : NULL;
    free(txt);
    int rc = RF_PLUGIN_ERR_FILES;
    if (!cJSON_IsObject(root)) { SET_ERR("theme.json missing or not a JSON object"); goto out; }
    const char *assets = json_str(root, "assets");
    /* the fonts and icons of another theme: a built-in theme with files (always there, never
     * removed) or its own; not "classic" (drawn without files), nor the other reserved names
     * (shared folders such as icons, names that are no theme) */
    static const char *const builtin_assets[] = { "colourful", "original", NULL };
    bool builtin = false;
    for (int i = 0; assets && builtin_assets[i]; i++) builtin = builtin || strcmp(assets, builtin_assets[i]) == 0;
    if (assets && strcmp(assets, id) != 0 && !builtin) {
        SET_ERR("theme.json: \"assets\" may name only a built-in theme (colourful, original)");
        goto out;
    }
    int own_assets = !assets || strcmp(assets, id) == 0;
    static const char *const font_groups[] = { "fonts", "fonts_large", NULL };
    for (int g = 0; font_groups[g]; g++) {
        const cJSON *fonts = cJSON_GetObjectItemCaseSensitive(root, font_groups[g]);
        if (!fonts) continue;
        if (!cJSON_IsObject(fonts)) { SET_ERR("theme.json: \"%s\" must be an object", font_groups[g]); goto out; }
        const cJSON *f;
        cJSON_ArrayForEach(f, fonts) {
            if (!cJSON_IsString(f) || !rpkg_rel_path_ok(f->valuestring) || !ends_with(f->valuestring, ".faa")) {
                SET_ERR("theme.json: font %s is not a .faa file of the package", f->string ? f->string : "?");
                goto out;
            }
            if (own_assets && !theme_file_ok(dir, f->valuestring, ".faa")) {
                SET_ERR("theme.json: font %s is missing", f->valuestring);
                goto out;
            }
        }
    }
    const char *wall = json_str(root, "wallpaper");
    if (wall && strcmp(wall, "none") != 0) {
        if (!rpkg_rel_path_ok(wall) || !ends_with(wall, ".png")) {
            SET_ERR("theme.json: \"wallpaper\" must be a .png of the package or none");
            goto out;
        }
        if (own_assets && !theme_file_ok(dir, wall, ".png")) {
            /* a variant may take the wallpaper of its assets theme */
            SET_ERR("theme.json: wallpaper %s is missing", wall);
            goto out;
        }
    }
    const cJSON *needs = cJSON_GetObjectItemCaseSensitive(root, "needs");
    if (needs) {
        const cJSON *n;
        if (!cJSON_IsArray(needs)) { SET_ERR("theme.json: \"needs\" must be a list"); goto out; }
        cJSON_ArrayForEach(n, needs) {
            if (!cJSON_IsString(n) || !permission_ok(n->valuestring)) {
                SET_ERR("theme.json: \"needs\" holds names like rows.flat");
                goto out;
            }
        }
    }
    rc = 0;
out:
    cJSON_Delete(root);
    return rc;
}

int rpkg_check_tree(const char *dir, const rpkg_manifest_t *m, uint64_t *total, char *err, size_t err_sz) {
    if (m->bundled) {
        /* only the firmware ships "bundled": a firmware update replaces such a folder */
        SET_ERR("manifest.json: \"bundled\" is for the firmware's own themes");
        return RF_PLUGIN_ERR_MANIFEST;
    }
    walk_t w = { 0, 0, err, err_sz };
    if (total) *total = 0;
    int rc = walk(dir, "", 0, &w);
    if (rc) return rc;
    if (total) *total = w.total;
    char p[320];
    struct stat st;
    snprintf(p, sizeof(p), "%s/manifest.json", dir);
    if (lstat(p, &st) != 0 || !S_ISREG(st.st_mode)) { SET_ERR("manifest.json missing"); return RF_PLUGIN_ERR_MANIFEST; }
    if (m->type == RF_PLUGIN_TYPE_THEME) return check_theme_json(dir, m->id, err, err_sz);
    snprintf(p, sizeof(p), "%s/%s", dir, m->entrypoint);
    if (lstat(p, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 52) {
        SET_ERR("the entrypoint %s is missing", m->entrypoint);
        return RF_PLUGIN_ERR_FILES;
    }
    return 0;
}

int rpkg_theme_needs(const char *dir, int (*need_ok)(const char *feature), char *missing, size_t missing_sz) {
    if (missing && missing_sz) missing[0] = '\0';
    if (!need_ok) return 0;
    char path[320];
    snprintf(path, sizeof(path), "%s/theme.json", dir);
    char *txt = read_small(path, RPKG_MAX_JSON, NULL);
    cJSON *root = txt ? cJSON_Parse(txt) : NULL;
    free(txt);
    int count = 0;
    const cJSON *n;
    cJSON_ArrayForEach(n, cJSON_GetObjectItemCaseSensitive(root, "needs")) {
        if (!cJSON_IsString(n) || need_ok(n->valuestring)) continue;
        if (missing && missing_sz) {
            size_t used = strlen(missing);
            snprintf(missing + used, missing_sz - used, "%s%s", used ? ", " : "", n->valuestring);
        }
        count++;
    }
    cJSON_Delete(root);
    return count;
}
