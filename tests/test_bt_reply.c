/* hub_btstack's replies to hub_daemon (roadmap 3.3, hub_btstack/bt_reply.h): bt_state.c, bt_hid.c,
 * bt_hid_queue.c, bt_cmd.c, bt_pairing.c and bt_reply.c built together against the fake BTstack
 * (tests/bt_fake_btstack.h). The test binds hub_daemon's reply socket in TEST_DIR and reads what
 * hub_btstack sends there. Timers do not run by themselves: the test fires them.
 *
 * Checks, each against what a wrong version would do:
 *   - a key line with "req=<id>" on its TARGET line is answered ACK <id> <host> once its reports
 *     went to the stack, not when they were queued: a stack that refuses keeps the reply back
 *     until the queue sends the report
 *   - NACK with the reason: no_host (a TARGET that cannot be used), no_link (the host's link is
 *     down and the key is not kept, or the kept key is dropped), link_closed (the link closed with
 *     the report waiting), queue_full, not_sent (an unknown key name), timeout (still waiting after
 *     5 s, on a fake clock)
 *   - a key kept for a host whose link is down is answered when it goes out (ACK), not at once
 *   - a line without "req=" gets no reply and sends the same report as before
 *   - link events: LINK_UP / LINK_DOWN / LINK_GONE with a growing sequence number, only on a
 *     change; HELLO at start and on link_sync with every host's link
 *   - no hub_daemon socket (an older hub_daemon): keys still go out, replies are lost, nothing
 *     waits; a socket nobody reads does not hold hub_btstack either */
#define TEST_DIR "/tmp/hng_bt_reply_test"
#include "bt_fake_btstack.h"

#include "../payload/source/hub_btstack/bt_state.c"
#include "../payload/source/hub_btstack/bt_paths.c"
#include "../payload/source/hub_btstack/bt_instance.c"
#include "../payload/source/bt_adapters.c"
#include "../payload/source/hub_btstack/bt_hid.c"
#include "../payload/source/hub_btstack/bt_hid_queue.c"
#include "../payload/source/hub_btstack/bt_cmd.c"
#include "../payload/source/hub_btstack/bt_reply.c"
#include "../payload/source/hub_btstack/bt_wake_send.c"
#include "../payload/source/hub_btstack/bt_pairing.c"

static int s_fail;
#define CHECK(cond, ...) do { if (!(cond)) { printf("[-] FAIL: " __VA_ARGS__); printf("\n"); s_fail = 1; } else { printf("  ok  " __VA_ARGS__); printf("\n"); } } while (0)

static const uint8_t ADDR_A[6] = {0x00, 0x11, 0x22, 0x33, 0x44, 0x01};
static const uint8_t ADDR_B[6] = {0x00, 0x11, 0x22, 0x33, 0x44, 0x02};
#define A_STR "00:11:22:33:44:01"
#define B_STR "00:11:22:33:44:02"

static int s_rx = -1; /* hub_daemon's reply socket, played by the test */
static uint32_t s_clock_ms = 1000;
static uint32_t fake_clock(void) { return s_clock_ms; }

static void rx_open(void) {
    unlink(BT_REPLY_SOCK);
    s_rx = socket(AF_UNIX, SOCK_DGRAM, 0);
    struct sockaddr_un sun;
    memset(&sun, 0, sizeof(sun));
    sun.sun_family = AF_UNIX;
    strncpy(sun.sun_path, BT_REPLY_SOCK, sizeof(sun.sun_path) - 1);
    if (bind(s_rx, (struct sockaddr *)&sun, sizeof(sun)) != 0) {
        printf("[-] FAIL: cannot bind %s: %s\n", BT_REPLY_SOCK, strerror(errno));
        exit(1);
    }
    fcntl(s_rx, F_SETFL, fcntl(s_rx, F_GETFL, 0) | O_NONBLOCK);
}

static void rx_close(void) {
    if (s_rx >= 0) close(s_rx);
    s_rx = -1;
    unlink(BT_REPLY_SOCK);
}

/* every datagram waiting, each line ended by '\n', in out */
static void rx_all(char *out, size_t n) {
    out[0] = '\0';
    size_t len = 0;
    char buf[512];
    for (;;) {
        ssize_t r = recv(s_rx, buf, sizeof(buf) - 1, 0);
        if (r <= 0) break;
        buf[r] = '\0';
        len += (size_t)snprintf(out + len, n > len ? n - len : 0, "%s\n", buf);
        if (len >= n) break;
    }
}

static void setup_hosts(void) {
    memset(g_hosts, 0, sizeof(g_hosts));
    for (int i = 0; i < MAX_HOST_CONNS; i++) g_hosts[i].acl_handle = HCI_CON_HANDLE_INVALID;
    memcpy(g_hosts[0].addr, ADDR_A, 6);
    g_hosts[0].connected = true;
    g_hosts[0].hid_cid = 0x41;
    memcpy(g_hosts[1].addr, ADDR_B, 6);
    g_active_host_idx = 0;
    g_host_reconnect_active = true; /* no reconnect attempts in these checks */
    g_host_connecting = false;
    g_pending_wake_btn[0] = '\0';
    g_pending_wake_req = 0;
    btstack_run_loop_remove_timer(&s_wake_key_timer);
    s_wake_key_btn[0] = '\0';
    s_wake_key_req = 0;
    s_wake_key_cid = 0;
    for (int i = 0; i < BT_REQ_MAX; i++) {
        if (s_brq_req[i].state != BRQ_REQ_FREE) brq_req_free(&s_brq_req[i]); /* no request of a check before */
    }
    g_host_pending_release_type = 0;
    g_host_pending_cid = 0;
    btstack_run_loop_remove_timer(&g_host_key_release_timer);
    s_fake_refuse_reports = false;
    memset(s_reports, 0, sizeof(s_reports));
    hidq_drop(0x41);
    hidq_drop(0x42);
    reset_calls();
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

static void test_replies(void) {
    char got[2048];
    printf("[-] ACK after the real send\n");
    setup_hosts();
    rx_all(got, sizeof(got));
    fifo_lines("TARGET " A_STR " req=7\nKBD 52\n");
    rx_all(got, sizeof(got));
    CHECK(s_reports[0] == 1, "the key went to host A");
    CHECK(strcmp(got, "ACK 7 " A_STR "\n") == 0, "answered ACK 7 with host A (got '%s')", got);

    setup_hosts();
    s_fake_refuse_reports = true;
    fifo_lines("TARGET " A_STR " req=8\nKBD 52\n");
    rx_all(got, sizeof(got));
    CHECK(got[0] == '\0', "the stack refused the report: no reply yet, it waits in the queue (got '%s')", got);
    s_fake_refuse_reports = false;
    bt_hid_can_send_now(0x41);
    rx_all(got, sizeof(got));
    CHECK(s_reports[0] == 1 && strcmp(got, "ACK 8 " A_STR "\n") == 0,
          "ACK once the queue sent it (got '%s')", got);

    printf("[-] a key's release of the key before it, on the same host, counts too\n");
    setup_hosts();
    fifo_lines("TARGET " A_STR "\nKBD_DOWN 52\n");
    s_fake_refuse_reports = true;
    fifo_lines("TARGET " A_STR " req=9\nKBD 51\n");
    rx_all(got, sizeof(got));
    CHECK(got[0] == '\0', "both reports wait: no reply (got '%s')", got);
    s_fake_refuse_reports = false;
    bt_hid_can_send_now(0x41);
    rx_all(got, sizeof(got));
    CHECK(strcmp(got, "ACK 9 " A_STR "\n") == 0, "ACK after the release and the press went (got '%s')", got);

    printf("[-] no reply without req=\n");
    setup_hosts();
    fifo_lines("TARGET " A_STR "\nKBD 52\n");
    rx_all(got, sizeof(got));
    CHECK(got[0] == '\0' && s_reports[0] == 1 && s_last_report[0][4] == 0x52,
          "the same report as before and no datagram (got '%s')", got);

    printf("[-] NACK reasons\n");
    setup_hosts();
    fifo_lines("TARGET not-an-address req=10\nKBD 52\n");
    rx_all(got, sizeof(got));
    CHECK(strcmp(got, "NACK 10 no_host\n") == 0, "a TARGET that cannot be used: no_host (got '%s')", got);

    setup_hosts();
    fifo_lines("TARGET " A_STR " req=11\nKEY NoSuchKeyName\n");
    rx_all(got, sizeof(got));
    CHECK(strcmp(got, "NACK 11 not_sent\n") == 0, "an unknown key name: not_sent (got '%s')", got);

    setup_hosts();
    s_fake_refuse_reports = true;
    fifo_lines("TARGET " A_STR " req=12\nKBD 52\n");
    bt_hid_link_closed(0x41);
    rx_all(got, sizeof(got));
    CHECK(strcmp(got, "NACK 12 link_closed\n") == 0, "the link closed with the report waiting: link_closed (got '%s')", got);

    setup_hosts();
    s_fake_refuse_reports = true;
    char lines[64];
    for (int i = 0; i < HIDQ_DEPTH + 1; i++) {
        snprintf(lines, sizeof(lines), "TARGET %s req=%d\nRAW a1020100\n", A_STR, 100 + i);
        fifo_lines(lines);
    }
    rx_all(got, sizeof(got));
    CHECK(strcmp(got, "NACK 100 queue_full\n") == 0, "a press dropped from the full queue: queue_full (got '%s')", got);
    hidq_drop(0x41);
    rx_all(got, sizeof(got));

    setup_hosts();
    s_fake_refuse_reports = true;
    bt_reply_clock = fake_clock;
    fifo_lines("TARGET " A_STR " req=13\nKBD 52\n");
    s_clock_ms += BT_REQ_MAX_MS - 1;
    fifo_lines("TARGET " A_STR "\nKBD 51\n");
    rx_all(got, sizeof(got));
    CHECK(got[0] == '\0', "no timeout before 5 s (got '%s')", got);
    s_clock_ms += 1;
    fifo_lines("TARGET " A_STR " req=14\nKBD 51\n");
    rx_all(got, sizeof(got));
    CHECK(strncmp(got, "NACK 13 timeout\n", 16) == 0, "still waiting after 5 s: timeout (got '%s')", got);
    s_fake_refuse_reports = false;
    bt_hid_can_send_now(0x41);
    rx_all(got, sizeof(got));
    CHECK(strstr(got, "ACK 13") == NULL && strstr(got, "ACK 14 " A_STR) != NULL,
          "the late report of 13 brings no second answer; 14 is answered (got '%s')", got);

    printf("[-] a key kept for a host whose link is down\n");
    setup_hosts();
    g_active_host_idx = 1;
    fifo_lines("TARGET " B_STR " req=20\nKBD 52\n");
    rx_all(got, sizeof(got));
    CHECK(got[0] == '\0' && g_pending_wake_req == 20, "kept for host B: no reply yet (got '%s')", got);
    fifo_lines("TARGET " B_STR " req=21\nKBD 51\n");
    rx_all(got, sizeof(got));
    CHECK(strcmp(got, "NACK 21 no_link\n") == 0, "a second key while the first is kept: no_link (got '%s')", got);
    char btn[64];
    /* bt_main.c's HID open of B: the real sender (bt_wake_send.c) takes the key and sets its timer */
    g_hosts[1].connected = true;
    g_hosts[1].hid_cid = 0x42;
    wake_key_schedule(0x42, ADDR_B);
    rx_all(got, sizeof(got));
    CHECK(s_wake_key_timer.armed && s_wake_key_timer.timeout == WAKE_KEY_SETTLE_MS && s_wake_key_req == 20 && got[0] == '\0',
          "B opens: the key waits %d ms with its request, no reply yet (got '%s')", WAKE_KEY_SETTLE_MS, got);
    s_wake_key_timer.armed = false;
    s_wake_key_timer.process(&s_wake_key_timer);
    rx_all(got, sizeof(got));
    CHECK(s_reports[1] == 1 && strcmp(got, "ACK 20 " B_STR "\n") == 0, "the timer sends it: ACK 20 with host B (got '%s')", got);

    printf("[-] the kept key's channel closes before it went out\n");
    setup_hosts();
    g_active_host_idx = 1;
    fifo_lines("TARGET " B_STR " req=37\nKBD 52\n");
    g_hosts[1].connected = true;
    g_hosts[1].hid_cid = 0x42;
    wake_key_schedule(0x42, ADDR_B);
    wake_key_link_closed(0x42); /* bt_main.c's HID close of that channel */
    rx_all(got, sizeof(got));
    CHECK(strcmp(got, "NACK 37 link_closed\n") == 0 && !s_wake_key_timer.armed && s_wake_key_req == 0,
          "closed in its 1.5 s: NACK link_closed, the timer stopped (got '%s')", got);
    setup_hosts();
    g_active_host_idx = 1;
    fifo_lines("TARGET " B_STR " req=38\nKBD 52\n");
    g_hosts[1].connected = true;
    g_hosts[1].hid_cid = 0x42;
    wake_key_schedule(0x42, ADDR_B);
    g_hosts[1].connected = false; /* gone with no close event seen yet */
    s_wake_key_timer.armed = false;
    s_wake_key_timer.process(&s_wake_key_timer);
    rx_all(got, sizeof(got));
    CHECK(s_reports[1] == 0 && strcmp(got, "NACK 38 link_closed\n") == 0,
          "the host left before the timer: nothing sent, NACK link_closed (got '%s')", got);

    printf("[-] a second open takes another key while the first waits\n");
    setup_hosts();
    g_hosts[0].connected = false;
    g_hosts[0].hid_cid = 0;
    g_active_host_idx = 1;
    fifo_lines("TARGET " B_STR " req=39\nKBD 52\n");
    g_hosts[1].connected = true;
    g_hosts[1].hid_cid = 0x42;
    wake_key_schedule(0x42, ADDR_B); /* B's key waits for its timer */
    g_active_host_idx = 0;
    fifo_lines("TARGET " A_STR " req=41\nKBD 51\n"); /* kept for A, whose link is down */
    g_hosts[0].connected = true;
    g_hosts[0].hid_cid = 0x41;
    wake_key_schedule(0x41, ADDR_A);
    rx_all(got, sizeof(got));
    CHECK(strcmp(got, "NACK 39 link_closed\n") == 0 && s_wake_key_req == 41,
          "A's open takes the timer: B's waiting key NACK link_closed, A's request kept (got '%s')", got);
    s_wake_key_timer.armed = false;
    s_wake_key_timer.process(&s_wake_key_timer);
    rx_all(got, sizeof(got));
    CHECK(s_reports[0] == 1 && strcmp(got, "ACK 41 " A_STR "\n") == 0, "and A's key goes out: ACK 41 (got '%s')", got);

    setup_hosts();
    g_active_host_idx = 1;
    fifo_lines("TARGET " B_STR " req=22\nKBD 52\n");
    execute_btstack_cmd("stop_reconnect");
    rx_all(got, sizeof(got));
    CHECK(strcmp(got, "NACK 22 no_link\n") == 0, "the kept key dropped (stop_reconnect): no_link (got '%s')", got);

    setup_hosts();
    g_active_host_idx = 1;
    fifo_lines("TARGET " B_STR " req=23\nKBD 52\n");
    g_pending_wake_time -= WAKE_KEY_MAX_AGE_S + 1;
    CHECK(!wake_key_take(ADDR_B, btn, sizeof(btn)), "a stale kept key is not taken");
    rx_all(got, sizeof(got));
    CHECK(strcmp(got, "NACK 23 no_link\n") == 0, "a stale kept key: no_link (got '%s')", got);

    printf("[-] other lines\n");
    setup_hosts();
    fifo_lines("TARGET " A_STR " req=30\nTARGET " A_STR " req=31\nKBD 52\n");
    rx_all(got, sizeof(got));
    CHECK(strcmp(got, "NACK 30 not_sent\nACK 31 " A_STR "\n") == 0, "a TARGET line with no command after it: not_sent (got '%s')", got);
    setup_hosts();
    fifo_lines("TARGET " A_STR " req=32\nconnect_host " A_STR "\n");
    rx_all(got, sizeof(got));
    CHECK(strcmp(got, "ACK 32 -\n") == 0, "a command that sends no report: ACK - (got '%s')", got);
    setup_hosts();
    fifo_lines("TARGET " A_STR " req=33\nTS 1 2 3\nKBD 52\n");
    rx_all(got, sizeof(got));
    CHECK(strcmp(got, "ACK 33 " A_STR "\n") == 0, "a key trace line in between keeps the request (got '%s')", got);
    setup_hosts();
    fifo_lines("TARGET " A_STR " req=35\nTEXT ab\nTARGET " A_STR " req=36\nTEXT cd\n");
    rx_all(got, sizeof(got));
    CHECK(strncmp(got, "ACK 35 " A_STR "\nACK 36 ", strlen("ACK 35 " A_STR "\nACK 36 ")) == 0,
          "text: its first character goes out; a text that waits behind it is taken: both ACK (got '%s')", got);
    setup_hosts();
    fifo_lines("TARGET " A_STR " req=34\nRELEASE\n");
    rx_all(got, sizeof(got));
    CHECK(strcmp(got, "ACK 34 " A_STR "\n") == 0, "a release on a connected host is answered (got '%s')", got);
    setup_hosts();
    g_hosts[0].connected = false;
    g_hosts[0].hid_cid = 0;
    fifo_lines("TARGET " A_STR " req=35\nRELEASE\n");
    rx_all(got, sizeof(got));
    CHECK(strcmp(got, "NACK 35 no_link\n") == 0, "a release with the link down: no_link (got '%s')", got);

    setup_hosts();
    fifo_lines("TARGET " A_STR " req=36\nTEXT ~~~\n");
    rx_all(got, sizeof(got));
    CHECK(strcmp(got, "NACK 36 not_sent\n") == 0, "a text with no character that has a key: not_sent (got '%s')", got);

    /* a host without the keyboard page (media only) takes no letter: the text types nothing */
    setup_hosts();
    btstack_run_loop_remove_timer(&s_text_timer);
    s_text_len = s_text_pos = 0;
    g_hosts[0].pages = BT_PAGE_MEDIA;
    fifo_lines("TARGET " A_STR " req=90\nTEXT ab\n");
    rx_all(got, sizeof(got));
    CHECK(strcmp(got, "NACK 90 not_sent\n") == 0, "letters for a media-only host: not_sent, not ACK - (got '%s')", got);
    CHECK(s_reports[0] == 0, "and no report went to it");
    CHECK(s_text_pos == s_text_len, "and nothing is left to type");
    /* the same text with the keyboard page: typed */
    setup_hosts();
    btstack_run_loop_remove_timer(&s_text_timer);
    s_text_len = s_text_pos = 0;
    g_hosts[0].pages = BT_PAGE_KBD | BT_PAGE_MEDIA;
    fifo_lines("TARGET " A_STR " req=91\nTEXT ab\n");
    rx_all(got, sizeof(got));
    CHECK(strcmp(got, "ACK 91 " A_STR "\n") == 0, "with the keyboard page: its first letter goes out (got '%s')", got);
    btstack_run_loop_remove_timer(&s_text_timer);
    s_text_len = s_text_pos = 0;

    printf("[-] a kept key replaced by a key for another host\n");
    setup_hosts();
    g_hosts[0].connected = false;
    g_hosts[0].hid_cid = 0;
    fifo_lines("TARGET " A_STR " req=24\nKBD 52\n");
    g_active_host_idx = 1;
    fifo_lines("TARGET " B_STR " req=25\nKBD 51\n");
    rx_all(got, sizeof(got));
    CHECK(strcmp(got, "NACK 24 no_link\n") == 0 && g_pending_wake_req == 25,
          "the key kept for A is replaced by B's: NACK 24 no_link, 25 kept (got '%s')", got);

    printf("[-] a report on another host does not answer the request\n");
    setup_hosts();
    g_hosts[1].connected = true;
    g_hosts[1].hid_cid = 0x42;
    bt_req_take(26);
    bt_req_begin();
    static const uint8_t rep_b[] = {0xa1, 0x01, 0x00, 0x00, 0x52, 0, 0, 0, 0, 0};
    bt_hid_send_report(0x42, rep_b, sizeof(rep_b)); /* host B's channel; the target is A */
    bt_req_end(true, true);
    rx_all(got, sizeof(got));
    CHECK(s_reports[1] == 1 && strcmp(got, "NACK 26 not_sent\n") == 0,
          "a report that went to B counts nothing for a request for A (got '%s')", got);

    printf("[-] the limits run from the poll timer, with no request after them\n");
    setup_hosts();
    s_fake_refuse_reports = true;
    fifo_lines("TARGET " A_STR " req=27\nKBD 52\n");
    s_clock_ms += BT_REQ_MAX_MS;
    btstack_timer_source_t poll_timer;
    memset(&poll_timer, 0, sizeof(poll_timer));
    g_running = 1;
    cmd_poll_timeout(&poll_timer); /* the 100 ms command poll timer of bt_main.c */
    btstack_run_loop_remove_timer(&poll_timer);
    rx_all(got, sizeof(got));
    CHECK(strcmp(got, "NACK 27 timeout\n") == 0, "a report still waiting 5 s later: timeout from the poll timer alone (got '%s')", got);
    setup_hosts();
    g_active_host_idx = 1;
    fifo_lines("TARGET " B_STR " req=28\nKBD 52\n");
    /* dead once it is 10 s old and would have needed 1.5 s more: answered then, with 1 s of margin
     * (it waited 30 s before) */
    int dead_ms = 10 * 1000 + 1500 + 1000;
    s_clock_ms += dead_ms - 1;
    bt_req_tick();
    rx_all(got, sizeof(got));
    CHECK(got[0] == '\0', "a kept key: no answer before %d ms (got '%s')", dead_ms, got);
    s_clock_ms += 1;
    bt_req_tick();
    rx_all(got, sizeof(got));
    CHECK(strcmp(got, "NACK 28 no_link\n") == 0 && g_pending_wake_req == 0,
          "and no_link at %d ms, once it can no longer go out, from the tick alone (got '%s')", dead_ms, got);
    setup_hosts();
    bt_req_take(29);
    bt_req_begin();
    g_bt_req_cur = 0; /* a line whose handler never ended its request */
    s_clock_ms += BT_REQ_MAX_MS;
    bt_req_tick();
    rx_all(got, sizeof(got));
    CHECK(strcmp(got, "NACK 29 not_sent\n") == 0, "a request left open is answered not_sent, its slot freed (got '%s')", got);

    printf("[-] a full table, and the same id twice (hub_daemon restarted)\n");
    setup_hosts();
    for (int i = 0; i < BT_REQ_MAX; i++) {
        bt_req_take(200 + i);
        bt_req_begin();
        bt_req_note_report(true, A_STR);
        bt_req_end(true, true); /* waits for its report */
        s_clock_ms += 1;
    }
    rx_all(got, sizeof(got));
    CHECK(got[0] == '\0', "%d requests waiting: no answer (got '%s')", BT_REQ_MAX, got);
    fifo_lines("TARGET " A_STR " req=300\nKBD 52\n");
    rx_all(got, sizeof(got));
    CHECK(strcmp(got, "NACK 200 too_many\nACK 300 " A_STR "\n") == 0,
          "one more: the oldest is given up (too_many) and the new one answered (got '%s')", got);
    fifo_lines("TARGET " A_STR " req=201\nKBD 51\n");
    rx_all(got, sizeof(got));
    CHECK(strcmp(got, "ACK 201 " A_STR "\n") == 0, "the same id again: the new request is answered (got '%s')", got);
    bt_req_report_done(201, 1, NULL);
    rx_all(got, sizeof(got));
    CHECK(got[0] == '\0', "the old request of that id was dropped: its report answers nothing (got '%s')", got);
    int open_left = 0, used = 0;
    for (int i = 0; i < BT_REQ_MAX; i++) {
        if (s_brq_req[i].state == BRQ_REQ_OPEN) open_left++;
        if (s_brq_req[i].state != BRQ_REQ_FREE && s_brq_req[i].id == 201) used++;
    }
    CHECK(open_left == 0 && used == 0, "no slot left open, none with that id (%d open, %d)", open_left, used);
    for (int i = 0; i < BT_REQ_MAX; i++) {
        if (s_brq_req[i].state != BRQ_REQ_FREE) brq_req_free(&s_brq_req[i]);
    }
    bt_reply_clock = bt_reply_mono_ms;
}

static void test_links(void) {
    char got[2048];
    printf("[-] link events\n");
    rx_all(got, sizeof(got));
    setup_hosts();
    bt_reply_init();
    rx_all(got, sizeof(got));
    char expect[128];
    snprintf(expect, sizeof(expect), "HELLO %ld 1 ", (long)getpid());
    CHECK(strncmp(got, expect, strlen(expect)) == 0 && strstr(got, " 0\n") != NULL, "HELLO with no hosts at start (got '%s')", got);
    unsigned seq0 = s_brq_seq;

    g_hosts[0].link_ms = 5000;
    update_status("ready");
    rx_all(got, sizeof(got));
    snprintf(expect, sizeof(expect), "LINK_UP " A_STR " 5000 %u\nLINK_DOWN " B_STR " none 0 %u\n", seq0 + 1, seq0 + 2);
    CHECK(strcmp(got, expect) == 0, "the first status sends each host's link (got '%s')", got);
    update_status("ready");
    rx_all(got, sizeof(got));
    CHECK(got[0] == '\0', "the same status again sends nothing (got '%s')", got);

    host_link_hid_closed(&g_hosts[0]);
    g_hosts[0].link_ms = 6000;
    g_hosts[0].connected = false;
    g_hosts[0].hid_cid = 0;
    update_status("ready");
    rx_all(got, sizeof(got));
    snprintf(expect, sizeof(expect), "LINK_DOWN " A_STR " host 6000 %u\n", seq0 + 3);
    CHECK(strcmp(got, expect) == 0, "the host closed its link: LINK_DOWN host (got '%s')", got);
    g_hosts[0].link_ms = 6500; /* closed again since: only the time changed */
    update_status("ready");
    rx_all(got, sizeof(got));
    snprintf(expect, sizeof(expect), "LINK_DOWN " A_STR " host 6500 %u\n", seq0 + 4);
    CHECK(strcmp(got, expect) == 0, "a new time alone is an event (got '%s')", got);
    seq0++;

    host_link_open_failed(&g_hosts[1], 0x04); /* page timeout */
    g_hosts[1].link_ms = 7000;
    update_status("ready");
    rx_all(got, sizeof(got));
    snprintf(expect, sizeof(expect), "LINK_DOWN " B_STR " timeout 7000 %u\n", seq0 + 4);
    CHECK(strcmp(got, expect) == 0, "an attempt nobody answered: LINK_DOWN timeout (got '%s')", got);

    execute_btstack_cmd("link_sync");
    rx_all(got, sizeof(got));
    snprintf(expect, sizeof(expect), "HELLO %ld 1 %u 2 " A_STR " down host 6500 " B_STR " down timeout 7000\n", (long)getpid(), seq0 + 5);
    CHECK(strcmp(got, expect) == 0, "link_sync: HELLO with every host's link (got '%s')", got);

    memset(&g_hosts[1], 0, sizeof(g_hosts[1]));
    g_hosts[1].acl_handle = HCI_CON_HANDLE_INVALID;
    update_status("ready");
    rx_all(got, sizeof(got));
    snprintf(expect, sizeof(expect), "LINK_GONE " B_STR " %u\n", seq0 + 6);
    CHECK(strcmp(got, expect) == 0, "a host that left the table: LINK_GONE (got '%s')", got);

    bt_reply_init(); /* hub_btstack started again: hub_daemon forgets the links it had */
    rx_all(got, sizeof(got));
    update_status("ready");
    rx_all(got, sizeof(got));
    snprintf(expect, sizeof(expect), "LINK_DOWN " A_STR " host 6500 %u\n", seq0 + 8);
    CHECK(strcmp(got, expect) == 0, "after a start every host's link is sent again (got '%s')", got);

    /* more than one adapter (bt_adapters.h): every HELLO and link event ends with the instance */
    bt_reply_instance = "usb1";
    execute_btstack_cmd("link_sync");
    rx_all(got, sizeof(got));
    snprintf(expect, sizeof(expect), "HELLO %ld 1 %u 1 " A_STR " down host 6500 inst=usb1\n", (long)getpid(), seq0 + 9);
    CHECK(strcmp(got, expect) == 0, "a named instance: HELLO ends with inst= (got '%s')", got);
    g_hosts[0].link_ms = 8000;
    update_status("ready");
    rx_all(got, sizeof(got));
    snprintf(expect, sizeof(expect), "LINK_DOWN " A_STR " host 8000 %u inst=usb1\n", seq0 + 10);
    CHECK(strcmp(got, expect) == 0, "and so does a link event (got '%s')", got);
    memset(&g_hosts[0], 0, sizeof(g_hosts[0]));
    g_hosts[0].acl_handle = HCI_CON_HANDLE_INVALID;
    update_status("ready");
    rx_all(got, sizeof(got));
    snprintf(expect, sizeof(expect), "LINK_GONE " A_STR " %u inst=usb1\n", seq0 + 11);
    CHECK(strcmp(got, expect) == 0, "and LINK_GONE (got '%s')", got);
    bt_reply_instance = NULL;
}

static int s_log_lines;
static char s_log_last[160];
static void capture_log(const char *msg) {
    s_log_lines++;
    snprintf(s_log_last, sizeof(s_log_last), "%s", msg);
}

static void test_no_daemon(void) {
    char got[256];
    bt_reply_log = capture_log;
    bt_reply_clock = fake_clock;
    printf("[-] no hub_daemon socket, a socket nobody reads\n");
    rx_close();
    setup_hosts();
    unsigned lost = bt_reply_lost_count();
    fifo_lines("TARGET " A_STR " req=40\nKBD 52\n");
    CHECK(s_reports[0] == 1, "the key still goes out");
    CHECK(bt_reply_lost_count() == lost + 1, "its reply is lost, not waited for");
    CHECK(s_log_lines == 0, "no hub_daemon socket (an older hub_daemon) is not logged (%d lines)", s_log_lines);

    rx_open();
    setup_hosts();
    /* the log limit starts fresh here: earlier bursts may have filled the socket already */
    s_brq_full_logged = false;
    s_brq_full_quiet = 0;
    /* the fastest key with a lost reply, not the time of all keys: a busy machine makes many of
     * them slow, a wait for the full socket makes every one slow */
    long fastest_us = 1000000;
    lost = bt_reply_lost_count();
    for (int i = 0; i < 3000; i++) {
        char line[64];
        struct timespec t0, t1;
        unsigned lost_before = bt_reply_lost_count();
        snprintf(line, sizeof(line), "TARGET %s req=%d\nKBD 52\n", A_STR, 1000 + i);
        clock_gettime(CLOCK_MONOTONIC, &t0);
        fifo_lines(line);
        clock_gettime(CLOCK_MONOTONIC, &t1);
        long us = (t1.tv_sec - t0.tv_sec) * 1000000 + (t1.tv_nsec - t0.tv_nsec) / 1000;
        if (bt_reply_lost_count() > lost_before && us < fastest_us) fastest_us = us;
    }
    /* each key also sends the release of the key before it */
    CHECK(s_reports[0] == 2 * 3000 - 1, "all 3000 keys went out with nobody reading the replies (%d reports)", s_reports[0]);
    CHECK(bt_reply_lost_count() > lost, "the replies the full socket did not take are lost (%u)", bt_reply_lost_count() - lost);
    CHECK(fastest_us < 1000, "and hub_btstack never waited for the socket (%ld us for the fastest key with a lost reply)", fastest_us);
    unsigned lost_full = bt_reply_lost_count() - lost;
    CHECK(s_log_lines == 1 && strstr(s_log_last, "Replies to hub_daemon lost: its socket is full (1 since") != NULL,
          "a full socket is logged once, not per line (%d lines: '%s')", s_log_lines, s_log_last);
    s_clock_ms += 10000;
    fifo_lines("TARGET " A_STR " req=5000\nKBD 52\n");
    char expect[96];
    snprintf(expect, sizeof(expect), "(%u since the last such line)", lost_full);
    CHECK(s_log_lines == 2 && strstr(s_log_last, expect) != NULL,
          "10 s later the next line counts the lost ones (%d lines: '%s', want '%s')", s_log_lines, s_log_last, expect);
    rx_all(got, sizeof(got));
    bt_reply_log = NULL;
    bt_reply_clock = bt_reply_mono_ms;
}

int main(void) {
    mkdir(TEST_DIR, 0700);
    unlink(BTHID_FIFO);
    tlv_impl = &s_fake_tlv;
    rx_open();
    poll_bthid_fifo(); /* opens the pipe */
    test_replies();
    test_links();
    test_no_daemon();
    rx_close();
    if (s_fail) {
        printf("[-] test_bt_reply: FAILED\n");
        return 1;
    }
    printf("[+] test_bt_reply: hub_btstack answers hub_daemon's requests and pushes its links\n");
    return 0;
}
