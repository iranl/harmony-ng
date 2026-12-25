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
 * - The targets of the reported command states (rf_cmdstate.h) follow that order too: slot 1 with
 *   RF_CAP_UI_STATE keeps, on flash, which button and which device row sends which command of a
 *   device with "stateSource" "ha": the row's device index is the place in this remote's order,
 *   buttons and favourites come before the rows when all together are more than fit, a device past
 *   the 32 the remote shows still counts for a button, a select option's button has none. None
 *   for a remote without the capability.
 *   After a push the remote does not acknowledge, every state goes again.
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
#include "rf_cmdstate.h"

#define MAX_FRAMES 4096

typedef struct {
    uint8_t type;
    uint8_t p[25];
} frame_t;

static int s_radio_fd = -1;
static volatile int s_stop;
static volatile int s_deaf; /* the remotes hear nothing: no ACK */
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
            if (!s_deaf) rf_signal_ack(buf[2] & 0x0F, 0, NULL);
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

static int s_sv[2];
static pthread_t s_radio_th;
static void radio_on(void) {
    memset(s_frame_count, 0, sizeof(s_frame_count));
    s_stop = 0;
    if (socketpair(AF_UNIX, SOCK_SEQPACKET, 0, s_sv) != 0) { perror("socketpair"); exit(1); }
    g_rf_fd = s_sv[0];
    s_radio_fd = s_sv[1];
    pthread_create(&s_radio_th, NULL, radio_worker, NULL);
}

static void radio_off(void) {
    s_stop = 1;
    shutdown(s_sv[0], SHUT_RDWR);
    pthread_join(s_radio_th, NULL);
    close(s_sv[0]);
    close(s_sv[1]);
}

static void run_push(void) {
    radio_on();
    config_push_worker(NULL);
    radio_off();
}

/* The items of the state frames slot 1 gets (and acknowledges) after one look at the state file */
static int states_sent(void) {
    radio_on();
    rf_cmdstate_poll();
    usleep(500000); /* the sender is a thread of its own */
    radio_off();
    int n = 0;
    for (int i = 0; i < s_frame_count[1]; i++) {
        if (s_frames[1][i].type == RF_MSG_UI_STATE) n += s_frames[1][i].p[1];
    }
    return n;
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

/* The targets kept for the slot, "" when there is no file; and how many lines */
static char s_targets[65536];
static int read_targets(int slot) {
    char path[96];
    snprintf(path, sizeof(path), "/data/harmony/rf_ui_targets_%d.txt", slot);
    s_targets[0] = '\0';
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    size_t n = fread(s_targets, 1, sizeof(s_targets) - 1, f);
    s_targets[n] = '\0';
    fclose(f);
    int lines = 0;
    for (const char *p = s_targets; *p; p++) lines += *p == '\n';
    return lines - 1; /* the version line */
}

/* The entry index the slot's button list has for label, -1 when none */
static int button_at(int slot, const char *label) {
    for (int i = 0; i < s_frame_count[slot]; i++) {
        const frame_t *fr = &s_frames[slot][i];
        if (fr->type == RF_MSG_BUTTON_LIST_CHUNK && strncmp((const char *)&fr->p[12], label, 12) == 0) return fr->p[0];
    }
    return -1;
}

static int has_target(int kind, int a, int b, const char *dev, const char *cmd) {
    char want[128];
    snprintf(want, sizeof(want), "\n%d %d %d\t%s\t%s\n", kind, a, b, dev, cmd);
    return strstr(s_targets, want) != NULL;
}

static void test_state_targets(void) {
    /* 34 devices (two more than a remote shows), 18, 19 and 34 with reported states */
    static char devs[65536];
    strcpy(devs, "{\"devices\": [");
    for (int d = 1; d <= 34; d++) {
        char one[512];
        snprintf(one, sizeof(one), "%s{\"id\": \"%d\", \"name\": \"Dev%d\"%s, \"commands\": ["
                 "{\"id\": \"c1\", \"name\": \"Cmd%d\"}, {\"id\": \"c2\", \"name\": \"New name\"},"
                 " {\"id\": \"c3\", \"name\": \"Scene\"}]}",
                 d > 1 ? "," : "", d, d, d == 18 || d == 19 || d == 34 ? ", \"stateSource\": \"ha\"" : "", d);
        strcat(devs, one);
    }
    strcat(devs, "]}");
    write_file("/data/harmony/config/devices.json", devs);
    const char *map =
        "{\"deviceOrder\": [\"18\", \"3\"], \"activities\": {\"10\": {\"favoritesEnabled\": true, \"screen_buttons\": ["
        "{\"label\": \"One\", \"deviceId\": \"18\", \"command\": \"Cmd18\"},"
        "{\"label\": \"Renamed\", \"deviceId\": \"18\", \"commandId\": \"c2\", \"command\": \"Old name\"},"
        "{\"label\": \"Case\", \"deviceId\": \"18\", \"command\": \"CMD18\"},"
        "{\"label\": \"Option\", \"deviceId\": \"18\", \"command\": \"Scene\", \"value\": \"Movie\"},"
        "{\"label\": \"Dimmed\", \"deviceId\": \"18\", \"command\": \"Scene\", \"value\": 0.5},"
        "{\"label\": \"Assumed\", \"deviceId\": \"3\", \"command\": \"Cmd3\"},"
        "{\"label\": \"Past\", \"deviceId\": \"34\", \"command\": \"Cmd34\"}],"
        " \"favorites\": [{\"label\": \"Fav\", \"deviceId\": \"19\", \"command\": \"Cmd19\"}]}},"
        " \"devices\": {\"3\": {\"screen_buttons\": [{\"label\": \"Lamp\", \"deviceId\": \"18\", \"command\": \"Cmd18\"},"
        " {\"label\": \"Own\", \"command\": \"Cmd3\"}]}}}";
    write_file("/data/harmony/remote_slot1_map.json", map);
    write_file("/data/harmony/remote_slot2_map.json", map);
    g_remote_versions[0].caps |= RF_CAP_UI_STATE;
    write_file("/data/harmony/rf_ui_targets_2.txt", "v1\n1 0 0\t18\tCmd18\n"); /* of an earlier remote */
    write_file("/data/harmony/test_cmd_state", "19\t2\t-1\tCmd19\n");
    rf_cmdstate_set_files("/data/harmony/test_cmd_state", "/data/harmony");
    run_push();
    int n = read_targets(1);
    char ver[16];
    snprintf(ver, sizeof(ver), "v%u\n", (unsigned)g_config_version);
    CHECK(strncmp(s_targets, ver, strlen(ver)) == 0, "targets: kept with the version of the config sent");
    int row18 = -1, row19 = -1, row3 = -1;
    for (int i = 0; i < 32; i++) {
        if (strcmp(device_at(1, i), "18") == 0) row18 = i;
        if (strcmp(device_at(1, i), "19") == 0) row19 = i;
        if (strcmp(device_at(1, i), "3") == 0) row3 = i;
    }
    CHECK(row18 == 0 && row3 == 1 && row19 == 18, "targets: 18 and 3 first, 19 at its new place");
    CHECK(has_target(2, row18, 0, "18", "Cmd18") && has_target(2, row19, 0, "19", "Cmd19"),
          "targets: a row belongs to the device at its place in the remote's order");
    char other[32];
    snprintf(other, sizeof(other), "\n2 %d ", 17); /* devices.json's place of 18 */
    CHECK(!strstr(s_targets, other), "targets: and to no other device's");
    CHECK(has_target(2, row3, 0, "18", "Cmd18") && !strstr(s_targets, "Cmd3\n"),
          "targets: a row of 3's page that sends to 18 shows 18's command, 3's own shows nothing");
    CHECK(has_target(1, button_at(1, "One"), 0, "18", "Cmd18"), "targets: an on-screen button");
    CHECK(has_target(1, button_at(1, "Renamed"), 0, "18", "New name"), "targets: a button by command id takes the command's name now");
    CHECK(has_target(1, button_at(1, "Case"), 0, "18", "Cmd18"), "targets: a name in other case is that command");
    CHECK(has_target(1, button_at(1, "Fav"), 0, "19", "Cmd19"), "targets: a favourite");
    CHECK(has_target(1, button_at(1, "Past"), 0, "34", "Cmd34"), "targets: a button of a device past the 32 on the remote");
    CHECK(button_at(1, "Option") >= 0 && !has_target(1, button_at(1, "Option"), 0, "18", "Scene") &&
          has_target(1, button_at(1, "Dimmed"), 0, "18", "Scene"),
          "targets: none for one option of a select, one for a fixed number");
    CHECK(n == 6 + 6 + 1, "targets: 6 buttons, 6 rows of 18 and 19, 1 of 3's page");
    if (n != 13) printf("    got %d:\n%s", n, s_targets);
    CHECK(read_targets(2) == 0 && s_targets[0] == '\0', "targets: none kept for a remote that does not draw them");

    /* The caller side of rf_cmdstate_push_failed(): the remote took part of a push that failed and
       loads its saved config again, with no state, so all of them go once more */
    g_remote_versions[0].config_version = g_config_version; /* as it reports */
    CHECK(states_sent() == 2, "states: the favourite and the row of Cmd19 after the push");
    CHECK(states_sent() == 0, "states: once only");
    s_deaf = 1;
    run_push();
    s_deaf = 0;
    g_paired_remotes[0].link_lost = false; /* heard again */
    int again = states_sent();
    CHECK(again == 13, "states: all again after a push without ACKs");
    if (again != 13) printf("    got %d\n", again);

    /* more rows than fit: the buttons keep their places */
    strcpy(devs, "{\"devices\": [");
    for (int d = 1; d <= 20; d++) {
        char one[1024];
        size_t len = (size_t)snprintf(one, sizeof(one), "%s{\"id\": \"%d\", \"name\": \"Dev%d\", \"stateSource\": \"ha\", \"commands\": [",
                                      d > 1 ? "," : "", d, d);
        for (int c = 0; c < 20; c++) len += (size_t)snprintf(one + len, sizeof(one) - len, "%s\"Cmd%d_%d\"", c ? "," : "", d, c);
        snprintf(one + len, sizeof(one) - len, "]}");
        strcat(devs, one);
    }
    strcat(devs, "]}");
    write_file("/data/harmony/config/devices.json", devs);
    write_file("/data/harmony/remote_slot1_map.json",
               "{\"activities\": {\"10\": {\"favoritesEnabled\": true,"
               " \"screen_buttons\": [{\"label\": \"One\", \"deviceId\": \"20\", \"command\": \"Cmd20_19\"}],"
               " \"favorites\": [{\"label\": \"Fav\", \"deviceId\": \"20\", \"command\": \"Cmd20_18\"}]}}, \"devices\": {}}");
    run_push();
    n = read_targets(1);
    CHECK(n == 256 && has_target(1, button_at(1, "One"), 0, "20", "Cmd20_19") &&
          has_target(1, button_at(1, "Fav"), 0, "20", "Cmd20_18") && has_target(2, 0, 0, "1", "Cmd1_0"),
          "targets: 400 rows and 2 buttons: the buttons first, the rows as far as they fit");
    if (n != 256) printf("    got %d\n", n);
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

    test_state_targets();

    if (s_fail) {
        printf("[-] test_rf_push_device_scopes FAILED\n");
        return 1;
    }
    printf("[+] test_rf_push_device_scopes passed\n");
    return 0;
}
