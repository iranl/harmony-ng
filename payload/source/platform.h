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

/* The hardware and versions /api/system-info and /api/update-status report. */

/* Which of IR send, IR learn, RF remotes and Bluetooth this box has: each 1 or 0 (the web UI hides
 * what is missing). The Hub: all of them. */
static inline void platform_hw_capabilities(int *ir_tx, int *ir_rx, int *rf, int *bt) {
    if (ir_tx) *ir_tx = 1;
    if (ir_rx) *ir_rx = 1;
    if (rf) *rf = 1;
    if (bt) *bt = 1;
}

/* The RF radio, the Bluetooth stack and the CPU, into out ("rf_version", "bt_version", "arch").
 * Each returns out. */
static inline const char *platform_rf_version(char *out, size_t out_len) {
    snprintf(out, out_len, "0x20 CC2544");
    return out;
}

static inline const char *platform_bt_version(char *out, size_t out_len) {
    snprintf(out, out_len, "BTstack v1.5 (UART)");
    return out;
}

static inline const char *platform_arch(char *out, size_t out_len) {
    snprintf(out, out_len, "mips (AR9330)");
    return out;
}

#endif /* HARMONY_PLATFORM_OVERRIDE */

#ifdef HARMONY_PLATFORM_OVERRIDE
/* Neutral answers for an override header from before these hooks: it defines PLATFORM_HAS_HW_CAPABILITIES,
 * PLATFORM_HAS_RF_VERSION, PLATFORM_HAS_BT_VERSION and PLATFORM_HAS_ARCH with its own. Until then:
 * every capability present, versions "unknown", the CPU from uname(). */
#include <stddef.h>
#include <stdio.h>
#ifndef PLATFORM_HAS_HW_CAPABILITIES
static inline void platform_hw_capabilities(int *ir_tx, int *ir_rx, int *rf, int *bt) {
    if (ir_tx) *ir_tx = 1;
    if (ir_rx) *ir_rx = 1;
    if (rf) *rf = 1;
    if (bt) *bt = 1;
}
#endif
#ifndef PLATFORM_HAS_RF_VERSION
static inline const char *platform_rf_version(char *out, size_t out_len) {
    snprintf(out, out_len, "unknown");
    return out;
}
#endif
#ifndef PLATFORM_HAS_BT_VERSION
static inline const char *platform_bt_version(char *out, size_t out_len) {
    snprintf(out, out_len, "unknown");
    return out;
}
#endif
#ifndef PLATFORM_HAS_ARCH
#include <string.h>
#include <sys/utsname.h>
static inline const char *platform_arch(char *out, size_t out_len) {
    struct utsname u;
    const char *m = uname(&u) == 0 && u.machine[0] ? u.machine : "unknown";
    size_t n = strlen(m);
    if (!out_len) return out;
    if (n >= out_len) n = out_len - 1;   /* u.machine is up to 64 bytes */
    memcpy(out, m, n);
    out[n] = '\0';
    return out;
}
#endif
#endif /* HARMONY_PLATFORM_OVERRIDE */

#endif /* HARMONY_PLATFORM_H */
