/* The system update over RF, the remote's side: remote_system.h */
#include "remote_system.h"
#include "remote_blob.h"
#include "remote_power.h"
#include "remote_state.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/sysinfo.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <unistd.h>

#define SYS_DIR         "/mnt/data/kernel6"
#define SYS_PART        SYS_DIR "/system.part" /* not in /tmp: larger than the free RAM */
#define SYS_NEW         SYS_DIR "/system.new"
#define SYS_BUSYBOX     SYS_DIR "/busybox"
#define SYS_UNCONFIRMED SYS_DIR "/rootfs.unconfirmed"
#define SYS_BY_RF       SYS_DIR "/system.rf"
#define SYS_CONFIRM_MS  (10u * 60u * 1000u)
/* besides the bundle and its unpacked files: the previous kernel (3 MB at most), the settings */
#define SYS_ROOM_BYTES  (6u * 1024u * 1024u)

static bool s_unconfirmed;
static uint64_t s_start_ms;

static uint8_t accept_system(uint8_t fmt, uint32_t size, uint32_t crc) {
    (void)crc;
    struct utsname un;
    if (fmt != RF_BLOB_FMT_TAR || uname(&un) != 0 || strncmp(un.release, "6.", 2) != 0 ||
        access(SYS_DIR "/init", F_OK) != 0)
        return RF_BLOB_BAD_KIND;
    if (access(SYS_UNCONFIRMED, F_OK) == 0) return RF_BLOB_BUSY;
    /* the restart at the end switches a remote on battery off, and a kernel write must not be cut */
    if (!remote_on_external_power()) return RF_BLOB_NO_POWER;
    struct statvfs sv;
    if (statvfs(SYS_DIR, &sv) != 0 ||
        (uint64_t)sv.f_bavail * sv.f_frsize < 2ull * size + SYS_ROOM_BYTES)
        return RF_BLOB_NO_SPACE;
    return RF_BLOB_OK;
}

static uint8_t install_system(const char *path, uint8_t *detail) {
    if (!remote_on_external_power()) return RF_BLOB_NO_POWER; /* taken off the cradle meanwhile */
    char cmd[512];
    snprintf(cmd, sizeof(cmd),
             "rm -rf " SYS_NEW " && mkdir " SYS_NEW " && " SYS_BUSYBOX " tar -xf %s -C " SYS_NEW
             " && sh " SYS_NEW "/install.sh check " SYS_NEW, path);
    int rc = system(cmd);
    if (rc != 0) {
        *detail = rc != -1 && WIFEXITED(rc) ? (uint8_t)WEXITSTATUS(rc) : 0xFF;
        if (system("rm -rf " SYS_NEW) != 0) printf("[!] System update: " SYS_NEW " not removed\n");
        return RF_BLOB_INSTALL_FAILED;
    }
    printf("[*] System update from the Hub: checked, installing\n");
    fflush(stdout);
    /* after this function's ACK, in a session of its own: it ends with a restart */
    rc = system("(sleep 3; [ -x /data/safe_reboot.sh ] && export SYS_REBOOT=/data/safe_reboot.sh; "
                "exec " SYS_BUSYBOX " setsid sh " SYS_NEW "/install.sh apply " SYS_NEW
                ") >/data/system_update.log 2>&1 &");
    return rc == 0 ? RF_BLOB_OK : RF_BLOB_INSTALL_FAILED;
}

static const remote_blob_kind_t s_kind = { RF_BLOB_KIND_SYSTEM, SYS_PART, accept_system, install_system };

void remote_system_init(void) {
    unlink(SYS_PART); /* of an earlier run: its chunk list is gone, it cannot be resumed */
    s_unconfirmed = access(SYS_BY_RF, F_OK) == 0 && access(SYS_UNCONFIRMED, F_OK) == 0;
    /* system.new of a refused or cut install, from before this boot (a running install.sh apply
     * changes it after the boot) */
    struct stat st;
    struct sysinfo si;
    if (stat(SYS_NEW, &st) == 0 && sysinfo(&si) == 0 && st.st_mtime < time(NULL) - si.uptime &&
        system("rm -rf " SYS_NEW) != 0)
        printf("[!] System update: " SYS_NEW " not removed\n");
    /* confirmed by something else (the USB installer), or a cut after the confirm's first sync:
     * a later unconfirmed update would write this kernel.old back next to a newer root file system */
    if (access(SYS_UNCONFIRMED, F_OK) != 0 && access(SYS_DIR "/rootfs.sqfs.new", F_OK) != 0 &&
        access(SYS_DIR "/rootfs.sqfs.staged", F_OK) != 0 && access(SYS_NEW, F_OK) != 0 &&
        (access(SYS_DIR "/kernel.old", F_OK) == 0 || access(SYS_BY_RF, F_OK) == 0)) {
        unlink(SYS_DIR "/kernel.old");
        unlink(SYS_DIR "/kernel.old.md5");
        unlink(SYS_BY_RF);
        sync();
    }
    s_start_ms = get_monotonic_ms();
    remote_blob_register(&s_kind);
}

void remote_system_tick(uint64_t now_ms) {
    if (!s_unconfirmed) return;
    if (g_last_hub_frame_ms) {
        s_unconfirmed = false;
        /* the mark first: without it a kernel.old left by a cut is never written back */
        unlink(SYS_UNCONFIRMED);
        sync();
        unlink(SYS_DIR "/kernel.old");
        unlink(SYS_DIR "/kernel.old.md5");
        unlink(SYS_BY_RF);
        sync();
        printf("[+] The system from the last update works: confirmed\n");
    } else if (now_ms - s_start_ms > SYS_CONFIRM_MS && remote_on_external_power()) {
        s_unconfirmed = false;
        printf("[-] No Hub since the system update: restarting into the previous system\n");
        fflush(stdout);
        if (system("if [ -x /data/safe_reboot.sh ]; then /data/safe_reboot.sh; else reboot; fi >/dev/null 2>&1 &") != 0)
            printf("[-] The restart did not start\n");
    }
}
