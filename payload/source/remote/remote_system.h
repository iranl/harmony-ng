#ifndef REMOTE_SYSTEM_H
#define REMOTE_SYSTEM_H

/* A new Linux 6.18 system (kernel and root file system) from the Hub over RF: the receiver of
 * RF_BLOB_KIND_SYSTEM. The bundle's own install.sh (build/kernel6_remote/system_install.sh)
 * checks and installs it and restarts the remote; /kernel6/init goes back to the previous system
 * when remote_system_tick() has not confirmed the new one before the next start. */

#include <stdint.h>

/* From remote_ui's start */
void remote_system_init(void);

/* Main loop: confirms a system installed over RF once a frame of the Hub has arrived in it; without
 * one for 10 minutes on external power it restarts the remote, which brings the previous one back */
void remote_system_tick(uint64_t now_ms);

#endif
