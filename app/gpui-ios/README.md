# Harmony-NG remote for iOS and macOS

A native Rust app for iOS and macOS, drawn with [GPUI](https://github.com/zed-industries/gpui),
built to compare with the Tauri + Svelte shell in `app/shell`. The iOS release process
runs locally on a Mac and is independent of the desktop release workflow.

One Rust code base handles the Hub picker, setup and remote controls on both systems.

- **Connect:** Hubs found over Bonjour (DNS-SD, the code from `app/shell/src/bonjour.rs`) or an
  address typed in. Launch always opens the picker. Saved Hubs are checked via public
  `/health` without reading any sign-in token.
- **Sign in once** keeps a session in memory. **Sign in and remember** requests a personal
  access token and ends the temporary session. When the Hub refuses token creation with 403,
  Companion uses the session until the Hub expires it. Only the remembered credential goes
  into Keychain. On iOS, unlocking it requires Face ID, Touch ID or the device passcode.
  Cancelling unlock offers password sign-in. Switching Hubs ends the local session.
  Sign-out warns if local removal fails or the Hub does not confirm the request.
- **Manual selection test build** uses Cargo feature `manual-hub-selection`. Bonjour still runs.
  Saved addresses get no automatic health checks. Password sign-in on the picker is temporary
  only. Selecting a Hub can still unlock an existing saved login for that address.
- **Remote:** the screens of `docs/UI_DESIGN.md` 7.1 to 7.3: "Everything's off" with activity
  cards; the switch with a progress bar and each step as it runs; and the running remote, with
  device state chips, transport row, VOL and CH rockers, a D-pad with OK, Back, Home, Exit and Mute,
  and a More sheet (extra keys, colour keys, numbers, every device command). Power turns everything
  off; the activity name opens a Switch sheet. Keys go where the Hub's setup for its touchscreen
  remote sends them (`GET /api/rf-mapping` of the paired remote with a screen, `src/setup.rs`):
  the activity's own keys, then its "all activities" entry, so the phone and the Harmony Ultimate
  agree. A key the setup leaves out is guessed by the Android app's rules (`src/keypad.rs`); keys
  nothing has are dimmed. More keys starts with the activity's on-screen buttons (with their
  widths, and the second tap for those marked "confirm") and its Favourites; the number pad goes
  to the setup's number pad device. Fix it (the wrench) is the remote's Help: the Hub sends the
  activity's commands again, then asks about each device with only a power toggle.
- **[Device library](../device-library/README.md)** on iOS and Mac. In the Hub overview, choose
  **Devices → Add or manage devices** to browse the Harmony IR Archive, import ReadyWare commands,
  compare updates and manage activity membership.
- **Device pages** (the Ultimate's Device Browser): a row under the activity's title holds the
  activity (its icon) and each of its devices. Picking a device points the whole remote at it:
  every key uses the device's page in the Hub's map (`devices.<id>`, docs/API.md 7.6), else the
  device's own command of the key's name, as the Hub does for the Device Browser; a key the device
  lacks is dimmed. Above the keys, the page's `screen_buttons`, or else every command of the
  device (all of them in More too). The activity chip, or the device's chip again, goes back; an
  activity switch closes the page. The state the sources report is one line under the title.
- **Layout for the thumb**: the remote's controls sit at the bottom of the screen; the activity's
  favourites and on-screen buttons from the Hub's setup are chips above them (still in More too).
  The transport row is one pill like the Home group: Play a raised circle in the middle, Pause
  to its left, More muted at the end. Under the D-pad, Home leads, a large circle, with Back and Exit (Play when no device has Exit)
  against it as one group; Mute sits in the middle of the volume rocker.
- **Mac keyboard**: while the remote has focus (any mode but Keyboard), the arrows, Return (OK),
  Escape or Delete (Back), Space (Play), P (Pause), [ and ] (Rewind, Fast Forward), H (Home),
  X (Exit), M (Mute), I (Info), G (Guide), = and - (volume), Page Up and Down (channel) and the
  digits work the remote. Arrows and volume repeat while held, as on screen. Not on iOS: GPUI's
  iOS platform delivers no hardware keys (no `pressesBegan`), so an iPad keyboard does nothing.
- **Hub overview** opens after sign-in. Tap an activity to start it, a device to control it,
  or Remotes to manage paired handsets. Activities scroll vertically in two columns.
  Seven or more activities use shorter tiles.
  Admins tap Edit, then an activity to change its name or display order. In smaller
  collections and the device list, tap the sliders to edit an item. Changes save directly to the Hub. Full
  setup opens the Hub web UI for creation and sequence editing. The top-right menu contains
  updates, plugins, sign-out and diagnostics. Tap the Hub name to switch Hubs.
- **Remotes** shows the Hub’s paired handsets. Press a physical key to light it up
  and see its name. To pair a Sony PS3 Blu-ray remote, hold START and ENTER together
  until the light blinks, tap Pair, and keep holding until registration completes.
  This requires Hub firmware with the BD Remote input bridge (`fix/bd-remote-input`),
  Bluetooth enabled and admin access when authentication is on. The Hub registers
  the handset as an input. This is separate from pairing a PlayStation console.
  The app offers first-time pairing even if Bluetooth status omits `bd_remote`.
  It checks for a registered address via WebSocket and `GET /api/bt-status` after
  `POST /api/bt-bd-remote`. A 404 on that POST indicates unsupported firmware.
- **Remote tabs** include Activity, Favorites and Devices. The home button returns to the overview.
- **Layouts per device**: a chosen device (a chip in one sideways-scrolling row, or from Devices)
  gets a remote for its kind (`src/profiles.rs` sorts and ranks its commands,
  `src/app/device_panel.rs` lays them out). Each reads the same way: a card with what the device is,
  what a source reports and its power (On | Off, the reported one lit), then the kind's most used
  controls as even tiles, then the keypad, all above the tabs without clipping. A display: its
  inputs as one segmented row, then picture mode, HDR, light mode and the like. A disc player: disc
  menus, a transport with chapters, Pause and Stop beside the D-pad, Eject on the card. A streamer
  or tuner: apps and quick keys (Guide, DVR, Live TV, 123). Whatever does not fit is under More, a
  sheet of every command by group. A receiver's page scrolls through sound modes, sources (the
  reported one lit), levels, options, zones and a setup-menu pad, with volume and mute docked above
  the tabs.
- **Device plugins** lives under Devices. Choose Apple TV to use a saved network
  connection or request a four-digit PIN. Choose the infrared device by name
  and ID to keep its activities and buttons, or add a separate Apple TV. If a
  save is interrupted, refresh before continuing. The shared planner verifies
  the combined record before hiding a duplicate and keeps both IDs resolvable.
- **Remote plugins** lives under Remotes. Restore the PS3 Blu-ray remote profile
  offline if the Hub advertises it, then use Remotes to pair over Bluetooth.
  Older Hubs can still offer pairing directly.
- **Matter** lives on the Hub page. Opening the page lists the Hub's plugins: when the
  Matter bridge is missing and the Hub can run it, an "Add Matter support" card installs it
  (free space and sign-in are checked first, as in the setup app); when the Hub cannot run it
  yet, the card says why. After the install, and from the Matter row once it is there, the
  phone asks Apple Home or Google Home and shows that app's steps (`hng_plugins::text::home_steps`),
  the setup code and Start pairing again (restarts the bridge for 15 more minutes).
  **More plugins** on the Hub page opens the whole plugin library, only when chosen.
  Mac Setup uses the owner's SSH connection
  to check that the bridge is ready and has no homes. Enter its setup text
  on iOS 17.6 or later for a QR and manual code. The 11-digit
  code alone supports manual entry. A paired bridge uses the home app's own
  sharing flow. The phone cannot read the initial secret from the Hub directly.
- **Catalog.** The shared release library pins Apple TV 1.1.0 and Matter 0.3.1
  from `app/plugins/plugins.json` and keeps the community marketplace for other
  IDs. Changes require Hub sign-in. Removing a plugin can erase its saved data.
  Debug simulator builds accept `HNG_PLUGIN_PREVIEW` values `devices`, `connect`,
  `apple`, `new`, `remotes`, `matter` and `codes` for offline fixture screens.
- **Double presses**: the Hub drops a second press of the same key within 90 ms (its duplicate
  filter), so the sender holds such a repeat until 130 ms after the first: a double press of Home
  reaches the Apple TV as two presses.
- **Keys go over the live WebSocket** (`send_command` with `live`, docs/API.md 10.3) while it is
  up, without waiting for an answer, so a swipe's keys never queue behind each other's round
  trips; refusals come back as `ack` events naming the key. While it is down, keys go as
  requests (`POST /api/ir-send`) on the sender thread, as before.
- **Touchpad and Keyboard** (mode tabs under the header, docs/UI_DESIGN.md 7.3). Touchpad
  (`src/touchpad.rs`): every 64 points of swipe is one arrow along the axis the drag settled on (wobble across it is ignored), only a short fast flick coasts (at most 3 more; touching again stops it), a short
  touch is OK; it sends the activity's own arrow and OK keys, so it works with any device that
  has them, infrared or Bluetooth. Keyboard (when the activity has a device with a Bluetooth
  address): types into it as you go over the WebSocket (`bt_text`, `bt_key`, docs/API.md 10.7;
  `src/typing.rs` turns each change of the field into Backspaces and text), Return sends Enter.
  The iPhone keyboard's dictation works through it. Not possible through the Hub: real touch
  (tvOS ignores a Bluetooth mouse) and Siri; those need Apple TV's own Companion protocol.
- **Gestures** (a tab when the activity's setup binds `SwipeUp`..`Tap`): the Ultimate's gesture
  screen (docs/REMOTE.md). One touch is one key: a swipe's key goes down once the finger has gone
  44 points along one axis, is held while it stays (the Hub repeats it), and goes up at the lift;
  a tap is `Tap`. Only the Hub's setup binds these keys; nothing is guessed. Under the pad, what
  each gesture does. Not yet: a gesture key's `confirm`.
- **Problems**: every error the app shows (a key the Hub refused, a lost live link, a failed
  sign-in, connect or Help) is kept on the phone (`src/problems.rs`, the last 200, in Application
  Support) with what was asked of the Hub and the underlying error. Each error message has Copy;
  the Account sheet (and the Connect and Sign in screens, once there are any) has Copy report:
  app and system, Hub, sign-in, live link, running activity, every problem kept, and the end of
  the Hub's own log (`GET /api/logs`) when this login may read it. Nothing is sent anywhere; the
  report goes to the clipboard to paste into an issue. Tokens and passwords never appear in it. Holding VOL, CH or an arrow repeats it on
  the Hub (press, hold every 250 ms, release), and a key fires on lift, not if the finger slides
  off. The Hub is followed over its WebSocket (`src/live.rs`), with polling only while that is down
  and a "Reconnecting" banner after 2 s. Failed keys show a snackbar. Icons are the app's own SVGs.

## Build and run

GPUI pins the newest stable Rust (1.100.0, `rust-toolchain.toml`), so this crate has its own
workspace. GPUI comes from git at a fixed commit.

```sh
cargo run                                 # macOS window
scripts/build-mac.sh                      # macOS app bundle, target/release/HNG GPUI.app, signed ad hoc
scripts/build-ios.sh sim [SIMULATOR_UDID] # iOS simulator, debug
TEAM=… PROFILE=….mobileprovision IDENTITY=… DEVICE=… scripts/build-ios.sh device  # iPhone, release
cargo test
```

The device build is signed like `app/shell/scripts/ios-device-install.sh`: an existing wildcard
development profile, nothing created on the Apple developer account. Bundle id
`com.harmony.hubcontrol.gpui`, so it installs next to the Tauri app.

The iOS bundle is `Harmony-NG.app`. Its blue icon matches the
[Android companion](../../android-app/icon.png). The [1024 px master](ios/Assets.xcassets/AppIcon.appiconset/Harmony-NG.png)
uses the RGB channels of the [shared iOS artwork](../shell/icons/ios/AppIcon-512@2x.png)
with no alpha channel. The Hub picker and sign-in bar use the small version of the same artwork.
The build compiles the catalog with Xcode's `actool`, merges the iPhone and iPad icon metadata
and includes the project [license](../../LICENSE) before signing.

## TestFlight builds

The iOS archive embeds [HarmonyWatch](../watchos/README.md) under the original
`com.avias8.harmonyng` app. The Watch app can launch and connect directly to a Hub
without the iPhone app installed. Use Xcode with the watchOS SDK. The iOS target
and its `com.avias8.harmonyng.watchkitapp` child each need Associated Domains
for signed distribution. Verify both IDs with `python3 ../apple-passwords/check_domains.py --live`.
The separate Watch-only scheme retains its own ID and container for standalone testing.

Run these commands from `app/gpui-ios` with Xcode, Rust via rustup and XcodeGen
(`brew install xcodegen`). The script generates `ios/Harmony-NG.xcodeproj` from
[`ios/project.yml`](ios/project.yml). Cargo links the ARM64 executable and creates
crash symbols. Xcode packages the icons, license and privacy manifest, signs the
app and creates the archive. Outputs go to a fresh directory in `target/testflight/`.

1. Validate a local archive without signing or accessing the Apple account.

   ```sh
   scripts/ios_testflight_release.sh --no-codesign
   ```

2. For signed builds, sign in under Xcode → Settings → Apple Accounts and set
   `TEAM` to your developer team ID. Xcode can manage the App ID, profiles and
   certificates. The default operation exports a local IPA without uploading.

   ```sh
   export TEAM=YOURTEAMID
   scripts/ios_testflight_release.sh --build-name 1.0.0 --build-number 1
   ```

3. Confirm that the iOS app record in App Store Connect uses `com.avias8.harmonyng`.
   This ID has separate storage and Keychain access from the development app.
   To upload, use a build number that has not already been uploaded for this version.

   ```sh
   scripts/ios_testflight_release.sh --build-name 1.0.0 --build-number 1 --upload
   ```

Both export and upload default to internal testing and keep the specified version and build
number. Add `--external` to produce a build eligible for external TestFlight and App Store review.
For example, `scripts/ios_testflight_release.sh --build-number 4 --external --upload` uploads
build 4. Use a new build number each time. The upload does not submit the app for review or invite
testers. Check Apple's processing results in App Store Connect before testing.
Verify the [product image permissions](#product-images) before wider distribution.

## Results (11 December 2026)

| Check | Result |
|---|---|
| macOS build and launch | Works (`cargo run`); `scripts/build-mac.sh` makes a signed (ad hoc) bundle that launches. Keyboard keys not yet checked in the window |
| iOS simulator, iOS 26.2 and 27.2 | Renders and runs; GPUI's own iOS example also runs on both |
| Typing in GPUI text fields with the iOS keyboard | Works: focus, caret, delete, password bullets, Return to submit |
| Real Theatre Hub (10.0.0.245) from the simulator | Reached over HTTP; `/api/auth/me` asks for sign-in; a made-up login shows the Hub's 401 as "Wrong user name or password." |
| Full flow against a fake Hub (127.0.0.1:18089) | Sign-in makes the token "Harmony-NG app (iPhone or iPad, 2026-12-11)" and ends the session; activities load; Start shows Starting… then Running; device keys send `/api/ir-send` with `live: true`; scrolling; hidden devices stay hidden |
| Keychain | The token survives a relaunch (the app opens straight on the Remote screen); Sign out deletes it on the Hub and in the Keychain |
| iPhone 15 Pro Max, iOS 27.2.1, release build | Installs and launches (process stays up). Not yet checked by a person on the phone |
| Size, iOS release | App 6.7 MB, 3.1 MB zipped. The Tauri app has only a debug build so far (24 MB zipped), so there is no fair comparison yet |
| Device layouts against the fake Hub (simulator) | Denon AVR (modes, sources with CBL/SAT lit, steppers, options, zones, setup pad, docked volume; Movie sent), Sony Blu-ray (disc menus, chapter transport; SkipForward sent), TiVo quick keys |
| Menu and tabs against the fake Hub (simulator) | Menu at launch, Favorites (TSN from off started Watch TV, then sent `Fav TSN`), Devices list and the Apple TV's own remote, the remote fitting above the tabs |
| Plugins against the fake Hub (simulator) | The list (Matter bridge not installed, Hello plugin 1.0.0 with 1.1.0 available), Install with the pairing steps, Remove with its notice, the no-room stop. Not yet: a real Hub, a Hub with sign-in off |
| Unit tests, fmt, clippy (macOS and iOS simulator) | Pass |

## What it showed

What GPUI did well here:

- The whole app is Rust: the Hub client, discovery and Keychain code could move to `hng-core` and
  be shared with the `hng` command-line tool.
- It feels native: no web view, so no WKWebView quirks such as the keyboard scroll issue in the
  shell.
- The app is small. The same code ran on macOS and iOS with only the window setup differing.

Gaps met while building it:

- **No ready-made controls.** GPUI has no text field, list or menu for apps outside Zed. The text
  field here is GPUI's own example code (about 600 lines) with a password mode added. Every control
  the Svelte app already has would need writing again.
- **Text input is young on iOS:**
  - The GPUI fork exposes the username and secure password fields as a pair. Starting
    AutoFill on either field can populate both. A password-only result keeps the editable
    username. **AutoFill** also opens the system picker on iOS and Mac. Check the Hub
    and confirm sign-in after filling. See [Apple Password AutoFill](../apple-passwords/README.md)
    for password manager setup and profiled Mac builds.
  - The Return key arrives as typed text, not a key event; the field turns it into submit.
  - Text that arrives in the same frame as a focus change is dropped: GPUI keeps the old field's
    input handler until the next frame, and that handler refuses text once its field has lost
    focus. Typing in the simulator straight after Return sent `emo-pass` for `demo-pass`. A person
    on the on-screen keyboard is too slow to hit it; a hardware keyboard might not be. The fix
    belongs in GPUI (hand the text to the newly focused field).
- **Touch is mouse-shaped.** GPUI turns a tap into mouse down and up only when the finger lifts, so
  a key cannot tell it is being held. `src/press.rs` claims the touch as it starts (GPUI's
  `TouchDragEvent`) and reports the lift and whether it was inside. An element-level press API in
  GPUI would make this unnecessary.
- **No VoiceOver.** GPUI's accessibility support (AccessKit) exists on macOS but is not wired to
  iOS, so the app is invisible to screen readers.
- **Simulator entitlements.** The Keychain needs an entitlement that the simulator reads from the
  binary itself, so `build.rs` links it in, as Xcode does.
- **Same unknowns as the shell.** Bonjour finds nothing inside any simulator app, the shell's
  included (see `app/shell/POC_NOTES.md`), so discovery still has to be confirmed on the iPhone.
- **Second interface.** The Hub's own web page still needs the Svelte interface, so a GPUI app
  means two interfaces to keep in step, translations included (this app is English only).

## Still to do on the phone

Allow Local Network when asked, check that both Hubs appear, sign in, and compare how the Remote
screen feels against the Tauri app. Unanswered: scrolling and touch on the device at 120 Hz, memory,
and launch time.

## Product images

The Hub picker, sign-in and overview use the [Harmony Ultimate Hub product image](https://cdn-cx-images.dynamite.myharmony.com/mh/ssv2/products/hero-ultimatehub-280-232-v1.png)
from [Logitech Harmony support](https://support.myharmony.com/en-us/hub). The bundled PNG
is unchanged and represents all Hubs. Discovery does not report the enclosure model.
Logitech owns the artwork. Redistribution rights have not been verified.

The Remotes screen uses local product photos. `src/remote_art/photo.rs` maps the
Hub's model IDs to images and key positions. Unknown RF models and generic Bluetooth
remotes keep the shared drawing until the Hub can identify a specific model.

- Logitech Harmony support supplies the [Elite](https://cdn-cx-images.dynamite.myharmony.com/mh/ssv2/products/hero-elite-160x515-v2.png)
  (also used for the Pro 2400 handset), [950](https://cdn-cx-images.dynamite.myharmony.com/mh/ssv2/products/hero-950-160x515-v1.png),
  [Ultimate and Ultimate One](https://cdn-cx-images.dynamite.myharmony.com/mh/ssv2/products/hero-ultimate-152-503-v1.png),
  [Ultimate Home](https://cdn-cx-images.dynamite.myharmony.com/mh/ssv2/products/hero-ultimatehome-160x515-v1.png),
  [Touch](https://cdn-cx-images.dynamite.myharmony.com/mh/ssv2/products/hero-touch-154-512-v1.png)
  and [Companion](https://cdn-cx-images.dynamite.myharmony.com/mh/ssv2/products/hero-homecontrol-160-508-v1.png)
  product PNGs. These files are unchanged. The Hub does not report handset colour.
- The [Smart Control handset](https://c1.neweggimages.com/ProductImageCompressAll1280/80-111-078-09.jpg)
  is framed separately from the Hub in [Newegg's product photo](https://www.newegg.com/logitech-915-000194-universal/p/N82E16880111078).
  Redistribution rights for the Logitech and Newegg images have not been verified.
- The [PS3 Bluetooth remote photo by Evan-Amos](https://commons.wikimedia.org/wiki/File:PS3-Bluetooth-Remote.jpg)
  is public domain. The app shows the original BD remote upright against transparency.
  Both JPEG photos use a clipped SVG layout exported to PNG for fast display.
