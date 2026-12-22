/* config_push_worker(): the order of the devices a remote gets (docs/API.md 7.6 "deviceOrder").
 * 20 devices "1".."20" in devices.json, each with one command "Cmd<id>"; activity 10 uses
 * 2, 5, 18 and 7 (deviceIds), and 5 and 18 have a power-on delay (Warmup steps).
 * - Slot 1 (a remote with RF_CAP_ACT_UI_OPTS): the map's "deviceOrder" is
 *   ["18", "3", "nope", "3", 5]: 18, 3 and 5 come first, the unknown id and the second 3 are
 *   skipped, the number 5 names device "5", the rest follow in devices.json's order. Activity 10's
 *   "deviceOrder" ["7", "18"] puts 7 and 18 first on its screen, then 2 and 5 (deviceIds' order).
 *   The device list, the device commands, the activity's devices and the Warmup steps all give
 *   the device's place in this order.
 * - Slot 2 (an older remote, first 16 devices): "deviceOrder" ["20", "19"]: 20 and 19, then 1..14.
 *   Device 18 is past its 16, so activity 10 shows 2, 5 and 7, and has no Warmup step (all or
 *   none: the remote cannot tell whether 18 is on).
 * - Slot 1 again without any "deviceOrder": devices.json's order and deviceIds' order, as before.
 * Same harness as test_rf_push_ui_opts.c: the real hub_rf sources, /dev/rfspi a socket pair, a
 * radio thread that ACKs every frame. */
#undef main
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>
#include <sys/socket.h>

#include "rf_state.h"
#include "rf_spi.h"
#include "rf_config_push.h"

#define MAX_FRAMES 2048

typedef struct {
    uint8_t type;
    uint8_t p[25];
} frame_t;

static int s_radio_fd = -1;
static volatile int s_stop;
static frame_t s_frames[3][MAX_FRAMES];
static int s_frame_count[3];

static void *radio_worker(void *arg) {
    (void)arg;
    uint8_t buf[64];
    while (!s_stop) {
        ssize_t n = recv(s_radio_fd, buf, sizeof(buf), 0);
        if (n <= 0) break;
        if (n >= 30 && buf[0] == 0x12) {
            int slot = buf[1] & 0x0F;
            if (slot >= 1 && slot <= 2 && s_frame_count[slot] < MAX_FRAMES) {
                frame_t *fr = &s_frames[slot][s_frame_count[slot]++];
                fr->type = buf[3];
                memcpy(fr->p, &buf[5], 25);
            }
            rf_signal_ack(buf[2] & 0x0F, 0, NULL);
        }
    }
    return NULL;
}

static void write_file(const char *path, const char *text) {
    FILE *f = fopen(path, "w");
    if (!f) { perror(path); exit(1); }
    fputs(text, f);
    fclose(f);
}

static void run_push(void) {
    memset(s_frame_count, 0, sizeof(s_frame_count));
    s_stop = 0;
    int sv[2];
    if (socketpair(AF_UNIX, SOCK_SEQPACKET, 0, sv) != 0) { perror("socketpair"); exit(1); }
    g_rf_fd = sv[0];
    s_radio_fd = sv[1];
    pthread_t th;
    pthread_create(&th, NULL, radio_worker, NULL);
    config_push_worker(NULL);
    s_stop = 1;
    shutdown(sv[0], SHUT_RDWR);
    pthread_join(th, NULL);
    close(sv[0]);
    close(sv[1]);
}

static int s_fail;
#define CHECK(cond, msg) do { if (!(cond)) { printf("[-] %s\n", msg); s_fail = 1; } else printf("[+] %s\n", msg); } while (0)

/* The device ids of the device list sent to slot, in its order, as "a,b,c" */
static void device_list(int slot, char *out, size_t len) {
    out[0] = '\0';
    for (int i = 0; i < s_frame_count[slot]; i++) {
        const frame_t *fr = &s_frames[slot][i];
        if (fr->type != RF_MSG_DEVICE_LIST_CHUNK) continue;
        char id[5] = {0};
        memcpy(id, &fr->p[3], 4);
        size_t used = strlen(out);
        snprintf(out + used, len - used, "%s%s", used ? "," : "", id);
    }
}

/* The id the slot's device list has at index idx, "" when none */
static const char *device_at(int slot, int idx) {
    static char id[5];
    id[0] = '\0';
    for (int i = 0; i < s_frame_count[slot]; i++) {
        const frame_t *fr = &s_frames[slot][i];
        if (fr->type == RF_MSG_DEVICE_LIST_CHUNK && fr->p[0] == idx) {
            memcpy(id, &fr->p[3], 4);
            id[4] = '\0';
        }
    }
    return id;
}

/* The ids of the activity's devices sent to slot (first RF_MSG_ACT_DEVICES_CHUNK of activity
   index act), through the slot's device list, as "a,b,c" */
static void activity_devices(int slot, int act, char *out, size_t len) {
    out[0] = '\0';
    for (int i = 0; i < s_frame_count[slot]; i++) {
        const frame_t *fr = &s_frames[slot][i];
        if (fr->type != RF_MSG_ACT_DEVICES_CHUNK || fr->p[0] != act || (fr->p[2] & 0x80)) continue;
        for (int k = 0; k < (fr->p[2] & 0x7F); k++) {
            size_t used = strlen(out);
            snprintf(out + used, len - used, "%s%s", used ? "," : "", device_at(slot, fr->p[3 + k]));
        }
        return;
    }
}

/* Every device command frame names the command of the device at its index: "Cmd<id>" */
static int commands_follow_list(int slot, int *count) {
    *count = 0;
    for (int i = 0; i < s_frame_count[slot]; i++) {
        const frame_t *fr = &s_frames[slot][i];
        if (fr->type != RF_MSG_DEVICE_CMD_CHUNK) continue;
        char want[16];
        snprintf(want, sizeof(want), "Cmd%s", device_at(slot, fr->p[0]));
        if (strcmp((const char *)&fr->p[3], want) != 0) {
            printf("    slot %d: command '%s' at device index %d (%s)\n", slot, (const char *)&fr->p[3], fr->p[0],
                   device_at(slot, fr->p[0]));
            return 0;
        }
        (*count)++;
    }
    return 1;
}

/* The ids of the Warmup steps' devices sent to slot, through its device list, as "a,b" */
static void warmup_devices(int slot, char *out, size_t len) {
    out[0] = '\0';
    for (int i = 0; i < s_frame_count[slot]; i++) {
        const frame_t *fr = &s_frames[slot][i];
        if (fr->type != RF_MSG_STEP_LIST_CHUNK || strncmp((const char *)&fr->p[14], "Warmup", 7) != 0) continue;
        size_t used = strlen(out);
        snprintf(out + used, len - used, "%s%s", used ? "," : "",
                 fr->p[21] ? device_at(slot, fr->p[21] - 1) : "?");
    }
}

int main(void) {
    char devs[8192] = "{\"devices\": [";
    for (int d = 1; d <= 20; d++) {
        char one[160];
        snprintf(one, sizeof(one), "%s{\"id\": \"%d\", \"name\": \"Dev%d\", \"powerOnDelay\": %d, \"commands\": [\"Cmd%d\"]}",
                 d > 1 ? "," : "", d, d, d == 5 ? 4000 : d == 18 ? 2000 : 0, d);
        strcat(devs, one);
    }
    strcat(devs, "]}");
    write_file("/data/harmony/config/devices.json", devs);
    write_file("/data/harmony/config/activities.json",
               "{\"activities\": [{\"id\": \"10\", \"name\": \"Watch\", \"deviceIds\": [\"2\", \"5\", 18, \"7\"]}]}");
    write_file("/data/harmony/remote_slot1_map.json",
               "{\"deviceOrder\": [\"18\", \"3\", \"nope\", \"3\", 5],"
               " \"activities\": {\"10\": {\"deviceOrder\": [\"7\", \"18\"]}}, \"devices\": {}}");
    write_file("/data/harmony/remote_slot2_map.json",
               "{\"deviceOrder\": [\"20\", \"19\"], \"activities\": {}, \"devices\": {}}");

    for (int i = 0; i < 2; i++) {
        g_paired_remotes[i].slot = (uint8_t)(i + 1);
        g_paired_remotes[i].active = true;
        g_paired_remotes[i].heard = true;
        g_paired_remotes[i].model = REMOTE_MODEL_JUNIPER;
        g_paired_remotes[i].equad_id = RF_EQUAD_JUNIPER;
    }
    uint16_t base = RF_CAP_ACT_DEVICES | RF_CAP_LONG_NAMES | RF_CAP_DEVICE_CMDS | RF_CAP_SWITCH_START;
    g_remote_versions[0].caps = base | RF_CAP_ACT_UI_OPTS; /* slot 1: up to 32 devices */
    g_remote_versions[1].caps = base;                      /* slot 2: the first 16 */
    g_has_paired_device = true;
    g_remote_slot = 1;
    g_config_version = 7;

    run_push();

    char got[256];
    int cmds = 0;
    device_list(1, got, sizeof(got));
    CHECK(strcmp(got, "18,3,5,1,2,4,6,7,8,9,10,11,12,13,14,15,16,17,19,20") == 0,
          "slot 1: the map's order first (an unknown id, a repeat skipped; a number names its device), then devices.json's");
    if (strcmp(got, "18,3,5,1,2,4,6,7,8,9,10,11,12,13,14,15,16,17,19,20") != 0) printf("    got %s\n", got);
    CHECK(commands_follow_list(1, &cmds) && cmds == 20, "slot 1: each device's commands under its place in that order");
    activity_devices(1, 0, got, sizeof(got));
    CHECK(strcmp(got, "7,18,2,5") == 0, "slot 1: the activity's own order first (7, 18), then its deviceIds (2, 5)");
    if (strcmp(got, "7,18,2,5") != 0) printf("    got %s\n", got);
    warmup_devices(1, got, sizeof(got));
    CHECK(strcmp(got, "5,18") == 0, "slot 1: the Warmup steps name devices 5 and 18 (longest first) by their place");
    if (strcmp(got, "5,18") != 0) printf("    got %s\n", got);

    device_list(2, got, sizeof(got));
    CHECK(strcmp(got, "20,19,1,2,3,4,5,6,7,8,9,10,11,12,13,14") == 0,
          "slot 2 (older remote): its own order, cut at 16 after it");
    if (strcmp(got, "20,19,1,2,3,4,5,6,7,8,9,10,11,12,13,14") != 0) printf("    got %s\n", got);
    CHECK(commands_follow_list(2, &cmds) && cmds == 16, "slot 2: the commands of its 16 devices, by their place");
    activity_devices(2, 0, got, sizeof(got));
    CHECK(strcmp(got, "2,5,7") == 0, "slot 2: the activity's devices in deviceIds' order, without 18 (past its 16)");
    if (strcmp(got, "2,5,7") != 0) printf("    got %s\n", got);
    warmup_devices(2, got, sizeof(got));
    CHECK(got[0] == '\0', "slot 2: no Warmup step, as device 18 is not on this remote");

    /* No order anywhere: as before this change */
    write_file("/data/harmony/remote_slot1_map.json", "{\"activities\": {}, \"devices\": {}}");
    write_file("/data/harmony/remote_slot2_map.json", "{\"activities\": {}, \"devices\": {}}");
    run_push();
    device_list(1, got, sizeof(got));
    CHECK(strcmp(got, "1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20") == 0,
          "no deviceOrder: devices.json's order");
    activity_devices(1, 0, got, sizeof(got));
    CHECK(strcmp(got, "2,5,18,7") == 0, "no deviceOrder: the activity's deviceIds order");
    warmup_devices(1, got, sizeof(got));
    CHECK(strcmp(got, "5,18") == 0, "no deviceOrder: the same Warmup devices");

    if (s_fail) {
        printf("[-] test_rf_push_device_scopes FAILED\n");
        return 1;
    }
    printf("[+] test_rf_push_device_scopes passed\n");
    return 0;
}
