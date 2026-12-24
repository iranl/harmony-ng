/* The key layers of hub_btstack's BLE remote (bt_remote.c, the real one, against the fake BTstack).
 * First an RF remote slot's, shared (the map's "layerSlot"), whose state hub_rf keeps and writes
 * to RF_LAYER_FILE at every change (remote_slots.h):
 *
 * - a key reads the layer from that file and makes no request to hub_rf, which is asked only by
 *   a key that turns the layer over; while hub_rf has written no file, the keys are the
 *   activity's and a toggle sends nothing;
 * - while the layer is off, the keys are the activity's;
 * - a layer_toggle key turns the layer on through hub_rf and sends "on", and off and "off"; it
 *   sends nothing when no activity runs or hub_rf will not turn it on (a switch under way);
 * - while the layer is on, the keys of "layers" -> <its activity> (or <its name>) come first, a
 *   key bound to {} there sends nothing, and the others are still the activity's;
 * - a press's holds and its release send what the press sent, though the layer changed since;
 * - a key's long press, and its short press told apart after the double press window, are those
 *   of the layer the key went down in;
 * - a layer_toggle that names a layer turns that one over, also as a long press;
 * - when hub_rf does not answer, the keys are still those of the layer it wrote, and a toggle
 *   sends nothing;
 * - when hub_rf is gone (nothing listens on its port) and left a layer on in its file, the toggle
 *   sends nothing and the keys are the activity's from then on, until hub_rf writes again;
 * - a toggle hub_rf answers late (it was busy with another request) sends its "on" or "off" once
 *   hub_rf has turned the layer, and nothing when hub_rf then refuses or never turns it: the
 *   wait ends after LAYER_LATE_MAX_MS;
 * - a layer is off from the moment an activity switch begins, before hub_rf has written so.
 *
 * Then the remote's own, for a map without "layerSlot": the same keys, with no hub_rf asked. It
 * goes off when an activity switch begins, one that ends in the same activity included, and does
 * not come on during one (a Help re-send, which says "starting" too, is none).
 *
 * hub_daemon is a listener on 127.0.0.1:DAEMON_PORT that keeps every /api/ir-send body, and
 * hub_rf one on RF_API_PORT that answers /api/rf/layer as rf_api.c does and writes the file as
 * rf_keymap.c does (tests/test_rf_keymap_layer.c checks the real one's lines). */
#define TEST_DIR "/tmp/hng_bt_remote_layer_test"
#define DAEMON_PORT 9695
#define RF_API_PORT 9696
#define ACTIVITY_TARGET_FILE TEST_DIR "/activity_target"
#define ACTIVITY_NOW_FILE TEST_DIR "/no_such_file"
#define ACTIVITY_STATE_FILE TEST_DIR "/activity_state"
#define ACTIVITY_SWITCHES_FILE TEST_DIR "/activity_switches"
#define RF_LAYER_FILE TEST_DIR "/rf_layers"
#define LAYER_LATE_MAX_MS 2000 /* 5000 on the Hub */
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
/* BTstack's events in a layout of the tests' own (as test_bt_remote_hold.c): [0] type, [1] subevent, [2..3] length,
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

static int s_fail;
#define CHECK(cond, ...) do { if (!(cond)) { printf("[-] FAIL: " __VA_ARGS__); printf("\n"); s_fail = 1; } else { printf("  ok  " __VA_ARGS__); printf("\n"); } } while (0)

static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;

static int accept_on(int port) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_port = htons((uint16_t)port);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(fd, (struct sockaddr *)&a, sizeof(a)) != 0 || listen(fd, 16) != 0) {
        printf("[-] FAIL: cannot listen on %d\n", port);
        exit(1);
    }
    return fd;
}

/* ---- hub_daemon: the IR sends, as "press:3/Green" ---- */
static int s_daemon_fd = -1;
static char s_sent[2048];
static char s_last_event[512]; /* the last key press's event body */
static char s_last_release[512]; /* and the last release's */

static void *daemon_listener(void *arg) {
    (void)arg;
    for (;;) {
        int c = accept(s_daemon_fd, NULL, NULL);
        if (c < 0) return NULL;
        char buf[1024];
        size_t got = 0;
        ssize_t n;
        while (got < sizeof(buf) - 1 && (n = read(c, buf + got, sizeof(buf) - 1 - got)) > 0) got += (size_t)n;
        buf[got] = '\0';
        close(c);
        const char *b = strstr(buf, "\r\n\r\n");
        if (b && strncmp(buf, "POST /api/button-press ", 23) == 0 && strstr(b, "\"action\":\"press\"")) {
            pthread_mutex_lock(&s_lock);
            snprintf(s_last_event, sizeof(s_last_event), "%s", b + 4);
            pthread_mutex_unlock(&s_lock);
            continue;
        }
        if (b && strncmp(buf, "POST /api/button-press ", 23) == 0 && strstr(b, "\"action\":\"release\"")) {
            pthread_mutex_lock(&s_lock);
            snprintf(s_last_release, sizeof(s_last_release), "%s", b + 4);
            pthread_mutex_unlock(&s_lock);
            continue;
        }
        if (strncmp(buf, "POST /api/ir-send ", 18) != 0 || !b) continue;
        char dev[16] = "", cmd[32] = "", act[16] = "";
        const char *d = strstr(b, "\"deviceId\":\""), *c2 = strstr(b, "\"command\":\""), *a = strstr(b, "\"action\":\"");
        if (d) sscanf(d + 12, "%15[^\"]", dev);
        if (c2) sscanf(c2 + 11, "%31[^\"]", cmd);
        if (a) sscanf(a + 10, "%15[^\"]", act);
        pthread_mutex_lock(&s_lock);
        size_t l = strlen(s_sent);
        snprintf(s_sent + l, sizeof(s_sent) - l, "%s%s:%s/%s", l ? " " : "", act, dev, cmd);
        pthread_mutex_unlock(&s_lock);
    }
}

/* The IR sends since the last call */
static void sent(char *out, size_t len) {
    usleep(50000); /* each one is written before dispatch returns: wait for the reader */
    pthread_mutex_lock(&s_lock);
    snprintf(out, len, "%s", s_sent);
    s_sent[0] = '\0';
    pthread_mutex_unlock(&s_lock);
}

/* ---- hub_rf: slot 2's layer ---- */
static int s_rf_fd = -1;
static int s_rf_on;               /* slot 2's layer */
static char s_rf_act[32], s_rf_name[24];
static int s_rf_refuse;           /* a switch under way: on=1 leaves it off */
static int s_rf_silent;           /* hub_rf hung: it closes without an answer */
static int s_rf_slow_ms;          /* hub_rf busy: it comes to a request this much later */
static int s_rf_gets, s_rf_posts;
static int s_rf_conns;            /* every connection, whatever it asked */
static char s_rf_last_post[128];
static char s_activity[32] = "-1";

/* The layers' file as hub_rf writes it, under s_lock: slot 1's layer is on too, at the count 0 */
static void write_layers(void) {
    FILE *f = fopen(RF_LAYER_FILE ".tmp", "w");
    if (!f) exit(2);
    fprintf(f, "1 0 1\n");
    if (s_rf_on) fprintf(f, "2 %lu %s%s%s\n", read_activity_switches(), s_rf_act, s_rf_name[0] ? " " : "", s_rf_name);
    fclose(f);
    rename(RF_LAYER_FILE ".tmp", RF_LAYER_FILE);
}

static void *rf_listener(void *arg) {
    (void)arg;
    for (;;) {
        int c = accept(s_rf_fd, NULL, NULL);
        if (c < 0) return NULL;
        char buf[1024];
        ssize_t n = read(c, buf, sizeof(buf) - 1);
        buf[n > 0 ? n : 0] = '\0';
        pthread_mutex_lock(&s_lock);
        s_rf_conns++;
        int slow_ms = s_rf_slow_ms;
        pthread_mutex_unlock(&s_lock);
        if (slow_ms) usleep((useconds_t)slow_ms * 1000);
        pthread_mutex_lock(&s_lock);
        if (s_rf_silent) {
            pthread_mutex_unlock(&s_lock);
            close(c);
            continue;
        }
        if (strncmp(buf, "GET /api/rf/layer ", 18) == 0) {
            s_rf_gets++;
        } else if (strncmp(buf, "POST /api/rf/layer?", 19) == 0) {
            s_rf_posts++;
            sscanf(buf + 5, "%127s", s_rf_last_post);
            /* as rf_keymap_layer_set(): a name the slot's map lacks changes nothing (only "tv" is
             * in it here), and off with a name turns off that layer only */
            char name[24] = "";
            const char *nm = strstr(s_rf_last_post, "&name=");
            if (nm) snprintf(name, sizeof(name), "%s", nm + 6);
            if (name[0] && strcmp(name, "tv") != 0) {
                ;
            } else if (strstr(buf, "slot=2&on=1") && !s_rf_refuse && strcmp(s_activity, "-1") != 0) {
                s_rf_on = 1;
                snprintf(s_rf_act, sizeof(s_rf_act), "%s", s_activity);
                snprintf(s_rf_name, sizeof(s_rf_name), "%s", name);
            } else if (strstr(buf, "slot=2&on=0") && name[0] && strcmp(name, s_rf_name) != 0) {
                ;
            } else if (strstr(buf, "slot=2&on=")) {
                s_rf_on = 0;
            }
            write_layers();
        }
        char res[512];
        snprintf(res, sizeof(res),
                 "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n"
                 "{\"ok\":true,\"slots\":[{\"slot\":1,\"on\":true,\"activity\":\"1\",\"name\":\"\"},"
                 "{\"slot\":2,\"on\":%s,\"activity\":\"%s\",\"name\":\"%s\"}]}",
                 s_rf_on ? "true" : "false", s_rf_on ? s_rf_act : "", s_rf_on ? s_rf_name : "");
        pthread_mutex_unlock(&s_lock);
        ssize_t w = write(c, res, strlen(res));
        (void)w;
        close(c);
    }
}

static void set_activity(const char *id) {
    snprintf(s_activity, sizeof(s_activity), "%s", id);
    FILE *f = fopen(CURRENT_ACT_FILE, "w");
    if (f) {
        fprintf(f, "%s\n", id);
        fclose(f);
    }
}

static void write_file(const char *path, const char *text) {
    FILE *f = fopen(path, "w");
    if (!f) exit(2);
    fprintf(f, "%s\n", text);
    fclose(f);
}

static void set_layer(int on, const char *act, const char *name) {
    pthread_mutex_lock(&s_lock);
    s_rf_on = on;
    snprintf(s_rf_act, sizeof(s_rf_act), "%s", act);
    snprintf(s_rf_name, sizeof(s_rf_name), "%s", name);
    write_layers();
    pthread_mutex_unlock(&s_lock);
}

static void set_rf(int *what, int v) {
    pthread_mutex_lock(&s_lock);
    *what = v;
    pthread_mutex_unlock(&s_lock);
}

static void key(const char *btn) {
    dispatch_button_event(&s_inputs[0], btn, 1);
    dispatch_button_event(&s_inputs[0], btn, 0);
}

static void counts(int *gets, int *posts) {
    pthread_mutex_lock(&s_lock);
    *gets = s_rf_gets;
    *posts = s_rf_posts;
    s_rf_gets = s_rf_posts = 0;
    pthread_mutex_unlock(&s_lock);
}

/* The connections hub_rf took since the last call */
static int conns(void) {
    pthread_mutex_lock(&s_lock);
    int n = s_rf_conns;
    s_rf_conns = 0;
    pthread_mutex_unlock(&s_lock);
    return n;
}

/* Lets ms go by, with the press timer (bt_remote.c's, for long and double presses) and the one
 * of a toggle hub_rf answers late running */
static void run_for(int ms) {
    for (int i = 0; i < ms / 10; i++) {
        usleep(10000);
        if (s_bt_kd_timer.armed) {
            s_bt_kd_timer.armed = false;
            s_bt_kd_timer.process(&s_bt_kd_timer);
        }
        if (s_layer_late_timer.armed) {
            s_layer_late_timer.armed = false;
            s_layer_late_timer.process(&s_layer_late_timer);
        }
    }
}

#define SAMSUNG_TOGGLE "{\"action\":\"layer_toggle\",\"on\":{\"deviceId\":\"3\",\"command\":\"Green\"},\"off\":{\"deviceId\":\"3\",\"command\":\"Blue\"}}"
#define TV_TOGGLE "{\"action\":\"layer_toggle\",\"layer\":\"tv\",\"on\":{\"deviceId\":\"3\",\"command\":\"Menu\"},\"off\":{\"deviceId\":\"3\",\"command\":\"Exit\"}}"
#define CMD_LONG(dev, c, ldev, lc) "{\"action\":\"device_cmd\",\"deviceId\":\"" dev "\",\"command\":\"" c "\",\"longPress\":" CMD(ldev, lc) "}"
#define CMD(dev, c) "{\"action\":\"device_cmd\",\"deviceId\":\"" dev "\",\"command\":\"" c "\"}"

int main(void) {
    mkdir(TEST_DIR, 0755);
    unlink(ACTIVITY_TARGET_FILE);
    unlink(ACTIVITY_STATE_FILE);
    unlink(ACTIVITY_SWITCHES_FILE);
    unlink(RF_LAYER_FILE);
    FILE *f = fopen(MAP_FILE, "w");
    if (!f) return 2;
    fprintf(f, "{\"layerSlot\":2,"
               "\"activities\":{"
               "\"1\":{\"up\":" CMD("2", "DirectionUp") ",\"red\":" CMD("2", "Red") ",\"vol_up\":" CMD("1", "VolumeUp")
               ",\"settings\":" SAMSUNG_TOGGLE ",\"power\":{\"action\":\"activity_stop\"}"
               ",\"select\":" CMD_LONG("2", "Select", "2", "Options") ",\"back\":" CMD_LONG("2", "Back", "2", "Exit")
               ",\"yellow\":" CMD("2", "Yellow")
               ",\"home\":{\"action\":\"device_cmd\",\"deviceId\":\"2\",\"command\":\"Home\",\"longPress\":" TV_TOGGLE "}"
               ",\"menu\":" TV_TOGGLE ",\"input\":{\"action\":\"layer_toggle\",\"layer\":\"none\",\"on\":" CMD("3", "Green") "}},"
               "\"-1\":{\"settings\":" SAMSUNG_TOGGLE "}},"
               "\"layers\":{"
               "\"1\":{\"up\":" CMD("3", "DirectionUp") ",\"red\":{},\"yellow\":null"
               ",\"select\":" CMD_LONG("3", "Select", "3", "Tools")
               ",\"back\":{\"action\":\"device_cmd\",\"deviceId\":\"3\",\"command\":\"Back\",\"doublePress\":" CMD("3", "Exit") "}},"
               "\"tv\":{\"up\":" CMD("3", "DirectionUp") ",\"power\":" CMD("3", "PowerToggle") "}}}\n");
    fclose(f);

    s_daemon_fd = accept_on(DAEMON_PORT);
    s_rf_fd = accept_on(RF_API_PORT);
    pthread_t th1, th2;
    pthread_create(&th1, NULL, daemon_listener, NULL);
    pthread_create(&th2, NULL, rf_listener, NULL);
    s_inputs[0].wake_grace_active = s_inputs[1].wake_grace_active = false;

    char ir[2048];
    int gets, posts;
    set_activity("1");

    printf("-- no state from hub_rf yet (it has written no file): the activity's keys\n");
    key("up");
    sent(ir, sizeof(ir));
    CHECK(strcmp(ir, "press:2/DirectionUp release:2/DirectionUp") == 0, "Up goes to the Sky box: %s", ir);
    key("settings");
    sent(ir, sizeof(ir));
    CHECK(ir[0] == '\0', "the toggle sends nothing: %s", ir);
    CHECK(conns() == 0, "and hub_rf is not asked for either");
    set_layer(0, "", ""); /* hub_rf starts: its file, slot 2's layer off */

    printf("-- the layer off: the activity's keys\n");
    key("up");
    sent(ir, sizeof(ir));
    CHECK(strcmp(ir, "press:2/DirectionUp release:2/DirectionUp") == 0, "Up goes to the Sky box (slot 1's layer is not this remote's): %s", ir);
    key("vol_up");
    sent(ir, sizeof(ir));
    CHECK(strcmp(ir, "press:1/VolumeUp release:1/VolumeUp") == 0, "Vol+ goes to the amp: %s", ir);
    CHECK(conns() == 0, "no request to hub_rf for a key, also one a layer binds (Up)");

    printf("-- two inputs at once: each key's release and long press is its own\n");
    dispatch_button_event(&s_inputs[0], "up", 1);
    dispatch_button_event(&s_inputs[1], "red", 1);
    dispatch_button_event(&s_inputs[0], "up", 2);
    dispatch_button_event(&s_inputs[0], "up", 0);
    dispatch_button_event(&s_inputs[1], "red", 0);
    sent(ir, sizeof(ir));
    CHECK(strcmp(ir, "press:2/DirectionUp press:2/Red hold:2/DirectionUp release:2/DirectionUp release:2/Red") == 0,
          "a key held on one goes on through a press on the other: %s", ir);
    dispatch_button_event(&s_inputs[0], "select", 1);
    dispatch_button_event(&s_inputs[1], "select", 1);
    dispatch_button_event(&s_inputs[1], "select", 0);
    sent(ir, sizeof(ir));
    CHECK(strcmp(ir, "tap:2/Select") == 0, "a short press on one, the same key still down on the other: %s", ir);
    run_for(KD_DEFAULT_LONG_MS + 100);
    dispatch_button_event(&s_inputs[0], "select", 0);
    sent(ir, sizeof(ir));
    CHECK(strcmp(ir, "press:2/Options release:2/Options") == 0, "whose long press comes all the same: %s", ir);
    conns();

    printf("-- the toggle turns the layer on and sends \"on\"\n");
    key("settings");
    sent(ir, sizeof(ir));
    counts(&gets, &posts);
    CHECK(strcmp(ir, "press:3/Green release:3/Green") == 0, "Green to the Samsung: %s", ir);
    CHECK(posts == 1 && gets == 0 && strstr(s_rf_last_post, "slot=2&on=1") && s_rf_on,
          "hub_rf turned slot 2's layer on, asked once: %s (%d GET, %d POST)", s_rf_last_post, gets, posts);
    conns();

    printf("-- the layer on: its keys first\n");
    key("up");
    sent(ir, sizeof(ir));
    CHECK(strcmp(ir, "press:3/DirectionUp release:3/DirectionUp") == 0, "Up goes to the Samsung: %s", ir);
    CHECK(conns() == 0, "read from hub_rf's file, with no request");
    key("red");
    sent(ir, sizeof(ir));
    CHECK(ir[0] == '\0', "Red, {} in the layer, sends nothing: %s", ir);
    key("vol_up");
    sent(ir, sizeof(ir));
    CHECK(strcmp(ir, "press:1/VolumeUp release:1/VolumeUp") == 0, "Vol+, not in the layer, is still the amp's: %s", ir);

    printf("-- a press keeps what it sent, though the layer goes off meanwhile\n");
    dispatch_button_event(&s_inputs[0], "up", 1);
    set_layer(0, "", "");
    dispatch_button_event(&s_inputs[0], "up", 2);
    dispatch_button_event(&s_inputs[0], "up", 0);
    sent(ir, sizeof(ir));
    CHECK(strcmp(ir, "press:3/DirectionUp hold:3/DirectionUp release:3/DirectionUp") == 0,
          "press, hold and release all go to the Samsung: %s", ir);
    key("up");
    sent(ir, sizeof(ir));
    CHECK(strcmp(ir, "press:2/DirectionUp release:2/DirectionUp") == 0, "the next press is the Sky box's: %s", ir);

    printf("-- the toggle turns the layer off and sends \"off\"\n");
    set_layer(1, "1", "");
    counts(&gets, &posts);
    key("settings");
    sent(ir, sizeof(ir));
    counts(&gets, &posts);
    CHECK(strcmp(ir, "press:3/Blue release:3/Blue") == 0, "Blue to the Samsung: %s", ir);
    CHECK(posts == 1 && gets == 0 && strstr(s_rf_last_post, "slot=2&on=0") && !s_rf_on, "hub_rf turned it off: %s", s_rf_last_post);
    CHECK(strstr(s_last_event, "\"button\":\"settings\"") && strstr(s_last_event, "\"deviceId\":\"3\"") &&
          strstr(s_last_event, "\"command\":\"Blue\"") && strstr(s_last_event, "\"source\":\"bt_remote\""),
          "its event names the key and the command it sent: %s", s_last_event);

    printf("-- a named layer (a device's menus)\n");
    set_layer(1, "1", "tv");
    key("power");
    sent(ir, sizeof(ir));
    CHECK(strcmp(ir, "press:3/PowerToggle release:3/PowerToggle") == 0, "the layer binds Power: %s", ir);
    key("red");
    sent(ir, sizeof(ir));
    CHECK(strcmp(ir, "press:2/Red release:2/Red") == 0, "Red, not in that layer, is the activity's: %s", ir);
    set_layer(0, "", "");

    printf("-- a key bound to null in the layer\n");
    set_layer(1, "1", "");
    key("yellow");
    sent(ir, sizeof(ir));
    CHECK(ir[0] == '\0', "Yellow, null in the layer, sends nothing: %s", ir);

    printf("-- a key with a long press: short\n");
    dispatch_button_event(&s_inputs[0], "select", 1);
    sent(ir, sizeof(ir));
    CHECK(ir[0] == '\0', "nothing while it may still be a long press: %s", ir);
    CHECK(strstr(s_last_event, "\"button\":\"select\"") && !strstr(s_last_event, "\"command\""),
          "its event has no command yet: %s", s_last_event);
    set_layer(0, "", "");
    dispatch_button_event(&s_inputs[0], "select", 0);
    sent(ir, sizeof(ir));
    CHECK(strcmp(ir, "tap:3/Select") == 0, "the layer's short press, though the layer went off meanwhile: %s", ir);
    key("select");
    sent(ir, sizeof(ir));
    CHECK(strcmp(ir, "tap:2/Select") == 0, "the next one is the activity's: %s", ir);

    printf("-- a key with a long press: long\n");
    set_layer(1, "1", "");
    dispatch_button_event(&s_inputs[0], "select", 1);
    set_layer(0, "", "");
    counts(&gets, &posts);
    run_for(600);
    dispatch_button_event(&s_inputs[0], "select", 2);
    dispatch_button_event(&s_inputs[0], "select", 0);
    sent(ir, sizeof(ir));
    counts(&gets, &posts);
    CHECK(strcmp(ir, "press:3/Tools hold:3/Tools release:3/Tools") == 0,
          "the layer's long press, its hold and its release: %s", ir);
    CHECK(gets == 0 && posts == 0, "hub_rf not asked again for it: %d GET, %d POST", gets, posts);
    CHECK(strstr(s_last_release, "\"button\":\"select\"") && strstr(s_last_release, "\"command\":\"Tools\""),
          "the release's event names what the long press sent: %s", s_last_release);

    printf("-- a key with a double press in the layer, a long one in the activity\n");
    set_layer(1, "1", "");
    key("back");
    set_layer(0, "", "");
    sent(ir, sizeof(ir));
    CHECK(ir[0] == '\0', "nothing while a second press may come: %s", ir);
    run_for(400);
    sent(ir, sizeof(ir));
    CHECK(strcmp(ir, "tap:3/Back") == 0, "then the layer's short press, though the layer went off: %s", ir);
    set_layer(1, "1", "");
    key("back");
    key("back");
    sent(ir, sizeof(ir));
    CHECK(strcmp(ir, "press:3/Exit release:3/Exit") == 0, "twice: the layer's double press: %s", ir);
    set_layer(0, "", "");

    printf("-- a toggle that names a layer\n");
    key("menu");
    sent(ir, sizeof(ir));
    CHECK(strcmp(ir, "press:3/Menu release:3/Menu") == 0 && s_rf_on && strcmp(s_rf_name, "tv") == 0,
          "on: %s (%s)", ir, s_rf_last_post);
    key("menu");
    sent(ir, sizeof(ir));
    CHECK(strcmp(ir, "press:3/Exit release:3/Exit") == 0 && !s_rf_on, "off: %s (%s)", ir, s_rf_last_post);
    set_layer(1, "1", "");
    key("menu");
    sent(ir, sizeof(ir));
    CHECK(strcmp(ir, "press:3/Menu release:3/Menu") == 0 && s_rf_on && strcmp(s_rf_name, "tv") == 0,
          "with the activity's own layer on, it turns to the named one: %s", ir);
    set_layer(1, "1", "");
    key("input");
    sent(ir, sizeof(ir));
    CHECK(ir[0] == '\0' && s_rf_on && !s_rf_name[0], "a layer the slot's map lacks: nothing sent, the layer as it was: %s", ir);
    set_layer(0, "", "");

    printf("-- a toggle as a long press\n");
    key("home");
    sent(ir, sizeof(ir));
    CHECK(strcmp(ir, "tap:2/Home") == 0 && !s_rf_on, "short: the key's own command: %s", ir);
    dispatch_button_event(&s_inputs[0], "home", 1);
    run_for(600);
    dispatch_button_event(&s_inputs[0], "home", 2);
    dispatch_button_event(&s_inputs[0], "home", 2);
    dispatch_button_event(&s_inputs[0], "home", 0);
    sent(ir, sizeof(ir));
    CHECK(strcmp(ir, "press:3/Menu hold:3/Menu hold:3/Menu release:3/Menu") == 0 && s_rf_on,
          "long: the layer turns once, however long it is held: %s", ir);
    set_layer(0, "", "");

    printf("-- a key down when the activity changes\n");
    dispatch_button_event(&s_inputs[0], "up", 1);
    set_activity("2");
    dispatch_button_event(&s_inputs[0], "up", 2);
    dispatch_button_event(&s_inputs[0], "up", 0);
    sent(ir, sizeof(ir));
    CHECK(strcmp(ir, "press:2/DirectionUp hold:2/DirectionUp release:2/DirectionUp") == 0,
          "its hold and its release go where its press went: %s", ir);
    dispatch_button_event(&s_inputs[0], "up", 1);
    set_activity("1");
    dispatch_button_event(&s_inputs[0], "up", 2);
    dispatch_button_event(&s_inputs[0], "up", 0);
    sent(ir, sizeof(ir));
    CHECK(ir[0] == '\0', "a key not mapped at its press sends nothing while held, though the new activity maps it: %s", ir);

    printf("-- the layer does not come on\n");
    pthread_mutex_lock(&s_lock);
    s_rf_refuse = 1;
    pthread_mutex_unlock(&s_lock);
    key("settings");
    sent(ir, sizeof(ir));
    CHECK(ir[0] == '\0' && !s_rf_on, "hub_rf refused (a switch under way): nothing sent: %s", ir);
    pthread_mutex_lock(&s_lock);
    s_rf_refuse = 0;
    pthread_mutex_unlock(&s_lock);
    set_activity("-1");
    counts(&gets, &posts);
    key("settings");
    sent(ir, sizeof(ir));
    counts(&gets, &posts);
    CHECK(ir[0] == '\0' && posts == 0, "no activity: no layer asked for, nothing sent: %s (%d POST)", ir, posts);
    CHECK(strstr(s_last_event, "\"button\":\"settings\"") && !strstr(s_last_event, "\"command\""),
          "a key that sent nothing has an event without a command: %s", s_last_event);
    set_activity("1");

    printf("-- hub_rf does not answer\n");
    set_layer(1, "1", "");
    set_rf(&s_rf_silent, 1);
    conns();
    key("up");
    sent(ir, sizeof(ir));
    CHECK(strcmp(ir, "press:3/DirectionUp release:3/DirectionUp") == 0 && conns() == 0,
          "Up is still the layer's, as hub_rf wrote it, with no request: %s", ir);
    key("settings");
    run_for(200);
    sent(ir, sizeof(ir));
    CHECK(ir[0] == '\0', "the toggle sends nothing: %s", ir);
    set_rf(&s_rf_silent, 0);
    set_layer(0, "", "");

    printf("-- hub_rf is busy: it answers a toggle late\n");
    set_rf(&s_rf_slow_ms, 900);
    conns();
    key("up");
    key("up");
    sent(ir, sizeof(ir));
    CHECK(strcmp(ir, "press:2/DirectionUp release:2/DirectionUp press:2/DirectionUp release:2/DirectionUp") == 0 && conns() == 0,
          "a key a layer binds does not wait for it: no request: %s", ir);
    key("settings"); /* waits 400 ms for the answer, which comes after 900 */
    sent(ir, sizeof(ir));
    CHECK(ir[0] == '\0' && !s_rf_on, "the toggle sends nothing while hub_rf has not turned the layer: %s", ir);
    key("up");
    sent(ir, sizeof(ir));
    CHECK(strcmp(ir, "press:2/DirectionUp release:2/DirectionUp") == 0, "Up is the activity's until then: %s", ir);
    run_for(1000);
    sent(ir, sizeof(ir));
    counts(&gets, &posts);
    CHECK(strcmp(ir, "tap:3/Green") == 0 && s_rf_on && posts == 1,
          "once hub_rf has turned it on, the toggle's \"on\" is sent, once: %s (%d POST)", ir, posts);
    key("up");
    sent(ir, sizeof(ir));
    CHECK(strcmp(ir, "press:3/DirectionUp release:3/DirectionUp") == 0, "and Up is the layer's: %s", ir);
    key("settings");
    run_for(1000);
    sent(ir, sizeof(ir));
    CHECK(strcmp(ir, "tap:3/Blue") == 0 && !s_rf_on, "off the same way, with its \"off\": %s", ir);
    set_rf(&s_rf_refuse, 1);
    key("settings");
    run_for(1000);
    sent(ir, sizeof(ir));
    CHECK(ir[0] == '\0' && !s_rf_on, "a late answer that refuses (a switch under way): nothing sent: %s", ir);
    set_rf(&s_rf_refuse, 0);
    set_rf(&s_rf_slow_ms, 0);
    key("settings");
    run_for(200);
    sent(ir, sizeof(ir));
    CHECK(strcmp(ir, "press:3/Green release:3/Green") == 0 && s_rf_on,
          "the next toggle, answered in time, sends its own \"on\" and nothing of the refused one: %s", ir);

    printf("-- hub_rf never turns the layer of a late toggle: the wait is given up\n");
    set_layer(0, "", "");
    set_rf(&s_rf_refuse, 1);
    set_rf(&s_rf_slow_ms, 900);
    key("settings");
    CHECK(s_layer_late.slot == 2 && s_layer_late_timer.armed, "the toggle waits for hub_rf's file");
    run_for(1000);
    CHECK(s_layer_late.slot == 2 && s_layer_late_timer.armed, "and still does before LAYER_LATE_MAX_MS");
    run_for(LAYER_LATE_MAX_MS - 1000 + 300);
    sent(ir, sizeof(ir));
    CHECK(ir[0] == '\0' && s_layer_late.slot == 0 && !s_layer_late_timer.armed && !s_layer_late_timer_active,
          "after it nothing was sent, and no timer is left: %s", ir);
    set_rf(&s_rf_refuse, 0);
    set_rf(&s_rf_slow_ms, 0);
    set_layer(1, "1", "");
    run_for(300);
    sent(ir, sizeof(ir));
    CHECK(ir[0] == '\0' && !s_layer_late_timer.armed, "a layer turned on afterwards sends nothing of that toggle: %s", ir);

    printf("-- hub_rf is gone and left the layer on in its file\n");
    shutdown(s_rf_fd, SHUT_RDWR); /* nothing listens on its port any more */
    pthread_join(th2, NULL);
    close(s_rf_fd);
    key("up");
    sent(ir, sizeof(ir));
    CHECK(strcmp(ir, "press:3/DirectionUp release:3/DirectionUp") == 0, "until a toggle asks, Up is the layer's: %s", ir);
    key("settings");
    sent(ir, sizeof(ir));
    CHECK(ir[0] == '\0', "the toggle finds no hub_rf and sends nothing: %s", ir);
    key("up");
    key("settings");
    key("up");
    sent(ir, sizeof(ir));
    CHECK(strcmp(ir, "press:2/DirectionUp release:2/DirectionUp press:2/DirectionUp release:2/DirectionUp") == 0,
          "the layer it left is dropped: Up is the activity's, and stays so: %s", ir);
    s_rf_fd = accept_on(RF_API_PORT); /* hub_rf is back: it writes every layer off */
    pthread_create(&th2, NULL, rf_listener, NULL);
    set_layer(0, "", "");
    counts(&gets, &posts);
    key("settings");
    sent(ir, sizeof(ir));
    counts(&gets, &posts);
    CHECK(strcmp(ir, "press:3/Green release:3/Green") == 0 && posts == 1 && s_rf_on,
          "once hub_rf is back and has written, the toggle turns the layer on: %s (%d POST)", ir, posts);
    key("up");
    sent(ir, sizeof(ir));
    CHECK(strcmp(ir, "press:3/DirectionUp release:3/DirectionUp") == 0, "and Up is the layer's: %s", ir);

    printf("-- an activity switch begins: the layer is off before hub_rf has written so\n");
    write_file(ACTIVITY_SWITCHES_FILE, "1"); /* hub_rf's file still has the layer, at the count 0 */
    conns();
    key("up");
    sent(ir, sizeof(ir));
    CHECK(strcmp(ir, "press:2/DirectionUp release:2/DirectionUp") == 0 && conns() == 0,
          "Up is the activity's, with no request: %s", ir);
    counts(&gets, &posts);
    key("settings");
    sent(ir, sizeof(ir));
    counts(&gets, &posts);
    CHECK(strcmp(ir, "press:3/Green release:3/Green") == 0 && posts == 1 && strstr(s_rf_last_post, "slot=2&on=1"),
          "and the toggle turns it on again, not off: %s (%s)", ir, s_rf_last_post);
    key("up");
    sent(ir, sizeof(ir));
    CHECK(strcmp(ir, "press:3/DirectionUp release:3/DirectionUp") == 0, "on in this run of the activity: %s", ir);
    dispatch_button_event(&s_inputs[0], "home", 1);
    write_file(ACTIVITY_SWITCHES_FILE, "2");
    set_activity("2");
    counts(&gets, &posts);
    run_for(600);
    dispatch_button_event(&s_inputs[0], "home", 0);
    sent(ir, sizeof(ir));
    counts(&gets, &posts);
    CHECK(ir[0] == '\0' && posts == 0, "a long press whose activity was switched while it was down turns nothing: %s (%d POST)", ir, posts);
    set_activity("1");
    unlink(ACTIVITY_SWITCHES_FILE);
    set_layer(0, "", "");

    printf("-- the remote's own layer (no layerSlot): on and off\n");
    f = fopen(MAP_FILE, "w");
    if (!f) return 2;
    fprintf(f, "{\"activities\":{"
               "\"1\":{\"up\":" CMD("2", "DirectionUp") ",\"red\":" CMD("2", "Red") ",\"vol_up\":" CMD("1", "VolumeUp")
               ",\"settings\":" SAMSUNG_TOGGLE ",\"menu\":" TV_TOGGLE
               ",\"home\":{\"action\":\"device_cmd\",\"deviceId\":\"2\",\"command\":\"Home\",\"longPress\":" SAMSUNG_TOGGLE "}"
               ",\"input\":{\"action\":\"layer_toggle\",\"layer\":\"none\",\"on\":" CMD("3", "Green") "}},"
               "\"2\":{\"settings\":" SAMSUNG_TOGGLE "},\"-1\":{\"settings\":" SAMSUNG_TOGGLE "}},"
               "\"layers\":{\"1\":{\"up\":" CMD("3", "DirectionUp") ",\"red\":{\"type\":\"none\",\"action\":\"none\"}},"
               "\"2\":{\"up\":" CMD("5", "DirectionUp") "},\"tv\":{\"up\":" CMD("4", "DirectionUp") "}}}\n");
    fclose(f);
    bt_remote_invalidate_map();
    set_layer(1, "1", ""); /* the RF slot's layer is on: this remote does not share it */
    write_file(ACTIVITY_SWITCHES_FILE, "4");
    counts(&gets, &posts);
    key("up");
    sent(ir, sizeof(ir));
    CHECK(strcmp(ir, "press:2/DirectionUp release:2/DirectionUp") == 0, "off: the activity's key: %s", ir);
    key("settings");
    sent(ir, sizeof(ir));
    CHECK(strcmp(ir, "press:3/Green release:3/Green") == 0, "the toggle turns it on and sends \"on\": %s", ir);
    key("up");
    key("vol_up");
    sent(ir, sizeof(ir));
    CHECK(strcmp(ir, "press:3/DirectionUp release:3/DirectionUp press:1/VolumeUp release:1/VolumeUp") == 0,
          "on: its keys first, the others still the activity's: %s", ir);
    key("red");
    sent(ir, sizeof(ir));
    CHECK(ir[0] == '\0', "a key bound to nothing in it sends nothing: %s", ir);
    dispatch_button_event(&s_inputs[0], "settings", 1);
    dispatch_button_event(&s_inputs[0], "settings", 2);
    dispatch_button_event(&s_inputs[0], "settings", 0);
    sent(ir, sizeof(ir));
    CHECK(strcmp(ir, "press:3/Blue hold:3/Blue release:3/Blue") == 0, "held, the toggle turns it off once: %s", ir);
    key("up");
    sent(ir, sizeof(ir));
    CHECK(strcmp(ir, "press:2/DirectionUp release:2/DirectionUp") == 0, "off again: %s", ir);

    printf("-- its named layers\n");
    key("menu");
    key("up");
    sent(ir, sizeof(ir));
    CHECK(strcmp(ir, "press:3/Menu release:3/Menu press:4/DirectionUp release:4/DirectionUp") == 0, "on by name: %s", ir);
    key("settings");
    sent(ir, sizeof(ir));
    CHECK(strcmp(ir, "press:3/Blue release:3/Blue") == 0, "a toggle without a name turns off whichever is on: %s", ir);
    key("settings");
    key("menu");
    key("up");
    sent(ir, sizeof(ir));
    CHECK(strcmp(ir, "press:3/Green release:3/Green press:3/Menu release:3/Menu press:4/DirectionUp release:4/DirectionUp") == 0,
          "from the activity's own layer to the named one: %s", ir);
    key("input");
    key("up");
    sent(ir, sizeof(ir));
    CHECK(strcmp(ir, "press:4/DirectionUp release:4/DirectionUp") == 0, "a layer the map lacks: nothing sent, the layer as it was: %s", ir);

    printf("-- an activity switch turns it off\n");
    write_file(ACTIVITY_SWITCHES_FILE, "5");
    key("up");
    sent(ir, sizeof(ir));
    CHECK(strcmp(ir, "press:2/DirectionUp release:2/DirectionUp") == 0, "also one that ends in the same activity: %s", ir);
    key("settings");
    write_file(ACTIVITY_SWITCHES_FILE, "6");
    set_activity("2");
    key("up");
    sent(ir, sizeof(ir));
    CHECK(strcmp(ir, "press:3/Green release:3/Green") == 0, "in the next activity its layer is off (Up is in no other entry): %s", ir);
    write_file(ACTIVITY_SWITCHES_FILE, "7");
    set_activity("1");
    key("up");
    sent(ir, sizeof(ir));
    CHECK(strcmp(ir, "press:2/DirectionUp release:2/DirectionUp") == 0, "back in the first one it is still off: %s", ir);

    printf("-- it does not come on during a switch\n");
    write_file(ACTIVITY_STATE_FILE, "starting");
    write_file(ACTIVITY_TARGET_FILE, "1");
    key("settings");
    key("up");
    sent(ir, sizeof(ir));
    CHECK(strcmp(ir, "press:2/DirectionUp release:2/DirectionUp") == 0, "the toggle sends nothing: %s", ir);
    unlink(ACTIVITY_TARGET_FILE);
    key("settings");
    key("up");
    sent(ir, sizeof(ir));
    CHECK(strcmp(ir, "press:3/Green release:3/Green press:3/DirectionUp release:3/DirectionUp") == 0,
          "a Help re-send (no target) is no switch: it comes on: %s", ir);
    key("settings");
    unlink(ACTIVITY_STATE_FILE);
    sent(ir, sizeof(ir));
    dispatch_button_event(&s_inputs[0], "home", 1);
    write_file(ACTIVITY_SWITCHES_FILE, "8");
    set_activity("2");
    run_for(600);
    dispatch_button_event(&s_inputs[0], "home", 0);
    key("up");
    sent(ir, sizeof(ir));
    CHECK(ir[0] == '\0', "a long press whose activity was switched while it was down turns nothing: %s", ir);
    set_activity("-1");
    key("settings");
    sent(ir, sizeof(ir));
    CHECK(ir[0] == '\0', "nor does a toggle with no activity: %s", ir);
    set_activity("1");
    counts(&gets, &posts);
    CHECK(gets == 0 && posts == 0 && s_rf_on, "hub_rf never asked, the RF slot's layer untouched: %d GET, %d POST", gets, posts);

    shutdown(s_daemon_fd, SHUT_RDWR);
    close(s_daemon_fd);
    shutdown(s_rf_fd, SHUT_RDWR);
    close(s_rf_fd);
    unlink(MAP_FILE);
    unlink(CURRENT_ACT_FILE);
    unlink(ACTIVITY_SWITCHES_FILE);
    unlink(RF_LAYER_FILE);
    if (s_fail) {
        printf("BLE remote key layer: FAILED\n");
        return 1;
    }
    printf("all BLE remote key layer checks passed\n");
    return 0;
}
