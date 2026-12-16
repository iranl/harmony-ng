/* Saved Bluetooth scripts (bt_script.c, #680): the steps go to the script's host in order, a script
 * with a bad line sends nothing, one script a host runs at a time, a cancel ends a wait at once. */
#include <pthread.h>
#include <stdio.h>
#include <string.h>

static int take_line(const char *target, const char *line);
#define BT_SCRIPT_SEND(target, line) take_line(target, line)
#include "../payload/source/bt_script.c"

int g_dry_run = 0;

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

    static const char *const bad[] = { "", "# only a comment", "KEY up\nJUMP 3", "KEY", "KEYS up", "WAIT 10001", "WAIT 1s", "WAIT -1" };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        s_out[0] = '\0';
        CHECK(bt_script_start("2", HOST, bad[i]) == -2, "\"%s\" was not refused", bad[i]);
        CHECK(bt_script_active_count() == 0 && !s_out[0], "\"%s\" sent a step", bad[i]);
    }
    char longkey[80] = "KEY ";
    memset(longkey + 4, 'a', 65);
    CHECK(bt_script_start("2", HOST, longkey) == -2, "a key name of 65 characters was not refused");

    CHECK(bt_script_start("2", HOST, "WAIT 10000\nKEY up") == 0, "the waiting script did not start");
    CHECK(bt_script_start("3", "00:11:22:33:44:55", "KEY down") == HW_ERR_QUEUE_FULL, "a second script on the same host was not refused");
    CHECK(bt_script_start("4", "00:11:22:33:44:66", "WAIT 10000") == 0, "a script on another host was refused");
    bt_script_cancel("2");
    usleep(300 * 1000);
    CHECK(bt_script_active_count() == 1, "cancelling one device left %d scripts, expected 1", bt_script_active_count());
    bt_script_cancel(NULL);
    CHECK(wait_done(1000), "cancel does not end a wait");
    CHECK(!s_out[0], "a cancelled script sent:\n%s", s_out);

    s_takes = 0;
    CHECK(bt_script_start("2", HOST, "KEY up\nWAIT 10000") == 0, "the script did not start");
    CHECK(wait_done(1000), "a script goes on after a step hub_btstack did not take");

    if (s_fail) return 1;
    printf("[+] test_bt_script: steps in order, bad scripts refused, one script a host, cancel\n");
    return 0;
}
