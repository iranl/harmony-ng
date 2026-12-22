#ifndef HARMONY_REMOTE_PLUGIN_PKG_H
#define HARMONY_REMOTE_PLUGIN_PKG_H

/* Remote plugin packages (docs/REMOTE_PLUGINS.md): the manifest and the file checks that the Hub
 * runs before it sends a package and the remote runs again before it installs one. Shared by
 * hub_daemon and remote_ui, so both sides refuse the same packages. No radio, no UI. */

#include <stddef.h>
#include <stdint.h>
#include "rf_proto.h"

#define RPKG_API                1          /* "api" of the manifests this code reads */
#define RPKG_MAX_FILES          160        /* files and folders in one package */
#define RPKG_MAX_UNPACKED       (3u * 1024u * 1024u) /* bytes of all files, unpacked */
#define RPKG_MAX_JSON           (64 * 1024) /* one JSON file */
#define RPKG_MAX_LOCALE         (8 * 1024)  /* one locale/<lang>.json: what an app's view reads */
#define RPKG_MAX_FONT           (512 * 1024) /* one .faa font (the remote reads fonts below this) */
#define RPKG_MAX_PNG_W          240
#define RPKG_MAX_PNG_H          320
#define RPKG_MAX_DEPTH          4          /* folder levels below the package root */
#define RPKG_NAME_MAX           40         /* characters of "name" */
#define RPKG_MEMORY_KB_MAX      16384      /* the largest memory_kb a manifest may ask (phase 0 sets the real ceiling) */
#define RPKG_MEMORY_KB_DEFAULT  4096
#define RPKG_PERMISSIONS_MAX    24

/* entries (where an app shows) */
#define RPKG_ENTRY_APPS         0x01
#define RPKG_ENTRY_SETTINGS     0x02
#define RPKG_ENTRY_DEVICE       0x04
#define RPKG_ENTRY_ACTIVITY     0x08
/* keys an app takes; every other key still goes to the Hub */
#define RPKG_KEY_DPAD           0x01
#define RPKG_KEY_OK             0x02
#define RPKG_KEY_BACK           0x04
#define RPKG_KEY_DIGITS         0x08
#define RPKG_KEY_MEDIA          0x10       /* play, pause, stop, rewind, forward, skip */
#define RPKG_KEY_COLOURS        0x20       /* red, green, yellow, blue */
#define RPKG_KEY_CHANNEL        0x40       /* channel up/down, page */
#define RPKG_KEY_TOUCH          0x80       /* touch events on the screen */
/* how an app draws */
#define RPKG_DRAW_CANVAS        1
#define RPKG_DRAW_VIEW          2

typedef struct {
    int type;                              /* RF_PLUGIN_TYPE_* */
    int api;
    char id[RF_PLUGIN_ID_MAX + 1];
    char name[RPKG_NAME_MAX * 4 + 1];      /* UTF-8 */
    char version[16];
    uint8_t ver[3];
    char min_harmony_version[16];
    int bundled;                           /* "bundled": true: a firmware copy (never in a package) */
    /* theme */
    int theme_api;
    /* app */
    char entrypoint[64];
    char platform[24];
    char libc[16];
    unsigned memory_kb;
    unsigned entries;                      /* RPKG_ENTRY_* */
    unsigned keys;                         /* RPKG_KEY_* */
    int draw;                              /* RPKG_DRAW_* */
    int permission_count;
    char permissions[RPKG_PERMISSIONS_MAX][32];
} rpkg_manifest_t;

/* Parses and checks manifest.json text. Returns 0, or an RF_PLUGIN_ERR_* with a reason in err. */
int rpkg_parse_manifest(const char *json, rpkg_manifest_t *m, char *err, size_t err_sz);

/* The manifest of an unpacked package (dir/manifest.json) */
int rpkg_read_manifest(const char *dir, rpkg_manifest_t *m, char *err, size_t err_sz);

/* A name a plugin theme may not take: the firmware's own themes and the folders beside them (not
 * its bundled themes, which are plugin themes). The remote also refuses any theme folder without
 * a manifest.json (a built-in one). */
int rpkg_theme_reserved(const char *id);

/* One of the firmware's bundled themes (rpkg_theme_reserved() says no to it). Firmware before
 * they had a manifest.json shipped the same folders without one: a package replaces them all the
 * same. */
int rpkg_theme_bundled_id(const char *id);

/* Checks every file of an unpacked package: plain files and folders only, safe names, the counts
 * and sizes above, PNG dimensions, .faa fonts, JSON that parses, and for a theme the files its
 * theme.json names. *total gets the bytes of all files. Returns 0 or an RF_PLUGIN_ERR_*. */
int rpkg_check_tree(const char *dir, const rpkg_manifest_t *m, uint64_t *total, char *err, size_t err_sz);

/* The features a theme's "needs" lists that need_ok() does not know; 0 when it knows them all.
 * need_ok is the remote's own list (remote_plugin.c); the Hub passes NULL and checks nothing. */
int rpkg_theme_needs(const char *dir, int (*need_ok)(const char *feature), char *missing, size_t missing_sz);

/* PNG width and height from the IHDR chunk; 0 on success */
int rpkg_png_size(const char *path, unsigned *w, unsigned *h);

/* A .faa font the remote can load (remote_theme.c load_font) */
int rpkg_faa_ok(const char *path);

/* "x.y.z" with each part 0..255 */
int rpkg_parse_version(const char *s, uint8_t out[3]);

/* A path inside the package: relative, no "..", no empty part, only A-Z a-z 0-9 . _ - / */
int rpkg_rel_path_ok(const char *p);

/* Text of an RF_PLUGIN_ERR_* code, for logs and the API */
const char *rpkg_err_text(int code);

#endif
