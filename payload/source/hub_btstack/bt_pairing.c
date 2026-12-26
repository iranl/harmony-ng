#include "bt_le_pair_window.h"
#include "bt_pairing.h"
#include "bt_remote.h"
#include "bt_listen.h"
#include "bt_adv.h"
#include "bt_status_json.h"
#include "bt_pin.h"
#include "bt_ps3.h"
#include "bt_classic_input.h"
#include "bt_reply.h"
#include "bt_cmd.h"
#include "bt_identity.h"
#include "bt_instance.h"
#include "bt_paths.h"

/* bt_state.h gives this instance's paths; the tests' fake BTstack leaves these to the defaults */
#ifndef BT_HOSTS_UP_FILE
#define BT_HOSTS_UP_FILE BT_LEGACY_HOSTS_UP_FILE
#endif
#ifndef HOST_TARGET_FILE
#define HOST_TARGET_FILE BT_LEGACY_HOST_TARGET
#endif
#include "../atomic_file.h"
#include "../net_device.h"
#include "../remote_slots.h"

/* Hosts connected right now, kept in /tmp (BT_HOSTS_UP_FILE, bt_state.h): after a hub_btstack
 * restart (deploy, crash) the same hosts are reconnected, not only the activity's. Gone after a
 * reboot. */
static uint8_t s_hosts_before[MAX_HOST_CONNS][6];
static int s_hosts_before_n;
static bool s_hosts_restore_done;
static uint8_t s_hosts_saved[MAX_HOST_CONNS][6];
static int s_hosts_saved_n = -1;

#include "bt_wake_key.h"

#ifndef DEVICES_FILE
#define DEVICES_FILE "/data/harmony/config/devices.json"
#endif

discovered_remote_t g_discovered[MAX_DISCOVERED];
int g_discovered_count = 0;
bool g_user_scan_active = false;
time_t g_user_scan_end = 0;

uint16_t get_target_host_hid_cid(void) {
    /* Once a target host is chosen (TARGET line), its keys go to it or nowhere: falling back to
     * another connected host sent e.g. Shield keys to a TV. Without a target (g_active_host_idx
     * -1, e.g. the web UI's "Auto") any connected host is used, as before. A target that could
     * not be used (BT_HOST_IDX_NONE) gets nothing. */
    if (g_active_host_idx == BT_HOST_IDX_NONE) return 0;
    if (g_active_host_idx >= 0 && g_active_host_idx < MAX_HOST_CONNS) {
        if (g_hosts[g_active_host_idx].connected && g_hosts[g_active_host_idx].hid_cid) {
            return g_hosts[g_active_host_idx].hid_cid;
        }
        return 0;
    }
    for (int i = 0; i < MAX_HOST_CONNS; i++) {
        if (g_hosts[i].connected && g_hosts[i].hid_cid) {
            return g_hosts[i].hid_cid;
        }
    }
    return 0;
}

uint8_t target_host_profile(void) {
    /* the chosen host's, connected or not: a key kept for its reconnect is built for it */
    if (g_active_host_idx >= 0 && g_active_host_idx < MAX_HOST_CONNS) return g_hosts[g_active_host_idx].profile;
    uint16_t cid = get_target_host_hid_cid();
    for (int i = 0; cid && i < MAX_HOST_CONNS; i++) {
        if (g_hosts[i].connected && g_hosts[i].hid_cid == cid) return g_hosts[i].profile;
    }
    return BT_PROFILE_KEYBOARD;
}

/* addr's line in BT_PROFILES_FILE: "<addr> ps3", or "<addr> <paired pages> [<pages on>]"
 * ("kbd+media", the pages on only when fewer than paired); tok2 "" when there is none */
static bool host_line_load(const bd_addr_t addr, char tok[16], char tok2[16]) {
    bool found = false;
    FILE *f = fopen(BT_PROFILES_FILE, "r");
    if (!f) return false;
    char line[64];
    while (fgets(line, sizeof(line), f)) {
        char a[18], name[16], name2[16] = "";
        bd_addr_t la;
        if (sscanf(line, "%17s %15s %15s", a, name, name2) >= 2 && parse_bd_addr(a, la) && memcmp(la, addr, 6) == 0) {
            memcpy(tok, name, sizeof(name));
            memcpy(tok2, name2, sizeof(name2));
            found = true;
        }
    }
    fclose(f);
    return found;
}

static bool host_token_valid(const char *tok) {
    return bt_profile_from_name(tok) >= 0 || bt_pages_from_str(tok) >= 0;
}

uint8_t host_pages_effective(const host_conn_t *h) {
    uint8_t paired = h->paired_pages ? h->paired_pages : BT_PAGES_ALL;
    uint8_t on = (h->pages ? h->pages : BT_PAGES_ALL) & paired;
    return on ? on : paired;
}

uint8_t target_host_pages(void) {
    if (g_active_host_idx >= 0 && g_active_host_idx < MAX_HOST_CONNS) {
        return host_pages_effective(&g_hosts[g_active_host_idx]);
    }
    uint16_t cid = get_target_host_hid_cid();
    for (int i = 0; cid && i < MAX_HOST_CONNS; i++) {
        if (g_hosts[i].connected && g_hosts[i].hid_cid == cid) return host_pages_effective(&g_hosts[i]);
    }
    return BT_PAGES_ALL;
}

uint8_t host_profile_load(const bd_addr_t addr) {
    char tok[16], tok2[16];
    if (host_line_load(addr, tok, tok2) && bt_profile_from_name(tok) == BT_PROFILE_PS3) return BT_PROFILE_PS3;
    return BT_PROFILE_KEYBOARD;
}

uint8_t host_paired_pages_load(const bd_addr_t addr) {
    char tok[16], tok2[16];
    int p = host_line_load(addr, tok, tok2) ? bt_pages_from_str(tok) : -1;
    return p > 0 ? (uint8_t)p : BT_PAGES_ALL;
}

uint8_t host_pages_load(const bd_addr_t addr) {
    char tok[16], tok2[16];
    if (!host_line_load(addr, tok, tok2)) return BT_PAGES_ALL;
    int paired = bt_pages_from_str(tok);
    int on = tok2[0] ? bt_pages_from_str(tok2) : -1;
    if (paired <= 0) paired = BT_PAGES_ALL;
    return on > 0 && (on & paired) ? (uint8_t)(on & paired) : (uint8_t)paired;
}

void host_profile_save(const bd_addr_t addr, uint8_t profile) {
    host_mode_save(addr, profile, BT_PAGES_ALL, BT_PAGES_ALL);
}

void host_mode_save(const bd_addr_t addr, uint8_t profile, uint8_t paired, uint8_t pages) {
    /* the other hosts' lines stay; this host's line is replaced, or dropped for the keyboard
     * with every page */
    /* a line is at most "<addr> kbd+media+mouse kbd+media+mouse\n" (51 bytes): room for 16
     * hosts and this one; a line that would not leave room for this host's own is dropped whole */
    enum { HOST_LINE_MAX = 64 };
    char out[17 * HOST_LINE_MAX + 1] = "";
    size_t used = 0;
    FILE *f = fopen(BT_PROFILES_FILE, "r");
    if (f) {
        char line[HOST_LINE_MAX];
        while (fgets(line, sizeof(line), f)) {
            char a[18], name[16], name2[16] = "", one[HOST_LINE_MAX];
            bd_addr_t la;
            if (sscanf(line, "%17s %15s %15s", a, name, name2) < 2 || !parse_bd_addr(a, la) || !host_token_valid(name)) continue;
            if (memcmp(la, addr, 6) == 0) continue;
            int n = (name2[0] && bt_pages_from_str(name2) > 0) ? snprintf(one, sizeof(one), "%s %s %s\n", a, name, name2)
                                                               : snprintf(one, sizeof(one), "%s %s\n", a, name);
            if (n <= 0 || n >= (int)sizeof(one) || used + (size_t)n + HOST_LINE_MAX >= sizeof(out)) continue;
            memcpy(out + used, one, (size_t)n + 1);
            used += (size_t)n;
        }
        fclose(f);
    }
    paired &= BT_PAGES_ALL;
    if (!paired) paired = BT_PAGES_ALL;
    pages &= paired;
    if (!pages) pages = paired;
    char pbuf[16], obuf[16];
    if (profile == BT_PROFILE_PS3) {
        used += (size_t)snprintf(out + used, sizeof(out) - used, "%s %s\n", bd_addr_to_str(addr), bt_profile_name(profile));
    } else if (pages != paired) {
        used += (size_t)snprintf(out + used, sizeof(out) - used, "%s %s %s\n", bd_addr_to_str(addr),
                                 bt_pages_str(paired, pbuf, sizeof(pbuf)), bt_pages_str(pages, obuf, sizeof(obuf)));
    } else if (paired != BT_PAGES_ALL) {
        used += (size_t)snprintf(out + used, sizeof(out) - used, "%s %s\n", bd_addr_to_str(addr), bt_pages_str(paired, pbuf, sizeof(pbuf)));
    }
    if (!used) {
        unlink(BT_PROFILES_FILE);
        return;
    }
    if (atomic_file_write_str(BT_PROFILES_FILE, out) != 0) {
        char emsg[128];
        snprintf(emsg, sizeof(emsg), "Could not save %s", BT_PROFILES_FILE);
        log_msg(emsg);
    }
}

bool is_any_host_connected(void) {
    for (int i = 0; i < MAX_HOST_CONNS; i++) {
        if (g_hosts[i].connected && g_hosts[i].hid_cid) return true;
    }
    return false;
}

/* Every host with an address is connected (a null-target reconnect loop connects them all);
 * false with no known host, so such a loop still tries the fallbacks in try_connect_host() */
bool all_known_hosts_connected(void) {
    bool any = false;
    for (int i = 0; i < MAX_HOST_CONNS; i++) {
        if (is_null_bd_addr(g_hosts[i].addr)) continue;
        any = true;
        if (!g_hosts[i].connected || !g_hosts[i].hid_cid) return false;
    }
    return any;
}

bool is_host_connected(const bd_addr_t addr) {
    for (int i = 0; i < MAX_HOST_CONNS; i++) {
        if (memcmp(g_hosts[i].addr, addr, 6) == 0 && g_hosts[i].connected && g_hosts[i].hid_cid) return true;
    }
    return false;
}

static uint64_t link_now_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)(ts.tv_nsec / 1000000);
}

void host_note_link(host_conn_t *h, uint8_t end) {
    if (!h) return;
    h->link_end = end;
    h->link_ms = link_now_ms();
    h->hub_close = false;
}

/* The link events of bt_main.c's packet handler, here so they are tested (test_bt_hub_btstack.c) */
void host_link_up(host_conn_t *h) {
    host_note_link(h, BT_LINK_END_NONE); /* the device state's "on" */
    if (h) h->try_until_ms = 0;
}

static host_conn_t *host_by_addr(const bd_addr_t addr) {
    for (int i = 0; i < MAX_HOST_CONNS; i++) {
        if (!is_null_bd_addr(addr) && memcmp(g_hosts[i].addr, addr, 6) == 0) return &g_hosts[i];
    }
    return NULL;
}

void host_try_limit(const bd_addr_t addr, unsigned long secs) {
    host_conn_t *h = register_host_target(addr, NULL);
    if (!h) return;
    h->try_secs = secs;
    h->try_until_ms = secs ? link_now_ms() + (uint64_t)secs * 1000u : 0;
}

/* Whether the time to connect this host is over */
static bool host_try_over(const bd_addr_t addr) {
    const host_conn_t *h = host_by_addr(addr);
    return h && h->try_until_ms && link_now_ms() >= h->try_until_ms;
}

void host_try_renew(const bd_addr_t addr) {
    const host_conn_t *h = host_by_addr(addr);
    if (host_try_over(addr)) host_try_limit(addr, h->try_secs);
}

/* The host whose HID channel closed last (not by the Hub), with its ACL link, for host_link_lost() */
static bd_addr_t s_closed_addr;
static hci_con_handle_t s_closed_handle = HCI_CON_HANDLE_INVALID;

void host_link_hid_closed(host_conn_t *h) {
    if (!h) return;
    s_closed_handle = h->hub_close ? HCI_CON_HANDLE_INVALID : h->acl_handle;
    memcpy(s_closed_addr, h->addr, 6);
    host_note_link(h, h->hub_close ? BT_LINK_END_HUB : BT_LINK_END_HOST);
}

void host_link_acl_dropped(host_conn_t *h, uint8_t reason) {
    /* the link went without its HID close first (out of range, supervision timeout) */
    if (h && h->connected) host_note_link(h, bt_link_end_acl(reason, h->hub_close));
}

void host_link_open_failed(host_conn_t *h, uint8_t status) {
    if (!h) return;
    uint8_t end = bt_link_end_open_failed(status, h->hub_close);
    /* the device state: no answer = off; cancelled by the Hub = not known. A refused attempt says
     * nothing about power: it must not hide how the link ended before (a host close, whose hold
     * runs on, or the Hub's own close) from a reader that did not see that write */
    if (end == BT_LINK_END_FAILED && (h->link_end == BT_LINK_END_HOST || h->link_end == BT_LINK_END_HUB)) return;
    host_note_link(h, end);
}

void host_close_by_hub(host_conn_t *h) {
    if (!h || !h->hid_cid) return;
    h->hub_close = true;
    hid_device_disconnect(h->hid_cid);
}

bool host_manual_disconnect(const bd_addr_t addr) {
    for (int i = 0; i < MAX_HOST_CONNS; i++) {
        if (!is_null_bd_addr(g_hosts[i].addr) && memcmp(g_hosts[i].addr, addr, 6) == 0) {
            return g_hosts[i].manual_disconnect;
        }
    }
    return false;
}

void set_host_manual_disconnect(const bd_addr_t addr, bool on) {
    bool all = is_null_bd_addr(addr);
    for (int i = 0; i < MAX_HOST_CONNS; i++) {
        if (is_null_bd_addr(g_hosts[i].addr)) continue;
        if (all || memcmp(g_hosts[i].addr, addr, 6) == 0) g_hosts[i].manual_disconnect = on;
    }
}

/* True when the requested host is connected; for a null address (a loop over every known host),
 * when all of them are: with two hosts the first to connect used to end the loop for the other */
static bool host_target_connected(const bd_addr_t target) {
    return is_null_bd_addr(target) ? all_known_hosts_connected() : is_host_connected(target);
}

bool get_reconnect_target(bd_addr_t out) {
    /* The host of the current activity (last TARGET) first, then the pinned one */
    if (g_active_host_idx >= 0 && g_active_host_idx < MAX_HOST_CONNS && !is_null_bd_addr(g_hosts[g_active_host_idx].addr)) {
        memcpy(out, g_hosts[g_active_host_idx].addr, 6);
        return true;
    }
    return get_pinned_host_target(out) != 0;
}

/* Names that only stand in until the host's device name is known */
static bool is_placeholder_host_name(const char *name) {
    return !name || !name[0] || strcmp(name, "Harmony Keyboard") == 0 || strncmp(name, "Host ", 5) == 0;
}

host_conn_t * register_host_target(const bd_addr_t addr, const char *name) {
    if (is_null_bd_addr(addr)) return NULL;
    for (int i = 0; i < MAX_HOST_CONNS; i++) {
        if (memcmp(g_hosts[i].addr, addr, 6) == 0) {
            if (name && name[0] && is_placeholder_host_name(g_hosts[i].name)) {
                strncpy(g_hosts[i].name, name, sizeof(g_hosts[i].name) - 1);
                g_hosts[i].name[sizeof(g_hosts[i].name) - 1] = '\0';
            }
            return &g_hosts[i];
        }
    }
    for (int i = 0; i < MAX_HOST_CONNS; i++) {
        if (is_null_bd_addr(g_hosts[i].addr)) {
            memcpy(g_hosts[i].addr, addr, 6);
            /* no link yet: 0 is a valid connection handle, and a failed connection to this host
             * used to call gap_disconnect(0), which can close another device's link */
            g_hosts[i].acl_handle = HCI_CON_HANDLE_INVALID;
            g_hosts[i].profile = host_profile_load(addr);
            g_hosts[i].pages = host_pages_load(addr);
            g_hosts[i].paired_pages = host_paired_pages_load(addr);
            if (name && name[0]) {
                strncpy(g_hosts[i].name, name, sizeof(g_hosts[i].name) - 1);
                g_hosts[i].name[sizeof(g_hosts[i].name) - 1] = '\0';
            } else {
                snprintf(g_hosts[i].name, sizeof(g_hosts[i].name), "Host %s", bd_addr_to_str(addr));
            }
            return &g_hosts[i];
        }
    }
    return NULL;
}

/* Read once at start, before anything rewrites the file */
void bt_hosts_load_before_restart(void) {
    s_hosts_before_n = bt_hosts_file_read(BT_HOSTS_UP_FILE, s_hosts_before, MAX_HOST_CONNS);
}

/* Rewrites the file when the set of connected hosts changed; not before the hosts connected
 * before the restart were queued, so a crash during the start does not lose them */
static void bt_hosts_save_connected(void) {
    if (!s_hosts_restore_done) return;
    uint8_t now[MAX_HOST_CONNS][6];
    int n = 0;
    for (int i = 0; i < MAX_HOST_CONNS; i++) {
        if (!is_null_bd_addr(g_hosts[i].addr) && g_hosts[i].connected && g_hosts[i].hid_cid) memcpy(now[n++], g_hosts[i].addr, 6);
    }
    if (n == s_hosts_saved_n && memcmp(now, s_hosts_saved, (size_t)n * 6) == 0) return;
    if (bt_hosts_file_write(BT_HOSTS_UP_FILE, (const uint8_t (*)[6])now, n) == 0) {
        memcpy(s_hosts_saved, now, (size_t)n * 6);
        s_hosts_saved_n = n;
    }
}

void update_bthid_status(void) {
    bt_hosts_save_connected();
    cJSON *root = cJSON_CreateObject();
    if (!root) return;
    cJSON_AddBoolToObject(root, "ok", 1);
    cJSON_AddBoolToObject(root, "runtime", 1);
    cJSON_AddNumberToObject(root, "pid", (double)getpid());
    cJSON_AddNumberToObject(root, "updated", (double)time(NULL));
    bool any_conn = is_any_host_connected();
    cJSON_AddStringToObject(root, "state", any_conn ? "listening" : (g_host_pairing ? "pairing" : "waiting_host"));
    host_conn_t *ah = (g_active_host_idx >= 0 && g_active_host_idx < MAX_HOST_CONNS) ? &g_hosts[g_active_host_idx] : NULL;
    /* hub_daemon and bt_reconnect.sh read "listening" plus a matching "target" as "this host is
     * connected", so name the chosen host only while it really is */
    const char *target = "";
    if (ah && ah->connected && ah->hid_cid) {
        target = bd_addr_to_str(ah->addr);
    } else if (!ah && any_conn) {
        target = bd_addr_to_str(g_host_addr);
    }
    cJSON_AddStringToObject(root, "target", target);
    cJSON_AddNumberToObject(root, "sent", (double)g_keys_sent);
    cJSON_AddNumberToObject(root, "skipped", 0);
    cJSON_AddStringToObject(root, "error", "");

    char *out = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!out) return;

    char tmp[128];
    bt_path_ext(tmp, sizeof(tmp), BTHID_STATUS_FILE, ".new");
    FILE *f = fopen(tmp, "w");
    if (f) {
        fputs(out, f);
        fputc('\n', f);
        fclose(f);
        rename(tmp, BTHID_STATUS_FILE);
    }
    free(out);
}

void update_status(const char *state_str) {
    /* The values; the layout is bt_status_write() (bt_status_json.c), which the tests run too */
    bt_status_view_t v;
    memset(&v, 0, sizeof(v));
    v.pid = (int)getpid();
    char roles[64];
    if (bt_instance_multi()) {
        v.instance = bt_instance_id();
        v.hci = bt_instance_hci();
        bt_instance_roles(roles, sizeof(roles));
        v.roles = roles;
        v.manufacturer = -1;
        if (g_hci_inited && hci_get_state() == HCI_STATE_WORKING) {
            bd_addr_t la;
            gap_local_bd_addr(la);
            snprintf(v.local_addr, sizeof(v.local_addr), "%s", bd_addr_to_str(la));
            v.manufacturer = (int)hci_get_manufacturer();
        }
    }
    v.state = state_str;
    snprintf(v.target, sizeof(v.target), "%s", bd_addr_to_str(remote_device.addr));
    v.last_button = g_last_btn;
    v.last_seen = (long)g_last_seen;
    v.remote_connected = (connection_handle != HCI_CON_HANDLE_INVALID);
    snprintf(v.remote_addr, sizeof(v.remote_addr), "%s", bd_addr_to_str(remote_device.addr));
    uint16_t active_cid = get_target_host_hid_cid();
    host_conn_t *ah = (g_active_host_idx >= 0 && g_active_host_idx < MAX_HOST_CONNS) ? &g_hosts[g_active_host_idx] : NULL;
    v.host_connected = (active_cid != 0);
    snprintf(v.host_addr, sizeof(v.host_addr), "%s",
             ah ? bd_addr_to_str(ah->addr) : (g_host_connected ? bd_addr_to_str(g_host_addr) : ""));
    v.host_name = (ah && ah->name[0]) ? ah->name : g_host_name;
    v.host_pairing = g_host_pairing;
    v.pin_state = pin_state_name(pin_state());
    v.pin_name = "";
    v.pin_reason = pin_reason_name(pin_state_reason());
    snprintf(v.classic_input_addr, sizeof(v.classic_input_addr), "%s", bt_classic_input_addr_str());
    v.classic_input_connected = bt_classic_input_connected();
    v.classic_input_pairing = bt_classic_input_pairing();
    if (pin_state() != PIN_STATE_NONE) {
        const uint8_t *pa = pin_state_addr();
        snprintf(v.pin_addr, sizeof(v.pin_addr), "%s", bd_addr_to_str(pa));
        for (int i = 0; i < MAX_HOST_CONNS; i++) {
            if (memcmp(g_hosts[i].addr, pa, 6) == 0 && !is_placeholder_host_name(g_hosts[i].name)) v.pin_name = g_hosts[i].name;
        }
    }
    for (int i = 0; i < MAX_HOST_CONNS && v.nhosts < BT_STATUS_MAX_HOSTS; i++) {
        if (is_null_bd_addr(g_hosts[i].addr)) continue;
        bt_status_host_t *h = &v.hosts[v.nhosts++];
        /* paired = BTstack has a link key for it; hosts known only from devices.json
         * (e.g. after a reset, or migrated from the stock config) have none */
        link_key_t lk;
        link_key_type_t lkt;
        bd_addr_t ha;
        memcpy(ha, g_hosts[i].addr, 6);
        snprintf(h->addr, sizeof(h->addr), "%s", bd_addr_to_str(g_hosts[i].addr));
        h->name = g_hosts[i].name;
        h->connected = g_hosts[i].connected;
        /* a PS3 host never has one: it is paired once it registered the BD Remote */
        h->paired = gap_get_link_key_for_bd_addr(ha, lk, &lkt) || g_hosts[i].profile == BT_PROFILE_PS3;
        h->cid = g_hosts[i].hid_cid;
        h->profile = bt_profile_name(g_hosts[i].profile);
        h->pages = g_hosts[i].profile == BT_PROFILE_PS3 ? 0 : host_pages_effective(&g_hosts[i]);
        h->paired_pages = g_hosts[i].paired_pages ? g_hosts[i].paired_pages : BT_PAGES_ALL;
        h->link_end = g_hosts[i].link_end; /* NONE since the link came up */
        h->link_ms = (unsigned long long)g_hosts[i].link_ms;
    }
    /* The links, also as events to hub_daemon (bt_reply.h), at the moments the file changes: its
     * device state sees the same thing from either */
    bt_reply_link_t links[BT_STATUS_MAX_HOSTS];
    for (int i = 0; i < v.nhosts; i++) {
        snprintf(links[i].addr, sizeof(links[i].addr), "%s", v.hosts[i].addr);
        links[i].connected = v.hosts[i].connected;
        links[i].end = v.hosts[i].link_end;
        links[i].ms = v.hosts[i].link_ms;
    }
    bt_reply_links(links, v.nhosts);
    /* Written whole, then renamed over the old one: a reader (GET /api/bt-status) that came
     * between the truncation and the write saw an empty file and answered "no hosts" */
    char tmp[128];
    bt_path_ext(tmp, sizeof(tmp), STATUS_FILE, ".new");
    FILE *f = fopen(tmp, "w");
    if (f) {
        bt_status_write(f, &v);
        if (fclose(f) == 0) rename(tmp, STATUS_FILE);
        else unlink(tmp);
    }
    update_bthid_status();
}

/* The remote's address in bt_remote_map.json (hub_daemon's), where a remote is pinned after a
 * restore: "remote": {"bdaddr": ...}, or "bdaddr" at the top. Asked at every advertising report,
 * so the map, up to 256 KB with its keys, is read again only when it changed. */
static int get_map_target(bd_addr_t addr) {
    static bti_file_sig_t sig;
    static bd_addr_t pinned;
    if (bti_file_changed(MAP_FILE, &sig)) {
        memset(pinned, 0, sizeof(pinned));
        cJSON *mj = bti_read_json(MAP_FILE, REMOTE_MAP_FILE_MAX);
        cJSON *rem = mj ? cJSON_GetObjectItemCaseSensitive(mj, "remote") : NULL;
        cJSON *ja = rem ? cJSON_GetObjectItemCaseSensitive(rem, "bdaddr") : NULL;
        if (!ja && mj) ja = cJSON_GetObjectItemCaseSensitive(mj, "bdaddr");
        if (cJSON_IsString(ja)) parse_bd_addr(ja->valuestring, pinned);
        cJSON_Delete(mj);
    }
    if (is_null_bd_addr(pinned)) return 0;
    memcpy(addr, pinned, sizeof(pinned));
    return 1;
}

int get_pinned_target(bd_addr_t addr) {
    /* another adapter's hub_btstack has the BLE remote (bt_instance.h) */
    if (!bt_instance_owns_ble_remote()) return 0;
    FILE *f = fopen(TARGET_FILE, "r");
    if (!f) return get_map_target(addr);
    char buf[64];
    size_t rn = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[rn] = 0;
    return parse_bd_addr(buf, addr);
}

int get_pinned_host_target(bd_addr_t addr) {
    const char *files[] = {HOST_TARGET_FILE, DEVICES_FILE, NULL};
    for (int fi = 0; files[fi]; fi++) {
        FILE *f = fopen(files[fi], "r");
        if (!f) continue;
        char buf[4096];
        size_t rn = fread(buf, 1, sizeof(buf) - 1, f);
        fclose(f);
        buf[rn] = 0;
        /* stop where a whole address no longer fits: the tests below read up to p[14], which
         * near the end went past the data and past the buffer */
        for (char *p = buf; p + 17 <= buf + rn; p++) {
            if (isxdigit((unsigned char)*p) && p[2] == ':' && p[5] == ':' && p[8] == ':' && p[11] == ':' && p[14] == ':') {
                char mac[18];
                strncpy(mac, p, 17);
                mac[17] = 0;
                /* devices.json lists every adapter's hosts; the default host file is this
                 * instance's own */
                if (parse_bd_addr(mac, addr) && !is_null_bd_addr(addr) &&
                    (fi == 0 || bt_instance_owns_host_addr(addr))) return 1;
            }
        }
    }
    return 0;
}

/* Name of the device with this id in config/devices.json; out is "" when not found */
static void device_name_for_id(const char *dev_id, char *out, size_t out_len) {
    if (!out || out_len == 0) return;
    out[0] = '\0';
    if (!dev_id) return;
    FILE *f = fopen("/data/harmony/config/devices.json", "r");
    if (!f) return;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *buf = (sz > 0 && sz < 1000000) ? (char *)malloc((size_t)sz + 1) : NULL;
    if (buf) {
        size_t r = fread(buf, 1, (size_t)sz, f);
        buf[r] = 0;
        cJSON *root = cJSON_Parse(buf);
        free(buf);
        cJSON *devs = root ? cJSON_GetObjectItemCaseSensitive(root, "devices") : NULL;
        cJSON *item = NULL;
        if (devs && cJSON_IsArray(devs)) {
            cJSON_ArrayForEach(item, devs) {
                cJSON *jid = cJSON_GetObjectItemCaseSensitive(item, "id");
                char id_str[32] = {0};
                if (jid && cJSON_IsNumber(jid)) snprintf(id_str, sizeof(id_str), "%ld", (long)jid->valuedouble);
                else if (jid && cJSON_IsString(jid)) strncpy(id_str, jid->valuestring, sizeof(id_str) - 1);
                cJSON *jn = cJSON_GetObjectItemCaseSensitive(item, "name");
                if (strcmp(id_str, dev_id) == 0 && jn && cJSON_IsString(jn) && jn->valuestring[0]) {
                    strncpy(out, jn->valuestring, out_len - 1);
                    out[out_len - 1] = '\0';
                    break;
                }
            }
        }
        cJSON_Delete(root);
    }
    fclose(f);
}

/* ---- Device links handed to hub_daemon ----
 * hub_daemon owns devices.json and keeps it cached: a file written behind its back (the fallback
 * this replaces) was not seen by its command sending and was undone by the next device edit.
 * A link is sent with POST /api/bt-link-device on loopback (trusted). The exchange runs on the
 * run loop (non-blocking socket, a data source and a timeout timer): keys keep flowing while it
 * waits. A link hub_daemon did not answer is kept and sent again after a pause that doubles from
 * 1 s up to 60 s, until it answers. A link it refused (no such device) is dropped. */
#define LINK_PENDING_MAX 8
#define LINK_RETRY_FIRST_MS 1000
#define LINK_RETRY_MAX_MS 60000
#define LINK_EXCHANGE_TIMEOUT_MS 3000

typedef struct {
    char dev_id[64];
    char addr[18];
    uint8_t ok_false; /* 200 {"ok":false} answers so far (an older hub_daemon: no such device) */
} link_job_t;

/* An older hub_daemon answers 200 {"ok":false} for an unknown device (and for nothing else that
 * could pass later, except a missing device id): after this many such answers the link is dropped */
#define LINK_OK_FALSE_MAX 3

typedef enum { LINK_OK = 0, LINK_REFUSED, LINK_NO_ANSWER, LINK_OK_FALSE } link_result_t;
typedef enum { LINK_IDLE = 0, LINK_CONNECTING, LINK_READING } link_phase_t;

static link_job_t s_links[LINK_PENDING_MAX];
static int s_links_n;
static uint32_t s_link_retry_ms = LINK_RETRY_FIRST_MS;
static unsigned s_link_failures; /* tries in a row hub_daemon did not answer */
static btstack_timer_source_t s_link_retry_timer;
static bool s_link_pause; /* the retry timer is running */
static btstack_timer_source_t s_link_timeout_timer;
static btstack_data_source_t s_link_ds;
static int s_link_fd = -1;
static link_phase_t s_link_phase = LINK_IDLE;
static char s_link_req[512];
static size_t s_link_req_len, s_link_req_sent;
static char s_link_resp[512];
static size_t s_link_resp_len;
/* the link being sent was replaced by a newer one: send it again after this answer */
static bool s_link_resend;

static void link_try_next(void);
static void link_retry_handler(btstack_timer_source_t *ts);

static void link_pop_front(void) {
    if (s_links_n <= 0) return;
    memmove(&s_links[0], &s_links[1], sizeof(s_links[0]) * (size_t)(s_links_n - 1));
    s_links_n--;
}

/* 200 with {"ok":true} links it. 404 (no such device), 400 and 413 (devices.json would be too
 * large: sending it again only copies the whole file each time) refuse it.
 * Anything else is no answer and is sent again: nothing, a cut answer, a 200 without its body,
 * 5xx (hub_daemon could not save it). A 200 {"ok":false} (older hub_daemon) is sent again up to
 * LINK_OK_FALSE_MAX times. */
static link_result_t link_parse_answer(const char *resp, size_t len) {
    int code = 0;
    if (len < 12 || strncmp(resp, "HTTP/1.", 7) != 0 || sscanf(resp + 8, " %3d", &code) != 1) return LINK_NO_ANSWER;
    if (code == 404 || code == 400 || code == 413) return LINK_REFUSED;
    if (code != 200) return LINK_NO_ANSWER;
    const char *body = strstr(resp, "\r\n\r\n");
    if (!body) return LINK_NO_ANSWER;
    cJSON *j = cJSON_Parse(body + 4);
    const cJSON *ok = cJSON_GetObjectItemCaseSensitive(j, "ok");
    link_result_t r = cJSON_IsTrue(ok) ? LINK_OK : cJSON_IsFalse(ok) ? LINK_OK_FALSE : LINK_NO_ANSWER;
    cJSON_Delete(j);
    return r;
}

static void link_exchange_end(link_result_t r) {
    if (s_link_fd >= 0) {
        btstack_run_loop_remove_data_source(&s_link_ds);
        close(s_link_fd);
        s_link_fd = -1;
    }
    btstack_run_loop_remove_timer(&s_link_timeout_timer);
    s_link_phase = LINK_IDLE;
    if (s_links_n <= 0) return;
    char msg[192];
    if (s_link_resend) {
        /* the answer is for the old address: the newer one goes now, whatever the answer was */
        s_link_resend = false;
        s_link_retry_ms = LINK_RETRY_FIRST_MS;
        link_try_next();
        return;
    }
    if (r == LINK_OK_FALSE) {
        if (++s_links[0].ok_false >= LINK_OK_FALSE_MAX) {
            snprintf(msg, sizeof(msg), "hub_daemon answered {\"ok\":false} %d times for the link of device %s: dropped",
                     LINK_OK_FALSE_MAX, s_links[0].dev_id);
            log_msg(msg);
            link_pop_front();
            s_link_failures = 0;
            s_link_retry_ms = LINK_RETRY_FIRST_MS;
            link_try_next();
            return;
        }
        r = LINK_NO_ANSWER;
    }
    if (r == LINK_OK || r == LINK_REFUSED) {
        if (r == LINK_OK) {
            snprintf(msg, sizeof(msg), "Device %s linked to host %s by hub_daemon%s", s_links[0].dev_id, s_links[0].addr,
                     s_link_failures ? " (after waiting for it)" : "");
        } else {
            snprintf(msg, sizeof(msg), "hub_daemon refused the link of device %s to host %s (no such device, or devices.json full): not kept", s_links[0].dev_id, s_links[0].addr);
        }
        log_msg(msg);
        link_pop_front();
        s_link_failures = 0;
        s_link_retry_ms = LINK_RETRY_FIRST_MS;
        link_try_next();
        return;
    }
    s_link_failures++;
    /* the first miss, then once the pause is at its longest (about once a minute) */
    if (s_link_failures == 1 || s_link_retry_ms >= LINK_RETRY_MAX_MS) {
        snprintf(msg, sizeof(msg), "hub_daemon did not answer the link of device %s to host %s: trying again in %u s",
                 s_links[0].dev_id, s_links[0].addr, (unsigned)(s_link_retry_ms / 1000));
        log_msg(msg);
    }
    btstack_run_loop_remove_timer(&s_link_retry_timer);
    btstack_run_loop_set_timer_handler(&s_link_retry_timer, link_retry_handler);
    btstack_run_loop_set_timer(&s_link_retry_timer, s_link_retry_ms);
    btstack_run_loop_add_timer(&s_link_retry_timer);
    s_link_pause = true;
    s_link_retry_ms = s_link_retry_ms * 2 > LINK_RETRY_MAX_MS ? LINK_RETRY_MAX_MS : s_link_retry_ms * 2;
}

static void link_timeout_handler(btstack_timer_source_t *ts) {
    UNUSED(ts);
    link_exchange_end(LINK_NO_ANSWER);
}

static void link_retry_handler(btstack_timer_source_t *ts) {
    UNUSED(ts);
    s_link_pause = false;
    link_try_next();
}

static void link_ds_process(btstack_data_source_t *ds, btstack_data_source_callback_type_t type) {
    UNUSED(ds);
    if (s_link_phase == LINK_CONNECTING && (type & DATA_SOURCE_CALLBACK_WRITE)) {
        int err = 0;
        socklen_t elen = sizeof(err);
        if (getsockopt(s_link_fd, SOL_SOCKET, SO_ERROR, &err, &elen) != 0 || err != 0) {
            link_exchange_end(LINK_NO_ANSWER);
            return;
        }
        while (s_link_req_sent < s_link_req_len) {
            ssize_t n = send(s_link_fd, s_link_req + s_link_req_sent, s_link_req_len - s_link_req_sent, MSG_NOSIGNAL);
            if (n > 0) {
                s_link_req_sent += (size_t)n;
            } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) {
                return; /* the rest on the next write callback */
            } else {
                link_exchange_end(LINK_NO_ANSWER);
                return;
            }
        }
        btstack_run_loop_disable_data_source_callbacks(&s_link_ds, DATA_SOURCE_CALLBACK_WRITE);
        btstack_run_loop_enable_data_source_callbacks(&s_link_ds, DATA_SOURCE_CALLBACK_READ);
        s_link_phase = LINK_READING;
        return;
    }
    if (s_link_phase == LINK_READING && (type & DATA_SOURCE_CALLBACK_READ)) {
        for (;;) {
            if (s_link_resp_len >= sizeof(s_link_resp) - 1) break; /* enough to judge */
            ssize_t n = recv(s_link_fd, s_link_resp + s_link_resp_len, sizeof(s_link_resp) - 1 - s_link_resp_len, 0);
            if (n > 0) {
                s_link_resp_len += (size_t)n;
                s_link_resp[s_link_resp_len] = '\0';
                continue;
            }
            if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) return; /* more later */
            break; /* the end of the answer (Connection: close), or an error */
        }
        s_link_resp[s_link_resp_len] = '\0';
        link_exchange_end(link_parse_answer(s_link_resp, s_link_resp_len));
    }
}

/* Send the oldest waiting link, unless an exchange or a pause is running */
static void link_try_next(void) {
    if (s_link_phase != LINK_IDLE || s_links_n <= 0) return;
    btstack_run_loop_remove_timer(&s_link_retry_timer);
    s_link_pause = false;
    cJSON *b = cJSON_CreateObject();
    cJSON_AddStringToObject(b, "deviceId", s_links[0].dev_id);
    cJSON_AddStringToObject(b, "bdaddr", s_links[0].addr);
    char *body = cJSON_PrintUnformatted(b);
    cJSON_Delete(b);
    int rlen = body ? snprintf(s_link_req, sizeof(s_link_req),
                               "POST /api/bt-link-device HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Type: application/json\r\n"
                               "Content-Length: %u\r\nConnection: close\r\n\r\n%s", (unsigned)strlen(body), body) : -1;
    free(body);
    if (rlen <= 0 || rlen >= (int)sizeof(s_link_req)) {
        link_exchange_end(LINK_REFUSED); /* cannot be sent: drop it */
        return;
    }
    s_link_req_len = (size_t)rlen;
    s_link_req_sent = 0;
    s_link_resp_len = 0;
    s_link_resp[0] = '\0';

    s_link_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (s_link_fd < 0) {
        link_exchange_end(LINK_NO_ANSWER);
        return;
    }
    int fl = fcntl(s_link_fd, F_GETFL, 0);
    fcntl(s_link_fd, F_SETFL, (fl < 0 ? 0 : fl) | O_NONBLOCK);
    fcntl(s_link_fd, F_SETFD, FD_CLOEXEC);
    struct sockaddr_in sin;
    memset(&sin, 0, sizeof(sin));
    sin.sin_family = AF_INET;
    sin.sin_port = htons(DAEMON_PORT);
    sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(s_link_fd, (struct sockaddr *)&sin, sizeof(sin)) != 0 && errno != EINPROGRESS) {
        close(s_link_fd);
        s_link_fd = -1;
        link_exchange_end(LINK_NO_ANSWER); /* hub_daemon not listening (restarting) */
        return;
    }
    s_link_phase = LINK_CONNECTING;
    memset(&s_link_ds, 0, sizeof(s_link_ds));
    btstack_run_loop_set_data_source_fd(&s_link_ds, s_link_fd);
    btstack_run_loop_set_data_source_handler(&s_link_ds, link_ds_process);
    btstack_run_loop_enable_data_source_callbacks(&s_link_ds, DATA_SOURCE_CALLBACK_WRITE);
    btstack_run_loop_add_data_source(&s_link_ds);
    btstack_run_loop_set_timer_handler(&s_link_timeout_timer, link_timeout_handler);
    btstack_run_loop_remove_timer(&s_link_timeout_timer);
    btstack_run_loop_set_timer(&s_link_timeout_timer, LINK_EXCHANGE_TIMEOUT_MS);
    btstack_run_loop_add_timer(&s_link_timeout_timer);
}

/* Queue a link and send it as soon as nothing else is being sent. A newer link of the same device
 * replaces a waiting one. */
static void link_queue(const char *dev_id, const char *addr_str) {
    int i;
    for (i = 0; i < s_links_n; i++) {
        if (strcmp(s_links[i].dev_id, dev_id) == 0) break;
    }
    if (i == s_links_n) {
        if (s_links_n == LINK_PENDING_MAX) {
            char msg[128];
            snprintf(msg, sizeof(msg), "Too many device links waiting: link of device %s dropped", s_links[s_links_n - 1].dev_id);
            log_msg(msg);
            i = s_links_n - 1; /* the front may be in flight: replace the newest */
        } else {
            s_links_n++;
        }
    }
    if (i == 0 && s_link_phase != LINK_IDLE && strcmp(s_links[0].addr, addr_str) != 0) {
        /* That link is being sent with the old address. Its request may have reached hub_daemon
         * already: let it finish (answer or 3 s timeout), then send the new one, so that the old
         * one is not applied after it. The same address again needs nothing more. */
        s_link_resend = true;
    }
    snprintf(s_links[i].dev_id, sizeof(s_links[i].dev_id), "%s", dev_id);
    snprintf(s_links[i].addr, sizeof(s_links[i].addr), "%s", addr_str);
    s_links[i].ok_false = 0;
    /* a new link does not wait for the pause of an older one */
    s_link_retry_ms = LINK_RETRY_FIRST_MS;
    link_try_next();
}

/* Drop waiting links to this host (it was forgotten); one being sent is abandoned. The pause and
 * the count of tries without an answer belong to the front link: when it goes, they go with it and
 * the next link is sent at once (hub_daemon just sent the forget command, so it answers). */
static void link_drop_host(const bd_addr_t addr) {
    int w = 0;
    bool front_gone = false;
    for (int r = 0; r < s_links_n; r++) {
        bd_addr_t a;
        if (parse_bd_addr(s_links[r].addr, a) && memcmp(a, addr, 6) == 0) {
            if (r == 0) front_gone = true;
            if (r == 0 && s_link_phase != LINK_IDLE) {
                s_link_resend = false;
                if (s_link_fd >= 0) {
                    btstack_run_loop_remove_data_source(&s_link_ds);
                    close(s_link_fd);
                    s_link_fd = -1;
                }
                btstack_run_loop_remove_timer(&s_link_timeout_timer);
                s_link_phase = LINK_IDLE;
            }
            continue;
        }
        if (w != r) s_links[w] = s_links[r];
        w++;
    }
    s_links_n = w;
    if (s_links_n == 0 || front_gone) {
        btstack_run_loop_remove_timer(&s_link_retry_timer);
        s_link_pause = false;
        s_link_failures = 0;
        s_link_retry_ms = LINK_RETRY_FIRST_MS;
    }
    if (s_links_n > 0 && s_link_phase == LINK_IDLE && !s_link_pause) link_try_next();
}

void link_bt_device_to_addr(const char *dev_id, const char *addr_str) {
    if (!dev_id || !dev_id[0] || !addr_str || !addr_str[0]) return;
    char msg[128];
    snprintf(msg, sizeof(msg), "Linking device %s to Bluetooth address %s", dev_id, addr_str);
    log_msg(msg);
    char dev_name[64];
    device_name_for_id(dev_id, dev_name, sizeof(dev_name));

    /* config/devices.json is the only device-to-host mapping; bt-devices.json, which used to
     * hold a second copy, is no longer written (hub_daemon folds old copies in, bt_migrate.c).
     * Only hub_daemon writes it: the link waits here until hub_daemon has taken it. */
    link_queue(dev_id, addr_str);

    /* Show the linked device's name for the host right away; until hub_btstack restarted, a
     * host paired from the web UI was listed as "Host <bdaddr>" */
    bd_addr_t ba;
    if (dev_name[0] && parse_bd_addr(addr_str, ba)) {
        host_conn_t *h = register_host_target(ba, NULL);
        if (h) {
            strncpy(h->name, dev_name, sizeof(h->name) - 1);
            h->name[sizeof(h->name) - 1] = '\0';
        }
        update_status(app_state == APP_READY ? "ready" : "standby");
    }
}

/* An outgoing HID connection failed (also when it is cancelled: closing a channel that still waits
 * for its link reports "open failed" at once, inside hid_device_disconnect()). The reconnect loop is
 * restarted only for a host still in the table: a host that was just forgotten must stay gone. */
void host_open_failed(const bd_addr_t conn_addr_in, uint16_t cid, uint8_t status) {
    bd_addr_t conn_addr;
    memcpy(conn_addr, conn_addr_in, 6);
    g_host_connecting = false;
    char msg[128];
    snprintf(msg, sizeof(msg), "Classic HID Host connection to %s failed (0x%02x)", bd_addr_to_str(conn_addr), status);
    log_msg(msg);
    bool known = false;
    for (int i = 0; i < MAX_HOST_CONNS; i++) {
        bool same = memcmp(g_hosts[i].addr, conn_addr, 6) == 0;
        if (same && !is_null_bd_addr(conn_addr)) {
            known = true;
            host_link_open_failed(&g_hosts[i], status);
        }
        if (same || g_hosts[i].hid_cid == cid) {
            g_hosts[i].connected = false;
            g_hosts[i].hid_cid = 0;
            if (g_hosts[i].acl_handle != HCI_CON_HANDLE_INVALID) {
                gap_disconnect(g_hosts[i].acl_handle);
                g_hosts[i].acl_handle = HCI_CON_HANDLE_INVALID;
            }
        }
    }
    g_host_connected = is_any_host_connected();
    g_host_hid_cid = get_target_host_hid_cid();
    update_status(app_state == APP_READY ? "ready" : "standby");
    update_bthid_status();
    char cur_act[64] = "-1";
    read_current_activity(cur_act, sizeof(cur_act));
    if (!g_host_pairing && cur_act[0] && strcmp(cur_act, "-1") != 0 && strcasecmp(cur_act, "poweroff") != 0) {
        if (known && !g_host_reconnect_active && !host_manual_disconnect(conn_addr) && !host_try_over(conn_addr)) {
            start_host_reconnect(conn_addr, MAX_HOST_RECONNECT_ATTEMPTS);
        }
    } else {
        log_msg("Host disconnected while Activity is PowerOff, suppressing reconnect");
    }
}

/* Attempts of a host that waits for its next turn (host_reconnect_swap()), by its slot in g_hosts */
static int s_host_tries[MAX_HOST_CONNS];

static void host_tries_set(const uint8_t addr[6], int tries) {
    for (int i = 0; i < MAX_HOST_CONNS; i++) {
        if (memcmp(g_hosts[i].addr, addr, 6) == 0) s_host_tries[i] = tries;
    }
}

static int host_tries(const uint8_t addr[6]) {
    for (int i = 0; i < MAX_HOST_CONNS; i++) {
        if (memcmp(g_hosts[i].addr, addr, 6) == 0) return s_host_tries[i];
    }
    return 0;
}

/* Queues a host with the attempts it already had; one that waits already keeps its place */
static bool host_waits(const uint8_t addr[6], int tries) {
    bool queued = rq_push(addr);
    /* asked for again while it waits: its attempts start anew, as its seconds do (host_try_renew) */
    if (queued || tries == 0) host_tries_set(addr, tries);
    return queued;
}

/* host_forget <addr>: remove a classic host for good. Its link key goes (so it cannot reconnect
 * outside pairing mode: a new pairing request is refused), its link is closed, it leaves the host
 * table and every reconnect list, and no kept key or waiting device link goes to it. hub_daemon
 * clears the devices linked to it and the default host file before it sends the command. */
void forget_classic_host(const bd_addr_t addr_in) {
    bd_addr_t addr;
    if (is_null_bd_addr(addr_in)) return;
    memcpy(addr, addr_in, 6);
    char msg[128];
    snprintf(msg, sizeof(msg), "Forgetting Bluetooth host %s", bd_addr_to_str(addr));
    log_msg(msg);

    /* no more reconnects to it: its loop stops (another host's loop goes on), it leaves the queue
     * and the hosts to restore after a restart */
    rq_remove(addr);
    if (g_host_reconnect_active && memcmp(g_host_reconnect_target, addr, 6) == 0) {
        stop_host_reconnect();
    }
    int w = 0;
    for (int r = 0; r < s_hosts_before_n; r++) {
        if (memcmp(s_hosts_before[r], addr, 6) == 0) continue;
        if (w != r) memcpy(s_hosts_before[w], s_hosts_before[r], 6);
        w++;
    }
    s_hosts_before_n = w;
    wake_key_drop(addr);
    link_drop_host(addr);
    if (g_pairing_new_key_valid && memcmp(g_pairing_new_key_addr, addr, 6) == 0) g_pairing_new_key_valid = false;
    pin_forget(addr);

    /* The entry goes first, the channels are closed after: closing a connection that is still being
     * set up reports a failed open at once, and that must not find the host and reconnect it. */
    uint16_t cids[MAX_HOST_CONNS];
    hci_con_handle_t handles[MAX_HOST_CONNS];
    int n = 0;
    for (int i = 0; i < MAX_HOST_CONNS; i++) {
        if (memcmp(g_hosts[i].addr, addr, 6) != 0) continue;
        cids[n] = g_hosts[i].hid_cid;
        handles[n] = g_hosts[i].acl_handle;
        n++;
        memset(&g_hosts[i], 0, sizeof(g_hosts[i]));
        s_host_tries[i] = 0;
        g_hosts[i].acl_handle = HCI_CON_HANDLE_INVALID;
        /* the next key brings its own TARGET; until then nothing goes to another host */
        if (g_active_host_idx == i) g_active_host_idx = BT_HOST_IDX_NONE;
    }
    gap_drop_link_key_for_bd_addr(addr);
    host_profile_save(addr, BT_PROFILE_KEYBOARD);
    for (int k = 0; k < n; k++) {
        /* close the HID channels, then the link itself: an open link stays authenticated without
         * the key and the host could open the channels again on it */
        if (cids[k]) hid_device_disconnect(cids[k]);
        if (handles[k] != HCI_CON_HANDLE_INVALID) gap_disconnect(handles[k]);
    }
    if (memcmp(g_host_addr, addr, 6) == 0) {
        /* the "last paired host" record: it was tried when no other host was known */
        memset(g_host_addr, 0, sizeof(g_host_addr));
        if (tlv_impl) tlv_impl->delete_tag(&tlv_context, TLV_TAG_HIDR);
    }
    /* hub_daemon removed the default host file already; a connection that opened in between may
     * have written it again (it is written when missing) */
    bd_addr_t def;
    FILE *hf = fopen(HOST_TARGET_FILE, "r");
    if (hf) {
        char line[64] = "";
        bool names_it = false;
        while (fgets(line, sizeof(line), hf)) {
            const char *v = strncmp(line, "bdaddr=", 7) == 0 ? line + 7 : line;
            char a17[18];
            snprintf(a17, sizeof(a17), "%s", v);
            if (parse_bd_addr(a17, def) && memcmp(def, addr, 6) == 0) names_it = true;
        }
        fclose(hf);
        if (names_it) unlink(HOST_TARGET_FILE);
    }
    g_host_connected = is_any_host_connected();
    g_host_hid_cid = get_target_host_hid_cid();
    host_reconnect_next();
    update_status(app_state == APP_READY ? "ready" : "standby");
    update_bthid_status();
}

static cJSON *load_json_file(const char *path, long max_size) {
    FILE *f = fopen(path, "r");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    cJSON *root = NULL;
    if (sz > 0 && sz < max_size) {
        char *buf = (char *)malloc(sz + 1);
        if (buf) {
            size_t r = fread(buf, 1, sz, f);
            buf[r] = 0;
            root = cJSON_Parse(buf);
            free(buf);
        }
    }
    fclose(f);
    return root;
}

/* The host of an activity: the first of its devices (config/activities.json deviceIds) that is a
 * Bluetooth device with an address in config/devices.json. With two hosts paired, the pinned host
 * (the last one paired) is not necessarily the one the running activity uses. */
/* An "id" as text: string ids as they are, numeric ids (older or hand-written files) printed */
static bool json_id_str(const cJSON *j, char *out, size_t out_len) {
    if (!j || !out || out_len == 0) return false;
    if (cJSON_IsString(j) && j->valuestring && j->valuestring[0]) {
        snprintf(out, out_len, "%s", j->valuestring);
        return true;
    }
    if (cJSON_IsNumber(j)) {
        snprintf(out, out_len, "%ld", (long)j->valuedouble);
        return true;
    }
    return false;
}

static bool activity_find_host(const char *act_id, const char *device_id, const uint8_t *host, bool by_itself,
                               bd_addr_t out);

bool get_activity_host_target(const char *act_id, bd_addr_t out) {
    return activity_find_host(act_id, NULL, NULL, false, out);
}

bool activity_device_host(const char *act_id, const char *device_id, bd_addr_t out) {
    return activity_find_host(act_id, device_id, NULL, false, out);
}

/* Whether a Bluetooth device of the activity is on this host and may reconnect by itself */
static bool activity_reconnects_host(const char *act_id, const bd_addr_t host) {
    bd_addr_t found;
    return activity_find_host(act_id, NULL, host, true, found);
}

#ifndef ACTIVITIES_FILE
#define ACTIVITIES_FILE "/data/harmony/config/activities.json"
#endif

/* "Reconnect by itself" (btAutoReconnect, on when not set), as hw_action.c reads it */
static bool device_auto_reconnect(const cJSON *dev) {
    const cJSON *j = cJSON_GetObjectItemCaseSensitive(dev, "btAutoReconnect");
    if (cJSON_IsNumber(j)) return j->valuedouble != 0;
    if (cJSON_IsString(j) && j->valuestring) return atoi(j->valuestring) != 0;
    return !cJSON_IsFalse(j);
}

/* The host of the activity's first Bluetooth device; only device_id's, or only host, when given.
 * by_itself: only of a device that may reconnect by itself */
static bool activity_find_host(const char *act_id, const char *device_id, const uint8_t *host, bool by_itself,
                               bd_addr_t out) {
    if (!act_id || !act_id[0]) return false;
    bool found = false;
    cJSON *acts = load_json_file(ACTIVITIES_FILE, 1000000);
    cJSON *devs = load_json_file(DEVICES_FILE, 1000000);
    cJSON *alist = acts ? cJSON_GetObjectItemCaseSensitive(acts, "activities") : NULL;
    cJSON *dlist = devs ? cJSON_GetObjectItemCaseSensitive(devs, "devices") : NULL;
    cJSON *act = NULL;
    if (alist && dlist && cJSON_IsArray(alist) && cJSON_IsArray(dlist)) {
        cJSON_ArrayForEach(act, alist) {
            char aid[64];
            if (!json_id_str(cJSON_GetObjectItemCaseSensitive(act, "id"), aid, sizeof(aid)) || strcmp(aid, act_id) != 0) continue;
            cJSON *ids = cJSON_GetObjectItemCaseSensitive(act, "deviceIds");
            cJSON *did = NULL;
            if (ids && cJSON_IsArray(ids)) {
                cJSON_ArrayForEach(did, ids) {
                    char want[64];
                    if (!json_id_str(did, want, sizeof(want))) continue;
                    if (device_id && strcmp(want, device_id)) continue;
                    cJSON *dev = NULL;
                    cJSON_ArrayForEach(dev, dlist) {
                        char have[64];
                        if (!json_id_str(cJSON_GetObjectItemCaseSensitive(dev, "id"), have, sizeof(have)) || strcmp(have, want) != 0) continue;
                        /* ids are unique: this is the device, BT or not */
                        cJSON *jtype = cJSON_GetObjectItemCaseSensitive(dev, "type");
                        cJSON *jaddr = cJSON_GetObjectItemCaseSensitive(dev, "bdaddr");
                        int dev_bt = (jtype && cJSON_IsString(jtype) && strcasecmp(jtype->valuestring, "BT") == 0) ||
                                     (device_is_combined(dev) && (device_transports(dev, NULL) & DEV_TR_BT));
                        if (dev_bt && bt_instance_owns_device(dev) &&
                            jaddr && cJSON_IsString(jaddr) && parse_bd_addr(jaddr->valuestring, out) && !is_null_bd_addr(out) &&
                            (!host || memcmp(out, host, 6) == 0) && (!by_itself || device_auto_reconnect(dev))) {
                            found = true;
                        }
                        break;
                    }
                    if (found) break;
                }
            }
            break;
        }
    }
    if (acts) cJSON_Delete(acts);
    if (devs) cJSON_Delete(devs);
    return found;
}

/* The running activity's id into act; false when none runs, or in pairing mode: the reconnecting
 * host would end it (any HID open clears g_host_pairing) and take the pending device link.
 * pair_host_off reconnects. */
static bool auto_reconnect_allowed(char *act, size_t len) {
    read_current_activity(act, len);
    return !g_host_pairing && act[0] && strcmp(act, "-1") != 0 && strcasecmp(act, "poweroff") != 0;
}

void host_closed_reconnect(void) {
    char cur_act[64] = "-1";
    bd_addr_t tgt;
    if (!auto_reconnect_allowed(cur_act, sizeof(cur_act)) || !get_reconnect_target(tgt) || host_manual_disconnect(tgt)) return;
    /* a loop for another host gives way: the keys go to this one */
    if (is_host_connected(tgt) || (g_host_reconnect_active && memcmp(g_host_reconnect_target, tgt, 6) == 0)) return;
    char msg[128];
    snprintf(msg, sizeof(msg), "Host link closed during active activity (%s), auto-reconnecting to %s", cur_act, bd_addr_to_str(tgt));
    log_msg(msg);
    start_host_reconnect(tgt, MAX_HOST_RECONNECT_ATTEMPTS);
}

void host_link_lost(hci_con_handle_t handle, uint8_t reason) {
    if (handle == HCI_CON_HANDLE_INVALID || handle != s_closed_handle) return;
    s_closed_handle = HCI_CON_HANDLE_INVALID;
    host_conn_t *h = NULL;
    for (int i = 0; i < MAX_HOST_CONNS; i++) {
        if (memcmp(g_hosts[i].addr, s_closed_addr, 6) == 0) h = &g_hosts[i];
    }
    /* 0x08, supervision timeout. The HID channel closed with the link, in the same event: a host
     * that closed the channel itself some time before switched off, however its link ended. */
    if (!h || reason != 0x08 || link_now_ms() - h->link_ms > 1000) return;
    char cur_act[64] = "-1";
    if (!auto_reconnect_allowed(cur_act, sizeof(cur_act)) || is_host_connected(h->addr) || h->manual_disconnect) return;
    if (g_host_reconnect_active && memcmp(g_host_reconnect_target, h->addr, 6) == 0) return;
    if (!activity_reconnects_host(cur_act, h->addr)) return;
    char msg[128];
    snprintf(msg, sizeof(msg), "Host %s went away during active activity (%s), auto-reconnecting", bd_addr_to_str(h->addr), cur_act);
    log_msg(msg);
    if (g_host_reconnect_active) host_waits(h->addr, 0);
    else start_host_reconnect(h->addr, MAX_HOST_RECONNECT_ATTEMPTS);
}

void init_known_hosts(void) {
    /* btVendorId, btProductId and btName of each host (bt_identity.c): loaded now, and read again
     * when config_store saves a new devices.json */
    bt_identity_load(DEVICES_FILE);
    /* An empty default host file (cut by a power loss while it was written) would never be
     * rewritten: it is only written when missing or at a new pairing */
    struct stat hst;
    if (stat(HOST_TARGET_FILE, &hst) == 0 && hst.st_size == 0) unlink(HOST_TARGET_FILE);
    bd_addr_t def_target;
    /* Register the pinned host without a name: the devices below name it by address.
     * It used to get the first BT device's name in devices.json, whichever host that was. */
    if (get_pinned_host_target(def_target)) {
        register_host_target(def_target, NULL);
    }

    const char *dpath = "/data/harmony/config/devices.json";
    FILE *df = fopen(dpath, "r");
    if (df) {
        fseek(df, 0, SEEK_END);
        long sz = ftell(df);
        fseek(df, 0, SEEK_SET);
        if (sz > 0 && sz < 1000000) {
            char *buf = (char *)malloc(sz + 1);
            if (buf) {
                size_t r = fread(buf, 1, sz, df);
                buf[r] = 0;
                cJSON *root = cJSON_Parse(buf);
                free(buf);
                if (root) {
                    cJSON *devs = cJSON_GetObjectItemCaseSensitive(root, "devices");
                    if (devs && cJSON_IsArray(devs)) {
                        cJSON *item = NULL;
                        cJSON_ArrayForEach(item, devs) {
                            /* Host names come only from the device mapped to the host here */
                            cJSON *ja = cJSON_GetObjectItemCaseSensitive(item, "bdaddr");
                            if (!ja) ja = cJSON_GetObjectItemCaseSensitive(item, "btHost");
                            cJSON *jn = cJSON_GetObjectItemCaseSensitive(item, "name");
                            /* a host of another adapter's hub_btstack (bt_instance.h) */
                            if (!bt_instance_owns_device(item)) continue;
                            if (ja && cJSON_IsString(ja) && ja->valuestring[0]) {
                                bd_addr_t ba;
                                if (parse_bd_addr(ja->valuestring, ba)) {
                                    const char *nm = (jn && cJSON_IsString(jn)) ? jn->valuestring : NULL;
                                    register_host_target(ba, nm);
                                }
                            }
                        }
                    }
                    cJSON_Delete(root);
                }
            }
        }
        fclose(df);
    }
}

/* The host whose own records try_connect_host_addr serves. Only the end of that host's attempt
 * (bt_host_sdp_done) puts back the keyboard with every page: a failed open event of another
 * host, paged earlier (BTstack pages for 15.36 s, the next attempt may start after 5 s), or a
 * host that connects by itself, does not take the records from the host being tried. */
static bd_addr_t s_sdp_host;
static bool s_sdp_host_set;

static void serve_host_sdp(const bd_addr_t addr, uint8_t profile, uint8_t pages) {
    memcpy(s_sdp_host, addr, sizeof(bd_addr_t));
    s_sdp_host_set = true;
    bt_serve_sdp_for_host(addr, profile, pages);
}

void bt_host_sdp_done(const bd_addr_t addr) {
    if (!s_sdp_host_set || memcmp(s_sdp_host, addr, sizeof(bd_addr_t)) != 0) return;
    s_sdp_host_set = false;
    if (!g_host_pairing) bt_serve_sdp(BT_PROFILE_KEYBOARD, BT_PAGES_ALL);
}

/* Turns: a turn has at least this many attempts, about as long as the page of a host that is off
 * (15.36 s), and ends with that page: the radio pages one host at a time and refuses another one's
 * request at once (0x0c), so a host started earlier would lose its turn to such refusals. The
 * attempts a host had when its turn ended count on in its next one, with the page that begins it, so
 * it still gives up after as many. */
#define HOST_TURN_ATTEMPTS 3
static int s_turn_from;                 /* g_host_reconnect_attempts when this turn began */

void try_connect_host_addr(const bd_addr_t addr) {
    if (is_null_bd_addr(addr)) return;
    set_host_manual_disconnect(addr, false);
    for (int i = 0; i < MAX_HOST_CONNS; i++) {
        if (g_hosts[i].connected && g_hosts[i].hid_cid != 0 && memcmp(g_hosts[i].addr, addr, 6) == 0) {
            return;
        }
    }
    if (g_host_connecting && (time(NULL) - g_host_connecting_start) < 5) {
        /* Another attempt is running: this host waits for its turn (the loop's own target is
         * tried again by the loop). It used to be skipped and never tried. */
        if (!(g_host_reconnect_active && memcmp(g_host_reconnect_target, addr, 6) == 0) && host_waits(addr, 0)) {
            char qmsg[96];
            snprintf(qmsg, sizeof(qmsg), "Host %s waits: another connection attempt is running", bd_addr_to_str(addr));
            log_msg(qmsg);
        }
        return;
    }
    char msg[128];
    snprintf(msg, sizeof(msg), "Initiating connection to Classic HID Host: %s", bd_addr_to_str(addr));
    log_msg(msg);
    /* a new attempt: a close the Hub asked for earlier (that may have given no event) no longer
     * explains how this one ends */
    for (int i = 0; i < MAX_HOST_CONNS; i++) {
        if (memcmp(g_hosts[i].addr, addr, 6) == 0) g_hosts[i].hub_close = false;
    }
    g_host_connecting = true;
    g_host_connecting_start = time(NULL);

    // Suspend LE scanning during Classic ACL paging to dedicate CSR8811 radio to Host connection
    // (a plugin's adv_listen too: it scans more than the reconnect, and goes on after the page)
    if ((app_state == APP_SCANNING && !g_user_scan_active) || g_adv_listen_active) {
        gap_stop_scan();
    }

    /* During the attempt the records are this host's own (its profile, the pages it paired
     * with), for a host that reads them again on connect; the HID channel's open event (or the
     * failure below) puts back the keyboard with every page. Pairing mode keeps the session's. */
    if (!g_host_pairing) {
        int idx = -1;
        for (int i = 0; i < MAX_HOST_CONNS; i++) {
            if (memcmp(g_hosts[i].addr, addr, 6) == 0) idx = i;
        }
        if (idx >= 0) {
            serve_host_sdp(addr, g_hosts[idx].profile, g_hosts[idx].paired_pages);
        } else {
            serve_host_sdp(addr, host_profile_load(addr), host_paired_pages_load(addr));
        }
    }

    uint16_t cid = 0;
    uint8_t status = hid_device_connect((uint8_t*)addr, &cid);
    if (status != ERROR_CODE_SUCCESS || cid == 0) {
        g_host_connecting = false;
        if ((app_state == APP_SCANNING && !g_user_scan_active) || g_adv_listen_active) {
            gap_start_scan(); /* paused for the page above */
        }
        snprintf(msg, sizeof(msg), "Classic HID Host connect request failed (status=0x%02x, cid=0x%04x)", status, cid);
        log_msg(msg);
        bt_host_sdp_done(addr);
        return;
    }
    host_conn_t *h = register_host_target(addr, NULL);
    if (h) {
        h->hid_cid = cid;
    }
}

void try_connect_host(void) {
    bool found = false;
    for (int i = 0; i < MAX_HOST_CONNS; i++) {
        if (!is_null_bd_addr(g_hosts[i].addr)) {
            found = true;
            if (!g_hosts[i].connected) {
                try_connect_host_addr(g_hosts[i].addr);
            }
        }
    }
    if (!found) {
        if (!is_null_bd_addr(g_host_addr)) {
            try_connect_host_addr(g_host_addr);
        } else {
            bd_addr_t target;
            if (get_pinned_host_target(target)) {
                register_host_target(target, NULL);
                try_connect_host_addr(target);
            }
        }
    }
}

static bool rq_skip_host(const uint8_t addr[6]) {
    return is_host_connected(addr) || host_manual_disconnect(addr) || host_try_over(addr);
}

/* The loop just started for a host that waited: its first page is an attempt too */
static void host_turn_begins(int tries) {
    s_turn_from = tries;
    g_host_reconnect_attempts = tries + 1;
}

/* A loop ended (its host connected, or it gave up): the next waiting host gets its turn */
void host_reconnect_next(void) {
    if (g_host_reconnect_active || g_host_pairing) return;
    /* No reconnects while the activity is off (start_host_reconnect refuses them): drop the
     * waiting hosts at once instead of one refused start per host */
    char cur_act[64] = "-1";
    read_current_activity(cur_act, sizeof(cur_act));
    if (strcmp(cur_act, "-1") == 0 || strcasecmp(cur_act, "poweroff") == 0) {
        rq_clear();
        return;
    }
    bd_addr_t next;
    if (!rq_pop(next, rq_skip_host)) return;
    char msg[96];
    snprintf(msg, sizeof(msg), "Host reconnect: next waiting host %s", bd_addr_to_str(next));
    log_msg(msg);
    int tries = host_tries(next);
    start_host_reconnect(next, MAX_HOST_RECONNECT_ATTEMPTS);
    if (g_host_reconnect_active) host_turn_begins(tries);
}

/* Controller ready (after the activity's host loop was started): the hosts that were connected
 * before this hub_btstack started wait for their turn */
void bt_hosts_restore_after_start(void) {
    int queued = 0;
    for (int i = 0; i < s_hosts_before_n; i++) {
        register_host_target(s_hosts_before[i], NULL);
        if (g_host_reconnect_active && memcmp(g_host_reconnect_target, s_hosts_before[i], 6) == 0) continue;
        if (host_waits(s_hosts_before[i], 0)) queued++;
    }
    if (queued) {
        char msg[96];
        snprintf(msg, sizeof(msg), "Host reconnect: %d host(s) connected before the restart wait for their turn", queued);
        log_msg(msg);
    }
    s_hosts_restore_done = true;
    host_reconnect_next();
}

static bool wake_key_is_for(const uint8_t addr[6]) {
    bd_addr_t owner;
    return wake_key_owner(owner) && memcmp(owner, addr, 6) == 0;
}

/* The host a kept key is for: first, as the key is lost after 10 s */
static bool rq_want_key(const uint8_t addr[6]) {
    return !rq_skip_host(addr) && wake_key_fresh(time(NULL)) && wake_key_is_for(addr);
}

/* A host the activity uses, or one whose key became too old while it waited: its link is then up
 * for the next key */
static bool rq_want_turn(const uint8_t addr[6]) {
    char cur_act[64] = "-1";
    bd_addr_t found;
    if (rq_skip_host(addr)) return false;
    if (wake_key_is_for(addr)) return true;
    read_current_activity(cur_act, sizeof(cur_act));
    return activity_find_host(cur_act, NULL, addr, false, found);
}

/* The loop's host had its turn: it swaps with a waiting host that a kept key is for, else with one
 * the running activity uses. A host that is off kept these waiting until it gave up, over a minute.
 * Any other one (connected before a restart, for example) waits for the end of the loop: its page
 * would only delay a host of the activity that is still starting. Nor does the loop's host give up its
 * turn while a key is kept for it. */
static bool host_turn_passes(void) {
    if (g_host_pairing || is_null_bd_addr(g_host_reconnect_target) || rq_count() == 0) return false;
    char cur_act[64] = "-1";
    read_current_activity(cur_act, sizeof(cur_act));
    if (strcmp(cur_act, "-1") == 0 || strcasecmp(cur_act, "poweroff") == 0) return false;
    bd_addr_t next;
    if (wake_key_fresh(time(NULL)) && wake_key_is_for(g_host_reconnect_target)) return false;
    if (!rq_take(next, rq_want_key) && !rq_take(next, rq_want_turn)) return false;
    int tries = host_tries(next);
    start_host_reconnect(next, MAX_HOST_RECONNECT_ATTEMPTS); /* queues the loop's host */
    if (memcmp(g_host_reconnect_target, next, 6) != 0) return false; /* not started: go on */
    host_turn_begins(tries);
    return true;
}

static bool host_reconnect_swap(void) {
    int turn = g_host_reconnect_attempts - s_turn_from;
    if (turn < HOST_TURN_ATTEMPTS) return false;
    /* its page still runs; not for ever, should the event that ends it never come */
    if (g_host_connecting && turn < 2 * HOST_TURN_ATTEMPTS) return false;
    if (host_turn_passes()) return true;
    /* another turn for the same host: the next change also waits for the end of a page, and the
     * config, which names the activity's hosts, is read once a turn */
    s_turn_from = g_host_reconnect_attempts;
    return false;
}

static void host_reconnect_timer_handler(btstack_timer_source_t *ts) {
    UNUSED(ts);
    if (!g_host_reconnect_active) return;

    if (host_target_connected(g_host_reconnect_target)) {
        log_msg("Host reconnect: Host connected, stopping retry loop");
        g_host_reconnect_active = false;
        g_host_connecting = false;
        host_reconnect_next();
        return;
    }

    bool over = host_try_over(g_host_reconnect_target);
    if (over || g_host_reconnect_attempts >= MAX_HOST_RECONNECT_ATTEMPTS) {
        log_msg(over ? "Host reconnect: Time to connect the host is over" : "Host reconnect: Maximum retry attempts reached");
        /* a key kept for this host would otherwise wait for any later connection */
        wake_key_drop(is_null_bd_addr(g_host_reconnect_target) ? NULL : g_host_reconnect_target);
        g_host_reconnect_active = false;
        g_host_connecting = false;
        host_reconnect_next();
        return;
    }

    if (g_host_connecting && (time(NULL) - g_host_connecting_start) < 5) {
        btstack_run_loop_set_timer(&g_host_reconnect_timer, 1000);
        btstack_run_loop_add_timer(&g_host_reconnect_timer);
        return;
    }

    if (host_reconnect_swap()) return;

    g_host_reconnect_attempts++;
    char msg[128];
    snprintf(msg, sizeof(msg), "Host reconnect: Attempt %d/%d to %s",
             g_host_reconnect_attempts, MAX_HOST_RECONNECT_ATTEMPTS,
             is_null_bd_addr(g_host_reconnect_target) ? "targets" : bd_addr_to_str(g_host_reconnect_target));
    log_msg(msg);

    if (!is_null_bd_addr(g_host_reconnect_target)) {
        try_connect_host_addr(g_host_reconnect_target);
    } else {
        try_connect_host();
    }

    uint32_t next_ms = (g_host_reconnect_attempts <= 5) ? 1000 : 2000;
    btstack_run_loop_set_timer(&g_host_reconnect_timer, next_ms);
    btstack_run_loop_add_timer(&g_host_reconnect_timer);
}

static void start_host_reconnect_impl(const bd_addr_t target, int max_attempts, bool allow_poweroff) {
    (void)max_attempts;
    if (!allow_poweroff) {
        char cur_act[64] = "-1";
        read_current_activity(cur_act, sizeof(cur_act));
        if (!g_host_pairing && (strcmp(cur_act, "-1") == 0 || strcasecmp(cur_act, "poweroff") == 0)) {
            log_msg("Host reconnect: Suppressed while Activity is PowerOff");
            /* No key waits for a connection while the Hub is off: a kept key (e.g. a power-off key
             * that came after the link closed) went out at the next start in place of its own key */
            wake_key_drop(NULL);
            return;
        }
    }

    set_host_manual_disconnect(target, false);
    /* Before the controller is ready a connection attempt goes nowhere: wait for it (the
     * hosts waiting are started from bt_hosts_restore_after_start). Only an address waits:
     * every caller passes one (the activity's, pinned or requested host), none asks for a
     * loop over all hosts. */
    if (hci_get_state() != HCI_STATE_WORKING) {
        if (host_waits(target, 0)) {
            char dmsg[96];
            snprintf(dmsg, sizeof(dmsg), "Host reconnect for %s waits until the controller is ready", bd_addr_to_str(target));
            log_msg(dmsg);
        }
        return;
    }
    /* Another connected host must not block this one (several HID hosts are supported) */
    if (host_target_connected(target)) {
        log_msg("Host reconnect: Host already connected");
        rq_remove(target);
        return;
    }

    if (g_host_reconnect_active && !is_null_bd_addr(target) && memcmp(g_host_reconnect_target, target, 6) == 0 && g_host_connecting) {
        return;
    }

    /* One loop at a time: the host of a loop replaced by this one waits for its turn instead of
     * being dropped (after a restart the activity's host replaced the other paired host) */
    if (g_host_reconnect_active && !is_null_bd_addr(g_host_reconnect_target) &&
        (is_null_bd_addr(target) || memcmp(g_host_reconnect_target, target, 6) != 0) &&
        !rq_skip_host(g_host_reconnect_target) && host_waits(g_host_reconnect_target, g_host_reconnect_attempts)) {
        char qmsg[128];
        snprintf(qmsg, sizeof(qmsg), "Host reconnect: %s waits, ", bd_addr_to_str(g_host_reconnect_target));
        size_t ql = strlen(qmsg);
        snprintf(qmsg + ql, sizeof(qmsg) - ql, "%s first", is_null_bd_addr(target) ? "targets" : bd_addr_to_str(target));
        log_msg(qmsg);
    }
    if (!is_null_bd_addr(target)) rq_remove(target);

    if (!is_null_bd_addr(target)) {
        memcpy(g_host_reconnect_target, target, 6);
    } else {
        memset(g_host_reconnect_target, 0, 6);
    }
    g_host_reconnect_attempts = 0;
    s_turn_from = 0;
    g_host_reconnect_active = true;

    char msg[128];
    snprintf(msg, sizeof(msg), "Starting host reconnect loop for %s (fast retry: 1s interval)",
             is_null_bd_addr(g_host_reconnect_target) ? "targets" : bd_addr_to_str(g_host_reconnect_target));
    log_msg(msg);

    if (!is_null_bd_addr(g_host_reconnect_target)) {
        try_connect_host_addr(g_host_reconnect_target);
    } else {
        try_connect_host();
    }

    btstack_run_loop_remove_timer(&g_host_reconnect_timer);
    btstack_run_loop_set_timer(&g_host_reconnect_timer, 1000);
    btstack_run_loop_set_timer_handler(&g_host_reconnect_timer, host_reconnect_timer_handler);
    btstack_run_loop_add_timer(&g_host_reconnect_timer);
}

void start_host_reconnect(const bd_addr_t target, int max_attempts) {
    host_try_renew(target);
    start_host_reconnect_impl(target, max_attempts, false);
}

void start_host_reconnect_forced(const bd_addr_t target, int max_attempts) {
    host_try_renew(target);
    start_host_reconnect_impl(target, max_attempts, true);
}

void stop_host_reconnect(void) {
    if (g_host_reconnect_active) {
        g_host_reconnect_active = false;
        btstack_run_loop_remove_timer(&g_host_reconnect_timer);
        log_msg("Host reconnect: Loop stopped");
    }
    g_host_connecting = false;
}

static void hog_reconnect_timeout(btstack_timer_source_t *ts) {
    UNUSED(ts);
    if (app_state == APP_READY) return;
    if (app_state == APP_CONNECTING) {
        log_msg("Connection attempt timed out (10s); cancelling and resuming scan");
        gap_connect_cancel();
        hog_start_scan();
        return;
    }
    log_msg("Reconnect timer fired: starting scan");
    hog_start_scan();
}

void schedule_reconnect(uint32_t delay_ms) {
    btstack_run_loop_remove_timer(&reconnect_timer);
    btstack_run_loop_set_timer(&reconnect_timer, delay_ms);
    btstack_run_loop_set_timer_handler(&reconnect_timer, &hog_reconnect_timeout);
    btstack_run_loop_add_timer(&reconnect_timer);
}

void write_scan_results(bool scanning) {
    cJSON *root = cJSON_CreateObject();
    if (!root) return;
    cJSON_AddBoolToObject(root, "ok", 1);
    cJSON_AddBoolToObject(root, "scanning", scanning);
    cJSON *devs = cJSON_CreateArray();
    for (int i = 0; i < g_discovered_count; i++) {
        cJSON *d = cJSON_CreateObject();
        const char *addr_str = bd_addr_to_str(g_discovered[i].addr);
        cJSON_AddStringToObject(d, "addr", addr_str);
        cJSON_AddStringToObject(d, "bdaddr", addr_str);
        cJSON_AddStringToObject(d, "name", g_discovered[i].name[0] ? g_discovered[i].name : "Bluetooth Remote");
        cJSON_AddNumberToObject(d, "rssi", g_discovered[i].rssi);
        cJSON_AddBoolToObject(d, "pairing", 1);
        cJSON_AddItemToArray(devs, d);
    }
    cJSON_AddItemToObject(root, "devices", devs);
    char *out = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!out) return;

    char tmp[128];
    bt_path_ext(tmp, sizeof(tmp), SCAN_RESULT_FILE, ".tmp");
    FILE *f = fopen(tmp, "w");
    if (f) {
        fputs(out, f);
        fputc('\n', f);
        fclose(f);
        rename(tmp, SCAN_RESULT_FILE);
    }
    free(out);
}

void hog_start_scan(void) {
    bd_addr_t pinned;
    if (get_pinned_target(pinned)) {
        if (is_null_bd_addr(remote_device.addr)) {
            memcpy(remote_device.addr, pinned, 6);
        }
        update_status("standby");
        gap_set_scan_parameters(0, 96, 24); // passive scanning (25% duty cycle): no SCAN_REQ delay, avoids Classic BT paging collision
    } else {
        /* No remote pinned: nothing to look for (a user scan from the web UI runs its own; a
         * plugin's adv_listen keeps the scan until it ends) */
        if (!g_adv_listen_active) gap_stop_scan();
        app_state = APP_IDLE;
        update_status("standby");
        return;
    }
    app_state = APP_SCANNING;
    gap_start_scan();
}

void forget_ble_remote(void) {
    bd_addr_t addr;
    bool have = get_pinned_target(addr) != 0;
    if (!have && !is_null_bd_addr(remote_device.addr)) {
        memcpy(addr, remote_device.addr, 6);
        have = true;
    }
    g_user_scan_active = false;
    le_pair_window_close();
    btstack_run_loop_remove_timer(&reconnect_timer);
    /* a connection being set up would complete later and pair the forgotten remote again */
    if (app_state == APP_CONNECTING) gap_connect_cancel();
    gap_stop_scan();
    unlink(TARGET_FILE);
    if (have) {
        gap_delete_bonding(BD_ADDR_TYPE_LE_PUBLIC, addr);
        gap_delete_bonding(BD_ADDR_TYPE_LE_RANDOM, addr);
    }
    if (tlv_impl) tlv_impl->delete_tag(&tlv_context, TLV_TAG_HOGD);
    char msg[96];
    snprintf(msg, sizeof(msg), "BLE remote forgotten: %s", have ? bd_addr_to_str(addr) : "none pinned");
    log_msg(msg);
    memset(&remote_device, 0, sizeof(remote_device));
    bd_addr_t still;
    if (get_pinned_target(still)) {
        /* bt_remote_map.json (hub_daemon's) still names one: POST /api/remote-unpair clears it */
        snprintf(msg, sizeof(msg), "BLE remote still pinned by %s: %s", MAP_FILE, bd_addr_to_str(still));
        log_msg(msg);
    }
    app_state = APP_IDLE;
    if (connection_handle != HCI_CON_HANDLE_INVALID) {
        gap_disconnect(connection_handle); /* the disconnect event resumes hog_start_scan(): idle now */
    }
    update_status("standby");
}

void hog_connect(void) {
    /* A plugin's adv_listen has the scan: the remote connects once it ends (a connection
     * attempt stops the scan) */
    if (g_adv_listen_active) return;
    /* nor while a broadcast borrows another address (the connection would use it): the remote
     * advertises again and connects after it */
    if (bt_adv_borrowed_addr()) return;
    log_msg("Connecting to target BLE remote...");
    app_state = APP_CONNECTING;
    update_status("connecting");
    gap_stop_scan();
    gap_connect(remote_device.addr, remote_device.addr_type);
    schedule_reconnect(10000); // 10s connection timeout
}

void hog_start_connect(void) {
    hog_start_scan();
}

void start_user_scan(void) {
    log_msg("User requested BLE scan for remotes in pairing mode...");
    bt_listen_end("a remote scan started"); /* the user's action wins over a plugin's listen */
    g_discovered_count = 0;
    memset(g_discovered, 0, sizeof(g_discovered));
    g_user_scan_active = true;
    g_user_scan_end = time(NULL) + 8;

    btstack_run_loop_remove_timer(&reconnect_timer);
    if (app_state == APP_CONNECTING) gap_connect_cancel();
    if (connection_handle != HCI_CON_HANDLE_INVALID) {
        gap_disconnect(connection_handle);
    }
    write_scan_results(true);

    app_state = APP_SCANNING;
    update_status("scanning");
    gap_set_scan_parameters(1, 48, 48);
    gap_start_scan();
}

void stop_user_scan(void) {
    if (g_user_scan_active) {
        g_user_scan_active = false;
        log_msg("User stopped BLE remote scan");
        write_scan_results(false);
        gap_stop_scan();
        hog_start_connect();
    }
}

void start_user_pair(const char *addr_str) {
    bd_addr_t new_addr;
    if (!parse_bd_addr(addr_str, new_addr)) {
        log_msg("Invalid pair address requested");
        return;
    }
    bt_listen_end("a remote pairing started"); /* the remote must not wait for a plugin's listen */
    char msg[128];
    snprintf(msg, sizeof(msg), "User pair requested for %s (LE pairing window open for %d s)", addr_str, LE_PAIR_WINDOW_SEC);
    log_msg(msg);
    le_pair_window_open(new_addr, le_pair_now_s());

    char tline[32];
    snprintf(tline, sizeof(tline), "%s\n", addr_str);
    if (atomic_file_write_str(TARGET_FILE, tline) != 0) {
        char emsg[128];
        snprintf(emsg, sizeof(emsg), "Could not save %s", TARGET_FILE);
        log_msg(emsg);
    }

    g_user_scan_active = false;
    btstack_run_loop_remove_timer(&reconnect_timer);
    if (app_state == APP_CONNECTING) gap_connect_cancel();
    if (connection_handle != HCI_CON_HANDLE_INVALID) {
        gap_disconnect(connection_handle);
    }
    gap_stop_scan();

    gap_delete_bonding(BD_ADDR_TYPE_LE_PUBLIC, new_addr);
    gap_delete_bonding(BD_ADDR_TYPE_LE_RANDOM, new_addr);

    memcpy(remote_device.addr, new_addr, 6);
    remote_device.addr_type = BD_ADDR_TYPE_LE_PUBLIC;
    for (int i = 0; i < g_discovered_count; i++) {
        if (memcmp(g_discovered[i].addr, new_addr, 6) == 0) {
            remote_device.addr_type = (bd_addr_type_t)g_discovered[i].addr_type;
            break;
        }
    }

    app_state = APP_SCANNING;
    update_status("pairing");
    gap_set_scan_parameters(1, 48, 48);
    gap_start_scan();
}
