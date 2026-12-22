#ifndef HARMONY_REMOTE_SLOTS_H
#define HARMONY_REMOTE_SLOTS_H

/* RF remote slots of the Hub's CC2544, 1-based. Its pipe table has 6 entries (pipes 0x20..0x25,
 * 0x30..0x35, 0x40..0x45), and stock hal_hub (libhal_get_paired_device_info) reads paired devices
 * 1 to 6. Used by hub_rf and hub_daemon. */
#define REMOTE_SLOT_MAX 6

/* The key layers of the RF remote slots (rf_keymap.h), for hub_btstack: a Bluetooth remote whose
 * map has "layerSlot" shares one (docs/API.md 6.7) and reads it here at every key, with no
 * request to hub_rf. hub_rf writes the file when it starts and whenever a layer is turned on or
 * off (a new file, renamed into place). One line per slot whose layer was turned on:
 *
 *   <slot> <switches> <activity>[ <name>]
 *
 * the activity it was turned on in, the count of activity switches (/tmp/activity_switches) by
 * then, and the name of a named layer. The layer is on only while that activity runs and that
 * count stands: the reader checks both, as hub_rf does at every key. An empty file: every layer
 * is off. No file: hub_rf has not run since the Hub started, and no state is known. */
#ifndef RF_LAYER_FILE
#define RF_LAYER_FILE "/tmp/rf_layers"
#endif

/* A remote's button map (remote_slotN_map.json, bt_remote_map.json) and the web remote layouts
 * (web_remote_layouts.json): the saves refuse a body of this size or more (also the HTTP body
 * limit of their routes, http_server.c), and so does a restore; hub_rf, hub_btstack and the GET
 * routes load a file below it (the GET routes answer 500 for a larger one), and hub_daemon
 * rewrites a larger one compact at its start when it then fits (remote_map_compact.c). Two
 * readers take more on purpose: the map clean-up after a delete and the Home Assistant reference
 * count read up to 512 KB (http_api_devices.c, ha_bridge_daemon.c), so they still clean and count
 * a map over the limit. http_api_remotes.c defines it again; a _Static_assert there against
 * REMOTE_MAP_FILE_MAX_HEADER fails the build when the two differ. */
#define REMOTE_MAP_FILE_MAX (256 * 1024)
enum { REMOTE_MAP_FILE_MAX_HEADER = REMOTE_MAP_FILE_MAX };

#endif /* HARMONY_REMOTE_SLOTS_H */
