# Original-style interface

This opt-in handset interface follows the navigation demonstrated on a Harmony
Touch running Logitech firmware. It is independent of theme and command mappings.
Enable **Settings → Display → Interface → Original**, or set `stock_ux=1` in the
handset's settings. Selecting Harmony-NG restores the normal interface.

- Activities scroll continuously, with flat rows, left-hand icons and wrapped names.
- A fixed footer toggles Devices/Activities, opens existing gestures, and opens Menu.
- Activities → active activity commands → numeric keypad form the horizontal sequence.
- Home returns to Activities. Reopening an active activity shows its commands from
  the beginning without restarting it. Cold activity starts retain existing safety
  confirmations and progress reporting.
- Commands put labels left and icons right. Mixed-width and icon-only buttons retain
  their mappings and layout semantics.
- The keypad shows 1–9 and centered 0, with telephone letters. Physical navigation
  skips the two empty cells; underlying Plus/Enter key mappings are untouched.
- Menu slides vertically, scrolls, and preserves the underlying list position.
  Help and Sleep Timer use the existing implementations. Fix It Myself opens manual
  device controls. Edit directs the user to the hub WebUI; a full original-style
  activity editor is outside this implementation.
- Devices use a light page; activity screens use a stock textured background when
  present on the device. Those Logitech assets are referenced locally, not bundled.
- Unobserved Star, Back, Exit and AV key semantics remain unchanged. Favorites are
  still supported by the normal interface; this mode's touch page sequence ends
  at the keypad. No RF protocol changes are introduced.

The host renderer accepts `--stock-ux` for reproducible previews with synthetic
configuration. `test_remote_mock_ui` covers geometry, hit targets, free scrolling,
menu restoration, Home, keypad codes, transition endpoints and mode persistence.

Upstream research (13 December 2026): issue #463 requests Home → Activities;
PR #497 concerns input lifecycle/macros rather than reproducing the stock UI;
merged #421 provides favorites and rendering features already in the base. The
latest main changes since our installed base do not restore the original handset
navigation. No unmerged protocol/input overhaul is required by this mode.
