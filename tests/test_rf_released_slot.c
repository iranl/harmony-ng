/*
 * #935: after an unpair the CC2544 still sends reports for the pipe it took out (a status report
 * and an all-zero 0x20 report). They brought the slot back as an empty "active" remote, which
 * refused pairing into it (409) until hub_rf restarted. Runs the real hub_rf sources (main
 * renamed, /dev/rfspi a socket pair), starting with no pairing window open:
 * - the unpair sequence of the issue's log leaves the slot free; so does a frame from its pipe
 * - the unpair resets the slot's link counters
 * - a pairing window lets the new remote's first frames in again, before the table reply
 * - an active slot whose pipe the table shows empty can be paired into
 */
#undef main /* -Dmain=hub_rf_main renames hub_rf's main, not this one */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <time.h>
#include "rf_state.h"
#include "rf_spi.h"
#include "rf_pairing.h"
#include "rf_proto.h"

static int s_failures;
#define CHECK(cond, ...) do { if (!(cond)) { printf("  [FAIL] " __VA_ARGS__); printf("\n"); s_failures++; } } while (0)

static int s_radio = -1;
static int s_hub = -1;

/* The packet, then a byte rx_worker drops: once nothing is left to read, the packet is handled */
static void radio_says(const uint8_t *pkt, size_t len) {
    static const uint8_t barrier = 0x00;
    if (write(s_radio, pkt, len) != (ssize_t)len || write(s_radio, &barrier, 1) != 1) {
        printf("  [FAIL] radio write\n");
        s_failures++;
        return;
    }
    struct timespec t0, t;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    for (;;) {
        int pending = 0;
        if (ioctl(s_hub, FIONREAD, &pending) == 0 && pending == 0) return;
        clock_gettime(CLOCK_MONOTONIC, &t);
        if (t.tv_sec - t0.tv_sec > 20) {
            printf("  [FAIL] hub_rf did not handle a radio packet within 20 s\n");
            s_failures++;
            return;
        }
        usleep(2000);
    }
}

static void drain_hub_writes(void) {
    uint8_t out[64];
    while (recv(s_radio, out, sizeof(out), MSG_DONTWAIT) > 0) {}
}

int main(void) {
    int sv[2];
    if (socketpair(AF_UNIX, SOCK_SEQPACKET, 0, sv) != 0) return 1;
    g_rf_fd = sv[0];
    s_hub = sv[0];
    s_radio = sv[1];
    char path[64];
    snprintf(path, sizeof(path), "/tmp/test_rf_released_slot_%d.txt", (int)getpid());
    unlink(path);
    g_rf_slot_map_path = path;
    rf_slot_map_load();

    printf("[-] RF released slot: no empty remote after an unpair (#935)\n");
    pthread_t rx;
    pthread_create(&rx, NULL, rx_worker, NULL);

    /* A remote in slot 2: the pipe table shows it */
    uint8_t equad2[20] = {0x11, 0xFF, 0x83, 0xB5, 0x21, 0x00, 0x00, 0x40, 0x5A};
    uint8_t addr2[20] = {0x11, 0xFF, 0x83, 0xB5, 0x31, 0xAA, 0xBB, 0xCC, 0xDD};
    radio_says(equad2, sizeof(equad2));
    radio_says(addr2, sizeof(addr2));
    CHECK(g_paired_remotes[1].active, "slot 2 holds the remote");
    g_remote_link[1].frames_rx = 576;
    g_remote_link[1].key_events = 142;

    /* Unpair, then what the CC2544 sent in the issue's log */
    unpair_device(2);
    drain_hub_writes();
    CHECK(!g_paired_remotes[1].active && rf_slot_is_released(2), "slot 2 free and released after the unpair");
    CHECK(g_remote_link[1].frames_rx == 0 && g_remote_link[1].key_events == 0, "the unpair reset slot 2's link counters");
    uint8_t status2[7] = {0x10, 0x02, 0x40, 0x02, 0x00, 0x00, 0x00};
    uint8_t empty2[32] = {0x20, 0x02, 0x40};
    uint8_t done[7] = {0x10, 0xFF, 0x80, 0xB2, 0x00, 0x00, 0x00};
    uint8_t nak[7] = {0x10, 0xFF, 0x8F, 0x83, 0xB5, 0x03, 0x00};
    radio_says(status2, sizeof(status2));
    radio_says(empty2, sizeof(empty2));
    radio_says(done, sizeof(done));
    radio_says(nak, sizeof(nak));
    CHECK(!g_paired_remotes[1].active, "the CC2544's reports after the unpair brought slot 2 back");

    /* Any other frame for the released pipe outside a pairing window is not a remote either */
    uint8_t data2[30] = {0x12, 0x02, 0x41, RF_MSG_ACK};
    radio_says(data2, sizeof(data2));
    CHECK(!g_paired_remotes[1].active && g_remote_link[1].frames_rx == 0, "a frame for released slot 2 made it active");
    CHECK(rf_slot_pipe_known_empty(2), "the unpair noted pipe 2 empty");

    /* Pairing into slot 2: the new remote's first frame comes before the table reply */
    start_pairing_mode(2);
    drain_hub_writes();
    radio_says(data2, sizeof(data2));
    CHECK(g_paired_remotes[1].active && !rf_slot_is_released(2), "the new remote's first frame in the window did not count");
    uint8_t ok[7] = {0x10, 0xFF, 0x4A, 0x00, 0x00, 0x00, 0x00};
    radio_says(ok, sizeof(ok));
    radio_says(equad2, sizeof(equad2));
    CHECK(g_paired_remotes[1].active && g_paired_remotes[1].equad_id == 0x405A, "slot 2 holds the new remote");
    stop_pairing_mode();
    drain_hub_writes();

    /* The table shows a remote on a released pipe (paired again without hub_rf seeing a window,
     * e.g. right after a restart): the slot holds it again */
    unpair_device(2);
    drain_hub_writes();
    CHECK(rf_slot_is_released(2), "slot 2 released again");
    radio_says(addr2, sizeof(addr2));
    CHECK(g_paired_remotes[1].active && !rf_slot_is_released(2), "a table reply with an address did not take slot 2 back");

    g_running = false;
    if (write(s_radio, status2, sizeof(status2)) != (ssize_t)sizeof(status2)) printf("  [FAIL] radio write\n");
    pthread_join(rx, NULL);
    unlink(path);
    if (s_failures) {
        printf("[-] test_rf_released_slot: %d failure(s)\n", s_failures);
        return 1;
    }
    printf("[+] test_rf_released_slot: a released slot stays free until a remote pairs into it\n");
    return 0;
}
