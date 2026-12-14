# Map remote buttons in Setup and Companion

Connect as a Hub administrator. Under **Remotes**, choose **Map buttons** on
a paired PS3 Blu-ray remote in either app. Companion also supports the Harmony
radio handsets. In the demo, changes stay in memory.

1. Click a button on the photo. Green dots show assignments. Editing and
   saving send no equipment commands. Physical presses still run the saved map.
2. Under **When this button works**, choose **Default** or an activity that
   should override it. For example, choose **Default**, click the **PS** key,
   then choose **Activities → Start Movie night**. No console is required.
3. Click **Red**, then **Matter buttons → Button 2**. In your home app,
   assign a scene or automation to that bridge button. Any other input using
   the same Matter button will trigger the same automation. To change what
   Red does during Movie night, select that activity and pick another target.
4. **Devices** lets you send a device command instead. **Reset button**
   removes the selected assignment. A default or older shared mapping may
   then apply.
5. Choose **Save to Hub**. The app checks the input, inventory, activities
   and map again before writing, then reads back the result. If a save is
   unconfirmed, reopen the editor before retrying. The Hub saves whole maps.
   Avoid concurrent edits.

Matter choices require the running bridge and its button commands. With
remote keys enabled, a compatible bridge checks for paired inputs at startup.
Older bridges may need a Harmony handset with smart-home keys before buttons
appear. The editor never creates a Matter device or sets up home automations.

## Harmony handsets in desktop Companion

Select **Default** or an activity, choose a physical key, then select **Matter**.
For example, in **Try demo**, open the Harmony Companion, choose **Light 2**
(HA2) and assign **Button 1 · Reading lights**. Under **Movie night**, assign
**Button 2 · Curtains** instead. **Reset button** on that activity returns to
the inherited Reading lights assignment. The demo never contacts a bridge.

The button labels come from the device inventory. A missing or stopped bridge
prevents new Matter assignments. Existing ones remain visible and you can
still edit other keys. The bridge is excluded from **When browsing a device**
because its buttons trigger home automations.

## Android and browser RF mapping

With an administrator account, open a Harmony remote and choose a key in
the default or activity context. On Android and the Hub web interface,
select **Matter** under **Action Type**, then pick a bridge button. The
modular browser editor lists available Matter buttons directly in the
action menu. Review and save the assignments. Choosing a button never
executes the automation.

These choices use the bridge and inventory captured when opening the map.
Reopen after changing bridge settings or if the Hub cannot confirm a save.
These editors do not include the native PS3 photographic mapper.

## Touchscreen devices

On an Elite or Ultimate family handset, choose a device under **When browsing
a device**. Commands mapped here apply while that device is open. The Hub
routes these buttons to that device. Use activity overrides for cross-device
control. The dedicated Off key keeps its built-in behavior.

**On screen** and **Hidden** toggle commands in that device's list. A hard
key assignment takes precedence, including automatic matches such as Volume
Mute and Mute. Unbinding restores previously visible rows when no other key
uses them. Previously hidden commands stay hidden. Assigning a command never
deletes it from the equipment, from Companion, or from other handsets.

The drawing previews the first items in the list. After saving, use the Hub's
**Push settings** action to sync the handset. The mapper does not initiate a
sync or a firmware update. Companion and Smart Control handsets get button
assignments only. PS3 mappings have no touchscreen list.

## Input plugin contract

Each new [remote input plugin](PLUGINS.md#remote-input-plugins) must supply
a PNG and an artwork.json with one unique hotspot per event. Use the
[PS3 example](../plugins/ps3-bd-remote/artwork.json). Coordinates are
integer button centres measured from the upper left on the declared logical
canvas (170 × 690 for this remote). The event names must match the values
of remote_definition.buttons exactly. The mapper field under remote_definition
for this image looks like this.

~~~json
{
  "version": 1,
  "image": "2c73f0ca9bb5bd5364d181706339d00a680a27867dd8a0b9cc3fb352f6539224",
  "labels": { "play": "Play", "select": "Enter" },
  "setup_steps": ["Wake the remote.", "Choose a button to assign."]
}
~~~

The image field and artwork.json sha256 must match the PNG's lowercase
SHA-256 digest. The packer checks the supplied image (maximum 512 KiB)
and hotspots. It emits desktop artwork separately from the manifest-only
Hub archive. Desktop builds verify and embed the reviewed image offline.
The Hub checks the registered digest on new installs. Already installed
PS3 1.0.0 profiles can still use the registered photo.

Only ps3-bd-remote on bluetooth-bd-v1 is registered today. A new input needs
a reviewed transport and artwork registration. The client chooses the
binding namespace, actions and save route. Plugins cannot provide code or
image URLs. The shared parser allows up to 64 unique events, labels of up
to 64 UTF-8 bytes and six setup steps of up to 180 bytes each.

## Compatibility

- New Bluetooth builds advertise bd_remote.scoped_mapping in GET /api/bt-status.
  Within the existing Bluetooth activity map, the Hub looks up ps3:<button>
  for the current activity, then the Sony default, then the original shared
  activity and default. Raw event names and BLE lookups stay unchanged.
  Device bindings carry commandId, transport and plugin when present.
- A legacy Hub can still use its original map with a single PS3 input.
  Companion warns that a future BLE input would share that map, refuses
  shared editing with another paired input, and disables ambiguous commands
  and legacy direct Bluetooth device targets. A Hub daemon update alone
  does not upgrade hub_btstack.
- RF maps save to the selected slot only. Device screen choices use the
  existing screen_buttons array. The mapper retains displaced rows in
  mapper_held and manually hidden rows in mapper_hidden to preserve
  custom labels, icons and selectors. Restored rows return at the end.
- Changing an activity's hardware bindings leaves custom activity screens,
  layers and sequences in place. Screen filtering applies to the handset's
  device list only. See [Apple mapper](APPLE_INPUT_MAPPER.md) for the Apple integration.

## Building the shared editor

For an isolated build, retain the repository layout. Alongside the desktop and
workspace crates, include the following inputs.

- app/input-editor with its own Cargo.lock and include/ directory (hng_input.h
  and module.modulemap), app/input_art_build.rs,
  app/apple_library_build.rs and app/matter_targets.rs
- app/hub-account, app/apple-passwords, app/remotes, app/plugins and the
  desktop model, mapper, demo sources, fixtures and assets
- app/gpui-ios/assets/products/*.png and plugins/ps3-bd-remote including
  artwork.json, manifest.json, pack.py and bundled.h
- tests/fixtures including activity-reconnect.json and hub_ram.json

Run these offline checks from the repository root after caching dependencies.

~~~sh
python -B plugins/ps3-bd-remote/pack.py
cargo test --offline --locked --manifest-path app/input-editor/Cargo.toml --lib
cargo test --offline --locked --manifest-path app/desktop/Cargo.toml --features owner-setup,companion --lib --bins
~~~

The [Apple editor](APPLE_INPUT_MAPPER.md) and desktop mapper share the
binding and photo definitions. Setup on Windows and Linux maps the PS3 input.
Use Companion for Harmony RF button and touchscreen edits on those systems.
The Hub browser's B25 controls do not expose the PS3 photo editor or its
activity-specific Matter assignments. Check the Bluetooth capability on
the actual Hub before reviewing legacy shared mappings.

## Save protection

Setup and Companion retain the Hub ID independently of RAM measurements.
The mapper compares the handset, plugin state, devices, activities and original
map before saving. It checks the Hub ID and administrator role again immediately
before the write. It accepts only a JSON boolean true for the ok field, then
compares the entire saved map and rechecks the Hub ID. If the result is
uncertain, reopen the editor to read the stored settings before editing again.

Both browser builds use web-shared/map_guard.mjs. Include web-shared when
building either browser in isolation. The browser keeps its snapshot in
memory. When copying slots, the read-back check accounts for screen controls
removed by the Hub on a screenless target. B25 edits preserve PS3 assignments.
Activity and device edits also check the selected Hub and administrator access.
These checks require an identifiable Hub and an administrator response.

The Hub still accepts a whole map in a separate request. A change after the
final status response can race the write. A mismatch detected during read-back
cannot undo a write. Closing that interval requires a firmware operation that
checks the expected Hub ID and map revision as part of applying the change.
Avoid concurrent edits. No firmware change is needed for the client checks.

Run the client regression with Node from the repository root.

~~~sh
node tests/test_webui_map_identity.mjs
~~~
