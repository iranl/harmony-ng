#include "http_api_ota.h"
#include "platform.h"
#include "http_util.h"
#include "config_store.h"
#include "ota_source.h"
#include "ota_channel.h"
#include "harmony_version.h"
#include "http_auth.h"
#include "atomic_file.h"
#include "hub_info.h"
#include "orchestrator.h"
#include "cJSON.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <time.h>
#include <sys/stat.h>
#include <pthread.h>

/* The last check found an update to offer (update.sh check writes it too) */
#define UPDATE_FLAG "/data/harmony/update_available.flag"

/* The flags and latest_version live on flash: written only when they change (an update check
 * with remote_version could be repeated without limit, each one rewriting them) */
static void set_flag_file(const char *path, int on) {
    if (on) {
        if (access(path, F_OK) == 0) return;
        FILE *f = fopen(path, "w");
        if (f) fclose(f);
    } else if (access(path, F_OK) == 0) {
        unlink(path);
    }
}

static void write_latest_version(const char *ver) {
    const char *path = config_store_path("latest_version");
    char cur[64] = {0};
    FILE *rf = fopen(path, "r");
    if (rf) {
        if (fgets(cur, sizeof(cur), rf)) cur[strcspn(cur, "\r\n")] = '\0';
        fclose(rf);
        if (strcmp(cur, ver) == 0) return;
    }
    FILE *wf = fopen(path, "w");
    if (wf) {
        fprintf(wf, "%s\n", ver);
        fclose(wf);
    }
}

/* /tmp/hub_updating.flag: set while update.sh apply runs (its exit removes it). The test build
 * points it, the state file, the apply log and the uptime file elsewhere (HARMONY_TEST_*), and
 * without them at a path that does not exist: a host test never reads or writes the host's /tmp. */
#ifdef TEST_HARNESS
#define OTA_PATH(env, path) do { const char *p = getenv(env); return p && p[0] ? p : "/nonexistent" path; } while (0)
#else
#define OTA_PATH(env, path) return path
#endif
static const char *updating_flag_path(void) { OTA_PATH("HARMONY_TEST_UPDATING_FLAG", "/tmp/hub_updating.flag"); }

/* /tmp/hub_update.state (update.sh), in RAM: state=running|restarting|failed, version=<new> when
 * restarting, run=<id of the apply> (update_run: written once when the apply starts, by this
 * daemon or by update.sh, and carried to restarting or failed), since=<seconds since boot> when
 * written. /tmp/update_apply.log: the output of the apply. */
static const char *update_state_path(void) { OTA_PATH("HARMONY_TEST_UPDATE_STATE", "/tmp/hub_update.state"); }
static const char *update_log_path(void) { OTA_PATH("HARMONY_TEST_UPDATE_LOG", "/tmp/update_apply.log"); }
static const char *uptime_path(void) { OTA_PATH("HARMONY_TEST_UPTIME_FILE", "/proc/uptime"); }

/* The update channel (ota_channel.h, the same file and test override HARMONY_TEST_UPDATE_CHANNEL)
 * and update.sh's state of the last check */
static const char *update_conf_path(void) { OTA_PATH("HARMONY_TEST_UPDATE_CONF", "/data/harmony/update_state.conf"); }

/* The channel the Hub follows: a development channel of a firmware without a development key is
 * the stable channel (update.sh and hub_rf follow stable then too) */
static void read_channel(ota_channel_t *ch) {
    ota_channel_read(ch);
    if (ota_channel_is_dev(ch) && ota_dev_keys_built_in() <= 0) ota_channel_set_stable(ch);
}

/* The wording of the plugin routes: with authentication off every LAN client is an admin */
#define DEV_CHANNEL_AUTH_OFF "Enable authentication before using a development build channel: a development build runs untested code as root on the Hub"
#define DEV_CHANNEL_NO_KEY "No development key in this firmware: it cannot follow development builds"

/* Why a development channel is refused now: NULL when it is not */
static const char *dev_channel_refusal(void) {
    if (ota_dev_keys_built_in() <= 0) return DEV_CHANNEL_NO_KEY;
    if (!http_auth_is_enabled()) return DEV_CHANNEL_AUTH_OFF;
    return NULL;
}

/* The refusal reply of check and apply on a development channel while authentication is off
 * (a Hub put on the channel before authentication was turned off again); NULL otherwise.
 * status "auth_required": the callers answer 403. */
static cJSON *dev_channel_auth_refusal(void) {
    ota_channel_t ch;
    read_channel(&ch);
    if (!ota_channel_is_dev(&ch) || http_auth_is_enabled()) return NULL;
    cJSON *r = cJSON_CreateObject();
    cJSON_AddBoolToObject(r, "ok", 0);
    cJSON_AddStringToObject(r, "status", "auth_required");
    cJSON_AddStringToObject(r, "error", DEV_CHANNEL_AUTH_OFF);
    cJSON_AddStringToObject(r, "channel", ota_channel_kind_name(ch.kind));
    return r;
}

int ota_reply_code(const cJSON *reply, int ok_code, int err_code) {
    if (!reply) return 500;
    const cJSON *st = cJSON_GetObjectItemCaseSensitive(reply, "status");
    if (cJSON_IsString(st) && strcmp(st->valuestring, "auth_required") == 0) return 403;
    const cJSON *ok = cJSON_GetObjectItemCaseSensitive(reply, "ok");
    return (!ok || cJSON_IsTrue(ok)) ? ok_code : err_code;
}

/* The channel fields of update-status and of the channel route's reply */
static void add_channel_fields(cJSON *st, const ota_channel_t *ch) {
    cJSON_AddStringToObject(st, "channel", ota_channel_kind_name(ch->kind));
    cJSON_AddStringToObject(st, "channel_value", ch->value);
    if (ch->kind == OTA_CH_PR) cJSON_AddNumberToObject(st, "channel_pr", (double)ch->pr);
    else cJSON_AddNullToObject(st, "channel_pr");
    if (ch->kind == OTA_CH_BRANCH) cJSON_AddStringToObject(st, "channel_branch", ch->branch);
    else cJSON_AddNullToObject(st, "channel_branch");
}

/* The commit of the installed development build of channel ch (installed_build, written by
 * update.sh from the build's signed manifest): 1 with sha (40 hex), 0 when not known */
static int installed_build_sha(const ota_channel_t *ch, char sha[41]) {
    FILE *f = fopen(config_store_path("installed_build"), "r");
    if (!f) return 0;
    char line[160], ver[64] = "", chan[OTA_BRANCH_MAX + 24] = "", s[64] = "";
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = '\0';
        if (strncmp(line, "version=", 8) == 0) snprintf(ver, sizeof(ver), "%s", line + 8);
        else if (strncmp(line, "channel=", 8) == 0) snprintf(chan, sizeof(chan), "%s", line + 8);
        else if (strncmp(line, "sha=", 4) == 0) snprintf(s, sizeof(s), "%s", line + 4);
    }
    fclose(f);
    const char *v = ver;
    while (*v == 'v' || *v == 'V') v++;
    if (strlen(s) != 40 || strspn(s, "0123456789abcdef") != 40 || strcmp(chan, ch->value) != 0 ||
        strcmp(v, HARMONY_VERSION) != 0)
        return 0;
    memcpy(sha, s, 41);
    return 1;
}

/* v without a leading v when it is a plain version (digits and dots, or x.y.z-N: a host build's
 * own release, PLATFORM_OTA_REVISION; a Hub never sees one), else "" */
static const char *plain_version(const char *v) {
    if (v[0] == 'v' || v[0] == 'V') v++;
    if (!v[0]) return "";
    if (strspn(v, "0123456789.") != strlen(v) && !(ota_version_revision(v) > 0 && ota_version_fields(v))) return "";
    return v;
}

/* Whether remote_ver installs over the air, and its release page: another major version never
 * does (a new system: the release bundle installs it), nor a release whose notice says so
 * (release.json, as update.sh check found it for that version). The page is always the
 * project's GitHub release (release.json is not signed). next_major_version: the next major
 * release named by the v3 branch (VERSION_V4), installed with the release bundle only. */
static void add_release_notice(cJSON *st, const char *remote_ver, int has_update) {
    char line[320], conf_ver[64] = "", inst[8] = "", next[64] = "", url[128];
    FILE *f = fopen(update_conf_path(), "r");
    if (f) {
        while (fgets(line, sizeof(line), f)) {
            line[strcspn(line, "\r\n")] = '\0';
            if (strncmp(line, "remote_version=", 15) == 0) snprintf(conf_ver, sizeof(conf_ver), "%s", line + 15);
            else if (strncmp(line, "ota_installable=", 16) == 0) snprintf(inst, sizeof(inst), "%s", line + 16);
            else if (strncmp(line, "next_major=", 11) == 0) snprintf(next, sizeof(next), "%s", line + 11);
        }
        fclose(f);
    }
    const char *rv = plain_version(remote_ver);
    int same = rv[0] && strcmp(rv, plain_version(conf_ver)) == 0;
    int installable = !(has_update && atoi(rv) != atoi(HARMONY_VERSION)) && !(same && strcmp(inst, "0") == 0);
    ota_channel_t ch;
    read_channel(&ch);
    /* a development channel's builds have no release page: the pull request, main, or for a branch
     * the commit of its installed build, else the branch list (the channel value is the folder,
     * "/" as "-": not always a branch name GitHub knows) */
    char sha[41];
    if (ch.kind == OTA_CH_PR) snprintf(url, sizeof(url), "https://github.com/Harmony-NG/harmony-ng/pull/%ld", ch.pr);
    else if (ch.kind == OTA_CH_BRANCH && installed_build_sha(&ch, sha))
        snprintf(url, sizeof(url), "https://github.com/Harmony-NG/harmony-ng/commit/%s", sha);
    else if (ch.kind == OTA_CH_BRANCH) snprintf(url, sizeof(url), "https://github.com/Harmony-NG/harmony-ng/branches");
    else if (ch.kind == OTA_CH_NIGHTLY) snprintf(url, sizeof(url), "https://github.com/Harmony-NG/harmony-ng/commits/main");
    else snprintf(url, sizeof(url), "%s%s%s", HARMONY_OTA_RELEASES_URL, rv[0] ? "/tag/v" : "", rv);
    cJSON_AddBoolToObject(st, "ota_installable", installable);
    cJSON_AddStringToObject(st, "release_url", url);
    cJSON_AddStringToObject(st, "next_major_version", ota_channel_is_dev(&ch) ? "" : plain_version(next));
    add_channel_fields(st, &ch);
    /* whether this Hub can follow development builds now, and why not */
    const char *refusal = dev_channel_refusal();
    cJSON_AddBoolToObject(st, "dev_channel_available", ota_dev_keys_built_in() > 0);
    cJSON_AddBoolToObject(st, "dev_channel_allowed", refusal == NULL);
    if (refusal) cJSON_AddStringToObject(st, "dev_channel_refusal", refusal);
    else cJSON_AddNullToObject(st, "dev_channel_refusal");
}

/* The build this firmware is (harmony_version.h): a release, or a development build whose
 * version has a fourth field. Compile time only. */
static void add_build_object(cJSON *st) {
    cJSON *b = cJSON_CreateObject();
    cJSON_AddStringToObject(b, "kind", HARMONY_BUILD_KIND);
    cJSON_AddBoolToObject(b, "dev", ota_version_is_dev(HARMONY_VERSION));
    if (strcmp(HARMONY_BUILD_KIND, "pr") == 0 && atol(HARMONY_BUILD_REF) > 0) cJSON_AddNumberToObject(b, "pr", (double)atol(HARMONY_BUILD_REF));
    else cJSON_AddNullToObject(b, "pr");
    if (strcmp(HARMONY_BUILD_KIND, "branch") == 0 && HARMONY_BUILD_REF[0]) cJSON_AddStringToObject(b, "branch", HARMONY_BUILD_REF);
    else cJSON_AddNullToObject(b, "branch");
    cJSON_AddStringToObject(b, "commit", HARMONY_COMMIT);
    cJSON_AddStringToObject(b, "version", HARMONY_VERSION);
    cJSON_AddItemToObject(st, "build", b);
}

/* Whether latest is offered over the running firmware (ota_offer_rule: newer, back from a
 * development build, or a build chosen right after a channel change); update.sh uses the same rule */
static int offered(const char *latest) {
    ota_channel_t ch;
    read_channel(&ch);
    const char *v = latest;
    while (*v == 'v' || *v == 'V') v++;
    return ota_offer_rule(HARMONY_OTA_VERSION, v, ch.kind, ota_channel_switch_matches(&ch)) != OTA_OFFER_NO;
}

/* A development build runs, or the Hub follows a development channel: every "is there an update"
 * answer is the Hub's own check (a client's version is a release version) */
static int dev_involved(void) {
    ota_channel_t ch;
    read_channel(&ch);
    return ota_channel_is_dev(&ch) || ota_version_is_dev(HARMONY_VERSION);
}

/* Seconds since boot (SNTP never steps this clock), -1 when unknown */
static long uptime_secs(void) {
    double up = -1;
    FILE *f = fopen(uptime_path(), "r");
    if (f) {
        if (fscanf(f, "%lf", &up) != 1) up = -1;
        fclose(f);
    }
    return (long)up;
}

/* An apply id: 1 to UPDATE_RUN_MAX - 1 characters of letters, digits and '-' (it goes into the
 * update.sh command line and into the JSON as it is) */
#define UPDATE_RUN_MAX 41
static int update_run_valid(const char *s) {
    size_t n = strlen(s);
    return n > 0 && n < UPDATE_RUN_MAX &&
           strspn(s, "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ-") == n;
}

/* run: the run= id, "" when there is none or it is not valid (may be NULL) */
static void read_update_state(char *state, size_t state_sz, char *ver, size_t ver_sz, char *run,
                              size_t run_sz, long *since) {
    char line[128];
    state[0] = ver[0] = '\0';
    if (run) run[0] = '\0';
    *since = -1;
    FILE *f = fopen(update_state_path(), "r");
    if (!f) return;
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = '\0';
        if (strncmp(line, "state=", 6) == 0) snprintf(state, state_sz, "%s", line + 6);
        else if (strncmp(line, "version=", 8) == 0) snprintf(ver, ver_sz, "%s", line + 8);
        else if (strncmp(line, "since=", 6) == 0) *since = strtol(line + 6, NULL, 10);
        else if (run && strncmp(line, "run=", 4) == 0 && update_run_valid(line + 4))
            snprintf(run, run_sz, "%s", line + 4);
    }
    fclose(f);
}

/* A new apply id: the kernel's random UUID; without it (no sysctl) the uptime in hundredths of a
 * second, this daemon's pid and a counter, which two applies of one daemon never share either.
 * The test build can name another source (HARMONY_TEST_UPDATE_RUN_SOURCE) to take the fallback. */
static void new_update_run(char *out, size_t out_sz) {
    const char *src = "/proc/sys/kernel/random/uuid";
#ifdef TEST_HARNESS
    const char *t = getenv("HARMONY_TEST_UPDATE_RUN_SOURCE");
    if (t && t[0]) src = t;
#endif
    char buf[64] = "";
    FILE *f = fopen(src, "r");
    if (f) {
        if (!fgets(buf, sizeof(buf), f)) buf[0] = '\0';
        fclose(f);
        buf[strcspn(buf, "\r\n")] = '\0';
    }
    if (update_run_valid(buf)) {
        snprintf(out, out_sz, "%s", buf);
        return;
    }
    static unsigned counter;
    double up = 0;
    f = fopen(uptime_path(), "r");
    if (f) {
        if (fscanf(f, "%lf", &up) != 1) up = 0;
        fclose(f);
    }
    snprintf(out, out_sz, "%lx-%lx-%x", (unsigned long)(up * 100), (unsigned long)getpid(), ++counter);
}

/* Last non-empty line of the apply log, and the first error line ("[-] ...": the cause; update.sh
 * adds a last one when it ends with an error) */
static void read_update_log(char *last, size_t last_sz, char *err, size_t err_sz) {
    char line[256];
    last[0] = err[0] = '\0';
    FILE *f = fopen(update_log_path(), "r");
    if (!f) return;
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = '\0';
        if (!line[0]) continue;
        snprintf(last, last_sz, "%s", line);
        if (!err[0] && strncmp(line, "[-]", 3) == 0) snprintf(err, err_sz, "%s", line);
    }
    fclose(f);
}

/* An update that runs longer than 30 minutes is left from a run that never ended (update.sh
 * killed with its parent). Counted on the uptime clock from since= of the state file: a flag
 * written before SNTP set the clock looked "old" at the clock step. Without since= (an update.sh
 * older than the state file) from the flag's date, where a date in the future (the clock was set
 * back after it was written) does not count either. */
static int update_run_active(const char *state, long since) {
    struct stat fst;
    if (stat(updating_flag_path(), &fst) != 0) return 0;
    long up = uptime_secs();
    if (strcmp(state, "running") == 0 && since >= 0 && up >= 0) return up >= since && up - since < 1800;
    time_t now = time(NULL);
    return now >= fst.st_mtime && now - fst.st_mtime < 1800;
}

/* idle, running, restarting (installed, the services restart: update.sh removes the flag at its
 * exit, before the old daemon stops) or failed (the last apply ended with an error; wins over a
 * flag a killed update.sh left behind). target: the version installed, set only when restarting.
 * A restart takes seconds and the new daemon ends the state at its start: "restarting" older
 * than 10 minutes of uptime is over (it would block updates and reboots until a reboot).
 * Whatever the target, a daemon that reads "restarting" is the old one: no daemon ever reads its
 * own restart, since ota_update_state_init() deletes the state before the new daemon serves
 * anything, and a reboot clears /tmp. So a newer target, the same version (a repair: the kernel
 * retry, a kernel_incomplete Hub) and an older one (back from a development build) all report
 * "restarting"; the 10-minute limit ends one that no restart followed. */
static const char *update_state_now(char *target, size_t target_sz, char *run, size_t run_sz) {
    char state[16];
    long since;
    read_update_state(state, sizeof(state), target, target_sz, run, run_sz, &since);
    long up = since >= 0 ? uptime_secs() : -1;
    int restart_over = up >= since && up - since > 600;
    if (strcmp(state, "restarting") == 0 && !restart_over) return "restarting";
    target[0] = '\0';
    if (strcmp(state, "failed") == 0) return "failed";
    return update_run_active(state, since) ? "running" : "idle";
}

/* the test build reads it from HARMONY_TEST_KERNEL_INCOMPLETE, never the host's /tmp */
static const char *kernel_incomplete_path(void) { OTA_PATH("HARMONY_TEST_KERNEL_INCOMPLETE", KERNEL_INCOMPLETE_FLAG); }

static const char *kernel_retry_path(void) { OTA_PATH("HARMONY_TEST_KERNEL_RETRY", KERNEL_RETRY_FLAG); }

int ota_kernel_incomplete(void) {
    return access(kernel_incomplete_path(), F_OK) == 0;
}

/* the retry mark holds the version whose kernel step did not run: it counts only while that
 * version runs (one left by another version, which a deploy or a restore put on, is ignored;
 * update.sh removes it) */
int ota_kernel_retry(void) {
    if (ota_kernel_incomplete()) return 1;
    char v[64] = "";
    FILE *f = fopen(kernel_retry_path(), "r");
    if (!f) return 0;
    if (!fgets(v, sizeof(v), f)) v[0] = '\0';
    fclose(f);
    v[strcspn(v, "\r\n ")] = '\0';
    const char *p = v[0] == 'v' ? v + 1 : v;
    return p[0] && strcmp(p, HARMONY_VERSION) == 0;
}

int ota_update_busy(void) {
    char target[64];
    const char *s = update_state_now(target, sizeof(target), NULL, 0);
    return strcmp(s, "running") == 0 || strcmp(s, "restarting") == 0;
}

/* The daemon that starts is the restart "restarting" waited for (or a deploy, or a restart that
 * did not load the new files): from now on the version it reports tells the result */
void ota_update_state_init(void) {
    char state[16], target[64];
    long since;
    read_update_state(state, sizeof(state), target, sizeof(target), NULL, 0, &since);
    if (strcmp(state, "restarting") == 0) unlink(update_state_path());
}

/* state=running for an apply this daemon starts, with its run id, on the uptime clock */
static void write_running_state(const char *run) {
    FILE *sf = fopen(update_state_path(), "w");
    if (!sf) return;
    long up = uptime_secs();
    fprintf(sf, "state=running\nrun=%s\n", run);
    if (up >= 0) fprintf(sf, "since=%ld\n", up);
    fclose(sf);
}

/* updating, update_state, update_run (whenever the state file names the apply: running,
 * restarting, failed, or idle while its record is still there), update_target (restarting),
 * update_error (failed) and, with_step, update_step (running: the last line of the apply log) */
static void add_update_state(cJSON *obj, int with_step) {
    char target[64], run[UPDATE_RUN_MAX], last[256], err[256];
    const char *ust = update_state_now(target, sizeof(target), run, sizeof(run));
    cJSON_AddBoolToObject(obj, "updating", strcmp(ust, "running") == 0 || strcmp(ust, "restarting") == 0);
    cJSON_AddStringToObject(obj, "update_state", ust);
    if (run[0]) cJSON_AddStringToObject(obj, "update_run", run);
    if (target[0]) cJSON_AddStringToObject(obj, "update_target", target);
    if ((with_step && strcmp(ust, "running") == 0) || strcmp(ust, "failed") == 0) {
        read_update_log(last, sizeof(last), err, sizeof(err));
        if (strcmp(ust, "running") == 0 && last[0]) cJSON_AddStringToObject(obj, "update_step", last);
        if (strcmp(ust, "failed") == 0) cJSON_AddStringToObject(obj, "update_error", err[0] ? err : last);
    }
}

/* update_rolled_back: the update the Hub went back from by itself (update_trial.sh writes the file,
 * the next good update removes it), while the version it went back to runs */
static const char *rolled_back_path(void) { OTA_PATH("HARMONY_TEST_UPDATE_ROLLED_BACK", "/data/harmony/update_rolled_back"); }

static void add_rolled_back(cJSON *obj) {
    char line[128], version[64] = "", to[64] = "", reason[32] = "";
    FILE *f = fopen(rolled_back_path(), "r");
    if (!f) return;
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = '\0';
        if (strncmp(line, "version=", 8) == 0) snprintf(version, sizeof(version), "%s", line + 8);
        else if (strncmp(line, "to=", 3) == 0) snprintf(to, sizeof(to), "%s", line + 3);
        else if (strncmp(line, "reason=", 7) == 0) snprintf(reason, sizeof(reason), "%s", line + 7);
    }
    fclose(f);
    if (!version[0] || strcmp(to, HARMONY_VERSION) != 0) return;
    cJSON *rb = cJSON_AddObjectToObject(obj, "update_rolled_back");
    cJSON_AddStringToObject(rb, "version", version);
    cJSON_AddStringToObject(rb, "to", to);
    cJSON_AddStringToObject(rb, "reason", reason);
}

/* The last check: try_up= the uptime when it ran (the hour between two of the Hub's own checks
 * counts from it), ok_at= the wall time of the last one that got an answer (kept when a later one
 * fails; not written while the clock is not set). In RAM: every check writes it, never the flash,
 * and a reboot forgets it (the Hub's start check comes a few minutes later). Replaced by a rename:
 * state_watch reads it every second, and a file cut for a rewrite would push last_check null.
 * The lock keeps a check and a channel change from undoing each other's write. */
static pthread_mutex_t g_last_check_lock = PTHREAD_MUTEX_INITIALIZER;
static const char *last_check_path(void) { OTA_PATH("HARMONY_TEST_LAST_CHECK", "/tmp/update_last_check"); }

static void read_last_check(long *try_up, long *ok_at) {
    char line[64];
    *try_up = *ok_at = -1;
    FILE *f = fopen(last_check_path(), "r");
    if (!f) return;
    while (fgets(line, sizeof(line), f)) {
        if (strncmp(line, "try_up=", 7) == 0) *try_up = strtol(line + 7, NULL, 10);
        else if (strncmp(line, "ok_at=", 6) == 0) *ok_at = strtol(line + 6, NULL, 10);
    }
    fclose(f);
}

static void write_last_check(long try_up, long ok_at) {
    char text[64];
    snprintf(text, sizeof(text), "try_up=%ld\nok_at=%ld\n", try_up, ok_at);
    (void)atomic_file_write_str(last_check_path(), text);
}

static void record_check(int ok) {
    long try_up, ok_at;
    pthread_mutex_lock(&g_last_check_lock);
    read_last_check(&try_up, &ok_at);
    if (ok && hub_info_boot_time() > 0) ok_at = (long)time(NULL);
    write_last_check(uptime_secs(), ok_at);
    pthread_mutex_unlock(&g_last_check_lock);
}

/* The last check was for another channel: last_check goes (null), the hour since it still counts */
static void forget_last_check(void) {
    long try_up, ok_at;
    pthread_mutex_lock(&g_last_check_lock);
    read_last_check(&try_up, &ok_at);
    if (ok_at > 0) write_last_check(try_up, -1);
    pthread_mutex_unlock(&g_last_check_lock);
}

long ota_last_check_try_up(void) {
    long try_up, ok_at;
    read_last_check(&try_up, &ok_at);
    return try_up;
}

/* What the stored last check offers: remote_ver as remote_version ("v" and the running version
 * when nothing newer is known), 1 when an update is offered. drop: removes a flag the offer rule
 * no longer offers (a flash write only when the flag is there). */
static int stored_offer(char *remote_ver, size_t sz, int drop) {
    snprintf(remote_ver, sz, "v%s", HARMONY_OTA_VERSION);
    int has_update = (access(UPDATE_FLAG, F_OK) == 0);
    FILE *rf = fopen(config_store_path("latest_version"), "r");
    if (rf) {
        char lbuf[64] = {0};
        if (fgets(lbuf, sizeof(lbuf), rf)) {
            lbuf[strcspn(lbuf, "\r\n")] = '\0';
            if (lbuf[0]) {
                has_update = offered(lbuf);
                if (has_update) snprintf(remote_ver, sz, "%s", lbuf);
            }
        }
        fclose(rf);
    }
    if (has_update && !offered(remote_ver)) has_update = 0;
    if (!has_update && drop) set_flag_file(UPDATE_FLAG, 0);
    if (ota_kernel_retry()) has_update = 1;   /* the same version again finishes the kernel */
    return has_update;
}

/* last_check: the wall time of the last check that got an answer, null when none is known since
 * the Hub started */
static void add_last_check(cJSON *obj) {
    long try_up, ok_at;
    read_last_check(&try_up, &ok_at);
    if (ok_at > 0) cJSON_AddNumberToObject(obj, "last_check", (double)ok_at);
    else cJSON_AddNullToObject(obj, "last_check");
}

void ota_update_state_fields(cJSON *obj) {
    if (!obj) return;
    char remote_ver[64];
    add_update_state(obj, 0);
    cJSON_AddBoolToObject(obj, "update_available", stored_offer(remote_ver, sizeof(remote_ver), 0));
    cJSON_AddStringToObject(obj, "remote_version", remote_ver);
    add_last_check(obj);
}

/* GET /api/update-status object */
cJSON *ota_update_status(void) {
    char fw_str[128];
    hub_info_firmware(fw_str, sizeof(fw_str));
    char remote_ver[64];
    int has_update = stored_offer(remote_ver, sizeof(remote_ver), 1);

    cJSON *st = cJSON_CreateObject();
    cJSON_AddBoolToObject(st, "ok", 1);
    cJSON_AddStringToObject(st, "current_version", HARMONY_OTA_VERSION);
    cJSON_AddStringToObject(st, "version", HARMONY_VERSION);
    cJSON_AddStringToObject(st, "local_version", "v" HARMONY_VERSION " (" HARMONY_COMMIT ")");
    cJSON_AddStringToObject(st, "remote_version", remote_ver);
    cJSON_AddStringToObject(st, "commit", HARMONY_COMMIT);
    cJSON_AddStringToObject(st, "build_time", __DATE__ " " __TIME__);
    cJSON_AddStringToObject(st, "fw_version", fw_str);
    cJSON_AddStringToObject(st, "firmware", fw_str);
    char rf_ver[64], bt_ver[64], arch_str[64];
    platform_rf_version(rf_ver, sizeof(rf_ver));
    platform_bt_version(bt_ver, sizeof(bt_ver));
    platform_arch(arch_str, sizeof(arch_str));
    cJSON_AddStringToObject(st, "rf_version", rf_ver);
    cJSON_AddStringToObject(st, "bt_version", bt_ver);
    cJSON_AddStringToObject(st, "arch", arch_str);
    cJSON_AddBoolToObject(st, "update_available", has_update);
    add_last_check(st);
    cJSON_AddBoolToObject(st, "kernel_incomplete", ota_kernel_incomplete());
    add_release_notice(st, remote_ver, has_update);
    add_build_object(st);

    add_update_state(st, 1);
    add_rolled_back(st);
    return st;
}

/* One check of the source at a time: two update.sh check in parallel wrote the same files */
static pthread_mutex_t g_check_lock = PTHREAD_MUTEX_INITIALIZER;

/* Checks the source (update.sh check, else the published VERSION) and records the check; 1 when
 * the source answered. Called with g_check_lock held. */
static int check_source(const char *repo, const char *token) {
    char cmd[512] = {0};
    int have_script = access("/data/harmony/update.sh", X_OK) == 0;
    if (have_script) {
        snprintf(cmd, sizeof(cmd), "/data/harmony/update.sh check '%s' '%s' >/tmp/update_check.log 2>&1", repo, token);
    } else {
        /* no update.sh: the request's source, else the update_repo setting, else the default */
        struct hub_settings hs;
        config_store_get_settings(&hs);
        const char *src = repo[0] && ota_source_url_ok(repo) ? repo :
                          hs.update_repo[0] ? hs.update_repo : HARMONY_OTA_DEFAULT_URL;
        snprintf(cmd, sizeof(cmd),
            "LD_LIBRARY_PATH=/data/harmony/lib /data/harmony/bin/hub_fetch -T 6 -o /tmp/update_latest_version '%s/VERSION' 2>/dev/null", src);
    }
#ifndef TEST_HARNESS
    int ok = system(cmd) == 0;
    if (!have_script) {
        /* into RAM first: latest_version is written to flash only when it changes */
        char ver[64] = "";
        FILE *f = fopen("/tmp/update_latest_version", "r");
        if (f) {
            if (!fgets(ver, sizeof(ver), f)) ver[0] = '\0';
            fclose(f);
            unlink("/tmp/update_latest_version");
        }
        ver[strcspn(ver, "\r\n")] = '\0';
        ok = ok && ver[0];
        if (ok) write_latest_version(ver);
    }
#else
    /* test build: no network; HARMONY_TEST_UPDATE_CHECK_MS simulates a slow check */
    const char *delay = getenv("HARMONY_TEST_UPDATE_CHECK_MS");
    if (delay && atoi(delay) > 0) usleep((useconds_t)atoi(delay) * 1000);
    int ok = 1;
#endif
    record_check(ok);
    return ok;
}

/* The update check. wait 0: returns NULL at once when another check of the source runs (*ok -1).
 * ok (may be NULL): 1 when the source answered or a client gave the version, else 0. */
static cJSON *update_check(const cJSON *params, int wait, int *ok) {
    if (ok) *ok = 1;
    cJSON *refused = dev_channel_auth_refusal();
    if (refused) return refused;
    const cJSON *p = params;
    char repo[256] = {0};
    char token[128] = {0};
    char client_remote_ver[64] = {0};
    if (p) {
        cJSON *j_repo = cJSON_GetObjectItemCaseSensitive(p, "repo");
        if (j_repo && cJSON_IsString(j_repo) && j_repo->valuestring && j_repo->valuestring[0]) {
            strncpy(repo, j_repo->valuestring, sizeof(repo) - 1);
        }
        cJSON *j_tok = cJSON_GetObjectItemCaseSensitive(p, "token");
        if (j_tok && cJSON_IsString(j_tok) && j_tok->valuestring && j_tok->valuestring[0]) {
            strncpy(token, j_tok->valuestring, sizeof(token) - 1);
        }
        cJSON *j_ver = cJSON_GetObjectItemCaseSensitive(p, "remote_version");
        if (!j_ver) j_ver = cJSON_GetObjectItemCaseSensitive(p, "version");
        if (j_ver && cJSON_IsString(j_ver) && j_ver->valuestring && j_ver->valuestring[0]) {
            strncpy(client_remote_ver, j_ver->valuestring, sizeof(client_remote_ver) - 1);
        }
    }

    if (repo[0] && !is_safe_param(repo, "/.:-_@~")) repo[0] = '\0';
    if (token[0] && !is_safe_param(token, "-_")) token[0] = '\0';

    /* a client's version is a release version: never on a development channel or build */
    if (client_remote_ver[0] && dev_involved()) client_remote_ver[0] = '\0';
    if (client_remote_ver[0]) {
        char clean_ver[64] = {0};
        const char *src = client_remote_ver;
        if (src[0] == 'v' || src[0] == 'V') src++;
        strncpy(clean_ver, src, sizeof(clean_ver) - 1);
        /* HARMONY_OTA_VERSION: a host build's x.y.z-N compares its revision too */
        int newer = ota_version_compare(clean_ver, HARMONY_OTA_VERSION) > 0;
        write_latest_version(newer ? clean_ver : HARMONY_OTA_VERSION);
        set_flag_file(UPDATE_FLAG, newer);
        record_check(1);
    } else {
        if (wait) {
            pthread_mutex_lock(&g_check_lock);
        } else if (pthread_mutex_trylock(&g_check_lock) != 0) {
            if (ok) *ok = -1;
            return NULL;
        }
        int got = check_source(repo, token);
        pthread_mutex_unlock(&g_check_lock);
        if (ok) *ok = got;
    }

    char remote_ver[64] = HARMONY_OTA_VERSION;
    int has_update = 0;
    FILE *rf = fopen(config_store_path("latest_version"), "r");
    if (rf) {
        char lbuf[64] = {0};
        if (fgets(lbuf, sizeof(lbuf), rf)) {
            char *nl = strchr(lbuf, '\n'); if (nl) *nl = '\0';
            nl = strchr(lbuf, '\r'); if (nl) *nl = '\0';
            if (strlen(lbuf) > 0) {
                const char *clean = (lbuf[0] == 'v' || lbuf[0] == 'V') ? lbuf + 1 : lbuf;
                snprintf(remote_ver, sizeof(remote_ver), "%s", clean);
                has_update = offered(clean);
                set_flag_file(UPDATE_FLAG, has_update);
            }
        }
        fclose(rf);
    }

    if (ota_kernel_retry()) has_update = 1;   /* the same version again finishes the kernel */
    cJSON *notice = cJSON_CreateObject();
    add_release_notice(notice, remote_ver, has_update);
    int installable = cJSON_IsTrue(cJSON_GetObjectItem(notice, "ota_installable"));
    char msg[384];
    ota_channel_t now;
    read_channel(&now);
    if (has_update && !installable) {
        snprintf(msg, sizeof(msg), "v%s is available. It is not installed as an online update: install it with the "
                 "release bundle (%s).", remote_ver, cJSON_GetObjectItem(notice, "release_url")->valuestring);
    } else if (has_update) {
        snprintf(msg, sizeof(msg), "Update available: v%s (Current: v%s)", remote_ver, HARMONY_OTA_VERSION);
    } else if (ota_no_way_back(HARMONY_VERSION, now.kind, has_update)) {
        /* a development build on stable or beta, nothing offered: not "up to date" */
        ota_no_way_back_message(HARMONY_VERSION, now.kind, msg, sizeof(msg));
    } else if (cJSON_GetObjectItem(notice, "next_major_version")->valuestring[0]) {
        const char *nv = cJSON_GetObjectItem(notice, "next_major_version")->valuestring;
        snprintf(msg, sizeof(msg), "Hub binaries and WebUI are up to date (v%s). v%s is available: install it with the "
                 "release bundle (https://github.com/Harmony-NG/harmony-ng/releases/tag/v%s).", HARMONY_OTA_VERSION, nv, nv);
    } else {
        snprintf(msg, sizeof(msg), "Hub binaries and WebUI are up to date (v%s).", HARMONY_OTA_VERSION);
    }

    cJSON *st = cJSON_CreateObject();
    cJSON_AddBoolToObject(st, "ok", 1);
    cJSON_AddStringToObject(st, "current_version", HARMONY_OTA_VERSION);
    cJSON_AddStringToObject(st, "remote_version", remote_ver);
    cJSON_AddStringToObject(st, "message", msg);
    cJSON_AddBoolToObject(st, "has_update", has_update);
    cJSON_AddBoolToObject(st, "update_available", has_update);
    for (cJSON *it = notice->child; it; it = it->next) cJSON_AddItemToObject(st, it->string, cJSON_Duplicate(it, 1));
    cJSON_Delete(notice);
    return st;
}

/* POST /api/update-check: runs update.sh check (or fetches the published VERSION), which can take
 * several seconds: callers on the main loop run it on a thread (hub_cmd.c). params: repo, token,
 * remote_version (all optional), or NULL. Waits for a check that runs already. */
cJSON *ota_update_check(const cJSON *params) {
    return update_check(params, 1, NULL);
}

int ota_update_check_auto(void) {
    int ok;
    cJSON_Delete(update_check(NULL, 0, &ok));
    return ok;
}

/* POST /api/update-apply: starts update.sh apply in the background and returns at once */
cJSON *ota_update_apply(const cJSON *params) {
    cJSON *refused = dev_channel_auth_refusal();
    if (refused) return refused;
    const cJSON *p = params;
    char repo[256] = {0};
    char token[128] = {0};
    if (p) {
        cJSON *j_repo = cJSON_GetObjectItemCaseSensitive(p, "repo");
        if (j_repo && cJSON_IsString(j_repo) && j_repo->valuestring && j_repo->valuestring[0]) {
            strncpy(repo, j_repo->valuestring, sizeof(repo) - 1);
        }
        cJSON *j_tok = cJSON_GetObjectItemCaseSensitive(p, "token");
        if (j_tok && cJSON_IsString(j_tok) && j_tok->valuestring && j_tok->valuestring[0]) {
            strncpy(token, j_tok->valuestring, sizeof(token) - 1);
        }
    }

    if (repo[0] && !is_safe_param(repo, "/.:-_@~")) repo[0] = '\0';
    if (token[0] && !is_safe_param(token, "-_")) token[0] = '\0';

    /* One update at a time: a second apply while one runs (a double click, two browser tabs)
     * started a second update.sh in the same work directory, and one while the services restart
     * after an update overwrote its state. A run that never ended does not block
     * (update_run_active). */
    if (ota_update_busy()) {
        cJSON *busy = cJSON_CreateObject();
        cJSON_AddBoolToObject(busy, "ok", 0);
        cJSON_AddStringToObject(busy, "status", "busy");
        cJSON_AddStringToObject(busy, "error", "A software update is already running");
        return busy;
    }
    char run[UPDATE_RUN_MAX];
    new_update_run(run, sizeof(run));
#ifdef TEST_HARNESS
    if (getenv("HARMONY_TEST_UPDATING_FLAG"))
#endif
    {
        FILE *uf = fopen(updating_flag_path(), "w");
        if (uf) fclose(uf);
    }
#ifdef TEST_HARNESS
    if (getenv("HARMONY_TEST_UPDATE_STATE"))
#endif
    write_running_state(run); /* replaces the state of an earlier run; an older update.sh writes none */

    /* The fallback (no update.sh) installs nothing and only restarts the services: it removes the
     * flag first ("init.sh stop" kills this shell, whose command line names init.sh), and the
     * services get /dev/null, not the apply log, as their output. update.sh writes its states
     * with the run id it gets here (HARMONY_UPDATE_RUN), so the apply keeps one id throughout. */
    char cmd[832] = {0};
    snprintf(cmd, sizeof(cmd),
        "/bin/sh -c 'sleep 1; if [ -x /data/harmony/update.sh ]; then HARMONY_UPDATE_RUN=%s /data/harmony/update.sh apply \"%s\" \"%s\"; else rm -f /tmp/hub_updating.flag /tmp/hub_update.state; /data/harmony/scripts/init.sh restart >/dev/null 2>&1 </dev/null; fi' >/tmp/update_apply.log 2>&1 &",
        run, repo, token);
#ifndef TEST_HARNESS
    system(cmd);
#else
    printf("[*] update-apply (test build, not run): %s\n", cmd); /* never run the updater on a test host */
#endif

    cJSON *st = cJSON_CreateObject();
    cJSON_AddBoolToObject(st, "ok", 1);
    cJSON_AddStringToObject(st, "status", "applying");
    cJSON_AddStringToObject(st, "message", "Software update triggered. Hub services downloading and applying in background.");
    cJSON_AddStringToObject(st, "update_run", run); /* the client knows its own run before any state of it is seen */
    return st;
}

/* update.sh restarts the Hub services at the end of an update (and so does the fallback): one
 * that came while an activity switch ran cut it in the middle and left the devices half switched.
 * A request is refused while a switch runs, one is queued, or the steps after the switch point are
 * still being sent; update.sh itself also waits for the switch before its restart. */
cJSON *ota_update_apply_blocked(void) {
    /* one reading of the orchestrator: read one by one, the end of a transition and the start of
     * the request queued behind it could look like a Hub with nothing to do */
    orch_status_t os;
    orch_get_status(&os);
    const char *queued = os.queued;
    int has_queued = queued[0] != '\0';
    int busy = os.busy;
    int sending = os.sending;
    if (!busy && !sending && !has_queued) return NULL;
    cJSON *o = cJSON_CreateObject();
    cJSON_AddBoolToObject(o, "ok", 0);
    cJSON_AddStringToObject(o, "status", "activity_switch");
    cJSON_AddStringToObject(o, "error", "An activity switch is running: start the update again when it has finished");
    cJSON_AddBoolToObject(o, "busy", busy);
    cJSON_AddBoolToObject(o, "sending", sending);
    if (has_queued) cJSON_AddStringToObject(o, "queued", queued);
    else cJSON_AddNullToObject(o, "queued");
    return o;
}

/* The remote image hub_rf keeps in /tmp after a transfer that can be resumed (rf_ota.c), with
 * its manifest and the record of the channel it was checked for. The test build moves the
 * directory (HARMONY_TEST_REMOTE_OTA_DIR). */
static const char *remote_ota_dir(void) { OTA_PATH("HARMONY_TEST_REMOTE_OTA_DIR", "/tmp"); }

/* A channel change, or the development channel dropped: a retained remote image was checked for
 * the channel before, and a retry sends it without a new check */
static void drop_retained_remote_image(void) {
    static const char *const names[] = { "remote_ui.ota.gz", "remote_manifest.json", "remote_manifest.json.sig",
                                         "remote_ui.ota.channel", "remote_ui-shared.ota.gz",
                                         "remote_ui-shared.ota.channel" };
    char p[256];
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        snprintf(p, sizeof(p), "%s/%s", remote_ota_dir(), names[i]);
        unlink(p);
    }
}

/* Writes the channel file and the one-shot marker for ch; 0 when written */
static int write_channel(const ota_channel_t *ch) {
    char line[OTA_BRANCH_MAX + 24];
    snprintf(line, sizeof(line), "%s\n", ch->value);
    if (ch->kind == OTA_CH_STABLE) {
        if (unlink(ota_channel_path()) != 0 && access(ota_channel_path(), F_OK) == 0) return -1;
    } else if (atomic_file_write_str(ota_channel_path(), line) != 0) {
        return -1;
    }
    /* the one-shot marker: a build of the development channel chosen now installs even when it
     * is older than the installed one (update.sh removes it after the next good update) */
    if (ota_channel_is_dev(ch)) atomic_file_write_str(ota_channel_switch_path(), line);
    else unlink(ota_channel_switch_path());
    return 0;
}

cJSON *ota_update_channel_set(const cJSON *params, int *code) {
    return ota_update_channel_set_unless(params, code, NULL);
}

cJSON *ota_update_channel_set_unless(const cJSON *params, int *code, const char *dev_refusal) {
    cJSON *st = cJSON_CreateObject();
    *code = 200;
    const cJSON *jch = params ? cJSON_GetObjectItemCaseSensitive(params, "channel") : NULL;
    const cJSON *jpr = params ? cJSON_GetObjectItemCaseSensitive(params, "pr") : NULL;
    const cJSON *jbr = params ? cJSON_GetObjectItemCaseSensitive(params, "branch") : NULL;
    char value[OTA_BRANCH_MAX + 24] = "";
    if (cJSON_IsString(jch) && jch->valuestring) {
        const char *c = jch->valuestring;
        if (strcmp(c, "pr") == 0) {
            long n = 0;
            if (cJSON_IsNumber(jpr) && jpr->valuedouble == (double)(long)jpr->valuedouble) n = (long)jpr->valuedouble;
            else if (cJSON_IsString(jpr) && jpr->valuestring && jpr->valuestring[0] &&
                     strspn(jpr->valuestring, "0123456789") == strlen(jpr->valuestring) && strlen(jpr->valuestring) <= 6)
                n = atol(jpr->valuestring);
            if (n >= 1 && n <= OTA_PR_MAX) snprintf(value, sizeof(value), "pr:%ld", n);
        } else if (strcmp(c, "branch") == 0) {
            if (cJSON_IsString(jbr) && jbr->valuestring && strlen(jbr->valuestring) <= OTA_BRANCH_MAX)
                snprintf(value, sizeof(value), "branch:%s", jbr->valuestring);
        } else if (strlen(c) < sizeof(value)) {
            snprintf(value, sizeof(value), "%s", c);
        }
    }
    ota_channel_t want;
    if (!value[0] || ota_channel_parse(value, &want) != 0) {
        *code = 400;
        cJSON_AddBoolToObject(st, "ok", 0);
        cJSON_AddStringToObject(st, "error", "channel must be \"stable\", \"beta\", \"nightly\", \"pr\" with a pull request number "
                                "(1-999999) or \"branch\" with a published branch folder name");
        return st;
    }
    if (ota_channel_is_dev(&want)) {
        const char *refusal = dev_channel_refusal();
        if (!refusal && dev_refusal) refusal = dev_refusal;
        if (refusal) {
            *code = ota_dev_keys_built_in() <= 0 ? 400 : 403;
            cJSON_AddBoolToObject(st, "ok", 0);
            cJSON_AddStringToObject(st, "error", refusal);
            return st;
        }
    }
    if (ota_update_busy()) {
        *code = 409;
        cJSON_AddBoolToObject(st, "ok", 0);
        cJSON_AddStringToObject(st, "status", "busy");
        cJSON_AddStringToObject(st, "error", "A software update is running: change the channel when it has finished");
        return st;
    }
    ota_channel_t cur;
    read_channel(&cur);
    if (strcmp(cur.value, want.value) != 0) {
        if (write_channel(&want) != 0) {
            *code = 500;
            cJSON_AddBoolToObject(st, "ok", 0);
            cJSON_AddStringToObject(st, "error", "Could not write the update channel");
            return st;
        }
        /* the last check was for the other channel: its version, its flag, and its source (which
         * hub_rf and the remote commands would otherwise still use) */
        unlink(config_store_path("latest_version"));
        set_flag_file(UPDATE_FLAG, 0);
        unlink(update_conf_path());
        forget_last_check();
        drop_retained_remote_image();
    }
    read_channel(&cur);
    int ok = strcmp(cur.value, want.value) == 0;
    if (!ok) *code = 500;
    cJSON_AddBoolToObject(st, "ok", ok);
    add_channel_fields(st, &cur);
    return st;
}

/* Authentication turned off (or found off at start) while a development channel is set: back to
 * stable, so neither update.sh nor hub_rf follows the development channel without a login. The
 * channel file, the one-shot marker and the last check of the development channel go. */
int ota_channel_drop_dev_if_auth_off(void) {
    ota_channel_t cur;
    ota_channel_read(&cur);
    if (!ota_channel_is_dev(&cur) || http_auth_is_enabled()) return 0;
    unlink(ota_channel_path());
    unlink(ota_channel_switch_path());
    unlink(config_store_path("latest_version"));
    set_flag_file(UPDATE_FLAG, 0);
    unlink(update_conf_path());
    forget_last_check();
    drop_retained_remote_image();
    printf("[*] OTA: authentication is off, update channel %s set back to stable\n", cur.value);
    return 1;
}

/* the development build list: update.sh dev-list writes it; the test build reads
 * HARMONY_TEST_DEV_INDEX and runs nothing */
static const char *dev_index_path(void) { OTA_PATH("HARMONY_TEST_DEV_INDEX", "/tmp/update_dev_index.json"); }

#define DEV_INDEX_MAX (256 * 1024)
#define DEV_BUILDS_MAX 64
#define DEV_TITLE_MAX 200

/* A copy of untrusted text for display: control characters out, at most max bytes, never a cut
 * UTF-8 sequence. The web UIs still show it as text only. */
static void clean_text(const char *in, char *out, size_t max) {
    size_t o = 0;
    for (const unsigned char *p = (const unsigned char *)in; *p && o < max; p++) {
        if (*p < 0x20 || *p == 0x7f) continue;
        out[o++] = (char)*p;
    }
    /* a sequence cut at the end goes (its lead byte and the continuation bytes that came) */
    size_t lead = o;
    while (lead > 0 && ((unsigned char)out[lead - 1] & 0xC0) == 0x80) lead--;
    if (lead > 0 && ((unsigned char)out[lead - 1] & 0x80)) {
        unsigned char c = (unsigned char)out[lead - 1];
        size_t want = (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : (c & 0xF8) == 0xF0 ? 4 : 0;
        if (want == 0 || o - (lead - 1) < want) o = lead - 1;
    }
    out[o] = '\0';
}

static int is_hex40(const char *s) {
    if (!s || strlen(s) != 40) return 0;
    for (; *s; s++) if (!((*s >= '0' && *s <= '9') || (*s >= 'a' && *s <= 'f'))) return 0;
    return 1;
}

static int is_utc_stamp(const char *s) {
    /* 2026-11-29T02:30:00Z */
    if (!s || strlen(s) != 20) return 0;
    for (int i = 0; i < 20; i++) {
        char c = s[i];
        if (i == 4 || i == 7) { if (c != '-') return 0; }
        else if (i == 10) { if (c != 'T') return 0; }
        else if (i == 13 || i == 16) { if (c != ':') return 0; }
        else if (i == 19) { if (c != 'Z') return 0; }
        else if (c < '0' || c > '9') return 0;
    }
    return 1;
}

/* One entry of index.json, checked field by field; NULL when it is not usable */
static cJSON *dev_build_entry(const cJSON *e, const ota_channel_t *cur) {
    if (!cJSON_IsObject(e)) return NULL;
    const cJSON *kind = cJSON_GetObjectItemCaseSensitive(e, "kind");
    const cJSON *chv = cJSON_GetObjectItemCaseSensitive(e, "channel");
    const cJSON *ver = cJSON_GetObjectItemCaseSensitive(e, "version");
    const cJSON *sha = cJSON_GetObjectItemCaseSensitive(e, "sha");
    const cJSON *plat = cJSON_GetObjectItemCaseSensitive(e, "platform");
    if (!cJSON_IsString(kind) || !cJSON_IsString(chv) || !cJSON_IsString(ver) || !cJSON_IsString(plat)) return NULL;
    if (strcmp(plat->valuestring, HARMONY_OTA_PLATFORM) != 0) return NULL; /* another system's build */
    ota_channel_t ch;
    if (ota_channel_parse(chv->valuestring, &ch) != 0 || !ota_channel_is_dev(&ch) ||
        strcmp(ch.value, chv->valuestring) != 0 || strcmp(ota_channel_kind_name(ch.kind), kind->valuestring) != 0)
        return NULL;
    if (!ota_version_is_dev(ver->valuestring) || strlen(ver->valuestring) > 31 || ver->valuestring[0] == 'v') return NULL;
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "kind", ota_channel_kind_name(ch.kind));
    cJSON_AddStringToObject(o, "channel", ch.value);
    if (ch.kind == OTA_CH_PR) cJSON_AddNumberToObject(o, "pr", (double)ch.pr);
    else cJSON_AddNullToObject(o, "pr");
    char buf[DEV_TITLE_MAX + 1];
    const cJSON *br = cJSON_GetObjectItemCaseSensitive(e, "branch");
    if (ch.kind == OTA_CH_BRANCH) {
        cJSON_AddStringToObject(o, "folder", ch.branch);
        clean_text(cJSON_IsString(br) ? br->valuestring : ch.branch, buf, DEV_TITLE_MAX);
        cJSON_AddStringToObject(o, "branch", buf);
    } else {
        cJSON_AddNullToObject(o, "folder");
        cJSON_AddNullToObject(o, "branch");
    }
    const cJSON *title = cJSON_GetObjectItemCaseSensitive(e, "title");
    clean_text(cJSON_IsString(title) ? title->valuestring : "", buf, DEV_TITLE_MAX);
    cJSON_AddStringToObject(o, "title", buf);
    cJSON_AddStringToObject(o, "version", ver->valuestring);
    if (cJSON_IsString(sha) && is_hex40(sha->valuestring)) cJSON_AddStringToObject(o, "sha", sha->valuestring);
    else cJSON_AddNullToObject(o, "sha");
    const cJSON *at = cJSON_GetObjectItemCaseSensitive(e, "built_at");
    if (cJSON_IsString(at) && is_utc_stamp(at->valuestring)) cJSON_AddStringToObject(o, "built_at", at->valuestring);
    else cJSON_AddNullToObject(o, "built_at");
    const cJSON *size = cJSON_GetObjectItemCaseSensitive(e, "size");
    if (cJSON_IsNumber(size) && size->valuedouble >= 0 && size->valuedouble <= 64.0 * 1024 * 1024)
        cJSON_AddNumberToObject(o, "size", (double)(long)size->valuedouble);
    else cJSON_AddNullToObject(o, "size");
    cJSON_AddBoolToObject(o, "installed", strcmp(ver->valuestring, HARMONY_VERSION) == 0);
    cJSON_AddBoolToObject(o, "selected", strcmp(ch.value, cur->value) == 0);
    return o;
}

cJSON *ota_dev_builds(int *code) {
    cJSON *st = cJSON_CreateObject();
    *code = 200;
    const char *refusal = dev_channel_refusal();
    if (refusal) {
        *code = ota_dev_keys_built_in() <= 0 ? 400 : 403;
        cJSON_AddBoolToObject(st, "ok", 0);
        cJSON_AddStringToObject(st, "error", refusal);
        return st;
    }
#ifndef TEST_HARNESS
    if (system("/data/harmony/update.sh dev-list >/tmp/update_dev_list.log 2>&1") != 0) {
        *code = 502;
        cJSON_AddBoolToObject(st, "ok", 0);
        cJSON_AddStringToObject(st, "error", "Could not fetch the list of development builds (see /tmp/update_dev_list.log)");
        return st;
    }
#endif
    char *text = NULL;
    FILE *f = fopen(dev_index_path(), "r");
    if (f) {
        text = malloc(DEV_INDEX_MAX + 1);
        size_t n = text ? fread(text, 1, DEV_INDEX_MAX + 1, f) : 0;
        if (text && n <= DEV_INDEX_MAX) text[n] = '\0';
        else { free(text); text = NULL; }
        fclose(f);
    }
    cJSON *idx = text ? cJSON_Parse(text) : NULL;
    free(text);
    const cJSON *list = cJSON_GetObjectItemCaseSensitive(idx, "builds");
    if (!cJSON_IsArray(list)) {
        cJSON_Delete(idx);
        *code = 502;
        cJSON_AddBoolToObject(st, "ok", 0);
        cJSON_AddStringToObject(st, "error", "The list of development builds is missing or not valid");
        return st;
    }
    ota_channel_t cur;
    read_channel(&cur);
    cJSON *out = cJSON_CreateArray();
    int n = 0;
    const cJSON *e;
    cJSON_ArrayForEach(e, list) {
        if (n >= DEV_BUILDS_MAX) break;
        cJSON *o = dev_build_entry(e, &cur);
        if (o) {
            cJSON_AddItemToArray(out, o);
            n++;
        }
    }
    cJSON_Delete(idx);
    cJSON_AddBoolToObject(st, "ok", 1);
    cJSON_AddStringToObject(st, "platform", HARMONY_OTA_PLATFORM);
    cJSON_AddItemToObject(st, "builds", out);
    return st;
}

int http_api_ota_handle(int client_fd, const char *method, const char *clean_path,
                        const char *query, const char *body, const char *req) {
    (void)query;
    (void)req;

    /* Route: GET /api/update-status */
    if (strcmp(clean_path, "/api/update-status") == 0 && strcmp(method, "GET") == 0) {
        cJSON *st = ota_update_status();
        send_cjson_resp(client_fd, 200, st);
        cJSON_Delete(st);
        close(client_fd);
        return 1;
    }

    /* Route: GET/POST /api/update-check-state or /api/update-check */
    if ((strcmp(clean_path, "/api/update-check-state") == 0 || strcmp(clean_path, "/api/update-check") == 0) &&
        (strcmp(method, "POST") == 0 || strcmp(method, "GET") == 0)) {
        cJSON *p = parse_request_params(body);
        cJSON *st = ota_update_check(p);
        cJSON_Delete(p);
        send_cjson_resp(client_fd, ota_reply_code(st, 200, 200), st);
        cJSON_Delete(st);
        close(client_fd);
        return 1;
    }

    /* Route: POST /api/update-channel (admin): {"channel": "stable" | "beta" | "nightly"}, {"channel":
     * "pr", "pr": 317}, {"channel": "branch", "branch": "<folder>"} (or the value "pr:317"). The
     * same as the update_channel action of the command channel (ota_update_channel_set). */
    if (strcmp(clean_path, "/api/update-channel") == 0 && strcmp(method, "POST") == 0) {
        cJSON *p = parse_request_params(body);
        int code = 200;
        cJSON *st = ota_update_channel_set(p, &code);
        cJSON_Delete(p);
        send_cjson_resp(client_fd, code, st);
        cJSON_Delete(st);
        close(client_fd);
        return 1;
    }

    /* Route: GET /api/update-dev-builds (admin): the published development builds of this platform */
    if (strcmp(clean_path, "/api/update-dev-builds") == 0 && strcmp(method, "GET") == 0) {
        int code = 200;
        cJSON *st = ota_dev_builds(&code);
        send_cjson_resp(client_fd, code, st);
        cJSON_Delete(st);
        close(client_fd);
        return 1;
    }

    /* Route: POST /api/update-apply */
    if (strcmp(clean_path, "/api/update-apply") == 0 && strcmp(method, "POST") == 0) {
        cJSON *blocked = ota_update_apply_blocked();
        if (blocked) {
            send_cjson_resp(client_fd, 409, blocked);
            cJSON_Delete(blocked);
            close(client_fd);
            return 1;
        }

        cJSON *p = parse_request_params(body);
        cJSON *st = ota_update_apply(p);
        cJSON_Delete(p);
        send_cjson_resp(client_fd, ota_reply_code(st, 200, 409), st);
        cJSON_Delete(st);
        close(client_fd);
        return 1;
    }

    return 0;
}
