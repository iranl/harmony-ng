/* Remote plugin packages: the manifest, ids, reserved theme names and the file checks of
 * remote_plugin_pkg.c (run by the Hub before it sends a package and by the remote before it
 * installs one), and that the radio frames of remote plugins pass rf_is_valid_frame. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "remote_plugin_pkg.h"

static int failures;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)

static char root[128];

static void put(const char *rel, const void *data, size_t len) {
    char p[256];
    snprintf(p, sizeof(p), "%s/%s", root, rel);
    for (char *s = p + strlen(root) + 1; (s = strchr(s, '/')) != NULL; s++) {
        *s = '\0';
        mkdir(p, 0700);
        *s = '/';
    }
    FILE *f = fopen(p, "wb");
    if (!f) { perror(p); exit(1); }
    fwrite(data, 1, len, f);
    fclose(f);
}

static void put_str(const char *rel, const char *s) { put(rel, s, strlen(s)); }

static void png(const char *rel, unsigned w, unsigned h) {
    unsigned char b[33] = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n', 0, 0, 0, 13, 'I', 'H', 'D', 'R' };
    b[16] = (unsigned char)(w >> 24); b[17] = (unsigned char)(w >> 16); b[18] = (unsigned char)(w >> 8); b[19] = (unsigned char)w;
    b[20] = (unsigned char)(h >> 24); b[21] = (unsigned char)(h >> 16); b[22] = (unsigned char)(h >> 8); b[23] = (unsigned char)h;
    put(rel, b, sizeof(b));
}

static void faa(const char *rel) {
    size_t len = 10 + 95 * 7 + 16;
    unsigned char *b = calloc(1, len);
    memcpy(b, "FAA1", 4);
    b[4] = 16; b[5] = 12; b[6] = 16;   /* height 16, ascent 12, 16 data bytes */
    b[10] = 2; b[11] = 8;              /* '!' 2x8 at offset 0 */
    put(rel, b, len);
    free(b);
}

static void clean(void) {
    char cmd[200];
    snprintf(cmd, sizeof(cmd), "rm -rf '%s'", root);
    if (system(cmd) != 0) fprintf(stderr, "cleanup failed\n");
    mkdir(root, 0700);
}

static const char *THEME = "{\"target\":\"remote\",\"type\":\"theme\",\"api\":1,\"id\":\"neon\",\"name\":\"Neon\",\"version\":\"1.2.3\"}";

static int check(rpkg_manifest_t *m, char *err, size_t sz) {
    int rc = rpkg_read_manifest(root, m, err, sz);
    if (rc) return rc;
    uint64_t total = 0;
    return rpkg_check_tree(root, m, &total, err, sz);
}

static int need_none(const char *f) { return strcmp(f, "rows.flat") == 0; }

int main(void) {
    char err[192];
    rpkg_manifest_t m;
    snprintf(root, sizeof(root), "/tmp/test_rpkg_%d", (int)getpid());
    clean();

    /* ids */
    CHECK(rf_plugin_id_valid("neon"));
    CHECK(rf_plugin_id_valid("a-b-9"));
    CHECK(rf_plugin_id_valid("abcdefghijklmnop"));
    CHECK(!rf_plugin_id_valid("abcdefghijklmnopq"));
    CHECK(!rf_plugin_id_valid(""));
    CHECK(!rf_plugin_id_valid("-a"));
    CHECK(!rf_plugin_id_valid("a-"));
    CHECK(!rf_plugin_id_valid("Neon"));
    CHECK(!rf_plugin_id_valid("a/b"));
    CHECK(!rf_plugin_id_valid("a.b"));
    CHECK(!rf_plugin_id_valid(NULL));

    /* reserved theme names and versions, paths */
    CHECK(rpkg_theme_reserved("classic") && rpkg_theme_reserved("colourful") && rpkg_theme_reserved("original"));
    CHECK(rpkg_theme_reserved("icons") && rpkg_theme_reserved("custom"));
    CHECK(!rpkg_theme_reserved("neon"));
    /* the bundled themes are plugin themes: their ids are free for a package */
    CHECK(!rpkg_theme_reserved("aurora") && !rpkg_theme_reserved("original-tide"));
    CHECK(rpkg_theme_bundled_id("aurora") && rpkg_theme_bundled_id("original-tide"));
    CHECK(!rpkg_theme_bundled_id("original") && !rpkg_theme_bundled_id("neon"));
    /* dark and light left the firmware: catalog plugins, replaced and removed like the bundled ones */
    CHECK(!rpkg_theme_reserved("dark") && !rpkg_theme_reserved("light"));
    CHECK(rpkg_theme_bundled_id("dark") && rpkg_theme_bundled_id("light"));
    CHECK(!rpkg_theme_bundled_id("colourful"));
    {
        /* the firmware's copy parses (listed on the remote), a package with "bundled" is refused */
        rpkg_manifest_t bm;
        CHECK(rpkg_parse_manifest("{\"target\":\"remote\",\"type\":\"theme\",\"api\":1,\"id\":\"aurora\","
                                  "\"name\":\"Aurora\",\"version\":\"1.0.0\",\"bundled\":true}", &bm, err, sizeof(err)) == 0);
        CHECK(bm.bundled == 1);
        uint64_t total = 0;
        CHECK(rpkg_check_tree(root, &bm, &total, err, sizeof(err)) == RF_PLUGIN_ERR_MANIFEST);
        CHECK(rpkg_parse_manifest("{\"target\":\"remote\",\"type\":\"app\",\"api\":1,\"id\":\"x\",\"name\":\"X\","
                                  "\"version\":\"1.0.0\",\"bundled\":true}", &bm, err, sizeof(err)) != 0);
        /* the update's grep finds "bundled": true anywhere: nested, it is refused */
        CHECK(rpkg_parse_manifest("{\"target\":\"remote\",\"type\":\"theme\",\"api\":1,\"id\":\"tide\",\"name\":\"T\","
                                  "\"version\":\"1.0.0\",\"theme_api\":1,\"x\":{\"bundled\" :  true}}", &bm, err, sizeof(err)) != 0);
        CHECK(rpkg_parse_manifest("{\"target\":\"remote\",\"type\":\"theme\",\"api\":1,\"id\":\"tide\",\"name\":\"T\","
                                  "\"version\":\"1.0.0\",\"theme_api\":1,\"bundled\":false,\"about\":\"not bundled\"}", &bm, err, sizeof(err)) == 0);
    }
    uint8_t v[3];
    CHECK(rpkg_parse_version("1.2.3", v) == 0 && v[0] == 1 && v[1] == 2 && v[2] == 3);
    CHECK(rpkg_parse_version("1.2", v) != 0);
    CHECK(rpkg_parse_version("1.2.3x", v) != 0);
    CHECK(rpkg_parse_version("256.0.0", v) != 0);
    CHECK(rpkg_rel_path_ok("fonts/body.faa"));
    CHECK(!rpkg_rel_path_ok("../x"));
    CHECK(!rpkg_rel_path_ok("/etc/passwd"));
    CHECK(!rpkg_rel_path_ok("a//b"));
    CHECK(!rpkg_rel_path_ok(".hidden"));
    CHECK(!rpkg_rel_path_ok("a/b/"));
    CHECK(!rpkg_rel_path_ok("a b"));

    /* manifests */
    CHECK(rpkg_parse_manifest(THEME, &m, err, sizeof(err)) == 0);
    CHECK(m.type == RF_PLUGIN_TYPE_THEME && m.theme_api == 1 && !strcmp(m.id, "neon") && m.ver[2] == 3);
    CHECK(rpkg_parse_manifest("{\"type\":\"theme\",\"api\":1,\"id\":\"neon\",\"name\":\"N\",\"version\":\"1.0.0\"}", &m, err, sizeof(err)) == RF_PLUGIN_ERR_MANIFEST);
    CHECK(rpkg_parse_manifest("{\"target\":\"remote\",\"type\":\"skin\",\"api\":1}", &m, err, sizeof(err)) == RF_PLUGIN_ERR_TYPE);
    CHECK(rpkg_parse_manifest("{\"target\":\"remote\",\"type\":\"theme\",\"api\":2,\"id\":\"neon\",\"name\":\"N\",\"version\":\"1.0.0\"}", &m, err, sizeof(err)) == RF_PLUGIN_ERR_API);
    CHECK(rpkg_parse_manifest("{\"target\":\"remote\",\"type\":\"theme\",\"api\":1,\"id\":\"colourful\",\"name\":\"N\",\"version\":\"1.0.0\"}", &m, err, sizeof(err)) == RF_PLUGIN_ERR_RESERVED);
    CHECK(rpkg_parse_manifest("{\"target\":\"remote\",\"type\":\"theme\",\"api\":1,\"id\":\"Bad\",\"name\":\"N\",\"version\":\"1.0.0\"}", &m, err, sizeof(err)) == RF_PLUGIN_ERR_BAD_ID);
    CHECK(rpkg_parse_manifest("{\"target\":\"remote\",\"type\":\"theme\",\"api\":1,\"id\":\"neon\",\"name\":\"\",\"version\":\"1.0.0\"}", &m, err, sizeof(err)) == RF_PLUGIN_ERR_MANIFEST);
    CHECK(rpkg_parse_manifest("{\"target\":\"remote\",\"type\":\"theme\",\"api\":1,\"id\":\"neon\",\"name\":\"N\",\"version\":\"1.0.0\",\"theme_api\":9}", &m, err, sizeof(err)) == RF_PLUGIN_ERR_API);
    CHECK(rpkg_parse_manifest("{\"target\":\"remote\",\"type\":\"theme\",\"api\":1,\"id\":\"neon\",\"name\":\"N\",\"version\":\"1.0.0\",\"entrypoint\":\"bin/x\"}", &m, err, sizeof(err)) == RF_PLUGIN_ERR_MANIFEST);
    /* a dark theme can be a plugin under another id: only the id is reserved */
    CHECK(rpkg_parse_manifest("{\"target\":\"remote\",\"type\":\"theme\",\"api\":1,\"id\":\"dark-plus\",\"name\":\"Dark+\",\"version\":\"1.0.0\"}", &m, err, sizeof(err)) == 0);

    const char *app = "{\"target\":\"remote\",\"type\":\"app\",\"api\":1,\"id\":\"snake\",\"name\":\"Snake\",\"version\":\"1.0.0\","
                      "\"platform\":\"v4-time64\",\"entrypoint\":\"bin/snake\",\"keys\":[\"dpad\",\"ok\",\"back\"],"
                      "\"entries\":[\"apps\",\"activity\"],\"memory_kb\":2048,\"permissions\":[\"devices.read\"]}";
    CHECK(rpkg_parse_manifest(app, &m, err, sizeof(err)) == 0);
    CHECK(m.type == RF_PLUGIN_TYPE_APP && !strcmp(m.libc, "static") && m.memory_kb == 2048);
    CHECK(m.keys == (RPKG_KEY_DPAD | RPKG_KEY_OK | RPKG_KEY_BACK));
    CHECK(m.entries == (RPKG_ENTRY_APPS | RPKG_ENTRY_ACTIVITY) && m.draw == RPKG_DRAW_CANVAS);
    CHECK(m.permission_count == 1 && !strcmp(m.permissions[0], "devices.read"));
    CHECK(rpkg_parse_manifest("{\"target\":\"remote\",\"type\":\"app\",\"api\":1,\"id\":\"snake\",\"name\":\"S\",\"version\":\"1.0.0\","
                              "\"platform\":\"v4-time64\",\"entrypoint\":\"snake\"}", &m, err, sizeof(err)) == RF_PLUGIN_ERR_MANIFEST);
    CHECK(rpkg_parse_manifest("{\"target\":\"remote\",\"type\":\"app\",\"api\":1,\"id\":\"snake\",\"name\":\"S\",\"version\":\"1.0.0\","
                              "\"platform\":\"v4-time64\",\"entrypoint\":\"bin/../x\"}", &m, err, sizeof(err)) == RF_PLUGIN_ERR_MANIFEST);
    CHECK(rpkg_parse_manifest("{\"target\":\"remote\",\"type\":\"app\",\"api\":1,\"id\":\"snake\",\"name\":\"S\",\"version\":\"1.0.0\","
                              "\"platform\":\"v4-time64\",\"entrypoint\":\"bin/s\",\"memory_kb\":99999}", &m, err, sizeof(err)) == RF_PLUGIN_ERR_MANIFEST);
    CHECK(rpkg_parse_manifest("{\"target\":\"remote\",\"type\":\"app\",\"api\":1,\"id\":\"snake\",\"name\":\"S\",\"version\":\"1.0.0\","
                              "\"platform\":\"v4-time64\",\"entrypoint\":\"bin/s\",\"keys\":[\"power\"]}", &m, err, sizeof(err)) == RF_PLUGIN_ERR_MANIFEST);

    /* a theme tree */
    put_str("manifest.json", THEME);
    put_str("theme.json", "{\"fonts\":{\"body\":\"fonts/body.faa\"},\"wallpaper\":\"wall.png\",\"needs\":[\"rows.flat\"]}");
    faa("fonts/body.faa");
    png("wall.png", 240, 320);
    png("icon.png", 48, 48);
    CHECK(check(&m, err, sizeof(err)) == 0);
    char missing[64];
    CHECK(rpkg_theme_needs(root, need_none, missing, sizeof(missing)) == 0);

    put_str("theme.json", "{\"needs\":[\"layout.carousel\"]}");
    CHECK(rpkg_theme_needs(root, need_none, missing, sizeof(missing)) != 0 && !strcmp(missing, "layout.carousel"));

    /* a PNG larger than the screen */
    put_str("theme.json", "{}");
    png("wall.png", 241, 320);
    CHECK(check(&m, err, sizeof(err)) == RF_PLUGIN_ERR_FILES);
    png("wall.png", 240, 320);
    CHECK(check(&m, err, sizeof(err)) == 0);

    /* a broken font */
    put_str("fonts/bad.faa", "FAA1");
    CHECK(check(&m, err, sizeof(err)) == RF_PLUGIN_ERR_FILES);
    char p[256];
    snprintf(p, sizeof(p), "%s/fonts/bad.faa", root);
    unlink(p);

    /* a font theme.json names that is not there */
    put_str("theme.json", "{\"fonts\":{\"body\":\"fonts/none.faa\"}}");
    CHECK(check(&m, err, sizeof(err)) == RF_PLUGIN_ERR_FILES);
    /* ... unless the fonts come from a built-in theme */
    put_str("theme.json", "{\"assets\":\"original\",\"fonts\":{\"body\":\"fonts/none.faa\"}}");
    CHECK(check(&m, err, sizeof(err)) == 0);
    /* never another plugin theme's, nor a reserved name that is no theme with files */
    put_str("theme.json", "{\"assets\":\"other\"}");
    CHECK(check(&m, err, sizeof(err)) == RF_PLUGIN_ERR_FILES);
    static const char *const not_assets[] = { "classic", "icons", "custom", "default", "harmony", "logitech" };
    for (size_t i = 0; i < sizeof(not_assets) / sizeof(not_assets[0]); i++) {
        char tj[96];
        snprintf(tj, sizeof(tj), "{\"assets\":\"%s\"}", not_assets[i]);
        put_str("theme.json", tj);
        CHECK(check(&m, err, sizeof(err)) == RF_PLUGIN_ERR_FILES);
    }
    put_str("theme.json", "{\"assets\":\"original\"}");
    CHECK(check(&m, err, sizeof(err)) == 0);
    /* dark and light are plugins now: they can be removed under the theme */
    put_str("theme.json", "{\"assets\":\"dark\"}");
    CHECK(check(&m, err, sizeof(err)) == RF_PLUGIN_ERR_FILES);
    put_str("theme.json", "{}");

    /* JSON that does not parse */
    put_str("locale/en.json", "{");
    CHECK(check(&m, err, sizeof(err)) == RF_PLUGIN_ERR_FILES);
    /* a locale file over what the view reads */
    {
        static char big[RPKG_MAX_LOCALE + 32];
        int n = snprintf(big, sizeof(big), "{\"pad\":\"");
        while (n < RPKG_MAX_LOCALE) big[n++] = 'x';
        snprintf(big + n, sizeof(big) - n, "\"}");
        put_str("locale/en.json", big);
        CHECK(check(&m, err, sizeof(err)) == RF_PLUGIN_ERR_FILES && strstr(err, "larger than 8 KB"));
    }
    put_str("locale/en.json", "{}");
    CHECK(check(&m, err, sizeof(err)) == 0);

    /* links */
    char l[256];
    snprintf(l, sizeof(l), "%s/link.png", root);
    CHECK(symlink("/etc/passwd", l) == 0);
    CHECK(check(&m, err, sizeof(err)) == RF_PLUGIN_ERR_ARCHIVE);
    unlink(l);
    snprintf(l, sizeof(l), "%s/hard.png", root);
    snprintf(p, sizeof(p), "%s/icon.png", root);
    CHECK(link(p, l) == 0);
    CHECK(check(&m, err, sizeof(err)) == RF_PLUGIN_ERR_ARCHIVE);
    unlink(l);

    /* hidden and odd names */
    put_str(".x", "1");
    CHECK(check(&m, err, sizeof(err)) == RF_PLUGIN_ERR_FILES);
    snprintf(p, sizeof(p), "%s/.x", root);
    unlink(p);
    put_str("a/b/c/d/e/f.txt", "1");
    CHECK(check(&m, err, sizeof(err)) == RF_PLUGIN_ERR_FILES);
    clean();

    /* an app tree */
    put_str("manifest.json", app);
    CHECK(check(&m, err, sizeof(err)) == RF_PLUGIN_ERR_FILES); /* no entrypoint */
    char elf[64] = { 0x7F, 'E', 'L', 'F' };
    put("bin/snake", elf, sizeof(elf));
    CHECK(check(&m, err, sizeof(err)) == 0);
    clean();
    rmdir(root);

    /* the radio frames pass rf_is_valid_frame (30-byte Hub frames and 32-byte remote frames) */
    for (int t = RF_MSG_BLOB_START; t <= RF_MSG_PLUGIN_DATA; t++) {
        uint8_t hub[30] = { 0x12, 1, 0x40, (uint8_t)t };
        uint8_t rem[32] = { RF_REPORT_ID, 1, 0x12, 1, 0x40, (uint8_t)t };
        /* all of 0x40-0x45: the blob frames, RF_MSG_IR_PLAY (0x43), the plugin frames */
        CHECK(rf_is_valid_frame(hub, sizeof(hub)));
        CHECK(rf_is_valid_frame(rem, sizeof(rem)));
    }
    /* 0x46 (icons of device entries), 0x47 (the pulse of a long press), 0x49 (the receiver on the volume keys)
       and 0x4A-0x4C (the step of a switch, Help's fixes) are taken, the numbers between and after them are not */
    for (int t = RF_MSG_DEVICE_CMD_ICONS; t <= RF_MSG_FIX_STATUS + 1; t++) {
        uint8_t hub[30] = { 0x12, 1, 0x40, (uint8_t)t };
        uint8_t rem[32] = { RF_REPORT_ID, 1, 0x12, 1, 0x40, (uint8_t)t };
        int taken = t == RF_MSG_DEVICE_CMD_ICONS || t == RF_MSG_KEY_FEEDBACK || t == RF_MSG_RECEIVER_INFO ||
                     t == RF_MSG_STEP_STATE || t == RF_MSG_FIX_REQUEST || t == RF_MSG_FIX_STATUS;
        CHECK(!rf_is_valid_frame(hub, sizeof(hub)) == !taken);
        CHECK(!rf_is_valid_frame(rem, sizeof(rem)) == !taken);
    }
    CHECK(4 + RF_PLUGIN_DATA_BYTES == 25); /* the 25-byte message payload */
    CHECK(RF_BLOB_MAX_BYTES / RF_BLOB_CHUNK_BYTES < 65536);

    /* every error has a text */
    for (int e = 1; e <= RF_PLUGIN_ERR_PLATFORM; e++) CHECK(rpkg_err_text(e) && rpkg_err_text(e)[0]);

    if (failures) {
        fprintf(stderr, "test_remote_plugin_pkg: %d failure(s)\n", failures);
        return 1;
    }
    printf("test_remote_plugin_pkg: all checks passed\n");
    return 0;
}
