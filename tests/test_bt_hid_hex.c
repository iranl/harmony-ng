/* hub_btstack bt_hid.c on the host, with BTstack and the rest of hub_btstack replaced by stubs
 * (their header guards are defined first, so the real headers are skipped). Checks the two hex
 * parsers:
 *   - send_host_named_key(): a key name that is not in the table was sent as a consumer usage as
 *     soon as it started with a hex digit ("Eject" -> 0x000E, "Connect" -> 0x000C) and reported as
 *     handled; only a full "0x..." number is a usage now.
 *   - parse_hex_bytes(): an odd last digit stepped over the end of the string and parsed what
 *     followed it ("a1010|a10100" with the '|' cut gave 6 bytes). */
#define HARMONY_BT_STATE_H
#define HARMONY_BT_PAIRING_H
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdint.h>
#include <stdbool.h>
#include <ctype.h>
#include <time.h>
#include <unistd.h>

#define UNUSED(x) (void)(x)
typedef uint8_t bd_addr_t[6];
typedef uint16_t hci_con_handle_t;
typedef struct btstack_timer_source {
    void (*process)(struct btstack_timer_source *ts);
    uint32_t timeout;
} btstack_timer_source_t;

#define MAX_HOST_CONNS 4
typedef struct {
    uint16_t hid_cid;
    hci_con_handle_t acl_handle;
    bd_addr_t addr;
    bool connected;
    bool manual_disconnect;
    char name[64];
    uint8_t pages;
    uint8_t paired_pages;
} host_conn_t;
#include "bt_pages.h"

host_conn_t g_hosts[MAX_HOST_CONNS];
int g_active_host_idx = 0;
bool g_host_reconnect_active = false;
unsigned long g_keys_sent = 0;
char g_pending_wake_btn[64];
time_t g_pending_wake_time;

static int s_reports;
static uint8_t s_last_report[32];
static int s_last_len;

void btstack_run_loop_add_timer(btstack_timer_source_t *ts) { UNUSED(ts); }
int btstack_run_loop_remove_timer(btstack_timer_source_t *ts) { UNUSED(ts); return 0; }
void btstack_run_loop_set_timer(btstack_timer_source_t *ts, uint32_t ms) { ts->timeout = ms; }
void btstack_run_loop_set_timer_handler(btstack_timer_source_t *ts, void (*h)(btstack_timer_source_t *)) { ts->process = h; }
uint8_t hid_device_send_interrupt_message(uint16_t cid, const uint8_t *msg, uint16_t len) {
    UNUSED(cid);
    s_reports++;
    s_last_len = len < sizeof(s_last_report) ? len : (int)sizeof(s_last_report);
    memcpy(s_last_report, msg, (size_t)s_last_len);
    return 0;
}
uint32_t btstack_run_loop_get_time_ms(void) { return 0; }
void hid_device_request_can_send_now_event(uint16_t cid) { UNUSED(cid); }
void log_msg(const char *msg) { UNUSED(msg); }

int is_null_bd_addr(const bd_addr_t addr) { UNUSED(addr); return 1; }
int get_pinned_host_target(bd_addr_t addr) { UNUSED(addr); return 0; }
uint16_t get_target_host_hid_cid(void) { return 0x41; }
uint8_t target_host_profile(void) { return 0; } /* every host a keyboard */
uint8_t target_host_pages(void) { return BT_PAGES_ALL; }
uint8_t host_pages_effective(const host_conn_t *h) { (void)h; return BT_PAGES_ALL; }
void start_host_reconnect(const bd_addr_t target, int max_attempts) { UNUSED(target); UNUSED(max_attempts); }
void try_connect_host(void) {}
void update_bthid_status(void) {}
void hub_bt_log_debug(const char *msg) { UNUSED(msg); }

#include "../payload/source/hub_btstack/bt_ps3.c"
#include "../payload/source/hub_btstack/bt_pages.c"
#include "../payload/source/hub_btstack/bt_hid.c"
#include "../payload/source/hub_btstack/bt_hid_queue.c"
#include "../payload/source/hub_btstack/bt_reply.c"

static int s_fail;
#define CHECK(cond, ...) do { if (!(cond)) { printf("[-] FAIL: " __VA_ARGS__); printf("\n"); s_fail = 1; } } while (0)

/* Start each case with no press pending, so a report count is this key's alone */
static void reset_reports(void) {
    g_host_pending_release_type = 0;
    g_host_pending_cid = 0;
    s_reports = 0;
}

static void check_unknown_name(const char *name) {
    reset_reports();
    bool handled = send_host_named_key(name);
    CHECK(!handled && s_reports == 0, "unknown key \"%s\": handled=%d, %d report(s) sent", name, handled, s_reports);
}

int main(void) {
    g_hosts[0].hid_cid = 0x41;
    g_hosts[0].connected = true;

    const char *unknown[] = {"Eject", "Clear", "Dvr", "Display", "Favorite", "AudioSelect", "F13",
                             "Connect", "Disconnect", "cafe", "0x", "0x12zz", "0x10000",
                             "HID:01:0082", "HID:07:0000", "HID:07:0100", "HID:0C:0400", "HID:0C", "G:HID 16 Bit:()(01000082)():1", "G:HID 16 Bit:()():1"};
    for (size_t i = 0; i < sizeof(unknown) / sizeof(unknown[0]); i++) check_unknown_name(unknown[i]);

    /* An explicit usage still works */
    reset_reports();
    bool handled = send_host_named_key("0x00E9");
    CHECK(handled && s_reports == 1 && s_last_len == 4 && s_last_report[1] == 0x02 &&
          s_last_report[2] == 0xE9 && s_last_report[3] == 0x00,
          "\"0x00E9\" must be sent as consumer usage 0x00E9 (handled=%d, reports=%d)", handled, s_reports);
    /* The code of a saved command, as the web UIs' Test button sends it */
    reset_reports();
    CHECK(send_host_named_key("HID:0C:00E9") && s_reports == 1 && s_last_report[1] == 0x02 && s_last_report[2] == 0xE9,
          "\"HID:0C:00E9\" must be consumer 0x00E9");
    reset_reports();
    CHECK(send_host_named_key("HID:07:0036") && s_reports == 1 && s_last_report[1] == 0x01 && s_last_report[4] == 0x36,
          "\"HID:07:0036\" must be the comma key");
    reset_reports();
    CHECK(send_host_named_key("G:HID 16 Bit:()(0C000223)():1") && s_reports == 1 && s_last_report[1] == 0x02 &&
          s_last_report[2] == 0x23 && s_last_report[3] == 0x02, "the stock form of consumer 0x0223");
    /* text after the usage is ignored, as hub_daemon always did */
    reset_reports();
    CHECK(send_host_named_key("HID:0C:E9x") && s_reports == 1 && s_last_report[1] == 0x02 && s_last_report[2] == 0xE9,
          "\"HID:0C:E9x\" must be consumer 0x00E9");
    reset_reports();
    CHECK(send_host_named_key("HID:07:0036 extra") && s_reports == 1 && s_last_report[1] == 0x01 && s_last_report[4] == 0x36,
          "\"HID:07:0036 extra\" must be the comma key");
    /* A known name is unchanged */
    reset_reports();
    CHECK(send_host_named_key("VolumeUp") && s_reports == 1 && s_last_report[2] == 0xE9, "VolumeUp must be consumer 0x00E9");
    /* The keyboard's Home has its own name and takes modifiers; "home" stays Android's Home */
    static const struct { const char *name; uint8_t modifier; } kbd_home[] = {{"keyboardhome", 0x00}, {"ctrl+keyboardhome", 0x01}};
    for (size_t i = 0; i < sizeof(kbd_home) / sizeof(kbd_home[0]); i++) {
        reset_reports();
        CHECK(send_host_named_key(kbd_home[i].name) && s_reports == 1 && s_last_report[1] == 0x01 &&
              s_last_report[2] == kbd_home[i].modifier && s_last_report[4] == 0x4A,
              "\"%s\" must be keyboard usage 0x4A with modifier 0x%02x", kbd_home[i].name, kbd_home[i].modifier);
    }
    reset_reports();
    CHECK(send_host_named_key("home") && s_reports == 1 && s_last_report[1] == 0x02 &&
          s_last_report[2] == 0x23 && s_last_report[3] == 0x02, "\"home\" must be consumer 0x0223");

    /* parse_hex_bytes: the string ends after an odd digit; what follows must not be read */
    char buf[] = "a1010\0a10100";
    uint8_t out[16];
    int n = parse_hex_bytes(buf, out, sizeof(out));
    CHECK(n == 2 && out[0] == 0xA1 && out[1] == 0x01, "\"a1010\" gave %d bytes, expected 2 (A1 01)", n);
    char raw[] = "1";
    n = parse_hex_bytes(raw, out, sizeof(out));
    CHECK(n == 0, "\"1\" gave %d bytes, expected 0", n);
    char ok[] = "a1 02 e9 00";
    n = parse_hex_bytes(ok, out, sizeof(out));
    CHECK(n == 4 && out[2] == 0xE9, "\"a1 02 e9 00\" gave %d bytes, expected 4", n);

    if (s_fail) return 1;
    printf("[+] test_bt_hid_hex: key names and hex reports parsed only when complete\n");
    return 0;
}
