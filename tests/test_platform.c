/* platform.h, built three times: as the Hub (no flag), where every answer is the Hub's (ath0, every route
 * served, the OTA platform for plugins), and with -DHARMONY_PLATFORM_OVERRIDE naming
 * fixtures/platform/override.h, whose answers must replace the Hub's; and with override_ota.h, which
 * also names its own update platform, source, release pages and revision (ota_source.h). */
#include <stdio.h>
#include <string.h>
#include "ota_source.h"
#include "platform.h"
#include "harmony_version.h"

static int s_fail;
#define CHECK(cond, what) do { if (!(cond)) { printf("[-] FAIL: %s\n", what); s_fail = 1; } else printf("  ok  %s\n", what); } while (0)

int main(void) {
    char ifname[32];
    printf("[-] platform %s\n", PLATFORM_NAME);
#ifndef HARMONY_PLATFORM_OVERRIDE
    CHECK(strcmp(PLATFORM_NAME, "hub") == 0, "the name is hub");
    CHECK(strcmp(HARMONY_OTA_VERSION, HARMONY_VERSION) == 0, "updates compare the version alone");
    CHECK(strcmp(HARMONY_OTA_RELEASES_URL, "https://github.com/Harmony-NG/harmony-ng/releases") == 0, "this project's release pages");
    CHECK(!PLATFORM_OS_MANAGED, "hub_daemon owns the network, clock and updates");
    CHECK(strcmp(PLATFORM_PLUGIN_ABI, HARMONY_OTA_PLATFORM) == 0, "plugins are the OTA platform's");
    CHECK(strcmp(platform_wifi_iface(ifname, sizeof(ifname)), "ath0") == 0, "the Wi-Fi interface is ath0");
    CHECK(!platform_route_unavailable("POST", "/api/wifi-save") && !platform_route_unavailable("POST", "/api/update-apply") &&
          !platform_route_unavailable("GET", "/api/network-status"), "every route is served");
    {
        int ir_tx = 0, ir_rx = 0, rf = 0, bt = 0;
        char buf[64];
        platform_hw_capabilities(&ir_tx, &ir_rx, &rf, &bt);
        CHECK(ir_tx && ir_rx && rf && bt, "Hub has all hardware capabilities");
        CHECK(strcmp(platform_rf_version(buf, sizeof(buf)), "0x20 CC2544") == 0, "Hub RF version is CC2544");
        CHECK(strcmp(platform_bt_version(buf, sizeof(buf)), "BTstack v1.5 (UART)") == 0, "Hub BT version is UART");
        CHECK(strcmp(platform_arch(buf, sizeof(buf)), "mips (AR9330)") == 0, "Hub arch is AR9330");
    }
#else
    CHECK(strcmp(PLATFORM_NAME, "test-board") == 0, "the override names the platform");
    CHECK(PLATFORM_OS_MANAGED, "the override's OS owns the system");
    CHECK(strcmp(PLATFORM_PLUGIN_ABI, "test-abi") == 0, "the override's plugin platform");
    CHECK(strcmp(platform_wifi_iface(ifname, sizeof(ifname)), "wlan9") == 0, "the override's Wi-Fi interface");
    CHECK(platform_route_unavailable("POST", "/api/wifi-save") && !platform_route_unavailable("GET", "/api/status"),
          "the override's routes");
    {
        int ir_tx = -1, ir_rx = -1, rf = -1, bt = -1;
        char buf[64];
        platform_hw_capabilities(&ir_tx, &ir_rx, &rf, &bt);
#ifdef PLATFORM_HAS_HW_CAPABILITIES
        CHECK(ir_tx == 0 && ir_rx == 1 && rf == 0 && bt == 1, "the override's capabilities");
        CHECK(strcmp(platform_rf_version(buf, sizeof(buf)), "test-radio") == 0, "the override's RF version");
        CHECK(strcmp(platform_bt_version(buf, sizeof(buf)), "test-bt") == 0, "the override's BT version");
        CHECK(strcmp(platform_arch(buf, sizeof(buf)), "test-cpu") == 0, "the override's arch");
#else
        CHECK(ir_tx == 1 && ir_rx == 1 && rf == 1 && bt == 1, "an override without the hooks: every capability");
        CHECK(strcmp(platform_rf_version(buf, sizeof(buf)), "unknown") == 0, "... RF version unknown");
        CHECK(strcmp(platform_bt_version(buf, sizeof(buf)), "unknown") == 0, "... BT version unknown");
        CHECK(platform_arch(buf, sizeof(buf))[0] && strcmp(buf, "mips (AR9330)") != 0, "... arch from uname()");
#endif
    }
#ifdef PLATFORM_OTA_PLATFORM
    CHECK(strcmp(HARMONY_OTA_PLATFORM, "test-ota") == 0, "the override's update platform");
    CHECK(strcmp(HARMONY_OTA_DEFAULT_URL, "https://example.invalid/ota/test-ota") == 0, "the override's update source");
    CHECK(HARMONY_REMOTE_LIBC_ID == 0, "no remote image for the override's platform");
    CHECK(strcmp(HARMONY_OTA_RELEASES_URL, "https://example.invalid/test-ota/releases") == 0, "the override's release pages");
    CHECK(strcmp(HARMONY_OTA_VERSION, HARMONY_VERSION "-2") == 0, "updates compare the override's revision");
#else
    CHECK(strncmp(HARMONY_OTA_PLATFORM, "v4", 2) == 0, "without an update platform of its own, the build's");
#endif
#endif
    printf(s_fail ? "[-] test_platform FAILED\n" : "[+] test_platform passed\n");
    return s_fail;
}
