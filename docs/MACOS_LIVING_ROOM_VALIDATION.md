# Living Room Hub: macOS validation, 11 December 2026

## Responsibility and safety

The Living Room Hub is the physical development/test Hub. Its last known address is
10.0.0.121 and last reported firmware is Logitech 4.15.330; neither was independently
confirmed in this session. The Theatre Hub at 10.0.0.245 is off limits. Verify the physical
Hub identity before any state change. USB connection is not installation permission.
The owner signs in and presses Install. Firmware installation, rollback, factory reset,
plugin installation and destructive operations need explicit approval. Preserve backups,
recovery files and credentials locally. Coordinate shared desktop changes through the owner
with the Windows agent; the Mac agent owns macOS validation and local Mac-specific fixes.

## Repository checks

Fetched origin successfully. Desktop branch `app/desktop-gpui` was fast-forwarded from
`eeef5b25` to `7ca6e0b8`. This is a branch name: the application directory is `app/desktop`,
not `app/desktop-gpui`. Its working tree was left unchanged.

On `spike/gpui-ios`, merged remote drawings `3124619c` (merge `edfeadbb`) and shared plugins
`e517426b` (merge `8e9d8c05`). The workspace merge retains both `remotes` and `plugins`.
GPUI fork branch `fix/autofill-companion` is clean and current at `5569fd0e`, matching the
phone app's pinned revision. No changes were pushed or published.

## USB and physical installation status

macOS 27.2.1, Apple silicon; Xcode 27.2; Rust 1.100.1.
The owner confirms the Hub is connected using a known data cable; no accessory prompt appeared.
Repeated OS enumeration, including outside the execution sandbox, reports three USB host
controllers and no USB devices. Read-only checks:

```text
system_profiler SPUSBHostDataType -detailLevel mini
USB: three AppleT6000USBXHCI buses; no devices beneath them

ioreg -r -c IOUSBHostDevice -l -w 0
(no devices)

./app/target/debug/hng hub status --usb
hng: no Harmony Hub found on USB: connect it with a micro-USB data cable
exit code: 6
```

The CLI used here was the pre-existing debug build; the freshly built desktop uses the same
HID discovery implementation. The CLI and OS results agree, so this is not evidence of a
UI-only detection bug. No serial, current IP, firmware or installation state could be read.
No firmware, Wi-Fi settings, plugins, credentials or pairing state were changed on a Hub.
No targeted request was sent to the Theatre Hub. The desktop's normal startup sends mDNS
discovery queries; no discovered Hub was selected.

Next diagnostic: with the Mac unlocked and lid open, compare another USB device on the same
port/adapter, and the Hub on another direct port. Inspect the accessory approval setting;
do not weaken it globally. A lit Hub alone does not establish a USB data connection.
Apple reference: https://support.apple.com/en-us/102282

## macOS setup app

`cargo build --locked` passes after downloading the missing `qrcodegen` dependency.
`cargo test --locked --offline`: 21 passed, 1 hardware scan test ignored.
`scripts/build-mac.sh` passes outside the sandbox, including strict code-sign verification.
Bundle: `app/desktop/target/release/Harmony-NG Setup.app`.
The debug executable launches and reports the correct Harmony-NG checkout folder.

The initial sandboxed bundle build failed at iconutil with `Invalid Iconset`; the same script
succeeded outside the sandbox without a source change. This is a test-environment limitation,
not a reproduced distribution bug.

The GUI walkthrough is blocked: Computer Use returned `Computer Use was not approved to use
Harmony-NG Setup`; the owner saw no approval prompt. No screenshots or visual-flow pass are
claimed. App access is managed under ChatGPT Settings > Computer use; app approvals and macOS
Accessibility/Screen Recording permissions are separate.
Reference: https://learn.chatgpt.com/docs/computer-use

## Findings for the Windows agent (coordinate through the owner)

### Validate the full release before changing the Hub

Evidence: this checkout's `payload/bin` is empty. The kernel image, root filesystem and static
hub_util under `build/output/kernel6` are absent. `tools/bin/busybox` and the checkout's
stock backup utility are absent. `tools/bin/dropbearmulti_mips` exists.

Static reproduction, without running a destructive phase: inspect `PHASES` and `run` in
`app/desktop/src/install.rs`. Network -> Key -> Root precede Backup -> System -> Deploy.
`open_hub` can stage Dropbear and restart the Hub before `back_up` chooses its backup tool,
`switch_system` calls `Files::load`, or deploy checks its programs. Thus an incomplete folder
can change a stock Hub before reporting missing local installation files. This has not been
reproduced on hardware because installation is not approved.

Proposed solution: a read-only preflight before enabling Install, repeated before the first
write. Check the selected release's complete manifest/checksums, stock-compatible backup
utility, kernel/rootfs/static utilities, MIPS deploy programs, scripts and writable backup
location. Show actionable missing-file errors while leaving the Hub unchanged. Package a
complete verified release so a casual user never needs a source checkout or terminal.

### Bind installation and recovery to durable Hub identity

Evidence: `open_hub` skips its USB/address comparison when any SSH service answers on the target
port. Otherwise it compares the USB-reported IP to the selected address. `has_backup` accepts
any `backup::LATEST` file, without checking which Hub it belongs to. These are code-review
findings, not executed hardware experiments.

Proposed solution: capture a serial/MAC or other stable identifier during read-only selection,
match it again before state-changing phases and after reconnects, and bind backup metadata to
that identity. Reject stale targets or another Hub's backup even if an address is reused.
Keep identity/credentials out of public logs.

### macOS Wi-Fi discovery is missing

`app/desktop/src/wifi_scan.rs` returns `Scan::Unavailable` on all non-Windows platforms, so the
Mac falls back to typing the network name. The USB help currently covers waiting, data cable,
direct connection and reconnecting, but omits Apple's accessory approval case.

Proposed solution: implement Mac-specific Wi-Fi discovery with an honest manual fallback and
appropriate permission explanation. Add Mac-specific USB help and distinguish no OS device,
HID-open failure and an unresponsive protocol. Automatic detection should resume after the
user fixes a cable, port or permission; do not ask casual users to run diagnostic commands.

### Downloaded-app experience remains unverified

The locally built bundle is signed ad hoc, not notarized. No downloaded/quarantined release
was tested. Gatekeeper, App Translocation, release-folder location, backup destination,
Local Network permission, sign-in and the final Install approval remain walkthrough gates.
No signing-account or publishing changes were made.

## iOS drawings and shared plugin integration

The new drawings introduced `DecorKind::TouchKey`; the first iOS build correctly failed on
its missing match arm. The phone renderer now uses the desktop's existing decoration behavior:
printed labels, never lit, sized to fit and omitted below the readable threshold.

The phone now consumes `hng-plugins` for catalog/model, source-sensitive update eligibility,
space checks, marketplace checksum parsing, row/action wording and account validation.
Regression checks cover different-repository update suppression and malformed checksums.
Desktop/shared library source was not altered. Device setup/pairing-screen parity is still
future work; this change integrates the existing phone library flow.

Validation: 52 phone/macOS unit tests passed; 39 shared-plugin and 14 shared-remote tests
passed. The final aarch64-apple-ios release build and formatting check passed. This is a build,
not a fresh signed deployment to an iPhone. Real phone/Mac Hub testing remains pending.
Metal shader compilation required access to its normal compiler cache outside the sandbox.

## Resume gates

1. Resolve USB enumeration and record the Living Room Hub's stable identity locally.
2. Read its firmware, network and installation state; locate/preserve any existing recovery
   material. No backups exist in either checked repository's backups directory, and no
   harmony_owner_* key files were found in the normal local SSH directory. This is not a
   claim that no backups or keys exist elsewhere, including on Opal.
3. Stage and verify a complete release; resolve preflight/identity findings with Windows.
4. Complete the macOS UI walkthrough when app access is available. Stop for owner sign-in
   and the owner's Install click; do not install from the terminal.
5. After owner-approved installation, verify boot, Wi-Fi, discovery and identity, then
   conduct iPhone/Mac testing. Plugin installs still require separate explicit approval.

## Follow-up on the Mac package

Computer Use access now works. The owner also confirmed that the blank labels were visible on
the Mac. Both the debug and release builds on desktop revision 7ca6e0b8 drew shapes without
text. Running cargo tree -e features -i gpui_platform_apple showed only the default feature.
GPUI 0.3 selects NoopTextSystem without gpui_platform/font-kit. The local Mac packaging script
now enables that feature. Opening the rebuilt release showed all headings, instructions and
action labels. For plain cargo run, the Windows agent can add the same feature to a macOS
target-specific gpui_platform dependency in the shared manifest. Until then, use
`cargo run --features gpui_platform/font-kit` for local Mac development.

The owner supplied a crash from the release build about 29 seconds after launch. On the start
screen, leave USB detection running without a Hub. The redacted failing stack was
`Backend::look → status::over_usb → HidApi::new → hid_enumerate → IOHIDManagerSetDeviceMatching
→ CFRunLoopAddSource → __CFCheckCFInfoPACSignature (SIGTRAP)`. This occurred on a dispatch
worker. HIDAPI schedules its process-wide manager on the first caller's current run loop.
The likely cause is a worker run loop expiring between scans. The local macOS startup hook
initializes HIDAPI on the main thread before workers start. Simulation skips initialization.
A long idle run and repeated physical reconnects are separate checks. Only the former can
be tested with no enumerated USB device. The script and macos.rs changes are local.

On the real start screen the only USB help when no device is detected is a cable suggestion.
The longer timed troubleshooting instructions live on the Connect step, which a first-time
user cannot open without detection. Move that help to the start card too. Say “No Hub detected”
and include the Mac accessory approval step. The simulated Wi-Fi Continue button led to
step 3 of 4. Neither ownership option was selected and Start install was dimmed. The power
warning requires scrolling to read in the default window. Keep its essential advice visible
beside the action. Avoid telling a user to switch to a power bank during USB setup.
The screen promises a backup before anything changes even though opening the Hub precedes
the backup. Describe the actual order and display the selected Hub identity on this screen.
No install action was taken.

The upstream 4.0.0 prerelease archive was inspected separately because it matches VERSION.
Its SHA-256 matched GitHub's asset digest
`357fe5e3cc4b027d663e494504d65c8991294d14e84d94ec571834c48fae766b`.
The desktop core loaded its system images, located the backup utility and reported no missing
or wrong-architecture deploy programs. This is a candidate only. The checkout itself still
lacks the payload. No firmware was chosen for installation. The public stable release observed
at the time was 3.1.2. The Mac package is still locally signed.

The rebuilt release stayed running for at least 80 seconds on the USB start screen with the
same process ID, past the reported 29-second failure. The window remained responsive.
Strict signature verification and formatting passed. With font-kit enabled, 21 desktop tests
passed and the live scan was ignored. Physical USB detection and reconnect remain unverified.
