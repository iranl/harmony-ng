# Editing the buttons in place

Design document, version 0.2 (2026-12-22). Status: **proposal, nothing here is built**. It covers
two requests: change a button where it is, on the remote itself (discussion #997), and reach the
physical remotes' buttons quickly (discussions #997 and #848). What the app and the Hub do today is
always introduced by "today". The layout of the pages belongs to `UI_DESIGN.md`, whose version 0.3
is proposed in #1023; this document answers its open question on editing in place.

Version 0.2 follows montezumeflex's proposal in #997 and the answers to it: two buttons on the
Remote screen instead of one picker for every remote, one page for the physical remotes, and a free
grid for every key outside the arrows and volume block.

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
| [Watch TV] [Music] [Game]         (zz) (off)  | |        ( ^ )         |
+--------------------+--------------------------+ |      ( < OK > )      |
|       ( ^ )        | Playback                 | |        ( v )         |
|     ( < OK > )     | [ << ][ > ][ || ][ >> ]  | |  [Vol-][Mute][Vol+]  |
|       ( v )        | Navigation               | | Playback             |
| [Vol-][Mute][Vol+] | [Back][Home][Exit][Menu] | | [ << ][ > ][||][ >>] |
|                    | [CH + ][CH - ][    ][   ]| | Navigation           |
|                    | My apps                  | | [Back][Home][Exit].. |
|                    | [Netflix][Kodi][   ][   ]| | My apps              |
|                    | [Edit this remote] [Edit | | [Netflix][Kodi]..    |
|                    |  physical remotes]       | | [Edit..] [Edit..]    |
+--------------------+--------------------------+ +----------------------+
```

- **The block:** the arrows with OK, then volume down, mute, volume up. It keeps its shape and its
  place, so it can be used without looking. Each of its eight keys can be given another command and
  another name. The whole block can be hidden in an activity.
- **The grid:** every other key, one slot each, in sections. It has four columns on every window,
  so an empty slot stays where it was left. The sections stand beside the block on a wide window
  and under it on a phone. With the block hidden, they take its place.
- **Sections:** a title chosen by the user, or none. They can be added, renamed, moved and removed.
- **The default is made for the user**, on phones as well: the block, then the keys the activity's
  devices have, in the sections Playback, Navigation, Other keys, Colour keys and On-screen
  buttons. A key no device has a command for is left out, where today it is greyed out. A remote
  that was already customised keeps its buttons and changed keys in it (4.3). Nothing is stored
  until the user saves a change.
- **More keys** keeps what is not a grid: the number pad, all device commands and the send log. The
  number pad stays one piece; a single digit can be added to the grid as a button.

### 2.2 Two buttons

Both are for admins, with an icon and a text:

- **Edit this remote** edits the web remote in place (2.3).
- **Edit physical remotes** opens the page of section 3 on the running activity. It shows only when
  a remote is paired.

On expanded windows they stand beside More keys, where #1023 puts the on-screen buttons editor. On
smaller windows they come after the last section: the header has no room for a fourth button. The
names are to be settled with montezumeflex, who proposed "Edit Web" and "Edit remotes" and was not
sure of them either.

### 2.3 Editing

**Edit this remote** turns the remote into its own editor. Nothing moves, empty slots show a "+",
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

| | Block | Grid |
|---|---|---|
| Command and label | yes | yes |
| Colour | no | yes; the four colour keys keep theirs |
| Place | no | any slot of any section |
| Leave out of this activity | the whole block | any key |
| Add | no | in any empty slot: a key that is not shown, or any command |

The block itself is selected by its frame; its panel has "Show in this activity". Removing the last
key of a section leaves the section, until the user removes it too.

**Colours** are the choices of the current sheet (none, cyan, green, orange, red), drawn with the
app's blue, green, yellow and red key colours, as a tint of the key's surface, not a full fill.
With 28% of the existing `--key-*` colours over `--key`, the label keeps at least 7:1 in Dark, Light
and Signature (computed). A colour is decoration: it never says a state, and the label always stays.

### 2.4 Mouse, touch and keyboard

- **Mouse:** drag a key to another slot. On an empty slot it moves there; on another key the two
  swap places, as in 3.0. Nothing else moves. A press without movement selects.
- **Touch:** hold a key for 300 ms, then drag. Before that, the finger scrolls the page.
- **Without dragging, everywhere:** Move earlier, Move later and the section in the panel. This is
  the reference way; dragging is the shortcut (WCAG 2.5.7).
- **Keyboard:** Tab reaches every key, Enter selects it and goes to its panel, Escape goes back to
  the key. Escape during a drag puts the key back. Ctrl or Cmd with Z undoes, with Shift it redoes.
  The arrow keys do not send while editing, nor when the block is hidden.
- **Screen reader:** each key's name says what it sends ("Mute, Amplifier, Mute"). A move is
  announced ("Input, My apps, place 2") and so is what an undo brought back. Focus follows the
  moved key.

### 2.5 Undo, save, leave

- **Undo and Redo** cover every change since the last save, one step each, "Back to the default"
  included.
- **Nothing reaches the Hub before Save.** Save writes the draft, then closes the editor on the
  remote as it now is. A refused save keeps the editor open with its changes and says why.
- **Cancel, Back or another tab** with changes asks "Discard changes?", as every form of the app.
- **Another activity** in the edit bar keeps the draft: one Save writes them all.
- The editor stays on its activity when another one starts or everything turns off meanwhile.
- **Changed elsewhere:** if the same buttons were saved from another window meanwhile, the editor
  says so and offers to reload; Save then asks before it replaces them (4.4).

## 3. The physical remotes, on one page

**Edit physical remotes** opens one page with everything about a remote's buttons:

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
  gestures, favourites, number pad, copy from another remote, presets.
- **Settings on the remote** (display, night hours, touch, long press times) is a section of the same
  page, which 3.0 did not have. A remote without a screen has none. On a phone, Buttons and Settings
  are two tabs under the remote's name.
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
| Buttons on an activity's row (`UI_DESIGN.md` 7.4 in #1023) | Opens the page on that activity, in two clicks from any tab, without asking which remote first |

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
legacy one: `web_activity_<id>`. `web_device_<id>` is reserved for a device's remote, which shows the
same block and grid by default.

```json
{
  "layouts": {
    "activity_1": { "grid": ["... 40 places, untouched ..."] },
    "web_activity_1": {
      "block": {
        "hidden": false,
        "keys": { "mute": { "deviceId": "3", "command": "NightMode", "label": "Night" } }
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
- `{ "key": "play" }` is one of the app's keys. It has no command of its own, so it still follows
  the paired remotes' maps, then the guess by name. With a `deviceId` and a `command`, it sends that.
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
- An older version of the app shows the legacy layout again.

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

- **Copied:** the 21 keys both have today (volume, mute, arrows, OK, Back, Exit, Menu, Info, Guide,
  playback, record, channels), when they send a device command.
- **Left alone on the target:** on-screen buttons and favourites, the web remote's own buttons and
  sections, long and double press, gestures, layers, and keys bound to something other than a device
  command. The sheet says how many keys will change and which are skipped.

Often no copy is needed: a web key without a command of its own already follows the first paired
remote that maps it. The panel says where a key's command comes from, as the current list does.

## 5. Pull requests

In order, each useful alone. Sizes are estimates, compressed, for the app with its eight languages
(about 0.08 KiB per text).

| # | Change | Size |
|---|---|---|
| 1 | The web remote draws the colours already stored | +1 KiB |
| 2 | The command picker replaces the device and command selects of both editors | +3 KiB |
| 3 | The physical remotes on one page: tabs, the activity kept, the remote's settings; "Edit physical remotes" on the Remote screen. After #978, which changes the button map | +3 KiB |
| 4 | `config_changed` names the layouts (Hub, `API.md`); the current editor warns about a change made elsewhere | +0.5 KiB |
| 5 | The block and the grid with its sections, made by default; reads the new record (`API.md`) | +2 KiB |
| 6 | "Edit this remote": select, panel, sections, empty slots, hide the block, move without dragging, undo, Save closes; the list goes away | +5 KiB |
| 7 | Dragging, with mouse and touch | +2 KiB |
| 8 | Copying between the web remote and a physical one | +2 KiB |

About 18.5 KiB in all. The app measures 690.3 KiB of its 700 KiB budget on `main` on 2026-12-22, so
steps 1 to 4 fit, 5 is at the limit, and 6 to 8 need the 750 KiB proposed in #980, or savings
elsewhere; other open pull requests add to the app too. Each pull request states its measured size.
Steps 5 and 6 go in the same release: between the two, the current editor still writes the legacy
layout.

The legacy interface gets none of this. Tests cover each step with a mouse, with touch, with the
keyboard alone, and with axe in the light and dark themes.

## 6. To agree

Triskae and montezumeflex agree in #997 on the two buttons, the single page for the physical remotes,
and the block with a free grid around it. iranl and alexdelprete are asked to confirm these, and:

1. **What the block holds**, as proposed to montezumeflex: the arrows, OK, volume and mute. Back, Home, Exit, the channel keys and
   playback go in the grid, where they can be moved, replaced or removed.
2. **A record of its own for the new layout** (4.3): the new app and the legacy interface each keep
   theirs, and the new one starts from the legacy one.
3. **Save closes the editor.**
4. **`remote_layouts`** in `config_changed`.
5. **The size:** steps 6 to 8 need a larger budget for the app.

Still to design: the "split" remote layout, which has Navigation and Playback pages today. The
simplest is the block on the first page and the grid on the second.

Once agreed, `UI_DESIGN.md` 7.3, 7.4 and 7.6 and its colour rules point here.
