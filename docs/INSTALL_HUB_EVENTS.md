# `install_hub.py --json` events (version 1)

The contract between `tools/install_hub.py` and a graphical installer. The script and the GUI follow
it exactly. A change goes through both sides, never by one side alone. `tools/install_remote.py`, which
installs a screen remote, speaks the same contract with its own steps and texts: see
[What `install_remote.py` sends](#what-install_remotepy-sends). What both scripts share (the texts and
their keys, the output, the prompts, redaction, running a tool and stopping it) is in
`tools/install_core.py`.

- With `--json`, stdout carries only JSON objects, one per line (UTF-8, `\n`). The answers on stdin are read as UTF-8 too, whatever the locale. Human text goes to stderr. Without `--json`, the script prints plain text as the other tools do.
- Every object has `"v": 1` and a `"type"`.
- Step ids, in order: `detect` (USB or LAN; without an address or `--method`, the Hubs on the network are offered first, see Finding the Hubs; with a known address, whether root already logs in and what the Hub runs; see A Hub on USB that runs Harmony-NG), `wifi`, `root`, `backup` (stock backup made and verified), `kernel6`, `deploy`, `verify` (services and web UI answer).
  - `kernel6` is required on a Hub that runs the stock kernel: `deploy_hub.py` refuses it. On a Hub already on the Linux 6.18 system it is the update, and it is `skipped` when the partitions already hold the images (or with `--no-kernel6`). `--no-kernel6` on a stock Hub ends with a `result` of status `failed`, code `kernel6_required`, and a hint.
  - `kernel6` runs `install_kernel6.py --no-deploy`; `deploy` is a step of its own, so each step has its own events and resume point.
- Types:
  1. `{"v":1,"type":"step","id":"root","status":"start|progress|done|skipped|failed","message":"…","key":"root.done","params":{…}?,"percent":0-100?,"uncut":true?}`. `percent` is optional and only sent with `progress`. `uncut` too: the step's tool runs a part a stop must not cut (see Stopping) until the step's next event. `key` and `params`: see Translated texts.
  2. `{"v":1,"type":"prompt","id":"wifi_password","kind":"text|secret|choice|confirm","label":"…","key":"prompt.wifi_password"?,"params":{…}?,"choices":[{"value":"usb","label":"…","key":"prompt.method_usb"}]?,"default":…?}`. `default` is typed by `kind`: a JSON boolean for `confirm`, one of the `choices[].value` for `choice`, a string for `text`; never sent for `secret`. Answered on stdin with one line `{"id":"wifi_password","value":"…"}`. For `confirm` the value is `true` or `false`. A cancelled prompt gets `{"id":…,"cancel":true}`, and the script stops cleanly with a `result` of status `cancelled` (see Stopping). The script waits for the answer. It never reads a secret from argv, and never prints or logs a secret.
  3. `{"v":1,"type":"log","level":"info|warn|error|debug","source":"tool|usb|ssh|hub|http|lan|remote"?,"message":"…"}`. Text is redacted at the source: no passwords, no keys, no tokens.
  4. `{"v":1,"type":"result","status":"ok|failed|cancelled","hub":{"address":"…","web_ui":"http://…/app/"}?,"backup":"<path>"?,"error":{"step":"…","code":"…","message":"…","hint":"…","key":"…","params":{…}?,"hint_key":"…","hint_params":{…}?}?}`. Always the last line of an install run (`--discover` sends none). Exit code 0 only for `ok`. `hub.address` comes with every status once the script has an address: the one given with `--hub-ip`, typed at `hub_ip`, or named by the root tool. It is not checked until root logs in over SSH, so a failed or cancelled run can carry an address that never answered. The GUI retries with `--hub-ip <address>`, which a new run needs to inspect a Hub rooted over USB. `web_ui` only comes with `ok`. With `--json`, `error.hint` is written for the user and names no command-line option (the window cannot take one); plain-text mode names them.
  5. `{"v":1,"type":"hub","kind":"ng|stock","address":"192.0.2.10","name":"…","version":"…"?}`: a Hub that answered on the network, sent by `--discover` only (see Finding the Hubs). `name` and `version` come from the network, with control and format characters replaced by U+FFFD; the window shows them as text. No unit id.
- Debug lines (for the GUI's debug log window, so users can check issues):
  - In `--json` mode the script always emits `debug` lines: every command or request sent (USB HID frame summaries, SSH commands, HTTP requests, the mDNS and SSDP questions with source `lan`) and the Hub's reply. Example: `{"v":1,"type":"log","level":"debug","source":"ssh","message":"$ cat /etc/version"}` followed by `{"v":1,"type":"log","level":"debug","source":"hub","message":"4.1.2 …"}`.
  - Each reply is cut to about 2 KiB, with ` … (+N bytes)` appended when cut.
  - Redacted at the source: no passwords, keys, tokens or Wi-Fi PSK, and no unit ids or serials.
  - In plain-text mode, `--verbose` prints the same debug lines to stderr.
- Resuming: once the Hub's address is known (`--hub-ip`, or typed at `hub_ip` for a Hub on the network), the script logs in over SSH and reads what the Hub runs. A Hub where root logs in skips `wifi` and `root`; a stock backup taken before, or a Hub no longer stock (Harmony-NG 3.x, the 6.18 system), skips `backup`; an unchanged 6.18 system skips `kernel6`. `deploy` always runs again (it uploads only what changed, but it restarts the services). A new run needs the address to inspect a Hub on USB: with `--json` the GUI passes `--hub-ip` with `result.hub.address`; in plain-text mode every hint that says to run the script again names `--hub-ip <address>` once the address is known.
- A Hub on USB that runs Harmony-NG (its Wi-Fi status over USB says so): the script reads that status at `detect` when no Hub answers over SSH at a known address, and never with `--method lan`. It then waits up to 20 s for SSH on the Hub's USB network, `192.168.7.1` (Linux 6.18: the computer gets `192.168.7.2` from the Hub), and else tries the Wi-Fi address the Hub reports over USB (Harmony-NG 3.x on the stock kernel has no USB network); neither: `failed` with code `usb_network`. That address is the Hub's from then on, in `result.hub.address` too. When root logs in there, the run goes on as for a Hub that answers over SSH. When it does not yet, `wifi` is `skipped`, and `root` installs the chosen SSH key over USB (`tools/set_wifi_usb.py --ssh-key`, which the Hub takes only when it has no key yet), then logs in with it: code `ssh_key` when there is no Ed25519 key to send, `usb_key_failed` when the Hub refuses it (it has a key already; Harmony-NG 3.x takes none over USB), `no_ssh` when root still does not log in. `backup` follows the rule of a Hub rooted earlier. A stock Hub on USB goes on to the USB root tool as before.
- Stopping (a cancelled prompt, Ctrl+C, or SIGINT from the GUI): a tool running at that moment is not killed first. It gets one Ctrl+C (SIGINT) and the script waits for it, so that its own cleanup runs (the deploy starts the Hub's services again). It is killed only if it has not ended after 60 s. Windows has no SIGINT to send, and the tools read the end of their input as an answer, not a stop: there the tool is killed at once, and after a killed deploy the script starts the Hub's services again over SSH, with the deploy's own command. A part of a tool that a stop must not cut (`tools/uncut.py`: in `install_kernel6.py` from the stop of the Hub's services to its return on the new system; in `install_remote_kernel6.py` the write of the stock kernel to `kernel2`, and from the kernel write to the remote's return) holds its Ctrl+C until the part ends and is never killed meanwhile: the 60 s start again at its end, and on Windows the kill comes then. The tool marks the part with a line at its start and at its end; the script sends a `progress` with `uncut` (key `stop.uncut`) at the start, and the step's last message again, without `uncut`, at the end (also when the tool ends inside the part). The window never ends the run while `uncut` holds: its Cancel asks first and says the install stops once the part has ended. `error.message` then says how the tool ended. With `--json` the tools run in a process session of their own, so a SIGINT reaches the script alone and the tool gets exactly one; the window ends the whole process tree when it kills (a Job Object on Windows, the script's process group and the processes that descend from it elsewhere). An app that ends without its own stop (a crash, the Task Manager or Activity Monitor) does not end the tools: a part that must not be cut goes on to its end. A run the app drops otherwise (a panic) is killed, but inside such a part it gets a stop instead, as from Cancel.
- Apart from the Wi-Fi settings and the root (`wifi`, `root`), nothing is written to the Hub before `backup` is `done` (the backup is verified) or `skipped` (a backup taken before, or a Hub no longer stock).
- Translated texts: the texts the user reads (`step.message`, `prompt.label`, a choice's `label`, `error.message` and `error.hint`) are English, and come with a message key and its parameters, as the events of `docs/APP_TOOLS_CONTRACTS.md` section 3.1 do: `key` and `params` (`hint_key` and `hint_params` for the hint; a choice has a `key`, and `params` when its text names a Hub found on the network). A window shows the text for the key in its own language, filled with the params, and the English when it has no text for the key, so a newer script never shows a blank or a raw key. A key is `<group>.<name>`, the group a step id, `prompt`, `error`, `hint` or `stop`. `params` is left out when the text has none; a param is text, a number, or a message itself (`{"key":"…","params":{…}?}`, for example the tool's stop in `error.cancelled_stop`), translated the same way. Params are redacted as the texts are. Only a tool's yes/no question that the script does not know (`tool_confirm`) has no key: the window shows the tool's own words. The command line, the plain-text mode and the debug log stay English. `error.code` stays the stable kind of the failure: one code can have several messages (`verify_failed`). The keys and their English are the `text(...)` calls and the `QUESTIONS` of `install_hub.py`; the installer window has a text for each in `script` of `app/installer/src/lib/i18n/locales/*.ts`, which `script-texts.test.ts` checks against the script's source.
- The names follow the event vocabulary of `docs/APP_TOOLS_CONTRACTS.md` (the `hng-core` step engine) where it fits, so `hng-core` can replace the Python later.
- A key means one text, whichever script sends it: `install_remote.py` uses a key of `install_hub.py` only where the English is the same (`root.done`, `backup.saved`, `deploy.deploying`…), and keys of its own for the rest (`detect.remote_hid`, `error.remote_no_answer`…). `tests/test_install_remote.py` checks that a key has one English across the three files; the window's `script-texts.test.ts` reads all three.

## What `install_hub.py` sends

The prompts, in the order they can come, with the answer used by `--yes` (none: asked all the same):

| id | kind | when | `--yes` |
| :--- | :--- | :--- | :--- |
| `host_key` | confirm | the Hub's SSH host key changed: the run stops until the user decides | asked |
| `method` | choice `hub:<address>` (one per Hub found on the network, keys `prompt.method_update` and `prompt.method_install` with params `name` and `address`) / `usb` / `lan`; default `hub:<address>` when the one Hub that answered runs Harmony-NG, else `usb` (with a stock Hub there too, Enter keeps meaning USB) | no Hub answers over SSH and `--method` was not given; after a stock Hub is picked, asked again with `usb` / `lan` | asked |
| `hub_ip` | text | a Hub on the network only, or the root tool named no address | asked |
| `wifi_setup` | confirm | USB, no `--wifi-ssid` | `false` (the Hub keeps its Wi-Fi) |
| `wifi_ssid` | text | `wifi_setup` answered `true` | asked |
| `wifi_password` | secret | a Wi-Fi network is set | asked |
| `battery` | confirm | before `kernel6`; the label also says what goes from `/cache` | `true` |

The tools' own questions become prompts too: the script sends the answer to the tool, whose stdin carries nothing else. The label is the tool's question. `tests/test_install_hub.py` reads every question from the tools' source and checks the id it gets, so a reworded question fails a test.

| id | kind | asked by | `--yes` |
| :--- | :--- | :--- | :--- |
| `firmware_update` | confirm | the USB root tool: the Hub's firmware is not the latest official one (download and flash it first?) | asked |
| `wifi_ssid`, `wifi_password` | text, secret | the USB root tool: the Hub is not on Wi-Fi and `wifi_setup` was `false` | asked |
| `icons` | confirm | the deploy: no icon archive next to it (build it from a remote backup on this computer, else from Logitech's remote firmware?) | `true` |
| `fallback_wifi_ssid`, `fallback_wifi_password` | text, secret | the deploy: a Harmony Pro 2400 without a fallback Wi-Fi network (an empty SSID skips it) | asked |
| `tool_confirm` | confirm | any other yes/no question of a tool | asked |

With `--json` the USB root tool and the deploy run with `--password-stdin`: they read an asked password as one line of stdin instead of the console, so a GUI started with no console (Windows) still answers it.

The `error.code` values: `no_ssh_client` (no `ssh`, `scp` or `ssh-keygen` in the PATH), `known_hosts`, `host_key_changed`, `unknown_kernel`, `no_address`, `ng_no_ssh` (a Harmony-NG Hub answers mDNS at the address but root does not log in over SSH: the root tools refuse a Harmony-NG Hub, so the run stops before asking for USB or the network),
`usb_network` (a Harmony-NG Hub on USB that SSH reaches neither on its USB network nor over Wi-Fi), `ssh_key`, `usb_key_failed`,
`root_failed`, `no_ssh`, `backup_failed`, `kernel6_required`, `kernel6_failed`, `deploy_missing`,
`deploy_failed`, `verify_failed`, `internal_error` (an unforeseen error; its traceback goes to stderr); with status `cancelled`: `cancelled` (a prompt) and `interrupted`
(Ctrl+C).

The steps run the existing tools, whose own output is shown on stderr and sent as `debug` lines of
source `tool`; the script's own lines (its warnings) have no `source`; the script's SSH commands and HTTP requests are sent with sources `ssh`, `http` and
`hub`. The tools' own USB and SSH traffic is not split into `usb` and `ssh` lines yet: it is in their
output.

## Finding the Hubs

`tools/hub_discovery.py` asks the local network, read-only, on every IPv4 interface at once, and reads the answers for 2 s:

- **mDNS**: the DNS-SD query for `_harmony-ng._tcp.local.` (`docs/API.md` 1.11), sent from a port other than 5353 (a legacy unicast query): a Harmony-NG Hub answers this computer alone with its PTR, SRV, TXT and A records. Its `name` is TXT `name` (else the instance name), its `version` TXT `ver`, its address the A record. A Hub with `mdns_enabled` off does not answer.
- **SSDP**: an `M-SEARCH` for `urn:myharmony-com:device:harmony:1`, which a stock Hub answers. It counts as a stock Hub only when its local API on port 8088 then answers `getProvisionInfo` (up to 3 s): `hubName` and `hubSwVersion` give its name and version. A host that answers SSDP without that API is left out. Harmony-NG's Logitech shim (1.12) answers SSDP too: an address that answered mDNS stays a Harmony-NG Hub.

One Hub per address, Harmony-NG first, then by name. Both answer only on the computer's own link: a Hub behind a router or on another VLAN is not found (its address is still typed, or given with `--hub-ip`). IPv6 is not asked: the Hub has no IPv6 address records.

- `install_hub.py --discover` sends one `hub` event per Hub found, then exits with 0 (no `result`, no SSH check, nothing written); in plain-text mode it prints one line per Hub. The window runs it when it opens and offers each Hub on its start screen: "Update over the network" for a Harmony-NG Hub, "Install" for a stock one; both start a run with `--hub-ip` and the Hub's address.
- An install run without `--hub-ip` and without `--method` does the same search in `detect` (a `progress` of key `detect.searching` first) and offers the Hubs found in the `method` prompt.
- A run whose address does not let root in over SSH asks that address alone over mDNS (a unicast query to its port 5353, 1.5 s; a host name such as `harmony-ng.local` is resolved first): a Harmony-NG Hub there ends the run with `ng_no_ssh`, whose hint also says to wait a minute when the Hub has just restarted.
- The questions go out of each IPv4 address the system names for this computer; on most Linux and macOS systems that is only the interface of the default route. A VPN that takes the default route carries them into the tunnel, and nothing is found: turn the VPN off, or give the address.

## What `install_remote.py` sends

`tools/install_remote.py` installs Harmony-NG on a screen remote (Elite, 950, Ultimate, Touch, Pro 2400
remote) over its USB cable, with the remote tools as they run on their own: `remote/setup_remote.py`,
`tools/install_remote_kernel6.py` and `remote/deploy_remote.py` (in the remote release bundle:
`tools/setup_remote.py`, `tools/install_remote_kernel6.py`, `deploy_remote.py`). Everything above holds
(the lines, the prompts and their answers, stopping, the keys and redaction), with these differences:

- Step ids, in order: `detect`, `network`, `root`, `backup`, `kernel6`, `deploy`, `verify` (no `wifi`; `network` is the remote's alone).
  - `detect` reads the USB state as `setup_remote.py --check-usb` does (`tools/usb_state.py`): a stock remote in USB HID mode (its model and firmware over USB HID, key `detect.remote_hid`), on its USB network with the stock web service at `192.168.2.1:8088` (`detect.remote_http`), a remote whose SSH port answers, or a USB network that answers nothing yet (`detect.remote_network`). It waits up to 20 s for a remote just plugged in. Where SSH answers, root logs in and `uname -r` says what it runs: the stock kernel (2.6.37, opened before) or the Linux 6.18 system. With no remote: `failed` with code `hub_on_usb` (a Harmony Hub is on USB instead: its USB HID device 046D:C129, or the USB network of a Hub on Harmony-NG, 192.168.7.1; 046D:C132 is also a remote's and does not count), `usb_access` (on USB, but this computer may not open it: on Linux, the udev rule), `no_remote`; and `no_ssh` (SSH answers, but root does not log in with this computer's key), `unknown_kernel`.
  - `network` is `skipped` for a stock remote in USB HID mode (its USB network comes up once it is opened) and for a remote that answers already. Otherwise, on Windows without the remote's USB network driver (the remote bound as a serial port, or no driver), it sends a `progress` of key `network.remote_driver` and asks `driver`; `true` runs `tools/setup_remote_driver.ps1` elevated (Windows asks for administrator rights) and waits up to 25 s for the adapter. `false`, a driver that does not install or a network that does not come up: `failed` with code `usb_driver`. A USB network that still answers neither SSH nor the web service: `failed` with code `no_answer`, whose hint says to restart the remote with the cable plugged in (a remote set up before #745 needs it to give the computer an address again), and on Windows to install the driver again.
  - `root` runs `setup_remote.py` on a stock remote (`--key` when given, `--skip-fw-check`): it opens the remote over USB HID (or over the stock web service when the remote is on its USB network) and takes the backup. Skipped where root logs in already. Then root must log in over SSH: else `failed` with code `no_ssh`.
  - `backup` checks a new `remote_backup_<date>.tar` (named, not dated, as for the Hub) and runs `setup_remote.py --backup` when there is none. A stock remote opened before always gets a new backup: the backups of every remote share one folder, so one taken before may be another remote's. On the 6.18 system it is `skipped` (a warning when no backup of a remote is on this computer). Apart from the root, nothing is written to a stock remote before `backup` is `done` or `skipped`: no backup, `failed` with code `backup_failed`.
  - `kernel6` on the stock kernel asks `switch`, runs `deploy_remote.py` (which installs only what the switch needs on that kernel: the stock-kernel BusyBox, the scripts, the SSH programs), then `install_remote_kernel6.py --yes`. On 6.18 it is the update (`install_remote_kernel6.py`, which asks nothing): `skipped` of key `kernel6.remote_unchanged` when the remote runs the release's system already (its `kernel` volume holds the release's kernel, whose release runs, and the root file system that booted is the release's image), with no kernel write and no restart; `--force` writes and restarts all the same. `--no-kernel6` skips it on 6.18 and ends with `kernel6_required` on the stock kernel.
  - `deploy` runs `deploy_remote.py` (`--no-screen` when given), which installs `remote_ui` and restarts it, or the remote when an old process holds the watchdog.
  - `verify` waits up to 90 s for `remote_ui` to run (`pidof remote_ui` over SSH) and checks that `/data/remote_ui` is the `bin/remote_ui` beside `deploy_remote.py` (MD5): `failed` with code `verify_failed` otherwise (keys `error.remote_verify_ssh`, `error.remote_verify_ui`, `error.remote_verify_version`). It also reads whether the remote keeps a pairing with a Hub (`/data/remote_rf_config.json`, which remote_ui's `is_remote_paired()` counts): `done` of key `verify.remote_paired` or `verify.remote_unpaired`, with the release's version as `version` (the `VERSION` file of the repository or of the remote bundle).
- The result: `{"v":1,"type":"result","status":"ok","remote":{"address":"192.168.2.1","version":"4.1.0"?,"paired":true|false},"backup":"<path>"?}`. `remote` comes only with `ok`; there is no `hub`. `version` is the release's, which the remote's remote_ui is (left out without a `VERSION` file).
- `install_remote.py --usb-state --json` sends one `{"v":1,"type":"usb","hub":true|false}` (a Harmony Hub on USB, as `detect` tells it) and exits with 0: no result, no SSH, nothing written. The window's cable screen runs it to say to unplug the Hub only when one is there.
- Every remote answers at `192.168.2.1`, so a new run needs no option to resume: it finds the remote on USB and skips the steps it already has (`root` once SSH works, `backup` on 6.18, `kernel6` when the remote runs the release's system; `deploy` always runs: it uploads only what changed, but restarts `remote_ui`).
- Another remote: plug it in instead and run the script again. Each remote's host key is accepted and replaced at `192.168.2.1` (`tools/ssh_hostkeys.py`), its backup has its own name, and the window's done screen offers "Install another remote".
- The remote's replies are debug lines of source `remote`.
- Stopping: as for the Hub. `install_remote_kernel6.py` stops where it is (its backup included: the backup folder keeps the name `remote-<date>.partial` until every volume is read) except in the parts it must not cut, the write of `kernel2` and from the kernel write to the remote's return. A tool that does not end within 60 s of the stop (or of the end of such a part) is killed, with `stop.remote_timeout`; a second Ctrl+C kills it with `stop.remote_killed_half`.
- Prompts, with the answer used by `--yes`:

| id | kind | when | `--yes` |
| :--- | :--- | :--- | :--- |
| `driver` | confirm | Windows, the remote's USB network has no driver (default `true`) | asked |
| `switch` | confirm | before the switch of a stock remote to the Linux 6.18 system (default `false`) | `true` |
| `firmware_update` | confirm | `setup_remote.py`: the remote's firmware is not the latest official one | asked |
| `tool_confirm` | confirm | any other yes/no question of a tool | asked |

`install_remote_kernel6.py` is given `--yes` on the stock kernel (the script asked `switch`), and
`setup_remote.py`'s "Continue without the firmware check?" is asked only on a terminal.
`tests/test_install_remote.py` reads every question from the tools' source and checks the id it gets.

The `error.code` values: `no_ssh_client`, `known_hosts`, `hub_on_usb`, `usb_driver`, `no_remote`, `usb_access`,
`no_answer`, `no_ssh`, `unknown_kernel`, `tool_missing` (a tool is not beside the script),
`root_failed`, `backup_failed`, `kernel6_required`, `deploy_failed` (also when the switch's
preparation fails, at `kernel6`), `kernel6_failed`, `verify_failed`, `internal_error`; with status
`cancelled`: `cancelled` and `interrupted`.
