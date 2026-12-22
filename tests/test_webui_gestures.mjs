// The legacy web UI's remote key editor: the gesture screen of the touchscreen remotes (roadmap
// 2.6). Its keys are SwipeUp, SwipeDown, SwipeLeft, SwipeRight and Tap of an activity's key map,
// the names hub_rf gives the remote's gesture keys. The section shows for an activity of a
// touchscreen remote only (hidden in Off / Idle, where a binding would act unseen in every
// activity), and for a remote that reported no gesture screen (older software) it shows a note
// instead of the keys. The new UI (frontend/) has no section: it is being rewritten.
// Runs in Node with a stand-in DOM: no browser, no Hub.
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { installFakeDom, allowJsonImports, makeChecker } from './webui_fake_dom.mjs';

const { body } = installFakeDom();
await allowJsonImports();
const t = makeChecker('Legacy web UI gesture keys of the touchscreen remotes');
const root = new URL('..', import.meta.url);
const read = p => readFileSync(new URL(p, root), 'utf8');

const GESTURE_KEYS = ['SwipeUp', 'SwipeDown', 'SwipeLeft', 'SwipeRight', 'Tap'];
const LANGS = ['en', 'de', 'fr', 'nl', 'es', 'it', 'nb', 'nn'];

await t.check('the five keys have the names hub_rf gives the remote\'s gesture keys', async () => {
  const keymap = read('payload/source/rf_keymap.c');
  const named = [...keymap.matchAll(/case 0x0FF([6-9A])\: return "(\w+)";/g)].map(m => m[2]);
  assert.deepEqual(named, GESTURE_KEYS, 'map_button_code() names');
  const html = read('android-app/index.html');
  const panel = html.slice(html.indexOf('id="remoteGesturePanel"'), html.indexOf('id="remoteScreenViewBar"'));
  assert.ok(panel.length > 0, 'no gesture panel');
  const keys = [...panel.matchAll(/data-btn="(\w+)"/g)].map(m => m[1]).sort();
  assert.deepEqual(keys, [...GESTURE_KEYS].sort(), 'not the five keys');
});

await t.check('each box names its gesture, not only an arrow (a box is a gesture, not a key)', async () => {
  const html = read('android-app/index.html');
  const panel = html.slice(html.indexOf('id="remoteGesturePanel"'), html.indexOf('id="remoteScreenViewBar"'));
  const names = { SwipeUp: 'gesture_swipe_up', SwipeDown: 'gesture_swipe_down', SwipeLeft: 'gesture_swipe_left',
                  SwipeRight: 'gesture_swipe_right', Tap: 'gesture_tap' };
  for (const [btn, key] of Object.entries(names)) {
    const m = panel.match(new RegExp(`data-btn="${btn}"[^>]*>(.*?)</button>`));
    assert.ok(m, `no ${btn} box`);
    assert.ok(m[1].includes(`class="remote-gesture-name" data-i18n="${key}"`), `${btn}: no visible gesture name`);
  }
});

await t.check('every text of the section is translated in every language', async () => {
  const html = read('android-app/index.html');
  const panel = html.slice(html.indexOf('id="remoteGesturePanel"'), html.indexOf('id="remoteScreenViewBar"'));
  const ids = [...panel.matchAll(/data-i18n(?:-title)?="(\w+)"/g)].map(m => m[1]);
  assert.ok(ids.length >= 8, 'texts without a key');
  for (const lang of LANGS) {
    const dict = (await import(`../android-app/src/i18n/${lang}.js`)).default;
    for (const id of ids) assert.ok(typeof dict[id] === 'string' && dict[id], `${lang}: no ${id}`);
  }
  const machine = JSON.parse(read('android-app/src/i18n/machine-translated.json'));
  for (const lang of LANGS.filter(l => l !== 'en')) {
    for (const id of ids.filter(i => i.startsWith('gesture'))) assert.ok(machine[lang].includes(id), `${lang}: ${id} not in the machine-translated list`);
  }
});

const { HarmonyAppRemotesScreen, slotGestureScreen } = await import('../android-app/src/app/app_remotes_screen.js');

await t.check('a slot has the gesture screen when its remote reported it', async () => {
  assert.equal(slotGestureScreen({ active: true, gestures: true }), 'yes');
  assert.equal(slotGestureScreen({ active: true, gestures: false }), 'no');
  assert.equal(slotGestureScreen({ active: true }), 'no', 'a Hub without the field: the remote cannot be told to have it');
  assert.equal(slotGestureScreen({ active: false, gestures: false }), 'unknown', 'a slot with no remote yet');
  assert.equal(slotGestureScreen(undefined), 'unknown');
});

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

const panel = el('div', 'remoteGesturePanel');
const grid = el('div', 'remoteGestureGrid');
const note = el('div', 'remoteGestureUpdateHint');
const hotspots = Object.fromEntries(GESTURE_KEYS.map(k => {
  const b = document.createElement('button');
  b.setAttribute('class', 'remote-hotspot rect');
  b.setAttribute('data-btn', k);
  grid.appendChild(b);
  return [k, b];
}));

function legacyApp() {
  const app = Object.create(HarmonyAppRemotesScreen.prototype);
  app.selectedRemoteSlot = 1;
  app.remoteContextMode = 'activity';
  app.remoteSelectedActivityId = '10';
  app.remoteIsScreenless = false;
  app.remoteGestures = 'yes';
  app.remoteMapData = { activities: {}, devices: {} };
  app.inventory = { devices: [] };
  return app;
}

await t.check('the section shows for an activity of a touchscreen remote only', async () => {
  const app = legacyApp();
  app.updateRemoteButtonStates();
  assert.equal(panel.style.display, '', 'not shown for the activity');
  app.remoteSelectedActivityId = '-1';
  app.updateRemoteButtonStates();
  assert.equal(panel.style.display, 'none', 'shown in Off / Idle');
  app.remoteSelectedActivityId = '10';
  app.remoteContextMode = 'device';
  app.updateRemoteButtonStates();
  assert.equal(panel.style.display, 'none', 'shown for a device');
  app.remoteContextMode = 'activity';
  app.remoteIsScreenless = true;
  app.updateRemoteButtonStates();
  assert.equal(panel.style.display, 'none', 'shown for a remote without a screen');
});

await t.check('a remote without the gesture screen gets the note, not the keys', async () => {
  const app = legacyApp();
  app.remoteGestures = 'no';
  app.updateRemoteButtonStates();
  assert.equal(panel.style.display, '', 'the section is hidden');
  assert.equal(grid.style.display, 'none', 'the keys are shown');
  assert.equal(note.style.display, '', 'no note');
  for (const support of ['yes', 'unknown']) {
    app.remoteGestures = support;
    app.updateRemoteButtonStates();
    assert.equal(grid.style.display, '', `${support}: the keys are hidden`);
    assert.equal(note.style.display, 'none', `${support}: the note is shown`);
  }
});

await t.check('a bound gesture key shows as mapped', async () => {
  const app = legacyApp();
  app.remoteMapData.activities['10'] = { SwipeUp: { type: 'command', action: 'device_cmd', deviceId: '3', command: 'VolumeUp' } };
  app.updateRemoteButtonStates();
  assert.ok(hotspots.SwipeUp.classList.contains('mapped'), 'SwipeUp not shown as mapped');
  assert.ok(!hotspots.Tap.classList.contains('mapped'), 'Tap shown as mapped');
});

t.finish();
