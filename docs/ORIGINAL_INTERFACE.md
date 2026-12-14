# Original-style interface

This opt-in handset interface follows the navigation demonstrated on a Harmony
Touch running Logitech firmware. This experimental branch uses the Original
theme package. Select Original under Display → Theme. Selecting Classic restores
the normal layout. A scheduled palette change preserves manual navigation.
The old prototype's stock_ux setting is ignored.

## Theme feasibility experiment

A theme manifest can opt into the footer layout using `"navigation": "footer"`.
Missing or unknown values select standard navigation. Build the example with
`python3 tools/remote_render/build_theme.py original`. Use `--theme original`
with the built package under the renderer root's data/themes directory.

This demonstrates selection and fallback only. The single profile still
couples visual styling to behaviour across 14 remote files. Before proposing
a replacement, separate style roles (including wallpaper and icon precedence)
from a shared layout descriptor for content bounds, footer actions and pager
order. Rendering and hit testing must consume the same geometry. Keep RF
dispatch, confirmations and physical key preferences under firmware control.
Check theme changes during open menus and drags, scheduled changes and hub
settings pushes on a test device before deployment.

## Behaviour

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
  device controls. Edit in WebUI explicitly refers to the hub editor; a full original-style
  activity editor is outside this implementation.
- Devices use a light page; activity screens use a stock textured background when
  present on the device. Those Logitech assets are referenced locally, not bundled.
- Unobserved Star, Back, Exit and AV key semantics remain unchanged. Favorites are
  reachable through Menu when configured; this mode's touch page sequence ends
  at the keypad. No RF protocol changes are introduced.

The host renderer accepts `--stock-ux` for reproducible previews with synthetic
configuration. `test_remote_mock_ui` covers geometry, hit targets, free scrolling,
menu restoration, Home, keypad codes, transition endpoints and mode persistence.

Upstream research (13 December 2026): issue #463 requests Home → Activities;
PR #497 concerns input lifecycle/macros rather than reproducing the stock UI;
merged #421 provides favorites and rendering features already in the base. The
proposal is rebased onto the merged Phase 2 input lifecycle implementation.
No RF protocol changes are required by this mode.


This proposal preserves configured activity and command artwork. It contains no
household-specific activity names, icon assignments or stock image files. The
six existing UI languages have labels for the interface, menu actions and hints.
When stock wallpaper is unavailable a procedural green background is used.

The demonstration uses synthetic activities and the project's open-source theme
assets, without a device configuration, personal footage or Logitech image files.
