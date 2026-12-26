/* config_push_worker(): icons and flags of device-page entries (RF_MSG_DEVICE_CMD_ICONS, 0x46,
 * docs/HARMONY_RF_PROTOCOL.md) and the command icon an activity button without its own takes
 * (#741, PR #954). devices.json: device "2" has commands A0..A9 (A0..A7 "power", A8 none, A9
 * "mute"), device "3" two commands named "Power" (id p1 "mute", id p2 "power"), device "4"
 * "Vol" (no icon) and "Power" ("power"). Device 4's page in the slot map names device 3's Power
 * (by name, then by commandId), its own Vol with Confirm, its own power (another case) with Icon
 * only, and device 2's A8 (no icon).
 * - Slot 1 reports RF_CAP9_DEVICE_ICONS: runs of at most 7, split where an entry has none, the
 *   last run of a device sent too, each frame after the 0x12 of every entry it covers; an entry
 *   naming another device takes that device's command icon, commandId before the name.
 * - Slot 2 does not: no 0x46 at all.
 * - Activity buttons without an icon take their command's (RF_MSG_BUTTON_ICON); a non-object
 *   entry in front of them does not shift the lookup.
 * - Device "5" (Combined, tcp and ir) and "6" (hidden from the remote): the icon is the one of the
 *   command find_device_command() sends, with the binding's transport, OK as Select, the first
 *   name in any case, no targetDevice on a device page, and a hidden device's command; device
 *   "7" (hidden): one name on two plugins, the binding's plugin decides. A number deviceId names
 *   no device. An activity button with targetDevice only: its icon and its tap name that device.
 * - A VERSION_REPORT whose payload[9] changed raises the config version once; the version file
 *   keeps caps9, a load reads it back, and GET /api/rf/status shows device_icons.
 * Same harness as test_rf_push_device_scopes.c: the real hub_rf sources, /dev/rfspi a socket
 * pair, a radio thread that ACKs every frame. */
#undef main
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>
#include <sys/socket.h>

#include "rf_state.h"
#include "rf_spi.h"
#include "rf_api.h"
#include "rf_config_push.h"
#include "rf_keymap.h"
#include "remote_stock_icons.h"

#define MAX_FRAMES 1024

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

/* The 0x46 frames sent to slot for device index dev, as "first:n=icon/flags,icon/flags;..." */
static void icon_frames(int slot, int dev, char *out, size_t len) {
    out[0] = '\0';
    for (int i = 0; i < s_frame_count[slot]; i++) {
        const frame_t *fr = &s_frames[slot][i];
        if (fr->type != RF_MSG_DEVICE_CMD_ICONS || fr->p[0] != dev) continue;
        size_t used = strlen(out);
        snprintf(out + used, len - used, "%s%u:", used ? ";" : "", fr->p[1]);
        for (int k = 0; k < fr->p[2] && k < RF_DEVICE_CMD_ICONS_MAX; k++) {
            used = strlen(out);
            snprintf(out + used, len - used, "%s%u/%u", k ? "," : "",
                     (unsigned)(fr->p[3 + 3 * k] | (fr->p[4 + 3 * k] << 8)), fr->p[5 + 3 * k]);
        }
    }
}

static int count_type(int slot, uint8_t type) {
    int n = 0;
    for (int i = 0; i < s_frame_count[slot]; i++) n += s_frames[slot][i].type == type;
    return n;
}

/* Every 0x46 comes after the 0x12 of each entry it covers, and the 0x12 of an entry it covers
   never comes after it (a 0x12 clears the entry on the remote) */
static int icons_follow_chunks(int slot) {
    for (int i = 0; i < s_frame_count[slot]; i++) {
        const frame_t *fr = &s_frames[slot][i];
        if (fr->type != RF_MSG_DEVICE_CMD_ICONS) continue;
        for (int c = fr->p[1]; c < fr->p[1] + fr->p[2]; c++) {
            int before = 0, after = 0;
            for (int j = 0; j < s_frame_count[slot]; j++) {
                const frame_t *ch = &s_frames[slot][j];
                if (ch->type != RF_MSG_DEVICE_CMD_CHUNK || ch->p[0] != fr->p[0] || ch->p[1] != c) continue;
                if (j < i) before++;
                else after++;
            }
            if (before != 1 || after != 0) {
                printf("    device %u entry %d: %d chunk(s) before its 0x46, %d after\n", fr->p[0], c, before, after);
                return 0;
            }
        }
    }
    return 1;
}

/* The icon id of the RF_MSG_BUTTON_ICON sent for the on-screen button labelled label, 0 when none */
static unsigned button_icon(int slot, const char *label) {
    int idx = -1;
    for (int i = 0; i < s_frame_count[slot]; i++) {
        const frame_t *fr = &s_frames[slot][i];
        if (fr->type == RF_MSG_BUTTON_LIST_CHUNK && fr->p[2] == RF_CTYPE_SCREEN_BTN &&
            strncmp((const char *)&fr->p[12], label, 12) == 0)
            idx = fr->p[0];
    }
    for (int i = 0; idx >= 0 && i < s_frame_count[slot]; i++) {
        const frame_t *fr = &s_frames[slot][i];
        if (fr->type == RF_MSG_BUTTON_ICON && fr->p[0] == idx) return (unsigned)(fr->p[1] | (fr->p[2] << 8));
    }
    return 0;
}

static void version_report(uint8_t caps9) {
    uint16_t caps = (uint16_t)g_remote_versions[0].caps;
    rf_frame_t f;
    uint8_t payload[25] = {4, 0, 1, (uint8_t)g_config_version, (uint8_t)(caps & 0xFF), (uint8_t)(caps >> 8)};
    payload[9] = caps9;
    rf_build_frame(&f, 1, RF_MSG_VERSION_REPORT, 0x21, 0, payload, 10);
    handle_rf_frame(&f);
}

int main(void) {
    write_file("/data/harmony/config/devices.json",
               "{\"devices\": ["
               "{\"id\": \"2\", \"name\": \"Tv\", \"commands\": ["
               "{\"name\": \"A0\", \"icon\": \"power\"}, {\"name\": \"A1\", \"icon\": \"power\"},"
               "{\"name\": \"A2\", \"icon\": \"power\"}, {\"name\": \"A3\", \"icon\": \"power\"},"
               "{\"name\": \"A4\", \"icon\": \"power\"}, {\"name\": \"A5\", \"icon\": \"power\"},"
               "{\"name\": \"A6\", \"icon\": \"power\"}, {\"name\": \"A7\", \"icon\": \"power\"},"
               "{\"name\": \"A8\"}, {\"name\": \"A9\", \"icon\": \"mute\"}]},"
               "{\"id\": \"3\", \"name\": \"Amp\", \"commands\": ["
               "{\"id\": \"p1\", \"name\": \"Power\", \"icon\": \"mute\"},"
               "{\"id\": \"p2\", \"name\": \"Power\", \"transport\": \"http\", \"icon\": \"power\"}]},"
               "{\"id\": \"4\", \"name\": \"Lamp\", \"commands\": ["
               "{\"name\": \"Vol\"}, {\"name\": \"Power\", \"icon\": \"power\"}]},"
               "{\"id\": \"5\", \"name\": \"Box\", \"type\": \"Combined\", \"transports\": [\"tcp\", \"ir\"], \"commands\": ["
               "{\"name\": \"Play\", \"transport\": \"tcp\", \"icon\": \"power\"},"
               "{\"name\": \"Play\", \"transport\": \"ir\", \"icon\": \"mute\"},"
               "{\"name\": \"Select\", \"icon\": \"mute\"},"
               "{\"name\": \"power\", \"icon\": \"mute\"}, {\"name\": \"Power\", \"icon\": \"power\"}]},"
               "{\"id\": \"6\", \"name\": \"Hidden\", \"hideOnRemote\": true, \"commands\": ["
               "{\"name\": \"Power\", \"icon\": \"mute\"}]},"
               "{\"id\": \"7\", \"name\": \"Lights\", \"hideOnRemote\": true, \"commands\": ["
               "{\"name\": \"Light\", \"plugin\": \"hue\", \"icon\": \"power\"},"
               "{\"name\": \"Light\", \"plugin\": \"lifx\", \"icon\": \"mute\"}]}"
               "]}");
    write_file("/data/harmony/config/activities.json",
               "{\"activities\": [{\"id\": \"10\", \"name\": \"Watch\", \"deviceIds\": [\"2\", \"3\", \"4\"]}]}");
    const char *map =
        "{\"activities\": {\"10\": {\"screen_buttons\": [\"junk\","
        "{\"label\": \"Tv\", \"deviceId\": \"3\", \"command\": \"Power\", \"commandId\": \"p2\"},"
        "{\"label\": \"Mt\", \"deviceId\": \"3\", \"command\": \"Power\"},"
        "{\"label\": \"Hb\", \"deviceId\": \"6\", \"command\": \"Power\"},"
        "{\"label\": \"Ta\", \"targetDevice\": \"4\", \"command\": \"Power\"},"
        "{\"label\": \"Nb\", \"deviceId\": 4, \"command\": \"Power\"}]}},"
        " \"devices\": {\"4\": {\"screen_buttons\": ["
        "{\"label\": \"Lamp\", \"deviceId\": \"3\", \"command\": \"Power\"},"
        "{\"label\": \"Lamp2\", \"deviceId\": \"3\", \"command\": \"Power\", \"commandId\": \"p2\"},"
        "{\"label\": \"Own\", \"command\": \"Vol\", \"confirm\": true},"
        "{\"label\": \"Pw\", \"command\": \"power\", \"iconOnly\": true},"
        "{\"label\": \"Plain\", \"deviceId\": \"2\", \"command\": \"A8\"}]},"
        " \"5\": {\"screen_buttons\": ["
        "{\"label\": \"Pi\", \"command\": \"Play\", \"transport\": \"ir\"},"
        "{\"label\": \"Ok\", \"command\": \"OK\"},"
        "{\"label\": \"Pc\", \"command\": \"Power\"},"
        "{\"label\": \"Tg\", \"targetDevice\": \"4\", \"command\": \"Power\"},"
        "{\"label\": \"Hd\", \"deviceId\": \"6\", \"command\": \"Power\"},"
        "{\"label\": \"Pl\", \"deviceId\": \"7\", \"command\": \"Light\", \"plugin\": \"lifx\"},"
        "{\"label\": \"Nd\", \"deviceId\": 4, \"command\": \"Power\"}]}}}";
    write_file("/data/harmony/remote_slot1_map.json", map);
    write_file("/data/harmony/remote_slot2_map.json", map);

    for (int i = 0; i < 2; i++) {
        g_paired_remotes[i].slot = (uint8_t)(i + 1);
        g_paired_remotes[i].active = true;
        g_paired_remotes[i].heard = true;
        g_paired_remotes[i].model = REMOTE_MODEL_JUNIPER;
        g_paired_remotes[i].equad_id = RF_EQUAD_JUNIPER;
        g_remote_versions[i].caps = RF_CAP_ACT_DEVICES | RF_CAP_LONG_NAMES | RF_CAP_DEVICE_CMDS |
                                    RF_CAP_BUTTON_ICONS | RF_CAP_BUTTON_LAYOUT | RF_CAP_ACT_UI_OPTS;
    }
    g_remote_versions[0].caps9 = RF_CAP9_DEVICE_ICONS; /* slot 1: new remote */
    g_remote_versions[1].caps9 = 0;                    /* slot 2: older remote */
    g_has_paired_device = true;
    g_remote_slot = 1;
    g_config_version = 7;

    unsigned power = lookup_stock_icon_id("power"), mute = lookup_stock_icon_id("mute");
    CHECK(power && mute && power != mute, "power and mute are two stock icons (the test needs them)");

    run_push();

    char got[512], want[512];
    icon_frames(1, 0, got, sizeof(got));
    snprintf(want, sizeof(want), "0:%u/0,%u/0,%u/0,%u/0,%u/0,%u/0,%u/0;7:%u/0;9:%u/0", power, power, power, power,
             power, power, power, power, mute);
    CHECK(strcmp(got, want) == 0, "slot 1, device 2: a run of 7, then 1 (split at 7), and its last entry's run");
    if (strcmp(got, want) != 0) printf("    got  %s\n    want %s\n", got, want);

    icon_frames(1, 1, got, sizeof(got));
    snprintf(want, sizeof(want), "0:%u/0,%u/0", mute, power);
    CHECK(strcmp(got, want) == 0, "slot 1, device 3: two commands of one name, each its own icon");
    if (strcmp(got, want) != 0) printf("    got  %s\n    want %s\n", got, want);

    icon_frames(1, 2, got, sizeof(got));
    snprintf(want, sizeof(want), "0:%u/0,%u/0,0/%u,%u/%u", mute, power, RF_BTN_FLAG_CONFIRM, power, RF_BTN_FLAG_ICON_ONLY);
    CHECK(strcmp(got, want) == 0,
          "slot 1, device 4's page: another device's command icon (by name, then commandId), Confirm, Icon only");
    if (strcmp(got, want) != 0) printf("    got  %s\n    want %s\n", got, want);

    /* device 5's page: every entry's icon is mute, and each wrong lookup gives another one */
    icon_frames(1, 3, got, sizeof(got));
    snprintf(want, sizeof(want), "0:%u/0,%u/0,%u/0,%u/0,%u/0,%u/0,%u/0", mute, mute, mute, mute, mute, mute, mute);
    CHECK(strcmp(got, want) == 0,
          "slot 1, device 5's page: as find_device_command(): the binding's transport on a Combined device, "
          "Select for OK, the first name in any case, targetDevice not read on a device page, a hidden device, "
          "the binding's plugin, a number deviceId taken as no device (the page's own)");
    if (strcmp(got, want) != 0) printf("    got  %s\n    want %s\n", got, want);

    CHECK(icons_follow_chunks(1), "slot 1: each 0x46 after the 0x12 of every entry it covers, none after it");
    CHECK(count_type(1, RF_MSG_DEVICE_CMD_CHUNK) == 24, "slot 1: every device-page entry still has its 0x12");

    CHECK(count_type(2, RF_MSG_DEVICE_CMD_ICONS) == 0, "slot 2 (no RF_CAP9_DEVICE_ICONS): no 0x46");
    CHECK(count_type(2, RF_MSG_DEVICE_CMD_CHUNK) == 24, "slot 2: the same 0x12 frames");

    CHECK(button_icon(1, "Tv") == power, "activity button without an icon: its command's (commandId p2), past a non-object entry");
    CHECK(button_icon(1, "Mt") == mute, "activity button without an icon: its command's by name");
    CHECK(button_icon(1, "Hb") == mute, "activity button without an icon: a device hidden from the remote has one too");
    CHECK(button_icon(1, "Ta") == power, "activity button with targetDevice only: that device's command icon");
    CHECK(button_icon(1, "Nb") == 0, "activity button with a number deviceId: no device, no icon (as its tap)");
    /* the tap finds the same device as the icon (get_remote_list_button_ref(), rf_keymap.c) */
    {
        char d[32], c[64], ci[64], tr[32], pl[64], v[64];
        bool ok = get_remote_screen_button_ref(1, "10", 4, d, sizeof(d), c, sizeof(c), ci, sizeof(ci), tr, sizeof(tr),
                                               pl, sizeof(pl), v, sizeof(v));
        CHECK(ok && strcmp(d, "4") == 0 && strcmp(c, "Power") == 0, "the tap of a button with targetDevice only goes to that device");
        ok = get_remote_screen_button_ref(1, "10", 5, d, sizeof(d), c, sizeof(c), ci, sizeof(ci), tr, sizeof(tr),
                                          pl, sizeof(pl), v, sizeof(v));
        CHECK(!ok || d[0] == '\0', "the tap of a button with a number deviceId finds no device");
    }
    CHECK(button_icon(2, "Tv") == power, "the activity button fallback needs no RF_CAP9_DEVICE_ICONS");

    /* VERSION_REPORT payload[9] (rf_main.c) */
    int sv[2];
    if (socketpair(AF_UNIX, SOCK_SEQPACKET, 0, sv) != 0) { perror("socketpair"); return 1; }
    g_rf_fd = sv[0];
    s_radio_fd = sv[1];
    s_stop = 0;
    memset(s_frame_count, 0, sizeof(s_frame_count));
    pthread_t th;
    pthread_create(&th, NULL, radio_worker, NULL);
    snprintf(g_remote_versions[0].sw_version, sizeof(g_remote_versions[0].sw_version), "4.0.1");
    g_remote_versions[0].caps9 = 0;
    g_remote_versions[0].config_version = (uint8_t)g_config_version;
    int before = g_config_version;
    version_report(RF_CAP9_DEVICE_ICONS);
    CHECK(g_remote_versions[0].caps9 == RF_CAP9_DEVICE_ICONS, "a version report stores payload[9] as caps9");
    CHECK(g_config_version == before + 1, "a caps9 change with the current config raises the config version");
    int raised = g_config_version;
    g_remote_versions[0].config_version = (uint8_t)g_config_version;
    version_report(RF_CAP9_DEVICE_ICONS);
    CHECK(g_config_version == raised, "the same caps9 again raises nothing");

    char vjson[1024] = "";
    rf_state_version_json(1, vjson, sizeof(vjson));
    CHECK(strstr(vjson, "\"caps9\":1") != NULL, "the version file keeps caps9");
    if (!strstr(vjson, "\"caps9\":1")) printf("    got %s\n", vjson);
    /* after a hub_rf restart caps9 comes from the version file: no config push for a change */
    rf_state_save_version_file(1);
    g_remote_versions[0].caps9 = 0;
    rf_state_load_version_file(1);
    CHECK(g_remote_versions[0].caps9 == RF_CAP9_DEVICE_ICONS, "loading the version file reads caps9 back");
    version_report(RF_CAP9_DEVICE_ICONS);
    CHECK(g_config_version == raised, "after that load the same report raises nothing");
    /* an update to a remote that knows a light's white and colour: the push again, once */
    version_report(RF_CAP9_DEVICE_ICONS | RF_CAP9_HA_LIGHT_COLOR);
    CHECK(g_config_version == raised + 1, "RF_CAP9_HA_LIGHT_COLOR from an updated remote raises the config version");
    g_remote_versions[0].config_version = (uint8_t)g_config_version;
    version_report(RF_CAP9_DEVICE_ICONS | RF_CAP9_HA_LIGHT_COLOR);
    CHECK(g_config_version == raised + 1, "and not again");
    version_report(RF_CAP9_DEVICE_ICONS | RF_CAP9_HA_LIGHT_COLOR | RF_CAP9_HA_OWN_ORDER);
    CHECK(g_config_version == raised + 2, "RF_CAP9_HA_OWN_ORDER from an updated remote raises the config version");
    g_remote_versions[0].config_version = (uint8_t)g_config_version;
    version_report(RF_CAP9_DEVICE_ICONS | RF_CAP9_HA_LIGHT_COLOR | RF_CAP9_HA_OWN_ORDER);
    CHECK(g_config_version == raised + 2, "and that one not again");
    version_report(RF_CAP9_DEVICE_ICONS | RF_CAP9_HA_LIGHT_COLOR | RF_CAP9_HA_OWN_ORDER | RF_CAP9_HA_CLIMATE);
    CHECK(g_config_version == raised + 3, "RF_CAP9_HA_CLIMATE from an updated remote raises the config version");
    g_remote_versions[0].config_version = (uint8_t)g_config_version;
    version_report(RF_CAP9_DEVICE_ICONS | RF_CAP9_HA_LIGHT_COLOR | RF_CAP9_HA_OWN_ORDER | RF_CAP9_HA_CLIMATE);
    CHECK(g_config_version == raised + 3, "and that one not again");

    static char status[65536];
    rf_build_status_json(status, sizeof(status), 0);
    const char *s1 = strstr(status, "\"slot\":1,");
    const char *s2 = strstr(status, "\"slot\":2,");
    const char *d1 = s1 ? strstr(s1, "\"device_icons\":") : NULL;
    const char *d2 = s2 ? strstr(s2, "\"device_icons\":") : NULL;
    CHECK(d1 && strncmp(d1, "\"device_icons\":true", 19) == 0, "GET /api/rf/status: device_icons true for slot 1");
    CHECK(d2 && strncmp(d2, "\"device_icons\":false", 20) == 0, "GET /api/rf/status: device_icons false for slot 2");
    s_stop = 1;
    shutdown(sv[0], SHUT_RDWR);
    pthread_join(th, NULL);
    close(sv[0]);
    close(sv[1]);

    if (s_fail) {
        printf("[-] test_rf_push_device_icons FAILED\n");
        return 1;
    }
    printf("[+] test_rf_push_device_icons passed\n");
    return 0;
}
