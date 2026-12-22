/* A platform header for tests/test_platform.c: what another hardware project would pass with
 * -DHARMONY_PLATFORM_OVERRIDE (payload/source/platform.h) */
#include <stdio.h>
#include <string.h>
#define PLATFORM_NAME "test-board"
#define PLATFORM_OS_MANAGED 1
#define PLATFORM_PLUGIN_ABI "test-abi"
static inline const char *platform_wifi_iface(char *out, size_t out_len) {
    snprintf(out, out_len, "wlan9");
    return out;
}
static inline int platform_route_unavailable(const char *method, const char *path) {
    (void)method;
    return strcmp(path, "/api/wifi-save") == 0;
}
