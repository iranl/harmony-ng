# Editing the buttons in place

Design document, version 0.3 (2026-12-26). Status: **steps 1 to 7 and 9 of section 5 are on
`main`**; the copy (step 8), the last one, is #1217. It covers two requests:
change a button where it is, on the remote itself (discussion #997), and reach the physical remotes'
buttons quickly (discussions #997 and #848). What the app and the Hub do today is always introduced by
"today"; sections 1, 4.1 and 4.2 describe them before step 1. The layout of the pages belongs to
`UI_DESIGN.md` (version 0.3); this document answers its open question on editing in place (section 19).

Version 0.2 follows montezumeflex's proposal in #997, which alexdelprete and iranl agreed to there:
two buttons on the Remote screen instead of one picker for every remote, one page for the physical
remotes, and a free grid for every key outside the arrows and volume block. Section 6 lists what is
agreed.

Version 0.3 follows montezumeflex's second proposal in #997, which alexdelprete agreed to there: the
volume keys go above the arrows, and three keys that the user can change go below them, Home, Back
and Exit by default (2.1, 2.3, 4.3).

## 1. Today

There are two editors, in two places:

- **The web remote's**, behind the pencil of the Remote screen. It replaces the remote with a list
  of about 30 rows (own buttons, then every key of the keypad). A button is moved from its menu,
  and the result shows only after Save and Done.
- **The physical remotes'**, in Settings, Remotes. Each remote has a page for its button map and
  another for its settings, and going from one remote to the other goes through the list.

Clicks counted in the app against its mock Hub at 1440 px, from the Remote tab with the activity
running. A native select counts two (open, pick), typing counts none. "Proposed" is an estimate from
the flows of sections 2 and 3.

| Task | Today | Proposed |
|---|---|---|
| Give an on-screen button another command of the same device | 7 | 4: Edit, button, command, Save |
| Move an on-screen button one place | 5 | 3 by drag, 4 without |
| Remove a key from one activity | not possible | 4: Edit, key, Remove, Save |
| Open a remote's button map on the running activity | 5 by Settings; 3 by the activity's menu, 4 with several remotes | 1, 2 for another remote |
| Give a remote's unmapped key a device command | 14 by Settings, 12 by the activity's menu | 4, and 1 more for another remote or another device |

## 2. The web remote

### 2.1 The layout

```
Wide window                                       Phone
+-----------------------------------------------+ +----------------------+
| [Watch TV] [Music] [Game]         (zz) (off)  | |  [Vol-][Mute][Vol+]  |
+--------------------+--------------------------+ |        ( ^ )         |
| [Vol-][Mute][Vol+] | Playback                 | |      ( < OK > )      |
|       ( ^ )        | [ << ][ > ][ || ][ >> ]  | |        ( v )         |
|     ( < OK > )     | Navigation               | |  [Home][Back][Exit]  |
|       ( v )        | [Menu][CH + ][CH - ][   ]| | Playback             |
| [Home][Back][Exit] | My apps                  | | [ << ][ > ][||][ >>] |
|                    | [Netflix][Kodi][   ][   ]| | Navigation           |
|                    | [Edit web remote]        | | [Menu][CH + ][CH - ] |
|                    | [Edit remotes]           | | My apps              |
+--------------------+--------------------------+ | [Netflix][Kodi]..    |
                                                  | [Edit..] [Edit..]    |
                                                  +----------------------+
```

- **The block:** volume down, mute and volume up, then the arrows with OK. It keeps its shape and its
  place, so it can be used without looking. Each of its eight keys can be given another command and
  another name.
- **The three places:** one row below the arrows, without a title, as wide as the volume keys. By
  default Home, Back and Exit, so the thumb moves less, in space that is empty today on a wide
  window. Each takes any key, as a slot of the grid does. Their number is fixed: more rows would push
  the grid down on a phone. A device's own remote shows them too.
- **Hiding the block** in an activity hides the three places too. What is in them stays saved and
  comes back with the block.
- **The grid:** every other key, one slot each, in sections. It has four columns on every window,
  so an empty slot stays where it was left. The sections stand beside the block on a wide window
  and under it on a phone. With the block hidden, they take its place.
- **Sections:** a title chosen by the user, or none. They can be added, renamed, moved and removed.
- **The default is made for the user**, on phones as well: the block, the three places, then the keys
  the activity's devices have, in the sections Playback, Navigation, Other keys, Colour keys and
  On-screen buttons. A key no device has a command for is left out of the grid. A remote
  that was already customised keeps its buttons and changed keys in it (4.3). Nothing is stored
  until the user saves a change.
- **No key twice:** Home, Back and Exit leave the default Navigation section, which keeps Menu, the
  channel keys and the page keys. A section with no key left is not made, as today.
- **A place that sends nothing is empty,** as in the grid: when no device has a command for Home, its
  place stays free and Back stays in the middle. It is not greyed out, as a key of the block is, and
  no other key takes it. With all three empty, the row is not shown. On a device that has Exit but no
  Back, the Back key sends Exit and the place of Exit is empty: today's guess by name already gives a
  command to one key only. In the editor, Home without a command still shows, to be given one.
- **More keys** keeps what is not a grid: the number pad, all device commands and the send log. The
  number pad stays one piece; a single digit can be added to the grid as a button.

### 2.2 Two buttons

Both are for admins, under the names alexdelprete proposed:

- **Edit web remote** edits the web remote in place (2.3).
- **Edit remotes** opens the page of section 3 on the running activity. It shows only when a remote
  is paired.

On tablets and desktops they are icon buttons on the row of the activity's name, with More keys
(`UI_DESIGN.md` 7.3), so they stay in view. On a phone they have an icon and a text and come after
the last section: the header has no room for them.

### 2.3 Editing

**Edit web remote** turns the remote into its own editor. Nothing moves, empty slots show a "+",
and a press selects a key instead of sending it. An edit bar takes the place of the activity bar,
so nothing is switched by accident. It has Undo, Redo, Cancel and Save, and the activity that is
edited, which can be changed.

The panel of the selected key is a column beside the remote when there is room for it, a sheet
from the bottom otherwise. It has, from top to bottom:

1. **What it sends:** the command picker of `UI_DESIGN.md` section 8 (device chips, a search
   field, the list with a check on the current command). One press picks; there is no Apply. A
   Home Assistant slider or select then asks for its value.
2. **Label**, **colour** and **hold to repeat**, as the current sheet has them.
3. **Move earlier, Move later**, and the section it is in.
4. **Try it**, which sends the command once. It is the only thing that sends while editing.
5. **Remove**, and **Back to the default** for a key whose command or name was changed.

| | Block | Three places | Grid |
|---|---|---|---|
| Command and label | yes | yes | yes |
| Colour | no | yes, as in the grid | yes; the four colour keys keep theirs |
| Place | no | any of the three, or any slot of the grid | any slot of any section, or one of the three |
| Leave out of this activity | the whole block | any key, all three too | any key |
| Add | no | in an empty place, as in the grid | in any empty slot: a key that is not shown, or any command |
| Rows and title | no | no: one row of three, no title | yes |

In the editor the three places always show, an empty one with its "+", unless the block is hidden.
Home, Back and Exit are then offered in an empty slot of the grid, as the block's own keys are.

The block itself is selected by its frame; its panel has "Show in this activity", for the
three places as well. Removing the last key of a section leaves the section, until the user removes
it too.

**Colours** are the choices of the current sheet (none, cyan, green, orange, red), drawn with the
app's blue, green, yellow and red key colours, as a tint of the key's surface, not a full fill.
With 28% of the existing `--key-*` colours over `--key`, the label keeps at least 7:1 in Dark, Light
and Signature (computed). A colour is decoration: it never says a state, and the label always stays.

### 2.4 Mouse, touch and keyboard

- **Mouse:** drag a key to another slot. On an empty slot it moves there; on another key the two
  swap places, as in 3.0. Nothing else moves. A press without movement selects. The three places
  take part as slots of the grid do, in both directions.
- **Touch:** hold a key for 300 ms, then drag. Before that, the finger scrolls the page. This does
  not conflict with hold to repeat: while editing, no press or hold on a key sends anything.
- **Without dragging, everywhere:** Move earlier, Move later and the section in the panel. This is
  the reference way; dragging is the shortcut (WCAG 2.5.7). The list of sections also has "Below the
  arrows", as long as one of the three places is empty.
- **Keyboard:** Tab reaches every key, Enter selects it and goes to its panel, Escape goes back to
  the key. Escape during a drag puts the key back. Ctrl or Cmd with Z undoes, with Shift it redoes.
  The arrow keys do not send while editing, nor when the block is hidden.
- **Screen reader:** each key's name says what it sends ("Mute, Amplifier, Mute"). A move is
  announced ("Input, My apps, place 2") and so is what an undo brought back. Focus follows the
  moved key.

### 2.5 Undo, save, leave

- **Undo and Redo** cover every change since the last save, one step each, "Back to the default"
  included. Ctrl/Cmd+Z in the label or a section's title is the editor's too, and takes back all
  that was typed there at once; only the command search keeps the browser's own. Redo is
  Ctrl/Cmd+Shift+Z, or Ctrl+Y.
- **Nothing reaches the Hub before Save.** Save writes the draft, then closes the editor on the
  remote as it now is. A refused save keeps the editor open with its changes and says why.
- **Cancel, Back or another tab** with changes asks "Discard changes?", as every form of the app.
- **Another activity** in the edit bar keeps the draft: one Save writes them all.
- The editor stays on its activity when another one starts or everything turns off meanwhile.
- **Changed elsewhere:** if the same buttons were saved from another window meanwhile, the editor
  says so and offers to reload; Save then asks before it replaces them (4.4).

## 3. The physical remotes, on one page

**Edit remotes** opens one page with everything about a remote's buttons:

```
| <  Remotes                                                       |
| [Elite]  [Companion]  [Bluetooth remote]                         |
+-----------------+------------------------------------------------+
|   drawing of    | Activity [Watch TV v]    [Copy from] [Presets] |
|   the remote    | Volume up:  Amplifier, VolumeUp                |
|   (press a key) | On-screen buttons, favourites, number pad ...  |
|                 | Settings on the remote                         |
+-----------------+------------------------------------------------+
|                                     Undo  Redo  [ Save ] [ Push ] |
```

- **One tab per paired remote**, on the activity that was open; changing tab keeps the activity. It
  opens on the first paired remote, or on the last one used. A press on a key of the drawing opens
  the same panel as in 2.3.
- **Everything the button map has today** stays: devices and Off, layers, long and double press,
  gestures, favourites, number pad, navigation keys, copy from another remote, presets.
- **Settings on the remote** (display, night hours, touch, long press times) is a section of the
  same page, which 3.0 did not have. A remote without a screen has none. On a phone, Buttons and
  Settings are two tabs under the remote's name.
- **Save** writes what changed, the map and the settings, which the Hub keeps in two files. If one
  is refused, the page keeps its changes and says which. Changing remote with unsaved changes asks
  first. Pushing to a touch remote stays a step of its own, as today.
- **The Bluetooth remote's** tab opens its own page, as its map is of another kind. Merging the two
  is not part of this design.

What the current places become:

| Today | Then |
|---|---|
| Settings, Remotes | Stays, for the receiver, pairing, updates and unpairing. Its "Button map" and "Settings" rows open the page |
| `#/settings/remotes/<slot>/buttons` and `.../buttons/<activity>` | The addresses of the page |
| `#/settings/remotes/<slot>` | Opens the page at the remote's settings |
| `#/settings/remotes/b25` | Unchanged |
| Buttons on an activity's row (`UI_DESIGN.md` 7.4) | Opens the page on that activity, in two clicks from any tab, without asking which remote first |

Back returns to where the user came from. A "Remotes" entry at the top level (#848) can still come
later, but montezumeflex, who asked for the quick way, wrote that another menu would not work.

## 4. Data

### 4.1 What the Hub stores today

| | Web remote | Physical remote |
|---|---|---|
| File | `web_remote_layouts.json`, one for all layouts | `remote_slot<N>_map.json`, one per slot |
| Routes (`API.md` 7.6) | `GET`, `POST /api/ui-remote-layout`: the whole file, stored as sent, under 256 KB | `GET /api/rf-mapping`, `POST /api/rf-mapping-save`: one slot, values checked |
| Per activity | `layouts.activity_<id>.grid`: 40 places, each empty or a button | `activities.<id>`: one entry per key name |
| A button or key | `deviceId`, `command`, `label`, `variant` (colour), `holdRepeat`, `keypadKey` | an action (command, activity, Off, sleep timer, layer), long and double press |
| Missing entry | the key follows the first paired remote that maps it, then a guess by name | the Off entry (`"-1"`), then `default`, then the only activity |
| Change event | none | `config_changed` with `remote_map` |

The physical remotes need nothing new.

### 4.2 Why the 40 places are not enough

The Hub itself takes any layout. The limits come from the format the legacy interface defined:

- **The number is fixed.** With more or fewer than 40 places, the legacy interface drops the layout
  and makes its default one.
- **Many places are taken.** 35 of the 40 belong to a key of the default layout: the block uses
  eight and Power one. Page up and Page down have none.
- **An empty place says too little.** Today it means "no command found". It cannot also mean "the
  user left this slot empty" or "the user removed this key".
- **There is no room for titles.** A place that is not a button is cleared by the legacy interface.
- **New fields beside `grid` are fragile.** The legacy interface keeps them in some cases and loses
  them in others: when it restores the Hub's layout, and when the browser holds an older copy, which
  it reads first. Its next save to the Hub then removes them.

### 4.3 The smallest addition: a record of its own

The new layout goes in the same file and through the same routes, under a new name beside the
legacy one: `web_activity_<id>`. `web_device_<id>` is reserved for a device's remote, which shows
the same block and grid by default.

This is the new field beside `grid` that alexdelprete asked for in #997, one level higher: inside
`activity_<id>` it would be lost when the legacy interface restores the Hub's layout or starts from
an older copy in the browser, and then saves (4.2).

```json
{
  "layouts": {
    "activity_1": { "grid": ["... 40 places, untouched ..."] },
    "web_activity_1": {
      "block": {
        "hidden": false,
        "keys": { "mute": { "deviceId": "3", "command": "NightMode", "label": "Night" } },
        "below": [{ "key": "home" }, { "key": "back" }, null]
      },
      "sections": [
        {
          "preset": "playback",
          "keys": [{ "key": "rewind" }, { "key": "play" }, null, { "key": "stop" }]
        },
        {
          "title": "My apps",
          "keys": [{ "deviceId": "2", "command": "Netflix", "variant": "danger" }]
        }
      ]
    }
  }
}
```

- `null` is an empty slot; four slots make a row.
- `below` is the three places below the arrows, from left to right, with the same entries as a
  section's `keys`. It is new in version 0.3.
- `{ "key": "play" }` is one of the app's keys. It has no command of its own, so it still follows
  the paired remotes' maps, then the guess by name. With a `deviceId` and a `command`, it sends
  that.
- `preset` names a section made by the app, so its title follows the language until it is renamed.
- Buttons have the fields they have today, so nothing is converted in them.

**No change on the Hub.** It stores the file as sent, and backups take it whole. `API.md` and
`openapi.yaml` describe the new record. The other clients that write this file keep what they do not
know, as long as they send back all of `layouts`.

**The two layouts are independent.** The legacy interface reads and writes only `activity_<id>`, and
sends the rest back as it was. Tried with its own code: a save from there keeps the new record
whole, with and without a legacy layout beside it. The new app never writes `activity_<id>`. So
neither can damage the other, and once an activity is saved in the new app, a change made in one
does not show in the other.

**A remote that was already customised starts from what it has.** As long as an activity has no new
record, the new app makes the block and the grid from its legacy layout, from the first time they
are shown, before any edit:

- the user's own buttons are in the On-screen buttons section, in their order, with their name,
  colour and hold to repeat;
- a key given another command or name keeps it, in the block or in the grid;
- the other keys come from the default, as they do today.

Editing starts from there, and Save writes the new record. A button whose device or command is gone
is left out, as today.

- "Back to the default" stores an empty record, `{}`: the app's default, without looking at the
  legacy layout again, which stays as it is.
- A version of the app from before this record shows the legacy layout again.

**The three places in a remote that exists already.** Nothing is written until the user saves; the
app only decides what to show:

| What is stored | The three places | The sections |
|---|---|---|
| Nothing, `{}`, or a record with neither `sections` nor `below` | Home, Back, Exit | the default, without these three |
| A legacy layout only | Home, Back, Exit, each with the command, name and colour it was given | made from the legacy layout, without these three |
| A record with `sections` but no `below`, saved before step 9 | empty, so the row is not shown | as saved, in the same slots |
| A record with `below` | as saved | as saved |

- **A saved arrangement is not touched.** Home, Back and Exit stay in the section where the user has
  them, or stay away if the user removed them. Filling the places from outside would show a key
  twice, take it from its slot, or bring back one that was removed on purpose. The user fills the
  places in the editor, or takes "Back to the default". Only the volume keys move, as the block is
  the same for everyone.
- **A button of the user's still replaces the key.** When an on-screen button of a legacy layout has
  its own name or colour and sends what Back sends, Back is left out, as today: its place is empty.
- **An older app keeps `below`.** The app of steps 5 to 7 sends back the fields it does not know in
  the block, so a save from there does not lose it; only "Back to the default" does. That app can
  still be open in a tab during the update, or come back with an older version. It does not show the
  three places, and offers Home, Back and Exit as keys that are not shown.
- **If one of the app's keys is then in a section and in `below`,** it shows in the section and its
  place is empty: the section is where it was put last. A command or name it had in `below` is not
  used, and the next save removes it. The same rule holds for a key put in the grid while the block
  was hidden. Two buttons of the user's that send the same command are not concerned.

**The arrangement does change with the update.** Buttons, names, colours and order are kept, but not
the places: every activity, customised or not, goes from today's keypad and More keys to the block
and the grid the first time it is shown, before any edit. alexdelprete, who had asked in #997 that
existing layouts look the same until they are edited, chose this in the review of #1024. Keeping
today's look until the first edit would only move the surprise to that edit, leave edited and
unedited activities looking different, and need two displays to maintain. Nothing is lost: the
legacy layout stays in its own record.

The same review asks two things of the pull request that makes the switch (step 5 of section 5):

- **The release notes** say what moved, with a picture of before and after.
- **A test** starts from a full, customised legacy layout, and checks that every button is still
  there, with its name, colour and command, in the same order.

**Room in the file.** The Hub takes and serves less than 262144 bytes (256 KB) for all layouts
together, and the new records come in addition to the legacy ones. Computed from sample records, as
compact JSON, with names of 10 to 15 characters:

| Record | Bytes |
|---|---|
| New, the default arrangement saved as it is | about 600 |
| New, the default with 2 changed block keys and 12 buttons in a titled section | about 2100 |
| New, with the three places: the default again, Home, Back and Exit moved to `below` | 10 more |
| New, full: all 36 keys changed and 20 more buttons, all sections titled | about 6400 |
| The same, on plugin commands of combined devices (three more fields per button) | about 10600 |
| Legacy, its 40 places filled | about 4800, 7800 on such devices |

The Hub runs up to 24 activities. With a full legacy layout for each, 24 ordinary new records make
about 167000 bytes in all, which fits. 24 full ones make about 270000, which does not: the limit is
then at 23 activities, or 14 on combined devices. The layouts of devices, legacy ones today and
`web_device_<id>` later, take from the same room. So the limit is far for most Hubs, but it can be
reached.

- **At the limit** the Hub answers `413` ("Mapping too large", the same check as for
  `bt_remote_map.json`) and keeps what it had. The app computes the size before it sends, keeps the
  editor open with its changes, and says that the layouts of all activities together are too large
  for the Hub, and what makes room.
- **"Back to the default" makes room**, but only that of the new record (`{}`). The legacy layout
  stays, since the new app never writes it.
- **Layouts of what was deleted stay in the file today:** deleting an activity or a device does not
  touch it. When it saves, the new app leaves out the `web_` records of activities and devices that
  no longer exist, so an activity that gets the same id later does not inherit one either.
- **Saving one layout** (4.4, item 2) would not raise the limit: it makes the request smaller, not
  the file, which the Hub also reads below 256 KB. More room needs a larger limit or one file per
  layout. Neither is needed for activities; it is to be looked at again before `web_device_<id>`.

### 4.4 Also to add

1. **A change event for the layouts:** `remote_layouts` among the files of `config_changed`
   (`API.md` 10.10). This one is a small Hub change. On a Hub without it, the app compares the
   layout it opened with the stored one right before saving.
2. **Optional, later: saving one layout.** Today a save sends every layout back, so two saves in the
   same instant can lose one. The app already reads the file just before, which leaves a very small
   window.

### 4.5 Copying between the two

As avias8 notes in #848, the two do not fully match. "Copy from" can offer both kinds, with a rule
that says what moves:

- **Copied**, when they send a device command, the 21 keys both have today, by their name in the
  button map: `VolumeUp`, `VolumeDown`, `VolumeMute`, `DirectionUp`, `DirectionDown`,
  `DirectionLeft`, `DirectionRight`, `Select`, `Back`, `Exit`, `Menu`, `Info`, `Guide`, `Play`,
  `Pause`, `Stop`, `Rewind`, `FastForward`, `Record`, `ChannelUp`, `ChannelDown`. The web remote
  has the same names with a small first letter, but `mute`, `up`, `down`, `left` and `right`.
- **Left alone on the target:** on-screen buttons and favourites, the web remote's own buttons and
  sections, long and double press, gestures, navigation keys, layers, and keys bound to something
  other than a device command. The sheet says how many keys will change and which are skipped.

Back and Exit are copied wherever they are, in the three places or in a section. Any other button in
the three places is one of the web remote's own, and is left alone.

"Copy from" is on a remote's page, where the web remote of the activity shown is one more source, and
in the web remote's editor, where the sources are the paired remotes whose map binds something. The
Bluetooth remote (B25), which has a tab on the same page, is no source. In detail:

- **What a key sends is copied,** also when the command is not set on the key itself: a remote's key
  may take it from the Off entry, a web key from the map it follows or the guess by name.
- **A key that already sends the same is not written,** so a web key that follows a remote is not
  copied back to it. The sheet counts these keys apart.
- **On the web remote,** a key keeps its place, name, colour and hold, as when another command is
  picked for it. A key it does not show is skipped: one that was removed, or one of the block or the
  three places while they are hidden.
- **On a physical remote,** only the activity shown changes. A key bound to something else than a
  device command stays, also when that comes from the Off entry, and so does a navigation key, which is
  never sent. A key that took its press from the Off entry keeps the long and double press it had there.
- **A command that is gone** is not copied, and is replaced on the target. On a combined device the
  very command is named, by its id, transport and plugin. A command is found as the Hub finds it, by
  its id first, so a renamed one is copied.
- **An activity without keys of its own keeps its number pad:** the one it had from the Off entry is
  written with its first key, by a copy or by hand, as the Hub then reads the activity's entry only.
- **The maps are read as the sheet opens.** When one cannot be read, nothing is copied either way, and
  the sheet says why: the web remote's keys follow all of them.
- **Off has no web remote,** so its page offers the other remotes only.
- **It fills the editor:** Undo in the web remote's, Revert on the remote's page, and nothing reaches
  the Hub before Save. Pushing to a touch remote stays a step of its own. From one physical remote to
  another the Hub still copies the whole map at once, as before.

Often no copy is needed: a web key without a command of its own already follows the first paired
remote that maps it. The panel says where a key's command comes from, as the current list does.

## 5. Pull requests

In order, each useful alone. Sizes are estimates, compressed, for the app with its eight languages
(about 0.08 KiB per text).

| # | Change | Size | On `main` |
|---|---|---|---|
| 1 | The web remote draws the colours already stored | +1 KiB | #1075 |
| 2 | The command picker replaces the device and command selects of both editors | +3 KiB | #1081 |
| 3 | The physical remotes on one page: tabs, the activity kept, the remote's settings; "Edit remotes" on the Remote screen | +3 KiB | #1083 |
| 4 | `config_changed` names the layouts (Hub, `API.md`); the current editor warns about a change made elsewhere | +0.5 KiB | #1080 |
| 5 | The block and the grid with its sections, made by default; reads the new record (`API.md`); the release notes and the test of 4.3 | +2 KiB | #1082 |
| 6 | "Edit web remote": select, panel, sections, empty slots, hide the block, move without dragging, undo, Save closes; the list goes away | +5 KiB | #1085 |
| 7 | Dragging, with mouse and touch | +2 KiB | #1092 |
| 8 | Copying between the web remote and a physical one | +3.6 KiB | #1217 |
| 9 | The volume keys above the arrows and the three places below them: default, record (`API.md`, `openapi.yaml`), editor, dragging; `UI_DESIGN.md` 7.3; the release notes | +0.7 KiB | #1205 |

Step 9 does not need step 8 and went first. It changes no Hub code. Its tests start from each row of
the table in 4.3 and check that no key is lost, shown twice or moved from its slot. One more has the
app's key in a section and in `below`.

The app measures 801.6 KiB of its 850 KiB budget on `main` (30d5286e4, 2026-12-26), step 9 included,
and 805.2 KiB with step 8. Each pull request states its measured size.

The legacy interface gets none of this. Tests cover each step with a mouse, with touch, with the
keyboard alone, and with axe in the light and dark themes.

## 6. Agreed

Agreed in #997 by montezumeflex and Triskae, then by alexdelprete, whose summary iranl answered with
"Agreed": the two buttons, the single page for the physical remotes, the arrows and volume block
with a free grid around it, and a place of its own for the new layout so that the legacy interface
keeps working. The larger budget they asked for first is on `main`.

Agreed by iranl in the review of #1024: a record beside the legacy one, `web_activity_<id>`, rather
than a field inside it (4.3); Save closes the editor (2.5); `remote_layouts` in `config_changed`, a
small Hub change, with the comparison before saving for older Hubs (4.4).

Agreed by alexdelprete in the same review: people keep their buttons, names, colours and order, in
the new arrangement right after the update (4.3).

Agreed in #997 after steps 1 to 7, asked by
[montezumeflex](https://github.com/Harmony-NG/harmony-ng/discussions/997#discussioncomment-20697416)
and accepted by
[alexdelprete](https://github.com/Harmony-NG/harmony-ng/discussions/997#discussioncomment-20715667):
the volume keys above the arrows, and three keys below them that the user can change, Home, Back and
Exit by default. This replaces the order inside the block that was agreed on 2026-12-22.

alexdelprete asked this document to settle two points, and confirmed its answers
[in the review of #1144](https://github.com/Harmony-NG/harmony-ng/pull/1144#issuecomment-8074071699):

- **Home, Back and Exit do not show twice:** they leave the default Navigation section (2.1).
- **A remote that was already arranged** keeps every key in its slot; its three places stay empty
  until the user fills them (4.3).

The same comment closed the two points that were open:

- **Hiding the block** hides the three places too (2.1).
- **The number of places** is fixed at three, in one row without a title (2.1).

**Phones and tablets:** montezumeflex sent
[ideas](https://github.com/Harmony-NG/harmony-ng/discussions/997#discussioncomment-20693335) on
2026-12-24, and #1130 takes them up.

The "split" remote layout has the arrows on its first page and the grid on the second. With step 9 the
volume keys, under both until then, go above both pages, and the three places are on the first page,
below the arrows.

Once agreed, `UI_DESIGN.md` 7.3, 7.4 and 7.6 and its colour rules point here, in a pull request of
their own.
