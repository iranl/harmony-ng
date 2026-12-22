# Activity transitions as a state machine

Design document, version 0.9 (2026-12-14). Status: agreed (roadmap task 3.1, discussion #452),
not implemented. Device names used as examples (a TV, a streamer, a soundbar) stand for any
device of that transport.

Roadmap tasks covered: 3.2 (sections 3, 4), 3.3 (8), 3.4 to 3.6 (5), 3.7 (9), 3.8 and 3.9 (10),
3.10 and 3.11 (11, 13), 3.12 (11); 4.1 and 4.2 use 5.1 and 9; Home Assistant commands (4.3 to 4.6,
discussion #351) use the step contract of section 4 and the rules of 7.

Changes in 0.9: a reported input that is not one of the device's names no longer refuses the
device's entry: the entry is applied with the input null and the report's answer names the
device (5.1, `docs/API.md` 13.4; decided on #549). The rest of a report a reporter knows is kept.

Changes in 0.8: a new transition drops the tail steps of an earlier one that have not gone out
yet, and its plan covers their power steps (3). Section 8 points to the reply protocol of
`docs/API.md` 6.9 (#466) and lists where it differs from the first version.

Changes in 0.7: the design is agreed in discussion #452. The background tails of today's
orchestrator stay, as a second track (3). A switch requested during a transition takes over at
the next step and is built from the devices that are on (3). Devices get a list of their inputs,
a name and the command that selects it, and an input in a state report must be one of those
names (5, 5.1, 6). The input in the step example matches the report example.

Changes in 0.6: the format of the command event of section 9 is fixed in `docs/API.md` section 14
(`device_command`): one event per command when its result is known, never a second one; the
origins are those of `ha_command` (12.4), with `legacy` (the Logitech protocol) added to both; a
press and its release give events, the holds in between do not.

Changes in 0.5: the formats of 5.1 and 5.2 are fixed in `docs/API.md` section 13 (MQTT topics
`<base>/device_state/report` and `<base>/device_state`; a device's `stateSource` names its only
reporter; `session` is a number that grows at each start of the reporter, and a lower one is
refused).

Changes in 0.4: state reports always name a Hub device (5.1): a Home Assistant entity exported
to the Hub becomes a Hub device of its own (discussion #351), so the catalog key case is gone;
the `level` field stays.

Changes in 0.3: brought up to date with main 4.x (plugins, HTTP and TCP devices, the activity
request queue of #105, the Bluetooth power-off and wake rules of #104, Linux 6.18); Home
Assistant commands as a transport (2, 4, 14); command event sources aligned with task 3.7.

Changes in 0.2: device state reports and their rules (5.1 to 5.3), the `plugin` state source,
command classes (6), command sets that only grow (7), the command event (9), repair of a
running activity (10). Several of these ideas were first seen working in the Melodious project
(section 15).

## 1. Goal

Today an activity start or stop is a queue of steps fired on timers: send, wait the step's delay,
send the next, with no knowledge of whether a command arrived or had its effect. Flaky results are
patched with repeated keys and longer delays. The goal is a transition that:

- runs as a finite state machine, one step at a time;
- gives every step an explicit completion criterion (sent, acknowledged, or verified against the
  device's state);
- treats a missed criterion as a state with a decision (retry, ask, fail), not as silence;
- keeps timed waits only where no feedback channel exists, and says so in the configuration.

## 2. What each channel can report

| Channel | Feedback the Hub can get | Today in Harmony-NG |
|---|---|---|
| Bluetooth HID (hosts such as an Android TV box or a TV) | Link open and close events with a reason code. Delivery over L2CAP is reliable: a report accepted on an open link reaches the host. Whether the host is ready to act on it is not reported. | `hub_daemon` writes commands to a pipe and a datagram socket; `hub_btstack` queues a report the controller refuses and sends it again (#207), but answers nothing to `hub_daemon` and only counts `sent`. |
| Infrared | Nothing from the device. The Hub's receiver sees its own blaster, so emission can be verified, reception cannot. | `ir_i2s_blast_blob()` returns when the burst is out. |
| RF remote | Every frame is acknowledged; config version, firmware version and battery reports. | Synchronous at the protocol level already. |
| Network | A device that is up answers a TCP probe or its own API (a TV's control API, a soundbar's local API, a streamer that is reachable only when awake). | HTTP and TCP devices send commands from a queue on a worker thread (`net_action.c`); the HTTP status reaches the device test, not the orchestrator. |
| Plugin | A plugin that talks to a device over its own protocol knows whether the device answered and often its power state, input and volume. | Commands go to the plugin as one datagram on a UNIX socket (`docs/PLUGINS.md`), sent with `MSG_DONTWAIT`, no reply. Reply and state datagrams are roadmap 1.4 and 1.5 (5.4). |
| Home Assistant | Knows the real state of many devices through their own integrations, and can run any service. | The Hub publishes to HA (integration, MQTT, Logitech mode); nothing flows back. Commands from the Hub to HA are roadmap 4.3 to 4.6 (discussion #351). |

The stock firmware was not synchronous either: its activity engine ran the command list in
order with fixed sleeps, checked a result code per command (a Bluetooth device not reachable was
retried), and the power state in its state digest was assumed from the commands sent, not
measured. This design goes beyond stock.

## 3. The machine

```
Idle ──start──> Starting(step i) ──> WaitAck(i) ──> WaitState(i) ──> Starting(i+1) ... ──> Running
Running ──stop──> Stopping(step i) ──> WaitAck(i) ──> WaitState(i) ──> ... ──> Idle
any Wait* ──timeout──> Repair(i) ──retry──> Starting/Stopping(i)
                                ──ask────> (Help question, answer resumes or fails)
                                ──fail───> Failed(i) ──user──> Idle or Running (last verified)
Starting ──stop requested──> Stopping (devices already powered on are powered off)
Starting ──switch requested──> Starting(new target) (built from the devices that are on)
Running ──repair requested──> Repairing(step i) ──> ... ──> Running
```

- Two tracks, as in today's orchestrator: the main sequence and the background tails. The
  steps after the Switched marker of the leaving activity's stop sequence (`Stop tail`) run on
  their own timeline from that marker, and do not hold up the main steps. The steps after the
  Switched marker of the entering activity's start sequence (`Start tail`) run once that
  activity is current, so the remotes and the UIs show it as soon as it is usable. Both tails
  keep today's anchors and timing and leave out the power steps of devices both activities use,
  until a new transition starts: then the steps not sent yet are dropped (below).
- One step is active at a time in each track: a step waits for its own criterion before the
  next step of its track. Neither track waits for the other. A tail step without a criterion
  behaves as today.
- `Starting` and `Stopping` execute the step and move to `WaitAck` when the transport can
  acknowledge, else to `WaitState` when the step has a verification, else to the next step.
- A stop requested while starting is legal: the machine moves to `Stopping` with the steps
  for the devices the start had already powered on. Today (#105) such a request is queued and
  runs after the start ends; the machine replaces that wait.
- A switch to another activity requested during a transition takes over at the next step
  boundary as well (the latest request wins). Its steps are built from the devices that are on
  at that moment: the device state where a device has a source, else what the Hub itself sent,
  including the power-ons of the interrupted start. Devices that are on and belong to the new
  activity are left alone; devices that are on and do not belong to it are powered off, also
  those the interrupted start powered on that are not in the activity being left; devices of
  the new activity that are off are powered on (with a known state, one already on gets no
  power step, 5.3).
- Tail steps that have not gone out yet are dropped when a new transition starts: a switch
  that takes over during a transition, a switch requested while the activity runs and a tail
  of the last transition still waits, and a power off. The new plan covers their power steps,
  because it is built from the devices that are on: it powers off every device that is on and
  not in the new activity, and leaves on the ones it uses. Example: switching from A to B, the
  stop tail of A will power off the TV in 20 s. After 5 s the user switches to C, which uses
  the TV. The TV is on, so C leaves it alone; if the old tail still ran, it would power the TV
  off under C. "Leave out the power steps of devices both activities use" does not help here,
  because that was worked out for A and B, not for C. So the waiting tail is dropped, and a
  device it would have powered off that C does not use is powered off by C's plan, at C's step
  instead of at its tail time. The tail's other steps (keys, inputs) are dropped with it: the
  new activity's steps select what it needs. Today `orch_take_pending_tail()` sends the waiting
  tail first, before the new sequence; the machine replaces that. A repair of the running
  activity (Help, section 10) is not a new transition: the waiting tail is still right for that
  activity and keeps running on its track (today Help also sends it first).
- The target is written to `/tmp/activity_target` from the first step (`hub_btstack` reads it to
  reconnect the right host); the current activity changes at the Switched point, as today
  (#106), so the remotes follow when the activity is usable. A failed or cancelled start clears
  the target.
- `Repairing` runs the repair steps of section 10 with the same step contract.

## 4. Step contract

Every step declares how it completes:

| `complete` | Meaning | Allowed for |
|---|---|---|
| `sent` | the command left the Hub: IR burst emitted, HID report accepted on an open link, datagram handed to a plugin | any transport |
| `acked` | the transport confirmed it: `hub_btstack` reports the HID report went out on that host's channel; an RF frame was acknowledged; a plugin answered that the device took the command; the Home Assistant integration answered that the service call succeeded; an HTTP device answered 2xx | Bluetooth, RF, plugins that reply, Home Assistant, HTTP |
| `verified` | a device-state condition became true within a timeout | any transport, when the device has a state source |
| `timed` | a fixed wait, declared as such (the old delay) | any transport; the editor marks it as unverified |

`verify` (for `verified`): `{ source: <device state source>, condition: on | off | input=<name> | link_up, timeout_ms }`.

`on_fail`: `retry` (once, only for commands whose class allows it, section 6), `ask` (the Help
flow asks the user, as it does today for power toggles), `abort` (fail the transition and
report the step).

Example, a start sequence for an activity with a TV (IR, probe over the network), a Bluetooth
streamer and an always-on soundbar:

```json
[
  {"type": "Command", "deviceId": "tv", "command": "PowerOn",
   "complete": "verified", "verify": {"source": "device", "condition": "on", "timeout_ms": 15000}, "on_fail": "retry"},
  {"type": "Command", "deviceId": "streamer", "command": "Home",
   "complete": "acked", "on_fail": "retry"},
  {"type": "Command", "deviceId": "tv", "command": "InputHdmi2",
   "complete": "verified", "verify": {"source": "device", "condition": "input=HDMI 2", "timeout_ms": 5000}, "on_fail": "ask"}
]
```

Old configurations load unchanged: a step without `complete` is `sent` followed by a `timed`
wait of its old delay. Nothing changes for them until the user edits a step.

Waiting: the machine runs on its own thread and waits for acknowledgements and state with
timed waits (Linux 6.18 on the Hub has futexes, so condition variables block as they should).
A key pressed on a remote never waits for an acknowledgement: it is sent, and its result
arrives as a command event (section 9).

## 5. Device state model

Each device has a `powerState` (`on`, `off`, `unknown`) and, where it applies, an `input`, with
one source:

| `stateSource` | How the state is known | Notes |
|---|---|---|
| `bt_link` | the device's Bluetooth link to the Hub is up or down | a TV paired as a Bluetooth host drops its link when it powers off and accepts a connection when on: a real "TV on" signal with no network involved |
| `probe` | `{host, port}` TCP connect, or `{url}` expecting a 2xx | a streamer reachable only when awake, a TV's control port, a soundbar's local API |
| `plugin` | the plugin that controls the device reports its state | needs a reply channel in the plugin protocol (5.4) |
| `ha` | Home Assistant reports the state of a chosen entity | the integration side chooses the entity; the Hub treats the report as data (5.1) |
| `assumed` | the last command sent | what stock did; the only option for IR devices with no other channel |

`bt_link` and `probe` are measured by the Hub itself. `plugin` and `ha` are reported to the Hub
by another party (a reporter) and follow the rules of 5.1 and 5.2. `assumed` is the fallback of
every other source: when a measured or reported state is `unknown`, the machine behaves as it
does today.

A device's inputs are a list in its configuration, a name and the command that selects it:

```json
"inputs": [{"name": "HDMI 2", "command": "InputHdmi2"}, {"name": "TV", "command": "InputTv"}]
```

Names are 1 to 63 bytes and unique without case; each `command` names a command of the device.
The stock migration fills the list from the stock configuration (`InputFeature.Inputs[]`, a
name and its actions per input; an input whose earlier commands only close a menu takes the last
one, the command that selects it, and any other input of several commands that is a fixed sequence
is a device macro, `"transport": "macro"`, that the entry names: the Hub sends its steps in its
place, before the next step), and the device editors edit it. An input reached by walking a source
menu from where it opens depends on the current input: it is not a macro (the menu profiles of
roadmap 3.14). For a `HomeAssistant` device
the list is the `options` of its input `select` (`docs/API.md` 12.2). An input in a state
report, in a `verified` step (`input=<name>`) and in the skip rule of 5.3 is one of these names.
A reporter whose own names differ (a Home Assistant source list) maps them to the Hub's names on
its side.

A verified state can lag the device by one or two seconds; this is fine for power and input,
not for keystrokes, which stay `sent` or `acked`.

### 5.1 Device state reports

A reporter (the Home Assistant integration, a plugin) sends the state of the devices it knows.
A Home Assistant entity exported to the Hub is a Hub device of its own (roadmap 4.3 and 4.4), so
every entry names a Hub device:

```json
{"reporter": "ha", "session": 1764769912000, "seq": 17,
 "states": [
   {"device": "3", "available": true, "power": "on", "input": "HDMI 2",
    "volume": 0.35, "muted": false, "playing": "playing", "app": "Netflix"},
   {"device": "12", "available": true, "power": "on", "level": 0.5}
 ]}
```

| Field | Values | Used by |
|---|---|---|
| `device` | Hub device id | all |
| `available` | bool: the reporter can see the device | machine, UIs |
| `power` | `on`, `off`, `unknown` | machine, UIs |
| `input` | one of the device's `inputs` names (3.2; order is menu order, `command` optional when `inputSwitching` is set), or null; another name is dropped (the entry is applied with input null, the answer says so) | machine, UIs |
| `volume`, `muted`, `playing`, `app` | 0..1, bool, `playing`/`paused`/`idle`, string; each may be null | UIs only |
| `level` | 0..1: brightness, position or speed; may be null | UIs only |
| `session`, `seq` | reporter start id, counter per report | ordering |

Ways in, all carrying the same object: WebSocket action `device_state`, `POST /api/device-state`,
MQTT `<base>/device_state/report` (not retained). Way out: a `device_state` event on the bus
(WebSocket, and MQTT retained on `<base>/device_state`), the same data in the snapshot,
`GET /api/device-state`. The exact formats are in `docs/API.md` section 13. The capability
`device_state_reports` tells reporters the Hub accepts reports.

The mapping from an entity's own vocabulary to these fields is the reporter's job (for a media
player, `standby` is `off`, `idle`, `playing` and `paused` are `on`). The Hub does not interpret
entity ids, platforms or service names: it only keeps which catalog entry each Hub device came
from, and the integration reports state by Hub device.

### 5.2 Rules for reported state

1. **Never invent state.** A field the reporter cannot read is `unknown` or null, never `off`.
   An unavailable device has `available: false` and `power: unknown`.
2. **Freshness is judged on the Hub's clock.** A reporter sends a heartbeat report at least
   every 30 s even when nothing changed. A device whose reporter has been silent for 90 s goes
   to `unknown` and is shown as "State unknown" in every UI. The reporter's own timestamps are
   not used, so clock differences cannot hide a newer report.
3. **A reporter that stops says nothing.** No final "off" on shutdown or unload: a reporter
   that crashes could not send one either, so the stale timer is the only rule.
4. **RAM only.** Reports are never written to flash and are not part of a backup. After a Hub
   restart every reported state is `unknown` until the next report.
5. **Bounded.** The reporter coalesces changes (2 s) and sends all its devices in one report.
   The Hub accepts at most one report per second per reporter, a bounded number of devices and
   a bounded body, and answers the rest with a retry hint.
6. **Ordered.** Within a `session`, a report with a `seq` not higher than the last accepted one
   is dropped. A higher `session` is a restart of the reporter and starts a new count; a lower
   one (a late report from an earlier run) is dropped.
7. **One reporter per device.** The device's `stateSource` names the only reporter it takes;
   reports from any other reporter are refused.
8. **Display fields do not drive the machine.** Volume, mute, playing and app are for the UIs.
   Steps use `available`, `power` and `input` only.

### 5.3 What state changes in a sequence

Before a step, with a fresh measured or reported state:

| Step | State says | Action |
|---|---|---|
| discrete power on | `on` | skipped |
| discrete power on | `off` or `unknown` | sent |
| discrete power off | anything | sent: "everything off" must work even when the state lags the device |
| power toggle, to turn on | `on` | skipped |
| power toggle, to turn on | `off` | sent |
| power toggle, to turn off | `off` | skipped |
| power toggle, either way | `unknown` | as today (assumed state, Help asks) |
| input select | already that input, device on | skipped |
| any other command | anything | sent |

Two gains over assumed state: a device already in the wanted state is left alone, and a device
the user switched off with its own remote is switched on again where assumed state would have
skipped it. A power toggle with a known state becomes as safe as a discrete command.

A skipped step still counts as done, shortens the sequence by its wait, and still emits its
command event (section 9) with the reason, so automations that follow a button or a step run
either way.

After a step, the same state is the `verified` criterion of section 4.

When an activity selects a device's input via `inputTargets` (API.md 4.6a), an entry of `inputs`
with a `command` is sent directly, while an entry without one is reached through `inputSwitching`
starting from the reported `input` (5.1) when available and falling back to the Hub's RAM
estimate otherwise.

### 5.4 What the plugin protocol needs

The plugin protocol (`docs/PLUGINS.md`) is one way. For a plugin to serve as `acked` transport
and as `plugin` state source it needs, as optional additions that old plugins can ignore:

- a request id in the command datagram and a reply datagram `{"id", "ok", "reason"}`;
- a state datagram from the plugin to the Hub, with the object of 5.1 (`reporter` = plugin id).

A plugin that sends neither stays `sent` and `assumed`, which is what every plugin is today.

## 6. Command names and classes

The machine decides by class what it may do with a command: send it again, leave it out, repeat
it while a key is held. Classes are looked up by command name, so names must be the ones the
editors, the remote and the integrations already share (the stock Logitech vocabulary that
`devices.json` and the remote button names use). A reporter or plugin that creates commands
uses these names for these meanings and puts its own vocabulary in the command's value.

| Class | Names | Retry on failure | Skipped when state matches | While held |
|---|---|---|---|---|
| discrete power | `PowerOn`, `PowerOff` | yes | `PowerOn` only (5.3) | fires once |
| power toggle | `PowerToggle`, `Power` | only with a known state | with a known state (5.3) | fires once |
| input select | `Input<Name>` (`InputHdmi1`, `InputTv`, ...), and every command named in the device's `inputs` (5) | yes | yes | fires once |
| wake | a key a device uses as power on (`Home`, `Wake`) when listed in its power-on sequence | yes | as discrete power on | fires once |
| toggle | `Mute`, `PlayPause`, `Record` | no | no | fires once |
| step | `VolumeUp`, `VolumeDown`, `ChannelUp`, `ChannelDown`, `DirectionUp`, `DirectionDown`, `DirectionLeft`, `DirectionRight`, `FastForward`, `Rewind` | no | no | repeats |
| action | `Select`, `Back`, `Menu`, `Home`, `Exit`, `Guide`, `Info`, `Play`, `Pause`, `Stop`, `SkipForward`, `SkipBack`, `Number0` to `Number9`, `Red`, `Green`, `Yellow`, `Blue`, anything not listed | no | no | fires once |

- A command can carry an explicit `class` in the device configuration; the name is only the
  default. This covers devices whose `Power` is in fact discrete, or a scene named freely.
  The class ids in the configuration are `power_on`, `power_off` (the two discrete power
  commands), `power_toggle`, `input`, `wake`, `toggle`, `step` and `action`. Home Assistant
  devices use them (docs/API.md 12.2): for those the Hub takes power and input commands by
  class, never by name alone.
- "Fires once" is what stops a held toggle from flipping twice. It applies to every source of a
  press: remote keys, on-screen buttons, the web remotes, the API.
- Names are matched without case, as today.

## 7. Command sets that come from outside

A device whose commands and inputs are supplied by a reporter or a plugin (not typed or learned
by the user) follows three rules:

- **Sets only grow.** A command or input the source reported once stays on the device when the
  source stops reporting it. A player that is off often stops listing its sources; removing
  them would break the buttons and activities bound to them.
- **Removal is explicit and checked.** The user removes a command, or the source removes the
  whole device. Either is refused while an activity, a button map or a sequence still refers to
  it, and the refusal names the references.
- **An unchanged set writes nothing.** A source that sends the same set again (at every start,
  typically) causes no flash write, no config version bump and no remote sync.

Home Assistant devices (docs/API.md 12.3) follow the third rule and the check of the second:
nothing still in use is removed. The difference: a device or command that leaves the export
stays only while something refers to it, and is removed by the save that drops the last
reference (a key map, screen button, activity, device or command save or delete, or an
import), instead of waiting for the user to remove it. A reference dropped another way (a file
edited by hand) is caught when the next catalog is applied.

## 8. Bluetooth acknowledgements

Both rules below are in main since #104: the orchestrator adds a "close the Bluetooth link" step
after a departing device's power-off commands, and `hub_btstack` sends a buffered wake key 1.5 s
after the host's channel opens.

The reply protocol is `docs/API.md` 6.9 (roadmap 3.3, #466): `hub_daemon` adds a request id to
each command, and `hub_btstack` answers `ACK <id> <addr>` once the command's reports went to the
controller on that host's open channel, or `NACK <id> <reason>`; link events (`LINK_UP`,
`LINK_DOWN`, `LINK_GONE`, `HELLO`) are pushed to `hub_daemon` instead of read from the status
file. It differs from the first version of this section in three points, agreed in the review
of #466:

- the reply socket belongs to `hub_daemon` (`/tmp/hub_daemon_bt.sock`), and `hub_btstack`
  answers there, not on the command's own channel;
- the step that closes a host's link after its device's power off stays in the orchestrator;
  it does not move into `hub_btstack`;
- the `NACK` reasons are those of 6.9 (`no_host`, `no_link`, `link_closed`, `queue_full`,
  `refused`, `not_sent`, `timeout`, `too_many`), not "no link, host busy, timeout".

How the replies become the result of a step or of a `device_command` event (`acked`, `skipped`,
`failed`) is in `docs/API.md` 14.3.

The two rules, as the machine keeps them:

- a wake key for a host whose link just opened is sent after the host has settled (about
  1.5 s), once; a key sent in the same instant as the link opens is lost by Android TV hosts;
- after a device's power-off command its host link is closed (what the stock firmware did per
  device), so the next start wakes the host with a fresh connection.

## 9. Events: commands, progress, failures

**Command event.** Every command the Hub sends to a device emits one event on the bus
(WebSocket and MQTT), whatever asked for it. `docs/API.md` section 14 is the reference for the
format; in short:

```json
{"type": "device_command", "device": "3", "deviceName": "TV", "command": "PowerOn",
 "transport": "ir", "action": "tap", "origin": "activity", "activity": "1", "step": 1,
 "result": "skipped", "reason": "already on"}
```

`origin`: `activity` (a step, with the activity and the step), `remote` (a key or screen button
of an RF remote, with the slot and the key), `bt_remote`, `repair` (Help now, the repairs of
section 10 later), `api` (REST and WebSocket, so also the web UIs), `mqtt`, `legacy` (the
Logitech protocol); the same values as `ha_command`. `result`: `sent`, `acked`, `verified`,
`skipped`, `failed`. There is one event per command, sent when its result is known: a step that
waits for its acknowledgement (section 8) or its verification (section 4) gives its event when
that wait ends, never a `sent` first and an `acked` later. A client that wants to know whether a
command went out tests that the result is neither `skipped` nor `failed`, so the results that
phases 1 and 2 add do not break it. A press and its release give one event each; the holds in
between give none. The existing `button` event stays as it is; this one is about the device
command that resulted. It means "the Hub handled this command", not "the device obeyed", unless
the result is `verified`. Home Assistant turns it into an event entity or an event on its own
bus, so any Harmony key or activity step can start an automation, also when the command was
skipped (the skip above is the skip table of 5.3, phase 2).

**Progress.** `activity_progress` carries, per step: `state` (`sent`, `acked`, `verified`,
`skipped`, `waiting`, `failed`), the criterion, the elapsed time and, on failure, the reason.
The remote shows the step state on its start screen; the web UIs and Home Assistant show the
same.

**Failure.** A `Failed` transition leaves the Hub in the last verified state and offers the
user the repair of the step, a retry of the transition, or a stop.

## 10. Repair of a running activity

Today Help re-sends the running activity's commands and asks one question per toggled device.
With the step contract and device state it becomes a set of small, named repairs:

| Repair | What it does |
|---|---|
| one device, power | sends that device's power-on step only ("It's off") |
| one device, input | sends that device's input step for the running activity only ("Wrong input") |
| everything | walks the activity's power and input steps and sends only those whose state does not match; without a state source for a device, sends its step |

- Each repair is a short sequence in the `Repairing` state, with the same criteria as a start.
  Nothing else changes: no other device is touched, the activity stays running.
- The list of repairs for the running activity is available to every client (`GET
  /api/activity/help` or the `preview` of today's dry run), one entry per device and kind, each
  with a hint from the device state: "already on", "on HDMI 1", "state unknown". A repair the
  state says is not needed is offered dimmed, not hidden: the state can be wrong.
- The question Help asks for a power toggle is asked only when the device's state is
  `unknown`. With a known state the machine decides (5.3).
- The remote's Help screen, the web UIs and the integration use the same list.

## 11. Changes by component

| Component | Change | Size |
|---|---|---|
| `orchestrator.c`, `orchestrator_queue.c` | the machine of section 3; the public API (`orch_switch_activity`, `orch_power_off`, `orch_repair_activity`, dry-run previews) kept | large |
| `hub_btstack` IPC | request ids, ACK/NACK replies, pushed link events (`docs/API.md` 6.9, #466); the link-close step stays in the orchestrator (8) | medium |
| `hw_action.c` | per-transport delivery result instead of 0/-1; command classes; the command event | medium |
| device state module (new) | sources `bt_link`, `probe`, reported states with the rules of 5.2, the `device_state` event and routes | medium |
| plugin manager | optional reply and state datagrams (5.4) | small |
| config schema | step fields `complete`, `verify`, `on_fail`; device fields `stateSource`, `inputs`, per-command `class`; loader maps old steps | medium, with migration |
| config store | grow-only command sets for sourced devices, reference check on removal, no-op on an unchanged set (7) | small |
| Help | the repair list and single repairs of section 10 | medium |
| web UIs (legacy and new) | step editor and device editor fields; the preview shows criteria; state strip and repair sheet (`UI_DESIGN.md`) | medium |
| MQTT and the HA integration | the integration reports chosen entities (5.1) and exposes `device_command` | small, medium |
| remote | step state on the start screen; repair list on the Help screen | small |
| docs, OpenAPI, fixtures, tests | mock devices that acknowledge and expose state, so the co-simulation drives the machine end to end | medium |

## 12. Limits

- An IR device without a state source cannot be verified; its waits stay `timed`. A device
  warm-up is physics, but with a source the wait ends as soon as the device is up and fails if
  it never comes, which is the gain over a fixed delay.
- A reported source makes those steps depend on the reporter being up. The rule is fixed, not
  configurable per step: stale or missing state is `unknown`, and `unknown` behaves as today.
  An activity always starts.
- Reported state can be forged by anything allowed to call the API. It is accepted only from an
  authenticated client with the user role or higher, like the commands themselves.
- This touches the core of the firmware and the configuration format. The design is agreed
  (roadmap 3.1, discussion #452), and lands as a series of PRs behind a capability
  flag (`fsm`), with the old behaviour kept until the user opts in per activity.

## 13. Phasing

1. The machine with Bluetooth acknowledgements: orchestrator rewrite, `hub_btstack` reply
   protocol, one step at a time, command classes, old configurations unchanged. Over today's
   orchestrator (which already closes host links at power off, delays the wake key and queues
   a request made during a transition): a stop interrupts a start, and a Bluetooth step that
   did not go out is retried or reported instead of counted as sent.
2. Device state: sources `bt_link` and `probe`; reported state (`ha`, `plugin`) with its
   rules; `verified` steps, `WaitState` and the skip table; the `device_state` and
   `device_command` events.
3. Repair list and single repairs; state strip and repair sheet in the UIs; step state on the
   remote.
4. Editors, documentation, and a migration that turns delays into verified waits where a
   source exists. Grow-only command sets when the first source that creates devices exists.

## 14. Open questions

- Which hosts beyond Android TV lose a key sent at link open, and whether 1.5 s is enough for
  all of them.
- Whether `probe` should also drive wake (Wake-on-LAN for devices that support it), or whether
  that belongs in a plugin.
- How Help's toggle questions integrate with `on_fail: ask` on the remote's screen.
- The exact shape of the plugin reply and state datagrams (roadmap 1.4 and 1.5, in progress):
  they should carry the fields of 4 and 5.1 so plugins and Home Assistant share one model.
- Home Assistant entities as Hub devices (commands sent to HA): answered by roadmap 4.3 to 4.6
  and discussion #351: an `ha` transport whose commands travel as events on the integration's
  connection, with the integration's reply as the step's `acked`; entity state comes in through
  5.1, with the integration as reporter; the sets follow section 7.

## 15. Prior art

Melodious (`schlambos/harmony-hub-control`, with the `ha-melodious` integration) keeps the
stock Logitech engine and adds Home Assistant devices to it. It showed in practice: a RAM-only
state channel from Home Assistant with a staleness rule and "unknown, never off"; leaving out a
power-on or input command when the state already matches (decided on the Home Assistant side,
for devices Home Assistant controls); an event per command for automations; command sets that
only grow; and a per-device "Fix it". Sections 5.1 to 5.3, 7, 9 and 10 take those ideas and
apply them inside the Hub's own engine, to any device with a state source. No code or text is
taken from it.
