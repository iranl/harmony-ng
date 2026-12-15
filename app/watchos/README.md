# Harmony-NG for Apple Watch

Open **Hub → Plugin status** with an administrator account to see available memory, free plugin storage, running device plugins and remote inputs. This page only reads the Hub on open and refresh. Older Hubs may omit measurements. Use the Plugin Library on iPhone, iPad or Mac for installation and configuration.

The [integrated TestFlight beta](https://testflight.apple.com/join/mATMudD7) includes Watch with iOS build 19. Install it through TestFlight on your paired iPhone. The watchOS 10+ app connects directly to an existing Harmony-NG Hub and can operate independently after setup. The standalone Xcode scheme remains available for development.

<p>
  <img src="Screenshots/Activities.png" alt="Active Apple TV and other available activities" width="162">
  <img src="Screenshots/Navigation.png" alt="Circular directional pad and four corner shortcuts" width="162">
  <img src="Screenshots/Playback.png" alt="Playback controls and volume strip" width="162">
  <img src="Screenshots/Remotes.png" alt="Handset battery gauges and last contact" width="162">
</p>

Shown on the 40 mm simulator with a fictional Hub.

## Connect

1. Choose **Check saved Hubs** to check known addresses without sending a saved sign-in. For a new Hub, choose **Add Hub** and enter its address or enable **Use Hub ID** for the firmware hostname. Tap **Check** to read its status without signing in or **Connect** to open it. A protected Hub can require sign-in before showing details. Standalone watchOS restricts Bonjour browsing, so the watch cannot enumerate unknown Hubs. On trusted Wi-Fi, enter the Hub’s stable hostname or IP address, such as `living-room.local` or `192.168.1.20:8089`. Plain addresses use unencrypted HTTP on port 8089. For a trusted TLS proxy, enter its full `https://` origin.
2. For a protected Hub, check the address and the Hub name if known. Enter your account or tap **AutoFill**. The username starts as `admin` and is editable. Verify the selection, particularly when multiple Hubs use the same username.
3. Choose **Sign in once** to keep access in memory, or **Sign in & remember** to reopen this Hub on launch. Selecting a password leaves that choice to you.

The [Apple password manager guide](../apple-passwords/README.md) describes how to save a separate login for each Hub. The app uses `https://harmony-ng.downwithmusk.ca/` solely for credential matching. It rejects this host as a Hub and refuses redirects. Only the selected Hub receives the login. Password manager availability depends on the watch and provider. Manual entry works independently.

## Control a room

- If an activity is already running, the watch opens its remote. Go back to **Activities** to see what’s active or start another one. Tap the signal icon for Hub details. When the Hub is offline, **Last active** shows the last known activity and **Retry Hub** checks the connection.
- Tap the arrows around **OK** to navigate. The corner buttons are Back, Home, Menu and Mute. Unavailable keys stay dimmed in place.
- Swipe between navigation, playback and additional controls. Playback shows only mapped or available commands. Pages without applicable controls are skipped.
- Turn the Digital Crown on a page marked **Crown volume**. The caption briefly shows the direction of the adjustment. The Hub does not report a volume level here. Turning the Crown on the page with **All commands** does not change the volume.
- Open **All commands** to search by name. On a combined device, the route below the command helps distinguish entries. Use **Devices** from the activity list to control a visible device independently, even with no activity running.
- **Sleep timer** lets the Hub turn off the current activity after 15 minutes to 4 hours. The timer keeps running when the watch sleeps. Changing activities clears it. Older firmware may lack this feature. **Power off** asks for confirmation before stopping the current activity.
- Tap the gear beside the Hub name to refresh the device list and mappings, switch Hubs, or sign out. Swipe left on a Hub in the picker to forget it.

Open **Remotes** for RF battery levels and last contact, Bluetooth connections and configured Matter assignments. Batteries at 20% or less appear in orange. **Battery unknown** means the Hub hasn’t supplied a valid percentage. The current activity takes precedence over defaults. Use iPhone, iPad or Mac to edit assignments. Open the Hub settings for firmware, RAM and connection status.

Administrators use the first paired remote with a screen, falling back to the first paired remote. Other accounts and Hubs without a mapping use the activity’s device commands. Explicit blank bindings remain disabled. The watch uses foreground HTTP requests and refreshes state on wake. Queued button presses are discarded on sleep, a lost connection or an activity change. See [Apple’s watchOS networking guidance](https://developer.apple.com/documentation/technotes/tn3135-low-level-networking-on-watchos).

## Saved access

A remembered login uses a revocable **Harmony-NG · Apple Watch** token with the account’s role. The watch saves it in the local Keychain for the exact scheme, host and port. It never saves your password. Older Hubs may issue only a short-lived session. A network error keeps saved access, while an authentication rejection prompts for a fresh login.

**Switch Hub** stops automatic reopening and ends a temporary login. Remembered accounts remain available. **Sign out** removes access for the selected Hub so you can use a different account. **Forget** also removes the address. Both ask the Hub to revoke saved access. If the Hub cannot be reached, remove the Apple Watch token in the Hub’s access settings once it is online.

## Automatic builds

The [watchOS workflow](../../.github/workflows/app-watchos.yml) runs on pushes and pull requests that change this app, its shared code, signing configuration, artwork, license or workflow. It also accepts manual runs and tags of the form `watchos-v1.2.3`. These tags are separate from Hub firmware releases.

Each watch size gets a separate Mac runner. Both the 40 mm and 46 mm simulators must pass all unit and UI tests against loopback Hubs. If Xcode loses its test service before the UI runner starts, the job can restart that simulator once. Assertion failures block packaging. Once both sizes pass, the build job checks AutoFill, runs AppleHubKit and packaging tests, and builds for device and simulator. A newer push cancels the previous run on that branch. The workflow uses the checked-in Xcode project, so regenerate it when adding Swift files.

Open a successful [GitHub Actions run](https://github.com/avias8/harmony-ng/actions/workflows/app-watchos.yml) and download its **HarmonyWatch** artifact. Branch and pull request builds are kept for 14 days and tag builds for 90 days. After extracting the download, run `shasum -a 256 -c SHA256SUMS` in its directory. The download contains

- A Release simulator app zip. Extract it and drag the app onto a booted Apple Watch simulator.
- An unsigned watch-only Xcode archive zip with matching crash symbols. Installation on a physical watch requires a signed build.
- `build.json` with the exact commit, Xcode version, app version and build number. Branches use the project version. Watch tags set the version from the tag. A build number such as `42.2` denotes run 42, attempt 2.

The workflow has read-only repository access. It never needs Apple credentials, uploads to TestFlight, creates a GitHub release or changes Hub firmware. To make the same packages locally, run `python3 -B scripts/release.py` from this directory. It prints the path to a new folder under `.build`.

## Build and test

Open [HarmonyWatch.xcodeproj](HarmonyWatch.xcodeproj) and run **HarmonyWatch** on a watchOS simulator. The iOS container is only for packaging a watch-only archive. The app uses [AppleHubKit](../apple-shared), the existing Apple Keychain helper, and the iOS app’s icon. Regenerate the project with `xcodegen generate` in this directory after changing the target specification or adding a Swift file.

For a signed device build, select a development team with an Associated Domains profile for `com.avias8.harmonyng.watch.watchkitapp`. The shared entitlement is in [AppleAutoFill.entitlements](../AppleAutoFill.entitlements). The archive container uses `com.avias8.harmonyng.watch`.

Run these checks from this directory with Xcode, a watchOS simulator and Python 3 installed.

```sh
python3 -B Tests/run.py
swift test --package-path ../apple-shared --scratch-path .build/AppleHubKit
python3 ../apple-passwords/check_domains.py
xcodebuild -project HarmonyWatch.xcodeproj -scheme HarmonyWatch -configuration Release \
  -destination 'generic/platform=watchOS' -derivedDataPath .build/Device \
  -archivePath .build/HarmonyWatch.xcarchive CODE_SIGNING_ALLOWED=NO archive
```

The test runner chooses a booted watch simulator when available. Use `WATCH_SIZE=40` or `WATCH_SIZE=46` to select the latest installed runtime with that size, or set `WATCH_ID` to an identifier from `xcrun simctl list devices available`. It starts two simulated Hubs on loopback ports 18289 and 18290 and stops them on exit. The archive command checks packaging without signing.

For a manual preview, start `python3 -B Tests/fixture.py` separately and add these launch arguments to the Debug simulator scheme.

| Launch arguments | Preview |
| --- | --- |
| `-fixture -resetFixture` | Open the Apple TV activity remote. |
| `-fixture -resetFixture -home` | Show the activity list with the Hub connection shortcut. |
| `-fixture -resetFixture -handsets` | Preview RF battery levels and Bluetooth connection states. |
| `-fixture -resetFixture -settings` | Show the Hub address, connection, firmware and RAM. |
| `-fixture -resetFixture -emptyFixture` | Enter `127.0.0.1:18289` on the initial setup screen. |
| `-loginFixture -resetFixture` | Choose Living Room and use the synthetic account `admin` or `alex` with password `demo`. |
| `-loginFixture` | Relaunch with remembered test access. |

Remove the arguments when finished and stop the server with Control-C before running the automated tests. Fixture modes use isolated preferences and Keychain services and are excluded from device builds. The simulations do not validate real LAN reachability, physical remote hardware or Apple Passwords and Bitwarden suggestions on a paired watch.
