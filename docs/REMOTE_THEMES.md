# Remote themes

Open **Settings → Display → Theme → Manual theme** on the touchscreen remote to cycle
through the installed themes. Set **Auto switch** to choose a separate **Day theme**
and **Night theme**. The night window follows the remote's local time.

Under **Settings → Display → Home Layout**, choose **Theme** to use the theme's
default, or pick **List**, **Grid**, or **Carousel**. Choose **Theme** or **Grid**
to see a theme's textured activity tiles.

## Built-in themes

These previews use the remote's renderer with the same sample activities. Live
framebuffer captures are pending.

| Classic | Colourful | Dark | Light |
| --- | --- | --- | --- |
| <img src="images/remote-themes/classic.png" alt="Classic Activities screen" width="150"> | <img src="images/remote-themes/colourful.png" alt="Colourful Activities screen" width="150"> | <img src="images/remote-themes/dark.png" alt="Dark Activities screen" width="150"> | <img src="images/remote-themes/light.png" alt="Light Activities screen" width="150"> |
| Built-in palette and stock icons. | Default on a fresh install. Dark surfaces with multicoloured icons. | Dark surfaces with light line icons. | Light surfaces with dark line icons. |

## Neon

Neon is an optional theme with a two-column textured grid, compact Inter text,
and an amber overlay on the running activity. Portable uses a flat-grid wallpaper.
Perspective uses a receding grid. Both are available in the [Neon v1.0.0 release](https://github.com/DARKFiB3R/harmony-ng/releases/tag/neon-v1.0.0).

| Neon Portable preview | Neon Perspective preview | Neon Activities (earlier 950 capture) | Neon Commands (950 capture) |
| --- | --- | --- | --- |
| <img src="images/remote-themes/neon-portable.png" alt="Host preview of Neon Portable" width="150"> | <img src="images/remote-themes/neon-perspective.png" alt="Host preview of Neon Perspective" width="150"> | <img src="images/remote-themes/neon-950.png" alt="Earlier Neon Activities screen on a Harmony 950 with custom logos" width="150"> | <img src="images/remote-themes/neon-950-commands.png" alt="Neon Commands screen captured on a Harmony 950" width="150"> |

Download `neon-portable.tar` or `neon-perspective.tar` from the release. With SSH
available over USB Ethernet, extract the archive under `/data/themes` using the
remote's BusyBox. See the release instructions for the USB commands. Select the
installed theme under **Manual theme**. Textured tiles and the running-activity
overlay require a renderer with textured-grid support. Other builds can use the
theme's wallpaper, colours, and keyword icons on standard tiles.

## Icon priority

Under **Settings → Display → Theme → Icon priority**, choose **Synced** (the
default) to keep your synced custom activity and device icons. Choose **Theme**
to use matching per-item artwork when a theme supplies it. A theme can also
supply a replacement for the synced icon's filename. When the preferred artwork
is missing, the remote uses the available artwork and its usual keyword and
stock fallbacks.

The handset saves this preference locally. It applies to the manual theme and
both scheduled themes. Selecting a priority keeps your Home Layout selection.

For theme assets and configuration, see [the renderer's theme authoring notes](../tools/remote_render/README.md#themes).

## Capture a theme

Connect the touchscreen remote over USB Ethernet, select the theme, and open
**Activities**. With the display awake and SSH configured, run this from the
repository root using Python 3.13 or later.

```sh
python tools/capture_remote_fb.py --scale 2 -o theme.png
```

`--scale 2` saves a 480 × 640 PNG from the 240 × 320 framebuffer. If you change
themes for a capture, restore your previous manual theme and **Auto switch**
preference when finished.
