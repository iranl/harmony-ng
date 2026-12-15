import { describe, expect, it } from 'vitest';
import { btRefusedFixture, btSocket } from '../../test/fixtures/btAck';
import { btStatusFixture } from '../../test/fixtures/btStatus';
import { mockHubHttp } from '../../test/mock-hub-http';
import {
  BtRefusedError,
  type BtSocket,
  cancelBtPin,
  connectBtHost,
  disconnectBtHost,
  forgetBtHost,
  getBtStatus,
  linkBtDevice,
  reconnectBtHost,
  releaseAllBtKeys,
  saveBtMacro,
  sendBtKey,
  sendBtMouse,
  sendBtPin,
  sendBtText,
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

describe('Bluetooth keys, text and mouse', () => {
  const host = 'AA:BB:CC:DD:EE:01';

  it.each([
    [
      'taps a key on the default host',
      (ws: BtSocket) => sendBtKey(ws, 'enter'),
      'bt_key',
      { key: 'enter', keyAction: 'tap' },
    ],
    [
      'holds a key down on a host',
      (ws: BtSocket) => sendBtKey(ws, 'ctrl+a', 'down', host),
      'bt_key',
      { key: 'ctrl+a', keyAction: 'down', target: host },
    ],
    [
      'lets every key go',
      (ws: BtSocket) => releaseAllBtKeys(ws, host),
      'bt_key',
      { key: 'release_all', keyAction: 'tap', target: host },
    ],
    [
      'types a text',
      (ws: BtSocket) => sendBtText(ws, 'hello', host),
      'bt_text',
      { text: 'hello', target: host },
    ],
    [
      'moves the mouse and scrolls',
      (ws: BtSocket) => sendBtMouse(ws, { dx: 10, dy: -5, wheel: 1 }),
      'bt_mouse',
      { dx: 10, dy: -5, buttons: 0, wheel: 1 },
    ],
    [
      'clicks a mouse button, the field named as the socket names it',
      (ws: BtSocket) => sendBtMouse(ws, { click: 'middle' }, host),
      'bt_mouse',
      { mouseAction: 'click', button: 'middle', target: host },
    ],
  ])('%s', async (_name, call, action, payload) => {
    const ws = btSocket();
    await call(ws);
    expect(ws.sendAction).toHaveBeenCalledWith(action, payload);
  });

  it("rejects with the Hub's reason when it refuses", async () => {
    const ws = btSocket(async (action) => btRefusedFixture(action));

    const sent = sendBtKey(ws, 'enter');

    await expect(sent).rejects.toBeInstanceOf(BtRefusedError);
    await expect(sent).rejects.toMatchObject({ code: 503, message: 'Bluetooth stack not running' });
  });

  it('rejects as the socket does when it is not open', async () => {
    const closed = new Error('Hub WebSocket is not open');
    const ws = btSocket(async () => Promise.reject(closed));

    await expect(sendBtText(ws, 'hello')).rejects.toBe(closed);
  });
});

describe('saveBtMacro', () => {
  it('stores the script as a command of the device', async () => {
    const http = hub();
    await saveBtMacro(http, '2002', 'Search', 'KEY ctrl+f\nTEXT news');
    expect(http.post).toHaveBeenCalledWith('/bt/command', {
      deviceId: '2002',
      name: 'Search',
      script: 'KEY ctrl+f\nTEXT news',
    });
  });

  it('rejects when the Hub stored nothing (no such device)', async () => {
    const http = mockHubHttp(
      async () => ({}),
      async () => ({ ok: false }),
    );
    await expect(saveBtMacro(http, '404', 'Search', 'KEY enter')).rejects.toThrow(
      'The Hub did not store the macro',
    );
  });
});
