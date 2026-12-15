// Legacy web UI, combined devices (a transport per command, payload/source/net_device.h):
// - the inventory keeps transports, the http/tcp connections and each command's transport
// - studioView shows a combined device as a device of one transport (type, connection, plugin)
// - a command saved for the combined device open in the studio carries the transport picked
//   there; one that names its own keeps it; another device's command gets none
// - a new combined device is saved with its transports and the plugin's default commands
// - the HTTP connection of a combined device is saved inside "http"
// Runs in Node with a stand-in DOM and a stubbed fetch: no browser, no Hub.
import assert from 'node:assert/strict';
import { installFakeDom, allowJsonImports, makeChecker } from './webui_fake_dom.mjs';

const { body } = installFakeDom();
await allowJsonImports();
const quietWarn = console.warn;
console.warn = () => {};

const calls = [];
const INVENTORY = { devices: [
  { id: '7', name: 'Receiver', type: 'Combined', transports: ['tcp', 'http', 'ir'], controlPort: 2,
    http: { netHost: '10.0.0.5', netPort: 8080, httpHeaders: [], hasHttpPassword: true },
    tcp: { netHost: '10.0.0.5', netPort: 23 },
    commands: [
      { name: 'PowerOn', transport: 'tcp', keyCode: 'TCP:PowerOn', tcpPayload: 'PWON\\r', tcpFormat: 'text' },
      { name: 'Play', transport: 'http', keyCode: 'HTTP:Play', httpMethod: 'POST', httpPath: '/x',
        httpHeaders: [{ name: 'SOAPACTION', value: 'a#Play' }] },
      { name: 'HDMI1', transport: 'ir', keyCode: '0000 006D', port: 4 }] },
  { id: '8', name: 'TV', type: 'IR', commands: [] },
  // the Hub matches the type without case (device_is_combined in net_device.h)
  { id: '10', name: 'Bar', type: 'combined', transports: ['http'], http: { netHost: '10.0.0.6', netPort: 80 },
    commands: [{ name: 'Mute', transport: 'http', keyCode: 'HTTP:Mute', httpMethod: 'GET', httpPath: '/m' }] }] };
globalThis.fetch = async (url, opts = {}) => {
  const path = String(url).replace(/^https?:\/\/[^/]+/, '');
  calls.push({ path, body: opts.body });
  const r = path === '/api/status' ? { hub_id: 'desk', role: 'admin' } : path.startsWith('/api/inventory') ? INVENTORY : { ok: true, deviceId: '9' };
  return new Response(JSON.stringify(r), { status: 200 });
};
const bodyOf = c => {
  const b = String(c.body || '');
  if (b.startsWith('{')) return JSON.parse(b);
  return Object.fromEntries(new URLSearchParams(b));
};

const t = makeChecker('Web UI combined devices (legacy UI)');
const { HarmonyClient } = await import('../android-app/src/api.js');
const { HarmonyAppDevicesStudio } = await import('../android-app/src/app/app_devices_studio.js');

let inv;
await t.check('inventory keeps transports, connections and command transports', async () => {
  inv = await new HarmonyClient().getInventory();
  const d = inv.devices[0];
  assert.deepEqual(d.transports, ['tcp', 'http', 'ir']);
  assert.equal(d.http.netPort, 8080);
  assert.equal(d.tcp.netPort, 23);
  const byName = Object.fromEntries(d.commands.map(c => [c.name, c]));
  assert.equal(byName.PowerOn.transport, 'tcp');
  assert.equal(byName.PowerOn.tcpPayload, 'PWON\\r');
  assert.deepEqual(byName.Play.httpHeaders, [{ name: 'SOAPACTION', value: 'a#Play' }]);
  assert.equal(byName.HDMI1.port, 4);
  assert.equal(byName.PowerOn.port, undefined);
});

await t.check('a type of combined in any case is a combined device', async () => {
  const d = inv.devices.find(x => x.id === '10');
  assert.deepEqual(d.transports, ['http']);
  assert.equal(d.http.netPort, 80);
  assert.equal(d.commands[0].transport, 'http');
});

const app = Object.create(HarmonyAppDevicesStudio.prototype);
app.client = new HarmonyClient();
await app.client.getStatus();
app.inventory = { devices: [] };
app.installedPlugins = [{ id: 'kodi', name: 'Kodi', device_definition: {
  display_name: 'Kodi', config_fields: [{ key: 'host', type: 'string', default: '' }],
  default_commands: [{ name: 'Home', keyCode: 'PLUGIN:kodi:home' }] } }];

await t.check('studioView: one transport at a time, first by default', async () => {
  const d = inv.devices[0];
  const v = app.studioView(d);
  assert.equal(v.transport, 'tcp');
  assert.equal(v.type, 'TCP');
  assert.equal(v.netPort, 23);
  assert.equal(app.isNetDevice(v), true);
  const h = app.studioView(d, 'http');
  assert.equal(h.type, 'HTTP');
  assert.equal(h.netPort, 8080);
  assert.equal(h.hasHttpPassword, true);
  const ir = app.studioView(d, 'ir');
  assert.equal(ir.type, 'IR');
  assert.equal(ir.plugin, '');
  assert.equal(app.isNetDevice(ir), false);
  app.studioTransports['7'] = 'http';
  assert.equal(app.studioView(d).transport, 'http');
  assert.equal(app.studioView(inv.devices[1]), inv.devices[1], 'a device that is not combined is shown as is');
});

await t.check('a command saved from the studio carries the picked transport', async () => {
  app.client.commandTransport = { deviceId: '7', transport: 'ir' };
  calls.length = 0;
  await app.client.saveLearnedCommand({ deviceId: '7', name: 'Back', raw: 'R1' });
  await app.client.saveLearnedCommand({ deviceId: '7', name: 'Odd', raw: 'R2', transport: 'tcp' });
  await app.client.saveLearnedCommand({ deviceId: '8', name: 'Up', raw: 'R3' });
  await app.client.saveBatchCommands('7', [{ name: 'B1', raw: 'R4' }]);
  const [a, b, c, d] = calls.map(bodyOf);
  assert.equal(a.transport, 'ir');
  assert.equal(b.transport, 'tcp');
  assert.equal(c.transport, undefined);
  assert.equal(d.commands[0].transport, 'ir');
  assert.equal(d.commands[0].deviceId, undefined);
  app.client.commandTransport = null;
});

await t.check('new combined device: transports, plugin and its default commands', async () => {
  const mk = (tag, attrs) => {
    const n = document.createElement(tag);
    for (const [k, v] of Object.entries(attrs)) n.setAttribute(k, v);
    body.appendChild(n);
    return n;
  };
  for (const tr of ['ir', 'http', 'plugin', 'mqtt']) {
    const c = mk('input', { class: 'new-tr-chk', value: tr });
    c.checked = tr !== 'mqtt';
  }
  const pick = mk('select', { id: 'newDevicePluginPick' });
  const o = document.createElement('option'); o.setAttribute('value', 'kodi'); pick.appendChild(o);
  pick.value = 'kodi';
  app._newDeviceConfigFor = 'kodi';
  mk('input', { id: 'plug_cfg_host' }).value = '10.0.0.7';
  app.ensurePluginInstalled = async id => app.installedPlugins.find(p => p.id === id) || null;
  app.refreshData = async () => {};
  app.renderIrView = () => {};
  globalThis.alert = m => { throw new Error('alert: ' + m); };
  calls.length = 0;
  await app.submitNewCombinedDevice({ name: 'Media PC', manufacturer: 'Team Kodi', model: 'Kodi 21', status: null });
  const req = calls.find(c => c.path.startsWith('/ir/new-device'));
  assert.ok(req, JSON.stringify(calls.map(c => c.path)));
  const p = bodyOf(req);
  assert.equal(p.type, 'Combined');
  // a JSON list: the Hub refuses "transports" sent as the form string "ir,http,plugin"
  assert.deepEqual(p.transports, ['ir', 'http', 'plugin']);
  assert.equal(p.plugin, 'kodi');
  assert.deepEqual(p.config, { host: '10.0.0.7' });
  assert.deepEqual(p.plugins, { kodi: { host: '10.0.0.7' } });
  assert.deepEqual(p.commands, [{ name: 'Home', keyCode: 'PLUGIN:kodi:home', raw: 'PLUGIN:kodi:home', transport: 'plugin', plugin: 'kodi' }]);
  assert.equal(p.mqttTopic, undefined, 'MQTT not ticked');
});

await t.check('HTTP connection of a combined device saved inside "http"', async () => {
  app.inventory = inv;
  // the studio is on device 7; the Devices tab (selectedDeviceId) is on another device
  app.selectedDeviceId = '8';
  const sel = document.createElement('select');
  sel.setAttribute('id', 'manageDeviceSelect');
  for (const d of inv.devices) {
    const o = document.createElement('option'); o.setAttribute('value', d.id); sel.appendChild(o);
  }
  sel.value = '7';
  body.appendChild(sel);
  app.studioTransports['7'] = 'http';
  const mk = (id, v) => { const n = document.createElement('input'); n.setAttribute('id', id); n.value = v; body.appendChild(n); };
  mk('netHost', '10.0.0.6'); mk('netPort', '8080'); mk('netTimeoutMs', '3000'); mk('netTlsVerify', 'verify');
  mk('netAuthType', 'none'); mk('netAuthUser', ''); mk('netAuthPass', ''); mk('netAuthToken', '');
  const hdr = document.createElement('textarea'); hdr.setAttribute('id', 'netHeaders'); hdr.value = 'X-A: 1'; body.appendChild(hdr);
  app.netStatus = () => {};
  calls.length = 0;
  await app.saveNetConnection(false);
  const req = calls.find(c => c.path.startsWith('/api/device-save'));
  const p = bodyOf(req);
  assert.equal(p.id, '7');
  assert.equal(p.type, undefined, 'the type stays Combined');
  assert.equal(p.netHost, undefined);
  assert.equal(p.http.netHost, '10.0.0.6');
  assert.deepEqual(p.http.httpHeaders, [{ name: 'X-A', value: '1' }]);
});

await t.check('an HTTP command is saved to the device picked in the studio', async () => {
  const mk = (id, v) => { const n = document.createElement('input'); n.setAttribute('id', id); n.value = v; body.appendChild(n); };
  mk('netCmdName', 'Stop'); mk('netCmdMethod', 'POST'); mk('netCmdPath', '/stop');
  app.client.commandTransport = { deviceId: '7', transport: 'http' };
  for (const tabDevice of [null, '8']) {
    app.selectedDeviceId = tabDevice;
    calls.length = 0;
    await app.saveNetCommand(false);
    const req = calls.find(c => c.path.startsWith('/api/command-save'));
    assert.ok(req, `no save request with the Devices tab on ${tabDevice}`);
    const p = bodyOf(req);
    assert.equal(p.deviceId, '7');
    assert.equal(p.transport, 'http');
  }
  app.client.commandTransport = null;
});

await t.check('a command whose transport is off the list is not opened as another transport\'s', async () => {
  // http and ir were unticked: the Hub keeps their commands (second review, point 1)
  const dev = { id: '9', name: 'Amp', type: 'Combined', transports: ['plugin'], plugin: 'kodi',
    http: { netHost: '10.0.0.5', netPort: 8080 },
    commands: [{ name: 'Home', transport: 'plugin', keyCode: 'PLUGIN:kodi:home' },
               { name: 'Play', transport: 'http', keyCode: 'HTTP:Play', httpMethod: 'POST', httpPath: '/ctl' },
               { name: 'Vol+', transport: 'ir', keyCode: '0000 006D', port: 2 }] };
  const opened = [];
  const realOpen = app.openCommandEditModal;
  app.openCommandEditModal = (v, c) => opened.push([v.transport, c.name]);
  app.updateStudioDeviceView = () => {};
  const view = app.studioView(dev);
  for (const name of ['Play', 'Vol+']) {
    const ok = app.editStudioCommand(view, dev.commands.find(c => c.name === name));
    assert.equal(ok, false, name + ' must not open');
  }
  assert.deepEqual(opened, [], 'no editor for an unticked transport');
  const toasts = (document.getElementById('toastContainer')?.children || []).map(n => n.innerHTML).join(' ');
  assert.match(toasts, /Tick HTTP.*Tick I/s, 'a toast says which transport to tick');
  assert.equal(app.editStudioCommand(view, dev.commands[0]), true);
  assert.deepEqual(opened, [['plugin', 'Home']]);
  app.openCommandEditModal = realOpen;
});

await t.check('the command editor keeps the command\'s own transport (what Save posts)', async () => {
  const dev = { id: '9', name: 'Amp', type: 'Combined', transports: ['plugin', 'ir'], plugin: 'kodi',
    commands: [{ name: 'Home', transport: 'plugin', keyCode: 'PLUGIN:kodi:home' },
               { name: 'Vol+', transport: 'ir', keyCode: '0000 006D', port: 2 }] };
  const ids = ['cmdEditModal', 'editCmdDevId', 'editCmdOldName', 'editCmdName', 'editCmdPayload', 'editCmdRepeats', 'editCmdPort'];
  for (const id of ids) {
    if (!document.getElementById(id)) {
      const n = document.createElement(id === 'cmdEditModal' ? 'div' : 'input');
      n.setAttribute('id', id);
      body.appendChild(n);
    }
  }
  app.openCommandEditModal(app.studioView(dev, 'plugin'), dev.commands[1]);
  assert.equal(document.getElementById('cmdEditModal').dataset.transport, 'ir');
});

await t.check('multi-plugin studioView switches plugin and config per plugin id', async () => {
  const multi = {
    id: '20', name: 'TV', type: 'Combined', transports: ['ir', 'plugin'],
    plugin: 'kodi', config: { host: '10.0.0.10' },
    plugins: { kodi: { host: '10.0.0.10' }, plex: { host: '10.0.0.11', port: 32400 } },
    commands: [
      { id: 'c_1', name: 'Play', transport: 'ir', keyCode: '0000 006D' },
      { id: 'c_2', name: 'Play', transport: 'plugin', plugin: 'kodi', keyCode: 'PLUGIN:kodi:play' },
      { id: 'c_3', name: 'Play', transport: 'plugin', plugin: 'plex', keyCode: 'PLUGIN:plex:play' }
    ]
  };
  const vKodi = app.studioView(multi, 'plugin', 'kodi');
  assert.equal(vKodi.plugin, 'kodi');
  assert.deepEqual(vKodi.config, { host: '10.0.0.10' });
  const vPlex = app.studioView(multi, 'plugin', 'plex');
  assert.equal(vPlex.plugin, 'plex');
  assert.deepEqual(vPlex.config, { host: '10.0.0.11', port: 32400 });
  app.client.commandTransport = { deviceId: '20', transport: 'plugin', plugin: 'plex' };
  const withTr = app.client.withCommandTransport({ deviceId: '20', name: 'Pause' });
  assert.equal(withTr.transport, 'plugin');
  assert.equal(withTr.plugin, 'plex');
  app.client.commandTransport = null;
});

await t.check('device edit box prefill and save keeps all plugins of a multi-plugin device', async () => {
  const { HarmonyAppPlugins } = await import('../android-app/src/app/app_plugins.js');
  const { HarmonyAppEventsNav } = await import('../android-app/src/app/app_events_nav.js');
  const navApp = Object.create(HarmonyAppEventsNav.prototype);
  const origEditTypeChanged = HarmonyAppPlugins.prototype.handleEditDeviceTypeChanged;
  let editCalls = 0;
  for (const k of Object.getOwnPropertyNames(HarmonyAppDevicesStudio.prototype)) {
    if (k !== 'constructor') navApp[k] = HarmonyAppDevicesStudio.prototype[k];
  }
  navApp.handleEditDeviceTypeChanged = function(st, pc) { editCalls++; return origEditTypeChanged.call(this, st, pc); };
  navApp.getPluginForType = HarmonyAppPlugins.prototype.getPluginForType;
  navApp.studioTransports = {};
  navApp.studioPlugins = {};
  navApp.fetchInstalledPluginsOnce = () => {};
  navApp.client = new HarmonyClient();
  await navApp.client.getStatus();
  navApp.installedPlugins = [
    { id: 'kodi', name: 'Kodi', device_definition: { display_name: 'Kodi', config_fields: [{ key: 'host', type: 'string', default: '' }] } },
    { id: 'plex', name: 'Plex', device_definition: { display_name: 'Plex', config_fields: [{ key: 'token', type: 'string', default: '' }] } }
  ];
  navApp.inventory = { devices: [{
    id: '20', name: 'TV', type: 'Combined', transports: ['ir', 'plugin'],
    plugin: 'kodi', config: { host: '10.0.0.10' },
    plugins: { kodi: { host: '10.0.0.10' }, plex: { token: 'abc' }, nocards: { enabled: true } },
    commands: []
  }] };
  navApp.selectedIrDeviceId = '20';
  navApp.updateBadgeForSelect = () => {};
  navApp.formatIconDisplayName = (x) => x;
  navApp.loadIrDevices = async () => {};
  navApp.renderDevicesList = () => {};

  const mkEl = (tag, id, attrs = {}) => {
    let el = document.getElementById(id);
    if (!el) {
      el = document.createElement(tag);
      el.setAttribute('id', id);
      body.appendChild(el);
    }
    for (const [k, v] of Object.entries(attrs)) el[k] = v;
    return el;
  };
  const sel = mkEl('select', 'manageDeviceSelect');
  sel.innerHTML = '';
  const opt20 = document.createElement('option');
  opt20.value = '20';
  opt20.selected = true;
  sel.appendChild(opt20);
  sel.value = '20';

  mkEl('button', 'btnEditCurrentDevice');
  const editBox = mkEl('div', 'devEditConfigBox');
  editBox.style.display = 'none';
  mkEl('input', 'editDevName');
  const editType = mkEl('select', 'editDevType');
  editType.innerHTML = '';
  for (const val of ['Combined', 'plugin:kodi']) {
    const o = document.createElement('option');
    o.setAttribute('value', val);
    o.value = val;
    editType.appendChild(o);
  }
  editType.value = 'plugin:kodi';
  mkEl('input', 'editDevMfg');
  mkEl('input', 'editDevModel');
  mkEl('select', 'editDevIcon');
  mkEl('div', 'editDevPluginConfigWrap');
  mkEl('button', 'btnSaveDevDetails');
  mkEl('div', 'devEditStatus');

  navApp.bindNavigationAndDeviceEvents();

  // Trigger Edit button click
  await document.getElementById('btnEditCurrentDevice').click();
  const wrap = document.getElementById('editDevPluginConfigWrap');
  assert.ok(wrap.innerHTML.includes('data-plugin-id="kodi"'), `editCalls=${editCalls} curId=${navApp.selectedIrDeviceId} devs=${navApp.inventory?.devices?.length} name=${document.getElementById('editDevName').value} boxDisplay=${editBox.style.display} type=${editType.value} wrap=${wrap.innerHTML.slice(0, 120)}`);
  assert.ok(wrap.innerHTML.includes('data-plugin-id="plex"'), 'plex card rendered on edit open');

  // Create card DOM nodes for fake DOM querySelectorAll and trigger Save
  const c1 = document.createElement('div');
  c1.className = 'card plug-cfg-card';
  c1.setAttribute('data-plugin-id', 'kodi');
  const i1 = document.createElement('input');
  i1.id = 'edit_plug_cfg_host';
  i1.value = '10.0.0.10';
  c1.appendChild(i1);
  wrap.appendChild(c1);

  const c2 = document.createElement('div');
  c2.className = 'card plug-cfg-card';
  c2.setAttribute('data-plugin-id', 'plex');
  const i2 = document.createElement('input');
  i2.id = 'edit_plug_cfg_plex__token';
  i2.value = 'xyz';
  c2.appendChild(i2);
  wrap.appendChild(c2);

  calls.length = 0;
  await document.getElementById('btnSaveDevDetails').click();
  await new Promise(r => setTimeout(r, 10));
  const saveCall = calls.find(c => c.path.includes('/ir/device'));
  assert.ok(saveCall, 'edit save posted /ir/device: ' + JSON.stringify(calls.map(c => c.path)));
  const saved = bodyOf(saveCall);
  const savedPlugins = typeof saved.plugins === 'string' ? JSON.parse(saved.plugins) : saved.plugins;
  assert.deepEqual(savedPlugins, { kodi: { host: '10.0.0.10' }, plex: { token: 'xyz' }, nocards: { enabled: true } });
});

await t.check('each plugin card\'s pair button names its own status line (edit box and new device)', async () => {
  const { HarmonyAppPlugins } = await import('../android-app/src/app/app_plugins.js');
  const app = Object.create(HarmonyAppPlugins.prototype);
  const pairing = { supported: true, type: 'listen', timeout_s: 30 };
  app.installedPlugins = [
    { id: 'kodi', name: 'Kodi', pairing, device_definition: { display_name: 'Kodi', config_fields: [{ key: 'host', type: 'string', default: '' }] } },
    { id: 'plex', name: 'Plex', pairing, device_definition: { display_name: 'Plex', config_fields: [{ key: 'token', type: 'string', default: '' }] } }
  ];
  app.fetchInstalledPluginsOnce = () => {};
  app.updateDeviceStudioPluginTypes = () => {};
  app.getPluginForType = HarmonyAppPlugins.prototype.getPluginForType;
  // the status line ids of the rendered cards, and the status line each pair button names
  const pairs = html => ({
    statusIds: [...html.matchAll(/class="muted mini" id="([^"]+)"/g)].map(m => m[1]),
    named: [...html.matchAll(/btn-trigger-plug-pair" data-plugin-id="([^"]+)"[^>]*?(?:data-status-id="([^"]*)")?>/g)]
      .map(m => ({ plugin: m[1], status: m[2] || null }))
  });
  const wrapEl = id => {
    let el = document.getElementById(id);
    if (!el) { el = document.createElement('div'); el.setAttribute('id', id); body.appendChild(el); }
    return el;
  };

  const edit = wrapEl('editDevPluginConfigWrap');
  app.handleEditDeviceTypeChanged('plugin:kodi', { plugin: 'kodi', plugins: { kodi: {}, plex: {} } });
  const e = pairs(edit.innerHTML);
  assert.deepEqual(e.statusIds, ['edit_plug_pair_status', 'edit_plug_pair_status_plex']);
  assert.deepEqual(e.named, [{ plugin: 'kodi', status: 'edit_plug_pair_status' }, { plugin: 'plex', status: 'edit_plug_pair_status_plex' }]);

  const nw = wrapEl('newDevicePluginConfigWrap');
  app.handleDeviceTypeChanged('Combined', true, ['kodi', 'plex']);
  const n = pairs(nw.innerHTML);
  assert.deepEqual(n.statusIds, ['new_plug_pair_status', 'new_plug_pair_status_plex']);
  assert.deepEqual(n.named, [{ plugin: 'kodi', status: 'new_plug_pair_status' }, { plugin: 'plex', status: 'new_plug_pair_status_plex' }]);
});

console.warn = quietWarn;
t.finish();
