/* The remote's side of Home Assistant devices (docs/HARMONY_RF_PROTOCOL.md 5.3), on the real
 * remote_ui sources with rf_send_frame wrapped:
 * - VERSION_REPORT carries RF_CAP_HA_DEVICES in payload[7], beside RF_CAP9_DEVICE_ICONS and
 *   RF_CAP9_HA_LIGHT_COLOR, RF_CAP9_HA_OWN_ORDER and RF_CAP9_HA_CLIMATE in payload[9];
 * - a push with RF_MSG_HA_DEVICE and RF_MSG_HA_TEXT (each ACKed and counted as a chunk): the kinds,
 *   the group, the area, a long label and the options joined from their parts, a part sent twice
 *   changing nothing; CONFIG_END clear empties it all; save and reload keep it;
 * - the device page: a slider row sends RF_MSG_HA_VALUE (ACK requested) with the touched point in
 *   thousandths, a key a quarter more, a volume a twentieth; a select its next option from a key,
 *   the option chosen in its list from a tap; a button still RF_MSG_DEVICE_CMD_INDEX; the drawn texts (long label, "Source: HDMI 2");
 * - RF_MSG_HA_STATE: each command shows the field its page names; a value sent is shown for up to
 *   6 s whatever the Hub tells meanwhile;
 * - a value with no ACK goes again, never an older one, and is shown as not sent at the end;
 * - RF_MSG_HA_BRIDGE 0 greys the device and its commands, and a value is not sent; an ACK with
 *   status 3 says why. */
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include "remote/remote_state.h"
#include "remote/remote_config.h"
#include "remote/remote_rf.h"
#include "remote/remote_rf_sync.h"
#include "remote/remote_ui.h"
#include "remote/remote_ui_scroll.h"
#include "remote/remote_transition.h"
#include "remote/remote_fb.h"
#include "remote/remote_ha.h"
#include "remote/remote_i18n.h"
#include "remote/remote_input.h"
#include "remote/remote_transition.h"

#define MAX_SENT 64
static rf_frame_t s_sent[MAX_SENT];
static int s_sent_count;
int __wrap_rf_send_frame(rf_frame_t *f) {
    if (s_sent_count < MAX_SENT) s_sent[s_sent_count++] = *f;
    return 0;
}

static const rf_frame_t *last_of(uint8_t type) {
    for (int i = s_sent_count - 1; i >= 0; i--)
        if (s_sent[i].msg_type == type) return &s_sent[i];
    return NULL;
}

static int count_of(uint8_t type) {
    int n = 0;
    for (int i = 0; i < s_sent_count; i++) n += s_sent[i].msg_type == type;
    return n;
}

/* what the device page draws, and in which colour */
#define MAX_DRAWN 64
static char s_drawn[MAX_DRAWN][96];
static uint16_t s_drawn_col[MAX_DRAWN];
static const font_aa_t *s_drawn_font[MAX_DRAWN];
static int s_drawn_count;
static int s_watch_dev = -2, s_watch_ha; /* the page other threads must go on seeing while one is drawn */
void __wrap_fb_draw_text_aa(int x, int y, const char *text, uint16_t color, const font_aa_t *font) {
    (void)x; (void)y;
    assert(s_watch_dev == -2 || (g_browse_dev == s_watch_dev && g_browse_ha == s_watch_ha));
    if (text && s_drawn_count < MAX_DRAWN) {
        snprintf(s_drawn[s_drawn_count], sizeof(s_drawn[0]), "%s", text);
        s_drawn_font[s_drawn_count] = font;
        s_drawn_col[s_drawn_count++] = color;
    }
}
bool __wrap_resolve_button_icon(const char *key, const char *label, char *path, size_t size) {
    (void)key; (void)label; (void)path; (void)size;
    return false;
}

static bool s_animate; /* pages may follow a finger */
bool __wrap_fb_can_animate(void) { return s_animate; }

/* the images drawn: taken as drawn, faded or not */
static char s_blit[128];
static bool s_blit_faded;
bool __wrap_blit_png_file(int x, int y, int w, int h, const char *path) {
    (void)x; (void)y; (void)w; (void)h;
    snprintf(s_blit, sizeof(s_blit), "%s", path);
    s_blit_faded = false;
    return true;
}
bool __wrap_blit_png_file_faded(int x, int y, int w, int h, const char *path) {
    __wrap_blit_png_file(x, y, w, h, path);
    s_blit_faded = true;
    return true;
}

static int drawn(const char *text) {
    for (int i = 0; i < s_drawn_count; i++)
        if (strcmp(s_drawn[i], text) == 0) return i;
    return -1;
}

static uint8_t s_seq;
static void hub_frame(uint8_t type, const uint8_t *payload) {
    rf_frame_t f = {0};
    f.msg_type = type;
    f.seq = ++s_seq;
    f.flags = RF_FLAG_ACK_REQ;
    memcpy(f.payload, payload, 25);
    s_sent_count = 0;
    handle_hub_frame_remote(&f);
}

static void hub_text(uint8_t what, uint8_t dev, uint8_t cmd, uint8_t opt, const char *text) {
    size_t n = strlen(text);
    for (size_t off = 0; off < n; off += RF_HA_TEXT_PART) {
        uint8_t p[25] = {0};
        p[0] = what; p[1] = dev; p[2] = cmd; p[3] = opt; p[4] = (uint8_t)off;
        memcpy(&p[5], text + off, n - off < RF_HA_TEXT_PART ? n - off : RF_HA_TEXT_PART);
        hub_frame(RF_MSG_HA_TEXT, p);
        assert(count_of(RF_MSG_ACK) == 1);
    }
}

static void cmd_chunk(uint8_t dev, uint8_t idx, uint8_t total, const char *name) {
    uint8_t p[25] = {0};
    p[0] = dev; p[1] = idx; p[2] = total;
    memcpy(&p[3], name, strnlen(name, 22));
    hub_frame(RF_MSG_DEVICE_CMD_CHUNK, p);
}

#define LONG_LABEL "Scene: evening reading light"
#define AREA "Hol \xc8\x99i sc\xc4\x83ri"

/* RF_MSG_HA_DEVICE payload[16..24]: 3 bits per command */
static void put_fields(uint8_t *p, const uint8_t *fields, int n) {
    for (int i = 0; i < n; i++)
        for (int b = 0; b < 3; b++)
            if (fields[i] >> b & 1) p[16 + (3 * i + b) / 8] |= (uint8_t)(1u << ((3 * i + b) % 8));
}

/* RF_MSG_HA_STATE of device "2": available, power, level, volume, muted, input */
static void hub_state(int avail, int power, unsigned level, unsigned volume, int muted, int input) {
    uint8_t p[25] = {'2'};
    p[4] = (uint8_t)avail;
    p[5] = (uint8_t)power;
    p[6] = (uint8_t)level; p[7] = (uint8_t)(level >> 8);
    p[8] = (uint8_t)volume; p[9] = (uint8_t)(volume >> 8);
    p[10] = (uint8_t)muted;
    p[11] = (uint8_t)input;
    hub_frame(RF_MSG_HA_STATE, p);
    assert(count_of(RF_MSG_ACK) == 1);
}

/* as the Hub answers: it got only the low 4 bits of the sequence number (rf_send_frame()) */
static void hub_ack(const rf_frame_t *f, uint8_t status) {
    rf_frame_t ack = {0};
    ack.msg_type = RF_MSG_ACK;
    ack.payload[0] = f->seq & 0x0F;
    ack.payload[1] = status;
    handle_hub_frame_remote(&ack);
}

static unsigned value_of(const rf_frame_t *f) {
    return f->payload[6] | (f->payload[7] << 8);
}

static uint8_t s_page_flags; /* push(): RF_MSG_HA_DEVICE payload[1] */

static void push(void) {
    uint8_t p[25] = {0};
    p[0] = 0; p[1] = 9; p[2] = 40; /* clear, version 9, 40 chunks */
    hub_frame(RF_MSG_CONFIG_END, p);
    memset(p, 0, sizeof(p));
    p[0] = 0; p[1] = 2; p[2] = 1; memcpy(&p[3], "1", 1); memcpy(&p[7], "TV", 2);
    hub_frame(RF_MSG_DEVICE_LIST_CHUNK, p);
    p[0] = 1; memcpy(&p[3], "2\0\0\0", 4); memcpy(&p[7], "Lamp", 4);
    hub_frame(RF_MSG_DEVICE_LIST_CHUNK, p);
    cmd_chunk(0, 0, 1, "Play");
    cmd_chunk(1, 0, 7, "Toggle");
    cmd_chunk(1, 1, 7, "Brightness");
    cmd_chunk(1, 2, 7, "Source");
    cmd_chunk(1, 3, 7, "Scene: evening reading");
    cmd_chunk(1, 4, 7, "Volume");
    cmd_chunk(1, 5, 7, "Mute");
    cmd_chunk(1, 6, 7, "Gone");
    memset(p, 0, sizeof(p));
    p[0] = 1; p[1] = s_page_flags; p[2] = 7;
    p[3] = (RF_HA_KIND_SLIDER << 4) | RF_HA_KIND_SWITCH;
    p[4] = RF_HA_KIND_SELECT;
    p[5] = RF_HA_KIND_SLIDER;                /* 4 Volume, 5 Mute (a button) */
    p[6] = RF_HA_KIND_NOT_SENDABLE;          /* 6 Gone */
    put_fields(p, (const uint8_t[]){ RF_HA_FIELD_POWER, RF_HA_FIELD_LEVEL, RF_HA_FIELD_INPUT, 0, RF_HA_FIELD_VOLUME,
                                     RF_HA_FIELD_MUTED, 0 }, 7);
    hub_frame(RF_MSG_HA_DEVICE, p);
    assert(count_of(RF_MSG_ACK) == 1);
    hub_text(RF_HA_TEXT_GROUP, 1, 0, 0, "light");
    hub_text(RF_HA_TEXT_AREA, 1, 0, 0, AREA);
    hub_text(RF_HA_TEXT_LABEL, 1, 3, 0, LONG_LABEL);
    hub_text(RF_HA_TEXT_LABEL, 1, 3, 0, LONG_LABEL); /* sent again after a lost ACK */
    hub_text(RF_HA_TEXT_OPTION, 1, 2, 0, "HDMI 1");
    hub_text(RF_HA_TEXT_OPTION, 1, 2, 1, "HDMI 2");
    hub_text(RF_HA_TEXT_OPTION, 1, 2, 2, "Living room speakers, all rooms");
    memset(p, 0, sizeof(p));
    p[0] = 1; p[1] = 9;
    hub_frame(RF_MSG_CONFIG_END, p);
}

static void check_tables(const char *when) {
    printf("[-] %s\n", when);
    assert(!remote_ha_is_device(0) && remote_ha_is_device(1));
    assert(remote_ha_kind(1, 0) == RF_HA_KIND_SWITCH && remote_ha_kind(1, 1) == RF_HA_KIND_SLIDER &&
           remote_ha_kind(1, 2) == RF_HA_KIND_SELECT && remote_ha_kind(1, 3) == RF_HA_KIND_BUTTON);
    assert(remote_ha_kind(1, 6) == RF_HA_KIND_NOT_SENDABLE && !remote_ha_sendable(1, 6) && remote_ha_sendable(1, 3));
    assert(remote_ha_field(1, 0) == RF_HA_FIELD_POWER && remote_ha_field(1, 1) == RF_HA_FIELD_LEVEL &&
           remote_ha_field(1, 2) == RF_HA_FIELD_INPUT && remote_ha_field(1, 3) == RF_HA_FIELD_NONE &&
           remote_ha_field(1, 4) == RF_HA_FIELD_VOLUME && remote_ha_field(1, 5) == RF_HA_FIELD_MUTED);
    assert(remote_ha_kind(0, 0) == RF_HA_KIND_BUTTON);
    assert(strcmp(remote_ha_group(1), "light") == 0 && strcmp(remote_ha_area(1), AREA) == 0);
    assert(strcmp(remote_ha_label(1, 3), LONG_LABEL) == 0 && remote_ha_label(1, 1) == NULL);
    assert(remote_ha_option_count(1, 2) == 3 && strcmp(remote_ha_option(1, 2, 1), "HDMI 2") == 0 &&
           strcmp(remote_ha_option(1, 2, 2), "Living room speakers, all rooms") == 0);
}

static void render_page(void) {
    s_drawn_count = 0;
    g_current_view = VIEW_DEVICE_BROWSER;
    g_browse_dev = 1;
    g_browse_sel = 0;
    render_device_browser_view();
}

/* The first line of the screen on row n of the list shown */
static int row_y(int n) {
    for (int y = UI_CONTENT_Y; y < FB_HEIGHT; y++)
        if (list_item_at(FB_WIDTH / 2, y) == n) return y;
    assert(!"row not on the screen");
    return -1;
}

/* The slider's track (HA_TRACK_X, HA_TRACK_W in remote_ui_devices.c): it starts where the whole knob
 * at 0 % is clear of the 40 px of Back; and what a drag of dx pixels adds to the value */
#define TRACK_X 54
#define TRACK_W (FB_WIDTH - 8 - 12 - TRACK_X)
_Static_assert(HA_TRACK_X == TRACK_X && HA_TRACK_W == TRACK_W, "the slider's track moved");
#define MOVED(dx) ((dx) * 1000u / TRACK_W)

/* A drag along row n's slider: the values sent, -1 when the slider did not take the touch */
static int drag(int n, int from, int to) {
    int y = row_y(n);
    s_sent_count = 0;
    ha_slider_touch_down(from, y);
    bool taken = ha_slider_touch_move(to, y);
    assert(ha_slider_touch_up(to) == taken);
    return taken ? count_of(RF_MSG_HA_VALUE) : -1;
}

/* A whole touch on the page, as the main loop ends it */
static void touch(int x0, int y0, int x1, int y1) {
    g_touch_down_x = x0;
    g_touch_down_y = y0;
    handle_screen_touch_tap(x1, y1);
}

/* icon and flags of one entry of the lamp's page */
static void cmd_flags(uint8_t cmd, uint16_t icon, uint8_t flags) {
    uint8_t p[25] = { 1, cmd, 1, (uint8_t)icon, (uint8_t)(icon >> 8), flags };
    hub_frame(RF_MSG_DEVICE_CMD_ICONS, p);
    g_is_syncing_config = false; /* as at the end of the push it comes in */
}

static int s_group_from; /* push_many(): the first device's group, the others follow round */

/* n Home Assistant devices, each in a group of its own or all in one */
static void push_many(int n, bool one_group) {
    uint8_t p[25] = {0};
    p[1] = 9; p[2] = 40;
    hub_frame(RF_MSG_CONFIG_END, p);
    for (int i = 0; i < n; i++) {
        char name[17], group[8];
        snprintf(name, sizeof(name), "Dev %d", i);
        snprintf(group, sizeof(group), "g%d", one_group ? 0 : (i + s_group_from) % n);
        memset(p, 0, sizeof(p));
        p[0] = (uint8_t)i; p[1] = (uint8_t)n; p[2] = 1;
        snprintf((char *)&p[3], 4, "%d", 20 + i);
        memcpy(&p[7], name, strlen(name));
        hub_frame(RF_MSG_DEVICE_LIST_CHUNK, p);
        memset(p, 0, sizeof(p));
        p[0] = (uint8_t)i;
        hub_frame(RF_MSG_HA_DEVICE, p);
        hub_text(RF_HA_TEXT_GROUP, (uint8_t)i, 0, 0, group);
    }
    memset(p, 0, sizeof(p));
    p[0] = 1; p[1] = 9;
    hub_frame(RF_MSG_CONFIG_END, p);
}

/* The rows of a page longer than the screen: its top, then its end */
static void render_whole_page(void) {
    render_page();
    list_scroll_to(100000);
    render_device_browser_view();
    list_scroll_to(0);
}

/* RF_MSG_HA_STATE of device "2", a light that is on at 60 %: its white, its colour and its range */
static void hub_light(unsigned white, unsigned hue, unsigned warmest, unsigned coldest) {
    uint8_t p[25] = {'2', 0, 0, 0, 1, 1, 600 & 0xFF, 600 >> 8, 0xFF, 0xFF, 2, 0xFF};
    const unsigned v[] = { white, hue, warmest, coldest };
    for (int i = 0; i < 4; i++) {
        p[12 + 2 * i] = (uint8_t)v[i];
        p[13 + 2 * i] = (uint8_t)(v[i] >> 8);
    }
    hub_frame(RF_MSG_HA_STATE, p);
    assert(count_of(RF_MSG_ACK) == 1);
}

/* The middle of row n's band as drawn, at v thousandths: halfway down its card, which may go on below
 * the screen. The page's first two cards are sliders too, so they give the height. */
static uint16_t band_at(int n, int v) {
    int y = row_y(n) + (row_y(2) - row_y(0)) / 2;
    assert(y < FB_HEIGHT);
    return g_backbuffer[y * FB_WIDTH + TRACK_X + TRACK_W * v / 1000];
}
static int red(uint16_t c) { return c >> 11; }
static int green(uint16_t c) { return (c >> 5 & 63) / 2; }
static int blue(uint16_t c) { return c & 31; }

static unsigned key_sends(int n) {
    s_sent_count = 0;
    device_browser_activate(n);
    assert(count_of(RF_MSG_HA_VALUE) == 1);
    return value_of(last_of(RF_MSG_HA_VALUE));
}

/* A light's white and colour: sliders with the state fields 6 and 7 */
static void test_light_color(void) {
    uint8_t p[25] = {0, 9, 40};
    hub_frame(RF_MSG_CONFIG_END, p);
    memset(p, 0, sizeof(p));
    p[1] = 2; p[2] = 1; p[3] = '1'; memcpy(&p[7], "TV", 2);
    hub_frame(RF_MSG_DEVICE_LIST_CHUNK, p);
    p[0] = 1; p[3] = '2'; memcpy(&p[7], "Lamp", 4);
    hub_frame(RF_MSG_DEVICE_LIST_CHUNK, p);
    cmd_chunk(1, 0, 4, "Toggle");
    cmd_chunk(1, 1, 4, "Brightness");
    cmd_chunk(1, 2, 4, "ColorTemperature");
    cmd_chunk(1, 3, 4, "Hue");
    memset(p, 0, sizeof(p));
    p[0] = 1; p[2] = 4;
    p[3] = (RF_HA_KIND_SLIDER << 4) | RF_HA_KIND_SWITCH;
    p[4] = (RF_HA_KIND_SLIDER << 4) | RF_HA_KIND_SLIDER;
    put_fields(p, (const uint8_t[]){ RF_HA_FIELD_POWER, RF_HA_FIELD_LEVEL, RF_HA_FIELD_COLOR_TEMP, RF_HA_FIELD_HUE }, 4);
    hub_frame(RF_MSG_HA_DEVICE, p);
    hub_text(RF_HA_TEXT_LABEL, 1, 2, 0, "White");
    hub_text(RF_HA_TEXT_LABEL, 1, 3, 0, "Color");
    memset(p, 0, sizeof(p));
    p[0] = 1; p[1] = 9;
    hub_frame(RF_MSG_CONFIG_END, p);
    const int WHITE = 2, COLOR = 4; /* the rows, after Brightness: two each */
    const unsigned NONE = RF_HA_LEVEL_NONE;
    assert(remote_ha_field(1, 2) == RF_HA_FIELD_COLOR_TEMP && remote_ha_field(1, 3) == RF_HA_FIELD_HUE);

    /* on a white: its kelvin left of the band, no knob on the colours, no title over either */
    hub_frame(RF_MSG_HA_BRIDGE, (uint8_t[25]){1});
    hub_light(154, NONE, 2000, 6535);
    render_page();
    assert(remote_ha_value(1, 2) == 154 && remote_ha_value(1, 3) == -1 && remote_ha_kelvin(1, 154) == 2700);
    assert(drawn("60%") >= 0 && (drawn("2700") >= 0 || drawn("2700 K") >= 0) && drawn("RGB") >= 0);
    assert(drawn("White") < 0 && drawn("Color") < 0 && drawn("15%") < 0);
    /* the band goes from warm to cold and once round the colours; the knob has the colour chosen */
    assert(red(band_at(WHITE, 20)) > blue(band_at(WHITE, 20)) + 15 && blue(band_at(WHITE, 980)) > red(band_at(WHITE, 980)) + 8);
    assert(band_at(WHITE, 154) != 0xFFFF && red(band_at(WHITE, 154)) == 31 && green(band_at(WHITE, 154)) < 26);
    for (int v = 15; v < 1000; v += 970) /* red at both ends */
        assert(red(band_at(COLOR, v)) == 31 && green(band_at(COLOR, v)) < 5 && blue(band_at(COLOR, v)) < 5);
    assert(green(band_at(COLOR, 333)) > 28 && red(band_at(COLOR, 333)) < 3 && blue(band_at(COLOR, 667)) > 28 &&
           green(band_at(COLOR, 667)) < 3);
    assert(remote_ha_kelvin(1, 0) == 2000 && remote_ha_kelvin(1, 1000) == 6535 && /* not past the range */
            remote_ha_kelvin(1, -1) == -1 &&
           remote_ha_kelvin(0, 500) == -1);

    /* on a colour: the band of the whites has its name instead */
    hub_light(NONE, 667, 2000, 6535);
    render_page();
    assert(remote_ha_value(1, 2) == -1 && remote_ha_value(1, 3) == 667);
    assert(drawn("White") >= 0 && drawn("RGB") >= 0 && drawn("67%") < 0 && drawn("2700") < 0);
    assert(blue(band_at(COLOR, 667)) > 28 && red(band_at(COLOR, 667)) < 3);
    /* no range: the white is shown without a number */
    hub_light(154, NONE, 0, 0);
    render_page();
    assert(remote_ha_kelvin(1, 154) == -1 && drawn("White") >= 0 && drawn("15%") < 0);
    hub_light(154, NONE, 6535, 2000);
    assert(remote_ha_kelvin(1, 154) == -1);
    puts("PASS: a light's white and colour: the band, the kelvin or the name beside it");

    /* a drag on the band without a knob takes the point under the finger; the other one is not
     * shown any more, before the state says so, and is not sent again */
    hub_light(154, NONE, 2000, 6535);
    render_page();
    assert(drag(WHITE, 100, 140) == 1 && value_of(last_of(RF_MSG_HA_VALUE)) == 154 + MOVED(40));
    render_page();
    assert(drag(COLOR, 100, TRACK_X + TRACK_W / 2) == 1);
    rf_frame_t f = *last_of(RF_MSG_HA_VALUE);
    assert(value_of(&f) == 500 && f.payload[4] == 3);
    assert(remote_ha_value(1, 2) == -1 && remote_ha_value(1, 3) == 500);
    s_sent_count = 0;
    uint64_t t0 = get_monotonic_ms();
    remote_ha_tick(t0 + 1000);
    assert(count_of(RF_MSG_HA_VALUE) == 1 && last_of(RF_MSG_HA_VALUE)->payload[4] == 3); /* only the colour again */
    hub_ack(last_of(RF_MSG_HA_VALUE), RF_HA_VALUE_SENT);
    hub_light(154, NONE, 2000, 6535); /* left before the light changed: the colour stays */
    assert(remote_ha_value(1, 2) == -1 && remote_ha_value(1, 3) == 500);
    hub_light(NONE, 485, 2000, 6535); /* a little off: it came back */
    assert(remote_ha_value(1, 2) == -1 && remote_ha_value(1, 3) == 485);
    hub_light(300, NONE, 2000, 6535); /* and the states count again */
    assert(remote_ha_value(1, 2) == 300 && remote_ha_value(1, 3) == -1);
    /* also when the white came back but its ACK was lost: it is not sent again after the colour */
    render_page();
    assert(drag(WHITE, 100, 140) == 1);
    f = *last_of(RF_MSG_HA_VALUE);
    hub_light(value_of(&f), NONE, 2000, 6535);
    /* and the colour has another sequence number, in the 4 bits an ACK carries: one for the white may still come */
    g_tx_seq = (uint8_t)(f.seq + 15);
    assert(drag(COLOR, 100, TRACK_X + TRACK_W / 2) == 1 && ((last_of(RF_MSG_HA_VALUE)->seq ^ f.seq) & 0x0F) != 0);
    s_sent_count = 0;
    remote_ha_tick(get_monotonic_ms() + 1000);
    assert(count_of(RF_MSG_HA_VALUE) == 1 && last_of(RF_MSG_HA_VALUE)->payload[4] == 3);
    hub_ack(last_of(RF_MSG_HA_VALUE), RF_HA_VALUE_SENT);
    hub_light(NONE, 500, 2000, 6535);
    /* a white that came back stays the last one; one that was not known to arrive does not */
    int white = (int)value_of(&f);
    assert(remote_ha_value(1, 2) == -1 && remote_ha_key_base(1, 2) == white);
    render_page();
    assert(drag(WHITE, 100, TRACK_X + TRACK_W * 3 / 4) == 1);
    assert(value_of(last_of(RF_MSG_HA_VALUE)) > 700 && remote_ha_key_base(1, 2) == (int)value_of(last_of(RF_MSG_HA_VALUE)));
    assert(drag(COLOR, 100, TRACK_X + TRACK_W / 2) == 1 && remote_ha_key_base(1, 2) == white);
    hub_ack(last_of(RF_MSG_HA_VALUE), RF_HA_VALUE_SENT);
    /* red is at both ends of the band: the knob stays at the one it was dragged to */
    render_page();
    assert(drag(COLOR, 100, TRACK_X + TRACK_W + 5) == 1 && value_of(last_of(RF_MSG_HA_VALUE)) == 1000);
    hub_ack(last_of(RF_MSG_HA_VALUE), RF_HA_VALUE_SENT);
    hub_light(NONE, 0, 2000, 6535);
    assert(remote_ha_value(1, 3) == 1000);
    hub_light(NONE, 30, 2000, 6535); /* another colour is where it is */
    assert(remote_ha_value(1, 3) == 30);
    /* zeros for both, from a Hub that does not know them: neither */
    hub_light(0, 0, 0, 0);
    assert(remote_ha_value(1, 2) == -1 && remote_ha_value(1, 3) == -1);
    hub_light(300, NONE, 2000, 6535);
    /* one refused: the state's again */
    render_page();
    assert(drag(COLOR, 160, TRACK_X + TRACK_W / 4) == 1 && remote_ha_value(1, 2) == -1);
    hub_ack(last_of(RF_MSG_HA_VALUE), RF_HA_VALUE_OUT_OF_RANGE);
    assert(remote_ha_value(1, 2) == 300 && remote_ha_value(1, 3) == -1);
    /* the brightness is neither: it stays, and leaves the white alone */
    render_page();
    assert(drag(0, 100, 140) == 1 && remote_ha_value(1, 2) == 300);
    hub_ack(last_of(RF_MSG_HA_VALUE), RF_HA_VALUE_SENT);
    /* a brightness without an ACK is sent again also after the white or a key, not after a command of the
     * light: one after its Off would switch it on */
    for (int what = 0; what < 3; what++) {
        render_page();
        assert(drag(0, 140, 100) == 1);
        rf_frame_t level = *last_of(RF_MSG_HA_VALUE);
        if (what == 0) assert(drag(WHITE, 100, 140) == 1);
        else if (what == 1) rf_send_button_event(0x0FF0, 1);
        else remote_ha_command_follows(1);
        if (what == 0) hub_ack(last_of(RF_MSG_HA_VALUE), RF_HA_VALUE_SENT);
        s_sent_count = 0;
        remote_ha_tick(get_monotonic_ms() + 400);
        assert(count_of(RF_MSG_HA_VALUE) == (what < 2) && remote_ha_value(1, 1) == (int)value_of(&level));
        hub_ack(&level, RF_HA_VALUE_SENT);
        remote_ha_tick(get_monotonic_ms() + 1500);
        assert(count_of(RF_MSG_HA_VALUE) == (what < 2) && remote_ha_value(1, 1) == (int)value_of(&level));
    }
    remote_ha_tick(get_monotonic_ms() + 7000);
    puts("PASS: white and colour: the last one sent wins");

    /* keys: a quarter more for the white, twelve colours round the circle; from the first with none known */
    hub_frame(RF_MSG_HA_BRIDGE, (uint8_t[25]){1});
    remote_ha_load(NULL, 1); /* nothing sent before */
    memset(p, 0, sizeof(p));
    p[0] = 1; p[2] = 4;
    p[3] = (RF_HA_KIND_SLIDER << 4) | RF_HA_KIND_SWITCH;
    p[4] = (RF_HA_KIND_SLIDER << 4) | RF_HA_KIND_SLIDER;
    put_fields(p, (const uint8_t[]){ RF_HA_FIELD_POWER, RF_HA_FIELD_LEVEL, RF_HA_FIELD_COLOR_TEMP, RF_HA_FIELD_HUE }, 4);
    hub_frame(RF_MSG_HA_DEVICE, p);
    hub_light(NONE, NONE, 2000, 6535);
    render_page();
    assert(key_sends(WHITE) == 0 && key_sends(WHITE) == 250 && key_sends(WHITE) == 500);
    hub_ack(last_of(RF_MSG_HA_VALUE), RF_HA_VALUE_SENT);
    hub_light(500, NONE, 2000, 6535);
    assert(key_sends(WHITE) == 750);
    hub_ack(last_of(RF_MSG_HA_VALUE), RF_HA_VALUE_SENT);
    hub_light(740, NONE, 2000, 6535);
    assert(key_sends(WHITE) == 990);
    hub_ack(last_of(RF_MSG_HA_VALUE), RF_HA_VALUE_SENT);
    hub_light(983, NONE, 2000, 6535); /* the coldest, a little off: round to the warmest */
    assert(key_sends(WHITE) == 0);
    assert(key_sends(COLOR) == 0);
    hub_ack(last_of(RF_MSG_HA_VALUE), RF_HA_VALUE_SENT);
    for (int i = 1; i <= 12; i++) {
        unsigned v = key_sends(COLOR);
        assert(v == (unsigned)(i % 12 * 1000 + 6) / 12);
        hub_ack(last_of(RF_MSG_HA_VALUE), RF_HA_VALUE_SENT);
        hub_light(NONE, i == 12 ? 990 : v - 15, 2000, 6535); /* it comes back a little off, also over the red */
        assert(remote_ha_value(1, 3) == (int)(i == 12 ? 0 : v - 15)); /* the red at the end it was sent to */
    }
    /* a light that cannot show every colour (the answers of an older Hue bulb, by Home Assistant's
     * own arithmetic) goes round too, one slow press at a time */
    static const unsigned ANSWER[12] = { 46, 74, 168, 184, 184, 190, 663, 697, 721, 750, 833, 947 };
    assert(key_sends(COLOR) == 83);
    for (int i = 1; i <= 26; i++) {
        hub_ack(last_of(RF_MSG_HA_VALUE), RF_HA_VALUE_SENT);
        hub_light(NONE, ANSWER[i % 12], 2000, 6535);
        remote_ha_tick(get_monotonic_ms() + 7000); /* nothing is held any more: the light's own colour is shown */
        assert(remote_ha_value(1, 3) == (int)ANSWER[i % 12]);
        assert(key_sends(COLOR) == (unsigned)((i + 1) % 12 * 1000 + 6) / 12);
    }
    hub_ack(last_of(RF_MSG_HA_VALUE), RF_HA_VALUE_SENT); /* 250, which it answers with 184 */
    hub_light(NONE, 184, 2000, 6535);
    remote_ha_tick(get_monotonic_ms() + 7000);
    hub_light(NONE, 667, 2000, 6535); /* another colour, from elsewhere: on from that one */
    assert(key_sends(COLOR) == 750);
    hub_ack(last_of(RF_MSG_HA_VALUE), RF_HA_VALUE_SENT);
    hub_light(NONE, 750, 2000, 6535);
    puts("PASS: white and colour: the steps of a key");

    /* away: the bands are grey and take nothing */
    hub_light(154, NONE, 2000, 6535);
    hub_frame(RF_MSG_HA_BRIDGE, (uint8_t[25]){0});
    render_page();
    uint16_t grey = band_at(COLOR, 333);
    assert(abs(red(grey) - green(grey)) < 4 && abs(red(grey) - blue(grey)) < 4 && drag(COLOR, 100, 140) == -1);
    hub_frame(RF_MSG_HA_BRIDGE, (uint8_t[25]){1});
    /* Confirm asks over the band, which shows the value asked for */
    hub_light(154, NONE, 2000, 6535);
    cmd_flags(2, 0, RF_BTN_FLAG_CONFIRM);
    render_page();
    assert(drag(WHITE, 100, 140) == 0);
    render_page();
    int asked = remote_ha_kelvin(1, 154 + (int)MOVED(40));
    char k[8], ks[12];
    snprintf(k, sizeof(k), "%d", asked);
    snprintf(ks, sizeof(ks), "%d K", asked);
    assert(drawn(tr(STR_CONFIRM_QUESTION)) >= 0 && (drawn(k) >= 0 || drawn(ks) >= 0));
    cmd_flags(2, 0, 0);
    /* the fields are kept with the config; what the light shows is not */
    save_rf_config();
    remote_ha_clear();
    load_rf_config();
    assert(remote_ha_field(1, 2) == RF_HA_FIELD_COLOR_TEMP && remote_ha_field(1, 3) == RF_HA_FIELD_HUE &&
           remote_ha_value(1, 2) == -1 && remote_ha_value(1, 3) == -1 && remote_ha_kelvin(1, 500) == -1);
    puts("PASS: white and colour: away, Confirm, kept over a restart");
}

/* A page with an order chosen on the Hub: Toggle, Brightness, Source, the scene, Volume, Mute, Gone */
static void test_own_order(void) {
    static const int ROWS[] = { 0, 1, -1, 2, 3, 4, -1, 5, 6 }; /* the command of each row, -1 a slider's lower half */
    s_page_flags = RF_HA_DEV_OWN_ORDER;
    push();
    for (int reload = 0; reload < 2; reload++) {
        render_page();
        assert(remote_ha_own_order(1) && !remote_ha_own_order(0) && browser_item_count() == 9 && !browser_cmd(9));
        for (int i = 0; i < 9; i++) {
            const rf_dev_cmd_t *c = browser_cmd(i);
            assert((c ? c->cmd_idx : -1) == ROWS[i] && browser_row_span(i) == (i == 1 || i == 5 ? 2 : 1));
        }
        assert(browser_list_y() == SETTINGS_LIST_Y); /* the room under Back is for a slider in the first row */
        save_rf_config();
        remote_ha_clear();
        load_rf_config();
    }
    puts("PASS: an order chosen on the Hub is kept, with the sliders in their places, also over a restart");

    static const int STEPS[] = { 1, 3, 4, 5, 7, 8, 0 };
    render_page();
    for (int i = 0; i < 7; i++) {
        device_browser_move(1);
        assert(g_browse_sel == STEPS[i]);
    }
    for (int i = 5; i >= 0; i--) {
        device_browser_move(-1);
        assert(g_browse_sel == STEPS[i]);
    }
    /* each row sends its own command: a slider from both halves of its card, a switch above it, a
     * select below it, whose Back ends on its row */
    g_rf_fd = 42;
    g_ha_bridge = 1;
    for (int row = 1; row <= 2; row++) {
        render_page();
        assert(drag(row, 100, 140) == 1 && last_of(RF_MSG_HA_VALUE)->payload[4] == 1);
        hub_ack(last_of(RF_MSG_HA_VALUE), RF_HA_VALUE_SENT);
    }
    render_page();
    assert(drag(0, 100, 140) == -1);
    s_sent_count = 0;
    device_browser_activate_at(0, 100);
    assert(count_of(RF_MSG_DEVICE_CMD_INDEX) == 1 && last_of(RF_MSG_DEVICE_CMD_INDEX)->payload[4] == 0);
    device_browser_activate_at(3, 100);
    assert(browser_options_cmd() == 2);
    device_browser_back();
    assert(browser_options_cmd() == -1 && g_browse_sel == 3);
    puts("PASS: an order chosen on the Hub: the keys, a drag, a tap and a list's Back go by its rows");

    s_page_flags = 0;
    push(); /* the list was removed: the sliders come first again */
    render_page();
    assert(!remote_ha_own_order(1) && browser_cmd(0)->cmd_idx == 1 && browser_cmd(4)->cmd_idx == 0 &&
           browser_list_y() > SETTINGS_LIST_Y);
    puts("PASS: without an order of its own the page shows its sliders first");

    /* a push that reorders the page shown: the selection stays on its command, not on its row */
    device_browser_move(4 - g_browse_sel); /* Toggle */
    cmd_flags(0, 0, RF_BTN_FLAG_CONFIRM);
    render_device_browser_view();
    s_sent_count = 0;
    device_browser_activate(g_browse_sel);
    assert(browser_cmd(g_browse_sel)->cmd_idx == 0 && s_sent_count == 0 && g_confirm_pending_btn_ctype == 0xFE);
    s_page_flags = RF_HA_DEV_OWN_ORDER;
    push(); /* row 4 is the scene now */
    g_rf_fd = 42;
    render_device_browser_view();
    assert(g_browse_sel == 0 && browser_cmd(0)->cmd_idx == 0 && g_confirm_pending_btn_ctype == 0);
    device_browser_move(1); /* Brightness, on row 1: the lower half of its card with the sliders first */
    render_device_browser_view();
    s_page_flags = 0;
    push();
    render_device_browser_view();
    assert(g_browse_sel == 0 && browser_cmd(0)->cmd_idx == 1);
    /* its command is gone: the first row */
    device_browser_move(4);
    render_device_browser_view();
    for (int i = 0; i < g_rf_dev_cmd_count; i++)
        if (&g_rf_dev_cmds[i] == browser_cmd(g_browse_sel)) snprintf(g_rf_dev_cmds[i].name, sizeof(g_rf_dev_cmds[i].name), "Other");
    render_device_browser_view();
    assert(g_browse_sel == 0);
    /* a page opened after the push starts on its first row, whatever was there before */
    g_current_view = VIEW_ACTIVITIES;
    device_browser_settle();
    s_page_flags = RF_HA_DEV_OWN_ORDER;
    push();
    render_page();
    assert(g_browse_sel == 0 && browser_cmd(0)->cmd_idx == 0);
    s_page_flags = 0;
    push();
    puts("PASS: a push that reorders the page keeps the selection on its command and ends a question");
}

/* RF_MSG_HA_STATE of device "2", a thermostat; target in thousandths of its range, room in tenths */
static void hub_climate(int power, unsigned target, int mode, int fan, int room) {
    uint8_t p[25] = {'2', 0, 0, 0, 1, (uint8_t)power, (uint8_t)target, (uint8_t)(target >> 8), 0xFF, 0xFF, 2, 0xFF,
                     0xFF, 0xFF, 0xFF, 0xFF};
    p[20] = (uint8_t)mode;
    p[21] = (uint8_t)fan;
    p[22] = (uint8_t)room;
    p[23] = (uint8_t)((unsigned)room >> 8);
    hub_frame(RF_MSG_HA_STATE, p);
    assert(count_of(RF_MSG_ACK) == 1);
}

/* The range's steps, from one end to the other and back: each press shows the next one */
static void walk_range(double low, double high, double step, int decimals, const char *unit) {
    remote_ha_range_t r = { .low = low, .high = high, .step = step };
    snprintf(r.unit, sizeof(r.unit), "%s", unit);
    char got[48], want[48];
    int n = (int)((high - low) / step + 0.001), v = 0;
    for (int way = 1; way >= -1; way -= 2) {
        for (int i = way > 0 ? 0 : n; way > 0 ? i <= n : i >= 0; i += way) {
            snprintf(want, sizeof(want), "%.*f %s", decimals, low + i * step, unit);
            remote_ha_range_text(&r, v, got, sizeof(got));
            if (strcmp(got, want) != 0) printf("    %g to %g by %g: step %d is \"%s\", not \"%s\"\n", low, high, step, i, got, want);
            assert(strcmp(got, want) == 0);
            int next = remote_ha_range_step(&r, v, way);
            assert((next == v) == (i == (way > 0 ? n : 0)) && next >= 0 && next <= 1000);
            v = next;
        }
    }
}

/* A tap on row n's card, at x */
static void tap(int n, int x) {
    int y = row_y(n) + 60;
    s_sent_count = 0;
    touch(x, y, x, y);
    render_page();
}

/* The values sent, without those that went again for want of an ACK: a tick ahead of the clock does both */
static int values_sent(void) {
    int n = 0, seq = -1;
    for (int i = 0; i < s_sent_count; i++) {
        if (s_sent[i].msg_type != RF_MSG_HA_VALUE || s_sent[i].seq == seq) continue;
        seq = s_sent[i].seq;
        n++;
    }
    return n;
}

/* A thermostat: a target with a range, and the state fields 6 and 7 of its two selects */
static void test_climate(void) {
    walk_range(15, 32, 0.5, 1, "°C");
    walk_range(17, 30, 1, 0, "°C");
    walk_range(5, 40, 0.5, 1, "°C");
    walk_range(-23, -15, 1, 0, "°C");
    walk_range(45, 95, 1, 0, "°F");
    walk_range(7, 35, 0.1, 1, "°C");
    walk_range(7.5, 35.2, 0.5, 1, "°C"); /* ends between two steps: 35.0 is the last */
    walk_range(3, 60, 0.25, 2, "°C");
    /* so wide that its last step has the end's thousandths: "-" still goes down from there */
    const remote_ha_range_t wide = { .low = -30, .high = 260.1, .step = 1 };
    assert(remote_ha_range_step(&wide, 1000, 1) == 1000 && remote_ha_range_step(&wide, 1000, -1) == 996);
    /* just below zero, between two steps: no "-0.0" */
    const remote_ha_range_t cold = { .low = -20, .high = 10, .step = 0.5, .unit = "°C" };
    const remote_ha_range_t fine = { .low = -2, .high = 1, .step = 0.25, .unit = "°C" };
    char text[32];
    remote_ha_range_text(&cold, 666, text, sizeof(text));
    assert(strcmp(text, "0.0 °C") == 0);
    remote_ha_range_text(&cold, 660, text, sizeof(text));
    assert(strcmp(text, "-0.2 °C") == 0);
    remote_ha_range_text(&fine, 666, text, sizeof(text));
    assert(strcmp(text, "0.00 °C") == 0);
    puts("PASS: a range: each press is one step, from end to end");

    uint8_t p[25] = {0, 9, 40};
    hub_frame(RF_MSG_CONFIG_END, p);
    memset(p, 0, sizeof(p));
    p[1] = 2; p[2] = 1; p[3] = '1'; memcpy(&p[7], "TV", 2);
    hub_frame(RF_MSG_DEVICE_LIST_CHUNK, p);
    p[0] = 1; p[3] = '2'; memcpy(&p[7], "Heating", 7);
    hub_frame(RF_MSG_DEVICE_LIST_CHUNK, p);
    static const char *const names[] = { "Temperature", "Mode", "Fan", "Toggle", "Floor" };
    for (int i = 0; i < 5; i++) cmd_chunk(1, (uint8_t)i, 5, names[i]);
    memset(p, 0, sizeof(p));
    p[0] = 1; p[2] = 5;
    p[3] = (RF_HA_KIND_SELECT << 4) | RF_HA_KIND_SLIDER;
    p[4] = (RF_HA_KIND_SWITCH << 4) | RF_HA_KIND_SELECT;
    p[5] = RF_HA_KIND_SLIDER;
    put_fields(p, (const uint8_t[]){ RF_HA_FIELD_LEVEL, RF_HA_FIELD_MODE, RF_HA_FIELD_FAN_MODE, RF_HA_FIELD_POWER, RF_HA_FIELD_LEVEL }, 5);
    hub_frame(RF_MSG_HA_DEVICE, p);
    hub_text(RF_HA_TEXT_GROUP, 1, 0, 0, "climate");
    hub_text(RF_HA_TEXT_RANGE, 1, 0, 0, "15 32 0.5 °C");
    hub_text(RF_HA_TEXT_RANGE, 1, 0, 0, "15 32 0.5 °C"); /* sent again after a lost ACK */
    hub_text(RF_HA_TEXT_RANGE, 1, 4, 0, "-999.25 9999 100 a long unit"); /* two frames */
    static const char *const modes[] = { "Off", "Heat", "Auto" };
    for (int i = 0; i < 3; i++) hub_text(RF_HA_TEXT_OPTION, 1, 1, (uint8_t)i, modes[i]);
    hub_text(RF_HA_TEXT_OPTION, 1, 2, 0, "Low");
    hub_text(RF_HA_TEXT_OPTION, 1, 2, 1, "High");
    memset(p, 0, sizeof(p));
    p[0] = 1; p[1] = 9;
    hub_frame(RF_MSG_CONFIG_END, p);
    g_is_syncing_config = false;
    hub_frame(RF_MSG_HA_BRIDGE, (uint8_t[25]){1});
    const int TARGET = 0, MODE = 4, TOGGLE = 6; /* the rows: the two sliders first, two each */
    const int MINUS = 40, MIDDLE = FB_WIDTH / 2, PLUS = FB_WIDTH - 40;

    remote_ha_range_t r;
    assert(remote_ha_range(1, 0, &r) && r.low == 15 && r.high == 32 && r.step == 0.5 && strcmp(r.unit, "°C") == 0);
    assert(remote_ha_range(1, 4, &r) && r.low == -999.25 && r.high == 9999 && r.step == 100 && strcmp(r.unit, "a long unit") == 0);
    assert(!remote_ha_range(1, 1, &r) && !remote_ha_range(1, 3, &r) && !remote_ha_range(0, 0, &r));

    /* nothing known: no number, and the buttons send nothing */
    render_page();
    assert(drawn("--") >= 0 && drawn("Room") < 0);
    tap(TARGET, PLUS);
    remote_ha_tick(get_monotonic_ms() + 5000);
    assert(values_sent() == 0 && remote_ha_value(1, 0) == -1);

    /* the target, the room, the mode and the fan speed; off keeps the target */
    hub_climate(1, 441, 1, 0, 213);
    render_page();
    assert(drawn("22.5 °C") >= 0 && drawn("Room") >= 0 && drawn("21.3°") >= 0 && drawn("Mode: Heat") >= 0 && drawn("Fan: Low") >= 0);
    hub_climate(0, 441, 0, 0xFF, -5);
    render_page();
    assert(drawn("22.5 °C") >= 0 && drawn("-0.5°") >= 0 && drawn("Mode: Off") >= 0 && drawn("Fan") >= 0);
    hub_climate(1, 441, 1, 0, RF_HA_TEMP_NONE);
    render_page();
    assert(drawn("22.5 °C") >= 0 && drawn("Room") < 0);
    puts("PASS: a thermostat: its target, its room, its mode and fan speed");

    /* a press shows the next step at once; the last one of a run is sent, once, a second later */
    hub_climate(1, 441, 1, 0, 213);
    render_page();
    uint64_t t0 = get_monotonic_ms();
    tap(TARGET, PLUS);
    assert(values_sent() == 0 && drawn("23.0 °C") >= 0);
    tap(TARGET, PLUS);
    tap(TARGET, PLUS);
    tap(TARGET, MINUS);
    assert(values_sent() == 0 && drawn("23.5 °C") >= 0);
    hub_climate(1, 441, 1, 0, 213); /* a state meanwhile does not take it back */
    render_page();
    assert(drawn("23.5 °C") >= 0);
    s_sent_count = 0;
    remote_ha_tick(t0 + 900);
    assert(values_sent() == 0);
    remote_ha_tick(get_monotonic_ms() + REMOTE_HA_LATER_MS);
    assert(values_sent() == 1);
    rf_frame_t f = *last_of(RF_MSG_HA_VALUE);
    assert(value_of(&f) == 500 && f.payload[4] == 0 && f.payload[5] == RF_HA_KIND_SLIDER && memcmp(&f.payload[8], "Temperature", 12) == 0);
    hub_ack(&f, RF_HA_VALUE_SENT);
    remote_ha_tick(get_monotonic_ms() + 2000);
    assert(values_sent() == 1); /* once */
    hub_climate(1, 471, 1, 0, 213); /* 23.0, a step before: not the one sent */
    assert(remote_ha_value(1, 0) == 500);
    hub_climate(1, 500, 1, 0, 213);
    hub_climate(1, 529, 1, 0, 213); /* it came back: the states count again */
    assert(remote_ha_value(1, 0) == 529);
    puts("PASS: a thermostat's buttons: one value, a second after the last press");

    /* between the buttons nothing happens, and no drag: a swipe there is the page's */
    render_page();
    tap(TARGET, MIDDLE);
    assert(drawn("24.0 °C") >= 0 && drag(TARGET, 100, 160) == -1);
    remote_ha_tick(get_monotonic_ms() + 5000);
    assert(values_sent() == 0);
    /* a key goes a step up */
    s_sent_count = 0;
    device_browser_activate(TARGET);
    render_page();
    assert(values_sent() == 0 && drawn("24.5 °C") >= 0);
    /* another target pressed meanwhile: the first one goes at once */
    remote_ha_send_later(1, 4, "Floor", 300);
    assert(values_sent() == 1 && last_of(RF_MSG_HA_VALUE)->payload[4] == 0 && value_of(last_of(RF_MSG_HA_VALUE)) == 559);
    hub_ack(last_of(RF_MSG_HA_VALUE), RF_HA_VALUE_SENT);
    s_sent_count = 0;
    remote_ha_tick(get_monotonic_ms() + REMOTE_HA_LATER_MS);
    assert(values_sent() == 1 && last_of(RF_MSG_HA_VALUE)->payload[4] == 4 && value_of(last_of(RF_MSG_HA_VALUE)) == 300);
    hub_ack(last_of(RF_MSG_HA_VALUE), RF_HA_VALUE_SENT);
    /* the ends */
    remote_ha_tick(get_monotonic_ms() + 7000);
    hub_climate(1, 1000, 1, 0, 213);
    render_page();
    tap(TARGET, PLUS);
    assert(drawn("32.0 °C") >= 0);
    hub_climate(1, 0, 1, 0, 213);
    render_page();
    tap(TARGET, MINUS);
    remote_ha_tick(get_monotonic_ms() + 5000);
    assert(drawn("15.0 °C") >= 0 && values_sent() == 0);
    /* one between two steps goes to the next one */
    hub_climate(1, 450, 1, 0, 213);
    render_page();
    assert(drawn("22.7 °C") >= 0 || drawn("22.6 °C") >= 0);
    tap(TARGET, MINUS);
    assert(drawn("22.5 °C") >= 0);
    puts("PASS: a thermostat's buttons: nothing between them, a key, the ends");

    /* the bridge goes away before the value does: it is not sent, and said */
    hub_frame(RF_MSG_HA_BRIDGE, (uint8_t[25]){0});
    remote_ha_tick(get_monotonic_ms() + REMOTE_HA_LATER_MS);
    assert(values_sent() == 0 && remote_ha_value(1, 0) == 450);
    render_page();
    tap(TARGET, PLUS);
    remote_ha_tick(get_monotonic_ms() + REMOTE_HA_LATER_MS);
    assert(values_sent() == 0 && remote_ha_value(1, 0) == 450);
    hub_frame(RF_MSG_HA_BRIDGE, (uint8_t[25]){1});

    /* whatever else is sent comes after a target that waits: the mode, a button, a key, an activity,
     * one of its buttons. One that came after an Off would switch the heating on again, so it is not
     * sent again either when its ACK is missing. */
    for (int what = 0; what < 6; what++) {
        remote_ha_tick(get_monotonic_ms() + 7000);
        hub_climate(1, 441, 1, 0, 213);
        render_page();
        tap(TARGET, PLUS);
        assert(values_sent() == 0);
        s_sent_count = 0;
        if (what == 0) device_browser_activate(MODE);
        else if (what == 1) device_browser_activate(TOGGLE);
        else if (what == 2) rf_send_button_event(0x0FF0, 1);
        else if (what == 3) rf_send_activity_start("-1");
        else if (what == 4) rf_send_screen_button_press("1", 0, "Off");
        else rf_send_screen_button_action("1", 0, "Off", true, RF_CMD_FLAG_PRESS);
        assert(s_sent_count == (what < 2 ? 2 : 1)); /* remote_rf.c's own frames do not pass __wrap_rf_send_frame() */
        assert(s_sent[0].msg_type == RF_MSG_HA_VALUE && s_sent[0].payload[4] == 0 && value_of(&s_sent[0]) == 471);
        if (what == 0) assert(s_sent[1].msg_type == RF_MSG_HA_VALUE && s_sent[1].payload[4] == 1);
        if (what == 1) assert(s_sent[1].msg_type == RF_MSG_DEVICE_CMD_INDEX && s_sent[1].payload[4] == 3);
        rf_frame_t mode = s_sent[1];
        if (what == 0) hub_ack(&mode, RF_HA_VALUE_SENT);
        s_sent_count = 0;
        if (what % 2) hub_ack(&s_sent[0], RF_HA_VALUE_SENT);
        remote_ha_tick(get_monotonic_ms() + 400);
        assert(remote_ha_value(1, 0) == 471); /* its ACK may still come */
        remote_ha_tick(get_monotonic_ms() + 1000);
        assert(count_of(RF_MSG_HA_VALUE) == 0 && remote_ha_value(1, 0) == (what % 2 ? 471 : 441)); /* not sent, as far as is known */
    }
    /* a hold or a release is of a press that went before */
    remote_ha_tick(get_monotonic_ms() + 7000);
    hub_climate(1, 441, 1, 0, 213);
    render_page();
    tap(TARGET, PLUS);
    s_sent_count = 0;
    rf_send_screen_button_action("1", 0, "Off", false, RF_CMD_FLAG_HOLD);
    rf_send_screen_button_action("1", 0, "Off", false, RF_CMD_FLAG_RELEASE);
    assert(count_of(RF_MSG_HA_VALUE) == 0);
    /* a fan speed leaves the target its two more tries */
    device_browser_activate(MODE + 1);
    assert(s_sent_count == 2 && value_of(&s_sent[0]) == 471 && s_sent[1].payload[4] == 2);
    s_sent_count = 0;
    remote_ha_tick(get_monotonic_ms() + 400);
    assert(count_of(RF_MSG_HA_VALUE) == 2);
    rf_frame_t both[2] = { s_sent[0], s_sent[1] };
    for (int i = 0; i < 2; i++) hub_ack(&both[i], RF_HA_VALUE_SENT);
    /* a mode or a fan speed without an ACK: not again after a key or an activity, which may be an Off */
    for (int what = 0; what < 4; what++) {
        remote_ha_tick(get_monotonic_ms() + 7000);
        hub_climate(1, 441, 1, 0, 213);
        render_page();
        s_sent_count = 0;
        device_browser_activate(MODE + what / 2);
        assert(values_sent() == 1 && last_of(RF_MSG_HA_VALUE)->payload[4] == 1 + what / 2);
        if (what % 2) rf_send_activity_start("-1");
        else rf_send_button_event(0x0FF0, 1);
        s_sent_count = 0;
        remote_ha_tick(get_monotonic_ms() + 400);
        assert(count_of(RF_MSG_HA_VALUE) == 0);
    }
    puts("PASS: a thermostat's target goes before whatever is sent next");

    /* a Hub that does not know thermostats sends zeros: no mode, no fan speed, no 0 degrees */
    remote_ha_tick(get_monotonic_ms() + 7000);
    hub_climate(1, 441, 0, 0, 0);
    render_page();
    assert(drawn("Mode") >= 0 && drawn("Fan") >= 0 && drawn("Room") < 0 && drawn("0°") < 0);
    hub_climate(1, 450, 1, 0, 0);
    render_page();
    assert(drawn("Mode: Heat") >= 0 && drawn("0°") >= 0);

    /* Confirm: the buttons change the value asked for, a press between them or OK sends it */
    hub_climate(1, 441, 1, 0, 213);
    cmd_flags(0, 0, RF_BTN_FLAG_CONFIRM);
    render_page();
    tap(TARGET, PLUS);
    assert(drawn(tr(STR_CONFIRM_QUESTION)) >= 0 && drawn("23.0 °C") >= 0);
    tap(TARGET, PLUS);
    assert(drawn(tr(STR_CONFIRM_QUESTION)) >= 0 && drawn("23.5 °C") >= 0);
    remote_ha_tick(get_monotonic_ms() + 2000);
    assert(values_sent() == 0);
    tap(TARGET, MIDDLE);
    assert(values_sent() == 1 && value_of(last_of(RF_MSG_HA_VALUE)) == 500 && drawn(tr(STR_CONFIRM_QUESTION)) < 0);
    hub_ack(last_of(RF_MSG_HA_VALUE), RF_HA_VALUE_SENT);
    hub_climate(1, 500, 1, 0, 213);
    render_page();
    device_browser_activate(TARGET);
    render_page();
    assert(drawn(tr(STR_CONFIRM_QUESTION)) >= 0 && drawn("24.0 °C") >= 0);
    s_sent_count = 0;
    device_browser_activate(TARGET);
    assert(values_sent() == 1 && value_of(last_of(RF_MSG_HA_VALUE)) == 529);
    hub_ack(last_of(RF_MSG_HA_VALUE), RF_HA_VALUE_SENT);
    /* a push may change the range: the question ends with it */
    hub_climate(1, 529, 1, 0, 213);
    render_page();
    tap(TARGET, PLUS);
    assert(drawn(tr(STR_CONFIRM_QUESTION)) >= 0);
    g_sync_start_ms += 1000;
    render_page();
    assert(drawn(tr(STR_CONFIRM_QUESTION)) < 0 && drawn("24.0 °C") >= 0 && !device_browser_ok_confirm());
    tap(TARGET, MIDDLE);
    assert(values_sent() == 0);
    /* no answer: the target as it was */
    hub_climate(1, 529, 1, 0, 213);
    render_page();
    tap(TARGET, MINUS);
    assert(drawn("23.5 °C") >= 0);
    g_confirm_pending_btn_deadline_ms = 1;
    render_page();
    assert(drawn("24.0 °C") >= 0 && drawn(tr(STR_CONFIRM_QUESTION)) < 0);
    tap(TARGET, MIDDLE);
    assert(values_sent() == 0);
    cmd_flags(0, 0, 0);
    puts("PASS: a thermostat's buttons: the bridge away, Confirm");

    /* the mode: the next option from a key, and the state shows it */
    render_page();
    s_sent_count = 0;
    device_browser_activate(MODE);
    assert(values_sent() == 1 && value_of(last_of(RF_MSG_HA_VALUE)) == 2 && last_of(RF_MSG_HA_VALUE)->payload[4] == 1 &&
           last_of(RF_MSG_HA_VALUE)->payload[5] == RF_HA_KIND_SELECT);
    hub_ack(last_of(RF_MSG_HA_VALUE), RF_HA_VALUE_SENT);
    hub_climate(1, 529, 2, 1, 213);
    render_page();
    assert(drawn("Mode: Auto") >= 0 && drawn("Fan: High") >= 0);
    /* a mode sent does not take the fan speed away, as a light's white does its colour */
    s_sent_count = 0;
    device_browser_activate(MODE);
    assert(value_of(last_of(RF_MSG_HA_VALUE)) == 0 && remote_ha_value(1, 1) == 0 && remote_ha_value(1, 2) == 1);
    hub_ack(last_of(RF_MSG_HA_VALUE), RF_HA_VALUE_SENT);

    /* the range is kept with the config; a push drops a value that waits */
    save_rf_config();
    remote_ha_clear();
    assert(!remote_ha_range(1, 0, &r));
    load_rf_config();
    assert(remote_ha_range(1, 0, &r) && r.low == 15 && r.high == 32 && r.step == 0.5 && strcmp(r.unit, "°C") == 0);
    assert(remote_ha_range(1, 4, &r) && r.step == 100 && remote_ha_value(1, 0) == -1);
    hub_climate(1, 441, 1, 0, 213);
    render_page();
    tap(TARGET, PLUS);
    assert(remote_ha_value(1, 0) == 471);
    s_sent_count = 0;
    remote_ha_clear();
    remote_ha_tick(get_monotonic_ms() + 5000);
    assert(values_sent() == 0);
    /* ... also when the same device is there again at once */
    load_rf_config();
    hub_climate(1, 441, 1, 0, 213);
    render_page();
    tap(TARGET, PLUS);
    assert(remote_ha_value(1, 0) == 471);
    s_sent_count = 0;
    load_rf_config();
    assert(remote_ha_range(1, 0, &r));
    remote_ha_tick(get_monotonic_ms() + 5000);
    assert(values_sent() == 0);
    puts("PASS: a thermostat: its mode from a key, kept over a restart, a push");
}

int main(void) {
    g_tx_seq = 0x20; /* past the 4 bits a frame carries */
    g_key_hint_pending = false; /* the first start's key hint covers every page */
    g_fb_size = FB_SIZE;
    g_fb_mem = calloc(1, FB_SIZE);
    assert(g_fb_mem);

    /* the version report: rf_send_frame is called inside remote_rf.c, where --wrap does not
     * reach, so the 32-byte report is read back from a pipe (payload at out[7]) */
    int fds[2];
    assert(pipe(fds) == 0);
    g_rf_fd = fds[1];
    send_version_report_rf();
    uint8_t out[32];
    assert(read(fds[0], out, sizeof(out)) == 32);
    close(fds[0]);
    close(fds[1]);
    assert(out[5] == RF_MSG_VERSION_REPORT && (out[7 + 7] & (RF_CAP_HA_DEVICES >> 16)) &&
           (out[7 + 9] & RF_CAP9_DEVICE_ICONS) && (out[7 + 9] & RF_CAP9_HA_LIGHT_COLOR) &&
           (out[7 + 9] & RF_CAP9_HA_OWN_ORDER) && (out[7 + 9] & RF_CAP9_HA_CLIMATE)); /* the other bits are not this test's */
    puts("PASS: VERSION_REPORT carries RF_CAP_HA_DEVICES in payload[7], RF_CAP9_DEVICE_ICONS, _HA_LIGHT_COLOR, _HA_OWN_ORDER and _HA_CLIMATE in payload[9]");

    g_rf_fd = -1;
    push();
    check_tables("after the push");
    assert(g_config_version == 9 && g_rf_device_count == 2);
    save_rf_config();
    remote_ha_clear();
    g_rf_device_count = 0;
    load_rf_config();
    assert(g_rf_device_count == 2);
    check_tables("after save and reload");
    puts("PASS: the push's kinds, group, area, long label and options, kept by save and reload");

    /* the device page */
    g_rf_fd = 42;
    g_ha_bridge = 1;
    render_whole_page();
    assert(drawn("Toggle") >= 0 && drawn("Brightness") >= 0 && drawn("Source") >= 0);
    assert(browser_cmd(0)->cmd_idx == 1 && !browser_cmd(1) && browser_cmd(2)->cmd_idx == 4 && !browser_cmd(3) &&
           browser_cmd(4)->cmd_idx == 0 && !browser_cmd(9));
    assert(browser_item_count() == 9 && browser_row_span(0) == 2 && browser_row_span(2) == 2 &&
           browser_row_span(1) == 1 && browser_row_span(4) == 1); /* the sliders first, two rows each */
    int li = drawn(LONG_LABEL);
    assert(li >= 0 && s_drawn_col[li] == RGB_WHITE);

    s_sent_count = 0;
    device_browser_activate_at(0, TRACK_X + TRACK_W * 3 / 4); /* a tap on the track */
    device_browser_activate_at(1, 40); /* a tap on the slider card's lower half */
    assert(g_browse_sel == 0);         /* the card is selected, for the keys */
    assert(count_of(RF_MSG_HA_VALUE) == 0 && count_of(RF_MSG_DEVICE_CMD_INDEX) == 0);
    device_browser_activate(0); /* a key with no value known or sent: nothing, not 0 */
    assert(count_of(RF_MSG_HA_VALUE) == 0);
    int ry = -1;
    for (int y = UI_CONTENT_Y; y < FB_HEIGHT && ry < 0; y++)
        if (list_item_at(FB_WIDTH / 2, y) == 0) ry = y;
    assert(ry >= 0);
    ha_slider_touch_down(100, ry); /* a drag with no value known: the point under the finger */
    assert(ha_slider_touch_move(TRACK_X, ry) && ha_slider_touch_up(TRACK_X));
    const rf_frame_t *v = last_of(RF_MSG_HA_VALUE);
    assert(v && (v->flags & RF_FLAG_ACK_REQ) && memcmp(v->payload, "2\0\0\0", 4) == 0 && v->payload[4] == 1 &&
           v->payload[5] == RF_HA_KIND_SLIDER && strncmp((const char *)&v->payload[8], "Brightness", 17) == 0);
    assert((v->payload[6] | (v->payload[7] << 8)) == 0);
    device_browser_activate(0); /* a key: a quarter more */
    v = last_of(RF_MSG_HA_VALUE);
    assert(v && (v->payload[6] | (v->payload[7] << 8)) == 250);
    g_browse_sel = 0;
    device_browser_move(1);
    assert(g_browse_sel == 2); /* the keys step over a card's lower half */
    device_browser_move(1);
    assert(g_browse_sel == 4);
    device_browser_move(-1);
    assert(g_browse_sel == 2);
    puts("PASS: a tap on a slider or the row after it sends nothing, a key a quarter more");

    /* a drag along the slider: the track follows the finger, the page stays, one value on the lift */
    g_current_view = VIEW_DEVICE_BROWSER;
    render_page();
    s_sent_count = 0;
    int quarter = TRACK_W / 4;
    ha_slider_touch_down(140, ry); /* far from the knob, which is at a quarter */
    assert(!ha_slider_touch_move(141, ry)); /* still a tap */
    assert(ha_slider_touch_move(180, ry + 4) && ha_slider_touch_move(140 + quarter, ry + 6));
    assert(count_of(RF_MSG_HA_VALUE) == 0);
    render_page();
    assert(drawn("50%") >= 0); /* a quarter more, no jump to the finger */
    assert(ha_slider_touch_up(140 + quarter));
    v = last_of(RF_MSG_HA_VALUE);
    assert(count_of(RF_MSG_HA_VALUE) == 1 && v && v->payload[4] == 1);
    unsigned val = v->payload[6] | (v->payload[7] << 8);
    assert(val >= 490 && val <= 510);
    render_page();
    assert(drawn("Brightness") >= 0 && drawn("50%") >= 0); /* the value beside the track */
    ha_slider_touch_down(40, ry);
    assert(!ha_slider_touch_move(44, ry + 40) && !ha_slider_touch_move(120, ry + 40)); /* the list's */
    assert(!ha_slider_touch_up(120));
    ha_slider_touch_down(FB_WIDTH / 2, UI_CONTENT_Y); /* not a slider row: nothing */
    assert(!ha_slider_touch_move(FB_WIDTH - 10, UI_CONTENT_Y) && !ha_slider_touch_up(FB_WIDTH - 10));
    assert(count_of(RF_MSG_HA_VALUE) == 1);
    ha_slider_touch_down(200, ry); /* past an end it stays there */
    assert(ha_slider_touch_move(20, ry));
    render_page();
    assert(drawn("0%") >= 0);
    ha_slider_touch_cancel();
    ha_slider_touch_down(40, ry);
    assert(ha_slider_touch_move(230, ry));
    render_page();
    assert(drawn("100%") >= 0);
    ha_slider_touch_cancel();
    puts("PASS: a drag along a slider moves it by its distance and sends one value on the lift; up or down stays the list's");

    /* a drag under another screen, or during a push, moves nothing */
    volatile bool *const covers[] = { &g_menu_open, &g_link_panel_open, &g_is_syncing_config, &g_is_ota_updating };
    for (size_t i = 0; i < sizeof(covers) / sizeof(covers[0]); i++) {
        *covers[i] = true;
        ha_slider_touch_down(40, ry);
        *covers[i] = false; /* gone before the finger moves: the touch still was not the slider's */
        assert(!ha_slider_touch_move(160, ry) && !ha_slider_touch_up(160));
        ha_slider_touch_down(40, ry); /* it comes while the finger is down: the touch goes nowhere else */
        assert(ha_slider_touch_move(120, ry));
        *covers[i] = true;
        assert(ha_slider_touch_move(160, ry));
        *covers[i] = false;
        assert(ha_slider_touch_move(170, ry) && ha_slider_touch_up(170));
    }
    assert(count_of(RF_MSG_HA_VALUE) == 1);
    puts("PASS: a drag under the menu, another screen or a push sends nothing");

    /* a whole push while the finger is down, and the lamp's place now is another device's */
    ha_slider_touch_down(40, ry);
    assert(ha_slider_touch_move(120, ry));
    push();
    g_rf_fd = 42;
    rf_device_t lamp = g_rf_devices[1];
    snprintf(g_rf_devices[1].id, sizeof(g_rf_devices[1].id), "7");
    s_sent_count = 0;
    assert(ha_slider_touch_up(120) && count_of(RF_MSG_HA_VALUE) == 0);
    g_rf_devices[1] = lamp;
    ha_slider_touch_down(40, ry);
    int middle = TRACK_X + TRACK_W / 2;
    assert(ha_slider_touch_move(middle, ry) && ha_slider_touch_up(middle) && count_of(RF_MSG_HA_VALUE) == 1);
    puts("PASS: a drag sends to the device it began on or not at all");

    /* the screen went off under the finger, which lifted then: the slider shows its state again */
    render_page();
    ha_slider_touch_down(40, ry);
    assert(drawn("50%") >= 0 && ha_slider_touch_move(40 + quarter, ry));
    render_page();
    assert(drawn("75%") >= 0);
    snprintf(g_rf_devices[1].id, sizeof(g_rf_devices[1].id), "7"); /* another device's page */
    render_page();
    assert(drawn("75%") < 0);
    g_rf_devices[1] = lamp;
    s_sent_count = 0;
    ha_slider_touch_cancel();
    render_page();
    assert(drawn("75%") < 0 && !ha_slider_touch_up(200) && s_sent_count == 0);
    puts("PASS: a drag the screen's switching off ended leaves nothing behind");
    push();
    g_rf_fd = 42;

    s_sent_count = 0;
    device_browser_activate(5);
    v = last_of(RF_MSG_HA_VALUE);
    assert(v && v->payload[4] == 2 && v->payload[5] == RF_HA_KIND_SELECT && v->payload[6] == 0);
    device_browser_activate(5);
    v = last_of(RF_MSG_HA_VALUE);
    assert(v && v->payload[6] == 1);
    render_page();
    assert(drawn("Source: HDMI 2") >= 0);
    puts("PASS: a select sends its next option, the row shows it");

    s_sent_count = 0;
    device_browser_activate(4);
    device_browser_activate(6);
    assert(count_of(RF_MSG_HA_VALUE) == 0 && count_of(RF_MSG_DEVICE_CMD_INDEX) == 2);
    puts("PASS: a switch and a button go on with RF_MSG_DEVICE_CMD_INDEX");

    s_sent_count = 0;
    device_browser_activate(8);
    assert(count_of(RF_MSG_HA_VALUE) == 0 && count_of(RF_MSG_DEVICE_CMD_INDEX) == 0);
    g_browse_sel = 8;
    for (int y = UI_CONTENT_Y; y < FB_HEIGHT; y++) { /* a touch held on it sends nothing either */
        if (list_item_at(FB_WIDTH / 2, y) != 8) continue;
        screen_btn_touch_down(FB_WIDTH / 2, y, 1000);
        screen_btn_touch_tick(2000);
        screen_btn_touch_up();
        break;
    }
    assert(count_of(RF_MSG_DEVICE_CMD_INDEX) == 0);
    puts("PASS: a command that cannot be sent (kind 0xF) sends nothing");

    /* a value with no ACK: again, and at the end not sent and back to what the Hub told */
    push();
    g_rf_fd = 42;
    hub_state(1, 1, 400, 100, 0, 1);
    s_sent_count = 0;
    show_notice(NULL, 0);
    uint64_t t0 = get_monotonic_ms();
    assert(remote_ha_send_value(1, 1, "Brightness", RF_HA_KIND_SLIDER, 800) && remote_ha_value(1, 1) == 800);
    uint8_t first_seq = last_of(RF_MSG_HA_VALUE)->seq;
    remote_ha_tick(t0 + 100);
    assert(count_of(RF_MSG_HA_VALUE) == 1);
    remote_ha_tick(t0 + 1000);
    assert(count_of(RF_MSG_HA_VALUE) == 2 && last_of(RF_MSG_HA_VALUE)->seq == first_seq &&
           value_of(last_of(RF_MSG_HA_VALUE)) == 800);
    /* a newer value takes the place of the one waiting: the older never goes again */
    assert(remote_ha_send_value(1, 1, "Brightness", RF_HA_KIND_SLIDER, 900));
    assert(count_of(RF_MSG_HA_VALUE) == 3 && last_of(RF_MSG_HA_VALUE)->seq != first_seq);
    rf_frame_t late = { .seq = first_seq };
    hub_ack(&late, RF_HA_VALUE_SENT); /* the older one's ACK: not this one's */
    remote_ha_tick(t0 + 2000);
    remote_ha_tick(t0 + 3000);
    assert(count_of(RF_MSG_HA_VALUE) == 5);
    for (int i = 2; i < 5; i++) assert(value_of(&s_sent[i]) == 900);
    assert(remote_ha_value(1, 1) == 900 && !g_notice_msg[0]);
    remote_ha_tick(t0 + 4000);
    assert(count_of(RF_MSG_HA_VALUE) == 5 && remote_ha_value(1, 1) == 400 && strcmp(g_notice_msg, tr(STR_HA_NOT_SENT)) == 0);
    remote_ha_tick(t0 + 5000);
    assert(count_of(RF_MSG_HA_VALUE) == 5);
    puts("PASS: no ACK: two more tries, a newer value in place of the older, then not sent and the Hub's value");

    /* a refused value goes back too */
    show_notice(NULL, 0);
    assert(remote_ha_send_value(1, 1, "Brightness", RF_HA_KIND_SLIDER, 700));
    hub_ack(last_of(RF_MSG_HA_VALUE), RF_HA_VALUE_NO_COMMAND);
    assert(remote_ha_value(1, 1) == 400 && strcmp(g_notice_msg, tr(STR_HA_NOT_SENT)) == 0);
    puts("PASS: a refused value is shown as not sent, the row goes back");

    /* two values wait at a time: their numbers differ in the 4 bits an ACK has, each gets its own */
    show_notice(NULL, 0);
    s_sent_count = 0;
    g_tx_seq = 0x5F;
    assert(remote_ha_send_value(1, 1, "Brightness", RF_HA_KIND_SLIDER, 700));
    rf_frame_t one = *last_of(RF_MSG_HA_VALUE);
    g_tx_seq = (uint8_t)(one.seq + 15); /* other frames meanwhile */
    assert(remote_ha_send_value(1, 4, "Volume", RF_HA_KIND_SLIDER, 500));
    rf_frame_t two = *last_of(RF_MSG_HA_VALUE);
    assert(((one.seq ^ two.seq) & 0x0F) != 0);
    hub_ack(&two, RF_HA_VALUE_NO_COMMAND);
    assert(remote_ha_value(1, 4) == 100 && remote_ha_value(1, 1) == 700);
    hub_ack(&one, RF_HA_VALUE_SENT);
    s_sent_count = 0;
    remote_ha_tick(get_monotonic_ms() + 1000);
    assert(count_of(RF_MSG_HA_VALUE) == 0 && remote_ha_value(1, 1) == 700);
    remote_ha_tick(get_monotonic_ms() + 7000);
    assert(remote_ha_value(1, 1) == 400);
    puts("PASS: an ACK with 4 bits of the sequence number ends the wait of its own value");

    /* the value sent stays for up to 6 s, also when an older state comes; the same value ends the wait */
    t0 = get_monotonic_ms();
    assert(remote_ha_send_value(1, 1, "Brightness", RF_HA_KIND_SLIDER, 600));
    hub_ack(last_of(RF_MSG_HA_VALUE), RF_HA_VALUE_SENT);
    hub_state(1, 1, 450, 100, 0, 1);
    remote_ha_tick(t0 + 1500);
    assert(remote_ha_value(1, 1) == 600);
    remote_ha_tick(t0 + 7000);
    assert(remote_ha_value(1, 1) == 450);
    /* the state it leads to comes over 2 s later (Home Assistant gathers changes for 2 s): the old
     * value does not show in between */
    t0 = get_monotonic_ms();
    assert(remote_ha_send_value(1, 1, "Brightness", RF_HA_KIND_SLIDER, 200));
    hub_ack(last_of(RF_MSG_HA_VALUE), RF_HA_VALUE_SENT);
    for (int ms = 100; ms <= 5000; ms += 100) {
        remote_ha_tick(t0 + (uint64_t)ms);
        assert(remote_ha_value(1, 1) == 200);
    }
    hub_state(1, 1, 200, 100, 0, 1);
    remote_ha_tick(t0 + 5100);
    assert(remote_ha_value(1, 1) == 200);
    assert(remote_ha_send_value(1, 1, "Brightness", RF_HA_KIND_SLIDER, 610));
    hub_ack(last_of(RF_MSG_HA_VALUE), RF_HA_VALUE_SENT);
    hub_state(1, 1, 610, 100, 0, 1);
    hub_state(1, 1, 300, 100, 0, 1);
    assert(remote_ha_value(1, 1) == 300);
    puts("PASS: a value sent is shown until its state comes, at most 6 s");

    /* the Hub's ACKs are lost but the state it led to comes: no notice after the last try */
    s_sent_count = 0;
    show_notice(NULL, 0);
    assert(remote_ha_send_value(1, 1, "Brightness", RF_HA_KIND_SLIDER, 700));
    hub_state(1, 1, 700, 100, 0, 1);
    s_sent_count = 0;
    uint64_t lost = get_monotonic_ms();
    for (int k = 1; k <= 5; k++) remote_ha_tick(lost + 400 * k);
    assert(count_of(RF_MSG_HA_VALUE) == 2 && !g_notice_msg[0] && remote_ha_value(1, 1) == 700);
    hub_state(1, 1, 300, 100, 0, 1);
    assert(remote_ha_value(1, 1) == 300);
    /* one value, another and the first again: the late state of the first is not the third's, whose
     * frame was lost, so that one still goes again */
    remote_ha_tick(get_monotonic_ms() + 7000);
    assert(remote_ha_send_value(1, 1, "Brightness", RF_HA_KIND_SLIDER, 500));
    hub_ack(last_of(RF_MSG_HA_VALUE), RF_HA_VALUE_SENT);
    assert(remote_ha_send_value(1, 1, "Brightness", RF_HA_KIND_SLIDER, 750));
    hub_ack(last_of(RF_MSG_HA_VALUE), RF_HA_VALUE_SENT);
    assert(remote_ha_send_value(1, 1, "Brightness", RF_HA_KIND_SLIDER, 500));
    hub_state(1, 1, 500, 100, 0, 1);
    hub_state(1, 1, 750, 100, 0, 1);
    s_sent_count = 0;
    remote_ha_tick(get_monotonic_ms() + 400);
    v = last_of(RF_MSG_HA_VALUE);
    assert(v && value_of(v) == 500);
    hub_ack(v, RF_HA_VALUE_SENT);
    hub_state(1, 1, 300, 100, 0, 1);
    assert(remote_ha_value(1, 1) == 300);
    puts("PASS: a state with the value sent spares the notice, not the tries, for a lost ACK");

    /* the volume: its own field, a twentieth a key, nothing at full or when not known */
    s_sent_count = 0;
    hub_state(1, 1, 300, 970, 1, 0);
    assert(remote_ha_value(1, 4) == 970 && remote_ha_value(1, 1) == 300);
    s_sent_count = 0;
    g_browse_dev = 1;
    device_browser_activate(2);
    v = last_of(RF_MSG_HA_VALUE);
    assert(v && v->payload[4] == 4 && value_of(v) == 1000);
    hub_ack(v, RF_HA_VALUE_SENT);
    s_sent_count = 0;
    device_browser_activate(2);
    assert(count_of(RF_MSG_HA_VALUE) == 0);
    remote_ha_tick(get_monotonic_ms() + 7000);
    hub_state(1, 1, 300, RF_HA_LEVEL_NONE, 1, 0);
    s_sent_count = 0;
    device_browser_activate(2);
    assert(remote_ha_value(1, 4) == -1 && count_of(RF_MSG_HA_VALUE) == 0);
    hub_state(1, 1, 300, 200, 1, 0);
    s_sent_count = 0;
    device_browser_activate(2);
    assert(value_of(last_of(RF_MSG_HA_VALUE)) == 250);
    device_browser_activate(2);
    assert(value_of(last_of(RF_MSG_HA_VALUE)) == 300); /* from the value shown, the one just sent */
    hub_ack(last_of(RF_MSG_HA_VALUE), RF_HA_VALUE_SENT);
    puts("PASS: a key moves a volume by a twentieth, never from full or from not known");

    /* the input, the mute and the power on their rows; a select goes on from the option shown */
    remote_ha_tick(get_monotonic_ms() + 7000);
    hub_state(1, 1, 300, 200, 1, 1);
    render_whole_page();
    char want[96];
    assert(drawn("Source: HDMI 2") >= 0 && drawn("20%") >= 0 && drawn("30%") >= 0);
    snprintf(want, sizeof(want), "Mute: %s", tr(STR_THEME_ON));
    assert(drawn(want) >= 0);
    snprintf(want, sizeof(want), "Toggle: %s", tr(STR_THEME_ON));
    assert(drawn(want) >= 0);
    li = drawn("Gone");
    assert(li >= 0 && s_drawn_col[li] == RGB_TEXT_MUTED);
    s_sent_count = 0;
    device_browser_activate(5);
    assert(last_of(RF_MSG_HA_VALUE)->payload[6] == 2);
    hub_ack(last_of(RF_MSG_HA_VALUE), RF_HA_VALUE_SENT);
    remote_ha_tick(get_monotonic_ms() + 7000);
    hub_state(1, 0, RF_HA_LEVEL_NONE, 200, 2, RF_HA_INPUT_NONE); /* off: the level is 0, the volume stays */
    assert(remote_ha_value(1, 1) == 0 && remote_ha_value(1, 4) == 200 && remote_ha_flag(1, 0) == 0 &&
           remote_ha_flag(1, 5) == -1 && remote_ha_value(1, 2) == -1);
    s_sent_count = 0;
    device_browser_activate(5); /* no input known: after the last one sent (2), the first */
    assert(last_of(RF_MSG_HA_VALUE)->payload[6] == 0);
    hub_ack(last_of(RF_MSG_HA_VALUE), RF_HA_VALUE_SENT);
    remote_ha_tick(get_monotonic_ms() + 7000);
    puts("PASS: a row shows its own field: the option, muted, on or off, the volume");

    /* a tap on a select opens the list of its options, the one shown selected; nothing is sent */
    hub_state(1, 1, 300, 200, 1, 1);
    render_page();
    screen_place_t page_place = screen_place();
    list_scroll_to(20);
    int page_scroll = list_scroll_offset();
    s_sent_count = 0;
    device_browser_activate_at(5, 100);
    assert(s_sent_count == 0 && browser_options_cmd() == 2 && g_browse_dev == 1 && g_browse_sel == 1);
    assert(browser_item_count() == 3 && !browser_cmd(0) && browser_row_span(0) == 1 && device_browser_in_sub() &&
           browser_list_y() == SETTINGS_LIST_Y);
    assert(transition_between(page_place, screen_place()) == TRANSITION_PUSH &&
           transition_between(screen_place(), page_place) == TRANSITION_POP);
    s_drawn_count = 0;
    render_device_browser_view();
    assert(drawn("Source") >= 0 && drawn("HDMI 1") >= 0 && drawn("HDMI 2") >= 0 && drawn("30%") < 0);
    /* the options are no sliders and no commands */
    int oy = SETTINGS_LIST_Y + 10;
    assert(list_item_at(FB_WIDTH / 2, oy) == 0);
    ha_slider_touch_down(40, oy);
    assert(!ha_slider_touch_move(160, oy) && !ha_slider_touch_up(160) && s_sent_count == 0);
    device_browser_move(-1);
    assert(g_browse_sel == 0);
    device_browser_move(-1);
    assert(g_browse_sel == 2);
    /* a swipe back shows the device page behind the list and leaves the list as it is */
    s_drawn_count = 0;
    render_adjacent_page(VIEW_DEVICE_BROWSER);
    assert(drawn("Lamp") >= 0 && drawn("Source: HDMI 2") >= 0 && drawn("HDMI 1") < 0);
    assert(browser_options_cmd() == 2 && g_browse_sel == 2 && browser_item_count() == 3);
    /* that page is drawn in a device's fonts, not in the list's: its rows do not move when the
     * slide ends (a theme whose large_text names the device page) */
    assert((mkdir("/data/themes", 0755) == 0 || errno == EEXIST) &&
           (mkdir("/data/themes/bigtext", 0755) == 0 || errno == EEXIST));
    FILE *tf = fopen("/data/themes/bigtext/theme.json", "w");
    assert(tf);
    fputs("{\"name\":\"Big text\",\"large_text\":[\"device\"]}", tf);
    fclose(tf);
    char theme_was[sizeof(g_theme.name)];
    snprintf(theme_was, sizeof(theme_was), "%s", g_theme.name);
    theme_load("bigtext");
    theme_apply_font_size(RF_FONT_LARGE);
    theme_select_fonts(VIEW_DEVICE_BROWSER, true);
    const font_aa_t *device_font = g_theme.font_main, *device_title = g_theme.font_title;
    assert(device_font == g_theme.font_main_base);
    theme_select_fonts(VIEW_DEVICE_BROWSER, false);
    assert(g_theme.font_main != device_font);
    s_drawn_count = 0;
    render_adjacent_page(VIEW_DEVICE_BROWSER);
    assert(drawn("Source: HDMI 2") >= 0 && s_drawn_font[drawn("Source: HDMI 2")] == device_font);
    assert(g_theme.font_main == device_font && g_theme.font_title == device_title);
    remove("/data/themes/bigtext/theme.json");
    rmdir("/data/themes/bigtext");
    theme_load(theme_was);
    theme_apply_font_size(g_font_size);
    /* Back: the page as it was, the select's row selected, nothing sent */
    assert(ui_go_back());
    assert(browser_options_cmd() == -1 && g_browse_dev == 1 && g_browse_sel == 5 && browser_item_count() == 9);
    assert(list_scroll_offset() == page_scroll && s_sent_count == 0);

    /* an option chosen by touch, then one by the keys: sent, and the page shows it */
    for (int key = 0; key < 2; key++) {
        s_sent_count = 0;
        device_browser_activate_at(5, 100);
        if (key) device_browser_activate(0);
        else device_browser_activate_at(2, 100);
        v = last_of(RF_MSG_HA_VALUE);
        assert(count_of(RF_MSG_HA_VALUE) == 1 && v->payload[4] == 2 && v->payload[5] == RF_HA_KIND_SELECT &&
               value_of(v) == (key ? 0u : 2u) && strncmp((const char *)&v->payload[8], "Source", 17) == 0);
        assert(browser_options_cmd() == -1 && g_browse_dev == 1 && g_browse_sel == 5);
        s_drawn_count = 0;
        render_device_browser_view();
        assert(remote_ha_value(1, 2) == (key ? 0 : 2));
        bool row = false; /* the long option takes two lines */
        for (int i = 0; i < s_drawn_count; i++)
            if (strncmp(s_drawn[i], key ? "Source: HDMI 1" : "Source: Living", 14) == 0) row = true;
        assert(row);
        hub_ack(v, RF_HA_VALUE_SENT);
        remote_ha_tick(get_monotonic_ms() + 7000);
    }

    /* the bridge goes away while the list is open: greyed, nothing sent, the list stays */
    device_browser_activate_at(5, 100);
    hub_frame(RF_MSG_HA_BRIDGE, (uint8_t[25]){0});
    s_drawn_count = 0;
    render_device_browser_view();
    li = drawn("HDMI 1");
    assert(li >= 0 && s_drawn_col[li] == RGB_TEXT_MUTED);
    s_sent_count = 0;
    device_browser_activate_at(0, 100);
    assert(s_sent_count == 0 && browser_options_cmd() == 2);
    device_browser_back();
    device_browser_activate_at(5, 100); /* away: it does not open */
    assert(s_sent_count == 0 && browser_options_cmd() == -1);
    hub_frame(RF_MSG_HA_BRIDGE, (uint8_t[25]){1});
    puts("PASS: a tap on a select opens its options, one chosen is sent, Back sends nothing");

    /* a question asked on the device page ends when a list opens: OK does not choose for it */
    for (int i = 0; i < g_rf_dev_cmd_count; i++)
        if (g_rf_dev_cmds[i].dev_idx == 1 && g_rf_dev_cmds[i].cmd_idx == 5) g_rf_dev_cmds[i].flags |= RF_BTN_FLAG_CONFIRM;
    s_sent_count = 0;
    int mute = 0;
    while (!browser_cmd(mute) || browser_cmd(mute)->cmd_idx != 5) mute++;
    device_browser_activate_at(mute, 100);
    assert(s_sent_count == 0 && g_confirm_pending_btn_ctype == 0xFE);
    device_browser_activate_at(5, 100);
    assert(browser_options_cmd() == 2 && g_confirm_pending_btn_ctype == 0 && !device_browser_ok_confirm() &&
           s_sent_count == 0 && browser_options_cmd() == 2);
    device_browser_back();
    puts("PASS: a pending confirm ends when a select's options open");

    /* the option shown opens as a whole row, with a footer (rows do not fill the screen) too */
    {
        char opt[24];
        for (int i = 0; i < 12; i++) {
            snprintf(opt, sizeof(opt), "Option number %02d", i);
            hub_text(RF_HA_TEXT_OPTION, 1, 2, (uint8_t)i, opt);
        }
        for (int footer = 0; footer < 2; footer++) {
            g_theme.footer_navigation = footer;
            for (int i = 0; i < 12; i++) {
                hub_state(1, 1, 300, 200, 1, i);
                device_browser_activate_at(5, 100);
                assert(browser_options_cmd() == 2 && g_browse_sel == i && browser_item_count() == 12);
                list_geom_t og;
                assert(list_geometry(&og));
                int top = i * og.row_pitch - list_scroll_offset();
                assert(top >= 0 && top + og.row_pitch - LIST_ROW_GAP <= og.view_h);
                device_browser_back();
            }
        }
        g_theme.footer_navigation = false;
    }
    puts("PASS: a select's options open with the one shown in view");

    /* a push while the list is open: the same page keeps it, another device or a page without the
     * select closes it, and it does not come back */
    device_browser_activate_at(5, 100);
    push();
    g_rf_fd = 42;
    device_browser_settle();
    assert(browser_options_cmd() == 2 && browser_item_count() == 3);
    rf_device_t was = g_rf_devices[1];
    snprintf(g_rf_devices[1].id, sizeof(g_rf_devices[1].id), "7");
    s_sent_count = 0;
    device_browser_activate_at(0, 100);
    assert(s_sent_count == 0 && browser_item_count() == 0);
    g_is_syncing_config = true;
    device_browser_settle();
    assert(browser_options_cmd() == 2); /* the tables of a push under way are not looked at */
    g_is_syncing_config = false;
    device_browser_settle(); /* before the frame is drawn: no page slides over itself */
    assert(browser_options_cmd() == -1);
    s_drawn_count = 0;
    render_device_browser_view();
    assert(g_browse_dev == 1 && g_browse_sel == 0 && drawn("Lamp") >= 0);
    g_rf_devices[1] = was;
    render_device_browser_view();
    assert(browser_options_cmd() == -1);
    device_browser_activate_at(5, 100);
    assert(browser_options_cmd() == 2);
    open_device_browser();
    assert(browser_options_cmd() == -1 && !device_browser_in_sub());
    device_browser_activate(0);
    assert(g_browse_dev == 0 && browser_options_cmd() == -1); /* another device: its own page */
    hub_state(1, 0, RF_HA_LEVEL_NONE, 200, 2, RF_HA_INPUT_NONE);
    render_page();
    puts("PASS: a push or leaving the page closes a select's options");

    /* a second frame of kinds: the commands from 24 on */
    {
        uint8_t q[25] = {0};
        q[0] = 1; q[2] = 2; q[15] = 24;
        q[3] = (RF_HA_KIND_SLIDER << 4) | RF_HA_KIND_BUTTON;
        put_fields(q, (const uint8_t[]){ RF_HA_FIELD_HUE, RF_HA_FIELD_VOLUME }, 2); /* a colour is a slider's field */
        hub_frame(RF_MSG_HA_DEVICE, q);
        assert(remote_ha_kind(1, 25) == RF_HA_KIND_SLIDER && remote_ha_field(1, 25) == RF_HA_FIELD_VOLUME &&
               remote_ha_value(1, 24) == -1 && remote_ha_kind(1, 1) == RF_HA_KIND_SLIDER);
        assert(!remote_ha_sendable(1, 26));
        assert(remote_ha_value(1, 25) == 200);
        puts("PASS: RF_MSG_HA_DEVICE goes on from its first index");
    }

    /* the bridge away */
    uint8_t p[25] = {0};
    hub_frame(RF_MSG_HA_BRIDGE, p);
    assert(count_of(RF_MSG_ACK) == 1 && g_ha_bridge == 0 && remote_ha_away());
    render_whole_page();
    li = drawn(LONG_LABEL);
    assert(li >= 0 && s_drawn_col[li] == RGB_TEXT_MUTED);
    s_sent_count = 0;
    device_browser_activate(0);
    device_browser_activate(5);
    assert(count_of(RF_MSG_HA_VALUE) == 0 && count_of(RF_MSG_DEVICE_CMD_INDEX) == 0);
    assert(strcmp(g_notice_msg, tr(STR_HA_AWAY)) == 0);
    puts("PASS: RF_MSG_HA_BRIDGE 0 greys the commands, nothing is sent, the notice says why");

    p[0] = 1;
    hub_frame(RF_MSG_HA_BRIDGE, p);
    assert(g_ha_bridge == 1);
    show_notice(NULL, 0);
    s_sent_count = 0;
    device_browser_activate(0);
    v = last_of(RF_MSG_HA_VALUE);
    assert(v);
    hub_ack(v, RF_HA_VALUE_NO_BRIDGE);
    /* the greying waits for RF_MSG_HA_BRIDGE: the Hub answers 3 also before it knows the bridge */
    assert(g_ha_bridge == 1 && strcmp(g_notice_msg, tr(STR_HA_AWAY)) == 0);
    puts("PASS: an ACK with status 3 says the bridge is away");

    /* the device list: the other devices, then one Home Assistant row; in it the groups by
       domain (the default) and the switch to areas; in a group its devices (#351) */
    hub_frame(RF_MSG_HA_BRIDGE, (uint8_t[25]){1});
    g_current_view = VIEW_DEVICE_BROWSER;
    g_browse_dev = -1;
    g_browse_ha = 0;
    g_browse_sel = 0;
    g_ha_group_by_area = false;
    assert(browser_item_count() == 2 && device_list_count() == 2);
    s_drawn_count = 0;
    render_device_browser_view();
    assert(drawn("TV") >= 0 && drawn(tr(STR_HOME_ASSISTANT)) >= 0 && drawn("Lamp") < 0);
    device_browser_activate(1);
    assert(g_browse_ha == 1 && g_browse_dev < 0 && browser_item_count() == 2 && device_browser_in_sub());
    s_drawn_count = 0;
    render_device_browser_view();
    assert(drawn("Light") >= 0 && drawn(tr(STR_HA_BY_AREA)) >= 0);
    device_browser_activate(0);
    assert(g_browse_ha == 2 && browser_item_count() == 1);
    s_drawn_count = 0;
    render_device_browser_view();
    assert(drawn("Lamp") >= 0 && drawn("TV") < 0);
    device_browser_activate(0);
    assert(g_browse_dev == 1 && g_browse_ha == 2);
    /* a swipe back shows the page Back goes to, and leaves this one as it is, also while it draws:
     * the key repeat thread reads the device of a held key */
    s_drawn_count = 0;
    s_watch_dev = 1;
    s_watch_ha = 2;
    render_adjacent_page(VIEW_DEVICE_BROWSER);
    s_watch_dev = -2;
    assert(drawn("Lamp") >= 0 && drawn("Light") >= 0 && drawn("TV") < 0);
    assert(g_browse_dev == 1 && g_browse_ha == 2 && g_browse_sel == 0);
    g_browse_dev = -1;
    s_drawn_count = 0;
    render_adjacent_page(VIEW_DEVICE_BROWSER);
    assert(drawn("Light") >= 0 && drawn(tr(STR_HA_BY_AREA)) >= 0 && drawn("Lamp") < 0 && g_browse_ha == 2);
    g_browse_ha = 1;
    s_drawn_count = 0;
    render_adjacent_page(VIEW_DEVICE_BROWSER);
    assert(drawn("TV") >= 0 && drawn(tr(STR_HOME_ASSISTANT)) >= 0 && drawn("Light") < 0 && g_browse_ha == 1);
    g_browse_ha = 2;
    g_browse_dev = 1;
    device_browser_back();
    assert(g_browse_dev < 0 && g_browse_ha == 2 && g_browse_sel == 0);
    device_browser_back();
    assert(g_browse_ha == 1 && g_browse_sel == 0);
    device_browser_activate(1); /* the switch: by area, saved */
    assert(g_ha_group_by_area && g_browse_ha == 1);
    s_drawn_count = 0;
    render_device_browser_view();
    assert(drawn(AREA) >= 0 && drawn(tr(STR_HA_BY_DOMAIN)) >= 0);
    device_browser_back();
    assert(g_browse_ha == 0 && g_browse_sel == 1 && !device_browser_in_sub());
    puts("PASS: the device list's Home Assistant row, its groups by domain or area, and back");

    /* a push took away the group shown, then every Home Assistant device */
    g_browse_ha = 2;
    g_browse_ha_group = 3;
    g_browse_sel = 1;
    g_is_syncing_config = true;
    render_device_browser_view();
    assert(g_browse_ha == 2); /* the tables of a push under way are not looked at */
    g_is_syncing_config = false;
    render_device_browser_view();
    assert(g_browse_ha == 1 && g_browse_sel == 0);
    remote_ha_clear();
    s_drawn_count = 0;
    render_device_browser_view();
    assert(g_browse_ha == 0 && !device_browser_in_sub() && drawn("TV") >= 0);
    push();
    g_rf_fd = 42;
    g_browse_ha_group = 0;
    puts("PASS: a level whose devices are gone goes back to one that has some");

    /* a finger pulls a long list past its top: no row before the first (AddressSanitizer) */
    g_ha_group_by_area = false;
    for (int one_group = 0; one_group < 2; one_group++) {
        push_many(12, one_group);
        g_browse_dev = -1;
        g_browse_ha = 1 + one_group;
        g_browse_ha_group = g_browse_sel = 0;
        list_scroll_to(0);
        list_scroll_set_drag(60);
        assert(list_scroll_offset() == -60);
        s_drawn_count = 0;
        render_device_browser_view();
        assert(drawn(one_group ? "Dev 0" : "G0") >= 0);
        list_scroll_cancel();
        list_scroll_to(0);
    }
    push();
    g_rf_fd = 42;
    g_browse_ha = g_browse_ha_group = 0;
    puts("PASS: the Home Assistant lists pulled past their top draw their own rows only");

    /* RF_MSG_HA_STATE: the device's power, for its icon; nothing of a device not available */
    hub_state(1, 1, 71, RF_HA_LEVEL_NONE, 2, RF_HA_INPUT_NONE);
    assert(remote_ha_power(1) == 1 && remote_ha_value(1, 1) == 71 && remote_ha_value(1, 0) == -1);
    g_browse_dev = 1;
    g_browse_ha = 2;
    s_drawn_count = 0;
    render_device_browser_view();
    assert(drawn("7%") >= 0);
    hub_state(1, 2, 500, RF_HA_LEVEL_NONE, 2, RF_HA_INPUT_NONE); /* a cover: power not known, a position */
    assert(remote_ha_power(1) == -1 && remote_ha_value(1, 1) == 500);
    hub_state(0, 1, 500, 300, 1, 1); /* not available */
    assert(remote_ha_power(1) == -1 && remote_ha_value(1, 1) == -1 && remote_ha_value(1, 4) == -1 &&
           remote_ha_value(1, 2) == -1 && remote_ha_flag(1, 0) == -1 && remote_ha_flag(1, 5) == -1);
    hub_frame(RF_MSG_HA_STATE, (uint8_t[25]){'9', 0, 0, 0, 1, 1, 10, 0}); /* not a device here */
    assert(count_of(RF_MSG_ACK) == 1 && remote_ha_power(1) == -1);
    hub_state(1, 0, RF_HA_LEVEL_NONE, RF_HA_LEVEL_NONE, 2, RF_HA_INPUT_NONE);
    assert(remote_ha_power(1) == 0);
    g_browse_dev = -1;
    puts("PASS: RF_MSG_HA_STATE sets the slider to the level and the device's power");

    /* the left edge is the page's (Back), and the knob at 0 % is beyond it; one drag adds at most 30 % to a
     * volume, and nothing is sent for one that is not known */
    push();
    g_rf_fd = 42;
    hub_frame(RF_MSG_HA_BRIDGE, (uint8_t[25]){1});
    hub_state(1, 1, 300, 200, 0, 1);
    render_page();
    assert(drag(0, 39, 200) == -1 && drag(2, 30, 200) == -1 && s_sent_count == 0);
    assert(drag(0, 40, 90) == 1 && value_of(last_of(RF_MSG_HA_VALUE)) == 300 + MOVED(50));
    hub_ack(last_of(RF_MSG_HA_VALUE), RF_HA_VALUE_SENT);
    assert(drag(2, 60, 230) == 1 && value_of(last_of(RF_MSG_HA_VALUE)) == 500);
    hub_ack(last_of(RF_MSG_HA_VALUE), RF_HA_VALUE_SENT);
    assert(drag(2, 230, 60) == 1 && value_of(last_of(RF_MSG_HA_VALUE)) == 0); /* down: no limit */
    hub_ack(last_of(RF_MSG_HA_VALUE), RF_HA_VALUE_SENT);
    remote_ha_tick(get_monotonic_ms() + 7000);
    hub_state(1, 0, RF_HA_LEVEL_NONE, RF_HA_LEVEL_NONE, 0, 1); /* off: 0 %, its knob at the edge */
    for (int x = 0; x < 40; x++) assert(drag(0, x, x + 150) == -1 && s_sent_count == 0);
    for (int x = TRACK_X - 14; x < TRACK_X + 14; x++) { /* any point of the knob takes the slider */
        ha_slider_touch_down(x, row_y(0));
        assert(ha_slider_touch_move(x + 40, row_y(0)));
        ha_slider_touch_cancel();
    }
    assert(drag(0, TRACK_X, TRACK_X + 40) == 1 && value_of(last_of(RF_MSG_HA_VALUE)) == MOVED(40));
    hub_ack(last_of(RF_MSG_HA_VALUE), RF_HA_VALUE_SENT);
    assert(drag(2, 60, 200) == 0); /* the slider's, but no value */
    remote_ha_tick(get_monotonic_ms() + 7000);
    hub_state(1, 1, 300, 200, 0, 1);
    assert(drag(1, 100, 150) == 1 && value_of(last_of(RF_MSG_HA_VALUE)) == 300 + MOVED(50)); /* the card's lower half */
    hub_ack(last_of(RF_MSG_HA_VALUE), RF_HA_VALUE_SENT);
    remote_ha_tick(get_monotonic_ms() + 7000);
    puts("PASS: a drag from the left edge is the page's, a volume goes up by at most 30 % a drag");

    /* a slider's value comes back rounded: that ends the wait too; a select's is exact */
    show_notice(NULL, 0);
    assert(remote_ha_send_value(1, 1, "Brightness", RF_HA_KIND_SLIDER, 500));
    hub_state(1, 1, 502, 200, 0, 1);
    for (int k = 1; k <= 5; k++) remote_ha_tick(get_monotonic_ms() + 400 * (uint64_t)k);
    assert(!g_notice_msg[0] && remote_ha_value(1, 1) == 502);
    assert(remote_ha_send_value(1, 1, "Brightness", RF_HA_KIND_SLIDER, 750));
    hub_ack(last_of(RF_MSG_HA_VALUE), RF_HA_VALUE_SENT);
    hub_state(1, 1, 738, 200, 0, 1); /* too far off: another value */
    assert(remote_ha_value(1, 1) == 750);
    hub_state(1, 1, 749, 200, 0, 1);
    hub_state(1, 1, 300, 200, 0, 1);
    assert(remote_ha_value(1, 1) == 300);
    assert(remote_ha_send_value(1, 1, "Brightness", RF_HA_KIND_SLIDER, 5));
    hub_ack(last_of(RF_MSG_HA_VALUE), RF_HA_VALUE_SENT);
    hub_state(1, 1, RF_HA_LEVEL_NONE, 200, 0, 1); /* not known is not close to 0 */
    assert(remote_ha_value(1, 1) == 5);
    assert(remote_ha_send_value(1, 2, "Source", RF_HA_KIND_SELECT, 2));
    hub_ack(last_of(RF_MSG_HA_VALUE), RF_HA_VALUE_SENT);
    hub_state(1, 1, 300, 200, 0, 1);
    assert(remote_ha_value(1, 2) == 2);
    remote_ha_tick(get_monotonic_ms() + 7000);
    puts("PASS: a slider's value a little off is the one sent, a select's is exact");

    /* a refused value that took the place of one still waiting: back to the one before both */
    hub_state(1, 1, RF_HA_LEVEL_NONE, 200, 0, 1);
    assert(remote_ha_send_value(1, 1, "Brightness", RF_HA_KIND_SLIDER, 300));
    hub_ack(last_of(RF_MSG_HA_VALUE), RF_HA_VALUE_SENT);
    remote_ha_tick(get_monotonic_ms() + 7000);
    assert(remote_ha_send_value(1, 1, "Brightness", RF_HA_KIND_SLIDER, 400));
    assert(remote_ha_send_value(1, 1, "Brightness", RF_HA_KIND_SLIDER, 600));
    hub_ack(last_of(RF_MSG_HA_VALUE), RF_HA_VALUE_NO_COMMAND);
    assert(remote_ha_value(1, 1) == -1 && remote_ha_key_base(1, 1) == 300);
    puts("PASS: a refused value goes back past the one it replaced");

    /* Confirm (RF_MSG_DEVICE_CMD_ICONS): the first press asks on the row, the second one sends */
    hub_state(1, 1, 300, 200, 0, 1);
    for (uint8_t i = 0; i < 6; i++) cmd_flags(i, 0, RF_BTN_FLAG_CONFIRM);
    const char *ask = tr(STR_CONFIRM_QUESTION);
    render_page();
    s_sent_count = 0;
    device_browser_activate(0); /* a key on the slider */
    render_page();
    int at = drawn(ask), pct = drawn("55%"); /* with the value it is about */
    assert(s_sent_count == 0 && at >= 0 && s_drawn_col[at] == RGB_YELLOW && pct >= 0 && s_drawn_col[pct] == RGB_YELLOW);
    device_browser_activate(0);
    assert(count_of(RF_MSG_HA_VALUE) == 1 && value_of(last_of(RF_MSG_HA_VALUE)) == 550);
    hub_ack(last_of(RF_MSG_HA_VALUE), RF_HA_VALUE_SENT);
    remote_ha_tick(get_monotonic_ms() + 7000);
    assert(drag(0, 100, 140) == 0); /* a drag asks with its value, a tap or OK sends that one */
    device_browser_activate_at(0, 100);
    assert(count_of(RF_MSG_HA_VALUE) == 1 && value_of(last_of(RF_MSG_HA_VALUE)) == 300 + MOVED(40));
    hub_ack(last_of(RF_MSG_HA_VALUE), RF_HA_VALUE_SENT);
    remote_ha_tick(get_monotonic_ms() + 7000);
    assert(drag(0, 100, 140) == 0 && device_browser_ok_confirm() && value_of(last_of(RF_MSG_HA_VALUE)) == 300 + MOVED(40));
    hub_ack(last_of(RF_MSG_HA_VALUE), RF_HA_VALUE_SENT);
    remote_ha_tick(get_monotonic_ms() + 7000);
    assert(drag(0, 100, 140) == 0);
    g_confirm_pending_btn_deadline_ms = 0; /* 4 s later: a tap sends nothing */
    device_browser_activate_at(0, 100);
    assert(count_of(RF_MSG_HA_VALUE) == 0);
    g_confirm_pending_btn_ctype = 0;
    assert(drag(0, 100, 140) == 0); /* the row shows that value: another drag goes on from there */
    assert(drag(0, 100, 120) == 1 && value_of(last_of(RF_MSG_HA_VALUE)) == 300 + MOVED(40) + MOVED(20));
    hub_ack(last_of(RF_MSG_HA_VALUE), RF_HA_VALUE_SENT);
    remote_ha_tick(get_monotonic_ms() + 7000);
    cmd_flags(4, 0, 0); /* the volume without Confirm: its value drops the question on the brightness */
    assert(drag(0, 100, 140) == 0);
    assert(drag(2, 100, 130) == 1 && value_of(last_of(RF_MSG_HA_VALUE)) == 200 + MOVED(30));
    hub_ack(last_of(RF_MSG_HA_VALUE), RF_HA_VALUE_SENT);
    s_sent_count = 0;
    assert(!device_browser_ok_confirm() && s_sent_count == 0);
    remote_ha_tick(get_monotonic_ms() + 7000);
    cmd_flags(4, 0, RF_BTN_FLAG_CONFIRM);
    s_sent_count = 0;
    device_browser_activate_at(4, 100); /* the switch */
    render_page();
    assert(s_sent_count == 0 && drawn(ask) >= 0);
    device_browser_activate_at(4, 100);
    assert(count_of(RF_MSG_DEVICE_CMD_INDEX) == 1);
    s_sent_count = 0;
    device_browser_activate(5); /* a key on the select: the next option */
    assert(count_of(RF_MSG_HA_VALUE) == 0);
    device_browser_activate(5);
    assert(count_of(RF_MSG_HA_VALUE) == 1 && last_of(RF_MSG_HA_VALUE)->payload[6] == 2);
    hub_ack(last_of(RF_MSG_HA_VALUE), RF_HA_VALUE_SENT);
    remote_ha_tick(get_monotonic_ms() + 7000);
    s_sent_count = 0;
    device_browser_activate_at(5, 100); /* a tap opens the options, a tap on one asks */
    assert(browser_options_cmd() == 2 && g_confirm_pending_btn_ctype == 0);
    device_browser_activate_at(0, 100);
    s_drawn_count = 0;
    render_device_browser_view();
    assert(s_sent_count == 0 && browser_options_cmd() == 2 && drawn(ask) >= 0);
    device_browser_activate_at(2, 100); /* another option asks for itself */
    assert(s_sent_count == 0 && device_browser_ok_confirm());
    assert(count_of(RF_MSG_HA_VALUE) == 1 && last_of(RF_MSG_HA_VALUE)->payload[6] == 2 && browser_options_cmd() == -1);
    hub_ack(last_of(RF_MSG_HA_VALUE), RF_HA_VALUE_SENT);
    remote_ha_tick(get_monotonic_ms() + 7000);
    puts("PASS: Confirm asks on a slider, a switch, a select and its options before anything is sent");

    /* the bridge away: a button held sends nothing, the devices are grey in their group */
    for (uint8_t i = 0; i < 6; i++) cmd_flags(i, 0, 0);
    for (int away = 0; away < 2; away++) {
        hub_frame(RF_MSG_HA_BRIDGE, (uint8_t[25]){!away});
        render_page();
        int y = row_y(4);
        s_sent_count = 0;
        screen_btn_touch_down(FB_WIDTH / 2, y, 1000);
        screen_btn_touch_tick(2000);
        screen_btn_touch_up();
        assert((count_of(RF_MSG_DEVICE_CMD_INDEX) > 0) == !away);
        g_browse_dev = -1;
        g_browse_ha = 2;
        g_browse_ha_group = 0;
        s_drawn_count = 0;
        render_device_browser_view();
        assert(drawn("Lamp") >= 0 && s_drawn_col[drawn("Lamp")] == (away ? RGB_TEXT_MUTED : RGB_WHITE));
    }
    hub_frame(RF_MSG_HA_BRIDGE, (uint8_t[25]){1});
    puts("PASS: with the bridge away a held button sends nothing, the devices are grey");

    /* the keys bring a slider's whole card into view, its lower half too */
    {
        uint8_t q[25] = {0};
        q[0] = 1; q[2] = 7;
        for (int i = 0; i < 7; i++) q[3 + i / 2] |= (uint8_t)(RF_HA_KIND_SLIDER << (i % 2 ? 4 : 0));
        hub_frame(RF_MSG_HA_DEVICE, q);
        g_is_syncing_config = false;
        render_page();
        list_scroll_to(0);
        list_geom_t cg;
        assert(list_geometry(&cg));
        int k = 0;
        while ((k + 2) * cg.row_pitch - LIST_ROW_GAP <= cg.view_h) k += 2; /* the first card cut off */
        g_browse_sel = k - 2;
        device_browser_move(1);
        assert(g_browse_sel == k);
        list_scroll_reveal(1000);
        list_scroll_tick(9000);
        int top = k * cg.row_pitch - list_scroll_offset();
        assert(top >= 0 && top + 2 * cg.row_pitch - LIST_ROW_GAP <= cg.view_h);
        push();
        g_rf_fd = 42;
    }
    puts("PASS: a slider selected with the keys is shown whole");

    /* Back from every level: the Back key, Prev Tab, the heading and the swipe; not a swipe left */
    g_touch_enabled = g_cap_buttons_enabled = true;
    g_screen_on = true;
    for (int way = 0; way < 4; way++) {
        render_page();
        g_browse_ha = 2;
        g_browse_ha_group = 0;
        for (int left = 3; left > 0; left--) {
            assert((g_browse_dev >= 0 ? 3 : g_browse_ha) == left);
            touch(200, 200, 60, 200); /* right to left: stays */
            assert((g_browse_dev >= 0 ? 3 : g_browse_ha) == left && g_current_view == VIEW_DEVICE_BROWSER);
            static uint16_t behind[FB_WIDTH * FB_HEIGHT];
            const int top = UI_CONTENT_Y * FB_WIDTH;
            if (way == 3) { /* only a swipe to the right moves the page: the one it lands on is behind it */
                transition_reset();
                transition_prepare(screen_place());
                s_animate = g_touch_is_down = true;
                assert(!transition_drag(-60) && transition_drag(60));
                transition_drag(0);
                s_animate = g_touch_is_down = false;
                render_adjacent_page(device_browser_parent());
                memcpy(behind, g_backbuffer, sizeof(behind));
            }
            g_touch_enabled = way >= 2; /* the keys act on the screen when touch does not */
            if (way == 0) handle_navigation_key(158, 1);
            else if (way == 1) handle_navigation_key(202, 1);
            else if (way == 2) touch(60, UI_CONTENT_Y + 8, 60, UI_CONTENT_Y + 8);
            else touch(60, 200, 200, 200);
            g_touch_enabled = true;
            assert(g_current_view == VIEW_DEVICE_BROWSER);
            if (way == 3) {
                transition_reset();
                render_frame();
                assert(memcmp(behind + top, g_backbuffer + top, sizeof(behind) - (size_t)top * 2) == 0);
            }
        }
        assert(g_browse_ha == 0 && !device_browser_in_sub());
    }
    puts("PASS: Back, Prev Tab, the heading and a swipe go up one level, a swipe left stays");

    /* the choice by type or by area is kept over a restart */
    for (int area = 1; area >= 0; area--) {
        g_ha_group_by_area = area;
        save_settings_conf();
        g_ha_group_by_area = !area;
        load_settings_conf();
        assert(g_ha_group_by_area == (area != 0));
    }
    puts("PASS: the grouping is kept in the settings file");

    /* the switch stays selected when the groups become fewer or more */
    push_many(4, false);
    g_browse_dev = -1;
    g_browse_ha = 1;
    g_browse_sel = 4;
    device_browser_activate(4);
    assert(g_ha_group_by_area && browser_item_count() == 2 && g_browse_sel == 1);
    g_ha_group_by_area = false; /* a restart: the switch itself saved the choice */
    load_settings_conf();
    assert(g_ha_group_by_area);
    device_browser_activate(1);
    assert(!g_ha_group_by_area && browser_item_count() == 5 && g_browse_sel == 4 && g_browse_ha == 1);
    g_ha_group_by_area = true;
    load_settings_conf();
    assert(!g_ha_group_by_area);
    puts("PASS: the grouping switch stays selected and saves the choice");

    /* a push moves the open group's place, then takes it away */
    device_browser_activate(1);
    s_drawn_count = 0;
    render_device_browser_view();
    assert(g_browse_ha == 2 && drawn("G1") >= 0 && drawn("Dev 1") >= 0);
    s_group_from = 1; /* Dev 0 is g1 now */
    push_many(4, false);
    s_drawn_count = 0;
    render_device_browser_view();
    assert(g_browse_ha == 2 && drawn("G1") >= 0 && drawn("Dev 0") >= 0 && drawn("Dev 1") < 0);
    device_browser_back();
    assert(g_browse_ha == 1 && g_browse_sel == 0);
    device_browser_activate(0);
    device_browser_activate(0); /* in its device: the same after a push */
    assert(g_browse_dev == 0);
    s_group_from = 0;
    push_many(4, false);
    render_device_browser_view();
    device_browser_back();
    s_drawn_count = 0;
    render_device_browser_view();
    assert(g_browse_ha == 2 && drawn("G1") >= 0 && drawn("Dev 1") >= 0);
    push_many(1, false); /* g0 only */
    s_drawn_count = 0;
    render_device_browser_view();
    assert(g_browse_ha == 1 && g_browse_sel == 0 && drawn("G0") >= 0);
    push();
    g_rf_fd = 42;
    g_browse_dev = -1;
    g_browse_ha = g_browse_ha_group = 0;
    puts("PASS: the open group stays the same one after a push");

    {
        char ipath[128], plain[128];
        assert(!resolve_ha_type_icon(NULL, ipath, sizeof(ipath)) && !resolve_ha_type_icon("climate", ipath, sizeof(ipath)));
        /* a device with an icon of its own keeps it; one without and no group: the name's */
        assert(resolve_device_icon(0, NULL, "Living TV", "77", plain, sizeof(plain)));
        assert(resolve_device_icon_ha(0, NULL, "Living TV", "77", NULL, ipath, sizeof(ipath)) && strcmp(ipath, plain) == 0);
        assert(resolve_device_icon_ha(0, NULL, "Living TV", "77", "climate", ipath, sizeof(ipath)) && strcmp(ipath, plain) == 0);
        if (resolve_ha_type_icon("cover", plain, sizeof(plain)))
            assert(resolve_device_icon_ha(0, NULL, "Living TV", "77", "cover", ipath, sizeof(ipath)) && strcmp(ipath, plain) == 0);
        puts("PASS: a Home Assistant device without an icon gets its kind's, other groups the name's");

        /* icons chosen on the Hub (RF_MSG_HA_BRIDGE payload[1..16]): the row's (0x8001) and the
           covers' (0x8002), custom images the Hub sent before */
        char root[] = "/tmp/hng_ha_icons.XXXXXX";
        assert(mkdtemp(root));
        char dir[256], file[256];
        snprintf(dir, sizeof(dir), "%s/data", root); assert(mkdir(dir, 0755) == 0);
        snprintf(dir, sizeof(dir), "%s/data/assets", root); assert(mkdir(dir, 0755) == 0);
        snprintf(dir, sizeof(dir), "%s/data/assets/custom", root); assert(mkdir(dir, 0755) == 0);
        for (int k = 32769; k <= 32770; k++) {
            snprintf(file, sizeof(file), "%s/%d.png", dir, k);
            FILE *fp = fopen(file, "w");
            assert(fp);
            fclose(fp);
        }
        const char *old_root = g_fs_root;
        g_fs_root = root;
        uint8_t b[25] = {1, 0x01, 0x80};
        b[1 + 2 * 4] = 0x02; /* ha_cover */
        b[2 + 2 * 4] = 0x80;
        hub_frame(RF_MSG_HA_BRIDGE, b);
        assert(remote_ha_icon(0) == 0x8001 && remote_ha_icon(4) == 0x8002 && remote_ha_icon(1) == 0);
        assert(resolve_ha_type_icon("cover", ipath, sizeof(ipath)) &&
               strcmp(ipath, "/data/assets/custom/32770.png") == 0);
        /* a device that is off: its icon faded; a command's own icon, before its name or alone */
        b[1 + 2 * 1] = 0x01; /* ha_light */
        b[2 + 2 * 1] = 0x80;
        hub_frame(RF_MSG_HA_BRIDGE, b);
        map_icon_type_to_str(0, g_rf_devices[1].name, g_rf_devices[1].icon, sizeof(g_rf_devices[1].icon)); /* no icon of its own */
        for (int power = 0; power < 2; power++) {
            hub_state(1, power, RF_HA_LEVEL_NONE, 200, 0, 1);
            g_browse_dev = -1;
            g_browse_ha = 2;
            g_browse_ha_group = 0;
            render_device_browser_view();
            assert(strcmp(s_blit, "/data/assets/custom/32769.png") == 0 && s_blit_faded == !power);
        }
        for (int only = 0; only < 2; only++) {
            cmd_flags(0, 0x8002, only ? RF_BTN_FLAG_ICON_ONLY : 0);
            s_blit[0] = '\0';
            render_page();
            assert(strcmp(s_blit, "/data/assets/custom/32770.png") == 0);
            bool named = false;
            for (int k = 0; k < s_drawn_count; k++) named |= strncmp(s_drawn[k], "Toggle", 6) == 0;
            assert(named == !only);
        }
        b[0] = 0; /* the bridge away: the name alone */
        hub_frame(RF_MSG_HA_BRIDGE, b);
        s_blit[0] = '\0';
        render_page();
        assert(remote_ha_away() && strcmp(s_blit, "/data/assets/custom/32770.png") != 0);
        bool alone = false;
        for (int k = 0; k < s_drawn_count; k++) alone |= strncmp(s_drawn[k], "Toggle", 6) == 0;
        assert(alone);
        b[0] = 1;
        hub_frame(RF_MSG_HA_BRIDGE, b);
        cmd_flags(0, 0, 0);
        g_browse_dev = -1;
        g_browse_ha = 0;
        /* the icon key a remote makes from the name when the Hub sent no type is not the device's own */
        char key[sizeof(g_rf_devices[0].icon)];
        map_icon_type_to_str(0, "Roleta Bucatarie Mare Living", key, sizeof(key));
        assert(resolve_device_icon_ha(0, key, "Roleta Bucatarie Mare Living", "77", "cover", ipath, sizeof(ipath)) &&
               strcmp(ipath, "/data/assets/custom/32770.png") == 0);
        /* nor is the one made from the first part of a long name, before the rest of it came */
        {
            rf_device_t kept = g_rf_devices[5];
            int kept_count = g_rf_device_count;
            uint8_t d[25] = {5, 6, 0, '2', '4'}, tail[25] = {1, 5, 16};
            memcpy(&d[7], "Rulou Balcon Dre", 16);
            memcpy(&tail[3], "apta", 4);
            hub_frame(RF_MSG_DEVICE_LIST_CHUNK, d);
            hub_frame(RF_MSG_NAME_TAIL_CHUNK, tail);
            assert(strcmp(g_rf_devices[5].name, "Rulou Balcon Dreapta") == 0);
            assert(resolve_device_icon_ha(g_rf_devices[5].icon_id, g_rf_devices[5].icon, g_rf_devices[5].name,
                                          g_rf_devices[5].id, "cover", ipath, sizeof(ipath)) &&
                   strcmp(ipath, "/data/assets/custom/32770.png") == 0);
            g_rf_devices[5] = kept;
            g_rf_device_count = kept_count;
        }
        /* a type the Hub sent is (its keyword), and so is an icon id */
        assert(resolve_device_icon_ha(0, "music", "Roleta", "77", "cover", ipath, sizeof(ipath)) &&
               strcmp(ipath, "/data/assets/custom/32770.png") != 0);
        /* none chosen: the remote's own again */
        hub_frame(RF_MSG_HA_BRIDGE, (uint8_t[25]){1});
        assert(remote_ha_icon(0) == 0 && remote_ha_icon(4) == 0);
        assert(!resolve_ha_type_icon("cover", ipath, sizeof(ipath)) ||
               strcmp(ipath, "/data/assets/custom/32770.png") != 0);
        g_fs_root = old_root;
        for (int k = 32769; k <= 32770; k++) {
            snprintf(file, sizeof(file), "%s/%d.png", dir, k);
            unlink(file);
        }
        snprintf(dir, sizeof(dir), "%s/data/assets/custom", root); rmdir(dir);
        snprintf(dir, sizeof(dir), "%s/data/assets", root); rmdir(dir);
        snprintf(dir, sizeof(dir), "%s/data", root); rmdir(dir);
        rmdir(root);
        puts("PASS: icons chosen on the Hub win, a name's guess is not a device's own icon");
    }

    /* CONFIG_END clear empties the tables */
    memset(p, 0, sizeof(p));
    p[1] = 10;
    hub_frame(RF_MSG_CONFIG_END, p);
    assert(!remote_ha_is_device(1) && remote_ha_label(1, 3) == NULL && remote_ha_option_count(1, 2) == 0);
    assert(remote_ha_power(1) == -1);
    puts("PASS: CONFIG_END clear empties the Home Assistant tables");

    test_light_color();
    test_climate();
    test_own_order();

    free(g_fb_mem);
    puts("PASS: test_remote_ha");
    return 0;
}
