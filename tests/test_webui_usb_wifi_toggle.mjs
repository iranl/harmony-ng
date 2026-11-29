// The "Wi-Fi setup over USB" switch in both web UIs (USB_WIFI_SETUP in ethernet.conf).
// The save route rewrites the whole Ethernet file, so the switch must never reset the Ethernet
// settings, and it must not turn the USB setup back on when the stored value could not be read.
// Also the stored fallback Wi-Fi networks on the same page (listed, Forget asks, then sends).
// Runs in Node with a stand-in DOM and a stubbed Hub: no browser, no Hub.
import assert from 'node:assert/strict';
import { installFakeDom, makeChecker, tick, allowJsonImports } from './webui_fake_dom.mjs';

const { body } = installFakeDom();
await allowJsonImports();
globalThis.location.hash = '';

let statusReply = null;          // what GET /api/network-status answers (null = 500)
const posts = [];                // bodies of the saves
let saveStatus = 200;
let postThrows = false;           // a POST that gets no reply at all (the Hub moved away)
globalThis.fetch = async (url, opts = {}) => {
  const path = new URL(String(url), 'http://192.168.1.20/').pathname;
  if ((opts.method || 'GET') === 'POST' && postThrows) throw new TypeError('Failed to fetch');
  if ((opts.method || 'GET') === 'POST') {
    posts.push({ path, body: new URLSearchParams(opts.body), raw: opts.body });
    return new Response(JSON.stringify(saveStatus === 200 ? { ok: true } : { error: 'refused' }),
      { status: saveStatus, headers: { 'Content-Type': 'application/json' } });
  }
  if (path === '/api/network-status' && statusReply) {
    return new Response(JSON.stringify(statusReply), { status: 200, headers: { 'Content-Type': 'application/json' } });
  }
  return new Response('{}', { status: path === '/api/network-status' ? 500 : 404, headers: { 'Content-Type': 'application/json' } });
};

const STORED = {
  ip: '192.168.1.20', mode: 'wifi',
  config: {
    eth_enabled: true, eth_fallback_wifi: true, eth_mode: 'static', eth_ip: '192.168.1.20',
    eth_netmask: '255.255.255.0', eth_gateway: '192.168.1.1', eth_dns: '1.1.1.1', usb_wifi_setup: true,
  },
};

const check = makeChecker('Web UI switch for Wi-Fi setup over USB');
const realError = console.error, realWarn = console.warn;
const quiet = () => { console.error = console.warn = () => {}; };
const loud = () => { console.error = realError; console.warn = realWarn; };

// ---- new web UI (frontend/)
const { createView } = await import('../frontend/src/views/setup/network.js');

async function drawNew() {
  quiet();
  const view = createView();
  body.appendChild(view);
  await tick(20);
  loud();
  const toggle = [...view.walk()].find(n => n.id === 'usb-wifi-setup-toggle');
  return { view, toggle };
}

async function flip(toggle, on) {
  toggle.checked = on;
  quiet();
  await toggle.fire('change');
  await tick(20);
  loud();
}

await check.check('new UI: switch disabled when the stored value cannot be read', async () => {
  statusReply = null;
  const { toggle } = await drawNew();
  assert.ok(toggle, 'switch drawn');
  assert.equal(toggle.disabled, true);
});

await check.check('new UI: switch shows the stored value and turning it off keeps the Ethernet settings', async () => {
  statusReply = STORED;
  posts.length = 0;
  const { toggle } = await drawNew();
  assert.equal(toggle.disabled, false);
  assert.equal(toggle.checked, true);
  await flip(toggle, false);
  assert.equal(posts.length, 1, 'one save');
  const b = posts[0].body;
  assert.equal(b.get('usb_wifi_setup'), '0');
  assert.equal(b.get('apply'), 'save');
  assert.equal(b.get('eth_mode'), 'static');
  assert.equal(b.get('eth_ip'), '192.168.1.20');
  assert.equal(b.get('eth_gateway'), '192.168.1.1');
  assert.equal(b.get('eth_dns'), '1.1.1.1');
  assert.equal(b.get('eth_enabled'), '1');
  assert.equal(b.get('eth_fallback_wifi'), '1');
});

await check.check('new UI: a refused save puts the switch back', async () => {
  statusReply = STORED;
  posts.length = 0;
  saveStatus = 400;
  const { toggle } = await drawNew();
  await flip(toggle, false);
  saveStatus = 200;
  assert.equal(posts.length, 1);
  assert.equal(toggle.checked, true, 'back on after the refusal');
  assert.equal(toggle.disabled, false);
});

// ---- legacy web UI (android-app/): the switch is part of the Ethernet form
const { HarmonyAppSettingsSystem } = await import('../android-app/src/app/app_settings_system.js');

function legacyForm(loaded, checked) {
  for (const n of [...body.walk()]) if (n.id && /^(eth|usbWifi)/.test(n.id) && n.parentNode) n.parentNode.removeChild(n);
  const add = (tag, id, props) => { const el = document.createElement(tag); el.id = id; Object.assign(el, props); body.appendChild(el); return el; };
  add('select', 'ethModeSelect', { value: 'dhcp' });
  for (const id of ['ethIp', 'ethNetmask', 'ethGateway', 'ethDns']) add('input', id, { value: '' });
  add('span', 'ethSaveStatus', {});
  const toggle = add('input', 'usbWifiSetupToggle', { type: 'checkbox', checked });
  if (loaded) toggle.dataset.loaded = '1';
  const adapter = add('input', 'usbWifiAdapterToggle', { type: 'checkbox', checked: !checked });
  if (loaded) adapter.dataset.loaded = '1';
  return toggle;
}

async function legacySave() {
  const app = Object.create(HarmonyAppSettingsSystem.prototype);
  const sent = [];
  app.client = { saveEthernet: async (data) => { sent.push(data); return { ok: true }; } };
  await app.saveEthernetConfig('save');
  return sent[0];
}

await check.check('legacy UI: the switch is sent only after the stored value was read', async () => {
  legacyForm(false, true);
  const data = await legacySave();
  assert.ok(data, 'save sent');
  assert.equal('usb_wifi_setup' in data, false);
  assert.equal('usb_wifi_adapter' in data, false, 'the adapter switch neither');
});

await check.check('legacy UI: the switch is sent with the Ethernet settings', async () => {
  legacyForm(true, false);
  let data = await legacySave();
  assert.equal(data.usb_wifi_setup, 0);
  assert.equal(data.usb_wifi_adapter, 1, 'the USB Wi-Fi adapter switch is sent too');
  legacyForm(true, true);
  data = await legacySave();
  assert.equal(data.usb_wifi_setup, 1);
  assert.equal(data.usb_wifi_adapter, 0);
});

// ---- the fallback networks kept after the Hub's own one (POST /api/wifi-forget)
await check.check('new UI: fallback networks listed, Forget asks and sends the SSID', async () => {
  statusReply = { ...STORED, wifi_fallbacks: ['OldNet'] };
  posts.length = 0;
  const { view } = await drawNew();
  assert.ok(view.textContent.includes('OldNet'), 'the fallback is listed');
  const btn = [...view.walk()].find(n => n.tagName === 'button' && n.textContent.trim() === 'Forget');
  assert.ok(btn, 'Forget button');
  quiet();
  const pending = btn.fire('click');
  await tick(20);
  const ok = [...body.walk()].find(n => n.tagName === 'button' && n._classes().has('btn-danger') && n.textContent.trim() === 'Forget');
  assert.ok(ok, 'asked first');
  assert.equal(posts.length, 0, 'nothing sent before the answer');
  await ok.fire('click');
  await pending;
  await tick(20);
  loud();
  const sent = posts.find(p => p.path === '/api/wifi-forget');
  assert.ok(sent, 'forget sent');
  assert.equal(JSON.parse(sent.raw).ssid, 'OldNet');
});

await check.check('new UI: no fallback, no list', async () => {
  statusReply = { ...STORED, wifi_fallbacks: [] };
  const { view } = await drawNew();
  assert.equal([...view.walk()].some(n => n.tagName === 'button' && n.textContent.trim() === 'Forget'), false);
});

await check.check('legacy UI: the "previous network is kept" hint only for a Hub that reports wifi_fallbacks', async () => {
  for (const n of [...body.walk()]) if (n.id && /^wifi(Fallbacks|PreviousKept)/.test(n.id) && n.parentNode) n.parentNode.removeChild(n);
  const hint = document.createElement('div');
  hint.id = 'wifiPreviousKept';
  hint.style.display = 'none';
  body.appendChild(hint);
  const app = Object.create(HarmonyAppSettingsSystem.prototype);
  app.renderWifiFallbacks([]);
  assert.equal(hint.style.display, '', 'shown for a Hub that keeps fallbacks (none yet)');
  app.renderWifiFallbacks(null);
  assert.equal(hint.style.display, 'none', 'hidden for an older Hub');
  statusReply = STORED;  // no wifi_fallbacks field
  const { HarmonyClient } = await import('../android-app/src/api.js');
  const legacy = new HarmonyClient({ ip: '192.168.1.20', port: 8089 });
  assert.equal((await legacy.getNetworkStatus()).wifi_fallbacks, null, 'the client keeps "not reported"');
});

await check.check('legacy UI: fallback networks listed, Forget sends the SSID and redraws', async () => {
  for (const n of [...body.walk()]) if (n.id && /^wifiFallbacks/.test(n.id) && n.parentNode) n.parentNode.removeChild(n);
  const block = document.createElement('div');
  block.id = 'wifiFallbacksBlock';
  block.style.display = 'none';
  body.appendChild(block);
  const list = document.createElement('div');
  list.id = 'wifiFallbacksList';
  body.appendChild(list);
  const app = Object.create(HarmonyAppSettingsSystem.prototype);
  const forgotten = [];
  app.client = {
    forgetWifi: async (ssid) => { forgotten.push(ssid); return { ok: true }; },
    getNetworkStatus: async () => ({ wifi_fallbacks: [] }),
  };
  app.renderWifiFallbacks(['OldNet']);
  assert.equal(block.style.display, '', 'shown');
  assert.ok(list.textContent.includes('OldNet'));
  const btn = [...list.walk()].find(n => n.tagName === 'button');
  await btn.fire('click');
  await tick(20);
  assert.deepEqual(forgotten, ['OldNet']);
  assert.equal(block.style.display, 'none', 'hidden again once none is left');
});

// ---- a Wi-Fi switch without a reply is not a failure; a 401 (session ended) is not "no reply"
async function newUiSaveWifi() {
  statusReply = STORED;
  const { view } = await drawNew();
  [...view.walk()].find(n => n.id === 'wifi-ssid-input').value = 'Other';
  [...view.walk()].find(n => n.id === 'wifi-pass-input').value = 'secret123';
  const toasts = document.getElementById('toast-container');
  if (toasts) toasts.textContent = '';
  quiet();
  await [...view.walk()].find(n => n.tagName === 'form').fire('submit');
  await tick(20);
  loud();
  return document.getElementById('toast-container')?.textContent || '';
}

await check.check('new UI: no reply to a Wi-Fi switch says "may have joined the new network"', async () => {
  postThrows = true;
  const text = await newUiSaveWifi();
  postThrows = false;
  assert.ok(text.includes('No answer from the Hub'), text);
});

await check.check('new UI: a 401 is shown as the error, not as "no answer"', async () => {
  saveStatus = 401;
  const text = await newUiSaveWifi();
  saveStatus = 200;
  assert.ok(!text.includes('No answer from the Hub'), text);
  assert.ok(text.includes('Authentication failed'), text);
});

await check.check('legacy UI: no reply to a Wi-Fi switch is a warning, an answer an error', async () => {
  for (const n of [...body.walk()]) if (n.id && /^wifi(Ssid|Psk|SaveStatus)/.test(n.id) && n.parentNode) n.parentNode.removeChild(n);
  const add = (tag, id, props = {}) => { const el = document.createElement(tag); el.id = id; Object.assign(el, props); body.appendChild(el); return el; };
  add('input', 'wifiSsidInput', { value: 'Other' });
  add('input', 'wifiPskInput', { value: 'secret123' });
  const status = add('span', 'wifiSaveStatus');
  const app = Object.create(HarmonyAppSettingsSystem.prototype);
  let failure = new TypeError('Failed to fetch');
  app.client = { saveWifi: async () => { throw failure; } };
  await app.saveWifiConfig('reconfigure');
  assert.ok(status.innerHTML.includes('No answer from the Hub'), status.innerHTML);
  failure = Object.assign(new Error('Authentication failed'), { status: 401 });
  await app.saveWifiConfig('reconfigure');
  assert.ok(!status.innerHTML.includes('No answer from the Hub') && status.innerHTML.includes('Authentication failed'), status.innerHTML);
});

// ---- the USB Wi-Fi adapter switch: only for a Hub that reports it (Linux 6.18 system)
const V4 = { ...STORED, wifi_usb_adapter: true, config: { ...STORED.config, usb_wifi_adapter: true } };

await check.check('new UI: adapter card hidden for a Hub without the switch, shown with its state', async () => {
  statusReply = STORED;
  let { view } = await drawNew();
  let card = [...view.walk()].find(n => n.id === 'usb-wifi-adapter-toggle').parentNode.parentNode;
  assert.equal(card.style.display, 'none', 'no switch reported: no card');
  statusReply = V4;
  ({ view } = await drawNew());
  card = [...view.walk()].find(n => n.id === 'usb-wifi-adapter-toggle').parentNode.parentNode;
  assert.equal(card.style.display, '', 'shown');
  assert.ok(card.textContent.includes('In use'), 'the adapter in use is reported');
});

await check.check('legacy UI: the adapter block is hidden and not sent after a v4 Hub, for a v3 Hub', async () => {
  for (const n of [...body.walk()]) if (n.id && /^(eth|usbWifi)/.test(n.id) && n.parentNode) n.parentNode.removeChild(n);
  const add = (tag, id, props = {}) => { const el = document.createElement(tag); el.id = id; Object.assign(el, props); body.appendChild(el); return el; };
  add('select', 'ethModeSelect', { value: 'dhcp' });
  for (const id of ['ethIp', 'ethNetmask', 'ethGateway', 'ethDns']) add('input', id, { value: '' });
  add('span', 'ethSaveStatus');
  add('input', 'usbWifiSetupToggle', { type: 'checkbox' });
  const block = add('div', 'usbWifiAdapterBlock');
  block.style.display = 'none';
  const toggle = add('input', 'usbWifiAdapterToggle', { type: 'checkbox' });
  const state = add('div', 'usbWifiAdapterState');
  const app = Object.create(HarmonyAppSettingsSystem.prototype);
  let reply = V4;
  const sent = [];
  app.client = {
    getNetworkStatus: async () => reply,
    getSystemInfo: async () => ({}),
    saveEthernet: async (data) => { sent.push(data); return { ok: true }; },
  };
  quiet();
  await app.loadNetworkView();
  loud();
  assert.equal(block.style.display, '', 'v4 Hub: shown');
  assert.ok(state.textContent.length > 0, 'state line');
  reply = STORED;  // the user picks a v3 Hub: same page
  quiet();
  await app.loadNetworkView();
  loud();
  assert.equal(block.style.display, 'none', 'v3 Hub: hidden again');
  assert.equal(state.textContent, '', 'no state line');
  await app.saveEthernetConfig('save');
  assert.equal('usb_wifi_adapter' in sent[0], false, 'not sent to the v3 Hub');
  assert.equal(toggle.dataset.loaded, '');
});

await check.check('both API clients pass on whether the adapter is in use', async () => {
  statusReply = V4;
  const { api } = await import('../frontend/src/api/index.js');
  assert.equal((await api.getNetworkStatus()).wifi_usb_adapter, true, 'new UI client');
  const { HarmonyClient } = await import('../android-app/src/api.js');
  const legacy = new HarmonyClient({ ip: '192.168.1.20', port: 8089 });
  assert.equal((await legacy.getNetworkStatus()).wifi_usb_adapter, true, 'legacy client');
});

check.finish();
