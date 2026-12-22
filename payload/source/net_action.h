#ifndef NET_ACTION_H
#define NET_ACTION_H

#include <stdint.h>
#include "cJSON.h"
#include "key_trace.h"

/* Commands of HTTP and TCP devices (net_device.h). They run one at a time on a worker thread,
 * so a slow or dead device never holds the key path (hw_action.c's send lock) or the HTTP
 * server. Plain HTTP and TCP run in process; a TLS command runs hub_fetch (hub_daemon carries
 * no BearSSL: libbearssl.so.0 is on the Hub once, shared by hub_fetch and the plugins). */

/* Queues the command of dev and returns at once: 0 queued (or logged in dry run), -2 when the
 * device or command cannot be sent (no host or port), -3 when the queue is full. live_key: a key
 * pressed on a remote now; only such a send is dropped when it is late or its device just timed
 * out (an activity step, an API or MQTT send always goes out, in order), and a live key that
 * finds the queue full takes the place of the oldest live key over 1 s old. trace (NULL: none):
 * the key's trace, taken by the queued job (its rx_ms cleared) and handed to the hook of
 * net_action_set_key_start_hook() when the request starts. */
int net_action_send(const cJSON *dev, const cJSON *cmd, const char *dev_id, const char *dev_name,
                    const char *command, int live_key, key_trace_t *trace);

/* The hook that gets a traced key when its request starts (GET /api/latency); NULL: none */
void net_action_set_key_start_hook(key_trace_hook_t hook);

/* POST /api/device-net-test: runs cmd (NULL: connect and TLS handshake only) and waits.
 * want: NET_KIND_* of the connection on a combined device (0: from cmd's transport).
 * Returns {ok, status?, error?, response?, tlsFingerprint?, pinned?}. */
cJSON *net_action_test(const cJSON *dev, const cJSON *cmd, int want, const char *dev_id, const char *dev_name);

/* Removes the pinned key of the device's host:port (want as for net_action_test). 0 removed,
 * 1 none stored, -1 error. */
int net_action_forget_pin(const cJSON *dev, int want);

/* An IPv4 address (network order) on the Hub itself: loopback or unspecified, the check the send
 * path makes for every device address (in the test build, a loopback port listed in
 * HARMONY_TEST_NET_LOOPBACK_PORTS is allowed). The device state's probes use it too. */
int net_ipv4_on_hub(uint32_t addr_be, int port);

#endif
