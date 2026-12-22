/* The battery percentage over a restart of remote_ui (remote_power.c restore_remote_battery()):
 * each run is a process of its own, with the PMIC's files mocked (libmock_hardware.so). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#include "remote_state.h"
#include "remote_power.h"
#include "remote_battery.h"

#define PMIC "/sys/bus/i2c/devices/1-0048/tps6507x-juniper/"

static int g_failures = 0;
#define CHECK(cond, msg) do { if (!(cond)) { g_failures++; printf("  FAIL %s (line %d)\n", msg, __LINE__); } } while (0)

static void put(const char *path, const char *text) {
    FILE *f = fopen(path, "w");
    if (!f) { perror(path); exit(1); }
    fputs(text, f);
    fclose(f);
}

/* One run of remote_ui as main() starts it: its first reading */
static int run(const char *vbat, bool rested) {
    fflush(stdout);
    pid_t pid = fork();
    if (pid == 0) {
        put(PMIC "vbat", vbat);
        g_screen_on = !rested;
        s_last_blank_time_ms = rested ? 1 : 0;
        g_suspended_ms = rested ? 3600000 : 0; /* a run that has been suspended: its boot time is ahead */
        restore_remote_battery();
        read_remote_battery();
        _exit(g_battery_info.percent);
    }
    int st = 0;
    if (pid < 0 || waitpid(pid, &st, 0) != pid || !WIFEXITED(st)) return -1;
    return WEXITSTATUS(st);
}

int main(void) {
    /* a file of its own, not the real path in /tmp: another run on this machine may use that one */
    const char *dir = getenv("HARMONY_MOCK_DIR");
    char state[256];
    if (!dir || snprintf(state, sizeof(state), "%s/battery_state", dir) >= (int)sizeof(state)) {
        printf("[-] HARMONY_MOCK_DIR is not set, or too long\n");
        return 1;
    }
    g_batt_state_file = state;
    remove(state);
    put(PMIC "powersource", "battery\n");
    put(PMIC "charger", "0\n");
    CHECK(run("3.840\n", false) == 72, "the first run after a boot takes its first reading");
    CHECK(run("3.950\n", true) == 100, "rested: 100 %");
    CHECK(run("3.840\n", false) == 100, "restarted under load: still 100 %");
    CHECK(run("3.840\n", true) == 72, "a rested reading sets it");
    remove(state);
    CHECK(run("3.871\n", false) == 81, "a reboot (/tmp empty): the first reading again");
    remove(state);
    if (g_failures) { printf("[-] %d battery restart checks failed\n", g_failures); return 1; }
    printf("[+] All battery restart checks passed\n");
    return 0;
}
