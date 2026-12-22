/*
 * While a stalled receive session is being closed in the background, an IR send must not touch
 * /dev/i2s (the driver may hang in that close): ir_i2s_blast_words() returns -EBUSY at once.
 * Runs with the mock library: <mock>/i2s_rx gives the receiver data, <mock>/i2s_rx_stall
 * stalls its reads and its close.
 */
#include "ir_i2s.h"

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <unistd.h>

static int g_fail = 0;

static void check(const char *name, int ok, const char *detail) {
    printf("%s %s (%s)\n", ok ? "PASS" : "FAIL", name, detail);
    if (!ok) g_fail++;
}

static long now_ms(void) {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (long)tv.tv_sec * 1000L + tv.tv_usec / 1000;
}

static void write_file(const char *path, const void *data, size_t len) {
    FILE *f = fopen(path, "wb");
    if (!f) { perror(path); exit(1); }
    if (len) fwrite(data, 1, len, f);
    fclose(f);
}

int main(void) {
    const char *md = getenv("HARMONY_MOCK_DIR");
    if (!md || !md[0]) {
        fprintf(stderr, "HARMONY_MOCK_DIR not set\n");
        return 1;
    }
    char rx[512], stall[512], detail[128];
    snprintf(rx, sizeof(rx), "%s/i2s_rx", md);
    snprintf(stall, sizeof(stall), "%s/i2s_rx_stall", md);
    static uint8_t lit[4096];
    memset(lit, 0xff, sizeof(lit));
    write_file(rx, lit, sizeof(lit));
    write_file(stall, NULL, 0);

    const uint16_t words[] = {0x8000 | 560, 560, 0x8000 | 560, 1690};
    char raw[2048];
    long t0 = now_ms();
    int rc = ir_i2s_capture(raw, sizeof(raw), 8);
    snprintf(detail, sizeof(detail), "rc %d after %ld ms", rc, now_ms() - t0);
    check("a stalled receiver ends the capture with an error", rc < 0, detail);

    t0 = now_ms();
    rc = ir_i2s_blast_words(38000, 33, words, 4, 7);
    long took = now_ms() - t0;
    snprintf(detail, sizeof(detail), "rc %d after %ld ms", rc, took);
    check("a send while the stalled close is pending: -EBUSY at once", rc == -EBUSY && took < 500, detail);

    unlink(stall);
    usleep(600 * 1000); /* the closer thread returns once the stall ends */
    rc = ir_i2s_blast_words(38000, 33, words, 4, 7);
    snprintf(detail, sizeof(detail), "rc %d", rc);
    /* the devbox has no /dev/i2s for sending, so the send fails further on, but not with EBUSY */
    check("a send after the close returned gets past the guard", rc != -EBUSY, detail);

    char eintr_path[512], tx_ms_path[512], drain_err_path[512];
    snprintf(eintr_path, sizeof(eintr_path), "%s/i2s_tx_eintr", md);
    snprintf(tx_ms_path, sizeof(tx_ms_path), "%s/i2s_tx_ms", md);
    snprintf(drain_err_path, sizeof(drain_err_path), "%s/i2s_tx_drain_err", md);

    write_file(tx_ms_path, "150\n", 4);
    write_file(eintr_path, NULL, 0);
    t0 = now_ms();
    rc = ir_i2s_blast_words(38000, 33, words, 4, 7);
    took = now_ms() - t0;
    unlink(tx_ms_path);
    snprintf(detail, sizeof(detail), "rc %d after %ld ms, trigger left %d", rc, took, access(eintr_path, F_OK) == 0);
    check("I2S_DRAIN retries on EINTR and completes after tx_ms wait", rc == 0 && took >= 140 && access(eintr_path, F_OK) != 0, detail);
    unlink(eintr_path);

    char err_buf[32];
    snprintf(err_buf, sizeof(err_buf), "%d\n", ETIMEDOUT);
    write_file(drain_err_path, err_buf, strlen(err_buf));
    rc = ir_i2s_blast_words(38000, 33, words, 4, 7);
    snprintf(detail, sizeof(detail), "rc %d (want %d)", rc, -ETIMEDOUT);
    check("I2S_DRAIN propagates non-EINTR error", rc == -ETIMEDOUT, detail);
    unlink(drain_err_path);

    snprintf(err_buf, sizeof(err_buf), "%d 1\n", ETIMEDOUT);
    write_file(drain_err_path, err_buf, strlen(err_buf));
    int rc1 = ir_i2s_blast_words(38000, 33, words, 4, 7);
    int rc2 = ir_i2s_blast_words(38000, 33, words, 4, 7);
    snprintf(detail, sizeof(detail), "rc1 %d (want 0), rc2 %d (want %d)", rc1, rc2, -ETIMEDOUT);
    check("i2s_tx_drain_err skips N drains before failing", rc1 == 0 && rc2 == -ETIMEDOUT && access(drain_err_path, F_OK) != 0, detail);
    unlink(drain_err_path);

    unlink(rx);
    printf("%s\n", g_fail ? "IR send during a stalled close: FAILED" : "IR send during a stalled close: all passed");
    return g_fail ? 1 : 0;
}
