/* Home Assistant devices from the Hub (docs/HARMONY_RF_PROTOCOL.md 5.3). See remote_ha.h. */
#include "remote_ha.h"
#include "remote_state.h"
#include "remote_rf.h"
#include "remote_ui.h"
#include "remote_i18n.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define HA_CMDS_MAX 256                   /* a command index is one byte */

typedef struct {
    bool is_ha;
    bool own_order;                       /* RF_HA_DEV_OWN_ORDER */
    int n;                                /* commands with a kind */
    uint8_t kinds[HA_CMDS_MAX];
    uint8_t fields[HA_CMDS_MAX];          /* RF_HA_FIELD_*: what each shows of the state */
    char group[REMOTE_HA_GROUP_SIZE];
    char area[REMOTE_HA_AREA_SIZE];
} ha_dev_t;

typedef struct {
    uint8_t dev, cmd;
    char text[REMOTE_HA_LABEL_SIZE];
} ha_label_t;

typedef struct {
    uint8_t dev, cmd, opt;
    char text[REMOTE_HA_OPTION_SIZE];
} ha_option_t;

/* The Hub sends at most RF_HA_TEXT_FRAMES_MAX text parts in a push: as many entries is room for
 * every label and option it can send */
#define HA_LABELS_MAX  RF_HA_TEXT_FRAMES_MAX
#define HA_OPTIONS_MAX RF_HA_TEXT_FRAMES_MAX

static ha_dev_t s_devs[MAX_RF_DEVICES];
static ha_label_t s_labels[HA_LABELS_MAX];
static int s_label_count;
static ha_option_t s_options[HA_OPTIONS_MAX];
static int s_option_count;

typedef struct {
    uint8_t dev, cmd;
    char text[REMOTE_HA_RANGE_SIZE];
} ha_range_text_t;
static ha_range_text_t s_ranges[RF_HA_TEXT_FRAMES_MAX];
static int s_range_count;

/* A device's last RF_MSG_HA_STATE; -1 for what is not known. A device that is not available has
 * nothing known. */
typedef struct {
    int8_t power, muted;
    int16_t level, volume, input;
    int16_t color_temp, hue;              /* a light's white and colour: at most one is known */
    uint16_t kelvin[2];                   /* its white's range, warmest first; 0 none */
    int16_t mode, fan_mode;               /* a thermostat's, as options of their selects */
    int16_t room;                         /* and its room in tenths of a degree, RF_HA_TEMP_NONE */
} ha_state_t;

static const ha_state_t STATE_UNKNOWN = { .power = -1, .muted = -1, .level = -1, .volume = -1, .input = -1,
                                          .color_temp = -1, .hue = -1, .mode = -1, .fan_mode = -1,
                                          .room = RF_HA_TEMP_NONE };

#define ROUNDING 10 /* thousandths a slider's value may be off when it comes back (sent_came_back()) */

/* A value this remote sent: resent until its ACK, and shown until the Hub tells the same value, at
 * most HOLD_MS: another state meanwhile may have left before Home Assistant applied the value */
typedef struct {
    bool used, in_flight;
    bool confirmed;                       /* the Hub told the same value: nothing left to hold */
    uint8_t dev, cmd, kind, seq, tries;
    int16_t value;
    int16_t prev;                         /* s_last_sent before it: back when it was not sent */
    uint64_t sent_ms;
    char label[18];
} ha_sent_t;

/* The state a value leads to takes over 2 s: Home Assistant gathers changes for 2 s (docs/API.md
 * 13.4 rule 6), then the Hub sends at most one event a second per device. A shorter hold shows the
 * old value for a moment in between. */
#define HOLD_MS      6000
#define ACK_WAIT_MS  300                  /* the Hub answers after it passed the value on */
#define SEND_TRIES   3
#define SENT_MAX     8

/* The RF thread writes the states and ends a wait, the main thread sends */
static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;
static ha_state_t s_states[MAX_RF_DEVICES];
static ha_sent_t s_sent[SENT_MAX];
static int16_t s_last_sent[MAX_RF_DEVICES][HA_CMDS_MAX]; /* -1 none */
/* The colour a light went to for the last one sent, when it is another: it cannot show every one */
static int16_t s_hue_answer[MAX_RF_DEVICES];             /* -1 none */

/* The value remote_ha_send_later() keeps, one at a time */
static struct {
    bool used;
    uint8_t dev, cmd;
    int16_t value;
    uint64_t due_ms;
    char label[18];
} s_later;

volatile int g_ha_bridge = -1;

static void forget_state_locked(int dev) {
    if (s_later.dev == dev) s_later.used = false;
    s_states[dev] = STATE_UNKNOWN;
    s_hue_answer[dev] = -1;
    for (int c = 0; c < HA_CMDS_MAX; c++) s_last_sent[dev][c] = -1;
    for (int i = 0; i < SENT_MAX; i++)
        if (s_sent[i].used && s_sent[i].dev == dev) s_sent[i].used = false;
}

void remote_ha_clear(void) {
    pthread_mutex_lock(&s_lock);
    memset(s_devs, 0, sizeof(s_devs));
    s_label_count = 0;
    s_option_count = 0;
    s_range_count = 0;
    for (int d = 0; d < MAX_RF_DEVICES; d++) forget_state_locked(d);
    pthread_mutex_unlock(&s_lock);
}

/* One frame per RF_HA_FRAME_CMDS commands, from payload[15] on; a frame sent again writes the same */
void remote_ha_device_frame(const uint8_t *p) {
    uint8_t dev = p[0];
    if (dev >= MAX_RF_DEVICES) return;
    ha_dev_t *d = &s_devs[dev];
    d->is_ha = true;
    d->own_order = p[1] & RF_HA_DEV_OWN_ORDER;
    int n = p[2] > RF_HA_FRAME_CMDS ? RF_HA_FRAME_CMDS : p[2], first = p[15];
    for (int i = 0; i < n && first + i < HA_CMDS_MAX; i++) {
        uint8_t b = p[3 + i / 2];
        int bit = 3 * i;
        unsigned two = p[16 + bit / 8] | (bit / 8 < 8 ? p[17 + bit / 8] << 8 : 0);
        uint8_t field = (uint8_t)((two >> (bit % 8)) & 7); /* RF_HA_FIELD_*: all 8 are known */
        /* a kind this remote does not know is shown and not sent (5.3): kept as is */
        d->kinds[first + i] = (uint8_t)(i % 2 ? b >> 4 : b & 0x0F);
        d->fields[first + i] = field;
        if (first + i >= d->n) d->n = first + i + 1;
    }
}

/* Writes one part of a text at its offset; a part sent again lands on the same bytes */
static void put_part(char *buf, size_t size, uint8_t off, const uint8_t *part) {
    size_t n = strnlen((const char *)part, RF_HA_TEXT_PART);
    if (off >= size - 1) return;
    if (off + n > size - 1) n = size - 1 - off;
    size_t len = strlen(buf);
    if (off > len) return; /* an earlier part is missing: a gap would join the wrong bytes */
    memcpy(buf + off, part, n);
    for (size_t i = off; i < off + n; i++)
        if ((unsigned char)buf[i] < 0x20 || (unsigned char)buf[i] == 0x7F) buf[i] = ' ';
    if (off + n > len) buf[off + n] = '\0';
}

void remote_ha_text_frame(const uint8_t *p) {
    uint8_t what = p[0], dev = p[1], cmd = p[2], opt = p[3], off = p[4];
    if (dev >= MAX_RF_DEVICES) return;
    switch (what) {
        case RF_HA_TEXT_GROUP:
            put_part(s_devs[dev].group, sizeof(s_devs[dev].group), off, &p[5]);
            break;
        case RF_HA_TEXT_AREA:
            put_part(s_devs[dev].area, sizeof(s_devs[dev].area), off, &p[5]);
            break;
        case RF_HA_TEXT_LABEL: {
            int i = 0;
            while (i < s_label_count && (s_labels[i].dev != dev || s_labels[i].cmd != cmd)) i++;
            if (i == s_label_count) {
                if (s_label_count >= HA_LABELS_MAX) return;
                memset(&s_labels[i], 0, sizeof(s_labels[i]));
                s_labels[i].dev = dev;
                s_labels[i].cmd = cmd;
                s_label_count++;
            }
            put_part(s_labels[i].text, sizeof(s_labels[i].text), off, &p[5]);
            break;
        }
        case RF_HA_TEXT_OPTION: {
            if (opt >= REMOTE_HA_OPTIONS_MAX) return;
            int i = 0;
            while (i < s_option_count &&
                   (s_options[i].dev != dev || s_options[i].cmd != cmd || s_options[i].opt != opt)) i++;
            if (i == s_option_count) {
                if (s_option_count >= HA_OPTIONS_MAX) return;
                memset(&s_options[i], 0, sizeof(s_options[i]));
                s_options[i].dev = dev;
                s_options[i].cmd = cmd;
                s_options[i].opt = opt;
                s_option_count++;
            }
            put_part(s_options[i].text, sizeof(s_options[i].text), off, &p[5]);
            break;
        }
        case RF_HA_TEXT_RANGE: {
            int i = 0;
            while (i < s_range_count && (s_ranges[i].dev != dev || s_ranges[i].cmd != cmd)) i++;
            if (i == s_range_count) {
                if (s_range_count >= RF_HA_TEXT_FRAMES_MAX) return;
                memset(&s_ranges[i], 0, sizeof(s_ranges[i]));
                s_ranges[i].dev = dev;
                s_ranges[i].cmd = cmd;
                s_range_count++;
            }
            put_part(s_ranges[i].text, sizeof(s_ranges[i].text), off, &p[5]);
            break;
        }
        default:
            break; /* a text this remote does not know */
    }
}

/* RF_MSG_HA_BRIDGE payload[1..18]: the icons chosen on the Hub for the Home Assistant levels */
static uint16_t s_icon_ids[RF_HA_ICON_COUNT];

uint16_t remote_ha_icon(int idx) {
    return idx >= 0 && idx < RF_HA_ICON_COUNT ? s_icon_ids[idx] : 0;
}

void remote_ha_bridge_frame(const uint8_t *p) {
    for (int i = 0; i < RF_HA_ICON_COUNT; i++)
        s_icon_ids[i] = (uint16_t)(p[1 + 2 * i] | (p[2 + 2 * i] << 8));
    int st = p[0] == 1 ? 1 : 0;
    if (st != g_ha_bridge) printf("[*] Home Assistant bridge: %s\n", st ? "connected" : "away");
    g_ha_bridge = st;
    g_screen_dirty = true;
}

bool remote_ha_range(int dev, int cmd_idx, remote_ha_range_t *r) {
    if (remote_ha_kind(dev, cmd_idx) != RF_HA_KIND_SLIDER || remote_ha_field(dev, cmd_idx) != RF_HA_FIELD_LEVEL)
        return false;
    for (int i = 0; i < s_range_count; i++) {
        if (s_ranges[i].dev != dev || s_ranges[i].cmd != cmd_idx) continue;
        char *at = s_ranges[i].text;
        r->low = strtod(at, &at);
        r->high = strtod(at, &at);
        r->step = strtod(at, &at);
        while (*at == ' ') at++;
        snprintf(r->unit, sizeof(r->unit), "%s", at);
        return r->high > r->low && r->step > 0;
    }
    return false;
}

static long nearest(double v) {
    return (long)(v < 0 ? v - 0.5 : v + 0.5);
}

/* A value in degrees. It travels as thousandths of the range, so one that is a multiple of the step
 * may be up to half a thousandth off: it is that multiple again. */
static double range_degrees(const remote_ha_range_t *r, int value) {
    double width = r->high - r->low, v = width * value / RF_HA_SLIDER_SCALE;
    double on_step = nearest(v / r->step) * r->step;
    double off = on_step > v ? on_step - v : v - on_step;
    if (value >= RF_HA_SLIDER_SCALE) return r->high;
    return r->low + (off <= width * 0.51 / RF_HA_SLIDER_SCALE && on_step <= width ? on_step : v);
}

int remote_ha_range_step(const remote_ha_range_t *r, int value, int way) {
    double width = r->high - r->low, at = (range_degrees(r, value) - r->low) / r->step;
    long n = nearest(at), below = n > at ? n - 1 : n;
    bool on = at - n < 0.001 && n - at < 0.001; /* one between two steps goes to the nearer end first */
    long to = on ? n + way : way > 0 ? below + 1 : below, last = (long)(width / r->step + 0.001);
    for (;; to += way) {
        if (to < 0) to = 0;
        if (to > last) return value; /* the range need not end on a step: nothing past the last one */
        int v = (int)nearest(to * r->step * RF_HA_SLIDER_SCALE / width);
        if (v != value || to == 0) return v; /* the same: the end of a wide range is a step's too */
    }
}

/* The decimals v needs, at most two */
static int decimals(double v) {
    for (int n = 0, scale = 1; n < 2; n++, scale *= 10) {
        double off = v * scale - nearest(v * scale);
        if (off < 0.001 && off > -0.001) return n;
    }
    return 2;
}

void remote_ha_range_text(const remote_ha_range_t *r, int value, char *buf, size_t size) {
    double v = range_degrees(r, value);
    int n = decimals(r->low), step = decimals(r->step);
    if (step > n) n = step;
    int scale = n < 2 ? 10 : 100;
    v = nearest(v * scale) / (double)scale; /* rounded here: "%.1f" makes "-0.0" of one just below zero */
    if (n < 1) n = decimals(v); /* one between two steps: 21.3 with a step of 1 */
    snprintf(buf, size, "%.*f %s", n, v, r->unit);
}

bool remote_ha_room_text(int dev, char *buf, size_t size) {
    if (!remote_ha_is_device(dev)) return false;
    pthread_mutex_lock(&s_lock);
    int t = s_states[dev].room;
    pthread_mutex_unlock(&s_lock);
    if (t == RF_HA_TEMP_NONE) return false;
    snprintf(buf, size, "%.*f°", t % 10 ? 1 : 0, t / 10.0);
    return true;
}

/* What the state has for a command, by its kind and field; -1 none */
static int field_value_locked(int dev, int cmd_idx) {
    const ha_state_t *st = &s_states[dev];
    remote_ha_range_t r;
    bool select = remote_ha_kind(dev, cmd_idx) == RF_HA_KIND_SELECT;
    switch (cmd_idx < s_devs[dev].n ? s_devs[dev].fields[cmd_idx] : RF_HA_FIELD_NONE) {
        case RF_HA_FIELD_POWER:  return st->power;
        case RF_HA_FIELD_MUTED:  return st->muted;
        /* off is 0 %, but a thermostat keeps its target while it is off */
        case RF_HA_FIELD_LEVEL:  return st->power == 0 && !remote_ha_range(dev, cmd_idx, &r) ? 0 : st->level;
        case RF_HA_FIELD_VOLUME: return st->volume;
        case RF_HA_FIELD_INPUT:  return st->input;
        case RF_HA_FIELD_COLOR_TEMP: return select ? st->mode : st->color_temp; /* RF_HA_FIELD_MODE */
        case RF_HA_FIELD_HUE:    return select ? st->fan_mode : st->hue;        /* RF_HA_FIELD_FAN_MODE */
        default:                 return -1;
    }
}

/* A light's white or colour. It shows one of them: one sent ends the other */
static bool is_color(int dev, int cmd_idx) {
    uint8_t field = remote_ha_field(dev, cmd_idx);
    return remote_ha_kind(dev, cmd_idx) != RF_HA_KIND_SELECT &&
           (field == RF_HA_FIELD_COLOR_TEMP || field == RF_HA_FIELD_HUE);
}

/* Between two hues, the shorter way round the circle */
static int hue_distance(int a, int b) {
    int off = abs(a - b);
    return off > RF_HA_SLIDER_SCALE / 2 ? RF_HA_SLIDER_SCALE - off : off;
}

static int16_t thousandths(const uint8_t *p) {
    unsigned v = (unsigned)(p[0] | (p[1] << 8));
    return v > RF_HA_SLIDER_SCALE ? -1 : (int16_t)v;
}

/* v is the value sent, as the state tells it. A slider's comes back rounded: the integration sends
 * whole percents, and a light keeps its brightness in steps of 1/255. */
static bool sent_came_back(const ha_sent_t *e, int v) {
    if (e->kind != RF_HA_KIND_SLIDER) return v == e->value;
    if (v < 0) return false;
    uint8_t field = s_devs[e->dev].fields[e->cmd];
    int off = field == RF_HA_FIELD_HUE ? hue_distance(v, e->value) : abs(v - e->value);
    remote_ha_range_t r; /* degrees come back as they were: another step is another value */
    if (remote_ha_range(e->dev, e->cmd, &r)) return off <= 1 || 2 * off * (r.high - r.low) < r.step * RF_HA_SLIDER_SCALE;
    return off <= (is_color(e->dev, e->cmd) ? HA_COLOR_ROUNDING : ROUNDING);
}

void remote_ha_state_frame(const uint8_t *p) {
    char id[5] = {0};
    memcpy(id, p, 4);
    int dev = -1;
    for (int i = 0; i < g_rf_device_count && dev < 0; i++)
        if (s_devs[i].is_ha && strncmp(g_rf_devices[i].id, id, 4) == 0 && strlen(g_rf_devices[i].id) <= 4) dev = i;
    if (dev < 0) return; /* not a Home Assistant device of this remote's push */
    ha_state_t st = STATE_UNKNOWN;
    if (p[4] & 1) {
        st.power = p[5] > 1 ? -1 : (int8_t)p[5];
        st.level = thousandths(&p[6]);
        st.volume = thousandths(&p[8]);
        st.muted = p[10] > 1 ? -1 : (int8_t)p[10];
        st.input = p[11] == RF_HA_INPUT_NONE ? -1 : p[11];
        st.color_temp = thousandths(&p[12]);
        st.hue = thousandths(&p[14]);
        /* never both (5.3): zeros from a Hub that does not know them */
        if (st.color_temp >= 0 && st.hue >= 0) st.color_temp = st.hue = -1;
        st.kelvin[0] = (uint16_t)(p[16] | (p[17] << 8));
        st.kelvin[1] = (uint16_t)(p[18] | (p[19] << 8));
        /* all zero (5.3): from a Hub that does not know them */
        if (p[20] || p[21] || p[22] || p[23]) {
            st.mode = p[20] == RF_HA_INPUT_NONE ? -1 : p[20];
            st.fan_mode = p[21] == RF_HA_INPUT_NONE ? -1 : p[21];
            st.room = (int16_t)(p[22] | (p[23] << 8));
        }
    }
    pthread_mutex_lock(&s_lock);
    s_states[dev] = st;
    for (int i = 0; i < SENT_MAX; i++) {
        ha_sent_t *e = &s_sent[i];
        if (!e->used || e->dev != dev || !sent_came_back(e, field_value_locked(dev, e->cmd))) continue;
        e->confirmed = true; /* the value sent came back: the states count again */
        if (!e->in_flight) e->used = false;
    }
    pthread_mutex_unlock(&s_lock);
    g_screen_dirty = true;
}

int remote_ha_power(int dev) {
    if (!remote_ha_is_device(dev)) return -1;
    pthread_mutex_lock(&s_lock);
    int v = s_states[dev].power;
    pthread_mutex_unlock(&s_lock);
    return v;
}

bool remote_ha_is_device(int dev) {
    return dev >= 0 && dev < MAX_RF_DEVICES && s_devs[dev].is_ha;
}

bool remote_ha_own_order(int dev) {
    return remote_ha_is_device(dev) && s_devs[dev].own_order;
}

uint8_t remote_ha_kind(int dev, int cmd_idx) {
    if (!remote_ha_is_device(dev)) return RF_HA_KIND_BUTTON;
    if (cmd_idx < 0 || cmd_idx >= s_devs[dev].n) return RF_HA_KIND_NOT_SENDABLE; /* the push did not say */
    return s_devs[dev].kinds[cmd_idx];
}

bool remote_ha_sendable(int dev, int cmd_idx) {
    return remote_ha_kind(dev, cmd_idx) <= RF_HA_KIND_SELECT;
}

uint8_t remote_ha_field(int dev, int cmd_idx) {
    if (!remote_ha_is_device(dev) || cmd_idx < 0 || cmd_idx >= s_devs[dev].n) return RF_HA_FIELD_NONE;
    return s_devs[dev].fields[cmd_idx];
}

const char *remote_ha_label(int dev, int cmd_idx) {
    for (int i = 0; i < s_label_count; i++)
        if (s_labels[i].dev == dev && s_labels[i].cmd == cmd_idx && s_labels[i].text[0]) return s_labels[i].text;
    return NULL;
}

int remote_ha_option_count(int dev, int cmd_idx) {
    int n = 0;
    for (int i = 0; i < s_option_count; i++)
        if (s_options[i].dev == dev && s_options[i].cmd == cmd_idx && s_options[i].opt + 1 > n) n = s_options[i].opt + 1;
    return n;
}

const char *remote_ha_option(int dev, int cmd_idx, int opt) {
    for (int i = 0; i < s_option_count; i++)
        if (s_options[i].dev == dev && s_options[i].cmd == cmd_idx && s_options[i].opt == opt) return s_options[i].text;
    return NULL;
}

const char *remote_ha_group(int dev) {
    return remote_ha_is_device(dev) && s_devs[dev].group[0] ? s_devs[dev].group : NULL;
}

const char *remote_ha_area(int dev) {
    return remote_ha_is_device(dev) && s_devs[dev].area[0] ? s_devs[dev].area : NULL;
}

bool remote_ha_away(void) {
    return g_ha_bridge == 0;
}

int remote_ha_flag(int dev, int cmd_idx) {
    uint8_t field = remote_ha_field(dev, cmd_idx), kind = remote_ha_kind(dev, cmd_idx);
    if ((kind != RF_HA_KIND_BUTTON && kind != RF_HA_KIND_SWITCH) ||
        (field != RF_HA_FIELD_POWER && field != RF_HA_FIELD_MUTED)) return -1;
    pthread_mutex_lock(&s_lock);
    int v = field_value_locked(dev, cmd_idx);
    pthread_mutex_unlock(&s_lock);
    return v;
}

static ha_sent_t *sent_locked(int dev, int cmd_idx) {
    for (int i = 0; i < SENT_MAX; i++)
        if (s_sent[i].used && s_sent[i].dev == dev && s_sent[i].cmd == cmd_idx) return &s_sent[i];
    return NULL;
}

/* A field belongs to one kind of command; another pair (a Hub that errs) shows nothing */
static bool field_fits(uint8_t kind, uint8_t field) {
    if (kind == RF_HA_KIND_SELECT)
        return field == RF_HA_FIELD_INPUT || field == RF_HA_FIELD_MODE || field == RF_HA_FIELD_FAN_MODE;
    return kind == RF_HA_KIND_SLIDER && (field == RF_HA_FIELD_LEVEL || field == RF_HA_FIELD_VOLUME ||
                                         field == RF_HA_FIELD_COLOR_TEMP || field == RF_HA_FIELD_HUE);
}

/* A value sent for the light's other one of white and colour than cmd_idx */
static bool other_color(const ha_sent_t *e, int dev, int cmd_idx) {
    return e->used && e->dev == dev && e->cmd != cmd_idx && is_color(dev, e->cmd);
}

/* One of those is held: the state does not have it yet */
static bool other_color_held_locked(int dev, int cmd_idx) {
    for (int i = 0; i < SENT_MAX; i++)
        if (!s_sent[i].confirmed && other_color(&s_sent[i], dev, cmd_idx)) return true;
    return false;
}

int remote_ha_value(int dev, int cmd_idx) {
    uint8_t kind = remote_ha_kind(dev, cmd_idx), field = remote_ha_field(dev, cmd_idx);
    if (!remote_ha_is_device(dev) || cmd_idx < 0 || cmd_idx >= HA_CMDS_MAX) return -1;
    pthread_mutex_lock(&s_lock);
    const ha_sent_t *e = sent_locked(dev, cmd_idx);
    int v = e && !e->confirmed ? e->value : (field_fits(kind, field) ? field_value_locked(dev, cmd_idx) : -1);
    if (s_later.used && s_later.dev == dev && s_later.cmd == cmd_idx) v = s_later.value;
    if (is_color(dev, cmd_idx) && other_color_held_locked(dev, cmd_idx)) v = -1; /* until the state says so too */
    if (kind == RF_HA_KIND_SLIDER && field == RF_HA_FIELD_HUE && v >= 0) {
        /* the red is at both ends: the knob stays at the one it was sent to */
        int sent = s_last_sent[dev][cmd_idx];
        if (sent >= 0 && abs(v - sent) > RF_HA_SLIDER_SCALE / 2 && hue_distance(v, sent) <= HA_COLOR_ROUNDING) v = sent;
    }
    pthread_mutex_unlock(&s_lock);
    return v;
}

int remote_ha_kelvin(int dev, int value) {
    if (!remote_ha_is_device(dev) || value < 0) return -1;
    pthread_mutex_lock(&s_lock);
    int lo = s_states[dev].kelvin[0], hi = s_states[dev].kelvin[1];
    pthread_mutex_unlock(&s_lock);
    if (lo <= 0 || hi <= lo) return -1;
    int k = lo + (int)((long)(hi - lo) * value / RF_HA_SLIDER_SCALE);
    k = (k + 5) / 10 * 10; /* a light's own steps are coarser */
    return k < lo ? lo : k > hi ? hi : k;
}

int remote_ha_key_base(int dev, int cmd_idx) {
    int v = remote_ha_value(dev, cmd_idx);
    if (!remote_ha_is_device(dev) || cmd_idx < 0 || cmd_idx >= HA_CMDS_MAX) return v;
    pthread_mutex_lock(&s_lock);
    /* a light that went to another colour than the one sent goes on from that one: from its own, a
     * step that it answers with the same colour again would never end */
    bool answer = v >= 0 && is_color(dev, cmd_idx) && remote_ha_field(dev, cmd_idx) == RF_HA_FIELD_HUE &&
                  s_hue_answer[dev] >= 0 &&
                  s_last_sent[dev][cmd_idx] >= 0 && !sent_locked(dev, cmd_idx) &&
                  hue_distance(v, s_hue_answer[dev]) <= HA_COLOR_ROUNDING;
    if (v < 0 || answer) v = s_last_sent[dev][cmd_idx];
    pthread_mutex_unlock(&s_lock);
    return v;
}

static void build_value_frame(rf_frame_t *f, const ha_sent_t *e) {
    uint8_t payload[25] = {0};
    memcpy(payload, g_rf_devices[e->dev].id, strnlen(g_rf_devices[e->dev].id, 4));
    payload[4] = e->cmd;
    payload[5] = e->kind;
    payload[6] = (uint8_t)(e->value & 0xFF);
    payload[7] = (uint8_t)(e->value >> 8);
    memcpy(&payload[8], e->label, strnlen(e->label, 17));
    rf_build_frame(f, g_remote_slot, RF_MSG_HA_VALUE, e->seq, RF_FLAG_ACK_REQ, payload, sizeof(payload));
}

/* A frame and its ACK carry only the low 4 bits of the sequence number: one that no value still
 * waiting has there, the one this value replaces included (its ACK may be on the way) */
static uint8_t next_seq_locked(void) {
    uint8_t seq;
    bool taken;
    do {
        seq = ++g_tx_seq;
        taken = false;
        for (int i = 0; i < SENT_MAX; i++)
            if (s_sent[i].used && s_sent[i].in_flight && ((s_sent[i].seq ^ seq) & 0x0F) == 0) taken = true;
    } while (taken);
    return seq;
}

/* The value did not reach Home Assistant: the command shows what the Hub last told again */
static void not_sent_locked(ha_sent_t *e) {
    s_last_sent[e->dev][e->cmd] = e->prev;
    e->used = false;
}

static void send_later_due(uint64_t now_ms);

/* The value of remote_ha_send_later() now, if one waits */
static void send_pending(void) {
    pthread_mutex_lock(&s_lock);
    s_later.due_ms = 0;
    pthread_mutex_unlock(&s_lock);
    send_later_due(get_monotonic_ms());
}

/* A thermostat's target, mode or fan speed: one may switch the heating on */
static bool is_climate(int dev, int cmd_idx) {
    remote_ha_range_t r;
    int field = remote_ha_field(dev, cmd_idx);
    return remote_ha_range(dev, cmd_idx, &r) || (remote_ha_kind(dev, cmd_idx) == RF_HA_KIND_SELECT &&
                                                 (field == RF_HA_FIELD_MODE || field == RF_HA_FIELD_FAN_MODE));
}

void remote_ha_command_follows(int dev) {
    send_pending();
    pthread_mutex_lock(&s_lock);
    for (int i = 0; i < SENT_MAX; i++) {
        ha_sent_t *e = &s_sent[i];
        if (!e->used || !e->in_flight || (dev < 0 ? !is_climate(e->dev, e->cmd) : e->dev != dev)) continue;
        e->sent_ms += (uint64_t)(SEND_TRIES - e->tries) * ACK_WAIT_MS; /* its ACK has as long as with the tries */
        e->tries = SEND_TRIES;
    }
    pthread_mutex_unlock(&s_lock);
}

static bool later_is(int dev, int cmd_idx) {
    pthread_mutex_lock(&s_lock);
    bool it = s_later.used && s_later.dev == dev && s_later.cmd == cmd_idx;
    pthread_mutex_unlock(&s_lock);
    return it;
}

bool remote_ha_send_value(int dev, int cmd_idx, const char *label, uint8_t kind, unsigned value) {
    if (!remote_ha_is_device(dev) || cmd_idx < 0 || cmd_idx >= HA_CMDS_MAX || g_rf_fd < 0) return false;
    if (kind != RF_HA_KIND_SLIDER && kind != RF_HA_KIND_SELECT) return false;
    if (kind == RF_HA_KIND_SLIDER && value > RF_HA_SLIDER_SCALE) value = RF_HA_SLIDER_SCALE;
    if (kind == RF_HA_KIND_SELECT && remote_ha_field(dev, cmd_idx) == RF_HA_FIELD_MODE)
        remote_ha_command_follows(dev); /* it may be Off */
    else if (!later_is(dev, cmd_idx)) send_pending();
    pthread_mutex_lock(&s_lock);
    uint8_t seq = next_seq_locked(); /* before a value goes: its ACK may still come */
    if (s_later.dev == dev && s_later.cmd == cmd_idx) s_later.used = false;
    for (int i = 0; i < SENT_MAX && is_color(dev, cmd_idx); i++) {
        ha_sent_t *o = &s_sent[i]; /* the last one asked for wins: the other is not sent again */
        if (!other_color(o, dev, cmd_idx)) continue;
        if (o->in_flight && !o->confirmed) not_sent_locked(o);
        o->used = false;
    }
    ha_sent_t *e = sent_locked(dev, cmd_idx);
    /* a value still waiting was never known to be sent: the one before it stays the way back */
    int16_t prev = e && e->in_flight ? e->prev : s_last_sent[dev][cmd_idx];
    for (int i = 0; i < SENT_MAX && !e; i++)
        if (!s_sent[i].used) e = &s_sent[i];
    for (int i = 0; i < SENT_MAX && !e; i++) /* full: one that is only kept on the screen */
        if (!s_sent[i].in_flight) e = &s_sent[i];
    if (!e) {
        pthread_mutex_unlock(&s_lock);
        return false;
    }
    memset(e, 0, sizeof(*e));
    e->used = e->in_flight = true;
    e->dev = (uint8_t)dev;
    e->cmd = (uint8_t)cmd_idx;
    e->kind = kind;
    e->value = (int16_t)value;
    e->prev = prev;
    e->seq = seq;
    e->tries = 1;
    e->sent_ms = get_monotonic_ms();
    if (label) memcpy(e->label, label, strnlen(label, sizeof(e->label) - 1));
    s_last_sent[dev][cmd_idx] = (int16_t)value;
    rf_frame_t f;
    build_value_frame(&f, e);
    pthread_mutex_unlock(&s_lock);
    rf_send_frame(&f);
    printf("[*] RF TX HA_VALUE: dev=%s idx=%d kind=%u value=%u\n", g_rf_devices[dev].id, cmd_idx, kind, value);
    return true;
}

void remote_ha_send_later(int dev, int cmd_idx, const char *label, unsigned value) {
    if (!remote_ha_is_device(dev) || cmd_idx < 0 || cmd_idx >= HA_CMDS_MAX) return;
    if (!later_is(dev, cmd_idx)) send_pending();
    pthread_mutex_lock(&s_lock);
    memset(&s_later, 0, sizeof(s_later));
    s_later.used = true;
    s_later.dev = (uint8_t)dev;
    s_later.cmd = (uint8_t)cmd_idx;
    s_later.value = (int16_t)(value > RF_HA_SLIDER_SCALE ? RF_HA_SLIDER_SCALE : value);
    s_later.due_ms = get_monotonic_ms() + REMOTE_HA_LATER_MS;
    if (label) memcpy(s_later.label, label, strnlen(label, sizeof(s_later.label) - 1));
    pthread_mutex_unlock(&s_lock);
}

/* The value of remote_ha_send_later() once no press followed */
static void send_later_due(uint64_t now_ms) {
    pthread_mutex_lock(&s_lock);
    bool due = s_later.used && now_ms >= s_later.due_ms;
    int dev = s_later.dev, cmd_idx = s_later.cmd, value = s_later.value;
    char label[sizeof(s_later.label)];
    memcpy(label, s_later.label, sizeof(label));
    if (due) s_later.used = false;
    pthread_mutex_unlock(&s_lock);
    if (!due) return;
    if (remote_ha_away()) show_notice(tr(STR_HA_AWAY), 3000);
    else if (!remote_ha_send_value(dev, cmd_idx, label, RF_HA_KIND_SLIDER, (unsigned)value))
        show_notice(tr(STR_HA_NOT_SENT), 3000);
    g_screen_dirty = true;
}

void remote_ha_note_ack(uint8_t seq, uint8_t status) {
    bool refused = false;
    pthread_mutex_lock(&s_lock);
    for (int i = 0; i < SENT_MAX; i++) {
        ha_sent_t *e = &s_sent[i];
        if (!e->used || !e->in_flight || ((e->seq ^ seq) & 0x0F) != 0) continue;
        e->in_flight = false;
        if (status != RF_HA_VALUE_SENT) {
            refused = true;
            not_sent_locked(e);
        } else if (e->confirmed) {
            e->used = false;
        }
        break;
    }
    pthread_mutex_unlock(&s_lock);
    if (!refused) return;
    printf("[-] Hub refused HA_VALUE (status %u)\n", status);
    /* the greying stays with RF_MSG_HA_BRIDGE: the Hub also answers 3 before it knows the bridge */
    show_notice(tr(status == RF_HA_VALUE_NO_BRIDGE ? STR_HA_AWAY : STR_HA_NOT_SENT), 3000);
    g_screen_dirty = true;
}

void remote_ha_tick(uint64_t now_ms) {
    bool gave_up = false;
    send_later_due(now_ms);
    for (int i = 0; i < SENT_MAX; i++) {
        rf_frame_t f;
        bool again = false;
        pthread_mutex_lock(&s_lock);
        ha_sent_t *e = &s_sent[i];
        uint64_t age = now_ms > e->sent_ms ? now_ms - e->sent_ms : 0;
        if (e->used && e->in_flight && age >= ACK_WAIT_MS) {
            if (e->tries < SEND_TRIES) {
                e->tries++;
                e->sent_ms = now_ms;
                build_value_frame(&f, e);
                again = true;
            } else if (e->confirmed) {
                /* a state with the value came (5.3): only the ACKs were lost. Not before the last try,
                 * the state may be a late one of the same value sent earlier. */
                e->used = false;
            } else {
                printf("[-] No ACK for HA_VALUE: dev=%s idx=%u value=%d\n", g_rf_devices[e->dev].id, e->cmd, e->value);
                not_sent_locked(e);
                gave_up = true;
            }
        } else if (e->used && !e->in_flight && age >= HOLD_MS) {
            e->used = false;
            if (is_color(e->dev, e->cmd) && s_devs[e->dev].fields[e->cmd] == RF_HA_FIELD_HUE) s_hue_answer[e->dev] = s_states[e->dev].hue;
            g_screen_dirty = true;
        }
        pthread_mutex_unlock(&s_lock);
        if (again) rf_send_frame(&f);
    }
    if (gave_up) {
        show_notice(tr(STR_HA_NOT_SENT), 3000);
        g_screen_dirty = true;
    }
}

void remote_ha_save(cJSON *d, int dev) {
    if (!remote_ha_is_device(dev)) return;
    cJSON *ha = cJSON_AddObjectToObject(d, "ha");
    if (!ha) return;
    if (s_devs[dev].own_order) cJSON_AddTrueToObject(ha, "own_order");
    cJSON *k = cJSON_AddArrayToObject(ha, "kinds");
    for (int i = 0; i < s_devs[dev].n; i++) cJSON_AddItemToArray(k, cJSON_CreateNumber(s_devs[dev].kinds[i]));
    cJSON *fl = cJSON_AddArrayToObject(ha, "fields");
    for (int i = 0; i < s_devs[dev].n; i++) cJSON_AddItemToArray(fl, cJSON_CreateNumber(s_devs[dev].fields[i]));
    if (s_devs[dev].group[0]) cJSON_AddStringToObject(ha, "group", s_devs[dev].group);
    if (s_devs[dev].area[0]) cJSON_AddStringToObject(ha, "area", s_devs[dev].area);
    cJSON *labels = NULL, *options = NULL;
    for (int i = 0; i < s_label_count; i++) {
        if (s_labels[i].dev != dev || !s_labels[i].text[0]) continue;
        if (!labels) labels = cJSON_AddObjectToObject(ha, "labels");
        char key[8];
        snprintf(key, sizeof(key), "%u", s_labels[i].cmd);
        cJSON_AddStringToObject(labels, key, s_labels[i].text);
    }
    cJSON *ranges = NULL;
    for (int i = 0; i < s_range_count; i++) {
        if (s_ranges[i].dev != dev) continue;
        if (!ranges) ranges = cJSON_AddObjectToObject(ha, "ranges");
        char key[8];
        snprintf(key, sizeof(key), "%u", s_ranges[i].cmd);
        cJSON_AddStringToObject(ranges, key, s_ranges[i].text);
    }
    for (int c = 0; c < s_devs[dev].n; c++) {
        int n = remote_ha_option_count(dev, c);
        if (!n) continue;
        if (!options) options = cJSON_AddObjectToObject(ha, "options");
        char key[12];
        snprintf(key, sizeof(key), "%d", c);
        cJSON *arr = cJSON_AddArrayToObject(options, key);
        for (int o = 0; o < n; o++) {
            const char *t = remote_ha_option(dev, c, o);
            cJSON_AddItemToArray(arr, cJSON_CreateString(t ? t : ""));
        }
    }
}

static void load_text(char *buf, size_t size, const cJSON *j) {
    if (cJSON_IsString(j)) snprintf(buf, size, "%s", j->valuestring);
}

void remote_ha_load(const cJSON *d, int dev) {
    if (dev < 0 || dev >= MAX_RF_DEVICES) return;
    memset(&s_devs[dev], 0, sizeof(s_devs[dev]));
    /* drop what a former device at this index left */
    for (int i = 0; i < s_label_count;)
        if (s_labels[i].dev == dev) s_labels[i] = s_labels[--s_label_count];
        else i++;
    for (int i = 0; i < s_option_count;)
        if (s_options[i].dev == dev) s_options[i] = s_options[--s_option_count];
        else i++;
    for (int i = 0; i < s_range_count;)
        if (s_ranges[i].dev == dev) s_ranges[i] = s_ranges[--s_range_count];
        else i++;
    pthread_mutex_lock(&s_lock);
    forget_state_locked(dev);
    pthread_mutex_unlock(&s_lock);
    const cJSON *ha = cJSON_GetObjectItemCaseSensitive(d, "ha");
    if (!cJSON_IsObject(ha)) return;
    ha_dev_t *hd = &s_devs[dev];
    hd->is_ha = true;
    hd->own_order = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(ha, "own_order"));
    const cJSON *k = NULL;
    cJSON_ArrayForEach(k, cJSON_GetObjectItemCaseSensitive(ha, "kinds")) {
        if (hd->n >= HA_CMDS_MAX) break;
        hd->kinds[hd->n++] = cJSON_IsNumber(k) ? (uint8_t)(k->valueint & 0x0F) : RF_HA_KIND_NOT_SENDABLE;
    }
    int nf = 0;
    cJSON_ArrayForEach(k, cJSON_GetObjectItemCaseSensitive(ha, "fields")) {
        if (nf >= hd->n) break;
        hd->fields[nf++] = cJSON_IsNumber(k) && k->valueint >= 0 && k->valueint <= RF_HA_FIELD_HUE
                               ? (uint8_t)k->valueint : RF_HA_FIELD_NONE;
    }
    load_text(hd->group, sizeof(hd->group), cJSON_GetObjectItemCaseSensitive(ha, "group"));
    load_text(hd->area, sizeof(hd->area), cJSON_GetObjectItemCaseSensitive(ha, "area"));
    const cJSON *l = NULL;
    cJSON_ArrayForEach(l, cJSON_GetObjectItemCaseSensitive(ha, "labels")) {
        int cmd = atoi(l->string ? l->string : "-1");
        if (cmd < 0 || cmd > 255 || !cJSON_IsString(l) || s_label_count >= HA_LABELS_MAX) continue;
        ha_label_t *e = &s_labels[s_label_count++];
        memset(e, 0, sizeof(*e));
        e->dev = (uint8_t)dev;
        e->cmd = (uint8_t)cmd;
        snprintf(e->text, sizeof(e->text), "%s", l->valuestring);
    }
    cJSON_ArrayForEach(l, cJSON_GetObjectItemCaseSensitive(ha, "ranges")) {
        int cmd = atoi(l->string ? l->string : "-1");
        if (cmd < 0 || cmd > 255 || !cJSON_IsString(l) || s_range_count >= RF_HA_TEXT_FRAMES_MAX) continue;
        ha_range_text_t *e = &s_ranges[s_range_count++];
        memset(e, 0, sizeof(*e));
        e->dev = (uint8_t)dev;
        e->cmd = (uint8_t)cmd;
        load_text(e->text, sizeof(e->text), l);
    }
    const cJSON *arr = NULL;
    cJSON_ArrayForEach(arr, cJSON_GetObjectItemCaseSensitive(ha, "options")) {
        int cmd = atoi(arr->string ? arr->string : "-1");
        if (cmd < 0 || cmd > 255) continue;
        int o = 0;
        const cJSON *t = NULL;
        cJSON_ArrayForEach(t, arr) {
            if (o >= REMOTE_HA_OPTIONS_MAX || s_option_count >= HA_OPTIONS_MAX) break;
            ha_option_t *e = &s_options[s_option_count++];
            memset(e, 0, sizeof(*e));
            e->dev = (uint8_t)dev;
            e->cmd = (uint8_t)cmd;
            e->opt = (uint8_t)o++;
            if (cJSON_IsString(t)) snprintf(e->text, sizeof(e->text), "%s", t->valuestring);
        }
    }
}
