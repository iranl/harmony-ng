#ifndef HARMONY_MQTT_CLIENT_H
#define HARMONY_MQTT_CLIENT_H

#include <stddef.h>
#include <stdint.h>

typedef void (*mqtt_msg_cb)(const char *topic, const char *payload, size_t payload_len, void *user_data);

#ifdef __cplusplus
extern "C" {
#endif

/* In a message callback: 1 when the message came with the retain flag, i.e. the broker replays a
 * retained message at a subscribe (MQTT 3.1.1 3.3.1.3); a live message is 0 */
int mqtt_message_retained(void);

/* Initialize MQTT client parameters */
int mqtt_init(const char *host, int port, const char *client_id, const char *user, const char *pass);

/* Configure LWT (Last Will and Testament) */
void mqtt_set_lwt(const char *topic, const char *payload, int retain);

/* Configure Birth message (published automatically upon successful connection) */
void mqtt_set_birth(const char *topic, const char *payload, int retain);

/* Connect to configured broker (non-blocking / fast handshake) */
int mqtt_connect(void);

/* Check if connection attempt is in progress */
int mqtt_is_connecting(void);

/* Trigger background connection/reconnect thread */
int mqtt_connect_async(void);

/* Check if connection is active */
int mqtt_is_connected(void);

/* Publish message (QoS 0) */
/* QoS 0 publish of a string payload (kept for the existing callers) */
int mqtt_publish(const char *topic, const char *payload, int retain);
/* Publish with an explicit length (an empty payload clears a retained topic) and QoS 0 or 1.
 * QoS 1 sends a packet id; the broker's PUBACK is consumed by mqtt_tick (no retransmission). */
int mqtt_publish_ex(const char *topic, const char *payload, size_t len, int qos, int retain);
/* Dry run normally only logs publishes; the test harness sets HARMONY_MQTT_LIVE=1 to publish for real */
int mqtt_publishing_live(void);

/* Subscribe to topic with callback */
int mqtt_subscribe(const char *topic, mqtt_msg_cb cb, void *user_data);
/* Whether a message on topic would reach one of the client's subscriptions (the Hub's command
 * topics among them): the remote plugin gateway refuses such a topic to apps */
int mqtt_topic_subscribed(const char *topic);

/*
 * Non-blocking tick called from main event loop.
 * Processes incoming messages and sends keepalive PINGREQs.
 */
int mqtt_tick(void);

/* Disconnect from broker */
void mqtt_disconnect(void);

/* Disconnect for good (MQTT turned off, other settings, daemon stop): publishes the last will
 * first, as the broker drops it on a clean disconnect */
void mqtt_end_session(void);

/* Client id of one Hub: "harmony_hub_" and the last 11 letters or digits of hub_id (lower case),
 * or "harmony_hub" alone when hub_id is empty, NULL or "unknown" */
void mqtt_client_id_for_hub(const char *hub_id, char *out, size_t cap);

/* Whether to warn about the client id after `streak` short connections in a row: at every third
 * one (3, 6, 9, ...), not only at the first three. A Hub that keeps losing the connection never
 * ends its streak, and the log cap drops an early warning. */
int mqtt_short_session_warn(int streak);

#ifdef __cplusplus
}
#endif

#endif /* HARMONY_MQTT_CLIENT_H */
