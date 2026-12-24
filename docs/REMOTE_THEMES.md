# Remote themes

This guide describes how to install and personalise colour and graphic themes
for the Harmony-NG touchscreen remote. It also outlines proposed improvements
to theme selection.

Theme packages can also be installed from the Hub over the radio on Linux 6.18 remotes,
from the web app or the marketplace: see [Remote plugins](REMOTE_PLUGINS.md).

## Customisation options

Themes control the appearance of the remote. A theme package can customise the
following elements.

| Category | Options |
| --- | --- |
| Layout | List, Grid or Carousel (one activity card per screen, browsed by swiping sideways) |
| Colours | Backgrounds, tiles, borders, dividers, highlights, text and status bar |
| Images | Wallpapers, activity tile artwork and running-activity overlays |
| Icons | Activity, device, command and navigation artwork |
| Fonts | Typeface, size, colour, per-view fonts and dark outlines for labels on illustrated activity tiles |
| Labels | Uppercase or custom text for labels on illustrated activity tiles |

### Proposed theme menu

The touchscreen UI work in [PR #742](https://github.com/iranl/harmony-ng/pull/742)
adds a visual theme picker and the Aurora, Dusk and Tide colour palettes.

Building on that work, the proposed **Settings → Display** menu would provide
three theme controls.

| Control | Purpose |
| --- | --- |
| Colour themes | Choose a palette-based theme using the visual picker. |
| Graphic themes | Browse installed artwork-based themes in a scrollable list. |
| Theme schedule | Choose day and night themes from either category and set the night hours. |

### Other work in progress

The following improvements are proposed for future development.

- A choice of wallpapers within a theme.
- Mixing colours, artwork and fonts from different theme packages.
- Custom outline colours.
- Three-column activity grids.

## Selecting and personalising a theme

Open **Settings → Display** on your touchscreen remote.

- **Themes → Manual theme** — choose any installed theme.
- **Themes → Auto switch** — automatically switch between a **Day theme** and
  **Night theme**. Set **Night Starts** and **Night Ends** using the remote's
  local time.
- **Home Layout** — choose **Theme** for the theme's default, **List**, **Grid**
  or **Carousel**. Themes with activity tile artwork display it in Grid layout,
  including with Original's footer navigation.
- **Font Size** — choose **Normal**, **Large** or **X-Large** for the UI text.
- **Snap to rows** — with Original's footer and the Grid layout, makes scrolling
  come to rest with three whole rows showing. Off by default, so the grid scrolls
  freely like Original's list.
- **Themes → Icon priority** — choose **Synced** (default) or **Theme** to prefer
  matching theme artwork. See [Icon priority](#icon-priority).

For advanced customisation of theme package colours, artwork and fonts, see the
[theme authoring notes](../tools/remote_render/README.md#themes).

## Colour themes

These previews of the four colour themes use the firmware's host renderer
([tools/remote_render](../tools/remote_render/README.md)) with the same sample activities, font size and status bar. Synced custom icons
are excluded so each theme's own artwork is visible in both layouts.

The renderer built from the 950's installed firmware source matched six live
Activities captures pixel for pixel in the remote's RGB565 display format.

| Layout | Classic | Colourful | Dark | Light |
| --- | --- | --- | --- | --- |
| List | <img src="images/remote-themes/classic-list.png" alt="Classic Activities screen in List layout" width="150"> | <img src="images/remote-themes/colourful-list.png" alt="Colourful Activities screen in List layout" width="150"> | <img src="images/remote-themes/dark-list.png" alt="Dark Activities screen in List layout" width="150"> | <img src="images/remote-themes/light-list.png" alt="Light Activities screen in List layout" width="150"> |
| Grid | <img src="images/remote-themes/classic.png" alt="Classic Activities screen in Grid layout" width="150"> | <img src="images/remote-themes/colourful.png" alt="Colourful Activities screen in Grid layout" width="150"> | <img src="images/remote-themes/dark.png" alt="Dark Activities screen in Grid layout" width="150"> | <img src="images/remote-themes/light.png" alt="Light Activities screen in Grid layout" width="150"> |

Classic uses Harmony-NG's built-in dark palette and stock Logitech icons. Colourful and Dark share the same dark palette and Inter fonts, with
multicoloured and white line icons respectively. Colourful is the default on a
fresh install. Light uses a pale palette and bold dark icons. All four use List
as their default home layout.

Classic and Colourful are built in. **Dark and Light are packages** in the remote plugin catalog:
install them on the remote under Settings → Remotes → the remote → **Themes and apps**. A remote
that has a copy from an older update keeps it, and the catalog package replaces that copy. A theme
the remote does not have is not applied when it is chosen in the app: the remote keeps its theme.
A new remote still on the stock kernel cannot install packages, so it has no Dark or Light.

Harmony-NG also includes [Original](ORIGINAL_INTERFACE.md), which adds a fixed
footer, flat rows and a telephone keypad in the style of the stock remote. Its
footer keeps your Home Layout: list rows and grid tiles scroll above it, and a
day or night graphic theme keeps its tile artwork. Above the footer, grid tiles
are slightly shorter so three whole rows fit. A theme can make the footer
see-through to its wallpaper with `footer_opacity`.

## Graphic themes

Graphic themes use artwork such as custom wallpapers and activity tile images
to change the remote's appearance.

### Neon

Neon is an optional theme with a two-column grid of illustrated tiles, compact
Inter text and an amber overlay on the running activity. It comes in two packs that differ
only in wallpaper: Portable uses a flat grid and Perspective a receding grid.
The tiles, icons and fonts are the same. Both are available in the
[Neon v1.0.0 release](https://github.com/DARKFiB3R/harmony-ng/releases/tag/neon-v1.0.0).
Neon defaults to Grid. These previews use the same renderer and sample
activities as the built-in themes.

| Layout | Portable wallpaper | Perspective wallpaper |
| --- | --- | --- |
| List | <img src="images/remote-themes/neon-portable-list.png" alt="Neon Portable Activities screen in List layout" width="150"> | <img src="images/remote-themes/neon-perspective-list.png" alt="Neon Perspective Activities screen in List layout" width="150"> |
| Grid | <img src="images/remote-themes/neon-portable.png" alt="Neon Portable Activities screen in Grid layout" width="150"> | <img src="images/remote-themes/neon-perspective.png" alt="Neon Perspective Activities screen in Grid layout" width="150"> |

Neon Commands screen (earlier capture from a Harmony 950):

<img src="images/remote-themes/neon-950-commands.png" alt="Neon Commands screen captured on a Harmony 950" width="150">

Download `neon-portable.tar` or `neon-perspective.tar` from the release. With SSH
available over USB Ethernet, extract the archive under `/data/themes` using the
remote's BusyBox. See the release instructions for the USB commands. Select the
installed theme under **Manual theme**. Tile artwork and the running-activity
overlay need a Harmony-NG release that supports them. Older builds can use the
theme's wallpaper, colours, and keyword icons on standard tiles.

## Icon priority

Under **Settings → Display → Themes → Icon priority**, choose **Synced** (the
default) to keep your synced custom activity and device icons. Choose **Theme**
to use matching per-item artwork when a theme supplies it. A theme can also
supply a replacement for the synced icon's filename. When the preferred artwork
is missing, the remote uses the available artwork and its usual keyword and
stock fallbacks.

The handset saves this preference locally. It applies to the manual theme and
both scheduled themes. Selecting a priority keeps your Home Layout selection.

For theme assets and configuration, see [the renderer's theme authoring notes](../tools/remote_render/README.md#themes).

## Preview and capture screens

There are two ways to get screenshots of a theme:
- **Render a preview** without touching the remote.
- **Capture the live screen** from the remote itself.

### Render a preview

The [host renderer](../tools/remote_render/README.md) draws the remote's screens
on a computer using the firmware's own drawing code, so a preview matches what
the remote displays. It can render any installed theme, layout, font size and
screen without changing the remote's settings. The previews in this guide were
made this way.

Build it once from the repository root. It needs only a C compiler.

```sh
R=build/tmp/remote-render/remote_render
tools/remote_render/build.sh "$R"
```

The renderer reads the remote's files from a copy of its filesystem, called
`ROOT`. That copy holds your synced activities and icons, the stock Logitech
assets and the installed themes. With the remote connected over USB Ethernet,
copy them once:

```sh
mkdir -p ROOT
ssh root@192.168.2.1 '/data/busybox tar -c -C / data/remote_rf_config.json data/assets data/themes opt/luadraws/appscommon/asset' | tar -x -C ROOT
```

[Filesystem root](../tools/remote_render/README.md#filesystem-root) describes each
path. You can also add a theme package under `ROOT/data/themes/` to preview it
before installing it.

Then render any screen:

```sh
"$R" render --root ROOT --theme dark --layout grid --view activities --scale 2 -o dark-activities.png
"$R" render --root ROOT --theme dark --view commands --active ID --scale 2 -o dark-commands.png
```

Options:
- `--theme` takes the theme's folder name.
- `--layout` takes `list`, `grid` or `carousel`.
- `--font-size` takes `normal`, `large` or `xlarge`.
- `--active` takes an activity ID from `data/remote_rf_config.json`. It marks that
  activity as running, which the commands and number pad views need.
- `--scale 2` saves a 480 × 640 PNG.

[Commands](../tools/remote_render/README.md#commands) lists every view and option.

### Capture the live screen

Capture the remote's actual display to check a theme on the hardware.

Connect the touchscreen remote over USB Ethernet, select the theme, and open the
screen you want. With the display awake and SSH configured, run this from the
repository root using Python 3.13 or later:

```sh
python tools/capture_remote_fb.py --scale 2 -o theme.png
```

`--scale 2` saves a 480 × 640 PNG from the 240 × 320 framebuffer. The tool
captures the page the display last showed, so a capture still works after the
screen sleeps. If you change themes for a capture, restore your previous manual
theme and **Auto switch** preference when finished.
