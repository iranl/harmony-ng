// Legacy web UI, device setup page, Bluetooth pairing (PR #297 review, pass 2, finding 2):
// - the pairing poll follows pairing mode (bt-status host.pairing), which lasts up to 360 s (390 s
//   with a held PIN request): a PIN host's second request still gets its box; a failed status
//   read is no end; the poll stops a few ticks after pairing mode ends
// - the PIN entry: spaces are dropped, anything else that is not 1 to 16 digits asks again with
//   the invalid-entry text, and only a dismissed entry cancels the held request
// - (#297 follow-up, iranl's note 4) the entry is a box on the page, not window.prompt: a prompt
//   blocked the page, so the poll stopped while it was open (and the Android webview froze); the
//   box leaves the poll running and goes away, without a cancel, when the request ends
// - (pass 2, smaller point) only a host that was not known when pairing started is linked to the
//   device: a host paired earlier that reconnects during pairing mode is not
// - after a refused entered code (bt-status pin.reason "wrong_pin") both UIs say so (bt_pin_wrong),
//   not "did not accept PIN 0000" (bt_pin_required), which stays for the 0000 case
// - (pass 2, smaller point) the PS3 preset group of the device editor says it needs a host paired
//   as PlayStation 3 (hub_btstack drops PS3 codes for any other host)
// setInterval is the test's own: each 2 s tick is run by hand. window.prompt only counts calls.
// Runs in Node with a stand-in DOM: no browser, no Hub.
import assert from 'node:assert/strict';
import { installFakeDom, makeChecker, tick, allowJsonImports } from './webui_fake_dom.mjs';

const { body } = installFakeDom();
await allowJsonImports();
globalThis.location.hash = '';
const PS3 = '00:11:22:33:44:03';
const NONE = { state: 'none', addr: '', name: '' };
const status = (pairing, pin = NONE, hosts = []) => ({
  pid: 42, backend: 'btstack', state: 'running',
  host: { addr: '', name: '', connected: false, pairing },
  hosts, pin, remote: { addr: '00:00:00:00:00:00', connected: false },
});
let current = status(false);
let statusFails = false;
let posts = [];
globalThis.fetch = async (url, opts) => {
  const path = new URL(String(url), 'http://192.168.1.20/').pathname;
  if (opts && opts.method === 'POST') {
    posts.push(path + ' ' + opts.body);
    return new Response(JSON.stringify({ ok: true, cancelled: false }), { status: 200, headers: { 'Content-Type': 'application/json' } });
  }
  if (path === '/api/bt-status' && statusFails) throw new TypeError('Failed to fetch');
  const reply = path === '/api/bt-status' ? current
    : path === '/api/inventory' ? { devices: [{ id: '7', name: 'PlayStation', type: 'BT' }], activities: [] } : {};
  return new Response(JSON.stringify(reply), { status: 200, headers: { 'Content-Type': 'application/json' } });
};
const intervals = [];
globalThis.setInterval = (fn) => { intervals.push({ fn, on: true }); return intervals.length; };
globalThis.clearInterval = (id) => { if (intervals[id - 1]) intervals[id - 1].on = false; };
let prompts = [];
globalThis.prompt = (text) => { prompts.push(text); return null; };
globalThis.alert = () => {};

for (const [id, tag] of [['btnCurDevBtStartPair', 'button'], ['btnCurDevBtCancelPair', 'button'], ['curDevBtPairHelp', 'div'],
  ['curDevBtPairStatusMsg', 'div'], ['curDevBtPairProfile', 'select']]) {
  const e = document.createElement(tag); e.id = id; body.appendChild(e);
}
const quiet = [console.error, console.warn];
console.error = console.warn = () => {};
const { HarmonyApp } = await import('../android-app/src/app.js');
const app = new HarmonyApp();
const startBtn = document.getElementById('btnCurDevBtStartPair');
if (!(startBtn.listeners.click || []).length) app.bindNavigationAndDeviceEvents();
[console.error, console.warn] = quiet;
app.inventory = { devices: [{ id: '7', name: 'PlayStation', type: 'BT' }] };
app.currentTab = 'ir-studio';
app.selectedIrDeviceId = '7';
const en = (await import('../android-app/src/i18n/en.js')).default;

const start = async (before = status(false)) => {
  intervals.length = 0; posts = []; prompts = [];
  app._btPairPollTimer = null; app._btPinPrompted = false;
  current = before;
  await startBtn.fire('click');
  await tick(10);
};
// one 2 s tick of the poll with the given status; false once the poll has stopped
const pollTick = async (st) => {
  if (st) current = st;
  const iv = intervals[intervals.length - 1];
  if (!iv || !iv.on) return false;
  await iv.fn();
  await tick(5);
  return iv.on;
};
const pins = () => posts.filter(p => p.startsWith('/api/bt-pairing-pin'));
const links = () => posts.filter(p => p.startsWith('/api/bt-link-device'));
const held = status(true, { state: 'waiting', addr: PS3, name: '' }, [{ addr: PS3, name: 'Host ' + PS3, connected: true, paired: false }]);

const fill = (text, name) => text.replace('{name}', name);
const wrong = (reason) => ({ state: 'required', addr: PS3, name: '', reason });
// the PIN box of the device setup page
const box = () => document.getElementById('btPinDialog');
const boxOpen = () => !!box() && box().style.display !== 'none';
const typeCode = async (code, how = 'click') => {
  const input = document.getElementById('btPinDialogInput');
  input.value = code;
  if (how === 'enter') await input.fire('keydown', { key: 'Enter' });
  else await document.getElementById('btPinDialogSend').fire('click');
  await tick(5);
};

const t = makeChecker('Legacy web UI: device setup page, Bluetooth pairing poll and PIN box');

await t.check('a held request opens a box on the page, not window.prompt, and the poll keeps running', async () => {
  await start();
  assert.ok(await pollTick(held), 'the tick ended and the poll is still on');
  assert.equal(prompts.length, 0, 'window.prompt was called');
  assert.ok(boxOpen(), 'the PIN box is shown');
  assert.equal(document.getElementById('btPinDialogMsg').textContent, fill(en.bt_pin_waiting, PS3));
  assert.ok(await pollTick(held) && await pollTick(held), 'later ticks run while the box is open');
  assert.equal(prompts.length, 0);
  assert.deepEqual(pins(), [], 'nothing sent while the user types');
});

await t.check('a code typed with spaces is sent without them, no cancel', async () => {
  await start();
  await pollTick(held);
  await typeCode('1234 5678');
  assert.deepEqual(pins(), ['/api/bt-pairing-pin {"pin":"12345678"}']);
  assert.ok(!boxOpen());
});

await t.check('a bad entry asks again with the invalid-entry text; only the good code is sent (Enter sends)', async () => {
  await start();
  await pollTick(held);
  await typeCode('12a4');
  assert.ok(boxOpen(), 'the box stays');
  assert.equal(document.getElementById('btPinDialogError').textContent, en.bt_pin_invalid);
  assert.deepEqual(pins(), []);
  await typeCode('842631', 'enter');
  assert.deepEqual(pins(), ['/api/bt-pairing-pin {"pin":"842631"}']);
});

await t.check('a dismissed box cancels the held request (Cancel, Escape), once', async () => {
  await start();
  await pollTick(held);
  await document.getElementById('btPinDialogCancel').fire('click');
  await tick(5);
  assert.deepEqual(pins(), ['/api/bt-pairing-pin {"cancel":true}']);
  assert.ok(!boxOpen());
  await pollTick(held);
  assert.ok(!boxOpen(), 'not shown again for the same held request');
  await start();
  await pollTick(held);
  await document.getElementById('btPinDialogInput').fire('keydown', { key: 'Escape' });
  await tick(5);
  assert.deepEqual(pins(), ['/api/bt-pairing-pin {"cancel":true}']);
});

await t.check('a failed status read leaves the box open with what was typed', async () => {
  await start();
  await pollTick(held);
  document.getElementById('btPinDialogInput').value = '8426';
  statusFails = true;
  const alive = await pollTick();
  statusFails = false;
  assert.ok(alive);
  assert.ok(boxOpen(), 'the box stays after the failed read');
  await pollTick(held);
  assert.ok(boxOpen());
  assert.equal(document.getElementById('btPinDialogInput').value, '8426', 'the typed digits stay');
  assert.deepEqual(pins(), []);
});

await t.check('the box goes, with nothing sent, when the request ends or pairing is cancelled', async () => {
  await start();
  await pollTick(held);
  await pollTick(status(true, wrong('default_refused')));
  assert.ok(!boxOpen(), 'the host gave up: box hidden');
  assert.deepEqual(pins(), []);
  await pollTick(held);
  assert.ok(boxOpen(), 'its next held request opens it again');
  await document.getElementById('btnCurDevBtCancelPair').fire('click');
  await tick(5);
  assert.ok(!boxOpen(), 'Cancel pairing hides it');
  assert.deepEqual(pins(), []);
});

await t.check('the poll runs as long as pairing mode: a second PIN request at 300 s still gets its box', async () => {
  await start();
  let n = 0;
  while (n < 149 && await pollTick(status(true))) n++;
  assert.equal(n, 149, 'the poll was still running at 298 s');
  assert.ok(await pollTick(held));
  await typeCode('842631');
  assert.deepEqual(pins(), ['/api/bt-pairing-pin {"pin":"842631"}']);
});

await t.check('failed status reads do not stop it', async () => {
  await start();
  await pollTick(status(true));
  statusFails = true;
  let alive = true;
  for (let i = 0; i < 60 && alive; i++) alive = await pollTick();
  statusFails = false;
  assert.ok(alive);
});

await t.check('it stops a few ticks after pairing mode ends with nothing paired', async () => {
  await start();
  await pollTick(status(true));
  let n = 0;
  while (await pollTick(status(false)) && n < 50) n++;
  assert.ok(n >= 2 && n <= 4, `stopped after ${n + 1} ticks`);
  assert.equal(startBtn.disabled, false);
});

await t.check('never past 400 s, even if the status keeps saying pairing', async () => {
  await start();
  let n = 0;
  while (await pollTick(status(true)) && n < 400) n++;
  assert.equal(n + 1, 201);
});

await t.check('a status without pairing mode ever on keeps the old 92 s', async () => {
  await start();
  let n = 0;
  while (await pollTick(status(false)) && n < 400) n++;
  assert.equal(n + 1, 46);
});

const SHIELD = { addr: '00:11:22:33:44:02', name: 'Shield', connected: false, paired: true };
const NEW = { addr: '00:11:22:33:44:05', name: 'Living TV', connected: false, paired: true };

await t.check('a host paired before that reconnects during pairing mode is not linked to the device', async () => {
  await start(status(false, NONE, [SHIELD]));
  const back = { ...SHIELD, connected: true };
  const st = status(true, NONE, [back]);
  st.host = { addr: SHIELD.addr, name: 'Shield', connected: true, pairing: true };
  await pollTick(st);
  assert.deepEqual(links(), []);
});

await t.check('the new host is linked, also while a known host is connected', async () => {
  await start(status(false, NONE, [SHIELD]));
  const st = status(false, NONE, [{ ...SHIELD, connected: true }, { ...NEW, connected: true }]);
  st.host = { addr: SHIELD.addr, name: 'Shield', connected: true, pairing: false };
  await pollTick(st);
  assert.deepEqual(links(), ['/api/bt-link-device {"bdaddr":"00:11:22:33:44:05","deviceId":"7"}']);
});

await t.check('the PS3 preset group carries its note, the other groups none', async () => {
  const cont = document.createElement('div'); cont.id = 'btPresetsContainer'; body.appendChild(cont);
  app.renderBtPresetsList({ id: '7', commands: [] });
  const html = cont.innerHTML;
  assert.equal((html.match(/bt-preset-note/g) || []).length, 1);
  const note = html.indexOf(en.btkey_cat_ps3_note);
  assert.ok(note > html.indexOf(en.btkey_cat_ps3) && note < html.indexOf('PS3:43'), 'the note under the PS3 heading');
});


await t.check('legacy UI, device setup page: a refused code shows bt_pin_wrong, a refused 0000 bt_pin_required', async () => {
  const msg = document.getElementById('curDevBtPairStatusMsg');
  await start();
  await pollTick(status(true, wrong('wrong_pin')));
  assert.equal(msg.textContent, fill(en.bt_pin_wrong, PS3));
  await pollTick(status(true, wrong('default_refused')));
  assert.equal(msg.textContent, fill(en.bt_pin_required, PS3));
});

await t.check('legacy UI, Bluetooth page: the PIN box says which code was refused', async () => {
  for (const [id, tag] of [['btPinBox', 'div'], ['btPinMsg', 'div'], ['btPinRow', 'div'], ['btPinInput', 'input']]) {
    if (!document.getElementById(id)) { const e = document.createElement(tag); e.id = id; body.appendChild(e); }
  }
  app.renderBtPin(wrong('wrong_pin'));
  assert.equal(document.getElementById('btPinMsg').textContent, fill(en.bt_pin_wrong, PS3));
  app.renderBtPin(wrong(null));
  assert.equal(document.getElementById('btPinMsg').textContent, fill(en.bt_pin_required, PS3));
});

await t.check('new UI, Bluetooth hosts view: the PIN card says which code was refused', async () => {
  const { api } = await import('../frontend/src/api/index.js');
  const enNew = (await import('../frontend/src/i18n/en.js')).default;
  const textOf = async (pin) => {
    api.getBtStatus = async () => ({ state: 'ready', hosts: [], host: { pairing: true }, pin });
    const { createView } = await import('../frontend/src/views/setup/bt-hosts.js');
    const view = createView();
    for (let i = 0; i < 10; i++) await tick(1);
    return view.textContent;
  };
  const w = await textOf(wrong('wrong_pin'));
  assert.ok(w.includes(fill(enNew.bt_pin_wrong, PS3)) && !w.includes('0000'), w.slice(0, 200));
  const d = await textOf(wrong('default_refused'));
  assert.ok(d.includes(fill(enNew.bt_pin_required, PS3)), d.slice(0, 200));
});

t.finish();
