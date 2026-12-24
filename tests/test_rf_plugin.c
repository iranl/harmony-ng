/* hub_rf's side of remote plugins (payload/source/rf_plugin.c): a control request and its ACK,
 * the plugin list a remote sends back (entries, repeats, the end with the remote's free space),
 * the app state it reports, and which staged package paths hub_rf takes.
 *
 * The radio is a stub: a list request is answered at once with the frames the test sets, as a
 * remote would send them after its ACK. */
#include <pthread.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "rf_plugin.h"
#include "rf_proto.h"
#include "rf_state.h"

static int failed;
#define CHECK(c, what) do { if (c) printf("  PASS %s\n", what); else { printf("  FAIL %s (line %d)\n", what, __LINE__); failed++; } } while (0)

/* ---------------------------------------------------------------- what hub_rf would give */

volatile bool g_running = true;
remote_version_t g_remote_versions[MAX_PAIRED_REMOTES];
uint8_t g_tx_seq;
__thread int g_ack_status;
__thread uint8_t g_ack_payload[25];
volatile bool g_config_push_running;

uint64_t get_monotonic_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}
bool is_ota_busy(void) { return false; }
static bool s_blob_busy;
bool rf_blob_busy(void) { return s_blob_busy; } /* rf_blob.c's: an IR blob being sent */
bool is_companion_slot(uint8_t slot) { return slot == 6; }
int http_request_local(int port, const char *method, const char *endpoint, const char *json_body, char *resp,
                       size_t resp_len, int timeout_ms) {
    (void)port; (void)method; (void)endpoint; (void)json_body; (void)timeout_ms;
    if (resp && resp_len) resp[0] = '\0';
    return 200;
}
int rf_set_power_mode(uint8_t mode) { (void)mode; return 0; }
int rf_wake_remote(uint8_t slot, int attempts) { (void)slot; (void)attempts; return 0; }
bool rf_send_windowed(FILE *f, uint8_t target_slot, uint32_t start, uint32_t tot_chunks, uint32_t tot_bytes,
                      void (*progress)(uint32_t contig, uint32_t tot_chunks, uint32_t tot_bytes),
                      const char *label, char *err, size_t err_sz) {
    (void)f; (void)target_slot; (void)start; (void)tot_chunks; (void)tot_bytes; (void)progress; (void)label;
    if (err && err_sz) snprintf(err, err_sz, "no radio in this test");
    return false;
}

static int s_sent;
int rf_send_frame(rf_frame_t *frame) { (void)frame; s_sent++; return 0; }

/* The remote: its answer to the next control request, and the frames it sends after the ACK */
static int s_answer = 0;          /* -1: no ACK at all */
static uint8_t s_status;
static rf_frame_t s_reply[16];
static int s_nreply;
static rf_frame_t s_last_req;
int rf_send_frame_acked(rf_frame_t *frame, int timeout_ms) {
    (void)timeout_ms;
    s_last_req = *frame;
    if (s_answer != 0) return -1;
    g_ack_status = s_status;
    for (int i = 0; i < s_nreply; i++) rf_plugin_note_ctrl(frame->dev_slot, &s_reply[i]);
    return 0;
}

/* ---------------------------------------------------------------- frames */

static void entry(int i, int n, uint8_t type_flags, const char *id, uint8_t a, uint8_t b, uint8_t c) {
    uint8_t p[25] = { RF_PLUGIN_OP_ENTRY, (uint8_t)i, (uint8_t)n, type_flags, a, b, c };
    memcpy(&p[7], id, strlen(id));
    rf_build_frame(&s_reply[s_nreply++], 1, RF_MSG_PLUGIN_CTRL, 0, 0, p, sizeof(p));
}

static void put32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

static void end(int n, uint32_t data_free, uint32_t keep, uint32_t tmp_free, uint32_t tmp_need) {
    uint8_t p[25] = { RF_PLUGIN_OP_LIST_END, 0, (uint8_t)n };
    put32(&p[3], data_free);
    put32(&p[7], keep);
    put32(&p[11], tmp_free);
    put32(&p[15], tmp_need);
    rf_build_frame(&s_reply[s_nreply++], 1, RF_MSG_PLUGIN_CTRL, 0, 0, p, sizeof(p));
}

int main(void) {
    rf_plugin_entry_t e[RF_PLUGIN_LIST_MAX];
    rf_plugin_space_t sp;

    /* a control request and its ACK */
    uint8_t st = 0xEE;
    s_status = RF_PLUGIN_ERR_NOT_FOUND;
    CHECK(rf_plugin_ctrl(1, RF_PLUGIN_OP_LAUNCH, RF_PLUGIN_ENTRY_APPS, "snake", &st) == 0 && st == RF_PLUGIN_ERR_NOT_FOUND,
          "a control request gives the remote's status");
    CHECK(s_last_req.msg_type == RF_MSG_PLUGIN_CTRL && s_last_req.payload[0] == RF_PLUGIN_OP_LAUNCH &&
              strcmp((const char *)&s_last_req.payload[2], "snake") == 0 && (s_last_req.flags & RF_FLAG_ACK_REQ),
          "it names the operation and the id, and asks for an ACK");
    s_answer = -1;
    CHECK(rf_plugin_ctrl(1, RF_PLUGIN_OP_STOP, 0, NULL, &st) == -1, "no ACK: no answer");
    s_answer = 0;
    s_status = 0;
    CHECK(rf_plugin_ctrl(0, RF_PLUGIN_OP_STOP, 0, NULL, &st) == -1 && rf_plugin_ctrl(7, RF_PLUGIN_OP_STOP, 0, NULL, &st) == -1,
          "a slot out of range is refused");

    /* before any list: no room known */
    rf_plugin_space(1, &sp);
    CHECK(sp.data_free_kb == 0 && sp.tmp_free_kb == 0, "no room is known before a list");

    /* the list, with the room at its end */
    s_nreply = 0;
    entry(0, 3, RF_PLUGIN_TYPE_THEME | RF_PLUGIN_FLAG_ACTIVE, "neon", 1, 2, 3);
    entry(1, 3, RF_PLUGIN_TYPE_APP, "snake", 1, 0, 0);
    entry(1, 3, RF_PLUGIN_TYPE_APP, "snake", 1, 0, 0); /* the radio sent it twice */
    entry(2, 3, RF_PLUGIN_TYPE_APP, "Bad/Id", 1, 0, 0);
    end(3, 32028, 4096, 29356, 5120);
    int n = rf_plugin_list(1, e, RF_PLUGIN_LIST_MAX, 500);
    CHECK(n == 2, "the list holds each valid plugin once");
    CHECK(n >= 1 && strcmp(e[0].id, "neon") == 0 && e[0].type == RF_PLUGIN_TYPE_THEME &&
              (e[0].flags & RF_PLUGIN_FLAG_ACTIVE) && e[0].ver[0] == 1 && e[0].ver[1] == 2 && e[0].ver[2] == 3,
          "an entry: id, type, flags and version");
    CHECK(n >= 2 && strcmp(e[1].id, "snake") == 0 && e[1].type == RF_PLUGIN_TYPE_APP, "the app");
    rf_plugin_space(1, &sp);
    CHECK(sp.data_free_kb == 32028 && sp.data_keep_kb == 4096 && sp.tmp_free_kb == 29356 && sp.tmp_need_kb == 5120,
          "the room the remote reported is kept for the slot");
    rf_plugin_space(2, &sp);
    CHECK(sp.data_free_kb == 0, "another slot has none");

    /* an older remote: zeros at the end */
    s_nreply = 0;
    end(0, 0, 0, 0, 0);
    CHECK(rf_plugin_list(1, e, RF_PLUGIN_LIST_MAX, 500) == 0, "an empty list");
    rf_plugin_space(1, &sp);
    CHECK(sp.data_free_kb == 0 && sp.tmp_need_kb == 0, "a remote that reports no room: none known");

    /* no end: no list */
    s_nreply = 0;
    entry(0, 1, RF_PLUGIN_TYPE_APP, "snake", 1, 0, 0);
    CHECK(rf_plugin_list(1, e, RF_PLUGIN_LIST_MAX, 300) == -1, "a list without its end is no list");
    s_nreply = 0;
    s_answer = -1;
    CHECK(rf_plugin_list(1, e, RF_PLUGIN_LIST_MAX, 300) == -1, "no ACK: no list");
    s_answer = 0;

    /* frames outside a list request are not taken into one */
    {
        rf_frame_t f;
        uint8_t p[25] = { RF_PLUGIN_OP_ENTRY, 0, 1, RF_PLUGIN_TYPE_APP, 1, 0, 0, 'x' };
        rf_build_frame(&f, 1, RF_MSG_PLUGIN_CTRL, 0, 0, p, sizeof(p));
        rf_plugin_note_ctrl(1, &f);
        s_nreply = 0;
        end(0, 100, 10, 100, 10);
        CHECK(rf_plugin_list(1, e, RF_PLUGIN_LIST_MAX, 500) == 0, "an entry sent outside a request is dropped");
    }

    /* the app state the remote reports */
    {
        rf_frame_t f;
        uint8_t p[25] = { RF_PLUGIN_OP_APP_STATE, RF_APP_STATE_RUNNING, 'd', 'o', 'o', 'm' };
        rf_build_frame(&f, 2, RF_MSG_PLUGIN_CTRL, 9, RF_FLAG_ACK_REQ, p, sizeof(p));
        int sent = s_sent;
        rf_plugin_note_ctrl(2, &f);
        char id[RF_PLUGIN_ID_MAX + 1];
        CHECK(rf_plugin_app_state(2, id, sizeof(id)) == RF_APP_STATE_RUNNING && strcmp(id, "doom") == 0,
              "the running app is noted per slot");
        CHECK(s_sent == sent + 1, "a frame that asks for an ACK gets one");
    }

    /* the staged package paths hub_rf sends */
    mkdir(RF_PLUGIN_STAGE_DIR, 0700);
    const char *good = RF_PLUGIN_STAGE_DIR "/neon-1.0.0.tar.gz";
    FILE *f = fopen(good, "w");
    if (f) { fputs("x", f); fclose(f); }
    CHECK(rf_plugin_stage_path_ok(good), "a staged package");
    CHECK(!rf_plugin_stage_path_ok(RF_PLUGIN_STAGE_DIR "/missing-1.0.0.tar.gz"), "one that is not there");
    CHECK(!rf_plugin_stage_path_ok("/etc/passwd") && !rf_plugin_stage_path_ok(RF_PLUGIN_STAGE_DIR "/../x.tar.gz") &&
              !rf_plugin_stage_path_ok(RF_PLUGIN_STAGE_DIR "/a b.tar.gz") && !rf_plugin_stage_path_ok(RF_PLUGIN_STAGE_DIR "/x.zip"),
          "anything else is refused");
    unlink(good);
    CHECK(rf_plugin_install_start(6, good, "neon") == -2, "a remote without a screen takes no package");
    /* the remote takes one blob at a time: while an IR blob is sent (rf_blob.c), no package starts */
    f = fopen(good, "w");
    if (f) { fputs("x", f); fclose(f); }
    g_remote_versions[0].theme_api = 1;
    s_blob_busy = true;
    CHECK(rf_plugin_install_start(1, good, "neon") == -1 && !rf_plugin_busy(), "an IR blob being sent: busy, nothing starts");
    s_blob_busy = false;
    g_remote_versions[0].theme_api = 0;
    unlink(good);

    if (failed) {
        printf("[-] %d check(s) failed\n", failed);
        return 1;
    }
    printf("[+] rf_plugin: all passed\n");
    return 0;
}
