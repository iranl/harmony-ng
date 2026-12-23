/* The list of single fixes of Help (remote_ui_fixes.h). */
#include "remote_ui_fixes.h"
#include "remote_fb.h"
#include "remote_rf.h"

#include <stdio.h>
#include <string.h>

#define FIX_TRIES       3
#define FIX_RETRY_MS    600    /* a Hub that knows the fixes answers at once that it heard */
#define FIX_LIST_MS     6000   /* then the list: the Hub reads its configuration */
#define FIX_GAP_MS      1500   /* between two entries; the Hub gives up on one after 0.9 s */
#define FIX_SEND_MS     30000  /* the result of a fix: a power sequence with its waits */
#define FIX_REFRESH_MS  2000   /* after a result, the list is asked for again: the state it changed */
#define FIX_IDLE_MS     30000  /* the list closes: a later OK is for the activity, not for the row selected last */

#define ROW_X   8
#define ROW_W   (FB_WIDTH - 16)
#define ROW_H   44
#define ROWS_Y  (UI_CONTENT_Y + 34)
#define ROWS    5              /* on a page */
#define PAGER_Y (ROWS_Y + ROWS * ROW_H)

typedef struct {
    bool here;
    uint8_t flags;             /* RF_FIXF_* */
    char device[9];
    char text[13];             /* the device's name, or the input wanted */
    char on_input[23];
} fix_t;

typedef struct {
    int count, got;
    fix_t e[RF_FIX_MAX];
} fix_list_t;

typedef enum { ASK_NOTHING, ASK_LIST, ASK_FIX } ask_t;

static struct {
    char act_id[32];
    fix_list_t list, coming;   /* the list shown, and one that arrives */
    bool have_list;
    bool not_loaded;           /* the Hub answered, but the list did not come: "Everything" alone */
    bool unsure;               /* nobody knows whether the last fix went out: no other before a new list */
    ask_t ask;                 /* the request that waits for its answer */
    uint8_t nr;                /* its number */
    int tries;
    bool heard;
    uint64_t since_ms;         /* sent, heard, or the last entry; with no request open, last used */
    uint64_t refresh_ms;       /* ask for the list again then, 0: no */
    int sel;                   /* 0 "Everything", 1.. the fixes */
    char sent_device[9];       /* the fix sent last, and what came of it */
    uint8_t sent_op;
    remote_str_id_t sent_text;
    uint16_t sent_color;
} s;

static uint8_t op_of(const fix_t *f) {
    return (f->flags & RF_FIXF_INPUT) ? RF_FIX_INPUT : RF_FIX_POWER;
}

static void send_request(void) {
    if (s.ask == ASK_LIST) rf_send_fix_request(RF_FIX_LIST, s.act_id, "", s.nr);
    else rf_send_fix_request(s.sent_op, s.act_id, s.sent_device, s.nr);
}

static void ask(ask_t what, uint64_t now) {
    static uint8_t nr; /* goes on from one Help to the next: the Hub leaves out a fix it has run */
    if (!nr) nr = (uint8_t)now;
    s.ask = what;
    s.nr = ++nr;
    s.tries = 1;
    s.heard = false;
    s.since_ms = now;
    s.refresh_ms = 0;
    if (what == ASK_LIST) memset(&s.coming, 0, sizeof(s.coming));
    send_request();
}

void fixes_open(const char *act_id, uint64_t now) {
    memset(&s, 0, sizeof(s));
    snprintf(s.act_id, sizeof(s.act_id), "%s", act_id);
    ask(ASK_LIST, now);
}

/* The user did something, or a request ended */
static void used(uint64_t now) {
    if (s.ask == ASK_NOTHING) s.since_ms = now;
}

/* No list. A Hub that did not even hear the first request does not know the fixes: Help is what it
 * always was. One that did hear it leaves the choice to the user, who opened Help to choose. A list
 * that was there stays, but not after a fix that may have gone out: its rows would offer it again. */
static fixes_next_t no_list(uint64_t now) {
    s.ask = ASK_NOTHING;
    used(now);
    if (!s.have_list && !s.heard) return FIXES_EVERYTHING;
    if (s.have_list && !s.unsure) return FIXES_STAY;
    memset(&s.list, 0, sizeof(s.list));
    s.have_list = s.not_loaded = true;
    s.unsure = false;
    s.sel = 0;
    g_screen_dirty = true;
    return FIXES_STAY;
}

/* The list is here, or as much of it as came */
static fixes_next_t take_list(uint64_t now) {
    fix_t selected = {0};
    if (s.have_list && s.sel > 0) selected = s.list.e[s.sel - 1];
    s.ask = ASK_NOTHING;
    used(now);
    s.list.count = 0;
    for (int i = 0; i < s.coming.count; i++) {
        if (s.coming.e[i].here) s.list.e[s.list.count++] = s.coming.e[i];
    }
    s.have_list = true;
    s.not_loaded = s.unsure = false;
    s.sent_device[0] = '\0';
    if (s.sel > s.list.count) s.sel = s.list.count;
    for (int i = 0; i < s.list.count && selected.here; i++) {
        const fix_t *f = &s.list.e[i];
        if (strcmp(f->device, selected.device) == 0 && op_of(f) == op_of(&selected)) s.sel = i + 1;
    }
    g_screen_dirty = true;
    return FIXES_STAY;
}

static void fix_result(remote_str_id_t text, uint16_t color, uint64_t now) {
    s.ask = ASK_NOTHING;
    used(now);
    s.unsure = text == STR_LINK_HUB_SILENT;
    s.sent_text = text;
    s.sent_color = color;
    s.refresh_ms = now + FIX_REFRESH_MS;
    g_screen_dirty = true;
}

static fixes_next_t on_entry(const uint8_t *p, uint64_t now) {
    int i = p[2];
    if (p[3] == 0) return take_list(now); /* no fixes to offer: "Everything" alone */
    if (p[3] > RF_FIX_MAX || i >= p[3]) return FIXES_STAY;
    fix_t *f = &s.coming.e[i];
    s.coming.count = p[3];
    if (!f->here) s.coming.got++; /* an entry comes again when its ACK was lost */
    f->here = true;
    f->flags = p[4];
    memcpy(f->device, &p[5], 8);
    memcpy(f->text, &p[13], 12);
    s.since_ms = now;
    return s.coming.got == s.coming.count ? take_list(now) : FIXES_STAY;
}

fixes_next_t fixes_on_status(const uint8_t *p, uint64_t now) {
    if (s.ask == ASK_NOTHING || p[1] != s.nr) return FIXES_STAY; /* of an earlier request */
    if (!s.heard) {
        s.heard = true;
        s.since_ms = now;
    }
    if (s.ask == ASK_FIX) {
        if (p[0] == RF_FIXST_SENT) fix_result(STR_STEP_SENT, RGB_GREEN, now);
        else if (p[0] == RF_FIXST_BUSY) fix_result(STR_HELP_BUSY, RGB_RED, now);
        else if (p[0] == RF_FIXST_FAILED) fix_result(STR_STEP_FAILED, RGB_RED, now);
        else if (p[0] == RF_FIXST_NO_ANSWER) fix_result(STR_LINK_HUB_SILENT, RGB_RED, now);
        return FIXES_STAY;
    }
    if (p[0] == RF_FIXST_FAILED || p[0] == RF_FIXST_BUSY) return no_list(now);
    if (p[0] == RF_FIXST_ENTRY) return on_entry(p, now);
    if (p[0] == RF_FIXST_INPUT && p[2] < RF_FIX_MAX) { /* comes before its entry */
        memcpy(s.coming.e[p[2]].on_input, &p[3], 22);
        s.since_ms = now;
    }
    return FIXES_STAY;
}

fixes_next_t fixes_tick(uint64_t now) {
    static uint64_t last_frame_ms;
    uint64_t age = ms_since(now, s.since_ms); /* since_ms can be newer: the RF thread stamps it */
    if (s.ask != ASK_NOTHING && ms_since(now, last_frame_ms) >= 250) {
        last_frame_ms = now;
        g_screen_dirty = true; /* the bar moves */
    }
    if (s.ask == ASK_NOTHING) {
        if (s.refresh_ms && now >= s.refresh_ms) ask(ASK_LIST, now);
        else if (!s.refresh_ms && age >= FIX_IDLE_MS) return FIXES_CLOSE;
        return FIXES_STAY;
    }
    if (!s.heard) {
        if (age < FIX_RETRY_MS) return FIXES_STAY;
        if (s.tries < FIX_TRIES) {
            s.tries++;
            s.since_ms = now;
            send_request();
            return FIXES_STAY;
        }
        if (s.ask == ASK_LIST) return no_list(now);
        fix_result(STR_LINK_HUB_SILENT, RGB_RED, now);
        return FIXES_STAY;
    }
    if (s.ask == ASK_FIX) {
        if (age >= FIX_SEND_MS) fix_result(STR_LINK_HUB_SILENT, RGB_RED, now);
        return FIXES_STAY;
    }
    if (s.coming.got == 0) return age >= FIX_LIST_MS ? no_list(now) : FIXES_STAY;
    return age >= FIX_GAP_MS ? take_list(now) : FIXES_STAY; /* the rest was lost */
}

void fixes_move(int rows, uint64_t now) {
    used(now);
    if (!s.have_list) return;
    int sel = s.sel + rows;
    if (sel >= 0 && sel <= s.list.count) s.sel = sel;
}

static int page_of(int row) { return row / ROWS; }

void fixes_page(int pages, uint64_t now) {
    used(now);
    int page = page_of(s.sel) + pages;
    if (s.have_list && page >= 0 && page <= page_of(s.list.count)) s.sel = page * ROWS;
}

fixes_next_t fixes_pick(uint64_t now) {
    if (!s.have_list || s.ask == ASK_FIX) return FIXES_STAY;
    if (s.sel == 0) return FIXES_EVERYTHING;
    used(now);
    if (s.unsure) return FIXES_STAY;
    const fix_t *f = &s.list.e[s.sel - 1];
    snprintf(s.sent_device, sizeof(s.sent_device), "%s", f->device);
    s.sent_op = op_of(f);
    s.sent_text = STR_FIX_SENDING;
    s.sent_color = RGB_CYAN;
    ask(ASK_FIX, now); /* a list that was on its way is asked for again after the fix */
    return FIXES_STAY;
}

fixes_next_t fixes_tap(int x, int y, uint64_t now) {
    if (y >= UI_CONTENT_Y && y < ROWS_Y) return x < FB_WIDTH / 2 ? FIXES_CLOSE : FIXES_STAY; /* the way back */
    if (!s.have_list) return FIXES_STAY;
    if (y >= PAGER_Y) {
        fixes_page(x < FB_WIDTH / 2 ? -1 : 1, now);
        return FIXES_STAY;
    }
    int row = page_of(s.sel) * ROWS + (y - ROWS_Y) / ROW_H;
    if (y < ROWS_Y || row > s.list.count) return FIXES_STAY;
    s.sel = row;
    return fixes_pick(now);
}

/* The device's name: of the pushed list; else as its power fix carries it, 12 bytes; else its id */
static const char *title_of(const fix_t *f) {
    const char *name = remote_step_device_name(f->device);
    if (name[0]) return name;
    for (int i = 0; i < s.list.count; i++) {
        const fix_t *power = &s.list.e[i];
        if (op_of(power) == RF_FIX_POWER && strcmp(power->device, f->device) == 0) return power->text;
    }
    return f->device;
}

/* "Switch on: already on", "HDMI 2: on HDMI 1" */
static void hint_of(const fix_t *f, char *out, size_t len) {
    char state[64];
    bool input = f->flags & RF_FIXF_INPUT;
    if (f->flags & RF_FIXF_NOT_NEEDED) snprintf(state, sizeof(state), "%s", tr(input ? STR_WHY_ALREADY_SET : STR_WHY_ALREADY_ON));
    else if (input && f->on_input[0]) snprintf(state, sizeof(state), tr(STR_FIX_ON_INPUT), f->on_input);
    else if (!input && (f->flags & RF_FIXF_NEEDED)) snprintf(state, sizeof(state), "%s", tr(STR_FIX_IS_OFF));
    else snprintf(state, sizeof(state), "%s", tr(STR_FIX_UNKNOWN));
    snprintf(out, len, "%s: %s", input ? f->text : tr(STR_FIX_POWER), state);
}

static void draw_row(int row, int y) {
    char hint[96];
    const char *title = tr(STR_FIX_ALL);
    uint16_t title_color = RGB_WHITE, hint_color = RGB_TEXT_MUTED;
    if (row == 0) {
        snprintf(hint, sizeof(hint), "%s", tr(STR_FIX_ALL_HINT));
    } else {
        const fix_t *f = &s.list.e[row - 1];
        title = title_of(f);
        hint_of(f, hint, sizeof(hint));
        if (f->flags & RF_FIXF_NOT_NEEDED) title_color = RGB_TEXT_MUTED;
        else if (f->flags & RF_FIXF_NEEDED) hint_color = RGB_YELLOW;
        if (s.sent_device[0] && strcmp(f->device, s.sent_device) == 0 && op_of(f) == s.sent_op) {
            snprintf(hint, sizeof(hint), "%s", tr(s.sent_text));
            hint_color = s.sent_color;
        }
    }
    ui_row(ROW_X, y, ROW_W, ROW_H - 4, row == s.sel, ui_panel_pressed(ROW_X, y, ROW_W, ROW_H - 4), true);
    ui_label(ROW_X + 10, y, ROW_W - 20, 21, title, &g_font_main, title_color, false);
    ui_label(ROW_X + 10, y + 20, ROW_W - 20, 19, hint, g_theme.font_main_base, hint_color, false);
}

void fixes_render(void) {
    ui_panel_heading(tr(STR_HELP));
    if (!s.have_list) {
        ui_label(12, ROWS_Y + 50, 216, 40, tr(STR_FIX_LOADING), &g_font_main, RGB_WHITE, true);
        ui_progress(ROWS_Y + 104, -1, RGB_TEAL);
        return;
    }
    int page = page_of(s.sel), pages = page_of(s.list.count) + 1;
    for (int i = 0; i < ROWS && page * ROWS + i <= s.list.count; i++) draw_row(page * ROWS + i, ROWS_Y + i * ROW_H);
    if (s.not_loaded) ui_label(ROW_X + 10, ROWS_Y + ROW_H + 6, ROW_W - 20, 44, tr(STR_FIX_NO_LIST), &g_font_main, RGB_YELLOW, false);
    if (pages > 1) {
        char text[24];
        snprintf(text, sizeof(text), "%d / %d", page + 1, pages);
        ui_label(60, PAGER_Y, FB_WIDTH - 120, FB_HEIGHT - PAGER_Y, text, g_theme.font_main_base, RGB_TEXT_MUTED, true);
        if (page > 0) fb_chevron(24, PAGER_Y + 14, true, RGB_TEAL);
        if (page + 1 < pages) fb_chevron(FB_WIDTH - 24, PAGER_Y + 14, false, RGB_TEAL);
    }
}
