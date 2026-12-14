# Harmony-NG app tools (`hng-core` and `hng`)

Rust workspace for the device tools of the Harmony-NG app: the library
`hng-core` and the command-line tool `hng`. It follows the milestones of
[`docs/APP_TOOLS_DESIGN.md`](../docs/APP_TOOLS_DESIGN.md): M0 (the workspace,
the error and output contract, the command-line skeleton, and the upstream `ssh`
module), M1 (USB), and M2/M3 device flows (`hub::status`, `hub::wifi`,
`hub::ssh_key`, `hub::root`, `hub::backup`, `hub::system`, `hub::config_backup`,
`hub::deploy`, `hub::setup_restore`, `hub::rollback`, `hub::restore_stock`,
`hub::stock_setup`, `owner_key`, `release`).

## AI agents

The optional [Harmony-NG MCP server](mcp/README.md) uses the same install checks, remote models
and plugin library as Setup. It runs locally and defaults to read-only diagnostics and guidance.
The owner can separately enable activity controls on enrolled Hubs.

## Crates

| Path | Crate | What it is |
|---|---|---|
| `core/` | `hng-core` (lib `hng_core`) | Shared library: stable errors and exit codes, plain-text/JSON output, version information, the upstream SSH client (`ssh`); fork device modules (`usb`, `hub::*`, `hub_ssh`, `net`, `owner_key`, `release`). Stub modules for `steps`, `remote` and `stock_fw`. |
| `cli/` | `hng` | Command-line front end. |

The web UI (`app/ui`) is built separately, and the desktop and mobile shell
will come later; this workspace only contains the library and the CLI.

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
when `hng-core` was built, for example `v4.0.0-38-g37c8624aa5e4`; it prints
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
hng hub wifi --ssid <name> [--encryption wpa2-psk|wpa-psk|none] [--wait 40]
hng hub ssh-key <file.pub>
hng hub root --yes [--pubkey <file.pub>] [--ip <addr>] [--no-reboot]
hng hub backup <addr> [--dir <dir>] [--key <private key>] [--busybox <file>] [--update-latest]
hng hub system <addr> [--yes] [--force] [--files <dir>] [--dir <dir>] [--key <private key>]
hng hub deploy <addr> [--from <dir>] [--key <private key>] [--start-fresh | --import-stock-setup] [--no-backup] [--skip-kernel-check]
hng hub update <addr> [--yes] [--key <private key>]
hng hub restore-setup <addr> [--backup <tar>] [--dir <dir>] [--network] [--other-hub] [--key <private key>]
hng hub rollback <addr> [--yes] [--backup <dir>] [--factory-fresh] [--key <private key>]
hng hub restore-stock <addr> [--yes] [--backup <tar>] [--stock-resources <tar>] [--pure-stock] [--key <private key>]
hng release verify <file> [--sums <path>] [--signature <path>] [--require-signature]
```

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
first (a name of 1 to 32 bytes, a WPA password of 8 to 63 characters or 64 hex
digits, no password on an open network: exit code 2 otherwise). The Hub tests
the network before it switches and keeps its previous settings when the test
fails; the tool then reads the status until the Hub has an address, reports a
failure, or `--wait` seconds have passed:

```text
The Harmony Hub is on 'Home', address 192.168.1.20.
Its web UI is at http://192.168.1.20:8089/
```

A Hub that could not join, or has no address in time, exits with code 10 and
says why (its previous settings are kept); a Hub that offers no Wi-Fi setup
over USB (an older Harmony-NG, the setup turned off in its settings, or its USB
port in host mode) exits with code 9. A progress line goes to stderr while the
Hub tests the network; stdout carries only the result.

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

`hng hub root --yes` roots a Hub on the stock firmware over USB, as
`tools/root_hub_usb.py` does (its staging steps, the same bytes): it writes a
self-extracting payload to `/sys/dropbear`, the bootstrap script with the
public key followed by the static MIPS Dropbear of `tools/bin` (bundled in the
binary and checked against the SHA-256 that `tools/bin/README.md` records),
arms the stock system's boot trigger (`/tde/enable`) and restarts the Hub,
which then runs SSH on port 22 for key logins only. Nothing of the stock
firmware is replaced. Without `--yes` nothing is sent (exit code 2): the
Python tool asks nothing, but a command that changes a Hub should not run by
accident. The key is `--pubkey`, or by default this computer's
`harmony_owner_*.pub` in `~/.ssh` as the Python tool picks it (the newest
Ed25519 one), made as `harmony_owner_ed25519` when there is none, readable by
its owner only. The status is read first: a Harmony-NG Hub, or a system not
recognised, exits with code 9 and nothing written. After the restart the tool
waits for SSH at `--ip`, or at the address the Hub reported over USB (exit
code 10 if the port stays open, as if the Hub never restarted, or does not
open in time). `--no-reboot` stages and arms only. Not ported: the Python
tool's firmware update check (Logitech's update server is gone). Its stock
backup is `hng hub backup`, below.

`hng hub backup <addr>` saves everything in `/cache` and `/data` of a rooted
Hub still on the stock firmware, as `tools/root_hub_usb.py --backup-only`
does, to the files `tools/restore_stock.py` reads:
`backups/stock_hub_backup_<date>.tar` in the Harmony-NG folder (the folder with
`tools/root_hub_usb.py`, found from the current folder or from `hng`'s own;
`--dir` for another), `golden_hub_backup.tar` when there is none, and
`stock_hub_backup_latest.tar`, kept when there is one already unless
`--update-latest`. It logs in as root with the newest `harmony_owner` key in
`~/.ssh` (`--key` for another) and checks the Hub's host key against
`~/.ssh/harmony_ng_known_hosts` (`HARMONY_KNOWN_HOSTS`), the file the Python
tools keep: a Hub seen for the first time is recorded, one answering with
another key is refused (exit code 10). The stock system's BusyBox cannot do
the copy, so the stock build (`tools/bin/busybox` of a release, `--busybox` or
`HNG_STOCK_BUSYBOX` for another; never the one for Linux 6.18, whose `tar`
fails on the stock kernel) is staged to `/tmp/busybox` unless the Hub has one
that works, checked, and removed at the end. A Hub that is not stock any more,
or no BusyBox, exits with code 9 before anything is copied; an archive smaller
than 1000 bytes, with no entries, or cut off, is deleted (exit code 10). The
archive is written as `.part` and renamed once checked, and its date is UTC.

`hng hub system <addr> --yes` switches a rooted stock Hub to the Linux 6.18
system, as `tools/install_kernel6.py` does on a stock Hub (the same commands, in
each of its modes: a test replays the Python tool's command transcripts,
recorded by `core/tests/fixtures/install_kernel6_transcript.py`, against the
same fake Hub). Before anything changes it checks the stock kernel, that no update runs,
the Bluetooth PSKEY files and the room in the data partition (exit code 9
otherwise, nothing changed). It then backs up the raw partitions to
`backups/<hub>-<date>/` (UTC) for `tools/rollback_kernel6.py`, stops the
services, makes room, stages the root file system image, the rescue scripts and
BusyBox (each copy checked with MD5 on the Hub), writes the kernel with the
static `hub_util flash-image`, restarts the Hub and waits for its first boot on
6.18 (up to ten minutes). If the kernel write fails part way, the tool says not
to restart or unplug the Hub and to run it again at once (exit code 4). The
files come from `kernel6/` of the Harmony-NG folder (a release), or
`build/output/kernel6` and `build/kernel6` of a checkout, or `--files`. Without
`--yes` the Hub is checked and what would change is said (exit code 2). On a
Hub on 6.18 it is the update: the kernel and root partitions are read and
compared with the images, and only what differs is written (nothing, and no
restart, when both match; `--force` writes both); on the old flash layout (a
"cache" partition), the move to one data partition. Harmony-NG itself comes
after it, with `hng hub deploy <addr>`.

`hng hub update <addr> --yes` updates a Hub that runs Harmony-NG to the release
it runs from: the setup backed up, the system updated where it differs (the
restart and the wait), then the deploy with its system check on. A Hub on the
stock firmware or the old flash layout is refused (exit code 9). Without
`--yes` it says what the system update would write.

`hng hub restore-setup <addr>` puts a Hub's setup back from one of its rolling
setup backups (the newest of this Hub by default, by its MAC in the names): the
files of the Hub's own bundle export (devices, activities, settings, users, the
remote maps and slot table, the Bluetooth keys and profiles, MQTT, the web UI's
sign-in and layouts, the Hub's id), custom icons and the plugins' data; the
network settings only with `--network`. Never the programs, the plugins
themselves or `/etc/passwd` and `/etc/dropbear`, and nothing is deleted. The
archive, the Hub (Harmony-NG installed), the backup's Hub (`--other-hub` for
another's) and the room are checked first (exit code 9); then the current setup
is backed up (that backup undoes the restore), the setup goes over as one
archive checked with MD5, Harmony-NG stops, the files are extracted and it
starts again, also after a failed extraction (exit code 4). No Python tool does
this; it is tested against a fake Hub.

`hng hub rollback <addr> --yes` puts a Hub on 6.18 back on the stock firmware,
as `tools/rollback_kernel6.py` does (the same commands: a test replays its
transcripts, recorded by `core/tests/fixtures/rollback_kernel6_transcript.py`):
the partitions the switch saved (the newest complete backup of the Hub by
default) go to the Hub's RAM, checked with MD5 and by a dry run of the static
`hub_util restore`, which then writes them and restarts the Hub (about 15
minutes). `--factory-fresh` erases data and cache for a backup without them.
Without `--yes` the files and the Hub are checked. Stricter than the Python
tool: the data and cache images must each be 5 MiB, the kernel a U-Boot image
and `hub_util` a MIPS program.

`hng hub restore-stock <addr> --yes` puts a stock backup back on a Hub on the
stock firmware that answers SSH (root a Hub reset to its factory state with
`hng hub root` first), as `tools/restore_stock.py` does after its root (the same
commands: `core/tests/fixtures/restore_stock_transcript.py`): every program but
Dropbear stopped, `/cache` emptied, the backup's `/cache` and `/data` written
(and a copy of the stock files for a Hub whose `/data/resources` was emptied),
a sync and the restart. `--pure-stock` removes Dropbear too. A `.tar.gz` backup
must be unpacked first (no gzip in `hng`), and a cut-off archive is refused.

`hng hub deploy <addr>` installs Harmony-NG on a Hub on the Linux 6.18 system,
as `build/deploy_hub.py <addr>` does (the same commands: a test replays the
Python tool's command transcript, recorded by
`core/tests/fixtures/deploy_hub_transcript.py` from the `deploy_hub.py` with
`--start-fresh`, against the same fake Hub). Before anything changes it checks
that the Hub is a MIPS Hub on 6.18 (a Hub on the stock kernel is refused: switch
it first), that the programs are complete and built for the Hub, that
`bin/platform` matches the Hub's, and, without `--skip-kernel-check`, that the
Hub's kernel and root file system are the images in `kernel6/` (exit code 9
otherwise, nothing changed). It then backs up the Hub's setup to `backups/` of
the Harmony-NG folder (the golden backup once, from a stock Hub, then a rolling
one named by the Hub's MAC; 5 kept, and one a week for 8 weeks; `--no-backup`
skips it), stops the services, copies each file only when its MD5 differs from
the Hub's copy, and starts the services again (exit code 10 when they do not
come back within a minute). Whatever ends it after the services stopped, they
are started again (exit code 4). A Hub with a Logitech setup and no Harmony-NG
setup yet gets that setup brought in: its devices (with short ids), activities
(with their inputs and steps) and remote maps, converted on this computer as
`tools/migrate_hub_configs.py` converts them (a test compares the files and the
warnings with the Python tool's on every stock setup its own tests import and on
synthetic ones, recorded by `core/tests/fixtures/stock_setup_cases.py`), and
sent MD5-checked, `devices.json` last, so a setup cut short is brought in again
by the next deploy. What could not be brought in as it was is listed. With
`--start-fresh` the Logitech setup (a second-hand Hub's devices and activities)
is left out, now and in later deploys; `--import-stock-setup` brings it in after
all. The files come
from the Harmony-NG folder (a release, or a checkout's `payload/`), or `--from`.
Differences from the Python tool: files go up with `cat` over SSH rather than
scp, a folder without `www/` keeps the Hub's web UI, backup names and weeks are
UTC, and the Python tool's web UI build, icon repack, `--reboot`,
`--webui-only`, `--dry-run` and the offer to run `install_kernel6.py` are not
in `hng`.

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

`hng release verify <file>` checks a downloaded release file, such as
`harmony-hub-v4.2.0.zip` for an offline install, against `sha256sums.txt` and
`sha256sums.txt.sig` from the same release, found next to the file. The release
workflow signs the checksum list with the release key (the key that signs the
OTA `manifest.json`, in `payload/source/ota_keys.h`; the development keys are
never accepted), so one signature covers every file of a release:

```text
harmony-hub-v4.2.0.zip: OK
SHA-256: 5f0c...
Signed:  yes, with a Harmony-NG release key (sha256sums.txt.sig)
```

A release from before signed lists has no `.sig`: the file is still checked
against the list, and the result says it is not damaged but does not show who
made it (`"trust": "unsigned_list"`); `--require-signature` makes that a
failure. A wrong signature, a file the list does not name or a SHA-256 that
differs exits with code 10, and a signature that is present but wrong is never
treated as missing. No `sha256sums.txt` next to the file exits with code 9.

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
| 4 | I/O failure (also a device that refused a request or did not answer, kind `device`) |
| 5 | Output serialization failure |
| 11 | Interrupted, can resume (step engine) |
| 16 | SSH host key changed or unknown |
| 101 | Internal error (panic) |

Code 1 is deliberately unused so that a missing feature and a bad invocation
stay distinguishable.

Code 11 is reserved for the device flows of M3 and documented in
`core/src/error.rs`; `hng` does not return it yet. Code 101 is a panic: a bug
in `hng`, never a device or an argument result, and not part of the JSON error
contract.

## CI

`../.github/workflows/app-rust.yml` runs formatting, clippy, tests and the release
build of `hng` on Linux, macOS and Windows when the workspace changes, checks
the workspace against the declared MSRV (1.89) with `cargo check --locked`, and
uploads the binary as an artifact.

See [`docs/APP_TOOLS_DESIGN.md`](../docs/APP_TOOLS_DESIGN.md) for the
architecture, the milestones M0 to M5 and the Python tools being ported.
