/*
 * hub_rf's side of the reported command states on the remotes' screens (payload/source/
 * rf_cmdstate.c): the daemon's state file (device_state.h DEVICE_STATE_CMD_FILE) read, each
 * change sent as RF_MSG_UI_STATE to the buttons and device rows of the config the remote holds,
 * four items to a frame, acknowledged; nothing to a remote without RF_CAP_UI_STATE or with
 * another config version; what a remote did not acknowledge goes again when it is heard, and all
 * of it after a restart; the targets kept on flash for a Hub restart.
 * The radio is a stub.
 *
 * Build: gcc -Wall -O2 -Ipayload/source tests/test_rf_cmdstate.c payload/source/rf_cmdstate.c \
 *            payload/source/rf_button_list.c payload/source/cJSON.c -lpthread -lm
 */
#include "rf_cmdstate.h"
#include "rf_spi.h"
#include "rf_button_list.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

uint8_t g_tx_seq;
paired_remote_t g_paired_remotes[MAX_PAIRED_REMOTES];
remote_version_t g_remote_versions[MAX_PAIRED_REMOTES];

static int failures;
#define CHECK(cond, ...) do { if (cond) { printf("  [PASS] "); } else { printf("  [FAIL] "); failures++; } printf(__VA_ARGS__); printf("\n"); } while (0)

/* ── Radio stub: every frame sent ── */
static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;
#define MAX_FRAMES 64
static rf_frame_t s_frames[MAX_FRAMES];
static int s_nframes;
static int s_no_ack;

int rf_send_frame(rf_frame_t *frame) {
    (void)frame;
    return 0;
}
int rf_send_frame_acked(rf_frame_t *frame, int timeout_ms) {
    (void)timeout_ms;
    pthread_mutex_lock(&s_lock);
    if (s_nframes < MAX_FRAMES) s_frames[s_nframes] = *frame;
    s_nframes++;
    int rc = s_no_ack ? -1 : 0;
    pthread_mutex_unlock(&s_lock);
    return rc;
}

static char s_state[] = "/tmp/test_rf_cmdstate_XXXXXX";
static char s_dir[] = "/tmp/test_rf_cmdstate_dir_XXXXXX";

static void write_state(const char *text) {
    char tmp[64];
    snprintf(tmp, sizeof(tmp), "%s.tmp", s_state);
    FILE *f = fopen(tmp, "w");
    fputs(text, f);
    fclose(f);
    rename(tmp, s_state);
}

static void clear_frames(void) {
    pthread_mutex_lock(&s_lock);
    s_nframes = 0;
    memset(s_frames, 0, sizeof(s_frames));
    pthread_mutex_unlock(&s_lock);
}

/* Waits for the worker threads: the count stays the same for 100 ms */
static int settle(void) {
    int last = -1;
    for (int i = 0; i < 50; i++) {
        usleep(20000);
        pthread_mutex_lock(&s_lock);
        int n = s_nframes;
        pthread_mutex_unlock(&s_lock);
        if (n == last && i >= 5) return n;
        last = n;
    }
    return last;
}

/* The items of all frames sent, as "kind:a:b=state/level" joined by spaces */
static const char *items(void) {
    static char out[2048];
    out[0] = '\0';
    size_t len = 0;
    pthread_mutex_lock(&s_lock);
    for (int i = 0; i < s_nframes && i < MAX_FRAMES; i++) {
        const rf_frame_t *f = &s_frames[i];
        if (f->msg_type != RF_MSG_UI_STATE) continue;
        for (int k = 0; k < f->payload[1]; k++) {
            const uint8_t *it = &f->payload[2 + k * RF_UI_STATE_ITEM_LEN];
            len += (size_t)snprintf(out + len, sizeof(out) - len, "%s%u:%u:%u=%u/%u", len ? " " : "", it[0], it[1], it[2], it[3], it[4]);
        }
    }
    pthread_mutex_unlock(&s_lock);
    return out;
}

static void remote(int slot, int caps, int ver) {
    g_paired_remotes[slot - 1].active = true;
    g_paired_remotes[slot - 1].slot = (uint8_t)slot;
    g_remote_versions[slot - 1].caps = (uint32_t)caps;
    g_remote_versions[slot - 1].config_version = (uint8_t)ver;
}

static void targets(int slot, int ver) {
    rf_ui_targets_t l = {0};
    rf_ui_targets_add(&l, RF_UI_KIND_BUTTON, 20, 0, "12", "Sufit 1");
    rf_ui_targets_add(&l, RF_UI_KIND_BUTTON, 21, 0, "12", "Sufit 2");
    rf_ui_targets_add(&l, RF_UI_KIND_DEV_CMD, 11, 0, "12", "Sufit 1");
    rf_ui_targets_add(&l, RF_UI_KIND_DEV_CMD, 11, 1, "12", "Sufit 2");
    rf_ui_targets_add(&l, RF_UI_KIND_DEV_CMD, 11, 2, "12", "Kinkiet");
    rf_ui_targets_add(&l, RF_UI_KIND_DEV_CMD, 12, 0, "13", "Lampa");
    rf_cmdstate_set_targets((uint8_t)slot, (uint8_t)ver, &l);
    rf_ui_targets_free(&l);
}

int main(void) {
    int fd = mkstemp(s_state);
    if (fd >= 0) close(fd);
    unlink(s_state);
    if (!mkdtemp(s_dir)) return 2;

    printf("[-] The state file lines\n");
    const char *text = "12\t2\t-1\tSufit 1\n12\t1\t-1\tSufit 2\n12\t2\t45\tKinkiet\n13\t0\t-1\tLampa\n12\t2\t-1\tSufit\n";
    uint8_t lv = 0;
    CHECK(rf_cmdstate_lookup(text, "12", "Sufit 1", &lv) == RF_UI_STATE_ON && lv == RF_UI_LEVEL_NONE, "on, no level");
    CHECK(rf_cmdstate_lookup(text, "12", "Sufit 2", &lv) == RF_UI_STATE_OFF, "off");
    CHECK(rf_cmdstate_lookup(text, "12", "Kinkiet", &lv) == RF_UI_STATE_ON && lv == 45, "on at 45 %%");
    CHECK(rf_cmdstate_lookup(text, "13", "Lampa", &lv) == RF_UI_STATE_UNKNOWN, "unknown");
    CHECK(rf_cmdstate_lookup(text, "12", "Sufit", &lv) == RF_UI_STATE_ON, "a name that is the start of another one matches only itself");
    CHECK(rf_cmdstate_lookup(text, "1", "Sufit 1", &lv) == RF_UI_STATE_UNKNOWN, "a device id that is the start of another does not match");
    CHECK(rf_cmdstate_lookup(text, "12", "Nothing", &lv) == RF_UI_STATE_UNKNOWN, "a command not in the file is unknown");
    CHECK(rf_cmdstate_lookup(NULL, "12", "Sufit 1", &lv) == RF_UI_STATE_UNKNOWN, "no file: unknown");

    printf("[-] The button list keeps the device and command of each on-screen and favourite button\n");
    cJSON *map = cJSON_Parse("{\"activities\": {\"5\": {\"favoritesEnabled\": true,"
                             " \"screen_buttons\": [{\"label\": \"Sufit\", \"deviceId\": \"12\", \"command\": \"Sufit 1\"},"
                             " {\"label\": \"Nic\"}],"
                             " \"favorites\": [{\"label\": \"Kinkiet\", \"deviceId\": \"12\", \"command\": \"Kinkiet\"}]}}}");
    rf_button_entry_t be[16];
    int nb = rf_build_button_list_opts(map, be, 16, 0, 0, 1, NULL, 0);
    int seen = 0;
    for (int i = 0; i < nb; i++) {
        if (strcmp(be[i].label, "Sufit") == 0) seen += strcmp(be[i].dev, "12") == 0 && strcmp(be[i].cmd, "Sufit 1") == 0;
        if (strcmp(be[i].label, "Nic") == 0) seen += be[i].dev[0] == 0 && be[i].cmd[0] == 0;
        if (strcmp(be[i].label, "Kinkiet") == 0) seen += be[i].ctype == RF_CTYPE_FAVORITE && strcmp(be[i].cmd, "Kinkiet") == 0;
    }
    CHECK(seen == 3, "a button with deviceId and command keeps them, one without has none (%d of 3)", seen);
    cJSON_Delete(map);

    printf("[-] Changes go to the buttons and rows of the remote's config\n");
    rf_cmdstate_set_files(s_state, s_dir);
    remote(1, RF_CAP_UI_STATE, 7);
    remote(2, 0, 7); /* a remote that does not draw it */
    targets(1, 7);
    targets(2, 7);
    clear_frames();
    write_state(text);
    rf_cmdstate_poll();
    int n = settle();
    CHECK(n == 2, "five known states in two frames, nothing to slot 2 (%d)", n);
    CHECK(strcmp(items(), "1:20:0=2/255 1:21:0=1/255 2:11:0=2/255 2:11:1=1/255 2:11:2=2/45") == 0,
          "each button and row with its state (%s)", items());
    CHECK((s_frames[0].dev_slot & 0x0F) == 1 && (s_frames[0].flags & RF_FLAG_ACK_REQ) && s_frames[0].payload[0] == 7 &&
          s_frames[0].payload[1] == 4 && s_frames[1].payload[1] == 1, "to slot 1, ACK requested, config v7, 4 + 1 items");

    clear_frames();
    rf_cmdstate_poll();
    CHECK(settle() == 0, "nothing changed: nothing sent");

    clear_frames();
    write_state("12\t1\t-1\tSufit 1\n12\t1\t-1\tSufit 2\n12\t2\t45\tKinkiet\n");
    rf_cmdstate_poll();
    settle();
    CHECK(strcmp(items(), "1:20:0=1/255 2:11:0=1/255") == 0, "a light turned off: only its button and row (%s)", items());

    clear_frames();
    unlink(s_state);
    rf_cmdstate_poll();
    settle();
    CHECK(strcmp(items(), "1:20:0=0/255 1:21:0=0/255 2:11:0=0/255 2:11:1=0/255 2:11:2=0/255") == 0,
          "the file gone (the reporter stopped): everything unknown, drawn as nothing (%s)", items());

    printf("[-] A remote that does not acknowledge gets it again when heard\n");
    clear_frames();
    s_no_ack = 1;
    write_state(text);
    rf_cmdstate_poll();
    settle();
    CHECK(s_nframes == 3, "three tries of the first frame, then it stops (%d)", s_nframes);
    s_no_ack = 0;
    clear_frames();
    rf_cmdstate_remote_heard(1, 0);
    settle();
    CHECK(strcmp(items(), "1:20:0=2/255 1:21:0=1/255 2:11:0=2/255 2:11:1=1/255 2:11:2=2/45") == 0,
          "heard: what it missed (%s)", items());
    clear_frames();
    rf_cmdstate_remote_heard(1, 0);
    CHECK(settle() == 0, "heard again with nothing missed: nothing sent");
    clear_frames();
    rf_cmdstate_remote_heard(1, 1);
    settle();
    CHECK(strcmp(items(), "1:20:0=2/255 1:21:0=1/255 2:11:0=2/255 2:11:1=1/255 2:11:2=2/45") == 0,
          "restarted: all of it again (%s)", items());

    printf("[-] A lost ACK: the remote may show the value the Hub counts as not sent\n");
    clear_frames();
    s_no_ack = 1; /* the frames arrive, their ACKs do not */
    write_state("12\t2\t-1\tSufit 1\n12\t2\t-1\tSufit 2\n12\t2\t45\tKinkiet\n");
    rf_cmdstate_poll();
    settle();
    CHECK(strstr(items(), "1:21:0=2/255") != NULL, "Sufit 2 turned on, not acknowledged (%s)", items());
    s_no_ack = 0;
    clear_frames();
    write_state(text); /* off again: the value the remote last acknowledged */
    rf_cmdstate_poll();
    settle();
    CHECK(strcmp(items(), "1:21:0=1/255 2:11:1=1/255") == 0, "off goes out all the same (%s)", items());
    clear_frames();
    rf_cmdstate_remote_heard(1, 0);
    CHECK(settle() == 0, "acknowledged: not sent again");

    printf("[-] A state file of more than 16 KB is read whole\n");
    char *big = malloc(96 * 24 * 100);
    size_t bl = 0;
    for (int d = 100; d < 196; d++)
        for (int c = 0; c < 24; c++)
            bl += (size_t)sprintf(big + bl, "%d\t1\t-1\tA command with a rather long name, no %02d\n", d, c);
    strcpy(big + bl, "12\t1\t-1\tSufit 1\n12\t1\t-1\tSufit 2\n12\t2\t45\tKinkiet\n");
    clear_frames();
    write_state(big);
    rf_cmdstate_poll();
    settle();
    CHECK(strcmp(items(), "1:20:0=1/255 2:11:0=1/255") == 0, "the last lines of %zu bytes count (%s)", strlen(big), items());
    free(big);
    write_state(text);
    rf_cmdstate_poll();
    settle();

    printf("[-] Only for the config the remote holds, and only to remotes that draw it\n");
    clear_frames();
    g_remote_versions[0].config_version = 8; /* a newer config is on its way */
    rf_cmdstate_remote_heard(1, 1);
    CHECK(settle() == 0, "another config version: nothing sent");
    g_remote_versions[0].config_version = 7;
    clear_frames();
    g_remote_versions[1].caps = RF_CAP_UI_STATE; /* slot 2 updated */
    targets(2, 7);
    rf_cmdstate_remote_heard(2, 1);
    settle();
    CHECK(strstr(items(), "1:20:0=2/255") && (s_frames[0].dev_slot & 0x0F) == 2, "slot 2, once it draws it, gets its states");

    printf("[-] The targets survive a Hub restart while the remote keeps that config\n");
    rf_cmdstate_set_files(s_state, s_dir); /* forgets everything in RAM, as a restart */
    clear_frames();
    rf_cmdstate_poll();
    settle();
    CHECK(strstr(items(), "2:11:2=2/45") != NULL, "read back from flash and sent (%s)", items());
    rf_cmdstate_set_files(s_state, s_dir);
    unlink(s_state);
    clear_frames();
    rf_cmdstate_remote_heard(1, 0);
    settle();
    CHECK(strstr(items(), "1:20:0=0/255") != NULL, "nothing reported after the restart: old marks are cleared (%s)", items());
    write_state(text);
    rf_cmdstate_set_files(s_state, s_dir);
    g_remote_versions[0].config_version = 9;
    g_remote_versions[1].config_version = 9;
    clear_frames();
    rf_cmdstate_poll();
    CHECK(settle() == 0, "a flash copy of another config version is not used");

    printf("[-] A new config draws nothing until told\n");
    clear_frames();
    rf_ui_targets_t empty = {0};
    rf_cmdstate_set_targets(1, 9, &empty);
    rf_cmdstate_set_targets(2, 9, &empty);
    rf_cmdstate_poll();
    CHECK(settle() == 0, "no targets: nothing sent");
    char path[96];
    snprintf(path, sizeof(path), "%s/rf_ui_targets_1.txt", s_dir);
    CHECK(access(path, F_OK) != 0, "and no flash copy kept");
    rf_ui_targets_t l = {0};
    int added = 0;
    for (int i = 0; i < RF_CMDSTATE_MAX_TARGETS + 5; i++) added += rf_ui_targets_add(&l, RF_UI_KIND_BUTTON, (uint8_t)i, 0, "12", "x") == 0;
    CHECK(added == RF_CMDSTATE_MAX_TARGETS, "at most %d targets (%d)", RF_CMDSTATE_MAX_TARGETS, added);
    CHECK(rf_ui_targets_add(&l, RF_UI_KIND_BUTTON, 0, 0, "12", "a\tb") != 0, "a name with a tab is refused");
    rf_ui_targets_free(&l);

    unlink(s_state);
    snprintf(path, sizeof(path), "rm -rf %s", s_dir);
    if (system(path) != 0) printf("cleanup failed\n");
    if (failures) {
        printf("test_rf_cmdstate: %d FAILED\n", failures);
        return 1;
    }
    printf("test_rf_cmdstate: all passed\n");
    return 0;
}
