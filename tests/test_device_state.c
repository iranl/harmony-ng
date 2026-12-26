/*
 * The device state's rules (payload/source/device_state.c, docs/API.md section 13) on a fake
 * clock: the table built from the device list, the bt_link and probe sources, the device_state
 * event and the save checks. device_state.c is built into this file; the config store, the event
 * bus and the send path's Hub-address check are stubs. No thread runs.
 *
 * Checks, each a rule of section 13:
 *   13.1  only devices with a source other than assumed are listed, the first device of an id
 *         only (a later one with that id is skipped, also when the first has no source); a source the device cannot
 *         have, a probe without a target and every probe past the 32nd run as assumed, logged
 *         once; a changed source drops the state; a device that leaves the list is sent once
 *         in the removed form
 *   13.2  link up is on; a host close is off only after 10 s down (a quick reopen stays on); an
 *         attempt that times out is off at once; a close by the Hub, no attempt or no
 *         hub_btstack is unknown and not available; another failure changes nothing
 *   13.3  one success is on, two failures in a row are off, available after any probe; a result
 *         for a target changed meanwhile is dropped; a changed target drops the state; a name
 *         that points at the Hub is not probed; a failed lookup keeps the last address
 *   13.5  entries whole (display fields only for ha and plugin), since null before the clock is
 *         set, age from the last value, at most one event per device per second (merged)
 *   save  400 reasons name the field; a 33rd probe and a 33rd device with any source are refused,
 *         counted as the loader counts (first device of an id only)
 *   13.3  a round whose poll() fails gives no failure; 13.5 a removed form that could not be made
 *         for lack of memory goes out with the next event; any number of fallbacks logged once
 *   13.4  reports: session and seq up to 2^53 - 1 kept whole and printed back exactly in the 409s,
 *         2^53 and non-integers refused; the two 409s, a higher session restarts the seq count;
 *         429 at the second report within a second, a 409 takes no place of that limit; rules 1
 *         (a device left out or rejected goes to unknown), 2 (available false stores unknown),
 *         3 (90 s of silence: unknown, session forgotten), states []; input moves since, a
 *         display field only sends an event; each entry rejection and whole-report 400; the 403
 *         of a sender that is not the bridge (a test hook: no bridge on main yet); a reported
 *         input follows the device's list (a respelling keeps since), also for a read before the tick;
 *         a read and a report while the tick rebuilds after a save see the saved list
 *
 * Build: see tests/suite.d/18-device-state.sh
 */
#define TEST_DEVICE_STATE 1
#include "../payload/source/device_state.c"
#include <math.h>
#include <sys/stat.h>

int g_log_level = LOG_LVL_DEFAULT;

/* ---- stubs of the rest of the Hub ---- */
static cJSON *s_root;
/* test_report_reload_race(): at the next acquire, play a save and a tick of the main loop before
 * the caller gets its (now older) snapshot */
static cJSON *s_race_next, *s_race_old;
static int s_race_armed;
/* test_reader_during_rebuild(): at the next acquire (a rebuild of the tick has begun), a read and
 * a report on another thread come in before that rebuild is done */
static int s_reader_armed;
static void reader_during_rebuild(void);
const cJSON *config_store_devices_acquire(cfg_snap_t **snap) {
    (void)snap;
    if (s_reader_armed) {
        s_reader_armed = 0;
        reader_during_rebuild();
    }
    if (s_race_armed) {
        s_race_armed = 0;
        s_race_old = s_root;
        s_root = s_race_next;          /* a save publishes a newer list... */
        device_state_config_changed(); /* ...and tells the table */
        device_state_tick();           /* the main loop rebuilds from it */
        return s_race_old;             /* the caller still holds the list it read before */
    }
    return s_root;
}
void config_store_release(cfg_snap_t **snap) { (void)snap; }
void config_store_set_devices_listener(void (*fn)(void)) { (void)fn; }
static int s_events;
void hub_events_emit(hub_event_type_t type, cJSON *payload) {
    (void)type;
    s_events++;
    cJSON_Delete(payload);
}
int net_ipv4_on_hub(uint32_t addr_be, int port) {
    (void)port;
    uint32_t a = ntohl(addr_be);
    return (a >> 24) == 127 || a == 0;
}
/* the sanitizer asks which types belong to a plugin: none here */
int plugin_mgr_device_plugin_id(const cJSON *dev, char *out, size_t out_len) {
    (void)dev;
    if (out && out_len) out[0] = '\0';
    return 0;
}
int plugin_mgr_is_safe_id(const char *id) { return id && id[0]; }

static int s_fail;
#define CHECK(cond, ...) do { if (!(cond)) { printf("[-] FAIL: " __VA_ARGS__); printf("\n"); s_fail = 1; } \
                              else { printf("  ok  " __VA_ARGS__); printf("\n"); } } while (0)

#define WALL 1764770000L /* a set Hub clock */

static void load(const char *json, long long now) {
    cJSON_Delete(s_root);
    s_root = cJSON_Parse(json);
    if (!s_root) {
        printf("bad test JSON: %s\n", json);
        exit(2);
    }
    pthread_mutex_lock(&g_lock);
    ds_reload_locked(s_root, now);
    pthread_mutex_unlock(&g_lock);
}

static ds_entry_t *ent(const char *id) { return find_entry(id); }

/* The next event's payload as text ("" when none is due), and the entry of id in it */
static char s_ev[8192];
static const char *take(long long now, time_t wall) {
    cJSON *p = ds_take_event_locked(now, (long long)wall * 1000);
    s_ev[0] = '\0';
    if (p) {
        char *t = cJSON_PrintUnformatted(p);
        snprintf(s_ev, sizeof(s_ev), "%s", t ? t : "");
        free(t);
        cJSON_Delete(p);
    }
    return s_ev;
}

static cJSON *one(const char *id, long long now, time_t wall) {
    cJSON *arr = ds_entries_locked(id, now, (long long)wall * 1000);
    cJSON *o = cJSON_DetachItemFromArray(arr, 0);
    cJSON_Delete(arr);
    return o;
}

static int has_log(const char *needle) { return strstr(g_logbuf, needle) != NULL; }
static void clear_log(void) {
    g_loglen = 0;
    g_logbuf[0] = '\0';
}

/* hub_btstack's status file with one host */
static cJSON *bt_file(const char *addr, int connected, const char *end, long long link_ms) {
    char buf[512];
    snprintf(buf, sizeof(buf), "{\"pid\": 1, \"hosts\": [{\"addr\": \"%s\", \"connected\": %s, \"link_end\": %s%s%s, "
             "\"link_ms\": %lld}]}", addr, connected ? "true" : "false", end ? "\"" : "", end ? end : "null",
             end ? "\"" : "", link_ms);
    return cJSON_Parse(buf);
}

/* 1: bt() feeds the host as a link event of hub_btstack (bt_ack.c, roadmap 3.3), not the file */
static int g_bt_via_events;

static void bt(const char *addr, int connected, const char *end, long long link_ms, int alive, long long now) {
    if (g_bt_via_events) {
        bt_ack_link_t l;
        memset(&l, 0, sizeof(l));
        snprintf(l.addr, sizeof(l.addr), "%s", addr);
        l.connected = connected;
        l.end = !end ? BT_ACK_END_NONE : strcmp(end, "host") == 0 ? BT_ACK_END_HOST : strcmp(end, "hub") == 0 ? BT_ACK_END_HUB :
                strcmp(end, "timeout") == 0 ? BT_ACK_END_TIMEOUT : BT_ACK_END_FAILED;
        l.ms = link_ms;
        ds_bt_events_locked(&l, 1, alive, now);
        return;
    }
    cJSON *b = bt_file(addr, connected, end, link_ms);
    ds_bt_locked(b, alive, now);
    cJSON_Delete(b);
}

static void test_table(void) {
    printf("[-] 13.1 the table\n");
    clear_log();
    load("{\"devices\": ["
         "{\"id\": \"1\", \"type\": \"Television\"},"
         "{\"id\": \"2\", \"type\": \"BT\", \"bdaddr\": \"00:1A:2B:3C:4D:5E\", \"stateSource\": \"bt_link\"},"
         "{\"id\": \"3\", \"type\": \"IR\", \"stateSource\": \"probe\", \"stateProbe\": {\"host\": \"192.0.2.10\", \"port\": 8009}},"
         "{\"id\": \"4\", \"type\": \"HTTP\", \"netHost\": \"tv.lan\", \"netPort\": 8080, \"stateSource\": \"probe\"},"
         "{\"id\": \"5\", \"type\": \"IR\", \"stateSource\": \"ha\"},"
         "{\"id\": \"6\", \"type\": \"IR\", \"stateSource\": \"bt_link\"},"
         "{\"id\": \"7\", \"type\": \"IR\", \"stateSource\": \"plugin\"},"
         "{\"id\": \"8\", \"type\": \"IR\", \"stateSource\": \"probe\"},"
         "{\"id\": \"9\", \"type\": \"IR\", \"plugin\": \"roku\", \"stateSource\": \"plugin\"},"
         "{\"id\": \"10\", \"type\": \"Combined\", \"transports\": [\"ir\", \"tcp\", \"http\"],"
         "  \"tcp\": {\"netHost\": \"192.0.2.20\", \"netPort\": 23}, \"http\": {\"netHost\": \"192.0.2.20\", \"netPort\": 80},"
         "  \"stateSource\": \"probe\"},"
         "{\"id\": \"11\", \"type\": \"IR\", \"stateSource\": \"nonsense\"}"
         "]}", 1000);
    CHECK(g_n == 6, "six devices have a usable source (%d)", g_n);
    CHECK(!ent("1") && !ent("6") && !ent("7") && !ent("8") && !ent("11"), "no source, or one the device cannot have: not listed");
    CHECK(ent("2") && ent("2")->source == STATE_SRC_BT_LINK && strcmp(ent("2")->bdaddr, "00:1A:2B:3C:4D:5E") == 0, "bt_link with its bdaddr");
    CHECK(ent("4") && ent("4")->probe.port == 8080 && strcmp(ent("4")->probe.host, "tv.lan") == 0 && !ent("4")->probe.http,
          "an HTTP device without stateProbe probes netHost:netPort with TCP");
    CHECK(ent("10") && ent("10")->probe.port == 23 && strcmp(ent("10")->probe.host, "192.0.2.20") == 0,
          "a combined device probes its first http or tcp transport (tcp here)");
    CHECK(has_log("device 6 runs as assumed: stateSource: bt_link needs the device's bdaddr") &&
          has_log("device 7 runs as assumed: stateSource: plugin needs the device's plugin") &&
          has_log("device 8 runs as assumed: stateProbe: a probe needs a target") &&
          has_log("device 11 runs as assumed: stateSource: not bt_link"), "each fallback is logged with its reason");
    CHECK(ent("2")->power == DS_P_UNKNOWN && !ent("2")->available, "a new entry is unknown and not available");
    clear_log();
    char *again = cJSON_PrintUnformatted(s_root);
    load(again, 1200); /* the same list again */
    free(again);
    CHECK(g_loglen == 0, "the same fallbacks are not logged again at the next rebuild");

    printf("[-] 13.1 the first device of an id\n");
    load("{\"devices\": ["
         "{\"id\": \"20\", \"type\": \"IR\"},"
         "{\"id\": \"20\", \"type\": \"IR\", \"stateSource\": \"probe\", \"stateProbe\": {\"host\": \"192.0.2.30\", \"port\": 80}},"
         "{\"id\": \"21\", \"type\": \"IR\", \"stateSource\": \"probe\", \"stateProbe\": {\"host\": \"192.0.2.31\", \"port\": 80}},"
         "{\"id\": \"21\", \"type\": \"IR\", \"stateSource\": \"probe\", \"stateProbe\": {\"host\": \"192.0.2.32\", \"port\": 81}}"
         "]}", 1500);
    CHECK(g_n == 1 && !ent("20"), "a later device with the id of a device without a source gets no entry (%d)", g_n);
    CHECK(ent("21") && ent("21")->probe.port == 80, "a later device with the id of a listed one is skipped");

    printf("[-] 13.1 at most 32 probes\n");
    char big[16384];
    size_t len = (size_t)snprintf(big, sizeof(big), "{\"devices\": [");
    for (int i = 1; i <= 33; i++) {
        len += (size_t)snprintf(big + len, sizeof(big) - len, "%s{\"id\": \"p%d\", \"stateSource\": \"probe\", "
                                "\"stateProbe\": {\"host\": \"192.0.2.%d\", \"port\": 80}}", i > 1 ? "," : "", i, i);
    }
    snprintf(big + len, sizeof(big) - len, "]}");
    clear_log();
    load(big, 2000);
    CHECK(g_n == 32 && ent("p32") && !ent("p33"), "the 33rd probe device (in file order) runs as assumed");
    CHECK(has_log("device p33 runs as assumed: at most 32 devices can have a probe"), "and is logged");

    printf("[-] 13.1 many fallbacks are logged once each\n");
    len = (size_t)snprintf(big, sizeof(big), "{\"devices\": [");
    for (int i = 1; i <= 60; i++) /* bt_link without a bdaddr: each runs as assumed, logged */
        len += (size_t)snprintf(big + len, sizeof(big) - len, "%s{\"id\": \"f%d\", \"stateSource\": \"bt_link\"}",
                                i > 1 ? "," : "", i);
    snprintf(big + len, sizeof(big) - len, "]}");
    load(big, 2500);
    CHECK(g_n_fallback == 60, "all 60 fallbacks are kept (%d)", g_n_fallback);
    clear_log();
    load(big, 2600);
    CHECK(g_loglen == 0, "past the 48th too, the same fallbacks are not logged again (%s)", g_logbuf);
    load("{\"devices\": []}", 2700);
    CHECK(g_n_fallback == 0, "and forgotten once they left the list");
}

static void test_constants(void) {
    printf("[-] the times of section 13\n");
    CHECK(DS_PROBE_INTERVAL_MS == 10000 && DS_PROBE_TIMEOUT_MS == 2000 && DS_RESOLVE_MS == 300000 &&
          DS_BT_HOLD_MS == 10000 && DS_EVENT_GAP_MS == 1000 && DEVICE_STATE_MAX_PROBES == 32,
          "a round every 10 s, 2 s per probe, lookups every 5 min, 10 s hold, one event a second, 32 probes");
}

static void test_source_change_and_removed(void) {
    printf("[-] 13.1 / 13.5 a changed source drops the state; removed form\n");
    load("{\"devices\": [{\"id\": \"3\", \"stateSource\": \"probe\", \"stateProbe\": {\"host\": \"192.0.2.10\", \"port\": 8009}},"
         "{\"id\": \"4\", \"stateSource\": \"probe\", \"stateProbe\": {\"host\": \"192.0.2.11\", \"port\": 80}},"
         "{\"id\": \"5\", \"stateSource\": \"ha\"}]}", 10000);
    take(10000, WALL);
    ds_probe_result_locked(ent("3")->gen, 1, 11000);
    ds_probe_result_locked(ent("4")->gen, 1, 11000);
    CHECK(ent("3")->power == DS_P_ON, "probe 3 is on");
    unsigned gen4 = ent("4")->gen;
    load("{\"devices\": [{\"id\": \"3\", \"stateSource\": \"probe\", \"stateProbe\": {\"host\": \"192.0.2.10\", \"port\": 8009}},"
         "{\"id\": \"4\", \"stateSource\": \"probe\", \"stateProbe\": {\"host\": \"192.0.2.99\", \"port\": 80}},"
         "{\"id\": \"5\", \"stateSource\": \"probe\", \"stateProbe\": {\"host\": \"192.0.2.12\", \"port\": 80}}]}", 12000);
    CHECK(ent("3")->power == DS_P_ON, "the same source and target keeps the state");
    CHECK(ent("4")->power == DS_P_UNKNOWN && ent("4")->gen != gen4, "a changed probe target drops the state");
    CHECK(ent("5")->source == STATE_SRC_PROBE && ent("5")->power == DS_P_UNKNOWN, "a changed source drops the state");
    ds_probe_result_locked(gen4, 1, 12500);
    CHECK(ent("4")->power == DS_P_UNKNOWN, "a result for the old target is dropped");
    take(13000, WALL);
    load("{\"devices\": [{\"id\": \"3\", \"stateSource\": \"assumed\"}]}", 14000);
    const char *ev = take(14000, WALL);
    CHECK(strstr(ev, "{\"device\":\"3\",\"removed\":true}") && strstr(ev, "{\"device\":\"4\",\"removed\":true}") &&
          strstr(ev, "{\"device\":\"5\",\"removed\":true}"), "back to assumed or deleted: the removed form, once (%s)", ev);
    CHECK(take(16000, WALL)[0] == '\0', "and not again");
    load("{\"devices\": [{\"id\": \"5\", \"stateSource\": \"ha\"}]}", 17000);
    load("{\"devices\": []}", 17100);
    load("{\"devices\": [{\"id\": \"5\", \"stateSource\": \"ha\"}]}", 17200);
    ev = take(17300, WALL);
    CHECK(!strstr(ev, "removed") && strstr(ev, "\"device\":\"5\""), "removed then back before the event: only its entry (%s)", ev);
    /* a source change within a second of the device's last event waits like any change (13.5) */
    load("{\"devices\": [{\"id\": \"5\", \"stateSource\": \"probe\", \"stateProbe\": {\"host\": \"192.0.2.5\", \"port\": 80}}]}", 17500);
    CHECK(take(17600, WALL)[0] == '\0', "a source change 0.3 s after the last event: no event yet");
    ev = take(18300, WALL);
    CHECK(strstr(ev, "\"source\":\"probe\"") != NULL, "it goes out a second after the last one (%s)", ev);
}

/* cJSON allocations that fail after s_allow more */
static int s_allow = -1;
static void *fail_malloc(size_t n) {
    if (s_allow == 0) return NULL;
    if (s_allow > 0) s_allow--;
    return malloc(n);
}

static void test_removed_out_of_memory(void) {
    printf("[-] 13.5 removed forms not sent for lack of memory are sent with the next event\n");
    int lost = 0, tries = 0;
    for (int k = 1; k <= 12; k++) {
        load("{\"devices\": [{\"id\": \"r1\", \"stateSource\": \"ha\"}, {\"id\": \"r2\", \"stateSource\": \"ha\"},"
             "{\"id\": \"r3\", \"stateSource\": \"ha\"}]}", 50000);
        take(50000, WALL);
        load("{\"devices\": []}", 51000);
        cJSON_Hooks h = {fail_malloc, free};
        cJSON_InitHooks(&h);
        s_allow = k;
        cJSON *p = ds_take_event_locked(51000, (long long)WALL * 1000);
        s_allow = -1;
        cJSON_InitHooks(NULL);
        char first[8192] = "";
        char *pt = p ? cJSON_PrintUnformatted(p) : NULL;
        snprintf(first, sizeof(first), "%s", pt ? pt : "");
        free(pt);
        cJSON_Delete(p);
        const char *second = take(52000, WALL);
        for (int i = 1; i <= 3; i++) {
            char needle[48];
            snprintf(needle, sizeof(needle), "{\"device\":\"r%d\",\"removed\":true}", i);
            if (!strstr(first, needle) && !strstr(second, needle)) lost++;
        }
        tries++;
        take(53000, WALL); /* nothing left */
    }
    CHECK(lost == 0, "no removed form lost when an allocation fails at any of %d points (%d lost)", tries, lost);
}

static int fail_poll(struct pollfd *fds, nfds_t n, int timeout) {
    (void)fds; (void)n; (void)timeout;
    errno = ENOMEM;
    return -1;
}

static void test_poll_error(void) {
    printf("[-] 13.3 a failed poll() is no failure of the device\n");
    int ls = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in sin;
    memset(&sin, 0, sizeof(sin));
    sin.sin_family = AF_INET;
    sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t sl = sizeof(sin);
    if (ls < 0 || bind(ls, (struct sockaddr *)&sin, sizeof(sin)) != 0 || listen(ls, 4) != 0 ||
        getsockname(ls, (struct sockaddr *)&sin, &sl) != 0) {
        CHECK(0, "a listening socket on the loopback");
        return;
    }
    char js[256];
    snprintf(js, sizeof(js), "{\"devices\": [{\"id\": \"q1\", \"stateSource\": \"probe\","
             " \"stateProbe\": {\"host\": \"192.0.2.77\", \"port\": %d}}]}", ntohs(sin.sin_port));
    load(js, 60000);
    ds_entry_t *e = ent("q1");
    e->addr = htonl(INADDR_LOOPBACK); /* the test's own listener; the stub calls 127/8 the Hub */
    e->addr_ok = 1;
    s_poll_hook = fail_poll;
    probe_round();
    probe_round();
    s_poll_hook = NULL;
    CHECK(e->power == DS_P_UNKNOWN && !e->available, "two rounds whose poll() failed: unknown, not off (power %d)", e->power);
    close(ls);
}

static void test_bt_link(void) {
    printf("[-] 13.2 bt_link (%s)\n", g_bt_via_events ? "from hub_btstack's link events" : "from its status file");
    const char *A = "00:1A:2B:3C:4D:5E";
    load("{\"devices\": []}", 99000); /* a fresh entry (this runs twice) */
    load("{\"devices\": [{\"id\": \"2\", \"type\": \"BT\", \"bdaddr\": \"00:1a:2b:3c:4d:5e\", \"stateSource\": \"bt_link\"}]}", 100000);
    bt(A, 0, NULL, 0, 1, 100000);
    CHECK(ent("2")->power == DS_P_UNKNOWN && !ent("2")->available && ent("2")->value_ms == 0, "no attempt since the start: unknown, not available");
    bt(A, 1, NULL, 100500, 1, 101000);
    CHECK(ent("2")->power == DS_P_ON && ent("2")->available && ent("2")->value_ms == 100500, "link up: on (address case ignored), age from the link event");
    bt(A, 0, "host", 102000, 1, 102100);
    CHECK(ent("2")->power == DS_P_ON, "closed by the host: still on right after");
    pthread_mutex_lock(&g_lock);
    ds_tick_locked(111900);
    pthread_mutex_unlock(&g_lock);
    CHECK(ent("2")->power == DS_P_ON, "still on 9.9 s later");
    bt(A, 1, NULL, 105000, 1, 105100);
    pthread_mutex_lock(&g_lock);
    ds_tick_locked(113000);
    pthread_mutex_unlock(&g_lock);
    CHECK(ent("2")->power == DS_P_ON, "opened again within 10 s: stays on");
    bt(A, 0, "host", 120000, 1, 120000);
    pthread_mutex_lock(&g_lock);
    ds_tick_locked(130000);
    pthread_mutex_unlock(&g_lock);
    CHECK(ent("2")->power == DS_P_OFF && ent("2")->available, "down 10 s after the host closed it: off, available");
    bt(A, 1, NULL, 131000, 1, 131000);
    bt(A, 0, "host", 140000, 1, 155000);
    CHECK(ent("2")->power == DS_P_OFF, "a host close read late (over 10 s ago): off at once");
    bt(A, 1, NULL, 160000, 1, 160000);
    bt(A, 0, "timeout", 161000, 1, 161000);
    CHECK(ent("2")->power == DS_P_OFF && ent("2")->available, "the Hub's attempt timed out: off at once");
    CHECK(device_state_link(A) == 0, "its link is down (the link_up of a condition, 4.6c)");
    bt(A, 1, NULL, 162000, 1, 162000);
    bt(A, 0, "hub", 163000, 1, 163000);
    CHECK(ent("2")->power == DS_P_UNKNOWN && !ent("2")->available, "closed by the Hub itself: unknown, not available");
    CHECK(device_state_link(A) == 0, "but the link is known to be down");
    bt(A, 1, NULL, 164000, 1, 164000);
    bt(A, 0, "host", 165000, 1, 165000);
    bt(A, 0, "failed", 166000, 1, 166000);
    CHECK(ent("2")->power == DS_P_ON, "a refused attempt says nothing about power");
    pthread_mutex_lock(&g_lock);
    ds_tick_locked(175000);
    pthread_mutex_unlock(&g_lock);
    CHECK(ent("2")->power == DS_P_OFF, "and the host close before it still ends in off after 10 s");
    bt(A, 1, NULL, 175500, 1, 175500);
    CHECK(device_state_link(A) == 1 && device_state_link("00:1a:2b:3c:4d:5e") == 1 && device_state_link("00:11:22:33:44:55") == 0,
          "up, in any spelling of the address, for a host of no state source too");
    bt(A, 1, NULL, 176000, 0, 176000);
    CHECK(device_state_link(A) == -1, "hub_btstack not running: the link is unknown");
    CHECK(ent("2")->power == DS_P_UNKNOWN && !ent("2")->available, "hub_btstack not running: unknown");
    bt("00:11:22:33:44:55", 1, NULL, 177000, 1, 177000);
    CHECK(ent("2")->power == DS_P_UNKNOWN, "a host hub_btstack does not know: unknown");
    /* a host close without a time (link_ms 0): the hold starts at the first feed and a later feed
     * of the same close keeps it, so it still ends 10 s after that first feed (third review) */
    bt(A, 1, NULL, 190000, 1, 190000);
    bt(A, 0, "host", 0, 1, 191000);
    bt(A, 0, "host", 0, 1, 196000);
    pthread_mutex_lock(&g_lock);
    ds_tick_locked(200900);
    pthread_mutex_unlock(&g_lock);
    CHECK(ent("2")->power == DS_P_ON, "a host close without a time: still on 9.9 s after the first feed saw it");
    pthread_mutex_lock(&g_lock);
    ds_tick_locked(201000);
    pthread_mutex_unlock(&g_lock);
    CHECK(ent("2")->power == DS_P_OFF, "and off 10 s after the first feed, though a feed 5 s later saw it again");
    if (g_bt_via_events) {
        /* the events come only on a change: a rebuild gives a new entry the links last reported,
         * and the status file does not overwrite them (Fable review, finding 1 and 9) */
        bt(A, 1, NULL, 202000, 1, 202000);
        load("{\"devices\": [{\"id\": \"2\", \"type\": \"BT\", \"bdaddr\": \"00:1a:2b:3c:4d:5e\", \"stateSource\": \"bt_link\"},"
             " {\"id\": \"4\", \"type\": \"BT\", \"bdaddr\": \"00:1A:2B:3C:4D:5E\", \"stateSource\": \"bt_link\"}]}", 203000);
        CHECK(ent("4") && ent("4")->power == DS_P_ON && ent("4")->available,
              "a device saved for a host whose link is up: on at once, with no new link event");
        device_state_feed_bt_status(NULL);
        CHECK(ent("2")->power == DS_P_ON, "the status file (here none: not running) is not fed while the events drive");
        bt(A, 1, NULL, 204000, 0, 204000); /* hub_btstack gone: the events stop driving */
        CHECK(ent("2")->power == DS_P_UNKNOWN, "hub_btstack gone: unknown");
        load("{\"devices\": [{\"id\": \"5\", \"type\": \"BT\", \"bdaddr\": \"00:1a:2b:3c:4d:5e\", \"stateSource\": \"bt_link\"}]}", 205000);
        CHECK(ent("5")->power == DS_P_UNKNOWN, "and a rebuild after that applies no old links");
    }
}

static void test_probe(void) {
    printf("[-] 13.3 probe results and lookups\n");
    load("{\"devices\": [{\"id\": \"3\", \"stateSource\": \"probe\", \"stateProbe\": {\"url\": \"http://tv.lan:8080/status\"}}]}", 200000);
    ds_entry_t *e = ent("3");
    CHECK(e && e->probe.http && e->probe.port == 8080 && strcmp(e->probe.path, "/status") == 0, "an url: HTTP, its port and path");
    unsigned g = e->gen;
    ds_resolve_result_locked(g, -1, 0, 200000, 500000);
    CHECK(!e->addr_ok && e->power == DS_P_UNKNOWN && !e->available, "a name that does not resolve: unknown");
    ds_resolve_result_locked(g, 0, htonl(0xC000020A), 200100, 500100);
    CHECK(e->addr_ok, "resolved");
    ds_probe_result_locked(g, 0, 201000);
    CHECK(e->power == DS_P_UNKNOWN && e->available, "one failure from unknown: available, power still unknown");
    ds_probe_result_locked(g, 0, 211000);
    CHECK(e->power == DS_P_OFF && e->available, "two failures in a row: off");
    ds_probe_result_locked(g, 1, 221000);
    CHECK(e->power == DS_P_ON, "one success: on");
    ds_probe_result_locked(g, 0, 231000);
    CHECK(e->power == DS_P_ON, "one failure after on: still on");
    ds_probe_result_locked(g, 1, 241000);
    ds_probe_result_locked(g, 0, 251000);
    ds_probe_result_locked(g, 1, 261000);
    ds_probe_result_locked(g, 0, 271000);
    CHECK(e->power == DS_P_ON, "failures not in a row never give off");
    /* what the machine compares with its last power command: a round counts from its start */
    device_view_t v;
    CHECK((device_state_view("3", &v), v.power) == 1 && v.read_ms == 261000 && v.known_source && !v.link,
          "on since the last success, not the failure after it");
    g_round_ms = 279500;
    ds_probe_result_locked(g, 0, 281500);
    CHECK((device_state_view("3", &v), v.power) == 0 && v.read_ms == 271000,
          "off since the first of the two failed rounds");
    g_round_ms = 289500;
    ds_probe_result_locked(g, 0, 291500);
    CHECK((device_state_view("3", &v), v.power) == 0 && v.read_ms == 279500, "then since the round before the last one");
    g_round_ms = 299500;
    ds_probe_result_locked(g, 1, 301500);
    CHECK((device_state_view("3", &v), v.power) == 1 && v.read_ms == 299500, "on since the start of its round");
    g_round_ms = 0;
    CHECK((device_state_view("99", &v), v.power) == -1 && v.shown_power == -1 && !v.known_source && !v.available, "a device without a state source: not known");
    ds_resolve_result_locked(g, -1, 0, 280000, 580000);
    CHECK(e->addr_ok && e->addr == htonl(0xC000020A), "a failed lookup keeps the last address");
    clear_log();
    ds_resolve_result_locked(g, -2, 0, 290000, 590000);
    CHECK(!e->addr_ok && e->power == DS_P_UNKNOWN && !e->available && has_log("is the Hub itself"),
          "a name that now points at the Hub: not probed, unknown, logged");

    /* a probe the Hub could not start (no route, no socket) is no failure: two such rounds make
     * the device unknown, not off (review finding 1) */
    load("{\"devices\": [{\"id\": \"4\", \"stateSource\": \"probe\", \"stateProbe\": {\"host\": \"192.0.2.4\", \"port\": 80}}]}", 400000);
    e = ent("4");
    g = e->gen;
    ds_resolve_result_locked(g, 0, htonl(0xC0000204), 400000, 700000);
    ds_probe_result_locked(g, DS_RES_OK, 401000);
    ds_probe_result_locked(g, DS_RES_NONE, 411000);
    CHECK(e->power == DS_P_ON && e->available, "one round that could not start: the state is kept");
    ds_probe_result_locked(g, DS_RES_NONE, 421000);
    CHECK(e->power == DS_P_UNKNOWN && !e->available, "two in a row: unknown, not available (not off)");
    ds_probe_result_locked(g, DS_RES_FAIL, 431000);
    ds_probe_result_locked(g, DS_RES_NONE, 441000);
    ds_probe_result_locked(g, DS_RES_FAIL, 451000);
    CHECK(e->power == DS_P_OFF && e->available, "real failures still count across a round that could not start");
    CHECK(probe_start_failed_here(ENETUNREACH) && probe_start_failed_here(ENETDOWN) && probe_start_failed_here(EMFILE) &&
          !probe_start_failed_here(ECONNREFUSED) && !probe_start_failed_here(ETIMEDOUT),
          "no route or no socket is the Hub's side; a refusal is the device's answer");

    /* a name that never resolved is tried again after 30 s, not 5 min (review finding 14) */
    load("{\"devices\": [{\"id\": \"6\", \"stateSource\": \"probe\", \"stateProbe\": {\"host\": \"tv.lan\", \"port\": 80}}]}", 500000);
    e = ent("6");
    ds_resolve_result_locked(e->gen, -1, 0, 500000, 800000);
    CHECK(e->resolve_due_ms == 530000, "a failed first lookup is due again in 30 s (%lld)", e->resolve_due_ms);
    ds_resolve_result_locked(e->gen, 0, htonl(0xC0000206), 530000, 830000);
    ds_resolve_result_locked(e->gen, -1, 0, 830000, 1130000);
    CHECK(e->resolve_due_ms == 1130000 && e->addr_ok, "a failed lookup with an address kept waits the 5 min");
}

static int s_lookups_done;
static int slow_lookup(const char *host, int port, uint32_t *addr) {
    (void)host; (void)port;
    s_lookups_done++;
    poll(NULL, 0, 600); /* a resolver that takes 0.6 s */
    *addr = htonl(0xC0000209);
    return 0;
}

static void test_lookup_budget(void) {
    printf("[-] 13.3 lookups: about one resolver timeout per round\n");
    /* resolve_due() runs on the real clock: the entries are due now */
    load("{\"devices\": [{\"id\": \"1\", \"stateSource\": \"probe\", \"stateProbe\": {\"host\": \"a.lan\", \"port\": 80}},"
         "{\"id\": \"2\", \"stateSource\": \"probe\", \"stateProbe\": {\"host\": \"b.lan\", \"port\": 80}},"
         "{\"id\": \"3\", \"stateSource\": \"probe\", \"stateProbe\": {\"host\": \"c.lan\", \"port\": 80}}]}", 1);
    s_lookup_hook = slow_lookup;
    s_lookups_done = 0;
    resolve_due(300000);
    CHECK(s_lookups_done == 2 && ent("1")->addr_ok && ent("2")->addr_ok && !ent("3")->addr_ok,
          "no new lookup once a round's lookups took a second: 2 of 3 (%d)", s_lookups_done);
    resolve_due(300000);
    CHECK(s_lookups_done == 3 && ent("3")->addr_ok, "the third in the next round, the others not again (%d)", s_lookups_done);
    s_lookup_hook = NULL;
}

static void test_entries_and_events(void) {
    printf("[-] 13.5 entries and events\n");
    load("{\"devices\": [{\"id\": \"3\", \"stateSource\": \"probe\", \"stateProbe\": {\"host\": \"192.0.2.10\", \"port\": 8009}},"
         "{\"id\": \"5\", \"stateSource\": \"ha\"}, {\"id\": \"9\", \"plugin\": \"roku\", \"stateSource\": \"plugin\"}]}", 300000);
    const char *ev = take(300000, WALL);
    CHECK(strstr(ev, "\"device\":\"3\"") && strstr(ev, "\"device\":\"5\"") && strstr(ev, "\"device\":\"9\""),
          "new entries go out in the next event");
    cJSON *o = one("3", 300000, (time_t)1000);
    CHECK(cJSON_IsNull(cJSON_GetObjectItem(o, "since")) && cJSON_IsNull(cJSON_GetObjectItem(o, "age")) &&
          cJSON_IsNull(cJSON_GetObjectItem(o, "input")) && !cJSON_GetObjectItem(o, "volume") &&
          strcmp(cJSON_GetObjectItem(o, "power")->valuestring, "unknown") == 0 &&
          strcmp(cJSON_GetObjectItem(o, "source")->valuestring, "probe") == 0,
          "probe entry: since null before the clock is set, age null before a value, no display fields");
    cJSON_Delete(o);
    o = one("5", 300000, WALL);
    CHECK(cJSON_IsNull(cJSON_GetObjectItem(o, "volume")) && cJSON_IsNull(cJSON_GetObjectItem(o, "muted")) &&
          cJSON_IsNull(cJSON_GetObjectItem(o, "playing")) && cJSON_IsNull(cJSON_GetObjectItem(o, "app")) &&
          cJSON_IsNull(cJSON_GetObjectItem(o, "level")) && cJSON_IsNull(cJSON_GetObjectItem(o, "color_temp")) &&
          cJSON_IsNull(cJSON_GetObjectItem(o, "hue")) && cJSON_IsNull(cJSON_GetObjectItem(o, "mode")) &&
          cJSON_IsNull(cJSON_GetObjectItem(o, "fan_mode")) && cJSON_IsNull(cJSON_GetObjectItem(o, "temperature")) && cJSON_IsNull(cJSON_GetObjectItem(o, "title")) &&
          cJSON_IsNull(cJSON_GetObjectItem(o, "artist")) && cJSON_IsNull(cJSON_GetObjectItem(o, "album")) &&
          cJSON_IsNull(cJSON_GetObjectItem(o, "elapsed")) && cJSON_IsNull(cJSON_GetObjectItem(o, "duration")) &&
          cJSON_GetNumberValue(cJSON_GetObjectItem(o, "since")) == WALL,
          "ha entry: the display fields as null; since in Hub clock seconds");
    cJSON_Delete(o);
    unsigned g = ent("3")->gen;
    ds_probe_result_locked(g, 1, 300500);
    ev = take(300500, WALL);
    CHECK(ev[0] == '\0', "a change within a second of the last event waits");
    ds_probe_result_locked(g, 0, 300600);
    ds_probe_result_locked(g, 0, 300700);
    ev = take(301000, WALL);
    CHECK(strstr(ev, "\"device\":\"3\"") && strstr(ev, "\"power\":\"off\"") && !strstr(ev, "\"device\":\"5\""),
          "changes in between are merged: one event with the latest, only that device (%s)", ev);
    CHECK(take(301100, WALL)[0] == '\0', "nothing more");
    ds_probe_result_locked(g, 0, 305000);
    CHECK(take(306100, WALL)[0] == '\0', "a probe that changes only age sends nothing");
    o = one("3", 310000, WALL);
    CHECK(cJSON_GetNumberValue(cJSON_GetObjectItem(o, "age")) == 5 &&
          cJSON_GetNumberValue(cJSON_GetObjectItem(o, "since")) == WALL - 9,
          "age counts from the last probe, since from the last change");
    cJSON_Delete(o);
    cJSON *arr = ds_entries_locked("nope", 310000, WALL * 1000LL);
    CHECK(cJSON_GetArraySize(arr) == 0, "a device without an entry: an empty list");
    cJSON_Delete(arr);
    /* the same since at every read of an unchanged entry, whatever part of a second each clock is in
     * (review finding 2); a clock step of more than a second moves it */
    long long since0 = 0;
    int same = 1;
    for (int k = 0; k < 12; k++) {
        long long mono = 310000 + k * 250 + (k % 3) * 37;
        cJSON *a2 = ds_entries_locked("3", mono, WALL * 1000LL + 123 + (mono - 310000));
        long long sv = (long long)cJSON_GetNumberValue(cJSON_GetObjectItem(cJSON_GetArrayItem(a2, 0), "since"));
        if (!since0) since0 = sv;
        same &= sv == since0;
        cJSON_Delete(a2);
    }
    CHECK(same, "since is the same at 12 reads of an unchanged entry (%lld)", since0);
    cJSON *a3 = ds_entries_locked("3", 313000, (WALL + 3600) * 1000LL);
    CHECK((long long)cJSON_GetNumberValue(cJSON_GetObjectItem(cJSON_GetArrayItem(a3, 0), "since")) > since0 + 3000,
          "a clock step moves it");
    cJSON_Delete(a3);
}

static void test_save_checks(void) {
    printf("[-] save checks\n");
    char err[160];
    cJSON *devs = cJSON_Parse("[{\"id\": \"1\", \"type\": \"IR\", \"stateSource\": \"bt_link\"}]");
    CHECK(device_state_check_save(cJSON_GetArrayItem(devs, 0), devs, err, sizeof(err)) == -1 &&
          strncmp(err, "stateSource:", 12) == 0, "bt_link without bdaddr: refused, naming stateSource (%s)", err);
    cJSON_Delete(devs);
    devs = cJSON_Parse("[{\"id\": \"1\", \"type\": \"IR\", \"stateSource\": \"probe\", \"stateProbe\": {\"url\": \"https://tv/\"}}]");
    CHECK(device_state_check_save(cJSON_GetArrayItem(devs, 0), devs, err, sizeof(err)) == -1 &&
          strncmp(err, "stateProbe:", 11) == 0, "an https url: refused, naming stateProbe (%s)", err);
    cJSON_Delete(devs);
    /* a stateProbe that cannot be used is refused whatever the source, not dropped quietly */
    devs = cJSON_Parse("[{\"id\": \"1\", \"type\": \"IR\", \"stateSource\": \"ha\", \"stateProbe\": {\"url\": \"https://tv/\"}},"
                       " {\"id\": \"2\", \"type\": \"IR\", \"stateProbe\": {\"host\": \"tv\", \"port\": 0}}]");
    CHECK(device_state_check_save(cJSON_GetArrayItem(devs, 0), devs, err, sizeof(err)) == -1 &&
          strncmp(err, "stateProbe:", 11) == 0, "ha with a stateProbe that cannot be used: refused (%s)", err);
    CHECK(device_state_check_save(cJSON_GetArrayItem(devs, 1), devs, err, sizeof(err)) == -1 &&
          strncmp(err, "stateProbe:", 11) == 0, "a stateProbe alone that cannot be used: refused (%s)", err);
    cJSON_Delete(devs);
    static const char *const bad[] = {
        "{\"host\": \"localhost\", \"port\": 80}", "{\"host\": \"127.0.0.5\", \"port\": 80}",
        "{\"host\": \"tv\", \"port\": 0}", "{\"host\": \"tv\", \"port\": 65536}", "{\"url\": \"http://tv/a b\"}",
        "{\"url\": \"http://user@tv/\"}", "{\"url\": \"http://tv:99999/\"}", "{\"url\": \"http://[::1]/\"}",
        "{\"host\": \"-tv\", \"port\": 80}", "\"tv\"",
        /* a ':' in host: an IPv6 address (the probe resolves IPv4 only) or a port in the host */
        "{\"host\": \"fe80::1\", \"port\": 80}", "{\"host\": \"tv:8080\", \"port\": 80}", NULL
    };
    for (int i = 0; bad[i]; i++) {
        char js[256];
        snprintf(js, sizeof(js), "[{\"id\": \"1\", \"stateSource\": \"probe\", \"stateProbe\": %s}]", bad[i]);
        devs = cJSON_Parse(js);
        int rc = device_state_check_save(cJSON_GetArrayItem(devs, 0), devs, err, sizeof(err));
        CHECK(rc == -1 && strncmp(err, "stateProbe:", 11) == 0, "stateProbe %s refused (%s)", bad[i], err);
        cJSON_Delete(devs);
    }
    char big[16384];
    size_t len = (size_t)snprintf(big, sizeof(big), "[");
    for (int i = 1; i <= 33; i++) {
        len += (size_t)snprintf(big + len, sizeof(big) - len, "%s{\"id\": \"%d\", \"stateSource\": \"probe\", "
                                "\"stateProbe\": {\"host\": \"192.0.2.%d\", \"port\": 80}}", i > 1 ? "," : "", i, i);
    }
    snprintf(big + len, sizeof(big) - len, "]");
    devs = cJSON_Parse(big);
    CHECK(device_state_check_save(cJSON_GetArrayItem(devs, 32), devs, err, sizeof(err)) == -1 &&
          strcmp(err, "at most 32 devices can have a probe") == 0, "the 33rd probe is refused (%s)", err);
    snprintf(err, sizeof(err), "-");
    CHECK(device_state_check_save(cJSON_GetArrayItem(devs, 32), devs, err, sizeof(err)) == -1,
          "the 33rd is refused at every save of it, as the loader runs it as assumed");
    cJSON_Delete(cJSON_DetachItemFromArray(devs, 32));
    CHECK(device_state_check_save(cJSON_GetArrayItem(devs, 31), devs, err, sizeof(err)) == 0, "the 32nd is fine");
    /* a stored probe the loader cannot run (no target) does not count: 30 working, 1 broken, a new one */
    cJSON_Delete(cJSON_DetachItemFromArray(devs, 31));
    cJSON_ReplaceItemInArray(devs, 30, cJSON_Parse("{\"id\": \"31\", \"type\": \"IR\", \"stateSource\": \"probe\"}"));
    cJSON_AddItemToArray(devs, cJSON_Parse("{\"id\": \"40\", \"stateSource\": \"probe\", \"stateProbe\": {\"host\": \"tv\", \"port\": 9}}"));
    cJSON_AddItemToArray(devs, cJSON_Parse("{\"id\": \"41\", \"stateSource\": \"probe\", \"stateProbe\": {\"host\": \"tv\", \"port\": 9}}"));
    CHECK(device_state_check_save(cJSON_GetArrayItem(devs, 32), devs, err, sizeof(err)) == 0,
          "probes counted as the loader counts: one it cannot run does not count (%s)", err);
    cJSON_Delete(devs);
    /* a later device with the id of a probe device is skipped by the loader: not counted (review) */
    len = (size_t)snprintf(big, sizeof(big), "[");
    for (int i = 1; i <= 31; i++)
        len += (size_t)snprintf(big + len, sizeof(big) - len, "{\"id\": \"%d\", \"stateSource\": \"probe\", "
                                "\"stateProbe\": {\"host\": \"192.0.2.%d\", \"port\": 80}},", i, i);
    snprintf(big + len, sizeof(big) - len, "{\"id\": \"1\", \"stateSource\": \"probe\", \"stateProbe\": {\"host\": \"192.0.2.99\", \"port\": 80}},"
             "{\"id\": \"50\", \"stateSource\": \"probe\", \"stateProbe\": {\"host\": \"192.0.2.50\", \"port\": 80}}]");
    devs = cJSON_Parse(big);
    CHECK(device_state_check_save(cJSON_GetArrayItem(devs, 32), devs, err, sizeof(err)) == 0,
          "31 probes, a later device with one of their ids, a new one: the loader runs 32, the save is fine (%s)", err);
    cJSON_Delete(devs);
    /* eighth review of #423: 96 total entries (32 plain + 64 reserved for Home Assistant devices) */
    _Static_assert(DS_MAX == 96 && DS_PLAIN_MAX == 32 && DEVICE_STATE_MAX_PROBES == 32,
                   "device state table: 96 total (32 plain + 64 HA), 32 probes");
    /* plain devices take at most 32 sources: 20 bt_link and 12 probe, then a 33rd (review) */
    len = (size_t)snprintf(big, sizeof(big), "[");
    for (int i = 1; i <= 20; i++)
        len += (size_t)snprintf(big + len, sizeof(big) - len, "{\"id\": \"b%d\", \"type\": \"BT\", "
                                "\"bdaddr\": \"00:1A:2B:3C:4D:%02X\", \"stateSource\": \"bt_link\"},", i, i);
    for (int i = 1; i <= 13; i++)
        len += (size_t)snprintf(big + len, sizeof(big) - len, "%s{\"id\": \"p%d\", \"stateSource\": \"probe\", "
                                "\"stateProbe\": {\"host\": \"192.0.2.%d\", \"port\": 80}}", i > 1 ? "," : "", i, i);
    snprintf(big + len, sizeof(big) - len, "]");
    devs = cJSON_Parse(big);
    CHECK(device_state_check_save(cJSON_GetArrayItem(devs, 32), devs, err, sizeof(err)) == -1 &&
          strcmp(err, "at most 32 devices other than Home Assistant devices can have a state source") == 0, "a 33rd plain device with a source is refused (%s)", err);
    CHECK(device_state_check_save(cJSON_GetArrayItem(devs, 31), devs, err, sizeof(err)) == -1,
          "whichever of the 33 is saved");
    cJSON_ReplaceItemInArray(devs, 0, cJSON_Parse("{\"id\": \"b1\", \"type\": \"BT\", \"stateSource\": \"bt_link\"}"));
    CHECK(device_state_check_save(cJSON_GetArrayItem(devs, 32), devs, err, sizeof(err)) == 0,
          "one of them the loader runs as assumed (no bdaddr): 32 left, fine (%s)", err);
    cJSON_ReplaceItemInArray(devs, 0, cJSON_Parse("{\"id\": \"b1\", \"type\": \"BT\", \"bdaddr\": \"00:1A:2B:3C:4D:01\", \"stateSource\": \"bt_link\"}"));
    cJSON_AddItemToArray(devs, cJSON_Parse("{\"id\": \"x\", \"type\": \"IR\"}"));
    CHECK(device_state_check_save(cJSON_GetArrayItem(devs, 33), devs, err, sizeof(err)) == 0,
          "a device without a source is never refused for the limit");
    cJSON_Delete(devs);
    /* 64 HA devices with stateSource "ha" have their own reserved places next to 32 plain devices */
    {
        cJSON *root = cJSON_CreateObject();
        cJSON *arr = cJSON_AddArrayToObject(root, "devices");
        for (int i = 1; i <= 32; i++) {
            char one[128];
            snprintf(one, sizeof(one), "{\"id\": \"b%d\", \"type\": \"BT\", \"bdaddr\": \"00:1A:2B:3C:4D:%02X\", \"stateSource\": \"bt_link\"}", i, i);
            cJSON_AddItemToArray(arr, cJSON_Parse(one));
        }
        for (int i = 1; i <= 64; i++) {
            char one[128];
            snprintf(one, sizeof(one), "{\"id\": \"h%d\", \"type\": \"HomeAssistant\", \"stateSource\": \"ha\", \"ha\": {\"key\": \"k%d\"}}", i, i);
            cJSON_AddItemToArray(arr, cJSON_Parse(one));
        }
        CHECK(device_state_check_save(cJSON_GetArrayItem(arr, 31), arr, err, sizeof(err)) == 0,
              "32nd plain device with a source fits next to 64 HA devices (%s)", err);
        ds_reload_locked(root, 10000);
        CHECK(g_n == 96 && ent("b32") && ent("h64"),
              "loader keeps all 32 plain and all 64 HA state sources (%d)", g_n);
        cJSON_AddItemToArray(arr, cJSON_Parse("{\"id\": \"b33\", \"type\": \"BT\", \"bdaddr\": \"00:1A:2B:3C:4D:99\", \"stateSource\": \"bt_link\"}"));
        CHECK(device_state_check_save(cJSON_GetArrayItem(arr, 96), arr, err, sizeof(err)) == -1 &&
              strcmp(err, "at most 32 devices other than Home Assistant devices can have a state source") == 0,
              "33rd plain device refused even with reserved HA budget (%s)", err);
        cJSON_Delete(root);
        /* 40 imported plain devices with stateSource + 60 HA devices: plain 33..40 fall back, all 60 HA fit */
        root = cJSON_CreateObject();
        arr = cJSON_AddArrayToObject(root, "devices");
        for (int i = 1; i <= 40; i++) {
            char one[96];
            snprintf(one, sizeof(one), "{\"id\": \"p%d\", \"type\": \"IR\", \"stateSource\": \"ha\"}", i);
            cJSON_AddItemToArray(arr, cJSON_Parse(one));
        }
        for (int i = 1; i <= 60; i++) {
            char one[128];
            snprintf(one, sizeof(one), "{\"id\": \"h%d\", \"type\": \"HomeAssistant\", \"stateSource\": \"ha\", \"ha\": {\"key\": \"k%d\"}}", i, i);
            cJSON_AddItemToArray(arr, cJSON_Parse(one));
        }
        ds_reload_locked(root, 11000);
        CHECK(g_n == 92 && ent("p32") && !ent("p33") && ent("h1") && ent("h60"),
              "40 plain + 60 HA: plain past 32 fall back, all 60 HA stay in table (%d)", g_n);
        cJSON_Delete(root);
    }
    devs = cJSON_Parse("[{\"id\": \"1\", \"type\": \"TCP\", \"netHost\": \"192.0.2.9\", \"netPort\": 23, \"stateSource\": \"probe\"}]");
    CHECK(device_state_check_save(cJSON_GetArrayItem(devs, 0), devs, err, sizeof(err)) == 0, "a TCP device probes its own address");
    cJSON_Delete(devs);
    /* a netHost the probe cannot reach (IPv6, or a port in it) is no default target (third review) */
    devs = cJSON_Parse("[{\"id\": \"1\", \"type\": \"TCP\", \"netHost\": \"fe80::1\", \"netPort\": 23, \"stateSource\": \"probe\"},"
                       " {\"id\": \"2\", \"type\": \"TCP\", \"netHost\": \"tv:23\", \"netPort\": 23, \"stateSource\": \"probe\"}]");
    for (int i = 0; i < 2; i++) {
        CHECK(device_state_check_save(cJSON_GetArrayItem(devs, i), devs, err, sizeof(err)) == -1 &&
              strncmp(err, "stateProbe:", 11) == 0, "a TCP device with netHost %s and no stateProbe: refused (%s)",
              cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(devs, i), "netHost")), err);
    }
    cJSON_Delete(devs);
    {
        /* the default target of a Combined device: its first http or tcp transport; HTTP without
         * netPort is 80, or 443 with TLS */
        state_probe_t t;
        cJSON *d = cJSON_Parse("{\"id\": \"4\", \"type\": \"Combined\", \"transports\": [\"ir\", \"http\", \"tcp\"],"
                               " \"http\": {\"netHost\": \"192.0.2.7\", \"netTls\": true},"
                               " \"tcp\": {\"netHost\": \"192.0.2.8\", \"netPort\": 23}, \"stateSource\": \"probe\"}");
        int src = device_state_source(d, &t, err, sizeof(err));
        CHECK(src == STATE_SRC_PROBE && strcmp(t.host, "192.0.2.7") == 0 && t.port == 443 && !t.http,
              "a Combined device probes its first http transport, port 443 with TLS (%d %s:%d %s)", src, t.host, t.port, err);
        cJSON_Delete(d);
        d = cJSON_Parse("{\"id\": \"5\", \"type\": \"HTTP\", \"netHost\": \"192.0.2.9\", \"stateSource\": \"probe\"}");
        src = device_state_source(d, &t, err, sizeof(err));
        CHECK(src == STATE_SRC_PROBE && t.port == 80, "an HTTP device without netPort probes port 80 (%d)", t.port);
        cJSON_Delete(d);
    }
}

/* ---- reports (13.4) ---- */

static char s_ans[8192];
static int s_bridge_sender = -100;
static int s_bridge_ok = 1;        /* the sender asked about is the bridge's socket */
static int s_have_instance;        /* an instance is stored (12.1) */
static unsigned int s_bridge_gen = 5, s_client_gen = 5;
int ha_bridge_have_instance(void) { return s_have_instance; }
int ha_bridge_is_bridge(int fd, unsigned int gen) {
    s_bridge_sender = fd;
    return s_bridge_ok && gen == s_bridge_gen;
}
unsigned int ws_client_gen(int fd) {
    (void)fd;
    return s_client_gen;
}

/* One report on the fake clock: the HTTP code, the answer as text in s_ans */
static int rep_at(const char *json, long long now) {
    cJSON *obj = json ? cJSON_Parse(json) : NULL;
    cJSON *ans = NULL;
    int code = ds_report(obj, 7, now, &ans);
    char *t = ans ? cJSON_PrintUnformatted(ans) : NULL;
    snprintf(s_ans, sizeof(s_ans), "%s", t ? t : "");
    free(t);
    cJSON_Delete(ans);
    cJSON_Delete(obj);
    return code;
}

/* A report of reporter ha with the given session, seq and states array text */
static int rep(long long session, long long seq, const char *states, long long now) {
    char buf[6144];
    snprintf(buf, sizeof(buf), "{\"reporter\": \"ha\", \"session\": %lld, \"seq\": %lld, \"states\": %s}",
             session, seq, states);
    return rep_at(buf, now);
}

static const char *field_str(const char *id, const char *k) {
    static char out[96];
    cJSON *o = one(id, 0, WALL);
    const cJSON *j = cJSON_GetObjectItem(o, k);
    if (cJSON_IsString(j)) snprintf(out, sizeof(out), "%s", j->valuestring);
    else if (cJSON_IsNull(j)) snprintf(out, sizeof(out), "null");
    else if (cJSON_IsBool(j)) snprintf(out, sizeof(out), "%s", cJSON_IsTrue(j) ? "true" : "false");
    else if (cJSON_IsNumber(j)) snprintf(out, sizeof(out), "%g", j->valuedouble);
    else snprintf(out, sizeof(out), "(none)");
    cJSON_Delete(o);
    return out;
}

static int is_unknown(const char *id) {
    ds_entry_t *e = ent(id);
    return e && !e->available && e->power == DS_P_UNKNOWN && e->rep.set == 0;
}

#define DEVS4 "{\"devices\": [{\"id\": \"1\", \"stateSource\": \"ha\"}, {\"id\": \"2\", \"stateSource\": \"ha\"}," \
              "{\"id\": \"3\", \"stateSource\": \"probe\", \"stateProbe\": {\"host\": \"192.0.2.10\", \"port\": 8009}}," \
              "{\"id\": \"4\", \"type\": \"IR\"}, {\"id\": \"6\", \"plugin\": \"roku\", \"stateSource\": \"plugin\"}," \
              "{\"id\": 7, \"stateSource\": \"ha\"}]}"

static void reset_reporter(void) {
    memset(&g_rep_ha, 0, sizeof(g_rep_ha));
    g_built_count = __atomic_load_n(&g_config_count, __ATOMIC_SEQ_CST); /* the table follows */
}

static void test_report_numbers(void) {
    printf("[-] 13.4 session and seq up to 2^53 - 1, printed back exactly\n");
    reset_reporter();
    load(DEVS4, 1000000);
    CHECK(DS_REPORT_GAP_MS == 1000 && DS_REPORT_STALE_MS == 90000, "one report a second, 90 s of silence");
    int c = rep(1764769912000LL, 17, "[]", 1000000);
    CHECK(c == 200, "a session like 1764769912000 is accepted (%d %s)", c, s_ans);
    c = rep(1764769912000LL, 9007199254740991LL, "[]", 1001000);
    CHECK(c == 200 && g_rep_ha.seq == 9007199254740991LL, "seq 2^53 - 1 is accepted and kept whole (%d %lld)", c, g_rep_ha.seq);
    c = rep(1764769912000LL, 9007199254740991LL, "[]", 1002000);
    CHECK(c == 409 && strcmp(s_ans, "{\"ok\":false,\"error\":\"seq not newer\",\"last_seq\":9007199254740991}") == 0,
          "the same seq: 409 with last_seq printed exactly (%s)", s_ans);
    c = rep_at("{\"reporter\": \"ha\", \"session\": 1764769912000, \"seq\": 9007199254740992, \"states\": []}", 1003000);
    CHECK(c == 400 && strstr(s_ans, "seq must be an integer from 0 to 2^53 - 1"), "seq 2^53: 400 (%s)", s_ans);
    c = rep_at("{\"reporter\": \"ha\", \"session\": 9007199254740992, \"seq\": 1, \"states\": []}", 1003000);
    CHECK(c == 400 && strstr(s_ans, "session must be"), "session 2^53: 400 (%s)", s_ans);
    c = rep(9007199254740991LL, 0, "[]", 1003000);
    CHECK(c == 200 && g_rep_ha.session == 9007199254740991LL, "session 2^53 - 1: a restart, accepted (%d)", c);
    c = rep(1764769912000LL, 18, "[]", 1004000);
    CHECK(c == 409 && strcmp(s_ans, "{\"ok\":false,\"error\":\"session older\",\"last_session\":9007199254740991}") == 0,
          "a lower session: 409 with last_session printed exactly (%s)", s_ans);
    static const char *const bad[] = {
        "{\"reporter\": \"ha\", \"session\": 1.5, \"seq\": 1, \"states\": []}",
        "{\"reporter\": \"ha\", \"session\": -1, \"seq\": 1, \"states\": []}",
        "{\"reporter\": \"ha\", \"session\": \"5\", \"seq\": 1, \"states\": []}",
        "{\"reporter\": \"ha\", \"seq\": 1, \"states\": []}",
        "{\"reporter\": \"ha\", \"session\": 5, \"states\": []}",
        "{\"reporter\": \"ha\", \"session\": 5, \"seq\": 1e300, \"states\": []}",
        "{\"reporter\": \"ha\", \"session\": 5, \"seq\": 0.5, \"states\": []}",
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        c = rep_at(bad[i], 1005000);
        CHECK(c == 400, "session or seq out of range or missing: 400 (%s -> %s)", bad[i], s_ans);
    }
    CHECK(g_rep_ha.session == 9007199254740991LL && g_rep_ha.seq == 0, "refused reports change nothing");
}

static void test_report_order_and_rate(void) {
    printf("[-] 13.4 409, restart, 429\n");
    reset_reporter();
    load(DEVS4, 2000000);
    long long s = 1764769912000LL;
    CHECK(rep(s, 5, "[]", 2000000) == 200, "first report");
    int c = rep(s, 6, "[]", 2000500);
    CHECK(c == 429 && strcmp(s_ans, "{\"ok\":false,\"error\":\"too many reports\",\"retry_after\":1}") == 0,
          "a second report within a second: 429 with retry_after 1 (%s)", s_ans);
    c = rep(s, 6, "[]", 2000999);
    CHECK(c == 429, "still 429 at 999 ms");
    CHECK(rep(s, 6, "[]", 2001000) == 200, "accepted a second after the last accepted one (a 429 does not move it)");
    c = rep(s, 6, "[]", 2002000);
    CHECK(c == 409 && strstr(s_ans, "\"last_seq\":6"), "the same seq again: 409 (%s)", s_ans);
    c = rep(s, 4, "[]", 2002000);
    CHECK(c == 409 && strstr(s_ans, "seq not newer"), "a lower seq: 409");
    CHECK(rep(s, 7, "[]", 2002001) == 200, "a 409 takes no place of the one-a-second limit: the next report goes at once");
    c = rep(s - 1, 100, "[]", 2003001);
    CHECK(c == 409 && strstr(s_ans, "\"last_session\":1764769912000"), "an older session: 409 (%s)", s_ans);
    CHECK(rep(s + 1, 0, "[]", 2003002) == 200 && g_rep_ha.session == s + 1 && g_rep_ha.seq == 0,
          "last_session + 1 goes on at once, with a new count of seq from 0");
    CHECK(rep(s + 1, 0, "[]", 2004002) == 409, "and seq counts in the new session");
    CHECK(rep(s + 1, 1, "[]", 2004003) == 200, "the next seq of the new session");
}

static void test_report_rules(void) {
    printf("[-] 13.4 the rules\n");
    reset_reporter();
    load(DEVS4, 2990000);
    take(2990000, WALL); /* the new entries' own event */
    long long s = 100;
    int c = rep(s, 1, "[{\"device\": \"1\", \"available\": true, \"power\": \"on\", \"input\": \"HDMI 2\", \"volume\": 0.35,"
                       " \"muted\": false, \"playing\": \"playing\", \"app\": \"Netflix\"},"
                       " {\"device\": \"2\", \"available\": true, \"power\": \"on\", \"level\": 0.5}]", 3000000);
    CHECK(c == 200 && strcmp(s_ans, "{\"ok\":true,\"accepted\":2,\"rejected\":[]}") == 0, "both entries applied (%s)", s_ans);
    CHECK(strcmp(field_str("1", "power"), "on") == 0 && strcmp(field_str("1", "input"), "HDMI 2") == 0 &&
          strcmp(field_str("1", "volume"), "0.35") == 0 && strcmp(field_str("1", "muted"), "false") == 0 &&
          strcmp(field_str("1", "playing"), "playing") == 0 && strcmp(field_str("1", "app"), "Netflix") == 0 &&
          strcmp(field_str("1", "level"), "null") == 0 && strcmp(field_str("1", "age"), "0") == 0,
          "the fields are stored and listed, a field left out is null, age from the report");
    CHECK(strcmp(field_str("2", "level"), "0.5") == 0 && strcmp(field_str("2", "input"), "null") == 0, "level of device 2");
    const char *ev = take(3000000, WALL);
    CHECK(strstr(ev, "\"device\":\"1\"") && strstr(ev, "\"input\":\"HDMI 2\"") && strstr(ev, "\"app\":\"Netflix\"") &&
          strstr(ev, "\"device\":\"2\""), "the device_state event carries the reported fields (%s)", ev);
    long long since1 = ent("1")->since_ms;
    /* a display field changes: an event, since stays */
    CHECK(rep(s, 2, "[{\"device\": \"1\", \"available\": true, \"power\": \"on\", \"input\": \"HDMI 2\", \"volume\": 0.5},"
                    " {\"device\": \"2\", \"available\": true, \"power\": \"on\", \"level\": 0.5}]", 3002000) == 200, "volume changes");
    CHECK(ent("1")->since_ms == since1 && ent("1")->dirty, "a display field marks an event, since stays");
    CHECK(!ent("2")->dirty, "an unchanged entry sends nothing");
    ev = take(3002000, WALL);
    CHECK(strstr(ev, "\"volume\":0.5") && strstr(ev, "\"muted\":null") && !strstr(ev, "\"device\":\"2\""),
          "the event: whole entry, dropped fields null, only the changed device (%s)", ev);
    /* the input changes: since moves */
    CHECK(rep(s, 3, "[{\"device\": \"1\", \"available\": true, \"power\": \"on\", \"input\": \"HDMI 3\", \"volume\": 0.5},"
                    " {\"device\": \"2\", \"available\": true, \"power\": \"on\", \"level\": 0.5}]", 3004000) == 200, "input changes");
    CHECK(ent("1")->since_ms == 3004000, "a change of input moves since");
    /* rule 1: a device left out goes to unknown */
    CHECK(rep(s, 4, "[{\"device\": \"1\", \"available\": true, \"power\": \"on\"}]", 3006000) == 200, "device 2 left out");
    CHECK(is_unknown("2") && strcmp(field_str("2", "level"), "null") == 0, "rule 1: a device left out goes to unknown, its fields null");
    CHECK(strcmp(field_str("1", "input"), "null") == 0 && ent("1")->since_ms == 3006000, "and a field left out is null (input: since moves)");
    /* rule 2: available false stores power unknown */
    CHECK(rep(s, 5, "[{\"device\": \"1\", \"available\": false, \"power\": \"on\", \"app\": \"X\"}]", 3008000) == 200, "available false");
    CHECK(ent("1")->power == DS_P_UNKNOWN && !ent("1")->available, "rule 2: available false stores power unknown whatever the entry says");
    /* states [] */
    CHECK(rep(s, 6, "[{\"device\": \"1\", \"available\": true, \"power\": \"off\"}, "
                    "{\"device\": \"2\", \"available\": true, \"power\": \"on\"}]", 3010000) == 200, "both on and off");
    c = rep(s, 7, "[]", 3012000);
    CHECK(c == 200 && strcmp(s_ans, "{\"ok\":true,\"accepted\":0,\"rejected\":[]}") == 0 && is_unknown("1") && is_unknown("2"),
          "states []: valid, every device of the reporter goes to unknown (%s)", s_ans);
    CHECK(rep(s, 7, "[]", 3014000) == 409, "and it counted for seq");
    /* a numeric id in the configuration is the same device */
    CHECK(rep(s, 8, "[{\"device\": \"7\", \"available\": true, \"power\": \"on\"}]", 3016000) == 200 &&
          ent("7") && ent("7")->power == DS_P_ON, "a device whose id is a number in devices.json (%s)", s_ans);
    /* rule 3: 90 s without an accepted report */
    CHECK(rep(s, 9, "[{\"device\": \"1\", \"available\": true, \"power\": \"on\"}]", 3018000) == 200, "on again");
    ds_tick_locked(3018000 + 89999);
    CHECK(ent("1")->power == DS_P_ON && g_rep_ha.known, "89.999 s later: still on");
    clear_log();
    ds_tick_locked(3018000 + 90000);
    CHECK(is_unknown("1") && !g_rep_ha.known, "rule 3: 90 s without a report: unknown, the session forgotten");
    CHECK(has_log("reporter ha sent nothing for 90 s"), "logged");
    CHECK(rep(s - 50, 0, "[{\"device\": \"1\", \"available\": true, \"power\": \"on\"}]", 3018000 + 90001) == 200 &&
          ent("1")->power == DS_P_ON, "a lower session is then accepted (%s)", s_ans);
    /* rule 1 for a rejected entry */
    c = rep(s - 50, 1, "[{\"device\": \"1\", \"available\": true, \"power\": \"on\", \"volume\": 2}]", 3018000 + 92000);
    CHECK(c == 200 && is_unknown("1"), "a device whose entry is rejected is not applied: unknown (%s)", s_ans);
    /* a changed source drops the reported state */
    CHECK(rep(s - 50, 2, "[{\"device\": \"1\", \"available\": true, \"power\": \"on\", \"input\": \"TV\"}]", 3018000 + 94000) == 200, "on");
    load("{\"devices\": [{\"id\": \"1\", \"stateSource\": \"probe\", \"stateProbe\": {\"host\": \"192.0.2.10\", \"port\": 80}}]}", 3018000 + 95000);
    CHECK(ent("1")->rep.set == 0 && ent("1")->power == DS_P_UNKNOWN, "a device that leaves the ha source drops what was reported");
}

static void test_report_light_colour(void) {
    printf("[-] 13.4 a light's white and colour\n");
    reset_reporter();
    load(DEVS4, 5990000);
    take(5990000, WALL);
#define LIGHT(fields) "[{\"device\": \"2\", \"available\": true, \"power\": \"on\", \"level\": 0.5" fields "}]"
    CHECK(rep(300, 1, LIGHT(", \"color_temp\": 0.25"), 6000000) == 200 && strcmp(field_str("2", "color_temp"), "0.25") == 0 &&
          strcmp(field_str("2", "hue"), "null") == 0, "a light in white: its hue is null");
    const char *ev = take(6000000, WALL);
    CHECK(strstr(ev, "\"color_temp\":0.25") && strstr(ev, "\"hue\":null"), "both are in the event (%s)", ev);
    long long since = ent("2")->since_ms;
    CHECK(rep(300, 2, LIGHT(", \"color_temp\": 0.25"), 6002000) == 200 && !ent("2")->dirty, "the same white: no event");
    CHECK(rep(300, 3, LIGHT(", \"color_temp\": 0.5"), 6004000) == 200 && ent("2")->dirty, "another white: an event");
    take(6004000, WALL);
    CHECK(rep(300, 4, LIGHT(", \"color_temp\": null, \"hue\": 1"), 6006000) == 200 && ent("2")->dirty &&
          strcmp(field_str("2", "color_temp"), "null") == 0 && strcmp(field_str("2", "hue"), "1") == 0, "in colour: its white is null");
    take(6006000, WALL);
    CHECK(rep(300, 5, LIGHT(", \"hue\": 0.3"), 6008000) == 200 && ent("2")->dirty && ent("2")->since_ms == since,
          "another colour: an event, since stays");
}

static void test_report_climate(void) {
    printf("[-] 13.4 a thermostat's mode, fan speed and room\n");
    reset_reporter();
    load(DEVS4, 6010000);
    take(6010000, WALL);
#define THERMOSTAT(fields) "[{\"device\": \"2\", \"available\": true, \"power\": \"on\", \"level\": 0.5" fields "}]"
    CHECK(rep(300, 1, THERMOSTAT(", \"mode\": \"Heat/Cool\", \"fan_mode\": \"1234567890123456789012345678901\", \"temperature\": 21.3"), 6020000) == 200 &&
          strcmp(field_str("2", "mode"), "Heat/Cool") == 0 && strcmp(field_str("2", "temperature"), "21.3") == 0 &&
          strcmp(field_str("2", "fan_mode"), "1234567890123456789012345678901") == 0, "all three are kept (%s)", s_ans);
    const char *ev = take(6020000, WALL);
    CHECK(strstr(ev, "\"mode\":\"Heat/Cool\"") && strstr(ev, "\"temperature\":21.3"), "and in the event (%s)", ev);
    long long since = ent("2")->since_ms;
    CHECK(rep(300, 2, THERMOSTAT(", \"mode\": \"Cool\", \"fan_mode\": \"Low\", \"temperature\": 21.3"), 6022000) == 200 && ent("2")->dirty,
          "another mode: an event");
    take(6022000, WALL);
    CHECK(rep(300, 3, THERMOSTAT(", \"mode\": \"Cool\", \"fan_mode\": \"Low\", \"temperature\": 21.3"), 6024000) == 200 && !ent("2")->dirty,
          "the same again: none");
    CHECK(rep(300, 4, THERMOSTAT(", \"mode\": \"Cool\", \"fan_mode\": \"High\", \"temperature\": 21.3"), 6026000) == 200 && ent("2")->dirty,
          "another fan speed: an event");
    take(6026000, WALL);
    CHECK(rep(300, 5, THERMOSTAT(", \"mode\": \"Cool\", \"fan_mode\": \"High\", \"temperature\": -999"), 6028000) == 200 && ent("2")->dirty &&
          ent("2")->since_ms == since, "another room temperature: an event, since stays");
    take(6028000, WALL);
    CHECK(rep(300, 6, THERMOSTAT(", \"mode\": null"), 6030000) == 200 && ent("2")->dirty && strcmp(field_str("2", "mode"), "null") == 0 &&
          strcmp(field_str("2", "fan_mode"), "null") == 0 && strcmp(field_str("2", "temperature"), "null") == 0, "null or left out: not known");
    take(6030000, WALL);
}

static void test_report_stale_before_tick(void) {
    printf("[-] 13.4 rule 3 also holds for a report that comes before the next tick\n");
    reset_reporter();
    load(DEVS4, 6000000);
    CHECK(rep(500, 3, "[]", 6000000) == 200, "session 500 accepted");
    int c = rep(400, 1, "[]", 6000000 + 95000);
    CHECK(c == 200 && g_rep_ha.session == 400,
          "95 s later, no tick in between: a lower session is accepted, the old one is forgotten (%d %s)", c, s_ans);
}

static void test_report_long_ids(void) {
    printf("[-] 13.4 device ids up to 63 bytes, compared whole\n");
    reset_reporter();
    char a[64], b[64], pre[32], cfg[512], st[512];
    memset(a, 'd', 63);
    a[63] = '\0'; /* the longest id the sanitizer keeps */
    snprintf(b, sizeof(b), "%s", a);
    b[40] = '\0'; /* shares its first 31 bytes with a */
    snprintf(pre, sizeof(pre), "%.31s", a);         /* the 31-byte prefix of both */
    snprintf(cfg, sizeof(cfg), "{\"devices\": [{\"id\": \"%s\", \"stateSource\": \"ha\"},"
             " {\"id\": \"%s\", \"stateSource\": \"ha\"}]}", a, b);
    load(cfg, 7000000);
    CHECK(g_n == 2 && ent(a) && ent(b), "two ids alike in their first 31 bytes get two entries");
    snprintf(st, sizeof(st), "[{\"device\": \"%s\", \"available\": true, \"power\": \"on\"},"
             " {\"device\": \"%s\", \"available\": true, \"power\": \"off\"}]", a, b);
    int c = rep(1, 1, st, 7000000);
    CHECK(c == 200 && strstr(s_ans, "\"accepted\":2,\"rejected\":[]"), "both take their report (%d %s)", c, s_ans);
    CHECK(ent(a) && ent(a)->power == DS_P_ON && ent(b) && ent(b)->power == DS_P_OFF, "each its own state");
    snprintf(st, sizeof(st), "[{\"device\": \"%s\", \"available\": true, \"power\": \"on\"}]", pre);
    c = rep(1, 2, st, 7001000);
    CHECK(c == 200 && strstr(s_ans, "device does not exist"), "the 31-byte prefix is not a device (%s)", s_ans);
}

static void test_report_text(void) {
    printf("[-] 13.4 input and app: UTF-8 text without control characters\n");
    static const struct {
        const char *field, *text;
        int ok;
    } cases[] = {
        {"input", "HDMI 1", 1},
        {"app", "Caf\xc3\xa9", 1},              /* e with an acute accent */
        {"app", "\xe2\x96\xb6 TV", 1},          /* U+25B6 */
        {"input", "Game \xf0\x9f\x8e\xae", 1},  /* U+1F3AE */
        {"app", "<b>x</b>", 1},                 /* markup is text: the reader escapes it */
        {"app", "Caf\xc3", 0},                  /* a UTF-8 sequence cut at the end */
        {"input", "a\xc3" "b", 0},              /* cut in the middle */
        {"input", "\xa9" "x", 0},               /* a continuation byte first */
        {"app", "\xc0\xaf", 0},                 /* overlong */
        {"app", "\xe0\x80\xaf", 0},             /* overlong, three bytes */
        {"input", "\xed\xa0\x80", 0},           /* a surrogate */
        {"input", "\xf4\x90\x80\x80", 0},       /* past U+10FFFF */
        {"app", "\xc2\x85", 0},                 /* a C1 control character */
        {"input", "a\\u0001b", 0},              /* a control character, escaped in the JSON */
        {"app", "a\\tb", 0},
        {"input", "a\\u007fb", 0},
    };
    long long seq = 1;
    long long now = 8000000;
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        reset_reporter();
        load(DEVS4, now);
        char st[256];
        snprintf(st, sizeof(st), "[{\"device\": \"1\", \"available\": true, \"power\": \"on\", \"%s\": \"%s\"}]",
                 cases[i].field, cases[i].text);
        int c = rep(1, seq++, st, now);
        int taken = c == 200 && strstr(s_ans, "\"accepted\":1,") != NULL;
        CHECK(taken == cases[i].ok, "%s case %u: %s (%s)", cases[i].field, (unsigned)i,
              cases[i].ok ? "taken" : "the entry is rejected", s_ans);
        if (!cases[i].ok)
            CHECK(strstr(s_ans, "must be UTF-8 text without control characters") != NULL,
                  "  with the reason");
        now += 1000;
    }
}

static void test_report_order_and_bounds(void) {
    printf("[-] 13.4 order of the checks, device id bounds, reload before a report, age\n");
    reset_reporter();
    load(DEVS4, 9000000);
    CHECK(rep(9, 5, "[]", 9000000) == 200, "a first report");
    int c = rep(9, 5, "[]", 9000500);
    CHECK(c == 429, "the same seq within a second: the 429 comes before the 409 (%d %s)", c, s_ans);
    c = rep(8, 6, "[]", 9000600);
    CHECK(c == 429, "a lower session within a second: 429 too (%d)", c);

    s_have_instance = 1;
    s_bridge_ok = 0;
    c = rep_at("{\"reporter\": \"ha\", \"session\": 9, \"seq\": 7}", 9002000);
    CHECK(c == 400 && strstr(s_ans, "states must be an array"),
          "an invalid report from a sender that is not the bridge: the 400 comes before the 403 (%d %s)", c, s_ans);
    s_bridge_ok = 1;
    s_have_instance = 0;

    char dev64[80], st[256];
    memset(dev64, 'x', 64);
    dev64[64] = '\0';
    snprintf(st, sizeof(st), "[{\"device\": \"%s\", \"available\": true, \"power\": \"on\"}]", dev64);
    c = rep(9, 8, st, 9003000);
    CHECK(c == 400 && strstr(s_ans, "needs a device id (a string of 1 to 63 bytes)"), "a 64-byte device id: 400 (%s)", s_ans);
    c = rep(9, 8, "[{\"device\": \"\", \"available\": true, \"power\": \"on\"}]", 9003000);
    CHECK(c == 400 && strstr(s_ans, "needs a device id"), "an empty device id: 400 (%s)", s_ans);

    /* a device given the ha source by a save takes a report at once, before the next tick */
    cJSON_Delete(s_root);
    s_root = cJSON_Parse("{\"devices\": [{\"id\": \"1\", \"stateSource\": \"ha\"}, {\"id\": \"4\", \"stateSource\": \"ha\"}]}");
    device_state_config_changed();
    c = rep(9, 9, "[{\"device\": \"4\", \"available\": true, \"power\": \"on\"}]", 9004000);
    CHECK(c == 200 && strstr(s_ans, "\"accepted\":1,\"rejected\":[]"),
          "a device just given the ha source takes the report before any tick (%s)", s_ans);

    /* age counts from the last report that applied an entry of the device, not any report */
    c = rep(9, 10, "[{\"device\": \"1\", \"available\": true, \"power\": \"on\"}]", 9005000);
    CHECK(c == 200, "device 1 reported");
    c = rep(9, 11, "[{\"device\": \"1\", \"available\": true, \"power\": \"on\", \"volume\": 7}]", 9010000);
    CHECK(c == 200 && strstr(s_ans, "volume must be"), "5 s later its entry is rejected");
    cJSON *o = one("1", 9015000, WALL);
    const cJSON *ja = cJSON_GetObjectItem(o, "age");
    CHECK(cJSON_IsNumber(ja) && ja->valuedouble == 10, "10 s after the last applied entry its age is 10, not 5 (%g)",
          cJSON_IsNumber(ja) ? ja->valuedouble : -1.0);
    cJSON_Delete(o);
}

static void test_report_reload_race(void) {
    printf("[-] 13.1 a report rebuilding the table never undoes a newer rebuild of the main loop\n");
    reset_reporter();
    load("{\"devices\": [{\"id\": \"1\", \"stateSource\": \"ha\"}]}", 5000000);
    g_built_count = __atomic_load_n(&g_config_count, __ATOMIC_SEQ_CST);
    device_state_config_changed(); /* the list above was saved: the report rebuilds first */
    s_race_next = cJSON_Parse("{\"devices\": [{\"id\": \"1\", \"stateSource\": \"ha\"},"
                              " {\"id\": \"8\", \"stateSource\": \"ha\"}]}");
    s_race_armed = 1;
    int c = rep(1, 1, "[{\"device\": \"8\", \"available\": true, \"power\": \"on\"}]", 5000000);
    CHECK(s_race_armed == 0, "the save and the tick ran between the snapshot of the report and its lock");
    CHECK(c == 200 && strstr(s_ans, "\"accepted\":1,\"rejected\":[]"),
          "a device added by the newer save takes the report (%d %s)", c, s_ans);
    device_state_tick();
    CHECK(ent("8") != NULL, "and the table keeps the newer list after the next tick");
    cJSON_Delete(s_race_old);
    s_race_old = NULL;
}

/* A read and a report that come while the tick is still rebuilding the table after a save (iranl
 * on #549): each sees the saved list, not the old table. A flag the tick had already taken sent
 * both to the old table: no entry for device 8, and its report rejected. */
static int s_mid_entries = -1, s_mid_code;
static char s_mid_ans[sizeof(s_ans)];
static void reader_during_rebuild(void) {
    cJSON *arr = device_state_entries("8");
    s_mid_entries = cJSON_GetArraySize(arr);
    cJSON_Delete(arr);
    s_mid_code = rep(2, 1, "[{\"device\": \"8\", \"available\": true, \"power\": \"on\"}]", 5100000);
    snprintf(s_mid_ans, sizeof(s_mid_ans), "%s", s_ans);
}

static void test_reader_during_rebuild(void) {
    printf("[-] 13.4 a read and a report while the tick rebuilds after a save see the saved list\n");
    reset_reporter();
    load("{\"devices\": [{\"id\": \"1\", \"stateSource\": \"ha\"}]}", 5100000);
    cJSON_Delete(s_root);
    s_root = cJSON_Parse("{\"devices\": [{\"id\": \"1\", \"stateSource\": \"ha\"},"
                         " {\"id\": \"8\", \"stateSource\": \"ha\"}]}");
    device_state_config_changed(); /* the save */
    s_reader_armed = 1;
    device_state_tick();           /* its rebuild lets the other thread in at the snapshot */
    CHECK(s_reader_armed == 0, "the read and the report came while the tick was rebuilding");
    CHECK(s_mid_entries == 1, "the read lists device 8 of the saved list (%d entries)", s_mid_entries);
    CHECK(s_mid_code == 200 && strstr(s_mid_ans, "\"accepted\":1,\"rejected\":[]"),
          "the report for device 8, just given the ha source, is taken (%d %s)", s_mid_code, s_mid_ans);
    CHECK(ent("8") != NULL, "and the table keeps the saved list after the tick");
    reset_reporter();
}

static void test_report_rejections(void) {
    printf("[-] 13.4 entry rejections and whole-report refusals\n");
    reset_reporter();
    load(DEVS4, 4000000);
    char longin[80], longapp[48], okin[80], okapp[48];
    memset(longin, 'i', 64); longin[64] = '\0';
    memset(okin, 'i', 63); okin[63] = '\0';
    memset(longapp, 'a', 33); longapp[33] = '\0';
    memset(okapp, 'a', 32); okapp[32] = '\0';
    char states[4096];
    snprintf(states, sizeof(states),
             "[{\"device\": \"99\", \"available\": true, \"power\": \"on\"},"
             " {\"device\": \"3\", \"available\": true, \"power\": \"on\"},"
             " {\"device\": \"4\", \"available\": true, \"power\": \"on\"},"
             " {\"device\": \"6\", \"available\": true, \"power\": \"on\"},"
             " {\"device\": \"1\", \"available\": true, \"power\": \"on\", \"input\": \"%s\", \"app\": \"%s\", \"volume\": 1, \"level\": 0},"
             " {\"device\": \"2\", \"available\": true, \"power\": \"on\", \"input\": \"%s\"}]",
             okin, okapp, longin);
    int c = rep(1, 1, states, 4000000);
    CHECK(c == 200 && strstr(s_ans, "\"accepted\":1") &&
          strstr(s_ans, "{\"device\":\"99\",\"error\":\"device does not exist\"}") &&
          strstr(s_ans, "{\"device\":\"3\",\"error\":\"state source is probe\"}") &&
          strstr(s_ans, "{\"device\":\"4\",\"error\":\"state source is assumed\"}") &&
          strstr(s_ans, "{\"device\":\"6\",\"error\":\"state source is plugin\"}") &&
          strstr(s_ans, "{\"device\":\"2\",\"error\":\"input must be a name of 1 to 63 bytes, or null\"}"),
          "unknown device, another source, a 64-byte input: rejected, the rest applied (%s)", s_ans);
    CHECK(ent("1")->power == DS_P_ON && strlen(ent("1")->rep.input) == 63 && strlen(ent("1")->rep.app) == 32 &&
          ent("1")->rep.volume == 1 && ent("1")->rep.level == 0, "63-byte input, 32-byte app, volume 1 and level 0 taken");
    static const char *const bad[][2] = {
        { "\"available\": true, \"power\": \"on\", \"volume\": 1.01", "volume must be from 0 to 1, or null" },
        { "\"available\": true, \"power\": \"on\", \"volume\": -0.01", "volume must be from 0 to 1, or null" },
        { "\"available\": true, \"power\": \"on\", \"volume\": \"0.5\"", "volume must be from 0 to 1, or null" },
        { "\"available\": true, \"power\": \"on\", \"level\": 1.5", "level must be from 0 to 1, or null" },
        { "\"available\": true, \"power\": \"on\", \"color_temp\": 2700", "color_temp must be from 0 to 1, or null" },
        { "\"available\": true, \"power\": \"on\", \"hue\": -0.1", "hue must be from 0 to 1, or null" },
        { "\"available\": true, \"power\": \"on\", \"mode\": \"\"", "mode must be a string of 1 to 31 bytes, or null" },
        { "\"available\": true, \"power\": \"on\", \"mode\": 1", "mode must be a string of 1 to 31 bytes, or null" },
        { "\"available\": true, \"power\": \"on\", \"fan_mode\": \"12345678901234567890123456789012\"", "fan_mode must be a string of 1 to 31 bytes, or null" },
        { "\"available\": true, \"power\": \"on\", \"fan_mode\": \"a\\nb\"", "fan_mode must be UTF-8 text without control characters" },
        { "\"available\": true, \"power\": \"on\", \"temperature\": \"21\"", "temperature must be from -999 to 9999, or null" },
        { "\"available\": true, \"power\": \"on\", \"temperature\": -999.1", "temperature must be from -999 to 9999, or null" },
        { "\"available\": true, \"power\": \"on\", \"temperature\": 9999.1", "temperature must be from -999 to 9999, or null" },
        { "\"available\": true, \"power\": \"on\", \"muted\": \"yes\"", "muted must be true, false or null" },
        { "\"available\": true, \"power\": \"on\", \"playing\": \"stopped\"", "playing must be playing, paused, idle or null" },
        { "\"available\": true, \"power\": \"on\", \"app\": \"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\"", "app must be a string of at most 32 bytes, or null" },
        { "\"available\": true, \"power\": \"on\", \"app\": 5", "app must be a string of at most 32 bytes, or null" },
        { "\"available\": true, \"power\": \"on\", \"input\": \"\"", "input must be a name of 1 to 63 bytes, or null" },
        { "\"available\": true, \"power\": \"on\", \"input\": 2", "input must be a name of 1 to 63 bytes, or null" },
        { "\"available\": true, \"power\": \"standby\"", "power must be on, off or unknown" },
        { "\"available\": true", "power must be on, off or unknown" },
        { "\"power\": \"on\"", "available must be true or false" },
        { "\"available\": \"true\", \"power\": \"on\"", "available must be true or false" },
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        char st[512];
        snprintf(st, sizeof(st), "[{\"device\": \"1\", %s}]", bad[i][0]);
        c = rep(1, 2 + (long long)i, st, 4001000 + 1000 * (long long)i);
        char want[200];
        snprintf(want, sizeof(want), "\"rejected\":[{\"device\":\"1\",\"error\":\"%s\"}]", bad[i][1]);
        CHECK(c == 200 && strstr(s_ans, want) && strstr(s_ans, "\"accepted\":0"), "{%s}: rejected (%s)", bad[i][0], s_ans);
    }
    CHECK(rep(1, 100, "[{\"device\": \"1\", \"available\": true, \"power\": \"on\", \"volume\": null, \"muted\": null,"
                      " \"playing\": null, \"app\": null, \"input\": null, \"level\": null}]", 4100000) == 200 &&
          strstr(s_ans, "\"accepted\":1") && ent("1")->rep.set == 0, "every display field and input may be null");
    CHECK(rep(1, 101, "[{\"device\": \"1\", \"available\": true, \"power\": \"on\", \"volume\": -0.0}]", 4102000) == 200 &&
          !signbit(ent("1")->rep.volume) && strcmp(field_str("1", "volume"), "0") == 0, "a volume of -0 is stored and listed as 0");

    printf("[-] whole report refusals\n");
    long long t = 4200000;
    c = rep_at(NULL, t);
    CHECK(c == 400 && strstr(s_ans, "not valid JSON"), "not JSON: 400 (%s)", s_ans);
    c = rep_at("[1, 2]", t);
    CHECK(c == 400 && strstr(s_ans, "not valid JSON"), "not an object: 400 (%s)", s_ans);
    c = rep_at("{\"session\": 1, \"seq\": 1, \"states\": []}", t);
    CHECK(c == 400 && strstr(s_ans, "reporter required"), "no reporter: 400 (%s)", s_ans);
    c = rep_at("{\"reporter\": \"roku\", \"session\": 1, \"seq\": 1, \"states\": []}", t);
    CHECK(c == 400 && strcmp(s_ans, "{\"ok\":false,\"error\":\"plugins report through the plugin protocol\"}") == 0,
          "a reporter other than ha: 400 naming the plugin protocol (%s)", s_ans);
    c = rep_at("{\"reporter\": \"ha\", \"session\": 1, \"seq\": 1000}", t);
    CHECK(c == 400 && strstr(s_ans, "states must be an array"), "no states: 400 (%s)", s_ans);
    c = rep(1, 1000, "{}", t);
    CHECK(c == 400 && strstr(s_ans, "states must be an array"), "states not an array: 400");
    c = rep(1, 1000, "[5]", t);
    CHECK(c == 400 && strstr(s_ans, "states[0] needs a device id"), "an entry that is not an object: 400 (%s)", s_ans);
    c = rep(1, 1000, "[{\"device\": 1, \"available\": true, \"power\": \"on\"}]", t);
    CHECK(c == 400 && strstr(s_ans, "states[0] needs a device id"), "a device that is not a string: 400 (%s)", s_ans);
    c = rep(1, 1000, "[{\"device\": \"1\", \"available\": true, \"power\": \"on\"}, {\"device\": \"1\", \"available\": false, \"power\": \"off\"}]", t);
    CHECK(c == 400 && strstr(s_ans, "device 1 is named twice"), "a device named twice: 400 (%s)", s_ans);
    char many[8192];
    size_t len = (size_t)snprintf(many, sizeof(many), "[");
    for (int i = 0; i <= DS_MAX; i++)
        len += (size_t)snprintf(many + len, sizeof(many) - len, "%s{\"device\": \"d%d\", \"available\": true, \"power\": \"on\"}",
                                i ? "," : "", i);
    snprintf(many + len, sizeof(many) - len, "]");
    c = rep(1, 1000, many, t);
    CHECK(c == 400 && strstr(s_ans, "more entries than the Hub's device limit (96)"),
          "%d entries, one more than the device limit (MAX_IR_DEVICES): 400 (%s)", DS_MAX + 1, s_ans);
    {
        /* exactly the limit is no whole-report refusal (each entry is then a device that does not exist) */
        char exact[8192];
        size_t l2 = (size_t)snprintf(exact, sizeof(exact), "[");
        for (int i = 0; i < DS_MAX; i++)
            l2 += (size_t)snprintf(exact + l2, sizeof(exact) - l2, "%s{\"device\": \"d%d\", \"available\": true, \"power\": \"on\"}",
                                   i ? "," : "", i);
        snprintf(exact + l2, sizeof(exact) - l2, "]");
        c = rep(1, 1000, exact, t);
        CHECK(c == 200 && strstr(s_ans, "\"accepted\":0"), "%d entries: taken, each checked (%d)", DS_MAX, c);
    }
    CHECK(g_rep_ha.seq == 1000, "the refused reports changed nothing (seq %lld)", g_rep_ha.seq);

    printf("[-] 403: reporter ha from a sender that is not the bridge\n");
    s_have_instance = 1;
    s_bridge_ok = 0;
    c = rep(1, 1001, "[]", t + 5000);
    CHECK(c == 403 && strcmp(s_ans, "{\"ok\":false,\"error\":\"reporter ha is the Home Assistant bridge\"}") == 0 &&
          s_bridge_sender == 7, "the sender is asked about, not the bridge: 403 (%s)", s_ans);
    CHECK(g_rep_ha.seq == 1000, "and nothing changed");
    s_bridge_ok = 1;
    c = rep(1, 1001, "[]", t + 6000);
    CHECK(c == 200, "the bridge: accepted");
    s_have_instance = 0;
    CHECK(ha_bridge_report_sender_ok(DEVICE_STATE_SENDER_REST) && ha_bridge_report_sender_ok(DEVICE_STATE_SENDER_MQTT) &&
          ha_bridge_report_sender_ok(3), "with no instance stored every sender may report as ha");
    s_have_instance = 1;
    s_bridge_ok = 1;
    CHECK(!ha_bridge_report_sender_ok(DEVICE_STATE_SENDER_REST) && !ha_bridge_report_sender_ok(DEVICE_STATE_SENDER_MQTT),
          "with an instance stored REST and MQTT may not report as ha");
    CHECK(ha_bridge_report_sender_ok(7), "the bridge's own connection may");
    s_client_gen = 6;
    CHECK(!ha_bridge_report_sender_ok(7), "the bridge's socket number with another generation (closed and reused) may not");
    s_client_gen = 5;
    s_have_instance = 0;
}

/* A reported input after a save of the device's list (13.4): a respelling is not a change of
 * value (since stays), a name the list lost is (input null, since moves); a read right after the
 * save (GET, the snapshot, the MQTT list) already sees the new list, before any tick */
#define FOLLOW_DEV(a, b) "{\"devices\": [{\"id\": \"1\", \"stateSource\": \"ha\", \"commands\": [" \
    "{\"id\": \"c1\", \"name\": \"InputHdmi1\"}, {\"id\": \"c2\", \"name\": \"InputTv\"}], \"inputs\": [" \
    "{\"name\": \"" a "\", \"command\": \"InputHdmi1\"}, {\"name\": \"" b "\", \"command\": \"InputTv\"}]}]}"

static void test_input_follow_list(void) {
    printf("[-] 13.4 a reported input follows the device's list\n");
    reset_reporter();
    long long now = 95000000;
    load(FOLLOW_DEV("HDMI 1", "TV"), now);
    take(now, WALL);
    CHECK(rep(200, 1, "[{\"device\": \"1\", \"available\": true, \"power\": \"on\", \"input\": \"HDMI 1\"}]", now) == 200 &&
          strcmp(ent("1")->rep.input, "HDMI 1") == 0 && ent("1")->since_ms == now, "HDMI 1 reported (%s)", s_ans);
    take(now, WALL);
    load(FOLLOW_DEV("Hdmi 1", "TV"), now + 5000);
    CHECK(strcmp(ent("1")->rep.input, "Hdmi 1") == 0 && ent("1")->dirty, "a list that spells it otherwise: given out as the list spells it, in the next event");
    CHECK(ent("1")->since_ms == now, "a respelling is no change of value: since stays (%lld, was %lld)", ent("1")->since_ms, now);
    take(now + 5000, WALL);
    /* a save that drops the name, read before the main loop's tick */
    cJSON_Delete(s_root);
    s_root = cJSON_Parse(FOLLOW_DEV("HDMI One", "TV"));
    device_state_config_changed();
    cJSON *arr = device_state_entries("1");
    const cJSON *o = cJSON_GetArrayItem(arr, 0);
    CHECK(o && cJSON_IsNull(cJSON_GetObjectItem(o, "input")) && strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(o, "power")), "on") == 0,
          "a read right after a save that dropped the name: input null, the rest kept, before any tick");
    cJSON_Delete(arr);
    CHECK(ent("1")->since_ms != now, "a name the list lost is a change of value: since moves");
    reset_reporter();
}

/* A reported input not in the device's list (13.4, option B of #549): the entry is applied with
 * input null, its power and display fields kept, and the answer names the device in
 * inputs_dropped (left out when nothing was dropped); an input null after a name moves since */
static void test_input_dropped(void) {
    printf("[-] 13.4 a reported input not in the list is dropped, the entry applied\n");
    reset_reporter();
    long long now = 96000000;
    load(FOLLOW_DEV("HDMI 1", "TV"), now);
    take(now, WALL);
    CHECK(rep(300, 1, "[{\"device\": \"1\", \"available\": true, \"power\": \"on\", \"input\": \"HDMI 1\"}]", now) == 200 &&
          strstr(s_ans, "inputs_dropped") == NULL, "a name of the list: taken, no inputs_dropped (%s)", s_ans);
    take(now, WALL);
    now += 2000;
    CHECK(rep(300, 2, "[{\"device\": \"1\", \"available\": true, \"power\": \"on\", \"input\": \"HDMI 9\", \"volume\": 0.5}]", now) == 200,
          "a name not in the list: 200 (%s)", s_ans);
    cJSON *a = cJSON_Parse(s_ans);
    const cJSON *d = cJSON_GetObjectItem(a, "inputs_dropped");
    const cJSON *d0 = cJSON_GetArrayItem(d, 0);
    CHECK(cJSON_GetObjectItem(a, "accepted")->valueint == 1 && cJSON_GetArraySize(cJSON_GetObjectItem(a, "rejected")) == 0 &&
          cJSON_GetArraySize(d) == 1 && strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(d0, "device")), "1") == 0 &&
          strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(d0, "error")), "input is not one of the device's inputs") == 0,
          "accepted, not rejected, named in inputs_dropped (%s)", s_ans);
    cJSON_Delete(a);
    ds_entry_t *e = ent("1");
    CHECK(e->available && e->power == DS_P_ON && !(e->rep.set & DS_F_INPUT) && e->rep.input[0] == '\0' &&
          (e->rep.set & DS_F_VOLUME) && e->rep.volume == 0.5, "applied with input null, power and volume kept");
    CHECK(e->since_ms == now && e->dirty, "the input went from HDMI 1 to null: since moves, in the next event");
    reset_reporter();
}

static void test_report_media(void) {
    printf("[-] 13.4 media metadata fields (device_state_media)\n");
    reset_reporter();
    long long now = 97000000;
    load(DEVS4, now);
    take(now, WALL);
    now += 1000;
    char ok127[128], bad128[129];
    memset(ok127, 't', 127); ok127[127] = '\0';
    memset(bad128, 't', 128); bad128[128] = '\0';
    char st[1024];
    snprintf(st, sizeof(st),
             "[{\"device\": \"1\", \"available\": true, \"power\": \"on\", \"playing\": \"playing\","
             " \"title\": \"%s\", \"artist\": \"Caf\\u00e9 Artist\", \"album\": \"Live\","
             " \"elapsed\": 42, \"duration\": 2147483647}]", ok127);
    int c = rep(500, 1, st, now);
    CHECK(c == 200 && strcmp(s_ans, "{\"ok\":true,\"accepted\":1,\"rejected\":[]}") == 0,
          "valid media fields including 127-byte title and INT32_MAX duration (%s)", s_ans);
    ds_entry_t *e = ent("1");
    CHECK(e && e->media && (e->rep.set & (DS_F_TITLE | DS_F_ARTIST | DS_F_ALBUM | DS_F_ELAPSED | DS_F_DURATION)) ==
          (DS_F_TITLE | DS_F_ARTIST | DS_F_ALBUM | DS_F_ELAPSED | DS_F_DURATION) &&
          strlen(e->media->title) == 127 && strcmp(e->media->artist, "Caf\xc3\xa9 Artist") == 0 &&
          strcmp(e->media->album, "Live") == 0 && e->rep.elapsed == 42 && e->rep.duration == 2147483647,
          "all five media fields stored");
    cJSON *o = one("1", now, WALL);
    CHECK(cJSON_GetNumberValue(cJSON_GetObjectItem(o, "elapsed")) == 42 &&
          cJSON_GetNumberValue(cJSON_GetObjectItem(o, "elapsedAt")) == (double)WALL * 1000.0 &&
          cJSON_GetNumberValue(cJSON_GetObjectItem(o, "duration")) == 2147483647,
          "entry_json emits elapsed, elapsedAt and duration");
    cJSON_Delete(o);
    o = one("1", now, 0);
    CHECK(cJSON_IsNull(cJSON_GetObjectItem(o, "elapsedAt")), "elapsedAt is null when Hub clock unset");
    cJSON_Delete(o);
    const char *ev = take(now, WALL);
    CHECK(strstr(ev, "\"duration\":2147483647") && strstr(ev, "\"album\":\"Live\"") &&
          strstr(ev, "\"elapsedAt\":"),
          "event prints duration as plain integer digits and elapsedAt (%s)", ev);
    long long since0 = e->since_ms;

    /* changing each media field emits an event without moving since (rule 8) */
    now += 2000;
    CHECK(rep(500, 2, "[{\"device\": \"1\", \"available\": true, \"power\": \"on\", \"playing\": \"playing\","
                      " \"title\": \"Song 2\", \"artist\": \"Caf\\u00e9 Artist\", \"album\": \"Live\","
                      " \"elapsed\": 42, \"duration\": 2147483647}]", now) == 200 &&
          e->dirty && e->since_ms == since0, "title change marks dirty without moving since");
    take(now, WALL);

    now += 2000;
    CHECK(rep(500, 3, "[{\"device\": \"1\", \"available\": true, \"power\": \"on\", \"playing\": \"playing\","
                      " \"title\": \"Song 2\", \"artist\": \"Other\", \"album\": \"Live\","
                      " \"elapsed\": 42, \"duration\": 2147483647}]", now) == 200 &&
          e->dirty && e->since_ms == since0, "artist change marks dirty without moving since");
    take(now, WALL);

    now += 2000;
    CHECK(rep(500, 4, "[{\"device\": \"1\", \"available\": true, \"power\": \"on\", \"playing\": \"playing\","
                      " \"title\": \"Song 2\", \"artist\": \"Other\", \"album\": \"Album 2\","
                      " \"elapsed\": 42, \"duration\": 2147483647}]", now) == 200 &&
          e->dirty && e->since_ms == since0, "album change marks dirty without moving since");
    take(now, WALL);

    now += 2000;
    CHECK(rep(500, 5, "[{\"device\": \"1\", \"available\": true, \"power\": \"on\", \"playing\": \"playing\","
                      " \"title\": \"Song 2\", \"artist\": \"Other\", \"album\": \"Album 2\","
                      " \"elapsed\": 99, \"duration\": 2147483647}]", now) == 200 &&
          e->dirty && e->since_ms == since0, "elapsed jump > 2 s marks dirty without moving since");
    take(now, WALL);

    /* smooth elapsed progression while playing emits NO event, updates GET and elapsedAt */
    now += 1000;
    CHECK(rep(500, 6, "[{\"device\": \"1\", \"available\": true, \"power\": \"on\", \"playing\": \"playing\","
                      " \"title\": \"Song 2\", \"artist\": \"Other\", \"album\": \"Album 2\","
                      " \"elapsed\": 100, \"duration\": 2147483647}]", now) == 200 &&
          !e->dirty && e->rep.elapsed == 100, "smooth elapsed +1s leaves entry clean");
    CHECK(strcmp(take(now, WALL + 1), "") == 0, "smooth elapsed emits no event");
    o = one("1", now, WALL + 1);
    CHECK(cJSON_GetNumberValue(cJSON_GetObjectItem(o, "elapsed")) == 100 &&
          cJSON_GetNumberValue(cJSON_GetObjectItem(o, "elapsedAt")) == (double)(WALL + 1) * 1000.0,
          "GET sees updated elapsed and elapsedAt");
    cJSON_Delete(o);

    /* reload keeps media ownership intact */
    load(DEVS4, now);
    e = ent("1");
    CHECK(e && e->media && strcmp(e->media->title, "Song 2") == 0 && e->rep.elapsed == 100,
          "reload preserves media pointer and elapsed");

    /* stall correction (> 2 s drift from extrapolated playing position) emits event */
    now += 5000;
    CHECK(rep(500, 7, "[{\"device\": \"1\", \"available\": true, \"power\": \"on\", \"playing\": \"playing\","
                      " \"title\": \"Song 2\", \"artist\": \"Other\", \"album\": \"Album 2\","
                      " \"elapsed\": 100, \"duration\": 2147483647}]", now) == 200 &&
          e->dirty, "stall > 2 s behind extrapolated position marks dirty");
    take(now, WALL + 6);

    /* paused steady elapsed sends no event */
    now += 2000;
    CHECK(rep(500, 8, "[{\"device\": \"1\", \"available\": true, \"power\": \"on\", \"playing\": \"paused\","
                      " \"title\": \"Song 2\", \"artist\": \"Other\", \"album\": \"Album 2\","
                      " \"elapsed\": 100, \"duration\": 2147483647}]", now) == 200 &&
          e->dirty, "playing -> paused marks dirty");
    take(now, WALL + 8);
    now += 5000;
    CHECK(rep(500, 9, "[{\"device\": \"1\", \"available\": true, \"power\": \"on\", \"playing\": \"paused\","
                      " \"title\": \"Song 2\", \"artist\": \"Other\", \"album\": \"Album 2\","
                      " \"elapsed\": 100, \"duration\": 2147483647}]", now) == 200 &&
          !e->dirty, "paused steady elapsed leaves entry clean");

    now += 2000;
    CHECK(rep(500, 10, "[{\"device\": \"1\", \"available\": true, \"power\": \"on\", \"playing\": \"playing\","
                      " \"title\": \"Song 2\", \"artist\": \"Other\", \"album\": \"Album 2\","
                      " \"elapsed\": 99, \"duration\": 120}]", now) == 200 &&
          e->dirty && e->since_ms == since0, "duration change marks dirty without moving since");
    take(now, WALL + 15);

    /* -0.0 elapsed, elapsed with duration null, and elapsed > duration are allowed */
    now += 2000;
    CHECK(rep(500, 11, "[{\"device\": \"1\", \"available\": true, \"power\": \"on\","
                      " \"elapsed\": -0.0, \"duration\": null}]", now) == 200 &&
          e->rep.elapsed == 0 && !(e->rep.set & DS_F_DURATION) && !(e->rep.set & DS_F_TITLE) && !e->media,
          "elapsed -0.0 -> 0, null duration allowed, omitted title cleared and media freed");
    now += 2000;
    CHECK(rep(500, 12, "[{\"device\": \"1\", \"available\": true, \"power\": \"on\","
                      " \"elapsed\": 121, \"duration\": 120}]", now) == 200 &&
          e->rep.elapsed == 121 && e->rep.duration == 120,
          "elapsed > duration allowed");
    /* rule 3 clears media fields */
    ds_tick_locked(now + DS_REPORT_STALE_MS);
    CHECK(is_unknown("1") && !(e->rep.set & (DS_F_TITLE | DS_F_ARTIST | DS_F_ALBUM | DS_F_ELAPSED | DS_F_DURATION)) &&
          !e->media && e->elapsed_ms == 0,
          "90 s expiry clears all media fields, frees media and clears elapsed_ms");
    o = one("1", now + DS_REPORT_STALE_MS, WALL + 20);
    CHECK(cJSON_IsNull(cJSON_GetObjectItem(o, "elapsedAt")), "elapsedAt null after expiry");
    cJSON_Delete(o);

    /* rejections */
    now += DS_REPORT_STALE_MS + 1000;
    static const char *const bad_media[][2] = {
        { "\"title\": \"Caf\xc3\"", "title must be UTF-8 text without control characters" },
        { "\"artist\": \"\xc2\x85\"", "artist must be UTF-8 text without control characters" },
        { "\"album\": \"a\\u0001b\"", "album must be UTF-8 text without control characters" },
        { "\"title\": 5", "title must be a string of at most 127 bytes, or null" },
        { "\"artist\": true", "artist must be a string of at most 127 bytes, or null" },
        { "\"album\": []", "album must be a string of at most 127 bytes, or null" },
        { "\"elapsed\": -1", "elapsed must be an integer from 0 to 2147483647, or null" },
        { "\"elapsed\": 12.5", "elapsed must be an integer from 0 to 2147483647, or null" },
        { "\"elapsed\": 2147483648", "elapsed must be an integer from 0 to 2147483647, or null" },
        { "\"elapsed\": \"10\"", "elapsed must be an integer from 0 to 2147483647, or null" },
        { "\"duration\": -1", "duration must be an integer from 0 to 2147483647, or null" },
        { "\"duration\": 1.5", "duration must be an integer from 0 to 2147483647, or null" },
        { "\"duration\": 2147483648", "duration must be an integer from 0 to 2147483647, or null" },
        { "\"duration\": \"120\"", "duration must be an integer from 0 to 2147483647, or null" },
    };
    long long seq = 1;
    for (size_t i = 0; i < sizeof(bad_media) / sizeof(bad_media[0]); i++) {
        char buf[512];
        snprintf(buf, sizeof(buf), "[{\"device\": \"1\", \"available\": true, \"power\": \"on\", %s}]", bad_media[i][0]);
        c = rep(501, seq++, buf, now);
        char want[200];
        snprintf(want, sizeof(want), "\"rejected\":[{\"device\":\"1\",\"error\":\"%s\"}]", bad_media[i][1]);
        CHECK(c == 200 && strstr(s_ans, want) && strstr(s_ans, "\"accepted\":0"),
              "media reject %u (%s)", (unsigned)i, s_ans);
        now += 1000;
    }
    char len_buf[512];
    static const char *const len_fields[] = { "title", "artist", "album" };
    for (int i = 0; i < 3; i++) {
        snprintf(len_buf, sizeof(len_buf),
                 "[{\"device\": \"1\", \"available\": true, \"power\": \"on\", \"%s\": \"%s\"}]",
                 len_fields[i], bad128);
        c = rep(501, seq++, len_buf, now);
        char want[200];
        snprintf(want, sizeof(want), "\"error\":\"%s must be a string of at most 127 bytes, or null\"", len_fields[i]);
        CHECK(c == 200 && strstr(s_ans, want), "128-byte %s rejected (%s)", len_fields[i], s_ans);
        now += 1000;
    }

    /* probe entry never exposes media fields */
    o = one("3", now, WALL);
    CHECK(!cJSON_GetObjectItem(o, "title") && !cJSON_GetObjectItem(o, "artist") &&
          !cJSON_GetObjectItem(o, "album") && !cJSON_GetObjectItem(o, "elapsed") &&
          !cJSON_GetObjectItem(o, "duration"), "probe entry omits media fields");
    cJSON_Delete(o);

    /* plugin state datagram accepts media fields too */
    cJSON *ans = NULL;
    cJSON *pr = cJSON_Parse("{\"reporter\":\"roku\",\"session\":1,\"seq\":1,"
                            "\"states\":[{\"device\":\"6\",\"available\":true,\"power\":\"on\","
                            "\"playing\":\"playing\",\"title\":\"Ep 1\",\"artist\":\"Cast\","
                            "\"album\":\"Season 1\",\"elapsed\":15,\"duration\":1800}]}");
    CHECK(ds_report(pr, DEVICE_STATE_SENDER_PLUGIN, now, &ans) == 200 &&
          cJSON_GetObjectItemCaseSensitive(ans, "accepted")->valueint == 1,
          "plugin report accepts media fields");
    cJSON_Delete(ans);
    cJSON_Delete(pr);
    CHECK(strcmp(field_str("6", "title"), "Ep 1") == 0 && strcmp(field_str("6", "artist"), "Cast") == 0 &&
          strcmp(field_str("6", "album"), "Season 1") == 0 && strcmp(field_str("6", "elapsed"), "15") == 0 &&
          strcmp(field_str("6", "duration"), "1800") == 0, "plugin media fields read back");
    /* removing devices frees any heap media allocations */
    load("{\"devices\":[]}", now + 1000);
    reset_reporter();
}

static void test_plugin_reports(void) {
    printf("[-] 13.4 / 1.5 plugin state reports\n");
    long long now = 90000000;
    load("{\"devices\":[{\"id\":\"21\",\"plugin\":\"roku-ecp\",\"stateSource\":\"plugin\"},"
         "{\"id\":\"22\",\"plugin\":\"android-tv\",\"stateSource\":\"plugin\"}]}", now);

    /* Non-plugin sender rejects plugin reporter */
    cJSON *ans = NULL;
    cJSON *r = cJSON_Parse("{\"reporter\":\"roku-ecp\",\"session\":100,\"seq\":1,\"states\":[{\"device\":\"21\",\"available\":true,\"power\":\"on\"}]}");
    CHECK(ds_report(r, DEVICE_STATE_SENDER_REST, now, &ans) == 400, "REST rejects plugin reporter");
    cJSON_Delete(ans);
    cJSON_Delete(r);

    /* Plugin sender rejects reporter ha */
    r = cJSON_Parse("{\"reporter\":\"ha\",\"session\":100,\"seq\":1,\"states\":[]}");
    CHECK(ds_report(r, DEVICE_STATE_SENDER_PLUGIN, now, &ans) == 400, "plugin sender rejects reporter ha");
    cJSON_Delete(ans);
    cJSON_Delete(r);

    /* Valid plugin report applies to own device, rejects other plugin's device */
    r = cJSON_Parse("{\"reporter\":\"roku-ecp\",\"session\":100,\"seq\":1,"
                    "\"states\":[{\"device\":\"21\",\"available\":true,\"power\":\"on\",\"input\":\"HDMI 1\",\"volume\":0.4},"
                    "{\"device\":\"22\",\"available\":true,\"power\":\"on\"}]}");
    CHECK(ds_report(r, DEVICE_STATE_SENDER_PLUGIN, now, &ans) == 200, "plugin report accepted");
    CHECK(cJSON_GetObjectItemCaseSensitive(ans, "accepted")->valueint == 1, "only own plugin device accepted");
    CHECK(cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(ans, "rejected")) == 1, "other plugin device rejected");
    cJSON_Delete(ans);
    cJSON_Delete(r);
    CHECK(find_entry("21")->power == DS_P_ON && strcmp(find_entry("21")->rep.input, "HDMI 1") == 0,
          "plugin device 21 updated to on / HDMI 1");
    CHECK(find_entry("22")->power == DS_P_UNKNOWN, "device 22 stayed unknown");

    /* Rate limit (429) and seq order (409) */
    r = cJSON_Parse("{\"reporter\":\"roku-ecp\",\"session\":100,\"seq\":2,\"states\":[]}");
    CHECK(ds_report(r, DEVICE_STATE_SENDER_PLUGIN, now + 500, &ans) == 429, "plugin report rate limited within 1 s");
    cJSON_Delete(ans);
    CHECK(ds_report(r, DEVICE_STATE_SENDER_PLUGIN, now + 1500, &ans) == 200, "empty states accepted after 1 s");
    cJSON_Delete(ans);
    cJSON_Delete(r);
    CHECK(find_entry("21")->power == DS_P_UNKNOWN && !find_entry("21")->available,
          "omitted device goes unknown (rule 1)");

    r = cJSON_Parse("{\"reporter\":\"roku-ecp\",\"session\":100,\"seq\":2,\"states\":[]}");
    CHECK(ds_report(r, DEVICE_STATE_SENDER_PLUGIN, now + 3000, &ans) == 409, "same seq refused with 409");
    cJSON_Delete(ans);
    cJSON_Delete(r);

    /* 90 s expiry */
    r = cJSON_Parse("{\"reporter\":\"roku-ecp\",\"session\":100,\"seq\":3,\"states\":[{\"device\":\"21\",\"available\":true,\"power\":\"on\"}]}");
    CHECK(ds_report(r, DEVICE_STATE_SENDER_PLUGIN, now + 4000, &ans) == 200, "device 21 back on");
    cJSON_Delete(ans);
    cJSON_Delete(r);
    ds_tick_locked(now + 4000 + DS_REPORT_STALE_MS);
    CHECK(find_entry("21")->power == DS_P_UNKNOWN && !find_entry("21")->available,
          "plugin device expires to unknown after 90 s");

    /* the note for the plugins' events: whose own report is all that changed */
    static const char *const words[] = { "on", "off" };
    now += 10 * DS_REPORT_STALE_MS;
    load("{\"devices\":[{\"id\":\"23\",\"plugin\":\"roku-ecp\",\"stateSource\":\"plugin\"}]}", now);
    for (int i = 0; i < 2; i++) {
        char body[200];
        snprintf(body, sizeof(body), "{\"reporter\":\"roku-ecp\",\"session\":101,\"seq\":%d,"
                 "\"states\":[{\"device\":\"23\",\"available\":true,\"power\":\"%s\"}]}", i + 1, words[i]);
        r = cJSON_Parse(body);
        CHECK(ds_report(r, DEVICE_STATE_SENDER_PLUGIN, now + i * 2000, &ans) == 200, "report %d", i + 1);
        cJSON_Delete(ans);
        cJSON_Delete(r);
        take(now + i * 2000, WALL);
        if (i == 0) CHECK(strstr(s_ev, "\"power\":\"on\"") && !strstr(s_ev, HUB_EVENT_NOTE),
                          "the Hub's change and the report in one event: no note (%s)", s_ev);
        else CHECK(strstr(s_ev, "\"power\":\"off\"") && strstr(s_ev, "\"" HUB_EVENT_NOTE "\":{\"own\":{\"23\":\"roku-ecp\"}}"),
                   "only the report: the note names the plugin (%s)", s_ev);
    }
    ds_tick_locked(now + 2000 + DS_REPORT_STALE_MS);
    take(now + 2000 + DS_REPORT_STALE_MS, WALL);
    CHECK(strstr(s_ev, "unknown") && !strstr(s_ev, HUB_EVENT_NOTE), "90 s without a report: the Hub's change (%s)", s_ev);
}

/* 13.4 "commands": the state of single commands of a device (a room's lights behind one Home
 * Assistant device), kept with the entry, listed with it and written for hub_rf */
static int ncmd_all(void) {
    int n = 0;
    for (int i = 0; i < g_n; i++) n += g_ent[i].cmds ? g_ent[i].cmds->n : 0;
    return n;
}

static const ds_cmd_t *cmd_of(const char *dev, const char *name) {
    ds_entry_t *e = ent(dev);
    for (int i = 0; e && e->cmds && i < e->cmds->n; i++)
        if (strcmp(e->cmds->c[i].name, name) == 0) return &e->cmds->c[i];
    return NULL;
}
static int cmd_power(const char *dev, const char *name) { const ds_cmd_t *c = cmd_of(dev, name); return c ? c->power : -1; }
static int cmd_level(const char *dev, const char *name) { const ds_cmd_t *c = cmd_of(dev, name); return c ? c->level : -2; }

static void test_report_commands(void) {
    printf("[-] 13.4 commands: the state of single commands of a device\n");
    reset_reporter();
    load(DEVS4, 2000000);
    int c = rep(1, 1, "[{\"device\": \"1\", \"available\": true, \"power\": \"on\", \"commands\": "
                      "{\"Sufit 1\": \"on\", \"Sufit 2\": \"off\", \"Kinkiet\": {\"power\": \"on\", \"level\": 0.45},"
                      " \"Lampa\": {\"power\": \"unknown\", \"level\": 0.5}}}]", 2000000);
    CHECK(c == 200 && strstr(s_ans, "\"accepted\":1"), "a report with commands is accepted (%d %s)", c, s_ans);
    CHECK(ncmd_all() == 4, "four command states kept (%d)", ncmd_all());
    CHECK(cmd_power("1", "Sufit 1") == DS_P_ON && cmd_power("1", "Sufit 2") == DS_P_OFF, "on and off as strings");
    CHECK(cmd_power("1", "Kinkiet") == DS_P_ON && cmd_level("1", "Kinkiet") == 45, "an object with power and level (45 %%)");
    CHECK(cmd_power("1", "Lampa") == DS_P_UNKNOWN && cmd_level("1", "Lampa") == -1, "unknown keeps no level");
    CHECK(g_cmd_dirty && ent("1")->dirty, "the state file and the next event are due");

    cJSON *o = one("1", 2000000, WALL);
    const cJSON *jc = cJSON_GetObjectItem(o, "commands");
    const cJSON *jk = cJSON_GetObjectItem(jc, "Kinkiet");
    CHECK(cJSON_IsObject(jc) && cJSON_GetArraySize(jc) == 4, "the entry lists them under commands");
    CHECK(jk && strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(jk, "power")), "on") == 0 &&
          fabs(cJSON_GetObjectItem(jk, "level")->valuedouble - 0.45) < 1e-9, "with power and level 0..1");
    cJSON_Delete(o);
    o = one("2", 2000000, WALL);
    CHECK(!cJSON_GetObjectItem(o, "commands"), "a device without command states has no commands field");
    cJSON_Delete(o);

    char *text = ds_cmd_file_text_locked();
    CHECK(text && strstr(text, "1\t2\t-1\tSufit 1\n") && strstr(text, "1\t1\t-1\tSufit 2\n") &&
          strstr(text, "1\t2\t45\tKinkiet\n") && strstr(text, "1\t0\t-1\tLampa\n"),
          "the state file: device, power code, level, name (%s)", text ? text : "(null)");
    free(text);
    g_cmd_dirty = 0;

    c = rep(1, 2, "[{\"device\": \"1\", \"available\": true, \"power\": \"on\", \"commands\": "
                  "{\"Sufit 1\": \"on\", \"Sufit 2\": \"off\", \"Kinkiet\": {\"power\": \"on\", \"level\": 0.45},"
                  " \"Lampa\": {\"power\": \"unknown\"}}}]", 2001000);
    CHECK(c == 200 && !g_cmd_dirty, "the same states again: nothing to write");
    c = rep(1, 3, "[{\"device\": \"1\", \"available\": true, \"power\": \"on\", \"commands\": "
                  "{\"Sufit 1\": \"off\", \"Sufit 2\": \"off\", \"Kinkiet\": {\"power\": \"on\", \"level\": 0.45},"
                  " \"Lampa\": {\"power\": \"unknown\"}}}]", 2002000);
    CHECK(c == 200 && g_cmd_dirty && cmd_power("1", "Sufit 1") == DS_P_OFF, "one light off: the file is due again");
    c = rep(1, 4, "[{\"device\": \"1\", \"available\": false, \"power\": \"on\", \"commands\": {\"Sufit 1\": \"on\"}}]", 2003000);
    CHECK(c == 200 && ncmd_all() == 1 && cmd_power("1", "Sufit 1") == DS_P_UNKNOWN,
          "rule 1 and 2: the new list replaces the old, an unavailable device's commands are unknown");
    c = rep(1, 5, "[{\"device\": \"2\", \"available\": true, \"power\": \"off\"}]", 2004000);
    CHECK(c == 200 && ncmd_all() == 0, "a device left out loses its command states (%d)", ncmd_all());

    /* a bad "commands" never rejects the entry: the bad names are left out and listed */
    static const struct { const char *cmds; const char *err; const char *names; int kept; } bad[] = {
        { "[1]", "commands must be an object", "\"commands\":[]", 0 },
        { "{\"\": \"on\", \"G\": \"on\"}", "a command name must be 1 to 63 bytes", "\"commands\":[\"\"]", 1 },
        { "{\"A\": \"dim\", \"G\": \"on\"}", "a command's power must be on, off or unknown", "\"commands\":[\"A\"]", 1 },
        { "{\"A\": {\"level\": 0.5}, \"G\": \"on\"}", "a command's power must be on, off or unknown", "\"commands\":[\"A\"]", 1 },
        { "{\"A\": {\"power\": \"on\", \"level\": 2}, \"G\": \"on\"}", "a command's level must be from 0 to 1", "\"commands\":[\"A\"]", 1 },
        { "{\"G\": \"on\", \"g\": \"off\"}", "a command is named twice", "\"commands\":[\"g\"]", 1 },
        { "{\"A\\u0001\": \"on\", \"G\": \"on\"}", "UTF-8 text without control characters", "\"commands\":[]", 1 },
        { "{\"A\": \"dim\", \"B\": 1}", "a command's power must be on, off or unknown", "\"commands\":[\"A\",\"B\"]", 0 },
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        char states[512];
        snprintf(states, sizeof(states), "[{\"device\": \"1\", \"available\": true, \"power\": \"on\", \"commands\": %s},"
                 " {\"device\": \"2\", \"available\": true, \"power\": \"on\", \"commands\": {\"B\": \"on\"}}]", bad[i].cmds);
        c = rep(1, 10 + (long long)i, states, 2010000 + (long long)i * 1000);
        CHECK(c == 200 && strstr(s_ans, "\"commands_dropped\":[{\"device\":\"1\"") && strstr(s_ans, bad[i].err) &&
              strstr(s_ans, bad[i].names) && strstr(s_ans, "\"accepted\":2") && strstr(s_ans, "\"rejected\":[]") &&
              ncmd_all() == 1 + bad[i].kept && (cmd_power("1", "G") == DS_P_ON) == bad[i].kept &&
              ent("1")->power == DS_P_ON && cmd_power("2", "B") == DS_P_ON,
              "%s: the entry applies without the bad names, which are listed (%s)", bad[i].cmds, s_ans);
    }

    char big[4096];
    size_t len = (size_t)snprintf(big, sizeof(big), "[{\"device\": \"1\", \"available\": true, \"power\": \"on\", \"commands\": {");
    for (int i = 0; i < DS_CMD_PER_DEV + 1; i++)
        len += (size_t)snprintf(big + len, sizeof(big) - len, "%s\"c%d\": \"on\"", i ? ", " : "", i);
    snprintf(big + len, sizeof(big) - len, "}}]");
    c = rep(1, 30, big, 2030000);
    CHECK(c == 200 && strstr(s_ans, "more than 24") && strstr(s_ans, "\"commands\":[\"c24\"]") && ncmd_all() == 24,
          "more than 24 commands: the first 24 are kept (%s)", s_ans);

    /* names up to 63 bytes; a longer one is listed cut to 63, between characters */
    char n63[64], n64[80], states[512];
    memset(n63, 'n', 63);
    n63[63] = '\0';
    memset(n64, 'm', 62);
    strcpy(n64 + 62, "\xC4\x85"); /* 62 + 2 bytes */
    snprintf(states, sizeof(states), "[{\"device\": \"1\", \"available\": true, \"power\": \"on\", \"commands\": "
             "{\"%s\": \"on\", \"%s\": \"on\"}}]", n63, n64);
    c = rep(1, 32, states, 2032000);
    n64[62] = '\0';
    char listed[96];
    snprintf(listed, sizeof(listed), "\"commands\":[\"%s\"]", n64);
    CHECK(c == 200 && ncmd_all() == 1 && cmd_power("1", n63) == DS_P_ON && strstr(s_ans, listed),
          "a name of 63 bytes is kept, one of 64 is left out (%s)", s_ans);
    c = rep(1, 33, "[{\"device\": \"1\", \"available\": true, \"power\": \"on\", \"commands\": null}]", 2033000);
    CHECK(c == 200 && strstr(s_ans, "\"accepted\":1") && !strstr(s_ans, "commands_dropped") && ncmd_all() == 0,
          "commands null: none, and nothing dropped (%s)", s_ans);
    c = rep(1, 34, "[{\"device\": \"1\", \"available\": false, \"power\": \"on\", \"commands\": "
                   "{\"Kinkiet\": {\"power\": \"on\", \"level\": 0.45}}}]", 2034000);
    CHECK(c == 200 && cmd_power("1", "Kinkiet") == DS_P_UNKNOWN && cmd_level("1", "Kinkiet") == -1,
          "an unavailable device's command has no level either");

    /* a change of one command alone sends the event */
    rep(1, 35, "[{\"device\": \"1\", \"available\": true, \"power\": \"on\", \"commands\": {\"Sufit 1\": \"on\"}}]", 2035000);
    ent("1")->last_emit_ms = ent("2")->last_emit_ms = 0; /* kept from earlier cases' clocks */
    pthread_mutex_lock(&g_lock);
    cJSON_Delete(ds_take_event_locked(2037000, WALL));
    cJSON *none = ds_take_event_locked(2039000, WALL);
    pthread_mutex_unlock(&g_lock);
    CHECK(!none, "everything sent: no event");
    cJSON_Delete(none);
    rep(1, 36, "[{\"device\": \"1\", \"available\": true, \"power\": \"on\", \"commands\": {\"Sufit 1\": \"off\"}}]", 2040000);
    pthread_mutex_lock(&g_lock);
    cJSON *ev = ds_take_event_locked(2042000, WALL);
    pthread_mutex_unlock(&g_lock);
    char *evt = ev ? cJSON_PrintUnformatted(ev) : NULL;
    CHECK(evt && strstr(evt, "\"device\":\"1\"") && strstr(evt, "\"Sufit 1\":{\"power\":\"off\""),
          "only a command changed: the event carries the device (%s)", evt ? evt : "(none)");
    free(evt);
    cJSON_Delete(ev);

    /* a saved device list: the states stay with a device that keeps its source, go with one that
     * leaves or changes it, and the file is due then */
    rep(1, 37, "[{\"device\": \"1\", \"available\": true, \"power\": \"on\", \"commands\": {\"Sufit 1\": \"on\"}},"
               " {\"device\": \"2\", \"available\": true, \"power\": \"on\", \"commands\": {\"B\": \"on\"}}]", 2043000);
    g_cmd_dirty = 0;
    load(DEVS4, 2044000);
    CHECK(ncmd_all() == 2 && g_cmd_dirty, "a rebuild of the same list keeps them, and writes the file again (%d)", ncmd_all());
    load("{\"devices\": [{\"id\": \"1\", \"stateSource\": \"ha\"}]}", 2045000);
    CHECK(ncmd_all() == 1 && cmd_power("1", "Sufit 1") == DS_P_ON && g_cmd_dirty,
          "device 2 removed: its commands go and the file is due");
    text = ds_cmd_file_text_locked();
    CHECK(text && strcmp(text, "1\t2\t-1\tSufit 1\n") == 0, "the file then has device 1 only (%s)", text ? text : "(null)");
    free(text);
    g_cmd_dirty = 0;
    load("{\"devices\": [{\"id\": \"1\"}]}", 2046000);
    CHECK(ncmd_all() == 0 && g_cmd_dirty, "a device without a state source any more: the same");
    reset_reporter();
    load(DEVS4, 2047000);

    c = rep(1, 48, "[{\"device\": \"1\", \"available\": true, \"power\": \"on\", \"commands\": {\"Sufit 1\": \"on\"}}]", 2048000);
    CHECK(c == 200 && ncmd_all() == 1, "one command state again");
    g_cmd_dirty = 0;
    ds_tick_locked(2048000 + DS_REPORT_STALE_MS);
    CHECK(ncmd_all() == 0 && g_cmd_dirty, "90 s of silence: the command states go with the session");
    g_cmd_dirty = 0;
    reset_reporter();
}

/* The file hub_rf reads, written by the tick. The tick takes the monotonic clock, so the reports
 * here carry it too (a made-up time would be 90 s old on a machine up for long enough). */
static const char *file_text(const char *path) {
    static char buf[512];
    FILE *f = fopen(path, "r");
    size_t n = f ? fread(buf, 1, sizeof(buf) - 1, f) : 0;
    buf[n] = '\0';
    if (f) fclose(f);
    return buf;
}

static void test_command_file(void) {
    printf("[-] 13.4 commands: the file for hub_rf\n");
    char dir[] = "/tmp/test_cmd_state_XXXXXX", path[64], sub[80];
    if (!mkdtemp(dir)) { CHECK(0, "mkdtemp"); return; }
    snprintf(path, sizeof(path), "%s/state", dir);
    reset_reporter();
    load(DEVS4, mono_ms());
    device_state_set_cmd_file(path);
    rep(1, 1, "[{\"device\": \"1\", \"available\": true, \"power\": \"on\", \"commands\": {\"Kinkiet\": {\"power\": \"on\", \"level\": 0.45}}}]", mono_ms());
    device_state_tick();
    CHECK(strcmp(file_text(path), "1\t2\t45\tKinkiet\n") == 0 && !g_cmd_dirty, "the tick writes it and clears the flag (%s)", file_text(path));

    /* a failed write is tried again at the next tick */
    snprintf(sub, sizeof(sub), "%s/later/state", dir);
    device_state_set_cmd_file(sub);
    device_state_tick();
    CHECK(g_cmd_dirty, "a write that failed leaves it due");
    char later[80];
    snprintf(later, sizeof(later), "%s/later", dir);
    mkdir(later, 0755);
    device_state_tick();
    CHECK(strcmp(file_text(sub), "1\t2\t45\tKinkiet\n") == 0 && !g_cmd_dirty, "and the next tick writes it");

    unlink(sub);
    rmdir(later);
    unlink(path);
    rmdir(dir);
    device_state_set_cmd_file(NULL);
    g_cmd_dirty = 0;
    reset_reporter();
}

static int s_changed;
static void on_changed(void) { s_changed++; }
static int view_is(const char *id, int power, const char *input) {
    device_view_t v;
    device_state_view(id, &v);
    return v.power == power && strcmp(v.input, input) == 0;
}

/* The state as the activity machine reads it (docs/ACTIVITY_FSM_DESIGN.md 5.3): the rule itself is
 * tested in test_state_rule.c, here that every way a value and a command come in feeds it */
static void test_view(void) {
    printf("[-] what the activity machine may use\n");
    long long t = mono_ms();
    device_view_t v;
    reset_reporter();
    load("{\"devices\": [{\"id\": \"20\", \"name\": \"TV\", \"stateSource\": \"ha\", \"inputs\": [{\"name\": \"HDMI 1\"}, {\"name\": \"HDMI 2\"}]},"
         "{\"id\": \"21\", \"stateSource\": \"bt_link\", \"bdaddr\": \"00:11:22:33:44:55\"},"
         "{\"id\": \"22\", \"stateSource\": \"probe\", \"stateProbe\": {\"host\": \"192.0.2.10\", \"port\": 8009}},"
         "{\"id\": \"23\", \"stateSource\": \"ha\"}]}", t);
    device_state_set_change_listener(on_changed);
    s_changed = 0;
    CHECK(rep(9100, 1, "[{\"device\": \"20\", \"available\": true, \"power\": \"on\", \"input\": \"HDMI 1\"},"
                       "{\"device\": \"23\", \"available\": true, \"power\": \"on\"}]", t - 5000) == 200 && s_changed == 1,
          "a report: the listener runs once");
    CHECK(view_is("20", 1, "HDMI 1") && view_is("23", 1, ""), "its values are used");
    unsigned seq = device_state_command("20", NULL, SR_CMD_INPUT, sr_input_key("HDMI 2"), 0);
    CHECK(seq && view_is("20", 1, ""), "after an input command the input from before it is unknown");
    device_state_view("20", &v);
    CHECK(v.shown_power == 1 && strcmp(v.shown_input, "HDMI 1") == 0, "what the source shows stays readable");
    cJSON *o = one("20", t, WALL);
    CHECK(strcmp(cJSON_GetObjectItem(o, "input")->valuestring, "HDMI 1") == 0 &&
          strcmp(cJSON_GetObjectItem(o, "power")->valuestring, "on") == 0, "the entry of the API and the events too");
    cJSON_Delete(o);
    s_changed = 0;
    device_state_command_failed(seq);
    CHECK(view_is("20", 1, "HDMI 1") && s_changed == 1, "the command did not go out: it counts again, the listener runs");
    device_state_command("20", "23", SR_CMD_OFF, 0, 0);
    CHECK(view_is("20", -1, "") && view_is("23", -1, ""),
          "a power command of a Combined device through its HomeAssistant device: both are unknown");
    long long cmd = ent("20")->rule.power.ms;
    rep(9100, 2, "[{\"device\": \"20\", \"available\": true, \"power\": \"on\", \"input\": \"HDMI 1\"},"
                 "{\"device\": \"23\", \"available\": true, \"power\": \"off\"}]", cmd + 2000);
    device_state_view("20", &v);
    CHECK(v.available, "the source sees the device, whatever counts of its state");
    CHECK(v.power == -1 && !v.input[0] && v.shown_power == 1 && v.until_ms == cmd + STATE_RULE_ASIDE_MS,
          "a report after it that contradicts it is set aside for its time");
    CHECK(view_is("23", 0, ""), "one that agrees counts");
    rep(9100, 3, "[{\"device\": \"23\", \"available\": true, \"power\": \"off\"},{\"device\": \"20\", \"available\": true, \"power\": \"off\"}]", cmd + 3000);
    rep(9100, 4, "[{\"device\": \"20\", \"available\": true, \"power\": \"on\", \"input\": \"HDMI 1\"}]", cmd + 4000);
    CHECK(view_is("20", 1, "HDMI 1"), "an off nobody read, then an on: it counts");
    device_state_command("20", NULL, SR_CMD_OFF, 0, 0);
    cmd = ent("20")->rule.power.ms;
    pthread_mutex_lock(&g_lock);
    ds_reload_locked(s_root, t);
    pthread_mutex_unlock(&g_lock);
    rep(9100, 5, "[{\"device\": \"20\", \"available\": true, \"power\": \"on\"}]", cmd + 5000);
    CHECK(view_is("20", -1, ""), "a save of devices.json forgets no command");
    device_state_set_change_listener(NULL);

    /* a device without a state source of its own, a toggle: neither what the Hub thinks it did nor what
     * another device says is its state */
    rep(9100, 6, "[{\"device\": \"23\", \"available\": true, \"power\": \"off\"}]", cmd + 6000);
    device_state_command("98", "23", SR_CMD_TOGGLE, 0, 0);
    device_state_command("98", NULL, SR_CMD_ON, 0, 0);
    device_state_command("98", NULL, SR_CMD_TOGGLE, 0, 0);
    rep(9100, 7, "[{\"device\": \"23\", \"available\": true, \"power\": \"on\"}]", cmd + 8000);
    device_state_view("98", &v);
    CHECK(view_is("23", 1, "") && v.power == -1 && v.shown_power == -1 && !v.known_source && !v.until_ms && !v.on_ms,
          "a toggle device without a state source of its own has no state");

    device_state_command("22", NULL, SR_CMD_OFF, 0, 0);
    cmd = ent("22")->rule.power.ms;
    unsigned g = ent("22")->gen;
    ds_resolve_result_locked(g, 0, htonl(0xC000020A), cmd, cmd + 300000);
    s_changed = 0;
    device_state_set_change_listener(on_changed);
    ds_probe_result_locked(g, 1, cmd + 1000);
    CHECK(view_is("22", -1, "") && s_changed == 1, "a probe that still answers after a power off: set aside");
    ds_probe_result_locked(g, 0, cmd + 11000);
    ds_probe_result_locked(g, 0, cmd + 21000);
    CHECK(view_is("22", 0, ""), "two failures: off");
    ds_probe_result_locked(g, 1, cmd + 31000);
    CHECK(view_is("22", 1, ""), "and on again");
    device_state_command("22", NULL, SR_CMD_OFF, 0, 0);
    cmd = ent("22")->rule.power.ms;
    cJSON_SetNumberValue(cJSON_GetObjectItem(cJSON_GetObjectItem(cJSON_GetArrayItem(cJSON_GetObjectItem(s_root, "devices"), 2),
                                                                 "stateProbe"), "port"), 8010);
    pthread_mutex_lock(&g_lock);
    ds_reload_locked(s_root, cmd);
    pthread_mutex_unlock(&g_lock);
    g = ent("22")->gen;
    ds_resolve_result_locked(g, 0, htonl(0xC000020A), cmd, cmd + 300000);
    ds_probe_result_locked(g, 1, cmd + 1000);
    CHECK(ent("22")->power == DS_P_ON && view_is("22", -1, ""), "a new probe target: the command to the device still counts");

    bt("00:11:22:33:44:55", 1, NULL, t - 60000, 1, t);
    CHECK(view_is("21", 1, ""), "a Bluetooth link up: on");
    device_state_command("21", NULL, SR_CMD_ON, 0, 0);
    CHECK(view_is("21", 1, ""), "live: a wake key changes nothing");
    device_state_command("21", NULL, SR_CMD_OFF, 0, 0);
    CHECK(view_is("21", -1, ""), "still up after Sleep: set aside");
    s_changed = 0;
    bt("00:11:22:33:44:55", 0, "hub", t, 1, t);
    CHECK(view_is("21", 0, "") && s_changed == 1, "closed by the Hub after a power off: off");
    device_state_view("21", &v);
    CHECK(v.shown_power == -1 && v.link, "which its source does not know");
    bt("00:11:22:33:44:55", 1, NULL, t, 1, t);
    device_state_command("21", NULL, SR_CMD_ON, 0, 0);
    device_state_view("21", &v);
    CHECK(v.on_ms == 0 && v.power_ms == ent("21")->rule.power.ms && v.power_ms && !v.power_late,
          "a power on to a device that is on did not switch it on");
    bt("00:11:22:33:44:55", 0, "host", t + 1000, 1, t + 1000);
    s_changed = 0;
    pthread_mutex_lock(&g_lock);
    ds_tick_locked(t + 10900);
    int early = s_changed;
    ds_tick_locked(t + 11000);
    pthread_mutex_unlock(&g_lock);
    device_state_view("21", &v);
    CHECK(!early && s_changed == 1 && v.shown_power == 0,
          "closed by the host: off when the 10 s are over, and whoever waits for it is told then");
    device_state_command("21", NULL, SR_CMD_OFF, 0, 0);
    device_state_view("21", &v);
    CHECK(v.on_ms == 0, "none after a power off");

    /* the keys of a macro: a state between them is not older than the macro */
    rep(9100, 16, "[{\"device\": \"20\", \"available\": true, \"power\": \"off\"}]", cmd + 200000);
    unsigned first = device_state_command("20", NULL, SR_CMD_ON, 0, 0);
    rep(9100, 17, "[{\"device\": \"20\", \"available\": true, \"power\": \"on\"}]", cmd + 202000);
    CHECK(first && device_state_command("20", NULL, SR_CMD_ON, 0, first) == 0 && view_is("20", 1, ""),
          "a second power on of the same macro has no number and outdates nothing");
    device_state_set_change_listener(NULL);
    CHECK(device_state_command("99", NULL, SR_CMD_OFF, 0, 0) == 0 && device_state_command("99", NULL, SR_CMD_INPUT, 7, 0) == 0 &&
          device_state_command("20", NULL, SR_CMD_NONE, 0, 0) == 0,
          "a device without a state source, a command that switches nothing: no number");

    /* the last power on of any device */
    CHECK(device_state_last_on_ms() == ent("20")->rule.power.last_ms, "the last power on, the last key of a macro");
    g_last_on.ms = 5;
    CHECK(device_state_command("99", NULL, SR_CMD_OFF, 0, 0) == 0 && device_state_last_on_ms() == 5, "a power off is none");
    rep(9100, 18, "[{\"device\": \"20\", \"available\": true, \"power\": \"on\"}]", cmd + 300000);
    device_state_command("20", NULL, SR_CMD_TOGGLE, 0, 0);
    CHECK(device_state_last_on_ms() == 5, "nor a toggle of a device that is on");
    seq = device_state_command("99", NULL, SR_CMD_TOGGLE, 0, 0);
    CHECK(seq && device_state_last_on_ms() > 5, "a toggle of a device without a state source may be one");
    device_state_command_failed(seq);
    CHECK(device_state_last_on_ms() == 5, "not when it did not go out");
    seq = device_state_command("99", NULL, SR_CMD_ON, 0, 0);
    device_state_command("20", NULL, SR_CMD_ON, 0, 0);
    g_last_on.ms_was = 5;
    device_state_command_failed(seq);
    CHECK(device_state_last_on_ms() > 5, "a later one is not forgotten then");
    rep(9100, 19, "[{\"device\": \"20\", \"available\": true, \"power\": \"on\", \"input\": \"HDMI 1\"}]", cmd + 400000);
    g_last_on.ms = 5;
    device_state_command("20", NULL, SR_CMD_ON, 0, 0);
    CHECK(device_state_last_on_ms() == 5, "a power on to a device that is on is none");
    device_state_command("20", NULL, SR_CMD_INPUT, 7, 0);
    device_state_view("20", &v);
    CHECK(v.input_ms == ent("20")->rule.input.ms && v.input_ms && v.power_ms, "when the last commands went out");
}

int main(void) {
    test_constants();
    test_table();
    test_source_change_and_removed();
    test_removed_out_of_memory();
    test_bt_link();
    /* the same rules when the links come as events (roadmap 3.3): the 10 s hold and the rest */
    g_bt_via_events = 1;
    test_bt_link();
    g_bt_via_events = 0;
    test_probe();
    test_lookup_budget();
    test_poll_error();
    test_entries_and_events();
    test_save_checks();
    test_report_numbers();
    test_report_order_and_rate();
    test_report_rules();
    test_report_rejections();
    test_report_reload_race();
    test_reader_during_rebuild();
    test_report_light_colour();
    test_report_climate();
    test_report_stale_before_tick();
    test_report_long_ids();
    test_report_text();
    test_report_order_and_bounds();
    test_plugin_reports();
    test_report_media();
    test_command_file();
    test_input_follow_list();
    test_input_dropped();
    test_report_commands();
    test_view();
    cJSON_Delete(s_root);
    if (s_fail) return 1;
    printf("[+] test_device_state: table, bt_link, probe, events, save checks and reports\n");
    return 0;
}
