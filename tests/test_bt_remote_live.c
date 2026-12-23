/* hub_btstack's BLE remote (bt_remote.c, the real one, against the fake BTstack): a key mapped to
 * a device command that is not Bluetooth goes to hub_daemon as POST /api/ir-send with
 * "live": true, for the press and the release. A person's press that arrives late is dropped by
 * hub_daemon instead of sent late, as a key from the RF remote (API.md 3.9); without the field it
 * waited in the send queue of an HTTP or TCP device and went out seconds later.
 *
 * A Bluetooth device's key goes out from here only while its host is the current target; it was
 * sent to the host used last. Its code decides what is sent, as in hub_daemon (#680).
 *
 * hub_daemon is a listener on 127.0.0.1:DAEMON_PORT here that keeps every request body. */
#define TEST_DIR "/tmp/hng_bt_remote_live_test"
#define DAEMON_PORT 9689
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
    CHECK(find_body("/api/ir-send", 4) == NULL, "none of them went to hub_daemon too");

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
