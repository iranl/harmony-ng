/* View mode of remote plugin apps (docs/REMOTE_PLUGINS.md "Views"): the app describes a screen
 * in JSON, remote_ui draws it with the active theme, font size and right-to-left text, and moves
 * the focus with the keys. The app hears what the user picked, never raw keys for these parts.
 *
 *   {"title": "@pair.title",
 *    "items": [
 *      {"type": "text", "text": "@pair.hint"},
 *      {"type": "item", "id": "host1", "label": "Living room TV", "detail": "connected"},
 *      {"type": "button", "id": "start", "label": "@pair.start"},
 *      {"type": "progress", "value": 40},            (value -1: busy)
 *      {"type": "pin", "id": "pin", "digits": 6}],
 *    "focus": "start"}
 *
 * A text that starts with '@' is looked up in the package's locale/<lang>.json, then
 * locale/en.json; else it is shown as it is. Events to the app (HNG_UI_VIEW_EVENT):
 *   {"event": "select", "id": "start"}      OK or a tap on an item or button
 *   {"event": "pin", "id": "pin", "value": "123456"}   all digits in, or OK on the pin
 *   {"event": "back"}                       the heading's back arrow, when the app takes Back
 */

#include "remote_plugin_view.h"
#include "remote_plugin_pkg.h"
#include "remote_app_proto.h"
#include "remote_fb.h"
#include "remote_i18n.h"
#include "remote_state.h"
#include "remote_ui.h"
#include "cJSON.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define VIEW_ITEMS_MAX  16
#define VIEW_Y          (UI_CONTENT_Y + 36)
#define PIN_MAX         16

typedef enum { VI_TEXT, VI_ITEM, VI_BUTTON, VI_PROGRESS, VI_PIN } vi_type_t;

typedef struct {
    vi_type_t type;
    char id[24];
    char label[96];
    char detail[64];
    int value;          /* progress: 0..100 or -1; pin: digits */
} vi_t;

static struct {
    bool set;
    char title[64];
    vi_t items[VIEW_ITEMS_MAX];
    int n;
    int focus;          /* index of a focusable item, -1 none */
    int top;            /* the first item shown (scroll) */
    char pin[PIN_MAX + 1];
    cJSON *locale, *locale_en;
    char locale_dir[128];
} s_v = { .focus = -1 };

static bool focusable(const vi_t *it) { return it->type == VI_ITEM || it->type == VI_BUTTON || it->type == VI_PIN; }

static int item_h(const vi_t *it) {
    switch (it->type) {
        case VI_PROGRESS: return 20;
        case VI_PIN: return 56;
        default: return 44;
    }
}

static cJSON *load_json(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    char buf[RPKG_MAX_LOCALE];
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    bool more = fgetc(f) != EOF;
    fclose(f);
    buf[n] = '\0';
    if (more) {
        /* the package check refuses such a file: this one came in another way */
        printf("[-] Remote app: %s is larger than %d KB, not read\n", path, RPKG_MAX_LOCALE / 1024);
        return NULL;
    }
    cJSON *o = cJSON_Parse(buf);
    if (!cJSON_IsObject(o)) {
        cJSON_Delete(o);
        return NULL;
    }
    return o;
}

static void load_locale(const char *pkg_dir, const char *lang) {
    char want[128];
    snprintf(want, sizeof(want), "%s|%s", pkg_dir, lang ? lang : "en");
    if (strcmp(want, s_v.locale_dir) == 0) return;
    cJSON_Delete(s_v.locale);
    cJSON_Delete(s_v.locale_en);
    s_v.locale = s_v.locale_en = NULL;
    snprintf(s_v.locale_dir, sizeof(s_v.locale_dir), "%s", want);
    char path[192];
    snprintf(path, sizeof(path), "%s/locale/%s.json", pkg_dir, lang ? lang : "en");
    s_v.locale = load_json(path);
    snprintf(path, sizeof(path), "%s/locale/en.json", pkg_dir);
    s_v.locale_en = load_json(path);
}

static void text_copy(char *out, size_t sz, const char *in) {
    out[0] = '\0';
    if (!in) return;
    if (in[0] == '@') {
        const cJSON *t = cJSON_GetObjectItemCaseSensitive(s_v.locale, in + 1);
        if (!cJSON_IsString(t)) t = cJSON_GetObjectItemCaseSensitive(s_v.locale_en, in + 1);
        if (cJSON_IsString(t)) in = t->valuestring;
    }
    snprintf(out, sz, "%s", in);
    /* one line of text each: no control characters reach the font code */
    for (char *c = out; *c; c++)
        if ((unsigned char)*c < 0x20) *c = ' ';
}

static void keep_focus_visible(void) {
    if (s_v.focus < 0) return;
    if (s_v.focus < s_v.top) s_v.top = s_v.focus;
    for (;;) {
        int y = VIEW_Y;
        for (int i = s_v.top; i <= s_v.focus; i++) y += item_h(&s_v.items[i]);
        if (y <= FB_HEIGHT || s_v.top >= s_v.focus) break;
        s_v.top++;
    }
}

void rview_clear(void) {
    s_v.set = false;
    s_v.n = 0;
    s_v.focus = -1;
    s_v.top = 0;
    s_v.pin[0] = '\0';
}

bool rview_set(const char *pkg_dir, const char *lang, const char *json, size_t len) {
    cJSON *v = cJSON_ParseWithLength(json, len);
    if (!cJSON_IsObject(v)) {
        cJSON_Delete(v);
        return false;
    }
    load_locale(pkg_dir, lang);
    char old_focus[24] = "";
    if (s_v.focus >= 0) snprintf(old_focus, sizeof(old_focus), "%s", s_v.items[s_v.focus].id);
    int old_top = s_v.top;
    rview_clear();
    s_v.set = true;
    text_copy(s_v.title, sizeof(s_v.title), cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(v, "title")));
    const cJSON *it;
    cJSON_ArrayForEach(it, cJSON_GetObjectItemCaseSensitive(v, "items")) {
        if (s_v.n == VIEW_ITEMS_MAX) break;
        const char *type = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(it, "type"));
        vi_t *x = &s_v.items[s_v.n];
        memset(x, 0, sizeof(*x));
        if (!type) continue;
        if (strcmp(type, "text") == 0) x->type = VI_TEXT;
        else if (strcmp(type, "item") == 0) x->type = VI_ITEM;
        else if (strcmp(type, "button") == 0) x->type = VI_BUTTON;
        else if (strcmp(type, "progress") == 0) x->type = VI_PROGRESS;
        else if (strcmp(type, "pin") == 0) x->type = VI_PIN;
        else continue;
        const char *id = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(it, "id"));
        snprintf(x->id, sizeof(x->id), "%s", id ? id : "");
        const char *label = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(it, x->type == VI_TEXT ? "text" : "label"));
        text_copy(x->label, sizeof(x->label), label);
        text_copy(x->detail, sizeof(x->detail), cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(it, "detail")));
        const cJSON *val = cJSON_GetObjectItemCaseSensitive(it, x->type == VI_PIN ? "digits" : "value");
        x->value = cJSON_IsNumber(val) ? val->valueint : (x->type == VI_PIN ? 4 : 0);
        if (x->type == VI_PIN && (x->value < 1 || x->value > PIN_MAX)) x->value = 4;
        if (x->type == VI_PROGRESS && x->value > 100) x->value = 100;
        if (x->type == VI_PROGRESS && x->value < -1) x->value = -1;
        s_v.n++;
    }
    /* the focus: the one the app names, else the one it had, else the first that takes it */
    const char *want = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(v, "focus"));
    for (int pass = 0; pass < 3 && s_v.focus < 0; pass++) {
        for (int i = 0; i < s_v.n; i++) {
            if (!focusable(&s_v.items[i])) continue;
            if ((pass == 0 && want && strcmp(s_v.items[i].id, want) == 0) ||
                (pass == 1 && old_focus[0] && strcmp(s_v.items[i].id, old_focus) == 0) || pass == 2) {
                s_v.focus = i;
                break;
            }
        }
    }
    if (!want && old_focus[0] && s_v.focus >= 0 && strcmp(s_v.items[s_v.focus].id, old_focus) == 0) s_v.top = old_top;
    keep_focus_visible();
    cJSON_Delete(v);
    return true;
}

bool rview_active(void) { return s_v.set; }

static int item_y(int idx) {
    int y = VIEW_Y;
    for (int i = s_v.top; i < idx; i++) y += item_h(&s_v.items[i]);
    return y;
}

void rview_draw(void) {
    ui_panel_heading(s_v.title);
    bool rtl = remote_lang_is_rtl();
    for (int i = s_v.top; i < s_v.n; i++) {
        const vi_t *it = &s_v.items[i];
        int y = item_y(i), h = item_h(it);
        if (y + h > FB_HEIGHT) break;
        bool f = i == s_v.focus;
        switch (it->type) {
            case VI_TEXT:
                ui_label(14, y, FB_WIDTH - 28, h, it->label, &g_font_main, RGB_TEXT_MUTED, false);
                break;
            case VI_ITEM: {
                ui_row(8, y + 2, FB_WIDTH - 16, h - 4, f, ui_panel_pressed(8, y + 2, FB_WIDTH - 16, h - 4), false);
                int dw = it->detail[0] ? fb_text_width_aa(it->detail, &g_font_main) + 8 : 0;
                if (dw > FB_WIDTH / 2) dw = FB_WIDTH / 2;
                int lx = rtl ? 18 + dw : 18;
                ui_label(lx, y + 2, FB_WIDTH - 36 - dw, h - 4, it->label, &g_font_title, RGB_WHITE, false);
                if (dw) ui_label(rtl ? 18 : FB_WIDTH - 18 - dw, y + 2, dw, h - 4, it->detail, &g_font_main, RGB_TEXT_MUTED, false);
                break;
            }
            case VI_BUTTON:
                ui_key(24, y + 4, FB_WIDTH - 48, h - 8, f, ui_panel_pressed(24, y + 4, FB_WIDTH - 48, h - 8));
                ui_label(24, y + 4, FB_WIDTH - 48, h - 8, it->label, &g_font_title, RGB_WHITE, true);
                break;
            case VI_PROGRESS:
                ui_progress(y + 8, it->value, RGB_TEAL);
                break;
            case VI_PIN: {
                /* a box for each digit; the focus marks the box being filled */
                int n = it->value, gap = 6;
                int bw = (FB_WIDTH - 32 - gap * (n - 1)) / n;
                if (bw > 32) bw = 32;
                int total = n * bw + (n - 1) * gap, x0 = (FB_WIDTH - total) / 2;
                int filled = f ? (int)strlen(s_v.pin) : 0;
                for (int d = 0; d < n; d++) {
                    int bx = rtl ? x0 + (n - 1 - d) * (bw + gap) : x0 + d * (bw + gap);
                    ui_cell(bx, y + 8, bw, h - 16, f && d == filled, false);
                    if (d < filled) {
                        char c[2] = { s_v.pin[d], 0 };
                        ui_label(bx, y + 8, bw, h - 16, c, &g_font_title, RGB_WHITE, true);
                    }
                }
                break;
            }
        }
    }
}

static void event_select(const vi_t *it, char *ev, size_t sz) {
    cJSON *o = cJSON_CreateObject();
    if (it->type == VI_PIN) {
        cJSON_AddStringToObject(o, "event", "pin");
        cJSON_AddStringToObject(o, "id", it->id);
        cJSON_AddStringToObject(o, "value", s_v.pin);
    } else {
        cJSON_AddStringToObject(o, "event", "select");
        cJSON_AddStringToObject(o, "id", it->id);
    }
    if (!cJSON_PrintPreallocated(o, ev, (int)sz, 0)) ev[0] = '\0';
    cJSON_Delete(o);
}

static int digit_of(int code) {
    if (code >= 2 && code <= 10) return '1' + code - 2;
    if (code == 11) return '0';
    if (code >= 512 && code <= 521) return '0' + code - 512;
    return 0;
}

static void move_focus(int dir) {
    if (s_v.focus < 0) return;
    for (int i = s_v.focus + dir; i >= 0 && i < s_v.n; i += dir) {
        if (focusable(&s_v.items[i])) {
            s_v.focus = i;
            s_v.pin[0] = '\0';
            break;
        }
    }
    if (dir < 0 && s_v.focus >= 0) {
        /* text above the first item comes back into view */
        bool first = true;
        for (int i = 0; i < s_v.focus; i++) first = first && !focusable(&s_v.items[i]);
        if (first) s_v.top = 0;
    }
    keep_focus_visible();
}

bool rview_key(int code, char *ev, size_t sz) {
    ev[0] = '\0';
    if (!s_v.set) return false;
    vi_t *f = s_v.focus >= 0 ? &s_v.items[s_v.focus] : NULL;
    int d = digit_of(code);
    switch (code) {
        case 103: move_focus(-1); return true;
        case 108: move_focus(1); return true;
        case 28: case 352:
            if (f) event_select(f, ev, sz);
            return true;
        case 105: case 14: /* left or backspace: one digit back */
            if (f && f->type == VI_PIN && s_v.pin[0]) {
                s_v.pin[strlen(s_v.pin) - 1] = '\0';
                return true;
            }
            return f && f->type == VI_PIN;
        default:
            break;
    }
    if (d && f && f->type == VI_PIN) {
        size_t n = strlen(s_v.pin);
        if ((int)n < f->value) {
            s_v.pin[n] = (char)d;
            s_v.pin[n + 1] = '\0';
        }
        if ((int)strlen(s_v.pin) == f->value) {
            event_select(f, ev, sz);
            s_v.pin[0] = '\0';
        }
        return true;
    }
    return false;
}

int rview_tap(int x, int y, char *ev, size_t sz) {
    ev[0] = '\0';
    if (!s_v.set) return 0;
    if (y >= UI_CONTENT_Y && y < VIEW_Y && x < FB_WIDTH / 2) return -1; /* the back arrow */
    for (int i = s_v.top; i < s_v.n; i++) {
        int iy = item_y(i), h = item_h(&s_v.items[i]);
        if (iy + h > FB_HEIGHT) break;
        if (y >= iy && y < iy + h && focusable(&s_v.items[i])) {
            s_v.focus = i;
            if (s_v.items[i].type != VI_PIN) event_select(&s_v.items[i], ev, sz);
            return 1;
        }
    }
    return 0;
}
