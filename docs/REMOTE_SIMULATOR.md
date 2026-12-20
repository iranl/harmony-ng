# Harmony-NG Simulator

Project brief for the standalone device and remote simulator. The proposed interface below is a design contract. See the [simulator operator guide](../tools/remote_simulator/README.md) for the working subset, offline build, stdio server, tests and fidelity limits, and the [high-speed UI iteration loop](FIRMWARE_UI_ITERATION_LOOP.md) for `iterate.mjs`, strict theme caching, `fixture-theatre.json`, and live hot-swap.

## The experience to deliver

A developer changes the remote firmware, opens an Elite or Ultimate on their computer, picks up the simulated remote, starts Apple TV, swipes to the number pad and changes the input on a virtual receiver. The on-screen controls look and behave like the build being tested. An agent can perform the same sequence over MCP, freeze it halfway through the transition, inspect pixels and state, then replay it on another model. A failing interaction becomes a small, reproducible test.

Three users share a runtime.

- A designer inspects a full remote at plausible viewing size, checks names and command density, and compares two builds without flashing hardware.
- A firmware engineer follows a key from press through RF request, Hub acknowledgement, equipment change and visible feedback. They can reproduce a missing release, stalled sync or wake race.
- An agent or CI job runs the same scenario headlessly with a deterministic clock, checks a screenshot and the emitted events, and reports what changed.

## Boundaries

1. Run fully offline after the build. Start with synthetic fixtures. Give this project its own executable, work area and MCP namespace. Treat every session as a simulated home.
2. Never discover, enroll, address, wake, control, pair, update, flash or reset real hardware. Do not link production Hub clients, discover USB, open serial or RF devices, use SSH, issue real IR, CEC, Bluetooth or network commands, or read the user's MCP credentials. Reset, power, OTA and pairing actions change in-memory state only. Fail closed on missing mocks.
3. Compile the production C renderer, hit testing, scrolling, input recognizers and compositor. Keep the shell, simulation timeline and scenario controls outside the LCD. Do not duplicate firmware layouts, gesture thresholds or drawing logic in a second language.
4. Keep the production firmware, app setup paths and the app's other tools independent. Source-level seams should be narrow, separately reviewed and tested against production defaults. Ship no simulator dependencies in the remote image. No release or device operation is part of this project.
5. Identify fidelity for each subsystem as firmware, modeled, scripted, or unavailable. Software tests cannot certify LCD ghosting, glare, frame pacing on ARM, signal quality, battery life, haptic strength, touch-controller noise or real equipment compatibility. Expose those limits in the UI and in MCP results.

## Starting points in this repository

| Area | Reuse and verify |
| --- | --- |
| Screen | `tools/remote_render/build.sh`, `render_state.c`, `remote_render_wasm.c` and `web/remote_preview.js` build the host renderer and WASM screen preview. The existing renderer sets up a frame. Keep it usable independently. |
| Device | `payload/source/remote/remote_main.c`, `remote_input.c`, `remote_nav.c`, `remote_ui*.c`, `remote_transition.c`, `remote_present.c` and `remote_power.c` define the actual state machine, input, presentation and power behavior. |
| Themes | `remote/themes`, `tools/remote_render/build_theme.py` and `build/vendor/theme-sources` provide reproducible assets. Record asset hashes, include licenses, and exercise missing-asset fallbacks. Use a user-supplied stock asset pack locally only if permitted. |
| Hardware and RF | Inspect `tests/mock_hardware/mock_hardware.c`, `mock_controller.py`, `mock_rf_router.py`, `payload/source/rf_proto.h` and the remote RF decoders. `tests/test_co_simulation.py` exercises the mock Hub without a remote process. Verify the router against current framing before claiming co-simulation. |
| MCP | The adapter in `tools/remote_simulator/src/main.rs` uses Rust and rmcp, and `tools/remote_simulator/test.mjs` holds the wire tests. It has no live tools, configuration or discovery. |
| Device shell | The shells are drawn in CSS, without product pictures. Check their button maps against `linux_to_harmony_rf_key()` in `remote_input.c` and a real remote. Confirm asset rights before adding a picture. |
| Regression tests | Start with `tests/test_remote_mock_ui.c`, `test_remote_key_wake.c`, `test_remote_settings_screens.c`, `test_remote_render_select.sh` and the remote sections of `tests/suite.d`. |

## Architecture and fidelity

- Own a simulator package under `tools/remote_simulator/` or an equivalent isolated directory. Prefer a small native headless runner with a documented, versioned command protocol. Keep the Rust stdio MCP adapter thin. The visual client and MCP must use the same command, state and capture interfaces. A WASM build is useful for a portable interactive shell. Prove parity before supporting two execution paths.
- Build from a selectable local firmware checkout. Record commit, dirty source digest, exact compiler, flags, model, fixture, theme assets and simulator versions. Never silently use an older renderer. A workspace with an uncommitted UI edit must be previewable. Pin a build for an existing session. Make rebuild and reload explicit.
- Isolate firmware globals by process or WASM instance. Avoid shell evaluation and global singleton state shared by separate simulated homes. Allow an agent to create an isolated session or attach to the exact simulation visible to a person. Use an opaque session ID, a single ordered event queue and a monotonic revision. Reject stale writes. Closing a client must release held keys and contacts and reclaim resources it owns.
- Inject monotonic time, boot time, wall time, refreshes, battery, dock, motion, file store and RF at the platform boundary. All deadlines, holds, confirmation windows, display flips and simulated packet delivery must use the same timeline. Include a paused/manual clock for tests and a real-time mode for people. A repeated seed plus event trace must reproduce pixels and emitted commands without sleeps.
- Capture the last **presented** RGB565 framebuffer. Preserve native 240 by 320 portrait pixels, true color conversion and clipping. Distinguish requested, rendered and presented frames. Capture raw LCD pixels and the visible result after blanking/backlight separately. Show transitions frame by frame without exporting video. Model a one-page fallback, normal paced flipping, failed pan, clean wake and panel powerdown. Do not infer real frame rates from desktop timing.

## Interaction requirements

| Surface | Acceptance behavior |
| --- | --- |
| Models | Elite and Ultimate first, including correct key placement and the capacitive regions outside the LCD. Add Ultimate Home and other model profiles using verified maps. Screenless remotes expose buttons and events without a fabricated LCD. Label unverified profile details. |
| Viewing | Full handset, native pixels, fit, and magnified inspection. Preserve the 3:4 panel aspect ratio. Include optional bezel reflections and viewing-distance presets outside the raw capture. Provide physical-size calibration if describing a mode as life-size. |
| Input | Mouse and touch down, drag, up, cancel, swipe path with timestamps, stationary long press, key down/up, chords, repeat, keyboard control and rotary or rocker input where supported. Use firmware coordinate transforms and capability checks. Losing focus or disconnecting cannot leave a command held. |
| Navigation | Activities, active activity, device browser, grouped commands, number pad, favorites, gesture pad, menu, settings, Help, link status, pairing, sleep timer, charging, sync, OTA, normal wake and failure states. Support tap confirmation, physical navigation, large fonts, RTL and long names. |
| Inspection | Show model, build, active view, selected item, pressed target, scroll offset, transition progress, last event, simulated time, RF trace, Hub state and equipment state. Allow stepping to the next input or frame. A/B mode runs the same trace against two isolated builds. |
| Equipment | At minimum model a display, AVR and media player. Track power, inputs, volume, mute and transport independently. Distinguish toggle from discrete commands, startup delays, missed commands, unknown starting input and manual input changes. Preserve uncertainty until real simulated feedback is delivered. |
| Faults | Inject latency, lost ACK, duplicate or reordered reply, disconnected Hub, stale activity report, partial config, missing icon, idle timeout during touch, low charge and interrupted wake. A scripted response and a real daemon response must be distinguishable. |

## MCP is a first-class deliverable

Use an independent local stdio server proposed as `hng-sim-mcp` with tools prefixed `hng_sim_`. No dependency on a running GUI, enrolled Hub or remote. Support the repository's 2025-11-25 client handshake and test the SDK's other supported revisions explicitly. Follow [MCP lifecycle](https://modelcontextprotocol.io/specification/2025-11-25/basic/lifecycle), [stdio transport](https://modelcontextprotocol.io/specification/2025-11-25/basic/transports) and [tools and results](https://modelcontextprotocol.io/specification/2025-11-25/server/tools). Send only protocol messages to stdout. Keep diagnostics on stderr and separate firmware logging from both.

### Minimum MCP contract

All session methods take `session_id`. Mutations accept an optional `expected_revision`. Tool names and JSON shapes are proposed so an agent can start with a concrete test. Pin the accepted schema in fixtures before shipping.

| Tool | Arguments beyond session ID | Required result |
| --- | --- | --- |
| `hng_sim_catalog` | None, session optional | Available builds, models, controls, assets, fixtures, capabilities and fidelity limits |
| `hng_sim_start` | `build_id, model, fixture, seed, clock_mode, options` | New session, revision, hashes, capabilities, initial view |
| `hng_sim_sessions` | None | Local simulator sessions and attachment policy, no live devices |
| `hng_sim_state` | Optional fields | Current display, activity, input, Hub, equipment, clock, revision, pending events |
| `hng_sim_input` | One event or bounded ordered sequence | Accepted events and timings, hit targets, emitted commands, resulting revision |
| `hng_sim_advance` | Exactly one of `ms`, `frames`, `until`, with budget | Elapsed time, presentation count, predicate result and reason for stopping |
| `hng_sim_capture` | `surface` = lcd, visible or handset, optional scale | Native PNG as MCP image, dimensions, color mode, frame index, SHA-256 and trace position |
| `hng_sim_inject` | Named simulated Hub, equipment, power or fault event | Accepted change, delivery time, resulting state and evidence |
| `hng_sim_events` | Cursor, kinds, limit | Bounded event log with next cursor, dropped count and correlated event IDs |
| `hng_sim_reset` | Optional known fixture and seed | Clean state, released inputs and new revision |
| `hng_sim_close` | None | Termination and resource count. Repeated close is safe. |
| `hng_sim_replay`, `hng_sim_compare` | Stored scenario IDs, approved build IDs, checkpoint list | Frame hashes, state and event differences, changed pixel rectangles and diagnostic artifacts |

Use typed schemas with units and coordinate spaces. A tap at native `x=120,y=64` and a physical key named `Devices` are different events. A high-level swipe expands to real down, samples and up. Report the expansion. Prefer one atomic sequence for frame-sensitive input. A capture never advances the clock. Explicitly define whether an advance to idle excludes periodic housekeeping and the timeout to prevent unbounded loops.

Return machine-readable results with a short text summary and `simulated: true`. Identify unavailable capabilities and invalid arguments clearly. Stable application errors should cover missing sessions, stale revisions, unsupported controls, invalid coordinates, exceeded budgets, unavailable assets, missing builds, trace mismatch and disallowed actions. Keep unknown-method and schema errors distinct from a tool execution failure.

Restrict fixtures and builds to an explicit local catalog. Do not accept free-form shell commands, arbitrary file paths, URLs, arbitrary code, host credentials or device addresses. Bound event counts, capture size, storage, simulated duration and worker concurrency. Sanitize user labels as data. Default to an ephemeral store. Any optional local config import must strip network identity, addresses, keys, tokens and secrets before storage or export. Provide example client configuration without editing the owner's global MCP config.

## First executable acceptance trace

Start an Elite session with a fixed clock, the five-activity fixture, Large text and a connected virtual Hub. The fixture contains Apple TV, Shield TV, DVR, Sonos Lounge and DAB Radio. Include a Denon AVR-X1800H example and a second receiver with many more commands than fit on one screen.

1. Capture the initial LCD. Match the same firmware renderer byte-for-byte at a static frame. Record build and asset identity.
2. Tap the first activity with confirmation enabled. Check that the first tap highlights its own row and sends no start. Confirm and verify one start. Deliver the modeled Hub response, then assert the activity and expected virtual equipment state.
3. Swipe from commands to the number pad. Advance one frame at a time. Capture an intermediate image and interrupt it with Back. Verify that the new motion begins from the displayed pixels. Repeat with page flipping disabled.
4. Open Devices, select the receiver, scroll past a heading and tap a long command. Assert the exact device and command identity on the mock transport. A tap on a heading or a drag must emit nothing.
5. Let the screen fade to sleep. Touch during fade and verify that no equipment command leaks through. Wake on a key, confirm the first complete frame precedes visible light, and inspect the event trace.
6. Replay the same scenario twice with the same seed. Compare canonical raw frame hashes, event order and normalized state. Repeat on Ultimate with its own key mapping. Change the actual model when comparing model-specific behaviors.
7. Close the session. Confirm no held keys, orphaned workers, host file mutations or outbound traffic. Prove two sessions cannot contaminate one another.

## Milestones and definition of done

**M1 — A real screen that an agent can operate.** Build offline from a clean checkout. Provide one documented command for headless use, one for a human-visible shell, and a local MCP config example. An MCP test process must discover the catalog, start a session, capture the initial screen, deliver an actual tap and swipe, advance deterministic time, capture changed pixels and close. Verify GUI and MCP observe the same instance. Ship a scripted Hub initially and label it.

**M2 — Hardware behavior and equipment.** Add verified model maps, gestures, held keys, wake and power, multi-page and failed flips, RF packet tracing, the receiver and equipment model, error cases and the acceptance trace above. Implement the agreed inventory of MCP tools with automated schema and error tests.

**M3 — Comparison and reproducibility.** Add a deterministic trace format, side-by-side build comparison, pixel diffs and CI reports. Cover all shipped themes, text sizes, home layouts and languages with a representative pairwise matrix. Include long mixed-script labels, empty pages, corrupt assets and malformed input. Rebuild from a second checkout without modifying either firmware tree.

**M4 — Hub integration.** Run a real dry-run Hub daemon and a remote worker behind the mock hardware and virtual RF route in a sealed local environment. Keep the deterministic scripted backend for unit tests. Exercise actual exchanges and document remaining modeled boundaries. Separate mock firmware parity from physical validation.

Every milestone includes checked-in sources, reproducible commands, fixture licenses and provenance, automated tests, a short operator guide, and an honest validation report listing OS, compiler, source and asset digests, observed outcomes, limitations and unfinished items. Start on Windows with a Linux headless path. Document any local prerequisites and avoid requiring the simulator to be installed on a remote.
