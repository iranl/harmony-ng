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
