#ifndef HUB_INFO_H
#define HUB_INFO_H

/* Hub identity (factory unit id), API version and capability flags, see docs/API.md 1.2
 * (GET /api/status) and 10.14 (the snapshot). */

#include <stdint.h>
#include "cJSON.h"
#include "config_store.h"

#ifdef __cplusplus
extern "C" {
#endif

#define HUB_API_VERSION 2

/* Reads the unit id once (mfg partition, or mfg_path / HARMONY_MFG_FILE for the harness);
 * falls back to the ath0 MAC with a warning. */
void hub_info_init(const char *mfg_path);
/* Linux usable total in KiB and a display-only estimate of the installed class.
 * Zero means unknown. Never use either value to decide whether an update fits. */
static inline unsigned hub_ram_class(uint32_t kib) {
    if (kib >= 24576 && kib <= 32768) return 32;
    if (kib >= 57344 && kib <= 65536) return 64;
    return 0;
}
uint32_t hub_info_mem_total_kb(void);
unsigned hub_info_ram_mb(void);
const char *hub_info_id(void);
int hub_info_id_is_fallback(void);
/* New JSON array of the capability flags of this firmware */
cJSON *hub_info_capabilities(void);
/* The Hub's IR outputs: 7 on a Hub Pro 2400 (port mask bits 0 to 6), else 3 (bits 0 to 2) */
int hub_info_ir_outputs(void);
/* Adds hub_id, version, commit, api_version, capabilities, legacy_enabled and mdns_enabled
 * (from the settings; NULL = defaults) */
void hub_info_add_status_fields(cJSON *obj, const struct hub_settings *settings);
/* ir_capture (bool) and, while the capture mode has a problem, ir_capture_error (spec 3.14).
 * Part of the status fields: /api/status, the snapshot's hub object and MQTT <base>/hub. */
void hub_info_add_ir_capture(cJSON *obj);

/* The system's version for the "firmware" fields: the first line of /etc/version (the root
 * file system writes it, build/build_rootfs6.sh), else the kernel release (uname -r) */
void hub_info_firmware(char *buf, size_t len);

/* Seconds since boot (/proc/uptime) */
long hub_info_uptime_sec(void);
/* The boot time as a Unix epoch, 0 while the clock is not set (the Hub starts at 1970 and
 * hub_sntp sets it later). Added to the status object as "boot_time" (null while 0): a client
 * reading a retained or cached object cannot derive it from uptime_sec, which is only right at
 * the moment the object was built. */
long hub_info_boot_time(void);

#ifdef __cplusplus
}
#endif

#endif /* HUB_INFO_H */
