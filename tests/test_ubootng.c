/* ubootng.c on two files standing in for the stock kernel and kernel2 partitions (0xf0000 bytes
 * each, 64 KB erase blocks): the U-Boot-NG image check, what ubootng_write leaves where, that
 * U-Boot-NG is complete before the kernel write starts, and its result codes. */
#include "ubootng.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int failed;

#define CHECK(cond, name)                                         \
    do {                                                          \
        if (cond) {                                               \
            printf("  PASS %s\n", name);                          \
        } else {                                                  \
            printf("  FAIL %s (line %d)\n", name, __LINE__);      \
            failed++;                                             \
        }                                                         \
    } while (0)

#define BS   0x10000u
#define PART 0xf0000u

static int kfd, k2fd;
static int nops, fail_erase_at = -1, fail_once;   /* fail_once: the failing erase works when tried again */
static int reads_fail_after_erase, reads_fail;   /* every read fails once the failing erase has failed */
static uint32_t last_ng_op, first_kernel_op;   /* op numbers: U-Boot-NG area / kernel area */

/* the flash offset of (fd, off): kernel at 0x10000, kernel2 at 0x100000 */
static uint32_t flash_off(int fd, uint32_t off) {
    return (fd == kfd ? 0x10000u : 0x100000u) + off;
}

static void note(int fd, uint32_t off) {
    uint32_t a = flash_off(fd, off);
    nops++;
    if (a < UBOOTNG_KERNEL_OFF) last_ng_op = nops;
    else if (!first_kernel_op) first_kernel_op = nops;
}

static int f_erase(int fd, uint32_t off, uint32_t len) {
    if (nops == fail_erase_at) {
        if (fail_once) fail_erase_at = -1;
        if (reads_fail_after_erase) reads_fail = 1;
        return -1;
    }
    note(fd, off);
    uint8_t *ff = malloc(len);
    memset(ff, 0xFF, len);
    int rc = pwrite(fd, ff, len, off) == (ssize_t)len ? 0 : -1;
    free(ff);
    return rc;
}

static long f_pread(int fd, void *buf, uint32_t len, uint32_t off) {
    if (reads_fail) return -1;
    return pread(fd, buf, len, off);
}

static long f_pwrite(int fd, const void *buf, uint32_t len, uint32_t off) {
    note(fd, off);
    return pwrite(fd, buf, len, off);
}

static const struct flash_ops ops = { f_erase, f_pread, f_pwrite };

static void put32(uint8_t *p, uint32_t v) {
    p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v;
}

/* a uImage of n data bytes (pattern seed), named name, loaded at load */
static uint8_t *uimage(size_t n, int seed, const char *name, uint32_t load, size_t *len) {
    uint8_t *img = calloc(1, 64 + n);
    for (size_t i = 0; i < n; i++) img[64 + i] = (uint8_t)(i * 7 + seed);
    put32(img, 0x27051956u);
    put32(img + 12, (uint32_t)n);
    put32(img + 16, load);
    put32(img + 20, load);
    put32(img + 24, flash_crc32(0, img + 64, n));
    img[28] = 5; img[29] = 5; img[30] = 2; img[31] = 3;   /* linux, mips, kernel, lzma */
    strncpy((char *)img + 32, name, 32);
    put32(img + 4, flash_crc32(0, img, 64));
    *len = 64 + n;
    return img;
}

static void reset_parts(uint8_t fill) {
    uint8_t *b = malloc(PART);
    memset(b, fill, PART);
    if (pwrite(kfd, b, PART, 0) != PART || pwrite(k2fd, b, PART, 0) != PART) exit(2);
    free(b);
    nops = 0;
    last_ng_op = first_kernel_op = 0;
    fail_erase_at = -1;
    fail_once = 0;
    reads_fail_after_erase = reads_fail = 0;
}

/* bytes at flash offset a (kernel + kernel2 files) */
static void flash_read(uint32_t a, uint8_t *buf, uint32_t len) {
    for (uint32_t i = 0; i < len; i++) {
        uint32_t x = a + i;
        int fd = x < 0x100000u ? kfd : k2fd;
        if (pread(fd, buf + i, 1, x - (x < 0x100000u ? 0x10000u : 0x100000u)) != 1) exit(2);
    }
}

int main(void) {
    char err[160], kpath[] = "/tmp/test_ubootng_kXXXXXX", k2path[] = "/tmp/test_ubootng_k2XXXXXX";
    kfd = mkstemp(kpath);
    k2fd = mkstemp(k2path);
    if (kfd < 0 || k2fd < 0) return 2;
    unlink(kpath);
    unlink(k2path);
    struct flash_part kp = { kfd, PART, BS }, k2p = { k2fd, PART, BS };
    int written;
    size_t ulen, klen, n;

    printf("ubootng_image_check\n");
    uint8_t *ung = uimage(120000, 1, "U-Boot-NG v2026.10 hub", UBOOTNG_LOADADDR, &ulen);
    CHECK(ubootng_image_check(ung, ulen, err, sizeof(err)) == 0, "a U-Boot-NG image passes");
    uint8_t *x = uimage(1000, 1, "Linux-6.18.65-harmony", UBOOTNG_LOADADDR, &n);
    CHECK(ubootng_image_check(x, n, err, sizeof(err)) != 0, "a kernel uImage is refused");
    free(x);
    x = uimage(1000, 1, "U-Boot-NG", 0x80060000u, &n);
    CHECK(ubootng_image_check(x, n, err, sizeof(err)) != 0, "another load address is refused");
    free(x);
    x = uimage(UBOOTNG_SLOT, 1, "U-Boot-NG", UBOOTNG_LOADADDR, &n);
    CHECK(ubootng_image_check(x, n, err, sizeof(err)) != 0, "over 320 KB is refused");
    free(x);
    ung[100] ^= 1;
    CHECK(ubootng_image_check(ung, ulen, err, sizeof(err)) != 0, "a data CRC mismatch is refused");
    ung[100] ^= 1;
    CHECK(ubootng_uimage_len(ung, ulen) == ulen, "uImage length from the header");

    printf("ubootng_kernel_tag\n");
    char tag[10];
    uint8_t *t = uimage(1000, 2, "Linux-6.18.65-harmony", 0x80060000u, &n);
    t[24] = 0x12, t[25] = 0xab, t[26] = 0x00, t[27] = 0x7f;
    ubootng_kernel_tag(t, n, tag);
    CHECK(strcmp(tag, "12ab007f\n") == 0, "the data CRC as update.sh and install_kernel6.py write it");
    ubootng_kernel_tag(t, 63, tag);
    CHECK(tag[0] == '\0', "a short header: no tag");
    t[0] = 0;
    ubootng_kernel_tag(t, n, tag);
    CHECK(tag[0] == '\0', "no uImage: no tag");
    free(t);

    printf("ubootng_write\n");
    uint8_t *kimg = uimage(1474000, 2, "Linux-6.18.65-harmony", 0x80060000u, &klen);
    reset_parts(0x55);
    int rc = ubootng_write(&kp, &k2p, &ops, ung, ulen, kimg, klen, &written, err, sizeof(err));
    CHECK(rc == 0, "written");
    uint8_t *buf = malloc(0x200000);
    flash_read(0x10000, buf, ulen);
    CHECK(memcmp(buf, ung, ulen) == 0, "U-Boot-NG at 0x10000");
    flash_read(0x10000 + ulen, buf, UBOOTNG_AREA - ulen);
    int erased = 1;
    for (size_t i = 0; i < UBOOTNG_AREA - ulen; i++) erased &= buf[i] == 0xFF;
    CHECK(erased, "the rest of its slot and the env block erased");
    flash_read(UBOOTNG_KERNEL_OFF, buf, klen);
    CHECK(memcmp(buf, kimg, klen) == 0, "the kernel at 0x70000, across kernel and kernel2");
    flash_read(UBOOTNG_KERNEL_OFF + klen, buf, 0x1f0000 - UBOOTNG_KERNEL_OFF - klen);
    CHECK(buf[0x1f0000 - UBOOTNG_KERNEL_OFF - klen - 1] == 0x55, "nothing written past the kernel's last block");
    CHECK(last_ng_op > 0 && first_kernel_op > last_ng_op, "U-Boot-NG complete before the kernel write starts");

    reset_parts(0x55);
    size_t big;
    x = uimage(UBOOTNG_KERNEL_MAX, 2, "Linux", 0x80060000u, &big);
    rc = ubootng_write(&kp, &k2p, &ops, ung, ulen, x, big, &written, err, sizeof(err));
    flash_read(0x10000, buf, 16);
    CHECK(rc == -2 && nops == 0 && buf[0] == 0x55, "a kernel that would reach 0x1f0000: -2, nothing written");
    free(x);

    reset_parts(0x55);
    fail_erase_at = 0;
    rc = ubootng_write(&kp, &k2p, &ops, ung, ulen, kimg, klen, &written, err, sizeof(err));
    CHECK(rc == -1, "an erase failing in the U-Boot-NG area: -1");

    reset_parts(0x55);
    ubootng_write(&kp, &k2p, &ops, ung, ulen, kimg, klen, &written, err, sizeof(err));
    int ng_ops = last_ng_op;
    reset_parts(0x55);
    fail_erase_at = ng_ops + 1;
    rc = ubootng_write(&kp, &k2p, &ops, ung, ulen, kimg, klen, &written, err, sizeof(err));
    flash_read(0x10000, buf, ulen);
    CHECK(rc == -3 && memcmp(buf, ung, ulen) == 0, "an erase failing in the kernel area: -3, U-Boot-NG whole");

    /* a step that fails once is tried again in the same run (the kernel exists only in kimg then) */
    reset_parts(0x55);
    fail_erase_at = 0;
    fail_once = 1;
    rc = ubootng_write(&kp, &k2p, &ops, ung, ulen, kimg, klen, &written, err, sizeof(err));
    flash_read(0x10000, buf, ulen);
    int ng_ok = memcmp(buf, ung, ulen) == 0;
    flash_read(UBOOTNG_KERNEL_OFF, buf, klen);
    CHECK(rc == 0 && ng_ok && memcmp(buf, kimg, klen) == 0, "U-Boot-NG erase failing once: tried again, 0, both whole");
    reset_parts(0x55);
    fail_erase_at = ng_ops + 1;
    fail_once = 1;
    rc = ubootng_write(&kp, &k2p, &ops, ung, ulen, kimg, klen, &written, err, sizeof(err));
    flash_read(UBOOTNG_KERNEL_OFF, buf, klen);
    CHECK(rc == 0 && memcmp(buf, kimg, klen) == 0, "kernel erase failing once: tried again, 0, the kernel whole");

    /* a first try that failed after its erase, then a try that fails at its first read: the
     * U-Boot-NG area may be erased, so never "nothing written" (-2) */
    reset_parts(0x55);
    fail_erase_at = 0;
    fail_once = 1;
    reads_fail_after_erase = 1;
    rc = ubootng_write(&kp, &k2p, &ops, ung, ulen, kimg, klen, &written, err, sizeof(err));
    CHECK(rc == -1, "a failed erase, then a failed read on the next try: -1, not -2");
    reads_fail_after_erase = reads_fail = 0;

    printf("ubootng_write_at: the stock images over the U-Boot-NG layout (hub_util restore)\n");
    {
        /* u-boot-ng 0x10000, u-boot-env 0x60000, kernel 0x70000, root 0x250000 */
        static const uint32_t at[4] = { 0x10000, 0x60000, 0x70000, 0x250000 };
        static const uint32_t sz[4] = { 0x50000, 0x10000, 0x1e0000, 0x3a0000 };
        struct flash_part ng[4];
        char path[64];
        fail_erase_at = -1;   /* the case above armed it */
        for (int i = 0; i < 4; i++) {
            snprintf(path, sizeof(path), "/tmp/test_ubootng_ng%dXXXXXX", i);
            ng[i].fd = mkstemp(path);
            unlink(path);
            ng[i].size = sz[i];
            ng[i].erasesize = BS;
            uint8_t *fill = malloc(sz[i]);
            memset(fill, 0x33, sz[i]);
            if (ng[i].fd < 0 || pwrite(ng[i].fd, fill, sz[i], 0) != (ssize_t)sz[i]) return 2;
            free(fill);
        }
        /* as restore does now: U-Boot-NG stays; the stock kernel alone (up to the stock root, so at
         * most 0x180000) to "kernel" at 0x70000, the stock root 0x180000 into "kernel" (0x1f0000) */
        size_t kl = 0x170000, rl = 0x2a0000;
        uint8_t *kern = malloc(kl), *rt = malloc(rl), *got = malloc(0x5e0000);
        for (size_t i = 0; i < kl; i++) kern[i] = (uint8_t)(i * 3 + 1);
        for (size_t i = 0; i < rl; i++) rt[i] = (uint8_t)(i * 5 + 2);
        int ok1 = ubootng_write_at(ng + 2, 1, 0, &ops, kern, kl, &written, err, sizeof(err)) == 0;
        int ok2 = ubootng_write_at(ng + 2, 2, 0x180000, &ops, rt, rl, &written, err, sizeof(err)) == 0;
        CHECK(ok1 && ok2, "both written");
        /* the flash 0x10000-0x5f0000 from the four files */
        for (int i = 0; i < 4; i++)
            if (pread(ng[i].fd, got + (at[i] - 0x10000), sz[i], 0) != (ssize_t)sz[i]) return 2;
        int ng_kept = 1;
        for (size_t i = 0; i < 0x60000; i++) ng_kept &= got[i] == 0x33;
        CHECK(ng_kept, "U-Boot-NG and its env (0x10000-0x70000) untouched");
        CHECK(memcmp(got + 0x60000, kern, kl) == 0, "the stock kernel at 0x70000");
        CHECK(got[0x60000 + kl] == 0x33, "nothing between the kernel and the stock root");
        CHECK(memcmp(got + 0x1e0000, rt, rl) == 0, "the stock root from 0x1f0000");
        CHECK(got[0x1e0000 + rl] == 0x33, "nothing past the root image");
        CHECK(ubootng_write_at(ng + 2, 2, 0x180001, &ops, rt, rl, &written, err, sizeof(err)) == -2,
              "an offset that is not a block start: -2");
        for (int i = 0; i < 4; i++) close(ng[i].fd);
        free(kern);
        free(rt);
        free(got);
    }

    free(buf);
    free(kimg);
    free(ung);
    printf(failed ? "FAILED: %d\n" : "all passed\n", failed);
    return failed ? 1 : 0;
}
