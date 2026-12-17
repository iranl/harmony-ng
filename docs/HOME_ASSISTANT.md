# Home Assistant and harmony-ng

harmony-ng talks to Home Assistant in three ways. They can run at the same time on one Hub; pick
the one that fits how you run Home Assistant. This page says what each layer is, what it gives you,
what it costs, and how to switch it on. The wire details are in [API.md](API.md).

| Layer | Needs in Home Assistant | Needs on the Hub | Discovery | Gives |
| --- | --- | --- | --- | --- |
| 1. harmony-ng integration | the `ha-harmony-ng` custom integration (HACS) | nothing (a token if authentication is on) | mDNS (`_harmony-ng._tcp`) | the full entity set, pushed over the WebSocket |
| 2. MQTT discovery | the MQTT integration and a broker, no custom code | MQTT settings with "Home Assistant entities" on | the broker (discovery topics) | an activity select, sensors and buttons |
| 3. Logitech protocol | the core `harmony` integration, no custom code | "Answer as a Logitech Hub" on | SSDP | the entities of a stock Hub: remote and activity select |

## 1. The harmony-ng integration

**What it is.** A native Home Assistant integration,
[alexdelprete/ha-harmony-ng](https://github.com/alexdelprete/ha-harmony-ng), that connects to the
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

**Cons.** A custom integration (installed through HACS); needs Home Assistant 2026.11 or newer;
Home Assistant must reach port 8089 of the Hub directly.

**Configure.**
1. Hub: nothing. If sign-in is on (web app: Settings, Users and access, "Require sign-in"), make an
   access token there with role Admin ("Make an access token") and keep it for the next step (legacy
   web UI at `/index.html`: System page, card "User Accounts & Access Control"). A User token covers only
   activities, device commands, raw IR and Bluetooth keys. An operator account can also create its
   own token (role User) with `POST /api/auth/tokens` (API.md 11.1).
   Each time authentication is turned on, the web UI lists every other account and every token
   (this one too) to check: keep this token (Keep all, or simply do not delete it).
2. Home Assistant: install `ha-harmony-ng` through HACS. The Hub appears under Settings, Devices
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
to build and test, and the coming bridge (roadmap 4.3, [API.md
12](API.md#12-home-assistant-bridge-proposed-roadmap-43)) needs the WebSocket. Entries set up on
MQTT moved to the API automatically, with the same entities. The Hub's own MQTT (section 2) is not
affected.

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
no direct connection to the Hub; the entities created by the first MQTT layer of harmony-ng keep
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
is how a plug, a relay or a Node-RED flow becomes a device in an activity. With the harmony-ng
integration (layer 1) each MQTT-type device also has a Commands event entity that fires for every
command the Hub sends to it, so an automation needs no MQTT trigger on the device's topic.

## 3. The Logitech protocol (core Harmony integration)

**What it is.** With "Answer as a Logitech Hub" on, the Hub answers SSDP searches like a stock
Harmony Hub and serves the stock protocol on port 8088: the provisioning handshake, the WebSocket
envelope, the configuration in the stock layout, activity changes with the stock progress sequence,
`holdAction` commands and `changeChannel`. Home Assistant's core `harmony` integration and any other
stock client (the `aioharmony` library, Homebridge plugins, Hubitat's Harmony driver: see
[HUBITAT.md](HUBITAT.md)) talk to it unchanged.

**You get.** What a stock Hub gave: the Hub as a `remote` entity (activities, `send_command` to a
device) and the `Activities` select. Entities are keyed on the stock `remoteId` stored on the Hub,
so a Hub that was used with the core integration before harmony-ng gets its old device, entity ids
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
