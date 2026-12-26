# Logitech Harmony Remote Hacking & Support

> [!NOTE]
> **Hardware Family Compatibility**:
> The **Harmony Pro 2400 Remote** (Skin 116), Harmony Ultimate (Home), and Harmony Touch share the same underlying architecture (TI DaVinci ARM, CC2544 RF, ClearPad touch, 240x320 RGB565 LCD). Pro 2400 remote runs Dropbear SSH out of the box in stock firmware 10.0.215. All are supported using the same tooling and `remote_ui` binary (*untested on physical Pro 2400 remote hardware*). Tested on a Harmony Ultimate (2013, skin 100, firmware 4.15.330); its differences are listed in [FIRST_INSTALL_REMOTE.md](FIRST_INSTALL_REMOTE.md#harmony-ultimate-2013).

<div align="center">
  <table>
    <tr>
      <td align="center"><b>Activities</b><br><br><img src="images/remote_activities.png" alt="Activities Screen" width="160px"></td>
      <td align="center"><b>Devices</b><br><br><img src="images/remote_devices.png" alt="Devices Screen" width="160px"></td>
      <td align="center"><b>Commands</b><br><br><img src="images/remote_commands.png" alt="Commands Screen" width="160px"></td>
      <td align="center"><b>Settings</b><br><br><img src="images/remote_settings.png" alt="Settings Screen" width="160px"></td>
    </tr>
  </table>
</div>

These framebuffer captures show an earlier build. For the current layout, type sizes, transitions and a runnable screen example, see [Designing for the Harmony touchscreen](REMOTE_TOUCH_UI.md).

To capture a new frame with the remote on USB, run `python tools/capture_remote_fb.py -o shot.png` (`--scale 1` for 240x320, `--page` to pick a buffer page). To record a GIF or MP4 for a demo, add `--video demo.gif` (or `demo.mp4`): it records for `--duration` seconds (default 10, Ctrl+C stops sooner) and writes `--fps` frames per second (default 15), each screen shown as long as it was on the remote. It needs [ffmpeg](https://ffmpeg.org/download.html). The remote sends only a few frames a second (about 6 in a test through an SSH relay), so fast animations look jerky; the recording keeps their real timing.

See [Remote themes](REMOTE_THEMES.md) for the built-in themes, Neon downloads, and icon priority.
On the Linux 6.18 system a remote also takes themes and apps from the Hub over the radio:
see [Remote plugins](REMOTE_PLUGINS.md). They live in `/data/themes/<id>/` (with a
`manifest.json`), `/data/plugins/<id>/` and `/data/plugin-data/<id>/`; a firmware update keeps
them, a factory reset removes them.

## Serial Console & U-Boot (UART)
Baud rate: `115200 8N1` on serial pad.

To prevent kernel console suspend when remote idles:
```
printenv bootargs
setenv bootargs ${bootargs} no_console_suspend
saveenv
boot
```

### Serial Bootstrap (`remote/bootstrap_serial.py`)
To push Dropbear, generate SSH keys, enable USB Ethernet, and install the boot script directly over serial (`--baud` sets the speed, default 115200):
```sh
pip install pyserial
python remote/bootstrap_serial.py --port COM3 --ssh-pubkey ~/.ssh/harmony_owner_ed25519.pub
```
This utility:
1. Starts `/usr/bin/usbeth start` on the remote.
2. Streams base64-encoded static binaries (the Dropbear multi-call binary, which serves as `dropbear`, `dropbearkey` and `scp`, and `remote_sync`) to `/data/`.
3. Generates Dropbear host keys in `/etc/dropbear/`.
4. Installs your SSH public key into `/home/root/.ssh/authorized_keys`. Without `--ssh-pubkey` it takes the owner key `setup_remote.py` uses (the newest `~/.ssh/harmony_owner_*.pub`, created when there is none): the stock root password is not known, so without a key nobody could log in.
5. Installs the boot script `/etc/init.d/rcS.local` (`remote/rcS.local`).
6. Starts Dropbear daemon (`/data/dropbear -R`, key logins only).

How the files get there: the stock firmware has no `base64` or `uudecode`, so the tool decodes the small native decoder (`b64dec_tiny`) with the stock Lua and then each file with it, sends the base64 text in short lines, and checks every file with `md5sum` before it gets its final name. A file that does not arrive intact stops the tool, and the boot script already on the remote is left as it is. The Dropbear multi-call binary goes to `/data/dropbearmulti` (`/data/dropbear`, `/data/dropbearkey` and `/data/scp` link to it), the key also to `/etc/dropbear/authorized_keys` and `/root/.ssh/authorized_keys`, and Dropbear is started for key logins only (without `-B`).

---

## USB Ethernet & Dropbear SSH Setup
Architecture: ARMv5TE little-endian (`armv5tejl`, uClibc-0.9.30.1).

### Host Connection (PC)
- **USB Ethernet Interface**: `192.168.2.2 / 24`
- **Remote IP**: `192.168.2.1`
- **SSH Access**:
  ```sh
  ssh -i ~/.ssh/harmony_owner_ed25519 root@192.168.2.1
  ```
- **SCP File Transfer** (requires legacy `-O` flag):
  ```sh
  scp -O -i ~/.ssh/harmony_owner_ed25519 file.bin root@192.168.2.1:/data/
  ```
  With the `harmony-remote` entry for `~/.ssh/config` that `setup_remote.py` prints (and writes when it is run with `--ssh-config`), `scp -O file.bin harmony-remote:/data/` works too.

---

## SSH Deployment Script (`remote/deploy_remote.py`)
Once SSH is operational, deploy updated custom firmware (`remote_ui`), tools, and boot scripts:
```sh
# Cross-platform (Linux/macOS/Windows)
python remote/deploy_remote.py --ip 192.168.2.1 --key ~/.ssh/harmony_owner_ed25519
```
Before it changes anything on the remote, `deploy_remote.py` runs a ready-to-go check and stops, with what to do, if any of these fails:
- `remote/bin/remote_ui` and `remote/bin/remote_sync` are built.
- The remote is an ARM touchscreen remote with the commands the deployment runs, including `scp`.
- A BusyBox with `tar` can unpack the themes. Stock BusyBox 1.13.4 has no `tar`, so `/data/busybox` must already have one, or `remote/bin/busybox` (from `./build/build_busybox.sh arm`) must be there to install first. The check runs a new `remote/bin/busybox` from `/tmp`.
- `/data` has room for the changed files and the themes, each written beside its old copy.

`--check` runs only the check. The deployment installs `busybox` before any other file and unpacks the themes with `/data/busybox tar`.

This script uploads, to `/data/`:
- `busybox` (first, for the themes), `remote_ui` (custom framebuffer UI & CC2544 RF engine), `remote_sync` (ARM sync helper, symlinked to `/data/sync` and `/usr/bin/sync`), `dropbear`, `dropbearkey`, `scp`
- the scripts `init.sh`, `remote_watchdog.sh`, `safe_reboot.sh`, `factory_reset.sh`
- the themes, and the boot script `remote/rcS.local` as `/etc/init.d/rcS.local`

A file is uploaded only when its MD5 differs from the copy on the remote (the themes are always unpacked again). `remote_ui` keeps running during the upload; at the end the tool stops and starts the runtime (`/data/init.sh stop`, then `start`). It reboots the remote instead with `--reboot`, or when another process still holds the hardware watchdog. If a file fails to upload, nothing is restarted.

Other options:
- `--user`: SSH user (default `root`). Without `--key` the tool takes `$SSH_KEY`, else the newest `~/.ssh/harmony_owner_*` key.
- `--no-sync`: do not create `/data/force_sync`. Without it, `remote_ui` asks the Hub for a full config push at its next start.
- `--no-screen`: writes `no_screen=1` to `/data/remote_settings.conf` (a remote with a broken screen).
- `--factory-reset`: returns the remote to the stock firmware after you type `RESET`; nothing is deployed.

---

## Files Named `elite_*` (Older Builds)
Builds before the elite -> remote rename used `elite_*` names. Nothing has to be done by hand:

- On the remote, `remote_ui` renames them at start (`init.sh start` and `init.sh migrate` do the same): `/data/elite_ui`, `elite_sync`, `elite_watchdog.sh`, `elite_settings.conf`, `elite_ui.conf`, `elite_rf_config.json`, `elite_activity_usage.conf`, `elite_ui.bak` and `elite_conf_p/` become `remote_*`. A settings or data file that already exists under the new name is kept; a regular file `/data/elite_ui` or `/data/elite_sync` (put there by an older installer) replaces the new binary. The old file names stay as symlinks to the new ones, so an older supervisor or a rollback still finds them.
- A remote older than 2.4.0 cannot take an RF update: its installer looks for `elite_ui`, which the package no longer carries. The Hub does not offer it the update (`POST /api/rf/ota-start` answers `409` `needs_usb`, and `/api/rf/status` shows `needs_usb` for its slot): update it once over USB with `remote/deploy_remote.py`, after which RF updates work again.
- `deploy_remote.py` renames the files before it uploads.
- On the Hub, `hub_rf` renames `elite_slot<N>_version.json`, `elite_slot<N>_config.json` and `elite_ui.version`, and deletes an update image left on flash under either name (`elite_ui.ota.gz`, `remote_ui.ota.gz` in `/data/harmony` and `/cache`): images are staged in `/tmp` only. The per-remote MQTT keys (`eliteRemoteTopic` / `eliteRemoteEvents`, and `remoteTopic` / `remoteEvents`) are ignored and removed at the next MQTT save: button events always go to `<base>/remote/<slot>/button` (API.md 8.1). Button events of an RF remote carry the source `remote_rf`; the Hub no longer sends or checks the older `elite_rf`.
- The tools still accept `--target elite` and `compile_all.sh elite` as aliases of `remote`.

---

## Recovery When `remote_ui` Does Not Start or Keeps Restarting
The remote has no automatic safe mode. Its boot script (`remote/rcS.local`, installed as
`/etc/init.d/rcS.local`) deletes `/data/reboot_counter` at every boot and always starts the runtime
(`/data/init.sh start`). A reboot counter with an emergency mode exists on the Hub only. The ways
back from a build that crashes or hangs:
- **USB**: when the remote boots on USB power (or the power source cannot be read), the boot script
  starts USB Ethernet and Dropbear SSH before the runtime, so `ssh root@192.168.2.1` works even
  while `remote_ui` crashes. Deploy a working build with `deploy_remote.py`.
- **Serial console**: `remote/bootstrap_serial.py` (above) installs SSH and the boot script over the
  serial pad.
- **Hardware factory reset**: hold `Menu` and `Off` for about 20 s (FIRST_INSTALL_REMOTE.md,
  section 7). It removes the Harmony-NG files and returns the remote to stock; root it again with
  `setup_remote.py`.

What the runtime does by itself: the supervisor in `/data/init.sh` starts `remote_ui` again when it
ends. When `/data/remote_ui` is missing, or failed 3 times in a row within a minute of its start,
the supervisor starts the previous version instead, which an RF update keeps as
`/data/remote_ui.bak`. After a failed start it waits 1 s (the first three times), then 5 s, 30 s
and from then on 300 s before the next one.

---

## Runtime Reference (`remote_ui`, Supervisor, Files)
- **Supervisor**: `/data/init.sh start | stop | restart | status | migrate`. `start` (run by the boot
  script) renames files of older builds, makes the stock UI binaries non-executable, sets the kernel
  to reboot 3 s after a panic, an oops or a task hung for 30 s, starts USB Ethernet and Dropbear on
  USB power, and runs `remote_ui` in a loop until `/tmp/remote_stop` exists (`stop` creates it).
- **`remote_ui` options**: `--no-touch`, `--no-gyro`, `--no-cap` (capacitive keys off), `--blank`
  (start with the screen off), `--pair` (start pairing), `--no-screen`. The supervisor passes none.
- **Signals**: `SIGUSR1` wakes the screen, `SIGUSR2` blanks it and suspends at once (on battery).
- **Trigger files** (checked in every round of the main loop, then deleted): `/tmp/trigger_wake`
  wakes the screen, `/tmp/trigger_rf_pair` starts pairing, `/tmp/trigger_rf_unpair` unpairs.
  `/data/force_sync` makes the next start of `remote_ui` ask the Hub for a full config push.
- **Hardware watchdog**: `remote_ui` opens `/dev/watchdog` and writes to it every 5 s, from the
  main loop and the power thread. The driver resets the remote after 10 s without a write and cannot
  be stopped once armed, so `remote_ui` must not stay stopped for longer (the deploy tool stops and
  starts it in one command). It closes the device before a suspend and opens it again after.
- **Logs**: `/tmp/remote_ui.log` (output of `remote_ui`, moved to `/tmp/remote_ui.log.1` at 512 KB),
  `/tmp/remote-init.log` (supervisor), `/tmp/power_debug.log` (with Debug Logging on),
  `/data/crash.log` (written by the crash handler). When `remote_ui` ends with an error the
  supervisor adds a line to `/tmp/harmony_crash.log` and saves the kernel log as
  `/tmp/last_kmsg.log`; with Debug Logging on both go to `/data` instead. Everything in `/tmp` is
  lost at a reboot (see the flight recorder below).
- **Files in `/data`**: `remote_settings.conf` (the settings, one `key=value` per line: `touch`,
  `physical_nav` (how the remote finds its navigation keys: `0` none, `1` the default keys everywhere, as the former switch, `2` per activity from the Hub), `cap_buttons`, `haptic` (vibration length in ms, `0` off), `touch_sens`, `gyro`, `deep_standby` (`-1` at once,
  `0` never, or 15, 30, 60, 120, 240 minutes), `btn_backlight`, `clean_wake`, `night_start`, `night_end`,
  `timeout`, `brightness`, `no_screen`, `log_level`, `debug_logging`, `confirm_act`, `slot`,
  `language`, `theme`, `prefer_theme_icons`, `snap_rows`, `layout` (`theme`, `list`, `grid`, `carousel`), `order` (`yours`, `used`),
  `clock_format` (`0` 24-hour, `1` 12-hour), `tz`), `remote_rf_config.json` (the config the Hub pushed), `remote_activity_usage.conf` (for
  the Most Used order), `debug_logging.conf` (exists while Debug Logging is on), `themes/<name>/`
  and `assets/custom/` (icons the Hub sent).
- **Update package** (`remote_ui.ota.gz`, built by `build/compile_all.sh remote`): a gzipped tar
  with `remote_ui`, `remote_sync`, `rcS.local`,
  `init.sh`, `remote_watchdog.sh`, `factory_reset.sh`, `safe_reboot.sh` and `themes/`. The same
  build makes `remote_ui-shared.ota.gz` with `remote_ui` and `remote_sync` linked to the shared
  C library (`remote/bin/shared/`, with `-z now`). The Linux 6.18 root file system ships that
  library in `/lib` (`build/build_rootfs6_remote.sh`, which also links BusyBox and dropbear to
  it). The Hub sends the shared package to a remote whose root file system reports that very
  library version (`VERSION_REPORT` `payload[6]`, docs/HARMONY_RF_PROTOCOL.md), and the static
  one to the others. A remote reports it only once it runs a `remote_ui` that knows the byte and
  a root file system with the library: on an older 6.18 root file system, after
  `tools/install_remote_kernel6.py` installs the new one, and the first RF update after that is
  still the static package. The package sent over RF from a release has `remote_ui` and the
  scripts only (`scripts/publish_ota.py`): the shared build saves about 180 KB in `/data` for
  `remote_ui` and as much for `remote_ui.bak`. After an RF
  transfer the remote checks the SHA-256 digest, unpacks to `/tmp/remote_ota_pkg`, checks that
  `remote_ui` is an ELF file and, for a shared-library build, that its loader (`PT_INTERP`)
  exists on this system and that it starts (`remote_ui --check`: it returns before anything
  else, so getting there proves the libraries and, with `-z now`, every symbol), writes every
  file as `<target>.new` next to its target, replaces
  the packaged themes, then renames each file into place and keeps the previous one as
  `<target>.bak`. It then reboots on external power (cradle, USB port or wall charger), and
  restarts `remote_ui` in place on battery. When a shared-library `remote_ui` replaces a static one, that static one stays as
  `/data/remote_ui.static` (a second name of the file, or a copy where no link can be made, which
  later shared-library updates leave alone; installing a static build removes it). When
  `remote_ui.bak` is what runs, because the installed build keeps failing, the backup is the one
  kept. When no static build can be kept (no room, or none is there), the remote refuses the
  shared-library one before it replaces any file, and the Hub sends the static image at the next
  update (docs/API.md). `/data` outlives the root file system (an older
  image booted as `rootfs.sqfs.old`, or put back by `tools/install_remote_kernel6.py`), and
  without the C library no shared-library build starts: `init.sh` and `remote_watchdog.sh` start
  `remote_ui.bak` when `remote_ui` cannot start here (`/lib/ld-uClibc.so.0` missing) or fails 3
  times right after start, and `remote_ui.static` when that one cannot start either or fails
  twice more. `install_remote_kernel6.py` puts the bundle's static `remote_ui` there when the
  remote's `remote_ui` is a shared-library build without one; `deploy_remote.py` (a static
  `remote_ui`), `rollback_remote_kernel6.py` and the factory reset remove it.

---

## Flight Recorder (a Log That Survives a Battery Pull)
`/tmp/remote_ui.log` and the power debug log live in RAM: they are gone after a reboot, a watchdog reset or a
battery pull, which is exactly when a remote that stopped responding needs them. The flight recorder is a small
event log on flash for that case.

- **Turn it on**: `touch /data/flightlog_on` over SSH. **Turn it off**: `rm /data/flightlog_on`. No restart needed.
- **Read it**: `cat /data/remote_flightlog.txt` (the previous file, after 1 MB, is `/data/remote_flightlog.txt.1`).
- Every record is one line, written and `fsync()`ed before `remote_ui` continues, and ends with the state at that
  moment: battery voltage, percentage and power source, screen, running activity, a switch, sync or update in
  progress, RF link and the age of the last Hub frame.
- It costs one small flash write per record (a few hundred a day in normal use), so it is a diagnostic: turn it
  off when you have what you need.

| Record | Written |
|---|---|
| `BOOT` | At every start of `remote_ui`: version, system uptime, and the last record of the previous run |
| `CONFIG` | After `BOOT`: sleep state, deep standby setting, screen timeout |
| `SCREEN_OFF` / `SCREEN_ON` | The display blanks or wakes (`off_s` = how long it was off) |
| `SUSPEND_ENTER` | Right before the kernel is asked to sleep |
| `SUSPEND_RETURN` | After the resume: `slept_ms`, `awake_ms` (time spent going in and coming out), `wakeup_event` (`key`, `alarm`, `touch`, `lowbatt`, `none`), or the error |
| `KLOG` | After every resume: the newest lines the kernel printed since the last one (the board's pin dump is left out) |
| `POWER` | The power source changed (battery, usb, usb_charge, cradle, wall_adapter) |
| `HEARTBEAT` | Every 5 minutes awake, and after a resume |
| `EXIT` / `CRASH` | A clean stop, or a crash signal |

**Reading a halt.** When the remote stopped responding and only pulling the battery brought it back, look at the
`BOOT` record of the next start. `prev=SUSPEND_ENTER ... SUSPEND_DID_NOT_RETURN` means it went into that suspend
and never came out; `prev_t` is when. Any other `prev=` is the last thing it did before it stopped, and the
`HEARTBEAT` records show until when it was still running.

`KLOG` reads the kernel log with "read and clear", so while the recorder is on `dmesg` only shows what was printed
since the last resume.

---

## Note on Busybox `sync`
BusyBox v1.13.4 on both the Hub and the remote lacks the `sync` applet. Never run raw `sync` in scripts. Always use:
```sh
sync 2>/dev/null || /data/remote_sync 2>/dev/null || /data/sync 2>/dev/null || true
```

---

## Frame Timing

`remote_ui` can log how long each screen update takes, to check screens against the 27.8 ms animation frame budget. Over SSH:

```sh
touch /tmp/remote_frame_timing     # start logging, within a second
tail -f /tmp/frame_timing.log
rm /tmp/remote_frame_timing        # stop
```

Each line is `ms screen theme layout render_us present_us flipped decodes scales`:
- `ms`: monotonic time;
- `screen`: what the frame shows (`activities`, `activity`, `devices`, `settings/N`, `menu`, `help`, `sleep`, …);
- `theme`, `layout`: the theme's name and the home layout (`list`, `grid` or `carousel`);
- `render_us`: time to draw the frame;
- `present_us`: time to show it;
- `flipped`: `1` when the frame was shown by page flipping, `0` when it was copied into every framebuffer page;
- `decodes`, `scales`: PNG images decoded, and scaled to a new size, while drawing the frame. Both are 0 once a screen's images are cached.

Each paced transition step logs a `transition` line. Its `render_us` measures composition, and `present_us` includes refresh pacing. The screen that started the transition logs its first step as part of its own `present_us`. Later steps run between input events. Do not add the first step twice. For a drag the screen line includes the cost of preparing the neighbour on the first movement.

The log is in `/tmp`, so it is lost at reboot.

---

## Sleep Behavior & Expected Run Times

The Harmony Elite remote features a **1,300 mAh (3.7V Li-ion, ~4.81 Wh)** battery. In custom firmware (`remote_ui`), sleep is managed via a two-tier hardware power state architecture: **Light Standby** and **Deep Standby**.

### Standby Power States & Wake Triggers

| Standby Tier | Timeout Range | Hardware State | Wake Triggers |
| :--- | :--- | :--- | :--- |
| **Active** | While interacting | Screen ON (PWM 1-5), CPU @ 456 MHz, Clearpad touch active, LIS3DH at the stock 25 Hz with a motion interrupt (no polling) | N/A |
| **Light Standby** | From the blank until deep standby is due (2 s with the default "at once"; for ever with "never" or while the remote is powered) | Screen OFF (`FB_BLANK_POWERDOWN`), Backlight 0, ClearPad touch in its own doze between touches, CPU in WFI, LIS3DH INT1 IRQ active (0 I2C reads) | • **Pickup / Motion** (LIS3DH INT1 hardware IRQ)<br>• **Any Physical Button**<br>• **Touch and the capacitive keys** (when enabled)<br>• **The Hub over RF** (wake request) |
| **Deep Standby** | When the Deep standby setting is due (default: 2 s after the blank), on battery only | Kernel suspend to RAM: processor stopped, the MSP430 keeps the keys and the alarm | • **Any Physical Button** (Power, Activities, Devices, OK, Vol, D-pad, etc.)<br>• **The cradle**<br>• **The hourly MSP430 alarm** (reports, then sleeps again) |

Deep standby is the kernel's suspend to RAM, on battery only. The **Deep standby** setting picks
when it starts after the screen blanks: **at once** (the default since 2026-11, as the stock
firmware does: 2 s after the blank, the time for a key release and its acknowledgement), 15, 30,
60, 120 or 240 minutes, or never. In suspend only a physical button, the cradle and the hourly
MSP430 alarm wake the remote; RF wake requests from the Hub do not reach it. After an alarm wake
the remote stays up until it has linked and reported its battery (at most 8 s), then suspends
again, so a sleeping remote reports once an hour. **Powered (cradle, USB or charging) it never
suspends**: the Hub can wake it, push config and update it over RF at any time.

**A held key keeps the remote awake.** While a hard key or a capacitive key is down (the kernel's
key state, `EVIOCGKEY`), the screen does not blank at the idle timeout and no suspend starts, also
not from a Hub sleep request or `SIGUSR2`; the timeout counts from the release. A key down for more
than 5 minutes no longer counts, so a key pressed in a sofa cushion does not empty the battery. A
finger that holds a swipe's key or a screen button counts too, for at most a minute.

`CLOCK_MONOTONIC` stops during suspend and the remote's kernel (2.6.37) has no `CLOCK_BOOTTIME`,
so `remote_ui` measures each suspend on the wall clock (restored from the MSP430 RTC on resume)
and adds it in `get_boot_ms()`. The battery's timing (rested reading, slow drop, reports) and the
time since the screen blanked use that clock. After a resume the battery samples start fresh,
the first reading counts as rested when the suspend lasted 30 s or more (the cell rested all that
time), and a battery report is requested, for an alarm wake and a button wake alike.

A physical button pressed while the screen is off, in light standby or as the key that ends a
suspend, is sent to the Hub first: `remote_ui` re-syncs the radio, sends the key and only then
unblanks the display and draws the first frame. A release that is already waiting goes out before
the unblank as well. Touches and the capacitive keys only wake the screen.

> [!NOTE]
> In light standby a touch on the glass wakes the screen when touch is enabled in Settings (that touch is not acted on, up to its lift). A suspended remote (deep standby) does not wake on touch: the kernel's `clearpad` driver masks the touch interrupt at a suspend and unmasks it at the resume. `remote_ui` never writes to the touch controller.

### Power Optimizations & Measured Run Times

Live hardware telemetry was captured via battery ADC moving-average tracking (`/sys/bus/i2c/devices/1-0048/tps6507x-juniper/vbat`, the same file on the stock and the 6.18 kernel):

| Firmware State | Hourly Battery Drain | Standby Current | Projected Standby Run Time | Measured Improvement |
| :--- | :---: | :---: | :---: | :---: |
| **Baseline (Unpatched)** | **7.8% / hour** | ~101 mA | **~12.8 hours** | Baseline (`FB_BLANK_NORMAL` failed with `EINVAL`, LCD DMA active) |
| **Stage 1 (LCD Controller Shutdown)** | **2.5% / hour** | ~32.5 mA | **~40.0 hours (1.7 days)** | **3.1x longer** (Verified: 13% drop across 5h 08m uninterrupted sleep) |
| **Stage 2 (Clearpad Sleep + Deep Standby; measured with the touch sleep writes, since removed)** | **~1.31% / hour** | **~17.0 mA** | **~76.5 hours (~3.2 days)** | **~6.0x longer** (>30m gyro suspended, 30s select loop, touch matrix off) |

### Key Power Mechanisms in `remote_ui`
1. **`FB_BLANK_POWERDOWN` (4)**: The TI DaVinci DM365 framebuffer driver rejects standard `FB_BLANK_NORMAL` (1) with `EINVAL`. Calling `ioctl(fb_fd, FBIOBLANK, 4)` completely powers down the DaVinci LCD raster controller and halts DDR memory DMA transfers.
2. **Touch controller left to its kernel driver**: `remote_ui` no longer writes to the Synaptics ClearPad over raw I2C (`/dev/i2c-1`, address `0x20`). The stock firmware never does. The kernel's `clearpad` driver owns the controller: at a suspend it masks the touch interrupt, at the resume it reads the controller once and unmasks it. Nobody puts the controller into its sleep mode, on stock either; it dozes by itself between touches. The raw writes (sensor sleep before each suspend) only ran on remotes where `/dev/i2c-1` had been created by hand, so remotes behaved differently. On those remotes the controller now stays in its doze during a suspend, so deep standby may draw slightly more (not measured). The Stage 2 figures above were measured with the writes.
3. **Hardware Interrupt-Driven Motion Wake (LIS3DH INT1)**:
   - Configures LIS3DH hardware motion threshold (`int1_threshold=5`, `int1_duration=1`).
   - Motion assertions trigger Linux GPIO IRQ 108 directly on `/dev/input/event1`.
   - The main loop watches `/dev/input/event1` next to the buttons whenever the screen is off, Tilt / Pickup Wake is on and the remote runs on battery (on the cradle, on USB or while charging, motion does not wake it).
   - Eliminates 100% of I2C bus traffic while stationary (0 I2C reads/hour, saving ~4.0 mA).
4. **No processor frequency change**: `remote_ui` used to drop the processor to 96 MHz while the screen was off and go back to 456 MHz at the wake. It no longer does. The stock kernel's I2C driver puts its controller in reset on every frequency change without waiting for a running transfer, on the bus shared by the keypad controller, the PMIC, the touch controller and the accelerometer; two remotes stopped dead at the first blank after a wake from suspend, until their battery was pulled. The stock firmware never changes the frequency. The standby figures in this section were measured with the 96 MHz step, so a remote that stays awake with the screen off (deep standby later than "at once", or never) now draws more than they say; asleep it draws the same.
5. **Event Loop & Watcher Throttling**: The main `select()` event loop timeout is 100 ms with the screen on, 2 s with the screen off, and 30 s once deep standby is due on battery (the remote then normally suspends). The background `power_manager` thread wakes every 0.2 to 0.5 s, with the screen on or off, and the battery voltage is read at most once a second.

---

## Status Bar

Settings > POWER > Battery display selects **Icon** (default) or **Percent**. The modes
are mutually exclusive and use the same 21-pixel slot in the status bar, leaving the clock
and connection warnings unchanged. Compact percentage digits use the charging/low-battery
color of the icon. The choice is saved locally in `battery_display` (0 or 1); it does not
change the battery estimate, sampling schedule or RF protocol.

## Physical Button Navigation

The remote can be operated **100% via physical buttons**, allowing full control without touching the screen (e.g. if the touchscreen is disabled, broken, or when navigating blindly).

### Capacitive Fixed Buttons (Directly Below LCD)
- **Left Button (`KEY_FAVORITES`, code 364)**: Jumps immediately to the **ACTIVITIES** view.
- **Right Button (`KEY_HOME`, code 102)**: Opens **DEVICES** by default in Harmony-NG and **ACTIVITIES** by default in Original. Change the destination in **Settings → Touch → Devices key** (**Home key** on the Ultimate and Touch, where the key is a house).
*These buttons never transmit over RF to the Hub; they exclusively control UI navigation.*

### Navigation keys, per activity
Six screen actions can each be given a physical key: **Up**, **Down**, **Left** (the previous page), **Right** (the next page), **Select** and **Back**. They are set per activity, and for Off (no activity running), in the button map of the web app (**Settings**, **Remotes**, **Button map**, section **Navigation keys**; `navKeys` of the activity in the remote map, docs/API.md 7.6). Any hard key of the remote can do one, the D-pad and OK included; Off and the two capacitive keys under the screen cannot. A key with an action drives the screen while that activity runs (in Off, while none runs) and never reaches the Hub there; in every other activity it is a key like the others. An activity without navigation keys sends all its keys to the Hub. With any navigation key set, the home layout is the list.

**Without the touchscreen** (`touch=0`) every activity and Off need all six: the button map shows what is missing and does not save until it is set, and **Use the default keys** fills the empty ones with the keys below. A remote that still finds an action without a key there (a map saved elsewhere) uses the key below for it, unless another action has that key. The same applies in the **SETTINGS** and **PAIRING** views with touch on, where `Back` (`KEY_BACK`) also goes back when no action has it. The Harmony Ultimate (2013) and Touch have none of the keys below: give their activities other keys, such as the D-pad, OK and Back.

The default keys are the ones of the former **Physical Button Nav** switch, the rocker and the home control keys around the D-pad:

| Action | Default key | Linux Input Code | What it does |
| :--- | :--- | :---: | :--- |
| **Up** | Rocker Up (Dimmer +) | `78` (`KEY_KPPLUS`) | Cursor Up / Previous card or item (held: repeats) |
| **Down** | Rocker Down (Dimmer -) | `74` (`KEY_KPMINUS`) | Cursor Down / Next card or item (held: repeats) |
| **Select** | Light 1 (top bulb key) | `148` (`KEY_PROG1`) | Select / Execute; confirms a pending switch, power off or key |
| **Left** | Plug 1 (top plug key) | `149` (`KEY_PROG2`) | Previous page; inside a Settings page or a device, one level up; cancels a confirmation |
| **Back** | Light 2 (bottom bulb key) | `202` (`KEY_PROG3`) | Back, as the Back key does with touch off (`ui_go_back()`); on the activity list, Settings; cancels a confirmation |
| **Right** | Plug 2 (bottom plug key) | `203` (`KEY_PROG4`) | Next page (activity screen, its number pad, devices; from the gesture screen, the number pad); cancels a confirmation |

At the Hub these keys are `RockerUp`, `RockerDown` and `Ha1` to `Ha4` (Light 1, Plug 1, Light 2, Plug 2; a Companion sends its Light 2 as `Ha2` and its Plug 1 as `Ha3`) of the activity's key map. The remote's own texts call `Ha1` to `Ha4` Light On, Light Off, Plug On and Plug Off. The stock config migration (`tools/migrate_hub_configs.py`) binds them from the stock keys `HomeControlPlus`, `HomeControlMinus` and `HomeControl1` to `HomeControl4`, with their hold and double press.

**From the Physical Button Nav switch.** The switch (remote Settings, TOUCH, and `physicalNavEnabled` of the remote settings) is gone. At its first start the Hub gives every activity and Off of a slot that had it on the default keys, and drops it from the settings (`rf_migrate_physical_nav()`). An older client that still sends `physicalNavEnabled: true`, or an older remote that reports the switch on, does the same for a slot whose map has no navigation keys yet; nothing else of the old switch is kept. A remote whose `remote_settings.conf` says `physical_nav=1` keeps the default keys in every activity until the Hub sends it the keys (`SETTINGS_PUSH` byte 23, docs/HARMONY_RF_PROTOCOL.md). A remote whose software predates navigation keys gets none: every key goes to the Hub until it is updated. One change for someone who had the switch on: Plug On used to do what Light Off does (the previous page); it is now Back. A backup made before this change holds the button maps without `navKeys`, and the switch is gone from the settings: after restoring one, set the navigation keys again in the button map (with the touchscreen off the remote's fallback keys still drive the screen; with it on, the keys go to the Hub until then). A new activity starts without navigation keys: give it some in the button map if the others have them.

**The confirm prompt.** A switch (or power off) that waits for its confirmation names the key that confirms it when a key started it: "Press Light On to confirm" with the default keys, "Press OK to confirm" with OK as Select. Started by a tap, it asks for another tap: "Tap again to confirm". The D-pad OK confirms only where it is the Select key.

---

## Device Browser & Physical Button Control

Every device configured on the Hub can be controlled directly, without starting an activity:

- **Physical navigation keys (Harmony-NG interface)**: the screen has no navigation dock; the keys below the display navigate:
  1. `Activities` key: the activity list. Holding it for 0.8 s opens the menu.
  2. `Devices` key: the Hub Device Browser, listing all devices configured on the Hub. Pressing it inside a device returns to the list.
  3. `Off` key: powers off the current activity.
  4. Tapping the running activity on the activity list opens it. A long press on it (held 0.8 s) asks to restart it (#534): the row says "Tap again to restart", and a tap on it (or `OK`) within 4 s has the Hub run its start sequence again (its discrete power ons, inputs and steps) without its stop and without a switch (`docs/API.md` 4.3b; `RF_ACT_REQ_RESTART` of `RF_MSG_ACTIVITY_REQUEST`); the remote shows "Restarting activity" and opens the activity's first page. An older Hub does nothing on it. `OK` on the running activity in the list (the keys driving the screen) opens its screen buttons, as does starting an activity. A right-to-left swipe on the activity list opens the running activity's screen buttons too (or the Device Browser when powered off), except in the **Carousel** layout with more than one activity, where sideways swipes page between activity cards (tap a card to open/start it). An activity without screen buttons shows a card with its icon, name and devices. An activity set to open on its number pad or its favourites (`startPage`, item 5) opens there instead when it starts and on a tap in the list; the swipe from the activity list still opens its screen buttons.
  5. **Number pad**: a right-to-left swipe advances along the primary pages shown by the status-bar dots (`activities` → running activity's commands → number pad → favourites → Device Browser → Settings, or `activities` → Device Browser → Settings when powered off, and `Not Paired` → Settings when unpaired); from a device's own commands or Settings subpages it stays inside that page. A left-to-right swipe goes back along the same pages, one at a time (`ui_go_back()`, which `Back` uses too where it drives the screen); from a device's own commands or a Settings subpage it goes up one level. Dots in the middle of the status bar show the primary pages in that chain, the one shown filled, as the stock remote shows its activity pages (see **Status bar**). While touch is on, `Back` goes to the Hub as on the activity screen, unless it is the activity's Back navigation key; with touch off it returns, as `Prev Tab` does. With the bottom keys driving the screen, `Next Tab` goes from the activity's screen to the pad and then to the Device Browser, `Prev Tab` goes back the same way (the Device Browser, the pad, the activity's screen), the rocker moves the selection and `OK` presses the key. The twelve keys (`1` to `9`, `-`, `0`, `Enter`) are the number keys of the Companion: a tap sends one press and one release of `Number1` to `Number9`, `NumberPlus`, `Number0` or `NumberEnter` (`RF_MSG_BUTTON_PRESS`, codes `0x1E` to `0x28` and `0x56`), and the Hub sends what the running activity's key map binds to that key. A key bound to Help acts on the remote as the same hard key would (the Help screen); one bound to start or stop an activity does too (asking first when the key has `confirm`) when Off / Idle binds it the same way and no activity or layer binds it otherwise (`rf_button_list.c`). Bound in some activities only, as the editor does, it goes to the Hub, which starts or stops the activity from the raw key, without the question; binding it in Off / Idle keeps the start from Off, and the question when the key has `confirm`. The web UI edits them per activity in its **Number pad** section, below the remote's drawing, where **Auto-Map Number Keys** (legacy UI, under Presets & Auto-Mapping) or **Map automatically** (new UI) binds them to a device's commands named `0` to `9`, `Enter` and `Dash` (or `Number5`, `Num5`, `Digit5`...; for the dash key also `-`, `.` or `*`, for Enter `#` or `ENT`, the names of a migrated stock config). From this release on the stock config migration (`tools/migrate_hub_configs.py`) binds these keys per activity from the stock remote's own number pad, so the pad of a remote migrated then works without either; only the keys the stock pad had are bound (an activity without Enter there has none here). A Hub migrated before keeps its digits as screen buttons: the automatic mapping binds the pad then. On a touchscreen remote the number keys are bound per activity only: the pad is hidden in Off / Idle. The pad is always there while an activity runs: a key the activity does not bind does nothing. It stays up when the Hub reports the same activity again (a wake, a query reply); a switch to another activity ends on that activity's screen, and a stop goes home, also when the report comes during a config sync or an update. An activity can open on its pad or on its favourites instead of its commands, as the stock Elite opened a Watch TV activity on its favourite channels: **Opens on** (**Commands**, **Number pad** or **Favourites**) in the **Number pad** section of the web UI (both UIs; `startPage` of the activity in the remote map, `"numpad"` or `"favorites"`, bits 3..4 of `RF_MSG_ACT_FLAGS`, `RF_ACT_START_NUMPAD` and `RF_ACT_START_FAVORITES`; a map saved before it may say `"numpadFirst": true`, read as the pad). The remote then lands on that page after a switch to that activity (started on this remote, by a key, or by the Hub for another remote or the app), when the Hub reports it as already running at the remote's start, and on a tap on it in the activity list. The pages keep their order: a left-to-right swipe goes back from the favourites to the pad and from the pad to the commands, and a later report of the same activity leaves the user on the page they went to. A switch that the progress bar ends before the Hub reported it (an older Hub) ends on the commands. A page that is off opens the commands instead: the pad while it is off (the activity's own switch or the remote's **Number Pad** setting), the favourites while they are off or the activity has none. A remote whose software predates the option ignores it and opens the commands. The stock config migration sets it for an activity the stock remote opened on its favourite channels or number pad (`docs/FIRST_INSTALL_HUB.md`).
  6. **Gesture screen**: as on the stock Elite, a handle below the last row of the running activity's screen (a small upward chevron) pulls it up: tap it, or swipe up from it (`remote_ui_gestures.c`). The handle at its top (a downward chevron) pulls it down again: tap it, or swipe down from it. With the bottom keys driving the screen, `Prev Tab` goes back to the activity's screen and `Next Tab` on to the number pad; while touch is on, `Back` goes to the Hub as on the activity screen. Anywhere below the top handle, a swipe up, down, left or right, or a tap, is a key of the activity's key map: `SwipeUp`, `SwipeDown`, `SwipeLeft`, `SwipeRight` and `Tap` (`RF_MSG_BUTTON_PRESS`, codes `0x0FF6` to `0x0FFA`, the stock remote's names). Nothing on that area looks like a key, as on the stock remote: "Swipe or tap anywhere" above the stock drawing of a hand swiping (`gesture/gesturehand.png` of the stock assets; the themes replace it with a 96 px hand icon, drawn at that size; a remote without either gets a small drawing of the gestures), a translucent disc of the accent colour under the finger, and a large chevron in the accent colour for the swipe recognised. A swipe counts once the finger went 60 px (72 with Touch Sensitivity Low, 44 with High), along the axis it went furthest: its key goes down then, before the finger lifts, and up when the finger lifts. The stock remote recognises a swipe at the same distance but sends nothing then: its press goes out at the lift, or after the finger stayed 700 ms as the gesture's hold (its hold action when it has one, else its own action held); so a quick swipe goes out earlier here, and a gesture whose stock hold did something else repeats its own command here when the finger stays (holds get their own action with roadmap 2.5). A finger that stays on the screen after a swipe holds the key, so the Hub repeats the command (volume) until it lifts, as a held hard key: while it does the screen stays on and the remote does not suspend (for at most a minute), and a lift with the screen off still releases the key. One touch is one key, whatever the finger does after; the touch that wakes the screen sends nothing. A tap is a press and a release at once. A key bound to Help acts on the remote as the same hard key would; one bound to start or stop an activity does too only when Off / Idle binds it the same way and no activity or layer binds it otherwise (`rf_button_list.c`). Bound per activity, as the editor binds the gestures, it goes to the Hub, which maps it per activity and starts or stops the activity itself, without the question; bound in Off / Idle, it keeps the start from Off, and the question when the key has `confirm`. The screen is there while an activity runs and touch is on (the handle is hidden otherwise); a key the activity does not bind does nothing. It follows the Hub as the number pad does: it stays up when the Hub reports the same activity again, a switch to another activity ends on that activity's screen and a stop goes home, also during a config sync or an update. A swipe held when the Hub switches the activity is still released when the finger lifts. The remote reports the screen in its version report (`RF_CAP_GESTURES`, bit `0x02` of its second capability byte); `GET /api/rf/status` shows it as the slot's `gestures`. The legacy web UI edits the five keys per activity in its **Gestures** section, below the number pad; they are bound per activity only, so the section is hidden in Off / Idle. For a remote whose software reported no gesture screen it shows a note to update the remote instead of the keys (a slot with no remote yet shows the keys). The new web UI has no such section. The stock config migration (`tools/migrate_hub_configs.py`) imports the five gestures per activity from the stock remote's gesture pad, including `ButtonLongPressAction` (`longPress`) and `ButtonDoublePressAction` (`doublePress`).
- **[Original theme](ORIGINAL_INTERFACE.md)** — Swipe left from Activities to open the running activity’s commands, then left again for its number pad if enabled. Swipe right to go back. When no activity is running, swiping left keeps you on Activities. The left footer button toggles between Devices and Activities. The right footer menu includes Settings and, when enabled, Favourites.
- **Held screen buttons & long/double press**: Holding an on-screen button or favourite for >= 150 ms (`RF_CAP_LONG_PRESS`) sends `RF_CMD_FLAG_PRESS`, `RF_CMD_FLAG_HOLD` every 300 ms, and `RF_CMD_FLAG_RELEASE` on lift; keys with `longPress` or `doublePress` bindings in the Hub's key map are disambiguated by the Hub (`key_disambig.h`), and Hub-side keys stay off the remote's local trigger table so short/long/double actions route consistently. Opt-in `keyAckEnabled` adds `RF_FLAG_ACK_REQ` + 1 retry on RF key frames.
- **Activity changed elsewhere** (web UI, app, automation, another remote): on the activity list or an activity's screen the remote shows the switch and then the new activity's screen (the list after a power off). In Settings, pairing or the Device Browser it keeps the page the user is on and draws no progress bar over it; the new activity is there when the user goes back. A switch started on the remote itself always ends on its target screen.
- **Favourites**: an activity with favourites on (`favoritesEnabled` of the activity in the remote map, set in the web UI) has a grid of up to 48 favourite commands, three to a row, after its number pad: a right-to-left swipe from the number pad (or from the activity's screen when the pad is off) opens it, `Next Tab` too. A tap sends the favourite's command (`RF_MSG_DEVICE_CMD_REQUEST` with the favourite flag); with `favoritesIconOnly` the grid shows the icons without labels. The grid follows the Hub as the number pad does. The Hub sends favourites only to a remote whose software reports them (`RF_CAP_ACT_UI_OPTS`), and after the on-screen buttons of every activity: the button list holds 255 entries, and favourites that do not fit are left out (the Hub logs how many).
- In the **status bar**, the gear opens the menu and the signal bars beside it open the RF panel. The page title stays centred on the screen. The battery and clock sit on the right, with USB, timer and update icons below them when needed. The short stroke under the title follows a swipe and stretches towards the next dot. Drag back to reverse it. Activities, Devices and Settings have distinct titles. A running activity shows its name on the command, number pad, gesture and favourites screens. An overview with no commands uses the Activity heading and puts the full name below the icon. Long titles step down in size, then end in an ellipsis if needed.
- **Sleep Timer**: a screen button or a key bound to the Hub's sleep timer (`{"action": "sleep_timer"}`, docs/API.md 4.4a) opens it while an activity runs. It shows "Not set" or the minutes left, the durations 15 min to 4 h as a grid, and `Cancel timer` while a timer runs. Tap a button, or move with the D-pad and press `OK`; the Hub confirms the new state, shown for 1.5 s, then the activity screen. The back button at the left of the title, a swipe to the right, `Back`, `Activities` or `Devices` closes it, back to the view it opened over. If someone switched the Hub to another activity while the screen was open, a pick is refused with "The activity changed" rather than timing the other activity. When the timer runs out the Hub powers off the activity, as the `Off` key does. While a timer runs, whoever set it (this remote, the web UI, MQTT), a stopwatch appears below the battery and clock.
- **Help** opens on a list of single fixes: for each device of the running activity "Switch on" and its input, with what the Hub knows ("already on", "on HDMI 1", "state unknown"). A fix that is not needed is dimmed and can still be picked. Move with the D-pad or the rocker, turn the page with left and right, pick with `OK` or a tap; the row says whether it was sent. When the Hub does not say so, no other fix can be picked until the list with the new state is there. The list closes when the screen goes off, so the key that lights it again goes to the activity, and after 30 s without a key. The first row, **Everything**, re-sends the running activity's commands except power toggles, then asks "Is it on?" for each device whose only power command is a toggle and whose state the Hub does not know (a device with a state source that shows it on or off is handled without a question, `docs/API.md` 4.11); `No` sends the toggle. Answer by tapping `Yes` or `No`, or with the D-pad and `OK`; `Back`, `Activities` or `Devices` closes Help. A summary shows for 3 s, then the activity screen. With a Hub that has no list (an older version), Help starts with Everything by itself after about 2 s; when a newer Hub could not make its list, Everything is the only row and waits to be picked.
- **Switch screen**: while an activity starts or stops it shows the step the Hub is at, with the device, the command and the result (sent, received by the device, confirmed by its state, skipped, failed). A step that failed stays in sight in red and is named again when the switch is over. A step that asks what to do is answered in an app. With an older Hub the screen shows an estimate of the time left.
- **RF link indicator**: four bars show the link to the Hub over the last 30 s, from the share of CC2544 link reports that say "established" and the share of the remote's sync queries (every 800 ms while the screen is on) that the Hub answers within 1 s; the lower share sets the bars (≥ 90 % four, ≥ 70 % three, ≥ 40 % two, otherwise one amber bar). Crossed red bars and `No Hub` appear when the link has been lost for 6 s. An amber exclamation mark and `Hub?` appear when the link is up in at least 90 % of reports but the Hub has answered none of the last 10 s of queries. Tapping the indicator opens a panel with both shares and the time since the last frame from the Hub; any tap or key closes it. A small dot right of the bars, centred on them, is the send light, like the LED of Logitech's remotes (tapping it opens the RF panel too; the page title keeps clear of its place). It lights green (a light green on dark and coloured status bars, a dark green on Light's white one) while the remote sends a command (a key or a screen button): until the Hub acknowledges the key frame when `keyAckEnabled` is on, while a key is held, and for at least 40 ms. With `keyAckEnabled` on, a key frame whose retry is not acknowledged either turns the dot red for 300 ms. Screen buttons and held-key repeats get no acknowledgement from the Hub, so they never turn it red.
- **Docking**: putting the remote on the dock or plugging in USB wakes the screen and shows a full-screen `Charging` page with the battery level for 4 s; any key or tap closes it. While charging, the status bar battery fills teal.
- **Off while off** (#534): with no activity running, the Off key (or any key or button bound to the power off) shows "Press again to resend Off" for 4 s; a second press, or `OK`, within 4 s sends the stop to the Hub with the re-send flag (`RF_ACT_REQ_RESEND_OFF`; "Sending power off again"), which sends the discrete power offs of the activities' devices again, so a missed infrared power off can be retried (`docs/API.md` 4.4). It is no switch: no progress screen. It used to show "Already Powered Off" and send nothing.
- **First start**: after the update, a card names the Activities, Devices and Off keys once; any key or tap dismisses it.
- **Hub Device Browser**: Selecting a device lists all of its commands (6 per page) for touch execution, below the device's name. A remote that reports `RF_CAP9_DEVICE_ICONS` draws an entry's icon (its own, else its command's), centres the icon alone with **Icon only**, and asks first with **Confirm** (`RF_MSG_DEVICE_CMD_ICONS`, docs/HARMONY_RF_PROTOCOL.md); an entry without Confirm still repeats while held. It keeps them in its config file as `devices[].command_icons`, a list of `[cmd_idx, icon_id, flags]`; a file saved before has no such key and loads as before.
- **Home Assistant devices**: the devices exported to the Hub ([HOME_ASSISTANT.md](HOME_ASSISTANT.md)) are under the **Home Assistant** row of the Device Browser, in groups by type (Light, Cover...) or by area. The last row of the groups, **Group by area** or **Group by type**, switches between the two; the remote keeps the choice over a restart. On a device's page a button or a switch sends on a tap. The sliders come first, unless the device has an on-screen button list of its own in the web app (Settings > Remotes): then the page keeps that list's order. A slider shows its value, in percent left of the track: drag sideways anywhere on it and the value goes out when the finger lifts, while a tap on it does nothing. The 40 pixels at the left edge stay the swipe that goes back (the track starts after them, so the knob is never there), and one drag raises a volume by at most 30 %. A light's white and colour are sliders too, drawn as a band of the colours they can take: left of the first stands its temperature in kelvin, or its name while the light shows a colour, and left of the second **RGB**. The knob is on the one the light shows now, and dragging on the other switches to it. A thermostat's target has a **-** and a **+** with the temperature between them, and the room's under it: each press is one step, and the remote sends the target a second after the last press. A tap on a select opens the list of its options. With the keys, `OK` raises a slider by 25 % (a volume by 5 %), goes to the next of twelve colours, raises a thermostat's target by one step or takes a select's next option. **Confirm**, icons and **Icon only** work as on any device's page, but a slider or a select has no icon. While Home Assistant is not connected the rows are grey and nothing is sent; the icon of a device that is off is grey. The icons of the **Home Assistant** row and of each type are chosen in the web app, under a remote's settings (**Home Assistant icons (all remotes)**), and are the same on every remote; a device's own icon goes before its type's.
- **Physical Button Control in Device Browser**: When viewing any device in the Hub Device Browser, physical remote button presses (Volume, Mute, D-pad, Play/Pause, Channel, etc.) automatically transmit the target device ID to the Hub.
- **Hub Mapping & Auto-Fallback**:
  - The button map in the web app (**Settings**, **Remotes**, **Button map**) has a **Mapping scope** (**Activity**, **Device** or **Key layer**; `Per Activity` and `Per Device (Device Browser)` in the legacy web UI) to configure custom physical button actions per device.
  - If a physical button is not explicitly mapped for a device, the Hub automatically matches standard button names (e.g. `VolumeUp`, `Mute`, `Play`, `DirectionUp`, `Select`) against available device commands in `devices.json`.
  - The home control keys (`Ha1` to `Ha4` and the rocker) keep working on a device's page: one the page has no entry for, and the device no command of that name, does what it does outside the Device Browser. The page's own entry comes first and is sent as it is stored, so it can hold another device's command (the short press of any other key always goes to the page's device); **None** in the button map stores one that keeps the key quiet there. A key with **Confirm** in the activity's mapping does nothing on a device's page, since the remote asks there only for the page's own keys.
  - Outside the Device Browser a key uses the running activity's mapping. A key that activity does not map (or any key while nothing runs) uses the map's `-1` (all off) entry, then a `default` entry, then the map's only activity when it has exactly one. With several activities and none of those entries, the key does nothing: with everything off, a map without a `-1` entry sends nothing for ordinary hard keys, and an activity key of a Companion or Smart Control (`WatchTVActivity`, `MusicActivity`, `MovieActivity`) bound in one activity's entry starts nothing from Off or from the other activities. `Off` (`PowerOffActivity`) always works, and the activity and Off keys of a touchscreen remote are not affected. Keys that must work in every activity and with everything off (Companion activity keys, volume) belong under **Off / Idle (Default)** in the button map (`-1`). The "only activity" counts the non-empty entries in the map, not the activities on the Hub.
- **Shortened Device IDs**: Device IDs are automatically migrated and shortened (`"1"`, `"2"`, ...) across all config files, freeing RF payload space for longer device names. Names longer than the list chunk holds arrive in `RF_MSG_NAME_TAIL_CHUNK` frames, up to 39 UTF-8 bytes (whole code points).
- To go **back**, tap the device heading, swipe left to right or use the Back or Prev Tab key. Returning from commands restores the previous list position. At the root device list, going back goes to the page before it in the status bar's dots: the favourites, else the number pad, else the running activity's commands; the activity list when none is running.

---

## Complete Remote Settings Menu Reference

The remote's settings menu has six categories (`payload/source/remote/remote_ui_settings.c`):

```
[SETTINGS]
  ├── 1. Preferences   --> Switch activity, language, sync with Hub, activity order, number pad
  ├── 2. Display       --> Brightness, timeout, key lights, text size, home layout, theme
  ├── 3. Controls      --> Touchscreen, touch keys, sensitivity, key navigation, vibration, Devices key (Home key on the Ultimate and Touch)
  ├── 4. Power         --> Raise to wake, Clean Wake, deep standby, battery level, battery display, suspend
  ├── 5. System        --> Hub pairing, debug log, clock, learn infrared, restart, factory reset
  └── 6. Updates       --> Install from Hub, check for updates
```

Tap the page heading, swipe left to right or press Back to return to the categories. The Theme subpage returns to Display. From the categories the same goes back to the Device Browser, the page before Settings. A change made on the remote is sent to the Hub as a settings backup while the RF link is up (`RF_MSG_REMOTE_CONFIG_BACKUP`, kept in `/data/harmony/remote_slot<slot>_config.json`).

### 1. Preferences
- **`Confirm Switch`**: `[ PROMPT ]` or `[ INSTANT ]`. With `PROMPT`, a tap on the activity list asks for confirmation first ("Tap again to confirm"; started with the Select navigation key, "Press <key> to confirm" for 3 s); a second tap, or the Select key, within 4 s starts the switch. Keys no longer follow this setting (they did before this release): a hard key, number pad key, gesture, on-screen button or favourite asks only when it has `"confirm": true` in the remote map (set per key in the web UI, for an activity, the fallback `-1` that covers every activity not binding the key itself, or a device page; `RF_MSG_CONFIRM_KEY`, `RF_MSG_BUTTON_ICON`, `RF_MSG_DEVICE_CMD_ICONS`). It then shows "Press again to confirm" for 4 s, and a second press, or `OK`, within 4 s acts. On a device page `OK` (KEY_PROG1, the D-pad `OK` or `Enter`), or the activity's Select navigation key, confirms whatever the navigation keys and touch, and that press does not go to the Hub; moving the selection, sending another entry (tap, hold or key) or leaving the page first drops the question, so `OK` then sends nothing that asked; elsewhere only the Select navigation key confirms (see above), and `OK` without a role goes to the Hub as its key. A start or stop key that should ask needs that flag, also on a remote that had Confirm Switch on.
- **`Language`**: English, Deutsch, Francais, Nederlands, Espanol, Italiano, עברית. Hebrew requires an updated Hub too; install the remote text support once over USB (`remote/deploy_remote.py`). The static
  `remote_bidi_v1` helper and `remote_fonts_v1.bin` font asset stay in `/data` and are excluded
  from remote OTA archives. Re-run USB deployment to update these versioned assets. If they are
  absent, invalid or incompatible, menus fall back to English without overwriting the saved
  language; unsupported label characters show `?`. Restart after installing the assets.
  Device names and activity screen-button labels support UTF-8; device command rows remain
  ASCII-only. Hebrew niqqud and Arabic shaping are not supported.
- **`Sync Config from Hub`**: shows the config version (`[NEW]` when the Hub has a newer one) and asks the Hub for a full config push.
- **`Activity Order`**: `[ YOURS ]` (the Hub's order) or `[ MOST USED ]`.
- **`Number Pad`**: `[ ON ]` (default) or `[ OFF ]`: the number pad of every activity (an activity can also turn its own off in the web UI, `numpadDisabled`). Kept by the Hub as `numpadEnabled` of the remote settings.
- **`Row Height`**: `[ NORMAL ]`, `[ LARGE ]` (8 px more) or `[ X-LARGE ]` (16 px more), for the rows of the command and device lists and the screen buttons of an activity, on top of the height Text size gives them. With `[ LARGE ]` or `[ X-LARGE ]`, a favourite or a screen button of a third of the width is a tile at least as tall as it is wide, with a larger icon, and the icons of the device list and of a device's page grow with the row, less next to a long name (neither in the Original themes). Fewer rows then fit on a page. A local key of the remote (`row_size` in `/data/remote_settings.conf`): the Hub does not keep or push it.

### 2. Display
- **`Display Brightness`**: `[ LVL 1 ]` to `[ LVL 5 ]`. Adjusts LCD backlight PWM duty cycle.
- **`Display Timeout`**: `[ 10s ]`, `[ 15s ]`, `[ 30s ]`, `[ 60s ]`, `[ 120s ]`. Screen idle blanking timer. The Hub can set any value from 5 to 600 s.
- **Fades**: the screen fades up from black at a wake and down to black at the idle blank. At a wake the backlight stays at 0 until the first frame has been shown (and a panel powered up again has settled, 130 ms from the start of the unblank, which the 6.18 panel driver waits out itself), then rises over 120 ms, from the lowest level on; at the idle blank it falls over 500 ms first. A touch or a key during the fade down keeps the screen on (the touch only does that) and brings it back to its level. Other blanks (a forced suspend, Settings, the Hub) are immediate. The level follows the square of the time, so the fade looks even to the eye.
- **`Button Backlight`**: `[ OFF ]`, `[ ON ]`, `[ NIGHT ]`.
  - `OFF`: Keypad white LEDs disabled.
  - `ON`: Keypad LEDs illuminated while screen is awake.
  - `NIGHT`: Keypad LEDs follow **Night starts** and **Night ends** under **Display → Theme**.
- **`Text size`**: `[ NORMAL ]`, `[ LARGE ]` or `[ X-LARGE ]`, for the text of the whole UI. A theme with its own large fonts uses them; otherwise (Classic) the remote scales its font. Kept by the Hub as `fontSize` (`normal`, `large`, `xlarge`) of the remote settings. A Hub without this release leaves the remote's own Font Size and Number Pad as they are.
- **`Home Layout`**: `[ THEME ]` (the theme's layout), `[ LIST ]`, `[ GRID ]` or `[ CAROUSEL ]` (one activity per page, dragged sideways — with two or more activities, sideways swipes page between activity cards rather than opening commands; tap a card to open or start it). Shows `[ LIST ]` while the button map has navigation keys.
- **`Clean Wake`**: `[ OFF ]` (default) or `[ ON ]`. Whether the panel stays powered while the screen is off; takes effect from the next blank.
  - `OFF`: the blank switches off the backlight and powers the panel down (`FB_BLANK_POWERDOWN`), the lowest draw while the screen is off ([REMOTE_BATTERY_OPTIMIZATION.md](REMOTE_BATTERY_OPTIMIZATION.md)). At the wake the kernel initialises the panel again; it shows white until it has settled and the first frame is scanned out, so the backlight stays dark through that and fades up after it (earlier builds lit it at once: a white flash at every wake).
  - `ON`: the blank switches off the backlight only. The wake is clean, but the display controller keeps running while the screen is off, until a deep standby suspends the remote. With Deep Standby `[ AT ONCE ]` on battery that is about 2 s; on the cradle or USB the remote does not run on its battery. On the Linux 6.18 system the panel loses its set-up in a deep standby and the kernel sets it up again at the resume; the panel driver (`harmony_ili9340`) turns its display on only after the panel has come out of sleep, so the wake after a deep standby is clean too (about 150 ms more for each resume).
- **`Row Height`**: `[ NORMAL ]`, `[ LARGE ]` (8 px more) or `[ X-LARGE ]` (16 px more), for the rows of the command and device lists and the screen buttons of an activity, on top of the height Font Size gives them. With `[ LARGE ]` or `[ X-LARGE ]`, a favourite or a screen button of a third of the width is a tile at least as tall as it is wide, with a larger icon, and the icons of the device list and of a device's page grow with the row, less next to a long name (neither in the Original themes). Fewer rows then fit on a page. A local key of the remote (`row_size` in `/data/remote_settings.conf`): the Hub does not keep or push it.
- **`Snap to rows`**: `[ OFF ]` (default) or `[ ON ]`. With [Original](ORIGINAL_INTERFACE.md)'s footer and the Grid layout, a scroll comes to rest with three whole rows of tiles showing. Off, the grid scrolls freely like Original's list. Saved on the remote only.
- **`Theme`**: opens the manual/day/night theme settings described below.

#### Day and night themes

Display > Theme opens a subpage with Colour, Auto switch, Day theme, Night theme,
Night starts, Night ends and Icon priority. Tap **Colour** to see the installed palettes. The
check mark shows the saved choice. Tap a palette to use it now and turn off Auto
switch, or go Back to leave everything unchanged. If more than eight themes are
installed, swipe up or down to see another page.

Auto switch is off by default. Pick **Day theme** and **Night theme** separately,
then enable **Auto switch**. Each tap on a time advances it by one hour. Turning
Auto switch off restores the last Colour choice. Back returns to Display.

Colourful remains the default. Aurora (green and indigo), Dusk (plum and peach)
and Tide (blue and teal) use its exact type sizes, icons and controls. See the
[handset screen examples](REMOTE_TOUCH_UI.md). The three choices are also available
as day and night themes. Use matching Hub and remote builds to select them from
the Hub. Earlier builds only recognise Classic, Dark, Light and Colourful.

The schedule shares the existing night hours with Button Backlight. Start is inclusive and
end is exclusive, including windows across midnight. Equal hours mean no night period.
The remote uses its local clock and time zone. An awake screen switches in the existing main
loop; a sleeping remote is not woken to switch and chooses the current theme when it wakes.
An automatic switch does not write flash, change font size, or replace the manual preference.
**Icon priority** defaults to **Synced** for activities and devices. Set it to **Theme** to
prefer matching per-item theme artwork. The choice applies to every theme and is stored on
the handset as `prefer_theme_icons`. See [Remote themes](REMOTE_THEMES.md#icon-priority).

A missing/invalid theme leaves the current theme displayed (restart after reinstalling it).

`theme_auto`, `theme_day` and `theme_night` are local keys in `/data/remote_settings.conf`.
They survive a runtime update but are not included in the Hub's RF settings backup. The
existing `theme` key and RF theme backup retain the manual choice, not the scheduled theme.
A settings push from the Hub can update that manual choice without disabling the local
schedule. A full remote backup includes these local settings; restoring only the Hub's
settings does not restore the schedule. The schedule itself uses no extra RF fields.

### 3. Controls
- **`Touchscreen`**: `[ ON ]` or `[ OFF ]`.
  - When `OFF`, the Synaptics Clearpad input device is ignored, and the remote operates exclusively via physical buttons: the navigation keys of each activity drive the screen, the default keys for any action without one (see "Navigation keys, per activity").
- **`Capacitive Buttons`**: `[ ON ]` or `[ OFF ]`: the two touch keys below the display.
- **`Touch Sensitivity`**: `[ LOW ]`, `[ NORMAL ]`, `[ HIGH ]`. Adjusts tap slop tolerances and swipe thresholds.
- **`Vibration`**: `[ OFF ]` (default), `[ 20 ms ]`, `[ 40 ms ]` or `[ 80 ms ]`; each tap on the row steps to the next length and gives one pulse of it. A pulse of the vibration motor when an on-screen button sends a command (an activity, a command of a device or of the running activity) and on the two capacitive keys below the display; menus, swipes and the hard keys give none. A key or on-screen button with a long press also gives one when the long press fires, so it can be let go: the Hub recognises the long press and tells the remote (`RF_MSG_KEY_FEEDBACK`, docs/HARMONY_RF_PROTOCOL.md 5.2), which needs this version or newer on both. The remote has a TI DRV2605 driving an LRA motor: `remote_ui` writes the driver's timed command to `/dev/drv2605` (`03`, then the length in ms, little endian), which returns at once.
- **`Devices key`** (**`Home key`** on the Ultimate and Touch): `[ DEVICES ]` or `[ ACTIVITIES ]`: choose where the right capacitive key (`KEY_HOME`, 102) takes you. The row and the key hints name the capacitive keys as the remote prints them, from its skin id: Activities and Devices on the Elite, 950 and Pro 2400 (and when the skin cannot be read), a star and a house on the Ultimate and Touch. With Activities selected, both capacitive keys open the activity list. In the carousel, the running activity is selected. Home still opens Devices if no activities are configured. To reach all devices with touch enabled and no navigation keys, open the top level of Settings and press `Prev Tab`. The remote remembers the choice separately for each interface. Harmony-NG defaults to Devices (`home_key_activities`). Original defaults to Activities (`original_home_activities`), with Devices available from the left footer button. Both preferences are local and reset to their defaults after a factory reset. Home commands inside activities are unchanged.

### 4. Power
- **`Tilt / Pickup Wake`**: `[ ON ]` or `[ OFF ]`. LIS3DH lift-to-wake while the screen is off. The
  sensor runs with the stock setup (`data_rate` 0x30 = 25 Hz, INT1 threshold 10, duration 3) and is
  powered down when this is `OFF`. The rate is not a setting: `data_rate` takes a raw `CTRL_REG1`
  byte, not Hz.
- **Clean Wake** keeps the LCD powered while the screen is blank. It defaults to off and takes effect when the screen next goes dark.
  - With Clean Wake off, the remote powers down the panel for the lowest idle draw. On wake, the backlight stays dark until the panel settles and displays its first frame.
  - With Clean Wake on, only the backlight turns off. The display controller keeps running until deep standby. On the Linux 6.18 system the panel loses its set-up in a deep standby and the kernel sets it up again at the resume; the panel driver (`harmony_ili9340`) turns its display on only after the panel has come out of sleep, so the wake after a deep standby is clean too (about 150 ms more for each resume). See [battery behaviour](REMOTE_BATTERY_OPTIMIZATION.md).
- **`Deep Standby`**: `[ AT ONCE ]` (default), `[ 15m ]`, `[ 30m ]`, `[ 60m ]`, `[ 120m ]`, `[ 240m ]`, `[ NEVER ]`: when the suspend to RAM starts after the screen blanks, on battery (see "Sleep Behavior").
- **Battery level** shows the percentage. Tap the row for voltage and charging state.
  - The percentage (`remote_battery.c`): the voltage maps to a curve through the stock firmware's points for this remote (3.55 V shutdown = 0 %, 3.70 V = 30 %, 3.85 V = 75 %, 3.90 V = 90 %, 3.95 V and up = 100 %, linear between them).
  - The voltage sags under load, so with the screen on the percentage falls by at most one point per 2 minutes; a reading after 30 s with the screen off sets it. A restart of `remote_ui` without a reboot (an update or **Restart remote** on battery, a crash) goes on from the last percentage, kept in `/tmp/remote_battery_state` for 10 minutes.
- **Battery display** switches between an icon and a percentage in the status bar.
- **Suspend** opens a 10-second countdown. Choose Cancel or Sleep now. On USB power it refuses ("Unplug USB first!"), on the cradle it only blanks the screen, and it does not suspend while a sync, an update, a pairing or an activity switch runs.

### 5. System
- **`RF Pairing & Link`**: `[ LINKED ]` or `[ OPEN ]`.
  - Opens CC2544 pairing management: inspect remote address, paired Hub address, request pairing, or unpair. The confirmation prompt places Cancel under the original button and selects it for the OK key. Choose the separate erase action to unpair.
  - On a remote that is not paired, holding **`Exit`** and **`Menu`** for 3 s opens this page and starts the pairing, without the touchscreen.
  - `Remote RF: [ NO RADIO, error N ]`: the radio's device (`/dev/rfspi`) did not open in 3 s at the start of `remote_ui`, so the remote cannot pair; `N` is the Linux error number, also in the log.
- **Debug log** enables verbose power and RF logging to `/tmp/power_debug.log`. The file lives in RAM until reboot. The Hub can set the option in a settings push. The remote omits it from its settings backup.
- **`Clock`**: `24h` (default) or `12h`. With `12h` the status bar shows `9:30` or `11:59` (no leading zero and no AM/PM, so it fits the same slot as `00:00`), and Night starts / Night ends on the Theme page show `10 PM` / `7 AM`. A local key of the remote (`clock_format`, 0 or 1, in `/data/remote_settings.conf`): the Hub does not keep or push it, and the RF protocol is unchanged.
- **Learn infrared** learns a code of another remote with the remote's IR receiver (Linux 6.18 remotes with `/data/ir/rx_format`, see below; elsewhere the row is muted and opens a notice). Press the key, then press it again: two presses with the same first frame are accepted. **Send** tries the code from the remote's emitter. **Save to Hub** puts it in the Hub's inbox (`GET /api/ir-learned`), and the web UI's Learn tab offers it for a command. Without a Hub link the code waits in `/data/ir/learned_pending.txt` and goes out when the Hub is back.
- **Restart remote** opens a confirmation with Cancel selected.
- **`Factory Reset`**: Two-stage safety confirmation -> runs `/data/factory_reset.sh` (the same script the host tools use): removes custom startup scripts, restores stock Logitech UI binaries, deletes the settings, the Hub's names stored on the remote, logs and SSH keys, and reboots. Without that script nothing is changed (the installers put it there).
  - *Hardware Factory Reset Alternative (No UI / SSH needed)*: Hold **`Menu`** (above `CH+`) and **`Off`** (top power button) simultaneously for ~20 seconds. The remote graphic with circular arrow will flash briefly first—**continue holding until the graphic stays permanently on the screen**. The remote then wipes user configurations and restores factory defaults.

USB Ethernet and SSH need no setting: they start when the remote boots on USB power (see "Recovery").
On external power (the cradle, a computer's USB port or a wall charger), Restart remote reboots the device. On battery it restarts only `remote_ui`, because a hardware reset on battery would switch the remote off; the confirmation says so.

### 6. Updates
The page shows the remote's version (`Remote SW`), whether the Hub offers a newer one (`Hub Image: <version> [READY]` or `[UP TO DATE]`) and the battery level.
- **Install from Hub** requests an RF update (`RF_MSG_OTA_REQUEST`). The remote needs at least 40% battery or a charger.
- **`Check for Updates`**: sends a version report and a sync query, so the Hub offers a waiting config or firmware.

---

## Infrared From the Remote

On Linux 6.18 the remote sends IR from its own emitter (`/dev/ir`) for commands whose IR output
includes **RF remote** (port bit `0x80`). After each config push the Hub sends the IR protocol
table (`/data/ir/protocols.bin`, about 65 KB, once) and the remote's IR config
(`/data/ir/config.bin`): the codes, plus the keys, screen buttons, favourites and device page
entries that send them. Both files stay outside the update. A bound key goes out at once from
the remote, and its frame tells the Hub (`RF_FLAG_IR_SENT`). The Hub asks for the other sends
(activity steps, the app) with `RF_MSG_IR_PLAY`. Protocol: `docs/HARMONY_RF_PROTOCOL.md`,
"Blob transfer and infrared from the remote".

The learn capture is not working on hardware yet. McASP0 now makes the capture's bit clock itself
(build/kernel6_remote/da850-logitech-juniper.dts) and the capture delivers samples, but on an Elite
the receiver line (AXR2) stays at "no light" while another remote sends, and no GPIO-readable pin
follows the presses: the receiver may need an enable, sit on another pin, or not be usable for
learning at all. Until that is found, a remote offers learning (and reports
`RF_CAP_IR_RX`) only when `/data/ir/rx_format` exists. That file
(`"<rate Hz> <swap16 0|1> <invert 0|1>"`, e.g. `22050 1 1`) also sets the capture's rate, byte order
and polarity without a new build. A capture with no samples for 1 s ends with "The infrared
receiver gives no signal".

## Hub-to-Remote Settings Configuration & Sync

Settings on the remote can be inspected and updated remotely from the Harmony Hub via REST API and over-the-air RF frames.

### Hub REST API Endpoints

#### 1. Query Remote Configuration
```http
GET /api/rf/remote-config?slot=1 HTTP/1.1
Host: 192.168.1.20:8089
```
**Response (`200 OK`)**:
```json
{
  "slot": 1,
  "brightness": 3,
  "timeout": 30,
  "touchEnabled": true,
  "capButtonsEnabled": true,
  "gyroEnabled": true,
  "navToggleKey": 139,
  "navToggleMode": 1,
  "confirmActivity": false,
  "touchSensitivity": 2,
  "remoteMode": 0,
  "btnBacklight": 1,
  "nightStart": 22,
  "nightEnd": 7,
  "usbEth": false
}
```

#### 2. Update Remote Configuration from Hub
```http
POST /api/rf/remote-config?slot=1 HTTP/1.1
Host: 192.168.1.20:8089
Content-Type: application/json

{
  "slot": 1,
  "brightness": 4,
  "timeout": 30,
  "touchEnabled": true,
  "capButtonsEnabled": true,
  "gyroEnabled": true,
  "navToggleKey": 139,
  "navToggleMode": 1,
  "confirmActivity": true,
  "btnBacklight": 2,
  "nightStart": 23,
  "nightEnd": 6,
  "usbEth": false
}
```
**Response (`200 OK`)**:
```json
{
  "status": "saved_and_pushed",
  "ok": true
}
```

The POST replaces the stored settings; it does not merge. A field that is left out takes its default: `touchEnabled`, `confirmActivity`, `usbEth`, `debugLogging` and `noScreen` off, `gyroEnabled` and `capButtonsEnabled` on, `brightness` 2, `timeout` 10, `touchSensitivity` 2, `btnBacklight` 2, `nightStart` 22, `nightEnd` 7, `language` `en`. So send the whole object, as read with the GET. Besides the fields shown, the object carries `language` (`en`, `de`, `fr`, `nl`, `es`, `it`), `theme`, `layout`, `noScreen` and `debugLogging`, and each field also under a snake_case name (`touch`, `cap_buttons`, `gyro`, ...), which the POST accepts as well. The answer is `saved_and_pushed` even when the remote did not acknowledge the push (asleep or out of range); the Hub then keeps a pending note and the remote gets the settings with its next config push.

### Bidirectional RF Protocol Synchronization
The Hub and the remote keep the settings in step with two frames (byte layouts in
`HARMONY_RF_PROTOCOL.md`, section 5.2; the two layouts differ):

1. **Hub -> Remote Push (`RF_MSG_SETTINGS_PUSH`, `0x0E`, 24 bytes)**:
   - Sent when settings are POSTed to the Hub API, and in every full config push (before `RF_MSG_CONFIG_END` complete).
   - Requires ACK from Remote (`RF_FLAG_ACK_REQ`).
   - The Remote applies all display, timeout, and sensor settings immediately, updates `/data/remote_settings.conf`, and repaints the screen.
2. **Remote -> Hub Backup (`RF_MSG_REMOTE_CONFIG_BACKUP`, `0x19`, 23 bytes)**:
   - Sent whenever settings are modified in the remote's on-screen menu, after the remote applied a settings push, and when the Hub asks for them (`RF_MSG_CONFIG_PULL_REQ`, `/api/rf/pull-config`).
   - The Hub receives the frame and persists the configuration to `/data/harmony/remote_slot<slot>_config.json`.

---

## Harmony Companion & Smart Control Screenless Remotes

Harmony-NG provides complete, native support for Logitech's button-only screenless RF remotes: the **Harmony Companion** and **Harmony Smart Control**.

### Hardware Comparison

| Feature | Touchscreen remotes (Elite, Ultimate) | Harmony Companion | Harmony Smart Control |
| :--- | :--- | :--- | :--- |
| **Model ID / eQuad ID** | `0x4021` (`"Juniper"`) | `0x4026` / `0x4027` (`"Companion"`, `"Home Control"`) | `0x401E` (`"20+"`) |
| **Display** | 240x320 RGB565 LCD + ClearPad Touch | None (Button-only) | None (Button-only) |
| **Operating System** | Embedded Linux (TI DaVinci ARM9) | Ultra-low-power RF micro-controller | Ultra-low-power RF micro-controller |
| **Power Source** | Li-ion Rechargeable (1300 mAh on the Elite) | 1x CR2032 Coin Cell | 1x CR2032 Coin Cell |
| **Rooting / USB Setup** | Required (USB rooting, `remote_ui`) | **None** (Zero-touch, native RF) | **None** (Zero-touch, native RF) |
| **Home Automation Keys** | Touchscreen devices & smart home | Dedicated physical buttons (Lights 1/2, Plugs 1/2, Dimmer +/-) | Standard media/nav buttons only |
| **Web UI Visual Skin** | Touchscreen remote shell | Companion shell with smart home keys | Smart Control layout |

### Zero-Touch Pairing (No Rooting Needed)

Unlike the touchscreen remotes, Companion and Smart Control remotes do not run Linux and have no USB interface. They communicate directly with the Hub via the Texas Instruments CC2544 2.4 GHz RF link:

1. **Start Pairing on Hub**:
   - In the web app, open **Settings**, **Remotes** and click **Pair** on the card of the slot (1 to 6).
   - Alternatively, call the REST API: `POST /api/rf/pair?slot=N` (N = 1 to 6), or press the physical **Pair/Reset** button on the back of the Harmony Hub.
2. **Put Remote into Pairing Mode**:
   - Hold **`Menu`** and **`Mute`** buttons simultaneously until the status LED at the top of the remote starts flashing rapidly.
3. **Automatic Binding**:
   - The Hub radio exchanges pairing keys, assigns the remote to the selected slot, and persists the RF pairing table.
   - The web app detects the remote type, shows its name on the card of the slot (e.g. `Harmony Companion`), and loads the appropriate button layout.

### eQuad RF Framing & Key Dispatching

When a button is pressed or released on a Companion or Smart Control remote, it transmits 32-byte eQuad frames over Report `0x20`:
- **HID Keyboard Reports (Sub-ID `0x01`)**: Carries standard alphanumeric and modifier codes (e.g. `KEY_1`..`KEY_9`, `KEY_0`, `KEY_ENTER`, `KEY_MENU`).
- **HID Consumer Control Reports (Sub-ID `0x03`)**: Carries 16-bit consumer page usages (e.g. `0x00E9` Volume Up, `0x00EA` Volume Down, `0x00E2` Mute, `0x00B5` Scan Next, `0x0041` Menu Pick).

`hub_rf` decodes these reports in real-time within `rf_spi.c` and `rf_keymap.c`, tracking press, hold, and release states without CPU overhead. Mapped commands are executed immediately on the Hub:
- **IR Pulsing**: Pulses hardware I2S registers with zero latency.
- **Bluetooth HID**: Transmits media keys or HID strokes to paired Apple TV, Fire TV, or Shield devices.
- **Activity Switching**: Top activity keys (Watch TV, Watch Movie, Listen to Music, All Off) trigger the orchestrator.
- **MQTT Event Mirroring**: Publishes real-time button events to your home automation broker.

### Per-Slot Configuration & Mapping Copy

- **Independent Mapping Files**:
  - The mappings of slot N (1 to 6) are stored in `/data/harmony/remote_slotN_map.json` (`hub_rf` reads only this name and reads it again after a save; only the copy route falls back to the old `elite_remote_map.json` for slot 1).
- **Copy Mappings Between Slots**:
  - If you use identical remotes or want to replicate mappings from one slot to another, use **Copy from a slot** in the button map of the web app, or invoke `POST /api/rf-mapping-copy?from=1&to=2`.
- **Remotes Without a Screen**: a Companion or Smart Control cannot pick a device, so its keys use the activity mappings only: the Web UI offers no per-device scope for them. Unpairing one sends it no unpair notice (only a touchscreen remote handles it).
- **Dynamic Feature Hiding**:
  - For screenless remotes, the Web UI automatically hides touchscreen configuration ("DEVICES" touch buttons) and over-the-air firmware updates (`/api/rf/ota-*`), focusing purely on physical button assignments.

---

## Official Firmware Management & Icon Extraction

The custom firmware environment includes a clean-room HID flashing tool (`tools/harmony_firmware.py`) that queries official Logitech SUS update servers, downloads official firmware bundles (`.hfw2`) over HTTPS with normal certificate checks, flashes devices over USB HID without Logitech software, and extracts all remote UI assets.

### 1. Check & Flash Official Remote Firmware
```bash
# Query latest version from Logitech update servers:
python tools/harmony_firmware.py check

# Download and flash directly over USB HID:
python tools/harmony_firmware.py flash --target remote
```

### 2. Extract Official Remote UI Icons for Hub Web UI
The Elite firmware SquashFS filesystem contains about 1,350 official UI icons (activity icons, command glyphs, power toggles, device branding). You can unpack and archive these directly on any platform, without a remote connected over USB or SSH; the tool needs 7-Zip (`7z` or `7zz`) on the PATH to open the SquashFS image:

```bash
python tools/harmony_firmware.py extract-icons --archive build/icons.tar.gz
```
The resulting `build/icons.tar.gz` (about 2.1 MB, packed by `tools/icon_pack.py` so the Hub reads single icons from flash) is staged to `/cache/icons.tar.gz` by `deploy_hub.py` when the Hub needs it once; the Hub then keeps only the stock icons in use and removes it, unless deployed with `--icon-archive` (docs/API.md 1.8).

### Non-ASCII device command names

The Devices command browser preserves UTF-8 command names received from the Hub,
including Hebrew. Hebrew labels are right-aligned. Hebrew drawing requires the
existing USB text assets. The RF protocol is unchanged: command names arrive as
22-byte prefixes, and a command press returns the existing 20-byte identifying
prefix. A character cut by the receive boundary is omitted from the drawing copy
only; the raw prefix is retained for Hub matching and configuration persistence.
Long names remain limited by this existing protocol, rather than being expanded.
Update both the Hub and remote: the Hub must accept raw UTF-8 identifying prefixes.
It also accepts the old ASCII-blanked prefixes so older remotes keep working.
