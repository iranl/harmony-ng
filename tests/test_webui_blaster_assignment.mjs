import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { allowJsonImports, installFakeDom } from './webui_fake_dom.mjs';

const html = readFileSync(new URL('../android-app/index.html', import.meta.url), 'utf8');
const deviceAssignment = html.slice(html.indexOf('id="curDevPortSelect"'), html.indexOf('</select>', html.indexOf('id="curDevPortSelect"')));
const commandAssignment = html.slice(html.indexOf('id="editCmdPort"'), html.indexOf('</select>', html.indexOf('id="editCmdPort"')));
const frontend = readFileSync(new URL('../frontend/src/views/setup/devices-studio.js', import.meta.url), 'utf8');

function optionValue(source, key) {
  const option = source.match(new RegExp(`<option value="(\\d+)" data-i18n="${key}"`));
  assert.ok(option, `missing assignment option ${key}`);
  return Number(option[1]);
}

assert.deepEqual({
  hub: optionValue(deviceAssignment, 'hub_internal_ir_only'),
  port1: optionValue(deviceAssignment, 'precision_blaster_1'),
  port2: optionValue(deviceAssignment, 'precision_blaster_2'),
  hubAndPort1: optionValue(deviceAssignment, 'hub_plus_blaster_1'),
  hubAndPort2: optionValue(deviceAssignment, 'hub_plus_blaster_2'),
  bothPorts: optionValue(deviceAssignment, 'blaster_1_plus_2'),
}, { hub: 1, port1: 2, port2: 4, hubAndPort1: 3, hubAndPort2: 5, bothPorts: 6 });

assert.deepEqual({
  hub: optionValue(commandAssignment, 'opt_hub_internal_only'),
  port1: optionValue(commandAssignment, 'opt_precision_blaster_1'),
  port2: optionValue(commandAssignment, 'opt_precision_blaster_2'),
}, { hub: 1, port1: 2, port2: 4 });

assert.match(frontend, /value: 1, text: t\('ir_port_internal'/);
assert.match(frontend, /value: 2, text: t\('ir_port_blaster1'/);
assert.match(frontend, /value: 4, text: t\('ir_port_blaster2'/);

const { body } = installFakeDom();
await allowJsonImports();
const { HarmonyApp } = await import('../android-app/src/app.js');
const make = (tag, id, value = '') => {
  const el = document.createElement(tag);
  el.id = id;
  el.value = String(value);
  body.appendChild(el);
  return el;
};
const saveButton = make('button', 'btnSaveDevDetails');
const editButton = make('button', 'btnEditCurrentDevice');
make('select', 'manageDeviceSelect', '1');
const editBox = make('div', 'devEditConfigBox');
editBox.style.display = 'none';
const blasterBox = make('div', 'curDevBlasterBox');
blasterBox.style.display = 'none';
const portSelect = make('select', 'curDevPortSelect', '4');
for (let port = 0; port <= 7; port++) {
  const option = make('option', '', port);
  option.value = String(port);
  portSelect.appendChild(option);
}
for (const [id, value] of [
  ['editDevName', 'TV'],
  ['devInterDeviceDelay', '0'],
  ['devInterKeyDelay', '0'],
  ['devHoldInterKeyDelay', '0'],
  ['devPowerOnDelay', '1500'],
  ['devPressMinRepeats', ''],
  ['curDevBtHost', ''],
  ['curDevBtAutoReconnect', '1'],
  ['curDevBtDuration', '45'],
  ['curDevBtDelay', '0'],
  ['curDevBtTriggerCmd', ''],
  ['devIsPowerAlwaysOn', '0'],
  ['devHideOnRemote', '0'],
  ['devHideInDevicesTab', '0'],
]) make('input', id, value);
const timingsBox = make('div', 'devEditTimingsBox');
timingsBox.style.display = 'none';

const app = Object.create(HarmonyApp.prototype);
const combinedDevice = {
  id: '1', name: 'TV', type: 'Combined', plugin: 'kodi', transports: ['plugin', 'ir'], controlPort: 1
};
const saved = [];
app.inventory = { devices: [combinedDevice] };
app.selectedIrDeviceId = '1';
app.studioTransports = { '1': 'ir' };
app.client = { saveDeviceDetails: async data => { saved.push(data); return { ok: true }; } };
app.getPluginForType = () => null;
app.isNetDevice = dev => dev.type === 'HTTP' || dev.type === 'TCP';
app.updateDeviceStudioPluginTypes = () => {};
app.refreshData = async () => {};
app.bindNavigationAndDeviceEvents();

await editButton.fire('click');
assert.equal(blasterBox.style.display, 'flex', 'combined device exposes the selector for its selected IR transport');
portSelect.value = '4';
await saveButton.fire('click');
assert.equal(saved[0].controlPort, 4, 'the selected port is saved for the selected IR transport');

editBox.style.display = 'none';
app.studioTransports['1'] = 'plugin';
await editButton.fire('click');
assert.equal(blasterBox.style.display, 'none', 'combined device hides the selector for its plugin transport');
await saveButton.fire('click');
assert.equal(saved[1].controlPort, undefined, 'a hidden port is not sent for a non-IR transport');

console.log('Blaster assignment masks match the hardware emitter bits.');
