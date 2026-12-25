/* Encrypted configuration backups to a secret GitHub gist: the thread, the private settings file
 * and the calls to GitHub through hub_fetch (TLS and the sealing are hub_fetch's: hub_daemon carries
 * no BearSSL). The rules are in backup_gist.c; docs/API.md 9.3. */
#include "backup_gist_daemon.h"

#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "atomic_file.h"
#include "backup_gist.h"
#include "config_store.h"
#include "http_api_backup.h"
#include "http_util.h"
#include "hub_log.h"
#include "tls_client.h"

#define GITHUB_API "https://api.github.com"
#define GIST_RAW "https://gist.githubusercontent.com"
#define GIST_FILE_MAX (3 * 1024 * 1024)       /* a sealed backup as hub_fetch takes it, with room */
#define GIST_ANSWER_MAX 65536                 /* the start of an answer (gist_scan_field) */

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static int g_running;
static int g_job_manual;
/* when the settings file could not be saved: the last try is kept here, so a full flash does not
 * start an upload at every check, and the failure is reported */
static long long g_unsaved_try;
static char g_job_label[GIST_LABEL_MAX];

#ifdef TEST_HARNESS
/* the tests point the Hub at a local stand-in for GitHub */
static const char *api_base(void) { const char *e = getenv("HARMONY_TEST_GITHUB_API"); return e && *e ? e : GITHUB_API; }
static const char *raw_base(void) { const char *e = getenv("HARMONY_TEST_GIST_RAW"); return e && *e ? e : GIST_RAW; }
static const char *conf_path(void) { return GIST_CONF; }   /* the mock root maps /data */
#else
static const char *api_base(void) { return GITHUB_API; }
static const char *raw_base(void) { return GIST_RAW; }
static const char *conf_path(void) { return GIST_CONF; }
#endif

/* --- the settings file (mode 600: the token and the passphrase) --- */

static void conf_load(gist_conf *c)
{
    char *txt = read_file_text_alloc(conf_path(), 65536, NULL);
    if (gist_conf_parse(txt, c) != 0) memset(c, 0, sizeof(*c));
    if (txt) {
        memset(txt, 0, strlen(txt));
        free(txt);
    }
}

static int conf_save(const gist_conf *c)
{
    char *txt = gist_conf_print(c);
    if (!txt) return -1;
    /* made private before anything is in it; atomic_file_write keeps the mode */
    int fd = open(conf_path(), O_WRONLY | O_CREAT, 0600);
    if (fd >= 0) close(fd);
    chmod(conf_path(), 0600);
    int rc = atomic_file_write_str(conf_path(), txt);
    memset(txt, 0, strlen(txt));
    free(txt);
    return rc;
}

/* --- files in a private folder of /tmp --- */

typedef struct {
    char dir[32];
} scratch;

static int scratch_open(scratch *s)
{
    snprintf(s->dir, sizeof s->dir, "/tmp/hub_gist.XXXXXX");
    return mkdtemp(s->dir) ? 0 : -1;  /* mode 700 */
}

static void scratch_path(const scratch *s, const char *name, char *out, size_t sz)
{
    snprintf(out, sz, "%s/%s", s->dir, name);
}

static int scratch_write(const scratch *s, const char *name, const void *data, size_t len)
{
    char p[64];
    scratch_path(s, name, p, sizeof p);
    int fd = open(p, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) return -1;
    size_t done = 0;
    while (done < len) {
        ssize_t n = write(fd, (const char *)data + done, len - done);
        if (n <= 0) break;
        done += (size_t)n;
    }
    return close(fd) == 0 && done == len ? 0 : -1;
}

/* a secret file: overwritten before it goes */
static void scratch_shred(const scratch *s, const char *name)
{
    char p[64];
    scratch_path(s, name, p, sizeof p);
    struct stat st;
    int fd = open(p, O_WRONLY);
    if (fd >= 0 && fstat(fd, &st) == 0) {
        char zero[512] = {0};
        for (off_t left = st.st_size; left > 0; left -= (off_t)sizeof zero)
            if (write(fd, zero, left < (off_t)sizeof zero ? (size_t)left : sizeof zero) <= 0) break;
    }
    if (fd >= 0) close(fd);
    unlink(p);
}

static void scratch_close(scratch *s)
{
    static const char *const names[] = { "plain", "pass", "sealed", "body", "head", "out", "status", NULL };
    for (int i = 0; names[i]; i++) scratch_shred(s, names[i]);
    rmdir(s->dir);
}

/* --- hub_fetch --- */

/* --seal / --open of in into out with the passphrase: 0, 3 (wrong passphrase), else an error */
static int run_seal(const scratch *s, int sealing, const char *pass, const char *in, const char *out)
{
    char ppass[64], pin[64], pout[64];
    scratch_path(s, "pass", ppass, sizeof ppass);
    scratch_path(s, in, pin, sizeof pin);
    scratch_path(s, out, pout, sizeof pout);
    char line[GIST_PASS_MAX + 2];
    int n = snprintf(line, sizeof line, "%s\n", pass);
    if (n < 0 || (size_t)n >= sizeof line || scratch_write(s, "pass", line, (size_t)n) != 0) return -1;
    memset(line, 0, sizeof line);
    char *argv[] = { (char *)hub_fetch_path(), sealing ? "--seal" : "--open", ppass, pin, pout, NULL };
    /* PBKDF2 takes about 6 s on the Hub; a large bundle a little more */
    int rc = run_argv_limited(argv, pout, GIST_FILE_MAX * 2L, 120000);
    scratch_shred(s, "pass");
    return rc;
}

/* One GitHub request: the HTTP status (0 when none came), the start of the answer in head; the
 * first max bytes of it stay in the scratch file "out". *whole (may be NULL): 1 when all of the
 * answer came; the status alone does not tell (a connection that broke, a full /tmp). */
static int github_max(const scratch *s, const char *method, const char *url, const char *token, const char *body,
                      size_t body_len, char *head, size_t head_sz, int max, int *whole, char *err, size_t err_sz)
{
    head[0] = '\0';
    if (whole) *whole = 0;
    char hdrs[600];
    int hl = snprintf(hdrs, sizeof hdrs,
                      "Accept: application/vnd.github+json\nX-GitHub-Api-Version: 2022-11-28\n"
                      "User-Agent: harmony-ng-hub\n%s%s%s",
                      body ? "Content-Type: application/json\n" : "",
                      token && token[0] ? "Authorization: Bearer " : "", token && token[0] ? token : "");
    if (hl < 0 || (size_t)hl >= sizeof hdrs || scratch_write(s, "head", hdrs, (size_t)hl) != 0 ||
            (body && scratch_write(s, "body", body, body_len) != 0)) {
        memset(hdrs, 0, sizeof hdrs);
        snprintf(err, err_sz, "no room in /tmp");
        return 0;
    }
    memset(hdrs, 0, sizeof hdrs);
    char ph[64], pb[64], po[64], ps[64];
    scratch_path(s, "head", ph, sizeof ph);
    scratch_path(s, "body", pb, sizeof pb);
    scratch_path(s, "out", po, sizeof po);
    scratch_path(s, "status", ps, sizeof ps);
    char maxs[16];
    snprintf(maxs, sizeof maxs, "%d", max);
    char *argv[24];
    int a = 0;
    argv[a++] = (char *)hub_fetch_path();
    argv[a++] = "-T";
    argv[a++] = "60";
    argv[a++] = "--ca";
    argv[a++] = TLS_DEFAULT_CA_BUNDLE;
    argv[a++] = "--header-file";
    argv[a++] = ph;
    if (body) {
        argv[a++] = "--data-file";
        argv[a++] = pb;
    }
    argv[a++] = "--max";
    argv[a++] = maxs;
    argv[a++] = "--status-file";
    argv[a++] = ps;
    argv[a++] = "-X";
    argv[a++] = (char *)method;
    argv[a++] = "-o";
    argv[a++] = po;
    argv[a++] = (char *)url;
    argv[a] = NULL;
    int run = run_argv_limited(argv, po, GIST_FILE_MAX * 2L, 180000);
    scratch_shred(s, "head");
    unlink(pb);
    int status = 0;
    char ferr[192] = "";
    FILE *f = fopen(ps, "r");
    if (f) {
        char line[256];
        while (fgets(line, sizeof line, f)) {
            line[strcspn(line, "\n")] = '\0';
            if (strncmp(line, "status=", 7) == 0) status = atoi(line + 7);
            else if (strncmp(line, "error=", 6) == 0) snprintf(ferr, sizeof ferr, "%s", line + 6);
        }
        fclose(f);
    }
    unlink(ps);
    FILE *o = fopen(po, "rb");
    if (o) {
        size_t n = fread(head, 1, head_sz - 1, o);
        head[n] = '\0';
        fclose(o);
    }
    if (whole) *whole = run == 0 && !ferr[0];
    if (status == 0)
        snprintf(err, err_sz, "%s", run == RUN_TOO_SLOW ? "GitHub did not answer in time" :
                 ferr[0] ? ferr : "hub_fetch did not run");
    return status;
}

static int github(const scratch *s, const char *method, const char *url, const char *token,
                  const char *body, size_t body_len, char *head, size_t head_sz, char *err, size_t err_sz)
{
    return github_max(s, method, url, token, body, body_len, head, head_sz, GIST_ANSWER_MAX, NULL, err, err_sz);
}

/* GitHub's words for an answer that is no success */
static void github_error(int status, const char *head, char *err, size_t err_sz)
{
    char msg[128];
    if (gist_scan_field(head, "message", msg, sizeof msg) != 0) msg[0] = '\0';
    if (status == 401) snprintf(err, err_sz, "GitHub refused the token (expired or revoked): enter a new one");
    else if ((status == 403 || status == 429) && strstr(msg, "rate limit"))
        snprintf(err, err_sz, "GitHub's rate limit was reached: tried again later");
    else if (status == 403 || status == 404)
        snprintf(err, err_sz, "GitHub refused the request (%d%s%s): the token needs the gist scope", status,
                 msg[0] ? ": " : "", msg);
    else snprintf(err, err_sz, "GitHub answered %d%s%s", status, msg[0] ? ": " : "", msg);
}

/* Whether the gist is still there: 1, 0 when GitHub has no such gist, -1 when not known, -2 when
 * GitHub refuses the token (401). GitHub answers 404 to a write, and may to a read, when the token
 * lacks the gist scope, but anyone can read a secret gist by its id: only a 404 to a read without
 * the token too is the gist that is gone. */
static int gist_state(const scratch *s, const gist_conf *c)
{
    char head[1024], url[256], err[128];
    snprintf(url, sizeof url, "%s/gists/%s", api_base(), c->gist_id);
    int st = github(s, "GET", url, c->token, NULL, 0, head, sizeof head, err, sizeof err);
    if (st == 401) return -2;
    if (st == 404) st = github(s, "GET", url, NULL, NULL, 0, head, sizeof head, err, sizeof err);
    return st >= 200 && st < 300 ? 1 : st == 404 ? 0 : -1;
}

/* Whether the gist has the file: 1, 2 when it is its only one, 0 when not, -1 when not known. For a
 * removal GitHub refused (422): the file is gone already, or the gist would be left empty. After a 2
 * the whole gist is deleted: only when the Hub's list has no other backup either. */
static int gist_has_file(const scratch *s, const gist_conf *c, const char *name)
{
    char head[1024], url[256], err[128], po[64];
    snprintf(url, sizeof url, "%s/gists/%s", api_base(), c->gist_id);
    int whole;
    int st = github_max(s, "GET", url, c->token, NULL, 0, head, sizeof head, GIST_FILE_MAX, &whole, err, sizeof err);
    if (st < 200 || st >= 300 || !whole) return -1;
    scratch_path(s, "out", po, sizeof po);
    char *txt = read_file_text_alloc(po, GIST_FILE_MAX + 1, NULL);
    if (!txt) return -1;
    int files = 0, found = 0;
    size_t nl = strlen(name);
    /* a quote inside a file's content is escaped: only the key itself matches */
    for (const char *p = txt; (p = strstr(p, "\"filename\":")) != NULL;) {
        p += strlen("\"filename\":");
        p += strspn(p, " ");
        files++;
        if (p[0] == '"' && strncmp(p + 1, name, nl) == 0 && p[nl + 1] == '"') found = 1;
    }
    free(txt);
    if (found) return files == 1 && c->nfiles == 1 ? 2 : 1;
    return 0;
}

/* the gist is gone (gist_state 0): its files with it */
static void gist_forget(gist_conf *c)
{
    c->gist_id[0] = c->html_url[0] = '\0';
    c->nfiles = 0;
    c->last_hash[0] = '\0';
}

/* --- the upload --- */

static int upload(gist_conf *c, int manual, const char *label, char *err, size_t err_sz)
{
    cJSON *bundle = backup_bundle_build_locked(1);
    if (!bundle) {
        snprintf(err, err_sz, "an import or export was running: tried again later");
        return -1;
    }
    /* the configuration's hash, without the time of the bundle */
    cJSON_DeleteItemFromObjectCaseSensitive(bundle, "timestamp");
    char *plain = cJSON_PrintUnformatted(bundle);
    char hash[17] = "";
    if (plain) gist_hash(plain, strlen(plain), hash);
    free(plain);
    long long now = (long long)time(NULL);
    /* w: the settings the upload goes by; a gist found gone gets a fresh copy, and c keeps the old
     * id and list until the new gist exists */
    gist_conf fresh;
    gist_conf *w = c;
    gist_plan plan;
    int pr = gist_plan_upload(c, manual, now, hash, &plan);
    if (pr == GIST_PLAN_UNCHANGED && c->gist_id[0]) {
        /* nothing changed: still there? (a gist deleted on GitHub gets a new upload) */
        scratch chk;
        int there = -1;
        if (scratch_open(&chk) == 0) {
            there = gist_state(&chk, c);
            scratch_close(&chk);
        }
        if (there == -2) {   /* no backup would go up: say so now, not at the next change */
            cJSON_Delete(bundle);
            c->token_refused = 1;
            github_error(401, "", err, err_sz);
            return -1;
        }
        if (there == 0) {
            HUB_LOG_WARN("Gist backup: gist %s is gone, making a new one", c->gist_id);
            fresh = *c;
            gist_forget(&fresh);
            w = &fresh;
            pr = gist_plan_upload(w, manual, now, hash, &plan);
        }
    }
    if (pr == GIST_PLAN_UNCHANGED) {
        cJSON_Delete(bundle);
        c->last_auto = now;   /* checked: the next one after the period */
        c->last_error[0] = '\0';
        return 1;
    }
    if (pr == GIST_PLAN_MANUAL_FULL) {
        cJSON_Delete(bundle);
        snprintf(err, err_sz, "%d manual backups are kept already: delete one first", GIST_MANUAL_MAX);
        return -1;
    }
    cJSON_AddNumberToObject(bundle, "timestamp", (double)now);
    plain = cJSON_Print(bundle);
    cJSON_Delete(bundle);
    if (!plain) {
        snprintf(err, err_sz, "out of memory");
        return -1;
    }
    scratch s;
    if (scratch_open(&s) != 0) {
        free(plain);
        snprintf(err, err_sz, "no room in /tmp");
        return -1;
    }
    int rc = -1;
    char *body = NULL, *envelope = NULL;
    size_t plen = strlen(plain);
    int wrote = scratch_write(&s, "plain", plain, plen);
    memset(plain, 0, plen);
    free(plain);
    if (wrote != 0) {
        snprintf(err, err_sz, "no room in /tmp");
        goto out;
    }
    int sr = run_seal(&s, 1, c->passphrase, "plain", "sealed");
    scratch_shred(&s, "plain");
    char psealed[64];
    scratch_path(&s, "sealed", psealed, sizeof psealed);
    size_t slen = 0;
    char *sealed = sr == 0 ? read_file_text_alloc(psealed, GIST_FILE_MAX, &slen) : NULL;
    if (!sealed) {
        snprintf(err, err_sz, sr == RUN_TOO_SLOW ? "sealing took too long" : "sealing failed (hub_fetch %d)", sr);
        goto out;
    }
    envelope = gist_envelope((const uint8_t *)sealed, slen, manual, now);
    free(sealed);
    struct hub_settings hs;
    config_store_get_settings(&hs);
    char desc[160];
    snprintf(desc, sizeof desc, "Harmony-NG backups of %s (encrypted)", hs.hub_name[0] ? hs.hub_name : "Harmony Hub");
    char head[GIST_ANSWER_MAX + 1];
    int status = 0;
    gist_plan dropped;   /* the removals GitHub refused together with the new file */
    dropped.ndel = 0;
    for (int attempt = 0; attempt < 3 && envelope; attempt++) {
        int create = !w->gist_id[0];
        free(body);
        body = gist_request_body(desc, plan.name, envelope, &plan, create);
        if (!body) break;
        char url[256];
        if (create) snprintf(url, sizeof url, "%s/gists", api_base());
        else snprintf(url, sizeof url, "%s/gists/%s", api_base(), w->gist_id);
        status = github(&s, create ? "POST" : "PATCH", url, w->token, body, strlen(body), head, sizeof head,
                        err, err_sz);
        if (status == 404 && !create && w == c) {
            /* the gist deleted on GitHub, or a token without the gist scope: only a read tells */
            if (gist_state(&s, c) != 0) break;
            HUB_LOG_WARN("Gist backup: gist %s is gone, making a new one", c->gist_id);
            fresh = *c;
            gist_forget(&fresh);
            w = &fresh;
            gist_plan_upload(w, manual, now, NULL, &plan);
            continue;
        }
        if (status == 422 && !create && plan.ndel > 0) {
            /* an old automatic file already removed on GitHub: the new one alone, and the
             * missing ones go from the list */
            HUB_LOG_WARN("Gist backup: GitHub refused removing old files, sending the new one alone");
            dropped = plan;
            plan.ndel = 0;
            continue;
        }
        if (status >= 200 && status < 300 && create) {
            gist_scan_field(head, "id", w->gist_id, sizeof w->gist_id);
            gist_scan_field(head, "html_url", w->html_url, sizeof w->html_url);
        }
        break;
    }
    if (status >= 200 && status < 300) {
        if (w == &fresh) *c = fresh;
        gist_conf_commit(c, &plan, manual, now, envelope ? (long)strlen(envelope) : 0, label, hash);
        /* each refused removal alone: done, or already gone on GitHub, it leaves the list */
        for (int i = 0; i < dropped.ndel; i++) {
            char *del = gist_delete_body(dropped.deletes[i]);
            char url[256], dhead[1024], derr[128];
            snprintf(url, sizeof url, "%s/gists/%s", api_base(), c->gist_id);
            int ds = del ? github(&s, "PATCH", url, c->token, del, strlen(del), dhead, sizeof dhead, derr, sizeof derr) : 0;
            free(del);
            if ((ds >= 200 && ds < 300) || (ds == 422 && gist_has_file(&s, c, dropped.deletes[i]) == 0))
                gist_conf_forget_file(c, dropped.deletes[i]);
        }
        HUB_LOG_INFO("Gist backup: %s uploaded (%d removed)", plan.name, plan.ndel);
        rc = 0;
    } else if (status) {
        c->token_refused = status == 401;
        github_error(status, head, err, err_sz);
    } else if (!err[0]) {
        snprintf(err, err_sz, "out of memory");
    }
out:
    memset(&fresh, 0, sizeof fresh);
    free(body);
    free(envelope);
    scratch_close(&s);
    return rc;
}

static void *worker(void *arg)
{
    (void)arg;
    pthread_mutex_lock(&g_lock);
    int manual = g_job_manual;
    char label[GIST_LABEL_MAX];
    snprintf(label, sizeof label, "%s", g_job_label);
    gist_conf c;
    conf_load(&c);
    /* the try is on the flash before the upload: a Hub that restarts during it, or cannot save the
     * list after it, does not upload again and again */
    c.last_try = (long long)time(NULL);
    int saved = conf_save(&c) == 0;
    pthread_mutex_unlock(&g_lock);

    char err[192] = "the backup settings could not be saved on the Hub (flash full?)";
    int rc = -1;
    if (saved) {
        err[0] = '\0';
        c.token_refused = 0;
        rc = upload(&c, manual, label, err, sizeof err);
    }
    if (rc < 0) {
        snprintf(c.last_error, sizeof c.last_error, "%s", err);
        HUB_LOG_WARN("Gist backup failed: %s", err);
    }

    pthread_mutex_lock(&g_lock);
    /* settings changed while it ran (token, schedule) are kept: only the results go in */
    gist_conf now;
    conf_load(&now);
    if (strcmp(now.token, c.token) == 0 && strcmp(now.passphrase, c.passphrase) == 0) {
        now.nfiles = c.nfiles;
        memcpy(now.files, c.files, sizeof now.files);
        snprintf(now.gist_id, sizeof now.gist_id, "%s", c.gist_id);
        snprintf(now.html_url, sizeof now.html_url, "%s", c.html_url);
        snprintf(now.last_hash, sizeof now.last_hash, "%s", c.last_hash);
        now.last_auto = c.last_auto;
        now.last_ok = c.last_ok;
        now.token_refused = c.token_refused;
    }
    now.last_try = c.last_try;
    snprintf(now.last_error, sizeof now.last_error, "%s", c.last_error);
    if (conf_save(&now) != 0) {
        g_unsaved_try = c.last_try;
        HUB_LOG_WARN("Gist backup: the settings could not be saved (flash full?)");
    } else {
        g_unsaved_try = 0;
    }
    memset(&c, 0, sizeof c);
    memset(&now, 0, sizeof now);
    g_running = 0;
    pthread_mutex_unlock(&g_lock);
    return NULL;
}

/* with g_lock held */
static int start_locked(int manual, const char *label)
{
    if (g_running) return 0;
    g_job_manual = manual;
    snprintf(g_job_label, sizeof g_job_label, "%s", label ? label : "");
    pthread_t th;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    pthread_attr_setstacksize(&attr, 256 * 1024);   /* head buffer of 64 KB on the stack */
    g_running = pthread_create(&th, &attr, worker, NULL) == 0;
    pthread_attr_destroy(&attr);
    return g_running;
}

void backup_gist_tick(void)
{
    static time_t last;
    time_t now = time(NULL);
    if (now - last < 60 && now >= last) return;
    last = now;
    pthread_mutex_lock(&g_lock);
    if (!g_running) {
        gist_conf c;
        conf_load(&c);
        /* a try whose settings were not saved counts as one: the next one an hour after it */
        if (g_unsaved_try && c.last_try < g_unsaved_try) c.last_try = g_unsaved_try;
        if (gist_auto_due(&c, (long long)now) && hub_fetch_available()) start_locked(0, NULL);
        memset(&c, 0, sizeof c);
    }
    pthread_mutex_unlock(&g_lock);
}

cJSON *backup_gist_status(void)
{
    pthread_mutex_lock(&g_lock);
    gist_conf c;
    conf_load(&c);
    if (g_unsaved_try) {
        if (c.last_try < g_unsaved_try) c.last_try = g_unsaved_try;
        snprintf(c.last_error, sizeof c.last_error, "the backup settings could not be saved on the Hub (flash full?)");
    }
    cJSON *o = gist_conf_public(&c, g_running, (long long)time(NULL));
    memset(&c, 0, sizeof c);
    pthread_mutex_unlock(&g_lock);
    return o;
}

/* GET /user: the token's login. The HTTP status, 0 when none came. */
static int check_token(const char *token, char *login, size_t login_sz, char *err, size_t err_sz)
{
    scratch s;
    if (scratch_open(&s) != 0) {
        snprintf(err, err_sz, "no room in /tmp");
        return 0;
    }
    char head[4096], url[256];
    snprintf(url, sizeof url, "%s/user", api_base());
    int status = github(&s, "GET", url, token, NULL, 0, head, sizeof head, err, err_sz);
    scratch_close(&s);
    if (status >= 200 && status < 300) {
        if (gist_scan_field(head, "login", login, login_sz) != 0) snprintf(login, login_sz, "?");
    } else if (status) {
        github_error(status, head, err, err_sz);
    }
    return status;
}

int backup_gist_configure(const cJSON *req, char *err, size_t err_sz)
{
    const cJSON *jtoken = cJSON_GetObjectItemCaseSensitive(req, "token");
    const cJSON *jpass = cJSON_GetObjectItemCaseSensitive(req, "passphrase");
    const cJSON *jen = cJSON_GetObjectItemCaseSensitive(req, "enabled");
    const cJSON *jsched = cJSON_GetObjectItemCaseSensitive(req, "schedule");
    int forget = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(req, "forget"));
    const char *token = cJSON_GetStringValue(jtoken), *pass = cJSON_GetStringValue(jpass);
    const char *sched = cJSON_GetStringValue(jsched);
    if ((jtoken && !cJSON_IsString(jtoken)) || (jpass && !cJSON_IsString(jpass)) ||
            (jen && !cJSON_IsBool(jen)) || (jsched && (!sched || (strcmp(sched, "daily") && strcmp(sched, "weekly"))))) {
        snprintf(err, err_sz, "token and passphrase are text, enabled true or false, schedule daily or weekly");
        return 400;
    }
    if (token && token[0] && !gist_token_ok(token)) {
        snprintf(err, err_sz, "that is not a GitHub token");
        return 400;
    }
    if (pass && pass[0] && (strlen(pass) < 8 || strlen(pass) > GIST_PASS_MAX)) {
        snprintf(err, err_sz, "the passphrase needs 8 to %d characters", GIST_PASS_MAX);
        return 400;
    }
    char login[64] = "";
    if (token && token[0]) {
        if (!hub_fetch_available()) {
            snprintf(err, err_sz, "the Hub has no hub_fetch (update the Hub software)");
            return 503;
        }
        int st = check_token(token, login, sizeof login, err, err_sz);
        if (st < 200 || st >= 300) return st == 401 || st == 403 ? 400 : 502;
    }
    pthread_mutex_lock(&g_lock);
    if (g_running) {
        pthread_mutex_unlock(&g_lock);
        snprintf(err, err_sz, "a backup is running: try again in a moment");
        return 409;
    }
    gist_conf c;
    conf_load(&c);
    if (forget) {
        memset(&c, 0, sizeof c);   /* the gist stays on GitHub */
    }
    if (token && token[0]) {
        if (c.token_refused) c.last_error[0] = '\0';
        c.token_refused = 0;
        if (strcmp(login, c.owner) != 0) {
            /* another account: the gist of the old one is not its */
            c.gist_id[0] = c.html_url[0] = '\0';
            c.nfiles = 0;
            c.last_hash[0] = '\0';
        }
        snprintf(c.token, sizeof c.token, "%s", token);
        snprintf(c.owner, sizeof c.owner, "%s", login);
    }
    if (pass && pass[0]) {
        /* the next automatic backup goes up with the new passphrase even when nothing changed */
        if (strcmp(pass, c.passphrase) != 0) c.last_hash[0] = '\0';
        snprintf(c.passphrase, sizeof c.passphrase, "%s", pass);
    }
    if (sched) c.weekly = strcmp(sched, "weekly") == 0;
    if (jen) c.enabled = cJSON_IsTrue(jen);
    if (c.enabled && (!c.token[0] || !c.passphrase[0])) {
        pthread_mutex_unlock(&g_lock);
        memset(&c, 0, sizeof c);
        snprintf(err, err_sz, "a token and a passphrase are needed first");
        return 400;
    }
    if (jen && cJSON_IsTrue(jen)) {
        c.last_error[0] = '\0';
        c.token_refused = 0;
    }
    int rc = conf_save(&c);
    if (rc == 0) g_unsaved_try = 0;
    memset(&c, 0, sizeof c);
    pthread_mutex_unlock(&g_lock);
    if (rc != 0) {
        snprintf(err, err_sz, "the settings could not be saved");
        return 500;
    }
    return 200;
}

int backup_gist_run(const char *label, char *err, size_t err_sz)
{
    pthread_mutex_lock(&g_lock);
    gist_conf c;
    conf_load(&c);
    int code = 202;
    if (!c.token[0] || !c.passphrase[0]) {
        snprintf(err, err_sz, "a token and a passphrase are needed first");
        code = 400;
    } else if (gist_manual_count(&c) >= GIST_MANUAL_MAX) {
        snprintf(err, err_sz, "%d manual backups are kept already: delete one first", GIST_MANUAL_MAX);
        code = 409;
    } else if (!hub_fetch_available()) {
        snprintf(err, err_sz, "the Hub has no hub_fetch (update the Hub software)");
        code = 503;
    } else if (g_running) {
        snprintf(err, err_sz, "a backup is running");
        code = 409;
    } else if (!start_locked(1, label)) {
        snprintf(err, err_sz, "the backup could not start");
        code = 500;
    }
    memset(&c, 0, sizeof c);
    pthread_mutex_unlock(&g_lock);
    return code;
}

int backup_gist_delete(const char *name, char *err, size_t err_sz)
{
    pthread_mutex_lock(&g_lock);
    gist_conf c;
    conf_load(&c);
    int code = 200;
    if (g_running) {
        snprintf(err, err_sz, "a backup is running: try again in a moment");
        code = 409;
    } else if (!name || !gist_conf_find(&c, name) || !c.gist_id[0]) {
        snprintf(err, err_sz, "no such backup");
        code = 404;
    } else {
        g_running = 1;   /* no backup meanwhile: it would write the old list back */
    }
    pthread_mutex_unlock(&g_lock);
    if (code != 200) {
        memset(&c, 0, sizeof c);
        return code;
    }
    scratch s;
    char *body = gist_delete_body(name);
    char head[4096], url[256];
    snprintf(url, sizeof url, "%s/gists/%s", api_base(), c.gist_id);
    int status = 0, gone = 0, absent = 0;
    if (body && scratch_open(&s) == 0) {
        status = github(&s, "PATCH", url, c.token, body, strlen(body), head, sizeof head, err, err_sz);
        /* a 404 is also a token without the gist scope: only a read tells the gist is gone */
        if (status == 404) gone = gist_state(&s, &c) == 0;
        /* 422: the file is no longer there (removed on GitHub), or it is the gist's last one, and a
         * gist cannot be empty: the gist goes with it */
        int has = status == 422 ? gist_has_file(&s, &c, name) : 1;
        absent = has == 0;
        if (has == 2) {
            status = github(&s, "DELETE", url, c.token, NULL, 0, head, sizeof head, err, err_sz);
            gone = status >= 200 && status < 300;
        }
        scratch_close(&s);
    }
    free(body);
    memset(&c, 0, sizeof c);
    int done = (status >= 200 && status < 300) || absent || gone;
    pthread_mutex_lock(&g_lock);
    if (done) {
        conf_load(&c);
        gist_conf_forget_file(&c, name);
        /* the unchanged check must not skip the next automatic backup: the one it compares with
         * may be the file just deleted */
        c.last_hash[0] = '\0';
        if (gone) gist_forget(&c);
        if (conf_save(&c) != 0) {
            snprintf(err, err_sz, "deleted on GitHub, but the list on the Hub could not be saved");
            done = -1;
        } else {
            g_unsaved_try = 0;
        }
        memset(&c, 0, sizeof c);
    }
    g_running = 0;
    pthread_mutex_unlock(&g_lock);
    if (done > 0) return 200;
    if (done < 0) return 500;
    if (status) github_error(status, head, err, err_sz);
    else if (!err[0]) snprintf(err, err_sz, "GitHub could not be reached");
    return 502;
}

/* the sealed bytes opened with pass: the bundle's text, or NULL with *code and err */
static char *open_sealed(const uint8_t *sealed, size_t len, const char *pass, int *code, char *err, size_t err_sz)
{
    scratch s;
    if (!hub_fetch_available()) {
        snprintf(err, err_sz, "the Hub has no hub_fetch (update the Hub software)");
        *code = 503;
        return NULL;
    }
    if (scratch_open(&s) != 0) {
        snprintf(err, err_sz, "no room in /tmp");
        *code = 500;
        return NULL;
    }
    if (scratch_write(&s, "sealed", sealed, len) != 0) {
        scratch_close(&s);   /* the part written goes too: /tmp is RAM */
        snprintf(err, err_sz, "no room in /tmp");
        *code = 500;
        return NULL;
    }
    int rc = run_seal(&s, 0, pass, "sealed", "plain");
    char pplain[64];
    scratch_path(&s, "plain", pplain, sizeof pplain);
    char *plain = rc == 0 ? read_file_text_alloc(pplain, GIST_FILE_MAX, NULL) : NULL;
    scratch_close(&s);
    if (!plain) {
        *code = rc == 3 ? 422 : 500;
        snprintf(err, err_sz, "%s", rc == 3 ? "wrong passphrase, or the file was changed" :
                 rc == 1 ? "not an encrypted Harmony-NG backup" : "the backup could not be opened");
    }
    return plain;
}

char *backup_gist_open(const char *text, const cJSON *obj, const char *pass, int *code, char *err, size_t err_sz)
{
    const char *why = NULL;
    size_t len = 0;
    if (!pass || strlen(pass) < 8 || strlen(pass) > GIST_PASS_MAX) {
        snprintf(err, err_sz, "give the backup's passphrase (8 to %d characters)", GIST_PASS_MAX);
        *code = 400;
        return NULL;
    }
    uint8_t *sealed = gist_envelope_data(text, obj, &len, &why);
    if (!sealed) {
        snprintf(err, err_sz, "%s", why);
        *code = 400;
        return NULL;
    }
    char *plain = open_sealed(sealed, len, pass, code, err, err_sz);
    free(sealed);
    return plain;
}

char *backup_gist_restore(const char *name, const char *pass, int *code, char *err, size_t err_sz)
{
    pthread_mutex_lock(&g_lock);
    gist_conf c;
    conf_load(&c);
    pthread_mutex_unlock(&g_lock);
    char *plain = NULL;
    if (!name || !gist_conf_find(&c, name) || !c.gist_id[0] || !c.owner[0]) {
        snprintf(err, err_sz, "no such backup");
        *code = 404;
        goto out;
    }
    if (!hub_fetch_available()) {
        snprintf(err, err_sz, "the Hub has no hub_fetch (update the Hub software)");
        *code = 503;
        goto out;
    }
    scratch s;
    if (scratch_open(&s) != 0) {
        snprintf(err, err_sz, "no room in /tmp");
        *code = 500;
        goto out;
    }
    /* the file itself, from the raw address (a gist's API answer carries every file) */
    char url[384];
    snprintf(url, sizeof url, "%s/%s/%s/raw/%s", raw_base(), c.owner, c.gist_id, name);
    char ph[64], po[64], ps[64];
    char hdrs[400];
    int hl = snprintf(hdrs, sizeof hdrs, "User-Agent: harmony-ng-hub\nAuthorization: Bearer %s\n", c.token);
    scratch_path(&s, "head", ph, sizeof ph);
    scratch_path(&s, "out", po, sizeof po);
    scratch_path(&s, "status", ps, sizeof ps);
    int status = 0;
    if (hl > 0 && (size_t)hl < sizeof hdrs && scratch_write(&s, "head", hdrs, (size_t)hl) == 0) {
        char maxs[16];
        snprintf(maxs, sizeof maxs, "%d", GIST_FILE_MAX);
        char *argv[] = { (char *)hub_fetch_path(), "-T", "60", "--ca", TLS_DEFAULT_CA_BUNDLE, "--header-file", ph,
                         "--max", maxs, "--status-file", ps, "-o", po, url, NULL };
        run_argv_limited(argv, po, GIST_FILE_MAX + 1L, 180000);
        FILE *f = fopen(ps, "r");
        char line[256];
        while (f && fgets(line, sizeof line, f))
            if (strncmp(line, "status=", 7) == 0) status = atoi(line + 7);
        if (f) fclose(f);
    }
    memset(hdrs, 0, sizeof hdrs);
    scratch_shred(&s, "head");
    char *text = status >= 200 && status < 300 ? read_file_text_alloc(po, GIST_FILE_MAX, NULL) : NULL;
    scratch_close(&s);
    if (!text) {
        snprintf(err, err_sz, status ? "GitHub answered %d for the backup" : "GitHub could not be reached", status);
        *code = status == 404 ? 404 : 502;
        goto out;
    }
    plain = backup_gist_open(text, NULL, pass && pass[0] ? pass : c.passphrase, code, err, err_sz);
    free(text);
    if (!plain && *code == 422 && !(pass && pass[0]))
        snprintf(err, err_sz, "this backup was made with another passphrase: give that one");
out:
    memset(&c, 0, sizeof c);
    return plain;
}
