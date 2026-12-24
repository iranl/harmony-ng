/* Host implementation of the remote's hardware interfaces for the screen renderer.
 * Drawing code only reads state; the RF, power and display calls it can reach do nothing here. */
#include "remote_state.h"
#include "remote_ui.h"
#include "remote_power.h"
#include "remote_rf.h"
#include "remote_present.h"

char g_timezone_str[64] = "UTC0";
uint8_t g_remote_skin_id = 0;   /* render_load() sets it from --skin */
time_t g_host_wall_time = 0;

time_t ui_wall_time(void) { return g_host_wall_time ? g_host_wall_time : time(NULL); }
void read_remote_battery(void) {}
bool is_remote_docked(void) { return strcmp(g_battery_info.powersource, "usb") == 0; }
bool remote_on_external_power(void) { return is_remote_docked() || g_battery_info.charging; }
void expand_timezone(const char *in, char *out, size_t out_sz) { snprintf(out, out_sz, "%s", in); }
void fb_set_blank(bool blank) { (void)blank; }
bool fb_present(const uint16_t *frame, bool wait_vsync) { (void)frame; (void)wait_vsync; return false; }
void fb_present_rect(const uint16_t *frame, int x, int y, int w, int h) { (void)frame; (void)x; (void)y; (void)w; (void)h; }
bool fb_can_animate(void) { return false; }
bool frame_timing_enabled(void) { return false; }
void frame_timing_record(const frame_timing_t *t) { (void)t; }
void set_backlight_level(int level) { (void)level; }
void trigger_manual_suspend_to_ram(void) {}
void remote_hardware_cleanup(void) {}
void init_gyro_interrupt(void) {}
void remote_haptic_tap(void) {}
bool remote_held_key_info(uint16_t *code_out, uint64_t *held_ms_out, unsigned *ticks_out) {
    (void)code_out; (void)held_ms_out; (void)ticks_out;
    return false;
}

int build_combined_activity_sequence(const char *from_id, const char *to_id, rf_act_step_t *out_steps,
                                     int max_steps, uint32_t *out_total_ms) {
    (void)from_id; (void)to_id; (void)out_steps; (void)max_steps;
    if (out_total_ms) *out_total_ms = 0;
    return 0;
}
int rf_send_frame(rf_frame_t *frame) { (void)frame; return 0; }
void rf_send_activity_start(const char *act_id) { (void)act_id; }
void rf_send_activity_request(const char *act_id, uint8_t flags) {
    (void)act_id;
    (void)flags;
}
void rf_send_help_request(const char *act_id) { (void)act_id; }
void rf_send_help_answer(const char *dev_id, bool on) { (void)dev_id; (void)on; }
uint8_t g_host_fix_nr; /* the number the Hub's answer has to repeat */
void rf_send_fix_request(uint8_t op, const char *act_id, const char *dev_id, uint8_t nr) {
    (void)op; (void)act_id; (void)dev_id;
    g_host_fix_nr = nr;
}
void rf_send_sleep_request(const char *act_id, uint16_t minutes) { (void)act_id; (void)minutes; }
void rf_send_full_sync_request(void) {}
void rf_send_screen_button_press(const char *act_id, uint8_t btn_idx, const char *label) {
    (void)act_id; (void)btn_idx; (void)label;
}
void rf_send_favorite_button_press(const char *act_id, uint8_t btn_idx, const char *label) {
    (void)act_id; (void)btn_idx; (void)label;
}
void rf_send_screen_button_action(const char *act_id, uint8_t btn_idx, const char *label, bool is_fav, uint8_t action_flag) {
    (void)act_id; (void)btn_idx; (void)label; (void)is_fav; (void)action_flag;
}
void rf_send_button_event(uint16_t key_code, int value) { (void)key_code; (void)value; }
/* IR from the remote (remote_ir.h): none in the renderer */
uint8_t remote_ir_device_cmd(const char *dev_id, uint8_t idx, int value) { (void)dev_id; (void)idx; (void)value; return 0; }
uint32_t remote_ir_caps(void) { return 0; }
void ui_ir_learn_open(void) {}
void ui_ir_learn_close(void) {}
void ui_ir_learn_info(ir_learn_info_t *info) { memset(info, 0, sizeof(*info)); }
int ui_ir_learn_button_count(void) { return 1; }
void ui_ir_learn_action(int idx) { (void)idx; }
void remote_key_tap(uint16_t rf_code) { (void)rf_code; }
bool remote_key_down(uint16_t rf_code) { (void)rf_code; return false; }
void remote_key_up(uint16_t rf_code) { (void)rf_code; }
void rf_send_sync_query(void) {}
void rf_query_device_info(void) {}
void rf_start_pairing(void) {}
void rf_stop_pairing(void) {}
void rf_unpair(void) {}
void send_remote_config_backup_rf(void) {}
void send_version_report_rf(void) {}
