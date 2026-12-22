/* hng_emu: runs a remote plugin app on the host as remote_ui would (remote_app_proto.h), without
 * a remote. Keys come from stdin, one per line; every frame the app shows is written to
 * <out>/frame.ppm (and numbered with -a). Gateway requests are printed; "hub <json>" answers.
 *
 *   cc -O2 -I../../payload/source/remote hng_emu.c -o hng_emu
 *   ./hng_emu [-a] [-o DIR] ./examples/snake/build/snake-host
 *
 * Keys: up down left right ok back 0-9 play pause red green yellow blue, or a Linux key code;
 * "pause" / "resume" blank and light the screen, "touch X Y", "stop", "quit". */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "remote_app_proto.h"

static int s_fd = -1;
static uint16_t *s_canvas;
static const char *s_out = ".";
static int s_all, s_frames;

static void send_msg(const uint8_t *m, size_t n) {
    if (send(s_fd, m, n, MSG_NOSIGNAL) < 0) perror("send");
}

static void write_frame(int buf) {
    char p[512];
    if (s_all) snprintf(p, sizeof(p), "%s/frame-%05d.ppm", s_out, s_frames);
    else snprintf(p, sizeof(p), "%s/frame.ppm", s_out);
    FILE *f = fopen(p, "wb");
    if (!f) return;
    fprintf(f, "P6\n%d %d\n255\n", HNG_SCREEN_W, HNG_SCREEN_H);
    const uint16_t *px = s_canvas + (size_t)buf * HNG_SCREEN_W * HNG_SCREEN_H;
    for (int i = 0; i < HNG_SCREEN_W * HNG_SCREEN_H; i++) {
        uint16_t c = px[i];
        unsigned char rgb[3] = { (unsigned char)((c >> 11) << 3), (unsigned char)(((c >> 5) & 63) << 2),
                                 (unsigned char)((c & 31) << 3) };
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
    s_frames++;
}

static int key_code(const char *k) {
    static const struct { const char *name; int code; } keys[] = {
        { "up", 103 }, { "down", 108 }, { "left", 105 }, { "right", 106 }, { "ok", 352 }, { "back", 158 },
        { "play", 207 }, { "pause-key", 119 }, { "red", 398 }, { "green", 399 }, { "yellow", 400 }, { "blue", 401 },
        { "chup", 402 }, { "chdown", 403 }, { NULL, 0 }
    };
    for (int i = 0; keys[i].name; i++)
        if (strcmp(k, keys[i].name) == 0) return keys[i].code;
    if (k[0] >= '0' && k[0] <= '9' && k[1] == '\0') return k[0] == '0' ? 11 : k[0] - '0' + 1;
    return atoi(k);
}

static void key(int code, int action) {
    uint8_t m[6] = { HNG_UI_KEY, (uint8_t)action, (uint8_t)code, (uint8_t)(code >> 8), 0, 0 };
    send_msg(m, sizeof(m));
}

int main(int argc, char **argv) {
    int opt;
    while ((opt = getopt(argc, argv, "ao:")) != -1) {
        if (opt == 'a') s_all = 1;
        else if (opt == 'o') s_out = optarg;
        else return 2;
    }
    if (optind >= argc) {
        fprintf(stderr, "usage: %s [-a] [-o DIR] APP [ARG]\n", argv[0]);
        return 2;
    }
    mkdir(s_out, 0755);
    int sv[2];
    if (socketpair(AF_UNIX, SOCK_SEQPACKET, 0, sv) != 0) { perror("socketpair"); return 1; }
    char tmpl[] = "/tmp/hng_emu_canvas_XXXXXX";
    int cfd = mkstemp(tmpl);
    if (cfd < 0 || ftruncate(cfd, HNG_CANVAS_BYTES) != 0) { perror("canvas"); return 1; }
    unlink(tmpl);
    s_canvas = mmap(NULL, HNG_CANVAS_BYTES, PROT_READ | PROT_WRITE, MAP_SHARED, cfd, 0);
    if (s_canvas == MAP_FAILED) { perror("mmap"); return 1; }
    char data[] = "/tmp/hng_emu_data_XXXXXX";
    if (!mkdtemp(data)) { perror("data"); return 1; }
    pid_t pid = fork();
    if (pid == 0) {
        dup2(sv[1], HNG_APP_FD);
        dup2(cfd, HNG_CANVAS_FD);
        for (int fd = 5; fd < 256; fd++) close(fd);
        if (chdir(data) != 0) _exit(126);
        setenv("HNG_APP_FD", "3", 1);
        setenv("HNG_CANVAS_FD", "4", 1);
        setenv("HNG_APP_ID", "emu", 1);
        setenv("HNG_DATA_DIR", data, 1);
        setenv("HNG_LANG", "en", 1);
        setenv("HNG_ENTRY", "apps", 1);
        setenv("HNG_ARGS", "", 1);
        execv(argv[optind], &argv[optind]);
        _exit(127);
    }
    close(sv[1]);
    s_fd = sv[0];
    uint8_t start[8] = { HNG_UI_START, HNG_APP_PROTO, HNG_SCREEN_W & 0xFF, HNG_SCREEN_W >> 8,
                         HNG_SCREEN_H & 0xFF, HNG_SCREEN_H >> 8, 1, 0 };
    send_msg(start, sizeof(start));
    fprintf(stderr, "[emu] %s running (pid %d), data in %s, frames in %s\n", argv[optind], (int)pid, data, s_out);
    struct timespec last = { 0 };
    clock_gettime(CLOCK_MONOTONIC, &last);
    int paused = 0;
    for (;;) {
        struct pollfd p[2] = { { s_fd, POLLIN, 0 }, { 0, POLLIN, 0 } };
        int r = poll(p, 2, 500);
        struct timespec now;
        clock_gettime(CLOCK_MONOTONIC, &now);
        long silent = (now.tv_sec - last.tv_sec) * 1000 + (now.tv_nsec - last.tv_nsec) / 1000000;
        if (!paused && silent > HNG_HEARTBEAT_TIMEOUT_MS) {
            fprintf(stderr, "[emu] no message for %d s: remote_ui would stop the app\n", HNG_HEARTBEAT_TIMEOUT_MS / 1000);
            last = now;
        }
        if (r > 0 && (p[0].revents & POLLIN)) {
            uint8_t m[HNG_MSG_MAX + 1];
            ssize_t n = recv(s_fd, m, sizeof(m) - 1, 0);
            if (n <= 0) break;
            m[n] = 0;
            last = now;
            switch (m[0]) {
                case HNG_APP_HELLO: fprintf(stderr, "[emu] hello, protocol %d\n", n > 1 ? m[1] : 0); break;
                case HNG_APP_FRAME:
                    if (n >= 2 && m[1] < HNG_CANVAS_BUFFERS) {
                        write_frame(m[1]);
                        uint8_t done[2] = { HNG_UI_FRAME_DONE, m[1] };
                        send_msg(done, 2);
                    }
                    break;
                case HNG_APP_HUB: printf("hub< %s\n", (char *)m + 1); fflush(stdout); break;
                case HNG_APP_VIEW: printf("view< %s\n", (char *)m + 1); fflush(stdout); break;
                case HNG_APP_EXIT: fprintf(stderr, "[emu] the app exits\n"); break;
                default: break;
            }
        } else if (r > 0 && (p[0].revents & (POLLHUP | POLLERR))) {
            break;
        }
        if (r > 0 && (p[1].revents & (POLLIN | POLLHUP))) {
            char line[HNG_MSG_MAX];
            if (!fgets(line, sizeof(line), stdin)) break;
            line[strcspn(line, "\r\n")] = 0;
            if (!line[0]) continue;
            if (strcmp(line, "quit") == 0) break;
            if (strcmp(line, "stop") == 0) {
                uint8_t s = HNG_UI_STOP;
                send_msg(&s, 1);
            } else if (strcmp(line, "pause") == 0) {
                uint8_t s = HNG_UI_PAUSE;
                send_msg(&s, 1);
                kill(pid, SIGSTOP);
                paused = 1;
            } else if (strcmp(line, "resume") == 0) {
                kill(pid, SIGCONT);
                uint8_t s = HNG_UI_RESUME;
                send_msg(&s, 1);
                paused = 0;
                last = now;
            } else if (strncmp(line, "hub ", 4) == 0) {
                uint8_t m[HNG_MSG_MAX];
                size_t n = strlen(line + 4);
                if (n + 1 > sizeof(m)) continue;
                m[0] = HNG_UI_HUB;
                memcpy(m + 1, line + 4, n);
                send_msg(m, n + 1);
            } else if (strncmp(line, "touch ", 6) == 0) {
                int x = 0, y = 0;
                if (sscanf(line + 6, "%d %d", &x, &y) == 2) {
                    static const uint8_t actions[2] = { HNG_TOUCH_DOWN, HNG_TOUCH_UP };
                    for (int a = 0; a < 2; a++) {
                        uint8_t t[6] = { HNG_UI_TOUCH, actions[a], (uint8_t)x, (uint8_t)(x >> 8), (uint8_t)y,
                                         (uint8_t)(y >> 8) };
                        send_msg(t, sizeof(t));
                    }
                }
            } else {
                int code = key_code(line);
                if (code > 0) {
                    key(code, HNG_KEY_PRESS);
                    key(code, HNG_KEY_RELEASE);
                }
            }
        }
        int status;
        if (waitpid(pid, &status, WNOHANG) == pid) {
            fprintf(stderr, "[emu] the app ended (%s %d)\n", WIFSIGNALED(status) ? "signal" : "status",
                    WIFSIGNALED(status) ? WTERMSIG(status) : WEXITSTATUS(status));
            return 0;
        }
    }
    kill(pid, SIGTERM);
    struct timespec grace = { HNG_STOP_GRACE_MS / 1000, (HNG_STOP_GRACE_MS % 1000) * 1000000L };
    nanosleep(&grace, NULL);
    kill(pid, SIGKILL);
    waitpid(pid, NULL, 0);
    return 0;
}
