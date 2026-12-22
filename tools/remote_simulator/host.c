/* Offline platform for an isolated MEMFS instance. No device or transport libraries. */
#include <emscripten/emscripten.h>
#include "render_state.h"
#include "remote_fb.h"
#include "remote_ui.h"
#include "remote_ui_scroll.h"
#include "remote_config.h"
#include "remote_transition.h"
#include "remote/remote_input.h"
#include "remote_power.h"
#include "remote_rf.h"
#include "remote_present.h"
#include <linux/input.h>
#if __has_include("device_layouts.h")
#include "device_layouts.h"
#endif
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#define API EMSCRIPTEN_KEEPALIVE

static uint16_t panel[FB_WIDTH * FB_HEIGHT];
static unsigned ms, serial, last_progress, repeat_at;
static unsigned latency=800;
static bool flip, fail_pan, swallow, drop;
static int nav_hold;
static uint64_t nav_hold_next;
static bool swallowed[KEY_MAX + 1];
char g_timezone_str[64] = "UTC0";
time_t g_host_wall_time;

int sim_clock_gettime(clockid_t id, struct timespec *ts) {
    ts->tv_sec = (id == CLOCK_REALTIME ? g_host_wall_time : 600) + ms/1000;
    ts->tv_nsec = ms%1000 * 1000000;
    return 0;
}
time_t ui_wall_time(void) { return g_host_wall_time + ms/1000; }
time_t sim_time(time_t *out) {
    time_t t = ui_wall_time();
    if (out) *out=t;
    return t;
}
int sim_no_device(const char *p, int flags, ...) { return -1; }
bool fb_can_animate(void) {
#ifdef SIM_TRACK_SWIPE
    return true; /* newer firmware paces a mapped page even after a failed pan */
#else
    return flip;
#endif
}
#ifdef SIM_BLOCKING_TRANSITIONS
/* Older firmware runs the entire animation inside transition_play(). Run that
 * loop against a private refresh clock, then present its frames on host ticks.
 * Restore the displayed buffer before any interruption or new render. */
static uint16_t queued[16][FB_WIDTH * FB_HEIGHT];
static unsigned next_frame, frame_count, motion_ms;
void sim_run_motion(transition_t t);
uint64_t sim_motion_ms(void) { return motion_ms; }
bool sim_collect(const uint16_t *frame, bool wait) {
    if (frame_count >= 16) abort();
    memcpy(queued[frame_count++], frame, sizeof(panel));
    motion_ms += 28;
    return true;
}
static bool transition_active(void) { return next_frame < frame_count; }
static void transition_tick(void) {
    if (!transition_active()) return;
    if (fail_pan) {
        fail_pan = flip = false;
        next_frame = frame_count - 1;
    }
    memcpy(panel, queued[next_frame++], sizeof(panel));
    memcpy(g_backbuffer, panel, sizeof(panel));
    serial++;
}
void transition_play(transition_t t) {
    next_frame = frame_count = motion_ms = 0;
    sim_run_motion(t);
    transition_tick();
}
static void ui_press_begin(void) {}
static void ui_press_cancel(void) {}
#endif
bool fb_present(const uint16_t *frame, bool wait) {
#ifdef SIM_BLOCKING_TRANSITIONS
    frame_count = next_frame = 0;
#endif
    if (wait && fail_pan) {
        flip = fail_pan = false;
#ifndef SIM_TRACK_SWIPE
        return false;
#endif
    }
    memcpy(panel, frame, sizeof(panel));
    serial++;
    return flip;
}
void fb_present_rect(const uint16_t *frame, int x, int y, int w, int h) {
    for (int r = y; r < y + h; r++) memcpy(&panel[r * FB_WIDTH + x], &frame[r * FB_WIDTH + x], (size_t)w * 2);
    serial++;
}
API uint16_t *pixels(void) { return panel; }
void fb_set_blank(bool blank) { g_screen_on = !blank; }
bool frame_timing_enabled(void) { return false; }
void frame_timing_record(const frame_timing_t *t) {}
void reset_idle_timer(void) {}
void read_remote_battery(void) {}
bool is_remote_docked(void) { return g_battery_info.charging; }
bool remote_on_external_power(void) { return is_remote_docked(); }
void expand_timezone(const char *in, char *out, size_t n) { snprintf(out,n,"%s",in); }
void set_backlight_level(int n) {}
void trigger_manual_suspend_to_ram(void) {}
void remote_hardware_cleanup(void) {}
void init_gyro_interrupt(void) {}

EM_JS(void, emit, (const char *kind, const char *id, int index, const char *label, int value), {
    Module['onEvent']({kind:UTF8ToString(kind), id:UTF8ToString(id), index, label:UTF8ToString(label), value});
})
int build_combined_activity_sequence(const char *from, const char *to, rf_act_step_t *steps, int max, uint32_t *total) {
    if (total) *total=latency;
    return 0;
}
/* Intercept the final write of the firmware's outbound Report 0x20. */
EM_JS(void, packet, (const uint8_t *bytes), {
    Module['onPacket'](HEAPU8.slice(bytes,bytes+32));
})
ssize_t sim_rf_write(int fd,const void *buf,size_t count) {
    const rf_frame_t *f=buf;
    if(fd!=42 || count!=sizeof(*f) || f->report_id!=0x20 || f->sub_id!=0x12) return -1;
    if(f->msg_type==RF_MSG_BUTTON_PRESS && f->payload[2]==1) repeat_at=ms+KEY_HOLD_INTERVAL_MS;
    packet(buf);
    return count;
}
void rf_send_help_request(const char *id) { emit("unsupported",id,0,"help",0); }
void rf_send_help_answer(const char *id,bool on) {}
void rf_send_sleep_request(const char *id,uint16_t minutes) { emit("unsupported",id,0,"sleep",minutes); }
void rf_send_pair_input(const uint8_t *p,int len) {}
void rf_send_bt_pair_request(uint8_t op,uint8_t profile,const char *id,const char *pin) {}
void rf_send_full_sync_request(void) {}
void rf_send_sync_query(void) {}
void rf_query_device_info(void) {}
void rf_start_pairing(void) {}
void rf_stop_pairing(void) {}
void rf_unpair(void) {}
void send_remote_config_backup_rf(void) {}
void send_version_report_rf(void) {}
#ifdef SIM_THEME_PICKER
void sim_apply_setting(int i);
void sim_no_save(void) {} /* Settings are private to the in-memory session. */
#endif
void execute_settings_action(int i) {
#ifdef SIM_THEME_PICKER
    /* Never invoke update, pairing, reset, suspend or any other device action. */
    if (g_settings_subview == SETTINGS_VIEW_CATEGORIES ||
        (g_settings_subview == SETTINGS_VIEW_DISPLAY &&
         (i == SETTINGS_DISPLAY_THEME || i == SETTINGS_DISPLAY_FONT || i == SETTINGS_DISPLAY_LAYOUT)) ||
        g_settings_subview == SETTINGS_VIEW_THEME_SCHEDULE ||
        g_settings_subview == SETTINGS_VIEW_THEME_PICKER) {
        sim_apply_setting(i);
    } else show_notice("Simulator: unavailable",1200);
#else
    if(g_settings_subview==SETTINGS_VIEW_CATEGORIES && i>=0 && i<6) {
        g_settings_subview=SETTINGS_VIEW_ACTIVITIES+i;
        g_selected_sub_item=0;
    } else show_notice("Simulator: unavailable",1200);
#endif
    g_screen_dirty=true;
}

API void setup(const char *theme,const char *layout,const char *size,const char *lang,int confirm,int pages,int physical_nav) {
    flip=pages;
    g_fb_mem=panel;
    g_fb_size=FB_SIZE;
    g_screen_on=true;
    g_has_hub_config=true;
    g_rf_fd=42; /* sentinel accepted only by sim_rf_write */
    g_confirm_activity=confirm;
    g_physical_nav_enabled=physical_nav;

    render_options_t o={.root="/r",.view="activities",.theme=theme,.layout=layout,
        .font_size=size,.minutes=930,.battery=82,.language=lang};
    render_load(&o);
#if __has_include("device_layouts.h")
    /* The virtual Hub selects the firmware's own AVR layout and command groups. */
    for(int l=0;l<dl_layout_count;l++) {
        if(strcmp(dl_layouts[l].id,"avr")) continue;
        g_rf_dev_layout[0]=g_rf_dev_layout[1]=l;
        for(int i=0;i<g_rf_dev_cmd_count;i++) {
            rf_dev_cmd_t *c=&g_rf_dev_cmds[i];
            if(c->dev_idx<2) c->meta=dl_group_of(c->name);
        }
        g_rf_dev_cmds_gen++;
    }
#endif
    render_screen();
}
API void inject(int kind,int value) {
    switch(kind) {
        case 0: g_rf_link_connected=value; break;
        case 1: drop=value; break;
        case 2: fail_pan=value; break;
        case 3: g_battery_info.percent=value; break;
        case 4:
#ifdef SIM_BLOCKING_TRANSITIONS
            next_frame=frame_count=0;
#endif
            g_screen_on=value; transition_reset(); break;
        case 5: g_battery_info.charging=value; break;
        case 6: latency=value; return;
    }
    if(kind!=1 && kind!=2) render_screen();
}
API int hit(int x,int y) {
    if(g_menu_open || g_link_panel_open || g_is_switching_activity || y<UI_CONTENT_Y) return -1;
    if(g_current_view==VIEW_ACTIVITIES) return home_activity_at(x,y);
    return list_item_at(x,y);
}
static bool input_locked(void) { return g_is_switching_activity || g_is_syncing_config || g_is_ota_updating; }
/* The bottom keys. A held rocker steps the selection again in tick(). */
static bool nav_key(int code) {
    return code==78 || code==74 || code==149 || code==203 || code==148 || code==202;
}
static void nav_key_event(int code,int down) {
    if(down && (code==78 || code==74)) {
        nav_hold=code;
        nav_hold_next=get_monotonic_ms()+KEY_HOLD_INTERVAL_MS;
    }
    handle_navigation_key(code,down);
}
/* The key rules of the main loop in remote_main.c, in its order. That file is not compiled
 * here: it opens the devices. */
static void hard_key(int code,int down) {
    if(!down && remote_release_held_rf_key(code)) return;
    if(!down && code==nav_hold) nav_hold=0;
    if(swallowed[code]) {
        swallowed[code]=false;
        if(!down) return;
    }
    if(input_locked()) return;
    if(down && (ui_charging_page_dismiss() || ui_key_hint_dismiss())) {
        swallowed[code]=true;
        return;
    }
    if(down) ui_link_panel_dismiss(); /* the key still acts */
    if(g_menu_open && down && ui_menu_handle_key(code)) return;
    if(!g_menu_open && ui_help_active() && down && ui_help_handle_key(code)) return;
    if(!g_menu_open && ui_sleep_active() && down && ui_sleep_handle_key(code)) return;
    /* Physical OK confirms a pending touchscreen activity switch. */
    if(down == 1 && (code == 28 || code == 352) &&
       g_current_view == VIEW_ACTIVITIES &&
       g_confirm_pending_idx >= 0 &&
       g_confirm_pending_idx < g_activity_count &&
       get_monotonic_ms() < g_confirm_pending_deadline_ms) {
        int idx = g_confirm_pending_idx;
        swallowed[code] = true;
        ui_clear_activity_confirm();
        trigger_activity_switch(g_activities[idx].id,
                                g_activities[idx].name);
        return;
    }
    if((g_physical_nav_enabled && nav_key(code)) ||
       ((!g_touch_enabled || g_current_view==VIEW_SETTINGS || g_current_view==VIEW_PAIRING) &&
        (nav_key(code) || code==158))) {
        nav_key_event(code,down);
        return;
    }
    uint16_t rf=linux_to_harmony_rf_key(code);
    if(!rf) return;
    if(down) remote_key_down(rf);
    else if(!remote_key_trigger(rf)) remote_key_up(rf);
}
API void key(int code,int down,int cancel) {
    if(code==-1) { /* Explicit simulator Back shortcut. The physical Back key sends RF. */
        if(down && !input_locked()) {
            if(g_menu_open) ui_menu_close();
            else if(g_link_panel_open) g_link_panel_open=false;
            else if(g_confirm_pending_idx>=0) ui_clear_activity_confirm();
            else ui_go_back();
            render_screen();
        }
    } else if(cancel && code==364) g_act_key_down_ms=0;
    else if(code==364 || code==102) { /* capacitive: these come from the touch device */
        if(down) ui_link_panel_dismiss();
        handle_navigation_key(code,down);
    } else hard_key(code,down);
    if(g_screen_dirty) render_screen();
}
API void touch(int phase,int x,int y) {
#ifdef SIM_PAGE_DRAG
    static bool page_drag;
#endif
    uint64_t now=get_monotonic_ms();
    g_touch_cur_x=x; g_touch_cur_y=y;
    if(!phase) {
        swallow=input_locked();
        if(swallow) return;
#ifdef SIM_PAGE_DRAG
        page_drag=false;
#endif
        g_touch_is_down=true;
        g_touch_down_x=x; g_touch_down_y=y; g_touch_down_ms=now;
        ui_press_begin();
        if(!gestures_touch_down(x,y)) {
            home_scroll_touch_down(x,y,now);
            list_scroll_touch_down(x,y,now);
            screen_btn_touch_down(x,y,now);
        }
    } else if(swallow || !g_touch_is_down) return;
    else if(phase==1) {
        if(gestures_touch_active()) gestures_touch_move(x,y);
        else {
            if(abs(g_touch_down_x-x)>touch_tap_slop() || abs(g_touch_down_y-y)>touch_tap_slop()) ui_press_cancel();
#ifdef SIM_TRACK_SWIPE
            if(!page_drag)
#endif
            {
                screen_btn_touch_move(x,y);
                if(home_scroll_touch_move(x,y,now)) g_screen_dirty=true;
                if(list_scroll_touch_move(x,y,now)) g_screen_dirty=true;
            }
#ifdef SIM_TRACK_SWIPE
            page_drag=transition_track_swipe(page_drag);
#elif defined(SIM_PAGE_DRAG)
            /* The same horizontal preview gate as the input loop in remote_main.c. */
            int dx=x-g_touch_down_x, dy=y-g_touch_down_y, slop=touch_tap_slop();
            bool across=g_touch_down_y>=UI_CONTENT_Y && abs(dx)>slop && abs(dx)>=abs(dy)*3/2 &&
                        !screen_btn_held() && !ui_scroll_active();
            if((across || page_drag) && transition_drag(across ? dx+(dx>0 ? -slop : slop) : 0))
                page_drag=true;
#endif
        }
    } else {
        ui_press_cancel();
        g_touch_is_down=false;
        bool returned=false;
#ifdef SIM_PAGE_DRAG
        returned=page_drag && abs(x-g_touch_down_x)<=touch_tap_slop() && abs(y-g_touch_down_y)<=touch_tap_slop();
        page_drag=false;
        transition_drag(0);
#endif
        if(phase==3) {
            screen_btn_touch_up();
            home_scroll_cancel(); list_scroll_cancel(); gestures_screen_off_lift();
        } else if(!screen_btn_touch_up() && !gestures_touch_up(x,y) &&
                  !home_scroll_touch_up(x,y,now) && !list_scroll_touch_up(x,y,now) && !returned)
            handle_screen_touch_tap(x,y);
    }
    if(g_screen_dirty) render_screen();
}
API void tick(unsigned t,int refresh) {
    if(ms/60000!=t/60000) g_screen_dirty=true;
    ms=t;
    uint64_t now=get_monotonic_ms();
    if(g_rf_link_connected) g_last_hub_frame_ms=now;
    if(g_is_switching_activity && now-g_switching_start_ms>=g_switching_total_ms) {
        g_is_switching_activity=false;
        if(!drop && g_rf_link_connected) {
            snprintf(g_active_activity_id,sizeof(g_active_activity_id),"%s",g_switching_target_id);
            snprintf(g_active_activity_name,sizeof(g_active_activity_name),"%s",g_switching_target_name);
            remote_show_switch_target();
            emit("ack",g_active_activity_id,0,g_active_activity_name,0);
        } else emit("lost",g_switching_target_id,0,"",0);
        g_screen_dirty=true;
    } else if(g_is_switching_activity && refresh && ms-last_progress>=80) {
        last_progress=ms; g_screen_dirty=true;
    }
    if(g_act_key_down_ms && !g_act_key_long_fired && now-g_act_key_down_ms>=ACT_KEY_LONG_MS) {
        g_act_key_long_fired=true; ui_menu_open(); g_screen_dirty=true;
    }
    if(nav_hold && now>=nav_hold_next) {
        if(!g_screen_on || g_menu_open || ui_help_active() || ui_sleep_active()) nav_hold=0;
        else {
            if(!input_locked()) handle_navigation_key(nav_hold,2);
            nav_hold_next=now+NAV_HOLD_REPEAT_MS;
        }
    }
    if(g_held_rf_code && ms>=repeat_at) {
        rf_send_button_event(g_held_rf_code,2);
        repeat_at=ms+KEY_HOLD_INTERVAL_MS;
    }
    if(g_confirm_pending_idx>=0 && now>=g_confirm_pending_deadline_ms) ui_clear_activity_confirm();
    /* No simulated Hub reply for Help. Run firmware retries and timeout. */
    if(ui_help_active()) ui_help_tick(now);
    if(g_notice_until_ms && now>=g_notice_until_ms) show_notice(NULL,0);
    if(g_touch_is_down) screen_btn_touch_tick(now);
    if(refresh) {
        if(home_scroll_tick(now)) g_screen_dirty=true;
        if(list_scroll_tick(now)) g_screen_dirty=true;
        if(g_screen_dirty) render_screen();
        else transition_tick();
    }
}
API const char *inspect(void) {
    static char buf[768];
    const char *views[]={"activities","commands","settings","pairing","unpaired","devices","numpad","favorites","gestures"};
    snprintf(buf,sizeof(buf),"{\"view\":\"%s\",\"activity\":\"%s\",\"selected\":%d,\"confirm\":%d,"
      "\"device\":%d,\"scroll_px\":%d,\"transition\":%d,\"scrolling\":%d,\"frame\":%u,\"flipping\":%d,"
      "\"switching\":%d,\"connected\":%d,\"battery\":%d,\"docked\":%d,\"held_rf\":%u,\"dirty\":%d,"
      "\"settings_page\":%d,\"theme\":\"%s\"}",
      g_menu_open?"menu":g_link_panel_open?"link":views[g_current_view],g_active_activity_id,
      g_current_view==VIEW_DEVICE_BROWSER?g_browse_sel:g_current_view==VIEW_DEVICES?g_selected_device_cmd:g_selected_activity,
      g_confirm_pending_idx,g_browse_dev,g_current_view==VIEW_ACTIVITIES?home_scroll_offset():list_scroll_offset(),
      transition_active(),ui_scroll_active(),serial,flip,g_is_switching_activity,g_rf_link_connected,
      g_battery_info.percent,g_battery_info.charging,g_held_rf_code,g_screen_dirty,
      g_current_view==VIEW_SETTINGS ? (int)g_settings_subview : -1,g_theme.name);
    return buf;
}

static size_t json_esc(char *dst, size_t cap, const char *src) {
    size_t o = 0;
    if (!src) { if (cap) dst[0] = '\0'; return 0; }
    for (size_t i = 0; src[i] && o + 2 < cap; i++) {
        unsigned char c = (unsigned char)src[i];
        if (c == '"' || c == '\\') { dst[o++] = '\\'; dst[o++] = (char)c; }
        else if (c == '\n') { dst[o++] = '\\'; dst[o++] = 'n'; }
        else if (c == '\r') { dst[o++] = '\\'; dst[o++] = 'r'; }
        else if (c == '\t') { dst[o++] = '\\'; dst[o++] = 't'; }
        else if (c < 0x20) { if (o + 7 < cap) o += (size_t)snprintf(dst + o, cap - o, "\\u%04x", c); }
        else dst[o++] = (char)c;
    }
    if (cap) dst[o] = '\0';
    return o;
}

typedef struct {
    int key;
    const char *kind;
    int index;
    const char *dispatch;
    char label[64];
    int x0, y0, x1, y1, pixels;
} sim_region_t;

enum {
    RG_HEADER = 1,
    RG_FOOTER = 2,
    RG_HEADING = 3,
    RG_CARD_DEV = 4,
    RG_ACTIVITY = 5,
    RG_GESTURE = 6,
    RG_COMMAND = 7,
    RG_HERO_DEV = 8,
    RG_DEV_ROW = 9,
    RG_DEV_CMD = 10,
    RG_NUMPAD = 11,
    RG_FAVORITE = 12,
    RG_SETTING = 13,
    RG_PAIR_OPT = 14,
    RG_PAIR_BTN = 15,
};

static int probe_pixel(int x, int y, const header_layout_t *hl, const rf_activity_t *act,
                       int act_bottom, int cmd_count, bool footer,
                       const char **kind_out, int *idx_out, const char **disp_out, char *label, size_t lcap) {
    *kind_out = NULL; *idx_out = -1; *disp_out = "none"; label[0] = '\0';
    if (y < UI_CONTENT_Y) {
        if (!footer && x < HDR_GEAR_W) {
            *kind_out = "header"; *idx_out = 0; *disp_out = "open_menu";
            snprintf(label, lcap, "Menu"); return (RG_HEADER << 16) | 0;
        }
#ifdef SIM_HDR_BADGE
#ifdef SEND_DOT_RESERVE /* the send light right of the bars opens the panel too */
        int link_end = hl->link_x + hl->link_w + (hl->badge_x < 0 ? SEND_DOT_RESERVE + 3 : 4);
#else
        int link_end = hl->link_x + hl->link_w + 4;
#endif
        if (x < link_end ||
            (hl->badge_x >= 0 && y >= HDR_BADGE_Y && x < hl->badge_x + hl->badge_w + 3)) {
            *kind_out = "header"; *idx_out = 1; *disp_out = "open_link";
            snprintf(label, lcap, "RF Link"); return (RG_HEADER << 16) | 1;
        }
        if (hl->update_x >= 0 && y >= HDR_STATUS_Y - 3 &&
            x >= hl->update_x - 4 && x < hl->update_x + hl->update_w + 4) {
            *kind_out = "header"; *idx_out = 2; *disp_out = "open_update";
            snprintf(label, lcap, "Update"); return (RG_HEADER << 16) | 2;
        }
#else
        if (x >= hl->link_x - 4 && x < hl->link_x + hl->link_w + 4) {
            *kind_out = "header"; *idx_out = 1; *disp_out = "open_link";
            snprintf(label, lcap, "RF Link"); return (RG_HEADER << 16) | 1;
        }
        if (hl->update_x >= 0 && x >= hl->update_x - 4 && x < hl->update_x + hl->update_w + 4) {
            *kind_out = "header"; *idx_out = 2; *disp_out = "open_update";
            snprintf(label, lcap, "Update"); return (RG_HEADER << 16) | 2;
        }
#endif
        return 0;
    }
    if (g_theme.footer_navigation && footer && y >= ui_content_bottom()) {
        if (footer_gesture_area(x, y)) {
            *kind_out = "footer"; *idx_out = 1; *disp_out = "open_gestures";
            snprintf(label, lcap, "Gestures"); return (RG_FOOTER << 16) | 1;
        }
        if (x < FB_WIDTH / 3) {
            bool is_browser = (g_current_view == VIEW_DEVICE_BROWSER);
            *kind_out = "footer"; *idx_out = 0;
            *disp_out = is_browser ? "go_home" : "open_devices";
            snprintf(label, lcap, "%s", is_browser ? "Home" : "Devices");
            return (RG_FOOTER << 16) | 0;
        }
        *kind_out = "footer"; *idx_out = 2; *disp_out = "open_menu";
        snprintf(label, lcap, "Menu"); return (RG_FOOTER << 16) | 2;
    }
#ifdef SIM_HEADING_BACK
    if (y >= UI_CONTENT_Y && y < SETTINGS_LIST_Y &&
        ((g_current_view == VIEW_SETTINGS && g_settings_subview != SETTINGS_VIEW_CATEGORIES) ||
         (g_current_view == VIEW_DEVICE_BROWSER && g_browse_dev >= 0))) {
        *kind_out = "heading"; *idx_out = 0; *disp_out = "go_back";
        snprintf(label, lcap, "Back"); return (RG_HEADING << 16) | 0;
    }
#endif
    if (g_current_view == VIEW_ACTIVITIES) {
        int dev = home_card_device_at(y);
        if (dev >= 0) {
            *kind_out = "card_device"; *idx_out = dev; *disp_out = "open_device";
            if (dev < g_rf_device_count) snprintf(label, lcap, "%s", g_rf_devices[dev].name);
            else snprintf(label, lcap, "Device %d", dev);
            return (RG_CARD_DEV << 16) | dev;
        }
        int idx = home_activity_at(x, y);
        if (idx >= 0) {
            bool ready = (!g_confirm_activity || g_confirm_pending_idx == idx);
            *kind_out = "activity"; *idx_out = idx;
            *disp_out = ready ? "start_activity" : "confirm_activity";
            if (idx < g_activity_count) snprintf(label, lcap, "%s", g_activities[idx].name);
            else snprintf(label, lcap, "Activity %d", idx);
            return (RG_ACTIVITY << 16) | idx;
        }
    } else if (g_current_view == VIEW_DEVICES) {
        int row = list_item_at(x, y);
        if (row >= 0) {
            *kind_out = "command"; *idx_out = row; *disp_out = "send_command";
            if (get_active_dev_cmd_item(row, label, lcap, NULL, NULL, NULL, 0, NULL) < 0)
                snprintf(label, lcap, "Cmd %d", row);
            return (RG_COMMAND << 16) | row;
        }
        if (cmd_count <= 0 && act) {
            int dev = activity_card_device_at(act, act_bottom, y);
            if (dev >= 0) {
                *kind_out = "hero_device"; *idx_out = dev; *disp_out = "open_device";
                if (dev < g_rf_device_count) snprintf(label, lcap, "%s", g_rf_devices[dev].name);
                else snprintf(label, lcap, "Device %d", dev);
                return (RG_HERO_DEV << 16) | dev;
            }
        }
    } else if (g_current_view == VIEW_DEVICE_BROWSER) {
        int row = list_item_at(x, y);
        if (row >= 0) {
            if (g_browse_dev < 0) {
                *kind_out = "device_row"; *idx_out = row; *disp_out = "open_device";
                if (row < g_rf_device_count) snprintf(label, lcap, "%s", g_rf_devices[row].name);
                else snprintf(label, lcap, "Device %d", row);
                return (RG_DEV_ROW << 16) | row;
            }
            *kind_out = "device_cmd"; *idx_out = row; *disp_out = "device_browser_activate";
            snprintf(label, lcap, "Item %d", row);
            return (RG_DEV_CMD << 16) | row;
        }
    } else if (g_current_view == VIEW_NUMPAD) {
        int k = numpad_key_at(x, y);
        if (k >= 0) {
            static const char *const k_names[12] = {"1","2","3","4","5","6","7","8","9","-","0","Enter"};
            *kind_out = "numpad"; *idx_out = k; *disp_out = "send_numpad";
            snprintf(label, lcap, "%s", k < 12 ? k_names[k] : "?");
            return (RG_NUMPAD << 16) | k;
        }
    } else if (g_current_view == VIEW_FAVORITES) {
        int item = list_item_at(x, y);
        if (item >= 0) {
            *kind_out = "favorite"; *idx_out = item; *disp_out = "send_favorite";
            snprintf(label, lcap, "Fav %d", item);
            return (RG_FAVORITE << 16) | item;
        }
    } else if (g_current_view == VIEW_SETTINGS) {
#ifdef SIM_SETTINGS_ITEM_XY
        int i = settings_item_at(x, y);
#else
        int i = settings_item_at(y);
#endif
        if (i >= 0) {
            *kind_out = "setting"; *idx_out = i; *disp_out = "settings_action";
            snprintf(label, lcap, "Item %d", i);
            return (RG_SETTING << 16) | i;
        }
    } else if (g_current_view == VIEW_PAIRING) {
        int n = pair_opt_count();
        for (int i = 0; i < n; i++) {
#ifdef SIM_PAIR_OPT_Y
            int cy = pair_opt_y(i);
            int ch = PAIR_ACTION_H;
#else
            int cy = 42 + 114 + i * (40 + 10);
            int ch = 40;
#endif
            if (y >= cy && y < cy + ch) {
                *kind_out = "pairing_opt"; *idx_out = i; *disp_out = "pairing_action";
                snprintf(label, lcap, "Pair %d", i);
                return (RG_PAIR_OPT << 16) | i;
            }
        }
    } else if (g_current_view == VIEW_NOT_PAIRED) {
        if (y >= 190 && y <= 265 && x >= 16 && x <= FB_WIDTH - 16) {
            *kind_out = "pair_button"; *idx_out = 0; *disp_out = "open_pairing";
            snprintf(label, lcap, "Pair to Hub");
            return (RG_PAIR_BTN << 16) | 0;
        }
    }
    return 0;
}

API const char *probe_ui(int qx, int qy) {
    static char buf[32768];
    const char *views[]={"activities","commands","settings","pairing","unpaired","devices","numpad","favorites","gestures"};
    const char *overlay = NULL;
    if (ui_help_active()) overlay = "help";
#ifdef SIM_HAS_NETPAIR
    else if (ui_netpair_active()) overlay = "netpair";
#endif
#ifdef SIM_HAS_BTPAIR
    else if (ui_btpair_active()) overlay = "btpair";
#endif
    else if (ui_sleep_active()) overlay = "sleep";
    else if (g_menu_open) overlay = "menu";
    else if (g_link_panel_open) overlay = "link";
    const char *view_name = g_menu_open ? "menu" : g_link_panel_open ? "link" : views[g_current_view];
    bool locked = !g_touch_enabled || input_locked();
    bool pairable_heading = false;
#ifdef SIM_HAS_PAIRABLE
    pairable_heading = (g_current_view == VIEW_DEVICE_BROWSER && g_browse_dev >= 0 &&
                        g_browse_dev < g_rf_device_count && g_rf_devices[g_browse_dev].pairable);
#endif
    int scroll_px = g_current_view == VIEW_ACTIVITIES ? home_scroll_offset() : list_scroll_offset();
    int cmd_count = g_current_view == VIEW_DEVICES ? get_active_dev_cmd_count() : 0;
    size_t o = 0;
    o += (size_t)snprintf(buf + o, sizeof(buf) - o,
        "{\"view\":\"%s\",\"screen_on\":%s,\"locked\":%s,\"overlay_active\":%s%s%s,"
        "\"pairable_heading\":%s,\"settings_page\":%d,\"device\":%d,\"activity\":\"%s\","
        "\"scroll_px\":%d,\"cmd_count\":%d,\"regions\":[",
        view_name,
        g_screen_on ? "true" : "false",
        locked ? "true" : "false",
        overlay ? "\"" : "", overlay ? overlay : "null", overlay ? "\"" : "",
        pairable_heading ? "true" : "false",
        g_current_view == VIEW_SETTINGS ? (int)g_settings_subview : -1,
        g_browse_dev, g_active_activity_id, scroll_px, cmd_count);

    static sim_region_t regions[96];
    int nreg = 0;
    const char *pt_kind = NULL, *pt_disp = !g_screen_on ? "wake_only" : (locked ? "locked" : "none");
    int pt_idx = -1;
    char pt_label[64] = "";

    if (g_screen_on && !locked && !overlay) {
        header_layout_t hl;
        header_layout(&hl);
        bool footer = ui_footer_visible();
        const rf_activity_t *act = g_current_view == VIEW_DEVICES ? rf_activity_by_id(g_active_activity_id) : NULL;
        int act_bottom = g_current_view == VIEW_DEVICES ? activity_screen_bottom() : FB_HEIGHT;
        for (int y = 0; y < FB_HEIGHT; y++) {
            for (int x = 0; x < FB_WIDTH; x++) {
                const char *kind = NULL, *disp = "none";
                int idx = -1;
                char lab[64];
                int rk = probe_pixel(x, y, &hl, act, act_bottom, cmd_count, footer,
                                     &kind, &idx, &disp, lab, sizeof(lab));
                if (x == qx && y == qy) {
                    pt_kind = kind; pt_idx = idx; pt_disp = disp;
                    snprintf(pt_label, sizeof(pt_label), "%s", lab);
                }
                if (!rk) continue;
                int found = -1;
                for (int i = 0; i < nreg; i++) {
                    if (regions[i].key == rk) { found = i; break; }
                }
                if (found < 0 && nreg < 96) {
                    sim_region_t *r = &regions[nreg++];
                    r->key = rk; r->kind = kind; r->index = idx; r->dispatch = disp;
                    snprintf(r->label, sizeof(r->label), "%s", lab);
                    r->x0 = r->x1 = x; r->y0 = r->y1 = y; r->pixels = 1;
                } else if (found >= 0) {
                    sim_region_t *r = &regions[found];
                    if (x < r->x0) r->x0 = x;
                    if (x > r->x1) r->x1 = x;
                    if (y < r->y0) r->y0 = y;
                    if (y > r->y1) r->y1 = y;
                    r->pixels++;
                }
            }
        }
    }

    for (int i = 0; i < nreg && o + 240 < sizeof(buf); i++) {
        const sim_region_t *r = &regions[i];
        char esc[192];
        json_esc(esc, sizeof(esc), r->label);
        o += (size_t)snprintf(buf + o, sizeof(buf) - o,
            "%s{\"kind\":\"%s\",\"index\":%d,\"label\":\"%s\",\"dispatch\":\"%s\","
            "\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,\"pixels\":%d}",
            i ? "," : "", r->kind, r->index, esc, r->dispatch,
            r->x0, r->y0, r->x1 - r->x0 + 1, r->y1 - r->y0 + 1, r->pixels);
    }
    o += (size_t)snprintf(buf + o, sizeof(buf) - o, "]");

    if (qx >= 0 && qx < FB_WIDTH && qy >= 0 && qy < FB_HEIGHT) {
        uint16_t px = panel[qy * FB_WIDTH + qx];
        unsigned r5 = px >> 11, g6 = (px >> 5) & 63, b5 = px & 31;
        unsigned r8 = (r5 << 3) | (r5 >> 2);
        unsigned g8 = (g6 << 2) | (g6 >> 4);
        unsigned b8 = (b5 << 3) | (b5 >> 2);
        char esc[192];
        json_esc(esc, sizeof(esc), pt_label);
        o += (size_t)snprintf(buf + o, sizeof(buf) - o,
            ",\"point\":{\"x\":%d,\"y\":%d,\"rgb565\":\"0x%04X\",\"hex\":\"#%02X%02X%02X\","
            "\"kind\":%s%s%s,\"index\":%d,\"label\":\"%s\",\"dispatch\":\"%s\"}",
            qx, qy, (unsigned)px, r8, g8, b8,
            pt_kind ? "\"" : "", pt_kind ? pt_kind : "null", pt_kind ? "\"" : "",
            pt_idx, esc, pt_disp);
    }
    if (o + 2 < sizeof(buf)) { buf[o++] = '}'; buf[o] = '\0'; }
    return buf;
}
int main(void) { return 0; }

/* Test oracle for the first frame of an interrupted Back transition. */
API int matches_pop(const uint16_t *from,const uint16_t *to) {
    static uint16_t expected[FB_WIDTH * FB_HEIGHT];
#ifdef SIM_BLOCKING_TRANSITIONS
    transition_compose(TRANSITION_POP,from,to,expected,0);
#else
    transition_compose(TRANSITION_POP,from,to,expected,transition_progress(TRANSITION_POP,12));
#endif
#ifdef SIM_PAGE_DRAG
    /* The firmware blends the moving title and marker after transition_compose.
     * Check every pixel of the slide here. The settled test checks the full LCD. */
    size_t start = UI_CONTENT_Y * FB_WIDTH;
    return !memcmp(panel+start,expected+start,sizeof(panel)-start*sizeof(*panel));
#else
    return !memcmp(panel,expected,sizeof(panel));
#endif
}
