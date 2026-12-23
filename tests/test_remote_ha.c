/* The remote's side of Home Assistant devices (docs/HARMONY_RF_PROTOCOL.md 5.3), on the real
 * remote_ui sources with rf_send_frame wrapped:
 * - VERSION_REPORT carries RF_CAP_HA_DEVICES in payload[7], beside RF_CAP9_DEVICE_ICONS in payload[9];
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
    p[0] = 1; p[2] = 7;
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

/* n Home Assistant devices, each in a group of its own or all in one */
static void push_many(int n, bool one_group) {
    uint8_t p[25] = {0};
    p[1] = 9; p[2] = 40;
    hub_frame(RF_MSG_CONFIG_END, p);
    for (int i = 0; i < n; i++) {
        char name[17], group[8];
        snprintf(name, sizeof(name), "Dev %d", i);
        snprintf(group, sizeof(group), "g%d", one_group ? 0 : i);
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
    assert(out[5] == RF_MSG_VERSION_REPORT && out[7 + 7] == ((RF_CAP_HA_DEVICES | RF_CAP_NAV_KEYS) >> 16) && out[7 + 8] == 0 &&
           out[7 + 9] == RF_CAP9_DEVICE_ICONS);
    puts("PASS: VERSION_REPORT carries RF_CAP_HA_DEVICES in payload[7], RF_CAP9_DEVICE_ICONS in payload[9]");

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
    int width = FB_WIDTH - 2 * 8;
    device_browser_activate_at(0, 8 + 12 + (width - 24) * 3 / 4); /* a tap on the track */
    device_browser_activate_at(1, 40); /* a tap on the slider card's lower half */
    assert(g_browse_sel == 0);         /* the card is selected, for the keys */
    assert(count_of(RF_MSG_HA_VALUE) == 0 && count_of(RF_MSG_DEVICE_CMD_INDEX) == 0);
    device_browser_activate(0); /* a key with no value known or sent: nothing, not 0 */
    assert(count_of(RF_MSG_HA_VALUE) == 0);
    int ry = -1;
    for (int y = UI_CONTENT_Y; y < FB_HEIGHT && ry < 0; y++)
        if (list_item_at(FB_WIDTH / 2, y) == 0) ry = y;
    assert(ry >= 0);
    ha_slider_touch_down(60, ry); /* a drag with no value known: the point under the finger */
    assert(ha_slider_touch_move(8 + 12, ry) && ha_slider_touch_up(8 + 12));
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
    int quarter = (width - 24) / 4;
    ha_slider_touch_down(140, ry); /* far from the knob, which is at a quarter */
    assert(!ha_slider_touch_move(141, ry)); /* still a tap */
    assert(ha_slider_touch_move(180, ry + 4) && ha_slider_touch_move(140 + quarter, ry + 6));
    assert(count_of(RF_MSG_HA_VALUE) == 0);
    render_page();
    assert(drawn("Brightness  50%") >= 0); /* a quarter more, no jump to the finger */
    assert(ha_slider_touch_up(140 + quarter));
    v = last_of(RF_MSG_HA_VALUE);
    assert(count_of(RF_MSG_HA_VALUE) == 1 && v && v->payload[4] == 1);
    unsigned val = v->payload[6] | (v->payload[7] << 8);
    assert(val >= 490 && val <= 510);
    render_page();
    assert(drawn("Brightness  50%") >= 0); /* the value beside the label */
    ha_slider_touch_down(40, ry);
    assert(!ha_slider_touch_move(44, ry + 40) && !ha_slider_touch_move(120, ry + 40)); /* the list's */
    assert(!ha_slider_touch_up(120));
    ha_slider_touch_down(FB_WIDTH / 2, UI_CONTENT_Y); /* not a slider row: nothing */
    assert(!ha_slider_touch_move(FB_WIDTH - 10, UI_CONTENT_Y) && !ha_slider_touch_up(FB_WIDTH - 10));
    assert(count_of(RF_MSG_HA_VALUE) == 1);
    ha_slider_touch_down(200, ry); /* past an end it stays there */
    assert(ha_slider_touch_move(20, ry));
    render_page();
    assert(drawn("Brightness  0%") >= 0);
    ha_slider_touch_cancel();
    ha_slider_touch_down(40, ry);
    assert(ha_slider_touch_move(230, ry));
    render_page();
    assert(drawn("Brightness  100%") >= 0);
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
    assert(ha_slider_touch_move(120, ry) && ha_slider_touch_up(120) && count_of(RF_MSG_HA_VALUE) == 1);
    puts("PASS: a drag sends to the device it began on or not at all");

    /* the screen went off under the finger, which lifted then: the slider shows its state again */
    render_page();
    ha_slider_touch_down(40, ry);
    assert(drawn("Brightness  50%") >= 0 && ha_slider_touch_move(40 + quarter, ry));
    render_page();
    assert(drawn("Brightness  75%") >= 0);
    snprintf(g_rf_devices[1].id, sizeof(g_rf_devices[1].id), "7"); /* another device's page */
    render_page();
    assert(drawn("Brightness  75%") < 0);
    g_rf_devices[1] = lamp;
    s_sent_count = 0;
    ha_slider_touch_cancel();
    render_page();
    assert(drawn("Brightness  75%") < 0 && !ha_slider_touch_up(200) && s_sent_count == 0);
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
    assert(drawn("Source: HDMI 2") >= 0 && drawn("Volume  20%") >= 0 && drawn("Brightness  30%") >= 0);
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
    assert(drawn("Source") >= 0 && drawn("HDMI 1") >= 0 && drawn("HDMI 2") >= 0 && drawn("Brightness  30%") < 0);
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
        put_fields(q, (const uint8_t[]){ 7, RF_HA_FIELD_VOLUME }, 2); /* 7: not a field this remote knows */
        hub_frame(RF_MSG_HA_DEVICE, q);
        assert(remote_ha_kind(1, 25) == RF_HA_KIND_SLIDER && remote_ha_field(1, 25) == RF_HA_FIELD_VOLUME &&
               remote_ha_field(1, 24) == RF_HA_FIELD_NONE && remote_ha_kind(1, 1) == RF_HA_KIND_SLIDER);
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
    assert(drawn("Brightness  7%") >= 0);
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

    free(g_fb_mem);
    puts("PASS: test_remote_ha");
    return 0;
}
