/* Two activities side by side on the RF link (RF_MSG_BESIDE, docs/API.md 4.4c), run through the real hub_rf
 * sources (main renamed, /dev/rfspi a socket pair, /tmp/activity_beside under HARMONY_MOCK_DIR or as it is):
 * the frame goes before every report of the running activity to a remote with RF_CAP9_BESIDE and to no other,
 * "none" five times only, not with the start of a switch; and RF_ACT_REQ_ALL_OFF is a request of its own. */
#undef main
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include "rf_state.h"
#include "rf_spi.h"
#include "rf_sync.h"
#include "rf_keymap.h"

static int s_failures;
#define CHECK(cond, ...) do { if (!(cond)) { printf("  [FAIL] " __VA_ARGS__); printf("\n"); s_failures++; } } while (0)

static int s_all, s_plain;
void __wrap_enqueue_remote_power_off_all(void) { s_all++; }
void __wrap_enqueue_remote_activity(const char *act_id) { s_plain += strcmp(act_id, "-1") == 0; }

static int s_radio;
/* the frames sent since the last call: how many RF_MSG_BESIDE, the id of the last one, and whether each came
 * right before an activity report */
static int beside_frames(char id[13], int *ordered, int *reports) {
    uint8_t r[64], last = 0;
    int n = 0;
    *ordered = 1;
    *reports = 0;
    while (recv(s_radio, r, sizeof(r), MSG_DONTWAIT) == 30) {
        if (r[3] == RF_MSG_BESIDE) {
            n++;
            memcpy(id, &r[5], 12);
            id[12] = '\0';
            CHECK(rf_is_valid_frame(r, 30), "the remote drops the frame as an unknown type");
        }
        if (r[3] == RF_MSG_ACTIVITY_SYNC) (*reports)++;
        if (last == RF_MSG_BESIDE && r[3] != RF_MSG_ACTIVITY_SYNC) *ordered = 0;
        last = r[3];
    }
    return n;
}
static void side(const char *text) {
    unlink("/tmp/activity_beside");
    FILE *f = text ? fopen("/tmp/activity_beside", "w") : NULL;
    if (f) { fputs(text, f); fclose(f); }
}

int main(void) {
    int sv[2], ordered, reports;
    char id[13] = "";
    if (socketpair(AF_UNIX, SOCK_SEQPACKET, 0, sv) != 0) return 1;
    g_rf_fd = sv[0];
    s_radio = sv[1];
    g_has_paired_device = true;
    for (int i = 0; i < 2; i++) {
        g_paired_remotes[i].slot = (uint8_t)(i + 1);
        g_paired_remotes[i].active = true;
        g_paired_remotes[i].model = REMOTE_MODEL_JUNIPER;
    }
    g_remote_versions[0].caps9 = RF_CAP9_BESIDE;

    side(NULL);
    for (int i = 0; i < 8; i++) rf_send_hub_activity_sync_slot("11", 1, 1, RF_ACT_SYNC_QUERY);
    int n = beside_frames(id, &ordered, &reports);
    CHECK(n == 5 && id[0] == '\0' && ordered && reports == 8, "none: %d frames, id '%s'", n, id);
    side("12\n");
    for (int i = 0; i < 3; i++) rf_send_hub_activity_sync_slot("11", 1, 1, RF_ACT_SYNC_QUERY);
    rf_send_hub_activity_sync_slot("11", 1, 1, RF_ACT_SYNC_COMPLETE);
    n = beside_frames(id, &ordered, &reports);
    CHECK(n == 4 && strcmp(id, "12") == 0 && ordered && reports == 4, "with every report: %d frames, id '%s'", n, id);
    rf_send_hub_activity_sync_slot("11", 1, 1, RF_ACT_SYNC_STARTING);
    rf_send_hub_activity_sync_slot("11", 1, 1, RF_ACT_SYNC_QUERY_SWITCHING);
    CHECK(beside_frames(id, &ordered, &reports) == 0 && reports == 2, "not with a switch that runs");
    rf_send_hub_activity_sync_slot("11", 1, 2, RF_ACT_SYNC_QUERY);
    CHECK(beside_frames(id, &ordered, &reports) == 0 && reports == 1, "a remote without the capability got one");
    side(NULL);
    for (int i = 0; i < 8; i++) rf_send_hub_activity_sync_slot("12", 1, 1, RF_ACT_SYNC_QUERY);
    n = beside_frames(id, &ordered, &reports);
    CHECK(n == 5 && id[0] == '\0', "none again: %d frames, id '%s'", n, id);

    rf_frame_t f;
    memset(&f, 0, sizeof(f));
    f.report_id = 0x20; f.dev_slot = 1; f.sub_id = 0x12; f.hdr_flag = 0x41; f.seq = 1;
    f.msg_type = RF_MSG_ACTIVITY_REQUEST;
    memcpy(f.payload, "-1", 2);
    handle_rf_frame(&f);
    f.payload[RF_ACT_REQ_FLAGS_OFF] = RF_ACT_REQ_ALL_OFF;
    handle_rf_frame(&f);
    CHECK(s_plain == 1 && s_all == 1, "off %d, off of all %d", s_plain, s_all);
    memcpy(f.payload, "12", 2);
    handle_rf_frame(&f);
    CHECK(s_all == 1, "the flag with an activity's id turned everything off");

    if (s_failures) {
        printf("[-] test_rf_beside: %d failure(s)\n", s_failures);
        return 1;
    }
    printf("[+] test_rf_beside: the activity beside reaches the remotes that know it\n");
    return 0;
}
