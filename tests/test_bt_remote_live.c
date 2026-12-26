/* hub_btstack's BLE remote (bt_remote.c, the real one, against the fake BTstack): a key mapped to
 * a device command that is not Bluetooth goes to hub_daemon as POST /api/ir-send with
 * "live": true, for the press and the release. A person's press that arrives late is dropped by
 * hub_daemon instead of sent late, as a key from the RF remote (API.md 3.9); without the field it
 * waited in the send queue of an HTTP or TCP device and went out seconds later.
 *
 * A Bluetooth device's key goes out from here only while its host is the current target and
 * connected; it was sent to the host used last, or dropped with the link down. Its code decides
 * what is sent, as in hub_daemon (#680).
 *
 * hub_daemon is a listener on 127.0.0.1:DAEMON_PORT here that keeps every request body. */
#define TEST_DIR "/tmp/hng_bt_remote_live_test"
#define DAEMON_PORT 9689
#define ACTIVITY_TARGET_FILE TEST_DIR "/activity_target"
#define ACTIVITY_NOW_FILE TEST_DIR "/current_activity"
#define BT_FAKE_WITH_REMOTE
#include "bt_fake_btstack.h"

#include "../payload/source/hub_btstack/bt_state.c"
#include "../payload/source/hub_btstack/bt_paths.c"
#include "../payload/source/hub_btstack/bt_instance.c"
#include "../payload/source/bt_adapters.c"
#include "../payload/source/hub_btstack/bt_hid.c"
#if __has_include("../payload/source/hub_btstack/bt_hid_queue.c")
#include "../payload/source/hub_btstack/bt_hid_queue.c"
#endif
#include "../payload/source/hub_btstack/bt_cmd.c"
#include "../payload/source/hub_btstack/bt_reply.c"
#include "../payload/source/hub_btstack/bt_pairing.c"
/* the GATT client part of bt_remote.c, which this test does not run: just enough to build it */
#define HCI_EVENT_PACKET 0x04
#define GATT_EVENT_NOTIFICATION 0xA7
#define HCI_EVENT_GATTSERVICE_META 0xEC
#define GATTSERVICE_SUBEVENT_HID_SERVICE_CONNECTED 0x01
#define GATTSERVICE_SUBEVENT_HID_SERVICE_DISCONNECTED 0x02
#define GATTSERVICE_SUBEVENT_HID_REPORT 0x03
static uint8_t hci_event_packet_get_type(const uint8_t *p) { return p[0]; }
static uint16_t gatt_event_notification_get_value_length(const uint8_t *p) { (void)p; return 0; }
static const uint8_t *gatt_event_notification_get_value(const uint8_t *p) { return p; }
static uint8_t hci_event_gattservice_meta_get_subevent_code(const uint8_t *p) { (void)p; return 0; }
static uint8_t gattservice_subevent_hid_service_connected_get_status(const uint8_t *p) { (void)p; return 0; }
static const uint8_t *gattservice_subevent_hid_report_get_report(const uint8_t *p) { return p; }
static uint16_t gattservice_subevent_hid_report_get_report_len(const uint8_t *p) { (void)p; return 0; }
/* bt_listen.c is not part of this test: a remote that becomes ready tells it */
void bt_listen_remote_ready(void) {}
#include "../payload/source/hub_btstack/bt_remote.c"

#include <pthread.h>

static int s_fail;
#define CHECK(cond, ...) do { if (!(cond)) { printf("[-] FAIL: " __VA_ARGS__); printf("\n"); s_fail = 1; } else { printf("  ok  " __VA_ARGS__); printf("\n"); } } while (0)

#define MAX_REQ 16
static char s_req[MAX_REQ][1024];
static int s_req_count;
static pthread_mutex_t s_req_lock = PTHREAD_MUTEX_INITIALIZER;
static int s_listen_fd = -1;

static void *listener(void *arg) {
    (void)arg;
    for (;;) {
        int c = accept(s_listen_fd, NULL, NULL);
        if (c < 0) return NULL;
        char buf[1024];
        size_t got = 0;
        ssize_t n;
        while (got < sizeof(buf) - 1 && (n = read(c, buf + got, sizeof(buf) - 1 - got)) > 0) got += (size_t)n;
        buf[got] = '\0';
        close(c);
        pthread_mutex_lock(&s_req_lock);
        if (s_req_count < MAX_REQ) snprintf(s_req[s_req_count++], sizeof(s_req[0]), "%s", buf);
        pthread_mutex_unlock(&s_req_lock);
    }
}

/* The body of the n-th POST to path, or NULL */
static const char *find_body(const char *path, int nth) {
    const char *found = NULL;
    pthread_mutex_lock(&s_req_lock);
    for (int i = 0; i < s_req_count; i++) {
        char line[96];
        snprintf(line, sizeof(line), "POST %s HTTP", path);
        if (strncmp(s_req[i], line, strlen(line)) != 0) continue;
        if (nth-- > 0) continue;
        const char *b = strstr(s_req[i], "\r\n\r\n");
        found = b ? b + 4 : NULL;
        break;
    }
    pthread_mutex_unlock(&s_req_lock);
    return found;
}

/* Forgets the requests so far, once the posts still under way have arrived (each runs on its own
 * thread): a late one counted as the next press's */
static void reset_requests(void) {
    for (int quiet = 0, last = -1; quiet < 30; quiet++) {
        pthread_mutex_lock(&s_req_lock);
        if (s_req_count != last) quiet = 0;
        last = s_req_count;
        pthread_mutex_unlock(&s_req_lock);
        usleep(10000);
    }
    pthread_mutex_lock(&s_req_lock);
    s_req_count = 0;
    pthread_mutex_unlock(&s_req_lock);
}

/* The first POST to path, waited for up to 5 s */
static const char *wait_body(const char *path) {
    const char *b = NULL;
    for (int i = 0; i < 500 && !(b = find_body(path, 0)); i++) usleep(10000);
    return b;
}

static void wait_requests(int n) {
    for (int i = 0; i < 200; i++) {
        pthread_mutex_lock(&s_req_lock);
        int c = s_req_count;
        pthread_mutex_unlock(&s_req_lock);
        if (c >= n) return;
        usleep(10000);
    }
}

int main(void) {
    mkdir(TEST_DIR, 0755);
    FILE *f = fopen(MAP_FILE, "w");
    if (!f) return 2;
    /* "down": a command name with a quote and a backslash (a Home Assistant label, 12.2 allows
     * both): the body must still be valid JSON with the name whole */
    fprintf(f, "{\"activities\":{\"-1\":{\"up\":{\"action\":\"device_cmd\",\"deviceId\":\"63\",\"command\":\"Down\"},"
               "\"down\":{\"action\":\"device_cmd\",\"deviceId\":\"64\",\"command\":\"Movie \\\"night\\\" \\\\ late\"},"
               "\"b_name\":{\"action\":\"device_cmd\",\"deviceId\":\"70\",\"command\":\"Seek Backward\"},"
               "\"b_hid\":{\"action\":\"device_cmd\",\"deviceId\":\"70\",\"command\":\"Go to Home\"},"
               "\"b_stock\":{\"action\":\"device_cmd\",\"deviceId\":\"70\",\"command\":\"Play\"},"
               "\"b_script\":{\"action\":\"device_cmd\",\"deviceId\":\"70\",\"command\":\"Mute\"},"
               "\"left\":{\"action\":\"device_cmd\",\"deviceId\":\"65\",\"command\":\"Input\",\"value\":\"HDMI 2\"}}}}\n");
    fclose(f);
    unlink(CURRENT_ACT_FILE);
    f = fopen(DEVICES_FILE, "w");
    if (!f) return 2;
    fprintf(f, "{\"devices\":[{\"id\":\"70\",\"name\":\"Box\",\"type\":\"BT\",\"bdaddr\":\"00:11:22:33:44:01\",\"commands\":["
               "{\"name\":\"Seek Backward\",\"keyCode\":\"comma\"},"
               "{\"name\":\"Go to Home\",\"keyCode\":\"HID:0C:0223\"},"
               "{\"name\":\"Play\",\"keyCode\":\"G:HID 16 Bit:()(0C0000CD)():1\"},"
               "{\"name\":\"Mute\",\"keyCode\":\"BT:SCRIPT:KEY tab\"}]}]}\n");
    fclose(f);

    s_listen_fd = socket(AF_INET, SOCK_STREAM, 0);
    int one = 1;
    setsockopt(s_listen_fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_port = htons(DAEMON_PORT);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(s_listen_fd, (struct sockaddr *)&a, sizeof(a)) != 0 || listen(s_listen_fd, 8) != 0) {
        printf("[-] FAIL: cannot listen on %d\n", DAEMON_PORT);
        return 1;
    }
    pthread_t th;
    pthread_create(&th, NULL, listener, NULL);

    dispatch_button_event(&s_inputs[0], "up", 1);
    dispatch_button_event(&s_inputs[0], "up", 0);
    wait_requests(4);

    const char *press = find_body("/api/ir-send", 0);
    const char *release = find_body("/api/ir-send", 1);
    CHECK(press && strstr(press, "\"deviceId\":\"63\"") && strstr(press, "\"command\":\"Down\"") &&
          strstr(press, "\"action\":\"press\""), "the press goes to /api/ir-send: %s", press ? press : "(none)");
    CHECK(press && strstr(press, "\"live\":true"), "the press carries \"live\": true");
    CHECK(release && strstr(release, "\"action\":\"release\"") && strstr(release, "\"live\":true"),
          "the release carries \"live\": true: %s", release ? release : "(none)");
    CHECK(find_body("/api/button-press", 0) != NULL, "the button event still goes to /api/button-press");
    CHECK(press && strstr(press, "\"origin\":\"bt_remote\""), "the press names its origin bt_remote");
    CHECK(press && strstr(press, "\"button\":"), "and its key: %s", press ? press : "(none)");

    dispatch_button_event(&s_inputs[0], "down", 1);
    wait_requests(6);
    const char *quoted = find_body("/api/ir-send", 2);
    cJSON *jq = quoted ? cJSON_Parse(quoted) : NULL;
    const cJSON *jc = jq ? cJSON_GetObjectItemCaseSensitive(jq, "command") : NULL;
    CHECK(cJSON_IsString(jc) && strcmp(jc->valuestring, "Movie \"night\" \\ late") == 0,
          "a command name with a quote and a backslash arrives whole: %s", quoted ? quoted : "(none)");
    cJSON_Delete(jq);

    /* a binding's fixed value of a Home Assistant select (12.4) goes with the command */
    dispatch_button_event(&s_inputs[0], "left", 1);
    wait_requests(8);
    const char *valued = find_body("/api/ir-send", 3);
    cJSON *jvb = valued ? cJSON_Parse(valued) : NULL;
    const cJSON *jv = jvb ? cJSON_GetObjectItemCaseSensitive(jvb, "value") : NULL;
    CHECK(cJSON_IsString(jv) && strcmp(jv->valuestring, "HDMI 2") == 0,
          "the binding's value goes with the command: %s", valued ? valued : "(none)");
    cJSON_Delete(jvb);

    /* Scoped Classic HID bindings (classic:<btn>), fallback to shared map, activity start/stop,
     * unassigned key, and classic:* passthrough (keyCode "PS3:<code>", press/hold/release). */
    reset_requests();
    cJSON *map = get_cached_map();
    cJSON *acts = cJSON_GetObjectItemCaseSensitive(map, "activities");
    cJSON *base = cJSON_GetObjectItemCaseSensitive(acts, "-1");
    cJSON_AddItemToObject(base, "classic:up",
        cJSON_Parse("{\"action\":\"device_cmd\",\"deviceId\":\"8\",\"command\":\"Up\",\"commandId\":\"up2\",\"plugin\":\"player\",\"transport\":\"ip\"}"));
    cJSON_AddItemToObject(base, "classic:home", cJSON_Parse("{\"action\":\"activity_start\",\"activityId\":\"4\"}"));
    cJSON_AddItemToObject(base, "classic:stop", cJSON_Parse("{\"action\":\"activity_stop\"}"));
    cJSON *act4 = cJSON_AddObjectToObject(acts, "4");
    cJSON_AddItemToObject(act4, "classic:up", cJSON_Parse("{\"action\":\"device_cmd\",\"deviceId\":\"9\",\"command\":\"Up4\"}"));
    f = fopen(CURRENT_ACT_FILE, "w");
    if (f) { fputs("4\n", f); fclose(f); }
    dispatch_bd_button_event("up", 1);
    wait_requests(2);
    dispatch_bd_button_event("up", 0);
    wait_requests(4);
    f = fopen(CURRENT_ACT_FILE, "w");
    if (f) { fputs("-1\n", f); fclose(f); }
    dispatch_bd_button_event("up", 1);
    wait_requests(6);
    cJSON_DeleteItemFromObjectCaseSensitive(base, "classic:up");
    dispatch_bd_button_event("up", 0);
    wait_requests(8);
    dispatch_button_event(&s_inputs[0], "up", 1);
    wait_requests(10);
    dispatch_bd_button_event("home", 1);
    dispatch_bd_button_event("home", 0);
    dispatch_bd_button_event("stop", 1);
    wait_requests(15);
    const char *bd4 = find_body("/api/ir-send", 0);
    CHECK(bd4 && strstr(bd4, "\"deviceId\":\"9\"") && strstr(bd4, "\"command\":\"Up4\""),
          "a specific Sony activity overrides its default: %s", bd4 ? bd4 : "(none)");
    const char *bd = find_body("/api/ir-send", 2);
    CHECK(bd && strstr(bd, "\"deviceId\":\"8\"") && strstr(bd, "\"commandId\":\"up2\"") &&
          strstr(bd, "\"plugin\":\"player\"") && strstr(bd, "\"transport\":\"ip\""),
          "PS3 sends the selected network device and command selectors: %s", bd ? bd : "(none)");
    const char *bd_rel = find_body("/api/ir-send", 3);
    CHECK(bd_rel && strstr(bd_rel, "\"release\"") && strstr(bd_rel, "\"deviceId\":\"8\""),
          "PS3 releases its original device after a map change: %s", bd_rel ? bd_rel : "(none)");
    const char *ble_up = find_body("/api/ir-send", 4);
    CHECK(ble_up && strstr(ble_up, "\"63\""),
          "the BLE remote still controls its own device: %s", ble_up ? ble_up : "(none)");
    CHECK(find_body("/api/activity-start", 0) && strstr(find_body("/api/activity-start", 0), "\"4\"") &&
          !find_body("/api/activity-start", 1) && find_body("/api/activity-stop", 0),
          "Sony buttons start and stop activities only on press");
    dispatch_bd_button_event("right", 1);
    usleep(100 * 1000);
    CHECK(!find_body("/api/ir-send", 5), "unassigned buttons never send a command");

    /* a classic: binding sends what a shared one sends: the value, the key it came from, events */
    cJSON_AddItemToObject(base, "classic:red", cJSON_Parse(
        "{\"action\":\"device_cmd\",\"deviceId\":\"8\",\"command\":\"Input\",\"value\":\"HDMI 2\"}"));
    reset_requests();
    dispatch_bd_button_event("red", 1);
    dispatch_bd_button_event("red", 0);
    wait_requests(4);
    const char *cv = find_body("/api/ir-send", 0), *cvr = find_body("/api/ir-send", 1);
    CHECK(cv && strstr(cv, "\"value\":\"HDMI 2\"") && strstr(cv, "\"origin\":\"bt_remote\"") &&
          strstr(cv, "\"button\":\"red\"") && cvr && strstr(cvr, "\"release\"") && strstr(cvr, "\"button\":\"red\""),
          "a classic: binding sends its value and where it came from: %s", cv ? cv : "(none)");
    const char *e1 = find_body("/api/button-press", 0), *e2 = find_body("/api/button-press", 1);
    CHECK(e1 && strstr(e1, "\"press\"") && strstr(e1, "\"command\":\"Input\"") &&
          e2 && strstr(e2, "\"release\"") && strstr(e2, "\"command\":\"Input\"") && !find_body("/api/button-press", 2),
          "and one press and one release event naming the command");
    cJSON_DeleteItemFromObjectCaseSensitive(base, "classic:red");

    /* a long command name arrives whole: the request is made to its size */
    {
        char name[401];
        memset(name, 'n', sizeof(name) - 1);
        name[sizeof(name) - 1] = '\0';
        cJSON *b = cJSON_CreateObject();
        cJSON_AddStringToObject(b, "action", "device_cmd");
        cJSON_AddStringToObject(b, "deviceId", "8");
        cJSON_AddStringToObject(b, "command", name);
        cJSON_AddItemToObject(base, "classic:red", b);
        reset_requests();
        dispatch_bd_button_event("red", 1);
        dispatch_bd_button_event("red", 0);
        wait_requests(4);
        cJSON *sent = cJSON_Parse(find_body("/api/ir-send", 0)), *ev = cJSON_Parse(find_body("/api/button-press", 0));
        const char *sc = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(sent, "command"));
        const char *ec = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(ev, "command"));
        CHECK(sc && strcmp(sc, name) == 0, "a command name of 400 characters is sent whole");
        CHECK(ec && strcmp(ec, name) == 0, "and so is its button event");
        cJSON_Delete(sent);
        cJSON_Delete(ev);
        cJSON_DeleteItemFromObjectCaseSensitive(base, "classic:red");
    }

    /* a BLE key held while a Classic HID key goes down and up keeps its release */
    reset_requests();
    dispatch_button_event(&s_inputs[0], "up", 1);
    dispatch_bd_button_event("home", 1);
    dispatch_bd_button_event("home", 0);
    dispatch_button_event(&s_inputs[0], "up", 0);
    wait_requests(7);
    const char *bl = find_body("/api/ir-send", 1);
    CHECK(bl && strstr(bl, "\"63\"") && strstr(bl, "\"release\""),
          "the BLE key's release still goes out: %s", bl ? bl : "(none)");

    /* classic:* passthrough: a key with no binding of its own goes to the output device by its code */
    {
        char path[512], text[8192];
        const char *tail = strstr(__FILE__, "tests/test_bt_remote_live.c");
        snprintf(path, sizeof(path), "%.*stests/fixtures/ps3-bd-remote/manifest.json", tail ? (int)(tail - __FILE__) : 0, __FILE__);
        FILE *mf = fopen(path, "r");
        size_t got = mf ? fread(text, 1, sizeof(text) - 1, mf) : 0;
        if (mf) fclose(mf);
        text[got] = '\0';
        cJSON *m = cJSON_Parse(text);
        remote_input_t p;
        CHECK(m && remote_input_parse(m, &p), "ps3-bd-remote profile parses");
        cJSON_Delete(m);
        FILE *pf = fopen(CLASSIC_INPUT_PATH, "wb");
        CHECK(pf && fwrite(&p, sizeof(p), 1, pf) == 1, "publish the input profile");
        if (pf) fclose(pf);
        CHECK(bt_classic_input_button_code("left") == 0x57 && bt_classic_input_button_code("nokey") == -1,
              "the input plugin gives each button name its code");
    }
    reset_requests();
    cJSON_AddItemToObject(base, "classic:*", cJSON_Parse("{\"action\":\"passthrough\",\"deviceId\":\"9\"}"));
    dispatch_bd_button_event("left", 1);
    wait_requests(2);
    dispatch_bd_button_event("left", 2);
    wait_requests(4);
    dispatch_bd_button_event("left", 0);
    wait_requests(6);
    dispatch_bd_button_event("home", 1);
    dispatch_bd_button_event("nokey", 1);
    wait_requests(9);
    const char *pp = find_body("/api/ir-send", 0), *ph = find_body("/api/ir-send", 1),
               *pr = find_body("/api/ir-send", 2);
    CHECK(pp && strstr(pp, "\"deviceId\":\"9\"") && strstr(pp, "\"keyCode\":\"PS3:57\"") &&
          strstr(pp, "\"action\":\"press\"") && !strstr(pp, "\"command\""),
          "passthrough sends the key's own code to the PS3 device: %s", pp ? pp : "(none)");
    CHECK(ph && strstr(ph, "\"action\":\"hold\"") && strstr(ph, "PS3:57") &&
          pr && strstr(pr, "\"action\":\"release\"") && strstr(pr, "PS3:57"),
          "passthrough holds and releases the same key");
    const char *pe = find_body("/api/button-press", 0), *per = find_body("/api/button-press", 2);
    CHECK(pp && strstr(pp, "\"button\":\"left\"") && strstr(pp, "\"origin\":\"bt_remote\"") &&
          pe && strstr(pe, "\"left\"") && strstr(pe, "\"press\"") && per && strstr(per, "\"release\""),
          "a passed-through key names itself and gives its events");
    CHECK(find_body("/api/activity-start", 0) && !find_body("/api/ir-send", 3),
          "an own binding wins over the passthrough, and a key the input plugin lacks sends nothing");
    /* an input whose codes are not the BD Remote's: its key keeps the shared map's binding */
    {
        remote_input_t p = s_profile;
        p.ps3_codes = 0;
        FILE *pf = fopen(CLASSIC_INPUT_PATH ".new", "wb");
        CHECK(pf && fwrite(&p, sizeof(p), 1, pf) == 1, "publish an input with other codes");
        if (pf) fclose(pf);
        rename(CLASSIC_INPUT_PATH ".new", CLASSIC_INPUT_PATH);
    }
    reset_requests();
    dispatch_bd_button_event("left", 1);
    dispatch_bd_button_event("left", 0);
    usleep(200 * 1000);
    for (int i = 0; i < 4; i++) {
        const char *b = find_body("/api/ir-send", i);
        CHECK(!b || !strstr(b, "PS3:"), "other codes are never passed through as PS3: codes: %s", b ? b : "(none)");
    }
    unlink(CLASSIC_INPUT_PATH);
    bt_remote_invalidate_map();
    reset_requests();

    /* two connected hosts; the device's is the target: sent from here, by the code */
    static const uint8_t box[6] = { 0x00, 0x11, 0x22, 0x33, 0x44, 0x01 }, tv[6] = { 0x00, 0x11, 0x22, 0x33, 0x44, 0x02 };
    memcpy(g_hosts[0].addr, box, 6);
    memcpy(g_hosts[1].addr, tv, 6);
    g_hosts[0].connected = g_hosts[1].connected = true;
    g_hosts[0].hid_cid = 0x41;
    g_hosts[1].hid_cid = 0x42;
    g_host_connected = true;
    g_host_hid_cid = 0x41;
    g_active_host_idx = 0;
    static const struct { const char *btn; uint8_t kind, lo, hi; } keys[] = {
        { "b_name", 0x01, 0x36, 0 }, { "b_hid", 0x02, 0x23, 0x02 }, { "b_stock", 0x02, 0xCD, 0x00 } };
    for (int i = 0; i < 3; i++) {
        s_reports[0] = s_reports[1] = 0;
        dispatch_button_event(&s_inputs[0], keys[i].btn, 1);
        const uint8_t *r = s_last_report[0];
        int hit = s_reports[0] == 1 && r[1] == keys[i].kind &&
                  (keys[i].kind == 0x01 ? r[4] == keys[i].lo : (r[2] == keys[i].lo && r[3] == keys[i].hi));
        CHECK(hit, "%s: its code goes to the device's host from here", keys[i].btn);
        dispatch_button_event(&s_inputs[0], keys[i].btn, 0);
    }
    usleep(300 * 1000);
    CHECK(find_body("/api/ir-send", 0) == NULL, "none of them went to hub_daemon too");

    /* a key bound to nothing lifts the host's keys when it comes up, but not while the other remote
     * holds a key, which may be the host's */
    dispatch_bd_button_event("right", 1);
    s_reports[0] = s_reports[1] = 0;
    dispatch_button_event(&s_inputs[0], "b_none", 1);
    dispatch_button_event(&s_inputs[0], "b_none", 0);
    CHECK(s_reports[0] + s_reports[1] == 0, "a BLE key bound to nothing lifts no key while a Classic HID key is held");
    dispatch_bd_button_event("right", 0);
    s_reports[0] = s_reports[1] = 0;
    dispatch_button_event(&s_inputs[0], "b_none", 1);
    dispatch_button_event(&s_inputs[0], "b_none", 0);
    CHECK(s_reports[0] + s_reports[1] > 0, "and lifts them once it is up");

    /* "Auto" target: the first connected host is the current one. A press and its release, as a
     * remote sends them: a release goes with its press, and one with no press sends nothing. */
    g_active_host_idx = -1;
    s_reports[0] = s_reports[1] = 0;
    dispatch_button_event(&s_inputs[0], "b_hid", 1);
    dispatch_button_event(&s_inputs[0], "b_hid", 0);
    CHECK(s_reports[0] > 0 && s_reports[1] == 0, "without a target the connected host of the device gets its key from here");

    /* the device is on the second connected host: its key must not go to the first */
    memcpy(g_hosts[0].addr, tv, 6);
    memcpy(g_hosts[1].addr, box, 6);
    reset_requests();
    s_reports[0] = s_reports[1] = 0;
    dispatch_button_event(&s_inputs[0], "b_hid", 1);
    dispatch_button_event(&s_inputs[0], "b_hid", 0);
    const char *second = wait_body("/api/ir-send");
    CHECK(second && strstr(second, "Go to Home") && s_reports[0] + s_reports[1] == 0,
          "without a target the key of a device on the second host goes to hub_daemon: %s", second ? second : "(none)");
    memcpy(g_hosts[0].addr, box, 6);
    memcpy(g_hosts[1].addr, tv, 6);

    /* a script runs in hub_daemon, also one with the name of a key */
    g_active_host_idx = 0;
    reset_requests();
    s_reports[0] = s_reports[1] = 0;
    dispatch_button_event(&s_inputs[0], "b_script", 1);
    const char *script = wait_body("/api/ir-send");
    CHECK(script && strstr(script, "Mute") && s_reports[0] + s_reports[1] == 0, "a script goes to hub_daemon: %s", script ? script : "(none)");

    /* the other host is the target: hub_daemon sends the key, to the device's host */
    g_active_host_idx = 1;
    reset_requests();
    dispatch_button_event(&s_inputs[0], "b_hid", 1);
    const char *other = wait_body("/api/ir-send");
    CHECK(other && strstr(other, "Go to Home") && s_reports[0] + s_reports[1] == 0, "a key of another host than the target goes to hub_daemon: %s", other ? other : "(none)");

    /* the box is the target and its link is down; the TV, paired last, is the default host. The key
     * goes to hub_daemon, which connects the box and keeps the key: it was dropped here, and the
     * TV was connected instead. */
    f = fopen(CURRENT_ACT_FILE, "w");
    if (f) { fputs("4\n", f); fclose(f); }
    f = fopen(HOST_TARGET_FILE, "w");
    if (f) { fputs("bdaddr=00:11:22:33:44:02\n", f); fclose(f); }
    for (int tv_up = 1; tv_up >= 0; tv_up--) {
        g_active_host_idx = 0;
        g_hosts[0].connected = false;
        g_hosts[0].hid_cid = 0;
        g_hosts[1].connected = tv_up;
        g_hosts[1].hid_cid = tv_up ? 0x42 : 0;
        g_host_connected = is_any_host_connected();
        g_host_hid_cid = get_target_host_hid_cid();
        reset_requests();
        reset_calls();
        s_reports[0] = s_reports[1] = 0;
        dispatch_button_event(&s_inputs[0], "b_hid", 1);
        const char *down = wait_body("/api/ir-send");
        CHECK(down && strstr(down, "Go to Home") && s_reports[0] + s_reports[1] == 0 && count_calls("hid_device_connect 02") == 0,
              "TV %s: a key of the target host with its link down goes to hub_daemon, and the TV is left alone: %s",
              tv_up ? "connected" : "off", down ? down : "(none)");
        dispatch_button_event(&s_inputs[0], "b_hid", 0);

        /* passthrough_bt names no device: kept here for the target host, which is connected */
        g_host_reconnect_active = g_host_connecting = false;
        g_pending_wake_btn[0] = '\0';
        reset_calls();
        cJSON *pass = cJSON_Parse("{\"action\":\"passthrough_bt\",\"command\":\"Home\"}");
        bt_send_binding(&s_inputs[0], "home", pass, 1);
        bt_send_binding(&s_inputs[0], "home", pass, 0);
        cJSON_Delete(pass);
        CHECK(count_calls("hid_device_connect 01") == 1 && count_calls("hid_device_connect 02") == 0 &&
              strstr(g_pending_wake_btn, "CONSUMER 0223"),
              "TV %s: a passthrough_bt key connects the target host and is kept for it: '%s'",
              tv_up ? "connected" : "off", g_pending_wake_btn);
        g_host_reconnect_active = g_host_connecting = false;
        g_pending_wake_btn[0] = '\0';
    }

    /* a device without a host address: hub_daemon would send nothing, so its key is kept here */
    f = fopen(DEVICES_FILE, "w");
    if (f) {
        fputs("{\"devices\":[{\"id\":\"70\",\"name\":\"Box\",\"type\":\"BT\",\"commands\":["
              "{\"name\":\"Go to Home\",\"keyCode\":\"HID:0C:0223\"}]}]}\n", f);
        fclose(f);
    }
    reset_requests();
    reset_calls();
    dispatch_button_event(&s_inputs[0], "b_hid", 1);
    usleep(300 * 1000);
    CHECK(!find_body("/api/ir-send", 0) && count_calls("hid_device_connect 01") == 1 && strstr(g_pending_wake_btn, "CONSUMER 0223"),
          "without a host address the key is kept here for the target host: '%s'", g_pending_wake_btn);

    shutdown(s_listen_fd, SHUT_RDWR);
    close(s_listen_fd);
    unlink(MAP_FILE);
    if (s_fail) {
        printf("BLE remote live: FAILED\n");
        return 1;
    }
    printf("all BLE remote live checks passed\n");
    return 0;
}
