import { describe, expect, it } from 'vitest';
import { mockHubHttp } from '../../test/mock-hub-http';
import { mqttTestPulseFixture } from '../../test/fixtures/mqttStatus';
import { HubError } from './http';
import { getMqttStatus, requestRediscovery, saveMqtt, testMqttPulse } from './mqtt';

describe('MQTT requests', () => {
  it('reads and saves the broker settings (docs/API.md 8.1)', async () => {
    const http = mockHubHttp(
      async () => ({}),
      async () => ({}),
    );
    await getMqttStatus(http);
    await saveMqtt(http, { host: 'broker.lan', password: 's3cret' });
    expect(http.get.mock.calls).toEqual([['/api/mqtt-status']]);
    expect(http.post.mock.calls).toEqual([
      ['/api/mqtt-save', { host: 'broker.lan', password: 's3cret' }],
    ]);
  });

  it('asks for rediscovery on the sync topic, which the Hub subscribes to', async () => {
    const http = mockHubHttp(
      async () => ({}),
      async () => ({ ok: true }),
    );
    await requestRediscovery(http, 'home/harmony');
    expect(http.post).toHaveBeenCalledWith('/api/system-action', {
      action: 'mqtt_publish',
      topic: 'home/harmony/sync',
      payload: 'PRESS',
    });
  });

  it('publishes a test pulse and gives back the topic it went to', async () => {
    const http = mockHubHttp(
      async () => ({}),
      async () => mqttTestPulseFixture,
    );
    const pulse = { deviceId: '3', device: 'Plug', command: 'PowerToggle', pulseMs: 500 };

    await expect(testMqttPulse(http, pulse)).resolves.toBe(mqttTestPulseFixture.topic);
    expect(http.post).toHaveBeenCalledWith('/api/device-mqtt-test', pulse);
  });

  it('fails a pulse the Hub says it did not publish', async () => {
    const http = mockHubHttp(
      async () => ({}),
      async () => ({ ok: false }),
    );
    const pulse = { deviceId: '3', device: 'Plug', command: 'PowerToggle' };
    await expect(testMqttPulse(http, pulse)).rejects.toBeInstanceOf(HubError);
  });
});
