/* hub_btstack on the host: bt_state.c, bt_hid.c, bt_cmd.c and bt_pairing.c built together against a
 * fake BTstack (types and functions below; the real headers are skipped through their guards).
 * Timers do not run by themselves: the test fires them. Files go to TEST_DIR.
 *
 * Checks, each against what the old code did:
 *   - Bluetooth addresses: only "XX:XX:XX:XX:XX:XX" is an address; connect_host and
 *     disconnect_host with something else do nothing (it used to mean "every host"); a TARGET that
 *     cannot be used drops the keys behind it (they went to the previous host)
 *   - the kept wake key: names its host, a stale one is replaced, it is dropped when the Hub is off
 *     or the reconnect gives up, and only the host it was kept for takes it
 *   - keys and buttons put down with no release behind them (raw reports, a modifier-only report,
 *     a mouse button) are released after the hold time; mouse deltas are clamped, not wrapped
 *   - text is typed from a timer, one character per tick, on the host it was meant for
 *   - a stale command file is not run; a key store replaced on disk (restore) restarts hub_btstack
 *   - host table: no gap_disconnect(0) for a host that never had a link, a host that cannot be
 *     tried now waits for its turn, the pinned BLE remote is found in bt_remote_map.json, the
 *     default-host scan stays inside its buffer, the status file is replaced whole
 *   - the seconds of connect_host end the attempts to connect the host: the loop, a page that fails
 *     after it and the host's turn in the queue; a new key starts them again. Without them there is
 *     no limit
 *   - BLE: forget cancels a connection being set up; the key store gets a record only on change
 *   - hosts that do not answer take turns, on a radio that pages one host at a time: a turn ends with
 *     its page, so the next host is not refused; who gets a turn, and when nobody does
 *   - link ends for hub_daemon's device state (docs/API.md 13.2): a connection attempt that gets
 *     no answer is "timeout", one the Hub cancelled or a link it closed itself (disconnect_host,
 *     pairing mode) is "hub", another failure "failed", each with the time; a connected host
 *     shows none
 *   - a host whose link was lost is connected again when the running activity uses it, also when
 *     keys go to another host; one that closed its link itself, or that the activity does not use,
 *     is left alone */
#include "bt_fake_btstack.h"
#define ACTIVITIES_FILE TEST_DIR "/activities.json"

/* Each read of the activities' file by the code below, counted */
static int s_config_reads;
static FILE *counted_fopen(const char *path, const char *mode) {
    if (strcmp(path, ACTIVITIES_FILE) == 0 && mode[0] == 'r') s_config_reads++;
    return fopen(path, mode);
}
#define fopen counted_fopen

/* ---- the code ---- */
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

/* The sleep calls of libc, counted. The code above is built into this file, so these definitions
 * are the ones it calls; each still sleeps (straight system call). The text check counts calls
 * instead of timing them, so a slow machine cannot fail it. */
#include <sys/syscall.h>
#include <unistd.h>
static int s_sleep_calls;
int nanosleep(const struct timespec *req, struct timespec *rem) {
    s_sleep_calls++;
    return (int)syscall(SYS_nanosleep, req, rem);
}
int clock_nanosleep(clockid_t clk, int flags, const struct timespec *req, struct timespec *rem) {
    s_sleep_calls++;
    return (int)syscall(SYS_clock_nanosleep, clk, flags, req, rem) == 0 ? 0 : errno;
}
int usleep(useconds_t us) {
    s_sleep_calls++;
    struct timespec ts = { (time_t)(us / 1000000), (long)(us % 1000000) * 1000 };
    return (int)syscall(SYS_nanosleep, &ts, NULL);
}
unsigned int sleep(unsigned int s) {
    s_sleep_calls++;
    struct timespec ts = { (time_t)s, 0 };
    return syscall(SYS_nanosleep, &ts, NULL) == 0 ? 0 : s;
}

/* The clock: the real one, or the one of the simulated radio (sim_begin()) while it runs */
static uint64_t s_sim_ms;
time_t time(time_t *out) {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    time_t now = s_sim_ms ? (time_t)(s_sim_ms / 1000) : ts.tv_sec;
    if (out) *out = now;
    return now;
}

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

/* hosts A (connected, cid 0x41) and B (not connected); target A */
static void setup_hosts(void) {
    memset(g_hosts, 0, sizeof(g_hosts));
    for (int i = 0; i < MAX_HOST_CONNS; i++) g_hosts[i].acl_handle = HCI_CON_HANDLE_INVALID;
    memcpy(g_hosts[0].addr, ADDR_A, 6);
    g_hosts[0].connected = true;
    g_hosts[0].hid_cid = 0x41;
    memcpy(g_hosts[1].addr, ADDR_B, 6);
    g_active_host_idx = 0;
    g_host_reconnect_active = false;
    g_host_connecting = false;
    g_pending_wake_btn[0] = '\0';
    g_host_pending_release_type = 0;
    g_host_pending_cid = 0;
    g_host_mouse_buttons = 0;
    btstack_run_loop_remove_timer(&g_host_key_release_timer);
    btstack_run_loop_remove_timer(&g_host_mrelease_timer);
    memset(s_reports, 0, sizeof(s_reports));
    snprintf(s_activity, sizeof(s_activity), "1");
    rq_clear();
    reset_calls();
}

static void write_file(const char *path, const char *text) {
    FILE *f = fopen(path, "w");
    if (f) {
        fputs(text, f);
        fclose(f);
    }
}

static void fifo_lines(const char *text) {
    int fd = open(BTHID_FIFO, O_WRONLY | O_NONBLOCK);
    if (fd < 0) {
        printf("[-] FAIL: cannot open the test pipe: %s\n", strerror(errno));
        s_fail = 1;
        return;
    }
    if (write(fd, text, strlen(text)) < 0) s_fail = 1;
    close(fd);
    poll_bthid_fifo();
}

static void test_addresses(void) {
    printf("[-] addresses\n");
    bd_addr_t a;
    CHECK(parse_bd_addr("00:11:22:33:44:5f", a) && a[5] == 0x5f, "a full address parses");
    CHECK(parse_bd_addr("00:11:22:33:44:55 30", a), "an address followed by a duration parses");
    CHECK(!parse_bd_addr("0:1:2:3:4:5", a), "one-digit bytes are not an address");
    CHECK(!parse_bd_addr(" 00:11:22:33:44:55", a), "leading blanks are not an address");
    CHECK(!parse_bd_addr("00:11:22:33:44:55x", a), "text after the sixth byte is not an address");
    CHECK(!parse_bd_addr("001122334455", a), "no colons is not an address");

    setup_hosts();
    g_hosts[1].connected = true;
    g_hosts[1].hid_cid = 0x42;
    execute_btstack_cmd("disconnect_host 001122334401");
    CHECK(count_calls("hid_device_disconnect") == 0, "disconnect_host with a wrong address closes no host (it closed every host)");
    execute_btstack_cmd("disconnect_host 00:11:22:33:44:02");
    CHECK(count_calls("hid_device_disconnect 0042") == 1 && count_calls("hid_device_disconnect") == 1, "disconnect_host with an address closes that host only");
    setup_hosts();
    execute_btstack_cmd("connect_host xx");
    CHECK(count_calls("hid_device_connect") == 0, "connect_host with a wrong address does nothing");
    execute_btstack_cmd("connect_host 30");
    CHECK(count_calls("hid_device_connect") == 0 && !g_host_reconnect_active, "connect_host <duration> is \"no address\": the target A is connected already");

    printf("[-] TARGET that cannot be used\n");
    setup_hosts();
    fifo_lines("TARGET not-an-address\nKBD 52\n");
    CHECK(s_reports[0] == 0, "the key after a TARGET that is no address is not sent to the previous host A");
    fifo_lines("TARGET 0:1:2:3:4:5\nKBD 52\n");
    CHECK(s_reports[0] == 0, "the key after a TARGET that does not parse is not sent to the previous host A");
    CHECK(count_calls("hid_device_connect") == 0 && !g_host_reconnect_active, "and no host is reconnected for it");
    fifo_lines("TARGET 00:11:22:33:44:01\nKBD 52\n");
    CHECK(s_reports[0] == 1, "a valid TARGET afterwards routes keys again");
}

static void test_wake_key(void) {
    printf("[-] the kept wake key\n");
    setup_hosts();
    g_active_host_idx = 1; /* B, link down */
    snprintf(g_pending_wake_btn, sizeof(g_pending_wake_btn), "CONSUMER 0030");
    g_pending_wake_time = time(NULL) - 60;
    send_host_consumer_report(0x0223);
    CHECK(strstr(g_pending_wake_btn, "0223") != NULL, "a stale kept key is replaced by the new one (it blocked it): '%s'", g_pending_wake_btn);
    CHECK(strstr(g_pending_wake_btn, "@00:11:22:33:44:02") != NULL, "the kept key names its host: '%s'", g_pending_wake_btn);
    send_host_consumer_report(0x0030);
    CHECK(strstr(g_pending_wake_btn, "0223") != NULL, "a fresh key for the same host stays (the power-on key)");
    char out[64];
    CHECK(!wake_key_take(ADDR_A, out, sizeof(out)) && g_pending_wake_btn[0], "host A opening does not take B's key");
    CHECK(wake_key_take(ADDR_B, out, sizeof(out)) && strcmp(out, "CONSUMER 0223") == 0 && !g_pending_wake_btn[0], "host B takes it: '%s'", out);

    setup_hosts();
    g_active_host_idx = 1;
    snprintf(s_activity, sizeof(s_activity), "-1");
    send_host_consumer_report(0x0032);
    CHECK(!g_pending_wake_btn[0], "Hub off: the reconnect is refused and no key is kept for a later start");

    setup_hosts();
    g_active_host_idx = 1;
    send_host_consumer_report(0x0223);
    memcpy(g_host_reconnect_target, ADDR_B, 6);
    g_host_reconnect_active = true;
    g_host_reconnect_attempts = MAX_HOST_RECONNECT_ATTEMPTS;
    g_host_connecting = false;
    host_reconnect_timer_handler(&g_host_reconnect_timer);
    CHECK(!g_pending_wake_btn[0], "the key is dropped when the reconnect to its host gives up");

    setup_hosts();
    g_active_host_idx = BT_HOST_IDX_NONE;
    send_host_keyboard_report(0, 0x52);
    CHECK(!g_pending_wake_btn[0] && count_calls("hid_device_connect") == 0 && !g_host_reconnect_active,
          "a key for a target that cannot be used is dropped: not kept, no reconnect");
    execute_btstack_cmd("stop_reconnect");

    /* "adv_listen" starts with neither "scan" nor "adv ": it must reach its own handler */
    g_user_scan_active = false;
    int before = s_listen_cmds;
    execute_btstack_cmd("adv_listen switch2-wake 30 53050100037E05\n");
    CHECK(s_listen_cmds == before + 1 && !g_user_scan_active, "adv_listen goes to the listen handler, not the remote scan");

    /* the user's remote scan wins over a plugin's listen: the listen ends first */
    g_adv_listen_active = true;
    int ends = s_listen_ends;
    execute_btstack_cmd("scan\n");
    CHECK(s_listen_ends == ends + 1 && !g_adv_listen_active && g_user_scan_active, "a remote scan ends a listen");
    execute_btstack_cmd("stop_scan\n");
}

static void test_releases(void) {
    printf("[-] keys and buttons with no release behind them\n");
    setup_hosts();
    fifo_lines("A1010200000000000000\n");
    CHECK(g_host_pending_release_type == 1 && g_host_key_release_timer.armed, "a report holding only a modifier gets a release");
    fire(&g_host_key_release_timer);
    CHECK(s_last_report[0][1] == 0x01 && s_last_report[0][2] == 0 && s_last_report[0][4] == 0, "and the host gets it");

    setup_hosts();
    fifo_lines("RAW a1 01 00 00 52 00 00 00 00 00\n");
    CHECK(g_host_pending_release_type == 1 && g_host_key_release_timer.armed && g_host_key_release_timer.timeout == HOST_RAW_HOLD_MS,
          "a RAW key down is released after the hold time");
    fifo_lines("RAW a1 01 00 00 00 00 00 00 00 00\n");
    CHECK(g_host_pending_release_type == 0 && !g_host_key_release_timer.armed, "a RAW release by the writer ends the hold");

    setup_hosts();
    fifo_lines("a10200e9|\n");
    CHECK(g_host_pending_release_type == 2 && g_host_key_release_timer.armed, "\"press|\" with no release part is released after the hold time");

    setup_hosts();
    send_host_mouse_report(0x01, 0, 0, 0);
    CHECK(g_host_mrelease_timer.armed && g_host_mrelease_timer.timeout == HOST_MOUSE_HOLD_MS, "a mouse button held with no later report gets a release");
    fire(&g_host_mrelease_timer);
    CHECK(s_last_report[0][1] == 0x03 && s_last_report[0][2] == 0 && g_host_mouse_buttons == 0, "and the host gets it");

    printf("[-] mouse deltas\n");
    setup_hosts();
    fifo_lines("MOUSE 0 200 -300 0\n");
    CHECK((int8_t)s_last_report[0][3] == 127 && (int8_t)s_last_report[0][4] == -127, "200 and -300 are clamped to 127 and -127 (200 was sent as -56): %d %d",
          (int8_t)s_last_report[0][3], (int8_t)s_last_report[0][4]);
    fifo_lines("MOUSE_WHEEL 129\n");
    CHECK((int8_t)s_last_report[0][5] == 127, "the wheel too");
}

static void test_text(void) {
    printf("[-] text\n");
    setup_hosts();
    g_hosts[1].connected = true;
    g_hosts[1].hid_cid = 0x42;
    s_sleep_calls = 0;
    send_host_text("abc");
    int sleeps = s_sleep_calls;
    CHECK(s_reports[0] == 1 && s_text_timer.armed && sleeps == 0, "one character typed at once, the rest from a timer (no sleep: %d sleep calls)", sleeps);
    g_active_host_idx = 1; /* another key chooses host B meanwhile */
    while (s_text_timer.armed) fire(&s_text_timer);
    fire(&g_host_key_release_timer);
    CHECK(s_reports[1] == 0, "the rest of the text still goes to host A, not to the new target B");
    CHECK(s_last_report[0][4] == 0, "and the last character is released");

    /* a second text while the first is being typed: the room of the characters already typed is
     * used again (the queue holds HOST_TEXT_MAX = 1024) */
    setup_hosts();
    char text[1001];
    memset(text, 'a', 1000);
    text[1000] = '\0';
    send_host_text(text);
    for (int i = 0; i < 899 && s_text_timer.armed; i++) fire(&s_text_timer);
    CHECK(s_text_len - s_text_pos == 100, "900 of 1000 characters typed, 100 waiting (%zu)", s_text_len - s_text_pos);
    text[900] = '\0';
    send_host_text(text);
    CHECK(s_text_len - s_text_pos == 1000, "a second text of 900 waits whole behind them (%zu waiting)", s_text_len - s_text_pos);
    while (s_text_timer.armed) fire(&s_text_timer);
    fire(&g_host_key_release_timer);
    CHECK(s_text_len == 0 && s_text_pos == 0, "and the queue is empty after both");
}

static void test_files(void) {
    printf("[-] command file and key store\n");
    setup_hosts();
    write_file(CMD_FILE, "disconnect_host 00:11:22:33:44:01\n");
    struct utimbuf ut = {time(NULL) - 120, time(NULL) - 120};
    utime(CMD_FILE, &ut);
    check_command_file();
    CHECK(count_calls("hid_device_disconnect") == 0 && access(CMD_FILE, F_OK) != 0, "a command file written long ago is dropped, not run");
    write_file(CMD_FILE, "disconnect_host 00:11:22:33:44:01\n");
    check_command_file();
    CHECK(count_calls("hid_device_disconnect 0041") == 1, "a fresh one is run");

    write_file(TLV_DB_PATH, "old");
    init_cmd_socket();
    g_running = 1;
    s_exit_calls = 0;
    execute_btstack_cmd("reload_map");
    CHECK(g_running == 1 && s_exit_calls == 0, "reload_map with the same key store keeps running");
    write_file(TEST_DIR "/keys.new", "restored");
    rename(TEST_DIR "/keys.new", TLV_DB_PATH);
    execute_btstack_cmd("reload_map");
    CHECK(g_running == 0, "after a restore replaced the key store, reload_map makes hub_btstack start again");
    CHECK(s_exit_calls == 1, "and leaves the run loop at once, not at the next command poll");
    g_running = 1;
    cleanup_cmd_socket();

    tlv_impl = &s_fake_tlv;
    s_store_calls = 0;
    bt_tlv_store_if_changed(TLV_TAG_HIDR, ADDR_A, 6);
    bt_tlv_store_if_changed(TLV_TAG_HIDR, ADDR_A, 6);
    bt_tlv_store_if_changed(TLV_TAG_HIDR, ADDR_A, 6);
    CHECK(s_store_calls == 1, "the same address stored three times is one record (%d)", s_store_calls);
    bt_tlv_store_if_changed(TLV_TAG_HIDR, ADDR_B, 6);
    CHECK(s_store_calls == 2, "a new address is stored");
    tlv_impl = NULL;
}

/* The reconnect loop runs for this host */
static bool loop_for(const uint8_t addr[6]) {
    return g_host_reconnect_active && memcmp(g_host_reconnect_target, addr, 6) == 0;
}

/* A radio as the Hub's, with hosts A, B and C that are off: it pages one host at a time. A page ends
 * after 15.36 s (0x04); a request for another host during it is refused at once (0x0c); one more for
 * the host being paged changes nothing. The reconnect loop's timer runs on the same clock. */
#define SIM_START 1700000000000ull
#define SIM_PAGE_MS 15360
typedef struct {
    int pages, refused;
    uint64_t first, last; /* ms from the start to its first and last page */
    bool setting_up;
    uint64_t fails_at;
    uint8_t status;
} sim_host_t;
static sim_host_t s_sim[3];
#define SIM_A s_sim[0]
#define SIM_B s_sim[1]
#define SIM_C s_sim[2]
static uint64_t s_sim_page_end, s_sim_timer_at;
static bool s_sim_silent; /* the event that ends an attempt never comes */

static void sim_connect(const uint8_t *addr) {
    sim_host_t *h = &s_sim[addr[5] - 1];
    if (h->setting_up) return;
    h->setting_up = true;
    if (s_sim_ms < s_sim_page_end) {
        h->refused++;
        h->status = 0x0c;
        h->fails_at = s_sim_ms + 20;
        return;
    }
    h->last = s_sim_ms - SIM_START;
    if (h->pages++ == 0) h->first = h->last;
    h->status = 0x04;
    h->fails_at = s_sim_page_end = s_sim_ms + SIM_PAGE_MS;
}

static void sim_timer(btstack_timer_source_t *ts) {
    if (ts == &g_host_reconnect_timer) s_sim_timer_at = s_sim_ms + ts->timeout;
}

/* Until so many seconds after the start, or until the loop ended */
static void sim_run(unsigned int until_s) {
    static const uint8_t *const addrs[3] = { ADDR_A, ADDR_B, ADDR_C };
    while (g_host_reconnect_active && s_sim_ms < SIM_START + until_s * 1000ull) {
        s_sim_ms += 20;
        for (int i = 0; i < 3; i++) {
            if (!s_sim[i].setting_up || s_sim_silent || s_sim_ms < s_sim[i].fails_at) continue;
            s_sim[i].setting_up = false;
            bt_host_sdp_done(addrs[i]);
            host_open_failed(addrs[i], 0, s_sim[i].status);
        }
        if (s_sim_ms >= s_sim_timer_at) fire(&g_host_reconnect_timer);
    }
}
#define SIM_ALL 2000 /* s: longer than any loop here */

/* The activity runs, no host is connected and the loop for A starts */
static void sim_begin(const char *activity) {
    setup_hosts();
    g_hosts[0].connected = g_hosts[1].connected = false;
    g_hosts[0].hid_cid = g_hosts[1].hid_cid = 0;
    register_host_target(ADDR_C, NULL);
    snprintf(s_activity, sizeof(s_activity), "%s", activity);
    memset(s_sim, 0, sizeof(s_sim));
    s_sim_ms = SIM_START;
    s_sim_page_end = 0;
    s_sim_silent = false;
    s_config_reads = 0;
    s_fake_on_connect = sim_connect;
    s_fake_on_add_timer = sim_timer;
    start_host_reconnect(ADDR_A, MAX_HOST_RECONNECT_ATTEMPTS);
}

static void sim_end(void) {
    stop_host_reconnect();
    s_fake_on_connect = NULL;
    s_fake_on_add_timer = NULL;
    s_sim_ms = 0;
}

/* Its first page began right after page n of the hosts before it (the loop looks every 1 or 2 s) */
static bool after_page(const sim_host_t *h, int n) {
    return h->pages && h->first >= (uint64_t)n * SIM_PAGE_MS && h->first <= (uint64_t)n * (SIM_PAGE_MS + 2000);
}
#define KEY_FOR_A "TARGET 00:11:22:33:44:01\nCONSUMER 0223\n"
#define KEY_FOR_B "TARGET 00:11:22:33:44:02\nCONSUMER 0223\n"

static void link_ends(int i, uint8_t reason, unsigned int ms_between);

static void test_turns(void) {
    printf("[-] hosts that do not answer take turns\n");
    write_file(DEVICES_FILE, "{\"devices\":[{\"id\":\"1\",\"type\":\"BT\",\"bdaddr\":\"00:11:22:33:44:01\"},"
                             "{\"id\":\"2\",\"type\":\"BT\",\"bdaddr\":\"00:11:22:33:44:02\",\"btAutoReconnect\":0},"
                             "{\"id\":\"3\",\"type\":\"BT\",\"bdaddr\":\"00:11:22:33:44:03\"}]}");
    write_file(ACTIVITIES_FILE, "{\"activities\":[{\"id\":\"1\",\"deviceIds\":[\"1\",\"2\"]},{\"id\":\"2\",\"deviceIds\":[\"1\"]},"
                                "{\"id\":\"3\",\"deviceIds\":[\"1\",\"3\"]}]}");
    sim_begin("1");
    host_waits(ADDR_B, 0);
    sim_run(SIM_ALL);
    CHECK(after_page(&SIM_B, 1), "both of the activity: B's turn comes when A's page ended (%d ms)", (int)SIM_B.first);
    CHECK(!g_host_reconnect_active && rq_count() == 0, "both give up in the end");
    CHECK(SIM_A.pages >= 6 && SIM_B.pages >= 6, "each host is really paged (A %d, B %d times; B was twice)", SIM_A.pages, SIM_B.pages);
    CHECK(SIM_A.refused + SIM_B.refused <= 1, "and no turn goes to refused attempts (%d; it was 22)", SIM_A.refused + SIM_B.refused);

    sim_begin("2");
    host_waits(ADDR_B, 0); /* connected before a restart, for example */
    sim_run(SIM_ALL);
    CHECK(SIM_A.pages >= 6 && SIM_B.pages && SIM_B.first > SIM_A.last, "the activity uses only A: B waits until A gave up (A's last page at %d ms, B's first at %d ms)",
          (int)SIM_A.last, (int)SIM_B.first);
    CHECK(s_config_reads <= SIM_A.pages, "the config is read once a turn (%d times)", s_config_reads);

    sim_begin("1");
    sim_run(40); /* the third page of A */
    host_waits(ADDR_B, 0);
    sim_run(60);
    CHECK(after_page(&SIM_B, 3) && SIM_B.refused == 0, "B asked for when A was tried for long: it too waits for the end of the page (%d ms, %d refused)",
          (int)SIM_B.first, SIM_B.refused);

    sim_begin("1");
    s_sim_silent = true;
    host_waits(ADDR_B, 0);
    sim_run(40);
    CHECK(count_calls("hid_device_connect 02") > 0, "an attempt whose end is never reported does not keep the turn for ever");

    sim_begin("2");
    sim_run(2);
    fifo_lines(KEY_FOR_B); /* 10 s old before the page of A ends */
    CHECK(memcmp(g_host_reconnect_target, ADDR_A, 6) == 0 && rq_count() == 1, "a key for B while A is tried: B waits");
    sim_run(60);
    CHECK(after_page(&SIM_B, 1), "its turn comes, though the activity does not use it and the key is too old by then (%d ms)", (int)SIM_B.first);

    sim_begin("2");
    host_waits(ADDR_C, 0);
    sim_run(8);
    fifo_lines(KEY_FOR_B);
    sim_run(SIM_ALL);
    CHECK(after_page(&SIM_B, 1) && SIM_C.pages && SIM_C.first > SIM_A.last, "a key gives a turn only to its own host: C, which waits longer, gets none");

    sim_begin("3");
    host_waits(ADDR_C, 0);
    sim_run(8);
    fifo_lines(KEY_FOR_B);
    sim_run(60);
    CHECK(after_page(&SIM_B, 1) && after_page(&SIM_C, 2), "the host of a fresh key goes before one of the activity (B %d, C %d ms)", (int)SIM_B.first, (int)SIM_C.first);

    sim_begin("3");
    host_waits(ADDR_C, 0);
    sim_run(2);
    fifo_lines(KEY_FOR_B);
    sim_run(60);
    CHECK(after_page(&SIM_C, 1) && after_page(&SIM_B, 2), "that of a key too old to be sent takes its place in the queue (C %d, B %d ms)", (int)SIM_C.first, (int)SIM_B.first);

    sim_begin("1");
    host_waits(ADDR_B, 0);
    sim_run(8);
    fifo_lines(KEY_FOR_A); /* for the loop's own host */
    sim_run(60);
    CHECK(after_page(&SIM_B, 2), "a fresh key is kept for A: A has another turn (%d ms)", (int)SIM_B.first);

    sim_begin("1");
    host_waits(ADDR_B, 0);
    sim_run(2);
    fifo_lines(KEY_FOR_A);
    sim_run(60);
    CHECK(after_page(&SIM_B, 1), "a key too old to be sent keeps no turn (%d ms)", (int)SIM_B.first);

    sim_begin("1");
    host_waits(ADDR_B, 0);
    g_host_pairing = true;
    sim_run(60);
    CHECK(loop_for(ADDR_A) && SIM_B.pages + SIM_B.refused == 0 && rq_count() == 1, "pairing mode: no turns");
    g_host_pairing = false;

    sim_begin("1");
    sim_run(8);
    fifo_lines(KEY_FOR_B);
    snprintf(s_activity, sizeof(s_activity), "-1");
    sim_run(60);
    CHECK(loop_for(ADDR_A) && SIM_B.pages + SIM_B.refused == 0 && rq_count() == 1, "Hub off: no turns, also with a key kept, and B is not lost");

    sim_begin("1");
    host_waits(ADDR_B, 0);
    sim_run(35); /* A's second turn */
    int tries = host_tries(ADDR_B);
    execute_btstack_cmd("connect_host 00:11:22:33:44:02");
    CHECK(loop_for(ADDR_A) && tries >= 3 && host_tries(ADDR_B) == 0, "asked for again while it waits: B's attempts start anew (%d, then %d)", tries, host_tries(ADDR_B));
    sim_end();

    sim_begin("3");
    host_tries_set(ADDR_C, 21); /* from the turns before it connected */
    g_hosts[2].connected = true;
    g_hosts[2].hid_cid = 0x43;
    g_hosts[2].acl_handle = 0x4e;
    link_ends(2, 0x08, 0);
    CHECK(rq_count() == 1 && host_tries(ADDR_C) == 0, "a host that connected and lost its link waits with no attempts (%d)", host_tries(ADDR_C));

    sim_begin("1");
    host_tries_set(ADDR_B, 20);
    execute_btstack_cmd("host_forget 00:11:22:33:44:02");
    register_host_target(ADDR_B, NULL);
    CHECK(host_tries(ADDR_B) == 0, "a host in the slot of a forgotten one starts its attempts anew (%d)", host_tries(ADDR_B));
    sim_end();
    unlink(DEVICES_FILE);
    unlink(ACTIVITIES_FILE);
}

static void test_hosts(void) {
    printf("[-] host table and connections\n");
    setup_hosts();
    memset(g_hosts, 0, sizeof(g_hosts));
    host_conn_t *h = register_host_target(ADDR_B, NULL);
    CHECK(h && h->acl_handle == HCI_CON_HANDLE_INVALID, "a new host entry has no connection handle (it had 0, a valid handle)");

    setup_hosts();
    g_host_connecting = true;
    g_host_connecting_start = time(NULL);
    try_connect_host_addr(ADDR_B);
    CHECK(rq_count() == 1, "a host that cannot be tried while another attempt runs waits for its turn");
    execute_btstack_cmd("connect_host 00:11:22:33:44:03");
    CHECK(rq_count() == 2, "connect_host during another attempt queues the host (it was dropped)");
    g_host_connecting = false;

    test_turns();

    printf("[-] pinned BLE remote and default host\n");
    unlink(TARGET_FILE);
    write_file(MAP_FILE, "{\n\t\"remote\":\t{\n\t\t\"bdaddr\":\t\"00:11:22:33:44:05\"\n\t}\n}\n");
    bd_addr_t a;
    CHECK(get_pinned_target(a) == 1 && a[5] == 0x05, "the remote's address is found in bt_remote_map.json");
    write_file(MAP_FILE, "{\"remote\":{}}");
    CHECK(get_pinned_target(a) == 0, "a map without an address pins nothing");
    /* a map with some keys is longer than 1 KB */
    char *keys = malloc(20000);
    int kl = snprintf(keys, 20000, "{\"remote\":{\"bdaddr\":\"00:11:22:33:44:06\"},\"activities\":{\"1\":{\"k0\":{}");
    for (int i = 1; i < 200; i++)
        kl += snprintf(keys + kl, 20000 - (size_t)kl, ",\"k%d\":{\"action\":\"device_cmd\",\"deviceId\":\"1\",\"command\":\"Up\"}", i);
    kl += snprintf(keys + kl, 20000 - (size_t)kl, "}}}");
    write_file(MAP_FILE, keys);
    free(keys);
    CHECK(get_pinned_target(a) == 1 && a[5] == 0x06, "the address in a map of %d bytes is found", kl);
    CHECK(get_pinned_target(a) == 1 && a[5] == 0x06, "also when asked again (the map is read once)");
    write_file(MAP_FILE, "{\"remote\":{}}");
    CHECK(get_pinned_target(a) == 0, "and is gone once the map has none");

    unlink(HOST_TARGET_FILE);
    char big[4200];
    memset(big, ' ', sizeof(big));
    memcpy(big + 4083, "00:11:22:33:4", 13);
    big[sizeof(big) - 1] = '\0';
    write_file(DEVICES_FILE, big);
    CHECK(get_pinned_host_target(a) == 0, "an address cut by the end of the buffer is not read past the buffer");
    write_file(HOST_TARGET_FILE, "");
    init_known_hosts();
    CHECK(access(HOST_TARGET_FILE, F_OK) != 0, "an empty default host file is removed at start (it was never rewritten)");

    printf("[-] status file and BLE\n");
    update_status("ready");
    FILE *f = fopen(STATUS_FILE, "r");
    char st[512] = "";
    size_t n = f ? fread(st, 1, sizeof(st) - 1, f) : 0;
    if (f) fclose(f);
    st[n] = '\0';
    CHECK(strstr(st, "\"state\"") != NULL && access(STATUS_FILE ".new", F_OK) != 0, "the status file is written whole and renamed into place");

    reset_calls();
    app_state = APP_CONNECTING;
    forget_ble_remote();
    CHECK(count_calls("gap_connect_cancel") == 1, "forget cancels a connection to the remote being set up");
    reset_calls();
    app_state = APP_IDLE;
    forget_ble_remote();
    CHECK(count_calls("gap_connect_cancel") == 0, "and does nothing of the kind otherwise");
}

/* The status file as text (at most 4 KB) */
static void read_status(char *st, size_t cap) {
    FILE *f = fopen(STATUS_FILE, "r");
    size_t n = f ? fread(st, 1, cap - 1, f) : 0;
    if (f) fclose(f);
    st[n] = '\0';
}

/* The host entry of addr in the status file (from its "addr" up to the closing brace) */
static void host_json(const char *st, const char *addr, char *out, size_t cap) {
    out[0] = '\0';
    char key[40];
    snprintf(key, sizeof(key), "{\"addr\": \"%s\"", addr);
    const char *p = strstr(st, key);
    if (!p) return;
    const char *e = strchr(p, '}');
    size_t n = e ? (size_t)(e - p + 1) : strlen(p);
    if (n >= cap) n = cap - 1;
    memcpy(out, p, n);
    out[n] = '\0';
}

static void test_try_limit(void) {
    printf("[-] the seconds of connect_host\n");
    setup_hosts();
    execute_btstack_cmd("connect_host 00:11:22:33:44:02 1");
    CHECK(g_host_reconnect_active, "connect_host with 1 s: the loop runs");
    g_host_connecting = false; /* the attempt had its 5 s */
    fire(&g_host_reconnect_timer);
    CHECK(g_host_reconnect_active && count_calls("hid_device_connect 02") == 2, "and tries again within the time");
    usleep(1100 * 1000);
    fire(&g_host_reconnect_timer);
    CHECK(!g_host_reconnect_active, "after the time it ends (it went on for 25 attempts)");
    host_open_failed(ADDR_B, 0, 0x04);
    CHECK(!g_host_reconnect_active, "the page that fails afterwards does not start it again");
    rq_push(ADDR_B);
    host_reconnect_next();
    CHECK(!g_host_reconnect_active && rq_count() == 0, "nor does its turn in the queue");
    fifo_lines("TARGET 00:11:22:33:44:02\nCONSUMER 0223\n");
    fire(&g_host_reconnect_timer);
    CHECK(g_host_reconnect_active && g_pending_wake_btn[0], "a new key connects it again and is kept");
    usleep(1100 * 1000);
    fire(&g_host_reconnect_timer);
    host_open_failed(ADDR_B, 0, 0x04);
    CHECK(!g_host_reconnect_active, "for the same time again, not without a limit");

    setup_hosts();
    execute_btstack_cmd("connect_host 00:11:22:33:44:02 1");
    execute_btstack_cmd("connect_host 00:11:22:33:44:02 0"); /* a device without the setting */
    usleep(1100 * 1000);
    fire(&g_host_reconnect_timer);
    CHECK(g_host_reconnect_active, "0 seconds, or none: no limit");
    stop_host_reconnect();
    host_open_failed(ADDR_B, 0, 0x04);
    CHECK(g_host_reconnect_active, "and a failed page starts the loop again while the activity runs");

    setup_hosts();
    execute_btstack_cmd("connect_host 00:11:22:33:44:02 1");
    host_link_up(&g_hosts[1]);
    usleep(1100 * 1000);
    host_open_failed(ADDR_B, 0, 0x04);
    CHECK(g_host_reconnect_active, "once the host has connected, the limit is gone");
}

static void test_link_ends(void) {
    printf("[-] link ends for the device state\n");
    char st[4096], hj[512];

    CHECK(bt_link_end_open_failed(0x04, false) == BT_LINK_END_TIMEOUT, "page timeout (0x04) is a timeout");
    CHECK(bt_link_end_open_failed(0x08, false) == BT_LINK_END_TIMEOUT, "a connection timeout too");
    CHECK(bt_link_end_open_failed(0x10, false) == BT_LINK_END_FAILED &&
          bt_link_end_open_failed(0x22, false) == BT_LINK_END_FAILED &&
          bt_link_end_open_failed(0x69, false) == BT_LINK_END_FAILED,
          "accept, LMP and L2CAP timeouts come after the host's radio answered: only failed");
    CHECK(bt_link_end_open_failed(0x16, false) == BT_LINK_END_HUB, "an attempt the Hub cancelled (0x16) is the Hub's");
    CHECK(bt_link_end_open_failed(0x04, true) == BT_LINK_END_HUB, "a timeout after the Hub asked for the close is the Hub's");
    CHECK(bt_link_end_open_failed(0x05, false) == BT_LINK_END_FAILED, "another failure (authentication) is only failed");
    CHECK(bt_link_end_acl(0x13, false) == BT_LINK_END_HOST && bt_link_end_acl(0x08, false) == BT_LINK_END_HOST,
          "an ACL drop by the host or out of range is the host's");
    CHECK(bt_link_end_acl(0x16, false) == BT_LINK_END_HUB && bt_link_end_acl(0x13, true) == BT_LINK_END_HUB,
          "an ACL drop by the local host, or after the Hub asked, is the Hub's");

    setup_hosts();
    snprintf(s_activity, sizeof(s_activity), "-1"); /* no reconnect loops in this test */
    update_status("ready");
    read_status(st, sizeof(st));
    host_json(st, "00:11:22:33:44:01", hj, sizeof(hj));
    CHECK(strstr(hj, "\"link_end\": null") != NULL && strstr(hj, "\"link_ms\": 0") != NULL,
          "a host with no link event since the start: link_end null, link_ms 0 (%s)", hj);

    host_open_failed(ADDR_B, 0, 0x04);
    read_status(st, sizeof(st));
    host_json(st, "00:11:22:33:44:02", hj, sizeof(hj));
    CHECK(strstr(hj, "\"link_end\": \"timeout\"") != NULL && strstr(hj, "\"link_ms\": 0") == NULL,
          "an attempt with no answer is written as timeout, with its time (%s)", hj);

    host_open_failed(ADDR_B, 0, 0x05);
    read_status(st, sizeof(st));
    host_json(st, "00:11:22:33:44:02", hj, sizeof(hj));
    CHECK(strstr(hj, "\"link_end\": \"failed\"") != NULL, "a refused attempt is written as failed (%s)", hj);

    reset_calls();
    execute_btstack_cmd("disconnect_host 00:11:22:33:44:01");
    CHECK(g_hosts[0].hub_close && count_calls("hid_device_disconnect") == 1,
          "disconnect_host marks the close as the Hub's before it closes the channel");
    host_link_hid_closed(&g_hosts[0]); /* bt_main.c's HID close event */
    CHECK(g_hosts[0].link_end == BT_LINK_END_HUB && !g_hosts[0].hub_close && g_hosts[0].link_ms > 0,
          "so its close event records the Hub's close and clears the mark");

    setup_hosts();
    snprintf(s_activity, sizeof(s_activity), "-1");
    g_hosts[0].hub_close = true;
    host_open_failed(ADDR_A, 0, 0x04);
    CHECK(g_hosts[0].link_end == BT_LINK_END_HUB, "an attempt cancelled by the Hub's close is the Hub's, not a timeout");

    setup_hosts();
    execute_btstack_cmd("pair_host_on Harmony Keyboard");
    CHECK(g_hosts[0].hub_close, "pairing mode closes the connected hosts as the Hub's own closes");
    execute_btstack_cmd("pair_host_off");

    /* bt_main.c's link events through the functions it calls */
    setup_hosts();
    g_hosts[0].connected = true;
    host_link_hid_closed(&g_hosts[0]);
    CHECK(g_hosts[0].link_end == BT_LINK_END_HOST, "a HID close the Hub did not ask for is the host's");
    host_link_open_failed(&g_hosts[0], 0x05);
    CHECK(g_hosts[0].link_end == BT_LINK_END_HOST,
          "a refused attempt after it does not replace the host's close (its hold must run on)");
    host_link_open_failed(&g_hosts[0], 0x04);
    CHECK(g_hosts[0].link_end == BT_LINK_END_TIMEOUT, "a timed-out attempt does");
    g_hosts[1].link_end = BT_LINK_END_HUB;
    host_link_open_failed(&g_hosts[1], 0x0c);
    CHECK(g_hosts[1].link_end == BT_LINK_END_HUB, "nor does a refused attempt replace the Hub's own close");
    g_hosts[0].connected = true;
    host_link_acl_dropped(&g_hosts[0], 0x08);
    CHECK(g_hosts[0].link_end == BT_LINK_END_HOST, "an ACL drop of a connected host (out of range) is the host's");
    g_hosts[1].connected = false;
    g_hosts[1].link_end = BT_LINK_END_TIMEOUT;
    host_link_acl_dropped(&g_hosts[1], 0x13);
    CHECK(g_hosts[1].link_end == BT_LINK_END_TIMEOUT, "an ACL drop of a host that was not connected is no link event");

    setup_hosts();
    g_hosts[0].connected = g_hosts[1].connected = true;
    g_hosts[1].hid_cid = 0x42;
    execute_btstack_cmd("disconnect_host");
    CHECK(g_hosts[0].hub_close && g_hosts[1].hub_close, "disconnect_host for all hosts marks each close as the Hub's");

    setup_hosts();
    snprintf(s_activity, sizeof(s_activity), "-1");
    g_hosts[0].hub_close = true; /* a close that gave no event */
    g_hosts[0].connected = false;
    g_hosts[0].hid_cid = 0;
    try_connect_host_addr(ADDR_A);
    CHECK(!g_hosts[0].hub_close, "a new connection attempt forgets an old close request");

    setup_hosts();
    g_hosts[0].connected = true;
    host_link_up(&g_hosts[0]); /* the link came up again */
    update_status("ready");
    read_status(st, sizeof(st));
    host_json(st, "00:11:22:33:44:01", hj, sizeof(hj));
    CHECK(strstr(hj, "\"connected\": true") != NULL && strstr(hj, "\"link_end\": null") != NULL &&
          strstr(hj, "\"link_ms\": 0") == NULL, "a connected host shows no end, and the time its link came up (%s)", hj);
}

/* bt_main.c's events for a link that ends: the HID channel closes, then the ACL link is gone */
static void link_ends(int i, uint8_t reason, unsigned int ms_between) {
    hci_con_handle_t handle = g_hosts[i].acl_handle;
    host_link_hid_closed(&g_hosts[i]);
    g_hosts[i].connected = false;
    g_hosts[i].hid_cid = 0;
    g_hosts[i].acl_handle = HCI_CON_HANDLE_INVALID;
    host_closed_reconnect();
    g_hosts[i].link_ms -= ms_between;
    host_link_lost(handle, reason);
}

/* both hosts connected, keys go to B; the running activity uses both */
static void setup_two_links(void) {
    setup_hosts();
    g_hosts[0].acl_handle = 0x45;
    g_hosts[1].connected = true;
    g_hosts[1].hid_cid = 0x42;
    g_hosts[1].acl_handle = 0x4d;
    g_active_host_idx = 1;
}

static void test_link_lost(void) {
    printf("[-] a host that is not the target loses its link\n");
    write_file(DEVICES_FILE, "{\"devices\":[{\"id\":\"1\",\"type\":\"BT\",\"bdaddr\":\"00:11:22:33:44:01\"},"
                             "{\"id\":\"2\",\"type\":\"BT\",\"bdaddr\":\"00:11:22:33:44:02\"},"
                             "{\"id\":\"3\",\"type\":\"BT\",\"bdaddr\":\"00:11:22:33:44:01\",\"btAutoReconnect\":0}]}");
    write_file(ACTIVITIES_FILE, "{\"activities\":[{\"id\":\"1\",\"deviceIds\":[\"2\",\"1\"]},{\"id\":\"2\",\"deviceIds\":[\"2\"]},"
                                "{\"id\":\"3\",\"deviceIds\":[\"2\",\"3\"]}]}");
    setup_two_links();
    link_ends(0, 0x08, 0);
    CHECK(loop_for(ADDR_A) && count_calls("hid_device_connect 01") == 1, "lost (0x08): connected again, though keys go to B");
    setup_two_links();
    link_ends(0, 0x13, 0);
    CHECK(!g_host_reconnect_active, "closed by the host (0x13), as a TV that switches off: left alone");
    setup_two_links();
    link_ends(0, 0x08, 20000);
    CHECK(!g_host_reconnect_active, "its HID channel closed first, its radio off later: left alone");
    setup_two_links();
    snprintf(s_activity, sizeof(s_activity), "2");
    link_ends(0, 0x08, 0);
    CHECK(!g_host_reconnect_active, "the running activity does not use it: left alone");
    setup_two_links();
    snprintf(s_activity, sizeof(s_activity), "3");
    link_ends(0, 0x08, 0);
    CHECK(!g_host_reconnect_active, "its device does not reconnect by itself (btAutoReconnect 0): left alone");
    setup_two_links();
    snprintf(s_activity, sizeof(s_activity), "-1");
    link_ends(0, 0x08, 0);
    CHECK(!g_host_reconnect_active, "no activity runs: left alone");
    setup_two_links();
    execute_btstack_cmd("disconnect_host 00:11:22:33:44:01"); /* an activity's power off */
    link_ends(0, 0x08, 0);
    CHECK(!g_host_reconnect_active, "the Hub closed it: left alone");

    setup_two_links();
    link_ends(0, 0x08, 0);
    link_ends(1, 0x13, 0);
    CHECK(loop_for(ADDR_B) && rq_count() == 1, "the target closes its link during the loop for A: B first, A waits");
    setup_two_links();
    link_ends(1, 0x08, 0);
    link_ends(0, 0x08, 0);
    CHECK(loop_for(ADDR_B) && rq_count() == 1, "A is lost during the loop for the target: A waits");
}

static void test_live_keyboard(void) {
    setup_hosts();
    g_hosts[1].connected = true;
    g_hosts[1].hid_cid = 0x42;
    const uint8_t chord[8] = {3, 0, 4, 5, 6, 7, 8, 9};
    CHECK(bt_hid_keyboard_live(0x42, chord) && !s_reports[0] && s_reports[1] == 1 &&
          !memcmp(s_last_report[1] + 2, chord, 8), "all six keys and modifiers on the explicit channel");
    s_fake_refuse_reports = true;
    bt_hid_keyboard_end();
    CHECK(hidq_pending(0x42) == 1 && !bt_hid_keyboard_live(0x42, chord),
          "only release waits when the controller is busy");
    s_fake_refuse_reports = false;
    bt_hid_can_send_now(0x42);
    CHECK(!s_reports[0] && s_reports[1] == 2 && hidq_is_release(s_last_report[1], 10) &&
          !hidq_pending(0x42) && !g_pending_wake_btn[0], "release delivered without replay or wake");

    send_host_keyboard_report(0, 7);
    CHECK(g_host_key_release_timer.armed && bt_hid_keyboard_live(0x41, chord) &&
          !g_host_key_release_timer.armed && s_reports[0] == 3,
          "live press retires the same channel's pending release");
    send_host_keyboard_report(0, 8);
    CHECK(!g_host_key_release_timer.armed && s_reports[0] == 3 &&
          !memcmp(s_last_report[0] + 2, chord, 8), "command cannot interrupt a live chord");
    g_active_host_idx = 1;
    send_host_keyboard_report(0, 9);
    fire(&g_host_key_release_timer);
    CHECK(s_reports[1] == 4 && s_reports[0] == 3, "other channel can type and release");
    bt_hid_keyboard_end();
    send_host_keyboard_report(0, 9);
    CHECK(bt_hid_keyboard_live(0x41, chord) && g_host_key_release_timer.armed,
          "other channel keeps its pending release");
    fire(&g_host_key_release_timer);
    CHECK(s_reports[1] == 6 && !memcmp(s_last_report[0] + 2, chord, 8), "only other channel released");
    bt_hid_keyboard_end();
}

int main(void) {
    if (system("rm -rf " TEST_DIR " && mkdir -p " TEST_DIR) != 0) return 1;
    if (mkfifo(BTHID_FIFO, 0600) != 0) {
        perror("mkfifo");
        return 1;
    }
    poll_bthid_fifo(); /* opens the pipe */
    test_addresses();
    test_wake_key();
    test_releases();
    test_text();
    test_files();
    test_hosts();
    test_try_limit();
    test_link_ends();
    test_link_lost();
    test_live_keyboard();
    if (g_bthid_fifo_fd >= 0) close(g_bthid_fifo_fd);
    if (system("rm -rf " TEST_DIR) != 0) return 1;
    if (s_fail) return 1;
    printf("[+] test_bt_hub_btstack: hub_btstack command lines, hosts, wake key, releases and files\n");
    return 0;
}
