/* Fields hub_rf takes from RF frames and radio reports, run through the real hub_rf sources (main
 * renamed, /dev/rfspi a socket pair, /data under HARMONY_MOCK_DIR):
 * - DEVICE_CMD_REQUEST: a screen button the Hub does not know was parsed as a device command with
 *   a layout no remote sends; a direct device command ([0..3] id, [4..24] command) was misread
 * - ids and names from frames went unescaped into the JSON bodies posted to hub_daemon
 * - a key report or a link report from a CC2544 slot above 2 was taken as slot 1, or made that
 *   slot the default for sends
 * - the CC2544 slot name went unescaped into the RF status object
 * - the remote update source was copied without a terminator when it was 255 bytes or longer
 * - a remote that restarted while another one was updated, or whose version report was lost, kept
 *   its buttons without the reported state of their commands (rf_cmdstate.h)
 * The calls hub_rf makes to the dispatch queue, the companion key handler and hub_daemon are
 * replaced with -Wl,--wrap, so the test sees what would have been sent. */
#undef main
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>
#include <sys/socket.h>
#include "rf_state.h"
#include "rf_spi.h"
#include "rf_keymap.h"
#include "rf_ota.h"
#include "rf_sync.h"
#include "rf_api.h"
#include "rf_cmdstate.h"
#include "cJSON.h"
#include "wait_until.h"

static int s_failures;
#define CHECK(cond, ...) do { if (!(cond)) { printf("  [FAIL] " __VA_ARGS__); printf("\n"); s_failures++; } } while (0)

static int s_cmds;
static char s_cmd_dev[64], s_cmd_cmd[64];
static uint8_t s_cmd_slot;
static char s_cmd_value[80];
void __wrap_enqueue_remote_device_cmd_slot(uint8_t slot, const char *dev, const char *cmd, const char *cmd_id,
                                           const char *tr, const char *plug, const char *value) {
    (void)cmd_id; (void)tr; (void)plug;
    snprintf(s_cmd_value, sizeof(s_cmd_value), "%s", value ? value : "");
    s_cmds++;
    s_cmd_slot = slot;
    snprintf(s_cmd_dev, sizeof(s_cmd_dev), "%s", dev);
    snprintf(s_cmd_cmd, sizeof(s_cmd_cmd), "%s", cmd);
}

/* a slot in direct mode (no release of hub_rf turns it on today: the path is kept for it) */
static int s_direct;
int __wrap_is_slot_direct_mode(uint8_t slot) { (void)slot; return s_direct; }

/* key reports that reached the key handler, in all and per slot (rx_worker's thread writes them) */
static volatile int s_companion, s_companion_slot[16];
void __wrap_handle_companion_packet(const uint8_t *pkt, size_t len) {
    (void)len;
    s_companion_slot[pkt[1] & 0x0F]++;
    s_companion++;
}

static char s_post_body[1024];
int __wrap_http_post_local(int port, const char *endpoint, const char *body) {
    (void)port; (void)endpoint;
    snprintf(s_post_body, sizeof(s_post_body), "%s", body ? body : "");
    return 200;
}

static void frame(uint8_t slot, uint8_t type, uint8_t flags, const uint8_t *payload, size_t len) {
    rf_frame_t f;
    memset(&f, 0, sizeof(f));
    f.report_id = 0x20;
    f.dev_slot = slot;
    f.sub_id = 0x12;
    f.hdr_flag = 0x41;
    f.seq = 1;
    f.msg_type = type;
    f.flags = flags;
    memcpy(f.payload, payload, len);
    handle_rf_frame(&f);
}

static int s_radio = -1;
/* a report from the radio: rx_worker's thread handles it, in the order sent; the checks wait for
 * its effect, and a report that must have none is followed by one whose effect is waited for */
static void radio_report(const uint8_t *r, size_t len) { send(s_radio, r, len, 0); }
#define RX_WAIT_MS 2000

static const char *body_str(const char *key) {
    static char out[256];
    out[0] = '\0';
    cJSON *o = cJSON_Parse(s_post_body);
    cJSON *v = o ? cJSON_GetObjectItem(o, key) : NULL;
    if (cJSON_IsString(v)) snprintf(out, sizeof(out), "%s", v->valuestring);
    else snprintf(out, sizeof(out), "%s", o ? "(missing)" : "(body is not JSON)");
    cJSON_Delete(o);
    return out;
}

/* The state frames sent to slot 1 in the next ms milliseconds, each acknowledged as a remote does */
static int state_frames(int ms) {
    int n = 0;
    for (int t = 0; t < ms; t += 5) {
        uint8_t r[64];
        ssize_t l;
        while ((l = recv(s_radio, r, sizeof(r), MSG_DONTWAIT)) > 0) {
            if (l == 30 && r[0] == 0x12 && r[1] == 1 && r[3] == RF_MSG_UI_STATE) {
                n++;
                rf_signal_ack(r[2] & 0x0F, 0, NULL);
            }
        }
        usleep(5000);
    }
    return n;
}

void hub_rf_wire_cmdstate(void); /* rf_main.c: what main() sets up for rf_cmdstate.c */

static void test_restart_seen(void) {
    static char dir[] = "/tmp/test_rf_frame_fields_XXXXXX";
    char state[64], targets[96];
    if (!mkdtemp(dir)) { CHECK(0, "mkdtemp"); return; }
    snprintf(state, sizeof(state), "%s/cmd_state", dir);
    snprintf(targets, sizeof(targets), "%s/rf_ui_targets_1.txt", dir);
    FILE *f = fopen(state, "w");
    if (f) { fputs("12\t2\t-1\tLamp\n", f); fclose(f); }
    hub_rf_wire_cmdstate();
    rf_cmdstate_set_files(state, dir);

    /* the remote holds config 9, with one button that shows Lamp's state */
    uint8_t vr[25] = { 4, 1, 0, 9, 0x01, 0x80, 59, (uint8_t)(RF_CAP_UI_STATE >> 16) };
    g_config_version = 9;
    frame(1, RF_MSG_VERSION_REPORT, 0, vr, sizeof(vr));
    rf_ui_targets_t l = {0};
    rf_ui_targets_add(&l, RF_UI_KIND_BUTTON, 0, 0, "12", "Lamp");
    rf_cmdstate_set_targets(1, 9, &l);
    rf_ui_targets_free(&l);
    rf_cmdstate_poll();
    CHECK(state_frames(300) == 1, "control: the state goes to the remote after the push");
    rf_cmdstate_poll();
    CHECK(state_frames(100) == 0, "control: and once only");

    frame(1, RF_MSG_VERSION_REPORT, 0, vr, sizeof(vr));
    CHECK(state_frames(300) == 1, "a version report (remote_ui started) brings the state again");

    /* another remote is being updated: noted now, sent after the update */
    g_rf_ota.in_progress = true;
    frame(1, RF_MSG_VERSION_REPORT, 0, vr, sizeof(vr));
    rf_cmdstate_poll();
    CHECK(state_frames(200) == 0, "a state frame was sent while an update runs");
    g_rf_ota.in_progress = false;
    rf_cmdstate_poll();
    CHECK(state_frames(300) == 1, "a restart during the update of another remote was missed: no state after it");

    /* the version report was lost: the unit id that follows it tells of the restart */
    uint8_t uid[25] = {0};
    frame(1, RF_MSG_UNIT_ID, 0, uid, sizeof(uid));
    CHECK(state_frames(200) == 0, "a unit id right after its version report is no second restart");
    g_remote_versions[0].last_report_ms = get_monotonic_ms() - 6000;
    frame(1, RF_MSG_UNIT_ID, 0, uid, sizeof(uid));
    CHECK(state_frames(300) == 1, "a restart whose version report was lost: no state after the unit id");

    rf_cmdstate_forget(1);
    CHECK(access(targets, F_OK) != 0, "the targets file stayed");
    unlink(state);
    rmdir(dir);
}

int main(void) {
    int sv[2];
    if (socketpair(AF_UNIX, SOCK_SEQPACKET, 0, sv) != 0) return 1;
    g_rf_fd = sv[0];
    s_radio = sv[1];
    for (int i = 0; i < MAX_PAIRED_REMOTES; i++) {
        g_paired_remotes[i].slot = (uint8_t)(i + 1);
        g_paired_remotes[i].active = true;
    }
    g_has_paired_device = true;
    pthread_t rx;
    pthread_create(&rx, NULL, rx_worker, NULL);

    /* 1. DEVICE_CMD_REQUEST: a screen button that is not in the map (flags bit 0) sends nothing */
    uint8_t sb[25] = {0};
    memcpy(sb, "12345678", 8);
    sb[10] = 3;
    memcpy(&sb[11], "Netflix", 7);
    s_cmds = 0;
    frame(1, RF_MSG_DEVICE_CMD_REQUEST, 0x01, sb, sizeof(sb));
    CHECK(s_cmds == 0, "an unknown screen button was sent as device '%s' command '%s'", s_cmd_dev, s_cmd_cmd);

    /* ... and a direct device command is read as [0..3] device id, [4..24] command */
    uint8_t dc[25] = {0};
    memcpy(dc, "7", 1);
    memcpy(&dc[4], "PowerOn", 7);
    s_cmds = 0;
    frame(1, RF_MSG_DEVICE_CMD_REQUEST, 0x00, dc, sizeof(dc));
    CHECK(s_cmds == 1 && strcmp(s_cmd_dev, "7") == 0 && strcmp(s_cmd_cmd, "PowerOn") == 0,
          "a direct device command was read as device '%s' command '%s' (%d sent)", s_cmd_dev, s_cmd_cmd, s_cmds);
    CHECK(s_cmd_slot == 1, "a direct device command of slot 1 was queued as slot %u", s_cmd_slot);

    /* ... with the slot of the remote that sent it (the origin of a Home Assistant command, 12.4) */
    s_cmds = 0;
    frame(2, RF_MSG_DEVICE_CMD_REQUEST, 0x00, dc, sizeof(dc));
    CHECK(s_cmds == 1 && s_cmd_slot == 2, "a direct device command of slot 2 was queued as slot %u (%d sent)",
          s_cmd_slot, s_cmds);

    /* ... and a screen button and a favorite of a slot 2 remote go with slot 2 (they went as slot 1) */
    FILE *mf = fopen("/data/harmony/remote_slot2_map.json", "w");
    if (mf) {
        fputs("{\"activities\":{\"a1\":{"
              "\"screen_buttons\":[{\"label\":\"Up\",\"deviceId\":\"8\",\"command\":\"Up\"},"
              "{\"label\":\"Dim\",\"deviceId\":\"8\",\"command\":\"Level\",\"by\":-5}],"
              "\"favorites\":[{\"label\":\"Fav\",\"deviceId\":\"9\",\"command\":\"Down\",\"value\":\"HDMI 2\"}]}}}", mf);
        fclose(mf);
    }
    rf_keymap_invalidate_map(2);
    uint8_t sb2[25] = {0};
    memcpy(sb2, "a1", 2);
    sb2[10] = 0;
    s_cmds = 0;
    s_cmd_slot = 0;
    frame(2, RF_MSG_DEVICE_CMD_REQUEST, 0x01, sb2, sizeof(sb2));
    CHECK(s_cmds == 1 && s_cmd_slot == 2 && strcmp(s_cmd_dev, "8") == 0 && strcmp(s_cmd_cmd, "Up") == 0,
          "a slot 2 screen button was queued as slot %u device '%s' command '%s' (%d sent)", s_cmd_slot, s_cmd_dev,
          s_cmd_cmd, s_cmds);
    sb2[10] = 1;
    s_cmds = 0;
    s_cmd_value[0] = '\0';
    frame(2, RF_MSG_DEVICE_CMD_REQUEST, 0x01, sb2, sizeof(sb2));
    CHECK(s_cmds == 1 && strcmp(s_cmd_cmd, "Level") == 0 && strcmp(s_cmd_value, "{\"by\":-5}") == 0,
          "a screen button's by was queued as command '%s' value '%s' (%d sent)", s_cmd_cmd, s_cmd_value, s_cmds);
    sb2[10] = 0;
    sb2[23] = RF_CMD_FLAG_FAVORITE;
    s_cmds = 0;
    s_cmd_slot = 0;
    frame(2, RF_MSG_DEVICE_CMD_REQUEST, 0x01, sb2, sizeof(sb2));
    CHECK(s_cmds == 1 && s_cmd_slot == 2 && strcmp(s_cmd_dev, "9") == 0 && strcmp(s_cmd_cmd, "Down") == 0,
          "a slot 2 favorite was queued as slot %u device '%s' command '%s' (%d sent)", s_cmd_slot, s_cmd_dev,
          s_cmd_cmd, s_cmds);
    CHECK(strcmp(s_cmd_value, "\"HDMI 2\"") == 0, "a favorite's fixed value was queued as '%s'", s_cmd_value);
    unlink("/data/harmony/remote_slot2_map.json");
    rf_keymap_invalidate_map(2);

    /* ... and a direct mode page button sends its fixed value with slot 2 */
    FILE *df = fopen("/data/harmony/remote_slot2_direct_buttons.json", "w");
    if (df) {
        fputs("{\"page1\":[{\"deviceId\":\"8\",\"command\":\"Input\",\"value\":\"HDMI 3\"},"
              "{\"deviceId\":\"8\",\"command\":\"Level\",\"by\":5}]}", df);
        fclose(df);
    }
    uint8_t dp[25] = {0};
    memcpy(dp, "page1", 5);
    dp[10] = 0;
    s_direct = 1;
    s_cmds = 0;
    s_cmd_slot = 0;
    s_cmd_value[0] = '\0';
    frame(2, RF_MSG_DEVICE_CMD_REQUEST, 0x01, dp, sizeof(dp));
    CHECK(s_cmds == 1 && s_cmd_slot == 2 && strcmp(s_cmd_value, "\"HDMI 3\"") == 0,
          "a direct page button was queued as slot %u value '%s' (%d sent)", s_cmd_slot, s_cmd_value, s_cmds);
    dp[10] = 1;
    s_cmds = 0;
    s_cmd_value[0] = '\0';
    frame(2, RF_MSG_DEVICE_CMD_REQUEST, 0x01, dp, sizeof(dp));
    s_direct = 0;
    CHECK(s_cmds == 1 && strcmp(s_cmd_value, "{\"by\":5}") == 0,
          "a direct page button's by was queued as '%s' (%d sent)", s_cmd_value, s_cmds);
    unlink("/data/harmony/remote_slot2_direct_buttons.json");

    /* 2. Ids and names from frames are escaped in the bodies posted to hub_daemon */
    dispatch_activity_to_daemon("12\"34\\");
    CHECK(strcmp(body_str("activity"), "12\"34\\") == 0, "activity body %s", s_post_body);
    dispatch_device_command_to_webui("dev\"1:Power\"On");
    CHECK(strcmp(body_str("deviceId"), "dev\"1") == 0 && strcmp(body_str("command"), "Power\"On") == 0,
          "device command body %s", s_post_body);

    /* 3. A key report from a CC2544 slot above MAX_PAIRED_REMOTES is not a key of the remote in
     * slot 1; one from slot 3 is a remote of its own */
    uint8_t key7[8] = {0x20, 0x07, 0x01, 0x00, 0x00, 0x52, 0x00, 0x00};
    uint8_t key1[8] = {0x20, 0x01, 0x01, 0x00, 0x00, 0x52, 0x00, 0x00};
    s_companion = 0;
    radio_report(key7, sizeof(key7));
    radio_report(key1, sizeof(key1)); /* handled after key7 */
    CHECK(WAIT_UNTIL(s_companion_slot[1] == 1, RX_WAIT_MS), "control: a key report from slot 1 must reach the key handler (%d)",
          s_companion_slot[1]);
    CHECK(s_companion == 1, "a key report from slot 7 went to the key handler (%d reports)", s_companion);
    uint8_t key3[8] = {0x20, 0x03, 0x01, 0x00, 0x00, 0x52, 0x00, 0x00};
    radio_report(key3, sizeof(key3));
    CHECK(WAIT_UNTIL(s_companion_slot[3] == 1, RX_WAIT_MS) && s_companion == 2,
          "a key report from slot 3 must reach the key handler (%d)", s_companion_slot[3]);

    /* ... and a link report from slot 7 does not make slot 7 the default for sends */
    g_remote_slot = 1;
    uint8_t link7[7] = {0x10, 0x07, 0x41, 0x04, 0x00, 0x00, 0x00};
    radio_report(link7, sizeof(link7));

    /* 4. The CC2544 slot name keeps the RF status object valid JSON (its report, handled after
     * link7, is also the mark that link7 was handled) */
    uint8_t name[20] = {0x11, 0xFF, 0x83, 0xB5, 0x40, 6, 'A', '"', 'B', '\\', 'C', 'D'};
    radio_report(name, sizeof(name));
    CHECK(WAIT_UNTIL(((volatile char *)g_paired_remotes[0].name)[0] != '\0', RX_WAIT_MS),
          "the slot name report was not handled in %d ms", RX_WAIT_MS);
    CHECK(g_remote_slot == 1, "a link report from slot 7 made slot %u the default", g_remote_slot);
    static char status[8192]; /* as hub_rf's own buffers (rf_main.c, rf_api.c): 6 slots */
    int blen = rf_build_status_json(status, sizeof(status), 0);
    cJSON *st = blen > 0 ? cJSON_Parse(status) : NULL;
    CHECK(st != NULL, "the RF status object is not valid JSON with slot name '%s'", g_paired_remotes[0].name);
    cJSON_Delete(st);

    /* 5. An update source of 300 characters is not cut into the download command */
    FILE *uf = fopen("/data/harmony/update_state.conf", "w");
    if (uf) {
        fprintf(uf, "source=https://");
        for (int i = 0; i < 300; i++) fputc('a', uf);
        fprintf(uf, "\n");
        fclose(uf);
    }
    char repo[256];
    memset(repo, 'X', sizeof(repo));
    get_ota_repo_source(repo, sizeof(repo));
    CHECK(memchr(repo, '\0', sizeof(repo)) != NULL && strncmp(repo, "https://raw.githubusercontent.com/", 34) == 0,
          "a 300-character update source gave '%.40s...' (terminated: %s)", repo, memchr(repo, '\0', sizeof(repo)) ? "yes" : "no");
    uf = fopen("/data/harmony/update_state.conf", "w");
    if (uf) { fprintf(uf, "source=https://example.com/a'b\n"); fclose(uf); }
    get_ota_repo_source(repo, sizeof(repo));
    CHECK(strchr(repo, '\'') == NULL, "an update source with a quote went into the command: %s", repo);
    uf = fopen("/data/harmony/update_state.conf", "w");
    if (uf) { fprintf(uf, "source=https://example.com/fork/ota\n"); fclose(uf); }
    get_ota_repo_source(repo, sizeof(repo));
    CHECK(strcmp(repo, "https://example.com/fork/ota") == 0, "control: a normal update source was not kept: %s", repo);
    unlink("/data/harmony/update_state.conf");

    /* RF_MSG_KEY_FEEDBACK (#748): VERSION_REPORT payload[7] is bits 16 to 23 of the caps, kept in the
     * version file, and only a remote that reports the bit is told of a long press */
    uint8_t vr[25] = { 4, 0, 1, 1, 0x01, 0x80, 59, 0x20 };
    frame(1, RF_MSG_VERSION_REPORT, 0, vr, sizeof(vr));
    CHECK(g_remote_versions[0].caps == (RF_CAP_KEY_FEEDBACK | RF_CAP_BUTTON_LABELS | RF_CAP_ACT_DEVICES),
          "caps of payload[4], [5] and [7] read as 0x%06X", (unsigned)g_remote_versions[0].caps);
    CHECK(g_remote_versions[0].libc == 59, "payload[6] is the C library, read as %u", g_remote_versions[0].libc);
    char vf[512] = "";
    FILE *vfp = fopen("/data/harmony/remote_slot1_version.json", "r");
    if (vfp) { if (!fgets(vf, sizeof(vf), vfp)) vf[0] = '\0'; fclose(vfp); }
    CHECK(strstr(vf, "\"caps\":2129921") != NULL, "the version file lost a caps byte: %s", vf);
    vr[7] = 0;
    frame(2, RF_MSG_VERSION_REPORT, 0, vr, sizeof(vr));

    uint8_t out[64];
    while (recv(s_radio, out, sizeof(out), MSG_DONTWAIT) > 0) {}
    rf_send_long_press_feedback(2, "Menu");
    rf_send_long_press_feedback(0, "Menu");
    rf_send_long_press_feedback(MAX_PAIRED_REMOTES + 1, "Menu");
    CHECK(recv(s_radio, out, sizeof(out), MSG_DONTWAIT) < 0, "a remote without RF_CAP_KEY_FEEDBACK was sent a frame");
    rf_send_long_press_feedback(1, "Menu");
    ssize_t fl = recv(s_radio, out, sizeof(out), MSG_DONTWAIT);
    uint16_t menu = rf_button_name_to_code("Menu");
    CHECK(fl == 30 && out[3] == RF_MSG_KEY_FEEDBACK, "no RF_MSG_KEY_FEEDBACK sent (%zd bytes)", fl);
    CHECK(!(out[4] & RF_FLAG_ACK_REQ), "the long press feedback asks for an ACK");
    CHECK(menu != 0 && out[5] == RF_KEY_FEEDBACK_LONG && out[6] == (menu & 0xFF) && out[7] == (menu >> 8),
          "long press feedback payload %02X %02X %02X", out[5], out[6], out[7]);
    CHECK(rf_is_valid_frame(out, (size_t)fl), "a remote drops the long press feedback as an unknown type");
    out[3] = RF_MSG_KEY_FEEDBACK + 1;
    CHECK(!rf_is_valid_frame(out, (size_t)fl), "control: an unknown type passes as a valid frame");
    rf_send_long_press_feedback(1, NULL);
    fl = recv(s_radio, out, sizeof(out), MSG_DONTWAIT);
    CHECK(fl == 30 && out[6] == 0 && out[7] == 0, "an on-screen button has no key code");

    test_restart_seen();

    g_running = false;
    shutdown(sv[0], SHUT_RDWR);
    shutdown(sv[1], SHUT_RDWR);

    if (s_failures) {
        printf("[-] test_rf_frame_fields: %d failure(s)\n", s_failures);
        return 1;
    }
    printf("[+] test_rf_frame_fields: frame fields are read in their layout and stay valid JSON\n");
    return 0;
}
