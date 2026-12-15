# Harmony-NG Companion for Mac

Native SwiftUI and AppKit client for macOS 14 or later. This target is independent of the Setup installer. It uses the adjacent AppleHubKit package, iOS app icon, product photographs and button measurements from this checkout. Keep the folder structure intact when building.

For Hub sign-in on Apple devices, see [Apple Password AutoFill](../apple-passwords/README.md)
for the Bitwarden URI and signing requirements. Only a signed build with the associated domain can suggest saved Hub logins.

## Install the Mac preview

- **Native SwiftUI Companion `1.0` (Apple silicon, notarized, macOS 14+):** [Download Harmony-NG Companion 1.0 for Apple silicon](https://github.com/avias8/harmony-ng/releases/download/harmony-ng-legacy-2026-12-14/Harmony-NG-Companion-1.0-arm64.dmg) · [Release notes and checksums](https://github.com/avias8/harmony-ng/releases/tag/harmony-ng-legacy-2026-12-14)
- **Universal GPUI Companion `0.60.0` (Apple silicon + Intel `x86_64`, Developer ID signed / unnotarized, macOS 12+):** Included in [`harmony-ng-0.60.0-preview.2`](https://github.com/avias8/harmony-ng/releases/tag/harmony-ng-0.60.0-preview.2) alongside Mac Setup `0.60.0`.

Both native SwiftUI and universal GPUI previews support unified `1–63` `[A-Za-z0-9_.@+-]` usernames (including email addresses) and `unitID`-bound Keychain token storage across macOS Hubs. Open the disk image and drag Harmony-NG Companion to Applications. Back up your Hub configuration before trying edits.

## Build and run

From this directory, with recent Xcode command line tools and Python 3 installed, run `./build.sh` and open `build/Harmony-NG Companion.app`. The script produces a locally signed application for the build machine. Run `swift test` for the isolated loopback workflows and `swift test --package-path ../apple-shared` for the client and configuration suites.

For an unsigned local build covering Apple silicon and Intel, run `./build.sh --arch universal --unsigned`. Both Rust targets (`aarch64-apple-darwin` and `x86_64-apple-darwin`) must be installed. Use `--arch arm64` or `--arch x86_64` for one slice. Unsigned output goes to `build/unsigned/`.

To explore without hardware, run `python3 Tests/fixture.py` in a separate terminal. Then run `open -n "build/Harmony-NG Companion.app" --args -fixture`. This mode restricts connection to 127.0.0.1 on port 18189 and skips discovery, saved addresses and Keychain. The fixture cycles through the Companion home buttons. Changes live in memory until the fixture stops.

## Menu bar

Click the remote icon in the macOS menu bar to see the connected Hub and current activity. With the app in front, the Activities menu offers the same controls. Choose a Start action to switch immediately, or All Off to stop. Opening the menu sends nothing. Controls are disabled during editing, transitions and outages. You can reopen the main window or compact remote here. Closing the windows keeps the companion running. Quit Harmony-NG removes the icon.

## Device library in this checkout

Open **Devices → Add or manage devices** in the sidebar. The [device library](../device-library/README.md)
can import IR profiles, find missing buttons and change activity membership. Build from this checkout to try it.

## Everyday use

Choose a Bonjour result or enter an address. Plain host names use HTTP port 8089. Use a trusted network or a trusted HTTPS endpoint. Sign in with the Hub account when prompted. Choose Remember to save a revocable device token in Keychain for the verified Hub ID. Existing users of the old session store must sign in again. If the Hub cannot supply its ID or issue a device token, use Sign in once.

After an address change, select the Hub's factory Bonjour hostname or its uniquely resolved IPv4 address with the same scheme and port. If local name resolution fails, you may need to sign in again. Local DNS is a routing check and requires a trusted network. Companion checks the authenticated Hub ID before opening the dashboard. Switching Hubs retains saved access. Sign Out and Forget removes local access and requests revocation for the saved token. Check Hub settings if revocation cannot be confirmed.

- Use the sidebar to browse. Only Start, All Off, remote keys and send buttons on a device page operate equipment. The sequence switch displays steps. Neither preview nor selection executes a sequence.
- Command-1 shows the live remote, Command-2 opens the pinnable remote, Command-3 shows handsets, Command-R refreshes and Command-K switches Hubs. Click a remote key or focus the pad to enable arrows, Return, Delete, Space, P, H, M, minus and equals for navigation, selection, back, play, pause, home, mute and volume.
- The remote prefers the first paired handset with a screen and otherwise the first paired slot. Hover over keys to check destinations. Operators and Hubs without an accessible map use command matching. The compact window follows the running activity.
- Administrators can edit or use Command-N to create an activity. Drafts are in memory. Save to Hub (Command-S) reads the latest configuration before writing. A conflicting edit keeps the draft open. Discard and refresh before rebuilding it. This check cannot prevent changes between the read and write. After an ambiguous network failure, refresh and check the Hub before retrying a creation.
- Handsets shows RF and Bluetooth status where supported. PS3 pairing requires compatible Hub firmware and a separate confirmation. Configuration writes do not push handset firmware or sync hardware.

Harmony-NG by iranl and contributors. MIT license in the repository and app bundle. Credits to Ripthulhu for the foundational Harmony Hub research. See the [project acknowledgements](../../README.md#license--legal-information).
