# Harmony-NG GPUI for Android

For **Setup and Companion 0.60.0**, use the [Android test build and build instructions](SUITE.md). This page describes the original sample app.

## Original GPUI proof

A read-only Companion experiment for [discussion 314](https://github.com/iranl/harmony-ng/discussions/314). A Rust cdylib renders the panel in GPUI through Android's NativeActivity and wgpu. No WebView, Java UI or Unity runtime is involved. The APK has a separate application ID and uses the local Android debug signing key.

## Try the public APK

[ARM64](https://github.com/avias8/harmony-ng/releases/download/harmony-ng-0.60.0-preview.2/Harmony-NG-Companion-0.60.0-Android-GPUI-demo-arm64-v8a.apk) · [x86_64](https://github.com/avias8/harmony-ng/releases/download/harmony-ng-0.60.0-preview.2/Harmony-NG-Companion-0.60.0-Android-GPUI-demo-x86_64.apk) · [Android SHA-256](https://github.com/avias8/harmony-ng/releases/download/harmony-ng-0.60.0-preview.2/Android-GPUI-SHA256SUMS.txt)

Choose **Demo room** and tap **Movie night**. The public APKs have no Hub addresses and use sample data. The network capture below is from a local build with explicitly configured targets. Both variants share the app ID. Install only one at a time.

![Android emulator running the ARM64 public demo](evidence/public-arm-detail.png)

## Backend choice

On 14 December 2026, [GPUI main](https://github.com/zed-industries/gpui/tree/bcf01c850af39599443207298e9d4623d6863056/crates) had no Android platform crate. [Zed issue 43207](https://github.com/zed-industries/zed/issues/43207) points to a [separate Android tracker](https://github.com/mikayla-maki/gpui-projects/issues/12). [PR 398](https://github.com/zed-industries/gpui/pull/398) landed portable queue support. [PR 330](https://github.com/zed-industries/gpui/pull/330) for the Android backend was still open.

The build pins [theoparis/gpui at 33c30724](https://github.com/theoparis/gpui/tree/33c30724f18ecf88e0a6543887b826f44a687d7d). It follows GPUI 0.3's platform split and includes an Android example with emulator input evidence. [Mesa Hills](https://github.com/mesa-hills-research/gpui) also has mobile support and [IAmJSD](https://github.com/IAmJSD/gpui) documents a NativeActivity path on the 0.2.2 line. I chose the upstream-facing patch to minimize changes to the Harmony app.

The PR supplies activity lifecycle, display and window integration, dispatch, input translation and Android system font loading. No local GPUI source edits were needed. Android 16 emulator Vulkan crashed inside `vk_common_SetDebugUtilsObjectNameEXT`. Disabling debug assertions for **wgpu-types alone** selects its release instance defaults and fixed that crash. The rest of the dev build retains assertions.

## Windows build

Tested with Rust 1.100.0 MSVC, cargo-ndk 4.1.2, JDK 17, Android platform 35, build-tools 35.0.1, platform-tools and NDK 29.0.13113456 (r29 beta 1). Install the Android packages through SDK Manager. Use PowerShell 7 in `app/gpui-android` with the JDK on PATH. Set ANDROID_HOME and ANDROID_NDK_HOME if installed outside the paths in build.ps1. Use the standard local debug keystore at `~/.android/debug.keystore`. If absent, create one by running an Android Studio debug build.

```powershell
rustup target add aarch64-linux-android x86_64-linux-android
cargo install cargo-ndk --version 4.1.2 --locked
cargo test --locked --lib
./build.ps1 -Smoke
./build.ps1 -PublicDemo  # No local addresses, remapped compiler paths
# Optional. Omit for demo only. The two configured slots are Living Room and Theatre.
$env:HNG_ANDROID_HUBS = "192.168.1.20,192.168.1.21"
./build.ps1
# For the emulator, add -Abi x86_64 to either build.
```

Substitute only authorized private IPv4 addresses. Addresses are embedded in the binary, so leave this variable unset for a public demo. No credentials go into the build. The app sends only GET /api/activities on port 8089 after selecting a Hub. It makes no discovery or login requests, follows no redirects and stores no session. Use a trusted LAN.

```powershell
$adb = "$env:LOCALAPPDATA/Android/Sdk/platform-tools/adb.exe"
& $adb devices -l
$serial = "REPLACE_WITH_AUTHORIZED_DEVICE"
& $adb -s $serial install -r target/smoke-arm64-v8a/Harmony-NG-smoke-arm64-v8a.apk
& $adb -s $serial shell am start -W -n io.github.avias8.harmonyng.gpui/android.app.NativeActivity
# Check the counter, then replace the probe with Companion.
& $adb -s $serial install -r target/companion-arm64-v8a/Harmony-NG-companion-arm64-v8a.apk
& $adb -s $serial shell am start -W -n io.github.avias8.harmonyng.gpui/android.app.NativeActivity
```

## Evidence and boundaries

Android 16 (API 36) emulator with SwiftShader rendered the input probe. Two ADB taps incremented its counter. Both x86_64 and the ARM64 Companion APK using Android's native translation rendered the Hub picker, demo activity details and a live HTTP 401 from an access-controlled Hub. The x86_64 app also retained selection through background, resume and landscape-to-portrait resize. Five host tests cover input addresses, wire decoding, sorting, error handling and a loopback HTTP 200. The headset owner subsequently confirmed the physical interaction test worked. Separate hand tracking, sleep/wake recovery and long-session stability remain open. The iOS target was not rebuilt on Windows.

The shared iOS activity model and ordering live in `../gpui-ios/src/hub/activities.rs`. Android uses the existing hng-plugins request and response helpers and a desktop reconnect fixture for the clearly marked demo. The UI is a new, limited GPUI view. It cannot start activities, change settings, authenticate or replace the full desktop app. The shared types can move to a neutral Harmony crate upstream. The Android shell can stay isolated until GPUI ships a supported backend. Carrying the PR pin currently means owning backend compatibility, accessibility, text entry and GPU testing.


## Meta Quest 3 on Android 14 (API 34)

The locally configured ARM64 Companion APK launched as a 500 × 800 multi-window panel on a physical Quest 3. Android test taps opened **Demo room → Movie night**. A separate tap on **Living Room** made a read-only request to a real Hub. It returned HTTP 401 and the app showed **Sign-in required**. Returning to the picker produced a pixel-identical capture. The activity names below are sample data. No authenticated activities were fetched.

[Hub picker](evidence/quest3/picker.png) · [Sample activities](evidence/quest3/activities.png) · [Movie night](evidence/quest3/detail.png) · [Real Hub response](evidence/quest3/living-room.png)

Android instrumentation needed a DEX file, so the capture build added an empty Java class. PixelCopy captured the app surface alone, excluding headset passthrough. The native GPUI library was byte-identical in both builds (SHA-256 `5ea6c1e72e119b9501a8d88d4b96a7b809bb8e99a7ec6a623b371d0dfd2e911a`). After removing the test helper, we reinstalled and cold-launched the original APK and verified its on-device SHA-256 (`d01dbdd503f65c8d9fe462dcb5a519baa9e68f1ac6a80525275204c8485ad6e9`). The public demo omits local Hub addresses.

## Emulator captures

[Input counter](evidence/smoke-input.png) · [Hub picker](evidence/arm64-hubs.png) · [Demo details](evidence/arm64-detail.png) · [Network response](evidence/arm64-network.png) · [Resized panel](evidence/portrait.png)
