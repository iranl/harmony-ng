# Phone remote prototype

Run `npm ci` in `android-app`, then choose a build.

- `node phone/build-demo.mjs` creates a standalone `dist/phone.html` with simulated devices. Open it locally, start Movie night and swipe between navigation and playback. Try pinning a command from All commands.
- `npm run build -- --mode phone` uses the existing hub client. Run `npm run sync` to copy that build to Android. Use **‹ Remote** to return from setup.
- `npm run build` keeps the default interface and clears previous output.

The prototype uses English labels. Command assignments are automatic unless you select a remote slot in App Settings.
