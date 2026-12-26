/*
 * test_rf_ha_values.c - what hub_rf sends to hub_daemon for a Home Assistant command (docs/API.md
 * 12.4): the remote's slot, origin remote, and a binding's fixed value, on the key channel and on
 * the HTTP fallback (no key channel). rf_keymap.c with fopen, http_post_local and the clock wrapped.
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

#include "cJSON.h"
#include "rf_button_list.h"
#include "rf_keymap.h"
#include "rf_state.h"

static uint64_t s_now_ms = 1000;
uint64_t __wrap_get_monotonic_ms(void) { return s_now_ms; }

static char s_dir[64], s_map_path[128], s_act_path[128], s_state_path[128], s_switches_path[128], s_dev_path[128];

FILE *__real_fopen(const char *path, const char *mode);
FILE *__wrap_fopen(const char *path, const char *mode) {
    if (path && (strcmp(path, "/data/harmony/remote_slot1_map.json") == 0 ||
                 strcmp(path, "/data/harmony/remote_slot2_map.json") == 0))
        return __real_fopen(s_map_path, mode);
    if (path && (strcmp(path, "/tmp/current_activity") == 0 || strcmp(path, "/data/harmony/current_activity") == 0))
        return __real_fopen(s_act_path, mode);
    if (path && strcmp(path, "/tmp/activity_state") == 0) return __real_fopen(s_state_path, mode);
    if (path && strcmp(path, "/tmp/activity_switches") == 0) return __real_fopen(s_switches_path, mode);
    if (path && strcmp(path, "/data/harmony/config/devices.json") == 0) return __real_fopen(s_dev_path, mode);
    if (path && strncmp(path, "/data/", 6) == 0) return NULL;
    return __real_fopen(path, mode);
}

#define MAX_POSTS 64
static struct { char path[48]; char body[2048]; } s_posts[MAX_POSTS];
static int s_post_count;
static pthread_mutex_t s_post_lock = PTHREAD_MUTEX_INITIALIZER;
static int s_failures;
#define CHECK(cond, ...) do { if (!(cond)) { printf("  [FAIL] " __VA_ARGS__); printf("\n"); s_failures++; } \
                              else { printf("  [ok] " __VA_ARGS__); printf("\n"); } } while (0)

static void add_post(const char *path, const char *body) {
    pthread_mutex_lock(&s_post_lock);
    if (s_post_count < MAX_POSTS) {
        snprintf(s_posts[s_post_count].path, sizeof(s_posts[0].path), "%s", path);
        snprintf(s_posts[s_post_count].body, sizeof(s_posts[0].body), "%s", body ? body : "");
        s_post_count++;
    }
    pthread_mutex_unlock(&s_post_lock);
}

int __wrap_http_post_local(int port, const char *path, const char *body) {
    (void)port;
    add_post(path ? path : "", body);
    return 200;
}

static char s_sock_path[128];
static int s_key_fd = -1;

static void drain_key_sock(void) {
    for (;;) {
        char buf[1024];
        ssize_t r = recv(s_key_fd, buf, sizeof(buf) - 1, MSG_DONTWAIT);
        if (r <= 0) break;
        buf[r] = '\0';
        add_post("/key_sock", buf);
    }
}

static void clear_posts(void) {
    char buf[1024];
    while (s_key_fd >= 0 && recv(s_key_fd, buf, sizeof(buf), MSG_DONTWAIT) > 0) {}
    pthread_mutex_lock(&s_post_lock);
    s_post_count = 0;
    pthread_mutex_unlock(&s_post_lock);
}

static int wait_posts(int want) {
    for (int i = 0; i < 200; i++) {
        drain_key_sock();
        pthread_mutex_lock(&s_post_lock);
        int c = s_post_count;
        pthread_mutex_unlock(&s_post_lock);
        if (c >= want) return c;
        usleep(5 * 1000);
    }
    return s_post_count;
}

/* the first post to path; NULL when there is none */
static cJSON *post_json(const char *path) {
    for (int i = 0; i < s_post_count; i++)
        if (strcmp(s_posts[i].path, path) == 0) return cJSON_Parse(s_posts[i].body);
    return NULL;
}

static const char *jstr(const cJSON *o, const char *k) {
    const char *v = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(o, k));
    return v ? v : "";
}

static int jint(const cJSON *o, const char *k) {
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, k);
    return cJSON_IsNumber(v) ? v->valueint : -1;
}

static void write_file(const char *path, const char *text) {
    FILE *f = __real_fopen(path, "w");
    assert(f != NULL);
    fputs(text, f);
    fclose(f);
}

static void key_channel(int on) {
    g_rf_key_sock_path = on ? s_sock_path : "/nonexistent/hng_key.sock";
}

int main(void) {
    snprintf(s_dir, sizeof(s_dir), "/tmp/test_rf_hav.XXXXXX");
    assert(mkdtemp(s_dir) != NULL);
    snprintf(s_map_path, sizeof(s_map_path), "%s/map.json", s_dir);
    snprintf(s_act_path, sizeof(s_act_path), "%s/current_activity", s_dir);
    snprintf(s_state_path, sizeof(s_state_path), "%s/activity_state", s_dir);
    snprintf(s_switches_path, sizeof(s_switches_path), "%s/switches", s_dir);
    snprintf(s_sock_path, sizeof(s_sock_path), "%s/key.sock", s_dir);
    snprintf(s_dev_path, sizeof(s_dev_path), "%s/devices.json", s_dir);
    write_file(s_dev_path, "{\"devices\":[{\"id\":\"23\",\"name\":\"TV\",\"commands\":[\"Input\",\"Level\"]}]}");
    s_key_fd = socket(AF_UNIX, SOCK_DGRAM, 0);
    assert(s_key_fd >= 0);
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", s_sock_path);
    assert(bind(s_key_fd, (struct sockaddr *)&addr, sizeof(addr)) == 0);

    write_file(s_act_path, "100\n");
    write_file(s_state_path, "running\n");
    write_file(s_switches_path, "1\n");
    write_file(s_map_path,
               "{\"activities\":{\"100\":{"
               "\"VolumeUp\":{\"type\":\"command\",\"deviceId\":\"23\",\"command\":\"Level\",\"value\":0.25},"
               "\"screen_buttons\":[{\"label\":\"Input\",\"deviceId\":\"23\",\"command\":\"Input\",\"value\":\"HDMI 2\"}],"
               "\"favorites\":[{\"label\":\"Half\",\"deviceId\":\"23\",\"command\":\"Level\",\"value\":0.5}],"
               "\"VolumeDown\":{\"type\":\"command\",\"deviceId\":\"23\",\"command\":\"Level\",\"value\":0.1,"
               "\"longPress\":{\"type\":\"command\",\"deviceId\":\"23\",\"command\":\"Input\",\"value\":\"HDMI 1\"},"
               "\"longPressMs\":400},"
               "\"Guide\":{\"action\":\"layer_toggle\",\"on\":{\"deviceId\":\"23\",\"command\":\"Input\",\"value\":\"HDMI 1\"},"
               "\"off\":{\"deviceId\":\"23\",\"command\":\"Input\",\"value\":\"HDMI 2\"}},"
               "\"Blue\":{\"action\":\"layer_toggle\",\"on\":{\"deviceId\":\"23\",\"command\":\"Level\",\"by\":5},"
               "\"off\":{\"deviceId\":\"23\",\"command\":\"Level\",\"by\":-5}},"
               "\"numpadDevice\":\"23\","
               "\"Mute\":{\"type\":\"command\",\"deviceId\":\"DDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDD\",\"command\":\"CCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCC\","
               "\"commandId\":\"IIIIIIIIIIIIIIIIIIIIIIIIIIIIIII\",\"transport\":\"ttttttttttttttt\",\"plugin\":\"ppppppppppppppppppppppppppppppppppppppppppppppppppppppppppppppp\","
               "\"value\":\"\\\"\\\"\\\"\\\"\\\"\\\"\\\"\\\"\\\"\\\"\\\"\\\"\\\"\\\"\\\"\\\"\\\"\\\"\\\"\\\"\\\"\\\"\\\"\\\"\\\"\\\"\\\"\\\"\\\"\\\"\\\"\"}"
               "}},"
               "\"devices\":{\"23\":{\"OK\":{\"command\":\"Input\",\"value\":\"HDMI 3\"},"
               "\"Number1\":{\"command\":\"Input\",\"value\":\"HDMI 4\"},"
               "\"Red\":{\"command\":\"Level\",\"by\":-2.5}}}}");
    rf_keymap_invalidate_map(1);
    rf_keymap_invalidate_map(2);

    pthread_t th;
    g_running = true;
    assert(pthread_create(&th, NULL, dispatch_worker, NULL) == 0);

    /* 1. A screen button press of a slot 2 remote without a key channel: the HTTP fallback says
     * origin remote and slot 2 (it said neither, so a Home Assistant command went as api) */
    key_channel(0);
    clear_posts();
    s_now_ms = 5000;
    enqueue_remote_screen_button(2, "100", 0, 0, "press");
    wait_posts(1);
    cJSON *b = post_json("/api/ir-send");
    CHECK(b && strcmp(jstr(b, "origin"), "remote") == 0 && jint(b, "slot") == 2,
          "screen button fallback body: origin remote, slot 2 (%s)", s_post_count ? s_posts[0].body : "nothing");
    cJSON_Delete(b);
    enqueue_remote_screen_button(2, "100", 0, 0, "release");
    wait_posts(2);

    /* 2. A hard key with a fixed value: the key channel event carries it on the press and on
     * every hold (from the held key), the release has none to need */
    key_channel(1);
    clear_posts();
    s_now_ms = 6000;
    dispatch_remote_button(2, "VolumeUp", "press", NULL);
    s_now_ms = 6300;
    dispatch_remote_button(2, "VolumeUp", "hold", NULL);
    wait_posts(2);
    cJSON *k1 = s_post_count > 0 ? cJSON_Parse(s_posts[0].body) : NULL;
    cJSON *k2 = s_post_count > 1 ? cJSON_Parse(s_posts[1].body) : NULL;
    const cJSON *v1 = cJSON_GetObjectItemCaseSensitive(k1, "value");
    const cJSON *v2 = cJSON_GetObjectItemCaseSensitive(k2, "value");
    CHECK(cJSON_IsNumber(v1) && v1->valuedouble == 0.25 && jint(k1, "slot") == 2,
          "key channel press: value 0.25, slot 2 (%s)", s_post_count > 0 ? s_posts[0].body : "nothing");
    CHECK(cJSON_IsNumber(v2) && v2->valuedouble == 0.25,
          "key channel hold: the held key keeps the value (%s)", s_post_count > 1 ? s_posts[1].body : "nothing");
    cJSON_Delete(k1);
    cJSON_Delete(k2);
    dispatch_remote_button(2, "VolumeUp", "release", NULL);

    /* 3. The long press stage's own value, not the short one's */
    clear_posts();
    s_now_ms = 7000;
    dispatch_remote_button(1, "VolumeDown", "press", NULL);
    s_now_ms = 7410;
    rf_keymap_tick_disambig();
    wait_posts(1);
    cJSON *k3 = s_post_count > 0 ? cJSON_Parse(s_posts[0].body) : NULL;
    CHECK(strcmp(jstr(k3, "command"), "Input") == 0 && strcmp(jstr(k3, "value"), "HDMI 1") == 0,
          "long press: the longPress binding's value (%s)", s_post_count > 0 ? s_posts[0].body : "nothing");
    cJSON_Delete(k3);
    dispatch_remote_button(1, "VolumeDown", "release", NULL);

    /* 4. A screen button and a device page key on the key channel carry their values */
    clear_posts();
    s_now_ms = 8000;
    enqueue_remote_screen_button(1, "100", 0, 0, "tap");
    wait_posts(1);
    cJSON *k4 = s_post_count > 0 ? cJSON_Parse(s_posts[0].body) : NULL;
    CHECK(strcmp(jstr(k4, "value"), "HDMI 2") == 0, "screen button tap: value HDMI 2 (%s)",
          s_post_count > 0 ? s_posts[0].body : "nothing");
    cJSON_Delete(k4);
    clear_posts();
    s_now_ms = 9000;
    dispatch_remote_button(1, "OK", "press", "23");
    wait_posts(1);
    cJSON *k5 = s_post_count > 0 ? cJSON_Parse(s_posts[0].body) : NULL;
    CHECK(strcmp(jstr(k5, "command"), "Input") == 0 && strcmp(jstr(k5, "value"), "HDMI 3") == 0,
          "device page key: the map's value (%s)", s_post_count > 0 ? s_posts[0].body : "nothing");
    cJSON_Delete(k5);
    dispatch_remote_button(1, "OK", "release", "23");

    /* 5. Without a key channel the HTTP fallback carries the value: a hard key, a favourite (a
     * device command queued with its value) */
    key_channel(0);
    clear_posts();
    s_now_ms = 10000;
    dispatch_remote_button(2, "VolumeUp", "press", NULL);
    cJSON *b5 = post_json("/api/ir-send");
    const cJSON *v5 = cJSON_GetObjectItemCaseSensitive(b5, "value");
    CHECK(cJSON_IsNumber(v5) && v5->valuedouble == 0.25 && jint(b5, "slot") == 2,
          "hard key fallback body: value 0.25, slot 2 (%s)", s_post_count ? s_posts[0].body : "nothing");
    cJSON_Delete(b5);
    dispatch_remote_button(2, "VolumeUp", "release", NULL);
    clear_posts();
    enqueue_remote_device_cmd_slot(2, "23", "Level", NULL, NULL, NULL, "0.5");
    wait_posts(1);
    cJSON *b6 = post_json("/api/ir-send");
    const cJSON *v6 = cJSON_GetObjectItemCaseSensitive(b6, "value");
    CHECK(cJSON_IsNumber(v6) && v6->valuedouble == 0.5 && jint(b6, "slot") == 2,
          "favourite fallback body: value 0.5, slot 2 (%s)", s_post_count ? s_posts[0].body : "nothing");
    cJSON_Delete(b6);

    /* 6. A layer toggle sends its on command with that command's value */
    key_channel(1);
    clear_posts();
    s_now_ms = 20000;
    dispatch_remote_button(1, "Guide", "press", NULL);
    wait_posts(1);
    cJSON *k7 = s_post_count > 0 ? cJSON_Parse(s_posts[0].body) : NULL;
    CHECK(strcmp(jstr(k7, "command"), "Input") == 0 && strcmp(jstr(k7, "value"), "HDMI 1") == 0,
          "layer toggle on: its command's value (%s)", s_post_count > 0 ? s_posts[0].body : "nothing");
    cJSON_Delete(k7);
    dispatch_remote_button(1, "Guide", "release", NULL);

    /* ... or with its by, as it turns the layer off and on again */
    for (int i = 0; i < 2; i++) {
        clear_posts();
        s_now_ms = 20300 + i * 300;
        dispatch_remote_button(1, "Blue", "press", NULL);
        wait_posts(1);
        cJSON *kl = s_post_count > 0 ? cJSON_Parse(s_posts[0].body) : NULL;
        CHECK(strcmp(jstr(kl, "command"), "Level") == 0 && !cJSON_GetObjectItemCaseSensitive(kl, "value") &&
              cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(kl, "by")) == (i ? 5 : -5),
              "layer toggle %s: its command's by (%s)", i ? "on" : "off", s_post_count > 0 ? s_posts[0].body : "nothing");
        cJSON_Delete(kl);
        dispatch_remote_button(1, "Blue", "release", NULL);
    }

    /* 7. A number key of the activity's number pad device sends that device page's value */
    clear_posts();
    s_now_ms = 21000;
    dispatch_remote_button(1, "Number1", "press", NULL);
    wait_posts(1);
    cJSON *k8 = s_post_count > 0 ? cJSON_Parse(s_posts[0].body) : NULL;
    CHECK(strcmp(jstr(k8, "deviceId"), "23") == 0 && strcmp(jstr(k8, "value"), "HDMI 4") == 0,
          "number pad key: the number pad device's value (%s)", s_post_count > 0 ? s_posts[0].body : "nothing");
    cJSON_Delete(k8);
    dispatch_remote_button(1, "Number1", "release", NULL);

    /* 8. A held screen button keeps its value on every hold */
    clear_posts();
    s_now_ms = 22000;
    enqueue_remote_screen_button(1, "100", 0, 0, "press");
    s_now_ms = 22300;
    enqueue_remote_screen_button(1, "100", 0, 0, "hold");
    wait_posts(2);
    cJSON *k9 = s_post_count > 1 ? cJSON_Parse(s_posts[1].body) : NULL;
    CHECK(strcmp(jstr(k9, "action"), "hold") == 0 && strcmp(jstr(k9, "value"), "HDMI 2") == 0,
          "screen button hold: the press's value (%s)", s_post_count > 1 ? s_posts[1].body : "nothing");
    cJSON_Delete(k9);
    enqueue_remote_screen_button(1, "100", 0, 0, "release");
    wait_posts(3);

    /* 9. An event longer than the key channel takes goes over HTTP whole, never cut on the key
     * channel. Built with HUB_KEY_MAX_DGRAM 400 (512 in the Hub): long names and a value of 31
     * quotes, 64 bytes as JSON, make 440 */
    clear_posts();
    s_now_ms = 23000;
    dispatch_remote_button(1, "Mute", "press", NULL);
    wait_posts(1);
    int on_sock = 0;
    for (int i = 0; i < s_post_count; i++) on_sock += strcmp(s_posts[i].path, "/key_sock") == 0;
    cJSON *b10 = post_json("/api/ir-send");
    CHECK(!on_sock && b10 && strlen(jstr(b10, "value")) == 31,
          "a long key event goes over HTTP with its value (%d on the key channel, %s)", on_sock,
          s_post_count ? s_posts[0].body : "nothing");
    cJSON_Delete(b10);
    dispatch_remote_button(1, "Mute", "release", NULL);
    wait_posts(2);
    on_sock = 0;
    for (int i = 0; i < s_post_count; i++) on_sock += strcmp(s_posts[i].path, "/key_sock") == 0;
    CHECK(!on_sock && s_post_count >= 2, "the long key's release goes over HTTP too (%d posts, %d on the key channel)",
          s_post_count, on_sock);

    /* 10. "by" instead of a value: on the press, every hold and the release, which end the held key
     * of that "by" (ha_command.c), and in the HTTP fallback */
    clear_posts();
    s_now_ms = 24000;
    dispatch_remote_button(1, "Red", "press", "23");
    s_now_ms = 24300;
    dispatch_remote_button(1, "Red", "hold", "23");
    wait_posts(2);
    dispatch_remote_button(1, "Red", "release", "23");
    wait_posts(3);
    for (int i = 0; i < 3; i++) {
        cJSON *k = s_post_count > i ? cJSON_Parse(s_posts[i].body) : NULL;
        CHECK(cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(k, "by")) == -2.5 &&
              !cJSON_GetObjectItemCaseSensitive(k, "value"), "key channel, event %d: by -2.5, no value (%s)", i,
              s_post_count > i ? s_posts[i].body : "nothing");
        cJSON_Delete(k);
    }
    key_channel(0);
    clear_posts();
    s_now_ms = 25000;
    dispatch_remote_button(1, "Red", "press", "23");
    cJSON *b11 = post_json("/api/ir-send");
    CHECK(cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(b11, "by")) == -2.5 &&
          !cJSON_GetObjectItemCaseSensitive(b11, "value") && strcmp(jstr(b11, "action"), "press") == 0,
          "hard key fallback body: by -2.5 (%s)", s_post_count ? s_posts[0].body : "nothing");
    cJSON_Delete(b11);
    dispatch_remote_button(1, "Red", "release", "23");
    clear_posts();
    enqueue_remote_device_cmd_slot(1, "23", "Level", NULL, NULL, NULL, "{\"by\":5}");
    wait_posts(1);
    cJSON *b12 = post_json("/api/ir-send");
    CHECK(cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(b12, "by")) == 5 && jint(b12, "slot") == 1,
          "favourite fallback body: by 5 (%s)", s_post_count ? s_posts[0].body : "nothing");
    cJSON_Delete(b12);

    g_running = false;
    enqueue_remote_button(1, "", "release", NULL);
    pthread_join(th, NULL);
    if (s_failures) {
        printf("[-] test_rf_ha_values: %d failure(s)\n", s_failures);
        return 1;
    }
    printf("[+] test_rf_ha_values: slot, origin and values reach hub_daemon\n");
    return 0;
}
