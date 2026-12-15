// Legacy UI key editor (android-app/src/app/app_remotes_screen.js): a binding keeps the command
// slot it names (docs/API.md 3.10: commandId, transport, plugin), as the new app's button map does
// (app/ui/src/features/settings/remotes/button-map.ts):
// - a key reopened and saved picks its command by id, else by name with its transport and plugin,
//   else by name (it took the first command of that name: a plugin binding came back as IR)
// - auto-map binds the command it found with its id, transport and plugin
// - a device page's list made from the device's commands (the first edit of it) keeps each
//   command's id, transport and plugin (hub_rf sends the default list by index with the id), and
//   such a copy left as it is still counts as the default one
// Runs in Node with a stand-in DOM and a stubbed fetch: no browser, no Hub.
import assert from 'node:assert/strict';
import { installFakeDom, allowJsonImports, makeChecker } from './webui_fake_dom.mjs';

const { body } = installFakeDom();
await allowJsonImports();
const quietWarn = console.warn;
console.warn = () => {};
globalThis.fetch = async () => new Response('{"ok":true}', { status: 200 });

const t = makeChecker('Web UI key editor: command slots of bindings');

// A Combined TV: Power on IR and on its plugin, Play on two plugins
const TV = {
  id: '5', name: 'TV', type: 'Combined', commands: [
    { id: 'c1', name: 'Power', transport: 'ir' },
    { id: 'c2', name: 'Power', transport: 'plugin', plugin: 'samsung-tv' },
    { id: 'c3', name: 'Play', transport: 'plugin', plugin: 'kodi' },
    { id: 'c4', name: 'Play', transport: 'plugin', plugin: 'samsung-tv' },
    { id: 'c5', name: 'VolumeUp', transport: 'plugin', plugin: 'samsung-tv' },
    { id: 'c6', name: 'VolumeUp', transport: 'ir' }
  ]
};

const { HarmonyAppRemotesScreen } = await import('../android-app/src/app/app_remotes_screen.js');
const { HarmonyClient } = await import('../android-app/src/api.js');

function el(tag, id) {
  const e = document.createElement(tag);
  e.setAttribute('id', id);
  body.appendChild(e);
  return e;
}

function app() {
  const a = Object.create(HarmonyAppRemotesScreen.prototype);
  a.client = new HarmonyClient();
  a.inventory = { devices: [TV] };
  a.activitiesData = { activities: [{ id: '10', name: 'Watch TV' }] };
  a.remoteMapData = { activities: {}, devices: {} };
  a.remoteContextMode = 'activity';
  a.remoteSelectedActivityId = '10';
  return a;
}

// The browser parses the options the editor writes as HTML; the stand-in DOM does not
function parseOptions(sel) {
  sel.selectedOptions = [];
  for (const m of sel.innerHTML.matchAll(/<option([^>]*)>/g)) {
    const attr = name => (m[1].match(new RegExp(`${name}="([^"]*)"`)) || [])[1] || '';
    const o = document.createElement('option');
    o.value = attr('value');
    o.dataset = { cmdId: attr('data-cmd-id'), tr: attr('data-tr'), plug: attr('data-plug') };
    sel.appendChild(o);
    if (/\sselected\b/.test(m[1])) sel.selectedOptions.push(o);
  }
}

// Opens binding in the key editor's form and builds it back from the form unchanged
function reopen(binding) {
  const a = app();
  const typeSel = el('select', 'remoteActionType');
  for (const v of ['none', 'command']) {
    const o = document.createElement('option');
    o.value = v;
    typeSel.appendChild(o);
  }
  const devSel = el('select', 'remoteTargetDevice');
  const o = document.createElement('option');
  o.value = TV.id;
  devSel.appendChild(o);
  const cmdSel = el('select', 'remoteTargetCommand');
  a._remoteBtnStage = 'short';
  a._remoteBtnDraft = JSON.parse(JSON.stringify(binding));
  a._renderRemoteBtnStageForm(a._remoteBtnDraft);
  parseOptions(cmdSel);
  const { mapObj } = a._buildRemoteActionObjFromForm();
  [typeSel, devSel, cmdSel].forEach(e => e.remove());
  return mapObj;
}

const bound = (command, extra = {}) => ({ type: 'command', action: 'device_cmd', deviceId: '5', command, ...extra });
const slotOf = b => ({ commandId: b?.commandId, transport: b?.transport, plugin: b?.plugin });

await t.check('key editor: a plugin binding without an id comes back as the plugin command, not IR', async () => {
  const b = reopen(bound('Power', { transport: 'plugin', plugin: 'samsung-tv' }));
  assert.deepEqual(slotOf(b), { commandId: 'c2', transport: 'plugin', plugin: 'samsung-tv' });
});

await t.check('key editor: the plugin picks one of two plugin commands of the same name', async () => {
  const b = reopen(bound('Play', { transport: 'plugin', plugin: 'samsung-tv' }));
  assert.deepEqual(slotOf(b), { commandId: 'c4', transport: 'plugin', plugin: 'samsung-tv' });
});

await t.check('key editor: the id still wins, a bare name still takes the first of that name', async () => {
  assert.deepEqual(slotOf(reopen(bound('Power', { commandId: 'c2', transport: 'ir' }))),
    { commandId: 'c2', transport: 'plugin', plugin: 'samsung-tv' });
  assert.deepEqual(slotOf(reopen(bound('Power'))), { commandId: 'c1', transport: 'ir', plugin: undefined });
});

await t.check('auto-map: the bound command keeps its id, transport and plugin', async () => {
  const a = app();
  const preset = el('select', 'remotePresetDevice');
  const o = document.createElement('option');
  o.value = '5';
  preset.appendChild(o);
  preset.value = '5';
  a.autoMapRemotePreset();
  preset.remove();
  const m = a.remoteMapData.activities['10'];
  assert.equal(m.VolumeUp?.command, 'VolumeUp');
  assert.deepEqual(slotOf(m.VolumeUp), { commandId: 'c5', transport: 'plugin', plugin: 'samsung-tv' });
});

await t.check('device page: the list made from the device\'s commands keeps each command\'s id, transport, plugin', async () => {
  const a = app();
  a.remoteContextMode = 'device';
  a.remoteSelectedDeviceId = '5';
  a.addRemoteScreenButton();
  const list = a.remoteMapData.devices['5'].screen_buttons;
  assert.equal(list.length, TV.commands.length + 1);
  TV.commands.forEach((c, i) => assert.deepEqual(slotOf(list[i]),
    { commandId: c.id, transport: c.transport, plugin: c.plugin }, `button ${i} (${c.name})`));
});

await t.check('device page: such a copy left as it is still counts as the default list', async () => {
  const copy = with_ => TV.commands.map(c => ({ label: c.name, deviceId: '5', command: c.name, icon: '', ...with_(c) }));
  const a = app();
  a.remoteMapData.devices['5'] = { screen_buttons: copy(c => ({ commandId: c.id, transport: c.transport, ...(c.plugin ? { plugin: c.plugin } : {}) })) };
  a.pruneDefaultDeviceScreenButtons();
  assert.equal(a.remoteMapData.devices['5'], undefined, 'the copy with the commands\' own slots was kept');
  a.remoteMapData.devices['5'] = { screen_buttons: copy(() => ({})) };
  a.pruneDefaultDeviceScreenButtons();
  assert.equal(a.remoteMapData.devices['5'], undefined, 'a copy saved before (names only) was kept');
  a.remoteMapData.devices['5'] = { screen_buttons: copy(c => (c.id === 'c1' ? { commandId: 'c2' } : {})) };
  a.pruneDefaultDeviceScreenButtons();
  assert.ok(a.remoteMapData.devices['5'], 'a button bound to another command of the name was dropped');
});

console.warn = quietWarn;
t.finish();
