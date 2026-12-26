# Harmony Hub HTTP & WebSocket API Specification

`hub_daemon` provides an ultra-lightweight REST and WebSocket interface running natively on port 8089 (HTTP / WebSocket). RF hardware calls are transparently proxied to `hub_rf` on port 8092 via `/api/rf/*`.

**Time limits.** A request's line and headers must arrive within 10 s and its body within 20 s, with no gap longer than 5 s; a keep-alive connection takes no new request after 30 s (only the web UI's static files are served keep-alive: every API answer closes the connection). A client that is slower is disconnected, so it cannot hold one of the Hub's 8 request workers (the same limits apply on port 8088).

**Requests from web pages.** Port 8089 refuses requests and WebSocket upgrades that a browser sends on behalf of another web site: an `Origin` header that is not the Hub's own clients answers `403`, and so does a request without `Origin` that the browser marks `Sec-Fetch-Site: cross-site` or `same-site`. A WebSocket upgrade refused this way gets no answer: the connection is closed. Allowed origins: the Hub itself (the `Origin` host matches the request's `Host`, or `X-Forwarded-Host` behind a reverse proxy), `http://` and `https://` with `localhost`, `127.0.0.1` or `[::1]` on any port (the Android app, local development servers), `capacitor://localhost` and `ionic://localhost`. Clients outside a browser (the Home Assistant integration, scripts, `curl`) send neither header and are not affected. One route is let through: `GET /api/auth/oidc/callback`, where an OpenID Connect provider sends the browser back (11.7). A CORS preflight (`OPTIONS`) from any other origin is answered `403`. On port 8088 (Logitech protocol) only the WebSocket upgrade is checked: one with an `Origin` other than the request's own `Host` is answered `403`; its two HTTP routes (1.12) are not checked.

**Request size.** A request body may be at most 64 KB, except `POST /api/rf-mapping-save`, `POST /api/remote-mapping-save` and `POST /api/ui-remote-layout` (a whole button map or the web remote layouts, up to 256 KB), and `POST /import`, `POST /api/custom-icons` and `POST /api/plugins/install` (up to 2 MB; the icon image itself may be at most 16 KB, see 1.8). A larger `Content-Length` is answered `413` before the body is read.

**Other platforms.** On the Harmony Hub every route below is offered. A build of this firmware for other hardware (see `payload/source/platform.h`) may leave the network, the hostname, the clock, updates and the factory reset to its operating system: a route it does not offer answers `501` with `{"ok": false, "error": "Not available on this platform: the operating system manages it"}`, and `GET /api/system-info` names the platform (1.3).

**Request bodies.** Most `POST` routes take a JSON object, or a form-encoded body (`a=1&b=2`; every value is then a string). JSON only: activity start, power off, Help and its answer, `activity-progress`, `pronto-blast`, `ir-raw`, `ir-capture`, `button-press` and `custom-icons`.

---

## 1. System, Status & Diagnostics

### 1.1 Health Check
#### `GET /health` or `GET /`
Returns service status. `/health` needs no credentials. `GET /` gives this answer only on a Hub
without a web UI. The new app (`app/ui`) is served at `/app/` (`/app` is redirected there), and
`/` is redirected there too (`302`, with `Cache-Control: no-store`) when the Hub has it. The
legacy web UI is at `/index.html`, and at `/` on a Hub without the new app.
- **Response `200 OK`**:
  ```json
  {
    "status": "ok",
    "service": "hub_daemon",
    "version": "2.4.2",
    "min_app_version": "1.3.0"
  }
  ```
  `version` is this firmware's version; `min_app_version` is the oldest wrapped app release the Hub works with (the Android app, and the new app's desktop and phone builds), a plain `x.y.z` compared with the app's version. The page the Hub serves does not check it.

### 1.2 Full Hub Status
#### `GET /api/status`
Returns high-level hub status, firmware, identity, active activity, flash space, uptime, and MQTT connection status.

Optional integer `mem_total_kb` is Linux MemTotal in KiB, excluding reserved memory and swap, the
same value as in `GET /api/system-info`. The daemon reads it once at startup and leaves the field out
when the total is unknown. Older Hubs do not send it. It tells a 32 MB Hub from a 64 MB one
(24,576 to 32,768 KiB and 57,344 to 65,536 KiB); it says nothing about free RAM or flash, so do not
use it to decide whether an install or update fits.
- **Response `200 OK`**:
  ```json
  {
    "ok": true,
    "hub_name": "Living Room Hub",
    "mem_total_kb": 61440,
    "firmware": "4.15.600",
    "hub_id": "20140101120000-000001",
    "version": "2.2.0",
    "commit": "abc1234",
    "api_version": 2,
    "capabilities": ["events", "snapshot", "ws_auth", "ws_keepalive", "ir_raw", "ir_capture", "mdns", "legacy", "mqtt_v2", "rf_wake", "update_state", "sleep_timer", "device_state", "device_state_reports", "device_state_commands", "input_switching", "plugin_reply", "plugin_state", "bt_ack", "device_inputs", "device_power", "activity_help_fix", "activity_keys", "favorites", "ha_bridge", "sleep_timer_actions", "fsm", "step_conditions", "plugin_events", "linked_devices", "activity_target"],
    "ir_outputs": 3,
    "legacy_enabled": false,
    "mdns_enabled": true,
    "boot_time": 1762352379,
    "ir_capture": false,
    "updating": false,
    "update_state": "idle",
    "update_available": false,
    "remote_version": "v2.2.0",
    "last_check": 1762380000,
    "activity": "123456",
    "state": 2,
    "busy": false,
    "devicesBytes": 48211,
    "configMaxBytes": 1000000,
    "ip": "192.168.1.100",
    "total_kb": 5120,
    "free_kb": 1372,
    "cache_total_kb": 8192,
    "cache_free_kb": 2048,
    "auth_enabled": true,
    "role": "admin",
    "user": "admin",
    "uptime_sec": 34821,
    "mqtt": {
      "connected": true,
      "broker": "192.168.1.50",
      "port": 1883,
      "baseTopic": "harmony/hub",
      "v2": true
    },
    "has_icons": true
  }
  ```
  - `firmware`: the Logitech base firmware. This route always reports `"4.15.600"`; the version
    read from the Hub (`/etc/version`) is in `/api/system-info` and `/api/update-status`. `version`
    and `commit`: this firmware, as in `/api/system-info`.
  - `total_kb`, `free_kb`: size and free space of the `/data` flash partition, in KB (not memory);
    `cache_total_kb`, `cache_free_kb`: the same for `/cache`, both `0` when `/cache` is on the data
    file system (the Linux 6.18 system's one data partition, or a USB stick): its space is in `total_kb`
    already (`GET /api/disk-space` adds `cache_shared: true`).
  - `devicesBytes`: the size of `devices.json` as the Hub writes it (a file read in another layout
    is measured as the next save would write it); `configMaxBytes`: the size it
    must stay under (3.6). An import that adds more is refused with `413`.
  - `updating`: `true` while a firmware update runs or the services restart after it, as in `GET /api/update-status` (2.1).
    `update_state` (`idle`, `running`, `restarting`, `failed`), `update_run` (the id of the last
    apply, while the Hub has a record of it), `update_target` (only while `restarting`) and
    `update_error` (only when `failed`) are those of 2.1 as well (not `update_step`, which changes
    with every line of the update's output). `update_available`, `remote_version` and `last_check`
    are what the last update check found (2.1, 2.2). These fields are also in the snapshot's `hub`
    object (10.14) and the retained MQTT `<base>/hub` (8.1); a change is pushed as `update_state`
    (10.13d) and `<base>/hub` is published again.
  - `auth_enabled`: whether authentication is on. `role` (`"admin"` or `"user"`) and `user` are the
    caller's own: the account name, `pat:<token name>` for a personal access token, `"admin"` when
    authentication is off or the request comes from the Hub itself.
  - `has_icons`: the stock icon set can be served (read from the packed archive, or unpacked into `/tmp`).
  - `mqtt.broker` is `""` while MQTT is disabled.
  - `hub_id`: the factory unit id from the `mfg` partition (unique per unit, survives reflashes); the
    identifier for device registries and unique ids. Falls back to the Wi-Fi MAC (12 lowercase hex
    characters, logged as a warning) only when the partition has no unit id, and is the text
    `"unknown"` when the Hub has neither.
  - `api_version`: `2` from milestone 1 of the integration work on; it changes only on a breaking
    change to an existing endpoint or message. Additions are announced through `capabilities`.
  - `uptime_sec`: seconds since boot, right when the object was built. `boot_time`: the boot time as
    a Unix epoch, `null` while the Hub's clock is not set yet (it starts at 1970 and `hub_sntp` sets
    it after the network is up). Use `boot_time` for anything stored or retained: `uptime_sec` from
    an older copy of the object gives a wrong boot time. The same two fields are in the snapshot's
    `hub` object (10.14) and the retained MQTT `<base>/hub` (8.1), which is published again once the
    clock is set.
  - `ir_outputs`: the Hub's IR outputs, `3` (internal emitter and jacks 1 and 2: port mask bits 0
    to 2) or `7` on a Hub Pro 2400 (also jacks 3 to 6: bits 3 to 6), see `controlPort` in 3.1. Also
    in the snapshot's `hub` object (10.14). Left out by older firmware: then 3.
  - `capabilities`: flags of the features compiled into this firmware, independent of settings:
    `events` (event bus, pushed WebSocket messages 10.8 to 10.13), `snapshot` (10.14), `ws_auth`
    (11.4), `ws_keepalive` (10.15), `ir_raw` (5.4), `ir_capture` (5.5), `mdns` (1.11), `legacy`
    (1.12), `mqtt_v2` (8.1), `rf_wake` (`POST /api/rf/wake`), `update_state` (the update fields of
    the hub object, their push 10.13d and the `update_status` action 10.6a), `sleep_timer`
    (`/api/sleep-timer` 4.4a, the snapshot's `sleep_timer` 10.14, its push 10.13e, MQTT
    `<base>/sleep_timer`), `device_state` (the device state of section 13: `GET
    /api/device-state`, the `device_state` event, the snapshot's `device_state`, MQTT
    `<base>/device_state`), `device_state_reports` (reports of the `ha` source accepted, 13.4: the
    `device_state` action, `POST /api/device-state`, MQTT `<base>/device_state/report`),
    `device_state_commands` (a report entry's `commands`, the state of single commands, 13.4),
    `input_switching` (an activity picks a device's input from its menu, 4.6a),
    `plugin_reply` (command reply datagrams over `HARMONY_HUB_SOCKET` and `"wait"` on
    `POST /api/ir-send`), `plugin_state` (plugin state datagrams over `HARMONY_HUB_SOCKET`, 13.4),
    `bt_ack` (replies for Bluetooth commands, 6.9: the `"wait"` option of `POST /api/ir-send` 5.1,
    and the Bluetooth link of the device state 13.2 taken from `hub_btstack`'s link events),
    `device_inputs` (a device's `inputs`, checked on every save, import and load: 3.1, 3.2; a
    reported `input` must be one of them, another one is dropped: 13.4),
    `device_power` (`POST /api/device-power` 4.4b and the `device_power` action 10.6d),
    `activity_help_fix` (Help's list of single fixes and one fix, 4.11: `GET /api/activity/help`,
    `POST /api/activity/help/fix`, the `activity_help_list` and `activity_help_fix` actions 10.6b),
    `activity_keys` (a client presses a remote slot's keys, 4.12: `POST /api/activity-key`,
    `GET /api/activity-keys`, the `activity_key` action 10.7f), `favorites` (4.13:
    `GET /api/favorites`, `POST /api/favorite`, the `favorite` action 10.7g),
    `ha_bridge` (the Home Assistant bridge of section 12, 12.1 to 12.6: the bridge, the catalog,
    the exported devices, the commands with the fixed values of bindings, their state, the bridge
    status and forget), `sleep_timer_actions` (the `get_sleep_timer` and `sleep_timer` actions of the
    WebSocket and the MQTT `<base>/cmd`, 10.6e and 8.1; a firmware with `sleep_timer` but without this
    flag answers both `400` "unknown action"), `device_command` (the event of every command sent to
    a device, WebSocket and MQTT `<base>/device_command`, section 14), `device_state_media` (optional media metadata fields
    `title`, `artist`, `album`, `elapsed`, `elapsedAt` and `duration` on `device_state` entries, 13.4 and 13.5),
    `ha_light_color` (a light's white temperature and colour: `stateField` `color_temp` and `hue` with
    `range`, 12.2, and the fields `color_temp` and `hue` on `device_state` entries, 13.4 and 13.5),
    `ha_climate` (thermostats: `stateField` `mode` and `fan_mode`, a target's `range`, `step` and `unit`,
    12.2, and the fields `mode`, `fan_mode` and `temperature` on `device_state` entries, 13.4 and 13.5),
    `ha_value_by` (a binding or a send may change a slider by a step: `by` instead of `value`, 12.4, for
    the sliders a catalog marks with `by`, 12.2), `backup_secrets` (exports leave the
    passwords and keys out unless `?secrets=1` asks for them, and an import keeps the Hub's, 9.1 and 9.2),
    `fsm` (the steps of a sequence take `complete`, `verify` and `on_fail`, 4.6, and a command `class`, 3.5;
    the device state leaves steps out, 4.6b;
    `ask` and `failed` in the activity state and `POST /api/activity/step-answer`, 4.3a; `result`
    and the frames of the steps after a `Switched` marker in `activity_progress`, 10.9),
    `activity_restart` (`POST /api/activity-restart` and the `restart_activity` action, 4.3b and
    10.4a; a power off with `"resendOff": true` while off sends the discrete power offs again, 4.4),
    `step_conditions` (`If` steps in an activity's sequences, 4.6c; a Hub without this flag drops such a
    step with both its branches on save, import and load), `plugin_events` (the Hub sends a plugin the
    events its manifest names, `docs/PLUGINS.md`, "Events from the Hub"), `linked_devices` (a device's
    `linkedDevices`, 3.12), `activity_target` (`target` in the activity state while an activity starts
    or stops, 4.2 and 10.8).
  - `legacy_enabled`, `mdns_enabled`: mirror the settings of the Logitech protocol shim (default
    off) and the mDNS responder (default on), see 1.9.
  - `ir_capture`: whether the IR capture mode (5.5) is on; `false` at every start, never stored.
    `ir_capture_error` appears only while the mode is on and its receiver has a problem. Both are
    also in the snapshot's `hub` object (10.14) and the retained MQTT `<base>/hub` (8.1); a change is
    pushed as `ir_capture` (10.13c) and `<base>/hub` is published again.

### 1.3 System Info
#### `GET /api/system-info`
Returns Linux system uptime, CPU load average, kernel version, RAM breakdown, and network statistics.
`platform` is `"hub"` on the Harmony Hub; a build for other hardware gives its own name (for example `"linux"`).
- **Response `200 OK`**:
  ```json
  {
    "ok": true,
    "hub_name": "Living Room Hub",
    "uptime": "1d 4h 12m (101520s)",
    "loadavg": "0.12 0.08 0.05",
    "kernel": "Linux version 6.18.65-harmony (gcc 14) #1 Thu Nov 26 2026",
    "firmware": "4.15.600",
    "version": "2.4.2",
    "commit": "abc1234",
    "build_time": "Nov 14 2026 18:00:00",
    "platform": "hub",
    "memory": "Total: 128 MB, Free: 48 MB (Avail: 72 MB)",
    "mem_total_kb": 131072,
    "mem_free_kb": 49152,
    "mem_available_kb": 73728,
    "zram_available": true,
    "swap_total_kb": 16384,
    "swap_free_kb": 16384,
    "swap_used_kb": 0,
    "log_level": 1,
    "log_level_name": "default",
    "debug_logging": false,
    "network_details": "=== Network Interfaces (/proc/net/dev) ===\n..."
  }
  ```

### 1.4 Disk Space
#### `GET /api/disk-space`
Returns the flash space of `/data` (of root `/` when `/data` cannot be read) and of `/cache`
(the `cache_` fields), as one flat object.
- **Response `200 OK`**:
  ```json
  {
    "ok": true,
    "total_kb": 5120,
    "free_kb": 1372,
    "used_kb": 3748,
    "percent_free": 26,
    "cache_total_kb": 8192,
    "cache_free_kb": 2048,
    "cache_used_kb": 6144,
    "cache_percent_free": 25,
    "cache_shared": false
  }
  ```

### 1.5 Network Status
#### `GET /api/network-status`
Returns active network interface, Wi-Fi (`ath0`), USB Ethernet (`eth0`/`usb0`), carrier, IP, netmask, MAC, and gateway.
- **Response `200 OK`**:
  ```json
  {
    "ok": true,
    "usb_host_mode": true,
    "active_interface": "eth0",
    "connection_type": "Dual (Ethernet Active + Wi-Fi Standby)",
    "mode": "ethernet",
    "ip": "192.168.1.100",
    "netmask": "255.255.255.0",
    "mac": "02:00:00:00:00:01",
    "gateway": "192.168.1.1",
    "eth_present": true,
    "eth_onboard": false,
    "eth_carrier": true,
    "eth_interface": "eth0",
    "eth_ip": "192.168.1.100",
    "eth_mask": "255.255.255.0",
    "eth_mac": "02:00:00:00:00:01",
    "wifi_connected": true,
    "wifi_interface": "ath0",
    "wifi_ip": "192.168.1.101",
    "wifi_mask": "255.255.255.0",
    "wifi_mac": "02:00:00:00:00:02",
    "wifi_ssid": "ExampleSSID",
    "wifi_country": "DE",
    "config": {
      "eth_enabled": true,
      "eth_fallback_wifi": true,
      "eth_mode": "dhcp",
      "eth_ip": "",
      "eth_netmask": "255.255.255.0",
      "eth_gateway": "",
      "eth_dns": "",
      "usb_wifi_setup": true,
      "usb_wifi_adapter": false
    },
    "wifi_usb_adapter": false,
    "wifi_fallbacks": ["OldNetwork"],
    "ifconfig": "ath0      Link encap:Ethernet ..."
  }
  ```
  - `eth_interface` is `"none"` without an Ethernet adapter; `eth_onboard` tells an Ethernet port
    of the Hub itself from a USB adapter.
  - `config`: the stored Ethernet settings (`ethernet.conf`, written by `POST /api/ethernet-save`,
    8.3); only `usb_wifi_setup` when there is no file. `usb_wifi_setup` is always there: `false`
    when `ethernet.conf` holds `USB_WIFI_SETUP=0`, else `true` (the default).
  - `config.usb_wifi_adapter` (Linux 6.18 system only): the USB Wi-Fi adapter switch
    (`USB_WIFI_ADAPTER` in `ethernet.conf`, 8.3); `wifi_usb_adapter`: a USB Wi-Fi adapter is the
    Hub's Wi-Fi now (found at boot and still plugged in). An older Hub reports neither.
  - `wifi_country`: the stored Wi-Fi regulatory country code (`country=XX` in `/etc/wpa_supplicant.conf`), or `""` when unset / default world domain (`00`). Set with `POST /api/wifi-country` or `country` in `POST /api/wifi-save`.
  - `wifi_ssid`: the name of the Wi-Fi network the Hub is on, written as in `wifi_fallbacks`.
  - `wifi_fallbacks`: the SSIDs of the Wi-Fi networks stored after the Hub's own one, best first
    (a test or save keeps the previous network as a fallback, `POST /api/wifi-save`); empty when
    there is none. A name that is not UTF-8 text without control bytes is listed in wpa_cli's
    escaped form (`Ca\xe9`). `POST /api/wifi-forget` removes one. An older Hub does not report
    the field (a save there replaces the network).
  - `eth_trial`: only while the Hub tries a new fixed address, or after it gave one up (8.3, "Trial of
    a fixed address"): `{"state": "trying", "ip": "192.168.1.100"}`, or `{"state": "reverted", "ip":
    "192.168.1.100", "reason": "no_answer"}`. `reason`: `no_answer`, `in_use` (another device has the
    address) or `interrupted` (the Hub restarted during the trial). `reverted` stays until the next
    save or restart. An older Hub does not report the field.
  - `ifconfig`: the text output of `/sbin/ifconfig` (at most 8191 bytes). The Hub gives the program
    1 s and then kills it: the text then holds what it printed until then, empty when nothing.

#### `GET /api/usb-storage`
The Hub's data and cache on a USB stick (Linux 6.18 system, `build/kernel6/usb_storage.sh`). An
ext4 stick on the Hub's USB port (in host mode, through a USB hub cable) holds the overlay's
writable layer and `/cache`: settings, icons and plugins, with room to spare. The flash keeps the
boot state (`/cache/kernel6`: flags, a staged root file system) and the data as they were at the
set-up. Without the stick at boot the Hub starts in rescue mode (Wi-Fi, SSH and the USB network,
no Harmony-NG). While the stick is used the port stays in host mode (no USB device side).
- **Response `200 OK`**:
  ```json
  {"ok": true, "mode": "usb", "device": "/dev/sda1", "total_kb": 7800000, "free_kb": 7700000,
   "disks": [], "busy": false, "message": ""}
  ```
  - `mode`: `flash`, `usb` (`device`, `total_kb`, `free_kb` describe the stick) or `usb-missing`
    (set up, but the stick was not there at boot: rescue mode).
  - `package`: the USB storage drivers, `installed` (the `usb-storage` kernel module package, see
    `GET /api/kernel-packages`), `missing` (`scan` and `setup` install it first) or `builtin`
    (the root file system has them). An older Hub does not report it. `update_required` (only
    when `true`): the last action could not install it because the update source holds a newer
    system: a software update installs it.
  - `disks`: the USB disks the Hub sees (`{"device": "/dev/sda", "size_kb": 7800000}`), in USB host
    mode only (`scan`).
  - `busy`: an action is running; `failed` (only when `true`) and `message` (the last output
    line) describe the last one.

#### `POST /api/usb-storage`
- **Body**: `{"action": "scan" | "setup" | "disable"}`.
  - `scan` switches the USB port to host mode (the USB device side, such as a network to a PC,
    goes) and lists the disks. The port stays in host mode until the next boot (a services
    restart leaves it as it is), also after a `setup` that failed.
  - `setup` with `"device"` (a disk from `disks`, `/dev/sdX` or `/dev/sdXN`) and `"confirm": true`:
    stops the Hub services, **erases** that disk, formats it as ext4, copies the data and cache to
    it and restarts the Hub onto it.
  - `disable`: the flash again from the next restart, with the data as they were at the set-up
    (later changes stay on the stick).
- **Response `202 Accepted`**: `{"ok": true, "status": "running", "action": "setup"}`; follow
  `busy` in `GET /api/usb-storage`. **`400`**: unknown action, or `setup` without a listed disk
  or without `confirm: true`. **`409`**: an action is running.

#### `GET /api/usb-boot`
The systems on a USB stick that U-Boot-NG boots ([USB_BOOT.md](USB_BOOT.md)): kernel, root file
system, data and cache on the stick, the flash read-only.
- **Response `200 OK`**:
  ```json
  {"ok": true, "running": "main", "systems": [{"name": "main", "size_kb": 9760},
   {"name": "test", "size_kb": 9700}], "default": "main"}
  ```
  - `running`: the stick system this boot runs; `""` when the Hub runs from its flash. Then
    `systems` is empty: reading the stick would take the USB port to host mode.
  - `default`: the system U-Boot-NG boots at the next start; `""` for the flash.

#### `POST /api/usb-boot`
- **Body**: `{"action": "default", "system": "test"}` (that system boots from the next start) or
  `{"action": "off"}` (the flash boots; the systems stay on the stick).
- **Response `200 OK`**: as `GET /api/usb-boot`. **`400`**: unknown action, a bad or unknown
  system name. **`409`**: the Hub runs from its flash (`tools/install_usb_boot.py --use` picks
  from a PC).

#### `GET /api/kernel-packages`
Kernel module packages (Linux 6.18 system, [KERNEL_PACKAGES.md](KERNEL_PACKAGES.md)): drivers the
root file system leaves out, which the Hub downloads from its update source when they are needed,
checked against the signed release manifest. `usb-storage` (USB sticks, with `mke2fs`: data and
cache on a USB stick) and `usb-wifi` (USB Wi-Fi 5 adapters, with their firmware). A package fits
only the system build it came from: the update source or an official branch must hold the release
the Hub runs (else update first), and an update replaces the installed packages with its own.
- **Response `200 OK`**:
  ```json
  {"ok": true, "build": "5d939b7ffad8d448",
   "packages": [{"name": "usb-storage", "installed": true, "needed": false, "used": false},
                {"name": "usb-wifi", "installed": false, "needed": true, "used": true,
                 "reason": "adapter", "driver": "rtw88_8822bu"}],
   "busy": false, "message": ""}
  ```
  - `build`: the system's kernel build; empty (and no `packages`) on a system whose root file
    system has every driver.
  - `needed`: the Hub uses the package and it is missing; `reason` `usb-data` (the data are on a
    USB stick: the Hub restarts into rescue mode without it) or `adapter` (a USB Wi-Fi adapter
    was plugged in at boot, `driver` its driver: the built-in Wi-Fi stays until the package is
    installed and the Hub restarted).
  - `used`: the Hub cannot do without it (the data are on a stick, the adapter switch is on): an
    update always brings it, and `remove` is refused.
  - `restart_needed` (only when `true`): `usb-wifi` was installed after the boot found the
    adapter; a restart takes the adapter.
  - `busy`: an install or remove is running; `failed` (only when `true`) and `message` (the last
    output line) describe the last one. `update_required` (only when `true`): the install found only a
    newer system on the update source; the next software update (`POST /api/update-apply`)
    installs the package with that system.
  - The Hub installs packages by itself: `usb-wifi` when the adapter switch is turned on
    (`POST /api/ethernet-save` answers `package_install: true` then) and when the boot finds an
    adapter without it; `usb-storage` with `POST /api/usb-storage` `scan` or `setup`. An update
    brings every package that is `used`, or does not update the system; the other installed ones
    when there is room.

#### `POST /api/kernel-packages`
- **Body**: `{"action": "install" | "remove", "name": "usb-wifi"}` (`name`: one of `packages`).
  - `install` downloads the package of the running system from the update source or the official
    branch that holds its release
    (`update.sh kpkg-install`), checks it against the signed release manifest and unpacks it to
    `/cache/kernel6/pkg` on flash (refused when RAM or the flash lacks room; only a newer release
    on the source: `update_required`). A USB Wi-Fi adapter is taken at the next restart; the USB stick
    drivers work at once.
  - `remove`: refused for `usb-storage` while the data are on a stick, for `usb-wifi` while the
    adapter switch is on, and for a package whose driver is loaded.
- **Response `202 Accepted`**: `{"ok": true, "status": "running", "action": "install", "name": "usb-wifi"}`;
  follow `busy` in `GET /api/kernel-packages`. **`400`**: unknown action, or a name that is not a
  package of this system. **`409`**: an install or remove is running.

### 1.6 Background Services
#### `GET /api/services`
Queries status of optional background daemons (`hub_rf` and `hub_btstack`).
- **Response `200 OK`**:
  ```json
  {
    "ok": true,
    "rf_enabled": true,
    "rf_running": true,
    "bt_enabled": true,
    "bt_running": true
  }
  ```

#### `POST /api/services/rf-toggle` or `POST /api/rf-toggle`
Enables or disables the RF CC2544 daemon `hub_rf`.
- **Request Body**: `{"enable": true}`. A request without `enable` turns the service off (the same
  for `bt-toggle`).
- **Response `200 OK`**: `{"ok": true, "rf_enabled": true}`
- **Response `500`**: the setting could not be stored when turning the service off (the same for
  `bt-toggle`).

#### `POST /api/services/bt-toggle` or `POST /api/bt-toggle`
Enables or disables the Bluetooth stack `hub_btstack`. Off writes `/data/harmony/bt_disabled.conf`
and stops `hub_btstack`; the supervisor in `init.sh` keeps it stopped while the file exists. On
removes the file and the supervisor starts it again within about 5 s. `GET /api/services` reports
`bt_enabled` from the file and `bt_running` from the process list.
- **Request Body**: `{"enable": true}`
- **Response `200 OK`**: `{"ok": true, "bt_enabled": true, "bt_running": false}`. `bt_enabled` is
  the new setting; `bt_running` is the process at the time of the answer, so right after "on" it is
  usually still `false`: read `GET /api/services` again to see the supervisor start it.

### 1.7 Hub Logs
#### `GET /api/logs?source={daemon|btstack|rf|system|network}`
Returns tail (up to 12KB) of requested daemon or system log.
- **Parameters**: `source` (default: `daemon`). `daemon` and `rf` read `/tmp/harmony-init.log` (the output of hub_daemon and hub_rf), `btstack` `/tmp/hub-btstack.log`, `network` `/tmp/harmony-network.log`, `system` the output of `logread` (or `dmesg`); for `system` it is not the tail but the first 16 KB of that output. Any other value gives the `daemon` log, and `source` in the reply says which one was sent.
- **Response `200 OK`**:
  ```json
  {
    "ok": true,
    "source": "daemon",
    "logs": "[+] HTTP & WebSocket server listening on port 8089\n..."
  }
  ```

**Log levels.** One scale for hub_daemon and hub_rf (`payload/source/hub_log.h`), set with the
`log_level` action of `POST /system` (1.10), the web app (Settings, System, Log detail) or the legacy UI: `0` errors and warnings, `1` default
(start and stop, activity switch steps and who asked for them, links, battery reports, errors; no line per key), `2`
developer (also a line per key press, MQTT and HBUS details), `3` debug (also the
radio frames and sync requests of hub_rf, and the debug flag below). hub_btstack only follows the
debug flag. `init.sh` cuts `/tmp/harmony-init.log` and `/tmp/harmony-network.log` at 64 KB and keeps
the last 16 KB in `<log>.1` at levels 0 and 1, at 256 KB keeping 64 KB at levels 2 and 3;
`GET /api/logs` adds the end of `<log>.1` when the live file holds less than 12 KB. Going back
from level 2 or 3 to 0 or 1 cuts a log over 64 KB at the next check (within 20 s): fetch the log
first. Level 0 hides only the lines that have a level: start-up, version, time sync and OTA progress
lines of hub_daemon and hub_rf still print. hub_btstack keeps its older part in
`/tmp/hub-btstack.log.old`, which `/api/logs` does not read.

**Debug logs.** While `/data/harmony/debug_logging.conf` (or `/data/harmony/bt_remote_debug`)
exists on the Hub, two more logs are written. The file is level 3: saving level 3 makes it, a
lower level removes it, and a file made by hand wins over the saved level when hub_daemon or
hub_rf start. `touch` the file over SSH to turn them on and `rm` it
to turn them off; no restart is needed. Both are in RAM (`/tmp`, gone after a reboot) and are not
served by `/api/logs`: read them over SSH.
- `/tmp/bt_sent.log`: one line per Bluetooth command that `hub_daemon` hands to `hub_btstack`
  (device, command, action, HID page and usage, result). At 64 KB it becomes `/tmp/bt_sent.log.1`.
- `/tmp/key_trace.log`: one line per key from a remote that goes to a Bluetooth device, with the
  time the key spent in each part of the Hub, in milliseconds:
  ```
  21:04:07.512 KBD_DOWN 4F      rf>daemon=1 daemon=1 pipe=0 bt=1 total=3 ms
  ```
  `rf>daemon`: from `hub_rf` receiving the key from the remote until `hub_daemon` took it from
  the key channel. `daemon`: until `hub_daemon` wrote the command to the key pipe. `pipe`: until
  `hub_btstack` read it. `bt`: until the report was handed to the Bluetooth stack; the line ends
  with `(waiting in the report queue)` when the stack did not take the report at once. `total`:
  from `hub_rf` to the stack. The time on the radio link before `hub_rf` and after the stack is
  not in it. At 256 KB the file becomes `/tmp/key_trace.log.1`.

### 1.8 Hub Assets & Icons
#### `GET /api/icons`
Returns list of available device and activity PNG icon filenames: the stock icons, then the
uploaded ones (`/data/harmony/custom_icons`).
- **Response `200 OK`**:
  ```json
  [
    "tv.png",
    "receiver.png",
    "gamepad.png",
    "apple_tv.png"
  ]
  ```

#### `GET /api/icons/archive` (also `HEAD`, and `GET /assets/icons.tar.gz`)
The stock icon archive (`icons.tar.gz` from `/cache`, `/data/harmony` or the web UI folder) as
`application/gzip`; `404` when the Hub has none.

#### `GET /api/custom-icons`
Lists the uploaded icons, as an array: `[{"filename", "url", "size", "type", "id"}]` (`type`
`activity` or `device` when the file name tells it).

#### `POST /api/custom-icons`
Uploads one PNG: `{"type": "activity", "id": "12", "image_base64": "<base64 PNG>"}` (or `name`
instead of `type` and `id`; `data` instead of `image_base64`). Stored as `<type>_<id>.png` (or
`custom_<name>.png`) in `/data/harmony/custom_icons/`, and `hub_rf` is asked to send it to the
paired touchscreen remotes. Reply `{"ok": true, "filename", "url", "size"}`; `400` for a missing
field or data that is not a PNG image, `413` when the decoded image is larger than 16 KB, `507`
when the upload would give more than 128 uploaded icons or more than 512 KB of them (an icon of
the same name is replaced and does not count).

#### `DELETE /api/custom-icons?filename=<file>` (or `?type=<type>&id=<id>`)
Deletes an uploaded icon. Reply `{"ok": true, "deleted": "<file>"}`.

#### `GET /api/custom-icons/proxy-fetch?url=<http or https URL>`
Admin only. The Hub downloads the image at that URL itself and returns it as `image/png`, so the
web UI can take an icon from another site. Only `http://` and `https://` URLs; `502` when the
download fails or takes longer than 20 s, `413` when the file is empty or over 2 MB.

### 1.9 System Settings
#### `GET /api/settings`
Returns global hub settings from `/data/harmony/config/settings.json`.
- **Response `200 OK`**:
  ```json
  {
    "ok": true,
    "hub_name": "Living Room Hub",
    "dry_run": false,
    "ntp_server": "",
    "timezone": "Europe/Amsterdam",
    "led_mode": "green",
    "led_ack": false,
    "led_night_enabled": false,
    "led_night_start": "22:00",
    "led_night_end": "07:00",
    "led_night_now": false,
    "mdns_enabled": true,
    "legacy_enabled": false,
    "update_repo": "",
    "update_repo_default": "https://raw.githubusercontent.com/Harmony-NG/harmony-ng/ota4",
    "auto_update_check": true,
    "custom_icon_max_bytes": 16384,
    "custom_icon_max_count": 128,
    "custom_icon_max_total_bytes": 524288
  }
  ```
  - `custom_icon_max_bytes` (default `16384`, bounds `4096..262144`), `custom_icon_max_count`
    (default `128`, bounds `16..2048`), `custom_icon_max_total_bytes` (default `524288`, bounds
    `131072..67108864`): custom icon upload limits (3.11 / `/api/custom-icons`). Values above the
    internal flash defaults require active USB storage (`/cache/kernel6/usb-storage`); otherwise
    `POST /api/settings` refuses them with `400`, and uploads fall back to the flash defaults if
    USB storage is removed. RF remotes still enforce `RF_ICON_MAX_BYTES = 16384` (16 KB) per icon,
    so larger icons only display in the web UI.
  - `update_repo_default`: the official stable branch of the Hub's platform: `ota4` on a v4 Hub,
    `ota4-time64` on a v4-time64 Hub (uClibc-ng 1.0.59, which refuses the `ota4` manifests). A
    client that reads the update source itself reads this branch (and `ota-beta` or
    `ota-beta-time64` on the beta channel), never a fixed URL.
  - `update_repo` (default empty, meaning `update_repo_default`): the update source. `update.sh`
    (update check, update apply, remote OTA, Ethernet driver download) and the remote OTA in
    `hub_rf` use it when a request names no `repo`. It must be an `http://` or `https://` URL of
    letters, digits and `- _ . / : @ ~`; anything else is refused with `400`. For a
    `raw.githubusercontent.com/<owner>/<repo>/...` source the version check falls back to that
    repo's GitHub releases; for any other mirror it has no fallback.
  - `auto_update_check` (default `true`): the Hub checks by itself whether a new release is out,
    once a day and a few minutes after it starts (2.2, "The Hub's own check"). The check reads one
    small public file from the update source (`VERSION`) and sends nothing about the Hub: no id,
    no version, no setting (the project collects no telemetry). It never installs anything. Off:
    the Hub checks only when a client asks (`POST /api/update-check`).
  - `dry_run`: while `true`, `hub_daemon` simulates its outputs: nothing goes out over infrared,
    Bluetooth or MQTT, the sends are only logged. It is the state of the running daemon (set
    here, or by starting `hub_daemon` with `--dry-run`), not a stored setting: it is never stored
    as `true`, so the Hub always starts with it off (after a restart or reboot real commands go
    out again).
  - `ntp_server` (default empty, meaning `pool.ntp.org`): the time server `hub_daemon` takes when it
    starts; a new value is stored at once but used only after the next restart of `hub_daemon`.
  - `mdns_enabled` (default `true`): the mDNS responder (1.11). Changing it starts or stops the
    responder at once.
  - `legacy_enabled` (default `false`): the Logitech protocol shim on port 8088 and its SSDP
    responder (1.12). Changing it opens or closes the port at once; turning it off also closes
    every client connected to it.
  - Time sync: `ntp_server` (empty means `pool.ntp.org`) is the time server asked first; the public pools
    (`pool.ntp.org`, `0.pool.ntp.org`, `1.pool.ntp.org`, `time.cloudflare.com`,
    `time.google.com`) follow. A correction of up to an hour from one server is applied at once
    (one server can still move the clock by up to an hour in each round). A larger step, and the
    first time after a boot, needs two servers at different addresses that agree within 5 s;
    until then the clock is not stepped. When the clock is not set and only one server answers,
    its time is used for now if it is not later than the firmware's build date (UTC) plus 5 years.
    Rounds: every 20 s while the clock is not set; while a time from one server is not checked yet
    or a step was refused, every 5 minutes for the first hour, then once an hour; otherwise every
    4 hours.

#### `POST /api/settings`
Updates global hub settings.
- **Request Body**:
  ```json
  {
    "hub_name": "Living Room Hub",
    "dry_run": false,
    "ntp_server": "pool.ntp.org",
    "timezone": "Europe/Amsterdam",
    "led_mode": "green",
    "led_ack": false,
    "led_night_enabled": false,
    "led_night_start": "22:00",
    "led_night_end": "07:00",
    "led_night_now": false,
    "mdns_enabled": true,
    "legacy_enabled": false,
    "auto_update_check": true
  }
  ```
  *Note: `led_mode` sets the Hub's front light while it runs normally: `"green"` (default), `"amber"` (`"orange"` is read as amber), `"red"` or `"off"`. The light flashes green fast while it pairs a remote and alternates red and green slowly during an RF firmware update, then returns to this setting. A pairing that times out or a failed update flashes red slowly for 5 s first. The older values `"always_on"` (green) and `"always_off"` (off) are still accepted, and `"flashing_fast"` and `"flashing_slow"` now mean green.*
  *Note: `led_ack` (default `false`): when `true` and `led_mode` is not `"off"`, the Hub briefly blinks the front light dark for 60 ms (at most once every 180 ms) when a command is accepted. Ignored during dry-run or while pairing/update holds `/tmp/hub_led_busy` (flags older than 5 minutes are treated as stale).*
  *Note: `led_night_enabled` (default `false`), `led_night_start` and `led_night_end` (`"HH:MM"`, local time in `timezone`; default `"22:00"` and `"07:00"`): the front light is off from the start minute until the end minute, also when the window passes midnight. Pairing, a remote's update and a Hub update still use the light in the window. The window needs a set clock: until the Hub has the time from NTP the light keeps the `led_mode` colour. A time that is not `HH:MM`, and an enabled window that starts and ends at the same minute, get `400`. `led_night_now` (read only) says whether the window keeps the light off now. Every state the light can show: [HUB_LED.md](HUB_LED.md).*
  *Note: `timezone` accepts standard IANA timezone identifiers (e.g. `"Europe/Amsterdam"`, `"America/New_York"`, `"Asia/Tokyo"`) or explicit POSIX TZ strings (e.g. `"CET-1CEST,M3.5.0,M10.5.0/3"`). An `Area/City` name the Hub's table does not know is refused with `400` (it used to run as Central European time). A rule hour above 24 in a POSIX string (`M3.4.4/26` for Israel in tzdata) runs as 24: the C library of the Hub and the remotes refuses more.*
  *Note: `led_mode` is stored as sent, without a check: a value the Hub does not know shows green. Fields left out keep their stored values.*
  *Note: `hub_name` also updates the Hub's system hostname (`/etc/hostname`) and DHCP client hostname (`udhcpc -x hostname:...`). ASCII alphanumerics are kept, runs of other characters become `-`, leading/trailing `-` are stripped, and the result is capped at 63 characters (empty or `"Harmony Hub"` becomes `"HarmonyHub"`). When the resulting hostname changes, `udhcpc` is restarted in the background after a 1 s delay so the HTTP response is sent first.*
- **Response `200 OK`**: `ok` plus every setting after the save, in the same form as `GET /api/settings`. An empty `hub_name` is ignored (the stored name is kept). The Hub keeps up to 63 bytes of `hub_name`: a longer name is cut on a UTF-8 character boundary.
- **Response `500`**: the settings could not be stored (flash full).

#### `POST /api/bt/reconnect` or `POST /bt/reconnect`
Triggers on-demand Bluetooth host reconnection supervision. `target` (also accepted as `bdaddr` or `deviceId`) must be a Bluetooth address `XX:XX:XX:XX:XX:XX` or be left out (the default host); anything else answers `400`. `duration` (default 30 s) and `delay` (default 0) are capped at 3600 s. The Hub stops trying `duration` seconds after the start, or earlier after its 25 attempts (about two minutes) when no activity runs.
- **Request Body (optional)**:
  ```json
  {
    "target": "XX:XX:XX:XX:XX:XX",
    "duration": 30,
    "delay": 2
  }
  ```
- **Response `200 OK`**: `{"ok": true, "message": "Bluetooth reconnect triggered"}`

### 1.10 System Actions
Answers of the actions below:
- `reboot`: `{"ok": true, "message": "Rebooting hub now"}`; `409` while a firmware update runs
  or the services restart after it (`updating` of `GET /api/update-status`, 2.1).
- `factory_reset`: `{"ok": true, "message": "Factory reset initiated. Reverting to stock firmware and rebooting."}`;
  `400` without `"confirm": "RESET"`; `409` on Linux 6.18 (use `tools/rollback_kernel6.py` over SSH)
  or when the last update could not write the kernel.
- `mqtt_publish`: only `topic` and `payload` are read. `retain` is ignored: the message goes out
  with QoS 0 and is not retained. An empty `payload` is sent as `cmd`. The answer is
  `{"ok": true}` also when MQTT is off or `topic` is empty, so it does not tell whether anything
  was published.
- A fifth action, `auth`, turns authentication on or off and sets the admin account (11.6).
- `log_level`: `logLevel` is `0` to `3` or its name (`error`, `default`, `developer`, `debug`;
  `quiet` for `0`). It is saved in `/data/harmony/config/log_level`, applied to hub_daemon at once
  and sent to hub_rf. Answers `{"ok": true, "log_level": 2, "log_level_name": "developer",
  "debug_logging": false, "rf_applied": true}` (`rf_applied` false when hub_rf did not take it; it
  reads the saved level when it starts). Any other value: `400`, nothing changes. Without
  `logLevel` the action only reads the level (no `rf_applied`). The old action `debug_logging` with
  `debugLogging` true or false sets level 3 or 1. `500` when the file cannot be written.
- An unknown or missing `action` answers `200` `{"ok": true}` and does nothing.

#### `POST /api/system-action` or `POST /system`
Executes system maintenance operations.
- **Reboot**:
  ```json
  {"action": "reboot"}
  ```
  The `200` says that the restart was asked for. `safe_reboot.sh` does not restart a Hub on an
  installed update whose new system lacks a driver package the Hub needs (its data on a USB stick, a
  USB Wi-Fi adapter in use) and that cannot be fetched now: the old system runs on, and the reason is
  the update's error (`update_state` `failed` with `update_error` in `GET /api/update-status`). The next restart tries again.
- **Factory Reset** (runs `factory_reset.sh` on the Hub, the same script `tools/factory_reset.py` uses): on stock-kernel Hubs, reverts to the stock Logitech firmware (stock `rcS.local` and `/etc/network/interfaces` back) and deletes `/data/harmony` (devices, activities, button maps, accounts and tokens, MQTT settings, Bluetooth keys), the Wi-Fi configuration and SSH access, then reboots. The stock firmware's own data stays. On Linux 6.18 Hubs, this action is blocked (`409`; use `tools/rollback_kernel6.py` over SSH). Save a backup first:
  ```json
  {"action": "factory_reset", "confirm": "RESET"}
  ```
  Answers `500` when the reset script is not installed where the Hub runs it.
- **MQTT Direct Publish**:
  ```json
  {
    "action": "mqtt_publish",
    "topic": "harmony/hub/custom",
    "payload": "{\"test\":1}"
  }
  ```
- **Authentication**: `{"action": "auth", "authEnabled": true, "authUsername": "admin", "authPassword": "..."}`
  sets the first admin account; a request that turns authentication on also answers `auth_enabled`
  and `to_check`, the accounts and access tokens to check (11.1).

---

### 1.11 Discovery (mDNS / DNS-SD)
The Hub advertises itself as `_harmony-ng._tcp.local.` on port 8089 (capability flag `mdns`,
setting `mdns_enabled`), so Home Assistant and `avahi-browse -r _harmony-ng._tcp` find it without
an address. The responder runs inside `hub_daemon` on UDP 5353 (multicast group 224.0.0.251,
unicast replies when the query asks for them); it probes for its names before announcing, announces
twice at start, re-announces on an IP change (polled every 10 s) and on a change of any TXT value,
and sends a goodbye (TTL 0) on a clean stop.
- Instance name: `hub_name` with characters outside `[A-Za-z0-9 _-]` replaced by `-`
  (`Harmony Hub` when empty); on a name conflict the hub id is appended. Consumers identify a Hub
  by the TXT `id`, never by the instance name or hostname.
- Hostname: `harmony-ng-<hub_id>.local.` with an A record for the active interface (no AAAA).
- TTLs: 120 s for A and SRV, 4500 s for PTR and TXT. Known-answer suppression for the PTR.
- TXT record, keys in this order:

  | Key | Value |
  | --- | --- |
  | `id` | `hub_id` (factory unit id) |
  | `ver` | firmware version (`HARMONY_VERSION`) |
  | `api` | `api_version` (2) |
  | `auth` | `1` when authentication is enabled, else `0` |
  | `mqtt` | `1` when MQTT is enabled and a broker host is set, else `0` |
  | `topic` | MQTT base topic, only when `mqtt=1` |
  | `legacy` | `1` when the Logitech protocol shim (1.12) is enabled, else `0` |
  | `name` | raw `hub_name`, for display |
  | `ram_mb` | optional, last: exactly `32` or `64`, the class of `mem_total_kb` (1.2); left out when the total is unknown or outside both bands. Like every field here it goes to everyone on the network, without a login |

### 1.12 Logitech protocol compatibility (port 8088, SSDP)
With `legacy_enabled` on (capability flag `legacy`), `hub_daemon` speaks the stock Logitech Hub
protocol on port 8088, as Home Assistant's core `harmony` integration (aioharmony 1.0.8) and other
stock clients expect, and answers SSDP searches so the core integration discovers the Hub. Off by
default. Port 8088 is never authenticated: the stock protocol has no authentication, so enable it
only on a trusted network. The daemon's own API on 8089 (sections 1 to 11) is unchanged; both
integrations can be used at the same time.

`HomeAssistant` devices (12.3) are not listed in the `config` object, nor among an activity's
devices or controls, and the channel device is never one of them (12.1).

**Authentication on 8089 does not cover 8088.** With the shim on, any client on the LAN can read the
inventory, start and stop activities and send any device command through 8088 without credentials,
even when authentication is enabled for 8089. Leave `legacy_enabled` off unless the core `harmony`
integration is needed.

- `POST /` on 8088 (body `{"id ":1,"cmd":"setup.account?getProvisionInfo","params":{}}`, the
  trailing space in `id ` is what the client sends) answers the provisioning object:
  `{"id":1,"code":200,"msg":"OK","data":{"activeRemoteId":"<id>","hubSwVersion":"<version>",
  "discoveryServer":"https://svcs.myharmony.com/Discovery/Discovery.svc","hubName":"<hub_name>",
  "accountId":"0","email":""}}`. `activeRemoteId` is the client's unique id for the Hub: the stock
  `remoteId` from `/data/luaworks/provision/preferences` when that file survived the harmony-ng
  install (a user migrating from stock keeps the core integration's entry), else a stable number
  derived from `hub_id`. A bare TCP connect without data (the client's probe) is accepted quietly.
- `GET /description` on 8088: the UPnP device description (`deviceType`
  `urn:myharmony-com:device:harmony:1`, `manufacturer` Logitech, `friendlyName` = `hub_name`,
  `modelName` Harmony Hub, `UDN` `uuid:<v5 of hub_id>`, `serialNumber` = `hub_id`). Any other
  path is `404`.
- WebSocket on `ws://<hub>:8088/?domain=svcs.myharmony.com&hubId=<activeRemoteId>`. Requests are
  `{"hubId":"<activeRemoteId>","timeout":5,"hbus":{"cmd":"<mime>?<command>","id":"<uuid>",
  "params":{...}}}`, replies `{"cmd":"<cmd>","id":"<id>","code":200,"msg":"OK","data":{...}}`
  (`code` is a number; unknown commands get `404`). A digest notify is sent right after the
  upgrade. Commands:

  | `cmd` | Reply `data` |
  | --- | --- |
  | `vnd.logitech.harmony/vnd.logitech.harmony.engine?config` | the stock configuration object built from `devices.json` and `activities.json` on every request: `activity[]` (with the `-1` `PowerOff` entry last), `device[]` with `controlGroup[].function[].action` as a JSON-encoded string, `global.timeStampHash` `<inventory_version>;<activeRemoteId>`. Ids are the daemon's ids when numeric, else a stable CRC32-derived number (mapped back on `runactivity` and `holdAction`) |
  | `...?getCurrentActivity` | `{"result":"<activity id>"}`, `"-1"` when idle |
  | `harmony.activityengine?runactivity` (`activityId`, `"-1"` = power off) | `{}` with `code` 200 at once (`500` "Unknown activity"), then the start sequence below. A request while a transition runs is acknowledged the same way and takes over from it (REST 4.3): its frames follow, and the request it took over gets no `startActivityFinished` |
  | `...?holdAction` (`status` `press`, `hold` or `release`; `hold` is the held key's heartbeat, as `"action": "hold"` of 5.1; any other value counts as a new press; `action` with `::` for `:`) | no reply on success; `code` 500 reply on error; `code` 403 for a command of a `HomeAssistant` device or an `ha` command of a Combined device (12.1), nothing sent. Same press, hold and release path as `send_command` on 8089 |
  | `harmony.engine?changeChannel` (`channel` digits) | `{}`; the digits go to the first device of the running activity with digit commands, 200 ms apart; `500` without one; `403` when a digit is an `ha` command of that device (a Combined device, 12.1), nothing sent |
  | `setup.sync?None` | `{}` |
  | `vnd.logitech.connect/vnd.logitech.statedigest?get` | the digest: `activityId`, `activityStatus` (0 idle, 1 starting, 2 running, 3 stopping), `configVersion` (changes when the inventory changes), `syncStatus` 0, `hubSwVersion`, `runningActivityList`, and the other stock fields |
  | `connect.discoveryinfo?get` | `friendlyName`, `remoteId`, `hubId`, `current_fw_version`, `protocolVersion` |

- Activity start sequence for a `runactivity` request whose `id` is M (the request's id, not the
  activity's): the `code` 200 reply; on the first
  step a `{"type":"connect.stateDigest?notify","data":{...activityStatus 1...}}` to every 8088
  client (`activityStatus` 0 when the transition is a power off, so `3` only shows in a
  `statedigest?get` reply); per step `{"cmd":"harmony.engine?startActivity","id":M,"code":100,
  "msg":"OK","data":{"done":n,"total":m}}` to the requester; on completion
  `{"cmd":"harmony.engine?startActivity","id":M,"code":200,"msg":"OK","data":{}}` to the requester, then `{"type":"harmony.engine?startActivityFinished",
  "data":{"activityId":"<id>","errorCode":"200","errorString":"OK"}}` and a final digest notify
  (`activityStatus` 2, or 0 after a power off) to every 8088 client. Switches made elsewhere (the
  remote, the web UI, 8089 clients, MQTT) produce the notifications only, so stock clients follow
  them. A config change produces a digest notify (new `configVersion`) so clients refetch.
- SSDP: `M-SEARCH` for `ssdp:all`, `upnp:rootdevice` or `urn:myharmony-com:device:harmony:1` on
  239.255.255.250:1900 is answered with `LOCATION: http://<ip>:8088/description`, `ST`, `USN:
  uuid:<uuid>::urn:myharmony-com:device:harmony:1`, `CACHE-CONTROL: max-age=1800`; `NOTIFY
  ssdp:alive` on enable, on an IP change (polled every 10 s) and every 900 s, `ssdp:byebye` on
  disable and at shutdown. A search for `upnp:rootdevice` gets `USN:
  uuid:<uuid>::upnp:rootdevice`; one for `ssdp:all` is answered with the
  `urn:myharmony-com:device:harmony:1` `ST`. Only searches from a private address are answered;
  one from a public address gets no reply.

### 1.13 Key Latency
#### `GET /api/latency`
How long the keys of RF remotes take from the radio to the device, measured by the Hub on every
key (always on, a few stores per key). Times are `CLOCK_MONOTONIC` in ms, the same clock in
`hub_rf` and `hub_daemon`. A key counts once, at its press or tap (a hold or a release starts
nothing), when its command starts:
- infrared: the first frame on the I2S bus (the start ioctl returned), after the frame of a key
  before it has gone out and the code was encoded;
- Bluetooth (`bt`): the command written to `hub_btstack`'s key pipe;
- HTTP and TCP devices (`ip`): the request starts (its address checked, before the connection).

Phases, in ms:
- `rf`: `hub_rf` read the key's RF packet from `/dev/rfspi` until it handed the key to the key
  channel (5.3): its parsing, the acknowledgement to the remote, the dispatch queue, the map
  lookup. For a key that binds a `longPress` or a `doublePress` this includes the wait for the
  press to be decided (counted from the key-down it decided, INPUT_MODEL.md);
- `send`: the hand-over until the command starts: the key channel, the send lock, a frame of
  another key still on air, encoding;
- `total`: the RF packet until the command starts. The radio time before `hub_rf` and the time
  on air after the start are not in it.

Keys are grouped by path, `fast` (neither `longPress` nor `doublePress`: sent on key-down) or
`disambiguated`, and by transport `ir`, `bt` or `ip`: six groups, always all of them. Not
counted: keys that start an activity or another action, plugin and Home Assistant commands,
sequences, keys in dry run (nothing goes out), and keys `hub_rf` sends over REST when the key
channel is down. A key from an older `hub_rf` (no `dts`) counts in `total` only.

- **Response `200 OK`**:
  ```json
  {
    "window": 64,
    "stale": 0,
    "groups": [
      {
        "path": "fast", "transport": "ir", "count": 37,
        "rf":    {"count": 37, "min": 2, "p50": 3, "p95": 6, "max": 11},
        "send":  {"count": 37, "min": 4, "p50": 7, "p95": 18, "max": 95},
        "total": {"count": 37, "min": 6, "p50": 10, "p95": 23, "max": 99},
        "recent": [
          {"button": "VolumeUp", "rf": 3, "channel": 1, "send": 7, "total": 10, "ageMs": 5120}
        ]
      }
    ]
  }
  ```
  (five more groups follow: `fast` `bt` and `ip`, `disambiguated` `ir`, `bt` and `ip`.)
  `count` of a group: its keys since `hub_daemon` started or the last reset; `count` of a phase:
  the keys with that phase known. `min` and `max` cover all of them, `p50` and `p95` (nearest
  rank) the last `window` keys of the group; `null` without a key. `recent`: the last 8 keys of
  the group, the newest first, with `channel` (the key channel alone, part of `send`) and `ageMs`
  (since its command started); a phase is `null` when unknown. `stale`: presses and taps
  `hub_daemon` skipped because they were more than 1000 ms old when they arrived (5.3).

**How to measure.** `DELETE /api/latency`, press the keys to measure a few times each, then
`GET /api/latency`. A high `rf` on `fast` keys points at `hub_rf` (a busy radio link, a config
push), a high `send` at `hub_daemon` (an activity sequence holding the send lock, a long infrared
code of the key before). The Hub's clock has whole milliseconds: a phase of 0 is under 1 ms.

#### `DELETE /api/latency`
Starts every count again (also `stale`) and answers the empty object, as `GET`. Both routes need
the admin role (11.5).

## 2. Firmware & OTA Updates

### 2.1 Update Status
#### `GET /api/update-status`
Returns running version, commit hash, build date, architecture, and whether an update is pending.
- **Response `200 OK`**:
  ```json
  {
    "ok": true,
    "current_version": "1.0.4",
    "version": "1.0.4",
    "local_version": "v1.0.4 (a1b2c3d)",
    "remote_version": "v1.0.4",
    "commit": "a1b2c3d",
    "build_time": "Oct 21 2026 13:00:00",
    "fw_version": "4.15.600",
    "firmware": "4.15.600",
    "rf_version": "0x20 CC2544",
    "bt_version": "BTstack v1.5 (UART)",
    "arch": "mips (AR9330)",
    "update_available": false,
    "last_check": 1762380000,
    "ota_installable": true,
    "release_url": "https://github.com/Harmony-NG/harmony-ng/releases/tag/v1.0.4",
    "next_major_version": "",
    "channel": "stable",
    "channel_value": "stable",
    "channel_pr": null,
    "channel_branch": null,
    "dev_channel_available": true,
    "dev_channel_allowed": true,
    "dev_channel_refusal": null,
    "build": {"kind": "release", "dev": false, "pr": null, "branch": null, "commit": "a1b2c3d", "version": "1.0.4"},
    "updating": false,
    "update_state": "idle"
  }
  ```
  `ota_installable` is `false` when the release in `remote_version` is shown but not installed as
  an online update: another major version (a new system: the release bundle installs it), or a
  release published with `scripts/publish_ota.py --install-tool-only` (its `release.json` says so,
  and its signed manifest has `"ota_installable": false`, which `update.sh apply` refuses).
  Hubs on 3.0.0 or older do not read that flag and install such a release of their own major
  version. `release_url` is the release's page on GitHub, for the notice; it is always built from
  the version (`release.json` is not signed, and counts only when its `version` is the one found).
  `next_major_version` is the next major release (v4, the Linux 6.18 system) when the v3 branch
  names one in `VERSION_V4` (it has a branch of its own, `ota4`, from the final 4.0.0 on
  `ota4-time64`; the newer of the two counts), else `""`: shown, and installed with the release
  bundle only. `channel` is the update channel (`POST /api/update-channel`):
  `stable`, `beta`, or a development channel (2.4) `nightly`, `pr` or `branch`; `channel_value` is
  its canonical value (`stable`, `beta`, `nightly`, `pr:317`, `branch:fix-x`), `channel_pr` the pull
  request number and `channel_branch` the branch folder name (else `null`). On a development
  channel `release_url` is the pull request page, the commits of `main`, or on a branch channel the
  commit of the installed build of that branch (`https://github.com/Harmony-NG/harmony-ng/commit/<sha>`,
  from its signed manifest, which `update.sh` keeps in `/data/harmony/installed_build`), else the
  repository's branch list (the channel value is the folder name, `/` as `-`); a development build
  has no release page. `next_major_version` is `""`.
  `dev_channel_available`: the firmware has a development key (it can follow development builds);
  `dev_channel_allowed`: a development channel may be chosen now (a key and authentication on);
  `dev_channel_refusal`: why not, else `null`. `build` is the build this firmware is, set when it
  was compiled: `kind` `release`, or `nightly`, `pr`, `branch` for a development build (`dev`
  `true`: its version has a fourth field, `x.y.z.N`), `pr` or `branch` for those kinds, the
  `commit` and the `version`.

  `last_check` is when the last update check got an answer from the update source (a Unix time;
  the Hub's own check, a client's `POST /api/update-check`, or a client that gave the version),
  `null` when none did since the Hub started: the Hub keeps it in RAM, never on flash, so a
  reboot forgets it until its own check a few minutes later. A check made before the clock was
  set keeps the time before it. A client that finds it older than a day, or `null`, or absent (a
  Hub from before the Hub's own check) may ask for a check (2.2).

  `update_available` follows the same rule as `update.sh` (`payload/source/ota_channel.h`,
  `ota_offer_rule`): a newer version (every field compared: `4.0.0 < 4.0.0.57 < 4.0.1`); back from a
  development build on `stable` or `beta`, the release of its base or a newer one (`4.0.0` over
  `4.0.0.57`, a lower version); on a development channel right after the change (the one-shot
  marker, 2.4), any other build of that channel, also an older one. A client that compares versions
  itself misses the way back: use `update_available`.

  `update_state` is the state of the last `POST /api/update-apply` since the Hub started:
  - `running`: `update.sh apply` downloads and installs (`/tmp/hub_updating.flag` exists and the
    run started less than 30 minutes ago, counted on the uptime clock, which SNTP does not step).
    `update_step` is the last line of its output, untranslated, when it has one.
  - `restarting`: the update is installed and the Hub services restart (`init.sh restart`, no
    reboot; the Linux 6.18 kernel step reboots instead); until then the old daemon answers.
    `update_target` is the version installed: newer, the same (a repair of the running version
    after a failed kernel write, `kernel_incomplete`: `update_target` equals `current_version`) or
    lower (back from a development build); all three report `restarting`. The state ends when the
    new daemon starts (it removes the state file before it answers anything), or after 10 minutes
    of uptime when none starts: from then on `current_version` tells whether the new version runs.
  - `failed`: the update ended with an error and nothing or not all was installed. `update_error`
    is its first error line (`[-] ...`, the cause), untranslated. Every failed run ends with
    `[-] The software update ended with exit code N.`, which is the only one when the run was
    killed.
  - `idle`: no update since the Hub started, or the update ended (compare `current_version` with
    the version before). An `update.sh` from a release before `update_state` writes no state (it
    runs the first update to this release, and reboots the Hub at its end): there the update
    reports `running` while it runs and `idle` after it, whether it failed or not.

  `updating` is `true` for `running` and `restarting`, here and in `GET /api/status`. While it is
  `true`, a second `POST /api/update-apply` gets `409` with `"status": "busy"` and a reboot through
  `POST /api/system-action` gets `409`.

  `update_run` is the id of the apply the state belongs to: an opaque string of 1 to 40 letters,
  digits and `-` (today a random UUID), compare it for equality only. It is written once when the
  apply starts (`POST /api/update-apply`, the command-channel action `update_apply`, or
  `update.sh apply` started on the Hub) and stays the same through `running`, `restarting` and
  `failed`; the next apply gets another one, also within the same second or after a daemon
  restart. It is present whenever the Hub has a record of the last apply (`running`,
  `restarting`, `failed`, and `idle` while that record is still there, for example a run that
  passed its 30 minutes) and absent when there is none (no apply since the Hub started, or the
  new daemon removed the record after a restart). Two applies that fail with the same
  `update_error` are two changes because their `update_run` differs, even when the first `failed`
  was never seen ending. An `update.sh` from a release before `update_run` writes no id, so the
  first update to this release can show `running` with an id and then the next state without it.

  Without polling: `updating`, `update_state`, `update_run`, `update_target` and `update_error`,
  and what the last check found (`update_available`, `remote_version`, `last_check`), are also in
  the hub object (`GET /api/status`, the snapshot's `hub` 10.14, the retained MQTT `<base>/hub`
  8.1), and each change is pushed: the WebSocket event `update_state` (10.13d) and a new
  `<base>/hub`. So a release the Hub's own check finds reaches every client without a request.
  The Hub sees a change when `update.sh` writes its state file (at once) and at least once a
  second; `restarting` is pushed when `update.sh` writes it, about a second before `init.sh` stops
  the old daemon, and the new daemon's snapshot and first `<base>/hub` carry the state after the
  restart. This object as it is (with `update_step`
  and the version fields) is also the reply of the command-channel action `update_status`
  (WebSocket 10.6a, MQTT `<base>/cmd` 8.1), which reads the state only and runs nothing.
  `kernel_incomplete` is `true` after an update whose Linux 6.18 kernel write failed twice
  (`/tmp/harmony_kernel_incomplete`): the kernel partition holds no bootable kernel. Until an
  update writes the kernel, `update_available` stays `true` (the same version may be applied
  again; the restarted daemon already reports it), and every route that ends in a reboot answers
  `409` with an `error` naming the kernel: `POST /api/system-action` with `reboot` or
  `factory_reset`, `POST /api/wifi-save` with `"apply": "reboot"` (nothing saved), and
  `POST /api/usb-storage` with `"action": "setup"` (nothing changed). When the
  update installed the package but did not write the kernel and the old system stays whole
  (`/data/harmony/kernel_retry`, on flash: it survives a restart; it holds that release's version
  and counts only while that version runs), `update_available` stays `true` the same way,
  `kernel_incomplete` is `false` and the Hub may be restarted; the mark goes when an update records
  its version or writes the kernel, or when an update finds one of another version. A run that writes nothing on a kernel partition
  an earlier run left incomplete keeps it incomplete. `tools/install_kernel6.py` writing the
  kernel from a PC removes both marks; when its write fails after the erase it sets
  `/tmp/harmony_kernel_incomplete`. A failed download, signature check or lack of room for
  the system image stops the update before anything is installed (`failed`, version unchanged).
  **Room**: every room check keeps four erase blocks of the flash free beyond its estimate (256 KB
  on the Hub): JFFS2 needs them for its garbage collection, and a write into them fails although
  `df` still shows free space. Before measuring, the update removes the web UI files no page loads
  (bundles left by earlier installs). When the update still does not fit and removing the icon
  archive (`/cache/icons.tar.gz`, about 2 MB) makes it fit, that archive goes, and the log says so.
  It is decided once, with the system image and the package both counted: a system image that fits
  only without the archive waits in RAM until the package's room check, and is copied to flash
  only after it.
  No update source publishes it (it holds Logitech's icons): `build/deploy_hub.py` builds it
  again on the PC from the official remote firmware and copies it to a Hub that lacks it, once
  there is room (for example with the data on a USB stick). An update that would not fit anyway
  removes nothing.
  **Going back by itself** (`/data/harmony/update_trial.sh`): an installed update is on trial until
  `hub_daemon` answers `/health`, `hub_rf` answers on its local port and `hub_btstack` runs, all for
  2 minutes without a restart. `hub_rf` and `hub_btstack` count only when they worked before the
  update and are not turned off. If that has not happened 10 minutes after the services started, or
  at the start after three starts without it, the Hub puts the previous programs, scripts and
  settings back and starts them. So it does at a start that cannot put every new file in place
  (2.3). Changes made to the settings during the trial are lost then: a
  setting that was added goes, an access token or account that was removed and a password that was
  changed are valid as before, and a Bluetooth host or remote paired meanwhile has to be paired
  again. The running activity and the record of the apps on the remotes stay, and the remotes get
  their configuration again. The web UI, the network settings (Wi-Fi, Ethernet), plugins, and the
  Linux 6.18 kernel and root file system stay as they are. During the trial the previous files are
  in `/data/harmony/update_prev` (hard links: beyond the update's own room it takes only the
  settings and 64 KB kept for going back), and `update_state` is `idle`. Every update is refused
  then (`failed`), with two exceptions: the version on trial when its kernel was not written or
  its update was cut, and any version while the kernel is incomplete and nothing watches the trial,
  as that Hub must not restart. When there is no room to go back, the new version stays,
  `/tmp/harmony-init.log` says so, and any update can be installed: over SSH or from a PC when it is
  `hub_daemon` that does not run, as there is no web UI then. The Hub does not try again later, as
  that would replace the settings changed since. The version that came back is not on trial, and the Hub installs nothing
  by itself, so it never goes back and forth. An update cannot go back when it crosses to another
  platform, or when the previous files or the settings could not be kept (no room): it is installed
  all the same, and its output or `/tmp/harmony-init.log` says so.

  `update_rolled_back` is there after the Hub went back, until an update succeeds:
  `{"version": "4.0.3", "to": "4.0.2", "reason": "hub_daemon"}`. `version` is the one that did not
  work, `to` the one that runs again, `reason` the service that was not up, `restarts` (one kept
  restarting), `starts` (three starts without success) or `files` (not every new file could be put
  in place). `version` is still offered
  (`update_available`): a client should say what happened rather than offer it as new.
  `fw_version` and `firmware` are the Logitech base firmware read from `/etc/version`.

### 2.2 Check for Updates
#### `GET /api/update-check` or `POST /api/update-check`
Checks for newer release bundles (also answered as `/api/update-check-state`).
- **Request Body** (optional, all fields optional):
  ```json
  {"repo": "https://raw.githubusercontent.com/Harmony-NG/harmony-ng/ota4", "token": "ghp_example", "remote_version": "2.4.2"}
  ```
  - `repo`: the update source, the base URL under which `VERSION`, `manifest.json` and the bundle
    files are published. Default: the official branch of the Hub's platform
    (`update_repo_default`: `ota4`, or `ota4-time64` on a v4-time64 Hub; a v3 source `.../ota`
    is read as that branch). Only the characters `A-Z a-z 0-9 / . :
    - _ @ ~` are taken; any other value is ignored (the default is used).
  - `token`: sent as `Authorization: token <token>` with every download (a private repository).
    Letters, digits, `-` and `_` only, else ignored.
  - `remote_version` (or `version`): a version the client already knows; the Hub then stores it
    as the latest version and downloads nothing. Ignored on a development channel and while a
    development build runs (2.4): the Hub runs its own check (a client's version is a release).
    A client sends it only for a mirror: for the official source `update.sh` picks the branch and
    follows a v4 Hub across to v4-time64 (`VERSION_TIME64`), which no branch the client reads says.
- **Response `200 OK`**:
  ```json
  {
    "ok": true,
    "current_version": "1.0.4",
    "remote_version": "1.0.4",
    "message": "Hub binaries and WebUI are up to date (v1.0.4).",
    "has_update": false,
    "update_available": false,
    "ota_installable": true,
    "release_url": "https://github.com/Harmony-NG/harmony-ng/releases/tag/v1.0.4",
    "next_major_version": "",
    "channel": "stable"
  }
  ```
  For a release that is not installed online (`ota_installable` false, see 2.1), `message` says
  so and names `release_url`. On a development channel while authentication is off: `403`,
  `{"ok": false, "status": "auth_required", "error": "Enable authentication ..."}` (2.4).
  One check of the source runs at a time: a request that comes while another check runs (another
  client, or the Hub's own) waits for it, then checks.
- **Flash**: a check writes `/data/harmony/latest_version`, `update_available.flag` and
  `update_state.conf` only when their content changes; a check that finds what the last one found
  writes nothing on flash. `update_state.conf` no longer holds the time of the check
  (`checkedAt`): `last_check` (2.1) is kept in RAM.

#### The Hub's own check
With the setting `auto_update_check` on (the default, 1.9), `hub_daemon` runs this check by
itself, with the rules of a `POST /api/update-check` that names nothing: the channel (stable,
beta, nightly, a pull request or branch build), the `update_repo` setting, the platform's
branches. It never installs anything, and it changes no update state: a `failed` install stays
`failed` until the next install or reboot.
- **When**: once a few minutes after the daemon starts (3 to 8 minutes, at random), as soon as the
  clock is set (the server certificate check needs it, and a set clock means the network
  answers); then once a day at a time of its own, a second of the UTC day derived from the Hub's
  id (`hub_id`), so that Hubs spread over the day instead of all asking at the same minute.
- **Retry**: a check the source does not answer (no network) is tried again after 30 minutes, then
  after twice as long each time up to 6 hours (plus up to a tenth, at random), or at the daily
  time when that comes first.
- **Never too often**: never less than an hour after the last check of any kind (a client's
  check counts, and so does one from before a daemon restart), never while an install runs or the
  services restart after one.
- **What it sends**: it downloads the source's small public files a manual check reads (`VERSION`,
  and the release notice `release.json` and pointer files on the official branches). It sends
  nothing about the Hub (the project collects no telemetry); the server sees the request as any
  download.
- **What clients see**: a change of `update_available`, `remote_version` or `last_check` is pushed
  (10.13d, `<base>/hub`).
- **Cost**: no extra process; the check runs on a short-lived thread of `hub_daemon`, once a day.

#### `POST /api/update-channel`
Chooses the releases the update check and the online update follow (admin):
`{"channel": "stable"}` (the default: full releases, branch `ota4`), `{"channel": "beta"}` (the
newer of branch `ota-beta`, the pre-releases and drafts, which are tested less, and branch `ota4`),
or a development channel (2.4): `{"channel": "nightly"}`, `{"channel": "pr", "pr": 317}`,
`{"channel": "branch", "branch": "fix-x"}`, or the value itself, `{"channel": "pr:317"}`.
A pre-release of another major version on `ota-beta` is never followed (`ota-beta` carries the
v4 pre-releases; v3 releases, on branch `ota`, have no beta); the legacy web UI shows the
channel select from v4 on. The channel applies to the
default source only: a custom source is followed as it is (not on a development channel: 2.4). A
change clears the stored latest version, the update flag, `last_check` (2.1) and the last check (`update_state.conf`,
whose source the remote update and the remote commands read). Answers `{"ok": true, "channel":
"beta", "channel_value": "beta", "channel_pr": null, "channel_branch": null}`; `400` for another
value, and for a development channel on a firmware without a development key; `403` for a
development channel while authentication is off; `409` while an update runs or the services
restart after one. The same as the command-channel action `update_channel` (10.6a). A pre-release or draft published later as a full release goes to the stable channel
unchanged (`.github/workflows/release-promote.yml`: branch `ota4`, or `ota4-time64` for a
`v4-time64` release, with the `VERSION_V4` pointer on `ota`, `ota` for a v3 one), unless the stable branch holds the same or
a newer release. Back on stable after installing a newer pre-release, the Hub stays on it (nothing older
is offered) until a full release passes it. The 64-bit time platform has branches of its own
(`ota4-time64`, `ota-beta-time64`): a Hub on that platform reads `ota4` and `ota-beta` as those, and
a v4 Hub moves to them once, by the crossing (2.5).

### 2.3 Apply Update
#### `POST /api/update-apply`
On a development channel while authentication is off: `403` with `"status": "auth_required"`,
nothing started (2.4).
Executes `/data/harmony/update.sh` in the background and restarts services.
- **Request Body** (optional): `{"repo": "...", "token": "..."}`, the same fields and checks as
  `update-check`. `repo` chooses the server the new firmware is downloaded from, so like every
  route that changes the Hub this one is for admins once authentication is on (11.5). With
  authentication off (the default after install) any client on the LAN may call it.
- **Platform**: the signed manifest's `"platform"` (none: `v4`) must be the one of the Hub's root
  file system (`/rom/etc/harmony/platform`, none: `v4`). The one exception is the crossing from `v4`
  to `v4-time64` (2.5): a Hub package that also carries the Linux 6.18 kernel and root file system.
  Anything else is refused with nothing changed.
- **Signed releases only**: the update source (the official `ota4` branch, or `repo`) must publish `manifest.json` and `manifest.json.sig`, the Ed25519 signature of the manifest by a release key built into the Hub firmware (`payload/source/ota_keys.h`). `update.sh` checks the signature with `hub_util ota-verify`, takes the version from the signed manifest, and installs a file only when its SHA-256 matches the manifest. Without a valid signature nothing is changed, whatever server `repo` names. Downloads use `hub_fetch`, which checks the server certificate against the CA bundle (`/data/harmony/cacert.pem`); a Hub without `hub_fetch` (the first update from an older release) or without the bundle falls back to BusyBox `wget`, which checks no certificate. The signature check does not depend on TLS either way. When the certificate check fails, a file the signature covers (the manifest, its signature, the package and the files checked against the manifest) is fetched again without it and without the token of a private source, and the signature decides; the version check (`VERSION` files, the GitHub release list) is not fetched that way, since nothing signs it, and fails instead.
- **All the programs or none**: `update.sh` writes every new program, script and library beside the
  installed one (`<file>.new`, checked by MD5), then the web UI, and only then renames them all into
  place. When a file cannot be written (flash full), or the power is cut before the renames, the
  installed programs stay. A cut during the renames is finished at the next start, before any
  service starts (`/data/harmony/finish_install.sh`, from the list `/data/harmony/install_switch`).
  When a file still cannot take its place at that start, the Hub puts the previous programs back
  (2.1, going back by itself), except for an update installed during the trial of another one. When
  it cannot do that, or nothing was kept to go back to, no Hub service starts on the mix of new and
  old programs, nor on the old programs with settings of the new version: only the network and SSH
  do, `/tmp/harmony-init.log` says so, and the next start tries again. Not covered: a new file that
  is damaged on flash after others took their place, when nothing was kept to go back to. The mix
  starts then, until the update runs again.
  The room check counts every new file beside the installed ones, and refuses before anything is
  written. Not covered: the web UI, which can be left incomplete by an update that fails there (run
  the update again), and the Linux 6.18 kernel and root file system (2.1). A Hub runs its installed
  `update.sh`, so this protects the updates after the one that brings it. `build/deploy_hub.py`
  switches the programs the same way, also on a Hub whose version has no `finish_install.sh` yet.
- **Services restart, no reboot**: once every file is installed, `update.sh` restarts the Hub services with `init.sh restart`, as `build/deploy_hub.py` does by default. An update has no kernel modules. The restart starts the network monitor again from the new `network_monitor.sh`, and leaves Wi-Fi, DHCP and the USB port as they are. Waiting for the next boot: a new `rcS.local`, the running SSH server (it keeps its old binary), the network boot itself (`network_manager.sh boot`: the USB port probe, the USB port mode chosen at boot, the start of Ethernet over USB). `update.sh` removes what a reboot used to clear and the new daemon would reuse: the icons extracted from the old `icons.tar.gz` (`/tmp/www/assets/icons`) and a remote image kept for a resume (`/tmp/remote_ui.ota.gz`, `/tmp/remote_manifest.json*`). Without an executable `init.sh` it reboots the Hub (`safe_reboot.sh`) instead.
- **Not during an activity switch**: the update ends with a services restart, which must not cut an activity switch in the middle. While a switch runs, a request is queued behind it, or the steps after the switch point are still being sent, the request is refused with **`409 Conflict`** and starts nothing:
  ```json
  {"ok": false, "status": "activity_switch", "error": "An activity switch is running: start the update again when it has finished",
   "busy": true, "sending": true, "queued": null}
  ```
  Send it again when `GET /api/activity` shows `busy` and `sending` false and `queued` null. A switch that starts while the update downloads holds the restart: `update.sh` waits until `GET /api/activity` shows no switch twice in a row, 1 s apart (at most 10 minutes, then it restarts anyway, the new files being installed already). With a new system image it also waits before the kernel is written, since that stops `hub_rf` and `hub_btstack`. A query that fails counts as unknown: `update.sh` keeps asking, and restarts only when `hub_daemon` is not running or has not answered for 60 s. Both limits are real time from `/proc/uptime` (a query can take 3 s; a clock set by SNTP during the wait does not end it). Not covered: the fallback without an executable `update.sh` (`init.sh restart` 1 s after the request, so only the 409 at the request protects it); the first update to this version, which the old `update.sh` runs (the wait starts with the update after it); a switch started in the second between the last idle answer and the restart; `build/deploy_hub.py` and `POST /api/system-action` `reboot`, which do not look at a running switch.
- **Response `200 OK`**:
  ```json
  {
    "ok": true,
    "status": "applying",
    "message": "Software update triggered. Hub services downloading and applying in background.",
    "update_run": "3f0c6a52-6a0e-4d5e-9b1c-2f4b8e7d9a10"
  }
  ```
  `update_run` is the id of this apply, the same one the update state carries from then on
  (2.3): a client can tell its own run apart at once, also when it fails before it was seen
  `running`.
- **Response `409 Conflict`**: `{"ok": false, "status": "busy", "error": "A software update is already running"}` while an update started earlier is still running or the services restart after it (`update_state` `running` or `restarting`, 2.1). `update.sh apply` also runs only once at a time.

### 2.4 Development builds (nightly, pull request and branch builds)
Untested builds a maintainer publishes for testing (`docs/DEV_BUILDS.md`): the nightly build of
`main`, the build of one pull request at one commit, the build of one branch. v4 Hubs (the Linux
6.18 system) only.
- **Channels**: `nightly`, `pr:<N>` (1 to 999999), `branch:<folder>` (the branch name with `/` as
  `-`: 1 to 64 of `A-Z a-z 0-9 . _ -`, starting with a letter or a digit, no `..`). The value is in
  `/data/harmony/update_channel`; anything that is not a valid value is the stable channel.
- **Source**: always the build's folder on the official branch `ota-dev`
  (`https://raw.githubusercontent.com/Harmony-NG/harmony-ng/ota-dev/nightly`, `.../pr/317`,
  `.../branch/fix-x`): a request's `repo`, the `update_repo` setting and the source of the last
  check are not used, and no token is sent. Back on `stable` or `beta`, a source left in `ota-dev`
  is not used either.
- **Signature**: a development build is signed with a development key (`OTA_DEV_PUBKEYS` in
  `payload/source/ota_keys.h`, never a release key). The Hub accepts it only on the channel its
  signed manifest names (`"dev": {"channel": "pr:317", ...}`, compared byte for byte) and only for
  its own system (`"platform": "v4"`), or for the crossing to `v4-time64` with its system images
  (2.5). A release-signed manifest installs on every channel. A
  firmware with no development key refuses every development build, and the routes refuse the
  development channels (`400`). The same decision covers the remote image (`hub_rf`).
- **Versions**: `x.y.z.N`: `x.y.z` is the release `main` was at when the build was made, `N` the
  workflow's run number. A newer build is offered on its channel; an older one only right after a
  channel change (the one-shot marker `/data/harmony/update_channel_switch`, written by the
  change, removed by the next good update or by a check that finds the channel's published build
  not older than the installed one), and only when the development key signed it. Back on
  `stable` or `beta` the release of the build's base, or a newer one, is offered and installed.
- **Authentication**: while authentication is off every client on the LAN is an admin, so the
  development channels (`POST /api/update-channel`), the build list, and check and apply on a
  development channel answer `403` until it is on (the rule of the plugin routes). The WebSocket
  and MQTT actions follow the same rule. Turning authentication off (or removing the last account)
  sets a development channel back to `stable`, and so does a daemon start with authentication off.
- **Certificates**: on a development channel the check, the apply and the build list need
  `hub_fetch` (the certificate check): the `VERSION` file and the list are not signed.
- **Remotes**: a remote reports three version fields; after a good RF update `hub_rf` keeps the
  full version it sent (`ota_sent` in `GET /api/rf/status`, 7.1). The remote image is offered
  (`slots[].ota_available`) when it is newer, or when it differs and either side is a development
  build. The remote's own update mark does not show development builds: start their RF update from
  the web UI. A Hub update first: the remote image must be the Hub's version.

#### `GET /api/update-dev-builds`
The published development builds for this Hub's system (admin; `403` while authentication is off,
`400` without a development key). Runs `update.sh dev-list`, which fetches `index.json` of
`ota-dev`; the list is not signed, so every field is checked here and only those are passed on:
- **Response `200 OK`**:
  ```json
  {"ok": true, "platform": "v4", "builds": [
    {"kind": "pr", "channel": "pr:317", "pr": 317, "folder": null, "branch": null,
     "title": "fix(rf): ...", "version": "4.0.0.58", "sha": "0123456789abcdef0123456789abcdef01234567",
     "built_at": "2026-11-29T02:30:00Z", "size": 9000000, "installed": false, "selected": true}]}
  ```
  An entry of another platform, of another kind, whose channel does not match its kind, or whose
  version has no fourth field is left out; `title` and `branch` lose their control characters and
  are cut at 200 bytes (never inside a character); a `sha`, `built_at` or `size` that is not valid
  is `null`. Pull request titles are text from anyone: show them as text, never as HTML. At most
  64 entries. `502` when the list cannot be fetched or is not valid.

---

### 2.5 The 64-bit time platform (v4-time64) and the crossing
From the final 4.0.0 Harmony-NG is built with uClibc-ng 1.0.59 and a 64-bit `time_t` (platform
`v4-time64`), the 4.0.0 betas with uClibc-ng 1.0.24 (platform `v4`). The two are not compatible
(an ABI break): a program of one does not run on the other's C library, which is in the root file
system. So programs, root file system and remote image change together, once, by the crossing.
- **Platform marks**: `/rom/etc/harmony/platform`, in the root file system image (none: `v4`), is
  the platform of the running system; `/data/harmony/platform` the one of the programs in
  `/data/harmony` (written by every update and by `deploy_hub.py`; none: `v4`). When they differ,
  `init.sh` starts no Harmony-NG service: its log (`/tmp/harmony-init.log`) and the kernel log
  (`dmesg`) say "no Hub service started" with both platforms, and the network and SSH stay up. Way out: run the update again over SSH
  (`sh /data/harmony/update.sh apply`; the `hub_util` of the transition release checks signatures
  on both C libraries), or deploy a build of the root file system's platform (`deploy_hub.py`
  refuses a build of another platform and says so).
- **Branches**: the `v4-time64` releases are on `ota4-time64` and `ota-beta-time64`. A release
  made with `crossing` (`.github/workflows/release.yml`; `scripts/publish_ota.py --crossing`,
  kept in its `release.json` for the promotion) names itself in `VERSION_TIME64` on the v4
  branch of its channel (`ota4` or `ota-beta`), where Hubs on `v4` find it and cross. A Hub on
  4.0.0 beta-2 or older never reads it (its `hub_util` would refuse such a release anyway).
  Without `crossing` (the default) the release removes `VERSION_TIME64` there: Hubs on
  `v4-time64` install it online; Hubs on `v4` find it on none of their branches, and
  `update.sh apply` refuses it, so they move with the release bundle. The choice is per release:
  a later release made without `crossing` withdraws it again, so v4 Hubs that have not crossed
  yet lose the online path; tick it on every release that should keep it. (A Hub that cannot read its
  branch but reaches the GitHub API reports the latest release from there as available; `apply`
  still installs nothing.) Removed, not left at an older release: the pointer is compared with
  what the v4 branch holds (`ota4`: 3.1.0), so on the stable channel a pointer to 4.0.0 still
  moves a beta Hub to `ota4-time64`, where `apply` would install the newer release.
- **The final 4.0.0**: the first `v4-time64` release. A Hub on a 4.0.0 beta has the same version,
  so no update check offers it: such a Hub installs it over USB with the release bundle, as a Hub
  on the stock firmware or on 3.x does (docs/FIRST_INSTALL_HUB.md). The crossing by update below
  is for the later `v4-time64` releases made with `crossing`, on a Hub still on the transition
  release.
- **Limits of beta3** (the transition release, published before two fixes of this crossing): the
  crossing runs the `update.sh` the Hub has installed, beta3's. It copies the root file system
  image (about 3.8 MB) to flash before it checks the package, and removes neither unused web UI
  files nor the icon archive (about 2 MB). So a Hub that keeps the archive needs about 5.5 MB free:
  a test Hub with 4.4 MB free was refused ("Nothing was changed", nothing left behind) and crossed
  once the archive was removed by hand (`build/deploy_hub.py` puts it back). Its check also keeps no
  reserve for JFFS2, so a crossing it lets through at the margin can still stop when the programs
  are staged (`failed`, the old programs stay, the update is offered again). Its legacy web UI
  sends its own version with Check and reads only the v4 branch, so it never shows the
  crossing, and a Check there clears an `update_available` the Hub found itself; the new web UI
  and Home Assistant show it. On a Hub with 32 MB of RAM the crossing by update can run out of
  memory: move it with the release bundle (`build/deploy_hub.py`). Moving to the final 4.0.0 with
  the release bundle avoids both.
- **Who crosses**: a Hub with the transition release (4.0.0 beta3, the last `v4` release) on the stable or
  beta channel, on the Linux 6.18 system with one data partition, that runs the newest release of
  its v4 branch. Its update check follows `VERSION_TIME64` (written only by a release made with
  `crossing`) when that is newer (on beta the newer of both branches' pointers). A Hub on an
  older v4 release installs the newest v4 release first, so a fix of the crossing code reaches
  every Hub before it crosses. Development channels and other
  sources never cross by themselves.
- **The crossing** (`update.sh apply`): the signed manifest must be `"platform": "v4-time64"` and
  list `hub_ota.tar.gz`, `kernel6/harmony-hub-flash.uImage` and `kernel6/harmony-hub-rootfs.sqfs`
  (`hub_util ota-verify`). The scripts, the CA bundle, the web UI and the icons are installed as
  usual; the programs and libraries go to `/cache/kernel6/stage` instead, its `platform` mark
  written last. The stage takes its place before the root file system image (a pending crossing's
  stage is set aside as `stage.old` until the new one is in place), so a cut never leaves a
  `v4-time64` root without its programs; a stage replacing a pending one keeps that one's record of
  the version that runs. The
  old `hub_util` writes the kernel; at the next boot the kernel writes the new root file system,
  and its `rc.sh` moves the staged programs into `/data/harmony` and writes
  `/data/harmony/platform`. The flash holds the programs twice until then: about 0.75 MB more room
  than an update of the same platform.
- **When it fails**: a failed kernel write, a kill or a package that cannot be installed drops the
  stage (a stage beside a still pending root stays with it); the old programs stay, with the new scripts and web UI (so every later release's scripts
  and web UI must work with the transition release's programs). A root file system that does not
  boot (`rootfs.sqfs.failed`) leaves the old one: its `rc.sh` drops the stage and puts back the
  old version (`VERSION`, `remote_ui.version`, `/etc/harmony_version`, `installed_build`), so the
  update is offered again. A failed update that drops a pending crossing (a newer crossing whose
  stage, root rename or kernel write fails, or that is killed in the kernel write) puts back the
  same record, from that crossing's stage. An update of the running platform over a pending
  crossing must carry the system image (otherwise it is refused: restart the Hub first), and marks
  that stage `superseded` right before it installs its programs in place: neither `update.sh`
  (`stage_drop`, and `platform_guard` for the next crossing) nor `rc.sh` uses the old record
  then. A failed apply leaves a stage of the running root's own platform alone (one its first
  boot could not install whole: `rc.sh` finishes it). Every update with a system image writes the
  retry mark (`kernel_retry`) of its version right before its first program is installed (the
  package and the modular fallback alike), unless an earlier run left the kernel partition
  incomplete, so a cut or a failed install before the kernel is written leaves that version
  offered again. An update that ends "nothing was changed" writes neither the mark nor
  `superseded`. A `stage.old` left by an `update.sh` stopped as a whole is put back at the start of the
  next apply. A rescue boot (data on a missing USB stick) leaves the stage for the boot with the
  stick.
- **The platform mark in the package**: `hub_ota.tar.gz` carries `scripts/platform` (the
  manifest's platform). The `update.sh` of 4.0.0 beta-2 and older installs every file of `scripts/` into
  `/data/harmony`, so it replaces a `v4-time64` mark that a Hub kept after it went back from
  `v4-time64` with such a beta's bundle (the transition release's `init.sh` would start no service
  otherwise). The transition release's `update.sh` skips that file and writes the mark itself.
- **Remotes**: a `v4-time64` remote image needs the remote's Linux 6.18 system. The remote reports
  it in its version report (`RF_CAP_TIME64_KERNEL`, from the running kernel, docs/HARMONY_RF_PROTOCOL.md).
  The transition release's `hub_rf` never sends a `v4-time64` image.

## 3. Inventory & Device Management

Device, command and activity names (and a device's manufacturer and model) never contain `<`, `>` or control characters: the Hub drops them when it loads or saves the configuration, so a name cannot become markup in a client that shows it without escaping. Every other character is kept. A name longer than the Hub keeps (255 bytes for a device, activity, manufacturer or model name, 127 for a command name) is cut on a UTF-8 character boundary: a character that does not fit whole is left out, never split.

### 3.1 Get Inventory
#### `GET /api/inventory`
Returns all registered devices and basic commands from `/data/harmony/config/devices.json`.
- **Response `200 OK`**:
  ```json
  {
    "devices": [
      {
        "id": "70321456",
        "name": "LG OLED TV",
        "manufacturer": "LG",
        "model": "OLED65C2",
        "type": "Television",
        "controlPort": 7,
        "interDeviceDelay": 500,
        "interKeyDelay": 100,
        "holdInterKeyDelay": 200,
        "defaultInterDeviceDelay": 500,
        "powerOnDelay": 1500,
        "isPowerAlwaysOn": false,
        "powerOnSequence": [],
        "powerOffSequence": [],
        "commands": [
          {"name": "PowerToggle", "keyCode": "0000 006d ...", "raw": "0000 006d ...", "port": 7, "repeats": 3}
        ]
      }
    ]
  }
  ```
  The object is `devices.json` as the Hub stores it. Every device has the fields above, and `icon`
  when one was set. By kind of device:
  - infrared (every `type` that is not Bluetooth or MQTT): `controlPort` (the IR port mask, 0 to 127:
    bit 0 is the Hub internal emitter, bit 1 is precision blaster jack 1, bit 2 is jack 2, and on a
    Hub Pro 2400 bits 3 to 6 are jacks 3 to 6; `127` is every output of the Hub, the same as `7` on a
    standard Hub; `ir_outputs` in 1.2 says how many the Hub has. On a Hub Pro 2400 a `controlPort` or command
    `port` of `7`, the old "All", is made `127` once at start, and `devices.json` gets `"proPorts": 1` so a
    `7` picked after that keeps its three outputs; a send fails when the Pro's IR port controller is missing),
    `pressMinRepeats` when set and `repeatPerHold` when on (3.2), and `repeats` in each command. A command has `port` (1 to 127) only when it has its own Emitter
    Port, which a send uses instead of `controlPort`. `"commandPorts": 1` at the top marks a file
    whose command ports were set that way: in a file without it, every command's `port` is a copy
    of its device's port that no send used, and the Hub drops those once at load;
  - Bluetooth (`type` `BT`, `BTHID` or a type that contains `Bluetooth`): no `controlPort`,
    commands without `port` and `repeats`; instead `bdaddr`, `btAutoReconnect`,
    `btReconnectDurationSec`, `btReconnectDelaySec`, and `btTriggerDeviceId` and
    `btTriggerCommandName` when set; `btVendorId`, `btProductId` and `btName` when set (3.2). A
    device of another kind that was linked to a Bluetooth host
    (`POST /api/bt-link-device`, 6.5) has `bdaddr` too;
  - MQTT (`type` `MQTT`, or `mqttEnabled` true, see 8.1 "MQTT-type devices"): no `controlPort`,
    commands without `port` and `repeats`; instead `"mqttEnabled": true`, `mqttTopic` and
    `mqttPulseMs`. A device never has `controlPort` and `mqttEnabled` together;
  - HTTP and TCP (`type` exactly `HTTP` or `TCP`, see 3.9): no `controlPort`, commands without
    `port` and `repeats`; instead `netHost`, `netPort`, `netTls`, `netTlsVerify`, `netTimeoutMs`,
    for TCP `tcpCloseDelayMs` when it is set, and for HTTP `httpHeaders`, `httpAuthType`, `httpUser`. `httpPassword` and `httpToken` are
    always sent as `""`, with `"hasHttpPassword": true` / `"hasHttpToken": true` when one is
    stored. Commands carry `keyCode` `HTTP:<name>` with `httpMethod`, `httpPath`, `httpBody`,
    `httpContentType`, or `TCP:<name>` with `tcpPayload` and `tcpFormat`.

  A command carries its code as `keyCode` and as `raw`, and `"isMacro": true` when it is a macro.
  Any kind of device has `stateSource` and `stateProbe` when they are set (3.2, section 13), and
  `inputs` when it has a list (3.2, `[{"name": "HDMI 2", "command": "InputHdmi2"}, ...]`). A
  `HomeAssistant` device stores no list: `GET /api/inventory` and `GET /api/devices` give it
  `inputs` made from the `options` of its input `select` (12.2), in the same shape, so a client
  reads one format for every device. A device without a list has no `inputs` field.
  Any kind of device has `linkedDevices` when it is linked to others (3.12).
- **Response `404`**: `{"ok": false, "error": "DeviceList not found"}` when the list cannot be loaded.

#### `GET /api/devices`
Returns `devices.json` as stored (`{"devices": [...]}`), `404` when it cannot be read. The
credentials of HTTP devices are hidden and the `inputs` of `HomeAssistant` devices added as in
`GET /api/inventory`.

### 3.2 Save Device
#### `POST /api/device-save` or `POST /ir/device`
Creates or updates a device definition. A field that is left out keeps its stored value; a field
with another name than those below is ignored without an error. Also read: `icon`, `powerOnDelay`,
`isPowerAlwaysOn`, `hideOnRemote` (true leaves the device out of the Elite's device pages and
activity cards at the next config push; its commands still work from activity screen buttons
and keys), `hideInDevicesTab` (true leaves the device out of the Devices tab of both web UIs
and of the device list on the Remote tab of `app/ui`; the physical remote and the device editor
still list it), `powerOnSequence`, `powerOffSequence`, and for a Bluetooth device `bdaddr`
(older name `btHost`), `btAutoReconnect` (default on), `btReconnectDurationSec` (how long the Hub
tries to connect the host after a command, in seconds; 0 or not set: as long as the activity runs),
`btReconnectDelaySec`, `btTriggerDeviceId` and `btTriggerCommandName`. The MQTT pulse length is
`mqttPulseMs` (milliseconds, default 1000); only `POST /api/device-mqtt-test` also takes `mqttPulse`.
A Bluetooth host can also carry its own advertised identity (6.2, `hub_btstack` reads it by
`bdaddr` from `devices.json` before it connects to the host):

- `btVendorId` and `btProductId`: the vendor and product of the Device ID SDP record served to that
  host, 0 to 65535 as a number or as a string (`"0x000D"`, 1 to 4 hex digits with `0x`, or decimal
  digits); stored as numbers. Defaults are Logitech's `0x046D` and `0xC52B`.
- `btName`: the Bluetooth name advertised to that host in the GAP name and the HID SDP record, 1 to
  63 bytes of printable text (outer spaces trimmed); the default is `Harmony Keyboard`, or the
  name the last pairing named the Hub with (`POST /api/bt-pairing`). In the web app's pairing form
  a device's `btName` is offered as the pairing name.

`null` or `""` on `btName` removes it, so the default applies again; `null` or `""` on
`btVendorId` or `btProductId` does the same for its default. A value that cannot be used answers
`400`. A device template sends these fields through its `bt.settings` (`vendor_id`, `product_id`,
`name`, harmony-ng-plugins `devices/README.md`); the Hub checks them like any save. A host usually keeps the SDP records it
read while pairing: after changing them, pair the host again (or make it read the records again).
The per-host identity is registered when the Hub connects to the host; when the host starts the
connection itself (a reconnect after the Hub's link dropped), it reads the records registered at
that moment, which are the defaults.
`btAdapter`: the Bluetooth adapter whose `hub_btstack` serves the device's host when the Hub has
more than one (6.10), the id of an adapter in `bt_adapters.json`; left out, `null` or `""`: the
adapter with the `hid_host` role. Anything else answers `400`. When the save moves a device with a
host to another adapter the answer has `"repair": true`: the link key belongs to the old adapter's
address, so the host has to be paired again with the new one.
`btName` is not used while pairing (the host's address is not known yet): the name in
`POST /api/bt-pairing` is advertised then (`btVendorId` and `btProductId` are the defaults during
pairing). Other aliases of this route: `POST /api/new-device`, `/ir/new-device`, `/ir/device-mqtt`,
`/ir/device-power` (it stores the device; `POST /api/device-power`, 4.4b, powers it).

Without `deviceId` (also accepted as `id`) the Hub creates a device and gives it the lowest free
number as id, skipping the ids of removed Home Assistant devices (`haRetiredIds`, 12.2); the
answer carries it. A `deviceId` given for a new device that is one of `haRetiredIds` is refused
(`400`): such an id names no other device (12.2). A new device is stored before the `HomeAssistant` devices (12.3). A new device without `controlPort` gets `127` (every output), without `type`
gets `"Generic"`, and without `name` is named after its id. `powerOnDelay` is 0 to 120000 ms
(default 1500; a larger value is lowered to 120000).

`"mqttEnabled": true` (or `type` `MQTT`) makes the device an MQTT-type device (8.1): it has no
`controlPort`, its commands are stored without `port` and `repeats`, and they go out as MQTT pulses
on `mqttTopic` (default `{base_topic}/button/{device}/{command}`). Leave the MQTT fields out for an
infrared or Bluetooth device.

`"plugin": "<id>"` (or `type` `plugin:<id>`) makes the device a plugin device (docs/PLUGINS.md): no
`controlPort`, its commands go to the plugin, and `config` (an object, or that object as a JSON
string) holds the values of the plugin's `config_fields`. The id must be a safe plugin id (letters,
digits, `-`, `_`), or the save is refused with `400`. A device's `type` text never makes it a
plugin device, even when it matches a plugin's name. A top-level key is copied into `config` only
for a plugin device and only when the plugin's `config_fields` declare it. The plugin choice comes
before the MQTT and Bluetooth guesses from `type` and `manufacturer`. A save without `plugin` keeps
the stored one; `"plugin": ""` makes the device a non-plugin device again. A command of a plugin
device may carry `irKeyCode` (an infrared code, as an IR device's `keyCode`) and `irWhen` (the key of
a boolean `config` field, letters, digits, `_` or `-`, at most 63): while `config[irWhen]` is on
(`true`, a number other than 0, `"true"` or `"1"`) the command is sent as infrared, as a command of
an IR device (its `port` 1 to 127, else all blasters; `repeats`, 3 when missing), instead of going to
the plugin (docs/PLUGINS.md). An invalid `irKeyCode` or `irWhen` is left out. In a `commands` list,
each of the two keys a command leaves out keeps the value the device's command of that name had
(so a save that changes only `irKeyCode` keeps `irWhen`), `null` or `""` removes it, and a command the device did not have gets those of the plugin manifest's
`default_commands` or `optional_commands` entry of the same name. A command with an `irKeyCode` keeps `port` and
`repeats`; other plugin commands store neither.

Any command in a `commands` list may carry `icon` (3.5, `command-save`): a command that leaves it
out keeps the icon of the device's stored command with its `id` (else its name), so an older client
loses none; `null` or `""` removes it, and an invalid name refuses the save (`400`, `"icon must be a
valid icon name ..."`).

`type` `HTTP` or `TCP` makes the device an HTTP or TCP device (3.9). Its fields: `netHost` (host
name or IP address: letters, digits, `.`, `-`, `_`, `:`), `netPort` (1 to 65535; an HTTP device
without one uses 80, or 443 with TLS), `netTls` (bool), `netTlsVerify` (`verify`, the default,
`pin` or `insecure`), `netTimeoutMs` (500 to 15000, default 3000), for TCP `tcpCloseDelayMs`
(0 to 1000, default 0; 0 is not stored; see 3.9), and for HTTP `httpHeaders`
(at most 8 `{"name", "value"}`; not `Host`, `Connection`, `Content-Length`,
`Transfer-Encoding`), `httpAuthType` (`none`, `basic` or `bearer`), `httpUser`, `httpPassword`,
`httpToken`. An empty or missing `httpPassword` / `httpToken` keeps the stored one, but only while
`netHost`, `netPort` and `netTls` stay the same: a save that changes one of them drops the stored
secret (send it again). Only the credentials of the chosen `httpAuthType` are kept. Header values
and `httpPath` (with its query) are not secret: `GET` returns them as stored, so put a key in
`httpToken` or `httpPassword`, not in a header or the path. `netHost` cannot be the Hub itself
(`localhost`, `127.x`, `::1`) or start with `-`. With `netTlsVerify` `verify` the device must
speak TLS 1.2; `pin` and `insecure` also accept TLS 1.0 and 1.1. A host, port, timeout, close delay, verify mode, auth type
or header that cannot be used (a header name with a space, a value with CR or LF) is refused with
`400`. The HTTP/TCP choice comes before the MQTT and Bluetooth guesses (only a plugin wins over
it). The command fields are saved with `POST /api/command-save` (3.5) or a `commands` list.
- **Request Body**:
  ```json
  {
    "deviceId": "70321456",
    "name": "LG OLED TV",
    "type": "Television",
    "manufacturer": "LG",
    "model": "OLED65C2",
    "controlPort": 7,
    "interDeviceDelay": 500,
    "interKeyDelay": 100,
    "holdInterKeyDelay": 200
  }
  ```
- `interDeviceDelay` (wait before a command to this device when the previous one went to another
  device), `interKeyDelay` (between two different commands to it) and `holdInterKeyDelay` (between
  repeats of the same command) are milliseconds from 0 to 10000. The sender waits them out before
  the command, so a save with a value outside that range is refused with `400` and nothing is
  changed; a larger value already in `devices.json` is lowered to 10000 when the file is loaded.
  The three waits are for commands a program sends (API, MQTT, activity sequences); a key pressed
  on a remote is sent without them.
- `pressMinRepeats` (infrared devices): how many frames a press sends after the first, as the
  Logitech account's `PressMinRepeats` (5.1, "Frames of a press"); at 0 a held key also repeats
  only from the remote's first hold, as on a stock Hub. 0 to 20 (a number or numeric
  text; a larger value is lowered to 20). `null`, `""` or a negative number removes it, and the
  Hub then uses 3, as a stock Hub does for an account without the value; left out, the stored
  value is kept. A device without it in `devices.json` gets none when the file is loaded (no
  default is written); a value that is not a count is dropped there.
- `repeatPerHold` (infrared devices): `true` makes a held key step instead of stream. The press
  goes out as usual; after it, a hold of the remote (its heartbeat while the key is down) sends
  one step, the code's shortest press (its press at `pressMinRepeats` 0: the start frame, for a
  code without one its repeat frame, for a Sony code three frames), and nothing goes out between
  holds. A hold counts only once the transmitter has been quiet for at least the length of one
  step since the last frame; a hold that comes sooner (while a frame is on air, or just after
  it) is dropped, not kept for later, and still keeps the key held. So every step follows at
  least a step's length of silence, whatever the remote's beat: a touch remote's holds every
  300 ms step at each hold for a step of up to 150 ms; the 140 ms holds of a Companion or BLE
  remote step at every other hold for a step of 70 to 140 ms, and the web UI's 180 ms holds for
  one of 90 to 180 ms (most codes' frames are 100 to 140 ms). A receiver that takes a
  frame after a gap as a new press (an AV receiver's volume) then moves one step per step sent
  instead of running its own fast auto-repeat. A code with a toggle bit (RC5 "Toggle", Microsoft,
  Thomson) flips it at every step, as at every press, and the next press of the device goes on
  from the last step. A timed hold (`hold_secs`) still streams. `true`, `1` or `"true"` sets it;
  `false` or any other value removes it; left out, the stored value is kept. Stored only when on.
- `inputs` (every kind of device; design section 5 of `docs/ACTIVITY_FSM_DESIGN.md`): the
  device's inputs in menu order, each a `name` and an optional `command` that selects it directly,
  as `[{"name": "HDMI 2", "command": "InputHdmi2"}, {"name": "TV"}]`, or that
  list as JSON text (a form post, as the legacy web UI sends it). At most 32 entries. A `name` is 1
  to 63 bytes of UTF-8 text without control characters (U+0000 to U+001F, U+007F to U+009F; `<`
  and `>` are allowed, unlike in device and command names: they are text, and every client that
  shows a name escapes them), does not start or end with a space, and is unique
  without case (ASCII letters, as command names). When `command` is given, it names a command of
  the device as the Hub matches command names (without case) and is stored as that command's saved
  name. An entry without `command` is reached through `inputSwitching` (4.6a); a save that leaves
  an entry without `command` on a device with no `inputSwitching` profile is refused with `400`,
  naming the entry. The list is checked against the device as it
  is after the save, so it may name a command or `inputSwitching` profile the same save adds. The `Connect` and
  `Disconnect` commands the Hub adds to a Bluetooth device after the save do not count: an entry
  naming them is refused on the save that first makes the device a Bluetooth device, and taken on
  a later save. A list that breaks a rule is
  refused with `400` naming the entry (`"inputs[2] \"HDMI 9\": command \"InputHdmi9\" is not a
  command of the device"`, `"inputs[1] \"tv\": the name is used twice (case ignored)"`, `"inputs:
  at most 32 entries (this list has 33)"`), and nothing is changed. `null`, `""` or `[]` removes
  the list; left out, the stored list is kept. A list without a name that a condition of an activity
  compares the input with (4.6c) is refused too, a renamed entry included (`"inputs: \"HDMI 1\" is used by
  a condition, startSequence[1] of activity \"Watch TV\""`): change the condition first. A command renamed later (`command-save` with
  `oldName` or `commandId`, or a `device-save` whose `commands` list keeps the command's `id`)
  keeps its entries: they follow it to its new name. They follow the command's `id`, not its old
  name: a save that swaps two names, or gives the old name to another command, leaves each entry
  on its own command; an entry whose command had no `id`, or whose `id` is gone, keeps its name. A command deleted later (`command-delete`, or
  a `commands` list without it) leaves the entry without a `command` on a device with `inputSwitching`,
  and removes it on a device without one, logging one line each. The loader does the same with a stored list (a file edited by hand or
  written by older firmware): an entry it cannot store is left out with one log line, the rest of
  the file loads. Firmware older than this field (no capability `device_inputs`) keeps only the
  device fields it knows: after a downgrade the lists are lost the next time it writes the
  devices file, and come back only by setting them again (or by importing a bundle made before).
  A `HomeAssistant` device stores no list (below). A command an entry names fires
  once while its key is held when its `commandClass` is `auto` (or not set), as `Input*` and
  `Source*` commands do (design section 6, `docs/INPUT_MODEL.md` section 4); an explicit
  `repeatable` still repeats. An entry holds no value: one may name a command that needs a value
  (a plugin command with a `range`, a Combined device's Home Assistant `slider` or `select`), and a
  client that sends that command without a value is answered `400` "value required", as for any
  send of it (5.1, 12.4).
- **Home Assistant devices (12.3).** A save with `type` `HomeAssistant`, or with a `name` that
  equals, without case, the name or id of a `HomeAssistant` device, is refused (`400`). A save of a
  `HomeAssistant` device takes only `icon`, `hideOnRemote`, `hideInDevicesTab`, `powerOnDelay`,
  `isPowerAlwaysOn`, `powerOnSequence` and `powerOffSequence` (naming its own commands),
  `interDeviceDelay`, `interKeyDelay` and `linkedDevices` (3.12); a catalog field (`name`, `type`, `source`, `group`,
  `area`, `stateSource`, `ha`, `commands`) that differs from the stored one is refused (`400`).
  Its `inputs` are the `options` of its input `select` (12.2): a save may send them back as
  `GET /api/inventory` gives them, and is refused (`400`) when they differ.
  A Combined device's `ha` commands follow 3.10.
- `linkedDevices` (every kind of device; capability `linked_devices`): the ids of the devices that
  work together with this one. 3.12 has the rules.
- `stateSource` (`bt_link`, `probe`, `ha`, `plugin` or `assumed`) and `stateProbe` (an object
  `{"host", "port"}` or `{"url"}`) choose how the Hub knows the device's state (section 13, 13.1
  and 13.3). `null`, `""` or `"assumed"` removes `stateSource`, `null` removes `stateProbe`; left
  out, the stored value is kept. They are checked against the device as it is after the save:
  `bt_link` needs a `bdaddr`, `plugin` a `plugin`, `probe` a target (`stateProbe`, or the
  device's own `netHost` and `netPort`; a host name or an IPv4 address, no `:`, 13.3), at most 32 devices can have a probe and at most 32
  non-`HomeAssistant` devices a source other than `assumed` (64 places in the 96-entry device state table are reserved for `HomeAssistant` devices, counted as the loader counts, 13.1). They are checked when the save names `stateSource` or
  `stateProbe`, or when the stored settings were usable and the save makes them unusable: a save
  that only removes what the source needs (the `bdaddr` of a `bt_link` device) is refused too, send
  `"stateSource": null` with it. A device whose settings stopped being usable outside a save (a
  `bt-forget-host` removed its `bdaddr`) can still be saved without naming them. A
  `stateProbe` that cannot be used is refused whatever the source. The loader checks them again
  (13.1): a stored value the device cannot have runs as `assumed`, logged.
- **Response `409`**: `{"ok": false, "error": "catalog being applied"}` while a Home Assistant
  catalog is applied (12.1); nothing is changed. The same answer comes from every route that
  writes `devices.json` (the device and command routes, `bt-forget-host`, `bt-link-device`),
  `activity-save`, `activity-delete`, the key map saves (`remote-mapping-save`,
  `rf-mapping-save`, `rf-mapping-copy`) and `POST /import`.
- **Response `200 OK`**: `{"ok": true, "deviceId": "70321456", "id": "70321456"}` (both carry the device's id, the new one for a device the Hub just created)
- **Response `400`**: `{"ok": false, "error": "stateSource: ..."}` or `"stateProbe: ..."` (the
  error starts with the field's name) when the device cannot have the source or the probe target
  cannot be used; `{"ok": false, "error": "at most 32 devices can have a probe"}` for a 33rd
  probe, `"at most 32 devices other than Home Assistant devices can have a state source"` for a 33rd non-`HomeAssistant` device with a source (13.1).
- **Response `400`**: `{"ok": false, "error": "Command \"<name>\": ..."}` when the `commands` list has a Bluetooth script
  (`BT:SCRIPT:`) over 1013 bytes or with a line that is no step (3.5). A script the device already
  has is not checked again.
- **Response `400`**: `{"ok": false}` when a timing field (the three delays, `powerOnDelay`, `btReconnectDurationSec`, `btReconnectDelaySec`) is not a number (or numeric string) or a
  delay is out of range, or `pressMinRepeats` is text that is not a number.
- **Response `400`**: `{"ok": false, "error": "name must have a character other than <, > and control
  characters"}` when `name` has only those characters: names are stored without them (the device
  was stored as "Device"). Nothing is changed. An entry of a `commands` list with such a name is
  dropped, as one without a name or one that is not an object (no `400`). On a stored device the
  list replaces its commands, so such an entry deletes that command.
- **Response `500`**: `{"ok": false, "error": "..."}` when `devices.json` could not be written (flash
  full); the stored devices are kept.
- **Response `413`**: `{"ok": false, "error": "..."}` when `devices.json` would grow to
  1,000,000 bytes or more (3.6); the stored devices are kept.

#### `POST /api/devices-reorder`
Changes the order of the devices in `devices.json`, which is the order both web UIs list them in
and the order the Hub pushes them to the remotes (no sorting). A slot map's `deviceOrder` (7.6)
gives one remote an order of its own, in front of this one. Admin only: a `user` account is
refused, as for `POST /api/device-save`.
- **Request Body**: `{"order": ["3", "1", "2"]}`: the complete list of every device id in
  `devices.json`, in the desired new order, including devices with `hideInDevicesTab` and hidden
  devices. Ids may be strings or numbers; both match a stored id given as a string or a number.
  A device that is left out, an id that is not there, a duplicate id, a missing `order`, a
  non-array `order` or an empty `order` is refused with `400` and nothing is changed: the
  client reloads `GET /api/devices` and sends the whole list again.
- **Response `200 OK`**: `{"ok": true}`.
- **Response `400`**: `{"ok": false, "error": "..."}` when `order` is missing, not an array,
  empty, has a duplicate id, or does not list every device exactly once.
- **Response `409`**: `{"ok": false, "error": "catalog being applied"}` while a Home Assistant
  catalog is applied (12.1); nothing is changed.
- **Response `500`** / **`413`**: `{"ok": false, "error": "..."}` when `devices.json` could not
  be written, or would still be 1,000,000 bytes or more (3.6); the stored order is kept.

### 3.3 Delete Device
#### `POST /api/device-delete` or `POST /ir/delete-device`
Deletes a device that nothing uses any more. A `HomeAssistant` device that is exported is refused
with `409` ("exported by Home Assistant: remove it from the export there, or forget the instance,
12.6"); one with `exported: false` follows the rules below, and its id is not given again (12.2).
A `HomeAssistant` device or command that left the export and that only the deleted device (or its
map page) named is removed with it (12.3). References are not removed: while an activity (its
`startSequence`, `stopSequence`, `deviceIds` or any other step), another device's
`btTriggerDeviceId`, or a key binding of a remote map (`remote_slot1_map.json` to
`remote_slot6_map.json`, `bt_remote_map.json`) names the device, the delete is refused and nothing
changes. An activity's `numpadDevice` (7.6), the device its number keys go to, counts as such a
binding. Not counted, so a device never becomes impossible to delete: the map's own page for the
device (`devices/<id>`, removed from the maps together with the device, so a new device given the
same id starts without it), the maps' `deviceOrder` lists (7.6), map sections of activities and pages of devices that no longer exist, key layers (`layers/<name>`:
no editor shows them yet, so a device a layer binds can still be deleted; the binding then sends nothing),
and the map of a touchscreen slot that has no remote: a slot counts when `hub_rf` reports it active
(`GET /api/rf/status`, asked for at most 1.5 s), or, not active, when its
`remote_slot<N>_version.json` still names a remote (`remote_id` or `skin`; an unpair clears both);
when `hub_rf` does not answer, when that file exists. Any other slot does not count. The links of
the device (`linkedDevices`, 3.12) do not count either: they go with it. Deleting an activity
(`POST /api/activity-delete`) removes its sections (`activities/<id>`) and its own key layer (`layers/<id>`, with those of
activities deleted earlier, so a new activity given the id starts without them; named layers stay) from the maps; a device
delete removes its page and pages of devices deleted earlier. Both only once the configuration in
memory no longer has the activity or device. The maps are written compact (as the editors save
them, so a large map stays under the 262144 bytes `GET /api/rf-mapping` and `hub_rf` read), to a temporary
file compared with the map once more right before the rename: an editor save in the meantime is
read again instead of being overwritten (one in the last instant before the rename can still be
lost: the editors take no lock). The web remote layouts (`web_remote_layouts.json`) are not
scanned: the web remote drops buttons of a device that no longer exists by itself.
- **Request Body**: `{"deviceId": "70321456"}`. `DELETE` is accepted as well as `POST`, `id` as
  well as `deviceId` (a string or a number), and the body may also be form fields
  (`deviceId=70321456`). Without a body the id comes from the query (`?deviceId=` or `?id=`).
- **Response `200 OK`**: `{"ok": true}` (`{"ok": false}` for an unknown device)
- **Response `500`** / **`413`**: `{"ok": false, "error": "..."}` when `devices.json` could not be
  written, or would still be 1,000,000 bytes or more (3.6); the device is kept.
- **Response `409 Conflict`**: the device is in use; `users` lists what uses it: activities (with
  `name` and the `fields` that name the device, a condition or a branch of an `If` step included), devices whose Bluetooth trigger names it, and per
  remote map the key bindings (`keys`: paths, at most 32, `count`: the total) and `groups`: the
  bindings counted per section, with its name (`type` `activity`, `device_page` for another device's
  page, `no_activity` for the default page `-1`/`default`, `other`). A screen button counts as a key
  of its activity. So does an activity's `numpadDevice`: one key of that activity, listed as the
  path `activities/<id>` with no key name (the UIs then say "1 key in Watch TV": it is the
  activity's number pad device). Both web UIs show this as text, e.g. "Activities: Shield TV, Xbox (device list,
  start steps)", "Remote slot 1: 46 keys in TV (DTT)":
  ```json
  {
    "ok": false,
    "error": "Device is in use: remove it from these activities, devices and remote keys first",
    "deviceId": "1",
    "users": [
      {"type": "activity", "id": "10", "name": "Watch TV", "fields": ["startSequence", "stopSequence"]},
      {"type": "device", "id": "5", "name": "Receiver", "field": "btTriggerDeviceId"},
      {"type": "remote_map", "slot": 1, "count": 2, "keys": ["activities/10/VolumeUp", "activities/10/VolumeDown"],
       "groups": [{"type": "activity", "id": "10", "name": "Watch TV", "count": 2}]},
      {"type": "bt_remote_map", "count": 1, "keys": ["activities/10/OK"],
       "groups": [{"type": "activity", "id": "10", "name": "Watch TV", "count": 1}]}
    ]
  }
  ```

### 3.4 Get Device Commands
#### `GET /api/device-commands?deviceId=70321456`
Returns all IR/BT commands for the specified device.
- **Response `200 OK`**:
  ```json
  {
    "ok": true,
    "commands": [
      {
        "name": "PowerToggle",
        "keyCode": "0000 006d 0022 0002 0155 00aa ...",
        "raw": "0000 006d 0022 0002 0155 00aa ...",
        "port": 7,
        "repeats": 3
      }
    ]
  }
  ```
  The commands are those of 3.1 (`port` and `repeats` only for an infrared device). `id` is
  accepted for `deviceId`. An unknown device, or no device id, answers
  `{"ok": true, "commands": []}`.

### 3.5 Save Command
#### `POST /api/command-save` or `POST /ir/command` or `POST /bt/command`
Adds or updates a single command for a device.
- **Request Body**:
  ```json
  {
    "deviceId": "70321456",
    "name": "VolumeUp",
    "raw": "0000 006d 0022 0002 0155 00aa ...",
    "port": 7,
    "repeats": 2
  }
  ```
  - `deviceId` (also `id`) and `name` are required. `raw` (also `code`) is the code; it is stored
    as the command's `keyCode` and `raw`.
  - `commandId`: optional command ID (`[A-Za-z0-9_-]{1,15}`, e.g. `c_<8-hex>`). When present,
    updates/renames that exact command while preserving its `id`.
  - `oldName`: the present name of a command to rename (to `name`). On a Combined device with
    multiple same-named commands, specify `commandId` or `transport` (and `plugin` if two
    plugins share the name), else `409 Conflict` is returned. A rename (by `oldName` or
    `commandId`) keeps the device's `inputs` entries that named the command: they follow it (3.2).
  - `transport` / `plugin`: optional transport (and plugin ID for `plugin` commands) on a
    Combined device, or `"macro"` for a device command sequence (`macroSteps`).
  - `commandClass`: optional hold behavior class: `"auto"` (protocol default — IR/BT repeat while
    held, HTTP/TCP/MQTT/Plugin/Macro and the commands the device's `inputs` name fire once unless overridden;
    a Home Assistant command follows its own class of 12.2, docs/INPUT_MODEL.md), `"repeatable"` (repeat while held),
    or `"fire_once"` (execute once on initial press and suppress hold repeats). Sending `"auto"`
    removes any explicit override. The class is for a key kept pressed: a hold with a time of its
    own (a step's `hold`, `hold_secs`) is held whatever the class (docs/INPUT_MODEL.md section 4).
  - `icon`: optional stock or uploaded icon name (`1..63` chars: `[A-Za-z0-9._-]`, no leading `.`
    or `..`). Absent leaves the stored icon unchanged; `null` or `""` removes it; invalid returns
    `400`. Used on device pages (when the entry has no icon of its own) and as the fallback for
    activity on-screen buttons and favourites with no icon of their own. Also accepted on
    `commands-batch` and preserved by `device-save` when omitted from a command entry.
  - `class`: optional, what the command does to its device: `power_on`, `power_off`, `power_toggle`,
    `input`, `wake`, `toggle`, `step` or `action`. Without it the class follows from the name
    (`PowerOn`, `PowerOff`, `PowerToggle` and `Power`, a name that starts with `Input`), and a command
    that the device's `inputs` name (3.2) counts as an input. It decides
    which command the Hub powers the device with (4.4b), and whether a step may send it again when it
    failed (4.6 `on_fail`). `null`, `""` or an absent class in `device-save` removes it; an unknown one
    is refused here (`400`) and left out by `device-save`. Not to be confused with `commandClass`,
    which is about a held key. The commands of a `HomeAssistant` device have their class from the
    catalog (12.2).
  - `macroSteps`: required when `transport` is `"macro"`. Array of up to 32 sequential steps
    referencing commands of the same device (including across any transport on a Combined device)
    or delays:
    - Command step: `{"type": "command", "command": "...", "commandId": "...", "transport": "...", "plugin": "...", "hold": 1500, "stopOnError": true}` (`hold` optional, `0..10000` ms).
      `stopOnError` (optional, default `false`) ends the sequence at this step when the command
      could not be sent (its plugin is not running, a Bluetooth device has no paired host, no MQTT
      broker is connected) or its plugin answered `"ok": false`
      (the reply datagram of docs/PLUGINS.md, waited for up to 2 s; a held step is released as
      soon as its press is refused, else the reply is waited for up to 2 s after its release). A
      plugin that does not answer in time does not end it, and a device's own answer (HTTP, TCP,
      Bluetooth, Home Assistant) is not looked at. When the step's command is deleted from the
      device, the steps after it are left out of the stored sequence too, as they are not to run
      without it.
    - Wait step: `{"type": "delay", "delay": 500}` (`delay` `1..120000` ms).
    - Macros cannot reference themselves or other macros (returns `400`).
    - In an activity's sequences, a device's power sequence, its power command and Help, a macro's
      steps go out in the macro's place, and the next step waits for them (4.3). Sent any other
      way (a key, `POST /api/ir-send`, a command list) the macro runs on its own, as before.
  - `script`: a Bluetooth macro; it is stored as `BT:SCRIPT:<script>` with `"isMacro": true` and
    replaces `raw`. Sending the command runs it on the device's host, once per press, without
    waiting for its end (errors: 5.1, [Scripts](BLUETOOTH_HID_CODES.md#scripts)). `cancel_commands`
    and `cancel_activity` stop it. A script longer than 1013 bytes or with a line that is no step
    is refused with `400`, also as a `raw` or `code` that starts with `BT:SCRIPT:`, here, in
    `commands-batch` and in the `commands` of `device-save` (then nothing of it is saved).
  - `repeats` (1 to 20, higher is 20) and `port` are numbers or, from a form post, numeric text.
    `repeats` left out keeps the stored value (3 for a new command). It is stored and kept for
    clients, but it does not set how many frames a press sends: the device's `pressMinRepeats`
    does (3.2, 5.1), as on a stock Hub, where the trailing `:3` of a keycode is not read either.
  - `port`: the command's own IR port mask, 1 to 127 (3.1), used by a send instead of the device's
    `controlPort`, also when that is `0` (No Blasters). `0` (Default (Device Setting)) removes it, so the device's port applies; left
    out, the stored one is kept. For a Bluetooth or MQTT device, and for a Bluetooth (`HID:`,
    `G:HID`) or MQTT (`G:MQTT`) code, `port` and `repeats` are not stored. 3.6 treats both fields
    the same way.
  - `irKeyCode` and `irWhen` (plugin devices only, 3.4): the infrared alternative of the command.
    A string sets one (an invalid one is left out), `null` or `""` removes it, left out the stored
    one is kept; a new command without them gets those of the plugin manifest's `default_commands` or `optional_commands`
    entry of the same name. A plugin command with an `irKeyCode` stores `port` and `repeats` like
    an IR command; other plugin commands store neither. 3.6 treats both fields the same way.
- **Home Assistant devices (12.3).** The commands of a `HomeAssistant` device come from its
  catalog: a save to one answers `400` "the commands of a Home Assistant device come from its
  catalog". On a Combined device, `transport` `ha` with `ha` `{"device", "key"}` stores a command
  of a `HomeAssistant` device (3.10).
- **Response `200 OK`**: `{"ok": true, "commandId": "c_..."}`; `{"ok": false}` (also `200`) when the device does not
  exist or `deviceId` or `name` is missing.
- **Response `400`**: `{"ok": false, "error": "name must have a character other than <, > and control
  characters"}` when `name` has only those characters: names are stored without them, and such a
  command was dropped. Nothing is changed.
- **Response `409 Conflict`**: `{"ok": false, "error": "..."}` when `oldName` matches multiple
  commands on a Combined device without `commandId` or `transport`, and `"catalog being
  applied"` while a Home Assistant catalog is applied (12.1, as in 3.2).
- **Response `500`**: `{"ok": false, "error": "..."}` when `devices.json` could not be written (flash
  full); the stored devices are kept.
- **Response `413`**: `{"ok": false, "error": "..."}` when `devices.json` would grow to
  1,000,000 bytes or more (3.6); the stored devices are kept.

### 3.6 Batch Import Commands
#### `POST /api/commands-batch` or `POST /ir/commands-batch`
Imports multiple commands into a device in one atomic write.
- **Request Body**:
  ```json
  {
    "deviceId": "70321456",
    "commands": [
      {"name": "PowerOn", "raw": "0000 ...", "port": 7, "repeats": 3},
      {"name": "PowerOff", "raw": "0000 ...", "port": 7, "repeats": 3}
    ]
  }
  ```
- **Response `200 OK`**: `{"ok": true, "count": 2}` (`count`: the commands stored; an entry
  without `name`, with a `name` of only `<`, `>` and control characters, or without `raw` (or
  `code`) is skipped; on a Combined device an entry with
  `transport` `ha` needs no code, 3.10). `{"ok": false, "count": 0}` (also
  `200`) when the device does not exist or `commands` is not a list.
- **Response `400`**: `{"ok": false, "count": 0, "error": "the commands of a Home Assistant device
  come from its catalog"}` for a `HomeAssistant` device (12.3). Also, with an `error`, when a `raw`
  or `code` is a Bluetooth script (`BT:SCRIPT:`) over 1013 bytes or with a line that is no step:
  nothing of the batch is saved.
- **Response `409`**: `"catalog being applied"` while a Home Assistant catalog is applied (12.1).
- **Response `500`**: `{"ok": false, "count": 0, "error": "..."}` when `devices.json` could not be
  written (flash full); nothing was stored.
- **Response `413`**: `{"ok": false, "count": 0, "error": "..."}` when `devices.json` would grow to
  1,000,000 bytes or more (`CONFIG_FILE_MAX_BYTES`, `config_store.h`): hub_rf, hub_btstack, the
  MQTT inventory and the Logitech shim read less, and above 4 MB hub_daemon itself starts with no
  devices. Nothing was stored. Every save of `devices.json` and `activities.json` keeps this limit
  and answers `413` with this text (3.2, 3.3, 3.5, 3.7, 4.6, 4.7,
  `bt-link-device`), and so does a restore (`POST /import`, 9.2) of a larger section. A change that
  does not make the file longer than the configuration it replaces (both written the way the Hub
  writes them) is saved, so a file already that large may still shrink one change at a time.
  `GET /api/status` reports `devicesBytes` (the size of `devices.json` as the Hub writes it) and
  `configMaxBytes`. A body of more than 64 KB is refused before it is read: send a long list in
  pieces.

### 3.7 Delete Command
#### `POST /api/command-delete` or `POST /ir/delete-command` or `POST /bt/delete-command`
Deletes a command by `commandId` or name from a device.
- **Request Body**:
  ```json
  {
    "deviceId": "70321456",
    "command": "VolumeUp",
    "commandId": "c_1a2b3c4d"
  }
  ```
  `name` is accepted for `command`, `id` for `deviceId`. Optional `commandId`, `transport`, and
  `plugin` disambiguate same-named commands on a Combined device.
- **Response `200 OK`**: `{"ok": true}`; `{"ok": false}` (also `200`) when the device or the
  command does not exist. The device's `inputs` entries that named the command go with it (3.2).
- **Response `400`**: `{"ok": false, "error": "the commands of a Home Assistant device come from
  its catalog"}` for a `HomeAssistant` device (12.3): its commands leave with the catalog.
- **Response `409 Conflict`**: `{"ok": false, "error": "..."}` when `command` matches multiple
  commands on a Combined device without `commandId` or `transport`, and `"catalog being
  applied"` while a Home Assistant catalog is applied (12.1).
- **Response `500`**: `{"ok": false, "error": "..."}` when `devices.json` could not be written (flash
  full); the stored devices are kept.
- **Response `413`**: `{"ok": false, "error": "..."}` when `devices.json` would grow to
  1,000,000 bytes or more (3.6); the stored devices are kept.

### 3.8 Device MQTT Test
Publishes the MQTT pulse of a device once, the way a command to an MQTT-type device does (8.1,
"MQTT-type devices"): `"1"` on the resolved topic, then `"0"` after the pulse.

#### `POST /api/device-mqtt-test`
- **Request Body**: `{"deviceId": "3", "device": "Plug", "command": "PowerToggle", "topic": "{base_topic}/button/{device}/{command}", "pulseMs": 1000}`.
  `topic` (also `mqttTopic`) overrides the device's `mqttTopic`. `pulseMs` (also `mqttPulse`)
  defaults to 1000: the device's stored `mqttPulseMs` is not used by this route. `device` is the
  text put in place of `{device}`; it defaults to the device id (`deviceId`, also `id`), not the
  device's name. `command` defaults to `PowerToggle`.
- **Response `200 OK`**: `{"ok": true, "pulseMs": 1000, "topic": "harmony/hub/button/Plug/PowerToggle", "message": "MQTT test publish sent"}`.
- **Response `503`**: `{"ok": false, "error": "MQTT broker not connected"}`: MQTT is disabled or the broker is not connected.

### 3.9 HTTP and TCP Devices
A command to an HTTP device is one request to `netHost:netPort` (HTTPS with `netTls`); a command
to a TCP device opens a connection, sends `tcpPayload` and closes it. Both run on one worker
thread in the order they come: the key path never waits for the device. A press and each repeat
of a held key send the command; a release sends nothing. In `httpPath` (percent-encoded),
`httpBody` and `tcpPayload`, `{device}` and `{command}` are replaced with the device and command
name. `tcpFormat` `text` decodes `\r`, `\n`, `\t`, `\\` and `\xHH`; `hex` sends the hex digits as
bytes (spaces and `:` between them are ignored). An HTTP request has `Connection: close`, the
device's headers, `Authorization: Basic ...` or `Bearer ...`, and a `Content-Type`
(`httpContentType`, else `application/json` for a body starting with `{` or `[`, else
`text/plain`). Redirects are not followed. A command may carry its own `httpHeaders` (a
`SOAPACTION` per action): they are sent first, and a device header of the same name is left out
(8 headers in all).

A TCP device closes the connection right after the write. Some devices drop a command when the
close follows it at once (a Sony receiver on port 33335 does, harmony-ng#884): `tcpCloseDelayMs`
(1 to 1000) keeps the connection open that long after the write, or until the device sends
something back or closes, whichever comes first. The send queue does not wait for it: the next
command, for this device or another, goes out at once. A command for the same device while its
connection is still open is written on that connection, and the delay starts again from it, so a
burst of key presses goes over one connection, closed that long after the last. Plain TCP only: a
device with `netTls` closes at once. `POST /api/device-net-test` already waits for the answer and
does not hold the connection; it and a connection check first close one held for the device.

TLS (BearSSL, TLS 1.0 to 1.2) checks the certificate by `netTlsVerify`:
- `verify`: it must chain to a CA in `/data/harmony/cacert.pem` and name `netHost` (a certificate
  for an IP address is not supported: use `pin` for one);
- `pin`: the first key the device shows is kept in `config/tls_pins.json` (by `host:port`), and
  a connection with another key is refused until the pin is forgotten (below);
- `insecure`: any certificate (encryption only).

A clock that is not set yet (before the build date) is taken as the build date for the
certificate dates.

#### `POST /api/device-net-test`
Runs a command of an HTTP or TCP device now and waits for it (up to about 4 times
`netTimeoutMs`). Without `command`: the connection and TLS handshake only.
- **Request Body**: `{"id": "50", "command": "Power"}` (`deviceId` is accepted as well).
- **Response `200 OK`**: `{"ok": true, "status": 200, "response": "{\"done\":true}", "tlsFingerprint": "9f86...", "pinned": true}`.
  `ok` is false with an `error` when the request failed or answered 400 or more. `response` is
  the start of the answer (512 bytes at most; for TCP the first data the device sent back).
  `tlsFingerprint` is the SHA-256 of the server's raw public key (the key bytes of the
  certificate, not the SubjectPublicKeyInfo, so not what `openssl x509 -pubkey` hashes to);
  `pinned` is set when this run pinned it. A command from a remote key is sent once per press (a
  held key sends no repeats), and one still queued after 2 s, or for a device that timed out in
  the last 10 s, is dropped (`dropped:` in the log). Only a live key is dropped: a person's press
  that arrives late is wrong, while a command of an automation must arrive. Live keys are the
  hard keys, the screen buttons and the device pages of a touchscreen remote (hub_rf), the keys
  of a Bluetooth remote, the remote views of both web UIs, and any `ir-send` or `send_command`
  with `"live": true` (5.1, 10.3). Activity steps and every other `ir-send`, MQTT and WebSocket
  send (Home Assistant, scripts, the Logitech protocol) wait in the queue and go out in order. A
  send answers `ok` when it is queued, also one that is dropped later; a lone `hold` or `repeat`
  answers `ok` and sends nothing. The queue holds 16 sends. When it is full, a send is refused:
  `ir-send` answers `503` `"send queue full"`, an activity step is lost and logged once (`[!] Orch:
  activity '<id>' step '<step>' lost`), and a live key takes the place of the oldest live key
  that is over 1 s old (late for a key pressed now). The host is resolved once per send; a host
  with any address on the Hub itself (loopback) is refused, and the connection goes to the
  addresses that were checked.
- **Response `400`**: not an HTTP or TCP device. **`404`**: no device with that id, or no
  command of that name.

#### `POST /api/device-net-pin-forget`
- **Request Body**: `{"id": "50"}` (a combined device also names the connection:
  `"transport": "http"` or `"tcp"`).
- **Response `200 OK`**: `{"ok": true, "removed": true}` (`removed` false when no key was
  pinned for the device's host and port).

### 3.10 Combined Devices
A device of type `Combined` sends each command over its own transport, so one device can mix
infrared, Bluetooth, HTTP, TCP, MQTT and plugin commands (a TV driven by its plugin, with IR for
the inputs the plugin cannot select; a receiver on Telnet and HTTP).
- `transports`: the ones the device uses, in order, from `ir`, `bt`, `http`, `tcp`, `mqtt`,
  `plugin`, `ha`. The first is the transport of a command that names none (or an unknown name);
  `ha` may not be first (`400`).
- An `ha` command points at a command of a `HomeAssistant` device (12.3) and stores nothing else
  but its own `icon` (3.5): `{"name": "Lights", "transport": "ha", "ha": {"device": "21", "key": "toggle"}}`. The
  `commands` of `device-save`, `command-save` and `commands-batch` take it; the device must be a
  `HomeAssistant` device with that command (`400`), and a new one must point at an exported
  command (`400` "not exported by Home Assistant"). It is sent through that `HomeAssistant`
  device (12.4): the `ha_command` names the device and command it points at.
- The settings of each listed transport are the usual device fields: `controlPort` (IR),
  `bdaddr` and the `bt*` fields (BT), `mqttTopic` and `mqttPulseMs` (MQTT), `plugin` and `config`
  (single plugin) or `plugins` (object mapping `<plugin_id>` to its config object for multiple
  plugins on the same Combined device; `plugin` and `config` stay synced to the primary plugin).
  The HTTP and TCP connections are the objects `http` and `tcp`, with the fields of an
  HTTP or TCP device (3.9): `netHost`, `netPort`, `netTls`, `httpHeaders`, `httpAuthType`, and so
  on. `http.httpPassword` and `http.httpToken` are never returned (`hasHttpPassword`,
  `hasHttpToken` inside `http`), and a save without them keeps the stored ones for the same
  address. A save keeps the settings of the listed transports, and of a transport taken off
  the list while a command still names it (or, for HTTP / TCP, while its connection object is
  there): ticking it again restores it. `"http": null` (or `"tcp": null`) removes a kept
  connection, with its credentials, once no transport lists it and no command names it; while
  one still does, the save is refused with `400`.
- Each command has a stable `id` (`[A-Za-z0-9_-]{1,15}`, generated as `c_<8-hex>` when omitted).
  A `device-save` command without `id` keeps the stored id of the command in the same
  `(name, transport, plugin)` slot; a rename through `device-save` is a new slot and gets a new id
  unless the command carries its `id`. A rename through `command-save` (`oldName` or `commandId`)
  keeps the id. Each command has a `transport`, and the
  fields of that transport only: `keyCode`, `port` and
  `repeats` (IR), `HID:` codes (BT), `PLUGIN:<id>:<sub>` and optional `plugin` (plugin),
  `HTTP:<name>` with the
  request fields, or `TCP:<name>` with `tcpPayload` (3.9). Connect and Disconnect are added (BT)
  when `bt` is listed. A plugin command keeps its infrared alternative (`irKeyCode`, `irWhen`,
  evaluated against `plugins[<id>]`).
- `stateSource` (section 13): `bt_link` follows the device's `bdaddr`, `plugin` the primary
  `plugin`, and a `probe` without `stateProbe` connects to the `netHost` and `netPort` of the
  first `http` or `tcp` transport in `transports` (13.3).
- A command whose `transport` is taken off the list (or whose `plugin` is removed from `plugins`)
  keeps it and is not sent while it is off:
  `POST /api/ir-send` answers `409` with `"error": "The command's transport is not on the
  device's list"` (a command name the device does not have: `"The device has no command of that
  name"`, `500`), as does a WebSocket or MQTT `send_command`, also a queued one (a list of
  commands or `num_repeats`: the whole job is refused). An activity dry run marks such a step
  with `"notSent": "transport off"`; the run skips it.
- Command names are unique per `(name, transport, plugin)` slot on a combined device, compared as
  the sender looks them up: case
  ignored, as stored (without `<`, `>` and control characters). Same-named commands on different
  transports or different plugins (e.g. `Play` [IR], `Play` [BT], `Play` [kodi]) are allowed and
  receive distinct `id` values. A `device-save` that sets the
  commands, or converts a device, and leaves two of one name in the same `(transport, plugin)`
  slot is refused with `400` and an
  `error` naming it. `command-save` and `commands-batch` match within the resolved
  `(name, transport, plugin)` slot (or by `commandId`); a rename onto another command's name in
  the same slot is `400`, with an `error` naming that command. A device that holds such a pair from
  before still takes a `command-save` of any other command; only a save into the pair's own slot
  is `400` (rename one of the two to clear it).
- Activity steps, device power sequence steps and remote key/screen button mappings may carry
  `commandId`, `transport` and `plugin` alongside `command`, so they survive renames and target a
  specific command in a pair. If a `commandId` is no longer present, lookup falls back to
  `command` name within the given `transport` and `plugin` (a step keeps `plugin` only with
  `"transport": "plugin"` or no transport). These senders never answer `409` for an ambiguous
  name: they send the first match.
- `POST /api/command-save` and `POST /api/commands-batch` take `transport` per command: one the
  device lists, or the command's own while it is off the list (an edit that keeps it there).
  Any other or unknown `transport` is refused with `400` (in a batch, nothing is saved). Without
  `transport` the code tells (`PLUGIN:`, `G:MQTT`, `HID:`, `HTTP:`, `TCP:`; a `G:` code, raw
  timings `F<carrier>P..S..` or Pronto hex of 6 or more 4-digit words is IR): a stored command
  keeps its transport unless its new code plainly belongs to another listed one (a learned IR
  code saved over a plugin command goes on IR); a new command takes its code's transport when
  listed, else the device's first. A command without a code is taken only for HTTP and TCP.
  A plugin command's plugin is the request's `plugin`, else the one of the `PLUGIN:<id>` code
  sent, else the stored command's `plugin`, else the one of its stored code (a rename without
  `raw` keeps it, as the sender reads it), else the device's. A save by name (no `commandId`, no
  `oldName`; a batch entry without `commandId`) takes as the stored command the one plugin
  command of that name, also when a command of another transport has the name too; when plugins
  have one each, the device's plugin decides.
- A save with `"type": "Combined"` turns a device of one transport into a combined one: that
  transport is listed (unless the save lists them), an HTTP or TCP connection moves into
  `http` / `tcp`, and every command gets that transport (a plugin device's commands keep their
  `irKeyCode`). A combined device stays combined (there is no way back but deleting it): a save
  may carry `type` `Combined` or `plugin:<its plugin>` (the plugin settings form sends that) and
  then updates the fields it carries; any other `type` is refused with `400`. The plugin is
  changed with the `plugin` field, not with `plugin:<other id>`.
- Plugin manifest ranges and the infrared alternative apply only to the plugin commands of a
  combined device.
- Older firmware loads a combined device as an IR device, and its next save drops `transports`,
  `http`, `tcp` and each command's `transport`: after an update that saved combined devices there
  is no way back to an older release without losing them.
- `POST /api/device-net-test` runs an HTTP or TCP command over its connection; without
  `command` it needs `"transport": "http"` or `"tcp"` (else `400`).

```json
{"id": "12", "name": "Receiver", "type": "Combined", "transports": ["tcp", "http", "ir"],
 "controlPort": 1, "tcp": {"netHost": "192.0.2.10", "netPort": 23},
 "http": {"netHost": "192.0.2.10", "netPort": 8080},
 "commands": [
   {"name": "PowerOn", "transport": "tcp", "tcpPayload": "PWON\\r"},
   {"name": "Status", "transport": "http", "httpPath": "/goform/formMainZone_MainZoneXml.xml"},
   {"name": "HDMI 1", "transport": "ir", "keyCode": "0000 006D ...", "port": 2}]}
```


### 3.11 Combine Devices
#### `POST /api/devices/combine`
Makes 2 to 8 devices into one new device of type `Combined` (3.10), points everything that used
them at it, and deletes them, in one request. Admin only.
```json
{"sources": ["1", "3"], "name": "Living room", "preview": true}
```
- **The new device** gets the smallest free id and `name` (1 to 63 bytes, not the name or id of
  a Home Assistant device), and is stored before the Home Assistant devices. The first source's
  settings lead (delays, `pressMinRepeats`, `repeatPerHold`, icon, state, the infrared outputs);
  each other one brings its transports and their settings (`bdaddr` and the `bt*` fields, `http`,
  `tcp`, the `mqtt*` fields, its plugins into `plugins`). Every command comes along with its
  transport (a device of one transport is converted as a save with `"type": "Combined"` does,
  3.10). An infrared command of a device whose `controlPort` differs from the new device's keeps
  it as its own `port`. A plugin command without a `plugin` of a source with one plugin gets it.
- **Power**: `powerOnSequence` and `powerOffSequence` power each source that is not
  `isPowerAlwaysOn`, one after the other: its own sequence, else the step of the power command the
  engine would have sent for it (`PowerOn`, else its toggle; the same for off) with its
  `interDeviceDelay` as the `delay`. The new device is `isPowerAlwaysOn` only when every source is,
  and its `powerOnDelay` is the longest. A device's own power is left out of an activity whose
  start or stop sequence powers it. So the steps that power a source (`PowerOn` or a toggle at the
  start, `PowerOff` or a toggle at the stop) go out of the activities that use one of the sources:
  the new device's own sequences power all of them, also those the activity did not use, and are left
  out as a whole on a switch between two activities that use the device. At the stop that includes the key
  that puts a source to sleep: the last command of a `powerOffSequence` that has no power command, such as
  `Sleep`. The place of such a step in the sequence and its rules are lost; the longest `delay` of the start
  steps becomes the `powerOnDelay` when that is shorter. `Delay` steps stay. The power steps of a sequence
  all stay when a source's own power cannot stand in for one of them: it does not send that command
  (`Zone2On`, a toggle where it sends `PowerOn`) or holds it shorter, or an `If` step (4.6c) reads the
  present state of that source (a condition without `"at": "start"`) before its power step at the start, or
  after it at the stop. Then the power steps of the other sources that the sequence does not power are added,
  at the start as the first steps, at the stop as the last ones (before a `Switched` step), with their waits
  in the `delay` of the power steps. Of these added steps, one that is no power command (`Sleep`) is sent on
  every switch away from or to that activity, and the `Delay` steps after it run too. The Power Off
  activity (`-1`) stays as it is. `powerSteps` counts the changed activities.
- **Inputs**: the sources' `inputs` one after the other. A source whose inputs are picked through
  its menu (`inputSwitching`, 4.6a) must be the only one with inputs; its `inputSwitching` is the
  new device's. Each input's `command`, and the menu's `open`, `next`, `previous` and `confirm`,
  follow their source's commands; an input name an earlier source has gets the device's name after it
  (`inputs` in the answer), and so do an `If` step's condition (4.6c) and a step's `verify` (4.6) that name
  it. In an activity's `inputTargets` the first source's target moves to the
  new device; another source's target becomes a `Command` step of its input's command in the
  `startSequence`, before the `Switched` step (`inputSteps` counts them). A target that names an input
  its device no longer has is dropped.
- **Command names**: a command whose name (case ignored) an earlier source already has in the
  same `(transport, plugin)` slot gets the device's name after it: `PowerOn (Soundbar)`. Its id
  stays unless an earlier source has it (then a new `c_<8-hex>`). A macro's steps follow its own
  device's commands. `renamed` lists them. A command an input or the input menu selects keeps its name on no
  other transport either (an input names its command by name only), and the source whose number keys
  an activity uses (`numpadDevice` in the remote maps of the six slots, 7.6) keeps its command names: the keys find commands by name. A renamed
  command keeps what its old name meant: a power command gets its `class` (`power_on`,
  `power_off`, `power_toggle`), a command sent once by its name (`Mute`, a toggle) gets
  `"commandClass": "fire_once"`, unless it has one. A name too long for the suffix is cut on a
  whole character.
- **State**: a condition or a `verify` on the state of a source looks at the new device's state after
  that, which is the first source's (13.1).
- **References moved to the new device**: every `deviceId`, `targetDevice` and `numpadDevice`,
  `deviceIds` and a map's `deviceOrder` (the new id once, in the place of the first source),
  `inputTargets` (above), in the activities, the
  other devices (and a Bluetooth trigger, `btTriggerDeviceId` with `btTriggerCommandName`), the
  remote maps of all six slots and the Bluetooth remote's (key bindings, favorites, screen
  buttons, the keyboard's `targets`) and the web remote layouts (7.6). A step or binding that
  names a command of a source gets its new `command`, `commandId` and `transport` (and
  `plugin`), so it keeps its command next to one of the same name on another transport; a
  command name the source did not have stays as it is. The sources' own pages in the maps
  (`devices/<id>`) become one page of the new device: the first source's key wins, the others
  add the keys it does not have. Of the layouts `device_<id>` and `web_device_<id>`, the first
  source's become the new device's.
- **Links** (3.12): the new device is linked to every device a source was linked to. Links between
  the sources go.
- **Refused** with `400` and an `error`, nothing changed: fewer than 2 or more than 8 sources, one
  twice, an unknown one, a Home Assistant device (12.3), two that need the one connection a
  device has of a kind (Bluetooth, HTTP, TCP, MQTT), or the same plugin twice; a source that
  picks inputs through a menu when another one has inputs; more than 32 inputs or 16 links together; a first
  source with a `stateSource` (13.1) and another one powered by a toggle, by its own
  power or by a step of an activity (that state would decide whether the toggle is sent); an activity that
  uses one of the sources and switches one on or off that is `isPowerAlwaysOn` (turn that setting off first);
  an activity whose sequence the added power and input steps make longer than 64 steps, or, with an `If`
  step, longer than 4.6c allows; activities that use the number keys of two of the sources; a remote map or layout that cannot be read, or that would grow to 256 KiB or more; a
  `name` that is empty, too long, or a Home Assistant device's; device state settings (13.1) the
  new device could not use. `409` while an
  activity runs or switches (the power states of the sources would not follow: turn it off
  first), while a Home Assistant catalog is applied, or when a remote map could not be written
  or was saved by an editor meanwhile (then nothing was changed either).
- **One go**: the new device is saved beside the sources first, then the activities and the maps
  move to it, and the sources go last; a step that fails puts back what the steps before it
  wrote. A power cut in between leaves the sources and the new device side by side, with no
  reference to a device that is gone.
- **Not moved**: what a plugin keeps about a device on its own side (it sees the new id). The
  Bluetooth pairing goes with `bdaddr`. MQTT discovery (8.1) follows the device list: the sources'
  entities go and the new device's come.
- **`preview: true`** changes nothing, also while an activity runs, and answers what the request
  would do.
- **Response `200`**:
  ```json
  {"ok": true, "id": "5", "device": {"id": "5", "name": "Living room", "type": "Combined",
   "transports": ["ir", "bt"], "commands": [{"id": "c_1", "name": "PowerOn", "transport": "ir"}]},
   "renamed": [{"deviceId": "3", "from": "PowerOn", "to": "PowerOn (Soundbar)"}],
   "inputs": [{"deviceId": "3", "from": "HDMI 1", "to": "HDMI 1 (Soundbar)"}], "inputSteps": 1,
   "powerSteps": 1, "activities": 2, "devices": 1, "maps": [{"file": "remote_slot1_map.json", "changes": 4}]}
  ```
  `activities` and `devices`: how many of them changed; `maps`: the files that changed. With
  `preview`, `"preview": true` as well. `device` holds no connection secrets.

### 3.12 Linked Devices
Capability `linked_devices`; a Hub without it ignores the field.

The user links devices that work together, for example a TV and its soundbar. The plugin of each of
them then also gets the events of the other one (`docs/PLUGINS.md`, "Events from the Hub").

```json
{"id": "3", "name": "Samsung TV", "linkedDevices": ["7"]}
{"id": "7", "name": "Samsung Soundbar", "linkedDevices": ["3"]}
```

- **A link only informs.** The Hub never switches a device, plans a step or changes a state because
  of a link. What is switched together is the job of an activity (section 4). A client that offers the
  setting says so.
- **It is not a Combined device** (3.10): that is one device with several transports. Linked devices
  stay separate, each with its own commands, state and place in activities. A device of any kind can
  be linked, with or without a plugin.
- **Both ways.** `linkedDevices` in a `device-save` (3.2) is the whole list of that device. The Hub
  changes the other devices in the same write: one that is new in the list gets the link back, one that is
  gone from it loses it. `null` or `[]` removes all links of the device; left out, they are kept, so a
  client that does not know the field changes nothing.
- **No chains.** With 3 linked to 7 and 3 linked to 9, nothing links 7 and 9.
- **Limits.** Ids as strings or numbers, stored as strings; at most 16 links per device. A save is refused with
  `400`, naming the reason, and changes nothing: the device's own id, an id the Hub does not have, an id
  given twice, something that is not a list of ids, or a 17th link on this device or on the other one.
- **Deleting** a device removes its links on the other devices. A link does not keep a device from being
  deleted (3.3). **Combining** devices moves their links to the new one (3.11).
- **`HomeAssistant` devices** (12.3) can be linked too. A new catalog keeps their links, as it keeps
  their `icon`. A device that left the export is not kept because of a link.
- **Loading and import** (9.2). A link that only one of the two devices names counts and is completed.
  An id the list does not have, the device's own id and links over the limit are left out, with one log
  line each. An import keeps the Hub's own `HomeAssistant` devices, and their link with a device of the
  file counts only when both name it: the same id can be another device there.
- **Older firmware** keeps only the device fields it knows: after a downgrade the links are lost
  the next time it writes the devices file.
- A change of links is a change of `devices` in `config_changed` (10.10), and counts from the next
  event on. No plugin is restarted.

---

## 4. Activities & Orchestration

### 4.1 List Activities
#### `GET /api/activities`
Returns all configured activities, active activity ID, and state enum. The list is in Display
Order (`order`, lowest first; equal orders keep their place). The Hub keeps `activities.json` in
that order (written back once at load when it was not), so the remotes and MQTT list the
activities the same way; an activity without `order` gets one after the highest (99 at most).
- **Response `200 OK`**:
  ```json
  {
    "activities": [
      {
        "id": "123456",
        "name": "Watch Apple TV",
        "type": "Custom",
        "icon": "apple_tv.png",
        "order": 1,
        "deviceIds": ["70321456"],
        "startSequence": [],
        "stopSequence": []
      }
    ],
    "currentId": "-1",
    "state": 0
  }
  ```

### 4.2 Current Activity State
#### `GET /api/activity` or `GET /api/current_activity`
Returns active activity and orchestration status.
- **Response `200 OK`**:
  ```json
  {
    "activity": "-1",
    "state": 0,
    "busy": false,
    "queued": null,
    "sending": false
  }
  ```
  - `state`: `0` = Idle / Stopped, `1` = Starting, `2` = Running, `3` = Stopping.
  - `busy`: an activity change holds the interlock. It ends when the activity counts as switched, which can be before its last commands are sent.
  - `sending`: commands of the last activity change or Help, including background steps, are still to be sent, or the steps of a device power request (4.4b).
  - `queued`: the activity start or power off waiting for the next step boundary (4.3): the end of
    the command that goes out or of an input menu walk, or of the commands of a device power
    request (then `busy` is `false` and `sending` `true`; it starts when the request's warm-up
    begins, 4.4b).
  - `target`: only while `state` is `1` or `3`: the activity the Hub is going to, `"-1"` for a power off.
    `activity` is still the previous one then. Capability `activity_target`.
  - `ask`, `failed`: only while there is something to say: the step that waits for an answer, and the
    step that ended the last transition (4.3a).

### 4.3 Start Activity
#### `POST /api/activity` or `POST /api/activity-start`
Switches to or starts the target activity sequence.
- **Request Body**:
  ```json
  {
    "activity": "123456",
    "dry_run": false
  }
  ```
- **Response `200 OK`**:
  ```json
  {
    "ok": true,
    "success": true,
    "state": "starting"
  }
  ```
- **While a transition runs**, the request takes over from it at the next step boundary, the moment
  the command of the current step is out: the steps not sent yet are dropped, waits (a `Delay`, a
  warm-up) end at once, a key held by a step is released, and the steps of the new activity are
  built from the devices that are on:
  - a device that is on and belongs to the new activity is left alone, also when the interrupted
    start powered it on (the rest of its warm-up is waited for); one that is on and does not belong
    to it is powered off; one that is off is powered on. So no power toggle is sent a second time;
  - whether a device is on: its device state (13) when it has one that counts (4.6b), else what the Hub
    sent, or the answer to a Help question (4.11);
  - a power toggle of the running transition is left out when the Hub learns, after it planned the
    step, that the device is already as the step wants it: an earlier power command was refused in the
    meantime, or a Help question was answered. The step's frame says `skipped` (10.9), its delay
    still runs, and it is no failed step;
  - a device powered off during its warm-up (`powerOnDelay`) can ignore the command while it starts.
    When nothing confirms its power off (infrared, TCP, MQTT; not a plugin, HTTP, Bluetooth or
    Home Assistant), a discrete power off goes out at once and once more when the warm-up is over
    (`Power off <name> again`); a power toggle, and a power-off sequence without a discrete power
    off, go out only then (when the switch takes longer than the warm-up, both go out at its end).
    A power step that the user put in a sequence keeps its place.
    Both are background steps, so the switch does not wait for them, and a
    next request before they are out drops them and plans them again: a device it uses is powered
    on (or left on), any other one still gets its power off when its warm-up is over. Not for a
    device without a warm-up, a Bluetooth host, or a device the new activity's start sequence uses;
  - of the leaving activity's stop sequence, the steps already sent are not sent again;
  - the steps after a `Switched` marker that have not gone out yet are dropped in the same way, by a
    start and by a power off, also when the transition itself has completed. Only Help (4.11)
    sends them first.

  A request for the running transition's own target changes nothing, and one for the activity the
  Hub is in (no transition running) sends nothing and drops nothing, unless the last transition
  failed or was cancelled on the way (4.3a, 4.5): then it switches back what that one had switched.
- When the boundary is not reached yet, the request is queued: the reply is
  `{"ok": true, "success": true, "state": "queued"}`. That is while a command goes out (up to a few
  hundred ms), during an input menu walk (3.2 `inputSwitching`), and while the commands of a device power
  request go out (4.4b): a start or a power off cuts neither (a cancel, 4.5, stops both at once). One request is queued at a time, the latest
  replaces an earlier one, and a request for the running transition's own target drops the queue.
  `GET /api/activity` shows the queued id in `queued` (`null` when none), and so does the
  `activity_state` event (10.8), sent whenever the queue changes.
- **The device state** (13) decides in every switch, for a device whose state is known: a step whose
  result it shows already is left out when sending it could do harm (4.6b), and a device that both activities use and that is off (the
  user switched it off by hand) is powered on.
- `id` is accepted for `activity`. The body must be JSON.
- **With `"dry_run": true`** nothing is sent and nothing changes: the answer is the plan of the
  switch instead of `ok`, `success` and `state`. `type` is the step type as a number (`0` a delay, `2` a
  device command, `4` the point where the activity counts as switched), `delayMs` the time the
  step takes (a step with a `hold`, 4.6, also has `holdMs`: the key is held that long before its
  delay runs), `switchedDurationMs` the time until that point, `backgroundSteps` the steps of a
  sequence that follow its `Switched` step and `trueEndMs` the time until the last of them:
  ```json
  {
    "target": "123456",
    "switchedDurationMs": 700,
    "trueEndMs": 700,
    "steps": [
      {"description": "Starting: PowerOn", "type": 2, "deviceId": "70321456", "command": "PowerOn", "delayMs": 250},
      {"description": "Starting: Delay 200ms", "type": 0, "delayMs": 200},
      {"description": "Activity switched", "type": 4, "stepType": "Switched", "delayMs": 0}
    ],
    "backgroundSteps": []
  }
  ```
- **A device macro in a sequence** (a step whose command has `"transport": "macro"`, 3.2) goes out
  as the macro's own steps, in its place: each command as a step for the macro's device, each wait
  as a delay. Between two commands of the macro the gap is the device's `interKeyDelay` (the gap
  the macro's commands get when sent alone); after the last one comes the gap of the step the
  macro replaces. So the next step waits for the whole macro, and with one infrared transmitter
  the commands of two devices never mix (a receiver's `InputTuner`, a wait, `InputFM`, then the
  TV's input). The dry run lists the macro's steps as
  `"<the step's description>: <command>"` and `"<the step's description>: Delay <n>ms"`, and
  `switchedDurationMs` and `trueEndMs` count them; after the `Switched` step each of them is a
  background step with its own `relativeOffsetMs`, and the steps after the macro move by its
  length. A cancel (4.5) stops them as any other step. A command step of the macro with
  `stopOnError` that cannot be sent counts in `failedSteps` and the rest of that macro is not sent
  (logged); the sequence goes on with its next step. A plugin's `"ok": false` reply is not waited
  for here. The rules that look at a step's name (devices both activities use, the power steps a
  device-power job took over) look at the macro's own name; Help (4.11) leaves out a power toggle
  inside a macro, as any other, and asks about it.
  A step that the device state would leave out now (4.6b) is listed with `"notSent"` and the reason
  (`"already on"`), and so are the rest of its macro and the `Delay` and warm-up steps that go with it;
  one of these that gets shorter has its new length in `delayMs` and `description`. The `delayMs` of a
  step that is left out after another one was sent is still waited. `switchedDurationMs`,
  `trueEndMs` and `relativeOffsetMs` stay those of the whole plan. The real switch looks again when the
  step is due.
  With `If` steps (4.6c) the plan has both branches of each, flat: the `If` (`"stepType": "If"`, `type` `7`),
  the steps of its `then`, those of its `else`. A step in a branch has `parent`, the number of its `If`
  (the steps count from 1, `backgroundSteps` after `steps`), and `branch`, `then` or `else`. The `If`
  has `takes`, the branch it would take now, with `condition` and `read` as in its frame (10.9), and
  `decided` `false`: the choice is made when the step is reached, and an `"at": "start"` part reads the
  state of now here. The steps of the other branch have `"notSent": "branch not taken"`; `switchedDurationMs`,
  `trueEndMs` and `relativeOffsetMs` count the marked branch only:
  ```json
  {"description": "Starting: If", "type": 7, "stepType": "If", "delayMs": 0, "condition": "true",
   "takes": "then", "decided": false,
   "read": [{"deviceId": "2", "from": "state", "available": true, "power": "on", "input": null}]}
  {"description": "Starting: InputHdmi1", "type": 2, "deviceId": "1", "command": "InputHdmi1",
   "delayMs": 250, "parent": 1, "branch": "then"}
  {"description": "Starting: InputHdmi2", "type": 2, "deviceId": "1", "command": "InputHdmi2",
   "notSent": "branch not taken", "delayMs": 250, "parent": 1, "branch": "else"}
  ```
  An input menu walk (4.6a) begins at the input that the last start step before it selects, else at the one the device
  is on. When only a step in a branch selects one, the walk is listed as it would be without that step, as one
  step of `type` `8` when the device is on that input now, and worked out again when its turn comes.
  A dry run is not queued: while a transition runs it answers `409` (`"Interlock busy"`). It lists
  the whole plan; when it cannot, it answers `500` (`"Could not build the plan"`, or `"The plan is
  too large to list"` past about 400 KB, which no configuration reaches), never an empty `steps`.
- **Error `400`**: `{"ok": false, "error": "Missing activity parameter"}` without `activity`.
- **Error `404`**: `{"ok": false, "error": "Activity not found"}` when no activity has that id.
  Nothing is sent, and nothing is queued for it either. The WebSocket and MQTT `start_activity`
  answer the same (10.4). A dry run does not check the id.
- **Error `409`**: the activity has a step this Hub cannot run (4.6c), for example one that a newer Hub
  stored: `{"ok": false, "error": "startSequence[3]: unknown step type \"Loop\""}`, as a save would refuse
  it, also for a dry run. Nothing is sent. The other activities start, and a power off always works: it
  leaves such a step out.
- **Error `500`**: the transition could not be built:
  `{"ok": false, "error": "Could not build the transition"}`. Errors of this route and of
  4.4 have this `ok` / `error` form. A success has `"ok": true` too, and `success` for older
  clients.

### 4.3a A step that failed
#### `POST /api/activity/step-answer`
A step that fails is reported and the sequence goes on with the next one, unless the step says
otherwise with `on_fail` (4.6). Capability `fsm`.
- **`"on_fail": "ask"`**: the transition waits at that step, for 60 s at most, and the activity state
  (4.2, 10.8) says what about:
  ```json
  {"activity": "-1", "state": 1, "target": "123456", "busy": true, "sending": true, "queued": null,
   "ask": {"activity": "123456", "step": 2, "device": "70321456", "command": "InputHdmi2",
           "reason": "host not connected"}}
  ```
  `activity` is where the transition goes, `step` the number of the step's `activity_progress` frame
  (10.9), `reason` a text for people. The answer:
  ```json
  {"answer": "retry", "activity": "123456", "step": 2}
  ```
  `retry` always sends the command again, whatever its class: also a power toggle, which
  `"on_fail": "retry"` sends again only when that does no harm (4.6), because here the user has
  decided (when it fails again, the Hub asks again). `skip`
  goes on with the next step, `abort` ends the transition as below. Without an answer in time the
  sequence goes on, as with `skip`. `step` and `activity` are the values of the question: `step` is
  required, so an answer that comes too late cannot reach the question about another step; with
  `activity` (optional) it cannot reach the one of the next transition either. Another request (a
  start, a power off, a cancel) ends the question, as it ends every wait.
- **`"on_fail": "abort"`**, or the answer `abort`: the transition ends there. The Hub stays in the
  activity it was in (`state` running, or idle in PowerOff), the steps left are not sent, and the
  activity state has the step, with the same fields, as `failed`, until the next start, power off,
  restart (4.3b), re-send of Off (4.4) or cancel. The Hub remembers which devices the transition switched: the next start or power off is
  built from the devices that are on, as when it takes over from a running one (4.3), so starting the
  activity again sends no power toggle a second time.
- Two places where nobody is asked: a step after a `Switched` marker (the activity is already in use) and
  a device power request (4.4b). `ask` is reported there and the sequence goes on. `abort` drops
  the other steps of the same tail, but not those that switch a device on or off (a macro that does
  goes out whole): a TV that refuses its power off does not leave the amplifier on. In a device power
  request it drops the other steps. The activity does not change.
- In Help (4.11) `ask` works as in a start; `abort` ends Help, and its activity goes on running,
  without `failed`.
- **Response `200 OK`**: `{"ok": true}`
- **Error `400`**: `answer` is not `retry`, `skip` or `abort`, `step` is missing or not a step
  number, or `activity` is not an activity id.
- **Error `409`**: `{"ok": false, "error": "No step waits for an answer"}`: the question was answered
  or is over, or it is about another step or another transition.
- WebSocket and MQTT: the `activity_step_answer` action (10.6f, 8.1). Open to the `user` role.

### 4.3b Restart the Running Activity
#### `POST /api/activity-restart`
Runs the running activity's start sequence again, as a start from Power Off builds it (its
devices' discrete power ons, the warm-up, the inputs, its start steps and their tail after its
`Switched` step), without its stop sequence and without turning anything off first (#534).
Capability `activity_restart` (1.2). Open to the `user` role, as a start (11.5).
- **Request Body** (optional):
  ```json
  {"activity": "123456", "dry_run": false}
  ```
  `activity` (a string, or a whole number) names the activity; without it, the one that runs. It
  must be the running activity.
- **Response `200 OK`**:
  ```json
  {"ok": true, "success": true, "activity": "123456", "state": "starting"}
  ```
  `"state": "starting"` means the restart was accepted. The `Switched` marker always stays in the
  plan, so the state goes `starting`, then `running` at the marker, also when every power toggle
  was left out or only steps after `Switched` remain. Follow the real state with the
  `activity_state` event (10.8) or 4.2.
- **Not a switch**: the activity stays the current one, the switch count of 7.6 does not change
  (a remote's key layer stays on, as for Help, 4.11), no `/tmp/activity_target` is written and the
  remotes show no switch screen. The state goes `starting` with the steps and back to `running`
  at the `Switched` step, as Help's re-send does; `activity_progress` frames (10.9) report the
  steps, the first one with `"Restart: re-running the activity's start sequence"`, and end with
  `Transition completed`.
- **Power toggles**: a device whose power on is a toggle (`PowerToggle`, `Power`, a command both
  power sequences name (4.11), a Home Assistant `power_toggle`) gets no power step, since it would switch
  a device that is on off; only when its state (13.5) says `off` is the toggle sent. A discrete
  power on (`PowerOn`, `power_on`) is always sent, whatever the state. The steps' Home Assistant
  commands go out with origin `activity` (12.4).
- An `If` step (4.6c) takes the branch it took when the activity started, as in Help (4.11). After a Hub restart, or
  when its condition was edited, it is decided again, with every `"at": "start"` part unknown.
- The tail of the last transition still waiting goes out first, as for a switch.
- **With `"dry_run": true`** nothing is sent: the answer is the plan, in the form of 4.3 (the
  activity need not run).
- **Error `409`**: `"Interlock busy"` while a transition, Help, another restart or a device-power
  job (4.4b) runs; `"Activity is not running"` when the activity is not the running one (also
  while the Hub is off). Nothing is queued.
- **Error `500`**: `"Could not build the activity's commands"`.
- WebSocket and MQTT: the `restart_activity` action (10.4a, 8.1), with the same fields and codes.
- A touchscreen remote restarts the running activity with a long press on its tile, then a tap (docs/REMOTE.md,
  docs/HARMONY_RF_PROTOCOL.md `RF_MSG_ACTIVITY_REQUEST`); the app's Remote tab has a Restart
  button with a confirmation.

### 4.4 Stop Activity / Power Off
#### `POST /api/poweroff` or `POST /api/activity-stop`
Executes exit sequences for running devices and transitions to idle (`-1`).
- **Request Body**:
  ```json
  {
    "dry_run": false,
    "resendOff": false
  }
  ```
  `resendOff` (optional, default `false`): see "While the Hub is already off" below.
- **Response `200 OK`**:
  ```json
  {
    "ok": true,
    "success": true,
    "state": "stopping"
  }
  ```
- While a transition runs, the power off takes over from it like a start (4.3): no further step of
  the start is sent, and every device that is on is powered off, those the start had already powered
  on included. When a command is just going out the answer is
  `{"ok": true, "success": true, "state": "queued"}`, and the power off starts when it is out.
- **While the Hub is already off** (no activity runs and nothing is being sent) a power off
  does nothing: the events of an empty transition (`stopping`, then `idle`), no switch. Only with
  `"resendOff": true` (#534; a touchscreen remote sends it after a second press of Off) does it
  send the power offs again, so a missed infrared power off can be retried: for
  each device an activity uses (once, in the order the activities list them), the power-off steps
  4.4b builds for it, but only when they are made of discrete power-off commands and waits
  (`PowerOff`, a Home Assistant `power_off`). Left out: a device with `isPowerAlwaysOn`, a
  Bluetooth device (no link is closed or opened either), and a device whose power off is a toggle
  (it would switch an off device on) or holds any other command. The device state leaves nothing
  out. It is no switch: the activity stays `-1`, the switch count (7.6) and `/tmp/activity_target`
  do not change, and the remotes show no switch screen. The state goes `stopping` with the steps
  and back to `idle` after the last one; the first `activity_progress` frame says
  `"Power off again: re-sending the discrete power offs"`, the last `Transition completed`. The
  answer is the usual `{"ok": true, "success": true, "state": "stopping"}`. With no such device,
  nothing is sent and the events are those of an empty transition. Without `resendOff` (Home
  Assistant, the Logitech shim, MQTT `activity/set`, a plain request, older remotes, a Companion's
  Off key) nothing changes from before. Not while a device-power job runs (4.4b): then nothing is
  sent. `resendOff` is ignored while an activity runs (the usual power off) and with `dry_run`.
- With `"dry_run": true` the answer is the plan, as in 4.3 (`"target": "-1"`, and its `500`); while
  a transition runs a dry run answers `409` (`"busy"`).
- **Error `500`**: `{"ok": false, "error": "Could not build the transition"}`.

### 4.4a Sleep Timer
#### `GET`, `POST` or `DELETE /api/sleep-timer`
The Hub powers off the running activity when the timer runs out, as the stock firmware's Sleep
did: at the end it runs the same power off as 4.4. One timer per Hub, in RAM only (a reboot or a
daemon restart clears it). It belongs to the activity that runs when it is set (during a switch,
the activity being started), and is cancelled when that activity is stopped or another one is
started, by anyone, as soon as that switch begins. A timer that runs out while the Hub is leaving
its activity, or with another activity queued, powers nothing off.
- `POST {"minutes": 30}`: 1 to 240 starts it, or replaces the deadline of the one that runs;
  `{"minutes": 0}` cancels it. `DELETE` cancels it too. `POST` and `DELETE` are open to the user
  role (11), as 4.4. An optional `"activity": "1"`, a string (the activity id as 4.1 gives it),
  names the activity the caller showed (a remote's Sleep Timer screen sends it): the start is
  refused with `409` unless the Hub is in, or going to, that activity, so a screen opened before
  someone switched activities never times another one. An `activity` of any other type (a number,
  `null`) is refused with `400`, also with `minutes` 0.
- **Response `200 OK`** (also the answer of `GET`), the state after the change:
  ```json
  {"active": true, "activity": "1", "minutes": 30, "endsAt": 1796031000, "remainingS": 1800}
  ```
  While no timer runs: `{"active": false, "activity": null, "minutes": null, "endsAt": null,
  "remainingS": null}`. `endsAt` is a Unix time in seconds.
- **Error `400`**: `minutes` missing, not a whole number, or outside 0..240 (`"minutes must be 1 to
  240, or 0 to cancel"`, or `"minutes must be 1 to 240"` for a whole number above 240); or
  `activity` present but not a string (`"activity must be a string"`).
- **Error `409`**: no activity runs, or the running one is being stopped; or, with `activity`, the
  Hub is no longer in that activity (`"that activity is no longer running"`).
- On a remote (7.6), a key or an activity's screen button or favourite bound to `{"action": "sleep_timer"}`
  opens the remote's Sleep Timer screen (durations, Cancel, the time left; see
  docs/HARMONY_RF_PROTOCOL.md, `RF_MSG_SLEEP_REQUEST`). With `"minutes": N` it starts the timer
  directly (`0` cancels it), also on remotes without that screen. `minutes` is a whole number
  0..240 or a string holding one; any other value (`null`, `"abc"`, `500`) counts as no
  `minutes`, so a binding never cancels the timer by mistake. The legacy web UI offers it as
  "Sleep Timer" in the key editor and as the "Sleep Timer" target of a screen button, and next
  to Power Off in its activity bar: a list of durations while an activity runs, the time left
  while a timer runs.
- Every change is a `sleep_timer` event (10.13e) and the retained MQTT `<base>/sleep_timer`;
  `<base>/sleep_timer/set` (8.1) starts or cancels it.
- WebSocket and MQTT command channel: `get_sleep_timer` is `GET`, `sleep_timer` is `POST` with the
  same fields, codes and roles (10.6e, 8.1).

### 4.4b Power One Device
#### `POST /api/device-power`
Powers one device on or off with the Hub's own steps (roadmap 3.13), as an activity switch would
for that device, so a client (the Home Assistant power switch, roadmap 4.7) does not need to
replay them. Capability `device_power` (1.2). Open to the `user` role (11.5).

Not to be confused with `POST /ir/device-power`: that older name is an alias of
`POST /api/device-save` (3.2), which stores a device's power settings and sends nothing. Here the
`/ir/` name does not belong to the `/api/` route of the same name.
- **Request Body**:
  ```json
  {"device": "1", "power": "on", "dry_run": false}
  ```
  `device` is the device id (a string, or a whole number), never its name. `power` is `"on"` or
  `"off"`. `dry_run` (optional, as in 4.3) lists the steps and sends nothing.
- **The steps** are built by the code that builds an activity's power steps (4.3), for this one
  device:
  - its `powerOnSequence` or `powerOffSequence` (3.2), each step with its own transport, plugin
    and hold; without one, its `PowerOn` or `PowerOff` command; without that, its `PowerToggle` or
    `Power` command, followed by the device's `interDeviceDelay`. For a `HomeAssistant` device
    the command is chosen by its class, as an activity chooses it (12.2): `power_on` or
    `power_off`, else `power_toggle` (a scene named `Power` is never a power command);
  - on: the device's warm-up (`powerOnDelay`, 1500 ms when not set) as a last delay, as an
    activity waits for it before its own steps; only when a command goes out and the device
    state does not show the device on already (below);
  - off: the close of the device's Bluetooth link (`disconnect_host`, 6.4) when it has a
    Bluetooth host, as an activity's power off closes it. It goes out also for a device without
    power commands, with `isPowerAlwaysOn`, or whose power toggle was left out as
    `already_off`: such a power off can have that one step, and then answers `started`.
  The activity rules that only make sense between two activities (devices both use, power steps
  in the activity's own sequences) do not apply.
- **Response `200 OK`**:
  ```json
  {"ok": true, "device": "1", "name": "TV", "power": "on", "state": "started", "jobId": 7,
   "reason": null, "powerState": null, "durationMs": 1500,
   "steps": [
     {"description": "Power on TV", "type": 2, "deviceId": "1", "command": "PowerOn", "delayMs": 300},
     {"description": "Warmup delay 1200ms", "type": 0, "delayMs": 1200}
   ]}
  ```
  - `state`: `started` (the steps run now), `running` (the device already goes that way in the
    job that runs, or in a job it took over: nothing is sent again, below), `nothing_to_send` (no
    step: `reason` says why)
    or `dry_run`. `steps` has the fields of a dry-run step (4.3), and is empty for `running`.
    `durationMs` is the time the steps take together (their delays and holds); for `running`,
    the time the running job still takes.
  - `jobId`: the job that runs the request, a number the Hub counts up from 1 at its start: the
    new job for `started`, the running one for `running`; `null` for `nothing_to_send` and
    `dry_run`.
  - `reason`: `null`, or why steps are left out: `power_always_on` (the device has
    `isPowerAlwaysOn`: no power command is sent; a power off still closes its Bluetooth link, so
    `state` can be `started` with that step only), `no_power_commands` (no power sequence and no
    power command: no power step and no warm-up; a power off still closes a Bluetooth link),
    `already_on` or `already_off` (the device state already shows the result: its power
    toggle, or on a power on only the warm-up, is left out, below, so `state` can be `started`; a
    power off still closes a Bluetooth link).
  - `powerState`: the device state (13.5) when the request came: `on` or `off` when its source
    gives a value and can see the device, `unknown` otherwise; `null` for a device without a state
    source.
- **What the device state leaves out** (the skip table of `docs/ACTIVITY_FSM_DESIGN.md` 5.3).
  When the device state already shows the result, `on` and asked on or `off` and asked off, the
  device's own toggle (`PowerToggle`, `Power`, or a command both its power sequences name (4.11); for a
  `HomeAssistant` device its command of class `power_toggle`), which would turn the device the other way, is left out, and on a power
  on the warm-up (`reason` `already_on` or `already_off`). A discrete `PowerOn` (class `power_on`) or
  `PowerOff` is always sent, whatever the state says: it does no harm, and the state can lag the
  device (a TV switched on with its own remote while the probe still says `off`). The `Delay` steps right after a left-out command
  in the power sequence go with it (the wait for the device to come up or go down); the next
  command keeps its place, and a power on that keeps other steps (an input) has no warm-up. Only
  a measured state counts: a `bt_link`, `probe`, `ha` or `plugin` source that gives `on` or `off`
  (13). With `unknown`, or a device without a state source (`assumed`), every power command is
  sent, as an activity sends it. A state that can still show what was before the Hub's last command
  does not count (4.6b): a second request right after a job sends its commands. The state also
  leaves nothing out for the device of the running job, or a device that job (or a job it took
  over) powered: there the rules of a running job decide (below; asked off during its warm-up, a TV
  whose probe still says `off` is taken over and its toggle sent). `powerState` is the state as 13.5
  shows it, also when it does not count.
- **The device state is read, never set.** The state is read when the request comes; the Hub does
  not set it (only its sources do, 13).
- **The next activity switch knows what the request did**, also hours later: until that switch, or a
  restart of the Hub, the device counts as on or off, as after a cancelled one (4.5). A device state
  that says otherwise decides (13). So a power toggle is not sent twice (that would switch the device
  back), and an activity that uses a device which this request switched off powers it on, also when the
  activity being left used it too. A command that is not a toggle (`PowerOn`, `PowerOff`, a key that
  wakes the device) is sent again after a request that ended by itself, with the device's warm-up: it
  does no harm, and the device may have been switched by hand since. After a cancelled request it is not
  sent again. A macro with a toggle in it counts as a toggle. A device that the next activity does not
  use is left as it is, and from that switch on the Hub no longer counts it as switched. For the switch
  that takes a running job over, see below.
- **A second request the same way sends its commands again**, once the first one has ended or was
  cancelled (while it runs: `running`, below). A toggle that goes to a device which already counts, from an
  earlier request, as this one asks turns it the other way, and the Hub counts it so: after `on` twice it
  counts as off, and the next activity that uses it sends the toggle and waits its warm-up; after `off` twice
  it counts as on. So does an `off` after `on` twice: it is the third toggle, and the device is on. Not when
  a device state that counts, or the user in Help (`POST /api/activity/help/fix`, 4.11), says that the
  device is not that way: it then counts as asked, as after a first request, also one in an activity that
  uses the device. A sequence with a discrete `PowerOn` (or `PowerOff`) beside the toggle leaves the device
  as asked.
- **The activity does not change.** The steps run in the activity the Hub is in (or in
  PowerOff): `activity` and `state` (4.2) stay as they are, `busy` stays `false`, `sending` is
  `true` while the steps run, and the `activity_state` event (10.8) says so. No
  `activity_progress` frame (10.9) is sent for them (they would name an activity that is not
  switching); the Hub's log has them. One exception: asking for the activity the Hub is already
  in, during a job, runs the empty transition of 4.3 (`starting` or `stopping` with `busy` true,
  then `running` or `idle`, and a `Transition completed` frame) while `sending` stays `true` for
  the job.
- **One at a time.** The steps go through the queue of the activity steps, so they never mix
  with an activity's. A job sends its commands, then waits the warm-up of the device it powered
  on, if any (only a `Warmup delay` after a power on, or the wait for the warm-up of a job it took
  over, is a warm-up; a power off whose sequence ends with a `Delay` is still sending until that
  delay is over, also while a device powered on before it still warms up):
  - while an activity switch or Help runs, or the commands of one are still being sent
    (`busy` or `sending` in 4.2), the request is refused with `409`;
  - the job's own device asked the same way again (on during its power on, off during its power
    off), at any time of the job: `200` with `state` `running` and the running job's `jobId`;
    nothing is sent again, so a repeated request (an automation that asks twice, a retry) does
    not send a second toggle. A device a job the running job took over (below) powered on or off,
    asked the same way again, gets the same answer. A job counts its device as powered when it
    sends some of the device's power steps; one that sends none (an `isPowerAlwaysOn` device, whose
    power off only closes the Bluetooth link) does not count it either way, so an activity
    switch that takes the job over still sends the device's power commands. When a power command
    of the job could not be sent (its log line counts the steps not sent), the job does not count
    its device as powered: the device keeps what the chain counted it as before this job (a
    power off that failed during the warm-up of its power on leaves it counted as on), or leaves
    the list. Asked the same way again, the request is then handled as one asked the other way
    (below), and an activity switch that takes the job over sends the device's power on (or
    off). Only a power command counts here: `PowerToggle` or `Power`, and `PowerOn` on a power on
    or `PowerOff` on a power off; for a `HomeAssistant` device a command of class `power_toggle`,
    and `power_on` or `power_off` (by class, never by name). Another step that could not be sent (an
    input after the toggle) leaves the device counted: the toggle went out, and sending it again
    would switch the device back. In a power sequence without such a step (a Bluetooth `Home` key)
    the first command of a power on, or the last one of a power off, takes its place;
  - while the job's commands go out (the commands and their gaps), any other request for a
    device, the job's own device asked the other way included, is refused with `409` (the
    latest request does not replace the job, as it does for activities: a power off left half
    done would leave a device in no known state);
  - during the job's warm-up a request for a device is taken over: its commands go out at once
    and the new job lasts at least as long as the warm-up still has to run. A device with a
    warm-up of its own gets that warm-up lengthened to it (the response's last `Warmup delay`
    step and `durationMs` include it); a device without one gets a last step `Wait for the
    warm-up of the devices powered on before: <n>ms`. The job's own device asked off during its
    warm-up takes over too, and its power off waits for no warm-up (and is not sent again after
    it, as an activity switch does, 4.3). This is what an activity
    does: it sends every device's power commands and then waits for the longest warm-up. The
    Hub's log ends the first job there (`... takes over its warm-up`);
  - an activity start or power off (4.3, 4.4) asked while the job's commands go out waits
    behind them (`queued` in 4.2, in the reply and in the `activity_state` event) and starts as
    soon as the job's warm-up begins, or when the job ends if it has none (or its power command
    could not be sent); it waits for the commands and their gaps, not for their acknowledgements
    (`"complete": "acked"`, 4.6). One asked during the
    warm-up starts at once. Either way the switch takes the job over (4.3: a new
    transition takes over at the next step boundary): the devices the job (and the jobs it took
    over) powered count as on or off, so their power commands are not sent again (a second
    toggle would switch a device back; a power command that could not be sent does not count):
    - a device powered on: its power on is not sent again (neither the switch's own power steps
      for it nor the power steps of the activity's start sequence, a `HomeAssistant` device's by
      class as above, unless the switch powers the device off first; the start sequence of a
      configured PowerOff activity, where a toggle switches a device off, is sent as it is), and
      when the activity uses it the switch waits the rest of its warm-up (a `Warmup delay` step)
      before the start sequence. Not so a device whose warm-up the job left out (`already_on`): its
      state can be late, so the switch handles it as if there had been no job (4.6b);
    - a device powered off: its power off is not sent again (neither the switch's own power steps
      for it, nor the power steps of the stop sequence or of a configured PowerOff activity's
      start sequence); its Bluetooth link is still closed. An activity that uses it powers it on,
      also when the activity left used it too;
    - a device the activity does not use is left as it is. A dry run of the switch during the
      warm-up lists these steps. While a switch waits behind a job, no other
    device's request is taken over: it gets `409`. Asking for the activity the Hub is already in
    drops a waiting request (the latest request wins, 4.3);
  - Help (4.11) and an update (`/api/update-apply`) are refused (`409`) for the whole job, its
    warm-up included. The update's answer says `"status": "activity_switch"` and "An activity
    switch is running": during a device-power job that means the job's commands or warm-up;
  - a cancel (4.5) drops the steps not sent yet and sends its `Sequence cancelled` frame (10.9) as
    for an activity; the job has ended then. The Hub remembers the devices the job (and the jobs it
    took over) had switched, as it does for a cancelled transition (4.5): the next activity start or
    power off sends no toggle twice. A device whose power command had not gone out does not count, one
    the next activity does not use is left as it is, and a new device-power request sends its steps
    again;
  - a remote key or another command (5.1) is not part of the queue: it can go out between two
    steps of the job, as it can between two steps of an activity switch;
  - a dry run, and a request that sends nothing (`nothing_to_send`), answer at any time.
- **Home Assistant commands** (12.4): a job is a person's request, not an activity, so the
  commands of a `HomeAssistant` device, and a Combined device's `ha` commands, go out with the
  `origin` of the request: `api` for REST and the WebSocket, `mqtt` for MQTT (10.6d, 8.1), never
  `activity`. The checks of 12.1 are those of a direct command from there: with authentication off
  (11.1), and over MQTT without a broker login, a request whose steps have such a command is
  refused with `403` and the error a direct command gets (`"Home Assistant devices need
  authentication"`, or the broker login text), and nothing is sent. Over MQTT the broker login is
  checked again when each step goes out, as for a queued `send_command` job. The other refusals
  of 12.4 (no bridge `503`, `exported: false` `409`, a value `400`) are those of an activity's
  step: the job runs, that step is not sent and counts as not sent (a power command not sent
  leaves the device uncounted, above), and a dry run without a bridge marks the step
  `"notSent": "Home Assistant not connected"` as 4.3 does. A dry run is never refused.
- **Error `400`**: the body is not a JSON object, `device` is missing or not an id, or `power` is
  not `"on"` or `"off"` (`{"ok": false, "error": "..."}`).
- **Error `403`**: a Home Assistant command the request's route may not send (above), with the
  error of a direct command:
  ```json
  {"ok": false, "error": "Home Assistant devices need authentication"}
  ```
- **Error `404`**: `{"ok": false, "error": "Device not found"}`.
- **Error `409`**: `busy` says what runs (`activity_switch` or `device_power`), `busyId` names that
  activity or device:
  ```json
  {"ok": false, "error": "Busy: device 3 is being powered", "busy": "device_power", "busyId": "3"}
  ```
- **Error `500`**: `{"ok": false, "error": "Could not build the device's power steps"}`.
- **Limit: a Bluetooth device while no activity runs.** A device whose power commands are
  Bluetooth keys (a streamer paired as a Bluetooth host) cannot be powered on or off from
  PowerOff: `hub_btstack` does not connect to hosts while no activity runs (13.2), and a key for
  a host that is not connected is dropped. The answer is still `200` with `state` `started`: it
  comes before the key goes out, and the job's steps do not wait for `hub_btstack`'s reply (6.9)
  unless they are `"complete": "acked"` (4.6), so the dropped key shows only in the log and in its
  `device_command` event (14). In an activity it works as the activity's keys do.
- **A power command that is a macro** (a command with `"transport": "macro"`, 3.2) goes out as
  the macro's steps, as in an activity (4.3): they are the job's steps (named
  `"Power on <device>: <command>"`), `durationMs`, `sending` and the `409` rules cover them, and
  the warm-up comes after the last one. The rule above looks at the macro's own name, not at the
  commands inside it: a macro named `PowerToggle` is left out when the state shows the result, but
  a macro under another name in a power sequence is sent whatever the state says, a toggle inside
  it included. One exception: on a power on, a macro named `PowerOn` with a power toggle in it is left
  out as a toggle is, since it would switch a device that is on off. When a command of a power macro
  cannot be sent, the job does not count its device as powered.
- WebSocket and MQTT: the `device_power` action (10.6d, 8.1).

### 4.5 Reset Interlock / Cancel Activity
#### `POST /api/activity-cancel` or `POST /api/interlock-reset` or `POST /api/activity-reset`
Forcibly clears stuck orchestrator step queues: the steps not sent yet and the queued request (4.3)
are dropped, and an infrared send in progress is stopped. An input menu walk (3.2 `inputSwitching`)
is cut too: the input of its device is then unknown, as after a Hub restart (4.6a). The Hub stays in
the activity it was in: a cancelled start goes back to the activity before it (running, or idle when
there was none); only a cancelled power off ends as PowerOff (`-1`, idle).

The Hub remembers which devices the cancelled transition had switched, until the next one or a
restart: the next start or power off is built from the devices that are on, as when it takes over from
a running transition (4.3). So starting the same activity again sends no power toggle a second time,
and a power off switches off what is on, also when the Hub counts as off. A cancelled device power
request (4.4b) is remembered the same way, but the activity did not change: asking for the one the Hub
is in (or for a power off in PowerOff) does nothing. When only the steps after a
`Switched` marker were cancelled, the activity runs, and asking for it again does nothing.
- **Response `200 OK`**: `{"ok": true, "success": true, "message": "Activity cancelled / interlock reset"}`

### 4.6 Save Activity
#### `POST /api/activity-save`
Saves activity configuration with start and stop sequence steps.
- **Request Body**:
  ```json
  {
    "id": "123456",
    "name": "Watch TV",
    "type": "Custom",
    "icon": "tv.png",
    "order": 1,
    "startSequence": [
      {"type": "Command", "deviceId": "70321456", "command": "PowerOn"},
      {"type": "Delay", "delay": 1500}
    ],
    "stopSequence": [
      {"type": "Command", "deviceId": "70321456", "command": "PowerOff"}
    ]
  }
  ```
  - `id` (also `activityId`): the activity to change. Without it a new activity is created with
    the lowest free number from 1 to 99 as id. The answer does not carry the new id: read
    `GET /api/activities` again.
  - Defaults of a new activity: `name` `"Custom Activity"`, `type` `"Custom"`, `icon` `"Default"`,
    `order` after the highest one (99 at most), so it is listed last.
  - A field left out keeps the stored value of an existing activity, and so does an empty `name`,
    `type`, `icon` or `order`: `{"id": "123456", "name": "Films"}` only renames it. An empty list
    clears a sequence. A Hub up to 4.1.0 clears a sequence and the `deviceIds` left out, and sets a
    `type` left out to `"Custom"`.
  - `deviceIds` (also `devices`): the devices of the activity, as a list or as text separated by
    commas. When left out, the list is built from the devices the steps of the two sequences send
    commands to, those in a branch of an `If` step included (4.6c); it stays as stored when the
    request has no sequence either.
  - Steps are stored in one form, each with `type`, `command` and `deviceId`. Types: `Command` (a
    device command, with an optional `delay` after it, and an optional `hold`: how long the key is
    held, in ms, 0 to 10000; without it the key is tapped), `BTCommand` (a Bluetooth command: also any
    command that starts with `HID:` or `BT:`), `Delay` (`delay` in ms; 1000 when left out) and
    `Switched` (the point from which the activity counts as switched, see 4.2 `busy`; the steps
    after it are sent in the background) and `If` (a condition with two branches of steps, 4.6c). `delay` is 0 to 120000 ms (a larger value is lowered to
    120000). A step without a command and without a delay is dropped. A step of any other type is refused
    (`400` `"startSequence[3]: unknown step type \"Loop\""`; `IRCommand` is an older name of `Command`; an
    `ActivitySwitched` step, an older name of `Switched` that only stored files have, is dropped). A `Command` step that names a
    Home Assistant `slider` or `select` command carries its fixed `value` (12.4 "Fixed values in
    bindings"): a step that gives a value the command does not take is refused (`400` "value out
    of range: startSequence[2] (device 23, command Input)", naming the step), as by a device's
    power sequences (3.2). A `select` option the current catalog does not offer is saved when a
    catalog could offer it (1 to 31 bytes without `<`, `>` or control characters): at its turn
    it is checked against the catalog of that moment, as `POST /api/activity-test-sequence` (4.8)
    checks it at once. A step without a value is saved and sends nothing at its turn. A value is stored only on a step whose command is
    a Home Assistant slider or select, and only a number or a text of 1 to 31 bytes (anything else
    is refused as out of range).
  - A sequence may also be given as text, one step per line: `Type|deviceId|command|delay|hold`
    (`hold` optional). This form has no `If` step.
  - A `Command` step with a `hold` presses its key, keeps it down (a hold every 300 ms, so a held
    infrared key keeps repeating) and releases it when the hold is up: the key is down at least
    for the hold, and a little longer when another send waits its device gap at that moment (an
    infrared key ends at the latest 600 ms after the hold). It does so whatever the command's
    `commandClass` (3.5), so a `PowerToggle` can be held too; a command that cannot be held (HTTP,
    TCP, MQTT, a Bluetooth broadcast, a macro) is sent once (docs/INPUT_MODEL.md section 4). Its
    `delay` runs from the release, and the next step comes after it. Each device holds one key at
    a time: a step that holds a key of a device releases the key that device still holds, while
    a step after `Switched` (sent in the background) can hold a key of another device at the same time. A
    cancel, or a new transition, releases every key that is still held. Infrared has one
    transmitter: a held infrared key ends when another infrared command goes out (a background
    step to another infrared device, for example), and it is not started again for the rest of its
    hold. Bluetooth also holds one key for all its hosts: any other Bluetooth key ends a held
    Bluetooth key (another Bluetooth step, or a key pressed on the remote after `Switched`), and a
    Bluetooth step that holds a key first releases the key another Bluetooth device holds. What
    counts as Bluetooth is the command, as it is sent: a command of a Bluetooth device, or of a
    combined device whose command has transport `bt`. An infrared command stays infrared, also on
    a device that names a Bluetooth host (`bdaddr`) or on a combined device. The hold counts from
    the moment the key goes down: when the step waits the device's `interDeviceDelay` or
    `interKeyDelay` before its press (a command to another device just before), the key is still
    down for the whole hold. After `Switched` the same holds when the step goes out late (another
    send waited its gap just before): the steps after it move by that time too. A Bluetooth hold while the host's link is down (an activity start
    that wakes the device) is sent as the wake key, a short tap once the link is up, not as a
    hold: put a `Delay` step before the held step. A hold
    on a Bluetooth device that a stop sequence switches off belongs before `Switched` or in the
    device's `powerOffSequence`: after `Switched` its link may close under the held key. The
    timing is the one of MQTT `send_command` with `hold_secs`. A `BTCommand` step (a raw `HID:` or `BT:` code) keeps no `hold`: hold the
    device's command instead (a `Command` step of a Bluetooth device). The steps of a device's
    `powerOnSequence` and `powerOffSequence` (3.2) take `hold` the same way.
  - A command step may say when it is complete and what its failure does (capability `fsm`), here and
    in a device's `powerOnSequence` and `powerOffSequence` (3.2). A step without these two fields runs
    as it always did: sent, then its `delay`; a failure is reported and the sequence goes on.
    ```json
    {"type": "Command", "deviceId": "5", "command": "Home", "complete": "acked", "on_fail": "retry"}
    {"type": "Command", "deviceId": "3", "command": "PowerOn", "complete": "verified",
     "verify": {"condition": "on", "timeout_ms": 20000}, "on_fail": "retry"}
    ```
    - `complete`: `sent` (the command left the Hub), `timed` (the same; it marks the `delay` as a wait
      the user chose, and is the only value a `Delay` step takes), `verified` (the device state shows the
      result, below) or `acked`: the step is over when the
      device or the integration confirmed the command and its `delay` has passed, whichever comes last.
      A Bluetooth command is confirmed when its key went out on the host's link (6.9), an HTTP one by an
      answer from 200 to 299, a Home Assistant one by the integration (12.4), a plugin's by its reply
      datagram (`docs/PLUGINS.md`; waited for up to 5 s). No answer is not a failure: the
      result is then `sent`, and the sequence goes on, after 20 s at the latest. A command that was `skipped`
      (a Bluetooth host that is not connected) has failed for an `acked` step.
    - `verified` needs `verify`, an object with what the state (13) of the step's device has to show:
      `condition` is `on`, `off`, `input=<name>` (the name of an entry of the device's `inputs`, 3.2,
      spelled as there) or `link_up` (the Bluetooth link is open; only a `bt_link` device);
      `timeout_ms`, 1000 to 120000, 15000 when not set, is how long the step waits for it. The step is over as soon
      as the state shows the condition and its `delay` has passed. The state must count (4.6b): the value a
      device had before the command proves nothing, unless it counts and shows the condition already when
      the command goes out (`PowerOn` to a device that is on): then the step is verified at once, and
      a state that was late is not noticed. When the time is over:
      - the state shows another value, received or measured after the command: the step has `failed` ("the
        device state says off", "no Bluetooth link"), and `on_fail` decides. This is on purpose also when
        the source may be late, so take a `timeout_ms` longer than the source needs to notice: more than
        its poll (often 10 to 30 s), and more than 20 s for `off` on a `bt_link` device, whose link stays
        open that long;
      - the source gives no value, cannot see the device, or its value is from before the command or can
        be: nobody knows, so nothing is made up: the result is the transport's (`sent`
        or `acked`) with the reason "device state unknown", and the sequence goes on. The same at once,
        "no state source", for a device that has lost its state source since the step was saved.

      A command that fails or is `skipped` (a Bluetooth host that is not connected) has failed as for an
      `acked` step, without a wait. A start, a power off or a cancel ends the wait (4.3).
    - `on_fail`: `retry`, `ask` or `abort` (4.3a). `retry` sends the command once more, a second after
      it failed, and only when a second send does no harm: a command of class `power_on`,
      `power_off`, `input` or `wake`
      (3.5), or a key such as `Home` that is the only thing a `powerOnSequence` powers its device on
      with. A `power_toggle` is sent again only when a device state that counts (4.6b), read after the command,
      says that the device did not switch: the old value counts 45 s after the toggle, so a `verified`
      toggle needs a `timeout_ms` of more than 45000 for its `retry`. After a toggle that surely never left
      the Hub the state counts at once. A toggle of a device without a state source is never sent again.
      Any other failure is reported, as without the field.
    - A failure is acted on when it is known at the end of the step. A Bluetooth, HTTP or plugin
      command that is refused later than that needs `acked`; without it nothing waits, and the refusal
      still counts in `failedSteps` when it comes before the transition ends. A power command that
      was refused does not count its device as switched.
    - Every step sent to a plugin listens for its reply: a plugin that answers `"ok": false` within
      5 s is heard, one that never answers changes nothing. The Hub listens for up to 64 replies at a
      time; when all places are taken, a step that does not wait goes without.
    - Of a device macro (4.3), every command has the fields of the step, except that only the last one is
      `verified`: the state shows the result of the whole macro. When it fails, the whole macro is sent
      again (`retry`, or the answer to `ask`).
    - Refused with `400`, naming the step (`"startSequence[1]: complete must be sent, acked, timed or
      verified"`): an unknown value; `acked` for a command whose transport confirms nothing (infrared, TCP,
      MQTT, a Bluetooth broadcast, a `BTCommand`); either field on a `Switched` step; `on_fail` on a
      `Delay`; `verify` without `verified`; `verified` on a `Delay`, a `Switched` or a `BTCommand` step,
      without a `verify` that says what to wait for, or with a condition the state can never show: a device
      without a state source, an input when the source is not `plugin` or `ha`, an input the device does not
      have or that is not the one the step's command selects. A step whose device is not in the
      configuration is accepted.
      A configuration that has a condition the Hub does not know (restored from a later version) loads: the
      step runs as `sent` with its `delay`, and the file keeps the fields.
- **Response `200 OK`**: `{"ok": true, "message": "Activity saved successfully"}`
- **Response `400`**: `{"ok": false, "message": "Failed to save activity"}` when the body is empty.
- **Response `400`**: `{"ok": false, "error": "name must have a character other than <, > and
  control characters"}` when `name` has only those characters: names are stored without them (the
  activity was stored as "Activity"). Nothing is changed.
- **Response `500`**: `{"ok": false, "error": "..."}` when `activities.json` could not be written
  (flash full); the stored activities are kept.
- **Response `413`**: `{"ok": false, "error": "..."}` when `activities.json` would grow to
  1,000,000 bytes or more (3.6); the stored activities are kept.

### 4.6a Activity inputs

For a device whose input is picked from its `inputs` list (3.2), either by an entry's own
`command` or by walking an on-screen menu / cycling with `inputSwitching`. Check for
`input_switching` in the Hub capabilities.
`POST /api/device-save` stores the device's `inputs` (3.2) and optional `inputSwitching` menu
profile, and `POST /api/activity-save` stores `inputTargets`, mapping participating device IDs to
entry names in `inputs`. No web UI edits them yet.
Remove any start steps that also switch that input. The Hub runs the selection after the
foreground start steps and before the Switched marker. Allow time for the TV
to wake in the power settings or, for an explicit PowerOn step, in the start sequence.

The order of `inputs` (3.2) is the menu order. Include every selectable entry, even sources no
activity uses, and skip hidden entries. An entry with a `command` is selected by sending that
command once (and keeps its place in the menu order). An entry without a `command` is reached
through `inputSwitching`:

```json
{
  "id": "tv",
  "inputs": [{"name": "TV"}, {"name": "HDMI 1", "command": "InputHdmi1"}, {"name": "HDMI 2"}, {"name": "HDMI 3"}],
  "inputSwitching": {
    "mode": "current",
    "open": "Source", "next": "DirectionDown", "previous": "DirectionUp",
    "confirm": "Select", "menuDelayMs": 600, "stepDelayMs": 250
  }
}
```

| Mode | Selection |
| --- | --- |
| `fixed` | Open the menu at the first item, press `next` as needed and optionally `confirm`. |
| `current` | Open on the current input. Wrap with `next`, or use the optional `previous` when shorter. Optionally `confirm`. |
| `cycle` | Each press of `next` advances one input, including the first press. No menu or confirmation command. |

The example shows the default delays. Each accepts 100 to 5000 ms. Omit `inputSwitching` on
other edits to preserve it. Send `null` to disable it (entries without a `command` must then be
removed or given a `command`). On a normal `POST /api/activity-save`, include e.g.
`"inputTargets": {"tv":"HDMI 2","receiver":"Game"}`. Up to eight targets are supported.
Omitting the map preserves targets for retained devices. An empty object clears them.

For `current` and `cycle`, if the device has a state source (section 13) that reports its current
`input`, the Hub starts the walk from that reported input, unless it can be from before the Hub's
last command to the device (4.6b) and there is an estimate. Otherwise it uses its RAM estimate,
so tell the Hub which input the TV shows before the first use when no state source reports it.
The admin call `POST /api/input-position` takes
`{"deviceId":"tv","input":"HDMI 1"}` and returns `{"ok":true,"input":"HDMI 1"}`.
Omit `input` to read the estimate or send an empty string to forget it. A correction
during a transition returns 409. Unknown devices or unlisted inputs return 400.

The estimate lives in RAM and assumes the TV retains its source through standby.
A menu walk moves it when its last command has gone out, a command that the device's `inputs` name for an
input when it has gone out. A preview or simulated send never does.
Use sync after a Hub restart, a change to the menu, a missed IR press, or a source
change outside this feature (including CEC). The Hub cannot see the actual IR result.
If the starting position is unknown, the Hub reports a failed step and continues the
activity without guessing. A dry run shows the reason in `notSent`. After syncing,
use activity Help to retry or switch activities. Check every pair of sources and a
cold start before relying on a profile.

### 4.6b What the device state leaves out
Before each step of an activity switch, the Hub looks at the state of the step's device (13). A toggle or
an input menu walk whose result the state shows already is not sent, and a device that is on needs no
warm-up. Discrete commands always go out: they do no harm, and the state can be late. It needs no field in
the configuration, and a device without a state source, or whose state is `unknown`, is handled as if
there were no states (its warm-up always runs).

| Step | State | Action |
|---|---|---|
| discrete power on (`PowerOn`, class `power_on`) | `on` | sent, without the device's warm-up |
| wake key (class `wake`, or a key such as `Home`) in the device's own `powerOnSequence` | `on` | sent, without the device's warm-up |
| discrete power off (`PowerOff`, class `power_off`) | any | sent: "everything off" must work also when the state lags the device |
| power toggle that is to switch on | `on` | left out |
| power toggle that is to switch off | `off` | left out |
| power toggle | `unknown` | as without a state: the Hub goes by what it sent |
| direct input command (one an entry of `inputs` names, an option of a Home Assistant input select) | any | sent |
| input menu walk (4.6a) | `on` and that input | left out |
| any other, also a wake key in the activity's own sequence | any | sent |

- A step left out counts as done. A macro or a menu walk goes as a whole. A `verified` step (4.6) is left
  out only when the state shows its condition too.
- Its own delay and the `Delay` steps after it go with it only while nothing of the sequence has gone out.
  After the first command that was sent every wait stays, also the delay of a step left out: a wait after
  "TV on, receiver on" is there for the TV when only the receiver was on. The stop sequence with the power
  offs is one sequence, the power ons with the start sequence the other, each with its background steps.
- A device that was on already needs no warm-up: the `Warmup delay` step is as long as the longest warm-up
  of the devices that were switched on.
- **When that state was late:** if the source says `off` after the power on and then `on` within the warm-up
  that was left out, the device was off and its input command was lost. The Hub waits the rest of the
  warm-up and sends the device's last input command again, once, when nothing else is being sent. The
  activity stays as it is; `sending` of the `activity_state` event (10.8) is true meanwhile, and the commands
  give their `device_command` events (14). Not when the device or its input was switched meanwhile, nor
  after a cancel or a power off. Other commands of the start are not sent again. A power off within the
  warm-up that was left out counts with it: a discrete one that nothing confirms is sent again at its
  end, and a toggle waits for it.
- When the Hub switched a device on a moment ago (a key of a remote, a request or the power request of
  one device (4.4b), also a cancelled one, then the start; or a switch that this one takes over), the rest
  of its warm-up and of all delays and `Delay` steps of the sequence is waited, counted from that command.
  That holds for any device, with a state source or without.
- It gives one `activity_progress` frame (10.9) and one `device_command` event (14), both with `result`
  `skipped` and a `reason`: `already on`, `already off` or `already on <input>`. The `Delay` steps that
  go with it give no frame, so step numbers can jump.
- Help (4.11) and the power request of one device (4.4b) have tables of their own, with the same rules for
  the state.
- The Hub knows no more than the source: a device with only a power toggle that was switched off with its own
  remote while its source still says `on` is not switched on by a start until the source has noticed. Start
  again then, or use Help.

**Which state counts.** A state can be older than the Hub's last command to the device, or still show
the old value after it (a player that Home Assistant polls every 30 s, a probe that needs two failures,
a Bluetooth link that stays open for 20 s after `Sleep`). Such a state is `unknown` for this table, for
`verified` steps and for everything else in this chapter that decides by the state:
- a state read before the Hub's last power command to the device, whoever asked for it (an activity, a
  remote key, a REST, WebSocket or MQTT client), says nothing about its power and its input; one read before
  the last input command nothing about its input. A command that leads where the state already is (a power on
  to a device that is on) does not make it old;
- a state read after the command counts at once when it agrees with the command. One that contradicts it
  counts 45 s after the command, or as soon as the state has once agreed (`off`, then `on`: somebody
  switched it on). Only a report of the state source agrees, never what the Hub itself thinks its command
  did: a device without a state source, for example one with only a power toggle, stays `unknown`. After
  a power on to a device whose state said `on` already, an `off` is set aside for the 45 s also when the
  source has said `on` once more before it: that can be the old value;
- a toggle leads where an activity sends it (on in a start, off in a stop); from a key or an API client,
  to the opposite of the state, or of the last power command while the state does not count;
- when the Hub cannot tell what a command leads to (a toggle while nothing says how the device was, an input
  command no entry of `inputs` names), a state counts after 45 s, or as soon as it changes;
- the commands of a macro that lead to the same place count as one, from the first of them;
- while the power does not count, the input does not either;
- the state of a Bluetooth link is live and never older than a command. The link going down agrees with a
  power off;
- a command that surely never left the Hub (no Bluetooth link, a refused connection, a plugin that does not
  run) changes nothing. One that failed on its way (no answer, `HTTP 500`, a plugin's `"ok": false`) can
  have reached the device, so it counts.

The times are kept in RAM: after a Hub restart every state counts. The `device_state` event and
`GET /api/device-state` (13.5) show every state as it comes.

### 4.6c Conditions and branches
An `If` step reads the state (13) of one or more devices when the switch reaches it, and runs one of two
lists of steps. Capability `step_conditions` (1.2). It is for what 4.6b does not do by itself: a choice of
the user, such as "leave the TV alone when it was on already before this activity started":
```json
{"type": "If",
 "when": {"deviceId": "1", "is": "on", "at": "start"},
 "on_unknown": "else",
 "then": [],
 "else": [{"type": "Command", "deviceId": "1", "command": "InputHdmi2"}]}
```
`when` and `on_unknown` are required, the step has no other fields than these four, and a branch that is
left out is stored as `[]`.

**`when`** is one condition, or one of `{"all": [...]}`, `{"any": [...]}` and `{"not": ...}` with conditions
in it. A condition:

| Field | Value |
|---|---|
| `deviceId` | a device of the Hub |
| `is` | `on`, `off`, `input` (on, and on the input `value`), `available` (its state source sees it) or `link_up` (its Bluetooth link is open: only a device with a Bluetooth host) |
| `value` | with `input` only: the name of an entry of the device's `inputs` (3.2) |
| `at` | `"start"`: the state when the switch began, before its first step. An activity turns its devices on before its own steps, so "was it on?" needs it. Left out: the state now |
| `wait_ms` | a whole number, 0 to 30000: how long the step waits for a state that is not known yet, such as the input of a TV that has just been switched. Not with `at` |
| `assumed` | `true`: when the state is not known, take what the Hub believes from the commands it sent. For `on`, `off` and `input` |

**`then` and `else`** are lists of steps like the sequence itself; one of them may be empty. They take no
`Switched` step and no power command (`PowerOn`, `PowerOff`, `PowerToggle` and `Power`, a command of a
power class (3.5), a wake key such as `Home` where its device's `powerOnSequence` uses it as such, or a device macro with
one of these, the wake classes and keys too): the Hub
powers the activity's devices itself, whichever branch runs, and "everything off" must not depend on a condition.

**Unknown.** A condition is true, false or unknown. A state is known only when it counts by the rules of 4.6b:
a device without a state source, one whose source is silent, and a state that can be older than the last
command are unknown. `not` of unknown is unknown; `all` is false when one part is false, `any` is true when
one part is true, whatever the others are. `available` is false, not unknown, when the source cannot see the
device or is silent, and so from a Hub restart until the first report of that source: `on_unknown` does not
apply then. **`on_unknown`** names the branch that runs then. It has no default, because only
the user knows which one does no harm.

**When it decides.** Once, when the switch reaches it, on either side of the `Switched` marker. With
`wait_ms` it decides as soon as the result is known; the end of the wait is no failure. A start or a power off that
takes over (4.3), and a cancel, end the wait as any other. `"at": "start"` keeps its state when another
request takes over from a running switch, however long that ran, and for a request in the 5 minutes after one that
failed or was cancelled: two switches in a row still see the devices as the user left them. A later request
reads the state anew. Help (4.11) has no start: it repeats the branch, or, after a Hub restart, takes the part for unknown. The steps after a
`Switched` marker move by the time the branch that ran takes, and by the wait. The input that the Hub expects of a device
(4.6a) follows the commands that went out, not those of the branch that did not run.

**The devices.** A device that a branch sends commands to is a device of the activity like any other: it is
turned on and off with it, whichever branch runs. One that only a condition names is not added to `deviceIds`. Neither can be deleted
(3.3), and an `inputs` list keeps the names conditions use (3.2). A command that a branch uses can be renamed or deleted, as one of any step.

**Refused** with `400`, naming the step (`"startSequence[1].else[0]: a power command cannot be in a branch"`):
- a missing `when` or `on_unknown`, an unknown field, an unknown `is`, a `wait_ms` that is not a whole number, a condition without a device or, on a save, with one the Hub does not have; an input
  the device does not have; `link_up` of a device without a Bluetooth host; `assumed` with `available` or `link_up`;
- both branches empty, an empty `all` or `any`, a power command or a `Switched` step in a branch;
- more than three `If` steps in each other, three levels in a condition (a condition itself is one) or eight
  conditions in one `If`;
- in a sequence with an `If`: more than 64 steps with the `If` steps and those of every branch, or more than 127 with each
  device macro counted step by step;
- an `If` in a device's `powerOnSequence` or `powerOffSequence` (3.2) and in a test sequence (4.8). An import (9.2)
  leaves it out of a power sequence, as any step it does not know there.

An import refuses a wrong step as a save does (`"'activities': Watch TV: startSequence[1]: ..."`); it does
not check what the Hub's own devices decide: a condition on a device the Hub does not have is unknown, and a power
command in a branch is left out (one log line). A stored file is never
refused: an activity with a step the Hub cannot run stays as it is, is listed, and only its start answers
`409` (4.3).

### 4.7 Delete Activity
#### `POST /api/activity-delete`
Deletes an activity by ID.
- **Request Body**: `{"id": "123456"}`
- **Response `200 OK`**: `{"ok": true}`; `{"ok": false}` (also `200`) when `id` is missing or no
  activity has that id.
- **Response `500`** / **`413`**: `{"ok": false, "error": "..."}` when `activities.json` could not
  be written, or would still be 1,000,000 bytes or more (3.6); the activity is kept.
- **Error `409 Conflict`**: the activity is running (its power off is built from its definition):
  power off or start another activity first. If the activity file loses the running activity in
  another way (a restore, a reload), the Hub reports PowerOff (`-1`, idle).

### 4.8 Test Sequence Execution
#### `POST /api/activity-test-sequence`
Executes a test sequence immediately without modifying activity state.
- **Request Body**:
  ```json
  {
    "steps": [
      {"type": "Command", "deviceId": "70321456", "command": "PowerToggle"},
      {"type": "Delay", "delay": 500}
    ]
  }
  ```
- **Response `200 OK`**: `{"ok": true, "executed": 2}`. The steps run before the answer is sent.
  `sequence` is accepted for `steps`, also as text: JSON text of the steps (what the web UIs send,
  `JSON.stringify` of the list) when it starts with `[`, else text lines (4.6). Each delay is cut
  to 3000 ms. A command step that also has a `delay` counts twice in `executed`. A `Command` step
  with a `hold` (4.6) holds its key that long (at most 10000 ms) before the next step. Before each
  command the Hub also waits the device's gap: its `interDeviceDelay` (500 ms by default, at most
  10000) when the device changes, its key delay when it stays the same. The answer comes after
  every delay, gap and hold, and a closed connection does not stop the steps: a client should wait
  as long as the steps can take, as the app does (12 s plus, for each step, its delay, and for a
  command 10 s of gap and its hold). A test sends no step after 300 s: the steps left are not
  sent, and the one it started then still ends (its delay and gap).
- **Error `400`**: more than 64 steps (`"Too many steps (limit 64)"`), or an `If` step (4.6c: there is no
  switch whose start it could look at); nothing is run.

### 4.9 Activity Progress Webhook
#### `POST /api/activity-progress`
Internal step progress notification: sends an `activity_progress` event (10.9) to the WebSocket
clients and MQTT. The body is a JSON object; only these fields are taken: `activity` (or
`activityId`), `state` (name or number, or `stateCode`), `step` (or `currentStep`), `total` (or
`totalSteps`), `desc` (or `stepDesc`). Anything else in the body is not sent.
- **Response `200 OK`**: `{"ok": true}`
- **Error `400`**: the body is not a JSON object.

### 4.10 Reload / Sync Config
#### `POST /api/sync` or `POST /api/reload`
Forces daemon to reload JSON configs from flash, and marks the remotes' configuration as waiting
for a push (`sync_pending` in the RF status, 7.1). The push itself is `/api/rf/push-config` (7.4).
- **Response `200 OK`**: `{"ok": true, "message": "Configuration reloaded and synchronized"}`

### 4.11 Help: Repair the Running Activity
#### `POST /api/activity/help`
Re-sends the running activity's start sequence, as if starting from Power Off. Its power-on steps follow the device state (13.5; `docs/ACTIVITY_FSM_DESIGN.md` 10 and 5.3):

| Power-on step | State `on` | State `off` | `unknown`, or no state source |
|---|---|---|---|
| power toggle | left out (`skipped`) | sent (`sent`) | left out, listed in `toggleDevices` to ask about (`ask`) |
| discrete power on (`PowerOn`; class `power_on`) | sent | sent | sent |

A power toggle is `PowerToggle`, `Power`, or a command that both the device's `powerOnSequence` and `powerOffSequence` name, as the stock migration writes a toggle with another name, unless both sequences also have the device's own discrete command (`PowerOn` or class `power_on`, `PowerOff` or class `power_off`): then it is a command like any other, such as one that asks for the power state; for a `HomeAssistant` device its command of class `power_toggle` (12.2). Only a measured or reported state counts, as for 4.4b: a `bt_link`, `probe`, `ha` or `plugin` source that gives `on` or `off` and can see the device, and only one that counts (4.6b): within 45 s
after the start sent a toggle, the state can still be the old one, and Help asks. So the caller asks "is it on?" only about toggles whose state is not known; without any state source Help asks about every toggle, as before. A discrete power on is always sent: it does no harm, and who asks for Help may do so because the state is wrong. The `Delay` steps after a left-out command and the warm-up stay. A `HomeAssistant` device's commands go out with `origin` `repair` (12.4).
- **Request Body** (both fields optional; `activity` defaults to the running activity):
  ```json
  {
    "activity": "1",
    "dry_run": false
  }
  ```
- **Response `200 OK`**:
  ```json
  {
    "ok": true,
    "success": true,
    "activity": "1",
    "toggleDevices": [
      { "id": "4", "name": "Sony Projector", "command": "PowerToggle" }
    ],
    "devices": [
      { "id": "1", "name": "TV", "command": "PowerOn", "power": null, "action": "sent" },
      { "id": "3", "name": "Receiver", "command": "PowerToggle", "power": "on", "action": "skipped" },
      { "id": "4", "name": "Sony Projector", "command": "PowerToggle", "power": "unknown", "action": "ask" }
    ]
  }
  ```
  `devices` has one entry per device with a power-on step, in step order: the command of its
  first power-on step, `power` (`on`, `off`, `unknown`, or `null` for a device without a state
  source; `unknown` also for a state that does not count, 4.6b) and `action` (`sent`, `skipped`, `ask`) from the table above.
  A discrete power on later in the same sequence goes out also after a `skipped` toggle.
  `toggleDevices` keeps its meaning: the devices with `action` `ask`.
  With `dry_run`, nothing is sent and `preview` holds the steps that would be sent (the plan
  object of 4.3); a dry run does not need the activity to be running.
- **Error `409 Conflict`**: `Interlock busy` (an activity switch runs, or the steps of 4.4b do), or
  `Activity is not running`.
- **Error `500`**: `Could not build the activity's commands`.
- Help puts the activity back as it is: an `If` step (4.6c) takes the branch it took when the activity
  started, whatever the state says now, also in the `preview`. After a Hub restart, or when its condition was
  edited since, it is decided again; an `"at": "start"` part is unknown then.
- Errors of both Help routes have the form `{"ok": false, "error": "..."}`.
- A dry run whose plan cannot be listed answers `500` with the errors of a dry run in 4.3, never a
  reply without `preview`.

#### `POST /api/activity/help/answer`
Answers the question for one device of the last Help. `"on": false` sends that device's power toggle; `"on": true` sends nothing. Each device takes one answer.
Either way the device then counts as on for the next switch or power off, also when a transition that
was cancelled or that failed (4.3a, 4.5) had left it off. A toggle that is refused, also later, leaves it off.
- **Request Body**: `{"device": "4", "on": false}`
- **Response `200 OK`**: `{"ok": true, "success": true, "sent": true}`
- **Error `404 Not Found`**: the device is not waiting for a Help answer.
- **Error `409 Conflict`**: `The Help question is no longer valid`: the Hub has left the activity
  of that Help, or the Help is older than 300 s.
- A Home Assistant power toggle (12.4) that is refused answers the refusal's code and text
  (`403` authentication off or MQTT without a broker login, `409` not exported, `400`, `503` no
  bridge), and the question stays open for another answer. So does a plugin toggle with a
  `range` (5.1): it needs a value the answer does not give, so it answers `400` "value required
  (the command has a range)" and nothing goes out. So does an infrared toggle without a code:
  `409` "The command has no code to send" (5.1).

#### `GET /api/activity/help`
The list of single fixes for an activity (`docs/ACTIVITY_FSM_DESIGN.md` 10, roadmap 3.8): for each
device of the activity, what the activity expects of it, what the device state (13.5) observes, and
whether a fix is needed. Clients show it as the repair list ("It's off", "Wrong input") and send
one fix with `POST /api/activity/help/fix`. Capability `activity_help_fix` (1.2). Open to the
`user` role (11.5). Reads only; it sends nothing.
- **Query**: `activity` (optional): the activity to list; the running one when left out. Another
  activity can be listed, with `running` `false`.
- **Response `200 OK`**:
  ```json
  {"ok": true, "activity": "30", "name": "Watch", "running": true,
   "devices": [
     {"id": "1", "name": "TV", "source": "ha",
      "power": {"expected": "on", "observed": "on", "kind": "discrete", "needed": false},
      "input": {"expected": "HDMI 1", "command": "InputHdmi1", "observed": "TV", "needed": true}},
     {"id": "2", "name": "Amp", "source": "assumed",
      "power": {"expected": "on", "observed": null, "kind": "toggle", "needed": null},
      "input": null}
   ]}
  ```
  - One entry per device of the activity's `deviceIds`, in that order.
  - `source`: the device's state source (`bt_link`, `probe`, `plugin`, `ha`), `assumed` without one.
  - `power.expected` is always `on` (every device of an activity is on while it runs). `kind`: how
    the device's own power-on steps switch it on (its `powerOnSequence`, else `PowerOn`, else the
    toggle; the rules of 4.11 above): `discrete`, `toggle`, `always_on` (`isPowerAlwaysOn`: nothing
    to fix), `none` (no power command). `observed`: `on`, `off` or `unknown` (a source that cannot
    see the device or gives no value), `null` without a state source.
  - `input` is `null` when the activity selects no input of the device. Otherwise `expected` is the
    name of the input (3.2 `inputs`; for a `HomeAssistant` device the option of its input select,
    12.2) whose command the last command step of the device in the activity's `startSequence`
    names, and `command` that command. `observed` is the reported input (13.4), `null` when the
    state has none or cannot see the device.
  - `branches`, only when an activity of the Hub has an `If` step (4.6c): one entry per `If` of this
    activity's start sequence that runs, `{"step": 1, "deviceId": "2", "branch": "then", "decided": true}`.
    `step`: its place in the sequence, from 1, with the steps of every branch counted; `deviceId`: the first
    device of its condition; `branch`: the one it took, or, with `decided` `false` (the activity does not
    run, or the Hub has restarted), the one it would take now. The expected `input` leaves out the steps of the other branch.
  - `needed`: `true` when the observed state differs from the expected one, `false` when it
    matches (or there is nothing to fix), `null` when the state cannot tell (`unknown`, or no state
    source). A fix whose `needed` is `false` is still offered, dimmed: the state can be wrong.
- **Error `409`**: `Activity is not running` (no `activity` given and the Hub is off).
- **Error `404`**: `Activity not found`.
- Errors have the form `{"ok": false, "error": "..."}`.
- WebSocket: the `activity_help_list` action (10.6b).

#### `POST /api/activity/help/fix`
One fix of the list for one device of the running activity, nothing else: no other device is
touched and the activity stays running. Capability `activity_help_fix`. Open to the `user` role,
as `POST /api/device-power` (11.5).
- **Request Body**: `{"device": "1", "fix": "power", "dry_run": false}`. `device` is the device id;
  `fix` is `power` or `input`; `dry_run` (optional) lists the steps and sends nothing;
  `activity` (optional) is the id of the activity the fix is for: when another one runs by now,
  nothing is sent (`409`).
- **`power`**: the device's power-on steps exactly as `POST /api/device-power` with `"power": "on"`
  sends them (4.4b: its power sequence or fallback command, the warm-up, the same job, the same
  `409` rules), except that the device state leaves nothing out: the user says the device is off,
  which overrides a state that says `on` (a toggle is sent too). The reply is the reply of 4.4b
  with `activity` and `"fix": "power"` added.
- **`input`**: the command of the activity's expected input (`input.command` of the list) sent
  alone, with the step's transport, plugin and value, as `POST /api/ir-send` sends one command
  (its errors too, 5.1). A Home Assistant command goes out with `origin` `repair` (12.4) on the
  route of the request, as Help's answer.
  ```json
  {"ok": true, "activity": "30", "device": "1", "name": "TV", "fix": "input", "input": "HDMI 1",
   "state": "sent",
   "steps": [{"description": "Input TV: InputHdmi1", "deviceId": "1", "command": "InputHdmi1"}]}
  ```
  `state` is `sent` or `dry_run`.
- **Error `400`**: `JSON object required`, `device required (a device id)`, `fix must be "power"
  or "input"`, `activity is not an activity id`.
- **Error `404`**: `Device is not in the running activity`, `The activity selects no input of this
  device`, `Device not found`.
- **Error `409`**: `Activity is not running`; `That activity is no longer running` (with
  `activity`); for `power` the busy replies of 4.4b (`busy`,
  `busyId`); for `input`, `Busy: an activity switch, Help or a device-power job is sending
  commands` while one runs.
- WebSocket and MQTT: the `activity_help_fix` action (10.6b, 8.1).

### 4.12 Activity Keys: a Client as a Remote
#### `POST /api/activity-key`
Presses a key of a remote slot in the running activity, as that slot's remote would: the Hub looks
the key up with the code a physical key goes through (`hub_rf`), so a client that drives the
"TV" of an activity (the Home Assistant integration's media player, a voice assistant behind it,
a script) sends what the remote sends without copying the key map's rules. Capability flag:
`activity_keys`.
- **Request Body**:
  ```json
  {
    "slot": 1,
    "button": "VolumeUp",
    "action": "tap"
  }
  ```
  - `slot`: 1 to 6, default 1. Its map is `remote_slot<slot>_map.json` (7.6); the slot needs no
    remote paired. A slot with a touchscreen remote paired keeps the map that remote was last
    sent until the next push (the API sees what the remote shows); any other slot reads a map
    saved since at the next key.
  - `button`: a key name of the map (letters, digits, `_` and `-`, under 64 bytes), the names
    a remote's keys have: `VolumeUp`, `VolumeDown`, `VolumeMute`, `ChannelUp`, `ChannelDown`,
    `DirectionUp`, `DirectionDown`, `DirectionLeft`, `DirectionRight`, `Select`, `Back`, `Menu`,
    `Exit`, `Info`, `Guide`, `Live`, `Dvr`, `Play`, `Pause`, `Stop`, `Record`, `FastForward`,
    `Rewind`, `Red`, `Green`, `Yellow`, `Blue`, `Number0` to `Number9`, `NumberPlus`,
    `NumberEnter`, `PowerOffActivity`, and any other name the map binds. No Harmony RF remote has
    skip keys: `SkipForward` and `SkipBackward` (and `PlayPause`, `Home`, `Search`, `Media`) are
    keys of the Smart Keyboard, bound only in a map that names them.
  - `action`: `tap` (default), `press` (or `down`), `hold` (or `repeat`), `release` (or `up`).
    A `press` keeps the key held for the slot, a `hold` repeats the held key and a `release` ends
    it, as a remote's key does. Send a `hold` at least every 2 s to keep a key repeating: once a
    `hold` comes more than 2 s after the key's last press or hold, the key repeats no more until
    its next press (that `hold` and the ones after it send nothing), and its `release` still
    ends it. A `release` up to 10 s
    after the key's last press or hold ends it: it sends the release of the command the press
    sent, even when the activity or the layer has changed since (a Bluetooth key stays held on
    its host until its release, at most 10 s). A later `release` sends nothing: by then the Hub
    has released the key by itself, and a Bluetooth release would end whatever key is held at
    that moment. A `hold` or `release` with no key held does nothing (`200`, `kind` `none`, never
    `unbound`). The held state is the slot's, shared with its remote.
- **Lookup** (the same as a physical key, `docs/INPUT_MODEL.md` section 3): the slot's key
  layer while one is on (`POST /api/rf/layer`, 7.6), then the running activity's binding, then
  the map's `"-1"` entry, then `"default"`, then the map's only activity when it has exactly one.
  `Number0` to `Number9`, `NumberPlus` and `NumberEnter` without a binding of their own go to the
  activity's `numpadDevice`, unless it has `numpadDisabled`. Only the press of a binding runs:
  its `longPress` and `doublePress` never do. A channel number is sent as its digits, one key
  each (`"105"`: `Number1`, `Number0`, `Number5`).
- **What runs**: `hub_rf` looks the key up and `hub_daemon` runs what the binding asks for, as
  the client's own request: a device command as `send_command` with that action (10.3, `origin`
  `api`); an activity start or stop and Help as the actions `start_activity`, `stop_activity`
  and `activity_help` (10.4, 10.5, 10.6b); a sleep timer as `POST /api/sleep-timer` (4.4a). The
  answer is theirs, with their fields (`state` of a start, the Help fields). A layer toggle turns
  the slot's layer, as the remote's key does; while an activity switch is under way it turns
  nothing (as on the remote) and answers `200` with `kind` `none`, not `unbound`: the key is
  bound, so press it again once the switch is done instead of trying another key. A binding runs whatever the token's role: a `user`
  may press a key bound to Help, as anyone may on the remote. A Home Assistant command (12.4) is
  answered here when it is handed to the bridge; the WebSocket and MQTT actions (10.7f) wait for
  its result. Off (`PowerOffActivity`) and Help with no activity running are `no_activity`.
- **Response `200 OK`** (what the key resolved to; `kind` `command`, `activity_start`,
  `activity_stop`, `help`, `sleep_timer`, `layer`, or `none` for a `hold` or `release` that
  sends nothing (no key held, a late `hold`, a `release` more than 10 s late, a press that sent
  no command) and for a layer toggle during an activity switch):
  ```json
  {"ok": true, "slot": 1, "button": "VolumeUp", "kind": "command", "deviceId": "4", "command": "VolumeUp"}
  {"ok": true, "slot": 1, "button": "Red", "kind": "activity_start", "activity": "2"}
  {"ok": true, "slot": 1, "button": "Yellow", "kind": "sleep_timer", "minutes": 30}
  ```
- **Errors** `{"ok": false, "reason": "...", "error": "..."}`, `reason` for programs, `error` for
  people:

  | Status | `reason` | When |
  | --- | --- | --- |
  | `400` | `invalid_slot` | `slot` not an integer from 1 to 6 |
  | `400` | `bad_request` | no `button`, a name with other characters, another `action` or one that is not text, a body that is not a JSON object |
  | `404` | `no_map` | the slot has no map (or one that does not parse); never for the `release` of a held key, which sends the command its press stored |
  | `409` | `no_activity` | no activity runs and no fallback entry binds the key |
  | `409` | `unbound` | the key runs nothing in the running activity: nothing was sent |
  | `503` | `rf_unavailable` | `hub_rf` is not running |
  | the code of the action that ran | `failed` | what the key asked for was refused or failed: the code and `error` of 10.3, 10.4, 10.5, 10.6b or 4.4a, with the key's fields |

  `unbound` is the answer a client falls back on, and it comes only when nothing ran: a voice
  assistant's "next" can try `ChannelUp`, then `SkipForward` after `unbound`.
- **Event**: a `button` event (10.13) with `source` `"activity_key"`, `slot`, `button`, the
  `action`, and `deviceId` and `command` for a device command; none for a `hold` or a refusal.
- **Not covered**: the Bluetooth remote (6.6) has its own key map and is not a slot. With no
  remote paired and no map saved for the slot, every key is `no_map`.

#### `GET /api/activity-keys?slot=1&detail=1&activity=2`
The keys whose press runs something now in slot `slot` (default 1): the layer's, the running
activity's, the fallback entry's, the number keys `numpadDevice` has a command for, and
`PowerOffActivity` while an activity runs. A `layer_toggle` key is listed only while an activity
runs, and not when it names a layer the map's `layers` lacks (its press answers `no_activity` or
`unbound` then); during an activity switch it stays listed. Sorted by name; `layer` the name of the layer that is
on (its activity for an unnamed one), `null` for none. Errors as above (`invalid_slot`, `no_map`,
`rf_unavailable`).
```json
{"ok": true, "activity": "2", "layer": null, "keys": ["ChannelDown", "ChannelUp", "Number0", "PowerOffActivity", "VolumeUp"]}
```
- `detail=1` (or `true`) adds `bindings`: what each listed key's press runs, found by the same
  lookup as a press (the layer, the activity, the fallback entries, `numpadDevice`, Off), in the
  fields of the `200` answer of `POST /api/activity-key` above. A client can then show what a key
  will do ("VolumeUp: Soundbar VolumeUp", "Red: starts Movie") with the code that shows what a
  key did. Nothing runs: no layer turns and no key is held. Left out (or any other value), the
  answer has no `bindings`, as before.
  ```json
  {"ok": true, "activity": "2", "layer": null,
   "keys": ["ChannelUp", "Guide", "PowerOffActivity", "Red", "VolumeUp"],
   "bindings": {
     "ChannelUp": {"kind": "command", "deviceId": "6", "command": "ChannelUp"},
     "Guide": {"kind": "layer", "layer": "menus", "deviceId": "6", "command": "Guide"},
     "PowerOffActivity": {"kind": "activity_stop"},
     "Red": {"kind": "activity_start", "activity": "3"},
     "VolumeUp": {"kind": "command", "deviceId": "4", "command": "VolumeUp",
                  "longPress": {"kind": "sleep_timer", "minutes": 30}}
   }}
  ```
  - `kind` `command` (`deviceId`, `command`, and `commandId`, `transport`, `plugin`, `value`
    when the binding has them), `activity_start` (`activity`), `activity_stop`, `help`,
    `sleep_timer` (`minutes`) or `layer`. A layer key has `layer` when it names one, and
    `deviceId` and `command` when its press sends a command: the binding's `on` command while
    that layer is off, its `off` command while it is on (`POST /api/activity-key` answers that
    press as `kind` `command`).
  - `longPress` and `doublePress`: what the remote runs for a long or a double press of the key,
    as an object of the same form, present when the binding has one that runs something.
    `POST /api/activity-key` runs the press only.
  - A Hub from before `detail` ignores it and answers without `bindings`.
- `activity`: the keys of another activity than the running one, as they would be once it runs
  (as `GET /api/favorites` takes it): its own bindings, then the fallback entries, with no layer
  on (a layer is on only in the activity it was turned on in, and stays on). The running
  activity's id, or none, gives the keys bound now. An id the map does not name lists what the
  fallback entries bind.

### 4.13 Favorites
#### `GET /api/favorites?slot=1&activity=2`
The favorites (the channel buttons of a touchscreen remote's Favorites page) of an activity in
slot `slot`'s map (default 1), the running activity's when `activity` is left out. `enabled` is
the activity's `favoritesEnabled` (whether the remote shows them); the API uses them either way.
`no_activity` when nothing runs and no `activity` is given. Capability flag: `favorites`.
```json
{"ok": true, "activity": "2", "enabled": true, "favorites": [
  {"label": "BBC One", "icon": "bbc_one.png", "deviceId": "6", "command": "Channel101"}
]}
```
Each favorite has `label` and, when set, `icon`, `deviceId`, `command` and `action`.

#### `POST /api/favorite`
Runs the running activity's favorite of that label: `{"slot": 1, "label": "BBC One"}` (ASCII case
ignored; with two equal labels, the first in the list). Only the running activity's own list
counts (no fallback entry, as on the remote). A favorite runs as a tap of the remote's button;
the response and errors are those of 4.12, with `label` in place of `button`, `404`
`unknown_favorite` for a label the list does not have and `409` `no_activity` when nothing runs.
A favorite gives no `button` event (a remote's favorites give none).

**Map changes.** A saved map gives `config_changed` with `remote_map` (10.10): a client that keeps
the key or favorite list reads it again then, and after an `activity_state` change (10.8). A slot
with a touchscreen remote paired keeps the map that remote was last sent: there a saved map
counts from the next push to the remotes (7.4), which ends with the slot's `in_sync` true again
in `rf_status` (10.12); read the lists again then too.

---

## 5. Hardware & IR Control

### 5.1 Send IR Command
#### `POST /api/ir-send` or `POST /ir/send`
Transmits an IR command either by device ID and one command name, or raw Pronto hex. `command`
(also accepted as `name`) must be one string: a list answers `400`. The reply also carries
`deviceId` and `command`; a device or command the Hub does not have answers `404` (`"Device not
found"`, `"Command not found"`, as WebSocket `send_command`), a failed send `500` with `"error":
"IR transmit failed"`, and a command of an HTTP or TCP device that finds their send queue full
`503` `"send queue full"`.
A saved Bluetooth script (3.5) that does not start answers `503` `"another Bluetooth script is
still running"` (on the same host, or four on other hosts), or `409` `"the Bluetooth script has a
line that is no TEXT, KEY or WAIT step"`; WebSocket `send_command` answers the same.
- **Request by Device Command**:
  ```json
  {
    "deviceId": "70321456",
    "command": "PowerToggle",
    "commandId": "c_1a2b3c4d",
    "transport": "ir",
    "plugin": "kodi"
  }
  ```
  `commandId` (or `transport` / `plugin`) is optional; when `command` matches multiple commands on
  different `(transport, plugin)` slots of a Combined device without disambiguation, `POST /api/ir-send`
  and WebSocket `send_command` answer `409 Conflict` (`"Multiple commands match that name; specify commandId or transport"`).
  A request with `"live": true` (a person's press) is not refused: like a remote key, it sends
  the first match. `commandId` may be passed without `command`. `"keyCode"` may be passed in place
  of `command` and `commandId` to select the device's command whose `keyCode` (or `raw`) matches
  case-insensitively (e.g. `"PS3:54"`, see 6.2c); with no match the answer is `404`
  `"The device has no command with that keyCode"`.
- **Value (plugin commands)**: `"value": 42` (an integer, or a string holding one; `1.9`,
  `"abc"` or `true` answers `400` "value must be an integer") reaches the plugin as the
  datagram's `value`. A plugin command with `"range": [min, max]` refuses a value outside it with
  `400` and `"error": "value out of range"`, and needs one: without `value` it answers `400`
  "value required". Remote keys, the Bluetooth remote and activity steps pass no value to a
  plugin, so they cannot use such a command: a binding's fixed `value` (12.4) is only for a Home
  Assistant `slider` or `select`, and any other command ignores it and is sent as without one
  (from `hub_rf`, `hub_btstack` and the key channel alike); the WebSocket and MQTT `send_command` take `"value"` for a single command. Other
  command types ignore the value and their `range`. `POST /api/command-save` and
  `/api/commands-batch` take `"range": [min, max]`, remove it with `null` or `[]`, and answer
  `400` for any other range. In `POST /api/device-save`, a command without a `range` key keeps
  the range the device's command of that name had, `null` or `[]` removes it (a removed range
  stays removed), and a command the device did not have gets the one of the plugin manifest's
  `default_commands` or `optional_commands` entry of the same name.
  *Note on `wait` (plugin commands, capability `plugin_reply` 1.2):* `"wait": true` (or a positive
  millisecond count, capped at `2000`) makes `POST /api/ir-send` wait up to 2 s for the plugin's
  reply datagram on `HARMONY_HUB_SOCKET`, returning a `"reply"` object:
  - `200` with `"ok": true`, `"reply": {"id": "<req_id>", "ok": true}` (and optional `"reason"`);
  - `503` with `"ok": false`, `"error": "<reason>"`, `"reply": {"id": "<req_id>", "ok": false, "reason": "..."}` when the plugin refused the command;
  - `202` with `"ok": true`, `"reply": {"id": "<req_id>", "pending": true}` when no reply arrived within the wait window (the command was already sent).
  A `"live": true` press ignores `"wait"` and returns immediately with no `"reply"` object.
  A Home Assistant command (12.4) does not use `"wait"`: a single tap always waits for the
  integration's result, as 12.4 says.

- **Lists, repeats, delays and holds are not taken by this route.** `num_repeats`, `delay_secs`
  and `hold_secs` are ignored here. They work with the `send_command` action of the WebSocket
  (10.3) and MQTT (8.1), which takes this form:
  ```json
  {
    "deviceId": "70321456",
    "command": ["VolumeUp", "VolumeDown"],
    "num_repeats": 2,
    "delay_secs": 0.25,
    "hold_secs": 0.0
  }
  ```
  - `command` / `commands`: Single command name or array of command names (up to 32).
  - `num_repeats`: Number of times to cycle through the command list (1-50, default: 1).
  - `delay_secs`: Delay in seconds between successive commands (default: 0.25s for multi-commands, 0s for single).
  - `hold_secs`: Button press hold duration in seconds before release (0.0 to 10.0s).
- **Held key (`"action"` with a device command)**: `press`, `hold` or `release`; `tap`, the
  default, is one full keystroke. For an infrared command a `press` starts the code and returns
  at once: the Hub sends the code and then repeats it in the code's own repeat format (its
  repeat sequence) with no pause, as the device's own remote does, until the `release`. A code
  without a repeat sequence goes out once more for each `hold` instead (a timed hold and a Sony
  code repeat the whole frame with no pause; "Frames of a press" below). A `hold` sends nothing itself: it tells the Hub that the key
  is still down. With no `hold` and no `release` for 600 ms the Hub stops repeating by itself
  (a lost release cannot leave a key repeating), so a client that holds a key longer sends a
  `hold` at least every 300 ms, as the remote does. The repeating always ends after a whole
  frame, and the start of the code and the repeat parts of a press (below) always go out, also
  when the release comes sooner or the holds stop. A `tap`, each command of a list and each step
  of an activity is one press (below). Another infrared command ends a held key (it waits for the
  frames that must still go out). A `hold` or `release` for a key that
  is not held does nothing. For a Bluetooth command `press` is key down, `release` key up and
  `hold` nothing. The `hold_secs` of `send_command` (10.3, MQTT) sends the holds itself.
- **Frames of a press**: a press of a device's infrared command (a `tap`, a step, a command of a
  list, and the start of a held key) sends the code's start part, then N repeat parts, as a
  stock Hub does (its `irmanager.lua` and `hal`). N is the device's `pressMinRepeats` (3.2), 3
  when the device has none. The command's `repeats` and the keycode's trailing `:3` do not count.
  A code given as it is goes out as the same press, as a stock Hub builds one packet for a
  remote's press and for every other route: a code in `pronto`, `code` or `raw` of this route
  (below; also a `G:` keycode), `POST /api/pronto-blast` (5.2) and MQTT `harmony/ir/pronto`
  (8.1). Their N is the request's `repeats` (0 to 20, higher is 20), 3 when it has none.

  | Code | Frames of a press | N = 0 | N = 1 | N = 3 |
  |---|---|---|---|---|
  | empty start group, `G:<protocol>:()(code)():3` (most protocols; also Pronto with a repeat sequence only) | the frame max(N, 1) times | 1 | 1 | 3 |
  | start group, `G:Toshiba 32 Bit:(code)(Repeat)():3` (also Pronto with a once and a repeat sequence) | the frame, then N repeat parts (for NEC types the short repeat code) | frame | frame + 1 | frame + 3 |
  | no repeat sequence, `G:<protocol>:(code)()():3` (the code in the start group alone; also Pronto with a once sequence only) | once, whatever N: a stock Hub's hal sends a packet without a repeat sequence once (a Sony code: the next row) | 1 | 1 | 1 |
  | Sony (`G:Sony <n> Bit:...`, or Pronto with Sony SIRC timings: a 36 to 42 kHz carrier, a 2.4 ms leader, 12 to 20 bits) | the frame max(N, 3) times: Sony receivers act only on a repeated frame. A code with a start and a repeat group (`G:Sony <n> Bit:(code)(code)()`) or a Pronto with a once and a repeat sequence: the frame, then max(N, 2) repeat parts (3 frames at N = 0 to 2, 4 at N = 3). A Sony code without a repeat sequence (`G:Sony <n> Bit:(code)()()`, a Pronto with a once sequence only): three frames whatever N | 3 | 3 | 3 |
  | finish group, `G:Microsoft 36 Bit:()(code)(finish):3` (a code with a third, finish group) | as the rows above, then the finish frame once. With no start group the press is the repeat frame max(N, 1) times, then the finish: at N = 0 a stock Hub sends the finish alone | frame + finish | frame + finish | 3 frames + finish |
  | learned code (`F<carrier>P...S...`) | once, whatever N (it holds every frame of the learned press, 5.2a) | 1 | 1 | 1 |

  A held key sends at least these frames and then repeats until the release. At N = 0, for a
  learned code and for a code without a repeat sequence, it repeats only once the remote's first
  `hold` arrives, as a stock Hub does at `min_repeat` 0: a release, or no `hold` within 600 ms
  of the press (900 ms for a code without a repeat sequence), ends it with the frame alone. A code without a repeat sequence then goes out
  once per `hold`, not back to back, as a stock Hub sends it once more for each heartbeat of the
  remote (a hard key of the remote: every 300 ms). Such a key waits 900 ms for each `hold`, the
  first one too, not 600 ms, so one lost `hold` costs one frame and does not end the key. So a client that holds such a key must send `hold`
  (above): a `press` and a late `release` alone send the frame once, as on a stock Hub, where the
  remote's heartbeat starts the repeats (the web UI's repeating buttons send `hold` every
  180 ms). The `hold_secs` of `send_command` holds from the press and does not wait. A learned
  code goes out once from every route, as its stock record carries no repeats: `POST
  /api/ir-raw` (5.4) sends its timings once. `POST /api/ir-test-learned` (5.2a) sends the start
  part alone (N = 0), and the finish part of a code that has one.
- **Request by Raw Pronto**:
  ```json
  {
    "pronto": "0000 006d 0022 0002 0155 00aa ...",
    "port": 7,
    "repeats": 3
  }
  ```
  - `port`: Port bitmask (`1` = Front Hub blaster, `2` = Jack 1, `4` = Jack 2, `7` = All emitters). Default 7.
  - `repeats`: N of the press (above), 0 to 20 (higher is 20); left out, 3, as for a device
    without `pressMinRepeats`. The Test buttons of the web UI, the legacy UI and the Android app
    send the device's `pressMinRepeats`, 0 included, on the device's `controlPort`, so a test
    sends what a tap of the saved command sends. A number or its text; anything else counts as
    left out.
  - `code` or `raw` is accepted for `pronto`. A Harmony code (`G:<protocol>:...`, or the raw timing
    form `F<carrier>P...S...` of 5.2a) given here is sent as that keycode.
- **`live`** (optional, default `false`): `true` marks a person's press (a remote view, a
  Bluetooth remote). It is sent like a key from a remote: without the gaps between commands
  (`interKeyDelay`, `interDeviceDelay`), and for an HTTP or TCP device it is dropped when it
  waited too long in the send queue, and may take the place of a live key over 1 s old when the
  queue is full (3.9). Leave it out for automations: their commands wait their turn and go out.
- **`origin`**, **`slot`**, **`button`** (optional): who sent the command, for the `device_command`
  event (14.2) and a Home Assistant command (12.4): `origin` `"remote"` with the remote's `slot` (1 to
  6), or `"bt_remote"`, and the key in `button`. Only `hub_rf` and `hub_btstack` send them: they are taken from a
  caller on the Hub itself (`127.0.0.1`, `::1`) and ignored from any other client.
- **`wait`** (optional, default `false`; for a Bluetooth command a Hub that has it announces
  the capability `bt_ack`, 1.2; for a plugin command see the note on `wait` above): `true` (or a
  positive millisecond count, capped at `2000`) makes the request wait up to 2 s (or that count)
  for `hub_btstack`'s reply (6.9) and gives it in a `bt` object:
  - `200` `"bt": {"result": "acked", "host": "<addr>"}`: the key went out to that host (for a
    tap, its press: 6.9);
  - `503` `"ok": false`, `"bt": {"result": "nacked", "reason": "no_link"}`, `"error": "Bluetooth
    command not sent: host not connected"`: it did not go out (the reasons of 6.9);
  - `202` `"bt": {"result": "pending"}`: no reply in time (a key kept until the host's link
    opens is answered later), or `"result": "unknown"`: `hub_btstack` stopped while it waited;
  - `200` `"bt": {"result": "untracked"}`: no reply comes, so the request did not wait: the
    running `hub_btstack` is an older one, the command wrote no key line (a
    `hold`, which sends nothing for Bluetooth; `Connect` and `Disconnect`, which go to
    `hub_btstack`'s command socket; a device with no host paired), or the press was dropped as a
    duplicate (below).

  With no `hub_btstack` running at all the key pipe has no reader and the answer is `500` "IR
  transmit failed", as without `wait`.

  The usual first key to a sleeping host answers `202` `pending` after the full 2 s: the key is
  kept until the host's link opens and goes out 1.5 s after that (6.9), and its reply comes
  later. A second key sent while the first is kept answers `503` `no_link` at once (only one key
  is kept per host), although the first one still goes out. A missing reply means "unknown",
  never "not sent". A waiting request holds one of the Hub's 8 request workers for up to 2 s.

  A command of another kind (infrared, HTTP, a macro, whose steps go out later, ...) and a
  `"live": true` press ignore `wait` and get no `bt` object; a plugin command gets the `reply`
  object of the note above instead. Without `wait` the answer is the same as before: `200` once the line is on
  the key pipe. `POST /api/ir-send` runs on a request thread, so a waiting request holds that
  thread up to 2 s, and nothing else.
- **Other names**: `device_id`, `device` or `id` for `deviceId`; for `action`, `down` = `press`,
  `repeat` = `hold`, `up` = `release`.
- **Duplicate filter**: a second `tap` or `press` of the same command of the same device that
  arrives within 90 ms of the first is not sent, and is still answered `"ok": true`. A command
  without a code (`409` below), or a Home Assistant tap or press refused with `503` before it went
  out (no bridge, too many waiting), does not count as the first.
- **Response `200 OK`**: `{"ok": true, "deviceId": "70321456", "command": "PowerToggle"}` (`deviceId`
  and `command` as far as the request had them; a raw Pronto request gets `{"ok": true}`)
- **Error `400`**: `{"ok": false, "error": "Missing deviceId/command or pronto code"}` when the
  request has neither a device command nor a code; `{"ok": false, "error": "Code not understood
  by the IR encoder"}` when `pronto` (or `code`, `raw`) is neither Pronto hex nor a Harmony code
  (`G:...`, a learned `F<carrier>P...S...`). Nothing is sent.
- **Error `404`**: `{"ok": false, "deviceId": "999", "command": "PowerOn", "error": "Device not
  found"}` when no device has that `deviceId` (or `device` name), `"Command not found"` when the
  device has no command of that name or `commandId`. Nothing is sent; a retry will not change
  it. The WebSocket and MQTT `send_command` answer the same (10.3).
- **Error `409`**: `{"ok": false, "error": "The command has no code to send"}` for an infrared
  command whose `keyCode` and `raw` are empty; nothing is sent. The same by name, by `commandId`
  and for a retry within 90 ms (a `hold` or `release` that the command's class skips still
  answers `200`, 3.5). The WebSocket and MQTT `send_command` answer it with code `409` too when
  they send the command at once (a single command with no repeat or hold while no job runs,
  10.3); one they queue (in a list, with repeats or a hold, or behind a running job) is acked
  `"ok": true` when it is queued, and is then not sent. The Hub logs one line for a `tap` or
  `press` of such a command, none for its `hold` or `release`.
- **Error `500`**: `{"ok": false, "deviceId": "70321456", "command": "PowerToggle", "error": "IR transmit failed"}`
  when the send failed: a transmit error (the text is the same for a Bluetooth or MQTT device).
  An unknown device or command (`404`) and a code the encoder does not understand (`400`) answered
  `500` too before.
- **Error `503`**: `{"ok": false, "deviceId": "50", "command": "Power", "error": "send queue full"}`
  when the command of an HTTP or TCP device finds their send queue (16 sends) full (3.9).

- **Home Assistant devices (12.3)**: found by `deviceId` only. A `device` name that matches a
  `HomeAssistant` device answers `400` `"address Home Assistant devices by id"`. A command of a
  `HomeAssistant` device, or an `ha` command of a Combined device, goes to the Home Assistant
  bridge (12.4). A tap waits for its result (at most 2 s): `200`; `502` with the integration's
  `error`; `504` "Home Assistant did not answer"; `503` "Home Assistant not connected" (no bridge,
  or it left while the command waited) or "too many waiting Home Assistant commands" (4 requests
  wait already). `press`, `hold`, `release` and `live` taps are answered at once. Refused before
  anything is sent: `409` "not exported by Home Assistant", `403` "Home Assistant devices need
  authentication" while authentication is off, `400` "value required" and "value out of range".
  `value` is not the integer above: a number from 0 to 1 for a `slider` command, one of the
  `options` for a `select` command, ignored for a `button` or `switch`. A `slider` may take `by`
  instead, how much it changes (12.4 "Steps"): `400` "by out of range" and "the command cannot be
  changed by a step". `origin` (`remote` with
  `slot`, or `bt_remote`) names the sender in the `ha_command`; it is taken only from the Hub
  itself (`hub_rf`, `hub_btstack`), any other client is `api`. A request with an `origin` is a
  remote's key: it is answered at once, never after the result.

### 5.2 Raw Pronto Blast
#### `POST /api/pronto-blast`
Dedicated blaster endpoint for raw Pronto hex code streams.
- **Request Body**:
  ```json
  {
    "pronto": "0000 006d ...",
    "ports": 7,
    "repeats": 3
  }
  ```
  The body must be JSON. `ports` defaults to 7 (all emitters). The code goes out as one press
  (5.1, "Frames of a press"): `repeats` (0 to 20, higher is 20) is its N, 3 when missing.
- **Response `200 OK`**: `{"ok": true, "success": true}` (`ok` as the errors have it; `success`
  for older clients)
- **Error `400`**: `{"ok": false, "error": "Missing pronto parameter"}`.
- **Error `500`**: `{"ok": false, "error": "IR send failed"}` (a code that is not Pronto, or a
  transmit error).

### 5.2a IR Learning (capture)
#### `POST /api/capture`
Listens on the Hub's IR receiver until a signal arrives or the timeout ends, then returns the whole press as a Harmony raw timing string (`F<carrier hex>P<pulse us hex>S<space us hex>...`, the carrier measured, each space between frames as measured, the last space the gap to the next frame). As the stock Hub's capture does, it records until 200 ms without light, at most 1023 mark/space pairs (2 s at most), and keeps every frame of the press; the string can be stored as a command's `raw` (`POST /ir/command`), and a tap of that command sends it once, so every frame goes out again (3.5). Learn with one short tap: a key held for a second becomes a code a second long. The sensor is short-range and often misses the start of a press: hold the original remote 5 to 8 cm from the Hub. A first frame shorter than the next one is dropped (the sensor cut it), and so is a last frame without quiet after it (cut by the limit).
- **Request Body** (optional): `{"timeout": 10}` in seconds, 1 to 30 (default 10). `?timeout=` works too, but is read only when the request has no body.
- **Response `200 OK`**:
  ```json
  {"ok": true, "raw": "F9470P...S...", "keycode": "F9470P...S...", "mode": "raw", "carrier_hz": 38000, "pulses": 26, "duration_us": 24000, "frames": 1}
  ```
  `pulses` is the number of timing intervals in `raw`, marks and spaces together (`P` and `S` entries); `duration_us` is their sum; `frames` the number of frames (a space of 20 ms or more ends one).
- **Learning while the capture mode (5.5) is on**: works. The receiver thread that serves the mode records the learned press for this request, and no `ir_received` event is sent for that press; the mode stays reported on (`ir_capture` true, no `ir_capture` event). A press that was already going on when the request came is not learned: the thread first waits until the line is quiet. With the mode off, the thread is started for the learn and stopped after it.
- **Hub IR sends during a learn** (activity steps, remote keys, `ir-send`, `ir-raw`) go out at once; they do not wait for the learn. The receiver sees the Hub's own blasters, so what it reads during a send and 100 ms after it is dropped, and a press that overlaps a send is not kept: the learn goes on waiting for the next press until its timeout. If that happened and nothing else was pressed, the `408` message says so.
- **One learn at a time**: a second request while one waits is refused with `409`.
- **Errors**: `408` no signal before the timeout, or only a flash that is not a code, `409` another capture is running, `503` no IR receiver, or the receiver stopped delivering data (the capture gives up after 2 s without data instead of hanging; a reboot clears a stuck receiver), or the Hub is shutting down, `500` other failures.

#### `POST /api/ir-test-learned`
Sends a captured code once through the IR ports of a device (its `controlPort`, default all): a
learned code as it was captured, a keycode as its start part alone, then its finish part if it has one (5.1, "Frames
of a press", N = 0).
- **Request Body**: `{"deviceId": "3", "keycode": "F9470P...S..."}` (`raw` or `code` are accepted for `keycode`).
- **Response `200 OK`**: `{"ok": true, "port": 7}`
- **Errors**: `400` missing code or a code the IR encoder does not understand, `500` transmit failure.

### 5.3 Button Press & MQTT Dispatch
#### `POST /api/button-press` or `POST /api/mqtt-publish`
`/api/mqtt-publish` is an older name of the same route: same handler, same role (11.5). Despite
its name it publishes nothing by itself; MQTT gets the `button` event like every other sink.
Reports a physical key. Every call gives a `button` event on the WebSocket (10.13) and on MQTT
(`<base>/remote/<slot>/button`, 8.1) for `action` `press` (the default) and `release`; `hold`
repeats give nothing (they are sent to the device by `hub_rf` itself). `hub_rf` sends physical
keys on its own local key channel (below) and posts here only when `hub_daemon` has none (an
older `hub_daemon`): `{"button": <key name>, "action", "source": "remote_rf", "slot"}` plus
`deviceId` and `command` when the key was mapped to a device command; other callers may keep
posting the key as `command`. Only a request with a `slot` gives an event with a slot: the
Bluetooth remote's keys (`source` `"bt_remote"`, posted by `hub_btstack`) and other calls without
one go to `<base>/button`. `hub_btstack` posts the key as it goes down and as it comes up, with the
`deviceId` and `command` it sent, when it sent one: a key with a long or double press has sent
none yet when it goes down, and its release names the one it sent.

**Key channel from `hub_rf`.** One UNIX datagram per press, hold and release on
`/tmp/hub_daemon_keys.sock`, read in order by one thread of `hub_daemon` (no HTTP worker, no
main loop): `{"seq", "ts", "dts", "slot", "button", "action", "deviceId", "command"}`, `ts` being
`CLOCK_MONOTONIC` in ms when `hub_rf` received the key (for a long or double press, when it was
decided; `kts` then holds the key-down), `dts` when `hub_rf` handed it to the channel and `kd` 1
for a key that binds a long or double press (the times of 1.13). `hub_daemon` sends the device command as
`POST /api/ir-send` with that `action` does and gives the same button event as this route. A
press or hold older than 1000 ms is skipped (logged), a release always runs. A configuration save
does not hold a key up: until the new device list is on flash, its command is the one of the list
before. A key from this channel is sent at once: the device's `interDeviceDelay`, `interKeyDelay` and
`holdInterKeyDelay` apply to commands from every other source (this API, MQTT, activity
sequences), not to a key the user just pressed on a remote. Not an API for other callers: format
in `payload/source/hub_key_channel.h`.
- **Request Body**:
  ```json
  {
    "deviceId": "70321456",
    "command": "VolumeUp"
  }
  ```
  The body must be JSON. `pulseMs` and `topic`, fields of the old layer, are accepted and ignored.
- **Response `200 OK`**: `{"ok": true, "button": "VolumeUp"}` (the MQTT pulse topics of the old
  layer are gone, see 8.1).
- **Error `400`**: `{"ok": false, "error": "Missing command parameter"}` without `button` and
  `command`.

---

### 5.4 Raw Infrared
#### `POST /api/ir-raw`
Sends a raw infrared frame given as carrier and microsecond timings (what an IR receiver or
Home Assistant's `infrared` platform produces). Capability flag: `ir_raw`.
- **Request Body** (`Content-Type: application/json`, up to 2048 timings):
  ```json
  {"frequency": 38000, "timings": [9000, -4500, 560, -560, 560, -1690], "port": 1, "repeats": 1}
  ```
  - `frequency`: carrier in Hz, 20000 to 60000. Default 38000; `0` also means the default (the
    blaster has no unmodulated output).
  - `timings`: microseconds, 2 to 2048 values, each 1 to 65535 in absolute value. Either signed
    (positive mark, negative space, alternating) or all positive alternating mark/space starting
    with a mark. Mark/space pairs ending with the gap after the frame are the usual form; an odd
    count (ending with a mark) is accepted and the Hub adds 40 ms of silence after the last mark
    (not counted in `duration_ms`).
  - `port`: bitmask as `/api/ir-send` (`1` front blaster, `2` jack 1, `4` jack 2, `7` all). Default 7.
  - `repeats`: 1 to 10, default 1. Written into the code; the Hub's IR player sends the frame once.
- **Response `200 OK`**: `{"ok": true, "count": 6, "frequency": 38000, "duration_ms": 17}`
  (`frequency` = the carrier sent, `duration_ms` = sum of the timings: the frame that went out).
- **Error `400`**: `{"ok": false, "error": "<field>: ..."}` naming the offending field.
- **Error `409`**: `{"ok": false, "error": "busy"}` while another IR transmission holds the I2S
  blaster (the same lock the orchestrator and `/api/ir-send` take).
- **Error `500`**: `{"ok": false, "error": "IR transmit failed"}`.
- Nothing of the frame is logged.

### 5.5 Infrared Capture Mode
#### `POST /api/ir-capture`
Turns the capture mode on or off. While it is on, a thread keeps the Hub's IR receiver open and
pushes one `ir_received` event (10.13b) per button press, to every WebSocket client and on MQTT
`<base>/ir/received` (8.1). It is what Home Assistant's infrared receiver uses to learn codes. An
event carries one frame of the press (the first complete one), not the whole press that
`POST /api/capture` (5.2a) keeps.
Capability flag: `ir_capture`. Admin only, like `POST /api/capture`.
- **Request Body**: `{"enabled": true}` or `{"enabled": false}`.
- **Response `200 OK`**: `{"ok": true, "ir_capture": true}`.
- **Error `400`**: `enabled` missing or not a boolean.
- **Error `503`**: no IR receiver, or it could not be set up.

Behaviour:
- One event per press: the first complete frame is decoded (5.2a keeps every frame), then nothing until the
  receiver has been dark for 150 ms, so a held button gives one event.
- Sends keep working while the mode is on (activity steps, `ir-send`, `ir-raw`): the receiver sees
  the Hub's own blasters, so what it reads during a send and 100 ms after it is dropped, and a
  press in that window is lost. A send also reprograms the shared I2S clock; the receiver sets
  its own clock again before it reads on.
- The mode does not refuse a learn (`POST /api/capture`, 5.2a): during a learn the receiver
  records the learned press for that request and sends no `ir_received` event for it; the mode
  stays reported on and pushes no `ir_capture` event. Presses before and after the learn are
  events as usual. Turning the mode on or off during a learn answers at once: off stops the
  receiver when the learn ends, on keeps the receiver the learn started.
- The sensor is short-range: the remote about 5 to 8 cm above the Hub's upper side.
- If the receiver stops delivering data (seen once on a Hub), the mode reports it in
  `GET /api/status` (`ir_capture_error`) and reopens the receiver every 5 s; a reboot clears it.
- The mode is off at every start and is not stored.
- Every change of the state (on, off, `ir_capture_error` set or cleared) is pushed as an
  `ir_capture` event (10.13c) to WebSocket clients, and the retained MQTT `<base>/hub` is
  published again with it, whoever made the change (REST, WebSocket, MQTT).

### 5.2b Infrared from a Screen Remote ("RF remote")
A Harmony Elite or Ultimate running Harmony-NG on Linux 6.18 can send IR from its own emitter
and learn codes with its IR receiver (`ir_tx`, `ir_rx` in `GET /api/rf/status` per remote).

- **Output.** Bit `0x80` (128) of a device's `controlPort` or a command's `port` is the
  "RF remote" output: such a command goes out from a screen remote. It can be on with the Hub's
  outputs (bits 0 to 6) or alone. Codes sent as they are (`POST /api/pronto-blast`, raw codes)
  take only the Hub's outputs. When a key of a remote that holds the command is pressed, that
  remote sends it at once; otherwise (an activity step, the app, the API) the Hub asks the remote
  that started the running activity, else the one heard last. A command bound only to
  "RF remote" fails with `504` "Remote not reachable" when no remote sent it.
- `hub_rf` (port 8092, loopback) has `POST /api/rf/ir-play` for this:
  `{"deviceId":"12","command":"VolumeUp","commandId":"","action":"tap|press|release","slot":0,"toggle":-1}`
  (`slot` 0: as above). `200 {"ok":true,"slot":2}`; `404` `not_remote_ir` / `no_remote` (also when
  the remote does not hold the present list of commands yet), `504` `unreachable`, `502` `failed`,
  `409` `busy`.

#### `GET /api/ir-learned` (admin)
Codes learned on a screen remote (Settings > System > Learn infrared), newest first, at most 20
(`/data/harmony/learned_ir.json`):
```json
{"ok": true, "codes": [{"id": "l19b4c2f1a20", "slot": 2, "learnedAt": 1766400000, "code": "F9470P0156S00ABP0015S..."}]}
```
Save one to a device with `POST /api/command-save` (as its `raw`). The event `ir_learned`
(`{"id","slot"}`, WebSocket and MQTT `ir/learned`) says a new one came in.

#### `DELETE /api/ir-learned/<id>` (admin)
Takes one code out. `404` when there is none with this id.

`POST /api/ir-learned` is `hub_rf`'s (loopback only): `{"slot":2,"code":"F..."}`.

## 6. Bluetooth Stack & HID

### 6.1 Bluetooth Status
#### `GET /api/bt-status`
Returns `hub_btstack`'s status (`/tmp/hub_btstack_status.json`) with four fields `hub_daemon` adds:
`ok`, `running` (the `hub_btstack` process is alive), `connected` (any host connected) and
`pairing` (pairing mode on). `hosts` lists every known host (paired, or only named in
`devices.json`) with its address (`addr`), name, `connected`, `paired` (whether a link key is
stored for it), `cid`, `profile` (what it paired the Hub as: `keyboard`, or `ps3` for the
BD Remote Control, section 6.2) and `pages` (the HID pages a `keyboard` host gets, of
`keyboard`, `media`, `mouse`; empty for `ps3`); `host` is the host keys go to. `pin` is legacy PIN pairing
(section 6.2a): `state` `none`, `required` (the host `addr`/`name` refused PIN 0000 or the code
entered for it: pair it again from the host) or `waiting` (its PIN request is held for the code it
shows). `reason` says why the state is `required`: `default_refused` (it refused 0000) or
`wrong_pin` (it refused the code entered); `null` otherwise (also when the 25 s ran out or the
held host dropped the link). `target` and `remote` are the
Bluetooth LE remote, not a host; `state` is that link's state. `classic_input` is present only when a
Classic Bluetooth HID remote input is registered or being paired:
`{"scoped_mapping": true, "addr": "AA:BB:CC:DD:EE:FF", "connected": false, "pairing": false}`
(see 6.2b). `hub_btstack` writes the file in
`update_status()` through `bt_status_json.c`; the tests and fixtures use the same writer
(`tests/bt_status_sample.c`).
- **Response `200 OK`**:
  ```json
  {
    "backend": "btstack",
    "pid": 1234,
    "state": "connecting",
    "target": "11:22:33:44:55:66",
    "last_button": "",
    "last_seen": 0,
    "remote": {"connected": true, "addr": "11:22:33:44:55:66"},
    "host": {"connected": true, "addr": "AA:BB:CC:DD:EE:FF", "name": "Media Player", "pairing": false},
    "pin": {"state": "none", "addr": "", "name": "", "reason": null},
    "hosts": [
      {"addr": "AA:BB:CC:DD:EE:01", "name": "Television", "connected": false, "paired": true, "cid": 2, "profile": "keyboard", "pages": ["media"], "paired_pages": ["media"]},
      {"addr": "AA:BB:CC:DD:EE:FF", "name": "Media Player", "connected": true, "paired": true, "cid": 6, "profile": "keyboard", "pages": ["keyboard", "media"], "paired_pages": ["keyboard", "media", "mouse"]}
    ],
    "ok": true,
    "running": true,
    "connected": true,
    "pairing": false
  }
  ```
  Without a status file (`hub_btstack` not started): `{"ok": true, "running": false, "state": "stopped", "connected": false, "pairing": false, "hosts": []}`.

### 6.2 Host Pairing Mode
#### `POST /api/bt-pairing`
Puts hub HID keyboard emulator into pairing/discoverable mode for target device.
- **Request Body**:
  ```json
  {
    "enable": true,
    "name": "Harmony Keyboard",
    "deviceId": "70321456",
    "profile": "keyboard",
    "pages": ["keyboard", "media", "mouse"]
  }
  ```
  - `deviceId` (read from `targetDev` first, when the body has it): the device the new host is
    linked to. Required to turn pairing mode on.
  - `name` (default `Harmony Keyboard`): the name the Hub shows to the host.
  - `profile` (default `keyboard`): what the Hub pairs as. `keyboard` is the keyboard, consumer
    keys and mouse (Android TV, Fire TV, Apple TV, PC). `ps3` is Sony's BD Remote Control for a
    PlayStation 3 (Settings > Accessory Settings > Manage Bluetooth Devices > Register New Device),
    as the stock firmware's `ps3` type did: name `BD Remote Control`, class of device 0x00050C,
    the remote's HID SDP record and report descriptor (the stock `hal` record's values); the
    Device ID record is Sony's 054C:0306 (the real remote's; the stock `hal` kept its Logitech
    one). `name` is not shown then. The host keeps the profile it paired with
    (`/data/harmony/bt_host_profiles`, `hosts[].profile`, in the config bundle); keys
    for a `ps3` host become BD Remote reports (see BLUETOOTH_HID_CODES.md). `ps3` is for a
    PlayStation 3 only: a PlayStation 5 pairs with it (Secure Simple Pairing, no PIN request) but
    drops every BD Remote report.
  - `pages` (default every page; `keyboard` profile only): the HID pages the host gets, of
    `keyboard` (report ID 1), `media` (consumer control: D-pad, volume, playback, ID 2) and
    `mouse` (ID 3). The Hub's SDP record, class of device (keyboard, pointing device, or remote
    control for `media` alone) and reports follow them. Example: `["media"]` for a TV that hides
    its on-screen keyboard while a keyboard is connected. A key for a page the host lacks is sent
    as the other page's key of the same meaning (arrows, Enter, Escape/Back, volume, mute), else
    dropped (the first drop per host is logged at the normal level); mouse reports and raw reports
    of a page the host does not get are dropped. The host keeps the pages it paired with
    (`hosts[].paired_pages`, the report IDs of its descriptor) and the pages switched on
    (`hosts[].pages`, within those), in `/data/harmony/bt_host_profiles`; `POST /api/bt-connect`
    changes the pages switched on.
  - Turning pairing mode on disconnects the connected hosts (their link keys are kept). It ends by
    itself after 180 s, or with `"enable": false`.
- **Response `200 OK`**: `{"ok": true, "pairing": true, "profile": "keyboard", "pages": ["keyboard", "media"]}`
  (`pages` for the `keyboard` profile, in the shape of the request and of `hosts[].pages`)
- **Error `400`**: `"enable": true` without a target device
  (`"Target device is required for Bluetooth pairing"`), a `profile` other than `keyboard`
  and `ps3`, or `pages` that is not a non-empty array of `keyboard`, `media`, `mouse`.

### 6.2a Pairing PIN
#### `POST /api/bt-pairing-pin`
The code a host shows while it pairs the Hub with legacy PIN pairing (a PlayStation 3 registering
a keyboard, older PCs and set-top boxes). Hosts with Secure Simple Pairing (Android TV, current
PCs) never ask for a PIN. Admin only.

`hub_btstack` answers a host's first PIN request with `0000` at once, so hosts that take it pair
as before. A host that drops the link after `0000` without a link key refused it:
`GET /api/bt-status` shows `pin.state` `required` for it, and pairing mode starts its 180 s again.
Start the pairing again on the host: its next PIN request is held (`pin.state` `waiting`) until
this route sends the code, cancels, or 25 s pass (then the request is rejected and the state is
`required` again; also when the host drops the link while it waits, or after a wrong code). Hosts that refused `0000`
are remembered until `hub_btstack` restarts, so pairing them again asks for the code at the first
try; a cancelled entry and Forget clear that (pairing mode ending while a request is held does
not). A second host's PIN request replaces a held one, which is then rejected. Each refusal gives
pairing mode 180 s again, but it ends at the latest 360 s after it was turned on; a held request
keeps it on until its 25 s are over (at most 30 s past the 360 s). If the host shows no code,
send `0000`.
- **Request Body**: `{"pin": "842631"}` (a string of 1 to 16 digits; the Enter a host asks for is
  only the keyboard's way to end the entry), or `{"cancel": true}`
- **Response `200 OK`**: `{"ok": true, "cancelled": false}`: handed to `hub_btstack`, not yet
  accepted by the host (`GET /api/bt-status` shows the outcome: the host in `hosts[]` with
  `paired: true`, or `pin.state` `required` again)
- **Errors**: `400` for a PIN that is not 1 to 16 digits (a JSON number is refused: it loses
  leading zeros); `409` for a PIN while `pin.state` is not `waiting` (a cancel is always taken);
  `503` while `hub_btstack` is not running; `500` when `hub_btstack` did not take the command.

### 6.2b Classic HID Remote as an input
#### `POST /api/bt-classic-input`

Registers a Classic Bluetooth HID remote control to the Hub as an input, or forgets it. Pairing needs
a running remote input plugin whose `remote_definition.transport` is `classic-hid-input-v1` (such as
`ps3-bd-remote` from the official plugin catalog, `docs/PLUGINS.md`); with none installed, stopped,
or disabled, pairing returns `409`. Forgetting remains available. One such plugin holds the Hub's
Classic HID input channel at a time; another waits and starts when the holder stops. Pairing
parameters (Class of Device, inquiry mode `limited`/`general`, and optional legacy PIN) come from
the active plugin's `remote_definition.pairing`.

Keys go through the Bluetooth remote map (`POST /api/remote-mapping-save`). A `classic:<button>`
entry takes priority over the shared `<button>` entry (matching `classic_input.scoped_mapping` in
`GET /api/bt-status`). Button names come from the active plugin's manifest, not the Hub (for
example, the `ps3-bd-remote` manifest maps `0x5d` to `back` and `0x0e` to `return`). Admin only,
like `/api/bt-pairing`.

- **Request Body**: `{"action": "pair"}` (runs an inquiry for a matching Classic HID remote in pairing mode for about 10 s, answers any legacy PIN configured in the plugin's `pairing` metadata, and connects) or `{"action": "forget"}`
- **Response `200 OK`**: `{"ok": true, "action": "pair"|"forget", "message": "..."}`. Which keys to hold on the remote is the plugin's `remote_definition.pairing_hint`.
- **Errors**: `400` invalid `action`; `409` no running `classic-hid-input-v1` remote input plugin (on `pair`); `503` Bluetooth is off; `500` could not reach `hub_btstack`

### 6.2c Classic HID Remote passed through to a compatible output device

The Hub also speaks the BD Remote protocol the other way: paired with a PlayStation 3 as Sony's
BD Remote Control (`POST /api/bt-pairing` with `"profile": "ps3"`), a device command whose code is
`PS3:<hex>` goes to the console as that key, held while the key is held. The `ps3` output plugin
(`docs/PLUGINS.md` "Output plugins") defines such a device with every BD remote key.

A remote whose input plugin declares `"code_space": "ps3-bd"` sends those same key codes, so an
activity can pass it straight through: a binding `"classic:*"` in the remote map

```json
{"activities": {"4": {"classic:*": {"action": "passthrough", "deviceId": "12"}}}}
```

sends each Classic HID remote key that has no `classic:<button>` binding of its own to device `12`
as its own code: press, hold and release go to `POST /api/ir-send` with `"keyCode": "PS3:<code>"`
instead of a command name. Like `classic:<button>`, `classic:*` in activity `-1` is the default for
every activity; an activity's own wins. A key the input plugin does not name, or a code the device
has no command for (`404`), sends nothing. With an input plugin that does not declare
`"code_space": "ps3-bd"`, `classic:*` does nothing: its keys use the shared `<button>` entries.
The BLE remote is not affected.

### 6.3 Connect Host
#### `POST /api/bt-connect`
Connects to a paired Bluetooth host MAC address. Without `bdaddr`: the default host (the host
keys go to: the one of the current activity's Bluetooth device, else the pinned host, which is the
host paired last).
- **Request Body**: `{"bdaddr": "AA:BB:CC:DD:EE:FF", "pages": ["keyboard", "media"]}`
  - `pages` (optional, needs `bdaddr` of a host the Hub knows or has a link key for): the HID pages
    this `keyboard` host gets from now on (see `POST /api/bt-pairing`), saved for it; ignored for
    a `ps3` host. Only pages of the record the host paired with (`hosts[].paired_pages`) are taken:
    its descriptor has no report ID for another page, so adding one needs a new pairing (forget the
    Hub on the host and pair again; `hub_btstack` logs the pages it left out). The Hub sends only
    reports of these pages at once, translating the other page's keys. While it connects to the host
    it serves the record the host paired with (for a host that reads it again), and the keyboard
    with every page again once the attempt is over.
- **Response `200 OK`**: `{"ok": true}`
- **Errors**: `400` when `bdaddr` is given and is not `XX:XX:XX:XX:XX:XX` (the same holds for
  `POST /api/bt-disconnect`, `POST /api/bt-link-device` and `POST /api/remote-pair`), or `pages`
  without `bdaddr` or not a non-empty array of `keyboard`, `media`, `mouse`.

### 6.4 Disconnect Host
#### `POST /api/bt-disconnect`
Disconnects active Bluetooth host link. Without `bdaddr`: every connected host.
- **Request Body**: `{"bdaddr": "AA:BB:CC:DD:EE:FF"}`
- **Response `200 OK`**: `{"ok": true}`

### 6.5 Link Device to BT Address
#### `POST /api/bt-link-device`
Associates a logical device ID with a paired Bluetooth MAC address. An empty or missing `bdaddr` removes the device's link. `id` is accepted for `deviceId`.
- **Request Body**:
  ```json
  {
    "deviceId": "70321456",
    "bdaddr": "AA:BB:CC:DD:EE:FF"
  }
  ```
- **Response `200 OK`**: `{"ok": true}`
- **Errors**: `400` without `deviceId` or with a `bdaddr` that is not an address; `404` when there
  is no device with that id; `500` when `devices.json` could not be saved; `413` when it would grow
  to 1,000,000 bytes or more (3.6). (Older builds answered
  `200`: `{"ok": false}` without a device id or for an unknown device, `{"ok": true}` after a failed
  save.)

`hub_daemon` is the only writer of `devices.json`. When a new pairing links a device, `hub_btstack`
sends this request on loopback; when `hub_daemon` does not answer, or answers anything but `200`,
`400`, `404` or `413` (restarting, busy, the save failed), `hub_btstack` keeps the link and sends it again
after 1 s, then with a pause that doubles up to 60 s, until it is saved. It never writes the file
itself. Only a `404`, `400` or `413` (the file would be too large: no retry can fit) drops the link, and three `200 {"ok": false}` answers (an older
`hub_daemon`'s "no such device"). A newer link of the same device waits for the answer to the older
one (or its 3 s timeout), so that the older address is not applied after it.

### 6.5a Forget Host
#### `POST /api/bt-forget-host`
Removes a paired Bluetooth host for good (a TV or box that was sold, or a device that paired by
mistake). Admin only.
- **Request Body**: `{"addr": "AA:BB:CC:DD:EE:FF"}` (`bdaddr` is accepted too)
- **Response `200 OK`**:
  ```json
  {"ok": true, "addr": "AA:BB:CC:DD:EE:FF", "devices_cleared": 1, "default_host_cleared": true}
  ```
- **Errors**: `400` when `addr` is not `XX:XX:XX:XX:XX:XX` or is `00:00:00:00:00:00`; `403` for a
  user account; `503` when `hub_btstack` is not running (Bluetooth off): nothing is changed, since
  the link key lives there; `500` when `devices.json` could not be saved, or when `hub_btstack` did
  not take the command (the devices are cleared but the link key is kept: send the request again).

In order: every device linked to the host loses its `bdaddr` (or legacy `btHost`) in
`devices.json` (`devices_cleared` counts them), `bthid_host_target` is removed when it names the
host (`default_host_cleared`), then the running `hub_btstack` gets `host_forget <addr>` and, right
after the answer, drops the host's link key, closes its HID channels and its link, removes it from
the host list, stops reconnecting to it (also when a connection to it was being set up), drops a
key kept for it and a device link waiting for it, and removes `bthid_host_target` too if a
connection wrote it again in between.

The devices that were linked to the host have no host of their own any more: their keys go to the
default host (`bthid_host_target`, the last host paired) when there is one, and that can be another
TV or box. Link them to another host (`POST /api/bt-link-device`) or pair them again. If the forgotten
host was itself the default host, their keys are dropped until a host connects; that host then
becomes the default.

Afterwards the host can only come back through a new pairing (pairing mode); outside pairing mode
its pairing requests are refused. Remove the Hub ("Harmony Keyboard") from the host's own Bluetooth
list too: the host keeps its key and keeps trying to connect, and a later pairing can fail until it
is removed there.

### 6.6 Bluetooth Remote (B25) Status & Pairing
#### `GET /api/remote-status` or `GET /api/remote-pair-status`
Returns status of connected Bluetooth BLE remote (e.g. Homatics B25).

> [!NOTE]
> **Sleeping BLE Remotes & First Button Press**:
> When a BLE remote (such as the Homatics B25) enters low-power sleep mode, the first button press wakes up the remote's radio rather than transmitting a keycode. On the Homatics B25, this initial wake press drops the command and flashes the red indicator light. The second button press will register and execute normally once the BLE remote finishes reconnecting to the Harmony Hub.

- **Response `200 OK`**: `hub_btstack`'s status object (the one of 6.1: `state`, `target`, `remote`,
  `host`, `hosts`, ...; only `{"state": "idle"}` when there is no status file) with these fields
  added: `ok`, `running` (the `hub_btstack` process is alive), `bdaddr` (the pinned remote, when
  there is one) and, during and after a scan, `scanning` and `devices`, the remotes the scan found:
  ```json
  {
    "state": "scanning",
    "ok": true,
    "running": true,
    "scanning": true,
    "devices": [
      {"addr": "11:22:33:44:55:66", "bdaddr": "11:22:33:44:55:66", "name": "B25", "rssi": -58, "pairing": true}
    ]
  }
  ```

#### `POST /api/remote-scan`
Initiates Bluetooth scan for nearby BLE remotes. The scan lasts 8 s; read its results with
`GET /api/remote-status` (`scanning`, `devices`).
- **Response `200 OK`**: `{"ok": true, "state": "scanning", "message": "Bluetooth remote scan started"}`

#### `POST /api/remote-scan-stop`
Stops a running BLE remote scan. Reply `{"ok": true, "state": "idle", "message": "Bluetooth remote scan stopped"}`.

#### `POST /api/remote-pair`
Pairs with target BLE remote MAC address.
- **Request Body**: `{"bdaddr": "11:22:33:44:55:66"}`
- **Response `200 OK`**: `{"ok": true, "message": "Pair command issued to BTstack"}`. The answer is
  the same without `bdaddr`; nothing is done then. The address is also written into
  `bt_remote_map.json` (compact), unless the map would then reach 262144 bytes, the size the Hub
  reads (6.7): the map is kept as it was then, and `hub_btstack` keeps the address in its own file.

The Hub connects only to the remote paired this way (the scan lists the remotes in range, the pair
request pins one). With no remote pinned it does not scan and does not connect to any BLE device on
its own; older builds bonded with any discoverable BLE HID device in range.

The pair request also opens a pairing window of 120 s for that address. A new LE pairing (bonding)
is accepted only inside it; outside it the Hub declines every pairing request, also from a device
that advertises with the pinned remote's address. When the pinned remote reconnects without a key
for this Hub (it was reset or paired elsewhere), the stored bond is kept and the link is closed:
pair the remote again with this request. Remote buttons count only on an encrypted link.

#### `POST /api/remote-unpair`
Forgets the pinned BLE remote: removes its address from `bt_remote_map.json`, and `hub_btstack`
disconnects it, deletes its target file, its LE bond and its stored HOGD record, then stays idle.
The Classic Bluetooth hosts (link keys, `devices.json`) are not touched.
- **Response `200 OK`**: `{"ok": true, "state": "standby", "map_cleared": true, "message": "Bluetooth remote forgotten"}` (`map_cleared` false when the map named no remote, or could not be written: also when, printed
  compact, it would reach 262144 bytes)

### 6.7 Remote Key Mappings
#### `GET /api/remote-mapping`
Returns physical key bindings for BLE remote: the stored `bt_remote_map.json`. Without a map file
the answer is `{"ok": true, "remote": {"name": "Homatics B25", "bdaddr": ""}, "activities": {}}`.
A stored map of 262144 bytes or more answers `500` with `{"ok": false, "error": "..."}`, not that empty map: `hub_btstack` does not load it either, and an editor must not save over it.

#### `POST /api/remote-mapping-save`
Saves BLE remote button mapping JSON. The body is stored as the file itself, so it must be one JSON object of less than 262144 bytes (256 KB, what the readers load): `400` otherwise, `413` when larger; the stored mapping is then kept. A binding of a Home Assistant `slider` or `select` command carries its fixed `value` (12.4 "Fixed values in bindings"); a value the command does not take answers `400` "value out of range: <binding> (device <id>, command <name>)", naming the binding (`activities.-1.Up`). A `select` option the current catalog does not offer is saved when a catalog could offer it (12.4). A slider's binding may carry `by` instead (12.4 "Steps"); a wrong one answers `400` "by out of range", as above. A binding without a value is saved.
- **Response `200 OK`**: `{"ok": true}`; `500` when the file could not be written.

#### The map
An optional `"keyboard": {"source": "11:22:33:44:55:66", "targets": {"4001": "3001"}}`
selects typing for the paired BLE input with that address. Each entry maps a running
activity ID to one device ID in its `deviceIds`. The device must have a Bluetooth
address and a connected host with the keyboard page enabled. There is no default
target or fallback to mapped keys for this input. Omit `keyboard` to return to
button mappings. See [setup and limitations](../README.md#type-with-a-ble-keyboard).

`activities` holds each activity's keys by activity id, with `-1` for no activity running: a key an
activity does not bind is looked up there.

A BLE remote or keyboard button is named by its Consumer usage: the names `parse_button()` in
`bt_remote.c` gives (`home`, `back`, `select`, `vol_up`, ...), or `consumer_0x00ab` (four lower-case
hex digits) for a usage it has no name for. A binding saved under one name also answers to the
other (a usage that later gets a name keeps its maps saved as `consumer_0xXXXX`).

**Key layers.** The map may hold `layers` beside `activities`, with the bindings and the rules of an
RF slot's mapping (7.6): `layers` → `<activity id>` is the activity's own layer, `layers` →
`<name>` a named one, and a key bound as `layer_toggle` turns a layer on and off. `"layer"` in the
toggle names a layer; without it the key turns off whichever is on, or the activity's own on. A key
bound to `{}`, `null` or `{"action": "none"}` in a layer sends nothing.
- Without `layerSlot` the layer is the remote's own. `hub_btstack` keeps it in memory, so it needs
  neither an RF remote nor `hub_rf`. It goes off when an activity switch begins, does not come on
  during one, and is off after `hub_btstack` restarts. No API call sets it.
- `"layerSlot": 1` to `6` shares the layer of that RF slot, which `hub_rf` keeps: a toggle on either
  remote, or `POST /api/rf/layer` (7.6), turns it over for both, and each remote has its own keys in
  it. A named layer must also be in the slot's mapping, as `hub_rf` turns on no other. A key reads
  the layer from `/tmp/rf_layers`, which `hub_rf` writes when it starts and at every change (7.6),
  and makes no request: only a toggle asks `hub_rf`, to turn the layer over. While `hub_rf` has
  written no file, the keys are the activity's and a toggle sends nothing; a toggle also sends
  nothing when `hub_rf` does not answer. `hub_rf` removes the file when it stops; when it died with a
  layer on in the file, the first toggle finds it gone and the keys are the activity's from then on,
  until `hub_rf` writes again. When `hub_rf` is busy and answers after more than 400 ms,
  the toggle's `on` or `off` is sent once the file shows the layer turned (as one tap, up to 5 s
  later), and not when `hub_rf` then refuses.
- The app's Bluetooth remote page shares by itself: on a save it sets `layerSlot` to a paired RF
  remote's slot (the one chosen when there are more, else the first) and adds to that slot's mapping,
  with no keys, the named layers this map has and it lacks. With no RF remote paired it leaves
  `layerSlot` out.
```json
{
  "remote": {"name": "Homatics B25", "bdaddr": "11:22:33:44:55:66"},
  "layerSlot": 2,
  "activities": {
    "1": {
      "up": {"action": "device_cmd", "deviceId": "2", "command": "DirectionUp"},
      "settings": {"action": "layer_toggle", "on": {"deviceId": "3", "command": "Green"}, "off": {"deviceId": "3", "command": "Blue"}}
    }
  },
  "layers": {
    "1": {"up": {"action": "device_cmd", "deviceId": "3", "command": "DirectionUp"}, "red": {}}
  }
}
```

**Its keys' commands** give the `device_command` event (section 14) with `origin` `bt_remote`. A key
bound to a command of a Bluetooth host goes out from `hub_btstack` itself, which reports it to
`hub_daemon` with its result (the `KEY` line of 6.9); any other goes over `POST /api/ir-send` (5.1).

### 6.8 Bluetooth Mouse
#### `POST /api/bt-mouse` or `POST /api/v1/bt/mouse`
Sends one mouse report to a Bluetooth host. Open to the `user` role (11.5).
- **Request Body**: `{"dx": 10, "dy": -5, "buttons": 0, "wheel": 0}` for a move, or
  `{"action": "click", "button": "left"}`.
  - `action`: `click`, `down` or `up` act on `button` (letters only, default `left`); `wheel`
    scrolls by `wheel`; anything else, or no `action`, is a move by `dx`, `dy` with the `buttons`
    bit mask and `wheel`.
  - `target`: the host's Bluetooth address (optional; the default host otherwise).
  - The WebSocket action `bt_mouse` (10.7a) does the same, but names this field `mouseAction`.
- **Response `200 OK`**: `{"ok": true}`; `{"ok": false}` when `hub_btstack` did not take the
  command (not running).
- **Error `400`**: `target` is not a Bluetooth address, or `button` is not a plain name.

### 6.9 Bluetooth replies and link events (roadmap 3.3)

`hub_daemon` hands each Bluetooth command to `hub_btstack` on the key pipe (`/tmp/bthid_input`):
a `TARGET <addr>` line, then the command line (`KBD_DOWN 51`, `CONSUMER 223`, `RELEASE`, ...).
`hub_btstack` now says whether the command really went out, and tells `hub_daemon` when a host's
link opens or closes. This is an internal protocol between the two programs; clients see it only
through `"wait"` (5.1), the log and the device state (13.2). A Hub with all of this announces
the capability `bt_ack` (1.2); a client that sends `"wait"` checks it first, since an older Hub
ignores the field and answers as without it.

**Request ids.** `hub_daemon` adds `req=<id>` to the `TARGET` line (`TARGET <addr> req=17`), an
integer from 1 that wraps. It does so only after it got a `HELLO` from the running `hub_btstack`
(below): an older `hub_btstack` sends none, so it gets the lines it always got. A line without
`req=` is handled exactly as before and gets no reply.

**Replies.** `hub_btstack` answers on `hub_daemon`'s datagram socket `/tmp/hub_daemon_bt.sock`,
one line per datagram:

| Line | Meaning |
|---|---|
| `ACK <id> <addr>` | the command's reports went to the Bluetooth controller on the open HID channel of host `<addr>` (for a tap and a text, see below). A command that sends no report but did its job (`connect_host`, a text queued behind earlier text) is `ACK <id> -`. |
| `NACK <id> <reason>` | it did not go out (reasons below) |

`ACK` is sent when the stack takes the command's last report, not when the line is read: a report
the stack refuses for a moment (its buffers are full) waits in the host's report queue and the
reply waits with it. Two commands send more later, from a timer, and the reply does not wait for
that: a tap (`KBD`, `CONSUMER`, `KEY`) is answered when its press went out (its release follows
40 ms later; when that release is lost the link has closed, and the host then releases the key
itself), and a `TEXT` when its first character went out. A text with no character that has a key
types nothing and is answered `NACK not_sent`.

A key that waits for a host's link to open (the wake key, sent 1.5 s after the link opens, never
once it is 10 s old) is answered when it goes out, or `NACK` when it is dropped: `no_link` when a
key for another host takes its place, or it goes stale, or the reconnect stops; `link_closed` when
the link closes again in its 1.5 s. Every request gets an answer: `hub_btstack` checks its
requests ten times a second, and answers one still waiting after 5 s `timeout`, and a kept key
`no_link` 12.5 s after its command, once it can no longer go out (10 s old, plus its 1.5 s, plus
1 s of margin).

| Reason | When |
|---|---|
| `no_host` | the `TARGET` address cannot be used (not an address, no host) |
| `no_link` | the host's link is down and the key was not kept for it, or a kept key was dropped (stale, replaced by a newer one, or the reconnect stopped) |
| `link_closed` | the link closed while the report waited in the queue, or before a kept key went out |
| `queue_full` | the host's report queue (16 reports) was full and the report was dropped for a newer one |
| `refused` | the stack refused a report that could not be queued |
| `not_sent` | the command produced nothing to send (an unknown key name; a text with no character its host takes, such as no character with a key, or only letters for a host without the keyboard page; a `TARGET` line with no command after it) |
| `timeout` | reports still waiting 5 s after the command; they may still go out later |
| `too_many` | 32 requests were waiting for their reports and a new one came: the one waiting longest is given up (its reports may still go out) |

**Keys of the Bluetooth remote (6.6)** that `hub_btstack` sends to a host itself get ids of their
own, with the highest bit set, which `hub_daemon` never uses. One line goes before the reply, and
none for a hold:

- `KEY <id> <press|release|tap>\t<device>\t<commandId>\t<command>\t<button>` (tabs between the
  fields, `commandId` may be empty), then the `ACK` or `NACK` of that id by the rules above;
- `KEY <id> none`: `hub_btstack` could not send it as a key and hands it to `POST /api/ir-send`
  instead; no reply follows.

An older `hub_daemon` ignores these lines.

**Link events.** On the same socket `hub_btstack` sends the link of each host when it changes:

- `LINK_UP <addr> <ms> <seq>`: the host's HID link opened at `<ms>`;
- `LINK_DOWN <addr> <end> <ms> <seq>`: it is down; `<end>` is how it ended, as `link_end` of the
  status file (13.2): `host`, `hub`, `timeout`, `failed`, or `none` before any event;
- `LINK_GONE <addr> <seq>`: the host left `hub_btstack`'s host table (forgotten, 6.5a);
- `HELLO <pid> <proto> <seq> <n> [<addr> <up|down> <end> <ms>]...`: `hub_btstack` started (with
  no hosts), or answers `link_sync`: its process id, the protocol version (1), the sequence
  number, and every host's link.

With more than one Bluetooth adapter (6.10) every `HELLO` and link event ends with
` inst=<id>`, the adapter of the `hub_btstack` that sent it; with one adapter the lines are as
above. An older `hub_daemon` ignores the extra word.

`<ms>` is `hub_btstack`'s monotonic clock in milliseconds, as `link_ms`. The events carry what
the status file carries, at the same moments. `<seq>` grows by one per event: a gap means a lost
datagram, and `hub_daemon` then asks for the whole state with the command `link_sync` on
`hub_btstack`'s command socket (`/tmp/hub_btstack.sock`). It sends `link_sync` at most once a
second (a gap seen sooner is asked for when the second is over), when it starts (a `hub_daemon`
restarted beside a running `hub_btstack` gets the links at once), every 5 s while no `HELLO`
came (one sent before `hub_daemon` listened), and every 30 s anyway (a lost last event shows no
gap). An older `hub_btstack` ignores the word. A `HELLO` with another process id ends every
request of the old process (no answer comes for them), and `hub_daemon` checks once a second that
the process of the last `HELLO` still runs: when it is gone, its links are unknown and no ids are
added until the next `HELLO` (`init.sh` restarts `hub_btstack` within seconds). Request ids start
from a different number in every `hub_daemon` run, and `hub_btstack` drops a request whose id
comes again, so a reply meant for the `hub_daemon` before never answers a new request.

Neither program waits for the other: `hub_btstack` sends without blocking and drops a datagram
that the socket cannot take at once (no `hub_daemon`, or an older one with no socket: keys go out
as before), and `hub_daemon` never waits for a reply on a key path. A full socket (a burst while
`hub_daemon`'s reader has not run) is logged by `hub_btstack` as `Replies to hub_daemon lost: its
socket is full (N since the last such line)`, at most every 10 s; `init.sh` raises
`net.unix.max_dgram_qlen` from 10 to 64 before the daemons start, so the socket holds about 43
short lines instead of 11. A lost link event is repaired by the sequence number (`link_sync`). A
lost `ACK` or `NACK` is not: the request stays pending, so a missing reply means "unknown", never
"not sent" (`"wait"` answers `202`; a caller that retries must allow for a key that did go out).

**What uses the replies today:**

- the log: a `press` or `tap` answered `NACK` is logged as `[!] Bluetooth key '<command>'
  (<device>) not sent: <text> (<reason>)`, at most one line every 5 s; the next line after that
  counts the keys not logged (`(and 3 more Bluetooth keys not sent since the last such line)`). A
  `NACK` of a `release` is not logged (when the link closed, the host released the key itself);
- `POST /api/ir-send` with `"wait": true` (5.1);
- the device state `bt_link` (13.2) follows the link events instead of the status file;
- the `device_command` event (section 14) of a Bluetooth command comes with its reply and says what
  it was (14.3). `hub_daemon` keeps a request for it 13 s at most (the 12.5 s of a kept key and a
  margin), then the event says that no reply came.

Keys from a remote (RF, the key channel, the BLE remote), the WebSocket and MQTT `send_command`,
activity steps and `"live": true` presses never wait for a reply: they run on paths that must not
stop, and the reply only reaches the log. The step that closes a Bluetooth host's link after its
power-off step stays in `hub_daemon`'s orchestrator, and the wake key keeps its 1.5 s: both
unchanged.

### 6.10 More than one Bluetooth adapter

A Hub or a Linux box can use more than one Bluetooth adapter at once: the Hub's own CSR chip and a
USB dongle, for example. One `hub_btstack` runs per adapter (an *instance*); each job goes to one
of them. `/data/harmony/config/bt_adapters.json` lists the adapters:

```json
{"adapters": [
   {"id": "default", "addr": "00:1A:7D:DA:71:13", "label": "Internal"},
   {"id": "usb1", "addr": "00:1B:DC:0F:AA:01", "hci": "hci1", "label": "CSR dongle"}],
 "roles": {"ble_remote": "default", "hid_host": "usb1", "page": "usb1", "adv": "default"}}
```

- `id`: 1 to 8 of `a-z` and `0-9`, unique, up to four adapters. One must be `default`: its
  instance keeps every file of a Hub with one adapter (link keys, default host, sockets), so the
  pairings made before the file existed stay with it.
- `addr`: the adapter's address, how `hub_btstack` finds its `hciN` (USB adapters do not always
  come up in the same order). `hci` (`"hciN"` or `N`) is used when `addr` is left out or no
  adapter has it, unless that `hciN` has another address. A named adapter that is not found is
  never opened on a guess: its `hub_btstack` exits (code 3) and is started again later.
  `BT_HCI_DEV` in the environment still wins over both.
  `default` alone may leave out both: it then takes the controller on the UART (the Hub's own
  CSR chip, which `btusb` may have numbered after a USB adapter that was plugged in at boot), else
  a controller no other adapter claims, else it waits as a missing adapter does; one adapter alone
  stays on `hci0`. The file and `GET` show no `hci` for it.
- `roles`: the adapter of each job. `ble_remote`: the Bluetooth LE remote (scan, pairing, its
  keys). `hid_host`: the Hub as the keyboard, mouse or PS3 remote of hosts. `page`: `bt_page`,
  waking a console with its controller's address (it needs a CSR, Broadcom, Cypress or Infineon
  chip). `adv`: `adv` and `adv_listen`. A role left out goes to `default`.
- A Bluetooth device in `config/devices.json` can name its own adapter with `"btAdapter": "<id>"`,
  and the remote in `bt_remote_map.json` with `"remote": {"btAdapter": "<id>"}`; it wins over the
  role. An id that is not an adapter is ignored. A host's link key belongs to the adapter it
  paired with: a host moved to another adapter is paired again.

No file, a file that is not valid (`hub_btstack` logs why) or a file with one adapter:
one `hub_btstack`, on `hci0`, exactly as before.

`hub_btstack --instance <id>` (or `BT_INSTANCE=<id>`) runs one adapter; without it, `default`.
`hub_btstack --list-instances` prints the configured ids, one per line. An instance other than
`default` keeps its own copy of each file: `-<id>` before the extension in `/tmp`
(`/tmp/hub_btstack-usb1.sock`, `/tmp/hub_btstack_status-usb1.json`, `/tmp/bthid_input-usb1`,
`/tmp/hub-btstack-usb1.log`) and `/data/harmony/bt/<id>/` for the files of `/data/harmony`
(`btstack_keys.tlv`, `bthid_host_target`, `bt_host_profiles`, `bt_remote_target`,
`bt_bd_addr.conf`). An instance only reconnects the hosts routed to it, and only the instance
with the BLE remote looks for it. With more than one adapter the status file (6.1) also has
`instance`, `hci`, `addr` (the controller's address), `manufacturer` (its company id, `-1` before
the controller is up) and `roles` (a list), and the replies say whose they are (6.9).

**Where hub_daemon sends each job.** With one adapter, everything goes to `default` as before.
With more:

| Job | Instance |
|-----|----------|
| a device's keys, text, mouse, scripts, `connect_host`/`disconnect_host`, its reconnect | the device's `btAdapter`, else `hid_host` |
| a key, text or mouse with a host address (`/api/bt-key`, `/api/bt-mouse`, `bt_key` command, `/api/bt-connect`) | the adapter of the device with that `bdaddr`, else `hid_host` |
| `POST /api/bt-pairing` (enable) | the `targetDev` device's adapter, else `hid_host`; the answer names it (`"adapter"`) |
| `POST /api/bt-pairing-pin` | the instance whose PIN request waits |
| BLE remote scan, pair, unpair, its status (6.6) | `ble_remote` |
| `POST /api/bt-classic-input` (6.2b) | `pair`: `hid_host`; `forget`: every instance |
| a device's `adv` command (BLE advertising) | the device's `btAdapter`, else `adv` |
| `pair_host_off`, `reload_map`, `stop_reconnect`, `disconnect_host` / `connect_host` without an address, `host_forget` | every instance |

Plugins keep sending `adv`, `adv_listen` and `bt_page` to `/tmp/hub_btstack.sock` (PLUGINS.md):
the `default` instance hands each one it does not have the role for to the instance that has it
(its log says so). `bt_reconnect.sh <target> [duration] [delay] [instance]` takes the instance as
its fourth argument.

`GET /api/bt-status` (6.1) and the `bt_status` event are every instance's status in one object:
the top level is the `hid_host` instance's (the first one with a status file when it has none),
`state`, `target`, `last_button`, `last_seen` and `remote` (the Bluetooth LE remote) are the
`ble_remote` instance's when it has a status file, `classic_input` is the one of the instance that
has a Classic HID input (a connected or pairing one first),
`hosts[]` holds the hosts of all of them, each with `"adapter": "<id>"` (a host paired with two
adapters is listed once), `pairing` is `true` while any instance pairs, `pin` is the one of an
instance waiting for a PIN, and `adapters[]` has, per configured adapter, `id`, `label`, `addr`
(configured), `running`, and from its status file `state`, `hci`, `local_addr` (the controller's
address), `manufacturer` and `roles`.

**GET `/api/bt/adapters`**: the configuration in use, every role named, and what the kernel has:

```json
{"ok": true, "multi": true, "configured": true,
 "adapters": [
   {"id": "default", "hci": "hci0", "label": "Internal", "roles": ["ble_remote", "adv"],
    "running": true, "state": "listening", "manufacturer": 10, "local_addr": "00:1A:7D:DA:71:13", "hci_in_use": 0},
   {"id": "usb1", "addr": "00:1B:DC:0F:AA:01", "label": "CSR dongle", "roles": ["hid_host", "page"], "running": false}],
 "roles": {"ble_remote": "default", "hid_host": "usb1", "page": "usb1", "adv": "default"},
 "present": [
   {"hci": "hci0", "addr": "00:1A:7D:DA:71:13", "bus": "uart", "up": true, "adapter": "default"},
   {"hci": "hci1", "addr": "00:1B:DC:0F:AA:01", "bus": "usb", "up": false, "adapter": "usb1"}]}
```

`configured`: the file exists. `running`, `state`, `manufacturer` (the controller's company id;
`page` needs 10 CSR, 15 Broadcom, 305 Cypress or 9 Infineon), `local_addr` and `hci_in_use` come
from each instance's status file. `present` lists every `hciN` (bus `usb`, `uart`, `sdio`, ...),
with the adapter it is (by address, else by `hci`) or `null`.

**POST `/api/bt/adapters`** (admin): the object of `bt_adapters.json` (`adapters`, `roles`). It is
checked as `hub_btstack` checks the file (`400` with the reason otherwise), saved normalized
(addresses in upper case, every role named) and answered as saved. hub_daemon routes by it at
once; each adapter's `hub_btstack` is started or stopped by the supervisor.

A backup (9) holds the link keys of the `default` instance only: hosts paired with another
adapter are paired again after a restore.

---

## 7. RF Subsystem & Physical Remotes (`/api/rf/*`, touchscreen remotes, Companion, Smart Control)

Requests starting with `/api/rf/*` are proxied to the native RF daemon `hub_rf` running on port 8092.
`hub_rf` answers every `/api/rf/...` request it does not know (another path, or another method than
the one listed here) with the RF status of 7.1 and `200`, not `404`, and does nothing else. Use the
method and path given in this section: a `POST /api/rf/sync`, for example, only returns the status.

Other `hub_rf` routes:
- `GET` or `POST /api/rf/pull-config?slot={1..6}`: asks the remote to send its settings back
  (`RF_MSG_CONFIG_PULL_REQ`). `{"status":"pull_requested","slot":1,"ok":true}`; `400` for a
  Companion slot, `409` during an RF OTA.
- `GET` or `POST /api/rf/log-level?level={0..3}`: `POST` sets `hub_rf`'s log level (the scale of
  1.7, a name is taken too) until it restarts, without saving it: hub_daemon saves the level
  (`log_level` action, 1.10). `GET`, or no `level`, only reports it. `{"log_level":1,"ok":true}`;
  a value that is no level answers `400` `{"log_level":<the unchanged level>,"ok":false}`.
- `GET` or `POST /api/rf/push-icon?id=<id>&type=<type>&slot={0..6}`: sends a custom icon to the
  remote (slot `0` or none: every paired remote). `id` and `type` are 1 to 19 characters of
  `A-Z a-z 0-9 _ -` (`400` otherwise; `type` defaults to `activity`). The transfer runs in the
  background: the answer is `202` `{"status":"icon_push_started","id":"<id>","slot":0,"ok":true}`
  at once, and `hub_rf` logs how many remotes took the icon. `409` during an RF OTA.

`409` `{"error":"RF OTA in progress","ok":false}` is the answer during an RF firmware update (7.5)
for pair, unpair, pull-config, sleep, send, push-icon, push-config, wake, and the `POST` of
remote-config and remote-direct-buttons. `GET /api/rf/sync` answers `200`
`{"status":"ota_in_progress","ok":true}` instead and sends nothing.

A request to `hub_rf` may be at most 4095 bytes, headers included: a longer one is answered `413`
(`"Request body too large"`), one whose body did not arrive whole `400`
(`"Request body incomplete"`). This bounds the `POST` of remote-config and remote-direct-buttons.

### 7.1 RF Subsystem Status
#### `GET /api/rf` or `GET /api/rf/status`
Returns CC2544 radio state, paired remote slots, model identification, screen capabilities, the pending configuration sync and the RF update state.
- **Response `200 OK`**:
  ```json
  {
    "running": true,
    "ok": true,
    "radio_ok": true,
    "fw_version": "v1.00",
    "paired": true,
    "rf_address": "A1B2C3D4",
    "hub_rf_address": "A1B2C3D4",
    "pairing_active": false,
    "sync_pending": false,
    "sync_pending_slot": 0,
    "sync_pending_diff": "Hub configuration changed. Push settings to sync.",
    "sync_pending_changes": [],
    "sync_pending_changes_omitted": 0,
    "hub_config_version": 34,
    "ota": { "in_progress": false, "slot": 0, "status": 0, "sent_bytes": 0, "total_bytes": 0,
             "sent_chunks": 0, "total_chunks": 0, "error": "", "image": "" },
    "slots": [
      {
        "slot": 1,
        "name": "Harmony Ultimate (Slot 1)",
        "model": "ultimate",
        "model_name": "Harmony Ultimate",
        "skin": 100,
        "equad_id": 16417,
        "has_screen": true,
        "gestures": true,
        "device_icons": true,
        "supports_ota": true,
        "active": true,
        "in_sync": true,
        "address": "12345678",
        "rf_address": "12345678",
        "sw_version": "2.4.2",
        "remote_id": "20140101120000-000002",
        "ota_sent": null,
        "ota_available": false,
        "needs_usb": false,
        "needs_kernel6": false,
        "config_version": 34,
        "battery": { "percent": 87, "charging": false, "voltage_mv": 3980, "reported_at": 1762387200, "restored": false },
        "link": { "frames_rx": 1520, "acked_sent": 412, "acked_ok": 398, "retries": 14, "naks": 9,
                  "key_events": 640, "key_events_lost": 3, "key_lost_press": 1, "key_lost_release": 0, "key_lost_other": 2,
                  "last_seen_s": 2 }
      },
      {
        "slot": 2,
        "name": "Harmony Companion (Slot 2)",
        "model": "companion",
        "model_name": "Harmony Companion",
        "skin": null,
        "equad_id": 16422,
        "has_screen": false,
        "gestures": false,
        "device_icons": false,
        "supports_ota": false,
        "active": true,
        "in_sync": true,
        "address": "87654321",
        "rf_address": "87654321",
        "sw_version": "N/A",
        "ota_sent": null,
        "ota_available": false,
        "needs_usb": false,
        "needs_kernel6": false,
        "config_version": 0,
        "battery": { "percent": 0, "charging": false, "voltage_mv": 0, "reported_at": null, "restored": false },
        "link": { "frames_rx": 310, "acked_sent": 0, "acked_ok": 0, "retries": 0, "naks": 0,
                  "key_events": 0, "key_events_lost": 0, "key_lost_press": 0, "key_lost_release": 0, "key_lost_other": 0,
                  "last_seen_s": 40 }
      }
    ]
  }
  ```
- Top level: `radio_ok` is `false` when the Hub's CC2544 radio has sent nothing since `hub_rf`
  started, 6 s after the start at the earliest: no remote can reach the Hub, while `running` and
  `ok` stay `true`. Seen after a short power cut; the Hub has to be unplugged for a minute, a
  restart does not help. `fw_version` is the radio's firmware (`"v0.00"` until it answers);
  `rf_address` and
  `hub_rf_address` are both the Hub's own RF address (`"None"` while not known, like a slot's
  `address` and `rf_address` without a remote); `paired`: at least one remote is paired;
  `pairing_active`: the pairing window (7.2) is open. There is no `state` or `connected` field
  here: those are only in the answer `hub_daemon` gives when `hub_rf` does not run (last point).
- `sync_pending`: the Hub's configuration changed and was not pushed to the remotes yet
  (`/api/rf/push-config`, 7.4); `sync_pending_slot` (`0` = every remote) and `sync_pending_diff`
  say for which slot and why. `hub_config_version` is the version of the Hub's configuration; a
  slot is `in_sync` when its remote reported the same number as `config_version` (always `true`
  for a Companion or Smart Control, which takes no configuration).
- `sync_pending_changes`: what differs from what the remotes received with their last push, for the
  client to put into words. One entry per thing, however often it was saved: a device changed back,
  or added and removed again, is not listed, and an import or a plugin's change lists what it changed.
  ```json
  [
    { "kind": "device", "action": "changed", "id": "12", "name": "Living room TV" },
    { "kind": "activity", "action": "added", "id": "38290111", "name": "Movie" },
    { "kind": "remote_settings", "action": "changed", "slot": 2, "fields": ["brightness", "theme"] },
    { "kind": "remote_buttons", "action": "changed", "slot": 1 },
    { "kind": "ha_device", "action": "removed", "id": "90", "name": "Lamp" }
  ]
  ```
  - `kind`: `device`, `activity`, `remote_settings`, `remote_buttons` (a slot's key map, screen
    buttons and favourites) or `ha_device` (a Home Assistant device, listed only while a paired
    remote takes them). A client ignores a kind it does not know. `action`: `added`, `changed` or
    `removed`; always `changed` for the two kinds of a slot.
  - `id` and `name` (the present name, the last one for a removed thing; cut to 64 bytes) for a
    device or an activity, `slot` for what concerns one remote. `fields`: the settings that differ,
    under their names in `GET /api/rf/remote-config` (7.4).
  - At most 20 entries and 2560 bytes; `sync_pending_changes_omitted` counts those left out.
  - An entry goes once a push that has it is done: for a slot's own entry, when that remote has the
    push; for the others, when the push reached every remote it was sent to. A remote asleep while
    another one is awake is left out of a push, as before, and asks for the configuration when it
    wakes: until then only its own entries stay, and `sync_pending` with them. A change of a device, an
    activity, a slot's buttons or its settings saved while a push runs stays listed, and
    `sync_pending` with it. That is not so for anything else a push carries (icons, plugins, Home
    Assistant pages): the end of a complete push clears `sync_pending`, also when such a change was
    saved while it ran.
  - The list can be empty while `sync_pending` is `true`: something was saved that changes nothing
    on a remote (a device's IP address), or `/api/sync` asked for a push. Both fields are left out
    while the Hub does not know what the remotes have: after the update to the first version with
    this list, if a push was already due, until that push. Older Hubs never send them.
- `ota`: the state of the RF firmware update, the same object as `GET /api/rf/ota-status` (7.5).
- The Hub has 6 remote slots (the CC2544 pipe table). Every slot is
  listed, in slot order, with every field; a slot without a remote has `"active": false`. `sw_version`: the remote software's version as it reported it (`"unknown"`
  before its first report, `"N/A"` for a remote without a screen). `ota_sent`: the full version
  the last RF update sent while the remote's three-field report matches its first three fields (a
  development build has a fourth, 2.4), else `null`. `ota_available`: the Hub's remote image is
  offered to this remote (newer; or another version when either side is a development build).
  `needs_usb`: the remote reports a version older than 2.4.0, which cannot install an RF update
  (its installer looks for `elite_ui`): it is not offered one and is updated once over USB
  (`remote/deploy_remote.py`); `false` while its version is unknown.
  `needs_kernel6`: the Hub's remote image is `v4-time64` and the remote does not report
  `RF_CAP_TIME64_KERNEL`: it is not offered an RF update until it is switched to Linux 6.18 over
  USB (`tools/install_remote_kernel6.py`), or—if already on 6.18 with an older `remote_ui`—updated
  once over USB (`remote/deploy_remote.py`); always `false` for a remote without a screen.
  `gestures`: the remote has the gesture screen (it reported `RF_CAP_GESTURES`,
  `docs/HARMONY_RF_PROTOCOL.md`), so the keys `SwipeUp`, `SwipeDown`, `SwipeLeft`, `SwipeRight`
  and `Tap` of an activity's key map reach the Hub from it; `false` for a remote with older
  software and for a remote without a screen.
  `device_icons`: the remote shows icons, Icon only and Confirm on device pages (it reported
  `RF_CAP9_DEVICE_ICONS` in `VERSION_REPORT` `payload[9]`, `docs/HARMONY_RF_PROTOCOL.md`); an
  older remote shows the labels only and sends an entry on its first tap. `false` for a remote
  without a screen.
- `slots[].link`: RF traffic with the remote since `hub_rf` started: protocol frames received, frames sent that wait for an ACK (resends included) and how many were ACKed, resends, sends the Hub's CC2544 refused (NAK), and seconds since the last frame from the remote (`-1` before the first).
- `slots[].link.key_*`: key frames of a touchscreen remote since `hub_rf` started. A key frame is sent once, with no acknowledgement and no resend; a remote that numbers its key frames (`docs/HARMONY_RF_PROTOCOL.md`, `RF_MSG_BUTTON_PRESS`) lets the Hub count the ones that did not arrive. `key_events`: key frames received that carry a number. `key_events_lost`: numbers missing between them. The lost ones are split by what the frames around the gap show: `key_lost_press` (a hold or release arrived for a key whose press was not seen: the key did nothing or started late), `key_lost_release` (a key frame arrived while the key before it was still down: that key stayed down), `key_lost_other` (holds, or nothing to tell them by); the three add up to `key_events_lost`. All stay `0` for a remote that does not number its key frames (older remote software, Companion, Smart Control). Each gap is also one line in the Hub log: `[!] RF key events lost: slot 1, 2 missing before #57 (release DirectionRight)`. Like the other link counters they are read on request: a change does not send an `rf_status` event.

- `slots[].model`: the product, a stable machine id: `ultimate`, `ultimate_one`, `ultimate_home`,
  `elite`, `950`, `pro_2400`, `touch` (a touchscreen remote with a skin id the stock table does not list),
  `companion`, `smart_control`, or `unknown`. A touchscreen remote (EquadID `0x4021`, the
  "Juniper" family) is identified by the skin id it reports and is `unknown` until it does
  (older harmony-ng remotes do not report one); Smart Control and Companion are identified by
  their EquadID. Never guessed from traffic.
- `slots[].model_name`: the product name as the stock remote UI shows it ("Harmony Ultimate",
  "Harmony Ultimate One", "Harmony Ultimate Home", "Harmony Elite", "Harmony 950",
  "Harmony Pro 2400 Remote", "Harmony Touch", "Harmony Companion", "Harmony Smart Control"), `null` while unknown.
  `slots[].name` is `"<model_name> (Slot N)"`; while the model is unknown,
  `"<the CC2544's slot name> (Slot N)"`, or `"Harmony Remote (Slot N)"` when the radio has no name
  for the slot.
- `slots[].battery`: the remote's last battery report: `percent`, `charging`, `voltage_mv` (one
  cell), `reported_at` (Unix time of that report; `null` before the first one, and while the Hub's
  clock was not set yet, until it is) and `restored` (`true` when `hub_rf` read the value back from
  `/tmp` at its start and the remote has not reported since). The last report per slot
  is kept in RAM (`/tmp/hub_rf_battery_slot<N>.json`, never on flash), so a restart of `hub_rf`
  shows it at once; after a reboot the block stays at its placeholder (`percent` 0, `voltage_mv` 0,
  `reported_at` `null`) until the remote reports, which it does right after its link to the Hub
  comes up, every 5 minutes while awake, on a charging change and, with its screen on, when the
  percentage moved by 2 points or more (at most once a minute). The age of a value is now minus
  `reported_at`. A new report is a change (one `rf_status` event per report); a voltage change
  alone is not.
- `slots[].skin`: the skin id the remote reported (an integer, `null` when not reported).
- `slots[].equad_id`: the EquadID the Hub's CC2544 reports for the slot (an integer: 16417 =
  `0x4021` touchscreen remotes, 16414 = `0x401E` Smart Control, 16422 / 16423 = `0x4026` /
  `0x4027` Companion; `null` when not known). See `HARMONY_RF_PROTOCOL.md` 4.3.
  The same slot objects are in the WebSocket `rf_status` event and snapshot (10.12, 10.14) and
  in the MQTT topic `<base>/rf` (8.1).
- `slots[].remote_id`: the remote's factory unit id (its `mfg` partition, `RF_MSG_UNIT_ID`),
  present once the remote reported it since pairing. The identifier for the remote's device in
  integrations; the slot number is only an attribute. Cleared on unpair.
- When `hub_rf` does not run, `hub_daemon` answers every `/api/rf/...` request itself (any path,
  any method, a pair or a wake request too) with `200` and this object, so check `running` before
  trusting an answer:
  ```json
  {"ok": true, "running": false, "state": "stopped", "connected": false, "pairing_active": false,
   "paired": false, "rf_address": "None", "hub_rf_address": "None",
   "slots": [{"slot": 1, "active": false, "address": "None", "rf_address": "None"},
             ... slots 2 to 6 the same]}
  ```

#### `POST /api/rf/status-changed` (internal)
`hub_rf` posts the object above to this endpoint whenever it changed (once a second at most; the
`link` counters and `battery.voltage_mv` are not changes). The daemon turns it into an `rf_status`
WebSocket event (10.12). Accepted from loopback only (`403` otherwise); the body must be the status
object (`400` otherwise). Reply: `{"ok": true, "changed": true|false}`.

### 7.2 RF Pairing
#### `GET /api/rf/pair?slot={1..6}` or `POST /api/rf/pair`
Opens the Hub's pairing window for Harmony touchscreen remotes (Elite, Ultimate), Harmony Companion, or Harmony Smart Control remotes. The window closes by itself after 30 s (or with `stop-pair`).
- **`slot` 1 to 6**: the remote that pairs goes to that slot. The CC2544 puts a new remote on a
  radio pipe of its own choice; `hub_rf` then gives that pipe the chosen slot, and the slot that
  pipe had takes the chosen slot's empty pipe. Maps, settings, the API and the logs use the slot;
  only the radio frames name the pipe. The table is kept in `/data/harmony/rf_slot_map.txt` (the
  pipe of slots 1 to 6, `1 2 3 4 5 6` until a pairing changes it; a broken file counts as that).
  The pipe-table reply after the pairing decides: the pipe that holds a remote now and held none
  when the window opened goes to the slot. A second request while the window is open changes the
  slot; a cancel or a timeout drops the choice. The choice holds for 45 s, or 15 s after the
  radio reports the pairing. A Hub that goes back to an older firmware ignores
  `rf_slot_map.txt`: such a remote then shows up in the slot of its pipe. The slot table is part
  of the backup bundle (`rf_slot_map`).
- **Slots 3 to 6 after the update to six slots**: the Hub now reads the whole pipe table, so a
  remote paired by an earlier owner, or a replaced Companion, shows up there. Unpair what you do
  not know. A config push goes to a touchscreen remote (in any slot) only once it has sent a
  frame since `hub_rf` started; one that has not stays pending and gets the push with its first
  frame.
- **Without `slot`** (or `0` / `all`): the remote takes the slot of the pipe the radio picks. The
  Hub's pairing button pairs into the lowest slot without a remote.
- **Response `200 OK`**: `{"status": "pairing_started"}` (also when the window is already open)
- **Error `409`**: during an RF OTA, or when the slot holds a remote (`"The slot holds a remote: unpair it first"`).

#### `POST /api/rf/wake?slot={1..6}`
Turns the remote's screen on over RF (`RF_MSG_WAKE`), as a key press would; with the screen already on it restarts the idle timeout. Returns `202` `{"status":"waking","slot":1,"ok":true}` at once and tries for about 10 s in the background; `hub_rf` logs whether the remote acknowledged it. One wake runs at a time (`202` `already_waking` while one runs); `409` during an RF OTA, `400` for a Companion slot. Remotes without this message do not answer. A remote in deep standby (suspended to RAM on battery) does not receive it either: it reports again at its next hourly alarm or key press. An RF OTA start (`/api/rf/ota-start`) sends the same request first (4 attempts). Over USB/SSH the same is `touch /tmp/trigger_wake` on the remote.

#### `GET /api/rf/stop-pair` or `POST /api/rf/stop-pair`
Stops active pairing mode.
- **Response `200 OK`**: `{"status": "pairing_stopped"}`

#### `GET /api/rf/unpair?slot={1..6}` or `POST /api/rf/unpair`
Unpairs target remote slot; without a slot (or with `slot=0` / `slot=all`) every remote.
- **Response `200 OK`**: `{"status": "unpaired", "ok": true}`
- **Error `409`**: during an RF OTA.

The RF routes read `slot` from the query, or from a JSON body (`"slot": 1`) when the query has
none. A value other than `1` to `6` is answered with `400`; `0` and `all` ("every remote") are
accepted by pair, unpair, sleep and push-icon only. Routes match the path exactly
(`/api/rf/pairing-state` is not `/api/rf/pair`). For `POST /api/rf/remote-config`
a `"slot"` of `1` to `6` in the body wins over the query.

### 7.3 Raw RF Frame Transmit
#### `GET /api/rf/send?hex={hex_stream}`
Transmits raw RF bytes through CC2544 SPI driver (up to 64 bytes, read two hex digits at a time
until the first pair that is not hex). `GET` only, and `hex` must be the first query parameter:
any other form gets the status object of 7.1.
- **Response `200 OK`**: `{"status": "sent"}`, also when not one byte could be read and nothing
  was sent; there is no `ok` field. `409` `{"error":"RF OTA in progress","ok":false}` during an RF OTA.

### 7.4 RF Remote Configuration & OTA Push
#### `GET /api/rf/remote-config?slot={1..6}`
Returns brightness, display timeout, tilt gyro, touch sensitivity, night mode, and nav button configuration for the touchscreen remote: the stored `/data/harmony/remote_slot<N>_config.json` (every setting under its camelCase name and its snake_case name, as the `POST` stores it), or the defaults when nothing was saved yet. For a Companion or Smart Control slot the answer is `{"slot": 2, "model": "companion", "has_screen": false, "supports_ota": false, "in_sync": true}`.

#### `POST /api/rf/remote-config?slot={1..6}`
Saves remote preferences and transmits push packet to the remote over RF. The body replaces the
whole stored configuration: a setting left out is not kept, it is set to its default (below). Send
every setting each time.
- **Request Body**:
  ```json
  {
    "brightness": 3,
    "timeout": 120,
    "touchEnabled": true,
    "capButtonsEnabled": true,
    "gyroEnabled": true,
    "btnBacklight": 1,
    "nightStart": 22,
    "nightEnd": 7,
    "navToggleKey": 139,
    "navToggleMode": 1,
    "confirmActivity": false,
    "touchSensitivity": 2,
    "remoteMode": 0,
    "usbEth": false
  }
  ```
  - Values used for a setting that is left out (and, where a range is given, for a value outside
    it): `brightness` 2, `timeout` 10 (seconds; a given value is kept within 5 to 600),
    `touchEnabled` false, `capButtonsEnabled` true, `gyroEnabled` true,
    `btnBacklight` 2 (0 to 2), `nightStart` 22 and `nightEnd` 7 (hours, 0 to 23), `navToggleKey`
    139, `navToggleMode` 1, `confirmActivity` false, `touchSensitivity` 2 (1 to 3), `usbEth` false.
  - More settings: `noScreen`, `debugLogging` (older name `powerDebug`), `language` (`en`, `de`,
    `fr`, `nl`, `es`, `it`, `he`, or the number 0 to 6), `theme` (`classic`, `dark`, `light`,
    `colourful`, `aurora`, `dusk`, `tide`), and `layout` (`theme`, `list`, `grid`, `carousel`;
    stored as `list` while the slot's map has `navKeys` and its remote reports `RF_CAP_NAV_KEYS`). All false, `en` and not set when left out.
    The GET adds `navKeysActive` (true while the slot's map gives a navigation key and its remote
    reports that it takes them, 7.6; a remote not yet updated gets no keys); the POST
    ignores it. `physicalNavEnabled` (`physical_nav`) is no longer stored: true gives the default
    navigation keys to a map without any (7.6). Only while those keys cannot be written yet (the
    map cannot be read or saved) is it kept, for the next start of `hub_rf`; a POST of false
    turns a kept one off, and it goes once the map has navigation keys.
    Older remotes keep the current theme if they do not recognise its ID.
  - `fontSize` (`normal`, `large`, `xlarge`, or the number 0 to 2; also `font_size`),
    `numpadEnabled` (the number pad of every activity), `keyAckEnabled` (`key_ack`, opt-in RF key
    frame ACK + 1 retry for remotes reporting `RF_CAP_KEY_ACK`), `longPressMs` (`long_press_ms`,
    default `500` ms, `200..2000`), and `doublePressMs` (`double_press_ms`, default `280` ms,
    `150..800`): `normal`, true, false, `500`, `280` when left out. Only a remote whose software
    reports `RF_CAP_ACT_UI_OPTS` / `RF_CAP_KEY_ACK` uses the corresponding over-the-air flags;
    the remote sends its own settings back with its backup, and the Hub keeps them here.
  - `remoteMode` is ignored: `0` is always stored and sent.
  - Each setting is also read under its snake_case name (`touch`, `gyro`, `nav_key`, `nav_mode`,
    `confirm_act`, `touch_sensitivity`, `btn_backlight`, `night_start`, `night_end`,
    `usbeth`, `cap_buttons`, `no_screen`, `debug_logging`, `language_id`).
- **Response `200 OK`**: `{"status": "saved_and_pushed", "ok": true}`. The answer is the same when
  the remote did not acknowledge the push (asleep or out of range): the settings are stored, the
  change is recorded as pending (`sync_pending` in the status, 7.1) and reaches the remote with
  the next configuration push.
- **Errors**: `400` for a Companion or Smart Control slot, `409` during an RF OTA, `500` when the
  settings could not be stored on the Hub.

#### `GET /api/rf/push-config` or `POST /api/rf/push-config`
Increments config version and broadcasts instant over-the-air sync packet to remote.
- **Response `200 OK`**: `{"status": "push_started"}`

#### `GET /api/rf/sync`
Forces remote activity display synchronization with hub current state.
- **Response `200 OK`**: `{"status": "synced"}`

#### `GET /api/rf/sleep?slot={0..6}` or `POST /api/rf/sleep?slot={0..6}`
Puts paired touchscreen remotes to sleep (immediate Suspend-to-RAM on battery).
- **Query Parameter**: `slot` (optional: `1` to `6` for that remote, `0` or omitted for all active remotes).
- **Response `200 OK`**: `{"status": "sleep_dispatched", "slot": 1, "sent": 1, "ok": true}` (`slot` is `0` for "all"; `sent` counts the remotes the request was sent to; a Companion or Smart Control slot is skipped). `409` during an RF OTA.
- **MQTT equivalent**: Publish to `<base>/remote/<n>/sleep`, `<n>` 1 to 6 (`<base>/remote/sleep` is slot 1). One slot per message: MQTT and the WebSocket action `rf_sleep` (10.7b) have no "all remotes" form.
- **Home Assistant**: Auto-discovered as `button.<hub>_remote_<n>_sleep`, one per slot.

### 7.5 Direct Buttons & Firmware OTA (Touchscreen Remotes)
#### `GET /api/rf/remote-direct-buttons?slot={1..6}`
Returns the stored direct-buttons file of the slot (`/data/harmony/remote_slot<N>_direct_buttons.json`), or `{"page1":[],"page2":[],"buttons":{}}` when there is none.

#### `POST /api/rf/remote-direct-buttons?slot={1..6}`
Stores the request body as that file and answers `{"status":"saved","ok":true}` (`500` when the
file cannot be written, `409` during an RF OTA). Kept for old clients only:
the remote's direct mode was removed (every remote runs in activity mode, `remoteMode` is always
`0`), so nothing reads the file and nothing is pushed to the remote.

#### `GET /api/rf/ota-status`
Returns remote firmware chunk update progress.
- **Response `200 OK`**:
  ```json
  {
    "in_progress": false,
    "slot": 1,
    "status": 0,
    "sent_bytes": 0,
    "total_bytes": 0,
    "sent_chunks": 0,
    "total_chunks": 0,
    "error": "",
    "image": ""
  }
  ```

#### `POST /api/rf/ota-start?slot={1..6}`
Starts background remote firmware update (touchscreen remotes only).
- **Storage & Download Policy**:
  The Hub does not store remote OTA images on flash storage. If `/tmp/remote_ui.ota.gz` is not already present in RAM, the Hub downloads `manifest.json`, `manifest.json.sig` and the remote OTA image on-demand from the update repository into `/tmp`, and sends the image only when the manifest carries a valid release signature and the image matches its SHA-256 (see `POST /api/update-apply`). An image staged by hand without a manifest is sent as is.
  Developers or offline hubs can stage a local image using `python build/deploy_hub.py <IP> --stage-remote-ota`, which uploads the local binary to `/tmp/remote_ui.ota.gz` in RAM without internet access or flash writes.
  **Two images**: a release has `bin/arm/remote_ui.ota.gz` (static) and, for `v4-time64`, `bin/arm/remote_ui-shared.ota.gz` (linked to the shared C library of the remote's Linux 6.18 root file system, about 90 KB smaller). A remote whose root file system reports the C library the Hub's release was built with (`VERSION_REPORT` `payload[6]`, docs/HARMONY_RF_PROTOCOL.md) gets the shared one, kept in `/tmp/remote_ui-shared.ota.gz` with its own channel record (`/tmp/remote_ui-shared.ota.channel`). An image in `/tmp` is sent before anything is downloaded: the staged shared one (to such a remote), then the staged static one, then the download of the shared one (only when the release's manifest lists it), then of the static one. `--stage-remote-ota` stages both when both are built (about 1.5 MB of RAM with themes), and removes a staged shared image when only the static one is. It also leaves out (and removes) the shared one, with a warning, when that image and the Hub binaries of the checkout were not built with the same C library version, or when either version is unknown. `ota.image` of `GET /api/rf/status` and `GET /api/rf/ota-status` names the image being sent: `static`, `shared` (empty before one is chosen). When a remote answers that it could not install the shared one, the next update sends it the static one (until an update has ended, or `hub_rf` restarts).
  *Note*: Authentication tokens are not forwarded during background OTA fetches; private repositories requiring tokens should stage the remote firmware image using `--stage-remote-ota`.
- **Query Parameter**: `slot` (`1` or `2`, defaults to `1`).
- **Responses**:
  - `200 OK`: `{"status":"started","slot":1,"ok":true}` — OTA worker thread started.
  - `400 Bad Request`: `{"status":"unsupported","slot":1,"error":"Companion remotes do not support OTA","ok":false}` — slot holds a Companion remote (no screen/firmware OTA).
  - `409 Conflict`: `{"status":"needs_usb","slot":1,"error":"This remote runs a version older than 2.4.0, ...","ok":false}` — the remote reports a `remote_ui` older than 2.4.0, whose RF installer looks only for `elite_ui` in the package (no longer in it): update it once over USB (`remote/deploy_remote.py`), then RF updates work. The Hub does not offer it the update either; an update the remote asks for itself stops before any transfer.
  - `409 Conflict`: `{"status":"already_in_progress","slot":1,"error":"RF OTA already in progress on slot 1","ok":false}` — an update or download is already running.
  - `409 Conflict`: `{"status":"config_push_running","error":"A config push is running: start the update when it ends","ok":false}` — a config push is running. An update the remote asks for itself, or one started during a push, waits up to 60 s for the push before its transfer starts.
  - `409 Conflict`: `{"status":"needs_kernel6","slot":1,"error":"This remote does not report the Linux 6.18 system: switch it over USB first (tools/install_remote_kernel6.py). A remote already on 6.18 needs one install over USB (remote/deploy_remote.py), then it can be updated over RF","ok":false}` — the Hub's remote image is `v4-time64` (64-bit time) and the remote does not report `RF_CAP_TIME64_KERNEL` (its running kernel has the 64-bit time calls, docs/HARMONY_RF_PROTOCOL.md). Such an image would leave a remote on the stock 2.6.37 kernel without its UI. A remote switched to 6.18 whose `remote_ui` is older than the capability bit does not report it either: one `deploy_remote.py` over USB, then RF updates work.
- **No update offer**: a remote that cannot run the Hub's remote image (the same rule) is never offered an update: no update mark on the remote, and its own update request is refused.
- **Status reporting (`GET /api/rf/ota-status`)**:
  - `status: 0`: Idle.
  - `status: 3`: Downloading and verifying OTA image into `/tmp` (RF sync and ACKs remain unblocked).
  - `status: 1`: RF transmission in progress (`in_progress: true`).
  - `status: 2`: Successfully transferred; remote is verifying and installing.
  - `status: -1`: Failed. Specific error conditions include:
    - `"Failed to download OTA image to /tmp"`: update source unreachable or image missing.
    - `"Remote OTA version mismatch against Hub"`: manifest version does not match the Hub's version.
    - `"Remote OTA SHA-256 checksum mismatch"`: downloaded package failed integrity check against manifest.
    - `"Remote rejected OTA: Low battery (<40%)"`: remote battery is below 40%.
    - `"Chunk N ACK timeout (can resume)"` / `"Chunk N: no progress for 20 s (can resume)"`: RF communication stalled. The staged file in `/tmp` is preserved so the update can be resumed.
    - `"Remote failed to ACK OTA_START (timeout - wake remote)"`: the remote did not answer the start (asleep or out of range).
    - `"This remote does not report the Linux 6.18 system: switch it over USB first (tools/install_remote_kernel6.py), or, already on 6.18, install once over USB (remote/deploy_remote.py)"`: the `needs_kernel6` case above, for an update the remote asked for itself or that started another way.
    - `"Remote OTA manifest missing or invalid"` / `"Remote OTA manifest not signed by a release key"`: the downloaded image has no usable signed manifest.
    - `"Invalid OTA file size: N"`, `"OTA_END ACK timeout"`, `"Remote rejected OTA: SHA-256 integrity check failed"`, `"Remote rejected OTA: Error code 0xNN"`.
  - While `status` is `3`, `error` holds the text `"Preparing OTA update..."`: it is not an error.
- **Staged image age**: an image in `/tmp/remote_ui.ota.gz` older than 2 hours is deleted when an update starts, and the published one is downloaded instead.

### 7.6 Physical Remote Key Mappings (Touchscreen Remotes, Companion, Smart Control)
#### `GET /api/rf-mapping?slot={1..6}`
Returns physical button and screen mappings for the remote in the slot (1 to 6).
- **Query Parameter**: `slot` (`1` or `2`, defaults to `1`).
- **File Persistence**: Slot N (1 to 6) uses `/data/harmony/remote_slot<N>_map.json`. Only `POST /api/rf-mapping-copy` falls back to the old name `/data/harmony/elite_remote_map.json` when slot 1's file is missing.
- **Remote Model Awareness**: Mappings apply to any paired remote in that slot: a Harmony touchscreen remote (Elite, Ultimate), Harmony Companion, or Harmony Smart Control.
- **Which mapping a key uses**: the running activity's entry under `activities`. A key that activity does not map, or any key while nothing runs, uses the `"-1"` entry, then `"default"`, then the map's only activity when the map has exactly one. With several activities and neither `"-1"` nor `"default"`, the key is not sent. The "only activity" counts the non-empty entries in the map. A `"-1"` or `"default"` entry, or a key binding, that is not an object (`null` in a hand-edited map) binds nothing and ends the search. This also covers `activity_start` bindings: a Companion or Smart Control activity key bound in one activity's entry starts nothing from Off or from the other activities; put keys meant for every activity and for Off under `"-1"`. `PowerOffActivity` (Off) is looked up the same way on the remotes that send it (Companion, Smart Control, Smart Keyboard): see Off below; a touchscreen remote ends the activity itself. A key pressed while the remote browses a device uses that device's entry under `devices`, then the device command with the button's name.
- **Sleep timer binding**: a key, or an entry of an activity's `screen_buttons` or `favorites`, bound as `{"action": "sleep_timer"}` opens the remote's Sleep Timer screen, where the user picks a duration or Cancel (4.4a); on a remote without that screen the press does nothing. `{"action": "sleep_timer", "minutes": 30}` starts the timer for the running activity directly on the press, `"minutes": 0` cancels it. A screen button or favourite bound this way has a `label` and an `icon` like the others, and no `deviceId` or `command`.
- **Screen remote options of an activity** (sent only to remotes whose software reports them):
  `numpadDisabled` (true: no number pad in this activity), `startPage` (the page the remote opens
  the activity on, after a switch to it, when the Hub reports it, and on a tap on it in the
  activity list: `"numpad"` its number pad, `"favorites"` its favourites grid; left out, or any
  other value, its commands. The swipe order stays commands, number pad, favourites. A pad that is
  off (`numpadDisabled` or the remote's Number Pad setting) or favourites that are off or empty
  open the commands, as does a remote whose software predates it. A map saved before `startPage`
  may have `"numpadFirst": true`, read as `"startPage": "numpad"` when there is no `startPage`;
  the web UI replaces it with `startPage` at its next save. The copy to a remote without a screen
  drops both),
  `favoritesEnabled`, `favorites` (an
  array of up to 48 `{label, deviceId, command, icon}` objects, the activity's favourites grid),
  `favoritesIconOnly` (the grid without labels), `numpadDevice` (a device id: the device the
  number keys, `Number0` to `Number9`, `NumberPlus` and `NumberEnter`, go to in this activity).
  A number key looks in this order: the activity's own binding of the key; then, when the
  activity (or, for an activity with no entry or an entry that holds nothing but `navKeys` and
  `deviceOrder`, or with no activity running, the fallback entry `"-1"`, `"default"` or the only
  activity) has a `numpadDevice` and no
  `numpadDisabled`, that device's page in the map (`devices.<id>.<key>`), then the device's
  command of the key's name in `devices.json` (case not significant) or of an alias of it
  (`0` to `9` for `Number0` to `Number9`; `-`, `.` or `Dash` for `NumberPlus`; `Enter`, `Ent`
  or `#` for `NumberEnter`); nothing is sent when the device has none of these. Without a
  `numpadDevice`, with `numpadDisabled`, or when the device no longer exists, the key uses the
  fallback entry's binding of the key, as any other key does. A
  `numpadDevice` counts as a use of the device: the device cannot be deleted while it is set
  (3.3). An entry of `screen_buttons` or `favorites` may
  carry `width` (`half` or `third`, or a percentage, `50` or `33`; anything else is the full
  width; favourites are always a third),
  `iconOnly` (no label when it has an icon) and `confirm` (true: the remote asks for a second
  press within 4 s); a key, gesture, screen button or favourite binding may also carry
  `longPress` (second action triggered at `longPressMs`, default `500` ms), `doublePress` (third
  action triggered when pressed twice within `doublePressMs`, default `280` ms), and per-key
  `longPressMs` / `doublePressMs` overrides. Keys without `longPress` or `doublePress` dispatch with
  zero latency on initial press; full input behavior is specified in `docs/INPUT_MODEL.md`. The
  remote's Confirm Switch setting covers only taps on its activity list: a key asks only with its
  own `confirm`.
- **Navigation keys (`navKeys`)**, touchscreen remotes only: an activity's entry, or the `"-1"`
  entry for Off (no activity running; `"default"` when the map has no `"-1"`), may give the six
  screen actions a hard key each, by its key name:
  `"navKeys": {"up": "RockerUp", "down": "RockerDown", "left": "Ha2", "right": "Ha4", "select": "Ha1", "back": "Ha3"}`
  (`left` is the previous page, `right` the next one). Any role may be left out; a key does one
  role. A key with a role drives the remote's screen while that activity runs and is not sent to
  the Hub there; `PowerOffActivity` (`PwrOff`) and the gestures (`SwipeUp` ... `Tap`) cannot have
  one. The Hub ignores those, and a key named for a second role keeps only the first (in the order
  `up`, `down`, `left`, `right`, `select`, `back`). An entry that holds nothing but `navKeys` and
  `deviceOrder` binds no key of its own: its number keys still go to the fallback entry's `numpadDevice`. `navKeys` is not inherited: an activity
  without it sends all its keys to the Hub. Sent with `RF_MSG_ACT_FLAGS` (bit `0x20`,
  docs/HARMONY_RF_PROTOCOL.md) to a remote whose software reports `RF_CAP_ACT_UI_OPTS`. With the
  remote's touchscreen off every activity and Off should have all six (the web UI asks for them);
  the remote uses the keys above for a role left without a key, unless another role has that key.
  These replace the remote setting `physicalNavEnabled`: at its start the Hub gives the keys above
  to every activity and to Off of a slot that had it on, and removes the setting; a POST of the
  remote settings with `physicalNavEnabled: true` does the same for a map without `navKeys`. A map
  or an `activities.json` that cannot be read, or a map that cannot be saved, is left as it is: the
  setting then stays (also through the remote's settings backup and a save of the remote settings)
  until a later start can give the keys, and no new config version is made. An older map with its
  activities at the top level gets an `"activities"` object first.
- **Per-device screen buttons (`devices.<id>.screen_buttons`)**: an optional array of `{label, deviceId, command, icon, iconOnly, confirm}` objects that customizes the device's page on touchscreen remotes for that slot. An entry without an `icon` shows the `icon` of the command it sends (3.5), and `iconOnly` and `confirm` act as on an activity's on-screen buttons; all three need a remote that reports `device_icons` (7.1): an older one shows the labels, as before, and sends an entry on its first tap. On the page of a `HomeAssistant` device they act the same, but a `slider` or a `select` shows its name and value without an icon (HARMONY_RF_PROTOCOL.md 5.3). The remote draws the entries in their order; a remote from before `RF_HA_DEV_OWN_ORDER` (5.3) draws a `HomeAssistant` device's sliders first, as every remote does when `screen_buttons` is absent. When absent, the Hub pushes all commands from `devices.json` and dispatches presses against `devices.json`. When present, the Hub pushes those entries and dispatches presses only against them (no fallback to `devices.json` if a press matches no entry); an empty array `[]` produces an empty device page.
- **Device order on the remote (`deviceOrder`)**, touchscreen remotes only, sent with the next
  config push; no remote software change is needed:
  - A top-level `"deviceOrder": ["3", "1"]` is the order of the remote's device list: the devices it
    names first, in its order, then every other device in the order of `devices.json` (3.2). So the
    remote can list the devices in another order than the web UIs, and another order than the
    other remotes. A device the Hub gains later, or one no longer hidden from the remote, is not
    named by the list, so it joins at the end, after every device the list names, not at its place
    in `devices.json`. A remote that keeps 16 devices (`RF_CAP_ACT_UI_OPTS` not reported, HARMONY_RF_PROTOCOL.md)
    gets the first 16 of this order. The remote still gets at most the first 32 devices of
    `devices.json` (`RF_MAX_DEVICES`): the order arranges those. A remote that reports
    `RF_CAP_HA_DEVICES` gets `HomeAssistant` devices only in the room the other devices leave of
    the 32, wherever they stand in `devices.json`; the order then arranges the devices chosen
    as any others (HARMONY_RF_PROTOCOL.md 5.3).
  - An activity's `"deviceOrder"` (`activities.<id>.deviceOrder`) is the order of the devices its
    card shows on the remote: the ones it names first, then the rest of the activity's `deviceIds`
    in their order. It changes only what the remote shows: `deviceIds` stays the order the devices
    are powered on and off in. An entry that holds nothing else binds no key, as one with only
    `navKeys`, but it counts as non-empty for the "only activity" rule above: a client that adds it
    to a map without `"-1"` or `"default"` writes the fallback as `"-1"` first.
  - Ids are strings or numbers. An id that names no device (a deleted one), that the activity does
    not use, or that comes twice is skipped, so a list never has to be complete. An empty list or
    none is the default order. A `deviceOrder` does not count as a use of a device (3.3): a device
    in it can still be deleted.

#### `POST /api/rf-mapping-save?slot={1..6}`
Saves button assignments for the specified slot. The body must be one JSON object of less than 262144 bytes (256 KB): `400` otherwise, `413` when larger; the stored mapping is then kept. A binding of a Home Assistant `slider` or `select` command (a key, its long or double press, a layer, a screen button, a favourite, at any depth) carries its fixed `value` next to the command (12.4 "Fixed values in bindings"): `{"action": "device_cmd", "deviceId": "23", "command": "Input", "value": "HDMI 2"}`. A device page's bindings (`devices.<id>.<key>`, `devices.<id>.screen_buttons[]`) take the device from the section key when they name none, as `hub_rf` reads them. A value the command does not take answers `400` "value out of range: <binding> (device <id>, command <name>)", naming the binding (`activities.100.screen_buttons[2]`); a `select` option the current catalog does not offer is saved when a catalog could offer it (12.4); a binding without a value is saved. A slider's binding may carry `by` instead of `value`, how much a press changes it (12.4 "Steps"): `{"action": "device_cmd", "deviceId": "23", "command": "Brightness", "by": -5}`; a wrong one answers `400` "by out of range", as above.
- **Query Parameter**: `slot` (`1` or `2`, defaults to `1`).

#### Key layers: other keys within one activity
A slot's mapping may hold a top-level `"layers"` object beside `"activities"`. A layer is a set of key bindings that, while
it is on, come before the running activity's own: a key the layer binds uses the layer's binding, a key it leaves out
keeps the activity's, and a key it binds to `{}` sends nothing. So a few keys can mean something else for a while,
such as the arrows, OK and Back driving a TV's own menu during an activity that sends them to a set-top box.
In an older mapping without an `"activities"` object, where the activities are the top-level entries, `"layers"` is
not one of them, as `"devices"` is not.
- **The activity's own layer** is `layers` → `<activity id>`. A key bound as
  `{"action": "layer_toggle", "on": {"deviceId": "3", "command": "Green"}, "off": {"deviceId": "3", "command": "Blue"}}`
  turns it on and sends `on`; pressed again, it turns the layer off and sends `off`. Held, it turns the layer over once:
  the holds and the release send the command of the press. Bind it in the activity, not in the layer. With no activity
  running the key sends nothing.
- **A named layer** is `layers` → `<name>` (letters, digits, `_` and `-`, at most 23 characters, not digits only: those
  are the activities' own), for any activity. It is turned on through `POST /api/rf/layer`. A `layer_toggle` key pressed while any layer is on turns it off and sends `off`.
- **Off** (`PowerOffActivity`) stops the activity, once for a press however long it is held, unless the binding found
  for it (in the layer that is on, the running activity's entry, then the fallback entry, as for any key) has a press
  of its own: then it is that binding, for the press and for its holds (bound to `{}` or `null`, Off does nothing). A binding
  with only a `longPress` or `doublePress` keeps the press ending the activity and runs its long or double press.
  This is for the remotes that send Off as a key, the Companion, the Smart Control and the Smart Keyboard. A touchscreen remote (Elite, Ultimate) stops the activity itself when Off is
  pressed and does not send the key, so a layer's Off binding never runs there.
- **A key's holds and its release** send the command its press sent, also when the layer or the activity has changed
  in between, so no device is left with a key held. A key whose press sent no command sends none while it is held
  or when it is released, and a key that starts an activity starts it once, however long it is held. A hold or a
  release that comes 2 s or more after the key's last press or hold is no longer that press's (its release was lost,
  and the press of this frame too): it is looked up as the key is bound then. A hold whose press was lost is taken
  for the press: it acts once, and the holds after it are its own.
- A layer belongs to the run of the activity it was turned on in: every slot's layer goes off when the Hub begins a
  switch, to another activity or to none (a stop). Asking again for the activity that runs is
  no switch: nothing is sent, and a layer that is on stays. A stop while off is no switch either: nothing is sent,
  unless it asks with `resendOff` (4.4) to send the discrete power offs again; no layer is on then. A restart of the running activity (4.3b) is no switch:
  a layer that is on stays. The daemon counts the switches it
  begins in `/tmp/activity_switches`, and `hub_rf` checks that count at every key and every read, so a layer turned
  on after a switch stays on until the next one. While an activity is being started or stopped no layer comes on: a
  `layer_toggle` key then sends nothing, unless a layer is still on, which it turns off. A Help re-send of the running
  activity is no switch: a layer comes on during it, and one that is on stays. It is kept in memory only, so it is off
  after `hub_rf` restarts.
- `hub_rf` also writes the layers to `/tmp/rf_layers`, when it starts (every layer off) and whenever one is turned on
  or off, and removes the file when it stops: one line `<slot> <switches> <activity>[ <name>]` per slot whose layer was turned on, with the count of
  `/tmp/activity_switches` by then. `hub_btstack` reads it for a Bluetooth remote that shares a slot's layer (6.7),
  with the same rule: the layer is on only while that activity runs and that count stands. The file is internal to
  the Hub; clients use `GET /api/rf/layer`.
```json
{
  "activities": {
    "1": {
      "DirectionUp": {"action": "device_cmd", "deviceId": "2", "command": "DirectionUp"},
      "Guide": {"action": "layer_toggle", "on": {"deviceId": "3", "command": "Green"}, "off": {"deviceId": "3", "command": "Blue"}}
    }
  },
  "layers": {
    "1": {"DirectionUp": {"action": "device_cmd", "deviceId": "3", "command": "DirectionUp"}},
    "amp": {
      "DirectionUp": {"action": "device_cmd", "deviceId": "1", "command": "DirectionUp"},
      "PowerOffActivity": {"action": "device_cmd", "deviceId": "1", "command": "PowerToggle"},
      "Dvr": {}
    }
  }
}
```

#### `GET /api/rf/layer` or `POST /api/rf/layer?slot={1..6}&on={0|1}[&name={layer}]`
Reads every slot's key layer, or sets one without sending any key. Open to the `user` role (11.5), as a key press is;
`HEAD` is not routed.
- **Query Parameters** (POST; `GET` takes none): `slot` (1 to 6), `on` (`1` on, `0` off), `name` (optional: a named
  layer; left out or empty, the running activity's own). Each may come in a JSON body instead (`{"slot": 1, "on": 1}`;
  `on` also `true`/`false`); the query wins. `on=1` with no activity running, or while one is being
  started or stopped, leaves the layer off (a Help re-send of the running activity is no start). `on=0` with a `name` turns off that layer only: when another layer is on, or none, nothing
  changes (still `200`); `on=0` without a `name` turns off whatever layer is on. A `name` the slot's mapping lacks is
  a `400` with either.
- **Response `200 OK`** (both methods): each slot's state; `activity` is the activity the layer was turned on in and
  `name` its name, both `""` when it is off or the activity's own.
  ```json
  {"ok": true, "slots": [{"slot": 1, "on": false, "activity": "", "name": ""},
                         {"slot": 2, "on": true, "activity": "1", "name": "amp"}]}
  ```
  The list has an entry for each of the 6 slots.
- **Response `400`** (POST): no `slot` or one outside 1 to 6 (`0` and `all` too), no `on` or one other than `0` or `1`, or a name that has
  other characters, is digits only, or is not a layer of the slot's mapping. Nothing is changed; the body is the same,
  with `"ok": false`.

#### `POST /api/rf-mapping-copy?from={1..6}&to={1..6}`
Copies a remote slot's button mappings, its remote settings, or both, to another slot.
- **Query Parameters**: `from` (source slot, 1 to 6, default 1), `to` (destination slot, 1 to 6, default 2). Both may also be given in a JSON body (`{"from": 1, "to": 2}`), which wins over the query.
- **Body fields** (optional): `copyMappings` (default true), `copySettings` (default false; the
  settings of `POST /api/rf/remote-config`, `remote_slot<N>_config.json`, stored with the
  destination's slot number; a source without stored settings, such as an empty slot or a
  Companion, has none: nothing is copied and `copiedSettings` is false), and
  `targetHasScreen` (true or false; left out, `hub_rf` decides: a slot whose `GET /api/rf/status`
  entry has `has_screen` false, a Companion or Smart Control, has none).
- To a destination without a screen, the mappings lose what only a screen remote uses (each
  activity's `screen_buttons`, `favorites`, `favoritesEnabled`, `favoritesIconOnly`, `navKeys`, `deviceOrder`,
  the gesture keys `SwipeUp`..`Tap` and `icon`, the `devices` pages and the top-level
  `deviceOrder`), and no settings are copied.
- A source slot without a mapping file is copied as the empty mapping `{"activities":{},"devices":{}}`. The destination slot is marked as waiting for a push (`sync_pending`, 7.1).
- **Response `413`**: the copy would be 262144 bytes or more. The copy for a destination without a screen is printed again, compact (a number written short in the source, such as `1e9`, can come out longer). Nothing is written.
- **Response `200 OK`**:
  ```json
  {
    "ok": true,
    "from": 1,
    "to": 2,
    "copiedMappings": true,
    "copiedSettings": false,
    "sanitizedForScreenless": false
  }
  ```
  `sanitizedForScreenless`: the screen-only parts were removed from the copied mappings.
- **Response `400`**: nothing selected (`copyMappings` and `copySettings` both false), or only the
  settings to a destination without a screen or from a source without stored settings. Nothing is
  written.
- **Response `500`**: the destination file could not be written, or the source's mapping file is 262144 bytes or more (what the Hub reads, as for `GET /api/rf-mapping`); nothing is written then.

#### `POST /api/ui-remote-layout`
Saves virtual remote keypad layout for WebUI and Android App. The body must be one JSON object of less than 262144 bytes (256 KB): `400` otherwise, `413` when larger; the stored layouts are then kept. The body is stored as sent in `/data/harmony/web_remote_layouts.json`. `GET /api/ui-remote-layout` returns the stored file, or `{"ok": true, "layouts": {}}` when there is none, and `500` with `{"ok": false, "error": "..."}` when the stored file is 262144 bytes or more. A save that changes the file gives `config_changed` with `remote_layouts` (10.10).

The Hub does not read the layouts, apart from the fixed values of 12.4: their format is the clients'.
Every client sends back all of `layouts`, with the records it does not know as it read them.

- `activity_<id>` and `device_<id>`: the legacy layout, `{"grid": [...]}` with 40 places, each
  empty or a button: `deviceId`, `command`, `label`, `variant` (colour: `primary` blue, `accent`
  green, `warning` yellow, `danger` red) and `holdRepeat`.
- `web_activity_<id>`: the remote of the new web app. While an activity has none, that app makes its
  remote from the legacy layout; `{}` is the app's default, whatever the legacy layout. The new app
  writes these records only, and sends the legacy ones back as it read them.
  `web_device_<id>` is reserved for the same record of a device.

```json
{
  "layouts": {
    "web_activity_1": {
      "block": {
        "hidden": false,
        "keys": { "mute": { "deviceId": "3", "command": "NightMode", "label": "Night" } },
        "below": [{ "key": "home" }, { "key": "back" }, null]
      },
      "sections": [
        { "preset": "playback", "keys": [{ "key": "rewind" }, { "key": "play" }, null, { "key": "stop" }] },
        { "title": "My apps", "keys": [{ "deviceId": "2", "command": "Netflix", "variant": "danger" }] }
      ]
    }
  }
}
```

`block` is the volume keys, the arrows with OK, then three places below them, all of which `hidden`
leaves out; its `keys` are the ones given another command or name (`up`, `left`, `select`, `right`,
`down`, `volumeDown`, `mute`, `volumeUp`). Its `below` is the three places from left to right, with
the same entries as a slot of a section. `sections` have four slots a row, `null` for an empty one.
A slot is a key of the app (`key`), which sends what the paired remotes' maps say, else a guess by
name, or a button with the fields above; with both, that key sends the button's command. `preset`
(`playback`, `navigation`, `other`, `colours`, `buttons`) gives a section the app's title in the
user's language, `title` the user's own; without either it has none. A missing `block` or `sections`
is the default's. A missing `below` is Home, Back and Exit (`home`, `back`, `exit`) in a record
without `sections`, and three empty places in one with `sections`, which an app from before `below`
saved. A `key` that is both in a section and in `below` counts in the section only: its place is
empty.

Answers of the mapping routes of this section: `GET /api/rf-mapping` returns the stored file as it
is, or `{"ok": true, "mappings": []}` when the slot has none, and `500` with
`{"ok": false, "error": "..."}` when the stored file is 262144 bytes or more. A save (`413`) and an
import (9.2) refuse such a map, and `hub_rf` does not load it: the remote has no bindings from it.
An editor must not offer to save over it as an empty map. At its start `hub_daemon` rewrites a
stored slot map, `bt_remote_map.json` or `web_remote_layouts.json` of 262144 bytes or more (up to
500000, what `hub_rf` and `hub_btstack` took before) compact when it then fits, and logs it: older versions wrote
some maps indented, about 1.7 times their compact size. A map that does not fit is left and logged. `POST /api/rf-mapping-save` and
`POST /api/ui-remote-layout` answer `{"ok": true}`, `500` when the file could not be written. In
the body of `rf-mapping-save` a top-level `"slot"` of `2` to `6` wins over the query; the save marks the slot
as waiting for a push (`sync_pending`, 7.1).

---

### 7.7 Remote Plugins (themes and apps on Linux 6.18 touchscreen remotes)

Packages for the screen remotes (docs/REMOTE_PLUGINS.md): themes (data only) and apps (a program
that runs on the remote beside `remote_ui`). Only remotes on the Linux 6.18 system take them: such
a remote reports `theme_api` and `plugin_api` above 0 in `GET /api/rf/status` (`slots[]`), from
bytes 10 and 11 of its version report. All routes are admin only. Installing an app also needs
authentication on (`403` otherwise), as a Hub plugin does: an app reaches the Hub through its
permissions. One install runs at a time.

The Hub keeps the list of what it installed on each remote in `/data/harmony/remote_plugins.json`,
by the remote's unit id (`remote_id`), so a slot change does not mix up two remotes.

#### GET `/api/remote-plugins?slot=N[&live=1]`
```json
{"ok": true, "slot": 1,
 "remote": {"found": true, "active": true, "model": "elite", "remote_id": "...", "plugin_api": 1,
            "theme_api": 1, "themes": true, "apps": true},
 "installed": [{"id": "neon", "type": "theme", "name": "Neon", "version": "1.0.0", "sha256": "...",
                "installed_at": 1766400000}],
 "on_remote": [{"id": "neon", "type": "theme", "version": "1.0.0", "active": true, "day": false, "night": false}],
 "app": {"id": "snake", "state": "running"},
 "space": {"data_free_kb": 31200, "data_keep_kb": 4096, "tmp_free_kb": 20500, "tmp_need_kb": 5120}}
```
`installed` is the Hub's record. `live=1` also asks the remote over the radio for its own list
(`on_remote`, `null` when it does not answer within a few seconds), the app it runs (`app`) and its
room for plugins (`space`, in KB, left out when the remote's firmware does not report it): free on
`/data`, what an install keeps free there, free in `/tmp` and what a package needs in `/tmp` besides
its own size. A plugin fits when its unpacked size plus `data_keep_kb` is at most `data_free_kb`.
`remote.reason` explains why a remote takes no plugins.

#### POST `/api/remote-plugins/install`
Body: `{"slot": 1, "archive_base64": "...", "sha256": "<64 hex>"}` (an upload; `"dev": true` instead
of `sha256` for a local build), or `{"slot": 1, "catalog_id": "neon"}` (from the catalog, checked
against the signed catalog's SHA-256). `"accept_permissions": true` accepts an app's permissions.

The Hub checks the package as the remote will (manifest, ids, reserved theme names, file names,
counts and sizes, PNG dimensions, fonts, the files `theme.json` names; an app's platform and C
library against the remote's), stages it in `/tmp`, and hub_rf sends it over the radio. Answers:
- `202` `{"ok": true, "status": "started", "id", "name", "type", "version", "size", "unpacked",
  "expected_seconds"}`: follow it with `GET /api/remote-plugins/progress`.
- `409` `{"status": "needs_acceptance", "permissions": [...], "sensitive": [...]}`: an app asks for
  permissions; show them and send again with `accept_permissions`.
- `400` a package the checks refuse (`error` says which; an archive with a link, a `../` or an
  absolute name is refused before the Hub unpacks it), `403` an app with authentication off,
  `409` the remote cannot take it (stock kernel, older firmware, another transfer), or a catalog
  install whose package id is not the entry's, or an added repository's entry under an official
  id (also while the official catalog cannot be read; docs/REMOTE_PLUGINS.md 4), `413` larger
  than 1 MB, `503` hub_rf does not answer, `507` no RAM left on the Hub, or no room on the remote
  (the Hub asks it first, as `live=1`; a remote that does not report its room checks it itself).

#### GET `/api/remote-plugins/progress`
```json
{"ok": true, "state": "sending", "slot": 1, "id": "neon", "total_bytes": 180000, "sent_bytes": 52000,
 "remote_status": 0, "remote_error": 0, "error": "", "elapsed_ms": 8000,
 "result": {"state": "running", "id": "neon", "name": "Neon", "version": "1.0.0", "slot": 1}}
```
`state`: `idle`, `preparing`, `sending`, `installing` (the remote unpacks and checks), `done`,
`failed` (`error`; `remote_error` is the remote's reason, an `RF_PLUGIN_ERR_*`). `result` is the
install as hub_daemon saw it end; the Hub's record is updated when it is `done`.

#### POST `/api/remote-plugins/remove`
`{"slot": 1, "id": "neon"}`. A theme in use (now, by day or by night) becomes Classic first. An
app's Hub storage for that remote (gateway `storage.*`) is deleted with its record. `200`
`{"ok": true, "message": "removed"}`; `409` with `remote_error` (`10` not installed, `4` a built-in
theme); `504` the remote did not answer.

#### POST `/api/remote-plugins/theme`
`{"slot": 1, "id": "neon", "for": "now" | "day" | "night"}`: a plugin theme or a built-in one by
name. A settings push sends built-in themes by number and leaves any other name alone, so the Hub
also saves the name as the remote's `theme` (`/api/rf/remote-config`).

#### POST `/api/remote-plugins/launch`, POST `/api/remote-plugins/stop`
`{"slot": 1, "id": "snake"}` starts an app on the remote (it opens there at once); `stop` ends the
running app (`id` optional).

#### GET `/api/remote-plugins/catalog[?refresh=1]`, POST `/api/remote-plugins/repositories`
The signed remote plugin catalog, official repository first (`plugins`, `repositories`), and
adding or removing a repository (`{"action": "add" | "remove", "url"}`, authentication on). The
catalog's signature carries `"catalog": "remote-plugins"`, so a signed Hub plugin catalog is not
taken as this one.

#### Internal routes
`POST /api/rf/plugin-message` (hub_rf to hub_daemon, loopback only) carries a gateway message of
an app (`{"slot", "plugin", "message"}`). hub_rf's own `/api/rf/plugin-install`,
`/api/rf/plugin-status`, `/api/rf/plugin-ctrl`, `/api/rf/plugin-list` and `/api/rf/plugin-send` are
called by hub_daemon on the loopback; the `/api/rf/` proxy answers `404` to them.

## 8. Network & Broker Configuration

### 8.1 MQTT (v2)
The MQTT layer carries the same information as the WebSocket (section 10): every state change is
published on change, retained where it is state, never on a timer; commands are acknowledged.
Capability flag `mqtt_v2`; `GET /api/mqtt-status` and the `mqtt` member of `/api/status` carry
`"v2": true`. On the first start of this firmware the old state topics get an empty retained
payload once, so brokers drop them (marker `/data/harmony/mqtt_v2_migrated`). The Home Assistant
discovery entities, the inbound command topics of the first MQTT layer and the pulse of MQTT-type
devices are kept (below).

**The broker is trusted as admin.** Commands that arrive over MQTT run with the admin role, including
`update_apply`, and the connection is plain TCP (user name and password in clear text). Anyone who
can publish to the broker, or read the credentials on the way to it, controls the Hub. Use a broker
account and ACLs that only the Hub and trusted clients have, on a trusted network. The global topic
`harmony/ir/pronto` sends any Pronto code it receives.

#### `POST /api/mqtt-save` or `POST /mqtt`
- **Request Body** (every field optional; a field left out keeps its stored value):
  ```json
  {
    "enabled": true,
    "host": "192.168.1.50",
    "port": 1883,
    "username": "homeassistant",
    "password": "password",
    "baseTopic": "harmony/hub",
    "clientId": "harmony_hub_35959123456",
    "discoveryPrefix": "homeassistant",
    "haDiscovery": true
  }
  ```
  - `enabled`: when neither the request nor the stored file has it, the save turns MQTT on.
  - `port`: a value of 0 or less is stored as 1883.
  - `password`: a typed password replaces the stored one; an absent or empty one keeps it. A
    password is stored only while a user name is set (sent with it or already stored): saving an
    empty `username` also removes the stored password.
  - `clientId` is also the base of the discovery identifier. It must differ between Hubs on one
    broker: the broker drops a connection when another client connects with the same id, so two
    Hubs that share one take the connection from each other every few seconds (the Hub logs a
    warning after every third connection in a row that lasted under 30 s, and stops resetting its
    reconnect backoff). When the save leaves no client id, a first configuration stores
    `harmony_hub_` and the last 11 letters or digits of `hub_id` (`defaultClientId` of
    `GET /api/mqtt-status`; 23 characters, the length every MQTT 3.1.1 broker must accept). A first save
    that sends exactly `harmony_hub`, which older web forms filled in, counts as none. A stored
    configuration without one keeps `harmony-local-mqtt`, the id it already connects with.
    A Hub configured through the web UI before this version has `harmony_hub` stored and keeps it
    (a stored id is never replaced): with two such Hubs on one broker, type another id on one (its
    Home Assistant entities are created again). A backup restored on another Hub brings the
    `clientId` of the Hub it was made on with `mqtt.json`: change it on one of them when both
    use the same broker.
  `haDiscovery` (default true) publishes the Home Assistant discovery entities under
  `discoveryPrefix`; turning it off clears them. The fields of the old layer with no v2 equivalent
  (`name`, `deviceName`, `keepAlive`, `btRemoteEvents`/`Topic`, `remoteEvents`/`Topic`,
  `eliteRemoteEvents`/`Topic`, `slotNRemoteEvents`/`Topic`, `pollSeconds`, `mqttDevices`,
  `devices`) are ignored and removed from the stored file: button events are always published on
  `<base>/remote/<slot>/button`.
- **Response `200 OK`**: `{"ok": true, "message": "MQTT settings saved"}`; the client reconnects.

#### `GET /api/mqtt-status`
`{"ok": true, "connected": true, "broker": "...", "port": 1883, "baseTopic": "harmony/hub", "v2": true, "defaultClientId": "harmony_hub_35959123456", "config": {...}}`. `config` is the stored MQTT settings without the password (`has_password` tells whether one is stored; saving with an empty password keeps it); its `clientId` is `harmony-local-mqtt` when the file has none. `defaultClientId` is the id a first save stores when it sends none.

#### Topics
`<base>` is `baseTopic` (default `harmony/hub`). Payloads are JSON objects with `type`. The event
topics (`activity_state`, `progress`, `bt`, `rf`, `remote/<slot>/button`, `ir/received`) carry `seq`
and `ts` as on the WebSocket (10.8 to 10.13); `hub` and `config` carry `ts` only;
`inventory/...` and `cmd/response` carry neither; `status` is plain text. A packet larger than
8 KiB sent to the Hub (for example a long `ir/raw` body) is dropped without a reply.

The Hub pings the broker every 30 s. When a ping stays without an answer until the next one is due
(the broker lost power or its network), the Hub drops the connection and connects again.

| Topic | Retained | QoS | Payload |
| --- | --- | --- | --- |
| `<base>/status` | yes | 0 | `online` / `offline`; both are sent with QoS 0. `offline` is the last will, and the Hub also publishes it itself before it disconnects: MQTT turned off or its settings saved (on the old base topic), `hub_daemon` stopped or restarted |
| `<base>/hub` | yes | 1 | `{"type":"hub", ...}`: the `hub` object of the snapshot (10.14) plus `ip`, `device_count`, `command_count`, `ha_discovery` and `discovery_prefix` (whether and where this Hub publishes the discovery entities described below, so a client on MQTT alone can tell the layers apart) and `ts`; published on connect, on `<base>/sync`, on a config change, again when the clock is set or jumps (so `boot_time` and `ts` are real times in the retained copy), when the IR capture mode turns on or off or its `ir_capture_error` changes, and when the update state (`updating`, `update_state`, `update_run`, `update_target`, `update_error`, 2.1) or what the last update check found (`update_available`, `remote_version`, `last_check`) changes |
| `<base>/activity_state` | yes | 1 | `activity_state` (10.8) |
| `<base>/progress` | no | 0 | `activity_progress` (10.9) |
| `<base>/bt` | yes | 1 | `bt_status` (10.11) |
| `<base>/rf` | yes | 1 | `rf_status` (10.12) |
| `<base>/sleep_timer` | yes | 1 | `sleep_timer` (10.13e): the sleep timer's state (4.4a), `active` false when none runs; published with the current state at every connect and `sync`, so a restart replaces an old `active: true` |
| `<base>/device_state` | yes | 1 | `{"type":"device_state_list","ts","devices":[...]}`: every device state entry (13.5), rebuilt from the Hub's list each time; published at most once a second after a change, at every connect and `sync`, and once the Hub clock is set or steps (`since` was `null` before) |
| `<base>/device_state/report` | in | 0 or 1 | a device state report (13.4), the object of `POST /api/device-state`; the broker is trusted as admin, there is no reply: a refusal is logged on the Hub. A packet over 8 KiB is dropped. Publish without retain: a retained report, which the broker replays at every subscribe, is ignored |
| `<base>/config` | yes | 1 | `{"type":"config","files":{mtimes},"inventory_version":"<8 hex>","ts"}` |
| `<base>/led` | yes | 1 | `{"type":"led","mode":"green","night":false,"value":4}`: the front light ([HUB_LED.md](HUB_LED.md)): `mode` the `led_mode` setting (1.9) as `green`, `amber`, `red` or `off`, `night` whether the night window keeps it off now, `value` the light it shows when nothing else uses it (`hub_led.h`); published on connect, on `<base>/sync` and when one of them changes |
| `<base>/ha_bridge` | yes | 1 | `ha_bridge` (12.6): the Home Assistant bridge's status; published on connect, on `<base>/sync` and with every `ha_bridge` event |
| `<base>/inventory/index` | yes | 1 | `{"type":"inventory_index","inventory_version","devices":[{"id","name","deviceType","manufacturer","model"}],"activities":[{"id","name","activityType","order"}]}` |
| `<base>/inventory/<deviceId>` | yes | 1 | `{"type":"inventory_device","id","name","deviceType","manufacturer","model","controlPort","commands":["PowerToggle", ...]}` (names only), and `inputs` (3.1) when the device has a list; split into `<deviceId>/<n>` with `part`/`parts` when its command names do not fit one packet (`inputs` does not count: it goes whole in part 1 only) |
| `<base>/remote/<slot>/button` | no | 1 | `button` (10.13); events without a slot go to `<base>/button` |
| `<base>/device_command` | no | 1 | `device_command` (section 14), one per command the Hub sends to a device |
| `<base>/cmd` | in | 1 | command request (below) |
| `<base>/cmd/response` | no | 1 | command reply (below) |
| `<base>/ir/raw` | in | 1 | the body of `POST /api/ir-raw` (5.4), optional `id` for a reply |
| `<base>/ir/received` | no | 0 | `ir_received` (10.13b), while the IR capture mode (5.5) is on |

`inventory_version` is the first 8 hex digits of the SHA-256 over the device and activity files. A
device chunk is republished only when its own content changed, a removed device gets an empty
retained payload on `inventory/<deviceId>` and on the parts the Hub published for it, a device
that changes between one topic and parts has the topics of its old form cleared, and so have the
surplus parts of a device that shrinks (the Hub knows the parts it published since it started: the
parts of a run before a restart are not cleared), and the index is published last. At most 64 devices are published; a device that is split has 120 command names per part.
Retained topics are republished on every
(re)connect from the bus's last payloads. While the broker is down events are dropped (nothing is
queued) and the retained state is resent on reconnect. The client uses a keepalive of 30 s and a
clean session; after a lost or refused connection it tries again after 5 s, then with a pause that
doubles up to 60 s.

The old state topics `<base>/state`, `<base>/activity`, `<base>/current_activity`,
`<base>/activity_id`, `<base>/activity/status` and the remote pulse topics (`remotes/slotN/Cmd`,
the per-remote custom topics) are gone: read `activity_state`, `hub`, `inventory/index` and
`remote/<slot>/button` instead.

#### Inbound topics of the first MQTT layer (kept)
These are aliases of the command channel for existing automations and for the discovery buttons:

| Topic | Payload | Does |
| --- | --- | --- |
| `<base>/activity/set` | an activity name, an activity id, `PowerOff` or `-1` | `start_activity` / `stop_activity` |
| `<base>/send_command` | `{"device": "<name>"` or `"deviceId": "<id>", "command": "<cmd>"` or `"commands": [...]`, optional `repeats`, `delay` (s) or `delay_ms`, `hold` (s) or `hold_ms`, `action`}` (no `value`: use `<base>/cmd` with the `send_command` action, 10.3, for a plugin command that takes one) | the commands in order, `repeats` times, `delay` apart (0.25 s default for more than one) |
| `<base>/command/<device>/<command>` | any | one command to the device (id or name); a payload that is a plain integer is the command's `value` (plugin commands); for a Home Assistant `slider` the payload is its number and for a `select` the option's text (quoted or not, a number-looking option such as `1080` too), checked as in 12.4; any other command takes no value from the payload |
| `<base>/sync` | any | republishes every retained topic and the discovery entities |
| `<base>/remote/<n>/sleep`, `<base>/remote/sleep` (slot 1) | any | `rf_sleep` |
| `<base>/sleep_timer/set` | minutes, `1`..`240`, or `0` | starts the sleep timer for the running activity (4.4a), `0` cancels it |
| `<base>/led/set` | `green`, `amber`, `red` or `off` (any case) | saves it as the `led_mode` setting (1.9) and shows it; anything else is ignored. Publish without retain: a retained message is ignored when the broker replays it |
| `harmony/ir/pronto` | a Pronto hex code | sends it on every IR port as one press, N 3 (5.1, "Frames of a press"); the topic has no N: use `POST /api/ir-send` (5.1) or `POST /api/pronto-blast` (5.2) for one. The MQTT loop waits until the press is out (about 0.45 s for an NEC frame and 3 repeat codes) |

They answer nothing on `cmd/response`; use `<base>/cmd` for acknowledged commands.

`<base>/send_command` also reads `device_id` for `deviceId`, `dev` for `device`, `cmd` for
`command`, `num_repeats` or `numRepeats` for `repeats`, `delay_secs` or `delaySecs` for `delay`,
`delayMs` for `delay_ms`, `hold_secs` or `holdSecs` for `hold`, and `holdMs` for `hold_ms`.
`action` is `press`, `hold` or `release` (a tap otherwise); `hold` without a hold time holds the
key for 0.5 s, or taps it when the command fires once (`commandClass`, 3.5). A `HomeAssistant`
device (12.3) is found by `deviceId` only: a `device` name that matches one is
refused, `400` "address Home Assistant devices by id" on `<base>/cmd` (10.3);
the topics without a reply send nothing. A command of a `HomeAssistant` device (12.1) is refused
unless the Hub logs in to the broker with a user name and a password (`mqtt.json` `username` and
`password`): `403` on `<base>/cmd`, a log line for the topics without a reply. So is Help's
answer (`activity_help_answer`) that would send such a device's power toggle; activities, and
Help's repair of the running activity, send their Home Assistant steps (12.1). A single tap on
`<base>/cmd` is answered when the integration's result comes (12.4, as 10.3). The limits of 10.3 apply (32 commands, 50 repeats, 60 s delay, 10 s hold, 16 jobs,
300 s per job). `<base>/remote/<n>/sleep` takes slot 1 to 6 only: there is no "all remotes" topic. Home Assistant
discovery announces the sleep button of every slot.

#### MQTT-type devices
A device of type `MQTT` (or with `mqttEnabled`) is driven through the broker instead of IR or
Bluetooth: a command to it (an activity sequence, `POST /api/ir-send`, the remote, the command
channel) publishes `"1"` on its topic, then `"0"` after `mqttPulseMs` (default 1000), and raises the
`button` event (10.13) as well. The topic comes from the device's `mqttTopic` template
(default `{base_topic}/button/{device}/{command}`; placeholders `{base_topic}`, `{baseTopic}`,
`{base}` or `{root}` for the base topic, `{device}`, `{device_id}`, `{deviceId}` or `{deviceName}`
for the device, all four replaced by the device's name, not its id (the id only when the device has
no name), and `{command}` or `{button}`;
a template starting with `/` is appended to the base topic). `POST /api/device-save` stores `mqttTopic` and `mqttPulseMs`;
`POST /api/device-mqtt-test` (3.8) publishes one pulse. While the broker is down nothing is
published and the command's `device_command` event says `failed` (14.3); the sender is still answered
`ok`, as before.

#### Home Assistant discovery
With `haDiscovery` on, the Hub publishes retained discovery configs under
`<discoveryPrefix>/<component>/<ident>_<object>/config` (`ident` = the client id in lower case,
every character other than letters, digits, `-` and `_` replaced by `_`) on
every connect, on Home Assistant's birth message (`<discoveryPrefix>/status` = `online`), on
`<base>/sync` and whenever the configuration changes; turning `haDiscovery` off publishes empty
payloads to the same topics. The object ids are those of the first MQTT layer, so entities created
before v2 are kept. All entities belong to one device (identifiers: `ident` and
`harmony-ng-<hub_id>`, name = the hub name, `configuration_url` = the web UI) and use
`<base>/status` for availability:

| Entity | Reads | Writes |
| --- | --- | --- |
| select `Activity` (options `PowerOff` and the activity names) | `activity_state.activity`, mapped to the name in the template | `<base>/activity/set` |
| sensor `Activity ID` (diagnostic) | `activity_state.activity` | |
| sensor `IP Address` (diagnostic, attributes = the `hub` object) | `hub.ip` | |
| sensor `Firmware` (diagnostic) | `hub.version` | |
| sensor `IR Devices`, `IR Commands` (diagnostic) | `hub.device_count`, `hub.command_count` | |
| button `Power Off` | | `<base>/activity/set` = `PowerOff` |
| button `Sync` (config) | | `<base>/sync` |
| button `Remote 1 Sleep`, `Remote 2 Sleep` (config) | | `<base>/remote/<n>/sleep` |
| select `Front light` (config; options `green`, `amber`, `red`, `off`) | `led.mode` | `<base>/led/set` |

The harmony-ng Home Assistant integration does not use these entities; they are for installations
that drive the Hub through the MQTT integration only.

#### Command channel
Publish to `<base>/cmd`:
```json
{"id": "c7d1", "action": "start_activity", "activity": "123456"}
```
`id` is an opaque client string, echoed whole in the reply (WebSocket replies cut it to 64 bytes,
10). A request that is not valid JSON is answered `400` "malformed JSON" when an `"id"` can still
be read from it; that `id` is cut to 64 bytes on a UTF-8 character boundary (a character that does
not fit whole is left out). A request without `id`
is executed and not answered. Actions and fields mirror the WebSocket actions (section 10):
`ping`, `get_state`, `get_snapshot` (the reply carries the snapshot), `start_activity` (`activity`),
`stop_activity` (`resendOff`, 4.4), `cancel_activity`, `cancel_commands`, `send_command` (`deviceId`, `command`, `status` = `press`,
`hold`, `release` or omitted for a tap; `value`, an integer, for a single plugin command: one with a range needs
it and answers `400` "value required" without; a list or `num_repeats` with such a command is refused the
same way), `bt_key` (`key`, `keyAction`, `target`), `bt_text`,
`bt_mouse`, `rf_wake` (`slot`), `rf_sleep` (`slot`), `sync`, `ir_raw` (fields of 5.4),
`ir_capture` (`enabled`, 5.5; the reply carries `enabled`),
`update_check`, `update_status`, `update_apply`, `activity_help`, `activity_help_answer` (10.6a, 10.6b),
`device_state` (the report of 13.4 in the request itself; the reply carries the fields of its answer),
`device_power` (`device`, `power`, `dry_run`; 4.4b, 10.6d),
`get_sleep_timer` and `sleep_timer` (`minutes`, `activity`; 4.4a, 10.6e; the reply carries the timer's state),
`activity_help_list` (`activity`) and `activity_help_fix` (`device`, `fix`, `activity`, `dry_run`; 4.11, 10.6b),
`activity_key` (`slot`, `button`, `cmdAction`, 10.7f) and `favorite` (`slot`, `label`, 10.7g; both
replies carry the key's fields and `reason`), `activity_step_answer` (`answer`, `activity`, `step`; 4.3a, 10.6f), `restart_activity` (`activity`, `dry_run`; 4.3b, 10.4a).

Reply on `<base>/cmd/response`:
```json
{"type": "cmd_response", "id": "c7d1", "action": "start_activity", "ok": true, "state": "starting"}
{"type": "cmd_response", "id": "c7d1", "action": "start_activity", "ok": true, "state": "queued"}
{"type": "cmd_response", "id": "c7d2", "action": "get_state", "ok": true, "activity_state": {...}}
```
Codes and errors equal the REST ones (400 bad input, 404 not found, 409 busy for the update check,
503 a service is not running); `start_activity` and `stop_activity` during a transition take over
from it, at once or at the next step boundary (`state` `queued`), as in REST 4.3. An ack carries the fields of the REST reply as well (`count` and `duration_ms` for
`ir_raw`, the update and Help fields), on MQTT next to `ok`:
```json
{"type": "cmd_response", "id": "u1", "action": "update_check", "ok": true, "current_version": "2.3.0", "remote_version": "2.4.0", "update_available": true, "updating": false, "message": "Update available: v2.4.0 (Current: v2.3.0)", "...": "..."}
{"type": "cmd_response", "id": "u2", "action": "update_status", "ok": true, "current_version": "2.3.0", "updating": true, "update_state": "running", "update_step": "[*] Checking for unified Hub package", "...": "..."}
```
Malformed JSON is answered with `code` 400 when an `id` can be recovered, otherwise logged.

### 8.2 Wi-Fi Scanning & Configuration
#### `GET /api/wifi-scan`
Scans for nearby 2.4GHz Wi-Fi networks via `wpa_cli -i ath0 scan` and returns deduplicated APs sorted by signal strength.
- **Response `200 OK`**:
  ```json
  {
    "ok": true,
    "networks": [
      {
        "ssid": "MyHomeNetwork",
        "bssid": "7c:10:c9:b6:ae:58",
        "signal": -45,
        "channel": 1,
        "frequency": 2412,
        "security": "WPA2",
        "flags": "[WPA2-PSK-CCMP][ESS]"
      }
    ]
  }
  ```
- `ssid` is the network's real name, as `POST /api/wifi-test` and `POST /api/wifi-save` take it. A
  name that is not UTF-8 text without control bytes is listed in wpa_cli's escaped form (`Ca\xe9`),
  as in `wifi_fallbacks` (1.5); the Hub cannot join such a network through this API. An access
  point that hides its name with zero bytes is listed that way too (`\x00\x00`).

#### `POST /api/wifi-test`
Tests the connection to an AP by switching to it: the Hub writes the network to `/etc/wpa_supplicant.conf` and `/etc/wpa_supplicant.ath0.conf`, reconfigures wpa_supplicant and waits up to 12 s for the connection. When it fails, the previous file is put back and applied again, so the Hub returns to the network it was on. When it succeeds, the tested network stays saved and the Hub stays on it: a successful test is a switch. The previous network stays stored below it as a fallback (see `POST /api/wifi-save`), also after a test alone. The answer comes when the test has ended.
- **Request Body**:
  ```json
  {
    "ssid": "MyWiFiNetwork",
    "password": "WiFiPassword",
    "open": 0,
    "hidden": 0,
    "keep_password": 0,
    "country": "DE"
  }
  ```
- Optional `country`: `""` or `"00"` clears the stored country (world domain); a 2-letter uppercase ISO 3166-1 alpha-2 code (e.g. `"DE"`, `"PT"`, `"GB"`, `"US"`) tests with `country=XX` and saves it if the test succeeds. Omitting `country` preserves the stored value.
- **Response `200 OK`**: `{"ok": true, "message": "Wi-Fi test connection successful"}`
- **Response `400 Bad Request`**: `{"ok": false, "error": "Incorrect Wi-Fi password"}`. The Hub reports a wrong password when the key handshake starts and fails twice, or never completes. Other texts: `"Wi-Fi network not found (check the name; 2.4 GHz networks only)"` (the network was never seen), `"Connection timed out (AP unreachable or handshake failed)"`, `"Another Wi-Fi test is running, try again in a few seconds"`, and the reason when the SSID or the password cannot be used (see `POST /api/wifi-save`).

#### `POST /api/wifi-save` or `POST /wifi`
Saves Wi-Fi credentials to `/etc/wpa_supplicant.conf` and `/etc/wpa_supplicant.ath0.conf`.
`apply` defaults to `save`: the settings are written but not applied, and the answer's `message` is then `"Wi-Fi settings saved"`. When `apply` is `reconfigure`, `apply`, `1` or `reboot`, the Hub first tries the network the way `POST /api/wifi-test` does (the files are rewritten, and put back when the connection fails), unless `force` is true, which skips the test. If the test connection fails, the switch is rejected and existing settings are preserved. `reboot` restarts the Hub after the save; the other three reconfigure wpa_supplicant.
- **Request Body**:
  ```json
  {
    "ssid": "MyWiFiNetwork",
    "password": "WiFiPassword",
    "apply": "reconfigure",
    "keep_password": 1,
    "open": 0,
    "hidden": 0,
    "force": 0,
    "country": "DE"
  }
  ```
- Optional `country`: `""` or `"00"` clears the stored country; a 2-letter uppercase ISO code tests and sets `country=XX` atomically with the network when `apply` tests the connection (`reconfigure`, `apply`, `1`, `reboot` without `force`). Passing a `country` that differs from the stored one with `apply: "save"` or `force: 1` is refused with `400` (`"apply the country with POST /api/wifi-country"`). Omitting `country` preserves the stored value.
- **Response `200 OK`**: `{"ok": true, "message": "Wi-Fi settings verified and applied"}`
- **Response `400 Bad Request`**: `{"ok": false, "error": "Wi-Fi test connection failed: Connection timed out (AP unreachable or handshake failed). Settings not changed."}`
- **Response `409`**: another Wi-Fi test, save or forget runs (`"Another Wi-Fi test is running, try again in a few seconds"`); nothing was written.
- **Response `500`**: the two files could not be written.
- **The previous networks**: a save (or a successful test) does not delete the network stored
  before: it stays as a fallback of lower priority, which wpa_supplicant joins when the new one
  is not there (the Hub scans every few minutes while on a fallback, to go back). At most two
  are kept: the network used before (the one the Hub is connected to, when it is stored; else
  the one of highest priority), and a 2.4 GHz one when neither of the two is (a network stored
  before the band tags counts as 2.4 GHz; a network saved without a test through the USB
  adapter, band unknown, is taken for a 5 GHz one), so the built-in radio always has a network
  after a USB Wi-Fi adapter is unplugged. An open network is never kept. They are listed in
  `wifi_fallbacks` of `GET /api/network-status`; `POST /api/wifi-forget` removes one.
- **`keep_password`**: with an empty password, the key stored for the network named in `ssid`
  is used (the file holds the fallbacks' keys too). When none is stored for it: `400`
  `"No password is stored for this network: enter its password"` (also on `POST /api/wifi-test`).
- **Values**: the SSID and the password are written as typed (wpa_supplicant reads a quoted value without escapes). Refused with `400` and the reason: an SSID that is empty or longer than 32 bytes, a password outside 8 to 63 characters (unless the network is open, or the password is the 64 hex digit raw key, which is written unquoted), and a line break or another control character in either.

#### `POST /api/wifi-country`
Sets or clears the Hub's Wi-Fi regulatory country code (`country=XX` in `/etc/wpa_supplicant.conf` and `/etc/wpa_supplicant.ath0.conf`). Admin only.
When `wpa_supplicant` is running, applies the country via `wpa_cli set country` + `reconfigure` and, if Wi-Fi was connected before, waits for the link to return to `COMPLETED`; if the link fails to reconnect (for example, choosing `US` while connected on channel 13), the previous files and country are restored and `400` is returned. If the requested country already matches the stored one, returns `200` as a no-op without reconfiguring or dropping Wi-Fi.
- **Request Body**: `{"country": "DE"}` (`""` or `"00"` clears the stored country back to the default world domain)
- **Response `200 OK`**: `{"ok": true, "country": "DE"}` (`"country": ""` when cleared)
- **Response `400 Bad Request`**: invalid country format (`"country must be empty, 00, or a 2-letter ISO code (e.g. US, GB, DE)"`), or `"Wi-Fi connection failed with this country setting; previous country restored"`.
- **Response `409 Conflict`**: another Wi-Fi test, save or forget runs (`"Another Wi-Fi test or save is running, try again in a few seconds"`).
- **Response `500 Internal Server Error`**: `"Could not save Wi-Fi country (flash full?)"`, `"Could not back up the Wi-Fi configuration (flash full?)"`, `"Could not write the Wi-Fi configuration (flash full?)"`, `"Wi-Fi configuration is too long"`, or `"Out of memory"`.

#### `POST /api/wifi-forget`
Removes a stored fallback network (one listed in `wifi_fallbacks` of `GET /api/network-status`)
from both wpa_supplicant files and from the running wpa_supplicant (by its network id, so the link
stays up). The SSID is the name's text, or the escaped form `wifi_fallbacks` shows for a name
that is not UTF-8 text. Admin only.
- **Request Body**: `{"ssid": "OldNetwork"}`
- **Response `200 OK`**: `{"ok": true, "message": "Wi-Fi network forgotten"}`
- **Response `400`**: no SSID, or the SSID is the Hub's own network (the first one: save another
  network to replace it) or the network the Hub is connected to now.
- **Response `404`**: that SSID is not stored. **`409`**: a Wi-Fi test, save or forget runs. **`500`**:
  the files could not be written (both keep their content).

#### Wi-Fi over USB (no HTTP)
A computer on the Hub's USB port can read and set the Wi-Fi network with the stock USB HID file
protocol (`/sys/wifi/connect`), answered by `hub_usbwifi`: `tools/set_wifi_usb.py`, or
`tools/harmony_hid.py` `provision_wifi()` / `get_wifi_status()`. It tests the network the way
`POST /api/wifi-save` with `apply` does (same code, same rules for the values) and shares its
one-at-a-time lock: a web UI test while a USB attempt runs gets `"Another Wi-Fi test is running,
try again in a few seconds"`, and the other way round. Protocol and limits:
[ETHERNET_AND_NETWORK_SETUP.md](ETHERNET_AND_NETWORK_SETUP.md) section 5. It is on by default and
answers any computer on the port without a login; `usb_wifi_setup: false` in
`POST /api/ethernet-save` (8.3) turns it off.

### 8.3 USB Ethernet Configuration
#### `POST /api/ethernet-save` or `POST /ethernet`
Configures USB Ethernet interface mode (DHCP or static IP). Every save rewrites the whole
`ethernet.conf`; nothing is merged with the stored file. A field left out gets its default, not
its stored value: `eth_enabled` and `eth_fallback_wifi` become on, `eth_mode` `dhcp`,
`eth_netmask` `255.255.255.0`, `eth_ip`, `eth_gateway` and `eth_dns` empty (in `dhcp` mode an
address that is not a valid IPv4 address is stored empty too; in `static` mode it is refused, see
`400` below). Send every field each time. The one exception is `usb_wifi_setup`: left out, it
keeps its stored value (the web UIs send it only after reading the stored value, so an older client cannot turn it back on). The settings are
applied (`network_manager.sh apply`) only when `apply` is `apply`, `1`, `reconfigure` or
`restart`; without it they take effect at the next boot (a services restart does not run the network boot again), except what the network monitor reads from `ethernet.conf` at each of its 3 s cycles.
- **Request Body**:
  ```json
  {
    "eth_enabled": true,
    "eth_fallback_wifi": true,
    "eth_mode": "dhcp",
    "eth_ip": "192.168.1.100",
    "eth_netmask": "255.255.255.0",
    "eth_gateway": "192.168.1.1",
    "eth_dns": "192.168.1.1",
    "apply": "apply"
  }
  ```
- **Response `200 OK`**: `{"ok": true, "message": "Ethernet configuration saved"}`, with `"trial_seconds": 120` when the save brings a new fixed address: it is tried first (below).
- **Trial of a fixed address**: a save whose mode, address, netmask or gateway is a new fixed one keeps the previous settings beside the new ones. The new ones are tried when they are applied, or at the next boot after a save without `apply` (until then the Hub goes on with the previous ones). The address is kept as soon as the gateway answers from it, or a device of the network opens a connection to the Hub there (any request, also one without a login; the Hub itself does not count). Without either in 2 minutes, the Hub goes back to the previous settings, all of them, by itself. Without `eth_gateway` only a connection keeps the address. An address another device already uses is given up at once. A Hub that restarts or loses power during the trial starts with the previous settings. A client needs to do nothing: `eth_trial` in `GET /api/network-status` (1.5) tells the result. `dhcp` mode is not tried.
- **Response `409`**: an address is on trial (`"The Hub is trying a new address, try again in a few seconds"`). Nothing is saved.
- **Response `400 Bad Request`** (static mode only): an invalid address, an address a host cannot use (0.x, 127.x, 224.x and above), a netmask that is not a mask, the network or broadcast address of the subnet, a gateway outside the address's subnet or equal to the address, or a DNS entry that is not an IPv4 address (`eth_dns` may list several, separated by spaces or commas). Nothing is saved. A static address is used on Wi-Fi as well as on Ethernet.
- `eth_enabled` (default `true`) off: the Hub does not start Ethernet (a standard Hub keeps its USB port in device mode). `eth_fallback_wifi` (default `true`): the address (static, or the DHCP lease) moves to Wi-Fi when the Ethernet link is lost (two checks in a row, 3 to 6 seconds) and a Wi-Fi network is stored. `false`: it stays on Ethernet and the Hub is offline until the link is back; a Hub that starts without an Ethernet link still uses Wi-Fi.
- `usb_wifi_setup` (default `true`, stored as `USB_WIFI_SETUP`; left out = unchanged): Wi-Fi setup over USB ("Wi-Fi over USB" above). `false` refuses every USB request at once (status read included); the next start of the Hub services or boot then starts no `hub_usbwifi`, and the boot no longer waits for a computer on the USB port, so Ethernet over USB starts as it did before this setting existed. Turning it back on takes effect at the next start of the Hub services or boot. With it off and the Hub on no Wi-Fi network, the way back is an Ethernet adapter (when Ethernet over USB is on) or a factory reset.
- `usb_wifi_adapter` (default `false`, stored as `USB_WIFI_ADAPTER`; left out = unchanged; Linux 6.18 system): a USB Wi-Fi 5 adapter (MediaTek MT7610U/MT7612U, Realtek RTL8811AU/8812AU/8821AU/8811CU/8821CU/8812BU/8822BU) plugged in at boot becomes the Hub's Wi-Fi, with 5 GHz networks, and the USB port stays a USB host for that boot. Takes effect at the next boot. Unplugged at runtime, the Hub goes back to its built-in 2.4 GHz Wi-Fi on the stored networks (a 2.4 GHz network is always kept as a fallback when a network is saved, 8.2), and the USB port back to device mode when nothing else is plugged in.

---

## 9. Backup, Import & Export

### 9.1 Export Configuration
#### `GET /export/{target}`
Exports complete hub configuration bundle or individual configuration elements.
- Targets (any other name answers `404 "Export target not found"`; `hub_id` is only a section of
  `bundle`, not a target of its own, and `GET /export/hub_id` answers that `404`). A single target
  is sent as a file download; when its file does not exist the answer is still `200`, with a
  placeholder (`[]`, `{}`, an empty mapping, or a comment line for the text files):
  - `bundle` (Full JSON snapshot of devices, activities, settings, MQTT, network, mappings, keys:
    one object with `version` (1), `timestamp`, one member per target below whose file exists,
    under the target's name (`devices`, `activities`, `settings` and `mqtt` are always there, empty
    when the file is missing), `hub_id` when the Hub has that file and `ha_icons` (the icons chosen
    for the Home Assistant levels, 12.6) when there are some. The passwords and keys are
    left out unless the request asks for them ("Secrets" below); with them it also has `wifi`,
    `auth`, `users`, `bt_host_profiles` (what each Bluetooth host paired the Hub as, text) when
    they exist, and `btstack_keys`, the Bluetooth link keys as base64. The header `X-Checksum-CRC32` carries the CRC32 of the body)
  - `devices`
  - `activities`
  - `settings`
  - `mqtt`
  - `network` (also `ethernet`)
  - `wifi`
  - `bluetooth`
  - `bt_remote_map` (also `remote-mapping`)
  - `remote_slot1_map` to `remote_slot6_map`
  - `rf_slot_map` (text: which radio pipe each slot is, six different numbers from 1 to 6, such
    as `1 4 3 2 5 6`; `1 2 3 4 5 6` when the Hub has no table file. A bundle leaves out a file
    that is no such table, which hub_rf ignores as well). `hub_rf` reads it at its start: after
    an import that changes it, hub_daemon asks hub_rf to restart (`POST /api/rf/restart`), which
    it does once no config push, update or pairing runs; `init.sh` starts it again within
    seconds, and the remotes are off the air for that time. Before it ends, hub_rf moves each
    remote's version file, battery and settings file (`remote_slot<N>_config.json`) to the slot
    its radio pipe now is, so the new hub_rf shows every remote with its id and version in its
    new slot and the next config push sends each remote its own settings. An import whose table equals the one
    in use does not restart hub_rf. When hub_rf is not running the table applies at its next
    start. It names the pipes of this Hub's radio: on another Hub, or after remotes were paired
    again, it puts the maps on other remotes.
    `POST /api/rf/restart` (answer `202 {"ok":true,"status":"restart_scheduled"}`) is a route of
    hub_rf's loopback API, and hub_daemon's `/api/rf/` proxy on port 8089 passes it on too: there
    it needs an administrator (any client while authentication is off), as the unpair route does.
  - `users` (the web UI accounts)
  - `ui_remote_layout` (also `ui-remote-layout`)
  - `auth`
- Only one export or import runs at a time: another one meanwhile is answered `409`.
- **Secrets** (capability `backup_secrets`): `bundle`, `devices` and `mqtt` leave the passwords and
  keys out. `?secrets=1` includes them, as every export did before this capability; any other value
  leaves them out.
  - Left out as a whole, from a bundle: `wifi`, `auth` and `users` (the password hashes),
    `btstack_keys` and `bt_host_profiles`.
  - Left out of `mqtt`: `password`.
  - Blank (`""`) in `devices`: `httpPassword` and `httpToken` of a device and of a combined device's
    `http`; the value of an entry of `httpHeaders`, of a device or a command, and the plugin settings
    (`config` and `plugins`, 3.2), when it holds a credential: a field of type `password` in the
    plugin's manifest, or a name with `authoriz`, `cookie`, `token`, `secret`, `passw`, `passphrase`,
    `psk` or `credential` in it, or that ends in `auth`, `key`, `pin` or `pwd`.
  - Such a file has the root member `secrets_left_out`, the list of what the Hub had and the file
    has not (`[]` when it had nothing). A file with the secrets has no such member:
    ```json
    "secrets_left_out": [
      {"section": "wifi"},
      {"section": "mqtt", "field": "password"},
      {"section": "devices", "id": "50", "name": "Amplifier", "field": "httpPassword"},
      {"section": "devices", "id": "50", "name": "Amplifier", "command": "Mute", "field": "httpHeaders.X-Api-Key"},
      {"section": "devices", "id": "52", "name": "TV", "field": "config.client_key"}
    ]
    ```
    `field` starts with `http.` in a combined device's `http`, and with `plugins.<plugin id>.` for a
    plugin after the first.
  - **What stays in the file**: a key typed by hand into free text, such as the path or body of an HTTP
    command, the payload of a TCP command or the address of a `stateProbe`: the Hub cannot tell it
    from other text. So does a plugin setting of type `password` under another name while its plugin
    is not installed. Read a file before you share it.
  - The single targets `wifi`, `auth` and `users` are always complete: they are nothing else.
  - A `devices` or `mqtt` file that is not valid JSON is empty in a bundle without secrets, and answers
    `500` as a single target.
  - No export holds the access tokens (11), the data plugins store themselves or the pinned TLS
    certificates. `tools/backup_hub.py` copies all of `/data/harmony` over SSH, secrets included:
    use it for a full copy.

### 9.2 Import Configuration
#### `POST /import`
Imports and atomically applies configuration files or full bundle (`target` `bundle`, or `all`
as the new web UI calls it). The stored `HomeAssistant` devices (12.3) stay, after the imported
devices; those in the imported file are ignored. On a Hub with no `HomeAssistant` device and no
stored instance, the file's `HomeAssistant` devices that have `ha.key` are taken instead, with
their ids and out of the export until the first catalog (12.3 "Import on a Hub without them").
An imported device whose name equals, without case, the name or id of a stored `HomeAssistant`
device, whose id is the id of one, or whose id is one of `haRetiredIds` (12.2), refuses the
import (`400`, nothing changed); the `error` names every such id at once, in up to three groups
(ids of Home Assistant devices, ids that named one, names of one), and says what to change. The imported device is not given another id: the file's
activities and key maps, and automations outside the Hub, name it by that id. To restore such a
file, give the device another id in the file (and in the sections that name it), or remove the
`HomeAssistant` device from the export in Home Assistant and forget the instance (12.6) first. `409` "catalog being applied" while a Home Assistant catalog is applied. An import of the accounts that turns authentication on also answers
`auth_enabled` and `to_check`, the accounts and access tokens to check (11.1).
- **Request Body**:
  ```json
  {
    "target": "bundle",
    "payload": {
      "devices": {...},
      "activities": {...},
      "settings": {...}
    }
  }
  ```
- `target` is `bundle` or one of the single export targets of 9.1 (`payload` = that file's
  content). In a bundle the Wi-Fi (`wifi`) and Ethernet (`network`) sections are skipped unless
  the request has `"restore_network": true` (top level, next to `target`), so a restore does not
  cut the Hub off a network it is reached on. A bundle may be sent as the `payload` object, as
  `payload` text, or as the top-level object itself (the bundle's members next to `target`).
- **Secrets**: a file with `secrets_left_out` (9.1) never clears a password or key of the Hub in
  silence. `secrets_left_out` itself is not stored.
  - A section it left out as a whole is not written: the Hub keeps its own.
  - A blank secret of a device or of `mqtt` takes the value the Hub has for the same one (the same
    device id, command and field), but only when it still goes to the same place: the same address,
    port, TLS settings, `httpAuthType` and `httpUser` for HTTP, all other settings the same for a
    plugin, the same host, port and `username` for MQTT. A stored password is never sent to an
    address that came with a file. A value typed into the file is used.
  - A file without `secrets_left_out`, such as every one from before the capability, is written as it is.
  - The answer has `secrets` when there is anything to say, with entries as in 9.1:
    `{"secrets": {"kept": [...], "missing": [...], "removed": [...]}}`. `kept`: not in the file, the Hub
    kept its own. `missing`: not in the file and not on the Hub (or for another address): to be
    entered again, or the Bluetooth device paired again; those are always missing on a Hub with
    another `hub_id`. `removed`: stored before the import, and gone with what it replaced.
  - Firmware without the capability ignores `secrets_left_out`: it clears the MQTT password and those
    of the devices with such a file (the Wi-Fi, the accounts and the Bluetooth keys stay). Update the
    Hub first, or restore a file with the secrets there.
- A bundle's `btstack_keys` (base64, as exported) is restored as the Bluetooth link key file; it is
  refused, with the whole import, when it is not valid base64 or 200000 bytes or more. Hubs up to
  4.0.1 exported it with `A` where base64 has `=`, which decodes to 1 or 2 zero bytes after the
  last entry. They are taken off, so the restored file is the exported one (BTstack would
  otherwise drop them only when it next rewrites the file).
- After a bundle import the Hub reloads its configuration, marks the remotes' configuration as
  waiting for a push and tells `hub_btstack` to reload its map. An import of a bundle, of `auth`
  or of `users` ends every session.
- Restored `settings` and `mqtt`, alone or in a bundle, apply at once, as after their own saves (1.9,
  8.1): no restart is needed, and the Hub connects to the MQTT broker again.
- Every section is checked before anything is written: `devices` must be an object with a `devices`
  array, and the `inputs` of a device the import writes (not one it leaves out, such as a device of
  type `HomeAssistant` without `ha.key`, 12.3) must follow the rules of a save (3.2): one that a save would
  refuse refuses the import (`400`, `"Import refused, nothing was changed: device 3: inputs[1]
  \"X\": command \"Nope\" is not a command of the device"`); a valid list is stored in its checked
  form; `activities` an object with an `activities` array, and `settings`, `mqtt`, `bluetooth`,
  `bt_remote_map`, `remote_slot1_map` to `remote_slot6_map`, `ui_remote_layout`, `users` and `ha_icons` JSON objects
  (sent as objects, or as strings that parse completely). `rf_slot_map` must be text with six
  different numbers from 1 to 6 (written as `a b c d e f`). A `users` section that turns
  authentication on (`auth_enabled` true or missing) must hold an admin account with a password or
  hash, or nobody could sign in: the `{"users": []}` that `GET /export/users` answered on a Hub
  without accounts before the capability `backup_secrets` is refused (it now also has
  `"auth_enabled": false`, which is accepted). `network`, `wifi`, `auth` and `hub_id` are
  text files and are written as sent. An empty `devices` or `activities` list in a bundle (what an
  export holds when the file could not be read) is skipped.
- The new files are written under temporary names first and then renamed into place.
- `stateSource` and `stateProbe` of the imported devices are not checked as a save checks them
  (3.2). The loader checks them when it reads the new `devices.json` (13.1): a device whose source
  it cannot have, a `probe` without a usable target and every `probe` past the 32nd run as
  `assumed`, and each is logged once.
- **Response `200 OK`**: `{"ok": true, "message": "Restored successfully"}`
- **Response `400`**: a section is not valid; nothing was written:
  `{"ok": false, "error": "Import refused, nothing was changed: 'devices' is not valid"}`.
  An unknown `target`, or a single target without `payload`, answers
  `{"ok": false, "message": "Import failed"}`.
- **Response `413`**: the `devices` or `activities` section would be 1,000,000 bytes or more as the
  Hub writes it (3.6, measured after the Hub's own clean-up, which for example stores every code
  as both `keyCode` and `raw`), or a `bt_remote_map`, `remote_slot1_map` to `remote_slot6_map` or
  `ui_remote_layout` section 262144 bytes or more as written (the limit of their saves, 7.6, and
  of their readers); nothing was written, and no other section of a bundle is applied.
  `devices` and `activities` are written in the Hub's own layout (indented, as every later save
  writes them), the map and layout sections compact, also one sent as (indented) text: a map
  exported on its own (9.1) that is over the limit only because it was stored indented restores.
  A bundle from a Hub that was already over a limit restores once the section over it (`devices`,
  `activities`, or a map or layout section) is taken out.
- **Response `500`**: a file could not be written.

### 9.3 Encrypted backups to a GitHub gist
The Hub can upload its full backup (9.1, with the passwords and keys: `secrets=1`) to one **secret**
gist of the owner's GitHub account, encrypted with a passphrase. Users: `docs/GIST_BACKUP.md`.
Every route is for admins only (not in the table of 11.5). Firmware without these routes answers
`404`; the web app then hides the section.

- **Kept on the Hub** in `/data/harmony/backup_gist.json` (mode `600`, in no export; a copy of the
  whole `/data/harmony` folder, as `tools/backup_hub.py` makes, holds it in clear):
  the token, the passphrase, the gist's id and address, the token's GitHub login and the list of
  the backups. No answer carries the token or the passphrase.
- **Each backup is one file of the gist**, named `harmony-ng-<auto|manual>-YYYYMMDD-HHMMSS.json`
  (UTC; `-2`, `-3` … for a second one in the same second), with this envelope:
  ```json
  {"format": "harmony-ng-backup", "version": 1, "encryption": "PBKDF2-HMAC-SHA256 + AES-256-GCM",
   "created": 1800000000, "kind": "manual", "data": "<base64>"}
  ```
  `data` is `"HNGBAK1\0"` (8 bytes), the iterations (4 bytes, big endian; 200000), a salt (16
  random bytes), a nonce (12 random bytes), the bundle's JSON encrypted with AES-256-GCM, and the
  16-byte tag. The key is PBKDF2-HMAC-SHA256(passphrase, salt, iterations, 32 bytes); the first 40
  bytes are the additional data, so a changed header fails like a wrong passphrase. WebCrypto
  (`deriveKey` PBKDF2, `decrypt` AES-GCM with the tag after the ciphertext) and Python's
  `cryptography` (`AESGCM`) read it as it is. `hub_fetch --seal` / `--open` do it on the Hub
  (`backup_seal.c`); a file asks for at most 5000000 iterations.
- **Automatic backups** (`enabled`, `schedule` `daily` or `weekly`): the first at the next check
  after they are turned on (once a minute), then once a period; not before the Hub's clock is set;
  a failed try waits an hour, or a day when GitHub refused the token (`401`, expired or revoked)
  and no new one was saved. The time of a try is saved before its upload; when that fails nothing is
  uploaded, and the Hub keeps the try in memory and reports it in `last_error`. One whose configuration (the bundle without its
  `timestamp`) did not change since the last upload is not uploaded, once the Hub has read that the
  gist is still there; deleting a backup makes the next automatic one go up. The newest **10**
  stay: an upload that would make an 11th removes the oldest automatic file in the same request;
  when GitHub refuses that (a file already removed there), the new file goes up alone and each old
  one is removed on its own.
- **Manual backups** (`POST /api/backup/gist/run`): at most **10**, never replaced or removed by
  the Hub, also uploaded when nothing changed. With 10 a new one is refused until one is deleted.
- **GitHub keeps every revision of a gist**, also of files removed from it: a removed backup can
  still be read in the gist's history (with the passphrase). Deleting the whole gist on GitHub is the
  only way to remove that history. A gist deleted on GitHub is noticed at the next upload: the Hub
  makes a new one, and the list starts again. GitHub answers `404` to a write also when the token
  lacks the gist scope; the Hub then reads the gist (`GET /gists/{id}`, with the token and, on a
  `404`, without it: anyone can read a secret gist by its id) and drops the gist and its list only
  when both reads answer `404`, and the old id stays until the new gist exists.
- **The token** needs only the `gist` scope (classic token), or *Gists: read and write* (fine-grained).

#### `GET /api/backup/gist`
`{"enabled", "schedule", "has_token", "has_passphrase", "owner", "gist_id", "html_url",
"auto_keep": 10, "manual_max": 10, "manual_count", "running", "last_try", "last_ok", "last_error",
"next_auto", "files": [{"name", "manual", "time", "size", "label"?}]}` (times in Unix seconds; 0:
never).

#### `POST /api/backup/gist`
Any of `{"token", "passphrase", "enabled", "schedule", "forget"}`. A token is checked with GitHub
(`GET /user`) before it is stored: `400` when GitHub refuses it, `502` when GitHub cannot be reached.
A token of another account starts a new gist. A passphrase needs 8 to 256 characters; a new one is
used from the next backup on (the next automatic one goes up even when nothing changed), older files
keep the one they were made with. `enabled: true` needs a token and a passphrase (`400`).
`forget: true` clears everything kept on the Hub; the gist stays on GitHub. `409` while a backup
runs. Answers the status as `GET`, with `"ok": true`.

#### `POST /api/backup/gist/run`
`{"label"?}` (up to 63 bytes): a manual backup, in the background: `202`, then `running` in the
status until it is done; the result is in `last_ok` / `last_error` and the list. `409` with 10
manual backups or while one runs, `400` without a token or passphrase, `503` without `hub_fetch`.

#### `POST /api/backup/gist/delete`
`{"name"}`: removes the file from the gist and the list (a file GitHub no longer has is removed from
the list as well). A gist cannot be empty: with its last file the whole gist is deleted, its earlier
revisions too, and the next backup makes a new one. While it runs, `running` is true and no backup starts. `404` for a name not in
the list, `502` when GitHub refuses (also a token without the gist scope: the list stays) or cannot
be reached, `409` while a backup runs, `500` when the list could not be saved on the Hub.

#### `POST /api/backup/gist/restore`
`{"name", "passphrase"?}`: downloads the file (`gist.githubusercontent.com`), opens it with the
stored passphrase or the one given, and answers `{"ok": true, "bundle": {...}}`. Nothing is
restored: the client sends the bundle to `POST /import` (9.2) after its own checks. `422` for a
wrong passphrase (a file made with an earlier one: give that one), `404`, `502`.

#### `POST /api/backup/decrypt`
`{"file": {envelope}}` or `{"text": "<envelope as text>"}`, and `"passphrase"`: an encrypted file
(downloaded from the gist) opened, `{"ok": true, "bundle": {...}}`. The body may be up to 3 MB (the
envelope of a 2 MB bundle). `400` for a file that is no envelope (or of a newer `version`), or a
passphrase of fewer than 8 or more than 256 characters (also for `restore`), `422` for a wrong
passphrase.

---

## 10. WebSocket Protocol (`/ws` or Port 8089)

Connect via WebSocket to `ws://<hub_ip>:8089/ws`. In normal operation nothing listens on port 80. The upgrade is recognised by its `Upgrade: websocket` header, on any path. The Hub serves at most 16 WebSocket clients, ports 8089 and 8088 together: a further upgrade is answered `503`.

A client frame may arrive in several pieces; the Hub acts on it once it is complete. A frame longer than 4095 bytes (65535 on port 8088, and for an `ha_catalog` or a `device_state` report on a connection that upgraded with an admin token while authentication is on, as the Home Assistant bridge does, 12.1) closes the connection, and only complete frames count as traffic for the keepalive (10.15).

**Replies.** A reply carries the request's `msgId` when it is a number other than 0, and the request's `id` when it is a text (cut to 64 bytes on a UTF-8 character boundary: a character that does not fit whole is left out), so `id` works as a request id as on MQTT (8.1). An `ack` always has `ok`; a failed one also has `code` (the status the REST route would give) and `error`:
```json
{"type": "ack", "action": "bt_key", "msgId": 7, "ok": false, "code": 503, "error": "Bluetooth stack not running"}
```
An action the Hub does not know is answered `{"type": "ack", "action": "<action>", "ok": false, "code": 400, "error": "unknown action"}`.

### Client-to-Server Messages

#### 10.1 Ping / Heartbeat
```json
{
  "action": "ping",
  "msgId": 1
}
```
**Response**:
```json
{
  "type": "pong",
  "msgId": 1,
  "activity": "-1",
  "state": 0
}
```

#### 10.2 Query State
```json
{
  "action": "get_state",
  "msgId": 2
}
```
**Response**:
```json
{
  "type": "activity_state",
  "msgId": 2,
  "activity": "123456",
  "state": 2,
  "stateName": "running",
  "busy": false,
  "sending": false,
  "queued": null
}
```

#### 10.8a Full State Snapshot
```json
{
  "action": "get_snapshot",
  "msgId": 8
}
```
**Response**: a `snapshot` message (10.14) with the same `msgId`, and the request's `id` cut as in
every reply (10). One is also sent, without `msgId`, as the first frame after the upgrade.

#### 10.3 Send Device Command
```json
{
  "action": "send_command",
  "deviceId": "70321456",
  "command": "Mute",
  "msgId": 3
}
```
Multiple commands or repeats can be queued as an array:
```json
{
  "action": "send_command",
  "deviceId": "70321456",
  "command": ["VolumeUp", "VolumeDown"],
  "num_repeats": 2,
  "delay_secs": 0.2,
  "hold_secs": 0.0,
  "msgId": 3
}
```
- `deviceId` (also `device_id`, `device` or `dev`): the device id or its name.
- `command` (also `commands`): one name or a list of up to 32 (names after the 32nd are dropped
  without an error).
- `num_repeats` (also `repeat` or `repeats`): times through the list, 1 to 50, default 1.
- `delay_secs` (also `delay`): seconds between commands, at most 60; default 0.25 for a list or
  repeats, and two sends of a job are never less than 0.1 s apart. `hold_secs` (also `hold`):
  seconds a key is held before its release, at most 10.
- `cmdAction` (also `status`, `action_type` or `btnAction`): `press` (or `down`), `hold` (or
  `repeat`), `release` (or `up`); anything else or nothing is a tap. In a list or with repeats,
  `press` and `hold` without `hold_secs` are sent as taps.
- `ir_send` is another name of this action.
- A single command with no repeat or hold is sent at once, unless a job is still running. A
  `hold` of a Home Assistant command (12.4) is never queued: it goes to its held key at once,
  also while a job runs, so nothing steps after the release.
- `live` (optional): `true` sends such a single command as a person's press, as `live` of
  `POST /api/ir-send` (5.1). A list, repeats, holds and a command queued behind a job are never
  live.

**Response**:
```json
{
  "type": "ack",
  "action": "send_command",
  "ok": true,
  "msgId": 3
}
```
A list, repeats or a hold run as a job of the command sequencer, one job after the other (at most
16 jobs, the running one included). The ack of a job carries `"state": "started"`, or `"queued"` when another job runs
first. A job may last at most 300 s (commands x repeats x (gap + hold)); a longer one is refused
with code 400. Errors: 400 without `deviceId` or `command`, 400 `address Home Assistant devices
by id` when `device` is the name of a `HomeAssistant` device (12.3), 404 unknown device or
command, 409 queue full (and `not exported by Home Assistant`, and `The command has no code to
send` for an infrared command without a code sent at once, 5.1), 500 `IR transmit failed` for a
single command that could not be sent. A single tap to a `HomeAssistant` device (12.4) sent at
once (no job running, or with a `value` or a `by`) is acked when the integration's result comes, within 2 s, by the main loop: `200`, `502` with its `error`,
`504` "Home Assistant did not answer", `503` "Home Assistant not connected"; `value` (for a
`slider` a number from 0 to 1, for a `select` one of its `options`) is checked first (`400`
"value required", "value out of range"), and a `slider` may take `by` instead (12.4 "Steps"). A list, repeats and holds are acked at once; a list that
names a `slider` or `select` command is refused (`400` "value required"), and so is a list,
repeats or a hold with a `by` (`400` "by takes a single command"). A single tap without
a `value` or a `by` while a job runs is queued behind it and acked at once (`"state": "queued"`).

#### 10.4 Start Activity
```json
{
  "action": "start_activity",
  "activity": "123456",
  "msgId": 4
}
```
**Response**:
```json
{
  "type": "ack",
  "action": "start_activity",
  "ok": true,
  "msgId": 4,
  "state": "starting"
}
```
`activity` names the activity (`id` is taken only when there is no `activity` and it names a
configured activity; as the request id it is then also echoed in the reply). `state` is `queued`
when the start waits for the next step boundary (REST 4.3). Errors: `400` `activity required`, `404`
`Activity not found` for an unknown activity, `409` for an activity with a step this Hub cannot run, with the text of
4.3 (`startSequence[3]: unknown step type "Loop"`), `500` `could not build the transition`.

#### 10.4a Restart the Running Activity
```json
{
  "action": "restart_activity",
  "activity": "123456",
  "msgId": 7
}
```
`activity` is optional (the running one). The REST route 4.3b with the same fields (`dry_run`
too) and codes; the ack carries its fields:
```json
{"type": "ack", "action": "restart_activity", "ok": true, "msgId": 7, "activity": "123456", "state": "starting"}
```
Errors: `409` `Interlock busy` or `Activity is not running`, `500`. Capability `activity_restart`.

#### 10.5 Stop Activity / Power Off
```json
{
  "action": "stop_activity",
  "msgId": 5
}
```
`power_off` is another name of this action.
**Response**:
```json
{
  "type": "ack",
  "action": "stop_activity",
  "ok": true,
  "msgId": 5,
  "state": "stopping"
}
```
`state` is `queued` when the power off waits for the next step boundary (REST 4.3). An optional `"resendOff": true` asks, while the
Hub is already off, to send the discrete power offs again, no switch (4.4); without it a power off
while off does nothing.

#### 10.6 Cancel Activity / Interlock Reset
```json
{
  "action": "cancel_activity",
  "msgId": 6
}
```
`reset_interlock` is another name of this action.
**Response**:
```json
{
  "type": "ack",
  "action": "cancel_activity",
  "ok": true,
  "commandsCancelled": 0,
  "msgId": 6
}
```
`cancel_activity` also drops the command jobs of 10.3 (`commandsCancelled` = how many; a held
command is released first). `cancel_commands` drops the jobs only, with the same reply; it needs
the rights of `send_command`.

#### 10.6a Firmware Update Check, Status and Install
`update_check` runs the check of `POST /api/update-check` (optional `repo`, `token`,
`remote_version`, as there) and answers with the fields of `GET /api/update-status` read after the
check, plus the check's `message`. The check runs `update.sh check` or downloads the published
version, which takes seconds: the action runs it on a thread and the reply comes when it ends
(other actions are answered meanwhile). One check at a time; another request meanwhile gets
`409`. `update_apply` starts `POST /api/update-apply` (optional `repo`, `token`) and answers at
once with its `status` (`applying`), `message` and `update_run`, or `409` while an update is already running;
the Hub restarts its services when the update is installed. Both are admin actions, like their REST endpoints.
```json
{"action": "update_check", "msgId": 41}
```
**Response** (when the check ended):
```json
{
  "type": "ack",
  "action": "update_check",
  "ok": true,
  "msgId": 41,
  "current_version": "2.3.0",
  "remote_version": "2.4.0",
  "update_available": true,
  "updating": false,
  "message": "Update available: v2.4.0 (Current: v2.3.0)",
  "commit": "...", "firmware": "...", "local_version": "...", "build_time": "..."
}
```
`update_apply` during an activity switch is refused like the REST request (2.3), with the same
fields:
```json
{"type": "ack", "action": "update_apply", "msgId": 42, "ok": false, "code": 409,
 "error": "An activity switch is running: start the update again when it has finished",
 "status": "activity_switch", "busy": true, "sending": true, "queued": null}
```
`update_channel` is `POST /api/update-channel` (2.2; the same fields: `channel` with `pr` or
`branch`, or a value such as `pr:317`) and answers with its fields (`channel`, `channel_value`,
`channel_pr`, `channel_branch`), or its error code: admin only (a user-role token gets `403`), a
development channel refused while authentication is off (`403`) or without a development key
(`400`), `409` while an update runs. MQTT commands run as admin (the broker is trusted, the
Hub's accounts do not count there), and the authentication rule applies to them too. Over MQTT a
development channel is also refused (`403`) unless the Hub logs in to the broker with a user name
and a password (MQTT settings): a broker without accounts lets every device on the network
publish commands, like a Hub with authentication off. Going back to `stable` or `beta` over MQTT
always works, and `update_apply` only installs what the channel already chosen offers.
```json
{"action": "update_channel", "channel": "pr", "pr": 317, "msgId": 44}
```
`update_status` is `GET /api/update-status` (2.1): it answers at once with that object's fields
(`updating`, `update_state`, `update_run`, `update_step`, `update_target`, `update_error`, the versions) and
runs nothing (no `update.sh`, no network). The same role as the REST route: admin (a user-role
token gets `403`). The update state is also pushed on every change (10.13d), so a client needs this
only to read the whole object, for example after a reconnect.
```json
{"action": "update_status", "msgId": 43}
```
**Response**:
```json
{"type": "ack", "action": "update_status", "ok": true, "msgId": 43, "current_version": "2.3.0",
 "remote_version": "2.4.0", "update_available": true, "updating": true, "update_state": "running",
 "update_step": "[*] Checking for unified Hub package", "...": "..."}
```

#### 10.6b Activity Help
`activity_help` is `POST /api/activity/help`: re-sends the running activity's commands; a power
step the device state shows done is left out, a toggle without a known state is left out and
listed to ask about, and `devices` says what was done per device (4.11; `activity`, defaults to the
running one; `dry_run` returns the steps as `preview` and sends nothing). `activity_help_answer`
is `POST /api/activity/help/answer` (`device`, `on`): for `on: false` the device's power toggle is
sent; only devices the last Help listed, one answer each (`404` otherwise). A Help on an activity
that is not running gets `409`, and so does an answer that comes after the Hub left that activity
or more than 300 s after the Help. A Home Assistant toggle that is refused (12.1, 12.4) answers
the refusal's code and text, and the question stays open.
```json
{"action": "activity_help", "msgId": 51}
{"action": "activity_help_answer", "device": "2", "on": false, "msgId": 52}
```
**Responses**:
```json
{"type": "ack", "action": "activity_help", "ok": true, "msgId": 51, "activity": "11",
 "toggleDevices": [{"id": "2", "name": "Media Player", "command": "PowerToggle"}]}
{"type": "ack", "action": "activity_help_answer", "ok": true, "msgId": 52, "sent": true}
```
`activity_help_list` is `GET /api/activity/help` (`activity`, optional) and `activity_help_fix` is
`POST /api/activity/help/fix` (`device`, `fix`, `activity`, `dry_run`); the ack carries the fields of the REST
reply (a `409` of a power fix also `busy` and `busyId`). Both are open to a `user` token.
```json
{"action": "activity_help_list", "msgId": 53}
{"action": "activity_help_fix", "device": "1", "fix": "input", "msgId": 54}
```

#### 10.6c IR Capture Mode
`ir_capture` is `POST /api/ir-capture` (5.5): `enabled` turns the capture mode on or off; signals
then arrive as `ir_received` (10.13b).
```json
{"action": "ir_capture", "enabled": true, "msgId": 61}
```
**Response**:
```json
{"type": "ack", "action": "ir_capture", "ok": true, "msgId": 61, "enabled": true}
```
A refused request (`503`, as in 5.5) carries `enabled` too, the state after the request,
next to `code` and `error`.

#### 10.6d Power One Device
`device_power` is `POST /api/device-power` (4.4b): `device` (the id), `power` (`"on"` or `"off"`)
and `dry_run`. Open to a `user` token. Its Home Assistant commands go out with origin `api` (here)
or `mqtt` (on `<base>/cmd`, 8.1), and over MQTT without a broker login a request with one is
refused with `403` (4.4b, 12.4).
```json
{"action": "device_power", "device": "1", "power": "on", "msgId": 71}
```
**Response**: an `ack` with the fields of the REST reply; a `409` also carries `busy` and `busyId`:
```json
{"type": "ack", "action": "device_power", "ok": true, "msgId": 71, "device": "1", "name": "TV",
 "power": "on", "state": "started", "jobId": 7, "reason": null, "powerState": null, "durationMs": 1500,
 "steps": [{"description": "Power on TV", "type": 2, "deviceId": "1", "command": "PowerOn", "delayMs": 300},
           {"description": "Warmup delay 1200ms", "type": 0, "delayMs": 1200}]}
{"type": "ack", "action": "device_power", "ok": true, "msgId": 73, "device": "1", "name": "TV",
 "power": "on", "state": "running", "jobId": 7, "reason": null, "powerState": null, "durationMs": 640,
 "steps": []}
{"type": "ack", "action": "device_power", "ok": false, "msgId": 72, "code": 409,
 "error": "Busy: device 1 is being powered", "busy": "device_power", "busyId": "1"}
```

#### 10.6e Sleep Timer
`get_sleep_timer` is `GET /api/sleep-timer` and `sleep_timer` is `POST /api/sleep-timer` (4.4a):
`minutes` 1 to 240 starts the timer for the running activity or replaces the deadline of the one
that runs, `0` cancels it; `minutes` is a whole number or a string holding one. An optional
`activity`, a string (`"1"`, not `1`), makes the start `409` unless the Hub is in, or going to,
that activity. Open to a `user` token, as the REST route. Capability `sleep_timer_actions` (1.2);
a firmware without it answers both actions `400` "unknown action".
```json
{"action": "get_sleep_timer", "msgId": 91}
{"action": "sleep_timer", "minutes": 30, "msgId": 92}
{"action": "sleep_timer", "minutes": 0, "msgId": 93}
```
**Response**: an `ack` with the timer's state after the request, the fields of the REST reply:
```json
{"type": "ack", "action": "sleep_timer", "ok": true, "msgId": 92, "active": true, "activity": "1",
 "minutes": 30, "endsAt": 1796031000, "remainingS": 1800}
{"type": "ack", "action": "sleep_timer", "ok": true, "msgId": 93, "active": false, "activity": null,
 "minutes": null, "endsAt": null, "remainingS": null}
{"type": "ack", "action": "sleep_timer", "ok": false, "msgId": 94, "code": 409, "error": "no activity running"}
```
`400` when `minutes` is missing, not a whole number or outside 0..240, or when `activity` is not a
string, with the texts of 4.4a; `409` as in 4.4a. A change is also pushed as the `sleep_timer` event
(10.13e), to every client.

#### 10.6f Answer About a Failed Step
`activity_step_answer` is `POST /api/activity/step-answer` (4.3a): `answer` (`retry`, `skip` or
`abort`), `step` and, optional, `activity`. Open to a `user` token.
```json
{"action": "activity_step_answer", "answer": "retry", "activity": "123456", "step": 2, "msgId": 81}
```
**Response**: an `ack`; `400` without `step`, `409` when no such step waits for an answer.

#### 10.7 Bluetooth HID Key Simulation
```json
{
  "action": "bt_key",
  "key": "KEY_ENTER",
  "keyAction": "tap",
  "target": "AA:BB:CC:DD:EE:FF",
  "msgId": 7
}
```
- `keyAction`: `"tap"` (default), `"down"` (or `"press"`), `"up"` (or `"release"`), or
  `"release_all"` (releases every key, as `key` `"release_all"` does).
- `key`: Key name, `HID:<page>:<usage>` code or `"release_all"`; at most 64 characters, no control characters (`400`).
- `target` (also `bdaddr`): Optional Bluetooth host MAC address, `XX:XX:XX:XX:XX:XX` (`400`
  otherwise; the same for `bt_text` and `bt_mouse`). `bt_text` takes at most 240 characters, and
  the `bt_mouse` `button` is a name of at most 16 characters without control characters.
**Response**:
```json
{
  "type": "ack",
  "action": "bt_key",
  "ok": true,
  "msgId": 7
}
```
`503` when `hub_btstack` is not running.

#### 10.7a Bluetooth Text and Mouse
```json
{"action": "bt_text", "text": "hello", "target": "AA:BB:CC:DD:EE:FF", "msgId": 71}
{"action": "bt_mouse", "dx": 10, "dy": -5, "buttons": 0, "wheel": 0, "msgId": 72}
{"action": "bt_mouse", "mouseAction": "click", "button": "left", "msgId": 73}
```
- `bt_text`: types `text` (line breaks become spaces). `target` (also `bdaddr`) as for `bt_key`.
- `bt_mouse`: without `mouseAction`, moves by `dx`, `dy` with the `buttons` bit mask and `wheel`;
  `mouseAction` `click`, `down` or `up` acts on `button` (default `left`), `wheel` scrolls by
  `wheel`. `target` as for `bt_key`. The REST route `POST /api/bt-mouse` (6.8) names this field
  `action`.
- **Response**: `{"type": "ack", "action": "bt_text", "ok": true, "msgId": 71}`; `400` without
  `text`, `503` when `hub_btstack` is not running.

#### 10.7b RF Remote Wake and Sleep
```json
{"action": "rf_wake", "slot": 1, "msgId": 81}
{"action": "rf_sleep", "slot": 2, "msgId": 82}
```
`POST /api/rf/wake` and `POST /api/rf/sleep` (7.2, 7.4) for slot `1` (default) or `2` (`400`
otherwise). `503` when `hub_rf` is not running; another refusal of `hub_rf` keeps its code
(`409` during an RF OTA).

#### 10.7c Sync
`{"action": "sync", "msgId": 83}` reloads the configuration from flash and marks the remotes'
configuration as waiting for a push, as `POST /api/sync` (4.10). The ack carries no other field.

#### 10.7d Raw Infrared
`{"action": "ir_raw", "frequency": 38000, "timings": [9000, -4500, 560, -560], "port": 1, "repeats": 1, "msgId": 84}`
takes the fields of `POST /api/ir-raw` (5.4). The ack carries `count` and `duration_ms`; an error
carries the code and `error` of the REST reply (`400` naming the field, `409` busy). A client frame
can be at most 4095 bytes (the 65535 of 12.1 are for `ha_catalog` and `device_state` only), so send a long timing list with `POST /api/ir-raw` instead.

#### 10.7e Device State Report
```json
{"action": "device_state", "msgId": 85, "reporter": "ha", "session": 1764769912000, "seq": 17,
 "states": [{"device": "3", "available": true, "power": "on", "input": "HDMI 2"}]}
```
A device state report (13.4): the request is the report object with `action` and `msgId` added.
Admin only. The ack carries every field of the answer of `POST /api/device-state`, a refusal's
too:
```json
{"type": "ack", "action": "device_state", "msgId": 85, "ok": true, "accepted": 1, "rejected": []}
{"type": "ack", "action": "device_state", "msgId": 88, "ok": true, "accepted": 1, "rejected": [], "inputs_dropped": [{"device": "3", "error": "input is not one of the device's inputs"}]}
{"type": "ack", "action": "device_state", "msgId": 86, "ok": false, "code": 409, "error": "seq not newer", "last_seq": 17}
{"type": "ack", "action": "device_state", "msgId": 87, "ok": false, "code": 429, "error": "too many reports", "retry_after": 1}
```
A frame can be at most 4095 bytes (about 15 devices with display fields), or 65535 bytes on a
connection that upgraded with an admin token while authentication is on (the bridge's, 12.1).
While a Home Assistant instance is stored, a report as `ha` is taken from the bridge's connection
only: `POST /api/device-state` answers `403` then. 13.4 has the size and sender rules.

#### 10.7f Activity Key
```json
{"action": "activity_key", "slot": 1, "button": "ChannelUp", "cmdAction": "tap", "msgId": 88}
```
A key of a remote slot in the running activity, as `POST /api/activity-key` (4.12): `slot`
(default 1), `button`, and `cmdAction` for its action (`tap` default, `press`, `hold`,
`release`, with the aliases of 10.3; one that is not text, a number say, is `400` `bad_request`
here and on MQTT as over REST, never a tap). The ack carries what the key resolved to, and on a
refusal `reason` next to `code` and `error`:
```json
{"type": "ack", "action": "activity_key", "msgId": 88, "ok": true, "slot": 1, "button": "ChannelUp", "kind": "command", "deviceId": "6", "command": "ChannelUp"}
{"type": "ack", "action": "activity_key", "msgId": 89, "ok": false, "code": 409, "error": "nothing is bound to it in the running activity: nothing was sent", "reason": "unbound"}
```
A device command is sent as `send_command` sends it (10.3, also its later ack for a Home Assistant
device, with these fields); `reason` `failed` marks a refused or failed action, with the code and
`error` of the action that ran.

#### 10.7g Favorite
`{"action": "favorite", "slot": 1, "label": "BBC One", "msgId": 90}` runs the running activity's
favorite of that label, as `POST /api/favorite` (4.13). The ack is that of 10.7f with `label`
in place of `button`; `404` `unknown_favorite` for a label the list does not have.

### Server-to-Client Messages (pushed events)

Every state change the Hub knows about goes through its event bus and is pushed to every
WebSocket client as one text frame. Each pushed message carries `type`, `seq` (sequence number,
from 1 per daemon run, increasing across all types) and `ts` (Unix seconds). Nothing is replayed to
a client that connects later: it fetches the current state over REST (or the `snapshot`, see
10.14). A client that fails a send is dropped.

#### 10.8 Activity State
Sent on every change of the orchestrator state, of the current activity, of the target or of the queued request
(4.3), including cancel and dry runs, and once at daemon start. Same shape as the `get_state` reply
and `GET /api/activity`. `queued` is the id of the request waiting for the next step boundary (4.3),
`null` when none: a start or power off that cannot take over at once sets it, the next request replaces
it, and it goes back to `null` when the queued request starts (the following event is its `starting`
or `stopping`) or is dropped.
```json
{
  "type": "activity_state",
  "seq": 17,
  "ts": 1762387200,
  "activity": "123456",
  "state": 1,
  "stateName": "starting",
  "target": "789012",
  "busy": true,
  "sending": true,
  "queued": "-1"
}
```
- `state`: `0` idle, `1` starting, `2` running, `3` stopping; `stateName` is the same as a word.
- `activity` is `"-1"` when idle; while starting it is still the previous activity.
- `target` (capability `activity_target`), only while `state` is `1` or `3`: the activity the Hub is
  going to, `"-1"` for a power off. When another request takes over a running transition (4.3), the event
  comes again with the new `target`, also when nothing else in it changed.
- `ask` and `failed` (4.3a), only while there is something to say: the event is sent when a step
  begins to wait for an answer, when that ends, and when a step ended the transition.

#### 10.9 Activity Progress
One frame per executed step of an activity switch, when the step's command is out. A step that then
waits for its confirmation or the device state, its second send or an answer (4.6, 4.3a) gives a frame with `result`
`waiting` first, and its last one when it is over. A step whose command could not be sent (unknown
device -5, unknown command -6, IR or Bluetooth send failed; for a `HomeAssistant` command the code
its REST send answers, 12.4: `503` while no Home Assistant bridge is connected, `409` not exported,
`403` authentication off, `400` value required or out of range, as for an option a later catalog
dropped; `400` for a plugin command with a `range`, which needs a value no step gives, 5.1; `409`
for an infrared command without a code, 5.1, unless its name is itself a code: a name that starts
with `F` or `0000 ` then goes out as that code, as a step naming no stored command does) carries
`"error": <code>`; the `Transition completed` frame carries `failedSteps`, the number of such steps. A
transition holds 128 main steps, with the stop sequence it begins with, the power steps, the steps of every macro and
the `Switched` markers, and 128 steps after the markers. When its steps do not fit, the rest is not sent and
`failedSteps` counts one more.
A transition that a step ended (4.3a) sends `Transition failed` in its place, also with
`failedSteps`, and with the activity the Hub stayed in as `activity`. A transition that is taken
over (4.3) sends neither frame: the frames of the new one follow, with its own `activity`, `step`
and `total`. The commands that follow the Switched marker of the last transition and have not gone
out yet are dropped by a new one; Help sends them first, as steps named `Tail of the last switch:`.
The commands after the Switched marker have a frame each, with `"tail": true` (below); when many are
due together, at most 16 go out at once and the rest when the bus has room (14.6).
```json
{
  "type": "activity_progress",
  "seq": 18,
  "ts": 1762387200,
  "activity": "123456",
  "activityId": "123456",
  "state": "starting",
  "stateCode": 1,
  "step": 2,
  "currentStep": 2,
  "total": 6,
  "totalSteps": 6,
  "desc": "TV PowerOn",
  "stepDesc": "TV PowerOn",
  "result": "sent",
  "elapsedMs": 41
}
```
With the capability `fsm` a step's frame says more. All of these fields are optional; the frames
`Transition completed`, `Transition failed` and `Sequence cancelled` have none of them.
- `result`: what is known of the step's command when the frame is sent: `sent`, `acked`, `verified`, `skipped` or
  `failed`, as in `device_command` (14.3); absent for a delay. A step the Hub left out because
  its device is that way already (4.3, 4.6b) is `skipped` too, with the `reason` `already on`, `already off` or
  `already on <input>`: it is no failure for a step that must be `acked` or `verified`, and the
  `Delay` steps that go with it have no frame. A step that does not wait says `sent` also
  when its `device_command` event says `acked` or `failed` a moment later. `waiting`: the step is not over: it waits
  for its confirmation (`complete` `acked`) or for the device state (`verified`), before it is sent again (`on_fail` `retry`), or for an
  answer (`ask`, with `askMs`); its last frame, with the same `step`, follows. A client takes a value
  it does not know like `sent`.
- `complete`: the step's own criterion (4.6), when it has one.
- `reason`: why it was skipped or failed, or what is known beyond the result; a text for people.
- `elapsedMs`: from the first send of the step's command to this frame, without the delay after it; also
  when the step was sent again, by `retry` or by an answer.
- `askMs`: with `waiting`, how long the Hub waits for the answer (4.3a) at most.
- `tail`: `true` on the frame of a step after a `Switched` marker. Such steps are numbered after the
  others, up to a `total` that counts them (the other frames' `total` does not). They come while the main
  steps run, and also after `Transition completed`, when `state` is `running`: a client that shows the
  progress of the switch leaves them out. They can carry `error`, but do not count in `failedSteps`.

With `If` steps (4.6c, capability `step_conditions`) the numbers count both branches, depth first: the `If`, its
`then` steps, its `else` steps. So a number is the same step in the dry run (4.3) and here, `total` counts them all, and the
number jumps over the branch that does not run. (One exception, also without an `If`: an input menu walk (4.6a) is worked out
again when its turn comes if the device is not on the input it was planned from, because a step before it that
selects an input failed or is in a branch. When it needs more keys than planned, the numbers after it move
and `total` grows.) An `If` step gives:
- `waiting` when it waits for a state (`wait_ms`), without the fields below;
- `"result": "decided"`, with `condition` (`true`, `false` or `unknown`, as text), `branch` (`then` or
  `else`: the one that runs) and `read`, the states it was decided by: for each device `deviceId`, `from`
  (`state`, or `estimate` for what the Hub believes, `"assumed": true`), `"at": "start"` when it is that one, `available` (left out
  when nobody knows), `power` (`on`, `off`, `unknown`) and `input` (or `null`), or `link_up` alone. `read` is
  empty when Help repeats a decision;
- then one frame `"result": "not_taken"` for the other branch, when it has steps: `branch` is that one,
  `step` its first number and `lastStep` its last. Its steps give no frame and no `device_command` event. The
  frame still describes the `If` step (`desc`), and its number can be higher than that of the next frame: when the
  `then` branch runs, the numbers go back once.
```json
{"type": "activity_progress", "activity": "30", "step": 1, "total": 6, "desc": "Starting: If", "result": "decided",
 "condition": "true", "branch": "then", "elapsedMs": 0,
 "read": [{"deviceId": "2", "from": "state", "at": "start", "available": true, "power": "on", "input": null}], "...": "..."}
{"type": "activity_progress", "activity": "30", "step": 3, "total": 6, "desc": "Starting: If",
 "result": "not_taken", "branch": "else", "lastStep": 3, "elapsedMs": 0, "...": "..."}
```

#### 10.10 Configuration Changed
Sent when a configuration file was written or replaced on disk (inotify watch on the config
folders, read once a second):
`devices`, `activities`, `settings`, `remote_map` (any slot's button map, `remote_slot1_map.json`
to `remote_slot6_map.json`; the event does not say which) or `remote_layouts` (the web remote
layouts, `POST /api/ui-remote-layout`, 7.6; the event does not say which layout). Reload the
affected inventory over REST. One event names every file seen in that second. A file that is
written again with the same content, or only touched, gives an event too: the event does not mean
that the content differs. Only `remote_layouts` is named just when the content differs, whoever
wrote it: a save, an import or a restore. A Hub that does not name it has no `remote_layouts` in
`config.files` of the snapshot (10.14) either: compare the stored layout before saving there.
```json
{"type": "config_changed", "seq": 19, "ts": 1762387200, "files": ["devices"]}
```

#### 10.11 Bluetooth Status
The `GET /api/bt-status` object (section 6.1), sent when it changes (`last_button`, `last_seen` and
`updated` do not count as a change; `running` turning false when `hub_btstack` dies does).
```json
{"type": "bt_status", "seq": 20, "ts": 1762387200, "ok": true, "running": true, "connected": true, "pairing": false, "host": {...}, "hosts": [{"addr": "AA:BB:CC:DD:EE:FF", "name": "Media Player", "connected": true, "paired": true, "cid": 6}], "...": "..."}
```

#### 10.12 RF Remote Status
The `GET /api/rf/status` object (section 7.1), sent when it changes (the `link` counters and
`battery.voltage_mv` do not count as a change, but are included).
```json
{"type": "rf_status", "seq": 21, "ts": 1762387200, "ok": true, "slots": [ ... ]}
```

#### 10.13 Remote Button
One event for the first press and one for the release of a physical key on an RF remote (held
keys repeat on the Hub but give no further events). `button` is the key name as the remote's
keymap knows it; `deviceId` and `command` are the device command the key was mapped to in the
current activity, absent when the key was not mapped to a device command. A key with a long or
double press gives no event on its press: once the Hub has told the presses apart, a short press
gives one event with `action` `"tap"` and `pressType` `"short"`, and a long or double press gives
`"press"` and `"release"` with `pressType` `"long"` or `"double"` (a long press the Hub recognises
only on its release gives one `"tap"` with `"long"`). Calls of
`POST /api/button-press` from other sources give the same event with `source` `"api"` (the
Bluetooth remote's keys with `"bt_remote"`), and so does every command sent to an MQTT-type device
(8.1). A key a client presses for a remote slot (4.12) gives it with `source` `"activity_key"` and
that `slot`, for its tap, press and release. `slot` is present only for a key of an RF remote or
of a slot. `screenButton` is present only for an on-screen button of a touchscreen remote that is
held (a tap gives no button event): its position, from 0, in the list the remote shows (the
activity's buttons or its favorites, or the commands of a device page). `button` is then the
command's name, which can be the same as a key's. The device command a key results in
also gives a `device_command` event (10.13g).
```json
{
  "type": "button",
  "seq": 22,
  "ts": 1762387200,
  "slot": 1,
  "button": "VolumeUp",
  "action": "press",
  "source": "remote_rf",
  "deviceId": "70321456",
  "command": "VolumeUp"
}
```

#### 10.13b IR Received
One learned infrared signal while the IR capture mode (5.5) is on: `timings` are signed
microseconds (positive mark, negative space, at most 2048 values) of one frame, ending with the
gap to the next frame (40 ms when no second frame was seen); `modulation` is the measured carrier
in Hz, or `null` when there were too few carrier pulses to measure it. The same timings can be
sent back through `POST /api/ir-raw` (5.4). Not kept for the snapshot.
```json
{"type": "ir_received", "seq": 57, "ts": 1762387257, "modulation": 37700,
 "timings": [4537, -4518, 505, -505, 505, -1513, "...", 505, -55833]}
```

#### 10.13c IR Capture
The IR capture mode (5.5) turned on or off, or its receiver problem appeared, changed or cleared.
Same fields as `GET /api/status`: `ir_capture`, and `ir_capture_error` only while there is a
problem. The current state is also in the snapshot's `hub` object (10.14); this event is not kept
separately for the snapshot. On MQTT the change shows as a new retained `<base>/hub`.
```json
{"type": "ir_capture", "seq": 58, "ts": 1762387260, "ir_capture": true}
```

#### 10.13d Update State
A firmware update changed state (2.1): `update_state` `running` (`POST /api/update-apply` or an
update started on the Hub), `failed`, `restarting` (installed; sent when `update.sh` writes it,
about a second before the old daemon stops), or `idle` again (a run that never ended passed its 30
minutes, or the state file is gone). A failed update goes from `running` straight to `failed`:
`update.sh` records the failure (its last `[-]` line, then the state) before it removes its flag,
also when it is stopped (TERM) or killed (`kill -9`, recorded by the parent shell), so no `idle`
comes between them (the update runs the installed `update.sh`: an update that starts from an
older release can still show a short `idle` there); a good one goes `running`, `restarting`, then
the new daemon starts at `idle`, also a repair of the running version (`update_target` equal to
the running version) and a return from a development build (`update_target` lower). Also sent
when an update check (the Hub's own or a client's, 2.2) changes what it found: `update_available`,
`remote_version` or `last_check`, with `update_state` unchanged. Same
fields as `GET /api/status`: `updating`, `update_state`, `update_run` while the Hub has a record of
the last apply (2.1: one id per apply, so the same failure twice is two events), `update_target`
only while `restarting`, `update_error` only when `failed` (not `update_step`), and
`update_available`, `remote_version`, `last_check`. The current state is also in the snapshot's
`hub` object (10.14), and the new daemon's snapshot tells the end of a restart; this event is not
kept separately for the snapshot. On MQTT the change shows as a new retained `<base>/hub`.
```json
{"type": "update_state", "seq": 59, "ts": 1762387270, "updating": true, "update_state": "running",
 "update_run": "6f1c2b7e-0d4a-4c3e-9b52-1a8e7d3f0c61"}
{"type": "update_state", "seq": 60, "ts": 1762387301, "updating": false, "update_state": "failed",
 "update_run": "6f1c2b7e-0d4a-4c3e-9b52-1a8e7d3f0c61",
 "update_error": "[-] Update refused: no valid release signature. Nothing was changed."}
{"type": "update_state", "seq": 61, "ts": 1762387330, "updating": true, "update_state": "restarting",
 "update_run": "b3d9e4a1-7c2f-4e8b-a650-2f9d1c7e5b08", "update_target": "2.4.0"}
{"type": "update_state", "seq": 62, "ts": 1762390000, "updating": false, "update_state": "idle",
 "update_available": true, "remote_version": "2.4.1", "last_check": 1762390000}
```

#### 10.13e Sleep Timer
The sleep timer (4.4a) changed: the state of `GET /api/sleep-timer` and a `reason`: `started`
(also a new start that replaces the deadline), `cancelled`, `activity_changed` (its activity was
stopped or another one started), `warning` (once, 60 s before the end of a timer longer than a
minute) or `expired` (the power off follows). The snapshot (10.14) carries the current state as
`sleep_timer`.
```json
{"type": "sleep_timer", "seq": 70, "ts": 1796029200, "active": true, "activity": "1",
 "minutes": 30, "endsAt": 1796031000, "remainingS": 1800, "reason": "started"}
{"type": "sleep_timer", "seq": 84, "ts": 1796031000, "active": false, "activity": null,
 "minutes": null, "endsAt": null, "remainingS": null, "reason": "expired"}
```

#### 10.13f Device State
The device state of section 13 changed: `devices` holds the entries that changed, each whole (the
fields of `GET /api/device-state`, 13.5), at most one event per device per second, and the form
`{"device": "3", "removed": true}` once for a device that left the list. The snapshot (10.14)
carries every entry as `device_state`.
```json
{"type": "device_state", "seq": 91, "ts": 1764770004,
 "devices": [{"device": "5", "source": "bt_link", "available": true, "power": "off", "input": null,
              "since": 1764770004, "age": 0},
             {"device": "7", "removed": true}]}
```

#### 10.13g Device Command
One event per command the Hub sends to a device, whatever started it, with its origin and result
(capability `device_command`): section 14.
```json
{"type": "device_command", "seq": 120, "ts": 1764770100,
 "device": "3", "deviceName": "TV", "command": "VolumeUp", "commandId": "c_1a2b3c4d",
 "transport": "ir", "action": "press",
 "origin": "remote", "slot": 1, "button": "VolumeUp",
 "result": "sent"}
```

#### 10.13a MQTT Status
The broker connection state, pushed when hub_daemon starts, when the client connects or loses the
broker, and after `POST /api/mqtt-save`. `broker` is empty while MQTT is disabled. Both web UIs
update the MQTT page's badge from it.
```json
{"type": "mqtt_status", "seq": 23, "ts": 1762387200, "enabled": true, "connected": true,
 "broker": "192.168.1.50", "port": 1883, "baseTopic": "harmony/hub", "haDiscovery": true}
```

#### 10.14 Snapshot
The first frame a client receives after the upgrade, and the reply to `get_snapshot` (10.8a).
`activity_state`, `bt_status`, `rf_status` and `mqtt_status` are the last payloads pushed for those types
(`null` before the first one; `activity_state` is built from the orchestrator if needed).
`sleep_timer` is the sleep timer's state as it is now (the answer of `GET /api/sleep-timer`, 4.4a:
`active` false when none runs; no `type`, `seq`, `ts` or `reason`).
`ha_bridge` is the Home Assistant bridge's status as it is now (12.6: `connected`, `instance`,
`name`, `since`, `devices`, `notExported`, without `type`, `seq` and `ts`).
`device_state` holds every device state entry (13.5), read from the Hub's list (`[]` when no
device has a state source).
`config.files` holds the mtimes (Unix seconds) the watcher tracks, so a client can tell whether its
cached inventory is stale. `seq` is the bus sequence at the time of the snapshot: a client that
stored the last `seq` it processed can tell whether it missed events while disconnected and
refetch over REST. The frame can exceed 4 KB, and outbound frames have no 64 KB limit (a frame
above 65535 bytes uses the 64-bit length form of RFC 6455).
```json
{
  "type": "snapshot",
  "msgId": 8,
  "hub": {"hub_name": "Living Room Hub", "hub_id": "20140101120000-000001", "version": "2.2.0",
          "api_version": 2, "capabilities": ["events", "snapshot", "ws_auth", "ws_keepalive", "ir_raw", "ir_capture", "mdns", "legacy", "mqtt_v2", "rf_wake", "update_state", "sleep_timer", "device_state", "device_state_reports", "device_state_commands", "input_switching", "plugin_reply", "plugin_state", "bt_ack", "device_inputs", "device_power", "activity_keys", "favorites", "ha_bridge", "sleep_timer_actions", "device_command", "device_state_media", "fsm", "step_conditions", "ha_light_color", "ha_climate", "plugin_events", "linked_devices", "activity_target", "ha_value_by"],
          "legacy_enabled": false, "mdns_enabled": true, "boot_time": 1762352379, "ir_capture": false,
          "updating": false, "update_state": "idle", "update_available": false, "remote_version": "v2.2.0",
          "last_check": 1762380000, "auth_enabled": false, "uptime_sec": 34821},
  "activity_state": {"type": "activity_state", "activity": "-1", "state": 0, "stateName": "idle", "busy": false, "sending": false, "queued": null, "seq": 3, "ts": 1762387100},
  "bt_status": {"type": "bt_status", "seq": 20, "ts": 1762387200, "...": "..."},
  "rf_status": {"type": "rf_status", "seq": 21, "ts": 1762387200, "...": "..."},
  "sleep_timer": {"active": false, "activity": null, "minutes": null, "endsAt": null, "remainingS": null},
  "mqtt_status": {"type": "mqtt_status", "seq": 23, "ts": 1762387200, "enabled": true, "connected": true, "...": "..."},
  "ha_bridge": {"connected": false, "instance": null, "name": null, "since": null, "devices": 0, "notExported": 0},
  "config": {"files": {"devices": 1762387000, "activities": 1762387000, "settings": 1762380000, "remote_map": 1762387000, "remote_layouts": 1762387000}},
  "device_state": [{"device": "5", "source": "bt_link", "available": true, "power": "on", "input": null, "since": 1762387000, "age": 200}],
  "seq": 42,
  "ts": 1762387200
}
```

#### 10.15 Keepalive
The server sends a WebSocket ping to a client that has sent nothing for 30 s (10 s for the Home
Assistant bridge, from its first accepted catalog on, 12.1); a client that
answers nothing (pong or any other frame) within 10 s of the ping is closed. A client's ping is
answered with a pong that holds the same data. Capability flag: `ws_keepalive`.

The Hub never waits for a slow client: what the connection does not take at once is queued for it.
A client that has not taken its queue within 5 s, or whose queue would pass 256 KB, is closed.

---

## 11. Authentication & Security Architecture

Harmony Hub supports a multi-tier authentication model:

**Authentication is off after install.** It is on only once an account file
(`/data/harmony/config/users.json`, or the older `webui_auth.conf`) enables it, and the installers
create none. Until then every client on the LAN is admin on every route of port 8089, the
WebSocket included. To turn it on:
- web app, Settings, Users and access: set up the administrator account, then switch on "Require
  sign-in" (legacy web UI: System page, "User Accounts & Access Control": enter the admin user name
  and password, tick "Require authentication" and save);
- or `POST /api/system-action` with
  `{"action": "auth", "authUsername": "admin", "authPassword": "<password>", "authEnabled": true}`
  (refused with `400` while no admin account exists and no password is given).

Requests from the Hub itself (`127.0.0.1`, `::1`) are always admin. MQTT commands always run as
admin (8.1), and port 8088 (1.12) is never authenticated.

### 11.1 Accounts, Basic authentication and rules
- **Basic** (`Authorization: Basic`) is accepted on every route, under the same failed-login limit as
  `POST /api/auth/token`: after 3 wrong passwords from one address, that address is locked for 2 s,
  then 4, 8, 16, up to 30 s, for both. Digest authentication is not offered.
- Passwords are stored as SHA-256 of `user:Harmony Hub:password`; new account names must be 1 to 63 bytes
  from `[A-Za-z0-9_.@+-]` (accounts stored earlier under another name still load, sign in and can be
  updated), passwords at most 128 bytes without line breaks. Earlier Hub firmware skips stored names of
  32 bytes or more at load; before downgrading to an older build, rename any 32–63 byte admin account
  or keep SSH access.
- The account list always keeps at least one admin: `POST /api/users` answers `400` instead of
  demoting or replacing the last admin (no default account is ever created).
- Deleting an account, changing its role or password ends its sessions; deleting it also deletes the
  personal access tokens it created. Turning authentication on or off ends every session.
- Personal access tokens can be created only while authentication is on (`409` otherwise), carry the
  creating account as `owner`, end with it, and never have more rights than it.
- **Turning authentication on lists the accounts and access tokens to check.** Every request that
  turns authentication from off to on answers with every account except the one the request names,
  and every personal access token (no hashes): `POST /api/users` with `"auth_enabled": true` (the
  account it saves is not listed), `POST /api/system-action` with `"action": "auth"` and
  `authEnabled` (the admin it sets is not listed), an import (`POST /import`) of a users file with
  authentication on (every account listed); `hub_user.sh set-admin`, `add-user`, `delete` and
  `enable-auth` over SSH print the same list when they turn it on. This happens at every switch from
  off to on:
  ```json
  {"ok": true, "auth_enabled": true,
   "to_check": {"users": [{"username": "guest", "role": "admin"}],
                "tokens": [{"id": "tok_1a2b3c4d", "name": "Old script", "owner": "guest", "role": "admin", "created_at": 1729940000}]}}
  ```
  A token whose owner account is gone carries `"owner_missing": true`: it is already refused (a token
  ends with its account) and is removed from the file when an account of that name is made again.
  When the token file cannot be read at that moment, `to_check` also has `"tokens_unreadable": true`
  (its tokens are not listed; both web UIs say so).
  Both web UIs show the list right after the switch, with Delete per item (`DELETE /api/users`,
  `DELETE /api/auth/tokens`; deleting an account also deletes its tokens; one already gone counts as
  deleted) and Keep all; the account logged in is never offered. The switch ends every session, so
  the list is kept until an admin is logged in: the legacy UI asks for the login and shows it then,
  and its Users page can open the last list of the session again; the new web UI (whose only way to
  turn authentication on is a restore) keeps it for the browser session, shows the names with a
  hint to log in on the Users page while nobody is logged in, and the full list once an admin is.
  The new app (`app/ui`) signs in again with the admin password typed with the switch and shows
  the list on Users and access once an admin is signed in, where a banner opens it again while the
  app runs.
  Nothing is stored on the Hub, kept or blocked: accounts and tokens that are not deleted keep
  working as before.

  **Limit:** while authentication is off anybody on the network is admin. This list is a check at
  the moment authentication is turned on, not a protection during the off period: what somebody did
  while it was off (an account or token made and used, a setting changed) is not undone, and only
  accounts and tokens can be listed. Keep authentication on.
- An operator (role `user`) may create its own tokens (always role `user`), logged in with its account
  (a session or Basic, not with a token: `403`), and may delete the tokens of its own account or the
  token it calls with (any other id answers `404`). An operator's `GET /api/auth/tokens` lists only
  the tokens of its own account when it logs in with that account (session or Basic). With a token,
  the token acts for its owner's account (list and delete that account's tokens, so an operator's app
  at the limit can free a slot) only when the token's role is `user` and its owner is an operator
  account; any other token with role `user` (for example one an admin made for Home Assistant) sees
  and deletes only itself. An admin sees every token; the list shows each token's `owner`.
- An operator account may create or delete at most 30 tokens a minute (each change rewrites the token
  file on flash): one more answers `429` with the seconds to wait.
- The token file is changed under one lock: a request that cannot get it within 3 s answers `503`
  ("try again").
- A token created by an admin with a token (for example from the Android app) belongs to the same
  account as the calling token and ends with it.
- At most 64 tokens on the Hub and 10 per operator account: one more answers `409` with the reason.
  If `config/tokens.json` exists but cannot be read or parsed (cut, or larger than 64 KB), creating,
  deleting and listing tokens answer `500` with a text that says so, and the file is left as
  it is (every token is refused until then). To start again, an admin logged in with an account (not
  with a token) sends `POST /api/auth/tokens-reset` with `{"confirm": true}`: the file is moved to
  `config/tokens.json.bad` and an empty list starts; every token (Home Assistant, the Android app)
  then has to be created again. A readable file is never reset (`409`: delete tokens one by one).
  `tokens.json.bad` stays on `/data` (the next reset replaces it); delete it over SSH once you have
  looked at it. While another request holds the token list, these routes answer `503` ("busy, try
  again"), never the text about an unreadable file.
  Creating an account whose name a deleted account had (`POST /api/users`, the admin name in
  `POST /api/system-action` `"action": "auth"`, an imported users file, or `hub_user.sh add-user` /
  `set-admin`) removes that account's tokens left in the file first; while the file cannot be changed
  the name cannot be used (`500`, or `503` while busy; an import says so in a `warning`).
  `hub_user.sh delete` removes the account's tokens too. The `"action": "auth"` rename refuses a name
  another account has (`409`).
- A new password ends the account's sessions, not its tokens (Home Assistant and the Android app keep
  working). To lock out a lost phone, delete its token (named `Android app (<phone>, <date>)`).
- If `config/users.json` exists but cannot be read (cut, empty, broken) and `webui_auth.conf` has no
  account either, every request that needs a login (all API routes except `POST /api/auth/token`;
  the web UI files stay open) is refused (`401`), except from loopback, until the file is fixed.
- `GET /api/mqtt-status` never returns the stored broker password (`config.has_password` instead).

```bash
curl -u admin:secret123 http://192.168.1.1:8089/api/status
```

### 11.2 OAuth2 Bearer Session Tokens (RFC 6749 / RFC 6750)
Recommended for SPAs, WebUI, and Mobile Apps. The login is a plain JSON request with `username`
and `password`, not an RFC 6749 token endpoint (there are no grant types); the token it returns is
used as an RFC 6750 Bearer token. A session lasts 24 hours (`expires_in`). The Hub keeps at most
32 sessions: one more replaces the session used least recently (a REST request with it, or a text
frame on a WebSocket opened with it, counts as use). A session also ends when its account is
deleted, renamed or given a new password or another role, through the API or outside it
(`hub_user.sh`, an edited `users.json`). A wrong name or password answers
`401` `{"ok": false, "error": "Invalid username or password"}`; while the address is locked after
failed logins (11.1) the answer is `429` with `retry_after`, the seconds to wait. While
authentication is off the login gives an admin session for any name and password; such a session
ends when authentication is turned on (also from the shell).

```bash
# 1. Acquire Bearer token
curl -X POST http://192.168.1.1:8089/api/auth/token \
  -H "Content-Type: application/json" \
  -d '{"username":"admin","password":"secret123"}'

# Response:
# {"ok":true,"access_token":"hht_018f...","token_type":"Bearer","expires_in":86400,"username":"admin","role":"admin"}

# 2. Use Bearer token
curl -H "Authorization: Bearer hht_018f..." http://192.168.1.1:8089/api/status

# 3. Invalidate token / Logout
curl -X POST -H "Authorization: Bearer hht_018f..." http://192.168.1.1:8089/api/auth/logout
```

### 11.3 Personal Access Tokens (PAT) for Home Automation
Designed for Home Assistant, Homebridge, Node-RED, or automation scripts. Never requires sharing or hardcoding admin passwords.

The Android app uses one too: when you log in, it creates a token named
`Android app (<phone model>, <date>)` for your account and keeps only that token, never the
password. Logging out (or deleting the Hub profile) deletes the token on the Hub when the Hub can
be reached.

```bash
# 1. Generate new Personal Access Token (an operator gets role user, see 11.1)
curl -X POST -H "Authorization: Bearer hht_..." \
  -H "Content-Type: application/json" \
  -d '{"name":"Home Assistant","role":"admin"}' \
  http://192.168.1.1:8089/api/auth/tokens

# Response (201 Created; the id is tok_ + 8 hex digits, the token pat_ + 32 hex digits):
# {"ok":true,"id":"tok_6a1d8f3c","name":"Home Assistant","role":"admin","token":"pat_3f8a9b..."}

# 2. Authenticate Home Assistant REST sensor / command
curl -H "Authorization: Bearer pat_3f8a9b..." http://192.168.1.1:8089/api/current_activity

# 3. List active tokens
curl -H "Authorization: Bearer hht_..." http://192.168.1.1:8089/api/auth/tokens

# 4. Revoke a token
curl -X DELETE -H "Authorization: Bearer hht_..." "http://192.168.1.1:8089/api/auth/tokens?id=tok_6a1d8f3c"
```
The token itself is shown only in the answer to its creation: the Hub stores a hash. `name`
defaults to `Personal Access Token` (at most 63 bytes: a longer name is cut on a UTF-8
character boundary); `role` is `admin` unless it is
`"user"`, and always `user` for a token created by a `user` account.

### 11.4 WebSocket Token Authentication
When authentication is enabled, the WebSocket upgrade (`GET /ws`) must carry a token: either
`Authorization: Bearer <token>` or, since browsers cannot set headers on a WebSocket, `?token=<token>`
in the request line:
`ws://192.168.1.1:8089/ws?token=pat_3f8a9b...`

- Personal access tokens (`pat_...`, 11.3) and session tokens (`hht_...`, 11.2) are both accepted.
  Basic credentials in an `Authorization` header are accepted on the upgrade as on every route.
- Missing, unknown or revoked token: `401 Unauthorized` with the usual challenge; the connection is
  closed, never upgraded. Callers on the Hub itself (`127.0.0.1`, `::1`: `hub_rf`, `hub_btstack`)
  need no token, as for every request. With authentication disabled nothing changes.
- The role of the token is kept for the connection. A `user` role receives every pushed message
  and may send `ping`, `get_state` and `get_snapshot`; its command actions follow the same
  permission table as the REST equivalents (11.5) (`send_command` = `/api/ir-send`, `start_activity` =
  `/api/activity`, `stop_activity` = `/api/poweroff`, `restart_activity` = `/api/activity-restart`, `cancel_activity` = `/api/activity-cancel`,
  `bt_key`, `bt_text`, `bt_mouse` = their endpoints). A refused action is answered with
  `{"type": "ack", "action": ..., "ok": false, "code": 403, "error": "Forbidden: Admin access required"}`
  (with the request's `msgId`).
- The connection lasts only as long as the credential it was opened with. The Hub closes it, with
  a close frame with code `1008` when nothing else is still waiting to be sent to the client, when:
  - its session ends: logout (`POST /api/auth/logout`), the session ran out (24 h after the login,
    not extended by use), it was replaced by newer logins (11.2), its account was deleted, renamed
    or given a new password or another role, or authentication was turned on (turning it off ends
    the sessions too, but closes no connection, see below);
  - its access token ends: the token deleted, its account deleted or renamed (also the admin
    renamed with `POST /api/system-action` `auth`), or the token file moved aside
    (`POST /api/auth/tokens-reset`);
  - its password (Basic) ends: the account deleted or given a new password;
  - accounts are replaced by an import (`POST /import`): every session ends, the access token and
    Basic connections of an account that is gone end, and the Basic connections of an account
    whose password changed;
  - authentication is turned on for a connection opened while it was off without a valid access
    token or password (a session made while authentication is off counts as none: any name and
    password give one). A connection opened while it was off with a valid access token (in
    `?token=` or `Authorization`) or a valid Basic password stays and gets that credential's role.
- A new password ends the account's sessions and its Basic connections, not its access tokens:
  their connections stay, as the tokens stay valid over REST.
- When the account of an access token or of a Basic connection is demoted, the connection stays
  with the `user` role, as over REST. A role is never raised on an open connection (the account
  promoted again, authentication turned off): reconnect to get it. Turning authentication off
  closes nothing.
- A command sent after the REST call that ended the credential is not run. A session that ran out
  ends at the next frame on its connection; a connection that only listens is closed by the check
  of every connection once a minute.
- Changes made outside the Hub's API (`hub_user.sh`, a hand edit or a copy of `users.json`,
  `webui_auth.conf` or `tokens.json`) count as if made through it: the Hub notices them at the
  next request or main-loop pass, closes the connections they end at once, and refuses the
  sessions they end over REST too (a session made while authentication was off no longer works
  once `hub_user.sh enable-auth` turned it on, a session of an account given a new password with
  `hub_user.sh set-admin` ends).
- A frame on a connection opened with a session counts as use of that session (11.2).
- Callers on `127.0.0.1` or `::1`, and connections on port 8088 (Logitech protocol), are never
  closed this way. The log says which kind of credential of a closed connection ended.
- Both web UIs pass their session token as `?token=` when they open the WebSocket.
- Capability flag: `ws_auth`.

### 11.5 Roles per route
With authentication on, each request is checked before its route runs:
- **Open without credentials**: `POST /api/auth/token` (login), `GET /api/auth/providers` and the login
  routes of OpenID Connect (11.7), `GET /`, `GET /health`, and the web
  UI's static files (every `GET` or `HEAD` outside `/api/`, `/ws` and `/export/`, `/assets/...`
  included). Everything else under `/api/`, `/ir/`, `/bt/`, `/export/`, and `/import`, `/wifi`,
  `/ethernet`, `/system`, `/mqtt` needs an account or a token (`401` otherwise). The open routes
  keep answering while the account file cannot be read (11.1): only the others are refused then.
- **`user` role**: only the routes below; any other route, method or alias answers `403`
  `{"ok":false,"error":"Forbidden: Admin access required"}`. The check compares the exact path, so
  an alias that is not listed (for example `/api/interlock-reset`, `/api/activity-reset`,
  `/ir/commands-batch`) needs the admin role even when its twin is listed.

  | Method | Paths |
  | --- | --- |
  | `GET`, `HEAD` | `/api/status`, `/api/auth/me`, `/api/auth/tokens` (11.6, own tokens only), `/api/activities`, `/api/activity`, `/api/current_activity`, `/api/devices`, `/api/inventory`, `/api/ha-bridge`, `/api/ha-bridge/icons`, `/api/device-state` (13.5), `/api/activity/help` (4.11), `/api/icons`, `/api/icons/...`, `/api/icons/archive`, `/api/custom-icons`, `/api/plugins/app-themes` (PLUGINS.md), `/api/ui-remote-layout`, `/api/sleep-timer` (4.4a), `/api/rf/layer` (`GET` only), `/api/activity-keys` (`GET` only), `/api/favorites` (`GET` only), `/assets/...` |
  | `POST` | `/api/auth/logout`, `/api/auth/tokens` (11.6, own tokens only), `/api/activity`, `/api/activity-start`, `/api/activity-stop`, `/api/activity-restart` (4.3b), `/api/poweroff`, `/api/activity-cancel`, `/api/activity/step-answer` (4.3a), `/api/device-power` (4.4b), `/api/activity/help/fix` (4.11), `/api/sleep-timer` (4.4a), `/api/ir-send`, `/ir/send`, `/api/ir-raw`, `/api/button-press`, `/api/mqtt-publish`, `/api/bt-key`, `/api/bt-text`, `/api/bt-mouse`, `/api/v1/bt/mouse`, `/api/rf/layer`, `/api/activity-key`, `/api/favorite` |
  | `DELETE` | `/api/auth/tokens` (11.6, own tokens only), `/api/sleep-timer` (4.4a) |

  `/api/bt-key` and `/api/bt-text` are not REST routes: the two entries only decide whether a
  `user` may send the WebSocket `bt_key` and `bt_text` actions.

- **`admin` role**: every route.
- **WebSocket**: a `user` token may send `ping`, `get_state`, `get_snapshot`, and the actions whose
  REST twin is in the `POST` row: `send_command`/`ir_send`/`cancel_commands` (`/api/ir-send`), `start_activity`
  (`/api/activity`), `stop_activity`/`power_off` (`/api/poweroff`), `restart_activity` (`/api/activity-restart`),
  `cancel_activity`/`reset_interlock` (`/api/activity-cancel`), `device_power`
  (`/api/device-power`), `activity_step_answer` (`/api/activity/step-answer`), `activity_help_fix` (`/api/activity/help/fix`), `activity_help_list`
  (twin `GET /api/activity/help`, in the `GET` row), `bt_key`, `bt_text`, `bt_mouse`, `ir_raw`, `activity_key`
  (`/api/activity-key`), `favorite` (`/api/favorite`), and `get_sleep_timer` and `sleep_timer`
  (`GET` and `POST /api/sleep-timer`). `ir_capture`, `rf_wake`, `rf_sleep`, `sync`, `update_check`, `update_apply`, `update_channel`,
  `activity_help`, `activity_help_answer` and `device_state` (13.4, twin `POST /api/device-state`,
  which is admin only like every route not in the `POST` row) are admin only, and so is
  `update_status`, whose twin `GET /api/update-status` is not in the `GET` row.
- A personal access token never has more rights than the account that created it (11.3).

### 11.6 Account and token routes
- `POST /api/auth/token` `{"username", "password"}`: login, returns a session token (11.2). Open
  without credentials; wrong passwords count for the failed-login limit (11.1).
- `GET /api/auth/me`: `{"ok", "auth_enabled", "authenticated", "username", "role"}` of the caller. The additive `lifecycle` object describes the current firmware policy:

  ```json
  {"version":1,"session_ttl_seconds":86400,"session_sliding":false,"pat_expires":false}
  ```

  `session_ttl_seconds` is the maximum temporary-session lifetime from creation, not
  time remaining. Sessions are held in RAM and can end earlier (logout, account
  changes, capacity eviction or daemon restart); use the normal authenticated probe
  to check current access. `pat_expires:false` means no automatic PAT time expiry,
  not that a PAT cannot be revoked or lose authorization. There is no refresh grant.
  These are policy facts for all caller types; they do not identify the credential.
  `auth_enabled` remains the existing top-level field. When it is false, the existing
  admin response does not prove a password was checked. Clients must accept older
  Hubs without `lifecycle`, ignore unknown fields and never use metadata to grant
  authority. The existing authorization guard, roles and response fields are unchanged.

- `POST /api/auth/logout`: ends the caller's session.
- `GET /api/auth/tokens`, `POST /api/auth/tokens` `{"name", "role"}`, `DELETE /api/auth/tokens?id=<id>`:
  list, create and revoke personal access tokens (11.3). The list is
  `{"ok": true, "tokens": [{"id", "name", "role", "created_at", "last_used_at"}]}` (times as Unix
  seconds, never the token itself). The delete answers `400` without an id and `404` for an
  unknown one.
- `GET /api/users`: `{"ok", "auth_enabled", "users": [{"username", "role"}]}`.
- `POST /api/users` `{"username", "password", "role": "admin"|"user", "auth_enabled"}`: creates an
  account (a password is required) or changes one (a missing password keeps it); `auth_enabled`,
  when given, turns authentication on or off. `role` is `user` for a new account when left out.
  The Hub keeps at most 16 accounts. Reply `{"ok": true, "message": "User account saved"}`. `400`
  when no admin would be left, for an empty or unusable name, a password over 128 bytes, a new
  account without a password, or a 17th account.
- `POST /api/system-action` `{"action": "auth", "authEnabled": true, "authUsername": "admin", "authPassword": "<password>"}`
  (1.10): sets the admin account and turns authentication on or off in one request. A request
  without `authEnabled` keeps the present state. With an admin account stored, `authUsername`
  renames it (the password must be sent with it) and `authPassword` changes its password; without
  one, the request creates it (the name defaults to `admin`). Reply
  `{"ok": true, "auth_enabled": true, "username": "admin", "message": "Authentication settings updated"}`.
  `400`: a name outside 1 to 63 bytes or `[A-Za-z0-9_.@+-]`, a password over 128 bytes or with line
  breaks, a rename without the
  password, or turning authentication on while no admin account exists and no password is given.
  `500` when the accounts could not be stored.
- `DELETE /api/users?username=<name>` (also `POST /api/users/delete` `{"username"}`): `404` for an
  unknown name, `400` for the only admin. Percent-encode `+` as `%2B` in the query string (otherwise
  query decoding turns `+` into a space).

### 11.7 OpenID Connect login

The web UI can log in through an OpenID Connect provider (Keycloak, Authentik, Authelia, ...).
Setting it up is described in [OIDC.md](OIDC.md). It is offered only while authentication is on,
so the password login of 11.1 always stays as a way back in.

The flow is the authorization code flow with PKCE (S256):

1. The app asks `GET /api/auth/providers` whether the login is offered and shows a button.
2. The button opens `GET /api/auth/oidc/login`, which redirects to
   the provider with a one-time `state` and `nonce` (10 minutes). It also sets the cookie
   `hng_oidc` (`HttpOnly; SameSite=Lax; Path=/api/auth/oidc`, 10 minutes), the SHA-256 of the
   state, which ties the login to this browser.
3. The provider sends the browser back to `GET /api/auth/oidc/callback?code=...&state=...`. This
   is the only route let through the cross-site check ("Requests from web pages" at the top); the
   state ties it to a login this Hub started, the cookie to the browser that started it (a
   callback without it, or with another login's, ends with `state` and leaves the login unused). The Hub sends the code and the PKCE verifier to the
   token endpoint with `hub_fetch` (the server certificate checked against the CA bundle; a client
   secret as HTTP Basic), checks the ID token and maps its claims to a role.
4. The callback redirects to `/app/#oidc_handoff=<code>`. The app trades that code within 60
   seconds, once, from the same address, for a session token:
   `POST /api/auth/oidc/handoff {"code"}`, answered like `POST /api/auth/token`. The session
   token is never part of a URL.

Errors come back as `/app/#oidc_error=<reason>`: `disabled`, `auth_off`, `state`, `denied`,
`provider`, `id_token`, `clock`, `no_role`, `locked` or `internal`. The Hub's log names the cause.

**Provider discovery.** The Hub reads the provider's discovery document at the first login and
keeps it an hour. One fetch runs at a time: a login while one runs fails at once with `provider`,
and after a failed fetch the logins of the next 30 seconds fail the same way without asking the
provider. Saving the settings starts afresh. So a slow or unreachable provider holds at most one
HTTP worker.

**ID token checks.** The ID token comes straight from the token endpoint over a TLS connection
whose certificate was verified, so, as OpenID Connect Core 1.0 section 3.1.3.7 item 6 allows, the
TLS check takes the place of the signature check. Checked are: `alg` is not `none`, `iss` equals
the issuer, `aud` holds the client id (and `azp` is the client id when there are several
audiences), `exp` has not passed and `iat` is not in the future (2 minutes of clock skew), and
`nonce` is the one sent. The issuer and both endpoints must be `https://` URLs, and the issuer in
the discovery document must equal the one set. A Hub whose clock was never set refuses the login
(`clock`).

**Sessions.** The account name is `oidc:` and the value of `username_claim` (`sub` when it is
missing; characters a local name may not have become `_`). A local name cannot contain `:`, so the
two never meet. The role comes from `role_claim` (a string or an array of strings, dots for nested
objects such as `realm_access.roles`): `admin` when a value is in `admin_values`, else `user` when
one is in `user_values`, else the login is refused (`no_role`). The session behaves like a
password session (11.2: 24 hours, RAM only, ends with logout) and also ends when the OpenID Connect
settings change or are switched off. An OpenID Connect session cannot create personal access
tokens (`409`): a token belongs to an account in `users.json`.

**Routes.**
- `GET /api/auth/providers` (open): `{"ok", "providers": [{"id", "label", "login_url"}]}`, the ways to
  log in besides a password. Holds `{"id": "oidc", ...}` while the settings are complete and
  authentication is on, else the list is empty.
- `GET /api/auth/oidc/login`, `GET /api/auth/oidc/callback` (open): `302` as above.
- `POST /api/auth/oidc/handoff` `{"code"}` (open): `401` for a code that is unknown, used,
  expired or from another address.
- `GET /api/auth/oidc/config` (admin): the settings without the client secret
  (`has_client_secret` instead), `usable`, `auth_enabled`, and `redirect_uri_hint`, the redirect
  URI for the address the request was sent to.
- `PUT /api/auth/oidc/config` (admin, `POST` too): fields left out keep their value;
  `client_secret` is replaced when sent (`""` removes it). `400` names a wrong field. The settings
  are stored in `config/oidc.json` (mode 0600); the backup bundle does not carry them.

### 11.8 SSH authorized keys

An admin can list, add and remove the public keys that may log in to the Hub over SSH as root,
for example to get back in after a key was lost (issue #931). The file is the one the Hub's SSH
server (Dropbear) reads: `.ssh/authorized_keys` in root's home directory as `/etc/passwd` names it
(`/home/root/.ssh/authorized_keys` on the stock and the Linux 6.18 systems). It is written whole
each time: a temporary file in the same directory, synced, mode `0600`, renamed over the old one
(the `.ssh` directory is made when missing and set to mode `0700`, and root's home loses group and
other write: Dropbear refuses every key when either can be written by others). Lines that are not a key this route
understands (comments, unknown types) stay as they are. The copies the root tools leave in
`/etc/dropbear/authorized_keys`, `/data/dropbear/authorized_keys` and `/root/.ssh/authorized_keys`
are not changed; the SSH server does not read them for logins. Keys are the Hub's own: they are not
sent to remotes and the backup bundle does not carry them. The Hub's log names a key by its
fingerprint only.

All three routes need the admin role (a `user` gets `403`, 11.5); the list may be read with an
admin access token. Adding and removing also need:
- authentication on: while it is off every LAN client is an admin, so both answer `403`
  `{"ok": false, "error": "Enable authentication before changing SSH keys: ..."}`;
- an admin logged in with an account (a session from `POST /api/auth/token`, or Basic), as for
  `POST /api/auth/tokens-reset`: a personal access token (`Bearer pat_...`) gets `403`
  `{"ok": false, "error": "An admin logged in with an account (not a token) can change SSH keys"}`.
  The credential is checked again at the change: a request let in while authentication was still
  off, which is on by now, gets the same `403` unless it carries an admin account's login.

Keys are named by their OpenSSH SHA256 fingerprint: `SHA256:` and the base64 (no `=` padding) of the
SHA-256 of the decoded key data, as `ssh-keygen -lf <key>.pub` prints it.

- `GET /api/ssh-keys`:
  ```json
  {
    "ok": true,
    "auth_enabled": true,
    "max_keys": 32,
    "keys": [
      {"type": "ssh-ed25519", "fingerprint": "SHA256:/LJM77MPUAkXNWDuX7KyN6HF1UBUxLYxoHqGQ+7ac3I", "comment": "me@laptop", "usable": true}
    ]
  }
  ```
  Each key is listed once, also when the file holds it on several lines. `comment` shows any byte
  outside printable ASCII as `?`. A key whose line starts with options (`command=`, `from=`, ...)
  has `"options": true`; such lines can only be removed here. `usable` is `true` when the Hub's SSH
  server logs in with the key: `ssh-ed25519`, in the line shape Dropbear reads (as
  `has_ed25519_user_key()` in `payload/scripts/update.sh`: the type at the start of the line, or
  after one field of options Dropbear knows and one blank; one space; the whole key data; then a
  space or the end). An option it does not know, such as `from=`, a second `command=` and a line
  over 3000 bytes make it skip the line; a line with `permitopen=` counts as not usable too. Types
  listed: `ssh-ed25519`, `ssh-rsa`, `ecdsa-sha2-nistp256`, `ecdsa-sha2-nistp384`,
  `ecdsa-sha2-nistp521`, `sk-ssh-ed25519@openssh.com`, `sk-ecdsa-sha2-nistp256@openssh.com`. `500`
  when the file cannot be read or is larger than 64 KB.
- `POST /api/ssh-keys` `{"key": "ssh-ed25519 AAAAC3Nza... me@laptop"}` (JSON): adds one public key
  line, as in a `.pub` file. Taken: one line (one trailing line break is allowed) of at most 4096
  bytes of printable ASCII (no tabs or other control characters), the type `ssh-ed25519`, `ssh-rsa`
  (at least 2048 bits), `ecdsa-sha2-nistp256`, `ecdsa-sha2-nistp384` or `ecdsa-sha2-nistp521` as the
  first word (no key options before it), padded base64 key data whose embedded type is that type
  and which is one whole key of it, and an optional comment of at most 255 bytes. The line is
  stored as `<type> <key data>[ <comment>]`. Reply `201`
  `{"ok": true, "key": {"type", "fingerprint", "comment", "usable"}}`. `400` for a key that is not taken (the
  error says why), `409` for a key that is already in the file (also with another comment) or when
  it holds 32 keys (an Ed25519 key that is only on lines the SSH server skips is no duplicate: it is
  added on a line of its own, without the options of the old one, and the old line stays), `500` when the file could not be read or written (it stays as it was).
  The Hub's own SSH server takes Ed25519 keys only (`build/build_minimal_dropbear.sh`): an RSA or
  ECDSA key is stored, but logs in only with an SSH server that takes its type. While the file
  holds no usable key, an RSA or ECDSA key is refused with `409` `{"ok": false, "error":
  "Add an Ed25519 key first: ..."}`: once the file holds any key line, `hub_sshd` and `rc.sh` clear
  the unit id password and start Dropbear without password logins, so that key would lock the Hub.
- `DELETE /api/ssh-keys?fingerprint=SHA256:...` (also a JSON body `{"fingerprint"}`): removes every
  line of that key. Percent-encode the fingerprint (`+` as `%2B`, `/` as `%2F`); a `+` sent as is
  arrives as a space and is taken as `+`. Reply `{"ok": true, "fingerprint": "SHA256:..."}`. `400`
  without a fingerprint, `404` for one not in the file, `409` when no key would be left, or when it
  is an Ed25519 key, usable or not, and no usable key (`usable` above) would be left: add another
  first. A usable key with options (`command=`, `no-pty`, ...) counts, even though it may give no
  shell.

---

## 12. Home Assistant bridge (roadmap 4.3)

**Status: partly implemented.** This section fixes the message formats agreed in discussion
#351. Implemented: the bridge (12.1: who may be the bridge, one catalog at a time, the 5 s rule,
the frame size, the ping, the gate for the other writers, and who may send to the devices: the
`403` while authentication is off, the port 8088 `holdAction` `403`, the MQTT refusal), the
catalog (12.2), the exported devices with the rules for the other writers and the removals
(12.3), the commands (12.4: every sender, the results, what each sender gets), the state of the
exported devices (12.5, through the reports of section 13), the bridge status and forget (12.6).
`HomeAssistant` devices are kept off port 8088 (1.12) and off every remote that does not report
`RF_CAP_HA_DEVICES` (12.3 "Remotes"; the touchscreen remotes' `remote_ui` does), and a change of
them alone asks for a sync only when a remote takes them. The fixed `value` of 4.6 and
the key maps (12.4 "Fixed values in bindings") is implemented too. The capability `ha_bridge`
(`GET /api/status`, the snapshot's `hub.capabilities`) is announced since 12.1 to 12.6 work
(discussion #461); only firmware 4.x (Linux 6.18) has it. The rules are stated here in full; #351
holds the reasons, and `docs/ACTIVITY_FSM_DESIGN.md` the activity engine they plug into (classes
6, device state 5.1 and 5.2, command events 9).

What it does: the Home Assistant integration (`ha-harmony-ng`) exports entities chosen in its own
options flow. Each exported entity becomes a Hub device whose commands go back to Home Assistant,
so it can be bound to keys and screen buttons, be an activity member and an activity step, like
any device.

### 12.1 The bridge

- **WebSocket only.** The bridge is one WebSocket client on port 8089 (section 10). There is no
  MQTT path for the bridge: MQTT (8.1) does not carry `ha_catalog`, `ha_command` or
  `ha_command_result`, and takes no `device_state` report for a `HomeAssistant` device (12.5).
  This is about what the bridge sends and receives: the Hub still publishes the bridge status on
  the retained topic `<base>/ha_bridge` (12.6).
- **Who may be the bridge.** A connection that upgraded with a token (11.2, 11.3) of an admin
  account while authentication is on (11.1). The first catalog accepted from such a connection
  makes it the bridge. Refused with `403`: a connection without a token (also one from the Hub
  itself, `127.0.0.1` or `::1`), a non-admin one, and any catalog while authentication is off.
- **One instance.** The Hub stores the `instance` (the Home Assistant instance id) and `name` of
  the catalog that created its exported devices, with those devices, across restarts. While
  `HomeAssistant` devices exist, a catalog from another instance is refused with `409`,
  `"reason": "instance"`, the stored `instance` and `name` (as in 12.6) and an `error` naming
  the stored one, also while no bridge is connected. `POST /api/ha-bridge/forget` (12.6) is the
  way to change instance.
- **The same instance again.** A catalog from the stored instance on a new connection makes that
  connection the bridge; the Hub closes the old one, and commands still waiting for its result
  are answered `503`.
- **Leaving.** The place is free as soon as the bridge's connection closes: by the integration,
  by the keepalive (10.15), or by the Hub. The Hub closes it, and it loses its place, when
  authentication is turned off, or when its token is revoked or its account deleted or demoted.
  There is no bridge heartbeat. A bridge whose host vanished stays connected until the keepalive
  closes it (up to 40 s); meanwhile its commands answer `504`. The Hub pings the bridge every
  10 s instead of 30 s to keep that short.
- **Frame size.** Frames of up to 65535 bytes are taken only from a connection that upgraded with
  an admin token while authentication is on, and only for `ha_catalog` and `device_state` (the
  bridge's reports, 13.4): a longer frame with any other action, one that is not JSON, or a frame that is not text closes the connection, as a
  frame over 4095 bytes does for every other client (section 10). The Hub learns the action only
  once the frame is read, so the admin token is what decides how much it reads.
- **Applying a catalog** runs on a thread of its own, one catalog at a time, never on the main
  loop. A second catalog while one is being applied is answered `409` with
  `"reason": "applying"` and the `error` "catalog being applied". The `ack` comes when the
  catalog is applied. A bridge that has no `ack` 30 s after sending a catalog may send it again
  on the same connection, 5 s later. The Hub answers it like any other catalog: `409` with
  `"reason": "applying"` while the first is still being applied, `changed: false` if the first
  was applied. The Hub needs no timer of its own for this. A catalog that arrives during an
  activity switch is applied at once; the running transition keeps the devices it loaded. At
  most one catalog that changes something every 5 s: a catalog that would change something
  less than 5 s after the last one that did is answered `429` with `retry_after` (seconds) and
  is not applied. A forget (12.6) does not reset this count. A catalog that changes nothing is
  answered as usual, whenever it comes.
- **Other writers while a catalog is applied.** A catalog raises a write gate before its
  thread starts and lowers it once the catalog is written or refused. The thread takes the
  config store's lock only to copy `devices.json` and again to publish the new one; it works on
  its copy without the lock, so the main loop's readers never wait for a catalog. Every writer
  asks for the lock through the gate: while the gate is up it answers `409` "catalog being
  applied" at once and changes nothing, and a writer that got the lock just before the gate went
  up finishes its save first (the catalog thread waits for it, then copies). The same as 3.2
  lists: `device-save`, `command-save`, `commands-batch`, `command-delete`, `device-delete`,
  `bt-forget-host`, `bt-link-device`, the key map saves (`remote-mapping-save`,
  `rf-mapping-save`, `rf-mapping-copy`), `activity-save`, `activity-delete`,
  `POST /api/ha-bridge/forget` and an import or restore (9.2); and every save that removes an
  unreferenced device or command (12.3). An import parses and checks its file first and takes
  the lock only for the check of the Home Assistant devices, the write and the reload.

**Who may send to these devices.** The bridge being admin-only is not enough: once the devices
exist, every path that sends device commands could reach Home Assistant. So:

- While authentication is off, every send to a `HomeAssistant` device, or to an `ha` command of a
  Combined device (12.3), is refused with `403` "Home Assistant devices need authentication",
  whatever the source.
- Port 8088 (1.12, never authenticated) does not list `HomeAssistant` devices in its `config`,
  and answers `holdAction` for one with code `403`.
- Over MQTT (8.1), where every command runs as admin, a send to one is refused (`403` in the
  reply, logged for the topics without a reply) unless the Hub logs in to the broker with a user
  name and a password, as for development update channels (10.6a).
- REST and WebSocket follow the roles of 11.5, as for every device.
- Activities are not device commands chosen by the caller (decided): an activity sends its Home
  Assistant steps whoever started it, as a normal user action. An activity started from port
  8088 (`runactivity`), or over MQTT without a broker login, runs its Home Assistant steps. Help's
  repair of the running activity (4.11, `activity_help`) sends the activity's own steps again and
  follows the same rule. The refusal while authentication is off still holds for them.
- Help's answer (`activity_help_answer` with `on: false`) sends one device's power toggle chosen
  by the caller: it is a device command and gets the refusals above (over MQTT without a broker
  login `403`; port 8088 has no Help). A refused answer is not used up: the question stays open
  for an answer by another way.

### 12.2 Catalog: `ha_catalog` (integration to Hub)

Sent at every connect and after every change of the export or of a name, label or area. It is
always the whole catalog: what it does not list is no longer exported.

```json
{
  "action": "ha_catalog",
  "msgId": 5,
  "instance": "8a0c5bd3e2c14b8f9d7e6a5b4c3d2e1f",
  "name": "Home",
  "devices": [
    {"key": "3f2a9c41d0b84e6f8a1b2c3d4e5f6071", "name": "Living lights", "group": "light",
     "area": "Living room", "state": true,
     "commands": [
       {"key": "toggle", "name": "PowerToggle", "label": "Toggle", "kind": "switch",
        "class": "power_toggle"},
       {"key": "on", "name": "PowerOn", "label": "On", "kind": "button", "class": "power_on"},
       {"key": "off", "name": "PowerOff", "label": "Off", "kind": "button", "class": "power_off"},
       {"key": "bright_up", "name": "BrightnessUp", "label": "Dim +", "kind": "button",
        "class": "step"},
       {"key": "brightness", "name": "Brightness", "label": "Brightness", "kind": "slider",
        "class": "action", "stateField": "level", "by": true},
       {"key": "color_temp", "name": "ColorTemperature", "label": "White", "kind": "slider",
        "class": "action", "stateField": "color_temp", "range": [2000, 6535],
        "by": true},
       {"key": "hue", "name": "Hue", "label": "Color", "kind": "slider",
        "class": "action", "stateField": "hue"}]},
    {"key": "7d1f0a5c2b6e4c3f9a8e7d6c5b4a3f21", "name": "Bedroom heating", "group": "climate",
     "area": "Bedroom", "state": true,
     "commands": [
       {"key": "temperature", "name": "Temperature", "label": "Temperature", "kind": "slider",
        "class": "action", "stateField": "level", "range": [15, 32], "step": 0.5, "unit": "°C",
        "by": true},
       {"key": "mode", "name": "Mode", "label": "Mode", "kind": "select", "class": "action",
        "stateField": "mode", "options": ["Off", "Heat", "Auto"]}]},
    {"key": "area:living_room:run", "name": "Actions Living room", "group": "scene",
     "area": "Living room", "state": false,
     "commands": [
       {"key": "9c1e0d7a5b3f4e2a8d6c4b2a0f9e8d7c", "name": "Movie", "label": "Movie",
        "kind": "button", "class": "action"},
       {"key": "0b8d6c4a2e0f4d1c9b7a5e3c1a9f7d5b", "name": "Dinner", "label": "Dinner",
        "kind": "button", "class": "action"}]}
  ]
}
```

- `instance`: the Home Assistant instance id (32 hex digits, either case; the Hub stores and
  compares it in lower case). `name`: the instance's location
  name, shown by the web UI (1 to 63 bytes).
- `devices`: 0 to 64 entries. An empty list takes every entry out of the export. One entry is one
  Hub device. The integration decides what a device is: one per entity, and for entities with a
  single "run" action and no state (`scene`, `script`, `button`) one per area holding one command
  each, keyed `area:<area id>:run`. Those without an area go to one device keyed
  `area:none:run`. The Hub does not read entity ids, domains or service names.
- `devices[].key`: stable identity of the entry, chosen by the integration (the entity's
  registry id, or a key of its own for a grouped device). 1 to 64 ASCII characters from letters,
  digits, `.`, `_`, `-`, `:`, compared with case. It never changes when the entity is renamed.
  Two entries with one `key` are refused (`400`).
- `devices[].name`: the Hub device name (1 to 63 bytes). It follows Home Assistant: it is
  refreshed at every catalog, so a rename there renames the Hub device. It may not equal,
  without case, the name or the id of another device on the Hub, so the UIs and the remotes
  never show two devices with one name. A catalog that breaks this rule is answered `400` with
  every clash at once in `clashes`, so one round of renames fixes them all:
  `"clashes": [{"key": "<entry key>", "name": "TV", "device": "4"}]` (`device`: the device it
  clashes with. For another entry of the same catalog whose name or new id it has, it is that
  entry's device id when that entry already has a device, and `null` when that entry is new:
  the ids the new entries will get count as theirs). The other way round is blocked too: `device-save` and an import (9.2) refuse a
  name that equals, without case, the name or id of a `HomeAssistant` device (`400`). Plain
  devices left with such a name by a downgrade and upgrade (12.3) show up in `clashes` at the
  first catalog. Because the name can change at any time, it is
  not an address for these devices: `send_command`, `POST /api/ir-send` and the MQTT command
  topics (8.1, 10.3), which find other devices by id or by name, find a `HomeAssistant` device
  by its id only. A name that matches one is answered `400` "address Home Assistant devices by
  id", from the first use, so a caller never works until a rename and then breaks. Key maps,
  screen buttons, activities and power sequences already name devices by id.
- `devices[].group`: what the UIs and the remotes sort it under, by default the Home Assistant
  domain (`light`, `cover`, ...); 1 to 32 characters of the key set. `area`: the Home Assistant
  area name (1 to 63 bytes) or `null`.
- `devices[].state`: `true` when the integration will report this device's state (12.5); the
  device then has `stateSource` `ha`. `false` for grouped devices. Until the integration sends
  state reports (12.5, step 3 of the plan in #351), it sends `false` for every device; turning
  them on later is one changed catalog.
- `devices[].commands`: 1 to 24 per device, in display order. A grouped device has one command
  per scene, script or button of its area; the integration's options flow refuses an area with
  more than 24 of them, so a catalog never carries more than 24 commands for a grouped device.
  - `key`: stable identity of the command within its device (as `devices[].key`). Two commands of
    one device with one `key` are refused (`400`). The integration reads its meaning back from
    `deviceKey` and `commandKey` in `ha_command`.
  - `name`: the Hub command name (1 to 63 bytes). Key maps, screen buttons and activity steps
    bind by device and command name, so **a command's name never changes**: the Hub keeps the
    name a `key` had when it was first stored. A later catalog that gives the same `key` another
    `name` is not refused (an integration reinstalled or restored from a backup may derive
    another name): the Hub keeps the stored name, applies the rest of the catalog, and lists
    the kept names in the `ack` (`keptNames`, below). The integration then uses the stored name.
    A command may not take the name, without case, of another command the device keeps,
    exported or not; the stored names count (`400`). The integration derives `name` once: a
    standard name where one fits (`PowerOn`, `PowerOff`, `PowerToggle`, `VolumeUp`,
    `VolumeDown`, `Mute`, `PlayPause`, ...), else the label at export time.
  - `label`: what the UIs show (1 to 63 bytes); refreshed at every catalog. The remotes show it
    too: the RF config push sends it to a remote that reports `RF_CAP_HA_DEVICES`
    (docs/HARMONY_RF_PROTOCOL.md 5.3).
  - `kind`: the control the UIs and remotes draw (roadmap 4.10): `button` (a press), `switch`
    (on/off with state), `slider` (a value from 0 to 1), `select` (one of `options`). Another
    `kind` is refused (`400`). A remote or UI that does not know a kind shows the command and
    does not send it.
  - `options`: required for `kind` `select` and refused for every other kind (`400`): a list of
    1 to 16 distinct strings of 1 to 31 bytes. A media player's sources become the `options` of
    one `select` command with class `input` and `stateField` `input`: the sources of 1 to 31
    bytes without `<`, `>` or control characters, distinct, the first 16 in Home Assistant's
    order. The others are left out; a media player with none left gets no such command. The
    `options` of a device's input `select` are its input names: the first exported `select`
    of class `input`, or, without a class, with `stateField` `input`. They are the names as
    Home Assistant gives them (two may differ only in case; a lookup takes the exact one first): `GET /api/inventory` shows them as the device's
    `inputs` (3.1), each with that command, and the Hub stores no other list for it.
  - `class` (optional): the command class of design section 6, as one of `power_on`,
    `power_off`, `power_toggle`, `input`, `wake`, `toggle`, `step`, `action`. Without it the class
    follows the name (section 6). The Hub uses the class, never the name alone, to choose a
    `HomeAssistant` device's power and input commands, so the integration sends
    `"class": "action"` for every command of a grouped device: a scene named "Power" is never a
    power command. `class` stays optional in the format, but the integration always sends it:
    the class of design section 6 where the name has one (`PlayPause` is `toggle`, `VolumeUp`
    is `step`), and where section 6 does not list the name, `step` for `BrightnessUp`,
    `BrightnessDown`, `SpeedUp` and `SpeedDown` (they repeat while held) and `action` for
    sliders, `Open`, `Close` and every scene, script and button. `step` makes a held key send
    the command again (at most every 300 ms); every other class sends it once per press.
  - `stateField` (optional): which field of the device's state report (12.5) the control shows:
    `power` (default for `switch`), `muted`, `level` (default for `slider`), `volume`, `input`
    (for `select`), `color_temp` and `hue` (for `slider`, next point), `mode` and `fan_mode` (for
    `select`, the point after it). A control whose field is `null` or `unknown` is drawn without a
    state.
  - **A light's white and colour** (capability `ha_light_color`). A `slider` with `stateField`
    `color_temp` is the light's white: `0` its warmest, `1` its coldest, linear in kelvin
    (`light.turn_on` with `color_temp_kelvin`). A `slider` with `stateField` `hue` is its colour:
    `0` to `1` for 0 to 360 degrees, at full saturation (`hs_color: [hue, 100]`). The integration
    exports the first for a light whose `supported_color_modes` has `color_temp`, and both for one
    with `hs`, `xy`, `rgb`, `rgbw` or `rgbww`: Home Assistant mixes the white of a light with only
    colours, whose `range` is then `[2000, 6500]`. It sends them only to a Hub that announces
    `ha_light_color`: an older Hub refuses the whole catalog for a `stateField` it does not know.
  - **A thermostat** (capability `ha_climate`; group `climate`): any `climate` entity, such as an
    air conditioner, a radiator valve or a heat pump. Its target is a `slider` with `stateField`
    `level` and a `range`, `step` and `unit` (next point), `0` to `1` from the lowest to the
    highest temperature, linear (`climate.set_temperature`). Its mode and its fan speed are a
    `select` each, with `stateField` `mode` and `fan_mode` (`climate.set_hvac_mode`,
    `climate.set_fan_mode`). The integration exports what the entity has, a `select` from two
    options on, and `PowerOn`, `PowerOff` and `PowerToggle` where the entity can do them. It leaves
    out a target of two temperatures (low and high), presets, swing and humidity. It sends a
    thermostat only to a Hub that announces `ha_climate`: an older Hub refuses the whole catalog.
  - `range`, `step`, `unit` (optional): what `0` and `1` of a `slider` stand for. They are only
    there to show the value; what is sent stays `0` to `1`. Two commands take them, and they are
    refused for every other one (`400`):
    - `stateField` `color_temp`: `range` alone, the light's range in kelvin, `[warmest, coldest]`,
      two whole numbers from 1 to 65535, the lower one first;
    - `stateField` `level` (capability `ha_climate`), all three or none: `range` is two numbers
      from -999 to 9999, the lower one first, such as `[15, 32]`; `step` is what one press of a
      "+" adds, from a thousandth of the range to all of it, such as `0.5`; `unit` is 1 to 15
      bytes of text, such as `"°C"`. A `level` slider without them is a percentage.
      The steps count from the start of the range: a value sent stands for the nearest one.
  - `by` (optional, capability `ha_value_by`): `true` for a `slider` that a key may change by a step
    (12.4 "Steps"). The integration marks every slider but a light's colour. Refused (`400`) when it
    is not a boolean, and when it is `true` for another `kind` or for `stateField` `hue`. The
    integration sends it only to a Hub that announces `ha_value_by`.
- Names, labels, `options`, `unit`, `area` and the top-level `name` with `<`, `>` or control characters
  are refused (`400`), so what is stored is what was sent (3.2 would clean them).
- **Size.** A catalog is at most 65535 bytes as sent; that frame limit is the binding rule, not
  the per-field maxima, which cannot all be used at once. The integration checks the size before
  sending, and its options flow refuses a selection that would not fit. It never sends a larger
  frame: the Hub would close the connection (section 10), and a resend would fail the same way.
  Measured with this format: 64 entities with 6 to 8 commands each and names of about 30
  characters come to about 42 KB.

**Answer** (an `ack`, section 10):

```json
{"type": "ack", "action": "ha_catalog", "msgId": 5, "ok": true, "changed": true,
 "devices": [{"key": "3f2a9c41d0b84e6f8a1b2c3d4e5f6071", "deviceId": "21"},
             {"key": "area:living_room:run", "deviceId": "22"}],
 "keptNames": []}
```

- `devices`: the Hub device id of every entry. The id stays the entry's while the Hub keeps the
  device (exported or not, 12.3). State reports (12.5) use these ids.
- **Ids are not reused.** External callers must address these devices by id (above), so an id
  that once named a `HomeAssistant` device does not name another device later. The Hub keeps
  two values next to the stored instance (12.6): `haNextId`, a counter that only grows (it
  starts above the highest device id in use) and that a forget does not clear, and
  `haRetiredIds`, the ids of removed `HomeAssistant` devices (the last 256, the oldest dropped
  first). A forget clears `haRetiredIds` only when it leaves no `HomeAssistant` device: no
  integration is left that could still address those ids. A new entry gets `haNextId`, or the
  highest device id in use plus one if that is higher. `device-save` without an id keeps giving
  the lowest free id (3.2), but skips the ids in `haRetiredIds`. An entry that comes back after
  its device was removed is a new device with a new id.
- `keptNames`: the commands whose stored `name` the Hub kept although the catalog sent another
  one (12.2), each as `{"key": "<entry key>", "command": "<command key>", "name": "<stored
  name>", "sent": "<name in the catalog>"}`. Empty when there are none. Sent with every `ack`
  of a catalog that still sends another name, also when `changed` is `false`.
- `changed`: `false` when nothing was written. The catalog is compared with the stored exported
  devices: the same entries by `key` (their order does not count), and for each the same
  `name`, `group`, `area`, `state` and the same commands in the same order with the same `key`,
  `name`, `label`, `kind`, `options`, `class`, `stateField`, `range`, `step`, `unit` and `by`; plus the
  same top-level `name`.
  A command name the Hub keeps instead of the one sent (`keptNames`) does not count as a change.
  Devices and commands with `exported: false` are not compared. An unchanged catalog writes
  nothing to flash, bumps no config version and starts no remote sync. Removing devices or
  commands that are no longer referenced (12.3) is a change.
- Refusals, with `ok: false`, `code` and `error`; nothing is stored:
  - `403`: the connection may not be the bridge (12.1);
  - `409` with a `reason`: `"instance"` when another instance is stored (the answer then also
    carries the stored `instance` and `name`, as in 12.6), `"applying"` when a catalog is being
    applied (12.1). A bridge tells the two apart by `reason`, not by the `error` text;
  - `400`: a rule above is broken (the error names the entry, the command and the field; name
    clashes are all listed in `clashes`);
  - `413`: `devices.json` would reach 1,000,000 bytes or more (3.6);
  - `429`: too soon after the last changed catalog (`retry_after`);
  - `500`: `ha_bridge.json` or `devices.json` could not be written (flash full); the stored
    devices and ids are kept. The Hub writes `ha_bridge.json` (the instance, `haNextId`,
    `haRetiredIds`) before `devices.json`, so `devices.json` never holds an id the state file
    does not know.

```json
{"type": "ack", "action": "ha_catalog", "msgId": 6, "ok": false, "code": 409,
 "reason": "instance", "instance": "8a0c5bd3e2c14b8f9d7e6a5b4c3d2e1f", "name": "Home",
 "error": "Home Assistant instance Home (8a0c5bd3e2c14b8f9d7e6a5b4c3d2e1f) is stored"}
```

### 12.3 Exported devices on the Hub

Each entry is stored in `devices.json` as a device of type `HomeAssistant`, with an `ha` object
that holds the entry's `key`. Only such a device is a Home Assistant device: where section 12
says a `HomeAssistant` device, it means one with `ha.key`. A device of type `HomeAssistant`
without `ha.key` (left by a downgrade, below) is a plain device. The rules of section 12 skip
it, 3.x applies to it as to any device (`device-save` may change its type, `device-delete`
follows 3.3), it is not counted in the 64 below, and a forget (12.6) does not count or remove
it. Only its name still matters to a catalog, through `clashes` (12.2). In
`GET /api/inventory` and `GET /api/devices` an exported device looks like this:

```json
{"id": "21", "name": "Living lights", "type": "HomeAssistant", "source": "ha",
 "group": "light", "area": "Living room", "stateSource": "ha",
 "powerOnDelay": 0, "interDeviceDelay": 0,
 "ha": {"key": "3f2a9c41d0b84e6f8a1b2c3d4e5f6071", "exported": true},
 "commands": [
   {"name": "PowerToggle", "label": "Toggle", "transport": "ha", "kind": "switch",
    "ha": {"key": "toggle", "exported": true}},
   {"name": "BrightnessUp", "label": "Dim +", "transport": "ha", "kind": "button",
    "class": "step", "ha": {"key": "bright_up", "exported": true}}]}
```

- **Order and limits.** Exported devices are stored after every other device in `devices.json`,
  and a device the user creates later is stored before them. Every list the Hub builds from
  devices (the remotes' device lists, activity device lists, the activity engine's power steps)
  therefore reaches the real devices first. The Hub keeps at most 64 `HomeAssistant` devices,
  exported or not. A catalog whose new entries would bring that count above 64, because devices
  with `exported: false` are still referenced, is refused with `400` "at most 64 Home Assistant
  devices", listing those devices; nothing is stored. The activity engine and the device state table
  handle at most 96 devices (`MAX_IR_DEVICES`, raised from 32 in the same change), with 64 state
  table places reserved for `HomeAssistant` devices (non-`HomeAssistant` devices take at most 32,
  13.1), so every exported device with `"state": true` always fits. Only the static sizes of that
  change were taken (the tables it enlarges); no measurement on a 32 MB Hub exists yet, and the
  figure stands until one does.
- **What may change them.** Only the catalog creates them and changes their catalog fields
  (`name`, `type`, `source`, `group`, `area`, `stateSource`, `ha`, `commands`). `device-save` on
  one also takes `icon`, `hideOnRemote`, `hideInDevicesTab`, `powerOnDelay`, `isPowerAlwaysOn`,
  `powerOnSequence` and `powerOffSequence` (naming the device's own commands), `interDeviceDelay`,
  `interKeyDelay` and `linkedDevices` (3.12). A catalog field in a save is ignored when it equals the stored value and
  refused with `400` when it differs; any other field is ignored, as in 3.2. A new exported device
  gets `powerOnDelay` 0 and `interDeviceDelay` 0. `command-save`, `commands-batch` and
  `command-delete` refuse the commands of a `HomeAssistant` device (`400`).
- **Import** (9.2), when the Hub has a `HomeAssistant` device or a stored instance: the import
  keeps the stored `HomeAssistant` devices and ignores those in the imported file, that is every
  device of type `HomeAssistant` in the file, with or without `ha.key`. A file whose other
  devices use the id of a stored `HomeAssistant` device or an id in `haRetiredIds` is refused
  with `400`, naming those ids, and nothing is changed. A forget that leaves no `HomeAssistant`
  device clears `haRetiredIds` (12.2), so such a backup can then be restored.
- **Import on a Hub without them** (no `HomeAssistant` device and no stored instance, as on a
  replaced or reset Hub): the import takes the file's devices of type `HomeAssistant` that have
  `ha.key` as `HomeAssistant` devices, with their ids, every device and command with
  `"exported": false`, stored after every other device; their commands without `ha.key` are
  dropped (no catalog could find them). The rules of 12.2 apply to them as to a catalog (at most
  64, required `group`, valid `source`, `area` and `stateSource`, names and ids distinct from the
  other devices, `powerOnSequence` and `powerOffSequence` naming only the device's own keyed
  commands, and each keyed command with distinct valid `ha.key`, distinct valid `name`, required
  `label` and `kind`, valid `transport`, `options`, `class`, `stateField`, `range`, `step`,
  `unit` and `by`, without the 1–24 command cap: a file that breaks one is refused with `400`, naming the
  device or the count for the limit of 64, and nothing is changed; a `level` with a `range` alone, as
  4.1.0 and older keep it, loses it until the next catalog); `type`, `source`, `transport` and `ha` are normalised
  (`"HomeAssistant"`, `"ha"`, `"ha"`, `{"key", "exported": false}`), `area` defaults to `null`,
  `options: null` is dropped, and `haNextId` is raised above their ids. Until a
  catalog comes, sending one of their commands answers `409` "not exported by Home Assistant",
  and no save removes them, referred to or not (`ha_bridge.json` keeps `"haImportPending": true`
  until that catalog or a forget). The first catalog finds them by `key`: an entry whose key matches one gets that device back,
  with its id, so the key bindings, screen buttons and steps that name it keep working. Those the
  catalog does not list follow "Leaving the export" (below): kept while something refers to them,
  removed by that catalog otherwise. A file's devices of type `HomeAssistant` without `ha.key`
  are ignored, as above.
- **Deleting.** `device-delete` on an exported device answers `409` ("exported by Home
  Assistant: remove it from the export there, or forget the instance, 12.6"). On a device with
  `exported: false` it follows 3.3.
- **Leaving the export.** An entry the catalog no longer lists gets `"exported": false` and stays
  while anything 3.3 counts names it (activity steps, power sequences and `deviceIds`, another
  device's `btTriggerDeviceId`, every remote map including `bt_remote_map.json`), or a Combined
  device's `ha` command points at it. A command the catalog no longer lists gets `"exported":
  false` and stays while a key binding, a screen button, an activity step or power sequence, or a
  Combined device's `ha` command names it. Once nothing does, it is removed by the save that drops
  the last reference: a key map or screen button save, `activity-save` or `activity-delete` (which
  drops the activity's steps and its map sections, 3.3), `device-save` or `device-delete`,
  `command-delete` (a Combined device's `ha` command), or an import (9.2). The removal is written
  together with that save (one more write of `devices.json`), emits `config_changed` and is
  refused with the save while a catalog is applied (12.1). A reference dropped another way (a file
  edited by hand) is caught at the next catalog. The web UI lists the references. Sending a
  command that is not exported answers `409` ("not exported by Home Assistant"). For Home
  Assistant devices this replaces "removal is explicit" of design section 7.
- **Activity members.** A `HomeAssistant` device with no `power_on`, `power_off` or
  `power_toggle` command is not offered as an activity member; its commands can still be steps.
- **Combined devices** (3.10) may list `ha` among their `transports`, but not first (`400`). An
  `ha` command of a Combined device points at an exported command:
  `{"name": "Lights", "transport": "ha", "ha": {"device": "21", "key": "toggle"}}`, and stores no
  other field. `command-save`, `commands-batch` and the `commands` list of `device-save` take it;
  the device must be a `HomeAssistant` device with that command (`400` otherwise). A new `ha`
  command (one the Combined device did not have before the save) must point at an exported
  command: one with `exported: false` is refused (`400` "not exported by Home Assistant"). An
  `ha` command the device already has keeps pointing at its command after that command leaves
  the export; it is one of the references that keep it (above). `command-delete` removes it.
  It is sent through that device, with its rules.
- **Remotes.** A remote without the Home Assistant capability (`RF_CAP_HA_DEVICES`, bit `0x04`
  of the version report's third capability byte, docs/HARMONY_RF_PROTOCOL.md 5.3)
  gets no `HomeAssistant` devices in its Devices list and in activity device
  lists. Keys and screen buttons bound to them work on every remote, because the Hub sends the
  command. A change that touches only `HomeAssistant` devices starts no sync for those remotes.
- `config_changed` (10.10) is emitted after a catalog that changed something.
- **Downgrade.** Firmware without the bridge keeps a `HomeAssistant` device's `type` but drops
  `source`, `ha` and the command fields at its next save of `devices.json` (measured with main
  before the bridge was merged). After an upgrade again these are plain devices (above). The
  catalog does not take them back: it creates new devices with new ids. While an old device
  still has the name of a catalog entry, that catalog is refused with the clash (12.2), so the
  user deletes or renames the old device first. Deleting one adds its id to `haRetiredIds`
  (12.2), because the id once named a Home Assistant device.

### 12.4 Commands: `ha_command` (Hub to integration) and `ha_command_result`

A command of a `HomeAssistant` device, whatever started it, goes to the bridge as one message on
the bridge's connection only. It is not a bus event: it has no `seq`, and no other client sees it.

```json
{"type": "ha_command", "requestId": "4f1c9a07", "ts": 1764770000,
 "device": "21", "deviceKey": "3f2a9c41d0b84e6f8a1b2c3d4e5f6071",
 "command": "Brightness", "commandKey": "brightness", "value": 0.6,
 "origin": "remote", "slot": 1}
```

- `requestId`: chosen by the Hub at random, unique on the connection, 8 to 16 characters.
- `value`: for a `slider` command a number from 0 to 1; for a `select` command one of its
  `options`. Absent for `button` and `switch` (the integration toggles a switch).
- `by`, instead of `value`, for a `slider` marked with `by` (12.2): how much to change it, below 0
  for less, in the slider's own unit ("Steps", below).
- `origin`: `remote` (an RF remote's key or screen button, with `slot`), `bt_remote` (the
  Bluetooth remote), `activity` (a step), `repair` (Help, 4.11), `api` (REST and WebSocket: the
  web UIs, test sequences 4.8, other clients), `mqtt`, `legacy` (the Logitech protocol on port
  8088, 1.12). It follows the sender, not the route: a remote key that `hub_rf` sends over REST
  is `remote`. The `device_command` event (14.2) uses the same values.

The integration answers each one, once, on the same connection:

```json
{"action": "ha_command_result", "requestId": "4f1c9a07", "ok": true}
{"action": "ha_command_result", "requestId": "9b2e5d10", "ok": false, "error": "Entity light.living is unavailable"}
```

- `ok: true` means Home Assistant accepted the service call (it returned without an error). It
  does not mean the device reached the new state; that is what state reports are for.
- The integration runs the commands of one device in the order received, one after the other.
  A command waits at most 10 s for the device's previous one; after that it runs anyway, so one
  call that hangs does not block every later press of that device.
- It answers each command within 1.5 s of the command's arrival (not of the start of its call).
  A call that has started and is still running then is answered `ok: false` "still running"
  and allowed to finish. A `step` command, or a `by` of a slider without a `unit`, that has not
  started within those 1.5 s (it waits behind a slower call) is answered `ok: false`,
  `"error": "device busy"`, and is not run: the
  Hub sends a held key's next tick as soon as the previous one is answered (**Held keys**,
  below), so a tick run later could step after the release.
- Error texts, for information: `value out of range`, `device <key> is not exported`,
  `command <key> of <device name> is not exported`, `Entity <entity id> not found`,
  `Entity <entity id> is unavailable`, `still running`, `device busy`, or Home Assistant's own
  error message. The Hub logs them and passes them on (`502`, below), but matches none of them,
  so the texts may change.
- The Hub sends no `ack` for `ha_command_result` (the one action of section 10 without a reply).
  It takes results only from the bridge's connection; a result from any other connection, for an
  unknown `requestId`, or after the 2 s limit below is ignored (logged once).
- The Hub keeps each `requestId` waiting for its result for 2 s, in a table of 32 entries. When
  the table is full, the oldest entry is dropped and treated as if its 2 s were over (its sender,
  if one waits, gets `504`). A held key holds at most one entry (held keys, below).

**What each sender gets.** Nothing on the Hub blocks on a result for longer than 2 s, and nothing
on the main loop blocks at all:

- A single command sent as a tap (the default) by `POST /api/ir-send` (5.1), or by a
  single-command `send_command` on WebSocket (10.3) or MQTT (8.1), is answered when the result
  comes, within 2 s: `200` with `ok: true`; `502` with the integration's `error`; `504` "Home
  Assistant did not answer" (the command may still have been carried out); `503` "Home Assistant
  not connected" when there is no bridge (nothing is sent). WebSocket and MQTT replies are
  delivered later by the main loop, as `update_check` (10.6a). A REST request waits on its
  worker; at most 4 REST requests wait at once, and a fifth is answered `503` "too many waiting
  Home Assistant commands" at once.
- Every other send is handed to the bridge and answered at once (`200`, or `503` without a
  bridge): `press`, `hold` and `release` (5.1, 10.3), `live: true` presses, lists, repeats and
  `hold_secs`, the MQTT topics without a reply (8.1), test sequences (4.8) and Help (4.11).
- **Values.** Callers pass a slider or select value as `value` in `POST /api/ir-send` and in a
  single-command `send_command`. For a `HomeAssistant` command it is not the integer of 5.1: a
  value of the wrong type, outside 0 to 1, or not among the options answers `400` "value out of
  range"; a `slider` or `select` command without a value answers `400` "value required"; nothing
  is sent.
- **Fixed values in bindings.** A remote key, a screen button, an activity step or a power
  sequence step that names a `slider` or `select` command carries a fixed `value` next to the
  command name, chosen in the editor (one of the `options`, or a number from 0 to 1): `{"action":
  "device_cmd", "deviceId": "23", "command": "Input", "value": "HDMI 2"}` in a key map,
  `{"deviceId": "23", "command": "Input", "value": "HDMI 2"}` in a step. Every press sends that
  value; a held key sends it once (a `step` slider or select sends it with every tick). The save
  of such a binding or step with a value the command does not take is refused (`400` "value out
  of range", naming the binding). The app's editors set it: a percentage from 0 to 100 for a
  slider (kept to a tenth), or the value in its `unit`, on its steps, for a slider with a `unit`;
  one of the `options` for a select. It is kept as stored while the field shows it unchanged. That
  includes an option the current catalog does not offer (a media player's source list can change
  while it is off): the field says the press sends nothing until the device offers it again, and its
  "No value" entry clears it. They keep no value when the binding names another command, and save
  the binding without one while the field is empty or holds a value
  out of range, saying under the field that it sends nothing. The legacy web UI sets none, and
  keeps a value it reads while the binding names the same command. One saved without a value is
  saved, and at a press it sends nothing and is logged "value required" once; one whose value left
  the `options` in a later catalog sends nothing and is logged, like a command that is not
  exported. A value on a binding to any other command (not a Home Assistant slider or select) is
  ignored on every path, and the key is sent as without one. The text form of a sequence (4.6,
  `Type|deviceId|command|delay|hold`) gets no `value` field, so such steps are saved as JSON steps.
  A macro step (3.10) has no `value`: a macro cannot send a slider or select command. So
  an input kept as a `select` with class `input` and `stateField` `input` can be an activity's
  input step: the activity engine sends the input command with the activity's chosen option as the
  value. The integration may still export each input as its own `button` with class `input`
  instead.
- **Steps** (capability `ha_value_by`). A binding of a `slider` may carry `by` instead of `value`:
  how much each press changes it, `{"action": "device_cmd", "deviceId": "23", "command":
  "Brightness", "by": -5}`. It is in the slider's own unit: percent, or, for a slider with a `range`,
  the unit of that range (kelvin for a light's white, degrees for a thermostat's target). A number
  from -65535 to 65535, not 0. `POST /api/ir-send` and a single-command `send_command` take it too.
  Both `value` and `by`, or a `by` that is no such number, answer `400` "by out of range"; at a send,
  a command whose catalog does not mark it with `by` answers `400` "the command cannot be changed by a
  step". A save does not ask for the mark, as with an option a later catalog drops. An activity step, a
  power sequence and a macro take no `by`: they set a value.
  - The Hub does no sum: the state it knows can be seconds old. The integration adds `by` to the
    slider's present value and keeps the result within what the entity takes. For 3 s it
    counts from the value it sent last, so quick presses add up while the entity still reports the
    old one. It rounds `by` to whole steps of the slider, whole percents where it has none of its
    own (2.5 changes a brightness by 2). Less than one step of a fan's speeds or of a target is one
    step of it (a fan with three speeds goes to the next one). Home Assistant does not tell the steps
    of a volume, a brightness or a white, so there a small `by` can be less than the device's own step
    and change nothing. The brightness of a light and the speed of a fan that are off count as 0: more
    switches it on, less leaves it off. A thermostat that is off only gets the new target. A target outside the
    range is never moved the other way: `by` -1 on a frost target of 7 with a range from 15 is an
    error. An entity that tells no present value is not changed, and the result says so.
  - A held key goes on changing the slider, as a `step` command does ("Held keys", below). A slider
    with a `unit`, a thermostat's target, changes once for each press. Two `by` of one slider are two
    keys: each has its own hold, and only the same `by` twice within 90 ms is one press.
  - The app's editors offer "Set to", "Increase by" and "Decrease by" for a slider marked with `by`,
    with the amount in its unit, on its steps. For a new key the pickers leave out the commands that did
    this with a fixed amount (`bright_up`, `bright_down`, `speed_up`, `speed_down`) when the device has
    the marked slider. A key that has one keeps it, and activity steps still offer them. `volume_up` and
    `volume_down` stay on offer: they are standard commands of a media device.
- **Select options a later catalog drops.** A save takes a `select` value that a catalog could
  offer as an option, whether the current catalog offers it or not: a slider value of the wrong
  type or outside 0 to 1, or a `select` value that is not a text of 1 to 31 bytes without `<`,
  `>` or control characters, is what a save refuses as "value out of range". A media player's
  source list changes (often while it is off), and an option a catalog drops may come back with
  the next one, so the binding keeps it: at a press it is checked against the catalog of that
  moment, sends nothing and is logged "value out of range" while that catalog does not offer
  it. Test Live (4.8) sends at once, so it checks a `select` option against the current
  catalog: one it does not offer is refused (`400`).
- **Held keys.** `press` (or a tap) sends one `ha_command`. `hold` sends another one only for a
  `step` command or a `by` of a slider without a `unit`, at most every 300 ms, and only when the
  previous `ha_command` of that held key has its result (or its 2 s are over; "still running" and
  "device busy" are results): a hold tick while one is pending is skipped. So a held key has at
  most one command in flight, a slow device steps as fast as it answers, and nothing is queued that
  could keep stepping after the release: a `hold` is never queued behind a command job (10.3), on
  the WebSocket, MQTT `<base>/cmd` or the MQTT topic `<base>/send_command` (`"action": "repeat"`).
  `release` sends nothing. The 90 ms duplicate filter of `hw_action.c` applies as to any other
  command.
- **Remote keys and screen buttons** are sent and the remote moves on. A failure is logged by
  `hub_daemon` (one line: device, command, origin, the integration's error) and shows in the
  `result` of its `device_command` event (section 14).
- **Activity steps** are sent and the sequence goes on, as for any other device. A step for a
  `HomeAssistant` device while no bridge is connected is not sent: its `activity_progress` frame
  carries `"error": 503` and counts in `failedSteps` (10.9), and a dry run marks it
  `"notSent": "Home Assistant not connected"`. With the activity engine of design section 4 an
  `ha` step can be `acked`: the engine waits for the result (2 s) on its own thread.

**As implemented.** Where the text above leaves a choice open:

- `requestId` is 16 lowercase hexadecimal characters: 8 random bytes for each command, never the
  id of a command still waiting for its result.
- Checks before anything is sent, in this order: port 8088 for a `HomeAssistant` device (`403`,
  before anything else, so that port learns nothing about the device), a `device` name (`400`),
  an unknown command (`404`, REST `500` as for any device), port 8088 for a Combined device's
  `ha` command (`403`), `exported: false` (`409`), authentication off (`403`), MQTT without a
  broker login (`403`), the value (`400`), no bridge (`503`). A `release` skips the value and the
  bridge check: with no bridge, or for a slider without a value, it is answered `200` and sends
  nothing (the key it ends was never sent, or is dropped with the bridge).
- The checks of 12.1 follow the way the request came in, not the `origin` shown to Home
  Assistant: Help's answer goes out with origin `repair` but is refused over MQTT without a broker
  login (12.1).
- A device-power job (4.4b) runs through the activity queue but is a person's request: its steps
  go out with the request's origin (`api` for REST and WebSocket, `mqtt` with the broker login
  read again at each step), not `activity`, and a request whose Home Assistant step a direct
  command from there could not send (authentication off, MQTT without a broker login) is
  refused with `403` before anything is sent.
- A macro (3.10) sent by itself (not as a step of a sequence, whose steps are the sequence's,
  4.3) sends its steps later, from the main loop, with the way it was started: its
  route, broker login (read again at each step), `origin` and `slot`. So an `ha` step of a macro
  started from port 8088, or over MQTT without a broker login, is refused as the command itself
  would be (logged, nothing sent), and one started by a remote key goes out with origin `remote`
  and the remote's slot. The macro's start is answered as before; its other steps still run.
- A refused command is logged once per key press, not again for each beat of a held key.
- The same order and gaps as any other command: the 90 ms duplicate filter (a tap or press
  refused with `503` before it went out does not count as the first), `interKeyDelay` and
  `interDeviceDelay` for senders that are not live, and one send at a time, so the commands of a
  device reach the bridge in the order they were sent.
- `hold` of a command that neither has the class `step` nor was pressed with a `by` that repeats
  ("Steps", above) sends nothing, and so does a `hold` with no held
  key (no `press` before it, or after the `release`). A held key the bridge never answers sends
  no tick until its entry's 2 s are over. A tick goes when 250 ms have passed since the last
  one: the senders beat every 300 ms, and a beat that comes a few ms early must not cost a tick
  (600 ms).
- The 90 ms duplicate filter does not apply to a `slider` or `select` command with a value: two
  values in a row are two requests. It does apply to a `by`: the same press seen twice would change
  the slider twice.
- An activity step never sends a command of a `HomeAssistant` device, or a Combined device's
  `ha` command, as an infrared code: not when it is refused, and not when the device has no such
  command (the fallback that sends a step's command name as a code when it starts with `F` or
  `0000` is for the other devices).
- A device's `btTriggerDeviceId` that names a `HomeAssistant` device (12.3 counts it as a
  reference) fires on that device's commands, once their checks passed, as for any device.
- Powering a `HomeAssistant` device by class, the engine takes a command Home Assistant still
  exports: a `power_on` with `exported: false` is passed over for an exported `power_toggle`.
- Results are read by the main loop, which can be busy for seconds (a command list's gaps, a
  test sequence, an MQTT job). A command's 2 s end only once the main loop has read the
  bridge's socket empty after them, and at the latest 2 s later: an answer that came in time and
  waited unread counts. So a sender can wait up to 4 s when the main loop was busy.
- The table of 32 entries holds every sent command, waited for or not; a full table drops the
  oldest (`504` to its sender if one waits).
- A dry run of the Hub (`hub_daemon --dry-run`) logs a Home Assistant command and sends nothing,
  as for every other device; without a bridge it answers `503` as a real send does.
- An activity's Home Assistant steps go out with origin `activity` whoever started it (decided,
  12.1): port 8088 (`runactivity`) and MQTT `<base>/activity/set` without a broker login start
  activities, as a remote key does. Help's answer is a device command and is refused there.
- Fixed values: a value is checked when a key map (6.7, 7.6, the screen layout, device pages
  included), an activity (4.6), a test sequence (4.8) or a device's power sequences (3.2, against
  the device's own commands) are saved, and again at every send. A missing value is not refused
  at a save (decided: no save of today's editors may fail); the refusal of a wrong one names the
  binding. A power sequence step is checked against the commands stored before the save: a
  command added in the same device save is not checked then, only at the send. A catalog that
  removes an option a binding uses is accepted; the binding then sends nothing and is logged. A
  save checks every binding in its body: a key map and an activity are sent whole, so the next
  save of that slot's map or of that activity answers `400` "value out of range" until the
  binding is changed; a device save checks the power sequences only when its body carries them.
  An activity or device save drops the value of a step whose command takes none. A `hold` beat
  is not checked again; a `step` slider or select sends its press's value with every tick.
  hub_rf sends a binding's value with the key (the key channel datagram's `value`, the fallback
  request's body; an event longer than the key channel's 512 bytes goes as the fallback request),
  the Bluetooth remote with its binding; the remote's slot goes with the device page, screen
  buttons and favourites. `hub_daemon` ignores the value of a remote's post (origin `remote` or
  `bt_remote`) for any command other than a Home Assistant slider or select, as the key channel
  does (5.1). A stored step keeps its value in 33 bytes (a number with all its digits, or an
  option of at most 31 bytes). The MQTT alias payload is a value only when it reads whole (no
  trailing text).
- A failed command (`502`, `504`, `503` while it waited) is logged in one line: command, device,
  `requestId`, origin, code and the integration's error. Ignored results are logged at most once
  a second, with the number ignored since.
- `ha_bridge` is announced in the capabilities (1.2, 10.14) since 12.1 to 12.6 work; the remote
  capability filter (12.3 "Remotes") follows in step 2 (discussion #461).

### 12.5 State: `device_state`

The bridge reports the state of the devices it marked `"state": true`, keyed by the Hub device ids
of 12.2, with the object, the routes and the rules of section 13 (design section 5.1 and 5.2)
(`"reporter": "ha"`; `level` for brightness, position, speed or a thermostat's target, `color_temp`
or `hue` for a light's white or colour, `mode`, `fan_mode` and `temperature` for a thermostat). That section is the reference;
in short: one report for all devices, changes coalesced over 2 s (0.2 s for a level a command just
set, 13.4 rule 6), a heartbeat at least every 30 s, a device is `unknown` after 90 s without a
report, never written to flash.

- Reports with `"reporter": "ha"` are taken only from the bridge's connection while an instance
  is stored (13.4), so no other client can claim these devices or replace the bridge's reports
  (design 5.2, rule 7).
- When the bridge's connection closes, a command waiting for a result and every later send
  answer `503` at once, while the reported state follows the 90 s rule: a bridge that reconnects
  within that time keeps its devices' state.
- A Hub with the capability `device_state` keeps and publishes the state (section 13); one with
  `device_state_reports` accepts reports as well (13.4). On a Hub without it, `state` is stored
  and `stateSource` shown, a `ha` device stays `unknown`, and the UIs show no state; the
  integration sends `state: false` for every device there (12.2). Without a stored instance,
  any admin client may report as `ha` (13.4).

### 12.6 Bridge status and forgetting the instance

`GET /api/ha-bridge` (every role: it is added to the `user` role's `GET` row of 11.5), the event
`ha_bridge` on the bus (sent when the bridge connects or leaves, when a catalog changes
something, after a forget, and when `devices` or `notExported` change otherwise: a removal by a
save (12.3), a `device-delete` of a `HomeAssistant` device, an import), the same object as `ha_bridge` in the snapshot (10.14), and on
MQTT the retained topic `<base>/ha_bridge`:

```json
{"type": "ha_bridge", "seq": 88, "ts": 1764770000, "connected": true,
 "instance": "8a0c5bd3e2c14b8f9d7e6a5b4c3d2e1f", "name": "Home",
 "since": 1764769000, "devices": 12, "notExported": 1}
```

- `devices`: the `HomeAssistant` devices the Hub keeps; `notExported`: those of them with
  `exported: false`.
- `since`: when the bridge connected, or, while `connected` is false, when it last left. The
  time it left is stored with the instance (written once per disconnect), so after a restart
  `since` still shows it; it is `null` only while no instance is stored or the stored instance
  never connected since it was stored. `instance` and `name` are the stored ones (12.1), `null`
  when none is stored.
- The web UI and the remotes grey the `HomeAssistant` devices while `connected` is false.
- Every role sees this object and the exported devices in the inventory (the registry ids in
  `ha.key`, `area`, `group`, the instance id and name). None of it is secret.

`POST /api/ha-bridge/forget` (admin; the web app's Home Assistant bridge card under Settings, Integrations has a button for it):
forgets the stored instance, closes the bridge's connection if there is one, and treats every
`HomeAssistant` device as an entry that left the export (12.3): those nothing refers to are
removed at once, the others stay with `exported: false` until their references are gone. When
none is kept, it also clears `haRetiredIds` (12.2); `haNextId` stays. The next instance to send
a catalog takes the place.
Answer: `{"ok": true, "removed": 9, "kept": 3}`.

`GET /api/ha-bridge/icons` (every role) and `POST /api/ha-bridge/icons` (admin): the icons the
touchscreen remotes that report `RF_CAP_HA_DEVICES` draw for Home Assistant (chosen in the web
app under a remote's settings, for every remote):

```json
{"icons": {"homeassistant": "home.png", "ha_light": "bulb_on.png", "ha_cover": null}}
```

- The keys: `homeassistant` (the "Home Assistant" row), then the groups
  `ha_light`, `ha_switch`, `ha_input_boolean`, `ha_cover`, `ha_fan`, `ha_media_player`, `ha_scene`,
  `ha_climate` (capability `ha_climate`).
- A value is the file name of an icon of the Hub's lists (`GET /api/icons`, a custom icon), 5 to 63
  characters ending in `.png`; `null` or `""` goes back to the remote's own icon. A key not named
  stays as it is.
- Answer, for both: `{"ok": true, "icons": {...}}` with the icons chosen. `400` for another key, a
  name that is not one, or a body without `icons`; `500` when the file cannot be written.
- The Hub keeps them in `/data/harmony/config/ha_icons.json` and sends them to the remotes at once
  (`RF_MSG_HA_BRIDGE`, docs/HARMONY_RF_PROTOCOL.md 5.3).

An instance refused because another one was stored (`409`, `"reason": "instance"`) learns that
the place is free from the `ha_bridge` event the forget sends, whose `instance` is `null`; the
integration then sends its catalog again. A forget does not reset the 5 s rule of 12.1: that
catalog may still be answered `429`, and is sent again after `retry_after`.

### 12.7 Sections changed with it

Done with 12.1, 12.2, 12.3 and 12.6: section 10's introduction and 10.7d (frame size), 10.14
(the snapshot field), 10.15 (the bridge's ping), 11.5 (the new routes), 8.1 (the topic,
addressing by id), 1.12 (port 8088), 3.2 (names, ids and the `409` while a catalog is applied),
3.3, 3.5 to 3.7, 3.10, 5.1 and 9.2 (the rules above), 10.3 (addressing by id).

Done with 12.4: 1.12 (`holdAction` `403`), 3.10 (an `ha` command is sent), 4.11 (Help), 5.1
(the answers and values), 8.1 (the MQTT refusal), 10.3 (the acks), 10.9 (the `503` step).

Done with 12.5: section 13 (the reports of the `ha` source).

Done with the fixed values of 12.4: 4.6 and 4.8 (the steps), 6.7 and 7.6 (the bindings), 8.1
(the alias topic's payload), 1.12 (`changeChannel` `403`).

Done with the steps of 12.4 (`by`): 5.1, 6.7, 7.6 and 10.3 (where it is taken), 14.1 (the event).

Done with the capability: 1.2 and 10.14 (`ha_bridge` in `capabilities`).

## 13. Device state (roadmap 3.4 and 3.5)

**Status: implemented.** Two capabilities (`GET /api/status`, the snapshot's
`hub.capabilities`) say how much of it a Hub has: `device_state` when the state can be read
(13.5) and the measured sources work (13.2, 13.3), `device_state_reports` when reports of the
`ha` source are accepted as well (13.4), and `plugin_state` when plugins report over
`HARMONY_HUB_SOCKET` (roadmap 1.5). `docs/ACTIVITY_FSM_DESIGN.md` section 5
holds the reasons; this section is the reference for the formats and the rules.

What it does: the Hub keeps, for each device that has a state source, whether the device is on,
which input it is on and whether the source can see it at all. Two sources are measured by the
Hub itself (a Bluetooth link, a network probe); two are reported by another party (Home
Assistant, a plugin). The activity engine uses it: it leaves out a step whose result the state
shows already (4.6b), and a `verified` step waits for the state (4.6).

### 13.1 State sources

Each device has a `stateSource` in its configuration (3.2). Without one it is `assumed`.

| `stateSource` | How the state is known | Allowed on |
|---|---|---|
| `bt_link` | the device's Bluetooth link to the Hub (13.2) | a device with a `bdaddr` |
| `probe` | a TCP connection or an HTTP request the Hub makes (13.3) | any device |
| `ha` | reports from the Home Assistant integration (13.4) | any device; a `HomeAssistant` device gets it from its catalog entry (12.2) |
| `plugin` | reports from the device's plugin (13.4) | a device with a `plugin` (3.2, 3.10); on a Combined device with several `plugins`, the primary `plugin` reports |
| `assumed` | nothing: the activity engine keeps the state it assumes today | any device |

A save with a source the device cannot have (`bt_link` without a `bdaddr`, `plugin` without a
`plugin`) is refused (`400`, naming the field) when it names `stateSource` or `stateProbe`, or
when it makes usable settings unusable (it removes the `bdaddr` a `bt_link` device needs). A
device whose settings stopped being usable outside a save (`bt-forget-host` removed its
`bdaddr`) can still be saved without them; it runs as `assumed` until they are fixed. An import (9.2) does not run these checks, so the
loader does: a device whose source it cannot have, or a `probe` without a target, runs as
`assumed` and is logged, and so does every `probe` device past the 32nd (in the order of
`devices.json`): its probe is not started.

The Hub's device state table holds at most 96 devices (`MAX_IR_DEVICES`): 64 places are reserved
for `HomeAssistant` devices (12.2, at most 64) and at most 32 non-`HomeAssistant` devices can have
a state source other than `assumed`, all sources together (`bt_link`, `probe`, `ha` and `plugin`).
A save that would make a 33rd non-`HomeAssistant` device with a source is refused (`400`, `"error":
"at most 32 devices other than Home Assistant devices can have a state source"`). Both limits are counted
as the loader counts: in the order of `devices.json`, the first device of each id only (the Hub
sends to the first device of an id, so a later one with the same id gets no state), a device whose
source the loader runs as `assumed` not counted. Past the limit (an import) the loader runs every
further plain device with a source as `assumed`, logged. Changing a device's source drops its state: the
device is `unknown` until the new source gives a value.

### 13.2 Bluetooth link (`bt_link`)

The state follows the link between the Hub and the device's Bluetooth host (6.1):

- link up: `power` `on`, `available` true;
- link closed by the host and still down 10 s later, or a connection attempt by the Hub that
  times out: `power` `off`, `available` true. A host that drops its link and opens it again
  while it is on (Android TV boxes do now and then) stays `on`;
- no attempt since the Hub started, or the link closed by the Hub itself (a power-off step,
  6.4): `unknown`, `available` false. The Hub does not try to connect only to learn the state.

A host that drops its link when it powers off (most TVs and Android TV boxes) gives a real on and
off, late by as long as the host keeps the link after it goes to sleep (about 20 s for an Android
TV box after `Sleep`). A host that keeps its Bluetooth radio up in standby stays `on`: use `probe`
or `ha` for it.

The Hub closes a host's link after its power-off step and does not connect to hosts while no
activity runs. So after "everything off" a `bt_link` device is `unknown`, not `off`, until the
next activity opens its link: `bt_link` tells which devices came on, not which went off.

For `bt_link`, `age` (13.5) counts from the last link event, so a host that has been on for hours
shows a large `age`: here it is not a measure of freshness. The link itself is live.

The link events come from `hub_btstack` itself (6.9): once it sent a `HELLO`, `hub_daemon` follows
its `LINK_UP`, `LINK_DOWN` and `LINK_GONE` events and no longer reads the status file for the
state, so a change counts at once and not at the next read. Its process gone (checked once a
second) makes every `bt_link` device `unknown` until the next `HELLO`. With an older `hub_btstack`
(no `HELLO`) the state comes from its status file, as follows; the rules are the same either way,
and the file is still written for the other readers. In the status file each host carries `link_end` (how its
link last ended: `host`, `hub`, `timeout`, `failed`, or null while it is up or before any event)
and `link_ms` (when, in `hub_btstack`'s monotonic milliseconds). `timeout` is a page or
connection timeout (nobody answered); any other failed attempt is `failed` and changes nothing,
and it does not replace an earlier `host` or `hub` end. A `hub_btstack` that is not running (its
status file names a process that is gone, or there is no file) makes every `bt_link` device
`unknown`. `hub_daemon` reads both fields for the state and removes them from the object
it passes on (`GET /api/bt-status`, the `bt_status` event, MQTT `<base>/bt`), so a failed
reconnect every few seconds is not a `bt_status` change.

### 13.3 Network probe (`probe`)

The device configuration carries the target:

```json
"stateSource": "probe",
"stateProbe": {"host": "192.168.1.40", "port": 8009}
```

or `"stateProbe": {"url": "http://192.168.1.40:8080/status"}`. A device without `stateProbe` uses
a TCP connection to `netHost:netPort`: an HTTP or TCP device (3.9) its own, a Combined device
(3.10) that of its first `http` or `tcp` transport. Any other device needs `stateProbe`: a save
with `probe` and no target is refused (`400`). The target, its URL included, is shown to every
role (`GET /api/inventory`, exports) like `netHost`: a URL is no place for a key or a password.

- A TCP probe is a connection opened and closed again; nothing is sent. An HTTP probe is one
  `GET` with `Connection: close`; any answer from 200 to 299 counts, and its 2 s cover the
  connection, the request and the status line together. Only `http://` URLs are taken: for a
  device that answers on HTTPS only, probe its port with TCP.
- A target given as a host name (3.9 allows names) is resolved outside the round, at most every
  5 minutes, and the round uses the last address. A name that does not resolve leaves its
  device `unknown` and, while it is being resolved, delays one round by the resolver's timeout,
  not every round: once the lookups of a round took a second, the names still due wait for the
  next round. A name that resolved before and then fails a lookup keeps its last address until a
  lookup gives another one (it is logged once); a name that never resolved is tried again after
  30 s, then every 5 minutes once it has an address.
- One success gives `power` `on`; two failures in a row give `power` `off`. `available` is true
  once a probe ended either way. A probe the Hub cannot start (no route, network down, no socket)
  did not ask the device, so it is no failure: two such rounds in a row make the device `unknown`
  and not `available`, never `off`. A refused connection is the device's answer: a failure.
- Every 10 s the worker thread starts every probe at once (non-blocking connections, one
  `poll`), each with a 2 s timeout, so a round takes at most 2 s however many devices are off
  (name lookups aside, above):
  a host that is off usually answers nothing, and each of its probes runs to the timeout. One
  thread for all probes; the key path and the steps never wait for it. The next round starts
  10 s after this one started, so a round made late by lookups is not followed by another at once.
- At most 32 devices can have a probe. A save that would make a 33rd is refused (`400`, `"error":
  "at most 32 devices can have a probe"`); the 32 non-`HomeAssistant` devices with a source of any
  kind (13.1) count too.
- A round in which `poll` itself fails ends at once: its probes still open got no answer, so they
  count as probes the Hub could not run (above), not as failures.
- The target is checked at save as `netHost` is (3.9): an address on the Hub itself is refused.
  A host with a `:` is refused too, in `{"host", "port"}` as in the URL's host: the probe
  resolves IPv4 only, so an IPv6 address could never be reached, and a port goes in `port`. A
  device's own `netHost` with a `:` (3.9 allows IPv6 there) is no default target: `probe` then
  needs `stateProbe`.
  A name is checked again at each lookup, as the send path checks at each send: a name that now
  resolves to an address on the Hub counts as not resolved.
- A probe cannot tell a device that is off from one that left the network, and a device that
  answers in network standby reads as `on`. Choose a port that only answers while the device is
  on (a TV's casting or remote-control port, a streamer's local API).

### 13.4 Reports (`ha`, `plugin`)

A Hub that accepts reports announces `device_state_reports`. Until a device's reporter sends a
report, a device with `ha` or `plugin` is listed as `unknown`, not `available`, with its display
fields null. A `plugin` device's reporter is its plugin, which sends the report as a state
datagram to `HARMONY_HUB_SOCKET` (capability `plugin_state`, `docs/PLUGINS.md`); a plugin that
sends none leaves its devices `unknown`.

A reporter sends the state of every device it reports in one object:

```json
{"reporter": "ha", "session": 1764769912000, "seq": 17,
 "states": [
   {"device": "3", "available": true, "power": "on", "input": "HDMI 2",
    "volume": 0.35, "muted": false, "playing": "playing", "app": "Netflix",
    "title": "Pilot", "artist": null, "album": null, "elapsed": 42, "duration": 2700},
   {"device": "12", "available": true, "power": "on", "level": 0.5, "color_temp": 0.25, "hue": null},
   {"device": "14", "available": true, "power": "on", "level": 0.4, "mode": "Heat", "fan_mode": "Auto", "temperature": 21.3}
 ]}
```

| Field | Values |
|---|---|
| `reporter` | `ha`, or the plugin id for a plugin |
| `session` | integer from 0 to 2^53 - 1, higher each time the reporter starts (its start time in milliseconds since 1970 does) |
| `seq` | integer from 0 to 2^53 - 1, higher in each report of a session |
| `states[].device` | Hub device id |
| `available` | bool: the reporter can see the device; required |
| `power` | `on`, `off` or `unknown`; required. A device with no power state, such as a cover, reports `unknown` |
| `input` | 1 to 63 bytes, or null: an input name of the device as configured on the Hub; for a `HomeAssistant` device, one of the `options` of its input `select` (12.2: the first exported `select` of class `input`, or without a class with `stateField` `input`). When the device has an input list (its own `inputs`, 3.2, or a `HomeAssistant` device's view, capability `device_inputs`), `input` must be one of its names, from either reporter (`ha`, or a plugin's state datagram), compared without case for ASCII letters (the exact name first). Another name is dropped: the entry is applied with `input` null, `available`, `power` and the display fields as reported, and the answer names the device in `inputs_dropped` with `"error": "input is not one of the device's inputs"` (below). An `input` that breaks the rule above (empty, longer than 63 bytes, not a string, not UTF-8 text) still rejects the entry, list or not. A name equal to one of the list only without case is stored, and given out, as the list spells it (a report of `"hdmi 1"` is read back as `"HDMI 1"`). When the list changes, a stored input follows it: given out as the list now spells it (a `device_state` event; `since` stays, the input is the same), or `null` (a `device_state` event; `since` moves) when the list no longer has the name; the rest of the state is kept until the next report. A read right after the save (`GET /api/device-state`, the snapshot, the MQTT list) already gives the input that way. A device without a list takes any text that keeps the rule above: there is nothing to compare it with |
| `volume`, `muted`, `playing`, `app` | 0 to 1, bool, `playing` / `paused` / `idle`, string up to 32 bytes; each may be null or left out |
| `title`, `artist`, `album` | string up to 127 bytes each (capability `device_state_media`), UTF-8 text without control characters; each may be null or left out |
| `elapsed`, `duration` | integer seconds from 0 to 2147483647 (capability `device_state_media`); each may be null or left out. `elapsed` is stored with the Hub's wall-clock timestamp `elapsedAt` (ms, output only, null when `elapsed` is null or the Hub clock is unset) so clients extrapolate `elapsed + (now - elapsedAt) / 1000` while `playing` is `playing`. A report whose only change is smooth `elapsed` progression updates the stored value without sending a `device_state` event or republishing retained MQTT; a jump of more than 2 s from the extrapolated position (or a `playing` / track / presence change) sends an event. `duration` may be null for live streams or radio, and `elapsed` is not restricted against `duration` |
| `level` | 0 to 1 (brightness, position or speed; a cover's position: 0 closed, 1 fully open; a thermostat's target within the `range` of its `slider`, 12.2, also while it is off); may be null or left out |
| `color_temp`, `hue` | 0 to 1 each (capability `ha_light_color`), a light's white (0 the warmest, 1 the coldest) and colour (0 to 1 for 0 to 360 degrees); each may be null or left out. A light shows one of them: the reporter fills in the one its `color_mode` names and sends null for the other, since Home Assistant can give an `hs_color` for a light in white too. A light with only colours names no white: there a colour close to a white Home Assistant mixes is sent as that `color_temp`. A colour without saturation has no `hue`: null |
| `mode`, `fan_mode` | string of 1 to 31 bytes each (capability `ha_climate`), a thermostat's mode and fan speed: one of the `options` of its `select` with that `stateField` (12.2); each may be null or left out. A thermostat whose mode is off reports `power` `off`; one with any other mode reports `on` |
| `temperature` | a number from -999 to 9999 (capability `ha_climate`), the temperature a thermostat measures, in the `unit` of its target; may be null or left out |
| `commands` | object or null, optional: the state of single commands of the device, by command name, for a device that is a group of things switched one command each (the lights of a room behind one MQTT device, for example). Each value is `"on"`, `"off"`, `"unknown"`, or `{"power": ..., "level": 0 to 1 or null}`. A level is kept in whole percent (0.455 is given out as 0.46). Names are 1 to 63 bytes of UTF-8 text without control characters, each once per device (without case for ASCII letters), at most 24 per device; a name the device does not have is kept and shown nowhere. `commands` never rejects the entry: what cannot be kept is left out and listed in `commands_dropped` (below). The name is that of the command on the Hub: after a command is renamed there, the reporter must send the new name. A device whose `available` is false has every command `unknown`; a device left out of a report, or whose reporter went silent for 90 s, loses its command states. A plugin reporter may send them too. `GET /api/device-state` and the `device_state` event list them under `commands` (power and level), only for a device that has some. The remotes that report `RF_CAP_UI_STATE` draw them on the on-screen buttons, favourites and device page rows that send that command, compared without case for ASCII letters, at most 256 per remote, the buttons first (`docs/HARMONY_RF_PROTOCOL.md`, `RF_MSG_UI_STATE`) |

`input`, `app`, `title`, `artist`, `album`, `mode` and `fan_mode` are UTF-8 text without control characters (U+0000 to U+001F, U+007F to
U+009F): they go out unchanged in every reader's JSON, and a WebSocket text frame that is not
valid UTF-8 makes a browser close the connection. Markup such as `<` is text; the reader escapes
it.

Ways in, all with the same object:

- WebSocket action `device_state` (admin), with `msgId`; the reply is an `ack` with the fields
  of the REST answer;
- `POST /api/device-state` (admin);
- MQTT `<base>/device_state/report` (the broker is trusted as admin, 8.1; no reply). A report
  that comes with the retain flag is ignored, here and as the `device_state` action on `<base>/cmd`: the broker replays it at every subscribe, and after a
  Hub restart it would show an old state as fresh (rules 3 and 5);
- for `plugin`, the plugin's state datagram sent to `HARMONY_HUB_SOCKET` (`/tmp/plugins/hub.sock`, roadmap 1.5).

A report must fit the way it travels: a WebSocket frame of at most 4095 bytes (a longer one
closes the connection, section 10), or 65535 bytes on a connection that upgraded with an admin
token while authentication is on (the bridge's, 12.1), an MQTT packet of at most 8 KiB (a longer
one is dropped, 8.1), a REST body of at most 64 KiB. A full report with display fields is about
200 bytes per device, so about 15 devices fit a 4095-byte frame, 35 an MQTT packet, and all 96 a
65535-byte frame; another reporter with more uses `POST /api/device-state`. `commands` adds to that:
24 names of 12 bytes are about 1.1 KB as objects with a level, 0.55 KB as plain `"on"` / `"off"`, so
about 3 such devices with levels fit a 4095-byte frame, 7 an MQTT packet and 59 a 65535-byte frame.
A reporter sends the plain form for a command without a level, and when a report gets too long it
leaves out `commands` first: the rest of the entry matters more. The retained MQTT list (8.1) is not
published while it is longer than 64 KB, which about 50 devices with 24 command states each reach.

`"reporter": "ha"` has one sender. While a Home Assistant instance is stored (12.1), reports with
it are taken from the bridge's connection only; from any other client the whole report is
refused (`403`, `"error": "reporter ha is the Home Assistant bridge"`): the sender is an admin,
but not this reporter. REST and MQTT are other clients too. The bridge's connection is its socket
as it was when it became the bridge: a later client on a reused socket is not the bridge. Without
a stored instance any admin client may report as `ha`.

A plugin reports only through the plugin protocol: on the three ways in above, `reporter` must be
`ha`, and any other value refuses the whole report (`400`, `"error": "plugins report through the
plugin protocol"`). `ha` is reserved: no plugin can have it as its id (nor `hub`, the name of the
Hub's own socket).

`"states": []` is a valid report: every device that reporter reported before goes to `unknown`,
and the report counts for `seq` and the 90 s rule like any other.

Answer: `{"ok": true, "accepted": 2, "rejected": [{"device": "9", "error": "state source is probe"}]}`.
An entry is rejected when the device does not exist, its `stateSource` does not match the
reporter (`ha` takes reports from `ha` only, `plugin` from that device's plugin only; a device
the loader runs as `assumed`, 13.1, gives `"state source is assumed"`), or a value is out of range
or missing (`available` and `power`), or `input`, `app`, `title`, `artist` or `album` is not UTF-8 text without control
characters; the other entries are applied. The first reason found is given. A device of the
reporter whose entry is rejected is not applied: like a device left out it goes to `unknown`
(rule 1). `age` (13.5) counts from the last report that applied an entry of that device.

An entry whose `input` is not one of the names of a device that has an input list (see the
`input` row above) is not rejected: it is applied with `input` null and counted in `accepted`,
and the answer lists the device in `inputs_dropped`, left out when no input was dropped:
`{"ok": true, "accepted": 1, "rejected": [], "inputs_dropped": [{"device": "3", "error": "input is not one of the device's inputs"}]}`.
The input is checked only for an entry the reporter owns: a device whose `stateSource` does not
match is rejected with that reason and is never in `inputs_dropped`. The WebSocket `ack` and the
reply of the `device_state` action on `<base>/cmd` carry the list like the REST answer;
`<base>/device_state/report` has no reply and a plugin's state datagram gets no answer: for
those the Hub logs the dropped input (on MQTT a warning at most once a minute).

Command states that cannot be kept (a name that breaks the rule above or comes twice, a 25th name, a
value that is not one of those listed) do not reject the entry either: it is applied with the others, and
the answer lists the device in `commands_dropped`, left out when nothing was dropped, with the names
(cut to 63 bytes; one that is not such text is not listed) and the first reason:
`{"ok": true, "accepted": 1, "rejected": [], "commands_dropped": [{"device": "3", "commands": ["Lamp 2"], "error": "a command's power must be on, off or unknown"}]}`.
It goes the same ways as `inputs_dropped`, the log included.

Each entry needs `device` as a string of 1 to 63 bytes: an entry that is not an
object, or has no such `device`, refuses the whole report (`400`), as it cannot be named in
`rejected`.

The whole report is refused when:

- `400`: it is not valid JSON, `reporter`, `session` or `seq` is missing or out of range,
  `reporter` is not `ha` (above), `states` names a device twice, or `states` has more entries
  than the Hub's device limit (96);
- `403`: `reporter` is `ha` and the sender is not the bridge (above);
- `409`: a report out of order. `{"ok": false, "error": "seq not newer", "last_seq": 17}`: the
  same `session` with a `seq` not higher than the last one accepted.
  `{"ok": false, "error": "session older", "last_session": 1764769912000}`: a lower `session`
  than the last one accepted, such as a late report from the reporter's previous run. A higher
  `session` is a restart of the reporter and starts a new count of `seq`. When the reporter's
  devices go to `unknown` after 90 s of silence (rule 3), the Hub forgets its session too. A
  reporter whose clock went back does not need to wait for that: it can go on at once with
  `last_session + 1` from this answer (on MQTT there is no answer: it waits the 90 s);
- `429` `{"ok": false, "error": "too many reports", "retry_after": 1}`: more than one report per
  second from that reporter. Only accepted reports count (a `409` does not use up the second, so a
  reporter can go on at once with `last_session + 1`); the REST answer also has `Retry-After: 1`.

The checks run in this order: the `400`s, the `403`, the `429`, the `409`s, then the entries.
`last_seq` and `last_session` are printed as whole numbers (no exponent, no rounding) up to
2^53 - 1.
Send `session` and `seq` as plain digits: a number with a fraction or an exponent that
rounds to an integer is read through a double, and past 16 digits the C library of the Hub
may round it differently from the reporter's.

Rules (design section 5.2):

1. **One report, all devices.** An accepted report replaces everything that reporter said
   before: a device it reported earlier and leaves out now goes to `unknown`.
2. **Never invent state.** A field the reporter cannot read is `unknown` or null, never `off`. An
   entry with `available` false has `power` `unknown`; the Hub stores it that way whatever the
   entry says.
3. **Freshness on the Hub's clock.** A reporter sends a report at least every 30 s even when
   nothing changed. When the Hub has accepted nothing from a reporter for 90 s (measured on its
   own monotonic clock), every device of that reporter goes to `unknown`. The reporter's own
   time is never used.
4. **A reporter that stops says nothing.** There is no last "off" when a reporter shuts down; the
   90 s rule handles it.
5. **RAM only.** Reports are never written to flash and are not part of a backup. After a Hub
   restart every reported device is `unknown` until its next report.
6. **Changes are coalesced by the reporter** over 2 s; the Hub's 429 is the backstop. A level that
   a command of the Hub just set or stepped is reported after 0.2 s, so that the remote's screen
   follows its key; the changes after it wait their 2 s.
7. **One reporter per device.** The device's `stateSource` names the only reporter it takes
   (13.1). Two Home Assistant instances reporting the same device are not supported; the bridge
   already takes one instance (12.1).
8. **Display fields do not drive anything.** `volume`, `muted`, `playing`, `app`, `level`,
   `color_temp`, `hue`, `mode`, `fan_mode`, `temperature`, `title`, `artist`, `album`, `elapsed`, `elapsedAt`, `duration` and `commands` are for the interfaces; only `available`, `power`
   and `input` will be used by the activity engine.

The reporter maps its own vocabulary to these fields (for a Home Assistant media player,
`standby` is `off`; `idle`, `playing` and `paused` are `on`). The Hub does not read entity ids,
platforms or service names.

### 13.5 Reading the state

`GET /api/device-state` (every role: added to the `user` role's `GET` row of 11.5), optionally
`?device=<id>`:

```json
{"ok": true, "devices": [
  {"device": "3", "source": "ha", "available": true, "power": "on", "input": "HDMI 2",
   "volume": 0.35, "muted": false, "playing": "playing", "app": "Netflix", "level": null,
   "color_temp": null, "hue": null, "mode": null, "fan_mode": null, "temperature": null, "title": "Pilot", "artist": null, "album": null, "elapsed": 42, "elapsedAt": 1764770004000, "duration": 2700,
   "since": 1764770000, "age": 4},
  {"device": "5", "source": "bt_link", "available": true, "power": "off", "input": null,
   "since": 1764768800, "age": 1210}
]}
```

- Only devices whose `stateSource` is not `assumed` are listed, and only while the device can have
  it (13.1). `?device=` of a device that is not listed gives an empty `devices` list, not `404`.
- `since`: when `available`, `power` or `input` last changed (Hub clock, seconds; null while the
  clock is not set, that is before 2024-01-01). `age`: seconds since the source last gave a value
  (a probe, a link event, a report that applied an entry of the device, 13.4); null before the
  first one. The Hub measures both
  on its monotonic clock: `since` is the same at every read until the entry changes, and moves
  only when the Hub clock steps by more than a second. It goes from null to a number when the
  clock is set; that alone sends no event.
- Display fields are present for `ha` and `plugin` sources only, always all sixteen (null when the
  reporter did not send them).
- `commands` (13.4, capability `device_state_commands`) is present only when the reporter gave
  command states: an object by command name, each `{"power": "on", "level": 0.45}` (`level` null
  when there is none).

The event `device_state` on the bus carries the entries that changed, each whole, with the same
fields as in `GET /api/device-state` (except the removed form below): a field is never left out
because it did not change, and null means not known.

```json
{"type": "device_state", "seq": 91, "ts": 1764770004,
 "devices": [{"device": "3", "source": "ha", "available": true, "power": "off", "input": null,
              "volume": null, "muted": null, "playing": null, "app": null, "level": null,
              "color_temp": null, "hue": null, "mode": null, "fan_mode": null, "temperature": null, "title": null, "artist": null, "album": null, "elapsed": null, "elapsedAt": null, "duration": null,
              "since": 1764770004, "age": 0}]}
```

It is sent when any field of an entry other than `age` changes, at most once per second per
device (changes in between are merged into the next event). A device that leaves the list (it is
deleted, or its `stateSource` becomes `assumed`) is sent once as `{"device": "3", "removed": true}`,
so a client that builds its view from events drops it.

The snapshot (10.14) has `device_state` with every entry. MQTT publishes the full list, retained,
on `<base>/device_state`, rebuilt from the Hub's list each time (never the last partial event):

```json
{"type": "device_state_list", "ts": 1764770004, "devices": [ ...every entry, as in GET... ]}
```

It is published at most once per second (changes in between are merged), at every connect and
`sync`, once the Hub clock is set or steps after a publish (`since` goes from `null` to a time,
or moves, without a `device_state` event; checked every 5 s), and after a Hub restart with every entry as it is then (`unknown` for reported devices),
which replaces the old retained copy. A device that left the list is simply not in it.

### 13.6 Sections changed with it

The measured part (13.1 to 13.3, 13.5) changed: 1.2 and 10.14 (the capability, the snapshot
field), 3.1 and 3.2 (`stateSource`, `stateProbe` and their checks), 3.10 (a combined device's
source), 8.1 (`<base>/device_state`), 9.2 (the loader's checks after an import), 10.13f (the
`device_state` event), 11.5 (`GET /api/device-state` in the `user` role's `GET` row) and 12.5
(the bullet on the capability). Reports (13.4) changed: 1.2 and 10.14 (the capability
`device_state_reports`), 8.1 (`<base>/device_state/report`, and `device_state` on `<base>/cmd`),
10.7e (the `device_state` action), 11.5 (`POST /api/device-state` admin only, and the WebSocket
bullet: the `device_state` action is admin only), 12.5, and `docs/PLUGINS.md` (the reserved id
`ha`). The plugin state datagram (capability `plugin_state`) changed 1.2 and 10.14 (the
capability) and `docs/PLUGINS.md` (the state datagram to `HARMONY_HUB_SOCKET` and its rules).
Optional media metadata fields (capability `device_state_media`) extended 1.2, 10.14, 13.4, 13.5,
`docs/PLUGINS.md` and `docs/openapi.yaml` with `title`, `artist`, `album`, `elapsed`, `elapsedAt` (output only)
and `duration` on `device_state` entries. A light's white and colour (capability `ha_light_color`)
extended 1.2, 10.14, 12.2, 12.3, 13.4, 13.5 and `docs/openapi.yaml`; thermostats (capability `ha_climate`)
extended the same and 12.6. The command states (capability
`device_state_commands`) extended 1.2, 10.14, 13.4, 13.5, `docs/PLUGINS.md` and `docs/openapi.yaml` with `commands`.

## 14. Device commands (roadmap 3.7)

A Hub that sends the `device_command` event announces the capability `device_command` (`GET
/api/status`, the snapshot's `hub.capabilities`). `docs/ACTIVITY_FSM_DESIGN.md` section 9 holds the
reasons; this section is the reference for the format and the rules.

What it does: every command the Hub sends to one of its devices gives one event on the bus
(WebSocket and MQTT), whatever started it: a key or screen button of a remote, a step of an
activity, Help, a web UI, a REST, WebSocket or MQTT client, the Logitech protocol. The event
names the device, the command, the transport it went over, where it came from (`origin`) and
what came of it (`result`). It says what the Hub did, not what the device did: a device that
ignored an infrared code still gives `sent`. The `button` event (10.13) stays as it is.

The Home Assistant integration turns the event into an event of its own (roadmap 4.2), so any
key, screen button or activity step can start an automation, also when the command was skipped
or failed.

### 14.1 The event

```json
{"type": "device_command", "seq": 120, "ts": 1764770100,
 "device": "3", "deviceName": "TV", "command": "VolumeUp", "commandId": "c_1a2b3c4d",
 "transport": "ir", "action": "press",
 "origin": "remote", "slot": 1, "button": "VolumeUp",
 "result": "sent"}
```

| Field | Values |
|---|---|
| `type`, `seq`, `ts` | as every pushed message (section 10): `seq` from the bus, `ts` in Unix seconds when the event was queued |
| `device` | the Hub device id, also when the sender named the device by its name |
| `deviceName` | the device's name, up to 63 bytes |
| `command` | the name of the saved command that was sent (not the name the sender gave, which may differ in case), up to 63 bytes. A plugin or MQTT-type device also sends a name it has not saved (its plugin or its topic takes any name): then the name given, cut to 63 bytes |
| `commandId` | the saved command's `id` (3.10); absent when it has none or when the command is not a saved one |
| `transport` | `ir`, `bt`, `http`, `tcp`, `mqtt`, `plugin`, `ha` (the names of 3.10, for every device, not only Combined ones), or `ble` for a Bluetooth broadcast command (`BLEADV:`). A plugin command sent as its infrared alternative (3.2, `irWhen`) is `ir`; `Connect` and `Disconnect` are `bt`. Absent for an ambiguous name (14.3): no command was picked |
| `plugin` | the plugin id, with `transport` `plugin` only |
| `action` | `tap`, `press` or `release`, as the sender asked (5.1, 10.3). Never `hold` (14.4) |
| `value` | the value sent: an integer for a plugin command with a range (5.1), a number from 0 to 1 or an option for a `HomeAssistant` command (12.4); absent when none was sent |
| `by` | instead of `value`: how much a `HomeAssistant` slider was asked to change, in its own unit (12.4 "Steps") |
| `origin` | where the command came from (14.2), with the fields of that origin |
| `result` | `sent`, `acked`, `verified`, `skipped` or `failed` (14.3) |
| `reason` | a text for people, up to 127 bytes: why it was skipped or failed, or what is known beyond the result; absent when there is nothing to add |
| `heldMs` | on a `release` only: milliseconds from the arrival of the press of that device and command to the arrival of the release, when the Hub had the press; absent otherwise |

Every cut (names to 63 bytes, `reason` to 127, `requestId` to 64) is made on a UTF-8 character
boundary: a character that does not fit whole is left out, never split. A cut inside a
character would make the event invalid UTF-8, and a browser closes a WebSocket that gets a text
frame that is not valid UTF-8 (13.4): one device with a long name with accents would then
disconnect the web UIs at every key.

The event names a command by its name, never by the code itself (an infrared code, an HTTP URL
or body, a TCP payload, a Bluetooth address, a plugin's settings), nor the account or token that
sent it: every client receives every event (14.6).

### 14.2 Origins

`origin` follows the sender, not the route: a remote key that `hub_rf` sends over REST, when its
key channel is down, is `remote`. The values are those of `ha_command` (12.4), so a client reads
both with one list.

| `origin` | Sender | Fields with it |
|---|---|---|
| `remote` | a key, screen button or device page of an RF remote (section 7) | `slot` (1 to 6); `button`: the key name as the remote's key map knows it (10.13), or the screen button's command |
| `bt_remote` | the Bluetooth remote (6.6) | `button` |
| `activity` | a step of an activity switch or power off, its tail (10.9), the power off of the sleep timer (4.4a) | `activity`: where the transition goes, as in `activity_progress` (10.9; `"-1"` for a power off); `step`: the step number of the step's `activity_progress` frame, for the steps after a Switched marker too |
| `repair` | Help (4.11): the re-sent commands and the toggle sent for a "No" answer; later the single repairs of design section 10 (roadmap 3.8) | `activity`: the running activity; `step` for a re-sent step, as for `activity` |
| `api` | REST and WebSocket clients: both web UIs, test sequences and Test Live (4.8), the integration, scripts | `requestId`: the `id` of a WebSocket request that had one (a text, cut to 64 bytes), as its `ack` carries it. Never its `msgId` (below) |
| `mqtt` | the command channel `<base>/cmd` and the inbound topics of 8.1 | `requestId`: the `id` of a `<base>/cmd` request that had one |
| `legacy` | the Logitech protocol on port 8088 (1.12): `holdAction`, the channel digits | none |

- The Hub's own programs (`hub_rf`, `hub_btstack`) that fall back to `POST /api/ir-send` send
  `origin` (`remote` or `bt_remote`), `slot` and `button` in the body. The route takes these
  three fields only from a caller on the Hub itself (`127.0.0.1`, `::1`); from any other client
  they are ignored and the origin is `api`.
- An activity key or favorite (4.12, 4.13) is a client's command: `api` (`mqtt` on `<base>/cmd`),
  not `remote`, although `hub_rf` looks it up as a remote's key.
- A command queued behind others (a list, repeats or a hold of `send_command`, 10.3 and 8.1)
  keeps the origin and `requestId` of its request: every command of the job carries them.
- The steps of a device-power job (4.4b) keep the origin of the request (`api` or `mqtt`), not
  `activity`: the job powers one device for whoever asked.
- `requestId` lets a client tell its own commands from others': every client gets every event.
  Only a text `id` is carried, and the client that sends it makes it unique among all clients,
  for example with a random prefix chosen at its start, and keeps it to at most 64 bytes: the
  reply on `<base>/cmd/response` (8.1) echoes a longer `id` whole, while the event cuts it to 64
  bytes (14.1), so the client would not recognise its own command. A `msgId` is a small counter
  of each connection (both web UIs start it at 1), so two clients send the same numbers: it
  stays in the `ack` and is never in the event.
- The check of the caller's address keeps LAN clients from posing as a remote. A program that
  runs on the Hub itself, such as a plugin, also calls from `127.0.0.1` and could send those
  fields: plugins are installed by an admin and are trusted as the Hub's own programs.
- The keys of the Bluetooth remote that `hub_btstack` sends to a Bluetooth host itself (6.6),
  without `hub_daemon`, give the event too, with `origin` `bt_remote`: `hub_btstack` tells
  `hub_daemon` what it sent and with which result (`acked` or `skipped`, by the rules of the
  `bt` row of 14.3).

Examples (`seq` and `ts` left out):

```json
{"type": "device_command", "device": "3", "deviceName": "TV", "command": "PowerOn", "commandId": "c_5e6f7a8b",
 "transport": "ir", "action": "tap", "origin": "activity", "activity": "123456", "step": 1, "result": "sent"}
{"type": "device_command", "device": "5", "deviceName": "Media Player", "command": "Home", "commandId": "c_0f1e2d3c",
 "transport": "bt", "action": "tap", "origin": "bt_remote", "button": "Home", "result": "skipped",
 "reason": "no Bluetooth host paired"}
{"type": "device_command", "device": "3", "deviceName": "TV", "command": "InputHdmi2", "commandId": "c_9a8b7c6d",
 "transport": "ir", "action": "tap", "origin": "repair", "activity": "123456", "result": "sent"}
{"type": "device_command", "device": "7", "deviceName": "Receiver", "command": "Mute", "commandId": "c_44aa55bb",
 "transport": "http", "action": "tap", "origin": "api", "requestId": "ui-7f3a-12", "result": "acked"}
{"type": "device_command", "device": "21", "deviceName": "Living Room Lights", "command": "Brightness",
 "commandId": "c_77cc88dd", "transport": "ha", "action": "tap", "value": 0.6, "origin": "mqtt",
 "requestId": "c7d1", "result": "failed", "reason": "Entity light.living is unavailable"}
{"type": "device_command", "device": "3", "deviceName": "TV", "command": "2", "commandId": "c_31b2c3d4",
 "transport": "ir", "action": "tap", "origin": "legacy", "result": "sent"}
{"type": "device_command", "device": "3", "deviceName": "TV", "command": "VolumeUp", "commandId": "c_1a2b3c4d",
 "transport": "ir", "action": "release", "origin": "remote", "slot": 1, "button": "VolumeUp",
 "result": "sent", "heldMs": 1840}
```

### 14.3 Results

There is one event per command, sent when the command's result is known. The result never
changes after it: no second event for the same command.

| `result` | Meaning | Given by |
|---|---|---|
| `sent` | the transport took the command; nothing confirmed that it arrived | `ir`, `ble`, `plugin`, `mqtt`, `tcp`; `bt` when no reply says more (below); `ha` when Home Assistant did not answer in 2 s (`reason` says so: the call may still have run, 12.4); the `release` of a key whose transport sends nothing on release (below) |
| `acked` | the device or the integration answered that it took the command | `http` (an answer from 200 to 299), `ha` (`ok: true`, 12.4), `bt` (`hub_btstack`'s `ACK`, 6.9) |
| `verified` | the device's state (section 13) shows the command took effect | a step with `"complete": "verified"` (4.6), over any transport |
| `skipped` | not sent, on purpose: something the user asked for did not happen | a key that came too late, a Bluetooth device without a host or whose host's link is down (below), a step of an activity whose result the device state shows already (4.6b) |
| `failed` | the Hub tried and could not send it | the errors below |

What `sent` and `acked` mean per transport, and when the event comes:

| `transport` | Result | Event |
|---|---|---|
| `ir` | `sent`: the frames went to the infrared driver. A `press` starts the held key (5.1), a `release` ends it after the frame on air | when the send returns |
| `bt` | `hub_btstack`'s reply (6.9): `ACK` gives `acked` (the key's reports went to the controller on the host's open link; for a tap, its press). `NACK` `no_link` (the link is down and the key was not kept, or a kept key was dropped) gives `skipped` "host not connected", as for a key of the Bluetooth remote. `NACK` `no_host`, `link_closed`, `queue_full`, `refused` and `not_sent` give `failed`, with the text and reason word of 6.9's log line, for example "the host's link closed before it went out (link_closed)". `NACK` `timeout` and `too_many` give `sent`, with the text and reason word of 6.9's log line as `reason`: 6.9 says the key may still go out. A `release` answered `no_link` or `link_closed` gives `sent` with the text and reason word as `reason`: the host released the key itself when its link closed (6.9). No reply gives `sent` "no reply from hub_btstack". The keys the Bluetooth remote sends to a host inside `hub_btstack` (14.2) follow the same rules: `acked` when their reports went to the controller on the host's open link, `skipped` "host not connected" when the link is down. `sent` without waiting: a command that gets no request id (before `hub_btstack`'s first `HELLO`, or an older `hub_btstack`), and `Connect` and `Disconnect`, which go to its command socket | when the reply comes: at once on an open link, up to 5 s for reports that wait in a full queue (`timeout`), up to 12.5 s for a key kept for a sleeping host (it goes out 1.5 s after the link opens, else `no_link` 12.5 s after the command, 6.9). With no reply 13 s after the send (the 12.5 s plus a margin), or at once when `hub_btstack` stopped or restarted (a `HELLO` with another process id, or its process gone, 6.9): `sent` with "no reply from hub_btstack". Without a request id: when the send returns |
| `ble` | `sent`: `hub_btstack` took the broadcast | when the send returns |
| `plugin` | `sent`: the plugin's socket took the datagram. A plugin may answer with a reply datagram (capability `plugin_reply`, 5.1, `docs/PLUGINS.md`), but it need not, and the Hub cannot tell which plugins do, so the event does not wait for one. Except for a step with `"complete": "acked"` (4.6): its plugin's reply gives `acked`, or `failed` with the reply's reason; none within 5 s gives `sent` "no reply from the plugin". Any other step of an activity keeps its `sent`, and a refusal counts in `failedSteps` (4.6) | when the send returns; for such a step when the reply comes, at most 5 s later |
| `mqtt` | `sent`: the pulse went to the broker; `failed` "MQTT broker not connected" while it is down (the sender is still answered `ok`) | when the send returns |
| `tcp` | `sent`: the payload was written | when the send worker is done: at most 2 s in the queue plus `netTimeoutMs` (3.9, at most 15 s) |
| `http` | `acked` for a status from 200 to 299; `failed` "HTTP <status>" for any other, or the error (timed out, refused) | as `tcp` |
| `ha` | as 12.4: `acked`, `failed` with the integration's error or "Home Assistant not connected", `sent` when no answer came in 2 s | when the result comes, at most 2 s after the send |

So events follow the order in which results are known: a command to an HTTP device, or the
first key to a sleeping Bluetooth host, can come after a later command to an infrared device.
`ts` is when the result was known. The event of a `verified` step (4.6) comes when the step's wait is
over: `verified`; `failed` with what the state says; or, when the state says nothing, the
transport's result. A command that could not be sent gives its event at once. It stays one event per
command; a step that is sent again (`on_fail`) gives one for each send.

**The daemon's `dry_run` setting (1.9).** While it is on, nothing goes out, and every send gives
its event as a real one would, with the result the simulated send gives and `reason` "dry run,
not sent". A Bluetooth command gives `sent` then: no reply can come for it. The test daemon of
`tests/` runs this way, and an automation can be tried on it.

**Reading `result`.** To tell whether a command went out, test that `result` is neither
`skipped` nor `failed`. Do not test `result == "sent"`: a later firmware gives `acked` or
`verified` for the same command where this one gives `sent`. A client takes a `result` value it
does not know like `sent`. `reason` is for people: the Hub matches none of its texts and they
may change.

`skipped`, reasons:

- "late": a press of a remote's key channel more than 1 s old (`hub_daemon` drops it before
  sending, 5.3; a late hold is dropped too and, as every hold, gives no event, 14.4), or a live
  key (3.9) for an HTTP or TCP device still queued after 2 s, or over 1 s old when a newer live
  key took its place in a full queue;
- "device timed out": a live key for an HTTP or TCP device that timed out in the last 10 s
  (3.9);
- "no Bluetooth host paired": a Bluetooth command of a device without a host;
- "host not connected": a Bluetooth key answered `NACK` `no_link` (6.9), except a `release`
  (the `bt` row above), and a key the Bluetooth remote sent through `hub_btstack` while the
  host's link was down;
- "already on", "already off", "already on <input>": a step of an activity the Hub left out (4.6b, 4.3).
  A macro or an input menu walk that is left out as a whole gives one event, of its first command.

The `release` of a key whose transport sends one command per press and nothing on release
(`http`, `tcp`, `ble`, `mqtt`, `ha`, `Connect`, `Disconnect`) gives `sent` with `reason`
"nothing to send on release", and its `heldMs`. It is part of a normal key press, so it is not
`skipped`.

`failed`, reasons (most are the texts of the REST answer, 5.1): "value out of
range", "value required (the command has a range)", "send queue full", "the command's transport
is not on the device's list", "Multiple commands match that name; specify commandId or
transport" (then `command` is the name given and `commandId` is absent), "address Home Assistant
devices by id", "not exported by Home Assistant", "Home Assistant not connected", the
integration's error, "the device state says <value>" and "no Bluetooth link" (a `verified` step),
"The command has no code to send", "IR transmit failed", "Bluetooth key
not handed to hub_btstack", the
texts of a Bluetooth `NACK` with its reason word (`no_host`, `link_closed`, `queue_full`,
`refused`, `not_sent`, 6.9), "plugin not running", "plugin busy", "MQTT broker not connected",
"HTTP <status>", "timed out".

### 14.4 Taps, presses, releases and held keys

- A `tap` gives one event. A `press` gives one event, and its `release` one more.
- A held key gives no event while it is held: not for the remote's holds (one every 300 ms;
  the web UI's repeating buttons send one every 180 ms, 5.1), not for the frames the infrared
  repeat player sends (about 9 per second for an NEC code, 5.1), not for the hold ticks of a
  timed hold (one every 300 ms, `HW_HOLD_BEAT_MS`), not for the ticks a held `HomeAssistant`
  `step` command or a held `by` sends (12.4). They would add 3 to 9 events per second for each held key, to
  every WebSocket client and to MQTT, with nothing new in them. The `heldMs` of the release
  tells a long press from a short one.
- A timed hold (an activity step with `hold`, `send_command` with `hold_secs`, Test Live) gives
  a `press` when the key goes down and a `release` when its time is up, both with the same origin.
- A client must not wait for a release. A release that was lost on the radio gives none: an
  infrared key then stops by itself 600 ms after its last hold (900 ms for a code without a
  repeat sequence, 5.1), with no event. A release can also come without a press event: its
  press was dropped as late (14.3) or by the duplicate filter (14.5), while a release is never
  dropped. And it can come before its press event: for `http`, `tcp` and `ha` the press's event
  waits for the answer (14.3), while the release, which sends nothing, gives its event at once;
  for `bt` both wait for `hub_btstack`'s reply, and a press kept for a sleeping host is answered
  up to 12.5 s later, after its release.
  `heldMs` does not depend on that order (14.1).
- Presses and taps are not merged: each one is a command, and an automation may count them.
  Their rate is a person's pace for keys, and for sequences the gaps between commands
  (`interKeyDelay` 100 ms, `interDeviceDelay` 500 ms by default, 3.2): about 10 events per second
  at most from one sequence.

### 14.5 What gives no event

- A request that names no device the Hub has, or a command its device does not have
  (`404` "Device not found" or "Command not found"; only plugin and MQTT-type devices that are
  not Combined take any name, 14.1): nothing was sent and the strings are the sender's. The key
  channel logs a remote key mapped to a missing command once per press.
- A second press or tap of the same device and command within 90 ms of the first (the duplicate
  filter of `hw_action.c`): the same press seen twice.
- A `value` that is not an integer, for a command other than a `HomeAssistant` one (`400`, 5.1).
- A request refused before the Hub sends or queues any of it: a queued job (10.3, 8.1) whose
  commands are checked first, and the messages without a reply that are only logged.
- A macro: each of its steps gives its own event, with the origin of whoever started the macro.
- The dry run of a request (`dry_run` in 4.3, 4.4 and 4.11): it sends nothing and answers with
  the plan.
- An `If` step (4.6c), which sends nothing, and the steps of its branch that does not run.
- Codes sent without a device: `POST /api/ir-raw` (5.4), `POST /api/pronto-blast` (5.2), a
  Pronto or raw code in `POST /api/ir-send`, MQTT `harmony/ir/pronto` and `<base>/ir/raw`, a
  Pronto step of an activity, and a step whose command name is itself a code. They are not a
  command of a device; their sender gets the result.
- Keys, text and mouse moves sent straight to a Bluetooth host (`bt_key`, `bt_text`, `bt_mouse`,
  10.7, 10.7a, 6.8), and a key the Bluetooth remote passes through to a host (6.6): they address a host, not a device command, and typed text must never reach
  an event.
- The activity engine's own Bluetooth link steps (connecting a host, closing its link after its
  device's power off, 6.4): link management, seen in `bt_status` (10.11). Also the release of
  every held Bluetooth key that `hub_daemon` asks for when it starts.
- `BTCommand` steps of older configurations, which run a keyboard script for a host.

### 14.6 Delivery

- **WebSocket:** pushed to every client on port 8089, of every role, like every other event
  (section 10). Clients on port 8088 do not get it.
- **MQTT:** `<base>/device_command`, not retained, QoS 1 (as `<base>/remote/<slot>/button`).
  Dropped while the broker is down, as every event (8.1).
- **Not in the snapshot.** It is an event, not a state: a command that went out before a client
  connected has nothing left to say. What a device is doing is its device state (section 13). A
  client that missed events (a gap in `seq`, a reconnect) cannot get them back.
- **Size.** Names, texts and request ids are cut as in 14.1, so an event stays under 1 KB.
- **The bus.** Events wait in a ring of 64 that every event type shares and that the main loop
  empties once per pass (every 40 ms when it is idle); when it is full, the oldest event is
  dropped and counted in the log. An activity's steps are sent by a thread of their own, so the
  ring is emptied while a step goes out. The background steps that are due together (the steps
  after the Switched marker, up to 128) go out at most 16 at once, and with more than 8 events
  waiting in the ring the next step waits until the main loop has taken them: each step gives two
  events, this one and its `activity_progress` frame (three with the `button` of an MQTT-type device). A client that sees a gap in `seq`
  lost events: it reloads the state it keeps (the snapshot, 10.14).

### 14.7 Relation to the other events

- **`button` (10.13)** stays as it is: the first press and the release of a physical key, every
  `POST /api/button-press`, and every command of an MQTT-type device (8.1). A remote key mapped to
  a device command gives both events, in no fixed order; a key mapped to an activity gives
  `button` only, and the activity's steps give `device_command` with `origin` `activity`.
- **`ha_command` (12.4)** goes to the Home Assistant bridge only and carries no result. The
  `device_command` of the same command (`transport` `ha`) is what every client sees, with the
  result of 12.4: a remote key's failure, which 12.4 only logs, shows here.
- **`activity_progress` (10.9)** reports a transition step by step; `device_command` reports
  each command, and its `step` names the frame of the same step.
- **`device_state` (13.5)** says what a device is; `device_command` says what the Hub sent it.
- **`command_sent`** goes to plugins that ask for it only (`docs/PLUGINS.md`, "Events from the Hub").
  It says that a command went out, at that moment; `device_command` says what came of it, for a
  `verified` step only when its wait is over. It does not go over the bus: it takes no `seq`, so the
  other clients see no gap.
