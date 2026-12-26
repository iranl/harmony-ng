/* The remote's RF decoders and OTA receiver, run through the real remote sources with the Hub's
 * frames handed to handle_hub_frame_remote() and the remote's answers read from a socket pair
 * that stands for /dev/rfspi:
 * - a Hub config version lower than the remote's (the 8-bit number wraps 255 -> 1) was taken as
 *   "nothing to do", so a remote that missed the push kept the old config
 * - step and button-trigger chunks were appended, icon chunks appended to the file: a chunk sent
 *   again after a lost ACK was stored twice (the icon then failed its CRC check)
 * - a stop-and-wait OTA chunk was written at any index, past the announced image
 * - OTA_END without the digest marker installed the image after a 4-byte ELF check only
 * - a full /tmp was noticed only at the digest check after the whole transfer
 * - a checkpoint holding every chunk was not offered for resume (the whole image again)
 * - the screen timeout from the Hub was taken as is: 0 kept the screen on until the battery died
 * - the version report now announces device browsing (RF_CAP_DEVICE_CMDS)
 * - device-page icons and flags (RF_MSG_DEVICE_CMD_ICONS, #741): stored, bounded, cleared by a new
 *   0x12, saved and loaded as command_icons, announced in payload[9]; a Confirm entry asks first,
 *   and OK sends it
 * - the reported state of commands (RF_MSG_UI_STATE): on the button or row it names, only for the
 *   config held, never during a push, nothing past the lists, cleared by a new config
 * - the Hub's ACK carries the low 4 bits of a frame's number, all that is on the air: a key or an
 *   upload chunk with a number above 15 was taken as not acknowledged and sent again
 * /tmp paths are redirected to the test's own folder and system() is replaced (-Wl,--wrap), so
 * no install command runs on the host. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <pthread.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>

#include "remote/remote_state.h"
#include "remote/remote_rf_sync.h"
#include "remote/remote_rf.h"
#include "remote/remote_config.h"
#include "remote/remote_ui.h"
#include "remote/remote_ui_scroll.h"
#include "remote/remote_input.h"
#include "remote/remote_blob.h"
#include "rf_proto.h"
#include "sha256.h"

#ifndef RF_CAP_DEVICE_CMDS
#define RF_CAP_DEVICE_CMDS 0x08 /* builds against a tree without the bit */
#endif

static int s_failures;
#define CHECK(cond, ...) do { if (!(cond)) { printf("  [FAIL] " __VA_ARGS__); printf("\n"); s_failures++; } } while (0)

static char s_dir[256];
static const char *redir(const char *p, char *b, size_t n) {
    if (p && (strncmp(p, "/tmp/remote_", 12) == 0 || strncmp(p, "/tmp/custom_icon", 16) == 0)) {
        snprintf(b, n, "%s/%s", s_dir, p + 5);
        return b;
    }
    return p;
}
FILE *__real_fopen(const char *p, const char *m);
FILE *__wrap_fopen(const char *p, const char *m) { char b[512]; return __real_fopen(redir(p, b, sizeof(b)), m); }
int __real_open(const char *p, int flags, ...);
int __wrap_open(const char *p, int flags, ...) {
    char b[512];
    va_list ap;
    va_start(ap, flags);
    int mode = (flags & O_CREAT) ? va_arg(ap, int) : 0;
    va_end(ap);
    return __real_open(redir(p, b, sizeof(b)), flags, mode);
}
int __real_unlink(const char *p);
int __wrap_unlink(const char *p) { char b[512]; return __real_unlink(redir(p, b, sizeof(b))); }
int __real_stat(const char *p, struct stat *st);
int __wrap_stat(const char *p, struct stat *st) { char b[512]; return __real_stat(redir(p, b, sizeof(b)), st); }
static int s_tmp_full;
int __real_statvfs(const char *p, struct statvfs *v);
int __wrap_statvfs(const char *p, struct statvfs *v) {
    int r = __real_statvfs(p, v);
    if (r == 0 && s_tmp_full && strcmp(p, "/tmp") == 0) v->f_bavail = 1;
    return r;
}
static int s_system_calls;
int __wrap_system(const char *cmd) { (void)cmd; s_system_calls++; return -1; }

/* The two blob receivers, seen from remote_rf_sync.c's router: with s_route_test set they only
 * note which one got a blob frame ('b' remote_blob, 'p' remote_plugin) and report the blobs the
 * test opens; otherwise they are the real ones */
bool __real_remote_blob_handle_frame(const rf_frame_t *f);
bool __real_remote_plugin_handle_frame(const rf_frame_t *f);
bool __real_remote_blob_active(void);
bool __real_remote_plugin_blob_active(void);
static bool s_route_test, s_fake_blob_open, s_fake_plugin_open;
static char s_routed[32];
static bool is_blob_frame(const rf_frame_t *f) {
    return f->msg_type >= RF_MSG_BLOB_START && f->msg_type <= RF_MSG_BLOB_END;
}
static void routed(char c) {
    size_t n = strlen(s_routed);
    if (n + 1 < sizeof(s_routed)) { s_routed[n] = c; s_routed[n + 1] = '\0'; }
}
bool __wrap_remote_blob_handle_frame(const rf_frame_t *f) {
    if (!s_route_test) return __real_remote_blob_handle_frame(f);
    if (!is_blob_frame(f)) return false;
    routed('b');
    return true;
}
bool __wrap_remote_plugin_handle_frame(const rf_frame_t *f) {
    if (!s_route_test || !is_blob_frame(f)) return __real_remote_plugin_handle_frame(f);
    routed('p');
    return true;
}
bool __wrap_remote_blob_active(void) { return s_route_test ? s_fake_blob_open : __real_remote_blob_active(); }
bool __wrap_remote_plugin_blob_active(void) { return s_route_test ? s_fake_plugin_open : __real_remote_plugin_blob_active(); }

static int s_hub = -1;

/* The status of the last ACK the remote sent (-1 none); also its payload[2..3] */
static int last_ack(uint16_t *p23) {
    uint8_t r[64];
    int st = -1;
    ssize_t n;
    while ((n = recv(s_hub, r, sizeof(r), MSG_DONTWAIT)) > 0) {
        if (n >= 32 && r[0] == 0x20 && r[5] == RF_MSG_ACK) {
            st = r[8];
            if (p23) *p23 = (uint16_t)(r[9] | (r[10] << 8));
        }
    }
    return st;
}

/* Frame types the remote sent since the last call */
static uint8_t s_sent_p7; /* payload[7] of the last frame sent_type() found */

static int sent_type(uint8_t type, uint8_t *p4) {
    uint8_t r[64];
    int found = 0;
    ssize_t n;
    while ((n = recv(s_hub, r, sizeof(r), MSG_DONTWAIT)) > 0) {
        if (n >= 32 && r[0] == 0x20 && r[5] == type) { found = 1; if (p4) *p4 = r[11]; s_sent_p7 = r[14]; }
    }
    return found;
}

static void hub(uint8_t type, uint8_t flags, const uint8_t *pl, size_t len) {
    static uint8_t seq;
    rf_frame_t f;
    rf_build_frame(&f, 1, type, ++seq, flags, pl, len);
    handle_hub_frame_remote(&f);
}

/* The 100 bytes of an image, in chunks of 22 */
static void send_image(const uint8_t *img) {
    for (int i = 0; i < 5; i++) {
        uint8_t ch[25] = {0};
        ch[0] = (uint8_t)i;
        ch[2] = (uint8_t)(i == 4 ? 12 : 22);
        memcpy(&ch[3], img + i * 22, ch[2]);
        hub(RF_MSG_OTA_CHUNK, i == 4 ? RF_FLAG_ACK_REQ : 0, ch, sizeof(ch));
    }
}

/* A Hub that acknowledges each frame that asks for it, by the number in its header byte (rf_spi.c).
 * Counts the frames per type; a frame of type 0 ends it. */
static int s_acked[256];
static void *acking_hub(void *arg) {
    (void)arg;
    uint8_t r[64];
    ssize_t n;
    while ((n = recv(s_hub, r, sizeof(r), 0)) >= 32 && r[5] != 0) {
        if (r[0] != 0x20 || !(r[6] & RF_FLAG_ACK_REQ)) continue;
        s_acked[r[5]]++;
        uint8_t ack[2] = { (uint8_t)(r[4] & 0x0F), 0x00 };
        hub(RF_MSG_ACK, 0, ack, sizeof(ack));
    }
    return NULL;
}

int main(void) {
    snprintf(s_dir, sizeof(s_dir), "%s", getenv("RF_TEST_TMP") ? getenv("RF_TEST_TMP") : "/tmp/hng_remote_rf");
    mkdir(s_dir, 0755);
    int sv[2];
    if (socketpair(AF_UNIX, SOCK_SEQPACKET, 0, sv) != 0) return 1;
    g_rf_fd = sv[0];
    s_hub = sv[1];
    g_remote_slot = 1;
    g_rf_link_connected = true;
    g_pairing_state = 2;
    g_has_hub_config = true;
    g_running = true;

        /* A pairing notification with status 1 is still in progress; only status 0 completes it. */
        g_pairing_state = 1;
        g_rf_link_connected = false;
        uint8_t pairing_event[7] = {0x10, 0x01, 0x4A, 0x00, 0x01, 0x00, 0x00};
        rf_handle_pairing_event(pairing_event);
        CHECK(g_pairing_state == 1 && !g_rf_link_connected,
            "pairing status 1 prematurely completed pairing (state %d, connected %d)",
            g_pairing_state, g_rf_link_connected);
            g_pairing_state = 2;
            g_rf_link_connected = true;

    /* 0. Link status events with wpid 0x0000 do not mark paired/connected or trigger RF TX;
       run before TIME_SYNC so g_is_syncing_config is false and the 5 s sync backoff is clear. */
    uint8_t discard[64];
    while (recv(s_hub, discard, sizeof(discard), MSG_DONTWAIT) > 0) {}

    g_has_hub_config = false;
    g_is_syncing_config = false;
    g_pairing_state = 0;
    g_rf_link_connected = false;
    uint8_t link_bad_wpid[7] = {0x10, 0x01, 0x41, 0x04, 0x00, 0x00, 0x00};
    rf_handle_link_status(link_bad_wpid);
    CHECK(!g_rf_link_connected && g_pairing_state == 0,
        "link status with wpid 0x0000 marked paired/connected (state %d, connected %d)",
        g_pairing_state, g_rf_link_connected);
    CHECK(recv(s_hub, discard, sizeof(discard), MSG_DONTWAIT) < 0,
        "link status with wpid 0x0000 triggered unexpected RF TX");

    g_pairing_state = 1;
    rf_handle_link_status(link_bad_wpid);
    CHECK(!g_rf_link_connected && g_pairing_state == 1,
        "link status with wpid 0x0000 completed pairing (state %d, connected %d)",
        g_pairing_state, g_rf_link_connected);

    g_pairing_state = 0;
    g_rf_link_connected = true;
    g_screen_on = true;
    uint8_t link_ok_bad_wpid[7] = {0x10, 0x01, 0x41, 0x04, 0x07, 0x00, 0x00};
    rf_handle_link_status(link_ok_bad_wpid);
    CHECK(!g_rf_link_connected && g_pairing_state == 0,
        "link status 0x07 with wpid 0x0000 kept connected (state %d, connected %d)",
        g_pairing_state, g_rf_link_connected);

    while (recv(s_hub, discard, sizeof(discard), MSG_DONTWAIT) > 0) {}
    g_has_hub_config = true;
    g_pairing_state = 2;
    g_rf_link_connected = true;

    /* 1. The Hub's config version wrapped to 1 while the remote has 255 */
    g_config_version = 255;
    uint8_t ts[25] = {0};
    ts[19] = 0x01;
    ts[20] = 1;
    hub(RF_MSG_TIME_SYNC, 0, ts, sizeof(ts));
    CHECK(g_update_config_available && sent_type(RF_MSG_SYNC_REQUEST, NULL),
          "Hub config version 1 vs remote 255: update flag %d, no sync request", g_update_config_available);
    g_config_version = 1;
    hub(RF_MSG_TIME_SYNC, 0, ts, sizeof(ts));
    CHECK(!g_update_config_available, "control: the same version is not an update");
    last_ack(NULL);

    /* 2. Chunks sent again after a lost ACK */
    uint8_t step[25] = {0};
    for (int i = 0; i < 3; i++) {
        step[0] = (uint8_t)(i == 2 ? 1 : i); /* 0, 1, then 1 again */
        step[1] = (uint8_t)(i == 2 ? 1 : i);
        memcpy(&step[3], "5", 1);
        memcpy(&step[14], "PowerOn", 7);
        hub(RF_MSG_STEP_LIST_CHUNK, RF_FLAG_ACK_REQ, step, sizeof(step));
    }
    CHECK(g_rf_step_count == 2, "steps 0, 1, 1 (resent) stored as %d steps", g_rf_step_count);

    uint8_t btn[25] = {0};
    btn[0] = 0;
    btn[2] = 0x00;
    memcpy(&btn[3], "5", 1);
    memcpy(&btn[12], "Watch", 5);
    btn[24] = 0x02;
    int before = g_act_trigger_count;
    hub(RF_MSG_BUTTON_LIST_CHUNK, RF_FLAG_ACK_REQ, btn, sizeof(btn));
    hub(RF_MSG_BUTTON_LIST_CHUNK, RF_FLAG_ACK_REQ, btn, sizeof(btn));
    CHECK(g_act_trigger_count == before + 1, "a trigger chunk sent twice added %d triggers", g_act_trigger_count - before);

    /* A hard key mapped to Help (atype 0x04) is a trigger too, and the saved config brings the
       triggers back after a restart */
    btn[0] = 1;
    memset(&btn[3], 0, 21);
    memcpy(&btn[3], "10", 2);
    memcpy(&btn[12], "Info", 4);
    btn[24] = 0x04;
    hub(RF_MSG_BUTTON_LIST_CHUNK, RF_FLAG_ACK_REQ, btn, sizeof(btn));
    int help_at = -1;
    for (int t = 0; t < g_act_trigger_count; t++)
        if (g_act_triggers[t].atype == 0x04 && strcmp(g_act_triggers[t].target_act_id, "10") == 0 &&
            strcmp(g_act_triggers[t].button_name, "Info") == 0) help_at = t;
    CHECK(help_at >= 0, "a Help key chunk added no trigger");
    save_rf_config();
    init_act_triggers();
    load_rf_config();
    help_at = -1;
    int start_at = -1, watch_count = 0;
    for (int t = 0; t < g_act_trigger_count; t++) {
        if (g_act_triggers[t].atype == 0x04 && strcmp(g_act_triggers[t].target_act_id, "10") == 0) help_at = t;
        if (g_act_triggers[t].atype == 0x02 && strcmp(g_act_triggers[t].button_name, "Watch") == 0) {
            start_at = t;
            watch_count++;
        }
    }
    CHECK(help_at >= 0 && start_at >= 0 && watch_count == 1,
          "after a reload of the saved config: Help key %s, start key %s (%d times)",
          help_at >= 0 ? "kept" : "lost", start_at >= 0 ? "kept" : "lost", watch_count);

    /* The icon of an on-screen button (RF_MSG_BUTTON_ICON) follows its chunk: stored with the
       button, ACKed, kept by the saved config, and dropped when the chunk comes again */
    last_ack(NULL);
    uint8_t sb[25] = {0};
    sb[0] = 2;
    sb[1] = 0;
    sb[2] = 0x01;
    memcpy(&sb[3], "10", 2);
    memcpy(&sb[12], "Salon", 5);
    sb[24] = 0x01;
    hub(RF_MSG_BUTTON_LIST_CHUNK, RF_FLAG_ACK_REQ, sb, sizeof(sb));
    uint8_t bi[25] = {0};
    bi[0] = 2;
    bi[1] = 0xD0;
    bi[2] = 0x01; /* 464 */
    last_ack(NULL);
    hub(RF_MSG_BUTTON_ICON, RF_FLAG_ACK_REQ, bi, sizeof(bi));
    CHECK(last_ack(NULL) >= 0, "a button icon frame got no ACK");
    CHECK(g_rf_button_count > 2 && g_rf_buttons[2].icon_id == 464, "the button's icon id is %d, not 464",
          g_rf_button_count > 2 ? g_rf_buttons[2].icon_id : -1);
    /* byte 3: width and flags (RF_CAP_BUTTON_LAYOUT); 0 from an older Hub clears them */
    bi[3] = (uint8_t)(RF_BTN_FLAG_CONFIRM | RF_BTN_FLAG_ICON_ONLY);
    hub(RF_MSG_BUTTON_ICON, RF_FLAG_ACK_REQ, bi, sizeof(bi));
    CHECK(g_rf_buttons[2].confirm && g_rf_buttons[2].icon_only, "BUTTON_ICON byte 3 sets confirm and icon-only");
    bi[3] = 0;
    hub(RF_MSG_BUTTON_ICON, RF_FLAG_ACK_REQ, bi, sizeof(bi));
    CHECK(!g_rf_buttons[2].confirm && !g_rf_buttons[2].icon_only, "BUTTON_ICON byte 3 of 0 clears them");
    /* A tap on a button with a double or long press goes out as press and release, else as a plain
       command: the marks are kept over a restart, and a file without them (saved before they were
       kept) loads as a button without them, at the same config version */
    bi[3] = (uint8_t)(RF_BTN_FLAG_HAS_LONG | RF_BTN_FLAG_HAS_DOUBLE);
    hub(RF_MSG_BUTTON_ICON, RF_FLAG_ACK_REQ, bi, sizeof(bi));
    uint8_t version_was = g_config_version;
    save_rf_config();
    g_rf_buttons[2].has_long = g_rf_buttons[2].has_double = 0;
    load_rf_config();
    CHECK(g_rf_buttons[2].has_long && g_rf_buttons[2].has_double && g_config_version == version_was,
          "after a reload the button has long %d, double %d, config version %d (was %d)", g_rf_buttons[2].has_long,
          g_rf_buttons[2].has_double, g_config_version, version_was);
    bi[3] = 0;
    hub(RF_MSG_BUTTON_ICON, RF_FLAG_ACK_REQ, bi, sizeof(bi));
    save_rf_config();
    g_rf_buttons[2].has_long = g_rf_buttons[2].has_double = 1;
    load_rf_config();
    CHECK(!g_rf_buttons[2].has_long && !g_rf_buttons[2].has_double && g_config_version == version_was,
          "a file without the marks loads with long %d, double %d, config version %d (was %d)", g_rf_buttons[2].has_long,
          g_rf_buttons[2].has_double, g_config_version, version_was);
    last_ack(NULL);
    save_rf_config();
    g_rf_buttons[2].icon_id = 0;
    load_rf_config();
    CHECK(g_rf_buttons[2].icon_id == 464, "after a reload of the saved config the icon id is %d, not 464",
          g_rf_buttons[2].icon_id);
    uint16_t icon_got = 0;
    char label_got[16] = "";
    snprintf(g_active_activity_id, sizeof(g_active_activity_id), "%s", "10");
    g_has_hub_config = true;
    int ok = get_active_dev_cmd_item(0, label_got, sizeof(label_got), NULL, NULL, NULL, 0, &icon_got);
    CHECK(ok == 0 && strcmp(label_got, "Salon") == 0 && icon_got == 464,
          "the running activity's button list gives %s with icon %d (expected Salon, 464)", label_got, icon_got);
    hub(RF_MSG_BUTTON_LIST_CHUNK, RF_FLAG_ACK_REQ, sb, sizeof(sb));
    CHECK(g_rf_buttons[2].icon_id == 0, "a new chunk for the button kept the old icon id %d", g_rf_buttons[2].icon_id);
    /* The receive thread drops a frame rf_is_valid_frame() refuses before any handler sees it:
       a streamed push then stalled at the first icon frame */
    uint8_t raw_remote[32] = {0x20, 0x21, 0x12, 0x01, 0x41, RF_MSG_BUTTON_ICON, RF_FLAG_ACK_REQ};
    uint8_t raw_hub[30] = {0x12, 0x01, 0x41, RF_MSG_BUTTON_ICON, RF_FLAG_ACK_REQ};
    CHECK(rf_is_valid_frame(raw_remote, sizeof(raw_remote)) && rf_is_valid_frame(raw_hub, sizeof(raw_hub)),
          "rf_is_valid_frame() refuses RF_MSG_BUTTON_ICON (%d, %d)",
          rf_is_valid_frame(raw_remote, sizeof(raw_remote)), rf_is_valid_frame(raw_hub, sizeof(raw_hub)));
    /* An nRF52840 dongle Hub sends sub-ID 0x13 (the remote's CC2544 keeps 0x10-0x12 from it):
       taken like 0x12; other sub-IDs are still refused */
    raw_remote[2] = RF_SUBID_HUB_ALT;
    CHECK(rf_is_valid_frame(raw_remote, sizeof(raw_remote)), "rf_is_valid_frame() refuses a dongle Hub's sub-ID 0x13");
    raw_remote[2] = 0x14;
    CHECK(!rf_is_valid_frame(raw_remote, sizeof(raw_remote)), "rf_is_valid_frame() takes sub-ID 0x14");
    raw_remote[2] = 0x11;
    CHECK(!rf_is_valid_frame(raw_remote, sizeof(raw_remote)), "rf_is_valid_frame() takes sub-ID 0x11");
    raw_remote[2] = RF_SUBID_HUB;
    bi[0] = 250; /* no such button */
    last_ack(NULL);
    hub(RF_MSG_BUTTON_ICON, RF_FLAG_ACK_REQ, bi, sizeof(bi));
    CHECK(last_ack(NULL) >= 0, "an icon frame for an index out of range got no ACK");

    /* Device-page icons and flags (RF_MSG_DEVICE_CMD_ICONS): device 0 with three commands */
    {
        uint8_t dl[25] = {0};
        dl[0] = 0;
        dl[1] = 1;
        memcpy(&dl[3], "40", 2);
        memcpy(&dl[7], "Lamp", 4);
        hub(RF_MSG_DEVICE_LIST_CHUNK, RF_FLAG_ACK_REQ, dl, sizeof(dl));
        const char *names[3] = {"Power", "Vol", "Mute"};
        for (int c = 0; c < 3; c++) {
            uint8_t dc[25] = {0};
            dc[0] = 0;
            dc[1] = (uint8_t)c;
            dc[2] = 3;
            memcpy(&dc[3], names[c], strlen(names[c]));
            hub(RF_MSG_DEVICE_CMD_CHUNK, RF_FLAG_ACK_REQ, dc, sizeof(dc));
        }
        int cmd_at[3] = {-1, -1, -1};
        for (int j = 0; j < g_rf_dev_cmd_count; j++)
            if (g_rf_dev_cmds[j].dev_idx == 0 && g_rf_dev_cmds[j].cmd_idx < 3) cmd_at[g_rf_dev_cmds[j].cmd_idx] = j;
        CHECK(cmd_at[0] >= 0 && cmd_at[1] >= 0 && cmd_at[2] >= 0, "the three device commands are stored");
        if (cmd_at[0] >= 0 && cmd_at[1] >= 0 && cmd_at[2] >= 0) {
            /* entries 1 and 2: icon 464 with Icon only, then no icon with Confirm; a bit outside both dropped */
            uint8_t di[25] = {0, 1, 2, 0xD0, 0x01, RF_BTN_FLAG_ICON_ONLY | 0x01, 0x00, 0x00, RF_BTN_FLAG_CONFIRM};
            last_ack(NULL);
            hub(RF_MSG_DEVICE_CMD_ICONS, RF_FLAG_ACK_REQ, di, sizeof(di));
            CHECK(last_ack(NULL) == 0, "a device icons frame got no ACK");
            const rf_dev_cmd_t *c1 = &g_rf_dev_cmds[cmd_at[1]], *c2 = &g_rf_dev_cmds[cmd_at[2]];
            CHECK(g_rf_dev_cmds[cmd_at[0]].icon_id == 0 && g_rf_dev_cmds[cmd_at[0]].flags == 0,
                  "an entry the frame does not cover keeps no icon");
            CHECK(c1->icon_id == 464 && c1->flags == RF_BTN_FLAG_ICON_ONLY, "entry 1: icon %u flags 0x%02X (464, icon only)",
                  c1->icon_id, c1->flags);
            CHECK(c2->icon_id == 0 && c2->flags == RF_BTN_FLAG_CONFIRM, "entry 2: icon %u flags 0x%02X (0, confirm)",
                  c2->icon_id, c2->flags);
            /* a count of 0 or above 7 is ACKed and changes nothing (no read past the payload) */
            uint8_t bad[25] = {0, 0, 8, 0x26, 0x00, 0x00};
            hub(RF_MSG_DEVICE_CMD_ICONS, RF_FLAG_ACK_REQ, bad, sizeof(bad));
            CHECK(last_ack(NULL) == 0 && g_rf_dev_cmds[cmd_at[0]].icon_id == 0, "a count of 8 is ACKed and ignored");
            bad[2] = 0;
            hub(RF_MSG_DEVICE_CMD_ICONS, RF_FLAG_ACK_REQ, bad, sizeof(bad));
            CHECK(last_ack(NULL) == 0 && g_rf_dev_cmds[cmd_at[0]].icon_id == 0, "a count of 0 is ACKed and ignored");
            uint8_t raw46[32] = {0x20, 0x21, 0x12, 0x01, 0x41, RF_MSG_DEVICE_CMD_ICONS, RF_FLAG_ACK_REQ};
            uint8_t raw46h[30] = {0x12, 0x01, 0x41, RF_MSG_DEVICE_CMD_ICONS, RF_FLAG_ACK_REQ};
            CHECK(rf_is_valid_frame(raw46, sizeof(raw46)) && rf_is_valid_frame(raw46h, sizeof(raw46h)),
                  "rf_is_valid_frame() refuses RF_MSG_DEVICE_CMD_ICONS");

            /* The reported state of commands: button 2 on at 45 %, command 1 of device 0 off */
            #define UI_FRAME(...) do { uint8_t us[25] = {__VA_ARGS__}; last_ack(NULL); hub(RF_MSG_UI_STATE, RF_FLAG_ACK_REQ, us, sizeof(us)); \
                CHECK(last_ack(NULL) == 0, "a state frame got no ACK (line %d)", __LINE__); } while (0)
            rf_dev_cmd_t *u1 = &g_rf_dev_cmds[cmd_at[1]];
            uint8_t cv = g_config_version;
            int nb = g_rf_button_count;
            bool was_syncing = g_is_syncing_config, had_config = g_has_hub_config;
            g_is_syncing_config = false;
            g_has_hub_config = true;
            g_screen_dirty = false;
            UI_FRAME(cv, 2, RF_UI_KIND_BUTTON, 2, 0, RF_UI_STATE_ON, 45, RF_UI_KIND_DEV_CMD, 0, 1, RF_UI_STATE_OFF, RF_UI_LEVEL_NONE);
            CHECK(g_rf_buttons[2].ui_state == RF_UI_STATE_ON && g_rf_buttons[2].ui_level == 45 && u1->ui_state == RF_UI_STATE_OFF &&
                  u1->ui_level == RF_UI_LEVEL_NONE && g_screen_dirty, "a button and a row take their state, the screen is drawn again");
            UI_FRAME((uint8_t)(cv + 1), 1, RF_UI_KIND_BUTTON, 2, 0, RF_UI_STATE_OFF, 0);
            CHECK(g_rf_buttons[2].ui_state == RF_UI_STATE_ON, "a frame of another config version changes nothing");
            g_is_syncing_config = true;
            uint8_t us_sync[25] = {cv, 1, RF_UI_KIND_BUTTON, 2, 0, RF_UI_STATE_OFF, 0};
            last_ack(NULL);
            hub(RF_MSG_UI_STATE, RF_FLAG_ACK_REQ, us_sync, sizeof(us_sync));
            CHECK(g_rf_buttons[2].ui_state == RF_UI_STATE_ON, "nor does one in the middle of a push");
            CHECK(last_ack(NULL) == -1, "a state frame dropped in the middle of a push was ACKed: the Hub counts it as shown");
            g_is_syncing_config = false;
            UI_FRAME(cv, 5, RF_UI_KIND_BUTTON, 2, 0, RF_UI_STATE_OFF, 0);
            UI_FRAME(cv, 255, RF_UI_KIND_BUTTON, 2, 0, RF_UI_STATE_OFF, 0);
            CHECK(g_rf_buttons[2].ui_state == RF_UI_STATE_ON, "nor one with more items than a frame holds");
            UI_FRAME(cv, 4, RF_UI_KIND_BUTTON, (uint8_t)nb, 0, RF_UI_STATE_ON, 1, RF_UI_KIND_BUTTON, 255, 0, RF_UI_STATE_ON, 1,
                     RF_UI_KIND_DEV_CMD, 31, 200, RF_UI_STATE_ON, 1, 0x7F, 2, 0, RF_UI_STATE_OFF, 1);
            CHECK(g_rf_button_count == nb && g_rf_buttons[nb].ui_state == RF_UI_STATE_UNKNOWN && g_rf_buttons[2].ui_state == RF_UI_STATE_ON,
                  "an index past the lists and an unknown kind are ignored");
            UI_FRAME(cv, 2, RF_UI_KIND_BUTTON, 2, 0, RF_UI_STATE_ON, 101, RF_UI_KIND_DEV_CMD, 0, 1, 9, 50);
            CHECK(g_rf_buttons[2].ui_state == RF_UI_STATE_ON && g_rf_buttons[2].ui_level == RF_UI_LEVEL_NONE &&
                  u1->ui_state == RF_UI_STATE_UNKNOWN, "a level over 100 is none, an unknown state draws nothing");
            UI_FRAME(cv, 1, RF_UI_KIND_DEV_CMD, 0, 1, RF_UI_STATE_ON, 7);
            uint8_t ui_dc[25] = {0, 1, 3, 'V', 'o', 'l'};
            hub(RF_MSG_DEVICE_CMD_CHUNK, RF_FLAG_ACK_REQ, ui_dc, sizeof(ui_dc));
            hub(RF_MSG_BUTTON_LIST_CHUNK, RF_FLAG_ACK_REQ, sb, sizeof(sb));
            CHECK(g_rf_buttons[2].ui_state == RF_UI_STATE_UNKNOWN && u1->ui_state == RF_UI_STATE_UNKNOWN,
                  "a new config's button and row start without a state (%d, %d)", g_rf_buttons[2].ui_state, u1->ui_state);
            hub(RF_MSG_DEVICE_CMD_ICONS, RF_FLAG_ACK_REQ, di, sizeof(di)); /* back, for the save below */
            uint8_t raw37[32] = {0x20, 0x21, 0x12, 0x01, 0x41, RF_MSG_UI_STATE, RF_FLAG_ACK_REQ};
            CHECK(rf_is_valid_frame(raw37, sizeof(raw37)), "rf_is_valid_frame() refuses RF_MSG_UI_STATE");
            g_is_syncing_config = was_syncing;
            g_has_hub_config = had_config;

            /* saved and loaded as command_icons */
            save_rf_config();
            g_rf_dev_cmds[cmd_at[1]].icon_id = 0;
            g_rf_dev_cmds[cmd_at[1]].flags = 0;
            g_rf_dev_cmds[cmd_at[2]].flags = 0;
            load_rf_config();
            int r1 = -1, r2 = -1;
            for (int j = 0; j < g_rf_dev_cmd_count; j++) {
                if (g_rf_dev_cmds[j].dev_idx == 0 && g_rf_dev_cmds[j].cmd_idx == 1) r1 = j;
                if (g_rf_dev_cmds[j].dev_idx == 0 && g_rf_dev_cmds[j].cmd_idx == 2) r2 = j;
            }
            CHECK(r1 >= 0 && g_rf_dev_cmds[r1].icon_id == 464 && g_rf_dev_cmds[r1].flags == RF_BTN_FLAG_ICON_ONLY,
                  "after a reload entry 1 keeps icon 464 and Icon only");
            CHECK(r2 >= 0 && g_rf_dev_cmds[r2].flags == RF_BTN_FLAG_CONFIRM, "after a reload entry 2 keeps Confirm");

            /* Confirm: the first press asks, OK sends it (device_browser_ok_confirm, remote_main.c) */
            g_current_view = VIEW_DEVICE_BROWSER;
            g_browse_dev = 0;
            sent_type(RF_MSG_DEVICE_CMD_INDEX, NULL);
            CHECK(!device_browser_ok_confirm(), "OK with nothing pending confirms nothing");
            device_browser_activate(2);
            CHECK(!sent_type(RF_MSG_DEVICE_CMD_INDEX, NULL), "a Confirm entry is not sent on its first press");
            CHECK(device_browser_ok_confirm(), "OK confirms the pending device-page entry");
            CHECK(sent_type(RF_MSG_DEVICE_CMD_INDEX, NULL), "and the entry is sent");
            CHECK(!device_browser_ok_confirm(), "a second OK has nothing left to confirm");
            device_browser_activate(1);
            CHECK(sent_type(RF_MSG_DEVICE_CMD_INDEX, NULL), "an entry without Confirm is sent on its first press");
            device_browser_activate(2);
            device_browser_activate(2);
            CHECK(sent_type(RF_MSG_DEVICE_CMD_INDEX, NULL), "a second press of a Confirm entry sends it");

            /* OK confirms only in the 4 s, on the page that asked, while the entry is selected */
            device_browser_activate(2);
            g_confirm_pending_btn_deadline_ms = get_monotonic_ms();
            CHECK(!device_browser_ok_confirm() && !sent_type(RF_MSG_DEVICE_CMD_INDEX, NULL),
                  "OK after the 4 s confirms nothing");
            device_browser_activate(2);
            g_browse_dev = 1;
            CHECK(!device_browser_ok_confirm() && !sent_type(RF_MSG_DEVICE_CMD_INDEX, NULL),
                  "OK on another device's page does not send the entry that asked");
            g_browse_dev = 0;
            device_browser_move(-1);
            CHECK(!device_browser_ok_confirm() && !sent_type(RF_MSG_DEVICE_CMD_INDEX, NULL),
                  "OK after the selection moved does not send the entry that asked");
            device_browser_activate(2);
            device_browser_activate(1);
            CHECK(sent_type(RF_MSG_DEVICE_CMD_INDEX, NULL), "a tap on another entry sends that one");
            CHECK(!device_browser_ok_confirm() && !sent_type(RF_MSG_DEVICE_CMD_INDEX, NULL),
                  "OK after a tap on another entry does not send the entry that asked");
            device_browser_activate(2);
            device_browser_back();
            g_current_view = VIEW_DEVICE_BROWSER;
            g_browse_dev = 0;
            CHECK(!device_browser_ok_confirm() && !sent_type(RF_MSG_DEVICE_CMD_INDEX, NULL),
                  "OK after Back and the same page again does not send the entry that asked");
            {
                /* the Devices key under the screen, reported as a touch: the list, then the same
                 * device again */
                bool cap = g_cap_buttons_enabled, hint = g_key_hint_pending;
                g_cap_buttons_enabled = true;
                bool syncing = g_is_syncing_config;
                g_key_hint_pending = false; /* the key hint takes the touch first */
                g_is_syncing_config = false; /* the chunks above mark a sync, which ignores touches */
                device_browser_activate(2);
                handle_screen_touch_tap(FB_WIDTH - 10, FB_HEIGHT + 10);
                bool to_list = g_current_view == VIEW_DEVICE_BROWSER && g_browse_dev == -1;
                device_browser_activate(0);
                CHECK(to_list && g_browse_dev == 0 && !device_browser_ok_confirm() &&
                          !sent_type(RF_MSG_DEVICE_CMD_INDEX, NULL),
                      "OK after a touch of the Devices key and the same device again does not send the entry that asked");
                g_cap_buttons_enabled = cap;
                g_key_hint_pending = hint;
                g_is_syncing_config = syncing;
                g_current_view = VIEW_DEVICE_BROWSER;
                g_browse_dev = 0;
            }

            /* a held Confirm entry does not send without asking; a held plain one does */
            {
                int y1 = -1, y2 = -1;
                for (int y = 0; y < FB_HEIGHT; y++) {
                    int it = list_item_at(FB_WIDTH / 2, y);
                    if (it == 1 && y1 < 0) y1 = y;
                    if (it == 2 && y2 < 0) y2 = y;
                }
                CHECK(y1 >= 0 && y2 >= 0, "the device page has rows for entries 1 and 2");
                bool hint = g_key_hint_pending;
                bool syncing = g_is_syncing_config;
                g_key_hint_pending = false; /* the key hint takes the touch first */
                g_is_syncing_config = false; /* the chunks above mark a sync, whose screen covers the page */
                uint64_t t0 = get_monotonic_ms();
                screen_btn_touch_down(FB_WIDTH / 2, y2, t0);
                screen_btn_touch_tick(t0 + 1000);
                screen_btn_touch_up();
                CHECK(!sent_type(RF_MSG_DEVICE_CMD_INDEX, NULL), "holding a Confirm entry sends nothing");
                screen_btn_touch_down(FB_WIDTH / 2, y1, t0);
                screen_btn_touch_tick(t0 + 1000);
                screen_btn_touch_up();
                CHECK(sent_type(RF_MSG_DEVICE_CMD_INDEX, NULL), "holding an entry without Confirm sends it");
                device_browser_activate(2);
                screen_btn_touch_down(FB_WIDTH / 2, y1, t0);
                screen_btn_touch_tick(t0 + 1000);
                screen_btn_touch_up();
                sent_type(RF_MSG_DEVICE_CMD_INDEX, NULL);
                CHECK(!device_browser_ok_confirm() && !sent_type(RF_MSG_DEVICE_CMD_INDEX, NULL),
                      "OK after holding another entry does not send the entry that asked");
                g_key_hint_pending = hint;
                g_is_syncing_config = syncing;
            }
            g_browse_dev = -1;

            /* a new 0x12 for an entry clears its icon and flags */
            uint8_t dc[25] = {0, 1, 3};
            memcpy(&dc[3], "Vol", 3);
            hub(RF_MSG_DEVICE_CMD_CHUNK, RF_FLAG_ACK_REQ, dc, sizeof(dc));
            r1 = -1;
            for (int j = 0; j < g_rf_dev_cmd_count; j++)
                if (g_rf_dev_cmds[j].dev_idx == 0 && g_rf_dev_cmds[j].cmd_idx == 1) r1 = j;
            CHECK(r1 >= 0 && g_rf_dev_cmds[r1].icon_id == 0 && g_rf_dev_cmds[r1].flags == 0,
                  "a new 0x12 for the entry clears its icon and flags");
            last_ack(NULL);
        }
    }

    char cdir[512];
    snprintf(cdir, sizeof(cdir), "%s", getenv("HARMONY_MOCK_DIR") ? getenv("HARMONY_MOCK_DIR") : "/tmp/harmony_mock");
    mkdir(cdir, 0755);
    strncat(cdir, "/data", sizeof(cdir) - strlen(cdir) - 1);
    mkdir(cdir, 0755);
    strncat(cdir, "/assets", sizeof(cdir) - strlen(cdir) - 1);
    mkdir(cdir, 0755);
    strncat(cdir, "/custom", sizeof(cdir) - strlen(cdir) - 1);
    mkdir(cdir, 0755);
    uint8_t icon[30];
    for (int i = 0; i < 30; i++) icon[i] = (uint8_t)(0x40 + i);
    uint8_t is[25] = {0};
    is[1] = 30; is[3] = 2;
    memcpy(&is[5], "ic9", 3);
    hub(RF_MSG_ICON_START, RF_FLAG_ACK_REQ, is, sizeof(is));
    uint8_t ic[25] = {0};
    ic[0] = 0; ic[2] = 22; memcpy(&ic[3], icon, 22);
    hub(RF_MSG_ICON_CHUNK, RF_FLAG_ACK_REQ, ic, sizeof(ic));
    hub(RF_MSG_ICON_CHUNK, RF_FLAG_ACK_REQ, ic, sizeof(ic)); /* resent after a lost ACK */
    memset(ic, 0, sizeof(ic));
    ic[0] = 1; ic[2] = 8; memcpy(&ic[3], icon + 22, 8);
    hub(RF_MSG_ICON_CHUNK, RF_FLAG_ACK_REQ, ic, sizeof(ic));
    last_ack(NULL);
    uint16_t crc = rf_crc16(icon, sizeof(icon));
    uint8_t ie[25] = {(uint8_t)(crc & 0xFF), (uint8_t)(crc >> 8)};
    hub(RF_MSG_ICON_END, RF_FLAG_ACK_REQ, ie, sizeof(ie));
    int st = last_ack(NULL);
    CHECK(st == 0, "an icon with a chunk sent twice failed its check (ACK status %d)", st);

    /* 3. OTA: 100 bytes, stop-and-wait chunks */
    uint8_t img[100];
    for (int i = 0; i < 100; i++) img[i] = (uint8_t)(i * 7);
    uint8_t digest[32];
    sha256_ctx_t c;
    sha256_init(&c);
    sha256_update(&c, img, sizeof(img));
    sha256_final(digest, &c);
    uint32_t crc32 = rf_crc32(img, sizeof(img));
    uint8_t os[25] = {100, 0, 0, 0, 5, 0, (uint8_t)crc32, (uint8_t)(crc32 >> 8), (uint8_t)(crc32 >> 16), (uint8_t)(crc32 >> 24)};
    g_battery_info.percent = 90;

    s_tmp_full = 1;
    hub(RF_MSG_OTA_START, RF_FLAG_ACK_REQ, os, sizeof(os));
    st = last_ack(NULL);
    CHECK(st == 0x03, "OTA_START with /tmp full answered status %d", st);
    s_tmp_full = 0;

    hub(RF_MSG_OTA_START, RF_FLAG_ACK_REQ, os, sizeof(os));
    last_ack(NULL);
    send_image(img);
    uint8_t far[25] = {0xE7, 0x03, 22}; /* chunk 999 */
    hub(RF_MSG_OTA_CHUNK, 0, far, sizeof(far));
    struct stat ost;
    char opath[512];
    snprintf(opath, sizeof(opath), "%s/remote_ui.ota.gz", s_dir);
    fflush(NULL);
    __real_stat(opath, &ost);
    CHECK(ost.st_size <= 100, "a chunk outside the image made the file %ld bytes long", (long)ost.st_size);
    last_ack(NULL);

    /* the Hub's OTA_END was lost; it starts again: every chunk is here, only OTA_END is needed */
    hub(RF_MSG_OTA_START, RF_FLAG_ACK_REQ, os, sizeof(os));
    uint16_t resume = 0;
    st = last_ack(&resume);
    CHECK(st == 0 && resume == 5, "a complete checkpoint was offered as resume chunk %u (status %d)", resume, st);

    /* OTA_END without the digest marker is refused, nothing is unpacked */
    uint8_t oe[25] = {0};
    s_system_calls = 0;
    hub(RF_MSG_OTA_END, RF_FLAG_ACK_REQ, oe, sizeof(oe));
    st = last_ack(NULL);
    CHECK(st == 0x06 && s_system_calls <= 1, "OTA_END without a digest: status %d, %d shell commands", st, s_system_calls);

    /* nor is an image that is not the one the Hub announced */
    hub(RF_MSG_OTA_START, RF_FLAG_ACK_REQ, os, sizeof(os));
    st = last_ack(NULL);
    send_image(img);
    last_ack(NULL);
    oe[0] = 0x01;
    memcpy(&oe[1], digest, 20);
    oe[20] ^= 1;
    s_system_calls = 0;
    hub(RF_MSG_OTA_END, RF_FLAG_ACK_REQ, oe, sizeof(oe));
    int end = last_ack(NULL);
    CHECK(st == 0 && end == 0x06 && s_system_calls <= 1, "OTA_END with another digest: start %d, end %d, %d shell commands",
          st, end, s_system_calls);

    /* 4. Screen timeout 0 from the Hub */
    uint8_t sp[25] = {0};
    sp[0] = 2; sp[1] = 1; sp[3] = 0; sp[4] = 0;
    sp[17] = 1; /* no-screen mode: no drawing in the test */
    g_fb_mem = NULL;
    hub(RF_MSG_SETTINGS_PUSH, RF_FLAG_ACK_REQ, sp, sizeof(sp));
    CHECK(g_timeout_seconds >= 5, "screen timeout 0 from the Hub stored as %d s", g_timeout_seconds);
    /* payload[24], Font Size and Number Pad: only with RF_SET_UI_OPTS_VALID (an older Hub sends 0,
       and the remote's own values stay) */
    g_font_size = RF_FONT_LARGE;
    g_numpad_enabled = false;
    hub(RF_MSG_SETTINGS_PUSH, RF_FLAG_ACK_REQ, sp, sizeof(sp));
    CHECK(g_font_size == RF_FONT_LARGE && !g_numpad_enabled, "byte 24 of 0 (an older Hub) keeps Font Size and Number Pad");
    sp[24] = (uint8_t)(RF_SET_UI_OPTS_VALID | RF_FONT_XLARGE);
    hub(RF_MSG_SETTINGS_PUSH, RF_FLAG_ACK_REQ, sp, sizeof(sp));
    CHECK(g_font_size == RF_FONT_XLARGE && g_numpad_enabled, "byte 24 from this Hub sets Extra Large and the number pad on");
    sp[24] = (uint8_t)(RF_SET_UI_OPTS_VALID | RF_SET_NUMPAD_DISABLED);
    hub(RF_MSG_SETTINGS_PUSH, RF_FLAG_ACK_REQ, sp, sizeof(sp));
    CHECK(g_font_size == RF_FONT_NORMAL && !g_numpad_enabled, "and Normal with the number pad off");
    sp[24] = 0;

    /* The blob frames go to their receiver: a START by its kind (plugin packages to
     * remote_plugin.c, the IR kinds to remote_blob.c), a CHUNK and an END to the receiver of the
     * last START; a START while the other receiver has a blob open is refused as busy */
    {
        uint8_t bs[25] = {0}, bc[25] = {0}, be[25] = {0};
        be[0] = 1;
        s_route_test = true;
        s_routed[0] = '\0';
        last_ack(NULL);
        bs[0] = RF_BLOB_KIND_IR_CONFIG;
        hub(RF_MSG_BLOB_START, RF_FLAG_ACK_REQ, bs, sizeof(bs));
        hub(RF_MSG_BLOB_CHUNK, RF_FLAG_ACK_REQ, bc, sizeof(bc));
        hub(RF_MSG_BLOB_END, RF_FLAG_ACK_REQ, be, sizeof(be));
        bs[0] = RF_BLOB_KIND_PLUGIN;
        hub(RF_MSG_BLOB_START, RF_FLAG_ACK_REQ, bs, sizeof(bs));
        hub(RF_MSG_BLOB_CHUNK, RF_FLAG_ACK_REQ, bc, sizeof(bc));
        hub(RF_MSG_BLOB_END, RF_FLAG_ACK_REQ, be, sizeof(be));
        hub(RF_MSG_BLOB_END, RF_FLAG_ACK_REQ, be, sizeof(be)); /* repeated: still the plugin's */
        CHECK(strcmp(s_routed, "bbbpppp") == 0, "blob frames by kind, then to the last START's receiver (%s)", s_routed);
        s_routed[0] = '\0';
        s_fake_plugin_open = true;
        bs[0] = RF_BLOB_KIND_IR_PROTOCOLS;
        last_ack(NULL);
        hub(RF_MSG_BLOB_START, RF_FLAG_ACK_REQ, bs, sizeof(bs));
        int st = last_ack(NULL);
        CHECK(s_routed[0] == '\0' && st == RF_BLOB_BUSY, "an IR blob while a plugin package is open: busy (%d, %s)", st, s_routed);
        s_fake_plugin_open = false;
        s_fake_blob_open = true;
        bs[0] = RF_BLOB_KIND_PLUGIN;
        hub(RF_MSG_BLOB_START, RF_FLAG_ACK_REQ, bs, sizeof(bs));
        st = last_ack(NULL);
        CHECK(s_routed[0] == '\0' && st == RF_BLOB_BUSY, "a plugin package while an IR blob is open: busy (%d, %s)", st, s_routed);
        hub(RF_MSG_BLOB_CHUNK, RF_FLAG_ACK_REQ, bc, sizeof(bc)); /* the IR blob's data goes on */
        CHECK(strcmp(s_routed, "b") == 0, "and the open IR blob keeps its frames (%s)", s_routed);
        s_fake_blob_open = false;
        s_route_test = false;
    }

    /* 5. The version report announces device browsing */
    last_ack(NULL);
    send_version_report_rf();
    uint8_t caps = 0;
    CHECK(sent_type(RF_MSG_VERSION_REPORT, &caps) && (caps & RF_CAP_DEVICE_CMDS), "version report caps 0x%02X", caps);
    const uint8_t p7_always = (uint8_t)((RF_CAP_NAV_KEYS | RF_CAP_UI_STATE | RF_CAP_HA_DEVICES | RF_CAP_KEY_FEEDBACK) >> 16);
    CHECK((s_sent_p7 & p7_always) == p7_always && !(s_sent_p7 & (uint8_t)~(p7_always | ((RF_CAP_IR_TX | RF_CAP_IR_RX) >> 16))),
          "version report payload[7] 0x%02X: RF_CAP_NAV_KEYS, RF_CAP_UI_STATE, RF_CAP_HA_DEVICES, RF_CAP_KEY_FEEDBACK (and the IR bits the remote has)", s_sent_p7);
    /* payload[9]: RF_CAP9_DEVICE_ICONS (#741), RF_CAP9_STEP_STATE */
    send_version_report_rf();
    {
        uint8_t r[64];
        int caps9 = -1, p7 = -1;
        ssize_t n;
        while ((n = recv(s_hub, r, sizeof(r), MSG_DONTWAIT)) > 0)
            if (n >= 32 && r[0] == 0x20 && r[5] == RF_MSG_VERSION_REPORT) { caps9 = r[16]; p7 = r[14]; }
        CHECK(caps9 >= 0 && (caps9 & RF_CAP9_DEVICE_ICONS), "version report payload[9] 0x%02X lacks RF_CAP9_DEVICE_ICONS", caps9);
        CHECK(caps9 >= 0 && (caps9 & RF_CAP9_STEP_STATE), "version report payload[9] 0x%02X lacks RF_CAP9_STEP_STATE", caps9);
        CHECK(p7 >= 0 && (p7 & p7_always) == p7_always, "the same report keeps payload[7] 0x%02X", p7);
    }

    /* 6. Non-zero peer WPIDs establish link; lost status clears after 6 s and holds within 6 s */
    g_has_hub_config = false;
    g_pairing_state = 0;
    g_rf_link_connected = true;
    g_screen_on = true;
    uint8_t link_lost[7] = {0x10, 0x01, 0x41, 0x04, 0x47, 0x0B, 0x88};
    rf_handle_link_status(link_lost);
    CHECK(!g_rf_link_connected && g_pairing_state == 0,
        "link status with lost bit set kept connected (state %d, connected %d)",
        g_pairing_state, g_rf_link_connected);

    uint8_t link_other_wpid[7] = {0x10, 0x01, 0x41, 0x04, 0x07, 0x21, 0x40};
    rf_handle_link_status(link_other_wpid);
    CHECK(g_rf_link_connected && g_pairing_state == 2,
        "link status 0x07 with non-zero wpid did not mark connected (state %d, connected %d)",
        g_pairing_state, g_rf_link_connected);

    g_pairing_state = 0;
    g_rf_link_connected = false;
    uint8_t link_ok[7] = {0x10, 0x01, 0x41, 0x04, 0x07, 0x0B, 0x88};
    rf_handle_link_status(link_ok);
    CHECK(g_rf_link_connected && g_pairing_state == 2,
        "link status with wpid 0x880B did not mark connected (state %d, connected %d)",
        g_pairing_state, g_rf_link_connected);

    /* A lost frame within 6 s of a good one keeps the link up. */
    rf_handle_link_status(link_lost);
    CHECK(g_rf_link_connected,
        "link status lost within 6 s of link_ok cleared g_rf_link_connected");
    while (recv(s_hub, discard, sizeof(discard), MSG_DONTWAIT) > 0) {}

    /* A status 0 event completes pairing and requests the Hub configuration. */
    g_pairing_state = 1;
    g_rf_link_connected = false;
    pairing_event[4] = 0x00;
    rf_handle_pairing_event(pairing_event);
    CHECK(g_pairing_state == 2 && g_rf_link_connected,
        "pairing status 0 did not complete pairing (state %d, connected %d)",
        g_pairing_state, g_rf_link_connected);
    while (recv(s_hub, discard, sizeof(discard), MSG_DONTWAIT) > 0) {}

    /* Frames with numbers above 15 are acknowledged by their low 4 bits: each is sent once */
    {
        bool key_ack = g_key_ack_enabled;
        pthread_t hub_thread;
        g_key_ack_enabled = true;
        g_tx_seq = 14;
        pthread_create(&hub_thread, NULL, acking_hub, NULL);
        for (int i = 0; i < 10; i++) {
            rf_send_button_event(0x00E9, 1); /* Volume Up */
            rf_send_button_event(0x00E9, 0);
        }
        uint8_t data[60] = {0}, status = 0xFF;
        int rc = remote_blob_send(0, 0, data, sizeof(data), &status);
        const uint8_t end[32] = {0};
        if (write(g_rf_fd, end, sizeof(end)) != (ssize_t)sizeof(end)) perror("write");
        pthread_join(hub_thread, NULL);
        g_key_ack_enabled = key_ack;
        CHECK(s_acked[RF_MSG_BUTTON_PRESS] == 20, "10 acknowledged presses and releases took %d frames, not 20",
              s_acked[RF_MSG_BUTTON_PRESS]);
        CHECK(rc == 0 && status == RF_BLOB_OK && s_acked[RF_MSG_BLOB_START] == 1,
              "an acknowledged upload ended with %d (status 0x%02X, %d starts)", rc, status, s_acked[RF_MSG_BLOB_START]);
    }

    g_running = false;
    if (s_failures) {
        printf("[-] test_remote_rf_decoders: %d failure(s)\n", s_failures);
        return 1;
    }
    printf("[+] test_remote_rf_decoders: resent chunks stored once, OTA receiver checks its input\n");
    return 0;
}
