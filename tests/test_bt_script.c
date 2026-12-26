/* Saved Bluetooth scripts (bt_script.c, #680): the steps go to the script's host in order, a script
 * with a bad line sends nothing, one script a host runs at a time, a cancel ends a wait at once. Each
 * step waits for hub_btstack's answer (bt_ack.h, played here), and the script stops at the first that
 * did not go out: on a disconnected host it ran on and only its last part arrived. */
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

static int take_line(const char *target, const char *line);
#define STEP_ACK_MS 2000 /* the longest wait for an answer or a host, short here */
#define BT_SCRIPT_SEND(target, line) take_line(target, line)
#include "../payload/source/bt_script.c"

int g_dry_run = 0;

/* ---- bt_ack.c, played by the test ---- */
static uint32_t s_req;          /* the last request id; 0: an older hub_btstack, no answers */
static int s_pending;           /* waits that end without an answer before it comes */
static bt_ack_state_t s_answer = BT_ACK_ACKED;
static int s_nack_at;           /* the request refused, 0 none */
static const char *s_nack_reason = "no_link";
static int s_released, s_cancelled;
void bt_ack_track_begin(void) {}
uint32_t bt_ack_begin(const char *label, int log_nack) { (void)label; (void)log_nack; return s_req ? ++s_req : 0; }
uint32_t bt_ack_begin_to(const char *inst, const char *label, int log_nack) { (void)inst; return bt_ack_begin(label, log_nack); }
uint32_t bt_ack_track_end(void) { return s_req; }
int bt_ack_cancel(uint32_t id) { (void)id; s_cancelled++; return 0; }
void bt_ack_release(uint32_t id) { (void)id; s_released++; }
const char *bt_ack_reason_text(const char *reason) {
    return strcmp(reason, "no_link") == 0 ? "host not connected" : "not sent";
}
static volatile int s_linked;   /* the host's link is up */
int bt_ack_host_linked(const char *addr) { (void)addr; return s_linked; }
bt_ack_state_t bt_ack_wait(uint32_t id, int timeout_ms, bt_ack_result_t *out) {
    memset(out, 0, sizeof(*out));
    if (s_pending) {
        s_pending--;
        usleep((useconds_t)timeout_ms * 1000);
        return BT_ACK_PENDING;
    }
    if (s_nack_at && id == (uint32_t)s_nack_at) {
        snprintf(out->reason, sizeof(out->reason), "%s", s_nack_reason);
        return BT_ACK_NACKED;
    }
    return s_answer;
}

#define HOST "00:11:22:33:44:55"
static pthread_mutex_t s_out_lock = PTHREAD_MUTEX_INITIALIZER;
static char s_out[512];
static int s_takes = 1;
static int take_line(const char *target, const char *line) {
    pthread_mutex_lock(&s_out_lock);
    size_t n = strlen(s_out);
    if (s_takes) snprintf(s_out + n, sizeof(s_out) - n, "%s %s", target, line);
    pthread_mutex_unlock(&s_out_lock);
    return s_takes;
}

static int s_fail;
#define CHECK(cond, ...) do { if (!(cond)) { printf("[-] FAIL: " __VA_ARGS__); printf("\n"); s_fail = 1; } } while (0)

static int wait_done(int ms) {
    for (; ms > 0 && bt_script_active_count(); ms -= 5) usleep(5000);
    return bt_script_active_count() == 0;
}

int main(void) {
    CHECK(bt_script_start("2", HOST, "# search\r\n\r\n  key ctrl+f \r\nTEXT a  b\nWAIT 10\nKEY HID:07:0028") == 0, "the script did not start");
    CHECK(wait_done(3000), "the script does not end");
    CHECK(strcmp(s_out, HOST " KEY ctrl+f\n" HOST " TEXT a  b\n" HOST " KEY HID:07:0028\n") == 0, "steps sent:\n%s", s_out);

    static const char *const bad[] = { "", "# only a comment", "KEY up\nJUMP 3", "KEY", "KEYS up", "WAIT 10001", "WAIT 1s", "WAIT -1", "WAIT 0100000", "KEY a\tb", "KEY a\x1f" };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        s_out[0] = '\0';
        CHECK(bt_script_start("2", HOST, bad[i]) == HW_ERR_BT_SCRIPT_BAD, "\"%s\" was not refused", bad[i]);
        CHECK(bt_script_active_count() == 0 && !s_out[0], "\"%s\" sent a step", bad[i]);
    }
    char longkey[80] = "KEY ";
    memset(longkey + 4, 'a', 65);
    CHECK(bt_script_check(longkey) == 1, "a key name of 65 characters was not refused");
    longkey[68] = '\0';
    CHECK(bt_script_check(longkey) == 0, "a key name of 64 characters was refused");
    char text[300] = "TEXT ";
    memset(text + 5, 'a', 241);
    CHECK(bt_script_check(text) == 1, "a text of 241 bytes was not refused");
    text[245] = '\0';
    CHECK(bt_script_check(text) == 0, "a text of 240 bytes was refused");
    CHECK(bt_script_check("WAIT 010000\nWAIT 000000") == 0, "leading zeros of a WAIT were refused");
    CHECK(bt_script_check("# a\n\nKEY up\nJUMP") == 4, "the bad line is %d, expected 4", bt_script_check("# a\n\nKEY up\nJUMP"));

    /* what a save refuses: the length, and a line that is no step */
    char err[128] = "", big[BT_SCRIPT_MAX_LEN + 2];
    memset(big, '#', sizeof(big) - 1);
    big[sizeof(big) - 1] = '\0';
    memcpy(big, "KEY a\n", 6);
    CHECK(bt_script_check_save(big, err, sizeof(err)) == -1 && strstr(err, "longer than 1013 bytes"), "a script of 1014 bytes: %s", err);
    big[BT_SCRIPT_MAX_LEN] = '\0';
    CHECK(bt_script_check_save(big, err, sizeof(err)) == 0, "a script of 1013 bytes: %s", err);
    CHECK(bt_script_check_save("KEY a\nKEYS b", err, sizeof(err)) == -1 && strstr(err, "line 2 "), "a bad line: %s", err);

    CHECK(bt_script_start("2", HOST, "WAIT 10000\nKEY up") == 0, "the waiting script did not start");
    CHECK(bt_script_start("3", "00:11:22:33:44:55", "KEY down") == HW_ERR_BT_SCRIPT_BUSY, "a second script on the same host was not refused");
    CHECK(bt_script_start("4", "00:11:22:33:44:66", "WAIT 10000") == 0, "a script on another host was refused");
    bt_script_cancel("2");
    usleep(300 * 1000);
    CHECK(bt_script_active_count() == 1, "cancelling one device left %d scripts, expected 1", bt_script_active_count());
    bt_script_cancel(NULL);
    CHECK(wait_done(1000), "cancel does not end a wait");
    CHECK(!s_out[0], "a cancelled script sent:\n%s", s_out);

    /* a text keeps the host until its last character is typed, also when cancelled */
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    CHECK(bt_script_start("2", HOST, "TEXT 0123456789\nKEY up") == 0, "the text did not start");
    usleep(50 * 1000);
    bt_script_cancel("2");
    CHECK(wait_done(2000), "the text does not end");
    clock_gettime(CLOCK_MONOTONIC, &t1);
    long took = (t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_nsec - t0.tv_nsec) / 1000000;
    CHECK(took >= 290, "the host was free %ld ms after a text of 10 characters started", took);
    CHECK(strcmp(s_out, HOST " TEXT 0123456789\n") == 0, "a cancelled text sent:\n%s", s_out);

    /* five hosts: the fifth script is refused */
    static const char *const hosts[] = { "a", "b", "c", "d", "e" };
    for (int i = 0; i < 5; i++)
        CHECK(bt_script_start("9", hosts[i], "WAIT 10000") == (i < 4 ? 0 : HW_ERR_BT_SCRIPT_BUSY), "script %d of five", i + 1);
    bt_script_cancel(NULL);
    CHECK(wait_done(1000), "cancel does not end four scripts");

    /* answers: the request id goes with the address; a key waits for its host */
    s_req = 100;
    s_pending = 3;
    s_out[0] = '\0';
    CHECK(bt_script_start("2", HOST, "KEY a\nTEXT b") == 0, "the answered script did not start");
    usleep(150 * 1000);
    CHECK(strcmp(s_out, HOST " req=101 KEY a\n") == 0, "the next step did not wait for the answer:\n%s", s_out);
    CHECK(wait_done(2000), "the answered script does not end");
    CHECK(strcmp(s_out, HOST " req=101 KEY a\n" HOST " req=102 TEXT b\n") == 0, "answered steps:\n%s", s_out);
    CHECK(s_released == 2, "%d requests released, expected 2", s_released);

    /* a step refused, or lost with hub_btstack: nothing after it goes out */
    s_out[0] = '\0';
    s_nack_at = 104;
    CHECK(bt_script_start("2", HOST, "KEY a\nTEXT b\nKEY c") == 0, "the refused script did not start");
    CHECK(wait_done(2000), "the refused script does not end");
    CHECK(strcmp(s_out, HOST " req=103 KEY a\n" HOST " req=104 TEXT b\n") == 0, "after a refused step:\n%s", s_out);
    s_out[0] = '\0';
    s_nack_at = 0;
    s_answer = BT_ACK_GONE;
    CHECK(bt_script_start("2", HOST, "KEY a\nKEY c") == 0, "the lost script did not start");
    CHECK(wait_done(2000), "the lost script does not end");
    CHECK(strcmp(s_out, HOST " req=105 KEY a\n") == 0, "after hub_btstack left:\n%s", s_out);
    s_answer = BT_ACK_ACKED;

    /* hub_btstack keeps another key for the disconnected host and refuses the script's first one at
     * once: it goes out again, once, a while after the host connected */
    s_out[0] = '\0';
    s_nack_at = 106;
    CHECK(bt_script_start("2", HOST, "KEY a\nTEXT b") == 0, "the script behind a kept key did not start");
    usleep(300 * 1000);
    CHECK(strcmp(s_out, HOST " req=106 KEY a\n") == 0 && bt_script_active_count() == 1, "before the host connected:\n%s", s_out);
    s_linked = 1;
    usleep(1500 * 1000);
    CHECK(strcmp(s_out, HOST " req=106 KEY a\n") == 0, "sent before the kept key went out:\n%s", s_out);
    CHECK(wait_done(3000), "the script behind a kept key does not end");
    CHECK(strcmp(s_out, HOST " req=106 KEY a\n" HOST " req=107 KEY a\n" HOST " req=108 TEXT b\n") == 0, "after the host connected:\n%s", s_out);
    s_linked = 0;
    s_out[0] = '\0';
    s_nack_at = 109;
    CHECK(bt_script_start("2", HOST, "KEY a") == 0, "the script of a host that stays off did not start");
    usleep(50 * 1000);
    bt_script_cancel(NULL);
    CHECK(wait_done(1000) && strcmp(s_out, HOST " req=109 KEY a\n") == 0, "a cancel does not end the wait for the link:\n%s", s_out);

    /* the host never connects: the wait ends by itself and the host is free for the next script */
    s_out[0] = '\0';
    s_nack_at = 110;
    CHECK(bt_script_start("2", HOST, "KEY a\nKEY b") == 0, "the script of a host that never connects did not start");
    usleep(1000 * 1000);
    CHECK(bt_script_active_count() == 1, "the script did not wait for its host");
    CHECK(wait_done(4000), "the wait for a host that never connects does not end");
    CHECK(strcmp(s_out, HOST " req=110 KEY a\n") == 0, "to a host that never connected:\n%s", s_out);
    bt_script_cancel(NULL);
    wait_done(1000);

    /* a cancel in the pause after the host connected: the key does not go out again */
    s_linked = 1;
    s_out[0] = '\0';
    s_nack_at = (int)s_req + 1;
    CHECK(bt_script_start("2", HOST, "KEY a") == 0, "the script to cancel in the pause did not start");
    usleep(500 * 1000);
    CHECK(bt_script_active_count() == 1, "no pause after the host connected");
    bt_script_cancel(NULL);
    CHECK(wait_done(1000), "a cancel does not end the pause after the host connected");
    CHECK(strstr(s_out, "KEY a\n") && !strstr(strstr(s_out, "KEY a\n") + 1, "KEY a\n"), "a key cancelled in the pause:\n%s", s_out);

    /* any other refusal ends the script at once */
    s_out[0] = '\0';
    s_nack_at = (int)s_req + 1;
    s_nack_reason = "queue_full";
    CHECK(bt_script_start("2", HOST, "KEY a\nKEY b") == 0, "the script with a full queue did not start");
    CHECK(wait_done(1000), "a key refused for a full queue is waited for");
    CHECK(strstr(s_out, "KEY a\n") && !strstr(strstr(s_out, "KEY a\n") + 1, "KEY"), "after a full queue:\n%s", s_out);
    s_nack_reason = "no_link";
    s_linked = 0;
    s_nack_at = 0;

    /* a cancel ends the wait for a disconnected host */
    s_pending = 1000;
    CHECK(bt_script_start("2", HOST, "KEY a\nKEY c") == 0, "the waiting key did not start");
    usleep(50 * 1000);
    bt_script_cancel(NULL);
    CHECK(wait_done(1000), "cancel does not end the wait for an answer");
    s_pending = 0;

    s_takes = 0;
    CHECK(bt_script_start("2", HOST, "KEY up\nWAIT 10000") == 0, "the tracked script did not start");
    CHECK(wait_done(1000) && s_cancelled == 1, "a request the pipe did not take was not dropped");
    s_req = 0;
    CHECK(bt_script_start("2", HOST, "KEY up\nWAIT 10000") == 0, "the script did not start");
    CHECK(wait_done(1000), "a script goes on after a step hub_btstack did not take");

    if (s_fail) return 1;
    printf("[+] test_bt_script: steps in order, bad scripts refused, one script a host, cancel, answers of hub_btstack\n");
    return 0;
}
