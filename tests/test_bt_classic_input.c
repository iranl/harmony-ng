/* A Classic HID remote as a Hub input (hub_btstack bt_classic_input.c), against the fake BTstack.
 *
 * Checks:
 *   - button names: the BLE remote's names for the keys both remotes have, the key's own name in
 *     lower case for the others, none for an unknown code
 *   - registration: the limited inquiry, a remote's class taken and another class or a known host
 *     not, the remote's PIN (from plugin pairing metadata), the connect, the saved address, the
 *     status file's classic_input
 *   - reports: press, hold, a new key releasing the one before, release, a link that closes with
 *     a key down; reports of another link and of no known key are not keys
 *   - forget: the link dropped, the file gone, the address no longer exempt
 *   - forget while the registration connects: the link that opens later is still the remote's
 *     (not a new host) and is closed
 *   - a second remote registered while the first has a key down: that key is released, and the
 *     new remote's same key is a press, not a hold */
#define TEST_DIR "/tmp/hng_bt_classic_input_test"
#include "bt_fake_btstack.h"

/* bt_remote.c's dispatch_button_event: what the remote map would get */
static char s_events[16][32];
static int s_nevents;
static void on_button(const char *btn, int is_press) {
    if (s_nevents < 16) snprintf(s_events[s_nevents++], sizeof(s_events[0]), "%s %s",
                                 is_press == 1 ? "press" : is_press == 2 ? "hold" : "release", btn);
}

#include "../payload/source/hub_btstack/bt_state.c"
#include "../payload/source/hub_btstack/bt_paths.c"
#include "../payload/source/hub_btstack/bt_instance.c"
#include "../payload/source/bt_adapters.c"
#include "../payload/source/hub_btstack/bt_hid.c"
#include "../payload/source/hub_btstack/bt_hid_queue.c"
#include "../payload/source/hub_btstack/bt_cmd.c"
#include "../payload/source/hub_btstack/bt_reply.c"
#include "../payload/source/hub_btstack/bt_pairing.c"

static int s_fail;
#define CHECK(cond, ...) do { if (!(cond)) { printf("[-] FAIL: " __VA_ARGS__); printf("\n"); s_fail = 1; } else { printf("  ok  " __VA_ARGS__); printf("\n"); } } while (0)

static const uint8_t REMOTE[6] = {0x00, 0x11, 0x22, 0x33, 0x44, 0x55};
static const uint8_t OTHER[6] = {0x00, 0x66, 0x77, 0x88, 0x99, 0xAA};
#define REMOTE_CID 0x50 /* the fake's hid_device_connect */

static void report(uint16_t cid, uint8_t code, uint8_t down, bool *taken) {
    uint8_t r[PS3_REPORT_LEN] = {0xA1, 0x01, 0, 0, 0, code, 0xff, 0xff, 0xff, 0xff, 0xff, down, 5};
    *taken = bt_classic_input_report(cid, r, sizeof(r));
}

static bool event(int i, const char *want) {
    return i < s_nevents && strcmp(s_events[i], want) == 0;
}

static char *read_file(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) return NULL;
    static char buf[8192];
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    buf[n] = '\0';
    fclose(f);
    return buf;
}

/* ps3-bd-remote's manifest, as the plugin catalog publishes it */
static void load_plugin(void) {
    char path[512];
    const char *tail = strstr(__FILE__, "tests/test_bt_classic_input.c");
    snprintf(path, sizeof(path), "%.*stests/fixtures/ps3-bd-remote/manifest.json",
             tail ? (int)(tail - __FILE__) : 0, __FILE__);
    char *text = read_file(path);
    cJSON *m = text ? cJSON_Parse(text) : NULL;
    remote_input_t p;
    CHECK(m && remote_input_parse(m, &p), "ps3-bd-remote profile is valid");
    cJSON_Delete(m);
    CHECK(atomic_file_write(CLASSIC_INPUT_PATH, &p, sizeof(p)) == 0, "publish remote input");
}

static void test_names(void) {
    /* Oracle: all pre-plugin names, including the seven shared BLE aliases. */
    int count = 0;
    for (int code = 0; code < 256; code++) {
        const ps3_key_t *key = ps3_key_by_code(code);
        const char *name = bt_classic_input_button_name(code);
        if (!key) {
            CHECK(!name, "no additional keys");
            continue;
        }
        count++;
        const char *want = key->name;
        switch (code) {
            case 0x54: want = "up"; break;
            case 0x56: want = "down"; break;
            case 0x57: want = "left"; break;
            case 0x55: want = "right"; break;
            case 0x0b: want = "select"; break;
            case 0x5d: want = "back"; break;
            case 0x43: want = "home"; break;
        }
        CHECK(name && !strcasecmp(name, want), "legacy binding name retained");
    }
    CHECK(count == 51, "all 51 supported keys");
    printf("[-] button names\n");
    CHECK(strcmp(bt_classic_input_button_name(0x54), "up") == 0 && strcmp(bt_classic_input_button_name(0x57), "left") == 0,
          "the D-pad keeps the BLE remote's names");
    CHECK(strcmp(bt_classic_input_button_name(0x0b), "select") == 0 && strcmp(bt_classic_input_button_name(0x5d), "back") == 0 &&
          strcmp(bt_classic_input_button_name(0x43), "home") == 0, "Enter, BACK (Circle) and PS are select, back and home");
    CHECK(strcmp(bt_classic_input_button_name(0x0e), "return") == 0, "RETURN, a disc menu key, is return, not back");
    CHECK(strcmp(bt_classic_input_button_name(0x00), "1") == 0 && strcmp(bt_classic_input_button_name(0x09), "0") == 0, "digits are 0-9");
    CHECK(strcmp(bt_classic_input_button_name(0x32), "play") == 0 && strcmp(bt_classic_input_button_name(0x5c), "triangle") == 0 &&
          strcmp(bt_classic_input_button_name(0x1a), "topmenu") == 0, "other keys: their name in lower case");
    CHECK(bt_classic_input_button_name(0xfe) == NULL, "an unknown code has no name");
}

static void test_register(void) {
    printf("[-] registration\n");
    reset_calls();
    bt_classic_input_init(on_button);
    CHECK(!bt_classic_input_is_ours(REMOTE) && strcmp(bt_classic_input_addr_str(), "") == 0, "init: no remote yet");
    bt_classic_input_pair_start();
    CHECK(count_calls("inquiry_start 8 lap 9e8b00") == 1 && bt_classic_input_pairing(), "pair: a limited (LIAC) inquiry starts");
    CHECK(!bt_classic_input_is_ours(REMOTE) && !bt_classic_input_is_ours(OTHER),
          "is_ours is false for unfound addresses before inquiry_result");
    bt_classic_input_inquiry_result(OTHER, 0x002540);
    CHECK(!bt_classic_input_is_ours(OTHER), "a keyboard's class is not taken");
    memcpy(g_hosts[0].addr, OTHER, 6);
    bt_classic_input_inquiry_result(OTHER, 0x00250C);
    CHECK(!bt_classic_input_is_ours(OTHER), "nor a host the Hub knows");
    memset(g_hosts[0].addr, 0, 6);
    bt_classic_input_inquiry_result(REMOTE, 0x00250C);
    CHECK(bt_classic_input_is_ours(REMOTE) && count_calls("inquiry_stop") == 1, "a matching remote class is: the inquiry stops");
    CHECK(!bt_classic_input_is_ours(OTHER), "is_ours stays false for a different address after inquiry_result");
    CHECK(bt_classic_input_pin_request(REMOTE) && count_calls("pin_response 00:11:22:33:44:55 0000") == 1,
          "the remote's PIN request gets the plugin's pairing PIN");
    CHECK(!bt_classic_input_pin_request(OTHER), "another device's PIN request is not the remote's");
    bt_classic_input_inquiry_complete();
    CHECK(count_calls("hid_device_connect 55") == 1, "the inquiry's end connects the remote");
    CHECK(bt_classic_input_on_opened(0, REMOTE_CID, REMOTE), "its link is the remote's, not a host's");
    CHECK(!bt_classic_input_pairing() && bt_classic_input_connected() && strcmp(bt_classic_input_addr_str(), "00:11:22:33:44:55") == 0,
          "registered and connected");
    char *saved = read_file(CLASSIC_INPUT_FILE);
    CHECK(saved && strncmp(saved, "00:11:22:33:44:55", 17) == 0, "the address is saved");
    CHECK(!bt_classic_input_on_opened(0, 0x51, OTHER), "another device's link is left to the host code");
    char *st = read_file(STATUS_FILE);
    cJSON *status = cJSON_Parse(st);
    cJSON *ci = cJSON_GetObjectItemCaseSensitive(status, "classic_input");
    CHECK(input_string_is(ci, "addr", "00:11:22:33:44:55") &&
          cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(ci, "connected")) &&
          cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(ci, "pairing")) &&
          cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(ci, "scoped_mapping")),
          "the status file advertises independent classic_input bindings on the paired remote");
    cJSON_Delete(status);
}

static void test_reports(void) {
    printf("[-] reports\n");
    bool taken = false;
    s_nevents = 0;
    report(REMOTE_CID, 0x54, 1, &taken);
    CHECK(taken && s_nevents == 1 && event(0, "press up"), "a key down is a press");
    report(REMOTE_CID, 0x54, 1, &taken);
    CHECK(s_nevents == 2 && event(1, "hold up"), "the same key again is a hold");
    report(REMOTE_CID, 0x0b, 1, &taken);
    CHECK(s_nevents == 4 && event(2, "release up") && event(3, "press select"), "a new key releases the one before");
    report(REMOTE_CID, 0xff, 0, &taken);
    CHECK(taken && s_nevents == 5 && event(4, "release select"), "the release report releases it");
    report(REMOTE_CID, 0xfe, 1, &taken);
    CHECK(taken && s_nevents == 5, "a report without a known key is no key (but still the remote's)");
    report(0x51, 0x54, 1, &taken);
    CHECK(!taken && s_nevents == 5, "another link's report is not the remote's");
    report(REMOTE_CID, 0x32, 1, &taken);
    CHECK(bt_classic_input_on_closed(REMOTE_CID) && s_nevents == 7 && event(6, "release play") && !bt_classic_input_connected(),
          "the link closing with a key down releases it");
    CHECK(!bt_classic_input_on_closed(0x51), "another link closing is not the remote's");
    report(REMOTE_CID, 0x54, 1, &taken);
    CHECK(!taken, "with its link down a stale cid is not the remote's");
    CHECK(bt_classic_input_on_opened(0, 0x52, REMOTE) && bt_classic_input_connected(), "the registered remote connects again on a key");
}

static void test_forget(void) {
    printf("[-] forget\n");
    reset_calls();
    bt_classic_input_forget();
    CHECK(count_calls("hid_device_disconnect 0052") == 1, "its link is dropped");
    CHECK(!bt_classic_input_is_ours(REMOTE) && strcmp(bt_classic_input_addr_str(), "") == 0 && access(CLASSIC_INPUT_FILE, F_OK) != 0,
          "the address is gone, and the file");
    char *st = read_file(STATUS_FILE);
    CHECK(st && !strstr(st, "classic_input"), "the status file has no classic_input");
    s_inquiry_rc = 1;
    bt_classic_input_pair_start();
    CHECK(!bt_classic_input_pairing(), "an inquiry that cannot start ends the registration");
}

static void register_remote(const uint8_t *addr, uint16_t cid) {
    bt_classic_input_pair_start();
    bt_classic_input_inquiry_result(addr, 0x00250C);
    bt_classic_input_inquiry_complete();
    bt_classic_input_on_opened(0, cid, addr);
}

static void test_forget_while_connecting(void) {
    printf("[-] forget while the registration connects\n");
    s_inquiry_rc = 0;
    reset_calls();
    bt_classic_input_pair_start();
    bt_classic_input_inquiry_result(REMOTE, 0x00250C);
    bt_classic_input_inquiry_complete();
    CHECK(count_calls("hid_device_connect 55") == 1, "the registration connects the remote");
    bt_classic_input_forget();
    CHECK(!bt_classic_input_pairing() && bt_classic_input_is_ours(REMOTE), "forget ends it, the link under way stays exempt");
    reset_calls();
    CHECK(bt_classic_input_on_opened(0, REMOTE_CID, REMOTE), "the link that opens is still the remote's, not a new host");
    CHECK(count_calls("hid_device_disconnect 0050") == 1, "and it is closed");
    CHECK(!bt_classic_input_is_ours(REMOTE) && !bt_classic_input_connected() && strcmp(bt_classic_input_addr_str(), "") == 0 &&
          access(CLASSIC_INPUT_FILE, F_OK) != 0, "nothing is registered");
}

static void test_replace_with_key_down(void) {
    printf("[-] a second remote while the first has a key down\n");
    bool taken = false;
    register_remote(REMOTE, REMOTE_CID);
    CHECK(bt_classic_input_connected() && strcmp(bt_classic_input_addr_str(), "00:11:22:33:44:55") == 0, "the first remote is registered");
    s_nevents = 0;
    report(REMOTE_CID, 0x54, 1, &taken);
    CHECK(s_nevents == 1 && event(0, "press up"), "its key is down");
    reset_calls();
    register_remote(OTHER, 0x51);
    CHECK(s_nevents == 2 && event(1, "release up"), "registering the second releases that key");
    CHECK(count_calls("hid_device_disconnect 0050") == 1 && strcmp(bt_classic_input_addr_str(), "00:66:77:88:99:AA") == 0,
          "the first remote's link is dropped, the second is registered");
    report(0x51, 0x54, 1, &taken);
    CHECK(taken && s_nevents == 3 && event(2, "press up"), "the second remote's same key is a press, not a hold");
    bt_classic_input_forget();
}

static void test_pairing_metadata(void) {
    printf("[-] the plugin's class and inquiry mode\n");
    remote_input_t next;
    CHECK(bt_classic_input_button_name(0x54) != NULL, "a profile is loaded");
    next = s_profile;
    next.cod = 0x0540;
    next.limited_inquiry = 0;
    CHECK(atomic_file_write(CLASSIC_INPUT_PATH, &next, sizeof(next)) == 0, "publish another class, general inquiry");
    reset_calls();
    bt_classic_input_pair_start();
    CHECK(count_calls("inquiry_start 8 lap 9e8b33") == 1, "pair: a general (GIAC) inquiry");
    bt_classic_input_inquiry_result(REMOTE, 0x00250C);
    CHECK(!bt_classic_input_is_ours(REMOTE), "a device of the class 0x050C is not this plugin's");
    bt_classic_input_inquiry_result(OTHER, 0x002540);
    CHECK(bt_classic_input_is_ours(OTHER), "one of the plugin's class is");
    bt_classic_input_forget();

    /* passthrough only with the BD Remote's own codes */
    CHECK(bt_classic_input_ps3_code("up") == 0x54, "ps3-bd: a key's code can be passed through");
    next.ps3_codes = 0;
    CHECK(atomic_file_write(CLASSIC_INPUT_PATH, &next, sizeof(next)) == 0, "publish another code space");
    CHECK(bt_classic_input_ps3_code("up") == -1 && bt_classic_input_button_code("up") == 0x54,
          "another code space: not passed through");
    load_plugin();
}

static void test_second_registration(void) {
    printf("[-] a second registration before anything is found\n");
    register_remote(REMOTE, REMOTE_CID);
    bt_classic_input_forget();
    CHECK(!bt_classic_input_is_ours(REMOTE), "the first remote is forgotten");
    bt_classic_input_pair_start();
    CHECK(bt_classic_input_pairing() && !bt_classic_input_is_ours(REMOTE),
          "its address is not exempt while the inquiry has found nothing");
    bt_classic_input_forget();
}

static void test_plugin_lifecycle(void) {
    bool taken = false;
    register_remote(REMOTE, REMOTE_CID);
    for (int code = 0; code < 256; code++) {
        const char *name = bt_classic_input_button_name(code);
        if (!name) continue;
        s_nevents = 0;
        report(REMOTE_CID, code, 1, &taken);
        report(REMOTE_CID, code, 1, &taken);
        report(REMOTE_CID, 0xff, 0, &taken);
        CHECK(taken && s_nevents == 3 && !strncmp(s_events[0], "press ", 6) &&
              !strcmp(s_events[0]+6, name) && !strncmp(s_events[1], "hold ", 5) &&
              !strcmp(s_events[1]+5, name) && !strncmp(s_events[2], "release ", 8) &&
              !strcmp(s_events[2]+8, name), "press, hold, release for every code");
    }
    s_nevents = 0;
    report(REMOTE_CID, 0x54, 1, &taken);
    unlink(CLASSIC_INPUT_PATH);
    bt_classic_input_poll();
    bt_classic_input_poll();
    CHECK(s_nevents == 2 && event(1, "release up") && !bt_classic_input_connected(), "stop releases once");
    CHECK(!bt_classic_input_is_ours(REMOTE) && read_file(CLASSIC_INPUT_FILE), "stop keeps pairing but revokes input");
    bt_classic_input_pair_start();
    CHECK(!bt_classic_input_pairing() && !bt_classic_input_button_name(0x54), "no pairing or mapping while disabled");
    load_plugin();
    CHECK(bt_classic_input_on_opened(0, REMOTE_CID, REMOTE) && bt_classic_input_connected(), "re-enable without pairing");
    CHECK(bt_classic_input_button_name(0x54) != NULL, "profile is loaded again");
    remote_input_t next = s_profile;
    next.key_offset = 6;
    next.keys[0].code = 0xfd;
    CHECK(atomic_file_write(CLASSIC_INPUT_PATH, &next, sizeof(next)) == 0, "replace plugin");
    uint8_t pkt[13] = {0xa1, 1, 0, 0, 0, 0x54, 0xfd, 0, 0, 0, 0, 1, 0};
    bt_classic_input_report(REMOTE_CID, pkt, 6);
    CHECK(s_nevents == 2, "short report ignored");
    bt_classic_input_report(REMOTE_CID, pkt, sizeof(pkt));
    CHECK(event(2, "press 1"), "new report layout and code loaded live");
    /* Empty PIN in pairing metadata means no automatic PIN reply */
    next.pin[0] = '\0';
    CHECK(atomic_file_write(CLASSIC_INPUT_PATH, &next, sizeof(next)) == 0, "publish no-pin profile");
    bt_classic_input_forget();
    bt_classic_input_pair_start();
    bt_classic_input_inquiry_result(REMOTE, 0x00250C);
    CHECK(!bt_classic_input_pin_request(REMOTE), "no PIN reply when plugin omits pairing.pin");
    bt_classic_input_forget();
    load_plugin();
    bt_classic_input_pair_start();
    bt_classic_input_inquiry_result(REMOTE, 0x00250C);
    bt_classic_input_inquiry_complete();
    unlink(CLASSIC_INPUT_PATH);
    bt_classic_input_poll();
    CHECK(!bt_classic_input_pairing() && bt_classic_input_on_opened(0, REMOTE_CID, REMOTE) &&
          !bt_classic_input_connected() && !read_file(CLASSIC_INPUT_FILE), "stop rejects a late pairing");
}

int main(void) {
    if (system("rm -rf " TEST_DIR) != 0) return 1;
    mkdir(TEST_DIR, 0755);
    load_plugin();
    test_names();
    test_register();
    test_reports();
    test_forget();
    test_forget_while_connecting();
    test_replace_with_key_down();
    test_pairing_metadata();
    test_second_registration();
    test_plugin_lifecycle();
    if (system("rm -rf " TEST_DIR) != 0) return 1;
    if (s_fail) { printf("[-] test_bt_classic_input: FAILED\n"); return 1; }
    printf("[-] test_bt_classic_input: all passed\n");
    return 0;
}
