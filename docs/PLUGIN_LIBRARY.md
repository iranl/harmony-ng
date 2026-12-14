# The plugin library in the Harmony-NG apps

Both apps let you install, update and remove a Hub's plugins: the setup app on a computer
(`app/desktop`, GPUI) and the phone app (`app/gpui-ios`, GPUI on iOS and macOS). They offer the
same plugins, run the same checks and say the same things, so a Hub behaves the same whichever
app is used. This page is the spec both follow. The Hub side is `docs/PLUGINS.md`.

## Device and remote plugins

In desktop Setup, **Device plugins** control equipment and **Remote plugins**
receive button presses. Matter has its own setup step. The PS3 Blu-ray remote
is paired under **Remotes**. On firmware advertising the bundled input plugin,
Setup can enable or restore it locally and checks that it is active. Previous
firmware retains direct pairing. See [remote plugin lifecycle](PLUGINS.md#remote-input-plugins).

## Shared code: `app/plugins` (crate `hng-plugins`)

serde (and qrcodegen, which has no dependencies, for the Matter QR code), no network code: each app sends the requests with its own HTTP client (the setup app
with `hng-core`'s, the phone app with `ureq`).

| Part | What it holds |
|---|---|
| `plugins.json`, `built_in()` | The catalog built into both apps |
| `api` | The Hub calls (`Call`: method, path, JSON body, timeout) and the readers of their answers (`Problem`) |
| `library`, `Entry::state`, `missing` | The list shown, and what each entry can do |
| `fits` | The free-space check |
| `matter` | The Matter bridge's codes and the homes it is in (`PAIRING_COMMAND`, `HOMES_COMMAND` over SSH, setup app only; `pairing`, `status`), and its QR code (`qr`) |
| `devices` | "What do you have?": the things (`Thing`), the plugins for each with their role (`Role`: Recommended, Optional, Advanced), `suggestions`, `OFFICIAL_REPOSITORY` |
| `pair` | A device's setup: the manifest's `pairing` (`PairSpec`) and `device_definition`, the `/api/plugins/pair` calls and what comes next (`next`), and the Hub device (`save_device`) |
| `text` | Every sentence and label of the screens; `Device::Computer` or `Device::Phone` where they differ |

An app changes no wording and adds no check of its own: it changes this crate.

## The catalog (`app/plugins/plugins.json`)

A JSON array. Each entry has the fields of a Hub repository entry (`docs/PLUGINS.md`, the
marketplace) plus two:

| Field | |
|---|---|
| `id`, `name`, `version`, `description`, `homepage` | As in the plugin's manifest |
| `download_url` | The release archive, `https://` |
| `sha256` | The archive's SHA-256, 64 hex digits: the Hub refuses an archive that differs |
| `download_bytes` | The archive's size: at most 1 MB, the Hub's download limit |
| `unpacked_bytes` | The files' size once unpacked, for `fits` |
| `pairing` | `"matter"` for the Matter bridge: the help shown after its install |

Mac Setup and iOS pin Matter 0.3.1 and Apple TV 1.1.0 for v4. Setup requires the Hub to
report the correct platform and, for Matter, IPv6 availability. Older firmware that
does not report these capabilities needs an update first. After installation, Setup
checks that the Hub reports the expected enabled, compatible plugin version.

## Talking to the Hub (`api`)

| Call | Request | Reader |
|---|---|---|
| `auth_me` | `GET /api/auth/me` | Without a token, `read_auth`: the Hub answers `401` to an anonymous request when its sign-in is on, which reads as sign-in on, not signed in; `200` when it is off. With a token, `read::<Auth>` (`401`: the session ended). `404` is a Harmony-NG older than plugins |
| `turn_on` | `POST /api/system-action {"action":"auth","authEnabled":true,"authUsername","authPassword"}` | `read`, then `sign_in` |
| `sign_in` | `POST /api/auth/token {username, password}` | `read_token`: `401` wrong password, `429` locked for `retry_after` s |
| `on_hub` | `GET /api/plugins` | `read::<OnHub>`: the plugins and `storage.free_bytes` |
| `marketplace` | `GET /api/plugins/marketplace` | `read_marketplace`: optional; entries without a URL or a 64-hex SHA-256 are left out |
| `install` | `POST /api/plugins/install {url, sha256}`, 180 s | `read_install`: `403` "Enable authentication…" is `SignInOff` |
| `remove` | `POST /api/plugins/uninstall {id}` | `read`: refused while a device uses the plugin (the Hub's sentence is shown) |
| `restart` | `POST /api/plugins/action {id, "action":"restart"}` | `read` |
| `create_token` | `POST /api/auth/tokens {name, "role":"admin"}` | `read_new_token` → `NewToken` (its `Debug` hides the key); `409` with sign-in off or too many tokens (the Hub's sentence) |

Every call but `auth_me` and `turn_on` carries `Authorization: Bearer <token>` once signed in.
The Hub downloads and checks the archive itself: no archive passes through an app.

## Sign-in

A plugin runs as root, so the Hub installs none while its sign-in is off, and with it on only
for an admin.

- **Sign-in off:** the app offers to turn it on with an admin account made there (`sign_in_off`,
  `sign_in_heading(address, true)`): a user name, a password of 8 characters or more, typed twice
  (`check_account`). Then it signs in with that account. Under the form, `sign_in_effects` says
  what changes: every client without a credential gets `401` from then on, so the web UI asks
  to log in, the phone apps ask to sign in once, and anything set up earlier (Home Assistant, a
  script) needs a key from Connect another app. Keep the password somewhere safe.
- **Sign-in on:** the app asks for the admin account (`sign_in_heading(address, false)`).
- The token stays in memory (the phone app may keep it in the Keychain, as for the remote).
  Password fields are emptied once used. No token or password goes into a log.
- **The Matter bridge needs no key:** it runs on the Hub and calls `127.0.0.1`, which the Hub
  treats as admin. The casual Matter path is sign-in on, install, pair.

## Connect another app (a key for Home Assistant or a script)

In desktop Setup the **Apps and smartwatches** card appears above the device
and remote plugin lists. Its **Connect another app** button opens the
existing admin workflow for a client that cannot sign in itself.

1. The app's name (`APP_NAME`, checked by `check_app_name`: 1–63 characters), then `MAKE_KEY`:
   `create_token(name)`, always role admin (Home Assistant's update, sync and IR capture need it).
2. The key, once (`key_made(name)`): shown in full with `COPY`, said plainly to be shown only
   once. The app does not save it anywhere: not in its settings, not in the Harmony-NG folder
   (it may be synced, e.g. OneDrive). If an app ever keeps one, only in the OS keychain.
   Leaving the step forgets it.
3. `keys_in_web_ui`: where to delete a key (web UI: Settings › System & Services › Open System ›
   User Accounts & Access Control › Personal Access Tokens). `ANOTHER_KEY` starts over.

## Pebble smartwatch

The desktop [Pebble guide](../app/desktop/README.md#pebble-smartwatch)
is part of Setup. The watch talks through its paired phone. There is no
plugin manifest, repository subscription, Hub install or pairing slot.
Setup can check a local, user-supplied `Harmony-NG-1.0.0.pbw` against
101,827 bytes and SHA-256
`470e52acf9640a5342e3b40bab776f3b274bfa4c797996fe7430e828f9c5655e`.
The optional `supplied_pbw_matches_the_reviewed_build` test takes the local
file path from `HNG_TEST_PEBBLE_PBW`. Never add the package to the repo.

- The phone step compares directed discovery with the selected identity and
  pinned private IP before and after an anonymous `GET /api/auth/me`. Copy
  repeats the check. An unidentified, changed or unreachable Hub gets no
  address to copy. Returning to the guide invalidates pending results.
  Discovery is a local consistency check and cannot secure a connection.
- Setup copies only the host and port. The direct Hub connection is HTTP.
  The Pebble 1.0.0 settings form passes its fields through a URL callback.
  Keep authenticated provisioning disabled until both the phone handoff and
  the Hub connection can protect a reusable secret. No password, token,
  admin key or owner key belongs in this guide.
- Future provisioning requires explicit owner confirmation for a dedicated
  **Pebble Remote** grant with role `user`. Recheck the selected Hub, require
  the matching returned role, allow revocation and discard any late answer.
  Never fall back to the existing admin request.
- Current User permissions cover `GET /api/activities`, `GET /api/devices`,
  `GET /api/activity`, `POST /api/activity`, `POST /api/poweroff` and
  `POST /api/ir-send`. The watchapp uses a live tap for a named command.
  `/api/button-press` reports an event. Setup sends none of these controls.

## The screens

| Step | Setup app | Phone app |
|---|---|---|
| Open | The start screen's "Add plugins to a Hub" (`start_choice`), and "Add plugins? (optional)" at the end of a Hub's install (`after_setup(Computer)`) | When the connected Hub lacks a built-in plugin (`missing`): "Add Matter support" (`missing_offer`); and a plugins page to browse |
| Hub | `which_hub(Computer)`: an address | The Hub the app is connected to |
| Sign-in | As above | As above |
| Library | `library_heading`; the Hub and `FREE_FOR_PLUGINS`; one row per entry: its name, `row_line`, its description, `incompatible`, the `install_button` and `REMOVE`; `INSTALLING` or `REMOVING` on the row that runs | The same |
| Done | `done(pairing, updated)`; the plugin, version and Hub; for a new Matter bridge, the Matter screen | The same |
| Matter | After its install, and from the bridge's row (`PAIR`): `matter_heading`; `WHICH_HOME_APP` with one choice per `HomeApp`; the QR code (`SCAN_HINT`) and `SETUP_CODE`; `home_steps(app, Computer)`; `pairing_status`; `PAIR_AGAIN` and `PAIR_AGAIN_DETAIL` while it waits; `no_codes(Computer)` without SSH | Open Matter on the Hub page. Use setup text from Mac Setup or enter the 11 digits manually. |

Published clients use `release_library`. The built-in offers come first, followed by
community offers and then installed plugins missing from both catalogs. Each ID
appears once. Apple TV 1.1.0 and Matter 0.3.1 remain pinned even if the fork
advertises a newer compatible preview. A newer installation stays in place.
The general `library` function can select a preview for development. Keep that
behavior out of release downloads and installation requests.

The public Apple TV 1.1.0 manifest points to the original project's Apple TV
page. Setup recognizes the corresponding page in the avias8 fork and legacy
repository roots. A different package path, a missing homepage or an author
match alone cannot establish compatibility. Setup blocks pairing, editing,
updating and removal of a protected Apple TV plugin.

Windows Setup re-reads the installed plugin before sending a PIN, saving either
device record, replacing a plugin or removing it. If the selected installation
changed, reopen Plugins. These checks happen before each request and do not
lock the Hub against simultaneous changes by another client.

**Removing a plugin deletes its data, including stored pairing keys.** Use
Cancel to keep the configuration. The Hub refuses removal while a device
depends on the plugin. Removing the PS3 profile stops remote input, while
Bluetooth registration and button maps are stored separately.

After installation, desktop Setup checks that Apple TV is running with a device
definition, commands, a host field and a four-digit PIN prompt. It uses the same
host and optional Companion port when starting pairing, submitting the PIN and
saving the device. An empty port or zero selects discovery. Changing the endpoint
requires another pairing attempt. The PIN stays a string and is never a device
setting.

Only the bundled catalog defines the platform, required capabilities and source policy.
The release tag must end in v followed by the pinned version. Only that suffix can
change on update. The repository, tag prefix and file name stay fixed. Matter declares
IPv6 in its needs list. Apple TV requires a known source because two incompatible
plugins share that ID. A network catalog cannot remove these requirements.

Versions compare part by part as numbers (`0.10.0` after `0.9.1`).

## What do you have? (the device-first choice)

The library opens with `what_do_you_have` and one choice per `Thing` (`thing_name`), several at
once. The picked things' plugins (`devices::suggestions`, each plugin once) show first, each
with its `role_name` and `suggestion_line`; a thing's `thing_note` under them (Fire TV: works
without a plugin; PS5: what each of its three plugins is for). AVA1 is `Advanced` and never first.

The fork adds its preview catalog before the official catalog on new Hubs. Hubs with
an explicit repository list keep it. The built-in pins cover Matter and Apple TV
even without the preview catalog. Other devices use the Hub's marketplace.
A suggested plugin the marketplace lacks says `not_offered`; when the Hub's repositories
(`api::repositories`) lack the official one, `add_repository_offer` and `api::add_repository`.

## A device's setup (pairing with no web UI)

After installing a plugin that defines a device, and from its row (`SET_UP_DEVICE`): its
settings from `device_definition.config_fields` (`essential` ones first, the rest under
`MORE_SETTINGS`; `device_help` where the labels are not enough), a name (`DEVICE_NAME`), the
pairing when the manifest has one, then `ADD_DEVICE`.

- **Pairing** (`pair::start`, `pair::pin`, `pair::status`, read with `pair::read`, then
  `pair::next`): `pin_display` asks for the code the device shows (`code_prompt`, sent in
  capitals); `confirm` (accept on the TV) and `listen` (Switch 2's wake, wol's Find MAC) check
  `status` every second for `PairSpec::wait_s`. The host is sent whenever `needs_host` (the web
  UI never sends it for `listen`, so wol's Find MAC fails there). The settings a pairing returns
  go into the device (the web UI drops them for PIN pairings).
- **No pairing:** Sony Bravia (its pre-shared key, set on the TV), Roku, PS5 BT Wake (the
  addresses read on a PC): the settings only.
- **The device:** `pair::save_device`, `POST /ir/new-device` as the web UI sends it (config and
  commands as JSON strings, the manifest's `default_commands`), read with `read_saved`.

## One Apple TV on the remote

In desktop Setup, open **Set up a device** on the Apple TV card. Choose a saved
connection if the network device is already on the Hub. Otherwise pair using the
four digits on the TV. Select **Combine with** beside the original infrared device,
then confirm **Combine devices**. Check the remote's Devices list after it syncs.
For a second physical Apple TV, choose **Add as a separate Apple TV** instead.

The shared planner in `pair::apple_tv` reads `GET /api/devices`. It offers visible
infrared Apple TVs by name and device ID. A matching network host can be reused.
Setup compares addresses as text, so use the saved connection when the same TV
has both a hostname and an IP address. Ambiguous network matches or a port
conflict require review.

- Setup checks the device list again before saving. For a combined device it uses
  `POST /api/device-save` on the infrared ID. The original name, activities and
  remote maps stay in place. Matching commands keep their IDs and infrared codes,
  and use the plugin for control. Learned commands without a match still use IR.
- If the separate network entry already exists, Setup verifies the combined
  device and its commands first. A second save sets `hideOnRemote` and
  `hideInDevicesTab` on the network entry, guarded by `expectedPairHost`. The old
  ID remains available to existing bindings and can still appear in admin tools.
- These two saves are separate. If interrupted, use **Refresh devices**, select
  the combined device to keep, then **Hide network copy**. Avoid simultaneous
  edits in other clients while combining. No device is deleted.
- A different or unknown Apple TV plugin source cannot open this flow.
  Other clients must adopt the shared planner to offer the same choices.

## The checks

- **Free space, before anything is sent:** `fits`: the unpacked size plus 256 KB (the Hub's
  `PLUGIN_FLASH_RESERVE`) against `storage.free_bytes`. An update needs the same room: the Hub
  unpacks it beside the old copy, then swaps them. When it does not fit: `no_room`.
- **Compatibility:** an offer the marketplace marks `compatible: false` shows its reason and no
  Install button.
- **One id, two plugins:** an offer and an installed plugin of the same id are one plugin only
  when `same_source` says so: the repository of their homepages (`github.com/owner/repo`), else
  their authors. Apple TV requires the homepage checks described above. Otherwise the entry is
  `State::OtherSource`: "Installed from another source", the installed plugin's own
  description, no Update, and on a suggested row no role or recommendation
  (`suggested_line` → `None`). Example: our apple-tv-companion (id `apple-tv`) against the
  official apple-tv. `GET /api/plugins` does not report the Hub's `.source.json`, so the
  manifest's `homepage` and `author` are what the apps compare.
- **Sign-in first:** no install is sent without a session; a `SignInOff` answer sends the user
  back to turn it on.
- Each failure is shown with `problem(&Problem, Doing, Device)`, or `no_answer` when the Hub
  could not be reached.

## Pairing help (Matter)

The Matter screen comes after the bridge's install and from its row in the library. The user
picks Apple Home or Google Home (`HomeApp`, Apple first, nothing preselected for good: either
works, and both can share the bridge) and sees that app's steps (`home_steps`), beside the QR code
and the 11-digit setup code. Google Home needs a one-time Developer Console project for this
uncertified bridge (the first Google step says how).

- **The codes:** the bridge prints them only at its first start, so the setup app asks the
  bridge over SSH, with the Hub's owner key: `matter::PAIRING_COMMAND` runs
  `harmony-matter pairing-code` (it changes nothing) and counts the homes. `matter::qr` draws the
  `MT:` text (error correction M, a 4-module light border).
- **Seeing it pair:** the screen runs `HOMES_COMMAND` every few seconds; the homes are rs-matter's
  fabric files in the bridge's state folder, less its own controller fabric.
  `matter::status(before, now)`: `Waiting`, `JustPaired` (more homes than when the screen
  opened), `AlreadyPaired`. Apple Home may count as two.
- **The 15 minutes:** a bridge in no home accepts one for 15 minutes after it starts. The app
  counts them from the start it knows of (its install or its restart); otherwise it says 15
  minutes from the start. `PAIR_AGAIN` restarts the bridge (`api::restart`), which opens them
  again with the same code. A bridge already in a home takes another only from that home app's
  own pairing mode (`pairing_status(AlreadyPaired, _)` says where).
- An update keeps the pairings (`done(Matter, true)`); there is no Matter screen after one.

Mac Setup shows the initial setup text alongside the QR code while the
unpaired bridge is ready. The iOS app can turn that text into both codes
locally with Apple's Matter framework on iOS 17.6 or later. A manual code
alone lacks enough information to reconstruct the original QR. The phone
clears the displayed codes after a minute or when leaving the screen.

### Proposed owner-only recovery on iPhone

Keep initial recovery on the desktop over owner-key SSH for now. The phone
can render a QR code from setup text supplied by the owner. A manual code
alone supports manual entry.

Do not put the initial secret in general plugin status, a public URL or a
WebSocket event. The Hub's ordinary admin role also covers requests when
authentication is disabled and trusted loopback clients
(`payload/source/http_auth.c`). A future recovery operation needs all of the
following before returning any commissioning material.

- Require enabled authentication, a fresh owner proof bound to the specific
  Hub and an encrypted channel authenticated by the client. Reject ordinary
  operator sessions, generic access tokens and unauthenticated clients.
- Require a ready bridge with usable IPv6 and a listening Matter socket.
  Have the bridge confirm zero external fabrics and an active commissioning
  window at the time of retrieval. If any check is unavailable, return status
  only. Use home-app sharing for a commissioned bridge. An expired window
  needs an explicit owner action to reopen.
- Return the sensitive response only to the requesting session, with caching
  disabled. Keep secrets out of logs, analytics, crash reports, screenshots
  and app storage. Clear the display on backgrounding, Hub switch, sign-out,
  commissioning or expiry. Test every refusal with synthetic credentials.

This is a design proposal. No HTTP recovery endpoint ships in this change.

## Changing it together

1. A change to the catalog, a call, a check or a sentence goes into `app/plugins` (and this page),
   on the branch `app/plugins-shared`, first.
2. Both apps merge that branch in the same round: the setup app's `app/desktop-gpui` and the phone
   app's branch. The branch starts from their common history, so merging it brings nothing else.
3. Whoever changes it tells the other app's session what changed and the commit.
4. A screen change in one app that the other should have is written here before it lands.
