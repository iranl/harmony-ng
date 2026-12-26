/*
 * hub_rf's side of the reported command states on the remotes' screens (payload/source/
 * rf_cmdstate.c): the daemon's state file (device_state.h DEVICE_STATE_CMD_FILE) read, each
 * change sent as RF_MSG_UI_STATE to the buttons and device rows of the config the remote holds,
 * four items to a frame, acknowledged; nothing to a remote without RF_CAP_UI_STATE or with
 * another config version; what a remote did not acknowledge goes again when it is heard, and all
 * of it after a restart; nothing during a transfer, nothing to a remote whose link is lost; the
 * targets kept on flash for a Hub restart and forgotten with the slot.
 * The radio is a stub.
 *
 * Build: gcc -Wall -O2 -Ipayload/source tests/test_rf_cmdstate.c payload/source/rf_cmdstate.c -lpthread
 */
#include "rf_cmdstate.h"
#include "rf_spi.h"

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
static volatile int s_block;                 /* a send waits until this is 0 */
static void (*volatile s_on_send)(int n);    /* called in a send, before its answer */
static volatile int s_held;
static bool hold(void) { return s_held != 0; }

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
    int n = s_nframes;
    pthread_mutex_unlock(&s_lock);
    if (s_on_send) s_on_send(n);
    while (s_block) usleep(1000);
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

static void hold_after_first(int n) {
    if (n == 1) s_held = 1;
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
    CHECK(rf_cmdstate_lookup(text, "12", "SUFIT 1", &lv) == RF_UI_STATE_ON, "the name without case");
    CHECK(rf_cmdstate_lookup(text, "1", "Sufit 1", &lv) == RF_UI_STATE_UNKNOWN, "a device id that is the start of another does not match");
    CHECK(rf_cmdstate_lookup(text, "12", "Nothing", &lv) == RF_UI_STATE_UNKNOWN, "a command not in the file is unknown");
    CHECK(rf_cmdstate_lookup(NULL, "12", "Sufit 1", &lv) == RF_UI_STATE_UNKNOWN, "no file: unknown");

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
    write_state("12\t1\t-1\tSufit 1\n12\t1\t-1\tSufit 2\n12\t2\t80\tKinkiet\n");
    rf_cmdstate_poll();
    settle();
    CHECK(strcmp(items(), "2:11:2=2/80") == 0, "only the level changed: that row (%s)", items());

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
    rf_cmdstate_poll();
    settle();
    CHECK(strcmp(items(), "1:20:0=2/255 1:21:0=1/255 2:11:0=2/255 2:11:1=1/255 2:11:2=2/45") == 0,
          "the versions agree: sent at the next poll, without a new change (%s)", items());
    clear_frames();
    g_remote_versions[1].caps = RF_CAP_UI_STATE; /* slot 2 updated */
    targets(2, 7);
    rf_cmdstate_remote_heard(2, 1);
    settle();
    CHECK(strstr(items(), "1:20:0=2/255") && (s_frames[0].dev_slot & 0x0F) == 2, "slot 2, once it draws it, gets its states");

    printf("[-] Nothing during a config push, a plugin transfer or an OTA\n");
    rf_cmdstate_set_hold(hold);
    s_held = 1;
    clear_frames();
    write_state("12\t1\t-1\tSufit 1\n12\t1\t-1\tSufit 2\n12\t2\t45\tKinkiet\n");
    rf_cmdstate_poll();
    rf_cmdstate_remote_heard(1, 1);
    CHECK(settle() == 0, "held: a change and a restarted remote send nothing");
    s_held = 0;
    rf_cmdstate_poll();
    settle();
    CHECK(strstr(items(), "1:20:0=1/255") != NULL, "after it: sent at the next poll (%s)", items());
    clear_frames();
    s_on_send = hold_after_first;
    rf_cmdstate_remote_heard(1, 1); /* five items, two frames */
    settle();
    CHECK(s_nframes == 1, "it starts during a send: the send stops after its frame (%d)", s_nframes);
    s_on_send = NULL;
    s_held = 0;
    clear_frames();
    rf_cmdstate_poll();
    settle();
    CHECK(strcmp(items(), "2:11:2=2/45") == 0, "and the rest goes after it (%s)", items());
    clear_frames();
    rf_cmdstate_push_failed(1);
    rf_cmdstate_poll();
    settle();
    CHECK(s_nframes == 2 && strstr(items(), "1:20:0=1/255") && strstr(items(), "2:11:2=2/45"),
          "a push that failed: all values go again (%s)", items());
    rf_cmdstate_set_hold(NULL);

    printf("[-] A lost link, an inactive slot\n");
    clear_frames();
    g_paired_remotes[0].link_lost = true;
    g_paired_remotes[1].active = false;
    write_state(text);
    rf_cmdstate_poll();
    CHECK(settle() == 0, "asleep, or no remote in the slot: nothing sent");
    g_paired_remotes[0].link_lost = false;
    rf_cmdstate_poll();
    settle();
    CHECK(strcmp(items(), "1:20:0=2/255 2:11:0=2/255") == 0, "the link is back: what changed (%s)", items());
    g_paired_remotes[1].active = true;
    rf_cmdstate_poll();
    settle();

    printf("[-] One send at a time, and none for an older list or start counts\n");
    clear_frames();
    s_block = 1;
    write_state("12\t1\t-1\tSufit 1\n12\t1\t-1\tSufit 2\n12\t2\t45\tKinkiet\n");
    g_paired_remotes[1].active = false;
    rf_cmdstate_poll();
    CHECK(settle() == 1, "a send waits for its ACK");
    write_state(text);
    rf_cmdstate_poll();
    CHECK(settle() == 1, "a change meanwhile starts no second one");
    targets(1, 7); /* a push delivered a new list: the frame under way belongs to the old one */
    rf_cmdstate_poll();
    CHECK(settle() == 1, "nor does a new list");
    s_block = 0;
    settle();
    clear_frames();
    rf_cmdstate_poll();
    settle();
    CHECK(strcmp(items(), "1:20:0=2/255 1:21:0=1/255 2:11:0=2/255 2:11:1=1/255 2:11:2=2/45") == 0,
          "then all of the new list goes: the old frame's ACK counts for nothing (%s)", items());
    clear_frames();
    s_block = 1;
    rf_cmdstate_remote_heard(1, 1);
    CHECK(settle() == 1, "two frames due, the first under way");
    rf_cmdstate_remote_heard(1, 1); /* restarted again */
    s_block = 0;
    settle();
    CHECK(s_nframes == 1, "the remote restarted meanwhile: the old send ends (%d)", s_nframes);
    clear_frames();
    rf_cmdstate_poll();
    settle();
    CHECK(strcmp(items(), "1:20:0=2/255 1:21:0=1/255 2:11:0=2/255 2:11:1=1/255 2:11:2=2/45") == 0,
          "and all of it goes again (%s)", items());
    g_paired_remotes[1].active = true;
    rf_cmdstate_poll();
    settle();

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

    printf("[-] The slot's remote is gone\n");
    char gone[96];
    snprintf(gone, sizeof(gone), "%s/rf_ui_targets_1.txt", s_dir);
    targets(1, 9);
    CHECK(access(gone, F_OK) == 0, "a flash copy");
    rf_cmdstate_forget(1);
    clear_frames();
    rf_cmdstate_remote_heard(1, 1);
    CHECK(settle() == 0 && access(gone, F_OK) != 0, "forgotten in memory and on flash");
    char name63[64];
    memset(name63, 'n', 63);
    name63[63] = '\0';
    rf_ui_targets_t l63 = {0};
    CHECK(rf_ui_targets_add(&l63, RF_UI_KIND_BUTTON, 3, 0, "12", name63) == 0, "a name of 63 bytes");
    rf_cmdstate_set_targets(1, 9, &l63);
    rf_ui_targets_free(&l63);
    char line63[96];
    snprintf(line63, sizeof(line63), "12\t2\t-1\t%s\n", name63);
    write_state(line63);
    rf_cmdstate_set_files(s_state, s_dir); /* from flash */
    rf_cmdstate_poll();
    settle();
    CHECK(strcmp(items(), "1:3:0=2/255") == 0, "kept on flash and found in the file (%s)", items());
    write_state(text);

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
    rf_ui_targets_t first = {0}, rest = {0};
    rf_ui_targets_add(&first, RF_UI_KIND_BUTTON, 1, 0, "12", "b");
    for (int i = 0; i < RF_CMDSTATE_MAX_TARGETS; i++) rf_ui_targets_add(&rest, RF_UI_KIND_DEV_CMD, 0, (uint8_t)i, "12", "r");
    rf_ui_targets_append(&first, &rest);
    CHECK(first.n == RF_CMDSTATE_MAX_TARGETS && first.t[0].kind == RF_UI_KIND_BUTTON && first.t[1].kind == RF_UI_KIND_DEV_CMD &&
          first.full, "rows after the buttons, as far as they fit");
    rf_ui_targets_free(&first);
    rf_ui_targets_free(&rest);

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
