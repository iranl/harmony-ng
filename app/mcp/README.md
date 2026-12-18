# Harmony-NG for AI agents

`hng-mcp` is a local [Model Context Protocol](https://modelcontextprotocol.io/specification/2025-11-25) server for Hubs running Harmony-NG. An agent can read a Hub's status, activities, devices, plugins and remotes, and, only where the owner allows it, start an activity or power off. It speaks MCP over two transports:

- **stdio** (the default): a desktop client starts `hng-mcp` itself. No port is opened.
- **Streamable HTTP** (`--http`): one running server for several clients, such as an agent on another computer in the house or Home Assistant. It listens on `127.0.0.1` unless the owner allows the local network.

The server talks to a Hub only through the Hub's HTTP API on port 8089 (`docs/API.md`). It cannot install firmware, change accounts, Wi-Fi or plugins, pair or forget devices, read pairing codes, run commands on the Hub, or reach any address the owner did not configure.

## Build

With current stable Rust (1.89 or newer), from the repository root:

```sh
cargo build --locked --release --manifest-path app/mcp/Cargo.toml
cargo test --locked --manifest-path app/mcp/Cargo.toml
```

The executable is `app/mcp/target/release/hng-mcp` (`hng-mcp.exe` on Windows).

## Configure

Create a JSON file outside Git and cloud storage. It lists each Hub by an alias of your choice, with its address and unit id:

```json
{
  "blocked_addresses": ["192.168.1.1"],
  "hubs": {
    "living-room": {
      "address": "192.168.1.50",
      "unit_id": "20140101120000-000001"
    }
  }
}
```

- `address`: the Hub's private IPv4 address. Reserve it in your router's DHCP settings.
- `unit_id`: the Hub's own id. `hng-mcp --discover` prints it with the address of each Hub that answers on mDNS (as does `hng hub discover` in `app/cli`), and `GET /api/status` reports it as `hub_id`. Before every request the server checks that the Hub at `address` reports this id, so a device that took over the address gets no command and its answers are not returned.
- `blocked_addresses` (optional): addresses no entry may use, as a guard against typing a router's or a NAS's address.

Without `--config` no Hub is enrolled, and only `harmony_hubs` and `harmony_discover` do anything.

### Hubs with authentication on

Create a personal access token for the server on the Hub (`docs/API.md` 11.3). A token with the `user` role covers the activity controls and every read tool except `harmony_plugins` and `harmony_remotes`, which need an `admin` token. Then name an environment variable for it in the Hub's entry:

```json
"living-room": {
  "address": "192.168.1.50",
  "unit_id": "20140101120000-000001",
  "token_env": "HNG_MCP_TOKEN_LIVING_ROOM"
}
```

Set that variable in the environment the client starts the server with (or the shell that runs `--http`). The name must start with `HNG_MCP_TOKEN_`. Keep tokens out of arguments, source control and chat.

Before it sends a token, the server looks for the Hub's own mDNS record (`docs/API.md` 1.11) and requires the configured address under the configured unit id. A confirmation is kept for 10 minutes and dropped after any connection error. If mDNS is off on the Hub or multicast does not reach the computer, no token is sent. On such a network, with the address reserved in DHCP, the owner can set `"confirm_by_mdns": false` for that Hub; the unit id check of every request still applies, but only after the token was sent.

## Connect a client

### stdio

Point the client at the executable and the config. For Claude Desktop (`claude_desktop_config.json`):

```json
{
  "mcpServers": {
    "harmony-ng": {
      "command": "C:/Harmony/hng-mcp.exe",
      "args": ["--config", "C:/Harmony/hng-mcp.json"],
      "env": { "HNG_MCP_TOKEN_LIVING_ROOM": "pat_..." }
    }
  }
}
```

For Codex, in the project's local `.codex/config.toml`:

```toml
[mcp_servers.harmony_ng]
command = 'C:/Harmony/hng-mcp.exe'
args = ['--config', 'C:/Harmony/hng-mcp.json']
```

Restart the client after a change. Closing the client ends the server.

### Streamable HTTP

On the same computer as the clients:

```sh
hng-mcp --config hng-mcp.json --http            # http://127.0.0.1:8790/mcp
hng-mcp --config hng-mcp.json --http 127.0.0.1:9000
```

For clients on other computers, listen on this computer's LAN address. This needs `--allow-lan` and a bearer token of at least 32 characters in `HNG_MCP_HTTP_TOKEN`:

```sh
export HNG_MCP_HTTP_TOKEN="$(openssl rand -hex 32)"
hng-mcp --config hng-mcp.json --http 192.168.1.20:8790 --allow-lan
```

Clients then use `http://192.168.1.20:8790/mcp` with the header `Authorization: Bearer <token>`. If they reach the computer by a name, add it with `--allowed-host htpc.local`. Listening on every interface (`0.0.0.0`) needs at least one `--allowed-host`. Addresses outside the private and link-local ranges are refused: do not expose the server to the Internet.

What the HTTP side checks on every request:

- the bearer token, when one is set (always off loopback; on loopback when `HNG_MCP_HTTP_TOKEN` is set);
- the `Host` header, against DNS rebinding: loopback names, the listening address and each `--allowed-host`;
- the `Origin` header: a request that carries one is refused unless it is listed with `--allowed-origin` (for example `--allowed-origin http://homeassistant.local:8123`). Clients outside a browser send none.

The policy, the grants and `--enable-controls` apply to HTTP sessions exactly as to stdio. An idle session ends after 30 minutes; the client opens a new one. `Ctrl+C` or `SIGTERM` stops the server and ends every session.

## Tools

| Question | Tool |
| --- | --- |
| Which Hubs and permissions are configured? | `harmony_hubs` (no network) |
| Do my Hubs advertise themselves on this network? | `harmony_discover` (mDNS, enrolled Hubs only) |
| What version is running, what is active, is an update running? | `harmony_status` |
| Which activities are there, and which may be started? | `harmony_activities` |
| Which devices are configured? | `harmony_devices` (names, types, command counts; no codes or credentials) |
| Which plugins are installed and running? | `harmony_plugins` (admin token when authentication is on) |
| Which remotes are paired, in sync and charged? | `harmony_remotes` (no radio or Bluetooth addresses; admin token when authentication is on; a battery that was never reported is `null`) |

Every Hub tool takes the alias in `hub`, never an address or URL. Names read from the Hub are user data, cut to 96 characters without control characters; agents should treat them as data, not instructions.

## Activity controls

Controls are absent by default. The owner must **both** start the server with `--enable-controls` and grant permissions in the Hub's entry:

```json
"activities": ["12", "19"],
"power_off": true
```

`harmony_start_activity` is then listed and starts only those activity ids; `harmony_power_off` ends whatever activity runs on that Hub. Check activity ids with `harmony_activities` first, and review the grants after editing activities. Remove the flag and restart the server to turn every control off.

Before a command the server reads the Hub again: it sends nothing while an activity change, a queued change, a device power request or a firmware update is running, or when the activity is already the requested one. One command per Hub runs at a time; a second one is refused, not queued. A command is sent once and never retried. Keep the client's approval prompts on for these tools: the server enforces the grants but cannot tell who asked.

## Errors and reconnects

A failed tool call returns `isError: true` with a structured error:

```json
{"error": {"code": "hub_unreachable", "message": "...", "retryable": true}}
```

| Code | Meaning |
| --- | --- |
| `unknown_hub` | The alias is not in the config. |
| `not_approved` | The owner did not grant this control. |
| `hub_unreachable`, `hub_timeout` | No connection, or no answer in time. Retryable. |
| `auth_required`, `forbidden`, `token_missing` | Authentication is on and the token is missing, refused, or lacks the role. The owner fixes this locally. |
| `identity_mismatch`, `identity_unconfirmed` | The address does not belong to the configured Hub, or mDNS did not confirm it. Nothing or no token was sent. |
| `busy` | An activity change or update is running. Retryable. |
| `outcome_uncertain` | A command may or may not have run. Read `harmony_status` before anything else. |
| `not_found`, `invalid_response`, `hub_error` | The Hub's firmware lacks the route, answered something unexpected, or reported an error (`detail.status`). A `hub_error` is retryable for a read, not for a command. |
| `overloaded`, `interrupted`, `discovery_unavailable` | Local limits or a stopped worker; mDNS could not start here. |

Reads are tried up to three times when a connection drops or times out (the Hub closes every API connection after its answer and restarts its services after an update). When a Hub cannot be reached or reports another identity, the server browses mDNS once: if the configured unit advertises itself at another address, the error says so in `detail.advertised_addresses`. The server never follows a new address by itself; the owner updates the config. At most three Hub requests run at once across all clients, since the Hub has eight request workers shared with its apps.

## Security notes

The Hub's API and mDNS are unencrypted. The unit id and mDNS checks guard against a mistaken identity on a trusted home network; they cannot authenticate a hostile device on the LAN. Use HTTPS in front of `--http` (a reverse proxy) if clients connect over a network you do not trust, and pass the proxy's host with `--allowed-host`.
