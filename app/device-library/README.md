# Device library

Open **Devices → Add or manage devices** as a Hub administrator. The iPhone, iPad and GPUI Mac apps use the Hub overview. Mac Companion uses the sidebar.

## Add a remote

- **Harmony IR Archive** loads the [community archive](https://github.com/pickysysadmin/logitech-harmony-ir-archive) by pickysysadmin. Choose a manufacturer and search for the model number on your equipment. Search tolerates spaces and punctuation. The number next to a model distinguishes similar records. Some models have no published IR codes.
- **ReadyWare** opens [Remote Finder](https://readyware.net/signal-editor.html#finder) in your browser with the search text. Choose the matching remote and download **HarmonyNG batch .json** from the builder. Come back to **Import JSON** and choose the download. A single HarmonyNG command export also works. Leave any placeholder device ID alone.

Review the buttons, name the new device or choose an existing infrared device, and choose activities. **Review changes** shows the pending assignments. Only **Add to Hub** or **Save changes** writes to the Hub. The library does not test-fire commands or program your handset. Sync it separately in Setup if necessary.

## Keep a profile current

Choose **Check for new buttons**, then a device and a source. The archive reads the current manifest and index when opened, then loads only the selected brand, model and code set. The refresh button fetches the displayed list again. A warning identifies cached results during network outages. ReadyWare uses its live Finder and a new export for each comparison. Neither service receives a Hub password or login token.

The comparison matches names without regard to case. Existing buttons remain in place, even when a new file has a different signal. Review any differences and select missing buttons. Combined, plugin, Bluetooth and network devices cannot receive IR updates here. Only modulated Pronto IR is imported. Unsupported entries and duplicate names are counted and skipped. Files are limited to 4 MB.

**Manage activities** changes membership without rewriting remote maps or generating power steps. Remove sequence and number pad references in the activity editor before unchecking a required device.

## Recovery

The library verifies command batches before saving activities and reads each changed activity back. If a save stops, reopen the library and check the Hub before retrying. Select the partially saved device for updates to finish missing commands. Review activity membership separately. The Hub has no transaction spanning multiple requests. Avoid simultaneous edits from other clients.

## Native READYWARE preview

[READYWARE](https://readyware.net/) provides Remote Finder and the HarmonyNG export format. Native lookup is in development. Released apps continue to use the browser and JSON import. The sample remotes below are synthetic.

In an iOS debug simulator, launch with `HNG_LIBRARY_PREVIEW=readyware`. For a debug build of Mac Companion, use `HNG_LIBRARY_PREVIEW=readyware swift run --package-path ../macos-companion HarmonyMac -fixture` from this folder. Both previews require the local fixture below. On Mac, open **Devices → Add or manage devices**. Choose **ReadyWare**, search for **CD 20**, open **Aurora CD-20**, clear the selection and choose **Play** and **Pause**. Add the device to **Listen to music**. Reopen the library and choose **Check for new buttons → Aurora CD-20 → Check ReadyWare**. Search again and confirm that only **Eject** can be added. Use **missing** for an empty result and **offline** to exercise retry. The browser link still opens an external site if selected.

### Adapter and desktop parity

- Inject a `ReadyWareCatalog` into `DeviceLibraryView`. A missing provider keeps file import and browser search available. The fixture is limited to debug builds on Mac and the iOS simulator. Keep the production provider disabled until READYWARE confirms the contract, permitted uses and limits.
- On explicit submission, `search` takes only the trimmed term. Display brand, model and category. Keep the opaque ID for selection. `remote(id:)` retrieves only that selection. Verify its identity, then parse HarmonyNG JSON through the same `Profile` validator used for files. The app limits a query to 80 characters and 96 UTF-8 bytes, results to 50 unique IDs and profile data to 4 MB. These limits are local to the app.
- Use a server-side adapter to hold the vendor key, enforce authorization and rate limits, cap response sizes before buffering, and normalize responses. Keep vendor secrets out of apps, Hubs, source control and logs. Never forward Hub credentials, device inventory, activities or learned codes. Bulk retrieval, background update checks and contributions are outside this preview.
- Keep search and review read-only. Preserve existing codes on a case-insensitive name match. Recheck inventory and activity state before saving. Apply only selected additions and reviewed membership changes through the existing installer. Keep READYWARE attribution and the manual JSON route visible even when lookup fails.

## Local verification

Run `swift test` here for offline checks. The iOS UI tests need XcodeGen and an iOS simulator with the current debug app installed. Start a fresh `python3 ../macos-companion/Tests/fixture.py` for each run. The simulator preview uses only that loopback Hub on port 18189 and skips stored credentials.

```sh
cd Simulator
xcodegen generate
xcodebuild test -project LibraryCheck.xcodeproj -scheme LibraryTests \
  -destination "id=$SIMULATOR_UDID" -parallel-testing-enabled NO \
  -only-testing:LibraryTests/Flow/testReadyWare \
  -only-testing:LibraryTests/Flow/testReadyWareFileFallback
```

The test captures the library, command preview and activity changes in the test result. Stop the fixture when finished. For the separate online archive smoke test, restart the fixture and replace both test filters with `-only-testing:LibraryTests/Flow/testFlow`. That test loads the public Sony CDP222ES record.
