/*
 * test_remote_key_wake.c - the remote's main loop (the real remote_main.c, its main() renamed)
 * on the mock hardware: hard keys arrive on the button pipe, touches on the touch pipe. What the
 * remote does is recorded in order: every write to the radio (the re-sync packet, each frame by
 * type), the unblank of the display (the panel powered up), every drawn frame and the backlight
 * lit. The unblank and the drawing are slowed down by 40 ms each, as a stand-in for the real
 * display, so the order is beyond doubt. The framebuffer blank ioctls are recorded too: by default
 * the panel is powered down at every blank and up at every wake, with Clean Wake on it is never
 * touched.
 *
 * The backlight is lit only after the first frame is shown (a powered-up panel is white until
 * then: the white flash at every wake), and fades up; the idle blank fades it down first.
 *
 * A hard key pressed while the screen is off must reach the Hub first:
 *   radio re-sync, key frame, and only then unblank and first frame.
 * The screen used to be lit first: unblank, two re-syncs, a full frame, then the key frame.
 *
 * Also checked: no second re-sync behind the key frame, a release that is already waiting goes
 * out before the unblank and one that comes during the unblank before the first frame, a touch
 * with the screen off only wakes, and a key with the screen on is sent as before. And on the
 * gesture screen, through the touch device: a swipe's key goes out while the finger moves, is held
 * while it stays, and is released when it lifts.
 *
 * Run with the mock library and a fresh mock root:
 *   HARMONY_MOCK_DIR=<dir> HARMONY_MOCK_ROLE=remote LD_PRELOAD=libmock_hardware.so ./test_remote_key_wake
 * Linked with -Wl,--wrap=system,--wrap=open,--wrap=settimeofday (the helpers remote_ui starts on
 * the device and a few device nodes must never be touched on a host) and
 * -Wl,--wrap=write,--wrap=ioctl,--wrap=render_screen (the record).
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/un.h>

#define main remote_ui_main
#include "../payload/source/remote/remote_main.c"
#undef main

#define KEY_VOLUMEUP_CODE 115
#define RF_VOLUMEUP       0x00E9
#define UNBLANK_MS        40
#define RENDER_MS         40

/* ---- the record ---- */
#define MAX_EVENTS 512
static pthread_mutex_t s_ev_lock = PTHREAD_MUTEX_INITIALIZER;
static struct { char what[12]; uint64_t us; } s_ev[MAX_EVENTS];
static int s_ev_count;

static uint64_t now_us(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000ULL + (uint64_t)ts.tv_nsec / 1000ULL;
}

static void note(const char *what) {
    pthread_mutex_lock(&s_ev_lock);
    if (s_ev_count < MAX_EVENTS) {
        snprintf(s_ev[s_ev_count].what, sizeof(s_ev[0].what), "%s", what);
        s_ev[s_ev_count].us = now_us();
        s_ev_count++;
    }
    pthread_mutex_unlock(&s_ev_lock);
}

static int mark(void) {
    pthread_mutex_lock(&s_ev_lock);
    int n = s_ev_count;
    pthread_mutex_unlock(&s_ev_lock);
    return n;
}

/* Index of the first `what` at or after `from`, -1 when there is none */
static int first(const char *what, int from) {
    int found = -1;
    pthread_mutex_lock(&s_ev_lock);
    for (int i = from; i < s_ev_count && found < 0; i++) {
        if (strcmp(s_ev[i].what, what) == 0) found = i;
    }
    pthread_mutex_unlock(&s_ev_lock);
    return found;
}

static int count(const char *what, int from) {
    int n = 0;
    pthread_mutex_lock(&s_ev_lock);
    for (int i = from; i < s_ev_count; i++) {
        if (strcmp(s_ev[i].what, what) == 0) n++;
    }
    pthread_mutex_unlock(&s_ev_lock);
    return n;
}

static void order(int from, char *out, size_t len) {
    out[0] = '\0';
    pthread_mutex_lock(&s_ev_lock);
    for (int i = from; i < s_ev_count; i++) {
        size_t used = strlen(out);
        if (used + 16 >= len) break;
        snprintf(out + used, len - used, "%s%s", i > from ? " > " : "", s_ev[i].what);
    }
    pthread_mutex_unlock(&s_ev_lock);
}

/* ---- wrapped calls ---- */
int __wrap_system(const char *cmd) { (void)cmd; return 0; }
int __wrap_settimeofday(const struct timeval *tv, const void *tz) { (void)tv; (void)tz; return 0; }

/* No thread can be started while this is set, as with no memory left */
static volatile bool s_no_threads = false;
int __real_pthread_create(pthread_t *th, const pthread_attr_t *attr, void *(*fn)(void *), void *arg);
int __wrap_pthread_create(pthread_t *th, const pthread_attr_t *attr, void *(*fn)(void *), void *arg) {
    return s_no_threads ? EAGAIN : __real_pthread_create(th, attr, fn, arg);
}

/* The backlight's sysfs file while it is open (each write opens it), the writes and the last level */
static int s_backlight_fd = -1;
static volatile int s_bl_writes = 0;
static volatile int s_bl_last = -1;

int __real_open(const char *path, int flags, ...);
int __wrap_open(const char *path, int flags, ...) {
    mode_t mode = 0;
    if (flags & O_CREAT) {
        va_list ap;
        va_start(ap, flags);
        mode = (mode_t)va_arg(ap, int);
        va_end(ap);
    }
    /* never the host's own nodes and files */
    if (path && (strcmp(path, "/dev/watchdog") == 0 ||
                 strcmp(path, "/dev/input/event3") == 0 || strcmp(path, "/etc/TZ") == 0 ||
                 strncmp(path, "/var/run/", 9) == 0)) {
        errno = ENOENT;
        return -1;
    }
    int fd = __real_open(path, flags, mode);
    if (path && strcmp(path, BACKLIGHT_SYSFS) == 0) s_backlight_fd = fd;
    else if (fd >= 0 && fd == s_backlight_fd) s_backlight_fd = -1; /* the number was reused */
    return fd;
}

/* Every write to the radio: the re-sync packet (0x12 ...) or a frame (0x20, mode|slot, 0x12, ...) */
ssize_t __real_write(int fd, const void *buf, size_t n);
ssize_t __wrap_write(int fd, const void *buf, size_t n) {
    if (fd >= 0 && fd == s_backlight_fd && buf && n > 0) {
        /* the first step of a fade up (or a lit level) after a dark one */
        static bool s_lit = true;
        bool lit = ((const char *)buf)[0] != '0';
        s_bl_writes++;
        s_bl_last = atoi((const char *)buf);
        if (lit && !s_lit) note("light");
        else if (!lit && s_lit) note("blank");
        s_lit = lit;
    }
    if (fd >= 0 && fd == g_rf_fd && buf) {
        const uint8_t *b = (const uint8_t *)buf;
        if (n == 10 && b[0] == 0x12) note("resync");
        else if (n == 32 && b[0] == 0x20 && b[2] == 0x12) {
            if (b[5] == RF_MSG_BUTTON_PRESS) {
                uint16_t key = (uint16_t)((b[7] << 8) | b[8]);
                if (key == RF_KEY_SWIPE_UP) note(b[9] == 0x01 ? "swipe-press" : (b[9] == 0x02 ? "swipe-hold" : "swipe-rel"));
                else if (key != RF_VOLUMEUP) note("other-key");
                else note(b[9] == 0x01 ? "press" : (b[9] == 0x02 ? "hold" : "release"));
            } else if (b[5] == RF_MSG_ACTIVITY_REQUEST) note("activity");
            else if (b[5] == RF_MSG_SYNC_REQUEST) note("sync");
            else note("frame");
        }
    }
    return __real_write(fd, buf, n);
}

int __real_ioctl(int fd, unsigned long request, void *arg);
int __wrap_ioctl(int fd, unsigned long request, ...) {
    va_list ap;
    va_start(ap, request);
    void *arg = va_arg(ap, void *);
    va_end(ap);
    if (request == FBIOBLANK) {
        bool on = (long)arg == FB_BLANK_UNBLANK;
        note(on ? "panel-on" : "panel-off");
        if (on) {
            note("unblank");
            usleep(UNBLANK_MS * 1000);
        }
    }
    return __real_ioctl(fd, request, arg);
}

void __real_render_screen(void);
void __wrap_render_screen(void) {
    if (g_fb_mem && g_screen_on) { /* otherwise render_screen() returns without drawing */
        note("render");
        usleep(RENDER_MS * 1000);
    }
    __real_render_screen();
}

/* ---- the test ---- */
static int s_failures = 0;
#define CHECK(cond, ...) do { \
    if (cond) { printf("  [ok] "); printf(__VA_ARGS__); printf("\n"); } \
    else { printf("  [FAIL] "); printf(__VA_ARGS__); printf("\n"); s_failures++; } \
} while (0)

static int s_btn_w = -1;   /* writes to /dev/input/event0 */
static int s_touch_w = -1; /* writes to the touchscreen */

static void *run_remote(void *arg) {
    (void)arg;
    char *argv[] = { "remote_ui", NULL };
    remote_ui_main(1, argv);
    return NULL;
}

static void fill_event(struct input_event *ev, uint16_t type, uint16_t code, int32_t value) {
    memset(ev, 0, sizeof(*ev));
    ev->type = type;
    ev->code = code;
    ev->value = value;
}

/* One key event and its EV_SYN, in one write */
static void key_event_code(uint16_t code, int32_t value) {
    struct input_event ev[2];
    fill_event(&ev[0], EV_KEY, code, value);
    fill_event(&ev[1], EV_SYN, 0, 0);
    if (__real_write(s_btn_w, ev, sizeof(ev)) != (ssize_t)sizeof(ev)) perror("write key event");
}

static void key_event(int32_t value) {
    key_event_code(KEY_VOLUMEUP_CODE, value);
}

static void touch_event(uint16_t type, uint16_t code, int32_t value) {
    struct input_event ev;
    fill_event(&ev, type, code, value);
    if (__real_write(s_touch_w, &ev, sizeof(ev)) != (ssize_t)sizeof(ev)) perror("write touch event");
}

static bool wait_for(const char *what, int from, int ms) {
    for (int i = 0; i < ms / 2 && first(what, from) < 0; i++) usleep(2000);
    return first(what, from) >= 0;
}

static bool wait_screen(bool on, int ms) {
    for (int i = 0; i < ms / 5 && g_screen_on != on; i++) usleep(5000);
    return g_screen_on == on;
}

/* The screen goes off the way the idle timeout turns it off (the power thread calls this too).
 * The pause lets the main loop finish what it draws and the re-sync hold of the case before end. */
static int screen_off(void) {
    usleep(250000);
    fb_set_blank(true);
    usleep(20000);
    return mark();
}

/* A touch 150 ms into a fade down, lifted after the fade has stopped */
static void *touch_soon(void *arg) {
    (void)arg;
    usleep(150000);
    touch_event(EV_ABS, ABS_X, 400);
    touch_event(EV_ABS, ABS_Y, 500);
    touch_event(EV_KEY, 330, 1);
    touch_event(EV_SYN, 0, 0);
    usleep(300000);
    touch_event(EV_KEY, 330, 0);
    touch_event(EV_SYN, 0, 0);
    return NULL;
}

static bool blank_file_says_on(const char *md) {
    char path[512], buf[8] = "";
    snprintf(path, sizeof(path), "%s/sysfs/fb0_blank", md);
    FILE *f = fopen(path, "r");
    if (!f) return false;
    if (!fgets(buf, sizeof(buf), f)) buf[0] = '\0';
    fclose(f);
    return buf[0] == '0';
}

int main(void) {
    printf("[*] test_remote_key_wake\n");
    const char *md = getenv("HARMONY_MOCK_DIR");
    if (!md || !md[0] || !getenv("LD_PRELOAD")) {
        printf("[-] run with HARMONY_MOCK_DIR=<fresh dir> HARMONY_MOCK_ROLE=remote LD_PRELOAD=libmock_hardware.so\n");
        return 1;
    }
    setenv("HARMONY_MOCK_ROLE", "remote", 1);
    char path[512];
    mkdir(md, 0777);
    snprintf(path, sizeof(path), "%s/sysfs", md);
    mkdir(path, 0777);

    /* the input devices: pipes this test writes events to */
    snprintf(path, sizeof(path), "%s/btn_pipe", md);
    unlink(path);
    if (mkfifo(path, 0666) != 0) { perror("mkfifo btn_pipe"); return 1; }
    s_btn_w = __real_open(path, O_RDWR | O_NONBLOCK);
    snprintf(path, sizeof(path), "%s/touch_pipe", md);
    unlink(path);
    if (mkfifo(path, 0666) != 0) { perror("mkfifo touch_pipe"); return 1; }
    s_touch_w = __real_open(path, O_RDWR | O_NONBLOCK);

    /* the radio: /dev/rfspi is this socket for a process in the remote role */
    struct sockaddr_un sun;
    memset(&sun, 0, sizeof(sun));
    sun.sun_family = AF_UNIX;
    snprintf(sun.sun_path, sizeof(sun.sun_path), "%s/remote_rf.sock", md);
    unlink(sun.sun_path);
    int srv = socket(AF_UNIX, SOCK_STREAM, 0);
    if (srv < 0 || bind(srv, (struct sockaddr *)&sun, sizeof(sun)) != 0 || listen(srv, 1) != 0) {
        perror("radio socket");
        return 1;
    }

    /* 0. No thread for the fades: the level is set at once, or a wake would stay dark. The wakes
     *    below fade, so the next request has started the thread. */
    printf("[-] the backlight without a thread for its fades\n");
    s_no_threads = true;
    set_backlight_level(0);
    backlight_fade_to(3, BL_FADE_IN_MS);
    CHECK(s_bl_last == 18 && backlight_current_raw() == 18, "a level is set at once (%d, want 18)", s_bl_last);
    backlight_fade_to(0, BL_FADE_OUT_MS);
    CHECK(s_bl_last == 0 && backlight_current_raw() == 0, "and so is dark (%d)", s_bl_last);
    s_no_threads = false;

    pthread_t th;
    pthread_create(&th, NULL, run_remote, NULL);
    int radio = accept(srv, NULL, NULL);
    if (radio < 0) { perror("accept"); return 1; }
    for (int i = 0; i < 600 && g_btn_fd < 0; i++) usleep(10000);
    CHECK(g_btn_fd >= 0 && g_rf_fd >= 0, "remote_ui runs on the mock (buttons and radio open)");
    if (g_btn_fd < 0 || g_rf_fd < 0) return 1;
    g_deep_standby_min = 0;       /* no suspend: this is about the screen */
    g_key_hint_pending = false;   /* the first-use hint takes a key by itself */
    CHECK(wait_screen(true, 2000), "the screen is on after the start");
    usleep(300000);
    g_charging_page_until_ms = 0; /* so does the charging page of a power source seen at the start */

    char seq[512];
    int m, press, unblank, render, resync, release;

    /* 1. A hard key with the screen off: radio, key, then the screen */
    printf("[-] a hard key pressed with the screen off\n");
    m = screen_off();
    CHECK(!g_screen_on, "the screen is off");
    key_event(1);
    wait_for("render", m, 1500);
    usleep(120000);
    order(m, seq, sizeof(seq));
    printf("      order: %s\n", seq);
    press = first("press", m);
    unblank = first("unblank", m);
    render = first("render", m);
    resync = first("resync", m);
    CHECK(count("press", m) == 1, "the press is sent, once (%d press frame(s))", count("press", m));
    CHECK(press >= 0 && unblank >= 0 && press < unblank, "the key frame goes out before the unblank of the display");
    CHECK(press >= 0 && render >= 0 && press < render, "and before the first frame is drawn");
    CHECK(resync >= 0 && press >= 0 && resync < press && s_ev[press].us - s_ev[resync].us >= 4500,
          "the radio is re-synced before the key frame, with the chip's 5 ms between them (%.1f ms)",
          (resync >= 0 && press > resync) ? (s_ev[press].us - s_ev[resync].us) / 1000.0 : -1.0);
    CHECK(press >= 0 && count("resync", press) == 0, "no second re-sync behind the key frame (%d)",
          press >= 0 ? count("resync", press) : -1);
    CHECK(g_screen_on && blank_file_says_on(md) && unblank >= 0 && render > unblank,
          "the screen is on afterwards and a frame was drawn");
    CHECK(g_suspend_hold_until_ms > get_monotonic_ms(), "no suspend can start right behind the key");
    int wake = m;
    m = mark();
    key_event(0);
    usleep(150000);
    CHECK(count("release", m) == 1 && count("press", m) == 0 && count("hold", press) == 0,
          "the release of the key that woke the screen: one release frame, no hold frame (%d, %d)",
          count("release", m), count("hold", press));
    wait_for("light", wake, 1500);
    int light = first("light", wake);
    CHECK(light >= 0 && render >= 0 && light > render && s_ev[light].us - s_ev[render].us >= 25000,
          "the backlight is lit only after the first frame is shown, not at the unblank (%.1f ms after it)",
          (light > render && render >= 0) ? (s_ev[light].us - s_ev[render].us) / 1000.0 : -1.0);
    usleep(BL_FADE_IN_MS * 1000 + 100000);
    CHECK(s_bl_last == g_brightness_val * 6, "and it fades up to the set level (%d, want %d)", s_bl_last, g_brightness_val * 6);

    /* 2. A quick tap, press and release both waiting when the remote reads them */
    printf("[-] a quick tap with the screen off, press and release read together\n");
    int later_wakes = mark(); /* the wakes after the first one, which powered the panel up */
    m = screen_off();
    {
        struct input_event ev[4];
        fill_event(&ev[0], EV_KEY, KEY_VOLUMEUP_CODE, 1);
        fill_event(&ev[1], EV_SYN, 0, 0);
        fill_event(&ev[2], EV_KEY, KEY_VOLUMEUP_CODE, 0);
        fill_event(&ev[3], EV_SYN, 0, 0);
        if (__real_write(s_btn_w, ev, sizeof(ev)) != (ssize_t)sizeof(ev)) perror("write tap");
    }
    wait_for("render", m, 1500);
    usleep(120000);
    order(m, seq, sizeof(seq));
    printf("      order: %s\n", seq);
    press = first("press", m);
    release = first("release", m);
    unblank = first("unblank", m);
    CHECK(press >= 0 && release > press && unblank > release && count("press", m) == 1 && count("release", m) == 1,
          "press and release both go out before the unblank");
    CHECK(count("hold", m) == 0 && g_screen_on, "no hold frame, and the screen is on");

    /* 3. The release comes while the display is being unblanked */
    printf("[-] the release arrives during the unblank\n");
    m = screen_off();
    key_event(1);
    usleep(15000);
    key_event(0);
    wait_for("render", m, 1500);
    usleep(120000);
    order(m, seq, sizeof(seq));
    printf("      order: %s\n", seq);
    press = first("press", m);
    release = first("release", m);
    unblank = first("unblank", m);
    render = first("render", m);
    CHECK(press >= 0 && unblank > press && release > unblank && render > release,
          "press, unblank, release, and only then the first frame");
    CHECK(count("press", m) == 1 && count("release", m) == 1 && count("hold", m) == 0, "one press, one release, no hold");

    /* 4. A touch with the screen off only wakes */
    printf("[-] a touch with the screen off\n");
    m = screen_off();
    ui_view_t view_before = g_current_view;
    touch_event(EV_ABS, ABS_X, 400);
    touch_event(EV_ABS, ABS_Y, 500);
    touch_event(EV_KEY, 330, 1);
    touch_event(EV_SYN, 0, 0);
    touch_event(EV_KEY, 330, 0);
    touch_event(EV_SYN, 0, 0);
    wait_for("render", m, 1500);
    usleep(120000);
    order(m, seq, sizeof(seq));
    printf("      order: %s\n", seq);
    CHECK(g_screen_on && first("unblank", m) >= 0 && first("render", m) >= 0 && count("resync", m) >= 1,
          "a touch wakes the screen and the radio");
    CHECK(count("press", m) + count("hold", m) + count("release", m) + count("other-key", m) + count("activity", m) == 0 &&
          g_current_view == view_before, "and does nothing else (no key or activity frame, same view)");

    /* 5. A key with the screen on: as before */
    printf("[-] a hard key with the screen on\n");
    usleep(250000);
    m = mark();
    key_event(1);
    usleep(100000);
    key_event(0);
    usleep(150000);
    order(m, seq, sizeof(seq));
    printf("      order: %s\n", seq);
    press = first("press", m);
    release = first("release", m);
    CHECK(count("press", m) == 1 && count("release", m) == 1 && release > press && count("hold", m) == 0,
          "one press frame, then one release frame");
    CHECK(count("unblank", m) == 0 && count("resync", m) == 0, "no wake of the display or the radio");

    /* 6. Clean Wake off (the default, the blanks and wakes above): every blank powers the panel
     *    down and every wake powers it up again */
    printf("[-] the panel's power with Clean Wake off\n");
    CHECK(!g_clean_wake, "Clean Wake is off by default");
    CHECK(count("panel-off", later_wakes) == 3 && count("panel-on", later_wakes) == 3,
          "each of the three blanks powers the panel down and each wake powers it up (%d, %d)",
          count("panel-off", later_wakes), count("panel-on", later_wakes));

    /* 7. Clean Wake on: only the backlight goes off, so the kernel does not initialise the
     *    panel again at the wake (it then shows white until it has settled) */
    printf("[-] a blank and a wake with Clean Wake on\n");
    g_clean_wake = true;
    m = screen_off();
    key_event(1);
    wait_for("render", m, 1500);
    usleep(120000);
    key_event(0);
    usleep(150000);
    order(m, seq, sizeof(seq));
    printf("      order: %s\n", seq);
    wait_for("light", m, 1500);
    CHECK(g_screen_on && first("render", m) >= 0 && first("light", m) > first("render", m),
          "the screen wakes, a frame is drawn and only then is the backlight lit");
    CHECK(count("panel-off", m) == 0 && count("panel-on", m) == 0,
          "the panel is neither powered down nor up (%d, %d)",
          count("panel-off", m), count("panel-on", m));
    g_clean_wake = false;

    /* 7b. The idle blank fades the backlight down, in steps, and then blanks; activity during the
     *     fade stops it and the screen stays on */
    printf("[-] the idle blank fades down\n");
    usleep(BL_FADE_IN_MS * 1000 + 200000);
    int timeout_was = g_timeout_seconds;
    g_timeout_seconds = 0; /* the fades below are this test's: the power thread's idle blank stays out */
    g_last_activity_time = time(NULL) - 1000; /* idle long ago, as at the timeout */
    int writes_before = s_bl_writes;
    uint64_t t_fade = now_us();
    bool blanked = fb_fade_out_and_blank();
    uint64_t fade_ms = (now_us() - t_fade) / 1000;
    CHECK(blanked && !g_screen_on && s_bl_last == 0, "the screen is off and dark afterwards (%d, %d, %d)", blanked, g_screen_on, s_bl_last);
    CHECK(fade_ms >= BL_FADE_OUT_MS - 50 && s_bl_writes - writes_before >= 5,
          "after a fade of %llu ms in %d steps", (unsigned long long)fade_ms, s_bl_writes - writes_before);
    m = mark();
    reset_idle_timer(); /* wakes, as a touch does */
    wait_for("light", m, 1500);
    usleep(BL_FADE_IN_MS * 1000 + 200000);
    g_last_activity_time = time(NULL) - 1000;
    /* on the gesture screen, where any tap is a key (Tap) */
    g_charging_page_until_ms = 0;
    snprintf(g_active_activity_id, sizeof(g_active_activity_id), "%s", "40001");
    CHECK(gestures_open(), "the gesture screen is open for the touch below");
    ui_view_t view_fade = g_current_view;
    m = mark();
    {
        pthread_t toucher;
        pthread_create(&toucher, NULL, touch_soon, NULL);
        blanked = fb_fade_out_and_blank();
        pthread_join(toucher, NULL);
    }
    usleep(BL_FADE_BACK_MS * 1000 + 150000);
    CHECK(!blanked && g_screen_on && s_bl_last == g_brightness_val * 6,
          "a touch during the fade stops it: the screen stays on and comes back to its level (%d)", s_bl_last);
    CHECK(count("press", m) + count("release", m) + count("other-key", m) + count("activity", m) == 0 &&
          g_current_view == view_fade, "and the touch does nothing else, also at its lift (no Tap or other frame, same view)");
    g_timeout_seconds = timeout_was;

    /* 8. The gesture screen, through the touch device and the real main loop: a swipe up goes out
     *    while the finger is still on the screen, hold frames follow while it stays, and the
     *    release when it lifts */
    printf("[-] a swipe held on the gesture screen\n");
    usleep(250000);
    g_charging_page_until_ms = 0;
    snprintf(g_active_activity_id, sizeof(g_active_activity_id), "%s", "40001");
    CHECK(gestures_open(), "the gesture screen opens while an activity runs");
    m = mark();
    touch_event(EV_ABS, ABS_X, 120);
    touch_event(EV_ABS, ABS_Y, 240);
    touch_event(EV_KEY, 330, 1);
    touch_event(EV_SYN, 0, 0);
    for (int y = 230; y >= 140; y -= 10) {
        touch_event(EV_ABS, ABS_Y, y);
        touch_event(EV_SYN, 0, 0);
        usleep(10000);
    }
    usleep(KEY_HOLD_INTERVAL_MS * 1000 * 2 + 150000); /* the finger stays: hold frames */
    int swipe_press = first("swipe-press", m);
    int swipe_rel_early = first("swipe-rel", m);
    int lift = mark();
    touch_event(EV_KEY, 330, 0);
    touch_event(EV_SYN, 0, 0);
    usleep(200000);
    order(m, seq, sizeof(seq));
    printf("      order: %s\n", seq);
    CHECK(swipe_press >= 0 && swipe_rel_early < 0, "SwipeUp goes down while the finger is still on the screen");
    CHECK(count("swipe-hold", m) >= 1 && first("swipe-hold", m) < lift, "hold frames follow while the finger stays (%d)",
          count("swipe-hold", m));
    CHECK(first("swipe-rel", lift) >= 0 && count("swipe-press", m) == 1 && count("swipe-rel", m) == 1,
          "one press, and the release when the finger lifts");
    CHECK(g_current_view == VIEW_GESTURES && count("other-key", m) == 0, "the screen stays up, no other key");

    /* 9. A swipe still held: it keeps the screen on and the remote awake as a held hard key does,
     *    and if the screen goes off under the finger anyway, the lift still releases the key
     *    (#355 review) */
    printf("[-] a swipe held when the screen goes off\n");
    usleep(250000);
    m = mark();
    touch_event(EV_ABS, ABS_X, 120);
    touch_event(EV_ABS, ABS_Y, 240);
    touch_event(EV_KEY, 330, 1);
    touch_event(EV_SYN, 0, 0);
    for (int y = 230; y >= 140; y -= 10) {
        touch_event(EV_ABS, ABS_Y, y);
        touch_event(EV_SYN, 0, 0);
        usleep(10000);
    }
    wait_for("swipe-press", m, 1000);
    CHECK(gestures_key_held() && remote_suspend_blocked(), "the held swipe blocks the idle blank and the suspend");
    screen_off(); /* blanked anyway (past the limit, or by another path) */
    CHECK(!g_screen_on, "the screen is off with the finger still down");
    lift = mark();
    touch_event(EV_KEY, 330, 0);
    touch_event(EV_SYN, 0, 0);
    wait_for("swipe-rel", lift, 1000);
    order(m, seq, sizeof(seq));
    printf("      order: %s\n", seq);
    CHECK(first("swipe-rel", lift) >= 0 && !gestures_key_held() && g_held_rf_code == 0,
          "the lift with the screen off releases the key");
    int holds_at_lift = count("swipe-hold", lift);
    usleep(KEY_HOLD_INTERVAL_MS * 1000 * 2);
    CHECK(count("swipe-hold", lift) == holds_at_lift, "no hold frame after the lift");

    /* The touch that wakes the screen only wakes it: on the pad it is not a Tap */
    m = mark();
    touch_event(EV_ABS, ABS_X, 120);
    touch_event(EV_ABS, ABS_Y, 240);
    touch_event(EV_KEY, 330, 1);
    touch_event(EV_SYN, 0, 0);
    wait_screen(true, 1500);
    usleep(50000);
    touch_event(EV_ABS, ABS_PRESSURE, 40);
    touch_event(EV_SYN, 0, 0);
    usleep(50000);
    touch_event(EV_KEY, 330, 0);
    touch_event(EV_SYN, 0, 0);
    usleep(200000);
    CHECK(g_screen_on && count("other-key", m) == 0 && g_current_view == VIEW_GESTURES,
          "the screen wakes, no Tap goes out");
    m = mark();
    touch_event(EV_ABS, ABS_X, 120);
    touch_event(EV_ABS, ABS_Y, 240);
    touch_event(EV_KEY, 330, 1);
    touch_event(EV_SYN, 0, 0);
    usleep(50000);
    touch_event(EV_KEY, 330, 0);
    touch_event(EV_SYN, 0, 0);
    usleep(200000);
    CHECK(count("other-key", m) == 2, "the next tap is a Tap again (press and release: %d frames)", count("other-key", m));

    /* 10. A finger that was already down when the screen went off wakes it by moving, with no new
     *     down: its lift uses the waking up, and the next tap is a Tap (#355 second review) */
    printf("[-] a finger at rest when the screen goes off, then moved\n");
    usleep(250000);
    touch_event(EV_ABS, ABS_X, 120);
    touch_event(EV_ABS, ABS_Y, 240);
    touch_event(EV_KEY, 330, 1);
    touch_event(EV_SYN, 0, 0);
    usleep(50000);
    screen_off();
    CHECK(!g_screen_on, "the screen is off with the finger at rest");
    touch_event(EV_ABS, ABS_X, 124);
    touch_event(EV_SYN, 0, 0);
    wait_screen(true, 1500);
    usleep(50000);
    touch_event(EV_KEY, 330, 0);
    touch_event(EV_SYN, 0, 0);
    usleep(200000);
    CHECK(g_screen_on, "the move woke the screen");
    m = mark();
    touch_event(EV_ABS, ABS_X, 120);
    touch_event(EV_ABS, ABS_Y, 240);
    touch_event(EV_KEY, 330, 1);
    touch_event(EV_SYN, 0, 0);
    usleep(50000);
    touch_event(EV_KEY, 330, 0);
    touch_event(EV_SYN, 0, 0);
    usleep(200000);
    CHECK(count("other-key", m) == 2, "the next tap is a Tap (press and release: %d frames)", count("other-key", m));


    /* Physical OK confirms a pending touchscreen activity switch. */
    printf("[-] physical OK activity confirmation\n");

    usleep(250000);
    g_timeout_seconds = 0;
    g_charging_page_until_ms = 0;
    g_key_hint_pending = false;
    g_touch_enabled = true;
    g_rf_link_connected = true;
    g_confirm_activity = true;
    g_activity_count = 2;

    snprintf(g_activities[0].id,
             sizeof(g_activities[0].id), "40001");
    snprintf(g_activities[0].name,
             sizeof(g_activities[0].name), "Shield TV");
    snprintf(g_activities[1].id,
             sizeof(g_activities[1].id), "40002");
    snprintf(g_activities[1].name,
             sizeof(g_activities[1].name), "Watch TV");

    const uint16_t ok_codes[] = {KEY_ENTER, KEY_OK};

    for (int nav = 0; nav < 2; nav++) {
        for (int k = 0; k < 2; k++) {
            g_physical_nav_enabled = nav != 0;
            g_current_view = VIEW_ACTIVITIES;
            g_is_switching_activity = false;
            snprintf(g_active_activity_id,
                     sizeof(g_active_activity_id), "40001");

            ui_clear_activity_confirm();
            request_activity_switch_with_confirm(1);

            CHECK(g_confirm_pending_idx == 1,
                  "activity confirmation pending");

            m = mark();
            key_event_code(ok_codes[k], 1);
            wait_for("activity", m, 1000);

            /* Keep OK held until switching has completed, so
             * the input lock cannot hide a leaked repeat or release. */
            for (int i = 0; i < 600 &&
                 g_is_switching_activity; i++) {
                usleep(10000);
            }

            CHECK(!g_is_switching_activity,
                  "activity switch completed while OK held");

            key_event_code(ok_codes[k], 2);
            usleep(50000);
            key_event_code(ok_codes[k], 2);
            usleep(50000);
            key_event_code(ok_codes[k], 0);
            usleep(250000);

            CHECK(count("activity", m) == 1,
                  "OK code %u nav=%d sends exactly one activity request",
                  ok_codes[k], nav);

            CHECK(strcmp(g_switching_target_id, "40002") == 0,
                  "OK selects the requested activity");

            CHECK(g_confirm_pending_idx == -1 &&
                  g_confirm_pending_deadline_ms == 0,
                  "confirmation state is cleared");

            CHECK(count("other-key", m) == 0,
                  "OK press, repeat and release do not reach the Hub");

            g_is_switching_activity = false;
            g_current_view = VIEW_ACTIVITIES;
            ui_clear_activity_confirm();

            m = mark();
            key_event_code(ok_codes[k], 1);
            key_event_code(ok_codes[k], 0);
            usleep(250000);

            CHECK(count("other-key", m) == 2 &&
                  count("activity", m) == 0,
                  "normal OK still sends press and release");
        }
    }

    /* An expired confirmation must not start an activity. */
    g_current_view = VIEW_ACTIVITIES;
    g_physical_nav_enabled = false;
    g_is_switching_activity = false;
    g_confirm_pending_idx = 1;
    g_confirm_pending_deadline_ms = get_monotonic_ms() - 1;

    m = mark();
    key_event_code(KEY_OK, 1);
    key_event_code(KEY_OK, 0);
    usleep(250000);

    CHECK(count("activity", m) == 0 &&
          count("other-key", m) == 2,
          "expired confirmation preserves normal OK behavior");


    /* Physical OK confirms the running activity's power-off tile. */
    printf("[-] physical OK power-off confirmation\n");

    bool saved_footer_navigation = g_theme.footer_navigation;
    g_theme.footer_navigation = true;

    for (int nav = 0; nav < 2; nav++) {
        for (int k = 0; k < 2; k++) {
            g_physical_nav_enabled = nav != 0;
            g_current_view = VIEW_ACTIVITIES;
            g_is_switching_activity = false;
            snprintf(g_active_activity_id,
                     sizeof(g_active_activity_id), "40001");

            ui_clear_activity_confirm();
            power_tile_arm(get_monotonic_ms() + 4000);

            CHECK(power_tile_pending(get_monotonic_ms()),
                  "power-off confirmation pending");

            m = mark();
            key_event_code(ok_codes[k], 1);
            wait_for("activity", m, 1000);

            for (int i = 0; i < 600 &&
                 g_is_switching_activity; i++) {
                usleep(10000);
            }

            CHECK(!g_is_switching_activity,
                  "power-off completed while OK held");

            key_event_code(ok_codes[k], 2);
            usleep(50000);
            key_event_code(ok_codes[k], 2);
            usleep(50000);
            key_event_code(ok_codes[k], 0);
            usleep(250000);

            CHECK(count("activity", m) == 1,
                  "power-off OK code %u nav=%d sends one request",
                  ok_codes[k], nav);

            CHECK(strcmp(g_switching_target_id, "-1") == 0,
                  "OK requests PowerOff");

            CHECK(g_confirm_pending_rf_code == 0 &&
                  g_confirm_pending_rf_deadline_ms == 0,
                  "power-off confirmation state cleared");

            CHECK(count("other-key", m) == 0,
                  "power-off OK press, repeats and release consumed");
        }
    }

    /* Expired power-off confirmation must not turn anything off. */
    printf("[-] expired power-off confirmation\n");
    g_current_view = VIEW_ACTIVITIES;
    g_physical_nav_enabled = false;
    g_is_switching_activity = false;
    snprintf(g_active_activity_id,
             sizeof(g_active_activity_id), "40001");

    power_tile_arm(get_monotonic_ms() - 1);
    m = mark();
    key_event_code(KEY_OK, 1);
    key_event_code(KEY_OK, 0);
    usleep(250000);

    CHECK(count("activity", m) == 0 &&
          count("other-key", m) == 2,
          "expired power-off preserves normal OK");

    /* A confirmation belongs only to the activity that armed it. */
    printf("[-] stale power-off confirmation\n");
    power_tile_arm(get_monotonic_ms() + 4000);
    snprintf(g_active_activity_id,
             sizeof(g_active_activity_id), "40002");

    m = mark();
    key_event_code(KEY_OK, 1);
    key_event_code(KEY_OK, 0);
    usleep(250000);

    CHECK(count("activity", m) == 0 &&
          count("other-key", m) == 2,
          "stale power-off preserves normal OK");

    g_confirm_pending_rf_code = 0;
    g_confirm_pending_rf_deadline_ms = 0;
    g_theme.footer_navigation = saved_footer_navigation;

    /* Settings must not confirm an activity pending on the home view. */
    printf("[-] OK in Settings with pending activity\n");

    for (int k = 0; k < 2; k++) {
        g_is_switching_activity = false;
        g_current_view = VIEW_SETTINGS;
        g_confirm_pending_idx = 1;
        g_confirm_pending_deadline_ms = get_monotonic_ms() + 4000;

        m = mark();
        key_event_code(ok_codes[k], 1);
        key_event_code(ok_codes[k], 0);
        usleep(250000);

        CHECK(count("activity", m) == 0,
              "OK code %u in Settings does not start activity",
              ok_codes[k]);

        CHECK(count("other-key", m) == 2,
              "OK code %u in Settings preserves normal RF Select",
              ok_codes[k]);

        ui_clear_activity_confirm();
    }

    /* An OK already held before the prompt must not confirm it. */
    printf("[-] OK held before activity confirmation\n");

    for (int k = 0; k < 2; k++) {
        g_current_view = VIEW_ACTIVITIES;
        g_is_switching_activity = false;
        snprintf(g_active_activity_id,
                 sizeof(g_active_activity_id), "40001");

        ui_clear_activity_confirm();

        m = mark();
        key_event_code(ok_codes[k], 1);
        usleep(100000);

        request_activity_switch_with_confirm(1);

        key_event_code(ok_codes[k], 2);
        usleep(50000);
        key_event_code(ok_codes[k], 2);
        usleep(50000);
        key_event_code(ok_codes[k], 0);
        usleep(250000);

        CHECK(count("activity", m) == 0,
              "held OK code %u does not confirm activity",
              ok_codes[k]);

        CHECK(g_confirm_pending_idx == 1,
              "activity still awaits a fresh confirmation");

        ui_clear_activity_confirm();
    }

    g_running = false;
    {
        struct input_event ev;
        fill_event(&ev, EV_SYN, 0, 0); /* ends the main loop's wait */
        if (__real_write(s_btn_w, &ev, sizeof(ev)) != (ssize_t)sizeof(ev)) perror("write");
    }
    pthread_join(th, NULL);
    close(radio);

    if (s_failures) {
        printf("[-] test_remote_key_wake: %d check(s) failed\n", s_failures);
        return 1;
    }
    printf("[+] test_remote_key_wake passed\n");
    return 0;
}
