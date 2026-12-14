# The remotes screen

One screen, the same in the setup app (`app/desktop`) and the phone app (`app/gpui-ios`): the
remotes a Hub knows, each drawn as its kind of remote. A key pressed on a real remote lights up on
its drawing, and the remote glows, so you can see that the Hub hears it. A remote picked up by
mistake can be unchecked, which unpairs it. A PS3 Blu-ray remote can be paired from here.

Both apps build on `app/remotes` (crate `hng-remotes`): the list, the drawings, the key events,
the requests and every sentence. Each app has its own network code and draws with its own GPUI.

## Where it opens

- The start screen: "Remote management".
- The end of the install: "Check your remotes".
- Then the Hub (an address), then a sign-in when the Hub's sign-in is on (an admin account: the
  remote list is admin-only), then the screen.

## What it reads

| What | From |
|---|---|
| RF remotes (Harmony) | `GET /api/rf/status`: the `slots` with `active: true` |
| The Bluetooth LE remote | `GET /api/bt-status`: `target` / `remote` |
| The PS3 remote | `GET /api/bt-status`: `bd_remote` (only on Hubs with `fix/bd-remote-input`) |
| Changes and key presses | `ws://<hub>:8089/ws` (`?token=` when sign-in is on): `snapshot`, `rf_status`, `bt_status`, `button` |

The WebSocket's first frame, `snapshot`, holds both status objects, so the screen needs no REST
call to start. `Remotes::apply` takes every frame; `Remotes::who_pressed` names the remote of a
`button` event:

- An RF key carries its `slot`.
- The Bluetooth LE remote and the PS3 remote both send `source: "bt_remote"` and no address. A
  name the Bluetooth LE remote never sends (`design::BLUETOOTH_NAMES`) is the PS3 remote's; so is
  any key while the PS3 remote's link is up (it connects for its presses); else the LE remote's.
- `source: "api"` (the web UI, MQTT) is no remote: nothing lights.

## Lighting

`Lights` keeps the time; each app passes its clock in milliseconds and redraws while
`Lights::active` is true.

- A key lights on its press and goes dark on its release, after 180 ms at least. With no release
  (an RF release can be lost, a held key sends nothing more) it goes dark after 1.5 s.
- The remote glows on each press and fades over 1.6 s; its name reads "Heard" meanwhile.
- A key its drawing has no place for is named in words under the remote ("Pressed: Live").

## The drawings

`design::Model` is the product, from the RF slot's `model` (`Model::from_rf_id`; the ids of
`rf_model_id_for()` in `payload/source/rf_state.c`) or the Bluetooth remote's kind; `Remote::model`
holds it, and `Remote::name` is the Hub's `model_name`, else `Model::name`. Each model is drawn as
its body, `design::Family` (`Model::family`, also `Remote::family`):

| Body (`Family`) | Models | Drawn from |
|---|---|---|
| `Elite` | Harmony Elite, Harmony 950, Harmony Pro 2400 Remote | The web UI's key editor, traced from a photo of an Elite (`frontend/src/views/setup/remote-buttons.js`) |
| `Ultimate` | Harmony Ultimate, Ultimate One, Ultimate Home, Touch | Photos of a Harmony Ultimate |
| `Companion` | Harmony Companion | The Android app's remote shell (`android-app/index.html`, `companionRemoteShell`) |
| `SmartControl` | Harmony Smart Control | The same shell, its Smart Control rows |
| `SmartKeyboard` | Harmony Smart Keyboard (US QWERTY) | Logitech Setup Guide, pages 2 and 10 |
| `Bluetooth` | The Google TV style Bluetooth LE remote | |
| `Ps3` | The PS3 Blu-ray remote | |
| `Generic` | An RF remote the Hub does not know, or not yet (`unknown`: a touchscreen remote is until it reports its skin) | The keys every Harmony remote has |

- **Elite**: Off above the screen; ACTIVITIES and DEVICES under it; the transport keys (Play and
  Pause raised in the middle); Exit and Menu; the D-pad between the volume and channel rockers;
  Mute and Back; DVR, Guide, Info; the colour keys; at the bottom two lights, two plugs and the
  dimmer between them (`Ha1` light, `Ha2` plug, then `Ha3` light, `Ha4` plug).
- **Ultimate**: the screen in the middle. Off, the transport keys and the star and home touch
  keys above it; Exit and Menu, the D-pad between Vol and Ch/Pg, Mute and Back, DVR, Guide, Info
  and the colour keys below it. No smart home keys.
- **Companion**: Off, the Music, TV and Movie activity keys, the smart home keys (lights left,
  the dimmer in the middle, plugs right), the colour keys, DVR, Guide,
  Info, Exit and Menu, the D-pad between the rockers, Mute and Back, the transport keys, the
  number pad. **Smart Control**: the same, with the transport keys where the smart home keys are.

Each `Design` uses its own coordinates (100 units wide for handhelds, 600 for the keyboard): the body (`width`, `height`, `radius`), an
optional touchscreen, decor (the D-pad ring, rocker pills, a panel, and `TouchKey`: a touch key
printed on the body that works the remote's own screen and never reaches the Hub, so it never
lights; its caption is printed on it) and keys (`names` the Hub reports, `label`, `rect`,
`round`, `tone`). Every shape is a rounded rectangle. The tests check that each key is on its
body, that none overlap, that the touch keys are clear of the keys and the screen, that every model
has its body, and that the drawings carry the names in `rf_keymap.c`, `bt_remote.c` and
`bt_bdr.c`.

### Harmony Companion smart home keys

The physical Companion numbers its keys down each column. Setup and iOS use the same layout for photos and fallback drawings.
The Android mapping editor uses the same positions and RF names. The dimmer stays between the columns.

| Position | Hub RF name | Live and last-button label | Photo centre (160 × 508) | Default Matter command | Endpoint |
| --- | --- | --- | --- | --- | --- |
| Top left | `Ha1` | Light 1 · HA1 | (42, 113) | `Button1` | 2 |
| Bottom left | `Ha2` | Light 2 · HA2 | (42, 134) | `Button2` | 3 |
| Top right | `Ha3` | Plug 1 · HA3 | (118, 113) | `Button3` | 4 |
| Bottom right | `Ha4` | Plug 2 · HA4 | (118, 134) | `Button4` | 5 |

After the glow fades, Setup and iOS prefix the label with “Last · ”. These display labels leave
RF events, saved bindings, custom names and Matter endpoints unchanged. The Elite has its own layout.

## Harmony Smart Keyboard

The drawing follows Logitech's [US Setup Guide](https://cdn-cx-images.dynamite.myharmony.com/usermanuals/harmonysmartkeyboard-quickstartguide-en.pdf)
and [Y-R0019 specifications](https://support.myharmony.com/en-id/harmony-smart-keyboard-specifications)
(354 × 136 mm). It is a schematic with abbreviated primary legends. The right touchpad,
click buttons and PC activity key have no verified event mapping. The first activity on the
Smart Control is Music, so that event is deliberately not assigned to PC.

- The product id is `smart_keyboard`. An unknown slot can also match the exact product name
  Harmony Smart Keyboard (optionally followed by Remote), or the radio name Smart Keyboard
  (optionally followed by its own slot suffix). Known EquadIDs take priority over these hints.
  No keyboard EquadID has been verified. Keep `0x4024` unknown without identifying evidence.
  In particular, firmware skin 108 is also used by Ultimate Home on Juniper.
- For a slot whose model remains unknown, choose **Show keyboard** to try this drawing.
  **Show remote** reverses it. This affects the open view only and survives status refreshes
  for that slot and remote id. Identification by the Hub, slot removal or reopening the view
  clears the choice. The Hub, pairing, button maps and model name are unchanged.
- Both apps use `Design::fit` with the inner card width and available height, and share
  `Design::label_size`. Small legends disappear below 5.5 px. Desktop preview uses
  `HNG_SIMULATE=1` and `HNG_DEMO=remotes-keyboard` together, with a synthetic Up press.
- The display matches named RF controls in the same slot. Examples include Number0–Number9,
  NumberEnter, DirectionUp, Play and VolumeUp. Fn colour events light V/B/N/M in green,
  red, yellow and blue order. A physical legend alone does not imply a Hub event.
  Named editing and navigation controls require Hub support. Letters, punctuation,
  modifiers, touchpad movement and typing through the Hub are unverified and unsupported.
- An unmapped keyboard event is discarded before lighting or showing a caption. Only the
  current keyboard control lights. Both apps clear expired state on ticks and reset it
  on leaving. Existing numeric remote events can be visible to other Hub subscribers.
  Use isolated test keys only. Never type a PIN or password to test this feature.

### Verifying a real keyboard

A volunteer who **already** has a Smart Keyboard paired to Harmony-NG can identify its
active slot using a single safe test button, then share only `model`, `model_name`, `equad_id`
and `skin` from that slot of `GET /api/rf/status`, plus the layout and version. If a safe
test setup is available, report which individual controls light and release. No pairing
changes, raw packets, logs, screenshots, addresses, tokens or typed samples are needed.
Do not equate absence of a WebSocket event with absence of a radio report.

## Unchecking and pairing

- Unchecking asks first (`text::unpair_question`, or `text::UNPAIR_SHORT` on the remote's own card, as the setup app does), then `api::unpair`: `POST /api/rf/unpair
  {"slot": N}` (always with the slot: without one every RF remote is unpaired),
  `POST /api/remote-unpair`, or `POST /api/bt-bd-remote {"action": "forget"}`. Checking it again
  cannot undo that: the remote is paired again as usual.
- The PS3 card, shown when the Hub knows the PS3 remote (`Remotes::ps3_supported`) and has none:
  hold START and ENTER, press Pair (`api::pair_ps3`), and the Hub looks for about 10 s
  (`ps3_pairing`). The remote appears through `bt_status` when found. A `404` means the Hub's
  build has no PS3 remote.

Unpairing and pairing need an admin session; with the Hub's sign-in off, none.

## Keeping the apps in step

Changes to the crate or this file land on `app/remotes-shared` first; both apps merge it in the
same round, and the session that changed it tells the other.
