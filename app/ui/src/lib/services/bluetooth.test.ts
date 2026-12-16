import { readFileSync } from 'node:fs';
import { resolve } from 'node:path';
import { afterEach, describe, expect, it, vi } from 'vitest';
import { btAckFixture, btRefusedFixture, btSocket } from '../../test/fixtures/btAck';
import { btStatusFixture } from '../../test/fixtures/btStatus';
import { mockHubHttp } from '../../test/mock-hub-http';
import {
  btHostState,
  btHostKeys,
  btTextRefused,
  btHostTakesMouse,
  BtRefusedError,
  btReportUnsent,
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
  btTypedAt,
  startBtPairing,
  stopBtPairing,
  untypeableChars,
} from './bluetooth';
import { HubWsError } from './wsRequests';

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

describe('btTypedAt', () => {
  afterEach(() => {
    vi.useRealTimers();
  });

  it('counts the texts the Hub took on a socket, each after the one before', async () => {
    vi.useFakeTimers({ now: 1000 });
    const ws = btSocket();
    expect(btTypedAt(ws)).toBe(0);

    await sendBtText(ws, 'hello');
    // 30 ms a character, from now.
    expect(btTypedAt(ws)).toBe(1000 + 5 * 30);
    vi.advanceTimersByTime(50);
    await sendBtText(ws, 'ab');
    // Queued behind the first text, not from now.
    expect(btTypedAt(ws)).toBe(1000 + 7 * 30);
    // Another socket is another Hub.
    expect(btTypedAt(btSocket())).toBe(0);
  });

  it('counts a text from the moment it goes, before the Hub answers', async () => {
    vi.useFakeTimers({ now: 1000 });
    let answer: () => void = () => undefined;
    const ws = btSocket(
      (action) => new Promise((resolve) => (answer = () => resolve(btAckFixture(action)))),
    );

    const sent = sendBtText(ws, 'hello');
    expect(btTypedAt(ws)).toBe(1000 + 5 * 30);
    answer();
    await sent;
    expect(btTypedAt(ws)).toBe(1000 + 5 * 30);
  });

  it('keeps the time of a text that may have gone out', async () => {
    vi.useFakeTimers({ now: 1000 });
    const ws = btSocket(() => Promise.reject(new HubWsError('timeout', 'timeout')));

    await expect(sendBtText(ws, 'hello')).rejects.toBeInstanceOf(HubWsError);
    expect(btTypedAt(ws)).toBe(1000 + 5 * 30);
  });

  it('counts no text the Hub refused', async () => {
    const ws = btSocket(async (action) => btRefusedFixture(action));

    await expect(sendBtText(ws, 'hello')).rejects.toBeInstanceOf(BtRefusedError);
    expect(btTypedAt(ws)).toBe(0);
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

describe('the target host', () => {
  const tv = 'AA:BB:CC:DD:EE:01';
  const player = 'aa:bb:cc:dd:ee:ff';

  it('says whether the host is connected, its address in any case', () => {
    expect(btHostState(null, tv)).toBe('unknown');
    expect(btHostState({ ...btStatusFixture, running: false }, tv)).toBe('stopped');
    expect(btHostState(btStatusFixture, tv)).toBe('disconnected');
    expect(btHostState(btStatusFixture, player)).toBe('connected');
    expect(btHostState(btStatusFixture, '11:11:11:11:11:11')).toBe('disconnected');
  });

  it('reads the default host, the status’s `host`, when the device has no link', () => {
    // `target` is the Bluetooth LE remote: never a host.
    expect(btHostState(btStatusFixture, undefined)).toBe('connected');
    expect(btHostTakesMouse(btStatusFixture, undefined)).toBe(false);
    expect(btHostState({ ...btStatusFixture, host: null }, undefined)).toBe('disconnected');
  });

  it('takes the default host’s state from `host`, though its entry of `hosts` says otherwise', () => {
    // The host chosen was forgotten: `host` names another host, connected in `hosts`.
    const forgotten = { ...btStatusFixture, host: { ...btStatusFixture.host, connected: false } };
    expect(btHostState(forgotten, undefined)).toBe('disconnected');
    // No host chosen yet: any connected host takes the keys, `host` names one that dropped.
    const anyHost = {
      ...btStatusFixture,
      host: { connected: true, addr: tv.toUpperCase(), name: 'Television', pairing: false },
    };
    expect(btHostState(anyHost, undefined)).toBe('connected');
    expect(btHostKeys(anyHost, undefined)).toBe('media');
    // The profile comes from the entry too.
    const ps3 = anyHost.hosts.map((each) => ({ ...each, profile: 'ps3', pages: [] }));
    expect(btHostKeys({ ...anyHost, hosts: ps3 }, undefined)).toBe('ps3');
  });

  it('reads a default host missing from `hosts` from `host` alone', () => {
    const unlisted = {
      ...btStatusFixture,
      host: { connected: true, addr: '11:11:11:11:11:11', name: 'New', pairing: false },
    };
    expect(btHostState(unlisted, undefined)).toBe('connected');
    expect(btHostTakesMouse(unlisted, undefined)).toBe(true);
  });

  it('says which keys the host takes: all, the media ones, or a PS3’s BD Remote ones', () => {
    expect(btHostKeys(btStatusFixture, player)).toBe('keyboard');
    expect(btHostKeys(btStatusFixture, tv)).toBe('media');
    const ps3 = btStatusFixture.hosts.map((each) => ({ ...each, profile: 'ps3', pages: [] }));
    expect(btHostKeys({ ...btStatusFixture, hosts: ps3 }, player)).toBe('ps3');
    expect(btHostKeys(null, player)).toBe('keyboard');
  });

  it('refuses a text a host would not type whole: any for a media host, all but digits for a PS3', () => {
    expect(btTextRefused(btStatusFixture, player, 'hello')).toBeNull();
    expect(btTextRefused(btStatusFixture, tv, '1234')).toBe('no_keyboard');
    const ps3 = btStatusFixture.hosts.map((each) => ({ ...each, profile: 'ps3', pages: [] }));
    const status = { ...btStatusFixture, hosts: ps3 };
    expect(btTextRefused(status, player, '1234\n')).toBeNull();
    expect(btTextRefused(status, player, '12a')).toBe('ps3');
  });

  it('says whether the host takes mouse reports, yes when the Hub does not say', () => {
    expect(btHostTakesMouse(btStatusFixture, player)).toBe(false);
    expect(btHostTakesMouse(null, player)).toBe(true);
    const withMouse = btStatusFixture.hosts.map((each) => ({ ...each, pages: ['mouse'] }));
    expect(btHostTakesMouse({ ...btStatusFixture, hosts: withMouse }, player)).toBe(true);
  });
});

describe('btReportUnsent', () => {
  it('is sure for a refusal or a frame that never left, not for a timeout or a closed socket', () => {
    expect(btReportUnsent(new BtRefusedError(503, 'stopped'))).toBe(true);
    expect(btReportUnsent(new HubWsError('not-open', ''))).toBe(true);
    expect(btReportUnsent(new HubWsError('send', ''))).toBe(true);
    expect(btReportUnsent(new HubWsError('timeout', ''))).toBe(false);
    expect(btReportUnsent(new HubWsError('closed', ''))).toBe(false);
    expect(btReportUnsent(new Error('?'))).toBe(false);
  });
});

/** The bytes `text_char_key` has a key for (payload/source/hub_btstack/bt_hid.c). */
function hubTextChars(): Set<string> {
  const source = readFileSync(
    resolve(process.cwd(), '../../payload/source/hub_btstack/bt_hid.c'),
    'utf8',
  );
  const start = source.indexOf('static bool text_char_key(');
  const body = source.slice(start, source.indexOf('\n}', start));
  const escapes: Record<string, string> = { n: '\n', r: '\r', t: '\t', '\\': '\\', "'": "'" };
  const char = (literal: string) => (literal.startsWith('\\') ? escapes[literal[1]] : literal);
  const chars = new Set<string>();
  for (const [, from, to] of body.matchAll(/c >= '(.)' && c <= '(.)'/g)) {
    for (let code = from.charCodeAt(0); code <= to.charCodeAt(0); code++) {
      chars.add(String.fromCharCode(code));
    }
  }
  for (const [, literal] of body.matchAll(/c == '(\\?.)'/g)) chars.add(char(literal));
  return chars;
}

describe('untypeableChars', () => {
  it('lets through exactly the characters hub_btstack types', () => {
    const typed = hubTextChars();
    expect(typed.size).toBeGreaterThan(80);
    for (let code = 0; code < 256; code++) {
      const char = String.fromCharCode(code);
      expect(untypeableChars(char).length === 0, JSON.stringify(char)).toBe(typed.has(char));
    }
  });

  it('names each skipped character once, in order', () => {
    expect(untypeableChars('café (à emporter)')).toEqual(['é', '(', 'à', ')']);
    expect(untypeableChars('hello, world!')).toEqual([]);
  });
});
