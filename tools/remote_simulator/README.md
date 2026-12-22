# Harmony-NG remote simulator

Local firmware lab for the [simulator brief](../../docs/REMOTE_SIMULATOR.md). Works on synthetic homes. There is no discovery, enrollment, USB, serial, pairing, SSH, Hub client or device configuration in the interactive service. Use only trusted local source trees and build outputs. Treat the printed URL and attachment ID as private local capabilities. Closing the server discards the homes.

## Build and run

From this directory, use Node 24 or newer, Git, tar and Docker with Linux containers and the local image `emscripten/emsdk:6.0.13`. The stdio adapter also needs a recent Rust toolchain with Cargo.lock dependencies cached. No npm install is required to run the simulator. On Windows the Rust MSVC toolchain needs the C++ build tools. The same commands work in a Linux shell with `./target/debug/hng-sim-mcp` as the executable.

```sh
node build.mjs ../.. m2 HEAD
cargo build --offline --locked
```

Run these once per fresh checkout. Use `node build.mjs ../.. m2` to include uncommitted firmware changes. Each ID under ignored `builds/` is immutable after success. For another trusted checkout including uncommitted changes use `node build.mjs "/path/to/checkout" candidate`. Append a Git revision to build from its archive instead. Only the simulator output tree receives files. The Docker build disables networking, mounts the selected inputs read-only, compiles the native CLI reference and packages the installed themes from vendored sources. Archive snapshots stay in the ignored build directory. Restart the service after building, then select the new ID. A firmware API change may require an adapter change. A failed build has no manifest and is never silently substituted.

| Task | Command from this directory |
| --- | --- |
| Open the lab | `node server.mjs m2` then follow the printed loopback URL including its fragment |
| Start a private stdio server | `cargo run --offline --locked --quiet` |
| Share the visible runtime | Run `target/debug/hng-sim-mcp --attach INSTANCE_UUID` with the ID printed by the lab |
| Headless acceptance | `node test.mjs` |
| Physical OK confirmation regression | `node test-ok-confirmation.mjs ok-review ok-power` (prepare builds as described below) |
| Fast UI build → hit-test → contact sheet | `node iterate.mjs [build_id] [--out DIR] [--no-hotswap]` |
| All 10 review accelerators & agent inbox test | `node test-improvements.mjs m2 --out DIR` |
| Hit bounds, overlaps, contrast & dryTap audit | `node checks.mjs m2 --out DIR` |
| Transition frame strip & ghosting check | `node transitions.mjs m2 swipe_left --out DIR` |
| Labelled matrix contact sheet | `node matrix.mjs m2 --preset all-themes --out DIR` |
| Inspect browser-submitted agent inbox | `node agent-inbox.mjs --latest` |
| Write evidence and compare to another built ID | `node test.mjs /path/to/evidence m2 candidate` |
| Browser and MCP integration | `node browser-test.mjs /path/to/evidence m2` |
| Sealed dry-run Hub exchange | `node cosim.mjs` |

See the [high-speed UI iteration loop guide](../../docs/FIRMWARE_UI_ITERATION_LOOP.md) for strict theme caching, `fixture-theatre.json`, non-secret `builds/server.json` hot-swap, and optional local handset photos (`SIM_PHOTO_DIR`).

Writing validation evidence needs `pngjs` to decode the independent CLI PNG. The browser test also needs `playwright` and a local Chrome installation (or set `SIM_BROWSER=msedge`). Use existing local modules via NODE_PATH. For a private MCP client use [the example](mcp.example.json) with the absolute path to your compiled executable. For shared access replace its empty args with `["--attach","INSTANCE_UUID"]`. No global config is needed.

### Physical OK confirmation regression

Build the current worktree using a fresh build ID, prepare
an isolated power-off fixture, and run the targeted regression:

    node build.mjs ../.. ok-review
    node prepare-ok-power-fixture.mjs ok-review ok-power
    node test-ok-confirmation.mjs ok-review ok-power

The fixture preparation preserves the original build and firmware,
adds a synthetic power-off confirmation rule for activity 1, and
records the modified asset digest. Use fresh build IDs.

The regression exercises KEY_ENTER and KEY_OK with Physical Button
Nav enabled and disabled. It checks activity and power-off
confirmation, held-key repeats, release suppression, and restoration
of normal RF Select behavior.

The complete run performs 64 checks. These targeted tests use the
local Runtime directly and require no Rust adapter, physical remote
or Hub. They do not replace the full MCP acceptance suite.

## Operate a handset

Theme choices come from the selected build. Firmware with the new picker offers Dark, Light, Colourful, Aurora, Dusk, Tide and Classic. In Settings → Display → Theme, open Colour to preview swatches. Changing the theme only affects the current session. The simulated remote never writes its preferences to a physical device or a Hub.

The first Elite opens with a real-time clock. Choose **New session** for Ultimate, a second build or another theme. Select a session by its short ID. Double-tap Apple TV, wait for the switch, then swipe left. Use Pause and + Frame to inspect each transition, or Settle to finish motion. Back and Escape call the screen navigation shortcut. The handset's curved arrow sends the physical Back RF code. A and D are aliases for the two capacitive regions, shown below the Elite LCD and above the Ultimate LCD. Drag up through Devices → Denon AVR-X1800H to reach inputs. **Compare builds** runs the fixed scenario in two fresh instances and shows both LCDs and differing pixels. Save LCD captures the raw displayed frame even while the panel is dark.

The shell and all attached MCP clients use one ordered queue. Start a private manual session with the following arguments to `hng_sim_start`.

```json
{"build_id":"m2","model":"Elite","fixture":"five","seed":20261217,"clock_mode":"manual","options":{"font":"large","confirm":true}}
```

For a visible session, call `hng_sim_sessions` and choose its full session_id. To freeze the clock call `hng_sim_inject` with `{"session_id":"…","change":{"clock_mode":"manual"}}`. The following sequence assumes a fresh manual session. Include its session_id in each call. An optional expected_revision guards writes.

| Tool suffix after hng_sim_ | Additional arguments |
| --- | --- |
| capture | `{"surface":"lcd"}` |
| input | `{"events":[{"type":"tap","x":120,"y":64},{"type":"tap","x":120,"y":64}]}` |
| advance | `{"ms":900}` |
| input | `{"events":{"type":"swipe","x":208,"y":150,"to_x":31,"to_y":150,"duration_ms":128}}` |
| advance | `{"frames":3}` |
| capture | `{"surface":"visible"}` |
| input | `{"events":{"type":"key","key":"Back"}}` |
| events | `{"cursor":0,"limit":128}` |
| replay | `{"scenario_id":"apple-v1"}` |
| compare | `{"scenario_id":"apple-v1","other_build_id":"m2","other_options":{"theme":"light"}}` |
| close | `{}` |

### Protocol v1

- Discover builds, key names, models, bounds and supported checkpoint names using catalog and tools/list. [schema.mjs](schema.mjs) defines the JSON schemas. [test.mjs](test.mjs) pins their digest and verifies the SDK wire shapes. The Rust rmcp process owns one Node worker or an attachment relay. Stdout carries protocol only. Firmware printf output is suppressed. Schema errors return invalid params, execution failures return a structured tool error.
- Coordinates are native portrait LCD pixels. Events can be down, move, up, cancel, tap, swipe, key, key_down or key_up. delay_ms precedes an event. A tap lasts 56 ms, a key tap is instantaneous, and swipes expand into timestamped samples. A call accepts at most 64 events, 256 expanded actions and 10 seconds of input time. One contact and overlapping keys are supported. Repeat follows the firmware's single held key. A focus loss or disconnection releases that client's inputs. An MCP disconnect disposes of homes created by that client. Browser-owned homes survive reloads.
- Advance accepts exactly one of ms, frames or until. One frame slot is 28 ms. A slot can have zero presentations and inputs can trigger immediate presentations. Idle excludes future timeouts and periodic housekeeping. Asleep waits for blanking. A call is bounded by 60 seconds, a session by 24 simulated hours, and a process by four persistent homes. The event ring retains 1,024 entries. Reset restarts the cursor and preserves revision ordering. Captures do not tick. The raw hash covers 153,600 little-endian bytes. The PNG hash covers the returned file. Visible applies the modeled light level.
- Set options.pages to false for copying and options.physical_nav to true for Physical Button Nav. Builds with paced copies keep tracking the finger in either presentation mode. Inject one change per call. Supported changes include connected, lose_ack, latency_ms, fail_pan, battery, docked, screen, miss_next, clock_mode and a receiver plus input. lose_ack suppresses switch completion. miss_next drops a modeled command. A receiver is 101 or 102. Set input to unknown to clear a known input. Fault fixtures use options.icons (missing or corrupt), or options.content (mixed, empty_commands or partial).
- The deterministic scenario apple-v1 always starts fresh from the selected configuration. It uses fixed events, independent of the current session position. No random faults currently consume the recorded seed. Compare returns raw hashes, a changed-pixel bounding rectangle, differing state fields, first differing event per checkpoint, and a 720×320 PNG with A, B and an orange change mask. Browser Compare displays the selected checkpoint.

## Boundaries and provenance

C firmware supplies the renderer, theme and font code, hit tests, recognizers, lists, transition compositor, key translation and outbound report encoding. The host supplies the event loop, touch delivery, clock, MEMFS, mock presentation and scripted replies. The only clock-paced path to the LCD copies the actual framebuffer handed to fb_present. Build identity includes source contents, adapter, generated data, WASM loader, compiler and flags. The loader checks asset and module digests before creating a home.

The five-activity JSON and CSS shells are synthetic project fixtures under the repository MIT license. Shell proportions are approximate. No product photographs, personal backup or stock asset pack are included. The generated data/themes/*/LICENSES.md files accompany their assets. Theme source pins live in build/vendor/theme-sources. Logos retain their owners' trademarks.

The separate [cosim test](cosim/run.py) runs the m2 remote worker, repository CC2544 mock router, Hub RF receive and dispatch threads, and host daemon in dry-run mode. The read-only container has loopback only, disposable tmpfs and no host devices. A Unix socket is passed directly to the RF worker. The supervisor polls the daemon for settled activity and asks its RF encoder to return that ID. The remote checks the reply before releasing modeled switch completion. This test is deliberately separate from the deterministic service.

### Coverage limits

Firmware with a blocking transition loop renders into a bounded queue using a private refresh clock. Host ticks present those frames and allow interruption. This models timing and interruption on that firmware. Revisions with a transition tick use it directly. Command grouping is available only on builds with device layout tables.

- `host.c` repeats the key rules of the main loop in `remote_main.c`, which opens devices and is not compiled here. A change to those rules needs the same change in both. Charging page, key hint, Help and Sleep Timer follow them but have no test. The pairing key combination is left out. The panel fades out over the 500 ms of current firmware on every build, and lights at once.
- Key positions and Ultimate Star/Home behavior are provisional. Back is a simulator shortcut outside the physical key map. Shell fit is approximate. Capture supports LCD and visible surfaces only.
- Equipment and switch timing are simplified. Input noise, panel behavior, ARM pacing, haptics and RF reliability require separate hardware validation. No physical results are inferred.
- On builds with the picker, display preferences and the day/night schedule are session-local. Hardware setup, reset, reboot and installation actions are unavailable. Some settings panels are browse-only. Help, pairing, charging, sync, sleep timer and OTA do not implement full workflows. No RF retry or out-of-order reply model, arbitrary trace import, persistent scenario store or full remote receive loop is present.
- Additional hardware profiles, broader fault and language assertions, and multi-command daemon integration remain open. The sealed test covers one activity and one slot. Its router assumes complete reports on its stream sockets.
