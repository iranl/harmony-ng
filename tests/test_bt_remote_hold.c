/* hub_btstack's BLE remote (bt_remote.c, the real one, against the fake BTstack): one press, its
 * holds and one release per key, whichever way the reports come.
 *
 * - While the HIDS client is connected (after a new pairing), BTstack gives each report to the
 *   HIDS client and to the plain notification listener, and the listener's length is the one the
 *   HIDS client's event wrote over (the report ID times 256). The listener must leave the report
 *   to the HIDS client: a Consumer key read twice was a press and at once a hold.
 * - A remote that sends only the press and the release (the Homatics BIG) gets its holds from a
 *   timer, REMOTE_HOLD_FIRST_MS after the press, then every REMOTE_HOLD_EVERY_MS, until the
 *   release; a remote that repeats its report gives them by its repeats.
 * - A woken remote's first press is a tap: no holds from the timer.
 * - After a reconnection with the stored bond (no HIDS client), the listener reads the reports.
 * - The Homatics BIG's profile, settings and TV keys have names.
 *
 * hub_daemon is a listener on 127.0.0.1:DAEMON_PORT that keeps every request body. */
#define TEST_DIR "/tmp/hng_bt_remote_hold_test"
#define ACTIVITIES_FILE TEST_DIR "/activities.json"
#define ACTIVITY_NOW_FILE TEST_DIR "/activity"
#define ACTIVITY_STATE_FILE TEST_DIR "/state"
#define ACTIVITY_SWITCHES_FILE TEST_DIR "/switches"
#define DAEMON_PORT 9691
/* two inputs, though the Hub has one yet: their keys must not touch each other */
#define BT_INPUT_MAX 2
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
/* BTstack's events in a layout of this test's own: [0] type, [1] subevent, [2..3] length,
 * [4] status, [5...] the report or value */
#define HCI_EVENT_PACKET 0x04
#define GATT_EVENT_NOTIFICATION 0xA7
#define HCI_EVENT_GATTSERVICE_META 0xEC
#define GATTSERVICE_SUBEVENT_HID_SERVICE_CONNECTED 0x01
#define GATTSERVICE_SUBEVENT_HID_SERVICE_DISCONNECTED 0x02
#define GATTSERVICE_SUBEVENT_HID_REPORT 0x03
static uint8_t hci_event_packet_get_type(const uint8_t *p) { return p[0]; }
static uint16_t gatt_event_notification_get_value_length(const uint8_t *p) { return (uint16_t)(p[2] | (p[3] << 8)); }
static const uint8_t *gatt_event_notification_get_value(const uint8_t *p) { return p + 5; }
static uint8_t hci_event_gattservice_meta_get_subevent_code(const uint8_t *p) { return p[1]; }
static uint8_t gattservice_subevent_hid_service_connected_get_status(const uint8_t *p) { return p[4]; }
static const uint8_t *gattservice_subevent_hid_report_get_report(const uint8_t *p) { return p + 5; }
static uint16_t gattservice_subevent_hid_report_get_report_len(const uint8_t *p) { return (uint16_t)(p[2] | (p[3] << 8)); }
/* bt_listen.c is not part of this test: a remote that becomes ready tells it */
void bt_listen_remote_ready(void) {}
#include "../payload/source/hub_btstack/bt_remote.c"

#include <pthread.h>
#include "wait_until.h"

static int s_fail;
#define CHECK(cond, ...) do { if (!(cond)) { printf("[-] FAIL: " __VA_ARGS__); printf("\n"); s_fail = 1; } else { printf("  ok  " __VA_ARGS__); printf("\n"); } } while (0)

#define MAX_REQ 128
static char s_req[MAX_REQ][512];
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
        const char *b = strstr(buf, "\r\n\r\n");
        pthread_mutex_lock(&s_req_lock);
        if (s_req_count < MAX_REQ && strncmp(buf, "POST /api/button-press ", 23) == 0 && b)
            snprintf(s_req[s_req_count++], sizeof(s_req[0]), "%s", b + 4);
        pthread_mutex_unlock(&s_req_lock);
    }
}

static int req_count(void) {
    pthread_mutex_lock(&s_req_lock);
    int n = s_req_count;
    pthread_mutex_unlock(&s_req_lock);
    return n;
}

/* The button events hub_daemon got since the last call, as "press:up hold:up release:up".
 * Each event is written to the socket before dispatch returns, and the listener thread stores
 * it when it has read it: wait for the want events (3 s), then 100 ms for one too many. */
static int s_seen;
static void events(char *out, size_t len, int want) {
    WAIT_UNTIL(req_count() >= s_seen + want, 3000);
    WAIT_STABLE(req_count(), 100, 1000);
    out[0] = '\0';
    pthread_mutex_lock(&s_req_lock);
    for (; s_seen < s_req_count; s_seen++) {
        char cmd[64] = "", act[16] = "";
        const char *c = strstr(s_req[s_seen], "\"button\":\"");
        const char *a = strstr(s_req[s_seen], "\"action\":\"");
        if (c) sscanf(c + 10, "%63[^\"]", cmd);
        if (a) sscanf(a + 10, "%15[^\"]", act);
        size_t l = strlen(out);
        snprintf(out + l, len - l, "%s%s:%s", l ? " " : "", act, cmd);
    }
    pthread_mutex_unlock(&s_req_lock);
}

static void hids_event(uint8_t subevent, uint8_t status, const uint8_t *report, uint16_t len) {
    uint8_t p[64] = {HCI_EVENT_GATTSERVICE_META, subevent, (uint8_t)len, (uint8_t)(len >> 8), status};
    if (report) memcpy(p + 5, report, len);
    handle_gatt_client_event(HCI_EVENT_PACKET, 0, p, (uint16_t)(5 + len));
}

/* A notification to the listener: value (vlen bytes) with the length field set to len */
static void notify(const uint8_t *value, uint16_t vlen, uint16_t len) {
    uint8_t p[64] = {GATT_EVENT_NOTIFICATION, 0, (uint8_t)len, (uint8_t)(len >> 8), 0};
    memcpy(p + 5, value, vlen);
    handle_gatt_notification_event(HCI_EVENT_PACKET, 0, p, (uint16_t)(5 + vlen));
}

/* A report as the Homatics BIG sends it while the HIDS client is connected: the HIDS client's
 * report (with its report ID), then the listener's copy without the ID, its length the ID * 256 */
static void big_report(const uint8_t *report, uint16_t len) {
    hids_event(GATTSERVICE_SUBEVENT_HID_REPORT, 0, report, len);
    notify(report + 1, (uint16_t)(len - 1), (uint16_t)(report[0] << 8));
}

static void fire(btstack_timer_source_t *ts) { ts->armed = false; ts->process(ts); }

static void fixture(const char *path, const char *text) {
    FILE *f = fopen(path, "w");
    if (!f) abort();
    fputs(text, f);
    fclose(f);
}

#define HCI_ACL_DATA_PACKET 0x02
static int dumped;
static void dump_packet(uint8_t type, uint8_t in, uint8_t *packet, uint16_t len) {
    (void)type; (void)in; (void)packet; (void)len;
    dumped++;
}
static const struct {
    void (*log_packet)(uint8_t, uint8_t, uint8_t *, uint16_t);
} logger = {dump_packet};
#define hci_dump_posix_stdout_get_instance() (&logger)
#include "../payload/source/hub_btstack/bt_packet_dump.h"

static void test_keyboard(void) {
    fixture(MAP_FILE, "{\"keyboard\":{\"source\":\"11:22:33:44:55:66\",\"targets\":{\"1\":\"a\",\"2\":\"b\"}}}");
    fixture(ACTIVITIES_FILE, "{\"activities\":[{\"id\":1,\"deviceIds\":[\"b\",\"a\"]},{\"id\":2,\"deviceIds\":[\"b\"]}]}");
    fixture(DEVICES_FILE, "{\"devices\":[{\"id\":\"a\",\"type\":\"BT\",\"bdaddr\":\"AA:BB:CC:DD:EE:01\"},"
                          "{\"id\":\"b\",\"type\":\"BT\",\"bdaddr\":\"AA:BB:CC:DD:EE:02\"}]}");
    fixture(ACTIVITY_STATE_FILE, "running");
    fixture(ACTIVITY_NOW_FILE, "1");
    bt_remote_invalidate_map();
    parse_bd_addr("11:22:33:44:55:66", remote_device.addr);
    for (int i = 0; i < 2; i++) {
        g_hosts[i].connected = true;
        g_hosts[i].hid_cid = 0x41 + i;
        parse_bd_addr(i ? "AA:BB:CC:DD:EE:02" : "AA:BB:CC:DD:EE:01", g_hosts[i].addr);
    }
    app_state = APP_READY;
    uint8_t chord[9] = {1, 2, 0, 4, 5}, up[9] = {1};
    hids_event(GATTSERVICE_SUBEVENT_HID_REPORT, 0, chord, 9);
    hids_event(GATTSERVICE_SUBEVENT_HID_REPORT, 0, chord, 9);
    CHECK(s_reports[0] == 1 && !memcmp(s_last_report[0] + 2, chord + 1, 8) && !s_reports[1],
          "Shift chord held once on the selected host");
    chord[4] = 0;
    hids_event(GATTSERVICE_SUBEVENT_HID_REPORT, 0, chord, 9);
    CHECK(s_reports[0] == 2 && !s_last_report[0][5], "partial release");
    fixture(ACTIVITY_NOW_FILE, "2");
    if (keyboard_timer.armed) fire(&keyboard_timer);
    CHECK(s_reports[0] == 3 && !memcmp(s_last_report[0] + 2, up + 1, 8), "switch releases old host");
    notify(chord + 1, 8, 8);
    CHECK(!s_reports[1], "held keys do not migrate");
    notify(up + 1, 8, 8);
    notify(chord + 1, 8, 8);
    bt_remote_on_disconnect();
    CHECK(s_reports[1] == 2 && !s_last_report[1][2], "disconnect releases second host");
    notify(chord + 1, 8, 8);
    CHECK(s_reports[1] == 2, "reconnect waits for neutral");
    notify(up + 1, 8, 8);
    notify(chord + 1, 8, 8);
    fixture(ACTIVITY_STATE_FILE, "stopping");
    if (keyboard_timer.armed) fire(&keyboard_timer);
    CHECK(s_reports[1] == 4 && !s_last_report[1][4], "stop releases without further input");
    fixture(ACTIVITY_STATE_FILE, "running");
    fixture(ACTIVITY_NOW_FILE, "3");
    notify(up + 1, 8, 8);
    notify(chord + 1, 8, 8);
    CHECK(s_reports[1] == 4 && s_reports[0] == 3, "no fallback for unmapped activity (%d, %d)", s_reports[0], s_reports[1]);
    fixture(ACTIVITY_NOW_FILE, "1");
    notify(up + 1, 8, 8);
    s_fake_refuse_reports = true;
    notify(chord + 1, 8, 8);
    s_fake_refuse_reports = false;
    CHECK(!hidq_pending(0x41) && s_reports[0] == 3, "no delayed typing (%d, %d)", s_reports[0], s_reports[1]);
    notify(up + 1, 8, 8);
    uint8_t letter[8] = {0, 0, 6};
    notify(letter, 8, 8);
    CHECK(s_reports[0] == 4 && s_last_report[0][4] == 6, "plain key down");
    notify(up + 1, 8, 8);
    CHECK(s_reports[0] == 5 && !s_last_report[0][4], "plain key up");
    g_hosts[0].pages = BT_PAGE_MEDIA;
    notify(letter, 8, 8);
    CHECK(s_reports[0] == 5 && s_reports[1] == 4, "media-only host receives nothing");
    notify(up + 1, 8, 8);
    g_hosts[0].pages = BT_PAGE_KBD;
    notify(letter, 8, 8);
    bt_hid_link_closed(0x41);
    if (keyboard_timer.armed) fire(&keyboard_timer);
    notify(letter, 8, 8);
    CHECK(s_reports[0] == 6 && !keyboard_timer.armed, "no replay on a reused channel");

    notify(up + 1, 8, 8);
    notify(letter, 8, 8);
    fixture(MAP_FILE ".new", "{\"keyboard\":{\"source\":\"11:22:33:44:55:66\",\"targets\":{\"1\":\"b\"}}}");
    rename(MAP_FILE ".new", MAP_FILE);
    if (keyboard_timer.armed) fire(&keyboard_timer);
    CHECK(s_reports[0] == 8 && !s_last_report[0][4], "map replacement alone releases A");
    notify(letter, 8, 8);
    CHECK(s_reports[1] == 4, "replacement waits for neutral");
    notify(up + 1, 8, 8);
    notify(letter, 8, 8);
    CHECK(s_reports[1] == 5 && s_last_report[1][4] == 6, "fresh press reaches B without reload");
    bt_dump_control_packet(HCI_EVENT_PACKET, 1, up, sizeof(up));
    bt_dump_control_packet(HCI_ACL_DATA_PACKET, 1, letter, sizeof(letter));
    bt_dump_control_packet(HCI_ACL_DATA_PACKET, 0, s_last_report[1], 10);
    CHECK(dumped == 1, "packet dump keeps controller event but neither direction of typing");
    fixture(MAP_FILE ".new", "{");
    rename(MAP_FILE ".new", MAP_FILE);
    notify(letter, 8, 8);
    CHECK(s_reports[1] == 6 && !s_last_report[1][4] && !g_cached_map_json, "broken map fails closed");
    fixture(MAP_FILE ".new", "{}");
    rename(MAP_FILE ".new", MAP_FILE);
    notify(up + 1, 8, 8);
    CHECK(!keyboard_input(letter, 8, false) && !keyboard_timer.armed, "Off restores remote handling");
}

int main(void) {
    mkdir(TEST_DIR, 0755);
    unlink(ACTIVITY_NOW_FILE);
    unlink(MAP_FILE);
    unlink(CURRENT_ACT_FILE);

    s_listen_fd = socket(AF_INET, SOCK_STREAM, 0);
    int one = 1;
    setsockopt(s_listen_fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_port = htons(DAEMON_PORT);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(s_listen_fd, (struct sockaddr *)&a, sizeof(a)) != 0 || listen(s_listen_fd, 16) != 0) {
        printf("[-] FAIL: cannot listen on %d\n", DAEMON_PORT);
        return 1;
    }
    pthread_t th;
    pthread_create(&th, NULL, listener, NULL);

    char ev[1024];
    static const uint8_t up_down[] = {0x02, 0x42, 0x00, 0x00, 0x00};
    static const uint8_t cc_up[] = {0x02, 0x00, 0x00, 0x00, 0x00};
    static const uint8_t volup_down[] = {0x01, 0x00, 0x00, 0x80, 0x00, 0x00, 0x00, 0x00, 0x00};
    static const uint8_t kb_up[] = {0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    static const uint8_t right_down[] = {0x02, 0x45, 0x00, 0x00, 0x00};

    /* a new pairing: the HIDS client connects, its wake grace ends */
    app_state = APP_W4_HIDS;
    hids_event(GATTSERVICE_SUBEVENT_HID_SERVICE_CONNECTED, 0, NULL, 0);
    CHECK(app_state == APP_READY && s_inputs[0].hids_connected, "the HIDS client connected: remote ready");
    fire(&s_inputs[0].wake_grace_timer);

    printf("-- a Consumer key, read by the HIDS client and the listener\n");
    big_report(up_down, sizeof(up_down));
    events(ev, sizeof(ev), 1);
    CHECK(strcmp(ev, "press:up") == 0, "one press and no hold: %s", ev);
    CHECK(s_inputs[0].hold_timer.armed && s_inputs[0].hold_timer.timeout == REMOTE_HOLD_FIRST_MS,
          "the hold timer waits %d ms", REMOTE_HOLD_FIRST_MS);
    big_report(cc_up, sizeof(cc_up));
    events(ev, sizeof(ev), 1);
    CHECK(strcmp(ev, "release:up") == 0, "one release: %s", ev);
    CHECK(!s_inputs[0].hold_timer.armed && !s_inputs[0].hold_timer_active, "no hold timer after the release");

    printf("-- a key held on a remote that sends only the press and the release\n");
    big_report(volup_down, sizeof(volup_down));
    events(ev, sizeof(ev), 1);
    CHECK(strcmp(ev, "press:vol_up") == 0, "the press: %s", ev);
    fire(&s_inputs[0].hold_timer);
    events(ev, sizeof(ev), 1);
    CHECK(strcmp(ev, "hold:vol_up") == 0, "a hold when the timer fires: %s", ev);
    CHECK(s_inputs[0].hold_timer.armed && s_inputs[0].hold_timer.timeout == REMOTE_HOLD_EVERY_MS,
          "the next hold in %d ms", REMOTE_HOLD_EVERY_MS);
    fire(&s_inputs[0].hold_timer);
    fire(&s_inputs[0].hold_timer);
    events(ev, sizeof(ev), 2);
    CHECK(strcmp(ev, "hold:vol_up hold:vol_up") == 0, "a hold each time: %s", ev);
    big_report(kb_up, sizeof(kb_up));
    events(ev, sizeof(ev), 1);
    CHECK(strcmp(ev, "release:vol_up") == 0, "the release: %s", ev);
    CHECK(!s_inputs[0].hold_timer.armed, "no hold timer after the release");

    printf("-- a remote that repeats its report while the key is down\n");
    long long t0 = wait_until_now_ms();
    hids_event(GATTSERVICE_SUBEVENT_HID_REPORT, 0, right_down, sizeof(right_down));
    hids_event(GATTSERVICE_SUBEVENT_HID_REPORT, 0, right_down, sizeof(right_down));
    /* the repeat is a hold if it came REMOTE_HOLD_FIRST_MS after the press (this thread held up) */
    int late = wait_until_now_ms() - t0 >= REMOTE_HOLD_FIRST_MS;
    events(ev, sizeof(ev), late ? 2 : 1);
    CHECK(strcmp(ev, "press:right") == 0 || (late && strcmp(ev, "press:right hold:right") == 0),
          "a repeat at once is no new press and no hold yet: %s%s", ev, late ? " (the repeat came late)" : "");
    CHECK(!s_inputs[0].hold_timer.armed && s_inputs[0].btn_repeats, "its repeats give the holds: no hold timer");
    usleep((REMOTE_HOLD_FIRST_MS + 50) * 1000);
    hids_event(GATTSERVICE_SUBEVENT_HID_REPORT, 0, right_down, sizeof(right_down));
    events(ev, sizeof(ev), 1);
    CHECK(strcmp(ev, "hold:right") == 0, "a repeat after %d ms is a hold: %s", REMOTE_HOLD_FIRST_MS, ev);
    hids_event(GATTSERVICE_SUBEVENT_HID_REPORT, 0, cc_up, sizeof(cc_up));
    events(ev, sizeof(ev), 1);
    CHECK(strcmp(ev, "release:right") == 0, "the release: %s", ev);

    printf("-- the remote went to sleep and reconnected with its bond: the listener reads it\n");
    bt_remote_on_disconnect();
    events(ev, sizeof(ev), 0);
    CHECK(!s_inputs[0].hids_connected && s_inputs[0].wake_grace_active, "after the link is gone: no HIDS client, wake grace");
    app_state = APP_READY; /* re-encryption complete */
    notify(volup_down + 1, 8, 8);
    events(ev, sizeof(ev), 1);
    CHECK(strcmp(ev, "press:vol_up") == 0, "a keyboard report without its ID: %s", ev);
    CHECK(!s_inputs[0].hold_timer.armed, "a woken remote's first press is a tap: no hold timer");
    notify(kb_up + 1, 8, 8);
    events(ev, sizeof(ev), 1);
    CHECK(strcmp(ev, "release:vol_up") == 0 && !s_inputs[0].wake_grace_active, "its release ends the wake grace: %s", ev);
    notify(up_down + 1, 4, 4);
    events(ev, sizeof(ev), 1);
    CHECK(strcmp(ev, "press:up") == 0 && s_inputs[0].hold_timer.armed, "a Consumer report: press, hold timer: %s", ev);
    fire(&s_inputs[0].hold_timer);
    notify(cc_up + 1, 4, 4);
    events(ev, sizeof(ev), 2);
    CHECK(strcmp(ev, "hold:up release:up") == 0, "a hold, then the release: %s", ev);

    printf("-- a key down when the link goes\n");
    notify(right_down + 1, 4, 4);
    bt_remote_on_disconnect();
    events(ev, sizeof(ev), 2);
    CHECK(strcmp(ev, "press:right release:right") == 0 && !s_inputs[0].hold_timer.armed && !s_inputs[0].watchdog_active,
          "released, no timers: %s", ev);

    printf("-- a second input's key while one is held on the first\n");
    s_inputs[0].wake_grace_active = s_inputs[1].wake_grace_active = false;
    remote_report(&s_inputs[0], right_down, sizeof(right_down));
    remote_report(&s_inputs[1], up_down, sizeof(up_down));
    events(ev, sizeof(ev), 2);
    CHECK(strcmp(ev, "press:right press:up") == 0, "both are down, neither released by the other: %s", ev);
    fire(&s_inputs[1].hold_timer);
    events(ev, sizeof(ev), 1);
    CHECK(strcmp(ev, "hold:up") == 0 && s_inputs[0].hold_timer.armed, "its hold timer gives its own key: %s", ev);
    remote_report(&s_inputs[1], cc_up, sizeof(cc_up));
    events(ev, sizeof(ev), 1);
    CHECK(strcmp(ev, "release:up") == 0 && s_inputs[0].hold_timer.armed && !strcmp(s_inputs[0].active_btn, "right"),
          "its release leaves the first one's key down: %s", ev);
    remote_report(&s_inputs[1], up_down, sizeof(up_down));
    fire(&s_inputs[1].watchdog_timer);
    events(ev, sizeof(ev), 2);
    CHECK(strcmp(ev, "press:up release:up") == 0 && !strcmp(s_inputs[0].active_btn, "right"),
          "the second one's watchdog releases its own key: %s", ev);
    fire(&s_inputs[0].watchdog_timer);
    events(ev, sizeof(ev), 1);
    CHECK(strcmp(ev, "release:right") == 0 && !s_inputs[0].hold_timer.armed, "and the first one's its own: %s", ev);

    printf("-- the second input wakes, the first has been awake\n");
    s_inputs[1].wake_grace_active = true;
    remote_report(&s_inputs[0], right_down, sizeof(right_down));
    remote_report(&s_inputs[0], cc_up, sizeof(cc_up));
    CHECK(s_inputs[1].wake_grace_active, "a release on the first leaves the second's wake grace");
    s_inputs[0].wake_grace_active = true;
    remote_report(&s_inputs[1], up_down, sizeof(up_down));
    remote_report(&s_inputs[1], cc_up, sizeof(cc_up));
    CHECK(!s_inputs[1].wake_grace_active && s_inputs[0].wake_grace_active, "a release on the second ends only its own");
    s_inputs[1].wake_grace_active = true;
    input_timer_start(&s_inputs[1], &s_inputs[1].wake_grace_timer, remote_wake_grace_timeout_handler, 2500);
    fire(&s_inputs[1].wake_grace_timer);
    CHECK(!s_inputs[1].wake_grace_active && s_inputs[0].wake_grace_active, "and so does its timer");
    s_inputs[0].wake_grace_active = false;
    events(ev, sizeof(ev), 4);

    printf("-- the Homatics BIG's keys\n");
    static const struct { uint8_t r[5]; const char *name; } keys[] = {
        {{0x02, 0x9C, 0x01, 0x00, 0x00}, "profile"},
        {{0x02, 0x9F, 0x00, 0x00, 0x00}, "settings"},
        {{0x02, 0x87, 0x01, 0x00, 0x00}, "tv"},
        {{0x02, 0x8D, 0x00, 0x00, 0x00}, "live_tv"},
        {{0x02, 0xBB, 0x01, 0x00, 0x00}, "input"},
    };
    for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
        const char *got = parse_button(keys[i].r, sizeof(keys[i].r));
        CHECK(got && strcmp(got, keys[i].name) == 0, "%02X%02X is %s", keys[i].r[2], keys[i].r[1], keys[i].name);
        got = parse_button(keys[i].r + 1, 4);
        CHECK(got && strcmp(got, keys[i].name) == 0, "%02X%02X without the report ID is %s", keys[i].r[2], keys[i].r[1], keys[i].name);
    }

    printf("-- the BuzzTV BT-350's keys, as it sent them (9-byte keyboard, 6-byte Consumer reports)\n");
    static const struct { uint8_t kb; const char *name; } kb_keys[] = {
        {0x3A, "faves"}, {0x3B, "category"}, {0x3C, "server"}, {0x3D, "vod"}, {0x3E, "series"},
        {0x3F, "pvr"}, {0x40, "info"}, {0x41, "recall"}, {0x42, "tv"}, {0x43, "guide"},
        {0x44, "red"}, {0x45, "green"}, {0x68, "yellow"}, {0x69, "blue"},
        {0x4B, "page_up"}, {0x4E, "page_down"}, {0x1E, "1"},
    };
    for (size_t i = 0; i < sizeof(kb_keys) / sizeof(kb_keys[0]); i++) {
        uint8_t r[9] = {0x01, 0x00, 0x00, kb_keys[i].kb, 0, 0, 0, 0, 0};
        const char *got = parse_button(r, sizeof(r));
        CHECK(got && strcmp(got, kb_keys[i].name) == 0, "keyboard %02X is %s (%s)", kb_keys[i].kb, kb_keys[i].name,
              got ? got : "nothing");
        /* the same key in a keyboard report without its ID */
        got = parse_button(r + 1, 8);
        CHECK(got && strcmp(got, kb_keys[i].name) == 0, "keyboard %02X without the report ID is %s", kb_keys[i].kb,
              kb_keys[i].name);
    }
    static const struct { uint16_t cc; const char *name; } cc_keys[] = {
        {0x0040, "settings"}, {0x021F, "search"}, {0x0221, "assistant"}, {0x00B4, "rewind"}, {0x00CD, "play_pause"},
        {0x00B3, "fast_forward"}, {0x00B2, "record"}, {0x00B7, "stop"}, {0x00E2, "mute"},
    };
    for (size_t i = 0; i < sizeof(cc_keys) / sizeof(cc_keys[0]); i++) {
        uint8_t r[6] = {0x02, (uint8_t)(cc_keys[i].cc & 0xFF), (uint8_t)(cc_keys[i].cc >> 8), 0, 0, 0};
        const char *got = parse_button(r, sizeof(r));
        CHECK(got && strcmp(got, cc_keys[i].name) == 0, "Consumer %04X is %s (%s)", cc_keys[i].cc, cc_keys[i].name,
              got ? got : "nothing");
    }
    printf("-- Consumer usages without a name\n");
    {
        static const struct { uint16_t cc; const char *name; } generic[] = {
            {0x00AB, "consumer_0x00ab"}, /* the Hisense BLE remote's YouTube key */
            {0x00A9, "consumer_0x00a9"}, {0x00D6, "consumer_0x00d6"}, {0x00FD, "consumer_0x00fd"},
            {0x010F, "consumer_0x010f"}, {0x010E, "consumer_0x010e"}, {0x002D, "consumer_0x002d"},
            {0x00DA, "consumer_0x00da"}, {0x01FD, "consumer_0x01fd"}, {0x03FF, "consumer_0x03ff"},
        };
        for (size_t i = 0; i < sizeof(generic) / sizeof(generic[0]); i++) {
            uint8_t r[6] = {0x02, (uint8_t)(generic[i].cc & 0xFF), (uint8_t)(generic[i].cc >> 8), 0, 0, 0};
            const char *got = parse_button(r, sizeof(r));
            CHECK(got && strcmp(got, generic[i].name) == 0, "Consumer %04X is forwarded as %s (%s)",
                  generic[i].cc, generic[i].name, got ? got : "nothing");
            got = parse_button(r + 1, 4);
            CHECK(got && strcmp(got, generic[i].name) == 0, "Consumer %04X without the report ID is %s",
                  generic[i].cc, generic[i].name);
        }
        uint8_t rel[4] = {0x02, 0, 0, 0};
        CHECK(parse_button(rel, sizeof(rel)) == NULL, "a zero Consumer usage is still a release");
        uint8_t known[5] = {0x02, 0xAB, 0x00, 0, 0};
        CHECK(strcmp(parse_button(known, sizeof(known)), "consumer_0x00ab") == 0, "generic name is lowercase hex");
        /* a raw keyboard report (len 8) is no Consumer key, even when its key has no name */
        const uint8_t shift_chord[8] = {0x02, 0x00, 0x04, 0x05, 0, 0, 0, 0};
        CHECK(parse_button(shift_chord, sizeof(shift_chord)) == NULL,
              "a raw keyboard report with a Shift chord and unnamed keys is no Consumer key");
        const uint8_t letter[8] = {0, 0, 6, 0, 0, 0, 0, 0};
        CHECK(parse_button(letter, sizeof(letter)) == NULL, "a raw keyboard letter report is no Consumer key");
        uint8_t id_key[9] = {0x01, 0x00, 0x00, 6, 0, 0, 0, 0, 0};
        CHECK(parse_button(id_key, sizeof(id_key)) == NULL, "an ID-prefixed keyboard letter report is no key");
    }
    printf("-- a mapping saved under the generic or the proper name\n");
    {
        FILE *f = fopen(MAP_FILE, "w");
        CHECK(f != NULL, "the map file is written");
        if (f) {
            fputs("{\"activities\":{\"-1\":{\"consumer_0x00ab\":{\"action\":\"passthrough_bt\",\"command\":\"select\"},"
                  "\"consumer_0x00e9\":{\"action\":\"passthrough_bt\",\"command\":\"vol_up\"}}}}", f);
            fclose(f);
        }
        bt_remote_invalidate_map();
        CHECK(bt_resolve_btn_obj("consumer_0x00ab", "-1") != NULL, "a generic key is found by its name");
        CHECK(bt_resolve_btn_obj("vol_up", "-1") != NULL, "a named key finds a map saved with consumer_0x00e9");
        CHECK(bt_resolve_btn_obj("consumer_0x00e9", "-1") != NULL, "the generic name itself is still found");
        CHECK(bt_resolve_btn_obj("consumer_0x00aa", "-1") == NULL, "an unmapped generic key finds nothing");
        unlink(MAP_FILE);
        bt_remote_invalidate_map();
    }
    {
        /* its air mouse (report 3: buttons, dx, dy, wheel) is neither a key nor a release */
        const uint8_t mouse[5] = {0x03, 0x00, 0xFB, 0x07, 0x00};
        CHECK(parse_button(mouse, sizeof(mouse)) == NULL && !is_remote_release_packet(mouse, sizeof(mouse)),
              "an air mouse report is no key");
        const uint8_t kb_rel[9] = {0x01, 0, 0, 0, 0, 0, 0, 0, 0}, cc_rel[6] = {0x02, 0, 0, 0, 0, 0};
        CHECK(is_remote_release_packet(kb_rel, sizeof(kb_rel)) && is_remote_release_packet(cc_rel, sizeof(cc_rel)),
              "its empty keyboard and Consumer reports are releases");
    }

    test_keyboard();

    printf("-- a release that names no key, with a Bluetooth host connected\n");
    memset(s_inputs, 0, sizeof(s_inputs));
    remote_report(&s_inputs[0], right_down, sizeof(right_down));
    remote_report(&s_inputs[1], up_down, sizeof(up_down));
    int before = s_reports[0] + s_reports[1];
    remote_report(&s_inputs[1], cc_up, sizeof(cc_up));
    CHECK(s_reports[0] + s_reports[1] == before, "not sent while the other input holds a key");
    remote_report(&s_inputs[1], cc_up, sizeof(cc_up));
    CHECK(s_reports[0] + s_reports[1] == before, "nor for an empty report with no key down");
    kd_emit_t up_out = {.slot = 1, .key = "up", .action = KD_OUT_RELEASE};
    bt_dispatch_stage(&up_out, NULL);
    CHECK(s_reports[0] + s_reports[1] == before, "nor for a key whose press sent nothing");
    remote_report(&s_inputs[0], cc_up, sizeof(cc_up));
    CHECK(s_reports[0] + s_reports[1] > before, "sent with the last key");
    events(ev, sizeof(ev), 4);
    CHECK(s_timer_double_adds == 0, "no timer was added while already in BTstack's list (%d)", s_timer_double_adds);

    shutdown(s_listen_fd, SHUT_RDWR);
    close(s_listen_fd);
    if (s_fail) {
        printf("BLE remote holds: FAILED\n");
        return 1;
    }
    printf("all BLE remote hold checks passed\n");
    return 0;
}
