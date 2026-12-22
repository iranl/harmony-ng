// Legacy UI, Bluetooth remote page (android-app/src/app/app_remotes_b25.js): the remote's template.
// The page draws the 38 keys of the Homatics B25. A shorter remote of the same family, the B21,
// has 22 of them (no number pad, colour keys, Guide or Info). Keys come to the Hub by name, from
// the remote's Bluetooth codes (parse_button() in payload/source/hub_btstack/bt_remote.c), so a
// template is only which keys the page shows:
// - the templates are a list (b25, b21), and the B21's keys are the ones the remote was seen to send
// - choosing the B21 hides the other hotspots, choosing the B25 shows all, and neither drops a mapping
// - the choice is the map's remote.template (the Hub keeps the map file as it is saved); the B25,
//   the default, leaves the field out so an existing map does not change
// - a remote scanned as "B21" or "B25" picks its template, unless the map already names one
// - Save All keeps the template although it takes the rest of `remote` from the Hub
// - the Onn remote is the B21's layout with other keys in four slots (a star where the B21 has Input,
//   a profile key where it has Watchlist) and other texts on two app keys: a template names, for a
//   slot of the picture, the key it stands for and what is drawn on it
// Runs in Node with a stand-in DOM and a stubbed fetch: no browser, no Hub.
import assert from 'node:assert/strict';
import { installFakeDom, allowJsonImports, makeChecker } from './webui_fake_dom.mjs';

const { body } = installFakeDom();
await allowJsonImports();
const quietWarn = console.warn;
console.warn = () => {};
globalThis.alert = () => {};

const t = makeChecker('Web UI Bluetooth remote: B25 and B21 templates');

const { HarmonyAppRemotesB25 } = await import('../android-app/src/app/app_remotes_b25.js');
const tpl = await import('../android-app/src/app/b25_templates.js');

// the 22 keys a B21 sent to the Hub (button events from a real remote), and the page's 38
const B21_SEEN = ['power', 'input', 'watchlist', 'assistant', 'settings', 'up', 'down', 'left', 'right', 'select',
  'back', 'home', 'live_tv', 'vol_up', 'vol_down', 'mute', 'ch_up', 'ch_down', 'youtube', 'netflix', 'prime_video',
  'google_play'];
const PAGE_KEYS = [...B21_SEEN, 'guide', 'info', 'red', 'green', 'yellow', 'blue', '0', '1', '2', '3', '4', '5', '6', '7', '8', '9'];
// what the page's HTML draws on the slots a template may change
const DRAWN = { input: ['IN', 'Input'], watchlist: ['☷', 'Watchlist'], settings: ['⚙', 'Settings'],
  prime_video: ['prime', 'Prime Video'], google_play: ['Google Play', 'Google Play'] };
// the Onn remote: its 22 keys by the names the Hub gives them (star and profile are not the B21's)
const ONN_SEEN = B21_SEEN.map(k => ({ input: 'consumer_0x0186', watchlist: 'profile' }[k] || k));

function el(tag, id) {
  const e = document.createElement(tag);
  if (id) e.setAttribute('id', id);
  body.appendChild(e);
  return e;
}

// the page: one hotspot per key, the name and address lines, the template choice
function page() {
  const spots = PAGE_KEYS.map(k => {
    const b = el('button');
    b.classList.add('b25-hotspot');
    b.setAttribute('data-btn', k);
    if (DRAWN[k]) { b.textContent = DRAWN[k][0]; b.setAttribute('title', DRAWN[k][1]); }
    return b;
  });
  const parts = { name: el('strong', 'b25PairedName'), addr: el('span', 'b25PairedAddr'), sel: el('select', 'b25TemplateSelect') };
  for (const id of ['b25', 'b21', 'onn']) {
    const o = document.createElement('option');
    o.value = id;
    parts.sel.appendChild(o);
  }
  return { spots, ...parts, remove() { [...spots, parts.name, parts.addr, parts.sel].forEach(e => e.remove()); } };
}

const shown = p => p.spots.filter(b => b.style.display !== 'none').map(b => b.getAttribute('data-btn')).sort();

function app(map) {
  const a = Object.create(HarmonyAppRemotesB25.prototype);
  a.b25MapData = map || { remote: { name: 'Homatics B25', bdaddr: '' }, activities: {} };
  return a;
}

await t.check('the templates are the B25 (default) and the B21, with the keys the remote sends', () => {
  assert.deepEqual(tpl.B25_TEMPLATES.map(x => x.id), ['b25', 'b21', 'onn']);
  assert.deepEqual([...tpl.B25_TEMPLATES[1].keys].sort(), [...B21_SEEN].sort());
  assert.deepEqual([...tpl.B25_TEMPLATES[0].keys].sort(), [...PAGE_KEYS].sort());
});

await t.check('choosing the B21 hides the keys it does not have, and the B25 shows them again', () => {
  const p = page();
  const a = app();
  a.applyB25Template('b21');
  assert.deepEqual(shown(p), [...B21_SEEN].sort());
  assert.equal(a.b25MapData.remote.template, 'b21');
  assert.equal(p.sel.value, 'b21');
  a.applyB25Template('b25');
  assert.deepEqual(shown(p), [...PAGE_KEYS].sort());
  assert.equal(p.sel.value, 'b25');
  p.remove();
});

await t.check('the B25, the default, leaves no template in the map', () => {
  const p = page();
  const a = app({ remote: { name: 'Homatics B25', bdaddr: '', template: 'b21' }, activities: {} });
  a.applyB25Template('b25');
  assert.ok(!('template' in a.b25MapData.remote), 'remote.template stayed after choosing the B25');
  p.remove();
});

await t.check('a mapping of a key the template hides is kept', () => {
  const p = page();
  const keep = { '10': { 5: { action: 'device_cmd', deviceId: '1', command: 'Digit5' } } };
  const a = app({ remote: { name: 'Homatics B25' }, activities: keep });
  a.applyB25Template('b21');
  assert.deepEqual(a.b25MapData.activities, keep);
  p.remove();
});

await t.check('an unknown template is refused and changes nothing', () => {
  const p = page();
  const a = app();
  a.applyB25Template('b99');
  assert.deepEqual(shown(p), [...PAGE_KEYS].sort());
  assert.ok(!('template' in a.b25MapData.remote));
  p.remove();
});

await t.check('a remote scanned as B21 picks the B21 template, a B25 the B25', () => {
  const p = page();
  const a = app({ remote: { name: 'Homatics B25', bdaddr: '' }, activities: {} });
  const addr = '11:22:33:44:55:66';
  a.updateB25StatusUI({ bdaddr: addr, connected: true, devices: [{ bdaddr: addr, name: 'B21' }] });
  assert.equal(a.b25MapData.remote.template, 'b21');
  assert.deepEqual(shown(p), [...B21_SEEN].sort());
  const b = app();
  b.updateB25StatusUI({ bdaddr: addr, connected: true, devices: [{ bdaddr: addr, name: 'B25' }] });
  assert.ok(!('template' in b.b25MapData.remote));
  assert.deepEqual(shown(p), [...PAGE_KEYS].sort());
  p.remove();
});

await t.check('a template the map names wins over the scanned name', () => {
  const p = page();
  const a = app({ remote: { name: 'Homatics B25', template: 'b25' }, activities: {} });
  const addr = '11:22:33:44:55:66';
  a.b25TemplateChosen = true;
  a.updateB25StatusUI({ bdaddr: addr, devices: [{ bdaddr: addr, name: 'B21' }] });
  assert.deepEqual(shown(p), [...PAGE_KEYS].sort());
  p.remove();
});

await t.check('the paired remote is named by its template, not always "Homatics B25"', () => {
  const p = page();
  const a = app({ remote: { name: 'Homatics B25', template: 'b21' }, activities: {} });
  a.updateB25StatusUI({ bdaddr: '11:22:33:44:55:66' });
  assert.match(p.name.textContent, /B21/);
  p.remove();
});

await t.check('Save All keeps the template, though the rest of remote comes from the Hub', async () => {
  const p = page();
  const a = app({ remote: { name: 'Homatics B25', template: 'b21' }, activities: { '-1': { power: { action: 'activity_stop' } } } });
  let saved = null;
  a.client = {
    getRemoteMappings: async () => ({ remote: { name: 'Homatics B25', bdaddr: '11:22:33:44:55:66' }, activities: {} }),
    saveRemoteMappings: async m => { saved = JSON.parse(JSON.stringify(m)); },
  };
  await a.saveAllB25Mappings();
  assert.equal(saved.remote.template, 'b21');
  assert.equal(saved.remote.bdaddr, '11:22:33:44:55:66');
  assert.deepEqual(saved.activities, { '-1': { power: { action: 'activity_stop' } } });
  p.remove();
});

const drawn = (p, slot) => { const b = p.spots.find(x => x.getAttribute('data-slot') === slot); return { id: b.getAttribute('data-btn'), text: b.textContent, html: b.innerHTML, title: b.getAttribute('title') }; };

await t.check('the Onn template shows 22 keys: the star and profile keys by their own names', () => {
  const p = page();
  const a = app();
  a.applyB25Template('onn');
  assert.deepEqual(shown(p), [...ONN_SEEN].sort());
  assert.equal(a.b25MapData.remote.template, 'onn');
  p.remove();
});

await t.check('the Onn template draws a star at the top right and a profile icon where Watchlist is', () => {
  const p = page();
  app().applyB25Template('onn');
  const star = drawn(p, 'input');
  assert.equal(star.id, 'consumer_0x0186');
  assert.equal(star.text, '★');
  assert.equal(star.title, 'Star');
  const prof = drawn(p, 'watchlist');
  assert.equal(prof.id, 'profile');
  assert.match(prof.html, /<svg/);
  assert.equal(prof.title, 'Profile');
  p.remove();
});

await t.check('the Onn template names its two app keys as printed, keeping their key names', () => {
  const p = page();
  app().applyB25Template('onn');
  assert.deepEqual([drawn(p, 'prime_video').id, drawn(p, 'prime_video').text], ['prime_video', 'Disney+']);
  assert.deepEqual([drawn(p, 'google_play').id, drawn(p, 'google_play').text], ['google_play', 'Paramount+']);
  assert.equal(drawn(p, 'settings').text, '⚙');
  assert.equal(drawn(p, 'settings').id, 'settings');
  p.remove();
});

await t.check('going back to the B21 or B25 draws and names every key as the page did', () => {
  const p = page();
  const a = app();
  a.applyB25Template('onn');
  a.applyB25Template('b21');
  for (const slot of Object.keys(DRAWN)) {
    const d = drawn(p, slot);
    assert.deepEqual([d.id, d.text, d.title], [slot, DRAWN[slot][0], DRAWN[slot][1]], slot);
  }
  assert.deepEqual(shown(p), [...B21_SEEN].sort());
  p.remove();
});

await t.check('a remote scanned as Onn-Remote picks the Onn template', () => {
  const p = page();
  const a = app();
  const addr = 'AA:BB:CC:DD:EE:FF';
  a.updateB25StatusUI({ bdaddr: addr, connected: true, devices: [{ bdaddr: addr, name: 'Onn-Remote' }] });
  assert.equal(a.b25MapData.remote.template, 'onn');
  assert.match(p.name.textContent, /Onn/);
  assert.equal(tpl.b25TemplateIdForName('Onn-Remote'), 'onn');
  assert.equal(tpl.b25TemplateIdForName('B21'), 'b21');
  assert.equal(tpl.b25TemplateIdForName('some other remote'), null);
  p.remove();
});

await t.check('mappings follow the key name: the star key keeps its map when the template changes', () => {
  const p = page();
  const keep = { '10': { consumer_0x0186: { action: 'activity_stop' }, input: { action: 'activity_stop' } } };
  const a = app({ remote: { name: 'Homatics B25' }, activities: keep });
  a.applyB25Template('onn');
  a.applyB25Template('b21');
  assert.deepEqual(a.b25MapData.activities, keep);
  p.remove();
});

console.warn = quietWarn;
t.finish();
