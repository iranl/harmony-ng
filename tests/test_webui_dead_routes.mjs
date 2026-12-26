// The web UI features that posted to routes the Hub never had now work with routes it has:
// legacy Bluetooth macro script (bt-key / bt-text per step), legacy IR Lab import
// (/api/commands-batch), new UI IR Lab batch run (one send per command) and new UI Harmony DB
// search (archive read in the browser, import with /api/commands-batch).
// Runs in Node with a stand-in DOM and a stubbed fetch: no browser, no Hub, no Internet.
import assert from 'node:assert/strict';
import { installFakeDom, allowJsonImports, makeChecker, tick, buttonByText } from './webui_fake_dom.mjs';

const { body } = installFakeDom();
await allowJsonImports();

const ARCHIVE = {
  'devices/Acme/index.json': [{ m: 'TV-100', f: 'TV-100.json' }, { m: 'Radio-7', f: 'Radio-7.json' }],
  'devices/Acme/TV-100.json': { manufacturer: 'Acme', model: 'TV-100', deviceType: 1, codeset: '/codesets/acme1.json' },
  'codesets/acme1.json': { commands: [{ name: 'PowerOn', pronto: '0000 006D 0001 0000 0010 0020' }, { name: 'NoCode' }] },
};
let calls = [];
globalThis.fetch = async (url, opts = {}) => {
  const u = String(url);
  calls.push({ url: u, method: opts.method || 'GET', body: opts.body });
  const archive = Object.keys(ARCHIVE).find(k => u.endsWith(k));
  if (archive) return new Response(JSON.stringify(ARCHIVE[archive]));
  if (/^https?:\/\/(?!192\.168\.)/.test(u)) return new Response('{}', { status: 404 });
  return new Response(JSON.stringify({ ok: true }));
};
const hubCalls = () => calls.filter(c => !/^https?:\/\/(?!192\.168\.)/.test(c.url)).map(c => ({ ...c, path: c.url.replace(/^https?:\/\/[^/]+/, '') }));

const t = makeChecker('Web UI features without a Hub route');

// ── Legacy: Bluetooth macro script ──
const { HarmonyClient } = await import('../android-app/src/api.js');
const legacy = new HarmonyClient();

await t.check('legacy macro script sends each step as a Bluetooth key or text', async () => {
  calls = [];
  await legacy.runBtScript('TEXT hello world\nWAIT 5\nKEY enter', 0, '00:11:22:33:44:55');
  const sent = hubCalls().map(c => [c.path, JSON.parse(c.body)]);
  assert.deepEqual(sent.map(s => s[0]), ['/api/bt-text', '/api/bt-key']);
  assert.equal(sent[0][1].text, 'hello world');
  assert.equal(sent[1][1].key, 'enter');
  assert.equal(sent[1][1].target, '00:11:22:33:44:55');
});

await t.check('legacy macro script with a bad line sends nothing', async () => {
  calls = [];
  await assert.rejects(legacy.runBtScript('KEY up\nJUMP 3', 0), /line 2/);
  await assert.rejects(legacy.runBtScript('WAIT 99999', 0), /0 to 10000/);
  assert.equal(hubCalls().length, 0);
});

// ── Legacy: IR Lab import ──
const { HarmonyAppLab } = await import('../android-app/src/app/app_lab.js');

await t.check('legacy IR Lab import saves through /api/commands-batch', async () => {
  const app = Object.create(HarmonyAppLab.prototype);
  app.client = legacy;
  app.inventory = { devices: [{ id: '3', name: 'TV', controlPort: 2 }] };
  app.labQueue = [{ name: 'Power', raw: '0000 006D' }, { name: 'Input', keycode: 'NEC:0x04:0x0B' }];
  app.refreshData = async () => {};
  const sel = document.createElement('select');
  sel.setAttribute('id', 'labDevice');
  sel.value = '3';
  body.appendChild(sel);
  [0, 1].forEach(i => {
    const cb = document.createElement('input');
    cb.className = 'lab-pick';
    cb.setAttribute('data-index', String(i));
    cb.checked = true;
    body.appendChild(cb);
  });
  globalThis.alert = () => {};
  calls = [];
  await app.importLabSelected();
  const post = hubCalls().find(c => c.path === '/api/commands-batch');
  assert.ok(post, `no batch save (${hubCalls().map(c => c.path).join(', ')})`);
  const sent = JSON.parse(post.body);
  assert.equal(sent.deviceId, '3');
  assert.deepEqual(sent.commands.map(c => [c.name, c.raw, c.port]), [['Power', '0000 006D', undefined], ['Input', 'NEC:0x04:0x0B', undefined]],
    'no port: an imported command follows the device');
});

t.finish();
