# The Hub's front light

The light on the front of the Hub shows what the Hub is doing. This page lists every state it
can show, from power on to a running Hub, and during an install or an update.

The light can show only ten states: off, red, amber or green (solid), red or green flashing
fast or slowly, and red and green taking turns, fast or slowly. Each state below has one meaning.

## What the light means

| Light | Meaning | What to do |
|---|---|---|
| Off, after power on | The Hub is booting, before the system starts (U-Boot, the kernel, and the first boot of a new system while it writes that system to flash). This can take up to about a minute. | Wait. Do not unplug it. |
| Green, flashing slowly | The system is starting. | Wait. |
| Green, amber or red (solid), or off | The Hub runs and is ready. The colour (or off) is your **Front light** setting. | Nothing. |
| Off at night | The **night** setting keeps the light off from its start time to its end time. | Nothing. |
| Green, flashing fast | A remote is pairing. | Press the button the app names on the remote. |
| Red and green taking turns, slowly | The Hub is busy with services stopped: an installer is preparing (backup, checks), the Hub started Linux 6.18 for the first time and waits for the installer to put Harmony-NG on it, or a remote's firmware update is under way. | Wait. |
| Red and green taking turns, fast | **Flash is being written**: an update, an install from a PC, or a deploy. | **Do not unplug the Hub.** |
| Red, flashing fast | Factory reset: the Pair button was held at power on, and the Hub's data is being erased. | Wait; the Hub then restarts. |
| Red, flashing slowly, for 5 seconds | A remote's pairing or firmware update failed. The light then returns to your setting. | Try again. |
| Red, flashing slowly, and it stays | **No Harmony-NG service started**: the USB stick with the Hub's data is missing, the last update was not fully installed, the programs on flash do not match the system, or Harmony-NG is not installed (after a factory reset). SSH works, and the Hub keeps the Wi-Fi it had. | See [What to do when the light stays red](#what-to-do-when-the-light-stays-red). |

A pairing or an update uses the light also when your setting is off, and also in the night
window. When it ends, the light goes back to your setting (off in the night window).

## The order at power on

1. **Off**: U-Boot and the kernel load. A new system's first boot writes it to flash now, and a
   factory reset erases the data now. The light is still dark because its driver is not loaded yet.
2. **Green, flashing slowly**: the light's driver is loaded and the system starts.
3. **Your setting**: the Hub service (hub_daemon) runs and shows the **Front light** colour, or
   off in the night window.

The light stays **red, flashing slowly** after step 2 when no Harmony-NG service starts. On the first
start after the switch from the Logitech system, red and green take turns slowly instead: Harmony-NG
is not on the Hub yet, and the installer copies it next. When the installer was stopped there, run
`build/deploy_hub.py`; after another restart without Harmony-NG the light is red.

### With U-Boot-NG (USB recovery)

A Hub with U-Boot-NG (installed with `--uboot-ng`) shows these lights before the order above:

| Light at power on | Meaning | What to do |
|---|---|---|
| Red | Pair is held: USB recovery starts next. | Let go of Pair. |
| Green | U-Boot-NG loads the system. | Wait. |
| Amber, and it stays | **USB recovery** (fastboot): Pair was held at power on, the Hub did not start seven times in a row, or there is no valid kernel. An amber **Front light** setting looks the same, but the Hub then answers in the app. | Repair the Hub with the installer app over USB, or unplug the Hub and plug it in again to try a normal start. |

On such a Hub, Pair at power on starts USB recovery, **not** the factory reset.

## During an install or an update

| Step | Light |
|---|---|
| `tools/install_kernel6.py` (and the installer app): services stopped, backup and checks | Red and green taking turns, slowly |
| Files and the system image written, the kernel written | Red and green taking turns, fast |
| Stopped by an error before the kernel was written (the old system is whole, its services are stopped) | Red, flashing slowly |
| `build/deploy_hub.py`: files written | Red and green taking turns, fast |
| Online update (from the app) | Red and green taking turns, fast |
| The Hub restarts | See [the order at power on](#the-order-at-power-on) |

## Settings

In the app, under **Hub** → **Front light**:

- **Colour**: green (default), amber, red or off.
- **Blink on commands**: the light blinks dark briefly when the Hub accepts a command.
- **Off at night**: the light is off from a start time to an end time (default 22:00 to 07:00,
  in the Hub's time zone). The window can pass midnight. It needs the Hub's clock, so it starts
  once the Hub has the time from the network.

Over the API these are `led_mode`, `led_ack`, `led_night_enabled`, `led_night_start` and
`led_night_end` in `/api/settings` ([API.md](API.md), section 1.9).

Over MQTT the light is the retained topic `<base>/led`
(`{"type":"led","mode":"green","night":false,"value":4}`), and `<base>/led/set` takes `green`,
`amber`, `red` or `off` (publish without retain). With Home Assistant discovery on, the Hub adds a **Front light** select
entity to its device.

## What to do when the light stays red

Open the Hub over SSH (`ssh root@<hub address>`) and read `/tmp/harmony.log` and the end of
`dmesg`. Then:

- **USB stick missing**: plug the stick with the Hub's data back in and restart the Hub.
- **The last update was not fully installed**: restart the Hub, which tries again, or deploy a
  release from a PC (`build/deploy_hub.py`).
- **Programs of another platform**: install the matching release with
  `tools/install_kernel6.py`.
- **Harmony-NG is not installed** (after a factory reset with the Pair button, which erases it):
  deploy it from a PC (`build/deploy_hub.py`).


## For developers

The values are in `payload/source/hub_led.h` (`HUB_LED_STARTING`, `HUB_LED_WRITING`,
`HUB_LED_WORKING`, `HUB_LED_PAIRING`, `HUB_LED_FAILED`, `HUB_LED_FACTORY_RESET`). Scripts write
the number to `/sys/class/input/input0/led`, which works on the stock kernel too:

| Value | State |
|---|---|
| 0 | off |
| 1 / 5 / 4 | red / amber / green |
| 2 / 3 | red flashing fast / slowly |
| 8 / 12 | green flashing fast / slowly |
| 10 / 15 | red and green taking turns fast / slowly |

`/tmp/hub_led_busy` marks that pairing, an OTA or an update owns the light (ignored after 5
minutes). `/tmp/hub_led_steady` holds the value hub_daemon shows when nothing else uses the
light; they write it back when they are done.
