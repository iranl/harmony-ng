# Harmony-NG Remote

Standalone Pebble watchapp and bundled PebbleKit JS bridge for a Harmony-NG 4.x hub. See [installation and controls](INSTALL.md) and [Appstore submission](store/SUBMIT.md). No hub modification or separate phone service is required.

## Build and test

Use Pebble Tool 5.3.3 with SDK 4.44. Run `pebble build` in this directory. The SDK names the PBW after the directory, so use **harmony-pebble** for the packaging scripts. The Node tests can run without the SDK via `node test/phone.test.js`. To check the bundled JS pass `build/pebble-js-app.js` as the next argument.

For Windows PowerShell with Docker Desktop running Linux containers, review the [SDK terms](https://developer.repebble.com/legal/sdk-license/) before building. The Dockerfile answers yes to the SDK installer.

```powershell
docker build -t harmony-pebble-sdk .
docker run --rm --network none -v "${PWD}:/work/harmony-pebble" harmony-pebble-sdk pebble build
node test/phone.test.js build/pebble-js-app.js
docker run --rm --network none -v "${PWD}:/work/harmony-pebble" harmony-pebble-sdk sh tools/capture.sh basalt
```

Repeat the capture command for each platform in package.json. It installs the actual PBW in a headless emulator and uses button presses to take demo screenshots. Run `python tools/package.py` with Pillow to check sizes and package the release under dist. Store art is checked in. The optional icons.py and banner.py generators use Pillow. The banner uses Segoe UI or accepts bold and regular font paths.

## Design

The watch sends the selected row, action and screen revision. The phone resolves devices from GET /api/devices and GET /api/activities, confirms transitions with POST /api/activity or POST /api/poweroff, and reads GET /api/activity before POST /api/ir-send. The latter uses the named command with a single live tap. Activity checks reduce accidental control after an external change, but the status check and tap are separate requests. Only screen labels and feedback cross Bluetooth. The demo makes no network calls.

The release UUID is `3d055cc8-fff1-41c5-a0e3-8db8b54cb464`. Keep it for updates. The author field uses avias8. No publication is triggered by any build or packaging script.
