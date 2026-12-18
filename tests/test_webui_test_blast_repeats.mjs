// The Test buttons of both web UIs send a Pronto code as a tap of the saved command sends it: the
// device's pressMinRepeats as the press's N in POST /api/ir-send (API.md 5.1), 0 included, and
// nothing when the device has none (the Hub then uses 3). The legacy buttons send on the device's
// controlPort, as the new UI's do (none: all ports).
// - new UI: sendDirectPronto()
// - legacy UI (also the Android app): sendDirectPronto(), the IR database's "Test pasted
//   Pronto" and the command editor's Test
// Runs in Node with a stand-in DOM and a stubbed fetch: no browser, no Hub.
import assert from 'node:assert/strict';
import { installFakeDom, allowJsonImports, makeChecker } from './webui_fake_dom.mjs';

const { body } = installFakeDom();
await allowJsonImports();
const quietWarn = console.warn;
console.warn = () => {};

const calls = [];
globalThis.fetch = async (url, opts = {}) => {
  const path = String(url).replace(/^https?:\/\/[^/]+/, '');
  calls.push({ path, body: opts.body });
  return new Response(JSON.stringify({ ok: true }), { status: 200 });
};
globalThis.alert = () => {};

const PRONTO = '0000 006D 0000 0001 0010 0010';
const sent = () => {
  const req = calls.filter(c => c.path.startsWith('/api/ir-send')).pop();
  assert.ok(req, JSON.stringify(calls.map(c => c.path)));
  return JSON.parse(req.body);
};

const t = makeChecker('Web UI Test Blast: the device\'s pressMinRepeats');

const { api } = await import('../frontend/src/api/index.js');
for (const [given, want] of [[0, 0], [1, 1], [3, 3], [undefined, undefined], [null, undefined], ['', undefined]]) {
  await t.check(`new UI: pressMinRepeats ${JSON.stringify(given)} sends repeats ${want}`, async () => {
    calls.length = 0;
    await api.sendDirectPronto(PRONTO, 4, given);
    const b = sent();
    assert.equal(b.repeats, want, JSON.stringify(b));
    assert.equal(b.port, 4);
  });
}

const { HarmonyClient } = await import('../android-app/src/api.js');
for (const [given, want] of [[0, 0], [2, 2], [undefined, undefined], ['', undefined]]) {
  await t.check(`legacy UI: pressMinRepeats ${JSON.stringify(given)} sends repeats ${want}`, async () => {
    calls.length = 0;
    await new HarmonyClient().sendDirectPronto(PRONTO, 7, given);
    assert.equal(sent().repeats, want);
  });
}

function input(id, value) {
  const el = document.createElement('input');
  el.setAttribute('id', id);
  el.value = value;
  body.appendChild(el);
  return el;
}

const INVENTORY = { devices: [{ id: '5', name: 'Sky', type: 'IR', pressMinRepeats: 0, controlPort: 2, commands: [] },
                              { id: '6', name: 'TV', type: 'IR', commands: [] }] };

await t.check('legacy UI: Test pasted Pronto sends the selected device\'s pressMinRepeats', async () => {
  const { HarmonyAppEventsActions } = await import('../android-app/src/app/app_events_actions.js');
  const app = Object.create(HarmonyAppEventsActions.prototype);
  app.client = new HarmonyClient();
  app.inventory = INVENTORY;
  const btn = document.createElement('button');
  btn.setAttribute('id', 'btnTestPastedPronto');
  body.appendChild(btn);
  input('irdbPaste', PRONTO);
  const sel = input('manageDeviceSelect', '5');
  try {
    app.bindIrAndSettingsEvents();
  } catch (err) {
    // later bindings of the method need more of the app; the button's is the first
    if (!(btn.listeners.click || []).length) throw err;
  }
  calls.length = 0;
  await btn.click();
  assert.equal(sent().repeats, 0, 'device 5 is at pressMinRepeats 0');
  assert.equal(sent().port, 2, 'device 5 sends on its controlPort');
  sel.value = '6';
  calls.length = 0;
  await btn.click();
  assert.equal(sent().repeats, undefined, 'device 6 has none');
  assert.equal(sent().port, 7, 'device 6 has no controlPort: all ports');
});

await t.check('legacy UI: the command editor\'s Test sends the device\'s pressMinRepeats', async () => {
  const { HarmonyAppEventsNav } = await import('../android-app/src/app/app_events_nav.js');
  const app = Object.create(HarmonyAppEventsNav.prototype);
  app.client = new HarmonyClient();
  app.inventory = INVENTORY;
  const btn = document.createElement('button');
  btn.setAttribute('id', 'btnCmdEditTest');
  body.appendChild(btn);
  input('editCmdDevId', '5');
  input('editCmdPayload', PRONTO);
  try {
    app.bindNavigationAndDeviceEvents();
  } catch (err) {
    // other bindings of the method may need more of the app than this stand-in has
    if (!(btn.listeners.click || []).length) throw err;
  }
  calls.length = 0;
  await btn.click();
  assert.equal(sent().repeats, 0);
  assert.equal(sent().port, 2, 'on the device\'s controlPort');
  input('editCmdPort', '4');
  calls.length = 0;
  await btn.click();
  assert.equal(sent().port, 4, 'the command\'s own Emitter Port comes first');
});

await t.check('legacy UI: the command editor\'s Test sends a changed Bluetooth code as typed (#725)', async () => {
  const { HarmonyAppEventsNav } = await import('../android-app/src/app/app_events_nav.js');
  const app = Object.create(HarmonyAppEventsNav.prototype);
  app.client = new HarmonyClient();
  app.inventory = { devices: [{ id: '8', name: 'PC', type: 'BT', commands: [] }] };
  // the editor of the check above: its ids would come first
  for (const id of ['btnCmdEditTest', 'editCmdDevId', 'editCmdPayload', 'editCmdPort']) {
    document.getElementById(id)?.remove();
  }
  const btn = document.createElement('button');
  btn.setAttribute('id', 'btnCmdEditTest');
  body.appendChild(btn);
  const modal = document.createElement('div');
  modal.setAttribute('id', 'cmdEditModal');
  modal.dataset.deviceType = 'BT';
  modal.dataset.commandId = '3';
  modal.dataset.savedCode = 'HID:07:0022';
  modal.dataset.btHost = 'AA:BB:CC:DD:EE:01';
  body.appendChild(modal);
  input('editCmdDevId', '8');
  input('editCmdName', 'Five');
  const payload = input('editCmdPayload', 'HID:07:001E');
  try {
    app.bindNavigationAndDeviceEvents();
  } catch (err) {
    if (!(btn.listeners.click || []).length) throw err;
  }
  calls.length = 0;
  await btn.click();
  const key = calls.find(c => c.path.startsWith('/api/bt-key'));
  assert.ok(key, JSON.stringify(calls.map(c => c.path)));
  assert.equal(JSON.parse(key.body).key, 'HID:07:001E', 'the typed code, not the saved one');
  assert.equal(JSON.parse(key.body).target, 'AA:BB:CC:DD:EE:01');
  assert.ok(!calls.some(c => c.path.startsWith('/api/ir-send')));
  payload.value = 'HID:07:0022';
  calls.length = 0;
  await btn.click();
  assert.equal(sent().commandId, '3', 'unchanged: the saved command goes out');
});

console.warn = quietWarn;
t.finish();
