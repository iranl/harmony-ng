#ifndef HARMONY_HW_ACTION_H
#define HARMONY_HW_ACTION_H

#include <limits.h>
#include <stddef.h>
#include <stdint.h>
#include "cJSON.h"
#include "key_trace.h"
#include "state_rule.h"
#include <unistd.h>

#ifndef DEBUG_LOG_CONFIG
#define DEBUG_LOG_CONFIG "/data/harmony/debug_logging.conf"
#endif
#ifndef BT_DEBUG_FLAG
#define BT_DEBUG_FLAG "/data/harmony/bt_remote_debug"
#endif

/* Set while this thread sends a key that just came from a remote (the key channel from hub_rf):
 * the gaps between commands (interDeviceDelay, interKeyDelay, holdInterKeyDelay) are for sequences, a live key goes
 * out at once */
extern __thread int g_live_remote_key;

/* Set while hw_macro_tick() sends a step of a command sequence. The 90 ms duplicate filter, which
 * is for a remote's pulses, leaves the step alone, and a send that is skipped without an error for
 * other callers (Bluetooth without a paired host, MQTT without a broker) returns one: stopOnError
 * must know that nothing went out. */
extern __thread int g_macro_step;

/* Set while hw_hold.c sends the press, a beat or the release of a hold somebody gave a length: the
 * key goes down and stays down whatever the command's class, which is for a key kept pressed. */
extern __thread int g_timed_hold;

/* Key trace (key_trace.h) of the key from a remote this thread is sending: when hub_rf received
 * it, handed it over and when hub_daemon took it from the key channel; rx_ms 0 = not a key from
 * a remote. The send that starts first hands it to the hook of hw_set_key_start_hook() (GET
 * /api/latency) and clears it, so a key is counted once. With debug logging on the times also go
 * to hub_btstack in a "TS" line before a Bluetooth command; hub_btstack adds its own times and
 * writes one line per key to /tmp/key_trace.log. */
extern __thread key_trace_t g_key_trace;

/* The hook that gets each traced key when its command starts (key_latency_record in
 * hub_daemon); NULL: none */
void hw_set_key_start_hook(key_trace_hook_t hook);

static inline int is_debug_log_enabled(void) {
    return (access(DEBUG_LOG_CONFIG, F_OK) == 0 || access(BT_DEBUG_FLAG, F_OK) == 0);
}

#define IR_PORT_INTERNAL  (1 << 0) /* 1 */
#define IR_PORT_BLASTER1  (1 << 1) /* 2 */
#define IR_PORT_BLASTER2  (1 << 2) /* 4 */
/* Hub Pro 2400 only: jacks 3 to 6 (issue #827). A standard Hub has outputs 0 to 2. */
#define IR_PORT_JACK3     (1 << 3) /* 8 */
#define IR_PORT_JACK4     (1 << 4)
#define IR_PORT_JACK5     (1 << 5)
#define IR_PORT_JACK6     (1 << 6)
/* Every output of the Hub: on a standard Hub the same three as 7 */
#define IR_PORT_ALL       0x7f
/* The screen remote's own emitter ("RF remote"): a saved command
 * with this bit goes out from a remote over RF (rf_ir_push.h), never from the Hub's outputs.
 * Bit 7, the one bit left above the Hub's seven outputs (bits 3 to 6 are the Pro's jacks).
 * Stock's "remote only" was controlPort 0, which Harmony-NG keeps for "no blasters". Codes sent
 * as they are (Pronto, raw, a keycode given directly) take only IR_PORT_ALL: the remote holds
 * saved commands only. */
#define IR_PORT_REMOTE    (1 << 7) /* 128 */
#define IR_PORT_VALID     (IR_PORT_ALL | IR_PORT_REMOTE) /* 255: the bits a controlPort or port may have */

#ifdef __cplusplus
extern "C" {
#endif

extern int g_dry_run;


/*
 * Direct Hardware IR Transmit via /dev/i2s
 * Encodes Pronto Hex string into binary waveform and transmits it on the specified blaster
 * ports as one press, the frames a tap of a saved command sends (ir_press_repeat_parts()):
 * repeats is the press's N, 0 to IR_PRESS_MIN_REPEATS_MAX; negative: not given,
 * IR_PRESS_MIN_REPEATS_DEFAULT.
 * Returns 0 on success, negative on error.
 */
int hw_ir_send_pronto(const char *pronto_hex, uint8_t ports, int repeats);

/*
 * Direct Hardware IR Transmit with raw microsecond timings.
 */
#ifdef TEST_HARNESS
cJSON *hw_test_last_raw_json(void);
#endif
int hw_ir_send_raw(uint32_t freq_hz, const uint32_t *timings_us, size_t count, uint8_t ports, uint8_t repeats);

/*
 * A held IR key (HW_BTN_ACTION_PRESS) repeats until its release. It also stops by itself when
 * no hold (HW_BTN_ACTION_REPEAT, the heartbeat of the key that is down) came for this long:
 * a lost release must not leave a key repeating. The stock firmware allows 500 ms for holds
 * 300 ms apart; remotes on older harmony-ng firmware send their first hold after 450 ms.
 */
#define HW_IR_HOLD_DEADLINE_MS 600

/*
 * A key that sends one frame per hold (a code without a repeat sequence) waits this much longer
 * for its next hold: one hold interval of the remote, so one lost hold costs one frame and does
 * not end the key. Nothing goes out while it waits.
 */
#define HW_IR_HOLD_PER_HOLD_EXTRA_MS 300

/*
 * A timed hold (hw_hold.c) knows its length at the press: the next press of an infrared key on
 * the calling thread keeps playing for hold_ms plus HW_IR_HOLD_DEADLINE_MS from the moment it
 * goes on air (after the gap the send waits before it), even when its holds come late (a caller's
 * loop busy with another device's delay), so only its release or another infrared send ends it.
 * Used once, by that press; 0 clears it.
 */
void hw_ir_hold_next_press_for(uint32_t hold_ms);

/*
 * How long the last hw_device_command_send_action() of the calling thread waited before its
 * command went out: a send in progress, then the device's interDeviceDelay or interKeyDelay. A
 * timed hold counts its time from the end of that wait, so the key is down for all of it.
 */
uint32_t hw_last_send_wait_ms(void);

/*
 * Ends the held IR key, if any, after the frame on air (does not wait for it).
 */
int hw_ir_cancel(uint8_t ports);

/*
 * Direct Hardware IR Transmit for Harmony KeyCode (G:<Proto>:()(0x...):repeats or Pronto), as
 * one press like hw_ir_send_pronto(): repeats is its N (negative: not given,
 * IR_PRESS_MIN_REPEATS_DEFAULT). A learned code (F<carrier>P...S...) goes out once.
 */
int hw_ir_send_harmony_keycode(const char *keycode, uint8_t ports, int repeats);
/* 1 when code is one POST /api/ir-send's "pronto" (or "code") sends: Pronto hex, or a Harmony
 * code (G:..., a learned F<carrier>P...S...) the encoder understands; 0 otherwise (400 there, not
 * a failed send). Encodes only, sends nothing. */
int hw_ir_code_encodes(const char *code);

/* Button actions for hold/repeat normalization */
#define HW_BTN_ACTION_TAP     0
#define HW_BTN_ACTION_PRESS   1
#define HW_BTN_ACTION_REPEAT  2
#define HW_BTN_ACTION_RELEASE 3

/*
 * A key held for a set time (hw_hold.c): pressed, kept down with a hold (HW_BTN_ACTION_REPEAT)
 * every HW_HOLD_BEAT_MS, as a remote does while a key is down (a held infrared key repeats only
 * while they come, HW_IR_HOLD_DEADLINE_MS), and released when the time is up. The one timing of
 * a timed hold for every sender: the MQTT send_command sequencer, activity and device sequence
 * steps (orchestrator.c) and Test Live. No thread and no condition variable (the Hub's kernel has
 * no futex): the caller's loop calls hw_hold_tick() at least every HW_HOLD_BEAT_MS, or
 * hw_hold_run() does it in place.
 *
 * Infrared has one transmitter: a held infrared key ends when another infrared command goes
 * out, and the holds that follow do not start it again (hw_action.c, the held-key player). A
 * late hold does not end it: the press gives the player the length of the hold
 * (hw_ir_hold_next_press_for()). The time of the hold starts when the key goes down, after the
 * gap the send waits before the press (hw_last_send_wait_ms()).
 *
 * Bluetooth: hub_btstack keeps one pressed key for all hosts. Any other Bluetooth key ends a held
 * Bluetooth key, and the orchestrator releases its other Bluetooth holds before a Bluetooth press
 * (hw_device_command_is_bt(): per command, as the sender decides).
 */
#define HW_HOLD_BEAT_MS 300
/* hub_btstack releases a held key by itself after HOST_KEY_HOLD_MAX_MS (bt_hid.c): keep the two equal */
#define HW_HOLD_MAX_MS 10000

typedef struct {
    int active;
    int match_mode;         /* as for hw_device_command_send_action(): 1 by id, 2 by name, 0 either */
    char target[128];
    char command[64];
    char command_id[32];
    char transport[16];
    char plugin[64];
    int by_class;           /* set before the press: nobody gave the length, so a fire_once command
                             * is still sent once (g_timed_hold) */
    uint64_t release_ms;    /* CLOCK_MONOTONIC */
    uint64_t next_beat_ms;
} hw_hold_t;

/* CLOCK_MONOTONIC in ms, the clock of the hold functions */
uint64_t hw_hold_now_ms(void);
/* ms, at most HW_HOLD_MAX_MS; 0 for a negative value */
uint32_t hw_hold_clamp_ms(long ms);
/* Presses command and holds it hold_ms (at most HW_HOLD_MAX_MS) from now_ms. A key h still
 * holds is released first. Returns the press's result: on an error nothing is held. */
int hw_hold_press(hw_hold_t *h, const char *target, int match_mode, const char *command,
                  uint32_t hold_ms, uint64_t now_ms);
int hw_hold_press_ref(hw_hold_t *h, const char *target, int match_mode,
                      const char *command_id, const char *command, const char *transport,
                      const char *plugin_id, uint32_t hold_ms, uint64_t now_ms);
/* Sends the hold that is due, or the release when the time is up; 1 while the key is held */
int hw_hold_tick(hw_hold_t *h, uint64_t now_ms);
/* When hw_hold_tick() has something to send next; 0 when nothing is held */
uint64_t hw_hold_next_ms(const hw_hold_t *h);
/* Releases the held key now (a cancel); nothing when none is held */
void hw_hold_release(hw_hold_t *h);
/* Presses, holds and releases in place: returns after the release (Test Live) */
int hw_hold_run(const char *target, int match_mode, const char *command, uint32_t hold_ms);

/*
 * Direct device command dispatcher: looks up device and command in json,
 * encodes protocol waveform, and sends directly via I2S, BTstack FIFO, or MQTT.
 */
int hw_device_command_send_action(const char *target, int match_mode, const char *command, int action);
/* As _send_action, with a numeric argument for plugin commands (the datagram's "value"). A
 * plugin command with "range": [min, max] refuses a value outside it with HW_ERR_VALUE_RANGE,
 * and the senders without a value (HW_VALUE_NONE: remote keys, activity steps, send_command
 * without "value") with HW_ERR_VALUE_MISSING. Other command types ignore the value. */
int hw_device_command_send_value(const char *target, int match_mode, const char *command, int action, int value);
/* The device's command whose keyCode is keycode (any case, "PS3:54"), as its name and id ("" when
 * it has none): 1 found, 0 no such device or command. For a key passed through by its code (a BD
 * remote's key to a PlayStation 3 device, docs/API.md 6.2c). */
int hw_device_command_for_keycode(const char *target, const char *keycode,
                                  char *name, size_t name_len, char *id, size_t id_len);
int hw_device_command_send_ref(const char *target, int match_mode,
                               const char *command_id, const char *command,
                               const char *transport, const char *plugin_id,
                               int action, int value);
int hw_device_command_send_api_ref(const char *target, int match_mode,
                                   const char *command_id, const char *command,
                                   const char *transport, const char *plugin_id,
                                   int action, int value);
/* A press or tap that is not sent on purpose (a remote's key that came too late): its
 * device_command event only, "skipped" with this reason (docs/API.md 14.3) */
void hw_device_command_skipped_ref(const char *target, int match_mode,
                                   const char *command_id, const char *command,
                                   const char *transport, const char *plugin_id,
                                   int action, const char *reason);
/* The device_command events of the keys hub_btstack sends to a host itself (bt_ack.h) */
void hw_bt_events_init(void);
#define HW_VALUE_NONE INT_MIN
/* outside the errno range: the infrared senders return -errno codes (-7 is -E2BIG) */
#define HW_ERR_VALUE_RANGE (-1007)
#define HW_ERR_VALUE_MISSING (-1008)
/* an HTTP/TCP command not sent: the send queue of net_action.c is full */
#define HW_ERR_QUEUE_FULL (-1009)
/* a combined device's command whose transport the device no longer lists: not sent */
#define HW_ERR_TRANSPORT_OFF (-1010)
/* multiple commands on a combined device match the given name without commandId/transport */
#define HW_ERR_AMBIGUOUS_CMD (-1011)
/* an infrared command without a code (keyCode and raw empty): nothing to send */
#define HW_ERR_NO_CODE (-1030)
#define HW_ERR_NO_CODE_TEXT "The command has no code to send"
/* A saved Bluetooth script (bt_script.h) did not start: another runs on its host, or
 * BT_SCRIPT_MAX_ACTIVE run (503); a line of it is no step (409) */
#define HW_ERR_BT_SCRIPT_BUSY (-1033)
#define HW_ERR_BT_SCRIPT_BAD (-1034)
/* A command bound to "RF remote" only (IR_PORT_REMOTE): no screen remote that can send IR holds
 * it, or the one asked did not answer (asleep, out of range) */
#define HW_ERR_REMOTE_IR (-1035)
#define HW_ERR_REMOTE_IR_TEXT "Remote not reachable: no remote sent the IR command"
/* only with g_macro_step, 0 for any other caller: no host paired, no broker connected */
#define HW_ERR_BT_NO_HOST (-1031)
#define HW_ERR_MQTT_OFF (-1032)
/* a Home Assistant device named by its name, not its id (docs/API.md 12.2): refused from the
 * first use, so a caller never works until a rename and then breaks */
#define HW_ERR_HA_BY_NAME (-1012)
/* a Home Assistant device or command with exported false (an import took it, or it left the
 * export): not sent until a catalog lists it (12.3) */
#define HW_ERR_HA_NOT_EXPORTED (-1013)
/* Home Assistant commands (12.1, 12.4): not sent */
#define HW_ERR_HA_NO_BRIDGE (-1015)      /* 503: no bridge */
#define HW_ERR_HA_AUTH_OFF (-1016)       /* 403: authentication is off */
#define HW_ERR_HA_MQTT_LOGIN (-1017)     /* 403: over MQTT without a broker login */
#define HW_ERR_HA_LEGACY (-1018)         /* 403: port 8088 */
#define HW_ERR_HA_VALUE_REQUIRED (-1019) /* 400: a slider or select command without a value */
#define HW_ERR_HA_TOO_MANY (-1020)       /* 503: a fifth REST request would wait for a result */
/* 400: the caller's "value" is not an integer and the command is not a Home Assistant one */
#define HW_ERR_VALUE_NOT_INT (-1021)
#define HW_ERR_HA_BY_RANGE (-1022)       /* 400: "by" is no number other than 0, or came with a value */
#define HW_ERR_HA_NO_BY (-1023)          /* 400: "by" for a slider the catalog does not mark, or a select */
/* The largest "by" either way: the whole range of the widest slider, a white's kelvins (12.2) */
#define HA_BY_MAX 65535
#define HW_ERR_HA_NOT_EXPORTED_TEXT "not exported by Home Assistant"
#define HW_ERR_HA_NO_BRIDGE_TEXT "Home Assistant not connected"
#define HW_ERR_HA_AUTH_OFF_TEXT "Home Assistant devices need authentication"
#define HW_ERR_HA_MQTT_LOGIN_TEXT "Home Assistant devices take commands over MQTT only when the Hub logs in to the broker " \
                                  "with a user name and a password (MQTT settings)"
#define HW_ERR_HA_LEGACY_TEXT "Home Assistant devices are not available on port 8088"
#define HW_ERR_HA_TOO_MANY_TEXT "too many waiting Home Assistant commands"

/* The HTTP status and the error text of a sender's result (0: 200 and NULL). One table for
 * POST /api/ir-send and the send_command action (WebSocket, MQTT). */
int hw_send_result_http(int rc, const char **text);

/*
 * Home Assistant commands (docs/API.md 12.4) leave through ha_command.c. hub_daemon installs
 * these at start (ha_command_daemon.c); without them (the unit tests that link this file alone)
 * a Home Assistant command answers HW_ERR_HA_NO_BRIDGE.
 */
#include "ha_command.h"
typedef struct {
    int (*send)(const ha_cmd_t *cmd, int action); /* ha_command_send */
    int (*connected)(void);                       /* ha_command_bridge_connected */
    int (*auth_enabled)(void);                    /* NULL: not checked */
} hw_ha_hooks_t;
void hw_set_ha_hooks(const hw_ha_hooks_t *hooks);

/* The commands that switch a device's power or its input, whoever sent them, for the rule on old
 * device states (state_rule.h). hub_daemon installs device_state.c's functions; without them nothing
 * is noted. sent runs right before the send, undone when a macro could not begin (any other command's
 * refusal: dcmd_set_undone_listener()). */
typedef struct {
    unsigned (*sent)(const char *device, const char *ha_device, sr_kind_t kind, uint32_t input, unsigned macro);
    void (*undone)(unsigned seq);
} hw_state_hooks_t;
void hw_set_state_hooks(const hw_state_hooks_t *hooks);
/* The refusal a send of this command would get from the gates of 12.1 and 12.4 (by name, not
 * exported, authentication off, port 8088, MQTT without a login, a value required, no bridge),
 * with the calling thread's context; 0 for a command that is not a Home Assistant one, or one
 * that would go out. For the senders that queue (lists, repeats, holds): checked when queued. */
int hw_device_command_ha_check_ref(const char *target, int match_mode,
                                   const char *command_id, const char *command,
                                   const char *transport, const char *plugin_id);
/* 1 when the command goes to Home Assistant (a HomeAssistant device, a Combined device's "ha"
 * command); its class (ha_command_class) in cls */
int hw_device_command_ha_class_ref(const char *target, int match_mode,
                                   const char *command_id, const char *command,
                                   const char *transport, const char *plugin_id,
                                   char *cls, size_t cls_len);
/* The fixed value of a binding or step that names a Home Assistant slider or select (12.4
 * "Fixed values in bindings"): 0 (also for any other command, one not found, or no value given:
 * such a binding saves and sends nothing at a press), or HW_ERR_VALUE_RANGE for a value the
 * command does not take. at_save: checked as a save checks it, where a select option need only be
 * one a catalog could offer (1 to HA_OPTION_MAX bytes, no '<', '>' or control characters), not one
 * of the current catalog's: an option a later catalog drops stays saved, and its press sends
 * nothing until a catalog offers it again. 0: as a send checks it (Test Live). by: the binding's
 * "by" (NULL for a step, which has none): HW_ERR_HA_BY_RANGE, HW_ERR_HA_NO_BY; at_save the slider
 * need not be marked in the current catalog. */
int hw_device_command_value_check_ref(const char *target, int match_mode,
                                      const char *command_id, const char *command,
                                      const char *transport, const char *plugin_id_filter,
                                      const cJSON *value, const cJSON *by, int at_save);
/* Every step of a sequence (JSON steps): the first refusal, or 0. own_device: a power sequence,
 * whose steps are all that device's commands (its deviceIds are not read); NULL for an activity's.
 * seq names the sequence in the refusal text written to why ("value out of range: seq[2] (device
 * 4, command Input)"). at_save as for hw_device_command_value_check_ref(): 1 for a save, 0 for
 * steps about to run (Test Live). */
int hw_steps_value_check(const cJSON *steps, const char *own_device, const char *seq, int at_save, char *why,
                         size_t why_len);
/* The step contract of a sequence about to be saved ("complete", "verify", "on_fail",
 * step_contract.h): 0, or -1 with the first refusal in why ("seq[2]: ..."). Also refused: acked for a
 * command whose transport never confirms anything (infrared, TCP, MQTT); one that is not found is
 * accepted. What the device of a verified step can show: config_steps_verify_check(). */
int hw_steps_contract_check(const cJSON *steps, const char *own_device, const char *seq, char *why, size_t why_len);
/* Every binding at any depth of a key map, Bluetooth remote map or screen layout (keys, screen
 * buttons, favourites, longPress / doublePress, layer bindings): an object with a command and a
 * deviceId (or targetDevice), or, under "devices.<id>", one without them (the device comes from
 * the section key, as hub_rf reads a device page). The first refusal (text with the binding's
 * path in why), or 0. Checked as a save checks them (at_save). */
int hw_bindings_value_check(const cJSON *j, char *why, size_t why_len);
/* Removes the "value" of every step whose command is found and takes none (a command other than a
 * Home Assistant slider or select, a delay): a save stores a value only where it is used. A step
 * whose command is not found keeps it (a command the same device save adds). */
void hw_steps_drop_unused_values(cJSON *steps, const char *own_device);
/* The kind (12.2: button, switch, slider, select) of the Home Assistant command a send of command
 * on target lands on: 1 and out filled, or 0 when it is no Home Assistant command */
int hw_device_command_ha_kind(const char *target, int match_mode, const char *command, char *out, size_t len);
/* 1 when a command of this device must never go out as an infrared code: the device is a
 * HomeAssistant device (whatever the command), or the command is a Combined device's "ha" one
 * (12.4). The activity steps' fallback for a command name that is itself a code asks this. */
int hw_device_command_never_ir(const char *target, int match_mode,
                               const char *command_id, const char *command,
                               const char *transport, const char *plugin_id);
/* 1 when value fits the command's "range" (or the command has none) */
int hw_command_value_in_range(const cJSON *cmd, int value);
/* 1 when the device's command (exact name, any case) is a plugin command with a range, so a
 * send without a value would be refused. 0 while the command's infrared alternative is on: the
 * infrared send takes no value. 2 for a Home Assistant slider or select command (12.4). */
int hw_device_command_needs_value(const char *target, int match_mode, const char *command);
int hw_device_command_needs_value_ref(const char *target, int match_mode,
                                      const char *command_id, const char *command,
                                      const char *transport, const char *plugin_id);
int hw_device_command_send(const char *device_id, const char *command);
int hw_device_command_send_by_id(const char *device_id, const char *command);
int hw_device_command_send_by_name(const char *device_name, const char *command);
int hw_device_exists(const char *target, int match_mode);
/* 1 when the command of a combined device names a transport the device no longer lists: the
 * sender refuses it (HW_ERR_TRANSPORT_OFF). 0 for any other device or command. */
int hw_device_command_transport_off(const char *target, int match_mode, const char *command);
int hw_device_command_transport_off_ref(const char *target, int match_mode,
                                        const char *command_id, const char *command,
                                        const char *transport, const char *plugin_id);
/* 1 when the command goes to hub_btstack, decided as the sender does: a device of type BT, a HID:
 * code or a link command; for a combined device, its command's transport. The device by id or
 * name (match_mode as hw_device_command_send_action()). */
int hw_device_command_is_bt(const char *target, int match_mode, const char *command);
/* The same, by command id (its name when the id is stale), or by name when command_id is empty;
 * transport and plugin_id (NULL or empty: none) pick among commands of one name as the sender does */
int hw_device_command_is_bt_ref(const char *target, int match_mode, const char *command_id, const char *command,
                                const char *transport, const char *plugin_id);
/* 1 when nothing ever says whether the command arrived: it goes out over infrared, TCP or MQTT. 0
 * for any other transport, for a macro and for a command that is not found. */
int hw_device_command_unconfirmed_ref(const char *target, int match_mode, const char *command_id, const char *command,
                                      const char *transport, const char *plugin_id);
int hw_device_command_exists(const char *target, int match_mode, const char *command);
int hw_device_command_exists_ref(const char *target, int match_mode,
                                 const char *command_id, const char *command,
                                 const char *transport, const char *plugin_id);
int hw_device_command_ambiguous_ref(const char *target, int match_mode,
                                    const char *command_id, const char *command,
                                    const char *transport, const char *plugin_id);
/* A copy of the command the sender takes for this reference (by command id, its name when the
 * id is stale, else by name with transport and plugin_id as filters), or NULL when the device
 * or the command is not found. The caller deletes it. An activity's steps read a macro's steps
 * with it (orchestrator_queue.c). */
cJSON *hw_device_command_copy_ref(const char *target, int match_mode, const char *command_id, const char *command,
                                  const char *transport, const char *plugin_id);

/* The Hub's name for plugins (settings hub_name), sent as "hub_name" in every plugin datagram: a
 * plugin that registers the Hub on its device (a Samsung TV's list of allowed devices) shows it.
 * HW_HUB_NAME_DEFAULT when none was set (or the old default "Harmony Hub", the stock Logitech
 * name). Set by apply_hub_settings() at start and on every settings save. */
#define HW_HUB_NAME_DEFAULT "Harmony-NG Hub"
void hw_set_hub_name(const char *name);
void hw_get_hub_name(char *out, size_t len);

/*
 * In-process handler for commands of MQTT-type devices: hub_mqtt publishes the device's pulse
 * (its topic template, "1" then "0" after mqttPulseMs); not 0 when it could not (no broker).
 * Registered by hub_mqtt_init(); the
 * command is also posted to /api/button-press so the bus gets the button event.
 */
typedef int (*hw_mqtt_button_handler_t)(const char *device_id, const char *dev_name, const char *command);
void hw_set_mqtt_button_handler(hw_mqtt_button_handler_t handler);

typedef int (*hw_macro_handler_t)(const char *device_id, const cJSON *macro_cmd);
void hw_set_macro_handler(hw_macro_handler_t handler);

/* Runs a saved Bluetooth script (bt_script.h) on the host bdaddr through hub_btstack instance inst
 * (bt_route.h); hub_daemon registers bt_script_start_to(). Without a handler (the unit tests) such
 * a command answers -1. */
typedef int (*hw_bt_script_handler_t)(const char *device_id, const char *inst, const char *bdaddr, const char *script);
void hw_set_bt_script_handler(hw_bt_script_handler_t handler);

/* IR from a screen remote's own emitter ("RF remote", IR_PORT_REMOTE): hub_daemon sets a handler
 * that asks hub_rf (POST /api/rf/ir-play). slot 0: hub_rf picks the remote; action
 * HW_BTN_ACTION_*; toggle -1: the remote's own. Returns 0 when the remote took it. Unset (the
 * tests): every such send fails with HW_ERR_REMOTE_IR. */
typedef int (*hw_remote_ir_handler_t)(int slot, const char *device_id, const char *command, const char *command_id,
                                      int action, int toggle);
void hw_set_remote_ir_handler(hw_remote_ir_handler_t handler);
/* The key being sent came from this remote slot (0: not a remote's key); the remote sent its IR
 * code itself (g_key_ir_sent, RF_FLAG_IR_SENT) with toggle bit g_key_ir_toggle (-1: none given).
 * Set by the key channel around the send (http_api_remotes.c). */
extern __thread int g_key_slot;
extern __thread int g_key_ir_sent;
extern __thread int g_key_ir_toggle;

/*
 * Sends a BT HID report directly via BTstack FIFO (/tmp/bthid_input).
 */
int hw_bthid_send_report(const uint8_t *report, size_t len);
/* RELEASE to hub_btstack: every key it still holds on any host goes up. 0 when the pipe took it. */
int hw_bt_release_all(void);
/* The Bluetooth host a device's keys go to: its bdaddr in config/devices.json; for a device of
 * type BT without one, the default host. 1 and the address in out, 0 when the device has none. */
int hw_device_bt_host(const char *device_id, char *out, size_t outlen);
/* The same, and the device's hub_btstack instance (bt_route.h) in inst (BT_ADAPTER_ID_MAX + 1
 * bytes; may be NULL): "default" when the device is not found */
int hw_device_bt_host_inst(const char *device_id, char *out, size_t outlen, char *inst);
/* Closes the Bluetooth link of a device's host (disconnect_host <addr> to hub_btstack), as the
 * stock firmware does after a Bluetooth device's power-off command. 0 when sent, -1 without a host. */
int hw_device_bt_disconnect(const char *device_id);
/*
 * Plugin socket command dispatcher: sends formatted command JSON to /tmp/plugins/<plugin_id>.sock
 */
int hw_plugin_command_send(const char *plugin_id, const char *dev_id, const char *dev_name,
                          const char *command, int action, int value, const cJSON *config);
/* Copies the request id ("id") of the last plugin command sent by the calling thread into out
 * (empty string if none was sent in the last hw_device_command_send* call). */
void hw_plugin_last_req_id(char *out, size_t out_sz);

#ifdef __cplusplus
}
#endif

#endif /* HARMONY_HW_ACTION_H */
