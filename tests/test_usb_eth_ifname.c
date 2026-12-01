/*
 * net_find_usb_eth_interface_ex() (hub_network_util.c) on a sysfs tree shaped as the kernel
 * builds it: the "device" link of a network interface is relative ("../../../1-1.2:1.0"), so its
 * text names no bus. A USB adapter left as eth0 (plugged in again with its driver loaded) is
 * taken; an onboard eth0 (no bInterfaceClass) is not; an eth2 wins over a USB eth0.
 *
 * Build: gcc -DNET_SYSFS='"<dir>/class/net"' -Ipayload/source tests/test_usb_eth_ifname.c
 *        payload/source/hub_network_util.c payload/source/wifi_config.c payload/source/cJSON.c -ldl -lm
 */
#include "hub_network_util.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>

/* what wifi_config.c and the onboard check link against (as test_net_source_local.c) */
const char *config_store_path(const char *name) { return name; }
int write_file_content(const char *p, const char *c) { (void)p; (void)c; return -1; }
char *read_file_text_alloc(const char *p, size_t m, size_t *l) { (void)p; (void)m; if (l) *l = 0; return NULL; }

static int failures;
#define CHECK(c, m) do { if (!(c)) { failures++; fprintf(stderr, "  FAIL %s\n", m); } else fprintf(stderr, "  PASS %s\n", m); } while (0)

/* a shell command on the tree; $N is the class/net folder */
static void sh(const char *cmd) {
    if (system(cmd) != 0) { fprintf(stderr, "setup failed: %s\n", cmd); exit(1); }
}

static const char *found(void) {
    static char name[32];
    name[0] = '\0';
    int onboard = 0;
    if (!net_find_usb_eth_interface_ex(name, sizeof(name), &onboard)) return "";
    return name;
}

int main(void) {
    setenv("N", NET_SYSFS, 1);   /* <base>/class/net */
    /* <base>/devices as sysfs has it: class/net/eth0 is itself a link into the device tree, and
     * its "device" link is relative to that folder (no "usb" in its text) */
    sh("rm -rf $N/../../devices $N && mkdir -p $N "
       "$N/../../devices/usb1/1-1/1-1:1.0/net/eth0 $N/../../devices/platform/19000000.eth/net/eth0 && "
       "echo ff > $N/../../devices/usb1/1-1/1-1:1.0/bInterfaceClass && "
       "ln -s ../../../1-1:1.0 $N/../../devices/usb1/1-1/1-1:1.0/net/eth0/device && "
       "ln -s ../../../19000000.eth $N/../../devices/platform/19000000.eth/net/eth0/device");

    /* eth0 on the USB adapter */
    sh("ln -s ../../devices/usb1/1-1/1-1:1.0/net/eth0 $N/eth0");
    CHECK(strcmp(found(), "eth0") == 0, "a USB adapter left as eth0 is found");

    /* an onboard eth0 is not a USB adapter */
    sh("rm -f $N/eth0 && ln -s ../../devices/platform/19000000.eth/net/eth0 $N/eth0");
    CHECK(strcmp(found(), "") == 0, "an onboard eth0 is not taken");

    /* a renamed adapter wins over a USB eth0 */
    sh("rm -f $N/eth0 && ln -s ../../devices/usb1/1-1/1-1:1.0/net/eth0 $N/eth0 && mkdir -p $N/eth2");
    CHECK(strcmp(found(), "eth2") == 0, "eth2 before a USB eth0");

    sh("rm -rf $N/../../devices $N");
    if (failures) { fprintf(stderr, "[-] test_usb_eth_ifname: %d failed\n", failures); return 1; }
    fprintf(stderr, "[+] test_usb_eth_ifname: all passed\n");
    return 0;
}
