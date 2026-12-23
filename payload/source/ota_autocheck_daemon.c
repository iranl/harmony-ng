/* The Hub's own update check in hub_daemon (ota_autocheck.h): the plan is ticked on the main
 * loop, the check runs on a thread of its own (it takes seconds, as a manual one) */
#include "ota_autocheck.h"
#include "http_api_ota.h"
#include "config_store.h"
#include "hub_info.h"
#include "hub_log.h"

#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <time.h>

static ota_autocheck_t g_plan;
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static int g_running;
static int g_result = -2; /* the result of the check that ended, -2 none to take */

static unsigned random_seed(void) {
    unsigned seed = 0;
    FILE *f = fopen("/dev/urandom", "r");
    if (f) {
        if (fread(&seed, sizeof(seed), 1, f) != 1) seed = 0;
        fclose(f);
    }
    return seed ? seed : (unsigned)time(NULL) ^ ((unsigned)getpid() << 16);
}

void ota_autocheck_daemon_init(void) {
    ota_autocheck_init(&g_plan, hub_info_id_is_fallback() ? NULL : hub_info_id(), hub_info_uptime_sec(),
                       random_seed());
}

static void *check_worker(void *arg) {
    (void)arg;
    int ok = ota_update_check_auto();
    pthread_mutex_lock(&g_lock);
    g_result = ok;
    g_running = 0;
    pthread_mutex_unlock(&g_lock);
    return NULL;
}

static int start_check(void) {
    pthread_t th;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    pthread_attr_setstacksize(&attr, 256 * 1024);
    pthread_mutex_lock(&g_lock);
    g_running = pthread_create(&th, &attr, check_worker, NULL) == 0;
    int started = g_running;
    pthread_mutex_unlock(&g_lock);
    pthread_attr_destroy(&attr);
    return started;
}

void ota_autocheck_tick(void) {
    /* once a second on a clock SNTP does not step; read here on every pass of the main loop, so
     * not from /proc/uptime */
    static time_t last;
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0 || now.tv_sec == last) return;
    last = now.tv_sec;
    long up = hub_info_uptime_sec();

    pthread_mutex_lock(&g_lock);
    int running = g_running, result = g_result;
    g_result = -2;
    pthread_mutex_unlock(&g_lock);
    if (running) return;
    if (result == -1) {
        ota_autocheck_later(&g_plan, up, 60); /* a manual check ran: the hour counts from it */
        return;
    }
    if (result >= 0) {
        if (!result) HUB_LOG_INFO("Update check: the update source did not answer, trying again later");
        ota_autocheck_done(&g_plan, up, time(NULL), result);
        return;
    }
    if (!ota_autocheck_due(&g_plan, up, hub_info_boot_time() > 0, ota_last_check_try_up)) return;
    struct hub_settings hs;
    config_store_get_settings(&hs);
    if (!hs.auto_update_check) {
        ota_autocheck_done(&g_plan, up, time(NULL), 1); /* asked again at the next daily time */
        return;
    }
    /* never during an install or the restart after it; a failed one is left as it is: the check
     * only reads the source and installs nothing */
    if (ota_update_busy()) {
        ota_autocheck_later(&g_plan, up, 600);
        return;
    }
    if (!start_check()) ota_autocheck_later(&g_plan, up, 60);
}
