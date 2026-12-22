#include "bt_state.h"
#include "bt_paths.h"

app_state_t app_state = APP_IDLE;
le_device_addr_t remote_device;
hci_con_handle_t connection_handle = HCI_CON_HANDLE_INVALID;
uint16_t hids_cid = 0;
hid_protocol_mode_t protocol_mode = HID_PROTOCOL_MODE_REPORT;
uint8_t hid_descriptor_storage[1000];

btstack_timer_source_t reconnect_timer;
btstack_tlv_posix_t tlv_context;
const btstack_tlv_t * tlv_impl = NULL;

btstack_packet_callback_registration_t hci_event_callback_registration;
btstack_packet_callback_registration_t sm_event_callback_registration;
gatt_client_notification_t gatt_notification_listener;

host_conn_t g_hosts[MAX_HOST_CONNS];
int g_active_host_idx = -1;  /* no target host chosen yet */
uint16_t g_host_hid_cid = 0;
bd_addr_t g_host_addr;
bool g_host_connected = false;
bool g_host_pairing = false;
uint8_t g_pairing_profile = 0; /* BT_PROFILE_KEYBOARD */
uint8_t g_pairing_pages = BT_PAGES_ALL;
bool g_pairing_new_key_valid = false;
bd_addr_t g_pairing_new_key_addr;
char g_host_name[64] = "Harmony Keyboard";
uint8_t hid_service_buffer[1024];
uint8_t device_id_sdp_service_buffer[512];
int g_bthid_fifo_fd = -1;
unsigned long g_keys_sent = 0;

btstack_timer_source_t g_host_reconnect_timer;
bool g_host_reconnect_active = false;
int g_host_reconnect_attempts = 0;
bd_addr_t g_host_reconnect_target;
bool g_host_connecting = false;
time_t g_host_connecting_start = 0;
char g_pending_wake_btn[64] = {0};
time_t g_pending_wake_time = 0;

char g_last_btn[64] = "";
time_t g_last_seen = 0;
bool g_hci_inited = false;
volatile sig_atomic_t g_running = 1;

/* hid_descriptor_composite: in bt_pages.c, which serves it whole or in parts */

bool is_debug_log_enabled(void) {
    return (access(DEBUG_LOG_CONFIG, F_OK) == 0 || access(BT_DEBUG_FLAG, F_OK) == 0);
}

void log_msg(const char *msg) {
    struct stat lst;
    if (stat(LOG_FILE, &lst) == 0 && lst.st_size > LOG_MAX_BYTES) {
        char old[128];
        rename(LOG_FILE, bt_path_ext(old, sizeof(old), LOG_FILE, ".old"));
    }
    FILE *f = fopen(LOG_FILE, "a");
    if (f) {
        time_t now = time(NULL);
        struct tm *tm_info = localtime(&now);
        char tmbuf[32];
        strftime(tmbuf, sizeof(tmbuf), "%Y-%m-%d %H:%M:%S", tm_info);
        fprintf(f, "%s %s\n", tmbuf, msg);
        fclose(f);
    }
}

void hub_bt_log_debug(const char *msg) {
    if (is_debug_log_enabled()) {
        log_msg(msg);
    }
}

static int hex_nibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* "XX:XX:XX:XX:XX:XX" exactly (two hex digits per byte), then the end of the string or white
 * space. sscanf("%02x:...") also took one-digit bytes, leading blanks and any text after the
 * sixth byte, so a mistyped address could still name a host. */
int parse_bd_addr(const char *str, bd_addr_t addr) {
    if (!str) return 0;
    for (int i = 0; i < 17; i++) {
        if (i % 3 == 2) {
            if (str[i] != ':') return 0;
        } else if (hex_nibble(str[i]) < 0) {
            return 0;
        }
    }
    if (str[17] != '\0' && !isspace((unsigned char)str[17])) return 0;
    for (int i = 0; i < 6; i++) addr[i] = (uint8_t)(hex_nibble(str[i * 3]) << 4 | hex_nibble(str[i * 3 + 1]));
    return 1;
}

/* BTstack's file store appends a record for every store_tag(), also for the value it already
 * holds, and never compacts the file: store a tag only when its value changes */
int bt_tlv_store_if_changed(uint32_t tag, const uint8_t *value, uint32_t len) {
    if (!tlv_impl || !value || len == 0 || len > 64) return -1;
    uint8_t cur[64];
    int have = tlv_impl->get_tag(&tlv_context, tag, cur, sizeof(cur));
    if (have == (int)len && memcmp(cur, value, len) == 0) return 0;
    return tlv_impl->store_tag(&tlv_context, tag, value, len);
}

int is_null_bd_addr(const bd_addr_t addr) {
    return (addr[0] == 0 && addr[1] == 0 && addr[2] == 0 &&
            addr[3] == 0 && addr[4] == 0 && addr[5] == 0);
}
