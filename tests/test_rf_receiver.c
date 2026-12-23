/*
 * What the receiver on a remote's volume keys reports, sent to the remote
 * (payload/source/rf_receiver.c): the device comes from each slot's own VolumeUp key, only remotes
 * that report RF_CAP9_RECEIVER get it, a change of the volume alone is one frame, a device that
 * reports nothing shows nothing, and what a remote did not acknowledge goes again, whole, when it
 * is heard. The maps and the radio are stubs.
 */
#include "rf_receiver.h"
#include "rf_keymap.h"
#include "rf_spi.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

uint8_t g_tx_seq;
volatile bool g_config_push_running;
paired_remote_t g_paired_remotes[MAX_PAIRED_REMOTES];
remote_version_t g_remote_versions[MAX_PAIRED_REMOTES];

static int failures;
#define CHECK(cond, ...) do { if (cond) { printf("  [PASS] "); } else { printf("  [FAIL] "); failures++; } printf(__VA_ARGS__); printf("\n"); } while (0)

static const char *s_act = "1";
static const char *s_vol_dev[MAX_PAIRED_REMOTES + 1];
void get_current_activity(char *out, size_t outlen) { snprintf(out, outlen, "%s", s_act); }
bool rf_keymap_volume_device(uint8_t slot, const char *act_id, char *out, size_t out_len) {
    (void)act_id;
    if (!s_vol_dev[slot]) return false;
    snprintf(out, out_len, "%s", s_vol_dev[slot]);
    return true;
}

static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;
static rf_frame_t s_sent[64];
static int s_n;
static int s_fail_from = -1; /* frames from this one on are not acknowledged */
int rf_send_frame_acked(rf_frame_t *frame, int timeout_ms) {
    (void)timeout_ms;
    pthread_mutex_lock(&s_lock);
    int rc = s_fail_from >= 0 && s_n >= s_fail_from ? -1 : 0;
    if (s_n < 64) s_sent[s_n++] = *frame;
    pthread_mutex_unlock(&s_lock);
    return rc;
}

/* The frames one poll sent */
static int poll_sent(void) {
    pthread_mutex_lock(&s_lock);
    s_n = 0;
    pthread_mutex_unlock(&s_lock);
    rf_receiver_poll();
    usleep(60000);
    pthread_mutex_lock(&s_lock);
    int n = s_n;
    pthread_mutex_unlock(&s_lock);
    return n;
}

static char s_path[64], s_tmp[72];
static void state(const char *text) {
    FILE *f = fopen(s_tmp, "w");
    if (!f) exit(2);
    fputs(text, f);
    fclose(f);
    rename(s_tmp, s_path);
}

static int part(int i) { return s_sent[i].payload[0]; }
static int flags(int i) { return s_sent[i].payload[2]; }
static const char *text(int i) {
    static char t[32];
    snprintf(t, sizeof(t), "%.23s", (const char *)&s_sent[i].payload[2]);
    return t;
}

int main(void) {
    printf("hub_rf: the receiver on the volume keys\n");
    uint8_t raw[32] = {0};
    raw[0] = 0x12; raw[2] = 0x40; raw[3] = RF_MSG_RECEIVER_INFO;
    CHECK(rf_is_valid_frame(raw, 30), "RF_MSG_RECEIVER_INFO passes the short frame check");
    memset(raw, 0, sizeof(raw));
    raw[0] = RF_REPORT_ID; raw[2] = RF_SUBID_HUB; raw[4] = 0x40; raw[5] = RF_MSG_RECEIVER_INFO;
    CHECK(rf_is_valid_frame(raw, 32), "and the long one");

    snprintf(s_path, sizeof(s_path), "/tmp/test_rf_receiver.%d", (int)getpid());
    snprintf(s_tmp, sizeof(s_tmp), "%s.tmp", s_path);
    unlink(s_path);
    rf_receiver_set_state_file(s_path);
    g_paired_remotes[1].active = true;  /* slot 2 shows it */
    g_remote_versions[1].caps9 = RF_CAP9_RECEIVER;
    g_paired_remotes[2].active = true;  /* slot 3: older firmware */
    g_remote_versions[2].caps9 = RF_CAP9_DEVICE_ICONS;
    s_vol_dev[2] = s_vol_dev[3] = "61234567";

    CHECK(poll_sent() == 1 && (s_sent[0].dev_slot & 0x0F) == 2 && flags(0) == 0, "at the start the remote is told once that there is nothing");
    CHECK(poll_sent() == 0, "and only once");

    state("[{\"device\":\"61234567\",\"volume\":0.454,\"muted\":false,\"volumeText\":\"45.5\",\"soundMode\":\"A.F.D. Multi\",\"signal\":\"Dolby D+ 5.1\"},"
          "{\"device\":\"9\",\"volume\":0.1}]");
    int n = poll_sent();
    CHECK(n == 3 && part(0) == RF_RCV_PART_LEVEL && part(1) == RF_RCV_PART_MODE && part(2) == RF_RCV_PART_SIGNAL, "the level, the mode and the signal (%d frames)", n);
    CHECK(flags(0) == (RF_RCV_SHOWN | RF_RCV_HAS_MODE | RF_RCV_HAS_SIGNAL) && s_sent[0].payload[3] == 45 &&
          memcmp(&s_sent[0].payload[4], "6123", 4) == 0 && strcmp((char *)&s_sent[0].payload[8], "45.5") == 0, "the first carries 45, the device and 45.5");
    CHECK(strcmp(text(1), "A.F.D. Multi") == 0, "mode %s", text(1));
    CHECK(strcmp(text(2), "Dolby D+ 5.1") == 0, "signal %s", text(2));
    CHECK(s_sent[1].payload[1] == s_sent[0].payload[1] && (s_sent[0].flags & RF_FLAG_ACK_REQ), "one sequence number, ACK requested");
    CHECK(poll_sent() == 0, "nothing new: nothing sent");

    state("[{\"device\":\"61234567\",\"volume\":0.46,\"muted\":true,\"volumeText\":\"46\",\"soundMode\":\"A.F.D. Multi\",\"signal\":\"Dolby D+ 5.1\"}]");
    CHECK(poll_sent() == 1 && flags(0) == (RF_RCV_SHOWN | RF_RCV_MUTED | RF_RCV_SAME_TEXTS), "volume and mute alone are one frame");

    state("[{\"device\":\"61234567\",\"input\":\"TV\",\"volume\":0.46,\"muted\":true,\"volumeText\":\"46\",\"soundMode\":\"A.F.D. Multi\",\"signal\":\"Dolby D+ 5.1\"}]");
    n = poll_sent();
    CHECK(n == 4 && (flags(0) & RF_RCV_HAS_INPUT) && part(3) == RF_RCV_PART_INPUT && strcmp(text(3), "TV") == 0, "another input: its name goes too (%d frames)", n);

    s_fail_from = 1;
    state("[{\"device\":\"61234567\",\"volume\":0.46,\"soundMode\":\"Stereo\"}]");
    n = poll_sent();
    CHECK(n == 4, "a part without an ACK is tried 3 times (%d frames)", n);
    s_fail_from = -1;
    CHECK(poll_sent() == 0, "then not again until the remote is heard");
    rf_receiver_remote_heard(2, 0);
    CHECK(poll_sent() == 2 && flags(0) == (RF_RCV_SHOWN | RF_RCV_HAS_MODE) && strcmp(text(1), "Stereo") == 0, "heard: the whole state goes");
    rf_receiver_remote_heard(2, 0);
    CHECK(poll_sent() == 0, "heard again: nothing new");
    rf_receiver_remote_heard(2, 1);
    CHECK(poll_sent() == 2 && !(flags(0) & RF_RCV_SAME_TEXTS), "a remote that restarted gets everything");

    g_config_push_running = true;
    s_act = "-1";
    CHECK(poll_sent() == 0, "nothing goes out during a config push");
    g_config_push_running = false;
    CHECK(poll_sent() == 1 && flags(0) == 0, "no activity: nothing to show");
    s_act = "1";
    CHECK(poll_sent() == 2, "the activity runs: shown again");
    s_vol_dev[2] = "9";
    CHECK(poll_sent() == 1 && flags(0) == 0, "VolumeUp reaches a device that reports nothing: nothing to show");
    state("[{\"device\":\"9\",\"soundMode\":\"abcdefghijklmnopqrstuv\\u00e9\"}]");
    CHECK(poll_sent() == 2 && s_sent[0].payload[3] == RF_RCV_NO_VOLUME && strcmp(text(1), "abcdefghijklmnopqrstuv") == 0,
          "no volume, and a long text ends on a whole character (%s)", text(1));
    state("not json");
    CHECK(poll_sent() == 1 && flags(0) == 0, "a file that is not JSON: nothing to show");
    unlink(s_path);
    CHECK(poll_sent() == 0, "no file: still nothing");

    rf_receiver_set_state_file(NULL);
    printf(failures ? "test_rf_receiver: %d FAILED\n" : "test_rf_receiver: all passed\n", failures);
    return failures ? 1 : 0;
}
