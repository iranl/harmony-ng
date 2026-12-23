/* The Hub's switch start notice (RF_MSG_ACTIVITY_SYNC with payload[24] RF_ACT_SYNC_STARTING)
 * goes only to remotes that report RF_CAP_SWITCH_START: an older remote takes it for the end of
 * the switch and closes its progress bar. The end notice goes to every remote. A sync query
 * answered mid-switch names the target with RF_ACT_SYNC_QUERY_SWITCHING for such a remote, so a
 * lost end notice does not hold its switch screen. Real hub_rf sources, /dev/rfspi a socket pair;
 * the mock library (HARMONY_MOCK_ACTIVITY_FILES) puts /tmp/activity_* under the mock directory.
 *
 * Then a whole switch through hub_rf's own loop: a remote that reports RF_CAP9_STEP_STATE gets the
 * steps between the start and the end notice, a failure of the last step before the end notice, and
 * before the plain answer to a question that comes first (it closes the switch screen as well);
 * a remote without it gets, byte for byte, what it gets from a switch without steps. */
#undef main
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <time.h>
#include <unistd.h>
#include <sys/socket.h>
#include "rf_state.h"
#include "rf_spi.h"
#include "rf_sync.h"

static int s_radio_fd = -1;
static int s_fail;
#define CHECK(cond, msg) do { if (!(cond)) { printf("[-] %s\n", msg); s_fail = 1; } else printf("[+] %s\n", msg); } while (0)

/* Activity sync frames per slot in the socket, with the state byte of the last one */
static void drain(int counts[16], int states[16]) {
    memset(counts, 0, 16 * sizeof(int));
    uint8_t buf[64];
    ssize_t n;
    while ((n = recv(s_radio_fd, buf, sizeof(buf), MSG_DONTWAIT)) > 0) {
        if (n >= 30 && buf[0] == 0x12 && buf[3] == RF_MSG_ACTIVITY_SYNC) {
            counts[buf[1] & 0x0F]++;
            states[buf[1] & 0x0F] = buf[5 + 24];
        }
    }
}

static void put_file(const char *path, const char *text) {
    FILE *f = fopen(path, "w");
    if (!f) { perror(path); exit(1); }
    fputs(text, f);
    fclose(f);
}

/* The frames hub_rf sent, in order */
typedef struct { uint8_t raw[64][30]; int n; } stream_t;

static void collect(stream_t *st) {
    uint8_t buf[64];
    ssize_t n;
    while ((n = recv(s_radio_fd, buf, sizeof(buf), MSG_DONTWAIT)) > 0) {
        if (n >= 30 && st->n < 64) memcpy(st->raw[st->n++], buf, 30);
    }
}

/* hub_rf's loop looks at the files every 200 ms. Here it looks when the test says so: what the test
 * does between two looks stays between them, however slow the machine is. */
#define LOOP_WAIT_US 200000
static __thread bool t_is_loop;
static pthread_mutex_t s_loop_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t s_loop_cond = PTHREAD_COND_INITIALIZER;
static bool s_loop_waits, s_loop_may_look;

int __real_usleep(useconds_t us);
int __wrap_usleep(useconds_t us) {
    if (!t_is_loop || us != LOOP_WAIT_US) return __real_usleep(us);
    pthread_mutex_lock(&s_loop_lock);
    s_loop_waits = true;
    pthread_cond_broadcast(&s_loop_cond);
    while (!s_loop_may_look) pthread_cond_wait(&s_loop_cond, &s_loop_lock);
    s_loop_may_look = false;
    pthread_mutex_unlock(&s_loop_lock);
    return 0;
}

static void *loop_thread(void *arg) {
    t_is_loop = true;
    return activity_sync_worker(arg);
}

static void loop_go(void) {
    pthread_mutex_lock(&s_loop_lock);
    s_loop_waits = false;
    s_loop_may_look = true;
    pthread_cond_broadcast(&s_loop_cond);
    pthread_mutex_unlock(&s_loop_lock);
}

/* Until the loop has done its look and waits for the next one */
static void loop_done(void) {
    struct timespec until;
    clock_gettime(CLOCK_REALTIME, &until);
    until.tv_sec += 30;
    pthread_mutex_lock(&s_loop_lock);
    while (!s_loop_waits) {
        if (pthread_cond_timedwait(&s_loop_cond, &s_loop_lock, &until) != 0) {
            printf("[-] hub_rf's loop does not come back to its wait of %d us\n", LOOP_WAIT_US);
            exit(1);
        }
    }
    pthread_mutex_unlock(&s_loop_lock);
}

/* Two looks: the second one must add nothing */
static void loop_looks(void) {
    for (int i = 0; i < 2; i++) {
        loop_go();
        loop_done();
    }
}

static void both_ask(void) {
    for (int i = 0; i < 2; i++) {
        rf_frame_t ask;
        uint8_t type = 0x01;
        rf_build_frame(&ask, (uint8_t)(i + 1), RF_MSG_SYNC_REQUEST, (uint8_t)(200 + i), 0, &type, 1);
        handle_rf_frame(&ask);
    }
}

/* A switch to activity 3 that hub_rf's loop follows, with or without the step file. The remotes ask
 * for the activity in the middle of it, and with ask_at_end once more right after the daemon ended
 * it, before the loop looks. */
static void run_switch(stream_t *st, bool steps, const bool shows_steps[2], bool ask_at_end) {
    static int serial = 10; /* another one at every write, as the daemon's */
    char line[200];
    memset(st, 0, sizeof(*st));
    unlink("/tmp/activity_step");
    unlink("/tmp/activity_state");
    unlink("/tmp/activity_target");
    for (int i = 0; i < 2; i++) {
        g_remote_versions[i].caps = RF_CAP_LONG_NAMES | RF_CAP_SWITCH_START;
        g_remote_versions[i].caps9 = shows_steps[i] ? RF_CAP9_STEP_STATE : RF_CAP9_DEVICE_ICONS;
        g_paired_remotes[i].last_seen_mono_s = (uint32_t)(get_monotonic_ms() / 1000);
    }
    g_tx_seq = 0;
    g_running = true;
    s_loop_waits = s_loop_may_look = false;
    pthread_t th;
    if (pthread_create(&th, NULL, loop_thread, NULL) != 0) { perror("pthread_create"); exit(1); }
    loop_done();
    put_file("/tmp/activity_target", "3\n");
    if (steps) {
        snprintf(line, sizeof(line), "%d\t3\t1\t2\tacked\t0\t1234\tPowerOn\t\n", ++serial);
        put_file("/tmp/activity_step", line);
    }
    put_file("/tmp/activity_state", "starting\n");
    loop_looks();
    both_ask();
    if (steps) {
        /* the last step fails and ends the switch, both between two looks of the loop */
        const char *failed = "3\t2\t2\tfailed\t0\t1234\tInputHdmi1\tno acknowledgement";
        serial++;
        snprintf(line, sizeof(line), "%d\t%s\n%d\t%s\n", serial, failed, serial, failed);
        put_file("/tmp/activity_step", line);
        put_file("/tmp/activity_state", "idle\n");
    } else {
        put_file("/tmp/activity_state", "idle\n");
    }
    unlink("/tmp/activity_target");
    if (ask_at_end) both_ask();
    loop_looks();
    g_running = false;
    loop_go();
    pthread_join(th, NULL);
    collect(st);
}

/* The kinds of frame of one slot: S start, E end, Q the answer to its question, s step, F failed step */
static void kinds(const stream_t *st, int slot, char *out) {
    for (int i = 0; i < st->n; i++) {
        const uint8_t *r = st->raw[i];
        if ((r[1] & 0x0F) != slot) continue;
        if (r[3] == RF_MSG_ACTIVITY_SYNC) {
            *out++ = r[5 + 24] == RF_ACT_SYNC_STARTING ? 'S' : r[5 + 24] == RF_ACT_SYNC_COMPLETE ? 'E' : 'Q';
        } else if (r[3] == RF_MSG_STEP_STATE) {
            *out++ = r[5] == RF_STEP_FAILED ? 'F' : 's';
        }
    }
    *out = '\0';
}

static void whole_switch(void) {
    static const bool one[2] = { true, false }, none[2] = { false, false };
    static stream_t without, with, mixed;
    char k1[65], k2[65];
    run_switch(&without, false, none, false); /* takes the time sync that is due with it */
    run_switch(&without, false, none, false);
    run_switch(&with, true, none, false);
    CHECK(without.n >= 6 && without.n == with.n && memcmp(without.raw, with.raw, sizeof(with.raw)) == 0,
          "remotes without the capability: the same frames, byte for byte, with and without steps");
    run_switch(&mixed, true, one, false);
    kinds(&mixed, 1, k1);
    kinds(&mixed, 2, k2);
    printf("    slot 1: %s, slot 2: %s\n", k1, k2);
    CHECK(strcmp(k1, "SsQsFE") == 0, "a switch with steps: start, step, the answer and the step again, the failure, the end");
    CHECK(strcmp(k2, "SQE") == 0, "the other remote at its side: start, answer, end");
    run_switch(&mixed, true, one, true);
    kinds(&mixed, 1, k1);
    kinds(&mixed, 2, k2);
    printf("    asked at the end: slot 1: %s, slot 2: %s\n", k1, k2);
    CHECK(strcmp(k1, "SsQsFQFE") == 0, "a question between the last step and the end notice: the failure comes before its answer");
    CHECK(strcmp(k2, "SQQE") == 0, "the other remote: the answers alone");
}

int main(void) {
    int sv[2];
    if (socketpair(AF_UNIX, SOCK_SEQPACKET, 0, sv) != 0) { perror("socketpair"); return 1; }
    g_rf_fd = sv[0];
    s_radio_fd = sv[1];

    for (int i = 0; i < MAX_PAIRED_REMOTES; i++) {
        g_paired_remotes[i].slot = (uint8_t)(i + 1);
        g_paired_remotes[i].active = true;
        g_paired_remotes[i].model = REMOTE_MODEL_JUNIPER;
        g_paired_remotes[i].equad_id = RF_EQUAD_JUNIPER;
    }
    g_has_paired_device = true;
    g_remote_versions[0].caps = RF_CAP_LONG_NAMES | RF_CAP_SWITCH_START; /* slot 1: new remote */
    g_remote_versions[1].caps = RF_CAP_LONG_NAMES;                       /* slot 2: older remote */

    if (!getenv("HARMONY_MOCK_ACTIVITY_FILES")) {
        printf("[-] test_rf_switch_notice: run it with HARMONY_MOCK_ACTIVITY_FILES=1 and the mock library\n");
        return 1;
    }
    int counts[16], states[16];
    rf_send_hub_activity_sync_state("3", 1, RF_ACT_SYNC_STARTING);
    drain(counts, states);
    CHECK(counts[1] == 1 && states[1] == RF_ACT_SYNC_STARTING, "start notice sent to the remote that reports it");
    CHECK(counts[2] == 0, "no start notice for the older remote");

    rf_send_hub_activity_sync_state("3", 2, RF_ACT_SYNC_COMPLETE);
    drain(counts, states);
    CHECK(counts[1] == 1 && counts[2] == 1 && states[1] == RF_ACT_SYNC_COMPLETE && states[2] == RF_ACT_SYNC_COMPLETE,
          "end notice sent to both remotes");

    FILE *fs = fopen("/tmp/activity_state", "w");
    FILE *ft = fopen("/tmp/activity_target", "w");
    if (!fs || !ft) { perror("/tmp/activity_*"); return 1; }
    fputs("starting\n", fs);
    fclose(fs);
    fputs("3\n", ft);
    fclose(ft);
    rf_send_hub_activity_query_reply(3, 1);
    rf_send_hub_activity_query_reply(4, 2);
    drain(counts, states);
    CHECK(counts[1] == 1 && states[1] == RF_ACT_SYNC_QUERY_SWITCHING, "query mid-switch: the new remote hears the switch runs");
    CHECK(counts[2] == 1 && states[2] == RF_ACT_SYNC_QUERY, "query mid-switch: the older remote gets the plain answer");
    unlink("/tmp/activity_state");
    unlink("/tmp/activity_target");
    rf_send_hub_activity_query_reply(5, 1);
    drain(counts, states);
    CHECK(counts[1] == 1 && states[1] == RF_ACT_SYNC_QUERY, "query after the switch: plain answer");

    /* A remote whose caps changed keeps a step list built for the old ones: a new config version
       makes it ask for the push */
    snprintf(g_remote_versions[1].sw_version, sizeof(g_remote_versions[1].sw_version), "2.5.2");
    g_config_version = 5;
    uint8_t rep[25] = {2, 5, 3, 5, RF_CAP_LONG_NAMES | RF_CAP_SWITCH_START};
    rf_frame_t vf;
    rf_build_frame(&vf, 2, RF_MSG_VERSION_REPORT, 6, 0, rep, 25);
    handle_rf_frame(&vf);
    CHECK(g_config_version == 6, "caps changed: new config version");
    rf_build_frame(&vf, 2, RF_MSG_VERSION_REPORT, 7, 0, rep, 25);
    handle_rf_frame(&vf);
    CHECK(g_config_version == 6, "the same caps again: no new version");
    rep[3] = 6;
    rep[9] = RF_CAP9_STEP_STATE;
    rf_build_frame(&vf, 2, RF_MSG_VERSION_REPORT, 8, 0, rep, 25);
    handle_rf_frame(&vf);
    CHECK(g_config_version == 6 && g_remote_versions[1].caps9 == RF_CAP9_STEP_STATE, "it shows steps now: kept, no new version (no pushed data depends on it)");
    rep[9] = RF_CAP9_STEP_STATE | RF_CAP9_DEVICE_ICONS;
    rf_build_frame(&vf, 2, RF_MSG_VERSION_REPORT, 9, 0, rep, 25);
    handle_rf_frame(&vf);
    CHECK(g_config_version == 7, "it shows the icons of device entries now: a new version");
    drain(counts, states);

    whole_switch();

    close(sv[0]);
    close(sv[1]);
    if (s_fail) {
        printf("[-] test_rf_switch_notice: FAILED\n");
        return 1;
    }
    printf("[+] test_rf_switch_notice: all checks passed\n");
    return 0;
}
