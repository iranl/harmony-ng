/* Issue 294: legacy PIN pairing and the PS3 host profile (Sony BD Remote), against the fake BTstack.
 *
 * Checks:
 *   - PIN (bt_pin.c): the first request of a host gets 0000 at once; a host that drops the link
 *     after 0000 without a link key is noted as wanting a PIN; its next request is held for the
 *     code the user enters, until a reply, a cancel or the timeout; a host that took 0000 is not
 *     asked; only 1 to 16 digits are a PIN
 *   - BD Remote reports (bt_ps3.c): key code, gamepad bitmap, press byte and release as in
 *     hid-sony.c; keyboard and consumer keys translated; the stock descriptor's length
 *   - hub_btstack: a PS3 host gets BD Remote reports for named keys, KBD, CONSUMER and PS3 lines
 *     (a keyboard host keeps keyboard reports); the profile file; pair_host_on profile=ps3; the
 *     PIN commands; the status file's profile and pin fields
 *   - the HCI side (bt_pin_hci.c): what the controller is told for each PIN request, a typed code,
 *     a cancel, the timeout and the end of pairing mode, on the test's own clock */
#define TEST_DIR "/tmp/hng_bt_ps3_pin_test"
#define BT_FAKE_PIN_HCI
#include "bt_fake_btstack.h"

#include "../payload/source/hub_btstack/bt_state.c"
#include "../payload/source/hub_btstack/bt_paths.c"
#include "../payload/source/hub_btstack/bt_instance.c"
#include "../payload/source/bt_adapters.c"
#include "../payload/source/hub_btstack/bt_hid.c"
#include "../payload/source/hub_btstack/bt_hid_queue.c"
#include "../payload/source/hub_btstack/bt_cmd.c"
#include "../payload/source/hub_btstack/bt_reply.c"
#include "../payload/source/hub_btstack/bt_pairing.c"
#include "../payload/source/hub_btstack/bt_pin_hci.c"

#include <sys/stat.h>

static int s_fail;
#define CHECK(cond, ...) do { if (!(cond)) { printf("[-] FAIL: " __VA_ARGS__); printf("\n"); s_fail = 1; } else { printf("  ok  " __VA_ARGS__); printf("\n"); } } while (0)

static const uint8_t ADDR_A[6] = {0x00, 0x11, 0x22, 0x33, 0x44, 0x01};
static const uint8_t ADDR_B[6] = {0x00, 0x11, 0x22, 0x33, 0x44, 0x02};
static const uint8_t ADDR_C[6] = {0x00, 0x11, 0x22, 0x33, 0x44, 0x03};

static void fire(btstack_timer_source_t *ts) {
    if (!ts->armed) return;
    ts->armed = false;
    ts->process(ts);
}

static void test_pin(void) {
    printf("[-] PIN: 0000 first, the host's code when it refused that\n");
    uint8_t a[6];
    CHECK(pin_on_request(ADDR_A, 0) == PIN_ACTION_DEFAULT, "a host's first PIN request gets 0000 at once");
    pin_on_link_key(ADDR_A);
    CHECK(!pin_on_disconnect(ADDR_A) && pin_state() == PIN_STATE_NONE, "a host that took 0000 (link key) is no refusal when it drops later");
    CHECK(pin_on_request(ADDR_A, 0) == PIN_ACTION_DEFAULT, "and is answered with 0000 again");
    pin_on_link_key(ADDR_A);

    CHECK(!pin_on_disconnect(ADDR_C), "a link that drops without a PIN request is no refusal");
    CHECK(pin_on_request(ADDR_B, 0) == PIN_ACTION_DEFAULT, "host B's first request gets 0000 too");
    CHECK(pin_on_disconnect(ADDR_B) == PIN_REFUSED_DEFAULT, "B drops the link without a link key: it refused 0000");
    CHECK(pin_state() == PIN_STATE_REQUIRED && memcmp(pin_state_addr(), ADDR_B, 6) == 0, "the state says B wants its own code (pair again)");
    CHECK(pin_state_reason() == PIN_REASON_DEFAULT_REFUSED && strcmp(pin_reason_name(pin_state_reason()), "default_refused") == 0,
          "reason: B refused 0000");
    CHECK(!pin_take_reply("1234", a), "a PIN sent before B asks again is not used");

    CHECK(pin_on_request(ADDR_B, 1000) == PIN_ACTION_WAIT, "B's next request is held");
    CHECK(pin_state() == PIN_STATE_WAITING, "and the state says a code is awaited");
    CHECK(!pin_take_reply("84a631", a) && !pin_take_reply("", a) && !pin_take_reply("12345678901234567", a),
          "letters, nothing and 17 digits are no PIN");
    CHECK(pin_take_reply("842631", a) && memcmp(a, ADDR_B, 6) == 0 && pin_state() == PIN_STATE_NONE,
          "six digits answer B's request");

    CHECK(pin_on_disconnect(ADDR_B) == PIN_REFUSED_CODE && pin_state() == PIN_STATE_REQUIRED && memcmp(pin_state_addr(), ADDR_B, 6) == 0,
          "B drops the link without a link key after the code: the code was wrong, pair again");
    CHECK(pin_state_reason() == PIN_REASON_WRONG_PIN && strcmp(pin_reason_name(pin_state_reason()), "wrong_pin") == 0,
          "reason: B refused the entered code");
    CHECK(pin_on_disconnect(ADDR_B) == PIN_REFUSED_NONE, "a second drop says nothing more");
    CHECK(pin_on_request(ADDR_B, 2000) == PIN_ACTION_WAIT && pin_take_reply("842632", a), "(B held again, a code sent)");
    pin_on_link_key(ADDR_B);
    CHECK(pin_on_disconnect(ADDR_B) == PIN_REFUSED_NONE && pin_state() == PIN_STATE_NONE, "B took that code (link key): a later drop is no refusal");
    CHECK(pin_on_request(ADDR_B, 5000) == PIN_ACTION_WAIT, "B asks again later: held at once (no 0000 round)");
    CHECK(!pin_take_timeout(5000 + PIN_WAIT_MS - 1, a), "the wait has not run out before PIN_WAIT_MS");
    CHECK(pin_take_timeout(5000 + PIN_WAIT_MS, a) && memcmp(a, ADDR_B, 6) == 0, "after PIN_WAIT_MS the request is rejected");
    CHECK(pin_state() == PIN_STATE_REQUIRED, "and the user is told to pair again");
    CHECK(pin_state_reason() == PIN_REASON_NONE && pin_reason_name(pin_state_reason()) == NULL, "reason: none after the wait ran out");

    CHECK(pin_on_request(ADDR_B, 6000) == PIN_ACTION_WAIT, "(B held again)");
    CHECK(!pin_on_disconnect(ADDR_B) && pin_state() == PIN_STATE_REQUIRED && !pin_take_reply("1234", a),
          "B drops the link while held: no code is taken any more, pair again");
    pin_on_request(ADDR_B, 0);
    CHECK(pin_take_cancel(a) && memcmp(a, ADDR_B, 6) == 0 && pin_state() == PIN_STATE_NONE, "cancel rejects the held request");
    CHECK(!pin_take_cancel(a), "a second cancel has nothing to reject");
    CHECK(pin_valid("0") && pin_valid("1234567890123456") && !pin_valid("12 4") && !pin_valid(NULL), "PIN: 1 to 16 digits");

    pin_on_request(ADDR_C, 0);
    pin_session_end();
    CHECK(!pin_on_disconnect(ADDR_C), "pairing mode ended: C's 0000 is forgotten, a later drop is no refusal");
    CHECK(pin_on_request(ADDR_C, 0) == PIN_ACTION_DEFAULT, "C asks in a new session: 0000 again");
    CHECK(pin_on_request(ADDR_C, 100) == PIN_ACTION_WAIT && pin_state() == PIN_STATE_WAITING,
          "C asks again on the same link without a link key: it refused 0000, its request is held");
    CHECK(pin_take_cancel(a), "(cancelled)");
    CHECK(pin_on_request(ADDR_C, 200) == PIN_ACTION_DEFAULT, "a cancelled entry: C gets 0000 first again");
    CHECK(pin_on_request(ADDR_B, 0) == PIN_ACTION_DEFAULT, "B's entry was cancelled before: 0000 first again too");
    CHECK(pin_on_disconnect(ADDR_B), "(B refuses 0000 again)");
    pin_session_end();
    CHECK(pin_on_request(ADDR_B, 0) == PIN_ACTION_WAIT, "B, which refused 0000 before, is asked for its code in the next session");
    CHECK(pin_take_end(a) && memcmp(a, ADDR_B, 6) == 0 && pin_state() == PIN_STATE_NONE, "pairing mode ends while B is held: rejected");
    pin_session_end();
    CHECK(!pin_take_end(a), "nothing held: nothing to reject");
    CHECK(pin_on_request(ADDR_B, 0) == PIN_ACTION_WAIT, "B keeps its mark: held at the first request of the next session");
    pin_forget(ADDR_B);
    CHECK(pin_state() == PIN_STATE_NONE && pin_on_request(ADDR_B, 0) == PIN_ACTION_DEFAULT, "forgetting B drops its PIN state: 0000 first again");
    pin_session_end();
}

static void test_reports(void) {
    printf("[-] BD Remote reports (hid-sony.c layout)\n");
    uint8_t r[PS3_REPORT_LEN];
    ps3_report(ps3_key_by_name("PS"), r);
    static const uint8_t ps[PS3_REPORT_LEN] = {0xa1, 0x01, 0x00, 0x00, 0x01, 0x43, 0xff, 0xff, 0xff, 0xff, 0xff, 0x01, 0x05};
    CHECK(memcmp(r, ps, sizeof(ps)) == 0, "PS: bitmap bit 16, code 0x43, pressed, battery 5");
    ps3_report(ps3_key_by_name("triangle"), r);
    CHECK(r[2] == 0 && r[3] == 0x10 && r[4] == 0 && r[5] == 0x5c, "Triangle: bitmap bit 12, code 0x5c (names in any case)");
    ps3_report(ps3_key_by_name("TopMenu"), r);
    CHECK(r[2] == 0 && r[3] == 0 && r[4] == 0 && r[5] == 0x1a, "Top Menu: a remote key, no bitmap bit");
    ps3_report(NULL, r);
    static const uint8_t rel[PS3_REPORT_LEN] = {0xa1, 0x01, 0x00, 0x00, 0x00, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x00, 0x05};
    CHECK(memcmp(r, rel, sizeof(rel)) == 0, "release: no bit, code 0xff, not pressed");
    CHECK(ps3_remote_descriptor_len == 73, "the descriptor is the stock record's 73 bytes");

    CHECK(ps3_key_by_name("Number5") && ps3_key_by_name("Number5")->code == 0x04, "Number5 is the remote's 5 (code 0x04)");
    CHECK(ps3_key_by_name("Back") && ps3_key_by_name("Back")->code == 0x0e, "Back is Return");
    CHECK(ps3_key_by_name("Select") && ps3_key_by_name("Select")->code == 0x0b, "Select (OK) is Enter, not the gamepad Select");
    CHECK(ps3_key_by_name("VolumeUp") == NULL, "the remote has no volume key");
    CHECK(ps3_key_from_keyboard(0x52) && ps3_key_from_keyboard(0x52)->code == 0x54, "keyboard Up is the remote's Up");
    CHECK(ps3_key_from_keyboard(0x1e)->code == 0x00 && ps3_key_from_keyboard(0x27)->code == 0x09, "keyboard 1 and 0 are the remote's 1 and 0");
    CHECK(ps3_key_from_consumer(0x00cd)->code == 0x39 && ps3_key_from_consumer(0x0224)->code == 0x0e, "Play/Pause is Pause, AC Back is Return");
    CHECK(ps3_key_from_consumer(0x00e9) == NULL, "Volume Up has no BD Remote key");
}

static void setup_hosts(void) {
    memset(g_hosts, 0, sizeof(g_hosts));
    for (int i = 0; i < MAX_HOST_CONNS; i++) g_hosts[i].acl_handle = HCI_CON_HANDLE_INVALID;
    memcpy(g_hosts[0].addr, ADDR_A, 6); /* a PS3 */
    g_hosts[0].connected = true;
    g_hosts[0].hid_cid = 0x41;
    g_hosts[0].profile = BT_PROFILE_PS3;
    memcpy(g_hosts[1].addr, ADDR_B, 6); /* a keyboard host */
    g_hosts[1].connected = true;
    g_hosts[1].hid_cid = 0x42;
    g_active_host_idx = 0;
    g_host_pending_release_type = 0;
    g_host_pending_cid = 0;
    btstack_run_loop_remove_timer(&g_host_key_release_timer);
    memset(s_reports, 0, sizeof(s_reports));
    reset_calls();
}

static void fifo_lines(const char *text) {
    int fd = open(BTHID_FIFO, O_WRONLY | O_NONBLOCK);
    if (fd < 0 || write(fd, text, strlen(text)) < 0) s_fail = 1;
    if (fd >= 0) close(fd);
    poll_bthid_fifo();
}

/* the log has a line that contains needle */
static bool log_has(const char *needle) {
    FILE *f = fopen(LOG_FILE, "r");
    char line[512];
    bool found = false;
    while (f && fgets(line, sizeof(line), f)) {
        if (strstr(line, needle)) found = true;
    }
    if (f) fclose(f);
    return found;
}

/* ---- the test's clock: a timer fires at the time of its add plus its timeout ---- */
static uint32_t s_pair_deadline, s_pin_deadline;
static void on_add_timer(btstack_timer_source_t *ts) {
    if (ts == &g_pairing_timer) s_pair_deadline = s_now_ms + ts->timeout;
    if (ts == &s_pin_timer) s_pin_deadline = s_now_ms + ts->timeout;
}
/* run the clock to t_ms, firing the pairing and PIN timers in order */
static void clock_to(uint32_t t_ms) {
    for (;;) {
        btstack_timer_source_t *next = NULL;
        uint32_t when = 0;
        if (g_pairing_timer.armed && (int32_t)(s_pair_deadline - t_ms) <= 0) { next = &g_pairing_timer; when = s_pair_deadline; }
        if (s_pin_timer.armed && (int32_t)(s_pin_deadline - t_ms) <= 0 && (!next || (int32_t)(s_pin_deadline - when) < 0)) {
            next = &s_pin_timer;
            when = s_pin_deadline;
        }
        if (!next) break;
        s_now_ms = when;
        next->armed = false;
        next->process(next);
    }
    s_now_ms = t_ms;
}
#define SEC(x) ((uint32_t)((x) * 1000))

static void pin_reset(void) {
    pin_forget(ADDR_A);
    pin_forget(ADDR_B);
    pin_forget(ADDR_C);
    pin_session_end();
    btstack_run_loop_remove_timer(&s_pin_timer);
    reset_calls();
}

static void test_glue(void) {
    printf("[-] the HCI side of PIN pairing (bt_pin_hci.c)\n");
    s_fake_on_add_timer = on_add_timer;
    pin_reset();
    s_now_ms = SEC(10000);
    execute_btstack_cmd("pair_host_on Probe");
    reset_calls();
    bt_pin_request((uint8_t *)ADDR_A);
    CHECK(count_calls("pin_response 00:11:22:33:44:01 0000") == 1 && pin_state() == PIN_STATE_NONE, "a first request is answered with 0000 at once");
    clock_to(SEC(10002));
    bt_pin_link_dropped(ADDR_A, 0x05);
    CHECK(pin_state() == PIN_STATE_REQUIRED && log_has("00:11:22:33:44:01 refused PIN '0000'"), "the host drops the link without a key: refused, pair again");
    CHECK(g_pairing_timer.armed && s_pair_deadline == SEC(10002) + PAIRING_TIMEOUT_MS, "and pairing mode gets its time again");
    reset_calls();
    clock_to(SEC(10060));
    bt_pin_request((uint8_t *)ADDR_A);
    CHECK(s_ncalls == 0 && pin_state() == PIN_STATE_WAITING && s_pin_timer.armed && s_pin_deadline == SEC(10060) + PIN_WAIT_MS,
          "its next request is held for PIN_WAIT_MS, nothing told to the controller yet");
    bt_pin_command("pin_reply 12 4");
    CHECK(s_ncalls == 0 && pin_state() == PIN_STATE_WAITING && log_has("pin_reply: not 1 to 16 digits, ignored"), "\"12 4\" is no PIN: ignored, still held");
    {
        char cmd[64];
        snprintf(cmd, sizeof(cmd), "pin_reply 0123456789012345");
        bt_pin_command(cmd);
        memset(cmd, 'X', sizeof(cmd) - 1);
        CHECK(count_calls("pin_response 00:11:22:33:44:01 0123456789012345") == 1 && !s_pin_timer.armed && pin_state() == PIN_STATE_NONE,
              "the typed code goes to the host, the wait ends");
        CHECK(s_pin_reply_ptr && strcmp(s_pin_reply_ptr, "0123456789012345") == 0 && !(s_pin_reply_ptr >= cmd && s_pin_reply_ptr < cmd + sizeof(cmd)),
              "the digits BTstack keeps outlive the command buffer");
    }
    clock_to(SEC(10070));
    bt_pin_link_dropped(ADDR_A, 0x05);
    CHECK(pin_state() == PIN_STATE_REQUIRED && log_has("00:11:22:33:44:01 did not accept the entered PIN") && s_pair_deadline == SEC(10070) + PAIRING_TIMEOUT_MS,
          "A drops the link after that code without a key: wrong code, pair again (state required), pairing mode gets its time again");
    reset_calls();
    bt_pin_request((uint8_t *)ADDR_A);
    CHECK(s_ncalls == 0 && pin_state() == PIN_STATE_WAITING, "A's next request is held for the code again");
    s_pin_reply_rc = 0x0c;
    bt_pin_command("pin_reply 1234");
    s_pin_reply_rc = 0;
    CHECK(log_has("PIN reply to 00:11:22:33:44:01 not sent (BTstack error 0x0c)"), "a reply BTstack does not take is logged");

    reset_calls();
    clock_to(SEC(10100));
    bt_pin_request((uint8_t *)ADDR_A);
    clock_to(SEC(10100) + PIN_WAIT_MS - 1);
    CHECK(s_ncalls == 0 && pin_state() == PIN_STATE_WAITING, "no answer before PIN_WAIT_MS");
    clock_to(SEC(10100) + PIN_WAIT_MS);
    CHECK(count_calls("pin_negative 00:11:22:33:44:01") == 1 && pin_state() == PIN_STATE_REQUIRED && log_has("no PIN entered for 00:11:22:33:44:01"),
          "then the request is rejected and the user told to pair again");

    reset_calls();
    bt_pin_request((uint8_t *)ADDR_A);
    bt_pin_request((uint8_t *)ADDR_C); /* C: a first request, 0000 */
    bt_pin_link_dropped(ADDR_C, 0x05);
    CHECK(pin_state() == PIN_STATE_WAITING && memcmp(pin_state_addr(), ADDR_A, 6) == 0, "a refusal by C while A is held keeps A's code box");
    reset_calls();
    bt_pin_request((uint8_t *)ADDR_C);
    CHECK(count_calls("pin_negative 00:11:22:33:44:01") == 1 && pin_state() == PIN_STATE_WAITING && memcmp(pin_state_addr(), ADDR_C, 6) == 0,
          "C asks while A is held: A gets its answer (rejected), C is held");
    reset_calls();
    bt_pin_command("pin_cancel");
    CHECK(count_calls("pin_negative 00:11:22:33:44:03") == 1 && pin_state() == PIN_STATE_NONE && !s_pin_timer.armed, "pin_cancel rejects C's request");

    /* #297 follow-up (iranl's note 1): the held host drops the link during the entry */
    clock_to(SEC(10200));
    bt_pin_request((uint8_t *)ADDR_A);
    reset_calls();
    bt_pin_link_dropped(ADDR_B, 0x05); /* a host with no PIN record drops: A stays held */
    CHECK(pin_state() == PIN_STATE_WAITING && s_pin_timer.armed, "another host's drop leaves A's wait and its timer alone");
    clock_to(SEC(10200) + PIN_WAIT_MS);
    CHECK(count_calls("pin_negative 00:11:22:33:44:01") == 1, "and A is still rejected at its deadline");
    clock_to(SEC(10300));
    bt_pin_request((uint8_t *)ADDR_A);
    reset_calls();
    bt_pin_link_dropped(ADDR_A, 0x13);
    CHECK(pin_state() == PIN_STATE_REQUIRED && !s_pin_timer.armed, "A drops the link while held: its PIN timer leaves the run loop at once");
    clock_to(SEC(10300) + PIN_WAIT_MS);
    CHECK(s_ncalls == 0, "and nothing is sent at the old deadline");

    bt_pin_request((uint8_t *)ADDR_A);
    reset_calls();
    execute_btstack_cmd("pair_host_off");
    CHECK(count_calls("pin_negative 00:11:22:33:44:01") == 1 && pin_state() == PIN_STATE_NONE && !s_pin_timer.armed,
          "pairing mode ends while A is held: A's request is rejected");
    bt_pin_link_dropped(ADDR_B, 0x05);
    CHECK(pin_state() == PIN_STATE_NONE, "a link that drops outside pairing mode says nothing");
    pin_reset();
    s_fake_on_add_timer = NULL;
}

/* Review of #297, pass 2, finding 1: the pairing limit against a held PIN request */
static void test_limit(void) {
    printf("[-] pairing mode's time and a held PIN request\n");
    s_fake_on_add_timer = on_add_timer;
    pin_reset();
    const uint32_t T = SEC(20000);
    s_now_ms = T;
    execute_btstack_cmd("pair_host_on Probe");
    CHECK(s_pair_deadline == T + PAIRING_TIMEOUT_MS, "pair_host_on: 180 s");
    clock_to(T + SEC(100));
    bt_pin_request((uint8_t *)ADDR_A);
    clock_to(T + SEC(101));
    bt_pin_link_dropped(ADDR_A, 0x05);
    CHECK(s_pair_deadline == T + SEC(281), "A refuses 0000 at 101 s: 180 s again (ends at 281 s)");
    clock_to(T + SEC(270));
    reset_calls();
    bt_pin_request((uint8_t *)ADDR_A);
    CHECK(pin_state() == PIN_STATE_WAITING && s_pair_deadline == T + SEC(270) + PAIRING_PIN_HOLD_MS,
          "A asks again at 270 s and is held: pairing mode stays on until its wait is over");
    clock_to(T + SEC(281));
    CHECK(g_host_pairing && pin_state() == PIN_STATE_WAITING && s_ncalls == 0, "at 281 s pairing mode is still on, A still waits for its code");
    clock_to(T + SEC(270) + PIN_WAIT_MS);
    CHECK(count_calls("pin_negative 00:11:22:33:44:01") == 1 && g_host_pairing, "no code: A is rejected after its full 25 s");
    clock_to(T + SEC(270) + PAIRING_PIN_HOLD_MS);
    CHECK(!g_host_pairing, "then pairing mode ends");

    s_now_ms = T + SEC(1000);
    execute_btstack_cmd("pair_host_on Probe");
    reset_calls();
    bt_pin_request((uint8_t *)ADDR_A);
    CHECK(s_ncalls == 0 && pin_state() == PIN_STATE_WAITING, "next session: A is asked for its code at once, no 0000 round");
    reset_calls();
    execute_btstack_cmd("pair_host_off");
    CHECK(count_calls("pin_negative 00:11:22:33:44:01") == 1, "pair_host_off while A is held: A is rejected");
    s_now_ms = T + SEC(1100);
    execute_btstack_cmd("pair_host_on Probe");
    reset_calls();
    bt_pin_request((uint8_t *)ADDR_A);
    CHECK(s_ncalls == 0 && pin_state() == PIN_STATE_WAITING, "and keeps its mark: held at once in the session after");
    execute_btstack_cmd("pair_host_off");
    pin_reset();

    const uint32_t U = SEC(30000);
    s_now_ms = U;
    execute_btstack_cmd("pair_host_on Probe");
    clock_to(U + SEC(5));
    bt_pin_request((uint8_t *)ADDR_A);
    clock_to(U + SEC(6));
    bt_pin_link_dropped(ADDR_A, 0x05);
    clock_to(U + SEC(185));
    bt_pin_request((uint8_t *)ADDR_C);
    clock_to(U + SEC(185.5));
    bt_pin_link_dropped(ADDR_C, 0x05);
    CHECK(s_pair_deadline == U + PAIRING_MAX_MS, "C refuses 0000 at 185.5 s: pairing mode gets what is left, up to 360 s");
    clock_to(U + SEC(190));
    CHECK(g_host_pairing, "at 190 s it is still on (C was told to pair again)");
    clock_to(U + SEC(350));
    bt_pin_request((uint8_t *)ADDR_C);
    CHECK(s_pair_deadline == U + SEC(350) + PAIRING_PIN_HOLD_MS, "C held at 350 s: on past 360 s until its wait is over");
    bt_pin_link_dropped(ADDR_C, 0x05);
    bt_pin_request((uint8_t *)ADDR_A);
    clock_to(U + SEC(352));
    bt_pin_link_dropped(ADDR_B, 0x05);
    pairing_timeout_restart();
    CHECK(s_pair_deadline == U + SEC(350) + PAIRING_PIN_HOLD_MS, "a restart near the limit does not cut a held request short");
    clock_to(U + SEC(375));
    bt_pin_request((uint8_t *)ADDR_C);
    CHECK(s_pair_deadline == U + PAIRING_MAX_MS + PAIRING_PIN_HOLD_MS, "held requests never keep it on past 360 s plus one wait");
    clock_to(U + PAIRING_MAX_MS + PAIRING_PIN_HOLD_MS);
    CHECK(!g_host_pairing, "and then it ends");
    pin_reset();
    s_fake_on_add_timer = NULL;
}

static void test_hosts(void) {
    printf("[-] a PS3 host gets BD Remote reports\n");
    setup_hosts();
    fifo_lines("TARGET 00:11:22:33:44:01\nKEY Triangle\n");
    CHECK(s_reports[0] == 1 && s_last_report[0][1] == 0x01 && s_last_report[0][5] == 0x5c && s_last_report[0][11] == 0x01,
          "KEY Triangle: the remote's Triangle, pressed");
    fire(&g_host_key_release_timer);
    CHECK(s_reports[0] == 2 && s_last_report[0][5] == 0xff && s_last_report[0][11] == 0x00, "then the remote's release");
    fifo_lines("TARGET 00:11:22:33:44:01\nKBD 52\n");
    CHECK(s_reports[0] == 3 && s_last_report[0][5] == 0x54 && s_last_report[0][2] == 0x10, "KBD 52 (Up) becomes the remote's Up");
    fire(&g_host_key_release_timer);
    fifo_lines("TARGET 00:11:22:33:44:01\nKEY DirectionDown\n");
    CHECK(s_reports[0] == 5 && s_last_report[0][5] == 0x56, "KEY DirectionDown is the remote's Down");
    fire(&g_host_key_release_timer);
    int before = s_reports[0];
    fifo_lines("TARGET 00:11:22:33:44:01\nCONSUMER E9\n");
    CHECK(s_reports[0] == before, "CONSUMER E9 (Volume Up) sends nothing: no keyboard report to a PS3");
    fifo_lines("TARGET 00:11:22:33:44:01\nPS3_DOWN 43\n");
    CHECK(s_reports[0] == before + 1 && s_last_report[0][5] == 0x43 && s_last_report[0][4] == 0x01, "PS3_DOWN 43: the PS key, held");
    fifo_lines("TARGET 00:11:22:33:44:01\nRELEASE\n");
    CHECK(s_reports[0] == before + 2 && s_last_report[0][5] == 0xff, "RELEASE sends the remote's release");

    fifo_lines("TARGET 00:11:22:33:44:02\nKBD 52\n");
    CHECK(s_reports[1] == 1 && s_last_report[1][1] == 0x01 && s_last_report[1][4] == 0x52, "the keyboard host B still gets a keyboard report");
    fire(&g_host_key_release_timer);
    before = s_reports[1];
    fifo_lines("TARGET 00:11:22:33:44:02\nPS3 5C\n");
    CHECK(s_reports[1] == before, "PS3 5C to the keyboard host B sends nothing (no BD Remote report to a keyboard host)");
    CHECK(log_has("PS3 key code 0x5c dropped: 00:11:22:33:44:02 has no PlayStation 3 profile saved"), "the log names the host and the missing profile");

    printf("[-] the profile file\n");
    unlink(BT_PROFILES_FILE);
    CHECK(host_profile_load(ADDR_A) == BT_PROFILE_KEYBOARD, "no file: every host is a keyboard");
    host_profile_save(ADDR_A, BT_PROFILE_PS3);
    host_profile_save(ADDR_C, BT_PROFILE_PS3);
    CHECK(host_profile_load(ADDR_A) == BT_PROFILE_PS3 && host_profile_load(ADDR_C) == BT_PROFILE_PS3 &&
          host_profile_load(ADDR_B) == BT_PROFILE_KEYBOARD, "A and C saved as PS3, B is not in the file");
    host_profile_save(ADDR_A, BT_PROFILE_KEYBOARD);
    CHECK(host_profile_load(ADDR_A) == BT_PROFILE_KEYBOARD && host_profile_load(ADDR_C) == BT_PROFILE_PS3, "A back to the keyboard keeps C's line");
    memset(&g_hosts[2], 0, sizeof(g_hosts[2]));
    host_conn_t *c = register_host_target(ADDR_C, NULL);
    CHECK(c && c->profile == BT_PROFILE_PS3, "a host entered in the table takes its saved profile");
    forget_classic_host(ADDR_C);
    CHECK(host_profile_load(ADDR_C) == BT_PROFILE_KEYBOARD && access(BT_PROFILES_FILE, F_OK) != 0, "forgetting C removes its line (and the empty file)");

    printf("[-] pairing commands\n");
    setup_hosts();
    execute_btstack_cmd("pair_host_on profile=ps3 Harmony Keyboard");
    CHECK(g_host_pairing && g_pairing_profile == BT_PROFILE_PS3, "pair_host_on profile=ps3 pairs as the BD Remote");
    CHECK(strcmp(g_host_name, "Harmony Keyboard") == 0, "the name after the profile is still the keyboard's name");
    execute_btstack_cmd("pair_host_off");
    CHECK(!g_host_pairing && g_pairing_profile == BT_PROFILE_KEYBOARD, "pair_host_off goes back to the keyboard");
    execute_btstack_cmd("pair_host_on Living Room");
    CHECK(g_pairing_profile == BT_PROFILE_KEYBOARD && strcmp(g_host_name, "Living Room") == 0, "pair_host_on without a profile is the keyboard");
    execute_btstack_cmd("pair_host_off");
    execute_btstack_cmd("pin_reply 842631");
    CHECK(log_has("pin_reply: no PIN request is waiting, ignored"), "pin_reply goes to the PIN handler (nothing held: ignored)");
    pin_on_request(ADDR_C, 0); /* 0000, refused, then held */
    pin_on_disconnect(ADDR_C);
    pin_on_request(ADDR_C, 0);
    reset_calls();
    fifo_lines("pin_cancel\n");
    CHECK(count_calls("pin_negative 00:11:22:33:44:03") == 1 && pin_state() == PIN_STATE_NONE, "pin_cancel on the pipe too");
    pin_forget(ADDR_C);

    printf("[-] the status file\n");
    setup_hosts();
    pin_on_request(ADDR_B, 0); /* 0000, refused, then held */
    pin_on_disconnect(ADDR_B);
    pin_on_request(ADDR_B, 0);
    update_status("ready");
    char st[4096] = "";
    FILE *f = fopen(STATUS_FILE, "r");
    size_t n = f ? fread(st, 1, sizeof(st) - 1, f) : 0;
    if (f) fclose(f);
    st[n] = '\0';
    cJSON *j = cJSON_Parse(st);
    CHECK(j != NULL, "the status file is JSON");
    cJSON *pin = cJSON_GetObjectItem(j, "pin");
    CHECK(pin && strcmp(cJSON_GetObjectItem(pin, "state")->valuestring, "waiting") == 0 &&
          strcmp(cJSON_GetObjectItem(pin, "addr")->valuestring, "00:11:22:33:44:02") == 0, "pin: waiting, for B");
    CHECK(pin && cJSON_IsNull(cJSON_GetObjectItem(pin, "reason")), "pin.reason: null while waiting");
    cJSON *hosts = cJSON_GetObjectItem(j, "hosts");
    CHECK(cJSON_GetArraySize(hosts) == 2 &&
          strcmp(cJSON_GetObjectItem(cJSON_GetArrayItem(hosts, 0), "profile")->valuestring, "ps3") == 0 &&
          strcmp(cJSON_GetObjectItem(cJSON_GetArrayItem(hosts, 1), "profile")->valuestring, "keyboard") == 0,
          "hosts carry their profile: A ps3, B keyboard");
    cJSON_Delete(j);
    uint8_t a[6];
    pin_take_reply("842631", a); /* B gets a code and drops the link without a key */
    pin_on_disconnect(ADDR_B);
    update_status("ready");
    f = fopen(STATUS_FILE, "r");
    n = f ? fread(st, 1, sizeof(st) - 1, f) : 0;
    if (f) fclose(f);
    st[n] = '\0';
    j = cJSON_Parse(st);
    pin = j ? cJSON_GetObjectItem(j, "pin") : NULL;
    cJSON *reason = pin ? cJSON_GetObjectItem(pin, "reason") : NULL;
    CHECK(pin && strcmp(cJSON_GetObjectItem(pin, "state")->valuestring, "required") == 0 && cJSON_IsString(reason) &&
          strcmp(reason->valuestring, "wrong_pin") == 0, "pin: required, reason wrong_pin after a wrong code");
    cJSON_Delete(j);
    pin_forget(ADDR_B);
    pin_session_end();
}

/* HID pages per keyboard host (bt_pages.h): what is sent, translated or dropped, the profile
 * file, the commands and the status file */
static void test_pages(void) {
    printf("[-] a host without the keyboard page gets media keys\n");
    setup_hosts();
    g_hosts[1].pages = BT_PAGE_MEDIA;
    fifo_lines("TARGET 00:11:22:33:44:02\nKBD 52\n");
    CHECK(s_reports[1] == 1 && s_last_report[1][1] == 0x02 && s_last_report[1][2] == 0x42 && s_last_report[1][3] == 0x00,
          "KBD 52 (Up) goes as consumer Menu Up 0x42");
    fire(&g_host_key_release_timer);
    CHECK(s_reports[1] == 2 && s_last_report[1][1] == 0x02 && s_last_report[1][2] == 0, "and its release is the consumer release");
    fifo_lines("TARGET 00:11:22:33:44:02\nKBD 04\n");
    CHECK(s_reports[1] == 2, "KBD 04 (a) has no media key: dropped");
    fifo_lines("TARGET 00:11:22:33:44:02\nMOUSE 0 5 5 0\n");
    CHECK(s_reports[1] == 2, "no mouse page: the mouse report is dropped");
    fifo_lines("TARGET 00:11:22:33:44:02\nCONSUMER E9\n");
    CHECK(s_reports[1] == 3 && s_last_report[1][1] == 0x02 && s_last_report[1][2] == 0xE9, "CONSUMER E9 goes as it is");
    fire(&g_host_key_release_timer);

    printf("[-] a host without the media page gets keyboard keys\n");
    setup_hosts();
    g_hosts[1].pages = BT_PAGE_KBD;
    fifo_lines("TARGET 00:11:22:33:44:02\nCONSUMER E9\n");
    CHECK(s_reports[1] == 1 && s_last_report[1][1] == 0x01 && s_last_report[1][4] == 0x80, "CONSUMER E9 (Volume Up) goes as keyboard Volume Up 0x80");
    fire(&g_host_key_release_timer);
    CHECK(s_reports[1] == 2 && s_last_report[1][1] == 0x01, "and its release is the keyboard release");
    fifo_lines("TARGET 00:11:22:33:44:02\nCONSUMER CD\n");
    CHECK(s_reports[1] == 2, "CONSUMER CD (Play/Pause) has no keyboard key: dropped");
    fifo_lines("TARGET 00:11:22:33:44:02\nKBD 52\n");
    CHECK(s_reports[1] == 3 && s_last_report[1][1] == 0x01 && s_last_report[1][4] == 0x52, "KBD 52 goes as it is");
    fire(&g_host_key_release_timer);
    CHECK(s_reports[1] == 4 && s_last_report[1][1] == 0x01, "a keyboard release, no consumer release timer");
    CHECK(!g_host_crelease_timer.armed, "the consumer release timer is not armed");

    printf("[-] the profile file keeps the pages\n");
    unlink(BT_PROFILES_FILE);
    host_mode_save(ADDR_B, BT_PROFILE_KEYBOARD, BT_PAGE_KBD | BT_PAGE_MEDIA, BT_PAGE_KBD | BT_PAGE_MEDIA);
    host_profile_save(ADDR_A, BT_PROFILE_PS3);
    CHECK(host_pages_load(ADDR_B) == (BT_PAGE_KBD | BT_PAGE_MEDIA) && host_profile_load(ADDR_B) == BT_PROFILE_KEYBOARD,
          "B: a keyboard host with kbd+media");
    CHECK(host_profile_load(ADDR_A) == BT_PROFILE_PS3 && host_pages_load(ADDR_A) == BT_PAGES_ALL, "A: ps3, its line kept");
    char buf[256] = "";
    FILE *f = fopen(BT_PROFILES_FILE, "r");
    size_t n = f ? fread(buf, 1, sizeof(buf) - 1, f) : 0;
    if (f) fclose(f);
    buf[n] = '\0';
    CHECK(strstr(buf, "00:11:22:33:44:02 kbd+media\n") != NULL && strstr(buf, "00:11:22:33:44:01 ps3\n") != NULL, "the lines: '<addr> kbd+media' and '<addr> ps3'");
    host_mode_save(ADDR_C, BT_PROFILE_KEYBOARD, BT_PAGE_KBD | BT_PAGE_MEDIA, BT_PAGE_MEDIA);
    CHECK(host_paired_pages_load(ADDR_C) == (BT_PAGE_KBD | BT_PAGE_MEDIA) && host_pages_load(ADDR_C) == BT_PAGE_MEDIA,
          "C paired with kbd+media, the keyboard switched off: both sets kept");
    host_mode_save(ADDR_B, BT_PROFILE_KEYBOARD, BT_PAGES_ALL, BT_PAGES_ALL);
    CHECK(host_pages_load(ADDR_B) == BT_PAGES_ALL && host_profile_load(ADDR_A) == BT_PROFILE_PS3, "every page again: B's line goes, A's stays");
    f = fopen(BT_PROFILES_FILE, "r");
    n = f ? fread(buf, 1, sizeof(buf) - 1, f) : 0;
    if (f) fclose(f);
    buf[n] = '\0';
    CHECK(strstr(buf, "00:11:22:33:44:03 kbd+media media\n") != NULL, "C's line with both sets survives a save of another host");

    printf("[-] a host registered from the file gets both sets (they survive a restart)\n");
    memset(g_hosts, 0, sizeof(g_hosts));
    host_conn_t *rc = register_host_target(ADDR_C, NULL);
    CHECK(rc && rc->pages == BT_PAGE_MEDIA && rc->paired_pages == (BT_PAGE_KBD | BT_PAGE_MEDIA), "C: media on, kbd+media paired");
    unlink(BT_PROFILES_FILE);

    printf("[-] connect_host pages=\n");
    setup_hosts();
    execute_btstack_cmd("connect_host 00:11:22:33:44:02 pages=media+mouse");
    CHECK(g_hosts[1].pages == (BT_PAGE_MEDIA | BT_PAGE_MOUSE) && host_pages_load(ADDR_B) == (BT_PAGE_MEDIA | BT_PAGE_MOUSE),
          "the keyboard host B now gets media+mouse, saved");
    execute_btstack_cmd("connect_host 00:11:22:33:44:01 pages=kbd");
    CHECK(g_hosts[0].pages == 0 && log_has("connect_host: 00:11:22:33:44:01 is a PS3 host, pages= ignored"), "a PS3 host keeps its report");
    execute_btstack_cmd("connect_host 00:11:22:33:44:02 pages=foo");
    CHECK(g_hosts[1].pages == (BT_PAGE_MEDIA | BT_PAGE_MOUSE) && log_has("connect_host: pages= names no known page, ignored"), "an unknown page: ignored");
    execute_btstack_cmd("connect_host 00:11:22:33:44:02 pages=kbd+media+mouse 30");
    CHECK(g_hosts[1].pages == BT_PAGES_ALL && host_pages_load(ADDR_B) == BT_PAGES_ALL, "pages before the duration: every page again");

    printf("[-] a page the host did not pair with is not switched on\n");
    setup_hosts();
    g_hosts[1].paired_pages = g_hosts[1].pages = BT_PAGE_MEDIA;
    execute_btstack_cmd("connect_host 00:11:22:33:44:02 pages=kbd+media");
    CHECK(g_hosts[1].pages == BT_PAGE_MEDIA && log_has("00:11:22:33:44:02 paired without the pages kbd: pair it again to add them"),
          "kbd refused with a log line, media stays");
    fifo_lines("TARGET 00:11:22:33:44:02\nKBD 52\n");
    CHECK(s_reports[1] == 1 && s_last_report[1][1] == 0x02 && s_last_report[1][2] == 0x42,
          "KBD 52 still goes as consumer Menu Up (no report ID 1 for a media-only descriptor)");
    fire(&g_host_key_release_timer);
    execute_btstack_cmd("connect_host 00:11:22:33:44:02 pages=kbd");
    CHECK(g_hosts[1].pages == BT_PAGE_MEDIA && log_has("no page of pages= is in the host's record"), "only kbd asked: nothing changes");

    printf("[-] pages= for an address the Hub does not know\n");
    setup_hosts();
    unlink(BT_PROFILES_FILE);
    execute_btstack_cmd("connect_host 00:11:22:33:44:09 pages=media");
    CHECK(log_has("connect_host: pages= needs a paired host address, ignored") && access(BT_PROFILES_FILE, F_OK) != 0,
          "ignored, no line written");

    printf("[-] a key held while its page goes off is released as it was sent\n");
    setup_hosts();
    fifo_lines("TARGET 00:11:22:33:44:02\nKBD_DOWN 52\n");
    CHECK(s_reports[1] == 1 && s_last_report[1][1] == 0x01 && s_last_report[1][4] == 0x52, "KBD_DOWN 52 as a keyboard key");
    execute_btstack_cmd("connect_host 00:11:22:33:44:02 pages=media");
    fifo_lines("TARGET 00:11:22:33:44:02\nRELEASE\n");
    CHECK(s_reports[1] == 2 && s_last_report[1][1] == 0x01 && s_last_report[1][4] == 0, "the keyboard release goes out");
    unlink(BT_PROFILES_FILE);

    printf("[-] no keyboard release for a host without the keyboard page\n");
    setup_hosts();
    g_hosts[1].pages = BT_PAGE_MEDIA;
    fifo_lines("TARGET 00:11:22:33:44:02\nRELEASE\n");
    CHECK(s_reports[1] == 1 && s_last_report[1][1] == 0x02 && s_last_report[1][2] == 0 && s_last_report[1][3] == 0,
          "release all to a media-only host: only a1 02 00 00");

    printf("[-] press|release lines follow the pages\n");
    setup_hosts();
    g_hosts[1].pages = BT_PAGE_MEDIA;
    memset(s_drop_noted, 0, sizeof(s_drop_noted));
    fifo_lines("TARGET 00:11:22:33:44:02\na1 01 00 00 52 00 00 00 00 00|a1 01 00 00 00 00 00 00 00 00\n");
    CHECK(s_reports[1] == 0, "a keyboard press|release to a media-only host: nothing sent");
    fifo_lines("TARGET 00:11:22:33:44:02\na1 02 e9 00|a1 02 00 00\n");
    CHECK(s_reports[1] == 1 && s_last_report[1][1] == 0x02, "a consumer press|release goes out");

    printf("[-] no consumer release for a host without the media page\n");
    setup_hosts();
    g_hosts[1].pages = BT_PAGE_KBD;
    fifo_lines("TARGET 00:11:22:33:44:02\nRELEASE\n");
    CHECK(s_reports[1] == 1 && s_last_report[1][1] == 0x01, "release all: the keyboard release");
    CHECK(!g_host_crelease_timer.armed, "and no consumer release timer");

    printf("[-] mouse and raw reports follow the pages\n");
    setup_hosts();
    g_hosts[1].pages = BT_PAGE_KBD | BT_PAGE_MEDIA;
    g_active_host_idx = 1;
    fifo_lines("TARGET 00:11:22:33:44:02\nMOUSE_CLICK left\n");
    CHECK(s_reports[1] == 0, "MOUSE_CLICK: no mouse page, nothing sent");
    fifo_lines("TARGET 00:11:22:33:44:02\nMOUSE_DOWN left\n");
    CHECK(s_reports[1] == 0 && g_host_mouse_buttons == 0, "MOUSE_DOWN: nothing sent, no button kept for a later release");
    g_hosts[1].pages = BT_PAGE_MOUSE;
    fifo_lines("TARGET 00:11:22:33:44:02\nMOUSE_DOWN left\n");
    CHECK(s_reports[1] == 1 && s_last_report[1][1] == 0x03 && s_last_report[1][2] == 1, "MOUSE_DOWN with the mouse page");
    g_hosts[1].pages = BT_PAGE_KBD | BT_PAGE_MEDIA;
    fifo_lines("TARGET 00:11:22:33:44:02\nMOUSE_UP left\n");
    CHECK(s_reports[1] == 2 && s_last_report[1][1] == 0x03 && s_last_report[1][2] == 0 && g_host_mouse_buttons == 0,
          "the mouse page went off while the button was down: MOUSE_UP still releases it");
    memset(s_reports, 0, sizeof(s_reports));
    g_hosts[1].pages = BT_PAGE_MEDIA;
    memset(s_drop_noted, 0, sizeof(s_drop_noted));
    fifo_lines("TARGET 00:11:22:33:44:02\nA1010000520000000000\n");
    CHECK(s_reports[1] == 0 && log_has("Report ID 1 dropped: the target host does not get that page (more are logged"),
          "a raw keyboard report to a media-only host: dropped, the first drop logged");
    fifo_lines("TARGET 00:11:22:33:44:02\nRAW a1 03 01 00 00 00\n");
    CHECK(s_reports[1] == 0, "RAW mouse report: dropped");
    fifo_lines("TARGET 00:11:22:33:44:02\nA1024200\n");
    CHECK(s_reports[1] == 1 && s_last_report[1][1] == 0x02, "a raw consumer report goes");
    fire(&g_host_key_release_timer);

    printf("[-] the Hub serves a host's own records before it connects to it\n");
    host_mode_save(ADDR_C, BT_PROFILE_KEYBOARD, BT_PAGE_MOUSE, BT_PAGE_MOUSE);
    g_host_connecting = false;
    g_host_pairing = false;
    s_serve_sdp_calls = 0;
    try_connect_host_addr(ADDR_C);
    CHECK(s_serve_sdp_calls == 1 && s_serve_sdp_profile == BT_PROFILE_KEYBOARD && s_serve_sdp_pages == BT_PAGE_MOUSE,
          "C (not in the table yet): its saved mouse page is served");
    g_host_connecting = false;
    /* in the table: the pages it paired with, not the pages switched on */
    setup_hosts();
    g_hosts[1].paired_pages = BT_PAGE_KBD | BT_PAGE_MEDIA;
    g_hosts[1].pages = BT_PAGE_MEDIA;
    g_hosts[1].connected = false;
    s_serve_sdp_calls = 0;
    try_connect_host_addr(ADDR_B);
    CHECK(s_serve_sdp_calls == 1 && s_serve_sdp_pages == (BT_PAGE_KBD | BT_PAGE_MEDIA), "B in the table: the record it paired with");
    g_host_connecting = false;
    s_connect_status = 1;
    s_serve_sdp_calls = 0;
    try_connect_host_addr(ADDR_B);
    CHECK(s_serve_sdp_calls == 2 && s_serve_sdp_pages == BT_PAGES_ALL, "a failed connect request puts every page back");
    s_connect_status = 0;
    g_host_connecting = false;
    /* two attempts overlap: B is still paged when the attempt to C starts. B's end must not take
     * C's records; C's end puts every page back. */
    try_connect_host_addr(ADDR_B);
    g_host_connecting = false;
    try_connect_host_addr(ADDR_C);
    s_serve_sdp_calls = 0;
    bt_host_sdp_done(ADDR_B);
    CHECK(s_serve_sdp_calls == 0, "the end of B's attempt leaves C's records");
    bt_host_sdp_done(ADDR_C);
    CHECK(s_serve_sdp_calls == 1 && s_serve_sdp_profile == BT_PROFILE_KEYBOARD && s_serve_sdp_pages == BT_PAGES_ALL,
          "the end of C's attempt puts every page back");
    bt_host_sdp_done(ADDR_C);
    CHECK(s_serve_sdp_calls == 1, "once");
    g_host_connecting = false;
    unlink(BT_PROFILES_FILE);

    printf("[-] pair_host_on pages=\n");
    setup_hosts();
    execute_btstack_cmd("pair_host_on pages=kbd+media Den TV");
    CHECK(g_host_pairing && g_pairing_profile == BT_PROFILE_KEYBOARD && g_pairing_pages == (BT_PAGE_KBD | BT_PAGE_MEDIA) &&
          strcmp(g_host_name, "Den TV") == 0, "pages=kbd+media, then the name");
    execute_btstack_cmd("pair_host_off");
    CHECK(g_pairing_pages == BT_PAGES_ALL, "pair_host_off goes back to every page");
    execute_btstack_cmd("pair_host_on profile=ps3 pages=media Den TV");
    CHECK(g_pairing_profile == BT_PROFILE_PS3 && g_pairing_pages == BT_PAGES_ALL, "a PS3 pairing has no pages");
    execute_btstack_cmd("pair_host_off");
    /* what hub_daemon sends for a name that starts like an option */
    execute_btstack_cmd("pair_host_on profile=keyboard pages=kbd+media+mouse pages=x TV");
    CHECK(g_pairing_pages == BT_PAGES_ALL && strcmp(g_host_name, "pages=x TV") == 0, "each option once: the name 'pages=x TV' stays whole");
    execute_btstack_cmd("pair_host_off");

    printf("[-] the status file lists the pages\n");
    setup_hosts();
    g_hosts[1].pages = BT_PAGE_MEDIA | BT_PAGE_MOUSE;
    g_hosts[1].paired_pages = BT_PAGE_MEDIA | BT_PAGE_MOUSE;
    update_status("ready");
    char st[4096] = "";
    f = fopen(STATUS_FILE, "r");
    n = f ? fread(st, 1, sizeof(st) - 1, f) : 0;
    if (f) fclose(f);
    st[n] = '\0';
    cJSON *j = cJSON_Parse(st);
    cJSON *hosts = j ? cJSON_GetObjectItem(j, "hosts") : NULL;
    cJSON *pa = cJSON_GetObjectItem(cJSON_GetArrayItem(hosts, 0), "pages");
    cJSON *pb = cJSON_GetObjectItem(cJSON_GetArrayItem(hosts, 1), "pages");
    CHECK(cJSON_IsArray(pa) && cJSON_GetArraySize(pa) == 0, "the PS3 host A: no pages");
    CHECK(cJSON_IsArray(pb) && cJSON_GetArraySize(pb) == 2 && strcmp(cJSON_GetArrayItem(pb, 0)->valuestring, "media") == 0 &&
          strcmp(cJSON_GetArrayItem(pb, 1)->valuestring, "mouse") == 0, "B: media and mouse");
    cJSON *ppb = cJSON_GetObjectItem(cJSON_GetArrayItem(hosts, 1), "paired_pages");
    CHECK(cJSON_IsArray(ppb) && cJSON_GetArraySize(ppb) == 2 && strcmp(cJSON_GetArrayItem(ppb, 0)->valuestring, "media") == 0 &&
          strcmp(cJSON_GetArrayItem(ppb, 1)->valuestring, "mouse") == 0, "B paired with media and mouse");
    cJSON_Delete(j);
}

int main(void) {
    if (system("rm -rf " TEST_DIR " && mkdir -p " TEST_DIR) != 0) return 1;
    if (mkfifo(BTHID_FIFO, 0600) != 0) {
        perror("mkfifo");
        return 1;
    }
    poll_bthid_fifo();
    test_pin();
    test_reports();
    test_hosts();
    test_pages();
    test_glue();
    test_limit();
    if (g_bthid_fifo_fd >= 0) close(g_bthid_fifo_fd);
    if (system("rm -rf " TEST_DIR) != 0) return 1;
    if (s_fail) return 1;
    printf("[+] test_bt_ps3_pin: PIN pairing, BD Remote reports, PS3 hosts and the profile file\n");
    return 0;
}
