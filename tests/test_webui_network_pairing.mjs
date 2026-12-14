// New web UI, Devices: "Add network device" (views/setup/network-pairing.js) over the Hub's
// pairing session (/api/pair-session): opening it starts a search; a found device is picked;
// the code goes out typed; the activities default to the Hub's suggestion (replace the old
// device) and the finish sends them with the name; the WebSocket's pair_session event moves the
// dialog; a Hub without the session (404) gets a message instead; closing the dialog half way
// cancels the session it started. setInterval is the test's own: each poll is run by hand.
// Runs in Node with a stand-in DOM: no browser, no Hub.
import assert from 'node:assert/strict';
import { installFakeDom, makeChecker, tick, allowJsonImports, buttonByText } from './webui_fake_dom.mjs';

const { body } = installFakeDom();
await allowJsonImports();
const t = makeChecker('Add network device (web UI)');

let state = { ok: true, stage: 'idle', candidates: [], activities: [], started_by: '' };
let posts = [];
let missing = false;
const reply = (o, status = 200) => new Response(JSON.stringify(o), { status, headers: { 'Content-Type': 'application/json' } });
globalThis.fetch = async (url, opts) => {
  const path = new URL(String(url), 'http://192.168.1.20/').pathname;
  if (path !== '/api/pair-session') return reply({});
  if (missing) return reply({ error: 'Not found' }, 404);
  if (opts && opts.method === 'POST') {
    const b = JSON.parse(opts.body);
    posts.push(b);
    if (b.action === 'discover') state = { ...state, stage: 'discovering', started_by: 'web' };
    if (b.action === 'cancel') state = { ...state, stage: 'idle' };
    return reply(state);
  }
  return reply(state);
};
const intervals = [];
globalThis.setInterval = (fn) => { intervals.push({ fn, on: true }); return intervals.length; };
globalThis.clearInterval = (id) => { if (intervals[id - 1]) intervals[id - 1].on = false; };
const poll = async () => { for (const i of intervals) if (i.on) await i.fn(); await tick(); };

const { openNetworkPairing } = await import('../frontend/src/views/setup/network-pairing.js');
const { store } = await import('../frontend/src/store.js');
const dialog = () => body.children.find(c => c._classes().has('modal-backdrop'));
const walk = (n) => [...n.walk()];
const byText = (txt) => walk(dialog()).find(n => n.tagName === 'div' && n._classes().has('card') && n.textContent.includes(txt));

await t.check('opening the dialog starts a search', async () => {
  await openNetworkPairing();
  await tick();
  assert.ok(dialog(), 'the dialog shows');
  assert.equal(posts[0]?.action, 'discover');
  assert.equal(posts[0]?.client, 'web');
  assert.match(dialog().textContent, /Searching the network/);
});

await t.check('the found devices are listed; a known one says so; a click picks it', async () => {
  state = { ...state, stage: 'choose', candidates: [
    { index: 0, plugin: 'apple-tv', plugin_name: 'Apple TV (network)', name: 'Theatre', model: 'AppleTV14,1', host: '192.168.1.50', port: 49153, device_id: null },
    { index: 1, plugin: 'roku', plugin_name: 'Roku', name: 'Bedroom Roku', model: '', host: '10.0.0.90', port: 8060, device_id: '9', device_name: 'Roku' },
  ] };
  store.set('pairSession', { type: 'pair_session', ...state });
  await tick();
  assert.ok(byText('Theatre'), 'Theatre listed');
  assert.match(byText('Bedroom Roku').textContent, /already added as Roku/);
  posts = [];
  await byText('Theatre').fire('click');
  assert.deepEqual([posts[0].action, posts[0].candidate], ['start', 0]);
});

await t.check('the code: typed, sent with Enter; a poll of the same stage keeps what is typed', async () => {
  state = { ...state, stage: 'pin_required', pin_length: 4, device_name: 'Theatre', message: 'Enter the 4-digit code shown on the Apple TV' };
  await poll();
  const input = walk(dialog()).find(n => n.tagName === 'input');
  assert.ok(input, 'a code box');
  input.value = '31';
  await poll();
  assert.equal(walk(dialog()).find(n => n.tagName === 'input').value, '31', 'kept across a poll');
  input.value = '3143';
  posts = [];
  await input.fire('keydown', { key: 'Enter' });
  assert.deepEqual([posts[0].action, posts[0].pin], ['pin', '3143']);
});

await t.check('paired: replace is preselected where the Hub suggests it; finish sends name and activities', async () => {
  state = { ...state, stage: 'paired', device_name: 'Theatre', activities: [
    { id: '2', name: 'Watch Apple TV', suggest: 'replace', replaces: '3' },
    { id: '5', name: 'Watch Blu-ray', suggest: 'skip', replaces: null },
    { id: '7', name: 'Listen', suggest: 'keep', replaces: null },
  ] };
  store.set('pairSession', { type: 'pair_session', ...state });
  await tick();
  const selects = walk(dialog()).filter(n => n.tagName === 'select');
  assert.equal(selects.length, 2, 'an activity that already uses the device is not offered');
  assert.equal(selects[0].value, 'replace');
  assert.equal(selects[1].value, 'skip');
  selects[1].value = 'add';
  await selects[1].fire('change');
  const name = walk(dialog()).find(n => n.tagName === 'input');
  name.value = 'Apple TV';
  posts = [];
  await buttonByText(dialog(), 'Save').fire('click');
  assert.equal(posts[0].action, 'finish');
  assert.equal(posts[0].name, 'Apple TV');
  assert.deepEqual(posts[0].activities, [{ id: '2', mode: 'replace', replaces: '3' }, { id: '5', mode: 'add' }]);
});

await t.check('done: commands left on the old device are listed', async () => {
  state = { ...state, stage: 'done', result: { activities: [{ id: '2', kept: ['Reboot'] }], remotes: [{ slot: 1, kept: ['VideoMode', 'Reboot'] }] } };
  await poll();
  assert.match(dialog().textContent, /Device added/);
  assert.match(dialog().textContent, /Reboot, VideoMode/);
});

await t.check('closing half way cancels the session the dialog started', async () => {
  state = { ...state, stage: 'pin_required', started_by: 'web', result: null };
  await poll();
  posts = [];
  dialog().remove();
  await poll();
  assert.equal(posts[0]?.action, 'cancel');
  posts = [];
  await poll();
  assert.equal(posts.length, 0, 'the poll stopped');
});

await t.check('a session started on a remote is shown but not cancelled on close', async () => {
  state = { ok: true, stage: 'pin_required', pin_length: 4, started_by: 'remote:2', candidates: [], activities: [] };
  posts = [];
  await openNetworkPairing();
  await tick();
  assert.equal(posts.length, 0, 'no new search over a running session');
  assert.match(dialog().textContent, /Started from remote:2/);
  dialog().remove();
  await poll();
  assert.equal(posts.length, 0);
});

await t.check('a Hub without the session: a message, no dialog', async () => {
  missing = true;
  const before = body.children.length;
  await openNetworkPairing();
  await tick();
  assert.equal(body.children.filter(c => c._classes().has('modal-backdrop')).length, 0);
  assert.ok(body.children.length >= before);
  missing = false;
});

t.finish();
