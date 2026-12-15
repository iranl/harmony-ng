// Legacy web UI and Android app, Devices: "Add network device" (app/app_netpair.js) over the
// Hub's pairing session (/api/pair-session), as the new UI's dialog: a search at once, a device
// picked, the code with Enter, the activities preselected from the Hub's suggestion, the finish
// with name and activities, the WebSocket's pair_session event, a step's stale reply dropped,
// closing half way cancels, a Hub without the session gets a message.
// setInterval is the test's own: each poll is run by hand. Runs in Node with a stand-in DOM.
import assert from 'node:assert/strict';
import { installFakeDom, makeChecker, tick, allowJsonImports, buttonByText } from './webui_fake_dom.mjs';

const { body } = installFakeDom();
await allowJsonImports();
globalThis.location.hash = '';
const t = makeChecker('Add network device (legacy UI / Android)');

let state = { ok: true, stage: 'idle', candidates: [], activities: [], started_by: '' };
let posts = [];
let missing = false;
let hold = null;  // a POST answered only when the test says so
const reply = (o, status = 200) => new Response(JSON.stringify(o), { status, headers: { 'Content-Type': 'application/json' } });
globalThis.fetch = async (url, opts) => {
  const path = new URL(String(url), 'http://192.168.1.20/').pathname;
  if (path !== '/api/pair-session') return reply({});
  if (missing) return reply({ error: 'Not found' }, 404);
  if (opts && opts.method === 'POST') {
    const b = JSON.parse(opts.body);
    posts.push(b);
    if (b.action === 'discover') state = { ...state, stage: 'discovering', started_by: 'app' };
    if (b.action === 'cancel') state = { ...state, stage: 'idle' };
    const snap = { ...state };
    if (hold) { const h = hold; hold = null; await h; }
    return reply(snap);
  }
  return reply(state);
};
const intervals = [];
globalThis.setInterval = (fn) => { intervals.push({ fn, on: true }); return intervals.length; };
globalThis.clearInterval = (id) => { if (intervals[id - 1]) intervals[id - 1].on = false; };
const poll = async () => { for (const i of intervals) if (i.on) await i.fn(); await tick(); };

const quiet = [console.error, console.warn];
console.error = console.warn = () => {};
const { HarmonyApp } = await import('../android-app/src/app.js');
const app = new HarmonyApp();
[console.error, console.warn] = quiet;
const dialog = () => document.getElementById('netPairModal') || body.children.find(c => c.id === 'netPairModal');
const all = () => [...dialog().walk()];
const cand = (txt) => all().find(n => n._classes().has('np-cand') && n.textContent.includes(txt));

await t.check('opening it starts a search', async () => {
  await app.openNetworkPairing();
  await tick();
  assert.ok(dialog());
  assert.equal(posts[0]?.action, 'discover');
  assert.equal(posts[0]?.client, 'app');
});

await t.check('the WebSocket event lists the devices; a click picks one', async () => {
  state = { ...state, stage: 'choose', candidates: [
    { plugin: 'apple-tv', plugin_name: 'Apple TV (network)', name: 'Theatre', model: 'AppleTV14,1', host: '192.168.1.50', device_id: null },
    { plugin: 'roku', plugin_name: 'Roku', name: 'Bedroom Roku', host: '10.0.0.90', device_id: '9', device_name: 'Roku' },
  ] };
  app.onPairSession({ type: 'pair_session', ...state });
  assert.match(cand('Bedroom Roku').textContent, /already added as Roku/);
  posts = [];
  await cand('Theatre').fire('click');
  assert.deepEqual([posts[0].action, posts[0].candidate], ['start', 0]);
});

await t.check('the code goes out with Enter; a poll keeps what is typed', async () => {
  state = { ...state, stage: 'pin_required', pin_length: 4, device_name: 'Theatre' };
  await poll();
  const input = all().find(n => n.tagName === 'input');
  input.value = '31';
  await poll();
  assert.equal(all().find(n => n.tagName === 'input').value, '31');
  input.value = '3143';
  posts = [];
  await input.fire('keydown', { key: 'Enter' });
  assert.deepEqual([posts[0].action, posts[0].pin], ['pin', '3143']);
});

await t.check('a step whose reply comes after a newer state does not move the dialog back', async () => {
  let release;
  hold = new Promise(r => { release = r; });
  const pending = app.netPairStep('pin', { pin: '1234' });   // answered with pin_required, late
  await tick();
  state = { ...state, stage: 'applying' };
  app.onPairSession({ type: 'pair_session', ...state });
  release();
  await pending;
  assert.match(dialog().textContent, /Saving the device/);
});

await t.check('paired: replace preselected; finish sends the name and the activities', async () => {
  state = { ...state, stage: 'paired', device_name: 'Theatre', activities: [
    { id: '2', name: 'Watch Apple TV', suggest: 'replace', replaces: '3' },
    { id: '5', name: 'Watch Blu-ray', suggest: 'skip', replaces: null },
    { id: '7', name: 'Listen', suggest: 'keep', replaces: null },
  ] };
  app.onPairSession({ type: 'pair_session', ...state });
  const selects = all().filter(n => n.tagName === 'select');
  assert.equal(selects.length, 2);
  assert.equal(selects[0].value, 'replace');
  selects[1].value = 'add';
  await selects[1].fire('change');
  all().find(n => n.tagName === 'input').value = 'Apple TV';
  posts = [];
  await buttonByText(dialog(), 'Save').fire('click');
  await tick();
  assert.equal(posts[0].name, 'Apple TV');
  assert.deepEqual(posts[0].activities, [{ id: '2', mode: 'replace', replaces: '3' }, { id: '5', mode: 'add' }]);
});

await t.check('done lists what stayed on the old device', async () => {
  state = { ...state, stage: 'done', result: { activities: [{ kept: ['Reboot'] }], remotes: [{ kept: ['VideoMode'] }] } };
  await poll();
  assert.match(dialog().textContent, /Device added/);
  assert.match(dialog().textContent, /Reboot, VideoMode/);
});

await t.check('closing half way cancels the session it started', async () => {
  state = { ...state, stage: 'pin_required', started_by: 'app', result: null };
  await poll();
  posts = [];
  await buttonByText(dialog(), '✕').fire('click');
  await tick();
  assert.equal(posts[0]?.action, 'cancel');
  assert.ok(!dialog());
});

await t.check('a Hub without the session: no dialog', async () => {
  missing = true;
  await app.openNetworkPairing();
  await tick();
  assert.ok(!dialog());
  missing = false;
});

t.finish();
