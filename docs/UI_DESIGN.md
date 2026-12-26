# Harmony-NG app design

Design document, version 0.3 (2026-12-22) for roadmap phase 5 (discussion #314), open to revision
and contributions. Changes in 0.3, from the feedback in discussion #997: wide windows use their
width (6.1), the activity bar has a place and a form (6.2), row actions and tabs show without an
extra click when there is room (6.2, 7.4, 7.5), and an existing activity is saved from any step
(10.2). Windows under 840 px keep their layout, except that the activity bar is on the Remote tab
only there too.

Status: the web app (`app/ui`) is built and is the Hub's default page; the
[parity report](PARITY_REPORT.md) lists what is missing. The Android, iOS and desktop apps are open.

One design for every Harmony-NG client: the web app the Hub serves, and the same app as an
Android, iOS and desktop app. It covers identity, tokens, layout, every screen, components,
behaviour and platform notes, so that a screen can be built from this document without asking
what it should look like.

**Design based on Melodious**, [github.com/schlambos/harmony-hub-control](https://github.com/schlambos/harmony-hub-control),
the apps for the stock Harmony firmware by Matthew Gibbons. From its design system come the
direction (a phone remote first, four tabs, Material 3, sheets that do one job), the token names
and their roles, the layout sizes, the type scale, the rules for keys, flows and motion, and
wording such as "Everything's off", "What do you want to do?", "Fix it" and "More keys". The
colour values, the Light and Signature themes, the icons and the code are Harmony-NG's own. The
Melodious design is under the MIT License, Copyright (c) 2026 Matthew Gibbons (see its
`LICENSE`). The app's About (Settings, App) and the README carry the same credit.

## 1. Principles

1. **A remote first.** The app opens on what is running and how to control it. Setup is one
   tap away, never in the way.
2. **One obvious thing per screen.** One primary action, in one place, in the primary colour.
3. **Always say what is on and what a key will do.** Running activity, device state and the
   command behind every key are visible, not guessed.
4. **Never show a guess as a fact.** A state the Hub does not know is "unknown", never "off".
5. **Same app everywhere.** Phone, tablet, desktop and the wrapped apps differ in layout, not
   in structure, names or behaviour.
6. **The Hub is small.** No CDN, no web fonts, no framework runtime, nothing fetched from the
   internet to draw a screen.
7. **Live.** Screens follow the Hub's event stream. Nothing needs a reload, and nothing polls
   where an event exists.

## 2. Identity

- **Name:** Harmony-NG. "Harmony Hub", "Harmony Elite" and the other model names stay the names
  of the hardware.
- **Mark:** the existing Harmony-NG icon. One 64 px favicon and one 180 px home-screen icon,
  inlined in the page.
- **Feel:** calm, dark by default, large touch targets, little text. The remote looks like a
  keypad, not like a photo of a remote.
- **Voice:** short sentences, sentence case, no jargon where a plain word exists ("Turn off",
  not "Power off activity"). The same thing has the same name on every screen and in every
  language file.

## 3. Colour

System follows Dark or Light. Settings also lets users choose Dark, Light or Signature.
Signature is an optional dark palette with cyan actions and mint status indicators.

### 3.1 Tokens

| Token | Dark | Light | Signature | Role |
|---|---|---|---|---|
| `--canvas` | `#0a0e17` | `#f6f8fb` | `#0a1017` | page background |
| `--shell-background` | canvas | canvas | teal and navy gradients over canvas | app shell |
| `--nav` | `#0f1522` | `#eef2f7` | `#0d1822` | bottom bar, rail, top bar |
| `--card` | `#161f2e` | `#ffffff` | `#151f2b` | cards, list groups, sheets |
| `--key` | `#1c2739` | `#e9eef5` | `#202e3e` | remote keys, rockers, tiles |
| `--key-raised` | `#26344d` | `#dbe3ee` | `#2a4054` | pressed key, OK, secondary buttons |
| `--divider` | `#243045` | `#dde4ec` | `#293949` | hairlines between rows |
| `--outline` | `#64748b` | `#64748b` | `#7791a6` | field borders, focus ring outer layer |
| `--text` | `#f1f5f9` | `#0f172a` | `#f3f7fb` | titles, body |
| `--text-variant` | `#9ca3af` | `#475569` | `#a2b2c4` | subtitles, captions, inactive icons |
| `--primary` | `#f2b036` | `#a14d00` | `#5ccfe6` | main action, selected tab, links, section labels |
| `--on-primary` | `#3a2300` | `#ffffff` | `#04263a` | text on a primary fill |
| `--primary-container` | `#5c3b06` | `#fde6c2` | `#10465a` | selected segment, tonal buttons, tab pill |
| `--on-primary-container` | `#ffe7bd` | `#6b3500` | `#c8f5ff` | text on it |
| `--running` | `#2a1f0f` | `#fdf1dc` | `#123a38` | the running activity's card, info notes |
| `--live` | `#34d399` | `#047857` | `#66efbd` | running, connected, in sync |
| `--warning` | `#fde047` | `#8a6400` | same as Dark | needs attention, state unknown, dry run |
| `--error` | `#fda4af` | `#be123c` | same as Dark | failures, error text |
| `--power-container` | `#4c1420` | `#ffe4e6` | same as Dark | power and destructive buttons |
| `--on-power-container` | `#fda4af` | `#9f1239` | same as Dark | text and icon on them |
| `--inverse` / `--on-inverse` | `#e2e8f0` / `#0f172a` | `#1e293b` / `#f1f5f9` | same as Dark | snackbars |
| `--scrim` | canvas at 72 % | `#0f172a` at 32 % | same as Dark | behind sheets and dialogs: dims the page |
| `--key-red` `--key-green` `--key-yellow` `--key-blue` | `#ef4444` `#22c55e` `#eab308` `#3b82f6` | same | same as Dark | colour keys |

Contrast, computed (WCAG): body text on every surface is above 11:1 in Dark and Light; variant
text is 6.5:1 or more on canvas and cards and 4.9:1 at its lowest (on a raised key, dark);
primary as text is 7.8:1 or more in dark and 5.0:1 or more in light, on canvas, card, key and
the running card; text on primary, on primary container and on the power container is above
5.8:1; `--live`, `--warning` and `--error` as text on a card are above 5:1. `--outline` on
canvas is 4.1:1 (dark) and 4.5:1 (light), enough for borders, not used for text.

### 3.2 Rules

- **Primary** is for the one main action of a screen, the selected tab and section labels. It is
  the orange of the brand mark (`--mark-dot`), darker in Light so it reads on white.
- **Green means running, connected or in sync.** Nothing else is green.
- **Power and destructive actions use the power container**, never primary.
- **Yellow means "look at this"**: unknown state, a remote out of sync, dry-run mode.
- A key with no command stays in place, at 35% opacity, and does nothing.
- No colour outside the tokens. A new need gets a new token with values for every theme.
- State is never shown by colour alone: a dot or tint always comes with a word or an icon.

### 3.3 From today's tokens

`--bg-main` becomes `--canvas`, `--bg-card` `--card`, `--bg-btn` `--key-raised`, `--accent`
`--primary` (dark), `--primary` (`#0284c7`) is replaced by `#0369a1` as the light primary for
contrast, `--success` `--live`, `--danger` the power container pair, `--text-dim`
`--text-variant`. The glow tokens are dropped. During the move the old names stay as aliases.

## 4. Type

System font stack (Roboto on Android, San Francisco on Apple, Segoe on Windows), no shipped
fonts. A monospace stack for codes, logs and addresses.

| Use | Size / weight |
|---|---|
| Screen title | 28 / 500 |
| Remote title (running activity) | 24 / 500 |
| Card title, empty-state title | 22 / 500 |
| Sheet and dialog title | 20 / 500 |
| Row title | 16 |
| Body, buttons | 15 (buttons 500) |
| Section label | 14 / 500, primary |
| Subtitle, hint | 13 |
| Key caption, badge | 12 |
| Overline ("VOL", "CH", "RUNNING NOW") | 11 / 600, letter spacing 1 px, upper case |

Sentence case everywhere. Nothing below 12 px; body text never below 13 px. Text must survive
the user's font scale up to 200%: rows grow, nothing is clipped. Strings in German, French and
Dutch run 30% longer than English: no fixed-width labels.

## 5. Shape, spacing, depth

- **Radius:** 8 (chips, fields), 14 (keys, small cards), 20 (cards, list groups), 28 (sheets,
  dialogs), full (pills, round buttons, D-pad, OK, power).
- **Spacing:** 4 px grid, steps 4 8 12 16 24 32 48. Page gutter 16 px on phones, 24 px from
  600 px wide and 480 px high.
- **Touch targets:** 48 px minimum; remote keys 56 px or more; list rows 64 px or more. The same on
  every window size, since many wide screens are touch screens. A wide window gets compact with
  40 px buttons that keep a 48 px hit area, less spacing and fewer lines above the content, not
  with smaller targets.
- **Depth:** surfaces are told apart by tone, not shadow. One shadow level only, for sheets,
  menus and snackbars. No glows, no gradients.

## 6. Layout and navigation

### 6.1 Window sizes

| Class | Window | Navigation | Content |
|---|---|---|---|
| Compact | under 600 px, or under 480 px high | bottom bar, 80 px, four items with a pill on the selected one | one column |
| Medium | 600 to 839 px, and at least 480 px high (a tablet held upright) | rail on the left, 88 px, mark on top | one column, max 720 px |
| Expanded | 840 px and up, and at least 480 px high | rail on the left, 88 px, mark on top | list and detail side by side where it helps; the remote shows its grid of keys beside the block |

**Widths.** Up to 839 px, lists and forms are never wider than 720 px. On expanded windows the page
is up to 1200 px wide: the activity bar, lists, grids and list and detail use it. It starts near the
rail, at most 48 px after the gutter, however wide the window is: the room left over is at the end.
The remote starts at the page's left edge too, in both control layouts. Forms, wizard steps and
running text stay at 720 px, since long fields and lines are harder to read; they start at the
page's left edge, so titles keep their place from page to page. On the remotes' page the drawing of
the remote has a column of its own, and the scope, the keys and the remote's settings beside it keep
up to 720 px. The remote keypad is never wider than 440 px on any window.

Safe-area insets are respected on every edge. Landscape phones (under 480 px high) use the compact
layout with the remote scaled to the height.

### 6.2 Tabs

| Tab | Route | Holds |
|---|---|---|
| Remote | `#/remote` | the activity picker when nothing runs, the running activity's remote otherwise |
| Activities | `#/activities` | list, start and stop, the activity editor, button maps |
| Devices | `#/devices` | list, a device's own remote and commands, adding and editing devices, IR tools |
| Settings | `#/settings` | the Hub, remotes, Bluetooth, integrations, network, plugins, users, backup, system |

- Every screen has its own route (`#/devices/<id>`, `#/devices/<id>/commands`,
  `#/activities/<id>/edit`, `#/settings/remotes/<slot>`), so it can be bookmarked, linked from
  Home Assistant and restored after a reload. Old routes redirect.
- **Activity bar.** One button per activity, the running one marked, then the sleep timer and Power
  off. It is on the Remote tab only: a click in Activities, Devices or Settings is meant to open
  something to edit, not to switch what someone is watching. Those pages still show a start or a
  stop as it runs, and its failure. The bar takes the page's width, on one row: when the activities
  are many they scroll sideways, faded at the end where there is more, with a small arrow there for
  the mouse, and the running one comes in view. The sleep timer and Power off do not scroll: they
  are icon buttons at the end of the row, each with a tooltip and an accessible name, 24 px or more
  away from the activities. A running timer shows the time left beside its icon, or on medium windows
  the minutes alone under it. Power off keeps the power container colour. Compact windows have no
  bar: the remote's header (7.3) switches, sets the timer and turns off, and "Everything's off"
  (7.1) has the activities as tiles.
- **Row actions.** On expanded windows a row with room shows its actions as icon buttons, each with
  a tooltip and an accessible name. This is for the rows of Activities and Devices, which look and
  behave the same; the rows of the lists in Settings have their menu at every size.
- **Rows of Activities and Devices.** A `>` is always last on the right and opens the activity's
  editor or the device's page, as the row does. On an expanded window that is wider than high the
  row has its main action, then Move up and Move down, before the `>`. Elsewhere (a phone, a tablet
  held upright) it has the main action and the `>` only; a "Reorder" button beside the title then
  shows Move up and Move down, in place of an activity's Start. What is done with the whole activity
  or device is on its own page, where Delete is last and asks first (10.2).
- A sub-page has a top bar (back arrow, title, at most two actions and a menu) and hides the
  bottom bar on compact screens. Back returns to where the user came from.
- The Hub name, connection state and language are not in a permanent header. Under the title of
  the four tab screens, a line names the Hub and its connection in words with a dot ("Living
  room · connected"), a link to Settings, Hubs; connecting shows only after the 2 s grace period,
  and a screen with its own subtitle keeps it. Sub-pages (top bar) and the running remote show
  none. Language lives in Settings, App.
- An app that knows several Hubs has a menu to switch: the Hubs, the active one checked, and
  "Manage Hubs". Where there is a rail it is in it, under the mark, with the Hub's name; on
  compact windows it takes the place of the link on the line under the title. It asks before unsaved
  changes are lost, and a sub-page gives way to its tab's first page. With a single Hub, and in the
  page a Hub serves, there is no menu.

**Phone home screen** (Settings → App) defaults to Standard. On compact screens, Classic
opens Activities with a Devices tab alongside it. Swipe between the lists or tap a tab.
Tap an activity to start it and open its remote. The running row opens the remote again
without restarting the activity. Its separate power button turns it off.

The menu opens Settings, Hubs, the remote and the sleep timer when available. A dot on the
menu button indicates pending sync changes, with details in Settings. Edit activities and
Device tools open the full lists with a back arrow to return home. Each visit to `#/` uses
the current preference and window size. Larger windows keep Standard. The choice is local
to the app and independent of theme and control layout.

### 6.3 Where today's sections go

| Today (Setup) | New place |
|---|---|
| Activities Setup | Activities tab |
| Devices Studio, Harmony DB Search, IR Lab | Devices tab: add device, device page, tools |
| Harmony (RF) Remote, BT Remote | Settings, Remotes |
| Bluetooth Hosts, BT keyboard | Settings, Bluetooth; the keyboard is a mode of the Remote tab |
| MQTT & Home Assistant | Settings, Integrations |
| Network | Settings, Network |
| Plugins & Marketplace | Settings, Plugins; plugin device types appear in Devices, add device |
| Users & Auth | Settings, Users and access |
| Backup & Restore | Settings, Backup |
| System Admin | Settings, System |
| Hub Management | Settings, Hubs (and the first-run connect screen in the wrapped apps) |

## 7. Screens

### 7.1 Remote, nothing running

Title "Everything's off", subtitle "What do you want to do?". A grid of tiles, one per activity:
its icon tile and its name. Tapping a tile starts the activity. With no activities,
an empty state with one button, "Create an activity" (admins only).

Below it, under the label "Devices", a list of the devices of the Devices tab, so without those
set to "Hide in Devices". A row opens the device's page, also while the Hub's state is unknown.
The list shows under the empty state too.

### 7.2 Remote, starting or stopping

The activity name, "Starting..." or "Turning off...", and the step list as it runs: device,
command, state (sent, confirmed, skipped, waiting, failed). A request made meanwhile is shown
as "Next: <activity>". A failed step offers Retry, Fix, Stop.

### 7.3 Remote, running

In All device commands, a pin takes effect immediately and the list reorders on its next opening. Each client stores a flag keyed by Hub origin, device ID, and command ID. Commands without an ID use their name instead. Removing a command, device or Hub leaves its old pin key in local storage. Changing the Hub address starts a separate set of pins. Pinning sends nothing to the Hub.

Top to bottom:

1. **Header:** activity name with a chevron (opens Switch activity), the devices in one line
   with a live dot, and round buttons: Fix it, the sleep timer with the minutes left under its
   icon, Power. Under the activity bar (6.2) there is no header: the bar already names the running
   activity, switches, sets the timer and turns off, so the screen starts with the activity's name
   as a small title (20 px). At the end of its row are More keys, Edit web remote, Edit remotes,
   Restart (on a Hub with `activity_restart`) and Fix it, each a 48 px icon button with a tooltip
   and an accessible name. A name short of room, with large text, has a line of its own over them.
   On compact windows Restart is a button with its text after More keys.
2. **State strip** (when any device has a known or reported state): for each device of the
   activity that has a state source, its name and power with a dot ("TV · On"), then chips such as
   "HDMI 2", "Vol 35", "Playing". See section 9.
   On compact windows the strip is one row that scrolls sideways, by keyboard too, faded where
   there is more, and the D-pad gives back its height, so the keypad stays in view.
3. **Mode tabs:** Buttons, Keyboard (when the activity has a Bluetooth or text-capable device),
   Touchpad (apps with touch input).
4. **Keypad:** the block, then the grid, beside it on Expanded windows
   (`BUTTON_EDITING_DESIGN.md` 2.1). The block is the volume keys (down, mute, up), the D-pad ring
   with OK, and one row of three places as wide as the volume keys, without a title: Home, Back and
   Exit by default. The D-pad takes the spare height. A key of the block that nothing answers is
   inactive; a place without a command is empty, and the row is not shown when all three are. The
   grid has every other key in sections, four slots a row. A device's own remote is the same.
5. **Status line:** what the last key did, "OK → Shield · Select"; on desktop it previews the
   key under the pointer.
6. **Devices strip:** below the keypad, shortcuts to each visible device in the running activity,
   opening its device page (`/devices/<id>`).

**Which device a key sends to.** Each key of the keypad and More keys looks in this order, and
the first answer wins, key by key:

1. **Saved key:** the command saved for that key in the activity's layout, from "Edit web remote". A key the legacy remote gave another command of its own kind
   (its VOL + given to the TV) counts too.
2. **Buttons step:** what the paired Harmony remotes send for the key of the same name in this
   activity (section 7.4, editor step Buttons), read from their button maps as the Hub resolves
   them. When the remotes disagree, the first remote in slot order that sends a device command
   for that key wins. The number pad starts on the device of the number keys.
3. **Guess:** a command named like the key, on the device whose type or name suggests it (a
   receiver for the volume, a TV for the channels).

The remotes' maps are read once per remote screen. The keys show once these maps and the saved
layout were read, so that none moves under a finger. When no remote is paired or the maps cannot be
read, the keys keep the guess, with no error on screen.

**Edit web remote** (admins; on the row of the activity's name, on compact windows next to More
keys) turns the remote into its own editor, as `BUTTON_EDITING_DESIGN.md` 2.3 to 2.5 describe: a
press selects a key and sends nothing, and its panel is beside the remote from 1200 px, in a sheet
below. A key of the grid, or of the three places below the arrows, can be dragged to another slot of
either, with a finger once held for 300 ms; the panel moves it without dragging. The three places
always show there, an empty one with its "+", unless the block is hidden, which hides them too. The
panel says what the key sends and where that comes from ("changed here", "Buttons step", "found by
name"). Ctrl/Cmd+Z in the label field undoes the whole label, as one change of the remote. "Copy from", after the sections, takes the
commands of a paired remote's keys (`BUTTON_EDITING_DESIGN.md` 4.5).

A key says what it sends. It may get a label of its own. Without one, it keeps its name and icon
while it sends one of its own commands (any device's `Menu` on Menu); given another command (a
set-top box's `TVGuide` on Menu), it shows that command's name. The key's caption, its accessible
name and the "what it sends" line say the same. Reset to default gives the key its name and icon
back.

**Control layout** (Settings → App) defaults to Standard, the keypad above. The optional
Navigation + playback layout has two tabs, with the volume keys above both. Navigation shows the
D-pad with the three places below it, the other tab the grid. More keys stays in place. Tap a
tab or swipe horizontally to switch pages. Changing pages releases held keys. The app remembers
the choice locally as `remote-layout` without changing the Hub.

**More keys** (sheet; its button is on the row of the activity's name, on compact windows after the
last key): what is not in the remote's grid, the number pad, then "All device commands" and "Send
log".

**Edit remotes** (admins, with a Harmony remote paired): an icon button on the row of the activity's
name, or on compact windows a button with its text after the devices strip. It opens the remotes'
page (7.6) on the remote last edited, in the running activity. It is on "Everything's off" too, at
the end of the title's row or, on compact windows, after the devices, and opens on Off there.

**Switch activity** (sheet): the other activities, and "Turn everything off" on the power
container.

**Fix it** (sheet, on a Hub with the capability `activity_help_fix`): "Something not right?", one
card per device with the fixes that apply ("It's off", "Switch to HDMI 2"), each with the state hint
("Already on", "State unknown"), and "Resend everything that's needed" on top, for admins only
(API.md 11.5). A fix the state says is needed is filled; one it says is not needed is dimmed, still
usable; an unknown state is no problem to point at. The sheet stays open after a fix, says what the
Hub answered, and reads the list again when a device's power or input changes or the Hub has sent
its commands. A power key left out of a resend, because it is a toggle and the state is unknown, is
sent with that device's "It's off".

**Power** turns the activity off at once, without a confirmation, as the remote's Off key does.

### 7.4 Activities

- Title with a connection dot, a round "+" button.
- The running activity as a card on `--running`: overline "Running now", icon, name, devices,
  buttons "Open remote" (primary) and "Turn off" (power container), small actions for buttons
  and edit.
- "Start something else": one row per activity with icon tile, name, devices or a warning ("No
  buttons set up"), a round start button, or "Turn off" while it runs, and the row's `>` (6.2).
  For admins a click on the row opens the editor, as a click on a device's row opens its page;
  only the start button starts the activity. This is the Activities tab: on the Classic home of a
  phone a tap on the row starts the activity. On large windows the row also has the remote's
  buttons (the page of the paired remote's keys), Move up and Move down. "Power Off" has the same
  row, whose `>` opens its steps.
- **Editor** (six steps, section 10.2): Name and icon, Devices and roles, Inputs, Buttons,
  Steps, Review. Buttons picks the device of each control role (volume, navigation, playback,
  channels, numbers) for the paired Harmony remotes; the web remote's keypad follows the same
  choice, under a key changed in "Edit web remote" (section 7.3). Steps, which can
  be left empty, is the full sequence editor of the turn-on and turn-off steps: steps with
  device, command, completion rule (sent, confirmed, verified, timed) and what to do on
  failure, plus the dry run preview. It says when a step turns a device on or off itself,
  since the Hub then leaves out that device's own power steps and, on a start, its warm-up
  time. Review is an overview: each of its lines leads to its step. On every step of a stored
  activity the menu of the top bar has Duplicate, Button map (the remote's buttons) and Delete,
  which asks first.
- **Rules of a step** (Hubs with the capability `fsm`): the last line of a command step, folded,
  reads "When it is done, and if it fails", or what was chosen ("Waits for confirmation · Stops
  if it fails"). Unfolded it has two choices. "The step is done": once the command is sent (the
  default), once the device confirms it, offered only for a command something confirms, or once
  the device's state shows it, offered only for a device with a state source (7.5). A line says
  what is missing for the last two. A step that waits for the state has two more fields: what
  the state shows (on, off, the Bluetooth link, or an input of the device when its source
  reports them), which starts with what the command leads to, and for how many seconds at most.
  "If it fails": go on with the next step (the default), send it once more, offered only for a
  command the Hub would send again, or stop there. A hint says what the choice does, and that a
  refusal that comes late is noticed only by a step that waits for the confirmation or the
  state. A command changed to one that nothing confirms puts the first choice back to its
  default. A stored value that is not offered (`ask`, until the app can show its question, or a
  retry that would do nothing) stays and is shown; `timed` shows as the default. A stored wait
  that nothing ends, or for a state the device cannot show, shows as an error, in the folded
  line too, and as a warning of the review step. A device's own turn-on and turn-off steps have
  the same line, and the transition preview shows the rules under each step.
- **Condition step** (Hubs with the capability `step_conditions`, activity sequences only): "Add a
  condition" below the list adds one, first with "was this device on when the switch began?" for a
  device whose state the Hub knows. Its card has, from top to bottom: the state (device, "Is" or "Is
  not", the state, and "When the switch began" or "Now, at this step", the latter with how long to
  wait for a known state); "Check one more state", up to eight, with "All of these are true" or "One
  of these is true" above them; "If the state is not known", which has no default: it reads "Choose
  what to do" until the user has chosen, and stops the save; and the two lists "Then" and
  "Otherwise", each indented behind a line and edited like the sequence itself. Their steps are
  numbered within the step ("Step 3.1"). They have no Switched point, no further condition and no
  command that turns a device on or off, since the Hub does that itself whichever list runs. The
  states offered are those the device can show: its inputs only with a source that reports them, the
  Bluetooth link only with a Bluetooth host. A line under the state says when the Hub never knows it
  (also a warning in Review), when it goes by the commands it sent (`assumed`), or that the Hub does
  not know the state after it closed the Bluetooth link itself. A condition with groups in groups
  shows as one line of text and is kept; its lists can be edited, and so can an `If` step that came
  in a branch. The Inputs step proposes no input for a device that has one under a condition: there
  and in Review it reads "Only under a condition". A sequence with a condition cannot be tested
  live, and the transition preview shows a condition as one line. An older Hub, or one whose
  capabilities are not read yet, shows the step as a line that can be moved and deleted.
- **Buttons editor:** three tabs, On-screen (ordered list, add, reorder), Hard keys (list by
  group, each row "key → device · command", with a hold action where supported), Gestures
  (where the remote supports them). Per-remote differences are shown per row ("Elite differs").

### 7.5 Devices

- Title, round "+", a search field over devices and commands.
- One list group; each row: icon tile, name, "model · N commands", and a badge for how it is
  controlled: IR, Bluetooth, Network, Plugin, Home Assistant, then the row's Move up and Move
  down where they show and its `>` (6.2). A device set to "Hide on the
  remote" has one more pill, an eye-slash icon with "Hidden on remote". When the device has a
  known state the subtitle starts with it ("On · HDMI 1"). Devices set to "Hide in Devices" are
  left out of the list and the search. A last row, "Hidden devices (N)", opens them on a sub-page
  (`/devices/hidden`) of the same rows; it is there only when at least one is hidden, also under
  the message that all are, and under the one that a search finds nothing.
- **Device page:** top bar with name, settings and power; a Device field to open another device
  on the same tab, with a line under it saying how the device is controlled, its maker and its
  model; state strip; tabs "Remote" (default, the same keypad, sending straight to the device,
  outside any activity), "Controls" (`/devices/<id>/controls`, shown for devices with infrared
  commands, grouping IR controls into adaptive sections) and "Commands (N)" (searchable list,
  tap to send, menu per command: rename, edit code, class, delete). On expanded windows the Device
  field and the tabs are on one row, and the settings are a "Device settings" button at the end of
  the line under it instead of an icon in the top bar. Actions: Learn a command, Import codes, Send
  all.
- **Add device** (sheet with choices): Infrared (search the database, learn, paste or import
  a file), Bluetooth (pair the Hub as keyboard and remote), a plugin type (fields from the
  plugin's manifest), Home Assistant (when the integration offers devices). A device created
  without commands (infrared, HTTP, TCP, and a Combined device, a template or a plugin that
  brings none) has a last step, "Commands" (10.2); the others open on their page.
- **A device without commands** says so on its Remote and Commands tabs, with "Add command" for
  administrators; a Bluetooth one keeps its keyboard and touchpad on the Remote tab.
- **Add commands** (`/devices/<id>/commands/add/<transport>`, and `/<view>` for one of the infrared
  creators: `learn`, `paste`, `archive`, `community`): it stays open from one command to the next,
  and a "Done" bar at the bottom leaves it.
- **Device settings:** power (discrete, toggle, none; always on), warm-up times, inputs, state
  source, key repeat. A list page with a Save bar (section 10.2).
- **Tools:** IR lab (send and compare codes), Send all (walk a command list with a gap, stop
  any time), capture monitor.

### 7.6 Settings

A list of groups; each row has an icon tile, a title, one line of status and a chevron.

| Row | Status line | Page |
|---|---|---|
| Hub | name, version, RAM class, "connected" | name, time zone, front light (colour, blink, off at night), the installed version with what the Hub offers (a link to Updates), dry-run switch, restart |
| Updates | "3 updates available" | every update in order, one line each (current version, available version, state): the Hub, then each remote's RF update, then the plugins; Update all; the Hub's channel and development builds, the GitHub token, the update source and the daily check, the versions; a link to the revert to the stock firmware (System). See 10.2, Updates in order |
| Remotes | "Harmony Elite · 87% · in sync" | one card per slot: model, battery and charging, voltage, firmware, last seen, sync state, an update offered (a link to Updates) and how the last one ended; actions Wake, Sleep, Sync now, Unpair; pairing window; the remotes' page |
| Bluetooth | "2 hosts connected" | hosts with state, connect, disconnect, pair, forget; default host |
| Integrations | "MQTT connected · Home Assistant" | MQTT broker and discovery; Logitech-compatible mode; API tokens for integrations |
| Network | "Wi-Fi · 192.168.1.20" | Wi-Fi, Ethernet, discovery (mDNS) |
| Plugins | "3 installed" | Installed, Marketplace (an update is a link to Updates), Repositories |
| Users and access | "Sign-in required" | users, roles, tokens, sign-in on or off |
| Backup | "Last backup 3 days ago" | download, restore, rolling backups |
| System | "Uptime 4 d · 2 MB free" | status, storage, services, logs, reboot |
| Hubs | "Living room" | known Hubs, discover, switch (wrapped apps and multi-Hub users) |
| App | theme, language | theme (system, dark, light, Signature, then the Hub's app theme plugins, docs/PLUGINS.md), language, phone home screen, control layout, about (version, licences, support, legacy web UI); haptics once the native shell offers them |

**The remotes' page** ("Edit remotes", `#/settings/remotes/<slot>/buttons/<activity>`): one tab per
paired remote, the Bluetooth remote's included, which keeps the activity. Under it, the drawing of
the remote with its keys, then its settings (brightness, timeout, night window, theme, language,
standby), with one Save bar for both. Below 840 px keys and settings are two tabs.
`#/settings/remotes/<slot>` opens the page on the settings. Another remote or another page asks
about unsaved changes; Back leaves the remotes, whatever tabs were opened. "Copy from" takes another
slot's map, settings or both, which the Hub copies at once, or the keys of the activity's web remote,
which fill the page until Save (`BUTTON_EDITING_DESIGN.md` 4.5).

### 7.7 First run and sign-in

- **Web, served by the Hub:** no connect screen. If sign-in is required, a sign-in card on the
  canvas (user, password, "Sign in"); a wrong password is an inline error, not a dialog.
- **Wrapped apps:** a connect screen: Hubs found on the network as cards, "Enter address"
  below. The chosen Hub is remembered. The sign-in card links to the Hubs page, which opens
  without a sign-in, so that another Hub can be chosen.
- **Empty Hub:** the Remote tab offers "Add your first device", then "Create an activity".

## 8. Components

| Component | Description |
|---|---|
| Screen title | 28 px, optional subtitle with a status dot, optional round action on the right |
| Section label | 14 px, primary, above a list group |
| List group and row | card with 20 px radius; rows 64 px or more with hairlines; leading icon tile, title, subtitle, trailing value, chevron, switch or menu |
| Icon tile | 40 px rounded square on `--key`, one outline icon; tinted `--primary-container` for the running item |
| Status dot | 8 px: live (green), attention (amber), off or unknown (variant); always next to a word |
| Badge | 12 px label in a small pill: IR, Bluetooth, Network, Plugin, Home Assistant; "Admin" on admin-only rows |
| Chip | 32 px pill; state chips (read only) and filter chips (pressed state) |
| Buttons | filled (primary), tonal (primary container), outlined, text, all pills 40 to 52 px high; round icon button 48 px; power button on the power container |
| Segmented tabs | pill track on `--key`, selected segment on `--primary-container` |
| Field | label above, 8 px radius, outline border, hint or error below; password fields have a show toggle |
| Switch row | a row whose trailing control is a switch; the whole row toggles |
| Radio rows | one choice among rows in a group |
| Stepper | minus and plus around a number that can also be typed (delays, repeats) |
| Sheet | rises from the bottom with a handle on compact; a centred card (max 560 px) from 840 px; closes on scrim tap, Escape, or when its one job is done |
| Dialog | only to confirm something destructive or to ask a question the flow cannot continue without; the safe choice has focus |
| Menu | dropped from its "more" button; arrow keys move, Escape closes |
| Snackbar | inverse surface at the bottom; 4 s for information, 8 s with an action for errors |
| Banner | full-width strip under the top bar for a standing condition: dry run on, Hub unreachable, update ready |
| Progress | thin indeterminate bar under the top bar for saves; a stepped meter for runs with known length (update, Send all, RF update) |
| Empty state | icon, one sentence, one button (none on a sub-page when Back in the top bar is the way out) |
| Remote keys | key, icon key, captioned key, D-pad ring and OK, rocker, colour key, number key |
| Step list | rows with device, command and a state glyph, used by start, stop, repair and the dry run |
| Command picker | sheet with device chips on top, a search field, the command list with a check on the current one; closes on pick |
| Icon picker | search field and category chips over the icon tiles: the app's own icons first, then the Hub's and the stock set, in batches; a custom icon is added from an address or a file and deleted from its tile |

## 9. Showing state

- **Activity:** off, starting, running, stopping, failed, plus the queued request. Driven by
  the `activity_state` and `activity_progress` events.
- **Device:** on, off, unknown; input; and, where reported, volume, mute, playing, app. Shown
  as the state strip on the remote and device page, and as the first words of the subtitle in
  lists. A device with no state source shows no state at all; a device whose source went silent
  shows "State unknown" in amber. "Off" appears only when a source says off. A Home
  Assistant device of the group `cover` has no power: with a position it shows "Closed", or
  "Open" and how far ("Open · 37%").
- **Hub connection:** a dot by the title: connected (green), connecting (amber, after 2 s),
  unreachable (a banner with Retry; controls stay visible but disabled).
- **Remote control (hardware):** battery percent and charging, in sync or "update pending",
  last seen; asleep is normal, not an error.
- **Bluetooth host:** connected, connecting, not connected, pairing.
- **MQTT, plugins:** one status word each in their Settings row.
- **Updates:** how many wait, in the Updates row; the plugins count once the Updates screen has
  read their catalog, which the Hub downloads from the internet (16).
- Everything above updates from the event stream while the screen is open.

## 10. Behaviour

### 10.1 Keys

- A key fires when the finger lifts; sliding off cancels.
- A key with a hold action fires that action after 500 ms instead and shows a small dot.
- Volume, channel and D-pad repeat while held: a press shorter than 400 ms is one tap on lift,
  as any key; held longer, the app sends press, then a hold every 180 ms so the Hub repeats
  natively, then release on lift or slide-off. A click stays one request, as in the legacy
  remote, so network latency cannot stretch it: a Bluetooth key is down from its press to its
  release, and an infrared code repeats until the release arrives.
- Toggles (power, mute, play/pause) fire once however long they are held.
- Feedback: the key brightens, the device vibrates briefly where it can, the status line shows
  what was sent. A failed send is a snackbar.
- Keyboard users: every key is a button with a name; arrow keys, Enter, Backspace and Escape
  map to D-pad, OK and Back when the keypad has focus. PageUp and PageDown map to Page up and Page down
  when bound, otherwise they scroll normally. Media keys map to transport.

### 10.2 Flows

**Wizard** (new activity, new device, pairing):
- top bar with close, the flow's title and "Step n of m"; a segmented progress bar under it,
  one segment per step; a filled step can be reopened from its segment;
- each step opens with one question (26 px) and one line of help;
- choices are cards (one tap), chips (short options) or a sheet (long lists);
- a bottom bar with Back and a Next that says where it goes ("Next: inputs") and, on the last
  step, what it does ("Save activity");
- sensible defaults are filled in and shown as such ("We filled these in from the devices you
  picked. 29 of 36 set."), with an undo;
- a flow that edits something that exists has "Save changes" beside Back and Next on every step,
  enabled once something changed. When a step has a problem, it opens that step, scrolls to
  the field to change with the focus on it, and says what is wrong instead of saving. When the
  changes brought a new warning, it opens Review, which shows it, before saving. Under 840 px, the
  labels are only "Next" and "Save";
- closing asks "Discard changes?" only when something changed; the flow closes only after the
  Hub accepted the save;
- a new device without commands goes on to step 4, "Commands", once the Hub has created it at the
  end of Icon (or Setup). The step has its own address (`/devices/new/<type or template>/commands/<id>`),
  so a reload stays on it, and its own title ("Add to <device>"); the earlier steps cannot be
  reopened. Opened for a device that has commands, it goes to the Commands tab. Its cards open the
  add screen of 7.5: learn from the remote, search the databases, paste a code, or each other
  transport's form.
  "Later" opens the Commands tab. Either way that tab takes the wizard's place, so Back never
  returns to it.

**Settings page** (a device's settings, MQTT, remote settings):
- section labels over list groups; a Save bar fixed at the bottom, disabled until something
  changed, showing the first problem above the button;
- leaving with unsaved changes asks; leaving while they are being saved waits for the Hub
  without asking, then goes on, or asks if they are still unsaved (the save failed, or the
  form changed meanwhile); switches that act at once (a toggle that needs no other field) save
  at once and say so in a snackbar.

**Saves:** the Hub is the only source of truth. A save shows progress, then re-reads what the
Hub stored; a refused save keeps the user's input and shows the Hub's message. If the
configuration changed elsewhere meanwhile, the app says so and offers to reload, never
overwrites silently.

**Destructive actions** (delete, unpair, restore, factory reset, reboot) confirm in a dialog
that names the thing ("Delete TV Living?") and what else it affects ("Used by 2 activities").
Ordinary sends never confirm.

**Long operations** (update, RF update of a remote, backup restore) show a stepped meter, can
be left and returned to, and say plainly when the room will be interrupted.

**Updates in order** (Settings, Updates): a remote's RF update is the firmware of the Hub's own
version, and plugins are built for it, so the Hub comes first.
- While the Hub has an update or a repair to install, the remotes and the plugins are listed but
  wait, with one sentence that says why; another major version, which installs with the release
  bundle, holds nothing back.
- Every other place shows a status line and links to the screen, with no update button of its
  own: the Hub page, each remote's card, the plugin cards of the Marketplace, the update banner
  and the "Update the Hub" of the driver packages.
- Each line has its own Update while nothing else runs; Update all asks once, then runs the
  ready lines in order with the progress of each and "Stop after this step", and stops at the
  first failure, which says what to do ("Carry on" resumes).
- The Hub's update blocks the app as before; after its restart the app reloads (the Hub serves
  the new app) and carries on with the rest.
- When the Hub went back from an update by itself (docs/API.md 2.1, `update_rolled_back`), the
  screen says so on top, with the reason in plain words and what was lost (nothing for `files`:
  the new version never ran). That version is not offered as new: Update all leaves it out, nothing
  waits for it, and its line has Retry. The banner tells it once, until it is hidden.
- A remote that is asleep or out of range, below 40% battery, or that needs USB first, says so;
  one known not to be ready before the start is skipped with its reason, not counted as a failure.
  A plugin built for another platform is offered again as "Rebuild", from the same release.
- Every line ends on an explicit state: "Up to date in 4.0.1 · 10:42" with the time, or the
  failure and what to do. A remote's update is done once it reports its new version (it is no
  longer offered the update), and stopped when the transfer ended with the update still offered;
  the chunk counters are never read, as the Hub's count can stay under the total of an update
  that succeeded. After the transfer the line says to wait for the remote's restart.

### 10.3 Errors

- An error says what happened and what to do, in the user's language, with the Hub's own
  message available under "Details".
- No `alert()`, no raw JSON, no error that disappears before it can be read.
- Signed out or token expired: the sign-in card, then back to the same screen.
- A role that cannot do something does not see the control, or sees it disabled with "Admin
  only".

## 11. Motion

- Easing: `cubic-bezier(0.2, 0, 0, 1)` for most changes; `cubic-bezier(0.05, 0.7, 0.1, 1)`
  for sheets and screen changes.
- Durations: 150 ms (press, fade), 250 ms (sheet, menu), 400 ms (screen change on large
  windows).
- Only transform, opacity and colour are animated. Screens fade up by 6 px, sheets rise, large
  dialogs scale from 96%.
- With "reduce motion" set, all of it is off.

## 12. Accessibility

- Contrast as in 3.1; focus is always visible (a two-layer ring: canvas, then primary), but
  for a screen's title, which takes it for screen readers when the screen opens and has no ring.
- Every control is a real button, link or input with a name; icons alone have labels; state
  chips are read as text.
- Sheets and dialogs trap focus and return it on close; Escape closes them.
- When the control that has the focus goes with its screen (an activity starts, the Hub is lost, a
  wizard moves on), the new heading takes the focus.
- A label that several buttons of a page share is read with what it acts on: "Forget HomeNet",
  "Less: Warm-up time (ms)".
- A change nobody pointed at is announced once, politely: an activity that starts, runs or is off
  (not each of its steps), the Hub that is back, a stepper's new value, what keeps Save off.
- Lists and the keypad are fully usable by keyboard and by a screen reader; the keypad is one
  group with named keys.
- Nothing depends on colour alone, hover alone, or a gesture with no button alternative.
- Touch targets as in section 5; text scales as in section 4.

## 13. Languages

- Eight languages today (English, German, Spanish, French, Italian, Dutch, Norwegian Bokmål and
  Nynorsk); every string goes through the language files, including this design's new ones. No
  text in images.
- One term list for the whole app (Activity, Device, Command, Input, Remote, Hub, Turn off,
  Fix it), translated once and reused. Command names (`PowerOn`, `InputHdmi2`) are data, shown
  as they are.
- Layouts tolerate strings 30% longer and plural forms; numbers, dates and times follow the
  language.
- Language follows the browser or system, with an override in Settings, App.

## 14. Icons

Phosphor (MIT), at the version the remote themes pin (`@phosphor-icons/core` 2.1.1, discussion
#433): regular in rows, bars and buttons, fill for the selected tab, inlined as SVG paths
(`app/ui/src/lib/icons`). An icon Phosphor lacks, such as the remote control, is drawn for the
app on the same grid (256 units, 16-unit stroke). 24 px in rows and bars, 20 px in buttons. No emoji as icons: they differ
per platform and cannot be themed. Activity and device icons come from the existing icon
picker, drawn in the same tile.

## 15. Platforms

One app, built once: a Svelte 5 web app. The Hub serves it to any browser, and Tauri 2 wraps the
same build as the desktop app (Windows, macOS, Linux) and the phone apps (Android, iOS). Code that
talks to devices outside the web page (Hub discovery, USB, SSH, firmware, backups, deploy,
rooting) is one Rust library inside the Tauri app; the same library also builds a command-line
tool. The desktop app needs no external scripts or tools.

| Platform | Form | Adds |
|---|---|---|
| Web | served by the Hub, any browser | nothing to install; "Add to home screen" icon (also the way to use it on iOS without an app) |
| Android | the app in Tauri | Hub discovery, haptics, hardware volume keys as VOL, and by priority: Quick Settings tile (Turn off), home-screen widget (activities), notification and lock-screen remote, deep links (`harmonyng://activity/<id>`); each extra is a small native plugin |
| iOS | the app in Tauri | Hub discovery, haptics; built when the project has an Apple developer account |
| Desktop (Windows, macOS, Linux) | the app in Tauri | Hub discovery, menu-bar or tray item with the activities and Turn off, global media keys, and the Hub and remote tools: rooting over USB, firmware, Wi-Fi over USB, backup and restore, deploy and update, the Linux 6.18 install, the stock config import |
| Physical remotes | their own on-device interface (`REMOTE.md`) | shares names, icons, activity order and state words with the apps; not otherwise covered here |

A feature exists in the web app first unless the platform makes it impossible there; a wrapped
app never has a different way of doing the same thing. The device tools are the exception: they
need USB or SSH and exist only in the desktop app.

## 16. Budget

- Everything the web app needs is on the Hub: one page, its scripts and stylesheets,
  icons inline. Targets, compressed and checked on every change: under 250 KiB for the first
  load (the page, what it loads and one language), under 850 KiB for the whole app with
  every translation, which the Hub stores gzipped on its flash.
- A visit loads one language, asked for once the app's script runs: one more round trip before
  the first screen, in English too, for a smaller first load in every language.
- Views load on demand; the Remote tab is usable before the Settings code is loaded.
- No request to any host other than the Hub while drawing a screen. Features that need the
  internet (code database search, plugin marketplace) say so and fetch only when used.
- The app works with the Hub at 100 ms round trip and on a phone from 2018.

## 17. Moving from today's apps

1. A new app (Svelte 5, Tauri 2), built by CI from the start and served by the Hub on request;
   tokens and base components (section 3 to 5, 8); icons instead of emoji. `frontend/` gets no
   more changes from here.
2. Navigation: four tabs, routes, sub-page top bar; today's sections moved as in 6.3 without
   changing what they do.
3. Remote tab (7.1 to 7.3) with the state strip, More keys, Switch activity, Fix it.
4. Activities tab and the six-step editor; buttons editor.
5. Devices tab: list with badges, device page, add device, device settings, tools.
6. Settings pages, one by one, to the list and Save-bar pattern; Remotes first.
7. Light theme, accessibility pass, language pass.
8. Apps: connect screen, then the platform extras of section 15; the device tools move from the
   Python scripts into the Rust library one at a time, each tested on a Hub and a remote before
   its script is retired.

The new app is the Hub's default web UI: `/` is redirected to `/app/`. The legacy web UI stays
at `/index.html` (and at `/` on a Hub without the app) until the new app has every function it
has, then it and `frontend/` are retired.

## 18. Do and don't

**Do**
- open on what is running, with Turn off one tap away;
- show the command behind every key and the state behind every device;
- keep every function reachable from the four tabs in three taps or fewer;
- write new strings in all eight languages in the same change.

**Don't**
- add a colour, radius or type size outside the tokens;
- use primary for power or delete, or green for anything but running and connected;
- confirm ordinary sends, or fail to confirm destructive ones;
- show "Off" for a device the Hub knows nothing about;
- load anything from the internet to draw a screen.

## 19. Open questions

- Whether the light theme is wanted in the first release or after step 6.
- Editing the on-screen buttons in place, with drag and drop, and choosing which keys an activity
  shows (#997). It needs a design of its own that also works by touch and by keyboard, together
  with one place to edit the web remote and the physical remotes (#848).
- Signing: Windows (SignPath Foundation offers free signing to open-source projects), macOS and
  iOS (Apple developer account). Until then macOS builds are unsigned and documented.
- Proposed in #314 (2026-11-30): a new app rather than `frontend/` or the legacy UI; Svelte 5;
  Tauri 2 for desktop and phones; the device tools in a Rust library inside the app.
