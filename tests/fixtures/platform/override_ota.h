/* override.h, plus an update platform and source of its own: what a host build that takes online
 * updates passes (ota_source.h then claims that platform instead of the Hub's) */
#include "override.h"
#define PLATFORM_OTA_PLATFORM "test-ota"
#define PLATFORM_OTA_DEFAULT_URL "https://example.invalid/ota/test-ota"
