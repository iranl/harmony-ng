/* override.h, plus an update platform, source, release pages and revision of its own: what a host
 * build that takes online updates passes (ota_source.h then claims that platform instead of the
 * Hub's, and compares x.y.z-N) */
#include "override.h"
#define PLATFORM_OTA_PLATFORM "test-ota"
#define PLATFORM_OTA_DEFAULT_URL "https://example.invalid/ota/test-ota"
#define PLATFORM_OTA_RELEASES_URL "https://example.invalid/test-ota/releases"
#define PLATFORM_OTA_REVISION "2"
