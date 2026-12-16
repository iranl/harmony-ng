import type { MqttStatusEvent, MqttStatusResponse } from '../../lib/services/types';

/** `mqtt_status`, docs/API.md 10.13a. */
export const mqttStatusFixture = {
  type: 'mqtt_status',
  seq: 23,
  ts: 1762387200,
  enabled: true,
  connected: true,
  broker: '192.0.2.50',
  port: 1883,
  baseTopic: 'harmony/hub',
  haDiscovery: true,
} satisfies MqttStatusEvent;

export const mqttStatusDisabledFixture = {
  type: 'mqtt_status',
  seq: 24,
  ts: 1762387210,
  enabled: false,
  connected: false,
  broker: '',
  port: 1883,
  baseTopic: 'harmony/hub',
  haDiscovery: false,
} satisfies MqttStatusEvent;

/** `GET /api/mqtt-status`, docs/API.md 8.1: the stored settings without the password. */
export const mqttStatusResponseFixture = {
  ok: true,
  enabled: true,
  connected: true,
  broker: '192.0.2.50',
  port: 1883,
  baseTopic: 'harmony/hub',
  haDiscovery: true,
  v2: true,
  defaultClientId: 'harmony_hub_00000000001',
  config: {
    enabled: true,
    host: '192.0.2.50',
    port: 1883,
    username: 'hub',
    baseTopic: 'harmony/hub',
    clientId: 'harmony_hub_00000000001',
    discoveryPrefix: 'homeassistant',
    haDiscovery: true,
    has_password: true,
  },
} satisfies MqttStatusResponse;

/** `POST /api/device-mqtt-test`, docs/API.md 3.8. */
export const mqttTestPulseFixture = {
  ok: true,
  pulseMs: 1000,
  topic: 'harmony/hub/button/Plug/PowerToggle',
  message: 'MQTT test publish sent',
};
