/* Home Assistant commands in the daemon (API.md 12.4): the hooks ha_command.c works through, on
 * the bridge (ha_bridge.c) and the WebSocket server. Kept apart from ha_command.c so that one is
 * tested with its own hooks (tests/test_ha_command.c). */
#include "ha_command.h"
#include "ha_bridge.h"
#include "ws_server.h"
#include "hw_action.h"

#include <fcntl.h>
#include <sys/ioctl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static int hac_bridge(int *fd, unsigned int *gen) {
    return ha_bridge_current(fd, gen);
}

static int hac_send(int fd, unsigned int gen, const char *text) {
    return ws_send_text_gen(fd, gen, text);
}

/* called by ha_command_tick on the main loop, as every other close of a WebSocket client */
static void hac_close(int fd, unsigned int gen) {
    ws_close_client(fd, gen, 1011);
}

static long hac_wall(void) {
    return (long)time(NULL);
}

static void hac_random(uint8_t *buf, size_t n) {
    int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    if (fd < 0) return;
    size_t got = 0;
    while (got < n) {
        ssize_t r = read(fd, buf + got, n - got);
        if (r <= 0) break;
        got += (size_t)r;
    }
    close(fd);
}

/* unread bytes on the bridge's socket: the main loop reads one frame per pass, so after a busy
 * stretch results can wait there; the 2 s are not over while they do (ha_command.h) */
static int hac_pending(int fd) {
    int n = 0;
    if (ioctl(fd, FIONREAD, &n) != 0) return 0;
    return n;
}

/* The Hub's dry run simulates every device command (hardware, plugins, HTTP devices): a Home
 * Assistant command too. The test build sends it, so its tests see the frames a bridge gets. */
static int hac_simulate(void) {
#ifdef TEST_HARNESS
    return 0;
#else
    return g_dry_run;
#endif
}

void ha_command_daemon_init(void) {
    ha_command_hooks_t h;
    memset(&h, 0, sizeof(h));
    h.bridge = hac_bridge;
    h.send = hac_send;
    h.close = hac_close;
    h.wall = hac_wall;
    h.random = hac_random;
    h.simulate = hac_simulate;
    h.pending = hac_pending;
    /* h.result: the device_command event (roadmap 3.7) hooks in here */
    ha_command_set_hooks(&h);
#ifdef TEST_HARNESS
    const char *t = getenv("HARMONY_TEST_HA_TIMEOUT_MS");
    if (t && atoi(t) > 0) ha_command_set_timeout_ms((uint32_t)atoi(t));
#endif
    ha_bridge_set_change_listener(ha_command_bridge_changed);
}
