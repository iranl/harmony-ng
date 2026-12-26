#ifndef ICON_TRIM_H
#define ICON_TRIM_H

#include <stddef.h>

struct cJSON;

/* The Logitech icon archive only for the icons in use (issue #1115, docs/API.md 1.8).
 *
 * The remotes draw stock images from their own flash; the Hub's archive (about 2 MB) only served
 * them to the web apps. hub_daemon keeps the archive's icons the configuration uses as single
 * files in ICON_TRIM_STOCK_DIR, served at /assets/icons/<name> as before, then removes the
 * archive. ICON_TRIM_KEEP_FILE (set over /api/settings, icon_archive_keep, or by
 * build/deploy_hub.py --icon-archive) keeps the whole archive instead. */

#define ICON_TRIM_STOCK_DIR "/data/harmony/stock_icons"
#define ICON_TRIM_KEEP_FILE "/data/harmony/icons_keep"

/* The archives hub_daemon removes (icon_pack.c ICON_PACK_ARCHIVES, the link first); NULL ends the list */
#define ICON_TRIM_ARCHIVES { "/data/harmony/icons.tar.gz", "/cache/icons.tar.gz", "/cache/www/assets/icons.tar.gz", NULL }

/* The stems (icon_trim_stem) the configuration named at the last trim, one a line: the archive had
 * its icon, or has none of that name. build/deploy_hub.py sends the archive again for a new one. */
#define ICON_TRIM_NAMES_FILE ICON_TRIM_STOCK_DIR "/names.txt"

/* The names an icon is stored under, as one stem: the base name without the extension and
 * without the _small, _smallon, _on and _off of its variants, lower case. "" when none. */
void icon_trim_stem(const char *name, char *out, size_t len);

/* The archive's file that is served for a file name it does not have ("movie.png"), or NULL */
const char *icon_trim_alias(const char *file);

/* Stems of the icons a configuration names */
typedef struct {
    char (*stem)[64];
    size_t count, cap;
    int failed; /* a name or a file is missing here (memory, a file that cannot be read) */
} icon_refs_t;

void icon_refs_init(icon_refs_t *r);
void icon_refs_free(icon_refs_t *r);
/* Also the archive's file a name stands for (icon_trim_alias) */
void icon_refs_add(icon_refs_t *r, const char *name);
int icon_refs_has(const icon_refs_t *r, const char *name);
/* Every string of the tree that names a .png file (a key or a value) */
void icon_refs_from_json(icon_refs_t *r, const struct cJSON *node);

/* The stock images the Home Assistant levels show without a choice (HaIconsSection.svelte) */
void icon_refs_add_standard(icon_refs_t *r);

/* Keeps the icons in use, then removes the archive, unless ICON_TRIM_KEEP_FILE is there or the
 * archive is not packed. 0 when the archive is gone or there was nothing to do, -1 when it was
 * kept because an icon could not be written (out of room) or a configuration file not be read. *kept, when set: icons written. */
int icon_trim_run(int *kept);

/* icon_trim_run on a thread of its own, after delay_s seconds; one at a time */
void icon_trim_start(int delay_s);

/* 1 when the whole archive is on the Hub; its size in bytes */
int icon_archive_installed(long *bytes);

#endif
