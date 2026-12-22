#include "remote_plugin_gateway.h"

/* The gateway comes with phase 4 of the plan: until then an app's messages are dropped */
int remote_plugin_gateway_message(int slot, const char *plugin, const char *msg) {
    (void)slot; (void)plugin; (void)msg;
    return -1;
}
