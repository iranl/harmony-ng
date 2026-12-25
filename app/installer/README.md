# Harmony-NG Installer

A small desktop app that installs Harmony-NG on a Harmony Hub, one step per screen. It runs
`tools/install_hub.py --json` and shows what the script reports: the steps, the questions it asks
(as sheets), how the install ended, and a debug log of what it sends and what the Hub answers. Tauri 2 for the shell, Svelte 5 for the window, in the web
app's theme.

It also repairs a Hub with USB recovery (U-Boot-NG, the opt-in "Also install USB recovery" switch)
that no longer starts: "A Hub that no longer starts", then Repair, writes the release's Linux 6.18
system again over USB fastboot (a Hub Pro 2400: over the network), with no Python and no serial
cable. The Hub keeps its settings.

Each release ships it as one portable archive per system, with a Python of its own (see "Portable
archives" below). Run from a checkout, it uses the computer's Python (3.13 or newer, as the other
host tools).

## Layout

| Path                              | What it is                                                                                                                                                                                                                                                                                                     |
| --------------------------------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `src/`                            | The window: `App.svelte`, the screens and the debug log panel (`screens/`), the state of an install (`lib/install.svelte.ts`) and the backend as the window sees it (`lib/backend.ts`).                                                                                                                        |
| `src/lib/i18n/`                   | The installer's own texts in the eight languages, in `app/ui`'s format. Shared words (Cancel, Retry, Close) come from `app/ui`'s catalogue.                                                                                                                                                                    |
| `src-tauri/`                      | The Rust shell, crate `hng-installer` in the `app/` workspace.                                                                                                                                                                                                                                                 |
| `src-tauri/src/contract.rs`       | The events of `install_hub.py --json` and `install_remote.py --json` (contract version 1) and the answers to their prompts.                                                                                                                                                                                    |
| `src-tauri/src/runner.rs`         | Starts the script, reads its lines, writes answers, stops it. The `Installer` trait is the boundary: hng-core can take the script's place behind it.                                                                                                                                                           |
| `src-tauri/src/session.rs`        | The prompts waiting for an answer and the last 5,000 log lines, for Export log; never the value of a secret.                                                                                                                                                                                                   |
| `src-tauri/src/locate.rs`         | Finds `install_hub.py` where a bundle puts it (in the macOS app, beside the app, one folder up, beside a `.app` or an AppImage), `install_remote.py` in its bundle, and Python 3.13+, the bundle's `python/` first.                                                                                            |
| `src-tauri/src/recovery.rs`       | The repair of a Hub in USB recovery (U-Boot-NG in fastboot), in the app itself with hng-core's fastboot client: it finds the Hub on USB (or a Hub Pro 2400 on the network), writes the kernel and the root file system of the bundle's `kernel6/`, starts the Hub and reports with the events of the contract. |
| `src-tauri/src/recovery_texts.rs` | The repair's texts and their message keys; `src/lib/script-texts.test.ts` checks them against the catalogue as it checks the scripts' keys.                                                                                                                                                                    |
| `tests/fake_install_hub.py`       | A stand-in for the script that plays scenarios; it touches nothing.                                                                                                                                                                                                                                            |
| `tests/fake_diagnose.py`          | The same for `diagnose.py`, the diagnostics.                                                                                                                                                                                                                                                                   |
| `tests/fake_install_remote.py`    | The same for `install_remote.py`, with the helpers of `fake_install_hub.py`.                                                                                                                                                                                                                                   |

The window imports `app/ui`'s design tokens, components, icons and i18n through the `@ui` alias
(`vite.config.ts`, `tsconfig.app.json`), so it needs `app/ui`'s dependencies installed too.

## Build and test

```sh
npm ci --prefix ../ui && npm ci
npm run check && npm run lint && npm run i18n:check && npm test
npx tauri build --bundles app      # appimage on Linux, --no-bundle on Windows
```

Rust, from `app/`:

```sh
cargo test -p hng-installer
cargo clippy -p hng-installer --all-targets -- -D warnings
```

On Linux, Tauri needs `libwebkit2gtk-4.1-dev`, `libgtk-3-dev`, `librsvg2-dev` and
`libayatana-appindicator3-dev`.

## Portable archives

`.github/workflows/installer-app.yml` builds the app on each system and packs it with
`scripts/package_installer.py`; `release.yml` calls it with the release bundles and publishes the
archives. A draft pull request gets no macOS builds. Each archive holds one folder,
`harmony-ng-installer-v<version>-<system>/`:

| System        | Archive   | The app                         | Where the files are                          |
| ------------- | --------- | ------------------------------- | -------------------------------------------- |
| `windows-x64` | `.zip`    | `Harmony-NG-Installer.exe`      | beside it                                    |
| `macos-arm64` | `.zip`    | `Harmony-NG Installer.app`      | in the app, `Contents/Resources/harmony-ng/` |
| `macos-x64`   | `.zip`    | `Harmony-NG Installer.app`      | in the app, `Contents/Resources/harmony-ng/` |
| `linux-x64`   | `.tar.gz` | `Harmony-NG-Installer.AppImage` | beside it                                    |

The files are the Hub release bundle as it is (`tools/`, `bin/`, `www/`, `kernel6/`, `deploy_hub.py`…),
the remote release bundle as it is in `remote/` (`deploy_remote.py`, `bin/`, `tools/`…), so that
`tools/install_hub.py` and `remote/deploy_remote.py` run from it unchanged, and `python/`: CPython
from [python-build-standalone](https://github.com/astral-sh/python-build-standalone), pinned by
version and SHA-256 in the packaging script, without IDLE, Tk, pip, the headers and the test suite
(`python/SOURCE.txt` names the archive and the licences), and the programs a system may lack
(`COMPONENTS` in the packaging script, each in its folder with its licence and `SOURCE.txt`):
`7zip/` (7-Zip, which `tools/harmony_firmware.py` tries first for the icons) and, in the Windows
archive, `openssh/` (Win32-OpenSSH's `ssh`, `scp`, `ssh-keygen`), which the app puts at the end of
`PATH` for the script, so a system OpenSSH comes first. On macOS the files are inside the app
because Gatekeeper starts an app from a download in a random read-only copy of it (App
Translocation), without what lies beside it; the app is signed again ad hoc after they are added.
As the tools write into their bundle (icon archive, firmware downloads), the macOS app runs it from
a copy in `~/Library/Application Support/org.harmony-ng.installer/bundle/` (`src-tauri/src/bundle_copy.rs`,
one per bundle content). Both bundles carry a `PORTABLE` file: with it the tools keep their backups
in the per-user folder of `tools/backup_location.py`, not in the archive, which is often deleted with
the download.

Nothing is signed with a certificate: the Hub guide (`docs/FIRST_INSTALL_HUB.md`, "The installer
app") says how to open it the first time. Pull requests build the archives with the repository's
`tools/` and `remote/` in place of the release bundles (artifacts `installer-<system>`), and each
job unpacks its archive and starts the installers and the remote deploy with the bundled Python.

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
that lands while the script waits for an answer), `network_choice` (the Hubs on the network offered
at the method prompt), `ng_no_ssh` (a Harmony-NG Hub root does not log in to).

The start screen lists the Hubs `--discover` names: `FAKE_INSTALL_HUB_DISCOVERY` picks them, `none`
(the default), `ng`, `stock`, `several`, `no_version`, `bad_lines` (lines that are not `hub` events
first) or `hang` (never ends: the app stops it after 15 s).
`tests/recorded/` holds lines the real `install_hub.py --json` wrote, with no network and no Hub on
USB (for `lan-cancelled-in-root.jsonl`, a SIGINT while a sleeping stand-in replaced the root tool),
and `remote-stock-ok.jsonl`, which the real `install_remote.py --json` wrote with its tools, SSH and
USB faked as in `tests/test_install_remote.py`; the contract tests read them.

A remote runs the `install_remote.py` of the bundle of `install_hub.py` (`tools/`, else
`remote/tools/`). To walk through the remote screens, put both fakes in a folder of their own:

```sh
mkdir -p /tmp/fake-bundle/tools
ln -sf $PWD/tests/fake_install_hub.py /tmp/fake-bundle/tools/install_hub.py
ln -sf $PWD/tests/fake_install_remote.py /tmp/fake-bundle/tools/install_remote.py
ln -sf $PWD/tests/fake_diagnose.py /tmp/fake-bundle/tools/diagnose.py
HNG_INSTALL_HUB_SCRIPT=/tmp/fake-bundle/tools/install_hub.py FAKE_INSTALL_REMOTE_SCENARIO=ok \
  FAKE_INSTALL_HUB_DELAY=0.5 npx tauri dev
```

Remote scenarios: `ok` (a stock remote: the firmware question, then the switch to Linux 6.18), `unpaired` (the same, not paired with a Hub),
`update` (a remote on 6.18), `no_answer` (its USB network does not answer: the restart hint),
`driver` (Windows without the USB network driver), `kernel6_fail`, `interrupted`, `slow_backup` (a slow USB link and a
backup that goes on until it is skipped). `FAKE_INSTALL_REMOTE_HUB=1`
makes `--usb-state` say a Hub is on USB, for the cable screen's "Unplug the Hub".

## Icon

The Harmony-NG mark is alexdelprete's, from
[ha-harmony-ng](https://github.com/Harmony-NG/ha-harmony-ng/tree/main/custom_components/harmony_ng/brand)
(MIT): `src-tauri/icons/` is generated from its `icon@2x.png` with `tauri icon`, and
`src/assets/mark.png` and `mark-dark.png` are its `icon.png` and `dark_icon.png`.
