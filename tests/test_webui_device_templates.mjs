// Legacy web UI, device templates (android-app/src/device_templates.js, harmony-ng-plugins/devices):
// - the index comes from jsDelivr, else raw.githubusercontent; entries with an odd file are left out
// - the device: ticked transports in the template's order, the earlier transport's command wins a
//   name, {{key}} filled in (a whole-string number stays a number), plugin default commands added
// - plugin default commands stand at the plugin's place in the transport order: plugin first,
//   the default wins a name; another transport first, its template command wins (case ignored)
// - typed values trimmed (not a password), a host typed as a URL cut to the host (also with a user, a port or IPv6
//   brackets), a number field takes whole numbers, a field keyed port 1 to 65535
// - {{constructor}} is no value; the device name is made unique, also when the field is emptied
// - a {{key}} without a setup field (or setup.fields that is no list) makes no template
// - required setup fields are reported; "Create device" posts the combined device as JSON, once
// - a refusal without a text gives a sentence; the Hub's own text is shown as is
// - template text is shown escaped, in the list and in the setup pane; no empty message card
// - the setup pane: unique name prefilled, inputs by field type; a bad number is reported there;
//   Create is disabled while saving; Close and Back empty the fields (a typed secret goes)
// - a slow save does not close or empty a pane opened meanwhile
// - the plugin step: nothing in the status line while the dialog asks, a failed install says why
// - the MQTT topic level comes from the name without separators; the fetches have a time limit
// Runs in Node with a stand-in DOM and a stubbed fetch: no browser, no Hub.
import assert from 'node:assert/strict';
import { installFakeDom, allowJsonImports, makeChecker } from './webui_fake_dom.mjs';

const { body } = installFakeDom();
await allowJsonImports();
const quietWarn = console.warn;
console.warn = () => {};

const TPL = {
  schema: 1, id: 'demo-avr', name: 'Demo AVR', manufacturer: 'Demo', model: 'X1', icon: 'receiver',
  transports: {
    tcp: { label: 'Telnet', default: true, connection: { netHost: '{{host}}', netPort: 23 } },
    http: { label: 'HTTP', connection: { netHost: '{{host}}', netPort: '{{port}}',
      httpHeaders: [{ name: 'X-Auth-PSK', value: '{{psk}}' }] } },
    plugin: { id: 'demo-plug', config: { host: '{{host}}' }, default_commands: true },
    ir: { label: 'IR' }
  },
  setup: { message: 'Turn on network control.', fields: [
    { key: 'host', label: 'IP address', type: 'string', required: true },
    { key: 'port', label: 'Port', type: 'number', default: 8080 },
    { key: 'psk', label: 'Key', type: 'password' }] },
  commands: [
    { name: 'PowerOn', transport: 'tcp', tcpPayload: 'PWON\\r' },
    { name: 'PowerOn', transport: 'http', httpPath: '/p?PWON' },
    { name: 'Status', transport: 'http', httpPath: '/s/{{host}}' }]
};
/* the setup pane's template: TPL plus a field with markup in its texts */
const PANE_TPL = { ...TPL, transports: { ...TPL.transports, tcp: { ...TPL.transports.tcp, label: 'Telnet <s>23</s>' } }, setup: { ...TPL.setup, fields: [...TPL.setup.fields,
  { key: 'note', type: 'string', label: '<b>x</b>', placeholder: '"><script>1</script>', default: '<i>d</i>' }] } };
const INDEX = { schema: 1, templates: [
  { id: 'demo-avr', name: 'Demo AVR', manufacturer: 'Demo', model: 'X1', transports: ['tcp', 'http'], file: 'devices/demo-avr.json' },
  { id: 'evil"><b>', name: '<img src=x onerror=alert(1)>', manufacturer: 'E', model: 'E', transports: ['<s>t</s>'],
    description: '<u>d</u>', plugin: '<em>p</em>', file: 'devices/evil.json' },
  { id: 'odd', name: 'Odd', file: '../../etc/passwd' }] };

const calls = [];
let hubReply = null;   // { status, body } for /api/new-device, else ok
globalThis.fetch = async (url, opts = {}) => {
  const u = String(url);
  calls.push({ url: u, body: opts.body });
  if (hubReply && u.includes('/api/new-device')) return new Response(JSON.stringify(hubReply.body), { status: hubReply.status });
  if (u.startsWith('https://cdn.jsdelivr.net/')) return new Response('down', { status: 503 });
  if (u.endsWith('devices/index.json')) return new Response(JSON.stringify(INDEX), { status: 200 });
  if (u.endsWith('devices/demo-avr.json')) return new Response(JSON.stringify(TPL), { status: 200 });
  if (u.endsWith('devices/nofields.json')) return new Response(JSON.stringify({ ...TPL, setup: { fields: 'host' } }), { status: 200 });
  if (u.endsWith('devices/loose.json')) return new Response(JSON.stringify({ ...TPL, commands: [{ name: 'X', transport: 'http', httpPath: '/{{zone}}' }] }), { status: 200 });
  if (u.endsWith('devices/pane.json')) return new Response(JSON.stringify(PANE_TPL), { status: 200 });
  if (u.endsWith('devices/nomsg.json')) return new Response(JSON.stringify({ ...PANE_TPL, setup: { fields: PANE_TPL.setup.fields } }), { status: 200 });
  if (u.endsWith('devices/blankmsg.json')) return new Response(JSON.stringify({ ...PANE_TPL, setup: { ...PANE_TPL.setup, message: '  ' } }), { status: 200 });
  return new Response(JSON.stringify({ ok: true, deviceId: '12' }), { status: 200 });
};

const t = makeChecker('Web UI device templates (legacy UI)');
const tpl = await import('../android-app/src/device_templates.js');
const PLUG = { id: 'demo-plug', device_definition: { default_commands: [
  { name: 'Home', keyCode: 'PLUGIN:demo-plug:home' }, { name: 'PowerOn', keyCode: 'PLUGIN:demo-plug:on' }] } };

await t.check('index from the raw fallback, odd entries left out', async () => {
  const idx = await tpl.fetchTemplateIndex();
  assert.deepEqual(idx.map(e => e.id), ['demo-avr', 'evil"><b>']);
  assert.ok(calls.some(c => c.url.startsWith('https://raw.githubusercontent.com/Harmony-NG/harmony-ng-plugins/main/devices/index.json')));
});

await t.check('device: template order decides, placeholders filled', async () => {
  const values = tpl.setupValues(TPL, { host: '10.0.0.5', port: '', psk: 's3cret' });
  assert.deepEqual(values, { host: '10.0.0.5', port: 8080, psk: 's3cret' });
  const d = tpl.buildDeviceFromTemplate(TPL, ['http', 'tcp', 'plugin'], values, PLUG);
  assert.equal(d.type, 'Combined');
  assert.deepEqual(d.transports, ['tcp', 'http', 'plugin'], 'template order, not tick order');
  assert.deepEqual(d.tcp, { netHost: '10.0.0.5', netPort: 23 });
  assert.equal(d.http.netPort, 8080, 'a whole {{port}} stays a number');
  assert.deepEqual(d.http.httpHeaders, [{ name: 'X-Auth-PSK', value: 's3cret' }]);
  assert.equal(d.plugin, 'demo-plug');
  assert.deepEqual(d.config, { host: '10.0.0.5' });
  const byName = Object.fromEntries(d.commands.map(c => [c.name, c]));
  assert.equal(byName.PowerOn.transport, 'tcp', 'the earlier transport keeps PowerOn');
  assert.equal(byName.Status.httpPath, '/s/10.0.0.5');
  assert.equal(byName.Home.transport, 'plugin');
  assert.equal(byName.Home.raw, 'PLUGIN:demo-plug:home');
  assert.equal(d.commands.length, 3);
  const httpOnly = tpl.buildDeviceFromTemplate(TPL, ['http'], values);
  assert.equal(httpOnly.commands.find(c => c.name === 'PowerOn').httpPath, '/p?PWON');
  assert.equal(httpOnly.tcp, undefined);
});

await t.check('plugin defaults at the plugin\'s place in the transport order', async () => {
  const cmds = [{ name: 'home', transport: 'ir', keyCode: 'G:GoVideoO1 32 Bit:()(0xE0E07D82)():3' }];
  const plugFirst = { ...TPL, transports: { plugin: { id: 'demo-plug', default_commands: true }, ir: {} }, commands: cmds };
  const irFirst = { ...TPL, transports: { ir: {}, plugin: { id: 'demo-plug', default_commands: true } }, commands: cmds };
  for (const [T2, want] of [[plugFirst, 'plugin'], [irFirst, 'ir']]) {
    const d = tpl.buildDeviceFromTemplate(T2, ['plugin', 'ir'], {}, PLUG);
    const home = d.commands.filter(c => c.name.toLowerCase() === 'home');
    assert.equal(home.length, 1, 'one command per name (case ignored)');
    assert.equal(home[0].transport, want, `the first transport keeps Home (${Object.keys(T2.transports)[0]} first)`);
    assert.ok(d.commands.some(c => c.name === 'PowerOn' && c.transport === 'plugin'), 'free names still get the default');
  }
  /* a template's own plugin command comes before the plugin's default of that name */
  const own = { ...plugFirst, commands: [{ name: 'POWERON', transport: 'plugin', keyCode: 'PLUGIN:demo-plug:mine' }] };
  const d2 = tpl.buildDeviceFromTemplate(own, ['plugin'], {}, PLUG);
  assert.deepEqual(d2.commands.map(c => `${c.name}:${c.keyCode}`), ['POWERON:PLUGIN:demo-plug:mine', 'Home:PLUGIN:demo-plug:home']);
});

await t.check('a Bluetooth transport gets the host identity of its settings', async () => {
  const bt = { ...TPL, transports: { bt: { default: true, label: 'Bluetooth',
    settings: { vendor_id: '0x000D', product_id: '0x3838', name: 'Hisense' } }, ir: {} }, commands: [] };
  const d = tpl.buildDeviceFromTemplate(bt, ['bt'], {}, null, 'Projector');
  assert.equal(d.btVendorId, 0x000d, 'hex text becomes a number');
  assert.equal(d.btProductId, 0x3838);
  assert.equal(d.btName, 'Hisense');
  const bad = { ...TPL, transports: { bt: { settings: { vendor_id: ' 0x10000 ', product_id: 'abc', name: '   ' } } }, commands: [] };
  const dBad = tpl.buildDeviceFromTemplate(bad, ['bt'], {}, null, 'Projector');
  assert.equal(dBad.btVendorId, undefined, 'an id out of range is left out');
  assert.equal(dBad.btProductId, undefined, 'a non-numeric id is left out');
  assert.equal(dBad.btName, undefined, 'a whitespace-only name is left out');
  const trimmed = { ...TPL, transports: { bt: { settings: { vendor_id: ' 13 ', product_id: ' 0x000d ', name: ' Hisense ' } } }, commands: [] };
  const dTrim = tpl.buildDeviceFromTemplate(trimmed, ['bt'], {}, null, 'Projector');
  assert.deepEqual([dTrim.btVendorId, dTrim.btProductId, dTrim.btName], [13, 0x000d, 'Hisense']);
  const irOnly = tpl.buildDeviceFromTemplate(bt, ['ir'], {}, null, 'Projector');
  assert.equal(irOnly.btName, undefined, 'an unticked Bluetooth transport adds no identity');
  const withField = { ...bt, setup: { fields: [{ key: 'tv_name', label: 'Name', type: 'string' }] },
    transports: { bt: { default: true, settings: { name: '{{tv_name}}', vendor_id: 13 } } } };
  const d2 = tpl.buildDeviceFromTemplate(withField, ['bt'], tpl.setupValues(withField, { tv_name: 'Living room' }));
  assert.equal(d2.btVendorId, 13);
  assert.equal(d2.btName, 'Living room');
});

await t.check('a command sequence of the plugin stays one', async () => {
  const macroSteps = [{ type: 'command', command: 'Home', stopOnError: true }, { type: 'delay', delay: 500 }];
  const plug = { id: 'demo-plug', device_definition: { default_commands: [
    { name: 'Home' }, { name: 'Wake', transport: 'macro', macroSteps }] } };
  const d = tpl.buildDeviceFromTemplate(TPL, ['plugin'], {}, plug);
  assert.deepEqual(d.commands.find(c => c.name === 'Wake'), { name: 'Wake', transport: 'macro', macroSteps });
});

await t.check('typed values: trimmed, host from a URL, whole numbers only', async () => {
  const T3 = { ...TPL, setup: { fields: [...TPL.setup.fields, { key: 'host', label: 'dup' }, { key: 'port2', type: 'number', min: 1, max: 65535 }] } };
  const v = tpl.setupValues(T3, { host: ' http://10.0.0.5/api ', port: '8080.5', psk: ' k ', port2: '70000' });
  assert.equal(v.host, '10.0.0.5');
  assert.equal(v.psk, ' k ', 'a password is taken as typed');
  assert.deepEqual(tpl.badSetupFields(T3, v).map(f => f.key), ['port', 'port2']);
  assert.equal(tpl.setupFields(T3).filter(f => f.key === 'host').length, 1, 'a key once');
  assert.deepEqual(tpl.setupFields({ setup: { fields: 'x' } }), [], 'fields that are no list');
  assert.deepEqual(tpl.setupFields({ setup: { fields: [{ key: 'a b' }, { key: 'a"b' }, { key: 'ok_1' }] } }).map(f => f.key), ['ok_1'],
    'a key of word characters only');
  for (const port of ['1e3', '0x50', '80abc']) {
    assert.ok(Number.isNaN(tpl.setupValues(TPL, { host: 'h', port }).port), `port ${port} is no whole number`);
  }
  assert.equal(tpl.fillPlaceholders('{{constructor}}/{{toString}}', {}), '/');
  for (const [typed, host] of [['http://192.168.1.50:8080', '192.168.1.50'], ['192.168.1.50:8080', '192.168.1.50'],
    ['http://user:pw@kodi.local/jsonrpc', 'kodi.local'], ['HTTP://Kodi.Local:8080/', 'kodi.local'], ['user@10.0.0.7', '10.0.0.7'], ['http://[fe80::1]/', 'fe80::1'],
    ['[fe80::1]:8080', 'fe80::1'], ['fe80::1', 'fe80::1'], ['tv.local', 'tv.local']]) {
    assert.equal(tpl.setupValues(TPL, { host: typed }).host, host, `host typed as ${typed}`);
  }
  for (const [port, bad] of [['0', true], ['1', false], ['65535', false], ['65536', true], ['-1', true]]) {
    assert.equal(tpl.badSetupFields(TPL, tpl.setupValues(TPL, { host: 'h', port })).length > 0, bad, `port ${port}`);
  }
  assert.equal(tpl.uniqueDeviceName('Sonos speaker', ['sonos speaker', 'Sonos speaker 2']), 'Sonos speaker 3');
  assert.equal(tpl.uniqueDeviceName('Kodi', ['Sonos']), 'Kodi');
  const d = tpl.buildDeviceFromTemplate(TPL, ['tcp'], tpl.setupValues(TPL, { host: '1.2.3.4' }), null, ' Den / AVR ');
  assert.equal(d.name, 'Den / AVR');
});

await t.check('a placeholder without a setup field: no template', async () => {
  for (const file of ['devices/nofields.json', 'devices/loose.json']) {
    await assert.rejects(tpl.fetchTemplate({ id: 'x', file }), /has no setup field/, file);
  }
  assert.deepEqual(tpl.templatePlaceholders(TPL).sort(), ['host', 'port', 'psk']);
  assert.ok(await tpl.fetchTemplate({ id: 'demo-avr', file: 'devices/demo-avr.json' }));
});

await t.check('required setup fields reported', async () => {
  const missing = tpl.missingSetupFields(TPL, tpl.setupValues(TPL, { host: '' }));
  assert.deepEqual(missing.map(f => f.key), ['host']);
});

const { HarmonyClient } = await import('../android-app/src/api.js');
const { HarmonyAppDevicesStudio } = await import('../android-app/src/app/app_devices_studio.js');
const app = Object.create(HarmonyAppDevicesStudio.prototype);
app.client = new HarmonyClient();
app.inventory = { devices: [] };

await t.check('template list shows names escaped', async () => {
  const list = document.createElement('div'); list.setAttribute('id', 'tplList'); body.appendChild(list);
  app.templateIndex = await tpl.fetchTemplateIndex();
  app.renderTemplateList();
  assert.match(list.innerHTML, /&lt;img src=x onerror=alert\(1\)&gt;/);
  for (const x of ['evil&quot;&gt;&lt;b&gt;', '&lt;S&gt;T&lt;/S&gt;', '&lt;u&gt;d&lt;/u&gt;', '&lt;em&gt;p&lt;/em&gt;']) assert.ok(list.innerHTML.includes(x), x);
  assert.doesNotMatch(list.innerHTML, /<img|<b>|<u>|<S>|<em>/);
  // a button has the browser's own text colour (black): the names must take the theme's
  const picks = list.innerHTML.match(/<button[^>]*btn-tpl-pick[^>]*>/g) || [];
  assert.ok(picks.length > 0 && picks.every(b => b.includes('color: var(--text-main)')), 'template names in the theme colour');
});

await t.check('Create device posts the combined device as JSON', async () => {
  const mk = (tag, attrs, props = {}) => {
    const n = document.createElement(tag);
    for (const [k, v] of Object.entries(attrs)) n.setAttribute(k, v);
    Object.assign(n, props);
    body.appendChild(n);
    return n;
  };
  for (const [tr, on] of [['tcp', true], ['http', false], ['plugin', true]]) mk('input', { class: 'tpl-tr-chk', value: tr }, { checked: on });
  mk('input', { id: 'tpl_f_host' }, { value: '10.0.0.9' });
  mk('input', { id: 'tpl_f_port' }, { value: '' });
  mk('input', { id: 'tpl_f_psk' }, { value: '' });
  mk('div', { id: 'tplSetupStatus' });
  mk('input', { id: 'tplDevName' }, { value: ' Den AVR ' });
  mk('button', { id: 'btnTplCreate' });
  app.activeTemplate = TPL;
  let asked = '';
  app.ensurePluginInstalled = async id => { asked = id; return PLUG; };
  app.refreshData = async () => {};
  app.renderIrView = () => {};
  calls.length = 0;
  await Promise.all([app.createDeviceFromTemplate(), app.createDeviceFromTemplate()]);
  assert.equal(asked, 'demo-plug');
  const reqs = calls.filter(c => c.url.includes('/api/new-device'));
  assert.equal(reqs.length, 1, 'two clicks, one device: ' + JSON.stringify(calls.map(c => c.url)));
  const p = JSON.parse(reqs[0].body);
  assert.equal(p.name, 'Den AVR', 'the typed name');
  assert.deepEqual(p.transports, ['tcp', 'plugin']);
  assert.equal(p.tcp.netHost, '10.0.0.9');
  assert.equal(p.http, undefined);
  assert.deepEqual(p.commands.map(c => `${c.name}:${c.transport}`), ['PowerOn:tcp', 'Home:plugin']);
});

await t.check('a refused save says what to check; the Hub\'s own text is shown', async () => {
  const { t: tr } = await import('../android-app/src/i18n.js');
  const stat = document.getElementById('tplSetupStatus');
  hubReply = { status: 400, body: { ok: false } };
  await app.createDeviceFromTemplate();
  assert.ok(stat.innerHTML.includes(tr('tpl_hub_refused')), stat.innerHTML);
  assert.doesNotMatch(stat.innerHTML, /ok&quot;:false|"ok":false/);
  hubReply = { status: 400, body: { ok: false, error: 'Two commands are named "<b>Home</b>"' } };
  await app.createDeviceFromTemplate();
  assert.match(stat.innerHTML, /Two commands are named &quot;&lt;b&gt;Home/);
  assert.doesNotMatch(stat.innerHTML, /<b>/);
  hubReply = null;
});

await t.check('an emptied name field gives the unique default name', async () => {
  app.inventory = { devices: [{ name: 'Demo AVR' }] };
  document.getElementById('tplDevName').value = '  ';
  calls.length = 0;
  await app.createDeviceFromTemplate();
  const req = calls.find(c => c.url.includes('/api/new-device'));
  assert.equal(JSON.parse(req.body).name, 'Demo AVR 2');
  app.inventory = { devices: [] };
});

await t.check('setup pane: text escaped, unique name prefilled, inputs by type', async () => {
  for (const id of ['tplSetupName', 'tplSetupMessage', 'tplTransports', 'tplFields', 'tplStatus', 'tplPickPane', 'tplSetupPane', 'tplModal']) {
    if (!document.getElementById(id)) { const n = document.createElement('div'); n.setAttribute('id', id); body.appendChild(n); }
  }
  app.inventory = { devices: [{ name: 'Demo AVR' }] };
  await app.openTemplateSetup({ id: 'pane', file: 'devices/pane.json' });
  assert.equal(document.getElementById('tplDevName').value, 'Demo AVR 2', 'the name is prefilled unique');
  const fh = document.getElementById('tplFields').innerHTML;
  assert.match(fh, /id="tpl_f_psk"[^>]*type="password"/);
  assert.match(fh, /id="tpl_f_port"[^>]*type="number"[^>]*value="8080"/);
  assert.match(fh, /&lt;b&gt;x&lt;\/b&gt;/);
  assert.match(fh, /&quot;&gt;&lt;script&gt;/);
  assert.match(fh, /&lt;i&gt;d&lt;\/i&gt;/);
  assert.doesNotMatch(fh, /<b>|<script>|<i>/);
  const th = document.getElementById('tplTransports').innerHTML;
  assert.match(th, /Telnet &lt;s&gt;23&lt;\/s&gt;/);
  assert.doesNotMatch(th, /<s>/);
  assert.match(th, /value="tcp" checked/);
  assert.doesNotMatch(th, /value="http" checked/);
  assert.equal(document.getElementById('tplSetupMessage').textContent, 'Turn on network control.');
  // #299 review nit: a template without a setup message leaves no empty card in the pane
  for (const file of ['devices/nomsg.json', 'devices/blankmsg.json']) {
    await app.openTemplateSetup({ id: 'pane', file });
    assert.equal(document.getElementById('tplSetupMessage').style.display, 'none', `${file}: the empty message card is hidden`);
  }
  await app.openTemplateSetup({ id: 'pane', file: 'devices/pane.json' });
  assert.equal(document.getElementById('tplSetupMessage').style.display, 'block', 'the next template with a message shows it again');
  app.closeTemplatePicker();
  assert.equal(document.getElementById('tplFields').innerHTML, '', 'Close empties the fields');
  await app.openTemplateSetup({ id: 'pane', file: 'devices/pane.json' });
  assert.notEqual(document.getElementById('tplFields').innerHTML, '');
  app.templateBack();
  assert.equal(document.getElementById('tplFields').innerHTML, '', 'Back empties the fields too');
  assert.equal(document.getElementById('tplPickPane').style.display, 'block');
  app.activeTemplate = TPL;
  app.inventory = { devices: [] };
  document.getElementById('tplDevName').value = 'Den AVR';
});

await t.check('a bad number is reported in the pane, nothing posted', async () => {
  const { tf: trf } = await import('../android-app/src/i18n.js');
  document.getElementById('tpl_f_port').value = '70000';
  calls.length = 0;
  await app.createDeviceFromTemplate();
  assert.equal(calls.filter(c => c.url.includes('/api/new-device')).length, 0);
  assert.ok(document.getElementById('tplSetupStatus').innerHTML.includes(trf('tpl_field_invalid', { field: 'Port' })));
  document.getElementById('tpl_f_port').value = '';
});

await t.check('Create is disabled while the Hub saves', async () => {
  let release;
  const gate = new Promise(r => { release = r; });
  const prev = globalThis.fetch;
  let seen = null;
  globalThis.fetch = async (url, opts) => {
    if (String(url).includes('/api/new-device')) { seen = document.getElementById('btnTplCreate').disabled; await gate; }
    return prev(url, opts);
  };
  const p = app.createDeviceFromTemplate();
  await new Promise(r => setTimeout(r, 20));
  release();
  await p;
  globalThis.fetch = prev;
  assert.equal(seen, true, 'disabled during the request');
  assert.equal(document.getElementById('btnTplCreate').disabled, false, 'enabled again after');
});

await t.check('MQTT topic level without separators; fetches have a time limit', async () => {
  const TM = { ...TPL, transports: { mqtt: { default: true } }, commands: [] };
  for (const [name, level] of [['Den / AVR', 'den_avr'], ['テレビ', 'テレビ'], ['Café TV', 'café_tv'], ['!!!', 'device'], ['a+b#c', 'a_b_c']]) {
    assert.equal(tpl.buildDeviceFromTemplate(TM, ['mqtt'], {}, null, name).mqttTopic, `{base_topic}/button/${level}/{command}`, name);
  }
  const orig = AbortSignal.timeout;
  const asked = [];
  AbortSignal.timeout = ms => { asked.push(ms); return orig.call(AbortSignal, ms); };
  const prev = globalThis.fetch;
  const signals = [];
  globalThis.fetch = async (url, opts = {}) => { signals.push(opts.signal); return prev(url, opts); };
  await tpl.fetchTemplate({ id: 'demo-avr', file: 'devices/demo-avr2.json' }).catch(() => {});
  globalThis.fetch = prev;
  AbortSignal.timeout = orig;
  assert.ok(signals.length >= 1 && signals.every(x => x instanceof AbortSignal), 'every fetch has a signal');
  assert.ok(asked.length >= 1 && asked.every(ms => ms > 0 && ms <= 15000), 'a time limit: ' + asked);
});

await t.check('every fetch asks the CDN whether the copy changed (cache: no-cache)', async () => {
  // jsDelivr sends max-age=604800: without no-cache a template merged since stays hidden for a week
  const prev = globalThis.fetch;
  const modes = [];
  globalThis.fetch = async (url, opts = {}) => { modes.push(opts.cache); return prev(url, opts); };
  await tpl.fetchTemplate({ id: 'demo-avr', file: 'devices/demo-avr3.json' }).catch(() => {});
  globalThis.fetch = prev;
  assert.ok(modes.length >= 1 && modes.every(m => m === 'no-cache'), 'cache modes: ' + modes);
});

await t.check('a save that ends after another template was opened leaves that pane alone', async () => {
  let release;
  const gate = new Promise(r => { release = r; });
  const prev = globalThis.fetch;
  globalThis.fetch = async (url, opts) => {
    if (String(url).includes('/api/new-device')) await gate;
    return prev(url, opts);
  };
  app.activeTemplate = TPL;
  document.getElementById('tplModal').style.display = 'flex';
  const p = app.createDeviceFromTemplate();
  await new Promise(r => setTimeout(r, 10));
  await app.openTemplateSetup({ id: 'pane', file: 'devices/pane.json' });
  const fields = document.getElementById('tplFields').innerHTML;
  release();
  await p;
  globalThis.fetch = prev;
  assert.equal(document.getElementById('tplModal').style.display, 'flex', 'the picker stays open');
  assert.equal(document.getElementById('tplFields').innerHTML, fields, 'the other pane keeps its fields');
  assert.equal(document.getElementById('tplSetupStatus').textContent, '', 'and its status line');
  app.activeTemplate = TPL;
});

await t.check('plugin step: the status waits for the dialog, a failed install stays in the pane', async () => {
  const { HarmonyAppPlugins } = await import('../android-app/src/app/app_plugins.js');
  const { tf: trf } = await import('../android-app/src/i18n.js');
  const node = id => {
    let n = document.getElementById(id);
    if (!n) { n = document.createElement(id.startsWith('btn') ? 'button' : 'div'); n.setAttribute('id', id); body.appendChild(n); }
    return n;
  };
  const modal = node('confirmModal');
  document.addEventListener ||= () => {};
  document.removeEventListener ||= () => {};
  for (const id of ['confirmModalMessage', 'btnConfirmOk', 'btnConfirmCancel']) node(id);
  const stub = app.ensurePluginInstalled;
  Object.assign(app, {
    ensurePluginInstalled: HarmonyAppPlugins.prototype.ensurePluginInstalled,
    installPluginWithFallback: HarmonyAppPlugins.prototype.installPluginWithFallback,
    installedPlugins: [], updateDeviceStudioPluginTypes() {}, async refreshPluginsList() {}, switchPluginTab() {}
  });
  app.client.getPluginMarketplace = async () => [{ id: 'demo-plug', download_url: 'https://example.invalid/p.tgz' }];
  app.client.getPlugins = async () => [];
  app.client.installPlugin = async () => { const e = new Error('Not enough flash space'); e.status = 507; throw e; };
  const stat = document.getElementById('tplSetupStatus');
  const tick = () => new Promise(r => setTimeout(r, 10));
  for (const [answer, want] of [['btnConfirmOk', trf('plg_installation_failed', { error: 'Not enough flash space' })], ['btnConfirmCancel', '']]) {
    stat.innerHTML = '';
    calls.length = 0;
    const p = app.createDeviceFromTemplate();
    await tick();
    assert.equal(modal.style.display, 'flex', 'the dialog asks');
    assert.equal(stat.textContent + stat.innerHTML, '', 'nothing in the status line while it asks');
    await document.getElementById(answer).click();
    await p;
    if (want) assert.ok(stat.innerHTML.includes(want), stat.innerHTML);
    else assert.equal(stat.textContent, '', 'No: an empty status');
    assert.equal(calls.filter(c => c.url.includes('/api/new-device')).length, 0, 'no device');
  }
  app.ensurePluginInstalled = stub;
});

console.warn = quietWarn;
t.finish();
