import assert from 'node:assert/strict';
import { installFakeDom, allowJsonImports, makeChecker } from './webui_fake_dom.mjs';

const { body } = installFakeDom();
await allowJsonImports();
const t = makeChecker('Web UI (android-app): Phase 2 buttons, key layers & device command macros');

const { HarmonyAppDevicesStudio } = await import('../android-app/src/app/app_devices_studio.js');
const { HarmonyAppRemotesRf } = await import('../android-app/src/app/app_remotes_rf.js');
const { HarmonyAppRemotesScreen } = await import('../android-app/src/app/app_remotes_screen.js');
const { HarmonyAppRemotesB25 } = await import('../android-app/src/app/app_remotes_b25.js');

globalThis.alert = () => {};

function el(tag, id, attrs = {}) {
  let n = document.getElementById(id);
  if (!n) {
    n = document.createElement(tag);
    n.setAttribute('id', id);
    for (const [k, v] of Object.entries(attrs)) n.setAttribute(k, v);
    body.appendChild(n);
  }
  return n;
}

function setupDom() {
  for (const [tag, id, attrs] of [
    ['div', 'cmdEditModal'], ['input', 'editCmdDevId'], ['input', 'editCmdOldName'],
    ['input', 'editCmdName'], ['textarea', 'editCmdPayload'], ['select', 'editCmdType'],
    ['input', 'editCmdRepeats'], ['select', 'editCmdPort'], ['select', 'editCmdClass'],
    ['div', 'cmdEditStatus'], ['div', 'editCmdTypeWrap'], ['div', 'editCmdBtHint'],
    ['div', 'editCmdIrOptions'], ['div', 'editCmdPayloadWrap'],
    ['div', 'devMacroModal'], ['input', 'macroCmdDevId'], ['input', 'macroCmdId'],
    ['input', 'macroCmdOldName'], ['input', 'macroCmdName'], ['select', 'macroCmdClass'],
    ['div', 'macroStepsList'], ['div', 'macroEditStatus'], ['div', 'curDevCmdsList'],
    ['div', 'rfConfigModal'], ['div', 'rfConfigModalTitle'], ['input', 'rfConfigSlot'],
    ['select', 'rfCfgLanguage'], ['input', 'rfCfgBrightness'], ['input', 'rfCfgTimeout'],
    ['select', 'rfCfgTouch'], ['select', 'rfCfgCapButtons'], ['select', 'rfCfgTouchSens'],
    ['select', 'rfCfgNoScreen'], ['select', 'rfCfgHomeLayout'], ['select', 'rfCfgPhysicalNav'],
    ['select', 'rfCfgConfirmAct'], ['select', 'rfCfgGyro'], ['select', 'rfCfgBtnBacklight'],
    ['select', 'rfCfgNightStart'], ['select', 'rfCfgNightEnd'], ['select', 'rfCfgPowerDebug'],
    ['select', 'rfCfgFontSize'], ['select', 'rfCfgNumpadEnabled'], ['select', 'rfCfgKeyAck'],
    ['input', 'rfCfgLongPressMs'], ['input', 'rfCfgDoublePressMs'], ['button', 'rfConfigSaveBtn'],
    ['div', 'remoteBtnModal'], ['div', 'remoteSelectedBtnLabel'], ['div', 'remoteModalActivityName'],
    ['div', 'remoteSelectedBtnStatus'], ['select', 'remoteContextModeSelect'],
    ['div', 'remoteActivitySelectWrap'], ['select', 'remoteActivitySelect'],
    ['div', 'remoteDeviceSelectWrap'], ['select', 'remoteDeviceSelect'],
    ['div', 'remoteLayerSelectWrap'], ['select', 'remoteLayerSelect'],
    ['select', 'remoteActionType'], ['div', 'remoteCommandFields'], ['select', 'remoteTargetDevice'],
    ['select', 'remoteTargetCommand'], ['div', 'remoteActivityFields'], ['select', 'remoteTargetActivity'],
    ['div', 'remoteSleepFields'], ['select', 'remoteSleepMinutes'], ['div', 'remoteScriptFields'],
    ['textarea', 'remoteTargetScript'], ['div', 'remoteLayerFields'], ['select', 'remoteTargetLayer'],
    ['select', 'remoteLayerOnDevice'], ['select', 'remoteLayerOnCommand'],
    ['select', 'remoteLayerOffDevice'], ['select', 'remoteLayerOffCommand'],
    ['div', 'remoteBtnTimingRow'], ['input', 'remoteBtnLongMs'], ['input', 'remoteBtnDoubleMs'],
    ['div', 'remoteBtnConfirmWrap'], ['input', 'remoteBtnConfirmChk', { type: 'checkbox' }],
    ['div', 'b25BtnModal'], ['div', 'b25CurrentBtnName'], ['div', 'b25ModalActivityName'],
    ['select', 'b25ActivitySelect'], ['select', 'b25ActionType'], ['div', 'b25WrapTargetDevice'],
    ['select', 'b25TargetDevice'], ['div', 'b25WrapTargetCommand'], ['select', 'b25TargetCommand'],
    ['div', 'b25WrapTargetActivity'], ['select', 'b25TargetActivity'], ['div', 'b25BtnTimingRow'],
    ['input', 'b25BtnLongMs'], ['input', 'b25BtnDoubleMs']
  ]) {
    el(tag, id, attrs || {});
  }
  const stageShort = el('button', 'stageShort', { class: 'segmented-btn remote-stage-tab', 'data-stage': 'short' });
  const stageLong = el('button', 'stageLong', { class: 'segmented-btn remote-stage-tab', 'data-stage': 'longPress' });
  const stageDouble = el('button', 'stageDouble', { class: 'segmented-btn remote-stage-tab', 'data-stage': 'doublePress' });
  stageShort.dataset.stage = 'short';
  stageLong.dataset.stage = 'longPress';
  stageDouble.dataset.stage = 'doublePress';
  for (const val of ['none', 'command', 'activity_start', 'activity_stop', 'help', 'sleep_timer', 'layer_toggle', 'script']) {
    const o = document.createElement('option');
    o.value = val;
    document.getElementById('remoteActionType').appendChild(o);
  }
  for (const val of ['unmapped', 'device_cmd', 'activity_start', 'activity_stop']) {
    const o = document.createElement('option');
    o.value = val;
    document.getElementById('b25ActionType').appendChild(o);
  }
}

setupDom();

await t.check('Combined device command macro & commandClass modal work across transports', async () => {
  const posts = [];
  const dev = {
    id: '10',
    name: 'ComboAV',
    type: 'Combined',
    transports: ['ir', 'bt', 'http'],
    commands: [
      { id: 'c1', name: 'PowerOn', transport: 'ir', raw: '0000 006d', commandClass: 'fire_once' },
      { id: 'c2', name: 'Home', transport: 'bt', keyCode: 'HID:KBD:HOME' },
      { id: 'c3', name: 'Dim', transport: 'http', httpMethod: 'POST', httpPath: '/dim' }
    ]
  };
  const studio = Object.create(HarmonyAppDevicesStudio.prototype);
  studio.inventory = { devices: [dev] };
  studio.installedPlugins = [];
  studio.client = {
    postJson: async (url, payload) => { posts.push({ url, payload }); return { ok: true, commandId: 'm1' }; },
    withCommandTransport: (d) => d
  };
  studio.refreshData = async () => {};
  studio.renderIrView = () => {};

  studio.openCommandEditModal(dev, dev.commands[0]);
  assert.equal(document.getElementById('editCmdClass').value, 'fire_once');

  studio.openDevMacroModal(dev, null);
  document.getElementById('macroCmdName').value = 'MovieStart';
  document.getElementById('macroCmdClass').value = 'repeatable';
  studio._macroSteps = [
    { type: 'command', commandId: 'c1', command: 'PowerOn', transport: 'ir', hold: 1200 },
    { type: 'delay', delay: 500 },
    { type: 'command', commandId: 'c2', command: 'Home', transport: 'bt', hold: 0 },
    { type: 'command', commandId: 'c3', command: 'Dim', transport: 'http', hold: 0 }
  ];
  await studio.saveDevMacro(false);

  assert.equal(posts.length, 1);
  assert.equal(posts[0].url, '/api/command-save');
  assert.equal(posts[0].payload.transport, 'macro');
  assert.equal(posts[0].payload.commandClass, 'repeatable');
  assert.equal(posts[0].payload.macroSteps.length, 4);
  assert.equal(posts[0].payload.macroSteps[0].hold, 1200);
  assert.equal(posts[0].payload.macroSteps[1].delay, 500);
  assert.equal(posts[0].payload.macroSteps[2].transport, 'bt');
  assert.equal(posts[0].payload.macroSteps[3].transport, 'http');
});

await t.check('macro editor keeps stopOnError, also on a step that gets another command', async () => {
  const posts = [];
  const dev = { id: '10', name: 'ComboAV', type: 'Combined', transports: ['ir', 'bt'], commands: [
    { id: 'c1', name: 'PowerOn', transport: 'ir', raw: '0000 006d' },
    { id: 'c2', name: 'Home', transport: 'bt', keyCode: 'HID:KBD:HOME' }] };
  const studio = Object.create(HarmonyAppDevicesStudio.prototype);
  studio.inventory = { devices: [dev] };
  studio.installedPlugins = [];
  studio.client = {
    postJson: async (url, payload) => { posts.push(payload); return { ok: true, commandId: 'm1' }; },
    withCommandTransport: (d) => d
  };
  studio.refreshData = async () => {};
  studio.renderIrView = () => {};
  studio.openDevMacroModal(dev, null);
  document.getElementById('macroCmdName').value = 'Guarded';
  studio._macroSteps = [
    { type: 'command', commandId: 'c1', command: 'PowerOn', transport: 'ir', stopOnError: true },
    { type: 'command', commandId: 'c1', command: 'PowerOn', transport: 'ir' }
  ];
  /* the fake DOM does not parse innerHTML: stand in for the two command selects */
  const listEl = document.getElementById('macroStepsList');
  const change = [];
  listEl.querySelectorAll = sel => sel !== '.macro-step-cmd' ? [] : [0, 1].map(i => ({
    addEventListener: (_type, fn) => { change[i] = () => fn({ target: { dataset: { idx: String(i) }, value: '1' } }); }
  }));
  studio.renderMacroStepsList();
  delete listEl.querySelectorAll;
  change[0]();
  change[1]();
  await studio.saveDevMacro(false);
  assert.deepEqual(posts[0].macroSteps.map(s => [s.command, s.stopOnError]), [['Home', true], ['Home', undefined]]);
});

await t.check('RF config modal reads & saves keyAckEnabled, longPressMs, doublePressMs', async () => {
  const saved = [];
  const rfApp = Object.create(HarmonyAppRemotesRf.prototype);
  rfApp.loadRemoteView = async () => {};
  rfApp.client = {
    request: async (url, opts) => {
      if (!opts) return { slot: 1, brightness: 2, timeout: 10, keyAckEnabled: true, longPressMs: 650, doublePressMs: 320 };
      saved.push({ url, body: JSON.parse(opts.body) });
      return { ok: true };
    }
  };

  await rfApp.openRfConfigModal(1);
  assert.equal(document.getElementById('rfCfgKeyAck').value, '1');
  assert.equal(document.getElementById('rfCfgLongPressMs').value, '650');
  assert.equal(document.getElementById('rfCfgDoublePressMs').value, '320');

  document.getElementById('rfCfgLongPressMs').value = '450';
  await rfApp.saveRfConfig();
  assert.equal(saved.length, 1);
  assert.equal(saved[0].body.keyAckEnabled, true);
  assert.equal(saved[0].body.longPressMs, 450);
  assert.equal(saved[0].body.doublePressMs, 320);
});

await t.check('RF key & layer editors support Short/Long/Double, layer_toggle, and screen buttons', async () => {
  const tv = { id: '1', name: 'TV', commands: [{ id: '1', name: 'Mute' }, { id: '2', name: 'PowerOff' }, { id: '3', name: 'Menu' }] };
  const scr = Object.create(HarmonyAppRemotesScreen.prototype);
  scr.inventory = { devices: [tv] };
  scr.selectedRemoteSlot = 1;
  scr.remoteContextMode = 'activity';
  scr.remoteSelectedActivityId = '10';
  scr.remoteIsScreenless = false;
  scr.remoteMapData = {
    activities: { '10': { screen_buttons: [{ label: 'Lights', deviceId: '1', command: 'Menu' }] } },
    devices: {},
    layers: {}
  };
  scr.updateRemoteButtonStates = () => {};
  scr.renderRemoteScreenButtons = () => {};
  scr.refreshRemoteLayerControls();

  const tgtDev = document.getElementById('remoteTargetDevice');
  const tgtAct = document.getElementById('remoteTargetActivity');
  tgtDev.innerHTML = '<option value="1">TV</option>';
  tgtDev.value = '1';
  tgtAct.innerHTML = '<option value="10">Watch TV</option>';
  tgtAct.value = '10';

  const actSel = document.getElementById('remoteActivitySelect');
  actSel.innerHTML = '<option value="10">Watch TV</option>';
  actSel.value = '10';

  scr.selectRemoteButton('VolumeMute', true);
  document.getElementById('remoteActionType').value = 'command';
  scr.updateRemoteCommandDropdown('Mute', '1');
  document.getElementById('remoteTargetCommand').value = 'Mute';

  scr.switchRemoteBtnStage('longPress');
  document.getElementById('remoteActionType').value = 'activity_stop';
  document.getElementById('remoteBtnLongMs').value = '420';

  scr.switchRemoteBtnStage('doublePress');
  document.getElementById('remoteActionType').value = 'command';
  scr.updateRemoteCommandDropdown('Menu', '3');
  document.getElementById('remoteTargetCommand').value = 'Menu';
  scr.applyRemoteMapping();

  const savedKey = scr.remoteMapData.activities['10'].VolumeMute;
  assert.equal(savedKey.command, 'Mute');
  assert.equal(savedKey.longPress.action, 'activity_stop');
  assert.equal(savedKey.doublePress.command, 'Menu');
  assert.equal(savedKey.longPressMs, 420);

  // Layer creation & binding
  const prevPrompt = globalThis.prompt;
  globalThis.prompt = () => 'kodi';
  scr.createRemoteLayer();
  globalThis.prompt = prevPrompt;
  assert.ok(scr.remoteMapData.layers.kodi);
  scr.remoteContextMode = 'layer';
  scr.selectRemoteButton('Select', true);
  document.getElementById('remoteActionType').value = 'command';
  scr.updateRemoteCommandDropdown('Menu', '3');
  document.getElementById('remoteTargetCommand').value = 'Menu';
  scr.applyRemoteMapping();
  assert.equal(scr.remoteMapData.layers.kodi.Select.command, 'Menu');

  // Screen button extra (longPress/doublePress)
  const sbtn = scr.remoteMapData.activities['10'].screen_buttons[0];
  let refreshed = false;
  scr.openScreenButtonExtraModal(sbtn, () => { refreshed = true; });
  document.getElementById('remoteActionType').value = 'command';
  scr.updateRemoteCommandDropdown('PowerOff', '2');
  document.getElementById('remoteTargetCommand').value = 'PowerOff';
  scr.applyRemoteMapping();
  assert.equal(refreshed, true);
  assert.equal(sbtn.longPress.command, 'PowerOff');
});

await t.check('B25 BLE remote modal edits Short, Long Press, Double Press', async () => {
  const tv = { id: '1', name: 'TV', commands: [{ id: '1', name: 'Mute' }, { id: '2', name: 'Home' }] };
  const b25 = Object.create(HarmonyAppRemotesB25.prototype);
  b25.inventory = { devices: [tv] };
  b25.b25MapData = { remote: { name: 'Homatics B25', bdaddr: '' }, activities: {} };
  b25.updateB25ButtonStates = () => {};

  const actSel = document.getElementById('b25ActivitySelect');
  actSel.innerHTML = '<option value="-1">Off</option>';
  actSel.value = '-1';
  document.getElementById('b25TargetDevice').innerHTML = '<option value="1">TV</option>';
  document.getElementById('b25TargetDevice').value = '1';

  b25.selectB25Button('home', true);
  document.getElementById('b25ActionType').value = 'device_cmd';
  b25.updateB25CommandDropdown('Home', '2');
  document.getElementById('b25TargetCommand').value = 'Home';
  b25.switchB25Stage('doublePress');
  document.getElementById('b25ActionType').value = 'device_cmd';
  b25.updateB25CommandDropdown('Mute', '1');
  document.getElementById('b25TargetCommand').value = 'Mute';
  document.getElementById('b25BtnDoubleMs').value = '260';
  b25.applyB25Mapping();

  const saved = b25.b25MapData.activities['-1'].home;
  assert.equal(saved.command, 'Home');
  assert.equal(saved.doublePress.command, 'Mute');
  assert.equal(saved.doublePressMs, 260);
});

t.finish();
