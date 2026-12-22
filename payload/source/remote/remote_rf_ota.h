#ifndef HARMONY_REMOTE_RF_OTA_H
#define HARMONY_REMOTE_RF_OTA_H

#include "remote_state.h"

#ifdef __cplusplus
extern "C" {
#endif

bool handle_ota_frame(const rf_frame_t *f);
/* A raw 32-byte RF_OTA_DATA frame (header 0x60) from the Hub, windowed transfer; OTA mode only */
void handle_ota_data_frame(const uint8_t *pkt);
/* Enter or leave OTA mode: sets g_is_ota_updating and the CC2544 power mode */
void ota_set_updating(bool on);
/* CC2544 power mode (RF_PM_ACTIVE / RF_PM_TRANSFER), also used by the streamed config push */
void remote_rf_set_power_mode(uint8_t mode);
/* The main loop's check: a transfer without a chunk for 60 s leaves OTA mode (the progress stays
 * saved for a resume). Tested again under g_ota_lock, and skipped while the RF thread holds it. */
void ota_check_timeout(void);
bool handle_icon_frame(const rf_frame_t *f);
/* Display data is copied separately from the receive lock. An install can
 * hold that lock through hashing, file replacement and the final frame. */
typedef enum { OTA_RECEIVING, OTA_CHECKING, OTA_INSTALLING, OTA_RESTARTING } ota_stage_t;
typedef struct {
    ota_stage_t stage;
    uint32_t received, total;
    uint64_t last_packet_ms;
} ota_progress_t;
#define OTA_FRAME_MS 100
#define OTA_TRANSFER_REDRAW_MS 500
void ota_publish_progress(ota_stage_t stage);
ota_progress_t ota_progress(void);
/* Install helpers (exposed for tests). ota_stage_file copies src to dst, a new file on the
 * file system of the install target, after checking that dst's directory keeps free_margin bytes
 * free, and fsyncs it; ota_replace_file renames new_path over path (with bak_path, when given,
 * as a hard link to the old file). Both return 0 on success, -1 on failure (dst removed). */
int ota_sync_file(const char *path);
int ota_stage_file(const char *src, const char *dst, uint64_t free_margin);
int ota_replace_file(const char *new_path, const char *path, const char *bak_path);
/* ota_replace_file for the binary, except that bak_path is kept as it is when self_exe (the
 * running binary, /proc/self/exe) is that backup file */
int ota_install_binary(const char *new_path, const char *path, const char *bak_path, const char *self_exe);
/* Files of a package installed next to the binary (rcS.local, *.sh, remote_sync): each target
 * gets <dst>.new by ota_stage_files (all or none: a failure removes the ones already staged) and
 * then ota_commit_files renames them over their targets, keeping the old one as <dst>.bak.
 * ota_package_files lists them (returns the count, -1 on error). */
#define OTA_PATH_MAX 160
#define OTA_MAX_PKG_FILES 24
typedef struct {
    char src[OTA_PATH_MAX];
    char dst[OTA_PATH_MAX];
} ota_file_t;
int ota_package_files(const char *pkg_dir, const char *data_dir, const char *initd_dir, ota_file_t *files, int max);
int ota_stage_files(const ota_file_t *files, int n, uint64_t free_margin);
/* The ELF interpreter (PT_INTERP) of the program at path: 1 and interp set for a dynamic
 * program, 0 for a static one, -1 when it is no 32-bit little-endian ELF or its program headers
 * cannot be read. interp may be NULL. */
int ota_elf_interp(const char *path, char *interp, size_t interp_sz);
/* The program at path can start here as far as its loader goes: a static program (no
 * PT_INTERP), or one whose loader (PT_INTERP, below root: "" on the remote) exists. False for a
 * 32-bit ELF whose program headers cannot be read. */
bool ota_elf_loader_present(const char *path, const char *root);
/* path --check exits 0 within timeout_ms (killed after it): remote_main.c returns at once for
 * --check, so a shared-library build that gets there has its loader, its libraries and, linked
 * with -z now, every symbol */
bool ota_program_check_runs(const char *path, int timeout_ms);
/* A new remote_ui before it replaces the installed one: OTA_BIN_OK, OTA_BIN_NOT_ELF (a corrupt
 * transfer), or OTA_BIN_WONT_RUN (a shared-library build whose loader is missing below root or
 * that does not pass --check: sent to a root file system without its C library, or with another
 * version of it) */
#define OTA_BIN_OK 0
#define OTA_BIN_NOT_ELF 1
#define OTA_BIN_WONT_RUN 2
#define OTA_BIN_NOT_STAGED 3 /* ota_prepare_install: no room, or a file could not be written */
/* well below the hardware watchdog's 10 s heartbeat, which the installing remote_ui feeds; a
 * start takes well under a second */
#define OTA_CHECK_TIMEOUT_MS 5000
int ota_check_new_binary(const char *path, const char *root, int timeout_ms);
/* Before a shared-library build (new_path) replaces a static one: that static one becomes
 * static_path (a hard link, or a copy), which later shared-library updates leave alone. While the
 * backup runs (self_exe) and is a static build, it is the one kept: the installed one does not
 * start. init.sh and remote_watchdog.sh start static_path when the C library is missing or the
 * others keep failing. 0: done or not needed, -1: it could not be kept (nothing may be replaced). */
int ota_keep_static(const char *new_path, const char *path, const char *bak_path, const char *static_path,
                    const char *self_exe);
/* Everything of an install before the first file is replaced: the check of bin_path
 * (ota_check_new_binary below root), <data_dir>/remote_ui.new and the files of pkg_dir staged (pkg_dir
 * NULL: no package, bin_path is <data_dir>/remote_ui.new), the static fallback kept. OTA_BIN_OK with
 * files[OTA_MAX_PKG_FILES] and count for ota_commit_files, else another OTA_BIN_* and nothing staged. */
int ota_prepare_install(const char *bin_path, const char *pkg_dir, const char *data_dir, const char *initd_dir,
                        const char *root, const char *self_exe, ota_file_t *files, int *count);
/* ota_install_binary for remote_ui; a static build installed removes static_path */
int ota_install_remote_ui(const char *new_path, const char *path, const char *bak_path, const char *static_path,
                          const char *self_exe);
int ota_commit_files(const ota_file_t *files, int n);

#ifdef __cplusplus
}
#endif

#endif /* HARMONY_REMOTE_RF_OTA_H */
