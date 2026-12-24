#ifndef OTA_SOURCE_H
#define OTA_SOURCE_H

/* The v3 (stock kernel) releases' source: its update_repo setting, carried over by a migration,
 * means the official source, and here that is the v4 one */
#define HARMONY_OTA_V3_URL "https://raw.githubusercontent.com/Harmony-NG/harmony-ng/ota"
/* The development builds (docs/DEV_BUILDS.md): branch ota-dev, one folder per build (nightly,
 * pr/<N>, branch/<name>). Used only on a development channel (ota_channel.h), and then always:
 * no update_repo setting or request source replaces it. */
#define HARMONY_OTA_DEV_URL "https://raw.githubusercontent.com/Harmony-NG/harmony-ng/ota-dev"
#include <ctype.h>
#include <string.h>   /* (and features.h: on uClibc-ng, bits/uClibc_config.h) */

/* The system this firmware runs on: its binaries need the Linux 6.18 root file system and its C
 * library. "v4": uClibc-ng 1.0.24 (Bootlin 2017.05, 32-bit time_t). "v4-time64": uClibc-ng 1.0.59
 * (Bootlin 2026.08-1), whose 64-bit time_t is an ABI break: binaries of one do not run on the
 * other's libc.so.0. A signed manifest that names another platform is refused (ota_verify.c), so
 * every Hub already in the field refuses a build of the other platform on every channel; a
 * missing field means "v4". Taken from the C library's own configuration, not set by hand: a
 * build cannot claim the wrong value, and hub_util, hub_rf and plugin_mgr cannot disagree. */
/* The update source: where update.sh, the RF OTA and the Ethernet driver download come from:
 * the stable branch of this platform (each Hub refuses the other platform's manifests). The
 * update_repo setting (settings.json) overrides it; update.sh keeps its own copy of the same
 * default (DEFAULT_OTA) because it runs without these binaries, and takes either platform's
 * stable URL for its own. */
/* A host build's platform header (platform.h, HARMONY_PLATFORM_OVERRIDE) may name its own update
 * platform and source (PLATFORM_OTA_PLATFORM, PLATFORM_OTA_DEFAULT_URL): its signed manifests then
 * name that platform, which no Hub accepts, and it accepts no Hub's. Without them it is "v4". It
 * may also name its release pages (PLATFORM_OTA_RELEASES_URL, below) and the revision of its own
 * release of this version (PLATFORM_OTA_REVISION, below). */
#include "platform.h" /* include-guarded, so the override header is read only once */
/* The version this firmware's updates compare (http_api_ota.c offered): HARMONY_VERSION, or for a
 * host build's own release of it (PLATFORM_OTA_REVISION, digits) x.y.z-N, so a release of the
 * platform alone is offered (ota_channel.h: 4.0.1 < 4.0.1-1 < 4.0.1-2 < 4.0.2). A Hub has none:
 * its versions, and every rule for them, stay as they were. (HARMONY_VERSION: harmony_version.h,
 * where it is used.) */
#ifdef PLATFORM_OTA_REVISION
#define HARMONY_OTA_VERSION HARMONY_VERSION "-" PLATFORM_OTA_REVISION
#else
#define HARMONY_OTA_VERSION HARMONY_VERSION
#endif
/* Its release pages (GET /api/update-status release_url on the stable and beta channels): the
 * platform's own (PLATFORM_OTA_RELEASES_URL), else this project's */
#ifdef PLATFORM_OTA_RELEASES_URL
#define HARMONY_OTA_RELEASES_URL PLATFORM_OTA_RELEASES_URL
#else
#define HARMONY_OTA_RELEASES_URL "https://github.com/Harmony-NG/harmony-ng/releases"
#endif
#if defined(PLATFORM_OTA_PLATFORM) && defined(PLATFORM_OTA_DEFAULT_URL)
#define HARMONY_OTA_PLATFORM PLATFORM_OTA_PLATFORM
#define HARMONY_OTA_DEFAULT_URL PLATFORM_OTA_DEFAULT_URL
#define HARMONY_REMOTE_LIBC_ID 0 /* no remote image */
#elif defined(__UCLIBC_USE_TIME64__)
#define HARMONY_OTA_PLATFORM "v4-time64"
/* The shared C library the release's shared-library remote image links (RF_LIBC_ID,
 * rf_proto.h): the uClibc-ng of this build's toolchain. build/compile_all.sh builds the Hub and
 * that image with the same TOOLCHAIN_VER and records the version each links (build/output/libc,
 * remote/bin/shared/libc); scripts/publish_ota.py publishes no image when they differ. */
#if __UCLIBC_MAJOR__ == 1 && __UCLIBC_MINOR__ == 0 && __UCLIBC_SUBLEVEL__ >= 1 && __UCLIBC_SUBLEVEL__ <= 254
#define HARMONY_REMOTE_LIBC_ID __UCLIBC_SUBLEVEL__
#else
#define HARMONY_REMOTE_LIBC_ID 0 /* no RF_LIBC_ID for it: the static image only */
#endif
#define HARMONY_OTA_DEFAULT_URL "https://raw.githubusercontent.com/Harmony-NG/harmony-ng/ota4-time64"
#else
#define HARMONY_OTA_PLATFORM "v4"
#define HARMONY_OTA_DEFAULT_URL "https://raw.githubusercontent.com/Harmony-NG/harmony-ng/ota4"
/* The platform a "v4" build crosses to by an update: "v4-time64". Its signed Hub package is
 * accepted only when it also carries the Linux 6.18 kernel and root file system it needs
 * (ota_verify.c ota_manifest_accept): update.sh stages its binaries, and the new root file
 * system's rc.sh puts them in place at its first boot (build/kernel6/rc.sh). Any other manifest
 * of it is refused, a remote image included. A v4-time64 build crosses nowhere (not defined). */
#define HARMONY_OTA_CROSS_PLATFORM "v4-time64"
#define HARMONY_REMOTE_LIBC_ID 0 /* a v4 Hub has no shared-library remote image */
#endif

/* An update source the shell commands can take: http(s):// and a host, under 256 bytes, URL
 * characters only (no quote, space or shell character). Empty is not a source (the default is
 * used). */
static inline int ota_source_url_ok(const char *s) {
    const char *host;
    if (!s || !s[0] || strlen(s) >= 256) return 0;
    if (strncmp(s, "https://", 8) == 0) host = s + 8;
    else if (strncmp(s, "http://", 7) == 0) host = s + 7;
    else return 0;
    if (!*host || *host == '/') return 0;
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (!isalnum(c) && !strchr("-_./:@~", c)) return 0;
    }
    return 1;
}

/* The form every consumer reads: no trailing slash, no old "/bin/mips" suffix (update.sh
 * strips both too), and the former iranl/harmony-ng URLs become Harmony-NG/harmony-ng so
 * saved settings from before the org move still match; the v3 source becomes the v4 one
 * (update.sh does the same). s holds at least 256 bytes. */
static inline void ota_source_normalize(char *s) {
    static const char old_prefix[] = "https://raw.githubusercontent.com/iranl/harmony-ng";
    static const char new_prefix[] = "https://raw.githubusercontent.com/Harmony-NG/harmony-ng";
    size_t n = strlen(s);
    while (n && s[n - 1] == '/') s[--n] = '\0';
    if (n >= 9 && strcmp(s + n - 9, "/bin/mips") == 0) s[n -= 9] = '\0';
    while (n && s[n - 1] == '/') s[--n] = '\0';
    if (strncmp(s, old_prefix, sizeof(old_prefix) - 1) == 0 &&
        (s[sizeof(old_prefix) - 1] == '/' || s[sizeof(old_prefix) - 1] == '\0') &&
        n + (sizeof(new_prefix) - sizeof(old_prefix)) < 256) {
        size_t old_len = sizeof(old_prefix) - 1;
        size_t new_len = sizeof(new_prefix) - 1;
        memmove(s + new_len, s + old_len, n - old_len + 1);
        memcpy(s, new_prefix, new_len);
    }
    if (strcmp(s, HARMONY_OTA_V3_URL) == 0) strcpy(s, HARMONY_OTA_DEFAULT_URL);
}

#endif
