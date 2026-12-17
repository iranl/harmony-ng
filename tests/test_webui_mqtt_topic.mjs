// Legacy web UI: the topic shown for a new MQTT command is the one the Hub publishes on (#637).
// It showed "harmony/button/..." whatever the base topic was, and the device's name in lower case.
// Runs in Node with a stand-in DOM and a stubbed client: no browser, no Hub.
import assert from 'node:assert/strict';
import { installFakeDom, allowJsonImports, makeChecker } from './webui_fake_dom.mjs';

const { body } = installFakeDom();
await allowJsonImports();

const t = makeChecker('Web UI MQTT command topic');
const { mqttCommandTopic } = await import('../android-app/src/app/mqtt_topic.js');
const { HarmonyClient } = await import('../android-app/src/api.js');
const { HarmonyAppDevicesStudio } = await import('../android-app/src/app/app_devices_studio.js');

await t.check('placeholders are filled as hub_mqtt.c does', () => {
  const topic = (mqttTopic, dev = {}) => mqttCommandTopic({ id: '3', name: 'Living Plug', mqttTopic, ...dev }, 'harmony/hub', 'On');
  assert.equal(topic(undefined), 'harmony/hub/button/Living Plug/On');
  assert.equal(topic('{base_topic}/button/living_plug/{command}'), 'harmony/hub/button/living_plug/On');
  assert.equal(topic('{root}/{device_id}/{button}'), 'harmony/hub/Living Plug/On');
  assert.equal(topic('/plug/{command}'), 'harmony/hub/plug/On');
  assert.equal(topic('zigbee/{deviceName}/set'), 'zigbee/Living Plug/set');
  assert.equal(topic('{baseTopic}/x/{command}'), 'harmony/hub/x/On');
  assert.equal(topic('{base}/x'), 'harmony/hub/x');
  // one placeholder of a kind is filled, once: the first in the Hub's list of spellings
  assert.equal(topic('{base_topic}/{device}/{device}/{command}'), 'harmony/hub/Living Plug/{device}/On');
  assert.equal(topic('{base_topic}/{deviceName}/{device}/{command}'), 'harmony/hub/{deviceName}/Living Plug/On');
  // the base goes before a leading "/" only when the template has no base placeholder
  assert.equal(topic('/{base_topic}/x'), '/harmony/hub/x');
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
  let answer;
  app.client = Object.create(HarmonyClient.prototype);
  app.client.request = async path => {
    assert.equal(path, '/api/mqtt-status');
    if (!answer) throw new Error('offline');
    return answer;
  };
  // opening the panel reads the base topic
  const panel = make('div', 'addModeMqtt');
  const opened = async reply => {
    answer = reply;
    app.updateStudioAddPanels({ id: '3', name: 'Plug', type: 'MQTT', mqttTopic: '{base_topic}/button/{device}/{command}' });
    await new Promise(r => setTimeout(r, 0));
    return preview.textContent;
  };
  assert.equal(await opened({ baseTopic: 'home/remote' }), 'home/remote/button/Plug/PowerOn');
  assert.equal(panel.style.display, 'block');
  assert.equal(await opened({ config: { baseTopic: 'saved/topic' } }), 'saved/topic/button/Plug/PowerOn');
  // not read, or an answer without it: the placeholder stays, not the client's default
  assert.equal(await opened(null), '{base_topic}/button/Plug/PowerOn');
  assert.equal(await opened({ baseTopic: 'home/remote' }), 'home/remote/button/Plug/PowerOn');
  assert.equal(await opened({ connected: false, config: {} }), '{base_topic}/button/Plug/PowerOn');
});

t.finish();
