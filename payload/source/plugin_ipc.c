#define _GNU_SOURCE
#include "plugin_ipc.h"
#include "plugin_mgr.h"
#include "device_state.h"
#include "cJSON.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#define PLUGIN_IPC_MAX_PENDING 64
#define PLUGIN_IPC_REQ_TTL_MS 15000
#define PLUGIN_IPC_MAX_DGRAM 8192
#define PLUGIN_IPC_MAX_POLL_BATCH 64

typedef struct {
    int used;
    int done;
    int ok;
    int want_data;
    char id[PLUGIN_IPC_REQ_ID_MAX];
    char plugin_id[64];
    char device_id[64];
    char command[64];
    char reason[PLUGIN_IPC_REASON_MAX];
    char *data_json;
    long long created_ms;
    plugin_ipc_reply_fn fn; /* who is told (plugin_ipc_on_reply), NULL: somebody asks */
    void *arg;
} plugin_ipc_req_t;

static void clear_req_slot_locked(plugin_ipc_req_t *r) {
    if (r->data_json) {
        free(r->data_json);
        r->data_json = NULL;
    }
    r->used = 0;
    r->done = 0;
    r->want_data = 0;
}

static int s_fd = -1;
static char s_sock_path[128];
static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t s_cond = PTHREAD_COND_INITIALIZER;
static int s_cond_init = 0;
static plugin_ipc_req_t s_reqs[PLUGIN_IPC_MAX_PENDING];
static uint64_t s_next_id = 1;
static unsigned s_run_tag = 0;
static __thread int t_track_wait = 0; /* 1 tracked, 2 only with a free slot */
static __thread int t_track_data = 0;

void plugin_ipc_track_begin(void) {
    t_track_wait = 1;
    t_track_data = 0;
}

void plugin_ipc_track_begin_data(void) {
    t_track_wait = 1;
    t_track_data = 1;
}

void plugin_ipc_track_spare(void) {
    t_track_wait = 2;
}

void plugin_ipc_track_end(void) {
    t_track_wait = 0;
    t_track_data = 0;
}

static long long mono_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000LL + (long long)(ts.tv_nsec / 1000000L);
}

static void ensure_cond_init_locked(void) {
    if (s_cond_init) return;
    pthread_condattr_t attr;
    pthread_condattr_init(&attr);
    pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
    pthread_cond_init(&s_cond, &attr);
    pthread_condattr_destroy(&attr);
    s_cond_init = 1;
}

static void sanitize_reason(const char *in, char *out, size_t out_sz) {
    if (!out || out_sz == 0) return;
    out[0] = '\0';
    if (!in) return;
    size_t j = 0;
    for (size_t i = 0; in[i] && j + 1 < out_sz; i++) {
        unsigned char c = (unsigned char)in[i];
        if (c < 0x20 || c == 0x7f) continue;
        out[j++] = (char)c;
    }
    out[j] = '\0';
}

int plugin_ipc_init(void) {
    pthread_mutex_lock(&s_lock);
    ensure_cond_init_locked();
    for (int i = 0; i < PLUGIN_IPC_MAX_PENDING; i++) {
        clear_req_slot_locked(&s_reqs[i]);
    }
    memset(s_reqs, 0, sizeof(s_reqs));
    pthread_mutex_unlock(&s_lock);

    if (s_fd >= 0) {
        close(s_fd);
        s_fd = -1;
    }

    mkdir(HARMONY_PLUGINS_RUN_DIR, 0755);
    snprintf(s_sock_path, sizeof(s_sock_path), "%s/%s", HARMONY_PLUGINS_RUN_DIR, PLUGIN_IPC_SOCK_NAME);
    unlink(s_sock_path);

    int fd = socket(AF_UNIX, SOCK_DGRAM, 0);
    if (fd < 0) return -1;

    int flags = fcntl(fd, F_GETFL, 0);
    if (flags >= 0) fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    fcntl(fd, F_SETFD, FD_CLOEXEC);

    int rcvbuf = 65536;
    setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &rcvbuf, sizeof(rcvbuf));

    struct sockaddr_un sun;
    memset(&sun, 0, sizeof(sun));
    sun.sun_family = AF_UNIX;
    if (strlen(s_sock_path) >= sizeof(sun.sun_path)) {
        close(fd);
        return -1;
    }
    snprintf(sun.sun_path, sizeof(sun.sun_path), "%s", s_sock_path);

    if (bind(fd, (struct sockaddr *)&sun, sizeof(sun)) != 0) {
        close(fd);
        return -1;
    }
    chmod(s_sock_path, 0666);
    s_fd = fd;
    return 0;
}

/* Ends one request with a listener that waited max_ms or longer (-1: any) without its reply; 0 when
 * there is none */
static int tell_overdue(long long max_ms) {
    long long now = mono_ms();
    plugin_ipc_reply_fn fn = NULL;
    void *arg = NULL;
    pthread_mutex_lock(&s_lock);
    for (int i = 0; i < PLUGIN_IPC_MAX_PENDING && !fn; i++) {
        plugin_ipc_req_t *r = &s_reqs[i];
        if (!r->used || !r->fn || now - r->created_ms < max_ms) continue;
        fn = r->fn;
        arg = r->arg;
        r->used = 0;
    }
    pthread_mutex_unlock(&s_lock);
    if (fn) fn(arg, -1, "");
    return fn != NULL;
}

int plugin_ipc_fd(void) {
    return s_fd;
}

void plugin_ipc_shutdown(void) {
    if (s_fd >= 0) {
        close(s_fd);
        s_fd = -1;
    }
    if (s_sock_path[0]) {
        unlink(s_sock_path);
        s_sock_path[0] = '\0';
    }
    while (tell_overdue(-1)) {
    }
    pthread_mutex_lock(&s_lock);
    for (int i = 0; i < PLUGIN_IPC_MAX_PENDING; i++) {
        if (s_reqs[i].used && !s_reqs[i].done) {
            s_reqs[i].done = 1;
            s_reqs[i].ok = 0;
            snprintf(s_reqs[i].reason, sizeof(s_reqs[i].reason), "hub shutting down");
        }
    }
    if (s_cond_init) pthread_cond_broadcast(&s_cond);
    pthread_mutex_unlock(&s_lock);
}

int plugin_ipc_alloc_req(const char *plugin_id, const char *device_id, const char *command,
                         char *out_id, size_t out_sz) {
    if (!plugin_id || !plugin_id[0] || !out_id || out_sz < 4) return -1;

    long long now = mono_ms();
    pthread_mutex_lock(&s_lock);
    ensure_cond_init_locked();

    if (s_run_tag == 0) {
        s_run_tag = ((unsigned)time(NULL) ^ (unsigned)getpid());
        if (s_run_tag == 0) s_run_tag = 1;
    }
    uint64_t seq = s_next_id++;
    snprintf(out_id, out_sz, "%u-%llu", s_run_tag, (unsigned long long)seq);

    if (!t_track_wait) {
        pthread_mutex_unlock(&s_lock);
        return 0;
    }

    int slot = -1;
    int oldest_slot = 0;
    long long oldest_ms = s_reqs[0].created_ms;
    for (int i = 0; i < PLUGIN_IPC_MAX_PENDING; i++) {
        if (!s_reqs[i].used) {
            slot = i;
            break;
        }
        if (now - s_reqs[i].created_ms > PLUGIN_IPC_REQ_TTL_MS) {
            slot = i;
            break;
        }
        if (s_reqs[i].created_ms < oldest_ms) {
            oldest_ms = s_reqs[i].created_ms;
            oldest_slot = i;
        }
    }
    if (slot < 0 && t_track_wait == 2) {
        pthread_mutex_unlock(&s_lock);
        return 0;
    }
    if (slot < 0) slot = oldest_slot;

    plugin_ipc_req_t *r = &s_reqs[slot];
    plugin_ipc_reply_fn old_fn = r->used ? r->fn : NULL;
    void *old_arg = r->arg;
    clear_req_slot_locked(r);
    memset(r, 0, sizeof(*r));
    r->used = 1;
    r->done = 0;
    r->want_data = t_track_data ? 1 : 0;
    r->created_ms = now;
    snprintf(r->id, sizeof(r->id), "%s", out_id);
    snprintf(r->plugin_id, sizeof(r->plugin_id), "%s", plugin_id);
    snprintf(r->device_id, sizeof(r->device_id), "%s", device_id ? device_id : "");
    snprintf(r->command, sizeof(r->command), "%s", command ? command : "");

    pthread_mutex_unlock(&s_lock);
    if (old_fn) old_fn(old_arg, -1, "");
    return 0;
}

int plugin_ipc_on_reply(const char *req_id, plugin_ipc_reply_fn fn, void *arg) {
    int rc = -1;
    pthread_mutex_lock(&s_lock);
    for (int i = 0; req_id && req_id[0] && i < PLUGIN_IPC_MAX_PENDING; i++) {
        if (!s_reqs[i].used || strcmp(s_reqs[i].id, req_id) != 0) continue;
        s_reqs[i].fn = fn;
        s_reqs[i].arg = arg;
        rc = 0;
        break;
    }
    pthread_mutex_unlock(&s_lock);
    return rc;
}

static int wait_reply_impl(const char *req_id, int timeout_ms, int max_timeout_ms,
                           int *out_ok, char *out_reason, size_t reason_sz,
                           char **out_data_json) {
    if (out_data_json) *out_data_json = NULL;
    if (!req_id || !req_id[0]) return -1;
    if (timeout_ms <= 0) timeout_ms = 2000;
    if (timeout_ms > max_timeout_ms) timeout_ms = max_timeout_ms;

    struct timespec deadline;
    clock_gettime(CLOCK_MONOTONIC, &deadline);
    deadline.tv_sec += timeout_ms / 1000;
    deadline.tv_nsec += (long)(timeout_ms % 1000) * 1000000L;
    if (deadline.tv_nsec >= 1000000000L) {
        deadline.tv_sec++;
        deadline.tv_nsec -= 1000000000L;
    }

    int rc = -1;
    pthread_mutex_lock(&s_lock);
    ensure_cond_init_locked();
    for (;;) {
        int found = -1;
        for (int i = 0; i < PLUGIN_IPC_MAX_PENDING; i++) {
            if (s_reqs[i].used && strcmp(s_reqs[i].id, req_id) == 0) {
                found = i;
                break;
            }
        }
        if (found < 0) break;
        if (s_reqs[found].done) {
            if (out_ok) *out_ok = s_reqs[found].ok;
            if (out_reason && reason_sz > 0) {
                snprintf(out_reason, reason_sz, "%s", s_reqs[found].reason);
            }
            if (out_data_json && s_reqs[found].data_json) {
                *out_data_json = s_reqs[found].data_json;
                s_reqs[found].data_json = NULL;
            }
            clear_req_slot_locked(&s_reqs[found]);
            rc = 0;
            break;
        }
        int wr = pthread_cond_timedwait(&s_cond, &s_lock, &deadline);
        if (wr == ETIMEDOUT) {
            /* Clean up slot on timeout if still present */
            for (int i = 0; i < PLUGIN_IPC_MAX_PENDING; i++) {
                if (s_reqs[i].used && strcmp(s_reqs[i].id, req_id) == 0) {
                    clear_req_slot_locked(&s_reqs[i]);
                    break;
                }
            }
            if (out_ok) *out_ok = 0;
            if (out_reason && reason_sz > 0) snprintf(out_reason, reason_sz, "plugin reply timed out");
            rc = -1;
            break;
        }
    }
    pthread_mutex_unlock(&s_lock);
    return rc;
}

int plugin_ipc_wait_reply(const char *req_id, int timeout_ms, int *out_ok,
                          char *out_reason, size_t reason_sz) {
    return wait_reply_impl(req_id, timeout_ms, 2000, out_ok, out_reason, reason_sz, NULL);
}

int plugin_ipc_wait_reply_data(const char *req_id, int timeout_ms, int *out_ok,
                               char *out_reason, size_t reason_sz, char **out_data_json) {
    return wait_reply_impl(req_id, timeout_ms, PLUGIN_IPC_REQ_TTL_MS,
                           out_ok, out_reason, reason_sz, out_data_json);
}

int plugin_ipc_check_reply(const char *req_id, int *out_ok, char *out_reason, size_t reason_sz) {
    if (!req_id || !req_id[0]) return -1;
    int rc = -1;
    pthread_mutex_lock(&s_lock);
    for (int i = 0; i < PLUGIN_IPC_MAX_PENDING; i++) {
        if (!s_reqs[i].used || strcmp(s_reqs[i].id, req_id) != 0) continue;
        rc = 1;
        if (s_reqs[i].done) {
            if (out_ok) *out_ok = s_reqs[i].ok;
            if (out_reason && reason_sz > 0) snprintf(out_reason, reason_sz, "%s", s_reqs[i].reason);
            clear_req_slot_locked(&s_reqs[i]);
            rc = 0;
        }
        break;
    }
    pthread_mutex_unlock(&s_lock);
    return rc;
}

int plugin_ipc_take_back(const char *req_id) {
    int heard = 0;
    if (!req_id || !req_id[0]) return 0;
    pthread_mutex_lock(&s_lock);
    for (int i = 0; i < PLUGIN_IPC_MAX_PENDING; i++) {
        if (s_reqs[i].used && strcmp(s_reqs[i].id, req_id) == 0) {
            heard = s_reqs[i].fn != NULL;
            clear_req_slot_locked(&s_reqs[i]);
            break;
        }
    }
    pthread_mutex_unlock(&s_lock);
    return heard;
}

void plugin_ipc_forget(const char *req_id) {
    (void)plugin_ipc_take_back(req_id);
}

static void handle_reply_datagram(const cJSON *obj) {
    const cJSON *jid = cJSON_GetObjectItemCaseSensitive(obj, "id");
    const cJSON *jok = cJSON_GetObjectItemCaseSensitive(obj, "ok");
    if (!cJSON_IsString(jid) || !jid->valuestring || !jid->valuestring[0]) return;
    if (!cJSON_IsBool(jok)) return;

    const cJSON *jreason = cJSON_GetObjectItemCaseSensitive(obj, "reason");
    const cJSON *jdata = cJSON_GetObjectItemCaseSensitive(obj, "data");
    char reason[PLUGIN_IPC_REASON_MAX];
    sanitize_reason(cJSON_IsString(jreason) ? jreason->valuestring : NULL, reason, sizeof(reason));
    int ok = cJSON_IsTrue(jok) ? 1 : 0;

    plugin_ipc_reply_fn fn = NULL;
    void *arg = NULL;
    pthread_mutex_lock(&s_lock);
    for (int i = 0; i < PLUGIN_IPC_MAX_PENDING; i++) {
        if (s_reqs[i].used && !s_reqs[i].done && strcmp(s_reqs[i].id, jid->valuestring) == 0) {
            s_reqs[i].done = 1;
            s_reqs[i].ok = ok;
            snprintf(s_reqs[i].reason, sizeof(s_reqs[i].reason), "%s", reason);
            fn = s_reqs[i].fn;
            arg = s_reqs[i].arg;
            if (s_reqs[i].want_data && jdata && !fn) {
                char *serialized = cJSON_PrintUnformatted(jdata);
                if (serialized && strlen(serialized) <= PLUGIN_IPC_MAX_DGRAM) {
                    free(s_reqs[i].data_json);
                    s_reqs[i].data_json = serialized;
                } else {
                    free(serialized);
                }
            }
            if (fn) clear_req_slot_locked(&s_reqs[i]);
            if (s_cond_init) pthread_cond_broadcast(&s_cond);
            break;
        }
    }
    pthread_mutex_unlock(&s_lock);
    if (fn) fn(arg, ok, reason);
}

static void handle_state_datagram(const cJSON *obj) {
    const char *reporter = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(obj, "reporter"));
    if (!reporter || !plugin_mgr_is_safe_id(reporter) || strcmp(reporter, "ha") == 0) {
        return;
    }
    cJSON *ans = NULL;
    int code = device_state_report(obj, DEVICE_STATE_SENDER_PLUGIN, &ans);
    if (code != 200) {
        const char *err = ans ? cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(ans, "error")) : NULL;
        printf("[!] Plugin '%s' state report rejected (%d): %s\n", reporter, code, err ? err : "unknown error");
    } else if (ans) {
        const cJSON *rej = cJSON_GetObjectItemCaseSensitive(ans, "rejected");
        if (cJSON_IsArray(rej) && cJSON_GetArraySize(rej) > 0) {
            const cJSON *first = cJSON_GetArrayItem(rej, 0);
            const char *dev = first ? cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(first, "device")) : NULL;
            const char *err = first ? cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(first, "error")) : NULL;
            printf("[!] Plugin '%s' state report: %d entry(s) rejected (first %s: %s)\n",
                   reporter, cJSON_GetArraySize(rej), dev ? dev : "?", err ? err : "?");
        }
        /* entries applied with input null: the plugin has no answer to read, so the log says it */
        const cJSON *drop = cJSON_GetObjectItemCaseSensitive(ans, "inputs_dropped");
        if (cJSON_IsArray(drop) && cJSON_GetArraySize(drop) > 0) {
            const cJSON *first = cJSON_GetArrayItem(drop, 0);
            const char *dev = first ? cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(first, "device")) : NULL;
            const char *err = first ? cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(first, "error")) : NULL;
            printf("[!] Plugin '%s' state report: input of %d device(s) dropped, input null (first %s: %s)\n",
                   reporter, cJSON_GetArraySize(drop), dev ? dev : "?", err ? err : "?");
        }
        /* and entries applied without some of their command states */
        const cJSON *cdrop = cJSON_GetObjectItemCaseSensitive(ans, "commands_dropped");
        if (cJSON_IsArray(cdrop) && cJSON_GetArraySize(cdrop) > 0) {
            const cJSON *first = cJSON_GetArrayItem(cdrop, 0);
            const char *dev = first ? cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(first, "device")) : NULL;
            const char *err = first ? cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(first, "error")) : NULL;
            printf("[!] Plugin '%s' state report: commands of %d device(s) dropped (first %s: %s)\n",
                   reporter, cJSON_GetArraySize(cdrop), dev ? dev : "?", err ? err : "?");
        }
    }
    cJSON_Delete(ans);
}

void plugin_ipc_poll(void) {
    if (s_fd < 0) return;

    char buf[PLUGIN_IPC_MAX_DGRAM + 1];
    for (int i = 0; i < PLUGIN_IPC_MAX_POLL_BATCH; i++) {
        ssize_t n = recvfrom(s_fd, buf, PLUGIN_IPC_MAX_DGRAM, 0, NULL, NULL);
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) break;
            break;
        }
        if (n == 0) continue;
        buf[n] = '\0';

        cJSON *obj = cJSON_ParseWithLength(buf, (size_t)n);
        if (!obj || !cJSON_IsObject(obj)) {
            cJSON_Delete(obj);
            continue;
        }

        if (cJSON_GetObjectItemCaseSensitive(obj, "id")) {
            handle_reply_datagram(obj);
        } else if (cJSON_GetObjectItemCaseSensitive(obj, "reporter") &&
                   cJSON_GetObjectItemCaseSensitive(obj, "states")) {
            handle_state_datagram(obj);
        }
        cJSON_Delete(obj);
    }
}

void plugin_ipc_tick(void) {
    while (tell_overdue(PLUGIN_IPC_REPLY_MAX_MS)) {
    }
    long long now = mono_ms();
    pthread_mutex_lock(&s_lock);
    for (int i = 0; i < PLUGIN_IPC_MAX_PENDING; i++) {
        if (s_reqs[i].used && !s_reqs[i].done && now - s_reqs[i].created_ms > PLUGIN_IPC_REQ_TTL_MS) {
            clear_req_slot_locked(&s_reqs[i]);
        }
    }
    pthread_mutex_unlock(&s_lock);
}
