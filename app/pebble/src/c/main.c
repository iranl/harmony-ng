#include <pebble.h>

#define MAX_ROWS 7
#define INK PBL_IF_COLOR_ELSE(GColorOxfordBlue, GColorBlack)
#define MINT PBL_IF_COLOR_ELSE(GColorMediumSpringGreen, GColorWhite)
#define MUTED PBL_IF_COLOR_ELSE(GColorBabyBlueEyes, GColorWhite)

static Window *window;
static Layer *view;
static char title[68] = "Harmony-NG", hint[68] = "Connecting...", notice[68];
static char lines[540], holds[60], *row[MAX_ROWS], *hold[3];
static int count, pick, pressed = -1;
static uint32_t rev;
static bool controls, root = true, pending, offline;
static AppTimer *timeout, *toast;

static int split(char *s, char **out, int max) {
  int n = 0;
  while (s && n < max) {
    out[n++] = s;
    s = strchr(s, '\n');
    if (s) *s++ = '\0';
  }
  return n;
}

static void label(GContext *ctx, const char *s, int x, int cy, int width, int size, GColor color) {
  const char *key = size == 28 ? FONT_KEY_GOTHIC_28_BOLD :
                    size == 24 ? FONT_KEY_GOTHIC_24_BOLD :
                    size == 18 ? FONT_KEY_GOTHIC_18_BOLD : FONT_KEY_GOTHIC_14_BOLD;
  GFont font = fonts_get_system_font(key);
  GRect box = GRect(x, cy - size * 2 / 3, width, size + 5);
  if (size > 18 && graphics_text_layout_get_content_size(s, font, GRect(0,0,500,42),
      GTextOverflowModeTrailingEllipsis, GTextAlignmentCenter).w > width) {
    font = fonts_get_system_font(FONT_KEY_GOTHIC_18_BOLD);
    box.origin.y = cy - 12;
    box.size.h = 21;
  }
  graphics_context_set_text_color(ctx, color);
  graphics_draw_text(ctx, s, font, box, GTextOverflowModeTrailingEllipsis, GTextAlignmentCenter, NULL);
}

static void draw(Layer *layer, GContext *ctx) {
  GRect b = layer_get_bounds(layer);
  int w = b.size.w, h = b.size.h, mid = h/2;
  bool big = w >= 200;
  int inset = PBL_IF_ROUND_ELSE(w/6, 4);
  int edge = PBL_IF_ROUND_ELSE(h/8, 15);
  int step = (h - edge * 2 - 18) / 3;
  int sz = big ? 28 : 24;
  graphics_context_set_fill_color(ctx, INK);
  graphics_fill_rect(ctx, b, 0, GCornerNone);
  label(ctx, title, inset, edge, w-2*inset, big ? 24 : 18, MINT);
  graphics_context_set_fill_color(ctx, MINT);
  if (!controls)
    graphics_fill_rect(ctx, GRect(w/2-12, edge+(big ? 17 : 13), 24, 2), 1, GCornersAll);
  if (!count || offline) {
    label(ctx, offline ? "Phone offline" : "Connecting", 4, mid, w-8, sz, GColorWhite);
  } else if (!controls) {
    for (int d = -1; d <= 1; d++) {
      int pos = pick + d;
      if (pos < 0 || pos >= count) {
        if (count > 1) {
          for (int i = 0; i < count; i++) {
            graphics_context_set_fill_color(ctx, i == pick ? MINT : MUTED);
            graphics_fill_circle(ctx, GPoint(w/2 + (2*i-count+1)*5, mid+d*(step-4)), i == pick ? 3 : 1);
          }
        }
        continue;
      }
      int y = mid + d*step;
      if (!d) {
        graphics_context_set_fill_color(ctx, MINT);
        graphics_fill_rect(ctx, GRect(5, y-step/2+1, w-10, step-2), 8, GCornersAll);
      }
      int margin = d ? PBL_IF_ROUND_ELSE(w/10, 5) : 9;
      label(ctx, row[pos], margin, y, w-2*margin, d ? (big ? 24 : 18) : sz, d ? MUTED : INK);
    }
  } else {
    for (int i = 0; i < 3; i++) {
      int y = mid + (i-1)*step;
      int margin = PBL_IF_ROUND_ELSE(i == 1 ? 6 : w/10, 5);
      bool active = i == pressed;
      GColor fg = active ? INK : GColorWhite;
      graphics_context_set_fill_color(ctx, active ? MINT : PBL_IF_COLOR_ELSE(GColorDukeBlue, GColorBlack));
      graphics_fill_rect(ctx, GRect(margin, y-step/2+1, w-2*margin, step-2), 7, GCornersAll);
      graphics_context_set_fill_color(ctx, active ? INK : MINT);
      graphics_fill_circle(ctx, GPoint(w-margin-10,y), big ? 5 : 3);
      bool extra = hold[i][0];
      label(ctx, row[i], margin+3, y-(extra ? 7 : 0), w-2*margin-18, extra && !big ? 18 : sz, fg);
      if (extra) {
        char buf[30];
        snprintf(buf, sizeof(buf), "Hold  %s", hold[i]);
        label(ctx, buf, margin+3, y+(big ? 13 : 9), w-2*margin-18, big ? 18 : 14, active ? INK : MINT);
      }
    }
  }
  const char *status = offline ? "Select to retry" : pending ? "Working..." : notice[0] ? notice : hint;
  label(ctx, status, inset, h-edge-1, w-2*inset, big ? 18 : 14, GColorWhite);
}

static void cancel(AppTimer **timer) {
  if (*timer) app_timer_cancel(*timer);
  *timer = NULL;
}
static void clear_notice(void *ctx) {
  toast = NULL;
  notice[0] = 0;
  pressed = -1;
  layer_mark_dirty(view);
}
static void lost(void *ctx) {
  timeout = NULL;
  pending = false;
  offline = true;
  layer_mark_dirty(view);
}
static void failed(DictionaryIterator *it, AppMessageResult result, void *ctx) {
  cancel(&timeout);
  lost(NULL);
}
static void send_event(int event, int index) {
  if (pending) return;
  cancel(&toast);
  cancel(&timeout);
  DictionaryIterator *it;
  if (app_message_outbox_begin(&it) != APP_MSG_OK) { lost(NULL); return; }
  dict_write_uint8(it, MESSAGE_KEY_Event, event);
  dict_write_uint8(it, MESSAGE_KEY_Pick, index);
  dict_write_uint32(it, MESSAGE_KEY_Rev, rev);
  if (app_message_outbox_send() != APP_MSG_OK) { lost(NULL); return; }
  offline = false;
  pending = true;
  timeout = app_timer_register(16000, lost, NULL);
  layer_mark_dirty(view);
}

static uint32_t number(Tuple *t) {
  if (!t) return 0;
  if (t->length == 1) return t->value->uint8;
  if (t->length == 2) return t->value->uint16;
  return t->value->uint32;
}
static void receive(DictionaryIterator *it, void *ctx) {
  Tuple *version = dict_find(it, MESSAGE_KEY_Rev);
  Tuple *message = dict_find(it, MESSAGE_KEY_Flash);
  if (!version || (message && number(version) != rev)) return;
  if (!message && (!dict_find(it, MESSAGE_KEY_Title) || !dict_find(it, MESSAGE_KEY_Hint) ||
      !dict_find(it, MESSAGE_KEY_Lines) || !dict_find(it, MESSAGE_KEY_Holds))) return;
  cancel(&timeout);
  cancel(&toast);
  pending = offline = false;
  if (message) {
    snprintf(notice, sizeof(notice), "%s", message->value->cstring);
    toast = app_timer_register(640, clear_notice, NULL);
  } else {
    rev = number(version);
    notice[0] = 0;
    pressed = -1;
    #define STR(k) dict_find(it, MESSAGE_KEY_##k)->value->cstring
    #define NUM(k) number(dict_find(it, MESSAGE_KEY_##k))
    snprintf(title, sizeof(title), "%s", STR(Title));
    snprintf(hint, sizeof(hint), "%s", STR(Hint));
    snprintf(lines, sizeof(lines), "%s", STR(Lines));
    snprintf(holds, sizeof(holds), "%s", STR(Holds));
    count = split(lines, row, MAX_ROWS);
    int extras = split(holds, hold, 3);
    controls = NUM(Kind) && extras == 3 && count == 3;
    root = NUM(Root);
    pick = NUM(Pick) < (uint32_t)count ? NUM(Pick) : 0;
  }
  layer_mark_dirty(view);
}

static void button(int b, bool held) {
  if (b == BUTTON_ID_BACK) {
    if (root || offline || pending) window_stack_pop(true);
    else send_event(1, 0);
    return;
  }
  if (pending) return;
  if (offline || !count) {
    if (b == BUTTON_ID_SELECT) send_event(2, 0);
    return;
  }
  int i = b - BUTTON_ID_UP;
  if (controls) {
    pressed = i;
    send_event(0, i + (held && hold[i][0] ? 3 : 0));
  } else if (b == BUTTON_ID_SELECT) {
    send_event(0, pick);
  } else {
    pick = (pick + count + i - 1) % count;
    layer_mark_dirty(view);
  }
}
static void tap(ClickRecognizerRef rec, void *ctx) {
  button(click_recognizer_get_button_id(rec), false);
}
static void hold_click(ClickRecognizerRef rec, void *ctx) {
  button(click_recognizer_get_button_id(rec), true);
}
static void clicks(void *ctx) {
  window_single_click_subscribe(BUTTON_ID_BACK, tap);
  for (int i = BUTTON_ID_UP; i <= BUTTON_ID_DOWN; i++) {
    window_single_click_subscribe(i, tap);
    window_long_click_subscribe(i, 480, hold_click, NULL);
  }
}
int main(void) {
  window = window_create();
  window_set_background_color(window, INK);
  window_set_click_config_provider(window, clicks);
  view = window_get_root_layer(window);
  layer_set_update_proc(view, draw);
  app_message_register_inbox_received(receive);
  app_message_register_outbox_failed(failed);
  app_message_open(960, 96);
  timeout = app_timer_register(16000, lost, NULL);
  window_stack_push(window, true);
  app_event_loop();
  cancel(&toast);
  cancel(&timeout);
  app_message_deregister_callbacks();
  window_destroy(window);
}
