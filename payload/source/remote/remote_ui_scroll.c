/* Drag scrolling: the home screen's pages, up and down in the list and grid and
 * sideways in the carousel, and the free-scrolling lists. No hardware access: the host
 * renderer links it to draw frames mid-drag. */
#include "remote_ui_scroll.h"
#include "remote_ui.h"
#include <math.h>
#include <stdlib.h>

#define FLING_PX_PER_MS   0.4f /* a release faster than this moves to the neighbour page */
#define VELOCITY_WINDOW   60   /* ms of movement the release velocity is measured over */
#define EDGE_RESISTANCE   3    /* past the first or last page the page moves a third as far */
#define EDGE_MAX_PX       60
#define SETTLE_MIN_MS     120
#define SETTLE_MAX_MS     250
#define SLIDE_MS          200  /* a key moving to the neighbour page (at most 200 ms) */

_Static_assert(ACT_PAGE_SIZE * (ACT_CARD_H + ACT_CARD_GAP) == HOME_PAGE_PITCH, "list page height");
_Static_assert(ACT_GRID_ROWS * (ACT_TILE_H + ACT_CARD_GAP) == HOME_PAGE_PITCH, "grid page height");
#define FOOTER_GRID_ROWS 3 /* whole grid rows between the header and Original's footer */
_Static_assert(FOOTER_GRID_ROWS * ACT_FOOTER_GRID_PITCH - ACT_CARD_GAP == STOCK_FOOTER_Y - UI_CONTENT_Y,
               "footer grid height");

typedef struct { int pos; uint64_t ms; } sample_t; /* finger position along the scroll axis */
typedef struct { sample_t samples[8]; int count; } tracker_t;

static struct {
    bool tracking;     /* a touch went down on the home screen's pages */
    bool dragging;     /* it moved past the tap slop, mostly vertically */
    int down_x, down_y;
    int offset;
    tracker_t finger;
    bool settling;
    int settle_from, settle_to;
    uint64_t settle_start_ms;
    uint32_t settle_ms;
} s;

int touch_tap_slop(void) {
    return g_touch_sensitivity == 1 ? 16 : (g_touch_sensitivity == 3 ? 25 : 20);
}

static int page_count(void) {
    int size = activity_page_size();
    return (activity_list_count() + size - 1) / size;
}

static int current_page(void) {
    return g_selected_activity / activity_page_size();
}

static bool sideways(void) {
    return home_layout_is_carousel();
}

static int pitch(void) {
    return sideways() ? FB_WIDTH : HOME_PAGE_PITCH;
}

static bool can_scroll(void) {
    return !home_scrolls_continuously() && g_current_view == VIEW_ACTIVITIES && g_touch_enabled && !g_menu_open && !ui_help_active() && !ui_sleep_active() &&
           !g_link_panel_open && !g_key_hint_pending && !ui_charging_page_active() && g_confirm_pending_idx < 0 &&
           !g_is_switching_activity && !g_is_syncing_config && !g_is_ota_updating && page_count() > 1;
}

/* The finger's travel as a page offset, resisting past the first and last page */
static int drag_offset(int d) {
    bool no_prev = current_page() == 0, no_next = current_page() >= page_count() - 1;
    if ((d > 0 && no_prev) || (d < 0 && no_next)) {
        int edge = d / EDGE_RESISTANCE;
        return edge > EDGE_MAX_PX ? EDGE_MAX_PX : (edge < -EDGE_MAX_PX ? -EDGE_MAX_PX : edge);
    }
    return d > pitch() ? pitch() : (d < -pitch() ? -pitch() : d);
}

static void add_sample(tracker_t *t, int pos, uint64_t ms) {
    int n = sizeof(t->samples) / sizeof(t->samples[0]);
    if (t->count == n) {
        for (int i = 1; i < n; i++) t->samples[i - 1] = t->samples[i];
        t->count--;
    }
    t->samples[t->count++] = (sample_t){ pos, ms };
}

/* Pixels per ms over the last VELOCITY_WINDOW ms; positive is down or right */
static float release_velocity(const tracker_t *t) {
    if (t->count < 2) return 0;
    const sample_t *last = &t->samples[t->count - 1];
    const sample_t *first = &t->samples[0];
    for (int i = t->count - 2; i >= 0; i--) {
        first = &t->samples[i];
        if (last->ms - first->ms >= VELOCITY_WINDOW) break;
    }
    if (last->ms <= first->ms) return 0;
    return (float)(last->pos - first->pos) / (float)(last->ms - first->ms);
}

void home_scroll_touch_down(int x, int y, uint64_t ms) {
    s.tracking = false;
    s.dragging = false;
    if (s.settling || !can_scroll() || y < UI_CONTENT_Y) return;
    s.tracking = true;
    s.down_x = x;
    s.down_y = y;
    s.finger.count = 0;
    add_sample(&s.finger, sideways() ? x : y, ms);
}

bool home_scroll_touch_move(int x, int y, uint64_t ms) {
    if (!s.tracking) return false;
    if (!can_scroll()) {
        home_scroll_cancel();
        return true;
    }
    add_sample(&s.finger, sideways() ? x : y, ms);
    int along = sideways() ? x - s.down_x : y - s.down_y;
    int across = sideways() ? y - s.down_y : x - s.down_x;
    if (!s.dragging) {
        if (abs(along) <= touch_tap_slop() || abs(along) < abs(across)) return false;
        s.dragging = true;
    }
    int offset = drag_offset(along);
    if (offset == s.offset) return false;
    s.offset = offset;
    return true;
}

/* Ease-out cubic from the current offset to target. Its starting speed is 3 * distance /
   duration, so a duration of 3 * distance / release speed carries on at the finger's speed. */
static void settle_to(int target, float velocity, uint64_t ms) {
    s.settling = true;
    s.settle_from = s.offset;
    s.settle_to = target;
    s.settle_start_ms = ms;
    float speed = fabsf(velocity);
    float dur = speed > 0.05f ? 3.0f * (float)abs(target - s.offset) / speed : SETTLE_MAX_MS;
    s.settle_ms = dur < SETTLE_MIN_MS ? SETTLE_MIN_MS : (dur > SETTLE_MAX_MS ? SETTLE_MAX_MS : (uint32_t)dur);
}

bool home_scroll_touch_up(int x, int y, uint64_t ms) {
    if (!s.tracking) return false;
    s.tracking = false;
    if (!s.dragging) return false;
    s.dragging = false;
    add_sample(&s.finger, sideways() ? x : y, ms);

    float v = release_velocity(&s.finger);
    int target = 0;
    bool has_prev = current_page() > 0, has_next = current_page() < page_count() - 1;
    if (has_prev && (s.offset > pitch() / 3 || (v > FLING_PX_PER_MS && s.offset > 0))) {
        target = pitch();
    } else if (has_next && (s.offset < -pitch() / 3 || (v < -FLING_PX_PER_MS && s.offset < 0))) {
        target = -pitch();
    }
    settle_to(target, v, ms);
    return true;
}

bool home_scroll_tick(uint64_t ms) {
    if (!s.settling) return false;
    if (g_current_view != VIEW_ACTIVITIES) {
        home_scroll_cancel();
        return true;
    }
    uint64_t t = ms - s.settle_start_ms;
    if (t >= s.settle_ms) {
        int size = activity_page_size();
        int page = current_page() + (s.settle_to < 0 ? 1 : (s.settle_to > 0 ? -1 : 0));
        if (page < 0) page = 0;
        if (page != current_page()) g_selected_activity = page * size;
        s.offset = 0;
        s.settling = false;
        return true;
    }
    float p = 1.0f - (float)t / (float)s.settle_ms;
    float eased = 1.0f - p * p * p;
    int offset = s.settle_from + (int)((float)(s.settle_to - s.settle_from) * eased);
    if (offset == s.offset) return false;
    s.offset = offset;
    return true;
}

void home_scroll_slide_from(int old_page, uint64_t ms) {
    int delta = current_page() - old_page;
    if ((delta != 1 && delta != -1) || g_current_view != VIEW_ACTIVITIES) return;
    s.tracking = s.dragging = false;
    /* Start with the old page in place, which is the new page one pitch away */
    s.offset = delta > 0 ? pitch() : -pitch();
    settle_to(0, 0, ms);
    s.settle_ms = SLIDE_MS;
}

bool home_scroll_active(void) {
    return s.dragging || s.settling;
}

bool home_scroll_settling(void) {
    return s.settling;
}

void home_scroll_cancel(void) {
    s.tracking = s.dragging = s.settling = false;
    s.offset = 0;
}

int home_scroll_offset(void) {
    return s.offset;
}

void home_scroll_set_offset(int px) {
    s.offset = px;
}

/* Free-scrolling lists: the device browser's rows and the activity screen's commands */

#define LIST_FLING_TAU    325  /* ms: a fling travels its release speed times this */
#define LIST_SETTLE_MS    150
#define LIST_FLING_MAX_MS 1000
#define LIST_BOUNCE_MS    250  /* back from past the first or last row */
#define LIST_REVEAL_MS    120  /* a key moved the selection off the visible rows */

static struct {
    int key;           /* the list the scroll belongs to: changes when the screen shows another */
    int scroll;        /* pixels of list above the first visible row's place */
    bool tracking;
    bool dragging;
    bool caught;       /* the touch stopped a fling: its release is not a tap */
    int down_x, down_y, down_scroll;
    tracker_t finger;
    bool settling;
    int settle_from, settle_to;
    uint64_t settle_start_ms;
    uint32_t settle_ms;
} l = { .key = -1 };

/* A swipe preview, an open device list and a return from a command page
 * must agree on the same row boundaries, even after a text size change. */
static void device_list_geometry(list_geom_t *g, int selected) {
    int rows = ui_list_page_size(), pitch = ui_list_row_pitch();
    int count = device_list_count(); /* the devices, and one row for the Home Assistant ones */
    *g = (list_geom_t){
        .key = 9, .y = UI_CONTENT_Y, .rows = rows, .count = count, .sel = selected,
        .view_h = rows * pitch - LIST_ROW_GAP, .row_pitch = pitch,
        .total_h = count ? count * pitch - LIST_ROW_GAP : 0
    };
}

/* A list below a heading: a device's commands, a select's options, or a level of the Home
 * Assistant devices */
static void browser_geometry(list_geom_t *g, int key, int y, int cnt, int selected) {
    int pitch = browser_row_height() + LIST_ROW_GAP;
    int total_h = cnt ? cnt * pitch - LIST_ROW_GAP : 0;
    int vh = g_theme.footer_navigation ? ui_content_bottom() - y : FB_HEIGHT - y - 6;
    *g = (list_geom_t){ key, y, browser_page_size(), cnt, selected < 0 ? 0 : selected, vh, pitch, total_h };
}

static bool page_geometry(ui_view_t page, list_geom_t *g) {
    if (g_theme.footer_navigation && g_menu_open && page == g_current_view) {
        int count = ui_menu_item_count();
        *g = (list_geom_t){200, 38, count, count, g_menu_sel, 282, 54, count * 54};
        return true;
    }
    if (home_scrolls_continuously() && page == VIEW_ACTIVITIES) {
        /* Rows of the home layout: one activity per list row, a pair of tiles per grid row.
           Grid rows sit flush with the header and the footer, three whole rows to a screen. */
        bool grid = home_layout_is_grid();
        int per = home_row_items(), rows = (activity_list_count() + per - 1) / per;
        int pitch = grid ? ACT_FOOTER_GRID_PITCH : STOCK_ROW_PITCH;
        *g = (list_geom_t){ grid ? 202 : 201, UI_CONTENT_Y, 4, rows, g_selected_activity / per,
                            ui_content_bottom() - UI_CONTENT_Y, pitch,
                            grid ? (rows > 0 ? rows * pitch - ACT_CARD_GAP : 0) : rows * pitch };
        return true;
    }
    if (page == VIEW_DEVICES) {
        int total_h = 0;
        /* Opening the running activity from Home selects the first key. */
        int selected = g_current_view == VIEW_ACTIVITIES ? 0 : g_selected_device_cmd;
        screen_btns_item_y(selected, NULL, NULL, &total_h);
        int pitch = ui_screen_btn_row_h() + 6;
        int vh = activity_screen_bottom() - UI_CONTENT_Y;
        *g = (list_geom_t){ 1, UI_CONTENT_Y, LIST_PAGE_SIZE, get_active_dev_cmd_count(), selected,
                            vh, pitch, total_h };
    } else if (page == VIEW_DEVICE_BROWSER && (page != g_current_view || !device_browser_in_sub())) {
        /* Entering from outside the browser opens the list, even when
         * g_browse_dev still remembers an earlier detail view. */
        int selected = page == g_current_view && g_browse_sel > 0 ? g_browse_sel : 0;
        device_list_geometry(g, selected);
    } else if (page == VIEW_DEVICE_BROWSER) {
        browser_geometry(g, browser_geom_key(), browser_list_y(), browser_item_count(), g_browse_sel);
    } else if (page == VIEW_FAVORITES) {
        int total_h = 0;
        favorites_item_y(g_fav_sel, NULL, NULL, &total_h);
        int pitch = favorites_row_pitch();
        int vh = 4 * (57 + 6) - 6;
        *g = (list_geom_t){ 100, 66, 4, get_active_btn_count(RF_CTYPE_FAVORITE), g_fav_sel,
                            vh, pitch, total_h };
    } else {
        return false;
    }
    return true;
}

bool list_geometry(list_geom_t *g) {
    return page_geometry(g_current_view, g);
}

static int list_max(const list_geom_t *g) {
    return g->total_h > g->view_h ? (g->total_h - g->view_h) : 0;
}

static int clamp_scroll(const list_geom_t *g, int px) {
    int max = list_max(g);
    return px < 0 ? 0 : (px > max ? max : px);
}

/* A list shown for the first time opens on the page holding its selection. */
static int initial_offset(const list_geom_t *g) {
    int top = 0;
    if (g->key == 1) screen_btns_item_y(g->sel, &top, NULL, NULL);
    else if (g->key == 100) favorites_item_y(g->sel, &top, NULL, NULL);
    else top = g->sel * g->row_pitch;
    return clamp_scroll(g, (top / (g->view_h > 0 ? g->view_h : 1)) * g->view_h);
}

int list_render_offset(ui_view_t page, list_geom_t *g) {
    if (!page_geometry(page, g)) { *g = (list_geom_t){0}; return 0; }
    if (page == g_current_view) return list_scroll_offset();
    if (g->key == l.key) return clamp_scroll(g, l.scroll);
    return g->sel ? initial_offset(g) : 0;
}

int list_device_offset(list_geom_t *g, int parent_scroll) {
    if (g_current_view == VIEW_DEVICE_BROWSER && device_browser_in_sub()) {
        /* Looking back at the list underneath the current command page.
         * Leave the command page's live scroll alone until release. */
        device_list_geometry(g, device_list_parent_row());
        return clamp_scroll(g, parent_scroll);
    }
    return list_render_offset(VIEW_DEVICE_BROWSER, g);
}

int list_level_offset(list_geom_t *g, int y, int count, int selected, int parent_scroll) {
    browser_geometry(g, -1, y, count, selected);
    return parent_scroll < 0 ? initial_offset(g) : clamp_scroll(g, parent_scroll);
}

static bool list_sync(list_geom_t *g) {
    if (!list_geometry(g)) return false;
    if (g->key != l.key) {
        l.key = g->key;
        l.tracking = l.dragging = l.caught = l.settling = false;
        if (g->key == 202) {
            /* The screen of three whole grid rows holding the selection */
            int top = g->sel * g->row_pitch;
            int screen = FOOTER_GRID_ROWS * g->row_pitch;
            l.scroll = clamp_scroll(g, top / screen * screen);
        } else {
            l.scroll = initial_offset(g);
        }
    } else if (!l.dragging && !l.settling) {
        l.scroll = clamp_scroll(g, l.scroll);
    }
    return true;
}

static bool list_can_scroll(list_geom_t *g) {
    return list_sync(g) && g_touch_enabled && (!g_menu_open || g_theme.footer_navigation) && !ui_help_active() && !ui_sleep_active() && !g_link_panel_open &&
           !g_key_hint_pending && !ui_charging_page_active() && !g_is_switching_activity && !g_is_syncing_config && !g_is_ota_updating &&
           list_max(g) > 0;
}

static void list_settle_to(int target, uint32_t ms_dur, uint64_t ms) {
    l.settling = true;
    l.settle_from = l.scroll;
    l.settle_to = target;
    l.settle_start_ms = ms;
    l.settle_ms = ms_dur;
}

void list_scroll_touch_down(int x, int y, uint64_t ms) {
    list_geom_t g;
    l.tracking = l.dragging = l.caught = false;
    if (!list_can_scroll(&g) || y < g.y || y >= g.y + g.view_h + 6) return;
    l.tracking = true;
    l.caught = l.settling;
    l.settling = false;
    l.down_x = x;
    l.down_y = y;
    l.down_scroll = l.scroll;
    l.finger.count = 0;
    add_sample(&l.finger, y, ms);
}

bool list_scroll_touch_move(int x, int y, uint64_t ms) {
    list_geom_t g;
    if (!l.tracking) return false;
    if (!list_can_scroll(&g)) {
        list_scroll_cancel();
        return true;
    }
    add_sample(&l.finger, y, ms);
    int dy = y - l.down_y;
    if (!l.dragging) {
        if (abs(dy) <= touch_tap_slop() || abs(dy) < abs(x - l.down_x)) return false;
        l.dragging = true;
    }
    /* Past the first or last row the list moves a third as far as the finger */
    int px = l.down_scroll - dy, max = list_max(&g);
    if (px < 0) px = px / EDGE_RESISTANCE < -EDGE_MAX_PX ? -EDGE_MAX_PX : px / EDGE_RESISTANCE;
    else if (px > max) px = max + ((px - max) / EDGE_RESISTANCE > EDGE_MAX_PX ? EDGE_MAX_PX : (px - max) / EDGE_RESISTANCE);
    if (px == l.scroll) return false;
    l.scroll = px;
    return true;
}

/* Lists come to rest with a row at the top. Original's footer lists scroll freely, apart
   from the grid with Display → Snap to rows on. */
static bool snaps_to_rows(const list_geom_t *g) {
    return !g_theme.footer_navigation || (g->key == 202 && g_snap_rows);
}

static int resting_offset(const list_geom_t *g, int px) {
    if (g->key == 1) return clamp_scroll(g, screen_btns_nearest_row(px)); /* rows of different heights */
    int pitch = g->row_pitch > 0 ? g->row_pitch : LIST_ROW_PITCH;
    return clamp_scroll(g, ((px + pitch / 2) / pitch) * pitch);
}

/* A fling carries on and slows down, coming to rest with a row at the top */
bool list_scroll_touch_up(int x, int y, uint64_t ms) {
    list_geom_t g;
    (void)x;
    if (!l.tracking) return false;
    l.tracking = false;
    if (!list_sync(&g)) return false;
    if (!l.dragging) {
        if (!l.caught) return false;
        l.caught = false;
        list_settle_to(!snaps_to_rows(&g) ? clamp_scroll(&g, l.scroll) : resting_offset(&g, l.scroll), LIST_SETTLE_MS, ms);
        return true;
    }
    l.dragging = l.caught = false;
    add_sample(&l.finger, y, ms);

    int max = list_max(&g);
    if (l.scroll < 0 || l.scroll > max) {
        list_settle_to(clamp_scroll(&g, l.scroll), LIST_BOUNCE_MS, ms);
        return true;
    }
    float v = release_velocity(&l.finger);
    float rest = (float)l.scroll - v * LIST_FLING_TAU;
    int target = !snaps_to_rows(&g) ? clamp_scroll(&g, (int)rest) : resting_offset(&g, (int)rest);
    /* Ease-out cubic starts at 3 * distance / duration: the list leaves at the finger's speed */
    float speed = fabsf(v);
    float dur = speed > 0.05f ? 3.0f * (float)abs(target - l.scroll) / speed : LIST_SETTLE_MS;
    list_settle_to(target, dur < LIST_SETTLE_MS ? LIST_SETTLE_MS : (dur > LIST_FLING_MAX_MS ? LIST_FLING_MAX_MS : (uint32_t)dur), ms);
    return true;
}

bool list_scroll_tick(uint64_t ms) {
    list_geom_t g;
    if (!l.settling) return false;
    if (!list_geometry(&g) || g.key != l.key) {
        list_scroll_cancel();
        return true;
    }
    uint64_t t = ms - l.settle_start_ms;
    if (t >= l.settle_ms) {
        l.scroll = l.settle_to;
        l.settling = false;
        return true;
    }
    float p = 1.0f - (float)t / (float)l.settle_ms;
    int px = l.settle_from + (int)((float)(l.settle_to - l.settle_from) * (1.0f - p * p * p));
    if (px == l.scroll) return false;
    l.scroll = px;
    return true;
}

void list_scroll_reveal(uint64_t ms) {
    list_geom_t g;
    if (!list_sync(&g) || g.count <= 0) return;
    int top = 0, bot = 0;
    if (g.key == 1) screen_btns_item_y(g.sel, &top, &bot, NULL);
    else if (g.key == 100) favorites_item_y(g.sel, &top, &bot, NULL);
    else {
        int span = g.key != 200 && g_current_view == VIEW_DEVICE_BROWSER ? browser_row_span(g.sel) : 1;
        top = g.sel * g.row_pitch;
        bot = top + span * g.row_pitch - (g.key == 202 ? ACT_CARD_GAP : LIST_ROW_GAP);
    }
    int target = l.scroll;
    if (top < l.scroll) target = top;
    else if (bot > l.scroll + g.view_h) target = bot - g.view_h;
    target = clamp_scroll(&g, target);
    l.tracking = l.dragging = l.caught = false;
    if (target == l.scroll) return;
    /* A step to the next row slides; a wrap from the last row to the first jumps */
    if (abs(target - l.scroll) <= g.view_h) {
        list_settle_to(target, LIST_REVEAL_MS, ms);
    } else {
        l.settling = false;
        l.scroll = target;
    }
}

int list_scroll_offset(void) {
    list_geom_t g;
    list_sync(&g);
    return l.scroll;
}

void list_scroll_set_drag(int px) {
    list_geom_t g;
    l.key = -1;
    if (!list_sync(&g)) return;
    l.scroll -= px;
    l.dragging = px != 0; /* held where the finger left it, past the ends too */
}

void list_scroll_to(int px) {
    list_geom_t g;
    l.key = -1;
    if (list_sync(&g)) l.scroll = clamp_scroll(&g, px);
}

int list_item_at(int x, int y) {
    list_geom_t g;
    if (!list_sync(&g)) return -1;
    if(g_theme.footer_navigation && (y<g.y || y>=g.y+g.view_h))return -1;
    if (g.key == 1) return screen_btns_hit(x, y, l.scroll);
    if (g.key == 100) return favorites_item_at(x, y, l.scroll);
    if (x < 0 || x >= FB_WIDTH || y < g.y || y >= g.y + g.view_h) return -1;
    int idx = (y - g.y + l.scroll) / g.row_pitch;
    return idx >= 0 && idx < g.count ? idx : -1;
}

int list_row_at(int y) {
    return list_item_at(FB_WIDTH / 2, y);
}

bool list_scroll_active(void) {
    return l.dragging || l.settling;
}

bool list_scroll_settling(void) {
    return l.settling;
}

void list_scroll_cancel(void) {
    list_geom_t g;
    l.tracking = l.dragging = l.caught = l.settling = false;
    if (list_geometry(&g) && g.key == l.key) l.scroll = clamp_scroll(&g, l.scroll);
}

bool ui_scroll_active(void) {
    return home_scroll_active() || list_scroll_active();
}

bool ui_scroll_settling(void) {
    return home_scroll_settling() || list_scroll_settling();
}
