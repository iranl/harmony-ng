/* Settings > System > Learn infrared (plan-remote-ir.md, phase 4): the remote's receiver learns a
 * code of another remote, which goes to the Hub's inbox (GET /api/ir-learned) to be saved to a
 * device in the web UI. The drawing is in remote_ui_settings.c (render_settings_ir_learn()). */
#define _GNU_SOURCE
#include "remote_ui.h"
#include "remote_ir.h"
#include "remote_ir_rx.h"
#include "remote_input.h"
#include "../ir_encoder.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define LEARN_TIMEOUT_MS  30000
#define LEARN_CODE_MAX    16384
#define LEARN_PENDING_FILE REMOTE_IR_DIR "/learned_pending.txt" /* saved while the Hub was away */

static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;
static volatile ir_learn_stage_t s_stage = IR_LEARN_IDLE;
static volatile int s_cancel;
static volatile int s_presses;       /* presses heard in this learn */
static volatile int s_weak;          /* the last press was too weak or too short */
static volatile int s_no_receiver;   /* the receiver gave no samples: it does not work */
static uint64_t s_started_ms;
static char *s_codes[3];             /* the presses heard, up to three */
static char *s_result;               /* the accepted code */
static uint32_t s_result_hz;
static int s_thread_running;

static void free_codes(void) {
    for (int i = 0; i < 3; i++) {
        free(s_codes[i]);
        s_codes[i] = NULL;
    }
}

/* The shorter of two matching presses (a shorter hold, fewer repeat frames) */
static char *pick_shorter(const char *a, const char *b) {
    return strdup(strlen(a) <= strlen(b) ? a : b);
}

static void *learn_thread(void *arg) {
    (void)arg;
    char *buf = malloc(LEARN_CODE_MAX);
    if (!buf) {
        s_stage = IR_LEARN_FAILED;
        pthread_mutex_lock(&s_lock);
        s_thread_running = 0;
        pthread_mutex_unlock(&s_lock);
        return NULL;
    }
    while (!s_cancel && (s_stage == IR_LEARN_LISTEN || s_stage == IR_LEARN_AGAIN)) {
        int left = (int)(LEARN_TIMEOUT_MS - (int64_t)(get_monotonic_ms() - s_started_ms));
        if (left <= 0) {
            s_stage = IR_LEARN_TIMEOUT;
            break;
        }
        uint32_t hz = 0;
        int rc = remote_ir_rx_capture(buf, LEARN_CODE_MAX, left, &s_cancel, &hz);
        if (rc == REMOTE_IR_RX_TIMEOUT) {
            s_stage = IR_LEARN_TIMEOUT;
            break;
        }
        if (rc == REMOTE_IR_RX_CANCELLED) break;
        if (rc == REMOTE_IR_RX_ERR || rc == REMOTE_IR_RX_NO_DATA) {
            s_no_receiver = rc == REMOTE_IR_RX_NO_DATA;
            s_stage = IR_LEARN_FAILED;
            break;
        }
        if (rc == REMOTE_IR_RX_WEAK) {
            s_weak = 1;
            g_screen_dirty = true;
            continue;
        }
        s_weak = 0;
        remote_haptic_tap();
        pthread_mutex_lock(&s_lock);
        int n = s_presses < 3 ? s_presses : 2;
        if (s_presses >= 3) { /* keep the last two: start the comparison over */
            free(s_codes[0]);
            s_codes[0] = s_codes[1];
            s_codes[1] = s_codes[2];
            s_codes[2] = NULL;
        }
        s_codes[n] = strdup(buf);
        s_presses++;
        /* any two of the presses that match: accepted (an RC5-type toggle bit makes two in a
         * row differ, the third then matches the first) */
        char *found = NULL;
        for (int i = 0; i <= n && !found; i++)
            for (int j = i + 1; j <= n && !found; j++)
                if (s_codes[i] && s_codes[j] && remote_ir_rx_same(s_codes[i], s_codes[j]))
                    found = pick_shorter(s_codes[i], s_codes[j]);
        if (found) {
            free(s_result);
            s_result = found;
            s_result_hz = hz;
            s_stage = IR_LEARN_RESULT;
        } else {
            s_stage = IR_LEARN_AGAIN;
            if (s_presses >= 4) { /* four presses and no two match: start over */
                free_codes();
                s_presses = 0;
                s_stage = IR_LEARN_LISTEN;
            }
        }
        pthread_mutex_unlock(&s_lock);
        g_screen_dirty = true;
    }
    free(buf);
    g_ir_learning = false;
    pthread_mutex_lock(&s_lock);
    s_thread_running = 0;
    pthread_mutex_unlock(&s_lock);
    g_screen_dirty = true;
    return NULL;
}

static void start_listening(void) {
    pthread_mutex_lock(&s_lock);
    if (s_thread_running) {
        pthread_mutex_unlock(&s_lock);
        return;
    }
    free_codes();
    free(s_result);
    s_result = NULL;
    s_presses = 0;
    s_weak = 0;
    s_no_receiver = 0;
    s_cancel = 0;
    s_started_ms = get_monotonic_ms();
    s_stage = IR_LEARN_LISTEN;
    g_ir_learning = true; /* no suspend while it listens (remote_ir_busy()) */
    pthread_t t;
    if (pthread_create(&t, NULL, learn_thread, NULL) == 0) {
        pthread_detach(t);
        s_thread_running = 1;
    } else {
        s_stage = IR_LEARN_FAILED;
        g_ir_learning = false;
    }
    pthread_mutex_unlock(&s_lock);
}

void ui_ir_learn_open(void) {
    if (!remote_ir_rx_available()) {
        show_notice(tr(STR_IR_LEARN_UNAVAILABLE), 2500);
        return;
    }
    g_settings_subview = SETTINGS_VIEW_IR_LEARN;
    g_selected_sub_item = 0;
    start_listening();
}

void ui_ir_learn_close(void) {
    s_cancel = 1;
    if (s_stage != IR_LEARN_SAVING) s_stage = IR_LEARN_IDLE;
}

ir_learn_stage_t ui_ir_learn_stage(void) {
    return s_stage;
}

void ui_ir_learn_info(ir_learn_info_t *info) {
    memset(info, 0, sizeof(*info));
    info->stage = s_stage;
    info->presses = s_presses;
    info->weak = s_weak;
    info->no_receiver = s_no_receiver;
    int64_t left = LEARN_TIMEOUT_MS - (int64_t)(get_monotonic_ms() - s_started_ms);
    info->seconds_left = left > 0 ? (int)((left + 999) / 1000) : 0;
    pthread_mutex_lock(&s_lock);
    if (s_result) {
        info->carrier_hz = s_result_hz;
        /* frames and length from the raw string: a space of 20 ms or more ends a frame */
        static int32_t t[2046];
        uint32_t hz = 0;
        int n = ir_parse_harmony_raw(s_result, &hz, t, sizeof(t) / sizeof(t[0]));
        if (!info->carrier_hz) info->carrier_hz = hz;
        for (int i = 0; i < n; i++) {
            uint32_t us = (uint32_t)(t[i] < 0 ? -t[i] : t[i]);
            info->length_ms += us;
            if (t[i] < 0 && us >= 20000) info->frames++;
        }
        if (n > 0 && t[n - 1] > 0) info->frames++;
        info->length_ms /= 1000;
    }
    pthread_mutex_unlock(&s_lock);
}

int ui_ir_learn_button_count(void) {
    switch (s_stage) {
        case IR_LEARN_RESULT: return 3;          /* Send, Again, Save to Hub */
        case IR_LEARN_SAVED:
        case IR_LEARN_SAVED_LATER:
        case IR_LEARN_TIMEOUT:
        case IR_LEARN_FAILED: return 2;          /* Done, Again */
        default: return 1;                       /* Cancel */
    }
}

/* ---- saving to the Hub ---- */

static char *s_save_code;

static int pending_add(const char *code) {
    mkdir(REMOTE_IR_DIR, 0755);
    FILE *f = fopen(LEARN_PENDING_FILE, "a");
    if (!f) return -1;
    fprintf(f, "%s\n", code);
    fclose(f);
    return 0;
}

static void *save_thread(void *arg) {
    (void)arg;
    int ok = g_rf_link_connected && remote_ir_send_learned(s_save_code) == 0;
    if (!ok && pending_add(s_save_code) == 0) s_stage = IR_LEARN_SAVED_LATER;
    else s_stage = ok ? IR_LEARN_SAVED : IR_LEARN_FAILED;
    free(s_save_code);
    s_save_code = NULL;
    g_screen_dirty = true;
    return NULL;
}

static volatile int s_pending_running;

static void *pending_thread(void *arg) {
    (void)arg;
    FILE *f = fopen(LEARN_PENDING_FILE, "r");
    if (!f) {
        s_pending_running = 0;
        return NULL;
    }
    char *line = NULL;
    size_t cap = 0;
    ssize_t n;
    int all = 1;
    while ((n = getline(&line, &cap, f)) > 0) {
        while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = '\0';
        if (n > 0 && remote_ir_send_learned(line) != 0) {
            all = 0;
            break;
        }
    }
    free(line);
    fclose(f);
    if (all) unlink(LEARN_PENDING_FILE); /* else tried again in a minute, from the first */
    s_pending_running = 0;
    return NULL;
}

/* The codes saved while the Hub was away go out once it is back: main loop, every pass */
void ui_ir_learn_tick(uint64_t now) {
    static uint64_t s_last_try;
    if (s_pending_running || !g_rf_link_connected || now - s_last_try < 60000) return;
    s_last_try = now;
    if (access(LEARN_PENDING_FILE, F_OK) != 0) return;
    s_pending_running = 1;
    pthread_t t;
    if (pthread_create(&t, NULL, pending_thread, NULL) == 0) pthread_detach(t);
    else s_pending_running = 0;
}

void ui_ir_learn_action(int idx) {
    ir_learn_stage_t st = s_stage;
    if (st == IR_LEARN_RESULT) {
        if (idx == 0) {
            pthread_mutex_lock(&s_lock);
            int rc = s_result ? remote_ir_play_code(s_result) : -1;
            pthread_mutex_unlock(&s_lock);
            if (rc != 0) show_notice(tr(STR_IR_LEARN_SEND_FAILED), 2000);
        } else if (idx == 1) {
            start_listening();
        } else if (idx == 2) {
            pthread_mutex_lock(&s_lock);
            s_save_code = s_result ? strdup(s_result) : NULL;
            pthread_mutex_unlock(&s_lock);
            if (!s_save_code) return;
            s_stage = IR_LEARN_SAVING;
            pthread_t t;
            if (pthread_create(&t, NULL, save_thread, NULL) == 0) pthread_detach(t);
            else {
                free(s_save_code);
                s_save_code = NULL;
                s_stage = IR_LEARN_FAILED;
            }
        }
        g_screen_dirty = true;
        return;
    }
    if (st == IR_LEARN_SAVED || st == IR_LEARN_SAVED_LATER || st == IR_LEARN_TIMEOUT || st == IR_LEARN_FAILED) {
        if (idx == 0) {
            ui_ir_learn_close();
            settings_go_back();
        } else {
            start_listening();
        }
        g_screen_dirty = true;
        return;
    }
    if (st != IR_LEARN_SAVING) { /* Cancel */
        ui_ir_learn_close();
        settings_go_back();
    }
}
