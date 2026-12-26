# Home Assistant and Harmony-NG

Harmony-NG talks to Home Assistant in three ways. They can run at the same time on one Hub; pick
the one that fits how you run Home Assistant. This page says what each layer is, what it gives you,
what it costs, and how to switch it on. The wire details are in [API.md](API.md).

| Layer | Needs in Home Assistant | Needs on the Hub | Discovery | Gives |
| --- | --- | --- | --- | --- |
| 1. Harmony-NG integration | the `ha-harmony-ng` custom integration (Marketplace) | nothing (a token if authentication is on) | mDNS (`_harmony-ng._tcp`) | the full entity set, pushed over the WebSocket |
| 2. MQTT discovery | the MQTT integration and a broker, no custom code | MQTT settings with "Home Assistant entities" on | the broker (discovery topics) | an activity select, sensors and buttons |
| 3. Logitech protocol | the core `harmony` integration, no custom code | "Answer as a Logitech Hub" on | SSDP | the entities of a stock Hub: remote and activity select |

## 1. The Harmony-NG integration

**What it is.** A native Home Assistant integration,
[Harmony-NG/ha-harmony-ng](https://github.com/Harmony-NG/ha-harmony-ng), that connects to the
Hub's REST API and WebSocket on port 8089. The Hub pushes every change (activity state and
progress, Bluetooth hosts, remote status, configuration, every key pressed on a remote); Home
Assistant never polls. Commands are acknowledged.

**You get.** The Hub as a `remote` entity (activities, `send_command` with press, hold and release),
an activity select, sensors, Bluetooth host binary sensors, buttons, event entities (one per remote
for its keys, one on the Hub for keys from no RF remote such as a Bluetooth remote's, and one per
MQTT-type device for every command the Hub sends to it, so a key or an activity step can start an
automation), infrared emitters on Home Assistant's infrared platform (so any core IR integration can
use the Hub as its blaster), a firmware update entity, and one child device with its own remote for
every configured device. Services for raw IR, Bluetooth keys, the activity Help flow and cancel.
Entities are keyed on the Hub's factory unit id, so an IP change never breaks them. The Hub refuses
to install an update while an activity switch runs (`409`, status `activity_switch`): install it
again once the switch has finished. On a development channel (`channel` `nightly`, `pr` or `branch`,
[DEV_BUILDS.md](DEV_BUILDS.md)) the way back to a release is a lower version (`4.0.0` after
`4.0.0.57`): an update entity should show the Hub's `update_available`, not compare versions itself.
The channel can be set with the `update_channel` action (admin; development channels only while
authentication is on, and over MQTT only when the Hub logs in to the broker with a user name and
password).

**Pros.** The complete feature set and the lowest latency; no broker; nothing to configure on the
Hub; one integration for several Hubs.

**Cons.** A custom integration (installed from Home Assistant's Marketplace, formerly HACS); needs Home Assistant 2026.11 or newer;
Home Assistant must reach port 8089 of the Hub directly.

**Configure.**
1. Hub: nothing. If sign-in is on (web app: Settings, Users and access, "Require sign-in"), make an
   access token there with role Admin ("Make an access token") and keep it for the next step (legacy
   web UI at `/index.html`: System page, card "User Accounts & Access Control"). A User token covers only
   activities, device commands, raw IR and Bluetooth keys. An operator account can also create its
   own token (role User) with `POST /api/auth/tokens` (API.md 11.1).
   Each time authentication is turned on, the web UI lists every other account and every token
   (this one too) to check: keep this token (Keep all, or simply do not delete it).
2. Home Assistant: install `ha-harmony-ng` from the Marketplace (Settings, Marketplace, Add from
   link, `https://github.com/Harmony-NG/ha-harmony-ng`, Install) and restart Home Assistant when a
   repair asks you to. The Hub appears under Settings, Devices
   and services as a discovered device (mDNS); confirm it and paste the token if you created
   one. Without mDNS across your network, add the integration by hand with
   the Hub's address.

What the token's role allows: a token of role User can start and stop activities and send device
commands, raw IR and Bluetooth keys, and press a remote slot's keys and favorites in the running
activity (API.md 4.12, 4.13). Checking for and installing a firmware update, the activity
Help flow, `Sync`, remote wake and sleep and the IR capture mode need a token of role Admin; with a
User token the Hub answers them with `403`. Where to find the settings: in the web app (the
default) the "Require sign-in" switch and the access tokens are both under Settings, Users and
access; in the legacy web UI (`/index.html`) they are on the System page, in the card "User
Accounts & Access Control". mDNS discovery is on by default and can be switched off in the web app
under Settings, Network ("Find the Hub on the network (mDNS)"), or on the legacy System page
("mDNS discovery"); the names and TXT keys the Hub announces are
in API.md, section 1.11.

**The MQTT transport is gone.** Up to its release 0.1.12 the integration could also reach the Hub
through the broker. Release 0.1.13 removed that transport, as decided in discussion #351: one path
to build and test, and the bridge (roadmap 4.3, [API.md
12](API.md#12-home-assistant-bridge-roadmap-43)), which the Hub announces with the
`ha_bridge` capability, needs the WebSocket. Entries set up on
MQTT moved to the API automatically, with the same entities. The Hub's own MQTT (section 2) is not
affected.

### 1.1 Home Assistant devices on the Hub (the bridge)

**What it is.** The other direction: Home Assistant entities become devices on the Hub. Bind them to
a remote key or a screen button, or make them members and steps of an activity, like any other
device: one key dims the lights, and an activity can also close the blinds or run a scene. The Hub
sends each command back to Home Assistant, which runs it as a service call. From Harmony-NG 4.0.1
(the Hub announces the `ha_bridge` capability).

**What you can export.**
- A light, switch, input boolean, fan, cover (blind, shutter) or media player becomes one Hub
  device, with the commands it supports: on, off and toggle, steps such as Brightness + or
  Volume +, a level for brightness, fan speed, cover position or volume, and a media player's
  sources as one Input command. A light also gets a White level (warm to cold) and a Color level
  (all hues, at full saturation), each when it has them; on a light with only colours, such as an
  RGB strip, Home Assistant mixes the white from them. Both need a Hub and an integration that
  know them (the Hub announces the `ha_light_color` capability); an older Hub gets neither.
- A thermostat (any `climate` entity: an air conditioner, a radiator valve, a heat pump) becomes one
  Hub device with its target temperature, its mode and its fan speed, each when it has them, and on,
  off and toggle. A thermostat with two targets (low and high) is exported without them, and presets,
  swing and humidity are left out. A Hub that does not announce the `ha_climate` capability gets no
  thermostats, and a remote whose firmware is older than that shows the target greyed until it is
  updated too. The target's limits are those of the entity. An air conditioner may have other limits
  or fan speeds in some modes. Those it showed stay, so set it to each of its modes once and sync the
  remotes after that. Until that sync a remote shows no target for it and does not change it.
- **A fixed temperature** on a key, a screen button or an activity step is kept as its place between
  the limits, not as degrees. When the limits change, the same place is another temperature, and
  nothing says so: 22 °C between 17 and 30 becomes 17.7 °C between 10 and 30. So set an air
  conditioner to each of its modes once **before** you bind a fixed temperature, and check every key,
  button and step that has one after the limits change.
- **A key that changes a level by a step.** In the web app's key and button editors, a level is "Set
  to" a value, or "Increase by" or "Decrease by" an amount you choose: 5 % of brightness or volume,
  half a degree of a thermostat's target, 200 K of a light's white. A held key goes on, except for a
  target, which changes once for each press. Home Assistant counts from the value the entity has at
  that moment, so press again once a moving cover has stopped. Home Assistant does not tell how fine
  a player's volume or a lamp's white is: when a small amount changes nothing, choose a larger one.
  For a new key the editors no longer list Brightness + and - and Speed + and - when the device has the
  level: pick the level and "Increase by" or "Decrease by" instead. Keys that use them keep them. A media
  player's Volume + and - are still listed. Activity steps set a value only, and a light's Color has no steps. This needs a Hub and an
  integration that know it (the Hub announces the `ha_value_by` capability).
- The scenes, scripts and buttons of a Home Assistant area become one Hub device together, named
  "Actions" and the area ("Actions Living room"), or "Actions" for those without an area.
- Names and areas follow Home Assistant. A Hub device takes the name set on the entity alone: a
  switch named "Gate" on the device "Shelly 1 Gen4" is "Gate" on the Hub. An entity without a name
  of its own keeps its full name, the device's name followed by the entity's. A name another Hub
  device already has gets the area, then a number. A command keeps its first name on the Hub, so
  key bindings survive a rename. (Integration 1.0.0; older releases send the full name always, and
  "Scenes" for "Actions".)
- Exported entities report their state (1.2): the web app shows whether they are on, their input
  and volume, and how far a cover is open.

**What it needs.**
1. Sign-in on (web app: Settings, Users and access, "Require sign-in") and an access token of role
   Admin made there ("Make an access token"). While sign-in is off, the Hub refuses every command to
   a Home Assistant device, whatever sends it.
2. The integration 0.1.17 or newer with that Admin token on the Hub's entry (Reconfigure, if the
   Hub was added without one); 1.0.0 or newer for the names above and the preview.

**Configure.** In Home Assistant: Settings, Devices and services, Harmony-NG, the Hub's entry,
Configure, **Export to Harmony-NG**, and pick the entities. A preview then shows what the Hub will
get: each device with its area, kind, commands and whether it reports its state, the changes
against what the Hub holds (new, renamed and leaving devices), what is left out and why, and what
the remotes show. Nothing reaches the Hub before **Save**; **Change the selection** goes back. The
devices then appear on the Hub, ready for the button map and for activities. Exported entities get
no Harmony-NG device or entity in Home Assistant. To stop exporting one, remove it from that step.

**Limits.**
- One Home Assistant instance per Hub. To move a Hub to another instance, the Hub forgets the
  current one first: `POST /api/ha-bridge/forget` with an admin token
  ([API.md 12.6](API.md#126-bridge-status-and-forgetting-the-instance)), or, in the app, Forget
  instance on the Home Assistant bridge card under Settings, Integrations (admin).
- Up to 64 exported devices, and up to 24 scenes, scripts and buttons per area. What does not fit
  is left out and named in the preview, and the rest is exported (older releases refuse the whole
  export).
- A touchscreen remote lists them in its Device Browser, under **Home Assistant**
  ([REMOTE.md](REMOTE.md)), once its software and the Hub's are both of a release that has it. An
  older remote does not list them; keys and screen buttons bound to them work there too.
- Port 8088 (section 3) cannot send to them, nor can the Hub's MQTT (section 2) unless the Hub logs
  in to the broker with a user name and password. An activity sends its Home Assistant steps
  whoever started it.

The messages and rules are in [API.md 12](API.md#12-home-assistant-bridge-roadmap-43).

### 1.2 Device state from Home Assistant

**What it is.** Home Assistant tells the Hub whether its devices are on, which input they are on,
for media players the volume, mute, playing state and app, and how far a cover is open. The web app
shows it on the devices (a cover's position only on an exported cover, 1.1), and the activity engine
will use power and input to skip steps already done. From Harmony-NG 4.0.0 (capability
`device_state_reports`).

**Configure.**
- Exported entities (1.1) report their own state: nothing to set.
- A plain Hub device, such as an infrared TV, takes its state from an entity you choose: first set
  the device's state source on the Hub (web app: the device's settings, State, "Where its state
  comes from", Home Assistant), then pick the entity in the integration's options step
  **Report state to Harmony-NG**, which lists only those devices.

Changes reach the Hub within 2 seconds, and a full report goes at least every 30 seconds. A state
Home Assistant does not know is sent as unknown, never guessed. While an instance is the Hub's
bridge, only it may report. The other state sources (a Bluetooth link, a network check, a plugin)
and the details are in [API.md 13](API.md#13-device-state-roadmap-34-and-35).

## 2. Home Assistant MQTT discovery

**What it is.** The Hub publishes Home Assistant discovery configs through the broker, and the core
MQTT integration creates the entities itself. No custom code in Home Assistant. The entities read
the Hub's v2 topics and write its command topics: a retained state tree under the base topic
(`status`, `hub`, `activity_state`, `bt`, `rf`, `config`, `inventory/*`), live events that are not
retained (`remote/<slot>/button`, `progress`, `ir/received`), and commands on `<base>/cmd` with a
reply on `<base>/cmd/response` (a command is answered only when it carries a string `id`).

**You get.** One device "<hub name>" with: a select `Activity` (PowerOff and the activities),
sensors `Activity ID`, `IP Address`, `Firmware`, `IR Devices`, `IR Commands`, buttons `Power Off`,
`Sync`, `Remote 1 Sleep` and `Remote 2 Sleep`. Everything else (a command to a device, a key
pressed on the remote, a pulse from an MQTT-type device) is available to automations through the
topics in [API.md 8.1](API.md#81-mqtt-v2): an MQTT trigger on `<base>/remote/<slot>/button`, a
publish to `<base>/send_command` or `<base>/cmd`. In the web app, the action builder under Settings, Integrations
writes the automation YAML for `send_command`. The other topics the Hub listens on are
`<base>/activity/set`, `<base>/command/<device>/<command>`, `<base>/sync`,
`<base>/remote/<n>/sleep`, `<base>/ir/raw` and the fixed topic `harmony/ir/pronto`.

**Pros.** Nothing to install in Home Assistant beyond MQTT; works with any MQTT client, not only
Home Assistant (Node-RED, dashboards, loggers read the same retained topics); Home Assistant needs
no direct connection to the Hub; the entities created by the first MQTT layer of Harmony-NG keep
their ids.

**Cons.** A small, fixed entity set: no per-device remotes, no key event entities, no IR emitters;
commands from Home Assistant go through automations or scripts, not entity services. The Hub's own
authentication does not apply to MQTT: every command that arrives on the Hub's topics runs with
admin rights, so whoever may publish to the broker controls the Hub. Protect the broker.

**Configure.**
1. Hub: web app, Settings, Integrations, MQTT broker: "Use MQTT", broker address and port, user name
   and password, base topic (default `harmony/hub`), client ID, "Home Assistant entities" on and
   the discovery prefix equal to the one of your MQTT integration (`homeassistant` unless you
   changed it). "Home Assistant entities" is on by default. The ids of the entities are built from the MQTT
   client id (a new configuration gets `harmony_hub_` and the end of the Hub's id; one saved by an
   older firmware without an id uses `harmony-local-mqtt`): give every Hub its own client id, or the
   broker keeps dropping one Hub's connection for the other's and the two overwrite each other's
   entities. Expect new entities after a change of the client id. Save.
   A Hub set up through the web UI before this version has `harmony_hub` stored and keeps it; with
   two such Hubs, type another id on one (its entities are created again). The same goes for a
   backup of one Hub restored on another: it brings the first Hub's client id.
2. Home Assistant: nothing. The device appears under the MQTT integration within seconds; it is
   republished whenever Home Assistant restarts (birth message), when the Hub reconnects, when you
   rename an activity or the Hub, and when you press `Sync`. Turning "Home Assistant entities" off removes the entities.

**MQTT-type devices.** A device of type MQTT in the Hub's configuration is driven through the
broker: a command to it (from an activity sequence, the remote or Home Assistant) publishes `1` and,
after the pulse time, `0` on the device's topic. The topic is built from the device's `mqttTopic`
template (default `{root}/button/{device}/{command}`: base topic, device name, command name) and
the pulse time is its `mqttPulseMs` (default 1000 ms). Neither web UI shows a field for the two:
the legacy UI writes `{base_topic}/button/<device name in lower case>/{command}` and 1000 ms when
it creates a device of type MQTT, and `POST /api/device-save` changes them (see
[API.md 8.1](API.md#81-mqtt-v2)). That
is how a plug, a relay or a Node-RED flow becomes a device in an activity. With the Harmony-NG
integration (layer 1) each MQTT-type device also has a Commands event entity that fires for every
command the Hub sends to it, so an automation needs no MQTT trigger on the device's topic.

## 3. The Logitech protocol (core Harmony integration)

**What it is.** With "Answer as a Logitech Hub" on, the Hub answers SSDP searches like a stock
Harmony Hub and serves the stock protocol on port 8088: the provisioning handshake, the WebSocket
envelope, the configuration in the stock layout, activity changes with the stock progress sequence,
`holdAction` commands and `changeChannel`. Home Assistant's core `harmony` integration and any other
stock client (the `aioharmony` library, Homebridge plugins) talk to it unchanged.

**You get.** What a stock Hub gave: the Hub as a `remote` entity (activities, `send_command` to a
device) and the `Activities` select. Entities are keyed on the stock `remoteId` stored on the Hub,
so a Hub that was used with the core integration before Harmony-NG gets its old device, entity ids
and history back. A Hub that has no stock provisioning file gets a `remoteId` derived from its hub
id: its entities are stable, but they are not the old ones.

**Pros.** Nothing custom in Home Assistant and no broker; existing automations and dashboards built
on the core integration keep working; other stock clients work too.

**Cons.** The stock feature set only: no key events, no Bluetooth keys, no raw IR, no remote status;
port 8088 has no authentication (the stock protocol has none), so keep it off on networks you do
not trust; the stock protocol polls where layer 1 pushes.

**Configure.**
1. Hub: web app, Settings, Integrations, turn on "Answer as a Logitech Hub" (legacy web UI: System
   page, "Logitech protocol compatibility (port 8088)", Save). The Hub announces itself by SSDP at once.
2. Home Assistant: the core Harmony integration discovers the Hub within a minute (Settings,
   Devices and services, discovered); confirm it. If the Hub was named like your old one, the
   previous entities come back. Turn the setting off to close the port; the entities go unavailable.

## Which one

- You run Home Assistant and want everything the Hub can do: layer 1. Home Assistant must reach
  the Hub's port 8089.
- You want nothing custom in Home Assistant and a broker is already there: layer 2. Turn
  "Home Assistant entities" off (legacy web UI: "Create Home Assistant entities automatically") if
  you run layer 1 next to it, or both sets of entities appear.
- You want nothing custom and no broker, or you have automations built on the stock Harmony
  integration: layer 3.
- Node-RED, Grafana or other MQTT consumers next to Home Assistant: the Hub's MQTT topics
  (layer 2's), whichever layer Home Assistant uses.
