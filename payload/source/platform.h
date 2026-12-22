#ifndef HARMONY_PLATFORM_H
#define HARMONY_PLATFORM_H

/* The few things hub_daemon asks of the hardware and the system it runs on, with the Harmony Hub's
 * answers. Header only, so that no build list needs another source file.
 *
 * A project that runs the firmware on other hardware (a host build, compile_all.sh host) brings its
 * own answers in its own header, named at build time:
 *     EXTRA_CFLAGS='-DHARMONY_PLATFORM_OVERRIDE="/path/to/its_platform.h"'
 * That header must define everything in the #else branch below. Core carries only the Hub's. */

#ifdef HARMONY_PLATFORM_OVERRIDE
#include HARMONY_PLATFORM_OVERRIDE
#else

#include <stddef.h>
#include <stdio.h>

/* Reported as "platform" by /api/system-info */
#define PLATFORM_NAME "hub"

/* 1 where the operating system owns the network, the hostname, the clock, the updates and a factory
 * reset: hub_daemon then leaves them alone and platform_route_unavailable() turns their API routes
 * away. The Hub: hub_daemon owns them all. */
#define PLATFORM_OS_MANAGED 0

/* The platform a plugin's binaries must be built for (plugin_mgr.c; "any" plugins run everywhere) */
#define PLATFORM_PLUGIN_ABI HARMONY_OTA_PLATFORM

/* The built-in Wi-Fi interface, into out: its MAC is the hub_id when there is no mfg partition, and
 * its address the fallback for mDNS and SSDP. Returns out. */
static inline const char *platform_wifi_iface(char *out, size_t out_len) {
    snprintf(out, out_len, "ath0");
    return out;
}

/* 1 for an API route this platform does not offer (the caller answers 501). The Hub: none. */
static inline int platform_route_unavailable(const char *method, const char *path) {
    (void)method;
    (void)path;
    return 0;
}

#endif /* HARMONY_PLATFORM_OVERRIDE */

/* Optional hardware capability & version hooks. External override headers may define
 * PLATFORM_HAS_HW_CAPABILITIES, PLATFORM_HAS_RF_VERSION, PLATFORM_HAS_BT_VERSION, or
 * PLATFORM_HAS_ARCH to supply their own implementations; otherwise the defaults below apply
 * (Hub constants when PLATFORM_OS_MANAGED == 0, live Linux probes when PLATFORM_OS_MANAGED == 1). */

#if PLATFORM_OS_MANAGED
#include <ctype.h>
#include <dirent.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/utsname.h>
#include <unistd.h>
#ifdef __linux__
#include <linux/lirc.h>
#endif

static inline void platform_probe_lirc_(int *ir_tx, int *ir_rx) {
    int tx = 0, rx = 0;
    const char *env_tx = getenv("HARMONY_LIRC_TX");
    const char *env_rx = getenv("HARMONY_LIRC_RX");
    if (env_tx && env_tx[0]) tx = 1;
    if (env_rx && env_rx[0]) rx = 1;
    if (!tx || !rx) {
        DIR *d = opendir("/dev");
        if (d) {
            struct dirent *de;
            while ((de = readdir(d)) != NULL && (!tx || !rx)) {
                if (strncmp(de->d_name, "lirc", 4) != 0 || !isdigit((unsigned char)de->d_name[4]))
                    continue;
                char path[264];
                snprintf(path, sizeof(path), "/dev/%s", de->d_name);
#if defined(__linux__) && defined(LIRC_GET_FEATURES)
                int fd = open(path, O_RDONLY | O_NONBLOCK);
                if (fd >= 0) {
                    unsigned int feats = 0;
                    if (ioctl(fd, LIRC_GET_FEATURES, &feats) == 0) {
                        if (feats & LIRC_CAN_SEND_PULSE) tx = 1;
                        if (feats & LIRC_CAN_REC_MODE2) rx = 1;
                    }
                    close(fd);
                }
#else
                if (access(path, F_OK) == 0) { tx = 1; rx = 1; }
#endif
            }
            closedir(d);
        }
    }
    if (ir_tx) *ir_tx = tx;
    if (ir_rx) *ir_rx = rx;
}

static inline void platform_selected_hci_(char *out, size_t out_len) {
    const char *env = getenv("BT_HCI_DEV");
    char buf[32] = "";
    FILE *f = fopen("/data/harmony/bt_hci_dev.conf", "r");
    if (f) {
        if (fgets(buf, sizeof(buf), f)) {
            buf[strcspn(buf, "\r\n \t")] = '\0';
        }
        fclose(f);
    }
    const char *src = buf[0] ? buf : (env && env[0] ? env : "hci0");
    if (strncmp(src, "hci", 3) == 0)
        snprintf(out, out_len, "%s", src);
    else if (isdigit((unsigned char)src[0]))
        snprintf(out, out_len, "hci%s", src);
    else
        snprintf(out, out_len, "hci0");
}

static inline int platform_has_bt_(void) {
    DIR *d = opendir("/sys/class/bluetooth");
    if (!d) return 0;
    int found = 0;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (strncmp(de->d_name, "hci", 3) == 0 && isdigit((unsigned char)de->d_name[3])) {
            found = 1;
            break;
        }
    }
    closedir(d);
    return found;
}
#endif /* PLATFORM_OS_MANAGED */

#ifndef PLATFORM_HAS_HW_CAPABILITIES
static inline void platform_hw_capabilities(int *ir_tx, int *ir_rx, int *rf, int *bt) {
#if PLATFORM_OS_MANAGED
    platform_probe_lirc_(ir_tx, ir_rx);
    if (rf) {
        const char *rf_dev = getenv("RF_SPI_DEV");
        *rf = ((rf_dev && rf_dev[0] && access(rf_dev, F_OK) == 0) ||
               access("/dev/harmony-rf", F_OK) == 0 ||
               access("/dev/rfspi", F_OK) == 0);
    }
    if (bt) *bt = platform_has_bt_();
#else
    if (ir_tx) *ir_tx = 1;
    if (ir_rx) *ir_rx = 1;
    if (rf) *rf = 1;
    if (bt) *bt = 1;
#endif
}
#endif

#ifndef PLATFORM_HAS_RF_VERSION
static inline const char *platform_rf_version(char *out, size_t out_len) {
#if PLATFORM_OS_MANAGED
    FILE *f = fopen("/data/harmony/rf_dongle_version", "r");
    if (f) {
        char buf[64] = "";
        if (fgets(buf, sizeof(buf), f)) {
            buf[strcspn(buf, "\r\n")] = '\0';
            if (buf[0]) {
                snprintf(out, out_len, "%s", buf);
                fclose(f);
                return out;
            }
        }
        fclose(f);
    }
    const char *rf_dev = getenv("RF_SPI_DEV");
    if ((rf_dev && rf_dev[0] && access(rf_dev, F_OK) == 0) ||
        access("/dev/harmony-rf", F_OK) == 0) {
        snprintf(out, out_len, "nRF52840 USB dongle");
    } else if (access("/dev/rfspi", F_OK) == 0) {
        snprintf(out, out_len, "0x20 CC2544");
    } else {
        snprintf(out, out_len, "Not detected");
    }
#else
    snprintf(out, out_len, "0x20 CC2544");
#endif
    return out;
}
#endif

#ifndef PLATFORM_HAS_BT_VERSION
static inline const char *platform_bt_version(char *out, size_t out_len) {
#if PLATFORM_OS_MANAGED
    char hci[32];
    platform_selected_hci_(hci, sizeof(hci));
    char sys_path[128];
    snprintf(sys_path, sizeof(sys_path), "/sys/class/bluetooth/%s", hci);
    if (access(sys_path, F_OK) != 0) {
        if (!platform_has_bt_()) {
            snprintf(out, out_len, "Not detected");
            return out;
        }
    }
    char link[256];
    snprintf(sys_path, sizeof(sys_path), "/sys/class/bluetooth/%s/device", hci);
    ssize_t n = readlink(sys_path, link, sizeof(link) - 1);
    const char *bus = "internal";
    if (n > 0) {
        link[n] = '\0';
        if (strstr(link, "usb") != NULL) bus = "USB";
    }
    snprintf(out, out_len, "BTstack (%s \xC2\xB7 %s)", hci, bus);
#else
    snprintf(out, out_len, "BTstack v1.5 (UART)");
#endif
    return out;
}
#endif

#ifndef PLATFORM_HAS_ARCH
static inline const char *platform_arch(char *out, size_t out_len) {
#if PLATFORM_OS_MANAGED
    struct utsname u;
    if (uname(&u) == 0 && u.machine[0]) {
        snprintf(out, out_len, "%s", u.machine);
    } else {
        snprintf(out, out_len, "linux");
    }
#else
    snprintf(out, out_len, "mips (AR9330)");
#endif
    return out;
}
#endif

#endif /* HARMONY_PLATFORM_H */
