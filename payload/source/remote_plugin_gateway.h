#ifndef HARMONY_REMOTE_PLUGIN_GATEWAY_H
#define HARMONY_REMOTE_PLUGIN_GATEWAY_H

/* The gateway between apps on the remotes and the Hub (docs/REMOTE_PLUGINS.md "Gateway"). */

/* A message from the app plugin on the remote in slot (hub_rf stamped the id remote_ui gave it).
 * Returns 0 when it was taken (the answer goes back on its own), -1 when it is not a message. */
int remote_plugin_gateway_message(int slot, const char *plugin, const char *msg);

#endif
