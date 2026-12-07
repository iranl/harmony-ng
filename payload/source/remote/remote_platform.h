#ifndef HARMONY_REMOTE_PLATFORM_H
#define HARMONY_REMOTE_PLATFORM_H

/*
 * <data_dir>/platform tells init.sh and rcS.local whether the remote_ui in <data_dir> runs on the
 * stock kernel ("v4") or needs the Linux 6.18 system ("v4-time64", ota_source.h). The installers
 * write it, but an RF update or an install by an older tool does not: a remote_ui that runs knows
 * its own platform, and one that cannot run never gets here, so it records it at start when the
 * file differs (written to platform.tmp, synced, renamed).
 *
 * Only for a remote_ui installed under <data_dir>/ (exe_path, from /proc/self/exe; also the
 * remote_ui.bak fallback): a test build run from /tmp must not change what init.sh starts after a
 * rollback.
 *
 * Returns 1 when the file was written, 0 when it already named the platform or exe_path is not
 * under data_dir, -1 when it could not be written.
 */
int remote_record_platform(const char *exe_path, const char *data_dir, const char *platform);

#endif
