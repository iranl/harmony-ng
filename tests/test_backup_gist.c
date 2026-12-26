/* The rules of the gist backups (payload/source/backup_gist.c): the newest 10 automatic backups
 * stay, manual ones (at most 10) are never removed, an unchanged configuration is not uploaded
 * again, the schedule, the request bodies, the settings file and the envelope. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "backup_gist.h"

static int failures;
#define CHECK(c, name) do { if (c) printf("  PASS %s\n", name); else { printf("  FAIL %s\n", name); failures++; } } while (0)

#define T0 1800000000LL   /* 2027-01-15 */

static void add(gist_conf *c, int manual, long long t, const char *hash)
{
    gist_plan p;
    int rc = gist_plan_upload(c, manual, t, hash, &p);
    if (rc == GIST_PLAN_OK) gist_conf_commit(c, &p, manual, t, 100, manual ? "mine" : NULL, hash);
}

int main(void)
{
    gist_conf c;
    memset(&c, 0, sizeof c);
    char name[GIST_NAME_MAX];
    gist_file_name(name, sizeof name, 0, T0);
    CHECK(strcmp(name, "harmony-ng-auto-20270115-080000.json") == 0, "file name in UTC");

    /* 12 automatic backups of changing configurations: the newest 10 stay */
    char hash[17];
    for (int i = 0; i < 12; i++) {
        snprintf(hash, sizeof hash, "%016x", i + 1);
        add(&c, 0, T0 + i * GIST_DAY, hash);
    }
    CHECK(c.nfiles == GIST_AUTO_KEEP, "10 automatic backups kept");
    gist_file_name(name, sizeof name, 0, T0);
    CHECK(!gist_conf_find(&c, name), "the oldest went");
    gist_file_name(name, sizeof name, 0, T0 + 2 * GIST_DAY);
    CHECK(gist_conf_find(&c, name) != NULL, "the third oldest stayed");

    /* the plan names the oldest automatic one for removal */
    gist_plan p;
    CHECK(gist_plan_upload(&c, 0, T0 + 20 * GIST_DAY, "ffff", &p) == GIST_PLAN_OK && p.ndel == 1 &&
          strcmp(p.deletes[0], name) == 0, "an 11th automatic one removes the oldest");

    /* unchanged: no upload */
    CHECK(gist_plan_upload(&c, 0, T0 + 20 * GIST_DAY, hash, &p) == GIST_PLAN_UNCHANGED, "unchanged automatic skipped");
    CHECK(gist_plan_upload(&c, 1, T0 + 20 * GIST_DAY, hash, &p) == GIST_PLAN_OK && p.ndel == 0,
          "a manual one goes up even unchanged, and removes nothing");

    /* 10 manual ones: kept through more automatic ones, an 11th refused */
    for (int i = 0; i < GIST_MANUAL_MAX; i++) add(&c, 1, T0 + 30 * GIST_DAY + i, NULL);
    CHECK(gist_manual_count(&c) == GIST_MANUAL_MAX && c.nfiles == GIST_FILES_MAX, "10 manual and 10 automatic");
    CHECK(gist_plan_upload(&c, 1, T0 + 40 * GIST_DAY, NULL, &p) == GIST_PLAN_MANUAL_FULL, "an 11th manual one refused");
    for (int i = 0; i < 15; i++) {
        snprintf(hash, sizeof hash, "%016x", 100 + i);
        add(&c, 0, T0 + (50 + i) * GIST_DAY, hash);
    }
    CHECK(gist_manual_count(&c) == GIST_MANUAL_MAX && c.nfiles == GIST_FILES_MAX,
          "manual ones never removed by automatic ones");

    /* two manual ones in one second get different names */
    gist_conf d;
    memset(&d, 0, sizeof d);
    add(&d, 1, T0, NULL);
    CHECK(gist_plan_upload(&d, 1, T0, NULL, &p) == GIST_PLAN_OK && strcmp(p.name, d.files[0].name) != 0,
          "same second, another name");

    /* the schedule */
    memset(&d, 0, sizeof d);
    CHECK(!gist_auto_due(&d, T0), "not set up: never due");
    d.enabled = 1;
    snprintf(d.token, sizeof d.token, "ghp_0123456789abcdefghij");
    snprintf(d.passphrase, sizeof d.passphrase, "a long passphrase");
    CHECK(gist_auto_due(&d, T0), "set up: due at once");
    CHECK(!gist_auto_due(&d, 1000), "no network time yet: not due");
    d.last_auto = T0;
    CHECK(!gist_auto_due(&d, T0 + GIST_DAY - 1) && gist_auto_due(&d, T0 + GIST_DAY), "daily");
    d.weekly = 1;
    CHECK(!gist_auto_due(&d, T0 + 6 * GIST_DAY) && gist_auto_due(&d, T0 + 7 * GIST_DAY), "weekly");
    d.last_try = T0 + 7 * GIST_DAY;   /* that try failed */
    CHECK(!gist_auto_due(&d, T0 + 7 * GIST_DAY + 600) && gist_auto_due(&d, T0 + 7 * GIST_DAY + 3600),
          "a failed try waits an hour");
    d.token_refused = 1;
    CHECK(!gist_auto_due(&d, T0 + 8 * GIST_DAY - 1) && gist_auto_due(&d, T0 + 8 * GIST_DAY), "a refused token waits a day");
    char *refused = gist_conf_print(&d);
    gist_conf r;
    CHECK(refused && gist_conf_parse(refused, &r) == 0 && r.token_refused, "and still does after a restart");
    free(refused);
    memset(&r, 0, sizeof r);
    snprintf(r.token, sizeof r.token, "%s", d.token);
    snprintf(r.passphrase, sizeof r.passphrase, "%s", d.passphrase);
    r.enabled = r.token_refused = 1;
    r.last_try = T0;
    CHECK(gist_next_auto(&r, T0 + 60) == T0 + GIST_DAY, "a refused token before the first backup waits a day too");

    /* the settings file keeps everything; the public form has no secrets */
    char *txt = gist_conf_print(&c);
    gist_conf e;
    CHECK(txt && gist_conf_parse(txt, &e) == 0 && e.nfiles == c.nfiles && e.files[3].time == c.files[3].time &&
          strcmp(e.last_hash, c.last_hash) == 0, "settings file read back");
    free(txt);
    snprintf(c.token, sizeof c.token, "ghp_secret_token_value_1234");
    snprintf(c.passphrase, sizeof c.passphrase, "secret passphrase");
    cJSON *pub = gist_conf_public(&c, 0, T0);
    char *ptxt = cJSON_PrintUnformatted(pub);
    CHECK(ptxt && !strstr(ptxt, "ghp_secret") && !strstr(ptxt, "secret passphrase") && strstr(ptxt, "\"has_token\":true"),
          "the public form leaves the token and passphrase out");
    free(ptxt);
    cJSON_Delete(pub);
    CHECK(gist_conf_parse("[1]", &e) == -1 && gist_conf_parse(NULL, &e) == -1, "not an object");
    CHECK(gist_conf_parse("{\"files\":[{\"name\":\"../x.json\"},{\"name\":\"ok.json\"}]}", &e) == 0 && e.nfiles == 1,
          "a file name the Hub did not make is dropped");

    /* bodies */
    gist_plan q;
    memset(&q, 0, sizeof q);
    snprintf(q.name, sizeof q.name, "new.json");
    q.ndel = 1;
    snprintf(q.deletes[0], GIST_NAME_MAX, "old.json");
    char *b = gist_request_body("desc", q.name, "{\"x\":1}", &q, 0);
    CHECK(b && strcmp(b, "{\"files\":{\"new.json\":{\"content\":\"{\\\"x\\\":1}\"},\"old.json\":null}}") == 0, "PATCH body");
    free(b);
    b = gist_request_body("desc", q.name, "c", &q, 1);
    CHECK(b && strstr(b, "\"public\":false") && !strstr(b, "old.json"), "POST body: secret, nothing removed");
    free(b);

    /* answers */
    char out[64];
    const char *ans = "{\"url\":\"u\",\"id\":\"abc123\",\"html_url\":\"https://gist.github.com/abc123\",\"files\":{\"f\":{\"id\":\"x\"}},\"owner\":{}}";
    CHECK(gist_scan_field(ans, "id", out, sizeof out) == 0 && strcmp(out, "abc123") == 0, "gist id read");
    CHECK(gist_scan_field("{\"files\":{},\"id\":\"no\"}", "id", out, sizeof out) == -1, "a field after files is not the gist's");
    CHECK(gist_scan_field("{\"login\" : \"octo\" , \"id\": 1}", "login", out, sizeof out) == 0 && strcmp(out, "octo") == 0,
          "login read");

    /* envelope */
    const unsigned char sealed[] = "HNGBAK1\0sealed bytes";
    char *env = gist_envelope(sealed, sizeof sealed, 1, T0);
    size_t n = 0;
    const char *why = NULL;
    unsigned char *back = gist_envelope_data(env, NULL, &n, &why);
    CHECK(env && strstr(env, "\"kind\":\t\"manual\"") && back && n == sizeof sealed && memcmp(back, sealed, n) == 0,
          "envelope round trip");
    free(back);
    free(env);
    CHECK(!gist_envelope_data("{\"devices\":[]}", NULL, &n, &why), "a plain bundle is no envelope");
    CHECK(!gist_envelope_data("{\"format\":\"harmony-ng-backup\",\"version\":2,\"data\":\"AA==\"}", NULL, &n, &why) &&
          strstr(why, "newer"), "a newer envelope named");

    CHECK(gist_token_ok("ghp_0123456789abcdefghij") && !gist_token_ok("short") && !gist_token_ok("ghp_0123456789 abcdefghij"),
          "token shape");
    printf(failures ? "test_backup_gist: %d FAILED\n" : "test_backup_gist: all passed\n", failures);
    return failures != 0;
}
