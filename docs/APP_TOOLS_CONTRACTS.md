# Harmony-NG app tools: contracts between the modules

Version 0.1, draft. The contracts that `hng-core`, the `hng` command-line tool and the desktop app's install wizard share, agreed before the M1 to M5 code lands (roadmap 5.17, `docs/APP_TOOLS_DESIGN.md` sections 4, 7 and 14). Split of the work: [discussion #360](https://github.com/Harmony-NG/harmony-ng/discussions/360#discussioncomment-20388337).

Two parts, written by the people who build them:

| Part | Sections | Written by |
|---|---|---|
| The step engine, the journal, the events and the redaction | 1 to 5 | the foundations track (steps, ssh, release, the app) |
| What the device steps need from `steps`, `ssh` and `release`; the USB transport and the device flows: `usb`, `hub`, `remote`, `stock_fw`, their steps, errors and exit codes, the stock configuration import, the fake devices for CI | 6 and 7 | the device track |

## 1. Module boundaries: `steps`, `ssh`, `release`

- **`steps`** runs a flow: an ordered list of steps on one device. It owns the journal, resume, rollback, the dry run, cancellation and the events. It knows nothing about USB, SSH or a Hub: a step brings its own device code.
- **`ssh`** is the SSH client (`russh`, Ed25519) with command execution, file transfer over `exec` channels (`cat > file`, as the Python tools do with BusyBox; Dropbear has no SFTP) and host keys pinned per device. A transfer is checked on the device with `md5sum` by default, which every system has, or `sha256sum` when the caller asks for it: the check says that a copy arrived, and integrity comes from the release signature (`release`, 6.4 item 9). It offers what 6.4 lists (streams, the exit status apart from a lost connection, time limits and keepalive, a call expected to lose the connection, a fresh connection on request) behind a blocking API, so a step calls it like any function, with a time limit and the cancel flag. It is used by the `hub` and `remote` steps; it runs no step itself.
- **`release`** downloads release assets (GitHub or the mirror of the update source setting), opens offline bundles, and checks the SHA-256 list and the Ed25519 signature of the release manifest with the project's release key. It hands verified files to the steps; nothing unverified leaves it.

No module writes to a device outside a step: the journal must see every change.

## 2. The step engine

### 2.1 A step

A step is one thing done to one device, small enough to check and to undo. It declares:

| Part | Meaning |
|---|---|
| `id` | Stable `snake_case` name, unique in its flow (`wifi_provision`, `stock_backup`). Journals and events use it. |
| `writes` | What it changes: `nothing`, `computer` (files on this computer, such as a backup), `host_keys` (only the SSH host key records on this computer: the fingerprint confirmation step of 7.3.6 and `reset_host_key` of the factory reset path, M3.15; 6.4 item 5), `usb_rule` (only the Linux udev rule that lets this computer open the Hub: `usb_rule_install`, M1.4), `device` (settings, files on the device), or `flash` (partitions, kernel, root image). |
| `preconditions` | Checks before anything happens (model, firmware version, free space, Wi-Fi up, LAN reachable, battery). One that fails stops the flow before the step: error `precondition_failed`, exit code 9. |
| `observe` | Reads the device's real state for this step: `not_done`, `done`, or `unknown`. Used to resume (2.4) and to skip a step whose effect is already there. |
| `run` | The action, with progress events. A write goes through the context (2.2), never around it, so the dry run and the journal see it. |
| `verify` | Checks that it worked (read back, compare, the device answers as expected). A failed check: error `verification_failed`, exit code 10. |
| `way_back` | For a step that writes: `automatic` (restore what the run saved before, such as the stock backup) or `manual` (a short recovery text, and the guide it comes from). A step that writes to `flash` has an automatic way back, or a manual one that it declares as needing the user's consent, for a step that cannot have a backup before it (6.3 item 1): before that step runs, the engine asks a `confirm` that names the risk and the recovery, records the answer in the journal, and a no ends the run `cancelled`, exit code 17. |
| `backup` | The backup the step needs before it runs (2.2 rule 1): a backup step of the same flow, earlier in it, or a backup file of an earlier run of the same unit (6.3 item 2). Every step that writes to `flash` with an automatic way back names its own. |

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
    fn backup(&self) -> Option<Backup>;
}
```

`Context` carries the device handle, the journal, the event sink, the prompter (2.6), the cancellation flag and the mode (normal or dry run), and the helpers of 2.7.

### 2.2 Rules the engine enforces

1. **Backup before flash.** Each step that writes to `flash` names the backup it needs, so a flow that flashes several times (`hub_install` flashes twice before any backup and once after `partition_backup`) gates each write on its own backup. A step that names a backup step runs only after that backup step has finished and verified in the same run, and the backup's `verify` passes again just before it, so a run continued days later does not trust a backup removed since. A backup whose check fails is gone: it stops the step with code 9 (`steps.backup_gone`, naming the backup and what its check found; a backup step's check names the file it expected), rather than making it again over a device a cut flash step may have half-written, and putting the file back lets Continue or Roll back go on; any other error of the check (a read that failed, a cancel) is returned as it is. A Roll back checks the backup the same way before undoing a step whose way back restores it. A step that names a backup file of an earlier run runs only when that run was on the same unit id, its journal names the file with its SHA-256 (a typed file, 2.3), and the file on this computer checks against it again just before the step. The engine checks the journal, not a flag a step sets. Every step that writes to `flash` names one, except a step whose manual way back the user accepts (2.1).
2. **Write ahead.** Before a step changes anything, the journal records what it is about to change; as soon as it ran, before its check, what it changed; then that its check passed. Each entry is on disk (flushed) before the engine goes on, so the journal says what changed on the device even when the check fails or is cut.
3. **No blind replay.** A step is never run again because the journal says it did not finish: the engine asks `observe` first (2.4).
4. **One device per run, one run per device.** A run is bound to one device, identified by its unit id (the Hub's or remote's own id, not the USB port or the IP address). A journal for another device is never used. A lock file in the device's journal folder, held with the operating system's file lock from the check for an unfinished run to the end of the run, keeps a second run on the same device out, from the app or the CLI: it stops with `device_busy`, exit code 8. A step may reach a second device only as a peer through its API, never as a device of the run: `remote_pair` runs bound to the remote, records the Hub's unit id and the slot in `changed`, and its way back frees the slot through the Hub's API (6.3 item 3).
5. **Dry run.** In a dry run, preconditions and reads run as usual and every write is replaced by a `would` entry in the events and the report. A dry run journal is kept for the report but never resumed.
6. **Cancel at safe points.** Cancelling (Ctrl-C, closing the app) stops at the next safe point, where the step calls `cx.checkpoint()` between two writes, never in the middle of a flash write; the run ends as `interrupted`, exit code 11.

### 2.3 The journal

- **Where:** the app's data folder (the same place for the app and the CLI), `journal/<unit-id>/<run-id>.jsonl`. `run-id` is the start time in UTC plus a random suffix. A device whose unit id cannot be read yet (a stock Hub or remote before the first access) starts its journal under a provisional key: its USB location, or its address for a Hub reached only over the network (7.7.14); when the first SSH session reads the unit id after its login, the engine moves the journal into the unit id's folder, under the device lock (2.2 rule 4) of the unit id. When that folder holds an open run (2.4), the move stops with `interrupted` (11) before anything is recorded under the unit id, and the user settles that run first (M3.15). The first access records the device's host key under that unit id in the same step (6.4 item 5), so the journal and the key both go under the unit id, and nothing is recorded under the provisional key. A provisional journal is never resumed against another unit id once the id is known.
- **Format:** JSON Lines, one entry per line, append only. Every entry has `run`, `seq`, `time` and `type`.
- **Entries:** `run_started` (flow, flow version, tool version, device, mode, the step list), `step_started` (step, `intends`: what it is about to change), `run_resumed` (the user's choice, flow version, tool version: a run that goes on in the same journal, 2.4), `step_finished` (step, `changed`, written before the check; `verified` is true only for a step skipped because `observe` found it done, whose check ran first), `step_verified` (step: its check passed), `step_failed` (step, the error report), `consent` (step, accepted: the answer before a step whose manual way back needs the user's consent, 2.1), `rollback_started`, `rollback_step`, `rollback_finished`, `run_finished` (result, exit code), `run_stopped` (result, exit code).
- **Last entry:** `run_finished` closes the run. A run that failed or was cancelled after a step that changed the device (`device` or `flash`), not undone since, ends with `run_stopped` instead, and an interrupted run has no last entry: both stay open, so the device can still be rolled back (2.4). A run that failed before changing the device closes with `run_finished`.
- **Files on this computer:** an entry of `changed` can be a file, with its path, SHA-256 and role (`stock_backup`, `partition_backup`, `public_key`, `import_report`), so 2.2 rule 1 and later runs can find it and check it again. The first stock backup of a unit is kept as its golden backup and never replaced.
- **Content:** redacted at the source (section 5). It names files, partitions and sizes, never their secret content.
- **Kept:** until the user deletes it; the report button (5.3) bundles it.

### 2.4 Resume and rollback

When a run starts for a device that has a run without `run_finished` (it was cut, interrupted, or stopped after changing the device, 2.3), except a flow in which each step writes `nothing`, `host_keys` or `usb_rule`, so also one that mixes them (`hub_status` writes only `nothing`; `host_key_confirm`, 7.3.6, writes `host_keys`: a Continue that stops on a changed or unknown host key needs it first; it touches no file of the run, only the key record of the unit it checked, so a Roll back can only gain from it; `usb_access`, M1.4, writes `usb_rule`: a Continue that stops with code 7 on Linux needs it first; it touches no file of the run, only lets this computer open the Hub, which a Continue or a Roll back over USB needs too), which runs beside it under the device lock: the engine looks for no open run for it, and its journal is never an open run, even when the process was killed before closing it:

1. The engine reads every journal of the device, not only the newest by name (run ids sort by a clock that can go back), and takes the one without `run_finished`; two such journals mean the folder was changed by hand, and it stops without picking one. It calls `observe` on each step from the first not marked verified.
2. It offers **Continue** (from the first step that is not `done`) and **Roll back** (undo every step that writes to the device and was started, not undone since, newest first, through its way back: the finished ones and the one cut halfway, whose way back restores what the run saved before it). The CLI asks, or takes `--resume` / `--rollback`; without either and without a terminal it stops with exit code 11.
3. A step left `unknown` is never continued or rolled back on a guess: the engine stops and shows what it could not tell, with the step's manual way back.
4. The choice goes on under the device lock (2.2 rule 4), and the engine reads the journal again before acting on it: a journal that changed since it was read, continued or rolled back by another run in between, is refused (11) rather than cut back.
5. A journal the engine cannot read stops it, naming the file and the line: it could be the open run, so it is never skipped. An entry type it does not know, or a value it does not know in a field it does not act on (a later tool's rollback result, for example), is read as nothing, so a journal written by a later version does not lock an older one out.
6. A run that can neither go on nor roll back (a backup that is gone, a manual way back not done by hand, a flow version without a recorded step) waits for **Abandon**: after a `confirm`, the engine closes the run, also when its journal cannot be read. Abandon is written into this section with its code, before the first flow with a `flash` step.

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

An `action` can also end on its own: the step gives a check and a time limit (the device appears on USB, the slot shows the remote), the `prompt` event says so, and the prompt ends with `prompt_answered` when the check passes; the step fails with `device_not_answering`, exit code 13, when the limit passes, and a cancel ends the run `cancelled`, exit code 17.

The app shows a prompt as a screen of the wizard; the CLI asks on the terminal, or takes the answer from a flag (`--ssid`, `--yes`). Without a terminal and without the flag, the CLI stops with exit code 2 and says which flag is missing.

### 2.7 What the context offers a step

- **Elevated actions:** a step says what to run with the administrator's rights (the Linux udev rule, the Windows RNDIS driver). The engine asks a `confirm` marked as needing the administrator, journals the action, replaces it with a `would` in a dry run, runs it through the platform's own way (`pkexec`, the UAC prompt, the macOS authorization dialog) and returns its result as typed data. The commands come with the first step that needs one (`usb_rule_install`, 7.3.1).
- **A cancel that waits:** when the cancel flag is set during an action without a checkpoint (2.2 rule 6), the engine sends a `status` saying the run stops after the current action, so the app does not look stuck.
- **A structured record:** a step attaches a named record to the run (the USB diagnosis of 7.5); it goes into the report only (5.3), after the check of 5.2.
- **A result:** a step that writes nothing returns its result (`hub_usb_status`) in the `output` field of `step_finished` (3), typed and redacted like the rest.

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
| `prompt` | `id`, `step`, `kind`, `key`, `params`, `options`; for an `action` closed by a check, `limit` (seconds) | Waits for the answer (2.6). |
| `prompt_answered` | `id` | The answer itself is never in an event. |
| `would` | `step`, `key`, `params` | Dry run: a write that was skipped. |
| `step_finished` | `step`, `result` (`done`, `skipped`, `dry_run`), `changed`, `output` (a step's result, 2.7) | `skipped`: `observe` found it already done. |
| `step_failed` | `step`, `error` (the `ErrorReport` of `error.rs`) | |
| `rollback_started`, `rollback_step`, `rollback_finished` | `steps`, `step`, `result` | |
| `run_finished` | `result` (`success`, `failed`, `cancelled`, `interrupted`, `rolled_back` after a Roll back that undid every step, 2.4), `exit_code` | Always the last event. |

### 3.1 Text in events

Events carry message keys and parameters, not sentences (`"key":"backup.copying_partition","params":{"name":"mtd4"}`): the app translates them into its six languages, the CLI renders them in English from one table in `hng-core`. Fields may be added to an event; existing fields and types keep their meaning.

## 4. Errors and exit codes

The step engine returns codes 8 (its device lock, 2.2 rule 4), 9 to 11 and 17 (a declined consent, 2.1) of `error.rs`; the device steps return 6 to 8 and 12 to 17 (7.4); `io` and the errors of `ssh` without a device code return 4. One table for all of them:

| Code | Kind | Returned when | From |
|---:|---|---|---|
| 4 | `io`, `ssh_connection`, `transfer_failed`, `timeout`, `host_key_unsupported` | a file or network operation on this computer failed; the `ssh` kinds keep 4 until 7.4 maps them to a device code, except `host_key_unsupported` (the device shows no Ed25519 host key), which keeps 4 | M0 and `ssh` |
| 6 | `device_not_found` | no Harmony device of the asked kind on USB (7.5 state A) | device steps |
| 7 | `usb_access_denied` | the device is on USB, but this user may not open it | device steps |
| 8 | `device_busy` | another program or a virtual machine holds the device, or the Hub runs an update or a restart; or another run of the engine holds the device's lock (2.2 rule 4) | device steps and engine |
| 9 | `precondition_failed` | a step's precondition is not met (the event says which one) | engine |
| 10 | `verification_failed` | a step's `verify` fails | engine |
| 11 | `interrupted` | the run was cancelled or cut, and the journal allows a resume; or the engine cannot tell which run to go on with (two open runs, a journal changed since it was read, 2.4) | engine |
| 12 | `usb_driver_problem` | the OS sees the USB device but offers no working HID interface or network adapter for it | device steps, new |
| 13 | `device_not_answering` | opened over USB or logged in over SSH, but no answer within the limit; or no return after a restart | device steps, new |
| 14 | `device_refused`, `ssh_authentication` (a login the device refuses, 7.7.13) | the device answered no (a HID refusal frame, a refused key) | device steps, new |
| 15 | `network_unreachable` | this computer cannot reach the device's address | device steps, new |
| 16 | `host_key_changed` | the device's SSH host key differs from the one recorded for its unit id, also at the fingerprint confirmation step when the device shows a key other than the confirmed one; the message names the fingerprint confirmation step (6.4 item 5) | device steps, new |
| 16 | `host_key_unknown` | no host key is recorded for the unit id, at a step that may not record one, or at the fingerprint confirmation step when the device shows a key other than the confirmed one (6.4 item 5); the message names the fingerprint confirmation step | device steps, new |
| 17 | `cancelled` | the user declined a prompt; the run ends with `run_finished` result `cancelled` (3) | engine and device steps, new |

Codes 6 to 8 keep their M0 numbers, two of them with a wider meaning (7.4); codes 12 to 17 are new, agreed on #547 with the kinds of 6 to 8 (7.7.7). As `error.rs` says, each variant is added with the first call site that returns it. A step error adds one field to the JSON error report, `step`, the id of the step that failed; `kind` and `exit_code` stay the stable fields.

## 5. Redaction

Goal 5 of the design: no Wi-Fi password, private key or token in a log line, a journal, an event or a report.

### 5.1 At the source

- Secrets travel in one wrapper type, `Secret<T>`. Its `Debug` and `Display` print `[redacted]`, it has no `Serialize`, and reading the value takes an explicit call (`expose()`), which only the code that sends it to the device makes.
- Wi-Fi passwords, private keys, the answers of `secret` prompts and the tokens of the Hub's API are `Secret` from the moment they are read.
- Beside `Secret`, `Personal` marks values that are not secret but personal: Wi-Fi network names, unit ids, MAC addresses, addresses. They may be in the journal and the events on this computer; the report treats them as 5.3 says.
- The journal and the event sink accept message keys, parameters and typed fields, not preformatted strings, so a secret cannot slip in through a `format!`. The one exception is the `message` of an error report, the error's text, which the second check covers.

### 5.2 A second check

Before a journal entry, an event or a report line is written, the engine replaces any value that a `Secret` of the run holds with `[redacted]`, as it is and as JSON escapes it (a message's text writes its parameters as JSON, so a `"` or a `\` in a Wi-Fi password is escaped there). This catches a secret that reached a parameter some other way (an error message from the device that repeats the password, for example). It checks every string except the fields the engine writes itself, which the journal's reader and the app depend on and a secret may happen to equal part of: at the top level of any entry or event (`run`, `seq`, `time`, `type`, `step`, `flow`, `flow_version`, `tool`, `mode`, `steps`, `result`, `exit_code`, `choice`, `verified`, `id`, `kind` and `unit`: today only a prompt has a top-level `id` and `kind`, and only a progress a `unit`; a record added later gives these names no other meaning), the unit id in `device`, the `kind`, `step` and `exit_code` of an error report, and the `key` of a message the engine writes (the entry or event itself, `changed`, `intends` and a prompt's `options`). Everything else is checked at any depth, whatever its name: a message's parameters, the ids of a prompt's options, a step's `output`, and the fields added later, a `key` among them included. An error's `message` is its rendered text, key included, so a secret that is part of the key is replaced there too. A message in an error is redacted as parameters before it is rendered as text, so a secret inside a parameter that is itself JSON (a device's answer) cannot reach the text escaped twice.

### 5.3 The report

"Report a problem" (CLI: `hng report`) puts the journal, the events, the structured records of the run (2.7) and the tool and device versions in one file, after the check of 5.2. Personal values (5.1) are hashed, with a salt drawn for each report so that two equal values still match inside one report and nowhere else; they are kept as they are only when the user ticks a box before saving it. The user sees where the file is; nothing is sent anywhere.

### 5.4 Tests

Every flow runs in CI against the fake devices with sentinel secrets (a Wi-Fi password, a key and a token with known values); the test fails if one of them appears in the journal, the events, the logs or the report.

## 6. What the device steps get from the engine

The device track's list, set against the offer of sections 1 to 5. 6.1 is what those sections already give the steps of section 7; 6.2 is what the device steps ask in addition; 6.3 lists the places where our steps do not fit a rule of section 2 as written; 6.4 and 6.5 are the same for `ssh` and `release`. Everything in 6.2 to 6.4 was agreed on #547 (issuecomment-7699396705 and issuecomment-7700861810); each item says where sections 1 to 5 now offer it.

### 6.1 Already offered

| Our need | Where the engine offers it |
|---|---|
| Stable step ids, a result per step, what a step writes, its way back with a document for the manual one | 2.1, the `step_finished` event (3) |
| Journal entries before and after each change, flushed before the device is touched | 2.2 rule 2, 2.3 |
| Reading the device's real state after an interruption instead of trusting the journal | `observe` (2.1), resume and rollback (2.4) |
| Actions that must finish once started (kernel write, firmware flash, rollback, the first-access steps, the remote's stop and start) | 2.2 rule 6: such a step calls no `cx.checkpoint()` inside its action |
| Prompts: Wi-Fi password, network and slot choice, confirmations, "plug the Hub in" | 2.6 (`secret`, `choice`, `confirm`, `action`) |
| Progress for transfers, multi-file actions and waits with a deadline ("waiting for the Hub to come back, up to 5 minutes") | 3: units `bytes`, `files`, and `seconds` with `total` as the limit; the text as a `status` key |
| Dry run | 2.2 rule 5; every write of our modules goes through the context |
| Secrets never written anywhere, the report file | 5.1 `Secret`, 5.2, 5.3 |
| One device per run, keyed by unit id | 2.2 rule 4 (see 6.3 for the cases that do not fit) |

### 6.2 What we ask in addition

1. **Elevated actions.** A few steps need one privileged action on this computer: the Windows RNDIS driver install and the address of the remote's USB network adapter (7.3.5, `usbnet_prepare`), the Linux udev rule through `pkexec` (7.3.1, `usb_rule_install`). We ask for one helper that runs such an action and returns its result as typed data, and a prompt that asks the user to allow it (a `confirm` with a flag, or a new kind). The engine owns how the action is elevated; the step says what to run. **Agreed:** 2.7, elevated actions.
2. **An `action` prompt closed by a check.** "Plug the Hub into this computer", "hold Menu and Off", "tap Start Pairing on the remote": the step polls its own check (the device appears on USB, the slot shows the remote) and the prompt ends when the check passes, or fails the step when its time limit ends. The user can still cancel. In 2.6 an `action` ended only with "done" or "cancel". **Agreed:** 2.6, an `action` closed by a check (13 when the limit passes, 17 on cancel).
3. **Telling the user why a cancel waits.** When a cancel comes during an action without a checkpoint (6.1), the engine sends a `status` saying the run stops after the current action, so the app does not look stuck. **Agreed:** 2.7, a cancel that waits.
4. **A device lock across processes.** 2.2 rule 4 binds a run to one device; we also need that the app and the CLI cannot run on the same device at the same time (a lock file in the device's journal folder, for example). **Agreed:** 2.2 rule 4, `device_busy` (8).
5. **Files on this computer as typed results.** A step that writes to `computer` (a stock backup, a partition backup, a key's public part, an import report) names each file with its path and SHA-256 in `changed`, so that 2.2 rule 1 and later runs can find it and check it again: the first stock backup of a unit is kept as golden, and an update or a rollback uses a partition backup from an earlier run (6.3). **Agreed:** 2.3, files on this computer, with the roles `stock_backup`, `partition_backup`, `public_key` and `import_report`.
6. **A structured record in the report.** The USB diagnosis (7.5) hands its record to the run as structured data; 5.3 puts it in the report after the check of 5.2. **Agreed:** 2.7, a structured record, and 5.3.
7. **Personal values.** Beside `Secret`, a marker for values that are not secret but personal (Wi-Fi network names, unit ids, MAC addresses, addresses), so that the report can hash or drop them (7.7.6). **Agreed:** `Personal` (5.1), hashed in the report with a salt per report unless the user ticks the box to keep them (5.3).
8. **A result object from a step that writes nothing.** `hub_usb_status` reads a status (model, firmware, Wi-Fi, the USB record) that `hng hub status --usb` prints; `changed` (3) is for what a step changed. We ask for a field of `step_finished` that carries such a result, typed and redacted like the rest. **Agreed:** `output` in `step_finished` (2.7, 3).

### 6.3 Where our steps do not fit section 2 as written

Agreed on #547 (7.7.8): each case below says where section 2 now covers it.

1. **A `flash` step with a manual way back** (2.1: "A step that writes to `flash` must have an automatic way back"). `stock_fw_flash` writes Logitech's own image and, after the handoff to the boot loader, has only the hardware factory reset as way back (7.3.2, M2.3). The first-access steps `hub_root` and `remote_unlock` are black boxes whose way back is the device's hardware factory reset (7.3.2, M2.7; 7.3.5, M5.3). `system_rollback` is itself the way back of a kernel switch and has none. Proposal: the engine accepts `flash` with a `manual` way back only for steps that declare it, and only after a `confirm` prompt that names the risk and the recovery in the same run; it refuses every other `flash` step without an automatic way back. **Agreed:** 2.1 `way_back`, with the `consent` entry of 2.3 and exit code 17 for a no.
2. **Backup before flash in the same run** (2.2 rule 1). `stock_fw_flash`, `hub_root` and `remote_unlock` run before SSH exists, and the stock backup needs SSH, so no backup can come first; on a Hub on the 6.18 system, `hub_update` writes the kernel with the partition backup taken by an earlier run (the switch backup), and `system_rollback` writes the partitions back from that same earlier backup. Proposal: a backup from an earlier run of the same unit counts when the journal names it with its SHA-256 (6.2 item 5) and the file still checks on this computer; the three steps before the first access are the declared exceptions of item 1. **Agreed:** 2.1 `backup` and 2.2 rule 1, with a backup named per `flash` step.
3. **One device per run** (2.2 rule 4). `remote_pair` writes the Hub's RF slot (through the Hub's HTTP API) and starts pairing on the remote. Proposal: the run is bound to the remote, the Hub is a peer reached only through its API (an admin login or token), and the journal records the slot and the Hub's unit id as the step's `changed`; or bound to the Hub. We have no strong preference. **Agreed:** bound to the remote, 2.2 rule 4.
4. **The journal keyed by unit id** (2.3). On a stock Hub or remote the unit id is read over SSH, after the login: the first access connects with `NewHostKey::RecordLater` (6.4 item 5), and `host_key_confirm` logs in against a temporary record folder (7.3.6; 7.7.3). Until then we ask for a provisional key (the USB location, 7.1.1, or the address of a Hub reached only over the network, 7.7.14), merged into the unit id's folder when the first SSH session reads it. **Agreed:** 2.3, under the device lock; a provisional journal is never resumed against another unit id.

### 6.4 From `ssh`

Section 1 offers exec, file transfer over `exec` channels, Ed25519 and host keys pinned per device. What the device steps rely on beyond that:

1. **Streams, not buffers**: upload is `cat > <path>.new` with the data on stdin (`tools/install_kernel6.py:254-262`); download is `cat <path>` or `tar -cf - ...` into a local file without holding it in memory (partition images of several MB, the remote's backup of about 120 MB, `docs/FIRST_INSTALL_REMOTE.md:280`).
2. **The exit status apart from a lost connection**: the exit code of the remote command, and a separate "no connection" or "connection lost" result (the Python tools read ssh's 255, `build/deploy_hub.py:677-701`).
3. **Time limits**: a connect limit (8 s today), a limit for the whole call that also covers a stalled stdin write (the reason for `run_with_input`, `tools/ssh_hostkeys.py:274-282`), and keepalive (5 s interval, 3 misses, as `remote/deploy_remote.py:364`).
4. **A call expected to lose the connection**: restarts are sent detached (`(sleep 1; reboot -f) &`) and the session may drop before the reply; that is success when asked for.
5. **Host keys pinned per unit id**: every remote answers at 192.168.2.1, so the address cannot be the key. A changed key is an error the user sees (exit code 16, 7.4), never a silent replace. **Agreed, with the ssh review of #550:** only three kinds of step may record or replace a key, and every other step refuses an unknown key with `host_key_unknown` and a changed one with `host_key_changed`, exit code 16, whose messages name the fingerprint confirmation step:
   - the first-access steps and the factory reset path (M3.15), which forget the recorded key (`docs/FIRST_INSTALL_HUB.md:257-267`) and record the new one. A step that knows the unit id before it connects passes `NewHostKey::Record`. The first access of a stock device does not know it: it connects with `NewHostKey::RecordLater`, which holds the key the device shows without recording it, logs in, reads the unit id from the `mfg` records as the identity check of 7.3.6 does, then records the key under that id with `Session::record_host_key(unit_id)`. A unit id the step already expected (from the error, mDNS or the Hub's API, or `/sys/sysinfo` if it carries one: a shortcut, 7.7.3) that differs from the one read stops the step with 10. `RecordLater` and `record_host_key` come in a follow-up of `ssh`, with the records file lock below;
   - the fingerprint confirmation step, which shows the offered fingerprint and asks one `confirm` ("Confirm fingerprint"), then passes `NewHostKey::Confirmed { fingerprint, replaces }` to `Session::connect`: `fingerprint` is the offered one the user confirmed, and for a changed key `replaces` is the recorded one, shown beside it in the same `confirm`. It forgets nothing beforehand: the session records the key, or replaces the recorded one, only when the device shows the confirmed fingerprint. It is how a key gets recorded for a device rooted before the app (the Python tools), set up on another computer, or whose records the app lost (app data deleted, a new computer profile), and how a key is replaced after a reroot that changed it. The step is `host_key_confirm`, defined in 7.3.6.

     The fingerprint to confirm is the `offered` of a refused connection (the code 16 error, or a connection with `NewHostKey::Refuse`, which stops before the login and writes nothing), so the step connects twice. A `Confirmed` connection also succeeds when the device shows the key already recorded, and then writes nothing: an `Ok` does not mean recorded, so the step compares `Session::host_key()` with `fingerprint`. A device that shows any other key gets `host_key_changed` or `host_key_unknown` at this step too.

   The rule is held by review until the device steps land, then by a test over the flows: no step outside these three kinds passes `NewHostKey` other than `Refuse`. The records file holds every device's key, while the device lock (2.2 rule 4) keeps only one device's runs apart, so `ssh` takes a lock of its own on the file (the operating system's file lock on a lock file beside it) while it records, replaces or forgets a key.

   The Python tools' `known_hosts` record is not imported: every remote answers at 192.168.2.1, so a record per address can belong to another unit.
6. **Ed25519 user keys only**, no password authentication, no agent forwarding, no prompts: the Hub's and the remote's Dropbear take Ed25519 keys only (`docs/FIRST_INSTALL_HUB.md:119`).
7. **A fresh connection on request**: checking that a new key logs in must not reuse an open connection (issue #267, `docs/FIRST_INSTALL_HUB.md:279`).
8. **Several exec channels on one connection** for speed, within Dropbear's limits; the device modules never rely on a channel staying open across a restart.
9. **Checksums on the device**: transfers are checked with `md5sum` by default and `sha256sum` on request (section 1), because the stock Hub's BusyBox 1.13.4 has `md5sum` and no `sha256sum` (we checked the applet list of a stock Hub's root file system), and the Python tools check transfers with `md5sum` on every system (`build/deploy_hub.py:620-645`, `remote/deploy_remote.py:468-470`, `tools/install_kernel6.py:260-268`). The device-side uses of `sha256sum` we found are the 6.18 system's reads of whole partitions (`tools/install_kernel6.py:191-198`) and `payload/scripts/hub_user.sh:27-29`, which falls back to the project BusyBox in `/cache/bin`. The device modules pick the tool per system: `md5sum` checks that a copy arrived, while integrity comes from the release signature (6.5). **Agreed:** section 1, `md5sum` by default and `sha256sum` on request.

### 6.5 From `release`

Section 1 offers verified files and offline bundles. What the device steps rely on beyond that:

1. The verified handle carries the build's platform marker (`v4`, `v4-time64`; `bin/platform`, `remote/deploy_remote.py:47-53`): a deploy refuses a release whose platform does not match the device's system.
2. Per artifact: local path, SHA-256 from the signed list, and size. The device modules compute the MD5 they compare on the device (6.4 item 9).
3. The artifacts the device steps use: Hub programs and scripts, web UI, icons, `kernel6/` (flash uImage, root file system image, `kpkg/` with `index` and `kbuild-id`, static `hub_util`, rescue scripts), the stock-kernel BusyBox (2017.05 build, 32-bit time) and the 6.18 rescue BusyBox, the remote runtime (`busybox`, `busybox_stock`, `remote_ui`, `remote_sync`, fonts, themes, Dropbear programs, scripts, `rcS.local`), the remote's 6.18 files, the Windows RNDIS driver package.

## 7. The USB transport and the device flows

This section fixes what the device modules of `hng-core` (`usb`, `hub`, `remote`, `stock_fw`) offer and how each step of milestones M1, M2, M3 (its device half) and M5 behaves, so that the Rust code can be built and tested against it before any screen exists. What these steps need from the engine, `ssh` and `release` is section 6.

**What these devices are.** The Logitech Harmony Hub and the Harmony touchscreen remotes are personal home devices: a living-room remote control and the hub it talks to, owned by the person who runs the tool. They are not servers or shared systems. Logitech ended the product line; Harmony-NG is an open-source project that lets owners keep using the hardware they bought by installing community firmware on it, the way people install OpenWrt on their own router. Getting root on one's own device to install that firmware is the documented purpose of these tools, and it is done only with the device physically connected to the owner's computer over USB, or on the owner's home network.

**Two black boxes.** The Hub's first-access step (today `tools/root_hub_usb.py`, and `tools/root_hub_lan.py` over the network) and the remote's first-access step (today step 1 of `remote/setup_remote.py`) are ported as they are. This contract gives only their interface: what goes in, what comes out, how the result is checked, which errors they report, and the way back. Their internals are not part of it, and nothing below depends on them.

**Sources.** Every fact below comes from the files on main named next to it (paths relative to the repository; line numbers at `aaa9f3c6`). Where a fact is not known, it says so and is listed in 7.7. "Design section N" is section N of `docs/APP_TOOLS_DESIGN.md`; a bare number (2.2, 7.4) is a section of this file.

### 7.1 Module boundaries and API sketch

The sketches are signatures, not code: names and shapes may change in review, the responsibilities may not. Every call that talks to a device runs inside a step and takes the step's `&mut Context` (2.1) for progress, prompts, cancellation and the journal; it is left out below for readability. No function in these modules prints anything or asks anything directly: text and questions go through the context.

#### 7.1.1 Shared types

```rust
/// The factory unit id: the key for host keys, journals, backups and locks.
pub struct UnitId(String);              // e.g. "20140101120000-000001"

pub enum DeviceKind { Hub, ProHub, Remote }

/// What the OS sees on USB, before any open. Kept in the diagnosis record (7.5).
pub struct UsbCandidate {
    pub vid: u16, pub pid: u16,
    pub location: String,               // port path: Windows instance id, macOS location id, Linux sysfs name
    pub platform_path: Option<String>,  // HID path or usbfs node, when one exists
}

pub struct Skin(u16);                   // 97, 106, 115, 99..116 (7.2.4)
pub struct FwVersion(String);           // the short id the device reports, e.g. "4.15.600"
```

The unit id is what identifies a device across addresses: every rooted remote answers at the same address (192.168.2.1, `docs/FIRST_INSTALL_REMOTE.md:133`), and a Hub changes address with DHCP. Host keys, journals, backup names and the per-device lock are all keyed by it (iranl in #360: one key and one known-hosts record per device). On a Harmony-NG Hub it is `hub_id` of `GET /api/status` (`docs/API.md:99`, the factory unit id from the `mfg` partition). On a stock device it is read over SSH, after the login (7.7.3: the first access with `NewHostKey::RecordLater`, 6.4 item 5); until then the journal is under a provisional key (2.3, 6.3 item 4). The backup tools' fallback, the Wi-Fi MAC (`tools/backup_hub.py:183-193`), is not used as a key.

#### 7.1.2 `usb`: HID transport and the stock HID protocol

Owns: finding Harmony devices on USB on the three systems, telling apart the three USB states of 7.5, opening the HID interface, the frame protocol (7.2.2), the file requests every stock service answers (open, read, write, checksum, close, reset), and the Linux udev rule text. Knows nothing about Hubs or remotes beyond USB ids and `/sys/sysinfo`.

Port source: `tools/harmony_hid.py` (transports and protocol), the USB half of `tools/usb_state.py`.

```rust
pub enum UsbProbe {
    NotOnUsb { record: UsbRecord },                          // 7.5 state A
    SeenNoAccess { candidate: UsbCandidate, why: AccessProblem, record: UsbRecord },  // state B
    Opened(HidLink),                                         // opened; answering is checked by the caller (state C)
}
pub enum AccessProblem {
    Permission { node: String },                 // Linux EACCES; macOS kIOReturnNotPermitted
    Busy { node: String },                       // Linux EBUSY; macOS kIOReturnExclusiveAccess; Windows sharing violation
    NoHidInterface,                              // USB device present, no HID interface the OS offers
    DriverProblem { os_code: Option<u32> },      // Windows device node with a problem code
    ArchUnsupported,                             // usbfs ioctl numbers not built for this CPU
    Other { os_code: Option<i32>, text: String },
}

pub fn probe(kinds: &[DeviceKind]) -> UsbProbe;
pub fn watch(kinds: &[DeviceKind], for_: Duration) -> UsbWatch;   // attach and detach events with times (7.5.4)

impl HidLink {
    pub fn command(&mut self, cmd: u8, params: &[Param], timeout: Duration) -> Result<Reply, UsbError>;
    pub fn read_file(&mut self, path: &str, opts: ReadOpts) -> Result<Vec<u8>, UsbError>;
    pub fn write_file(&mut self, path: &str, data: &[u8], opts: WriteOpts) -> Result<(), UsbError>;
    pub fn verify_checksum(&mut self, handle: u8, c: &ChecksumSpec) -> Result<ChecksumResult, UsbError>;
    pub fn reset_filesystem(&mut self) -> Result<(), UsbError>;       // FF 66
    pub fn finalize_reset(&mut self) -> Result<(), UsbError>;         // FF 00: device leaves the bus
    pub fn sysinfo(&mut self) -> Result<SysInfo, UsbError>;          // /sys/sysinfo, else /rf/deviceinfo
    pub fn reopen(self, wait: Duration) -> Result<HidLink, UsbError>; // close, then find and open again
}
pub struct WriteOpts { pub burst: u16, pub count_width: CountWidth, pub open_timeout: Duration,
                       pub ack_timeout: Duration, pub close_timeout: Duration }
pub struct SysInfo { pub skin: Option<Skin>, pub fw_version: Option<FwVersion>, pub raw: BTreeMap<String, String> }

pub enum UsbError {
    NotFound, Access(AccessProblem),
    NoAnswer { request: &'static str, waited: Duration },   // opened, nothing came back
    Gone,                                                   // left the bus during the request (ENODEV, ESHUTDOWN)
    Refused { cmd: u8, code: Option<u8> },                  // the device's error frame (7.2.2)
    WriteFailed,                                            // a report could not be written
    Io(std::io::Error),
}

pub mod linux {
    pub const UDEV_RULE_UACCESS: &str;   // tools/udev/60-harmony.rules, harmony_hid.py:851
    pub const UDEV_RULE_PLUGDEV: &str;   // harmony_hid.py:852
    pub fn rule_installed() -> bool;
    pub fn install_rule() -> Result<(), UsbError>;   // an elevated action (6.2 item 1), never sudo in a terminal
}
```

Rules the module keeps:

1. It never retries a write burst after a refusal or a partial write: the caller decides (a half-written firmware image must never reach the updater, `tools/harmony_firmware.py:914-918`).
2. `Gone` stops every wait at once (usbfs `gone`, `harmony_hid.py:1291-1293`); a device that resets the bus on purpose (`/sys/reboot`, `finalize_reset`) is not an error to the caller who asked for it.
3. Sequence numbers run 1 to 126 and never 127 (7.2.2).
4. One `HidLink` per device at a time, inside this process; two processes cannot share the interface (Linux claim, macOS exclusive open).

#### 7.1.3 `hub`

Owns every Hub operation. Submodules and their sources:

| Submodule | Responsibility | Port source |
|---|---|---|
| `hub::status` | State over USB (sysinfo, Wi-Fi status) and over the LAN (stock port 8088 reachability, Harmony-NG `GET /api/status`) | `tools/usb_state.py`, `tools/set_wifi_usb.py` |
| `hub::wifi` | Read and set Wi-Fi over USB; check the computer reaches the Hub's address | `tools/set_wifi_usb.py` |
| `hub::access` | Install a first SSH key over USB on a Harmony-NG Hub that has none (`/sys/ssh/authorized_keys`) | `tools/set_wifi_usb.py:184-228` |
| `hub::root` | **Black box**: first access over USB | `tools/root_hub_usb.py`, ported as it is |
| `hub::root_lan` | **Black box**: first access over the network | `tools/root_hub_lan.py`, ported as it is |
| `hub::backup` | Stock backup (whole `/cache` and `/data`), configuration backup (Harmony-NG paths) | `root_hub_usb.py --backup-only` behaviour as documented, `tools/backup_hub.py` |
| `hub::system` | Detect the system (stock 2.6.31, 6.18 old layout, 6.18), switch to 6.18, update it, roll back | `tools/install_kernel6.py`, `tools/rollback_kernel6.py` |
| `hub::deploy` | Compare, upload what changed, restart services, check | `build/deploy_hub.py` |
| `hub::config_import` | Stock configuration import (7.3.4) | `tools/migrate_hub_configs.py` |
| `hub::restore` | Back to stock from the stock backup | `tools/restore_stock.py` (its USB root part is `hub::root`) |

```rust
// status
pub fn usb_status(link: &mut HidLink) -> Result<HubUsbStatus, HubError>;
pub struct HubUsbStatus { pub kind: DeviceKind, pub skin: Option<Skin>, pub fw: Option<FwVersion>,
                          pub fw_newest_known: Option<FwVersion>, pub wifi: WifiStatus }
pub fn lan_status(addr: IpAddr) -> Result<HubLanStatus, HubError>;   // stock or Harmony-NG, version, unit id when known

// wifi
pub struct WifiStatus { pub state: WifiState, pub ssid: Option<String>, pub address: Option<Ipv4Addr>,
                        pub last_usb_error: Option<String>, pub firmware: Option<String> }
pub enum WifiState { Connected, Connecting, Failed, NotConfigured, Unknown(String) }
pub struct WifiCredentials { pub ssid: String, pub secret: Secret<String>, pub encryption: Encryption }
pub enum Encryption { Wpa2Psk, WpaPsk, None }
pub fn wifi_status(link: &mut HidLink, wait: Duration) -> Result<WifiStatus, HubError>;  // reopens while the Hub is silent
pub fn set_wifi(link: &mut HidLink, c: &WifiCredentials, wait: Duration) -> Result<WifiStatus, HubError>;
pub fn lan_reachable(addr: Ipv4Addr) -> Reachability;   // TCP 8088 or 22 from this computer

// access (Harmony-NG Hubs only: the stock service refuses it)
pub fn install_first_key_usb(link: &mut HidLink, key: &PublicKey) -> Result<(), HubError>;

// root and root_lan: black boxes, interface only (7.3.2, step M2.7)
pub struct RootInput<'a> { pub device: &'a UsbCandidate, pub key: &'a PublicKey, pub wifi: WifiReady }
pub struct RootLanInput<'a> { pub address: IpAddr, pub key: &'a PublicKey }
pub enum WifiReady { OnLan { address: Ipv4Addr }, SetFirst(WifiCredentials) }
pub struct RootOutput { pub address: IpAddr, pub host_key: HostKey, pub uptime_after: Duration,
                        pub restarted: bool, pub unit_id: Option<UnitId> }
pub fn root(input: RootInput) -> Result<RootOutput, RootError>;
pub fn root_lan(input: RootLanInput) -> Result<RootOutput, RootError>;

// backup
pub fn stock_backup(s: &Session, dest: &BackupDir) -> Result<StockBackup, HubError>;   // refuses a Hub that is no longer stock
pub fn config_backup(s: &Session, dest: &BackupDir) -> Result<ConfigBackup, HubError>;

// system
pub enum HubSystem { Stock2631, K6OldLayout, K6 }
pub fn detect(s: &Session) -> Result<HubSystem, HubError>;
pub fn plan_system(s: &Session, rel: &VerifiedRelease) -> Result<SystemPlan, HubError>;  // room, what differs
pub fn apply_system(s: &Session, plan: SystemPlan) -> Result<PartitionBackup, HubError>; // returns the switch backup
pub fn wait_back(addr: IpAddr, expect: HubSystem, limit: Duration) -> Result<Session, HubError>;
pub fn rollback(s: &Session, backup: &PartitionBackup, opts: RollbackOpts) -> Result<(), HubError>;

// deploy
pub fn plan_deploy(s: &Session, rel: &VerifiedRelease) -> Result<DeployPlan, HubError>;  // per file: local and Hub hashes
pub fn apply_deploy(s: &Session, plan: &DeployPlan) -> Result<DeployOutcome, HubError>;
pub fn restart_services(s: &Session) -> Result<ServicePids, HubError>;   // waits for a new hub_daemon (60 s)
```

`HubError` carries a kind that maps to an exit code (7.4): `NotOnUsb`, `UsbAccess`, `NotAnswering`, `Refused`, `Unreachable`, `Precondition { check }`, `Verification { check }`, `NoRoom { need_kb, free_kb }`, `Busy` (an update or `safe_reboot.sh` runs on the Hub, `install_kernel6.py:351-357`), `HostKeyChanged`, `Ssh(..)`, `Interrupted`.

#### 7.1.4 `remote`

Owns every remote operation over USB (HID before the first access, the USB network after it) and the pairing with a Hub.

| Submodule | Responsibility | Port source |
|---|---|---|
| `remote::status` | State over USB HID (skin, firmware) and over the USB network | `tools/usb_state.py` |
| `remote::unlock` | **Black box**: first access | step 1 of `remote/setup_remote.py`, ported as it is |
| `remote::usbnet` | The computer's side of the USB network: find the adapter, the Windows RNDIS driver, the host address 192.168.2.x | `tools/usb_state.py:96-300`, `tools/setup_remote_driver.ps1` |
| `remote::backup` | Stock backup (`/data`, `/opt/luadraws`, `/etc`) with a BusyBox staged in RAM | `remote/setup_remote.py` (`backup_remote`) |
| `remote::deploy` | Runtime deploy with the watchdog kept fed | `remote/deploy_remote.py` |
| `remote::system` | Linux 6.18 on the remote: install, update, roll back | `tools/install_remote_kernel6.py`, `tools/rollback_remote_kernel6.py` |
| `remote::pair` | RF pairing with a Harmony-NG Hub | `docs/FIRST_INSTALL_REMOTE.md` section 5, `docs/API.md` (`/api/rf/pair`, `/api/rf/unpair`, `/api/rf/status`) |

```rust
pub struct UnlockInput<'a> { pub device: &'a UsbCandidate, pub key: &'a PublicKey }
pub struct UnlockOutput { pub address: IpAddr /* 192.168.2.1 */, pub host_key: HostKey,
                          pub uptime_after: Duration, pub unit_id: Option<UnitId> }
pub fn unlock(input: UnlockInput) -> Result<UnlockOutput, UnlockError>;   // black box

pub struct UsbNetState { pub adapter: Option<String>, pub host_address: Option<Ipv4Addr>,
                         pub address_ok: bool, pub driver: DriverState, pub ssh_open: bool }
pub fn usbnet_state() -> UsbNetState;
pub fn usbnet_prepare(state: &UsbNetState) -> Result<UsbNetState, RemoteError>;  // an elevated action on Windows (6.2 item 1)

pub enum PowerSource { Usb, UsbCharge, WallAdapter, Cradle, Battery, Unknown(String) }
pub fn power_source(s: &Session) -> Result<PowerSource, RemoteError>;

pub fn stock_backup(s: &Session, dest: &BackupDir) -> Result<RemoteBackup, RemoteError>;
pub fn plan_deploy(s: &Session, rel: &VerifiedRelease) -> Result<RemoteDeployPlan, RemoteError>;
pub fn apply_deploy(s: &Session, plan: &RemoteDeployPlan) -> Result<RemoteDeployOutcome, RemoteError>;
pub fn pair(hub: &HubApi, remote: &Session, slot: u8) -> Result<PairOutcome, RemoteError>;
```

#### 7.1.5 `stock_fw`

Owns the Logitech side: the newest known firmware per skin, the query to Logitech's update service, the download, the `.hfw2` bundle (a zip with `Description.xml`), the skin check and the flash over `usb`. Port source: `tools/harmony_firmware.py`.

```rust
pub fn newest_known(skin: Skin) -> Option<FwVersion>;      // KNOWN_LATEST_FIRMWARE, harmony_firmware.py:114-127
pub fn query(skin: Skin, timeout: Duration) -> Result<Option<FirmwareInfo>, ServiceError>;
pub fn download(info: &FirmwareInfo, cache: &Path) -> Result<PathBuf, ServiceError>;
pub fn open_bundle(path: &Path) -> Result<Bundle, BundleError>;  // intended skins, files, order, reset flags
pub fn check_for(bundle: &Bundle, skin: Option<Skin>, fallback: Option<Skin>) -> Result<(), SkinMismatch>;
pub fn flash(link: HidLink, bundle: &Bundle) -> Result<FlashOutcome, FlashError>;   // consumes the link: the device leaves the bus
```

Logitech's update service stopped answering in December 2026 (`harmony_firmware.py:111-112`). So `newest_known` decides "up to date" without any network call; `query` has a short time limit and its failure is never fatal to a flow; a bundle can always come from a file the user points to.

### 7.2 Device facts the library keeps

#### 7.2.1 USB ids

| Id | What | Source |
|---|---|---|
| 046D:C129 | Harmony Hub (stock USB service; also a Harmony-NG 6.18 Hub's USB setup) | `harmony_hid.py:29-30`, `FIRST_INSTALL_HUB.md:363` |
| 046D:C12B | Touchscreen remote in USB HID mode (Elite, Ultimate, Touch, 950) | `harmony_hid.py:36` |
| 046D:C132 | Listed as the Harmony Pro 2400 Hub, but also accepted for a remote; which device enumerates with it is not verified on hardware. The id never decides the model: the skin does | `harmony_hid.py:31-35` |
| 0525:A4A2, 050D:010D, and C12B/C132 in gadget mode | The remote's USB network after the first access | `usb_state.py:30-35` |

The Linux kernel binds no driver to 046D:C110 to C14F (`hid_ignore()`), so there is no hidraw node: the library opens `/dev/bus/usb/BBB/DDD` through usbfs, claims the HID interface, takes the endpoints from sysfs `descriptors` (interrupt IN 0x81, interrupt OUT 0x02, 64 bytes on the Hub), and uses SET_REPORT on endpoint 0 when a device has no interrupt OUT (`harmony_hid.py:507-520`, `tests/test_hid_usbfs.py`). The Harmony Pro 2400's micro-USB is power only (`FIRST_INSTALL_HUB.md:10`): it never shows on USB, and only `hub::root_lan` reaches it.

#### 7.2.2 HID frames

- Reports are 64 bytes. On Windows and hidraw they carry a leading report id 0x00 (65 bytes); on the wire through usbfs there is none (`harmony_hid.py:40`, `:520`).
- **Command frame**: `FF <cmd> <seq & 0x7F> <param count & 0x3F> <params...>`, split over 64-byte frames (`harmony_hid.py:115-127`). Parameters: byte `01 xx`, word `02 xx xx`, dword big endian `04 xx xx xx xx`, string `80 <ascii> 00`.
- **Data frame**: `00 <len> <up to 62 bytes>` (`:130-142`).
- **Sequence**: 1 to 126. A success answer carries the sequence with bit 7 set in byte 2, so sequence 127 would read as 0xFF, the refusal marker (`:52-70`, `:1283-1288`).
- **Refusal**: `FF <cmd> FF 01 01 <code>` or `FF <cmd> FF 02 01 <code> 01 <handle>`; codes 0x04 unknown handle, 0x0B not offered by this device, 0x0C request not understood, 0x0D too many open files (`:43-86`).
- **Commands used**: 0x01 open (path, mode `W` or `R`, size for `W`); the reply to a read open has the handle in byte 5 and the size big endian in bytes 7 to 10. 0x03 write burst (handle, count of reports including the command frame; a word big endian, or one byte for the Wi-Fi and key files), followed by the data frames, acknowledged once per burst. 0x04 read (handle, frames wanted); answers are data frames, `FE` ends, `FF` frames are skipped. 0x06 checksum (handle, 01, type, seed, offset, length, expected); the reply holds `m` for a match and `u` for a handoff to the boot loader. 0x07 close. 0xFF with 0x66 resets the device's file state, with 0x00 hands over to the boot loader (`:1330-1647`).
- **Timeouts the Python tools use** (start values, to tune on hardware): write of one report 5 s with one retry (Windows); command 5 s; open 15 s; read 15 s per burst; checksum 30 s; Wi-Fi file: open 60 s, write 100 s, close 30 s.

#### 7.2.3 Device files used for status and Wi-Fi

| Path | Read | Write | Who answers |
|---|---|---|---|
| `/sys/sysinfo` (fallback `/rf/deviceinfo`) | key,value lines (also `=` or space separated, NUL separated chunks): `fw_ver` or `sw_version`, `skin` as `0x6A` or `106` | | Stock Hub, stock remote; Harmony-NG Hub |
| `/sys/wifi/connect` | `connect_status`, `ssid`, `ip_address`, `error_code`, `firmware` | `ssid,<name>\npassword,<pw>\nencryption,<type>\n` with `<type>` one of `WPA2-PSK`, `WPA-PSK`, `NONE`; no CR, LF or NUL in any value | Stock Hub; Harmony-NG Hub (`hub_util usbwifi`, which tests the network first and keeps the old settings when it fails) |
| `/sys/reboot` | | `reboot` (the device then leaves the bus) | Stock and Harmony-NG |
| `/sys/ssh/authorized_keys` | | one `ssh-ed25519` line; refused with 0x0B when a key is already there or the setup is off, 0x0C for a bad key | Harmony-NG Hub only |
| firmware image paths | | from the bundle's `Description.xml` | Stock boot path of the flash (7.3.2, M2.3) |

Behaviour the library must expect (`tools/set_wifi_usb.py`): right after the OS set the USB device up again, the Hub may not answer for about a minute: close, find and open again every 5 s for up to 60 s (`:37-40`, `:61-84`). Harmony-NG reports `failed` for 2 minutes after a failed USB attempt while it goes back to its previous network (`:95-101`). Only 2.4 GHz networks work. The Hub tests the network for up to about 15 s before it answers the status.

The first-access steps use this transport too; the files and requests they use are part of their black box and not listed here.

#### 7.2.4 Skins and stock firmware

| Skin | Model | Newest known firmware | Source |
|---|---|---|---|
| 97 | Harmony Hub | 4.15.600 | `harmony_firmware.py:82-127` |
| 106 | Harmony Hub (Creemore), its own image of the same version | 4.15.600 | |
| 115 | Harmony Pro Hub (2400) | 10.0.230 | |
| 116 | Harmony Pro Remote (2400) | 10.0.215 | |
| 99, 100, 102, 105, 108, 111, 112 | Touchscreen remotes | 4.15.330 (one bundle for all) | |

A remote skin without its own bundle gets the bundle of another remote skin on purpose (fallback list 111, 112, 102, 105, 99); every other mismatch between the device's skin and the bundle's intended skins is refused (`:779-800`). A skin that cannot be read is refused too.

#### 7.2.5 Rules on the devices

These hold in every command the library sends (`.agents/rules/embedded_devices.md`, design section 7):

1. **`kill -9` only** (`killall -9 <name>`, `kill -9 <pid>`); plain `kill` fails on these devices. Before starting anything that touches `/dev/rfspi`, input devices, I2C or serial, the old instances are killed.
2. **One process on `/dev/rfspi`** on the Hub (the radio and the NOR flash share the SPI bus; two processes freeze the CPU). The kernel write stops `hub_rf` first (`install_kernel6.py:581`).
3. **No `head`, `tail` or `grep -E`**: use `cat`, `sed`, `grep`, `awk`. Never read a whole large log in `awk` or `sort` on the Hub: its RAM is small, and the kernel then stops the Harmony-NG services.
4. **Dropbear without SFTP**: files go over `cat` on exec channels (6.4 item 1); the library does not use `scp`.
5. **BusyBox limits**: the stock BusyBox 1.13.4 has no `tar`, no `df`, no `ls -R`, no `basename`, no `sha256sum` (Hub); the remote's has no `tar`, `sort`, `df`, `wc`. A project BusyBox is staged in `/tmp` (RAM, never flash) for the run and removed after. On a stock kernel it must be the 2017.05 build (32-bit time); the 6.18 rescue BusyBox cannot read files there (`FIRST_INSTALL_HUB.md:57`, `backup_hub.py:250-262`). On a stock Hub `/tmp` reports 0 KB total, so its free room is unknown, not zero (`deploy_hub.py:109-124`).
6. **Uploads land beside the old file** (`<path>.new`), are checked with `md5sum`, then moved into place. The programs, scripts, libraries, `VERSION`, the platform mark (`/data/harmony/platform`) and `config/` of a deploy move together: only once all of them are there, with the list `/data/harmony/install_switch` that `finish_install.sh` finishes after a cut (`install_programs()` in `deploy_hub.py`; `finish_install.sh` and `init.sh` first in the list, so that a Hub from before it is safe too). They are never replaced in place: when the new copies do not all fit beside the installed files, the deploy is refused before anything is uploaded. The room asked for is, for each changed file, its `gzip` size plus a quarter plus 128 bytes (its real size when that is smaller), then 64 KB, then four erase blocks of the `data` partition (256 KB when `/proc/mtd` does not tell); a free space the Hub cannot tell is not checked. Any other file that does not fit beside the old one is replaced in place only after a full copy sits in `/tmp` (`deploy_file_if_changed()`). The data partition is 5 MB on a stock Hub, about 10 MB after the 6.18 switch.
7. **Flush before any restart** (`sync`, or `/cache/bin/busybox sync`), and check that `/bin/sh -c true` still runs (`deploy_hub.py:760-770`).
8. **No restart while the kernel partition is incomplete** (`/tmp/harmony_kernel_incomplete`), nor while `update.sh apply` or `safe_reboot.sh` runs (`deploy_hub.py:304-307`, `install_kernel6.py:351-357`).
9. **Ed25519 user key present before a Dropbear that takes only Ed25519 is installed**, else the next restart locks root out (`deploy_hub.py:128-146`).

#### 7.2.6 The remote's watchdog and power

1. The remote has a hardware watchdog (DaVinci) with a **10 s heartbeat that cannot be stopped once armed**. `remote_ui` feeds it. While files are uploaded, `remote_ui` keeps running; the runtime is stopped and started in **one short command** at the end, so the watchdog goes unfed for a few seconds only (`deploy_remote.py:487-491`, `:624-640`).
2. If anything still holds `/dev/watchdog` after the stop (an old `remote_ui` let `dropbear` inherit it), a new `remote_ui` cannot open it and the board resets a few seconds later: the deploy reboots cleanly instead (`:636-640`). The library keeps this test (any process with `watchdog` among its open files).
3. A deploy that failed half way never restarts the runtime: the running `remote_ui` keeps feeding the watchdog, and a second run uploads what still differs (`:555-560`).
4. **No reboot on battery**: a hardware reset on battery switches the remote off (`docs/REMOTE.md:485-486`). Before any reboot the library reads `/sys/bus/i2c/devices/1-0048/tps6507x-juniper/powersource` (`payload/source/remote/remote_power.c:98`) and reboots only on external power (`cradle`, `usb`, `wall_adapter` or `usb_charge`); otherwise it restarts `remote_ui` or stops and asks for the cable. A remote on the USB cable is normally on `usb`; the check stays because the value is what decides.
5. On battery the remote suspends 2 s after its screen blanks by default (`docs/REMOTE.md:274-276`); on USB it does not. A flow that loses the remote's network while it is on battery reports "the remote may be asleep: press a key", not a failure of the device.

#### 7.2.7 Addresses

| Address | What |
|---|---|
| Hub's Wi-Fi address | From its Wi-Fi status over USB, or from the user; stock port 8088, SSH 22, Harmony-NG 8089 |
| 192.168.7.1 | A Harmony-NG 6.18 Hub's USB network after a hardware factory reset (`FIRST_INSTALL_HUB.md:363-366`) |
| 192.168.2.1 | Every remote after the first access; the computer takes 192.168.2.2, or the next free host address when other adapters hold it (`usb_state.py:163-166`) |

### 7.3 The steps

Each step has the parts of 2.1. Below, **Run** is the action, **Verify** its check, **Writes** the class of 2.1 and what the journal names before and after (2.2 rule 2), **Observe** what `observe` reads for a step that writes (2.4), and **Way back** `automatic` or `manual`. A step marked **no checkpoint** calls no `cx.checkpoint()` inside its action (2.2 rule 6): a cancel waits until the action ends. Step ids are unique in their flow; the M numbers are labels of this section only.

The flows (2.5) and their steps, in order:

| Flow | Steps |
|---|---|
| `hub_status` (M1, `hng hub status --usb`) | `usb_find`, `usb_open`, `hub_usb_status` |
| `usb_access` (M1.4, Linux only, offered by the code 7 message) | `usb_rule_install` |
| `hub_install` (M2 and the device half of M3) | `hub_find`, `stock_fw_check`, `stock_fw_flash`, `wifi_provision`, `lan_check`, `ssh_key`, `hub_root` (or `hub_root_lan`), `stock_backup`, `system_detect`, `power_confirm`, `partition_backup`, `make_room`, `stage_system`, `write_kernel`, `restart_wait`, `deploy`, `import_read`, `import_convert`, `import_preview`, `import_write`, `import_report` |
| `hub_update` (a Harmony-NG Hub over the LAN, 7.3.3) | `system_detect`, `config_backup`, `compare_system`, then `make_room` to `restart_wait` for what differs, `deploy` |
| `hub_recover` | `system_rollback` (M3.9) |
| `hub_reset_access` (M3.15, a 6.18 Hub after its hardware factory reset) | `usb_find`, `usb_open`, `ssh_key`, `usb_key_install`, `reset_host_key`, `deploy` |
| `remote_install` (M5) | `remote_find`, `stock_fw_check`, `stock_fw_flash`, `remote_unlock`, `usbnet_prepare`, `stock_backup`, `remote_deploy` |
| `remote_system` (M5.7) | the steps of `tools/install_remote_kernel6.py`, split when ported (7.3.5) |
| `remote_pair` (M5.8) | `remote_pair` (6.3 item 3) |
| `host_key_confirm` (7.3.6, offered by every code 16 message) | `host_key_confirm` |

Steps that only read or only ask (`usb_find`, `usb_open`, `hub_usb_status`, `stock_fw_check`, `lan_check`, `system_detect`, `compare_system`, `power_confirm`, `import_read`, `import_convert`, `import_preview`) write `nothing`, and their way back is not listed.

#### 7.3.1 M1: USB status (`hub_status`)

**M1.1 `usb_find`**
- Preconditions: none. On Linux, the udev rule is not required to find the device (sysfs is readable without it).
- Run: `usb::probe` for the Hub ids (C129, C132).
- Verify: one of the three outcomes of 7.5, with its record.

**M1.2 `usb_open`**
- Preconditions: M1.1 found a device.
- Run: open the HID interface. On Linux without access, stop with `usb_access_denied` (7): its message names the flow `usb_access` (M1.4), which installs the udev rule, and the user runs `hub_status` again after it.
- Verify: the link is open.
- Writes: `nothing`. The udev rule is a flow of its own, so `hub_status` stays a flow that runs beside an open run (2.4).

**M1.3 `hub_usb_status`**
- Preconditions: an open link.
- Run: read `/sys/sysinfo`, then `/sys/wifi/connect`, reopening for up to 60 s while the Hub is silent.
- Verify: skin and firmware version read; Wi-Fi state read. A Hub that never answers in 60 s is state C (7.5).
- Output: model from the skin, firmware and the newest known for that skin (no network call when they match), Wi-Fi state and address, the USB record. As a flow, `hub_status` prints text lines, or with `--json` the JSON Lines of section 3, with the status object in the `step_finished` of `hub_usb_status` (6.2 item 8).

**M1.4 `usb_rule_install`** (the flow `usb_access`, Linux only)
- Preconditions: Linux.
- Lock: the device lock (2.2 rule 4) of the unit id that the stopped Continue gives it, when the caller has one; else the provisional key of 2.3, the Hub's USB location, which `usb_find` lists without opening the device. The flow is offered only for a Hub on USB (the code 7 message, 7.5), so a location is always there. It runs beside an open run either way (2.4), so this only decides which lock it holds.
- Run: the elevated action of 2.7: one `confirm` marked as needing the administrator, then `usb::linux::install_rule()` through `pkexec`, which writes `UDEV_RULE_UACCESS` to its file and reloads the udev rules. A Hub plugged in before the rule must be plugged in again: the step says so, and the CLI prints both rule lines and the file path, as `usb_open_failure_message()` does (`harmony_hid.py:856-890`).
- Verify: the rule file holds the rule text. The open itself is checked when the user runs `hub_status` again.
- Writes: `usb_rule`, the rule file; the journal names its path and content.
- Observe: `usb::linux::rule_installed()`: a rule already installed makes the step `done` (the engine observes before it checks the preconditions, 2.2 rule 3), else `not_done`.
- Way back: manual: the app's uninstall removes the rule; nothing on the device.
- It writes only `usb_rule`, so it runs beside an open run (2.4, 7.7.15).

#### 7.3.2 M2: Wi-Fi over USB, first access, stock backup (`hub_install`)

**M2.1 `hub_find`**: M1.1 to M1.3 as one step.

**M2.2 `stock_fw_check`** (optional, open question 2 of design section 15; iranl in #360: always update)
- Preconditions: skin known.
- Run: compare with `newest_known`; only when they differ, ask the service with a short limit.
- Verify: an answer, or "unknown" with the reason (service unreachable is the normal case since December 2026).
- When the Hub is not on the newest known version and no bundle can be had (the service does not answer and the user points to no `.hfw2` file), the step warns that the stock firmware could not be updated and the flow goes on; a local `.hfw2` file is never required (decided 2026-12-14, 7.7 item 5).

**M2.3 `stock_fw_flash`** (only when the user chose it; **no checkpoint** once the first image write starts)
- Preconditions: a bundle (downloaded, cached or a local file) whose intended skins list the device's skin; the device on USB power from this computer; a `confirm` that names the risk (6.3 item 1).
- Run: reset the file state (FF 66); per image: open for writing with its size, write in bursts of 5 data frames, verify the checksum the bundle names, close; then hand over to the boot loader (FF 00) when any order element asks for a reset.
- Verify: every checksum answered "match"; then the device comes back on USB and `/sys/sysinfo` reports the bundle's version.
- Writes: `flash`; the journal names the bundle file, its SHA-256, the device's skin and version before the first write, and the handoff after.
- Observe: `/sys/sysinfo` reports the bundle's version (`done`) or the old one (`not_done`); a device that is not back on USB is `unknown`.
- Way back: manual. When a write or a checksum fails, no handoff is sent and the device keeps its firmware (`harmony_firmware.py:914-936`). After a handoff the documented recovery is the device's hardware factory reset, then the flash again. This step runs before any backup is possible (6.3 items 1 and 2).

**M2.4 `wifi_provision`** (only when the Hub is not connected)
- Preconditions: the user gave the network name (`text` or `choice` prompt) and the password (`secret` prompt, 2.6); encryption one of the three; no CR, LF or NUL.
- Run: write `/sys/wifi/connect` once; then read the status every 2 s for up to 40 s.
- Verify: `connected` with an address that is not 0.0.0.0. `failed` ends the step with the Hub's reason ("check the name and password, 2.4 GHz networks only").
- Writes: `device`; the journal says the Wi-Fi was set, never the password; the network name is a `Personal` value (5.1), hashed in the report by default (5.3).
- Observe: the Wi-Fi status is `connected` with an address.
- Way back: a Harmony-NG Hub keeps its previous settings by itself when the test fails. On a stock Hub it is manual: set them again over USB, or the hardware factory reset.

**M2.5 `lan_check`**
- Preconditions: the Hub's address.
- Run: TCP connect to 8088 or 22 from this computer, a few tries.
- Verify: one port answers. When neither does, stop: "this computer cannot reach the Hub at `<address>`; both must be on the same network (guest networks and AP isolation block this)".

**M2.6 `ssh_key`**
- Run: create the app's Ed25519 key for this device, or take the one the user names (Ed25519 only).
- Verify: the key file reads back, its public part is a valid `ssh-ed25519` line.
- Writes: `computer`; the journal names the key file path and the fingerprint, never the private key.
- Observe: the key file exists and its public part is valid.
- Way back: manual: the key stays; it is harmless without a device that trusts it.

**M2.7 `hub_root`** (black box, port of `tools/root_hub_usb.py`; **no checkpoint**)
- Inputs: the device found in M2.1, the public key of M2.6, the Wi-Fi state of M2.4 and M2.5 (on the LAN with an address, or credentials to set first).
- Output: SSH with the user's key works at the Hub's address, and the system that answers is the restarted Hub: its uptime (`/proc/uptime`) is shorter than the time since the step started. The host key is recorded for the unit id.
- Errors: `NotStock` (the Hub already runs Harmony-NG or another first-access state), `WrongModel`, `Unreachable` (the computer cannot reach the Hub's address), `NotBack` (no SSH within the limit after the restart), `SshRefused`, `Interrupted`.
- Writes: `flash` (its result survives a restart); the journal names the USB location or unit, the address and the key fingerprint before, and the address, host key fingerprint and uptime after.
- Observe: `done` when SSH with the user's key works and the unit answering is the one in the journal. What a cut first access leaves is inside the black box, so anything else is `unknown`.
- Way back: manual: the Hub's hardware factory reset (hold Pair/Reset while plugging the USB cable in, 15 to 20 s until the LED flashes red fast, `FIRST_INSTALL_HUB.md:357-363`): a stock-kernel Hub boots its untouched stock firmware again (6.3 items 1 and 2).
- The network variant `hub_root_lan` (port of `tools/root_hub_lan.py`) has the same output, observe and way back; its input is the Hub's address instead of the USB device. Whether it restarts the Hub is its own business: its check is "SSH with the user's key works and the unit answering is the one named in the journal". On the Pro 2400, whose `/` is read-only, the SSH it starts lasts only until the Hub restarts, until Harmony-NG is deployed (`docs/FIRST_INSTALL_HUB.md`, Step 2.3): no step between `hub_root_lan` and the deploy may restart the Hub, and a session lost there is not a failed root. Its Observe tells them apart: when SSH with the user's key does not answer but the Hub still answers as stock on the LAN (port 5222 or 8088), the session was lost: `not_done`, and the step runs again, as Step 2.3 runs the tool again on a Hub that lost it; anything else stays `unknown`. A Continue after such a restart observes `hub_root_lan` again even when the journal marks it verified, since its result does not survive the restart; the engine gets that rule (2.4) with `hub_install` on the Pro 2400.

**M2.8 `stock_backup`**
- Preconditions: SSH works; the Hub is still stock (no Harmony-NG in `/data`, not the 6.18 system), else stop with "no longer stock: this backup cannot be taken any more" (`FIRST_INSTALL_HUB.md:117`); free room on this computer.
- Run: stage the 2017.05 BusyBox in `/tmp`, run it once (`busybox tar` answers) before use, stream `tar -cf - /cache /data` to a local file, remove `/tmp/busybox`.
- Verify: the archive ends with a complete tar trailer and lists the expected top folders. A first stock backup of a unit is kept as golden and never replaced.
- Writes: `computer`, the archive with its SHA-256 (6.2 item 5); on the device only `/tmp`, never flash.
- Observe: the archive is on this computer, complete, with the SHA-256 the journal names.
- Way back: automatic: remove a partial archive. This step is the backup of 2.2 rule 1 for the steps after it.

#### 7.3.3 M3, device half: 6.18 install, deploy, update (`hub_install`, `hub_update`, `hub_recover`)

**M3.1 `system_detect`**
- Run: `uname -r` and `/proc/mtd`: stock 2.6.31 (data and cache partitions), 6.18 with the old layout, 6.18 with one data partition (`install_kernel6.py:159-167`); read the unit id.
- Verify: one of the three; anything else stops.

**M3.2 `power_confirm`**: a `confirm` that names the risk: the kernel write and the first boot must not lose power; a battery-backed supply is advised (`FIRST_INSTALL_HUB.md:291-292`). Declined: the run ends as `cancelled`, exit code 17 (7.4).

**M3.3 `partition_backup`** (stock or old layout)
- Preconditions: Harmony-NG and stock services stopped (a live daemon changes a partition between the read and the check, `install_kernel6.py:668-671`); room on this computer for about 16 MB.
- Run: read `kernel`, `kernel2`, `root`, `mfg`, `data`, `cache` from the Hub, each checked with `md5sum` on both ends; mark the backup on the Hub (`/tmp/k6_backup_done`).
- Verify: every file present with its MD5; the set is complete.
- Writes: `device` (the services are stopped) and `computer` (the backup folder, each file with its SHA-256).
- Observe: the set is complete on this computer and the mark is on the Hub.
- Way back: automatic: start the services again.

**M3.4 `make_room`**
- Preconditions: the room estimate fits (free space plus about half of the removable files; the half is an estimate, `FIRST_INSTALL_HUB.md:305`).
- Run: remove stock-era Harmony-NG files (the deploy puts them back).
- Writes: `device`; the journal names each removed file.
- Observe: none of the files the plan removes is left on the Hub.
- Way back: automatic: the deploy (M3.8) or `system_rollback` puts the files back.

**M3.5 `stage_system`**
- Run: stage the root file system image, the rescue scripts and BusyBox, the kernel module packages, and the PSKEY firmware copies from the stock root.
- Verify: each staged file's MD5 on the Hub.
- Writes: `device`; the journal names each staged file with its MD5.
- Observe: a staged file with the right MD5 is kept (a second run does not stage it again).
- Way back: automatic: a rerun or `system_rollback` removes the staged files.

**M3.6 `write_kernel`** (**no checkpoint**)
- Preconditions: M3.3 complete in this run, or a complete earlier backup of the same Hub boot (6.3 item 2); staging checked; no update or reboot running.
- Run: stop `hub_rf` and `hub_btstack` (`killall -9`), write the kernel through the static `hub_util` in `/tmp`.
- Verify: the tool's result says "written" or "wrote nothing"; on any other result, do not restart, run again at once.
- Writes: `flash`, the kernel partition; the journal entries before and after carry the incomplete mark.
- Observe: the kernel partition equals the release image (SHA-256 of the partition, as `install_kernel6.py:191-198` reads it on the 6.18 system).
- Way back: "wrote nothing" leaves the old kernel; otherwise automatic: `system_rollback` with the M3.3 backup. A Hub that no longer boots needs the serial recovery (`OFFLINE_UNBRICK_AND_ROOT_GUIDE.md` section 6), which the app names and does not automate.

**M3.7 `restart_wait`**
- Run: flush, restart (detached, 6.4 item 4), wait up to several minutes (the first boot writes the root file system), with progress in `seconds` (6.1).
- Verify: `uname -r` is 6.18, one data partition, root mounted as overlay (`install_kernel6.py:620-640`), uptime shorter than the time since the restart.
- Writes: `device` (the restart).
- Observe: the checks of Verify.
- Way back: as M3.6.

**M3.8 `deploy`**
- Preconditions: a verified release whose platform matches the Hub's system (6.5 item 1); an Ed25519 user key in root's `authorized_keys` before the Ed25519-only Dropbear is installed; a configuration backup (`config_backup`) when the Hub already has a Harmony-NG configuration.
- Run: hash the Hub's files (`md5sum`), upload only what differs (7.2.5 rule 6), purge obsolete assets, restart the services (`init.sh restart`). The stock configuration import (7.3.4) follows as its own steps when the Hub has no configuration.
- Verify: a new `hub_daemon` within 60 s (`deploy_hub.py:681-702`), `GET /api/status` answers with the release's version, the web UI answers.
- Writes: `device`; the journal names each file replaced with its path, old and new MD5.
- Observe: every file of the plan has the release's MD5 on the Hub.
- Way back: an early end starts the services again by itself (`deploy()` in `deploy_hub.py`), except when a new file could not be renamed: they stay stopped, rather than start on a mix, until the Hub restarts and finishes the switch. The rest is manual: the configuration backup, or deploy the previous release.

**`hub_update`** (a Harmony-NG Hub, over the LAN): `system_detect`, `config_backup`, then `compare_system`: compare the kernel and root partitions with the release images by SHA-256 (nothing written when both match), `make_room` to `restart_wait` only for what differs, then `deploy`. Way back: `system_rollback` (to stock, from the switch backup), or the previous release.

**`config_backup`**: the Harmony-NG configuration to this computer (`hub::backup`). Writes: `computer`, the archive with its SHA-256. Observe: the archive is complete on this computer.

**M3.9 `system_rollback`** (`hub_recover`; **no checkpoint**): copy the backup's partitions to the Hub's RAM, write them with the static `hub_util`, restart, wait for the stock kernel (`rollback_kernel6.py`). Writes: `flash`. Observe: the partitions equal the backup's. Way back: manual: the serial recovery when the write is cut (6.3 items 1 and 2).

**M3.15 `hub_reset_access`** (a flow of its own: a 6.18 Hub after its hardware factory reset)

The hardware factory reset of a 6.18 Hub erases the whole `data` partition, with its SSH host key and root's authorized keys, and boots the base system with the USB setup (`046D:C129`) and the USB network at 192.168.7.1 (`docs/FIRST_INSTALL_HUB.md:363-365`). This is the factory reset path of 6.4 item 5: the Hub's new host key replaces the recorded one without the fingerprint confirmation of 7.3.6, because the whole way in is the USB cable. The steps:
- `usb_find` and `usb_open` (M1.1, M1.2), then `ssh_key` (M2.6). Not M1.3: the base system's USB service answers only `/sys/wifi/connect` and `/sys/ssh/authorized_keys` and refuses every other file (`payload/source/usb_wifi.c:8-12`), `/sys/sysinfo` among them.
- `usb_key_install`: write the user's public key to `/sys/ssh/authorized_keys` over USB (`payload/source/usb_wifi.c:10`; the port of `set_ssh_key()` in `tools/set_wifi_usb.py`). The Hub takes it only when no `authorized_keys` exists, or replaces one installed over USB in the same boot (`usb_wifi.c:398-417`); otherwise it refuses, and the step stops with `device_refused` (14) and names 7.7.11. Writes: `device`; the journal names the key's fingerprint. Observe: a read of the file answers `present,1`. Way back: manual: the hardware factory reset again.
- `reset_host_key`: connect to 192.168.7.1 through the Hub's USB network with `NewHostKey::RecordLater`, log in, read the unit id as the identity check of 7.3.6 does, then record the host key the session holds, replacing the recorded one, in one rewrite of the records file (`Session::record_host_key`, under the records file lock of 6.4 item 5; `NewHostKey::RecordLater` says the record may replace another key, as for the first access). The journal moves from the provisional key into the unit id's folder here (2.3); when that folder holds an open run from before the reset, the move stops with `interrupted` (11) before anything is recorded under the unit id, and the user settles that run first. After a reset that erased the `data` partition, its Continue mostly fails, so the way out is Abandon (2.4 item 6), which this flow needs. Verify: a fresh connection (6.4 item 7) with `NewHostKey::Refuse` logs in and shows that key. Writes: `host_keys`; `intends` and `changed` name the unit id, the address and the old and new fingerprints. Observe: connect with `NewHostKey::RecordLater`, log in, read the unit id, then compare `Session::host_key()` with the key recorded under that id: equal: `done`; another key, or none: `not_done`; no connection or no login: `unknown`. A `RecordLater` connection records nothing, so the same connection serves the dry run, where the record becomes a `would`. Way back: manual: the old key is not kept, and the device has a new one anyway.
- `deploy` (M3.8): Harmony-NG again over 192.168.7.1. A user who wants the stock firmware back runs `hub_recover` instead, after `reset_host_key`.

A stock-kernel Hub or a remote after its hardware factory reset runs stock firmware again: `hub_install` or `remote_install` takes it, and their first access records the new key (6.4 item 5).

#### 7.3.4 M3: the stock configuration import

Ours, agreed with Triskae in #360. It turns the stock Logitech configuration (the devices, activities and button maps the user set up with the Logitech software) into Harmony-NG's configuration, so the Hub works with the same devices and activities after the install.

**Module.** The conversion is pure and has no device access: `hng-core::stock_config` (files in, configuration and report out, tested offline). Reading the stock files from a device and writing the result is `hub::config_import`, which calls it.

```rust
pub enum ImportSource { StockBackup(PathBuf), Hub(Session), Folder(PathBuf), LegacyBundle(PathBuf) }
pub struct StockFiles { /* DeviceList.json, ActivityList.json, MapList.json, the function list when present,
                           a Harmony-NG or codex config dir when present */ }
pub fn read_stock(src: &ImportSource) -> Result<StockFiles, ImportError>;

// stock_config: no I/O
pub fn convert(files: &StockFiles) -> Result<ImportPlan, ImportError>;
pub struct ImportPlan {
    pub devices: Json, pub activities: Json,
    pub slot_maps: [Option<Json>; 6],            // remote_slot1_map.json .. remote_slot6_map.json
    pub bt_remote_map: Option<Json>, pub settings: Option<Json>, pub mqtt: Option<Json>,
    pub id_changes: Vec<(String, String)>,       // device ids renumbered for the RF protocol
    pub report: ImportReport,
}
pub struct ImportReport { pub converted: Counts, pub left_out: Vec<LeftOut>, pub secrets: Vec<SecretFile> }
pub struct LeftOut { pub what: Item, pub name: String, pub reason: Reason }

// hub::config_import
pub fn preview(plan: &ImportPlan) -> ImportPreview;
pub fn write(s: &Session, plan: &ImportPlan) -> Result<WriteOutcome, ImportError>;
```

**M3.10 `import_read`**
- Preconditions: the Hub has no Harmony-NG configuration (`/data/harmony/config/devices.json` absent), or the user asked to replace it.
- Run: read the stock files from the Hub (`/data/resources`), else from the M2.8 stock backup on this computer. The backup matters: on a Hub whose `/data/resources` was emptied or lost, it is the only copy.
- Verify: `DeviceList.json` parses; `ActivityList.json` next to it (without it, devices only, with a note in the report).

**M3.11 `import_convert`**
- Run: `stock_config::convert`, the rules of `tools/migrate_hub_configs.py`: Logitech transport bitmask and each command's `TransportType` (1 IR, 32 Bluetooth, 64 network): a device left with more than one transport becomes a Combined device with IR first (a command name on two transports kept on both, the steps and keys naming it given `"transport": "ir"`), the network commands of a Roku become `roku-ecp` plugin commands without an address, commands of other transports (2 RF dongle, 8 classic Bluetooth, the network of other makers) left out and listed in `report/migration_dropped.json`, power and input features turned into power and input steps (input steps get 300 ms when stock has no delay), activity roles, number pad (FunctionGroupType 2) and gestures, the stock button names mapped to the Hub's names (`PrevChannel` is `Back`, `HomeControl1` to `HomeControl4` are `Ha1` to `Ha4`, `HomeControlPlus` and `HomeControlMinus` are `RockerUp` and `RockerDown`), at most 240 screen buttons per remote, device ids of more than 4 bytes renumbered (the RF protocol carries 4), every activity step checked against the device's commands.
- Verify: the output passes the same checks the Hub applies at load (`sanitize_devices_json`, `sanitize_activities_json`).

**M3.12 `import_preview`** (a `confirm`): shows the report before anything is written.
- Converted: counts of devices, activities, remote maps per slot, Bluetooth remote map, settings, MQTT; renumbered device ids, old to new.
- Left out, each with its reason (the warning texts of `migrate_hub_configs.py`, as message keys the app translates, 3.1): a stock transport not supported (migrated as IR or Bluetooth), a device migrated as Combined, commands of a transport not supported, network commands that need the plugin's address, an input not migrated, more remotes than the 6 RF slots, a button that starts an unknown activity, a command not found on its device, a stock key without a Hub button name, a function the Hub's remote support does not have, screen buttons over the limit (the first ones kept), a step command not found, the activity list missing, Bluetooth link keys not migrated (the devices must be paired again).
- Asks: "write this configuration to the Hub?" Declined: nothing written, the run ends as `cancelled`, exit code 17.

**M3.13 `import_write`**
- Preconditions: the user confirmed; a configuration backup when the Hub already had one.
- Run: upload each file as 7.2.5 rule 6, `devices.json` last, the first failed copy ends the upload (a Hub without `devices.json` imports again at the next run, `deploy_hub.py:487-505`); then restart the services.
- Verify: `GET /api/status` and the device and activity counts the Hub reports match the plan.
- Writes: `device`; the journal names each file written with its path and MD5.
- Observe: `devices.json` is on the Hub with the plan's MD5.
- Way back: automatic when a configuration backup exists (`config_backup`, restored the same way); otherwise remove the written files.

**M3.14 `import_report`**: the same report as the preview, saved next to the run's journal (`computer`). Files that can hold secrets (Wi-Fi passphrase, MQTT password, Bluetooth link keys, possible with a codex or legacy bundle source) are written readable by the user only and never copied into the report.

**Errors.** `NoStockConfig` (no `DeviceList.json` on the Hub or in the backup), `Unreadable { file, why }`, `ArchiveUnsafe` (a backup member outside its folder is refused, `migrate_hub_configs.py:1630-1640`), `ConvertFailed`, `WriteFailed { file }`, `Declined`.

**Coming with roadmap 3.14** (device inputs; on our branch `feat/device-inputs`, not on main yet): the import also writes each device's `inputs` list from its stock InputFeature (at most 32 entries, names of 1 to 63 bytes). An input whose earlier commands only close a menu keeps its last one (stock puts the command that selects the input last, as `TV` = Exit, Exit, InputTv); any other input of several commands that is a fixed sequence becomes a device macro, `Input <input>` (an Onkyo's `FM` = InputTuner, InputFM), which the input and the activities that select it name; inputs reached by walking a source menu, inputs without actions, with a command that was not migrated, and every input of a device that cycles through a Source key are left out with a reason. The report then lists those too.

#### 7.3.5 M5: remote (`remote_install`, `remote_system`, `remote_pair`)

**M5.1 `remote_find`**: `usb::probe` for C12B (and C132, decided by skin); `/sys/sysinfo` skin and firmware; or, after the first access, the USB network (M5.4) and SSH at 192.168.2.1.

**M5.2 `stock_fw_check` and `stock_fw_flash`**: as M2.2 and M2.3, with the remote skins and bundle.

**M5.3 `remote_unlock`** (black box, port of step 1 of `remote/setup_remote.py`; **no checkpoint**)
- Inputs: the remote on USB HID (M5.1), the public key (as M2.6).
- Output: the remote leaves USB HID mode, comes back as a USB network device, SSH with the user's key works at 192.168.2.1, and the remote's uptime is shorter than the time since the step started. The host key is recorded for its unit id (every remote has the same address).
- After it: the remote shows no working stock screen until the deploy (M5.6) runs (`FIRST_INSTALL_REMOTE.md:74`): the app says so and goes on.
- Errors: `NotStock`, `WrongModel`, `NoUsbNetwork` (the host side of M5.4 failed), `NotBack`, `SshRefused`, `Interrupted`.
- Writes: `flash` (its result survives a restart).
- Observe: `done` when SSH with the user's key works at 192.168.2.1 and the unit is the one in the journal; anything else is `unknown`, as for M2.7.
- Way back: manual: the remote's hardware factory reset: hold Menu and Off together for about 20 s, until the picture of a remote with a circular arrow stays on the screen (it flashes once first), `FIRST_INSTALL_REMOTE.md:207-219`. RF pairing with a Hub survives it (6.3 items 1 and 2).

**M5.4 `usbnet_prepare`** (runs inside M5.3 when the remote switches, and alone before later steps)
- Run: find the remote's network adapter; Windows: when the device is bound as a serial port or has a problem code (Code 28), install the RNDIS driver (an elevated action, 6.2 item 1); set 192.168.2.2/24, or the next free host address when another adapter holds .2 (also hidden Windows adapters of earlier remotes). macOS: the network service of the gadget (CDC-ECM support to verify, design section 5 and 7.7.1). Linux: the `usb` network interface.
- Verify: TCP 22 at 192.168.2.1 answers through that adapter (not routed elsewhere, `usb_state.py:71-88`).
- Writes: `computer`, the adapter's address and, on Windows, the driver.
- Observe: `usbnet_state()` has `address_ok` and `ssh_open`.
- Way back: automatic: remove the address; the driver stays.

**M5.5 `stock_backup`**: as M2.8 with `/data`, `/opt/luadraws`, `/etc` and the project's ARM BusyBox in `/tmp`; the first is kept as golden. Must pass before M5.6 writes anything.

**M5.6 `remote_deploy`**
- Preconditions: M5.5 done; an Ed25519 key in root's `authorized_keys`; `/data` has room.
- Run: hash, upload beside the old files and move into place while `remote_ui` runs (7.2.6); flush; then stop and start the runtime in one command (**no checkpoint** from the stop to the start); reboot instead when the watchdog is still held, and only on external power (cradle, USB port or wall charger).
- Verify: a new `remote_ui` runs (or the remote is back after the reboot with a shorter uptime), and the same `remote_ui` process is still running after the watchdog's 10 s window (7.7.4), and that process runs the deployed program: `/proc/<pid>/exe` is `/data/remote_ui`. `remote_watchdog.sh` restarts a crashed `remote_ui` after 2 s and, after 3 or 4 crashes, starts `/data/remote_ui.bak` or `/data/remote_ui.static` through a link named `remote_ui`, so a crash does not always reset the remote, and `pidof remote_ui` alone does not tell the deployed program from a fallback. `remote_ui` has no socket or ready file to ask.
- Writes: `device`; the journal names each file replaced.
- Observe: every file of the plan has the release's MD5 on the remote.
- Way back: a partial upload leaves the old runtime running (no restart); the full way back is manual: the software factory reset (`factory_reset.sh`, `docs/FIRST_INSTALL_REMOTE.md:221-234`) or the hardware one.

**M5.7 `remote_system`** (6.18, experimental on the remote): backup of every UBI volume (about 120 MB, 10 to 40 minutes over USB), files to `kernel6/`, kernel write, wait for the new system, confirm it (`install_remote_kernel6.py`). We split it into steps when we port it; the kernel write has no checkpoint and writes `flash`, after the volume backup of the same run. Way back: automatic, `rollback_remote_kernel6.py` (from the backup, the kept stock kernel, or `kernel2`); manual, Menu and Off.

**M5.8 `remote_pair`**
- Preconditions: a Harmony-NG Hub reachable with an admin login or token; a free or chosen slot (1 to 6).
- Run: open pairing on the Hub (`POST /api/rf/pair`, slot, 30 s window), then start pairing on the remote (today the user taps Settings, SYSTEM, RF Pairing & Link, Start Pairing to Hub, an `action` prompt closed by the check, 6.2 item 2; the remote also accepts `/tmp/trigger_rf_pair` over SSH, `payload/source/remote/remote_main.c:909`).
- Verify: `GET /api/rf/status` shows the slot with the remote's id and in sync.
- Writes: `device`, the Hub's slot; the journal names the slot and the remote's id. This step touches two devices (6.3 item 3).
- Observe: `GET /api/rf/status` shows the slot with this remote.
- Way back: automatic: `POST /api/rf/unpair` for that slot.

#### 7.3.6 The fingerprint confirmation step (`host_key_confirm`)

The step of 6.4 item 5 that records a device's SSH host key, or replaces a changed one, once the user confirmed its fingerprint. It is a flow of its own, `host_key_confirm`, with this one step: every code 16 message names it, the app offers it from that error, and the user then starts the flow that stopped again. It is how a key gets recorded for a device rooted before the app (the Python tools), set up on another computer, or whose records the app lost, and how a key is replaced after a reroot, a factory reset or another device at the same address. The first access and the factory reset record their own key (6.4 item 5) and do not use it.

**`host_key_confirm`**
- Inputs: the device's address (a Hub's on the LAN; for a remote 192.168.2.1 through its USB network adapter, M5.4), the user's Ed25519 key, and, when it was offered from a code 16 error, that error's `unit_id`, `offered` and, for a changed key, `recorded` fingerprint.
- Preconditions: the device takes the user's key (the login is the only proof of ownership the step has; a device set up on another computer has that computer's key: the user picks that key's file, an Ed25519 private key, or adds this computer's key from there, 7.7.11); a remote: port 22 at 192.168.2.1 answers through the remote's adapter (as M5.4 checks).
- Run:
  1. The expected unit id: the error's; else for a Harmony-NG Hub the TXT `id` of its mDNS answer (`docs/API.md` 1.11, no login), or `hub_id` of `GET /api/status` with the app's Hub login; for a remote, the `remote_id` of its slot in a paired Hub's `GET /api/rf/status` (`docs/API.md`, `slots[].remote_id`); else none, and the run starts under the provisional key of 2.3 (7.7.14).
  2. The offered fingerprint, when the error did not give it: connect with `NewHostKey::Refuse` against the app's records under the expected unit id (without one, against an empty record folder in the run's temporary folder, under a placeholder name). It stops before the login with `host_key_unknown` (`offered`) or `host_key_changed` (`recorded`, `offered`) and writes nothing; a connection that logs in means the key is recorded already (Observe).
  3. One `confirm` ("Confirm fingerprint"): the offered fingerprint as `ssh-keygen -l` prints it (`SHA256:<base64>`, key type Ed25519), the address and the way it was reached (the USB cable, or the network), and for a changed key the recorded fingerprint beside it with the usual causes (rooted again, factory reset, another device at this address). No device shows its own host key fingerprint today: no field of the Hub's API, page of its web UI, file of its USB service (none of 7.2.3 carries it) or screen of the remote. The user compares with what the list below gives, or confirms on the strength of the way in (7.7.12). Declined: nothing written, the run ends `cancelled`, exit code 17.
  4. The identity check: connect with `NewHostKey::Confirmed { fingerprint, replaces: None }` against an empty record folder in the run's temporary folder (never the app's records), under the expected unit id or a placeholder name, log in, read the unit id as `payload/source/mfg_id.c` does (the record area of the `mfg` partition, 8 KiB from offset 0x9000; an MTD partition, a UBI volume on the screen remotes), with the fallback of `hub_id` on a Hub whose `mfg` has none (its Wi-Fi MAC, 12 lowercase hex characters, `docs/API.md`), close. Only the `unitid` record is kept: the partition's other records (a key and a certificate among them) are neither stored nor journaled. A unit id other than the expected one stops the step with `verification_failed` (10, check `unit_id`), and the app's records are untouched; with no expected one, the unit id read becomes the run's (2.3 moves the journal). This way the key is recorded under the unit id the device itself reports, never under one a stale address suggested.
  5. Record: connect with `NewHostKey::Confirmed { fingerprint, replaces }` (`replaces`: the recorded fingerprint of a changed key, else `None`) against the app's records under that unit id, then compare `Session::host_key()` with `fingerprint`. Equal: the key is recorded or replaced. Different: the device that answered showed the recorded key (the old device is back at that address), nothing was replaced, and the step stops with `verification_failed` (10, check `host_key`): no host key error happened, the step's own check did not pass.
  6. At 4 or 5, a device that shows another key than the one confirmed is refused by the session with code 16 and nothing is written; a login refused is `device_refused` (14, section 4; 7.7.13), nothing written.
- Verify: a fresh connection (6.4 item 7) with `NewHostKey::Refuse` logs in, and its `host_key()` is the confirmed fingerprint.
- Writes: `host_keys` (2.1), the app's host key records (`known_hosts` in the app's data folder) only; nothing on the device (step 4 only reads; its record folder is the run's temporary one, removed with the run). `intends` and `changed` name the unit id, the address, the confirmed fingerprint and the replaced one, `changed` also the records file. The user's answer is never in an event (3); the confirmation is an ordinary `confirm`, not the `consent` of 2.3.
- Observe: a connection with `NewHostKey::Refuse` under the unit id logs in: `done`; it stops with code 16: `not_done`; no connection or no login: `unknown`.
- Way back: a key that was added: automatic, `HostKeyStore::forget`. A replaced key: manual: the old key is not kept (one key per device in the records, only fingerprints in the journal); run the step again for the key the device shows.
- What the user can compare with: for a changed key, the recorded fingerprint shown beside it. For a device rooted with the Python tools, their record: `ssh-keygen -l -F <address> -f ~/.ssh/harmony_ng_known_hosts` (for a remote at 192.168.2.1, `~/.ssh/harmony_ng_known_hosts_remotes`, where the tools replace a changed key) prints its fingerprint in the same form (the `ED25519` line: the file may also hold an RSA line for that address); the user reads it, the step never imports it (a record per address, 6.4 item 5). For a device set up on another computer, the app's records there (`ssh-keygen -l -f <data folder>/known_hosts`, one line per unit id). Over a session the user already trusts (the Python tools' pinned `ssh`), `dropbearkey -y -f /etc/dropbear/dropbear_ed25519_host_key` on the device prints the key line (through `dropbearmulti` where no `dropbearkey` link exists), and `ssh-keygen -l -f -` on that line gives its fingerprint. Once a Harmony-NG Hub's USB service answers a read of `/sys/ssh/host_key` (7.7.12, a firmware change still to come; not with `USB_WIFI_SETUP=0`, not on the Pro 2400), the app reads the fingerprint over the cable and compares it itself. Without any of these, the trust is the way in: a remote reached through its own USB cable is a strong one; a Hub on the LAN is as strong as the user's network (the identity check makes sure the key goes to the right unit, not that no other machine imitates it).
- Lock and dry run: the step runs under the device lock (2.2 rule 4), the unit id's or the provisional key's. `intends` is journaled before the connection of Run 5, the one that records (2.2 rule 2). In a dry run it connects only with `NewHostKey::Refuse` (Run 2, Observe): a `Confirmed` connection writes its record inside `Session::connect`, so Runs 4 and 5 become a `would`.
- It writes only `host_keys`, so it runs beside an open run (2.4): a Continue that stops with code 16 can confirm the key first, then go on (7.7.10).

### 7.4 Errors and exit codes

The table of section 4 holds every code. The device steps return:

- **6 to 8**, reserved by M0 (`app/core/src/error.rs`). We keep their numbers and widen two meanings: 6 covers any Harmony device of the asked kind (a remote too, not only a Hub), and 8 also covers a Hub that runs an update or a restart.
- **9 to 11** as section 4 defines them; our steps name the failed check in `check`.
- **12 to 17**, new: free numbers in the M0 contract, agreed on #547 (7.7.7).

A step's error keeps its own code; whether the run can be resumed or rolled back is in the journal (2.4), not in the exit code, and 11 stays for a run that was cancelled or cut. Code 17 is the exit code of a run whose `run_finished` result is `cancelled` (3): the user declined a `confirm` or cancelled an `action` prompt; a cancel at a checkpoint stays 11 (2.2 rule 6). A prompt can be declined after earlier steps wrote (`power_confirm` after `hub_root`, `import_preview` after the kernel write): such a run ends with `run_stopped` and stays open, so 2.4 offers Continue and Roll back (2.3, agreed on #547). Section 4 adds the field `step`; the device steps add the optional fields `device` (kind and unit id, hashed in the report as 5.3 says), `check`, `os_code` and `report` (the path of a saved report), which the M0 contract allows ("new fields may appear").

How the module errors map:

| Code | Module errors |
|---:|---|
| 4 | `host_key_unsupported` (`ssh`): the device shows no Ed25519 host key; the message says to let its SSH server create one (Harmony-NG's SSH server on a Hub and the remote's setup do), then connect again |
| 6 | `UsbProbe::NotOnUsb`, `UsbError::NotFound`, `HubError::NotOnUsb` |
| 7 | `AccessProblem::Permission` |
| 8 | `AccessProblem::Busy`, `HubError::Busy` |
| 9 | `HubError::Precondition`, `HubError::NoRoom`, `NotStock`, `WrongModel`, a skin mismatch, battery power for a reboot |
| 10 | `HubError::Verification`, a firmware checksum without "match", an MD5 after upload, a wrong version after a restart, a signature (`release`) |
| 11 | `HubError::Interrupted`, `Interrupted` of the black boxes, `UsbError::Gone` and `WriteFailed` during a step |
| 12 | `AccessProblem::NoHidInterface`, `DriverProblem`, `ArchUnsupported`; the remote's USB network adapter without a working driver |
| 13 | `UsbError::NoAnswer` (7.5 state C), `HubError::NotAnswering`, `NotBack` (no return after a restart in time) |
| 14 | `UsbError::Refused` (the HID refusal frame with its code), `HubError::Refused`, `SshRefused`; `ssh_authentication` (`ssh`): a login the device refuses (7.7.13) |
| 15 | `HubError::Unreachable`, `NoUsbNetwork`, the remote's adapter without its address |
| 16 | `HubError::HostKeyChanged` (`host_key_changed`): the recorded key and the offered one differ; an unknown key at a step that may not record one (`host_key_unknown`, 6.4 item 5). Both messages name the fingerprint confirmation step (`host_key_confirm`, 7.3.6), which records an unknown key or replaces a changed one after the user confirms |
| 17 | `Declined` (power risk, import preview, firmware flash) |

`HubError::Ssh(..)` maps to 13 when the connection was made and then lost or silent, and to 15 when no connection could be made. `UsbError::Gone` (the device left the bus) and `WriteFailed` during a step are a cut run: 11.

### 7.5 The USB diagnosis per platform

**The report we must cover.** A user's fully updated stock Hub was not seen by Windows over USB, also after a factory reset; a friend's Hub behaved the same. The user installed over Wi-Fi instead, and afterwards Windows saw the Hub over USB. We do not know why. The tools must tell the user which of three states they are in, give the next thing to try, offer the network way in, and record enough to find the cause. They must not guess a cause.

#### 7.5.1 Three states

| State | Meaning | Exit code |
|---|---|---|
| A. No Harmony device on USB | The OS lists no USB device with vendor 046D and a Harmony product id | 6 |
| B. Seen, no access or no driver | The OS lists the USB device, but this program cannot open its HID interface | 7, 8 or 12 |
| C. Seen and opened, not answering | The interface opens, but `/sys/sysinfo` and `/sys/wifi/connect` get no answer within 60 s, after reopening every 5 s | 13 |

The state is decided from the USB layer first (what the OS lists), never from the HID layer alone: today's Python tools only know "no HID device found" (`harmony_hid.py:1212-1214` on Windows returns `False` from `open()` both when nothing is on USB and when the HID path is missing), which merges A and B on Windows and macOS.

#### 7.5.2 What the library reads, per platform

**Windows**
1. USB layer: every device node whose hardware id contains `VID_046D&PID_C129` (or C12B, C132), present ones and those known but not present (a "phantom" means this PC saw the device before), with status, problem code, class, driver service, parent hub and port (Configuration Manager API).
2. Every present node in the same moment whose hardware id is `USB\VID_0000&PID_0002` (Windows' "Unknown USB Device (Device Descriptor Request Failed)" entry, a device that did not enumerate), and its port. Recorded as a fact only.
3. HID layer: the HID device interface paths with `vid_046d&pid_c129`; the result of opening one (`CreateFile`), with `GetLastError` (5 access denied, 32 sharing violation).
4. During a watch window (7.5.4): arrival and removal of these nodes with times.

**macOS**
1. USB layer: the IORegistry's USB host devices with `idVendor` 1133 (0x046D) and a Harmony `idProduct`, with location id and speed.
2. HID layer: the `IOHIDDevice` with the same vendor and product; the return code of `IOHIDDeviceOpen` (`kIOReturnNotPermitted` 0xE00002E2, `kIOReturnExclusiveAccess` 0xE00002C5, others as numbers). Enumeration without `IOHIDManagerOpen` (it fails when any other HID device refuses, `harmony_hid.py:1161-1163`).
3. During a watch window: arrival and removal.

**Linux**
1. USB layer: `/sys/bus/usb/devices/*` with `idVendor` 046d and a Harmony `idProduct`; bus and device number, `bConfigurationValue`, the HID interface and its bound driver (none, normally), a hidraw node when one exists.
2. Access: the node's mode, owner, group, whether this user can open it read-write; the open and claim errno (EACCES, EBUSY, ENODEV); whether the udev rule file is installed.
3. Kernel messages about the device when readable without root (`dmesg` may be restricted: then "not readable", never a request for root).

**All systems, after the open**: the time to the first answer, each request with its result (answer, refusal code, no answer, gone), the reopen attempts, `/sys/sysinfo` fields (skin, firmware), the Wi-Fi state.

#### 7.5.3 What the user is told

The texts below are the English rendering of the message keys the steps send (3.1).

**A. No Harmony device on USB.**
- "No Harmony Hub is connected over USB."
- Try, in order: a data cable (many micro-USB cables only charge); a USB port on the computer itself, not a hub or a monitor; wait about a minute after plugging in (the Hub starts first); unplug and plug in again while the app watches (7.5.4).
- When the watch saw the Hub arrive and leave: "The Hub appeared on USB at `<time>` and went away `<n>` s later."
- Windows, when a phantom exists: "This computer has seen this Hub before."
- Windows, when an unknown device appeared on the same port during the watch: "Windows saw a USB device on this port that did not finish connecting." (a fact, no cause).
- Then the network way in (7.5.5).

**B. Seen, no access or no driver.**
- Linux, permission: "The Hub is connected, but this user may not open it." Offer `usb_access` (M1.4: the udev rule, one password prompt, an elevated action, 6.2 item 1), then reconnect the Hub; the CLI prints both rule lines and the file path, as `usb_open_failure_message()` does (`harmony_hid.py:856-890`).
- Busy (all systems): "Another program or a virtual machine is using the Hub: close other Harmony tools, or detach it from the virtual machine."
- Windows, problem code or no HID interface: "Windows sees the Hub but has no working driver for it (problem code `<n>`)." Try: unplug, plug into another port; in Device Manager, uninstall the device and plug in again. Then the network way in.
- macOS, not permitted or no HID device: "macOS sees the Hub but does not let this app open it (code `<hex>`)." Then the network way in.

**C. Opened, not answering.**
- "The Hub is connected but does not answer." After the 60 s retry: unplug, wait 10 s, plug in again and wait a minute; a Hub that was just factory reset may still be starting.
- Then the network way in.

Every message ends with "Save a report" (5.3), which carries the record (6.2 item 6).

#### 7.5.4 The watch window

When the first probe finds A, B or C, the app offers a watch: "Unplug the Hub, wait 5 seconds, plug it in again." For up to 90 s, the library records every arrival and removal of a matching device (and, on Windows, of unknown devices), then probes again. This tells apart "never appears", "appears and leaves" and "appears and stays", which a single probe cannot.

#### 7.5.5 The network way in

The docs describe the Hub's first access over the network: `tools/root_hub_lan.py <address>` (`docs/FIRST_INSTALL_HUB.md` Step 2.3, `README.md:56-58`). The docs present it for the Harmony Pro 2400, which has no USB data port (it is the Pro 2400's only way in), and as the fallback for a standard Hub that never shows up on USB (#458). A standard Hub goes over USB by default; when the USB diagnosis does not find it (7.5.3), the app offers the network way in too (7.7.2): it worked on a standard Hub that was never seen over USB on stock (#458, O-R0004, 4.15.600), confirmed on that one Hub so far, and the app says so. The conditions, on both models:
- a factory reset first (`docs/FIRST_INSTALL_HUB.md`, Step 2.3: it clears the cloud login, so the local path is permitted);
- on a standard Hub, then only the Wi-Fi setup in the Harmony app, quitting it before the login (the Pro 2400 takes its address over Ethernet);
- the Hub on the same network as this computer, its address known, port 5222 or 8088 answering.

A standard Hub that is seen neither over USB nor on the network has no way in from the app; the app then asks the user to attach the saved report to an issue.

After a network install, the app runs the USB probe once more and adds the result to the same report ("Windows saw the Hub over USB after the install" is the observation in the report we must explain). Before and after records side by side are the data that can explain it.

#### 7.5.6 What the record holds

Kept locally in the run's journal folder, included in the report file (5.3):
- OS name, version and build; app version; CPU architecture.
- The USB layer entries of 7.5.2 for Harmony ids (and Windows unknown devices), with times; the watch events.
- The HID layer: paths found, open results with OS codes, the requests and their results with times, reopen attempts.
- On Linux: node permissions, errno values, udev rule present or not, readable kernel lines about the device.
- Skin, firmware, Wi-Fi state (connected or not, address present or not).
- Not included: Wi-Fi network name and password, keys, tokens; device serial numbers and unit ids only as a hash, unless the user keeps personal values (5.3).

### 7.6 Tests: the fake Hub and fake remote

#### 7.6.1 What exists today in the repository

- `tests/mock_hardware/mock_hardware.c`: an `LD_PRELOAD` library that redirects the device files of `hub_daemon`, `hub_rf` and `remote_ui` (`/dev/*`, `/data`, `/tmp`) into a mock root (`HARMONY_MOCK_DIR`), with `tests/mock_hardware/mock_controller.py` to inject buttons, touches, battery and power state.
- `tests/hub_harness.py`: builds `hub_daemon_test`, starts it in dry-run mode on a mock root with `tests/fixtures/ha/sample_config`, and gives tests WebSocket and HTTP clients.
- `tests/sim_devices.py`: simulated devices around that daemon (infrared, Bluetooth, plugin, HTTP) that receive what it really sends, warm up, acknowledge or refuse a command and show their power and input through the device state sources, late or not at all when told to; the daemon can restart under them.
- `tests/test_usb_wifi.py`: the real `hub_util usbwifi` built for the host, fed with 64-byte frames through a socket, driven by `HarmonyHid` itself; `wpa_cli` and `wpa_supplicant` are scripts. This is already a fake Harmony-NG Hub HID service.
- `tests/test_hid_usbfs.py`: fake sysfs, `/dev/bus/usb`, usbfs ioctls and waits (with the Hub's real descriptors).
- `tests/test_install_kernel6.py` (`FakeHub`), `tests/test_deploy_remote_failures.py` (fake remote: uploads into a dict, `md5sum` from it, the restart recorded): per-tool fakes of the SSH side.

#### 7.6.2 What we build: `hng-fake` (a test crate in `app/`)

One fake Hub and one fake remote, used by `hng-core`'s tests and by the CLI's tests on Windows, macOS and Linux CI runners, and by the redaction tests of 5.4. No hardware, no network beyond loopback, no root.

**USB side** (behind the `usb` module's platform layer, which gets a test transport, as the Python transport tests do):
- Enumeration answers for the three states of 7.5 on each platform's terms (Windows device nodes with problem codes and phantoms, macOS registry entries and open return codes, Linux sysfs and errno values), and scripted arrival and removal events.
- The frame protocol of 7.2.2: sequences, multi-frame commands, bursts and their acknowledgements, read streams ending with `FE`, refusals with each code.
- The stock service files of 7.2.3: `/sys/sysinfo` (configurable skin and version, both formats), `/sys/wifi/connect` (stock: accepts and connects or never connects; Harmony-NG: the real `hub_util usbwifi` behind the fake transport, as `test_usb_wifi.py` does, so the frames are the firmware's own), `/sys/reboot`, `/sys/ssh/authorized_keys`, firmware image paths with checksum answers.
- A remote mode: C12B ids, remote skins, the switch from HID to the USB network after the unlock interface.

**SSH side** (a loopback SSH server in the test, with the same rules as Dropbear: Ed25519 user keys only, no SFTP, exec channels):
- A command interpreter that accepts the subset of BusyBox the device has (per model and system: stock Hub 1.13.4, stock remote, 6.18) and **fails the test** on `head`, `tail`, `grep -E`, `scp`, plain `kill`, or a second process on `/dev/rfspi`: the rules of 7.2.5 become checks.
- A file system with the paths the flows read and write: `/proc/mtd`, `/proc/uptime`, `/proc/mounts`, `uname -r`, `/data`, `/cache`, `/tmp` (with its 0 KB total on a stock Hub), `/data/resources` with stock files from `tests/fixtures`, `/data/harmony`, partitions as byte arrays with sizes, `/sys/class/net/ath0/address`.
- Services with PIDs (`hub_daemon`, `hub_rf`, `hub_btstack`, `remote_ui`) that restart as `init.sh` does.
- Restarts: a detached reboot drops the connection, the device comes back after a set time with uptime reset, a new boot id, and the files that were flushed (unflushed writes may be lost, as on flash).
- The remote's watchdog: a 10 s timer fed while `remote_ui` runs; unfed for longer, the fake resets the board (losing unflushed writes). A process that holds `/dev/watchdog` after the stop is a scenario. `powersource` is settable; a reboot on `battery` switches the fake remote off (it does not come back until "USB plugged").

**The two black boxes** are emulated only by their interface: before, the fake answers no SSH (and its stock HTTP port, where the flow probes it); after the fake `root`, `root_lan` or `unlock` runs, SSH with the given public key works, the host key is new, and the uptime is reset. Their error kinds are injectable. Their own tests stay with their ported code, as today.

#### 7.6.3 How tests drive failures

Each fake takes a scenario (a list of events at steps or byte counts), so that every way back of 7.3 is exercised:
1. Cable out: the USB device leaves during a burst (`Gone`), or the SSH connection drops during an upload, at a chosen byte.
2. No answer: HID requests unanswered for N s (state C, the 60 s reopen loop), SSH exec that never ends (time limits).
3. Wrong skin, unreadable skin, a bundle for another skin.
4. Full flash: the data partition with N KB free; `/tmp` with 0 KB total.
5. Refusals: each HID error code; a key refused; host key changed; for `host_key_confirm` (7.3.6), a second connection that shows another key than the one confirmed, the recorded key again, or another unit id.
6. Interrupted step: the test kills the run at a step boundary or inside an action without a checkpoint, then starts it again on the same fake device and checks that `observe`, the journal and the device's real state agree (2.2 rule 3: no blind replay).
7. Service failures: `hub_daemon` not back within 60 s; a kernel write that writes nothing or part.
8. Remote: watchdog held after the stop; battery power at reboot time; asleep (no network) on battery.

#### 7.6.4 Parity and hardware

- **Parity** (design section 11): while a Python tool exists, the same scenario runs against the Python tool (through its own fakes, or `hng-fake` exposed on loopback) and the Rust step; both must leave the fake in the same state.
- **Only real hardware tests**: the USB enumeration and open on each system (7.5 can only be confirmed there), HID timing (bursts, the 60 s silence after re-enumeration), the RNDIS driver install and adapter addressing on Windows, CDC-ECM on macOS (7.7.1), the black boxes, firmware flashing, kernel writes and first boots, the remote's watchdog and suspend.
- **Who runs what**: Triskae on macOS with his own Hub and Elite (M1 status, the 7.5 record on macOS, the remote's USB network on macOS, M5 when we get there); we on Windows and Linux with our Hub and Elite; a spare Hub back on stock firmware with the documented reset for M2. Each PR lists what ran where.

### 7.7 Open questions

1. **macOS and the remote's USB network**: design section 5 says CDC-ECM is to be verified; `docs/FIRST_INSTALL_REMOTE.md:21` says macOS needs no driver, and `tools/usb_state.py:269-298` looks for "RNDIS/Ethernet Gadget" and "Harmony Remote" network services on macOS. Triskae can settle it with his Elite.
2. **The network way in for a standard Hub**: decided on #547, changed by iranl: USB stays the default for a standard Hub, and the app offers `hub_root_lan` when the USB diagnosis does not find it (7.5.3), on a Hub that was factory reset and then given only the Wi-Fi setup in the Harmony app, quitting before the login (7.5.5). Confirmed on one standard Hub so far (#458: O-R0004, firmware 4.15.600, never seen over USB on stock).
3. **Unit id before SSH**: decided on #547: not needed. `host_key_confirm` and the first access read the unit id over SSH (`NewHostKey::RecordLater`, 6.4 item 5), and the journal starts under a provisional key until then (2.3). If `/sys/sysinfo` carries the unit id, it is a shortcut.
4. **What "the screen UI answers" means for M5.6's check**: decided on #547, with iranl's addition: the same `remote_ui` process is still running after the watchdog's 10 s window, and it runs the deployed `/data/remote_ui`, not the `.bak` or `.static` fallback `remote_watchdog.sh` starts after crashes (it restarts a crashed `remote_ui` after 2 s, so a crash does not always reset the remote). It has no socket or ready file to ask.
5. **Stock firmware step**: decided 2026-12-14: no local `.hfw2` file is required. When the newest firmware cannot be had (Logitech's service no longer answers), the app warns and goes on (M2.2); updating the stock firmware first stays optional.
6. **Personal data in reports**: decided on #547: network names, unit ids, MAC addresses and addresses are `Personal` values (5.1), hashed in the report with a salt drawn per report, and kept as they are only when the user ticks the box (5.3).
7. **Exit codes** (7.4): decided on #547: the new codes 12 to 17, the wider meanings of 6 and 8, and the `kind` strings of section 4; a run cancelled after steps that wrote ends with `run_stopped` and stays open for Continue and Roll back (2.3). The code of a refused login is 14 (7.7.13).
8. **The exceptions of 6.3**: decided on #547, each as 6.3 says: a `flash` step with a manual way back, a backup from an earlier run, a run that touches two devices, a provisional journal key.
9. **Checksums on the device** (6.4 item 9): decided on #547: `md5sum` by default for transfer checks on every system (the stock Hub's BusyBox has no `sha256sum`), `sha256sum` on request, integrity from the release signature (section 1).
10. **`host_key_confirm` beside an open run**: decided on #547: it writes `host_keys` (2.1), and a flow whose steps write only `nothing` or `host_keys` runs beside an open run (2.4), so a Continue that stops with code 16 can confirm the key first. It touches no file of the open run, only the key record of this unit, after the identity check of 7.3.6, so a Roll back can only gain from it.
11. **The user's key on a device set up elsewhere**: decided on #547: the app takes a user key from a file the user picks, an Ed25519 private key the device already takes (7.3.6). Otherwise: add this computer's key from a computer that still has access, or the hardware factory reset and the first access again.
12. **A device-side way to read the host key fingerprint**: decided on #547, approved by iranl: a Harmony-NG Hub's USB service answers a read of a new file, `/sys/ssh/host_key`, with the fingerprint only; the cable is the trusted path, as for the key setup. A USB read only: not the remote's screen or the web UI. It is a firmware change, in its own PR tested on a Hub; it is off when `USB_WIFI_SETUP=0`, and the Pro 2400 (no USB data port) cannot use it. Until then the comparisons listed in 7.3.6.
13. **The exit code of a refused login**: decided on #547: `device_refused` (14, `SshRefused`) for a login the device refuses, 4 staying for input and output failures; `ssh` returns it as `ssh_authentication`, its kind since M0.
14. **A provisional key without USB**: decided on #547: the device's address, for a Hub reached only over the network when no unit id is known before the login (mDNS off, the Hub's API behind a login the app does not have); the journal moves into the unit id's folder once the unit id is read (2.3).
15. **`usb_access` beside an open run**: decided on #547: `usb_rule_install` writes `usb_rule` (2.1), and a flow in which each step writes `nothing`, `host_keys` or `usb_rule` runs beside an open run (2.4), so a Continue that stops with code 7 on Linux can install the rule first. It touches no file of the open run and only lets this computer open the Hub, which a Continue or a Roll back over USB needs too.
