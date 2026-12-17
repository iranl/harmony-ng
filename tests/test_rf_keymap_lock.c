/*
 * test_rf_keymap_lock.c - Concurrency stress test verifying thread-safety of
 * get_remote_map_unlocked(), rf_keymap_invalidate_map(), and dispatch_remote_button().
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <unistd.h>
#include <assert.h>

#include "rf_keymap.h"
#include "cJSON.h"
int g_log_level = 3; /* hub_log.h: every line, as before the levels */

volatile bool g_running = true;
uint64_t get_monotonic_ms(void) { return 0; }
int http_post_local(int port, const char *path, const char *body) {
    (void)port; (void)path; (void)body;
    return 200;
}
void mark_remote_slot_active(uint8_t slot) { (void)slot; }
bool is_companion_slot(uint8_t slot) { (void)slot; return false; }
/* a paired screen remote: the map stays cached until the test invalidates it */
bool rf_slot_keeps_pushed_map(uint8_t slot) { (void)slot; return true; }
bool is_smart_keyboard_slot(uint8_t slot) { (void)slot; return false; }
void rf_note_slot_family(uint8_t slot, remote_model_t family) { (void)slot; (void)family; }

static volatile int s_stop = 0;

static void *invalidator_thread(void *arg) {
    (void)arg;
    while (!s_stop) {
        rf_keymap_invalidate_map(1);
        usleep(100);
    }
    return NULL;
}

static void *reader_thread(void *arg) {
    (void)arg;
    char out_dev[64];
    char out_cmd[64];
    for (int i = 0; i < 2000 && !s_stop; i++) {
        /* Read activity button */
        dispatch_remote_button(1, "DirectionUp", "press", NULL);

        /* Read device button */
        dispatch_remote_button(1, "VolumeUp", "press", "dev1");

        /* Read screen button with g_map_lock */
        get_remote_screen_button(1, "act1", 0, out_dev, sizeof(out_dev), out_cmd, sizeof(out_cmd));

        /* Direct unlocked lookup while holding lock */
        pthread_mutex_lock(&g_map_lock);
        cJSON *map = get_remote_map_unlocked(1);
        if (map) {
            cJSON *acts = cJSON_GetObjectItemCaseSensitive(map, "activities");
            if (acts && cJSON_IsObject(acts)) {
                cJSON_GetObjectItemCaseSensitive(acts, "act1");
            }
        }
        pthread_mutex_unlock(&g_map_lock);
    }
    return NULL;
}

int main(void) {
    printf("[*] Starting test_rf_keymap_lock concurrency stress test...\n");

    /* Create dummy remote_slot1_map.json */
    FILE *f = fopen("/data/harmony/remote_slot1_map.json", "w");
    assert(f != NULL);
    const char *sample =
            "{\n"
            "  \"activities\": {\n"
            "    \"act1\": {\n"
            "      \"DirectionUp\": {\"type\":\"command\",\"action\":\"device_cmd\",\"deviceId\":\"dev1\",\"command\":\"Up\"},\n"
            "      \"screen_buttons\": [{\"deviceId\":\"dev1\",\"command\":\"Select\"}]\n"
            "    }\n"
            "  },\n"
            "  \"devices\": {\n"
            "    \"dev1\": {\n"
            "      \"VolumeUp\": {\"type\":\"command\",\"action\":\"device_cmd\",\"command\":\"VolUp\"},\n"
            "      \"screen_buttons\": [\n"
            "        {\"label\":\"CustomPower\",\"deviceId\":\"dev1\",\"command\":\"PowerToggle\"},\n"
            "        {\"label\":\"HDMI 1\",\"deviceId\":\"dev2\",\"command\":\"InputHdmi1\"},\n"
            "        {\"label\":\"Level\",\"deviceId\":\"dev4\",\"command\":\"Level\",\"value\":0.5},\n"
            "        {\"label\":\"Entr\xc3\xa9" "e HDMI 2\",\"deviceId\":\"dev2\",\"command\":\"InputHdmi2\"}\n"
            "      ]\n"
            "    },\n"
            "    \"dev3\": {\n"
            "      \"VolumeUp\": {\"type\":\"command\",\"action\":\"device_cmd\",\"command\":\"VolUp\"}\n"
            "    }\n"
            "  }\n"
            "}\n";
        fputs(sample, f);
        fclose(f);

    /* Verify per-device screen_buttons lookup (#386) before concurrency stress */
    char out_dev[64], out_cmd[64];
    assert(get_remote_device_screen_button(1, "dev1", 0, "CustomPower", out_dev, sizeof(out_dev), out_cmd, sizeof(out_cmd)) == 1);
    assert(strcmp(out_dev, "dev1") == 0 && strcmp(out_cmd, "PowerToggle") == 0);
    /* Index moved: prefix still resolves */
    assert(get_remote_device_screen_button(1, "dev1", 5, "HDMI 1", out_dev, sizeof(out_dev), out_cmd, sizeof(out_cmd)) == 1);
    assert(strcmp(out_dev, "dev2") == 0 && strcmp(out_cmd, "InputHdmi1") == 0);
    /* Non-ASCII label: remote replaces bytes outside 0x20..0x7E with spaces */
    assert(get_remote_device_screen_button(1, "dev1", 2, "Entr  e HDMI 2", out_dev, sizeof(out_dev), out_cmd, sizeof(out_cmd)) == 1);
    assert(strcmp(out_dev, "dev2") == 0 && strcmp(out_cmd, "InputHdmi2") == 0);
    /* The fixed value of a button (a Home Assistant slider, 12.4) comes with it, as JSON text */
    {
        char out_value[RF_VALUE_MAX] = "stale";
        assert(get_remote_device_screen_button_ref(1, "dev1", 2, "Level", out_dev, sizeof(out_dev), out_cmd, sizeof(out_cmd),
                                                   NULL, 0, NULL, 0, NULL, 0, out_value, sizeof(out_value)) == 1);
        assert(strcmp(out_dev, "dev4") == 0 && strcmp(out_value, "0.5") == 0);
        strcpy(out_value, "stale");
        assert(get_remote_device_screen_button_ref(1, "dev1", 0, "CustomPower", out_dev, sizeof(out_dev), out_cmd, sizeof(out_cmd),
                                                   NULL, 0, NULL, 0, NULL, 0, out_value, sizeof(out_value)) == 1);
        assert(out_value[0] == '\0');
    }
    /* Unknown index/prefix when screen_buttons exists returns 0 (no fallback to raw commands) */
    assert(get_remote_device_screen_button(1, "dev1", 5, "NoSuchBtn", out_dev, sizeof(out_dev), out_cmd, sizeof(out_cmd)) == 0);
    /* Device without screen_buttons returns -1 (caller falls back to devices.json) */
    assert(get_remote_device_screen_button(1, "dev3", 0, "PowerOn", out_dev, sizeof(out_dev), out_cmd, sizeof(out_cmd)) == -1);

    pthread_t inv_th;
    pthread_t rdr_th1, rdr_th2;

    pthread_create(&inv_th, NULL, invalidator_thread, NULL);
    pthread_create(&rdr_th1, NULL, reader_thread, NULL);
    pthread_create(&rdr_th2, NULL, reader_thread, NULL);

    pthread_join(rdr_th1, NULL);
    pthread_join(rdr_th2, NULL);
    s_stop = 1;
    pthread_join(inv_th, NULL);

    printf("[+] test_rf_keymap_lock passed: no use-after-free or race condition observed\n");
    return 0;
}
