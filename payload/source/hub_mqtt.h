#ifndef HUB_MQTT_H
#define HUB_MQTT_H

/*
 * MQTT layer on the event bus (spec milestone 3): retained state topics published on change,
 * inventory chunks, a JSON command channel, Home Assistant discovery entities (hub_mqtt_ha.c),
 * the first layer's command topics as aliases and the pulse of MQTT-type devices. The transport
 * is mqtt_client.c; the settings endpoint is POST /api/mqtt-save.
 */

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

extern char g_mqtt_base_topic[128];

int hub_mqtt_init(void);        /* loads mqtt.json, subscribes to the bus, connects in the background */
void hub_mqtt_tick(void);       /* main loop: client I/O, reconnect backoff, (re)connect actions */
void hub_mqtt_shutdown(void);
/* The front light changed (hub_led_night.c): <base>/led is published again; any thread */
void hub_mqtt_publish_led(void);
/* 1 when the broker connection has a user name and a password: a broker without accounts lets
 * every LAN client publish commands (the update_channel action refuses development channels then) */
int hub_mqtt_broker_has_login(void);
void daemon_sync_mqtt(void);    /* settings changed: reload and reconnect */
/* The client id the web forms filled in and saved before every Hub got its own: a first save
 * that sends exactly this one stores the Hub's own instead (an older cached form still sends it) */
#define HUB_MQTT_SHARED_CLIENT_ID "harmony_hub"
/* Client id used while mqtt.json has none (kept for the discovery ids of such Hubs) */
#define HUB_MQTT_LEGACY_CLIENT_ID "harmony-local-mqtt"
/* A client id of this Hub's own for a new MQTT configuration: "harmony_hub_" and the last 11
 * letters or digits of hub_id ("harmony_hub" alone when the Hub has no id). The broker drops a
 * connection when another client connects with the same id, so Hubs must not share one. */
void hub_mqtt_default_client_id(char *out, size_t cap);
void daemon_get_mqtt_info(char *host, size_t hlen, int *port, char *base, size_t blen, int *connected);
/* Plain publish helper for the system-action "mqtt_publish" (QoS 0, not retained) */
int hub_mqtt_publish_plain(const char *topic, const char *payload);
/* Publishes a command reply on <base>/cmd/response for the request req (nothing when req has no
 * "id"); used for replies that come later than the request (hub_cmd_poll) */
struct cJSON;
void hub_mqtt_deliver_reply(const struct cJSON *req, const struct cJSON *reply);
/* MQTT-type devices: publish "1" on the device's topic template (placeholders {base_topic},
 * {device}, {command}; topic_in overrides the device's), then "0" after the pulse. Returns 0
 * when published, -1 when MQTT is off or disconnected; the resolved topic and pulse are
 * reported even then (used by POST /api/device-mqtt-test). */
int mqtt_dispatch_button_pulse_topic(const char *dev_id, const char *dev_name_in, const char *cmd_name,
                                     const char *topic_in, int req_pulse_ms,
                                     char *out_topic, size_t out_topic_len, int *out_pulse_ms);
int daemon_mqtt_button_handler(const char *device_id, const char *dev_name, const char *command);
/* hold_by_class: hold_secs is a default, not a length the sender asked for, so the command's class
 * still decides (hw_hold_t.by_class) */
int hub_mqtt_queue_commands(const char *dev, int is_id, const char cmd_list[32][64], int cmd_count,
                            int num_repeats, int btn_action, double delay_secs, double hold_secs,
                            int hold_by_class);
int hub_mqtt_queue_commands_ref(const char *dev, int is_id, const char cmd_list[32][64], int cmd_count,
                                const char *cmd_id, const char *transport, const char *plugin_id,
                                int num_repeats, int btn_action, double delay_secs, double hold_secs,
                                int hold_by_class, int allow_ambiguous);
int hub_mqtt_queue_busy(void);
/* Drops every queued command job (a held command is released first); returns how many */
int hub_mqtt_queue_clear(void);

#ifdef __cplusplus
}
#endif

#endif /* HUB_MQTT_H */
