// Legacy web UI and the fixed value of a Home Assistant slider or select (docs/API.md 12.4 "Fixed
// values in bindings"): no editor sets one yet, so every editor keeps the value a binding or step
// already has while it still names the same device and command, and drops it for another
// command. The web remote sends a screen button's value with its command.
// Runs in Node with a stand-in DOM: no browser, no Hub.
import assert from 'node:assert/strict';
import { installFakeDom, allowJsonImports, makeChecker } from './webui_fake_dom.mjs';

const { body } = installFakeDom();
await allowJsonImports();
const quietWarn = console.warn;
console.warn = () => {};
const { keptValue } = await import('../android-app/src/app/binding_value.js');
const { HarmonyAppActivitiesEditor } = await import('../android-app/src/app/app_activities_editor.js');
const { HarmonyAppActivitiesSim } = await import('../android-app/src/app/app_activities_sim.js');
const { t: text } = await import('../android-app/src/i18n.js');
const { HarmonyAppRemotesScreen } = await import('../android-app/src/app/app_remotes_screen.js');
const { HarmonyAppRemotesB25 } = await import('../android-app/src/app/app_remotes_b25.js');
const { HarmonyClient } = await import('../android-app/src/api.js');
const { RemoteEngineViews } = await import('../android-app/src/remote/engine_views.js');
console.warn = quietWarn;

const t = makeChecker('Legacy web UI: fixed values of Home Assistant bindings survive an edit');

const el = (tag, cls, value) => {
  const n = document.createElement(tag);
  if (cls) n.className = cls;
  if (value !== undefined) n.value = value;
  return n;
};
function select(cls, value, dataset = {}) {
  const s = el('select', cls);
  const o = el('option', '', value);
  Object.assign(o.dataset, dataset);
  s.appendChild(o);
  s.value = value;
  s.selectedOptions = [o];
  return s;
}
function byId(id, node) {
  node.setAttribute('id', id);
  body.appendChild(node);
  return node;
}

await t.check('keptValue: same device and command keep it, another drops it', () => {
  assert.deepEqual(keptValue({ deviceId: '4', command: 'Input', value: 'HDMI 2' }, '4', 'Input'), { value: 'HDMI 2' });
  assert.deepEqual(keptValue({ targetDevice: '4', command: 'Dim', value: 0.3 }, '4', 'Dim'), { value: 0.3 });
  assert.deepEqual(keptValue({ deviceId: '4', command: 'Input', value: 'HDMI 2' }, '4', 'Volume'), {});
  assert.deepEqual(keptValue({ deviceId: '4', command: 'Input', value: 'HDMI 2' }, '5', 'Input'), {});
  assert.deepEqual(keptValue({ deviceId: '4', command: 'Input' }, '4', 'Input'), {});
  assert.deepEqual(keptValue(null, '4', 'Input'), {});
});

await t.check('activity editor: a step read with a value keeps it when the row is saved again', () => {
  // addSequenceStep stores the value on the row before it draws its controls
  const app = Object.create(HarmonyAppActivitiesEditor.prototype);
  app.inventory = { devices: [{ id: '4', name: 'TV' }] };
  app.deviceCommandsMap = { 4: [{ name: 'Input' }] };
  const cont = byId('actStartStepsList', el('div'));
  const made = [];
  const create = document.createElement;
  document.createElement = (tag) => { const n = create(tag); made.push(n); return n; };
  try {
    app.addSequenceStep('actStartStepsList', 'Command', { type: 'Command', deviceId: '4', command: 'Input', value: 'HDMI 2' });
  } catch (_) { /* the stand-in DOM does not parse the row's markup */ }
  document.createElement = create;
  const row = made.find(n => n.className === 'queue-row');
  assert.ok(row, 'no row was made');
  assert.equal(row.dataset.stepValue, JSON.stringify('HDMI 2'));
  // the row as the browser would have it: same device and command
  row.appendChild(select('step-type-select', 'Command'));
  row.appendChild(select('step-dev-select', '4'));
  row.appendChild(select('step-cmd-select', 'Input'));
  row.appendChild(select('step-press-select', 'tap'));
  cont.appendChild(row);
  assert.deepEqual(app.serializeSequence('actStartStepsList'),
    [{ type: 'Command', deviceId: '4', command: 'Input', value: 'HDMI 2', delay: 0 }]);
  // the command changed in the form: the value was the old command's
  row.querySelector('.step-cmd-select').value = 'Volume';
  row.querySelector('.step-cmd-select').selectedOptions[0].value = 'Volume';
  const steps = app.serializeSequence('actStartStepsList');
  assert.equal(steps[0].command, 'Volume');
  assert.equal('value' in steps[0], false, 'the old command\'s value went with the new one');
  cont.remove();
});

await t.check('activities: an If step (4.6c) goes from the Hub through the editor and back as it came', async () => {
  const step = { type: 'If', when: { deviceId: '9', is: 'on', at: 'start' }, on_unknown: 'else', then: [],
    else: [{ type: 'If', when: { deviceId: '4', is: 'on' }, on_unknown: 'then', else: [],
      then: [{ type: 'Command', deviceId: '4', command: 'Input', value: 'HDMI 2', hold: 300 }] }] };
  const client = Object.create(HarmonyClient.prototype);
  client.request = async (path) => (path === '/api/activities'
    ? { activities: [{ id: '7', name: 'A', startSequence: [step], stopSequence: [structuredClone(step)] }] } : null);
  const [act] = (await client.getActivities()).activities;
  assert.deepEqual([act.startSequence, act.stopSequence], [[step], [step]]);

  const app = Object.create(HarmonyAppActivitiesEditor.prototype);
  app.bindStepButtons = () => {}; // the stand-in DOM does not parse the row's markup
  const cont = byId('actStartStepsList', el('div'));
  app.renderSequenceList('actStartStepsList', act.startSequence);
  assert.equal(cont.children.length, 1);
  assert.equal(/<(select|input)/.test(cont.children[0].innerHTML), false, 'the line has nothing to edit');
  assert.deepEqual(app.serializeSequence('actStartStepsList'), [step]);
  cont.remove();

  // the devices its branches send to are the activity's, that of a condition alone is not
  const remote = Object.create(RemoteEngineViews.prototype);
  const devices = ['4', '9', '5'].map(id => ({ id }));
  assert.deepEqual(remote.getScopeDevices('activity', act, devices).map(d => d.id), ['4']);
});

await t.check('transition preview: an If step is one line without a time, and its branches power their devices', () => {
  const branch = { type: 'If', when: { deviceId: '9', is: 'on' }, on_unknown: 'else', then: [],
    else: [{ type: 'Command', deviceId: '4', command: 'Mute', delay: 700 }] };
  const command = { type: 'Command', deviceId: '4', command: 'Up', delay: 100 };
  const app = Object.create(HarmonyAppActivitiesSim.prototype);
  app.inventory = { devices: [{ id: '4', name: 'TV', powerOnDelay: 0, commands: [{ name: 'PowerOn' }, { name: 'PowerOff' }] },
    { id: '9', name: 'Amp', powerOnDelay: 0, commands: [{ name: 'PowerOn' }, { name: 'PowerOff' }] }] };
  app.activitiesData = { activities: [
    { id: '7', name: 'A', startSequence: [branch, { type: 'Switched' }, branch], stopSequence: [branch, { type: 'Switched' }, branch] },
    { id: '8', name: 'B', startSequence: [command], stopSequence: [] }] };
  const from = el('input', '', '-1'), to = el('input', '', '7');
  const nodes = [byId('previewFromAct', from), byId('previewToAct', to), byId('previewResultsBox', el('div')),
    byId('previewSummary', el('div')), byId('previewTimeline', el('div'))];
  const lines = () => nodes[4].innerHTML.split('class="queue-row"').slice(1);
  const note = text('step_if_note');

  app.simulateActivityTransition();
  let ifs = lines().filter(l => l.includes(note));
  assert.equal(ifs.length, 2, 'the one before the Switched marker and the one after it');
  assert.ok(ifs[0].includes(text('step_type_if')), ifs[0]);
  assert.ok(!nodes[4].innerHTML.includes('Mute') && !nodes[4].innerHTML.includes('undefined'), nodes[4].innerHTML);
  // the device of a branch is the activity's, that of a condition alone is not
  assert.ok(nodes[4].innerHTML.includes('PowerOn') && nodes[4].innerHTML.includes('TV') && !nodes[4].innerHTML.includes('Amp'), nodes[4].innerHTML);

  from.value = '7';
  to.value = '-1';
  app.simulateActivityTransition();
  assert.equal(lines().filter(l => l.includes(note)).length, 2, 'the same when it is left');
  assert.ok(nodes[4].innerHTML.includes('PowerOff'), nodes[4].innerHTML);
  nodes.forEach(n => n.remove());
});

await t.check('activity editor: a step keeps complete, verify and on_fail (4.6) for its command', () => {
  const contract = { complete: 'verified', verify: { condition: 'on', timeout_ms: 20000 }, on_fail: 'retry' };
  const rows = [
    ['Command', { type: 'Command', deviceId: '4', command: 'PowerOn', ...contract }],
    ['Delay', { type: 'Delay', deviceId: '0', command: '', delay: 500, complete: 'timed' }],
  ];
  const app = Object.create(HarmonyAppActivitiesEditor.prototype);
  app.inventory = { devices: [{ id: '4', name: 'TV' }] };
  app.deviceCommandsMap = { 4: [{ name: 'PowerOn' }] };
  const cont = byId('actStartStepsList', el('div'));
  const made = [];
  const create = document.createElement;
  document.createElement = (tag) => { const n = create(tag); made.push(n); return n; };
  for (const [type, step] of rows) {
    try {
      app.addSequenceStep('actStartStepsList', type, step);
    } catch (_) { /* the stand-in DOM does not parse the row's markup */ }
  }
  document.createElement = create;
  const [cmdRow, delayRow] = made.filter(n => n.className === 'queue-row');
  cmdRow.appendChild(select('step-type-select', 'Command'));
  cmdRow.appendChild(select('step-dev-select', '4'));
  cmdRow.appendChild(select('step-cmd-select', 'PowerOn'));
  cmdRow.appendChild(select('step-press-select', 'tap'));
  delayRow.appendChild(select('step-type-select', 'Delay'));
  delayRow.appendChild(el('input', 'step-delay-input', '500'));
  cont.appendChild(cmdRow);
  cont.appendChild(delayRow);
  assert.deepEqual(app.serializeSequence('actStartStepsList'), [
    { type: 'Command', deviceId: '4', command: 'PowerOn', ...contract, delay: 0 },
    { type: 'Delay', deviceId: '0', command: '', delay: 500, complete: 'timed' },
  ]);
  // another command, another kind of step: they were the old one's
  for (const [row, cls, value] of [[cmdRow, '.step-cmd-select', 'PowerOff'], [delayRow, '.step-type-select', 'Switched']]) {
    row.querySelector(cls).value = value;
    row.querySelector(cls).selectedOptions[0].value = value;
  }
  assert.deepEqual(app.serializeSequence('actStartStepsList').map(s => 'complete' in s || 'verify' in s || 'on_fail' in s),
    [false, false]);
  cont.remove();
});

await t.check('power sequence editor: a step stored as device "0" or without one keeps its value', () => {
  // a device's own power steps go to that device whatever deviceId they stored (the migration
  // stores "0"): the row shows the owner, and the value is the owner's command's
  for (const stored of [{ deviceId: '0' }, {}]) {
    const app = Object.create(HarmonyAppActivitiesEditor.prototype);
    app.inventory = { devices: [{ id: '4', name: 'TV' }, { id: '9', name: 'Amp' }] };
    app.deviceCommandsMap = { 4: [{ name: 'Input' }], 9: [{ name: 'Input' }] };
    app.powerSeqOwnerId = '4';
    const cont = byId('powerOnStepsList', el('div'));
    const made = [];
    const create = document.createElement;
    document.createElement = (tag) => { const n = create(tag); made.push(n); return n; };
    try {
      app.addSequenceStep('powerOnStepsList', 'Command', { type: 'Command', command: 'Input', value: 'HDMI 2', ...stored });
    } catch (_) { /* the stand-in DOM does not parse the row's markup */ }
    document.createElement = create;
    const row = made.find(n => n.className === 'queue-row');
    assert.ok(row, 'no row was made');
    // the row as the browser shows it: the owner, locked, and the same command
    row.appendChild(select('step-type-select', 'Command'));
    row.appendChild(select('step-dev-select', '4'));
    row.appendChild(select('step-cmd-select', 'Input'));
    row.appendChild(select('step-press-select', 'tap'));
    cont.appendChild(row);
    app.powerSeqOwnerId = null; // the dialog clears it when it closes; the row keeps its owner
    const steps = app.serializeSequence('powerOnStepsList');
    assert.equal(steps[0].value, 'HDMI 2', `the value of a step stored with ${JSON.stringify(stored)} was dropped`);
    cont.remove();
  }
});

await t.check('key editor: a binding saved again with the same command keeps its value', () => {
  const app = Object.create(HarmonyAppRemotesScreen.prototype);
  app.client = new HarmonyClient();
  const type = byId('remoteActionType', select('', 'command'));
  const dev = byId('remoteTargetDevice', select('', '4'));
  const cmd = byId('remoteTargetCommand', select('', 'Input'));
  app._remoteBtnStage = 'short';
  app._remoteBtnDraft = { type: 'command', action: 'device_cmd', deviceId: '4', command: 'Input', value: 'HDMI 2' };
  assert.equal(app._buildRemoteActionObjFromForm().mapObj.value, 'HDMI 2');
  // the long press stage of a key: its own binding's value
  app._remoteBtnStage = 'longPress';
  app._remoteBtnDraft = { command: 'Mute', longPress: { action: 'device_cmd', deviceId: '4', command: 'Input', value: 0.5 } };
  assert.equal(app._buildRemoteActionObjFromForm().mapObj.value, 0.5);
  // another command chosen: no value
  cmd.value = 'Volume';
  cmd.selectedOptions[0].value = 'Volume';
  assert.equal('value' in app._buildRemoteActionObjFromForm().mapObj, false);
  // a layer toggle keeps the values of its on and off commands
  type.value = 'layer_toggle';
  type.selectedOptions[0].value = 'layer_toggle';
  const on = [byId('remoteTargetLayer', select('', '')), byId('remoteLayerOnDevice', select('', '4')),
    byId('remoteLayerOnCommand', select('', 'Input')), byId('remoteLayerOffDevice', select('', '4')),
    byId('remoteLayerOffCommand', select('', 'Input'))];
  app._remoteBtnStage = 'short';
  app._remoteBtnDraft = { action: 'layer_toggle', on: { deviceId: '4', command: 'Input', value: 'HDMI 1' },
    off: { deviceId: '4', command: 'Input', value: 'HDMI 2' } };
  const built = app._buildRemoteActionObjFromForm().mapObj;
  assert.deepEqual(built.on, { deviceId: '4', command: 'Input', value: 'HDMI 1' });
  assert.deepEqual(built.off, { deviceId: '4', command: 'Input', value: 'HDMI 2' });
  [type, dev, cmd, ...on].forEach(n => n.remove());
});

await t.check('auto-map keeps the value of a key it binds to the same command again', () => {
  const app = Object.create(HarmonyAppRemotesScreen.prototype);
  app.client = new HarmonyClient();
  app.inventory = { devices: [{ id: '4', name: 'TV', commands: [{ name: 'VolumeUp' }, { name: 'Mute' }] }] };
  app.remoteContextMode = 'activity';
  app.remoteSelectedActivityId = '7';
  app.remoteMapData = { activities: { 7: {
    VolumeUp: { type: 'command', action: 'device_cmd', deviceId: '4', command: 'VolumeUp', value: 0.2 },
    Mute: { type: 'command', action: 'device_cmd', deviceId: '9', command: 'Mute', value: 'x' } } } };
  app.updateRemoteButtonStates = () => {};
  app.selectRemoteButton = () => {};
  globalThis.alert = () => {};
  app.applyRemoteAutoMap('4', { VolumeUp: ['VolumeUp'], Mute: ['Mute'] });
  const map = app.remoteMapData.activities[7];
  assert.equal(map.VolumeUp.value, 0.2);
  assert.equal('value' in map.Mute, false, 'another device\'s value was kept');
});

await t.check('Bluetooth remote key dialog: the same command applied again keeps its value', () => {
  const app = Object.create(HarmonyAppRemotesB25.prototype);
  const stored = { action: 'device_cmd', type: 'device_cmd', deviceId: '4', command: 'Input', value: 'HDMI 2',
    longPress: { action: 'device_cmd', deviceId: '4', command: 'Dim', value: 0.3 } };
  app.b25MapData = { activities: { '-1': { home: structuredClone(stored) } } };
  app.updateB25ButtonStates = () => {};
  app.b25SelectedBtn = 'home';
  const nodes = [byId('b25ActivitySelect', select('', '-1')), byId('b25ActionType', select('', 'device_cmd')),
    byId('b25TargetDevice', select('', '4')), byId('b25TargetCommand', select('', 'Input'))];
  const cmd = nodes[3];
  const pick = (name) => { cmd.value = name; cmd.selectedOptions[0].value = name; };
  try {
    // applied again as it is: the press and the long press keep their values
    app._b25Stage = 'short';
    app._b25Draft = structuredClone(stored);
    app.applyB25Mapping();
    assert.equal(app.b25MapData.activities['-1'].home.value, 'HDMI 2');
    assert.equal(app.b25MapData.activities['-1'].home.longPress.value, 0.3);
    // another command chosen, another stage shown, then the same command again: the stored value
    app._b25Draft = structuredClone(stored);
    pick('Volume');
    app._renderB25StageForm = () => {};
    app.switchB25Stage('longPress');
    assert.equal('value' in app._b25Draft, false, 'another command kept the old command\'s value');
    app._b25Stage = 'short';
    pick('Input');
    app.applyB25Mapping();
    assert.equal(app.b25MapData.activities['-1'].home.value, 'HDMI 2');
    // the long press stage: its own stored binding's value
    app._b25Draft = structuredClone(stored);
    app._b25Stage = 'longPress';
    pick('Dim');
    app.applyB25Mapping();
    assert.equal(app.b25MapData.activities['-1'].home.longPress.value, 0.3);
    // another command: no value
    app._b25Draft = structuredClone(stored);
    app._b25Stage = 'short';
    pick('Volume');
    app.applyB25Mapping();
    assert.equal('value' in app.b25MapData.activities['-1'].home, false);
  } finally {
    nodes.forEach(n => n.remove());
  }
});

await t.check('Bluetooth remote auto-map keeps the value of a key it binds to the same command again', () => {
  const app = Object.create(HarmonyAppRemotesB25.prototype);
  app.inventory = { devices: [{ id: '4', name: 'TV', commands: [{ name: 'VolumeUp' }, { name: 'Mute' }] }] };
  app.b25MapData = { activities: { 7: {
    vol_up: { type: 'device_cmd', deviceId: '4', command: 'VolumeUp', value: 0.2 },
    mute: { type: 'device_cmd', deviceId: '9', command: 'Mute', value: 'x' } } } };
  app.updateB25ButtonStates = () => {};
  globalThis.alert = () => {};
  const nodes = [byId('b25PresetBtDevice', select('', '4')), byId('b25ActivitySelect', select('', '7'))];
  try {
    app.autoMapB25Preset();
    const map = app.b25MapData.activities[7];
    assert.equal(map.vol_up.value, 0.2);
    assert.equal('value' in map.mute, false, 'another device\'s value was kept');
  } finally {
    nodes.forEach(n => n.remove());
  }
});

await t.check('web remote slot editor: a button saved again with the same command keeps its value', async () => {
  // the editor's markup is not parsed by the stand-in DOM: its controls are made here and the
  // modal hands them out, so the real save handler runs
  const engine = Object.create(RemoteEngineViews.prototype);
  const stored = { id: 'btn_3', label: 'HDMI 2', deviceId: '4', command: 'Input', value: 'HDMI 2' };
  Object.assign(engine, {
    editMode: true, currentScope: 'activity', currentTarget: { id: '7' },
    availableDevices: [{ id: '4', name: 'TV' }], deviceCommandsMap: { 4: [{ name: 'Input' }, { name: 'Volume' }] },
    activeLayout: { grid: [null, null, null, structuredClone(stored)] },
    updateDOM: () => {}, isRepeatableCommand: () => false
  });
  const modal = byId('buttonEditorModal', el('div'));
  const run = async (command, label) => {
    const controls = {
      '#editBtnDevice': select('', '4'), '#editBtnCommand': select('', command), '#editBtnLabel': el('input', '', label),
      '#editBtnVariant': select('', ''), '#editBtnHoldRepeat': select('', 'auto'), '#btnModalSave': el('button'),
      '#btnModalClose': el('button'), '#btnModalCancel': el('button'), '#btnModalDelete': el('button')
    };
    modal.querySelector = (sel) => controls[sel] || null;
    engine.openSlotEditorModal(engine.activeLayout.grid[3], 3);
    await controls['#btnModalSave'].click();
    return engine.activeLayout.grid[3];
  };
  try {
    assert.equal((await run('Input', 'HDMI 2')).value, 'HDMI 2', 'saved as it is: the value was dropped');
    assert.equal((await run('Input', 'Second input')).value, 'HDMI 2', 'a new label: the value was dropped');
    const other = await run('Volume', 'Volume');
    assert.equal(other.command, 'Volume');
    assert.equal('value' in other, false, 'another command kept the old command\'s value');
  } finally {
    modal.remove();
  }
});

await t.check('web remote: a screen button sends its value with the command', async () => {
  const sent = [];
  const engine = Object.create(RemoteEngineViews.prototype);
  Object.assign(engine, { editMode: false, onSendCallback: async (...a) => { sent.push(a); },
    isRepeatableCommand: () => false,
    // as the inventory gives them (api_activities_devices.js getInventory): the device type, and
    // a Combined device's command transport
    availableDevices: [{ id: '4', name: 'TV', type: 'HomeAssistant' }, { id: '5', name: 'Amp', type: 'IR' },
      { id: '6', name: 'Combo', type: 'Combined' }, { id: '8', name: 'Combo 2', type: 'Combined' },
      { id: '9', name: 'Combo 3', type: 'Combined' }],
    deviceCommandsMap: { 4: [{ name: 'Input' }], 5: [{ name: 'Input' }],
      6: [{ name: 'Dim', transport: 'ha' }, { name: 'Input', transport: 'ir' }],
      8: [{ id: 'c1', name: 'Input', transport: 'ha' }, { id: 'c2', name: 'Input', transport: 'ir' }],
      // ids as the inventory gives commands stored without one: their place in the list
      9: [{ id: 0, name: 'Input', transport: 'ha' }, { id: 1, name: 'Input', transport: 'ir' }] } });
  let press = null;
  engine.attachHoldToRepeat = (node, fn) => { press = fn; return {}; };
  const pressOf = async (btn) => {
    press = null;
    sent.length = 0;
    try { engine.createGridButtonEl(btn, 0); } catch (_) { /* drawing */ }
    assert.ok(press, 'the button had no press handler');
    await press('press');
    return sent[0][3];
  };
  assert.equal((await pressOf({ label: 'HDMI 2', deviceId: '4', command: 'Input', value: 'HDMI 2' })).value, 'HDMI 2');
  assert.equal((await pressOf({ label: 'Dim', deviceId: '6', command: 'Dim', value: 0.3 })).value, 0.3);
  // a value left on a button whose command is not a Home Assistant one is not sent (12.4: it is
  // ignored on every path): a text answered 400 and nothing was sent, an integer went to a plugin
  assert.equal('value' in (await pressOf({ label: 'In', deviceId: '5', command: 'Input', value: 'HDMI 2' })), false,
    'an infrared command got the value');
  assert.equal('value' in (await pressOf({ label: 'In', deviceId: '6', command: 'Input', value: 2 })), false,
    'a Combined device\'s infrared command got the value');
  // a Combined device with an "ha" and an "ir" command of the same name: the button's own
  // pointer decides, as on the Hub (its commandId, else its transport); only a button with
  // neither goes by the name (iranl's re-review of #553)
  assert.equal('value' in (await pressOf({ label: 'In', deviceId: '8', command: 'Input', transport: 'ir', value: 'HDMI 2' })),
    false, 'a button with transport ir got the value of the same name\'s ha command');
  assert.equal('value' in (await pressOf({ label: 'In', deviceId: '8', command: 'Input', commandId: 'c2', value: 'HDMI 2' })),
    false, 'a button pointing at the ir command by id got the value');
  assert.equal((await pressOf({ label: 'In', deviceId: '8', command: 'Input', transport: 'ha', value: 'HDMI 2' })).value, 'HDMI 2');
  assert.equal((await pressOf({ label: 'In', deviceId: '8', command: 'Input', commandId: 'c1', value: 'HDMI 2' })).value, 'HDMI 2');
  assert.equal((await pressOf({ label: 'In', deviceId: '8', command: 'Input', value: 'HDMI 2' })).value, 'HDMI 2');
  // a place in the list is no stored id: the Hub finds no command by it and goes by the name
  assert.equal((await pressOf({ label: 'In', deviceId: '9', command: 'Input', commandId: '1', value: 'HDMI 2' })).value,
    'HDMI 2', 'a list place taken as a command id');
  // a HomeAssistant device sends every command to Home Assistant, whatever the button's transport
  assert.equal((await pressOf({ label: 'In', deviceId: '4', command: 'Input', transport: 'ir', value: 'HDMI 2' })).value, 'HDMI 2');
  // and the client puts it in the request
  const client = new HarmonyClient();
  let wsBody = null;
  client.isWsConnected = () => true;
  client.sendWsCommand = async (a, b) => { wsBody = b; return { ok: true }; };
  await client.sendCommand('4', 'Input', 'press', { value: 'HDMI 2' });
  assert.equal(wsBody.value, 'HDMI 2');
  let restBody = null;
  client.isWsConnected = () => false;
  client.postJson = async (p, b) => { restBody = b; return { ok: true }; };
  await client.sendCommand('4', 'Dim', 'tap', { value: 0.4 });
  assert.equal(restBody.value, 0.4);
});

t.finish();
