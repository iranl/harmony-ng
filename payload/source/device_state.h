#ifndef HARMONY_DEVICE_STATE_H
#define HARMONY_DEVICE_STATE_H

/*
 * Device state (docs/API.md section 13, roadmap 3.4 and 3.5; capabilities "device_state" and
 * "device_state_reports"): for each device whose stateSource is not "assumed", whether it is on
 * and whether its source can see it. Kept in RAM only. Two sources are measured here:
 *   - bt_link (13.2): from the link events hub_btstack pushes on hub_daemon's Bluetooth reply
 *     socket (bt_ack.c); from its status file (link_end, link_ms per host, read by the state
 *     watcher thread, state_watch.c) while it sends none (an older hub_btstack);
 *   - probe (13.3): one worker thread opens a TCP connection, or makes one HTTP GET, to each
 *     probe target every 10 s, all at once with a 2 s limit.
 * The "ha" source takes reports (13.4) from three ways in (WebSocket action device_state,
 * POST /api/device-state, MQTT <base>/device_state/report), and the "plugin" source takes
 * reports from the plugin datagram socket (HARMONY_HUB_SOCKET, roadmap 1.5), all through
 * device_state_report().
 * Readers: GET /api/device-state, the device_state event, the snapshot, MQTT <base>/device_state.
 */

#include <stddef.h>
#include "cJSON.h"
#include "state_rule.h"

#ifdef __cplusplus
extern "C" {
#endif

/* At most this many devices can have a probe (13.3) */
#define DEVICE_STATE_MAX_PROBES 32

/* The command states of the last accepted report (13.4 "commands"), for hub_rf (rf_cmdstate.h):
 * one line a command, "<device>\t<power>\t<level>\t<name>", written whole by device_state_tick()
 * after each change. RAM (tmpfs) only. */
#define DEVICE_STATE_CMD_FILE "/tmp/cmd_state"

/* Tests: another state file (NULL: the default); the next tick writes it */
void device_state_set_cmd_file(const char *path);

/* Builds the table from devices.json, hooks the config store (every save, import or reload
 * rebuilds it) and starts the probe thread. Once, before the main loop. */
int device_state_init(void);

/* Main loop: a rebuild after a configuration change, the 10 s hold of a Bluetooth host that
 * closed its link, and the device_state event (changed entries, at most once a second each). */
void device_state_tick(void);

/* hub_btstack's status file as parsed (before bt_status_normalize takes link_end and link_ms
 * out); NULL when there is no file (hub_btstack not running). Any thread. Used while hub_btstack
 * sends no link events (an older one, or none running): see device_state_feed_bt_links. */
void device_state_feed_bt_status(const cJSON *bt);

/* The same from hub_btstack's link events (bt_ack.c, roadmap 3.3): every host's link; alive 0
 * when hub_btstack is gone. Same rules as the status file. Any thread. */
struct bt_ack_link;
void device_state_feed_bt_links(const struct bt_ack_link *links, int n, int alive);

/* Every entry as GET /api/device-state lists it (a new array; device: only that device's entry,
 * none when it has no state source). Any thread. */
cJSON *device_state_entries(const char *device);

/* Called on the main loop with each device_state event's payload ({"devices": [...]}) before it
 * goes out; hub_daemon passes the Home Assistant devices' changes to hub_rf with it (remotes,
 * docs/HARMONY_RF_PROTOCOL.md 5.3). NULL: none. */
void device_state_set_listener(void (*fn)(const cJSON *payload));

/* The device's state for the activity machine (docs/ACTIVITY_FSM_DESIGN.md 5.3), the one way it reads
 * it: before a step, for a verified step, for a transition that takes over, for Help. A value older
 * than the Hub's last command to the device, or one set aside after it, is unknown here
 * (state_rule.h); the readers above and the device_state event show every value as it comes. */
typedef struct {
    int known_source;     /* 0: the device has no state source (assumed) */
    int link;             /* its source is a Bluetooth link */
    int available;        /* the source can see the device, as the readers above show it */
    int power;            /* 1 on, 0 off, -1 unknown */
    char input[64];       /* "" unknown */
    int shown_power;      /* the same as the source shows them, whatever the Hub sent */
    char shown_input[64];
    long long until_ms;   /* a value set aside counts from then on (CLOCK_MONOTONIC), 0: none is */
    long long read_ms;    /* since when the source can say what it shows (sr_state_t) */
    long long on_ms;      /* when the Hub last switched it on, or may have (sr_on_ms()); 0 none */
    long long power_ms;   /* the Hub's last power command, and its last input command; 0 none */
    long long input_ms;
    int power_late;       /* that power command found the state it was judged by late (sr_cmd_t) */
} device_view_t;
void device_state_view(const char *device, device_view_t *v);
/* The Bluetooth link to a host, whatever the state source of its device is: 1 up, 0 down, -1 unknown
 * (hub_btstack is not running, or has not said yet) */
int device_state_link(const char *bdaddr);

/* A command that switches the device's power or its input goes out now (hw_action.c, every origin).
 * ha_device: the HomeAssistant device a Combined device's "ha" command goes to, NULL none: it counts
 * for both. input: sr_input_key() of the name in the device's "inputs" it leads to, 0 when it cannot be told.
 * macro: the number of the first command that counted of the macro it belongs to, 0 none. Returns the
 * command's number, 0 when nothing here follows from it: no state source and no power on, or it counts
 * with one before it. */
unsigned device_state_command(const char *device, const char *ha_device, sr_kind_t kind, uint32_t input, unsigned macro);
/* The command with that number surely did not reach its device: it does not count */
void device_state_command_failed(unsigned seq);
/* When the Hub last switched a device on (CLOCK_MONOTONIC), any of them, with a state source or without:
 * a power on, or a toggle that is not known to switch off. 0 never */
long long device_state_last_on_ms(void);

/* fn runs after each round of new values, on any thread, with the table's lock held: it must not
 * call back here, nor take a lock that is held around a call to here. */
void device_state_set_change_listener(void (*fn)(void));

/* Something changed devices.json (a save, an import, a cache reload): the next tick rebuilds the
 * table. Any thread; the config store calls it. */
void device_state_config_changed(void);

/* Who sent a report: a WebSocket client's socket (0 or more), or one of these */
#define DEVICE_STATE_SENDER_MQTT   (-1) /* the broker, trusted as admin (8.1); = HUB_CMD_ORIGIN_MQTT */
#define DEVICE_STATE_SENDER_REST   (-3) /* POST /api/device-state */
#define DEVICE_STATE_SENDER_PLUGIN (-4) /* plugin datagram on HARMONY_HUB_SOCKET (roadmap 1.5) */

/* A report (docs/API.md 13.4) from any of the three ways in, all checked and applied here. The
 * caller checked the admin role. Returns the HTTP code (200, 400, 403, 409, 429, 500) and sets
 * *answer to the answer object (the REST body; the fields of the WebSocket ack). RAM only; the
 * device_state event goes out from the next tick. Any thread. */
int device_state_report(const cJSON *obj, int sender, cJSON **answer);

/* POST /api/device-save: dev is the device as it will be saved, devs the whole list it is in.
 * 0 when its stateSource and stateProbe can be used; -1 with the reason, naming the field, in err
 * (13.1, 13.3): a source the device cannot have, a stateProbe that cannot be used (whatever the
 * source), or a 33rd probe counted as the loader counts. Run on every save of a device. */
int device_state_check_save(const cJSON *dev, const cJSON *devs, char *err, size_t err_sz);

#ifdef __cplusplus
}
#endif

#endif /* HARMONY_DEVICE_STATE_H */
