# Harmony-NG MCP Server (`hng-mcp`)

A standalone, pure-Rust [Model Context Protocol (MCP)](https://modelcontextprotocol.io) server for local **Harmony-NG** Hubs over **stdio** or **Streamable HTTP**.

Let Claude Desktop, Antigravity, Cursor, Codex CLI, or your home-automation agent inspect every room, diagnose health/logs/remotes, run day-to-day controls, and (when explicitly enabled) author activities, devices, button maps, and plugins — **100% locally**, with strict allowlist policies, mDNS identity confirmation, secret redaction, `dry_run` previews, and JSONL audit logging.

## Quick start (`hng-mcp init`)

Run the built-in setup wizard to discover Hubs on mDNS, generate a validated `hng-mcp.json`, and print ready-to-paste client snippets:

```sh
hng-mcp init --preset daily --output hng-mcp.json --http
```

Available presets:
- `read-only` — diagnostics and live context only (no mutating tools exposed)
- `daily` — adds `daily_controls: true` + `--enable-controls` + `--audit-log`
- `admin` — adds `daily_controls: true`, `admin: true`, `--enable-controls`, `--enable-admin`, and `--audit-log`

Add Hubs manually when multicast is unavailable:

```sh
hng-mcp init --no-discover --hub living=192.168.1.50:20140101120000-000001 --preset daily --output hng-mcp.json
```

See [`hng-mcp.example.json`](hng-mcp.example.json) for a multi-Hub example showing read-only, granular per-device allowlists, `daily_controls`, and `admin`.

## CLI flags

```text
hng-mcp [--config PATH] [--enable-controls] [--enable-admin] [--audit-log PATH]
        [--http [ADDR]] [--allow-lan] [--allowed-host NAME]... [--allowed-origin ORIGIN]...
hng-mcp init [--output PATH] [--preset read-only|daily|admin] [--hub ALIAS=IP:UNIT_ID]...
             [--token-env VAR] [--no-discover] [--http] [--force] [--help]
hng-mcp --discover
hng-mcp --version
```

- `--enable-controls` — activates Tier 2 control grants defined in `hng-mcp.json` (off by default).
- `--enable-admin` — activates Tier 3 authoring & maintenance tools for Hubs with `"admin": true` (off by default).
- `--audit-log PATH` — appends one JSON line per Tier 2 / Tier 3 call (timestamp, tier, tool, hub, `dry_run`, decision, outcome, error code, sanitized summary).
- `--http [ADDR]` — serves MCP Streamable HTTP at `http://ADDR/mcp` (default `127.0.0.1:8790`).
- `--allow-lan` — allows binding a private LAN address; requires `HNG_MCP_HTTP_TOKEN` (32+ printable ASCII chars). **Security warning:** combining `--http --allow-lan --enable-admin` exposes destructive deletes and remote-config writes to anyone on the LAN who has `HNG_MCP_HTTP_TOKEN`. Use loopback-only HTTP or stdio unless LAN access is strictly required.

## Tools (46 total across 3 tiers)

### Tier 1 — Read & Diagnostics (19 tools, always available)
| Tool | Description |
| --- | --- |
| `harmony_hubs` | Enrolled Hub aliases and effective three-tier permissions (no network traffic). |
| `harmony_discover` | mDNS visibility check for enrolled Hubs only. |
| `harmony_overview` | Multi-Hub summary: active activity, sleep timer, firmware, and low-battery remotes. |
| `harmony_status` | Live firmware, activity, busy/update state, sleep timer, free space, capabilities. |
| `harmony_activities` | Activities, IDs, order, device IDs, current selection, and start approval flags. |
| `harmony_activity_details` | Full sanitized activity definition, start/stop sequences, active keys, favorites. |
| `harmony_devices` | Device inventory, inputs, state sources, and power flags (no credentials/IR codes). |
| `harmony_device_commands` | Sanitized command names, IDs, transports, hold classes, and plugin ranges. |
| `harmony_plugins` | Installed plugins, runtime state, restarts, storage, and optional marketplace catalog. |
| `harmony_remotes` | Paired RF/BT remotes, screen capability, sync state, RF link ACK, battery. |
| `harmony_remote_mapping` | Sanitized button map, key layers, screen buttons, favorites, device order, active layer (slot 1..6). |
| `harmony_sleep_timer` | Current sleep timer state and remaining seconds. |
| `harmony_health` | Aggregated CPU/RAM/swap, `/data` & `/cache` storage, services, sanitized network/MQTT, settings, update status. |
| `harmony_logs` | Tail of `daemon`, `btstack`, `rf`, `system`, or `network` logs with secret redaction. |
| `harmony_remote_config` | Touchscreen remote brightness, timeout, gyro, theme, layout, press timing & optional direct buttons. |
| `harmony_bt_remote_mapping` | Sanitized B25 Bluetooth remote key mappings and key layers (omits `bdaddr`). |
| `harmony_virtual_remote_layout` | WebUI / Companion virtual remote keypad layout JSON. |
| `harmony_backup_summary` | Redacted config size, flash storage, and device/activity/plugin counts (never exports secrets). |
| `harmony_events` | Live sanitized WebSocket (`/ws`) push event capture & ring-buffer viewer (`wait_ms=0` for buffer only). |

### Tier 2 — Day-to-Day Controls (14 tools, require `--enable-controls` + per-Hub grant)
Every Tier 2 tool supports `dry_run: true` to validate and preview without executing.

| Tool | Config grant | Description |
| --- | --- | --- |
| `harmony_start_activity` | `activities` (`["*"]` or IDs) or `daily_controls` | Start an activity by ID or exact case-insensitive name. |
| `harmony_power_off` | `power_off` or `daily_controls` | Power off the running activity. |
| `harmony_send_command` | `commands` (+ optional `allowed_devices`) or `daily_controls` | Send one device command (`tap`, `press`, `hold`, `release`, optional `value`/`wait`). |
| `harmony_activity_key` | `activity_keys` or `daily_controls` | Press a key on a remote slot's key map. |
| `harmony_device_power` | `device_power` (+ optional `allowed_devices`) or `daily_controls` | Power one device on/off using the Hub's power sequence (native `dry_run`). |
| `harmony_favorite` | `activity_keys` or `daily_controls` | Run a favorite channel/action button by label. |
| `harmony_sleep_timer_set` | `sleep_timer` or `daily_controls` | Set sleep timer (1..240 min) or cancel (`0`). |
| `harmony_activity_help` | `remote_sync` or `daily_controls` | Run Activity Help or answer a pending toggle question. |
| `harmony_activity_cancel` | `remote_sync` or `daily_controls` | Cancel an in-progress activity transition and clear stuck queues. |
| `harmony_remote_sync` | `remote_sync` or `daily_controls` | `push_config`, `sync`, or `wake` a remote slot. |
| `harmony_set_led` | `led` or `daily_controls` | Set Hub front LED (`green`, `amber`, `red`, `off`). |
| `harmony_set_rf_layer` | `activity_keys` or `daily_controls` | Turn a remote slot's key layer on/off (activity or named layer). |
| `harmony_remote_sleep` | `remote_sync` or `daily_controls` | Put one touchscreen remote (`1..6`) or all (`0`) to sleep. |
| `harmony_activity_test_sequence` | `commands` (+ `allowed_devices`) or `daily_controls` | Run a bounded test sequence (max 64 steps) without changing activity state. |

### Tier 3 — Authoring & Maintenance (13 tools, require `--enable-admin` + `hub.admin: true`)
Every Tier 3 tool supports `dry_run: true`.

| Tool | Description |
| --- | --- |
| `harmony_save_activity` | Create or update an activity definition. |
| `harmony_delete_activity` | Delete an activity by ID (refused if running). |
| `harmony_save_device` | Create or update a device (secret credential fields are rejected). |
| `harmony_delete_device` | Delete an unreferenced device by ID. |
| `harmony_save_command` | Add or update a device command. |
| `harmony_delete_command` | Delete a device command. |
| `harmony_save_remote_mapping` | Save a slot button/layer/screen mapping (< 256 KB) or copy between slots. |
| `harmony_plugin_action` | `start`, `stop`, `restart`, `enable`, `disable`, `install` (by plugin `id` from `/api/plugins/marketplace` only), `uninstall`, or `pull`. |
| `harmony_update_check` | Check the Hub's official channel for updates (never installs firmware or overrides repo URLs). |
| `harmony_save_remote_config` | Read-merge-write touchscreen remote settings (omitted keys preserved) and/or direct buttons. |
| `harmony_save_bt_remote_mapping` | Save B25 Bluetooth remote key mappings (`< 256 KB`; `bdaddr` changes rejected, the stored one is kept). |
| `harmony_save_virtual_remote_layout` | Save WebUI / Companion virtual remote keypad layout JSON (`< 256 KB`). |
| `harmony_commands_batch` | Atomically batch-import commands into a device (`<= 64 KB`, secret keys rejected). |

## MCP Resources & Templates

- `harmony://hubs`
- `harmony://hub/{alias}/status`
- `harmony://hub/{alias}/activities`
- `harmony://hub/{alias}/devices`
- `harmony://hub/{alias}/devices/{device_id}/commands`
- `harmony://hub/{alias}/remotes`
- `harmony://hub/{alias}/remotes/{slot}/mapping`
- `harmony://hub/{alias}/health`
- `harmony://hub/{alias}/plugins`
- `harmony://hub/{alias}/backup-summary`
- `harmony://hub/{alias}/events`

## MCP Prompts

- `whats-playing` (optional `hub`)
- `diagnose-hub` (`hub`)
- `troubleshoot-activity` (`hub`, optional `activity`)
- `review-button-map` (`hub`, optional `slot`)
- `plan-activity` (`hub`, `goal`)
- `daily-control-guide` (optional `hub`)

## Client setup examples

### Claude Desktop / Antigravity / Cursor
```json
{
  "mcpServers": {
    "harmony-ng": {
      "command": "hng-mcp",
      "args": ["--config", "/path/to/hng-mcp.json", "--enable-controls", "--audit-log", "hng-mcp-audit.jsonl"],
      "env": {
        "HNG_MCP_TOKEN_LIVING": "pat_your_token_here"
      }
    }
  }
}
```

### Codex CLI (`~/.codex/config.toml`)
```toml
[mcp_servers.harmony_ng]
command = "hng-mcp"
args = ["--config", "/path/to/hng-mcp.json", "--enable-controls", "--audit-log", "hng-mcp-audit.jsonl"]
```

### Streamable HTTP (local or LAN)
```sh
HNG_MCP_HTTP_TOKEN="$(openssl rand -hex 32)" \
  hng-mcp --config hng-mcp.json --enable-controls --audit-log hng-mcp-audit.jsonl \
          --http 192.168.1.10:8790 --allow-lan
```
Connect clients to `http://192.168.1.10:8790/mcp` with `Authorization: Bearer $HNG_MCP_HTTP_TOKEN`.

## Security model

- **Enrolled Hubs only:** Private IPv4 addresses only, `blocked_addresses` support, no arbitrary URLs/hosts/IPs from tool calls, `unit_id` verified on every Hub call.
- **mDNS identity check:** Before sending any `HNG_MCP_TOKEN_*` bearer token, `hng-mcp` verifies the Hub's mDNS record matches the configured IP and `unit_id` (configurable with `confirm_by_mdns: false` only for multicast-blocked VLANs with DHCP reservations).
- **Field-by-field sanitization:** Tokens, passwords, Wi-Fi SSIDs/PSKs, MAC/RF/BT addresses, HTTP auth credentials, raw IR/Pronto/BT hex codes, and pairing codes are never returned. Log lines are redacted for `Bearer`, `Authorization:`, `password=`, `token=`, `psk=`, and `secret=`.
- **No device secrets via AI:** `harmony_save_device` rejects `httpPassword`, `httpToken`, `httpUser`, `password`, `token`, `psk`, `secret`, and `authorization`.
- **Plugin supply-chain safety:** `harmony_plugin_action` with `install` accepts only a plugin `id` and resolves `download_url` + `sha256` from the Hub's own signed `/api/plugins/marketplace` catalog (caller-supplied URLs, checksums, `dev: true` installs, and base64 uploads are rejected).
- **Strict deny-by-default:** Tier 2 tools are hidden unless `--enable-controls` and matching per-Hub grants are present; Tier 3 tools are hidden unless `--enable-admin` and `hub.admin: true` are present.
- **Bounded concurrency:** At most 3 Hub requests in flight server-wide; conflicting mutating calls for the same Hub return `busy` immediately instead of queuing.
