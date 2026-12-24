/* U-Boot-NG, the Hub's USB recovery bootloader (build/build_uboot_ng.sh), installed from Linux
 * over the stock layout (hub_util ubootng-install). The stock U-Boot in the first 64 KB is never
 * written. Flash offsets:
 *
 *   stock layout       U-Boot-NG layout
 *   0x010000 kernel    0x010000 u-boot-ng (320 KB)  0x060000 u-boot-env (64 KB)
 *   0x100000 kernel2   0x070000 kernel (1.875 MB)
 *   0x1f0000 root      0x250000 root (3.625 MB)
 *   0x5f0000 data, state, mfg: the same
 *
 * The stock system under U-Boot-NG (hub_util restore keeps U-Boot-NG): the stock kernel at
 * 0x70000, the stock root at 0x1f0000, where the stock kernel's fixed partitions have it.
 *
 * The device I/O goes through flash_ops, so the writes run on plain files in tests. */
#ifndef UBOOTNG_H
#define UBOOTNG_H

#include <stddef.h>
#include <stdint.h>

#include "flash_image.h"

#define UBOOTNG_OFFSET      0x010000u   /* = the stock "kernel" partition */
#define UBOOTNG_SLOT        0x050000u
#define UBOOTNG_AREA        0x060000u   /* U-Boot-NG + its env block (left erased) */
#define UBOOTNG_KERNEL_OFF  0x070000u
#define UBOOTNG_ROOT_SIZE   0x3a0000u
#define UBOOTNG_LOADADDR    0x80100000u
/* during the install the kernel goes between U-Boot-NG and the stock root, which is mounted */
#define UBOOTNG_KERNEL_MAX  (0x1f0000u - UBOOTNG_KERNEL_OFF)
/* ubootng_write: tries of each step before it gives up */
#define UBOOTNG_TRIES       3

/* 0 when img is a U-Boot-NG image: a valid uImage named "U-Boot-NG", loaded at 0x80100000,
 * that fits its 320 KB */
int ubootng_image_check(const uint8_t *img, size_t len, char *err, size_t errlen);

/* A kernel that knows the U-Boot-NG layout (CONFIG_MTD_CMDLINE_PARTS: it takes U-Boot-NG's
 * mtdparts=) ends its uImage name with UBOOTNG_KERNEL_MARK (build/build_kernel6.sh). An older one
 * ignores mtdparts= and runs on the stock partitions: its next update writes over U-Boot-NG.
 * 1 when the uImage header hdr (at least 64 bytes) is marked. */
#define UBOOTNG_KERNEL_MARK " mtdparts"
int ubootng_kernel_marked(const uint8_t *hdr);

/* The tag of the kernel a staged root file system goes with (/cache/kernel6/rootfs.sqfs.kernel,
 * build/kernel6/init.c kernel_tag_matches): the data CRC of its uImage header (bytes 24-27) as 8
 * lower-case hex digits and a newline, as update.sh and tools/install_kernel6.py write it. ""
 * when hdr (len bytes) is no uImage header. */
void ubootng_kernel_tag(const uint8_t *hdr, size_t len, char out[10]);

/* bytes of the uImage at the start of buf (header + data), 0 when it is none */
uint32_t ubootng_uimage_len(const uint8_t *buf, size_t len);

/* flash_write_image starting off bytes into parts[0] (a multiple of its erase size): the image
 * is laid over the rest of parts[0], then the following partitions. Same result codes. */
int ubootng_write_at(const struct flash_part *parts, int nparts, uint32_t off, const struct flash_ops *ops,
                     const uint8_t *img, size_t len, int *written, char *err, size_t errlen);

/* Writes U-Boot-NG and then the kernel over the stock kernel + kernel2 partitions (which follow
 * each other at 0x10000): U-Boot-NG and its erased env block first, so that from then on the stock
 * U-Boot starts U-Boot-NG, and a kernel write cut short leaves a Hub that starts fastboot (USB
 * recovery) rather than one that needs the serial console; then the kernel at 0x70000. Each
 * write puts its first block (the uImage header) last. A failed step is tried again, up to
 * UBOOTNG_TRIES times: once U-Boot-NG is being written, the kernel exists only in kimg.
 * Returns 0; -2 nothing was erased or written; -1 U-Boot-NG may be incomplete (the stock U-Boot
 * finds no bootable image: serial recovery); -3 U-Boot-NG is written, the kernel may be
 * incomplete (fastboot recovery). *written counts the blocks rewritten. */
int ubootng_write(const struct flash_part *kernel, const struct flash_part *kernel2,
                  const struct flash_ops *ops, const uint8_t *ubootng, size_t ulen,
                  const uint8_t *kimg, size_t klen, int *written, char *err, size_t errlen);

#endif
