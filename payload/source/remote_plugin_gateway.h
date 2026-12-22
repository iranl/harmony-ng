#ifndef HARMONY_REMOTE_PLUGIN_GATEWAY_H
#define HARMONY_REMOTE_PLUGIN_GATEWAY_H

/* The gateway between apps on the remotes and the Hub (docs/REMOTE_PLUGINS.md "Gateway"). */

/* hub.info's "gateway": raised when a service is added */
#define REMOTE_PLUGIN_GATEWAY_VERSION 1

/* A message from the app plugin on the remote in slot (hub_rf stamped the id remote_ui gave it).
 * Returns 0 when it was queued (the answer goes back from the gateway's thread), -1 when it is
 * not a request or the queue is full. */
int remote_plugin_gateway_message(int slot, const char *plugin, const char *msg);

/* At start, after the other bus sinks: events.subscribe */
void remote_plugin_gateway_init(void);

/* The app ended (plugin NULL: any app on that remote): its subscriptions end */
void remote_plugin_gateway_app_ended(int slot, const char *plugin);

#endif
