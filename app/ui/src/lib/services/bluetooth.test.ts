import { describe, expect, it } from 'vitest';
import { btStatusFixture } from '../../test/fixtures/btStatus';
import { mockHubHttp } from '../../test/mock-hub-http';
import {
  cancelBtPin,
  connectBtHost,
  disconnectBtHost,
  forgetBtHost,
  getBtStatus,
  linkBtDevice,
  reconnectBtHost,
  sendBtPin,
  startBtPairing,
  stopBtPairing,
} from './bluetooth';

const hub = () =>
  mockHubHttp(
    async () => btStatusFixture,
    async () => ({ ok: true }),
  );

describe('Bluetooth service', () => {
  it('reads the status', async () => {
    const http = hub();
    await expect(getBtStatus(http)).resolves.toBe(btStatusFixture);
    expect(http.get).toHaveBeenCalledWith('/api/bt-status');
  });

  it.each([
    [
      'starts pairing for a device',
      (http: ReturnType<typeof hub>) =>
        startBtPairing(http, {
          name: 'Harmony Keyboard',
          deviceId: '2002',
          profile: 'keyboard',
          pages: ['media'],
        }),
      '/api/bt-pairing',
      {
        enable: true,
        name: 'Harmony Keyboard',
        deviceId: '2002',
        profile: 'keyboard',
        pages: ['media'],
      },
    ],
    ['stops pairing', stopBtPairing, '/api/bt-pairing', { enable: false }],
    [
      'sends a PIN as a string',
      (http: ReturnType<typeof hub>) => sendBtPin(http, '0042'),
      '/api/bt-pairing-pin',
      { pin: '0042' },
    ],
    ['cancels a PIN', cancelBtPin, '/api/bt-pairing-pin', { cancel: true }],
    [
      'connects a host',
      (http: ReturnType<typeof hub>) => connectBtHost(http, 'AA:BB:CC:DD:EE:01'),
      '/api/bt-connect',
      { bdaddr: 'AA:BB:CC:DD:EE:01' },
    ],
    [
      'connects a host with new pages',
      (http: ReturnType<typeof hub>) => connectBtHost(http, 'AA:BB:CC:DD:EE:01', ['keyboard']),
      '/api/bt-connect',
      { bdaddr: 'AA:BB:CC:DD:EE:01', pages: ['keyboard'] },
    ],
    [
      'disconnects one host',
      (http: ReturnType<typeof hub>) => disconnectBtHost(http, 'AA:BB:CC:DD:EE:01'),
      '/api/bt-disconnect',
      { bdaddr: 'AA:BB:CC:DD:EE:01' },
    ],
    [
      'disconnects every host',
      (http: ReturnType<typeof hub>) => disconnectBtHost(http),
      '/api/bt-disconnect',
      {},
    ],
    [
      'links a device to a host',
      (http: ReturnType<typeof hub>) => linkBtDevice(http, '2002', 'AA:BB:CC:DD:EE:01'),
      '/api/bt-link-device',
      { deviceId: '2002', bdaddr: 'AA:BB:CC:DD:EE:01' },
    ],
    [
      'forgets a host',
      (http: ReturnType<typeof hub>) => forgetBtHost(http, 'AA:BB:CC:DD:EE:01'),
      '/api/bt-forget-host',
      { addr: 'AA:BB:CC:DD:EE:01' },
    ],
    [
      'reconnects a host after a wait',
      (http: ReturnType<typeof hub>) =>
        reconnectBtHost(http, 'AA:BB:CC:DD:EE:01', { duration: 60, delay: 2 }),
      '/api/bt/reconnect',
      { target: 'AA:BB:CC:DD:EE:01', duration: 60, delay: 2 },
    ],
  ])('%s', async (_name, call, path, body) => {
    const http = hub();
    await call(http);
    expect(http.post).toHaveBeenCalledWith(path, body);
  });
});
