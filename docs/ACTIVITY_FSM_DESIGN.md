# Activity transitions as a state machine

Design document, version 0.18 (2026-12-25). Status: agreed (roadmap task 3.1, discussion #452),
partly implemented (status below). Device names used as examples (a TV, a streamer, a soundbar)
stand for any device of that transport.

Status on main (2026-12-24): Bluetooth acknowledgements (8, roadmap 3.3, #466), plugin replies
and state (5.4, 1.4 and 1.5, #489), the device state module and reported state (5 to 5.2, 3.4
and 3.5, #420, #424, #436), Help that follows the device state and single fixes (10, 3.8,
#901, #902), the power of one device (3.13, #556), device inputs (5, 3.14, #735) and the
command event for every command the Hub sends, with its source (9, `docs/API.md` 14, 3.7,
#996), the machine with its step contract (3, 4, 3.2, below), the skip table in activity
sequences and verified steps (5.3, 3.6, below), step state and single fixes on the remote (9, 10,
3.9, #993), and conditions and branches (4.1, 3.15, below) with their editor in the app (3.10). Open: the rest
of the editors (3.10, 3.11) and the co-simulation (3.12).

Implemented in 3.2 part 1, with no change in behaviour: the states of section 3 in today's
orchestrator (`orchestrator.c`), still driven by the main loop: the activity's state (Idle,
Starting, Stopping, Running), the main track's step states (Due, then Timed for the step's hold
and delay) and the tail steps' (waiting for their Switched marker, timed, due, sent). Part 2 adds
WaitAck, Repair and Failed, a stop that interrupts a start, the takeover at a step boundary, the
dropped tails, and the machine's own thread; 3.6 adds WaitState. The thread waits for part 2
because a step is sent with the queue lock held: on its own thread, an MQTT step would wait for
the MQTT client lock, which `mqtt_tick()` holds while a callback asks for a switch and waits for
the queue lock. Steps must be sent with the queue lock released, which is part 2's takeover at a
step boundary.

Implemented in 3.2 part 2: the machine's own thread, the transition rules of section 3, the step
contract of section 4 without `verified` (3.6), and the `result` of each step in the frames of
section 9. The format is in `docs/API.md` 4.3a, 4.6 and 10.9.

Implemented in 3.6: `WaitState` and `verified` steps (3, 4), the skip table of 5.3 for every step
of an activity, and the rules of 5.3 on old states, in one place (`state_rule.h`) that the machine
reads every state through. The format is in `docs/API.md` 4.6 and 4.6b.

Implemented in 3.15: `If` steps on the Hub (4.1). Their editor is part of 3.10, in the app's activity
editor (`UI_DESIGN.md` 7.4): one state, or several of which all or one must be true, each possibly
negated, and the steps of both branches. A condition with groups in groups, and `assumed`, are shown and
kept but not made there, nor is an `If` in a branch. The
format is in `docs/API.md` 4.6c, the dry run in 4.3, the frames in 10.9. The plan holds the `If`
and the steps of both branches in their order, each with its depth and its branch. A decision moves
the branch that runs up one level, to where the `If` was, and marks the other as not taken. So
sending, takeover, cancel and repair handle a branch's steps like any others.

Roadmap tasks covered: 3.2 (sections 3, 4), 3.3 (8), 3.4 to 3.6 (5), 3.7 (9), 3.8 and 3.9 (10),
3.10 and 3.11 (11, 13), 3.12 (11), 3.15 (4.1); 4.1 and 4.2 use 5.1 and 9; Home Assistant
commands (4.3 to 4.6, discussion #351) use the step contract of section 4 and the rules of 7.

Changes in 0.18 (5): a second device-power job the same way sends a toggle again, which turns the device the
other way; the estimate now says so.

Changes in 0.17, decided in the review of #991 (5): a device-power job that ended by itself counts for the
next transition, as a cancelled one does: its toggle is not sent twice. A discrete command is sent
again, because hours can have passed.

Changes in 0.16, from building 3.15 (4.1 unless said otherwise):

- *When a start is refused.* An activity with a step the Hub cannot run is not started, whichever of its
  two sequences has the step, nor is its dry run given. Power Off and leaving such an activity are
  never refused: the steps that cannot run are left out and logged.
- *Checks.* `assumed` is refused with `available` and `link_up`, which have no estimate, and an
  unknown key on an `If` is refused. The step limits of a sequence are a refusal only when it has an `If`.
  An import checks the form only, not what the Hub's devices decide. A branch command that became a
  power command after the save is left out and logged.
- *References.* A device that only a condition names cannot be deleted, but is not a device of the
  activity: nothing is sent to it. A command in a branch can be renamed or deleted like one of a
  top-level step. An input name in a condition keeps its entry in `inputs`.
- *The snapshot* is also kept after a failed or cancelled transition, for a request in the 5 minutes after its
  end; a later one takes a new one. A Power Off asked for while only a tail runs takes a new one.
- *`input`* is false also when another input is known while the power is not.
- *Time.* The plan's times count no branch, so a power off that is held back for a warm-up is never
  early. An `If` that waits for a step of its device on the other track starts its own `wait_ms`
  when that step has ended. On a start's tail with an `If`, a power off that is held back is a part of its
  own: it goes out at its time while the `If` waits, and the other steps of that tail do not wait for its
  `acked` or `verified` steps, move with them or end with their `on_fail: abort`. A tail without an `If` is
  one queue, as before.
- *A plan that does not fit* (128 main steps, 128 on the tails) ends with a failed step and a log line. It is
  not refused: an activity can always be left.
- *The input estimate* follows every named input command that goes out, also in activities without
  an `If` (5). The input walk of `inputTargets` is planned from the input that the last top-level step before it
  selects, and worked out again when its step is reached only if the device is not there: that step failed, or
  the step that selects the input is in a branch. One that cannot be worked out then is not sent.
- *The result and the branch* are kept with the running activity; the state that was read is only in the
  frame. A stop sequence that goes on under a new transition keeps the decisions made in it.
- *Help* keeps the branches of the start without waiting (10). Where it has to decide again it never uses a
  snapshot, not even one that a cancelled transition has just left. A restart of the running activity (#534)
  does the same: it runs the same start again, so "the TV was on already" does not hold because of that start.

Changes in 0.15, decided in the review of #992 (all in 5.3): a discrete power on, a wake key in the
device's own power-on sequence and a direct input command are always sent, because the state can be
late and they do no harm on a device that is that way already. Only the warm-up goes, when the state
says `on`; when that turns out to be late, the input command goes out again. A command that leads
where the state already is does not make the state old. An `off` soon after such a power on means a
late state also when an old `on` was repeated first, and a power off counts with the warm-up that was
left out. Help and the power of one device send a discrete power on always, too. Also corrected:
which devices a transition powers off (3).

Changes in 0.14, from building 3.6 (all in 5.3): the waits after a skipped step go only as
long as nothing of the sequence was sent, and a device that the Hub has just switched on keeps the
rest of all its waits; a contradicting state is set aside for 45 s, not 30, and only a report of a
state source counts as agreeing, never the Hub's own estimate; a wake key in the device's own
power-on sequence is skipped, as section 6 says; where a toggle leads, a macro as one command, and
a command that never left the Hub; when a `verified` step fails at its timeout, and that a toggle
is never sent again on a state that is set aside.

Changes in 0.13, from the Hub test of #991: a device can ignore a power off while it starts (an
Xbox ignored an infrared one 0.6 s after its power on), so a power off during a warm-up that
nothing confirms is sent again, or only sent, when the warm-up is over (3).

Changes in 0.12, decided in the review of #991: a missing answer is not a failure, the step counts
as `sent` and the sequence goes on; only a refusal goes to Repair (3). RF is not a transport that
confirms an activity step: none goes out over it (4). A device-power job that is cancelled after its
power command counts for the next transition (5).

Changes in 0.11: a state that arrives after the Hub's command and contradicts it can still be the
device's old value: the machine sets it aside for 30 s (45 s since 0.14), or until the state has
once agreed with the command. One rule for every state source, in place of the exception for
`bt_link` (5.3).

Changes in 0.10: activity sequences get conditions and branches: an `If` step reads the state
of devices and runs its `then` or its `else` steps (4.1). A condition has three results (true,
false, unknown) and every `If` says which branch an unknown result takes (`on_unknown`); a
start snapshot answers "was it on before this activity?"; branches hold no power commands.
Brought in line with main and made precise where 3.2 and 3.6 need it: a state older than the
Hub's last power or input command to a device is unknown (5.3); a stop, a switch or a cancel
ends a wait at once (3); the machine runs every transition, no opt-in per activity (12, 13);
the per-step field of `activity_progress` is `result` (9); `verify` has no `source` (4); the
`Delay` after a skipped step goes with it (5.3); the Hub's estimate is defined (5); section 10
follows Help on main; who may report state (12). After the review on #1000: a power command
outdates power and input, an input command only input, and a `bt_link` device's link is
always live (5.3); only a cancel cuts a device-power job or an input menu walk (3); Help sends
a waiting tail first, as today (3); `assumed` with `wait_ms`, and Power Off's snapshot (4.1).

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
| Bluetooth HID (hosts such as an Android TV box or a TV) | Link open and close events with a reason code. Delivery over L2CAP is reliable: a report accepted on an open link reaches the host. Whether the host is ready to act on it is not reported. | `hub_daemon` writes commands to a pipe and a datagram socket; `hub_btstack` queues a report the controller refuses and sends it again (#207), and answers each command with `ACK` or `NACK` and pushes link events (`docs/API.md` 6.9, #466). |
| Infrared | Nothing from the device. The Hub's receiver sees its own blaster, so emission can be verified, reception cannot. | `ir_i2s_blast_blob()` returns when the burst is out. |
| RF remote | Every frame is acknowledged; config version, firmware version and battery reports. | Synchronous at the protocol level already. |
| Network | A device that is up answers a TCP probe or its own API (a TV's control API, a soundbar's local API, a streamer that is reachable only when awake). | HTTP and TCP devices send commands from a queue on a worker thread (`net_action.c`); the HTTP status reaches the device test, not the orchestrator. |
| Plugin | A plugin that talks to a device over its own protocol knows whether the device answered and often its power state, input and volume. | Commands go to the plugin as one datagram on a UNIX socket (`docs/PLUGINS.md`); a plugin may answer with a reply datagram and report its devices' state with state datagrams (5.4, #489). |
| Home Assistant | Knows the real state of many devices through their own integrations, and can run any service. | The Hub publishes to HA (integration, MQTT, Logitech mode); the integration reports the state of chosen entities (5.1, `docs/API.md` 13) and runs the Hub's Home Assistant commands (`ha_command`, `docs/API.md` 12). |

The stock firmware was not synchronous either: its activity engine ran the command list in
order with fixed sleeps, checked a result code per command (a Bluetooth device not reachable was
retried), and the power state in its state digest was assumed from the commands sent, not
measured. This design goes beyond stock.

## 3. The machine

```
Idle ──start──> Starting(step i) ──> WaitAck(i) ──> WaitState(i) ──> Starting(i+1) ... ──> Running
Running ──stop──> Stopping(step i) ──> WaitAck(i) ──> WaitState(i) ──> ... ──> Idle
WaitAck(i) ──no answer in time──> as a step that is only sent (many devices that work never answer)
WaitAck(i) ──refused──> Repair(i), WaitState(i) ──not reached in time──> Repair(i)
Repair(i) ──retry──> Starting/Stopping(i)
          ──ask────> (a question to the user, the answer resumes or fails)
          ──fail───> Failed(i) ──user──> Idle or Running (last verified)
Starting or any Wait* ──stop requested──> Stopping (devices already powered on are powered off)
Starting or any Wait* ──switch requested──> Starting(new target) (built from the devices that are on)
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
  behaves as today. An `If` step (4.1) is a step of the track it is on: its branch runs on
  that track, and the `Switched` marker that splits the tracks is never inside a branch.
- `Starting` and `Stopping` execute the step and move to `WaitAck` when the transport can
  acknowledge, else to `WaitState` when the step has a verification, else to the next step.
- A stop requested while starting is legal: the machine moves to `Stopping` with the steps
  for the devices the start had already powered on. Today (#105) such a request is queued and
  runs after the start ends; the machine replaces that wait.
- A step boundary is the moment a step's command is out. A stop, a switch or a cancel does not
  wait for a step's acknowledgement or verification, nor for a `timed` wait or an `If`'s wait
  (4.1): it ends the wait at once, the step is recorded as not verified, and what the Hub sent
  decides its device's state (5.3). A `timed` wait can be 120 s; Power Off must not wait for
  it.
- Two things are not cut by a switch or a stop, because a part of them leaves a device in
  between: an input menu walk (the commands that reach an input of `inputTargets` through
  `inputSwitching`, 5.3) is one step, and its boundary is after its last command; and a
  device-power job (`docs/API.md` 4.4b) that a switch or a power off takes over sends all its
  commands, and only its wait is ended. A cancel (`docs/API.md` 4.5) stops both at once, as
  today: the commands not sent yet are dropped, and the input of a device whose walk was cut is
  unknown, as after a Hub restart (`docs/API.md` 4.6a).
- A switch to another activity requested during a transition takes over at the next step
  boundary as well (the latest request wins). Its steps are built from the devices that are on
  at that moment: the device state where a device has a source, else what the Hub itself sent,
  including the power-ons of the interrupted start; a state from before the Hub's last power
  command to a device does not count (5.3). Devices that are on and belong to the new
  activity are left alone; devices that are on and do not belong to it are powered off, also
  those the interrupted start powered on that are not in the activity being left; devices of
  the new activity that are off are powered on (with a known state, one already on gets no
  power step, 5.3).
- A power off during the device's own warm-up: a device can ignore every command while it
  starts, and over a transport that confirms nothing the Hub cannot see it. A discrete power off
  goes out at once and again when the warm-up is over; any other one (a toggle, or a power-off
  sequence without a discrete power off) goes out only then, because a toggle sent twice, or
  ignored once, leaves the device on. They are tail steps after the `Switched` marker (so not
  before the switch is done): the switch does not wait for them, and
  a new transition drops them and plans them anew (next rule). With a state source, `verified`
  (4) replaces the guess: the machine sees whether the device went off.
- Tail steps that have not gone out yet are dropped when a new transition starts: a switch
  that takes over during a transition, a switch requested while the activity runs and a tail
  of the last transition still waits, and a power off. The new plan covers their power steps,
  because it is built from the devices that are on: of the activity that is left, of a start that
  was interrupted and of what an earlier interrupted switch left on, it powers off the devices
  that are on and not in the new activity, and leaves on the ones it uses. A device that was
  switched on in another way (a key, its own remote) is not touched. Example: switching from A to B, the
  stop tail of A will power off the TV in 20 s. After 5 s the user switches to C, which uses
  the TV. The TV is on, so C leaves it alone; if the old tail still ran, it would power the TV
  off under C. "Leave out the power steps of devices both activities use" does not help here,
  because that was worked out for A and B, not for C. So the waiting tail is dropped, and a
  device it would have powered off that C does not use is powered off by C's plan, at C's step
  instead of at its tail time. The tail's other steps (keys, inputs) are dropped with it: the
  new activity's steps select what it needs. Today `orch_take_pending_tail()` sends the waiting
  tail first, before the new sequence; the machine replaces that. A repair of the running
  activity (Help, section 10) is not a new transition: the waiting tail is still right for that
  activity, and it goes out first, as today, so the repair works from the state after it.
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
| `acked` | the transport confirmed it: `hub_btstack` reports the HID report went out on that host's channel; a plugin answered that the device took the command; the Home Assistant integration answered that the service call succeeded; an HTTP device answered 2xx | Bluetooth, plugins that reply, Home Assistant, HTTP |
| `verified` | a device-state condition became true within a timeout | any transport, when the device has a state source |
| `timed` | a fixed wait, declared as such (the old delay) | any transport; the editor marks it as unverified |

`verify` (for `verified`): `{ condition: on | off | input=<name> | link_up, timeout_ms }`, read
from the device's one state source (5). Configurations written with `"source": "device"` load;
the field is ignored.

`on_fail`: `retry` (once, only for commands whose class allows it, section 6), `ask` (the Help
flow asks the user, as it does today for power toggles), `abort` (fail the transition and
report the step).

Example, a start sequence for an activity with a TV (IR, probe over the network), a Bluetooth
streamer and an always-on soundbar:

```json
[
  {"type": "Command", "deviceId": "tv", "command": "PowerOn",
   "complete": "verified", "verify": {"condition": "on", "timeout_ms": 15000}, "on_fail": "retry"},
  {"type": "Command", "deviceId": "streamer", "command": "Home",
   "complete": "acked", "on_fail": "retry"},
  {"type": "Command", "deviceId": "tv", "command": "InputHdmi2",
   "complete": "verified", "verify": {"condition": "input=HDMI 2", "timeout_ms": 5000}, "on_fail": "ask"}
]
```

Old configurations load unchanged: a step without `complete` is `sent` followed by a `timed`
wait of its old delay. Nothing changes for them until the user edits a step.

Waiting: the machine runs on its own thread and waits for acknowledgements and state with
timed waits (Linux 6.18 on the Hub has futexes, so condition variables block as they should).
A key pressed on a remote never waits for an acknowledgement: it is sent, and its result
arrives as a command event (section 9).

### 4.1 Conditions and branches

An `If` step reads the state of one or more devices when the machine reaches it and runs one of
two lists of steps. This is for what the skip table of 5.3 cannot know: the table already leaves
out a power on for a device that is on and an input select for a device on that input, so no
condition is needed for those. A condition is for a choice the user makes, such as "leave the
TV alone when it was already on before this activity started" (the user is watching something
on it), or "set the soundbar's volume only when it was off" (`Volume20` here is a device macro
of volume keys the user made).

The activity's power steps run before its start sequence, so "was it on?" reads the state from
the start of the transition (`"at": "start"`), not from the moment the step is reached:

```json
[
  {"type": "If",
   "when": {"deviceId": "tv", "is": "on", "at": "start"},
   "on_unknown": "else",
   "then": [],
   "else": [
     {"type": "Command", "deviceId": "tv", "command": "InputHdmi2"},
     {"type": "Command", "deviceId": "tv", "command": "PictureModeMovie"}
   ]},
  {"type": "If",
   "when": {"deviceId": "soundbar", "is": "off", "at": "start"},
   "on_unknown": "else",
   "then": [{"type": "Command", "deviceId": "soundbar", "command": "Volume20"}],
   "else": []}
]
```

**Conditions.** `when` holds exactly one of: a leaf, `{"all": [...]}`, `{"any": [...]}` or `{"not":
...}`. A leaf is `{"deviceId": <Hub device id>, "is": <state>}`, where `is` is `on`, `off`,
`available`, `link_up` (a device with a Bluetooth host only) or `input` with `"value": <name>` (one
of the device's `inputs` names, 5). `input` is true when the device is on and on that input, false
when it is off or on another input (also when its power is unknown). `available` is false when the
reporter cannot see the device or has gone silent (5.2), as the state API shows it. Conditions read
`available`, `power` and `input` only, as every step does (5.2 rule 8): volume, playing, app and
level stay for the UIs. A leaf reads the state when the `If` is decided, or with `"at": "start"` the
state of the start snapshot (below).

**Three results.** A leaf is true or false when the device's state is known, and unknown
otherwise. A state is known when it is measured or reported, fresh (5.2), and neither older
than the Hub's last command to that device nor set aside after it (5.3). No state source, a
stale state, `unknown`, an input that is null, or a state that is outdated or set aside: unknown.
`not` of unknown is unknown; `all` is false when one part is false, else unknown when one part
is unknown, else true; `any` is true when one part is true, else unknown when one part is
unknown, else false (strong Kleene logic).

**Unknown is chosen, not guessed.** Every `If` has `on_unknown`: `then` or `else`, the branch
that runs when the condition is unknown. There is no default in the format, because no branch
is safe for every condition: in both examples above `else` is the safe choice, and for "if the
TV is on HDMI 1, open the guide of the receiver" it would be `then`. The editor asks for it when
the step is made and shows it on the step. An editor that negates a condition and swaps the
branches swaps `on_unknown` too. The editor warns where a condition is almost never known: a
device without a state source (without `"assumed": true`), and a `bt_link` device, which is
`unknown`, never `off`, once the Hub has closed its link (`docs/API.md` 13.2).

**Assumed state.** A device whose only source is `assumed` (an IR device without a probe) gives
unknown. A leaf with `"assumed": true` reads the Hub's estimate (5, `assumed`) when the
device's state is unknown, and the estimate gives unknown when it has none. With `wait_ms` as
well, the leaf first waits for a known state (Settling, below) and reads the estimate only when
the wait ends without one. The editor marks such a leaf as unverified, as it marks a `timed`
wait.

**The start snapshot.** Taken when the machine leaves `Idle` or `Running` for a transition,
before its first step: `available`, `power` and `input` of every device, each known or unknown
by the rules above, and the Hub's estimate of each. A switch or a stop that takes over the
transition, and a retry after `Failed`, keep the snapshot and take no new one: "was the soundbar
off?" keeps the answer the user means when they switch twice in a row. A Power Off asked for
while an activity runs leaves `Running` and takes a snapshot of its own; a stop that takes over a
start keeps the start's. The snapshot lives until
the machine is back in `Idle` or `Running` and the tails of that transition have ended or were
dropped. After a transition that failed or was cancelled it lives on for the next one, when that begins within
5 minutes: a request hours later is no retry, and takes a new one. A transition that is taken over keeps its
snapshot however long it has run. RAM only.

**Settling.** A leaf that reads the state of now may carry `wait_ms` (0 to 30000, default 0;
refused together with `"at": "start"`). The `If` waits in `WaitState` at most the longest
`wait_ms` of its leaves for a known state, and decides as soon as the result is known: `all`
with one false part, or `any` with one true part, needs no more waiting. When a step of the
same device is still waiting on the other track, the `If` first waits for that step to end, and
only then does its `wait_ms` start. A
TV that has just been switched to HDMI 2 reports its input a moment later; without the wait the
condition would read unknown. The end of the wait is not a failure: the `If` decides with what
it has, and an unknown result takes `on_unknown`.

**When it is decided.** Once, when the machine reaches the `If` on its track. The result and the
branch taken are kept with the transition, and with the running activity afterwards (repair, 10);
the state that was read is in the frame of the decision (9). Steps after an `If` on a tail run at
their offsets moved by the branch that ran and by its wait.

**What a branch holds.** The steps of an activity sequence, with the step contract of 4 and the
skip table of 5.3, and `If` steps again: three levels of `If` at most, and a condition of three
levels and eight leaves at most. Not allowed in a branch:

- a power command: one of the classes `power_on`, `power_off`, `power_toggle` and `wake` of
  section 6, or a command the Hub counts as power for that device. The engine's power steps and
  the skip table own the power of the activity's devices; a power command in a branch would
  leave the Hub's picture of which devices are on wrong for one of the two results. This also
  keeps a discrete power off out of reach of a condition ("everything off" must work, 5.3);
- the `Switched` marker (3);
- `complete`, `verify` or `on_fail` on the `If` itself (its steps have their own).

An `If` with both branches empty is refused, and so are an empty `all` or `any`. The steps of
every branch and the `If` itself count against the sequence's limit of 64 steps, as if they all
ran, and against the plan's 127 (it keeps one place free) with macros counted step by step; a save
of a sequence with an `If` over either limit is refused (the loader cuts the extra steps of one
without, as before). `If` steps go only in activity
start and stop sequences, Power Off's steps included, on either track: not in a device's
`powerOnSequence` or `powerOffSequence`, not in `POST /api/activity-test-sequence` (no
transition, so no start snapshot), and not in the text form of a sequence. Device macros and
key presses get no conditions: a macro is a fixed sequence, and a key never waits (4).

**References.** A step inside a branch, and a device or input named in a condition, is a
reference wherever a top-level step is one: the device list a save builds (`deviceIds`,
`docs/API.md` 4.6), so a device a branch sends commands to is powered on with the activity and
off at Power Off whichever branch runs (a device that only a condition names is not in that
list); the refusal of a device delete while something uses it, and of an `inputs` edit that
drops or renames a name a condition uses (the commands of any step can be renamed and deleted,
those of a branch too); the Home
Assistant prune of section 7; the Bluetooth link kept open for the start steps that need it;
the expected input of the Help list (10); and the device list of the Logitech protocol.

**What the Hub believes afterwards.** Power is the activity's device list, as today: a branch
has no power command, so the branch taken does not change which devices are on. The input
estimate follows the input commands that went out: an input command in the branch taken moves
it, and the steps of the branch not taken change nothing. An estimate moved when the plan is
built would be wrong as soon as a branch is not taken, and the next switch would act on it. For
the same reason the input walk of `inputTargets` (5.3) is looked at again when its step is reached,
and worked out anew when the device is not on the input the plan counted on.

**Steps, progress and the plan.** Steps are numbered over the whole sequence with both branches,
depth first (the `If`, its `then` steps, its `else` steps), so a number means the same step in
the dry run, in `activity_progress` and in `device_command` (9), and `total` counts them all.
The dry run (`docs/API.md` 4.3) lists the branch steps flat, each with the number of its `If`
(`parent`) and `branch` (`then` or `else`); it reads the state of now, an `at: start` leaf
included, marks the branch it would take now, and says that the choice is made when the step is
reached. Its durations count the marked branch. The formats are in `docs/API.md` 4.3, 4.6c and
10.9.

**Remotes.** The step list the remotes get with the configuration (`RF_MSG_STEP_LIST_CHUNK`,
`docs/HARMONY_RF_PROTOCOL.md`) holds one entry for an `If` (its name is the condition's first device,
cut to the frame's 11 bytes), and none for the steps of its branches. A remote with the step
state of roadmap 3.9 learns the branch taken and its steps from those frames; a remote without
them shows the `If` entry and the steps around it on its own timers, as today.

**Old Hubs and unknown fields.** A configuration with an `If` step needs a Hub that reports the
capability `step_conditions`; the editors offer the step only then. Hubs before that release
drop an `If` step with both its branches on save, import and load (the step sanitizer keeps
only command, `Delay` and `Switched` steps): a backup restored on an older Hub, a downgrade or
an editor that does not check the capability loses them, and only the capability check
protects them. From the release that brings `If`:

- a save or an import with a step type, a condition key or an `is` value the Hub does not know
  answers 400 and names the step (`startSequence[3]: unknown step type "Loop"`);
- at load the file is never refused for it: the sanitizer keeps what it does not know, the
  activity is kept as stored and listed, its start is refused with that error, and the other
  activities work. Leaving it and Power Off always work, without the steps the Hub cannot run.

So conditions on more than device state (14) can come later behind a capability of their own.

**Tests.** The co-simulation of roadmap 3.12 needs: a state that stays old after a command (a
probe that lags), a reporter that goes silent during a wait, a switch that takes over inside a
branch and during a wait, an `If` on a tail, an `If` in a stop sequence during a power off, and a
Hub that restarts between a start and a repair.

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

The Hub's estimate, what `assumed` means, has two parts, both in RAM:

- **Power:** the devices of the running activity's device list are on, the others off; a
  transition that was interrupted adds the devices its start powered on, and a device-power job
  (`docs/API.md` 4.4b) the device it powered. This is what a switch is built from (3), so a
  condition and a switch do not disagree (but for the discrete command that is sent again, below),
  and it survives a Hub restart with the stored activity. A toggle and a Help answer do not change
  it. A device-power job counts until the next transition, also when it has ended or a cancel has
  cut it after its power command (also between its toggle and its input), as a cancelled transition
  does, unless a device state says otherwise. After a job that ended by itself only a toggle is left
  out: a discrete command is sent again, since the device may have been switched by hand meanwhile.
  A toggle that a job sends to a device which already counts, from an earlier job, as this one asks turns it
  the other way, and so it counts (`on` twice: off; `off` after that: on), unless its state or the user
  (Help) said that it was not that way.
- **Input:** the input position of `docs/API.md` 4.6a, moved by a generated input group and `POST
  /api/input-position`, and by every command step that a device's `inputs` name (3.15). It is
  unknown until one of them has run since the Hub started, and again when such a command fails
  after it went out, also late: it may have arrived all the same. An input selected since stands.
  A menu walk that was planned from the lost input and has not begun is worked out again.

A device's inputs are a list in its configuration: a name and, when one command selects it
directly, that command (an entry without one is reached through `inputSwitching`, 5.3):

```json
"inputs": [{"name": "HDMI 2", "command": "InputHdmi2"}, {"name": "TV", "command": "InputTv"}]
```

Names are 1 to 63 bytes and unique without case; a `command` names a command of the device.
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
| `input` | one of the device's `inputs` names (`docs/API.md` 3.2; order is menu order, `command` optional when `inputSwitching` is set), or null; another name is dropped (the entry is applied with input null, the answer says so) | machine, UIs |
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

Before a step, with a fresh measured or reported state that is newer than the Hub's last power
or input command to the device (below):

| Step | State says | Action |
|---|---|---|
| discrete power on, also a wake key (6) in the device's own power-on sequence | `on` | sent, without the device's warm-up |
| discrete power on, the same | `off` or `unknown` | sent, with the warm-up |
| discrete power off | anything | sent: "everything off" must work even when the state lags the device |
| power toggle, to turn on | `on` | skipped |
| power toggle, to turn on | `off` | sent |
| power toggle, to turn off | `off` | skipped |
| power toggle, either way | `unknown` | as today (assumed state, Help asks) |
| input select, a direct command | anything | sent |
| input select, through the device's menu (API.md 4.6a) | already that input, device on | skipped |
| any other command, also a wake key in an activity's own sequence | anything | sent |

**Commands that are always sent.** A state can be late: a TV was switched off with its own remote and
its source still says `on`. A discrete power on and a direct input command are harmless on a device
that is that way already, so they always go out. A toggle and a menu walk are not, so the state
decides. (`ORCH_SKIP_DISCRETE` in `orchestrator_queue.c` leaves the discrete ones out too. It is off,
and there for tests.) Help (10) and the power of one device (`docs/API.md` 4.4b) also always send a
discrete power on: people ask for them when the state may be wrong.

**The warm-up** is the one thing that the state saves here. It is left out only when the device's
source has reported `on` and that report counts (below). A device without a state source always has
its warm-up, also one with only a power toggle.

**The state was late.** When the source says `off` after such a power on and then `on` again within the
warm-up that was left out, the device was off, and an input command sent meanwhile was lost. The
machine waits out the rest of the warm-up and sends the input command again:

- once, when the transition has nothing more to send, as a device-power job does (3): the activity's
  state does not change, and a request waits only for the commands;
- the last input command that the device got before the end of its warm-up: one command, all keys of a
  macro, or a menu walk. A walk starts from the input that the source shows by then. No walk is
  made when the plan had none, because the device was on that input by its state or the estimate;
- not when somebody has switched the device or its input meanwhile, nor after a cancel, a power off
  or a switch to an activity without the device. A switch to one that uses the device sends that one's
  input;
- not when `on` comes only after the warm-up, or never: then the start is as one whose warm-up is set
  too short. Other commands of the start (a channel, a `Play`) are not sent again.

For 45 s after such a power on, an `off` from the source says that the state was late, also when the
source has repeated its old `on` first. And a power off that comes while the device can still be
starting counts with the warm-up that was left out: a discrete one that nothing confirms goes out again at
the end of it, as after a warm-up that was waited (3), and a toggle waits for it.

**State older than the Hub's command.** The Hub keeps, per device and in RAM, two times across
transitions: of the last power command and of the last input command it sent to it. A power
command outdates the device's power and input; an input command outdates its input only. A
state received or measured before the command that outdates it (a report accepted before it, a
probe round that started before it) is not used by the machine: it counts as unknown, and what
the Hub sent decides, until a newer state arrives. The link of a `bt_link` device is live and
gives no new event while it stays up: it is never older than a command, and `link_up` always
reads it. A command that leads where a state that counts already is (a power on to a device that is
on) changes nothing, so the state goes on to count, and the time at which the Hub last switched the
device on stays that of the power on before it.

**An old value after the command.** A state that arrives after the command can still be the old
one. A Home Assistant media player that is polled every 10 to 30 s keeps its old value until the
next poll, and the heartbeat (5.2) or a change of another field sends that value again. A probe
runs every 10 s and needs two failures for `off`, and a Bluetooth link reads `on` for about 20 s
after `Sleep` (`docs/API.md` 13.2, 13.3). A Power Off followed by a start a few seconds later
would skip the power on and leave the device off. So, for every source, after the Hub's last
power or input command to a device:

- A state that agrees with the command counts at once.
- A state that contradicts it is set aside for 45 s from the command, or until the state has once
  agreed. Set aside means the same as outdated: it counts as unknown, and what the Hub sent
  decides. After that every state counts again.
- Only a report of the device's state source agrees: what the source says after the command. The
  Hub's own estimate never does, for example that a toggle which it sent to switch a device on has
  switched it on. A device without a state source (`assumed`), such as a TV with only a power
  toggle, therefore has no state here at all: nothing is set aside and nothing agrees, no time makes
  its state known, the table above skips none of its steps, a `verified` step says "no state
  source", and `retry` never sends its toggle again. The plan treats it as it did before the device
  state. A source that is silent has not agreed either. The estimate says only which way a key's
  toggle leads (next point); whether the device went there, only its source can say.
- A toggle leads where the machine sends it: on in a start, off in a stop. A toggle that a key or
  an API client sends leads to the opposite of the state; while the state is set aside, to the
  opposite of what the last power command leads to.
- When the Hub cannot tell what the command leads to (a toggle of a key while nothing says how the
  device was, an input command that no entry of `inputs` names), every state is set aside for 45 s,
  or until the state changes after the command.
- A macro is one command: its first key that switches the power or selects the input is the time
  that counts, and later keys that lead to the same place do not make the state old again.
- A command that surely never left the Hub (no Bluetooth link, a refused connection, a plugin that
  does not run) changes nothing: the state is judged by the command before it. One that failed on
  its way (no answer, `HTTP 500`, a plugin's `"ok": false`) can have reached the device, so it
  counts.
- Power is judged by the last power command and input by the last input command. While the power
  of a device is set aside, its input is too.
- For a `bt_link` device, the link going down agrees with a power off, also when the Hub closed
  the link and the state reads `unknown`.

| Last command | State after it | Within 45 s | After 45 s |
|---|---|---|---|
| power on, state `on` before it | the same, read before the command | counts | counts |
| power off | `off` | counts | counts |
| power off | `on`, never `off` since the command | set aside | counts |
| power off | `off`, then `on` | counts: somebody switched it on | counts |
| input HDMI 2 | HDMI 1, never HDMI 2 since the command | set aside | counts |
| toggle that the machine sends to switch on | `on` | counts | counts |
| toggle that the machine sends to switch on | `off` | set aside | counts |
| toggle of a key, state known before | the same as before | set aside | counts |
| toggle of a key 5 s after a power off, state still `on` | `on` (the power off arrived, the toggle too) | counts | counts |
| toggle, nothing known before | any, no change since the command | set aside | counts |
| any, to a device without a state source | none | unknown | unknown |

A device that missed the command is seen as such up to 45 s later; until then the machine does
what the Hub does today without a state. The 45 s cover a player that is polled every 30 s, with
a margin for a poll that comes late, and the time a Bluetooth host needs to drop its link (about
20 s); they can grow if a device needs more. Only the machine sets a state aside: the `device_state` event
and the UIs show every state as it comes.

Both rules hold for the device-power job (`docs/API.md` 4.4b), for Help (10), for the skip table,
for a switch that takes over (3), for `verified` steps, which wait for the agreeing state up to
their own timeout, and for conditions (4.1).

Two gains over assumed state: a device already in the wanted state is left alone, and a device
the user switched off with its own remote is switched on again where assumed state would have
skipped it. A power toggle with a known state becomes as safe as a discrete command.

A toggle is as good as the source: a device with only a power toggle that the user switched off with
its own remote is not switched on by a start until its source has noticed.

A skipped step still counts as done, and emits its command event (section 9) with the reason, so
automations that follow a button or a step run either way. The waits around it:

- A skipped step saves time only while nothing of its sequence was sent: then its own delay and the
  `Delay` steps after it go. Once a command was sent, every later delay and `Delay` stays: in "TV on,
  wait 0.5 s, receiver on, wait 3 s, TV input" the TV needs both waits, also when only the receiver
  was on. The sequence is the stop sequence with the power offs, or the power ons with the start
  sequence, each with its tail (3).
- A device that was already on gets no warm-up wait, as in the device-power job (`docs/API.md`
  4.4b); the others keep theirs.
- When the Hub itself has just switched a device on (a key of the remote or the API, then the start;
  a device-power job, also one that a cancel has cut; or a switch that this one takes over), it can say `on` while it still starts: what is left of its
  warm-up and of all delays and `Delay` steps of the sequence is waited, counted from that command.
  It does not matter which device it was, or whether it has a state source: a later step can be for
  it. No wait gets longer than without the skipped steps.
- A macro and an input menu walk go as a whole.

The table applies inside a branch (4.1) as anywhere else. A step of a branch not taken is not
skipped: it was never part of the run, and gives no command event.

After a step, the same state is the `verified` criterion of section 4. The step waits until the
state agrees, up to its own timeout. Then:

- a value that arrived after the command and contradicts it fails the step, on purpose also while
  it is set aside: the user asked to be told when the state does not show the result in time. So
  the timeout has to be longer than the source needs to notice (its poll, or 30 s for a player
  that is polled);
- a value received or measured before the command, or no value at all, says nothing: the step has
  the transport's result, with the reason "device state unknown". One exception: when a state that
  counts shows the condition already as the command goes out (a discrete power on to a device that
  is on), the step is verified at once. If that state was late, the step does not notice;
- a power toggle is never sent again on a value that is set aside: a second toggle would switch
  the device off again. A `retry` needs a state that counts, read after the toggle, that says the
  device did not switch;
- a macro whose last command fails is sent again as a whole.

When an activity selects a device's input via `inputTargets` (API.md 4.6a), an entry of `inputs`
with a `command` is sent directly, while an entry without one is reached through `inputSwitching`
starting from the reported `input` (5.1) when available and falling back to the Hub's RAM
estimate otherwise.

### 5.4 What the plugin protocol needs

On main since #489 (roadmap 1.4 and 1.5, `docs/PLUGINS.md`, capabilities `plugin_reply` and
`plugin_state`). For a plugin to serve as `acked` transport and as `plugin` state source it
uses, as optional additions that old plugins ignore:

- a request id in the command datagram and a reply datagram `{"id", "ok", "reason"}`;
- a state datagram from the plugin to the Hub, with the object of 5.1 (`reporter` = plugin id).

A plugin that sends neither stays `sent` and `assumed`.

## 6. Command names and classes

The machine decides by class what it may do with a command: send it again, leave it out, repeat
it while a key is held. Classes are looked up by command name, so names must be the ones the
editors, the remote and the integrations already share (the stock Logitech vocabulary that
`devices.json` and the remote button names use). A reporter or plugin that creates commands
uses these names for these meanings and puts its own vocabulary in the command's value.

| Class | Names | Retry on failure | Skipped when state matches | While held |
|---|---|---|---|---|
| discrete power | `PowerOn`, `PowerOff` | yes | no, only the warm-up (5.3) | fires once |
| power toggle | `PowerToggle`, `Power` | only with a known state | with a known state (5.3) | fires once |
| input select | `Input<Name>` (`InputHdmi1`, `InputTv`, ...), and every command named in the device's `inputs` (5) | yes | only through a menu (5.3) | fires once |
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
- The "While held" column is what `commandClass` (`auto`, `repeatable`, `fire_once`,
  `docs/API.md` 3.5) sets on main today; `class` above is the machine's class, a separate field.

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

**Progress.** `activity_progress` keeps its `state` (the activity's state, `docs/API.md` 10.9)
and carries, per step: `result` (the values of `device_command`, `sent`, `acked`, `verified`,
`skipped`, `failed`, plus `waiting`), the criterion, the elapsed time and, on failure, the
reason. With the machine, steps after the Switched marker give frames too (`docs/API.md` 14.2,
which today leaves `step` out for them, changes with 3.2 part 2). An `If` step (4.1)
gives a frame with `result` `decided`, the condition's value (`true`, `false`, `unknown`), the
branch taken and what it read for each device (`power`, `input`, `available`, and whether it
came from the state, the start snapshot or the estimate). A branch not taken gives one frame
with `result` `not_taken` and the range of its step numbers, and its steps give no command
event. Step numbers are those of 4.1.
The remote shows the step state on its start screen; the web UIs and Home Assistant show the
same.

**Failure.** A `Failed` transition leaves the Hub in the last verified state and offers the
user the repair of the step, a retry of the transition, or a stop.

## 10. Repair of a running activity

On main (#901, #902, `docs/API.md` 4.11): Help follows the device state, asks about a power
toggle only when the state is unknown, and offers single fixes per device with state hints;
"everything" re-sends the whole start sequence as from Power Off, leaving out the power toggles
that the state says are done. With the step contract the repairs become:

| Repair | What it does |
|---|---|
| one device, power | sends that device's power-on step only ("It's off") |
| one device, input | sends that device's input step for the running activity only ("Wrong input") |
| everything | walks the activity's power and input steps and sends only those whose state does not match, and every discrete command (5.3); without a state source for a device, sends its step |

- Each repair is a short sequence in the `Repairing` state, with the same criteria as a start.
  Nothing else changes: no other device is touched, the activity stays running.
- The list of repairs for the running activity is available to every client (`GET
  /api/activity/help` or the `preview` of today's dry run), one entry per device and kind, each
  with a hint from the device state: "already on", "on HDMI 1", "state unknown". A repair the
  state says is not needed is offered dimmed, not hidden: the state can be wrong.
- The question Help asks for a power toggle is asked only when the device's state is
  `unknown`. With a known state the machine decides (5.3).
- A repair uses the branch each `If` took at the start (4.1), which the running activity keeps,
  also for the expected input of the Help list: a repair puts the activity back, it does not
  make it a different one. Only when the Hub no longer has it (after a restart) is the
  condition decided again, with `at: start` leaves unknown. The Help list shows the branch.
- The remote's Help screen, the web UIs and the integration use the same list.

## 11. Changes by component

| Component | Change | Size |
|---|---|---|
| `orchestrator.c`, `orchestrator_queue.c` | the machine of section 3; the public API (`orch_switch_activity`, `orch_power_off`, `orch_repair_activity`, dry-run previews) kept | large |
| `hub_btstack` IPC | request ids, ACK/NACK replies, pushed link events (`docs/API.md` 6.9, #466); the link-close step stays in the orchestrator (8) | medium |
| `hw_action.c` | per-transport delivery result instead of 0/-1; command classes; the command event | medium |
| device state module (new) | sources `bt_link`, `probe`, reported states with the rules of 5.2, the `device_state` event and routes | medium |
| plugin manager | optional reply and state datagrams (5.4) | small |
| config schema | step fields `complete`, `verify`, `on_fail`; `If` steps with `when`, `on_unknown`, `then`, `else` (4.1), checked on save (device ids, input names, depth, limits, no power command in a branch); unknown step types kept at load, refused on save; device fields `stateSource`, `inputs`, per-command `class`; loader maps old steps | medium, with migration |
| config store | grow-only command sets for sourced devices, reference check on removal, no-op on an unchanged set (7); every walker of steps (device delete, `deviceIds`, Help's expected input, the Bluetooth link of a start, the remotes' step list in `rf_config_push.c`, the Logitech device list in `hbus_config.c`) reads branches and conditions too (4.1) | small, medium |
| Help | the repair list and single repairs of section 10 | medium |
| web UIs (legacy and new) | step editor and device editor fields; the `If` step with its condition, its unknown branch and nested steps (new app only); the preview shows criteria and both branches; state strip and repair sheet (`UI_DESIGN.md`) | medium |
| MQTT and the HA integration | the integration reports chosen entities (5.1) and exposes `device_command` | small, medium |
| remote | step state on the start screen, with the branch taken; repair list on the Help screen | small |
| docs, OpenAPI, fixtures, tests | mock devices that acknowledge and expose state, so the co-simulation drives the machine end to end | medium |

## 12. Limits

- An IR device without a state source cannot be verified; its waits stay `timed`. A device
  warm-up is physics, but with a source the wait ends as soon as the device is up and fails if
  it never comes, which is the gain over a fixed delay.
- A reported source makes those steps depend on the reporter being up. The rule is fixed, not
  configurable per step: stale or missing state is `unknown`, and `unknown` behaves as today,
  except in a condition, where it runs the branch the user chose (`on_unknown`, 4.1). An
  activity always starts.
- Reported state can be forged by anything allowed to report it, and with 4.1 a report chooses
  which commands go out, not only which ones are left out. A report needs the admin role on
  REST and WebSocket; MQTT is trusted as admin; while a Home Assistant instance is stored, `ha`
  reports are taken from the bridge's connection only (`docs/API.md` 13.4).
- This touches the core of the firmware and the configuration format. The design is agreed
  (roadmap 3.1, discussion #452) and lands as a series of PRs. There is no opt-in per activity
  (a transition has two activities, so it would have no answer when one opted in and the other
  did not): the machine runs every transition once it is in, the step fields (`complete`,
  `verify`, `on_fail`, `If`) change only the activities that use them, and section 13 lists
  what changes for every configuration. The capability `fsm` says the Hub has the machine.

## 13. Phasing

1. The machine with Bluetooth acknowledgements (the reply protocol is on main, #466): the
   orchestrator as the machine (3.2 part 1, #990, no change in behaviour), then one step at a
   time on its own thread, command classes, old configurations unchanged (3.2 part 2,
   #991). Over today's
   orchestrator (which already closes host links at power off, delays the wake key and queues
   a request made during a transition): a stop interrupts a start, and a Bluetooth step that
   did not go out is retried or reported instead of counted as sent. What changes for every
   configuration: a stop interrupts a start, a switch takes over at the next step boundary, a
   stop or a switch ends a wait at once (3), and the tail steps not sent yet are dropped when a
   new transition starts. The co-simulation's recording of today's order and timing (3.12)
   tells these differences from regressions.
2. Device state: sources `bt_link` and `probe`, reported state (`ha`, `plugin`) with its rules,
   the `device_state` and `device_command` events; `verified` steps, `WaitState`,
   the skip table in activity sequences and the rules of 5.3 on states older than the Hub's
   command and on old values after it (3.6, #992). What changes for every configuration: a step
   whose result the device state shows is left out, and a switch goes by that state.
3. Repair list and single repairs (on main, #901, #902); state strip and repair sheet in the
   UIs; step state on the remote (3.9, #993). Conditions and branches (4.1, roadmap 3.15), after
   3.6, whose rules of 5.3 they use.
4. Editors, documentation, and a migration that turns delays into verified waits where a
   source exists. Grow-only command sets when the first source that creates devices exists.

## 14. Open questions

- Which hosts beyond Android TV lose a key sent at link open, and whether 1.5 s is enough for
  all of them.
- Whether `probe` should also drive wake (Wake-on-LAN for devices that support it), or whether
  that belongs in a plugin.
- How Help's toggle questions integrate with `on_fail: ask` on the remote's screen.
- Conditions on more than device state (time of day, who is home, the playing app): rule 8 of
  5.2 keeps display fields out of the machine today; a new leaf would come behind a capability
  of its own (4.1).
- An `Input` step that selects an input by name, so a branch can choose an input that has no
  direct command (`inputTargets` is per activity and cannot follow a branch).
- Whether the remote's step screen hides a branch not taken or shows it dimmed.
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
