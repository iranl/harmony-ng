/*
 * test_rf_api_keys.c - hub_rf's internal routes of the activity keys and favorites
 * (POST /api/rf/key-run, /api/rf/key-list, /api/rf/favorite-list; docs/API.md 4.12, 4.13) on
 * hub_rf's real API server (rf_api.c) with the real lookup (rf_keymap.c, rf_state.c), on a test
 * port. Each request is sent as hub_daemon's hub_rf_call() sends it: the header, then the body
 * in a second send(). Checks the answer's status, Content-Length and fields: a device command
 * with commandId, transport, plugin and value, the other kinds, a favorite, each refusal, both
 * lists. The map and the current activity are private files (fopen() wrapped).
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>

#include "rf_state.h"
#include "rf_api.h"
#include "rf_keymap.h"
#include "rf_sync.h"
#include "rf_plugin_stubs.h"

/* the parts of hub_rf these three files call that this test does not need */
uint8_t g_tx_seq = 0;
bool is_ota_busy(void) { return false; }
void *config_push_worker(void *arg) { (void)arg; return NULL; }
int rf_ha_bridge_set(int connected) { (void)connected; return 0; }
int rf_ha_states_set(const cJSON *devices, const cJSON *all) { (void)devices; (void)all; return 0; }
void rf_ha_icons_changed(void) {}
void *rf_ota_sender_worker(void *arg) { (void)arg; return NULL; }
void record_config_diff(int slot, const char *old_json_str, cJSON *norm) { (void)slot; (void)old_json_str; (void)norm; }
void rf_config_version_bump(void) {}
void rf_pending_settings_sent(uint8_t slot) { (void)slot; }
void rf_pending_settle(void) {}
int rf_pending_changes_json(char *out, size_t len, int *omitted) { (void)out; (void)len; (void)omitted; return 0; }
void rf_notify_update_available(uint8_t target_slot) { (void)target_slot; }
int rf_push_custom_icon(int target_slot, const char *type_str, const char *id_str) {
    (void)target_slot; (void)type_str; (void)id_str;
    return 0;
}
int rf_send_frame(rf_frame_t *frame) { (void)frame; return 0; }
int rf_send_frame_acked(rf_frame_t *frame, int timeout_ms) { (void)frame; (void)timeout_ms; return 0; }
void rf_send_hub_activity_sync(const char *act_id) { (void)act_id; }
int rf_send_settings_push_slot_ex(uint8_t slot, int bright, int timeout, int touch, int gyro, int nav_key, int nav_mode,
                                  int confirm_act, int touch_sens, int remote_mode, int btn_backlight, int night_start,
                                  int night_end, int usbeth, int no_screen, int cap_buttons, int power_debug,
                                  int language, int theme, int layout, int physical_nav, int font_size,
                                  int numpad_enabled) {
    (void)slot; (void)bright; (void)timeout; (void)touch; (void)gyro; (void)nav_key; (void)nav_mode;
    (void)confirm_act; (void)touch_sens; (void)remote_mode; (void)btn_backlight; (void)night_start;
    (void)night_end; (void)usbeth; (void)no_screen; (void)cap_buttons; (void)power_debug; (void)language;
    (void)theme; (void)layout; (void)physical_nav; (void)font_size; (void)numpad_enabled;
    return 0;
}
void rf_sync_cache_invalidate(void) {}
int rf_wake_remote(uint8_t slot, int attempts) { (void)slot; (void)attempts; return 0; }
int rf_write_cmd(const uint8_t *cmd, size_t len) { (void)cmd; (void)len; return 0; }
void start_pairing_mode(int slot) { (void)slot; }
void stop_pairing_mode(void) {}
void unpair_device(int slot) { (void)slot; }

static char s_dir[64];
static char s_map_path[128];
static char s_act_path[128];
static char s_sock_path[128];

FILE *__real_fopen(const char *path, const char *mode);
FILE *__wrap_fopen(const char *path, const char *mode) {
    if (path && strcmp(path, "/data/harmony/remote_slot1_map.json") == 0) return __real_fopen(s_map_path, mode);
    if (path && (strcmp(path, "/tmp/current_activity") == 0 ||
                 strcmp(path, "/data/harmony/current_activity") == 0)) return __real_fopen(s_act_path, mode);
    if (path && (strncmp(path, "/data/", 6) == 0 || strncmp(path, "/tmp/activity_", 14) == 0)) return NULL;
    return __real_fopen(path, mode);
}

/* hub_rf asks hub_daemon for nothing during an API key (rf_keymap.h): rf_keymap.c's requests
 * are counted (-Wl,--wrap=http_post_local) */
static int s_posts;
int __wrap_http_post_local(int port, const char *path, const char *body) {
    (void)port; (void)path; (void)body;
    s_posts++;
    return 200;
}

static void write_file(const char *path, const char *text) {
    FILE *f = __real_fopen(path, "w");
    if (!f) { perror(path); exit(1); }
    fputs(text, f);
    fclose(f);
}

static int failures;

static void expect(int ok, const char *what, const char *detail) {
    printf("[%s] %s%s%s\n", ok ? "+" : "-", what, ok ? "" : ": ", ok ? "" : detail);
    if (!ok) failures++;
}

/* POST path with body as hub_rf_call() sends it; *status the HTTP status, returns the parsed body */
static cJSON *post(const char *path, const char *body, int *status, char *raw, size_t raw_len) {
    *status = -1;
    raw[0] = '\0';
    int s = -1;
    for (int i = 0; i < 50 && s < 0; i++) {
        s = socket(AF_INET, SOCK_STREAM, 0);
        struct sockaddr_in sin = { .sin_family = AF_INET, .sin_port = htons(RF_API_PORT) };
        sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (connect(s, (struct sockaddr *)&sin, sizeof(sin)) != 0) {
            close(s);
            s = -1;
            usleep(100000);
        }
    }
    if (s < 0) return NULL;
    char hdr[256];
    int blen = body ? (int)strlen(body) : 0;
    int n = snprintf(hdr, sizeof(hdr), "POST %s HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nContent-Type: application/json\r\n"
                     "Content-Length: %d\r\nConnection: close\r\n\r\n", path, RF_API_PORT, blen);
    if (send(s, hdr, (size_t)n, MSG_NOSIGNAL) != n) { close(s); return NULL; }
    usleep(20000); /* the body comes in a later segment */
    if (blen && send(s, body, (size_t)blen, MSG_NOSIGNAL) != blen) { close(s); return NULL; }
    size_t got = 0;
    for (;;) {
        ssize_t r = recv(s, raw + got, raw_len - 1 - got, 0);
        if (r <= 0) break;
        got += (size_t)r;
        if (got >= raw_len - 1) break;
    }
    close(s);
    raw[got] = '\0';
    if (sscanf(raw, "HTTP/%*s %d", status) != 1) return NULL;
    const char *b = strstr(raw, "\r\n\r\n");
    if (!b) return NULL;
    const char *cl = strcasestr(raw, "Content-Length:");
    if (*status == 200 && (!cl || (size_t)atoi(cl + 15) != strlen(b + 4))) {
        printf("    (Content-Length does not match the body)\n");
        return NULL;
    }
    return cJSON_Parse(b + 4);
}

static const char *str(const cJSON *o, const char *k) {
    const cJSON *j = cJSON_GetObjectItemCaseSensitive(o, k);
    return cJSON_IsString(j) ? j->valuestring : "";
}

static int is_ok(const cJSON *o) { return cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(o, "ok")); }

static void refusal(const char *what, const char *path, const char *body, const char *reason) {
    int st;
    char raw[4096];
    cJSON *o = post(path, body, &st, raw, sizeof(raw));
    expect(st == 200 && o && !is_ok(o) && strcmp(str(o, "reason"), reason) == 0, what, raw);
    cJSON_Delete(o);
}

#define BTN(dev, cmd) "{\"action\":\"device_cmd\",\"deviceId\":\"" dev "\",\"command\":\"" cmd "\"}"

/* A daemon that answers two requests with BIG_BODY bytes */
#define BIG_BODY 12000
#define BIG_PORT (RF_API_PORT + 4)
static int big_listen(void) {
    int fd = socket(AF_INET, SOCK_STREAM, 0), one = 1;
    struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(BIG_PORT) };
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    return bind(fd, (struct sockaddr *)&a, sizeof(a)) == 0 && listen(fd, 2) == 0 ? fd : -1;
}
static void *big_server(void *arg) {
    static char body[BIG_BODY + 1];
    memset(body, ' ', BIG_BODY);
    body[0] = '[';
    body[BIG_BODY - 1] = ']';
    for (int i = 0; i < 2; i++) {
        int c = accept(*(int *)arg, NULL, NULL);
        char req[512];
        while (read(c, req, sizeof(req)) > 0) {}
        dprintf(c, "HTTP/1.1 200 OK\r\nConnection: close\r\n\r\n%s", body);
        close(c);
    }
    return NULL;
}

int main(void) {
    printf("[*] test_rf_api_keys (hub_rf API on port %d)\n", RF_API_PORT);
    snprintf(s_dir, sizeof(s_dir), "/tmp/hng_rf_api_keys.XXXXXX");
    if (!mkdtemp(s_dir)) { perror("mkdtemp"); return 1; }
    snprintf(s_map_path, sizeof(s_map_path), "%s/map1.json", s_dir);
    snprintf(s_act_path, sizeof(s_act_path), "%s/current_activity", s_dir);
    snprintf(s_sock_path, sizeof(s_sock_path), "%s/no_key_channel.sock", s_dir);
    g_rf_key_sock_path = s_sock_path;
    write_file(s_act_path, "10\n");
    write_file(s_map_path,
        "{\"activities\":{"
        "\"10\":{\"VolumeUp\":{\"deviceId\":\"1\",\"command\":\"VolUp\",\"commandId\":\"c1\",\"transport\":\"ip\","
                              "\"plugin\":\"p1\",\"value\":5},"
                "\"VolumeDown\":{\"deviceId\":\"1\",\"command\":\"Level\",\"by\":-5},"
                "\"Red\":{\"action\":\"activity_start\",\"activityId\":\"20\"},"
                "\"Yellow\":{\"action\":\"sleep_timer\",\"minutes\":30},"
                "\"ZoomToTheWidestPictureModeOfTheScreenNow\":" BTN("1", "Zoom") ","
                "\"favoritesEnabled\":true,"
                "\"favorites\":[{\"label\":\"BBC One\",\"icon\":\"bbc.png\",\"deviceId\":\"7\",\"command\":\"Ch101\"}]},"
        "\"20\":{\"favorites\":[{\"label\":\"Arte\",\"deviceId\":\"8\",\"command\":\"Ch7\"}]}"
        "}}");

    pthread_t th;
    if (pthread_create(&th, NULL, api_server_worker, NULL) != 0) { perror("pthread_create"); return 1; }
    pthread_detach(th);

    int st;
    char raw[8192];
    cJSON *o = post("/api/rf/key-run", "{\"slot\":1,\"button\":\"VolumeUp\",\"action\":\"tap\"}", &st, raw, sizeof(raw));
    const cJSON *v = o ? cJSON_GetObjectItemCaseSensitive(o, "value") : NULL;
    expect(st == 200 && o && is_ok(o) && strcmp(str(o, "kind"), "command") == 0 && strcmp(str(o, "deviceId"), "1") == 0 &&
           strcmp(str(o, "command"), "VolUp") == 0 && strcmp(str(o, "commandId"), "c1") == 0 &&
           strcmp(str(o, "transport"), "ip") == 0 && strcmp(str(o, "plugin"), "p1") == 0 && cJSON_IsNumber(v) &&
           v->valueint == 5 && s_posts == 0,
           "key-run: the command with commandId, transport, plugin and value, nothing sent", raw);
    cJSON_Delete(o);

    o = post("/api/rf/key-run", "{\"slot\":1,\"button\":\"VolumeDown\"}", &st, raw, sizeof(raw));
    expect(st == 200 && o && is_ok(o) && strcmp(str(o, "command"), "Level") == 0 &&
           cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(o, "by")) == -5 &&
           !cJSON_GetObjectItemCaseSensitive(o, "value"),
           "key-run: a slider's by, no value", raw);
    cJSON_Delete(o);

    o = post("/api/rf/key-run", "{\"slot\":1,\"button\":\"Red\"}", &st, raw, sizeof(raw));
    expect(st == 200 && o && is_ok(o) && strcmp(str(o, "kind"), "activity_start") == 0 &&
           strcmp(str(o, "activity"), "20") == 0 && s_posts == 0,
           "key-run without an action (a tap): activity_start and its activity, nothing asked", raw);
    cJSON_Delete(o);
    o = post("/api/rf/key-run", "{\"slot\":1,\"button\":\"Yellow\"}", &st, raw, sizeof(raw));
    const cJSON *m = o ? cJSON_GetObjectItemCaseSensitive(o, "minutes") : NULL;
    expect(st == 200 && o && strcmp(str(o, "kind"), "sleep_timer") == 0 && cJSON_IsNumber(m) && m->valueint == 30,
           "key-run: sleep_timer and its minutes", raw);
    cJSON_Delete(o);
    o = post("/api/rf/key-run", "{\"slot\":1,\"label\":\"bbc one\"}", &st, raw, sizeof(raw));
    expect(st == 200 && o && is_ok(o) && strcmp(str(o, "deviceId"), "7") == 0 && strcmp(str(o, "command"), "Ch101") == 0,
           "key-run with a label: the favorite", raw);
    cJSON_Delete(o);

    /* a 40-byte key name, press then release: the release finds the press under its whole name */
    o = post("/api/rf/key-run", "{\"slot\":1,\"button\":\"ZoomToTheWidestPictureModeOfTheScreenNow\",\"action\":\"press\"}", &st, raw,
             sizeof(raw));
    expect(st == 200 && o && is_ok(o) && strcmp(str(o, "command"), "Zoom") == 0, "key-run: a 40-byte key name's press", raw);
    cJSON_Delete(o);
    o = post("/api/rf/key-run", "{\"slot\":1,\"button\":\"ZoomToTheWidestPictureModeOfTheScreenNow\",\"action\":\"release\"}", &st, raw,
             sizeof(raw));
    expect(st == 200 && o && is_ok(o) && strcmp(str(o, "kind"), "command") == 0 && strcmp(str(o, "command"), "Zoom") == 0,
           "and its release: the command (held under the whole name)", raw);
    cJSON_Delete(o);

    refusal("key-run of an unbound key: unbound", "/api/rf/key-run", "{\"slot\":1,\"button\":\"ChannelUp\"}", "unbound");
    refusal("key-run of slot 2 (no map): no_map", "/api/rf/key-run", "{\"slot\":2,\"button\":\"VolumeUp\"}", "no_map");
    /* a slot outside 1 to 6 is refused by hub_rf's check of every /api/rf/ route's slot, before
       the route (hub_daemon checks the slot before it asks) */
    const char *bad_slots[] = { "{\"slot\":0,\"button\":\"VolumeUp\"}", "{\"slot\":7,\"button\":\"VolumeUp\"}",
                                "{\"slot\":\"1\",\"button\":\"VolumeUp\"}", "{\"slot\":1.5,\"button\":\"VolumeUp\"}" };
    for (int i = 0; i < 4; i++) {
        o = post("/api/rf/key-run", bad_slots[i], &st, raw, sizeof(raw));
        expect(st == 400 && o && !is_ok(o) && s_posts == 0, bad_slots[i], raw);
        cJSON_Delete(o);
    }
    refusal("key-run with no body: invalid_slot", "/api/rf/key-run", NULL, "invalid_slot");
    refusal("key-run with no button: bad_request", "/api/rf/key-run", "{\"slot\":1}", "bad_request");
    refusal("key-run with an action long: bad_request", "/api/rf/key-run",
            "{\"slot\":1,\"button\":\"VolumeUp\",\"action\":\"long\"}", "bad_request");
    refusal("key-run of an unknown label: unknown_favorite", "/api/rf/key-run", "{\"slot\":1,\"label\":\"Arte\"}",
            "unknown_favorite");

    o = post("/api/rf/key-list", "{\"slot\":1}", &st, raw, sizeof(raw));
    cJSON *keys = o ? cJSON_GetObjectItemCaseSensitive(o, "keys") : NULL;
    expect(st == 200 && o && is_ok(o) && strcmp(str(o, "activity"), "10") == 0 &&
           cJSON_IsNull(cJSON_GetObjectItemCaseSensitive(o, "layer")) && cJSON_GetArraySize(keys) == 6 &&
           strcmp(cJSON_GetArrayItem(keys, 0)->valuestring, "PowerOffActivity") == 0 &&
           strcmp(cJSON_GetArrayItem(keys, 5)->valuestring, "ZoomToTheWidestPictureModeOfTheScreenNow") == 0,
           "key-list: activity, layer null, the 6 keys sorted (PowerOffActivity, Red, VolumeDown, VolumeUp, Yellow, Zoom...)", raw);
    cJSON_Delete(o);
    o = post("/api/rf/key-list", "{\"slot\":1,\"detail\":true}", &st, raw, sizeof(raw));
    cJSON *bnd = o ? cJSON_GetObjectItemCaseSensitive(o, "bindings") : NULL;
    cJSON *bv = cJSON_GetObjectItemCaseSensitive(bnd, "VolumeUp");
    v = cJSON_GetObjectItemCaseSensitive(bv, "value");
    expect(st == 200 && o && is_ok(o) && cJSON_GetArraySize(bnd) == 6 && strcmp(str(bv, "kind"), "command") == 0 &&
           strcmp(str(bv, "deviceId"), "1") == 0 && strcmp(str(bv, "commandId"), "c1") == 0 && cJSON_IsNumber(v) &&
           cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(bnd, "VolumeDown"), "by")) == -5 &&
           strcmp(str(cJSON_GetObjectItemCaseSensitive(bnd, "Red"), "activity"), "20") == 0 &&
           strcmp(str(cJSON_GetObjectItemCaseSensitive(bnd, "PowerOffActivity"), "kind"), "activity_stop") == 0 &&
           s_posts == 0,
           "key-list with detail: a binding for each of the 6 keys, as key-run answers them", raw);
    cJSON_Delete(o);
    o = post("/api/rf/key-list", "{\"slot\":1,\"activity\":\"20\",\"detail\":true}", &st, raw, sizeof(raw));
    keys = o ? cJSON_GetObjectItemCaseSensitive(o, "keys") : NULL;
    bnd = o ? cJSON_GetObjectItemCaseSensitive(o, "bindings") : NULL;
    expect(st == 200 && o && is_ok(o) && strcmp(str(o, "activity"), "20") == 0 && cJSON_GetArraySize(keys) == 1 &&
           strcmp(cJSON_GetArrayItem(keys, 0)->valuestring, "PowerOffActivity") == 0 && cJSON_GetArraySize(bnd) == 1,
           "key-list of activity 20 (not running): its keys (Off only)", raw);
    cJSON_Delete(o);
    o = post("/api/rf/key-list", "{\"slot\":9}", &st, raw, sizeof(raw));
    expect(st == 400, "key-list of slot 9: 400", raw);
    cJSON_Delete(o);
    refusal("key-list of slot 3 (no map): no_map", "/api/rf/key-list", "{\"slot\":3}", "no_map");

    o = post("/api/rf/favorite-list", "{\"slot\":1}", &st, raw, sizeof(raw));
    cJSON *favs = o ? cJSON_GetObjectItemCaseSensitive(o, "favorites") : NULL;
    expect(st == 200 && o && is_ok(o) && cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(o, "enabled")) &&
           cJSON_GetArraySize(favs) == 1 && strcmp(str(cJSON_GetArrayItem(favs, 0), "icon"), "bbc.png") == 0,
           "favorite-list of the running activity", raw);
    cJSON_Delete(o);
    o = post("/api/rf/favorite-list", "{\"slot\":1,\"activity\":\"20\"}", &st, raw, sizeof(raw));
    favs = o ? cJSON_GetObjectItemCaseSensitive(o, "favorites") : NULL;
    expect(st == 200 && o && strcmp(str(o, "activity"), "20") == 0 && cJSON_GetArraySize(favs) == 1 &&
           strcmp(str(cJSON_GetArrayItem(favs, 0), "label"), "Arte") == 0,
           "favorite-list of activity 20", raw);
    cJSON_Delete(o);
    write_file(s_act_path, "-1\n");
    refusal("favorite-list with nothing running: no_activity", "/api/rf/favorite-list", "{\"slot\":1}", "no_activity");

    /* hub_rf's own requests to the daemon: an answer larger than its usual buffer comes whole to a
     * caller with room for it (the fixes of Help), and cut to a caller without */
    pthread_t big;
    int lfd = big_listen();
    if (lfd < 0 || pthread_create(&big, NULL, big_server, &lfd) != 0) { perror("big_server"); return 1; }
    static char whole[BIG_BODY + 100];
    char small[64];
    st = http_request_local(BIG_PORT, "GET", "/big", NULL, whole, sizeof(whole), 2000);
    expect(st == 200 && strlen(whole) == BIG_BODY && whole[0] == '[' && whole[BIG_BODY - 1] == ']',
           "a large answer of the daemon, whole", "");
    st = http_request_local(BIG_PORT, "GET", "/big", NULL, small, sizeof(small), 2000);
    expect(st == 200 && strlen(small) == sizeof(small) - 1, "and cut to a small buffer", small);
    pthread_join(big, NULL);
    close(lfd);

    unlink(s_map_path);
    unlink(s_act_path);
    rmdir(s_dir);
    if (failures) {
        printf("[-] test_rf_api_keys: %d check(s) failed\n", failures);
        return 1;
    }
    printf("[+] test_rf_api_keys passed\n");
    return 0;
}
