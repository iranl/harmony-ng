// Both web UIs' remote key editors (and the legacy web remote's layout editor): when the slot's
// key map (the layouts) cannot be read, the editor must not save. Save posts the whole map and the Hub replaces remote_slotN_map.json with it, so a save
// after a failed read would drop every other binding of the slot.
// Runs in Node with a stand-in DOM and a stubbed fetch: no browser, no Hub.
import assert from 'node:assert/strict';
import { installFakeDom, allowJsonImports, makeChecker, texts, buttonByText } from './webui_fake_dom.mjs';

const { body } = installFakeDom();
await allowJsonImports();
const quietWarn = console.warn;
console.warn = () => {}; // the renderer is not in this build: it warns once

let calls = [];
let mapReply = { status: 503, body: { ok: false, error: 'Service Unavailable' } };
globalThis.fetch = async (url, opts = {}) => {
  const path = String(url).replace(/^https?:\/\/[^/]+/, '');
  calls.push({ path, method: opts.method || 'GET', body: opts.body });
  let r = { body: { ok: true } };
  if (path.startsWith('/api/rf-mapping?')) r = mapReply;
  else if (path.startsWith('/api/devices')) r = { body: { devices: [{ id: '3', name: 'TV', commands: [{ name: 'VolumeUp' }] }] } };
  return new Response(JSON.stringify(r.body), { status: r.status || 200 });
};
const saves = () => calls.filter(c => c.path.startsWith('/api/rf-mapping-save'));
const HUB_MAP = { activities: { 10: { VolumeUp: { type: 'command', deviceId: '3', command: 'VolumeUp' } } }, devices: {} };

const t = makeChecker('Web UI key editors after a failed key map read');

// ── New UI (frontend/src/views/setup/remote-buttons.js) ──
const { createButtonEditor } = await import('../frontend/src/views/setup/remote-buttons.js');

await t.check('new UI: a failed read shows the error and does not save', async () => {
  const editor = createButtonEditor();
  body.appendChild(editor.element);
  calls = [];
  mapReply = { status: 503, body: { ok: false, error: 'Service Unavailable' } };
  await editor.load(1);
  assert.ok(texts(body, 'toast-message').some(m => /Service Unavailable/.test(m)), 'the read error is not shown');
  const save = buttonByText(editor.element, 'Save to Hub');
  assert.equal(save.disabled, true, 'Save stays enabled');
  await save.fire('click');
  assert.equal(saves().length, 0, `the empty map was saved: ${saves()[0]?.body}`);
  editor.element.remove();
});

await t.check('new UI: the Hub\'s map and its "no map yet" reply still save', async () => {
  const editor = createButtonEditor();
  body.appendChild(editor.element);
  mapReply = { body: HUB_MAP };
  await editor.load(1);
  calls = [];
  const save = buttonByText(editor.element, 'Save to Hub');
  assert.equal(save.disabled, false);
  await save.fire('click');
  assert.equal(saves().length, 1);
  assert.deepEqual(JSON.parse(saves()[0].body).activities, HUB_MAP.activities);
  mapReply = { body: { ok: true, mappings: [] } };
  await editor.load(2);
  calls = [];
  await save.fire('click');
  assert.equal(saves().length, 1, 'an empty slot cannot be saved');
  editor.element.remove();
});

// ── Legacy UI (android-app/src/app/app_remotes_screen.js) ──
const { HarmonyAppRemotesScreen } = await import('../android-app/src/app/app_remotes_screen.js');
const { HarmonyClient } = await import('../android-app/src/api.js');

function legacyApp() {
  const app = Object.create(HarmonyAppRemotesScreen.prototype);
  app.client = new HarmonyClient();
  app.selectedRemoteSlot = 1;
  return app;
}

function legacySaveButton() {
  let btn = document.getElementById('remoteSaveAllBtn');
  if (!btn) {
    btn = document.createElement('button');
    btn.setAttribute('id', 'remoteSaveAllBtn');
    btn.textContent = 'Save All to Hub';
    body.appendChild(btn);
  }
  return btn;
}

await t.check('legacy UI: a failed read does not save', async () => {
  const app = legacyApp();
  const btn = legacySaveButton();
  mapReply = { status: 503, body: { ok: false, error: 'Service Unavailable' } };
  await app.loadRemoteMap();
  assert.equal(btn.disabled, true, 'Save All stays enabled');
  calls = [];
  await app.saveAllRemoteMappings();
  assert.equal(saves().length, 0, `the empty map was saved: ${saves()[0]?.body}`);
});

await t.check('legacy UI: a good read saves the Hub\'s map', async () => {
  const app = legacyApp();
  const btn = legacySaveButton();
  mapReply = { body: HUB_MAP };
  await app.loadRemoteMap();
  assert.equal(btn.disabled, false);
  calls = [];
  await app.saveAllRemoteMappings();
  assert.equal(saves().length, 1);
  assert.deepEqual(JSON.parse(saves()[0].body).activities, HUB_MAP.activities);
});

// ── Legacy UI, virtual remote layout editor (android-app/src/remote/engine_base.js) ──
// Its save posts every layout to /api/ui-remote-layout, which replaces web_remote_layouts.json
const { RemoteEngineBase } = await import('../android-app/src/remote/engine_base.js');

function layoutEngine(readReply) {
  const engine = Object.create(RemoteEngineBase.prototype);
  const posted = [];
  Object.assign(engine, {
    activeLayout: { grid: [{ deviceId: '3', command: 'VolumeUp' }] },
    currentScope: 'activity',
    currentTarget: { id: '10', name: 'Watch TV' },
    triggerHaptic: async () => {},
    client: {
      getUiRemoteLayout: async () => { if (readReply instanceof Error) throw readReply; return readReply; },
      saveUiRemoteLayout: async (data) => { posted.push(data); return { ok: true }; },
    },
  });
  return { engine, posted };
}

await t.check('legacy UI: the layout editor does not save over layouts it could not read', async () => {
  const alerts = [];
  const quietAlert = globalThis.alert;
  globalThis.alert = (m) => alerts.push(String(m));
  try {
    const { engine, posted } = layoutEngine(new Error('The stored remote layouts are 262144 bytes'));
    await engine.saveCurrentLayoutToHub();
    assert.equal(posted.length, 0, 'the layouts were saved over after a failed read');
    assert.ok(alerts.some(m => /262144/.test(m)), 'the read error is not shown: ' + alerts.join(' | '));
  } finally {
    globalThis.alert = quietAlert;
  }
});

await t.check('legacy UI: the layout editor keeps the other layouts it read', async () => {
  const quietAlert = globalThis.alert;
  globalThis.alert = () => {};
  try {
    const other = { grid: [{ deviceId: '4', command: 'Play' }] };
    const { engine, posted } = layoutEngine({ ok: true, layouts: { device_4: other } });
    await engine.saveCurrentLayoutToHub();
    assert.equal(posted.length, 1);
    assert.deepEqual(posted[0].layouts.device_4, other);
    assert.deepEqual(posted[0].layouts.activity_10, engine.activeLayout);
  } finally {
    globalThis.alert = quietAlert;
  }
});

console.warn = quietWarn;
t.finish();
