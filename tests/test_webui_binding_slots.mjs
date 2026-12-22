// Legacy UI key editors (android-app/src/app/app_remotes_screen.js for the RF remotes,
// app_remotes_b25.js for the Bluetooth remote): a binding keeps the command slot it names
// (docs/API.md 3.10: commandId, transport, plugin), and the editor finds the command of a binding
// as the Hub does (find_device_command() in payload/source/device_cmd_find.h):
// - a key reopened and saved picks its command by id, else by name (without case) with its
//   transport and plugin, else by name (it took the first command of that name: a plugin binding
//   came back as IR)
// - a plugin command's plugin is the one the Hub finds (device_command_plugin_id(): the command's
//   plugin, else the PLUGIN:<id>: of its code): the Hub stores no plugin on most plugin commands,
//   so the commands here come from getInventory() in the form GET /api/inventory has them
// - auto-map binds the command it found with its id, transport and plugin
// - a device page's list made from the device's commands (shown, copied at its first edit, or by
//   Add) keeps each command's id, transport and plugin (hub_rf sends the default list by index with
//   the id), and such a copy left as it is still counts as the default one
// - the screen button list selects the command a button names
// - the Bluetooth remote's editor does the same, and keeps Save off after a failed read of its map
// Runs in Node with a stand-in DOM and a stubbed fetch: no browser, no Hub.
import assert from 'node:assert/strict';
import { installFakeDom, allowJsonImports, makeChecker, tick } from './webui_fake_dom.mjs';

const { body } = installFakeDom();
await allowJsonImports();
const quietWarn = console.warn;
console.warn = () => {};

// A Combined TV as the Hub stores it: Power on IR and on its plugin, Play on two plugins. The
// plugin commands carry their plugin in their code only, as on a real Hub; one has it as a field.
const HUB_TV = {
  id: '5', name: 'TV', type: 'Combined', transports: ['ir', 'plugin'], plugin: 'samsung-tv',
  plugins: { 'samsung-tv': {}, kodi: {} }, commands: [
    { id: 'c1', name: 'Power', transport: 'ir', keyCode: '0000 006D 0022', raw: '0000 006D 0022' },
    { id: 'c2', name: 'Power', transport: 'plugin', keyCode: 'PLUGIN:samsung-tv:PowerOn', raw: 'PLUGIN:samsung-tv:PowerOn' },
    { id: 'c3', name: 'Play', transport: 'plugin', keyCode: 'PLUGIN:kodi:Play', raw: 'PLUGIN:kodi:Play' },
    { id: 'c4', name: 'Play', transport: 'plugin', keyCode: 'PLUGIN:samsung-tv:Play', raw: 'PLUGIN:samsung-tv:Play' },
    { id: 'c5', name: 'VolumeUp', transport: 'plugin', plugin: 'samsung-tv', keyCode: 'VolUp', raw: 'VolUp' },
    { id: 'c6', name: 'VolumeUp', transport: 'ir', keyCode: '0000 006D 0011', raw: '0000 006D 0011' }
  ]
};
// the plugin the Hub sends each command to
const PLUGIN_OF = { c1: undefined, c2: 'samsung-tv', c3: 'kodi', c4: 'samsung-tv', c5: 'samsung-tv', c6: undefined };

let btMapReply = { status: 200, body: { ok: true, remote: { name: 'Homatics B25', bdaddr: '' }, activities: {} } };
const posts = [];
globalThis.fetch = async (url, opts = {}) => {
  const path = String(url).replace(/^https?:\/\/[^/]+/, '');
  if (opts.method === 'POST') posts.push(path);
  if (path.startsWith('/api/inventory')) return new Response(JSON.stringify({ devices: [HUB_TV] }), { status: 200 });
  if (path.startsWith('/api/remote-mapping')) return new Response(JSON.stringify(btMapReply.body), { status: btMapReply.status });
  return new Response('{"ok":true}', { status: 200 });
};

const t = makeChecker('Web UI key editor: command slots of bindings');

const { HarmonyAppRemotesScreen } = await import('../android-app/src/app/app_remotes_screen.js');
const { HarmonyClient } = await import('../android-app/src/api.js');
const { t: t18n } = await import('../android-app/src/i18n.js');
const INVENTORY = await new HarmonyClient().getInventory();
const TV = INVENTORY.devices[0];

function el(tag, id) {
  const e = document.createElement(tag);
  e.setAttribute('id', id);
  body.appendChild(e);
  return e;
}

function app() {
  const a = Object.create(HarmonyAppRemotesScreen.prototype);
  a.client = new HarmonyClient();
  a.inventory = INVENTORY;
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

await t.check('inventory: the commands as the Hub has them, the field plugin kept', async () => {
  assert.equal(TV.commands[1].plugin, undefined, 'a plugin command in its code only');
  assert.equal(TV.commands[4].plugin, 'samsung-tv', 'a plugin command with the field');
});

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

await t.check('key editor: names match without case, as on the Hub', async () => {
  assert.deepEqual(slotOf(reopen(bound('power', { transport: 'plugin', plugin: 'samsung-tv' }))),
    { commandId: 'c2', transport: 'plugin', plugin: 'samsung-tv' });
  assert.deepEqual(slotOf(reopen(bound('PLAY'))), { commandId: 'c3', transport: 'plugin', plugin: 'kodi' });
});

await t.check('key editor: a plugin alone picks the command of that plugin', async () => {
  assert.deepEqual(slotOf(reopen(bound('Play', { plugin: 'samsung-tv' }))),
    { commandId: 'c4', transport: 'plugin', plugin: 'samsung-tv' });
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
    { commandId: c.id, transport: c.transport, plugin: PLUGIN_OF[c.id] }, `button ${i} (${c.name})`));
});

// The command each screen button row of the list selects (data-cmd-id of its selected option)
function selectedCommands(html) {
  return [...html.matchAll(/<select class="form-control screen-btn-cmd"[^>]*>([\s\S]*?)<\/select>/g)].map(m => {
    const opt = [...m[1].matchAll(/<option([^>]*)>/g)].find(o => /\sselected\b/.test(o[1]));
    return opt ? (opt[1].match(/data-cmd-id="([^"]*)"/) || [])[1] : null;
  });
}

function renderList(a) {
  const list = el('div', 'remoteScreenButtonsList');
  const prev = el('div', 'remoteScreenPreview');
  a.renderRemoteScreenButtons();
  const html = list.innerHTML;
  list.remove();
  prev.remove();
  return html;
}

await t.check('device page: the list shown before any edit (the one its first edit copies) names each command', async () => {
  const a = app();
  a.remoteContextMode = 'device';
  a.remoteSelectedDeviceId = '5';
  const html = renderList(a);
  assert.deepEqual(selectedCommands(html), TV.commands.map(c => c.id));
  assert.match(html, /data-cmd-id="c2" data-tr="plugin" data-plug="samsung-tv"/, 'an option names the plugin found in the code');
});

await t.check('screen button list: a button selects the command its slot names', async () => {
  const a = app();
  a.remoteMapData.activities['10'] = { screen_buttons: [
    { label: 'TV on', deviceId: '5', command: 'Power', transport: 'plugin', plugin: 'samsung-tv' },
    { label: 'Play', deviceId: '5', command: 'Play', transport: 'plugin', plugin: 'samsung-tv' },
    { label: 'Vol', deviceId: '5', command: 'VolumeUp', commandId: 'c6' },
    { label: 'On', deviceId: '5', command: 'power' }
  ] };
  assert.deepEqual(selectedCommands(renderList(a)), ['c2', 'c4', 'c6', 'c1']);
});

await t.check('device page: such a copy left as it is still counts as the default list', async () => {
  const copy = with_ => TV.commands.map(c => ({ label: c.name, deviceId: '5', command: c.name, icon: '', ...with_(c) }));
  const a = app();
  a.remoteMapData.devices['5'] = { screen_buttons: copy(c => ({ commandId: c.id, transport: c.transport, ...(PLUGIN_OF[c.id] ? { plugin: PLUGIN_OF[c.id] } : {}) })) };
  a.pruneDefaultDeviceScreenButtons();
  assert.equal(a.remoteMapData.devices['5'], undefined, 'the copy with the commands\' own slots was kept');
  a.remoteMapData.devices['5'] = { screen_buttons: copy(() => ({})) };
  a.pruneDefaultDeviceScreenButtons();
  assert.equal(a.remoteMapData.devices['5'], undefined, 'a copy saved before (names only) was kept');
  a.remoteMapData.devices['5'] = { screen_buttons: copy(c => (c.id === 'c1' ? { commandId: 'c2' } : {})) };
  a.pruneDefaultDeviceScreenButtons();
  assert.ok(a.remoteMapData.devices['5'], 'a button bound to another command of the name was dropped');
});

// ── The Bluetooth remote's editor (app_remotes_b25.js) ──

function b25() {
  const a = app();
  a.b25MapData = { remote: { name: 'Homatics B25', bdaddr: '' }, activities: {} };
  a.b25SelectedBtn = 'power';
  return a;
}

await t.check('unpairing the Bluetooth remote drops its address from the map Save All posts', async () => {
  const a = b25();
  const unpairBtn = el('button', 'b25UnpairBtn');
  const modal = [el('div', 'confirmModal'), el('button', 'btnConfirmOk'), el('button', 'btnConfirmCancel')];
  const log = el('div', 'b25PairLog');
  const addr = '11:22:33:44:55:66';
  a.b25MapData = { bdaddr: addr, remote: { name: 'Homatics B25', bdaddr: addr }, activities: { '-1': { power: { action: 'activity_stop' } } } };
  let unpaired = 0;
  a.client = { unpairBtRemote: async () => { unpaired++; }, getBtRemotePairStatus: async () => ({ state: 'standby' }) };
  a.updateB25StatusUI({ bdaddr: addr });
  assert.equal(unpairBtn.style.display, '');
  const refused = a.unpairB25Remote();
  await tick();
  modal[2].click();
  await refused;
  assert.equal(unpaired, 0, 'unpaired without a confirmation');
  assert.equal(a.b25MapData.remote.bdaddr, addr);
  const asked = a.unpairB25Remote();
  await tick();
  modal[1].click();
  await asked;
  assert.equal(unpaired, 1);
  assert.deepEqual(a.b25MapData, { remote: { name: 'Homatics B25' }, activities: { '-1': { power: { action: 'activity_stop' } } } });
  assert.equal(unpairBtn.style.display, 'none');
  assert.equal(log.textContent, t18n('b25_unpaired'));
  [unpairBtn, log, ...modal].forEach(e => e.remove());
});

await t.check('a failed unpair keeps the address and says so; no unpair while Bluetooth is off', async () => {
  const a = b25();
  const unpairBtn = el('button', 'b25UnpairBtn');
  const log = el('div', 'b25PairLog');
  const modal = [el('div', 'confirmModal'), el('button', 'btnConfirmOk'), el('button', 'btnConfirmCancel')];
  const addr = '11:22:33:44:55:66';
  a.b25MapData = { remote: { name: 'Homatics B25', bdaddr: addr }, activities: {} };
  a.client = { unpairBtRemote: async () => { throw new Error('HTTP 500'); }, getBtRemotePairStatus: async () => ({ state: 'ready' }) };
  a.updateB25StatusUI({ bdaddr: addr, running: true });
  assert.equal(unpairBtn.disabled, false);
  const asked = a.unpairB25Remote();
  await tick();
  modal[1].click();
  await asked;
  assert.equal(a.b25MapData.remote.bdaddr, addr);
  assert.match(log.textContent, /HTTP 500/);
  assert.equal(unpairBtn.disabled, false, 'the button is not offered again');
  a.updateB25StatusUI({ bdaddr: addr, running: false });
  assert.equal(unpairBtn.disabled, true, 'unpair offered while hub_btstack does not run');
  [unpairBtn, log, ...modal].forEach(e => e.remove());
});

await t.check('Save All of the Bluetooth remote posts the remote the Hub has paired now', async () => {
  const a = b25();
  const activities = { '-1': { power: { action: 'activity_stop' } } };
  a.b25MapData = { bdaddr: 'old', remote: { name: 'Homatics B25', bdaddr: 'old' }, activities };
  let posted;
  a.client = {
    getRemoteMappings: async () => ({ remote: { name: 'Homatics B25', bdaddr: 'new' }, activities: {} }),
    saveRemoteMappings: async m => { posted = m; }
  };
  await a.saveAllB25Mappings();
  assert.deepEqual(posted, { remote: { name: 'Homatics B25', bdaddr: 'new' }, activities });
});

// Opens binding in the B25 key editor's form and builds it back from the form unchanged
function reopenB25(binding) {
  const a = b25();
  const typeSel = el('select', 'b25ActionType');
  for (const v of ['unmapped', 'device_cmd']) {
    const o = document.createElement('option');
    o.value = v;
    typeSel.appendChild(o);
  }
  const devSel = el('select', 'b25TargetDevice');
  const o = document.createElement('option');
  o.value = TV.id;
  devSel.appendChild(o);
  devSel.value = TV.id;
  const cmdSel = el('select', 'b25TargetCommand');
  a._b25Stage = 'short';
  a._b25Draft = JSON.parse(JSON.stringify(binding));
  a._renderB25StageForm(a._b25Draft);
  typeSel.value = 'device_cmd';
  parseOptions(cmdSel);
  cmdSel.value = cmdSel.selectedOptions[0]?.value;
  a._stashB25StageForm();
  [typeSel, devSel, cmdSel].forEach(e => e.remove());
  return a._b25Draft;
}

const b25Bound = (command, extra = {}) => ({ action: 'device_cmd', type: 'device_cmd', deviceId: '5', command, ...extra });

await t.check('B25 editor: a plugin binding without an id comes back as the plugin command, not IR', async () => {
  assert.deepEqual(slotOf(reopenB25(b25Bound('Power', { transport: 'plugin', plugin: 'samsung-tv' }))),
    { commandId: 'c2', transport: 'plugin', plugin: 'samsung-tv' });
  assert.deepEqual(slotOf(reopenB25(b25Bound('Play', { transport: 'plugin', plugin: 'samsung-tv' }))),
    { commandId: 'c4', transport: 'plugin', plugin: 'samsung-tv' });
  assert.deepEqual(slotOf(reopenB25(b25Bound('VolumeUp', { commandId: 'c6' }))),
    { commandId: 'c6', transport: 'ir', plugin: undefined });
});

await t.check('B25 auto-map: the bound command keeps its id, transport and plugin', async () => {
  const a = b25();
  const tgt = el('select', 'b25PresetBtDevice');
  const o = document.createElement('option');
  o.value = '5';
  tgt.appendChild(o);
  tgt.value = '5';
  const act = el('select', 'b25ActivitySelect');
  const ao = document.createElement('option');
  ao.value = '10';
  act.appendChild(ao);
  act.value = '10';
  a.updateB25ButtonStates = () => {};
  globalThis.alert = () => {};
  a.autoMapB25Preset();
  [tgt, act].forEach(e => e.remove());
  const m = a.b25MapData.activities['10'];
  assert.deepEqual(slotOf(m.power), { commandId: 'c1', transport: 'ir', plugin: undefined });
  assert.deepEqual(slotOf(m.vol_up), { commandId: 'c5', transport: 'plugin', plugin: 'samsung-tv' });
});

await t.check('B25 editor: after a failed read of the map, Save stays off and saves nothing', async () => {
  const a = b25();
  const saveBtn = el('button', 'b25SaveAllBtn');
  a.selectB25Button = () => {};
  a.updateB25ButtonStates = () => {};
  a.updateB25StatusUI = () => {};
  a.client.getBtRemotePairStatus = async () => null;
  btMapReply = { status: 500, body: { ok: false, error: 'The stored Bluetooth remote map is 300000 bytes' } };
  await a.loadRemotesView();
  clearInterval(a._b25PollTimer);
  assert.ok(a.b25MapLoadError, 'the error is kept');
  assert.equal(saveBtn.disabled, true, 'Save is off');
  const before = posts.length;
  await a.saveAllB25Mappings();
  assert.equal(posts.length, before, 'nothing posted');
  btMapReply = { status: 200, body: { ok: true, remote: { name: 'Homatics B25', bdaddr: '' }, activities: { '10': {} } } };
  await a.loadRemotesView();
  clearInterval(a._b25PollTimer);
  assert.equal(a.b25MapLoadError, null);
  assert.equal(saveBtn.disabled, false, 'a read that works turns it on again');
  await a.saveAllB25Mappings();
  assert.ok(posts.slice(before).some(p => p.startsWith('/api/remote-mapping-save')), 'and Save writes the map');
  saveBtn.remove();
});

console.warn = quietWarn;
t.finish();
