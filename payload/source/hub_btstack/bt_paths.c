#include "bt_paths.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include "../bt_adapters.h"
#include "../bt_sockets.h"

static const char *const s_btp_legacy[BT_P_COUNT] = {
    [BT_P_PID] = BT_LEGACY_PID_FILE,
    [BT_P_STATUS] = BT_LEGACY_STATUS_FILE,
    [BT_P_LOG] = BT_LEGACY_LOG_FILE,
    [BT_P_EVENTS] = BT_LEGACY_EVENT_FILE,
    [BT_P_CMD_FILE] = BT_LEGACY_CMD_FILE,
    [BT_P_CMD_SOCK] = HUB_BTSTACK_SOCK,
    [BT_P_SCAN] = BT_LEGACY_SCAN_FILE,
    [BT_P_BTHID_FIFO] = BT_LEGACY_BTHID_FIFO,
    [BT_P_BTHID_STATUS] = BT_LEGACY_BTHID_STATUS,
    [BT_P_HOSTS_UP] = BT_LEGACY_HOSTS_UP_FILE,
    [BT_P_PENDING_PAIR] = BT_LEGACY_PENDING_PAIR,
    [BT_P_KEY_TRACE] = BT_LEGACY_KEY_TRACE_LOG,
    [BT_P_TARGET] = BT_LEGACY_TARGET_FILE,
    [BT_P_TLV_DB] = BT_LEGACY_TLV_DB,
    [BT_P_PROFILES] = BT_LEGACY_PROFILES_FILE,
    [BT_P_HOST_TARGET] = BT_LEGACY_HOST_TARGET,
    [BT_P_BD_ADDR] = BT_LEGACY_BD_ADDR_FILE,
    [BT_P_CLASSIC_INPUT] = BT_LEGACY_CLASSIC_INPUT,
};

/* sun_path is 108 bytes: every path stays well below that */
static char s_btp_paths[BT_P_COUNT][96];
static int s_btp_named; /* 0: the default instance, s_btp_legacy as is */
static char s_btp_instance[BT_ADAPTER_ID_MAX + 1] = BT_INSTANCE_DEFAULT;

const char *bt_path(bt_path_id_t id) {
    if ((int)id < 0 || id >= BT_P_COUNT) return "";
    return s_btp_named ? s_btp_paths[id] : s_btp_legacy[id];
}

int bt_paths_set_instance(const char *id) {
    if (bt_instance_is_default(id)) {
        s_btp_named = 0;
        snprintf(s_btp_instance, sizeof(s_btp_instance), "%s", BT_INSTANCE_DEFAULT);
        return 0;
    }
    if (!bt_adapter_id_valid(id)) return -1;
    char paths[BT_P_COUNT][96];
    for (int i = 0; i < BT_P_COUNT; i++) {
        if (bt_instance_path(paths[i], sizeof(paths[i]), id, s_btp_legacy[i]) != 0) return -1;
    }
    memcpy(s_btp_paths, paths, sizeof(s_btp_paths));
    snprintf(s_btp_instance, sizeof(s_btp_instance), "%s", id);
    s_btp_named = 1;
    return 0;
}

const char *bt_paths_instance(void) {
    return s_btp_instance;
}

int bt_paths_make_dirs(void) {
    if (!s_btp_named) return 0;
    char dir[64];
    snprintf(dir, sizeof(dir), "%s", BT_INSTANCE_DATA_DIR);
    if (mkdir(dir, 0755) != 0 && errno != EEXIST) return -1;
    snprintf(dir, sizeof(dir), "%s%s", BT_INSTANCE_DATA_DIR, s_btp_instance);
    if (mkdir(dir, 0755) != 0 && errno != EEXIST) return -1;
    return 0;
}
