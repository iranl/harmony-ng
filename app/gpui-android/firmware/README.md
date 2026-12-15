# Android firmware inputs

Android 0.60.0 targets **4.0.3 for the v4 platform** in the test APKs. The [4.0.3 build input prerelease](https://github.com/avias8/harmony-ng/releases/tag/setup-runtime-v4.0.3) passed archive and emulation checks. The build downloads that ZIP on first use, checks it before caching and checks it again before packaging. Use an absolute path with `-Runtime` for an offline build. It has **no physical flash, boot, recovery or remote validation**. No update runs on app launch. Keep this build for testing. Distribution signing stays disabled for the 4.0.3 test build.

[The review record](v4.0.3/review.json) identifies the exact source and three archives. [Hub files](v4.0.3/hub-files.json) and [touchscreen files](v4.0.3/remote-files.json) pin individual members. The Android package excludes the thirteen host Python tools. The remote ZIP includes its version and platform, all 240 theme files and both new text assets. The stock backup helper is the same pinned MIPS BusyBox in both releases.

[The published desktop input](desktop.json) is still 4.0.2. Use `suite.ps1 -DesktopRuntime` to select that pair and its original inventories explicitly. Android never falls back to 4.0.2 when a 4.0.3 download fails. Mixing versions, replacing the nested ZIP, or passing a daemon-only archive stops packaging. Setup checks the installed version separately from the bundle. Companion reads online update offers from the selected Hub and checks again before applying.

## Recheck the candidate

Use Python 3.11 or newer from the repository root. Supply the two full preview ZIPs from the same build as the review record. Use an empty destination. The script makes a temporary copy of the desktop verifier, changes only the review inputs in that copy, assembles the filtered runtime twice, checks both extractions and leaves the release pins alone.

```powershell
$review = Get-Content app/gpui-android/firmware/v4.0.3/review.json -Raw | ConvertFrom-Json
python build/review_fork_runtime.py --commit $review.firmware_commit `
    --hub ./inputs/harmony-hub-v4.0.3.zip --hub-sha256 $review.hub_sha256 `
    --remote ./inputs/harmony-remote-v4.0.3.zip --remote-sha256 $review.remote_sha256 `
    --output ./candidate-review
$zip = Resolve-Path ./candidate-review/setup-runtime-v4.0.3.zip
if ((Get-FileHash $zip).Hash -ne $review.runtime_sha256) { throw "Unexpected runtime" }
app/gpui-android/suite.ps1 -Runtime $zip -Release
```

The script also checks ELF machine types, both uImage lengths and CRCs, flash partition limits, SquashFS size, compiled version and revision, font glyph bounds, browser assets, WebAssembly and matching theme contents. The checks authenticate inputs against separately recorded hashes. They cannot establish where a newly compiled binary came from or whether hardware can boot it.

## Build provenance

The source tree records 4.0.3 starting at `18f47283054aa1dc441fdd6807324ccbef5cf462`. The candidate was built from `ab1cb3d3b4414dad344b03124d62b445d596fd11` with its Git revision available to the compiler. There are no Hub or remote payload changes between that revision and the Windows Setup integration at `1bf9521572c962b5f7ba58f148d7b3775324db4d`. The Android branch adds the USB packager in `325c2a7fad87470e733cf28355df92a477c33fff` and complete web themes and sorted archive creation in `4db40c566fc577682e39115e5c5974626a7a9b34`.

- The isolated Linux build used the legacy Bootlin MIPS and ARM uClibc toolchains with `TOOLCHAIN_VER=2017.05` for v4 userland. Verify both platform markers. Default time64 binaries need a different system.
- The kernel came from Linux 6.18.65, SHA-256 `c92606f956f09dc50b5a0e2af9e86763fce27ada1647de97f8d1ac8cfc95801d`. The kernel compiler was GCC 12 for MIPS. The static recovery build used Bootlin 2026.08-1. BTstack revision was `9edb5d82ea6ec4466a393415d65030929330acdf`.
- The firmware build used `SOURCE_DATE_EPOCH=1797280701`, `build/build_kernel6.sh`, `build/compile_all.sh all`, `LINK=static build/compile_all.sh util`, and the static and shared MIPS BusyBox builds. For the handset, `REQUIRE_THEMES=1 build/compile_all.sh remote` supplied USB and OTA inputs.
- The browser build packed the locales and included the remote renderer from Emscripten 6.0.13 and the three theme TARs from `tools/remote_render/build_theme.py --tar` before running the web build. Node was 26.13.1.
- The preview packagers used the pinned 4.0.0 bases. Hub SHA-256 was `818d31f11fca6e11204092167288cf814e53277418f48152cbbb4adf9a2f7464` and remote SHA-256 was `7732c155efce19fc14114eba1985fb3ff0548bf010084a1b8f5420beb43e5f73`. Two passes of each packager produced identical bytes from the same compiled inputs. A fresh compilation can change bytes and needs its own review.

## What ran

The MIPS userland ran through QEMU in the candidate's extracted root filesystem. The kernel and radios were not booted. The stock platform marker reported v4, the IPv6 module was present and the ARM touchscreen process passed `remote_ui --check`. The dry-run daemon reported version 4.0.3 and revision `ab1cb3d`. The Quest connected to that exact binary through loopback and ADB with a fictional manufacturing record and the sample equipment under `tests/fixtures/ha/sample_config`. It authenticated, remembered a login, read both sample activities, ran Watch TV once in simulation, refreshed state after relaunch and revoked the test token. The fixture used a non-routable Docker network and simulated IR output. The filesystem, RAM and network capabilities shown by emulation are unsuitable for hardware qualification.

Physical testing still needs a consenting owner, a supported spare Hub, independent backup and recovery checks, USB networking, radio pairing and a spare touchscreen. Keep the original recovery files and never use the review build to downgrade a newer Hub.
