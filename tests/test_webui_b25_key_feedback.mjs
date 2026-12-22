// Legacy UI, Bluetooth remote page (android-app/src/app/app_remotes_b25.js): live key feedback.
// The Hub pushes a "button" event on its WebSocket for each press and release of a key on a
// Bluetooth remote (docs/API.md 10.13: `button`, `action` press or release, `source` "bt_remote").
// The page shows it, so a person can see that the Hub received the key and which key it names:
// - the key's hotspot is lit from its press until its release, and a quick tap stays lit long
//   enough to be seen
// - a line says which key the Hub received; a key the chosen model hides, or that has no hotspot,
//   is named as such, which shows a wrong model at once
// - only a Bluetooth remote's keys count (other sources, such as an RF remote or the API, do not
//   light this page's remote)
// - the WebSocket handler passes `button` events on to the page
// Runs in Node with a stand-in DOM: no browser, no Hub.
import assert from 'node:assert/strict';
import { installFakeDom, allowJsonImports, makeChecker, tick } from './webui_fake_dom.mjs';

const { body } = installFakeDom();
await allowJsonImports();
const quietWarn = console.warn;
console.warn = () => {};

const t = makeChecker('Web UI Bluetooth remote: live key feedback');

const { HarmonyAppRemotesB25 } = await import('../android-app/src/app/app_remotes_b25.js');
const { HarmonyAppCore } = await import('../android-app/src/app/app_core.js');
const { t: t18n } = await import('../android-app/src/i18n.js');

const KEYS = ['power', 'vol_up', 'vol_down', 'up', 'select', 'guide', 'red', '5'];

function el(tag, id) {
  const e = document.createElement(tag);
  if (id) e.setAttribute('id', id);
  body.appendChild(e);
  return e;
}

function page() {
  const spots = {};
  for (const k of KEYS) {
    const b = el('button');
    b.classList.add('b25-hotspot');
    b.setAttribute('data-btn', k);
    spots[k] = b;
  }
  const line = el('div', 'b25LastKey');
  return { spots, line, remove() { [...Object.values(spots), line].forEach(e => e.remove()); } };
}

const ev = (button, action, source = 'bt_remote') => ({ type: 'button', button, action, source });
const app = () => Object.create(HarmonyAppRemotesB25.prototype);
const lit = p => Object.keys(p.spots).filter(k => p.spots[k].classList.contains('pressed')).sort();

await t.check('a press lights the key and a release puts it out', async () => {
  const p = page(); const a = app();
  a.onB25ButtonEvent(ev('vol_up', 'press'));
  assert.deepEqual(lit(p), ['vol_up']);
  a.onB25ButtonEvent(ev('vol_up', 'release'));
  await tick(400);
  assert.deepEqual(lit(p), []);
  p.remove();
});

await t.check('a quick tap stays lit long enough to be seen', async () => {
  const p = page(); const a = app();
  a.onB25ButtonEvent(ev('up', 'press'));
  a.onB25ButtonEvent(ev('up', 'release'));
  assert.deepEqual(lit(p), ['up'], 'out the moment it was released');
  await tick(400);
  assert.deepEqual(lit(p), []);
  p.remove();
});

await t.check('a held key stays lit until its release', async () => {
  const p = page(); const a = app();
  a.onB25ButtonEvent(ev('vol_down', 'press'));
  await tick(500);
  assert.deepEqual(lit(p), ['vol_down']);
  a.onB25ButtonEvent(ev('vol_down', 'release'));
  await tick(400);
  assert.deepEqual(lit(p), []);
  p.remove();
});

await t.check('the line says which key the Hub received', () => {
  const p = page(); const a = app();
  a.onB25ButtonEvent(ev('vol_up', 'press'));
  assert.ok(p.line.textContent.includes('vol_up'), p.line.textContent);
  assert.ok(p.line.textContent.includes(t18n('b25_key_received')), p.line.textContent);
  p.remove();
});

await t.check('a key the model hides is named as hidden, and a key with no hotspot as unknown', () => {
  const p = page(); const a = app();
  p.spots.guide.style.display = 'none';
  a.onB25ButtonEvent(ev('guide', 'press'));
  assert.ok(p.line.textContent.includes('guide'));
  assert.ok(p.line.textContent.includes(t18n('b25_key_hidden')), p.line.textContent);
  a.onB25ButtonEvent(ev('consumer_0x0123', 'press'));
  assert.ok(p.line.textContent.includes('consumer_0x0123'));
  assert.ok(p.line.textContent.includes(t18n('b25_key_unknown')), p.line.textContent);
  assert.deepEqual(lit(p), []);
  p.remove();
});

await t.check('keys that do not come from a Bluetooth remote do not light the page', () => {
  const p = page(); const a = app();
  a.onB25ButtonEvent(ev('vol_up', 'press', 'remote_rf'));
  a.onB25ButtonEvent(ev('vol_up', 'press', 'api'));
  assert.deepEqual(lit(p), []);
  assert.equal(p.line.textContent, '');
  p.remove();
});

await t.check('events with no key name, or another action, change nothing', () => {
  const p = page(); const a = app();
  a.onB25ButtonEvent(ev('', 'press'));
  a.onB25ButtonEvent({ type: 'button', source: 'bt_remote', action: 'press' });
  a.onB25ButtonEvent(ev('vol_up', 'hold'));
  assert.deepEqual(lit(p), []);
  p.remove();
});

await t.check('a page without the remote on it ignores the events', () => {
  const a = app();
  a.onB25ButtonEvent(ev('vol_up', 'press'));
  a.onB25ButtonEvent(ev('vol_up', 'release'));
});

await t.check('the WebSocket handler passes button events to the page', () => {
  const a = Object.create(HarmonyAppCore.prototype);
  const seen = [];
  a.client = {};
  a.onB25ButtonEvent = e => seen.push(e);
  a.setupWebSocket();
  a.client.onWsMessage(ev('mute', 'press'));
  assert.equal(seen.length, 1);
  assert.equal(seen[0].button, 'mute');
});

console.warn = quietWarn;
t.finish();
