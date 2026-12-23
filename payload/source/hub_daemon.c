#define _GNU_SOURCE
#include "config_store.h"
#include "platform.h"
#include "orchestrator.h"
#include "device_command.h"
#include "ir_i2s.h"
#include "hw_action.h"
#include "hw_macro.h"
#include "bt_script.h"
#include "http_server.h"
#include "plugin_mgr.h"
#include "plugin_ipc.h"
#include "ws_server.h"
#include "state_watch.h"
#include "device_state.h"
#include "hub_events.h"
#include "remote_plugin_gateway.h"
#include "hub_info.h"
#include "hub_mdns.h"
#include "hbus_server.h"
#include "hub_ssdp.h"
#include "hub_ws.h"
#include "ha_bridge.h"
#include "ha_command.h"
#include "http_auth.h"
#include "sleep_timer.h"
#include "hub_mqtt.h"
#include "hub_cmd.h"
#include "hub_ntp.h"
#include "http_api_system.h"
#include "http_api_network.h"
#include "http_api_remotes.h"
#include "remote_map_compact.h"
#include "http_api_ota.h"
#include "ota_autocheck.h"
#include "hub_key_channel.h"
#include "key_latency.h"
#include "net_action.h"
#include "bt_ack.h"
#include "harmony_version.h"
#include "wifi_config.h"
#include "http_util.h"
#include "hub_log.h"

int g_log_level = LOG_LVL_DEFAULT;

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>
#include <fcntl.h>
#include <errno.h>
#include <ctype.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <pthread.h>
#include <time.h>

#define HARMONY_PID_FILE "/tmp/harmony_daemon.pid"

static volatile int g_running = 1;

static volatile int g_np_rf_dirty = 0;

static void now_playing_rf_event_sink(const hub_event_t *ev, void *user) {
    (void)user;
    if (ev && (ev->type == HUB_EV_DEVICE_STATE || ev->type == HUB_EV_ACTIVITY_STATE)) {
        __atomic_store_n(&g_np_rf_dirty, 1, __ATOMIC_SEQ_CST);
    }
}

static long long np_rf_mono_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000LL + ts.tv_nsec / 1000000LL;
}

static void now_playing_rf_flush(void) {
    if (!__atomic_exchange_n(&g_np_rf_dirty, 0, __ATOMIC_SEQ_CST)) return;

    static ds_now_playing_t s_last_np;
    static long long s_last_np_ms = 0;

    ds_now_playing_t np;
    memset(&np, 0, sizeof(np));

    const char *act_id = orch_get_current_activity();
    if (act_id && act_id[0] && strcmp(act_id, "-1") != 0) {
        cfg_snap_t *snap = NULL;
        const cJSON *root = config_store_activities_acquire(&snap);
        const cJSON *acts = root ? cJSON_GetObjectItemCaseSensitive(root, "activities") : NULL;
        const char *ids[MAX_IR_DEVICES];
        int n_ids = 0;
        if (cJSON_IsArray(acts)) {
            const cJSON *a = NULL;
            cJSON_ArrayForEach(a, acts) {
                const cJSON *jid = cJSON_GetObjectItemCaseSensitive(a, "id");
                if (!cJSON_IsString(jid) || strcmp(jid->valuestring, act_id) != 0) continue;
                const cJSON *jdevs = cJSON_GetObjectItemCaseSensitive(a, "deviceIds");
                if (cJSON_IsArray(jdevs)) {
                    const cJSON *d = NULL;
                    cJSON_ArrayForEach(d, jdevs) {
                        if (cJSON_IsString(d) && d->valuestring && d->valuestring[0] && n_ids < MAX_IR_DEVICES) {
                            ids[n_ids++] = d->valuestring;
                        }
                    }
                }
                break;
            }
        }
        if (n_ids > 0) device_state_select_now_playing(ids, n_ids, &np);
        config_store_release(&snap);
    }

    if (s_last_np.state == 0 && np.state == 0) return;

    long long now_ms = np_rf_mono_ms();
    int expected_el = s_last_np.elapsed;
    if (s_last_np.state == 1 && s_last_np_ms > 0 && now_ms > s_last_np_ms) {
        expected_el += (int)((now_ms - s_last_np_ms) / 1000LL);
        if (s_last_np.duration > 0 && expected_el > s_last_np.duration) expected_el = s_last_np.duration;
    }

    int same_meta = (strcmp(s_last_np.device_id, np.device_id) == 0 &&
                     strcmp(s_last_np.title, np.title) == 0 &&
                     strcmp(s_last_np.artist, np.artist) == 0 &&
                     strcmp(s_last_np.app, np.app) == 0 &&
                     s_last_np.duration == np.duration);
    int el_diff = np.elapsed - expected_el;
    if (el_diff < 0) el_diff = -el_diff;
    if (same_meta && s_last_np.state == np.state && el_diff <= 2) return;

    int time_only = (s_last_np.state != 0 && np.state != 0 && same_meta);
    cJSON *j = cJSON_CreateObject();
    if (!j) return;
    cJSON_AddNumberToObject(j, "state", np.state);
    cJSON_AddStringToObject(j, "device_id", np.device_id);
    cJSON_AddStringToObject(j, "title", np.title);
    cJSON_AddStringToObject(j, "artist", np.artist);
    cJSON_AddStringToObject(j, "app", np.app);
    cJSON_AddNumberToObject(j, "elapsed", np.elapsed);
    cJSON_AddNumberToObject(j, "duration", np.duration);
    cJSON_AddBoolToObject(j, "time_only", time_only);
    char *body = cJSON_PrintUnformatted(j);
    cJSON_Delete(j);
    if (!body) return;
    hub_rf_request("POST", "/api/rf/now-playing", body);
    free(body);
    s_last_np = np;
    s_last_np_ms = now_ms;
}

static void handle_sig(int sig) {
    (void)sig;
    g_running = 0;
}

static void write_pid(void) {
    FILE *f = fopen(HARMONY_PID_FILE, "w");
    if (f) {
        fprintf(f, "%d\n", (int)getpid());
        fclose(f);
    }
}

#define MAX_HTTP_CLIENT_THREADS 8
static int g_active_http_threads = 0;
static pthread_mutex_t g_http_thread_lock = PTHREAD_MUTEX_INITIALIZER;

static void *http_client_worker(void *arg) {
    int cfd = (int)(intptr_t)arg;
    http_handle_client(cfd);
    pthread_mutex_lock(&g_http_thread_lock);
    g_active_http_threads--;
    pthread_mutex_unlock(&g_http_thread_lock);
    return NULL;
}

/* Port 8088 (Logitech protocol shim): same worker pool, no auth, hbus_server.c routes */
static void *hbus_client_worker(void *arg) {
    int cfd = (int)(intptr_t)arg;
    hbus_handle_client(cfd);
    pthread_mutex_lock(&g_http_thread_lock);
    g_active_http_threads--;
    pthread_mutex_unlock(&g_http_thread_lock);
    return NULL;
}

/* Accepts one connection on a listening socket and hands it to a detached worker thread */
static void accept_client(int listen_fd, void *(*worker)(void *)) {
    struct sockaddr_in caddr;
    socklen_t clen = sizeof(caddr);
    int cfd = accept(listen_fd, (struct sockaddr *)&caddr, &clen);
    if (cfd < 0) return;
    if (cfd >= FD_SETSIZE) {
        fprintf(stderr, "[-] Accepted fd %d exceeds FD_SETSIZE\n", cfd);
        close(cfd);
        return;
    }
    fcntl(cfd, F_SETFD, FD_CLOEXEC);
    eth_trial_contact(cfd);
    struct timeval to;
    to.tv_sec = 2;
    to.tv_usec = 0;
    setsockopt(cfd, SOL_SOCKET, SO_RCVTIMEO, &to, sizeof(to));
    to.tv_sec = 2;
    to.tv_usec = 0;
    setsockopt(cfd, SOL_SOCKET, SO_SNDTIMEO, &to, sizeof(to));
    int nodelay = 1;
    setsockopt(cfd, IPPROTO_TCP, TCP_NODELAY, &nodelay, sizeof(nodelay));
    int sndbuf = 32768;
    setsockopt(cfd, SOL_SOCKET, SO_SNDBUF, &sndbuf, sizeof(sndbuf));

    int reject = 0;
    pthread_mutex_lock(&g_http_thread_lock);
    if (g_active_http_threads >= MAX_HTTP_CLIENT_THREADS) {
        reject = 1;
    } else {
        g_active_http_threads++;
    }
    pthread_mutex_unlock(&g_http_thread_lock);

    if (reject) {
        const char *busy = "HTTP/1.1 503 Service Unavailable\r\nConnection: close\r\nContent-Length: 0\r\n\r\n";
        send(cfd, busy, strlen(busy), MSG_NOSIGNAL);
        close(cfd);
        return;
    }

    pthread_t th;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    /*
     * Keep 512 KB stack size: cJSON recursive parsing and formatting
     * on large backup bundles (up to 2 MB) requires deep recursion headroom.
     * Dynamic HTTP request buffers are malloc'd on the heap in http_server.c.
     */
    pthread_attr_setstacksize(&attr, 512 * 1024);
    if (pthread_create(&th, &attr, worker, (void *)(intptr_t)cfd) != 0) {
        fprintf(stderr, "[-] pthread_create failed for client fd %d\n", cfd);
        pthread_mutex_lock(&g_http_thread_lock);
        g_active_http_threads--;
        pthread_mutex_unlock(&g_http_thread_lock);
        close(cfd);
    }
    pthread_attr_destroy(&attr);
}

/* SNTP runs on its own thread: one round asks up to six servers with a 2 s timeout each (plus
 * the name lookups), and on the main loop that stopped every request, key press and activity
 * step for 10 s or more, every 20 s while the clock was not set (every boot without an NTP
 * answer). The main loop only starts a round when one is due and none is running. */
static pthread_mutex_t g_sntp_lock = PTHREAD_MUTEX_INITIALIZER;
static int g_sntp_running = 0;
static char g_sntp_host[128];

static void *sntp_worker(void *arg) {
    (void)arg;
    time_t res = sntp_sync_time(g_sntp_host, 1);
    pthread_mutex_lock(&g_sntp_lock);
    sntp_sync_done(res);
    g_sntp_running = 0;
    pthread_mutex_unlock(&g_sntp_lock);
    return NULL;
}

static void sntp_tick_async(const char *host) {
    pthread_mutex_lock(&g_sntp_lock);
    if (!g_sntp_running && sntp_sync_due()) {
        snprintf(g_sntp_host, sizeof(g_sntp_host), "%s", host);
        pthread_t th;
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
        pthread_attr_setstacksize(&attr, 256 * 1024);
        if (pthread_create(&th, &attr, sntp_worker, NULL) == 0) g_sntp_running = 1;
        pthread_attr_destroy(&attr);
    }
    pthread_mutex_unlock(&g_sntp_lock);
}

/* The authentication switch for the Home Assistant gate (12.1), read from users.json only when
 * the account generation moved (http_auth.c moves it for every change, also one made outside the
 * daemon): the gate runs for every key press, hold beat and step, on the key thread and the main
 * loop, which must not read and parse the account file each time */
static int ha_auth_enabled_cached(void) {
    static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
    static int have;
    static unsigned int seen_gen;
    static int enabled;
    unsigned int gen = http_auth_generation();
    pthread_mutex_lock(&lock);
    if (!have || gen != seen_gen) {
        enabled = http_auth_is_enabled();
        seen_gen = gen;
        have = 1;
    }
    int r = enabled;
    pthread_mutex_unlock(&lock);
    return r;
}

int main(int argc, char **argv) {
    /* hub_fetch (run for every TLS download and HTTPS device command) and the plugins load
     * libbearssl.so.0 from here: the stock ld-uClibc ignores rpath. Set before any thread. */
    {
        const char *old = getenv("LD_LIBRARY_PATH");
        char ld[512];
        snprintf(ld, sizeof(ld), "%s%s%s", HUB_FETCH_LIB_DIR, old && old[0] ? ":" : "", old && old[0] ? old : "");
        setenv("LD_LIBRARY_PATH", ld, 1);
    }
    int port = 8089;
    const char *mfg_file = NULL; /* test harness: a file with the mfg partition layout */
    int mdns_port = MDNS_PORT;   /* test harness: --mdns-port N */
    int legacy_port = HBUS_PORT; /* test harness: --legacy-port N */
    int ssdp_port = SSDP_PORT;   /* test harness: --ssdp-port N */
#ifdef TEST_HARNESS
    const char *key_sock = NULL; /* test harness: off unless --key-socket PATH */
    const char *bt_reply_sock = NULL; /* test harness: off unless --bt-reply-socket PATH */
#else
    const char *key_sock = HUB_KEY_SOCK;
    const char *bt_reply_sock = HUB_BT_REPLY_SOCK;
#endif
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--dry-run") == 0) {
            g_dry_run = 1;
        } else if (strcmp(argv[i], "--port") == 0 && i + 1 < argc) {
            port = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--mfg-file") == 0 && i + 1 < argc) {
            mfg_file = argv[++i];
        } else if (strcmp(argv[i], "--mdns-port") == 0 && i + 1 < argc) {
            mdns_port = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--legacy-port") == 0 && i + 1 < argc) {
            legacy_port = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--ssdp-port") == 0 && i + 1 < argc) {
            ssdp_port = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--key-socket") == 0 && i + 1 < argc) {
            key_sock = argv[++i];
        } else if (strcmp(argv[i], "--bt-reply-socket") == 0 && i + 1 < argc) {
            bt_reply_sock = argv[++i];
        } else if (isdigit((unsigned char)argv[i][0])) {
            port = atoi(argv[i]);
        }
    }
    if (port <= 0) port = 8089;

    signal(SIGTERM, handle_sig);
    signal(SIGINT, handle_sig);
    signal(SIGPIPE, SIG_IGN);

    setvbuf(stdout, NULL, _IOLBF, 0);
    setvbuf(stderr, NULL, _IONBF, 0);

    write_pid();

    g_log_level = hub_log_read_saved_level();

    HUB_LOG_NOTICE("=========================================");
    HUB_LOG_NOTICE("   hub_daemon — Unified Harmony Hub (level: %s)", hub_log_level_name(g_log_level));
    HUB_LOG_NOTICE("=========================================");

    /* 1. Hardware, Config Store & Orchestrator Core */
    config_store_init();
    /* Home Assistant bridge: its stored instance, and the write gate of the config store */
    ha_bridge_daemon_init();
    /* its commands (12.4): the table of results, and the senders' way to it (hw_action.c) */
    ha_command_daemon_init();
    {
        hw_ha_hooks_t hh;
        memset(&hh, 0, sizeof(hh));
        hh.send = ha_command_send;
        hh.connected = ha_command_bridge_connected;
        hh.auth_enabled = ha_auth_enabled_cached;
        hw_set_ha_hooks(&hh);
    }
    /* the keys of RF remotes: their times when their command starts (GET /api/latency) */
    hw_set_key_start_hook(key_latency_record);
    net_action_set_key_start_hook(key_latency_record);
    ota_update_state_init();
    ota_channel_drop_dev_if_auth_off();
    /* a Wi-Fi test (web UI or USB setup) cut short by a kill or a power cut: previous files back */
    if (!PLATFORM_OS_MANAGED) wifi_config_recover();
    /* Rewrite VERSION only when it differs: every daemon start wrote it to flash */
    char cur_ver[64] = {0};
    FILE *cvf = fopen("/data/harmony/VERSION", "r");
    if (cvf) {
        if (!fgets(cur_ver, sizeof(cur_ver), cvf)) cur_ver[0] = '\0';
        fclose(cvf);
        cur_ver[strcspn(cur_ver, "\r\n")] = '\0';
    }
    if (strcmp(cur_ver, HARMONY_VERSION) != 0) {
        if (write_file_atomic("/data/harmony/VERSION", HARMONY_VERSION "\n") != 0) {
            fprintf(stderr, "[-] Could not write /data/harmony/VERSION\n");
        }
    }
    /* a remote map over the size the Hub reads, from an older version that wrote maps indented:
     * rewritten compact when it then fits (remote_map_compact.c), before hub_daemon serves it;
     * hub_rf and hub_btstack, started at the same time, load a rewritten map at their next read */
    remote_maps_compact_stored(HARMONY_DIR, NULL);
    hub_info_init(mfg_file);
    ota_autocheck_daemon_init();   /* the daily time comes from the Hub's id */
    if (hub_info_ir_outputs() == 7) {
        /* Hub Pro 2400 (issue #827): a send fails when the IR port controller is missing, and the
         * old "All" (7) takes jacks 3 to 6 too, once */
        ir_i2s_set_port_controller(1);
        config_store_widen_pro_ports();
    }
    struct hub_settings settings;
    config_store_get_settings(&settings);
    apply_hub_settings(&settings);
    if (settings.dry_run) g_dry_run = 1;
    if (g_dry_run) {
        HUB_LOG_WARN("DRY-RUN MODE ACTIVE: All physical IR, BT, and MQTT outputs will be simulated");
    }

    hub_events_init();
    orch_init();
    hw_set_macro_handler(hw_macro_start);
    hw_set_bt_script_handler(bt_script_start);
    hw_set_remote_ir_handler(hub_cmd_remote_ir_send); /* "RF remote" commands (IR_PORT_REMOTE) */
    hw_macro_set_mqtt_login(hub_mqtt_broker_has_login);
    orch_set_mqtt_login(hub_mqtt_broker_has_login);
    ir_i2s_init();
    ir_i2s_set_capture_state_listener(hub_cmd_ir_capture_state_changed, NULL);
    orch_set_progress_callback(on_orch_progress, NULL);
    dcmd_set_step_listener(orch_step_result);
    HUB_LOG_NOTICE("Hardware core & Activity Orchestrator initialized (current: %s)",
               orch_get_current_activity());

    /* 2. Web & WebSocket Server */
    ws_server_init();
    if (hub_events_subscribe(hub_ws_event_sink, NULL) != 0) {
        fprintf(stderr, "[-] Could not subscribe the WebSocket sink to the event bus\n");
    }
    if (hub_events_subscribe(hbus_event_sink, NULL) != 0) {
        fprintf(stderr, "[-] Could not subscribe the Logitech shim sink to the event bus\n");
    }
    /* A timer does not survive a restart: no state left for hub_rf to show on the remotes */
    unlink(SLEEP_TIMER_STATE_FILE);
    /* The sleep timer ends with its activity (a stop, or another activity started) */
    if (hub_events_subscribe(sleep_timer_event_sink, NULL) != 0) {
        fprintf(stderr, "[-] Could not subscribe the sleep timer to the event bus\n");
    }
    if (hub_events_subscribe(now_playing_rf_event_sink, NULL) != 0) {
        fprintf(stderr, "[-] Could not subscribe Now Playing RF relay to the event bus\n");
    }
    remote_plugin_gateway_init(); /* events.subscribe of the remote apps */
    /* Device state (docs/API.md 13): its table, and the probe thread; before the state watcher,
     * which feeds it the Bluetooth links */
    if (device_state_init() != 0) {
        fprintf(stderr, "[-] Could not start the device state probe thread\n");
    }
    /* hub_btstack's replies and link events (bt_ack.h, roadmap 3.3): its links drive the
     * bt_link device state from here on; without it the state watcher reads its status file */
    bt_ack_set_links_listener(device_state_feed_bt_links);
    hw_bt_events_init();
    if (bt_reply_sock && bt_ack_start(bt_reply_sock) != 0) {
        fprintf(stderr, "[-] Bluetooth reply socket not started: Bluetooth commands go unacknowledged\n");
    }
    if (state_watch_start() != 0) {
        fprintf(stderr, "[-] Could not start the state watcher: web UIs will not update live\n");
    }
    /* Keys from hub_rf, in order on their own thread (hub_key_channel.h); without it hub_rf
     * falls back to POST /api/ir-send and /api/button-press */
    if (key_sock && http_api_remotes_key_channel_start(key_sock) != 0) {
        fprintf(stderr, "[-] Key channel not started: hub_rf keys go over HTTP\n");
    }
    int srv_fd = http_server_init(port);
    if (srv_fd < 0) {
        fprintf(stderr, "[-] Could not bind HTTP server on port %d: %s\n", port, strerror(errno));
        return 1;
    }
    HUB_LOG_NOTICE("HTTP & WebSocket server listening on port %d", port);

    /* mDNS responder (_harmony-ng._tcp), on this loop; mdns_enabled in the settings */
    if (hub_mdns_init(mdns_port) != 0) {
        fprintf(stderr, "[-] mDNS responder not started\n");
    }
    /* Logitech protocol shim (port 8088) and its SSDP responder; legacy_enabled in the settings */
    if (hbus_init(legacy_port) != 0) {
        fprintf(stderr, "[-] Logitech protocol shim not started\n");
    }
    if (hub_ssdp_init(ssdp_port, legacy_port) != 0) {
        fprintf(stderr, "[-] SSDP responder not started\n");
    }

    /* 3. MQTT Client */
    hub_mqtt_init();

    /* 4. Plugin IPC & Lifecycle Manager */
    if (plugin_ipc_init() != 0) {
        fprintf(stderr, "[-] Plugin IPC socket not bound\n");
    }
    plugin_mgr_init();

    /* The activity machine sends its steps on its own thread; without one the main loop runs it */
    int orch_on_thread = orch_thread_start(hub_events_waiting) == 0;
    if (!orch_on_thread) HUB_LOG_WARN("Orch: no thread for the activity steps, the main loop sends them");

    HUB_LOG_NOTICE("Entering master non-blocking event loop...");

    /* A key held when the previous hub_daemon died (a deploy, the OOM killer) stays pressed on
     * the Bluetooth host: release everything once hub_btstack takes the pipe (it may start
     * after this daemon), trying once a second for a minute */
    time_t bt_release_last = 0;
    int bt_release_tries = 0; /* a counter, not the clock: SNTP may step it by years right after start */
    int bt_release_done = 0;

    /* SNTP network time sync: the first round starts on the first pass of the loop */
    const char *ntp_host = (settings.ntp_server[0]) ? settings.ntp_server : "pool.ntp.org";

    while (g_running) {
        fd_set rset;
        FD_ZERO(&rset);
        FD_SET(srv_fd, &rset);
        int max_fd = srv_fd;
        int mdns_fd = hub_mdns_fd();
        if (mdns_fd >= 0 && mdns_fd < FD_SETSIZE) {
            FD_SET(mdns_fd, &rset);
            if (mdns_fd > max_fd) max_fd = mdns_fd;
        }
        int hbus_fd = hbus_listen_fd();
        if (hbus_fd >= 0 && hbus_fd < FD_SETSIZE) {
            FD_SET(hbus_fd, &rset);
            if (hbus_fd > max_fd) max_fd = hbus_fd;
        }
        int ssdp_fd = hub_ssdp_fd();
        if (ssdp_fd >= 0 && ssdp_fd < FD_SETSIZE) {
            FD_SET(ssdp_fd, &rset);
            if (ssdp_fd > max_fd) max_fd = ssdp_fd;
        }
        int pipc_fd = plugin_ipc_fd();
        if (pipc_fd >= 0 && pipc_fd < FD_SETSIZE) {
            FD_SET(pipc_fd, &rset);
            if (pipc_fd > max_fd) max_fd = pipc_fd;
        }

        int client_fds[WS_MAX_CLIENTS];
        int client_count = ws_get_clients(client_fds, WS_MAX_CLIENTS);
        for (int i = 0; i < client_count; i++) {
            if (client_fds[i] < FD_SETSIZE) {
                FD_SET(client_fds[i], &rset);
                if (client_fds[i] > max_fd) max_fd = client_fds[i];
            }
        }

        struct timeval tv;
        tv.tv_sec = 0;
        tv.tv_usec = 40000; /* 40 ms tick */

        int nready = select(max_fd + 1, &rset, NULL, NULL, &tv);
        if (nready > 0) {
            if (FD_ISSET(srv_fd, &rset)) accept_client(srv_fd, http_client_worker);
            if (hbus_fd >= 0 && FD_ISSET(hbus_fd, &rset)) accept_client(hbus_fd, hbus_client_worker);

            for (int i = 0; i < client_count; i++) {
                int cfd = client_fds[i];
                if (FD_ISSET(cfd, &rset)) {
                    if (ws_is_client_legacy(cfd)) hbus_handle_ws_message(cfd);
                    else handle_ws_client_message(cfd);
                }
            }
            if (mdns_fd >= 0 && FD_ISSET(mdns_fd, &rset)) hub_mdns_handle();
            if (ssdp_fd >= 0 && FD_ISSET(ssdp_fd, &rset)) hub_ssdp_handle();
            if (pipc_fd >= 0 && FD_ISSET(pipc_fd, &rset)) plugin_ipc_poll();
        }

        if (!bt_release_done && time(NULL) != bt_release_last) {
            bt_release_last = time(NULL);
            if (hw_bt_release_all() == 0) {
                bt_release_done = 1;
                HUB_LOG_INFO("BT: release-all sent to hub_btstack after start");
            } else if (++bt_release_tries >= 60) {
                bt_release_done = 1;
            }
        }

        if (!orch_on_thread) orch_tick();
        /* Tick device command macros (hw_macro.c) */
        hw_macro_tick();
        /* Sleep timer: its warning, and the power off when it runs out */
        sleep_timer_tick();
        /* Device state: a rebuild after a config change, Bluetooth holds, its events */
        device_state_tick();
        /* hub_rf's copy of the Home Assistant states: all of them after the start */
        ha_bridge_daemon_tick();
        /* WebSocket clients whose credential ended are closed before this pass's events go out */
        hub_ws_auth_check();
        /* Deliver queued events to the sinks (WebSocket, later MQTT) on this thread */
        hub_events_dispatch();
        /* Relay active media metadata changes emitted in this pass to RF remotes */
        now_playing_rf_flush();
        /* Snapshot for clients that upgraded since the last iteration */
        hub_ws_tick();
        /* Keepalive pings and dead-client reaping */
        ws_server_tick();
        /* Home Assistant bridge: acks of applied catalogs, connections that lost their place */
        ha_bridge_tick();
        /* Home Assistant commands: the 2 s limit, the replies of the WebSocket and MQTT senders */
        ha_command_tick();
        /* mDNS probing, announcements, IP and TXT changes */
        hub_mdns_tick();
        /* Logitech shim: digest for new clients, channel digits; SSDP periodic alive */
        hbus_tick();
        hub_ssdp_tick();

        /* Tick SNTP network time sync (the round itself runs on a thread) */
        if (!PLATFORM_OS_MANAGED) sntp_tick_async(ntp_host); /* else the OS keeps the time */

        /* Tick MQTT client packet reader, keepalive, and periodic state poll */
        hub_mqtt_tick();
        hub_cmd_poll();     /* replies of slow command-channel actions (update_check) */
        ota_autocheck_tick(); /* the Hub's own update check: at start, then once a day */

        static time_t s_last_plug_tick = 0;
        if (time(NULL) != s_last_plug_tick) {
            s_last_plug_tick = time(NULL);
            plugin_ipc_tick();
            plugin_mgr_tick();
        }
        static time_t s_last_plug_wd = 0;
        if (time(NULL) - s_last_plug_wd >= 10) {
            s_last_plug_wd = time(NULL);
            plugin_mgr_watchdog_tick();
        }
    }

    HUB_LOG_NOTICE("Shutting down hub_daemon...");
    plugin_mgr_shutdown();
    plugin_ipc_shutdown();
    hw_macro_cancel_all();
    bt_script_cancel(NULL);
    orch_cancel();
    orch_thread_stop();
    hub_mdns_shutdown();
    hub_ssdp_shutdown();
    hbus_shutdown();
    ir_i2s_capture_shutdown();   /* also ends a learn in progress, so its HTTP worker returns */
    ir_i2s_shutdown();
    ws_close_all();
    http_server_close(srv_fd);
    hub_mqtt_shutdown();
    unlink(HARMONY_PID_FILE);

    HUB_LOG_NOTICE("Shutdown complete.");
    return 0;
}
