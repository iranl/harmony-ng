// Both web UIs' remote key editors: the number pad of the touchscreen remotes (roadmap 2.7). Its
// keys are the hard keys Number0..Number9, NumberPlus and NumberEnter of an activity's key map:
// the pad shows for a touchscreen remote and an activity, and the automatic mapping binds them to
// the commands of a device named like them.
// Runs in Node with a stand-in DOM and a stubbed fetch: no browser, no Hub.
import { mapFixture } from './map_fixture.mjs';
import assert from 'node:assert/strict';
import { installFakeDom, allowJsonImports, makeChecker, buttonByText } from './webui_fake_dom.mjs';

const { body } = installFakeDom();
await allowJsonImports();
const quietWarn = console.warn;
console.warn = () => {}; // the renderer is not in this build: it warns once

// A TV with number commands named "0".."9", "Enter" and "Dash", a sound bar without any, and two
// boxes named as a migrated stock config has them: "-" and "#", "." and "ENT"
const DIGITS = ['0', '1', '2', '3', '4', '5', '6', '7', '8', '9'];
const NUMBERS = [...DIGITS, 'Enter', 'Dash'].map(name => ({ name }));
const DEVICES = [
  { id: '7', name: 'Sound bar', commands: [{ name: 'VolumeUp' }] },
  { id: '3', name: 'TV', commands: [{ name: 'VolumeUp' }, ...NUMBERS] },
  { id: '5', name: 'Cable box', commands: [...DIGITS, ' - ', '#'].map(name => ({ name })) },
  { id: '6', name: 'Sat box', commands: [...DIGITS, '.', 'ENT'].map(name => ({ name })) },
];
let calls = [];
let mapReply = { body: { activities: { 10: { Number5: { type: 'command', action: 'device_cmd', deviceId: '7', command: 'VolumeUp' } } }, devices: {} } };
globalThis.fetch = async (url, opts = {}) => {
  const path = String(url).replace(/^https?:\/\/[^/]+/, '');
  calls.push({ path, method: opts.method || 'GET', body: opts.body });
  let r = { body: mapFixture(path, DEVICES) };
  if (path.startsWith('/api/rf-mapping?')) r = mapReply;
  else if (path.startsWith('/api/rf-mapping-save?')) mapReply = { body: JSON.parse(opts.body) };
  else if (path.startsWith('/api/devices')) r = { body: { devices: DEVICES } };
  return new Response(JSON.stringify(r.body), { status: r.status || 200 });
};
const NUMPAD_IDS = [...DIGITS.map(d => `Number${d}`), 'NumberPlus', 'NumberEnter'];
const saves = () => calls.filter(c => c.path.startsWith('/api/rf-mapping-save'));

// The editor's context select ("Bindings for"); the "Copy from" select comes before it
const ctxSelect = editor => [...editor.element.walk()].find(n => n.tagName === 'select' && n.getAttribute('aria-label') === 'Bindings for');

const t = makeChecker('Web UI number pad of the touchscreen remotes');

// ── New UI (frontend/src/views/setup/remote-buttons.js) ──
const { store } = await import('../frontend/src/store.js');
const { createButtonEditor } = await import('../frontend/src/views/setup/remote-buttons.js');
store.set('activities.list', [{ id: '10', name: 'Watch TV', deviceIds: ['7', '3'] }]);

await t.check('new UI: the pad shows for an activity of a touchscreen remote only', async () => {
  const editor = createButtonEditor();
  body.appendChild(editor.element);
  await editor.load(1);
  const pad = editor.element.querySelector('.eb-numpad');
  const ctx = ctxSelect(editor);
  assert.ok(pad, 'no number pad');
  assert.equal(pad.style.display, 'none', 'shown without an activity');
  ctx.value = 'a:10';
  await ctx.fire('change');
  assert.equal(pad.style.display, '', 'not shown for the activity');
  assert.equal(pad.querySelectorAll('[data-key]').length, 12, 'not twelve keys');
  ctx.value = 'd:3';
  await ctx.fire('change');
  assert.equal(pad.style.display, 'none', 'shown for a device');
  ctx.value = 'a:10';
  await ctx.fire('change');
  editor.setScreenless(true);
  assert.equal(pad.style.display, 'none', 'shown for a remote without a screen');
  editor.element.remove();
});

await t.check('new UI: Map automatically binds the free number keys to the device that has them', async () => {
  const editor = createButtonEditor();
  body.appendChild(editor.element);
  await editor.load(1);
  const ctx = ctxSelect(editor);
  ctx.value = 'a:10';
  await ctx.fire('change');
  await buttonByText(editor.element, 'Map automatically').fire('click');
  calls = [];
  await buttonByText(editor.element, 'Save to Hub').fire('click');
  assert.equal(saves().length, 1, 'not saved');
  const act = JSON.parse(saves()[0].body).activities['10'];
  assert.deepEqual(act.Number1, { type: 'command', action: 'device_cmd', deviceId: '3', command: '1' });
  assert.equal(act.Number0.command, '0');
  assert.equal(act.NumberEnter.command, 'Enter');
  assert.equal(act.NumberPlus.command, 'Dash');
  assert.deepEqual(act.Number5, { type: 'command', action: 'device_cmd', deviceId: '7', command: 'VolumeUp' }, 'a key bound before was changed');
  editor.element.remove();
});

await t.check('new UI: Map automatically takes the stock names of the dash and Enter keys', async () => {
  store.set('activities.list', [{ id: '11', name: 'Cable', deviceIds: ['5'] }, { id: '12', name: 'Sat', deviceIds: ['6'] }]);
  mapReply = { body: { activities: {}, devices: {} } };
  const editor = createButtonEditor();
  body.appendChild(editor.element);
  await editor.load(1);
  const ctx = ctxSelect(editor);
  for (const id of ['11', '12']) {
    ctx.value = `a:${id}`;
    await ctx.fire('change');
    await buttonByText(editor.element, 'Map automatically').fire('click');
  }
  calls = [];
  await buttonByText(editor.element, 'Save to Hub').fire('click');
  const acts = JSON.parse(saves()[0].body).activities;
  assert.equal(acts['11'].NumberPlus?.command, ' - ');
  assert.equal(acts['11'].NumberEnter?.command, '#');
  assert.equal(acts['12'].NumberPlus?.command, '.');
  assert.equal(acts['12'].NumberEnter?.command, 'ENT');
  assert.equal(Object.keys(acts['11']).length, 12, 'not all twelve keys');
  editor.element.remove();
  store.set('activities.list', [{ id: '10', name: 'Watch TV', deviceIds: ['7', '3'] }]);
});

await t.check('new UI: Map automatically binds the device chosen beside it; the default follows the keys bound', async () => {
  // the TV comes first in the activity and has digits, the cable box is the one the numbers belong to
  store.set('activities.list', [{ id: '13', name: 'Cable TV', deviceIds: ['3', '5'] }]);
  mapReply = { body: { activities: {}, devices: {} } };
  let editor = createButtonEditor();
  body.appendChild(editor.element);
  await editor.load(1);
  let ctx = ctxSelect(editor);
  ctx.value = 'a:13';
  await ctx.fire('change');
  const devSelect = () => [...editor.element.walk()].find(n => n.tagName === 'select' && n.getAttribute('aria-label') === 'Device for the number keys');
  assert.ok(devSelect(), 'no device select');
  assert.deepEqual(devSelect().querySelectorAll('option').map(o => o.getAttribute('value')), ['3', '5', '6'], 'not the devices with digits, the activity\'s first');
  assert.equal(devSelect().value, '3', 'not the first device of the activity');
  devSelect().value = '5';
  await devSelect().fire('change');
  await buttonByText(editor.element, 'Map automatically').fire('click');
  calls = [];
  await buttonByText(editor.element, 'Save to Hub').fire('click');
  const act = JSON.parse(saves()[0].body).activities['13'];
  assert.ok(NUMPAD_IDS.every(id => act[id]?.deviceId === '5'), 'a key not bound to the chosen device');
  editor.element.remove();
  // keys already bound to the cable box: that is the default, and a free key goes to it too
  mapReply = { body: { activities: { 13: { Number1: { type: 'command', action: 'device_cmd', deviceId: '5', command: '1' },
    Number2: { type: 'command', action: 'device_cmd', deviceId: '5', command: '2' } } }, devices: {} } };
  editor = createButtonEditor();
  body.appendChild(editor.element);
  await editor.load(1);
  ctx = ctxSelect(editor);
  ctx.value = 'a:13';
  await ctx.fire('change');
  assert.equal(devSelect().value, '5', 'the default is not the device the keys are bound to');
  await buttonByText(editor.element, 'Map automatically').fire('click');
  calls = [];
  await buttonByText(editor.element, 'Save to Hub').fire('click');
  assert.equal(JSON.parse(saves()[0].body).activities['13'].NumberPlus?.deviceId, '5', 'the free dash key went to another device');
  editor.element.remove();
  store.set('activities.list', [{ id: '10', name: 'Watch TV', deviceIds: ['7', '3'] }]);
});

await t.check('new UI: the select\'s default reads every shape of a command binding, and again after a reload', async () => {
  store.set('activities.list', [{ id: '13', name: 'Cable TV', deviceIds: ['3', '5'] }]);
  const devSelect = editor => [...editor.element.walk()].find(n => n.tagName === 'select' && n.getAttribute('aria-label') === 'Device for the number keys');
  const tenKeys = shape => Object.fromEntries(DIGITS.map(d => [`Number${d}`, shape(d)]));
  const shapes = {
    'device_cmd (legacy Companion editor)': d => ({ type: 'device_cmd', deviceId: '5', command: d }),
    'action only': d => ({ action: 'device_cmd', deviceId: '5', command: d }),
    'targetDevice only': d => ({ type: 'command', targetDevice: '5', command: d }),
  };
  for (const [name, shape] of Object.entries(shapes)) {
    mapReply = { body: { activities: { 13: tenKeys(shape) }, devices: {} } };
    const editor = createButtonEditor();
    body.appendChild(editor.element);
    await editor.load(1);
    const ctx = ctxSelect(editor);
    ctx.value = 'a:13';
    await ctx.fire('change');
    assert.equal(devSelect(editor).value, '5', `${name}: the default is not the device the keys are bound to`);
    await buttonByText(editor.element, 'Map automatically').fire('click');
    calls = [];
    await buttonByText(editor.element, 'Save to Hub').fire('click');
    assert.equal(JSON.parse(saves()[0].body).activities['13'].NumberPlus?.deviceId, '5', `${name}: the free dash key went to another device`);
    editor.element.remove();
  }
  // the activity open with nothing bound, then the map loaded again with the keys on the cable box
  mapReply = { body: { activities: {}, devices: {} } };
  const editor = createButtonEditor();
  body.appendChild(editor.element);
  await editor.load(1);
  const ctx = ctxSelect(editor);
  ctx.value = 'a:13';
  await ctx.fire('change');
  assert.equal(devSelect(editor).value, '3', 'not the first device of the activity');
  mapReply = { body: { activities: { 13: tenKeys(d => ({ type: 'command', action: 'device_cmd', deviceId: '5', command: d })) }, devices: {} } };
  await buttonByText(editor.element, 'Revert').fire('click');
  await new Promise(r => setTimeout(r, 0));
  assert.equal(devSelect(editor).value, '5', 'the default was not worked out again after the map was loaded again');
  // the user's choice stays through a refresh of the same activity (a key selected in between)
  devSelect(editor).value = '3';
  await devSelect(editor).fire('change');
  await editor.element.querySelector('.eb-numpad [data-key="Number7"]').fire('click');
  assert.equal(devSelect(editor).value, '3', 'the choice was dropped at the next refresh');
  editor.element.remove();
  store.set('activities.list', [{ id: '10', name: 'Watch TV', deviceIds: ['7', '3'] }]);
});

await t.check('new UI: of two names for one key the first of the list wins', async () => {
  // "#" and "Enter" both name Enter, "*" and "-" both the dash key: the list takes Enter and "-"
  DEVICES.push({ id: '8', name: 'Box two names', commands: [...DIGITS, '#', 'Enter', '*', '-'].map(name => ({ name })) });
  store.set('activities.list', [{ id: '14', name: 'Two names', deviceIds: ['8'] }]);
  mapReply = { body: { activities: {}, devices: {} } };
  const editor = createButtonEditor();
  body.appendChild(editor.element);
  await editor.load(1);
  const ctx = ctxSelect(editor);
  ctx.value = 'a:14';
  await ctx.fire('change');
  await buttonByText(editor.element, 'Map automatically').fire('click');
  calls = [];
  await buttonByText(editor.element, 'Save to Hub').fire('click');
  const act = JSON.parse(saves()[0].body).activities['14'];
  assert.equal(act.NumberEnter?.command, 'Enter');
  assert.equal(act.NumberPlus?.command, '-');
  editor.element.remove();
  DEVICES.pop();
  store.set('activities.list', [{ id: '10', name: 'Watch TV', deviceIds: ['7', '3'] }]);
});

// ── Legacy UI (android-app/src/app/app_remotes_screen.js) ──
const { HarmonyAppRemotesScreen } = await import('../android-app/src/app/app_remotes_screen.js');

function el(tag, id) {
  let n = document.getElementById(id);
  if (!n) {
    n = document.createElement(tag);
    n.setAttribute('id', id);
    body.appendChild(n);
  }
  return n;
}

function legacyApp() {
  const app = Object.create(HarmonyAppRemotesScreen.prototype);
  app.selectedRemoteSlot = 1;
  app.remoteContextMode = 'activity';
  app.remoteSelectedActivityId = '10';
  app.remoteIsScreenless = false;
  app.remoteMapData = { activities: {}, devices: {} };
  app.inventory = { devices: DEVICES };
  return app;
}

await t.check('legacy UI: the pad panel shows for an activity of a touchscreen remote only', async () => {
  const panel = el('div', 'remoteNumpadPanel');
  const app = legacyApp();
  app.updateRemoteButtonStates();
  assert.equal(panel.style.display, '', 'not shown for the activity');
  app.remoteSelectedActivityId = '-1';
  app.updateRemoteButtonStates();
  assert.equal(panel.style.display, 'none', 'shown without an activity');
  app.remoteSelectedActivityId = '10';
  app.remoteContextMode = 'device';
  app.updateRemoteButtonStates();
  assert.equal(panel.style.display, 'none', 'shown for a device');
  app.remoteContextMode = 'activity';
  app.remoteIsScreenless = true;
  app.updateRemoteButtonStates();
  assert.equal(panel.style.display, 'none', 'shown for a remote without a screen');
});

function deviceSelect(id, value) {
  const sel = el('select', id);
  if (!sel.options.some(o => o.value === value)) {
    const opt = document.createElement('option');
    opt.value = value;
    sel.appendChild(opt);
  }
  sel.value = value;
  return sel;
}

await t.check('legacy UI: Auto-Map Standard Keys leaves the number keys alone', async () => {
  deviceSelect('remotePresetDevice', '3');
  const app = legacyApp();
  app.autoMapRemotePreset();
  const act = app.remoteMapData.activities['10'];
  assert.equal(act.VolumeUp?.command, 'VolumeUp', 'the standard keys are not mapped');
  assert.ok(!act.Number1 && !act.NumberEnter, 'a number key was mapped by the standard keys');
});

await t.check('legacy UI: Auto-Map Number Keys binds them to the device picked for them', async () => {
  deviceSelect('remotePresetDevice', '7');
  deviceSelect('remoteNumpadPresetDevice', '3');
  const app = legacyApp();
  app.autoMapRemoteNumbers();
  const act = app.remoteMapData.activities['10'];
  assert.equal(act.Number1?.command, '1');
  assert.equal(act.Number9?.command, '9');
  assert.equal(act.Number0?.command, '0');
  assert.equal(act.NumberEnter?.command, 'Enter');
  assert.equal(act.NumberPlus?.command, 'Dash');
  assert.equal(act.Number1.deviceId, '3');
  assert.ok(!act.VolumeUp, 'a standard key was mapped by the number keys');
  app.remoteContextMode = 'device';
  app.remoteMapData = { activities: {}, devices: {} };
  app.autoMapRemoteNumbers();
  assert.deepEqual(app.remoteMapData, { activities: {}, devices: {} }, 'number keys mapped in device scope');
});

await t.check('legacy UI: Auto-Map Number Keys takes the stock names of the dash and Enter keys', async () => {
  for (const [devId, plus, enter] of [['5', ' - ', '#'], ['6', '.', 'ENT']]) {
    deviceSelect('remoteNumpadPresetDevice', devId);
    const app = legacyApp();
    app.autoMapRemoteNumbers();
    const act = app.remoteMapData.activities['10'];
    assert.equal(act.NumberPlus?.command, plus);
    assert.equal(act.NumberEnter?.command, enter);
    assert.equal(Object.keys(act).length, 12, 'not all twelve keys');
  }
});

await t.check('legacy UI: in Off / Idle a touch remote has no Auto-Map Number Keys (its pad is hidden)', async () => {
  const row = el('div', 'remoteNumpadPresetRow');
  deviceSelect('remoteNumpadPresetDevice', '3');
  const app = legacyApp();
  app.remoteSelectedActivityId = '-1';
  app.updateRemoteButtonStates();
  assert.equal(row.style.display, 'none', 'the row is shown in Off / Idle');
  app.autoMapRemoteNumbers();
  assert.deepEqual(app.remoteMapData, { activities: {}, devices: {} }, 'number keys written to Off / Idle');
  app.remoteSelectedActivityId = '10';
  app.updateRemoteButtonStates();
  assert.equal(row.style.display, '', 'the row is hidden for an activity');
  app.remoteSelectedActivityId = '-1';
  app.remoteIsScreenless = true; // a remote with real number keys: Off / Idle binds them
  app.updateRemoteButtonStates();
  assert.equal(row.style.display, '', 'the row is hidden for a remote with number keys');
});

await t.check('both UIs: the dash key of the pad has one name in every language', async () => {
  const { readFileSync } = await import('node:fs');
  const html = readFileSync(new URL('../android-app/index.html', import.meta.url), 'utf8');
  const panel = html.slice(html.indexOf('id="remoteNumpadPanel"'), html.indexOf('id="remoteScreenViewBar"'));
  assert.match(panel, /data-btn="NumberPlus" title="Dash \(-\)" data-i18n-title="numpad_dash_title">-</);
  for (const lang of ['en', 'de', 'es', 'fr', 'it', 'nl', 'nb', 'nn']) {
    const legacy = (await import(`../android-app/src/i18n/${lang}.js`)).default;
    const fresh = (await import(`../frontend/src/i18n/${lang}.js`)).default;
    assert.ok(legacy.numpad_dash_title, `${lang}: no numpad_dash_title`);
    assert.equal(legacy.numpad_dash_title, fresh.rkey_number_dash, lang);
  }
});

console.warn = quietWarn;
t.finish();
