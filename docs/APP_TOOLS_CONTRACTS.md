# Harmony-NG app tools: contracts between the modules

Version 0.1, draft. The contracts that `hng-core`, the `hng` command-line tool and the desktop app's install wizard share, agreed before the M1 to M5 code lands (roadmap 5.17, `docs/APP_TOOLS_DESIGN.md` sections 4, 7 and 14). Split of the work: [discussion #360](https://github.com/iranl/harmony-ng/discussions/360#discussioncomment-20388337).

Two parts, written by the people who build them:

| Part | Sections | Written by |
|---|---|---|
| The step engine, the journal, the events and the redaction | 1 to 6 | the foundations track (steps, ssh, release, the app) |
| The USB transport and the device flows: `usb`, `hub`, `remote`, `stock_fw`, their steps, errors and exit codes, the stock configuration import, the fake devices for CI | 7 | the device track |

## 1. Module boundaries: `steps`, `ssh`, `release`

- **`steps`** runs a flow: an ordered list of steps on one device. It owns the journal, resume, rollback, the dry run, cancellation and the events. It knows nothing about USB, SSH or a Hub: a step brings its own device code.
- **`ssh`** is the SSH client (`russh`, Ed25519) with command execution, file transfer over `exec` channels (`cat > file`, `sha256sum`, as the Python tools do with BusyBox; Dropbear has no SFTP) and host keys pinned per device. It is used by the `hub` and `remote` steps; it runs no step itself.
- **`release`** downloads release assets (GitHub or the mirror of the update source setting), opens offline bundles, and checks the SHA-256 list and the Ed25519 signature of the release manifest with the project's release key. It hands verified files to the steps; nothing unverified leaves it.

No module writes to a device outside a step: the journal must see every change.

## 2. The step engine

### 2.1 A step

A step is one thing done to one device, small enough to check and to undo. It declares:

| Part | Meaning |
|---|---|
| `id` | Stable `snake_case` name, unique in its flow (`wifi_provision`, `stock_backup`). Journals and events use it. |
| `writes` | What it changes: `nothing`, `computer` (files on this computer, such as a backup), `device` (settings, files on the device), or `flash` (partitions, kernel, root image). |
| `preconditions` | Checks before anything happens (model, firmware version, free space, Wi-Fi up, LAN reachable, battery). One that fails stops the flow before the step: error `precondition_failed`, exit code 9. |
| `observe` | Reads the device's real state for this step: `not_done`, `done`, or `unknown`. Used to resume (2.4) and to skip a step whose effect is already there. |
| `run` | The action, with progress events. A write goes through the context (2.2), never around it, so the dry run and the journal see it. |
| `verify` | Checks that it worked (read back, compare, the device answers as expected). A failed check: error `verification_failed`, exit code 10. |
| `way_back` | For a step that writes: `automatic` (restore what the run saved before, such as the stock backup) or `manual` (a short recovery text, and the guide it comes from). A step that writes to `flash` must have an automatic way back. |

Sketch of the Rust shape (names may change in the code, the parts above do not):

```rust
pub trait Step {
    fn id(&self) -> &'static str;
    fn writes(&self) -> Writes;
    fn preconditions(&self, cx: &mut Context) -> Result<(), Unmet>;
    fn observe(&self, cx: &mut Context) -> Result<Observed, Error>;
    fn run(&self, cx: &mut Context) -> Result<Changed, Error>;
    fn verify(&self, cx: &mut Context) -> Result<(), Error>;
    fn way_back(&self) -> WayBack;
}
```

`Context` carries the device handle, the journal, the event sink, the prompter (2.6), the cancellation flag and the mode (normal or dry run).

### 2.2 Rules the engine enforces

1. **Backup before flash.** A step that writes to `flash` runs only after the flow's backup step has finished and verified in the same run. The engine checks the journal, not a flag a step sets.
2. **Write ahead.** Before a step changes anything, the journal records what it is about to change; after, what it changed. Both entries are on disk (flushed) before the engine goes on.
3. **No blind replay.** A step is never run again because the journal says it did not finish: the engine asks `observe` first (2.4).
4. **One device per run.** A run is bound to one device, identified by its unit id (the Hub's or remote's own id, not the USB port or the IP address). A journal for another device is never used.
5. **Dry run.** In a dry run, preconditions and reads run as usual and every write is replaced by a `would` entry in the events and the report. A dry run journal is kept for the report but never resumed.
6. **Cancel at safe points.** Cancelling (Ctrl-C, closing the app) stops at the next safe point, where the step calls `cx.checkpoint()` between two writes, never in the middle of a flash write; the run ends as `interrupted`, exit code 11.

### 2.3 The journal

- **Where:** the app's data folder (the same place for the app and the CLI), `journal/<unit-id>/<run-id>.jsonl`. `run-id` is the start time in UTC plus a random suffix.
- **Format:** JSON Lines, one entry per line, append only. Every entry has `run`, `seq`, `time` and `type`.
- **Entries:** `run_started` (flow, flow version, tool version, device, mode, the step list), `step_started` (step, `intends`: what it is about to change), `step_finished` (step, `changed`, verified or not), `step_failed` (step, the error report), `rollback_started`, `rollback_step`, `rollback_finished`, `run_finished` (result, exit code).
- **Content:** redacted at the source (section 5). It names files, partitions and sizes, never their secret content.
- **Kept:** until the user deletes it; the report button (5.3) bundles it.

### 2.4 Resume and rollback

When a run starts for a device whose last run did not end with `run_finished`:

1. The engine reads that journal and calls `observe` on each step from the first not marked finished.
2. It offers **Continue** (from the first step that is not `done`) and **Roll back** (undo the finished steps that wrote, newest first, through their way back). The CLI asks, or takes `--resume` / `--rollback`; without either and without a terminal it stops with exit code 11.
3. A step left `unknown` is never continued or rolled back on a guess: the engine stops and shows what it could not tell, with the step's manual way back.

### 2.5 Flows

A flow is a named, versioned list of steps (`hub_install`, `hub_update`, `hub_recover`, `remote_install`). The flow version goes in the journal, so a journal from an older version of a flow is resumed only when the steps it lists still exist with the same ids.

### 2.6 Prompts

A step that needs the user asks through the prompter, never by reading the terminal itself. Kinds:

| Kind | Example | Answer |
|---|---|---|
| `confirm` | "Update the stock firmware first?" | yes or no |
| `choice` | which Wi-Fi network, which backup | one option id |
| `text` | the Hub's name | text |
| `secret` | the Wi-Fi password | text, kept only in memory (section 5) |
| `action` | "Plug the Hub into this computer" | done, or cancel |

The app shows a prompt as a screen of the wizard; the CLI asks on the terminal, or takes the answer from a flag (`--ssid`, `--yes`). Without a terminal and without the flag, the CLI stops with exit code 2 and says which flag is missing.

## 3. Events

The engine sends events while a flow runs. The app gets them as Tauri events; the CLI prints them as text lines, or with `--json` as JSON Lines on stdout (one event per line, the last one `run_finished`). Commands that run no flow (`hng version`, `hng release verify`) keep the single JSON object of `output.rs`. Same shape everywhere:

```json
{"run":"20261214T120000Z-3f2a","seq":7,"type":"progress","step":"stock_backup","done":3145728,"total":8388608,"unit":"bytes"}
```

| Type | Fields | Meaning |
|---|---|---|
| `run_started` | `flow`, `device`, `mode`, `steps` (`id`, `writes`) | The wizard lays out its screens from it. |
| `step_started` | `step` | |
| `progress` | `step`, `done`, `total` (absent when unknown), `unit` (`bytes`, `files`, `percent`, `seconds`) | |
| `status` | `step`, `key`, `params` | What the step is doing now, as a message key (3.1). |
| `prompt` | `id`, `step`, `kind`, `key`, `params`, `options` | Waits for the answer (2.6). |
| `prompt_answered` | `id` | The answer itself is never in an event. |
| `would` | `step`, `key`, `params` | Dry run: a write that was skipped. |
| `step_finished` | `step`, `result` (`done`, `skipped`, `dry_run`), `changed` | `skipped`: `observe` found it already done. |
| `step_failed` | `step`, `error` (the `ErrorReport` of `error.rs`) | |
| `rollback_started`, `rollback_step`, `rollback_finished` | `steps`, `step`, `result` | |
| `run_finished` | `result` (`success`, `failed`, `cancelled`, `interrupted`), `exit_code` | Always the last event. |

### 3.1 Text in events

Events carry message keys and parameters, not sentences (`"key":"backup.copying_partition","params":{"name":"mtd4"}`): the app translates them into its six languages, the CLI renders them in English from one table in `hng-core`. Fields may be added to an event; existing fields and types keep their meaning.

## 4. Errors and exit codes

The step engine returns the reserved codes of `error.rs`:

| Code | Kind | Returned when |
|---:|---|---|
| 9 | `precondition_failed` | a step's precondition is not met (the event says which one) |
| 10 | `verification_failed` | a step's `verify` fails |
| 11 | `interrupted` | the run was cancelled or cut, and the journal allows a resume |

Codes 6 to 8 (no Hub found, no permission on the USB device, device busy) come from the USB transport (section 7). As `error.rs` says, each variant is added with the first call site that returns it. A step error adds one field to the JSON error report, `step`, the id of the step that failed; `kind` and `exit_code` stay the stable fields.

## 5. Redaction

Goal 5 of the design: no Wi-Fi password, private key or token in a log line, a journal, an event or a report.

### 5.1 At the source

- Secrets travel in one wrapper type, `Secret<T>`. Its `Debug` and `Display` print `[redacted]`, it has no `Serialize`, and reading the value takes an explicit call (`expose()`), which only the code that sends it to the device makes.
- Wi-Fi passwords, private keys, the answers of `secret` prompts and the tokens of the Hub's API are `Secret` from the moment they are read.
- The journal and the event sink accept message keys, parameters and typed fields, not preformatted strings, so a secret cannot slip in through a `format!`.

### 5.2 A second check

Before a journal entry, an event or a report line is written, the engine replaces any value that a `Secret` of the run holds with `[redacted]`. This catches a secret that reached a parameter some other way (an error message from the device that repeats the password, for example).

### 5.3 The report

"Report a problem" (CLI: `hng report`) puts the journal, the events and the tool and device versions in one file, after the check of 5.2. The user sees where it is; nothing is sent anywhere.

### 5.4 Tests

Every flow runs in CI against the fake devices with sentinel secrets (a Wi-Fi password, a key and a token with known values); the test fails if one of them appears in the journal, the events, the logs or the report.

## 6. What the device steps get from the engine

Filled in from the device track's list, so both parts meet here: a progress unit they need, a prompt kind, a precondition helper. Until then, the sections above are the offer.

## 7. The USB transport and the device flows

Written by the device track: the boundaries of `usb`, `hub`, `remote` and `stock_fw`; the steps of M1, M2, the device half of M3 and M5, with their errors and exit codes 6 to 8; the stock configuration import (preview, report, the cases the migration handles today); and the fake Hub and remote for CI (HID and SSH, with the quirks of the real devices).
