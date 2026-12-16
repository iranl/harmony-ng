/* Host test of the start-up rewrite of hub_daemon (remote_map_compact.c): a stored remote map or
 * web remote layout of REMOTE_MAP_FILE_MAX bytes or more (an older version wrote some maps
 * indented, and the readers loaded up to 500000 bytes) is rewritten compact when it then fits, so
 * the remote keeps its bindings after the update; one that does not fit, is not JSON or is over
 * 500000 bytes is left as it is and logged; a file below the limit is not touched. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "remote_map_compact.h"
#include "remote_slots.h"
#include "cJSON.h"

static char g_dir[256];
static char g_log[4096];
static int failures;

static void test_log(const char *msg) {
    printf("    log: %s\n", msg);
    snprintf(g_log + strlen(g_log), sizeof(g_log) - strlen(g_log), "%s\n", msg);
}

static void path_of(char *out, size_t n, const char *rel) { snprintf(out, n, "%s/%s", g_dir, rel); }

static const char *full(const char *rel) {
    static char p[512];
    path_of(p, sizeof(p), rel);
    return p;
}

/* A key map of exactly size bytes: a few bindings and a text of pad_len characters, with spaces
 * after the first brace (what an indented writer adds) to reach the size */
static char *map_text(long size, long pad_len) {
    static const char head[] = "{\"activities\":{\"10\":{\"VolumeUp\":{\"deviceId\":\"1\",\"command\":\"VolUp\"}}},\"pad\":\"";
    long fixed = 1 + (long)strlen(head) - 1 + pad_len + 2; /* "{" + rest of head + pad + "\"}" */
    if (size < fixed) return NULL;
    char *s = (char *)malloc((size_t)size + 1);
    long n = 0;
    s[n++] = '{';
    for (long i = 0; i < size - fixed; i++) s[n++] = (i % 64 == 63) ? '\n' : ' ';
    memcpy(s + n, head + 1, strlen(head) - 1);
    n += (long)strlen(head) - 1;
    for (long i = 0; i < pad_len; i++) s[n++] = 'x';
    s[n++] = '"';
    s[n++] = '}';
    s[n] = '\0';
    return s;
}

static void put(const char *rel, const char *content) {
    char p[512];
    path_of(p, sizeof(p), rel);
    FILE *f = fopen(p, "w");
    if (!f) { perror(p); exit(1); }
    fputs(content, f);
    fclose(f);
}

static char *get(const char *rel, long *len) {
    char p[512];
    path_of(p, sizeof(p), rel);
    FILE *f = fopen(p, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *b = (char *)malloc((size_t)sz + 1);
    size_t r = fread(b, 1, (size_t)sz, f);
    fclose(f);
    b[r] = '\0';
    if (len) *len = (long)r;
    return b;
}

static void check(int cond, const char *what) {
    printf("[%s] %s\n", cond ? "+" : "-", what);
    if (!cond) failures++;
}

/* The file is the compact print of the text it had */
static int is_compact_of(const char *rel, const char *before) {
    cJSON *j = cJSON_Parse(before);
    char *want = j ? cJSON_PrintUnformatted(j) : NULL;
    cJSON_Delete(j);
    char *now = get(rel, NULL);
    int ok = want && now && strcmp(want, now) == 0;
    free(want);
    free(now);
    return ok;
}

static int unchanged(const char *rel, const char *before) {
    char *now = get(rel, NULL);
    int ok = now && strcmp(now, before) == 0;
    free(now);
    return ok;
}

int main(void) {
    printf("[*] test_remote_map_compact\n");
    const char *tmp = getenv("TMPDIR");
    snprintf(g_dir, sizeof(g_dir), "%s/remote_map_compact_XXXXXX", (tmp && tmp[0]) ? tmp : "/tmp");
    if (!mkdtemp(g_dir)) { perror("mkdtemp"); return 1; }
    const long L = REMOTE_MAP_FILE_MAX;

    /* indented only: 300001 bytes, under 300 compact */
    char *indented = map_text(300001, 100);
    put("remote_slot1_map.json", indented);
    g_log[0] = '\0';
    int rc = remote_map_compact_file(full("remote_slot1_map.json"), test_log);
    check(rc == 1 && is_compact_of("remote_slot1_map.json", indented),
          "an indented map over the limit that fits compact is rewritten compact");
    check(strstr(g_log, "rewritten compact") != NULL, "and logged");

    /* at the limit exactly, compact well under it: rewritten too (the readers load below it) */
    char *at = map_text(L, 100);
    put("remote_slot2_map.json", at);
    rc = remote_map_compact_file(full("remote_slot2_map.json"), test_log);
    check(rc == 1 && is_compact_of("remote_slot2_map.json", at), "one of exactly the limit is rewritten");

    /* one byte below the limit: not touched, even indented */
    char *below = map_text(L - 1, 100);
    put("remote_slot3_map.json", below);
    rc = remote_map_compact_file(full("remote_slot3_map.json"), test_log);
    check(rc == 0 && unchanged("remote_slot3_map.json", below), "one byte below the limit is left as it is");

    /* over the limit even compact: left as it is, logged */
    char *big = map_text(300000, L);
    put("remote_slot4_map.json", big);
    g_log[0] = '\0';
    rc = remote_map_compact_file(full("remote_slot4_map.json"), test_log);
    check(rc == -1 && unchanged("remote_slot4_map.json", big), "a map over the limit even compact is left as it is");
    check(strstr(g_log, "left as it is") != NULL && strstr(g_log, "does not load it") != NULL, "and logged");

    /* compact to exactly the limit: still too large */
    char *edge = map_text(280000, L - 2 - (long)strlen("{\"activities\":{\"10\":{\"VolumeUp\":{\"deviceId\":\"1\",\"command\":\"VolUp\"}}},\"pad\":\""));
    cJSON *ej = cJSON_Parse(edge);
    char *ec = cJSON_PrintUnformatted(ej);
    cJSON_Delete(ej);
    check(ec && (long)strlen(ec) == L, "(the next map is exactly the limit compact)");
    free(ec);
    put("remote_slot5_map.json", edge);
    rc = remote_map_compact_file(full("remote_slot5_map.json"), test_log);
    check(rc == -1 && unchanged("remote_slot5_map.json", edge), "one exactly the limit compact is left as it is");

    /* over the 500000 the readers took before: never loaded, not read */
    char *huge = map_text(500001, 100);
    put("remote_slot6_map.json", huge);
    g_log[0] = '\0';
    rc = remote_map_compact_file(full("remote_slot6_map.json"), test_log);
    check(rc == -1 && unchanged("remote_slot6_map.json", huge) && strstr(g_log, "left as it is"),
          "one over 500000 bytes is left as it is and logged");
    char *b500 = map_text(500000, 100);
    put("remote_slot6_map.json", b500);
    rc = remote_map_compact_file(full("remote_slot6_map.json"), test_log);
    check(rc == 1 && is_compact_of("remote_slot6_map.json", b500), "one of 500000 bytes is rewritten");

    /* not JSON: left as it is */
    char *bad = map_text(300000, 100);
    bad[300000 - 1] = ']';
    put("bt_remote_map.json", bad);
    g_log[0] = '\0';
    rc = remote_map_compact_file(full("bt_remote_map.json"), test_log);
    check(rc == -1 && unchanged("bt_remote_map.json", bad) && strstr(g_log, "not valid JSON"),
          "one that is not valid JSON is left as it is and logged");

    /* text after the map (a hand edit): hub_rf and hub_btstack parse the first value and ignore
     * the rest, so the rewrite keeps that value too */
    char *first = map_text(300000 - 2, 100);
    char *trail = (char *)malloc(300000 + 1);
    snprintf(trail, 300000 + 1, "%s\n}", first);
    put("bt_remote_map.json", trail);
    rc = remote_map_compact_file(full("bt_remote_map.json"), test_log);
    check(rc == 1 && is_compact_of("bt_remote_map.json", first),
          "one with text after the map is rewritten as the readers load it");

    /* the rewrite cannot be written (flash full, read-only): the map stays as it was, logged as
     * not rewritten. The temporary file's name is taken by a folder, which fails the write for
     * root too (the suite runs as root in its namespace) */
    put("remote_slot4_map.json", indented);
    char blocker[600];
    snprintf(blocker, sizeof(blocker), "%s/remote_slot4_map.json.tmp.%d.%d", g_dir, (int)getpid(), (int)getpid());
    if (mkdir(blocker, 0700) != 0) { perror(blocker); return 1; }
    g_log[0] = '\0';
    rc = remote_map_compact_file(full("remote_slot4_map.json"), test_log);
    check(rc == -1 && unchanged("remote_slot4_map.json", indented), "a rewrite that cannot be written leaves the map");
    check(strstr(g_log, "could not be rewritten") != NULL && strstr(g_log, "rewritten compact,") == NULL,
          "and is logged as not rewritten");
    rmdir(blocker);

    /* the whole folder: every slot, the Bluetooth map and the layouts */
    put("remote_slot1_map.json", indented);
    put("remote_slot6_map.json", indented);
    put("bt_remote_map.json", indented);
    put("web_remote_layouts.json", indented);
    put("remote_slot2_map.json", below);
    put("other.json", indented);
    remote_maps_compact_stored(g_dir, test_log);
    check(is_compact_of("remote_slot1_map.json", indented) && is_compact_of("remote_slot6_map.json", indented),
          "the start-up pass rewrites slot 1 to slot 6");
    check(is_compact_of("bt_remote_map.json", indented), "and the Bluetooth map");
    check(is_compact_of("web_remote_layouts.json", indented), "and the web remote layouts");
    check(unchanged("remote_slot2_map.json", below) && unchanged("other.json", indented),
          "and nothing else");

    const char *names[] = {"remote_slot1_map.json", "remote_slot2_map.json", "remote_slot3_map.json",
                           "remote_slot4_map.json", "remote_slot5_map.json", "remote_slot6_map.json",
                           "bt_remote_map.json", "web_remote_layouts.json", "other.json", NULL};
    char p[512];
    for (int i = 0; names[i]; i++) {
        path_of(p, sizeof(p), names[i]);
        unlink(p);
    }
    rmdir(g_dir);
    free(indented); free(at); free(below); free(big); free(edge); free(huge); free(b500); free(bad); free(trail); free(first);
    if (failures) {
        printf("[-] test_remote_map_compact: %d failure(s)\n", failures);
        return 1;
    }
    printf("[+] test_remote_map_compact: all passed\n");
    return 0;
}
