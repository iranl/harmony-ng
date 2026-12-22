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
#endif /* HARMONY_PLATFORM_H */
