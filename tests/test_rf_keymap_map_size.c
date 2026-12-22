/*
 * test_rf_keymap_map_size.c - hub_rf loads a slot's key map below REMOTE_MAP_FILE_MAX
 * (remote_slots.h), the size the Hub's API serves, saves and restores. It loaded up to 500000
 * bytes, so a restored map the API answered as empty still worked on the remote. Its log says
 * "Loaded" only for a map it loaded, and why it did not load one (too large, not JSON), once per file.
 *
 * The map is a private file: fopen() is wrapped (-Wl,--wrap=fopen) and redirected for
 * remote_slot1_map.json.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <stdbool.h>

#include "rf_keymap.h"
#include "remote_slots.h"
int g_log_level = 3; /* hub_log.h */

volatile bool g_running = true;
uint64_t get_monotonic_ms(void) { return 0; }
void mark_remote_slot_active(uint8_t slot) { (void)slot; }
bool is_companion_slot(uint8_t slot) { (void)slot; return false; }
bool is_smart_keyboard_slot(uint8_t slot) { (void)slot; return false; }
void rf_note_slot_family(uint8_t slot, remote_model_t family) { (void)slot; (void)family; }
bool rf_slot_keeps_pushed_map(uint8_t slot) { (void)slot; return true; }
int http_post_local(int port, const char *path, const char *body) { (void)port; (void)path; (void)body; return 200; }

static char s_map_path[128];

FILE *__real_fopen(const char *path, const char *mode);
FILE *__wrap_fopen(const char *path, const char *mode) {
    if (path && strcmp(path, "/data/harmony/remote_slot1_map.json") == 0) return __real_fopen(s_map_path, mode);
    if (path && strncmp(path, "/data/", 6) == 0) return NULL;
    return __real_fopen(path, mode);
}

/* A valid key map of exactly size bytes */
static void write_map(long size) {
    static const char head[] = "{\"activities\":{\"10\":{\"VolumeUp\":{\"deviceId\":\"1\",\"command\":\"VolUp\"}}},\"pad\":\"";
    FILE *f = __real_fopen(s_map_path, "w");
    if (!f) { perror(s_map_path); exit(1); }
    fputs(head, f);
    for (long i = (long)strlen(head); i < size - 2; i++) fputc('x', f);
    fputs("\"}", f);
    fclose(f);
}

static int failures;
static char s_out_path[160];
static char s_out[2048];

/* get_remote_map_unlocked(1), its stdout kept in s_out */
static cJSON *load_logged(void) {
    fflush(stdout);
    int saved = dup(1);
    FILE *o = __real_fopen(s_out_path, "w");
    if (!o || saved < 0) { perror(s_out_path); exit(1); }
    dup2(fileno(o), 1);
    cJSON *m = get_remote_map_unlocked(1);
    fflush(stdout);
    dup2(saved, 1);
    close(saved);
    fclose(o);
    FILE *r = __real_fopen(s_out_path, "r");
    size_t n = r ? fread(s_out, 1, sizeof(s_out) - 1, r) : 0;
    if (r) fclose(r);
    s_out[n] = '\0';
    return m;
}

static void check(const char *what, long size, int want_loaded) {
    write_map(size);
    rf_keymap_invalidate_map(1);
    int loaded = load_logged() != NULL;
    printf("[%s] %s (%ld bytes: %s)\n", loaded == want_loaded ? "+" : "-", what, size, loaded ? "loaded" : "not loaded");
    if (loaded != want_loaded) failures++;
    /* hub_rf's log says what it did: "Loaded" only for a map it loaded, else why not, once */
    int said_loaded = strstr(s_out, "Loaded remote slot 1 map") != NULL;
    int said_refused = strstr(s_out, "map not loaded") != NULL && strstr(s_out, "262144") != NULL;
    int log_ok = want_loaded ? (said_loaded && !said_refused) : (!said_loaded && said_refused);
    printf("[%s] and the log says so: %s", log_ok ? "+" : "-", s_out[0] ? s_out : "(nothing)\n");
    if (!log_ok) failures++;
    if (!want_loaded) {
        load_logged();
        printf("[%s] a key after it does not log it again%s", s_out[0] ? "-" : "+", s_out[0] ? ": " : "\n");
        if (s_out[0]) { printf("%s", s_out); failures++; }
    }
}

int main(void) {
    printf("[*] test_rf_keymap_map_size\n");
    char dir[64];
    snprintf(dir, sizeof(dir), "/tmp/hng_keymap_size.XXXXXX");
    if (!mkdtemp(dir)) { perror("mkdtemp"); return 1; }
    snprintf(s_map_path, sizeof(s_map_path), "%s/map.json", dir);
    snprintf(s_out_path, sizeof(s_out_path), "%s/out.txt", dir);

    check("a map one byte under the limit is loaded", REMOTE_MAP_FILE_MAX - 1, 1);
    check("a map at the limit is not (the API does not serve it)", REMOTE_MAP_FILE_MAX, 0);
    check("nor one between the limit and the old 500000", 400000, 0);

    /* a map under the limit that is not JSON: not loaded, said once, and why */
    FILE *bf = __real_fopen(s_map_path, "w");
    if (!bf) { perror(s_map_path); return 1; }
    fputs("{\"activities\":{\"10\":", bf);
    fclose(bf);
    rf_keymap_invalidate_map(1);
    int bad_loaded = load_logged() != NULL;
    int bad_said = strstr(s_out, "map not loaded") != NULL && strstr(s_out, "is not valid JSON") != NULL &&
                   strstr(s_out, "Loaded remote slot 1 map") == NULL;
    printf("[%s] a map that is not JSON is not loaded, and the log says why: %s", !bad_loaded && bad_said ? "+" : "-",
           s_out[0] ? s_out : "(nothing)\n");
    if (bad_loaded || !bad_said) failures++;
    load_logged();
    printf("[%s] a key after it does not log it again%s", s_out[0] ? "-" : "+", s_out[0] ? ": " : "\n");
    if (s_out[0]) { printf("%s", s_out); failures++; }

    rf_keymap_invalidate_map(1);
    unlink(s_map_path);
    unlink(s_out_path);
    rmdir(dir);
    if (failures) {
        printf("[-] test_rf_keymap_map_size: %d failure(s)\n", failures);
        return 1;
    }
    printf("[+] test_rf_keymap_map_size: all passed\n");
    return 0;
}
