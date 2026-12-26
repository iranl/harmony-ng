#include "hub_mqtt_topics.h"

#include <stdio.h>

void hub_mqtt_subscribe_own_topics(const char *base, const char *discovery_prefix, mqtt_msg_cb on_cmd,
                                   mqtt_msg_cb on_state_report, mqtt_msg_cb on_alias) {
    char t[256];
    snprintf(t, sizeof(t), "%s/cmd", base);
    mqtt_subscribe(t, on_cmd, NULL);
    snprintf(t, sizeof(t), "%s/device_state/report", base);
    mqtt_subscribe(t, on_state_report, NULL);
    snprintf(t, sizeof(t), "%s/ir/raw", base);
    mqtt_subscribe(t, on_cmd, NULL);
    static const char *const aliases[] = { "activity/set", "send_command", "command/#", "sync", "remote/+/sleep", "remote/sleep", "sleep_timer/set", "led/set", NULL };
    for (int i = 0; aliases[i]; i++) {
        snprintf(t, sizeof(t), "%s/%s", base, aliases[i]);
        mqtt_subscribe(t, on_alias, NULL);
    }
    mqtt_subscribe("harmony/ir/pronto", on_alias, NULL);
    snprintf(t, sizeof(t), "%s/status", discovery_prefix);
    mqtt_subscribe(t, on_alias, NULL);
}
