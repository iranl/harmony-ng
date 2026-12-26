#define _GNU_SOURCE
#include "hw_action.h"
#include "hub_log.h"
#include "cmd_range.h"
#include "cmd_ir_alt.h"
#include "cmd_class.h"
#include "resource_cache.h"
#include "utf8_cut.h"
#include "ir_encoder.h"
#include "ir_i2s.h"
#include "config_store.h"
#include "bt_common.h"
#include "bt_ack.h"
#include "bt_route.h" /* the hub_btstack of each Bluetooth adapter */
#include "bt_script.h"
#include "bt_hid_code.h"
#include "orchestrator.h"
#include "hub_events.h"
#include "ble_adv_payload.h"
#include "plugin_mgr.h"
#include "plugin_ipc.h"
#include "net_device.h"
#include "device_cmd_find.h"
#include "net_action.h"
#include "cJSON.h"
#include "ha_catalog.h"
#include "device_command.h"
#include "step_contract.h"
#include "mono_cond.h"
#include "hub_led.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <time.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <pthread.h>
#include <poll.h>

/* The Hub's name for plugins: read on every plugin command, so kept here instead of reading
 * settings.json each time. A short copy under the lock. */
static pthread_mutex_t s_hub_name_lock = PTHREAD_MUTEX_INITIALIZER;
static char s_hub_name[64] = HW_HUB_NAME_DEFAULT;

void hw_set_hub_name(const char *name) {
    /* "Harmony Hub" is the stored default when the user never named the Hub: the stock name */
    const char *n = (name && name[0] && strcmp(name, "Harmony Hub") != 0) ? name : HW_HUB_NAME_DEFAULT;
    pthread_mutex_lock(&s_hub_name_lock);
    snprintf(s_hub_name, sizeof(s_hub_name), "%s", n);
    pthread_mutex_unlock(&s_hub_name_lock);
}

void hw_get_hub_name(char *out, size_t len) {
    if (!out || !len) return;
    pthread_mutex_lock(&s_hub_name_lock);
    snprintf(out, len, "%s", s_hub_name);
    pthread_mutex_unlock(&s_hub_name_lock);
}

/* The key trace of the key this thread sends (hw_action.h) and the hook that gets it */
__thread key_trace_t g_key_trace;
static key_trace_hook_t s_key_start_hook;

void hw_set_key_start_hook(key_trace_hook_t hook) {
    s_key_start_hook = hook;
}

/* When the last I2S stream of this thread started (ir_i2s.c); weak: unit tests that stand in
 * for ir_i2s.c leave it out, and the send's end is taken instead */
extern uint64_t ir_i2s_last_start_ms(void) __attribute__((weak));

/* The traced key's command started at start_ms (0: now) on transport: the hook gets it once */
static void key_trace_started(key_trace_t *t, int transport, uint64_t start_ms) {
    if (!t || !t->rx_ms) return;
    if (!start_ms) {
        struct timespec ts;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        start_ms = (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)ts.tv_nsec / 1000000ULL;
    }
    if (s_key_start_hook) s_key_start_hook(t, transport, start_ms);
    t->rx_ms = 0;
}

/*
 * Held IR key. A press hands the encoded code to one player thread and returns. The thread
 * sends the code's start sequence, then its repeat sequence again and again with the code's
 * own timing, as the device's own remote does while a key is down. It ends when the key is
 * released, when no hold (the remote's heartbeat while the key is down) came for
 * HW_IR_HOLD_DEADLINE_MS, or when another command needs the transmitter; then it sends the
 * finish sequence if the code has one. It always ends after a whole frame and never before the
 * start sequence and the press's minimum repeat parts are out (ir_press_repeat_parts(): the
 * device's pressMinRepeats, as on a stock Hub), so a quick tap still sends what a tap sends.
 * The command lock is not held while it plays, so the release gets in.
 *
 * At pressMinRepeats 0, and for a code without a repeat sequence (ir_press_waits_for_hold()), a
 * held key repeats only once the remote says it is held, as a stock Hub does at min_repeat 0 (and
 * for a packet it sends once, which only a heartbeat sends again): after the start part the
 * player waits for the key's first hold; a release, or no hold by the deadline, ends the press
 * with no repeat. A code without a repeat sequence then goes out once per hold, not back to
 * back: a stock Hub's heartbeat wakes hal's idle send thread, which sends the stored packet
 * again, one shot. A timed hold (hw_ir_hold_next_press_for()) is held from the start and does not
 * wait.
 *
 * A device with "repeatPerHold" steps instead of streaming: the press goes out as it is, then
 * a hold of the remote that comes after it sends one step, the code's shortest press (the press
 * at pressMinRepeats 0: the start frame, for a code without one its repeat frame, for a Sony code
 * three frames), and nothing goes out between holds. A hold counts only when the line has been
 * quiet for at least the length of one step since the last frame; holds that come sooner (while
 * a frame is on air, or just after it) are dropped, not kept for later, but still keep the key
 * alive. So the silence before every step is at least a step long, whatever the remote's beat (a
 * touch remote's 300 ms, a Companion or BLE remote's 140 ms, the web UI's 180 ms): a receiver
 * that counts a frame after a gap as a new press of the key (an AV receiver's volume) moves one
 * step per hold instead of running its own fast auto-repeat. A code with a toggle bit (RC5,
 * Microsoft, Thomson) flips it at every step, as at every press: each step takes the device's
 * bit (toggle_take()), so the next press goes on from the last step. A timed hold streams as
 * before.
 *
 * A tap of a code with repeat parts is played by the same thread with the key already
 * released: the caller waits for it, and every other sender waits for it like for a held key,
 * so nothing gets between the frames of one press.
 *
 * One condition variable, broadcast on every hand-over and end: the player waits on it for a
 * key, callers for the player to become idle or for a key to end.
 */
/* repeatPerHold: how a held key steps after its press (the held-key player) */
typedef struct {
    int parts;              /* repeat parts of one step after its start part; -1: no steps */
    uint8_t *alt;           /* the code with the other toggle bit, for the steps that send it;
                             * NULL: no toggle bit. Owned by the player once handed over. */
    size_t alt_len;
    int press_bit;          /* the toggle bit the press (the blob) was encoded with */
    char toggle_key[128];   /* the device's toggle bit in s_toggles that every step takes */
} ir_step_t;

static int toggle_take_key(const char *key);

static struct {
    pthread_mutex_t lock;
    pthread_cond_t changed; /* a key was handed over, or one ended */
    int thread_up;
    int active;             /* a key is handed over and has not ended */
    int stop;               /* it ends after the frame on air */
    uint64_t deadline_ms;   /* it ends when no hold came by then */
    char key[200];          /* "<device id>/<command>" */
    uint8_t *blob;
    size_t blob_len;
    uint8_t ports;
    int min_parts;          /* repeat parts that go out before it may end */
    unsigned job;           /* counts the keys handed over */
    unsigned job_done;      /* the last key that ended */
    int job_rc;             /* its result: 0, or the failed send's */
    int wait_hold;          /* repeats wait for the key's first hold (pressMinRepeats 0) */
    int per_hold;           /* and every repeat for a hold of its own (no repeat sequence) */
    unsigned holds;         /* holds of the key since it was handed over */
    uint64_t hold_ms;       /* when the last of them came */
    ir_step_t step;         /* repeatPerHold; step.parts -1: off */
    key_trace_t trace;      /* the key's trace (hw_action.h), handed to the hook at its first frame */
} s_ir_hold = { PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, 0, 0, 0, 0, {0}, NULL, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                { -1, NULL, 0, 0, {0} }, {0} };

static uint64_t ir_hold_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)ts.tv_nsec / 1000000ULL;
}

/* A timed hold's length for the next press of this thread (hw_ir_hold_next_press_for()) */
static __thread uint32_t s_ir_next_press_hold_ms;

void hw_ir_hold_next_press_for(uint32_t hold_ms) {
    s_ir_next_press_hold_ms = hold_ms;
}

/* How long the last send of this thread waited before it went out (hw_last_send_wait_ms()) */
static __thread uint32_t s_send_wait_ms;

uint32_t hw_last_send_wait_ms(void) {
    return s_send_wait_ms;
}

/* s_ir_hold.lock held on entry and on return; returns when a key is handed over */
static void ir_hold_wait_for_key(void) {
    while (!s_ir_hold.active) pthread_cond_wait(&s_ir_hold.changed, &s_ir_hold.lock);
}

/* s_ir_hold.lock held on entry and on return; returns when no key plays (the one playing ends
 * after its frame on air) */
static void ir_hold_wait_idle(void) {
    if (s_ir_hold.active) {
        s_ir_hold.stop = 1;
        pthread_cond_broadcast(&s_ir_hold.changed); /* a player waiting for a first hold */
    }
    while (s_ir_hold.active) pthread_cond_wait(&s_ir_hold.changed, &s_ir_hold.lock);
}

/* Plays start, repeats (fixed_parts >= 0: exact repeat count; < 0: held via s_ir_hold), and
 * optional finish within one TX session, draining each frame via I2S_DRAIN. step with parts >= 0
 * (held only; NULL: none): after the press, one step (start, then step->parts repeat parts) per
 * hold that comes after a step's length of silence. */
static int ir_play_blob_session(const uint8_t *blob, size_t blob_len, uint8_t ports, int fixed_parts,
                                int min_parts, int wait_hold, int per_hold, const ir_step_t *step,
                                uint64_t extra_ms, int *frames_out, int *timed_out_out, key_trace_t *trace) {
    ir_i2s_tx_hold(1);
    ir_i2s_part_t *start_p = NULL, *repeat_p = NULL, *finish_p = NULL;
    ir_i2s_part_t *alt_start_p = NULL, *alt_repeat_p = NULL; /* a step with the other toggle bit */
    ir_i2s_tx_t *tx = NULL;
    int frames = 0, repeats = 0, timed_out = 0;
    unsigned seen = 0; /* holds that have had their frame */
    int step_parts = (step && fixed_parts < 0) ? step->parts : -1;
    uint64_t step_gap_ms = 0; /* repeatPerHold: the silence a hold needs before it steps */
    int rc = ir_i2s_part_encode(blob, blob_len, IR_BLOB_START, &start_p);
    if (rc == 0) rc = ir_i2s_tx_begin(&tx, ports);
    if (rc == 0) {
        rc = ir_i2s_tx_queue(tx, start_p);
        if (rc == 0) {
            frames = 1;
            key_trace_started(trace, KEY_TRANSPORT_IR, 0); /* the first frame is on air */
        }
    }
    if (step_parts < 0) {
        ir_i2s_part_free(start_p); /* a step sends it again */
        start_p = NULL;
    }

    if (rc == 0 && (fixed_parts < 0 || fixed_parts > 0)) {
        /* Pre-encode repeat bitstream once while the start frame is on air */
        rc = ir_i2s_part_encode(blob, blob_len, IR_BLOB_REPEAT, &repeat_p);
    }
    if (rc == 0) {
        int fin_rc = ir_i2s_part_encode(blob, blob_len, IR_BLOB_FINISH, &finish_p);
        if (fin_rc != 0 && fin_rc != -ENOENT) rc = fin_rc;
    }
    if (rc == 0 && step_parts >= 0) {
        /* the length of one step, the shortest silence before the next */
        uint64_t us = ir_i2s_part_air_us(start_p) + (uint64_t)step_parts * ir_i2s_part_air_us(repeat_p);
        step_gap_ms = (us + 999ULL) / 1000ULL;
        /* a code with a toggle bit: the parts of the steps that send the other bit; if they
         * cannot be encoded, every step keeps the press's bit */
        if (step->alt && (ir_i2s_part_encode(step->alt, step->alt_len, IR_BLOB_START, &alt_start_p) != 0 ||
                          (step_parts > 0 &&
                           ir_i2s_part_encode(step->alt, step->alt_len, IR_BLOB_REPEAT, &alt_repeat_p) != 0))) {
            ir_i2s_part_free(alt_start_p);
            ir_i2s_part_free(alt_repeat_p);
            alt_start_p = alt_repeat_p = NULL;
        }
    }
    if (rc == 0) rc = ir_i2s_tx_drain(tx);

    while (rc == 0) {
        if (fixed_parts >= 0) {
            if (repeats >= fixed_parts) break;
        } else {
            pthread_mutex_lock(&s_ir_hold.lock);
            int stop = s_ir_hold.stop;
            int late = ir_hold_now_ms() >= s_ir_hold.deadline_ms + extra_ms;
            pthread_mutex_unlock(&s_ir_hold.lock);
            /* a release or a lost hold ends it only once the press's minimum is out */
            if (repeats >= min_parts) {
                if (stop) break;
                if (late) {
                    timed_out = 1;
                    break;
                }
            }
            if (step_parts >= 0 && repeats >= min_parts) {
                /* repeatPerHold: the press is out, its last frame has just ended. A hold that
                 * comes once the line has been quiet for a step's length sends one step; holds
                 * that came while a frame was on air, or sooner after it, are dropped (they still
                 * renew the deadline), so every step follows at least a step's length of silence
                 * whatever the remote's beat */
                pthread_mutex_lock(&s_ir_hold.lock);
                seen = s_ir_hold.holds;
                uint64_t quiet_ms = ir_hold_now_ms() + step_gap_ms;
                int held = 0;
                for (;;) {
                    uint64_t until_ms = s_ir_hold.deadline_ms + extra_ms;
                    struct timespec until = { (time_t)(until_ms / 1000ULL), (long)(until_ms % 1000ULL) * 1000000L };
                    while (!s_ir_hold.stop && s_ir_hold.holds == seen && ir_hold_now_ms() < until_ms) {
                        pthread_cond_timedwait(&s_ir_hold.changed, &s_ir_hold.lock, &until);
                    }
                    if (s_ir_hold.holds == seen) break;
                    seen = s_ir_hold.holds;
                    if (s_ir_hold.hold_ms >= quiet_ms) {
                        held = 1; /* a hold before the release still steps */
                        break;
                    }
                }
                int lost = !held && !s_ir_hold.stop;
                pthread_mutex_unlock(&s_ir_hold.lock);
                if (!held) {
                    timed_out = lost;
                    break;
                }
                const ir_i2s_part_t *sp = start_p, *rp = repeat_p;
                if (alt_start_p && toggle_take_key(step->toggle_key) != step->press_bit) {
                    sp = alt_start_p; /* a new press to the receiver: the device's next toggle bit */
                    rp = alt_repeat_p;
                }
                rc = ir_i2s_tx_queue(tx, sp);
                if (rc == 0) {
                    frames++;
                    rc = ir_i2s_tx_drain(tx);
                }
                for (int i = 0; rc == 0 && i < step_parts; i++) {
                    rc = ir_i2s_tx_queue(tx, rp);
                    if (rc == 0) {
                        frames++;
                        rc = ir_i2s_tx_drain(tx);
                    }
                }
                continue;
            }
            if (wait_hold && (frames == 1 || per_hold)) {
                /* pressMinRepeats 0: no repeat until the remote says the key is held. A code
                 * without a repeat sequence: one frame per hold, so it waits after every frame
                 * (holds that came while a frame was on air count as one) */
                pthread_mutex_lock(&s_ir_hold.lock);
                uint64_t until_ms = s_ir_hold.deadline_ms + extra_ms;
                struct timespec until = { (time_t)(until_ms / 1000ULL), (long)(until_ms % 1000ULL) * 1000000L };
                while (!s_ir_hold.stop && s_ir_hold.holds == seen && ir_hold_now_ms() < until_ms) {
                    pthread_cond_timedwait(&s_ir_hold.changed, &s_ir_hold.lock, &until);
                }
                int held = s_ir_hold.holds != seen; /* a hold before the release still sends a repeat */
                int lost = !held && !s_ir_hold.stop;
                seen = s_ir_hold.holds;
                pthread_mutex_unlock(&s_ir_hold.lock);
                if (!held) {
                    timed_out = lost;
                    break;
                }
            }
        }
        rc = ir_i2s_tx_queue(tx, repeat_p);
        if (rc == 0) {
            frames++;
            repeats++;
            rc = ir_i2s_tx_drain(tx);
        }
        if (rc != 0) break;
    }
    if (rc == 0 && finish_p) {
        rc = ir_i2s_tx_queue(tx, finish_p);
        if (rc == 0) {
            frames++;
            rc = ir_i2s_tx_drain(tx);
        }
    }
    ir_i2s_part_free(start_p);
    ir_i2s_part_free(repeat_p);
    ir_i2s_part_free(finish_p);
    ir_i2s_part_free(alt_start_p);
    ir_i2s_part_free(alt_repeat_p);
    ir_i2s_tx_end(tx);
    ir_i2s_tx_hold(0);
    if (frames_out) *frames_out = frames;
    if (timed_out_out) *timed_out_out = timed_out;
    return rc;
}

static void *ir_hold_thread(void *arg) {
    (void)arg;
    pthread_mutex_lock(&s_ir_hold.lock);
    for (;;) {
        ir_hold_wait_for_key();
        uint8_t *blob = s_ir_hold.blob;
        size_t blob_len = s_ir_hold.blob_len;
        uint8_t ports = s_ir_hold.ports;
        int min_parts = s_ir_hold.min_parts;
        int wait_hold = s_ir_hold.wait_hold;
        int per_hold = s_ir_hold.per_hold;
        ir_step_t step = s_ir_hold.step;
        s_ir_hold.step.alt = NULL; /* the player's now */
        /* one frame or step per hold: one lost hold must not end the key, so it waits one hold longer */
        uint64_t extra_ms = (per_hold || step.parts >= 0) ? HW_IR_HOLD_PER_HOLD_EXTRA_MS : 0;
        unsigned job = s_ir_hold.job;
        key_trace_t trace = s_ir_hold.trace;
        s_ir_hold.trace.rx_ms = 0;
        pthread_mutex_unlock(&s_ir_hold.lock);

        int frames = 0, timed_out = 0;
        int rc = ir_play_blob_session(blob, blob_len, ports, -1, min_parts, wait_hold, per_hold,
                                      &step, extra_ms, &frames, &timed_out, &trace);
        ir_free_encoded(step.alt);

        pthread_mutex_lock(&s_ir_hold.lock);
        if (rc != 0) {
            printf("[!] IR held key %s: send failed (%d) after %d frame(s)\n", s_ir_hold.key, rc, frames);
        } else if (timed_out) {
            printf("[*] IR held key %s: no hold or release for %d ms, stopped after %d frame(s)\n",
                   s_ir_hold.key, HW_IR_HOLD_DEADLINE_MS + (int)extra_ms, frames);
        }
        ir_free_encoded(blob);
        s_ir_hold.blob = NULL;
        s_ir_hold.job_rc = rc;
        s_ir_hold.job_done = job;
        s_ir_hold.active = 0;
        pthread_cond_broadcast(&s_ir_hold.changed);
    }
    return NULL;
}

/* Ends the held key, if any, and returns when its frame on air is out */
static void ir_hold_stop_wait(void) {
    pthread_mutex_lock(&s_ir_hold.lock);
    ir_hold_wait_idle();
    pthread_mutex_unlock(&s_ir_hold.lock);
}

/* Starts a held key; the player frees blob. A key still playing ends first (its frame on air
 * goes out whole). min_parts: repeat parts it sends even when released at once; released: a tap,
 * the key is released already; wait_hold: its repeats wait for its first hold (pressMinRepeats
 * 0), and a blob without a repeat part then sends one frame per hold; step with parts >= 0: after
 * the press, one step per hold (repeatPerHold, see the player); NULL: off. *job_out gets the
 * key's number. -1 without a player thread: blob and step->alt stay the caller's; else they are
 * the player's. */
static int ir_hold_press(const char *key, uint8_t *blob, size_t blob_len, uint8_t ports, int min_parts,
                         int released, int wait_hold, const ir_step_t *step, unsigned *job_out) {
    pthread_mutex_lock(&s_ir_hold.lock);
    if (!s_ir_hold.thread_up) {
        /* timed waits on CLOCK_MONOTONIC (the player's wait for a first hold); nobody waits on
         * the condition before the first key */
        pthread_cond_destroy(&s_ir_hold.changed);
        mono_cond_init(&s_ir_hold.changed);
        pthread_t th;
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
        pthread_attr_setstacksize(&attr, 128 * 1024);
        int err = pthread_create(&th, &attr, ir_hold_thread, NULL);
        pthread_attr_destroy(&attr);
        if (err != 0) {
            pthread_mutex_unlock(&s_ir_hold.lock);
            return -1;
        }
        s_ir_hold.thread_up = 1;
    }
    ir_hold_wait_idle();
    snprintf(s_ir_hold.key, sizeof(s_ir_hold.key), "%s", key);
    s_ir_hold.blob = blob;
    s_ir_hold.blob_len = blob_len;
    s_ir_hold.ports = ports;
    s_ir_hold.min_parts = min_parts;
    s_ir_hold.deadline_ms = ir_hold_now_ms() + HW_IR_HOLD_DEADLINE_MS;
    /* a timed hold plays until its release is due even when its holds come late; counted from
     * now, the hand-over, after the gap the send waited before the press */
    if (!released && s_ir_next_press_hold_ms)
        s_ir_hold.deadline_ms += s_ir_next_press_hold_ms;
    /* a timed hold is held from the start: its repeats do not wait for a hold */
    s_ir_hold.wait_hold = wait_hold && !released && !s_ir_next_press_hold_ms;
    s_ir_hold.per_hold = s_ir_hold.wait_hold && !ir_blob_has_repeat_part(blob, blob_len);
    /* a timed hold streams: no holds come for it */
    if (step && step->parts >= 0 && !released && !s_ir_next_press_hold_ms) {
        s_ir_hold.step = *step;
    } else {
        if (step) ir_free_encoded(step->alt);
        s_ir_hold.step.parts = -1;
        s_ir_hold.step.alt = NULL;
    }
    s_ir_hold.holds = 0;
    s_ir_hold.trace = g_key_trace; /* the player hands it to the hook at the first frame */
    g_key_trace.rx_ms = 0;
    s_ir_next_press_hold_ms = 0;
    s_ir_hold.stop = released ? 1 : 0;
    s_ir_hold.job++;
    if (job_out) *job_out = s_ir_hold.job;
    s_ir_hold.active = 1;
    pthread_cond_broadcast(&s_ir_hold.changed);
    pthread_mutex_unlock(&s_ir_hold.lock);
    return 0;
}

/* Returns when key number job has ended, with its result */
static int ir_hold_wait_job(unsigned job) {
    pthread_mutex_lock(&s_ir_hold.lock);
    while ((int)(s_ir_hold.job_done - job) < 0) pthread_cond_wait(&s_ir_hold.changed, &s_ir_hold.lock);
    int rc = s_ir_hold.job_rc;
    pthread_mutex_unlock(&s_ir_hold.lock);
    return rc;
}

/* The hold of the key that is playing: it goes on for at least another HW_IR_HOLD_DEADLINE_MS
 * (a timed hold's later deadline stays). A hold for any other key, or for none, does nothing. */
static void ir_hold_heartbeat(const char *key) {
    pthread_mutex_lock(&s_ir_hold.lock);
    if (s_ir_hold.active && !s_ir_hold.stop && key && strcmp(s_ir_hold.key, key) == 0) {
        uint64_t now = ir_hold_now_ms();
        uint64_t d = now + HW_IR_HOLD_DEADLINE_MS;
        if (d > s_ir_hold.deadline_ms) s_ir_hold.deadline_ms = d;
        s_ir_hold.holds++;
        s_ir_hold.hold_ms = now;
        pthread_cond_broadcast(&s_ir_hold.changed); /* a player waiting for the first hold */
    }
    pthread_mutex_unlock(&s_ir_hold.lock);
}

/* The release of key (NULL: of whatever plays): it ends after the frame on air. Does not wait. */
static void ir_hold_release(const char *key) {
    pthread_mutex_lock(&s_ir_hold.lock);
    if (s_ir_hold.active && (!key || strcmp(s_ir_hold.key, key) == 0)) {
        s_ir_hold.stop = 1;
        pthread_cond_broadcast(&s_ir_hold.changed); /* a player waiting for the first hold */
    }
    pthread_mutex_unlock(&s_ir_hold.lock);
}



static hw_mqtt_button_handler_t g_mqtt_button_handler = NULL;

void hw_set_mqtt_button_handler(hw_mqtt_button_handler_t handler) {
    g_mqtt_button_handler = handler;
}

static hw_macro_handler_t s_macro_handler = NULL;

void hw_set_macro_handler(hw_macro_handler_t handler) {
    s_macro_handler = handler;
}

static hw_bt_script_handler_t s_bt_script_handler = NULL;

void hw_set_bt_script_handler(hw_bt_script_handler_t handler) {
    s_bt_script_handler = handler;
}

/* A code that can be a key name of hub_btstack ("comma", "ctrl+f"): a text without a scheme in
 * front ("HID:", "G:HID", "PS3:") and no longer than the bt_key action takes. hub_btstack decides
 * whether it is one. */
static int bt_code_may_be_key(const char *code) {
    size_t len = strlen(code);
    return len > 0 && len <= 64 && !strchr(code, ':') && hub_bt_pipe_value_ok(code);
}

int g_dry_run = 0;

__thread int g_live_remote_key = 0;
__thread int g_macro_step = 0;
__thread int g_timed_hold = 0;
__thread int g_key_slot = 0;
__thread int g_key_ir_sent = 0;
__thread int g_key_ir_toggle = -1;

static hw_remote_ir_handler_t s_remote_ir_handler = NULL;

void hw_set_remote_ir_handler(hw_remote_ir_handler_t handler) {
    s_remote_ir_handler = handler;
}

/* A command bound to "RF remote", sent from a screen remote: the key's own remote (g_key_slot),
 * else hub_rf picks one. 0 sent; HW_ERR_REMOTE_IR when no remote can, or none answered. */
static int hw_remote_ir_send(const char *dev_id, const char *command, const char *command_id, int action) {
    if (g_dry_run) {
        printf("[DRY-RUN] IR from the remote: %s/%s action %d\n", dev_id, command, action);
        return 0;
    }
    if (!s_remote_ir_handler) return HW_ERR_REMOTE_IR;
    int rc = s_remote_ir_handler(g_key_slot, dev_id, command, command_id, action, -1);
    return rc == 0 ? 0 : HW_ERR_REMOTE_IR;
}

static int ir_send_press(const char *name, uint8_t *bin, size_t bin_len, uint8_t ports, int parts,
                         const char *held_key, int wait_hold, ir_step_t *step);

/* The header byte of a code given as it is: its N, or 3 when not given or 0 */
static uint8_t given_repeats_byte(int repeats) {
    if (repeats <= 0) return 3;
    return (uint8_t)(repeats > IR_PRESS_MIN_REPEATS_MAX ? IR_PRESS_MIN_REPEATS_MAX : repeats);
}

/* A Pronto code given as it is (POST /api/ir-send and /api/pronto-blast, MQTT) goes out as one
 * press, as a stock Hub sends every press: repeats is its N (negative: not given,
 * IR_PRESS_MIN_REPEATS_DEFAULT), see ir_press_repeat_parts() */
int hw_ir_send_pronto(const char *pronto_hex, uint8_t ports, int repeats) {
    if (!pronto_hex || !pronto_hex[0]) return -1;
    if (ports == 0) return 0; /* 0 = No blasters / IR disabled */

    uint8_t *bin = NULL;
    size_t bin_len = 0;
    int rc = ir_encode_pronto(pronto_hex, given_repeats_byte(repeats), 500, &bin, &bin_len);
    if (rc != 0 || !bin || bin_len == 0) {
        return -2;
    }
    int parts = ir_press_repeat_parts(pronto_hex, bin, bin_len, repeats < 0 ? -1 : repeats);

    uint8_t port_mask = ports;
    if (g_dry_run) {
        printf("[DRY-RUN] IR Pronto simulated: %zu bytes, port_mask 0x%02x, %d repeat part(s) per press\n",
               bin_len, port_mask, parts);
        ir_free_encoded(bin);
        return 0;
    }
    return ir_send_press("pronto", bin, bin_len, port_mask, parts, NULL, 0, NULL);
}

#ifdef TEST_HARNESS
/* Last hw_ir_send_raw() call, for tests/test_ir_raw.py (GET /api/test/ir-raw-last) */
static struct {
    uint32_t freq_hz;
    size_t count;
    uint8_t ports;
    uint8_t repeats;
    uint64_t sum_us;
    uint32_t first[8];
    int calls;
} s_test_last_raw;

cJSON *hw_test_last_raw_json(void) {
    cJSON *o = cJSON_CreateObject();
    cJSON_AddNumberToObject(o, "calls", s_test_last_raw.calls);
    cJSON_AddNumberToObject(o, "frequency", s_test_last_raw.freq_hz);
    cJSON_AddNumberToObject(o, "count", (double)s_test_last_raw.count);
    cJSON_AddNumberToObject(o, "port", s_test_last_raw.ports);
    cJSON_AddNumberToObject(o, "repeats", s_test_last_raw.repeats);
    cJSON_AddNumberToObject(o, "sum_us", (double)s_test_last_raw.sum_us);
    cJSON *first = cJSON_AddArrayToObject(o, "first");
    for (size_t i = 0; i < 8 && i < s_test_last_raw.count; i++) {
        cJSON_AddItemToArray(first, cJSON_CreateNumber(s_test_last_raw.first[i]));
    }
    return o;
}
#endif

/* The parts of one press without the player thread: the start, parts repeat parts, the finish */
static int ir_play_press(const uint8_t *blob, size_t blob_len, uint8_t ports, int parts) {
    return ir_play_blob_session(blob, blob_len, ports, parts, 0, 0, 0, NULL, 0, NULL, NULL, &g_key_trace);
}

int hw_ir_send_raw(uint32_t freq_hz, const uint32_t *timings_us, size_t count, uint8_t ports, uint8_t repeats) {
    if (!timings_us || count == 0) return -1;
#ifdef TEST_HARNESS
    s_test_last_raw.calls++;
    s_test_last_raw.freq_hz = freq_hz;
    s_test_last_raw.count = count;
    s_test_last_raw.ports = ports;
    s_test_last_raw.repeats = repeats;
    s_test_last_raw.sum_us = 0;
    for (size_t i = 0; i < count; i++) {
        s_test_last_raw.sum_us += timings_us[i];
        if (i < 8) s_test_last_raw.first[i] = timings_us[i];
    }
#endif
    if (ports == 0) return 0; /* 0 = No blasters / IR disabled */

    uint8_t *bin = NULL;
    size_t bin_len = 0;
    int rc = ir_encode_raw(freq_hz, timings_us, count, repeats ? repeats : 3, &bin, &bin_len);
    if (rc != 0 || !bin || bin_len == 0) {
        return -2;
    }

    uint8_t port_mask = ports;
    if (g_dry_run) {
        printf("[DRY-RUN] IR Raw simulated: %zu timings (%u Hz), port_mask 0x%02x\n", count, freq_hz, port_mask);
        ir_free_encoded(bin);
        return 0;
    }
    ir_hold_stop_wait(); /* a held key ends for this send */
    int extra_repeats = (repeats > 1) ? (int)(repeats - 1) : 0;
    int ret = ir_play_press(bin, bin_len, port_mask, extra_repeats);

    ir_free_encoded(bin);
    return ret;
}

int hw_ir_cancel(uint8_t ports) {
    (void)ports;
    ir_hold_release(NULL);
    return 0;
}

/* The toggle bit, as a stock Hub keeps it (device.lua toggleByte): one per device and protocol
 * with a toggle bit (RC5 "Toggle", Microsoft 30 Bit, Thomson 12 Bit Toggle, ...), 0 after a
 * start. A press or tap sends the stored bit and then flips it, so a receiver tells a new press
 * of a key from the key held; a held key's repeats are that press's frames and keep its bit.
 * A repeatPerHold step is a new press: it takes the bit too (the held-key player). No device (a
 * keycode sent on its own): 0. */
#define TOGGLE_MAX 32
static struct { char key[128]; int bit; } s_toggles[TOGGLE_MAX];
static pthread_mutex_t s_toggle_lock = PTHREAD_MUTEX_INITIALIZER;

/* The s_toggles key of keycode's toggle bit on device_id, "<device id>/<protocol>": 1, or 0 when
 * it has none (no device, or a protocol without a toggle bit) */
static int toggle_key(const char *device_id, const char *keycode, char *key, size_t key_size) {
    if (!device_id || !device_id[0] || !ir_keycode_has_toggle(keycode)) return 0;
    snprintf(key, key_size, "%s/%.*s", device_id, (int)strcspn(keycode + 2, ":"), keycode + 2);
    return 1;
}

static int toggle_take(const char *device_id, const char *keycode) {
    char key[sizeof(s_toggles[0].key)];
    if (!toggle_key(device_id, keycode, key, sizeof(key))) return 0;
    return toggle_take_key(key);
}

/* A press whose toggle bit a remote chose (it sent the press itself): that bit, and the next
 * press sends the other one */
static int toggle_follow(const char *device_id, const char *keycode, int bit) {
    char key[sizeof(s_toggles[0].key)];
    if (!toggle_key(device_id, keycode, key, sizeof(key))) return 0;
    pthread_mutex_lock(&s_toggle_lock);
    for (int i = 0; i < TOGGLE_MAX; i++) {
        if (!s_toggles[i].key[0]) snprintf(s_toggles[i].key, sizeof(s_toggles[i].key), "%s", key);
        if (strcmp(s_toggles[i].key, key) == 0) {
            s_toggles[i].bit = !bit;
            break;
        }
    }
    pthread_mutex_unlock(&s_toggle_lock);
    return bit ? 1 : 0;
}

/* The bit to send for a press of the toggle bit key, flipped for the next one */
static int toggle_take_key(const char *key) {
    if (!key || !key[0]) return 0;
    int bit = 0;
    pthread_mutex_lock(&s_toggle_lock);
    for (int i = 0; i < TOGGLE_MAX; i++) {
        if (!s_toggles[i].key[0]) snprintf(s_toggles[i].key, sizeof(s_toggles[i].key), "%s", key);
        if (strcmp(s_toggles[i].key, key) == 0) {
            bit = s_toggles[i].bit;
            s_toggles[i].bit = !bit;
            break;
        }
    }
    pthread_mutex_unlock(&s_toggle_lock);
    return bit; /* more than TOGGLE_MAX device/protocol pairs: the others always send 0 */
}

/* One press of an encoded code, as a stock Hub sends a press from every route (irmanager.lua
 * builds one packet for a remote's press and for an app's, the API's or an activity's fire): the
 * start part, parts repeat parts (ir_press_repeat_parts()), the finish part. held_key NULL: a
 * tap, it returns when the press is out; else the press of that key: the send starts and goes
 * on in the player until the release, its repeats waiting for the first hold when wait_hold
 * (ir_press_waits_for_hold()), and stepping once per hold after the press when step is given
 * with parts >= 0 (the device's repeatPerHold). name: the tap's key in the player's log. Takes
 * bin and step->alt. */
static int ir_send_press(const char *name, uint8_t *bin, size_t bin_len, uint8_t ports, int parts,
                         const char *held_key, int wait_hold, ir_step_t *step) {
    unsigned job = 0;
    if (held_key && ir_hold_press(held_key, bin, bin_len, ports, parts, 0, wait_hold, step, NULL) == 0) return 0;
    if (step) {
        ir_free_encoded(step->alt); /* no steps without the player */
        step->alt = NULL;
    }
    if (parts > 0 || ir_blob_has_finish_part(bin, bin_len)) {
        /* the player sends the whole press, so no other send gets between its frames (also a
         * tap with no repeat parts and a finish part: the start, then the finish, as stock's
         * hal sends Microsoft 36 Bit) */
        if (ir_hold_press(held_key ? held_key : name, bin, bin_len, ports, parts, 1, 0, NULL, &job) == 0) {
            return ir_hold_wait_job(job);
        }
        ir_hold_stop_wait(); /* a held key ends for this send */
        int ret = ir_play_press(bin, bin_len, ports, parts);
        ir_free_encoded(bin);
        return ret;
    }
    ir_hold_stop_wait(); /* a held key ends for this send */
    int ret = ir_i2s_blast_blob(bin, bin_len, ports);
    if (ret == 0) key_trace_started(&g_key_trace, KEY_TRANSPORT_IR, ir_i2s_last_start_ms ? ir_i2s_last_start_ms() : 0);

    ir_free_encoded(bin);
    return ret;
}

/* A press of keycode as a stock Hub sends it, with ir_press_repeat_parts() repeat parts for
 * press_min_repeats (negative: not set); held_key as ir_send_press(). device_id: the device the
 * code belongs to, for its toggle bit; NULL: toggle bit 0. per_hold: the device's repeatPerHold,
 * a held key steps once per hold after the press (the held-key player). */
static int ir_send_keycode(const char *keycode, uint8_t ports, uint8_t repeats, int press_min_repeats,
                           const char *held_key, const char *device_id, int per_hold) {
    if (!keycode || !keycode[0]) return -1;
    if (ports == 0) return 0; /* 0 = No blasters / IR disabled */

    uint8_t *bin = NULL;
    size_t bin_len = 0;
    /* the remote sent the press too ("RF remote" and Hub outputs): the same toggle bit as it */
    int toggle = (g_key_ir_sent && g_key_ir_toggle >= 0) ? toggle_follow(device_id, keycode, g_key_ir_toggle)
                                                         : toggle_take(device_id, keycode);
    int rc = ir_encode_harmony_keycode_toggle(keycode, repeats ? repeats : 3, toggle, &bin, &bin_len);
    if (rc != 0 || !bin || bin_len == 0) {
        return -2;
    }
    int parts = ir_press_repeat_parts(keycode, bin, bin_len, press_min_repeats);

    uint8_t port_mask = ports;
    if (g_dry_run) {
        printf("[DRY-RUN] IR Keycode simulated: %s (%zu bytes), port_mask 0x%02x, %d repeat part(s) per press\n",
               keycode, bin_len, port_mask, parts);
        ir_free_encoded(bin);
        return 0;
    }
    ir_step_t step = { -1, NULL, 0, toggle, {0} };
    if (per_hold && held_key) {
        /* a step is the code's shortest press: its press at pressMinRepeats 0. With a toggle bit
         * every step is a new press: the steps that send the other bit send this encoding of it
         * (without it they keep the press's bit) */
        step.parts = ir_press_repeat_parts(keycode, bin, bin_len, 0);
        if (toggle_key(device_id, keycode, step.toggle_key, sizeof(step.toggle_key)) &&
            ir_encode_harmony_keycode_toggle(keycode, repeats ? repeats : 3, !toggle, &step.alt, &step.alt_len) != 0) {
            ir_free_encoded(step.alt);
            step.alt = NULL;
        }
    }
    return ir_send_press(keycode, bin, bin_len, port_mask, parts, held_key,
                         ir_press_waits_for_hold(keycode, bin, bin_len, press_min_repeats), &step);
}

int hw_ir_code_encodes(const char *code) {
    if (!code || !code[0]) return 0;
    uint8_t *bin = NULL;
    size_t bin_len = 0;
    int ok = ir_encode_pronto(code, 3, 500, &bin, &bin_len) == 0 && bin && bin_len > 0;
    ir_free_encoded(bin);
    if (ok || !(strncmp(code, "G:", 2) == 0 || code[0] == 'F' || code[0] == 'f')) return ok;
    bin = NULL;
    bin_len = 0;
    ok = ir_encode_harmony_keycode_toggle(code, 3, 0, &bin, &bin_len) == 0 && bin && bin_len > 0;
    ir_free_encoded(bin);
    return ok;
}

/* A keycode given as it is (a G: or Pronto code in POST /api/ir-send, a learned code to test)
 * goes out as one press: repeats is its N (negative: not given, IR_PRESS_MIN_REPEATS_DEFAULT).
 * A learned code still goes out once. */
int hw_ir_send_harmony_keycode(const char *keycode, uint8_t ports, int repeats) {
    return ir_send_keycode(keycode, ports, given_repeats_byte(repeats), repeats < 0 ? -1 : repeats, NULL, NULL, 0);
}

/* The default host of instance inst (bthid_host_target, written by its hub_btstack at the last
 * pairing) in out ("" when none) */
static void default_bt_host(const char *inst, char *out, size_t outlen) {
    char path[108];
    out[0] = '\0';
    if (bt_instance_path(path, sizeof(path), inst, "/data/harmony/bthid_host_target") != 0) return;
    FILE *tf = fopen(path, "r");
    if (!tf) return;
    char line[128], addr[32] = {0};
    while (fgets(line, sizeof(line), tf)) {
        if (strncmp(line, "bdaddr=", 7) == 0) sscanf(line + 7, "%31s", addr);
    }
    fclose(tf);
    snprintf(out, outlen, "%s", addr);
}

/* Opens the key pipe of hub_btstack instance inst for writing (-1 when it is not there) */
static int open_bt_pipe(const char *inst) {
    char path[108];
    if (bt_instance_path(path, sizeof(path), inst, HUB_BTHID_FIFO) != 0) return -1;
    return open(path, O_WRONLY | O_NONBLOCK);
}

static int is_bt_device_connected(const char *inst, const char *target_bdaddr) {
    char path[108];
    if (bt_instance_path(path, sizeof(path), inst, "/tmp/bthid_status") != 0) return 0;
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    char buf[512];
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = '\0';
    if (!strstr(buf, "\"state\":\"listening\"")) return 0;
    if (target_bdaddr && target_bdaddr[0]) {
        return (strcasestr(buf, target_bdaddr) != NULL);
    }
    return 1;
}

/* A device's id as text ("" when it has none) */
static void device_id_text(const cJSON *dev, char *out, size_t len) {
    const cJSON *j_id = cJSON_GetObjectItemCaseSensitive(dev, "id");
    out[0] = '\0';
    if (j_id && cJSON_IsNumber(j_id)) snprintf(out, len, "%ld", (long)j_id->valuedouble);
    else if (j_id && cJSON_IsString(j_id) && j_id->valuestring) snprintf(out, len, "%s", j_id->valuestring);
}

/*
 * The device a command is for. match_mode 1 = id, 2 = name (any case), 0 = id or name. For 0
 * every id is tried before any name: in one pass the first device whose id OR name matched won,
 * so a device named after another device's id (a switch called "2") took that device's commands.
 * id_out (may be NULL) receives the device's id.
 */
static cJSON *find_device(const cJSON *devs, const char *target, int match_mode, char *id_out, size_t id_len) {
    if (!devs || !target || !target[0]) return NULL;
    cJSON *dev = NULL;
    char id_str[64];
    if (match_mode != 2) {
        cJSON_ArrayForEach(dev, devs) {
            device_id_text(dev, id_str, sizeof(id_str));
            if (id_str[0] && strcmp(id_str, target) == 0) {
                if (id_out) snprintf(id_out, id_len, "%s", id_str);
                return dev;
            }
        }
    }
    if (match_mode != 1) {
        cJSON_ArrayForEach(dev, devs) {
            const cJSON *j_name = cJSON_GetObjectItemCaseSensitive(dev, "name");
            if (j_name && cJSON_IsString(j_name) && j_name->valuestring && j_name->valuestring[0] &&
                strcasecmp(j_name->valuestring, target) == 0) {
                if (id_out) device_id_text(dev, id_out, id_len);
                return dev;
            }
        }
    }
    return NULL;
}

static void check_and_trigger_bt_reconnect_for_command(const cJSON *devs, const char *executed_dev_id, const char *executed_dev_name, const char *executed_cmd) {
    if (!devs || !executed_cmd || !executed_cmd[0]) return;

    /* Do not trigger BT reconnect while stopping or in PowerOff */
    if (orch_get_state() == ORCH_STATE_STOPPING || strcmp(orch_get_current_activity(), "-1") == 0) {
        return;
    }

    /* Do not trigger BT reconnect for power-down or standby commands */
    if (strcasecmp(executed_cmd, "PowerOff") == 0 ||
        strcasecmp(executed_cmd, "Sleep") == 0 ||
        strcasecmp(executed_cmd, "PowerToggle") == 0 ||
        strcasecmp(executed_cmd, "Power") == 0 ||
        strcasecmp(executed_cmd, "Standby") == 0) {
        return;
    }

    const cJSON *item = NULL;
    cJSON_ArrayForEach(item, devs) {
        const cJSON *dev = item;

        int is_bt = 0;
        cJSON *j_type = cJSON_GetObjectItemCaseSensitive(dev, "type");
        if (j_type && cJSON_IsString(j_type) && j_type->valuestring) {
            if (strcasecmp(j_type->valuestring, "BT") == 0 ||
                strcasecmp(j_type->valuestring, "Bluetooth") == 0 ||
                strcasecmp(j_type->valuestring, "BTHID") == 0 ||
                strcasestr(j_type->valuestring, "bluetooth") != NULL) {
                is_bt = 1;
            }
        }

        cJSON *j_bta = cJSON_GetObjectItemCaseSensitive(dev, "bdaddr");
        if (!j_bta) j_bta = cJSON_GetObjectItemCaseSensitive(dev, "btHost");
        if (j_bta && cJSON_IsString(j_bta) && j_bta->valuestring && hub_valid_bdaddr(j_bta->valuestring)) {
            is_bt = 1;
        }

        if (cJSON_GetObjectItemCaseSensitive(dev, "btAutoReconnect") ||
            cJSON_GetObjectItemCaseSensitive(dev, "btTriggerCommandName")) {
            is_bt = 1;
        }

        if (!is_bt) continue;

        cJSON *j_rec = cJSON_GetObjectItemCaseSensitive(dev, "btAutoReconnect");
        if (j_rec) {
            int rec_val = cJSON_IsNumber(j_rec) ? (int)j_rec->valuedouble : (cJSON_IsBool(j_rec) ? (cJSON_IsTrue(j_rec) ? 1 : 0) : (j_rec->valuestring ? atoi(j_rec->valuestring) : 1));
            if (rec_val == 0) continue;
        }

        char cur_id[64] = {0};
        cJSON *jid = cJSON_GetObjectItemCaseSensitive(dev, "id");
        if (jid) {
            if (cJSON_IsNumber(jid)) snprintf(cur_id, sizeof(cur_id), "%ld", (long)jid->valuedouble);
            else if (cJSON_IsString(jid) && jid->valuestring) strncpy(cur_id, jid->valuestring, sizeof(cur_id) - 1);
        }

        char cur_name[64] = {0};
        cJSON *jnm = cJSON_GetObjectItemCaseSensitive(dev, "name");
        if (jnm && cJSON_IsString(jnm) && jnm->valuestring) {
            utf8_copy(cur_name, sizeof(cur_name), jnm->valuestring); /* cut as dev_name of a command */
        }

        int target_dev_delay = -1;
        cJSON *jd_dly = cJSON_GetObjectItemCaseSensitive(dev, "btReconnectDelaySec");
        if (jd_dly) {
            if (cJSON_IsNumber(jd_dly) && jd_dly->valuedouble >= 0) target_dev_delay = (int)jd_dly->valuedouble;
            else if (cJSON_IsString(jd_dly) && jd_dly->valuestring && jd_dly->valuestring[0]) target_dev_delay = atoi(jd_dly->valuestring);
        }

        int dur = 0;
        cJSON *jd_dur = cJSON_GetObjectItemCaseSensitive(dev, "btReconnectDurationSec");
        if (jd_dur) {
            if (cJSON_IsNumber(jd_dur) && jd_dur->valuedouble > 0) dur = (int)jd_dur->valuedouble;
            else if (cJSON_IsString(jd_dur) && jd_dur->valuestring) dur = atoi(jd_dur->valuestring);
        }
        if (dur < 0) dur = 0; /* 0, not set: no limit */

        char trig_did_buf[64] = {0};
        cJSON *j_trig_dev = cJSON_GetObjectItemCaseSensitive(dev, "btTriggerDeviceId");
        if (j_trig_dev) {
            if (cJSON_IsString(j_trig_dev) && j_trig_dev->valuestring) {
                utf8_copy(trig_did_buf, sizeof(trig_did_buf), j_trig_dev->valuestring);
            } else if (cJSON_IsNumber(j_trig_dev)) {
                snprintf(trig_did_buf, sizeof(trig_did_buf), "%ld", (long)j_trig_dev->valuedouble);
            }
        }
        const char *trig_did = trig_did_buf;

        char trig_cmd_buf[64] = {0};
        cJSON *j_trig_cmd = cJSON_GetObjectItemCaseSensitive(dev, "btTriggerCommandName");
        if (j_trig_cmd) {
            if (cJSON_IsString(j_trig_cmd) && j_trig_cmd->valuestring) {
                strncpy(trig_cmd_buf, j_trig_cmd->valuestring, sizeof(trig_cmd_buf) - 1);
            } else if (cJSON_IsNumber(j_trig_cmd)) {
                snprintf(trig_cmd_buf, sizeof(trig_cmd_buf), "%ld", (long)j_trig_cmd->valuedouble);
            }
        }
        const char *trig_cmd = trig_cmd_buf;

        /* If colon is in trig_cmd (e.g. "deviceId:PowerOn" or "MQTT:PowerOn"), separate them */
        const char *colon = strchr(trig_cmd, ':');
        if (colon) {
            if (!trig_did[0]) {
                size_t did_len = (size_t)(colon - trig_cmd);
                if (did_len >= sizeof(trig_did_buf)) did_len = sizeof(trig_did_buf) - 1;
                strncpy(trig_did_buf, trig_cmd, did_len);
                trig_did_buf[did_len] = '\0';
                trig_did = trig_did_buf;
            }
            trig_cmd = colon + 1;
        }

        int should_reconnect = 0;
        int dly = 0;

        if (trig_cmd[0]) {
            if (strcasecmp(executed_cmd, trig_cmd) == 0) {
                int match_dev = 1;
                if (trig_did && trig_did[0]) {
                    match_dev = 0;
                    if (executed_dev_id && (strcmp(executed_dev_id, trig_did) == 0 || strcasecmp(executed_dev_id, trig_did) == 0)) match_dev = 1;
                    if (!match_dev && executed_dev_name && (strcmp(executed_dev_name, trig_did) == 0 || strcasecmp(executed_dev_name, trig_did) == 0)) match_dev = 1;
                }
                if (match_dev) {
                    should_reconnect = 1;
                    dly = (target_dev_delay >= 0) ? target_dev_delay : 2;
                }
            }
        }

        /* Fallback: any button press sent directly to this BT device */
        if (!should_reconnect) {
            int is_target_dev = 0;
            if (executed_dev_id && cur_id[0] && (strcmp(executed_dev_id, cur_id) == 0 || strcasecmp(executed_dev_id, cur_id) == 0)) is_target_dev = 1;
            if (!is_target_dev && executed_dev_name && cur_name[0] && (strcmp(executed_dev_name, cur_name) == 0 || strcasecmp(executed_dev_name, cur_name) == 0)) is_target_dev = 1;
            if (is_target_dev) {
                should_reconnect = 1;
                dly = 0; /* Button press: 0 delay for immediate reconnect */
            }
        }

        if (!should_reconnect) continue;

        char target_bdaddr[32] = {0};
        if (j_bta && cJSON_IsString(j_bta) && j_bta->valuestring && hub_valid_bdaddr(j_bta->valuestring)) {
            strncpy(target_bdaddr, j_bta->valuestring, sizeof(target_bdaddr) - 1);
        }

        /* config/devices.json is the only device-to-host mapping: without an address there,
         * bt_reconnect.sh and hub_btstack use the default host (bthid_host_target) */

        HUB_LOG_DEV("BT reconnect trigger: device='%s' (id=%s, target=%s) delay=%ds dur=%ds (triggered by cmd='%s' on dev='%s' id='%s')",
               cur_name[0] ? cur_name : "BT-Device", cur_id,
               target_bdaddr[0] ? target_bdaddr : "auto",
               dly, dur, executed_cmd,
               executed_dev_name ? executed_dev_name : "",
               executed_dev_id ? executed_dev_id : "");

        /* the hub_btstack of the device's adapter (bt_route.h) */
        bt_inst_id_t inst;
        bt_route_device(dev, BT_ROLE_HID_HOST, inst);
        if (dly > 0 && g_dry_run) {
            /* dry run: the delayed reconnect script is not started (the immediate one below goes
             * through hub_send_btstack_cmd(), which prints it) */
            printf("[DRY-RUN] BT reconnect simulated: %s in %ds\n", target_bdaddr[0] ? target_bdaddr : "default host", dly);
        } else if (dly > 0) {
            char sh_cmd[256];
            snprintf(sh_cmd, sizeof(sh_cmd),
                     "/data/harmony/bt_reconnect.sh %s %d %d %s >/dev/null 2>&1 &",
                     target_bdaddr[0] ? target_bdaddr : "\"\"", dur, dly, inst);
            system(sh_cmd);
        } else {
            if (target_bdaddr[0] && is_bt_device_connected(inst, target_bdaddr)) {
                HUB_LOG_DEV("BT device '%s' (%s) already connected, skipping immediate reconnect",
                       cur_name[0] ? cur_name : "BT-Device", target_bdaddr);
            } else {
                char cmd[128];
                if (target_bdaddr[0]) snprintf(cmd, sizeof(cmd), "connect_host %s %d\n", target_bdaddr, dur);
                else snprintf(cmd, sizeof(cmd), "connect_host %d\n", dur);
                hub_send_btstack_cmd_to(inst, cmd);
            }
        }
    }
}

/* One command as infrared: the code of an IR device's command, or the infrared alternative of a
 * plugin device's command (cmd_ir_alt.h). A press starts the code and returns; the player
 * repeats it until the release. A hold is only the heartbeat of the key that plays and sends
 * nothing itself: each one used to be another blocking send, so a held key reached the device as
 * separate bursts. default_repeats: when the command has no "repeats" (1..20). */
static int send_ir_command(const cJSON *target_dev, const cJSON *target_cmd, const char *keycode, uint8_t ir_ports,
                           const char *dev_id, const char *command, int action, uint8_t default_repeats) {
    char held_key[200];
    snprintf(held_key, sizeof(held_key), "%s/%s", dev_id, command);
    /* a command's own port (Emitter Port of the saved command) before the device's */
    uint8_t cmd_ports = ir_ports;
    cJSON *j_cport = cJSON_GetObjectItemCaseSensitive(target_cmd, "port");
    if (cJSON_IsNumber(j_cport) && j_cport->valuedouble >= 1 && j_cport->valuedouble <= IR_PORT_VALID) {
        cmd_ports = (uint8_t)j_cport->valuedouble;
    }
    /* "RF remote" (IR_PORT_REMOTE): a screen remote sends it. Done when the key came from a
     * remote that sent it itself (g_key_ir_sent), else hub_rf asks one. The bit never reaches
     * the Hub's outputs: masked with them, an empty rest would mean every output. */
    int remote_rc = 0, remote_only = 0;
    if (cmd_ports & IR_PORT_REMOTE) {
        cmd_ports &= IR_PORT_ALL;
        remote_only = cmd_ports == 0;
        if (!g_key_ir_sent && action != HW_BTN_ACTION_REPEAT) {
            const cJSON *j_cid = cJSON_GetObjectItemCaseSensitive(target_cmd, "id");
            remote_rc = hw_remote_ir_send(dev_id, command, cJSON_IsString(j_cid) ? j_cid->valuestring : NULL, action);
            if (remote_rc != 0 && !remote_only)
                printf("[!] IR '%s' of device '%s': the remote did not send it (%d); the Hub's outputs still do\n",
                       command, dev_id, remote_rc);
        }
        if (remote_only) return action == HW_BTN_ACTION_RELEASE || action == HW_BTN_ACTION_REPEAT ? 0 : remote_rc;
    }
    if (action == HW_BTN_ACTION_RELEASE) {
        ir_hold_release(held_key);
        return 0;
    }
    if (action == HW_BTN_ACTION_REPEAT) {
        ir_hold_heartbeat(held_key);
        return 0;
    }
    uint8_t repeats = default_repeats;
    cJSON *j_rep = cJSON_GetObjectItemCaseSensitive(target_cmd, "repeats");
    if (j_rep && cJSON_IsNumber(j_rep) && j_rep->valuedouble > 0 && j_rep->valuedouble <= 20) {
        repeats = (uint8_t)j_rep->valuedouble;
    }
    /* The command's "repeats" is kept in the code's header only: how many frames a press
     * sends comes from the device's pressMinRepeats, as on a stock Hub */
    int press_min_repeats = -1; /* not set: IR_PRESS_MIN_REPEATS_DEFAULT */
    cJSON *j_pmr = cJSON_GetObjectItemCaseSensitive(target_dev, "pressMinRepeats");
    if (cJSON_IsNumber(j_pmr) && j_pmr->valuedouble >= 0 && j_pmr->valuedouble <= IR_PRESS_MIN_REPEATS_MAX) {
        press_min_repeats = (int)j_pmr->valuedouble;
    }
    /* a held key steps once per hold of the remote instead of streaming (the held-key player) */
    int per_hold = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(target_dev, "repeatPerHold"));
    return ir_send_keycode(keycode, cmd_ports, repeats, press_min_repeats,
                           action == HW_BTN_ACTION_PRESS ? held_key : NULL, dev_id, per_hold);
}

/* ---- Home Assistant commands (docs/API.md 12.1, 12.3, 12.4) ----------------------------- */

__thread ha_send_ctx_t *g_ha_ctx;
static hw_ha_hooks_t s_ha_hooks;
static hw_state_hooks_t s_state_hooks;

void hw_set_state_hooks(const hw_state_hooks_t *hooks) {
    if (hooks) s_state_hooks = *hooks;
    else memset(&s_state_hooks, 0, sizeof(s_state_hooks));
}

void hw_set_ha_hooks(const hw_ha_hooks_t *hooks) {
    if (hooks) s_ha_hooks = *hooks;
    else memset(&s_ha_hooks, 0, sizeof(s_ha_hooks));
}

int hw_send_result_http(int rc, const char **text) {
    const char *t = NULL;
    int code = 0;
    switch (rc) {
    case 0: code = 200; break;
    case HW_ERR_HA_BY_NAME: code = 400; t = "address Home Assistant devices by id"; break;
    case HW_ERR_HA_NOT_EXPORTED: code = 409; t = HW_ERR_HA_NOT_EXPORTED_TEXT; break;
    case HW_ERR_HA_NO_BRIDGE: code = 503; t = HW_ERR_HA_NO_BRIDGE_TEXT; break;
    case HW_ERR_HA_TOO_MANY: code = 503; t = HW_ERR_HA_TOO_MANY_TEXT; break;
    case HW_ERR_HA_AUTH_OFF: code = 403; t = HW_ERR_HA_AUTH_OFF_TEXT; break;
    case HW_ERR_HA_MQTT_LOGIN: code = 403; t = HW_ERR_HA_MQTT_LOGIN_TEXT; break;
    case HW_ERR_HA_LEGACY: code = 403; t = HW_ERR_HA_LEGACY_TEXT; break;
    case HW_ERR_HA_VALUE_REQUIRED: code = 400; t = "value required"; break;
    /* a Home Assistant slider or select value the command does not take, or a plugin command's
     * value outside its range: both senders answered it before this table had it */
    case HW_ERR_VALUE_RANGE: code = 400; t = "value out of range"; break;
    /* a plugin command with a range sent without a value (an activity step, a Help answer):
     * nothing went out, as POST /api/ir-send and send_command answer it */
    case HW_ERR_VALUE_MISSING: code = 400; t = "value required (the command has a range)"; break;
    case HW_ERR_HA_BY_RANGE: code = 400; t = "by out of range"; break;
    case HW_ERR_HA_NO_BY: code = 400; t = "the command cannot be changed by a step"; break;
    case HW_ERR_VALUE_NOT_INT: code = 400; t = "value must be an integer"; break;
    /* an infrared command without a code (an activity step, a Help answer): nothing went out,
     * as POST /api/ir-send and send_command answer it */
    case HW_ERR_NO_CODE: code = 409; t = HW_ERR_NO_CODE_TEXT; break;
    case HW_ERR_BT_SCRIPT_BUSY: code = 503; t = "another Bluetooth script is still running"; break;
    case HW_ERR_BT_SCRIPT_BAD: code = 409; t = "the Bluetooth script has a line that is no TEXT, KEY or WAIT step"; break;
    /* a command bound to "RF remote" only, and no remote sent it */
    case HW_ERR_REMOTE_IR: code = 504; t = HW_ERR_REMOTE_IR_TEXT; break;
    default: break;
    }
    if (text) *text = t;
    return code;
}

static int ha_unexported(const cJSON *item) {
    return cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(item, "ha"), "exported"));
}

static void step_device_id(const cJSON *st, const char *own_device, char *out, size_t len);

static const char *json_text(const cJSON *o, const char *k) {
    const cJSON *j = cJSON_GetObjectItemCaseSensitive(o, k);
    return (cJSON_IsString(j) && j->valuestring) ? j->valuestring : "";
}

/* 1 when a send of cmd on dev goes to Home Assistant: a HomeAssistant device, or a Combined
 * device's "ha" command */
static int routes_to_ha(const cJSON *dev, const cJSON *cmd) {
    return device_is_home_assistant(dev) ||
           (cmd && device_is_combined(dev) && device_command_transport(dev, cmd) == DEV_TR_HA);
}

/* The Home Assistant command a send of cmd on dev lands on: the device's own, or for a Combined
 * device's "ha" command the exported command its ha {device, key} names (12.3: "sent through that
 * device, with its rules"). 0, -6 (the command it points at is gone), or HW_ERR_HA_NOT_EXPORTED
 * (exported false on that device or command). */
static int ha_resolve(const cJSON *devs, const cJSON *dev, const cJSON *cmd, ha_cmd_t *out) {
    memset(out, 0, sizeof(*out));
    if (!device_is_home_assistant(dev)) {
        const cJSON *ref = cJSON_GetObjectItemCaseSensitive(cmd, "ha");
        const cJSON *rd = cJSON_GetObjectItemCaseSensitive(ref, "device");
        const char *rkey = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(ref, "key"));
        char rid[32] = "";
        if (cJSON_IsString(rd) && rd->valuestring) snprintf(rid, sizeof(rid), "%s", rd->valuestring);
        else if (cJSON_IsNumber(rd)) snprintf(rid, sizeof(rid), "%ld", (long)rd->valuedouble);
        dev = NULL;
        cmd = NULL;
        const cJSON *d;
        cJSON_ArrayForEach(d, devs) {
            char did[32];
            device_id_text(d, did, sizeof(did));
            if (rid[0] && strcmp(did, rid) == 0 && device_is_home_assistant(d)) {
                dev = d;
                break;
            }
        }
        const cJSON *c;
        const cJSON *dcmds = dev ? cJSON_GetObjectItemCaseSensitive(dev, "commands") : NULL;
        cJSON_ArrayForEach(c, dcmds) {
            const char *k = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(c, "ha"), "key"));
            if (rkey && k && strcmp(k, rkey) == 0) {
                cmd = c;
                break;
            }
        }
        if (!dev || !cmd) return -6;
    }
    if (!cmd) return -6;
    device_id_text(dev, out->device, sizeof(out->device));
    snprintf(out->device_key, sizeof(out->device_key), "%s",
             json_text(cJSON_GetObjectItemCaseSensitive(dev, "ha"), "key"));
    snprintf(out->device_name, sizeof(out->device_name), "%s", json_text(dev, "name"));
    snprintf(out->command, sizeof(out->command), "%s", json_text(cmd, "name"));
    snprintf(out->command_key, sizeof(out->command_key), "%s",
             json_text(cJSON_GetObjectItemCaseSensitive(cmd, "ha"), "key"));
    const char *kind = json_text(cmd, "kind");
    snprintf(out->kind, sizeof(out->kind), "%s", kind[0] ? kind : "button");
    const cJSON *jc = cJSON_GetObjectItemCaseSensitive(cmd, "class");
    ha_command_class(cJSON_IsString(jc) ? jc->valuestring : NULL, out->command, out->cls, sizeof(out->cls));
    /* the options of a select, for the value check: kept in the device list, read by the caller.
     * The fields are filled for a command that is not exported too (a save checks its value). */
    return (ha_unexported(dev) || ha_unexported(cmd)) ? HW_ERR_HA_NOT_EXPORTED : 0;
}

/* A select value a catalog could offer as an option (ha_catalog.c check_cmd_fields): 1 to
 * HA_OPTION_MAX bytes without '<', '>' or control characters */
static int ha_option_text_ok(const cJSON *v) {
    if (!cJSON_IsString(v) || !v->valuestring) return 0;
    size_t n = strlen(v->valuestring);
    if (n < 1 || n > HA_OPTION_MAX) return 0;
    for (const unsigned char *p = (const unsigned char *)v->valuestring; *p; p++) {
        if (*p < 0x20 || *p == 0x7f || *p == '<' || *p == '>') return 0;
    }
    return 1;
}

/* The stored command hc lands on: cmd, or the one a Combined device's "ha" command points at */
static const cJSON *ha_target_command(const cJSON *devs, const cJSON *dev, const cJSON *cmd, const ha_cmd_t *hc) {
    if (device_is_home_assistant(dev)) return cmd;
    const cJSON *d, *c;
    cJSON_ArrayForEach(d, devs) {
        char did[32];
        device_id_text(d, did, sizeof(did));
        if (strcmp(did, hc->device) != 0) continue;
        cJSON_ArrayForEach(c, cJSON_GetObjectItemCaseSensitive(d, "commands"))
            if (strcmp(json_text(cJSON_GetObjectItemCaseSensitive(c, "ha"), "key"), hc->command_key) == 0) return c;
        break;
    }
    return NULL;
}

/* "by" of a slider (12.4), given instead of a value: how much it changes, in percent, or in the
 * slider's own unit. 0 and hc's by, or HW_ERR_HA_BY_RANGE, HW_ERR_HA_NO_BY. at_save: the catalog of
 * the moment need not mark the slider, as with an option it dropped; its press is checked. */
static int ha_by_check(const cJSON *devs, const cJSON *dev, const cJSON *cmd, ha_cmd_t *hc, const cJSON *v,
                       const cJSON *by, int at_save) {
    if (strcmp(hc->kind, "slider") != 0) return HW_ERR_HA_NO_BY;
    if ((v && !cJSON_IsNull(v)) || !cJSON_IsNumber(by) || !(by->valuedouble >= -HA_BY_MAX && by->valuedouble <= HA_BY_MAX) ||
        by->valuedouble == 0)
        return HW_ERR_HA_BY_RANGE;
    const cJSON *target_cmd = ha_target_command(devs, dev, cmd, hc);
    if (!at_save && !cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(target_cmd, "by"))) return HW_ERR_HA_NO_BY;
    hc->has_by = 1;
    hc->by = by->valuedouble;
    /* a slider with a unit is a thermostat's target: one step for each press */
    hc->by_repeats = !json_text(target_cmd, "unit")[0];
    return 0;
}

/* The value of a Home Assistant slider or select (12.4 "Values"), the one check every sender and
 * every save uses: 0 (a command of another kind takes none, whatever is given), or
 * HW_ERR_HA_VALUE_REQUIRED, HW_ERR_VALUE_RANGE. hc is the command ha_resolve() found; on 0 for a
 * slider or select it gets the value (num or str, has_value). at_save: a binding or step being
 * saved, whose select option need not be among the current catalog's options: a media player's
 * source list changes (often while it is off), and an option it drops may come back. Such a
 * binding is saved; its press is checked against the catalog of that moment (12.4). by: given
 * instead of the value (ha_by_check()). */
static int ha_value_check(const cJSON *devs, const cJSON *dev, const cJSON *cmd, ha_cmd_t *hc, const cJSON *v,
                          const cJSON *by, int at_save) {
    int slider = strcmp(hc->kind, "slider") == 0, select = strcmp(hc->kind, "select") == 0;
    if (!slider && !select) return 0;
    if (by && !cJSON_IsNull(by)) return ha_by_check(devs, dev, cmd, hc, v, by, at_save);
    if (!v || cJSON_IsNull(v)) return HW_ERR_HA_VALUE_REQUIRED;
    if (slider) {
        if (!cJSON_IsNumber(v) || !(v->valuedouble >= 0.0 && v->valuedouble <= 1.0)) return HW_ERR_VALUE_RANGE;
        hc->num = v->valuedouble;
    } else if (at_save) {
        if (!ha_option_text_ok(v)) return HW_ERR_VALUE_RANGE;
        snprintf(hc->str, sizeof(hc->str), "%s", v->valuestring);
    } else {
        /* the options of the command the send lands on */
        const cJSON *target_cmd = ha_target_command(devs, dev, cmd, hc);
        int found = 0;
        const cJSON *o;
        const cJSON *opts = target_cmd ? cJSON_GetObjectItemCaseSensitive(target_cmd, "options") : NULL;
        cJSON_ArrayForEach(o, opts) {
            if (cJSON_IsString(v) && cJSON_IsString(o) && strcmp(o->valuestring, v->valuestring) == 0) found = 1;
        }
        if (!found) return HW_ERR_VALUE_RANGE;
        snprintf(hc->str, sizeof(hc->str), "%s", v->valuestring);
    }
    hc->has_value = 1;
    return 0;
}

/* The gates of 12.1 and the value of 12.4, for a Home Assistant command of the calling thread's
 * context. A release sends nothing: only the refusals of the sender count for it. The order:
 * port 8088, authentication off, MQTT without a login (403), the value (400), no bridge (503). */
static int ha_gates(const cJSON *devs, const cJSON *dev, const cJSON *cmd, ha_cmd_t *hc, int action) {
    ha_send_ctx_t *ctx = g_ha_ctx;
    /* the route, not the origin: Help's answer shows origin repair but came over this route */
    int route = ctx ? ctx->route : HA_ORIGIN_API;
    if (route == HA_ORIGIN_LEGACY) return HW_ERR_HA_LEGACY;
    if (s_ha_hooks.auth_enabled && !s_ha_hooks.auth_enabled()) return HW_ERR_HA_AUTH_OFF;
    if (route == HA_ORIGIN_MQTT && !(ctx && ctx->mqtt_login)) return HW_ERR_HA_MQTT_LOGIN;
    /* a release sends nothing; a hold is not checked again (only a step command or a "by" steps on
     * a hold, ha_command.c): the press carried the value */
    if (action == HW_BTN_ACTION_RELEASE || action == HW_BTN_ACTION_REPEAT) {
        /* which of a slider's held keys this is; any other command ignores a "by", as its press did */
        hc->has_by = ctx && strcmp(hc->kind, "slider") == 0 && cJSON_IsNumber(ctx->by);
        if (hc->has_by) hc->by = ctx->by->valuedouble;
    }
    if (action == HW_BTN_ACTION_RELEASE) return 0;
    if (action != HW_BTN_ACTION_REPEAT) {
        int vrc = ha_value_check(devs, dev, cmd, hc, ctx ? ctx->value : NULL, ctx ? ctx->by : NULL, 0);
        if (vrc != 0) return vrc;
    }
    if (!s_ha_hooks.connected || !s_ha_hooks.connected()) return HW_ERR_HA_NO_BRIDGE;
    return 0;
}

static const char *ha_refusal_why(int rc) {
    const char *t = NULL;
    hw_send_result_http(rc, &t);
    return rc == -6 ? "the command it points at is gone" : rc == HW_ERR_VALUE_RANGE ? "value out of range" : t ? t : "";
}

/* ---- The device_command event of a send (docs/API.md section 14, device_command.h) ------- */

/* A command step of the device's power-on (on 1) or power-off sequence names command */
static int in_power_sequence(const cJSON *dev, const char *dev_id, const char *command, int on) {
    const cJSON *st;
    cJSON_ArrayForEach(st, cJSON_GetObjectItemCaseSensitive(dev, on ? "powerOnSequence" : "powerOffSequence")) {
        const char *type = json_text(st, "type");
        char id[32];
        step_device_id(st, NULL, id, sizeof(id));
        if (strcasecmp(type, "Delay") != 0 && strcasecmp(type, "BTCommand") != 0 &&
            (!id[0] || strcmp(id, dev_id) == 0) && strcasecmp(json_text(st, "command"), command) == 0)
            return 1;
    }
    return 0;
}

/* The device's power-on (on 1) or power-off sequence has a command of the device that does only that
 * (seq_is_discrete() of orchestrator_queue.c) */
static int sequence_is_discrete(const cJSON *dev, const char *dev_id, int on) {
    const cJSON *c;
    cJSON_ArrayForEach(c, cJSON_GetObjectItemCaseSensitive(dev, "commands")) {
        char cls[16];
        const char *name = json_text(c, "name");
        ha_command_class(json_text(c, "class"), name, cls, sizeof(cls));
        if (strcmp(cls, on ? "power_on" : "power_off") == 0 && in_power_sequence(dev, dev_id, name, on)) return 1;
    }
    return 0;
}

/* What the command does to its device's power or input: by its class, as cmd_is_power() of
 * orchestrator_queue.c tells it, else what the step that sends it says (ha_send_ctx_t), which also
 * knows which way its toggle goes and where a menu walk ends. *input: the name in the device's
 * "inputs" it selects (sr_input_key()), 0 when it cannot be told */
static sr_kind_t command_does(const cJSON *dev, const char *dev_id, const cJSON *cmd, const char *command,
                              const ha_cmd_t *ha, uint32_t *input) {
    const char *cls = ha_command_class_id(json_text(cmd, "class"));
    char by_name[16];
    int does = g_ha_ctx ? g_ha_ctx->does : SR_CMD_NONE;
    *input = 0;
    if (!cls && ha) cls = ha->cls;
    if (!cls && in_power_sequence(dev, dev_id, command, 1) && in_power_sequence(dev, dev_id, command, 0) &&
        !(sequence_is_discrete(dev, dev_id, 1) && sequence_is_discrete(dev, dev_id, 0))) cls = "power_toggle";
    if (!cls) {
        ha_command_class(NULL, command, by_name, sizeof(by_name));
        cls = by_name;
    }
    if (strcmp(cls, "power_on") == 0) return SR_CMD_ON;
    if (strcmp(cls, "power_off") == 0) return SR_CMD_OFF;
    if (strcmp(cls, "power_toggle") == 0) return does == SR_CMD_ON || does == SR_CMD_OFF ? (sr_kind_t)does : SR_CMD_TOGGLE;
    if (does == SR_CMD_INPUT && g_ha_ctx->does_input) {
        *input = g_ha_ctx->does_input;
        return SR_CMD_INPUT;
    }
    if (ha && strcmp(ha->kind, "select") == 0) {
        if (strcmp(cls, "input") == 0) *input = sr_input_key(ha->str);
    } else {
        const cJSON *e;
        cJSON_ArrayForEach(e, cJSON_GetObjectItemCaseSensitive(dev, "inputs")) {
            if (strcasecmp(json_text(e, "command"), command) != 0) continue;
            *input = sr_input_key(json_text(e, "name"));
            break;
        }
    }
    if (*input || strcmp(cls, "input") == 0) return SR_CMD_INPUT;
    return (sr_kind_t)does;
}

/* The input command_does() found, by name: as the device's "inputs" spell it, else as the select says it */
static const char *input_name(const cJSON *dev, uint32_t key, const ha_cmd_t *ha) {
    const cJSON *e;
    if (!key) return NULL;
    cJSON_ArrayForEach(e, cJSON_GetObjectItemCaseSensitive(dev, "inputs")) {
        const char *name = json_text(e, "name");
        if (name[0] && sr_input_key(name) == key) return name;
    }
    return ha && strcmp(ha->kind, "select") == 0 && sr_input_key(ha->str) == key ? ha->str : NULL;
}

static __thread unsigned t_noted_seq;

/* The command goes out now: device_state.c counts it when it switches the power or the input */
static void command_noted(const cJSON *dev, const cJSON *cmd, const char *command, const ha_cmd_t *ha) {
    char dev_id[32];
    uint32_t input = 0;
    t_noted_seq = 0;
    device_id_text(dev, dev_id, sizeof(dev_id));
    sr_kind_t kind = command_does(dev, dev_id, cmd, command, ha, &input);
    if (kind == SR_CMD_NONE) return;
    dcmd_set_does(kind == SR_CMD_ON ? "on" : kind == SR_CMD_OFF ? "off" : kind == SR_CMD_TOGGLE ? "toggle" : NULL,
                  kind == SR_CMD_INPUT ? input_name(dev, input, ha) : NULL);
    if (!s_state_hooks.sent) return;
    t_noted_seq = s_state_hooks.sent(dev_id, ha && strcmp(ha->device, dev_id) != 0 ? ha->device : NULL, kind, input,
                                     g_ha_ctx ? g_ha_ctx->macro_seq : 0);
    dcmd_set_seq(t_noted_seq);
    if (g_ha_ctx) g_ha_ctx->cmd_seq = t_noted_seq;
}

/* Begins it with the saved command, or with the name given (command) when cmd is NULL */
static void event_begin(const cJSON *dev, const cJSON *cmd, const char *command, int action) {
    char id[64];
    device_id_text(dev, id, sizeof(id));
    const char *name = json_text(cmd, "name");
    dcmd_begin(id, json_text(dev, "name"), name[0] ? name : command, json_text(cmd, "id"), action);
}

/* Ends it with the code a send returned; an event its transport took ends there */
static void event_end(int rc) {
    const char *tr = dcmd_transport();
    if (!tr) return;
    const char *noted = dcmd_noted();
    if (g_dry_run && (noted ? strcmp(noted, DCMD_SENT) == 0 : rc == 0)) {
        dcmd_note(DCMD_SENT, DCMD_DRY_RUN);
    }
    const char *why = rc ? ha_refusal_why(rc) : NULL;
    if (why && !why[0]) {
        why = rc == HW_ERR_QUEUE_FULL ? "send queue full" :
              rc == HW_ERR_TRANSPORT_OFF ? "the command's transport is not on the device's list" :
              rc == HW_ERR_AMBIGUOUS_CMD ? "Multiple commands match that name; specify commandId or transport" :
              strcmp(tr, "ir") == 0 ? "IR transmit failed" :
              strcmp(tr, "bt") == 0 ? "Bluetooth key not handed to hub_btstack" :
              strcmp(tr, "ble") == 0 ? "Bluetooth broadcast not handed to hub_btstack" :
              strcmp(tr, "plugin") == 0 ? "plugin not running" : "not sent";
    }
    dcmd_end(rc == 0 ? DCMD_SENT : DCMD_FAILED, why);
}

/* The result of a Bluetooth key, from hub_btstack's reply (bt_ack_done_fn) */
static void bt_event_done(void *arg, const bt_ack_result_t *res) {
    dcmd_t *ev = (dcmd_t *)arg;
    if (!res) { /* hub_btstack asks for it over POST /api/ir-send, which gives the event */
        dcmd_give(ev);
        dcmd_drop();
        return;
    }
    int release = dcmd_is_release(ev);
    if (res->state == BT_ACK_ACKED) {
        /* "-": no report went out */
        if (release && strcmp(res->addr, "-") == 0) dcmd_done(ev, DCMD_SENT, DCMD_NOTHING_ON_RELEASE);
        else dcmd_done(ev, DCMD_ACKED, NULL);
        return;
    }
    if (res->state != BT_ACK_NACKED) {
        dcmd_done(ev, DCMD_SENT, "no reply from hub_btstack");
        return;
    }
    const char *word = res->reason;
    int no_link = strcmp(word, "no_link") == 0;
    if (no_link && !release) {
        dcmd_done(ev, DCMD_SKIPPED, bt_ack_reason_text(word));
        return;
    }
    char why[96];
    snprintf(why, sizeof(why), "%s (%s)", bt_ack_reason_text(word), word);
    if (strcmp(word, "no_host") == 0 || strcmp(word, "not_sent") == 0) dcmd_never_sent(ev);
    /* the key may still go out; a host whose link closed released its keys itself (6.9) */
    int sent = strcmp(word, "timeout") == 0 || strcmp(word, "too_many") == 0 ||
               (release && (no_link || strcmp(word, "link_closed") == 0));
    dcmd_done(ev, sent ? DCMD_SENT : DCMD_FAILED, why);
}

/* Set while hw_device_command_skipped_ref() runs: nothing is sent */
static __thread const char *t_skip_reason;

static int send_match_in(const cJSON *root, const char *target, int match_mode,
                         const char *command_id, const char *command,
                         const char *transport, const char *plugin_id_filter,
                         int strict_ambig, int action, int value) {
    int ret = -1;

    cJSON *devs = cJSON_GetObjectItemCaseSensitive(root, "devices");
    if (!devs || !cJSON_IsArray(devs)) {
        return -5;
    }

    char target_id_str[64] = {0};
    cJSON *target_dev = find_device(devs, target, match_mode, target_id_str, sizeof(target_id_str));
    if (!target_dev) {
        return -5;
    }
    int ambiguous = 0;
    cJSON *target_cmd = find_device_command(target_dev, command_id, command, transport, plugin_id_filter,
                                            strict_ambig, &ambiguous);
    if (target_cmd || ambiguous) event_begin(target_dev, target_cmd, command, action);
    /* port 8088 never reaches a Home Assistant device, whatever else is wrong with the request
     * (12.1: holdAction answers 403) */
    if (device_is_home_assistant(target_dev) && g_ha_ctx && g_ha_ctx->route == HA_ORIGIN_LEGACY)
        return HW_ERR_HA_LEGACY;
    if (device_is_home_assistant(target_dev) && strcmp(target_id_str, target) != 0) {
        printf("[!] Device '%s' not found by id: Home Assistant devices are addressed by id\n", target);
        return HW_ERR_HA_BY_NAME;
    }

    int is_bt = 0;
    char bdaddr[32] = {0};

    cJSON *j_type = cJSON_GetObjectItemCaseSensitive(target_dev, "type");
    /* BT, BTHID and "...Bluetooth...": the types the app and docs/API.md count as Bluetooth */
    if (j_type && cJSON_IsString(j_type) &&
        (strcasecmp(j_type->valuestring, "BT") == 0 || strcasecmp(j_type->valuestring, "BTHID") == 0 ||
         strcasestr(j_type->valuestring, "bluetooth"))) {
        is_bt = 1;
    }

    char dev_name[64] = {0};
    cJSON *j_dname = cJSON_GetObjectItemCaseSensitive(target_dev, "name");
    if (j_dname && cJSON_IsString(j_dname) && j_dname->valuestring) {
        utf8_copy(dev_name, sizeof(dev_name), j_dname->valuestring);
    }

    cJSON *j_bta = cJSON_GetObjectItemCaseSensitive(target_dev, "bdaddr");
    if (!j_bta) j_bta = cJSON_GetObjectItemCaseSensitive(target_dev, "btHost");
    if (j_bta && cJSON_IsString(j_bta) && j_bta->valuestring) {
        strncpy(bdaddr, j_bta->valuestring, sizeof(bdaddr) - 1);
    }

    /* The hub_btstack of the device's adapter (bt_route.h): its "btAdapter", else the one with
     * the HID host role; "default" with one adapter */
    bt_inst_id_t bt_inst;
    bt_route_device(target_dev, BT_ROLE_HID_HOST, bt_inst);
    /* config/devices.json is the only device-to-host mapping; without an address there the
     * device goes to the default host, the one its hub_btstack pinned at the last pairing */
    if (!bdaddr[0] && !device_is_home_assistant(target_dev)) default_bt_host(bt_inst, bdaddr, sizeof(bdaddr));

    int is_mqtt = 0;
    cJSON *j_men2 = cJSON_GetObjectItemCaseSensitive(target_dev, "mqttEnabled");
    if (j_men2) {
        if (cJSON_IsTrue(j_men2)) is_mqtt = 1;
        else if (cJSON_IsNumber(j_men2) && j_men2->valueint > 0) is_mqtt = 1;
        else if (cJSON_IsString(j_men2) && (strcmp(j_men2->valuestring, "1") == 0 || strcasecmp(j_men2->valuestring, "true") == 0)) is_mqtt = 1;
    }
    cJSON *j_dtype = cJSON_GetObjectItemCaseSensitive(target_dev, "type");
    if (j_dtype && cJSON_IsString(j_dtype) && strcasestr(j_dtype->valuestring, "mqtt")) is_mqtt = 1;

    cJSON *j_dmfg = cJSON_GetObjectItemCaseSensitive(target_dev, "manufacturer");
    if (j_dmfg && cJSON_IsString(j_dmfg) && strcasestr(j_dmfg->valuestring, "mqtt")) is_mqtt = 1;

    cJSON *j_mtop = cJSON_GetObjectItemCaseSensitive(target_dev, "mqttTopic");
    if (j_mtop && cJSON_IsString(j_mtop) && j_mtop->valuestring && j_mtop->valuestring[0]) is_mqtt = 1;

    /* Only the device's "plugin" field or "plugin:<id>" type: no manifest is read in the key
     * path, and an IR device whose type happens to match a plugin name stays IR */
    char plugin_id[64] = {0};
    int is_plugin = plugin_mgr_device_plugin_id(target_dev, plugin_id, sizeof(plugin_id));
    int dev_is_plugin = is_plugin; /* the device itself, not a PLUGIN: keyCode below */
    /* HTTP and TCP devices by their type only (net_device.h): a name with "mqtt" in it does
     * not make one an MQTT device */
    int net_kind = is_plugin ? NET_KIND_NONE : net_device_kind(target_dev);
    if (net_kind) is_mqtt = 0;

    if (ambiguous) {
        return HW_ERR_AMBIGUOUS_CMD;
    }
    const char *resolved_name = cJSON_GetStringValue(target_cmd ? cJSON_GetObjectItemCaseSensitive(target_cmd, "name") : NULL);
    const char *cmd_label = (resolved_name && resolved_name[0]) ? resolved_name : (command ? command : "");
    command = cmd_label;

    /* a combined device sends only its saved commands, each over its own transport */
    int combined = device_is_combined(target_dev);
    if (!target_cmd && (combined || (!is_mqtt && !is_plugin))) {
        return -6;
    }
    if (!target_cmd) event_begin(target_dev, NULL, command, action); /* a plugin or a topic takes any name */
    /* Home Assistant devices, and a Combined device's "ha" commands, go to the bridge (12.4):
     * never out as infrared or over another transport. The gates come first; the send itself
     * goes in the order of every other command, below. */
    int is_macro_cmd = target_cmd && device_command_is_macro(target_cmd);
    if (is_macro_cmd) dcmd_drop(); /* each of its steps gives its own (14.5) */
    /* a macro runs its own steps, each to its own device, later and with this caller's context
     * (hw_macro.c): an "ha" step gets the gates there, on the caller's route */
    int is_ha = !is_macro_cmd && routes_to_ha(target_dev, target_cmd);
    ha_cmd_t ha_cmd;
    if (is_ha) dcmd_set_transport("ha", NULL);
    if (is_ha && !t_skip_reason) {
        int hrc = (g_ha_ctx && g_ha_ctx->route == HA_ORIGIN_LEGACY) ? HW_ERR_HA_LEGACY
                                                                     : ha_resolve(devs, target_dev, target_cmd, &ha_cmd);
        if (hrc == 0) hrc = ha_gates(devs, target_dev, target_cmd, &ha_cmd, action);
        if (hrc != 0) {
            /* one line per key press: not again for each beat of the held key, or its release */
            if (action == HW_BTN_ACTION_TAP || action == HW_BTN_ACTION_PRESS)
                printf("[!] Command '%s' of device '%s' not sent: %s\n", command, dev_name[0] ? dev_name : target,
                       ha_refusal_why(hrc));
            return hrc;
        }
        if (ha_cmd.has_by) {
            if (action == HW_BTN_ACTION_TAP || action == HW_BTN_ACTION_PRESS) dcmd_set_by(ha_cmd.by);
        } else if (ha_cmd.has_value) {
            if (strcmp(ha_cmd.kind, "select") == 0) dcmd_set_text(ha_cmd.str);
            else dcmd_set_number(ha_cmd.num);
        }
    } else if (!is_ha && g_ha_ctx && g_ha_ctx->value_not_int) {
        /* only a Home Assistant command takes a value that is not an integer (12.4): the request
         * is wrong, not the command, so it gives no event */
        dcmd_drop();
        return HW_ERR_VALUE_NOT_INT;
    }
    if (combined && !plugin_id[0]) {
        device_command_plugin_id(target_dev, target_cmd, plugin_id, sizeof(plugin_id));
    }

    /* also for a Home Assistant command once its gates passed: 12.3 counts a btTriggerDeviceId
     * that names a HomeAssistant device among its references, so the trigger has to fire. Once for a
     * held key, at its press: a beat would start bt_reconnect.sh and its wait over */
    if (!t_skip_reason && action != HW_BTN_ACTION_REPEAT && action != HW_BTN_ACTION_RELEASE)
        check_and_trigger_bt_reconnect_for_command(devs, target_id_str[0] ? target_id_str : target, dev_name, command);

    /* The code as saved (the device list stays held until the send is done): a copy of 4095
     * characters cut longer raw and Pronto codes and the cut code was sent as if complete */
    const char *keycode_str = "";
    if (target_cmd) {
        cJSON *j_kc = cJSON_GetObjectItemCaseSensitive(target_cmd, "keyCode");
        if (j_kc && cJSON_IsString(j_kc) && j_kc->valuestring && j_kc->valuestring[0]) {
            keycode_str = j_kc->valuestring;
        } else {
            cJSON *j_raw = cJSON_GetObjectItemCaseSensitive(target_cmd, "raw");
            if (j_raw && cJSON_IsString(j_raw) && j_raw->valuestring && j_raw->valuestring[0]) {
                keycode_str = j_raw->valuestring;
            }
        }
    }

    /* Points into the saved keyCode (held until the send is done): a copy cut long app links */
    const char *plug_cmd = command;
    if (strncmp(keycode_str, "PLUGIN:", 7) == 0 || strncmp(keycode_str, "plugin:", 7) == 0) {
        is_plugin = 1;
        const char *p = keycode_str + 7;
        const char *colon = strchr(p, ':');
        if (colon) {
            size_t plen = (size_t)(colon - p);
            if (plen < sizeof(plugin_id)) {
                memcpy(plugin_id, p, plen);
                plugin_id[plen] = '\0';
            }
            if (colon[1]) plug_cmd = colon + 1;
        } else if (!plugin_id[0]) {
            strncpy(plugin_id, p, sizeof(plugin_id) - 1);
        }
    }

    if (strncmp(keycode_str, "G:MQTT", 6) == 0) is_mqtt = 1;

    /* Combined device: the command's transport decides, not the guesses above or below; the
     * plugin's settings (infrared alternative, range) apply only to a plugin command */
    if (combined && !is_macro_cmd) {
        int tr = device_command_transport(target_dev, target_cmd);
        if (!tr) {
            printf("[!] Command '%s' of device '%s' not sent: its transport is not on the device's list\n",
                   command, dev_name[0] ? dev_name : target);
            const char *own = json_text(target_cmd, "transport");
            if (device_command_transport_bit(own)) dcmd_set_transport(own, NULL);
            return HW_ERR_TRANSPORT_OFF;
        }
        is_plugin = tr == DEV_TR_PLUGIN;
        if (is_plugin) {
            device_command_plugin_id(target_dev, target_cmd, plugin_id, sizeof(plugin_id));
            if (!plugin_id[0] || !device_has_plugin_id(target_dev, plugin_id)) {
                printf("[!] Command '%s' of device '%s' not sent: plugin '%s' is not on the device\n",
                       command, dev_name[0] ? dev_name : target, plugin_id);
                dcmd_set_transport("plugin", plugin_id);
                return HW_ERR_TRANSPORT_OFF;
            }
        }
        /* the infrared alternative reads the plugin's config: only when the device itself has that plugin */
        dev_is_plugin = is_plugin;
        is_mqtt = tr == DEV_TR_MQTT;
        is_bt = tr == DEV_TR_BT;
        net_kind = tr == DEV_TR_HTTP ? NET_KIND_HTTP : tr == DEV_TR_TCP ? NET_KIND_TCP : NET_KIND_NONE;
    }

    /* The infrared alternative of a plugin device's command: while the device's config field
     * named by the command's irWhen is on, the command goes out as infrared with irKeyCode, the
     * way an IR device's command does (a TV that ignores some keys over its network API). Only
     * the device as held in memory is read: no file in the key path. */
    const cJSON *plug_cfg = (is_plugin && plugin_id[0]) ? device_plugin_config(target_dev, plugin_id) : NULL;
    const char *ir_alt_code = (dev_is_plugin && target_cmd)
                              ? cmd_ir_alt_active_cfg(plug_cfg ? plug_cfg : cJSON_GetObjectItemCaseSensitive(target_dev, "config"), target_cmd)
                              : NULL;
    if (ir_alt_code) is_plugin = 0;

    uint8_t ir_ports = IR_PORT_ALL;
    cJSON *j_cp = cJSON_GetObjectItemCaseSensitive(target_dev, "controlPort");
    if (j_cp && cJSON_IsNumber(j_cp)) {
        int cp_val = (int)j_cp->valuedouble;
        if (cp_val >= 0 && cp_val <= IR_PORT_VALID) { /* IR_PORT_REMOTE: send_ir_command() */
            ir_ports = (uint8_t)cp_val;
        }
    }

    /* "PS3:<hex>" is a Classic HID output key for the paired host: Bluetooth only when the device
     * has no plugin or its plugin is a data-only output plugin. A stopped or disabled output
     * plugin refuses the send, like a stopped process plugin; process plugins are untouched. */
    if (!combined && !is_macro_cmd && (strncmp(keycode_str, "HID:", 4) == 0 || strncmp(keycode_str, "hid:", 4) == 0 ||
        strncasecmp(keycode_str, "G:HID", 5) == 0 || strncasecmp(keycode_str, "PS3:", 4) == 0 ||
        strncmp(keycode_str, BT_SCRIPT_PREFIX, BT_SCRIPT_PREFIX_LEN) == 0 ||
        strcasecmp(command, "Connect") == 0 || strcasecmp(command, "Disconnect") == 0 ||
        strcasecmp(command, "BT_CONNECT") == 0 || strcasecmp(command, "BT_DISCONNECT") == 0)) {
        is_bt = 1;
        if (strncasecmp(keycode_str, "PS3:", 4) == 0 && is_plugin && plugin_id[0]) {
            int out_state = plugin_mgr_output_plugin_state(plugin_id);
            if (out_state < 0) return -1;
            if (out_state > 0) is_plugin = 0;
        }
    }

    int to_mqtt = is_mqtt || strncmp(keycode_str, "G:MQTT", 6) == 0;
    int is_ble_adv = strncmp(keycode_str, BLE_ADV_KEYCODE_PREFIX, BLE_ADV_KEYCODE_PREFIX_LEN) == 0;
    /* the branch the send takes below */
    if (!is_ha) {
        int plugin = is_plugin && plugin_id[0];
        dcmd_set_transport(ir_alt_code ? "ir" : plugin ? "plugin" : net_kind ? (net_kind == NET_KIND_HTTP ? "http" : "tcp") :
                           is_ble_adv ? "ble" : is_bt ? "bt" : to_mqtt ? "mqtt" : "ir", plugin ? plugin_id : NULL);
    }

    /* A plugin command with "range": [min, max] takes only a value in that range, and needs one */
    if (is_plugin && target_cmd && !t_skip_reason && cmd_range_valid(cJSON_GetObjectItemCaseSensitive(target_cmd, "range"))) {
        if (value == HW_VALUE_NONE) {
            printf("[!] Command '%s' of device '%s' refused: it needs a value (it has a range)\n",
                   command, dev_name[0] ? dev_name : target);
            return HW_ERR_VALUE_MISSING;
        }
        if (!hw_command_value_in_range(target_cmd, value)) {
            printf("[!] Command '%s' of device '%s' refused: value %d outside its range\n",
                   command, dev_name[0] ? dev_name : target, value);
            return HW_ERR_VALUE_RANGE;
        }
        dcmd_set_number(value);
    }
    if (value == HW_VALUE_NONE) value = 0;

    /* Enforce command class (docs/INPUT_MODEL.md): fire_once commands execute once on press (as TAP)
     * and ignore repeats and releases across all inputs and transports. The class is for a key kept
     * pressed: a timed hold (g_timed_hold) goes out as a hold wherever a key can be down. Not where
     * each beat would send the command again (a macro, an HTTP or TCP request, an MQTT pulse), nor
     * for a Home Assistant command: there the class still decides. */
    int no_key = is_ha || is_macro_cmd ||
                 (!is_plugin && !ir_alt_code && (net_kind || (to_mqtt && !is_bt)));
    int timed_hold = g_timed_hold && !no_key;
    int once = target_cmd && !timed_hold && !hw_command_is_repeatable(target_dev, target_cmd);
    if (action == HW_BTN_ACTION_RELEASE &&
        (once || no_key || is_ble_adv || strncmp(keycode_str, BT_SCRIPT_PREFIX, BT_SCRIPT_PREFIX_LEN) == 0 ||
         (is_bt && (strcasecmp(command, "Connect") == 0 || strcasecmp(command, "Disconnect") == 0 ||
                    strcasecmp(command, "BT_CONNECT") == 0 || strcasecmp(command, "BT_DISCONNECT") == 0)))) {
        dcmd_note(DCMD_SENT, DCMD_NOTHING_ON_RELEASE);
    }
    if (once) {
        if (action == HW_BTN_ACTION_REPEAT) return 0;
        if (action == HW_BTN_ACTION_RELEASE) {
            if (!to_mqtt) return 0;
        } else if (action == HW_BTN_ACTION_PRESS) {
            action = HW_BTN_ACTION_TAP;
        }
    }

    if (t_skip_reason) {
        dcmd_note(DCMD_SKIPPED, t_skip_reason);
        return 0;
    }

    int inter_device_delay = 500;
    int inter_key_delay = 100;
    int hold_inter_key_delay = 200;

    cJSON *j_idd = cJSON_GetObjectItemCaseSensitive(target_dev, "interDeviceDelay");
    if (j_idd && cJSON_IsNumber(j_idd) && j_idd->valueint >= 0) inter_device_delay = j_idd->valueint;

    cJSON *j_ikd = cJSON_GetObjectItemCaseSensitive(target_dev, "interKeyDelay");
    if (j_ikd && cJSON_IsNumber(j_ikd) && j_ikd->valueint >= 0) inter_key_delay = j_ikd->valueint;

    cJSON *j_hikd = cJSON_GetObjectItemCaseSensitive(target_dev, "holdInterKeyDelay");
    if (j_hikd && cJSON_IsNumber(j_hikd) && j_hikd->valueint >= 0) hold_inter_key_delay = j_hikd->valueint;

    static pthread_mutex_t s_hw_cmd_lock = PTHREAD_MUTEX_INITIALIZER;
    static uint64_t s_last_cmd_time_ms = 0;
    static char s_last_device_id[64] = {0};
    static char s_last_cmd_name[64] = {0};
    /* the last accepted press or tap, for the duplicate filter below */
    static uint64_t s_last_press_ms = 0;
    static char s_last_press_dev[64] = {0};
    static char s_last_press_cmd[64] = {0};
    static double s_last_press_by = 0;

    struct timespec ts;
    /* when the request came in, before it waits for a send in progress */
    clock_gettime(CLOCK_MONOTONIC, &ts);
    uint64_t arrival_ms = (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)ts.tv_nsec / 1000000ULL;
    pthread_mutex_lock(&s_hw_cmd_lock);
    clock_gettime(CLOCK_MONOTONIC, &ts);
    uint64_t now_ms = (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)ts.tv_nsec / 1000000ULL;
    const char *actual_dev_id = target_id_str[0] ? target_id_str : target;
    const char *cmd_id_key = cJSON_GetStringValue(target_cmd ? cJSON_GetObjectItemCaseSensitive(target_cmd, "id") : NULL);
    const char *debounce_cmd = (cmd_id_key && cmd_id_key[0]) ? cmd_id_key : command;

    /* 90ms debounce rejection: drop rapid duplicate press/tap pulses on the same button. The
     * window runs from the arrival of the previous accepted press or tap: it used to run from
     * the end of the last send or release, which dropped a real quick second press. */
    /* A Home Assistant slider or select value is a new request, not a second press: a slider
     * dragged sends its values in a burst, and the last one counts (12.4). A "by" is a key's press
     * as any other: the same one twice would change the slider twice, another one is another key.
     * A sequence's step is no pulse of a remote either: dropped, it would count as sent
     * (g_macro_step, seq_step) */
    double press_by = is_ha && ha_cmd.has_by ? ha_cmd.by : 0;
    int ha_valued = is_ha && ha_cmd.has_value;
    int is_step = g_macro_step || (g_ha_ctx && g_ha_ctx->seq_step);
    if ((action == HW_BTN_ACTION_TAP || action == HW_BTN_ACTION_PRESS) && !ha_valued && !is_step) {
        if (s_last_press_ms > 0 &&
            strcmp(s_last_press_dev, actual_dev_id) == 0 &&
            strcmp(s_last_press_cmd, debounce_cmd) == 0 && s_last_press_by == press_by) {
            uint64_t elapsed = (arrival_ms > s_last_press_ms) ? (arrival_ms - s_last_press_ms) : 0;
            if (elapsed < 90) {
                pthread_mutex_unlock(&s_hw_cmd_lock);
                dcmd_drop();
                return 0;
            }
        }
        s_last_press_ms = arrival_ms;
        snprintf(s_last_press_dev, sizeof(s_last_press_dev), "%s", actual_dev_id);
        snprintf(s_last_press_cmd, sizeof(s_last_press_cmd), "%s", debounce_cmd);
        s_last_press_by = press_by;
    }

    /* The gaps between two commands are for sequences (activity steps, command lists, API
     * calls): a device may need time between two commands sent back to back by a program. A key
     * the user just pressed on a remote goes out at once: the user sets its pace. */
    if (!g_live_remote_key && action != HW_BTN_ACTION_RELEASE && action != HW_BTN_ACTION_REPEAT && s_last_cmd_time_ms > 0) {
        uint64_t elapsed = (now_ms > s_last_cmd_time_ms) ? (now_ms - s_last_cmd_time_ms) : 0;
        int req_delay = 0;
        if (strcmp(s_last_device_id, actual_dev_id) != 0) {
            req_delay = inter_device_delay;
        } else {
            if (strcmp(s_last_cmd_name, command) == 0) {
                req_delay = hold_inter_key_delay;
            } else {
                req_delay = inter_key_delay;
            }
        }
        if (req_delay > 0 && elapsed < (uint64_t)req_delay) {
            uint64_t wait_ms = (uint64_t)req_delay - elapsed;
            usleep((useconds_t)(wait_ms * 1000));
        }
    }
    /* the wait for a send in progress and the gap: a timed hold starts its time after them */
    clock_gettime(CLOCK_MONOTONIC, &ts);
    {
        uint64_t sent_ms = (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)ts.tv_nsec / 1000000ULL;
        s_send_wait_ms = sent_ms > arrival_ms ? (uint32_t)(sent_ms - arrival_ms) : 0;
    }

    if (action == HW_BTN_ACTION_TAP || action == HW_BTN_ACTION_PRESS) {
        command_noted(target_dev, target_cmd, command, is_ha ? &ha_cmd : NULL);
    }

    if (is_ha) {
        /* handed to the bridge (ha_command.c): never waits here for the result */
        ret = s_ha_hooks.send ? s_ha_hooks.send(&ha_cmd, action) : HA_CMD_NO_BRIDGE;
        if (ret == HA_CMD_NO_BRIDGE) ret = HW_ERR_HA_NO_BRIDGE;
        else if (ret == HA_CMD_TOO_MANY_WAITING) ret = HW_ERR_HA_TOO_MANY;
        /* refused at the send (503): the gates do not count the REST waiters, and the bridge can
         * leave, or its connection refuse the frame, after them. Nothing went out, so not a press
         * for the duplicate filter either: a retry within 90 ms was answered 200 as if it had been
         * sent. Only a tap or press without a value, and not a sequence step, set that record
         * (above): clearing it for another would let another sender's duplicate through. */
        if ((ret == HW_ERR_HA_NO_BRIDGE || ret == HW_ERR_HA_TOO_MANY) && !ha_valued && !is_step &&
            (action == HW_BTN_ACTION_TAP || action == HW_BTN_ACTION_PRESS))
            s_last_press_ms = 0;
    } else if (is_macro_cmd) {
        /* hw_command_is_repeatable() already enforces auto=fire_once for macros, so REPEAT only
         * reaches here when the command explicitly opts into commandClass: "repeatable". */
        if (action == HW_BTN_ACTION_RELEASE) {
            pthread_mutex_unlock(&s_hw_cmd_lock);
            return 0;
        }
        clock_gettime(CLOCK_MONOTONIC, &ts);
        s_last_cmd_time_ms = (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)ts.tv_nsec / 1000000ULL;
        strncpy(s_last_device_id, target_id_str[0] ? target_id_str : target, sizeof(s_last_device_id) - 1);
        s_last_device_id[sizeof(s_last_device_id) - 1] = '\0';
        strncpy(s_last_cmd_name, command, sizeof(s_last_cmd_name) - 1);
        s_last_cmd_name[sizeof(s_last_cmd_name) - 1] = '\0';
        pthread_mutex_unlock(&s_hw_cmd_lock);
        int mret = s_macro_handler ? s_macro_handler(actual_dev_id, target_cmd) : -1;
        if (mret != 0 && s_state_hooks.undone) s_state_hooks.undone(t_noted_seq);
        if (!g_dry_run && mret == 0 && (action == HW_BTN_ACTION_TAP || action == HW_BTN_ACTION_PRESS)) {
            hub_led_pulse_ack();
        }
        return mret;
    } else if (ir_alt_code) {
        /* repeats as a command of an IR device gets when it has none (config_sanitize.c) */
        ret = send_ir_command(target_dev, target_cmd, ir_alt_code, ir_ports, actual_dev_id, command, action, 3);
    } else if (is_plugin && plugin_id[0]) {
        const cJSON *j_cfg = device_plugin_config(target_dev, plugin_id);
        ret = hw_plugin_command_send(plugin_id, actual_dev_id, dev_name, plug_cmd, action, value, j_cfg ? j_cfg : target_dev);
    } else if (net_kind) {
        /* hw_command_is_repeatable() above already enforces auto=fire_once for HTTP/TCP devices,
         * so HW_BTN_ACTION_REPEAT only reaches here when a command explicitly sets
         * commandClass: "repeatable" (e.g. AVR Volume Up/Down). Queued for the net_action worker,
         * so a slow device never holds this lock. */
        ret = (action == HW_BTN_ACTION_RELEASE) ? 0 :
              net_action_send(target_dev, target_cmd, actual_dev_id, dev_name, command, g_live_remote_key,
                              &g_key_trace);
        if (ret == -3) ret = HW_ERR_QUEUE_FULL; /* -3 is also an infrared sender's code */
    } else if (is_ble_adv) {
        /* One broadcast per press: the receiver acts on the packet, not on how long it is held */
        if (action == HW_BTN_ACTION_RELEASE || action == HW_BTN_ACTION_REPEAT) {
            ret = 0;
        } else {
            const char *hex = keycode_str + BLE_ADV_KEYCODE_PREFIX_LEN;
            uint8_t adv[BLE_ADV_MAX_LEN];
            int adv_len = ble_adv_parse_hex(hex, adv, NULL);
            if (adv_len < 0) {
                printf("[!] BLE broadcast '%s' skipped: Device '%s' (%s) has an invalid payload\n",
                       command, dev_name[0] ? dev_name : "BLE-Device", actual_dev_id);
                ret = -2;
            } else {
                char adv_cmd[8 + 2 * BLE_ADV_MAX_LEN];
                snprintf(adv_cmd, sizeof(adv_cmd), "adv %.*s\n", 2 * adv_len, hex);
                bt_inst_id_t adv_inst;
                bt_route_device(target_dev, BT_ROLE_ADV, adv_inst);
                ret = hub_send_btstack_cmd_to(adv_inst, adv_cmd);
            }
        }
    } else if (is_bt) {
        if (!bdaddr[0]) {
            pthread_mutex_unlock(&s_hw_cmd_lock);
            printf("[!] BT command '%s' skipped: Device '%s' (%s) has no host paired\n",
                   command, dev_name[0] ? dev_name : "BT-Device", actual_dev_id);
            if (!dcmd_noted()) dcmd_note(DCMD_SKIPPED, "no Bluetooth host paired");
            /* Skip gracefully without failing activity switch */
            return g_macro_step ? HW_ERR_BT_NO_HOST : 0;
        }

        if (g_dry_run) dcmd_note(DCMD_SENT, NULL); /* no reply can come for it */

        char pipe_cmd[256] = {0};
        unsigned int page = 0, usage = 0;

        if (strcasecmp(command, "Connect") == 0 || strcasecmp(command, "BT_CONNECT") == 0 ||
            strcasecmp(command, "Disconnect") == 0 || strcasecmp(command, "BT_DISCONNECT") == 0) {
            /* A command to hub_btstack, not a key: on the key pipe "CONNECT" / "DISCONNECT" were
               taken for key names and sent as consumer usages 0x0C / 0x0D */
            int is_connect = strcasecmp(command, "Connect") == 0 || strcasecmp(command, "BT_CONNECT") == 0;
            if (action == HW_BTN_ACTION_RELEASE || action == HW_BTN_ACTION_REPEAT) {
                ret = 0; /* once per tap or press: a held key's repeats and its release send nothing */
            } else {
                char bt_cmd[64];
                snprintf(bt_cmd, sizeof(bt_cmd), "%s %s\n", is_connect ? "connect_host" : "disconnect_host", bdaddr);
                ret = hub_send_btstack_cmd_to(bt_inst, bt_cmd) == 0 ? 0 : -1;
            }
        } else if (strncmp(keycode_str, BT_SCRIPT_PREFIX, BT_SCRIPT_PREFIX_LEN) == 0) {
            /* a saved script runs once per tap or press, on its own thread (bt_script.c) */
            if (action == HW_BTN_ACTION_RELEASE || action == HW_BTN_ACTION_REPEAT) ret = 0;
            else {
                ret = s_bt_script_handler ? s_bt_script_handler(actual_dev_id, bt_inst, bdaddr, keycode_str + BT_SCRIPT_PREFIX_LEN) : -1;
                /* not started: a retry within the duplicate filter's time gets the same answer */
                if (ret != 0) s_last_press_ms = 0;
            }
        } else {
            /* another page or usage is sent by the command's name instead of dropped */
            int hid_parsed = bt_hid_code_parse(keycode_str, &page, &usage);
            /* "PS3:<hex>": a Sony BD Remote key code, for a host paired with the PS3 profile */
            unsigned int ps3_code = 0;
            char ps3_end = 0;
            int ps3_parsed = !hid_parsed && strncasecmp(keycode_str, "PS3:", 4) == 0 &&
                             sscanf(keycode_str + 4, "%x%c", &ps3_code, &ps3_end) == 1 && ps3_code <= 0xFF;
            if (ps3_parsed) {
                if (action == HW_BTN_ACTION_PRESS) {
                    snprintf(pipe_cmd, sizeof(pipe_cmd), "PS3_DOWN %02X\n", ps3_code);
                } else if (action == HW_BTN_ACTION_RELEASE) {
                    snprintf(pipe_cmd, sizeof(pipe_cmd), "RELEASE\n");
                } else if (action == HW_BTN_ACTION_REPEAT) {
                    pipe_cmd[0] = '\0';
                    ret = 0;
                } else {
                    snprintf(pipe_cmd, sizeof(pipe_cmd), "PS3 %02X\n", ps3_code);
                }
            } else if (hid_parsed) {
                if (page == 0x07) {
                    /* KBD_DOWN keeps the key pressed until RELEASE; a raw report
                     * is released by hub_btstack after 30 ms, so a held key never
                     * repeated on the host. */
                    if (action == HW_BTN_ACTION_PRESS) {
                        snprintf(pipe_cmd, sizeof(pipe_cmd), "KBD_DOWN %X\n", usage);
                    } else if (action == HW_BTN_ACTION_RELEASE) {
                        snprintf(pipe_cmd, sizeof(pipe_cmd), "RELEASE\n");
                    } else if (action == HW_BTN_ACTION_REPEAT) {
                        pipe_cmd[0] = '\0';
                        ret = 0;
                    } else {
                        snprintf(pipe_cmd, sizeof(pipe_cmd), "KBD %X\n", usage);
                    }
                } else if (page == 0x0C) {
                    if (action == HW_BTN_ACTION_PRESS) {
                        snprintf(pipe_cmd, sizeof(pipe_cmd), "CONSUMER_DOWN %X\n", usage);
                    } else if (action == HW_BTN_ACTION_RELEASE) {
                        snprintf(pipe_cmd, sizeof(pipe_cmd), "CONSUMER_UP\n");
                    } else if (action == HW_BTN_ACTION_REPEAT) {
                        pipe_cmd[0] = '\0';
                        ret = 0;
                    } else {
                        snprintf(pipe_cmd, sizeof(pipe_cmd), "CONSUMER %X\n", usage);
                    }
                }
            } else {
                /* The code can be a key name: it is sent, not the command's name, which is free
                 * text. hub_btstack knows the names (a PS3 host has its own): after a tab it gets
                 * the command's name too, for a code that is none. */
                char keys[200];
                if (bt_code_may_be_key(keycode_str) && strcasecmp(keycode_str, command) != 0)
                    snprintf(keys, sizeof(keys), "%s\t%s", keycode_str, command);
                else
                    snprintf(keys, sizeof(keys), "%s", bt_code_may_be_key(keycode_str) ? keycode_str : command);
                if (action == HW_BTN_ACTION_PRESS) {
                    snprintf(pipe_cmd, sizeof(pipe_cmd), "KEYDOWN %s\n", keys);
                } else if (action == HW_BTN_ACTION_RELEASE) {
                    snprintf(pipe_cmd, sizeof(pipe_cmd), "KEYUP %s\n", keys);
                } else if (action == HW_BTN_ACTION_REPEAT) {
                    pipe_cmd[0] = '\0';
                    ret = 0;
                } else {
                    snprintf(pipe_cmd, sizeof(pipe_cmd), "KEY %s\n", keys);
                }
            }
        }

        if (pipe_cmd[0]) {
            int bfd = open_bt_pipe(bt_inst);
            if (bfd >= 0) {
                /* Target and command in one write: whole or not at all, and never with another
                 * writer's command between the two. They were two unchecked writes: a full pipe
                 * could take the target and lose the command, and the key counted as sent.
                 * With debug logging on, a key from a remote also carries its times (key trace). */
                char msg[448];
                int mlen;
                /* A request id when hub_btstack answers them (bt_ack.h): it replies ACK when the
                 * report went to the host, NACK with the reason when not. Never waited for here: a
                 * NACK of a press or tap is logged by the reader thread; a caller that wants the
                 * answer (bt_ack_track_begin) waits outside s_hw_cmd_lock. Without a HELLO from
                 * hub_btstack (an older one) the line is the same as before. */
                char label[64];
                snprintf(label, sizeof(label), "'%.24s' (%.30s)", command, dev_name[0] ? dev_name : actual_dev_id);
                uint32_t req = bt_ack_begin_to(bt_inst, label, action != HW_BTN_ACTION_RELEASE);
                dcmd_t *ev = req && !g_dry_run ? dcmd_take() : NULL;
                cJSON *said = dcmd_sent_begin(ev); /* device_command waits for the reply, command_sent does not */
                if (ev) bt_ack_on_done(req, bt_event_done, ev);
                char req_txt[24] = "";
                if (req) snprintf(req_txt, sizeof(req_txt), " req=%u", (unsigned)req);
                if (g_key_trace.rx_ms && is_debug_log_enabled()) {
                    struct timespec tts;
                    clock_gettime(CLOCK_MONOTONIC, &tts);
                    unsigned long long write_ms = (unsigned long long)tts.tv_sec * 1000ULL + (unsigned long long)tts.tv_nsec / 1000000ULL;
                    mlen = snprintf(msg, sizeof(msg), "TARGET %s%s\nTS %llu %llu %llu\n%s", bdaddr, req_txt,
                                    (unsigned long long)g_key_trace.rx_ms, (unsigned long long)g_key_trace.daemon_ms,
                                    write_ms, pipe_cmd);
                } else {
                    mlen = snprintf(msg, sizeof(msg), "TARGET %s%s\n%s", bdaddr, req_txt, pipe_cmd);
                }
                ssize_t w = (mlen > 0 && mlen < (int)sizeof(msg)) ? write(bfd, msg, (size_t)mlen) : -1;
                int werr = errno;
                close(bfd);
                ret = (w == mlen) ? 0 : -1;
                /* the key went to hub_btstack: its start, for a press or tap (GET /api/latency) */
                if (ret == 0 && (action == HW_BTN_ACTION_PRESS || action == HW_BTN_ACTION_TAP))
                    key_trace_started(&g_key_trace, KEY_TRANSPORT_BT, 0);
                dcmd_sent_tell(said, ret == 0);
                if (ret != 0 && bt_ack_cancel(req)) dcmd_give(ev);
                if (ret != 0) {
                    printf("[!] Bluetooth key not handed to hub_btstack (%s): %.*s\n", w < 0 ? strerror(werr) : "short write",
                           (int)strcspn(pipe_cmd, "\n"), pipe_cmd);
                }
            } else {
                ret = -1;
            }

            if (is_debug_log_enabled()) {
                struct stat st;
                if (stat("/tmp/bt_sent.log", &st) == 0 && st.st_size > 65536) {
                    unlink("/tmp/bt_sent.log.1");
                    rename("/tmp/bt_sent.log", "/tmp/bt_sent.log.1");
                }
                FILE *bf = fopen("/tmp/bt_sent.log", "a");
                if (bf) {
                    time_t now = time(NULL);
                    char tbuf[32];
                    ctime_r(&now, tbuf);
                    char *nl = strchr(tbuf, '\n');
                    if (nl) *nl = '\0';
                    fprintf(bf, "[%s] Dev: %s (%s) | Cmd: %s | Action: %d | Page: 0x%02X Usage: 0x%04X | KeyCode: %s | ret=%d | Pipe: %s",
                            tbuf, dev_name[0] ? dev_name : "BT-Device", actual_dev_id, command, action, page, usage, keycode_str, ret, pipe_cmd);
                    fclose(bf);
                }
            }
        }
    } else if (is_mqtt || strncmp(keycode_str, "G:MQTT", 6) == 0) {
        const char *actual_dev_id_str = target_id_str[0] ? target_id_str : target;
        /* MQTT-type devices: the pulse on the device's own topic (handler registered by
         * hub_mqtt), plus the button event on the daemon's bus */
        ret = 0;
        if (g_mqtt_button_handler && action != HW_BTN_ACTION_RELEASE &&
            g_mqtt_button_handler(actual_dev_id_str, dev_name, command) != 0) {
            dcmd_note(DCMD_FAILED, "MQTT broker not connected");
            if (g_macro_step) ret = HW_ERR_MQTT_OFF;
        }
        /* The event as POST /api/button-press emits it for this request (press and release only:
         * a held key's repeats are not events). It used to be an HTTP request to the daemon's own
         * port: called from the main loop (WebSocket and MQTT commands, activity steps) nobody
         * accepted it, so the main loop waited 2 s for every command and reported it as failed
         * when no broker was connected. */
        if (action != HW_BTN_ACTION_REPEAT) {
            cJSON *ev = cJSON_CreateObject();
            if (ev) {
                cJSON_AddStringToObject(ev, "button", command);
                cJSON_AddStringToObject(ev, "action", action == HW_BTN_ACTION_RELEASE ? "release" : "press");
                cJSON_AddStringToObject(ev, "source", "api");
                cJSON_AddStringToObject(ev, "deviceId", actual_dev_id_str);
                cJSON_AddStringToObject(ev, "command", command);
                hub_events_emit(HUB_EV_BUTTON, ev);
            }
        }
    } else if (keycode_str[0]) {
        ret = send_ir_command(target_dev, target_cmd, keycode_str, ir_ports, actual_dev_id, command, action, 1);
    } else {
        /* an infrared command without a code: nothing went out. Not a press for the duplicate
         * filter either: a retry within 90 ms answered 0 as if it had been sent. Only a tap or
         * press set that record (above): a hold or release leaves another command's record, and
         * logs nothing (one line per key press, not one per beat of a held key) */
        if (action == HW_BTN_ACTION_TAP || action == HW_BTN_ACTION_PRESS) {
            printf("[!] Command '%s' of device '%s' not sent: it has no code\n", command, dev_name[0] ? dev_name : target);
            if (!is_step) s_last_press_ms = 0;
        }
        ret = HW_ERR_NO_CODE;
    }

    clock_gettime(CLOCK_MONOTONIC, &ts);
    s_last_cmd_time_ms = (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)ts.tv_nsec / 1000000ULL;
    strncpy(s_last_device_id, target_id_str[0] ? target_id_str : target, sizeof(s_last_device_id) - 1);
    s_last_device_id[sizeof(s_last_device_id) - 1] = '\0';
    strncpy(s_last_cmd_name, command, sizeof(s_last_cmd_name) - 1);
    s_last_cmd_name[sizeof(s_last_cmd_name) - 1] = '\0';
    pthread_mutex_unlock(&s_hw_cmd_lock);

    if (!g_dry_run && ret == 0 && (action == HW_BTN_ACTION_TAP || action == HW_BTN_ACTION_PRESS)) {
        hub_led_pulse_ack();
    }
    return ret;
}

int hw_command_value_in_range(const cJSON *cmd, int value) {
    const cJSON *r = cJSON_GetObjectItemCaseSensitive(cmd, "range");
    if (!cmd_range_valid(r)) return 1;
    return value >= cJSON_GetArrayItem(r, 0)->valueint && value <= cJSON_GetArrayItem(r, 1)->valueint;
}

int hw_device_command_needs_value_ref(const char *target, int match_mode,
                                      const char *command_id, const char *command,
                                      const char *transport, const char *plugin_id_filter) {
    if (!target || ((!command_id || !command_id[0]) && (!command || !command[0]))) return 0;
    struct cfg_snap *snap = NULL;
    const cJSON *root = get_device_list_acquire(&snap);
    if (!root) return 0;
    int needs = 0;
    const cJSON *devs = cJSON_GetObjectItemCaseSensitive(root, "devices");
    const cJSON *dev = cJSON_IsArray(devs) ? find_device(devs, target, match_mode, NULL, 0) : NULL;
    int ambiguous = 0;
    const cJSON *c = dev ? find_device_command(dev, command_id, command, transport, plugin_id_filter, 0, &ambiguous) : NULL;
    ha_cmd_t hc;
    if (c && routes_to_ha(dev, c)) {
        /* a Home Assistant slider or select command takes its value from the caller (12.4) */
        needs = (ha_resolve(devs, dev, c, &hc) == 0 &&
                 (strcmp(hc.kind, "slider") == 0 || strcmp(hc.kind, "select") == 0)) ? 2 : 0;
    } else if (c) {
        const cJSON *kc = cJSON_GetObjectItemCaseSensitive(c, "keyCode");
        if (!cJSON_IsString(kc)) kc = cJSON_GetObjectItemCaseSensitive(c, "raw");
        int plugin = device_is_combined(dev) ? device_command_transport(dev, c) == DEV_TR_PLUGIN
                                             : (plugin_mgr_device_plugin_id(dev, NULL, 0) ||
                                                (cJSON_IsString(kc) && strncasecmp(kc->valuestring, "PLUGIN:", 7) == 0));
        char pid[64] = {0};
        const cJSON *plug_cfg = (plugin && device_command_plugin_id(dev, c, pid, sizeof(pid)))
                                ? device_plugin_config(dev, pid)
                                : cJSON_GetObjectItemCaseSensitive(dev, "config");
        needs = plugin && !(plug_cfg && cmd_ir_alt_active_cfg(plug_cfg, c)) &&
                cmd_range_valid(cJSON_GetObjectItemCaseSensitive(c, "range"));
    }
    release_device_list(&snap);
    return needs;
}

int hw_device_command_needs_value(const char *target, int match_mode, const char *command) {
    return hw_device_command_needs_value_ref(target, match_mode, NULL, command, NULL, NULL);
}

int hw_device_command_ha_check_ref(const char *target, int match_mode,
                                   const char *command_id, const char *command,
                                   const char *transport, const char *plugin_id_filter) {
    if (!target || ((!command_id || !command_id[0]) && (!command || !command[0]))) return 0;
    struct cfg_snap *snap = NULL;
    const cJSON *root = get_device_list_acquire(&snap);
    if (!root) return 0;
    int rc = 0;
    const cJSON *devs = cJSON_GetObjectItemCaseSensitive(root, "devices");
    char id[64] = "";
    const cJSON *dev = cJSON_IsArray(devs) ? find_device(devs, target, match_mode, id, sizeof(id)) : NULL;
    if (dev && device_is_home_assistant(dev) && strcmp(id, target) != 0) {
        rc = HW_ERR_HA_BY_NAME;
    } else if (dev) {
        int ambiguous = 0;
        const cJSON *c = find_device_command(dev, command_id, command, transport, plugin_id_filter, 0, &ambiguous);
        ha_cmd_t hc;
        if (c && routes_to_ha(dev, c)) {
            rc = ha_resolve(devs, dev, c, &hc);
            if (rc == 0) rc = ha_gates(devs, dev, c, &hc, HW_BTN_ACTION_TAP);
        }
    }
    release_device_list(&snap);
    return rc;
}

int hw_device_command_for_keycode(const char *target, const char *keycode,
                                  char *name, size_t name_len, char *id, size_t id_len) {
    if (name_len) name[0] = '\0';
    if (id_len) id[0] = '\0';
    if (!target || !target[0] || !keycode || !keycode[0]) return 0;
    struct cfg_snap *snap = NULL;
    const cJSON *root = get_device_list_acquire(&snap);
    if (!root) return 0;
    int found = 0;
    const cJSON *devs = cJSON_GetObjectItemCaseSensitive(root, "devices");
    const cJSON *dev = cJSON_IsArray(devs) ? find_device(devs, target, 1, NULL, 0) : NULL;
    const cJSON *cmds = dev ? cJSON_GetObjectItemCaseSensitive(dev, "commands") : NULL;
    const cJSON *c;
    cJSON_ArrayForEach(c, cmds) {
        const char *k = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(c, "keyCode"));
        if (!k || !k[0]) k = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(c, "raw"));
        const char *n = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(c, "name"));
        if (!k || !n || !n[0] || strcasecmp(k, keycode) != 0) continue;
        snprintf(name, name_len, "%s", n);
        const char *cid = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(c, "id"));
        if (cid) snprintf(id, id_len, "%s", cid);
        found = 1;
        break;
    }
    release_device_list(&snap);
    return found;
}

int hw_device_command_ha_class_ref(const char *target, int match_mode,
                                   const char *command_id, const char *command,
                                   const char *transport, const char *plugin_id_filter,
                                   char *cls, size_t cls_len) {
    if (cls && cls_len) cls[0] = '\0';
    if (!target || ((!command_id || !command_id[0]) && (!command || !command[0]))) return 0;
    struct cfg_snap *snap = NULL;
    const cJSON *root = get_device_list_acquire(&snap);
    if (!root) return 0;
    int is_ha = 0;
    const cJSON *devs = cJSON_GetObjectItemCaseSensitive(root, "devices");
    const cJSON *dev = cJSON_IsArray(devs) ? find_device(devs, target, match_mode, NULL, 0) : NULL;
    int ambiguous = 0;
    const cJSON *c = dev ? find_device_command(dev, command_id, command, transport, plugin_id_filter, 0, &ambiguous) : NULL;
    if (c && routes_to_ha(dev, c)) {
        is_ha = 1;
        ha_cmd_t hc;
        if (device_is_home_assistant(dev) && ha_resolve(devs, dev, c, &hc) == 0) {
            if (cls && cls_len) snprintf(cls, cls_len, "%s", hc.cls);
        } else {
            /* exported false or gone: its own class still tells a power command from the rest. A
             * Combined device's "ha" command has no class: its name, as the activity queue reads
             * the device's power commands (config_store.c, orchestrator_queue.c) */
            const cJSON *jc = cJSON_GetObjectItemCaseSensitive(c, "class");
            const cJSON *jn = cJSON_GetObjectItemCaseSensitive(c, "name");
            if (cls && cls_len)
                ha_command_class(cJSON_IsString(jc) ? jc->valuestring : NULL, cJSON_IsString(jn) ? jn->valuestring : NULL,
                                 cls, cls_len);
        }
    }
    release_device_list(&snap);
    return is_ha;
}

int hw_device_command_never_ir(const char *target, int match_mode,
                               const char *command_id, const char *command,
                               const char *transport, const char *plugin_id_filter) {
    if (!target) return 0;
    struct cfg_snap *snap = NULL;
    const cJSON *root = get_device_list_acquire(&snap);
    if (!root) return 0;
    int never = 0;
    const cJSON *devs = cJSON_GetObjectItemCaseSensitive(root, "devices");
    const cJSON *dev = cJSON_IsArray(devs) ? find_device(devs, target, match_mode, NULL, 0) : NULL;
    if (dev && device_is_home_assistant(dev)) {
        never = 1;
    } else if (dev && ((command_id && command_id[0]) || (command && command[0]))) {
        int ambiguous = 0;
        const cJSON *c = find_device_command(dev, command_id, command, transport, plugin_id_filter, 0, &ambiguous);
        never = c && routes_to_ha(dev, c);
    }
    release_device_list(&snap);
    return never;
}

int hw_device_command_value_check_ref(const char *target, int match_mode,
                                      const char *command_id, const char *command,
                                      const char *transport, const char *plugin_id_filter,
                                      const cJSON *value, const cJSON *by, int at_save) {
    if (!target || !target[0] || ((!command_id || !command_id[0]) && (!command || !command[0]))) return 0;
    /* no value: the editors of today write none; such a binding saves, and at a press it sends
     * nothing and is logged "value required" (12.4) */
    if ((!value || cJSON_IsNull(value)) && (!by || cJSON_IsNull(by))) return 0;
    struct cfg_snap *snap = NULL;
    const cJSON *root = get_device_list_acquire(&snap);
    if (!root) return 0;
    int rc = 0;
    const cJSON *devs = cJSON_GetObjectItemCaseSensitive(root, "devices");
    const cJSON *dev = cJSON_IsArray(devs) ? find_device(devs, target, match_mode, NULL, 0) : NULL;
    int ambiguous = 0;
    const cJSON *c = dev ? find_device_command(dev, command_id, command, transport, plugin_id_filter, 0, &ambiguous) : NULL;
    if (c && routes_to_ha(dev, c)) {
        ha_cmd_t hc;
        int r = ha_resolve(devs, dev, c, &hc);
        /* a command that is not exported is checked too: its value is saved with the binding. A
         * save takes a select option a catalog could offer (at_save) */
        if (r == 0 || r == HW_ERR_HA_NOT_EXPORTED) rc = ha_value_check(devs, dev, c, &hc, value, by, at_save);
    }
    release_device_list(&snap);
    return rc;
}

/* The refusal text of a save: "<value out of range>: <where> (device <id>, command <name>)" */
static void value_refusal_why(int rc, const char *where, const char *dev, const char *cmd, char *why, size_t len) {
    if (!why || !len) return;
    snprintf(why, len, "%s: %s (device %s, command %s)",
             rc == HW_ERR_VALUE_RANGE ? "value out of range" : ha_refusal_why(rc),
             where && where[0] ? where : "binding", dev && dev[0] ? dev : "?", cmd && cmd[0] ? cmd : "?");
}

/* The device a stored step names; in a device's own power sequence (own_device) that device */
static void step_device_id(const cJSON *st, const char *own_device, char *out, size_t len) {
    const cJSON *jd = cJSON_GetObjectItemCaseSensitive(st, "deviceId");
    out[0] = '\0';
    if (own_device) snprintf(out, len, "%s", own_device);
    else if (cJSON_IsString(jd) && jd->valuestring) snprintf(out, len, "%s", jd->valuestring);
    else if (cJSON_IsNumber(jd)) snprintf(out, len, "%ld", (long)jd->valuedouble);
}

/* One step object of a sequence: 0, or the refusal of its value. With own_device (a power
 * sequence) every step is that device's command, as parse_steps() stores it: its deviceId is not
 * read. */
static int step_value_problem(const cJSON *st, const char *own_device, int at_save, char *dev, size_t dev_len) {
    if (!cJSON_IsObject(st)) return 0;
    const char *type = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(st, "type"));
    if (type && (strcasecmp(type, "Delay") == 0 || strcasecmp(type, "Switched") == 0 ||
                 strcasecmp(type, "ActivitySwitched") == 0 || strcasecmp(type, "BTCommand") == 0))
        return 0;
    step_device_id(st, own_device, dev, dev_len);
    return hw_device_command_value_check_ref(
        dev, 0, cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(st, "commandId")),
        cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(st, "command")),
        cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(st, "transport")),
        cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(st, "plugin")),
        cJSON_GetObjectItemCaseSensitive(st, "value"), NULL, at_save);
}

int hw_steps_value_check(const cJSON *steps, const char *own_device, const char *seq, int at_save, char *why,
                         size_t why_len) {
    const cJSON *st;
    if (!cJSON_IsArray(steps)) return 0;
    int i = 0;
    cJSON_ArrayForEach(st, steps) {
        char dev[32];
        int rc = step_value_problem(st, own_device, at_save, dev, sizeof(dev));
        if (rc != 0) {
            char where[64];
            snprintf(where, sizeof(where), "%s[%d]", seq ? seq : "steps", i);
            value_refusal_why(rc, where, dev,
                              cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(st, "command")), why, why_len);
            return rc;
        }
        i++;
    }
    return 0;
}

/* 1 when the step's command is found and takes no fixed value (not a Home Assistant slider or
 * select); 0 when it takes one or is not found (a command the same save adds keeps its value) */
static int step_value_unused(const cJSON *devs, const cJSON *st, const char *own_device) {
    char dev_id[32] = "";
    step_device_id(st, own_device, dev_id, sizeof(dev_id));
    const char *type = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(st, "type"));
    if (type && strcasecmp(type, "Command") != 0) return 1; /* delays, Switched, raw BTCommand */
    const cJSON *dev = dev_id[0] ? find_device(devs, dev_id, 0, NULL, 0) : NULL;
    if (!dev) return 0;
    int ambiguous = 0;
    const cJSON *c = find_device_command(dev, cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(st, "commandId")),
                                         cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(st, "command")),
                                         cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(st, "transport")),
                                         cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(st, "plugin")), 0, &ambiguous);
    if (!c) return 0;
    if (!routes_to_ha(dev, c)) return 1;
    ha_cmd_t hc;
    int r = ha_resolve(devs, dev, c, &hc);
    if (r != 0 && r != HW_ERR_HA_NOT_EXPORTED) return 0;
    return strcmp(hc.kind, "slider") != 0 && strcmp(hc.kind, "select") != 0;
}

void hw_steps_drop_unused_values(cJSON *steps, const char *own_device) {
    if (!cJSON_IsArray(steps)) return;
    struct cfg_snap *snap = NULL;
    const cJSON *root = get_device_list_acquire(&snap);
    const cJSON *devs = root ? cJSON_GetObjectItemCaseSensitive(root, "devices") : NULL;
    cJSON *st;
    cJSON_ArrayForEach(st, steps) {
        if (!cJSON_IsObject(st) || !cJSON_GetObjectItemCaseSensitive(st, "value")) continue;
        if (cJSON_IsArray(devs) && step_value_unused(devs, st, own_device))
            cJSON_DeleteItemFromObjectCaseSensitive(st, "value");
    }
    if (root) release_device_list(&snap);
}

int hw_device_command_ha_kind(const char *target, int match_mode, const char *command, char *out, size_t len) {
    if (out && len) out[0] = '\0';
    if (!target || !target[0] || !command || !command[0]) return 0;
    struct cfg_snap *snap = NULL;
    const cJSON *root = get_device_list_acquire(&snap);
    if (!root) return 0;
    int found = 0;
    const cJSON *devs = cJSON_GetObjectItemCaseSensitive(root, "devices");
    const cJSON *dev = cJSON_IsArray(devs) ? find_device(devs, target, match_mode, NULL, 0) : NULL;
    int ambiguous = 0;
    const cJSON *c = dev ? find_device_command(dev, NULL, command, NULL, NULL, 0, &ambiguous) : NULL;
    if (c && routes_to_ha(dev, c)) {
        ha_cmd_t hc;
        int r = ha_resolve(devs, dev, c, &hc);
        if (r == 0 || r == HW_ERR_HA_NOT_EXPORTED) {
            if (out && len) snprintf(out, len, "%s", hc.kind);
            found = 1;
        }
    }
    release_device_list(&snap);
    return found;
}

/* path: where j sits ("activities.-1.VolumeUp"); page_dev: the device of a "devices.<id>"
 * section, for its bindings without a deviceId (hub_rf's device page and its screen buttons) */
static int bindings_check_rec(const cJSON *j, char *path, size_t plen, const char *page_dev, int depth,
                              char *why, size_t why_len) {
    if (!j || depth > 32) return 0;
    if (cJSON_IsObject(j)) {
        const cJSON *jd = cJSON_GetObjectItemCaseSensitive(j, "deviceId");
        if (!jd) jd = cJSON_GetObjectItemCaseSensitive(j, "targetDevice"); /* the older name, as the remotes read it */
        const char *cmd = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(j, "command"));
        const char *cid = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(j, "commandId"));
        char dev[32] = "";
        if (cJSON_IsString(jd) && jd->valuestring) snprintf(dev, sizeof(dev), "%s", jd->valuestring);
        else if (cJSON_IsNumber(jd)) snprintf(dev, sizeof(dev), "%ld", (long)jd->valuedouble);
        else if (!jd && page_dev) snprintf(dev, sizeof(dev), "%s", page_dev);
        if (dev[0] && strcmp(dev, "0") != 0 && ((cmd && cmd[0]) || (cid && cid[0]))) {
            int rc = hw_device_command_value_check_ref(
                dev, 0, cid, cmd, cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(j, "transport")),
                cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(j, "plugin")),
                cJSON_GetObjectItemCaseSensitive(j, "value"), cJSON_GetObjectItemCaseSensitive(j, "by"), 1);
            if (rc != 0) {
                value_refusal_why(rc, path, dev, cmd ? cmd : cid, why, why_len);
                return rc;
            }
        }
    }
    if (!cJSON_IsObject(j) && !cJSON_IsArray(j)) return 0;
    size_t base = strlen(path);
    /* the children of a "devices" object are device pages: their key is the device */
    int pages = base >= 7 && strcmp(path + base - 7, "devices") == 0 && (base == 7 || path[base - 8] == '.') &&
                cJSON_IsObject(j);
    const cJSON *c;
    int i = 0;
    cJSON_ArrayForEach(c, j) {
        if (cJSON_IsArray(j)) snprintf(path + base, plen - base, "[%d]", i);
        else snprintf(path + base, plen - base, "%s%s", base ? "." : "", c->string ? c->string : "");
        const char *pd = pages && c->string ? c->string : page_dev;
        int rc = bindings_check_rec(c, path, plen, pd, depth + 1, why, why_len);
        path[base] = '\0';
        if (rc != 0) return rc;
        i++;
    }
    return 0;
}

int hw_bindings_value_check(const cJSON *j, char *why, size_t why_len) {
    char path[160] = "";
    return bindings_check_rec(j, path, sizeof(path), NULL, 0, why, why_len);
}

static int hw_device_command_send_match(const char *target, int match_mode,
                                        const char *command_id, const char *command,
                                        const char *transport, const char *plugin_id_filter,
                                        int strict_ambig, int action, int value) {
    s_send_wait_ms = 0;
    if (!target || ((!command_id || !command_id[0]) && (!command || !command[0]))) return -1;

    /* The shared device list (no copy per key): a save meanwhile publishes a new one and leaves
     * this one alone until it is released */
    struct cfg_snap *snap = NULL;
    const cJSON *root = get_device_list_acquire(&snap);
    if (!root) return -4;
    int ret = send_match_in(root, target, match_mode, command_id, command, transport, plugin_id_filter, strict_ambig, action, value);
    event_end(ret);
    release_device_list(&snap);
    return ret;
}

void hw_device_command_skipped_ref(const char *target, int match_mode,
                                   const char *command_id, const char *command,
                                   const char *transport, const char *plugin_id,
                                   int action, const char *reason) {
    t_skip_reason = reason;
    hw_device_command_send_match(target, match_mode, command_id, command, transport, plugin_id, 0, action, HW_VALUE_NONE);
    t_skip_reason = NULL;
}

/* A key hub_btstack sends to a host itself (bt_ack_key_fn) */
static void *bt_own_key_event(const char *device, const char *command_id, const char *command,
                              const char *button, int action) {
    struct cfg_snap *snap = NULL;
    const cJSON *root = get_device_list_acquire(&snap);
    if (!root) return NULL;
    ha_send_ctx_t ctx;
    ha_ctx_init(&ctx, HA_ORIGIN_BT_REMOTE);
    ctx.button = button;
    ha_send_ctx_t *prev = ha_ctx_push(&ctx);
    const cJSON *dev = find_device(cJSON_GetObjectItemCaseSensitive(root, "devices"), device, 1, NULL, 0);
    const cJSON *cmd = dev ? find_device_command(dev, command_id, command, NULL, NULL, 0, NULL) : NULL;
    if (cmd) {
        event_begin(dev, cmd, command, action);
        dcmd_set_transport("bt", NULL);
        if (action == HW_BTN_ACTION_TAP || action == HW_BTN_ACTION_PRESS) command_noted(dev, cmd, command, NULL);
    }
    ha_ctx_pop(prev);
    release_device_list(&snap);
    return dcmd_take();
}

void hw_bt_events_init(void) {
    bt_ack_set_key_listener(bt_own_key_event, bt_event_done);
}

static __thread char t_last_plugin_req_id[PLUGIN_IPC_REQ_ID_MAX];

void hw_plugin_last_req_id(char *out, size_t out_sz) {
    if (!out || out_sz == 0) return;
    snprintf(out, out_sz, "%s", t_last_plugin_req_id);
}

int hw_device_command_send_ref(const char *target, int match_mode,
                               const char *command_id, const char *command,
                               const char *transport, const char *plugin_id,
                               int action, int value) {
    t_last_plugin_req_id[0] = '\0';
    return hw_device_command_send_match(target, match_mode, command_id, command, transport, plugin_id, 0, action, value);
}

int hw_device_command_send_api_ref(const char *target, int match_mode,
                                   const char *command_id, const char *command,
                                   const char *transport, const char *plugin_id,
                                   int action, int value) {
    t_last_plugin_req_id[0] = '\0';
    return hw_device_command_send_match(target, match_mode, command_id, command, transport, plugin_id, 1, action, value);
}

int hw_device_command_send_action(const char *target, int match_mode, const char *command, int action) {
    return hw_device_command_send_match(target, match_mode, NULL, command, NULL, NULL, 0, action, HW_VALUE_NONE);
}

int hw_device_command_send_value(const char *target, int match_mode, const char *command, int action, int value) {
    return hw_device_command_send_match(target, match_mode, NULL, command, NULL, NULL, 0, action, value);
}

int hw_device_command_send(const char *device_id, const char *command) {
    return hw_device_command_send_match(device_id, 0, NULL, command, NULL, NULL, 0, HW_BTN_ACTION_TAP, HW_VALUE_NONE);
}

int hw_device_command_send_by_id(const char *device_id, const char *command) {
    return hw_device_command_send_match(device_id, 1, NULL, command, NULL, NULL, 0, HW_BTN_ACTION_TAP, HW_VALUE_NONE);
}

int hw_device_command_send_by_name(const char *device_name, const char *command) {
    return hw_device_command_send_match(device_name, 2, NULL, command, NULL, NULL, 0, HW_BTN_ACTION_TAP, HW_VALUE_NONE);
}

static int device_exists_in(const cJSON *root, const char *target, int match_mode) {
    cJSON *devs = cJSON_GetObjectItemCaseSensitive(root, "devices");
    if (!devs || !cJSON_IsArray(devs)) return 0;
    return find_device(devs, target, match_mode, NULL, 0) != NULL;
}

int hw_device_exists(const char *target, int match_mode) {
    if (!target || !target[0]) return 0;
    struct cfg_snap *snap = NULL;
    const cJSON *root = get_device_list_acquire(&snap);
    if (!root) return 0;
    int found = device_exists_in(root, target, match_mode);
    release_device_list(&snap);
    return found;
}

static int device_command_exists_in(const cJSON *root, const char *target, int match_mode, const char *command) {
    cJSON *devs = cJSON_GetObjectItemCaseSensitive(root, "devices");
    if (!devs || !cJSON_IsArray(devs)) return 0;
    const cJSON *target_dev = find_device(devs, target, match_mode, NULL, 0);
    if (!target_dev) return 0;

    int is_mqtt = 0;
    cJSON *j_men2 = cJSON_GetObjectItemCaseSensitive(target_dev, "mqttEnabled");
    if (j_men2) {
        if (cJSON_IsTrue(j_men2)) is_mqtt = 1;
        else if (cJSON_IsNumber(j_men2) && j_men2->valueint > 0) is_mqtt = 1;
        else if (cJSON_IsString(j_men2) && (strcmp(j_men2->valuestring, "1") == 0 || strcasecmp(j_men2->valuestring, "true") == 0)) is_mqtt = 1;
    }
    cJSON *j_dtype = cJSON_GetObjectItemCaseSensitive(target_dev, "type");
    if (j_dtype && cJSON_IsString(j_dtype) && strcasestr(j_dtype->valuestring, "mqtt")) is_mqtt = 1;
    cJSON *j_dmfg = cJSON_GetObjectItemCaseSensitive(target_dev, "manufacturer");
    if (j_dmfg && cJSON_IsString(j_dmfg) && strcasestr(j_dmfg->valuestring, "mqtt")) is_mqtt = 1;
    cJSON *j_mtop = cJSON_GetObjectItemCaseSensitive(target_dev, "mqttTopic");
    if (j_mtop && cJSON_IsString(j_mtop) && j_mtop->valuestring && j_mtop->valuestring[0]) is_mqtt = 1;
    if (is_mqtt && !net_device_kind(target_dev) && !device_is_combined(target_dev)) return 1;

    /* Connect and Disconnect are found in the list like any command, as the sender looks them
     * up (the sanitizer adds both to every Bluetooth device). Accepted for any device, a job
     * with Connect for an infrared device was acknowledged and that step sent nothing. */

    cJSON *cmds = cJSON_GetObjectItemCaseSensitive(target_dev, "commands");
    if (cmds && cJSON_IsArray(cmds)) {
        const char *alt = command_alt_name(command);

        const cJSON *c_elem = NULL;
        cJSON_ArrayForEach(c_elem, cmds) {
            cJSON *c_name = cJSON_GetObjectItemCaseSensitive(c_elem, "name");
            if (c_name && cJSON_IsString(c_name) && c_name->valuestring) {
                if (strcmp(c_name->valuestring, command) == 0 ||
                    strcasecmp(c_name->valuestring, command) == 0 ||
                    (alt && (strcmp(c_name->valuestring, alt) == 0 || strcasecmp(c_name->valuestring, alt) == 0))) {
                    return 1;
                }
            }
        }
    }
    return 0;
}

int hw_device_command_transport_off_ref(const char *target, int match_mode,
                                        const char *command_id, const char *command,
                                        const char *transport, const char *plugin_id) {
    if (!target || !target[0] || ((!command_id || !command_id[0]) && (!command || !command[0]))) return 0;
    struct cfg_snap *snap = NULL;
    const cJSON *root = get_device_list_acquire(&snap);
    if (!root) return 0;
    int off = 0;
    const cJSON *devs = cJSON_GetObjectItemCaseSensitive(root, "devices");
    const cJSON *dev = cJSON_IsArray(devs) ? find_device(devs, target, match_mode, NULL, 0) : NULL;
    if (dev && device_is_combined(dev)) {
        int ambig = 0;
        const cJSON *c = find_device_command(dev, command_id, command, transport, plugin_id, 0, &ambig);
        if (c) {
            int tr = device_command_transport(dev, c);
            if (!tr) off = 1;
            else if (tr == DEV_TR_PLUGIN) {
                char pid[64] = {0};
                device_command_plugin_id(dev, c, pid, sizeof(pid));
                if (!pid[0] || !device_has_plugin_id(dev, pid)) off = 1;
            }
        }
    }
    release_device_list(&snap);
    return off;
}

int hw_device_command_transport_off(const char *target, int match_mode, const char *command) {
    return hw_device_command_transport_off_ref(target, match_mode, NULL, command, NULL, NULL);
}

/* The send path's choice of transport, for one command: 1 when it goes to hub_btstack. A combined
 * device by the command's transport; any other device as hw_device_command_send_action() picks it:
 * a plugin, network or BLE advertising command first, then a BT device, a HID: code or a link
 * command. An infrared device that names a Bluetooth host (bdaddr) is not Bluetooth, nor is a
 * command the device does not have (cmd NULL: the sender refuses it). cmd is the command object
 * find_device_command() gave, as the sender found it: with one name on two transports of a
 * combined device, its name alone does not say which one goes out. */
static int device_command_is_bt(const cJSON *dev, const cJSON *cmd) {
    /* a command the device does not have is refused by the sender (-6): nothing goes out */
    if (!dev || !cmd) return 0;
    /* a macro is run by hw_macro.c, step by step later: the command itself writes no key line */
    if (device_command_is_macro(cmd)) return 0;
    const cJSON *kc = cJSON_GetObjectItemCaseSensitive(cmd, "keyCode");
    if (!cJSON_IsString(kc) || !kc->valuestring[0]) kc = cJSON_GetObjectItemCaseSensitive(cmd, "raw");
    const char *code = cJSON_IsString(kc) && kc->valuestring ? kc->valuestring : "";
    /* nor does a saved script: bt_script.c writes its lines */
    if (strncmp(code, BT_SCRIPT_PREFIX, BT_SCRIPT_PREFIX_LEN) == 0) return 0;
    if (device_is_combined(dev)) return device_command_transport(dev, cmd) == DEV_TR_BT;

    char plugin_id[64];
    if (plugin_mgr_device_plugin_id(dev, plugin_id, sizeof(plugin_id)) || net_device_kind(dev)) return 0;
    if (strncasecmp(code, "PLUGIN:", 7) == 0 ||
        strncmp(code, BLE_ADV_KEYCODE_PREFIX, BLE_ADV_KEYCODE_PREFIX_LEN) == 0) return 0;

    const cJSON *type = cJSON_GetObjectItemCaseSensitive(dev, "type");
    if (cJSON_IsString(type) && type->valuestring &&
        (strcasecmp(type->valuestring, "BT") == 0 || strcasecmp(type->valuestring, "BTHID") == 0 ||
         strcasestr(type->valuestring, "bluetooth"))) return 1;
    const char *name = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(cmd, "name"));
    if (!name) name = "";
    return strncasecmp(code, "HID:", 4) == 0 || strncasecmp(code, "G:HID", 5) == 0 ||
           strncasecmp(code, "PS3:", 4) == 0 ||
           strcasecmp(name, "Connect") == 0 || strcasecmp(name, "Disconnect") == 0 ||
           strcasecmp(name, "BT_CONNECT") == 0 || strcasecmp(name, "BT_DISCONNECT") == 0;
}

int hw_device_command_is_bt(const char *target, int match_mode, const char *command) {
    return hw_device_command_is_bt_ref(target, match_mode, NULL, command, NULL, NULL);
}

int hw_device_command_is_bt_ref(const char *target, int match_mode, const char *command_id, const char *command,
                                const char *transport, const char *plugin_id) {
    int by_id = command_id && command_id[0];
    if (!target || !target[0] || (!by_id && (!command || !command[0]))) return 0;
    struct cfg_snap *snap = NULL;
    const cJSON *root = get_device_list_acquire(&snap);
    if (!root) return 0;
    const cJSON *devs = cJSON_GetObjectItemCaseSensitive(root, "devices");
    const cJSON *dev = cJSON_IsArray(devs) ? find_device(devs, target, match_mode, NULL, 0) : NULL;
    /* the command the sender takes: by id (its name, when the id is stale), else by name, with the
     * request's transport and plugin as filters */
    int ambig = 0;
    const cJSON *cmd = dev ? find_device_command(dev, command_id, command, transport, plugin_id, 0, &ambig) : NULL;
    int bt = device_command_is_bt(dev, cmd);
    release_device_list(&snap);
    return bt;
}

/* 1 when the transport of a stored command can confirm it: bt, http, ha, a plugin (when it replies);
 * a macro sends commands of its own */
static int command_can_ack(const cJSON *dev, const cJSON *cmd) {
    if (device_command_is_macro(cmd) || routes_to_ha(dev, cmd) || device_command_is_bt(dev, cmd)) return 1;
    if (strncasecmp(json_text(cmd, "keyCode"), "PLUGIN:", 7) == 0) return 1;
    if (device_is_combined(dev)) return (device_command_transport(dev, cmd) & (DEV_TR_PLUGIN | DEV_TR_HTTP)) != 0;
    char plugin[64] = "";
    return plugin_mgr_device_plugin_id(dev, plugin, sizeof(plugin)) || net_device_kind(dev) == NET_KIND_HTTP;
}

int hw_device_command_unconfirmed_ref(const char *target, int match_mode, const char *command_id, const char *command,
                                      const char *transport, const char *plugin_id) {
    int by_id = command_id && command_id[0];
    if (!target || !target[0] || (!by_id && (!command || !command[0]))) return 0;
    struct cfg_snap *snap = NULL;
    const cJSON *root = get_device_list_acquire(&snap);
    if (!root) return 0;
    const cJSON *devs = cJSON_GetObjectItemCaseSensitive(root, "devices");
    const cJSON *dev = cJSON_IsArray(devs) ? find_device(devs, target, match_mode, NULL, 0) : NULL;
    int ambig = 0;
    const cJSON *cmd = dev ? find_device_command(dev, command_id, command, transport, plugin_id, 0, &ambig) : NULL;
    int unconfirmed = cmd && !command_can_ack(dev, cmd);
    release_device_list(&snap);
    return unconfirmed;
}

int hw_steps_contract_check(const cJSON *steps, const char *own_device, const char *seq, char *why, size_t why_len) {
    if (!cJSON_IsArray(steps)) return 0;
    struct cfg_snap *snap = NULL;
    const cJSON *root = get_device_list_acquire(&snap);
    const cJSON *devs = root ? cJSON_GetObjectItemCaseSensitive(root, "devices") : NULL;
    int i = 0, rc = 0;
    const cJSON *st;
    cJSON_ArrayForEach(st, steps) {
        const char *problem = cJSON_IsObject(st) ? step_contract_problem(st) : NULL;
        if (!problem && cJSON_IsObject(st) && step_complete_of(st) == STEP_COMPLETE_ACKED) {
            char dev_id[32] = "";
            step_device_id(st, own_device, dev_id, sizeof(dev_id));
            const cJSON *dev = cJSON_IsArray(devs) && dev_id[0] ? find_device(devs, dev_id, 0, NULL, 0) : NULL;
            int ambiguous = 0;
            const cJSON *c = dev ? find_device_command(dev, json_text(st, "commandId"), json_text(st, "command"),
                                                       json_text(st, "transport"), json_text(st, "plugin"), 0, &ambiguous)
                                 : NULL;
            if (c && !command_can_ack(dev, c)) problem = "complete cannot be acked: the command's transport confirms nothing";
        }
        if (problem) {
            if (why && why_len) snprintf(why, why_len, "%s[%d]: %s", seq ? seq : "steps", i, problem);
            rc = -1;
            break;
        }
        i++;
    }
    if (root) release_device_list(&snap);
    return rc;
}

int hw_device_command_exists_ref(const char *target, int match_mode,
                                 const char *command_id, const char *command,
                                 const char *transport, const char *plugin_id) {
    if (!target || !target[0] || ((!command_id || !command_id[0]) && (!command || !command[0]))) return 0;
    struct cfg_snap *snap = NULL;
    const cJSON *root = get_device_list_acquire(&snap);
    if (!root) return 0;
    int found = 0;
    if (command_id && command_id[0]) {
        const cJSON *devs = cJSON_GetObjectItemCaseSensitive(root, "devices");
        const cJSON *dev = cJSON_IsArray(devs) ? find_device(devs, target, match_mode, NULL, 0) : NULL;
        int ambig = 0;
        if (dev && find_device_command(dev, command_id, command, transport, plugin_id, 0, &ambig)) found = 1;
    } else {
        found = device_command_exists_in(root, target, match_mode, command);
    }
    release_device_list(&snap);
    return found;
}

cJSON *hw_device_command_copy_ref(const char *target, int match_mode, const char *command_id, const char *command,
                                  const char *transport, const char *plugin_id) {
    if (!target || !target[0] || ((!command_id || !command_id[0]) && (!command || !command[0]))) return NULL;
    struct cfg_snap *snap = NULL;
    const cJSON *root = get_device_list_acquire(&snap);
    if (!root) return NULL;
    const cJSON *devs = cJSON_GetObjectItemCaseSensitive(root, "devices");
    const cJSON *dev = cJSON_IsArray(devs) ? find_device(devs, target, match_mode, NULL, 0) : NULL;
    int ambig = 0;
    const cJSON *c = dev ? find_device_command(dev, command_id, command, transport, plugin_id, 0, &ambig) : NULL;
    cJSON *copy = c ? cJSON_Duplicate(c, 1) : NULL;
    release_device_list(&snap);
    return copy;
}

int hw_device_command_ambiguous_ref(const char *target, int match_mode,
                                    const char *command_id, const char *command,
                                    const char *transport, const char *plugin_id) {
    if (!target || !target[0]) return 0;
    struct cfg_snap *snap = NULL;
    const cJSON *root = get_device_list_acquire(&snap);
    if (!root) return 0;
    const cJSON *devs = cJSON_GetObjectItemCaseSensitive(root, "devices");
    const cJSON *dev = cJSON_IsArray(devs) ? find_device(devs, target, match_mode, NULL, 0) : NULL;
    int ambig = 0;
    if (dev) (void)find_device_command(dev, command_id, command, transport, plugin_id, 1, &ambig);
    release_device_list(&snap);
    return ambig;
}

int hw_device_command_exists(const char *target, int match_mode, const char *command) {
    if (!target || !target[0] || !command || !command[0]) return 0;
    struct cfg_snap *snap = NULL;
    const cJSON *root = get_device_list_acquire(&snap);
    if (!root) return 0;
    int found = device_command_exists_in(root, target, match_mode, command);
    release_device_list(&snap);
    return found;
}

int hw_bthid_send_report(const uint8_t *report, size_t len) {
    if (!report || len == 0) return -1;

    char hex[256] = {0};
    size_t hlen = 0;
    for (size_t i = 0; i < len && (hlen + 3) < sizeof(hex); i++) {
        snprintf(hex + hlen, sizeof(hex) - hlen, "%02X", report[i]);
        hlen += 2;
    }
    snprintf(hex + hlen, sizeof(hex) - hlen, "\n");

    bt_inst_id_t inst;
    bt_route_role(BT_ROLE_HID_HOST, inst);
    int fd = open_bt_pipe(inst);
    if (fd >= 0) {
        write(fd, hex, strlen(hex));
        close(fd);
        return 0;
    }
    return -1;
}

/* The host of a device and, when inst is not NULL, its hub_btstack instance */
static int device_bt_host_in(const cJSON *root, const char *device_id, char *out, size_t outlen, char *inst) {
    cJSON *devs = root ? cJSON_GetObjectItemCaseSensitive(root, "devices") : NULL;
    if (!devs || !cJSON_IsArray(devs)) return 0;
    cJSON *dev = NULL;
    cJSON_ArrayForEach(dev, devs) {
        cJSON *j_id = cJSON_GetObjectItemCaseSensitive(dev, "id");
        char id_str[64] = {0};
        if (j_id && cJSON_IsNumber(j_id)) snprintf(id_str, sizeof(id_str), "%ld", (long)j_id->valuedouble);
        else if (j_id && cJSON_IsString(j_id) && j_id->valuestring) snprintf(id_str, sizeof(id_str), "%s", j_id->valuestring);
        if (strcmp(id_str, device_id) != 0) continue;

        bt_inst_id_t dev_inst;
        bt_route_device(dev, BT_ROLE_HID_HOST, dev_inst);
        if (inst) snprintf(inst, sizeof(bt_inst_id_t), "%s", dev_inst);
        cJSON *j_bta = cJSON_GetObjectItemCaseSensitive(dev, "bdaddr");
        if (!j_bta) j_bta = cJSON_GetObjectItemCaseSensitive(dev, "btHost");
        if (j_bta && cJSON_IsString(j_bta) && hub_valid_bdaddr(j_bta->valuestring)) {
            snprintf(out, outlen, "%s", j_bta->valuestring);
            return 1;
        }
        /* Same fallback as the send path: a BT device without an address uses the default host */
        cJSON *j_type = cJSON_GetObjectItemCaseSensitive(dev, "type");
        int is_bt = (j_type && cJSON_IsString(j_type) && j_type->valuestring &&
                     (strcasecmp(j_type->valuestring, "BT") == 0 || strcasecmp(j_type->valuestring, "BTHID") == 0 ||
                      strcasestr(j_type->valuestring, "bluetooth"))) ||
                    (device_is_combined(dev) && (device_transports(dev, NULL) & DEV_TR_BT));
        if (!is_bt) return 0;
        char addr[32];
        default_bt_host(dev_inst, addr, sizeof(addr));
        if (!hub_valid_bdaddr(addr)) return 0;
        snprintf(out, outlen, "%s", addr);
        return 1;
    }
    return 0;
}

int hw_device_bt_host_inst(const char *device_id, char *out, size_t outlen, char *inst) {
    if (inst) snprintf(inst, sizeof(bt_inst_id_t), "%s", BT_INSTANCE_DEFAULT);
    if (!device_id || !device_id[0] || !out || outlen < 18) return 0;
    out[0] = '\0';
    struct cfg_snap *snap = NULL;
    const cJSON *root = get_device_list_acquire(&snap);
    int found = device_bt_host_in(root, device_id, out, outlen, inst);
    release_device_list(&snap);
    return found;
}

int hw_device_bt_host(const char *device_id, char *out, size_t outlen) {
    return hw_device_bt_host_inst(device_id, out, outlen, NULL);
}

int hw_device_bt_disconnect(const char *device_id) {
    char addr[32];
    bt_inst_id_t inst;
    if (!hw_device_bt_host_inst(device_id, addr, sizeof(addr), inst)) return -1;
    char cmd[64];
    snprintf(cmd, sizeof(cmd), "disconnect_host %s\n", addr);
    printf("[*] BT: closing the link of device %s (host %s) after its power off\n", device_id, addr);
    fflush(stdout);
    /* Through the key pipe, behind the device's power-off key: over the command socket the
     * close could overtake the key still waiting in the pipe, and the device stayed on */
    int fd = g_dry_run ? -1 : open_bt_pipe(inst);
    if (fd >= 0) {
        ssize_t w = write(fd, cmd, strlen(cmd));
        close(fd);
        if (w == (ssize_t)strlen(cmd)) return 0;
    }
    return hub_send_btstack_cmd_to(inst, cmd);
}

/* RELEASE on every instance's key pipe: 0 when one took it */
int hw_bt_release_all(void) {
    bt_inst_id_t ids[BT_ADAPTERS_MAX];
    int n = bt_route_instances(ids), took = 0;
    for (int i = 0; i < n; i++) {
        int fd = open_bt_pipe(ids[i]);
        if (fd < 0) continue;
        took += write(fd, "RELEASE\n", 8) == 8;
        close(fd);
    }
    return took ? 0 : -1;
}

/* The plugin's reply to a step that waits for it is the result of the step's command */
static void plugin_event_done(void *arg, int ok, const char *reason) {
    dcmd_done((dcmd_t *)arg, ok > 0 ? DCMD_ACKED : ok == 0 ? DCMD_FAILED : DCMD_SENT,
              ok > 0 ? NULL : ok < 0 ? "no reply from the plugin" : reason && reason[0] ? reason : "the plugin refused it");
}

/* The plugin's reply to a step that does not wait for it: the activity machine is told, the step's
 * event said "sent" long ago */
static void plugin_step_done(void *arg, int ok, const char *reason) {
    dcmd_step_done((unsigned)(uintptr_t)arg, ok > 0 ? DCMD_ACKED : ok == 0 ? DCMD_FAILED : DCMD_SENT,
                   ok != 0 ? NULL : reason && reason[0] ? reason : "the plugin refused it");
}

int hw_plugin_command_send(const char *plugin_id, const char *dev_id, const char *dev_name,
                          const char *command, int action, int value, const cJSON *config) {
    /* the id goes into the socket path */
    if (!plugin_mgr_is_safe_id(plugin_id) || !command || !command[0]) return -1;

    char sock_path[128];
    snprintf(sock_path, sizeof(sock_path), HARMONY_PLUGINS_RUN_DIR "/%s.sock", plugin_id);

    const char *action_str = "press";
    if (action == HW_BTN_ACTION_RELEASE) action_str = "release";
    else if (action == HW_BTN_ACTION_REPEAT) action_str = "repeat";
    else if (action == HW_BTN_ACTION_TAP) action_str = "tap";

    char hub_name[64];
    hw_get_hub_name(hub_name, sizeof(hub_name));
    if (g_dry_run) {
        printf("[DRY-RUN] Plugin command simulated: plugin=%s dev=%s (%s) cmd=%s action=%s val=%d hub=%s sock=%s\n",
               plugin_id, dev_id ? dev_id : "", dev_name ? dev_name : "", command, action_str, value, hub_name, sock_path);
        return 0;
    }

    int s = socket(AF_UNIX, SOCK_DGRAM, 0);
    if (s < 0) return -1;

    struct sockaddr_un sun;
    memset(&sun, 0, sizeof(sun));
    sun.sun_family = AF_UNIX;
    strncpy(sun.sun_path, sock_path, sizeof(sun.sun_path) - 1);

    char req_id[PLUGIN_IPC_REQ_ID_MAX] = {0};
    int replies = g_ha_ctx && dcmd_transport() && (action == HW_BTN_ACTION_TAP || action == HW_BTN_ACTION_PRESS);
    int want_reply = replies && g_ha_ctx->want_reply;
    /* every other step of a sequence: a refusal is a late failure, as over Bluetooth and HTTP */
    unsigned step = replies && !want_reply ? dcmd_take_step() : 0;
    if (want_reply) plugin_ipc_track_begin();
    else if (step) plugin_ipc_track_spare();
    if (!g_dry_run && plugin_ipc_alloc_req(plugin_id, dev_id, command, req_id, sizeof(req_id)) == 0) {
        snprintf(t_last_plugin_req_id, sizeof(t_last_plugin_req_id), "%s", req_id);
    } else {
        t_last_plugin_req_id[0] = '\0';
    }
    if (want_reply || step) plugin_ipc_track_end();
    dcmd_t *ev = want_reply && req_id[0] ? dcmd_take() : NULL;
    cJSON *said = dcmd_sent_begin(ev); /* device_command waits for the reply, command_sent does not */
    if (ev && plugin_ipc_on_reply(req_id, plugin_event_done, ev) != 0) {
        dcmd_give(ev);
        ev = NULL;
    }
    if (step && plugin_ipc_on_reply(req_id, plugin_step_done, (void *)(uintptr_t)step) != 0) {
        dcmd_give_step(step); /* 64 replies are waited for: this one is not */
        step = 0;
    }

    cJSON *msg = cJSON_CreateObject();
    if (msg) {
        if (req_id[0]) cJSON_AddStringToObject(msg, "id", req_id);
        cJSON_AddStringToObject(msg, "plugin_id", plugin_id);
        cJSON_AddStringToObject(msg, "hub_name", hub_name);
        cJSON_AddStringToObject(msg, "device_id", dev_id ? dev_id : "");
        cJSON_AddStringToObject(msg, "device_name", dev_name ? dev_name : "");
        cJSON_AddStringToObject(msg, "command", command);
        cJSON_AddStringToObject(msg, "action", action_str);
        cJSON_AddNumberToObject(msg, "value", value);
        /* When it was queued (CLOCK_MONOTONIC ms): a plugin drops a repeat that waited too long */
        struct timespec ts;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        cJSON_AddNumberToObject(msg, "ts", (double)((uint64_t)ts.tv_sec * 1000ULL + (uint64_t)ts.tv_nsec / 1000000ULL));
        if (config) {
            /* A device with no "config" object goes as itself, but not its command list nor its
             * input list (up to 32 entries of 63-byte names): the datagram outgrew the plugin's
             * 4 KB buffer and the fields after them were lost */
            cJSON *cfg = cJSON_CreateObject();
            const cJSON *it = NULL;
            cJSON_ArrayForEach(it, config) {
                if (it->string && strcmp(it->string, "commands") != 0 && strcmp(it->string, "inputs") != 0) {
                    cJSON_AddItemReferenceToObject(cfg, it->string, (cJSON *)it);
                }
            }
            cJSON_AddItemToObject(msg, "config", cfg);
        }
    }

    char *json = msg ? cJSON_PrintUnformatted(msg) : NULL;
    ssize_t sent = -1;
    if (json) {
        /* Never waits: this runs under the lock of every device send, and a plugin busy with
         * a slow device (its queue full) stalled IR and Bluetooth keys behind it */
        sent = sendto(s, json, strlen(json), MSG_DONTWAIT, (struct sockaddr *)&sun, sizeof(sun));
        int werr = errno;
        if (sent <= 0 && ev && plugin_ipc_take_back(req_id)) dcmd_give(ev); /* ends with this failure */
        if (sent <= 0 && step && plugin_ipc_take_back(req_id)) dcmd_give_step(step);
        errno = werr;
        if (sent < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            printf("[!] Plugin '%s' busy (queue full): '%s' %s dropped\n", plugin_id, command, action_str);
            dcmd_note(DCMD_FAILED, "plugin busy");
        }
        free(json);
    } else {
        if (ev && plugin_ipc_take_back(req_id)) dcmd_give(ev);
        if (step && plugin_ipc_take_back(req_id)) dcmd_give_step(step);
    }
    dcmd_sent_tell(said, sent > 0);
    if (msg) cJSON_Delete(msg);
    close(s);
    return (sent > 0) ? 0 : -1;
}
