/*
 * test_rf_keymap_long_double.c - Phase 2 longPress, doublePress, fast path,
 * screen-button PRESS/HOLD/RELEASE, screenless Companion long/double, and key ACK dedup.
 */
#include <assert.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include "rf_button_list.h"
#include "rf_keymap.h"
#include "rf_state.h"

static uint64_t s_now_ms = 1000;
uint64_t __wrap_get_monotonic_ms(void) { return s_now_ms; }

static char s_dir[64];
static char s_map_path[128];
static char s_act_path[128];
static char s_state_path[128];
static char s_switches_path[128];

FILE *__real_fopen(const char *path, const char *mode);
FILE *__wrap_fopen(const char *path, const char *mode) {
    if (path && (strcmp(path, "/data/harmony/remote_slot1_map.json") == 0 ||
                 strcmp(path, "/data/harmony/remote_slot2_map.json") == 0)) {
        return __real_fopen(s_map_path, mode);
    }
    if (path && (strcmp(path, "/tmp/current_activity") == 0 ||
                 strcmp(path, "/data/harmony/current_activity") == 0)) {
        return __real_fopen(s_act_path, mode);
    }
    if (path && strcmp(path, "/tmp/activity_state") == 0) return __real_fopen(s_state_path, mode);
    if (path && strcmp(path, "/tmp/activity_switches") == 0) return __real_fopen(s_switches_path, mode);
    if (path && strncmp(path, "/data/", 6) == 0) return NULL;
    return __real_fopen(path, mode);
}

typedef struct {
    char path[48];
    char body[256];
} post_rec_t;

static post_rec_t s_posts[64];
static volatile int s_post_count = 0;
static pthread_mutex_t s_post_lock = PTHREAD_MUTEX_INITIALIZER;

int __wrap_http_post_local(int port, const char *path, const char *body) {
    (void)port;
    pthread_mutex_lock(&s_post_lock);
    if (s_post_count < 64) {
        snprintf(s_posts[s_post_count].path, sizeof(s_posts[0].path), "%s", path ? path : "");
        snprintf(s_posts[s_post_count].body, sizeof(s_posts[0].body), "%s", body ? body : "");
        s_post_count++;
    }
    pthread_mutex_unlock(&s_post_lock);
    return 200;
}

/* the long presses rf_keymap.c reported (rf_keymap_on_long_press) */
static volatile int s_long_n;
static uint8_t s_long_slot;
static char s_long_button[32];
static void on_long_press(uint8_t slot, const char *button) {
    s_long_slot = slot;
    snprintf(s_long_button, sizeof(s_long_button), "%s", button ? button : "(screen)");
    s_long_n++;
}

static void write_file(const char *path, const char *text) {
    FILE *f = __real_fopen(path, "w");
    assert(f != NULL);
    fputs(text, f);
    fclose(f);
}

static char s_sock_path[128];
static int s_key_fd = -1;

static int drain_key_sock(void) {
    int n = 0;
    for (;;) {
        char buf[512];
        ssize_t r = recv(s_key_fd, buf, sizeof(buf) - 1, MSG_DONTWAIT);
        if (r <= 0) break;
        buf[r] = '\0';
        pthread_mutex_lock(&s_post_lock);
        if (s_post_count < 64) {
            snprintf(s_posts[s_post_count].path, sizeof(s_posts[0].path), "/key_sock");
            snprintf(s_posts[s_post_count].body, sizeof(s_posts[0].body), "%s", buf);
            s_post_count++;
        }
        pthread_mutex_unlock(&s_post_lock);
        n++;
    }
    return n;
}

static void clear_posts(void) {
    char buf[512];
    while (s_key_fd >= 0 && recv(s_key_fd, buf, sizeof(buf), MSG_DONTWAIT) > 0) {}
    pthread_mutex_lock(&s_post_lock);
    s_post_count = 0;
    pthread_mutex_unlock(&s_post_lock);
}

static int wait_posts(int want) {
    for (int i = 0; i < 100; i++) {
        drain_key_sock();
        pthread_mutex_lock(&s_post_lock);
        int c = s_post_count;
        pthread_mutex_unlock(&s_post_lock);
        if (c >= want) return c;
        usleep(5 * 1000);
    }
    return s_post_count;
}

int main(void) {
    snprintf(s_dir, sizeof(s_dir), "/tmp/test_rf_kd.XXXXXX");
    assert(mkdtemp(s_dir) != NULL);
    snprintf(s_map_path, sizeof(s_map_path), "%s/map.json", s_dir);
    snprintf(s_act_path, sizeof(s_act_path), "%s/current_activity", s_dir);
    snprintf(s_state_path, sizeof(s_state_path), "%s/activity_state", s_dir);
    snprintf(s_switches_path, sizeof(s_switches_path), "%s/switches", s_dir);
    snprintf(s_sock_path, sizeof(s_sock_path), "%s/key.sock", s_dir);

    s_key_fd = socket(AF_UNIX, SOCK_DGRAM, 0);
    assert(s_key_fd >= 0);
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", s_sock_path);
    assert(bind(s_key_fd, (struct sockaddr *)&addr, sizeof(addr)) == 0);
    g_rf_key_sock_path = s_sock_path;

    write_file(s_act_path, "100\n");
    write_file(s_state_path, "running\n");
    write_file(s_switches_path, "1\n");

    const char *map_json =
        "{"
        "  \"activities\": {"
        "    \"-1\": {"
        "      \"WatchTVActivity\": {"
        "        \"action\": \"activity_start\", \"activityId\": \"100\","
        "        \"longPress\": {\"action\": \"activity_start\", \"activityId\": \"200\"}"
        "      },"
        "      \"PowerOffActivity\": {"
        "        \"longPress\": {\"type\": \"command\", \"deviceId\": \"1\", \"command\": \"AllOffMacro\"}"
        "      }"
        "    },"
        "    \"100\": {"
        "      \"VolumeUp\": {\"type\": \"command\", \"deviceId\": \"1\", \"command\": \"VolumeUp\"},"
        "      \"VolumeMute\": {"
        "        \"type\": \"command\", \"deviceId\": \"1\", \"command\": \"Mute\","
        "        \"longPress\": {\"type\": \"command\", \"deviceId\": \"1\", \"command\": \"SubwooferToggle\"},"
        "        \"doublePress\": {\"type\": \"command\", \"deviceId\": \"1\", \"command\": \"NightMode\"},"
        "        \"longPressMs\": 400,"
        "        \"doublePressMs\": 250"
        "      },"
        "      \"screen_buttons\": ["
        "        {\"label\": \"Lights\", \"deviceId\": \"1\", \"command\": \"LightsToggle\","
        "         \"longPress\": {\"type\": \"command\", \"deviceId\": \"1\", \"command\": \"LightsDim\"},"
        "         \"doublePress\": {\"type\": \"command\", \"deviceId\": \"1\", \"command\": \"LightsOff\"}}"
        "      ]"
        "    }"
        "  }"
        "}";
    write_file(s_map_path, map_json);
    rf_keymap_invalidate_map(1);

    rf_keymap_on_long_press(on_long_press);

    /* 1. Zero-latency fast path for VolumeUp (neither longPress nor doublePress) */
    clear_posts();
    dispatch_remote_button(1, "VolumeUp", "press", NULL);
    drain_key_sock();
    assert(s_post_count == 1);
    assert(strstr(s_posts[0].body, "\"command\":\"VolumeUp\"") != NULL);
    assert(strstr(s_posts[0].body, "\"action\":\"press\"") != NULL);
    dispatch_remote_button(1, "VolumeUp", "release", NULL);
    drain_key_sock();
    assert(s_post_count == 2);
    assert(strstr(s_posts[1].body, "\"action\":\"release\"") != NULL);
    assert(s_long_n == 0); /* a key without a long press */
    printf("[+] 1. Zero-latency fast path verified.\n");

    /* 2. Long press disambiguation on VolumeMute (threshold 400 ms) */
    clear_posts();
    s_now_ms = 2000;
    dispatch_remote_button(1, "VolumeMute", "press", NULL);
    drain_key_sock();
    assert(s_post_count == 0); /* deferred while PendingPress */
    s_now_ms = 2390;
    rf_keymap_tick_disambig();
    assert(s_long_n == 0); /* not before the threshold */
    s_now_ms = 2410;
    rf_keymap_tick_disambig();
    assert(s_long_n == 1 && s_long_slot == 1 && strcmp(s_long_button, "VolumeMute") == 0);
    drain_key_sock();
    assert(s_post_count == 1);
    assert(strstr(s_posts[0].body, "\"command\":\"SubwooferToggle\"") != NULL);
    dispatch_remote_button(1, "VolumeMute", "hold", NULL);
    assert(s_long_n == 1); /* once per long press: not for its holds, nor for its release */
    dispatch_remote_button(1, "VolumeMute", "release", NULL);
    assert(s_long_n == 1);
    drain_key_sock();
    assert(s_post_count == 3);
    assert(strstr(s_posts[2].body, "\"command\":\"SubwooferToggle\"") != NULL);
    assert(strstr(s_posts[2].body, "\"action\":\"release\"") != NULL);
    printf("[+] 2. Long press threshold + release verified.\n");

    /* 3. Double press on VolumeMute within 250 ms vs single short tap after timeout */
    clear_posts();
    s_now_ms = 3000;
    dispatch_remote_button(1, "VolumeMute", "press", NULL);
    s_now_ms = 3100;
    dispatch_remote_button(1, "VolumeMute", "release", NULL);
    drain_key_sock();
    assert(s_post_count == 0); /* waiting for 2nd press */
    s_now_ms = 3220;
    dispatch_remote_button(1, "VolumeMute", "press", NULL);
    drain_key_sock();
    assert(s_post_count == 1);
    assert(strstr(s_posts[0].body, "\"command\":\"NightMode\"") != NULL);
    dispatch_remote_button(1, "VolumeMute", "release", NULL);

    clear_posts();
    s_now_ms = 4000;
    dispatch_remote_button(1, "VolumeMute", "press", NULL);
    s_now_ms = 4080;
    dispatch_remote_button(1, "VolumeMute", "release", NULL);
    drain_key_sock();
    assert(s_post_count == 0);
    s_now_ms = 4350;
    rf_keymap_tick_disambig();
    drain_key_sock();
    assert(s_post_count == 1);
    assert(strstr(s_posts[0].body, "\"command\":\"Mute\"") != NULL);
    assert(s_long_n == 1); /* a double press and a short tap report none */

    /* let go past the threshold before the tick saw it: the long action runs, but no pulse:
     * the key is up already */
    clear_posts();
    s_now_ms = 4500;
    dispatch_remote_button(1, "VolumeMute", "press", NULL);
    s_now_ms = 4950;
    dispatch_remote_button(1, "VolumeMute", "release", NULL);
    drain_key_sock();
    assert(s_post_count == 1 && strstr(s_posts[0].body, "\"command\":\"SubwooferToggle\"") != NULL);
    assert(s_long_n == 1);
    printf("[+] 3. Double press & deferred single short tap verified.\n");

    /* 4. On-screen button PRESS -> HOLD (triggers longPress) -> RELEASE via dispatch_worker */
    pthread_t th;
    g_running = true;
    assert(pthread_create(&th, NULL, dispatch_worker, NULL) == 0);
    clear_posts();
    s_now_ms = 5000;
    enqueue_remote_screen_button(1, "100", 0, 0, "press");
    usleep(30 * 1000);
    assert(s_post_count == 0);
    s_now_ms = 5520;
    enqueue_remote_screen_button(1, "100", 0, 0, "hold");
    /* both, the press and the hold: a release drops a hold that is still in the queue */
    assert(wait_posts(2) == 2);
    assert(strstr(s_posts[0].body, "\"command\":\"LightsDim\"") != NULL);
    enqueue_remote_screen_button(1, "100", 0, 0, "release");
    assert(wait_posts(3) == 3); /* press, hold, release */
    /* told apart from a key: the button's position, on every event (#715) */
    for (int i = 0; i < 3; i++) assert(strstr(s_posts[i].body, "\"screenButton\":0") != NULL);

    /* a command held on a device page has its position too; a physical key has none */
    clear_posts();
    enqueue_remote_device_cmd_action(1, "1", "Menu", NULL, NULL, NULL, NULL, "press", 3);
    enqueue_remote_device_cmd_action(1, "1", "Menu", NULL, NULL, NULL, NULL, "release", 3);
    assert(wait_posts(2) >= 2);
    assert(strstr(s_posts[0].body, "\"button\":\"Menu\"") != NULL);
    assert(strstr(s_posts[0].body, "\"screenButton\":3") != NULL);
    assert(strstr(s_posts[1].body, "\"screenButton\":3") != NULL);
    clear_posts();
    enqueue_remote_button(1, "Menu", "press", NULL);
    enqueue_remote_button(1, "Menu", "release", NULL);
    assert(wait_posts(2) >= 2);
    assert(strstr(s_posts[0].body, "\"button\":\"Menu\"") != NULL);
    assert(strstr(s_posts[0].body, "screenButton") == NULL);

    /* no frame comes after the press, or after the release: the worker, idle before, looks at the
     * time itself and sends the long press, and the short one once no second press came */
    usleep(50 * 1000);
    clear_posts();
    s_now_ms = 7000;
    enqueue_remote_screen_button(1, "100", 0, 0, "press");
    usleep(30 * 1000);
    s_now_ms = 7520;
    assert(wait_posts(1) == 1 && strstr(s_posts[0].body, "\"command\":\"LightsDim\"") != NULL);
    enqueue_remote_screen_button(1, "100", 0, 0, "release");
    assert(wait_posts(2) == 2);
    usleep(50 * 1000);
    clear_posts();
    s_now_ms = 8000;
    enqueue_remote_screen_button(1, "100", 0, 0, "press");
    enqueue_remote_screen_button(1, "100", 0, 0, "release");
    usleep(30 * 1000);
    assert(s_post_count == 0);
    s_now_ms = 8300;
    assert(wait_posts(1) == 1 && strstr(s_posts[0].body, "\"command\":\"LightsToggle\"") != NULL);

    g_running = false;
    enqueue_remote_button(1, "", "release", NULL);
    pthread_join(th, NULL);
    assert(s_long_n == 3 && strcmp(s_long_button, "(screen)") == 0);
    printf("[+] 4. On-screen button PRESS/HOLD/RELEASE -> longPress verified.\n");

    /* 5. Screenless Companion PowerOffActivity & activity key longPress */
    rf_note_slot_family(2, REMOTE_MODEL_COMPANION);
    rf_keymap_invalidate_map(2);
    clear_posts();
    s_now_ms = 6000;
    dispatch_remote_button(2, "PowerOffActivity", "press", NULL);
    s_now_ms = 6100;
    dispatch_remote_button(2, "PowerOffActivity", "release", NULL);
    assert(s_post_count == 1);
    assert(strcmp(s_posts[0].path, "/api/poweroff") == 0);

    clear_posts();
    s_now_ms = 7000;
    dispatch_remote_button(2, "WatchTVActivity", "press", NULL);
    s_now_ms = 7550;
    rf_keymap_tick_disambig();
    assert(s_post_count == 1);
    assert(strcmp(s_posts[0].path, "/api/activity") == 0);
    assert(strstr(s_posts[0].body, "200") != NULL);
    dispatch_remote_button(2, "WatchTVActivity", "release", NULL);
    printf("[+] 5. Screenless Companion PowerOff & activity key longPress verified.\n");

    /* 6. RF button list sets has_long/has_double and omits long/double WatchTVActivity from triggers */
    cJSON *parsed_map = cJSON_Parse(map_json);
    rf_button_entry_t btns[8];
    int nbtn = rf_build_button_list(parsed_map, btns, 8, 1, 1);
    assert(nbtn >= 1);
    int found_screen = 0;
    for (int i = 0; i < nbtn; i++) {
        if (strcmp(btns[i].label, "Lights") == 0) {
            found_screen = 1;
            assert(btns[i].has_long == 1 && btns[i].has_double == 1);
        }
        assert(strcmp(btns[i].label, "WatchTVActivity") != 0);
    }
    assert(found_screen == 1);
    cJSON_Delete(parsed_map);
    printf("[+] 6. rf_button_list has_long/has_double & trigger exclusion verified.\n");

    /* 7. Key ACK retry deduplication */
    s_now_ms = 8000;
    assert(rf_key_note_event_dedup(1, 5, 0x0010, 1, "VolumeMute") == 0);
    s_now_ms = 8045;
    assert(rf_key_note_event_dedup(1, 5, 0x0010, 1, "VolumeMute") == 1);
    s_now_ms = 8100;
    assert(rf_key_note_event_dedup(1, 6, 0x0010, 1, "VolumeMute") == 0);
    printf("[+] 7. Key delivery ACK retry deduplication verified.\n");

    close(s_key_fd);
    unlink(s_sock_path);
    unlink(s_map_path);
    unlink(s_act_path);
    unlink(s_state_path);
    unlink(s_switches_path);
    rmdir(s_dir);
    printf("[+] ALL RF KEYMAP LONG/DOUBLE TESTS PASSED!\n");
    return 0;
}
