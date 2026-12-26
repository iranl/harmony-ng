/*
 * Two activities side by side (orch_set_parallel(), #815): the real builder and the real machine, on
 * the simulated clock and with the configuration of test_orch_takeover.c. A: tv, amp. B: tv, box.
 * C: amp, lamp. P: proj, old. K: cast, dong. Q: tv.
 *
 *  1. without the setting nothing changes; with it, an activity that shares no device starts beside
 *  2. the activity beside is selected without a command
 *  3. a power off ends the current one, one more the other one too, also while the first runs
 *  4. an activity that shares devices replaces the one it shares them with, or both
 *  5. a request during a start waits for its end and its tail; a power off then stops what starts
 *  6. a cancel, an abort, a restart of the daemon, an activity that is deleted, the setting turned off
 *  7. what the state event, the files and the status say
 *  8. random requests, also in the middle of transitions: at rest exactly the devices of the
 *     activities that run are on
 */
#define ORCH_TAKEOVER_NO_MAIN
#pragma GCC diagnostic ignored "-Wunused-function"
#include "test_orch_takeover.c"

static int beside(const char *act_id) {
    orch_status_t st;
    orch_get_status(&st);
    return strcmp(st.beside, act_id) == 0;
}
static int runs(const char *cur, const char *side) { return in(cur) && beside(side) && !busy_or_sending(); }

/* the Hub at rest in cur, with side beside it */
static void both(const char *cur, const char *side) {
    from(cur);
    snprintf(g_side, sizeof(g_side), "%s", side);
    g_beside = g_side_ends = g_queued_after = 0;
    snprintf(g_target_act, sizeof(g_target_act), "%s", cur);
    save_current_activity(cur);
    save_side();
    rec_clear();
}

static void t_start_beside(void) {
    printf("[-] 1. an activity that shares no device\n");
    orch_set_parallel(0);
    both("A", "");
    go("P");
    run_out();
    check(count("send amp/Mute") == 1 && count("send tv/PowerOff") == 1 && runs("P", ""), "without the setting: a switch, A ends");
    orch_set_parallel(1);
    both("A", "");
    check(go("P") == 0, "with it: started");
    check(in("A"), "A is the current one until P is reached");
    run_out();
    check_sends("send proj/PowerOn | send old/Wake", "only P's devices");
    check(runs("P", "A"), "P is current, A runs beside");
    both("A", "");
    go("C");
    run_out();
    check(count("send amp/Mute") == 1 && runs("C", ""), "a shared device: a switch as always");
    both("-1", "");
    go("A");
    run_out();
    check(runs("A", ""), "the first one: nothing beside");
}

static void t_select(void) {
    printf("[-] 2. selecting\n");
    both("P", "A");
    check(go("A") == 0, "the one beside: done at once");
    check_sends("", "no command");
    check(runs("A", "P"), "they change places");
    check(go("A") == 0 && runs("A", "P"), "once more: nothing changes");
}

static void t_off(void) {
    printf("[-] 3. power off\n");
    both("P", "A");
    go("-1");
    run_out();
    check_sends("send proj/PowerOff | send proj/Lid | send old/Menu | send old/Ok", "P's devices only");
    check(runs("A", "") && orch_get_state() == ORCH_STATE_RUNNING, "A is current again, and runs");
    rec_clear();
    go("-1");
    run_out();
    check(count("send tv/PowerOff") == 1 && count("send amp/PowerToggle") == 1 && runs("-1", ""), "one more: the Hub is off");
    both("P", "A");
    go("-1");
    run_to("send proj/PowerOff");
    go("-1");
    run_out();
    check(count("send proj/PowerOff") == 1 && count("send old/Ok") == 1 && count("send tv/PowerOff") == 1 &&
          count("send amp/PowerToggle") == 1 && runs("-1", ""), "one more while the first runs: both end, each device once");
    both("P", "A");
    orch_power_off_all();
    run_out();
    check(count("send proj/PowerOff") == 1 && count("send old/Ok") == 1 && count("send tv/PowerOff") == 1 &&
          count("send amp/PowerToggle") == 1 && runs("-1", ""), "all at once");
}

static void t_shares(void) {
    printf("[-] 4. shared devices\n");
    both("A", "P");
    go("C");
    run_out();
    check(count("send proj/PowerOff") == 0 && count("send tv/PowerOff") == 1 && count("send amp/PowerToggle") == 0 && runs("C", "P"),
          "with the current one: that one ends, P stays");
    both("P", "A");
    go("C");
    run_out();
    check(count("send proj/PowerOff") == 0 && count("send tv/PowerOff") == 1 && count("send amp/PowerToggle") == 0 && runs("C", "P"),
          "with the one beside: that one ends, P stays");
    s_xy[0].devs = "amp proj";
    both("P", "A");
    go("X");
    run_out();
    check(count("send proj/PowerOff") == 0 && count("send proj/PowerOn") == 0 && count("send amp/PowerToggle") == 0 &&
          count("send tv/PowerOff") == 1 && count("send old/Ok") == 1 && runs("X", ""),
          "with both: both end, what it uses of them stays on");
    s_xy[0].devs = "";
    both("P", "A");
    go("K");
    run_out();
    check(count("send proj/PowerOff") == 1 && count("send tv/PowerOff") == 0 && runs("K", "A"), "with none of two: in the place of the current one");
}

static void t_during(void) {
    printf("[-] 5. during a transition\n");
    both("-1", "");
    go("A");
    run_to("send tv/PowerOn");
    check(go("P") == 1, "P during A's start: queued");
    run_out();
    check(at("send proj/PowerOn") > at("send tv/Hdmi1") && count("send tv/PowerOff") == 0 && runs("P", "A"), "A's start ends first");
    both("-1", "");
    go("B"); /* its input goes out 4 s after the switch */
    run_to("send box/Select");
    run_ms(1000);
    check(in("B") && go("P") == 1, "during a tail: queued");
    run_out();
    check(count("send tv/Hdmi2") == 1 && at("send proj/PowerOn") > at("send tv/Hdmi2") && runs("P", "B"), "the tail goes out first");
    both("-1", "");
    go("P");
    run_to("send proj/PowerOn");
    go("-1");
    run_out();
    check_sends("send proj/PowerOn | send proj/PowerOff | send proj/Lid", "control: P alone, off during its start");
    both("A", "");
    go("P");
    run_to("send proj/PowerOn");
    go("-1");
    run_out();
    check_sends("send proj/PowerOn | send proj/PowerOff | send proj/Lid",
                "off during P's start beside A: what P switched, nothing of A");
    check(runs("A", ""), "A runs on");
    both("A", "");
    go("P");
    run_to("send proj/PowerOn");
    go("-1");
    go("-1");
    run_out();
    check(count("send tv/PowerOff") == 1 && count("send amp/PowerToggle") == 1 && runs("-1", ""), "twice: A too");
    both("A", "");
    go("P");
    run_to("send proj/PowerOn");
    check(go("A") == 1, "back to A during P's start: queued");
    run_out();
    check(count("send old/Wake") == 1 && count("send proj/PowerOff") == 0 && runs("A", "P"), "P starts, then A is selected");
    both("A", "");
    go("P");
    run_to("send proj/PowerOn");
    go("K");
    run_out();
    check(count("send tv/PowerOff") == 0 && count("send proj/PowerOff") >= 1 && runs("K", "A"), "K in the place of P, A stays");
    both("P", "A");
    go("-1");
    run_to("send proj/PowerOff");
    check(go("A") == 0, "A during P's power off");
    run_out();
    check(count("send tv/PowerOff") == 0 && runs("A", ""), "the Hub ends there");
}

static void t_edges(void) {
    printf("[-] 6. cancel, restart, deleted, turned off\n");
    both("A", "");
    go("P");
    run_to("send proj/PowerOn");
    orch_cancel();
    check(in("A") && beside(""), "a cancelled start beside: A is still the current one");
    rec_clear();
    go("-1");
    run_out();
    check(count("send proj/PowerOff") >= 1 && count("send tv/PowerOff") == 0 && runs("A", ""), "a power off then ends what it had switched on");
    both("P", "A");
    go("-1");
    run_to("send proj/PowerOff");
    orch_cancel();
    check(in("A") && beside(""), "a cancelled power off: A");
    both("P", "A");
    orch_init();
    check(in("P") && beside("A"), "a restart of the daemon: both");
    both("P", "A");
    s_deleted = "A";
    cJSON *all = s_acts;
    s_acts = cJSON_Parse("{\"activities\":[{\"id\":\"P\"}]}");
    orch_check_current_known();
    check(in("P") && beside(""), "the one beside is deleted");
    both("A", "P");
    orch_check_current_known();
    check(in("P") && beside("") && orch_get_state() == ORCH_STATE_RUNNING, "the current one is deleted: the other one");
    cJSON_Delete(s_acts);
    s_acts = all;
    s_deleted = NULL;
    both("P", "A");
    orch_set_parallel(0);
    go("K");
    run_out();
    check(count("send proj/PowerOff") == 1 && count("send tv/PowerOff") == 1 && count("send amp/PowerToggle") == 1 && runs("K", ""),
          "the setting turned off: the next switch ends both");
    both("P", "A");
    go("A");
    run_out();
    check(count("send proj/PowerOff") == 1 && count("send tv/PowerOff") == 0 && count("send tv/PowerOn") == 0 &&
          count("send amp/PowerToggle") == 0 && runs("A", ""), "or stays in the one asked for");
    orch_set_parallel(1);
    both("P", "A");
    char plan[8192] = "";
    orch_switch_activity("A", 1, plan, sizeof(plan));
    check(strstr(plan, "\"steps\":[]") && runs("P", "A"), "a dry run of a selection: no steps, nothing changes");
    orch_switch_activity("K", 1, plan, sizeof(plan));
    check(strstr(plan, "cast") && strstr(plan, "proj") && !strstr(plan, "\"tv\"") && runs("P", "A"), "a dry run lists what would go out");
}

static void t_says(void) {
    printf("[-] 7. state, files\n");
    both("P", "A");
    orch_status_t st;
    orch_get_status(&st);
    cJSON *o = cJSON_CreateObject();
    orch_running_json(&st, o);
    char *txt = cJSON_PrintUnformatted(o);
    check(strcmp(txt, "{\"running\":[\"P\",\"A\"]}") == 0, "running: the current one first");
    free(txt);
    cJSON_Delete(o);
    char line[32] = "";
    FILE *f = fopen("/tmp/activity_beside", "r");
    if (f) { if (!fgets(line, sizeof(line), f)) line[0] = '\0'; fclose(f); }
    check(strcmp(line, "A\n") == 0, "/tmp/activity_beside names it");
    go("-1");
    run_out();
    check(access("/tmp/activity_beside", F_OK) != 0 && access("/data/harmony/activity_beside", F_OK) != 0, "and goes with it");
}

/* ---- 8. random requests ---- */
static const struct { const char *dev, *on, *off; int toggle; } s_power[] = {
    {"tv", "PowerOn", "PowerOff", 0}, {"amp", "PowerToggle", "", 1}, {"lamp", "PowerToggle", "", 1},
    {"proj", "PowerOn", "PowerOff", 0}, {"old", "Wake", "Ok", 0}, {"cast", "PowerOn", "PowerOff", 0}, {"dong", "PowerToggle", "", 1}};
static const struct { const char *act; int uses; } s_use[] = { /* bits: s_power */
    {"A", 3}, {"C", 6}, {"P", 24}, {"K", 96}, {"Q", 1}, {"-1", 0}, {"", 0}};
static int uses(const char *act_id) {
    for (int i = 0; i < N(s_use); i++) if (strcmp(s_use[i].act, act_id) == 0) return s_use[i].uses;
    return -1;
}
static void t_random_beside(void) {
    printf("[-] 8. random requests\n");
    int bad = 0, two = 0;
    for (unsigned seed = 1; seed <= 3000 && bad < 5; seed++) {
        srand(seed);
        both("-1", "");
        char log[512] = "";
        int on = 0;
        for (int k = 0; k < 7; k++) {
            const char *want = s_use[rand() % 6].act;
            const int how = rand() % 4;
            size_t l = strlen(log);
            snprintf(log + l, sizeof(log) - l, " %s", want);
            if (rand() % 12 == 0) orch_power_off_all(); else go(want);
            if (how == 0) run_out();
            else run_ms(rand() % (how == 1 ? 300 : 5000));
        }
        run_out();
        run_ms(10);
        for (int i = 0; i < s_nrec; i++) {
            for (int d = 0; d < N(s_power); d++) {
                char t[64];
                snprintf(t, sizeof(t), "send %s/%s", s_power[d].dev, s_power[d].on);
                if (strcmp(s_rec[i].text, t) == 0) on = s_power[d].toggle ? on ^ (1 << d) : on | (1 << d);
                snprintf(t, sizeof(t), "send %s/%s", s_power[d].dev, s_power[d].off);
                if (s_power[d].off[0] && strcmp(s_rec[i].text, t) == 0) on &= ~(1 << d);
            }
        }
        orch_status_t st;
        orch_get_status(&st);
        const int want = uses(st.activity) | uses(st.beside);
        two += st.beside[0] != 0;
        if (on != want || (uses(st.activity) & uses(st.beside))) {
            printf("  seed %u:%s: in %s beside '%s', on %02x, should be %02x\n", seed, log, st.activity, st.beside, on, want);
            bad++;
        }
    }
    printf("  %d of 3000 ended with two activities\n", two);
    check(bad == 0 && two > 300, "exactly the devices of the running activities are on");
}

int main(void) {
    sandbox_make();
    s_acts = cJSON_Parse("{\"activities\":[{\"id\":\"A\"},{\"id\":\"B\"},{\"id\":\"C\"},{\"id\":\"X\"},{\"id\":\"P\"},{\"id\":\"K\"},{\"id\":\"Q\"}]}");
    t_start_beside();
    t_select();
    t_off();
    t_shares();
    t_during();
    t_edges();
    t_says();
    t_random_beside();
    orch_cancel();
    check(sandbox_remove(), "every file the orchestrator wrote was in the test's own folder, under a known name");
    cJSON_Delete(s_acts);
    if (g_fails) {
        printf("[!] %d check(s) failed\n", g_fails);
        return 1;
    }
    printf("[+] Activities side by side: all checks passed\n");
    return 0;
}
