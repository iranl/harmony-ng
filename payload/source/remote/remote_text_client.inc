/* Private client for the USB-installed static worker. The remote stays statically linked.
 * One lazy child blocks on its socket when idle and exits on parent EOF. Cached lines avoid
 * IPC on repeated frames. A failed/mismatched worker is disabled until runtime restart. */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/wait.h>
#ifndef REMOTE_BIDI_PATH
#define REMOTE_BIDI_PATH "/data/remote_bidi_v1"
#endif
static pthread_mutex_t text_worker_mutex = PTHREAD_MUTEX_INITIALIZER;
static int text_worker_fd = -1;
static pid_t text_worker_pid = -1;
static int text_worker_tried;
static uint32_t text_cache_input[16][512], text_cache_output[16][512];
static size_t text_cache_n[16], text_cache_count[16], text_cache_next;
static int64_t text_clock_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}
static int text_io(void *buffer, size_t size, int writing, int64_t deadline) {
    unsigned char *p = buffer;
    while (size) {
        int left = (int)(deadline - text_clock_ms());
        if (left <= 0) return 0;
        struct pollfd fd = {text_worker_fd, writing ? POLLOUT : POLLIN, 0};
        int ready = poll(&fd, 1, left);
        if (ready < 0 && errno == EINTR) continue;
        if (ready <= 0 || !(fd.revents & (writing ? POLLOUT : POLLIN))) return 0;
        ssize_t n = writing ? send(text_worker_fd, p, size, MSG_NOSIGNAL | MSG_DONTWAIT)
                            : recv(text_worker_fd, p, size, MSG_DONTWAIT);
        if (n < 0 && (errno == EINTR || errno == EAGAIN)) continue;
        if (n <= 0) return 0;
        p += n;
        size -= (size_t)n;
    }
    return 1;
}
static void text_worker_stop(void) {
    if (text_worker_fd >= 0) close(text_worker_fd);
    text_worker_fd = -1;
    if (text_worker_pid > 0) {
        int status;
        pid_t result;
        do {
            result = waitpid(text_worker_pid, &status, WNOHANG);
        } while (result < 0 && errno == EINTR);
        if (result == 0) {
            kill(text_worker_pid, SIGKILL);
            while (waitpid(text_worker_pid, NULL, 0) < 0 && errno == EINTR) {
            }
        }
    }
    text_worker_pid = -1;
}
/* Called with text_worker_mutex held. */
static int text_worker_start(void) {
    if (text_worker_tried) return text_worker_fd >= 0;
    text_worker_tried = 1;
    int sv[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv)) return 0;
    fcntl(sv[0], F_SETFD, FD_CLOEXEC);
    fcntl(sv[1], F_SETFD, FD_CLOEXEC);
    pid_t pid = fork();
    if (pid == 0) {
        close(sv[0]);
        if (dup2(sv[1], STDIN_FILENO) < 0 || dup2(sv[1], STDOUT_FILENO) < 0) _exit(127);
        if (sv[1] > STDOUT_FILENO) close(sv[1]);
        execl(REMOTE_BIDI_PATH, REMOTE_BIDI_PATH, "--protocol-v1", (char *)NULL);
        _exit(127);
    }
    close(sv[1]);
    if (pid < 0) {
        close(sv[0]);
        return 0;
    }
    text_worker_pid = pid;
    text_worker_fd = sv[0];
    uint32_t hello = 0;
    if (!text_io(&hello, sizeof(hello), 0, text_clock_ms() + 250) || hello != 0x484E4701) {
        text_worker_stop();
        return 0;
    }
    atexit(text_worker_stop);
    return 1;
}
static int text_worker_ready(void) {
    pthread_mutex_lock(&text_worker_mutex);
    int ready = text_worker_start();
    pthread_mutex_unlock(&text_worker_mutex);
    return ready;
}
static int text_reorder_external(const uint32_t *input, size_t n, uint32_t *out, size_t *count) {
    pthread_mutex_lock(&text_worker_mutex);
    if (!text_worker_start()) {
        pthread_mutex_unlock(&text_worker_mutex);
        return 0;
    }
    for (size_t i = 0; i < 16; i++) {
        if (text_cache_n[i] == n && !memcmp(input, text_cache_input[i], n * sizeof(*input))) {
            *count = text_cache_count[i];
            memcpy(out, text_cache_output[i], *count * sizeof(*out));
            pthread_mutex_unlock(&text_worker_mutex);
            return 1;
        }
    }
    uint32_t size = (uint32_t)n, result = 0;
    int64_t deadline = text_clock_ms() + 100;
    int ok = text_io(&size, 4, 1, deadline) && text_io((void *)input, n * 4, 1, deadline) &&
             text_io(&result, 4, 0, deadline) && result <= n && text_io(out, result * 4, 0, deadline);
    if (ok) {
        for (size_t i = 0; i < result; i++)
            if (out[i] > 0x10ffff || (out[i] >= 0xd800 && out[i] <= 0xdfff)) ok = 0;
    }
    if (ok) {
        size_t slot = text_cache_next++ % 16;
        text_cache_n[slot] = n;
        text_cache_count[slot] = *count = result;
        memcpy(text_cache_input[slot], input, n * 4);
        memcpy(text_cache_output[slot], out, result * 4);
    } else
        text_worker_stop();
    pthread_mutex_unlock(&text_worker_mutex);
    return ok;
}
