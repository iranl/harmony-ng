/* U-Boot-NG install over the stock layout (ubootng.h, hub_util ubootng-install). */
#include "ubootng.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define UIMAGE_MAGIC 0x27051956u
#define UIMAGE_HDR   64u

static uint32_t be32(const uint8_t *p) {
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

uint32_t ubootng_uimage_len(const uint8_t *buf, size_t len) {
    if (len < UIMAGE_HDR || be32(buf) != UIMAGE_MAGIC) return 0;
    uint32_t size = be32(buf + 12);
    return size > UINT32_MAX - UIMAGE_HDR ? 0 : size + UIMAGE_HDR;
}

int ubootng_image_check(const uint8_t *img, size_t len, char *err, size_t errlen) {
    uint32_t n = ubootng_uimage_len(img, len);
    if (n == 0) {
        snprintf(err, errlen, "not a uImage");
        return -1;
    }
    /* before the length check: the caller reads at most one byte past the slot */
    if (n > UBOOTNG_SLOT) {
        snprintf(err, errlen, "%u bytes, the U-Boot-NG slot holds %u", (unsigned)n, UBOOTNG_SLOT);
        return -1;
    }
    if (n > len) {
        snprintf(err, errlen, "truncated: %u of %u bytes", (unsigned)len, (unsigned)n);
        return -1;
    }
    if (uimage_check(img, n, err, errlen) != 0) return -1;
    /* ih_name at 32, 32 bytes; ih_load at 16 */
    if (strncmp((const char *)img + 32, "U-Boot-NG", 9) != 0) {
        snprintf(err, errlen, "not a U-Boot-NG image (name \"%.32s\")", (const char *)img + 32);
        return -1;
    }
    if (be32(img + 16) != UBOOTNG_LOADADDR) {
        snprintf(err, errlen, "load address 0x%08x, U-Boot-NG runs at 0x%08x", be32(img + 16),
                 UBOOTNG_LOADADDR);
        return -1;
    }
    return 0;
}

/* flash_ops on the first partition shifted by a base offset: the kernel goes 0x60000 into the
 * stock "kernel" partition */
static const struct flash_ops *inner;
static int shifted_fd = -1;
static uint32_t shift;

static uint32_t at(int fd, uint32_t off) {
    return fd == shifted_fd ? off + shift : off;
}

static int s_erase(int fd, uint32_t off, uint32_t len) {
    return inner->erase(fd, at(fd, off), len);
}

static long s_pread(int fd, void *buf, uint32_t len, uint32_t off) {
    return inner->pread(fd, buf, len, at(fd, off));
}

static long s_pwrite(int fd, const void *buf, uint32_t len, uint32_t off) {
    return inner->pwrite(fd, buf, len, at(fd, off));
}

static const struct flash_ops shifted_ops = { s_erase, s_pread, s_pwrite };

int ubootng_write_at(const struct flash_part *parts, int nparts, uint32_t off, const struct flash_ops *ops,
                     const uint8_t *img, size_t len, int *written, char *err, size_t errlen) {
    struct flash_part p[4];
    *written = 0;
    if (nparts < 1 || nparts > 4 || parts[0].erasesize == 0 || off % parts[0].erasesize ||
        off >= parts[0].size) {
        snprintf(err, errlen, "bad start offset 0x%x", (unsigned)off);
        return -2;
    }
    memcpy(p, parts, nparts * sizeof(*p));
    p[0].size -= off;
    /* only the partitions the image reaches */
    uint64_t room = 0;
    int used = 0;
    while (used < nparts && room < len) room += p[used++].size;
    inner = ops;
    shifted_fd = p[0].fd;
    shift = off;
    int rc = flash_write_image(p, used, &shifted_ops, img, len, written, err, errlen);
    shifted_fd = -1;
    return rc;
}

int ubootng_kernel_marked(const uint8_t *hdr) {
    const char *name = (const char *)hdr + 32;
    size_t n = strnlen(name, 32), m = strlen(UBOOTNG_KERNEL_MARK);
    return n >= m && memcmp(name + n - m, UBOOTNG_KERNEL_MARK, m) == 0;
}

void ubootng_kernel_tag(const uint8_t *hdr, size_t len, char out[10]) {
    out[0] = '\0';
    if (len < 64 || hdr[0] != 0x27 || hdr[1] != 0x05 || hdr[2] != 0x19 || hdr[3] != 0x56) return;
    snprintf(out, 10, "%02x%02x%02x%02x\n", hdr[24], hdr[25], hdr[26], hdr[27]);
}

int ubootng_write(const struct flash_part *kernel, const struct flash_part *kernel2,
                  const struct flash_ops *ops, const uint8_t *ubootng, size_t ulen,
                  const uint8_t *kimg, size_t klen, int *written, char *err, size_t errlen) {
    const uint32_t koff = UBOOTNG_KERNEL_OFF - UBOOTNG_OFFSET;   /* 0x60000 into "kernel" */
    int n1 = 0, n2 = 0;

    *written = 0;
    if (kernel->size <= koff || kernel->erasesize == 0 || koff % kernel->erasesize ||
        ulen > UBOOTNG_SLOT || klen > UBOOTNG_KERNEL_MAX ||
        klen > (uint64_t)kernel->size - koff + kernel2->size) {
        snprintf(err, errlen, "the images do not fit the stock kernel partitions");
        return -2;
    }

    /* 1. U-Boot-NG, its env block erased */
    uint8_t *area = malloc(UBOOTNG_AREA);
    if (!area) {
        snprintf(err, errlen, "out of memory");
        return -2;
    }
    memset(area, 0xFF, UBOOTNG_AREA);
    memcpy(area, ubootng, ulen);
    struct flash_part head = *kernel;
    head.size = UBOOTNG_AREA;
    /* each step is tried again in this process: the kernel exists only in kimg from now on (its
     * flash copy is being overwritten), so a later run cannot finish what this one began */
    int rc = -1, cut = 0;
    for (int t = 0; t < UBOOTNG_TRIES && rc == -1; t++) {
        n1 = 0;
        rc = flash_write_image(&head, 1, ops, area, UBOOTNG_AREA, &n1, err, errlen);
        *written += n1;
        if (rc == -1) cut = 1;
    }
    free(area);
    /* -2: nothing written; -1: U-Boot-NG may be incomplete. A try that failed after its erase
     * leaves 0x10000 erased: a later try that fails before writing does not undo that */
    if (rc != 0) return cut ? -1 : rc;

    /* 2. the kernel at 0x70000: the rest of "kernel", then "kernel2" */
    const struct flash_part parts[2] = { *kernel, *kernel2 };
    rc = -1;
    for (int t = 0; t < UBOOTNG_TRIES && rc != 0; t++) {
        n2 = 0;
        rc = ubootng_write_at(parts, 2, koff, ops, kimg, klen, &n2, err, errlen);
        *written += n2;
        if (rc == -2) break;   /* a bad offset: trying again changes nothing */
    }
    return rc == 0 ? 0 : -3;
}
