/*
 * Harmony Hub Multi-Call Utility (hub_util)
 * Combines small standalone utilities into a single binary to eliminate
 * duplicate C runtime overhead on constrained SPI Flash.
 *
 * Supported subcommands / symlinks:
 *   - hub_sntp / sntp
 *   - hub_usbwifi / usbwifi (USB Wi-Fi setup, usb_wifi.c)
 *   - flash-image (kernel uImage to the kernel partitions, flash_image.c)
 *   - mfg skin (the factory skin number: 115 = Hub Pro 2400; mfg_id.c)
 *   - usbhid (USB Wi-Fi setup transport on the Linux 6.18 system; usb_hid_relay.c)
 */

#include <stdio.h>
#include "ota_verify.h"
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <crypt.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <signal.h>
#include <ctype.h>
#include <time.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/statvfs.h>
#include <sys/reboot.h>
#include <linux/if.h>
#include <mtd/mtd-user.h>

#include "flash_image.h"
#include "ubootng.h"
#include "mfg_id.h"
#include "usb_hid_relay.h"

#include "hub_ntp.h"
#include "usb_wifi.h"

#ifndef __NR_sethostname
#define __NR_sethostname (4000 + 148)
#endif





/* =========================================================================
 * Subcommand: sntp / hub_sntp
 * ========================================================================= */
static int run_sntp(int argc, char **argv) {
    const char *srv = "pool.ntp.org";
    int apply = 0;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--set") == 0 || strcmp(argv[i], "-s") == 0) {
            apply = 1;
        } else if (argv[i][0] != '-') {
            srv = argv[i];
        }
    }
    time_t t = sntp_sync_time(srv, apply);
    if (t > 0) {
        printf("SNTP sync success: %lu\n", (unsigned long)t);
        return 0;
    }
    fprintf(stderr, "SNTP sync failed\n");
    return 1;
}

/* =========================================================================
 * Main Dispatcher
 * ========================================================================= */
static const char *get_progname(const char *path) {
    const char *p = strrchr(path, '/');
    return p ? p + 1 : path;
}

/* hub_util ota-verify [--class] <manifest.json> <manifest.json.sig> [key=path ...]
 * Verifies the Ed25519 signature of an OTA manifest with the keys built into the firmware and
 * decides for the Hub's update channel (ota_verify.c ota_manifest_accept: a development build
 * only on its own development channel), then the SHA-256 of each named file against its manifest
 * entry (key = the entry name, e.g. hub_ota.tar.gz or bin/mips/hub_daemon). Prints the manifest
 * version on success (exit 0); with --class "<version> release" or "<version> dev" (update.sh
 * needs it for the channel change rule); prints the reason and exits 1 otherwise. update.sh
 * installs nothing without it. */
static int run_ota_verify(int argc, char **argv) {
    int want_class = 0;
    if (argc >= 2 && strcmp(argv[1], "--class") == 0) {
        want_class = 1;
        argc--;
        argv++;
    }
    if (argc < 3) {
        fprintf(stderr, "usage: hub_util ota-verify [--class] <manifest> <signature> [key=path ...]\n");
        return 2;
    }
    char err[160];
    int klass = OTA_CLASS_NONE;
    char *manifest = ota_load_signed_manifest_class(argv[1], argv[2], NULL, &klass, err, sizeof(err));
    if (!manifest) {
        fprintf(stderr, "ota-verify: %s\n", err);
        return 1;
    }
    char version[32];
    if (ota_manifest_version(manifest, version, sizeof(version)) != 0) {
        fprintf(stderr, "ota-verify: manifest has no valid version\n");
        free(manifest);
        return 1;
    }
    for (int i = 3; i < argc; i++) {
        char spec[512];
        snprintf(spec, sizeof(spec), "%s", argv[i]);
        char *eq = strchr(spec, '=');
        if (!eq || eq == spec || !eq[1]) {
            fprintf(stderr, "ota-verify: bad file argument '%s' (want key=path)\n", argv[i]);
            free(manifest);
            return 2;
        }
        *eq = '\0';
        if (ota_manifest_check_file(manifest, spec, eq + 1, err, sizeof(err)) != 0) {
            fprintf(stderr, "ota-verify: %s\n", err);
            free(manifest);
            return 1;
        }
    }
    free(manifest);
    if (want_class) printf("%s %s\n", version, klass == OTA_CLASS_DEV ? "dev" : "release");
    else printf("%s\n", version);
    return 0;
}

/* hub_util ota-channel: the Hub's update channel as update.sh needs it, one key=value per line:
 *   channel=<stable|beta|nightly|pr:N|branch:NAME>  (canonical; a value that is not valid: stable)
 *   kind=<stable|beta|nightly|pr|branch>
 *   dev=<0|1>      1: a development channel this firmware can follow (it has a development key)
 *   url=<URL>      the build's folder on the official development branch (dev=1 only)
 *   switch=<0|1>   1: the one-shot marker of a channel change names this channel
 * Always exit 0. update.sh treats a hub_util without this command as the stable channel. */
static int run_ota_channel(void) {
    ota_channel_t ch;
    ota_channel_read(&ch);
    int dev = ota_channel_is_dev(&ch) && ota_dev_key_count() > 0;
    char url[256];
    ota_channel_dev_url(&ch, url, sizeof(url));
    printf("channel=%s\nkind=%s\ndev=%d\nurl=%s\nswitch=%d\n", ch.value, ota_channel_kind_name(ch.kind), dev,
           dev ? url : "", ota_channel_switch_matches(&ch));
    return 0;
}

/* =========================================================================
 * Subcommand: flash-image [--dry-run] <uImage> /dev/mtdN [/dev/mtdN+1]
 * Writes a kernel uImage over the kernel partitions (only those named "kernel" and "kernel2",
 * in flash order; under U-Boot-NG "kernel" alone, 1.875 MB at 0x70000), block by block with
 * read-back (flash_image.c).
 * Exit code: 0 written; 3 refused or failed before anything was erased or written (the
 * partitions are as they were: update.sh then keeps the old kernel); 1 failed after the flash
 * may have changed (the header block is erased first: no bootable kernel); 2 usage.
 * ========================================================================= */
/* /proc, or under TEST_HARNESS a stand-in tree (HUB_UTIL_TEST_ROOT/proc/...) for
 * tests/test_hub_util_cli.py */
static FILE *proc_open(const char *rel) {
    char path[160];
#ifdef TEST_HARNESS
    const char *root = getenv("HUB_UTIL_TEST_ROOT");
    snprintf(path, sizeof(path), "%s/proc/%s", root ? root : "", rel);
#else
    snprintf(path, sizeof(path), "/proc/%s", rel);
#endif
    return fopen(path, "r");
}

/* partition name of /dev/mtdN from /proc/mtd ("mtdN: size erasesize \"name\"") */
static int mtd_name(int num, char *name, size_t len) {
    FILE *f = proc_open("mtd");
    if (!f) return -1;
    char line[128];
    int rc = -1;
    while (fgets(line, sizeof(line), f)) {
        int n;
        char *q = strchr(line, '"');
        if (sscanf(line, "mtd%d:", &n) == 1 && n == num && q) {
            char *e = strchr(q + 1, '"');
            if (e) {
                snprintf(name, len, "%.*s", (int)(e - q - 1), q + 1);
                rc = 0;
            }
            break;
        }
    }
    fclose(f);
    return rc;
}

/* pid of a process (or kernel thread) with this name, 0 when none runs (/proc/PID/stat; the
 * stock 2.6.31 kernel has no comm file) */
static int pid_is(int pid, const char *want) {
    char rel[32], buf[128];
    snprintf(rel, sizeof(rel), "%d/stat", pid);
    FILE *f = proc_open(rel);
    if (!f) return 0;
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = '\0';
    char *a = strchr(buf, '('), *b = strrchr(buf, ')');
    return a && b && (size_t)(b - a - 1) == strlen(want) && strncmp(a + 1, want, b - a - 1) == 0;
}

static int process_pid(const char *want) {
    for (int pid = 2; pid < 32768; pid++)
        if (pid_is(pid, want)) return pid;
    return 0;
}

static int process_running(const char *want) {
    return process_pid(want) != 0;
}

/* the mtd partition is mounted (its mtdblock device is in /proc/mounts) */
static int mtd_mounted(int num) {
    char want[32], line[256];
    int found = 0;
    FILE *f = fopen("/proc/mounts", "r");
    if (!f) return 0;
    snprintf(want, sizeof(want), "/dev/mtdblock%d ", num);
    while (fgets(line, sizeof(line), f))
        if (strncmp(line, want, strlen(want)) == 0) found = 1;
    fclose(f);
    return found;
}

static long long mtd_offset(int n);
static int mtd_by_name(const char *want);

/* Kernel: a uImage over "kernel" (and "kernel2"). Root file system: an XZ squashfs over "root",
 * which may not be mounted (the Linux 6.18 system writes a new root from its fallback boot:
 * build/kernel6/init.c). Back to the stock system: hub_util restore.
 * U-Boot-NG at the start of the stock "kernel" partition (0x10000) is never written over. The
 * stock system under U-Boot-NG (the way back to stock keeps it: restore) gets the kernel behind
 * it, at 0x70000, with --keep-ubootng (tools/install_kernel6.py); U-Boot-NG then boots it with the
 * U-Boot-NG layout, whose root init writes from the staged image. */
static int run_flash_image(int argc, char **argv) {
    int dry = 0, keep = 0, first = 1;
    uint32_t koff = 0;
    for (; first < argc && argv[first][0] == '-'; first++) {
        if (strcmp(argv[first], "--dry-run") == 0) dry = 1;
        else if (strcmp(argv[first], "--keep-ubootng") == 0) keep = 1;
        else break;
    }
    if (argc - first < 2 || argc - first > 3) {
        fprintf(stderr, "usage: hub_util flash-image [--dry-run] [--keep-ubootng] <uImage> /dev/mtdN [/dev/mtdN+1]\n"
                        "       hub_util flash-image [--dry-run] <squashfs> /dev/mtdN\n");
        return 2;
    }
    const char *image = argv[first];
    int nparts = argc - first - 1;

    /* the CC2544 shares the SPI bus with the flash (AGENTS.md) */
    if (!dry && (process_running("hub_rf") || process_running("hub_btstack"))) {
        fprintf(stderr, "flash-image: stop hub_rf and hub_btstack first (killall -9)\n");
        return 3;
    }

    FILE *f = fopen(image, "rb");
    if (!f) { perror(image); return 3; }
    uint8_t *img = malloc(4u << 20);
    size_t len = img ? fread(img, 1, 4u << 20, f) : 0;
    int more = fgetc(f) != EOF;
    fclose(f);
    char err[160];
    if (!img || len == 0 || more) {
        fprintf(stderr, "flash-image: %s is empty or over 4 MB\n", image);
        free(img);
        return 3;
    }
    int root = memcmp(img, "hsqs", 4) == 0;
    if (root ? squashfs_check(img, len, SQUASHFS_XZ, err, sizeof(err))
             : uimage_check(img, len, err, sizeof(err))) {
        fprintf(stderr, "flash-image: %s: %s\n", image, err);
        free(img);
        return 3;
    }
    if (root && nparts != 1) {
        fprintf(stderr, "flash-image: a root file system goes to one partition\n");
        free(img);
        return 3;
    }

    if (root && keep) {
        fprintf(stderr, "flash-image: --keep-ubootng is for a kernel\n");
        free(img);
        return 3;
    }

    /* the U-Boot-NG layout: only a kernel that takes its mtdparts= (an older one would run on the
     * stock partitions, and its own next update would write over U-Boot-NG). --keep-ubootng is for
     * the stock kernel (no "harmony" in its name); a Linux 6.18 kernel there needs the mark too */
    char kname[33];
    snprintf(kname, sizeof(kname), "%.32s", (const char *)img + 32);
    if (!root && (keep ? strstr(kname, "harmony") != NULL : mtd_by_name("u-boot-ng") >= 0) &&
        !ubootng_kernel_marked(img)) {
        fprintf(stderr, "flash-image: %s does not know the U-Boot-NG layout (its uImage name \"%.32s\" does "
                        "not end with \"%s\": a kernel of an older release). Nothing written. With U-Boot-NG "
                        "installed, take a release that has it, or the way back to stock first "
                        "(tools/rollback_kernel6.py)\n", image, (const char *)img + 32, UBOOTNG_KERNEL_MARK);
        free(img);
        return 3;
    }

    struct flash_part parts[2];
    int prev = -1, first_num = -1, rc = 3;   /* 3 until the flash may have changed */
    for (int i = 0; i < nparts; i++) parts[i].fd = -1;
    for (int i = 0; i < nparts; i++) {
        const char *dev = argv[first + 1 + i];
        int num;
        char name[32];
        if (sscanf(dev, "/dev/mtd%d", &num) != 1 || mtd_name(num, name, sizeof(name)) != 0) {
            fprintf(stderr, "flash-image: %s is not an mtd device\n", dev);
            goto out;
        }
        if (root) {
            if (strcmp(name, "root") != 0) {
                fprintf(stderr, "flash-image: %s is \"%s\"; a squashfs goes to \"root\" only\n", dev, name);
                goto out;
            }
            if (mtd_mounted(num)) {
                fprintf(stderr, "flash-image: %s is mounted (the running root file system)\n", dev);
                goto out;
            }
        } else if (strcmp(name, i == 0 ? "kernel" : "kernel2") != 0 || (prev >= 0 && num != prev + 1)) {
            fprintf(stderr, "flash-image: %s is \"%s\"; only \"kernel\" then the next partition "
                    "\"kernel2\" may be written\n", dev, name);
            goto out;
        }
        prev = num;
        if (i == 0) first_num = num;
        parts[i].fd = open(dev, dry ? O_RDONLY : O_RDWR);
        struct mtd_info_user mi;
        if (parts[i].fd < 0 || ioctl(parts[i].fd, MEMGETINFO, &mi) != 0) {
            perror(dev);
            goto out;
        }
        if (!dry && !(mi.flags & MTD_WRITEABLE)) {
            fprintf(stderr, "flash-image: %s is read-only\n", dev);
            goto out;
        }
        parts[i].size = mi.size;
        parts[i].erasesize = mi.erasesize;
    }
    if (!root) {
        uint8_t hdr[64];
        int has_ng = pread(parts[0].fd, hdr, sizeof(hdr), 0) == (ssize_t)sizeof(hdr) &&
                     ubootng_uimage_len(hdr, sizeof(hdr)) && strncmp((const char *)hdr + 32, "U-Boot-NG", 9) == 0;
        if (has_ng && !keep) {
            fprintf(stderr, "flash-image: \"kernel\" starts with U-Boot-NG, which is never written over (nothing "
                            "written). The stock system under U-Boot-NG: --keep-ubootng. The 6.18 system: the running "
                            "kernel ignores U-Boot-NG's layout (a kernel of an older release: update to a release "
                            "with U-Boot-NG, or take the way back to stock, tools/rollback_kernel6.py), or an install "
                            "of U-Boot-NG was cut (restart the Hub: it starts through U-Boot-NG or its fastboot, "
                            "amber, for the installer app's repair)\n");
            goto out;
        }
        if (keep) {
            if (!has_ng || nparts != 2 || mtd_offset(first_num) != UBOOTNG_OFFSET) {
                fprintf(stderr, "flash-image: --keep-ubootng: %s\n", !has_ng ? "\"kernel\" does not start with U-Boot-NG"
                                : "\"kernel\" and \"kernel2\" from 0x10000 are needed");
                goto out;
            }
            if (len > UBOOTNG_KERNEL_MAX) {
                fprintf(stderr, "flash-image: the kernel (%u bytes) is over %u: it would reach the stock root\n",
                        (unsigned)len, UBOOTNG_KERNEL_MAX);
                goto out;
            }
            koff = UBOOTNG_KERNEL_OFF - UBOOTNG_OFFSET;
            printf("flash-image: U-Boot-NG stays, the kernel goes behind it (0x%x)\n", UBOOTNG_KERNEL_OFF);
        }
    }
    uint64_t total = 0;
    for (int i = 0; i < nparts; i++) total += parts[i].size;
    total -= koff;
    printf("%s: %u bytes, valid %s; %d partition(s), %llu bytes\n", image, (unsigned)len,
           root ? "squashfs" : "uImage", nparts, (unsigned long long)total);
    if (len > total) {
        fprintf(stderr, "flash-image: image does not fit\n");
        goto out;
    }
    if (dry) {
        rc = 0;
        goto out;
    }
    const struct flash_ops ops = flash_mtd_ops;
    int written;
    int fr = keep ? ubootng_write_at(parts, nparts, koff, &ops, img, len, &written, err, sizeof(err))
                  : flash_write_image(parts, nparts, &ops, img, len, &written, err, sizeof(err));
    if (fr != 0) {
        fprintf(stderr, "flash-image: %s (%d blocks were rewritten%s)\n", err, written,
                fr == -2 ? ", nothing erased or written" : "");
        rc = flash_exit_code(fr);
        goto out;
    }
    sync();
    printf("flash-image: done, %d blocks rewritten and verified\n", written);
    rc = 0;
out:
    for (int i = 0; i < nparts; i++)
        if (parts[i].fd >= 0) close(parts[i].fd);
    free(img);
    return rc;
}


/* =========================================================================
 * Subcommand: restore [--dry-run] <kernels.bin> <root.bin> <datacache.bin>
 * Back to the stock system (tools/rollback_kernel6.py): the backup tools/install_kernel6.py made
 * at the migration. kernels.bin (stock kernel + kernel2, a uImage first) goes
 * over "kernel" + "kernel2", root.bin (the stock LZMA squashfs) over "root". The U-Boot-NG layout
 * keeps U-Boot-NG (USB recovery): the stock kernel alone (the first uImage of kernels.bin) goes
 * to "kernel" at 0x70000, which U-Boot-NG boots with the stock bootargs, and root.bin to 0x1f0000,
 * where the stock kernel's fixed partition table has it (from 0x180000 into "kernel" on). The
 * stock kernel's own "kernel" and "kernel2" partitions then hold U-Boot-NG and that kernel. The
 * stock system itself only reads them, but a Logitech firmware update writes its kernels there,
 * over U-Boot-NG (docs/FIRST_INSTALL_HUB.md). datacache.bin (the
 * raw stock data then cache partitions, 10 MB) over "data" and the partition after it ("state"
 * on the merged layout, "cache" on the stock one). Run a static hub_util from /tmp. The files
 * are mapped, not copied: tmpfs pages from /tmp, or (32 MB Hubs, too little /tmp) page-cache
 * reads of kernels.bin and root.bin from /data/rb on the "data" JFFS2. That works only because
 * the kernels and root are written first: data + cache, which overwrites that JFFS2, comes last,
 * after both mappings are fully read. Every JFFS2 mount is made read-only first; one the
 * overlayfs root keeps busy (6.18) has its garbage collection thread stopped instead, so nothing
 * writes or erases into the restored data. The Hub restarts right after.
 * ========================================================================= */
#define STOCK_PART 0x500000u   /* the stock data and cache partitions */

struct restore_file {
    const char *path;
    const uint8_t *data;
    size_t len;
};

static int restore_map(struct restore_file *f) {
    struct stat st;
    int fd = open(f->path, O_RDONLY);
    if (fd < 0 || fstat(fd, &st) != 0 || st.st_size == 0) {
        perror(f->path);
        if (fd >= 0) close(fd);
        return -1;
    }
    f->len = (size_t)st.st_size;
    f->data = mmap(NULL, f->len, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (f->data == MAP_FAILED) {
        perror(f->path);
        return -1;
    }
    return 0;
}

/* opens /dev/mtdN of the partition named name; fills part and *num_out */
static int restore_part(const char *name, struct flash_part *part, int dry, int *num_out) {
    char dev[32], have[32];
    struct mtd_info_user mi;
    for (int n = 0; n < 16; n++) {
        if (mtd_name(n, have, sizeof(have)) != 0 || strcmp(have, name) != 0) continue;
        snprintf(dev, sizeof(dev), "/dev/mtd%d", n);
        part->fd = open(dev, dry ? O_RDONLY : O_RDWR);
        if (part->fd < 0 || ioctl(part->fd, MEMGETINFO, &mi) != 0) {
            perror(dev);
            return -1;
        }
        if (!dry && !(mi.flags & MTD_WRITEABLE)) {
            fprintf(stderr, "restore: %s is read-only\n", dev);
            return -1;
        }
        part->size = mi.size;
        part->erasesize = mi.erasesize;
        if (num_out) *num_out = n;
        return 0;
    }
    fprintf(stderr, "restore: no partition \"%s\"\n", name);
    return -1;
}

#ifdef TEST_HARNESS
/* tests/test_hub_util_cli.py: the mount points in HUB_UTIL_TEST_EBUSY (":"-separated) are busy;
 * a SIGKILL removes the stand-in thread's stat file unless HUB_UTIL_TEST_UNKILLABLE is set */
static int restore_remount(const char *dir) {
    const char *busy = getenv("HUB_UTIL_TEST_EBUSY");
    size_t len = strlen(dir);
    for (const char *p = busy; p && *p; p = strchr(p, ':') ? strchr(p, ':') + 1 : NULL)
        if (strncmp(p, dir, len) == 0 && (p[len] == ':' || p[len] == '\0')) {
            errno = EBUSY;
            return -1;
        }
    return 0;
}

static int restore_kill(int pid) {
    char path[160];
    const char *root = getenv("HUB_UTIL_TEST_ROOT");
    if (getenv("HUB_UTIL_TEST_UNKILLABLE")) return 0;
    snprintf(path, sizeof(path), "%s/proc/%d/stat", root ? root : "", pid);
    return unlink(path);
}
#else
static int restore_remount(const char *dir) {
    return mount(NULL, dir, NULL, MS_REMOUNT | MS_RDONLY, NULL);
}

static int restore_kill(int pid) {
    return kill(pid, SIGKILL);
}
#endif

/* the mtd number of a mount source: /dev/mtdblockN, mtdN or mtd:NAME; -1 when unknown */
static int mount_mtd(const char *src) {
    char name[32];
    int n;
    if (sscanf(src, "/dev/mtdblock%d", &n) == 1 || sscanf(src, "mtd%d", &n) == 1) return n;
    if (strncmp(src, "mtd:", 4) == 0)
        for (n = 0; n < 32; n++)
            if (mtd_name(n, name, sizeof(name)) == 0 && strcmp(name, src + 4) == 0) return n;
    return -1;
}

/* A JFFS2 that stays rw: stop its garbage collection thread (jffs2_gcd_mtdN, which takes
 * SIGKILL), the one writer left once the services are off. It also does the erases of blocks
 * left obsolete by deleted files (the rollback deletes some for room), which would land in the
 * middle of the restored data. 0 when it no longer runs. */
static int restore_stop_gc(const char *src, const char *dir) {
    char name[24];
    int n = mount_mtd(src);
    if (n < 0) {
        fprintf(stderr, "restore: %s stayed rw and its partition (%s) is unknown\n", dir, src);
        return -1;
    }
    snprintf(name, sizeof(name), "jffs2_gcd_mtd%d", n);
    int pid = process_pid(name);
    if (pid == 0) return 0;   /* already stopped (an earlier run) or never started */
    if (restore_kill(pid) != 0) {
        fprintf(stderr, "restore: cannot stop %s: %s\n", name, strerror(errno));
        return -1;
    }
    for (int i = 0; i < 20 && pid_is(pid, name); i++) usleep(100000);
    if (pid_is(pid, name)) {
        fprintf(stderr, "restore: %s still runs\n", name);
        return -1;
    }
    fprintf(stderr, "restore: %s stayed rw (overlayfs); stopped %s\n", dir, name);
    return 0;
}

/* every overlay mount read-only first, then every jffs2 mount. On 6.18, / is an overlayfs with
 * upperdir=/overlay/upper that returns EBUSY on remount,ro and keeps /overlay and /cache (both
 * the "data" JFFS2) busy: then that JFFS2's garbage collection is stopped instead
 * (restore_stop_gc()). 0 when nothing can write to the flash any more. */
static int restore_remount_ro(void) {
    static const char *const types[] = { "overlay", "jffs2" };
    char line[256], src[96], dir[128], type[32];
    int rc = 0, has_overlay = 0;
    for (int i = 0; i < 2; i++) {
        FILE *f = proc_open("mounts");
        if (!f) return -1;
        while (fgets(line, sizeof(line), f)) {
            if (sscanf(line, "%95s %127s %31s", src, dir, type) != 3 ||
                strcmp(type, types[i]) != 0)
                continue;
            if (i == 0) has_overlay = 1;
            if (restore_remount(dir) != 0) {
                if (i == 0 && errno == EBUSY) continue;
                if (i == 1 && has_overlay && errno == EBUSY) {
                    if (restore_stop_gc(src, dir) != 0) rc = -1;
                    continue;
                }
                fprintf(stderr, "restore: cannot make %s read-only: %s\n", dir, strerror(errno));
                rc = -1;
            }
        }
        fclose(f);
    }
    return rc;
}

static int mtd_by_name(const char *want);

/* the U-Boot-NG layout's partitions over the stock kernel, kernel2 and root (0x10000-0x5f0000),
 * in flash order; ubootng.h */
static const char *const ng_names[4] = { "u-boot-ng", "u-boot-env", "kernel", "root" };
static const uint32_t ng_sizes[4] = { UBOOTNG_SLOT, UBOOTNG_AREA - UBOOTNG_SLOT, 0x1e0000, UBOOTNG_ROOT_SIZE };
#define STOCK_KERNELS 0x1e0000u   /* stock kernel + kernel2 */
#define STOCK_ROOT    0x400000u
#define STOCK_ROOT_OFF 0x1f0000u

static int run_restore(int argc, char **argv) {
    const struct flash_ops ops = flash_mtd_ops;
    struct restore_file f[3];
    struct flash_part kparts[2], dparts[2], rpart, ngparts[4];
    char err[160], next[32];
    int dry = 0, first = 1, rc = 1, written, dnum = -1;
    uint32_t klen;
    const uint8_t *kimg;

    /* line by line: the rollback tool runs it with the output in a file and reads its progress */
    setvbuf(stdout, NULL, _IOLBF, 0);
    if (argc > 1 && strcmp(argv[1], "--dry-run") == 0) {
        dry = 1;
        first = 2;
    }
    if (argc - first != 3) {
        fprintf(stderr, "usage: hub_util restore [--dry-run] <kernels.bin> <root.bin> <datacache.bin>\n");
        return 2;
    }
    for (int i = 0; i < 3; i++) {
        f[i].path = argv[first + i];
        if (restore_map(&f[i]) != 0) return 1;
    }
    if (uimage_check(f[0].data, f[0].len, err, sizeof(err)) != 0) {
        fprintf(stderr, "restore: %s: %s\n", f[0].path, err);
        return 1;
    }
    if (squashfs_check(f[1].data, f[1].len, SQUASHFS_LZMA, err, sizeof(err)) != 0) {
        fprintf(stderr, "restore: %s: %s\n", f[1].path, err);
        return 1;
    }
    if (f[2].len != 2 * STOCK_PART) {
        fprintf(stderr, "restore: the data + cache backup must be %u bytes\n", 2 * STOCK_PART);
        return 1;
    }
    kparts[0].fd = kparts[1].fd = dparts[0].fd = dparts[1].fd = rpart.fd = -1;
    for (int i = 0; i < 4; i++) ngparts[i].fd = -1;
    /* U-Boot-NG layout: u-boot-ng, u-boot-env, kernel and root cover the stock kernel, kernel2 and
     * root partitions exactly; U-Boot-NG stays, the stock kernel goes to "kernel" (0x70000) */
    int ng = mtd_by_name("u-boot-ng") >= 0;
    if (ng) {
        int prev = -1, num;
        for (int i = 0; i < 4; i++) {
            if (restore_part(ng_names[i], &ngparts[i], dry, &num)) goto out;
            if (ngparts[i].size != ng_sizes[i] || (prev >= 0 && num != prev + 1)) {
                fprintf(stderr, "restore: \"%s\" is not where the U-Boot-NG layout has it\n", ng_names[i]);
                goto out;
            }
            prev = num;
        }
        if (restore_part("data", &dparts[0], dry, &dnum)) goto out;
    } else if (restore_part("kernel", &kparts[0], dry, NULL) || restore_part("kernel2", &kparts[1], dry, NULL) ||
               restore_part("root", &rpart, dry, NULL) || restore_part("data", &dparts[0], dry, &dnum)) {
        goto out;
    }
    /* the partition after "data": "state" (merged layout) or "cache" (stock layout) */
    if (mtd_name(dnum + 1, next, sizeof(next)) != 0 ||
        (strcmp(next, "state") != 0 && strcmp(next, "cache") != 0) ||
        restore_part(next, &dparts[1], dry, NULL)) {
        fprintf(stderr, "restore: no \"state\" or \"cache\" partition after \"data\"\n");
        goto out;
    }
    /* the stock kernel, without kernel2 behind it: up to the stock root at 0x1f0000. A backup of a
     * stock system under U-Boot-NG starts with U-Boot-NG: its stock kernel is at 0x70000 (0x60000 in) */
    kimg = f[0].data;
    if (ng && ubootng_uimage_len(kimg, f[0].len) && strncmp((const char *)kimg + 32, "U-Boot-NG", 9) == 0) {
        kimg = f[0].len > UBOOTNG_AREA ? f[0].data + UBOOTNG_AREA : NULL;
        if (!kimg || uimage_check(kimg, f[0].len - UBOOTNG_AREA, err, sizeof(err)) != 0) {
            fprintf(stderr, "restore: %s starts with U-Boot-NG and has no stock kernel at 0x70000\n", f[0].path);
            goto out;
        }
    }
    klen = ng ? ubootng_uimage_len(kimg, f[0].len - (size_t)(kimg - f[0].data)) : (uint32_t)f[0].len;
    if ((ng ? f[0].len > STOCK_KERNELS || klen > f[0].len - (size_t)(kimg - f[0].data) || klen > STOCK_ROOT_OFF - UBOOTNG_KERNEL_OFF ||
              f[1].len > STOCK_ROOT
            : f[0].len > kparts[0].size + kparts[1].size || f[1].len > rpart.size) ||
        dparts[0].size + dparts[1].size != f[2].len) {
        fprintf(stderr, "restore: the images do not match the partitions\n");
        goto out;
    }
    printf("restore: %s %u, root %u, data + cache %u bytes: valid%s\n", ng ? "kernel" : "kernels",
           (unsigned)klen, (unsigned)f[1].len, (unsigned)f[2].len, ng ? " (U-Boot-NG stays)" : "");
    if (dry) {
        rc = 0;
        goto out;
    }
    if (process_running("hub_rf") || process_running("hub_btstack")) {
        fprintf(stderr, "restore: stop hub_rf and hub_btstack first (killall -9)\n");
        goto out;
    }
    sync();
    if (restore_remount_ro() != 0) {
        fprintf(stderr, "restore: nothing written\n");
        goto out;
    }
    /* from here the flash changes: on a failure carry on, stopping halfway helps nothing */
    printf("restore: writing the %s\n", ng ? "kernel (U-Boot-NG stays)" : "kernels");
    if ((ng ? ubootng_write_at(ngparts + 2, 1, 0, &ops, kimg, klen, &written, err, sizeof(err))
            : flash_write_image(kparts, 2, &ops, f[0].data, f[0].len, &written, err, sizeof(err))) != 0)
        fprintf(stderr, "restore: kernels: %s\n", err);
    printf("restore: writing root\n");
    /* U-Boot-NG layout: the stock root starts 0x180000 into "kernel" (0x1f0000) */
    if ((ng ? ubootng_write_at(ngparts + 2, 2, STOCK_ROOT_OFF - UBOOTNG_KERNEL_OFF, &ops, f[1].data, f[1].len,
                               &written, err, sizeof(err))
            : flash_write_image(&rpart, 1, &ops, f[1].data, f[1].len, &written, err, sizeof(err))) != 0)
        fprintf(stderr, "restore: root: %s\n", err);
    printf("restore: writing data + cache (the longest part)\n");
    if (flash_write_image(dparts, 2, &ops, f[2].data, f[2].len, &written, err, sizeof(err)) != 0)
        fprintf(stderr, "restore: data + cache: %s\n", err);
    sync();
    printf("restore: written, restarting\n");
    fflush(stdout);
    reboot(RB_AUTOBOOT);
    rc = 0;
out:
    for (int i = 0; i < 2; i++) {
        if (kparts[i].fd >= 0) close(kparts[i].fd);
        if (dparts[i].fd >= 0) close(dparts[i].fd);
    }
    if (rpart.fd >= 0) close(rpart.fd);
    for (int i = 0; i < 4; i++)
        if (ngparts[i].fd >= 0) close(ngparts[i].fd);
    return rc;
}

/* Set or clear root's password field in /etc/passwd atomically, writing only when it changes. */
static int update_root_passwd(const char *new_hash) {
    FILE *in = fopen("/etc/passwd", "r");
    if (!in) { perror("/etc/passwd"); return 1; }
    char out_buf[8192];
    size_t out_len = 0;
    char line[512];
    int found = 0;
    int changed = 0;
    size_t hlen = strlen(new_hash);
    while (fgets(line, sizeof(line), in)) {
        if (strncmp(line, "root:", 5) == 0) {
            const char *rest = strchr(line + 5, ':');
            if (rest) {
                found = 1;
                size_t cur_len = (size_t)(rest - (line + 5));
                if (cur_len == hlen && memcmp(line + 5, new_hash, hlen) == 0) {
                    fclose(in);
                    return 0; /* already matches: skip flash write */
                }
                int n = snprintf(out_buf + out_len, sizeof(out_buf) - out_len,
                                 "root:%s%s", new_hash, rest);
                if (n < 0 || out_len + (size_t)n >= sizeof(out_buf)) {
                    fclose(in);
                    fprintf(stderr, "/etc/passwd too large\n");
                    return 1;
                }
                out_len += (size_t)n;
                changed = 1;
                continue;
            }
        }
        size_t l = strlen(line);
        if (out_len + l >= sizeof(out_buf)) {
            fclose(in);
            fprintf(stderr, "/etc/passwd too large\n");
            return 1;
        }
        memcpy(out_buf + out_len, line, l);
        out_len += l;
    }
    fclose(in);
    if (!found || !changed) return found ? 0 : 1;
    FILE *out = fopen("/etc/passwd.new", "w");
    if (!out) { perror("/etc/passwd.new"); return 1; }
    if (fwrite(out_buf, 1, out_len, out) != out_len || fflush(out) != 0 ||
        fsync(fileno(out)) != 0 || fclose(out) != 0) {
        perror("/etc/passwd.new");
        unlink("/etc/passwd.new");
        return 1;
    }
    if (rename("/etc/passwd.new", "/etc/passwd") != 0) {
        perror("rename /etc/passwd");
        unlink("/etc/passwd.new");
        return 1;
    }
    return 0;
}

/* hub_util mfg <skin|unitid|set-root-pw|clear-root-pw> */
static int run_mfg(int argc, char **argv) {
    if (argc != 2) {
        fprintf(stderr, "usage: hub_util mfg <skin|unitid|set-root-pw|clear-root-pw>\n");
        return 2;
    }
    if (strcmp(argv[1], "skin") == 0) {
        uint8_t skin;
        if (mfg_read_skin(NULL, &skin) != 0) {
            fprintf(stderr, "mfg: no skin record\n");
            return 1;
        }
        printf("%u\n", skin);
        return 0;
    }
    if (strcmp(argv[1], "unitid") == 0) {
        char uid[64];
        if (mfg_read_unitid(NULL, uid, sizeof(uid)) != 0) {
            fprintf(stderr, "mfg: no unitid record\n");
            return 1;
        }
        printf("%s\n", uid);
        return 0;
    }
    if (strcmp(argv[1], "set-root-pw") == 0) {
        char uid[64];
        if (mfg_read_unitid(NULL, uid, sizeof(uid)) != 0) {
            fprintf(stderr, "mfg: no unitid record\n");
            return 1;
        }
        const char *hash = crypt(uid, "$1$hngmfg01$");
        if (!hash) {
            fprintf(stderr, "crypt failed\n");
            return 1;
        }
        return update_root_passwd(hash);
    }
    if (strcmp(argv[1], "clear-root-pw") == 0) {
        return update_root_passwd("");
    }
    fprintf(stderr, "usage: hub_util mfg <skin|unitid|set-root-pw|clear-root-pw>\n");
    return 2;
}

/* =========================================================================
 * Subcommand: ubootng-install [--dry-run] <u-boot-ng.uImage>
 * Installs U-Boot-NG (build/build_uboot_ng.sh, ubootng.h) on a Hub that runs Linux 6.18 from the
 * stock layout, with a kernel that knows the U-Boot-NG layout (its boot state node and the
 * partition-<label> nodes, build/kernel6/ar9330_logitech_harmony-hub.dts). The installed kernel
 * and root file system move with it: the root is staged in /cache/kernel6/rootfs.sqfs (init writes
 * it to the new root partition at the next boot), then U-Boot-NG and the kernel are written over
 * the stock kernel partitions (ubootng_write). Restart afterwards (safe_reboot.sh). On a Hub that has
 * U-Boot-NG already, it writes the new U-Boot-NG over the old one and nothing else.
 * Exit code: 0 installed; 3 refused or failed before anything was written; 4 refused, nothing
 * written: an earlier install was cut (0x10000 is erased or holds U-Boot-NG, the kernel it read
 * is gone: running it again cannot finish it); 1 failed after U-Boot-NG was written (the kernel may
 * be incomplete: the Hub starts fastboot, flash it over USB) or while it was written (serial
 * recovery); 2 usage. Each write step is tried UBOOTNG_TRIES times before it fails.
 * ========================================================================= */
/* sysfs, or under TEST_HARNESS a stand-in tree (HUB_UTIL_TEST_ROOT/sys/...) */
static void sys_path(char *out, size_t len, const char *rel) {
#ifdef TEST_HARNESS
    const char *root = getenv("HUB_UTIL_TEST_ROOT");
    snprintf(out, len, "%s/sys/%s", root ? root : "", rel);
#else
    snprintf(out, len, "/sys/%s", rel);
#endif
}

/* mtd number of the partition with this name (/proc/mtd), or -1 */
static int mtd_by_name(const char *want) {
    for (int n = 0; n < 32; n++) {
        char name[32];
        if (mtd_name(n, name, sizeof(name)) == 0 && strcmp(name, want) == 0) return n;
    }
    return -1;
}

/* the partition's flash offset (/sys/class/mtd/mtdN/offset), or -1 */
static long long mtd_offset(int n) {
    char rel[64], path[200];
    long long off = -1;
    snprintf(rel, sizeof(rel), "class/mtd/mtd%d/offset", n);
    sys_path(path, sizeof(path), rel);
    FILE *f = fopen(path, "r");
    if (f) {
        if (fscanf(f, "%lld", &off) != 1) off = -1;
        fclose(f);
        return off;
    }
    /* The stock kernel (2.6.31) has no offset file: its partitions of the one flash follow each
     * other from 0 (mtd0 "u-boot"), so the offset is the sum of the sizes before it (/proc/mtd). */
    f = proc_open("mtd");
    if (!f) return -1;
    char line[128];
    int next = 0;
    off = 0;
    while (next < n && fgets(line, sizeof(line), f)) {
        int num;
        unsigned long size;
        if (sscanf(line, "mtd%d: %lx", &num, &size) != 2) continue;
        if (num != next) {   /* a gap: not one flash from 0 */
            off = -1;
            break;
        }
        off += (long long)size;
        next++;
    }
    fclose(f);
    return next == n ? off : -1;
}

/* the running kernel knows the U-Boot-NG layout: its device tree has the boot state node (bound by
 * harmony_bootstate) and mfg's node is named partition-mfg@... (a partition from U-Boot-NG's
 * mtdparts= finds it by label: calibration and MAC) */
static int kernel_knows_ubootng(int mfg) {
    char rel[64], path[200], link[200];
    struct stat st;
    sys_path(path, sizeof(path), "devices/platform/bootstate/next");
    if (stat(path, &st) != 0) return 0;
    snprintf(rel, sizeof(rel), "class/mtd/mtd%d/of_node", mfg);
    sys_path(path, sizeof(path), rel);
    ssize_t n = readlink(path, link, sizeof(link) - 1);
    if (n <= 0) return 0;
    link[n] = '\0';
    const char *base = strrchr(link, '/');
    return strncmp(base ? base + 1 : link, "partition-mfg@", 14) == 0;
}

/* /dev/mtdN: its size in *size and, with buf, len bytes from off (0 on success). A 32 MB Hub has
 * about 10 MB free with the services stopped: ubootng-install reads only the bytes it uses. */
static int mtd_read_at(int n, uint32_t off, void *buf, uint32_t len, uint32_t *size) {
    char dev[200];
    struct mtd_info_user mi;
#ifdef TEST_HARNESS
    /* a stand-in file HUB_UTIL_TEST_ROOT/dev/mtdN, its size the partition's */
    const char *troot = getenv("HUB_UTIL_TEST_ROOT");
    snprintf(dev, sizeof(dev), "%s/dev/mtd%d", troot ? troot : "", n);
#else
    snprintf(dev, sizeof(dev), "/dev/mtd%d", n);
#endif
    int fd = open(dev, O_RDONLY);
    if (fd < 0) return -1;
    if (ioctl(fd, MEMGETINFO, &mi) != 0) {
#ifdef TEST_HARNESS
        struct stat tst;
        if (fstat(fd, &tst) == 0) {
            mi.size = (uint32_t)tst.st_size;
        } else
#endif
        {
            close(fd);
            return -1;
        }
    }
    *size = mi.size;
    int rc = 0;
    if (buf && len && ((uint64_t)off + len > mi.size || pread(fd, buf, len, off) != (ssize_t)len)) rc = -1;
    close(fd);
    return rc;
}

static int open_part(int n, int dry, struct flash_part *part) {
    char dev[32];
    struct mtd_info_user mi;
    snprintf(dev, sizeof(dev), "/dev/mtd%d", n);
    part->fd = open(dev, dry ? O_RDONLY : O_RDWR);
    if (part->fd < 0 || ioctl(part->fd, MEMGETINFO, &mi) != 0) {
        perror(dev);
        return -1;
    }
    if (!dry && !(mi.flags & MTD_WRITEABLE)) {
        fprintf(stderr, "ubootng-install: %s is read-only\n", dev);
        return -1;
    }
    part->size = mi.size;
    part->erasesize = mi.erasesize;
    return 0;
}

#define UBOOTNG_STAGED "/cache/kernel6/rootfs.sqfs"

static int run_ubootng_install(int argc, char **argv) {
    int dry = argc == 3 && strcmp(argv[1], "--dry-run") == 0;
    if (argc != 2 + dry) {
        fprintf(stderr, "usage: hub_util ubootng-install [--dry-run] <u-boot-ng.uImage>\n");
        return 2;
    }
    const char *image = argv[1 + dry];
    char err[160];
    int rc = 3, written = 0, staged = 0;
    uint8_t *ung = NULL, *kimg = NULL, *root = NULL;
    struct flash_part kp = { .fd = -1 }, k2p = { .fd = -1 };

    /* 1. the U-Boot-NG image */
    FILE *f = fopen(image, "rb");
    if (!f) { perror(image); return 3; }
    ung = malloc(UBOOTNG_SLOT + 1);
    size_t ulen = ung ? fread(ung, 1, UBOOTNG_SLOT + 1, f) : 0;
    fclose(f);
    if (!ung || ubootng_image_check(ung, ulen, err, sizeof(err)) != 0) {
        fprintf(stderr, "ubootng-install: %s: %s\n", image, ung ? err : "out of memory");
        goto out;
    }
    ulen = ubootng_uimage_len(ung, ulen);

    /* U-Boot-NG is built for the Harmony Hub (AR9330) only: never on a Hub Pro 2400 */
    uint8_t skin;
    if (mfg_read_skin(NULL, &skin) == 0 && skin == 115) {
        fprintf(stderr, "ubootng-install: this is a Hub Pro 2400 (skin 115); U-Boot-NG is for the Harmony Hub "
                "only (nothing written)\n");
        goto out;
    }

    /* installed already: a newer U-Boot-NG over the old one, nothing else changes */
    int ngp = mtd_by_name("u-boot-ng");
    if (ngp >= 0) {
        struct flash_part up = { .fd = -1 };
        if (mtd_offset(ngp) != UBOOTNG_OFFSET || open_part(ngp, dry, &up) != 0 || up.size != UBOOTNG_SLOT) {
            fprintf(stderr, "ubootng-install: \"u-boot-ng\" is not a writable 320 KB partition at 0x10000\n");
            if (up.fd >= 0) close(up.fd);
            goto out;
        }
        printf("U-Boot-NG %u bytes over the installed one\n", (unsigned)ulen);
        if (dry) {
            rc = 0;
        } else if (process_running("hub_rf") || process_running("hub_btstack")) {
            fprintf(stderr, "ubootng-install: stop hub_rf and hub_btstack first (killall -9)\n");
        } else {
            /* tried again here as in a first install; a try that failed after its erase leaves the
             * area cut, whatever a later try reports */
            int wr = -1, cut = 0;
            for (int t = 0; t < UBOOTNG_TRIES && wr == -1; t++) {
                int n = 0;
                wr = flash_write_image(&up, 1, &flash_mtd_ops, ung, ulen, &n, err, sizeof(err));
                written += n;
                if (wr == -1) cut = 1;
            }
            sync();
            if (wr == 0) {
                printf("ubootng-install: U-Boot-NG updated, %d blocks rewritten and verified\n", written);
                rc = 0;
            } else if (!cut) {
                fprintf(stderr, "ubootng-install: %s (nothing written)\n", err);
                rc = 3;
            } else {
                /* only U-Boot-NG was being rewritten: the kernel and root stay where they are, so a
                 * second run finishes it; a restart before that needs the serial console */
                fprintf(stderr, "ubootng-install: %s. U-Boot-NG may be incomplete; the kernel and root are "
                                "untouched. Do not restart: run it again\n", err);
                rc = 5;
            }
        }
        close(up.fd);
        goto out;
    }

    /* 2. the stock layout, and a kernel that knows the U-Boot-NG one */    int k = mtd_by_name("kernel"), k2 = mtd_by_name("kernel2"), r = mtd_by_name("root"), m = mtd_by_name("mfg");
    if (k < 0 || k2 < 0 || r < 0 || m < 0 || mtd_offset(k) != UBOOTNG_OFFSET || mtd_offset(k2) != 0x100000 ||
        mtd_offset(r) != 0x1f0000) {
        fprintf(stderr, "ubootng-install: not the stock layout (kernel at 0x10000, kernel2 at 0x100000, "
                        "root at 0x1f0000)\n");
        goto out;
    }
    if (!kernel_knows_ubootng(m)) {
        fprintf(stderr, "ubootng-install: the running kernel does not know the U-Boot-NG layout "
                        "(no boot state device, or mfg's node is not partition-mfg@...): update first\n");
        goto out;
    }

    /* 3. the installed kernel (kernel + kernel2) and root file system, read back and checked:
     * the kernel's own length and the root's bytes_used, never the whole partitions */
    uint32_t ks = 0, ks2 = 0, rs = 0, klen = 0, rlen = 0;
    uint8_t hdr[64];
    if (mtd_read_at(k, 0, hdr, sizeof(hdr), &ks) || mtd_read_at(k2, 0, NULL, 0, &ks2)) {
        fprintf(stderr, "ubootng-install: cannot read the kernel partitions\n");
        goto out;
    }
    /* a cut install: U-Boot-NG (or its erased first block) at 0x10000. The kernel it read back is
     * gone with that process, and taking this for the kernel would write U-Boot-NG as the kernel */
    static const uint8_t erased[4] = { 0xFF, 0xFF, 0xFF, 0xFF };
    if (memcmp(hdr, erased, sizeof(erased)) == 0 ||
        (ubootng_uimage_len(hdr, sizeof(hdr)) && strncmp((const char *)hdr + 32, "U-Boot-NG", 9) == 0)) {
        fprintf(stderr, "ubootng-install: an earlier install was cut: 0x10000 %s, the kernel is no longer in "
                        "flash (nothing written). Do not run it again. %s\n",
                hdr[0] == 0xFF ? "starts erased" : "holds U-Boot-NG",
                hdr[0] == 0xFF ? "The Hub does not start without the serial console: restore it from there "
                                 "(docs/OFFLINE_UNBRICK_AND_ROOT_GUIDE.md)"
                               : "Restart the Hub: U-Boot-NG finds no kernel and starts fastboot (amber); "
                                 "flash the kernel and root over USB (the installer app's repair)");
        rc = 4;
        goto out;
    }
    klen = ubootng_uimage_len(hdr, sizeof(hdr));
    if (klen == 0 || klen > ks + ks2) {
        fprintf(stderr, "ubootng-install: the installed kernel: %s\n", klen ? "longer than its partitions" : "not a uImage");
        goto out;
    }
    if (klen > UBOOTNG_KERNEL_MAX) {
        fprintf(stderr, "ubootng-install: the kernel (%u bytes) is over %u: it would reach the mounted root\n",
                (unsigned)klen, UBOOTNG_KERNEL_MAX);
        goto out;
    }
    kimg = malloc(klen);
    if (!kimg) { fprintf(stderr, "ubootng-install: out of memory\n"); goto out; }
    uint32_t in_k = klen < ks ? klen : ks;
    if (mtd_read_at(k, 0, kimg, in_k, &ks) || mtd_read_at(k2, 0, kimg + in_k, klen - in_k, &ks2)) {
        fprintf(stderr, "ubootng-install: cannot read the kernel partitions\n");
        goto out;
    }
    if (uimage_check(kimg, klen, err, sizeof(err)) != 0) {
        fprintf(stderr, "ubootng-install: the installed kernel: %s\n", err);
        goto out;
    }
    uint8_t sb[48];
    if (mtd_read_at(r, 0, sb, sizeof(sb), &rs)) {
        fprintf(stderr, "ubootng-install: cannot read the root partition\n");
        goto out;
    }
    uint64_t used = 0;
    for (int i = 7; i >= 0; i--) used = used << 8 | sb[40 + i];   /* bytes_used, LE */
    if (used == 0 || used > rs) {
        fprintf(stderr, "ubootng-install: the installed root file system: no squashfs\n");
        goto out;
    }
    rlen = (uint32_t)((used + 4095) & ~4095ull);
    if (rlen > rs) {
        fprintf(stderr, "ubootng-install: the installed root file system: longer than its partition\n");
        goto out;
    }
    if (rlen > UBOOTNG_ROOT_SIZE) {
        fprintf(stderr, "ubootng-install: the root file system (%u bytes) is over the U-Boot-NG root "
                        "partition (%u)\n", (unsigned)rlen, UBOOTNG_ROOT_SIZE);
        goto out;
    }
    root = malloc(rlen);
    if (!root) { fprintf(stderr, "ubootng-install: out of memory\n"); goto out; }
    err[0] = 0;
    if (mtd_read_at(r, 0, root, rlen, &rs) || squashfs_check(root, rlen, SQUASHFS_XZ, err, sizeof(err)) != 0) {
        fprintf(stderr, "ubootng-install: the installed root file system: %s\n", err[0] ? err : "cannot read it");
        goto out;
    }
    struct stat st;
    if (stat(UBOOTNG_STAGED, &st) == 0) {
        fprintf(stderr, "ubootng-install: an update is staged (%s): restart the Hub first\n", UBOOTNG_STAGED);
        goto out;
    }
    struct statvfs sv;
    if (statvfs("/cache/kernel6", &sv) != 0 || (uint64_t)sv.f_bavail * sv.f_frsize < rlen + (256u << 10)) {
        fprintf(stderr, "ubootng-install: /cache/kernel6 has no room for the root file system (%u KB)\n",
                (unsigned)(rlen >> 10));
        goto out;
    }
    printf("U-Boot-NG %u bytes; kernel %u bytes to 0x%x; root file system %u bytes staged for 0x250000\n",
           (unsigned)ulen, (unsigned)klen, UBOOTNG_KERNEL_OFF, (unsigned)rlen);
    if (dry) { rc = 0; goto out; }

    /* the CC2544 shares the SPI bus with the flash (AGENTS.md) */
    if (process_running("hub_rf") || process_running("hub_btstack")) {
        fprintf(stderr, "ubootng-install: stop hub_rf and hub_btstack first (killall -9)\n");
        goto out;
    }
    if (open_part(k, 0, &kp) || open_part(k2, 0, &k2p)) goto out;

    /* 4. stage the root file system (init writes it to the new root partition) */
    int sfd = open(UBOOTNG_STAGED ".new", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (sfd < 0 || write(sfd, root, rlen) != (ssize_t)rlen || fsync(sfd) != 0 || close(sfd) != 0 ||
        rename(UBOOTNG_STAGED ".new", UBOOTNG_STAGED) != 0) {
        perror("ubootng-install: staging the root file system");
        if (sfd >= 0) close(sfd);
        unlink(UBOOTNG_STAGED ".new");
        goto out;
    }
    staged = 1;
    /* the kernel this root goes with (init drops a staged root whose kernel is not in flash) */
    char tag[10];
    ubootng_kernel_tag(kimg, klen, tag);
    FILE *tf = tag[0] ? fopen(UBOOTNG_STAGED ".kernel", "w") : NULL;
    if (tf) {
        fputs(tag, tf);
        fclose(tf);
    }
    sync();

    /* 5. U-Boot-NG, then the kernel */
    int wr = ubootng_write(&kp, &k2p, &flash_mtd_ops, ung, ulen, kimg, klen, &written, err, sizeof(err));
    if (wr == -2) {
        fprintf(stderr, "ubootng-install: %s (nothing written)\n", err);
        goto out;
    }
    staged = 0;   /* from here the staged root belongs to the new layout */
    sync();
    if (wr == -1) {
        fprintf(stderr, "ubootng-install: writing U-Boot-NG failed %d times: %s. U-Boot-NG may be incomplete "
                        "and the kernel is no longer in flash: running it again cannot repair this. The Hub "
                        "will not start without the serial console: keep it running and restore it from "
                        "there (docs/OFFLINE_UNBRICK_AND_ROOT_GUIDE.md)\n", UBOOTNG_TRIES, err);
        rc = 1;
    } else if (wr == -3) {
        fprintf(stderr, "ubootng-install: U-Boot-NG is written, the kernel is not (%d tries: %s). Do not run "
                        "it again. Restart the Hub: U-Boot-NG finds no kernel and starts fastboot (amber); "
                        "flash the kernel and root over USB (the installer app's repair)\n", UBOOTNG_TRIES, err);
        rc = 1;
    } else {
        printf("ubootng-install: done, %d blocks rewritten and verified. Restart the Hub "
               "(/data/harmony/safe_reboot.sh): it boots through U-Boot-NG\n", written);
        rc = 0;
    }
out:
    if (staged) {
        unlink(UBOOTNG_STAGED);
        unlink(UBOOTNG_STAGED ".kernel");
    }
    if (kp.fd >= 0) close(kp.fd);
    if (k2p.fd >= 0) close(k2p.fd);
    free(ung);
    free(kimg);
    free(root);
    return rc;
}

/* hub_util df <path>: the KB free for root in the file system of path. The stock BusyBox has no
 * df (tools/install_kernel6.py checks the room on a freshly rooted stock Hub with it). */
static int run_df(int argc, char **argv) {
    struct statvfs sv;
    if (argc != 2) {
        fprintf(stderr, "usage: hub_util df <path>\n");
        return 2;
    }
    if (statvfs(argv[1], &sv) != 0) {
        perror(argv[1]);
        return 1;
    }
    printf("%llu\n", (unsigned long long)sv.f_bavail * sv.f_frsize / 1024);
    return 0;
}

/* hub_util uimage-name <file>: the name in the uImage header at the start of file (a partition),
 * exit 1 when it has none. The stock BusyBox has no dd: tools/install_kernel6.py sees with it
 * whether the stock system runs under U-Boot-NG ("kernel" starts with it). */
static int run_uimage_name(int argc, char **argv) {
    uint8_t hdr[64];
    if (argc != 2) {
        fprintf(stderr, "usage: hub_util uimage-name <file>\n");
        return 2;
    }
    int fd = open(argv[1], O_RDONLY);
    if (fd < 0) {
        perror(argv[1]);
        return 1;
    }
    ssize_t n = pread(fd, hdr, sizeof(hdr), 0);
    close(fd);
    if (n != (ssize_t)sizeof(hdr) || !ubootng_uimage_len(hdr, sizeof(hdr)))
        return 1;
    printf("%.32s\n", (const char *)hdr + 32);
    return 0;
}

int main(int argc, char **argv) {
    const char *name = get_progname(argv[0]);

    /* Direct dispatch via symlink name */
    if (strcmp(name, "hub_sntp") == 0 || strcmp(name, "sntp") == 0)
        return run_sntp(argc, argv);
    if (strcmp(name, "hub_usbwifi") == 0)
        return usbwifi_main(argc, argv);

    /* Dispatch via subcommand: hub_util <command> [args...] */
    if (argc >= 2) {
        const char *cmd = argv[1];
        if (strcmp(cmd, "sntp") == 0 || strcmp(cmd, "hub_sntp") == 0)
            return run_sntp(argc - 1, argv + 1);
        if (strcmp(cmd, "ota-verify") == 0)
            return run_ota_verify(argc - 1, argv + 1);
        if (strcmp(cmd, "ota-channel") == 0)
            return run_ota_channel();
        if (strcmp(cmd, "flash-image") == 0)
            return run_flash_image(argc - 1, argv + 1);
        if (strcmp(cmd, "restore") == 0)
            return run_restore(argc - 1, argv + 1);
        if (strcmp(cmd, "ubootng-install") == 0)
            return run_ubootng_install(argc - 1, argv + 1);
#ifdef TEST_HARNESS
        if (strcmp(cmd, "test-remount-ro") == 0)
            return restore_remount_ro() == 0 ? 0 : 1;
#endif
        if (strcmp(cmd, "mfg") == 0)
            return run_mfg(argc - 1, argv + 1);
        if (strcmp(cmd, "df") == 0)
            return run_df(argc - 1, argv + 1);
        if (strcmp(cmd, "uimage-name") == 0)
            return run_uimage_name(argc - 1, argv + 1);
        if (strcmp(cmd, "usbhid") == 0)
            return usbhid_relay_main(argc - 1, argv + 1);
        if (strcmp(cmd, "usbwifi") == 0 || strcmp(cmd, "hub_usbwifi") == 0)
            return usbwifi_main(argc - 1, argv + 1);
    }

    fprintf(stderr, "Harmony Hub Multi-Call Utility (hub_util)\n");
    fprintf(stderr, "Usage: %s <command> [args...]\n\n", name);
    fprintf(stderr, "Available commands:\n");
    fprintf(stderr, "  sntp          SNTP time synchronization client\n");
    fprintf(stderr, "  ota-verify    Check a signed OTA manifest and files against it\n");
    fprintf(stderr, "  ota-channel   Print the update channel (and a development build's folder)\n");
    fprintf(stderr, "  flash-image   Write a kernel uImage to the kernel partitions\n");
    fprintf(stderr, "  restore       Write the stock system back from a migration backup (Linux 6.18)\n");
    fprintf(stderr, "  ubootng-install  Install U-Boot-NG, the USB recovery bootloader (Linux 6.18)\n");
    fprintf(stderr, "  mfg skin      Print the factory skin number (115 = Hub Pro 2400)\n");
    fprintf(stderr, "  uimage-name   Print the uImage name at the start of a file or partition\n");
    fprintf(stderr, "  usbhid        Relay the USB HID gadget to hub_util usbwifi (Linux 6.18)\n");
    fprintf(stderr, "  usbwifi       USB Wi-Fi setup: answers the stock usbhid on 127.0.0.1:16716\n");
    return 1;
}
