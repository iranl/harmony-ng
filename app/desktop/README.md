# Native desktop view prototype

This standalone GPUI library lets maintainers try the desktop views with
fictional data. The default workspace, CLI and Hub web build stay independent.
The [app design](../../docs/APP_TOOLS_DESIGN.md) proposes a Tauri shell.
Adopting a native shell needs a separate project decision.

## Plugin library

Use a current stable Rust toolchain and the platform development libraries for
GPUI. The example needs a graphical session. Run from the repository root.

```sh
cargo run --manifest-path app/desktop/Cargo.toml --example plugin_library
cargo test --manifest-path app/desktop/Cargo.toml --all-targets
```

The **All plugins** view combines six offline catalog examples with a fictional
studio lamp, two-button keypad and older projector. **Installed** counts only
the three fixtures. Select a card to see its commands or buttons and setup
notes. **Hub usage** separates present disk and process RSS readings from
whole-Hub memory comparisons. All readings are invented. Catalog examples
never inherit the fixtures' numbers or claim to be available for installation.

Search by name, ID, version or command with Ctrl+F or /. Try “Apple TV” or
“PS3”. Switch between cards and a list, filter by role or use Escape to
return to the current search. Tab, Shift+Tab, Enter, Space and the scrolling
keys also work. The embedded illustrations load offline.

Append one argument to the run command.

| Argument | Expected result |
| --- | --- |
| (none) | 32 MB demo Hub |
| `-- --64` | 64 MB demo Hub with a different build and baseline |
| `-- --short` | 48 KiB unpacked plus 256 KiB reserve exceeds 240 KiB free by 64 KiB |
| `-- --stale` | Old measurements have no numeric claims |
| `-- --missing` | Current installed sizes remain visible without benchmarks |
| `-- --empty` | A confirmed empty inventory |
| `-- --unavailable` | No authorized inventory |

Hosts provide a fresh administrator snapshot, validated input registry and
independently selected package, build and [measured data](../core/PLUGIN_MEASUREMENTS.md).
Clear the view before switching Hubs or accounts and on disconnect or loss of
access. Re-evaluate with the current clock on display or refresh and clear
expired snapshots. A change in measured memory cannot predict an update's
RAM requirement. Existing release estimates alone cannot establish measured
coverage. No network transport, installer or Hub controls ship in this example.

## Connect another app

Try the Pebble guide in the same preview workspace.

```sh
cargo run --manifest-path app/desktop/Cargo.toml --example pebble
```

The guide explains how to install your own trusted watch app file using a
paired phone. It includes no download, installer or watch app. **Try demo**
runs on a watch with the app installed. The desktop example simulates the Hub
selection only. **Copy address** writes the fictional host and port to the
desktop clipboard after a second check.

The default demo Hub requires sign-in. Keep sign-in enabled. The phone
connection uses plain HTTP, so the guide never collects or sends credentials.
Try these independent fixture states by appending one argument to the command.

| Argument | What to check |
| --- | --- |
| `-- --open-hub` | Guidance for a fixture that already has sign-in off |
| `-- --unavailable` | File and offline steps still work without a verified Hub |
| `-- --changed` | A different unit at confirmation hides the address |
| `-- --changed-on-copy` | A different unit on the second check leaves the clipboard untouched |

A real host must implement `HubCheck`, confirm a single private IPv4 address
(or a single-label `.local` name resolving to it) on port 8089 and recheck
identity across the status read. Return no selection for unsupported Hubs or
lost access. Advance the generation and reset the view on a Hub, account or
connection change. No live adapter or background polling ships here.
