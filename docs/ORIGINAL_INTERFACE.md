# Original theme

Install the Original theme package and choose **Settings → Display → Themes → Manual theme → original**.
The **original-aurora**, **original-dusk** and **original-tide** variants in the same menu use the same navigation, rows and keypad with different wallpapers and palettes.
Choose **classic** to return to standard navigation. Existing themes keep their defaults.

## Power button on the Activities screen

With footer navigation, tap the running activity’s **name** to open its controls.
Its icon now works as a power button. **If Power confirmation is off, one tap
on the icon ends the activity immediately.** Previously that tap opened the controls.

With confirmation on, the row highlights for four seconds and says "Tap again to
confirm". Tap the icon again, or press the activity's Select navigation key, to
confirm. Press Back to cancel.

## Theme options

These independent, optional strings in `theme.json` select built-in behaviour.
Missing, unknown and non-string values use the standard behaviour for that
option. No theme name is special.

| Field | Value | Effect |
| --- | --- | --- |
| `rows` | `flat` | Use separators for list rows, trailing icons on full-width commands and a light device browser. Grid tiles and confirmation prompts keep their frames. |
| `rows` | `glass` | Tint rounded cards over the background in the device list and command pages. With footer navigation, the scrolling activity list and menu also use these cards. The running activity uses the selected card colour. With footer navigation the title and page markers stay centred between the status icons. |
| `navigation` | `footer` | Reserve a fixed footer, use continuous activity scrolling, a compact header and a sliding menu, and end the swipe sequence at the last activity page. The saved Home layout still applies: list rows and grid tiles scroll continuously above the footer, and the carousel pages sideways with its card and page dots above it. |
| `footer_center` | `help` | With footer navigation, replace the gesture handle with Help. A tap runs the same repair as menu Help and can resend commands. The centre stays blank when no activity is running. |
| `keypad` | `telephone` | Display digits with letter groups and a centred zero. The two empty cells are skipped for both touch and key navigation. |

For example, add only `"rows": "flat"` to change row styling while keeping
the usual swipe sequence and all twelve keys. The manual theme determines
navigation, the centre action and keypad geometry. Day/night scheduling can change colours,
row styling and artwork without changing either control scheme. The Home
key preference is stored separately for footer and standard navigation.

The [Original manifest](../remote/themes/original/theme.json) uses flat rows, footer navigation and the telephone keypad. Its gradient is a 240 × 320 PNG included by the theme builder.
To supply your own background, put `wallpaper.png` next to `sources.json`
and set `"wallpaper": "wallpaper.png"`. Existing theme icon overrides and
configured activity artwork continue to use the normal lookup rules.

Build the package with `python3 tools/remote_render/build_theme.py original`.
To preview it, copy the built folder into `ROOT/data/themes/original`
and run the host renderer with `render --root ROOT --theme original --view activities -o activities.png`.

## Original navigation

- Activities scroll continuously, with flat rows, left-hand icons and wrapped names.
  Choosing Grid or Carousel in **Settings → Display → Home layout** keeps the footer;
  textured grid themes scheduled for day or night keep their tile artwork. Grid tiles
  above the footer are 112 × 82, so three whole rows fit, and **Settings → Display →
  Snap to rows** makes the grid come to rest on whole rows.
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
  Help and Sleep Timer use the existing implementations. Devices opens manual
  device controls. Edit in WebUI directs you to the Hub editor.
- The footer opens Devices, gestures and the menu. Configured Favorites are
  available from the menu. RF mappings and long-press handling are unchanged.

The headless UI suite exercises option defaults and combinations, day/night
switching, scrolling, footer hit targets, menu restoration, Home, keypad codes
and settings persistence. The synthetic walkthrough uses fictional activities.
