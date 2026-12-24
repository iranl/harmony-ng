/*
 * The activity machine on its own thread (orchestrator.c, roadmap 3.2): commands go out with the
 * queue lock released, so a request never waits for a send, whatever lock the send needs; a cancel
 * or a switch asked while a command goes out; the shutdown; and requests from several threads at
 * once. Run under ThreadSanitizer too (tests/suite.d/26-unit-tests-b.sh).
 */
#include "orch_sandbox.h"

#include "../payload/source/orchestrator.c"
#include "orch_stubs.h"

/* the lock of the MQTT client: a send over MQTT takes it, and the main loop holds it while a
 * message asks for a switch */
static pthread_mutex_t s_client = PTHREAD_MUTEX_INITIALIZER;
static int s_send_ms;     /* every send takes this long */
static int s_sending_now; /* a send is inside stub_send() */
static int s_overlaps;    /* sends that ran at the same time as another */

int stub_send(const char *device, const char *command, int action) {
    (void)device; (void)command; (void)action;
    if (__atomic_add_fetch(&s_sending_now, 1, __ATOMIC_ACQ_REL) > 1) __atomic_add_fetch(&s_overlaps, 1, __ATOMIC_ACQ_REL);
    int ms = __atomic_load_n(&s_send_ms, __ATOMIC_ACQUIRE);
    if (ms) usleep((useconds_t)ms * 1000);
    pthread_mutex_lock(&s_client);
    pthread_mutex_unlock(&s_client);
    __atomic_sub_fetch(&s_sending_now, 1, __ATOMIC_ACQ_REL);
    return 0;
}

static void send_takes(int ms) { __atomic_store_n(&s_send_ms, ms, __ATOMIC_RELEASE); }

static int at_rest(void) {
    orch_status_t st;
    queue_lock();
    orch_get_status(&st);
    queue_unlock();
    return !st.busy && !st.sending && !st.queued[0];
}

static int wait_for(const char *text, long ms) {
    uint64_t end = get_now_ms() + (uint64_t)ms;
    while (get_now_ms() < end) {
        if (text ? count(text) > 0 : at_rest()) return 1;
        usleep(500);
    }
    return 0;
}

static void reset_to(const char *act) {
    orch_cancel();
    wait_for(NULL, 3000);
    queue_lock();
    pthread_mutex_lock(&g_act_lock);
    snprintf(g_current_act, sizeof(g_current_act), "%s", act);
    set_state(strcmp(act, ORCH_POWEROFF_ID) == 0 ? ORCH_STATE_IDLE : ORCH_STATE_RUNNING);
    pthread_mutex_unlock(&g_act_lock);
    queue_unlock();
    rec_clear();
}

/* a request during a send returns well before the send ends; far apart, as a CI machine can stand
 * still for a few hundred ms */
#define SEND_MS 600
#define AT_ONCE_MS 500

static void test_requests_do_not_wait(void) {
    printf("[-] a request while a command goes out\n");
    send_takes(SEND_MS);
    reset_to("-1");
    check(orch_switch_activity("A", 0, NULL, 0) == 0, "the start is accepted");
    check(wait_for("send tv/PowerOn", 2000), "its first command goes out");
    /* the main loop, inside the MQTT client's callback */
    pthread_mutex_lock(&s_client);
    uint64_t t = get_now_ms();
    int rc = orch_switch_activity("B", 0, NULL, 0);
    orch_status_t st;
    orch_get_status(&st);
    uint64_t took = get_now_ms() - t;
    pthread_mutex_unlock(&s_client);
    check(rc >= 0 && took < AT_ONCE_MS, "a switch asked under the MQTT client's lock returns while the send waits for that lock");
    check(st.busy && st.sending, "the status is read meanwhile");
    send_takes(0);
    check(wait_for(NULL, 3000) && strcmp(orch_get_current_activity(), "B") == 0, "both ran; the Hub is in B");
}

static void test_cancel_during_send(void) {
    printf("[-] a cancel while a command goes out\n");
    send_takes(SEND_MS);
    reset_to("-1");
    orch_switch_activity("A", 0, NULL, 0);
    wait_for("send tv/PowerOn", 1000);
    uint64_t t = get_now_ms();
    orch_cancel();
    check(get_now_ms() - t < AT_ONCE_MS, "it returns at once");
    check(orch_get_state() == ORCH_STATE_IDLE, "the state is that before the start");
    check(orch_is_sending(), "sending until the command is out");
    check(wait_for("state idle -1 busy=0 sending=0 queued=null", 3000), "then the event says it is over");
    usleep(100000);
    check_sends("send tv/PowerOn", "nothing follows");

    /* the key a step is just pressing */
    reset_to("-1");
    orch_switch_activity("H", 0, NULL, 0);
    wait_for("press tv/Up", 1000);
    orch_cancel();
    check(wait_for("release tv/Up", 4000), "the key that was going down is released");
    check(wait_for(NULL, 3000), "and nothing is sent any more");
    check_sends("press tv/Up | release tv/Up", "one press, one release");

    /* held for 5 s, nothing being sent */
    send_takes(0);
    reset_to("-1");
    orch_switch_activity("H", 0, NULL, 0);
    wait_for("press tv/Up", 1000);
    usleep(20000);
    orch_cancel();
    check(count("release tv/Up") == 1, "a held key is released before the cancel returns");
}

static void test_switch_during_tail_send(void) {
    printf("[-] a switch while a command of the last start's tail goes out\n");
    send_takes(0);
    reset_to("-1");
    orch_switch_activity("A", 0, NULL, 0);
    wait_for("send av/PowerOn", 1000);
    send_takes(SEND_MS);
    check(wait_for("send av/Input", 1000), "the tail's command goes out");
    check(orch_switch_activity("A", 0, NULL, 0) == 0, "the activity that runs, asked again: nothing to do");
    check(orch_switch_activity("B", 0, NULL, 0) == 1, "another one: it starts when the command is out");
    send_takes(0);
    check(wait_for(NULL, 3000) && strcmp(orch_get_current_activity(), "B") == 0, "it ran");
    check(count("send av/Input") == 1, "the tail's command went out once");
}

static unsigned s_waiting;
static unsigned bus_waiting(void) { return __atomic_load_n(&s_waiting, __ATOMIC_ACQUIRE); }

static void test_bus(void) {
    printf("[-] the event bus is full\n");
    send_takes(0);
    reset_to("-1");
    __atomic_store_n(&s_waiting, 60, __ATOMIC_RELEASE);
    usleep(20000);
    orch_switch_activity("A", 0, NULL, 0);
    usleep(80000);
    check(count("send *") == 0, "nothing goes out while the main loop has not taken the events");
    __atomic_store_n(&s_waiting, 0, __ATOMIC_RELEASE);
    check(wait_for("send tv/PowerOn", 1000), "then the start goes on");
}

/* ---- requests from several threads ---------------------------------------------------------- */
static int s_stop;
static hub_event_t s_saved = {.type = HUB_EV_CONFIG_CHANGED}; /* activities.json was saved */

static void *requests(void *arg) {
    unsigned seed = (unsigned)(uintptr_t)arg;
    static const char *const k_acts[] = {"A", "B", "H", "-1"};
    while (!__atomic_load_n(&s_stop, __ATOMIC_ACQUIRE)) {
        orch_device_power_info_t info;
        orch_toggle_t toggles[2];
        size_t n = 0;
        orch_status_t st;
        char cur[64];
        switch (rand_r(&seed) % 12) {
        case 0: orch_cancel(); break;
        case 1: orch_power_device("tv", (int)(rand_r(&seed) % 2), 0, &info, NULL); break;
        case 2: orch_repair_activity(orch_get_current_activity(), 0, toggles, 2, &n, NULL, 0, NULL, NULL, 0); break;
        case 3: orch_power_off_if_in("A"); break;
        case 4: orch_input_position("tv", "x", cur); break;
        case 5:
            pthread_mutex_lock(&s_client);
            orch_switch_activity(k_acts[rand_r(&seed) % 4], 0, NULL, 0);
            pthread_mutex_unlock(&s_client);
            break;
        case 6: orch_config_sink(&s_saved, NULL); break;
        case 7: case 8: orch_get_status(&st); orch_is_sending(); orch_get_state(); break;
        default: orch_switch_activity(k_acts[rand_r(&seed) % 4], 0, NULL, 0); break;
        }
        usleep(rand_r(&seed) % 3000);
    }
    return NULL;
}

static void test_many_threads(void) {
    printf("[-] requests from four threads for two seconds\n");
    send_takes(1);
    reset_to("-1");
    pthread_t th[4];
    s_stop = 0;
    for (int i = 0; i < 4; i++) pthread_create(&th[i], NULL, requests, (void *)(uintptr_t)(i + 1));
    usleep(2000000);
    __atomic_store_n(&s_stop, 1, __ATOMIC_RELEASE);
    for (int i = 0; i < 4; i++) pthread_join(th[i], NULL);
    send_takes(0);
    check(wait_for(NULL, 15000), "the machine comes to rest"); /* the last one may hold a key for 5 s */
    check(count("send *") > 0 && __atomic_load_n(&s_overlaps, __ATOMIC_ACQUIRE) == 0, "one command at a time went out");
    reset_to("-1");
    check(orch_switch_activity("B", 0, NULL, 0) == 0 && wait_for(NULL, 3000) &&
              strcmp(orch_get_current_activity(), "B") == 0, "and it still switches");
}

static void test_stop(void) {
    printf("[-] the shutdown\n");
    send_takes(0);
    reset_to("-1");
    orch_switch_activity("H", 0, NULL, 0);
    wait_for("press tv/Up", 1000);
    send_takes(SEND_MS);
    uint64_t t = get_now_ms();
    orch_cancel();
    orch_thread_stop();
    check(get_now_ms() - t < 4 * SEND_MS, "a cancel and the end of the thread, bounded by the sends");
    check(count("release tv/Up") == 1 && !hold_active() && !orch_is_sending(), "no key stays held");
    orch_thread_stop();
    check(orch_thread_start(bus_waiting) == 0, "it can be started again");
    orch_thread_stop();
}

int main(void) {
    alarm(120); /* a deadlock ends the test */
    s_real_clock = 1;
    sandbox_make();
    s_acts = cJSON_Parse("{\"activities\":[{\"id\":\"A\"},{\"id\":\"B\"},{\"id\":\"H\"}]}");
    s_saved.payload = cJSON_Parse("{\"files\":[\"activities\"]}");
    static const char *const k_from[] = {"-1", "A", "B", "H"};
    for (int i = 0; i < 4; i++) {
        plan_t *p;
        if (strcmp(k_from[i], "A") != 0) {
            p = plan(k_from[i], "A");
            main_step(p, STEP_ACT_DEVICE_CMD, "tv", "PowerOn", 10);
            main_step(p, STEP_ACT_DEVICE_CMD, "av", "PowerOn", 10);
            main_step(p, STEP_ACT_SWITCHED, NULL, NULL, 0);
            tail_step(p, 4, 30, "av", "Input", 10);
        }
        if (strcmp(k_from[i], "B") != 0) {
            p = plan(k_from[i], "B");
            main_step(p, STEP_ACT_DEVICE_CMD, "box", "PowerOn", 10);
            main_step(p, STEP_ACT_SWITCHED, NULL, NULL, 0);
        }
        if (strcmp(k_from[i], "H") != 0) {
            p = plan(k_from[i], "H");
            main_step(p, STEP_ACT_DEVICE_CMD, "tv", "Up", 10)->hold_ms = 5000;
            main_step(p, STEP_ACT_SWITCHED, NULL, NULL, 0);
        }
    }
    for (int i = 1; i < 4; i++) {
        plan_t *p = plan(k_from[i], "-1");
        main_step(p, STEP_ACT_DEVICE_CMD, "tv", "PowerOff", 10);
        main_step(p, STEP_ACT_SWITCHED, NULL, NULL, 0);
    }
    check(orch_thread_start(bus_waiting) == 0, "the thread starts");
    test_requests_do_not_wait();
    test_cancel_during_send();
    test_switch_during_tail_send();
    test_bus();
    test_many_threads();
    test_stop();
    check(sandbox_remove(), "every file the orchestrator wrote was in the test's own folder, under a known name");
    cJSON_Delete(s_acts);
    cJSON_Delete(s_saved.payload);
    if (g_fails) {
        printf("[!] %d check(s) failed\n", g_fails);
        return 1;
    }
    printf("[+] The activity machine on its own thread: all checks passed\n");
    return 0;
}
