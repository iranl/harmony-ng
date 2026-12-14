import { describe, expect, it } from 'vitest';
import { mockHubHttp } from '../../test/mock-hub-http';
import { getMqttStatus, requestRediscovery, saveMqtt } from './mqtt';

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
});
