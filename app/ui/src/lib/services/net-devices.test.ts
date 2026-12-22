import { describe, expect, it } from 'vitest';
import { mockHubHttp } from '../../test/mock-hub-http';
import { forgetNetPin, saveNetConnection, testNet } from './net-devices';

const answering = (reply: unknown) =>
  mockHubHttp(
    async () => ({}),
    async () => reply,
  );

describe('HTTP and TCP devices', () => {
  it('saves a connection as the device’s fields, or in a combined device’s object', async () => {
    const http = answering({ ok: true });
    await saveNetConnection(http, '50', { netHost: 'tv.lan', netPort: 8080 });
    await saveNetConnection(http, '12', { netHost: 'avr.lan', netPort: 23 }, 'tcp');
    expect(http.post.mock.calls).toEqual([
      ['/api/device-save', { deviceId: '50', netHost: 'tv.lan', netPort: 8080 }],
      ['/api/device-save', { deviceId: '12', tcp: { netHost: 'avr.lan', netPort: 23 } }],
    ]);
  });

  it('runs a test long enough for the Hub, and gives back a failed run as it is', async () => {
    // docs/API.md 3.9: a failed run answers 200 with ok false.
    const failed = { ok: false, error: 'connect: timed out' };
    const http = answering(failed);
    await expect(testNet(http, '50', { command: 'Power' })).resolves.toEqual(failed);
    await testNet(http, '12', { transport: 'http' });
    expect(http.post.mock.calls).toEqual([
      ['/api/device-net-test', { id: '50', command: 'Power' }, { timeoutMs: 65000 }],
      ['/api/device-net-test', { id: '12', transport: 'http' }, { timeoutMs: 65000 }],
    ]);
  });

  it('forgets a pinned key and says whether there was one', async () => {
    await expect(forgetNetPin(answering({ ok: true, removed: true }), '50')).resolves.toBe(true);
    const http = answering({ ok: true, removed: false });
    await expect(forgetNetPin(http, '12', 'http')).resolves.toBe(false);
    expect(http.post).toHaveBeenCalledWith('/api/device-net-pin-forget', {
      id: '12',
      transport: 'http',
    });
  });
});
