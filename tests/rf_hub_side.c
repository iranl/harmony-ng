/* hub_rf's senders of the step state and of the single fixes, next to the remote's own code in one
 * test program (tests/test_remote_steps.c): both sides use the same names, so hub_rf's get another
 * one here. The daemon and the radio are stubs. rf_hub_side.h is what the test sees. */
#define rf_send_frame hubside_rf_send_frame
#define rf_send_frame_acked hubside_rf_send_frame_acked
#define g_tx_seq hubside_tx_seq
#define g_rf_fd hubside_rf_fd
#define get_monotonic_ms hubside_monotonic_ms
#include "../payload/source/activity_step_file.c"
#undef STEP_LINE_MAX
#define s_lock hubside_step_lock
#define s_path hubside_step_path
#define s_failed hubside_step_failed
#include "../payload/source/rf_step_state.c"
#undef s_lock
#undef s_path
#undef s_failed
#define s_lock hubside_fix_lock
#define s_last hubside_fix_last
#include "../payload/source/rf_fix.c"
#undef s_lock
#include "rf_hub_side.h"

uint8_t g_tx_seq;
int g_rf_fd = 1;
volatile bool g_config_push_running;
bool rf_plugin_busy(void) { return false; }
bool rf_blob_busy(void) { return false; }
paired_remote_t g_paired_remotes[MAX_PAIRED_REMOTES];
remote_version_t g_remote_versions[MAX_PAIRED_REMOTES];
bool is_companion_slot(uint8_t slot) { (void)slot; return false; }
uint64_t get_monotonic_ms(void) { return 100000; }

static pthread_mutex_t s_air_lock = PTHREAD_MUTEX_INITIALIZER;
static rf_frame_t s_air[128];
static int s_air_n;

int rf_send_frame(rf_frame_t *f) {
    pthread_mutex_lock(&s_air_lock);
    if (s_air_n < 128) s_air[s_air_n++] = *f;
    pthread_mutex_unlock(&s_air_lock);
    return 0;
}
int rf_send_frame_acked(rf_frame_t *f, int timeout_ms) { (void)timeout_ms; return rf_send_frame(f); }

int hubside_frames(void) {
    pthread_mutex_lock(&s_air_lock);
    int n = s_air_n;
    pthread_mutex_unlock(&s_air_lock);
    return n;
}

int hubside_take(rf_frame_t *out, int max) {
    pthread_mutex_lock(&s_air_lock);
    int n = s_air_n < max ? s_air_n : max;
    memcpy(out, s_air, (size_t)n * sizeof(*out));
    s_air_n = 0;
    pthread_mutex_unlock(&s_air_lock);
    return n;
}

static const char *s_help = "{}";
void hubside_help(const char *json) { s_help = json; }
static int s_fixes;
int hubside_fixes(void) { return s_fixes; }
static bool s_no_answer;
void hubside_no_answer(bool on) { s_no_answer = on; }

int http_request_local(int port, const char *method, const char *endpoint, const char *json_body,
                       char *resp, size_t resp_len, int timeout_ms) {
    (void)port; (void)json_body; (void)timeout_ms;
    if (strcmp(endpoint, "/api/activity") == 0) snprintf(resp, resp_len, "{\"activity\":\"12\"}");
    else if (strcmp(method, "GET") == 0) snprintf(resp, resp_len, "%s", s_help);
    else {
        s_fixes++;
        if (s_no_answer) return -1;
        snprintf(resp, resp_len, "{\"state\":\"sent\"}");
    }
    return 200;
}

void hubside_start(const char *step_file) {
    g_paired_remotes[0].slot = 1;
    g_paired_remotes[0].active = true;
    g_paired_remotes[0].last_seen_mono_s = 100;
    g_remote_versions[0].caps9 = RF_CAP9_STEP_STATE;
    activity_step_set_file(step_file);
    rf_step_set_file(step_file);
}

void hubside_begin(const char *activity) { activity_step_note(activity, ORCH_STATE_STARTING, 0, 6, 0, NULL); }

void hubside_step(const char *activity, int step, const char *result, const char *reason, const char *device,
                  const char *command, unsigned ask_ms) {
    orch_frame_t f = { .result = result, .complete = "", .reason = reason, .device = device, .command = command, .ask_ms = ask_ms };
    activity_step_note(activity, ORCH_STATE_STARTING, step, 6, 0, &f);
    rf_step_poll(activity);
}

void hubside_if(const char *activity, int step, const char *result, const char *device, const char *branch, int last) {
    orch_frame_t f = { .result = result, .complete = "", .reason = "", .device = device, .command = "", .branch = branch, .last_step = last };
    activity_step_note(activity, ORCH_STATE_STARTING, step, 6, 0, &f);
    rf_step_poll(activity);
}

void hubside_asked(void) { rf_step_after_switch_answer(1); }

void hubside_request(const rf_frame_t *f) { rf_fix_request(f); }
