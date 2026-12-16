// Legacy web UI: the topic shown for a new MQTT command is the one the Hub publishes on (#637).
// It showed "harmony/button/..." whatever the base topic was, and the device's name in lower case.
// Runs in Node with a stand-in DOM and a stubbed client: no browser, no Hub.
import assert from 'node:assert/strict';
import { installFakeDom, allowJsonImports, makeChecker } from './webui_fake_dom.mjs';

const { body } = installFakeDom();
await allowJsonImports();

const t = makeChecker('Web UI MQTT command topic');
const { mqttCommandTopic } = await import('../android-app/src/app/mqtt_topic.js');
const { HarmonyAppDevicesStudio } = await import('../android-app/src/app/app_devices_studio.js');

await t.check('placeholders are filled as hub_mqtt.c does', () => {
  const topic = (mqttTopic, dev = {}) => mqttCommandTopic({ id: '3', name: 'Living Plug', mqttTopic, ...dev }, 'harmony/hub', 'On');
  assert.equal(topic(undefined), 'harmony/hub/button/Living Plug/On');
  assert.equal(topic('{base_topic}/button/living_plug/{command}'), 'harmony/hub/button/living_plug/On');
  assert.equal(topic('{root}/{device_id}/{button}'), 'harmony/hub/Living Plug/On');
  assert.equal(topic('/plug/{command}'), 'harmony/hub/plug/On');
  assert.equal(topic('zigbee/{deviceName}/set'), 'zigbee/Living Plug/set');
  assert.equal(topic(undefined, { name: '' }), 'harmony/hub/button/3/On');
  assert.equal(topic(undefined, { name: 'A $& B' }), 'harmony/hub/button/A $& B/On');
});

await t.check("the preview uses the Hub's base topic", async () => {
  const make = (tag, id) => { const e = document.createElement(tag); e.id = id; body.appendChild(e); return e; };
  const preview = make('div', 'mqttCmdTopicPreview');
  make('input', 'mqttNewCmdName').value = 'PowerOn';
  make('input', 'manageDeviceSelect').value = '3';
  const app = Object.create(HarmonyAppDevicesStudio.prototype);
  app.inventory = { devices: [{ id: '3', name: 'Plug' }] };
  app.client = { getMqttStatus: async () => ({ baseTopic: 'home/remote' }) };
  app.updateMqttTopicPreview(app.inventory.devices[0]);
  assert.equal(preview.textContent, '{base_topic}/button/Plug/PowerOn');
  await app.refreshMqttTopicPreview();
  assert.equal(preview.textContent, 'home/remote/button/Plug/PowerOn');
  app.client = { getMqttStatus: async () => { throw new Error('offline'); } };
  await app.refreshMqttTopicPreview();
  assert.equal(preview.textContent, '{base_topic}/button/Plug/PowerOn');
});

t.finish();
