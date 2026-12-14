#ifndef HARMONY_PLUGIN_STAGE_H
#define HARMONY_PLUGIN_STAGE_H

/* The new tree is a sibling of the installed tree, on the same flash. Reuse a file
 * only at its original relative path and only by linking it, never by moving it.
 * The old tree is the rollback copy. Mutable state lives in plugin-data, outside
 * both trees. The source is an already verified, unpacked package. */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/vfs.h>
#include <linux/magic.h>
#include <unistd.h>

struct plugin_stage {
    char src[512], dst[512], old[512];
    uint64_t copy_bytes;
    uint64_t protected_bytes; /* nonzero only for measured, low-space updates */
    unsigned links;
    int shortfall;
};

static uint64_t free_bytes_at(const char *path) {
    struct statvfs vfs;
    if (statvfs(path, &vfs) || !vfs.f_frsize ||
        vfs.f_bavail > UINT64_MAX / vfs.f_frsize) return 0;
    return (uint64_t)vfs.f_bavail * vfs.f_frsize;
}

/* A replaced executable is often the whole plugin. On JFFS2 the next write
 * can use space actually saved by compression of the previous write. Never
 * budget a compression ratio or count any part of the installed tree as free.
 * Normal installs and updates that already fit avoid the extra syncs. */
#define STAGE_WINDOW (64U * 1024)
#ifndef OVERLAYFS_SUPER_MAGIC
#define OVERLAYFS_SUPER_MAGIC 0x794c7630
#endif
#ifndef PLUGIN_MOUNTINFO_PATH
#define PLUGIN_MOUNTINFO_PATH "/proc/self/mountinfo"
#endif

/* The upper layer of the overlay mount that holds dir, from the mount table: the overlay
 * reports its own f_type, not the upper layer's. On the 6.18 Hub / is an overlay over the
 * JFFS2 data partition (build/kernel6/init.c) and /data is a folder of it. */
static int stage_overlay_upper(const char *dir, char *upper, size_t cap) {
    FILE *f = fopen(PLUGIN_MOUNTINFO_PATH, "r");
    if (!f) return -1;
    char line[1024];
    size_t best = 0;
    int found = -1;
    while (fgets(line, sizeof(line), f)) {
        char mnt[256], type[32];
        const char *sep = strstr(line, " - ");
        if (!sep || sscanf(line, "%*s %*s %*s %*s %255s", mnt) != 1 ||
            sscanf(sep + 3, "%31s", type) != 1 || strcmp(type, "overlay")) continue;
        size_t n = strlen(mnt);
        int under = !strcmp(mnt, "/") || (!strncmp(dir, mnt, n) && (dir[n] == '/' || !dir[n]));
        const char *opt = strstr(sep, "upperdir=");
        if (!under || (n <= best && found == 0) || !opt) continue;
        opt += 9;
        size_t len = strcspn(opt, ", \n");
        if (!len || len >= cap) continue;
        memcpy(upper, opt, len);
        upper[len] = '\0';
        best = n;
        found = 0;
    }
    fclose(f);
    return found;
}

static int stage_window_available(const char *dir) {
    struct statfs fs;
    char upper[256];
    if (statfs(dir, &fs)) return 0;
    if (fs.f_type == OVERLAYFS_SUPER_MAGIC &&
        (stage_overlay_upper(dir, upper, sizeof(upper)) || statfs(upper, &fs))) return 0;
    return fs.f_type == JFFS2_SUPER_MAGIC;
}

static int stage_same_bytes(const char *a, const char *b) {
    FILE *x = fopen(a, "rb");
    FILE *y = x ? fopen(b, "rb") : NULL;
    int equal = 0;
    if (y) {
        unsigned char left[1024], right[1024];
        for (;;) {
            size_t n = fread(left, 1, sizeof(left), x);
            if (fread(right, 1, sizeof(right), y) != n || memcmp(left, right, n)) break;
            if (!n) {
                equal = feof(x) && feof(y) && !ferror(x) && !ferror(y);
                break;
            }
        }
        fclose(y);
    }
    if (x) fclose(x);
    return equal;
}

/* Never open a staged link for writing, even after an unexpected filesystem error. */
static int stage_copy_file(struct plugin_stage *s, off_t size) {
    int in = open(s->src, O_RDONLY | O_NOFOLLOW);
    if (in < 0) return -1;
    int out = open(s->dst, O_WRONLY | O_CREAT | O_EXCL, 0600);
    int rc = -1;
    if (out >= 0) {
        char buf[4096];
        unsigned window = 0;
        while (size > 0) {
            if (s->protected_bytes && !window) {
                window = size > STAGE_WINDOW ? STAGE_WINDOW : (unsigned)size;
                if (free_bytes_at(HARMONY_PLUGINS_DIR) < s->protected_bytes + window) {
                    s->shortfall = 1;
                    break;
                }
            }
            size_t ask = window && window < sizeof(buf) ? window : sizeof(buf);
            ssize_t n = read(in, buf, ask);
            if (n <= 0 || n > size || write(out, buf, n) != n) break;
            size -= n;
            if (window && !(window -= n) && size && fsync(out)) break;
        }
        if (!size && !read(in, buf, 1) && !fchmod(out, 0755) && !fsync(out)) rc = 0;
        if (close(out)) rc = -1;
    }
    close(in);
    return rc;
}

enum stage_pass { STAGE_LINK, STAGE_COPY, STAGE_CHECK };

static int stage_file(struct plugin_stage *s, enum stage_pass pass, int reuse, off_t size) {
    struct stat st;
    if (pass == STAGE_LINK) {
        /* Even a same-sized binary may differ. No links to symlinks, pre-existing
         * aliases, special files or files that would need chmod/chown. If links
         * aren't available, charge the full cost before copying a single byte. */
        if (reuse && !lstat(s->old, &st) && S_ISREG(st.st_mode) && st.st_nlink == 1 &&
            st.st_uid == geteuid() && st.st_gid == getegid() && (st.st_mode & 07777) == 0755 &&
            st.st_size == size && stage_same_bytes(s->src, s->old) && !link(s->old, s->dst)) {
            s->links++;
        } else {
            if ((uint64_t)size > UINT64_MAX - s->copy_bytes) return -1;
            s->copy_bytes += size;
        }
        return 0;
    }
    if (lstat(s->dst, &st))
        return pass == STAGE_COPY && errno == ENOENT ? stage_copy_file(s, size) : -1;
    if (!S_ISREG(st.st_mode) || st.st_size != size || (st.st_mode & 07777) != 0755) return -1;
    /* Recheck shared files after the old process stops. No package may inherit
     * a local edit made between the space check and activation. */
    if (pass == STAGE_CHECK && !stage_same_bytes(s->src, s->dst)) return -1;
    return 0;
}

static int stage_append(char path[512], size_t at, const char *name) {
    size_t n = strlen(name);
    if (at + n + 2 > 512) return -1;
    path[at] = '/';
    memcpy(path + at + 1, name, n + 1);
    return 0;
}

/* Reuse path storage at every depth. Limiting depth bounds open files and stack
 * use even on the 32 MB Hub. Metadata in the package never becomes Hub state. */
static int stage_tree(struct plugin_stage *s, enum stage_pass pass, int reuse, unsigned depth) {
    if (depth > 16) return -1;
    struct stat st;
    if (reuse && (lstat(s->old, &st) || !S_ISDIR(st.st_mode))) reuse = 0;
    if (pass == STAGE_LINK) {
        if (mkdir(s->dst, 0755)) return -1;
    } else if (lstat(s->dst, &st) || !S_ISDIR(st.st_mode)) return -1;
    DIR *d = opendir(s->src);
    if (!d) return -1;
    size_t a = strlen(s->src), b = strlen(s->dst), c = strlen(s->old);
    int rc = 0;
    for (;;) {
        errno = 0;
        struct dirent *de = readdir(d);
        if (!de) { if (errno) rc = -1; break; }
        const char *name = de->d_name;
        if (*name == '.') {
            if (pass == STAGE_LINK && strcmp(name, ".") && strcmp(name, ".."))
                printf("[!] Plugin file %s/%s not installed: names starting with a dot are skipped\n",
                       s->src, name);
            continue;
        }
        if (!depth && !strcmp(name, "disabled")) continue;
        if (stage_append(s->src, a, name) || stage_append(s->dst, b, name) ||
            (reuse && stage_append(s->old, c, name)) || lstat(s->src, &st)) {
            rc = -1;
        } else if (S_ISDIR(st.st_mode)) {
            rc = stage_tree(s, pass, reuse, depth + 1);
        } else if (S_ISREG(st.st_mode) && st.st_size >= 0) {
            rc = stage_file(s, pass, reuse, st.st_size);
        } else rc = -1;
        s->src[a] = s->dst[b] = s->old[c] = '\0';
        if (rc) break;
    }
    closedir(d);
    if (!rc && pass == STAGE_COPY) {
        /* Sync the flash directory, not the input tree on tmpfs. */
        int fd = open(s->dst, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        if (fd < 0) return -1;
        if (fsync(fd) && errno != EINVAL) rc = -1;
        if (close(fd)) rc = -1;
    }
    return rc;
}

static int stage_plan(struct plugin_stage *s, const char *src, const char *dst, const char *old) {
    if (strlen(src) >= sizeof(s->src) || strlen(dst) >= sizeof(s->dst) ||
        (old && strlen(old) >= sizeof(s->old))) return -1;
    memset(s, 0, sizeof(*s));
    strcpy(s->src, src);
    strcpy(s->dst, dst);
    if (old) strcpy(s->old, old);
    return stage_tree(s, STAGE_LINK, old != NULL, 0);
}

#endif
