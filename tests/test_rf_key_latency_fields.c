/*
 * test_rf_key_latency_fields.c - hub_rf's side of GET /api/latency (rf_keymap.c): a key event on
 * the key channel carries "ts" (when the RF packet was read: g_rf_key_rx_ms of the receive
 * thread), "dts" (when hub_rf handed it to the channel) and "kd": 1 when the key binds a
 * longPress or a doublePress (the disambiguated path), for a hard key and a screen button.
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

#include "rf_keymap.h"
#include "rf_state.h"

static volatile uint64_t s_now_ms = 1000;
uint64_t __wrap_get_monotonic_ms(void) { return s_now_ms; }

static char s_dir[64];
static char s_map_path[128];
static char s_act_path[128];
static char s_state_path[128];
static char s_switches_path[128];

FILE *__real_fopen(const char *path, const char *mode);
FILE *__wrap_fopen(const char *path, const char *mode) {
    if (path && strcmp(path, "/data/harmony/remote_slot1_map.json") == 0) return __real_fopen(s_map_path, mode);
    if (path && (strcmp(path, "/tmp/current_activity") == 0 || strcmp(path, "/data/harmony/current_activity") == 0))
        return __real_fopen(s_act_path, mode);
    if (path && strcmp(path, "/tmp/activity_state") == 0) return __real_fopen(s_state_path, mode);
    if (path && strcmp(path, "/tmp/activity_switches") == 0) return __real_fopen(s_switches_path, mode);
    if (path && strncmp(path, "/data/", 6) == 0) return NULL;
    return __real_fopen(path, mode);
}

int __wrap_http_post_local(int port, const char *path, const char *body) {
    (void)port; (void)path; (void)body;
    return 200;
}

static void write_file(const char *path, const char *text) {
    FILE *f = __real_fopen(path, "w");
    assert(f != NULL);
    fputs(text, f);
    fclose(f);
}

static char s_sock_path[100];
static int s_key_fd = -1;

/* The next datagram, waiting up to 1 s; NULL when none came */
static cJSON *next_event(void) {
    for (int i = 0; i < 200; i++) {
        char buf[600];
        ssize_t r = recv(s_key_fd, buf, sizeof(buf) - 1, MSG_DONTWAIT);
        if (r > 0) {
            buf[r] = '\0';
            return cJSON_Parse(buf);
        }
        usleep(5 * 1000);
    }
    return NULL;
}

static void drain(void) {
    char buf[600];
    usleep(30 * 1000);
    while (recv(s_key_fd, buf, sizeof(buf), MSG_DONTWAIT) > 0) {}
}

static double num(cJSON *o, const char *name) {
    cJSON *v = cJSON_GetObjectItemCaseSensitive(o, name);
    return (v && cJSON_IsNumber(v)) ? v->valuedouble : -1;
}

static const char *str(cJSON *o, const char *name) {
    cJSON *v = cJSON_GetObjectItemCaseSensitive(o, name);
    return (v && cJSON_IsString(v)) ? v->valuestring : "";
}

int main(void) {
    snprintf(s_dir, sizeof(s_dir), "/tmp/test_rf_lat.XXXXXX");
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
    write_file(s_map_path,
               "{\"activities\": {\"100\": {"
               "  \"VolumeUp\": {\"type\": \"command\", \"deviceId\": \"1\", \"command\": \"VolumeUp\"},"
               "  \"VolumeMute\": {\"type\": \"command\", \"deviceId\": \"1\", \"command\": \"Mute\","
               "    \"longPress\": {\"type\": \"command\", \"deviceId\": \"1\", \"command\": \"Night\"},"
               "    \"longPressMs\": 400},"
               "  \"screen_buttons\": ["
               "    {\"label\": \"Lights\", \"deviceId\": \"1\", \"command\": \"LightsToggle\","
               "     \"longPress\": {\"type\": \"command\", \"deviceId\": \"1\", \"command\": \"LightsDim\"}},"
               "    {\"label\": \"Fan\", \"deviceId\": \"1\", \"command\": \"FanToggle\"}"
               "  ]"
               "}}}");
    rf_keymap_invalidate_map(1);

    /* 1. A fast key: ts and dts, no kd */
    s_now_ms = 1000;
    dispatch_remote_button(1, "VolumeUp", "press", NULL);
    cJSON *ev = next_event();
    assert(ev && strcmp(str(ev, "command"), "VolumeUp") == 0 && strcmp(str(ev, "action"), "press") == 0);
    assert(num(ev, "ts") == 1000 && num(ev, "dts") == 1000);
    assert(cJSON_GetObjectItemCaseSensitive(ev, "kd") == NULL);
    cJSON_Delete(ev);
    dispatch_remote_button(1, "VolumeUp", "release", NULL);
    drain();
    printf("[+] 1. fast key: ts and dts, no kd\n");

    /* 2. A key with a longPress: decided by the tick 410 ms later, kd 1, dts at the decision */
    s_now_ms = 2000;
    dispatch_remote_button(1, "VolumeMute", "press", NULL);
    s_now_ms = 2410;
    rf_keymap_tick_disambig();
    ev = next_event();
    assert(ev && strcmp(str(ev, "command"), "Night") == 0);
    /* ts is the decision (hub_daemon's stale check), kts the key-down it decided */
    assert(num(ev, "ts") == 2410 && num(ev, "kts") == 2000 && num(ev, "dts") == 2410 && num(ev, "kd") == 1);
    cJSON_Delete(ev);
    dispatch_remote_button(1, "VolumeMute", "release", NULL);
    ev = next_event();
    assert(ev && strcmp(str(ev, "action"), "release") == 0 && num(ev, "kd") == 1);
    assert(cJSON_GetObjectItemCaseSensitive(ev, "kts") == NULL); /* the release's own time */
    cJSON_Delete(ev);
    /* the next fast key is fast again */
    s_now_ms = 3000;
    dispatch_remote_button(1, "VolumeUp", "press", NULL);
    ev = next_event();
    assert(ev && cJSON_GetObjectItemCaseSensitive(ev, "kd") == NULL && cJSON_GetObjectItemCaseSensitive(ev, "kts") == NULL);
    cJSON_Delete(ev);
    dispatch_remote_button(1, "VolumeUp", "release", NULL);
    drain();
    printf("[+] 2. longPress key: kd 1, dts when decided; the next fast key without kd\n");

    /* 3. Through the queue: the key keeps the time its RF packet was read (g_rf_key_rx_ms on
     * the receive thread), not the time of the enqueue or of the send */
    pthread_t th;
    g_running = true;
    assert(pthread_create(&th, NULL, dispatch_worker, NULL) == 0);
    s_now_ms = 4000;
    g_rf_key_rx_ms = 3990;
    enqueue_remote_button(1, "VolumeUp", "press", NULL);
    g_rf_key_rx_ms = 0;
    ev = next_event();
    assert(ev && num(ev, "ts") == 3990 && num(ev, "dts") == 4000);
    cJSON_Delete(ev);
    s_now_ms = 4100; /* without a read time: the enqueue's */
    enqueue_remote_button(1, "VolumeUp", "release", NULL);
    ev = next_event();
    assert(ev && strcmp(str(ev, "action"), "release") == 0 && num(ev, "ts") == 4100);
    cJSON_Delete(ev);
    printf("[+] 3. queued key: ts is the RF read time\n");

    /* 4. Screen buttons: one with a longPress (kd 1 once held), one without (no kd) */
    s_now_ms = 5000;
    g_rf_key_rx_ms = 4995;
    enqueue_remote_screen_button(1, "100", 0, 0, "press");
    g_rf_key_rx_ms = 0;
    usleep(30 * 1000);
    s_now_ms = 5520;
    enqueue_remote_screen_button(1, "100", 0, 0, "hold");
    ev = next_event();
    assert(ev && strcmp(str(ev, "command"), "LightsDim") == 0);
    assert(num(ev, "ts") == 5520 && num(ev, "kts") == 4995 && num(ev, "dts") == 5520 && num(ev, "kd") == 1);
    cJSON_Delete(ev);
    enqueue_remote_screen_button(1, "100", 0, 0, "release");
    drain();
    s_now_ms = 6000;
    enqueue_remote_screen_button(1, "100", 1, 0, "press");
    ev = next_event();
    assert(ev && strcmp(str(ev, "command"), "FanToggle") == 0 && cJSON_GetObjectItemCaseSensitive(ev, "kd") == NULL);
    cJSON_Delete(ev);
    enqueue_remote_screen_button(1, "100", 1, 0, "release");
    drain();
    printf("[+] 4. screen buttons: kd only with a longPress\n");

    g_running = false;
    enqueue_remote_button(1, "", "release", NULL);
    pthread_join(th, NULL);

    close(s_key_fd);
    unlink(s_sock_path);
    unlink(s_map_path);
    unlink(s_act_path);
    unlink(s_state_path);
    unlink(s_switches_path);
    rmdir(s_dir);
    printf("[+] test_rf_key_latency_fields passed\n");
    return 0;
}
