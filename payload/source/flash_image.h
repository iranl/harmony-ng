/* Write a U-Boot kernel image (uImage) across one or more flash partitions, checked block by
 * block. The device I/O goes through callbacks so the logic runs on plain files in tests. */
#ifndef FLASH_IMAGE_H
#define FLASH_IMAGE_H

#include <stddef.h>
#include <stdint.h>

struct flash_part {
    int fd;
    uint32_t size;       /* bytes */
    uint32_t erasesize;  /* bytes, the write unit */
};

struct flash_ops {
    int (*erase)(int fd, uint32_t off, uint32_t len);   /* 0 on success */
    long (*pread)(int fd, void *buf, uint32_t len, uint32_t off);
    long (*pwrite)(int fd, const void *buf, uint32_t len, uint32_t off);
};

/* erase, pread and pwrite on an open /dev/mtdN (hub_util flash-image and restore, init.c) */
extern const struct flash_ops flash_mtd_ops;

uint32_t flash_crc32(uint32_t crc, const uint8_t *p, size_t len);

/* 0 when img is a complete uImage with valid header and data CRCs and len covers it. */
int uimage_check(const uint8_t *img, size_t len, char *err, size_t errlen);

#define SQUASHFS_XZ   4   /* the Linux 6.18 root file system (build/build_rootfs6.sh) */
#define SQUASHFS_LZMA 2   /* the stock root */

/* 0 when img is a squashfs 4 image with compression comp whose used size len covers. */
int squashfs_check(const uint8_t *img, size_t len, int comp, char *err, size_t errlen);

/* Writes img over the partitions, which must follow each other on the flash in the given
 * order. Every erase block is read first and skipped when it already holds the data; others
 * are erased, written and read back. The first block (uImage header, squashfs superblock) is
 * erased first when it changes and written last, so a write cut short leaves no header and no
 * magic rather than the old one over partly new blocks.
 * Returns 0; -1 with err set when the flash may have changed (an erase or a write was
 * started); -2 with err set when it failed before any erase or write, so the partitions are as
 * they were. *written counts the blocks that were rewritten. */
int flash_write_image(const struct flash_part *parts, int nparts, const struct flash_ops *ops,
                      const uint8_t *img, size_t len, int *written, char *err, size_t errlen);

/* hub_util flash-image's exit code for a flash_write_image() result: 0 written, 3 nothing erased
 * or written (-2), 1 the flash may have changed (-1). */
int flash_exit_code(int rc);

#endif
