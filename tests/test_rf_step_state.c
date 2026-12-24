/*
 * The step of a running switch, from hub_daemon to the remotes' radio frames: hub_daemon writes it
 * to a file at every progress frame (payload/source/activity_step_file.c), hub_rf reads the file
 * and sends RF_MSG_STEP_STATE (payload/source/rf_step_state.c). Checked here: what the frame says;
 * only the remotes that report RF_CAP9_STEP_STATE and are awake get one, none during a config push, a
 * plugin transfer or the push of an IR config; one frame per change, the newest step, and one more with every answer to the
 * remote's query; a failure is not lost to the step that follows, to the end of the switch or to an
 * answer that comes before the end notice; nothing for another switch.
 * The radio and the clock are stubs.
 */
#include "activity_step_file.h"
#include "rf_blob.h"
#include "rf_plugin.h"
#include "rf_spi.h"
#include "rf_step_state.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

uint8_t g_tx_seq;
int g_rf_fd = 1;
volatile bool g_config_push_running;
static bool s_plugin_busy;
bool rf_plugin_busy(void) { return s_plugin_busy; }
static bool s_blob_busy;
bool rf_blob_busy(void) { return s_blob_busy; }
paired_remote_t g_paired_remotes[MAX_PAIRED_REMOTES];
remote_version_t g_remote_versions[MAX_PAIRED_REMOTES];

static uint64_t s_now_ms = 100000;
uint64_t get_monotonic_ms(void) { return s_now_ms; }
static int s_companion;
bool is_companion_slot(uint8_t slot) { return slot == s_companion; }

static rf_frame_t s_sent[64];
static int s_n;
int rf_send_frame(rf_frame_t *f) {
    if (s_n < 64) s_sent[s_n++] = *f;
    return 0;
}

static int failures;
#define CHECK(cond, ...) do { if (cond) printf("  [PASS] "); else { printf("  [FAIL] "); failures++; } printf(__VA_ARGS__); printf("\n"); } while (0)

static void heard(int slot) { g_paired_remotes[slot - 1].last_seen_mono_s = (uint32_t)(s_now_ms / 1000); }

static void begin(const char *act, int total) { activity_step_note(act, ORCH_STATE_STARTING, 0, total, 0, NULL); }

static void step(const char *act, int nr, const char *result, const char *reason, const char *dev, const char *cmd) {
    orch_frame_t f = { .result = result, .complete = "", .reason = reason, .device = dev, .command = cmd };
    activity_step_note(act, ORCH_STATE_STARTING, nr, 6, 0, &f);
}

/* The frames of slot since the last call: their number, and the last one */
static int take(int slot, rf_frame_t *last) {
    int n = 0;
    for (int i = 0; i < s_n; i++) {
        if (s_sent[i].dev_slot != slot) continue;
        n++;
        if (last) *last = s_sent[i];
    }
    s_n = 0;
    return n;
}

/* A new switch, slot 1 showing steps and awake */
static void fresh(const char *path) {
    memset(g_paired_remotes, 0, sizeof(g_paired_remotes));
    memset(g_remote_versions, 0, sizeof(g_remote_versions));
    g_paired_remotes[0].slot = 1;
    g_paired_remotes[0].active = true;
    g_remote_versions[0].caps9 = RF_CAP9_DEVICE_ICONS | RF_CAP9_STEP_STATE;
    g_config_push_running = false;
    s_companion = 0;
    heard(1);
    s_n = 0;
    activity_step_set_file(path);
    rf_step_set_file(path);
    begin("51", 6);
}

static unsigned long long serial_in(const char *path) {
    unsigned long long n = 0;
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    if (fscanf(f, "%llu", &n) != 1) n = 0;
    fclose(f);
    return n;
}

/* The daemon after a restart: a process of its own, whose count begins anew. It writes when told. */
static pid_t s_restarted;
static int s_go[2];
static void prepare_restart(const char *path) {
    if (pipe(s_go) != 0 || (s_restarted = fork()) < 0) { perror("fork"); exit(1); }
    if (s_restarted) return;
    char c;
    if (read(s_go[0], &c, 1) != 1) _exit(1);
    activity_step_set_file(path);
    begin("51", 6);
    _exit(0);
}

int main(void) {
    char path[] = "/tmp/hng-step-XXXXXX";
    int fd = mkstemp(path);
    if (fd < 0) { perror("mkstemp"); return 1; }
    close(fd);
    prepare_restart(path);
    rf_frame_t f;

    printf("the frame\n");
    fresh(path);
    rf_step_poll("51");
    CHECK(take(1, NULL) == 0, "a switch that only begins sends no step");
    step("51", 2, "acked", "", "1234", "PowerToggle");
    rf_step_poll("51");
    CHECK(take(1, &f) == 1 && f.msg_type == RF_MSG_STEP_STATE && f.flags == 0, "one frame, not acknowledged");
    CHECK(f.payload[0] == RF_STEP_ACKED && f.payload[1] == rf_step_tag("51") && f.payload[2] == 2 && f.payload[3] == 6 &&
          f.payload[4] == RF_STEP_WHY_NONE && !memcmp(&f.payload[5], "1234\0\0\0\0", 8) &&
          !memcmp(&f.payload[13], "PowerToggle\0", 12), "state, switch, step 2 of 6, device, command");

    static const struct { const char *result, *reason; uint8_t state, why; } k[] = {
        { "waiting", "", RF_STEP_WAITING, RF_STEP_WHY_NONE },
        { "sent", "", RF_STEP_SENT, RF_STEP_WHY_NONE },
        { "verified", "", RF_STEP_VERIFIED, RF_STEP_WHY_NONE },
        { "skipped", "already on", RF_STEP_SKIPPED, RF_STEP_WHY_ALREADY_ON },
        { "skipped", "already off", RF_STEP_SKIPPED, RF_STEP_WHY_ALREADY_OFF },
        { "skipped", "already on HDMI 2", RF_STEP_SKIPPED, RF_STEP_WHY_ALREADY_SET },
        { "failed", "no acknowledgement", RF_STEP_FAILED, RF_STEP_WHY_NO_ANSWER },
        { "failed", "host not connected", RF_STEP_FAILED, RF_STEP_WHY_NOT_CONNECTED },
        { "failed", "no Bluetooth link", RF_STEP_FAILED, RF_STEP_WHY_NOT_CONNECTED },
        { "failed", "the device state says off", RF_STEP_FAILED, RF_STEP_WHY_NOT_CONFIRMED },
        { "sent", "device state unknown", RF_STEP_SENT, RF_STEP_WHY_NONE },
        { "failed", "the plugin refused it", RF_STEP_FAILED, RF_STEP_WHY_REFUSED },
        { "failed", "something new", RF_STEP_FAILED, RF_STEP_WHY_NONE },
        { "teleported", "", RF_STEP_SENT, RF_STEP_WHY_NONE },
        { NULL, "", RF_STEP_PAUSE, RF_STEP_WHY_NONE },
    };
    for (size_t i = 0; i < sizeof(k) / sizeof(k[0]); i++) {
        step("51", 3, k[i].result, k[i].reason, "1234", "InputHdmi1");
        rf_step_poll("51");
        CHECK(take(1, &f) == 1 && f.payload[0] == k[i].state && f.payload[4] == k[i].why, "%s (%s): state %u, reason %u",
              k[i].result ? k[i].result : "a pause", k[i].reason, f.payload[0], f.payload[4]);
    }
    orch_frame_t ask = { .result = "waiting", .complete = "ack", .reason = "no acknowledgement", .ask_ms = 60000,
                         .device = "1234", .command = "PowerOn" };
    activity_step_note("51", ORCH_STATE_STARTING, 3, 6, 0, &ask);
    rf_step_poll("51");
    CHECK(take(1, &f) == 1 && f.payload[0] == RF_STEP_ASK, "a step that waits for the user's answer");
    step("51", 4, "sent", "tab\there", "12345678901", "Lautst\xc3\xa4rke\xc3\xa4\xc3\xa4");
    rf_step_poll("51");
    CHECK(take(1, &f) == 1 && !memcmp(&f.payload[5], "12345678", 8) && !memcmp(&f.payload[13], "Lautst\xc3\xa4rke\0", 12),
          "a long name is cut on a character");
    step("51", 4, "sent", "", "a\tb", "C\nD");
    rf_step_poll("51");
    CHECK(take(1, &f) == 1 && !memcmp(&f.payload[5], "a b\0", 4) && !memcmp(&f.payload[13], "C D\0", 4),
          "a tab or a line end in a name does not break the file's line");

    printf("an If step (docs/ACTIVITY_FSM_DESIGN.md 4.1)\n");
    orch_frame_t cond = { .result = "waiting", .complete = "", .reason = "", .device = "1234", .command = "" };
    activity_step_note("51", ORCH_STATE_STARTING, 4, 9, 0, &cond);
    rf_step_poll("51");
    CHECK(take(1, &f) == 1 && f.payload[0] == RF_STEP_WAITING && !memcmp(&f.payload[5], "1234\0", 5) && f.payload[2] == 4,
          "one that waits for a state names its device");
    cond.result = "decided";
    cond.branch = "then";
    activity_step_note("51", ORCH_STATE_STARTING, 4, 9, 0, &cond);
    rf_step_poll("51");
    CHECK(take(1, &f) == 1 && f.payload[0] == RF_STEP_PAUSE && !f.payload[5], "one that has decided sends nothing, so it names no device");
    orch_frame_t out = { .result = "not_taken", .complete = "", .reason = "", .device = "", .command = "", .branch = "else", .last_step = 7 };
    activity_step_note("51", ORCH_STATE_STARTING, 5, 9, 0, &out);
    rf_step_poll("51");
    CHECK(take(1, NULL) == 0, "the branch that does not run gives no frame");

    printf("one frame per change, and one more whenever the remote asks\n");
    fresh(path);
    step("51", 1, "sent", "", "1", "A");
    step("51", 2, "sent", "", "1", "B");
    rf_step_poll("51");
    CHECK(take(1, &f) == 1 && f.payload[13] == 'B', "two steps between two looks: the newest one");
    rf_step_poll("51");
    rf_step_poll("51");
    CHECK(take(1, NULL) == 0, "no news: no frame");
    rf_step_after_switch_answer(1);
    CHECK(take(1, &f) == 1 && f.payload[13] == 'B', "the remote asks: the step once more");
    rf_step_after_switch_answer(1);
    CHECK(take(1, &f) == 1 && f.payload[13] == 'B', "and again: a remote in its cradle also asks with its screen off");
    step("51", 2, "sent", "", "1", "B");
    rf_step_poll("51");
    CHECK(take(1, NULL) == 1, "the same step reported again is a change");

    printf("who gets it\n");
    fresh(path);
    g_paired_remotes[1] = g_paired_remotes[2] = g_paired_remotes[0];
    g_paired_remotes[1].slot = 2;
    g_paired_remotes[2].slot = 3;
    g_remote_versions[1].caps9 = RF_CAP9_DEVICE_ICONS; /* an older remote */
    g_remote_versions[2].caps9 = RF_CAP9_STEP_STATE;
    s_companion = 3;
    step("51", 1, "sent", "", "1", "A");
    rf_step_poll("51");
    CHECK(s_n == 1 && s_sent[0].dev_slot == 1, "not a remote without the capability, not a companion remote");
    s_n = 0;
    rf_step_after_switch_answer(2);
    rf_step_after_switch_answer(3);
    CHECK(s_n == 0, "nor when they ask");
    s_now_ms += 5000; /* slot 1 is not heard any more: its screen is off */
    step("51", 2, "sent", "", "1", "B");
    rf_step_poll("51");
    CHECK(take(1, NULL) == 0, "a remote that sleeps gets none");
    heard(1);
    rf_step_after_switch_answer(1);
    CHECK(take(1, &f) == 1 && f.payload[13] == 'B', "it wakes up and asks: where the switch is now");
    g_config_push_running = true;
    step("51", 3, "sent", "", "1", "C");
    rf_step_poll("51");
    rf_step_after_switch_answer(1);
    CHECK(take(1, NULL) == 0, "none during a config push");
    g_config_push_running = false;
    s_plugin_busy = true;
    rf_step_after_switch_answer(1);
    CHECK(take(1, NULL) == 0, "none during a plugin transfer");
    s_plugin_busy = false;
    s_blob_busy = true;
    rf_step_after_switch_answer(1);
    CHECK(take(1, NULL) == 0, "none while a remote gets its IR config");
    s_blob_busy = false;
    rf_step_after_switch_answer(1);
    CHECK(take(1, &f) == 1 && f.payload[13] == 'C', "after it the remote gets the step");
    g_paired_remotes[0].link_lost = true;
    step("51", 4, "sent", "", "1", "D");
    rf_step_poll("51");
    CHECK(take(1, NULL) == 0, "none to a lost link");
    g_paired_remotes[0].link_lost = false;
    g_paired_remotes[0].active = false;
    step("51", 5, "sent", "", "1", "E");
    rf_step_poll("51");
    CHECK(take(1, NULL) == 0, "none to a slot that is not paired any more");

    printf("a failure is not lost\n");
    fresh(path);
    step("51", 1, "failed", "no acknowledgement", "1", "A");
    step("51", 2, "sent", "", "1", "B");
    rf_step_poll("51");
    CHECK(s_n == 2 && s_sent[0].payload[0] == RF_STEP_FAILED && s_sent[0].payload[13] == 'A' && s_sent[1].payload[13] == 'B',
          "the step after it follows at once: the failure, then the step");
    s_n = 0;
    step("51", 3, "sent", "", "1", "C");
    rf_step_poll("51");
    CHECK(take(1, &f) == 1 && f.payload[13] == 'C', "the failure is no news at the next step");
    rf_step_after_switch_answer(1);
    CHECK(s_n == 2 && s_sent[0].payload[0] == RF_STEP_FAILED && s_sent[1].payload[13] == 'C', "the remote asks: the failure with the step");
    s_n = 0;
    rf_step_after_switch_answer(1);
    CHECK(take(1, &f) == 1 && f.payload[13] == 'C', "once: at the next question the step alone");
    rf_step_end();
    CHECK(take(1, &f) == 1 && f.payload[0] == RF_STEP_FAILED && f.payload[13] == 'A',
          "the end: the failure again, for a remote whose screen was off");

    fresh(path);
    step("51", 1, "sent", "", "1", "A");
    rf_step_poll("51");
    s_n = 0;
    step("51", 2, "failed", "refused", "1", "B");
    activity_step_note("51", ORCH_STATE_IDLE, 0, 0, 0, NULL); /* "Transition failed" */
    g_paired_remotes[1] = g_paired_remotes[0];
    g_paired_remotes[1].slot = 2;
    g_remote_versions[1].caps9 = RF_CAP9_STEP_STATE;
    rf_step_before_plain_answer(2);
    CHECK(s_n == 1 && s_sent[0].dev_slot == 2 && s_sent[0].payload[0] == RF_STEP_FAILED && s_sent[0].payload[13] == 'B',
          "the last step fails, the switch is over, a remote asks before the loop looks: it gets the failure first");
    s_n = 0;
    rf_step_end();
    CHECK(s_n == 2 && s_sent[0].dev_slot == 1 && s_sent[0].payload[0] == RF_STEP_FAILED && s_sent[0].payload[13] == 'B',
          "the other one gets it before the end notice");
    s_n = 0;
    rf_step_after_switch_answer(1);
    rf_step_before_plain_answer(1);
    rf_step_poll("");
    rf_step_end();
    CHECK(s_n == 0, "nothing after the end");
    g_paired_remotes[1].active = false;

    printf("which switch\n");
    rf_step_poll("51");
    CHECK(s_n == 0, "the next switch to the same activity: not the steps of the last one");
    begin("51", 6);
    step("51", 1, "sent", "", "1", "A");
    rf_step_poll("51");
    CHECK(take(1, &f) == 1 && f.payload[0] == RF_STEP_SENT, "but its own, and the old failure is gone");
    rf_step_poll("");
    rf_step_after_switch_answer(1);
    CHECK(take(1, &f) == 1 && f.payload[13] == 'A', "a target that cannot be read for a moment ends nothing");
    rf_step_poll("52");
    rf_step_after_switch_answer(1);
    CHECK(s_n == 0, "another switch took over: no step of the old one");
    step("51", 2, "sent", "", "1", "B");
    rf_step_poll("52");
    CHECK(s_n == 0, "nor one the old switch still reports");
    begin("52", 6);
    step("52", 1, "sent", "", "1", "A");
    rf_step_poll("52");
    CHECK(take(1, &f) == 1 && f.payload[1] == rf_step_tag("52") && rf_step_tag("51") != rf_step_tag("52"), "the frame names its switch");
    orch_frame_t tail = { .result = "failed", .complete = "", .reason = "refused", .tail = 1, .device = "1", .command = "T" };
    activity_step_note("52", ORCH_STATE_STARTING, 9, 9, 0, &tail);
    rf_step_poll("52");
    CHECK(s_n == 0, "a step after the switch is not shown");
    begin("-1", 3);
    step("-1", 1, "sent", "", "1", "PowerOff");
    rf_step_poll("-1");
    CHECK(take(1, NULL) == 1, "a power off has steps too");

    unsigned long long before = serial_in(path);
    int status = -1;
    usleep(200000); /* past the numbers this test has run ahead of the clock */
    if (write(s_go[1], "g", 1) != 1 || waitpid(s_restarted, &status, 0) != s_restarted) status = -1;
    CHECK(status == 0 && before && serial_in(path) > before, "the daemon restarts: its numbers go on, none comes twice (%llu, %llu)",
          before, serial_in(path));

    activity_step_clear();
    rf_step_poll("-1");
    CHECK(access(path, F_OK) != 0 && s_n == 0, "no file: no frame");
    rf_step_t s;
    CHECK(rf_step_parse("", &s) != 0 && rf_step_parse("12 51 1", &s) != 0 && rf_step_parse("x\t51\t1\t1\tsent\t0\t\t\t\n", &s) != 0,
          "a line that is no step is left out");

    printf(failures ? "[-] test_rf_step_state: %d check(s) failed\n" : "[+] test_rf_step_state: all checks passed\n", failures);
    return failures != 0;
}
