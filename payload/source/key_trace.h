#ifndef KEY_TRACE_H
#define KEY_TRACE_H

/*
 * The times of one key from a remote, from the RF packet to the moment its command goes out
 * (GET /api/latency, docs/API.md 1.13). All CLOCK_MONOTONIC in ms, the same clock in hub_rf and
 * hub_daemon. hub_rf puts rx_ms ("ts") and disp_ms ("dts") in the key channel's datagram
 * (hub_key_channel.h); hub_daemon adds daemon_ms and, where the command really starts (the
 * first infrared frame on the I2S bus, the line to hub_btstack, the HTTP or TCP request),
 * hands the trace to the hook that keeps the statistics (key_latency.c). Only a press or a tap
 * carries a trace: a hold or a release starts nothing.
 */

#include <stdint.h>

enum {
    KEY_PATH_FAST = 0,     /* a key with neither longPress nor doublePress: sent on key-down */
    KEY_PATH_DISAMBIG = 1, /* a key that binds a longPress or a doublePress: sent once decided */
    KEY_PATH_COUNT
};

enum {
    KEY_TRANSPORT_IR = 0,
    KEY_TRANSPORT_BT = 1,
    KEY_TRANSPORT_IP = 2, /* an HTTP or TCP device (net_action.c) */
    KEY_TRANSPORT_COUNT
};

typedef struct {
    uint64_t rx_ms;     /* hub_rf read the key's packet from /dev/rfspi; 0 = no trace */
    uint64_t disp_ms;   /* hub_rf handed the key to the key channel; 0 = an older hub_rf */
    uint64_t daemon_ms; /* hub_daemon took it from the key channel */
    uint8_t path;       /* KEY_PATH_* */
    char button[24];
} key_trace_t;

/* Called once per traced key when its command starts on transport (KEY_TRANSPORT_*) at start_ms */
typedef void (*key_trace_hook_t)(const key_trace_t *trace, int transport, uint64_t start_ms);

#endif /* KEY_TRACE_H */
