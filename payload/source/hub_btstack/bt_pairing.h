#ifndef HARMONY_BT_PAIRING_H
#define HARMONY_BT_PAIRING_H

#include "bt_state.h"
#include "bt_reconnect_queue.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    bd_addr_t addr;
    uint8_t addr_type;
    char name[64];
    int8_t rssi;
} discovered_remote_t;

#ifndef MAX_DISCOVERED
#define MAX_DISCOVERED 16
#endif
extern discovered_remote_t g_discovered[MAX_DISCOVERED];
extern int g_discovered_count;
extern bool g_user_scan_active;
extern time_t g_user_scan_end;

uint16_t get_target_host_hid_cid(void);
/* BT_PROFILE_* of the host get_target_host_hid_cid() names (keyboard when none) */
uint8_t target_host_profile(void);
/* BT_PAGE_* that host gets: the pages switched on that its record has (every page when none) */
uint8_t target_host_pages(void);
uint8_t host_pages_effective(const host_conn_t *h);
/* The profile a host paired with, kept in BT_PROFILES_FILE (keyboard with every page: no line;
 * a keyboard with fewer pages: its pages, "kbd+media") */
uint8_t host_profile_load(const bd_addr_t addr);
/* The pages switched on (within the paired ones), and the pages of the record it paired with */
uint8_t host_pages_load(const bd_addr_t addr);
uint8_t host_paired_pages_load(const bd_addr_t addr);
/* Saves the profile with every page */
void host_profile_save(const bd_addr_t addr, uint8_t profile);
void host_mode_save(const bd_addr_t addr, uint8_t profile, uint8_t paired, uint8_t pages);
bool is_any_host_connected(void);
bool is_host_connected(const bd_addr_t addr);
bool all_known_hosts_connected(void);
/* Resolve only this activity member, or the first BT device when device_id is NULL. */
bool activity_device_host(const char *act_id, const char *device_id, bd_addr_t out);
bool get_activity_host_target(const char *act_id, bd_addr_t out);
/* Per-host "disconnect requested" flag; a null address applies to every known host */
bool host_manual_disconnect(const bd_addr_t addr);
void set_host_manual_disconnect(const bd_addr_t addr, bool on);
/* Host to reconnect after a drop: the current target host, else the pinned one */
bool get_reconnect_target(bd_addr_t out);
host_conn_t * register_host_target(const bd_addr_t addr, const char *name);
void update_bthid_status(void);
void update_status(const char *state_str);
int get_pinned_target(bd_addr_t addr);
int get_pinned_host_target(bd_addr_t addr);
/* Hand a device-to-host link to hub_daemon (it owns devices.json); kept and sent again until it
 * answers */
void link_bt_device_to_addr(const char *dev_id, const char *addr_str);
/* Remove a classic host: link key, link, host table entry, reconnects, kept key, waiting links */
void forget_classic_host(const bd_addr_t addr);
/* A link event for the device state (bt_link, docs/API.md 13.2): end is BT_LINK_END_NONE for a
 * link that came up, else why it ended (bt_status_json.h). Stamps the time, clears hub_close. */
void host_note_link(host_conn_t *h, uint8_t end);
/* The Hub closes this host's HID channel itself (disconnect_host, pairing mode): its close event
 * then counts as closed by the Hub, not by the host */
void host_close_by_hub(host_conn_t *h);
/* The link events bt_main.c's packet handler gives the device state: the HID channel opened, the
 * HID channel closed (by the host, or by the Hub when it asked), the ACL link dropped without a
 * HID close first (only for a connected host), an outgoing HID open failed (a refused attempt
 * does not replace a host or Hub close) */
void host_link_up(host_conn_t *h);
void host_link_hid_closed(host_conn_t *h);
void host_link_acl_dropped(host_conn_t *h, uint8_t reason);
void host_link_open_failed(host_conn_t *h, uint8_t status);
/* An outgoing HID connection failed or was cancelled; reconnects only a host still in the table */
void host_open_failed(const bd_addr_t conn_addr, uint16_t cid, uint8_t status);
/* A host's link closed: the host keys go to is connected again while an activity runs */
void host_closed_reconnect(void);
/* An ACL link whose HID channel closed first ended. A host of the running activity that went away
 * without closing it (it restarted, or lost its power) is connected again, also when keys go to
 * another host now. One that closed it is not (a TV that switches off, for example), nor one whose
 * device does not reconnect by itself. */
void host_link_lost(hci_con_handle_t handle, uint8_t reason);
void init_known_hosts(void);
void try_connect_host_addr(const bd_addr_t addr);
/* The attempt to this host is over (its HID channel opened or failed): when its own records were
 * served for it, the keyboard with every page is served again (outside pairing mode) */
void bt_host_sdp_done(const bd_addr_t addr);
void try_connect_host(void);
/* The attempts to connect this host, which gets an entry in the host table, end after secs seconds
 * (0: no limit) */
void host_try_limit(const bd_addr_t addr, unsigned long secs);
/* A new request for this host: a limit that has passed no longer counts */
void host_try_renew(const bd_addr_t addr);
void start_host_reconnect(const bd_addr_t target, int max_attempts);
/* Explicit user-initiated connect/test: bypasses the PowerOff suppression. */
void start_host_reconnect_forced(const bd_addr_t target, int max_attempts);
void stop_host_reconnect(void);
/* The next host waiting for a reconnect (queued by a replaced loop, a request before the
 * controller was ready, or the restart restore) gets its turn when no loop runs */
void host_reconnect_next(void);
/* At start: read the hosts connected before this hub_btstack started (/tmp) ... */
void bt_hosts_load_before_restart(void);
/* ... and queue them once the controller is ready */
void bt_hosts_restore_after_start(void);
void hog_start_scan(void);
void hog_connect(void);
/* Drop the pinned BLE remote: disconnect, delete the target file, its LE bond and the HOGD tag */
void forget_ble_remote(void);
void hog_start_connect(void);
void schedule_reconnect(uint32_t delay_ms);
void start_user_scan(void);
void stop_user_scan(void);
void start_user_pair(const char *addr_str);
void write_scan_results(bool scanning);

#ifdef __cplusplus
}
#endif

#endif /* HARMONY_BT_PAIRING_H */
