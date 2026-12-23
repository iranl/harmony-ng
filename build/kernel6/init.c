/*
 * /init built into the Linux 6.18 kernel image of the Hub.
 *
 * Root file system boot (mtd "root" holds an XZ squashfs, build/build_rootfs6.sh):
 *   /rom      the squashfs, read-only (lower layer)
 *   /overlay  mtd:data, JFFS2 (upper layer: /overlay/upper, work dir /overlay/work; /cache is
 *             its cache/ directory, bound there)
 *   /         overlayfs of the two, as the stock kernel's unionfs did (dirs=/mnt/data=rw:/mnt/root=ro)
 *   then      /bin/sh /etc/init.d/rcS (build/kernel6/rc.sh) as PID 1
 * The first boot moves what the data partition holds (the stock union's writable layer) into
 * /overlay/upper.
 *
 * A new root file system waiting in /cache/kernel6/rootfs.sqfs (update.sh, the migration and
 * deploy tools put it there) is written to mtd "root" first, by init itself: static, it needs no
 * C library, while everything else on the Hub links the root file system's shared uClibc-ng.
 * Written, the file goes; refused or failed, it becomes rootfs.sqfs.failed.
 *
 * Fallback boot (the root partition holds no XZ squashfs, or its boot failed): /cache and
 * /mnt/data mounted, /cache/kernel6/busybox sh /cache/kernel6/rc.sh (a static BusyBox: rescue
 * only; /cache/bin/busybox when that copy is missing).
 *
 * Data and cache on a USB stick (build/kernel6/usb_storage.sh, set up by the user): with
 * /cache/kernel6/usb-storage (the stick's UUID) the root file system's usb_storage.sh, chrooted in
 * /rom, brings up USB host mode and mounts the stick, which init moves to /usb. Its data/ is the
 * overlay's upper layer and its cache/ becomes /cache, with the flash's /cache (now /flash) bound
 * over /cache/kernel6: the boot state stays on flash. Without the stick: the flash data and
 * /cache/kernel6/usb-missing, for which rc.sh starts no Harmony-NG (rescue).
 *
 * Flash layout: the stock data and cache partitions are one JFFS2 partition, "data" (10 MB less
 * the 64 KB "state" block at its end). A JFFS2 mount reads the whole partition, so the stock
 * cache file system in its second half must go before the first mount: while "state" does not
 * hold STATE_MAGIC, init erases that half and "state" once, then writes the magic. The install
 * tool (tools/install_kernel6.py) puts what must survive in cache-import/ at the data partition's
 * top (on a stock Hub: /cache-import of the union root); init moves it into cache/ (renames on
 * the same file system), the staged root file system included.
 *
 * Boot from a USB stick (U-Boot-NG's boot_usb, kernel argument harmony.usb=<system>; the USB boot
 * image harmony-hub-usb.uImage, whose initramfs adds a static BusyBox, the USB host and storage
 * drivers and /usb_root.sh): the helper mounts the stick on /usb and its
 * /harmony/<system>/rootfs.sqfs on /rom. The overlay's upper layer is the system's data/upper on
 * the stick, /cache its cache/. Nothing on the flash is mounted or written (U-Boot-NG passes it
 * read-only). The stick missing or not mountable: the Hub restarts, and U-Boot-NG, whose boot count
 * this boot did not reset, boots the flash.
 *
 * Factory reset: with /cache/kernel6/factory-reset present (rc.sh sets it when the Pair button is
 * held at boot) the data partition is erased before anything is mounted from it. The stock
 * firmware's PSKEY files (kernel6/firmware) are put back: they are in no image, and without them
 * the Bluetooth chip never starts again (#602).
 */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <mtd/mtd-user.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "flash_image.h"

#define BUSYBOX "/cache/bin/busybox"
/* the static BusyBox for the fallback boot (rc.sh moves a static /cache/bin/busybox here, the
 * install and deploy tools put one here): once /cache/bin/busybox links to the root file
 * system's (dynamic) one, which the flash initramfs does not have, only this copy runs */
#define RESCUE_BUSYBOX "/cache/kernel6/busybox"
#define RC "/cache/kernel6/rc.sh"
#define RESET_FLAG "/cache/kernel6/factory-reset"
/* the CSR8811 PSKEY files of the stock firmware (/lib/firmware points there), and where they are
 * kept in RAM while a factory reset erases the data partition */
#define PSKEY_DIR "/overlay/upper/kernel6/firmware"
#define PSKEY_DIR_OLD "/overlay/kernel6/firmware"   /* before the first boot moved it to upper/ */
#define PSKEY_KEEP "/tmp/pskeys-keep"
#define PENDING_ROOT "/cache/kernel6/rootfs.sqfs"
/* what tools/install_kernel6.py puts for /cache while the cache partition is still separate (a
 * stock Hub, or one on the old layout): moved into cache/ at the next boot */
#define CACHE_IMPORT "/overlay/cache-import"
#define USB_FLAG "/cache/kernel6/usb-storage"
#define USB_MISSING "/cache/kernel6/usb-missing"
#define STATE_MAGIC "HarmonyNG data+cache 1"
#define OLD_DATA_SIZE 0x500000   /* the stock data partition: the merged one's first half */

static void msg(const char *what, const char *arg, int err) {
    dprintf(2, "init: %s %s%s%s\n", what, arg, err ? ": " : "", err ? strerror(err) : "");
}

static int mnt(const char *src, const char *dst, const char *type, unsigned long flags,
               const char *data) {
    mkdir(dst, 0755);
    if (mount(src, dst, type, flags, data) == 0) return 0;
    msg("cannot mount", dst, errno);
    return -1;
}

/* mtd number of the partition with this name (/proc/mtd), or -1 */
static int mtd_num(const char *name) {
    FILE *f = fopen("/proc/mtd", "r");
    char line[128], want[48];
    int n, found = -1;
    if (!f) return -1;
    snprintf(want, sizeof(want), "\"%s\"", name);
    while (fgets(line, sizeof(line), f))
        if (sscanf(line, "mtd%d:", &n) == 1 && strstr(line, want)) {
            found = n;
            break;
        }
    fclose(f);
    return found;
}

/* erase a partition from offset from to its end (empty JFFS2 there: the next mount starts
 * fresh). 0 when every block was erased. */
static int erase_mtd(const char *name, unsigned int from) {
    char dev[32];
    struct mtd_info_user mi;
    int n = mtd_num(name), fd, rc = 0;
    if (n < 0) return -1;
    snprintf(dev, sizeof(dev), "/dev/mtd%d", n);
    fd = open(dev, O_RDWR);
    if (fd < 0 || ioctl(fd, MEMGETINFO, &mi) != 0) {
        msg("cannot open", dev, errno);
        if (fd >= 0) close(fd);
        return -1;
    }
    for (unsigned int off = from; off < mi.size; off += mi.erasesize) {
        struct erase_info_user ei = { .start = off, .length = mi.erasesize };
        if (ioctl(fd, MEMERASE, &ei) != 0) {
            msg("erase failed:", dev, errno);
            rc = -1;
        }
    }
    close(fd);
    msg("erased", name, 0);
    return rc;
}

/* The stock cache file system in the second half of "data" goes once (see the header). Without
 * a "state" partition (an older device tree) nothing is done. */
static void merge_cache_partition(void) {
    char dev[32], buf[sizeof(STATE_MAGIC) - 1];
    int n = mtd_num("state"), fd;
    if (n < 0 || mtd_num("data") < 0) return;
    snprintf(dev, sizeof(dev), "/dev/mtd%d", n);
    fd = open(dev, O_RDONLY);
    if (fd < 0) return;
    if (read(fd, buf, sizeof(buf)) == (ssize_t)sizeof(buf) && memcmp(buf, STATE_MAGIC, sizeof(buf)) == 0) {
        close(fd);
        return;
    }
    close(fd);
    msg("flash layout:", "erasing the stock cache file system (data and cache become one)", 0);
    if (erase_mtd("data", OLD_DATA_SIZE) != 0 || erase_mtd("state", 0) != 0) return;
    fd = open(dev, O_WRONLY);
    if (fd < 0 || write(fd, STATE_MAGIC, sizeof(buf)) != (ssize_t)sizeof(buf))
        msg("cannot write", dev, errno);
    if (fd >= 0) close(fd);
    sync();
}

/* moves from/ into to/ entry by entry (renames: one file system); an entry both have is
 * replaced, a directory both have is merged */
static void merge_into(const char *from, const char *to) {
    char a[256], b[256];
    struct stat sa, sb;
    struct dirent *e;
    DIR *d = opendir(from);
    if (!d) return;
    mkdir(to, 0755);
    while ((e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        snprintf(a, sizeof(a), "%s/%s", from, e->d_name);
        snprintf(b, sizeof(b), "%s/%s", to, e->d_name);
        if (lstat(b, &sb) == 0) {
            if (lstat(a, &sa) == 0 && S_ISDIR(sa.st_mode) && S_ISDIR(sb.st_mode)) {
                merge_into(a, b);
                continue;
            }
            if (S_ISDIR(sb.st_mode)) {
                msg("not replaced (a directory):", b, 0);
                continue;
            }
            unlink(b);
        }
        if (rename(a, b) != 0) msg("cannot move", a, errno);
    }
    closedir(d);
    if (rmdir(from) != 0) msg("left behind:", from, errno);
}

/* Copies one file whole: written under another name first, so a cut copy never has the real one.
 * 0 when it is there. */
static int copy_file(const char *from, const char *to) {
    char buf[4096], part[520];
    ssize_t n = -1;
    int in = open(from, O_RDONLY), out, ok;
    if (in < 0) return -1;
    snprintf(part, sizeof(part), "%s.new", to);
    out = open(part, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    ok = out >= 0;
    while (ok && (n = read(in, buf, sizeof(buf))) > 0) ok = write(out, buf, n) == n;
    ok = ok && n == 0;
    if (out >= 0 && close(out) != 0) ok = 0;
    close(in);
    if (ok && rename(part, to) == 0) return 0;
    msg("cannot copy", from, errno);
    unlink(part);
    return -1;
}

/* Copies the PSKEY files (*.psr) of one folder into another; returns how many */
static int copy_pskeys(const char *from, const char *to) {
    char a[512], b[512];
    struct dirent *e;
    int count = 0;
    DIR *d = opendir(from);
    if (!d) return 0;
    while ((e = readdir(d))) {
        size_t len = strlen(e->d_name);
        if (len < 5 || strcmp(e->d_name + len - 4, ".psr") != 0) continue;
        mkdir(to, 0755);
        snprintf(a, sizeof(a), "%s/%s", from, e->d_name);
        snprintf(b, sizeof(b), "%s/%s", to, e->d_name);
        if (copy_file(a, b) == 0) count++;
    }
    closedir(d);
    return count;
}

/* A factory reset: wipe() erases and mounts the data partition again (0 when it is mounted), the
 * PSKEY files of dir (else of old_dir) are in RAM (keep) meanwhile and go back into dir, which
 * is made again with its parent folders. */
static void reset_keeping_pskeys(const char *dir, const char *old_dir, const char *keep, int (*wipe)(void)) {
    char path[256];
    int kept = copy_pskeys(dir, keep);
    if (kept == 0) kept = copy_pskeys(old_dir, keep);
    if (wipe() != 0 || kept == 0) return;
    for (size_t i = 1; dir[i] && i < sizeof(path); i++) {
        if (dir[i] != '/') continue;
        snprintf(path, sizeof(path), "%.*s", (int)i, dir);
        mkdir(path, 0755);
    }
    if (copy_pskeys(keep, dir) != kept)
        msg("factory reset:", "not every Bluetooth PSKEY file could be kept", 0);
    sync();
}

/* the data partition on /overlay, its cache/ bound on /cache */
static int mount_flash(void) {
    if (mnt("mtd:data", "/overlay", "jffs2", 0, NULL) != 0) return -1;
    mkdir("/overlay/cache", 0755);
    return mnt("/overlay/cache", "/cache", NULL, MS_BIND, NULL);
}

static int wipe_data(void) {
    msg("factory reset:", "erasing the data partition", 0);
    umount("/cache");
    umount("/overlay");
    erase_mtd("data", 0);
    return mount_flash();
}

/* the root partition holds a squashfs with XZ compression (ours, not the stock LZMA root) */
static int our_root(int n) {
    char dev[32];
    unsigned char sb[22];
    int fd, ok;
    snprintf(dev, sizeof(dev), "/dev/mtd%d", n);
    fd = open(dev, O_RDONLY);
    if (fd < 0) return 0;
    ok = read(fd, sb, sizeof(sb)) == (ssize_t)sizeof(sb) && memcmp(sb, "hsqs", 4) == 0 &&
         sb[20] == 4 && sb[21] == 0;   /* compression id 4 = XZ, little endian */
    close(fd);
    return ok;
}

/* writes a staged root file system (an XZ squashfs that fits) to mtd "root", block by block with
 * read-back. An image that is not valid is set aside (.failed); a flash error keeps it for the
 * next boot (block 0 is erased first, so the half-written root is not mounted meanwhile: the
 * fallback boot runs) */
/* The kernel a staged root goes with: pending.kernel holds the data CRC of its uImage header
 * (8 hex digits; written by update.sh, tools/install_kernel6.py and hub_util ubootng-install). A
 * root staged by an update that was cut in the kernel write, after which another release's kernel
 * and root were written (the installer app's repair), belongs to no kernel in flash: it is dropped,
 * never written under the wrong kernel. 1: write it (no tag, or the tag matches, or the kernel
 * cannot be read); 0: drop it. */
static int kernel_tag_matches(const char *tag, const uint8_t *hdr, int hlen) {
    char have[16];
    if (strlen(tag) < 8 || hlen < 64 || hdr[0] != 0x27 || hdr[1] != 0x05 || hdr[2] != 0x19 || hdr[3] != 0x56)
        return 1;   /* no tag, or no uImage in flash: nothing to compare, written as before */
    snprintf(have, sizeof(have), "%02x%02x%02x%02x", hdr[24], hdr[25], hdr[26], hdr[27]);
    return strncmp(have, tag, 8) == 0;
}

static int pending_root_matches(const char *tagfile) {
    char tag[16] = "", dev[32];
    uint8_t hdr[64];
    int fd = open(tagfile, O_RDONLY), n;
    if (fd < 0) return 1;
    n = read(fd, tag, sizeof(tag) - 1);
    close(fd);
    if (n < 8) return 1;
    tag[8] = '\0';
    snprintf(dev, sizeof(dev), "/dev/mtd%d", mtd_num("kernel"));
    if (mtd_num("kernel") < 0 || (fd = open(dev, O_RDONLY)) < 0) return 1;
    n = read(fd, hdr, sizeof(hdr));
    close(fd);
    return kernel_tag_matches(tag, hdr, n);
}

static void write_pending_root(const char *pending) {
    char dev[32], err[128] = "";
    struct mtd_info_user mi;
    struct flash_part part;
    struct stat st;
    uint8_t *img = NULL;
    int n = mtd_num("root"), fd = -1, mfd = -1, written = 0, ok = 0, flash_error = 0;

    char tagfile[96];
    snprintf(tagfile, sizeof(tagfile), "%s.kernel", pending);
    if (stat(pending, &st) != 0) {
        unlink(tagfile);   /* a tag left by a root that is gone would drop the next one */
        return;
    }
    if (!pending_root_matches(tagfile)) {
        msg("staged root file system dropped: it belongs to another kernel than the one in flash", pending, 0);
        unlink(pending);
        unlink(tagfile);
        sync();
        return;
    }
    msg("writing", pending, 0);
    snprintf(dev, sizeof(dev), "/dev/mtd%d", n);
    if (n < 0 || (mfd = open(dev, O_RDWR)) < 0 || ioctl(mfd, MEMGETINFO, &mi) != 0) {
        snprintf(err, sizeof(err), "no root partition");
    } else if ((uint32_t)st.st_size > mi.size) {
        snprintf(err, sizeof(err), "larger than the root partition");
    } else if (!(img = malloc(st.st_size)) || (fd = open(pending, O_RDONLY)) < 0 ||
               read(fd, img, st.st_size) != st.st_size) {
        snprintf(err, sizeof(err), "cannot read it");
    } else if (squashfs_check(img, st.st_size, SQUASHFS_XZ, err, sizeof(err)) == 0) {
        part.fd = mfd;
        part.size = mi.size;
        part.erasesize = mi.erasesize;
        /* a flash error may pass (blocks that match are skipped): three tries in this boot */
        int total = 0;
        for (int t = 0; t < 3 && !ok; t++) {
            ok = flash_write_image(&part, 1, &flash_mtd_ops, img, st.st_size, &written, err, sizeof(err)) == 0;
            total += written;
        }
        written = total;
        flash_error = !ok;
    }
    if (fd >= 0) close(fd);
    if (mfd >= 0) close(mfd);
    free(img);
    if (ok) {
        unlink(pending);
        unlink(tagfile);
        dprintf(2, "init: root file system written (%d blocks)\n", written);
    } else if (flash_error) {
        msg("root file system not written (kept for the next boot):", err, 0);
    } else {
        char failed[96];
        snprintf(failed, sizeof(failed), "%s.failed", pending);
        rename(pending, failed);
        msg("root file system not written:", err, 0);
    }
    sync();
}

/* first boot of the root file system: the data partition still has the stock union layout
 * (data/, etc/, ... at its top): all of it goes to upper/ (renames, no copy) */
/* name (absolute, or relative to dir) exists in the upper layer or in /rom */
static int link_target_exists(const char *upper, const char *dir, const char *target) {
    char p[512];
    struct stat st;
    if (target[0] == '/') {
        snprintf(p, sizeof(p), "%s%s", upper, target);
        if (stat(p, &st) == 0) return 1;
        snprintf(p, sizeof(p), "/rom%s", target);
    } else {
        snprintf(p, sizeof(p), "%s/%s/%s", upper, dir, target);
        if (stat(p, &st) == 0) return 1;
        snprintf(p, sizeof(p), "/rom/%s/%s", dir, target);
    }
    return stat(p, &st) == 0;
}

/* The system directories belong to the root file system: in the upper layer (not mounted yet)
 * an entry the root file system also has goes (stock-era copies, whiteouts that hide its
 * programs), and so does a link that points nowhere (stock links to /data/dropbearmulti).
 * What Harmony-NG adds there (its /usr/sbin/dropbear wrapper) stays. */
static void clean_system_dir(const char *upper, const char *rel) {
    char path[512], low[512], target[256], sub[512];
    struct stat st;
    snprintf(path, sizeof(path), "%s/%s", upper, rel);
    DIR *d = opendir(path);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.' && (!e->d_name[1] || (e->d_name[1] == '.' && !e->d_name[2])))
            continue;
        snprintf(path, sizeof(path), "%s/%s/%s", upper, rel, e->d_name);
        snprintf(low, sizeof(low), "/rom/%s/%s", rel, e->d_name);
        if (lstat(path, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            snprintf(sub, sizeof(sub), "%s/%s", rel, e->d_name);
            clean_system_dir(upper, sub);
            continue;
        }
        int drop = lstat(low, &(struct stat){0}) == 0;
        if (!drop && S_ISLNK(st.st_mode)) {
            ssize_t n = readlink(path, target, sizeof(target) - 1);
            if (n > 0) {
                target[n] = 0;
                drop = !link_target_exists(upper, rel, target);
            }
        }
        if (!drop && S_ISCHR(st.st_mode) && st.st_rdev == 0) drop = 1;   /* lone whiteout */
        if (drop && unlink(path) == 0) msg("removed", path, 0);
    }
    closedir(d);
}

static void clean_system_dirs(const char *upper) {
    static const char *const dirs[] = { "bin", "sbin", "usr/bin", "usr/sbin", "lib/modules" };
    for (int i = 0; i < 5; i++)
        clean_system_dir(upper, dirs[i]);
}

static void migrate_data(void) {
    DIR *d = opendir("/overlay");
    struct dirent *e;
    char from[300], to[300];
    if (!d) return;
    mkdir("/overlay/upper", 0755);
    while ((e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..") || !strcmp(e->d_name, "upper") ||
            !strcmp(e->d_name, "work") || !strcmp(e->d_name, "cache"))
            continue;
        snprintf(from, sizeof(from), "/overlay/%s", e->d_name);
        snprintf(to, sizeof(to), "/overlay/upper/%s", e->d_name);
        if (rename(from, to) != 0) msg("cannot move", from, errno);
    }
    closedir(d);
}

static void move_mount(const char *from, const char *to) {
    mkdir(to, 0755);
    if (mount(from, to, NULL, MS_MOVE, NULL) != 0) msg("cannot move mount", from, errno);
}

/* the stick of USB_FLAG on /usb, through usb_storage.sh boot chrooted in /rom (its BusyBox,
 * modprobe and drivers): 0 when it is there, -1 when not. The flash's /cache is bound there too:
 * the drivers are a kernel module package in /cache/kernel6/pkg (docs/KERNEL_PACKAGES.md), and
 * usb_storage.sh notes a missing package in /cache/kernel6 (usb-pkg-missing). */
static int usb_storage(void) {
    static char *const env[] = { "PATH=/usr/sbin:/usr/bin:/sbin:/bin", NULL };
    const char *binds[] = { "/proc", "/sys", "/dev", "/cache" };
    enum { NBINDS = sizeof(binds) / sizeof(binds[0]) };
    char uuid[64] = "", dst[16];
    int st = -1, fd;
    pid_t pid;

    fd = open(USB_FLAG, O_RDONLY);
    if (fd >= 0) {
        ssize_t n = read(fd, uuid, sizeof(uuid) - 1);
        uuid[n > 0 ? n : 0] = 0;
        close(fd);
    }
    uuid[strcspn(uuid, "\r\n")] = 0;
    if (!uuid[0]) return -1;
    for (int i = 0; i < NBINDS; i++) {
        snprintf(dst, sizeof(dst), "/rom%s", binds[i]);
        if (mount(binds[i], dst, NULL, MS_BIND, NULL) != 0) msg("cannot bind", dst, errno);
    }
    pid = fork();
    if (pid == 0) {
        if (chroot("/rom") == 0 && chdir("/") == 0)
            execle("/bin/sh", "sh", "/usr/lib/kernel6/usb_storage.sh", "boot", uuid, (char *)NULL, env);
        _exit(127);
    }
    if (pid > 0) waitpid(pid, &st, 0);
    for (int i = NBINDS - 1; i >= 0; i--) {
        snprintf(dst, sizeof(dst), "/rom%s", binds[i]);
        umount2(dst, MNT_DETACH);
    }
    if (pid < 0 || !WIFEXITED(st) || WEXITSTATUS(st) != 0) {
        msg("USB storage:", "the stick is not there, rescue boot from the flash", 0);
        return -1;
    }
    move_mount("/rom/mnt", "/usb");
    return 0;
}

#ifndef HARMONY_RECOVERY_RAM
/* the system U-Boot-NG booted from a USB stick (harmony.usb=<system>), or "" */
static void usb_system(char *sys, size_t len) {
    char line[1024];
    const char *p;
    int fd = open("/proc/cmdline", O_RDONLY);
    ssize_t n = fd >= 0 ? read(fd, line, sizeof(line) - 1) : -1;
    if (fd >= 0) close(fd);
    sys[0] = 0;
    line[n > 0 ? n : 0] = 0;
    for (p = line; (p = strstr(p, "harmony.usb=")); p++) {
        if (p != line && p[-1] != ' ') continue;
        p += strlen("harmony.usb=");
        snprintf(sys, len, "%.*s", (int)strcspn(p, " \n"), p);
        return;
    }
}

/* the root of the USB stick's system (usb_root.sh), switched to: returns only when it failed */
static void usb_root_boot(const char *sys) {
    static char *const env[] = { "PATH=/bin:/sbin", NULL };
    char upper[160], layers[400], cache[160];
    int st = -1;
    pid_t pid = fork();
    if (pid == 0) {
        execle("/bin/busybox", "sh", "/usb_root.sh", sys, (char *)NULL, env);
        _exit(127);
    }
    if (pid > 0) waitpid(pid, &st, 0);
    if (pid < 0 || !WIFEXITED(st) || WEXITSTATUS(st) != 0) {
        msg("USB boot:", "the system is not on a USB stick", 0);
        return;
    }
    snprintf(upper, sizeof(upper), "/usb/harmony/%s/data/upper", sys);
    snprintf(layers, sizeof(layers), "lowerdir=/rom,upperdir=%s,workdir=/usb/harmony/%s/data/work",
             upper, sys);
    snprintf(cache, sizeof(cache), "/usb/harmony/%s/cache", sys);
    clean_system_dirs(upper);
    if (mnt("overlay", "/newroot", "overlay", 0, layers) != 0 ||
        mount(cache, "/cache", NULL, MS_BIND, NULL) != 0) {
        msg("USB boot:", "cannot mount the root", errno);
        return;
    }
    move_mount("/usb", "/newroot/usb");
    move_mount("/rom", "/newroot/rom");
    move_mount("/cache", "/newroot/cache");
    move_mount("/dev", "/newroot/dev");
    move_mount("/proc", "/newroot/proc");
    move_mount("/sys", "/newroot/sys");
    move_mount("/tmp", "/newroot/tmp");
    if (chdir("/newroot") != 0 || mount(".", "/", NULL, MS_MOVE, NULL) != 0 || chroot(".") != 0 ||
        chdir("/") != 0) {
        msg("cannot switch to", "/newroot", errno);
        return;
    }
    execl("/bin/sh", "sh", "/etc/init.d/rcS", (char *)NULL);
    msg("cannot run", "/etc/init.d/rcS", errno);
}
#endif

static int root_boot(int root_mtd) {
    char dev[32];
    struct stat st;
    snprintf(dev, sizeof(dev), "/dev/mtdblock%d", root_mtd);
    const char *layers = "lowerdir=/rom,upperdir=/overlay/upper,workdir=/overlay/work";
    int usb = -1;
    if (mnt(dev, "/rom", "squashfs", MS_RDONLY, NULL) != 0) return -1;
    if (access(USB_FLAG, F_OK) == 0) {
        usb = usb_storage();
        if (usb == 0) {
            unlink(USB_MISSING);
        } else {
            int fd = open(USB_MISSING, O_WRONLY | O_CREAT, 0644);
            if (fd >= 0) close(fd);
        }
        sync();
    }
    if (usb == 0) {
        layers = "lowerdir=/rom,upperdir=/usb/data/upper,workdir=/usb/data/work";
        clean_system_dirs("/usb/data/upper");
    } else {
        if (stat("/overlay/upper", &st) != 0) migrate_data();
        mkdir("/overlay/upper", 0755);
        mkdir("/overlay/work", 0755);
        clean_system_dirs("/overlay/upper");
    }
    if (mnt("overlay", "/newroot", "overlay", 0, layers) != 0) {
        /* the fallback boot keeps /overlay and /cache */
        if (usb == 0) umount("/usb");
        umount("/rom");
        return -1;
    }
    if (usb == 0) {
        /* the stick's cache/ is /cache, the flash's boot state stays at /cache/kernel6; the
         * flash data partition is /flash */
        umount("/cache");
        mkdir("/usb/cache/kernel6", 0755);
        mkdir("/overlay/cache/kernel6", 0755);
        if (mount("/usb/cache", "/cache", NULL, MS_BIND, NULL) != 0 ||
            mount("/overlay/cache/kernel6", "/cache/kernel6", NULL, MS_BIND, NULL) != 0)
            msg("cannot bind", "/cache", errno);
        move_mount("/usb", "/newroot/usb");
        move_mount("/overlay", "/newroot/flash");
    } else {
        move_mount("/overlay", "/newroot/overlay");
    }
    move_mount("/rom", "/newroot/rom");
    move_mount("/cache", "/newroot/cache");
    move_mount("/dev", "/newroot/dev");
    move_mount("/proc", "/newroot/proc");
    move_mount("/sys", "/newroot/sys");
    move_mount("/tmp", "/newroot/tmp");
    /* switch_root: the new root becomes /, the initramfs stays behind (a few KB) */
    if (chdir("/newroot") != 0 || mount(".", "/", NULL, MS_MOVE, NULL) != 0 || chroot(".") != 0 ||
        chdir("/") != 0) {
        msg("cannot switch to", "/newroot", errno);
        return -1;
    }
    execl("/bin/sh", "sh", "/etc/init.d/rcS", (char *)NULL);
    msg("cannot run", "/etc/init.d/rcS", errno);
    return -1;
}

int main(void) {
    int fd, root_mtd;

    mnt("proc", "/proc", "proc", 0, NULL);
    mnt("sys", "/sys", "sysfs", 0, NULL);
    mnt("dev", "/dev", "devtmpfs", 0, NULL);
    mnt("tmp", "/tmp", "tmpfs", 0, NULL);

    fd = open("/dev/console", O_RDWR);
    if (fd >= 0) {
        dup2(fd, 0);
        dup2(fd, 1);
        dup2(fd, 2);
        if (fd > 2) close(fd);
    }

#ifndef HARMONY_RECOVERY_RAM
    {
        char sys[64];
        usb_system(sys, sizeof(sys));
        if (sys[0]) {
            usb_root_boot(sys);   /* returns only when it failed: never the flash's data */
            sync();
            reboot(RB_AUTOBOOT);
            for (;;)
                pause();
        }
    }
#endif
    merge_cache_partition();
#ifdef HARMONY_RECOVERY_RAM
    /* Emergency RAM-booted recovery (tools/uboot_mm_load.py): keep flash data/+cache mounted at
     * /mnt/data and /cache, and hand off to /recovery.sh (USB gadget network + Dropbear SSH)
     * without touching mtd "root" or switching root. */
    if (mount_flash() == 0) {
        if (access(CACHE_IMPORT, F_OK) == 0) {
            merge_into(CACHE_IMPORT, "/overlay/cache");
            sync();
        }
        mkdir("/mnt", 0755);
        move_mount("/overlay", "/mnt/data");
    } else {
        msg("recovery:", "flash data partition unavailable; continuing with RAM /cache", 0);
    }
    execl("/bin/sh", "sh", "/recovery.sh", (char *)NULL);
    msg("cannot run", "/recovery.sh", errno);
    execl("/bin/sh", "sh", (char *)NULL);
    for (;;)
        pause();
#endif
    mount_flash();
    if (access(CACHE_IMPORT, F_OK) == 0) {
        merge_into(CACHE_IMPORT, "/overlay/cache");
        sync();
    }
    if (access(RESET_FLAG, F_OK) == 0)
        reset_keeping_pskeys(PSKEY_DIR, PSKEY_DIR_OLD, PSKEY_KEEP, wipe_data);

#ifdef HARMONY_RECOVERY_SERIAL
    /* recovery build (RAM boot over U-Boot): keep the serial console, Bluetooth stays off it */
    {
        int sfd = open("/cache/kernel6/serial-console", O_WRONLY | O_CREAT, 0644);
        if (sfd >= 0) close(sfd);
        sync();
    }
#endif
    write_pending_root(PENDING_ROOT);
    /* Harmony-NG's /cache/bin (first in PATH) may hold applet links of a BusyBox named modprobe
     * or depmod: they would hide the system's /sbin/modprobe, which follows modules.dep */
    {
        static const char *const shadow[] = { "/cache/bin/modprobe", "/cache/bin/depmod" };
        struct stat ls;
        for (int i = 0; i < 2; i++)
            if (lstat(shadow[i], &ls) == 0 && S_ISLNK(ls.st_mode)) unlink(shadow[i]);
    }
    root_mtd = mtd_num("root");
    if (root_mtd >= 0 && our_root(root_mtd) && root_boot(root_mtd) == 0)
        return 0;   /* not reached: rcS runs */

    /* fallback boot: the data partition at /mnt/data (/cache stays its cache/) */
    mkdir("/mnt", 0755);
    move_mount("/overlay", "/mnt/data");
    fd = open("/proc/sys/kernel/modprobe", O_WRONLY);
    if (fd >= 0) {
        if (write(fd, "/bin/modprobe\n", 14) < 0) msg("cannot set", "modprobe path", errno);
        close(fd);
    }
    {
        static const char *const shells[] = { RESCUE_BUSYBOX, BUSYBOX };
        if (access(RC, R_OK) != 0) msg("missing", RC, errno);
        for (int i = 0; i < 2; i++) {
            if (access(RC, R_OK) == 0) execl(shells[i], "sh", RC, (char *)NULL);
            else execl(shells[i], "sh", (char *)NULL);
            msg("cannot run", shells[i], errno);
        }
    }
    for (;;)
        pause();
}
