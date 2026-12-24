/* override.h, plus an update platform, source, release pages and revision of its own: what a host
 * build that takes online updates passes (ota_source.h then claims that platform instead of the
 * Hub's, and compares x.y.z-N) */
#include "override.h"
#define PLATFORM_OTA_PLATFORM "test-ota"
#define PLATFORM_OTA_DEFAULT_URL "https://example.invalid/ota/test-ota"
/* ... and its own hardware answers (override.h has none: core's neutral defaults) */
#define PLATFORM_HAS_HW_CAPABILITIES 1
#define PLATFORM_HAS_RF_VERSION 1
#define PLATFORM_HAS_BT_VERSION 1
#define PLATFORM_HAS_ARCH 1
#define PLATFORM_OTA_RELEASES_URL "https://example.invalid/test-ota/releases"
#define PLATFORM_OTA_REVISION "2"

static inline void platform_hw_capabilities(int *ir_tx, int *ir_rx, int *rf, int *bt) {
    *ir_tx = 0; *ir_rx = 1; *rf = 0; *bt = 1;
}
static inline const char *platform_rf_version(char *out, size_t out_len) { snprintf(out, out_len, "test-radio"); return out; }
static inline const char *platform_bt_version(char *out, size_t out_len) { snprintf(out, out_len, "test-bt"); return out; }
static inline const char *platform_arch(char *out, size_t out_len) { snprintf(out, out_len, "test-cpu"); return out; }