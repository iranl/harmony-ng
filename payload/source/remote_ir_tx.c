/* Standalone, opt-in native IR probe for Harmony Touch / Ultimate remotes.
 * Not linked into remote_ui. The Hub's /dev/i2s ABI is not used here.
 * The waveform encoding remains behind --send-raw until validated against
 * the stock HAL. No startup files, RF state, or manufacturing data are touched.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>

#define IR_DEV "/dev/ir"
#define IR_CLOCK_HZ 31250000U
#define IR_IOC_PULSE_BITS 0x40044e20UL
#define IR_IOC_WRITE_START 0x40044e21UL
#define IR_IOC_WRITE_COMPLETE 0x40044e22UL

static void usage(const char *p) {
    fprintf(stderr, "Usage:\n  %s --probe\n  %s --send-raw <carrier_hz> <repeat> <hex-bytes>\n", p, p);
}

static int probe(void) {
    struct stat st;
    if (stat(IR_DEV, &st) != 0) {
        printf("%s: absent (%s)\n", IR_DEV, strerror(errno)); return 2;
    }
    printf("%s: present (mode %o, major %u, minor %u)\n", IR_DEV,
           (unsigned)(st.st_mode & 07777), (unsigned)major(st.st_rdev),
           (unsigned)minor(st.st_rdev));
    puts("Probe complete; device was not opened and no waveform was sent.");
    return 0;
}

static int hexval(int c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int parse_hex(const char *s, uint8_t **out, size_t *len) {
    size_t n = strlen(s), bytes = 0;
    if (!n || (n & 1)) return -1;
    uint8_t *p = (uint8_t *)malloc(n / 2);
    if (!p) return -1;
    for (size_t i = 0; i < n; i += 2) {
        int hi = hexval((unsigned char)s[i]), lo = hexval((unsigned char)s[i + 1]);
        if (hi < 0 || lo < 0) { free(p); return -1; }
        p[bytes++] = (uint8_t)((hi << 4) | lo);
    }
    *out = p; *len = bytes; return 0;
}

static int send_raw(unsigned hz, unsigned repeat, const char *hex) {
    if (hz < 20000 || hz > 100000 || repeat > 20) return 64;
    uint8_t *buf = NULL; size_t len = 0;
    if (parse_hex(hex, &buf, &len) != 0 || !len || len > 65535) return 65;
    int fd = open(IR_DEV, O_WRONLY);
    if (fd < 0) { free(buf); return 66; }
    /* Stock HAL uses integer division and truncates the result. */
    unsigned pulse_bits = IR_CLOCK_HZ / hz;
    int rc = 0;
    if (ioctl(fd, IR_IOC_PULSE_BITS, pulse_bits) < 0) rc = 67;
    else if (ioctl(fd, IR_IOC_WRITE_START, repeat) < 0) rc = 68;
    else if (write(fd, buf, len) != (ssize_t)len) rc = 69;
    else if (ioctl(fd, IR_IOC_WRITE_COMPLETE, 0) < 0) rc = 70;
    close(fd); free(buf); return rc;
}

int main(int argc, char **argv) {
    if (argc == 2 && strcmp(argv[1], "--probe") == 0) return probe();
    if (argc == 5 && strcmp(argv[1], "--send-raw") == 0)
        return send_raw((unsigned)strtoul(argv[2], NULL, 10),
                        (unsigned)strtoul(argv[3], NULL, 10), argv[4]);
    usage(argv[0]); return 64;
}
