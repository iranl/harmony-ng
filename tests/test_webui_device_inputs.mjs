// Legacy web UI, device inputs (docs/API.md 3.2): the editor table in Edit Device Details.
// Rows draw the device's list with its commands to choose from, a Home Assistant device's list is
// read only, the checks before a save are the Hub's (1 to 63 bytes, no control characters, names
// unique without case, a command chosen, at most 32), an empty row is left out, the save sends the
// list (as JSON text in the form post) and the device mapper keeps the field.
// Runs in Node with a stand-in DOM: no browser, no Hub.
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { installFakeDom, allowJsonImports, makeChecker } from './webui_fake_dom.mjs';

installFakeDom();
await allowJsonImports();
const quietWarn = console.warn;
console.warn = () => {};
const di = await import('../android-app/src/app/device_inputs.js');
const { HarmonyClient } = await import('../android-app/src/api.js');
console.warn = quietWarn;

const t = makeChecker('Legacy web UI: device inputs table');

await t.check('rows show the name and the command chosen from the device\'s commands', () => {
  const html = di.renderInputRows([{ name: 'HDMI 1', command: 'InputHdmi1' }], ['PowerOn', 'InputHdmi1']);
  assert.match(html, /class="form-control form-control-sm dev-input-name"[^>]*value="HDMI 1"/);
  assert.match(html, /<option value="InputHdmi1" selected>InputHdmi1<\/option>/);
  assert.match(html, /<option value="PowerOn">PowerOn<\/option>/);
  assert.match(html, /dev-input-remove" data-idx="0"/);
});

await t.check('names and commands are escaped', () => {
  const html = di.renderInputRows([{ name: '<b>"x"', command: 'A&B' }], ['A&B']);
  assert.ok(!html.includes('<b>'), 'raw markup in the row');
  assert.match(html, /value="&lt;b&gt;&quot;x&quot;"/);
  assert.match(html, /<option value="A&amp;B" selected>A&amp;B<\/option>/);
});

await t.check('a command the device no longer has stays visible in its row', () => {
  const html = di.renderInputRows([{ name: 'TV', command: 'Gone' }], ['PowerOn']);
  assert.match(html, /<option value="Gone" selected>Gone<\/option>/);
});

await t.check('a Home Assistant device: read only (no remove button, disabled fields)', () => {
  assert.equal(di.inputsReadOnly({ type: 'HomeAssistant', ha: { key: 'k' } }), true);
  assert.equal(di.inputsReadOnly({ homeAssistant: true }), true);
  assert.equal(di.inputsReadOnly({ type: 'HomeAssistant' }), false, 'a plain device of that type (12.3) is edited');
  assert.equal(di.inputsReadOnly({ type: 'IR' }), false);
  const html = di.renderInputRows([{ name: 'Netflix', command: 'Source' }], ['Source'], true);
  assert.ok(!html.includes('dev-input-remove'));
  assert.match(html, /dev-input-name"[^>]* disabled>/);
});

await t.check('no rows: a "none" line', () => {
  assert.match(di.renderInputRows([], ['PowerOn']), /dev-input-none/);
});

await t.check('the checks the Hub makes', () => {
  assert.equal(di.checkInputRows([{ name: 'HDMI 1', command: 'InputHdmi1' }]), null);
  assert.ok(di.checkInputRows([{ name: 'x'.repeat(64), command: 'A' }]), '64 bytes');
  assert.equal(di.checkInputRows([{ name: 'x'.repeat(63), command: 'A' }]), null, '63 bytes');
  assert.ok(di.checkInputRows([{ name: 'é'.repeat(32), command: 'A' }]), '64 bytes of UTF-8 (32 characters)');
  assert.ok(di.checkInputRows([{ name: 'A\u0085', command: 'A' }]), 'a C1 control character');
  assert.ok(di.checkInputRows([{ name: 'TV', command: 'A' }, { name: 'tv', command: 'B' }]), 'names equal without case');
  assert.ok(di.checkInputRows([{ name: 'tv', command: 'A' }, { name: 'TV', command: 'B' }]), 'names equal without case, upper case second');
  assert.ok(di.checkInputRows([{ name: 'TV', command: '' }]), 'no command chosen');
  assert.ok(di.checkInputRows([{ name: '', command: 'A' }]), 'a command without a name');
  const many = Array.from({ length: 33 }, (_, i) => ({ name: `In ${i}`, command: 'A' }));
  assert.ok(di.checkInputRows(many), '33 inputs');
  assert.equal(di.checkInputRows(many.slice(0, 32)), null, '32 inputs');
  assert.equal(di.checkInputRows([{ name: '', command: '' }]), null, 'an empty row is no error');
});

await t.check('what the save sends: the filled rows, [] when none', () => {
  assert.deepEqual(di.inputsPayload([{ name: 'TV', command: 'InputTv' }, { name: '', command: '' }]),
    [{ name: 'TV', command: 'InputTv' }]);
  assert.deepEqual(di.inputsPayload([]), []);
});

await t.check('the rows are read back from the table', () => {
  const list = document.createElement('div');
  const row = (name, cmd) => {
    const r = document.createElement('div');
    r.className = 'dev-input-row';
    const n = document.createElement('input');
    n.className = 'dev-input-name';
    n.value = name;
    const s = document.createElement('select');
    s.className = 'dev-input-cmd';
    const o = document.createElement('option');
    o.value = cmd;
    s.appendChild(o);
    s.value = cmd;
    r.appendChild(n);
    r.appendChild(s);
    list.appendChild(r);
  };
  row('  HDMI 1 ', 'InputHdmi1');
  row('TV', 'InputTv');
  assert.deepEqual(di.readInputRows(list), [{ name: '  HDMI 1 ', command: 'InputHdmi1' }, { name: 'TV', command: 'InputTv' }],
    'read as typed: a redraw while the user types keeps a space at the end');
});

await t.check('the names are trimmed by the checks and the save, not when read', () => {
  assert.deepEqual(di.inputsPayload([{ name: '  HDMI 1 ', command: 'InputHdmi1' }, { name: '   ', command: '' }]),
    [{ name: 'HDMI 1', command: 'InputHdmi1' }], 'trimmed; a row of spaces is an empty row');
  assert.equal(di.checkInputRows([{ name: 'TV ', command: 'A' }, { name: 'tv', command: 'B' }]) !== null, true,
    'names equal once trimmed');
  assert.ok(di.checkInputRows([{ name: '  ', command: 'A' }]), 'a command with a name of spaces');
  assert.equal(di.checkInputRows([{ name: ' ', command: '' }]), null, 'a row of spaces is an empty row');
  assert.equal(di.checkInputRows([{ name: ' ' + 'x'.repeat(63) + ' ', command: 'A' }]), null, '63 bytes once trimmed');
});

await t.check('the form post carries the list as JSON text', async () => {
  const c = new HarmonyClient('http://hub.test');
  let sent = null;
  c.postForm = async (path, payload) => { sent = { path, payload }; return { ok: true }; };
  await c.saveDeviceDetails({ deviceId: '3', inputs: [{ name: 'TV', command: 'InputTv' }] });
  assert.equal(sent.path, '/ir/device');
  assert.equal(sent.payload.inputs, '[{"name":"TV","command":"InputTv"}]');
  await c.saveDeviceDetails({ deviceId: '3', inputs: [] });
  assert.equal(sent.payload.inputs, '[]', '[] removes the list');
  await c.saveDeviceDetails({ deviceId: '3' });
  assert.equal('inputs' in sent.payload, false, 'left out when not given');
});

await t.check('the device mapper keeps the list and marks Home Assistant devices', async () => {
  const c = new HarmonyClient('http://hub.test');
  c.request = async () => ({ devices: [
    { id: '3', name: 'TV', type: 'IR', commands: [{ name: 'InputTv' }], inputs: [{ name: 'TV', command: 'InputTv' }] },
    { id: '21', name: 'HA TV', type: 'HomeAssistant', ha: { key: 'k' }, commands: [], inputs: [{ name: 'Netflix', command: 'Source' }] },
    { id: '4', name: 'Box', type: 'IR', commands: [] }] });
  const inv = await c.getInventory();
  assert.deepEqual(inv.devices[0].inputs, [{ name: 'TV', command: 'InputTv' }]);
  assert.equal(inv.devices[0].homeAssistant, false);
  assert.equal(inv.devices[1].homeAssistant, true);
  assert.deepEqual(inv.devices[2].inputs, []);
});

await t.check('the save sends the table only when changed, for the device it was drawn for', () => {
  const base = { readOnly: false, dirty: true, tableDeviceId: '3', savedDeviceId: '3' };
  assert.equal(di.inputsTableToSend(base), true);
  assert.equal(di.inputsTableToSend({ ...base, savedDeviceId: 3 }), true, 'ids compared as text');
  assert.equal(di.inputsTableToSend({ ...base, dirty: false }), false, 'not changed: the Hub keeps its list');
  assert.equal(di.inputsTableToSend({ ...base, savedDeviceId: '4' }), false, 'a table drawn for another device');
  assert.equal(di.inputsTableToSend({ ...base, tableDeviceId: null }), false, 'no table drawn');
  assert.equal(di.inputsTableToSend({ ...base, readOnly: true }), false, 'a Home Assistant device');
});

await t.check('the editor has the table, drawn on open and sent on save', () => {
  const html = readFileSync(new URL('../android-app/index.html', import.meta.url), 'utf8');
  for (const id of ['devEditInputsBox', 'devInputsList', 'btnAddDevInput', 'devInputsHint'])
    assert.ok(html.includes(`id="${id}"`), `${id} missing`);
  const studio = readFileSync(new URL('../android-app/src/app/app_devices_studio.js', import.meta.url), 'utf8');
  assert.match(studio, /this\.renderDeviceInputs\(fullDev\)/, 'the table is not drawn with every command of the device');
  const nav = readFileSync(new URL('../android-app/src/app/app_events_nav.js', import.meta.url), 'utf8');
  assert.match(nav, /inputs: inputRows \? inputsPayload\(inputRows\) : undefined/, 'the save does not send the list');
  assert.match(nav, /checkInputRows\(inputRows\)/, 'the save does not check the rows first');
  assert.match(nav, /inputsTableToSend\(\{ readOnly: this\.devInputsReadOnly, dirty: this\.devInputsDirty,\s*tableDeviceId: this\.devInputsDeviceId, savedDeviceId: devId \}\)/,
    'the save does not ask whether the table is to be sent');
  assert.match(nav, /const inputRows = sendInputs \? readInputRows\(/, 'the save reads the table whatever the answer');
  assert.match(nav, /this\.devInputsDirty = false;\s*\n\s*if \(typeof this\.renderDeviceInputs === 'function'\) this\.renderDeviceInputs\(dev\);/,
    'opening the editor does not drop edits left unsaved');
});

await t.check('a draw of the same device keeps the rows being edited; another device or a saved one shows its list', async () => {
  const quiet = console.warn;
  console.warn = () => {};
  const { HarmonyAppDevicesStudio } = await import('../android-app/src/app/app_devices_studio.js');
  console.warn = quiet;
  const draw = HarmonyAppDevicesStudio.prototype.renderDeviceInputs;
  const list = document.createElement('div');
  list.id = 'devInputsList';
  document.body.appendChild(list);
  const fill = (name, cmd) => {
    list.innerHTML = '';
    const r = document.createElement('div');
    r.className = 'dev-input-row';
    const n = document.createElement('input');
    n.className = 'dev-input-name';
    n.value = name;
    const s = document.createElement('select');
    s.className = 'dev-input-cmd';
    s.value = cmd;
    r.appendChild(n);
    r.appendChild(s);
    list.appendChild(r);
  };
  const tvDev = { id: '3', type: 'IR', commands: [{ name: 'InputTv' }, { name: 'InputHdmi1' }],
    inputs: [{ name: 'TV', command: 'InputTv' }] };
  const app = {};
  draw.call(app, tvDev);
  assert.match(list.innerHTML, /value="TV"/, 'first draw: the stored list');
  fill('HDMI 1', 'InputHdmi1'); // the user edits the row
  app.devInputsDirty = true;
  draw.call(app, tvDev); // drawn again (command dialog, live refresh)
  assert.match(list.innerHTML, /value="HDMI 1"/, 'the edited row is kept');
  assert.doesNotMatch(list.innerHTML, /value="TV"/);
  fill('HDMI 1', 'InputHdmi1');
  app.devInputsDirty = false; // saved
  draw.call(app, tvDev);
  assert.match(list.innerHTML, /value="TV"/, 'after a save: the Hub\'s list');
  fill('HDMI 1', 'InputHdmi1');
  app.devInputsDirty = true;
  draw.call(app, { id: '4', type: 'IR', commands: [{ name: 'X' }], inputs: [{ name: 'Box', command: 'X' }] });
  assert.match(list.innerHTML, /value="Box"/, 'another device: its own list');
  assert.equal(app.devInputsDirty, false);
  list.remove?.();
});

t.finish();
