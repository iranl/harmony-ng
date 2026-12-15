// Both web UIs' RF remote pages:
// - legacy UI: "Auto-Map Standard Keys" is wired to its button and maps each key from the first
//   alias the device has (Back is not taken by an Exit command listed before it)
// - both UIs: a remote without a screen (Companion, Smart Control) cannot pick a device, so the
//   editor offers no per-device bindings for it
// - both UIs: Clear Map empties the editor only; the Hub keeps its map until a save
// Runs in Node with a stand-in DOM and a stubbed fetch: no browser, no Hub.
import { mapFixture } from './map_fixture.mjs';
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { installFakeDom, allowJsonImports, makeChecker } from './webui_fake_dom.mjs';

const { body } = installFakeDom();
await allowJsonImports();
const quietWarn = console.warn;
console.warn = () => {};

const SHIELD = { id: '7', name: 'SHIELD TV', commands: ['Exit', 'Back', 'DirectionUp', 'Select', 'PlayPause', 'VolumeUp', 'PowerOff'].map(name => ({ name })) };
const slots = (model) => Array.from({ length: 6 }, (_, i) => ({ slot: i + 1, active: i === 2, address: i === 2 ? '0A0B0C0D' : 'None',
  model: i === 2 ? model : 'unknown', has_screen: !(i === 2 && model === 'smart_control'), name: i === 2 ? 'Remote (Slot 3)' : '' }));
let rfModel = 'smart_control';
globalThis.fetch = async (url) => {
  const path = String(url).replace(/^https?:\/\/[^/]+/, '');
  let r = mapFixture(path, [SHIELD]);
  if (path.startsWith('/api/rf/status')) r = { ok: true, running: true, slots: slots(rfModel) };
  else if (path.startsWith('/api/rf-mapping?')) r = { activities: {}, devices: {} };
  else if (path.startsWith('/api/devices')) r = { devices: [SHIELD] };
  else if (path.startsWith('/api/services')) r = { rf_enabled: true };
  return new Response(JSON.stringify(r), { status: 200 });
};

const t = makeChecker('Web UI remote slots: auto-map, screenless remotes');

function el(tag, id, parent = body) {
  const e = document.createElement(tag);
  e.setAttribute('id', id);
  parent.appendChild(e);
  return e;
}

// ── Legacy UI ──
const { HarmonyAppRemotesScreen } = await import('../android-app/src/app/app_remotes_screen.js');
const { HarmonyClient } = await import('../android-app/src/api.js');

function legacyApp() {
  const app = Object.create(HarmonyAppRemotesScreen.prototype);
  app.client = new HarmonyClient();
  app.inventory = { devices: [SHIELD] };
  app.activitiesData = { activities: [{ id: '5', name: 'Watch SHIELD' }] };
  app.remoteMapData = { activities: {}, devices: {} };
  app.remoteContextMode = 'activity';
  app.remoteSelectedActivityId = '5';
  return app;
}

await t.check('legacy UI: the Auto-Map button is wired to autoMapRemotePreset', async () => {
  const src = readFileSync(new URL('../android-app/src/app/app_events_actions.js', import.meta.url), 'utf8');
  assert.match(src, /getElementById\('remoteRunPresetBtn'\)\?\.addEventListener\('click', \(\) => this\.autoMapRemotePreset\(\)\)/);
  const html = readFileSync(new URL('../android-app/index.html', import.meta.url), 'utf8');
  assert.match(html, /id="remoteRunPresetBtn"/);
});

await t.check('legacy UI: auto-map takes the first alias, PlayPause for Play and Pause, no PowerOffActivity', async () => {
  const app = legacyApp();
  const preset = el('select', 'remotePresetDevice');
  const o = document.createElement('option'); o.value = '7'; preset.appendChild(o);
  preset.value = '7';
  app.autoMapRemotePreset();
  const m = app.remoteMapData.activities['5'];
  assert.equal(m.Back?.command, 'Back', `Back got ${m.Back?.command}`);
  assert.equal(m.Exit?.command, 'Exit');
  assert.equal(m.Play?.command, 'PlayPause');
  assert.equal(m.Pause?.command, 'PlayPause');
  assert.equal(m.DirectionUp?.deviceId, '7');
  assert.equal(m.PowerOffActivity, undefined, 'hub_rf never reads a PowerOffActivity mapping');
  preset.remove();
});

await t.check('legacy UI: auto-map in device scope takes the edited device, not the preset one', async () => {
  const TV = { id: '9', name: 'TV', commands: ['Return', 'Up', 'Enter'].map(name => ({ name })) };
  const app = legacyApp();
  app.inventory = { devices: [SHIELD, TV] };
  app.remoteContextMode = 'device';
  app.remoteSelectedDeviceId = '9';
  const preset = el('select', 'remotePresetDevice');
  for (const v of ['7', '9']) { const o = document.createElement('option'); o.value = v; preset.appendChild(o); }
  preset.value = '7';
  app.autoMapRemotePreset();
  const m = app.remoteMapData.devices['9'];
  assert.equal(preset.value, '9', 'the preset select follows the edited device');
  assert.equal(m.Back?.command, 'Return');
  assert.equal(m.DirectionUp?.deviceId, '9');
  assert.equal(app.remoteMapData.devices['7'], undefined);
  preset.remove();
});

await t.check('legacy UI: a Smart Control slot hides the per-device scope and leaves device scope', async () => {
  const app = legacyApp();
  app.selectedRemoteSlot = 3;
  app.remoteContextMode = 'device';
  const wrap = el('div', 'ctxWrap');
  const ctxSel = el('select', 'remoteContextModeSelect', wrap);
  for (const v of ['activity', 'device']) { const o = document.createElement('option'); o.value = v; ctxSel.appendChild(o); }
  ctxSel.value = 'device';
  const aW = el('div', 'remoteActivitySelectWrap'); aW.style.display = 'none';
  const dW = el('div', 'remoteDeviceSelectWrap'); dW.style.display = 'block';
  rfModel = 'smart_control';
  await app.loadRemoteView();
  assert.equal(wrap.style.display, 'none');
  assert.equal(app.remoteContextMode, 'activity');
  assert.equal(ctxSel.value, 'activity');
  assert.equal(aW.style.display, 'block');
  assert.equal(dW.style.display, 'none');
  rfModel = 'juniper';
  await app.loadRemoteView();
  assert.equal(wrap.style.display, '', 'a touchscreen remote keeps the scope choice');
  wrap.remove(); aW.remove(); dW.remove();
});

await t.check('Android Companion keys run down each column and keep their RF bindings', async () => {
  const app = legacyApp();
  rfModel = 'companion';
  app.selectedRemoteSlot = 3;
  const root = el('div', 'companionTest');
  const label = el('span', 'remoteSelectedBtnLabel', root);
  const html = readFileSync(new URL('../android-app/index.html', import.meta.url), 'utf8');
  const buttons = [...html.matchAll(/<button [^>]*class="[^"]*comp-ha-row[^"]*"[^>]*>/g)];
  const positions = new Map();
  for (const [tag] of buttons) {
    const key = tag.match(/data-btn="([^"]+)"/)[1];
    const button = el('button', key, root);
    button.className = 'remote-hotspot comp-ha-row';
    button.setAttribute('data-btn', key);
    button.setAttribute('data-i18n-title', tag.match(/data-i18n-title="([^"]+)"/)[1]);
    const [, x, y] = tag.match(/left:([\d.]+)%;top:([\d.]+)%/);
    positions.set(key, [Number(x), Number(y)]);
  }
  try {
    await app.loadRemoteView();
    assert.equal(buttons.length, 6);
    assert.deepEqual(positions.get('RockerUp'), [41, 9.6]);
    assert.deepEqual(positions.get('RockerDown'), [41, 13.2]);
    const keys = [
      ['Ha1', 14, 9.6, 'Light 1 · HA1'],
      ['Ha2', 14, 13.2, 'Light 2 · HA2'],
      ['Ha3', 64, 9.6, 'Plug 1 · HA3'],
      ['Ha4', 64, 13.2, 'Plug 2 · HA4'],
    ];
    const bindings = Object.fromEntries(keys.map(([id], i) => [id, { type: 'command', command: 'Button' + (i + 1) }]));
    app.remoteMapData.activities['-1'] = structuredClone(bindings);
    for (const [id, x, y, name] of keys) {
      assert.deepEqual(positions.get(id), [x, y]);
      app.selectRemoteButton(id, true);
      assert.equal(label.textContent, name);
      assert.equal(app.remoteSelectedBtn, id);
      assert.equal(document.getElementById(id).classList.contains('selected'), true);
      assert.deepEqual(app.resolveActivityBinding('-1', app.remoteSelectedBtn).mapping, bindings[id]);
    }
    assert.deepEqual(app.remoteMapData.activities['-1'], bindings);
    rfModel = 'elite';
    await app.loadRemoteView();
    app.selectRemoteButton('Ha2', true);
    assert.equal(label.textContent, 'Ha2', 'a touchscreen slot keeps its own key names');
  } finally {
    root.remove();
    rfModel = 'juniper';
  }
});

// ── New UI ──
const { createButtonEditor } = await import('../frontend/src/views/setup/remote-buttons.js');

await t.check('new UI: no device bindings for a remote without a screen', async () => {
  const editor = createButtonEditor();
  body.appendChild(editor.element);
  await editor.load(3);
  const ctxValues = () => [...editor.element.querySelectorAll('option')].map(o => o.value).filter(v => /^[ad]:/.test(v));
  assert.ok(ctxValues().includes('d:7'), 'the touchscreen editor lists the device');
  editor.setScreenless(true);
  assert.ok(!ctxValues().some(v => v.startsWith('d:')), `device contexts left: ${ctxValues()}`);
  editor.setScreenless(false);
  assert.ok(ctxValues().includes('d:7'));
  editor.element.remove();
});

await t.check('legacy UI: Clear Map empties the editor copy only, Save All writes it', async () => {
  const html = readFileSync(new URL('../android-app/index.html', import.meta.url), 'utf8');
  assert.match(html, /id="remoteClearMapBtn"/);
  assert.match(html, /id="b25ClearMapBtn"/);
  const app = legacyApp();
  app.selectedRemoteSlot = 3;
  await app.loadRemoteMap();
  app.remoteMapData = { activities: { '5': { Select: { command: 'Select', deviceId: '7' } } }, devices: { '7': { Back: { command: 'Back' } } } };
  app.updateRemoteButtonStates = () => {};
  app.selectRemoteButton = () => {};
  app.renderRemoteScreenButtons = () => {};
  const posts = [];
  const realFetch = globalThis.fetch;
  globalThis.fetch = async (url, opts = {}) => {
    if ((opts.method || 'GET') !== 'GET') posts.push({ path: String(url).replace(/^https?:\/\/[^/]+/, ''), body: opts.body });
    return realFetch(url, opts);
  };
  try {
    await app.clearAllRemoteMappings();
    assert.deepEqual(app.remoteMapData, { activities: {}, devices: {} });
    assert.equal(posts.length, 0, `clear sent ${JSON.stringify(posts)}`);
    await app.saveAllRemoteMappings();
    assert.equal(posts.length, 1);
    assert.equal(posts[0].path, '/api/rf-mapping-save?slot=3');
    assert.deepEqual(JSON.parse(posts[0].body), { activities: {}, devices: {} });

    // Bluetooth remote: activities go, the remote's name, address and other fields stay
    app.b25MapData = { remote: { name: 'B25', bdaddr: 'AA', extra: 1 }, activities: { '-1': { power: { command: 'X' } } } };
    app.updateB25ButtonStates = () => {};
    app.selectB25Button = () => {};
    posts.length = 0;
    await app.clearAllB25Mappings();
    assert.equal(posts.length, 0);
    assert.deepEqual(app.b25MapData, { remote: { name: 'B25', bdaddr: 'AA', extra: 1 }, activities: {} });
  } finally {
    globalThis.fetch = realFetch;
  }
});

await t.check('new UI: Clear Map is a draft edit, Revert brings the map back', async () => {
  const { confirm } = await import('../frontend/src/components/confirm.js');
  const realAsk = confirm.ask;
  confirm.ask = async () => true;
  const realFetch = globalThis.fetch;
  const posts = [];
  globalThis.fetch = async (url, opts = {}) => {
    const path = String(url).replace(/^https?:\/\/[^/]+/, '');
    if ((opts.method || 'GET') !== 'GET') posts.push(path);
    if (path.startsWith('/api/rf-mapping?')) {
      return new Response(JSON.stringify({ activities: { '-1': { VolumeUp: { action: 'command', deviceId: '7', command: 'VolumeUp' } } }, devices: {} }), { status: 200 });
    }
    return realFetch(url, opts);
  };
  const editor = createButtonEditor();
  body.appendChild(editor.element);
  try {
    await editor.load(3);
    const badge = [...editor.element.querySelectorAll('.badge')].find(b => /Unsaved/.test(b.textContent));
    const button = text => [...editor.element.querySelectorAll('button')].find(b => b.textContent === text);
    const hereKeys = () => editor.element.querySelectorAll('.eb-key.eb-here').length;
    assert.ok(hereKeys() > 0, 'the loaded map binds a key');
    assert.equal(badge.style.display, 'none');
    await button('Clear Map').click();
    assert.equal(posts.length, 0, `clear sent ${posts}`);
    assert.equal(hereKeys(), 0, 'no key bound after the clear');
    assert.equal(badge.style.display, '', 'the clear is an unsaved change');
    await button('Revert').click();
    assert.equal(hereKeys() > 0, true, 'Revert loads the Hub map again');
    assert.equal(badge.style.display, 'none');
  } finally {
    editor.element.remove();
    confirm.ask = realAsk;
    globalThis.fetch = realFetch;
  }
});

await t.check('new UI: Smart Keyboard shows its custom button layout and binds Media / PlayPause', async () => {
  const editor = createButtonEditor();
  body.appendChild(editor.element);
  try {
    await editor.load(3);
    editor.setScreenless(true);
    editor.setModel('smart_keyboard');
    const kbWrap = editor.element.querySelector('.eb-smart-keyboard');
    assert.ok(kbWrap, 'smart keyboard layout container exists');
    assert.equal(kbWrap.style.display, '', 'smart keyboard layout is shown');
    const mediaBtn = kbWrap.querySelector('[data-key="Media"]');
    const playPauseBtn = kbWrap.querySelector('[data-key="PlayPause"]');
    const keyABtn = kbWrap.querySelector('[data-key="KeyA"]');
    const f1Btn = kbWrap.querySelector('[data-key="F1"]');
    const spaceBtn = kbWrap.querySelector('[data-key="Space"]');
    assert.ok(mediaBtn && playPauseBtn && keyABtn && f1Btn && spaceBtn, 'Smart Keyboard media and QWERTY hotspots are present');
    editor.setModel('smart_control');
    assert.equal(kbWrap.style.display, 'none', 'Smart Keyboard layout hides for non-keyboard remotes');
  } finally {
    editor.element.remove();
  }
});

console.warn = quietWarn;
t.finish();
