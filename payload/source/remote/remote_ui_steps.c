/* The step a running switch is at, on the switch screen (RF_MSG_STEP_STATE from the Hub): the
 * device and command, how it ended, and the last step that failed. It only says what happens: the
 * switch screen opens and closes by RF_MSG_ACTIVITY_SYNC and its own time limits, whether or not
 * step frames arrive. */
#include "remote_ui.h"
#include "remote_command_text.h"
#include "utf8_cut.h"

#include <pthread.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    bool known;
    uint8_t state, why, step, total;
    char device[RF_STEP_DEV_LEN + 1];
    char command[RF_STEP_CMD_LEN + 1];
} step_t;

/* Frames come on the RF thread, the screen is drawn on the UI thread */
static pthread_mutex_t s_steps_lock = PTHREAD_MUTEX_INITIALIZER;
static step_t s_now, s_failed;

void ui_steps_reset(void) {
    pthread_mutex_lock(&s_steps_lock);
    memset(&s_now, 0, sizeof(s_now));
    memset(&s_failed, 0, sizeof(s_failed));
    pthread_mutex_unlock(&s_steps_lock);
}

void ui_steps_on_frame(const rf_frame_t *f) {
    const uint8_t *p = f->payload;
    /* a step of a switch this screen does not show */
    if (!g_is_switching_activity || p[1] != rf_step_tag(g_switching_target_id)) return;
    step_t s = { .known = true, .state = p[0], .step = p[2], .total = p[3], .why = p[4] };
    memcpy(s.device, &p[5], RF_STEP_DEV_LEN);
    memcpy(s.command, &p[5 + RF_STEP_DEV_LEN], RF_STEP_CMD_LEN);
    pthread_mutex_lock(&s_steps_lock);
    s_now = s;
    if (s.state == RF_STEP_FAILED) s_failed = s;
    pthread_mutex_unlock(&s_steps_lock);
    g_screen_dirty = true;
}

const char *remote_step_device_name(const char *id) {
    const char *name = "";
    int alike = 0;
    for (int i = 0; i < g_rf_device_count && id[0]; i++) {
        const rf_device_t *d = &g_rf_devices[i];
        if (strcmp(d->id, id) == 0) return d->name;
        /* the pushed list has the first 4 bytes of an id: enough when one device alone has them */
        if (strlen(d->id) == 4 && strncmp(d->id, id, 4) == 0 && ++alike == 1) name = d->name;
    }
    return alike == 1 ? name : "";
}

/* "Samsung TV: InputHdmi1": the device's name from the pushed list */
static void step_name(const step_t *s, char *out, size_t len) {
    char cmd[RF_STEP_CMD_LEN + 1];
    const char *dev = remote_step_device_name(s->device);
    remote_command_display_copy(cmd, sizeof(cmd), s->command);
    snprintf(out, len, "%s%s%s", dev, dev[0] && cmd[0] ? ": " : "", cmd);
}

static const char *result_text(uint8_t state) {
    switch (state) {
        case RF_STEP_PAUSE:    return "";
        case RF_STEP_WAITING:  return tr(STR_STEP_WAITING);
        case RF_STEP_ACKED:    return tr(STR_STEP_ACKED);
        case RF_STEP_VERIFIED: return tr(STR_STEP_VERIFIED);
        case RF_STEP_SKIPPED:  return tr(STR_STEP_SKIPPED);
        case RF_STEP_FAILED:   return tr(STR_STEP_FAILED);
        case RF_STEP_ASK:      return tr(STR_STEP_ASK);
        default:               return tr(STR_STEP_SENT); /* also a result of a newer Hub */
    }
}

static const char *why_text(uint8_t why) {
    switch (why) {
        case RF_STEP_WHY_ALREADY_ON:    return tr(STR_WHY_ALREADY_ON);
        case RF_STEP_WHY_ALREADY_OFF:   return tr(STR_WHY_ALREADY_OFF);
        case RF_STEP_WHY_ALREADY_SET:   return tr(STR_WHY_ALREADY_SET);
        case RF_STEP_WHY_NO_ANSWER:     return tr(STR_WHY_NO_ANSWER);
        case RF_STEP_WHY_NOT_CONNECTED: return tr(STR_WHY_NOT_CONNECTED);
        case RF_STEP_WHY_REFUSED:       return tr(STR_WHY_REFUSED);
        case RF_STEP_WHY_NOT_CONFIRMED: return tr(STR_WHY_NOT_CONFIRMED);
        default:                        return "";
    }
}

/* "Skipped, already on" */
static void result_line(const step_t *s, char *out, size_t len) {
    /* the question's text says already that the step failed */
    const char *why = s->state == RF_STEP_ASK ? "" : why_text(s->why);
    snprintf(out, len, "%s%s%s", result_text(s->state), why[0] ? ", " : "", why);
}

static uint16_t result_color(uint8_t state) {
    switch (state) {
        case RF_STEP_FAILED:   return RGB_RED;
        case RF_STEP_ASK:      return RGB_YELLOW;
        case RF_STEP_ACKED:
        case RF_STEP_VERIFIED: return RGB_GREEN;
        default:               return RGB_TEXT_MUTED;
    }
}

bool ui_steps_render(void) {
    pthread_mutex_lock(&s_steps_lock);
    step_t now = s_now, failed = s_failed;
    pthread_mutex_unlock(&s_steps_lock);
    if (!now.known) return false;

    char text[128], result[64];
    bool open = now.state == RF_STEP_WAITING || now.state == RF_STEP_ASK;
    int done = open && now.step > 0 ? now.step - 1 : now.step;
    /* A full bar must not say the Hub is done: the last step's own wait still runs */
    ui_progress(180, now.total && done < now.total ? done * 100 / now.total : -1, RGB_TEAL);
    step_name(&now, text, sizeof(text));
    ui_label(12, 192, 216, 48, text[0] ? text : tr(STR_PLEASE_WAIT), &g_font_main, RGB_TEAL, true);
    result_line(&now, result, sizeof(result));
    /* a command that is left out can jump over the waits after it, so a number may be missing */
    if (now.total) snprintf(text, sizeof(text), "%u / %u%s%s", now.step, now.total, result[0] ? "    " : "", result);
    else snprintf(text, sizeof(text), "%s", result);
    ui_label(10, 242, 220, 30, text, g_theme.font_main_base, result_color(now.state), true);

    if (failed.known && now.state != RF_STEP_FAILED) {
        step_name(&failed, text, sizeof(text));
        result_line(&failed, result, sizeof(result));
        ui_label(10, 275, 220, 21, text, g_theme.font_main_base, RGB_RED, true);
        ui_label(10, 296, 220, 21, result, g_theme.font_main_base, RGB_RED, true);
    } else {
        ui_label(10, 275, 220, 42, tr(STR_SCREEN_LOCKED_SWITCH), g_theme.font_main_base, RGB_TEXT_MUTED, true);
    }
    return true;
}

void ui_steps_ended(void) {
    pthread_mutex_lock(&s_steps_lock);
    step_t failed = s_failed;
    pthread_mutex_unlock(&s_steps_lock);
    ui_steps_reset();
    if (!failed.known) return;
    char name[128], text[192], notice[sizeof(g_notice_msg)];
    step_name(&failed, name, sizeof(name));
    snprintf(text, sizeof(text), "%s: %s", tr(STR_STEP_FAILED), name);
    utf8_copy(notice, sizeof(notice), text);
    show_notice(notice, 4000);
}
