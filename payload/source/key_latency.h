#ifndef KEY_LATENCY_H
#define KEY_LATENCY_H

/*
 * Latency of the keys of RF remotes in hub_daemon (GET and DELETE /api/latency, docs/API.md
 * 1.13): one group per path (fast, disambiguated) and transport (ir, bt, ip), each with three
 * phases in ms:
 *   rf    hub_rf: the RF packet read -> the key handed to the key channel (for a disambiguated
 *         key this includes the wait for the long or double press to be decided)
 *   send  hub_daemon: the key handed over by hub_rf -> its command starts (channel, parse, the
 *         send lock, a frame of the key before still on air, encoding, the I2S start)
 *   total the RF packet read -> the command starts
 * count, min and max cover every key since the start or the last reset; p50 and p95 the last
 * KEY_LATENCY_WINDOW keys of the group. Recording takes one mutex and a few stores.
 */

#include <stdint.h>
#include "cJSON.h"
#include "key_trace.h"

#define KEY_LATENCY_WINDOW 64 /* keys per group for p50 and p95 */
#define KEY_LATENCY_RECENT 8  /* keys per group listed in "recent", the newest first */

/* key_trace_hook_t: records one key (rx_ms 0 or a bad path or transport: ignored) */
void key_latency_record(const key_trace_t *trace, int transport, uint64_t start_ms);

/* A press or tap hub_daemon skipped as stale (HUB_KEY_STALE_MS) */
void key_latency_note_stale(void);

/* The GET /api/latency object; now_ms gives "ageMs" of the recent keys. Caller frees. */
cJSON *key_latency_json(uint64_t now_ms);

void key_latency_reset(void);

#endif /* KEY_LATENCY_H */
