#ifndef HARMONY_BT_PATHS_H
#define HARMONY_BT_PATHS_H

/*
 * The files of this hub_btstack instance (one per Bluetooth adapter, ../bt_adapters.h). The
 * default instance uses the paths below as they are; another one gets its own copy of each
 * (bt_instance_path: /tmp/hub_btstack-usb1.sock, /data/harmony/bt/usb1/btstack_keys.tlv). Files
 * every instance shares (config/devices.json, bt_remote_map.json, debug flags) are not here.
 * No BTstack dependency: the tests build it with the sources they include.
 */

#define BT_LEGACY_PID_FILE        "/tmp/hub_btstack.pid"
#define BT_LEGACY_STATUS_FILE     "/tmp/hub_btstack_status.json"
#define BT_LEGACY_LOG_FILE        "/tmp/hub-btstack.log"
#define BT_LEGACY_EVENT_FILE      "/tmp/bt_remote_events.log"
#define BT_LEGACY_CMD_FILE        "/tmp/hub_btstack_cmd"
#define BT_LEGACY_SCAN_FILE       "/tmp/hub_btstack_scan.json"
#define BT_LEGACY_BTHID_FIFO      "/tmp/bthid_input"
#define BT_LEGACY_BTHID_STATUS    "/tmp/bthid_status"
#define BT_LEGACY_HOSTS_UP_FILE   "/tmp/hub_btstack_hosts_up"
#define BT_LEGACY_PENDING_PAIR    "/tmp/bt_pending_pair_device"
#define BT_LEGACY_KEY_TRACE_LOG   "/tmp/key_trace.log"
#define BT_LEGACY_TARGET_FILE     "/data/harmony/bt_remote_target"
#define BT_LEGACY_TLV_DB          "/data/harmony/btstack_keys.tlv"
#define BT_LEGACY_PROFILES_FILE   "/data/harmony/bt_host_profiles"
#define BT_LEGACY_HOST_TARGET     "/data/harmony/bthid_host_target"
#define BT_LEGACY_BD_ADDR_FILE    "/data/harmony/bt_bd_addr.conf"
#define BT_LEGACY_CLASSIC_INPUT   "/data/harmony/bt_classic_input"
/* CMD_SOCK: HUB_BTSTACK_SOCK of ../bt_sockets.h */

typedef enum {
    BT_P_PID = 0,
    BT_P_STATUS,
    BT_P_LOG,
    BT_P_EVENTS,
    BT_P_CMD_FILE,
    BT_P_CMD_SOCK,
    BT_P_SCAN,
    BT_P_BTHID_FIFO,
    BT_P_BTHID_STATUS,
    BT_P_HOSTS_UP,
    BT_P_PENDING_PAIR,
    BT_P_KEY_TRACE,
    BT_P_TARGET,
    BT_P_TLV_DB,
    BT_P_PROFILES,
    BT_P_HOST_TARGET,
    BT_P_BD_ADDR,
    BT_P_CLASSIC_INPUT,
    BT_P_COUNT
} bt_path_id_t;

/* This instance's path of one file; the default instance's until bt_paths_set_instance */
const char *bt_path(bt_path_id_t id);
/* The paths of instance id (NULL, "" or "default": the default paths). 0, or -1 when the id is
 * not valid (the paths are then left as they were) */
int bt_paths_set_instance(const char *id);
/* "default" or the id given to bt_paths_set_instance */
const char *bt_paths_instance(void);
/* Creates the instance's own data directory (/data/harmony/bt/<id>); nothing for the default */
int bt_paths_make_dirs(void);

/* path followed by ext (".new", ".1") in buf, for the files written aside and renamed */
#include <stdio.h>
static inline const char *bt_path_ext(char *buf, unsigned long n, const char *path, const char *ext) {
    snprintf(buf, n, "%s%s", path, ext);
    return buf;
}

#endif /* HARMONY_BT_PATHS_H */
