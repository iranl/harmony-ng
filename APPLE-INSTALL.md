# Harmony-NG for Apple devices

Use a Logitech Harmony Hub already running Harmony-NG on the same trusted network. The Companion apps control the Hub. Use [Setup](README.md#desktop-setup) on a computer for backups and installation.

## TestFlight

[Join the beta](https://testflight.apple.com/join/mATMudD7) with the Apple Account you use for TestFlight. Check TestFlight for builds currently offered to your device. Availability can differ by platform during beta review.

| Device | Build | Getting started |
| --- | --- | --- |
| iPhone or iPad · iOS or iPadOS 15+ | 1.0.0 (18) | Choose your Hub and sign in if prompted. Pick an activity or open Devices for direct commands. |
| Apple Watch · watchOS 10+ | Included with build 18 | Open Harmony-NG in TestFlight on the paired iPhone and install the Watch app. On the Watch, choose **Add Hub** and enter the Hub address. The Watch connects directly to the Hub. |
| Apple TV · tvOS 17+ | 1.0.0 (5) | After joining, open TestFlight on Apple TV using the same account. Choose **Sign in once** on a shared TV. Use the Siri Remote to start an activity, select devices and control playback. |

If your Hub does not appear, allow local network access and enter its address manually. Administrator access is needed for configuration changes. When reporting issues, omit passwords, pairing codes and private network details.

## Other downloads and source

- [Mac Setup and Companion](README.md#downloads) have separate downloads. The published previews require Apple silicon. See the [Mac Companion build instructions](app/macos-companion/README.md) for the current source.
- [AltStore and the unsigned IPA](README.md#installing-apple-previews) use iPhone and iPad build 8. They do not include the Watch app.
- For local builds, use the full checkout so the projects can find their shared libraries and artwork. See [iPhone and iPad](app/gpui-ios/README.md#testflight-builds), [Watch](app/watchos/README.md), [Apple TV](app/tvos/README.md) and [Vision Pro](app/visionos/README.md).
- The [first preview](https://github.com/avias8/harmony-ng/releases/tag/apple-preview-1) remains available for older downloads. Its Apple TV source only supports configuration.

## Release source

[iPhone, iPad and embedded Watch build 18](https://github.com/avias8/harmony-ng/commit/26b125878fdae7f3297073d05678dead6377e2fe) and [Apple TV build 5](https://github.com/avias8/harmony-ng/commit/0e3b360d23235cda6795e7d80d1960049e4d9ed7) use separate build numbers. For a local unsigned packaging check of build 18, run the following from the matching checkout on a Mac with the iOS and watchOS SDKs.

```sh
cd app/gpui-ios
scripts/ios_testflight_release.sh --no-codesign --build-number 18
```
