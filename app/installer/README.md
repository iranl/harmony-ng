# Harmony-NG Installer

A small desktop app that installs Harmony-NG on a Harmony Hub, one step per screen. It runs
`tools/install_hub.py --json` and shows what the script reports: the steps, the questions it asks
(as sheets), how the install ended, and a debug log of what it sends and what the Hub answers. Tauri 2 for the shell, Svelte 5 for the window, in the web
app's theme.

Not part of the release yet: the next step packages it with the release bundle and a Python of its
own. Until then it uses the computer's Python (3.13 or newer, as the other host tools).

## Layout

| Path                        | What it is                                                                                                                                                                              |
| --------------------------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `src/`                      | The window: `App.svelte`, the screens and the debug log panel (`screens/`), the state of an install (`lib/install.svelte.ts`) and the backend as the window sees it (`lib/backend.ts`). |
| `src/lib/i18n/`             | The installer's own texts in the eight languages, in `app/ui`'s format. Shared words (Cancel, Retry, Close) come from `app/ui`'s catalogue.                                             |
| `src-tauri/`                | The Rust shell, crate `hng-installer` in the `app/` workspace.                                                                                                                          |
| `src-tauri/src/contract.rs` | The events of `install_hub.py --json` (contract version 1) and the answers to its prompts.                                                                                              |
| `src-tauri/src/runner.rs`   | Starts the script, reads its lines, writes answers, stops it. The `Installer` trait is the boundary: hng-core can take the script's place behind it.                                    |
| `src-tauri/src/session.rs`  | The prompts waiting for an answer and the last 5,000 log lines, for Export log; never the value of a secret.                                                                            |
| `src-tauri/src/locate.rs`   | Finds `install_hub.py` where a bundle puts it (beside the app, one folder up, beside a macOS `.app` or an AppImage) and a Python 3.13 or newer.                                         |
| `src-tauri/src/remote.rs`   | Opens the remote tools (`setup_remote.py`, `install_remote_kernel6.py`, `deploy_remote.py`) in a terminal window of the system, or gives the commands to run.                           |
| `src-tauri/Info.plist`      | Merged into the macOS app: why it asks to control Terminal (for `remote.rs`).                                                                                                           |
| `tests/fake_install_hub.py` | A stand-in for the script that plays scenarios; it touches nothing.                                                                                                                     |

The window imports `app/ui`'s design tokens, components, icons and i18n through the `@ui` alias
(`vite.config.ts`, `tsconfig.app.json`), so it needs `app/ui`'s dependencies installed too.

## Build and test

```sh
npm ci --prefix ../ui && npm ci
npm run check && npm run lint && npm run i18n:check && npm test
npx tauri build --bundles app      # deb,appimage on Linux, nsis on Windows
```

Rust, from `app/`:

```sh
cargo test -p hng-installer
cargo clippy -p hng-installer --all-targets -- -D warnings
```

On Linux, Tauri needs `libwebkit2gtk-4.1-dev`, `libgtk-3-dev`, `librsvg2-dev` and
`libayatana-appindicator3-dev`.

## Trying it without a Hub

`HNG_INSTALL_HUB_SCRIPT` replaces the script the app looks for. With the fake script, every
scenario can be walked through without touching a Hub:

```sh
HNG_INSTALL_HUB_SCRIPT=$PWD/tests/fake_install_hub.py FAKE_INSTALL_HUB_SCENARIO=fail_root \
  FAKE_INSTALL_HUB_DELAY=0.5 npx tauri dev
```

Scenarios: `ok`, `fail_root`, `cancel_wifi`, `resume`, `invalid_line`, `unknown_version`,
`no_result`, `hang`, `kernel6_required`, `tool_confirm`, `fallback_wifi`, `no_ssh_client`,
`interrupted` (ends with its own `cancelled` result on SIGINT), `deaf` (ignores SIGINT),
`bad_line_in_deploy`, `deaf_bad_line` (a refused line from a script that ignores SIGINT), `kernel6_slow_stop` and
`deploy_slow_stop` (a stopped tool that takes a while to end its step), `prompt_misses_sigint` (a SIGINT
that lands while the script waits for an answer).
`tests/recorded/` holds lines the real `install_hub.py --json` wrote, with no network and no Hub on
USB (for `lan-cancelled-in-root.jsonl`, a SIGINT while a sleeping stand-in replaced the root tool);
the contract tests read them.

## Icon

The Harmony-NG mark is alexdelprete's, from
[ha-harmony-ng](https://github.com/Harmony-NG/ha-harmony-ng/tree/main/custom_components/harmony_ng/brand)
(MIT): `src-tauri/icons/` is generated from its `icon@2x.png` with `tauri icon`, and
`src/assets/mark.png` and `mark-dark.png` are its `icon.png` and `dark_icon.png`.
