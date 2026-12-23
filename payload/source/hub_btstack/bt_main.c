#define _GNU_SOURCE
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <unistd.h>
#include <fcntl.h>
#include <signal.h>
#include <ucontext.h>
#include <errno.h>
#include <time.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <netinet/in.h>
#include <arpa/inet.h>

#include "bt_le_pair_window.h"
#include "bt_identity.h"
#include "bt_state.h"
#include "bt_packet_dump.h"
#include "../atomic_file.h"
#include "bt_pairing.h"
#include "bt_status_json.h"
#include "bt_hid.h"
#include "bt_pin.h"
#include "bt_ps3.h"
#include "bt_classic_input.h"
#include "bt_reply.h"
#include "bt_wake_send.h"

#include "bt_cmd.h"
#include "bt_instance.h"

/* bt_cmd_forward of the default instance (bt_cmd.h): bt_page to the instance with the page role,
 * adv and adv_listen to the one with adv. Only the default one forwards, and only to another:
 * a command never goes round. */
static int forward_role_cmd(const char *cmd, const char *verb) {
    bt_role_t role = strcmp(verb, "bt_page") == 0 ? BT_ROLE_PAGE : BT_ROLE_ADV;
    if (bt_instance_has_role(role)) return 0;
    const char *to = bt_adapters_role_id(bt_instance_config(), role);
    char path[108];
    if (bt_instance_is_default(to) || bt_instance_path(path, sizeof(path), to, HUB_BTSTACK_SOCK) != 0) return 0;
    int fd = socket(AF_UNIX, SOCK_DGRAM, 0);
    if (fd < 0) return 0;
    struct sockaddr_un sun;
    memset(&sun, 0, sizeof(sun));
    sun.sun_family = AF_UNIX;
    snprintf(sun.sun_path, sizeof(sun.sun_path), "%s", path);
    int sent = sendto(fd, cmd, strlen(cmd), MSG_DONTWAIT, (struct sockaddr *)&sun, sizeof(sun)) == (ssize_t)strlen(cmd);
    close(fd);
    char msg[160];
    snprintf(msg, sizeof(msg), "%s %s instance %s (its role)", verb, sent ? "handed to" : "could not reach", to);
    log_msg(msg);
    return 1; /* not run here either way: this adapter has not the role */
}

/* ---- What the Hub pairs as: the keyboard (with the chosen HID pages, bt_pages.h), or the BD
 * Remote for a PS3 (bt_ps3.h) ----
 * A host reads the SDP records while it pairs and usually keeps its copy. The records are the
 * pairing session's during pairing mode, the host's own before the Hub connects to it (a host
 * that reads them again sees its pages), and the keyboard's with every page at start. */
static uint32_t s_hid_sdp_handle, s_did_sdp_handle;
static uint8_t s_sdp_profile = 0xff; /* none registered yet */
static uint8_t s_sdp_pages = 0;
static uint16_t s_sdp_vendor_id, s_sdp_product_id; /* keyboard identity last registered */
static char s_sdp_name[64];
static uint8_t s_ps3_hid_sdp[512];
static uint8_t s_ps3_did_sdp[128];
static uint8_t s_kbd_hid_desc[256];

/* The keyboard's HID record with these pages, in hid_service_buffer (not registered) */
static void build_keyboard_hid_sdp(uint8_t pages, const char *name) {
    size_t len = bt_pages_descriptor(pages, s_kbd_hid_desc, sizeof(s_kbd_hid_desc));
    btstack_assert(len > 0);
    hid_sdp_record_t p = {
        .hid_device_subclass = (uint16_t)(bt_pages_cod(pages) & 0xffff),
        .hid_country_code = 33, // US
        .hid_virtual_cable = 0,
        .hid_remote_wake = 1,
        .hid_reconnect_initiate = 1,
        .hid_normally_connectable = 1,
        .hid_boot_device = (uint8_t)bt_pages_boot_device(pages),
        .hid_ssr_host_max_latency = 1600,
        .hid_ssr_host_min_timeout = 3200,
        .hid_supervision_timeout = 3200,
        .hid_descriptor = s_kbd_hid_desc,
        .hid_descriptor_size = (uint16_t)len,
        .device_name = name
    };
    memset(hid_service_buffer, 0, sizeof(hid_service_buffer));
    hid_create_sdp_record(hid_service_buffer, s_hid_sdp_handle, &p);
    btstack_assert(de_get_len(hid_service_buffer) <= sizeof(hid_service_buffer));
}

static void default_host_identity(bt_identity_t *id) {
    bt_identity_defaults(id);
    if (g_host_name[0]) snprintf(id->name, sizeof(id->name), "%s", g_host_name);
}

static void sdp_register_hid(uint8_t profile, uint8_t pages, const bt_identity_t *id) {
    pages &= BT_PAGES_ALL;
    if (profile == BT_PROFILE_PS3) pages = 0;
    else if (!pages) pages = BT_PAGES_ALL;
    bt_identity_t fallback;
    if (!id) {
        default_host_identity(&fallback);
        id = &fallback;
    }
    if (profile == s_sdp_profile && pages == s_sdp_pages) {
        if (profile == BT_PROFILE_PS3 ||
            (id->vendor_id == s_sdp_vendor_id && id->product_id == s_sdp_product_id &&
             strcmp(id->name, s_sdp_name) == 0)) return;
    }
    if (s_sdp_profile != 0xff) {
        sdp_unregister_service(s_hid_sdp_handle);
        sdp_unregister_service(s_did_sdp_handle);
    }
    uint8_t *hid_buf, *did_buf;
    if (profile == BT_PROFILE_PS3) {
        /* the values of the stock hal's record for its "ps3" type (and of the real remote) */
        hid_sdp_record_t p = {
            .hid_device_subclass = PS3_REMOTE_SUBCLASS,
            .hid_country_code = 33,
            .hid_virtual_cable = 1,
            .hid_remote_wake = 1,
            .hid_reconnect_initiate = 1,
            .hid_normally_connectable = 0,
            .hid_boot_device = 0,
            .hid_ssr_host_max_latency = 0xffff,
            .hid_ssr_host_min_timeout = 0xffff,
            .hid_supervision_timeout = 8000,
            .hid_descriptor = ps3_remote_descriptor,
            .hid_descriptor_size = (uint16_t)ps3_remote_descriptor_len,
            .device_name = PS3_REMOTE_NAME
        };
        memset(s_ps3_hid_sdp, 0, sizeof(s_ps3_hid_sdp));
        hid_create_sdp_record(s_ps3_hid_sdp, s_hid_sdp_handle, &p);
        btstack_assert(de_get_len(s_ps3_hid_sdp) <= sizeof(s_ps3_hid_sdp));
        memset(s_ps3_did_sdp, 0, sizeof(s_ps3_did_sdp));
        device_id_create_sdp_record(s_ps3_did_sdp, s_did_sdp_handle, DEVICE_ID_VENDOR_ID_SOURCE_USB,
                                    PS3_REMOTE_VID, PS3_REMOTE_PID, 0x0100);
        btstack_assert(de_get_len(s_ps3_did_sdp) <= sizeof(s_ps3_did_sdp));
        hid_buf = s_ps3_hid_sdp;
        did_buf = s_ps3_did_sdp;
    } else {
        /* the keyboard's Device ID record: the default Logitech ids, or the host's btVendorId and
         * btProductId (bt_identity.c), rebuilt with the same handle */
        build_keyboard_hid_sdp(pages, id->name);
        memset(device_id_sdp_service_buffer, 0, sizeof(device_id_sdp_service_buffer));
        device_id_create_sdp_record(device_id_sdp_service_buffer, s_did_sdp_handle,
                                    DEVICE_ID_VENDOR_ID_SOURCE_USB, id->vendor_id, id->product_id, 0x0100);
        btstack_assert(de_get_len(device_id_sdp_service_buffer) <= sizeof(device_id_sdp_service_buffer));
        hid_buf = hid_service_buffer;
        did_buf = device_id_sdp_service_buffer;
        s_sdp_vendor_id = id->vendor_id;
        s_sdp_product_id = id->product_id;
        snprintf(s_sdp_name, sizeof(s_sdp_name), "%s", id->name);
    }
    sdp_register_service(hid_buf);
    sdp_register_service(did_buf);
    s_sdp_profile = profile;
    s_sdp_pages = pages;
}

/* The name and class of device last given to the controller: each queues an HCI command (and
 * the name an EIR write) even when nothing changes, so they are only set when they differ.
 * Cleared when the controller (re)starts. */
static char s_gap_name[64];
static uint32_t s_gap_cod = 0xffffffff;

static void gap_identity(const char *name, uint32_t cod) {
    if (strcmp(name, s_gap_name) != 0) {
        snprintf(s_gap_name, sizeof(s_gap_name), "%s", name);
        gap_set_local_name(name);
    }
    if (cod != s_gap_cod) {
        s_gap_cod = cod;
        gap_set_class_of_device(cod);
    }
}

/* The identity served while pairing, and the one put back when a host's attempt ends: the
 * keyboard with every page, named as pairing named it and with the default ids */
static void serve_default_sdp(uint8_t profile, uint8_t pages) {
    if (profile != BT_PROFILE_PS3) profile = BT_PROFILE_KEYBOARD;
    bt_identity_t id;
    default_host_identity(&id);
    sdp_register_hid(profile, pages, &id);
    if (profile == BT_PROFILE_PS3) gap_identity(PS3_REMOTE_NAME, PS3_REMOTE_COD);
    else gap_identity(id.name, bt_pages_cod(s_sdp_pages));
}

void bt_serve_sdp(uint8_t profile, uint8_t pages) {
    serve_default_sdp(profile, pages);
}

/* A host's own records before the Hub connects to it: its btVendorId, btProductId and btName
 * from devices.json when it has them, the defaults otherwise */
void bt_serve_sdp_for_host(const bd_addr_t addr, uint8_t profile, uint8_t pages) {
    if (profile != BT_PROFILE_PS3) profile = BT_PROFILE_KEYBOARD;
    bt_identity_t base, id;
    default_host_identity(&base);
    bt_identity_for(bd_addr_to_str(addr), &base, &id);
    sdp_register_hid(profile, pages, &id);
    if (profile == BT_PROFILE_PS3) gap_identity(PS3_REMOTE_NAME, PS3_REMOTE_COD);
    else gap_identity(id.name, bt_pages_cod(s_sdp_pages));
}

void bt_set_pairing_profile(uint8_t profile) {
    if (profile != BT_PROFILE_PS3) profile = BT_PROFILE_KEYBOARD;
    g_pairing_profile = profile;
    bt_serve_sdp(profile, g_pairing_pages);
}

/* build/patches/btstack.patch: peers whose L2CAP channels need no authentication */
void l2cap_set_security_exempt_handler(bool (*handler)(const uint8_t *addr, uint16_t psm));
/* build/patches/btstack.patch: DATA packets as received, before the descriptor check */
void hid_device_register_raw_data_callback(bool (*callback)(uint16_t hid_cid, const uint8_t *packet, uint16_t size));

/* A PlayStation 3 registers its BD Remote (Settings > Accessory Settings > Register BD Remote
 * Control) by opening the HID channels without authentication, and keeps no link key. So the HID
 * channels of a PS3 host, of any host while the Hub pairs as the BD Remote, and of a BD Remote
 * registered as a Hub input (bt_classic_input.c), are opened in both directions without it: at the default
 * (authenticated) level the PS3 refuses the interrupt channel (0x66) and never connects again.
 * Every other host keeps the stack's level. */
static bool ps3_security_exempt(const uint8_t *addr, uint16_t psm) {
    if (psm != PSM_HID_CONTROL && psm != PSM_HID_INTERRUPT) return false;
    if (bt_classic_input_is_ours(addr)) return true;
    if (g_host_pairing && g_pairing_profile == BT_PROFILE_PS3) return true;
    return host_profile_load(addr) == BT_PROFILE_PS3;
}

/* The inquiry access codes the Hub answers while discoverable: the limited one (LIAC) too, not
 * only the general one (GIAC). A PlayStation 3 looks for a BD Remote with a limited inquiry: a
 * device that answers only the general one is never listed. Set once the controller works. */
#define IAC_LAP_LIAC 0x9E8B00
#define IAC_LAP_GIAC 0x9E8B33
static bool s_iac_pending = false;

static void iac_send_if_pending(void) {
    if (!s_iac_pending || !hci_can_send_command_packet_now()) return;
    s_iac_pending = false;
    hci_send_cmd(&hci_write_current_iac_lap_two_iacs, 2, IAC_LAP_LIAC, IAC_LAP_GIAC);
    log_msg("Classic GAP: answering limited (LIAC) and general (GIAC) inquiries");
}

#include "bt_remote.h"
#include "bt_listen.h"

static void packet_handler(uint8_t packet_type, uint16_t channel, uint8_t *packet, uint16_t size) {
    UNUSED(channel);
    UNUSED(size);
    if (packet_type != HCI_EVENT_PACKET) return;

    /* the IAC write waits for a free command slot; any event may bring one */
    iac_send_if_pending();

    uint8_t event = hci_event_packet_get_type(packet);
    switch (event) {
        case BTSTACK_EVENT_STATE:
            if (btstack_event_state_get_state(packet) == HCI_STATE_WORKING) {
                log_msg("BTstack HCI state: WORKING");
                {
                    bd_addr_t local;
                    char amsg[96];
                    gap_local_bd_addr(local);
                    snprintf(amsg, sizeof(amsg), "Controller BD_ADDR %s (manufacturer 0x%04x)",
                             bd_addr_to_str(local), hci_get_manufacturer());
                    log_msg(amsg);
                }
                s_iac_pending = true;

                // Classic GAP configuration: the served records' name and class (keyboard +
                // pointing device with every page), set again on a controller that (re)started
                s_gap_name[0] = '\0';
                s_gap_cod = 0xffffffff;
                gap_identity(s_sdp_profile == BT_PROFILE_PS3 ? PS3_REMOTE_NAME
                                                             : (s_sdp_name[0] ? s_sdp_name : g_host_name),
                             s_sdp_profile == BT_PROFILE_PS3 ? PS3_REMOTE_COD : bt_pages_cod(s_sdp_pages ? s_sdp_pages : BT_PAGES_ALL));
                gap_set_default_link_policy_settings(LM_LINK_POLICY_ENABLE_ROLE_SWITCH | LM_LINK_POLICY_ENABLE_SNIFF_MODE);
                gap_set_allow_role_switch(true);
                gap_ssp_set_enable(1);
                gap_ssp_set_io_capability(SSP_IO_CAPABILITY_NO_INPUT_NO_OUTPUT);
                gap_set_security_mode(GAP_SECURITY_MODE_2);
                gap_connectable_control(1);
                gap_discoverable_control(0); // Off until requested via WebUI or command
                hci_disable_l2cap_timeout_check();

                // Fast scan (30ms/30ms), 7.5-15ms conn interval, latency 0, 2.0s supervision timeout
                gap_set_connection_parameters(48, 48, 6, 12, 0, 200, 0, 0);
                init_known_hosts();
                update_status("initializing");
                hog_start_connect();

                char cur_act[64] = "-1";
                read_current_activity(cur_act, sizeof(cur_act));
                if (cur_act[0] && strcmp(cur_act, "-1") != 0 && strcasecmp(cur_act, "poweroff") != 0) {
                    bd_addr_t tgt;
                    if (get_activity_host_target(cur_act, tgt)) {
                        /* The running activity's own host, which is also where keys go until the
                         * next TARGET; the pinned host is the last one paired, not necessarily this */
                        host_conn_t *h = register_host_target(tgt, NULL);
                        if (h) g_active_host_idx = (int)(h - g_hosts);
                        char bmsg[128];
                        snprintf(bmsg, sizeof(bmsg), "Boot reconnect: reconnecting to the host of activity %s: %s",
                                 cur_act, bd_addr_to_str(tgt));
                        log_msg(bmsg);
                        start_host_reconnect(tgt, MAX_HOST_RECONNECT_ATTEMPTS);
                    } else if (get_pinned_host_target(tgt)) {
                        char bmsg[128];
                        snprintf(bmsg, sizeof(bmsg), "Boot reconnect: reconnecting to host %s (activity=%s)",
                                 bd_addr_to_str(tgt), cur_act);
                        log_msg(bmsg);
                        start_host_reconnect(tgt, MAX_HOST_RECONNECT_ATTEMPTS);
                    } else {
                        log_msg("Boot reconnect: resuming connect for active activity");
                        try_connect_host();
                    }
                } else {
                    log_msg("Boot: Hub idle/poweroff, skipping Bluetooth host connect");
                }
                /* After the activity's host: the hosts connected before a hub_btstack restart,
                 * and requests that came before the controller was ready */
                bt_hosts_restore_after_start();
            }
            break;

        case GAP_EVENT_ADVERTISING_REPORT: {
            bt_listen_on_report(packet);
            if (app_state != APP_SCANNING) break;
            bd_addr_t adv_addr;
            gap_event_advertising_report_get_address(packet, adv_addr);
            uint8_t adv_addr_type = gap_event_advertising_report_get_address_type(packet);
            const uint8_t *ad_data = gap_event_advertising_report_get_data(packet);
            uint8_t ad_len = gap_event_advertising_report_get_data_length(packet);
            int8_t rssi = gap_event_advertising_report_get_rssi(packet);

            char dev_name[64] = "";
            uint16_t appearance = 0;
            bool has_hid = ad_data_contains_uuid16(ad_len, ad_data, ORG_BLUETOOTH_SERVICE_HUMAN_INTERFACE_DEVICE);

            // Extract advertising items
            ad_context_t context;
            for (ad_iterator_init(&context, ad_len, ad_data); ad_iterator_has_more(&context); ad_iterator_next(&context)) {
                uint8_t data_type = ad_iterator_get_data_type(&context);
                uint8_t data_len  = ad_iterator_get_data_len(&context);
                const uint8_t *data = ad_iterator_get_data(&context);
                if (data_type == 0x08 || data_type == 0x09) {
                    int copy_len = data_len < (uint8_t)(sizeof(dev_name) - 1) ? data_len : (uint8_t)(sizeof(dev_name) - 1);
                    memcpy(dev_name, data, copy_len);
                    dev_name[copy_len] = 0;
                } else if (data_type == 0x19 && data_len >= 2) {
                    appearance = data[0] | (data[1] << 8);
                }
            }

            bool is_hid = has_hid || (appearance >= 0x03C0 && appearance <= 0x03C4);
            if (!is_hid && dev_name[0]) {
                if (strstr(dev_name, "Remote") || strstr(dev_name, "B25") ||
                    strstr(dev_name, "Voice") || strstr(dev_name, "Google") ||
                    strstr(dev_name, "Homatics") || strstr(dev_name, "BleRemote") ||
                    strstr(dev_name, "Keyboard") || strstr(dev_name, "Gamepad") ||
                    strcasestr(dev_name, "harmony") || strcasestr(dev_name, "smart") ||
                    strcasestr(dev_name, "logitech")) {
                    is_hid = true;
                }
            }

            if (g_user_scan_active) {
                // In active user scan: discover all nearby BLE devices/remotes
                int idx = -1;
                for (int i = 0; i < g_discovered_count; i++) {
                    if (memcmp(g_discovered[i].addr, adv_addr, 6) == 0) {
                        idx = i;
                        break;
                    }
                }
                if (idx >= 0) {
                    if (dev_name[0]) strncpy(g_discovered[idx].name, dev_name, sizeof(g_discovered[idx].name) - 1);
                    g_discovered[idx].rssi = rssi;
                } else if (g_discovered_count < MAX_DISCOVERED) {
                    idx = g_discovered_count++;
                    memcpy(g_discovered[idx].addr, adv_addr, 6);
                    g_discovered[idx].addr_type = adv_addr_type;
                    if (dev_name[0]) {
                        strncpy(g_discovered[idx].name, dev_name, sizeof(g_discovered[idx].name) - 1);
                    } else if (is_hid) {
                        strcpy(g_discovered[idx].name, "Bluetooth Remote (HID)");
                    } else {
                        snprintf(g_discovered[idx].name, sizeof(g_discovered[idx].name),
                                 "BLE Device (%s)", bd_addr_to_str(adv_addr));
                    }
                    g_discovered[idx].rssi = rssi;
                    char sbuf[128];
                    snprintf(sbuf, sizeof(sbuf), "Discovered BLE device: %s ('%s') rssi=%d",
                             bd_addr_to_str(adv_addr), g_discovered[idx].name, rssi);
                    log_msg(sbuf);
                    write_scan_results(true);
                }
                break;
            }

            /* Only the pinned remote (chosen in the web UI: scan, then pair) is connected.
             * Matching any HID device that advertised the LE discoverable flags (0x01/0x02,
             * which most HID devices always set) or a name made the Hub bond with whatever
             * was in range when nothing was pinned, and act on its keys. */
            bool match = false;
            bd_addr_t target_mac;
            if (get_pinned_target(target_mac) && memcmp(adv_addr, target_mac, 6) == 0) {
                match = true;
            }

            /* The pinned remote advertises (a key pressed, it wants its link): a plugin's listen
             * ends for it, and a renewal waits until the remote is connected (bt_listen.c) */
            if (match && g_adv_listen_active && bt_listen_remote_may_end()) bt_listen_end_for_remote();
            if (match && !g_adv_listen_active) {
                memcpy(remote_device.addr, adv_addr, 6);
                remote_device.addr_type = adv_addr_type;
                char log_buf[160];
                snprintf(log_buf, sizeof(log_buf), "Connecting to BLE remote: %s ('%s')",
                         bd_addr_to_str(remote_device.addr), dev_name);
                log_msg(log_buf);
                hog_connect();
            }
            break;
        }

        case HCI_EVENT_META_GAP:
            if (hci_event_gap_meta_get_subevent_code(packet) == GAP_SUBEVENT_LE_CONNECTION_COMPLETE) {
                hci_con_handle_t le_handle = gap_subevent_le_connection_complete_get_connection_handle(packet);
                if (gap_subevent_le_connection_complete_get_status(packet) != ERROR_CODE_SUCCESS) {
                    /* no link (a cancelled or failed attempt): nothing to pair with */
                    log_msg("LE connection attempt ended without a link");
                    break;
                }
                if (app_state != APP_CONNECTING) {
                    /* the attempt was given up (forget, scan, pair) but completed anyway: a
                     * forgotten remote must not be connected and paired again */
                    log_msg("LE connection completed after the attempt was given up: disconnecting");
                    gap_disconnect(le_handle);
                    break;
                }
                btstack_run_loop_remove_timer(&reconnect_timer);
                connection_handle = le_handle;
                char msg[64];
                snprintf(msg, sizeof(msg), "LE Connection complete (handle=0x%04x)", connection_handle);
                log_msg(msg);
                // Listen for GATT notifications immediately
                gatt_client_listen_for_characteristic_value_updates(&gatt_notification_listener,
                                                                   handle_gatt_notification_event,
                                                                   connection_handle, NULL);
                app_state = APP_ENCRYPTING;
                update_status("connecting");
                sm_request_pairing(connection_handle);
            }
            break;

        case HCI_EVENT_CONNECTION_REQUEST: {
            bd_addr_t req_addr;
            hci_event_connection_request_get_bd_addr(packet, req_addr);
            uint8_t link_type = hci_event_connection_request_get_link_type(packet);
            char msg[96];
            snprintf(msg, sizeof(msg), "Classic BT: Connection Request from %s (link_type=%u)", bd_addr_to_str(req_addr), link_type);
            log_msg(msg);
            break;
        }

        case HCI_EVENT_CONNECTION_COMPLETE: {
            uint8_t status = hci_event_connection_complete_get_status(packet);
            hci_con_handle_t handle = hci_event_connection_complete_get_connection_handle(packet);
            bd_addr_t conn_addr;
            hci_event_connection_complete_get_bd_addr(packet, conn_addr);
            char msg[128];
            snprintf(msg, sizeof(msg), "Classic BT: Connection Complete: %s handle=0x%04x status=0x%02x", bd_addr_to_str(conn_addr), handle, status);
            log_msg(msg);
            /* Generic bt_page: restore spoof, disconnect if needed */
            bt_page_on_complete(conn_addr, status, handle);
            if (status == 0) {
                /* A host table entry only for a known host, or for a device that may be pairing:
                 * every ACL link of any device used to take one of the four entries for good,
                 * and with the table full a configured host's keys went to another host */
                host_conn_t *h = NULL;
                for (int i = 0; i < MAX_HOST_CONNS && !h; i++) {
                    if (memcmp(g_hosts[i].addr, conn_addr, 6) == 0) h = &g_hosts[i];
                }
                if (!h && g_host_pairing) h = register_host_target(conn_addr, NULL);
                if (h) {
                    h->acl_handle = handle;
                }
            } else {
                for (int i = 0; i < MAX_HOST_CONNS; i++) {
                    if (memcmp(g_hosts[i].addr, conn_addr, 6) == 0) {
                        g_hosts[i].connected = false;
                        g_hosts[i].hid_cid = 0;
                        g_hosts[i].acl_handle = HCI_CON_HANDLE_INVALID;
                        break;
                    }
                }
                g_host_connected = is_any_host_connected();
                g_host_hid_cid = get_target_host_hid_cid();
                update_status(app_state == APP_READY ? "ready" : "standby");
                update_bthid_status();
            }
            if ((app_state == APP_SCANNING && !g_user_scan_active) || g_adv_listen_active) {
                gap_start_scan(); /* paused for the page */
            }
            break;
        }

        case HCI_EVENT_DISCONNECTION_COMPLETE: {
            hci_con_handle_t disconn_handle = hci_event_disconnection_complete_get_connection_handle(packet);
            uint8_t disconn_reason = hci_event_disconnection_complete_get_reason(packet);
            if (disconn_handle == connection_handle && connection_handle != HCI_CON_HANDLE_INVALID) {
                log_msg("LE Remote Disconnection complete");
                bt_remote_on_disconnect();
                gatt_client_stop_listening_for_characteristic_value_updates(&gatt_notification_listener);
                connection_handle = HCI_CON_HANDLE_INVALID;
                app_state = APP_IDLE;
                update_status("disconnected");
                schedule_reconnect(10); // Instant scan resume
            } else {
                g_host_connecting = false;
                char msg[128];
                snprintf(msg, sizeof(msg), "Classic ACL disconnect: handle=0x%04x reason=0x%02x", disconn_handle, disconn_reason);
                log_msg(msg);
                bool host_cleared = false;
                for (int i = 0; i < MAX_HOST_CONNS; i++) {
                    if (disconn_handle != HCI_CON_HANDLE_INVALID && g_hosts[i].acl_handle == disconn_handle) {
                        bt_pin_link_dropped(g_hosts[i].addr, disconn_reason);
                        host_link_acl_dropped(&g_hosts[i], disconn_reason);
                        g_hosts[i].connected = false;
                        g_hosts[i].hid_cid = 0;
                        g_hosts[i].acl_handle = HCI_CON_HANDLE_INVALID;
                        host_cleared = true;
                    }
                }
                if (host_cleared) {
                    g_host_connected = is_any_host_connected();
                    g_host_hid_cid = get_target_host_hid_cid();
                    update_status(app_state == APP_READY ? "ready" : "standby");
                    update_bthid_status();

                    char cur_act[64] = "-1";
                    read_current_activity(cur_act, sizeof(cur_act));
                    /* No auto-reconnect in pairing mode: the reconnecting host would end it (any HID open
                     * clears g_host_pairing) and take the pending device link. pair_host_off reconnects. */
                    if (!g_host_pairing && cur_act[0] && strcmp(cur_act, "-1") != 0 && strcasecmp(cur_act, "poweroff") != 0) {
                        bd_addr_t tgt;
                        if (get_reconnect_target(tgt) && !host_manual_disconnect(tgt)) {
                            if (!g_host_reconnect_active) {
                                char bmsg[128];
                                snprintf(bmsg, sizeof(bmsg), "Host idle disconnect during active activity (%s), auto-reconnecting to %s", cur_act, bd_addr_to_str(tgt));
                                log_msg(bmsg);
                                start_host_reconnect(tgt, MAX_HOST_RECONNECT_ATTEMPTS);
                            }
                        }
                    }
                }
            }
            break;
        }

        case GAP_EVENT_INQUIRY_RESULT: {
            bd_addr_t iq_addr;
            gap_event_inquiry_result_get_bd_addr(packet, iq_addr);
            bt_classic_input_inquiry_result(iq_addr, gap_event_inquiry_result_get_class_of_device(packet));
            break;
        }

        case GAP_EVENT_INQUIRY_COMPLETE:
            bt_classic_input_inquiry_complete();
            break;

        case HCI_EVENT_PIN_CODE_REQUEST: {
            bd_addr_t pin_addr;
            hci_event_pin_code_request_get_bd_addr(packet, pin_addr);
            if (bt_classic_input_pin_request(pin_addr)) {
                /* the Classic HID input being registered (bt_classic_input.c): PIN from plugin */
            } else if (host_profile_load(pin_addr) == BT_PROFILE_PS3) {
                /* a PS3 authenticates its BD Remote with the remote's fixed legacy PIN */
                log_msg("Classic BT: the PS3 asks for the BD Remote PIN, answering 0000");
                gap_pin_code_response(pin_addr, "0000");
            } else if (g_host_pairing) {
                bt_pin_request(pin_addr);
            } else {
                log_msg("Classic BT: PIN code requested but pairing mode is disabled -> rejecting");
                gap_pin_code_negative(pin_addr);
            }
            break;
        }

        case HCI_EVENT_USER_CONFIRMATION_REQUEST: {
            bd_addr_t conf_addr;
            hci_event_user_confirmation_request_get_bd_addr(packet, conf_addr);
            if (g_host_pairing) {
                log_msg("Classic BT: SSP User Confirmation Request -> auto-accepting");
                gap_ssp_confirmation_response(conf_addr);
            } else {
                log_msg("Classic BT: SSP User Confirmation Request but pairing mode is disabled -> rejecting");
                gap_ssp_confirmation_negative(conf_addr);
            }
            break;
        }

        case HCI_EVENT_USER_PASSKEY_REQUEST: {
            bd_addr_t pass_addr;
            hci_event_user_passkey_request_get_bd_addr(packet, pass_addr);
            if (g_host_pairing) {
                log_msg("Classic BT: SSP Passkey Request -> auto-replying 0");
                gap_ssp_passkey_response(pass_addr, 0);
            } else {
                log_msg("Classic BT: SSP Passkey Request but pairing mode is disabled -> rejecting");
                gap_ssp_passkey_negative(pass_addr);
            }
            break;
        }

        case HCI_EVENT_LINK_KEY_NOTIFICATION: {
            bd_addr_t lk_addr;
            reverse_bd_addr(&packet[2], lk_addr);
            if (bt_classic_input_is_ours(lk_addr)) break; /* the Classic HID input is not a host */
            memcpy(g_host_addr, lk_addr, sizeof(bd_addr_t));
            pin_on_link_key(lk_addr);
            if (g_host_pairing) {
                memcpy(g_pairing_new_key_addr, lk_addr, sizeof(bd_addr_t));
                g_pairing_new_key_valid = true;
            }
            bt_tlv_store_if_changed(TLV_TAG_HIDR, (const uint8_t *)lk_addr, sizeof(bd_addr_t));
            char msg[96];
            snprintf(msg, sizeof(msg), "Classic BT: Link Key saved for %s", bd_addr_to_str(lk_addr));
            log_msg(msg);
            break;
        }

        case HCI_EVENT_SIMPLE_PAIRING_COMPLETE: {
            uint8_t status = hci_event_simple_pairing_complete_get_status(packet);
            bd_addr_t pair_addr;
            hci_event_simple_pairing_complete_get_bd_addr(packet, pair_addr);
            char msg[96];
            snprintf(msg, sizeof(msg), "Classic BT: Simple Pairing Complete for %s (status=0x%02x)", bd_addr_to_str(pair_addr), status);
            log_msg(msg);
            break;
        }

        case GAP_EVENT_DEDICATED_BONDING_COMPLETED: {
            uint8_t status = packet[2];
            bd_addr_t b_addr;
            reverse_bd_addr(&packet[3], b_addr);
            char msg[96];
            snprintf(msg, sizeof(msg), "Classic BT: Dedicated Bonding Complete for %s (status=0x%02x)", bd_addr_to_str(b_addr), status);
            log_msg(msg);
            break;
        }

        case HCI_EVENT_HID_META: {
            uint8_t subevent = hci_event_hid_meta_get_subevent_code(packet);
            switch (subevent) {
                case HID_SUBEVENT_CONNECTION_OPENED: {
                    uint8_t status = hid_subevent_connection_opened_get_status(packet);
                    uint16_t cid = hid_subevent_connection_opened_get_hid_cid(packet);
                    bd_addr_t conn_addr;
                    hid_subevent_connection_opened_get_bd_addr(packet, conn_addr);
                    /* the Classic HID input (bt_classic_input.c) is not a host */
                    if (bt_classic_input_on_opened(status, cid, conn_addr)) break;

                    /* this host's attempt is over: outside pairing mode every host sees the
                     * keyboard with every page again, when this host's own were served for it */
                    bt_host_sdp_done(conn_addr);
                    if (status != ERROR_CODE_SUCCESS) {
                        host_open_failed(conn_addr, cid, status);
                        break;
                    }

                    g_host_connecting = false;
                    if (cid == 0) {
                        /* A link the stack cannot address: seen when the instance was freed after
                         * the reconnect started inside the CLOSED callback had set it up. Drop it so
                         * the next attempt opens a clean one. */
                        char emsg[128];
                        snprintf(emsg, sizeof(emsg), "Classic HID Host %s opened with cid 0, dropping the link to reconnect",
                                 bd_addr_to_str(conn_addr));
                        log_msg(emsg);
                        hci_con_handle_t ch = hid_subevent_connection_opened_get_con_handle(packet);
                        if (ch != HCI_CON_HANDLE_INVALID) gap_disconnect(ch);
                        break;
                    }
                    g_host_connected = true;
                    /* Only the host that got a new link key during pairing mode is the new
                     * pairing. A known host that connects on its own while pairing mode is on
                     * used to end pairing mode and take the pending device link. */
                    bool new_pairing = g_host_pairing && g_pairing_new_key_valid &&
                                       memcmp(g_pairing_new_key_addr, conn_addr, 6) == 0;
                    /* A PlayStation 3 registers the BD Remote without a link key: during BD Remote
                     * pairing, a host that opens the HID channels and has no link key with the
                     * Hub (a known keyboard host has one) is the new pairing. A PS3 registered
                     * before has no link key either, so one that reconnects meanwhile is not. */
                    if (!new_pairing && g_host_pairing && g_pairing_profile == BT_PROFILE_PS3 &&
                        host_profile_load(conn_addr) != BT_PROFILE_PS3) {
                        link_key_t ps3_lk;
                        link_key_type_t ps3_lkt;
                        new_pairing = !gap_get_link_key_for_bd_addr(conn_addr, ps3_lk, &ps3_lkt);
                    }
                    uint8_t paired_profile = g_pairing_profile;
                    uint8_t paired_pages = g_pairing_pages;
                    if (new_pairing) {
                        pairing_timeout_cancel();
                        g_host_pairing = false;
                        g_pairing_new_key_valid = false;
                        gap_discoverable_control(0);
                        bt_pin_pairing_end();
                        g_pairing_pages = BT_PAGES_ALL;
                        bt_set_pairing_profile(BT_PROFILE_KEYBOARD);
                    }

                    memcpy(g_host_addr, conn_addr, 6);

                    host_conn_t *h = register_host_target(conn_addr, NULL);
                    if (h && new_pairing) {
                        /* what it paired the Hub as decides what its reports look like from now on */
                        h->profile = paired_profile;
                        h->pages = h->paired_pages = paired_profile == BT_PROFILE_PS3 ? BT_PAGES_ALL : paired_pages;
                        host_mode_save(conn_addr, paired_profile, h->paired_pages, h->pages);
                    }
                    if (h) {
                        h->connected = true;
                        h->hid_cid = cid;
                        h->manual_disconnect = false;
                        host_link_up(h);
                        h->acl_handle = hid_subevent_connection_opened_get_con_handle(packet);
                    }
                    /* Keep the active link on the chosen target, as everywhere else: a second host
                     * connecting must not take over keys meant for the activity's host */
                    g_host_hid_cid = get_target_host_hid_cid();

                    /* The reconnect loop may be for another host (at start every known host is
                     * connected in turn): stop it only when its own target is connected. After
                     * the host state above, so the all-hosts loop sees this host connected. */
                    if (g_host_reconnect_active) {
                        bool loop_done = is_null_bd_addr(g_host_reconnect_target)
                                             ? all_known_hosts_connected()
                                             : memcmp(g_host_reconnect_target, conn_addr, 6) == 0;
                        if (loop_done) stop_host_reconnect();
                    }
                    /* Connected (by a loop or by itself): no longer waiting; the next host's turn */
                    rq_remove(conn_addr);
                    host_reconnect_next();

                    char msg[128];
                    snprintf(msg, sizeof(msg), "Classic HID Host CONNECTED: %s (cid=0x%04x)",
                             bd_addr_to_str(conn_addr), cid);
                    log_msg(msg);

                    FILE *pf = new_pairing ? fopen(BT_PENDING_PAIR_FILE, "r") : NULL;
                    if (pf) {
                        char link_dev_id[64] = {0};
                        if (fgets(link_dev_id, sizeof(link_dev_id), pf)) {
                            char *nl = strpbrk(link_dev_id, "\r\n");
                            if (nl) *nl = 0;
                            if (link_dev_id[0]) {
                                link_bt_device_to_addr(link_dev_id, bd_addr_to_str(conn_addr));
                            }
                        }
                        fclose(pf);
                        unlink(BT_PENDING_PAIR_FILE);
                    }

                    /* every connection used to append the same address to the key file again */
                    bt_tlv_store_if_changed(TLV_TAG_HIDR, (const uint8_t *)conn_addr, sizeof(bd_addr_t));
                    /* The pinned host (fallback target for BT devices without an address) is the
                     * last host paired; every connection used to rewrite it, so whichever host
                     * connected last became the default for all devices. It is the only default
                     * host file: bthid_target, a second copy, is no longer written. */
                    if (new_pairing || access(HOST_TARGET_FILE, F_OK) != 0) {
                        char hline[40];
                        snprintf(hline, sizeof(hline), "bdaddr=%s\n", bd_addr_to_str(conn_addr));
                        if (atomic_file_write_str(HOST_TARGET_FILE, hline) != 0) {
                            char emsg[128];
                            snprintf(emsg, sizeof(emsg), "Could not save %s", HOST_TARGET_FILE);
                            log_msg(emsg);
                        }
                    }
                    update_status(app_state == APP_READY ? "ready" : "standby");
                    update_bthid_status();

                    if ((app_state == APP_SCANNING && !g_user_scan_active) || g_adv_listen_active) {
                        gap_start_scan(); /* paused for the page */
                    }

                    wake_key_schedule(cid, conn_addr);
                    break;
                }
                case HID_SUBEVENT_CAN_SEND_NOW:
                    bt_hid_can_send_now(hid_subevent_can_send_now_get_hid_cid(packet));
                    break;
                case HID_SUBEVENT_CONNECTION_CLOSED: {
                    uint16_t cid = hid_subevent_connection_closed_get_hid_cid(packet);
                    if (bt_classic_input_on_closed(cid)) break;
                    g_host_connecting = false;
                    bt_hid_link_closed(cid);
                    wake_key_link_closed(cid);
                    char msg[64];
                    snprintf(msg, sizeof(msg), "Classic HID Host DISCONNECTED (cid=0x%04x)", cid);
                    log_msg(msg);
                    bool matched = false;
                    for (int i = 0; i < MAX_HOST_CONNS; i++) {
                        if (cid != 0 && g_hosts[i].hid_cid == cid) {
                            host_link_hid_closed(&g_hosts[i]);
                            g_hosts[i].connected = false;
                            g_hosts[i].hid_cid = 0;
                            g_hosts[i].acl_handle = HCI_CON_HANDLE_INVALID;
                            matched = true;
                            break;
                        }
                    }
                    if (!matched && cid == 0) {
                        for (int i = 0; i < MAX_HOST_CONNS; i++) {
                            if (g_hosts[i].connected) host_link_hid_closed(&g_hosts[i]);
                            g_hosts[i].connected = false;
                            g_hosts[i].hid_cid = 0;
                            g_hosts[i].acl_handle = HCI_CON_HANDLE_INVALID;
                        }
                    }
                    g_host_connected = is_any_host_connected();
                    g_host_hid_cid = get_target_host_hid_cid();
                    update_status(app_state == APP_READY ? "ready" : "standby");
                    update_bthid_status();

                    char cur_act[64] = "-1";
                    read_current_activity(cur_act, sizeof(cur_act));
                    if (!g_host_pairing && cur_act[0] && strcmp(cur_act, "-1") != 0 && strcasecmp(cur_act, "poweroff") != 0) {
                        bd_addr_t tgt;
                        if (get_reconnect_target(tgt) && !host_manual_disconnect(tgt)) {
                            if (!g_host_reconnect_active) {
                                char bmsg[128];
                                snprintf(bmsg, sizeof(bmsg), "Host HID closed during active activity (%s), auto-reconnecting to %s", cur_act, bd_addr_to_str(tgt));
                                log_msg(bmsg);
                                start_host_reconnect(tgt, MAX_HOST_RECONNECT_ATTEMPTS);
                            }
                        }
                    }
                    break;
                }
                default:
                    break;
            }
            break;
        }

        default:
            break;
    }
}

/* A new LE pairing is confirmed only inside the window the user opened from the web UI for that
 * address (bt_le_pair_window.h). Anything else is declined: a device advertising with the pinned
 * remote's address must not get a bond without the user asking for it. */
static void le_pairing_request(hci_con_handle_t handle, bd_addr_t addr, bool numeric) {
    char msg[160];
    if (le_pair_window_allows(addr, le_pair_now_s())) {
        snprintf(msg, sizeof(msg), "SM: Confirming %s pairing request from %s (pairing window open)",
                 numeric ? "numeric comparison" : "Just Works", bd_addr_to_str(addr));
        log_msg(msg);
        if (numeric) {
            sm_numeric_comparison_confirm(handle);
        } else {
            sm_just_works_confirm(handle);
        }
        return;
    }
    snprintf(msg, sizeof(msg), "SM: LE pairing request from %s declined: no pairing window (pair the remote from the web UI)",
             bd_addr_to_str(addr));
    log_msg(msg);
    sm_bonding_decline(handle);
}

static void sm_packet_handler(uint8_t packet_type, uint16_t channel, uint8_t *packet, uint16_t size) {
    UNUSED(channel);
    UNUSED(size);
    if (packet_type != HCI_EVENT_PACKET) return;

    bd_addr_t addr;
    uint8_t addr_type;

    switch (hci_event_packet_get_type(packet)) {
        case SM_EVENT_JUST_WORKS_REQUEST:
            sm_event_just_works_request_get_address(packet, addr);
            le_pairing_request(sm_event_just_works_request_get_handle(packet), addr, false);
            break;
        case SM_EVENT_NUMERIC_COMPARISON_REQUEST:
            sm_event_numeric_comparison_request_get_address(packet, addr);
            le_pairing_request(sm_event_numeric_comparison_request_get_handle(packet), addr, true);
            break;
        case SM_EVENT_PAIRING_COMPLETE: {
            uint8_t status = sm_event_pairing_complete_get_status(packet);
            sm_event_pairing_complete_get_address(packet, addr);
            if (status == ERROR_CODE_SUCCESS && !le_pair_window_allows(addr, le_pair_now_s())) {
                /* Not confirmed by le_pairing_request(): never keep or use such a bond. */
                char msg[128];
                snprintf(msg, sizeof(msg), "SMP pairing with %s completed outside the pairing window: bond removed",
                         bd_addr_to_str(addr));
                log_msg(msg);
                gap_delete_bonding((bd_addr_type_t)sm_event_pairing_complete_get_addr_type(packet), addr);
                gap_disconnect(connection_handle);
                schedule_reconnect(30000);
                break;
            }
            if (status == ERROR_CODE_SUCCESS) {
                le_pair_window_close();
                log_msg("SMP pairing & bonding complete! Connecting HIDS...");
                char tline[32];
                snprintf(tline, sizeof(tline), "%s\n", bd_addr_to_str(remote_device.addr));
                if (atomic_file_write_str(TARGET_FILE, tline) != 0) {
                    char emsg[128];
                    snprintf(emsg, sizeof(emsg), "Could not save %s", TARGET_FILE);
                    log_msg(emsg);
                }
                gap_request_connection_parameter_update(connection_handle, 6, 12, 0, 200);
                app_state = APP_W4_HIDS;
                hids_host_connect(connection_handle, handle_gatt_client_event, protocol_mode, &hids_cid);
            } else {
                uint8_t reason = sm_event_pairing_complete_get_reason(packet);
                char msg[64];
                snprintf(msg, sizeof(msg), "SMP pairing failed (status=0x%02x, reason=0x%02x)", status, reason);
                log_msg(msg);
                gap_disconnect(connection_handle);
                schedule_reconnect(2000);
            }
            break;
        }
        case SM_EVENT_REENCRYPTION_STARTED: {
            sm_event_reencryption_complete_get_address(packet, addr);
            char msg[128];
            snprintf(msg, sizeof(msg), "Bonding info exists for %s -> re-encrypting link", bd_addr_to_str(addr));
            log_msg(msg);
            break;
        }
        case SM_EVENT_REENCRYPTION_COMPLETE: {
            uint8_t status = sm_event_reencryption_complete_get_status(packet);
            if (status == ERROR_CODE_SUCCESS) {
                log_msg("Link re-encryption complete -> Remote READY");
                app_state = APP_READY;
                bt_listen_remote_ready();
                update_status("ready");
                gap_request_connection_parameter_update(connection_handle, 6, 12, 0, 200);
            } else if (status == ERROR_CODE_PIN_OR_KEY_MISSING) {
                sm_event_reencryption_complete_get_address(packet, addr);
                if (le_pair_window_allows(addr, le_pair_now_s())) {
                    log_msg("Re-encryption failed: key missing on remote. Pairing window open: deleting local bond and re-pairing...");
                    addr_type = sm_event_reencryption_complete_get_addr_type(packet);
                    gap_delete_bonding(addr_type, addr);
                    sm_request_pairing(sm_event_reencryption_complete_get_handle(packet));
                } else {
                    /* The bond stays: a device that only claims the remote's address must not be
                     * able to replace it. A remote that really lost its key is paired again from
                     * the web UI (scan, pair), which opens the window. */
                    char msg[160];
                    snprintf(msg, sizeof(msg), "Re-encryption failed: %s has no key for this Hub. Bond kept; pair the remote again from the web UI",
                             bd_addr_to_str(addr));
                    log_msg(msg);
                    gap_disconnect(connection_handle);
                    schedule_reconnect(30000);
                }
            } else {
                char msg[64];
                snprintf(msg, sizeof(msg), "Re-encryption failed (status=0x%02x)", status);
                log_msg(msg);
                gap_disconnect(connection_handle);
                schedule_reconnect(2000);
            }
            break;
        }
        default:
            break;
    }
}

static void sig_handler(int sig) {
    UNUSED(sig);
    g_running = 0;
    btstack_run_loop_trigger_exit();
}

/* A crash used to leave only "Segmentation fault" in the init log (the binary is stripped, no
 * core). Log the signal, the faulting address and the program counter / return address to the
 * Bluetooth log, then die as before; resolve them with
 * mips-linux-addr2line -f -e build/output/hub_btstack.debug <pc> <ra> from the same build
 * (build/output/hub_btstack_dev.debug for the dev build, which logs "dev build" at start). */
static char g_crash_stack[16384];

static void crash_handler(int sig, siginfo_t *si, void *ctx) {
    unsigned long pc = 0, ra = 0;
#if defined(__mips__)
    const ucontext_t *uc = (const ucontext_t *)ctx;
    if (uc) {
        pc = (unsigned long)uc->uc_mcontext.pc;
        ra = (unsigned long)uc->uc_mcontext.gregs[31];
    }
#else
    UNUSED(ctx);
#endif
    char buf[192];
    int n = snprintf(buf, sizeof(buf), "CRASH: signal %d, fault address %p, pc 0x%08lx, ra 0x%08lx\n",
                     sig, si ? si->si_addr : NULL, pc, ra);
    if (n > 0) {
        int fd = open(LOG_FILE, O_WRONLY | O_APPEND | O_CREAT, 0644);
        if (fd >= 0) {
            (void)!write(fd, buf, (size_t)n);
            close(fd);
        }
        (void)!write(2, buf, (size_t)n);
    }
    signal(sig, SIG_DFL);
    raise(sig);
}

static void install_crash_handler(void) {
    stack_t ss;
    ss.ss_sp = g_crash_stack;
    ss.ss_size = sizeof(g_crash_stack);
    ss.ss_flags = 0;
    sigaltstack(&ss, NULL); /* a stack overflow must still be able to report */
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_sigaction = crash_handler;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK | SA_RESETHAND;
    sigemptyset(&sa.sa_mask);
    const int sigs[] = { SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT };
    for (size_t i = 0; i < sizeof(sigs) / sizeof(sigs[0]); i++) sigaction(sigs[i], &sa, NULL);
}

static void usage(const char *prog) {
    fprintf(stderr, "usage: %s [--instance <id>] [--list-instances]\n"
                    "  --instance <id>    run the adapter <id> of %s (also BT_INSTANCE); default: \"default\"\n"
                    "  --list-instances   print the configured adapter ids, one per line, and exit\n",
            prog, BT_ADAPTERS_FILE);
}

int main(int argc, const char *argv[]) {
    const char *instance = getenv("BT_INSTANCE");
    bool list_only = false;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--instance") == 0 && i + 1 < argc) {
            instance = argv[++i];
        } else if (strncmp(argv[i], "--instance=", 11) == 0) {
            instance = argv[i] + 11;
        } else if (strcmp(argv[i], "--list-instances") == 0) {
            list_only = true;
        } else {
            usage(argv[0]);
            return 2;
        }
    }
    char inst_err[192];
    int inst_rc = bt_instance_init(instance, inst_err, sizeof(inst_err));
    if (list_only) {
        bt_instance_list(stdout);
        return 0;
    }
    if (inst_rc != 0) {
        fprintf(stderr, "[hub_btstack] %s\n", inst_err);
        return 2;
    }

    signal(SIGINT, sig_handler);
    signal(SIGTERM, sig_handler);
    signal(SIGPIPE, SIG_IGN);
    install_crash_handler();

    setvbuf(stdout, NULL, _IONBF, 0);
    setvbuf(stderr, NULL, _IONBF, 0);

    if (bt_paths_make_dirs() != 0) {
        fprintf(stderr, "[hub_btstack] cannot create the data directory of instance %s: %s\n", bt_instance_id(), strerror(errno));
        return 1;
    }
    FILE *pf = fopen(PID_FILE, "w");
    if (pf) { fprintf(pf, "%d\n", (int)getpid()); fclose(pf); }

    log_msg("=== Starting Hub BTstack Daemon ===");
    if (inst_err[0]) log_msg(inst_err); /* a bt_adapters.json that is not valid: one adapter */
    if (bt_instance_multi()) {
        bt_reply_instance = bt_instance_id(); /* " inst=<id>" on HELLO and link events */
        if (bt_instance_is_default(bt_instance_id())) bt_cmd_forward = forward_role_cmd;
        char roles[64], imsg[160];
        bt_instance_roles(roles, sizeof(roles));
        snprintf(imsg, sizeof(imsg), "Instance %s, roles: %s", bt_instance_id(), roles[0] ? roles : "none");
        log_msg(imsg);
    }
#ifdef HUB_BT_DEBUG_LOGS
    log_msg("dev build: BTstack info logs on (crash addresses: hub_btstack_dev.debug)");
#endif
    bt_hosts_load_before_restart(); /* before the status writes below update the file */
    update_status("starting");
    update_bthid_status();

    // 1. Initialize BTstack memory and run loop
    btstack_memory_init();
    btstack_run_loop_init(btstack_run_loop_posix_get_instance());

    // 2. Initialize Linux HCI Transport & Stack FIRST
    char hci_why[160] = "";
    int hci_found = bt_instance_resolve_hci(hci_why, sizeof(hci_why));
    if (hci_why[0]) log_msg(hci_why);
    if (hci_found < 0) {
        /* the supervisor starts it again later: the adapter may still be coming (USB) */
        fprintf(stderr, "[hub_btstack] %s, exiting\n", hci_why);
        unlink(PID_FILE);
        return 3;
    }
    unsigned int hci_dev = (unsigned int)hci_found;
    hci_transport_config_linux_t transport_config = {
        .type = HCI_TRANSPORT_CONFIG_LINUX,
        .device_id = (uint8_t)hci_dev
    };
    hci_init(hci_transport_linux_instance(), &transport_config);
    g_hci_inited = true;

    // 3. Set up TLV database for persistent bonding (LE + Classic Link Keys) AFTER hci_init
    tlv_impl = btstack_tlv_posix_init_instance(&tlv_context, TLV_DB_PATH);
    btstack_tlv_set_instance(tlv_impl, &tlv_context);
    le_device_db_tlv_configure(tlv_impl, &tlv_context);
    hci_set_link_key_db(btstack_link_key_db_tlv_get_instance(tlv_impl, &tlv_context));

    if (tlv_impl) {
        int len = tlv_impl->get_tag(&tlv_context, TLV_TAG_HIDR, (uint8_t *)g_host_addr, sizeof(bd_addr_t));
        if (len == (int)sizeof(bd_addr_t)) {
            char msg[96];
            snprintf(msg, sizeof(msg), "Loaded paired Host BD_ADDR from TLV: %s", bd_addr_to_str(g_host_addr));
            log_msg(msg);
        }
    }

    // Enable packet dump only if explicit packet dump flag exists
    if (access("/data/harmony/bt_packet_dump.conf", F_OK) == 0) {
        static hci_dump_t dump;
        dump = *hci_dump_posix_stdout_get_instance();
        dump.log_packet = bt_dump_control_packet;
        hci_dump_init(&dump);
    }

    // 4. Initialize L2CAP and GATT Client
    l2cap_init();
    gatt_client_init();

    // 6. Security Manager (SMP Legacy Just Works / Bonding for BLE)
    sm_init();
    sm_set_io_capabilities(IO_CAPABILITY_NO_INPUT_NO_OUTPUT);
    sm_set_authentication_requirements(SM_AUTHREQ_BONDING);
    sm_set_encryption_key_size_range(7, 16);

    // 7. SDP Server & Records
    sdp_init();

    // 7a. HID Device SDP record: built with its pages by sdp_register_hid() below
    s_hid_sdp_handle = sdp_create_service_record_handle();

    // 7b. Device ID SDP record (built by sdp_register_hid() with the keyboard's or the host's ids)
    memset(device_id_sdp_service_buffer, 0, sizeof(device_id_sdp_service_buffer));
    s_did_sdp_handle = sdp_create_service_record_handle();
    /* both registered; pairing (bt_set_pairing_profile) and a connect to a host (bt_serve_sdp)
     * swap them for the BD Remote's or the keyboard with other pages or ids */
    sdp_register_hid(BT_PROFILE_KEYBOARD, BT_PAGES_ALL, NULL);

    char sdp_msg[96];
    snprintf(sdp_msg, sizeof(sdp_msg), "SDP registered: HID %u bytes, DeviceID %u bytes",
             de_get_len(hid_service_buffer), de_get_len(device_id_sdp_service_buffer));
    log_msg(sdp_msg);

    // 8. Classic HID Device service
    hid_device_init(1, hid_descriptor_composite_len, hid_descriptor_composite);
    hid_device_register_packet_handler(&packet_handler);
    l2cap_set_security_exempt_handler(ps3_security_exempt);
    bt_classic_input_init(dispatch_bd_button_event);
    hid_device_register_raw_data_callback(bt_classic_input_report);
    bt_hid_queue_init();

    // 9. BLE HID Service Host (for physical remote)
    hids_host_init(hid_descriptor_storage, sizeof(hid_descriptor_storage));

    // 10. Packet callbacks
    hci_event_callback_registration.callback = &packet_handler;
    hci_add_event_handler(&hci_event_callback_registration);

    sm_event_callback_registration.callback = &sm_packet_handler;
    sm_add_event_handler(&sm_event_callback_registration);

    // 11. IPC socket, command & FIFO polling timer (100ms). The socket first: a hub_daemon that
    // gets the HELLO below may answer it with link_sync at once. The HELLO (bt_reply.h) makes
    // hub_daemon forget the links of the hub_btstack before and ask for replies from now on; the
    // hosts are loaded once the controller is up, and the status written then sends their links.
    init_cmd_socket();
    bt_reply_log = log_msg;
    bt_reply_init();
    poll_bthid_fifo();
    update_status("initializing");
    update_bthid_status();
    btstack_run_loop_set_timer(&cmd_poll_timer, 100);
    btstack_run_loop_set_timer_handler(&cmd_poll_timer, &cmd_poll_timeout);
    btstack_run_loop_add_timer(&cmd_poll_timer);

    signal(SIGTERM, sig_handler);
    signal(SIGINT, sig_handler);

    // 12. Power on, with the controller's own address from BT_BD_ADDR_FILE if a board gives one:
    // BTstack sends it (bt_bd_addr_set_command) after reading the local version, before it reads
    // BD_ADDR, so the stack and its link keys see the new address from the start
    {
        static bd_addr_t conf_addr;
        static const btstack_chipset_t bd_addr_chipset = {
            .name = "hub (BD_ADDR only)",
            .set_bd_addr_command = bt_bd_addr_set_command,
        };
        if (bt_bd_addr_conf_read(conf_addr)) {
            hci_set_chipset(&bd_addr_chipset);
            hci_set_bd_addr(conf_addr);
        }
    }
    app_state = APP_W4_WORKING;
    int pwr_err = hci_power_control(HCI_POWER_ON);
    if (pwr_err != 0) {
        log_msg("FATAL: hci_power_control failed, exiting");
        fprintf(stderr, "[hub_btstack] FATAL: hci_power_control failed (%d), exiting\n", pwr_err);
        cleanup_cmd_socket();
        if (g_bthid_fifo_fd >= 0) {
            close(g_bthid_fifo_fd);
            g_bthid_fifo_fd = -1;
        }
        unlink(BTHID_STATUS_FILE);
        unlink(PID_FILE);
        return 1;
    }

    // 13. Run loop
    btstack_run_loop_execute();

    cleanup_cmd_socket();
    if (g_bthid_fifo_fd >= 0) {
        close(g_bthid_fifo_fd);
        g_bthid_fifo_fd = -1;
    }
    unlink(BTHID_STATUS_FILE);
    hci_power_control(HCI_POWER_OFF);
    unlink(PID_FILE);
    return 0;
}
