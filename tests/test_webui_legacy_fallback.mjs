// Legacy UI (android-app/) RF remote button fallback & clear/none override (#387):
// - An activity without its own binding for a key inherits "-1", "default", or the sole
//   non-empty activity (matching rf_keymap.c fallback_activity_obj()).
// - Clearing or setting "-- None (Unmapped) --" in an activity when "-1" or "default" binds the
//   key writes { type: 'none', action: 'none' } so the Hub stops falling back.
// Runs in Node with a stand-in DOM: no browser, no Hub.
import assert from 'node:assert/strict';
import { installFakeDom, allowJsonImports, makeChecker } from './webui_fake_dom.mjs';

const { body } = installFakeDom();
await allowJsonImports();

const LIGHT = { id: '42', name: 'Hue Light', commands: [{ name: 'Toggle' }, { name: 'On' }] };
const t = makeChecker('Legacy UI: RF button fallback and none override');

const { HarmonyAppRemotesScreen } = await import('../android-app/src/app/app_remotes_screen.js');

function el(tag, id, parent = body) {
  const e = document.createElement(tag);
  if (id) e.setAttribute('id', id);
  parent.appendChild(e);
  return e;
}

function makeEditorDom() {
  const root = el('div', 'testRoot');
  const actSel = el('select', 'remoteActivitySelect', root);
  for (const [v, text] of [['-1', 'Off / Idle'], ['5', 'Watch TV'], ['6', 'Music']]) {
    const o = document.createElement('option');
    o.value = v;
    o.textContent = text;
    actSel.appendChild(o);
  }
  const typeSel = el('select', 'remoteActionType', root);
  for (const v of ['none', 'command', 'activity_start', 'activity_stop', 'help', 'sleep_timer', 'sequence', 'script']) {
    const o = document.createElement('option');
    o.value = v;
    typeSel.appendChild(o);
  }
  const devSel = el('select', 'remoteTargetDevice', root);
  const dOpt = document.createElement('option');
  dOpt.value = '42';
  dOpt.textContent = 'Hue Light';
  devSel.appendChild(dOpt);
  el('select', 'remoteTargetCommand', root);
  el('span', 'remoteSelectedBtnStatus', root);
  el('span', 'remoteSelectedBtnLabel', root);
  el('strong', 'remoteModalActivityName', root);
  el('div', 'remoteBtnModal', root);
  const hotspot = el('button', null, root);
  hotspot.className = 'remote-hotspot';
  hotspot.setAttribute('data-btn', 'Ha3');
  return { root, actSel, typeSel, devSel, hotspot };
}

function makeApp(map) {
  const app = Object.create(HarmonyAppRemotesScreen.prototype);
  app.inventory = { devices: [LIGHT] };
  app.activitiesData = { activities: [{ id: '5', name: 'Watch TV' }, { id: '6', name: 'Music' }] };
  app.remoteMapData = map;
  app.remoteContextMode = 'activity';
  app.remoteSelectedActivityId = '5';
  app.remoteIsScreenless = true;
  app.remoteConfig = {};
  return app;
}

await t.check('activity inherits "-1" binding in modal and hotspot state', async () => {
  const { root, typeSel, devSel, hotspot } = makeEditorDom();
  try {
    const app = makeApp({
      activities: {
        '-1': { Ha3: { type: 'command', action: 'device_cmd', deviceId: '42', command: 'Toggle' } },
      },
      devices: {},
    });
    app.selectRemoteButton('Ha3', false);
    app.updateRemoteButtonStates();
    assert.equal(typeSel.value, 'command');
    assert.equal(devSel.value, '42');
    assert.match(document.getElementById('remoteTargetCommand').innerHTML, /<option value="Toggle"[^>]*\sselected>/);
    assert.equal(document.getElementById('remoteSelectedBtnStatus').textContent, 'Hub Default');
    assert.equal(hotspot.classList.contains('mapped'), true);
  } finally {
    root.remove();
  }
});

await t.check('clearing or setting none in an activity writes { type: "none", action: "none" } over "-1" fallback', async () => {
  const { root, typeSel, hotspot } = makeEditorDom();
  const app = makeApp({
    activities: {
      '-1': { Ha3: { type: 'command', action: 'device_cmd', deviceId: '42', command: 'Toggle' } },
      '5': { Ha3: { type: 'command', action: 'device_cmd', deviceId: '42', command: 'On' } },
    },
    devices: {},
  });
  app.selectRemoteButton('Ha3', false);
  app.clearRemoteMapping();
  assert.deepEqual(app.remoteMapData.activities['5'].Ha3, { type: 'none', action: 'none' });
  assert.equal(typeSel.value, 'none');
  assert.equal(document.getElementById('remoteSelectedBtnStatus').textContent, 'Unmapped');
  assert.equal(hotspot.classList.contains('mapped'), false);

  // Explicit "-- None (Unmapped) --" via Apply also preserves the override
  app.remoteMapData.activities['5'].Ha3 = { type: 'command', action: 'device_cmd', deviceId: '42', command: 'On' };
  app.selectRemoteButton('Ha3', false);
  typeSel.value = 'none';
  app.applyRemoteMapping();
  assert.deepEqual(app.remoteMapData.activities['5'].Ha3, { type: 'none', action: 'none' });
  assert.equal(hotspot.classList.contains('mapped'), false);
  root.remove();
});

await t.check('clearing without a "-1"/"default" fallback deletes the entry and cleans empty activity', async () => {
  const { root, hotspot } = makeEditorDom();
  const app = makeApp({
    activities: {
      '5': { Ha3: { type: 'command', action: 'device_cmd', deviceId: '42', command: 'On' } },
    },
    devices: {},
  });
  app.selectRemoteButton('Ha3', false);
  app.clearRemoteMapping();
  assert.equal(app.remoteMapData.activities['5'], undefined);
  assert.equal(hotspot.classList.contains('mapped'), false);
  root.remove();
});

await t.check('clearing in "-1" keeps "-1": {} so another entry does not take over', async () => {
  const { root, hotspot } = makeEditorDom();
  const app = makeApp({
    activities: {
      '-1': { Ha3: { type: 'command', action: 'device_cmd', deviceId: '42', command: 'Toggle' } },
      '5': { VolumeUp: { type: 'command', action: 'device_cmd', deviceId: '42', command: 'VolUp' } },
    },
    devices: {},
  });
  app.remoteSelectedActivityId = '-1';
  app.selectRemoteButton('Ha3', false);
  app.clearRemoteMapping();
  assert.deepEqual(app.remoteMapData.activities['-1'], {});
  assert.equal(hotspot.classList.contains('mapped'), false);
  root.remove();
});

await t.check('clearing a key inherited from "default" or sole activity writes "none" override and preserves other keys', async () => {
  for (const fallbackKey of ['default', '5']) {
    const { root, hotspot } = makeEditorDom();
    const app = makeApp({
      activities: {
        [fallbackKey]: {
          Ha3: { type: 'command', action: 'device_cmd', deviceId: '42', command: 'Toggle' },
          VolumeUp: { type: 'command', action: 'device_cmd', deviceId: '42', command: 'VolUp' },
        },
      },
      devices: {},
    });
    app.remoteSelectedActivityId = '6';
    app.selectRemoteButton('Ha3', false);
    app.updateRemoteButtonStates();
    assert.equal(hotspot.classList.contains('mapped'), true);
    app.clearRemoteMapping();
    assert.deepEqual(app.remoteMapData.activities['6'].Ha3, { type: 'none', action: 'none' });
    assert.equal(hotspot.classList.contains('mapped'), false);
    assert.equal(app.resolveActivityBinding('6', 'VolumeUp').mapping?.command, 'VolUp');
    assert.equal(app.resolveActivityBinding('-1', 'Ha3').mapping?.command, 'Toggle');
    root.remove();
  }
});

await t.check('clearing in "-1" when inherited from "default" or sole activity promotes other keys and deletes only that key', async () => {
  for (const fallbackKey of ['default', '5']) {
    const { root, hotspot } = makeEditorDom();
    const app = makeApp({
      activities: {
        [fallbackKey]: {
          Ha3: { type: 'command', action: 'device_cmd', deviceId: '42', command: 'Toggle' },
          VolumeUp: { type: 'command', action: 'device_cmd', deviceId: '42', command: 'VolUp' },
        },
      },
      devices: {},
    });
    app.remoteSelectedActivityId = '-1';
    app.selectRemoteButton('Ha3', false);
    app.updateRemoteButtonStates();
    assert.equal(hotspot.classList.contains('mapped'), true);
    app.clearRemoteMapping();
    assert.equal(app.remoteMapData.activities['-1'].Ha3, undefined);
    assert.equal(app.remoteMapData.activities['-1'].VolumeUp?.command, 'VolUp');
    assert.equal(hotspot.classList.contains('mapped'), false);
    assert.equal(app.resolveActivityBinding('6', 'VolumeUp').mapping?.command, 'VolUp');
    if (fallbackKey === 'default') {
      assert.equal(app.remoteMapData.activities.default, undefined);
    } else {
      assert.equal(app.resolveActivityBinding(fallbackKey, 'Ha3').mapping?.command, 'Toggle');
    }
    root.remove();
  }
});

await t.check('Apply None on a free key in "-1" leaves a sole-activity map unchanged', async () => {
  const { root, typeSel } = makeEditorDom();
  const app = makeApp({
    activities: {
      '5': { Play: { type: 'command', action: 'device_cmd', deviceId: '42', command: 'Play' } },
    },
    devices: {},
  });
  app.remoteSelectedActivityId = '-1';
  app.selectRemoteButton('Stop', false);
  typeSel.value = 'none';
  app.applyRemoteMapping();
  assert.equal(app.remoteMapData.activities['-1'], undefined);
  assert.equal(app.resolveActivityBinding('6', 'Play').mapping?.command, 'Play');
  root.remove();
});

await t.check('clearing the last own key in one of two activities does not let the other take over', async () => {
  const { root } = makeEditorDom();
  const app = makeApp({
    activities: {
      '5': { Ha3: { type: 'command', action: 'device_cmd', deviceId: '42', command: 'A' } },
      '6': { Ha3: { type: 'command', action: 'device_cmd', deviceId: '42', command: 'B' } },
    },
    devices: {},
  });
  app.remoteSelectedActivityId = '6';
  app.selectRemoteButton('Ha3', false);
  app.clearRemoteMapping();
  assert.deepEqual(app.remoteMapData.activities['6'].Ha3, { type: 'none', action: 'none' });
  assert.equal(app.remoteMapData.activities['-1'], undefined);
  assert.equal(app.resolveActivityBinding('-1', 'Ha3').mapping, null);
  root.remove();
});

await t.check('setting and reverting a free key in "-1" leaves no empty "-1" entry', async () => {
  const { root, typeSel, devSel } = makeEditorDom();
  const app = makeApp({
    activities: {
      '5': { Play: { type: 'command', action: 'device_cmd', deviceId: '42', command: 'Play' } },
    },
    devices: {},
  });
  app.remoteSelectedActivityId = '-1';
  app.selectRemoteButton('Stop', false);
  typeSel.value = 'command';
  devSel.value = '42';
  const cmdSel = document.getElementById('remoteTargetCommand');
  cmdSel.innerHTML = '<option value="On" selected>On</option>';
  cmdSel.value = 'On';
  app.applyRemoteMapping();
  assert.equal(app.remoteMapData.activities['-1'].Stop?.command, 'On');
  app.selectRemoteButton('Stop', false);
  app.clearRemoteMapping();
  assert.equal(app.remoteMapData.activities['-1'], undefined);
  assert.equal(app.resolveActivityBinding('6', 'Play').mapping?.command, 'Play');
  root.remove();
});

await t.check('renderRemoteScreenButtons does not create an activity entry on view', async () => {
  const { root } = makeEditorDom();
  const app = makeApp({
    activities: {
      '5': { Ha3: { type: 'command', action: 'device_cmd', deviceId: '42', command: 'Toggle' } },
    },
    devices: {},
  });
  app.remoteSelectedActivityId = '6';
  app.renderRemoteScreenButtons();
  assert.equal(app.remoteMapData.activities['6'], undefined);
  root.remove();
});

await t.check('Apply None on a free key of an empty activity entry does not end sole-activity fallback', async () => {
  const { root, typeSel } = makeEditorDom();
  const app = makeApp({
    activities: {
      '5': {
        Ha3: { type: 'command', action: 'device_cmd', deviceId: '42', command: 'Toggle' },
        VolumeUp: { type: 'command', action: 'device_cmd', deviceId: '42', command: 'VolUp' },
      },
      '6': {},
    },
    devices: {},
  });
  app.remoteSelectedActivityId = '6';
  app.selectRemoteButton('Mute', false);
  typeSel.value = 'none';
  app.applyRemoteMapping();
  assert.equal(app.remoteMapData.activities['6'], undefined);
  assert.equal(app.resolveActivityBinding('6', 'Ha3').mapping?.command, 'Toggle');
  assert.equal(app.resolveActivityBinding('-1', 'VolumeUp').mapping?.command, 'VolUp');
  root.remove();
});

await t.check('a save in flight does not set the fallback keys of a map loaded meanwhile', async () => {
  // slot 1 has no "-1"; while its save is in flight the editor loads slot 2, which has one
  const slot1 = { activities: { '5': { Ha3: { type: 'command', action: 'device_cmd', deviceId: '42', command: 'Toggle' } } }, devices: {} };
  const slot2 = { activities: { '-1': { Stop: { type: 'command', action: 'device_cmd', deviceId: '42', command: 'On' } } }, devices: {} };
  const app = makeApp(slot1);
  app.selectedRemoteSlot = 1;
  app.syncPersistedFallbackKeys();
  let finishSave;
  let sent = null;
  app.client = { saveRFMapping: (map) => { sent = map; return new Promise((resolve) => { finishSave = resolve; }); } };
  const saving = app.saveAllRemoteMappings();
  assert.equal(sent, slot1);
  app.selectedRemoteSlot = 2;
  app.remoteMapData = slot2;
  app.syncPersistedFallbackKeys();
  finishSave({ ok: true });
  await saving;
  assert.equal(app.isPersistedFallbackKey('-1'), true, 'slot 2 keeps its stored "-1"');
});

t.finish();
