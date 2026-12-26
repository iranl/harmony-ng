# Harmony-NG app tools (`hng-core` and `hng`)

Rust workspace for the device tools of the Harmony-NG app: the library
`hng-core` and the command-line tool `hng`. Milestones M0 and M1 of
[`docs/APP_TOOLS_DESIGN.md`](../docs/APP_TOOLS_DESIGN.md) are in place, with
the first part of M2: the workspace, the error and output contract, the
command-line skeleton and the SSH client (M0), the USB HID client with
`hng hub status --usb` (M1), and `hng hub wifi` and `hng hub ssh-key` (M2);
the other device modules are empty stubs until their port from the Python
tools.

## Crates

| Path | Crate | What it is |
|---|---|---|
| `core/` | `hng-core` (lib `hng_core`) | Shared library: stable errors and exit codes, plain-text/JSON output, version information, secrets, the SSH client (`ssh`) and the step engine (`steps`: journal, resume, rollback, dry run, events, redaction; contract in [`docs/APP_TOOLS_CONTRACTS.md`](../docs/APP_TOOLS_CONTRACTS.md)), release download and verification (`release`). The USB HID protocol (`usb`: frames, the client that reads and writes a Hub's files, and the device per operating system), Hub discovery (`hub::discover`) and status (`hub::status`, over USB or the network), and a small HTTP client for the Hub on the LAN (`net`). Stub modules for the rest of `hub`, and for `remote` and `stock_fw`. |
| `cli/` | `hng` | Command-line front end. |
| `hub-account/` | `hng-hub-account` | Sign-in to a Hub's account for the native apps ([harmony-ng-apps](https://github.com/Harmony-NG/harmony-ng-apps)): the first admin account, the Hub's identity over mDNS, and saved access as a token that can be revoked (Windows Credential Manager, or the app's own vault elsewhere). The app supplies the HTTP client. |
| `plugins/` | `hng-plugins` | The plugin library of the native apps ([harmony-ng-apps](https://github.com/Harmony-NG/harmony-ng-apps)): the catalog, the Hub's plugin API, the checks before an install, pairing, Matter and the wording. No network code: each app sends the requests it describes. `plugins.json` pins the downloads the apps offer besides the Hub's own catalog; it is updated by hand. |
| `remotes/` | `hng-remotes` | The remotes screen of the native apps ([harmony-ng-apps](https://github.com/Harmony-NG/harmony-ng-apps)): the remotes a Hub knows, their drawings, the keys pressed, pairing and the wording. No network code: each app sends the requests it describes. |
| `installer/src-tauri/` | `hng-installer` | The graphical Hub installer's Tauri shell ([`installer/README.md`](installer/README.md)). Not a default member: it needs the system WebView libraries, so `cargo build`, `test` and `clippy` here leave it out; build it with `-p hng-installer`. |

The web UI (`app/ui`) is built separately, and the desktop and mobile shell
will come later; apart from the installer, this workspace contains the library,
the CLI and the crates shared with the native apps.

## Requirements

Stable Rust, version 1.89 or newer (`rust-version` in `Cargo.toml`).

## Build and test

From this directory:

```sh
cargo build --locked
cargo test --locked
cargo clippy --all-targets --locked -- -D warnings
cargo fmt --check
cargo build --release --locked -p hng
```

`app/target/` is ignored by git. The binary is `target/release/hng`.

## Version stamp

`hng version` prints the crate version and the `git describe` value recorded
when `hng-core` was built, for example `v4.0.0-38-g37c8624aa5e4` (firmware tags
only, or the commit alone in a clone without them); it prints
`unknown` when git is unavailable. The stamp names the commit that was built,
not the state of the working tree: uncommitted changes are not recorded. The
build script records which git state it saw (HEAD, the refs, packed refs) and
reruns when that state moves, so a new commit or tag is picked up by the next
build. Commit abbreviations are 12 characters, enough to resolve the commit.

The stamp is only trusted when the repository git reports tracks this workspace
at `app/core/build.rs`; a copy of `app/` that the enclosing repository does not
track there prints `unknown` instead of its tags.

A packager building from an archive can skip git by setting
`HNG_GIT_DESCRIBE_OVERRIDE`:

```sh
HNG_GIT_DESCRIBE_OVERRIDE=v4.0.0 cargo build --release -p hng
```

## Command-line tool

Plain text goes to stdout, JSON with the global `--json` flag, errors go to
stderr.

```sh
hng --version
hng version
hng --json version
hng hub status --usb
hng hub status --ip 192.168.1.10
hng hub discover
hng hub wifi --ssid <name> [--encryption wpa2-psk|wpa-psk|none] [--wait 40]
hng hub ssh-key <file.pub>
hng --json hub discover --wait 5
hng release verify ota-staging-v4.0.0.tar.gz
hng release verify --release 4.0.0
hng release verify --channel beta [--platform v4-time64] [--source <mirror>]
```

`hng hub discover` lists the Harmony-NG Hubs that answer on the local network
over mDNS (`_harmony-ng._tcp`, `docs/API.md` 1.11): name, unit id, addresses,
port and the values of their TXT record. It listens for `--wait` seconds (1 to
60, default 3), and finding no Hub is not an error: the list is empty. A Hub on
stock firmware, or with mDNS off, does not answer. TXT keys this version does
not know are kept in `other_txt`. On macOS the tool needs the Local Network
permission of the app that runs it (Terminal, for example) to see any answer.

`hng release verify` checks a release as the Hub's updater does
(`payload/source/ota_verify.c`): the Ed25519 signature of `manifest.json` with
the project's keys, the channel rules, then the size and SHA-256 of every file
the manifest lists. It takes an offline bundle (a release's signed staging
archive, the asset `ota-staging-v<version>.tar.gz`), a GitHub release, or the
current release of a channel's branch or of a mirror; a download must hold
the version or the platform (`v4` by default) it asked for. It prints the
version, the platform, the key that signed it and each file; a release that
does not pass exits with code 10 (`verification_failed`). A mirror's user and
password are never shown, not even when the mirror is refused. The release zips
(`harmony-hub-v<version>.zip`) are not signed and are not accepted.

`hng hub status --usb` reads the first Hub on USB (a micro-USB data cable to
the computer). It only reads: the Wi-Fi status file, and on a stock Hub the
firmware version. It reports the model, what the Hub runs (Harmony-NG, or the
stock firmware with its version and skin) and its Wi-Fi:

```text
Harmony Hub on USB
System:   Harmony-NG
Wi-Fi:    Home
State:    connected
Address:  192.168.1.20
SSH key:  installed
```

```json
{"model":"hub","system":{"kind":"harmony_ng"},"wifi":{"network":"Home","state":"connected","address":"192.168.1.20","last_error":null},"ssh_key":true}
```

Serial numbers and other identifiers in the Hub's files are not kept, so the
output can be pasted into an issue. Without a Hub it exits with code 6:

```json
{"kind":"no_hub","message":"no Harmony Hub found on USB: connect it with a micro-USB data cable","exit_code":6}
```

How the Hub is reached:

- **Windows and macOS:** the system's HID API (crate `hidapi`); no driver.
- **Linux:** the kernel ignores the Harmony HID range, so the Hub is opened
  through usbfs (crate `nusb`). That needs the udev rule of
  [`docs/FIRST_INSTALL_HUB.md`](../docs/FIRST_INSTALL_HUB.md) (Prerequisites,
  Linux); without it the tool exits with code 7 and says so.

`hng hub wifi --ssid <name>` sets the Wi-Fi network of the Hub on USB, as
`tools/set_wifi_usb.py` does. The password is asked without echo; scripts put
it in `HNG_WIFI_PASSWORD` or pass `--password-stdin`. There is no option that
takes the password itself (it would stay in the shell history and the process
list), and it appears in no output, message or log. The settings are checked
first (a name of 1 to 32 bytes, a WPA password of 8 to 63 printable ASCII
bytes or 64 hex digits, no password on an open network: exit code 2 otherwise). The Hub tests
the network before it switches and keeps its previous settings when the test
fails; the tool then reads the status until the Hub has an address, reports a
failure, or `--wait` seconds have passed:

```text
The Harmony Hub is on 'Home', address 192.168.1.20.
Its web UI is at http://192.168.1.20:8089/
```

After a change from another network the tool waits for a new address. Two
names of the same router often give the Hub the address it had: when `--wait`
runs out and the Hub is on the new network with that address, the change
counts as done, and the text says that the address is the same (with `--json`:
`"address_unchanged": true`).

A Hub that could not join, or has no address in time, exits with code 10 and
says why (its previous settings are kept); with `--json`, stdout carries the
`WifiChange` JSON object (`outcome`, `wifi.last_error`, `wifi.address`) while
still exiting with code 10. A Harmony-NG Hub that rejects the values exits with
code 2, and a Hub that offers no Wi-Fi setup over USB (an older Harmony-NG, the
setup turned off in its settings, or its USB port in host mode) exits with code
9. A progress line goes to stderr while the Hub tests the network; stdout
carries only the result.

`hng hub ssh-key <file.pub>` installs an Ed25519 public key on a Harmony-NG
Hub over USB, as `tools/set_wifi_usb.py --ssh-key` does: the way into a Hub
that has no SSH key yet. The Hub takes a key only when it has none (or to
replace one installed over USB since it started), so it cannot take over a Hub
that already has an owner; then it exits with code 9, as it does for a stock
Hub, which gets its key when it is rooted. The file is checked first as the
Hub checks it (one `ssh-ed25519` line under 512 bytes, a valid key, not a
private key: exit code 2 otherwise), and the tool reads back that the Hub
reports a key afterwards (exit code 10 if not). `hng hub status --usb` shows
whether a Harmony-NG Hub has a key (`"ssh_key": true`).

`hng hub status --ip <addr>` asks the Hub at that address (an IP address or a
host name, without a port) over the local network. It needs no token: it reads
`GET /health` on port 8089, which every Harmony-NG Hub answers without
credentials, and nothing else. When only port 8088 answers, the Logitech
protocol port, the Hub runs the stock firmware (its version needs USB).

```text
Harmony Hub at 192.168.1.20
System:   Harmony-NG 2.4.2
Web UI:   http://192.168.1.20:8089/
```

An address where nothing answers, or where another web server answers on port
8089, exits with code 6. The HTTP client is a small one in `hng-core` (plain
HTTP to the Hub on the local network only, no TLS): it adds no dependency.

`hng hub status` with neither `--usb` nor `--ip` (finding Hubs on the network)
is not implemented yet: it exits with code 3 and says so. With `--json` the
error is one JSON object on stderr:

```json
{"kind":"not_implemented","message":"hub status without an address: finding Hubs on the network (give --usb or --ip <addr>)","exit_code":3}
```

`hng hub status --usb --ip <addr>` is rejected by the argument parser (exit
code 2).

`--json` is global: it may come before or after the subcommand. Before clap
runs, the tool looks for the exact argument `--json`, which decides the output
of three corner cases: `--json=true` (a value clap rejects) gives a plain-text
usage error; `hng -- --json` (a literal argument clap rejects) gives JSON; and
`--json --help` or `--json --version` print the plain-text help or version on
stdout with exit code 0.

`kind` and `exit_code` are the stable fields of the JSON error: scripts branch
on them. `message` is for people (for usage errors it is clap's wording and may
change with clap), and new fields may appear, such as an optional `details`
object for the device flows.

## Exit codes

The table is stable for scripts; it is also documented in `core/src/error.rs`.

| Code | Meaning |
|---:|---|
| 0 | Success |
| 2 | Invalid arguments |
| 3 | Not implemented yet |
| 4 | I/O failure (also a device that failed, refused or did not answer) |
| 5 | Output serialization failure |
| 6 | No Hub found (on USB or at the address given) |
| 7 | No permission on the USB device |
| 8 | Device busy (step engine: another run holds the device; USB: another program holds it) |
| 9 | Precondition failed (step engine; a Hub that cannot take a Wi-Fi setting or key) |
| 10 | Verification failed (step engine; a release that does not pass its check; a Wi-Fi change or key that did not take) |
| 11 | Interrupted, can resume (step engine) |
| 14 | The device refused (SSH: the device refused the key) |
| 16 | SSH host key changed or unknown |
| 17 | Cancelled by the user at a prompt (step engine) |
| 101 | Internal error (panic) |

Code 1 is deliberately unused so that a missing feature and a bad invocation
stay distinguishable.

Codes 6 and 7 come from the USB commands (`hng hub status`, `wifi`,
`ssh-key`), and 12 to 15 are agreed for the device steps
(`docs/APP_TOOLS_CONTRACTS.md`, section 7.4), added with them; codes 8 to 11
and 17 come from the step engine of `hng-core`, 8 also from the USB transport,
9 and 10 also from `hng hub wifi` and `ssh-key` (a Hub that cannot take the
change, a change that did not take), and 16 from the SSH host key check. These
are documented in `core/src/error.rs`. Code 101 is a panic: a bug
in `hng`, never a device or an argument result, and not part of the JSON error
contract.

## CI

`../.github/workflows/app-rust.yml` runs formatting, clippy, tests and the release
build of `hng` on Linux, macOS (not for a draft pull request) and Windows when
the workspace changes, checks the workspace against the declared MSRV (1.89)
with `cargo check --locked`, and uploads the binary as an artifact. An
`hng-core-v*` tag runs the same checks, then publishes a release of the library:
[`docs/APP_RELEASES.md`](../docs/APP_RELEASES.md).

See [`docs/APP_TOOLS_DESIGN.md`](../docs/APP_TOOLS_DESIGN.md) for the
architecture, the milestones M0 to M5 and the Python tools being ported.
