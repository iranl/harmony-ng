#include "remote_ir.h"
#include "remote_blob.h"
#include "remote_state.h"
#include "remote_fb.h"
#include "remote_power.h"
#include "remote_config.h"
#include "remote_rf.h"
#include "mfg_id.h"
#include "remote_rf_sync.h"
#include "remote_rf_ota.h"
#include "remote_ui.h"
#include "remote_ha.h"
#include "remote_input.h"
#include "remote_present.h"
#include "remote_transition.h"
#include "remote_ui_scroll.h"
#include "harmony_version.h"
#include "remote_migrate.h"
#include "remote_platform.h"
#include "remote_flightlog.h"
#include "remote_battery.h"
#include "remote_plugin.h"
#include "remote_plugin_app.h"
#include "remote_app_proto.h"
#include "ota_source.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <signal.h>
#include <errno.h>
#include <pthread.h>
#include <time.h>
#include <sys/select.h>
#include <sys/time.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <dirent.h>
#include <linux/fb.h>
#include <linux/input.h>

/* The crash handler runs on the faulting thread, often inside malloc or stdio after a heap
 * corruption: it may only use calls that are async-signal-safe (open, read, write, close, time,
 * clock_gettime). A stdio or localtime call would wait for a lock that thread already holds, the
 * process would hang there instead of exiting, and the supervisor would never restart it. So the
 * record is built by hand in a buffer on the stack; the time is the epoch. */
typedef struct { char buf[1024]; size_t len; } crash_rec_t;

static void crash_put(crash_rec_t *r, const char *s) {
    while (s && *s && r->len < sizeof(r->buf)) r->buf[r->len++] = *s++;
}

static void crash_put_n(crash_rec_t *r, const char *s, size_t max) {
    for (size_t i = 0; s && i < max && s[i] && r->len < sizeof(r->buf); i++) r->buf[r->len++] = s[i];
}

static void crash_put_u(crash_rec_t *r, unsigned long long v) {
    char d[24];
    int n = 0;
    do { d[n++] = (char)('0' + v % 10); v /= 10; } while (v && n < (int)sizeof(d));
    while (n > 0 && r->len < sizeof(r->buf)) r->buf[r->len++] = d[--n];
}

static void crash_put_i(crash_rec_t *r, long long v) {
    if (v < 0) { crash_put(r, "-"); crash_put_u(r, (unsigned long long)(-(v + 1)) + 1); }
    else crash_put_u(r, (unsigned long long)v);
}

static void crash_put_hex(crash_rec_t *r, uintptr_t v) {
    char d[2 * sizeof(v)];
    int n = 0;
    do { d[n++] = "0123456789abcdef"[v & 0xF]; v >>= 4; } while (v && n < (int)sizeof(d));
    crash_put(r, "0x");
    while (n > 0 && r->len < sizeof(r->buf)) r->buf[r->len++] = d[--n];
}

/* The VmPeak, VmSize, VmRSS and Threads lines of /proc/self/status */
static void crash_put_status(crash_rec_t *r) {
    char st[2048];
    int fd = open("/proc/self/status", O_RDONLY | O_CLOEXEC);
    if (fd < 0) return;
    ssize_t n = read(fd, st, sizeof(st) - 1);
    close(fd);
    if (n <= 0) return;
    st[n] = '\0';
    for (char *line = st; *line;) {
        char *nl = strchr(line, '\n');
        size_t len = nl ? (size_t)(nl - line + 1) : strlen(line);
        if (strncmp(line, "VmPeak:", 7) == 0 || strncmp(line, "VmSize:", 7) == 0 ||
            strncmp(line, "VmRSS:", 6) == 0 || strncmp(line, "Threads:", 8) == 0) {
            crash_put_n(r, line, len);
        }
        line += len;
    }
}

static void crash_sig_handler(int sig, siginfo_t *info, void *ucontext) {
    (void)ucontext;
    int bfd = open("/sys/class/backlight/ap3156_backlight/brightness", O_WRONLY);
    if (bfd >= 0) {
        write(bfd, "0\n", 2);
        close(bfd);
    }
    int lfd = open("/sys/class/leds/tps6507x:white/brightness", O_WRONLY);
    if (lfd >= 0) {
        write(lfd, "0\n", 2);
        close(lfd);
    }

    int cfd = open("/data/crash.log", O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
    if (cfd >= 0) {
        const char *signame = "UNKNOWN";
        if (sig == SIGSEGV) signame = "SIGSEGV (Segmentation Fault)";
        else if (sig == SIGBUS) signame = "SIGBUS (Bus Error)";
        else if (sig == SIGABRT) signame = "SIGABRT (Abort)";
        else if (sig == SIGFPE) signame = "SIGFPE (Floating Point Exception)";
        else if (sig == SIGILL) signame = "SIGILL (Illegal Instruction)";

        crash_rec_t r;
        r.len = 0;
        crash_put(&r, "=== CRASH epoch=");
        crash_put_i(&r, (long long)time(NULL));
        crash_put(&r, " ===\nSignal: ");
        crash_put_i(&r, sig);
        crash_put(&r, " (");
        crash_put(&r, signame);
        crash_put(&r, "), Code: ");
        crash_put_i(&r, info ? info->si_code : 0);
        crash_put(&r, ", Fault Addr: ");
        crash_put_hex(&r, (uintptr_t)(info ? info->si_addr : NULL));
        crash_put(&r, "\nState: act='");
        crash_put_n(&r, g_active_activity_id, sizeof(g_active_activity_id));
        crash_put(&r, "', view=");
        crash_put_i(&r, (int)g_current_view);
        crash_put(&r, ", screen_on=");
        crash_put_i(&r, g_screen_on ? 1 : 0);
        crash_put(&r, ", no_screen=");
        crash_put_i(&r, g_no_screen_mode ? 1 : 0);
        crash_put(&r, ", rf_conn=");
        crash_put_i(&r, g_rf_link_connected ? 1 : 0);
        crash_put(&r, ", slot=");
        crash_put_i(&r, g_remote_slot);
        crash_put(&r, "\nUptime mono: ");
        crash_put_u(&r, (unsigned long long)get_monotonic_ms());
        crash_put(&r, "ms\n");
        crash_put_status(&r);
        crash_put(&r, "========================================\n\n");
        for (size_t off = 0; off < r.len;) {
            ssize_t w = write(cfd, r.buf + off, r.len - off);
            if (w <= 0) break;
            off += (size_t)w;
        }
        close(cfd);
    }

    sync();
    flightlog_crash(sig); /* never waits for the recorder's lock, so _exit() below is always reached */
    _exit(128 + sig);
}

/* A thread remote_ui cannot work without: tried twice (a failure means no memory for its stack
 * at that moment), and said in the log when it did not start; the result was ignored */
static int start_thread(pthread_t *th, void *(*fn)(void *), const char *what) {
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 128 * 1024);
    int rc = pthread_create(th, &attr, fn, NULL);
    if (rc != 0) {
        usleep(200000);
        rc = pthread_create(th, &attr, fn, NULL);
    }
    pthread_attr_destroy(&attr);
    if (rc != 0) fprintf(stderr, "[-] The %s thread did not start: %s\n", what, strerror(rc));
    return rc;
}

/* /data/platform: the platform this remote_ui is built for (remote_platform.h) */
static void record_platform(void) {
    char exe[256];
    ssize_t len = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    if (len <= 0) return;
    exe[len] = '\0';
    if (remote_record_platform(exe, "/data", HARMONY_OTA_PLATFORM) > 0)
        printf("[+] Recorded platform %s in /data/platform\n", HARMONY_OTA_PLATFORM);
}

static void sig_handler(int sig) {
    (void)sig;
    g_running = false;
}

/* Physical keys whose press only closed an overlay; their repeats and release are dropped so the
   hub never gets a button-up, or a repeat, for a press it was not sent */
static uint8_t s_swallowed_keys[(KEY_CNT + 7) / 8];

static bool key_swallowed(int code) {
    return code >= 0 && code < KEY_CNT && (s_swallowed_keys[code / 8] & (1u << (code % 8)));
}

/* An external trigger file in /tmp (deploy and test tools over SSH, as root). /tmp is open to
 * every uid, and the apps of remote plugins run under their own: only a plain file root made
 * counts. Any other is removed and ignored (trigger_rf_unpair wipes the pairing). */
static bool root_trigger(const char *path) {
    struct stat st;
    if (lstat(path, &st) != 0) return false;
    unlink(path);
    if (S_ISREG(st.st_mode) && st.st_uid == 0) return true;
    printf("[!] %s not made by root (uid %u): ignored\n", path, (unsigned)st.st_uid);
    return false;
}

static void key_set_swallowed(int code, bool on) {
    if (code < 0 || code >= KEY_CNT) return;
    if (on) s_swallowed_keys[code / 8] |= (uint8_t)(1u << (code % 8));
    else s_swallowed_keys[code / 8] &= (uint8_t)~(1u << (code % 8));
}

/* Touch controllers that report their own coordinate range (the Clearpad TM2176
 * on the Harmony Ultimate reports 0-782 x 0-1009) are scaled to the framebuffer.
 * Controllers whose range is already close to screen pixels are left as they are. */
static int s_touch_max_x = 0;
static int s_touch_max_y = 0;

/* The key held that moves the selection up or down (the Up and Down navigation roles): the main
 * loop moves it again KEY_HOLD_INTERVAL_MS after the press and then every NAV_HOLD_REPEAT_MS.
 * The keypad sends no autorepeat of its own; any that comes is ignored so a step is not doubled.
 * s_nav_hold_code is the key's own code, s_nav_hold_step the step it repeats. */
static int s_nav_hold_code = 0;
static int s_nav_hold_step = 0;
static uint64_t s_nav_hold_next_ms = 0;

/* The step handle_navigation_key() takes for a navigation role: the codes of the old Physical
 * Button Nav keys, whose actions the roles are (Left the previous tab, Right the next, Back the
 * Back key's) */
static int nav_role_step(int role) {
    switch (role) {
        case RF_NAV_ROLE_UP:     return 78;
        case RF_NAV_ROLE_DOWN:   return 74;
        case RF_NAV_ROLE_LEFT:   return 149;
        case RF_NAV_ROLE_RIGHT:  return 203;
        case RF_NAV_ROLE_SELECT: return 148;
        case RF_NAV_ROLE_BACK:   return 158;
        default:                 return 0;
    }
}

/* The code the overlays (menu, Help, Sleep Timer) take for a navigation role: the D-pad's for
 * Left and Right (they move between columns there), the step code for the others */
static int nav_role_overlay_code(int role) {
    if (role == RF_NAV_ROLE_LEFT) return 105;  /* KEY_LEFT */
    if (role == RF_NAV_ROLE_RIGHT) return 106; /* KEY_RIGHT */
    return nav_role_step(role);
}

static void nav_key_event(int code, int role, int value) {
    int step = nav_role_step(role);
    if (step == 78 || step == 74) {
        if (value == 2) return;
        if (value == 1) {
            s_nav_hold_code = code;
            s_nav_hold_step = step;
            s_nav_hold_next_ms = get_monotonic_ms() + KEY_HOLD_INTERVAL_MS;
        }
    }
    handle_navigation_key(step, value);
}

static void touch_probe_range(int fd) {
    struct input_absinfo ax, ay;
    s_touch_max_x = 0;
    s_touch_max_y = 0;
    if (ioctl(fd, EVIOCGABS(ABS_X), &ax) != 0 || ioctl(fd, EVIOCGABS(ABS_Y), &ay) != 0) {
        printf("[*] Touch range: EVIOCGABS not available, using raw coordinates\n");
        return;
    }
    printf("[*] Touch range: x=%d..%d y=%d..%d\n", ax.minimum, ax.maximum, ay.minimum, ay.maximum);
    if (ax.maximum >= 2 * FB_WIDTH && ay.maximum >= 2 * FB_HEIGHT) {
        s_touch_max_x = ax.maximum;
        s_touch_max_y = ay.maximum;
        printf("[+] Touch range: scaling to %dx%d\n", FB_WIDTH, FB_HEIGHT);
    }
}

/* Maps 0..max onto 0..out-1 so that every pixel gets an equal share of the raw range
 * (for 0..782 onto 240 pixels, about 3.26 counts each, the last pixel included). */
static int touch_scale(int v, int max, int out) {
    if (max <= 0) return v;
    if (v < 0) v = 0;
    if (v > max) v = max;
    int scaled = v * out / (max + 1);
    if (scaled >= out) scaled = out - 1;
    return scaled;
}

/* A touch that began while the screen faded to sleep only keeps it on, and one on the dark screen
 * only wakes it: the whole touch, down to the lift, goes to nothing else (no button, swipe, scroll
 * or tap) */
static bool s_touch_swallowed = false;
static bool s_page_drag;

/* The end of a touch: the gesture screen's (a swipe's key released, a tap sent), a drag of the home
 * pages or a list that settles, anything else is a tap or swipe */
static void touch_released(void) {
    /* An evdev read burst can include movement and lift. Present the
     * newest pending position while the finger still owns the page. */
    if (s_page_drag && g_screen_dirty) render_screen();
    /* A tap quicker than the press delay: show the press now, while the finger still counts as
     * down, so the release ink after the action shows which row or key acted */
    if (!s_page_drag && !s_touch_swallowed && ui_press_show_for_tap()) render_screen();
    g_touch_is_down = false;
    g_touch_need_down_latch = false;
    ui_press_cancel();
    bool was_drag = s_page_drag;
    s_page_drag = false;
    transition_drag(0);
    uint64_t ms = get_monotonic_ms();
    if (s_touch_swallowed) {
        s_touch_swallowed = false;
        reset_idle_timer();
        return;
    }
    if (remote_plugin_app_touch(HNG_TOUCH_UP, g_touch_cur_x, g_touch_cur_y)) {
        reset_idle_timer();
        return;
    }
    if (screen_btn_touch_up()) {
        reset_idle_timer();
        return;
    }
    if (gestures_touch_up(g_touch_cur_x, g_touch_cur_y)) {
        reset_idle_timer();
        return;
    }
    if (ha_slider_touch_up(g_touch_cur_x)) {
        reset_idle_timer();
        return;
    }
    if (home_scroll_touch_up(g_touch_cur_x, g_touch_cur_y, ms) ||
        list_scroll_touch_up(g_touch_cur_x, g_touch_cur_y, ms)) {
        reset_idle_timer();
        g_screen_dirty = true;
        return;
    }
    /* Returning to the original key after a page preview is cancellation,
     * never a tap on the key the finger started on. */
    if (was_drag && abs(g_touch_cur_x - g_touch_down_x) <= touch_tap_slop() &&
        abs(g_touch_cur_y - g_touch_down_y) <= touch_tap_slop()) {
        reset_idle_timer();
        return;
    }
    handle_screen_touch_tap(g_touch_cur_x, g_touch_cur_y);
}

/* On Linux 6.18 the rootfs image omits /opt/luadraws/appscommon/asset; mount the untouched
 * stock root UBI volume read-only (ubifs or squashfs via UBI_IOCVOLCRBLK) and bind-mount
 * its asset tree so stock button/activity/device icons resolve without extra RF transfers. */
static void mkdir_p_simple(const char *path) {
    char tmp[128];
    snprintf(tmp, sizeof(tmp), "%s", path);
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            mkdir(tmp, 0755);
            *p = '/';
        }
    }
    mkdir(tmp, 0755);
}

/* Whether a directory has any entry: the asset tree is there (the stock system's, or mounted).
 * An empty one is the mount point an earlier boot left on the overlay of the data volume. */
static bool dir_has_entries(const char *path) {
    DIR *d = opendir(path);
    if (!d) return false;
    struct dirent *e;
    bool any = false;
    while ((e = readdir(d)) != NULL) {
        if (strcmp(e->d_name, ".") != 0 && strcmp(e->d_name, "..") != 0) { any = true; break; }
    }
    closedir(d);
    return any;
}

/* Mounts the stock system's asset tree on Linux 6.18, at every boot when the stock root is
 * squashfs: that needs a UBI block device, which only this program creates (the 6.18 root file
 * system has no ubiblock tool). rcS mounts a UBIFS stock root itself; this covers that too on a
 * 6.18 system from before that rcS (it is only updated over USB, remote_ui also over RF). */
static void mount_stock_assets_if_needed(void) {
    if (getenv("HARMONY_MOCK_DIR")) return;
    if (dir_has_entries("/opt/luadraws/appscommon/asset")) return;

    DIR *d = opendir("/sys/class/ubi");
    if (!d) return;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        if (strncmp(ent->d_name, "ubi0_", 5) != 0) continue;
        char npath[96], vname[32] = {0};
        snprintf(npath, sizeof(npath), "/sys/class/ubi/%s/name", ent->d_name);
        FILE *f = fopen(npath, "r");
        if (!f) continue;
        if (fgets(vname, sizeof(vname), f)) {
            vname[strcspn(vname, "\r\n")] = '\0';
        }
        fclose(f);
        if (strcmp(vname, "root") != 0 && strcmp(vname, "rootfs") != 0 && strcmp(vname, "rom") != 0) continue;

        mkdir_p_simple("/mnt/stock_root");
        const char *vol_idx = ent->d_name + 5;
        char blk_dev[64], ubi_dev[64];
        snprintf(blk_dev, sizeof(blk_dev), "/dev/ubiblock0_%s", vol_idx);
        snprintf(ubi_dev, sizeof(ubi_dev), "/dev/%s", ent->d_name);
        /* The stock root is a squashfs image ("hsqs" at the start of the volume): mounted through
         * a UBI block device. A mount attempt as UBIFS first failed with a UBIFS error and a stack
         * dump in the kernel log at every boot; UBIFS only for a volume without that magic. */
        bool mounted = false;
        if (!remote_volume_is_squashfs(ubi_dev)) {
            char src[64];
            snprintf(src, sizeof(src), "ubi0:%s", vname);
            mounted = (mount(src, "/mnt/stock_root", "ubifs", MS_RDONLY, NULL) == 0);
        }
        if (!mounted) {
            if (access(blk_dev, F_OK) != 0) {
                int ufd = open(ubi_dev, O_RDONLY | O_CLOEXEC);
                if (ufd >= 0) {
                    struct { int8_t padding[128]; } __attribute__((packed)) req;
                    memset(&req, 0, sizeof(req));
                    unsigned long crblk = _IOW('O', 7, req);
                    (void)ioctl(ufd, crblk, &req);
                    close(ufd);
                    for (int t = 0; t < 50 && access(blk_dev, F_OK) != 0; t++) usleep(10000);
                }
            }
            if (access(blk_dev, F_OK) == 0) {
                mounted = (mount(blk_dev, "/mnt/stock_root", "squashfs", MS_RDONLY, NULL) == 0);
            }
        }
        if (mounted) {
            if (access("/mnt/stock_root/opt/luadraws/appscommon/asset", F_OK) == 0) {
                mkdir_p_simple("/opt/luadraws/appscommon/asset");
                if (mount("/mnt/stock_root/opt/luadraws/appscommon/asset",
                          "/opt/luadraws/appscommon/asset", NULL, MS_BIND, NULL) == 0) {
                    printf("[+] Mounted stock assets from %s (%s)\n", ent->d_name, vname);
                } else {
                    printf("[-] Stock assets: bind mount failed (%s): stock icons will be missing\n", strerror(errno));
                }
            } else {
                printf("[-] Stock assets: no asset tree on the %s volume\n", vname);
                umount("/mnt/stock_root");
            }
        } else {
            printf("[-] Stock assets: the %s volume could not be mounted: stock icons will be missing\n", vname);
        }
        break;
    }
    closedir(d);
}

int main(int argc, char **argv) {
    /* The RF installer's start test (remote_rf_ota.c ota_check_new_binary): getting here means the
     * loader found every library and, built with -z now, resolved every symbol. Nothing else
     * runs: no lock, no file, no device. */
    if (argc == 2 && strcmp(argv[1], "--check") == 0) return 0;
    setvbuf(stdout, NULL, _IOLBF, 0);
    setvbuf(stderr, NULL, _IONBF, 0);

    /* Builds before the elite -> remote rename kept /data/elite_* files, and an older installer
     * may have started this binary as /data/elite_ui: rename them before any config is read */
    remote_migrate_legacy("/data");
    record_platform();

    /* Every long-lived fd is close-on-exec: dropbear and the other helpers started with system()
     * must not hold the lock (the execv restart would find it taken), /dev/rfspi (one user only),
     * the framebuffer or the input devices */
    int lock_fd = open("/var/run/remote_ui.lock", O_CREAT | O_RDWR | O_CLOEXEC, 0644);
    if (lock_fd >= 0) {
        if (flock(lock_fd, LOCK_EX | LOCK_NB) < 0) {
            if (errno == EWOULDBLOCK || errno == EAGAIN) {
                fprintf(stderr, "[-] FATAL: Another remote_ui instance is already running! Exiting.\n");
                // cppcheck-suppress resourceLeak ; the process ends here
                return 1;
            }
            fprintf(stderr, "[-] Warning: flock failed: %s (ignoring non-contention error)\n", strerror(errno));
        }
    }

    signal(SIGINT, sig_handler);
    signal(SIGTERM, sig_handler);
    signal(SIGUSR1, sig_wake_handler);
    signal(SIGUSR2, sig_deep_sleep_handler);

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_sigaction = crash_sig_handler;
    sa.sa_flags = SA_SIGINFO | SA_RESETHAND;
    sigaction(SIGSEGV, &sa, NULL);
    sigaction(SIGBUS, &sa, NULL);
    sigaction(SIGABRT, &sa, NULL);
    sigaction(SIGFPE, &sa, NULL);
    sigaction(SIGILL, &sa, NULL);

    printf("[+] Starting Harmony remote custom interface (remote_ui v%s)...\n", HARMONY_REMOTE_VERSION);
    if (mfg_read_unitid(getenv("HARMONY_MFG_FILE"), g_remote_unit_id, sizeof(g_remote_unit_id)) == 0) {
        printf("[+] Unit id %s (mfg partition)\n", g_remote_unit_id);
    } else {
        g_remote_unit_id[0] = '\0';
        printf("[!] No unit id in the mfg partition: none will be reported to the Hub\n");
    }
    /* The product (Ultimate, Elite, ...) is the skin id, not the RF family: reported with the
     * unit id. A missing record is fine: the Hub shows the model as unknown. */
    if (mfg_read_skin(getenv("HARMONY_MFG_FILE"), &g_remote_skin_id) == 0) {
        printf("[+] Skin id 0x%02X (mfg partition)\n", g_remote_skin_id);
    } else {
        g_remote_skin_id = 0;
        printf("[!] No skin id in the mfg partition: the Hub will show the model as unknown\n");
    }

    mount_stock_assets_if_needed();
    load_settings_conf();
    load_activity_usage();

    bool usb_known = read_usb_hardware_connected(&g_usb_connected);
    if (!usb_known) {
        g_usb_connected = true;
        log_power_debug("[*] remote_ui INIT: powersource unreadable, keeping USB network up\n");
    } else {
        log_power_debug("[*] remote_ui INIT: usb_cable_connected=%d\n", g_usb_connected);
        if (!g_usb_connected) {
            stop_usbeth_and_dropbear();
        } else {
            start_usbeth_and_dropbear();
        }
    }

    sync_time_from_rtc();

    /* After the clock is set, so the records carry the real time, and after a first battery
     * reading, so the BOOT and CONFIG records carry a measured voltage and not the defaults */
    restore_remote_battery();
    read_remote_battery();
    flightlog_set_context(remote_flightlog_context);
    flightlog_init(HARMONY_REMOTE_VERSION);
    flightlog_event("CONFIG", "sleep_state=%s deep_standby=%d screen_timeout_s=%d", REMOTE_SLEEP_STATE,
                    g_deep_standby_min, g_timeout_seconds);

    bool do_pairing = false;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--no-touch") == 0) {
            g_touch_enabled = false;
        }
        if (strcmp(argv[i], "--no-gyro") == 0)   g_gyro_enabled = false;
        if (strcmp(argv[i], "--no-cap") == 0)    g_cap_buttons_enabled = false;
        if (strcmp(argv[i], "--blank") == 0)     g_screen_on = false;
        if (strcmp(argv[i], "--pair") == 0)      do_pairing = true;
        if (strcmp(argv[i], "--no-screen") == 0) g_no_screen_mode = true;
    }

    if (g_no_screen_mode) {
        printf("[+] NO-SCREEN MODE ACTIVE: Headless physical button remote, screen & touch disabled\n");
        g_screen_on = false;
        g_touch_enabled = false;
        g_gyro_enabled = false;
        int bfd = open("/sys/class/backlight/ap3156_backlight/brightness", O_WRONLY);
        if (bfd >= 0) { write(bfd, "0\n", 2); close(bfd); }
    } else if (!g_touch_enabled) {
        show_notice(tr(STR_NOTICE_NAV_MOVED), 3000);
    }

    init_act_triggers();
    load_rf_config();
    if (!g_has_hub_config) {
        load_activities();
    }
    printf("[+] Loaded %d activities (has_hub_config=%d)\n", g_activity_count, g_has_hub_config);
    if (!has_configured_activities() && g_current_view == VIEW_ACTIVITIES) {
        open_device_browser();
    }

    if (!g_no_screen_mode) {
        g_fb_fd = open(FB_DEV, O_RDWR | O_CLOEXEC);
        if (g_fb_fd >= 0) {
            struct fb_fix_screeninfo finfo;
            struct fb_var_screeninfo vinfo;
            if (ioctl(g_fb_fd, FBIOGET_FSCREENINFO, &finfo) == 0 &&
                ioctl(g_fb_fd, FBIOGET_VSCREENINFO, &vinfo) == 0) {
                g_fb_size = finfo.smem_len;
                g_fb_mem = (uint16_t *)mmap(NULL, g_fb_size, PROT_READ | PROT_WRITE, MAP_SHARED, g_fb_fd, 0);
                if (g_fb_mem == MAP_FAILED) g_fb_mem = NULL;
            } else {
                g_fb_mem = (uint16_t *)mmap(NULL, FB_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, g_fb_fd, 0);
                if (g_fb_mem == MAP_FAILED) g_fb_mem = NULL;
            }
        }

        fb_present_init();
        fb_set_blank(!g_screen_on);
        reset_idle_timer();
        load_wallpaper_asset();

        g_touch_fd = find_touchscreen_fd();
        if (g_touch_fd < 0) {
            perror("[-] Failed to open touchscreen node");
        } else {
            printf("[+] Opened touchscreen fd=%d\n", g_touch_fd);
            touch_probe_range(g_touch_fd);
        }
        if (g_touch_fd >= 0 && !g_touch_enabled) {
            set_backlight_level(g_brightness_val);
        }

        g_gyro_fd = open(GYRO_EVENT_DEV, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (g_gyro_fd >= 0) {
            init_gyro_interrupt();
        }
    }

    /*
     * EXCLUSIVE SPI ACCESS REQUIREMENT:
     * cc2544_remote.ko driver does NOT support poll(), select(), or O_NONBLOCK.
     * read() calls block indefinitely until hardware GPIO IRQ. Concurrent opens
     * across processes corrupt CC2544 SPI protocol state and deadlock the kernel
     * thread. remote_ui must be the sole process accessing RFSPI_DEV; supervisor
     * scripts must killall -9 any previous instances prior to starting this process.
     */
    g_rf_fd = rf_open_device(RFSPI_DEV, 30);
    if (g_rf_fd >= 0) {
        printf("[+] Opened %s for RF TX/RX\n", RFSPI_DEV);
        uint8_t pkt_init[7] = {0x10, 0xFF, 0x80, 0x00, 0x00, 0x01, 0x00};
        if (write(g_rf_fd, pkt_init, sizeof(pkt_init)) < 0) {}
        usleep(30000);

        /* No 10 FF 80 FD 01 here: in Logitech's firmware that write only comes from the factory RF
         * test menu, and each one steps the CC2544 to its next test mode (reply byte = mode:
         * RX sweep, unmodulated carriers, modulated carriers, ...). Sent at every start, it left
         * the remote at "No Hub" from the fifth start since boot until a reboot. */
        uint8_t pkt_power[7] = {0x20, 0x20, 0x00, 0x00, 0x00, 0x00, 0x00};
        if (write(g_rf_fd, pkt_power, sizeof(pkt_power)) < 0) {}
        usleep(30000);

        pthread_t th_rf_rx;
        start_thread(&th_rf_rx, rf_rx_worker, "RF receive"); /* without it: "No Hub" */
        usleep(30000);

        /* Query own RF address (pipe 0x03) and paired Hub (pipe 0x20) after rf_rx_worker is
         * running so the CC2544 replies are never missed before the reader starts. */
        rf_query_device_info();

        if (do_pairing) {
            rf_start_pairing();
        } else {
            uint8_t pkt_dongle0[10] = {0x12, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
            uint8_t pkt_dongle1[10] = {0x12, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
            printf("[*] Writing Dongle Active Sync (10 bytes)...\n");
            /* The RF thread already runs and writes ACKs: every write to the CC2544 takes the lock */
            pthread_mutex_lock(&g_rf_write_mutex);
            if (write(g_rf_fd, pkt_dongle0, sizeof(pkt_dongle0)) < 0) { perror("write dongle sync 0"); }
            if (write(g_rf_fd, pkt_dongle1, sizeof(pkt_dongle1)) < 0) { perror("write dongle sync 1"); }
            pthread_mutex_unlock(&g_rf_write_mutex);
            fflush(stdout);

            for (int w = 0; w < 10 && !g_rf_link_connected; w++) {
                usleep(50000);
            }

            bool force_sync = (access(FORCE_SYNC_FILE, F_OK) == 0);
            if (force_sync) {
                unlink(FORCE_SYNC_FILE);
                printf("[*] Found %s: forcing full config sync from Hub...\n", FORCE_SYNC_FILE);
            }

            load_rf_config();
            if (force_sync) {
                g_config_version = 0;
            }
            if (!g_has_hub_config || force_sync) {
                load_activities();
                rf_send_full_sync_request();
            } else {
                rf_send_sync_query();
            }
            usleep(50000);
        }
    } else {
        load_rf_config();
        if (!g_has_hub_config) {
            load_activities();
        }
    }

    for (int retry = 0; retry < 30 && g_btn_fd < 0; retry++) {
        g_btn_fd = open(BTN_EVENT_DEV, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (g_btn_fd < 0) {
            usleep(100000);
        }
    }
    if (g_btn_fd < 0) {
        perror("open " BTN_EVENT_DEV);
        return 1;
    }
    printf("[+] Listening on %s for physical buttons...\n", BTN_EVENT_DEV);

    pthread_t th_power, th_repeat;
    start_thread(&th_power, power_manager, "power manager"); /* without it: no blank, no suspend */
    start_thread(&th_repeat, key_repeat_thread, "key repeat"); /* without it: held keys do not repeat */
    remote_ir_init(); /* the IR config the Hub sent before, and the IR worker */

    if (!is_remote_paired() && g_current_view != VIEW_PAIRING) {
        g_current_view = VIEW_NOT_PAIRED;
    }
    render_screen();

    remote_wdt_init();

    uint64_t last_sync_query_ms = 0;
    while (g_running) {
        fd_set rfds;
        FD_ZERO(&rfds);
        int max_fd = -1;

        if (g_btn_fd >= 0) {
            FD_SET(g_btn_fd, &rfds);
            if (g_btn_fd > max_fd) max_fd = g_btn_fd;
        }
        if (g_touch_fd >= 0) {
            FD_SET(g_touch_fd, &rfds);
            if (g_touch_fd > max_fd) max_fd = g_touch_fd;
        }
        /* The app of a remote plugin sent a frame or a message */
        int app_fd = remote_plugin_app_fd();
        if (app_fd >= 0) {
            FD_SET(app_fd, &rfds);
            if (app_fd > max_fd) max_fd = app_fd;
        }
        /* Another thread lit or ended the send indicator (remote_link.h) */
        int tx_wake_fd = link_tx_wake_fd();
        if (tx_wake_fd >= 0) {
            FD_SET(tx_wake_fd, &rfds);
            if (tx_wake_fd > max_fd) max_fd = tx_wake_fd;
        }
        uint64_t standby_s = (s_last_blank_time_ms > 0) ? (get_boot_ms() - s_last_blank_time_ms) / 1000 : 0;
        bool is_docked = is_remote_docked();
        bool allow_gyro_wake = remote_gyro_wake_allowed();
        if (g_gyro_fd >= 0 && !g_screen_on && g_gyro_enabled && allow_gyro_wake) {
            FD_SET(g_gyro_fd, &rfds);
            if (g_gyro_fd > max_fd) max_fd = g_gyro_fd;
        }

        struct timeval tv;
        bool in_deep = false;
        if (g_screen_on && (ui_scroll_settling() || g_screen_dirty || transition_active())) {
            tv.tv_sec = 0;
            tv.tv_usec = 0; /* draw now; fb_present() paces transitions and scroll frames */
        } else if (g_screen_on) {
            tv.tv_sec = 0;
            tv.tv_usec = 100000;
            if (s_nav_hold_code != 0) { /* wake in time for the next step of a held rocker */
                uint64_t now = get_monotonic_ms();
                uint64_t wait_ms = s_nav_hold_next_ms > now ? s_nav_hold_next_ms - now : 0;
                if (wait_ms < 100) tv.tv_usec = (suseconds_t)(wait_ms * 1000);
            } else {
                uint64_t held_ms = 0;
                if (remote_held_key_info(NULL, &held_ms, NULL) && held_ms < 220) {
                    uint64_t rem = held_ms < 200 ? (200 - held_ms) : 20;
                    if (rem < 100) tv.tv_usec = (suseconds_t)(rem * 1000);
                }
            }
            /* wake when the send indicator goes out or turns back from red */
            int tx_ms = link_tx_next_ms(get_monotonic_ms());
            if (tx_ms >= 0 && tx_ms < tv.tv_usec / 1000) tv.tv_usec = (suseconds_t)(tx_ms * 1000);
            /* and when a still finger's press highlight is due */
            int press_ms = ui_press_wait_ms(get_monotonic_ms());
            if (press_ms >= 0 && press_ms < tv.tv_usec / 1000) tv.tv_usec = (suseconds_t)(press_ms * 1000);
        } else {
            in_deep = remote_deep_standby_due(standby_s) && get_monotonic_ms() >= g_suspend_hold_until_ms;
            tv.tv_sec = (!is_docked && in_deep) ? 30 : 2;
            tv.tv_usec = 0;
        }
        int sel = select(max_fd + 1, &rfds, NULL, NULL, &tv);
        if (sel < 0) {
            if (errno == EINTR) continue;
            break;
        }

        uint64_t now_ms = get_monotonic_ms();
        ui_press_tick(now_ms);
        remote_wdt_ping();
        if (tx_wake_fd >= 0 && FD_ISSET(tx_wake_fd, &rfds)) link_tx_wake_drain();
        /* the saved pairing too: after a boot the Hub's address is only learned over the link,
         * so requiring it left the remote one sync attempt to find the Hub */
        bool has_paired_hub = is_remote_paired();
        if (g_rf_fd >= 0 && g_pairing_state != 1 && has_paired_hub && !g_is_syncing_config && !g_is_ota_updating) {
            /* Keep the screen dark during background polls so docked/standby remotes sync silently.
             * Off the dock, poll every 60 s in light standby to preserve Elite battery life. */
            uint64_t sync_interval_ms = g_screen_on ? 800 : (is_docked ? 10000 : (!in_deep ? 60000 : 0));
            if (sync_interval_ms > 0 && now_ms - last_sync_query_ms >= sync_interval_ms) {
                rf_send_sync_query();
                last_sync_query_ms = now_ms;
            }
        }

        static uint64_t last_reconnect_pulse_ms = 0;
        if (!g_rf_link_connected && g_screen_on && g_rf_fd >= 0 && g_pairing_state != 1 && has_paired_hub && (now_ms - last_reconnect_pulse_ms >= 2000)) {
            rf_wake_and_reconnect();
            last_reconnect_pulse_ms = now_ms;
        }


        if (g_current_view == VIEW_PAIRING) rf_retry_device_info(now_ms);
        pair_combo_check(now_ms);
        remote_ha_tick(now_ms);

        if (g_act_key_down_ms > 0 && !g_act_key_long_fired && now_ms - g_act_key_down_ms >= ACT_KEY_LONG_MS) {
            g_act_key_long_fired = true;
            printf("[*] Activities key held: opening the menu\n");
            ui_menu_open();
        }

        if (s_nav_hold_code != 0 && now_ms >= s_nav_hold_next_ms) {
            /* the kernel's key state ends it too: a release that was never read would move the
             * selection (and keep the screen on) until the next key */
            if (!g_screen_on || g_menu_open || ui_help_active() || ui_sleep_active() || !remote_hard_key_down(s_nav_hold_code)) {
                s_nav_hold_code = 0; /* the release can come while the screen is dark or the menu open */
            } else if (!g_is_switching_activity && !g_is_syncing_config && !g_is_ota_updating) {
                /* the gates a key event passes: an overlay pauses the steps */
                handle_navigation_key(s_nav_hold_step, 2);
                s_nav_hold_next_ms = now_ms + NAV_HOLD_REPEAT_MS;
            } else {
                s_nav_hold_next_ms = now_ms + NAV_HOLD_REPEAT_MS;
            }
        }

        static uint64_t last_progress_render_ms = 0;
        if (g_is_switching_activity) {
            /* g_switching_start_ms can be newer than now_ms: the RF thread starts the overlay */
            /* A switch the Hub announced ends with its end notice; this is the fallback when
               that notice is lost. Without the announcement (older Hub) the estimate ends it. */
            uint64_t switch_grace_ms = g_switch_hub_started ? 10000 : 400;
            /* and not while the Hub still answers that the switch runs: closed early, the next
               answer would open the screen again from zero */
            bool hub_still_switching = g_switch_hub_started && ms_since(now_ms, g_switch_hub_heard_ms) <= 10000;
            if (ms_since(now_ms, g_switching_start_ms) > (uint64_t)g_switching_total_ms + switch_grace_ms &&
                !hub_still_switching) {
                printf("[*] Activity switch complete (elapsed %llums), unlocking screen\n", (unsigned long long)ms_since(now_ms, g_switching_start_ms));
                g_is_switching_activity = false;
                g_switch_hub_started = false;
                g_last_switch_completed_ms = now_ms;
                strncpy(g_last_switch_target_id, g_switching_target_id, sizeof(g_last_switch_target_id) - 1);
                remote_show_switch_target();
                g_screen_dirty = true;
            } else if (now_ms - last_progress_render_ms >= 100) {
                g_screen_dirty = true;
                last_progress_render_ms = now_ms;
            }
        }

        static uint64_t last_usb_check_ms = 0;
        uint32_t usb_check_interval = g_usb_connected ? 1000 : 2500;
        if (now_ms - last_usb_check_ms >= usb_check_interval) {
            last_usb_check_ms = now_ms;
            bool usb_now = g_usb_connected;
            if (read_usb_hardware_connected(&usb_now) && usb_now != g_usb_connected) {
                g_usb_connected = usb_now;
                if (g_usb_connected) {
                    log_power_debug("[+] USB cable plugged: starting USB Ethernet and Dropbear...\n");
                    start_usbeth_and_dropbear();
                } else {
                    log_power_debug("[-] USB cable disconnected: stopping Dropbear and USB Ethernet...\n");
                    stop_usbeth_and_dropbear();
                }
                g_screen_dirty = true;
            }
        }

        /* A link that came (back) up: report the battery at once, a Hub that restarted has none */
        static bool s_link_was_up = false;
        if (g_rf_link_connected && !s_link_was_up) remote_battery_request_report(&g_batt_report);
        s_link_was_up = g_rf_link_connected;
        /* The battery read takes about 4 ms, so it waits until a drag or settle ends */
        if (g_rf_fd >= 0 && g_rf_link_connected && !g_is_ota_updating && !ui_scroll_active()) {
            read_remote_battery();
            if (remote_battery_report_due(&g_batt_report, get_boot_ms(), g_battery_info.percent,
                                         g_battery_info.charging != 0, g_screen_on)) {
                send_battery_status_rf();
                remote_power_report_sent();
            }
        }

        static uint64_t last_version_report_ms = 0;
        if (g_screen_on && g_rf_fd >= 0 && g_rf_link_connected && !g_is_ota_updating) {
            if (last_version_report_ms == 0 || (now_ms - last_version_report_ms >= 86400000ULL)) {
                last_version_report_ms = now_ms;
                send_version_report_rf();
            }
        }

        ui_help_tick(now_ms);
        ui_sleep_tick(now_ms);
        remote_stream_tick(now_ms);
        remote_blob_tick(now_ms);
        remote_ir_tick(now_ms);
        ui_ir_learn_tick(now_ms);
        if (g_touch_is_down) screen_btn_touch_tick(now_ms);
        {
            static bool s_hold_pill_drawn = false;
            uint64_t p_held_ms = 0;
            bool p_held_show = remote_held_key_info(NULL, &p_held_ms, NULL) && p_held_ms >= 200;
            if (p_held_show != s_hold_pill_drawn) {
                s_hold_pill_drawn = p_held_show;
                g_screen_dirty = true;
            }
        }

        if (g_confirm_pending_idx >= 0 && now_ms >= g_confirm_pending_deadline_ms) {
            g_confirm_pending_idx = -1;
            g_confirm_restart = false;
            g_screen_dirty = true;
        }
        if (g_confirm_pending_rf_code != 0 && now_ms >= g_confirm_pending_rf_deadline_ms) {
            g_confirm_pending_rf_code = 0;
            g_confirm_pending_rf_deadline_ms = 0;
            g_screen_dirty = true;
        }
        if (g_confirm_pending_btn_idx >= 0 && now_ms >= g_confirm_pending_btn_deadline_ms) {
            g_confirm_pending_btn_ctype = 0;
            g_confirm_pending_btn_idx = -1;
            g_confirm_pending_btn_deadline_ms = 0;
            g_screen_dirty = true;
        }

        static uint64_t last_link_check_ms = 0;
        static link_quality_t last_link = { LINK_NO_HUB, 0, -1, -1 };
        if (g_screen_on && now_ms - last_link_check_ms >= (g_link_panel_open ? 500 : 1000)) {
            last_link_check_ms = now_ms;
            link_quality_t q;
            link_quality(now_ms, &q);
            if (g_link_panel_open || q.state != last_link.state || q.bars != last_link.bars) g_screen_dirty = true;
            last_link = q;
        }

        static int last_rendered_minute = -1;
        time_t cur_time = time(NULL);
        struct tm *tm_cur = localtime(&cur_time);
        int cur_min = tm_cur ? tm_cur->tm_min : 0;
        if (cur_min != last_rendered_minute && g_screen_on) {
            last_rendered_minute = cur_min;
            g_screen_dirty = true;
        }

        /* Config sync watchdog: if a sync is active and no packets arrived for 15s (with total) or 30s (without total) */
        pthread_mutex_lock(&g_sync_lock);
        uint64_t last_sync_packet_ms = g_sync_last_packet_ms;
        uint64_t silent_ms = (now_ms > last_sync_packet_ms) ? (now_ms - last_sync_packet_ms) : 0;
        bool restore_config = false;
        if (g_is_syncing_config && silent_ms >= (g_sync_total > 0 ? 15000 : 30000)) {
            printf("[!] Config sync stalled (%llus without packets). Unlocking UI.\n",
                   (unsigned long long)(silent_ms / 1000));
            g_is_syncing_config = false;
            g_sync_failed_ms = now_ms;
            restore_config = true;
        }
        pthread_mutex_unlock(&g_sync_lock);
        if (restore_config) {
            if (g_has_hub_config) {
                init_act_triggers();
                load_rf_config();
                /* the sync emptied the Home Assistant states: the Hub sends them again after a report */
                send_version_report_rf();
            }
            g_screen_dirty = true;
        }

        /* Keep sync overlay animated while input is locked */
        static uint64_t last_sync_render_ms = 0;
        if (g_is_syncing_config && now_ms - last_sync_render_ms >= 500) {
            last_sync_render_ms = now_ms;
            g_screen_dirty = true;
        }

        static uint64_t last_ota_stall_sync_ms = 0;
        static uint64_t last_ota_draw_ms = 0;
        static bool ota_draw_valid = false;
        static ota_stage_t last_ota_stage = OTA_RECEIVING;
        static uint32_t last_ota_kb = 0;
        static uint32_t last_ota_pct = 0;
        static bool last_ota_waiting = false;
        if (g_is_ota_updating) {
            /* The receiver thread stamps each chunk; a chunk that arrived after now_ms was read
             * is newer than now_ms, and an unsigned now_ms - stamp wrapped to a "timeout" that
             * dropped the remote out of OTA mode mid-transfer */
            ota_progress_t progress = ota_progress();
            uint64_t ota_quiet_ms = progress.stage == OTA_RECEIVING ? ms_since(now_ms, progress.last_packet_ms) : 0;
            bool waiting = progress.stage == OTA_RECEIVING && progress.last_packet_ms != 0 && ota_quiet_ms > 4000;
            if (g_screen_on) {
                bool redraw = false;
                if (progress.stage == OTA_RECEIVING && progress.total > 0) {
                    uint32_t kb = progress.received / 1024;
                    uint32_t pct = (uint32_t)((uint64_t)progress.received * 100 / progress.total);
                    if (!ota_draw_valid || progress.stage != last_ota_stage || waiting != last_ota_waiting) {
                        redraw = true;
                    } else if ((kb != last_ota_kb || pct != last_ota_pct) &&
                               ms_since(now_ms, last_ota_draw_ms) >= OTA_TRANSFER_REDRAW_MS) {
                        redraw = true;
                    }
                    if (redraw) {
                        last_ota_kb = kb;
                        last_ota_pct = pct;
                    }
                } else if (progress.stage == OTA_CHECKING || progress.stage == OTA_INSTALLING ||
                           (progress.stage == OTA_RECEIVING && progress.total == 0)) {
                    if (!ota_draw_valid || progress.stage != last_ota_stage ||
                        ms_since(now_ms, last_ota_draw_ms) >= OTA_FRAME_MS) {
                        redraw = true;
                    }
                } else if (!ota_draw_valid || progress.stage != last_ota_stage) {
                    redraw = true;
                }
                if (redraw) {
                    last_ota_draw_ms = now_ms;
                    last_ota_stage = progress.stage;
                    last_ota_waiting = waiting;
                    ota_draw_valid = true;
                    g_screen_dirty = true;
                }
            }
            if (ota_quiet_ms >= 5000 && now_ms - last_ota_stall_sync_ms >= 10000) {
                last_ota_stall_sync_ms = now_ms;
                rf_wake_and_reconnect();
            }
            if (ota_quiet_ms >= 60000) ota_check_timeout();
        } else {
            ota_draw_valid = false;
        }
        remote_plugin_tick(); /* a quiet plugin blob, the running app */

        /* Redraw once when the charging page times out */
        if (g_charging_page_until_ms != 0 && !ui_charging_page_active()) {
            g_charging_page_until_ms = 0;
            g_screen_dirty = true;
        }

        static bool s_notice_active = false;
        if (g_notice_until_ms > 0) {
            if (now_ms < g_notice_until_ms) {
                s_notice_active = true;
            } else if (s_notice_active) {
                s_notice_active = false;
                g_notice_until_ms = 0;
                g_screen_dirty = true;
            }
        }

        if (g_screen_on && g_current_view == VIEW_SETTINGS && g_settings_subview == SETTINGS_VIEW_SUSPEND && g_suspend_countdown_start_ms > 0) {
            uint64_t elapsed_s = (now_ms - g_suspend_countdown_start_ms) / 1000;
            if (elapsed_s >= 10) {
                g_suspend_countdown_start_ms = 0;
                trigger_manual_suspend_to_ram();
                /* Back on the page the countdown was started from, at its item */
                g_settings_subview = SETTINGS_VIEW_POWER;
                g_selected_sub_item = SETTINGS_POWER_SUSPEND_ITEM;
                g_screen_dirty = true;
            } else {
                static uint64_t s_last_cd_render = 0;
                if (now_ms - s_last_cd_render >= 200) {
                    g_screen_dirty = true;
                    s_last_cd_render = now_ms;
                }
            }
        }

        if (home_scroll_tick(get_monotonic_ms())) g_screen_dirty = true;
        if (list_scroll_tick(get_monotonic_ms())) g_screen_dirty = true;
        theme_schedule_tick(time(NULL));
        ui_send_indicator_tick(get_monotonic_ms());
        if (g_screen_dirty && g_screen_on) {
            render_screen();
        } else if (g_screen_on && sel == 0) {
            /* A ready key or touch wins over the next flip. */
            transition_tick();
        }

        frame_timing_poll();
        static uint64_t last_log_check_ms = 0;
        if (now_ms - last_log_check_ms >= 60000) {
            last_log_check_ms = now_ms;
            remote_log_rotate(REMOTE_UI_LOG, REMOTE_UI_LOG_MAX);
        }
        if (root_trigger("/tmp/trigger_rf_pair")) {
            printf("[*] External trigger: starting RF pairing...\n");
            rf_start_pairing();
            g_screen_dirty = true;
        }
        if (root_trigger("/tmp/trigger_wake")) {
            printf("[*] External trigger: waking the screen\n");
            reset_idle_timer();
        }
        if (root_trigger("/tmp/trigger_rf_unpair")) {
            printf("[*] External trigger: unpairing Remote & wiping bonding...\n");
            rf_unpair();
            g_screen_dirty = true;
        }

        /* 1. Physical Buttons (event0) */
        if (g_btn_fd >= 0 && FD_ISSET(g_btn_fd, &rfds)) {
            struct input_event ev;
            bool key_woke = false; /* a press found the screen off: light it after the key */
            for (;;) {
                if (read(g_btn_fd, &ev, sizeof(ev)) != sizeof(ev)) {
                    if (!key_woke) break;
                    /* The key events that were waiting are handled: light the screen, then look
                     * once more, so a release that comes during the unblank goes out before the
                     * first frame is drawn */
                    key_woke = false;
                    remote_key_wake_screen();
                    continue;
                }
                if (ev.type == EV_KEY) {
                    if (!g_screen_on && (ev.value == 1 || key_woke)) {
                        /* A press with the screen off: the key first. Only the idle timer and the
                         * radio now, then the key is handled below as with the screen on, and the
                         * screen is lit when no key event is waiting any more. Waking the screen
                         * first cost the key the whole unblank and a full frame. */
                        if (!key_woke) remote_key_wake_radio();
                        key_woke = true;
                    } else {
                        reset_idle_timer();
                    }
                    /* The release of the key held over RF always goes out: an overlay, a view
                     * change or a blank screen would drop it below, and the hold repeats would
                     * go on until the next key */
                    if (ev.value == 0) remote_key_held_reset();
                    pair_combo_key_event(ev.code, ev.value);
                    if (ev.value == 0 && remote_release_held_rf_key(ev.code)) continue;
                    if (ev.value == 0 && ev.code == s_nav_hold_code) s_nav_hold_code = 0;

                    /* A new press means the release was missed; it acts as usual */
                    if (key_swallowed(ev.code)) {
                        key_set_swallowed(ev.code, ev.value == 2);
                        if (ev.value != 1) continue;
                    }

                    /* Off twice: the second one during the first one's switch screen */
                    if (g_is_switching_activity && ev.value == 1 && g_beside_activity_id[0] &&
                        strcmp(g_switching_target_id, "-1") == 0) {
                        const activity_trigger_btn_t *off = remote_key_trigger(linux_to_harmony_rf_key(ev.code));
                        if (off && (off->atype == 0x03 || strcmp(off->target_act_id, "-1") == 0)) trigger_power_off_all();
                    }
                    if (g_is_switching_activity || g_is_syncing_config || g_is_ota_updating) continue;

                    if (ev.value == 1 && (ui_charging_page_dismiss() || ui_key_hint_dismiss())) {
                        key_set_swallowed(ev.code, true);
                        continue;
                    }
                    if (ev.value == 1) ui_link_panel_dismiss(); /* the key still acts */

                    uint16_t rf_code = linux_to_harmony_rf_key(ev.code);
                    /* A key with a navigation role (below) is that role's step for the overlays too:
                     * with Select on Play, Play is OK in the open menu, not a key for the page behind */
                    int nav_role = nav_role_of_key(rf_code);
                    int ov_code = nav_role >= 0 ? nav_role_overlay_code(nav_role) : ev.code;
                    bool ok_key = ov_code == 148 || ov_code == 352 || ov_code == 28;
                    /* The open menu takes the D-pad, OK and Back; releases pass through. Left and
                     * Right as navigation keys do nothing there, not a step of the page behind */
                    if (g_menu_open && ev.value != 0 &&
                        (ui_menu_handle_key(ov_code) || nav_role == RF_NAV_ROLE_LEFT || nav_role == RF_NAV_ROLE_RIGHT))
                        continue;
                    /* Help takes the D-pad, OK and Back; other keys, such as volume, still act */
                    if (!g_menu_open && ui_help_active() && ev.value != 0) {
                        /* held or not, one press of OK sends one fix or answer */
                        if (ev.value == 2 && ok_key) continue;
                        if (ui_help_handle_key(ov_code)) continue;
                    }
                    /* The Sleep Timer screen too */
                    if (!g_menu_open && ui_sleep_active() && ev.value != 0 && ui_sleep_handle_key(ov_code)) continue;
                    /* The Apps picker too; an app in front takes the keys its manifest lists (its
                       own codes, before the navigation roles below), and Back leaves it
                       (remote_plugin_app.c); the rest goes on as always */
                    if (!g_menu_open && ui_apps_active() && ev.value != 0 &&
                        (ui_apps_handle_key(ov_code) || nav_role == RF_NAV_ROLE_LEFT || nav_role == RF_NAV_ROLE_RIGHT))
                        continue;
                    if (remote_plugin_app_key(ev.code, ev.value)) continue;

                    /* OK (KEY_PROG1, the D-pad OK, Enter), or the activity's Select navigation key,
                       sends a device-page entry waiting for its confirm before the key can reach
                       the Hub, whatever the navigation keys and touch; the rest of that press
                       (repeat, release) goes nowhere. A key with another role does that role. */
                    if (ok_key && ev.value == 1 && device_browser_ok_confirm()) {
                        key_set_swallowed(ev.code, true);
                        render_screen();
                        continue;
                    }

                    /* The capacitive Activities (364) and Devices (102) keys have no RF code: when
                       they arrive here and not on the touch device, they drive the screen on every
                       view (handle_navigation_key checks the cap button setting) */
                    if (ev.code == 102 || ev.code == 364) {
                        handle_navigation_key(ev.code, ev.value);
                        continue;
                    }

                    /* A key with a navigation role here drives the screen and never reaches the Hub: the
                     * running activity's navigation keys (none running: the no-activity keys), and
                     * without touch, and in Settings and Pairing, the old keys for the roles left
                     * without one (nav_role_of_key()). With an app in front, a key it does not take
                     * goes to the Hub as always, role or not; only the Back role leaves the app
                     * (docs/REMOTE_PLUGINS.md, Keys) */
                    if (nav_role >= 0 && (nav_role == RF_NAV_ROLE_BACK || !remote_plugin_app_foreground())) {
                        nav_key_event(ev.code, nav_role, ev.value);
                        continue;
                    }

                    if (rf_code != 0) {
                        /* A key that starts or stops an activity, or opens Help or the Sleep Timer,
                         * acts on its press; any other goes to the Hub, held until its release
                         * (remote_input.c, shared with the number pad and the gesture screen) */
                        if (ev.value == 1) remote_key_down(rf_code);
                        else if (ev.value == 0 && !remote_key_trigger(rf_code)) remote_key_up(rf_code);
                    }
                }
            }
        }

        /* 2. Touchscreen & Capacitive Buttons (event2) */
        if (g_touch_fd >= 0 && FD_ISSET(g_touch_fd, &rfds)) {
            struct input_event ev;
            while (read(g_touch_fd, &ev, sizeof(ev)) == sizeof(ev)) {
                if (ev.type == EV_KEY && ev.value == 0 && (ev.code == 102 || ev.code == 364)) remote_key_held_reset();
                if (!g_screen_on) {
                    bool should_wake = false;
                    if (ev.type == EV_KEY && ev.value == 1) {
                        if (g_cap_buttons_enabled && (ev.code == 102 || ev.code == 364)) {
                            should_wake = true;
                        } else if (g_touch_enabled && ev.code == 330) {
                            should_wake = true;
                        }
                    } else if (g_touch_enabled && ev.type == EV_ABS) {
                        if (ev.code == ABS_PRESSURE && ev.value > 0) {
                            should_wake = true;
                        } else if (ev.code == ABS_X || ev.code == ABS_Y) {
                            should_wake = true;
                        }
                    }
                    if (should_wake) {
                        log_power_debug("[*] Touch / Cap button wake event: type=%d, code=%d, val=%d\n",
                                        ev.type, ev.code, ev.value);
                        reset_idle_timer();
                        if (g_screen_on && !(ev.type == EV_KEY && (ev.code == 102 || ev.code == 364))) {
                            /* The touch only wakes: what it held since before the blank goes up, and
                             * the rest of it, to its lift, goes to nothing */
                            ui_press_cancel();
                            ha_slider_touch_cancel();
                            home_scroll_cancel();
                            list_scroll_cancel();
                            screen_btn_touch_up();
                            gestures_screen_off_lift();
                            g_touch_is_down = true;
                            g_touch_need_down_latch = false;
                            s_touch_swallowed = true;
                        }
                    }
                    /* A lift with the screen off still ends the touch: a swipe's key it held goes
                     * up (the gesture screen), whatever blanked the screen under the finger */
                    if ((ev.type == EV_KEY && ev.code == 330 && ev.value == 0) ||
                        (ev.type == EV_ABS && ev.code == ABS_PRESSURE && ev.value == 0)) {
                        g_touch_is_down = false;
                        g_touch_need_down_latch = false;
                        ui_press_cancel();
                        ha_slider_touch_cancel();
                        s_touch_swallowed = false;
                        gestures_screen_off_lift();
                    }
                    continue;
                }
                if (ev.type == EV_KEY) {
                    if (ev.code == 102 || ev.code == 364) {
                        if (!g_cap_buttons_enabled) continue;
                        printf("[*] Capacitive key pressed (event2): code=%d val=%d\n", ev.code, ev.value);
                        reset_idle_timer();
                        if (ev.value == 1) ui_link_panel_dismiss();
                        handle_navigation_key(ev.code, ev.value);
                        continue;
                    }
                    if (!g_touch_enabled) continue;
                    if (ev.code == 330) {
                        printf("[*] Touch BTN_TOUCH: val=%d at (%d, %d)\n", ev.value, g_touch_cur_x, g_touch_cur_y);
                        if (ev.value == 0) {
                            if (g_touch_is_down) touch_released();
                        } else {
                            if (!g_touch_is_down) {
                                s_touch_swallowed = g_screen_fading_out;
                                g_touch_is_down = true;
                                g_touch_need_down_latch = true;
                            }
                            reset_idle_timer();
                        }
                    }
                } else if (ev.type == EV_ABS) {
                    if (!g_touch_enabled) continue;
                    if (ev.code == ABS_X || ev.code == ABS_MT_POSITION_X) {
                        g_touch_cur_x = touch_scale(ev.value, s_touch_max_x, FB_WIDTH);
                    } else if (ev.code == ABS_Y || ev.code == ABS_MT_POSITION_Y) {
                        g_touch_cur_y = touch_scale(ev.value, s_touch_max_y, FB_HEIGHT);
                    } else if (ev.code == ABS_PRESSURE) {
                        if (ev.value > 0) {
                            if (!g_touch_is_down) s_touch_swallowed = g_screen_fading_out;
                            reset_idle_timer();
                            if (!g_touch_is_down) {
                                g_touch_is_down = true;
                                g_touch_need_down_latch = true;
                            }
                        } else {
                            if (g_touch_is_down) touch_released();
                        }
                    }
                } else if (ev.type == EV_SYN) {
                    if (s_touch_swallowed) {
                        g_touch_need_down_latch = false; /* the touch only keeps the screen on */
                    } else if (g_touch_need_down_latch && g_touch_is_down) {
                        g_touch_down_x = g_touch_cur_x;
                        g_touch_down_y = g_touch_cur_y;
                        g_touch_down_ms = get_monotonic_ms();
                        s_page_drag = false;
                        g_touch_need_down_latch = false;
                        printf("[*] Touch DOWN latched on SYN at (%d, %d)\n", g_touch_down_x, g_touch_down_y);
                        ui_press_begin();
                        /* The gesture screen and the activity screen's handle take their touches
                         * whole: no list or page scrolls under them */
                        if (!gestures_touch_down(g_touch_down_x, g_touch_down_y)) {
                            home_scroll_touch_down(g_touch_down_x, g_touch_down_y, g_touch_down_ms);
                            list_scroll_touch_down(g_touch_down_x, g_touch_down_y, g_touch_down_ms);
                            screen_btn_touch_down(g_touch_down_x, g_touch_down_y, g_touch_down_ms);
                            ha_slider_touch_down(g_touch_down_x, g_touch_down_y);
                        }
                    } else if (g_touch_is_down && gestures_touch_active()) {
                        /* a swipe goes to the Hub while the finger moves, not when it lifts */
                        gestures_touch_move(g_touch_cur_x, g_touch_cur_y);
                    } else if (g_touch_is_down && !s_page_drag &&
                               ha_slider_touch_move(g_touch_cur_x, g_touch_cur_y)) {
                        /* a Home Assistant slider follows the finger; the page stays */
                    } else if (g_touch_is_down) {
                        uint64_t ms = get_monotonic_ms();
                        if (abs(g_touch_cur_x - g_touch_down_x) > touch_tap_slop() ||
                            abs(g_touch_cur_y - g_touch_down_y) > touch_tap_slop()) ui_press_cancel();
                        if (!s_page_drag) {
                            screen_btn_touch_move(g_touch_cur_x, g_touch_cur_y);
                            if (home_scroll_touch_move(g_touch_cur_x, g_touch_cur_y, ms)) g_screen_dirty = true;
                            if (list_scroll_touch_move(g_touch_cur_x, g_touch_cur_y, ms)) g_screen_dirty = true;
                        }
                        bool first = !s_page_drag;
                        s_page_drag = transition_track_swipe(s_page_drag);
                        /* Show the first preview promptly. Later reports in a
                         * burst coalesce to the most recent finger position. */
                        if (first && s_page_drag) break;
                    }
                }
            }
        }

        /* 3. Accelerometer Hardware Motion Wake (event1 / INT1) */
        if (g_gyro_fd >= 0 && FD_ISSET(g_gyro_fd, &rfds)) {
            struct input_event ev[16];
            ssize_t n = read(g_gyro_fd, ev, sizeof(ev));
            bool allow_gyro_wake = remote_gyro_wake_allowed();
            if (n > 0 && !g_screen_on && g_gyro_enabled && allow_gyro_wake) {
                log_power_debug("[*] Accelerometer INT1 motion interrupt, waking display\n");
                reset_idle_timer(); /* wakes and redraws; no second fb_set_blank(false) */
            }
        }
    }

    flightlog_event("EXIT", "clean=1");
    remote_hardware_cleanup();  /* init.sh stop sends SIGTERM first, which ends the main loop */

    return 0;
}
