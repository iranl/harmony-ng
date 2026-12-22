#include "remote_plugin_app.h"

#include <stdio.h>

int remote_plugin_app_install_check(const char *dir, const rpkg_manifest_t *m, char *err, size_t err_sz) {
    (void)dir;
    (void)m;
    snprintf(err, err_sz, "this remote installs themes only");
    return RF_PLUGIN_ERR_TYPE;
}

void remote_plugin_app_prepare_data(const char *data_dir) { (void)data_dir; }
bool remote_plugin_app_running(const char *id) { (void)id; return false; }

int remote_plugin_app_launch(const char *id, int entry, const char *args, bool from_hub) {
    (void)id; (void)entry; (void)args; (void)from_hub;
    return RF_PLUGIN_ERR_TYPE;
}

int remote_plugin_app_stop_id(const char *id) { (void)id; return RF_PLUGIN_ERR_NOT_FOUND; }
int remote_plugin_app_prompt(const char *id, int reason) { (void)id; (void)reason; return RF_PLUGIN_ERR_TYPE; }
void remote_plugin_app_rf_data(const rf_frame_t *f) { (void)f; }
void remote_plugin_app_tick(void) {}
