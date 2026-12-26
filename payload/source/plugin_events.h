#ifndef HARMONY_PLUGIN_EVENTS_H
#define HARMONY_PLUGIN_EVENTS_H

/*
 * Events from the Hub to its plugins (docs/PLUGINS.md, "Events from the Hub").
 *
 * A plugin names the events it wants in its manifest (plugin_mgr_event_takers()). They come from two
 * places: a sink of the event bus (config_changed, activity_state, device_state) and the commands that
 * leave the Hub (command_sent, dcmd_set_sent_listener()). Both only queue. One thread of its own picks
 * the plugins an event is for and sends it to their sockets, so a key press never waits for an event.
 *
 * Events share the plugins' sockets with the commands and never take their room: each plugin's events
 * leave from one socket with a small send buffer, so only so many can wait at the plugin. For one that
 * reads the thread waits a moment, then what comes is dropped.
 */

#ifdef __cplusplus
extern "C" {
#endif

/* Subscribes to the bus and to the commands; after hub_events_init(). The thread starts with the first
 * event a running plugin wants. Returns -1 when the bus has no place left. */
int plugin_events_init(void);
/* Ends the thread; what is queued is not sent. Before plugin_mgr_shutdown(). */
void plugin_events_shutdown(void);

#ifdef __cplusplus
}
#endif

#endif /* HARMONY_PLUGIN_EVENTS_H */
