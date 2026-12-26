#include "bt_cmd.h"
#include "bt_pairing.h"
#include "bt_hid.h"
#include "bt_remote.h"
#include "bt_adv.h"
#include "bt_listen.h"
#include "bt_wake_key.h"
#include "bt_ps3.h"
#include "bt_classic_input.h"
#include "bt_reply.h"
#include "bt_paths.h"

/* bt_state.h gives this instance's paths; a test that leaves it out gets the default ones */
#ifndef TLV_DB_PATH
#define TLV_DB_PATH BT_LEGACY_TLV_DB
#endif
#ifndef BT_BD_ADDR_FILE
#define BT_BD_ADDR_FILE BT_LEGACY_BD_ADDR_FILE
#endif
#ifndef BT_PENDING_PAIR_FILE
#define BT_PENDING_PAIR_FILE BT_LEGACY_PENDING_PAIR
#endif

/* A command left in CMD_FILE longer than this is not run: it was written while hub_btstack was
 * not running (hub_send_btstack_cmd falls back to the file), maybe long ago */
#define CMD_FILE_MAX_AGE_S 10
/* A raw report that puts a key or button down and has no release of its own ("RAW", or
 * "press|" without a release part) is released after this long, like a held key */
#define HOST_RAW_HOLD_MS 10000

/* Mouse deltas and the wheel are one signed byte each: a larger value wrapped (200 became -56) */
static int8_t mouse_delta(int v) {
    if (v > 127) return 127;
    if (v < -127) return -127;
    return (int8_t)v;
}

/* What a report puts down: 1 a keyboard key or modifier, 2 a consumer usage, 4 a mouse button,
 * 0 nothing (a release, a mouse move, or not a report) */
static uint8_t report_down_type(const uint8_t *r, int len) {
    if (len < 3 || r[0] != 0xa1) return 0;
    if (r[1] == 0x01) {
        for (int i = 2; i < len; i++) {
            if (r[i]) return 1;
        }
        return 0;
    }
    if (r[1] == 0x02) return (r[2] || (len > 3 && r[3])) ? 2 : 0;
    if (r[1] == 0x03) return r[2] ? 4 : 0;
    return 0;
}

/* After a raw report on cid: a "down" with nothing to lift it gets the hold release; a release of
 * the pending kind on the same channel ends it */
static void raw_report_sent(const uint8_t *r, int len, uint16_t cid) {
    uint8_t t = report_down_type(r, len);
    if (t) {
        g_host_pending_cid = cid;
        g_host_pending_release_type = t;
        arm_host_key_release_timer(HOST_RAW_HOLD_MS);
        return;
    }
    uint8_t kind = (len >= 2 && r[0] == 0xa1) ? (r[1] == 0x03 ? 4 : r[1]) : 0;
    if (kind && kind == g_host_pending_release_type && cid == g_host_pending_cid) {
        btstack_run_loop_remove_timer(&g_host_key_release_timer);
        g_host_pending_release_type = 0;
    }
}

/* The address argument of connect_host and disconnect_host: 0 none (empty, or for connect_host
 * only the duration in seconds that POST /bt/reconnect adds), 1 an address, -1 something that is
 * not an address. That last case does nothing: it used to mean "every host". */
static int cmd_addr_arg(const char *arg, bd_addr_t out, bool duration_ok) {
    while (*arg == ' ') arg++;
    if (!*arg) return 0;
    if (parse_bd_addr(arg, out)) return 1;
    const char *p = arg;
    while (*p >= '0' && *p <= '9') p++;
    size_t digits = (size_t)(p - arg);
    while (*p == ' ') p++;
    return (duration_ok && *p == '\0' && digits > 0 && digits <= 5) ? 0 : -1;
}

/* The key store as hub_btstack opened it at start. A restore renames another file over it; the
 * running BTstack keeps using the old, deleted one (restored pairings unknown, new ones lost). */
static struct stat s_tlv_at_start;
static bool s_tlv_at_start_ok = false;

static bool key_store_replaced(void) {
    struct stat st;
    if (!s_tlv_at_start_ok || stat(TLV_DB_PATH, &st) != 0) return false;
    return st.st_ino != s_tlv_at_start.st_ino || st.st_dev != s_tlv_at_start.st_dev;
}

btstack_timer_source_t cmd_poll_timer;
static int g_cmd_sock_fd = -1;
static btstack_data_source_t g_cmd_sock_ds;
static btstack_timer_source_t g_pairing_timer;

void pairing_timeout_cancel(void) {
    btstack_run_loop_remove_timer(&g_pairing_timer);
}

/* Leave pairing mode: not discoverable, drop the pending device link, and reconnect the
 * host that pairing mode disconnected if an activity is running. */
void pairing_mode_off(const char *reason) {
    pairing_timeout_cancel();
    g_host_pairing = false;
    gap_discoverable_control(0);
    bt_pin_pairing_end();
    g_pairing_pages = BT_PAGES_ALL;
    bt_set_pairing_profile(BT_PROFILE_KEYBOARD);
    /* A pairing that never happened must not link its device to the next host that connects */
    unlink(BT_PENDING_PAIR_FILE);
    char msg[128];
    snprintf(msg, sizeof(msg), "Classic HID Host pairing disabled (%s)", reason);
    log_msg(msg);
    update_status(app_state == APP_READY ? "ready" : "standby");
    update_bthid_status();
    char cur_act[64] = "-1";
    read_current_activity(cur_act, sizeof(cur_act));
    bd_addr_t tgt;
    if (cur_act[0] && strcmp(cur_act, "-1") != 0 && strcasecmp(cur_act, "poweroff") != 0 &&
        get_reconnect_target(tgt) && !is_host_connected(tgt)) {
        start_host_reconnect(tgt, MAX_HOST_RECONNECT_ATTEMPTS);
    }
}

static void pairing_timeout_handler(btstack_timer_source_t *ts) {
    UNUSED(ts);
    if (g_host_pairing) pairing_mode_off("timeout");
}

static uint32_t s_pairing_started_ms;
/* When the pairing timer fires; it runs whenever pairing mode is on */
static uint32_t s_pairing_ends_ms;

static void pairing_timer_arm(uint32_t ms) {
    s_pairing_ends_ms = btstack_run_loop_get_time_ms() + ms;
    btstack_run_loop_remove_timer(&g_pairing_timer);
    btstack_run_loop_set_timer_handler(&g_pairing_timer, pairing_timeout_handler);
    btstack_run_loop_set_timer(&g_pairing_timer, ms);
    btstack_run_loop_add_timer(&g_pairing_timer);
}

/* Keep pairing mode on for want_ms from now, but not past limit_ms after pair_host_on, and never
 * shorter than it runs already */
static void pairing_timer_extend(uint32_t want_ms, uint32_t limit_ms) {
    if (!g_host_pairing) return;
    uint32_t now = btstack_run_loop_get_time_ms();
    uint32_t used = now - s_pairing_started_ms;
    if (used >= limit_ms) return;
    uint32_t ms = limit_ms - used < want_ms ? limit_ms - used : want_ms;
    if ((int32_t)(now + ms - s_pairing_ends_ms) <= 0) return;
    pairing_timer_arm(ms);
}

void pairing_timeout_restart(void) {
    pairing_timer_extend(PAIRING_TIMEOUT_MS, PAIRING_MAX_MS);
}

void pairing_timeout_hold_pin(void) {
    pairing_timer_extend(PAIRING_PIN_HOLD_MS, PAIRING_MAX_MS + PAIRING_PIN_HOLD_MS);
}

/* ---- Generic Classic BT page (fire-and-forget connection request) --------
 * IPC: "bt_page <target_bdaddr> [spoof_bdaddr]"
 *
 * Sends a raw HCI Create Connection to <target>.  If spoof_bdaddr is given,
 * the controller's BD_ADDR is temporarily changed to it before paging and
 * restored after the Connection Complete event (see bd_addr_cmd()).
 *
 * Uses hci_send_cmd_packet() (raw HCI) instead of gap_connect() to avoid
 * creating an hci_connection_t entry in BTstack's connection list, which
 * would block all subsequent hid_device_connect() calls for ~15 seconds
 * until the HCI page timeout fires. */
static bd_addr_t s_page_target;
static bd_addr_t s_page_orig_addr;      /* saved BEFORE spoof */
static bool      s_page_spoofed = false;
static bool      s_page_active  = false;
/* A page with no Connection Complete for the target (lost event, a Create Connection the
 * controller refused) ends here: without it every later bt_page was dropped as busy and a
 * spoofed address stayed. Longer than the controller's page timeout (5.12 s by default). */
#define BT_PAGE_TIMEOUT_MS 10000
static btstack_timer_source_t s_page_timer;

/* The vendor command that sets the controller's BD_ADDR, built into pkt (at least 28 bytes): its
 * length, or 0 when the controller has none known here.
 * - CSR (the Hub's CSR8811): BCCMD write of persistent-store key 0x0001 (BD_ADDR) to RAM.
 * - Broadcom (a Raspberry Pi's controller; BTstack reports Cypress and Infineon as Broadcom):
 *   Write_BD_ADDR, OCF 0x001, the address in HCI order.
 * The CSR command sent to a Broadcom controller failed while the page went on, and the log
 * said the address had been changed. */
static int bd_addr_cmd(const bd_addr_t a, uint8_t *pkt) {
    switch (hci_get_manufacturer()) {
    case BLUETOOTH_COMPANY_ID_CAMBRIDGE_SILICON_RADIO: {
        const uint8_t csr[28] = {
            0x00, 0xFC, 25, 0xC2,
            0x02, 0x00, 0x0c, 0x00, 0x11, 0x47, 0x03, 0x70,
            0x00, 0x00, 0x01, 0x00, 0x04, 0x00, 0x08, 0x00,
            a[3], 0x00, a[5], a[4],
            a[2], 0x00, a[1], a[0]
        };
        memcpy(pkt, csr, sizeof(csr));
        return (int)sizeof(csr);
    }
    case BLUETOOTH_COMPANY_ID_BROADCOM_CORPORATION:
    case BLUETOOTH_COMPANY_ID_CYPRESS_SEMICONDUCTOR:
    case BLUETOOTH_COMPANY_ID_INFINEON_TECHNOLOGIES_AG:
        pkt[0] = 0x01; pkt[1] = 0xFC; pkt[2] = 6;
        for (int i = 0; i < 6; i++) pkt[3 + i] = a[5 - i];
        return 9;
    default:
        return 0;
    }
}

int bt_bd_addr_conf_read(bd_addr_t out) {
    FILE *f = fopen(BT_BD_ADDR_FILE, "r");
    if (!f) return 0;
    char line[64] = "";
    int ok = fgets(line, sizeof(line), f) != NULL;
    fclose(f);
    if (!ok) return 0;
    line[strcspn(line, " \t\r\n")] = '\0';
    bd_addr_t a;
    if (strlen(line) != 17 || !parse_bd_addr(line, a)) return 0;
    static const bd_addr_t zero = {0};
    if (memcmp(a, zero, 6) == 0) return 0;
    memcpy(out, a, 6);
    return 1;
}

void bt_bd_addr_set_command(bd_addr_t addr, uint8_t *cmd) {
    char msg[128];
    if (bd_addr_cmd(addr, cmd) > 0) {
        snprintf(msg, sizeof(msg), "BD_ADDR: setting %s (from %s)", bd_addr_to_str(addr), BT_BD_ADDR_FILE);
    } else {
        cmd[0] = 0x09; cmd[1] = 0x10; cmd[2] = 0; /* Read_BD_ADDR */
        snprintf(msg, sizeof(msg), "BD_ADDR: this controller (manufacturer 0x%04x) cannot change its "
                 "address, %s not used", hci_get_manufacturer(), BT_BD_ADDR_FILE);
    }
    log_msg(msg);
}

static void bt_page_restore_addr(void) {
    if (!s_page_spoofed) return;
    uint8_t pkt[28];
    int len = bd_addr_cmd(s_page_orig_addr, pkt);
    if (len == 0 || hci_send_cmd_packet(pkt, len) != 0) log_msg("bt_page: BD_ADDR restore command not sent");
    else log_msg("bt_page: BD_ADDR restored");
    s_page_spoofed = false;
}

static void bt_page_end(void) {
    btstack_run_loop_remove_timer(&s_page_timer);
    bt_page_restore_addr();
    s_page_active = false;
}

static void bt_page_timeout(btstack_timer_source_t *ts) {
    (void)ts;
    if (!s_page_active) return;
    log_msg("bt_page: no Connection Complete for the target, page ended");
    bt_page_end();
}

void bt_page_on_complete(const bd_addr_t addr, uint8_t status, hci_con_handle_t handle) {
    if (!s_page_active) return;
    if (memcmp(addr, s_page_target, 6) != 0) return;

    char msg[128];
    snprintf(msg, sizeof(msg), "bt_page: Complete for %s status=0x%02x handle=0x%04x",
             bd_addr_to_str(addr), status, handle);
    log_msg(msg);

    if (status == 0 && handle != 0 && handle != HCI_CON_HANDLE_INVALID) {
        /* Page succeeded — send raw HCI Disconnect (we only needed the page) */
        uint8_t disc[7];
        disc[0] = 0x06; disc[1] = 0x04; /* HCI Disconnect opcode */
        disc[2] = 3;                     /* parameter length */
        disc[3] = handle & 0xFF; disc[4] = (handle >> 8) & 0xFF;
        disc[5] = 0x13;                  /* reason: Remote User Terminated */
        if (hci_send_cmd_packet(disc, 6) != 0) log_msg("bt_page: Disconnect command not sent");
    }

    bt_page_end();
}

static void bt_page(const bd_addr_t target, const char *spoof_str) {
    if (s_page_active) {
        log_msg("bt_page: busy, request dropped");
        return;
    }

    memcpy(s_page_target, target, 6);
    s_page_active = true;
    s_page_spoofed = false;

    char msg[128];
    snprintf(msg, sizeof(msg), "bt_page: Paging %s", bd_addr_to_str(target));
    log_msg(msg);

    /* Save original BD_ADDR BEFORE any spoof */
    gap_local_bd_addr(s_page_orig_addr);

    if (spoof_str && spoof_str[0]) {
        bd_addr_t spoof;
        if (parse_bd_addr(spoof_str, spoof)) {
            uint8_t pkt[28];
            int len = bd_addr_cmd(spoof, pkt);
            if (len == 0) {
                char nmsg[128];
                snprintf(nmsg, sizeof(nmsg), "bt_page: this controller (manufacturer 0x%04x) cannot change "
                         "its BD_ADDR, page dropped", hci_get_manufacturer());
                log_msg(nmsg);
                s_page_active = false;
                return;
            }
            if (hci_send_cmd_packet(pkt, len) != 0) {
                log_msg("bt_page: spoof command not sent, page dropped");
                s_page_active = false;
                return;
            }
            s_page_spoofed = true;

            char smsg[128];
            snprintf(smsg, sizeof(smsg), "bt_page: Spoofed BD_ADDR to %s", spoof_str);
            log_msg(smsg);
        }
    }

    /* Raw HCI Create Connection — bypasses BTstack's connection state machine */
    uint8_t cc[16];
    cc[0] = 0x05; cc[1] = 0x04;  /* opcode: HCI Create Connection (OGF=1, OCF=5) */
    cc[2] = 13;                   /* parameter length */
    /* BD_ADDR in HCI wire order (little-endian) */
    cc[3] = target[5]; cc[4] = target[4]; cc[5] = target[3];
    cc[6] = target[2]; cc[7] = target[1]; cc[8] = target[0];
    cc[9] = 0x18; cc[10] = 0xCC; /* packet type: DM1|DH1|DM3|DH3|DM5|DH5 */
    cc[11] = 0x01;               /* page scan repetition mode R1 */
    cc[12] = 0x00;               /* reserved */
    cc[13] = 0x00; cc[14] = 0x00; /* clock offset: none */
    cc[15] = 0x00;               /* allow role switch: no */
    if (hci_send_cmd_packet(cc, 16) != 0) {
        log_msg("bt_page: Create Connection not sent");
        bt_page_restore_addr();
        s_page_active = false;
        return;
    }
    btstack_run_loop_set_timer_handler(&s_page_timer, &bt_page_timeout);
    btstack_run_loop_set_timer(&s_page_timer, BT_PAGE_TIMEOUT_MS);
    btstack_run_loop_add_timer(&s_page_timer);
}


/* The key pipe is read as soon as hub_daemon writes to it. It used to be read only from the
 * 100 ms command timer: every key waited up to 100 ms, and a press and its release written
 * within one period reached the host back to back. */
static btstack_data_source_t g_bthid_fifo_ds;
static char s_fifo_carry[256]; /* a line cut by the end of a read */
static size_t s_fifo_carry_len = 0;

static void bthid_fifo_process(btstack_data_source_t *ds, btstack_data_source_callback_type_t callback_type) {
    (void)ds;
    if (callback_type == DATA_SOURCE_CALLBACK_READ) poll_bthid_fifo();
}

/* "KEY <key>" or "KEY <code>\t<command name>": hub_daemon sends both when a command's code may be a
 * key name; the command's name counts only when the code is none. */
static void send_key_or_name(char *keys, int hold_mode) {
    char *name = strchr(keys, '\t');
    if (name) *name++ = '\0';
    if (!send_host_named_key_ex(keys, hold_mode) && name) send_host_named_key_ex(name, hold_mode);
}

void poll_bthid_fifo(void) {
    if (g_bthid_fifo_fd < 0) {
        struct stat st;
        if (stat(BTHID_FIFO, &st) == 0 && !S_ISFIFO(st.st_mode)) unlink(BTHID_FIFO);
        if (stat(BTHID_FIFO, &st) != 0) mkfifo(BTHID_FIFO, 0666);
        chmod(BTHID_FIFO, 0666);
        g_bthid_fifo_fd = open(BTHID_FIFO, O_RDWR | O_NONBLOCK);
        if (g_bthid_fifo_fd < 0) return;
        btstack_run_loop_set_data_source_fd(&g_bthid_fifo_ds, g_bthid_fifo_fd);
        btstack_run_loop_set_data_source_handler(&g_bthid_fifo_ds, &bthid_fifo_process);
        btstack_run_loop_add_data_source(&g_bthid_fifo_ds);
        btstack_run_loop_enable_data_source_callbacks(&g_bthid_fifo_ds, DATA_SOURCE_CALLBACK_READ);
    }

    char buf[1024 + sizeof(s_fifo_carry)];
    memcpy(buf, s_fifo_carry, s_fifo_carry_len);
    ssize_t n = read(g_bthid_fifo_fd, buf + s_fifo_carry_len, 1023);
    if (n <= 0) return;
    n += (ssize_t)s_fifo_carry_len;
    s_fifo_carry_len = 0;
    buf[n] = 0;
    /* A read that ends in the middle of a line (more than 1023 bytes were waiting): keep the cut
     * line for the next read. Its two halves used to run as two commands, each typed to the host
     * as text. */
    if (buf[n - 1] != '\n' && buf[n - 1] != '\r') {
        char *last_nl = strrchr(buf, '\n');
        if (last_nl && strlen(last_nl + 1) < sizeof(s_fifo_carry)) {
            s_fifo_carry_len = strlen(last_nl + 1);
            memcpy(s_fifo_carry, last_nl + 1, s_fifo_carry_len);
            last_nl[1] = 0;
        }
    }

    char *save = NULL;
    char *line = strtok_r(buf, "\r\n", &save);
    while (line) {
        while (*line == ' ') line++;
        if (*line) {
            if (strncasecmp(line, "pair_host_on", 12) == 0 ||
                strncasecmp(line, "pair_host_off", 13) == 0 ||
                strncasecmp(line, "pin_reply", 9) == 0 ||
                strncasecmp(line, "pin_cancel", 10) == 0 ||
                strncasecmp(line, "connect_host", 12) == 0 ||
                strncasecmp(line, "disconnect_host", 15) == 0 ||
                strncasecmp(line, "stop_scan", 9) == 0 ||
                strncasecmp(line, "scan", 4) == 0 ||
                strncasecmp(line, "pair ", 5) == 0) {
                bt_req_begin();
                execute_btstack_cmd(line);
                bt_req_end_command();
                line = strtok_r(NULL, "\r\n", &save);
                continue;
            }
            if (strncasecmp(line, "reload_map", 10) == 0) {
                bt_req_begin();
                bt_remote_invalidate_map();
                bt_req_end_command();
                line = strtok_r(NULL, "\r\n", &save);
                continue;
            }
            if (strncmp(line, "TS ", 3) == 0) {
                /* Key trace: the times of the next command, sent by hub_daemon with debug logging on */
                bt_hid_trace_begin(line + 3);
                line = strtok_r(NULL, "\r\n", &save);
                continue;
            }
            if (strncmp(line, "TARGET ", 7) == 0) {
                /* "TARGET <addr> req=<id>": hub_daemon wants a reply for the command after it
                 * (bt_reply.h). Taken also when the address cannot be used: that command is
                 * answered no_host. */
                const char *rq = strstr(line + 7, " req=");
                if (rq) {
                    char *rend = NULL;
                    unsigned long rid = strtoul(rq + 5, &rend, 10);
                    if (rend != rq + 5 && rid > 0 && rid <= 0xffffffffUL) bt_req_take((uint32_t)rid);
                }
                bd_addr_t t_addr;
                host_conn_t *th = parse_bd_addr(line + 7, t_addr) ? register_host_target(t_addr, NULL) : NULL;
                if (th) {
                    int i = (int)(th - g_hosts);
                    g_active_host_idx = i;
                    if (!g_hosts[i].connected || g_hosts[i].hid_cid == 0) {
                        if (!g_host_reconnect_active) {
                            if (rq) start_host_reconnect_forced(t_addr, MAX_HOST_RECONNECT_ATTEMPTS);
                            else start_host_reconnect(t_addr, MAX_HOST_RECONNECT_ATTEMPTS);
                        } else {
                            host_try_renew(t_addr);
                            try_connect_host_addr(t_addr);
                        }
                    }
                } else {
                    /* An address that does not parse, or no room in the host table: the keys
                     * that follow are dropped. They used to go to the previous target host. */
                    g_active_host_idx = BT_HOST_IDX_NONE;
                    char tmsg[96];
                    snprintf(tmsg, sizeof(tmsg), "TARGET %.40s cannot be used: its keys are dropped", line + 7);
                    log_msg(tmsg);
                }
                line = strtok_r(NULL, "\r\n", &save);
                continue;
            }
            bt_hid_trace_command(line);
            /* the request of this line (if its TARGET line carried one): every report it queues
             * on its host counts, and the reply goes out when they left the queue (bt_reply.c) */
            bt_req_begin();
            uint16_t cur_cid = get_target_host_hid_cid();
            if (cur_cid == 0 && g_active_host_idx != BT_HOST_IDX_NONE) {
                if (!g_host_reconnect_active) {
                    bd_addr_t tgt;
                    if (g_active_host_idx >= 0 && g_active_host_idx < MAX_HOST_CONNS && !is_null_bd_addr(g_hosts[g_active_host_idx].addr)) {
                        start_host_reconnect(g_hosts[g_active_host_idx].addr, 20);
                    } else if (get_pinned_host_target(tgt)) {
                        start_host_reconnect(tgt, 20);
                    } else {
                        try_connect_host();
                    }
                }
            }
            if (strncmp(line, "TEXT ", 5) == 0) {
                send_host_text(line + 5);
            } else if (strncmp(line, "KBD_DOWN ", 9) == 0) {
                /* Keyboard usage (hex), held until RELEASE */
                unsigned int kcode = 0;
                if (sscanf(line + 9, "%x", &kcode) == 1 && kcode > 0 && kcode <= 0xFF) {
                    g_host_send_hold_mode = 1;
                    send_host_keyboard_report(0, (uint8_t)kcode);
                    g_host_send_hold_mode = 0;
                }
            } else if (strncmp(line, "KBD ", 4) == 0) {
                /* Keyboard usage (hex), press and release */
                unsigned int kcode = 0;
                if (sscanf(line + 4, "%x", &kcode) == 1 && kcode > 0 && kcode <= 0xFF) {
                    send_host_keyboard_report(0, (uint8_t)kcode);
                }
            } else if (strncmp(line, "KEYDOWN ", 8) == 0) {
                send_key_or_name(line + 8, 1);
            } else if (strncmp(line, "KEYUP ", 6) == 0) {
                send_host_release_all();
            } else if (strncmp(line, "KEY ", 4) == 0) {
                send_key_or_name(line + 4, 0);
            } else if (strncmp(line, "PS3_DOWN ", 9) == 0 || strncmp(line, "PS3 ", 4) == 0) {
                /* A BD Remote key code (hex) for a PS3 host; PS3_DOWN holds it until RELEASE */
                bool hold = line[3] == '_';
                unsigned int code = 0;
                if (sscanf(line + (hold ? 9 : 4), "%x", &code) == 1) {
                    g_host_send_hold_mode = hold;
                    if (!send_host_ps3_code(code)) log_msg("PS3 key code unknown, dropped");
                    g_host_send_hold_mode = 0;
                }
            } else if (strcasecmp(line, "RELEASE") == 0 || strcasecmp(line, "RELEASE_ALL") == 0) {
                send_host_release_all();
            } else if (strncmp(line, "CONSUMER_DOWN ", 14) == 0) {
                unsigned int ccode = 0;
                if (sscanf(line + 14, "%x", &ccode) == 1) {
                    g_host_send_hold_mode = 1;
                    send_host_consumer_report((uint16_t)ccode);
                    g_host_send_hold_mode = 0;
                }
            } else if (strncmp(line, "CONSUMER_UP", 11) == 0) {
                send_host_release_all();
            } else if (strncmp(line, "CONSUMER ", 9) == 0) {
                unsigned int ccode = 0;
                if (sscanf(line + 9, "%x", &ccode) == 1) {
                    send_host_consumer_report((uint16_t)ccode);
                }
            } else if (strncmp(line, "MOUSE ", 6) == 0) {
                int btn = 0, dx = 0, dy = 0, wheel = 0;
                int count = sscanf(line + 6, "%d %d %d %d", &btn, &dx, &dy, &wheel);
                if (count >= 3) {
                    g_host_mouse_buttons = (uint8_t)(btn & 0x07);
                    send_host_mouse_report(g_host_mouse_buttons, mouse_delta(dx), mouse_delta(dy), mouse_delta(wheel));
                }
            } else if (strncmp(line, "MOUSE_MOVE ", 11) == 0) {
                int dx = 0, dy = 0;
                if (sscanf(line + 11, "%d %d", &dx, &dy) == 2) {
                    send_host_mouse_report(g_host_mouse_buttons, mouse_delta(dx), mouse_delta(dy), 0);
                }
            } else if (strncmp(line, "MOUSE_CLICK ", 12) == 0) {
                const char *p = line + 12;
                while (*p == ' ') p++;
                uint8_t b = 1;
                if (strcasecmp(p, "right") == 0 || strcmp(p, "2") == 0) b = 2;
                else if (strcasecmp(p, "middle") == 0 || strcmp(p, "3") == 0) b = 4;
                send_host_mouse_click(b);
            } else if (strncmp(line, "MOUSE_DOWN ", 11) == 0) {
                const char *p = line + 11;
                while (*p == ' ') p++;
                uint8_t b = 1;
                if (strcasecmp(p, "right") == 0 || strcmp(p, "2") == 0) b = 2;
                else if (strcasecmp(p, "middle") == 0 || strcmp(p, "3") == 0) b = 4;
                else if (atoi(p) > 0) b = (uint8_t)atoi(p);
                /* a host without the mouse page gets no press, so no release either */
                if (target_host_pages() & BT_PAGE_MOUSE) g_host_mouse_buttons |= b;
                send_host_mouse_report(g_host_mouse_buttons, 0, 0, 0);
            } else if (strncmp(line, "MOUSE_UP ", 9) == 0) {
                const char *p = line + 9;
                while (*p == ' ') p++;
                uint8_t b = 1;
                if (strcasecmp(p, "right") == 0 || strcmp(p, "2") == 0) b = 2;
                else if (strcasecmp(p, "middle") == 0 || strcmp(p, "3") == 0) b = 4;
                else if (atoi(p) > 0) b = (uint8_t)atoi(p);
                uint8_t was = g_host_mouse_buttons;
                g_host_mouse_buttons &= ~b;
                uint16_t mcid = get_target_host_hid_cid();
                if ((was & b) && !(target_host_pages() & BT_PAGE_MOUSE) && mcid) {
                    /* the mouse page went off while the button was down: its release still goes,
                     * as the release of a key pressed before its page went off */
                    uint8_t mrel[6] = {0xa1, 0x03, g_host_mouse_buttons, 0, 0, 0};
                    bt_hid_send_report(mcid, mrel, sizeof(mrel));
                } else {
                    send_host_mouse_report(g_host_mouse_buttons, 0, 0, 0);
                }
            } else if (strncmp(line, "MOUSE_WHEEL ", 12) == 0) {
                int w = 0;
                if (sscanf(line + 12, "%d", &w) == 1) {
                    send_host_mouse_report(g_host_mouse_buttons, 0, 0, mouse_delta(w));
                }
            } else if (strncmp(line, "RAW ", 4) == 0) {
                uint8_t raw[16];
                int rlen = parse_hex_bytes(line + 4, raw, sizeof(raw));
                cur_cid = get_target_host_hid_cid();
                if (rlen > 0 && cur_cid != 0 && bt_pages_report_ok(raw, rlen)) {
                    bt_hid_send_report(cur_cid, raw, rlen);
                    g_keys_sent++;
                    update_bthid_status();
                    raw_report_sent(raw, rlen, cur_cid);
                }
            } else if (strchr(line, '|')) {
                // Pipe-separated report sequence: press|release
                char *pipe = strchr(line, '|');
                *pipe = 0;
                char *rel_str = pipe + 1;
                uint8_t press_buf[16];
                int press_len = parse_hex_bytes(line, press_buf, sizeof(press_buf));
                uint8_t rel_buf[16];
                int rel_len = parse_hex_bytes(rel_str, rel_buf, sizeof(rel_buf));
                cur_cid = get_target_host_hid_cid();
                if (cur_cid == 0) {
                    if (press_len >= 5 && press_buf[0] == 0xa1) {
                        char wake[24] = "";
                        if (press_buf[1] == 0x01 && press_buf[4] != 0) {
                            snprintf(wake, sizeof(wake), "KEY %02x %02x", press_buf[2], press_buf[4]);
                        } else if (press_buf[1] == 0x02 && (press_buf[2] != 0 || press_buf[3] != 0)) {
                            snprintf(wake, sizeof(wake), "CONSUMER %04x", (unsigned)(press_buf[2] | (press_buf[3] << 8)));
                        }
                        wake_key_keep(wake);
                    }
                    if (!g_host_reconnect_active && g_active_host_idx != BT_HOST_IDX_NONE) {
                        bd_addr_t tgt;
                        if (g_active_host_idx >= 0 && g_active_host_idx < MAX_HOST_CONNS && !is_null_bd_addr(g_hosts[g_active_host_idx].addr)) {
                            start_host_reconnect(g_hosts[g_active_host_idx].addr, 20);
                        } else if (get_pinned_host_target(tgt)) {
                            start_host_reconnect(tgt, 20);
                        } else {
                            try_connect_host();
                        }
                    }
                } else if (press_len > 0 && bt_pages_report_ok(press_buf, press_len)) {
                    if (g_host_pending_release_type != 0) {
                        btstack_run_loop_remove_timer(&g_host_key_release_timer);
                        send_host_release_all();
                    }
                    bt_hid_send_report(cur_cid, press_buf, press_len);
                    if (rel_len > 0) {
                        memcpy(g_host_custom_release_buf, rel_buf, rel_len);
                        g_host_custom_release_len = rel_len;
                        g_host_pending_cid = cur_cid;
                        g_host_pending_release_type = 3;
                        arm_host_key_release_timer(30);
                    } else {
                        raw_report_sent(press_buf, press_len, cur_cid);
                    }
                    g_keys_sent++;
                    update_bthid_status();
                }
            } else if ((strncasecmp(line, "A101", 4) == 0 || strncasecmp(line, "A102", 4) == 0 || strncasecmp(line, "A103", 4) == 0) && strlen(line) >= 8) {
                uint8_t rep[16];
                int rlen = parse_hex_bytes(line, rep, sizeof(rep));
                cur_cid = get_target_host_hid_cid();
                if (cur_cid == 0) {
                    if (rlen >= 5 && rep[0] == 0xa1) {
                        char wake[24] = "";
                        if (rep[1] == 0x01 && rep[4] != 0) {
                            snprintf(wake, sizeof(wake), "KEY %02x %02x", rep[2], rep[4]);
                        } else if (rep[1] == 0x02 && (rep[2] != 0 || rep[3] != 0)) {
                            snprintf(wake, sizeof(wake), "CONSUMER %04x", (unsigned)(rep[2] | (rep[3] << 8)));
                        }
                        wake_key_keep(wake);
                    }
                    if (!g_host_reconnect_active && g_active_host_idx != BT_HOST_IDX_NONE) {
                        bd_addr_t tgt;
                        if (g_active_host_idx >= 0 && g_active_host_idx < MAX_HOST_CONNS && !is_null_bd_addr(g_hosts[g_active_host_idx].addr)) {
                            start_host_reconnect(g_hosts[g_active_host_idx].addr, 20);
                        } else if (get_pinned_host_target(tgt)) {
                            start_host_reconnect(tgt, 20);
                        } else {
                            try_connect_host();
                        }
                    }
                } else if (rlen > 0 && bt_pages_report_ok(rep, rlen)) {
                    if (g_host_pending_release_type != 0) {
                        btstack_run_loop_remove_timer(&g_host_key_release_timer);
                        send_host_release_all();
                    }
                    bt_hid_send_report(cur_cid, rep, rlen);
                    g_host_pending_cid = cur_cid;
                    if (rep[1] == 0x01 && report_down_type(rep, rlen) == 1) {
                        g_host_pending_release_type = 1;
                        arm_host_key_release_timer(30);
                    } else if (rep[1] == 0x02 && (rep[2] != 0 || rep[3] != 0)) {
                        g_host_pending_release_type = 2;
                        arm_host_key_release_timer(30);
                    } else if (rep[1] == 0x03 && rlen > 2 && rep[2] != 0) {
                        g_host_pending_release_type = 4;
                        arm_host_key_release_timer(30);
                    }
                    g_keys_sent++;
                    update_bthid_status();
                }
            } else {
                if (!send_host_named_key(line)) {
                    send_host_text(line);
                }
            }
            bt_req_end(g_active_host_idx != BT_HOST_IDX_NONE, get_target_host_hid_cid() != 0);
        }
        line = strtok_r(NULL, "\r\n", &save);
    }
}

int (*bt_cmd_forward)(const char *cmd, const char *verb);

void execute_btstack_cmd(const char *cmd_in) {
    if (!cmd_in) return;
    char cmd[128] = "";
    strncpy(cmd, cmd_in, sizeof(cmd) - 1);
    char *p = cmd + strlen(cmd) - 1;
    while (p >= cmd && (*p == '\r' || *p == '\n' || *p == ' ')) *p-- = 0;
    if (!cmd[0]) return;
    if (bt_cmd_forward) {
        const char *verb = strncasecmp(cmd, "adv_listen ", 11) == 0 ? "adv_listen"
                         : strncasecmp(cmd, "adv ", 4) == 0       ? "adv"
                         : strncasecmp(cmd, "bt_page", 7) == 0    ? "bt_page" : NULL;
        if (verb && bt_cmd_forward(cmd, verb)) return;
    }

    if (strcasecmp(cmd, "link_sync") == 0) {
        /* hub_daemon (re)started, or lost a link event: every host's link again (bt_reply.h) */
        bt_reply_hello();
    } else if (strncasecmp(cmd, "adv_listen ", 11) == 0) {
        bt_listen_handle_cmd(cmd + 11);
    } else if (strcasecmp(cmd, "stop_scan") == 0 || strcasecmp(cmd, "scan_off") == 0 || strcasecmp(cmd, "scan_stop") == 0) {
        stop_user_scan();
    } else if (strncasecmp(cmd, "scan", 4) == 0) {
        start_user_scan();
    } else if (strncasecmp(cmd, "host_forget", 11) == 0) {
        /* A classic host (POST /api/bt-forget-host). The word does not start with "forget": an
         * older hub_btstack, which reads any "forget..." as the BLE remote, ignores it. */
        bd_addr_t tgt;
        if (cmd_addr_arg(cmd + 11, tgt, false) != 1) {
            log_msg("host_forget: not a Bluetooth address, ignored");
            return;
        }
        forget_classic_host(tgt);
    } else if (strncasecmp(cmd, "forget", 6) == 0) {
        forget_ble_remote();
    } else if (strncasecmp(cmd, "pair ", 5) == 0) {
        char *addr_str = cmd + 5;
        while (*addr_str == ' ') addr_str++;
        start_user_pair(addr_str);
    } else if (strncasecmp(cmd, "pair_host_on", 12) == 0) {
        stop_host_reconnect();
        /* Disconnect the hosts the way disconnect_host does: close the HID channels and let the
         * close events update g_hosts[]. Tearing the ACL link down at once (gap_disconnect) and
         * clearing hid_cid by hand left BTstack's HID instance with a stale channel, so every
         * later hid_device_connect() to that host returned the old cid and did nothing until
         * hub_btstack restarted. Keep the link keys: pairing a new host must not unpair the
         * others; a host that forgot its key starts Secure Simple Pairing, which pairing mode
         * accepts. */
        for (int i = 0; i < MAX_HOST_CONNS; i++) {
            if (g_hosts[i].connected && g_hosts[i].hid_cid) {
                host_close_by_hub(&g_hosts[i]);
            }
        }
        if (g_host_connected && g_host_hid_cid) {
            hid_device_disconnect(g_host_hid_cid);
        }
        char *name = cmd + 12;
        while (*name == ' ') name++;
        /* "pair_host_on [profile=ps3] [pages=kbd+media] <name>": what the Hub pairs as (default
         * the keyboard with every page) */
        uint8_t profile = BT_PROFILE_KEYBOARD;
        uint8_t pages = BT_PAGES_ALL;
        bool seen_profile = false, seen_pages = false;
        for (;;) {
            /* each option once: a second "pages=" or "profile=" starts the name (hub_daemon
             * names both when the name itself starts with one) */
            bool is_profile = !seen_profile && strncasecmp(name, "profile=", 8) == 0;
            bool is_pages = !seen_pages && strncasecmp(name, "pages=", 6) == 0;
            if (!is_profile && !is_pages) break;
            seen_profile |= is_profile;
            seen_pages |= is_pages;
            const char *val = name + (is_profile ? 8 : 6);
            char vbuf[24] = "";
            size_t n = strcspn(val, " ");
            if (n < sizeof(vbuf)) memcpy(vbuf, val, n);
            if (is_profile) {
                int p = bt_profile_from_name(vbuf);
                if (p >= 0) profile = (uint8_t)p;
            } else {
                int p = bt_pages_from_str(vbuf);
                if (p > 0) pages = (uint8_t)p;
            }
            name = (char *)val + n;
            while (*name == ' ') name++;
        }
        g_pairing_pages = profile == BT_PROFILE_PS3 ? BT_PAGES_ALL : pages;
        if (name[0]) {
            /* set on the controller by bt_set_pairing_profile below */
            strncpy(g_host_name, name, sizeof(g_host_name) - 1);
        }
        g_host_pairing = true;
        g_pairing_new_key_valid = false;
        /* name, class of device (keyboard + pointing device, or the BD Remote) and SDP records */
        bt_set_pairing_profile(profile);
        gap_connectable_control(1);
        gap_discoverable_control(1);
        /* Pairing mode used to stay on until switched off, discoverable and accepting any
         * pairing request; end it after PAIRING_TIMEOUT_MS */
        s_pairing_started_ms = btstack_run_loop_get_time_ms();
        pairing_timer_arm(PAIRING_TIMEOUT_MS);
        char msg[128];
        char pstr[24];
        snprintf(msg, sizeof(msg), "Classic HID Host pairing enabled as '%s' (%s%s%s, %d s)",
                 profile == BT_PROFILE_PS3 ? PS3_REMOTE_NAME : g_host_name, bt_profile_name(profile),
                 profile == BT_PROFILE_PS3 ? "" : " ", profile == BT_PROFILE_PS3 ? "" : bt_pages_str(g_pairing_pages, pstr, sizeof(pstr)),
                 PAIRING_TIMEOUT_MS / 1000);
        log_msg(msg);
        update_status(app_state == APP_READY ? "ready" : "standby");
        update_bthid_status();
    } else if (strncasecmp(cmd, "classic_input_pair", 18) == 0) {
        /* a Classic HID remote as an input (bt_classic_input.c): register one in pairing mode */
        bt_classic_input_pair_start();
    } else if (strncasecmp(cmd, "classic_input_forget", 20) == 0) {
        bt_classic_input_forget();
    } else if (strncasecmp(cmd, "pair_host_off", 13) == 0) {
        pairing_mode_off("requested");
    } else if (strncasecmp(cmd, "pin_reply", 9) == 0 || strncasecmp(cmd, "pin_cancel", 10) == 0) {
        bt_pin_command(cmd);
    } else if (strncasecmp(cmd, "connect_host", 12) == 0) {
        /* "connect_host [<addr>] [pages=kbd+media] [<seconds>]": pages= sets what a keyboard
         * host gets from now on (taken out before the address and duration are read); the Hub stops
         * trying after the seconds, 0 or none: no limit */
        char args[128];
        snprintf(args, sizeof(args), "%s", cmd + 12);
        int new_pages = 0;
        char *pg = strstr(args, "pages=");
        if (pg) {
            size_t n = strcspn(pg + 6, " ");
            char vbuf[24] = "";
            if (n < sizeof(vbuf)) memcpy(vbuf, pg + 6, n);
            new_pages = bt_pages_from_str(vbuf);
            memset(pg, ' ', 6 + n);
            if (new_pages <= 0) {
                log_msg("connect_host: pages= names no known page, ignored");
                return;
            }
        }
        char *addr_str = args;
        while (*addr_str == ' ') addr_str++;
        bd_addr_t tgt;
        int has_addr = cmd_addr_arg(addr_str, tgt, true);
        if (has_addr < 0) {
            log_msg("connect_host: not a Bluetooth address, ignored");
            return;
        }
        unsigned long secs = strtoul(has_addr ? addr_str + 17 : addr_str, NULL, 10);
        if (new_pages > 0) {
            /* a host in the table, or one the Hub has a link key for: an unknown address gets
             * no line in the profile file */
            host_conn_t *ph = NULL;
            for (int i = 0; has_addr && i < MAX_HOST_CONNS; i++) {
                if (memcmp(g_hosts[i].addr, tgt, 6) == 0) ph = &g_hosts[i];
            }
            link_key_t lk;
            link_key_type_t lkt;
            if (!ph && has_addr && gap_get_link_key_for_bd_addr(tgt, lk, &lkt)) ph = register_host_target(tgt, NULL);
            char pmsg[160], pstr[24];
            if (!ph) {
                log_msg("connect_host: pages= needs a paired host address, ignored");
            } else if (ph->profile == BT_PROFILE_PS3) {
                snprintf(pmsg, sizeof(pmsg), "connect_host: %s is a PS3 host, pages= ignored", bd_addr_to_str(tgt));
                log_msg(pmsg);
            } else {
                /* only pages of the record the host paired with: its descriptor has no other
                 * report IDs, so another page needs a new pairing */
                uint8_t paired = ph->paired_pages ? ph->paired_pages : BT_PAGES_ALL;
                uint8_t want = (uint8_t)new_pages & paired;
                if ((uint8_t)new_pages & ~paired) {
                    snprintf(pmsg, sizeof(pmsg), "connect_host: %s paired without the pages %s: pair it again to add them",
                             bd_addr_to_str(tgt), bt_pages_str((uint8_t)new_pages & ~paired, pstr, sizeof(pstr)));
                    log_msg(pmsg);
                }
                if (!want) {
                    log_msg("connect_host: no page of pages= is in the host's record, ignored");
                } else if (want != host_pages_effective(ph)) {
                    ph->pages = want;
                    host_mode_save(tgt, BT_PROFILE_KEYBOARD, paired, want);
                    snprintf(pmsg, sizeof(pmsg), "Host %s now gets the pages %s", bd_addr_to_str(tgt),
                             bt_pages_str(want, pstr, sizeof(pstr)));
                    log_msg(pmsg);
                    update_status(app_state == APP_READY ? "ready" : "standby");
                }
            }
        }
        if (g_host_connecting && (time(NULL) - g_host_connecting_start) < 5) {
            /* Another connection attempt is running: this host waits for its turn instead of
             * the command being dropped */
            if (has_addr && !is_host_connected(tgt)) {
                host_try_limit(tgt, secs);
                try_connect_host_addr(tgt); /* inside the window it queues the host */
            }
            return;
        }
        if (has_addr) {
            if (is_host_connected(tgt)) return;
            host_try_limit(tgt, secs);
            start_host_reconnect_forced(tgt, MAX_HOST_RECONNECT_ATTEMPTS);
        } else {
            /* No address: the host keys go to (the activity's target, else the pinned host).
             * "Any host connected" used to count as done, which with two hosts left the one
             * that matters disconnected. */
            bd_addr_t def_tgt;
            if (get_reconnect_target(def_tgt)) {
                if (is_host_connected(def_tgt)) return;
                host_try_limit(def_tgt, secs);
                start_host_reconnect_forced(def_tgt, MAX_HOST_RECONNECT_ATTEMPTS);
            } else if (!is_null_bd_addr(g_host_addr)) {
                if (is_host_connected(g_host_addr)) return;
                host_try_limit(g_host_addr, secs);
                start_host_reconnect_forced(g_host_addr, MAX_HOST_RECONNECT_ATTEMPTS);
            } else {
                try_connect_host();
            }
        }
    } else if (strncasecmp(cmd, "stop_reconnect", 14) == 0) {
        stop_host_reconnect();
        rq_clear(); /* the hosts waiting for their turn stop too */
        wake_key_drop(NULL); /* and no kept key goes out at a later connection */
    } else if (strncasecmp(cmd, "disconnect_host", 15) == 0) {
        /* A disconnect that was asked for must not be undone by the auto-reconnect on the close
         * event; a key for the host, connect_host or the next activity start reconnects it.
         * Per host: disconnecting one host must not stop another from auto-reconnecting. */
        char *addr_str = cmd + 15;
        while (*addr_str == ' ') addr_str++;
        bd_addr_t tgt;
        int has_addr = cmd_addr_arg(addr_str, tgt, false);
        if (has_addr < 0) {
            log_msg("disconnect_host: not a Bluetooth address, ignored");
            return;
        }
        if (has_addr) {
            set_host_manual_disconnect(tgt, true);
            rq_remove(tgt);
            /* Stop the reconnect loop only when it is for this host (or for every host); a loop
             * for another host goes on. A stopped loop lets the next waiting host start. */
            if (g_host_reconnect_active &&
                (is_null_bd_addr(g_host_reconnect_target) || memcmp(g_host_reconnect_target, tgt, 6) == 0)) {
                stop_host_reconnect();
                host_reconnect_next();
            }
            for (int i = 0; i < MAX_HOST_CONNS; i++) {
                if (memcmp(g_hosts[i].addr, tgt, 6) == 0 && g_hosts[i].hid_cid) {
                    host_close_by_hub(&g_hosts[i]);
                    char dmsg[64];
                    snprintf(dmsg, sizeof(dmsg), "Host %s disconnect requested", addr_str);
                    log_msg(dmsg);
                }
            }
        } else {
            bd_addr_t all_hosts;
            memset(all_hosts, 0, sizeof(all_hosts));
            stop_host_reconnect();
            set_host_manual_disconnect(all_hosts, true);
            rq_clear();
            for (int i = 0; i < MAX_HOST_CONNS; i++) {
                if (g_hosts[i].connected && g_hosts[i].hid_cid) {
                    host_close_by_hub(&g_hosts[i]);
                }
            }
            if (g_host_connected && g_host_hid_cid) {
                hid_device_disconnect(g_host_hid_cid);
            }
            log_msg("Host disconnect requested for all");
        }
    } else if (strncasecmp(cmd, "adv ", 4) == 0) {
        bt_adv_handle_cmd(cmd + 4);
    } else if (strncmp(cmd, "key ", 4) == 0) {
        send_host_named_key(cmd + 4);
    } else if (strncmp(cmd, "text ", 5) == 0) {
        send_host_text(cmd + 5);
    } else if (strcasecmp(cmd, "reload_map") == 0) {
        bt_remote_invalidate_map();
        log_msg("BLE remote map invalidated");
        if (key_store_replaced()) {
            /* hub_daemon sends reload_map after a restore: start again (the supervisor does)
             * so that the restored key store is the one in use */
            log_msg("Key store replaced on disk (restore): restarting to load it");
            g_running = 0;
            /* leave the run loop now; cmd_poll_timeout() would also do it within 100 ms */
            btstack_run_loop_trigger_exit();
        }
    } else if (strncasecmp(cmd, "bt_page", 7) == 0) {
        char *p = cmd + 7;
        while (*p == ' ') p++;
        char target_str[32] = "";
        char spoof_str[32] = "";
        sscanf(p, "%31s %31s", target_str, spoof_str);
        bd_addr_t tgt;
        if (!parse_bd_addr(target_str, tgt)) {
            log_msg("bt_page: invalid target address");
            return;
        }
        bt_page(tgt, spoof_str[0] ? spoof_str : NULL);
    }
}

static void cmd_sock_process(btstack_data_source_t *ds, btstack_data_source_callback_type_t callback_type) {
    (void)ds;
    if (callback_type == DATA_SOURCE_CALLBACK_READ && g_cmd_sock_fd >= 0) {
        char buf[256];
        ssize_t n = recvfrom(g_cmd_sock_fd, buf, sizeof(buf) - 1, 0, NULL, NULL);
        if (n > 0) {
            buf[n] = 0;
            execute_btstack_cmd(buf);
        }
    }
}

void init_cmd_socket(void) {
    unlink(CMD_SOCK);
    g_cmd_sock_fd = socket(AF_UNIX, SOCK_DGRAM, 0);
    if (g_cmd_sock_fd < 0) {
        fprintf(stderr, "[hub_btstack] Failed to create IPC socket: %s\n", strerror(errno));
        return;
    }
    fcntl(g_cmd_sock_fd, F_SETFD, FD_CLOEXEC);
    fcntl(g_cmd_sock_fd, F_SETFL, fcntl(g_cmd_sock_fd, F_GETFL, 0) | O_NONBLOCK);

    struct sockaddr_un sun;
    memset(&sun, 0, sizeof(sun));
    sun.sun_family = AF_UNIX;
    strncpy(sun.sun_path, CMD_SOCK, sizeof(sun.sun_path) - 1);
    if (bind(g_cmd_sock_fd, (struct sockaddr *)&sun, sizeof(sun)) < 0) {
        fprintf(stderr, "[hub_btstack] Failed to bind IPC socket %s: %s\n", CMD_SOCK, strerror(errno));
        close(g_cmd_sock_fd);
        g_cmd_sock_fd = -1;
        return;
    }
    chmod(CMD_SOCK, 0660);
    s_tlv_at_start_ok = (stat(TLV_DB_PATH, &s_tlv_at_start) == 0);

    btstack_run_loop_set_data_source_fd(&g_cmd_sock_ds, g_cmd_sock_fd);
    btstack_run_loop_set_data_source_handler(&g_cmd_sock_ds, &cmd_sock_process);
    btstack_run_loop_add_data_source(&g_cmd_sock_ds);
    btstack_run_loop_enable_data_source_callbacks(&g_cmd_sock_ds, DATA_SOURCE_CALLBACK_READ);
    {
        char imsg[160];
        snprintf(imsg, sizeof(imsg), "IPC command socket initialized: %s", CMD_SOCK);
        log_msg(imsg);
    }
}

void cleanup_cmd_socket(void) {
    if (g_cmd_sock_fd >= 0) {
        btstack_run_loop_remove_data_source(&g_cmd_sock_ds);
        close(g_cmd_sock_fd);
        g_cmd_sock_fd = -1;
        unlink(CMD_SOCK);
    }
}

void check_command_file(void) {
    poll_bthid_fifo();

    if (g_user_scan_active && time(NULL) >= g_user_scan_end) {
        g_user_scan_active = false;
        log_msg("BLE remote scan window ended");
        write_scan_results(false);
        gap_stop_scan();
        hog_start_connect();
        return;
    }

    struct stat cst;
    if (stat(CMD_FILE, &cst) != 0) return;
    time_t now = time(NULL);
    if (now - cst.st_mtime > CMD_FILE_MAX_AGE_S || cst.st_mtime - now > CMD_FILE_MAX_AGE_S) {
        unlink(CMD_FILE);
        log_msg("Stale command file dropped (written while hub_btstack was not running)");
        return;
    }
    FILE *f = fopen(CMD_FILE, "r");
    if (!f) return;
    char cmd[128] = "";
    if (fgets(cmd, sizeof(cmd), f)) {
        char *p = cmd + strlen(cmd) - 1;
        while (p >= cmd && (*p == '\r' || *p == '\n' || *p == ' ')) *p-- = 0;
    }
    fclose(f);
    unlink(CMD_FILE);

    if (cmd[0]) {
        execute_btstack_cmd(cmd);
    }
}

void cmd_poll_timeout(btstack_timer_source_t *ts) {
    if (!g_running) {
        btstack_run_loop_trigger_exit();
        return;
    }
    bt_classic_input_poll();
    check_command_file();
    bt_req_tick(); /* the time limits of the requests (bt_reply.h) */
    btstack_run_loop_remove_timer(ts);
    btstack_run_loop_set_timer(ts, 100);
    btstack_run_loop_add_timer(ts);
}
