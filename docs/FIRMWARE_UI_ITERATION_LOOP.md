# High-Speed Firmware UI Iteration Loop

Harmony-NG ships an offline, pixel-accurate **build → render → hit-test → live hot-swap** loop for the touchscreen remote firmware (`payload/source/remote/*.c`, `240×320` RGB565 portrait LCD). Developers and AI agents can change real C firmware drawing code, compile it into an isolated WebAssembly bundle with strict theme caching, verify screens and real touch hit-tests, and hot-swap a live browser tab — without flashing hardware, touching a Hub, or rebuilding unchanged theme packs.

---

## Which tool should I use?

| Tool | Location | Best for | Speed / Scope |
| --- | --- | --- | --- |
| **`iterate.mjs`** | `tools/remote_simulator/iterate.mjs` | **Default loop for UI work.** One command compiles C firmware (reusing cached themes when `themes_source` matches), runs Theatre Hub scenarios, asserts real Hero device-row touch hit-testing, exports `2×` PNGs + `contact_sheet.png` + `report.json` pixel diffs, and **hot-swaps any live browser session**. | ~20 s cold Docker build (0 s when reusing a build ID), 9 screens + diffs |
| **`server.mjs`** | `tools/remote_simulator/server.mjs` | **Interactive browser lab.** Click physical/capacitive buttons and touch the `240×320` LCD in CSS Elite/Ultimate shells (or optional local photos via `SIM_PHOTO_DIR`), switch fixtures (`five` / `theatre`) and themes, pause/step frames, and compare builds side-by-side. | Real-time (`28 ms` frame slots, `32 ms` browser poll) |
| **`hng-sim-mcp`** | `tools/remote_simulator/src/main.rs` | **Interactive MCP agent control.** Deterministic manual clock, frame-by-frame transition inspection, fault injection (`lose_ack`, `fail_pan`, `miss_next`, `battery`, `latency_ms`), RF report inspection, and A/B orange pixel diff panels (`hng_sim_compare`). | Private stdio worker or `--attach <INSTANCE_UUID>` |
| **`remote_render`** | `tools/remote_render/build.sh` | **Single-frame static CLI, SVG rasterizer & `.faa` font builder.** Quick static renders, keyword contact sheets, and theme asset compilation (`build_theme.py`). | ~1–2 s native build, no event loop or touch state |

For physical-hardware safety rules see [`.agents/rules/embedded_devices.md`](../.agents/rules/embedded_devices.md). For the underlying simulator contract and MCP schema see [`REMOTE_SIMULATOR.md`](REMOTE_SIMULATOR.md) and [`tools/remote_simulator/README.md`](../tools/remote_simulator/README.md).

---

## How it works

- **Real C firmware, zero duplicate UI logic.** `build.sh` compiles `payload/source/remote/*.c` directly with Emscripten (`emscripten/emsdk:6.0.13`) into an isolated `SINGLE_FILE=1` WASM module. Each session gets its own MEMFS and memory space.
- **Strict theme caching.** `build.mjs` hashes `remote/themes` and `build/vendor/theme-sources` into `themes_source`. Whenever a completed build in `builds/` has the exact same `themes_source` hash, `build.mjs` mounts that `data/themes` directory read-only and skips `build_theme.py` (`USE_THEME_CACHE=1`).
- **Immutable build snapshots.** Once written, `builds/<id>/manifest.json` pins digests of `source`, `adapter`, `themes_source`, `assets`, and `firmware`. Both `server.mjs` and `hng-sim-mcp` verify those hashes before launching a session.
- **Non-secret live hot-swap.** `server.mjs` writes only `{ port, instance, pid }` (mode `0o600` on POSIX — **never** the browser auth token) to gitignored `builds/server.json`. Whenever `iterate.mjs` finishes a build, it connects to the local IPC pipe, calls `hng_sim_reset` with the new `build_id`, replays the running activity, and swaps the LCD in-place.

---

## Prerequisites

- **Node.js 24+** (uses built-in `node:http`, `node:net`, `node:zlib` — no `npm install` needed to run the simulator or `iterate.mjs`).
- **Docker** with Linux containers and the local image `emscripten/emsdk:6.0.13`.
- **Git** and **tar** (for `build.mjs`).
- Optional: **Rust toolchain** (offline cached `Cargo.lock`) only if rebuilding `target/debug/hng-sim-mcp`.
- No physical Hub, remote, USB device, SSH key, or internet access is required after the Docker image and `build/vendor/theme-sources` are present.

---

## Workflows

### 1. Live browser lab + `iterate.mjs`

Start the persistent simulator once:

```sh
cd tools/remote_simulator
SIM_PORT=55090 node server.mjs m2
```

Open the exact printed loopback URL (`http://127.0.0.1:55090/#<TOKEN>`). Optional: set `SIM_PHOTO_DIR=/path/to/dir` containing `harmony-elite.png` and `harmony-ultimate.png` to use calibrated photo shells instead of the built-in CSS shells. Keep `127.0.0.1` and the `#<TOKEN>` fragment intact, because `server.mjs` rejects `localhost` and missing tokens with HTTP 403.

After editing `payload/source/remote/*.c`, run:

```sh
node iterate.mjs --out <OUT_DIR>
```

Every run builds `ui-01`, `ui-02`, ..., writes `2×` PNGs (`480×640`), raw `.rgb565` dumps, `contact_sheet.png`, and `report.json` (with `diff_vs_prev` pixel counts and real Hero device-row tap hit-tests), and **hot-swaps the open browser tab automatically** without restarting `server.mjs`.

### 2. Reference options

| Option / Env | Default | Behavior |
| --- | --- | --- |
| `[build_id]` | Auto-increment `ui-01`, `ui-02`, ... | Build snapshot name under `tools/remote_simulator/builds/<id>/`. Reuses immutable snapshot if `manifest.json` exists. |
| `--out <DIR>` | `$HNG_SIM_OUT` or `<tmpdir>/hng-sim-loop` | Output directory receiving `<build_id>/01..09.png`, `.rgb565`, `contact_sheet.png`, and `report.json`. |
| `--attach <UUID>` | `builds/server.json` `instance` | Override the target IPC instance UUID for live hot-swap. |
| `--no-hotswap` | Off (hot-swap enabled) | Skip connecting to `builds/server.json` (useful in CI or batch runs). |
| `SIM_PORT` | `0` (ephemeral loopback port) | TCP port for `server.mjs`. |
| `SIM_PHOTO_DIR` | Unset (CSS shells) | Optional local directory containing `harmony-elite.png` and `harmony-ultimate.png`. |

### 3. Built-in fixtures

- **`five`** (`fixture.json`): The classic five-activity acceptance fixture (`Apple TV`, `Shield TV`, `DVR`, `Sonos Lounge`, `DAB Radio`) used by `test.mjs` and `apple-v1`.
- **`theatre`** (`fixture-theatre.json`): Real-world theatre layout exercising Hero mode (0 `screen_buttons`), 4-device overflow, and custom `screen_buttons` (`width` `0`/`1`/`2`):
  - Activity `"2"` — `Watch Apple TV` (3 devices: `BenQ Projector`, `Apple TV (network)`, `Receiver`, 0 `screen_buttons`)
  - Activity `"9"` — `Cinema 4-Device` (4 devices, 0 `screen_buttons`)
  - Activity `"4"` — `Custom Controls` (3 devices, 9 explicit `screen_buttons`)

### 4. Verification gates

Before committing simulator or remote UI changes, run from `tools/remote_simulator/`:

```sh
node test.mjs
node test-improvements.mjs m2 --out <OUT_DIR>
node checks.mjs m2 --out <OUT_DIR>
node transitions.mjs m2 swipe_left --out <OUT_DIR>
node matrix.mjs m2 --preset all-themes --out <OUT_DIR>
node iterate.mjs --no-hotswap --out <OUT_DIR>
node agent-inbox.mjs --latest
```

### Rapid Screen-to-Agent Submission Loop

1. Optional: **`Alt+Drag`** (or `Shift+Drag`) on the LCD to draw a callout box around an area of interest.
2. Optional: press **`Shift+S`** to open the inline note bar and type feedback.
3. Press **`S`** (**Send to Agent**) to write native `240×320`, `2×` `480×640`, optional annotated PNG, `builds/agent_inbox/latest.png`, and `latest.md` (with build/state, RGB565 center pixel, overlapping firmware hit targets, and a reproducible `BookmarkV1` JSON block), copying a 1-line prompt snippet to the clipboard.
4. Or press **`Y`** (**Copy PNG**) to copy a crisp `2×` PNG directly to the clipboard.
5. Agents can inspect submissions using `node agent-inbox.mjs --pending`, `--latest`, `--watch`, `--ack <id|all>`, or `--clear`.

---

## Harmony `240×320` RGB565 pitfalls

1. **`fb_mix(from, to, amount)` takes `0..32`, NOT `0..100` or `0..255`.** Values `>= 32` clamp completely to `to` (`payload/source/remote/remote_fb.h`).
2. **Legacy palette macro names invert on `light` theme.** `RGB_WHITE` resolves to `g_theme.pal.text` (dark charcoal on `light`). Branch light vs dark using `(g_theme.pal.bg > 0x7FFF)`.
3. **Avoid tall shallow vertical gradients in RGB565.** Small deltas across `100+ px` create visible Mach-band stripes on dark themes.
4. **`.faa` bitmap fonts do not include `…` (`U+2026`).** Use ASCII `"..."` or `fb_fit_text_aa()` / `fb_split_text()`.
5. **Keep layout & hit-testing math single-sourced.** In `payload/source/remote/remote_ui_activity.c`, `draw_activity_card()` and `activity_card_device_at()` share `device_rows_y()` and `HERO_ROW_H`. `iterate.mjs` verifies all 3 Hero device rows with real taps on every run.
