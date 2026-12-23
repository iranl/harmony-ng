/* hng_app.h: the SDK of remote plugin apps (docs/REMOTE_PLUGINS.md "Writing an app").
 *
 * One header, no library: #include it, build with the remote's ARM toolchain, static:
 *   arm-buildroot-linux-uclibcgnueabi-gcc -static -Os -I<repo>/payload/source/remote \
 *       -I<repo>/tools/remote_plugin_sdk app.c -o bin/app
 * The same code runs on the host against tools/remote_plugin_sdk/hng_emu.c.
 *
 *   int main(int argc, char **argv) {
 *       if (hng_check(argc, argv)) return 0;      // the install's "--check"
 *       hng_app_t app;
 *       if (hng_open(&app) != 0) return 1;
 *       for (;;) {
 *           hng_event_t ev;
 *           int n = hng_poll(&app, &ev, 50);      // also keeps the heartbeat
 *           if (n < 0 || ev.type == HNG_EV_STOP) break;
 *           if (ev.type == HNG_EV_KEY && ev.action == HNG_KEY_PRESS) ...;
 *           uint16_t *px = hng_canvas(&app);      // a free buffer, NULL while none is
 *           if (px) { ...draw 240x320 RGB565...; hng_present(&app); }
 *       }
 *       hng_close(&app);
 *       return 0;
 *   }
 */
#ifndef HNG_APP_H
#define HNG_APP_H

#include <errno.h>
#include <poll.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "remote_app_proto.h"

enum {
    HNG_EV_NONE = 0,
    HNG_EV_KEY,     /* action HNG_KEY_*, code (Linux), rf (Harmony) */
    HNG_EV_TOUCH,   /* action HNG_TOUCH_*, x, y */
    HNG_EV_HUB,     /* json, len: a gateway answer or event */
    HNG_EV_PAUSE,   /* the screen goes off: the app is stopped right after */
    HNG_EV_RESUME,  /* the screen is back: draw a frame */
    HNG_EV_STOP,    /* exit now */
    HNG_EV_VIEW     /* json, len: what the user did in a view */
};

typedef struct {
    int type;
    int action;
    int code, rf;
    int x, y;
    const char *json; /* valid until the next hng_poll() */
    size_t len;
} hng_event_t;

typedef struct {
    int fd;
    uint16_t *canvas;       /* HNG_CANVAS_BUFFERS images */
    int back;               /* the buffer to draw next */
    bool busy[HNG_CANVAS_BUFFERS]; /* sent, not yet copied by remote_ui */
    int width, height;
    bool rtl;
    const char *id, *lang, *data_dir, *entry, *args;
    uint64_t last_sent_ms;
    unsigned next_call_id;
    uint8_t buf[HNG_MSG_MAX + 1];
} hng_app_t;

static inline uint64_t hng_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

/* The install runs the program once with "--check": it must exit 0 without opening anything */
static inline bool hng_check(int argc, char **argv) { return argc > 1 && strcmp(argv[1], "--check") == 0; }

static inline int hng_send(hng_app_t *a, const void *msg, size_t len) {
    if (len == 0 || len > HNG_MSG_MAX) return -1;
    ssize_t n;
    do {
        n = send(a->fd, msg, len, MSG_NOSIGNAL);
    } while (n < 0 && errno == EINTR);
    if (n == (ssize_t)len) a->last_sent_ms = hng_now_ms();
    return n == (ssize_t)len ? 0 : -1;
}

static inline int hng_open(hng_app_t *a) {
    memset(a, 0, sizeof(*a));
    const char *fd = getenv("HNG_APP_FD"), *cfd = getenv("HNG_CANVAS_FD");
    a->fd = fd && *fd ? atoi(fd) : HNG_APP_FD;
    a->id = getenv("HNG_APP_ID");
    a->lang = getenv("HNG_LANG");
    a->data_dir = getenv("HNG_DATA_DIR");
    a->entry = getenv("HNG_ENTRY");
    a->args = getenv("HNG_ARGS");
    a->width = HNG_SCREEN_W;
    a->height = HNG_SCREEN_H;
    if (cfd && *cfd) {
        void *m = mmap(NULL, HNG_CANVAS_BYTES, PROT_READ | PROT_WRITE, MAP_SHARED, atoi(cfd), 0);
        if (m == MAP_FAILED) return -1;
        a->canvas = (uint16_t *)m;
    }
    uint8_t hello[2] = { HNG_APP_HELLO, HNG_APP_PROTO };
    return hng_send(a, hello, sizeof(hello));
}

static inline void hng_close(hng_app_t *a) {
    uint8_t bye = HNG_APP_EXIT;
    hng_send(a, &bye, 1);
    if (a->canvas) munmap(a->canvas, HNG_CANVAS_BYTES);
    a->canvas = NULL;
}

/* The buffer to draw the next frame in, NULL while remote_ui still copies both */
static inline uint16_t *hng_canvas(hng_app_t *a) {
    if (!a->canvas || a->busy[a->back]) return NULL;
    return a->canvas + (size_t)a->back * HNG_SCREEN_W * HNG_SCREEN_H;
}

/* Shows the buffer hng_canvas() gave */
static inline int hng_present(hng_app_t *a) {
    if (!a->canvas || a->busy[a->back]) return -1;
    uint8_t m[2] = { HNG_APP_FRAME, (uint8_t)a->back };
    a->busy[a->back] = true;
    int rc = hng_send(a, m, sizeof(m));
    a->back = (a->back + 1) % HNG_CANVAS_BUFFERS;
    return rc;
}

/* A gateway request (docs/REMOTE_PLUGINS.md "Gateway"): {"id":N,"call":"...","args":{...}}.
 * Returns the id, which the answer carries; -1 when it could not be sent. */
static inline int hng_hub_call(hng_app_t *a, const char *call, const char *args_json) {
    unsigned id = ++a->next_call_id;
    char *m = (char *)a->buf;
    m[0] = (char)HNG_APP_HUB;
    int n = snprintf(m + 1, HNG_MSG_MAX - 1, "{\"id\":%u,\"call\":\"%s\",\"args\":%s}", id, call,
                     args_json && *args_json ? args_json : "{}");
    if (n <= 0 || n >= HNG_MSG_MAX - 1) return -1;
    return hng_send(a, m, (size_t)n + 1) == 0 ? (int)id : -1;
}

/* Waits up to timeout_ms for one event (0: just looks). Returns 1 with ev filled, 0 when there
 * was none, -1 when remote_ui is gone. Sends the heartbeat when it is due. */
static inline int hng_poll(hng_app_t *a, hng_event_t *ev, int timeout_ms) {
    memset(ev, 0, sizeof(*ev));
    uint64_t start = hng_now_ms();
    for (;;) {
        if (hng_now_ms() - a->last_sent_ms >= HNG_HEARTBEAT_MS) {
            uint8_t ping = HNG_APP_PING;
            if (hng_send(a, &ping, 1) != 0) return -1;
        }
        int left = timeout_ms - (int)(hng_now_ms() - start);
        if (left < 0) left = 0;
        if (left > HNG_HEARTBEAT_MS / 2) left = HNG_HEARTBEAT_MS / 2;
        struct pollfd p = { a->fd, POLLIN, 0 };
        int r = poll(&p, 1, left);
        if (r < 0 && errno != EINTR) return -1;
        if (r > 0) {
            if (p.revents & (POLLHUP | POLLERR)) return -1;
            ssize_t n = recv(a->fd, a->buf, HNG_MSG_MAX, 0);
            if (n <= 0) return n == 0 ? -1 : 0;
            a->buf[n] = 0;
            const uint8_t *b = a->buf;
            switch (b[0]) {
                case HNG_UI_START:
                    if (n >= 8) {
                        a->width = b[2] | b[3] << 8;
                        a->height = b[4] | b[5] << 8;
                        a->rtl = b[7] != 0;
                    }
                    break;
                case HNG_UI_FRAME_DONE:
                    if (n >= 2 && b[1] < HNG_CANVAS_BUFFERS) a->busy[b[1]] = false;
                    break;
                case HNG_UI_KEY:
                    if (n >= 6) {
                        ev->type = HNG_EV_KEY;
                        ev->action = b[1];
                        ev->code = b[2] | b[3] << 8;
                        ev->rf = b[4] | b[5] << 8;
                        return 1;
                    }
                    break;
                case HNG_UI_TOUCH:
                    if (n >= 6) {
                        ev->type = HNG_EV_TOUCH;
                        ev->action = b[1];
                        ev->x = b[2] | b[3] << 8;
                        ev->y = b[4] | b[5] << 8;
                        return 1;
                    }
                    break;
                case HNG_UI_HUB:
                case HNG_UI_VIEW_EVENT:
                    ev->type = b[0] == HNG_UI_HUB ? HNG_EV_HUB : HNG_EV_VIEW;
                    ev->json = (const char *)b + 1;
                    ev->len = (size_t)n - 1;
                    return 1;
                case HNG_UI_PAUSE:
                    ev->type = HNG_EV_PAUSE;
                    return 1;
                case HNG_UI_RESUME:
                    /* remote_ui drew its own screen meanwhile: both buffers are free */
                    for (int i = 0; i < HNG_CANVAS_BUFFERS; i++) a->busy[i] = false;
                    ev->type = HNG_EV_RESUME;
                    return 1;
                case HNG_UI_STOP:
                    ev->type = HNG_EV_STOP;
                    return 1;
                default:
                    break;
            }
        }
        if ((int)(hng_now_ms() - start) >= timeout_ms) return 0;
    }
}

/* A screen for an app with "draw": "view" (payload/source/remote/remote_plugin_view.c has the
 * format): remote_ui draws it in the remote's theme and moves the focus itself; the app gets
 * HNG_EV_VIEW events ({"event":"select","id":...}, {"event":"pin",...}, {"event":"back"}). */
static inline int hng_view(hng_app_t *a, const char *view_json) {
    size_t n = strlen(view_json);
    if (n + 1 > HNG_MSG_MAX) return -1;
    a->buf[0] = HNG_APP_VIEW;
    memcpy(a->buf + 1, view_json, n);
    return hng_send(a, a->buf, n + 1);
}

/* A string field of a small JSON text (an event or an answer), without a JSON library: the
 * first "key":"value" at any depth. Enough for "event", "id", "value", "error". */
static inline bool hng_json_str(const char *json, const char *key, char *out, size_t sz) {
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\":\"", key);
    const char *p = strstr(json, pat);
    if (!p || sz == 0) return false;
    p += strlen(pat);
    size_t i = 0;
    while (*p && *p != '"' && i + 1 < sz) {
        if (*p == '\\' && p[1]) p++;
        out[i++] = *p++;
    }
    out[i] = '\0';
    return true;
}

/* A number field (as hng_json_str); def when missing */
static inline long hng_json_num(const char *json, const char *key, long def) {
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\":", key);
    const char *p = strstr(json, pat);
    return p ? strtol(p + strlen(pat), NULL, 10) : def;
}

/* True when an answer says "ok":true */
static inline bool hng_json_ok(const char *json) { return strstr(json, "\"ok\":true") != NULL; }

/* ---- drawing helpers ---- */

static inline void hng_fill(uint16_t *px, int x, int y, int w, int h, uint16_t c) {
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > HNG_SCREEN_W) w = HNG_SCREEN_W - x;
    if (y + h > HNG_SCREEN_H) h = HNG_SCREEN_H - y;
    for (int j = 0; j < h; j++)
        for (int i = 0; i < w; i++) px[(y + j) * HNG_SCREEN_W + x + i] = c;
}

#endif
