# Harmony-NG app tools (`hng-core` and `hng`)

Rust workspace for the device tools of the Harmony-NG app: the library
`hng-core` and the command-line tool `hng`. It is milestone M0 of
[`docs/APP_TOOLS_DESIGN.md`](../docs/APP_TOOLS_DESIGN.md): the workspace, the
error and output contract, and the command-line skeleton are in place, with
the SSH client; the other device modules are empty stubs until their port from
the Python tools.

## Crates

| Path | Crate | What it is |
|---|---|---|
| `core/` | `hng-core` (lib `hng_core`) | Shared library: stable errors and exit codes, plain-text/JSON output, version information, secrets, the SSH client (`ssh`) and the step engine (`steps`: journal, resume, rollback, dry run, events, redaction; contract in [`docs/APP_TOOLS_CONTRACTS.md`](../docs/APP_TOOLS_CONTRACTS.md)), release download and verification (`release`). The frames of the USB HID protocol (`usb::frame`) and Hub discovery (`hub::discover`). Stub modules for the rest of `usb` and `hub`, and for `remote` and `stock_fw`. |
| `cli/` | `hng` | Command-line front end. |
| `installer/src-tauri/` | `hng-installer` | The graphical Hub installer's Tauri shell ([`installer/README.md`](installer/README.md)). Not a default member: it needs the system WebView libraries, so `cargo build`, `test` and `clippy` here leave it out; build it with `-p hng-installer`. |

The web UI (`app/ui`) is built separately, and the desktop and mobile shell
will come later; apart from the installer, this workspace contains the library
and the CLI.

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

`hng hub status` parses its options but is not implemented yet: it exits with
code 3 and says so. With `--json` the error is one JSON object on stderr:

```json
{"kind":"not_implemented","message":"hub status over USB","exit_code":3}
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
| 4 | I/O failure |
| 5 | Output serialization failure |
| 6 | No Hub found (reserved for M1) |
| 7 | No permission on the USB device (reserved for M1) |
| 8 | Device busy (step engine: another run holds the device; USB in M1) |
| 9 | Precondition failed (step engine) |
| 10 | Verification failed (step engine; a release that does not pass its check) |
| 11 | Interrupted, can resume (step engine) |
| 14 | The device refused (SSH: the device refused the key) |
| 16 | SSH host key changed or unknown |
| 17 | Cancelled by the user at a prompt (step engine) |
| 101 | Internal error (panic) |

Code 1 is deliberately unused so that a missing feature and a bad invocation
stay distinguishable.

Codes 6 and 7 are reserved for the USB transport of M1, and 12 to 15 are
agreed for the device steps (`docs/APP_TOOLS_CONTRACTS.md`, section 7.4),
added with them; codes 8 to 11 and 17 come from the step engine of
`hng-core`, 8 also from the USB transport later, and 16 from the SSH host key
check. These are documented in `core/src/error.rs`;
`hng` returns them once its device commands land, except 10, which
`hng release verify` returns. Code 101 is a panic: a bug
in `hng`, never a device or an argument result, and not part of the JSON error
contract.

## CI

`../.github/workflows/app-rust.yml` runs formatting, clippy, tests and the release
build of `hng` on Linux, macOS and Windows when the workspace changes, checks
the workspace against the declared MSRV (1.89) with `cargo check --locked`, and
uploads the binary as an artifact. An `hng-core-v*` tag runs the same checks,
then publishes a release of the library:
[`docs/APP_RELEASES.md`](../docs/APP_RELEASES.md).

See [`docs/APP_TOOLS_DESIGN.md`](../docs/APP_TOOLS_DESIGN.md) for the
architecture, the milestones M0 to M5 and the Python tools being ported.
