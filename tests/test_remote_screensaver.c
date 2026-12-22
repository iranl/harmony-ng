#define _GNU_SOURCE
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include "remote/remote_screensaver.h"
#include "remote/remote_state.h"
#include "remote/remote_ui.h"
#include "remote/remote_fb.h"
#include "remote/remote_power.h"
#include "remote/remote_input.h"
#include "remote/remote_config.h"
#include "remote/remote_clock_touch.h"
static bool plugged, blocked;
static int dim, writes, source_reads, transitions, button_writes;
static pthread_t ui_thread;
void __wrap_transition_reset(void) {
 assert(pthread_equal(pthread_self(), ui_thread)); transitions++;
}
void __wrap_remote_refresh_button_backlight(void) {
 assert(pthread_equal(pthread_self(), ui_thread)); button_writes++;
}
static void *worker_notice(void *unused) {
 (void)unused;
 show_notice("Hub unpaired this remote", 4000);
 return NULL;
}
static void *worker_dismiss(void *unused) {
 (void)unused;
 remote_saver_dismiss();
 remote_saver_dismiss(); /* coalesced, not two display updates */
 return NULL;
}
static void run_worker(void *(*fn)(void *)) {
 pthread_t worker;
 assert(pthread_create(&worker, NULL, fn, NULL) == 0);
 assert(pthread_join(worker, NULL) == 0);
}
bool __wrap_remote_on_external_power(void) { source_reads++; return plugged; }
bool __wrap_remote_suspend_blocked(void) { return blocked; }
void __wrap_set_backlight_level(int level) { assert(pthread_equal(pthread_self(), ui_thread)); dim=level;writes++; }
void __wrap_fb_set_blank(bool blank) { g_screen_on=!blank; if(!blank)__wrap_set_backlight_level(remote_saver_active()?g_saver_dim:g_brightness_val); }
void __real_fb_draw_text_aa(int,int,const char*,uint16_t,const font_aa_t*);
void __wrap_fb_draw_text_aa(int x,int y,const char*s,uint16_t c,const font_aa_t*f) {
 assert(x>=0 && x+fb_text_width_aa(s,f)<=240 && y>=0 && y+f->height<=320);
 __real_fb_draw_text_aa(x,y,s,c,f);
}
int main(void) {
 ui_thread = pthread_self();
 assert(remote_saver_init_resume());
 assert(g_saver_enabled==0);
 const char *sundays[REMOTE_LANG_COUNT]={"Sunday","Sonntag","Dimanche","Zondag","Domingo","Domenica","יום ראשון"};
 const char *march[REMOTE_LANG_COUNT]={"March","Maerz","Mars","Maart","Marzo","Marzo","מרץ"};
 for(int lang=0;lang<REMOTE_LANG_COUNT;lang++) {
  assert(strcmp(tr_lang(STR_SAVER_DAY_0,lang),sundays[lang])==0);
  assert(strcmp(tr_lang(STR_SAVER_MONTH_2,lang),march[lang])==0);
  for(int id=STR_SAVER;id<STR_COUNT;id++) assert(tr_lang(id,lang)[0]);
 }

 time_t now=time(NULL);g_last_activity_time=now-40;g_screen_on=true;g_brightness_val=4;
 g_saver_enabled=1;g_saver_delay=30;g_saver_dim=1;g_saver_style=1;
 /* Disconnected, unknown source, disabled and active input must never start it. */
 plugged=false;remote_saver_tick(now++);assert(!remote_saver_active());
 plugged=true;g_saver_enabled=0;remote_saver_tick(now++);assert(!remote_saver_active());
 g_saver_enabled=1;blocked=true;remote_saver_tick(now++);assert(!remote_saver_active());
 blocked=false;g_touch_is_down=true;remote_saver_tick(now++);assert(!remote_saver_active());g_touch_is_down=false;
 g_last_activity_time=now;remote_saver_tick(now++);assert(!remote_saver_active());
 g_last_activity_time=now-40;g_screen_on=false;remote_saver_tick(now++);
 assert(remote_saver_active() && g_screen_on && dim==1);
 int oldwrites=writes,oldreads=source_reads;
 remote_saver_tick(now-1);assert(writes==oldwrites && source_reads==oldreads);
 /* Full battery / charging flag off still uses the confirmed external source. */
 g_battery_info.charging=false;g_battery_info.percent=100;remote_saver_tick(now++);assert(remote_saver_active());
 g_screen_dirty=false;remote_saver_tick(now+60);assert(g_screen_dirty && writes==oldwrites);now+=61;
 /* A whole first touch is swallowed, even if normal touch-wake-only is disabled. */
 remote_touch_wake_t gate={0};bool wake;
 struct input_event e={.type=EV_ABS,.code=ABS_X,.value=100};
 assert(remote_touch_wake_filter(&gate,&e,g_screen_on&&!remote_saver_active(),remote_saver_active(),true,&wake)&&wake);
 remote_saver_dismiss();assert(!remote_saver_active() && dim==4);
 e.type=EV_KEY;e.code=BTN_TOUCH;e.value=1;assert(remote_touch_wake_filter(&gate,&e,true,false,true,&wake));
 e.value=0;assert(remote_touch_wake_filter(&gate,&e,true,false,true,&wake));
 e.type=EV_SYN;e.code=SYN_REPORT;assert(remote_touch_wake_filter(&gate,&e,true,false,true,&wake));
 e.type=EV_KEY;e.code=BTN_TOUCH;e.value=1;assert(!remote_touch_wake_filter(&gate,&e,true,false,true,&wake));
 /* Manual preview is immediate on battery, even disabled and not idle. */
 g_saver_enabled=0;plugged=false;g_last_activity_time=now;g_saver_delay=300;
 for(int style=1;style<=7;style++) {
  g_saver_style=style;
  assert(remote_saver_preview(now));assert(g_saver_enabled==0 && remote_saver_active());
  assert(remote_saver_holds_display());
  remote_saver_tick(now++);assert(remote_saver_active());
  remote_saver_tick(now+600);now+=601;assert(remote_saver_active() && remote_saver_holds_display());
  remote_saver_dismiss();assert(!remote_saver_active() && dim==4);
 }
 /* Automatic mode still refuses battery, and exits if the charger is removed. */
 g_saver_enabled=1;g_saver_delay=30;g_last_activity_time=now-40;
 remote_saver_tick(now++);assert(!remote_saver_active());
 plugged=true;remote_saver_tick(now++);assert(remote_saver_active());
 plugged=false;assert(!remote_saver_holds_display());remote_saver_tick(now++);assert(!remote_saver_active());
 /* Updates/pairing still block a manual preview. */
 blocked=true;assert(!remote_saver_preview(now));blocked=false;
 /* Deep-sleep wake must notify select, then open clock on the UI thread. */
 assert(remote_saver_init_resume());assert(remote_saver_resume_fd() >= 0);
 g_saver_enabled=1;g_gyro_enabled=true;g_screen_on=false;plugged=false;g_timeout_seconds=10;
 const char *normal_reasons[]={"key","touch","alarm","lowbatt","unreadable"};
 for(int i=0;i<5;i++) assert(!remote_saver_request_resume(normal_reasons[i]));
 assert(remote_saver_request_resume("none"));assert(!g_screen_on);
 fd_set ready;FD_ZERO(&ready);FD_SET(remote_saver_resume_fd(),&ready);
 struct timeval instant={0,0};
 assert(select(remote_saver_resume_fd()+1,&ready,NULL,NULL,&instant)==1);
 remote_saver_tick(now++);assert(remote_saver_active() && g_screen_on);
 reset_idle_timer();assert(remote_saver_active());
 remote_saver_tick(now+11);now+=12;assert(!remote_saver_active() && !g_screen_on);
 g_saver_enabled=0;assert(!remote_saver_request_resume("none"));g_saver_enabled=1;
 g_gyro_enabled=false;assert(!remote_saver_request_resume("none"));g_gyro_enabled=true;
 plugged=true;assert(!remote_saver_request_resume("none"));plugged=false;
 /* If real input lights the screen before dispatch, do not replace its UI. */
 assert(remote_saver_request_resume("none"));g_screen_on=true;
 remote_saver_tick(now++);assert(!remote_saver_active());
 /* Sensor refresh/release events must not count as touching the clock. */
 struct input_event noise={.type=EV_KEY,.code=102,.value=0};
 assert(remote_saver_idle_input(&noise));
 noise.code=364;assert(remote_saver_idle_input(&noise));
 noise.code=BTN_TOUCH;assert(remote_saver_idle_input(&noise));
 noise.type=EV_ABS;noise.code=ABS_X;noise.value=123;assert(remote_saver_idle_input(&noise));
 noise.code=ABS_Y;assert(remote_saver_idle_input(&noise));
 noise.code=ABS_PRESSURE;noise.value=0;assert(remote_saver_idle_input(&noise));
 noise.value=10;assert(!remote_saver_idle_input(&noise));
 noise.type=EV_KEY;noise.code=BTN_TOUCH;noise.value=1;assert(!remote_saver_idle_input(&noise));
 noise.code=102;assert(!remote_saver_idle_input(&noise));
 /* Lift opens a clock only with both settings enabled, on battery and screen off. */
 g_saver_enabled=1;g_gyro_enabled=true;plugged=false;g_timeout_seconds=15;
 for(int style=1;style<=7;style++) {
  g_saver_style=style;g_screen_on=false;
  assert(remote_saver_motion_wake(now));assert(remote_saver_active() && g_screen_on);
  assert(remote_saver_holds_display() && dim==1);
  time_t before = g_last_activity_time;
  reset_idle_timer(); /* late generic wake or RF activity sync */
  assert(remote_saver_active() && g_last_activity_time == before);
  remote_saver_tick(now+10);assert(remote_saver_active());
  remote_saver_tick(now+16);assert(!remote_saver_active() && !g_screen_on);
  now+=20;remote_saver_tick(now++);assert(!remote_saver_active());
 }
 for(int gate=0;gate<5;gate++) {
  g_saver_enabled=gate!=0;g_gyro_enabled=gate!=1;plugged=gate==2;
  blocked=gate==3;g_screen_on=gate==4;
  assert(!remote_saver_motion_wake(now));assert(!remote_saver_active());
 }
 g_saver_enabled=1;g_gyro_enabled=true;plugged=false;blocked=false;g_screen_on=false;
 assert(remote_saver_motion_wake(now));reset_input_idle_timer();assert(g_screen_on && !remote_saver_active());
 assert(remote_saver_preview(now));
 show_notice("Hub unpaired this remote", 4000);
 assert(!remote_saver_active());
 /* A real worker notice must only queue dismissal, including within the same
  * second as a prior tick. All transition/backlight writes run on main. */
 assert(remote_saver_preview(now));
 remote_saver_tick(now);
 oldwrites = writes;
 int oldtransitions = transitions, oldbuttons = button_writes;
 run_worker(worker_notice);
 assert(remote_saver_active() && dim == 1);
 assert(writes == oldwrites && transitions == oldtransitions && button_writes == oldbuttons);
 FD_ZERO(&ready); FD_SET(remote_saver_resume_fd(), &ready);
 instant.tv_sec = instant.tv_usec = 0;
 assert(select(remote_saver_resume_fd()+1, &ready, NULL, NULL, &instant) == 1);
 remote_saver_tick(now); /* must bypass the same-second throttle */
 assert(!remote_saver_active() && dim == 4);
 assert(writes == oldwrites+1 && transitions == oldtransitions+1 && button_writes == oldbuttons+1);
 remote_saver_tick(now);
 assert(writes == oldwrites+1 && transitions == oldtransitions+1);
 /* A dismiss with no active clock must not be mistaken for a lift wake. */
 g_screen_on=false;
 run_worker(worker_dismiss);
 remote_saver_tick(now++);
 assert(!remote_saver_active() && !g_screen_on);
 /* A prompt takes precedence over a queued lift request. */
 assert(remote_saver_request_resume("none"));
 run_worker(worker_dismiss);
 remote_saver_tick(now++);
 assert(!remote_saver_active() && !g_screen_on);
 /* Local dismissal consumes a pending worker request immediately; no stale
  * request may dismiss a later preview. Pipe notification bytes are harmless. */
 assert(remote_saver_preview(now));
 run_worker(worker_dismiss);
 remote_saver_dismiss();
 assert(!remote_saver_active());
 assert(remote_saver_preview(now));
 remote_saver_tick(now++);
 assert(remote_saver_active());
 remote_saver_dismiss();
 /* Persist all combinations, display geometry and settings actions. */
 g_fb_mem=calloc(1,FB_SIZE);g_fb_size=FB_SIZE;g_rf_fd=-1;
 for(int lang=0;lang<REMOTE_LANG_COUNT;lang++)for(int style=1;style<=7;style++)for(int level=1;level<=2;level++) {
  g_language=lang;g_saver_style=style;g_saver_dim=level;
  g_settings_subview=SETTINGS_VIEW_SCREENSAVER;render_settings_screen();
  save_settings_conf();g_saver_style=0;g_saver_dim=0;load_settings_conf();assert(g_saver_style==style&&g_saver_dim==level);
  for(int hour=0;hour<24;hour++) {
   struct tm t={.tm_year=126,.tm_mon=11,.tm_mday=18,.tm_hour=hour,.tm_min=45};
   remote_saver_render(mktime(&t));
  }
  if(lang==REMOTE_LANG_HE && level==1) {
   struct tm sample={.tm_year=126,.tm_mon=11,.tm_mday=18,.tm_hour=21,.tm_min=45};
   remote_saver_render(mktime(&sample));

  }
 }
 assert(get_settings_sub_count()==5);
 for(int row=0;row<5;row++) {
  int hits=0;
  for(int y=SETTINGS_LIST_Y;y<318;y++) if(settings_item_at(120, y)==row) hits++;
  assert(hits>=25);
 }
 g_saver_style=7;execute_settings_action(1);assert(g_saver_style==1);
 g_saver_dim=2;execute_settings_action(3);assert(g_saver_dim==1);
 for(int i=0;i<4;i++)execute_settings_action(2);assert(g_saver_delay==30);
 g_current_view=VIEW_SETTINGS; handle_navigation_key(158,1);
 assert(g_settings_subview==SETTINGS_VIEW_POWER&&g_selected_sub_item==6);
 execute_settings_action(6);assert(g_settings_subview==SETTINGS_VIEW_SCREENSAVER);
 FILE*f=fopen(SETTINGS_CONFIG_FILE,"w");assert(f);fputs("saver_style=99\nsaver_delay=-1\nsaver_dim=99\nsaver_enabled=3\n",f);fclose(f);load_settings_conf();
 assert(g_saver_style==1&&g_saver_delay==30&&g_saver_dim==1&&g_saver_enabled==0);
 free(g_fb_mem);
 puts("PASS: lift wake with enable gates, seven-style battery timeout, charging/idle gates, fail-closed power, full charge, dim enter/exit, minute refresh, full touch swallow, 2352 renders, persistence, menu geometry, invalid settings");
}
