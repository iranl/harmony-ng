import assert from 'node:assert/strict';
import { installFakeDom, allowJsonImports } from './webui_fake_dom.mjs';
import { handsetIrChoices, handsetIrTarget, handsetIrValue } from '../android-app/src/handset_ir.js';
import { handsetIrChoices as frontendHandsetIrChoices } from '../frontend/src/utils/handset_ir.js';

const { body } = installFakeDom();
await allowJsonImports();
const { HarmonyClient } = await import('../android-app/src/api.js');
const { HarmonyAppDevicesStudio } = await import('../android-app/src/app/app_devices_studio.js');
const calls = [];
let slots = [
  { slot: 1, active: true, model: 'touch', model_name: 'Harmony Touch', has_screen: true, remote_id: 'TOUCH-1' },
  { slot: 6, active: true, model: 'elite', model_name: 'Harmony Elite', has_screen: true, remote_id: 'ELITE-6' },
  { slot: 2, active: true, model: 'companion', has_screen: false },
  { slot: 3, active: false, model: 'touch', has_screen: true, remote_id: 'OLD' },
];
const choices = handsetIrChoices({ slots });
assert.equal(choices.length, 2);
assert.deepEqual(choices.map(c => c.value), ['handset:1:TOUCH-1', 'handset:6:ELITE-6']);
assert.equal(choices.some(c => c.value === 'unavailable:2'), false, 'Companion remotes without IR are omitted');
assert.deepEqual(frontendHandsetIrChoices({ slots }), choices);
assert.equal(handsetIrTarget('handset:6:ELITE-6', choices).irRemoteSlot, 6);
assert.throws(() => handsetIrTarget('handset:1:REPLACED', choices));
assert.throws(() => handsetIrTarget('unavailable:2', choices));
assert.equal(handsetIrValue({ touchLocalIr: true }), 'IR');
globalThis.fetch = async (url, opts = {}) => {
  calls.push({ url: String(url), body: Object.fromEntries(new URLSearchParams(opts.body)) });
  return new Response(JSON.stringify(String(url).includes('/api/inventory') ? {
    devices: [{ id: '5', type: 'IR', touchLocalIr: true, irRemoteSlot: 1, irRemoteId: 'TOUCH-1' }, { id: '1', type: 'IR' }]
  } : String(url).includes('/api/rf/status') ? { slots } : { ok: true, deviceId: '6' }), { status: 200 });
};
const app = Object.create(HarmonyAppDevicesStudio.prototype);
app.client = new HarmonyClient();
app.inventory = await app.client.getInventory();
app.installedPlugins = [];
app.refreshData = async () => {};
app.renderIrView = () => {};
assert.equal(app.inventory.devices[0].touchLocalIr, true);
assert.equal(app.inventory.devices[1].touchLocalIr, false);

function field(id, value = '') {
  const el = document.createElement('input');
  el.setAttribute('id', id); el.value = value; body.appendChild(el); return el;
}
const status = field('curDevTouchIrStatus');
const select = field('curDevTouchIrSelect', 'IR');
const blasterBox = field('curDevBlasterBox');
const blasterLabel = field('curDevBlasterLabel');
const blasterSelect = field('curDevPortSelect');
const handsetIrDisplay = field('curDevHandsetIrValue');
const dev = app.inventory.devices[0];
await app.saveTouchIrChoice(dev, select);
assert.equal(dev.touchLocalIr, false);
assert.equal(calls.at(-1).body.touchLocalIr, 'false');
assert.equal(calls.at(-1).body.deviceId, '5');
select.value = 'handset:1:TOUCH-1';
await app.saveTouchIrChoice(dev, select);
assert.equal(dev.touchLocalIr, true);
assert.equal(calls.at(-1).body.touchLocalIr, 'true');
assert.equal(calls.at(-1).body.irRemoteSlot, '1');
assert.equal(calls.at(-1).body.irRemoteId, 'TOUCH-1');
assert.equal(blasterBox.dataset.irRoute, 'handset');
assert.equal(blasterSelect.style.display, 'none');
assert.equal(blasterSelect.disabled, true);
assert.equal(handsetIrDisplay.style.display, 'inline');
assert.match(handsetIrDisplay.textContent, /slot 1/);
assert.match(status.textContent, /USB/);

const client = app.client;
for (const fail of [async () => { throw new Error('offline'); }, async () => ({ ok: false, error: 'rejected' })]) {
  app.client = { saveDeviceDetails: fail };
  select.value = 'IR';
  await app.saveTouchIrChoice(dev, select);
  assert.equal(select.value, 'handset:1:TOUCH-1');
  assert.equal(dev.touchLocalIr, true);
  assert.equal(select.disabled, false);
}
app.client = client;
// Re-pairing slot 1 while the form is open must not save the old selection.
slots[0].remote_id = 'REPLACEMENT';
const before = calls.filter(c => c.url.includes('/ir/device')).length;
select.value = 'handset:1:TOUCH-1';
await app.saveTouchIrChoice(dev, select);
assert.equal(calls.filter(c => c.url.includes('/ir/device')).length, before);
assert.match(status.textContent, /available handset/);
select.value = 'IR';
await app.saveTouchIrChoice(dev, select);
assert.equal(blasterBox.dataset.irRoute, 'hub');
assert.equal(blasterSelect.style.display, '');
assert.equal(blasterSelect.disabled, false);
assert.equal(handsetIrDisplay.style.display, 'none');
assert.equal(blasterLabel.getAttribute('data-i18n'), 'blaster_assignment');
field('newDeviceType', 'handset:6:ELITE-6');
field('newDeviceName', 'Test TV');
field('newDeviceManufacturer', 'Samsung');
field('newDeviceModel', 'UE50MU6100');
await app.submitNewDeviceProfile();
const created = calls.find(c => c.url.includes('/ir/new-device'));
assert.ok(created);
assert.equal(created.body.type, 'IR');
assert.equal(created.body.touchLocalIr, 'true');
assert.equal(created.body.irRemoteSlot, '6');
assert.equal(created.body.irRemoteId, 'ELITE-6');
console.log('PASS: handset slots, identity binding, enable/disable, failed saves and creation');
