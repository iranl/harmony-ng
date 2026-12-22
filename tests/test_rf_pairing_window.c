/* The Hub's pairing window (docs/API.md 7.2) on the real hub_rf sources: main renamed, the CC2544
 * a socket pair, the routes on a test port, sleep() on a clock the test moves.
 * - POST /api/rf/pair opens the radio's lock for 30 s, once; the window closes by itself after
 *   30 s and drops the chosen slot; the timer of a stopped window does not close the next one
 * - a window whose timer cannot start is closed at once
 * - 409 with nothing sent to the radio: a slot that holds a remote, pair and unpair during an
 *   RF update
 * - the Hub's button opens the window for the lowest free slot, and closes it */
#undef main
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
#include "rf_api.h"
#include "rf_ota.h"
#include "rf_pairing.h"
#include "rf_spi.h"
#include "rf_state.h"
#include "wait_until.h"

static int s_failures;
#define CHECK(cond, ...) do { if (!(cond)) { printf("  [FAIL] " __VA_ARGS__); printf("\n"); s_failures++; } } while (0)

static atomic_int s_clock;    /* seconds */
static atomic_int s_sleepers; /* threads inside sleep() */

/* Counted from the thread's own last wake-up, so a thread that runs late loses no second */
unsigned int __wrap_sleep(unsigned int seconds) {
    static _Thread_local int t_until = -1;
    t_until = (t_until < 0 ? s_clock : t_until) + (int)seconds;
    s_sleepers++;
    while (s_clock < t_until) usleep(500);
    s_sleepers--;
    return 0;
}

static atomic_int s_no_threads;
int __real_pthread_create(pthread_t *th, const pthread_attr_t *attr, void *(*fn)(void *), void *arg);
int __wrap_pthread_create(pthread_t *th, const pthread_attr_t *attr, void *(*fn)(void *), void *arg) {
    return s_no_threads ? EAGAIN : __real_pthread_create(th, attr, fn, arg);
}

static void seconds_pass(int n) {
    while (n-- > 0) {
        s_clock++;
        usleep(5000);
    }
}

static int s_radio = -1;
static const uint8_t OPEN_LOCK[7] = {0x10, 0xFF, 0x80, 0xB2, 0x01, 0x00, 30};
static const uint8_t CLOSE_LOCK[7] = {0x10, 0xFF, 0x80, 0xB2, 0x02, 0x00, 0x00};

typedef struct { int open, close, all; } sent_t;

/* What hub_rf wrote to the radio since the last call */
static sent_t radio_got(void) {
    sent_t s = {0};
    uint8_t b[64];
    ssize_t n;
    while ((n = recv(s_radio, b, sizeof(b), MSG_DONTWAIT)) > 0) {
        s.all++;
        if (n == 7 && memcmp(b, OPEN_LOCK, 7) == 0) s.open++;
        if (n == 7 && memcmp(b, CLOSE_LOCK, 7) == 0) s.close++;
    }
    return s;
}

/* One radio packet, handled before this returns: rx_worker reads the byte after it only then */
static void radio_says(const uint8_t *pkt, size_t len) {
    int pending = 1;
    if (write(s_radio, pkt, len) != (ssize_t)len || write(s_radio, "", 1) != 1) CHECK(0, "radio write");
    WAIT_UNTIL(ioctl(g_rf_fd, FIONREAD, &pending) == 0 && pending == 0, 20000);
    CHECK(pending == 0, "hub_rf did not read a radio packet");
}

static int post(const char *path) {
    struct sockaddr_in sin = { .sin_family = AF_INET, .sin_port = htons(RF_API_PORT) };
    sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int s = -1;
    for (int i = 0; i < 100; i++) {
        s = socket(AF_INET, SOCK_STREAM, 0);
        if (connect(s, (struct sockaddr *)&sin, sizeof(sin)) == 0) break;
        close(s);
        s = -1;
        usleep(50000);
    }
    if (s < 0) return -1;
    char buf[2048];
    int len = snprintf(buf, sizeof(buf), "POST %s HTTP/1.1\r\nHost: x\r\n\r\n", path);
    ssize_t n = 0, r;
    if (write(s, buf, (size_t)len) == len)
        while (n < (ssize_t)sizeof(buf) - 1 && (r = read(s, buf + n, sizeof(buf) - 1 - (size_t)n)) > 0) n += r;
    close(s);
    buf[n] = '\0';
    return n > 12 ? atoi(buf + 9) : -1;
}

static void press_button(int fd) {
    struct input_event ev = { .type = EV_KEY, .code = KEY_WPS_BUTTON, .value = 1 };
    if (write(fd, &ev, sizeof(ev)) != sizeof(ev)) CHECK(0, "button write");
}

int main(void) {
    int sv[2];
    char map[64], button[64];
    snprintf(map, sizeof(map), "/tmp/test_rf_pairing_map_%d.txt", (int)getpid());
    snprintf(button, sizeof(button), "/tmp/test_rf_pairing_button_%d", (int)getpid());
    if (socketpair(AF_UNIX, SOCK_SEQPACKET, 0, sv) != 0 || mkfifo(button, 0600) != 0) return 1;
    g_rf_fd = sv[0];
    s_radio = sv[1];
    g_rf_slot_map_path = map;
    rf_slot_map_load();
    pthread_t rx, api, btn;
    pthread_create(&rx, NULL, rx_worker, NULL);
    pthread_create(&api, NULL, api_server_worker, NULL);

    printf("[-] RF pairing window\n");
    CHECK(post("/api/rf/pair?slot=2") == 200 && g_pairing_mode, "pair opens the window");
    sent_t s = radio_got();
    CHECK(s.open == 1, "the radio's lock opened for 30 s once (%d)", s.open);
    CHECK(post("/api/rf/pair?slot=3") == 200, "a second request while the window is open");
    s = radio_got();
    CHECK(s.all == 0, "the second request sent the radio %d frames", s.all);
    WAIT_UNTIL(s_sleepers == 1, 5000);
    seconds_pass(29);
    CHECK(g_pairing_mode && radio_got().close == 0, "the window closed before 30 s");
    seconds_pass(1);
    WAIT_UNTIL(!g_pairing_mode, 5000);
    CHECK(!g_pairing_mode, "the window is still open after 30 s");
    WAIT_UNTIL(s_sleepers == 1, 5000); /* the failure light, shown for 5 s */
    CHECK(radio_got().close == 1, "the timeout did not close the radio's lock");
    seconds_pass(5);

    /* The slot chosen for the window that ran out places no remote: pipe 5 stays slot 5 */
    static const uint8_t lock_closed[7] = {0x10, 0xFF, 0x4A};
    static const uint8_t on_pipe5[20] = {0x11, 0xFF, 0x83, 0xB5, 0x24, 0x00, 0x00, 0x40, 0x5A};
    radio_says(lock_closed, sizeof(lock_closed));
    radio_says(on_pipe5, sizeof(on_pipe5));
    CHECK(rf_slot_to_pipe(3) == 3 && rf_slot_to_pipe(5) == 5, "a timed out choice moved pipe 5 to slot 3");

    /* Window A stopped after 10 s, window B opened: A's timer must not end B */
    CHECK(post("/api/rf/pair?slot=2") == 200, "window A");
    WAIT_UNTIL(s_sleepers == 1, 5000);
    seconds_pass(10);
    CHECK(post("/api/rf/stop-pair") == 200 && !g_pairing_mode, "stop-pair closes the window");
    CHECK(radio_got().close == 1, "stop-pair did not close the radio's lock");
    CHECK(post("/api/rf/pair?slot=2") == 200, "window B");
    WAIT_UNTIL(s_sleepers == 2, 5000);
    seconds_pass(25);
    CHECK(g_pairing_mode && radio_got().close == 0, "the timer of window A closed window B");
    seconds_pass(5);
    WAIT_UNTIL(!g_pairing_mode, 5000);
    CHECK(!g_pairing_mode, "window B is still open after its 30 s");
    seconds_pass(5);
    radio_got();

    s_no_threads = 1;
    post("/api/rf/pair?slot=2");
    s_no_threads = 0;
    s = radio_got();
    CHECK(!g_pairing_mode && s.open == 1 && s.close == 1, "a window without its timer stayed open");

    g_paired_remotes[0].active = true;
    CHECK(post("/api/rf/pair?slot=1") == 409 && !g_pairing_mode, "pair into a slot that holds a remote");
    g_rf_ota.in_progress = true;
    CHECK(post("/api/rf/pair?slot=2") == 409 && !g_pairing_mode, "pair during an RF update");
    CHECK(post("/api/rf/unpair?slot=1") == 409 && g_paired_remotes[0].active, "unpair during an RF update");
    CHECK(post("/api/rf/unpair") == 409 && g_paired_remotes[0].active, "unpair of every remote during an RF update");
    g_rf_ota.in_progress = false;
    s = radio_got();
    CHECK(s.all == 0, "the refused requests sent the radio %d frames", s.all);

    /* The button: slot 1 is taken, so the remote the radio puts on pipe 5 goes to slot 2 */
    setenv("RF_PAIR_BUTTON_DEV", button, 1);
    int fd = open(button, O_RDWR);
    pthread_create(&btn, NULL, hub_button_worker, NULL);
    press_button(fd);
    WAIT_UNTIL(g_pairing_mode, 5000);
    CHECK(g_pairing_mode && radio_got().open == 1, "the button did not open the window");
    press_button(fd);
    WAIT_UNTIL(!g_pairing_mode, 5000);
    CHECK(!g_pairing_mode && radio_got().close == 1, "the button did not close the window");
    press_button(fd);
    WAIT_UNTIL(g_pairing_mode, 5000);
    radio_says(lock_closed, sizeof(lock_closed));
    static const uint8_t on_pipe6[20] = {0x11, 0xFF, 0x83, 0xB5, 0x25, 0x00, 0x00, 0x40, 0x5A};
    radio_says(on_pipe6, sizeof(on_pipe6));
    CHECK(rf_slot_to_pipe(2) == 6, "the button's remote is not in the lowest free slot (pipe of 2: %d)", rf_slot_to_pipe(2));

    unlink(map);
    unlink(button);
    if (s_failures) {
        printf("[-] test_rf_pairing_window: %d failure(s)\n", s_failures);
        return 1;
    }
    printf("[+] test_rf_pairing_window: all checks passed\n");
    return 0; /* ends the workers, which wait on the radio, the port and the button */
}
