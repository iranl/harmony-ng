#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dlfcn.h>
#include <dirent.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <time.h>
#include <stdarg.h>
#include <pthread.h>
#include <poll.h>
#include <signal.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <sys/inotify.h>
#include <dirent.h>
#include <sys/statvfs.h>

#define DEFAULT_MOCK_DIR "/tmp/harmony_mock"

static int (*real_open)(const char *pathname, int flags, ...) = NULL;
static int (*real_open64)(const char *pathname, int flags, ...) = NULL;
static int (*real_close)(int fd) = NULL;
static ssize_t (*real_read)(int fd, void *buf, size_t count) = NULL;
static int (*real_ioctl)(int fd, unsigned long request, ...) = NULL;
static void *(*real_mmap)(void *addr, size_t length, int prot, int flags, int fd, off_t offset) = NULL;
static FILE *(*real_fopen)(const char *path, const char *mode) = NULL;
static FILE *(*real_fopen64)(const char *path, const char *mode) = NULL;
static int (*real_unlink)(const char *pathname) = NULL;
static int (*real_stat)(const char *pathname, struct stat *st) = NULL;
static int (*real_rename)(const char *oldpath, const char *newpath) = NULL;
static int (*real_xstat)(int ver, const char *pathname, struct stat *st) = NULL;
static int (*real_access)(const char *pathname, int mode) = NULL;

static int g_fb_mock_fd = -1;
static int g_touch_mock_fd = -1;
static int g_btn_mock_fd = -1;
static int g_gyro_mock_fd = -1;
static int g_rf_mock_fd = -1;
/* /dev/i2s opened read-only = the Hub's IR receiver: <mock dir>/i2s_rx holds the bitstream a test
 * wrote (the receiver line is active low, so idle bytes are 0xFF). A missing file fails like a Hub
 * without the device. Write-only opens (IR sends) are not touched. */
static int g_i2s_rx_mock_fd = -1;
static int g_i2s_tx_mock_fd = -1;   /* write-only /dev/i2s: <mock>/i2s_tx, ioctls succeed */
static off_t g_i2s_tx_played = 0;   /* the size of <mock>/i2s_tx at the open or the start ioctl before */

/* Looked up once for the whole process. Threads that call an interposed function at the same
 * time used to see real_open already set while real_read was still NULL (the old check tested
 * real_open only) and called a NULL pointer: an occasional crash in tests that start threads. */
static pthread_once_t s_real_once = PTHREAD_ONCE_INIT;

static void lookup_real_functions(void) {
    real_open = dlsym(RTLD_NEXT, "open");
    real_open64 = dlsym(RTLD_NEXT, "open64");
    real_close = dlsym(RTLD_NEXT, "close");
    real_read = dlsym(RTLD_NEXT, "read");
    real_ioctl = dlsym(RTLD_NEXT, "ioctl");
    real_mmap = dlsym(RTLD_NEXT, "mmap");
    real_fopen = dlsym(RTLD_NEXT, "fopen");
    real_fopen64 = dlsym(RTLD_NEXT, "fopen64");
    real_unlink = dlsym(RTLD_NEXT, "unlink");
    real_stat = dlsym(RTLD_NEXT, "stat");
    real_rename = dlsym(RTLD_NEXT, "rename");
    real_xstat = dlsym(RTLD_NEXT, "__xstat");
    real_access = dlsym(RTLD_NEXT, "access");
    if (!real_open64) real_open64 = real_open;
    if (!real_fopen64) real_fopen64 = real_fopen;
}

static void init_real_functions(void) {
    pthread_once(&s_real_once, lookup_real_functions);
}

static const char *get_mock_dir(void) {
    const char *d = getenv("HARMONY_MOCK_DIR");
    return (d && d[0]) ? d : DEFAULT_MOCK_DIR;
}

static void ensure_mock_dirs(void) {
    const char *md = get_mock_dir();
    char path[512];
    snprintf(path, sizeof(path), "%s", md);
    mkdir(path, 0777);
    snprintf(path, sizeof(path), "%s/sysfs", md);
    mkdir(path, 0777);
}

static int open_unix_socket(const char *sock_path) {
    int s = socket(AF_UNIX, SOCK_STREAM, 0);
    if (s < 0) return -1;
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, sock_path, sizeof(addr.sun_path) - 1);
    if (connect(s, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        close(s);
        return -1;
    }
    return s;
}

static const char *resolve_mock_path(const char *pathname, char *resolved, size_t max_len, int *out_special_type) {
    *out_special_type = 0;
    if (!pathname) return pathname;

    const char *md = get_mock_dir();

    /* 1. RF SPI Device */
    if (strcmp(pathname, "/dev/rfspi") == 0) {
        *out_special_type = 1; /* Special RF handling */
        const char *role = getenv("HARMONY_MOCK_ROLE");
        if (role && (strcmp(role, "remote") == 0 || strcmp(role, "elite") == 0)) {
            snprintf(resolved, max_len, "%s/remote_rf.sock", md);
        } else {
            snprintf(resolved, max_len, "%s/hub_rf.sock", md);
        }
        return resolved;
    }

    /* 2. Framebuffer Device */
    if (strcmp(pathname, "/dev/fb0") == 0) {
        *out_special_type = 2;
        snprintf(resolved, max_len, "%s/fb0", md);
        return resolved;
    }

    /* 3. Input Devices */
    if (strcmp(pathname, "/dev/input/event0") == 0) {
        *out_special_type = 3; /* Buttons */
        snprintf(resolved, max_len, "%s/btn_pipe", md);
        return resolved;
    }
    if (strcmp(pathname, "/dev/input/event1") == 0) {
        *out_special_type = 4; /* Gyro */
        snprintf(resolved, max_len, "%s/gyro_pipe", md);
        return resolved;
    }
    if (strcmp(pathname, "/dev/input/event2") == 0 ||
        strcmp(pathname, "/dev/input/touchscreen0") == 0) {
        *out_special_type = 5; /* Touchscreen */
        snprintf(resolved, max_len, "%s/touch_pipe", md);
        return resolved;
    }

    /* 4. IR Blaster Node */
    if (strcmp(pathname, "/dev/harmony_ir") == 0 || strcmp(pathname, "/dev/lirc0") == 0) {
        *out_special_type = 6;
        snprintf(resolved, max_len, "%s/ir_blaster.log", md);
        return resolved;
    }

    /* 4a. The remote's haptic driver: each write is appended to a log */
    if (strcmp(pathname, "/dev/drv2605") == 0) {
        *out_special_type = 7;
        snprintf(resolved, max_len, "%s/haptic.log", md);
        return resolved;
    }

    /* 4b. hub_btstack's key pipe: under the mock root when one is set, so a test reads what
     * hub_daemon hands over and no pipe of the host is touched */
    if (strcmp(pathname, "/tmp/bthid_input") == 0 && getenv("HARMONY_MOCK_DIR") != NULL) {
        snprintf(resolved, max_len, "%s/bthid_input", md);
        return resolved;
    }
    /* 4c. The orchestrator's switch state files, only for a test that asks: the daemon tests
     * read the real ones */
    if (getenv("HARMONY_MOCK_ACTIVITY_FILES") != NULL &&
        (strcmp(pathname, "/tmp/activity_state") == 0 || strcmp(pathname, "/tmp/activity_target") == 0 ||
         strcmp(pathname, "/tmp/activity_step") == 0)) {
        snprintf(resolved, max_len, "%s/%s", md, pathname + 5);
        return resolved;
    }
    /* and hub_daemon's Bluetooth send log (debug logging) */
    if (strcmp(pathname, "/tmp/bt_sent.log") == 0 && getenv("HARMONY_MOCK_DIR") != NULL) {
        snprintf(resolved, max_len, "%s/bt_sent.log", md);
        return resolved;
    }

    /* 5. Sysfs Power, Backlight, Display */
    if (strcmp(pathname, "/sys/class/graphics/fb0/blank") == 0) {
        snprintf(resolved, max_len, "%s/sysfs/fb0_blank", md);
        return resolved;
    }
    if (strstr(pathname, "/sys/class/backlight/") != NULL) {
        snprintf(resolved, max_len, "%s/sysfs/backlight", md);
        return resolved;
    }
    if (strstr(pathname, "/sys/class/leds/") != NULL) {
        snprintf(resolved, max_len, "%s/sysfs/leds", md);
        return resolved;
    }
    if (strstr(pathname, "/powersource") != NULL) {
        snprintf(resolved, max_len, "%s/sysfs/powersource", md);
        return resolved;
    }
    if (strstr(pathname, "/vbat") != NULL) {
        snprintf(resolved, max_len, "%s/sysfs/vbat", md);
        return resolved;
    }
    if (strstr(pathname, "/charger") != NULL) {
        snprintf(resolved, max_len, "%s/sysfs/charger", md);
        return resolved;
    }
    if (strstr(pathname, "/xyz") != NULL) {
        snprintf(resolved, max_len, "%s/sysfs/gyro_xyz", md);
        return resolved;
    }
    if (strcmp(pathname, "/sys/power/state") == 0) {
        snprintf(resolved, max_len, "%s/sysfs/power_state", md);
        return resolved;
    }
    if (strstr(pathname, "/wakeup_event") != NULL) {
        snprintf(resolved, max_len, "%s/sysfs/wakeup_event", md);
        return resolved;
    }
    if (strstr(pathname, "/wakeup") != NULL) {
        snprintf(resolved, max_len, "%s/sysfs/wakeup", md);
        return resolved;
    }
    if (strstr(pathname, "/time") != NULL && strstr(pathname, "/sys/bus/i2c/") != NULL) {
        snprintf(resolved, max_len, "%s/sysfs/rtc_time", md);
        return resolved;
    }
    if (strstr(pathname, "/cpufreq/") != NULL) {
        snprintf(resolved, max_len, "%s/sysfs/cpufreq", md);
        return resolved;
    }

    /* 6. Virtualize the /data/ and /cache/ directories: always when a mock root is set, otherwise when the
     * physical directory is not writable (a host with a writable dir must never be touched) */
    if (strncmp(pathname, "/data/", 6) == 0 &&
        (getenv("HARMONY_MOCK_DIR") != NULL || access("/data", W_OK) != 0)) {
        snprintf(resolved, max_len, "%s/data/%s", md, pathname + 6);
        char dtmp[512];
        snprintf(dtmp, sizeof(dtmp), "%s/data", md);
        mkdir(dtmp, 0777);
        snprintf(dtmp, sizeof(dtmp), "%s/data/harmony", md);
        mkdir(dtmp, 0777);
        return resolved;
    }
    if (strncmp(pathname, "/cache/", 7) == 0 &&
        (getenv("HARMONY_MOCK_DIR") != NULL || access("/cache", W_OK) != 0)) {
        snprintf(resolved, max_len, "%s/cache/%s", md, pathname + 7);
        char dtmp[512];
        snprintf(dtmp, sizeof(dtmp), "%s/cache", md);
        mkdir(dtmp, 0777);
        return resolved;
    }

    return pathname;
}

/* stat() of a virtualized /data or /cache path (hub_daemon's state watcher polls config file mtimes).
 * glibc >= 2.33 exports stat as a real symbol; older ones route it through __xstat. */
static int mock_stat_impl(const char *pathname, struct stat *st, int ver) {
    init_real_functions();
    char resolved[512];
    int special_type = 0;
    const char *target = pathname;
    if (pathname && (strncmp(pathname, "/data/", 6) == 0 || strncmp(pathname, "/cache/", 7) == 0)) {
        target = resolve_mock_path(pathname, resolved, sizeof(resolved), &special_type);
    }
    if (real_stat) return real_stat(target, st);
    if (real_xstat) return real_xstat(ver, target, st);
    errno = ENOSYS;
    return -1;
}

/* rename() of virtualized /data or /cache paths (atomic config writes: write .tmp, rename over) */
int rename(const char *oldpath, const char *newpath) {
    init_real_functions();
    char r1[512], r2[512];
    int sp = 0;
    const char *o = oldpath, *n = newpath;
    if (oldpath && (strncmp(oldpath, "/data/", 6) == 0 || strncmp(oldpath, "/cache/", 7) == 0)) o = resolve_mock_path(oldpath, r1, sizeof(r1), &sp);
    if (newpath && (strncmp(newpath, "/data/", 6) == 0 || strncmp(newpath, "/cache/", 7) == 0)) n = resolve_mock_path(newpath, r2, sizeof(r2), &sp);
    if (!real_rename) {
        errno = ENOSYS;
        return -1;
    }
    return real_rename(o, n);
}

int stat(const char *pathname, struct stat *st) {
    return mock_stat_impl(pathname, st, 1);
}

int __xstat(int ver, const char *pathname, struct stat *st) {
    return mock_stat_impl(pathname, st, ver);
}

/* lstat() of virtualized /data or /cache paths: the real lstat, so a link is seen as a link.
 * glibc >= 2.33 exports lstat as a real symbol; older ones use __lxstat. */
static int mock_lstat_impl(const char *pathname, struct stat *st, int ver) {
    static int (*real_lstat)(const char *, struct stat *) = NULL;
    static int (*real_lxstat)(int, const char *, struct stat *) = NULL;
    if (!real_lstat && !real_lxstat) {
        real_lstat = dlsym(RTLD_NEXT, "lstat");
        real_lxstat = dlsym(RTLD_NEXT, "__lxstat");
    }
    char resolved[512];
    int special_type = 0;
    const char *target = pathname;
    if (pathname && (strncmp(pathname, "/data/", 6) == 0 || strncmp(pathname, "/cache/", 7) == 0)) {
        target = resolve_mock_path(pathname, resolved, sizeof(resolved), &special_type);
    }
    if (real_lstat) return real_lstat(target, st);
    if (real_lxstat) return real_lxstat(ver, target, st);
    errno = ENOSYS;
    return -1;
}

int lstat(const char *pathname, struct stat *st) {
    return mock_lstat_impl(pathname, st, 1);
}

int __lxstat(int ver, const char *pathname, struct stat *st) {
    return mock_lstat_impl(pathname, st, ver);
}

int unlink(const char *pathname) {
    init_real_functions();
    char resolved[512];
    int special_type = 0;
    const char *target = resolve_mock_path(pathname, resolved, sizeof(resolved), &special_type);
    return real_unlink(target);
}

int unlinkat(int dirfd, const char *pathname, int flags) {
    init_real_functions();
    char resolved[512];
    int special_type = 0;
    const char *target = pathname;
    if (dirfd == AT_FDCWD && pathname && (strncmp(pathname, "/data/", 6) == 0 || strncmp(pathname, "/cache/", 7) == 0)) {
        target = resolve_mock_path(pathname, resolved, sizeof(resolved), &special_type);
    }
    static int (*real_unlinkat)(int, const char *, int) = NULL;
    if (!real_unlinkat) real_unlinkat = dlsym(RTLD_NEXT, "unlinkat");
    return real_unlinkat ? real_unlinkat(dirfd, target, flags) : -1;
}

int rmdir(const char *pathname) {
    init_real_functions();
    char resolved[512];
    int special_type = 0;
    const char *target = pathname;
    if (pathname && (strncmp(pathname, "/data/", 6) == 0 || strncmp(pathname, "/cache/", 7) == 0)) {
        target = resolve_mock_path(pathname, resolved, sizeof(resolved), &special_type);
    }
    static int (*real_rmdir)(const char *) = NULL;
    if (!real_rmdir) real_rmdir = dlsym(RTLD_NEXT, "rmdir");
    return real_rmdir ? real_rmdir(target) : -1;
}


/* A test that lets hub_daemon run plugins (HARMONY_MOCK_PLUGINS=1): their folder is under the mock root.
 * Not for every test: most play the plugin themselves, and a start removes its socket. */
static const char *mock_plugin_path(const char *path, char *buf, size_t len) {
    const char *on = getenv("HARMONY_MOCK_PLUGINS");
    int special_type = 0;
    if (!on || strcmp(on, "1") != 0 || !path || strncmp(path, "/data/harmony/plugins/", 22) != 0) return path;
    return resolve_mock_path(path, buf, len, &special_type);
}

int chdir(const char *path) {
    char resolved[512];
    int (*real_chdir)(const char *) = (int (*)(const char *))dlsym(RTLD_NEXT, "chdir");
    return real_chdir(mock_plugin_path(path, resolved, sizeof(resolved)));
}

int execve(const char *path, char *const argv[], char *const envp[]) {
    char resolved[512];
    int (*real_execve)(const char *, char *const[], char *const[]) =
        (int (*)(const char *, char *const[], char *const[]))dlsym(RTLD_NEXT, "execve");
    return real_execve(mock_plugin_path(path, resolved, sizeof(resolved)), argv, envp);
}

int access(const char *pathname, int mode) {
    init_real_functions();
    char resolved[512];
    int special_type = 0;
    const char *target = pathname;
    if (pathname && (strncmp(pathname, "/data/", 6) == 0 || strncmp(pathname, "/cache/", 7) == 0)) {
        target = resolve_mock_path(pathname, resolved, sizeof(resolved), &special_type);
    }
    if (real_access) return real_access(target, mode);
    errno = ENOSYS;
    return -1;
}

/* execv() of a program under the virtualized /data or /cache (the icon proxy runs
 * /cache/bin/busybox wget): a test puts a stand-in there */
int execv(const char *path, char *const argv[]) {
    static int (*real_execv)(const char *, char *const[]) = NULL;
    if (!real_execv) real_execv = dlsym(RTLD_NEXT, "execv");
    char resolved[512];
    int special_type = 0;
    const char *target = path;
    if (strncmp(path, "/data/", 6) == 0 || strncmp(path, "/cache/", 7) == 0) {
        target = resolve_mock_path(path, resolved, sizeof(resolved), &special_type);
    }
    if (!real_execv) {
        errno = ENOSYS;
        return -1;
    }
    return real_execv(target, argv);
}

int mkdir(const char *pathname, mode_t mode) {
    init_real_functions();
    char resolved[512];
    int special_type = 0;
    const char *target = pathname;
    if (pathname && (strncmp(pathname, "/data/", 6) == 0 || strncmp(pathname, "/cache/", 7) == 0)) {
        target = resolve_mock_path(pathname, resolved, sizeof(resolved), &special_type);
    }
    static int (*real_mkdir)(const char *, mode_t) = NULL;
    if (!real_mkdir) real_mkdir = dlsym(RTLD_NEXT, "mkdir");
    return real_mkdir ? real_mkdir(target, mode) : -1;
}

int statvfs(const char *path, struct statvfs *buf) {
    init_real_functions();
    char resolved[512];
    int special_type = 0;
    const char *target = path;
    if (path && (strncmp(path, "/data/", 6) == 0 || strncmp(path, "/cache/", 7) == 0)) {
        target = resolve_mock_path(path, resolved, sizeof(resolved), &special_type);
    }
    static int (*real_statvfs)(const char *, struct statvfs *) = NULL;
    if (!real_statvfs) real_statvfs = dlsym(RTLD_NEXT, "statvfs");
    return real_statvfs ? real_statvfs(target, buf) : -1;
}

int open(const char *pathname, int flags, ...) {
    init_real_functions();
    ensure_mock_dirs();

    mode_t mode = 0;
    if (flags & O_CREAT) {
        va_list args;
        va_start(args, flags);
        mode = va_arg(args, mode_t);
        va_end(args);
    }

    if (strcmp(pathname, "/dev/i2s") == 0 && (flags & O_ACCMODE) == O_WRONLY) {
        char tx[512];
        snprintf(tx, sizeof(tx), "%s/i2s_tx", get_mock_dir());
        int fd = real_open(tx, O_WRONLY | O_CREAT | O_APPEND, 0644);
        if (fd >= 0) { g_i2s_tx_mock_fd = fd; g_i2s_tx_played = lseek(fd, 0, SEEK_END); }
        return fd;
    }
    if (strcmp(pathname, "/dev/i2s") == 0 && (flags & O_ACCMODE) == O_RDONLY) {
        char rx[512];
        snprintf(rx, sizeof(rx), "%s/i2s_rx", get_mock_dir());
        int fd = real_open(rx, flags & ~O_CREAT, 0);
        if (fd >= 0) g_i2s_rx_mock_fd = fd;
        return fd;
    }

    char resolved[512];
    int special_type = 0;
    const char *target = resolve_mock_path(pathname, resolved, sizeof(resolved), &special_type);

    /* Special Handling: RF SPI via Unix Socket */
    if (special_type == 1) {
        int sock_fd = open_unix_socket(target);
        if (sock_fd >= 0) {
            g_rf_mock_fd = sock_fd;
            return sock_fd;
        }
        /* Fallback: named pipe / file if socket server not yet up */
    }

    /* Special Handling: Framebuffer Virtual Memory Backing */
    if (special_type == 2) {
        /* Ensure fb0 file exists and has minimum 240 * 320 * 2 = 153600 bytes */
        int fd = real_open(target, O_RDWR | O_CREAT, 0666);
        if (fd >= 0) {
            struct stat st;
            if (fstat(fd, &st) == 0 && st.st_size < 153600) {
                if (ftruncate(fd, 153600) != 0) {
                    /* pass */
                }
            }
            g_fb_mock_fd = fd;
            return fd;
        }
    }

    if (strstr(target, "/sysfs/") != NULL || special_type == 6) {
        flags |= O_CREAT;
        mode = 0666;
    }
    if (special_type == 7) {
        flags |= O_CREAT | O_APPEND;
        mode = 0666;
    }

    int fd = real_open(target, flags, mode);
    if (fd >= 0) {
        if (special_type == 3) g_btn_mock_fd = fd;
        else if (special_type == 4) g_gyro_mock_fd = fd;
        else if (special_type == 5) g_touch_mock_fd = fd;
    }
    return fd;
}

int open64(const char *pathname, int flags, ...) {
    init_real_functions();
    ensure_mock_dirs();

    mode_t mode = 0;
    if (flags & O_CREAT) {
        va_list args;
        va_start(args, flags);
        mode = va_arg(args, mode_t);
        va_end(args);
    }

    if (strcmp(pathname, "/dev/i2s") == 0 && (flags & O_ACCMODE) == O_WRONLY) {
        char tx[512];
        snprintf(tx, sizeof(tx), "%s/i2s_tx", get_mock_dir());
        int fd = real_open64(tx, O_WRONLY | O_CREAT | O_APPEND, 0644);
        if (fd >= 0) { g_i2s_tx_mock_fd = fd; g_i2s_tx_played = lseek(fd, 0, SEEK_END); }
        return fd;
    }
    if (strcmp(pathname, "/dev/i2s") == 0 && (flags & O_ACCMODE) == O_RDONLY) {
        char rx[512];
        snprintf(rx, sizeof(rx), "%s/i2s_rx", get_mock_dir());
        int fd = real_open64(rx, flags & ~O_CREAT, 0);
        if (fd >= 0) g_i2s_rx_mock_fd = fd;
        return fd;
    }

    char resolved[512];
    int special_type = 0;
    const char *target = resolve_mock_path(pathname, resolved, sizeof(resolved), &special_type);

    if (special_type == 1) {
        int s = open_unix_socket(target);
        if (s >= 0) {
            g_rf_mock_fd = s;
            return s;
        }
    }

    if (special_type == 2) {
        int fd = real_open64(target, O_RDWR | O_CREAT, 0666);
        if (fd >= 0) {
            struct stat st;
            if (fstat(fd, &st) == 0 && st.st_size < 153600) {
                if (ftruncate(fd, 153600) != 0) {}
            }
            g_fb_mock_fd = fd;
            return fd;
        }
    }

    if (strstr(target, "/sysfs/") != NULL || special_type == 6) {
        flags |= O_CREAT;
        mode = 0666;
    }

    int fd = real_open64(target, flags, mode);
    if (fd >= 0) {
        if (special_type == 3) g_btn_mock_fd = fd;
        else if (special_type == 4) g_gyro_mock_fd = fd;
        else if (special_type == 5) g_touch_mock_fd = fd;
    }
    return fd;
}

FILE *fopen(const char *path, const char *mode) {
    init_real_functions();
    ensure_mock_dirs();

    char resolved[512];
    int special_type = 0;
    const char *target = resolve_mock_path(path, resolved, sizeof(resolved), &special_type);

    FILE *f = real_fopen(target, mode);
    if (!f && strstr(target, "/sysfs/") != NULL && mode[0] == 'r') {
        /* Create default fallback sysfs values on read if file missing */
        FILE *w = real_fopen(target, "w");
        if (w) {
            if (strstr(target, "powersource")) fputs("AC\n", w);
            else if (strstr(target, "vbat")) fputs("4150\n", w);
            else if (strstr(target, "charger")) fputs("CHARGING\n", w);
            else if (strstr(target, "backlight")) fputs("100\n", w);
            else if (strstr(target, "fb0_blank")) fputs("0\n", w);
            else if (strstr(target, "gyro_xyz")) fputs("0 0 980\n", w);
            else fputs("0\n", w);
            fclose(w);
            f = real_fopen(target, mode);
        }
    }
    return f;
}

FILE *fopen64(const char *path, const char *mode) {
    init_real_functions();
    ensure_mock_dirs();

    char resolved[512];
    int special_type = 0;
    const char *target = resolve_mock_path(path, resolved, sizeof(resolved), &special_type);
    FILE *f = real_fopen64(target, mode);
    if (!f && strstr(target, "/sysfs/") != NULL && mode[0] == 'r') {
        FILE *w = real_fopen(target, "w");
        if (w) {
            if (strstr(target, "powersource")) fputs("AC\n", w);
            else if (strstr(target, "vbat")) fputs("4150\n", w);
            else if (strstr(target, "charger")) fputs("CHARGING\n", w);
            else fputs("0\n", w);
            fclose(w);
            f = real_fopen64(target, mode);
        }
    }
    return f;
}

/* Consumes one optional "<errno> [skip]" trigger file in <mock>; returns errno (> 0) when
 * skip reaches 0, or 0 while skipping/absent. */
static int consume_i2s_mock_err(const char *name, int default_err) {
    char p[512];
    snprintf(p, sizeof(p), "%s/%s", get_mock_dir(), name);
    FILE *ef = real_fopen ? real_fopen(p, "r") : NULL;
    if (!ef) return 0;
    int err = default_err, skip = 0;
    int n = fscanf(ef, "%d %d", &err, &skip);
    if (n < 1 || err <= 0) err = default_err;
    if (n < 2 || skip < 0) skip = 0;
    fclose(ef);
    if (skip > 0) {
        FILE *wf = real_fopen(p, "w");
        if (wf) {
            fprintf(wf, "%d %d\n", err, skip - 1);
            fclose(wf);
        }
        return 0;
    }
    if (real_unlink) real_unlink(p);
    else unlink(p);
    return err;
}

int ioctl(int fd, unsigned long request, ...) {
    init_real_functions();

    void *arg = NULL;
    va_list va;
    va_start(va, request);
    arg = va_arg(va, void *);
    va_end(va);

    /* IR receiver: the I2S setup ioctls succeed */
    if (fd == g_i2s_rx_mock_fd && g_i2s_rx_mock_fd >= 0) {
        return 0;
    }
    /* IR transmitter: the I2S ioctls (clock, start, drain) succeed. On a Hub the drain
     * (0x80044e31) returns when the signal has gone out; <mock>/i2s_tx_ms makes it take that
     * many milliseconds, so a test can act while a send is running. */
    if (fd == g_i2s_tx_mock_fd && g_i2s_tx_mock_fd >= 0) {
        /* With <mock>/i2s_tx_realtime a signal takes as long as on a Hub: the clock ioctl
         * (0x80044e21) gives the bit time (arg * 40 / 65536 ns), the stream is what was written
         * since the start before (as on a Hub, where the start ioctl's low word is only the
         * play-once flag), and the drain returns when that much time has passed since the
         * start. Each start adds "<start us> <bytes> <duration us>" to
         * <mock>/i2s_tx_log (CLOCK_MONOTONIC), so a test can time the frames of a held key. */
        static unsigned long tx_clk = 0;
        static long long tx_start_us = 0, tx_len_us = 0;
        char p[512];
        snprintf(p, sizeof(p), "%s/i2s_tx_realtime", get_mock_dir());
        int realtime = access(p, F_OK) == 0;
        struct timespec ts;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        long long now_us = (long long)ts.tv_sec * 1000000LL + ts.tv_nsec / 1000;
        if (request == 0x80044e21UL) {
            tx_clk = (unsigned long)arg;
        } else if (request == 0x80044e30UL) {
            int start_err = consume_i2s_mock_err("i2s_tx_start_err", EIO);
            if (start_err) {
                errno = start_err;
                return -1;
            }
            if (realtime) {
                off_t written = lseek(fd, 0, SEEK_CUR);
                unsigned long bytes = written > g_i2s_tx_played ? (unsigned long)(written - g_i2s_tx_played) : 0;
                if (written >= 0) g_i2s_tx_played = written;
                tx_start_us = now_us;
                tx_len_us = (long long)((unsigned long long)bytes * 8ULL * tx_clk * 40ULL / 65536ULL / 1000ULL);
                snprintf(p, sizeof(p), "%s/i2s_tx_log", get_mock_dir());
                FILE *f = real_fopen ? real_fopen(p, "a") : NULL;
                if (f) {
                    fprintf(f, "%lld %lu %lld\n", now_us, bytes, tx_len_us);
                    fclose(f);
                }
            }
        }
        if (request == 0x80044e31UL) {
            snprintf(p, sizeof(p), "%s/i2s_tx_eintr", get_mock_dir());
            if ((real_unlink ? real_unlink(p) : unlink(p)) == 0) {
                errno = EINTR;
                return -1;
            }
            int drain_err = consume_i2s_mock_err("i2s_tx_drain_err", ETIMEDOUT);
            if (drain_err) {
                errno = drain_err;
                return -1;
            }
            snprintf(p, sizeof(p), "%s/i2s_tx_ms", get_mock_dir());
            FILE *f = real_fopen ? real_fopen(p, "r") : NULL;
            if (f) {
                int ms = 0;
                if (fscanf(f, "%d", &ms) == 1 && ms > 0 && ms < 10000) usleep((useconds_t)ms * 1000);
                fclose(f);
            }
            if (realtime) {
                /* the time now: the sleep above already counts toward the frame's air time */
                clock_gettime(CLOCK_MONOTONIC, &ts);
                now_us = (long long)ts.tv_sec * 1000000LL + ts.tv_nsec / 1000;
                if (tx_start_us + tx_len_us > now_us) usleep((useconds_t)(tx_start_us + tx_len_us - now_us));
            }
        }
        return 0;
    }

    /* Framebuffer ioctl emulation */
    if (fd == g_fb_mock_fd && g_fb_mock_fd >= 0) {
        if (request == FBIOGET_FSCREENINFO) {
            struct fb_fix_screeninfo *finfo = (struct fb_fix_screeninfo *)arg;
            if (!finfo) return -EINVAL;
            memset(finfo, 0, sizeof(*finfo));
            strncpy(finfo->id, "HarmonyRemoteFB", sizeof(finfo->id));
            finfo->smem_len = 240 * 320 * 2;
            finfo->line_length = 240 * 2;
            return 0;
        }
        if (request == FBIOGET_VSCREENINFO) {
            struct fb_var_screeninfo *vinfo = (struct fb_var_screeninfo *)arg;
            if (!vinfo) return -EINVAL;
            memset(vinfo, 0, sizeof(*vinfo));
            vinfo->xres = 240;
            vinfo->yres = 320;
            vinfo->xres_virtual = 240;
            vinfo->yres_virtual = 320;
            vinfo->bits_per_pixel = 16;
            vinfo->red.offset = 11;
            vinfo->red.length = 5;
            vinfo->green.offset = 5;
            vinfo->green.length = 6;
            vinfo->blue.offset = 0;
            vinfo->blue.length = 5;
            return 0;
        }
        if (request == FBIOPAN_DISPLAY || request == FBIOBLANK) {
            return 0;
        }
    }

    /* Input device identification ioctl emulation */
    if ((request & ~IOCSIZE_MASK) == (EVIOCGNAME(0) & ~IOCSIZE_MASK)) {
        size_t len = _IOC_SIZE(request);
        char *name = (char *)arg;
        if (name && len > 0) {
            if (fd == g_touch_mock_fd) {
                strncpy(name, "Synaptics Clearpad Touchscreen", len - 1);
                name[len - 1] = '\0';
                return strlen(name);
            }
            if (fd == g_btn_mock_fd) {
                strncpy(name, "tps6507x_keys", len - 1);
                name[len - 1] = '\0';
                return strlen(name);
            }
            if (fd == g_gyro_mock_fd) {
                strncpy(name, "lis3dh_acc", len - 1);
                name[len - 1] = '\0';
                return strlen(name);
            }
        }
    }

    return real_ioctl(fd, request, arg);
}

/* <mock>/i2s_rx_stall emulates the stalled receive DMA seen once on a Hub: the driver's
 * read sleeps until a signal (then returns 0) and its close waits for the DMA. */
static int i2s_rx_stalled(void) {
    char p[512];
    snprintf(p, sizeof(p), "%s/i2s_rx_stall", get_mock_dir());
    return access(p, F_OK) == 0;
}

ssize_t read(int fd, void *buf, size_t count) {
    init_real_functions();
    if (fd >= 0 && fd == g_i2s_rx_mock_fd && i2s_rx_stalled()) {
        /* As the driver's interruptible sleep, a signal that comes at any time ends the read:
         * signals stay blocked between the waits and ppoll() takes one that came meanwhile
         * (a signal handled between two nanosleep() calls was lost, and the read slept on) */
        struct timespec ts = { 0, 50 * 1000 * 1000 };
        sigset_t all, old;
        sigfillset(&all);
        pthread_sigmask(SIG_BLOCK, &all, &old);
        int woke = 0;
        while (!woke && i2s_rx_stalled()) {
            if (ppoll(NULL, 0, &ts, &old) < 0 && errno == EINTR) woke = 1;
        }
        pthread_sigmask(SIG_SETMASK, &old, NULL);
        if (woke) return 0;
    }
    if (fd >= 0 && fd == g_i2s_rx_mock_fd) {
        /* One write() is not atomic for a reader: the receiver could read the first pages of a
         * signal, take the end of the file for its end and lose the press. A test appends a
         * signal under an exclusive lock (tests/ir_rx_signal.py append_rx()), a read takes it
         * shared. */
        int locked = flock(fd, LOCK_SH) == 0;
        ssize_t n = real_read(fd, buf, count);
        int err = errno;
        if (locked) flock(fd, LOCK_UN);
        errno = err;
        return n;
    }
    return real_read(fd, buf, count);
}

int close(int fd) {
    init_real_functions();
    if (fd >= 0 && fd == g_i2s_rx_mock_fd) {
        for (int i = 0; i < 300 && i2s_rx_stalled(); i++) usleep(50 * 1000);
    }
    if (fd == g_fb_mock_fd) g_fb_mock_fd = -1;
    if (fd == g_touch_mock_fd) g_touch_mock_fd = -1;
    if (fd == g_btn_mock_fd) g_btn_mock_fd = -1;
    if (fd == g_gyro_mock_fd) g_gyro_mock_fd = -1;
    if (fd == g_rf_mock_fd) g_rf_mock_fd = -1;
    if (fd == g_i2s_rx_mock_fd) g_i2s_rx_mock_fd = -1;
    if (fd == g_i2s_tx_mock_fd) g_i2s_tx_mock_fd = -1;
    return real_close(fd);
}

int inotify_add_watch(int fd, const char *pathname, uint32_t mask) {
    init_real_functions();
    char resolved[512];
    int special_type = 0;
    const char *target = pathname;
    if (pathname && strncmp(pathname, "/data/", 6) == 0) {
        target = resolve_mock_path(pathname, resolved, sizeof(resolved), &special_type);
    }
    static int (*real_in_add)(int, const char *, uint32_t) = NULL;
    if (!real_in_add) real_in_add = dlsym(RTLD_NEXT, "inotify_add_watch");
    return real_in_add ? real_in_add(fd, target, mask) : -1;
}

/* opendir() of a virtualized /data or /cache directory (the custom icon limits count the files of
 * /data/harmony/custom_icons) */
DIR *opendir(const char *name) {
    static DIR *(*real_opendir)(const char *) = NULL;
    if (!real_opendir) real_opendir = dlsym(RTLD_NEXT, "opendir");
    char resolved[512];
    int special_type = 0;
    const char *target = name;
    if ((strncmp(name, "/data/", 6) == 0 || strncmp(name, "/cache/", 7) == 0)) {
        target = resolve_mock_path(name, resolved, sizeof(resolved), &special_type);
    }
    if (!real_opendir) {
        errno = ENOSYS;
        return NULL;
    }
    return real_opendir(target);
}

/* chmod() of a virtualized /data or /cache path (mqtt.json is made readable by root only) */
int chmod(const char *path, mode_t mode) {
    static int (*real_chmod)(const char *, mode_t) = NULL;
    if (!real_chmod) real_chmod = dlsym(RTLD_NEXT, "chmod");
    char resolved[512];
    int special_type = 0;
    const char *target = path;
    if (strncmp(path, "/data/", 6) == 0 || strncmp(path, "/cache/", 7) == 0) {
        target = resolve_mock_path(path, resolved, sizeof(resolved), &special_type);
    }
    if (!real_chmod) {
        errno = ENOSYS;
        return -1;
    }
    return real_chmod(target, mode);
}
