# Harmony-NG Setup and Companion for Android · 0.60.0

[ARM64 test APK](https://github.com/avias8/harmony-ng/releases/download/harmony-ng-0.60.0-preview.2/Harmony-NG-0.60.0-Android-test-arm64-v8a.apk) · [x86_64 test APK](https://github.com/avias8/harmony-ng/releases/download/harmony-ng-0.60.0-preview.2/Harmony-NG-0.60.0-Android-test-x86_64.apk) · [SHA-256](https://github.com/avias8/harmony-ng/releases/download/harmony-ng-0.60.0-preview.2/Android-Suite-SHA256SUMS.txt) · [Privacy](PRIVACY.md)

Use ARM64 for Meta Quest 3 and most phones. The x86_64 build targets emulators and compatible devices. The minimum is Android 10 (API 29). Both are optimized, locally debug-signed test builds. They share the application ID `io.github.avias8.harmonyng.android` and can coexist with the [read-only demo](README.md).

**This app can operate equipment and change settings.** Use a trusted network. The [4.0.3 runtime](firmware/README.md) passed packaging and emulation checks. Booting it on a physical Hub, USB installation, recovery and remote updates are unverified. Keep verified backups off the device. Do not use this preview to update equipment you rely on.

## Using the panel

Sideload the matching APK, for example with `adb install -r FILE.apk` on an authorized device. On Quest, launch it as a 2D app from Unknown Sources. Use the pointer to select controls and drag to scroll. On a phone use touch. If Android reports a signature conflict, check the installed build and export private backups before considering removal.

| Area | Implementation and validation boundary |
| --- | --- |
| Setup | The desktop Rust wizard handles owner access, verified stock backup, import or start fresh, upgrade checks, recovery and resource planning. Android supplies the file picker, USB permission and network adapters. A factory Hub without existing access is unsupported. |
| Backup | Native TAR, installed BusyBox, then verified local TAR. Only missing capabilities can lead to an explicit **Allow once** prompt. Unconfirmed cleanup blocks installation. Keep a copy outside app storage. A checksum detects damage but does not encrypt a backup. |
| Accounts | Separate Setup and Companion grants use Android Keystore. One-time sign-in works without saved storage. Import an existing owner key for Setup and choose the trusted-hosts file again when reconnecting. Forgetting the local key does not change a Hub. |
| Companion | The desktop GPUI views and shared crates cover activities, devices, READYWARE JSON, infrared and network plugins, Matter guidance, remote feedback and button editing. Synthetic tests exercise sign-in, interrupted saves, identity checks, touchscreen filtering and PS3 assignments. |
| Hardware | Quest 3 exercises panel rendering and input. Phone testing uses an Android emulator. Local test Hubs stand in for physical equipment. Real USB Ethernet, Apple TV pairing, Matter commissioning and handset operations still need device tests. |

## Quest 3 and emulator results

These captures show the GPUI panel on a physical Quest 3. The separate lab build used a local fixture with fictional equipment. The downloadable test APKs are separate builds that can operate real equipment.

| Setup backup consent | Companion activities | PS3 button editor |
| --- | --- | --- |
| ![One-time backup consent on Quest 3](evidence/quest-suite-archiveoffer.png) | ![Simulated activities on Quest 3](evidence/quest-suite-home.png) | ![Remote mapping on Quest 3](evidence/quest-suite-ps3.png) |

The [offline suite](tests/validate.py) passed 50 scenarios on each target. It checks reconnect without command replay, interrupted saves, changed Hub identity, backup cancellation and cleanup failure. The photo test recorded 51 distinct PS3 button names on each target. It used accessibility actions on Quest 3 and injected touches on the x86_64 Android emulator. A physical Android phone and a physical Hub still need testing.

Android [Setup](setup/Cargo.toml) compiles the [desktop wizard](../desktop/src/main.rs). Android [Companion](companion/Cargo.toml) compiles the [iOS app entry point](../gpui-ios/src/main.rs). The Android crates supply platform adapters. The browser interface remains separate.

## Rebuild on Windows

Use PowerShell 7, Rust MSVC, Java 17, Android platform 35, build-tools 35.0.1, platform-tools and NDK 29.0.13113456. Set `ANDROID_HOME` and `ANDROID_NDK_HOME` to the installed SDK and NDK. Start with a standard Android Studio debug keystore at `~/.android/debug.keystore`. From `app/gpui-android` run

```powershell
rustup target add aarch64-linux-android x86_64-linux-android
cargo install cargo-ndk --version 4.1.2 --locked
./suite.ps1 -Release -Abi arm64-v8a
./suite.ps1 -Release -Abi x86_64
python tests/check_apk.py target/suite-arm64-v8a-release/Harmony-NG-0.60.0-arm64-v8a.apk
```

The script downloads the pinned 4.0.3 archive, verifies its digest and inventories, builds the Rust library and signs the APK. Find the APK and checksum in `target/suite-<ABI>-release`. A different signing key changes the APK digest. Distribution signing is disabled for the 4.0.3 candidate. Desktop Setup uses its separately pinned 4.0.2 runtime.

## Repeat the offline UI tests

With a dedicated authorized device, replace `SERIAL` in both commands. Use `-Abi x86_64` for the phone emulator and add `--touch` to the Python command for touch hotspot checks.

```powershell
./suite.ps1 -Lab -Probe -Install -Serial SERIAL
python tests/validate.py --serial SERIAL
```

The separate lab app connects through ADB reverse to a loopback fixture. The probe exercises Android accessibility controls and captures only the app surface. Evidence lands in `target/validation`. Never publish the lab or probe APKs.

## Port boundaries

The [backend notes](README.md#backend-choice) describe the pinned GPUI Android port, NativeActivity, wgpu and system text. The suite keeps that dependency pinned without local GPUI source edits. Window lifecycle, text and pointer handling are general platform work. Device permission routing, app navigation, credential scopes, USB identity checks and Hub logic belong in Harmony-NG. The suite reuses desktop components and shared Rust models alongside Android adapters. Full iOS and Windows hardware parity is still under test.
