/* hub_daemon's hand-off of a Bluetooth key to hub_btstack (hw_action.c, the key pipe
 * /tmp/bthid_input). open() of the pipe is wrapped (-Wl,--wrap=open): the test gives hw_action.c
 * one end of a datagram socket pair instead, so every write() arrives as one message and the
 * number of writes can be counted.
 *
 *   - the target line and the command go in ONE write. They were two writes: another writer's
 *     command could land between the two, and a full pipe could take the target and lose the key.
 *   - a write the pipe refuses is reported (return value, log line). The result of both writes
 *     was ignored and the key counted as sent.
 *   - a timed hold (hw_hold.c: a sequence step with "hold") of a fire_once command keeps its key
 *     down for the hold; the same key pressed on a remote is still one tap. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#include "../payload/source/cJSON.h"
#include "../payload/source/hw_action.h"
#include "../payload/source/orchestrator.h"
#include "../payload/source/hub_events.h"
#include "../payload/source/net_action.h"
int g_log_level = 3; /* hub_log.h: every line, as before the levels */


#define PIPE_PATH "/tmp/bthid_input"
#define HOST_ADDR "00:11:22:33:44:55"
#define A16 "aaaaaaaaaaaaaaaa"
#define A64 A16 A16 A16 A16

/* ---- what hw_action.c needs from the rest of hub_daemon ---- */
orch_state_t orch_get_state(void) { return ORCH_STATE_RUNNING; }
const char *orch_get_current_activity(void) { return "1"; }
void hub_events_emit(hub_event_type_t type, cJSON *payload) { (void)type; cJSON_Delete(payload); }
/* HTTP/TCP devices (net_action.c): none in these tests */
int net_action_send(const cJSON *dev, const cJSON *cmd, const char *dev_id, const char *dev_name, const char *command, int live_key, key_trace_t *trace) { (void)trace; (void)dev; (void)cmd; (void)dev_id; (void)dev_name; (void)command; (void)live_key; return 0; }
int device_state_report(const cJSON *obj, int sender, cJSON **answer) { (void)obj; (void)sender; if (answer) *answer = NULL; return 200; }
#include "../payload/source/plugin_mgr.h"
int plugin_mgr_is_on_demand(const char *plugin_id) { (void)plugin_id; return 0; }
int plugin_mgr_send_on_demand(const char *plugin_id, const char *json_payload, plugin_drop_fn drop, const char *req_id, unsigned seq) { (void)plugin_id; (void)json_payload; (void)drop; (void)req_id; (void)seq; return -1; }
int plugin_mgr_output_plugin_state(const char *plugin_id) { (void)plugin_id; return 0; }
/* The device list: hw_action.c takes a copy today; with the shared-snapshot change it takes a
 * reference instead. Both forms are here so this test builds either way. */
static cJSON *device_list_new(void) {
    /* btAutoReconnect 0: the key itself is the subject, not the reconnect it can trigger */
    return cJSON_Parse("{\"devices\":[{\"id\":\"2\",\"name\":\"Box\",\"type\":\"BT\",\"bdaddr\":\"" HOST_ADDR "\","
                       "\"btAutoReconnect\":0,\"interDeviceDelay\":0,\"interKeyDelay\":0,\"holdInterKeyDelay\":0,"
                       "\"commands\":[{\"name\":\"DirectionRight\",\"keyCode\":\"HID:07:4F\"},"
                       "{\"name\":\"Home\",\"keyCode\":\"HID:0C:223\"},"
                       "{\"name\":\"PowerToggle\",\"keyCode\":\"HID:0C:0030\"},"
                       "{\"name\":\"Once\",\"keyCode\":\"HID:07:4F\",\"commandClass\":\"fire_once\"},"
                       "{\"name\":\"Seek Backward\",\"keyCode\":\"comma\"},"
                       "{\"name\":\"Menu\",\"keyCode\":\"HID:01:0082\"},"
                       "{\"name\":\"Enter\",\"keyCode\":\"enter\"},"
                       "{\"name\":\"Long64\",\"keyCode\":\"" A64 "\"},"
                       "{\"name\":\"Long65\",\"keyCode\":\"" A64 "a\"},"
                       "{\"name\":\"Stock\",\"keyCode\":\"G:HID 16 Bit:()(0C000223)():1\"},"
                       "{\"name\":\"Login\",\"keyCode\":\"BT:SCRIPT:KEY tab\\nTEXT me\"}]}]}");
}
cJSON *get_device_list_copy(void);
cJSON *get_device_list_copy(void) { return device_list_new(); }
struct cfg_snap;
static cJSON *s_shared_list;
const cJSON *get_device_list_acquire(struct cfg_snap **snap);
const cJSON *get_device_list_acquire(struct cfg_snap **snap) {
    if (!s_shared_list) s_shared_list = device_list_new();
    *snap = (struct cfg_snap *)&s_shared_list;
    return s_shared_list;
}
void release_device_list(struct cfg_snap **snap);
void release_device_list(struct cfg_snap **snap) { *snap = NULL; }
int ir_encode_pronto(const char *pronto, uint8_t repeats, uint32_t gap, uint8_t **out_bin, size_t *out_len) {
    (void)pronto; (void)repeats; (void)gap; (void)out_bin; (void)out_len;
    return -1;
}
int ir_encode_raw(uint32_t freq_hz, const uint32_t *timings_us, size_t count, uint8_t repeats, uint8_t **out_bin, size_t *out_len) {
    (void)freq_hz; (void)timings_us; (void)count; (void)repeats; (void)out_bin; (void)out_len;
    return -1;
}
int ir_encode_harmony_keycode(const char *keycode, uint8_t repeats, uint8_t **out_bin, size_t *out_len) {
    (void)keycode; (void)repeats; (void)out_bin; (void)out_len;
    return -1;
}
/* the RC5 toggle bit of a press (ir_encoder.c): not looked at here */
int ir_keycode_has_toggle(const char *keycode) { (void)keycode; return 0; }
int ir_encode_harmony_keycode_toggle(const char *keycode, uint8_t repeats, int toggle, uint8_t **out_bin, size_t *out_len) {
    (void)toggle;
    return ir_encode_harmony_keycode(keycode, repeats, out_bin, out_len);
}
/* repeat parts of a press (ir_encoder.c): none here, a tap is one send */
int ir_press_repeat_parts(const char *keycode, const uint8_t *blob, size_t blob_len, int press_min_repeats) {
    (void)keycode; (void)blob; (void)blob_len; (void)press_min_repeats;
    return 0;
}
int ir_blob_has_finish_part(const uint8_t *blob, size_t blob_len) {
    (void)blob;
    (void)blob_len;
    return 0;
}

int ir_blob_has_repeat_part(const uint8_t *blob, size_t blob_len) {
    (void)blob;
    (void)blob_len;
    return 1;
}
int ir_press_waits_for_hold(const char *keycode, const uint8_t *blob, size_t blob_len, int press_min_repeats) {
    (void)keycode; (void)blob; (void)blob_len; (void)press_min_repeats;
    return 0;
}
int ir_i2s_blast_blob(const uint8_t *blob, size_t len, uint8_t port_mask) { (void)blob; (void)len; (void)port_mask; return 0; }
/* The held-key IR player change adds these to the transmitter; unused here */
#include "ir_i2s.h"
int ir_i2s_blast_blob_part(const uint8_t *blob, size_t blob_len, int part, uint8_t port_mask) { (void)blob; (void)blob_len; (void)part; (void)port_mask; return -1; }
int ir_i2s_part_encode(const uint8_t *blob, size_t blob_len, int part, ir_i2s_part_t **out) { (void)blob; (void)blob_len; (void)part; if (out) *out = NULL; return -1; }
void ir_i2s_part_free(ir_i2s_part_t *p) { (void)p; }
uint32_t ir_i2s_part_air_us(const ir_i2s_part_t *p) { (void)p; return 0; }
int ir_i2s_tx_begin(ir_i2s_tx_t **out, uint8_t port_mask) { (void)port_mask; if (out) *out = NULL; return -1; }
int ir_i2s_tx_queue(ir_i2s_tx_t *tx, const ir_i2s_part_t *p) { (void)tx; (void)p; return -1; }
int ir_i2s_tx_drain(ir_i2s_tx_t *tx) { (void)tx; return 0; }
void ir_i2s_tx_end(ir_i2s_tx_t *tx) { (void)tx; }
void ir_i2s_tx_hold(int on) { (void)on; }
void ir_free_encoded(uint8_t *bin) { free(bin); }

/* ---- the pipe ---- */
enum { PIPE_TAKES, PIPE_REFUSES, PIPE_MISSING };
static int s_pipe_mode = PIPE_TAKES;
static int s_sock[2] = { -1, -1 }; /* [0] the test reads, [1] hw_action.c writes */

int __real_open(const char *path, int flags, ...);
int __wrap_open(const char *path, int flags, ...) {
    mode_t mode = 0;
    if (flags & O_CREAT) {
        va_list ap;
        va_start(ap, flags);
        mode = (mode_t)va_arg(ap, int);
        va_end(ap);
    }
    if (path && strcmp(path, PIPE_PATH) == 0) {
        if (s_pipe_mode == PIPE_MISSING) {
            errno = ENXIO; /* a FIFO nobody reads */
            return -1;
        }
        /* a descriptor every write to fails */
        if (s_pipe_mode == PIPE_REFUSES) return __real_open("/dev/null", O_RDONLY);
        return dup(s_sock[1]);
    }
    return __real_open(path, flags, mode);
}

static int s_fail;
#define CHECK(cond, ...) do { if (!(cond)) { printf("[-] FAIL: " __VA_ARGS__); printf("\n"); s_fail = 1; } } while (0)

/* The writes since the last call, one per message; returns their number */
static int take_writes(char out[4][256]) {
    int n = 0;
    for (;;) {
        char buf[256];
        ssize_t r = recv(s_sock[0], buf, sizeof(buf) - 1, MSG_DONTWAIT);
        if (r < 0) break;
        buf[r] = '\0';
        if (n < 4) snprintf(out[n], 256, "%s", buf);
        n++;
    }
    return n;
}

static char s_script[128];
static int s_scripts;
static int s_script_rc;
static int take_script(const char *device_id, const char *inst, const char *bdaddr, const char *script) {
    (void)inst;
    s_scripts++;
    snprintf(s_script, sizeof(s_script), "%s %s %s", device_id, bdaddr, script);
    return s_script_rc;
}

/* what one send wrote, its result being ret: want in one write, nothing when want is NULL */
static void check_key(int ret, const char *command, int action, const char *want) {
    char got[4][256] = {{0}};
    int n = take_writes(got);
    CHECK(ret == 0, "%s (action %d): returned %d", command, action, ret);
    CHECK(n == (want ? 1 : 0), "%s (action %d): %d write(s) to the key pipe, the first '%s'", command, action, n, got[0]);
    CHECK(!want || strcmp(got[0], want) == 0, "%s (action %d): the write does not hold target and command", command, action);
}

static void one_key(const char *command, int action, const char *want) {
    check_key(hw_device_command_send_action("2", 0, command, action), command, action, want);
}

/* A hold of 400 ms as a sequence step drives it, on the test's clock: down, nothing at the beat, up */
static void timed_hold(const char *command, const char *down, const char *up) {
    hw_hold_t h;
    memset(&h, 0, sizeof(h));
    check_key(hw_hold_press(&h, "2", 0, command, 400, 0), command, HW_BTN_ACTION_PRESS, down);
    uint64_t beat = hw_hold_next_ms(&h), end = h.release_ms;
    CHECK(beat < end && hw_hold_tick(&h, beat) == 1, "%s is not held after its beat", command);
    check_key(0, command, HW_BTN_ACTION_REPEAT, NULL);
    CHECK(hw_hold_tick(&h, end) == 0, "%s is still held after its time", command);
    check_key(0, command, HW_BTN_ACTION_RELEASE, up);
}

int main(void) {
    /* Not a dry run: a dry run prints Bluetooth keys instead of handing them over. The pipe is
     * the test's socket pair (open wrapped), and btAutoReconnect 0 keeps commands to
     * hub_btstack's own socket out of this path. */
    g_dry_run = 0;
    if (socketpair(AF_UNIX, SOCK_DGRAM, 0, s_sock) != 0) {
        perror("socketpair");
        return 1;
    }

    /* 1. Press, release and tap: target and command in one write */
    one_key("DirectionRight", HW_BTN_ACTION_PRESS, "TARGET " HOST_ADDR "\nKBD_DOWN 4F\n");
    one_key("DirectionRight", HW_BTN_ACTION_RELEASE, "TARGET " HOST_ADDR "\nRELEASE\n");
    one_key("Home", HW_BTN_ACTION_TAP, "TARGET " HOST_ADDR "\nCONSUMER 223\n");

    /* 1a. A code that is a key name is sent, with the command's name for a code that is none (#680);
     * a code that cannot be sent leaves the name alone */
    one_key("Seek Backward", HW_BTN_ACTION_TAP, "TARGET " HOST_ADDR "\nKEY comma\tSeek Backward\n");
    one_key("Seek Backward", HW_BTN_ACTION_RELEASE, "TARGET " HOST_ADDR "\nKEYUP comma\tSeek Backward\n");
    one_key("Menu", HW_BTN_ACTION_PRESS, "TARGET " HOST_ADDR "\nKEYDOWN Menu\n");
    one_key("Enter", HW_BTN_ACTION_TAP, "TARGET " HOST_ADDR "\nKEY enter\n");

    /* a key name has at most 64 characters, as the bt_key action */
    one_key("Long64", HW_BTN_ACTION_TAP, "TARGET " HOST_ADDR "\nKEY " A64 "\tLong64\n");
    one_key("Long65", HW_BTN_ACTION_TAP, "TARGET " HOST_ADDR "\nKEY Long65\n");
    one_key("Stock", HW_BTN_ACTION_TAP, "TARGET " HOST_ADDR "\nCONSUMER 223\n");

    /* 1b. PowerToggle fires once for a key kept pressed on a remote, and is held for a timed hold;
     * so is a command whose class is fire_once by choice. A timed hold leaves nothing behind. */
    for (int i = 0; i < 2; i++) {
        one_key("PowerToggle", HW_BTN_ACTION_PRESS, "TARGET " HOST_ADDR "\nCONSUMER 30\n");
        one_key("PowerToggle", HW_BTN_ACTION_REPEAT, NULL);
        one_key("PowerToggle", HW_BTN_ACTION_RELEASE, NULL);
        usleep(100 * 1000); /* past the 90 ms same-button filter */
        if (i == 0) timed_hold("PowerToggle", "TARGET " HOST_ADDR "\nCONSUMER_DOWN 30\n", "TARGET " HOST_ADDR "\nCONSUMER_UP\n");
        usleep(100 * 1000);
    }
    timed_hold("Once", "TARGET " HOST_ADDR "\nKBD_DOWN 4F\n", "TARGET " HOST_ADDR "\nRELEASE\n");

    /* 1c. A saved script: once per press, nothing on the pipe from here */
    char none[4][256];
    hw_set_bt_script_handler(take_script);
    CHECK(hw_device_command_send_action("2", 0, "Login", HW_BTN_ACTION_PRESS) == 0, "a script's press failed");
    CHECK(hw_device_command_send_action("2", 0, "Login", HW_BTN_ACTION_REPEAT) == 0, "a script's hold failed");
    CHECK(hw_device_command_send_action("2", 0, "Login", HW_BTN_ACTION_RELEASE) == 0, "a script's release failed");
    CHECK(s_scripts == 1 && strcmp(s_script, "2 " HOST_ADDR " KEY tab\nTEXT me") == 0, "%d script(s) started, last '%s'", s_scripts, s_script);
    CHECK(take_writes(none) == 0, "a script's press wrote a key line");
    /* it sends nothing itself, so a caller does not wait for its answer (hw_device_command_is_bt) */
    CHECK(!hw_device_command_is_bt("2", 0, "Login") && hw_device_command_is_bt("2", 0, "Home"), "a script counts as a Bluetooth key");

    /* a script that did not start: its own error, also for a retry at once */
    static const struct { int rc, http; } refused[] = { { HW_ERR_BT_SCRIPT_BUSY, 503 }, { HW_ERR_BT_SCRIPT_BAD, 409 } };
    for (int i = 0; i < 2; i++) {
        const char *text = NULL;
        usleep(100 * 1000); /* past the 90 ms same-button filter */
        s_script_rc = refused[i].rc;
        for (int n = 0; n < 2; n++) {
            int rc = hw_device_command_send_action("2", 0, "Login", HW_BTN_ACTION_TAP);
            CHECK(rc == refused[i].rc, "a refused script, try %d: %d, expected %d", n + 1, rc, refused[i].rc);
        }
        CHECK(hw_send_result_http(refused[i].rc, &text) == refused[i].http && text && strstr(text, "Bluetooth script"),
              "%d answers '%s'", refused[i].rc, text ? text : "(none)");
    }

    /* 2. A pipe that refuses the write: the key is not reported as sent, and the log says so */
    char got[4][256] = {{0}};
    char logpath[] = "/tmp/bt_key_handoff_XXXXXX";
    int logfd = mkstemp(logpath);
    fflush(stdout);
    int saved_out = dup(STDOUT_FILENO);
    dup2(logfd, STDOUT_FILENO);
    s_pipe_mode = PIPE_REFUSES;
    int ret = hw_device_command_send_action("2", 0, "DirectionRight", HW_BTN_ACTION_PRESS);
    fflush(stdout);
    dup2(saved_out, STDOUT_FILENO);
    close(saved_out);
    char logbuf[1024] = {0};
    ssize_t ln = pread(logfd, logbuf, sizeof(logbuf) - 1, 0);
    if (ln < 0) logbuf[0] = '\0';
    close(logfd);
    unlink(logpath);
    CHECK(ret != 0, "a refused write is reported as sent (returned %d)", ret);
    CHECK(strstr(logbuf, "not handed to hub_btstack") != NULL, "a refused write is not logged");
    CHECK(take_writes(got) == 0, "a refused write reached the pipe");

    /* 3. No pipe (hub_btstack not running): reported as before */
    s_pipe_mode = PIPE_MISSING;
    usleep(100 * 1000); /* past the 90 ms same-button filter */
    ret = hw_device_command_send_action("2", 0, "DirectionRight", HW_BTN_ACTION_PRESS);
    CHECK(ret != 0, "a key without a pipe is reported as sent (returned %d)", ret);

    if (s_fail) return 1;
    printf("[+] test_bt_key_handoff: target and command in one checked write\n");
    return 0;
}
