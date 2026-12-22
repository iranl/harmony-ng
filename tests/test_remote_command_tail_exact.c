#include "remote/remote_state.h"
#include "remote/remote_rf_sync.h"
#include "remote/remote_config.h"
#include "remote/remote_rf.h"
#include <unistd.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>
int main(void) {
 const char *name="מפזר חום סלון";
 assert(strlen(name)==24);
 int radio[2]; assert(pipe(radio) == 0); g_rf_fd=radio[1];
 send_version_report_rf();
 unsigned char report[32]; assert(read(radio[0],report,32)==32);
 assert(report[5]==RF_MSG_VERSION_REPORT);
 assert((report[16] & (RF_CAP9_CMD_LABELS | RF_CAP9_DEVICE_ICONS)) == (RF_CAP9_CMD_LABELS | RF_CAP9_DEVICE_ICONS));
 assert(report[14] & (RF_CAP_NAV_KEYS >> 16));
 close(radio[0]); close(radio[1]);
 g_rf_fd=-1;
 g_rf_device_count=1;
 strcpy(g_rf_devices[0].id,"4");
 strcpy(g_rf_devices[0].name,"Home Assistant");
 rf_frame_t f={.msg_type=RF_MSG_DEVICE_CMD_CHUNK,.dev_slot=1};
 f.payload[2]=1;
 memcpy(f.payload+3,name,22);
 handle_hub_frame_remote(&f);
 assert(!strcmp(cmd_display_name(&g_rf_dev_cmds[0]),"מפזר חום סלו"));
 puts("PASS: first 22-byte packet reproduces photographed truncation");
 g_rf_dev_cmds[0].icon_id=42; g_rf_dev_cmds[0].flags=RF_BTN_FLAG_CONFIRM;
 memset(&f,0,sizeof f);
 f.msg_type=RF_MSG_NAME_TAIL_CHUNK; f.dev_slot=1;
 f.payload[0]=RF_CMD_TAIL_KIND; f.payload[3]=22;
 memcpy(f.payload+4,name+22,2);
 handle_hub_frame_remote(&f);
 assert(!strcmp(cmd_display_name(&g_rf_dev_cmds[0]),name));
 handle_hub_frame_remote(&f);
 assert(!strcmp(cmd_display_name(&g_rf_dev_cmds[0]),name));
 save_rf_config(); g_rf_dev_cmd_count=0;
 load_rf_config();
 assert(g_rf_dev_cmd_count==1);
 assert(!strcmp(cmd_display_name(&g_rf_dev_cmds[0]),name));
 assert(g_rf_dev_cmds[0].icon_id==42 && g_rf_dev_cmds[0].flags==RF_BTN_FLAG_CONFIRM);
 puts("PASS: continuation packet restores full exact name, including retry and saved config reload");
}
