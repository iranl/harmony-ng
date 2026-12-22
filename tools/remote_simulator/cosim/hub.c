/* Sealed test only. Receive an already-connected Unix socket, never open a device. */
#undef main
#include "rf_state.h"
#include "rf_spi.h"
#include "rf_keymap.h"
#include "rf_sync.h"
#include <sys/socket.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(void) {
    const char *fd=getenv("SIM_SOCKET");
    if (!fd || !getenv("HARMONY_MOCK_DIR")) return 1;
    g_rf_fd=atoi(fd);
    struct sockaddr_storage addr;
    socklen_t len=sizeof(addr);
    if (getpeername(g_rf_fd,(struct sockaddr *)&addr,&len) || addr.ss_family!=AF_UNIX) return 2;
    pthread_t rx,dispatch;
    if(pthread_create(&rx,NULL,rx_worker,NULL) || pthread_create(&dispatch,NULL,dispatch_worker,NULL)) return 3;
    char activity[8];
    /* The test supervisor supplies the daemon's settled activity, in place of a periodic poll. */
    if (!fgets(activity,sizeof(activity),stdin) || strcmp(activity,"1\n")) return 4;
    activity[1]=0;
    if(!g_has_paired_device) return 5;
    rf_send_hub_activity_sync_slot(activity,2,1,RF_ACT_SYNC_COMPLETE);
    return 0;
}
