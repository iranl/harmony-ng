#include "hub_led.h"

#include <pthread.h>
#include <stdint.h>
#include <time.h>
#include <unistd.h>

/* Brief dark acknowledgment blink on the Hub's front LED when a command is accepted.
 * Opt-in via Hub setting `led_ack` (default off). Never blinks when `led_mode` is off
 * or while pairing/update holds a fresh /tmp/hub_led_busy flag. */
static pthread_mutex_t s_led_ack_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t s_led_ack_cond = PTHREAD_COND_INITIALIZER;
static int s_hub_led_base_mode = -1;
static int s_hub_led_ack_enabled = 0;
static int s_led_ack_started = 0;
static int s_led_ack_pending = 0;
static uint64_t s_led_ack_last_ms = 0;

static void *hub_led_ack_worker(void *arg) {
    (void)arg;
    pthread_mutex_lock(&s_led_ack_lock);
    for (;;) {
        while (!s_led_ack_pending) {
            pthread_cond_wait(&s_led_ack_cond, &s_led_ack_lock);
        }
        s_led_ack_pending = 0;
        int base = s_hub_led_base_mode;
        int ack = s_hub_led_ack_enabled;
        pthread_mutex_unlock(&s_led_ack_lock);
        if (ack && base > 0 && !hub_led_busy_active()) {
            hub_led_write(HUB_LED_OFF);
            usleep(60000);
            pthread_mutex_lock(&s_led_ack_lock);
            base = s_hub_led_base_mode;
            pthread_mutex_unlock(&s_led_ack_lock);
            if (base >= 0 && !hub_led_busy_active()) {
                hub_led_write(base);
            }
        }
        pthread_mutex_lock(&s_led_ack_lock);
    }
    return NULL;
}

void hub_led_set_base_mode(int value, int ack_enabled) {
    pthread_mutex_lock(&s_led_ack_lock);
    s_hub_led_base_mode = value;
    s_hub_led_ack_enabled = ack_enabled ? 1 : 0;
    pthread_mutex_unlock(&s_led_ack_lock);
}

void hub_led_pulse_ack(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    uint64_t now_ms = (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)ts.tv_nsec / 1000000ULL;
    pthread_mutex_lock(&s_led_ack_lock);
    if (!s_hub_led_ack_enabled || s_hub_led_base_mode <= 0 || now_ms - s_led_ack_last_ms < 180) {
        pthread_mutex_unlock(&s_led_ack_lock);
        return;
    }
    if (hub_led_busy_active()) {
        pthread_mutex_unlock(&s_led_ack_lock);
        return;
    }
    s_led_ack_last_ms = now_ms;
    s_led_ack_pending = 1;
    if (!s_led_ack_started) {
        pthread_t th;
        if (pthread_create(&th, NULL, hub_led_ack_worker, NULL) == 0) {
            pthread_detach(th);
            s_led_ack_started = 1;
        } else {
            s_led_ack_pending = 0;
        }
    }
    pthread_cond_signal(&s_led_ack_cond);
    pthread_mutex_unlock(&s_led_ack_lock);
}
