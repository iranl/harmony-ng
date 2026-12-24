# Remote screen renderer (host)

Draws the Harmony remote's screens on a computer with the firmware's own drawing code (`payload/source/remote`), and writes PNGs.

For a runnable example using sample activities and a receiver with a long command list, see [Designing for the Harmony touchscreen](../../docs/REMOTE_TOUCH_UI.md#reproduce-the-screen-review).

## Build

```sh
tools/remote_render/build.sh            # writes build/tmp/remote-render/remote_render
tools/remote_render/build.sh OUT        # writes the program to the path OUT instead
```

It needs a C compiler and nothing else. The remote's hardware calls that the drawing code can reach (RF, power, display, clock) are implemented as no-ops in `host_platform.c`; `render_state.c` sets up the state for a render.

```sh
tools/remote_render/build.sh --wasm                            # needs Emscripten; writes build/tmp/remote-render/web
tools/remote_render/build.sh --wasm android-app/public/assets  # the legacy web UI's copy (CI and release builds do this)
tools/remote_render/build.sh --wasm frontend/public/assets     # the new web UI's copy
```

`build/build_webui.py` and `build/deploy_hub.py` run the `--wasm` build themselves when `emcc` is installed, for the web UI they build: into `android-app/public/assets` by default (legacy UI) and into `frontend/public/assets` with `--ui new`.

The WebAssembly build is the same code with `remote_render_wasm.c` as its entry point: about 86 KB of WebAssembly and 18 KB of JavaScript, gzipped. It writes `remote_render.js`, `remote_render.wasm` and `web/remote_preview.js`, which loads files into the module, writes the config the way the remote stores the Hub's push, and draws into a canvas. Both web UIs import `remote_preview.js` from their assets on the remote page: the legacy UI (`android-app/src/app/app_remotes_screen.js`) keeps its HTML mock-up when the files are missing, and the new one (`frontend/src/remote/remote-renderer.js`, used by `frontend/src/views/setup/remote-buttons.js` and `frontend/src/icons/render.js`) gets no renderer and leaves its screen canvas empty. `web/index.html` is a development page, copied only into the default directory. To try it, put an uncompressed tar of a filesystem root next to the page and serve the directory:

```sh
(cd ROOT && tar --format ustar -cf ../build/tmp/remote-render/web/root.tar .)
(cd build/tmp/remote-render/web && python3 -m http.server 8765)    # open http://localhost:8765
```

The button editor passes the selected remote's text size and language to the preview along with its layout and theme. In `render(module, canvas, state)`, `state.fontSize` takes `normal`, `large` or `xlarge`. `state.language` takes the two-letter remote language code. Omitting both keeps Normal and English.

To check hit targets, text size and language in the compiled preview, use the default WebAssembly build and Node.js. The test supplies a sample configuration and a canvas stub. It runs the actual preview module offline.

```sh
tools/remote_render/build.sh --wasm
node tools/remote_render/test_preview.mjs
```

If the module was written to a different directory, pass that directory to the test as its first argument.

## Filesystem root

The renderer reads files as the remote does, under `--root`:

| Path under the root | Content |
|---|---|
| `data/remote_rf_config.json` | Activities, devices and buttons, in the format the remote stores the Hub's config push in. |
| `opt/luadraws/appscommon/asset/` | Stock Logitech assets (wallpaper, status bar, Classic icons). The project does not ship them. Copy the tree from a remote: `ssh root@192.168.2.1 '/data/busybox tar -c -C /opt/luadraws/appscommon/asset .' \| tar -x -C ROOT/opt/luadraws/appscommon/asset`. The Hub's `/api/icons/archive` has the same tree when it was built by `tools/harmony_firmware.py extract-icons`. Older Hubs have a flat archive: stock paths then fall back to the file name, and 359 file names have different images in different directories, so some icons come out wrong. |
| `data/themes/<name>/icons/<keyword>.png` | Activity icons of a theme package, one per keyword. `--icons` and `compare` take any directory of `<keyword>.png` files. |
| `data/themes/<name>/` | Theme packages (`--theme`), as `build_theme.py` writes them |

## Commands

```sh
R=build/tmp/remote-render/remote_render
$R render --root ROOT --view activities --active 10002 -o activities.png
$R render --root ROOT --view commands --active 10001 -o commands.png
$R render --root ROOT --view sync --sync 37/120 -o sync.png
$R sheet --root ROOT --icons /data/themes/dark/icons --title "Dark" -o keywords.png
$R compare --root ROOT --set "Classic=classic" --set "Dark=/data/themes/dark/icons" -o compare.png
$R render --root ROOT --theme dark --view settings -o settings-dark.png
$R rasterize --svg icon.svg --size 40 --color '#F5F5FA' -o icon.png
$R font --ttf Inter-Medium.ttf --px 12 --height 15 --baseline 12 -o main.faa
$R bench --root ROOT --view activities --layout grid --active 10002 -o last.png
```

`bench` takes the `render` options and draws 200 frames, dragging down and back over 150 px as a finger does (`BENCH_FRAMES` sets the count, at least 1), then prints the mean time per frame: a way to compare two versions of the drawing code on one machine. On a PC it is not the remote's time; an ARM build run under `qemu-arm` comes closer, and the remote's own frame timing log ([docs/REMOTE.md](../../docs/REMOTE.md)) is the real measure.

`font` converts a TTF or OTF to the `.faa` font format themes use: `--px` pixels per em, in lines `--height` pixels tall with the baseline `--baseline` pixels below the top. The built-in fonts are 15/12 (main) and 19/15 (title).

`rasterize` also takes `--pad F`: the share of the size left empty on each side (default 0).

`render` options: `--theme NAME`, `--language CODE`, `--skin ID` (the remote's skin id, such as `0x64` for the Ultimate: the capacitive keys are named and drawn as that remote prints them; unset draws the Elite), `--font-size normal|large|xlarge`, `--layout list|grid|carousel` (the home layout; the theme's when unset), `--view` (`activities`, `menu` (the status bar menu open over the activities), `hint` (the one-time key hint), `link` (the RF link panel), `charging` (the page shown after docking), `commands`, `numpad` (the running activity's number pad, the key at `--select` selected when the bottom keys drive the screen), `gestures` (the running activity's gesture screen), `devices`, `device` (the device at `--select`), `ha-groups` and `ha-areas` (the Home Assistant devices' groups by domain or by area), `ha-group` (the devices of the group at `--select`), `ha-device` (the Home Assistant device at `--select`, with sample states) and `ha-slider` (the same, its first slider held at 60 %), `ha-options` (the options of its first select), `settings` (use `--settings-page 0..11` with 2 for Display, 10 for the theme schedule and 11 for the colour picker), `pairing`, `unpair`, `not-paired`, `switching` (target activity at `--select`; the remote's own estimate), `switching-step`, `switching-failed` and `switching-ask` (the step the Hub reports, a step that failed before it, and one that waits for an answer), `power-off`, `ota` (example transfer), `sync`, the activity Help pages `help-loading`, `help-list`, `help-list-sent` and `help-list-silent` (the single fixes, `--select` 0 "Everything", 1..6 a fix; that fix sent, or without an answer), `help-no-list` (the list did not load), `help-wait`, `help-question` and `help-done`, and the Sleep Timer screen `sleep` (no timer) and `sleep-on` (28 minutes left, with the status bar icon; `--select` 0..7 a duration, 8 Cancel), which need `--active`), `--scroll PX` (the home pages or a list dragged PX pixels, as in the middle of a drag; negative towards the next page or rows), `--select N`, `--active ID`, `--icons DIR`, `--time HH:MM`, `--battery PCT`, `--usb`, `--charging`, `--no-hub`, `--link-loss PCT` (share of link reports and Hub replies lost), `--hub-silent` (link up, Hub not answering), `--scale N`.

## Themes

```sh
python3 tools/remote_render/build_theme.py                 # every theme in remote/themes, into build/tmp/remote-themes
python3 tools/remote_render/build_theme.py dark --tar frontend/public/assets/themes   # also the web UI's copies
```

Builds the theme packages the remote reads from `/data/themes/<name>/` from `remote/themes/<name>/theme.json` and `sources.json`. The sources name icons and fonts in `icon_sets.json`; the script reads them, at pinned versions, from `build/vendor/theme-sources` (never downloads; `THEME_FETCH=1` downloads a file that is not there yet, see `build/vendor/README.md`), rasterises the icons, converts the fonts and adds their licences. `build/compile_all.sh remote` builds the themes into the remote package and OTA package; `--tar` writes the copies the web UI's screen preview loads.

Options: `-o DIR` / `--out DIR` (where the packages go, default `build/tmp/remote-themes`), `--work DIR` (build directory with the host renderer and the download cache, default `build/tmp/remote-render`), `--themes DIR` (theme sources, default `remote/themes`), `--tar DIR` (also writes `<name>.tar` for each theme and the theme list `index.json` there). A run without theme names also removes packages in the output directory whose theme no longer exists.

In `sources.json`, `glyphs.controls` and `glyphs.settings` opt in to the local control and settings SVGs. The builder applies the theme's glyph color and outputs `controls/*.png` (40 px) and `settings/*.png` (20 px). The optional `display` face in the font map serves Extra large activity names.

Light also opts into `glyphs.categories` for multi-colour 28 px symbols, and `keywords.colors` for icon-specific colours. Its `glass_controls` setting applies to the controls on a flat field with `wallpaper` set to `none`.

Custom theme packages can add `"grid_style": "textured"` to `theme.json`. The remote draws
`grid/tile.png` over the current wallpaper or background in the activity grid, then composites
`grid/tile_active_overlay.png`, if present, for the running activity. Both images may use PNG
alpha. The native tile is 112 × 86 pixels. Above [Original](../../docs/ORIGINAL_INTERFACE.md)'s
footer the tiles are 112 × 82, so three whole rows fit, and the same images are scaled to that
size. A missing base image falls back to the regular grid.

| Optional field | Effect |
|---|---|
| `grid_icon_offset_y` | Moves the logo down by 0–12 pixels, default 0. The renderer reserves space for the label. |
| `grid_wide_icons` | Activity IDs whose artwork fits a wider box with its aspect ratio preserved. |
| `grid_labels` | Maps activity IDs to display labels on the textured grid. |
| `grid_uppercase` | Uppercases ASCII letters in grid labels. |
| `grid_art_outline` | Draws a dark outline around grid artwork and labels. |
| `footer_opacity` | 0–100, default 100. How solidly Original's footer is drawn in the theme's header colour. Below 100, the theme's wallpaper shows through the footer; scrolled content never does. Under a day/night schedule, the displayed theme's value applies. |
| `large_text` and `fonts_large` | Selects views (`activities`, `activity`, `devices`, `device`, or `settings`) for a theme's alternate `main` and `title` fonts. The listed views use those fonts whatever the Font Size setting; the other views use the theme's base fonts at the user's Font Size. |

Put per-ID artwork at `activities/<id>.png` or `devices/<id>.png` inside the theme. The
[Icon priority](../../docs/REMOTE_THEMES.md#icon-priority) setting decides which artwork wins
when a synced custom icon also exists. Theme packages can provide a filename-based override
in `custom/` for users who select **Theme**.

To add a colour variant, see `remote/themes/original-aurora/`. Set `palette_of` in `sources.json` to the ID of a full sibling theme, and supply only `name` and the `palette` roles that change in `theme.json` (plus an optional `wallpaper.png` of its own). The builder merges the variant manifest with the parent theme. Building both together sets `"assets"` to the parent so fonts, icons, and stock glyphs are shared instead of duplicated (while a variant's own `wallpaper.png` is preserved and preferred at runtime); the web preview fetches the shared package once. Building only the variant (for example `python3 tools/remote_render/build_theme.py original-aurora`) omits `"assets"` and bundles all fonts, icons, stock glyphs, and licences for a standalone export.

The icon sets and fonts the themes use:

| Source | Licence |
|---|---|
| [Phosphor](https://github.com/phosphor-icons/core) | MIT |
| [Tabler Icons](https://github.com/tabler/tabler-icons) | MIT |
| [Simple Icons](https://github.com/simple-icons/simple-icons) | CC0 1.0; logos remain trademarks of their owners |
| [Fluent Emoji](https://github.com/microsoft/fluentui-emoji) | MIT. Defined in `icon_sets.json` as a comparison set; no shipped theme uses it. |
| Harmony-NG theme icons (`remote/themes/icons/`) | MIT (the project's own icons) |
| [Inter](https://github.com/rsms/inter) (fonts) | SIL Open Font License 1.1 |

## Vendored files

| File | Origin | Licence |
|---|---|---|
| `nanosvg.h`, `nanosvgrast.h` | [memononen/nanosvg](https://github.com/memononen/nanosvg) `239e102` | zlib |
| `stb_image_write.h` | [nothings/stb](https://github.com/nothings/stb) `003501f` (v1.16) | Public domain / MIT |

## Synthetic Original-interface demonstration

Build the renderer and the `original` theme package, then run:

```sh
python3 tools/remote_render/demo_original.py \
  --renderer build/tmp/remote-render/remote_render \
  --theme-package build/tmp/remote-themes/original \
  --out /tmp/original-demo
```

Requires FFmpeg. The script writes a 12.7-second MP4, GIF, rendered frames and
a synthetic configuration. No personal recording, device configuration or Logitech
artwork is read. The frames use the firmware's actual screen/transition renderer;
30 fps is an illustration setting, not a measured handset frame rate.

`remote_render demo --root ROOT --theme original --active ID -o FRAME_DIRECTORY` is
the lower-level frame generator.
