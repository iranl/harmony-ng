#ifndef OTA_CHANNEL_H
#define OTA_CHANNEL_H

/* The update channel, in one place for hub_util, hub_rf and hub_daemon (update.sh asks
 * "hub_util ota-channel"): which builds the Hub follows, and which of them it may install.
 *
 * /data/harmony/update_channel holds one value (blanks around it are ignored):
 *   absent, "stable"  the releases (branch ota4)
 *   "beta"            the pre-releases too (ota-beta)
 *   "nightly"         the nightly build of main      (ota-dev: nightly/)
 *   "pr:<N>"          the build of pull request N    (ota-dev: pr/<N>/)
 *   "branch:<name>"   the build of a branch          (ota-dev: branch/<name>/)
 * The last three are the development channels (docs/DEV_BUILDS.md). A dev-signed manifest
 * installs only when its signed "dev.channel" is this exact value (ota_verify.c). Anything else
 * in the file (a typo, blanks inside, a value of a newer firmware) is the stable channel, as
 * older firmware reads every value but "beta".
 *
 * A branch name is the folder name the dev workflow publishes (scripts/dev_ota_plan.py
 * branch_folder: "/" becomes "-"): 1 to 64 of A-Z a-z 0-9 . _ -, starting with a letter or a
 * digit, no "..". The same rule is in scripts/dev_ota_plan.py (BRANCH_FOLDER_RE).
 *
 * Header only (no source list changes): every function is static inline. */

#include "ota_keys.h"
#include "ota_source.h"
#include "harmony_version.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define OTA_CHANNEL_FILE "/data/harmony/update_channel"
/* One-shot marker of a channel change (POST /api/update-channel): holds the channel it was
 * written for. While it names the current development channel, a build of that channel installs
 * even when it is older than the installed one (the admin just chose it). The first successful
 * update removes it, the next change replaces it, and it counts for no other channel. */
#define OTA_CHANNEL_SWITCH_FILE "/data/harmony/update_channel_switch"

enum { OTA_CH_STABLE = 0, OTA_CH_BETA, OTA_CH_NIGHTLY, OTA_CH_PR, OTA_CH_BRANCH };

#define OTA_PR_MAX 999999L
#define OTA_BRANCH_MAX 64

typedef struct {
    int kind;                       /* OTA_CH_* */
    long pr;                        /* OTA_CH_PR: 1..OTA_PR_MAX, else 0 */
    char branch[OTA_BRANCH_MAX + 1]; /* OTA_CH_BRANCH: the folder name, else "" */
    char value[OTA_BRANCH_MAX + 16]; /* the canonical value: stable, beta, nightly, pr:N, branch:X */
} ota_channel_t;

/* the test build reads its files from HARMONY_TEST_* (never the host's /data); without them a
 * path that does not exist */
static inline const char *ota_channel_path(void) {
#ifdef TEST_HARNESS
    const char *p = getenv("HARMONY_TEST_UPDATE_CHANNEL");
    return p && p[0] ? p : "/nonexistent" OTA_CHANNEL_FILE;
#else
    return OTA_CHANNEL_FILE;
#endif
}

static inline const char *ota_channel_switch_path(void) {
#ifdef TEST_HARNESS
    const char *p = getenv("HARMONY_TEST_UPDATE_CHANNEL_SWITCH");
    return p && p[0] ? p : "/nonexistent" OTA_CHANNEL_SWITCH_FILE;
#else
    return OTA_CHANNEL_SWITCH_FILE;
#endif
}

static inline int ota_channel_is_dev(const ota_channel_t *ch) {
    return ch && (ch->kind == OTA_CH_NIGHTLY || ch->kind == OTA_CH_PR || ch->kind == OTA_CH_BRANCH);
}

static inline const char *ota_channel_kind_name(int kind) {
    switch (kind) {
    case OTA_CH_BETA: return "beta";
    case OTA_CH_NIGHTLY: return "nightly";
    case OTA_CH_PR: return "pr";
    case OTA_CH_BRANCH: return "branch";
    default: return "stable";
    }
}

/* A published branch folder name (see the comment at the top) */
static inline int ota_branch_folder_ok(const char *s) {
    size_t n = s ? strlen(s) : 0;
    if (n < 1 || n > OTA_BRANCH_MAX) return 0;
    if (!((s[0] >= 'a' && s[0] <= 'z') || (s[0] >= 'A' && s[0] <= 'Z') || (s[0] >= '0' && s[0] <= '9'))) return 0;
    for (size_t i = 0; i < n; i++) {
        char c = s[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
              c == '.' || c == '_' || c == '-')) return 0;
        if (c == '.' && s[i + 1] == '.') return 0;
    }
    return 1;
}

static inline void ota_channel_set_stable(ota_channel_t *ch) {
    memset(ch, 0, sizeof(*ch));
    ch->kind = OTA_CH_STABLE;
    strcpy(ch->value, "stable");
}

/* text: the file's content or a request's value. Returns 0 for a valid value (absent or empty
 * text is "stable"), -1 for anything else, which leaves ch on the stable channel. */
static inline int ota_channel_parse(const char *text, ota_channel_t *ch) {
    char buf[OTA_BRANCH_MAX + 32];
    ota_channel_set_stable(ch);
    if (!text) return 0;
    while (*text == ' ' || *text == '\t' || *text == '\r' || *text == '\n') text++;
    size_t n = strlen(text);
    while (n && (text[n - 1] == ' ' || text[n - 1] == '\t' || text[n - 1] == '\r' || text[n - 1] == '\n')) n--;
    if (n == 0) return 0;
    if (n >= sizeof(buf)) return -1;
    memcpy(buf, text, n);
    buf[n] = '\0';
    if (strcmp(buf, "stable") == 0) return 0;
    if (strcmp(buf, "beta") == 0) {
        ch->kind = OTA_CH_BETA;
        strcpy(ch->value, "beta");
        return 0;
    }
    if (strcmp(buf, "nightly") == 0) {
        ch->kind = OTA_CH_NIGHTLY;
        strcpy(ch->value, "nightly");
        return 0;
    }
    if (strncmp(buf, "pr:", 3) == 0) {
        const char *d = buf + 3;
        size_t dl = strlen(d);
        if (dl < 1 || dl > 6 || d[0] == '0' || strspn(d, "0123456789") != dl) return -1;
        long v = strtol(d, NULL, 10);
        if (v < 1 || v > OTA_PR_MAX) return -1;
        ch->kind = OTA_CH_PR;
        ch->pr = v;
        snprintf(ch->value, sizeof(ch->value), "pr:%ld", v);
        return 0;
    }
    if (strncmp(buf, "branch:", 7) == 0) {
        if (!ota_branch_folder_ok(buf + 7)) return -1;
        ch->kind = OTA_CH_BRANCH;
        snprintf(ch->branch, sizeof(ch->branch), "%s", buf + 7);
        snprintf(ch->value, sizeof(ch->value), "branch:%s", ch->branch);
        return 0;
    }
    return -1;
}

/* Reads a small file (the channel file or the marker) into buf; "" when missing */
static inline void ota_channel_read_text(const char *path, char *buf, size_t sz) {
    buf[0] = '\0';
    FILE *f = fopen(path, "r");
    if (!f) return;
    size_t n = fread(buf, 1, sz - 1, f);
    fclose(f);
    buf[n] = '\0';
    if (n == sz - 1) buf[0] = '\0'; /* longer than any valid value: not one */
}

/* The Hub's channel; a value that is not valid is the stable channel */
static inline void ota_channel_read(ota_channel_t *ch) {
    char buf[OTA_BRANCH_MAX + 32];
    ota_channel_read_text(ota_channel_path(), buf, sizeof(buf));
    ota_channel_parse(buf, ch);
}

/* Whether the one-shot marker names this channel (only a development channel counts) */
static inline int ota_channel_switch_matches(const ota_channel_t *ch) {
    if (!ota_channel_is_dev(ch)) return 0;
    char buf[OTA_BRANCH_MAX + 32];
    ota_channel_t m;
    ota_channel_read_text(ota_channel_switch_path(), buf, sizeof(buf));
    if (!buf[0] || ota_channel_parse(buf, &m) != 0) return 0;
    return strcmp(m.value, ch->value) == 0;
}

/* The folder of a development channel on the official dev branch, "" for stable and beta */
static inline void ota_channel_dev_url(const ota_channel_t *ch, char *out, size_t sz) {
    out[0] = '\0';
    if (!ch || sz == 0) return;
    if (ch->kind == OTA_CH_NIGHTLY) snprintf(out, sz, "%s/nightly", HARMONY_OTA_DEV_URL);
    else if (ch->kind == OTA_CH_PR) snprintf(out, sz, "%s/pr/%ld", HARMONY_OTA_DEV_URL, ch->pr);
    else if (ch->kind == OTA_CH_BRANCH) snprintf(out, sz, "%s/branch/%s", HARMONY_OTA_DEV_URL, ch->branch);
}

/* Number of development keys built in (0 = no development channel in this firmware). The test
 * build of hub_daemon has none and takes HARMONY_TEST_DEV_KEYS instead. */
static inline int ota_dev_keys_built_in(void) {
    static const unsigned char k[][32] = {
#ifndef OTA_NO_BUILTIN_DEV_KEYS
        OTA_DEV_PUBKEYS
#endif
#ifdef OTA_EXTRA_DEV_PUBKEY
        { OTA_EXTRA_DEV_PUBKEY },
#endif
        { 0 }
    };
    int n = (int)(sizeof(k) / sizeof(k[0])) - 1;
#ifdef TEST_HARNESS
    const char *e = getenv("HARMONY_TEST_DEV_KEYS");
    if (e && e[0]) n = atoi(e);
#endif
    return n;
}

/* The revision of x.y.z-N (N, 1 or more digits, not 0): N; 0 without one; -1 when what follows the
 * '-' is not one */
static inline long ota_version_revision(const char *v) {
    const char *d = v ? strchr(v, '-') : NULL;
    if (!d) return 0;
    d++;
    if (!d[0] || strlen(d) > 9 || strspn(d, "0123456789") != strlen(d) || d[0] == '0') return -1;
    return strtol(d, NULL, 10);
}

/* Fields of a plain version (digits and dots, an optional leading v; a release, x.y.z, may carry a
 * revision, x.y.z-N, which is not counted), 0 when it is not one */
static inline int ota_version_fields(const char *v) {
    if (!v) return 0;
    while (*v == 'v' || *v == 'V') v++;
    long rev = ota_version_revision(v);
    if (rev < 0) return 0;
    size_t len = rev ? (size_t)(strchr(v, '-') - v) : strlen(v);
    if (!len || v[0] == '.' || strspn(v, "0123456789.") != len || v[len - 1] == '.') return 0;
    int n = 1;
    for (size_t i = 0; i < len; i++) {
        if (v[i] == '.' && v[i + 1] == '.') return 0;
        if (v[i] == '.') n++;
    }
    return rev && n != 3 ? 0 : n;
}

/* harmony_version_compare, then the revision (none is 0): what the offer rule compares */
static inline int ota_version_compare(const char *a, const char *b) {
    int c = harmony_version_compare(a, b); /* stops each field at its '-': the revision is not read */
    if (c) return c;
    long ra = ota_version_revision(a), rb = ota_version_revision(b);
    return (ra > rb) - (ra < rb);
}

/* A development build's version has a fourth field (x.y.z.N, N = the dev workflow's run) */
static inline int ota_version_is_dev(const char *v) {
    return ota_version_fields(v) >= 4;
}

/* The first three fields of a plain version ("" when it is not one) */
static inline void ota_version_base(const char *v, char *out, size_t sz) {
    out[0] = '\0';
    if (!ota_version_fields(v) || sz == 0) return;
    while (*v == 'v' || *v == 'V') v++;
    size_t i = 0;
    int dots = 0;
    for (; v[i] && v[i] != '-' && i + 1 < sz; i++) {
        if (v[i] == '.' && ++dots == 3) break;
        out[i] = v[i];
    }
    out[i] = '\0';
}

enum { OTA_OFFER_NO = 0, OTA_OFFER_NEWER, OTA_OFFER_RETURN, OTA_OFFER_SWITCH };

/* Whether candidate is offered over installed, and installed by update.sh (which also needs the
 * manifest's key class for OTA_OFFER_SWITCH, see there):
 *   OTA_OFFER_NEWER   candidate is newer (all fields, then a revision: 4.0.0 < 4.0.0.57 < 4.0.1,
 *                     4.0.1 < 4.0.1-1 < 4.0.2);
 *   OTA_OFFER_RETURN  back from a development build: installed has four fields, the channel is
 *                     stable or beta, and candidate is a release not older than installed's first
 *                     three fields (4.0.0 over 4.0.0.57). No stored state: the channel is the
 *                     admin's choice, and the offer stays until it is taken;
 *   OTA_OFFER_SWITCH  a build of a development channel chosen right after the change (the
 *                     marker names it): any other version, also an older one;
 *   OTA_OFFER_NO      anything else (an older build, the same one).
 * The same rule is in payload/scripts/update.sh (update_offered), except x.y.z-N: only host builds
 * (PLATFORM_OTA_REVISION) have those, and they bring their own updater, not update.sh. */
static inline int ota_offer_rule(const char *installed, const char *candidate, int kind, int switch_matches) {
    if (!ota_version_fields(candidate)) return OTA_OFFER_NO;
    if (!ota_version_fields(installed) || ota_version_compare(candidate, installed) > 0) return OTA_OFFER_NEWER;
    if (ota_version_is_dev(installed) && (kind == OTA_CH_STABLE || kind == OTA_CH_BETA) &&
        ota_version_fields(candidate) <= 3) {
        char base[48];
        ota_version_base(installed, base, sizeof(base));
        if (ota_version_compare(candidate, base) >= 0) return OTA_OFFER_RETURN;
    }
    if (switch_matches && (kind == OTA_CH_NIGHTLY || kind == OTA_CH_PR || kind == OTA_CH_BRANCH) &&
        ota_version_compare(candidate, installed) != 0)
        return OTA_OFFER_SWITCH;
    return OTA_OFFER_NO;
}

/* A development build is installed, the Hub follows stable or beta, and nothing is offered: the
 * way back needs a release not older than the build's base, which the channel does not have yet
 * (main's VERSION runs ahead of the stable branch while a pre-release is out, and after a bump
 * before its release). The check says so instead of "up to date". */
static inline int ota_no_way_back(const char *installed, int kind, int offered) {
    return !offered && ota_version_is_dev(installed) && (kind == OTA_CH_STABLE || kind == OTA_CH_BETA);
}

/* The check's message in that case; update.sh do_check says the same */
static inline void ota_no_way_back_message(const char *installed, int kind, char *out, size_t sz) {
    char base[48];
    while (*installed == 'v' || *installed == 'V') installed++;
    ota_version_base(installed, base, sizeof(base));
    if (kind == OTA_CH_BETA)
        snprintf(out, sz, "v%s is a development build, and the Beta channel has no release of v%s or newer yet: "
                 "nothing is offered. Install a release with the release bundle (deploy_hub.py), or wait for v%s.",
                 installed, base, base);
    else
        snprintf(out, sz, "v%s is a development build, and the Stable channel has no release of v%s or newer yet: "
                 "nothing is offered. While v%s is a pre-release, choose the Beta channel; otherwise install a release "
                 "with the release bundle (deploy_hub.py).", installed, base, base);
}

#endif /* OTA_CHANNEL_H */
