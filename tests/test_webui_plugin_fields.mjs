// Plugin devices in both web UIs (docs/PLUGINS.md):
// - a config field of "type": "boolean" is a checkbox, saved as true / false: a command's irWhen
//   names such a field to turn its infrared alternative on (the inputs were text fields, saved
//   "on" or "")
// - a command made from the manifest's default_commands keeps irKeyCode and irWhen (the legacy
//   UI kept name, keyCode, raw and range only)
// - the marketplace offers an update only for a newer catalog release, never for an older one
//   than the installed plugin (both UIs)
// Runs in Node with a stand-in DOM: no browser, no Hub.
import assert from 'node:assert/strict';
import { installFakeDom, makeChecker, tick, allowJsonImports } from './webui_fake_dom.mjs';

const { body } = installFakeDom();
await allowJsonImports();
const legacy = await import('../android-app/src/app/plugin_fields.js');
const fresh = await import('../frontend/src/views/setup/plugin-fields.js');

const BOOL = { key: 'hdmi_via_ir', label: 'Send HDMI keys as infrared', type: 'boolean' };
const HOST = { key: 'host', label: 'Host', type: 'string' };
const IR = 'G:GoVideoO1 32 Bit:()(0xE0E07D82)():3';
const t = makeChecker('Web UIs: plugin boolean fields and infrared alternative of default commands');

await t.check('a stored value turns a boolean field on as the Hub reads it', () => {
  for (const ui of [legacy, fresh]) {
    for (const v of [true, 1, 2, 'true', 'TRUE', '1']) assert.equal(ui.configFlagOn(v), true, String(v));
    for (const v of [false, 0, '0', 'false', '', 'on', null, undefined]) assert.equal(ui.configFlagOn(v), false, String(v));
  }
});

await t.check('legacy UI: a boolean field is a checkbox, checked from the stored value', () => {
  const on = legacy.pluginFieldHtml(BOOL, 'edit_plug_cfg_', true, true);
  assert.match(on, /id="edit_plug_cfg_hdmi_via_ir" type="checkbox" checked>/);
  const off = legacy.pluginFieldHtml(BOOL, 'plug_cfg_', undefined);
  assert.match(off, /id="plug_cfg_hdmi_via_ir" type="checkbox">/);
  assert.match(legacy.pluginFieldHtml(HOST, 'plug_cfg_', '10.0.0.5'), /type="text"\s+value="10\.0\.0\.5"/);
});

await t.check('legacy UI: a boolean field takes a whole grid row, other inputs sit at the bottom of their cell', () => {
  assert.match(legacy.pluginFieldHtml(BOOL, 'plug_cfg_', true), /grid-column: 1 \/ -1/);
  assert.match(legacy.pluginFieldHtml(HOST, 'plug_cfg_', ''), /justify-content: flex-end/);
});

await t.check('legacy UI: a command with an infrared alternative shows an IR badge, lit while its switch is on', () => {
  const cmd = { name: 'HDMI 2', keyCode: 'PLUGIN:samsung-tv:HDMI 2', irKeyCode: IR, irWhen: 'hdmi_via_ir' };
  assert.match(legacy.irAltBadgeHtml(cmd, { hdmi_via_ir: true }), /class="badge ok mini"[^>]*>IR</);
  assert.match(legacy.irAltBadgeHtml(cmd, { hdmi_via_ir: false }), /class="badge subtle mini"/);
  assert.match(legacy.irAltBadgeHtml(cmd, null), /class="badge subtle mini"/);
  assert.ok(legacy.irAltBadgeHtml(cmd, {}).includes('0xE0E07D82'), 'the code is in the title');
  assert.equal(legacy.irAltBadgeHtml({ name: 'Home', keyCode: 'PLUGIN:samsung-tv:Home' }, { hdmi_via_ir: true }), '');
  assert.equal(legacy.irAltBadgeHtml({ name: 'X', irKeyCode: IR }, { hdmi_via_ir: true }), '', 'no irWhen: no badge');
});

await t.check('legacy UI: a checkbox saves true / false, a number field a number', () => {
  assert.equal(legacy.pluginInputValue({ type: 'checkbox', checked: true, value: 'on' }), true);
  assert.equal(legacy.pluginInputValue({ type: 'checkbox', checked: false, value: 'on' }), false);
  assert.equal(legacy.pluginInputValue({ type: 'number', value: '8060' }), 8060);
  assert.equal(legacy.pluginInputValue({ type: 'text', value: 'x' }), 'x');
});

await t.check('legacy UI: a command from default_commands keeps irKeyCode and irWhen', () => {
  const c = legacy.pluginDefaultCommand({ name: 'HDMI 2', keyCode: 'PLUGIN:samsung-tv:KEY_HDMI2', irKeyCode: IR, irWhen: 'hdmi_via_ir' }, 'samsung-tv');
  assert.deepEqual(c, { name: 'HDMI 2', keyCode: 'PLUGIN:samsung-tv:KEY_HDMI2', raw: 'PLUGIN:samsung-tv:KEY_HDMI2', irKeyCode: IR, irWhen: 'hdmi_via_ir' });
  const plain = legacy.pluginDefaultCommand({ name: 'Level', range: [0, 31] }, 'fan');
  assert.deepEqual(plain, { name: 'Level', keyCode: 'PLUGIN:fan:Level', raw: 'PLUGIN:fan:Level', range: [0, 31] });
});

await t.check('new UI: a boolean field is a checkbox and saves true / false', () => {
  const on = fresh.pluginFieldInput(BOOL, true);
  assert.equal(on.type, 'checkbox');
  assert.equal(on.checked, true);
  assert.equal(fresh.pluginInputValue(on), true);
  const off = fresh.pluginFieldInput(BOOL, 'false');
  assert.equal(off.checked, false);
  assert.equal(fresh.pluginInputValue(off), false);
  const row = fresh.pluginFieldRow(BOOL, on);
  assert.equal(row.tagName, 'label');
  assert.ok(row.textContent.includes('Send HDMI keys as infrared'));
});

await t.check('new UI: text and number fields are unchanged', () => {
  const host = fresh.pluginFieldInput(HOST, ' 10.0.0.5 ');
  assert.equal(host.type, 'text');
  assert.equal(fresh.pluginInputValue(host), '10.0.0.5');
  const port = fresh.pluginFieldInput({ key: 'port', type: 'number' }, 8060);
  assert.equal(fresh.pluginInputValue(port), 8060);
});

await t.check('new UI: a command with an infrared alternative shows an IR badge, lit while its switch is on', () => {
  const cmd = { name: 'HDMI 2', keyCode: 'PLUGIN:samsung-tv:HDMI 2', irKeyCode: IR, irWhen: 'hdmi_via_ir' };
  const on = fresh.irAltBadge(cmd, { hdmi_via_ir: true });
  assert.equal(on.textContent, 'IR');
  assert.equal(on.className, 'badge badge-success');
  assert.equal(fresh.irAltBadge(cmd, { hdmi_via_ir: false }).className, 'badge');
  assert.equal(fresh.irAltBadge(cmd, null).className, 'badge');
  assert.ok(String(on.getAttribute('title')).includes('0xE0E07D82'), 'the code is in the title');
  assert.equal(fresh.irAltBadge({ name: 'Home', keyCode: 'PLUGIN:samsung-tv:Home' }, { hdmi_via_ir: true }), null);
  assert.equal(fresh.irAltBadge({ name: 'X', irKeyCode: IR }, { hdmi_via_ir: true }), null, 'no irWhen: no badge');
});

// installed version, catalog version, whether the marketplace offers an update, and whether the
// installed plugin runs on this Hub (compatible false: built for the other platform, such as a v4
// plugin on a v4-time64 Hub: the catalog's build for this Hub is offered also at the same version)
const UPDATE_CASES = [['1.3.0', '1.2.0', false, true], ['1.2.0', '1.2.0', false, true], ['1.2.0', '1.3.0', true, true],
  ['1.10.0', '1.9.0', false, true], ['1.2.0', '1.2.0', true, false], ['1.3.0', '1.2.0', true, false]];
const catalogEntry = (version) => ({ id: 'ps5-wake', name: 'PS5', version, download_url: 'https://example.org/a.tar.gz',
  sha256: 'a'.repeat(64), compatible: true });

await t.check('legacy UI: the marketplace offers a newer release, or the build for this Hub of a plugin it does not start', async () => {
  const { HarmonyAppPlugins } = await import('../android-app/src/app/app_plugins.js');
  const el = document.createElement('div');
  el.id = 'marketplaceCatalogList';
  body.appendChild(el);
  const own = Object.create(HarmonyAppPlugins.prototype);
  const app = new Proxy(own, { get: (o, k) => (k in o ? o[k] : () => {}) });
  try {
    for (const [inst, cat, update, compatible] of UPDATE_CASES) {
      own.installedPlugins = [{ id: 'ps5-wake', version: inst, compatible }];
      own.marketplaceCatalog = [catalogEntry(cat)];
      try { own.renderMarketplaceCatalog.call(app); } catch (_) { /* button binding on the stand-in DOM */ }
      assert.equal(/btn-update-plugin|Update to v/.test(el.innerHTML), update, `installed ${inst} (${compatible}), catalog ${cat}`);
    }
  } finally {
    el.remove();
  }
});

await t.check('legacy UI: on-demand idle plugin shows On-demand badge and omits Start and Restart', async () => {
  const { HarmonyAppPlugins } = await import('../android-app/src/app/app_plugins.js');
  const el = document.createElement('div');
  el.id = 'installedPluginsList';
  body.appendChild(el);
  const own = Object.create(HarmonyAppPlugins.prototype);
  const app = new Proxy(own, { get: (o, k) => (k in o ? o[k] : () => {}) });
  try {
    own.installedPlugins = [{ id: 'ps5-wake', name: 'PS5', version: '1.4.0', enabled: true, running: false, on_demand: true }];
    try { own.renderInstalledPlugins.call(app); } catch (_) { /* button binding on the stand-in DOM */ }
    assert.ok(el.innerHTML.includes('On-demand (Idle)'), 'expected On-demand (Idle) badge');
    assert.ok(!el.innerHTML.includes('btn-plugin-restart'), 'idle on-demand plugin should omit Restart');
    assert.ok(!el.innerHTML.includes('btn-plugin-start'), 'idle on-demand plugin should omit Start');

    own.installedPlugins = [{ id: 'ps5-wake', name: 'PS5', version: '1.4.0', enabled: true, running: true, pid: 42, on_demand: true }];
    try { own.renderInstalledPlugins.call(app); } catch (_) { /* button binding on the stand-in DOM */ }
    assert.ok(el.innerHTML.includes('Running (PID 42)'), 'running on-demand plugin shows PID');
    assert.ok(el.innerHTML.includes('btn-plugin-stop'), 'running on-demand plugin shows Stop');
  } finally {
    el.remove();
  }
});

await t.check('new UI: the marketplace offers a newer release, or the build for this Hub of a plugin it does not start', async () => {
  const { api } = await import('../frontend/src/api/index.js');
  const { createView } = await import('../frontend/src/views/setup/plugins.js');
  for (const [inst, cat, update, compatible] of UPDATE_CASES) {
    api.getPlugins = async () => ({ plugins: [{ id: 'ps5-wake', version: inst, compatible }] });
    api.getPluginMarketplace = async () => ({ marketplace: [catalogEntry(cat)] });
    api.getPluginRepositories = async () => ({ repositories: [] });
    const view = createView();
    for (let i = 0; i < 5; i++) await tick();
    const tab = [...view.walk()].find(n => n.tagName === 'button' && /Marketplace/.test(n.textContent));
    assert.ok(tab, 'no marketplace tab');
    await tab.fire('click');
    for (let i = 0; i < 5; i++) await tick();
    const btns = [...view.walk()].filter(n => n.tagName === 'button').map(n => n.textContent);
    assert.equal(btns.some(b => /^Update/.test(b)), update, `installed ${inst} (${compatible}), catalog ${cat}: ${btns.join(' | ')}`);
  }
});

await t.check('legacy UI: pluginSelectableCommands merges default_commands and optional_commands without duplicating defaults', () => {
  const plug = {
    id: 'ps5-ava',
    device_definition: {
      default_commands: [
        { name: 'PowerOff', keyCode: 'PLUGIN:ps5-ava:PowerOff' },
        { name: 'Standby', keyCode: 'PLUGIN:ps5-ava:Standby' },
      ],
      optional_commands: [
        { name: 'Standby', keyCode: 'PLUGIN:ps5-ava:Standby' },
        { name: 'Astro Bot', keyCode: 'PLUGIN:ps5-ava:launch:PPSA21564' },
      ],
    },
  };
  assert.deepEqual(
    legacy.pluginSelectableCommands(plug).map(c => c.name),
    ['PowerOff', 'Standby', 'Astro Bot']
  );
  assert.deepEqual(
    legacy.pluginSelectableCommands({ device_definition: { default_commands: plug.device_definition.default_commands } }).map(c => c.name),
    ['PowerOff', 'Standby']
  );
  const bad = {
    id: 'bad',
    device_definition: {
      default_commands: [{ name: 5, keyCode: 'X' }, { name: '   ' }, { name: 'Power', keyCode: 'P' }],
      optional_commands: [{ name: null }, { name: 42 }, { name: 'Opt', keyCode: 'O' }],
    },
  };
  assert.deepEqual(legacy.pluginSelectableCommands(bad).map(c => c.name), ['Power', 'Opt']);
  // "+ Add defaults": default_commands only, entries without a usable name dropped, the manifest's
  // device_definition as fallback; a plugin with only optional_commands has none
  assert.deepEqual(legacy.pluginDefaultCommands(bad).map(c => c.name), ['Power']);
  assert.deepEqual(legacy.pluginDefaultCommands({ manifest: bad }).map(c => c.name), ['Power']);
  assert.deepEqual(legacy.pluginDefaultCommands({ device_definition: { optional_commands: [{ name: 'Opt' }] } }), []);
});

await t.check('legacy UI: renderPluginPresetsList shows optional_commands and single Add posts range/irKeyCode/irWhen', async () => {
  const { HarmonyAppDevicesStudio } = await import('../android-app/src/app/app_devices_studio.js');
  const { HarmonyClientSystemRemotes } = await import('../android-app/src/api/api_system_remotes.js');
  const cont = body.appendChild(document.createElement('div'));
  cont.id = 'plugPresetsContainer';
  const fakeBtn = document.createElement('button');
  fakeBtn.setAttribute('data-name', 'Astro Bot');
  fakeBtn.setAttribute('data-code', 'PLUGIN:ps5-ava:launch:PPSA21564');
  cont.querySelectorAll = sel => (sel === '.btn-plug-preset-add' ? [fakeBtn] : []);
  const posted = [];
  const dev = {
    id: '42',
    plugin: 'ps5-ava',
    commands: [{ name: 'PowerOff', keyCode: 'PLUGIN:ps5-ava:PowerOff' }],
    config: {},
  };
  const plug = {
    id: 'ps5-ava',
    device_definition: {
      default_commands: [
        { name: 'PowerOff', keyCode: 'PLUGIN:ps5-ava:PowerOff' },
        { name: 5, keyCode: 'PLUGIN:ps5-ava:Bad' },
      ],
      optional_commands: [
        { name: 'Astro Bot', keyCode: 'PLUGIN:ps5-ava:launch:PPSA21564', range: [1, 5], irKeyCode: IR, irWhen: 'hdmi_via_ir' },
      ],
    },
  };
  const ctx = {
    installedPlugins: [plug],
    inventory: { devices: [dev] },
    client: {
      postJson: async (path, payload) => { posted.push({ path, payload }); return { ok: true }; },
      // the client's own method: a combined device's studio transport (none set here)
      withCommandTransport: HarmonyClientSystemRemotes.prototype.withCommandTransport,
      commandTransport: null,
    },
    refreshData: async () => {},
    updateStudioDeviceView: () => {},
  };
  await HarmonyAppDevicesStudio.prototype.renderPluginPresetsList.call(ctx, dev);
  assert.match(cont.innerHTML, /btn-plug-preset-add[^>]*data-name="Astro Bot"/);
  assert.doesNotMatch(cont.innerHTML, /PLUGIN:ps5-ava:Bad/);
  await fakeBtn.fire('click');
  assert.equal(posted.length, 1);
  assert.equal(posted[0].path, '/api/command-save');
  assert.deepEqual(posted[0].payload, {
    deviceId: '42',
    name: 'Astro Bot',
    raw: 'PLUGIN:ps5-ava:launch:PPSA21564',
    mode: 'plugin',
    range: [1, 5],
    irKeyCode: IR,
    irWhen: 'hdmi_via_ir',
  });
  // on a combined device the studio shows as its plugin view, the Add carries that transport
  posted.length = 0;
  ctx.client.commandTransport = { deviceId: '42', transport: 'plugin', plugin: 'ps5-ava' };
  await fakeBtn.fire('click');
  assert.equal(posted.length, 1);
  assert.equal(posted[0].payload.transport, 'plugin');
  assert.equal(posted[0].payload.plugin, 'ps5-ava');
  assert.deepEqual(posted[0].payload.range, [1, 5]);
});

await t.check('legacy UI: "+ Add defaults" adds the defaults of the plugin the studio shows, to that plugin', async () => {
  const { HarmonyAppDevicesStudio } = await import('../android-app/src/app/app_devices_studio.js');
  const { HarmonyAppEventsNav } = await import('../android-app/src/app/app_events_nav.js');
  const { HarmonyClientSystemRemotes } = await import('../android-app/src/api/api_system_remotes.js');
  const alerts = [];
  globalThis.alert = msg => { alerts.push(msg); };
  const posted = [];
  // a combined device with two plugins, the studio on the second one
  const dev = {
    id: '77', type: 'combined', transports: ['plugin'], plugin: 'opt',
    plugins: { opt: {}, opt2: {} }, commands: [{ name: 'Home', keyCode: 'PLUGIN:opt:Home' }],
  };
  const plugins = [
    { id: 'opt', device_definition: { default_commands: [{ name: 'Home', keyCode: 'PLUGIN:opt:Home' }] } },
    { id: 'opt2', device_definition: { default_commands: [{ name: 7, keyCode: 'PLUGIN:opt2:Bad' },
      { name: 'Menu', keyCode: 'PLUGIN:opt2:Menu', range: [1, 3], irKeyCode: IR, irWhen: 'hdmi_via_ir' }] } },
    { id: 'optonly', device_definition: { optional_commands: [{ name: 'Extra', keyCode: 'PLUGIN:optonly:Extra' }] } },
  ];
  const S = HarmonyAppDevicesStudio.prototype;
  const ctx = {
    selectedIrDeviceId: '77',
    installedPlugins: plugins,
    inventory: { devices: [dev] },
    studioPlugins: { 77: 'opt2' },
    studioTransports: { 77: 'plugin' },
    studioView: S.studioView, isCombinedDevice: S.isCombinedDevice, combinedPluginIds: S.combinedPluginIds,
    client: {
      postJson: async (path, payload) => { posted.push({ path, payload }); return { ok: true }; },
      withCommandTransport: HarmonyClientSystemRemotes.prototype.withCommandTransport,
      commandTransport: { deviceId: '77', transport: 'plugin', plugin: 'opt2' },
    },
    refreshData: async () => {},
    updateStudioDeviceView: () => {},
  };
  await HarmonyAppEventsNav.prototype.addPluginDefaultPresets.call(ctx);
  assert.deepEqual(alerts, []);
  assert.equal(posted.length, 1, JSON.stringify(posted));
  assert.equal(posted[0].payload.raw, 'PLUGIN:opt2:Menu');
  assert.equal(posted[0].payload.plugin, 'opt2');
  assert.equal(posted[0].payload.transport, 'plugin');
  assert.deepEqual(posted[0].payload.range, [1, 3]);
  assert.equal(posted[0].payload.irKeyCode, IR);
  assert.equal(posted[0].payload.irWhen, 'hdmi_via_ir');
  // again once the device has Menu: nothing posted, "all added"
  const { t: tr0 } = await import('../android-app/src/i18n.js');
  dev.commands.push({ name: 'Menu', keyCode: 'PLUGIN:opt2:Menu', plugin: 'opt2' });
  posted.length = 0;
  await HarmonyAppEventsNav.prototype.addPluginDefaultPresets.call(ctx);
  assert.equal(posted.length, 0);
  assert.deepEqual(alerts, [tr0('plg_all_cmds_added')]);
  alerts.length = 0;
  // typing in the presets filter box redraws the list for the plugin in view
  const sel = body.appendChild(document.createElement('select'));
  sel.id = 'manageDeviceSelect';
  sel.value = '77';
  const filterBox = body.appendChild(document.createElement('input'));
  filterBox.id = 'plugPresetsFilter';
  let drawn = null;
  ctx.renderPluginPresetsList = d => { drawn = d; };
  ctx.filterPluginPresets = HarmonyAppEventsNav.prototype.filterPluginPresets;
  const navApp = new Proxy(ctx, { get: (o, k) => (k in o ? o[k] : () => {}) });
  HarmonyAppEventsNav.prototype.bindNavigationAndDeviceEvents.call(navApp);
  await filterBox.fire('input');
  assert.equal(drawn?.plugin, 'opt2');
  sel.remove();
  filterBox.remove();
  // a plugin with only optional_commands: says it has no defaults, adds nothing
  posted.length = 0;
  const single = { id: '78', plugin: 'optonly', type: 'plugin:optonly', commands: [] };
  ctx.inventory.devices.push(single);
  ctx.selectedIrDeviceId = '78';
  ctx.client.commandTransport = null;
  await HarmonyAppEventsNav.prototype.addPluginDefaultPresets.call(ctx);
  assert.equal(posted.length, 0);
  assert.equal(alerts.length, 1);
  const { t: tr } = await import('../android-app/src/i18n.js');
  assert.equal(alerts[0], tr('plg_no_default_cmds'));
  assert.notEqual(tr('plg_no_default_cmds'), tr('plg_all_cmds_added'));
  // a sequence listed first is saved last (its steps must exist), as a sequence with its steps
  alerts.length = 0;
  plugins.push({ id: 'seq', device_definition: { default_commands: [
    { name: 'Wake', transport: 'macro', macroSteps: [{ command: 'Check', stopOnError: true }, { type: 'delay', delay: 500 }] },
    { name: 'Check', keyCode: 'PLUGIN:seq:Check' }] } });
  ctx.inventory.devices.push({ id: '79', plugin: 'seq', type: 'plugin:seq', commands: [] });
  ctx.selectedIrDeviceId = '79';
  await HarmonyAppEventsNav.prototype.addPluginDefaultPresets.call(ctx);
  assert.deepEqual(alerts, []);
  assert.deepEqual(posted.map(p => p.payload.name), ['Check', 'Wake']);
  assert.deepEqual(posted[1].payload, { deviceId: '79', name: 'Wake', transport: 'macro',
    macroSteps: [{ command: 'Check', stopOnError: true }, { type: 'delay', delay: 500 }] });
});

await t.check('a sequence on a Combined device: its steps name this plugin', async () => {
  const c = { name: 'Wake', transport: 'macro', macroSteps: [{ command: 'Check', stopOnError: true }, { type: 'delay', delay: 500 }] };
  assert.deepEqual(legacy.pluginCombinedCommand(c, 'seq'), { name: 'Wake', transport: 'macro', macroSteps: [
    { command: 'Check', stopOnError: true, transport: 'plugin', plugin: 'seq' }, { type: 'delay', delay: 500 }] });
  // added from the studio, which shows the device with its plugin's type
  const req = legacy.pluginPresetRequest(c, { id: '7', type: 'plugin:seq', transports: ['ir', 'plugin'] }, 'seq', d => d);
  assert.equal(req.deviceId, '7');
  assert.equal(req.transport, 'macro');
  assert.equal(req.macroSteps[0].plugin, 'seq');
  assert.deepEqual(legacy.pluginCombinedCommand({ name: 'Home' }, 'seq'),
    { name: 'Home', keyCode: 'PLUGIN:seq:Home', raw: 'PLUGIN:seq:Home', transport: 'plugin', plugin: 'seq' });
});

t.finish();
