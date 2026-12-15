# Harmony-NG for Apple TV

Native SwiftUI control and configuration app for tvOS 17 and later. Harmony-NG by iranl and contributors. Release builds use original handset diagrams and the public-domain PS3 remote photo. The app uses [AppleHubKit](../apple-shared), bundle ID `com.avias8.harmonyng`, version 1.0.0 and build 6.

Open [HarmonyTV.xcodeproj](HarmonyTV.xcodeproj) with Xcode and choose the HarmonyTV scheme. Regenerate with `xcodegen generate` here after changing project.yml or adding source files.

## Local verification

From this directory run the following commands for the package and unsigned Apple TV device build.

```sh
swift test --package-path ../apple-shared --scratch-path /tmp/harmony-tv-kit
xcodebuild -project HarmonyTV.xcodeproj -scheme HarmonyTV -configuration Release \
  -destination 'generic/platform=tvOS' -derivedDataPath /tmp/harmony-tv-device \
  CODE_SIGNING_ALLOWED=NO build
```

Start `python3 Tests/fixture.py` in a separate terminal. It serves two loopback-only Hubs on 127.0.0.1. Port 18089 hosts the configuration demo, and port 18090 hosts the simulated sign-in test. For the UI test set TV_ID to a tvOS simulator UDID from `xcrun simctl list devices available`.

```sh
xcodebuild -project HarmonyTV.xcodeproj -scheme HarmonyTV \
  -destination "platform=tvOS Simulator,id=$TV_ID" -parallel-testing-enabled NO \
  -derivedDataPath /tmp/harmony-tv-sim CODE_SIGNING_ALLOWED=NO test
```

For manual testing launch Debug with the argument `-fixture`. Optionally append `Control`, `Control -direct`, `Devices`, `Remotes` or `Picker` to choose the opening screen. Fixture mode bypasses discovery and does not save the test address. On the simulator, launch Debug with `-loginFixture -resetFixture` to test the sign-in screen. Select the loopback Hub. The mock expects the synthetic username `admin` and password `test123`. Open the focused password field with Select, enter the fixture password and dismiss the keyboard. Choose **Sign in and remember**, terminate the app and relaunch with only `-loginFixture`. Verify that the dashboard opens. Sign out and relaunch again to verify that the picker returns. These tests use a separate Keychain service and preferences suite. Stop the fixture with Control-C.

## Control a Hub

Control opens first. Administrators can scroll past Devices to Plugin status, then check current memory, storage and installed device or input plugins. Refresh samples the Hub once. Older Hubs may omit some readings. Move focus to browse, then select an activity to start it. Selecting the running activity returns to its remote. The controls follow the primary RF layout and current activity when accessible. Disabled buttons have no available route. For a combined device, select its explicit command in Devices if an automatic route is ambiguous. Power off asks for confirmation.

Choose a device in the Control list for direct commands. Plugin status appears below the devices when reported. Remotes shows handset status. The Activities and Devices tabs remain configuration tools.

## Configure a Hub

Choose a discovered Hub or enter its address on a trusted home network. HTTP is unencrypted. Use a stable address for each Hub and HTTPS where available.

### Fill a saved password

Select **AutoFill with iPhone** to open the nearby sign-in sheet, or select the focused **Password** field to use the iPhone keyboard. The username starts as `admin` and remains editable. Check the selected Hub before you confirm. If several logins are suggested, choose the one named for this Hub.

See [Apple Password AutoFill](../apple-passwords/README.md) for the dedicated Bitwarden URI and signing requirements.

### Remember a Hub

- **Sign in and remember** opens the last remembered Hub on launch. Anyone using this Apple TV can then use your account’s permissions. The app saves a revocable device token in the local Keychain for the exact scheme, host and port. It never saves your password.
- **Sign in once** keeps the login in memory. Use this option on a shared TV. Switching Hubs ends this temporary session.
- **Switch Hub** returns to the picker and stops automatic reopening until you select a remembered Hub again. Other remembered logins stay available.
- **Sign Out** (the exit icon beside Switch Hub) clears this Hub’s saved login. The minus button in the picker also forgets the address. Both request revocation on the Hub. If the Hub is offline, check its access tokens and remove the corresponding **Harmony-NG · Apple TV** entry when it is reachable.
- If the Hub rejects access, the app asks for a new login. An ordinary network outage preserves the saved token. Older Hubs without device tokens can remember only the current login session, typically 24 hours.

### Edit your setup

- Move focus down the left list to inspect activities or devices. Select a row to move to its settings.
- Administrators can create activities, change names and display order, select devices and arrange start and stop sequences. Add commands from included devices or insert delays. Remove dependent steps before excluding a device. Editing a sequence never runs it.
- For existing devices, edit names, power management, warmup and command delays, and visibility on remotes and in the web Devices tab. Use desktop Setup to provision devices, learn commands and push remote configurations.
- Done or Back closes a settings page and keeps the draft. Save to Hub writes it and reloads the lists. Discard or Back from the main editor asks before throwing changes away. Use Refresh to pick up changes made elsewhere.
- Activity writes require complete start and stop sequences. The app checks for conflicting edits before saving and preserves unknown step fields. Device saves send only changed fields. The Hub has no atomic compare-and-save, so avoid simultaneous edits in Setup.
- Remotes retains RF and Bluetooth status and PS3 Blu-ray remote registration. Pair starts registration immediately. Hold START and ENTER until the Hub reports the paired address. Compatible firmware and Bluetooth are required.

The simulator fixture accepts configuration saves in memory. It does not verify LAN discovery, real Hub writes, or Bluetooth registration.
