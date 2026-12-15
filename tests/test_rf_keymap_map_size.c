/*
 * test_rf_keymap_map_size.c - hub_rf loads a slot's key map below REMOTE_MAP_FILE_MAX
 * (remote_slots.h), the size the Hub's API serves, saves and restores. It loaded up to 500000
 * bytes, so a restored map the API answered as empty still worked on the remote.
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

static void check(const char *what, long size, int want_loaded) {
    write_map(size);
    rf_keymap_invalidate_map(1);
    int loaded = get_remote_map_unlocked(1) != NULL;
    printf("[%s] %s (%ld bytes: %s)\n", loaded == want_loaded ? "+" : "-", what, size, loaded ? "loaded" : "not loaded");
    if (loaded != want_loaded) failures++;
}

int main(void) {
    printf("[*] test_rf_keymap_map_size\n");
    char dir[64];
    snprintf(dir, sizeof(dir), "/tmp/hng_keymap_size.XXXXXX");
    if (!mkdtemp(dir)) { perror("mkdtemp"); return 1; }
    snprintf(s_map_path, sizeof(s_map_path), "%s/map.json", dir);

    check("a map one byte under the limit is loaded", REMOTE_MAP_FILE_MAX - 1, 1);
    check("a map at the limit is not (the API does not serve it)", REMOTE_MAP_FILE_MAX, 0);
    check("nor one between the limit and the old 500000", 400000, 0);

    rf_keymap_invalidate_map(1);
    unlink(s_map_path);
    rmdir(dir);
    if (failures) {
        printf("[-] test_rf_keymap_map_size: %d failure(s)\n", failures);
        return 1;
    }
    printf("[+] test_rf_keymap_map_size: all passed\n");
    return 0;
}
