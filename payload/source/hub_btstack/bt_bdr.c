/* BD Remote bridge (bt_bdr.h). Registration: a limited inquiry (the remote in pairing mode answers
 * the LIAC with class 0x00250C) finds it, and the Hub opens its HID channels without
 * authentication, as a PS3 does; the remote then keeps the Hub as its host. From then on the
 * remote connects to the Hub when a key is pressed: build/patches/btstack.patch lets that one
 * address (and PS3 hosts) open the HID channels without authentication, and hands its DATA
 * reports here raw (hid_device would check them against the keyboard descriptor). Each report
 * goes unchanged to the PS3 host; with the PS3's link down a key starts the connect that wakes
 * the PS3, as the real remote's PS button does. */
#include "bt_bdr.h"
#include "bt_pairing.h"
#include "bt_hid.h"
#include "bt_ps3.h"
#include "../atomic_file.h"

#define BDR_INQUIRY_UNITS 8      /* 8 x 1.28 s */
#define BDR_LIAC          0x9E8B00
#define BDR_GIAC          0x9E8B33
#define BDR_WAKE_GAP_MS   3000   /* one wake connect per this long */

/* build/patches/btstack.patch */
void l2cap_set_security_exempt_handler(bool (*handler)(const uint8_t *addr, uint16_t psm));
void hid_device_register_raw_data_callback(bool (*callback)(uint16_t hid_cid, const uint8_t *packet, uint16_t size));

static bd_addr_t s_addr;          /* the bridged remote, all zero: none */
static bool s_have;
static uint16_t s_cid;            /* its HID link, 0 while down */
static bool s_pairing;            /* registration running */
static bool s_found;              /* the inquiry found a remote */
static bd_addr_t s_pair_addr;
static bool s_connecting;         /* the Hub opens the found remote's channels */
static uint32_t s_last_wake_ms;
static char s_addr_str[18];

static void status_changed(void) {
    update_status(app_state == APP_READY ? "ready" : "standby");
}

static void save(void) {
    if (s_have) {
        char line[32];
        snprintf(line, sizeof(line), "%s\n", bd_addr_to_str(s_addr));
        atomic_file_write(BDR_FILE, line, strlen(line));
    } else {
        unlink(BDR_FILE);
    }
}

static void load(void) {
    s_have = false;
    FILE *f = fopen(BDR_FILE, "r");
    if (!f) return;
    char line[32] = "";
    if (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n ")] = '\0';
        s_have = sscanf_bd_addr(line, s_addr) != 0;
    }
    fclose(f);
}

const char *bt_bdr_addr_str(void) {
    if (!s_have) return "";
    snprintf(s_addr_str, sizeof(s_addr_str), "%s", bd_addr_to_str(s_addr));
    return s_addr_str;
}
bool bt_bdr_connected(void) { return s_cid != 0; }
bool bt_bdr_pairing(void) { return s_pairing; }

static bool is_bridged(const uint8_t *addr) {
    return s_have && memcmp(addr, s_addr, 6) == 0;
}

/* L2CAP: incoming HID channels that need no authentication. The bridged remote, the remote being
 * registered, and PS3 hosts (the PS3 holds no link key for its BD Remote). Everyone else gets the
 * level of the service (authenticated). */
static bool security_exempt(const uint8_t *addr, uint16_t psm) {
    if (psm != PSM_HID_CONTROL && psm != PSM_HID_INTERRUPT) return false;
    if (is_bridged(addr)) return true;
    if (s_pairing && s_found && memcmp(addr, s_pair_addr, 6) == 0) return true;
    return host_profile_load(addr) == BT_PROFILE_PS3;
}

/* The PS3 host the reports go to: the connected one, else (*down) the first known one */
static host_conn_t *ps3_host(bool *down) {
    host_conn_t *known = NULL;
    for (int i = 0; i < MAX_HOST_CONNS; i++) {
        host_conn_t *h = &g_hosts[i];
        if (is_null_bd_addr(h->addr) || h->profile != BT_PROFILE_PS3) continue;
        if (h->connected && h->hid_cid) { *down = false; return h; }
        if (!known) known = h;
    }
    *down = true;
    return known;
}

/* hid_device: a DATA packet on a link; true when it was the bridged remote's (then forwarded) */
static bool raw_data(uint16_t hid_cid, const uint8_t *packet, uint16_t size) {
    if (hid_cid == 0 || hid_cid != s_cid) return false;
    if (size < 2 || packet[0] != 0xA1) return true; /* only input reports go on */
    bool down = true;
    host_conn_t *h = ps3_host(&down);
    if (!h) {
        hub_bt_log_debug("BD Remote bridge: key dropped, no PS3 host is paired");
        return true;
    }
    if (!down) {
        bt_hid_send_report(h->hid_cid, packet, size);
        return true;
    }
    /* a key down (report byte 11: 1 while a key is down) with the PS3's link down: connect,
     * which wakes a PS3 in standby; the key itself is dropped */
    bool key_down = size >= PS3_REPORT_LEN && packet[11] == 1;
    uint32_t now = btstack_run_loop_get_time_ms();
    if (key_down && !g_host_connecting && (uint32_t)(now - s_last_wake_ms) >= BDR_WAKE_GAP_MS) {
        s_last_wake_ms = now;
        log_msg("BD Remote bridge: PS3 link down, connecting to it");
        try_connect_host_addr(h->addr);
    }
    return true;
}

void bt_bdr_init(void) {
    load();
    l2cap_set_security_exempt_handler(security_exempt);
    hid_device_register_raw_data_callback(raw_data);
    if (s_have) {
        char msg[96];
        snprintf(msg, sizeof(msg), "BD Remote bridge: remote %s, keys go to the PS3", bd_addr_to_str(s_addr));
        log_msg(msg);
    }
}

static void pairing_end(const char *why) {
    s_pairing = false;
    s_found = false;
    s_connecting = false;
    gap_inquiry_set_lap(BDR_GIAC);
    char msg[128];
    snprintf(msg, sizeof(msg), "BD Remote bridge: registration ended (%s)", why);
    log_msg(msg);
    status_changed();
}

void bt_bdr_pair_start(void) {
    if (s_pairing) return;
    s_pairing = true;
    s_found = false;
    s_connecting = false;
    gap_inquiry_set_lap(BDR_LIAC);
    int err = gap_inquiry_start(BDR_INQUIRY_UNITS);
    char msg[128];
    snprintf(msg, sizeof(msg), "BD Remote bridge: looking for a BD Remote in pairing mode (hold START + ENTER), err=%d", err);
    log_msg(msg);
    if (err) pairing_end("inquiry could not start");
    else status_changed();
}

void bt_bdr_forget(void) {
    if (s_cid) hid_device_disconnect(s_cid);
    s_cid = 0;
    bool had = s_have;
    s_have = false;
    memset(s_addr, 0, sizeof(s_addr));
    save();
    if (s_pairing) pairing_end("forgotten");
    log_msg(had ? "BD Remote bridge: remote forgotten" : "BD Remote bridge: no remote to forget");
    status_changed();
}

void bt_bdr_inquiry_result(const bd_addr_t addr, uint32_t cod) {
    if (!s_pairing || s_found || !bt_bdr_is_remote_cod(cod)) return;
    /* not a host the Hub knows (a PS3 has another class anyway) */
    for (int i = 0; i < MAX_HOST_CONNS; i++) {
        if (memcmp(g_hosts[i].addr, addr, 6) == 0) return;
    }
    s_found = true;
    memcpy(s_pair_addr, addr, 6);
    char msg[96];
    snprintf(msg, sizeof(msg), "BD Remote bridge: found %s (class 0x%06x)", bd_addr_to_str(addr), (unsigned)cod);
    log_msg(msg);
    gap_inquiry_stop(); /* the connect waits for the inquiry to end */
}

void bt_bdr_inquiry_complete(void) {
    if (!s_pairing || s_connecting) return;
    if (!s_found) {
        pairing_end("no BD Remote in pairing mode found");
        return;
    }
    /* the remote holds no link key: its channels open without authentication */
    gap_security_level_t prev = gap_get_security_level();
    gap_set_security_level(LEVEL_0);
    uint16_t cid = 0;
    uint8_t status = hid_device_connect(s_pair_addr, &cid);
    gap_set_security_level(prev);
    if (status != ERROR_CODE_SUCCESS) {
        char msg[96];
        snprintf(msg, sizeof(msg), "connect failed, status 0x%02x", status);
        pairing_end(msg);
        return;
    }
    s_connecting = true;
}

bool bt_bdr_on_opened(uint8_t status, uint16_t cid, const bd_addr_t addr) {
    bool registering = s_pairing && s_found && memcmp(addr, s_pair_addr, 6) == 0;
    if (!registering && !is_bridged(addr)) return false;
    char msg[128];
    if (status != ERROR_CODE_SUCCESS) {
        if (registering) {
            snprintf(msg, sizeof(msg), "opening %s failed, status 0x%02x", bd_addr_to_str(addr), status);
            pairing_end(msg);
        }
        return true;
    }
    if (registering) {
        /* a remote registered before is replaced: the PS3 keeps one BD Remote, so does the bridge */
        if (s_have && s_cid && memcmp(s_addr, addr, 6) != 0) hid_device_disconnect(s_cid);
        memcpy(s_addr, addr, 6);
        s_have = true;
        save();
        s_cid = cid;
        snprintf(msg, sizeof(msg), "BD Remote bridge: registered %s, its keys go to the PS3", bd_addr_to_str(addr));
        log_msg(msg);
        pairing_end("registered");
        return true;
    }
    s_cid = cid;
    snprintf(msg, sizeof(msg), "BD Remote bridge: remote %s connected", bd_addr_to_str(addr));
    log_msg(msg);
    status_changed();
    return true;
}

bool bt_bdr_is_ours(const bd_addr_t addr) {
    return is_bridged(addr) || (s_pairing && s_found && memcmp(addr, s_pair_addr, 6) == 0);
}

bool bt_bdr_pin_request(const bd_addr_t addr) {
    if (host_profile_load(addr) == BT_PROFILE_PS3) {
        /* a PS3 authenticates its BD Remote with the remote's fixed legacy PIN */
        log_msg("BD Remote: the PS3 asks for the BD Remote PIN, answering 0000");
        gap_pin_code_response(addr, "0000");
        return true;
    }
    if (!(s_pairing && s_found && memcmp(addr, s_pair_addr, 6) == 0)) return false;
    log_msg("BD Remote bridge: the remote asks for its PIN, answering 0000");
    gap_pin_code_response(addr, "0000");
    return true;
}

bool bt_bdr_on_closed(uint16_t cid) {
    if (cid == 0 || cid != s_cid) return false;
    s_cid = 0;
    hub_bt_log_debug("BD Remote bridge: remote link closed (it sleeps between keys)");
    status_changed();
    return true;
}
