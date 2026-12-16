# `install_hub.py --json` events (version 1)

The contract between `tools/install_hub.py` and a graphical installer. The script and the GUI follow
it exactly. A change goes through both sides, never by one side alone.

- With `--json`, stdout carries only JSON objects, one per line (UTF-8, `\n`). Human text goes to stderr. Without `--json`, the script prints plain text as the other tools do.
- Every object has `"v": 1` and a `"type"`.
- Step ids, in order: `detect` (USB or LAN, Hub model), `wifi`, `root`, `backup` (stock backup made and verified), `kernel6`, `deploy`, `verify` (services and web UI answer).
  - `kernel6` is required on a Hub that runs the stock kernel: `deploy_hub.py` refuses it. On a Hub already on the Linux 6.18 system it is the update, and it is `skipped` when the partitions already hold the images (or with `--no-kernel6`). `--no-kernel6` on a stock Hub ends with a `result` of status `failed`, code `kernel6_required`, and a hint.
  - `kernel6` runs `install_kernel6.py --no-deploy`; `deploy` is a step of its own, so each step has its own events and resume point.
- Types:
  1. `{"v":1,"type":"step","id":"root","status":"start|progress|done|skipped|failed","message":"…","percent":0-100?}`. `percent` is optional and only sent with `progress`.
  2. `{"v":1,"type":"prompt","id":"wifi_password","kind":"text|secret|choice|confirm","label":"…","choices":[{"value":"usb","label":"…"}]?,"default":"…"?}`. Answered on stdin with one line `{"id":"wifi_password","value":"…"}`. For `confirm` the value is `true` or `false`. A cancelled prompt gets `{"id":…,"cancel":true}`, and the script stops cleanly with a `result` of status `cancelled`. The script waits for the answer. It never reads a secret from argv, and never prints or logs a secret.
  3. `{"v":1,"type":"log","level":"info|warn|error|debug","source":"tool|usb|ssh|hub|http"?,"message":"…"}`. Text is redacted at the source: no passwords, no keys, no tokens.
  4. `{"v":1,"type":"result","status":"ok|failed|cancelled","hub":{"address":"…","web_ui":"http://…/app/"}?,"backup":"<path>"?,"error":{"step":"…","code":"…","message":"…","hint":"…"}?}`. Always the last line. Exit code 0 only for `ok`.
- Debug lines (for the GUI's debug log window, so users can check issues):
  - In `--json` mode the script always emits `debug` lines: every command or request sent (USB HID frame summaries, SSH commands, HTTP requests) and the Hub's reply. Example: `{"v":1,"type":"log","level":"debug","source":"ssh","message":"$ cat /etc/version"}` followed by `{"v":1,"type":"log","level":"debug","source":"hub","message":"4.1.2 …"}`.
  - Each reply is cut to about 2 KiB, with ` … (+N bytes)` appended when cut.
  - Redacted at the source: no passwords, keys, tokens or Wi-Fi PSK, and no unit ids or serials.
  - In plain-text mode, `--verbose` prints the same debug lines to stderr.
- Resuming: on a new run the script inspects the real Hub state (already rooted, backup present, already deployed) and sends `skipped` for the steps that are already done. It never replays a write blindly.
- No step that writes to the Hub runs before `backup` is `done` (the backup is verified).
- The names follow the event vocabulary of `docs/APP_TOOLS_CONTRACTS.md` (the `hng-core` step engine) where it fits, so `hng-core` can replace the Python later.

## What `install_hub.py` sends

The prompts, in the order they can come, with the answer used by `--yes` (none: asked all the same):

| id | kind | when | `--yes` |
| :--- | :--- | :--- | :--- |
| `host_key` | confirm | the Hub's SSH host key changed: the run stops until the user decides | asked |
| `method` | choice `usb` / `lan` | no Hub answers over SSH and `--method` was not given | asked |
| `hub_ip` | text | a Hub on the network only, or the root tool named no address | asked |
| `wifi_setup` | confirm | USB, no `--wifi-ssid` | `false` (the Hub keeps its Wi-Fi) |
| `wifi_ssid` | text | `wifi_setup` answered `true` | asked |
| `wifi_password` | secret | a Wi-Fi network is set | asked |
| `battery` | confirm | before `kernel6` | `true` |

The `error.code` values: `known_hosts`, `host_key_changed`, `unknown_kernel`, `no_address`,
`root_failed`, `no_ssh`, `backup_failed`, `kernel6_required`, `kernel6_failed`, `deploy_missing`,
`deploy_failed`, `verify_failed`; with status `cancelled`: `cancelled` (a prompt) and `interrupted`
(Ctrl+C).

The steps run the existing tools, whose own output is shown on stderr and sent as `debug` lines of
source `tool`; the script's SSH commands and HTTP requests are sent with sources `ssh`, `http` and
`hub`. The tools' own USB and SSH traffic is not split into `usb` and `ssh` lines yet: it is in their
output.
