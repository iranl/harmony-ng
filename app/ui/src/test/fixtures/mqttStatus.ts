import type { MqttStatusEvent } from '../../lib/services/types';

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
  v2: true,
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
