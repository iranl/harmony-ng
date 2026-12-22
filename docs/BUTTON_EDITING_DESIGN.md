# Editing the buttons in place

Design document, version 0.1 (2026-12-22). Status: **proposal, nothing here is built**. It covers
two requests: change a button where it is, on the remote itself (discussion #997), and one place
to edit the web remote and the physical ones (discussion #848). What the app and the Hub do today
is always introduced by "today". The layout of the pages belongs to `UI_DESIGN.md`, whose version
0.3 is proposed in #1023; this document answers the open question on editing in place there.

## 1. Today

There are two editors, in two places:

- **The web remote's**, behind the pencil of the Remote screen. It replaces the remote with a list
  of about 30 rows (own buttons, then every key of the keypad). A button is moved from its menu,
  and the result shows only after Save and Done.
- **The physical remotes'**, in Settings, Remotes, Button map. It shows a picture of the remote,
  and a press on a key opens its sheet.

Clicks counted in the app against its mock Hub at 1440 px, from the Remote tab with the activity
running. A native select counts two (open, pick), typing counts none. "Proposed" counts the
flow of section 2 with option A of section 3.

| Task | Today | Proposed |
|---|---|---|
| Give an on-screen button another command of the same device | 7 | 4: Edit, button, command, Save |
| Move an on-screen button one place | 5 | 3 by drag, 4 without |
| Hide a key in one activity | not possible | 4: Edit, key, Hide, Save |
| Open a remote's button map on the running activity | 5 by Settings; 3 by the activity's menu, 4 with several remotes | 2 |
| Give a remote's unmapped key a device command | 14 by Settings, 12 by the activity's menu | 5, 6 for another device |

## 2. Editing in place

### 2.1 The flow

**Edit** on the Remote screen (admins only, as today) turns the remote into its own editor.
Nothing moves: the keypad and More keys keep their places, and a press selects a key instead of
sending it. An edit bar says so and holds the actions of the whole session. The editor opens on the
Remote tab, where this bar takes the place of the activity bar, so nothing is switched by accident
while editing.

```
Wide window                                      Phone
+----------------------------------------------+ +------------------------+
| Editing [This app v] [Watch TV v]            | | Editing                |
|              Undo  Redo     Cancel  [ Save ] | | [This app v][Watch TV v]|
+---------------+---------------+--------------+ |   [<<] [>] [||] [>>]   |
| [<<][>][||][>>]| Your buttons | Input        | |         ( ^ )          |
|     ( ^ )     | [Input*][Subs]| Sends        | |       ( < OK > )       |
|   ( < OK > )  | [Audio ][ +  ]| [TV][Amp]    | |         ( v )          |
|     ( v )     | Other keys    | [Search    ] | |  VOL  [Back][Home]  CH |
| VOL [Back] CH | [Guide][Info ]|  Source    o | |  Your buttons          |
|  +  [Home]  + | Colour keys   |  InputHdmi1  | |  [Input*][Subs][ + ]   |
|  -  [Mute]  - | [R][G][Y][B]  | Label Colour | +------------------------+
|               | Hidden (2)    | < Move >     | | Undo Redo  Cancel [Save]|
|               | [CH +][CH -]  | Try it  Hide | +------------------------+
+---------------+---------------+--------------+   * selected: its panel is
                                                     a sheet from the bottom
```

The panel of the selected key is a column beside the remote when there is room for it, a sheet
otherwise. It has, from top to bottom:

1. **What it sends:** the command picker of `UI_DESIGN.md` section 8 (device chips, a search
   field, the list with a check on the current command). One press picks; there is no Apply. A
   Home Assistant slider or select then asks for its value.
2. **Label**, **colour** and **hold to repeat**, as the current sheet has them.
3. **Move earlier, Move later**, for the buttons that can move.
4. **Try it**, which sends the command once. It is the only thing that sends while editing.
5. **Hide** (a key) or **Remove** (an own button), and **Back to the default**.

### 2.2 What can be changed

| | Own buttons | Keypad and other keys |
|---|---|---|
| Command and label | yes | yes |
| Colour | yes | no: they stay plain, and the colour keys keep their colours |
| Place | yes | no: a remote is used without looking |
| Leave out of this activity | Remove | Hide; it waits under "Hidden" to be shown again |
| Add | "+" at the end of the buttons | no |

- **Which keys an activity shows** is the answer to "I never use the channel keys here": hide
  them, or give their place another command and label.
- Outside the editor, a hidden key is not drawn and does not answer the keyboard. The other keys
  do not move into its place. A row left empty goes away.
- **Colours** are the choices of the current sheet (none, cyan, green, orange, red), drawn with the
  app's blue, green, yellow and red key colours, as a tint of the key's surface, not a full fill.
  With 28% of the existing `--key-*` colours over `--key`, the label keeps at least 7:1 in Dark,
  Light and Signature (computed). A colour is decoration: it never says a state, and the label
  always stays.

### 2.3 Mouse, touch and keyboard

- **Mouse:** drag an own button to another place; the others make room. A press without movement
  selects.
- **Touch:** hold a button for 300 ms, then drag. Before that, the finger scrolls the page.
- **Without dragging, everywhere:** Move earlier and Move later in the panel. This is the
  reference way; dragging is the shortcut (WCAG 2.5.7).
- **Keyboard:** Tab reaches every key, Enter selects it and goes to its panel, Escape goes back to
  the key. Escape during a drag puts the button back. Ctrl or Cmd with Z undoes, with Shift it
  redoes. The keypad's arrow keys do not send while editing.
- **Screen reader:** each key's name says what it sends ("Mute, Amplifier, Mute"). A move is
  announced ("Input, place 2 of 8") and so is what an undo brought back. Focus follows the moved
  button.

### 2.4 Undo, save, leave

- **Undo and Redo** cover every change since the last save, one step each, "Back to the default"
  included.
- **Nothing reaches the Hub before Save.** Save writes the draft, then closes the editor on the
  remote as it now is. A refused save keeps the editor open with its changes and says why.
- **Cancel, Back or another tab** with changes asks "Discard changes?", as every form of the app.
- **Another activity** in the edit bar keeps the draft: one Save writes them all. **Another
  remote** has its own file, so unsaved changes are asked about first.
- The editor stays on its activity when another one starts or everything turns off meanwhile.
- **Changed elsewhere:** if the same buttons were saved from another window or app meanwhile, the
  editor says so and offers to reload; Save then asks before it replaces them. Section 4.3 says
  what this needs.

## 3. Reaching a physical remote's keys

The physical remotes keep their picture, and get the same edit bar, panel, undo and save. Their
extra functions stay in the panel or under the picture: long and double press, layers, gestures,
favourites, number pad, page options.

| Option | Clicks to the map of the running activity | For | Against |
|---|---|---|---|
| **A. The picker of the edit bar:** Edit, then the remote | 2, with one or several remotes | one editor for every remote; using and editing stay apart | the map is not visible until Edit is pressed |
| **B. The picker always on the Remote tab**, as #848 describes it | 1 | closest to "Remotes" at the top level | one more row on every phone, all the time; mixes using and editing, which made people switch the TV by accident (#997) |
| **C. Shortcuts only:** a Buttons action on the activity's row, a Button map link per remote in Settings | 2, 3 with several remotes | cheapest; no new screen | still two editors in two places |

The picker is a row of chips when the names fit, a select otherwise (one more click). A fifth tab
would also take one click, but leaves the bottom bar of a 360 px phone 72 px per item, too little for
"Fernbedienung" or "Afstandsbediening".

**Recommendation: in two steps.**

1. **First, the Buttons action on the activity's row**, on expanded windows. It is the first
   shortcut of C: two clicks from the Remote tab to today's button map on that activity, three with
   several remotes. Triskae proposes it in the comments of #1023, whose text keeps Buttons in the
   row's menu; on smaller windows it stays there.
2. **Then A.** The Buttons action stays, and opens the same editor on the right remote and
   activity. The current addresses (`#/settings/remotes/<slot>/buttons`) keep working.

**The rest is open.** A "Remotes" entry at the top level, as #848 asks, can come later; nothing here
prevents it. In #997, montezumeflex wrote that another "Remotes" menu would not work, and will come
back with a proposal. B can also be added to A later without redoing it.

Bluetooth remotes have their own map and page. The picker lists the paired one and opens that
page; merging the two is not part of this design.

## 4. Data

### 4.1 What the Hub stores today

| | Web remote | Physical remote |
|---|---|---|
| File | `web_remote_layouts.json`, one for all layouts | `remote_slot<N>_map.json`, one per slot |
| Routes (`API.md` 7.6) | `GET`, `POST /api/ui-remote-layout`: the whole file, stored as sent | `GET /api/rf-mapping`, `POST /api/rf-mapping-save`: one slot, values checked |
| Per activity | `layouts.activity_<id>.grid`: 40 places, each empty or a button | `activities.<id>`: one entry per key name |
| A button or key | `deviceId`, `command`, `label`, `variant` (colour), `holdRepeat`, `keypadKey` | an action (command, activity, Off, sleep timer, layer), long and double press |
| Keys | any; the keypad's keys have fixed places in the grid | the fixed keys of the model; a touch remote adds `screen_buttons` and `favorites` |
| Missing entry | the key follows the first paired remote that maps it, then a guess by name | the Off entry (`"-1"`), then `default`, then the only activity |
| Change event | none | `config_changed` with `remote_map` |

### 4.2 What this already allows

Command, label, colour, order, adding and removing need **no change on the Hub**: the grid holds
them all, and the legacy interface keeps reading it. The new app stores `variant` but does not draw
it yet. Moving reorders own buttons among the places they already use, so the keypad's keys keep
theirs. The 40 places stay the limit, shared with those keys; the editor says when it is full.

### 4.3 What to add

1. **Hidden keys:** a `hiddenKeys` list beside `grid`, with the app's key names
   (`["channelUp", "channelDown"]`). The Hub stores the file as sent, so only `API.md` and
   `openapi.yaml` change. The legacy interface ignores it, still shows those keys, and may drop the
   list when it saves that layout.
2. **A change event for the layouts:** `remote_layouts` among the files of `config_changed`
   (`API.md` 10.10). On a Hub without it, the app compares the layout it opened with the stored one
   right before saving.
3. **Optional, later: saving one layout.** Today a save sends every layout back, so two saves in
   the same instant can lose one. The app already reads the file just before, which leaves a very
   small window.

The physical remotes need nothing new.

### 4.4 Copying between the two

As avias8 notes in #848, the two do not fully match. "Copy from" can offer both kinds, with a
rule that says what moves:

- **Copied:** the 21 keys both have today (volume, mute, arrows, OK, Back, Exit, Menu, Info, Guide,
  playback, record, channels), when they send a device command.
- **Left alone on the target:** on-screen buttons and favourites, long and double press, gestures,
  layers, and keys bound to something other than a device command. The sheet says how many keys will
  change and which are skipped.

Often no copy is needed: a web key without a command of its own already follows the first paired
remote that maps it. The panel says where a key's command comes from, as the current list does.

## 5. Pull requests

In order, each useful alone. Sizes are estimates, compressed, for the app with its eight languages
(about 0.08 KiB per text).

| # | Change | Size |
|---|---|---|
| 1 | The web remote draws the colours already stored | +1 KiB |
| 2 | The command picker replaces the device and command selects of both editors | +3 KiB |
| 3 | `config_changed` names the layouts (Hub, `API.md`); the current editor warns about a change made elsewhere | +0.5 KiB |
| 4 | Editing in place on the web remote: select, panel, Move earlier and later, undo, Save closes; the list goes away | +4 KiB |
| 5 | Dragging, with mouse and touch | +2 KiB |
| 6 | Hidden keys | +1.5 KiB |
| 7 | One editor: the remote and activity pickers, and the physical remotes with the same bar and panel. Waits for section 3 to be settled | +3 KiB |
| 8 | Copying between the web remote and a physical one | +2 KiB |

About 17 KiB in all. The app measures 690.3 KiB of its 700 KiB budget on `main` on 2026-12-22, so
steps 1 to 4 fit and the next ones need the 750 KiB proposed in #980, or savings elsewhere; other
open pull requests add to the app too. Each pull request states its measured size. #978 changes the
button map too: step 7 comes after it. The Buttons action on the activity's row is not in this list:
it belongs with the other row actions (`UI_DESIGN.md` 6.2 in #1023).

The legacy interface gets none of this. Tests cover each step with a mouse, with touch, with the
keyboard alone, and with axe in the light and dark themes.

## 6. To agree

These choices are Triskae's proposal. iranl and alexdelprete are asked to confirm:

1. **The keypad keeps its shape.** Its keys can be changed or hidden, and only own buttons move.
2. **The physical remotes, in two steps** (section 3): the Buttons action on the activity's row
   first, option A after it, left open until montezumeflex's proposal.
3. **Save closes the editor.**
4. **The data:** `hiddenKeys` in the layout, and `remote_layouts` in `config_changed`.
5. **The size:** steps 5 to 8 need a larger budget for the app.

**On point 1, montezumeflex asked for something else:** a full grid as in 3.0, where any button can
be dragged anywhere, and only the keys an activity needs are shown. This document keeps the second
half (hide a key, or give its place another command) and dragging for own buttons, but not the free
grid, because:

- the arrows, volume and playback keys stay in the same place in every activity, as on a physical
  remote, so they can be used without looking;
- the keypad's round and paired shapes do not fit in equal cells;
- the keypad matches the physical remotes, which is what lets one editor serve both.

What it costs: an own button cannot take a place inside the keypad, except by giving a key there
another command, and a hidden key leaves a gap. If the free grid is preferred, sections 2.2, 2.3
and steps 4 to 6 change; the rest stays.

Once agreed, `UI_DESIGN.md` 7.3 and 7.4 (on-screen buttons editor, buttons editor) and its colour
rules point here.
