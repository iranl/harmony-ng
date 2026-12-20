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
