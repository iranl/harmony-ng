#ifndef HARMONY_REMOTE_CONFIG_H
#define HARMONY_REMOTE_CONFIG_H

#include "remote_state.h"

#ifdef __cplusplus
extern "C" {
#endif

void load_settings_conf(void);
void save_settings_conf(void);
/* The accelerometer rates the Settings screen and the web UI offer: 10, 25, 50, 100 Hz */
void load_rf_config(void);
/* Builds the home screen's activity list and icon paths from the received RF config */
void build_activity_list(void);
/* Activity starts on this remote, which order the home screen when "most used first" is chosen */
void load_activity_usage(void);
void record_activity_start(const char *id);
void flush_activity_usage(void);
void save_rf_config(void);
void load_activities(void);
void init_act_triggers(void);
/* A hard key that starts or stops an activity or opens its Help (atype 0x02, 0x03, 0x04) */
void add_act_trigger(const rf_button_t *b);
void resolve_activity_icon_for_id(const char *activity_id, uint16_t icon_id, const char *image_key,
                                  const char *name, char *out, size_t len);
void resolve_activity_icon(uint16_t icon_id, const char *image_key, const char *clean_name, char *out_path, size_t max_len);
bool resolve_device_icon(uint16_t icon_id, const char *icon_key, const char *dev_name, const char *dev_id, char *out_path, size_t max_len);
/* The icon of a Home Assistant device's kind (group), for one with no icon of its own */
bool resolve_ha_type_icon(const char *group, char *out_path, size_t max_len);
/* resolve_device_icon, with the kind's icon for a Home Assistant device without its own */
bool resolve_device_icon_ha(uint16_t icon_id, const char *icon_key, const char *dev_name, const char *dev_id,
                            const char *ha_group, char *out_path, size_t max_len);
bool resolve_button_icon(const char *icon_key, const char *label, char *out_path, size_t max_len);
/* The image of an on-screen button's icon id (RF_MSG_BUTTON_ICON): a custom icon the Hub sent
 * (0x8000 set, /data/assets/custom/<id>.png) or a stock image; false for 0 or a missing file */
bool resolve_button_icon_id(uint16_t icon_id, char *out_path, size_t max_len);
/* Switches to a theme and redraws: icon paths and the wallpaper depend on it */
void apply_theme(const char *name);
/* Loads a theme in use again from its files (a plugin theme was replaced) */
void theme_reload(const char *name);
bool theme_schedule_is_night(int hour, int start, int end);
void theme_schedule_tick(time_t now);
void map_icon_type_to_str(uint8_t type, const char *name, char *out, size_t out_len);

#ifdef __cplusplus
}
#endif

#endif /* HARMONY_REMOTE_CONFIG_H */
