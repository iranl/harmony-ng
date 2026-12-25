#ifndef HARMONY_BT_STATE_H
#define HARMONY_BT_STATE_H

#define _GNU_SOURCE
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <ctype.h>
#include <unistd.h>
#include <fcntl.h>
#include <signal.h>
#include <errno.h>
#include <time.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <netinet/in.h>
#include <arpa/inet.h>

#include "../bt_sockets.h"
#include "bt_paths.h"
#include "btstack_config.h"
#include "btstack.h"
#include "btstack_event.h"
#include "btstack_run_loop_posix.h"
#include "btstack_tlv.h"
#include "btstack_tlv_posix.h"
#include "ble/le_device_db_tlv.h"
#include "ble/sm.h"
#include "ble/gatt-service/hids_host.h"
#include "ad_parser.h"
#include "hci_dump.h"
#include "hci_dump_posix_stdout.h"
#include "hci_transport.h"
#include "hci_transport_linux.h"
#include "cJSON.h"
#include "bt_pages.h"

#include "classic/sdp_server.h"
#include "classic/sdp_util.h"
#include "classic/device_id_server.h"
#include "classic/hid_device.h"
#include "classic/btstack_link_key_db.h"
#include "classic/btstack_link_key_db_tlv.h"

#ifdef __cplusplus
extern "C" {
#endif

/* This instance's files (bt_paths.h): the default instance's are the paths of the single-adapter
 * Hub; a test can give its own by defining the name first */
#ifndef PID_FILE
#define PID_FILE            bt_path(BT_P_PID)
#endif
#ifndef STATUS_FILE
#define STATUS_FILE         bt_path(BT_P_STATUS)
#endif
#ifndef LOG_FILE
#define LOG_FILE            bt_path(BT_P_LOG)
#endif
#define DAEMON_PORT         8089
#ifndef BT_EVENT_FILE
#define BT_EVENT_FILE       bt_path(BT_P_EVENTS)
#endif
#define MAP_FILE            "/data/harmony/bt_remote_map.json"
#define CURRENT_ACT_FILE    "/data/harmony/current_activity"
#ifndef TARGET_FILE
#define TARGET_FILE         bt_path(BT_P_TARGET)
#endif
#ifndef TLV_DB_PATH
#define TLV_DB_PATH         bt_path(BT_P_TLV_DB)
#endif
#define DEBUG_LOG_CONFIG    "/data/harmony/debug_logging.conf"
#define BT_DEBUG_FLAG       "/data/harmony/bt_remote_debug"

#ifndef CMD_FILE
#define CMD_FILE            bt_path(BT_P_CMD_FILE)
#endif
#ifndef CMD_SOCK
#define CMD_SOCK            bt_path(BT_P_CMD_SOCK) /* HUB_BTSTACK_SOCK (../bt_sockets.h) for the default */
#endif
#ifndef SCAN_RESULT_FILE
#define SCAN_RESULT_FILE    bt_path(BT_P_SCAN)
#endif
#ifndef BTHID_FIFO
#define BTHID_FIFO          bt_path(BT_P_BTHID_FIFO)
#endif
#ifndef BTHID_STATUS_FILE
#define BTHID_STATUS_FILE   bt_path(BT_P_BTHID_STATUS)
#endif
/* "AA:BB:CC:DD:EE:FF ps3" per host paired with a profile other than the keyboard */
#ifndef BT_PROFILES_FILE
#define BT_PROFILES_FILE    bt_path(BT_P_PROFILES)
#endif
#ifndef HOST_TARGET_FILE
#define HOST_TARGET_FILE    bt_path(BT_P_HOST_TARGET)
#endif
#ifndef BT_HOSTS_UP_FILE
#define BT_HOSTS_UP_FILE    bt_path(BT_P_HOSTS_UP)
#endif
#ifndef BT_PENDING_PAIR_FILE
#define BT_PENDING_PAIR_FILE bt_path(BT_P_PENDING_PAIR)
#endif
#ifndef BT_BD_ADDR_FILE
#define BT_BD_ADDR_FILE     bt_path(BT_P_BD_ADDR)
#endif
#ifndef KEY_TRACE_LOG
#define KEY_TRACE_LOG       bt_path(BT_P_KEY_TRACE)
#endif
#define LOG_MAX_BYTES       65536

#define TLV_TAG_HOGD ((((uint32_t)'H') << 24) | (((uint32_t)'O') << 16) | (((uint32_t)'G') << 8) | 'D')
#define TLV_TAG_HIDR ((((uint32_t)'H') << 24) | (((uint32_t)'I') << 16) | (((uint32_t)'D') << 8) | 'R')

typedef struct {
    bd_addr_t addr;
    bd_addr_type_t addr_type;
} le_device_addr_t;

typedef enum {
    APP_IDLE = 0,
    APP_W4_WORKING,
    APP_SCANNING,
    APP_CONNECTING,
    APP_ENCRYPTING,
    APP_W4_HIDS,
    APP_READY
} app_state_t;

#define MAX_HOST_CONNS 4
typedef struct {
    uint16_t hid_cid;
    hci_con_handle_t acl_handle;
    bd_addr_t addr;
    bool connected;
    /* Disconnect requested by the user (web UI / API): no auto-reconnect to this host until a key
     * for it, connect_host, an activity start, or the host connecting by itself */
    bool manual_disconnect;
    char name[64];
    /* BT_PROFILE_* (bt_ps3.h): what the host paired the Hub as, so what its reports look like */
    uint8_t profile;
    /* BT_PAGE_* (bt_pages.h) of a keyboard-profile host: the pages switched on, and the pages
     * of the record it paired with (what its descriptor has; 0 = every page). Only a page in
     * both is sent; a key of another page is translated or dropped (host_pages_effective). */
    uint8_t pages;
    uint8_t paired_pages;
    /* The device state's bt_link source (hub_daemon, docs/API.md 13.2): the Hub asked for the
     * close now running (disconnect_host, pairing mode), why the last link ended (BT_LINK_END_*,
     * bt_status_json.h) and when (CLOCK_MONOTONIC ms of the last link up or end) */
    bool hub_close;
    uint8_t link_end;
    uint64_t link_ms;
    /* When the Hub stops trying to connect it (connect_host <addr> <seconds>, CLOCK_MONOTONIC ms);
     * 0 = no limit; try_secs is the last limit asked for, which a key after its end starts anew */
    uint64_t try_until_ms;
    unsigned long try_secs;
} host_conn_t;

#define MAX_HOST_RECONNECT_ATTEMPTS 25

/* Shared Globals */
extern app_state_t app_state;
/* hci_init has run: before it BTstack has no hci_stack, and hci_get_state() reads through NULL */
extern bool g_hci_inited;
extern le_device_addr_t remote_device;
extern hci_con_handle_t connection_handle;
extern uint16_t hids_cid;
extern hid_protocol_mode_t protocol_mode;
extern uint8_t hid_descriptor_storage[1000];

extern btstack_timer_source_t reconnect_timer;
extern btstack_tlv_posix_t tlv_context;
extern const btstack_tlv_t * tlv_impl;

extern btstack_packet_callback_registration_t hci_event_callback_registration;
extern btstack_packet_callback_registration_t sm_event_callback_registration;
extern gatt_client_notification_t gatt_notification_listener;

extern host_conn_t g_hosts[MAX_HOST_CONNS];
extern int g_active_host_idx;
extern uint16_t g_host_hid_cid;
extern bd_addr_t g_host_addr;
extern bool g_host_connected;
extern bool g_host_pairing;
/* BT_PROFILE_* the current pairing session offers (pair_host_on profile=...) */
extern uint8_t g_pairing_profile;
/* BT_PAGE_* the current pairing session offers (pair_host_on pages=...) */
extern uint8_t g_pairing_pages;
extern bool g_pairing_new_key_valid;
extern bd_addr_t g_pairing_new_key_addr;
extern char g_host_name[64];
extern uint8_t hid_service_buffer[1024];
extern uint8_t device_id_sdp_service_buffer[512];
extern int g_bthid_fifo_fd;
extern unsigned long g_keys_sent;

extern btstack_timer_source_t g_host_reconnect_timer;
extern bool g_host_reconnect_active;
extern int g_host_reconnect_attempts;
extern bd_addr_t g_host_reconnect_target;
extern bool g_host_connecting;
extern time_t g_host_connecting_start;
extern char g_pending_wake_btn[64];
extern time_t g_pending_wake_time;

extern const uint8_t hid_descriptor_composite[];
extern const size_t hid_descriptor_composite_len;

extern char g_last_btn[64];
extern time_t g_last_seen;
extern volatile sig_atomic_t g_running;

/* Common Functions */
bool is_debug_log_enabled(void);
void log_msg(const char *msg);
void hub_bt_log_debug(const char *msg);
int parse_bd_addr(const char *str, bd_addr_t addr);
int bt_tlv_store_if_changed(uint32_t tag, const uint8_t *value, uint32_t len);
int is_null_bd_addr(const bd_addr_t addr);

#ifdef __cplusplus
}
#endif

#endif /* HARMONY_BT_STATE_H */
