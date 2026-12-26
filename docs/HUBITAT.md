# Hubitat and Harmony-NG

There are two ways to connect Hubitat to a Harmony-NG Hub:

| Option | Protocol | Auth | Updates | Controls |
| --- | --- | --- | --- | --- |
| **Native Harmony-NG driver (HPM)** ([shadowjig-hubitat-integrations](https://github.com/shadowjig/shadowjig-hubitat-integrations/tree/main/drivers/harmony-ng-hubitat)) | HTTP API (port **8089**) | Bearer token (`user` role) | Polls every 30 s (configurable) | Activities (`Generic Component Switch`, `startActivity` / `stopActivity`) |
| **Logitech-compatible mode** (below) | Logitech WebSocket (port **8088**) | None (trusted LAN only) | Instant push (no polling) | Activities + `PowerOff`, volume, mute, channel, digits, play/pause/stop, Custom Command |

Both drivers use `<parent device ID>-<activity ID>` child device IDs matching Dan Ogorchock's
stock Harmony driver, so existing activity switch references can be preserved.

## Native Harmony-NG driver (port 8089, HPM)

If you only need activity switching (and want API authentication without enabling port 8088),
install **Harmony-NG** by `shadowjig` from Hubitat Package Manager (or manually from
[shadowjig/shadowjig-hubitat-integrations](https://github.com/shadowjig/shadowjig-hubitat-integrations/tree/main/drivers/harmony-ng-hubitat)).
See its README for setup and troubleshooting.

## Logitech-compatible mode (port 8088)

Hubitat talks to a Harmony-NG Hub through the Hub's **Logitech-compatible mode**: the Hub answers
on port 8088 the way a stock Logitech Harmony Hub did, and Hubitat's community Harmony driver
connects to it unchanged. Nothing new runs on Hubitat besides that driver. The wire details are in
[API.md](API.md), section 1.12.

## What you get

The driver is Dan Ogorchock's "Logitech Harmony Hub Parent"
([ogiewon/Hubitat](https://github.com/ogiewon/Hubitat/tree/master/Drivers/logitech-harmony-hub-parent.src),
[release thread](https://community.hubitat.com/t/release-logitech-harmony-hub-driver/7618)).
With it:

- One switch device per activity, plus a "PowerOff" switch. Turning an activity's switch on starts
  it; turning it off powers off. Switches follow changes made anywhere else (the remote, the web
  UI, Home Assistant) at once, over the WebSocket, with no polling.
- On the parent device: volume up and down and mute, channel up, down and previous, channel number,
  play, pause and stop for the running activity, and "Custom Command" to send any command to any
  device. The parent's "Current States" list the device ids.
- The parent's "presence" shows whether the WebSocket to the Hub is up.

The driver's "Home Control" buttons (Logitech's Hue and Z-Wave buttons) do not apply: a Harmony-NG
Hub has none.

## Set it up

1. **Hub.** Open the Hub's web UI, Settings, Integrations, and turn on **Logitech-compatible mode**
   (in the classic web UI: Settings, System, "Logitech protocol compatibility (port 8088)"). Port
   8088 has no sign-in, as on a stock Hub: turn it on only on a network you trust.
2. **Hubitat.** Install the driver (v0.2.20230311 or later): Drivers Code, New Driver, Import, with
   `https://raw.githubusercontent.com/ogiewon/Hubitat/master/Drivers/logitech-harmony-hub-parent.src/logitech-harmony-hub-parent.groovy`,
   Save. The activity switches use Hubitat's built-in "Generic Component Switch", so no second
   driver is needed. Then Devices, Add Device, Virtual, type "Logitech Harmony Hub Parent". Give it
   a name (the activity switches are named after it).
3. Enter the Hub's IP address in the device's preferences and Save. The driver fetches the Hub's id,
   connects, and creates the activity switches. Give the Hub a fixed address (a DHCP reservation)
   so the driver keeps finding it.

## How the driver's controls map to the Hub

- **Volume and mute** go to the device the activity's volume keys use: the device remote slot 1's
  VolumeUp key sends to in that activity, or, without such a key, the first of the activity's
  devices with a `VolumeUp` command. The device needs commands named `VolumeUp`, `VolumeDown` and
  `Mute`.
- **Channel up, down and previous** go to the device remote slot 1's ChannelUp key sends to, else
  the first device of the activity with `ChannelUp`. Command names: `ChannelUp`, `ChannelDown`,
  `PrevChannel`.
- **Channel numbers** go, one digit at a time, to the first device of the activity with a `9`
  command. Digit commands are named `0` to `9`.
- **Play, pause and stop** go to the first device of the activity with a `Play` command.
- **Custom Command** sends the command name you type to the device id you give, as one key tap.

A device whose commands have other names (`VolUp`, `Volume Up`) needs them renamed in the web UI for
the parent's buttons to reach it; Custom Command works with any name.

## Limits

- Home Assistant devices on the Hub are never listed on port 8088 and cannot be driven from it.
- Port 8088 has no authentication, even when authentication is on for the Hub's own API.
- Only what the stock protocol carries: no remote key events, Bluetooth host status or raw IR.
- Checked against the driver's source and its exact requests (`tests/test_hbus_hubitat.py`), not yet with a
  real Hubitat.
