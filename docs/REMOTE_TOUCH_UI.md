# Designing for the Harmony touchscreen

The LCD is 240 × 320 in RGB565. Judge a screen at arm's length on its handset. On a monitor, look at the native frame and a smaller version in the bezel before zooming in to debug pixels.

| Activities | Running activity | Receiver commands | Settings |
| :---: | :---: | :---: | :---: |
| <img src="images/remote_touch_home.png" width="170" alt="Activities"> | <img src="images/remote_touch_overview.png" width="170" alt="Running activity"> | <img src="images/remote_touch_receiver.png" width="170" alt="Receiver commands"> | <img src="images/remote_touch_settings.png" width="170" alt="Settings"> |

*Host renders using the example below. Activities, the running activity and receiver use Colourful. Settings uses Light. All use Large text.*

| Aurora | Dusk | Tide | Theme schedule |
| :---: | :---: | :---: | :---: |
| <img src="images/remote_touch_aurora.png" width="170" alt="Aurora activities"> | <img src="images/remote_touch_dusk.png" width="170" alt="Dusk activities"> | <img src="images/remote_touch_tide.png" width="170" alt="Tide activities"> | <img src="images/remote_touch_colour.png" width="170" alt="Colour and automatic switching in Light"> |

The three palettes adapt colours from [@taylormadearmy’s Aurora, Dusk and Tide](https://github.com/Harmony-NG/harmony-ng/pull/670) to the Colourful layout. The header, text metrics, keys, icons and swipe behaviour are shared. Each palette uses the existing unillustrated background with a tinted status area. On the remote, open **Settings → Display → Theme → Colour**.

| Display | Colour | Remote update |
| :---: | :---: | :---: |
| <img src="images/remote_touch_display.png" width="170" alt="Six Display controls"> | <img src="images/remote_touch_picker.png" width="170" alt="Seven installed themes with Light selected"> | <img src="images/remote_touch_ota.png" width="170" alt="Remote receiving an update over RF"> |

## What should stand out

- **Activities** shows five names per list page. The icon and name form one touch target. A thin divider starts under the label. Only a pressed row, key focus, an active activity or a pending confirmation needs emphasis.
- **Active** uses green and a signal mark. With confirmation enabled, the same target turns amber and asks for the second tap or OK. A short list leaves space below the last item.
- **Devices** has its own title. Tap a device for commands. Tap the heading or swipe right to return to the previous position.
- **Running activity** shows its configured keys. Without keys, the activity name and icon sit above its equipment. The overview shows up to four devices and a count for any others. Use Devices to reach the full list of equipment.
- **Settings** uses a symbol and a short description for each group. Values align on the opposite edge from their names. The unpair prompt puts Cancel under the original button and gives it keyboard focus.

The Settings lists fit four to six rows below the back heading. Each target is at least 38 px high. Thin dividers separate related groups. In Display, light and timeout controls sit above text size, layout and theme. Power groups the wake controls together. In System, the divider separates pairing and logging from restart and reset. The two actions on a confirmation screen have a 10 px gap.

Colour, Day theme and Night theme open the same two-column picker. Each 54 px target previews the installed theme’s own background, text and accent. Moving focus or leaving the page preserves the saved choices. Picking a manual colour turns off automatic switching.

### The receiver's state

![The receiver's level, sound mode, input and signal on four pages, and the panel in other themes](images/remote_receiver_info.png)

What the device on the volume keys reports (`RF_MSG_RECEIVER_INFO`) is in the device's own row on the running activity. A page of keys, the number pad and the device's own page have a panel instead: the level over a thin meter at the left, the sound mode over the input and the signal at the right. The meter shows the volume in percent. A panel of one line has no meter, nor has a device that reports no percentage. Mute turns the level red and empties the meter. When a line is too long, the input goes first, then the signal. Render it with `--receiver "45.5/A.F.D. Multi/Dolby D+ 5.1/TV/42"`.

### What plays

![The media card and the dock with the receiver's values, on three pages, and in other themes](images/remote_now_playing.png)

While something plays, the running activity's mark and name make room for a card: the source, the title in the largest face that fits, the programme and the time in one line. The receiver's level, mode, input and signal close the card on a darker foot, and its row is then a row like the others. A page of keys and the number pad have one dock for both: the title over the programme, the level over the sound mode, and the progress along the lower rim. Pause turns the marks amber and leaves the panel as it is. Without a receiver the card and the dock have what plays alone. Render it with the `--np-*` options.

### Type and artwork

Colourful and its three palettes, Dark and Light use Inter SemiBold at 17, 20 and 23 px for short activity names at Normal, Large and Extra large. Equipment rows use smaller type. `ui_label()` tries a balanced second line where it fits, then smaller faces, then truncation. Keep a model number together where possible. The gear and RF signal sit on the left. The battery and clock sit on the right. The title stays centred on the 120 px midpoint, even when a translated link warning, timer or update symbol is present.

Light keeps the field flat. A straight highlight and a narrow lower edge give the keys depth. Check the depressed state, the brightness steps, both positions of a toggle and the contrast of category and brand marks against the pale field.

The theme builder makes 40 px list icons and 70 px activity icons. It also rasterizes the local SVGs in `remote/themes/icons/controls/` and `settings/` for themes that opt in. An explicit button icon has priority. Use exact command names and aliases for inferred symbols so that “Input Media Player” never gets the Play symbol. Older packages can omit the display font and the new symbols. Check the fallback in Classic as well.

## Motion and input

During a remote update the dial follows received bytes. The display refreshes at most ten times per second during transfer. After four seconds without a packet the dial holds its position and the screen shows a waiting message. Checking, installing and restarting have distinct symbols. The check mark appears only after installation succeeds. The remote runs the old firmware until it restarts, so this screen first appears on the next update.

The active page is an 18 × 4 px stroke. Its leading edge advances first and the trailing edge catches up as the next page settles. Both follow the current swipe position, including a reversal. The marker uses the same frame as the moving page, with no separate timer or display update. On a wallpaper the renderer preserves just four rows under the track.

| Action | Full duration | What to watch |
| --- | ---: | --- |
| Move to a page or go back | 192 ms | The adjacent page follows the finger. The indicator tracks the seam and the previous page recedes slightly. |
| Raise or lower the gesture pad | 208 ms | The pad follows the handle. Reversing a drag should not send a command. |
| Start an activity | 192 ms | When its icon is available and fully visible on a plain theme surface, it moves into the switch screen. |
| Receive the Hub result | 192 ms | A matching overview can retain the mark and its short caption. A previous activity restored after a failure must keep its own artwork. |
| Change menu visibility | 136 ms | The status strip stays in place during the fade. |
| Show a pressed control | after 100 ms still | A swipe or scroll starting on a row never lights it. A quicker tap lights it at the lift, then it fades. |
| Release a pressed control | 92 ms | The input has already been handled. A new press interrupts the fade. |

These are target times for full travel. A partial swipe settles over the remaining distance and the Hub can take longer to complete an activity. For a direct comparison, release at the same position once above and once below the navigation threshold.

`remote_transition.c` holds two 150 KiB RGB565 snapshots. A moving icon uses a temporary private RGBA copy of up to 19,600 bytes so a cache reload can safely discard the source. The main loop presents one frame per tick and can handle input between frames. Blank clears motion state. The first full wake frame follows the existing backlight policy.

Horizontal drags track the finger once the gesture is clear. The remote draws the two pages once, then moves the seam between them. A lift settles from the last visible position. Returning to the start cancels without activating a row. A row or key shows as pressed only once the finger has stayed put for 100 ms (`UI_PRESS_DELAY_MS`), so the row a swipe or scroll starts on never looks pressed. A tap that lifts sooner shows its press at the lift. On a single framebuffer page or after a failed pan, the remote paces direct copies using display refreshes or the monotonic clock. On a 72 Hz panel the paced path targets every second refresh. Check [frame timing](REMOTE.md#frame-timing) on the actual remote before drawing conclusions about smoothness.

## Reproduce the screen review

Run from the repository root with the [host renderer prerequisites](../tools/remote_render/README.md#build). This example uses temporary data and the vendored theme sources. It does not need a connected remote or Hub.

```sh
set -eu
root=$(mktemp -d)
python3 tools/remote_render/build_theme.py colourful light dark aurora dusk tide --out "$root/data/themes"
R=build/tmp/remote-render/remote_render
cat >"$root/data/remote_rf_config.json" <<'EOF'
{
  "activities": [
    {"id":"1","name":"Apple TV","icon":"apple","devs":[0,1,2]},
    {"id":"2","name":"Shield TV","icon":"shield"},
    {"id":"3","name":"DVR","icon":"watchtv"},
    {"id":"4","name":"Sonos Lounge","icon":"sonos"},
    {"id":"5","name":"DAB Radio","icon":"music"}
  ],
  "devices": [
    {"id":"1","name":"Apple TV","icon":"apple"},
    {"id":"2","name":"Denon AVR-X1800H","icon":"receiver","commands":["QuickSelect1","QuickSelect2","MultiChannelStereo","DolbySurround","InputMediaPlayer","CinemaEQ"]},
    {"id":"3","name":"Projector","icon":"projector"}
  ]
}
EOF
render() {
    out=$1
    theme=$2
    shift 2
    "$R" render --root "$root" --time 15:30 --battery 82 --theme "$theme" \
        --font-size large -o "$root/$out.png" "$@"
}
render home colourful --view activities
render overview colourful --view commands --active 1
render receiver colourful --view device --select 1
render settings light --view settings
render display light --view settings --settings-page 2
render colour light --view settings --settings-page 10
render picker light --view settings --settings-page 11
render ota light --view ota
for palette in aurora dusk tide; do
    render "$palette" "$palette" --view activities
done
printf 'Review the PNGs in %s\n' "$root"
```

Repeat with a longer label, a grid, fewer devices, Hebrew and a missing icon. A rendered frame establishes pixels only. The motion tests in `tests/test_remote_motion.c` use a controlled clock and simulated page flips. They run in `SUITE_GROUP=3 bash tests/run_mock_suite.sh` in the Linux mock environment. Group 1 includes the touch, key and wake checks. Run `python3 tests/test_build_theme_cache.py` to check package paths and theme sources.

## Hardware acceptance

1. Record handset model, firmware revision, theme, size, input settings and whether the kernel reports page flipping. Compare normal room light with a dim room.
2. Read five names, find the active activity and distinguish Activities from Devices without leaning closer. Check long equipment names, low battery, weak RF and the percent display.
3. Drag slowly, reverse, cancel, switch directions rapidly, then operate by keys alone. Test a scrolled command list, the gesture handle, a held volume key and a switch rejected by the Hub.
4. Let the screen sleep during a transition. Check motion wake, first key, docking and undocking with Clean Wake both ways. Look for a white flash, stale partial frames, missed inputs or extra commands.
5. Inspect frame pacing with warm and cold icon caches. Compare the first and later transitions and confirm the idle screen stops updating between scheduled status changes.
