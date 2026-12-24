/* config_push_worker() and the protocol of RF_CAP_ACT_UI_OPTS / RF_CAP_BUTTON_LAYOUT: what a new
 * remote (slot 1, both bits) and an older one (slot 2, neither) get from the same maps.
 * - 26 devices in one activity: the new remote gets all 26 and the activity's list in two
 *   RF_MSG_ACT_DEVICES_CHUNK frames (22, then the append bit and 4); the older one gets the first
 *   16 devices and one frame of at most 16 indexes, all below 16 (it reads no append bit).
 * - RF_MSG_ACT_FLAGS (numpadDisabled, numpadFirst of a map saved before startPage, favoritesEnabled;
 *   startPage "numpad" and "favorites", startPage over numpadFirst, an unknown page sends nothing),
 *   RF_MSG_CONFIRM_KEY (a confirm on "Back" covers its three codes, sent as the
 *   fallback "-1" since the map's only activity is the Hub's key fallback; a device page's confirm
 *   as context "d:<id>", Back and PrevChannel there share 0x0224 and send it once), the favourites (RF_CTYPE_FAVORITE) and the layout byte of
 *   RF_MSG_BUTTON_ICON: new remote only.
 * - SETTINGS_PUSH payload[24] carries RF_SET_UI_OPTS_VALID and the font size.
 * - Devices 1 and 21 have a command and a power-on delay (21 the longest): the new remote gets
 *   both command lists and both Warmup steps; the older one only device 1's commands and no
 *   Warmup step for the activity (all or none: it cannot know whether device 21 is on).
 * A second push: 16 activities, a confirm on Back and VolumeUp in "-1" (sent once, in "-1", not
 *   copied into every activity); activity 1 adds PrevChannel (0x0224, which Back also has) and Mute
 *   and binds VolumeUp without confirm (RF_CONFIRM_KEY_OFF); activities 2..16 add Mute, Play and
 *   Pause and bind Back without confirm (three OFF entries). 97 entries wanted: the new remote gets
 *   64, each code once per context, a key's codes all or none (the cut falls on the Back of
 *   activity 11: none of its three go). Device 16 (the last an older remote has) as the only
 *   warm-up device of activity 1: the older remote gets that Warmup step.
 * Same harness as test_rf_push_button_icons.c: the real hub_rf sources, /dev/rfspi a socket pair,
 * a radio thread that ACKs every frame. */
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

static int count_type(int slot, uint8_t type) {
    int n = 0;
    for (int i = 0; i < s_frame_count[slot]; i++) n += s_frames[slot][i].type == type;
    return n;
}

static const frame_t *nth_type(int slot, uint8_t type, int nth) {
    for (int i = 0; i < s_frame_count[slot]; i++) {
        if (s_frames[slot][i].type == type && nth-- == 0) return &s_frames[slot][i];
    }
    return NULL;
}

/* the RF_MSG_ACT_FLAGS byte sent to slot for activity id, -1 when none */
static int act_flags_of(int slot, const char *id) {
    for (int i = 0; i < s_frame_count[slot]; i++) {
        const frame_t *fr = &s_frames[slot][i];
        if (fr->type == RF_MSG_ACT_FLAGS && strcmp((const char *)fr->p, id) == 0) return fr->p[12];
    }
    return -1;
}

/* the flags byte of the CONFIRM_KEY entry to slot for code in context ctx, -1 when none */
static int confirm_key_flags(int slot, const char *ctx, uint16_t code) {
    for (int i = 0; i < s_frame_count[slot]; i++) {
        const frame_t *fr = &s_frames[slot][i];
        if (fr->type != RF_MSG_CONFIRM_KEY) continue;
        for (int k = 0; k < fr->p[0] && k < 2; k++) {
            const uint8_t *e = &fr->p[1 + k * 12];
            if (strncmp((const char *)e, ctx, 9) == 0 && (uint16_t)(e[10] | (e[11] << 8)) == code) return e[9];
        }
    }
    return -1;
}

/* whether a CONFIRM_KEY frame to slot asks a confirm for code in context ctx */
static int confirm_key_sent(int slot, const char *ctx, uint16_t code) {
    return confirm_key_flags(slot, ctx, code) == 0;
}

static int s_fail;
#define CHECK(cond, msg) do { if (!(cond)) { printf("[-] %s\n", msg); s_fail = 1; } else printf("[+] %s\n", msg); } while (0)

int main(void) {
    char devs[8192] = "{\"devices\": [";
    char ids[1024] = "";
    for (int d = 0; d < 26; d++) {
        char one[128];
        snprintf(one, sizeof(one), "%s{\"id\": \"%d\", \"name\": \"Dev%d\", \"powerOnDelay\": %d, \"commands\": [%s]}",
                 d ? "," : "", 100 + d, d, d == 20 ? 9000 : d == 0 ? 3000 : 0, (d == 0 || d == 20) ? "\"Play\"" : "");
        strcat(devs, one);
        snprintf(one, sizeof(one), "%s\"%d\"", d ? "," : "", 100 + d);
        strcat(ids, one);
    }
    strcat(devs, "]}");
    write_file("/data/harmony/config/devices.json", devs);
    char acts[2048];
    snprintf(acts, sizeof(acts), "{\"activities\": [{\"id\": \"1\", \"name\": \"Watch\", \"deviceIds\": [%s]}]}", ids);
    write_file("/data/harmony/config/activities.json", acts);
    const char *map =
        "{\"activities\": {\"1\": {"
        "\"Back\": {\"deviceId\": \"100\", \"command\": \"Back\", \"confirm\": true},"
        "\"numpadDisabled\": true, \"numpadFirst\": true, \"favoritesEnabled\": true,"
        "\"screen_buttons\": [{\"label\": \"Careful\", \"deviceId\": \"100\", \"command\": \"PowerToggle\", \"confirm\": true}],"
        "\"favorites\": [{\"label\": \"Fav\", \"deviceId\": \"100\", \"command\": \"PowerToggle\"}]"
        "}}, \"devices\": {\"100\": {\"Play\": {\"deviceId\": \"100\", \"command\": \"Play\", \"confirm\": true},"
        "\"Back\": {\"deviceId\": \"100\", \"command\": \"Back\", \"confirm\": true},"
        "\"PrevChannel\": {\"deviceId\": \"100\", \"command\": \"PrevChannel\", \"confirm\": true}}}}";
    write_file("/data/harmony/remote_slot1_map.json", map);
    write_file("/data/harmony/remote_slot2_map.json", map);
    write_file("/data/harmony/remote_slot1_config.json", "{\"theme\": \"tide\", \"fontSize\": \"large\", \"numpadEnabled\": false}");
    write_file("/data/harmony/remote_slot2_config.json", "{\"fontSize\": \"large\", \"numpadEnabled\": false}");

    for (int i = 0; i < 2; i++) {
        g_paired_remotes[i].slot = (uint8_t)(i + 1);
        g_paired_remotes[i].active = true;
        g_paired_remotes[i].heard = true;
        g_paired_remotes[i].model = REMOTE_MODEL_JUNIPER;
        g_paired_remotes[i].equad_id = RF_EQUAD_JUNIPER;
    }
    uint16_t base = RF_CAP_ACT_DEVICES | RF_CAP_LONG_NAMES | RF_CAP_DEVICE_CMDS | RF_CAP_BUTTON_ICONS | RF_CAP_SWITCH_START;
    g_remote_versions[0].caps = base | RF_CAP_ACT_UI_OPTS | RF_CAP_BUTTON_LAYOUT; /* slot 1: this PR */
    g_remote_versions[1].caps = base;                                             /* slot 2: older */
    g_has_paired_device = true;
    g_remote_slot = 1;
    g_config_version = 7;

    run_push();

    /* devices */
    const frame_t *dl = nth_type(1, RF_MSG_DEVICE_LIST_CHUNK, 0);
    CHECK(count_type(1, RF_MSG_DEVICE_LIST_CHUNK) == 26 && dl && dl->p[1] == 26, "new remote: all 26 devices");
    dl = nth_type(2, RF_MSG_DEVICE_LIST_CHUNK, 0);
    CHECK(count_type(2, RF_MSG_DEVICE_LIST_CHUNK) == RF_LEGACY_MAX_DEVICES && dl && dl->p[1] == RF_LEGACY_MAX_DEVICES,
          "older remote: the first 16 devices, a count of 16");
    const frame_t *a0 = nth_type(1, RF_MSG_ACT_DEVICES_CHUNK, 0), *a1 = nth_type(1, RF_MSG_ACT_DEVICES_CHUNK, 1);
    CHECK(count_type(1, RF_MSG_ACT_DEVICES_CHUNK) == 2 && a0 && a0->p[2] == 22 && a1 && a1->p[2] == (0x80 | 4) &&
          a1->p[3] == 22 && a1->p[6] == 25, "new remote: the activity's 26 devices as 22, then the append bit and 4");
    a0 = nth_type(2, RF_MSG_ACT_DEVICES_CHUNK, 0);
    int below = 1;
    for (int k = 0; a0 && k < a0->p[2]; k++) below &= a0->p[3 + k] < RF_LEGACY_MAX_DEVICES;
    CHECK(count_type(2, RF_MSG_ACT_DEVICES_CHUNK) == 1 && a0 && a0->p[2] == 16 && below,
          "older remote: one frame, 16 indexes, all below 16, no append bit");

    /* device commands and Warmup steps of devices past the 16th */
    int cmd_dev[2][32] = {{0}};
    int warm_dev[2][33] = {{0}};
    for (int sl = 1; sl <= 2; sl++) {
        for (int i = 0; i < s_frame_count[sl]; i++) {
            const frame_t *fr = &s_frames[sl][i];
            if (fr->type == RF_MSG_DEVICE_CMD_CHUNK && fr->p[0] < 32) cmd_dev[sl - 1][fr->p[0]]++;
            if (fr->type == RF_MSG_STEP_LIST_CHUNK && strncmp((const char *)&fr->p[14], "Warmup", 7) == 0 && fr->p[21] <= 32)
                warm_dev[sl - 1][fr->p[21]]++;
        }
    }
    CHECK(cmd_dev[0][0] == 1 && cmd_dev[0][20] == 1, "new remote: the commands of devices 1 and 21");
    CHECK(cmd_dev[1][0] == 1 && cmd_dev[1][20] == 0, "older remote: device 1's commands, none for device 21");
    CHECK(warm_dev[0][1] == 1 && warm_dev[0][21] == 1, "new remote: Warmup steps for devices 1 and 21");
    int warm2 = 0;
    for (int k = 0; k <= 32; k++) warm2 += warm_dev[1][k];
    CHECK(warm2 == 0, "older remote: no Warmup step for an activity with device 21 among them");

    /* activity flags, confirm keys, favourites, layout byte */
    const frame_t *af = nth_type(1, RF_MSG_ACT_FLAGS, 0);
    CHECK(af && strcmp((const char *)af->p, "1") == 0 &&
          af->p[12] == (RF_ACT_FLAG_NUMPAD_DISABLED | RF_ACT_START_NUMPAD | RF_ACT_FLAG_FAVORITES_ENABLED),
          "new remote: RF_MSG_ACT_FLAGS with number pad off, numpadFirst as the number pad start page and favourites on");
    /* the map has one activity and neither "-1" nor "default": the Hub's key lookup falls back to
       that activity (rf_keymap.c fallback_activity_obj()), so its confirm keys go as the fallback */
    CHECK(confirm_key_sent(1, "-1", 0x0225) && confirm_key_sent(1, "-1", 0x0224) && confirm_key_sent(1, "-1", 0x0046) &&
          confirm_key_flags(1, "1", 0x0225) < 0,
          "new remote: a confirm on Back covers 0x0225, 0x0224 (PrevChannel key) and 0x0046, as the fallback of a one-activity map");
    CHECK(confirm_key_sent(1, "d:100", 0x00B0), "new remote: a device page's confirm in context d:100");
    int d224 = 0;
    for (int i = 0; i < s_frame_count[1]; i++) {
        const frame_t *fr = &s_frames[1][i];
        if (fr->type != RF_MSG_CONFIRM_KEY) continue;
        for (int k = 0; k < fr->p[0] && k < 2; k++) {
            const uint8_t *e = &fr->p[1 + k * 12];
            if (strncmp((const char *)e, "d:100", 9) == 0 && (uint16_t)(e[10] | (e[11] << 8)) == 0x0224) d224++;
        }
    }
    CHECK(d224 == 1 && confirm_key_sent(1, "d:100", 0x0225),
          "new remote: Back and PrevChannel on one device page send their shared 0x0224 once");
    int fav = 0, screen_idx = -1;
    for (int i = 0; i < s_frame_count[1]; i++) {
        const frame_t *fr = &s_frames[1][i];
        if (fr->type != RF_MSG_BUTTON_LIST_CHUNK) continue;
        if (fr->p[2] == RF_CTYPE_FAVORITE) fav++;
        if (fr->p[2] == RF_CTYPE_SCREEN_BTN) screen_idx = fr->p[0];
    }
    CHECK(fav == 1, "new remote: the favourite in the button list");
    int layout_ok = 0;
    for (int i = 0; i < s_frame_count[1]; i++) {
        const frame_t *fr = &s_frames[1][i];
        if (fr->type == RF_MSG_BUTTON_ICON && fr->p[0] == screen_idx && (fr->p[3] & RF_BTN_FLAG_CONFIRM)) layout_ok = 1;
    }
    CHECK(screen_idx >= 0 && layout_ok, "new remote: BUTTON_ICON byte 3 carries the button's confirm");
    int fav2 = 0, flags2 = 0;
    for (int i = 0; i < s_frame_count[2]; i++) {
        const frame_t *fr = &s_frames[2][i];
        if (fr->type == RF_MSG_BUTTON_LIST_CHUNK && fr->p[2] == RF_CTYPE_FAVORITE) fav2++;
        if (fr->type == RF_MSG_BUTTON_ICON && fr->p[3]) flags2++;
    }
    CHECK(count_type(2, RF_MSG_ACT_FLAGS) == 0 && count_type(2, RF_MSG_CONFIRM_KEY) == 0 && fav2 == 0 && flags2 == 0,
          "older remote: no ACT_FLAGS, CONFIRM_KEY, favourite or layout byte");

    /* settings bytes 21 and 24 */
    const frame_t *sp = nth_type(1, RF_MSG_SETTINGS_PUSH, 0);
    CHECK(sp && sp->p[21] == 7, "SETTINGS_PUSH byte 21 carries Tide");
    CHECK(sp && (sp->p[24] & RF_SET_UI_OPTS_VALID) && (sp->p[24] & RF_SET_FONT_MASK) == RF_FONT_LARGE &&
          (sp->p[24] & RF_SET_NUMPAD_DISABLED), "SETTINGS_PUSH byte 24: the valid bit, Large, number pad off");

    /* second push: the confirm key cap, and the 16th device's warm-up on an older remote */
    {
        char devs2[4096] = "{\"devices\": [";
        for (int d = 0; d < 16; d++) {
            char one[160];
            snprintf(one, sizeof(one), "%s{\"id\": \"%d\", \"name\": \"Dev%d\", \"powerOnDelay\": %d, \"commands\": []}",
                     d ? "," : "", 300 + d, d, d == 15 ? 4000 : 0);
            strcat(devs2, one);
        }
        strcat(devs2, "]}");
        write_file("/data/harmony/config/devices.json", devs2);
        char acts2[4096] = "{\"activities\": [";
        for (int a = 0; a < 16; a++) {
            char one[160];
            snprintf(one, sizeof(one), "%s{\"id\": \"%d\", \"name\": \"Act%d\", \"deviceIds\": [%s]}",
                     a ? "," : "", 1 + a, 1 + a, a == 0 ? "\"315\"" : "");
            strcat(acts2, one);
        }
        strcat(acts2, "]}");
        write_file("/data/harmony/config/activities.json", acts2);
        char map2[8192] =
            "{\"activities\": {\"-1\": {"
            "\"Back\": {\"deviceId\": \"300\", \"command\": \"Back\", \"confirm\": true},"
            "\"VolumeUp\": {\"deviceId\": \"300\", \"command\": \"VolumeUp\", \"confirm\": true}},"
            "\"1\": {\"PrevChannel\": {\"deviceId\": \"300\", \"command\": \"PrevChannel\", \"confirm\": true},"
            "\"Mute\": {\"deviceId\": \"300\", \"command\": \"Mute\", \"confirm\": true},"
            "\"VolumeUp\": {\"deviceId\": \"300\", \"command\": \"VolumeUp\"}}";
        for (int a = 2; a <= 16; a++) {
            char one[400];
            snprintf(one, sizeof(one), ",\"%d\": {"
                     "\"Mute\": {\"deviceId\": \"300\", \"command\": \"Mute\", \"confirm\": true},"
                     "\"Play\": {\"deviceId\": \"300\", \"command\": \"Play\", \"confirm\": true},"
                     "\"Pause\": {\"deviceId\": \"300\", \"command\": \"Pause\", \"confirm\": true},"
                     "\"Back\": {\"deviceId\": \"300\", \"command\": \"Back\"}}", a);
            strcat(map2, one);
        }
        strcat(map2, "}}");
        write_file("/data/harmony/remote_slot1_map.json", map2);
        write_file("/data/harmony/remote_slot2_map.json", map2);
        g_config_version = 8;
        run_push();

        int total = 0, dup = 0;
        int back[18][3] = {{0}};
        char seen_ctx[80][12];
        uint16_t seen_code[80];
        for (int i = 0; i < s_frame_count[1]; i++) {
            const frame_t *fr = &s_frames[1][i];
            if (fr->type != RF_MSG_CONFIRM_KEY) continue;
            for (int k = 0; k < fr->p[0] && k < 2; k++) {
                const uint8_t *e = &fr->p[1 + k * 12];
                uint16_t code = (uint16_t)(e[10] | (e[11] << 8));
                char ctx[12] = {0};
                memcpy(ctx, e, 10);
                for (int j = 0; j < total && j < 80; j++)
                    if (seen_code[j] == code && strcmp(seen_ctx[j], ctx) == 0) dup++;
                if (total < 80) { snprintf(seen_ctx[total], 12, "%s", ctx); seen_code[total] = code; }
                total++;
                int ai = strcmp(ctx, "-1") == 0 ? 0 : atoi(ctx);
                if (ai >= 0 && ai <= 17) {
                    if (code == 0x0225) back[ai][0] = 1;
                    if (code == 0x0224) back[ai][1] = 1;
                    if (code == 0x0046) back[ai][2] = 1;
                }
            }
        }
        int split = 0;
        for (int a = 0; a <= 17; a++) {
            if (a == 1) continue; /* its PrevChannel (0x0224 alone) is a key of its own */
            int n = back[a][0] + back[a][1] + back[a][2];
            if (n != 0 && n != 3) split++;
        }
        uint16_t vup = rf_button_name_to_code("VolumeUp");
        CHECK(total == RF_CONFIRM_KEYS_MAX, "confirm keys: 97 wanted, the remote's 64 sent");
        CHECK(dup == 0, "confirm keys: each code once per context (PrevChannel and Back share 0x0224)");
        CHECK(split == 0 && back[0][0] && back[0][1] && back[0][2] && back[10][0] && !back[11][0],
              "confirm keys: Back's three codes all or none per context, the cut at activity 11");
        CHECK(confirm_key_sent(1, "-1", vup) && confirm_key_flags(1, "2", vup) < 0 &&
              confirm_key_flags(1, "3", 0x0225) == RF_CONFIRM_KEY_OFF,
              "confirm keys: the fallback's once in -1; an activity's override of it as RF_CONFIRM_KEY_OFF");
        CHECK(confirm_key_sent(1, "1", 0x0224) && confirm_key_flags(1, "1", 0x0225) < 0 &&
              confirm_key_flags(1, "1", vup) == RF_CONFIRM_KEY_OFF,
              "confirm keys: activity 1 adds PrevChannel and turns VolumeUp off, Back stays the fallback's");

        int warm16 = 0;
        for (int i = 0; i < s_frame_count[2]; i++) {
            const frame_t *fr = &s_frames[2][i];
            if (fr->type == RF_MSG_STEP_LIST_CHUNK && strncmp((const char *)&fr->p[14], "Warmup", 7) == 0 && fr->p[21] == 16)
                warm16++;
        }
        CHECK(warm16 == 1, "older remote: the Warmup step of device 16, the last device it has");
    }


    /* third push: 26 activities in activities.json -> Hub pushes RF_MAX_ACTIVITIES (24),
       including RF_MSG_ACT_FLAGS for the 24th activity */
    {
        char acts3[4096] = "{\"activities\": [";
        for (int a = 0; a < RF_MAX_ACTIVITIES + 2; a++) {
            char one[128];
            snprintf(one, sizeof(one), "%s{\"id\": \"%d\", \"name\": \"Act%d\", \"deviceIds\": []}",
                     a ? "," : "", 1 + a, 1 + a);
            strcat(acts3, one);
        }
        strcat(acts3, "]}");
        write_file("/data/harmony/config/activities.json", acts3);
        char map3[512];
        snprintf(map3, sizeof(map3),
                 "{\"activities\": {\"1\": {\"startPage\": \"favorites\"}, \"2\": {\"startPage\": \"numpad\"},"
                 " \"3\": {\"startPage\": \"gestures\"}, \"4\": {\"startPage\": \"favorites\", \"numpadFirst\": true},"
                 " \"5\": {\"startPage\": \"\", \"numpadFirst\": true},"
                 " \"%d\": {\"favoritesEnabled\": true}}}", RF_MAX_ACTIVITIES);
        write_file("/data/harmony/remote_slot1_map.json", map3);
        write_file("/data/harmony/remote_slot2_map.json", map3);
        g_config_version = 9;
        run_push();

        const frame_t *last_act = nth_type(1, RF_MSG_ACTIVITY_LIST_CHUNK, RF_MAX_ACTIVITIES - 1);
        CHECK(count_type(1, RF_MSG_ACTIVITY_LIST_CHUNK) == RF_MAX_ACTIVITIES &&
              last_act && last_act->p[0] == RF_MAX_ACTIVITIES - 1 && last_act->p[1] == RF_MAX_ACTIVITIES,
              "hub pushes RF_MAX_ACTIVITIES (24) activities and caps extra entries");
        char last_id[16];
        snprintf(last_id, sizeof(last_id), "%d", RF_MAX_ACTIVITIES);
        CHECK(act_flags_of(1, last_id) == RF_ACT_FLAG_FAVORITES_ENABLED,
              "hub pushes RF_MSG_ACT_FLAGS for the 24th activity");
        CHECK(act_flags_of(1, "1") == RF_ACT_START_FAVORITES && act_flags_of(1, "2") == RF_ACT_START_NUMPAD,
              "startPage favorites and numpad: their RF_ACT_START_* bits");
        CHECK(act_flags_of(1, "4") == RF_ACT_START_FAVORITES,
              "startPage wins over the numpadFirst of a map saved before it");
        CHECK(act_flags_of(1, "3") == -1 && act_flags_of(1, "5") == -1,
              "an unknown or empty startPage is the commands: no flags to send");
    }

    if (s_fail) {
        printf("[-] test_rf_push_ui_opts: FAILED\n");
        return 1;
    }
    printf("[+] test_rf_push_ui_opts: all checks passed\n");
    return 0;
}
