import { afterEach, describe, expect, it, vi } from 'vitest';
import { FakeWebSocket } from '../../test/fixtures/fakeWebSocket';
import { activityProgressFixture } from '../../test/fixtures/activityProgress';
import {
  activityStateFixture,
  activityStateRunningFixture,
} from '../../test/fixtures/activityState';
import { btStatusFixture, btStatusStoppedFixture } from '../../test/fixtures/btStatus';
import { buttonFixture } from '../../test/fixtures/button';
import {
  configChangedFixture,
  configChangedMultipleFixture,
} from '../../test/fixtures/configChanged';
import { deviceStateEventFixture } from '../../test/fixtures/deviceState';
import {
  haBridgeConnectedFixture,
  haBridgeEmptyFixture,
  haBridgeLeftFixture,
} from '../../test/fixtures/haBridge';
import { irCaptureFixture, irReceivedFixture } from '../../test/fixtures/ir';
import { mqttStatusDisabledFixture, mqttStatusFixture } from '../../test/fixtures/mqttStatus';
import { rfStatusFixture, rfStatusStoppedFixture } from '../../test/fixtures/rfStatus';
import { sleepTimerStartedFixture } from '../../test/fixtures/sleepTimer';
import { snapshotFixture } from '../../test/fixtures/snapshot';
import { updateStateRunningFixture } from '../../test/fixtures/updateState';
import { HubError, HubHttpClient } from './http';
import { HubStore, getHub, type HubStoreHttp, type HubStoreOptions } from './hub.svelte';
import { CONFIG_FILE_NAMES } from './types';

interface Harness {
  store: HubStore;
  checkHealth: ReturnType<typeof vi.fn>;
  get: ReturnType<typeof vi.fn>;
}

const stores: HubStore[] = [];

function createStore(overrides: Partial<HubStoreOptions> = {}, health = true): Harness {
  FakeWebSocket.reset();
  const checkHealth = vi.fn(async () => health);
  const get = vi.fn(async (): Promise<unknown> => ({
    activity: '-1',
    state: 0,
    busy: false,
    sending: false,
    queued: null,
  }));
  const http = { baseUrl: '', checkHealth, get } as unknown as HubStoreHttp;

  const store = new HubStore({
    http,
    webSocketUrl: 'ws://hub.example:8089/ws',
    socketFactory: (url) => new FakeWebSocket(url),
    visibility: null,
    connectingGraceMs: 2000,
    reconnect: { initialDelayMs: 10, maxDelayMs: 100, factor: 2, jitter: 0 },
    ...overrides,
  });
  stores.push(store);
  return { store, checkHealth, get };
}

afterEach(() => {
  for (const store of stores) store.dispose();
  stores.length = 0;
  FakeWebSocket.reset();
  vi.unstubAllGlobals();
  vi.useRealTimers();
});

describe('HubStore', () => {
  it('polls a start the Hub took over REST while its socket is down', async () => {
    vi.useFakeTimers();
    const { store, get } = createStore({
      pollIntervalMs: 1000,
      reconnect: { initialDelayMs: 60000, maxDelayMs: 60000, factor: 2, jitter: 0 },
    });
    store.start();
    FakeWebSocket.instances[0].fail();
    get.mockResolvedValue({ activity: '1001', state: 1, busy: true, sending: true, queued: null });

    store.expectTransition();
    await vi.advanceTimersByTimeAsync(1000);

    expect(get).toHaveBeenCalledWith('/api/activity', { timeoutMs: 3000 });
    expect(store.activityState).toMatchObject({ activity: '1001', state: 1 });
  });

  it('shows the amber connecting state only after 2 s', async () => {
    vi.useFakeTimers();
    const { store } = createStore();

    store.start();

    expect(store.connection).toBe('connecting');
    expect(store.connectingVisible).toBe(false);
    expect(store.isConnected).toBe(false);
    expect(FakeWebSocket.instances).toHaveLength(1);

    await vi.advanceTimersByTimeAsync(1999);
    expect(store.connectingVisible).toBe(false);

    await vi.advanceTimersByTimeAsync(1);
    expect(store.connectingVisible).toBe(true);

    FakeWebSocket.instances[0].open();

    expect(store.connection).toBe('connected');
    expect(store.isConnected).toBe(true);
    expect(store.connectingVisible).toBe(false);
  });

  it('applies the snapshot and exposes the current activity', () => {
    const { store } = createStore();
    store.start();
    const socket = FakeWebSocket.instances[0];
    socket.open();

    socket.message(snapshotFixture);

    expect(store.snapshot).toEqual(snapshotFixture);
    expect(store.activityState).toEqual(snapshotFixture.activity_state);
    expect(store.btStatus).toEqual(snapshotFixture.bt_status);
    expect(store.rfStatus).toEqual(snapshotFixture.rf_status);
    expect(store.mqttStatus).toEqual(snapshotFixture.mqtt_status);
    expect(store.haBridge).toEqual({ type: 'ha_bridge', ...snapshotFixture.ha_bridge });
    expect(Object.values(store.deviceStates)).toEqual(snapshotFixture.device_state);
    expect(store.irCapture).toMatchObject({ type: 'ir_capture', ir_capture: false });
    expect(store.sleepTimer).toMatchObject({
      type: 'sleep_timer',
      active: true,
      activity: '1',
      minutes: 30,
    });
    expect(store.lastSeq).toBe(42);
    expect(store.currentActivityId).toBe('1001');
    expect(store.isTransitioning).toBe(true);
  });

  it('routes every pushed event into its own store field', () => {
    const { store } = createStore();
    store.start();
    const socket = FakeWebSocket.instances[0];
    socket.open();
    socket.message(snapshotFixture);

    socket.message({ ...configChangedFixture, seq: 43 });
    expect(store.configChanged?.files).toEqual(['devices']);

    socket.message({ ...btStatusStoppedFixture, seq: 44 });
    expect(store.btStatus?.running).toBe(false);
    expect(store.btStatus).toEqual({ ...btStatusStoppedFixture, seq: 44 });

    socket.message({ ...rfStatusStoppedFixture, seq: 45 });
    expect(store.rfStatus?.running).toBe(false);

    socket.message({ ...mqttStatusDisabledFixture, seq: 46 });
    expect(store.mqttStatus?.enabled).toBe(false);

    socket.message({ ...haBridgeLeftFixture, seq: 47 });
    expect(store.haBridge).toEqual({ ...haBridgeLeftFixture, seq: 47 });

    socket.message({ ...irReceivedFixture, seq: 48 });
    expect(store.irReceived?.timings).toEqual(irReceivedFixture.timings);

    socket.message({ ...irCaptureFixture, seq: 49 });
    expect(store.irCapture?.ir_capture).toBe(true);

    socket.message({ ...activityProgressFixture, seq: 50 });
    expect(store.activityProgress?.currentStep).toBe(2);

    socket.message({ ...activityStateRunningFixture, seq: 51 });
    expect(store.activityState?.state).toBe(2);
    expect(store.currentActivityId).toBe('1001');
    expect(store.isTransitioning).toBe(false);
    // The new state invalidates the previous step progress (legacy client behaviour).
    expect(store.activityProgress).toBeNull();
  });

  it('keeps the last state of each type when another type arrives', () => {
    const { store } = createStore();
    store.start();
    const socket = FakeWebSocket.instances[0];
    socket.open();
    socket.message(snapshotFixture);

    socket.message({ ...configChangedMultipleFixture, seq: 43 });
    socket.message({ ...btStatusFixture, seq: 44 });
    socket.message({ ...rfStatusFixture, seq: 45 });
    socket.message({ ...mqttStatusFixture, seq: 46 });
    socket.message({ ...haBridgeEmptyFixture, seq: 47 });
    socket.message({ ...activityStateFixture, seq: 48 });

    expect(store.configChanged?.files).toEqual(['activities', 'settings', 'remote_map']);
    expect(store.btStatus?.connected).toBe(true);
    expect(store.rfStatus?.paired).toBe(true);
    expect(store.mqttStatus?.connected).toBe(true);
    expect(store.haBridge?.instance).toBeNull();
    expect(store.activityState?.state).toBe(1);
  });

  it('counts the config_changed events that named each file', () => {
    const { store } = createStore();
    store.start();
    const socket = FakeWebSocket.instances[0];
    socket.open();
    socket.message(snapshotFixture);

    socket.message({ ...configChangedFixture, seq: 43 });
    socket.message({ ...configChangedFixture, seq: 44 });
    socket.message({ ...configChangedMultipleFixture, seq: 45 });

    // The last event names no devices, yet the count still says devices changed twice.
    expect(store.configRevisions).toEqual({
      devices: 2,
      activities: 1,
      settings: 1,
      remote_map: 1,
    });
  });

  it('falls back to unreachable after repeated failed health probes', async () => {
    vi.useFakeTimers();
    const { store, checkHealth } = createStore({ unreachableAfter: 3 }, false);
    store.start();
    expect(FakeWebSocket.instances).toHaveLength(1);

    FakeWebSocket.instances[0].close();
    await vi.advanceTimersByTimeAsync(10);
    expect(checkHealth).toHaveBeenCalledTimes(1);

    FakeWebSocket.instances[1].close();
    await vi.advanceTimersByTimeAsync(20);
    expect(checkHealth).toHaveBeenCalledTimes(2);
    expect(store.connection).toBe('connecting');

    FakeWebSocket.instances[2].close();
    await vi.advanceTimersByTimeAsync(40);

    expect(checkHealth).toHaveBeenCalledTimes(3);
    expect(store.connection).toBe('unreachable');
    expect(store.connectingVisible).toBe(false);

    store.retry();

    expect(store.connection).toBe('connecting');
    expect(FakeWebSocket.instances.length).toBeGreaterThanOrEqual(5);
  });

  it('ignores automatic retry status changes once unreachable', async () => {
    vi.useFakeTimers();
    const { store } = createStore({ unreachableAfter: 1 }, false);
    store.start();
    FakeWebSocket.instances[0].close();

    await vi.advanceTimersByTimeAsync(10);

    expect(store.connection).toBe('unreachable');

    // The client still tried to open a socket; its "connecting" status must not hide the banner.
    expect(FakeWebSocket.instances.length).toBeGreaterThanOrEqual(2);
    expect(store.connection).toBe('unreachable');

    FakeWebSocket.instances[1].open();

    expect(store.connection).toBe('connected');
  });

  it('notes when the sleep timer arrived, in the snapshot and in an event', () => {
    vi.useFakeTimers();
    const { store } = createStore();
    store.start();
    const socket = FakeWebSocket.instances[0];
    socket.open();
    socket.message(snapshotFixture);
    expect(store.sleepTimerAt).toBe(Date.now());

    vi.advanceTimersByTime(5000);
    expect(store.sleepTimerAt).toBe(Date.now() - 5000);
    socket.message({ ...sleepTimerStartedFixture, seq: 43 });
    expect(store.sleepTimerAt).toBe(Date.now());
  });

  it('routes the button, update_state and sleep_timer events', () => {
    const { store } = createStore();
    store.start();
    const socket = FakeWebSocket.instances[0];
    socket.open();
    socket.message(snapshotFixture);

    socket.message({ ...buttonFixture, seq: 43 });
    socket.message({ ...updateStateRunningFixture, seq: 44 });
    socket.message({ ...sleepTimerStartedFixture, seq: 45 });

    expect(store.lastButton).toMatchObject({ button: 'VolumeUp', action: 'press' });
    expect(store.updateState).toMatchObject({ update_state: 'running', updating: true });
    expect(store.sleepTimer).toMatchObject({ active: true, reason: 'started' });
    expect(store.lastSeq).toBe(45);
  });

  it('does not count a resync on the first snapshot', () => {
    const { store } = createStore();
    store.start();
    const socket = FakeWebSocket.instances[0];
    socket.open();

    socket.message(snapshotFixture);

    expect(store.resyncCount).toBe(0);
    expect(store.staleFiles).toEqual([]);
  });

  it('counts missed events and exposes the config files to refetch', () => {
    const { store } = createStore();
    store.start();
    const socket = FakeWebSocket.instances[0];
    socket.open();
    socket.message(snapshotFixture);

    socket.message({
      ...snapshotFixture,
      seq: 50,
      config: {
        files: { ...snapshotFixture.config.files, devices: 1762388000 },
      },
    });

    expect(store.resyncCount).toBe(1);
    expect(store.staleFiles).toEqual(['devices']);
    expect(store.lastSeq).toBe(50);
  });

  it('keeps earlier stale files across resyncs until a screen refetches them', () => {
    const { store } = createStore();
    store.start();
    const socket = FakeWebSocket.instances[0];
    socket.open();
    const files = { ...snapshotFixture.config.files };
    socket.message(snapshotFixture);

    socket.message({
      ...snapshotFixture,
      seq: 50,
      config: { files: { ...files, devices: 1762388000 } },
    });
    socket.message({
      ...snapshotFixture,
      seq: 55,
      config: { files: { ...files, devices: 1762388000, activities: 1762389000 } },
    });

    expect(store.staleFiles).toEqual(['devices', 'activities']);

    store.markFresh(['devices']);
    expect(store.staleFiles).toEqual(['activities']);

    store.markFresh(['activities']);
    expect(store.staleFiles).toEqual([]);
  });

  it('marks every config file stale after a daemon restart', () => {
    const { store } = createStore();
    store.start();
    const socket = FakeWebSocket.instances[0];
    socket.open();
    socket.message(snapshotFixture);

    socket.message({ ...snapshotFixture, seq: 3 });

    expect(store.resyncCount).toBe(1);
    expect(store.staleFiles).toEqual([...CONFIG_FILE_NAMES]);
    expect(store.lastSeq).toBe(3);
  });
});

describe('getHub', () => {
  it('creates one store for the whole app', () => {
    const store = getHub();
    stores.push(store);
    expect(store).toBe(getHub());
  });

  it('connects again when getHub() is started after dispose', () => {
    vi.stubGlobal('WebSocket', FakeWebSocket);
    FakeWebSocket.reset();

    const first = getHub();
    first.start();
    expect(FakeWebSocket.instances).toHaveLength(1);

    first.dispose();

    const second = getHub();
    expect(second).not.toBe(first);

    second.start();
    expect(FakeWebSocket.instances).toHaveLength(2);
    FakeWebSocket.instances[1].open();
    expect(second.isConnected).toBe(true);

    second.dispose();
  });
});

describe('store review regressions', () => {
  it('passes the HTTP token, checks refused upgrades, stops on 401 and resumes with a new token', async () => {
    vi.useFakeTimers();
    const onUnauthorized = vi.fn();
    const fetch = vi.fn(
      async (url: string) =>
        new Response(
          JSON.stringify(
            url.endsWith('/health') ? { service: 'hub_daemon' } : { error: 'expired' },
          ),
          {
            status: url.endsWith('/health') ? 200 : 401,
            headers: { 'Content-Type': 'application/json' },
          },
        ),
    );
    const http = new HubHttpClient({ token: 'old', fetch, onUnauthorized });
    const { store } = createStore({ http });
    store.start();
    expect(FakeWebSocket.instances[0].url).toContain('?token=old');
    FakeWebSocket.instances[0].fail();
    await vi.advanceTimersByTimeAsync(10);
    expect(onUnauthorized).not.toHaveBeenCalled();
    FakeWebSocket.instances[1].fail();
    await vi.advanceTimersByTimeAsync(20);
    expect(store.connection).toBe('unauthorized');
    expect(onUnauthorized).toHaveBeenCalledTimes(1);
    expect(fetch).toHaveBeenCalledWith(
      '/api/auth/me',
      expect.objectContaining({ headers: expect.any(Headers) }),
    );
    store.retry();
    await vi.advanceTimersByTimeAsync(60000);
    expect(FakeWebSocket.instances).toHaveLength(2);
    expect(vi.getTimerCount()).toBe(0);
    http.setToken('new');
    expect(FakeWebSocket.instances).toHaveLength(3);
    expect(FakeWebSocket.instances[2].url).toContain('?token=new');
    FakeWebSocket.instances[2].open();
    expect(store.connection).toBe('connected');
    await vi.advanceTimersByTimeAsync(0);
    store.dispose();
    http.setToken('later');
    expect(vi.getTimerCount()).toBe(0);
    expect(FakeWebSocket.instances).toHaveLength(3);
  });

  it('replaces stale update, status and progress state with a restart snapshot', () => {
    const { store } = createStore();
    store.start();
    const socket = FakeWebSocket.instances[0];
    socket.open();
    socket.message(snapshotFixture);
    socket.message({ ...updateStateRunningFixture, update_state: 'restarting', seq: 43 });
    socket.message({ ...activityProgressFixture, seq: 44 });
    socket.message({
      ...snapshotFixture,
      seq: 1,
      activity_state: activityStateRunningFixture,
      bt_status: null,
      rf_status: null,
      mqtt_status: null,
      ha_bridge: null,
      sleep_timer: null,
    });
    expect(store.updateState).toMatchObject({ updating: false, update_state: 'idle' });
    expect(store.updateState?.update_target).toBeUndefined();
    expect(store.btStatus).toBeNull();
    expect(store.rfStatus).toBeNull();
    expect(store.mqttStatus).toBeNull();
    expect(store.haBridge).toBeNull();
    expect(store.sleepTimer).toBeNull();
    expect(store.activityProgress).toBeNull();
    socket.message({ ...snapshotFixture, seq: 2, activity_state: null });
    expect(store.activityState).toBeNull();
  });

  it('requests a fresh snapshot after a sequence gap', () => {
    const { store } = createStore();
    store.start();
    const socket = FakeWebSocket.instances[0];
    socket.open();
    socket.message(snapshotFixture);
    socket.message({ ...activityStateRunningFixture, seq: 45 });
    expect(JSON.parse(socket.sent[0])).toMatchObject({ action: 'get_snapshot' });
  });

  it('sends device commands with their timing and resolves with the ack', async () => {
    const { store } = createStore();
    store.start();
    const socket = FakeWebSocket.instances[0];
    socket.open();
    const sent = store.sendCommand({
      deviceId: '3',
      command: ['VolumeUp', 'VolumeDown'],
      num_repeats: 2,
      delay_secs: 0.4,
      hold_secs: 0,
    });
    const frame = JSON.parse(socket.sent[0]) as Record<string, unknown>;
    expect(frame).toMatchObject({
      action: 'send_command',
      deviceId: '3',
      command: ['VolumeUp', 'VolumeDown'],
      num_repeats: 2,
      delay_secs: 0.4,
      hold_secs: 0,
    });
    socket.message({ type: 'ack', action: 'send_command', ok: true, msgId: frame.msgId });
    await expect(sent).resolves.toMatchObject({ ok: true });
  });

  it('does not leave timers or change connection state after disposal', () => {
    vi.useFakeTimers();
    const { store } = createStore();
    store.start();
    FakeWebSocket.instances[0].open();
    store.dispose();
    expect(store.connection).toBe('connected');
    expect(vi.getTimerCount()).toBe(0);
    store.start();
    store.retry();
    expect(vi.getTimerCount()).toBe(0);
  });
});

describe('authentication recovery races', () => {
  it.each([200, 500])(
    'keeps reconnecting when the authenticated route returns %s',
    async (status) => {
      vi.useFakeTimers();
      const http = new HubHttpClient({
        token: 'valid',
        fetch: async (url) =>
          new Response(JSON.stringify(url === '/health' ? { service: 'hub_daemon' } : {}), {
            status: url === '/health' ? 200 : status,
            headers: { 'Content-Type': 'application/json' },
          }),
      });
      const get = vi.spyOn(http, 'get');
      const { store } = createStore({ http });
      store.start();
      FakeWebSocket.instances[0].fail();
      await vi.advanceTimersByTimeAsync(10);
      FakeWebSocket.instances[1].fail();
      await vi.advanceTimersByTimeAsync(20);
      expect(get).toHaveBeenCalledWith('/api/auth/me', { timeoutMs: 3000 });
      expect(store.connection).toBe('connecting');
      expect(FakeWebSocket.instances).toHaveLength(3);
    },
  );

  it('handles an auth hook that clears the expired token', async () => {
    vi.useFakeTimers();
    const http = new HubHttpClient({
      token: 'expired',
      fetch: async (url) =>
        new Response(JSON.stringify(url === '/health' ? { service: 'hub_daemon' } : {}), {
          status: url === '/health' ? 200 : 401,
          headers: { 'Content-Type': 'application/json' },
        }),
    });
    http.setOnUnauthorized(() => http.setToken(null));
    const { store } = createStore({ http });
    store.start();
    FakeWebSocket.instances[0].fail();
    await vi.advanceTimersByTimeAsync(10);
    FakeWebSocket.instances[1].fail();
    await vi.advanceTimersByTimeAsync(20);
    expect(store.connection).toBe('unauthorized');
    http.setToken('replacement');
    expect(FakeWebSocket.instances.at(-1)?.url).toContain('token=replacement');
  });

  it('does not apply a late 401 after disposal', async () => {
    vi.useFakeTimers();
    let answer: (response: Response) => void = () => {};
    const http = new HubHttpClient({
      token: 'expired',
      fetch: async (url) =>
        url === '/health'
          ? new Response(JSON.stringify({ service: 'hub_daemon' }), {
              headers: { 'Content-Type': 'application/json' },
            })
          : new Promise<Response>((resolve) => {
              answer = resolve;
            }),
    });
    const { store } = createStore({ http });
    store.start();
    FakeWebSocket.instances[0].fail();
    await vi.advanceTimersByTimeAsync(10);
    FakeWebSocket.instances[1].fail();
    await vi.advanceTimersByTimeAsync(20);
    store.dispose();
    answer(new Response('{}', { status: 401 }));
    await vi.advanceTimersByTimeAsync(0);
    expect(store.connection).toBe('connecting');
    expect(vi.getTimerCount()).toBe(0);
    expect(FakeWebSocket.instances).toHaveLength(2);
  });

  it('marks config stale even if the recovered snapshot has the latest event sequence', () => {
    const { store } = createStore();
    store.start();
    const socket = FakeWebSocket.instances[0];
    socket.open();
    socket.message(snapshotFixture);
    socket.message({ ...activityStateRunningFixture, seq: 45 });
    const request = JSON.parse(socket.sent[0]) as { msgId: number };
    socket.message({
      ...snapshotFixture,
      seq: 45,
      msgId: request.msgId,
      config: { files: { ...snapshotFixture.config.files, devices: 999 } },
    });
    expect(store.staleFiles).toContain('devices');
  });
});

describe('second review regressions', () => {
  function authenticatedHttp(): HubHttpClient {
    const http: HubHttpClient = new HubHttpClient({
      baseUrl: 'http://hub.example:8089',
      token: 'first',
      fetch: async (url) =>
        new Response(JSON.stringify(url.endsWith('/health') ? { service: 'hub_daemon' } : {}), {
          status: url.endsWith('/health') || http.token ? 200 : 401,
          headers: { 'Content-Type': 'application/json' },
        }),
    });
    return http;
  }

  it('configures the app singleton with its HTTP client and adapters', () => {
    const http = authenticatedHttp();
    const factory = vi.fn((url: string) => new FakeWebSocket(url));
    const store = getHub({ http, socketFactory: factory, visibility: null });
    stores.push(store);
    http.setToken('app-login');
    getHub().start();
    expect(factory).toHaveBeenCalledWith('ws://hub.example:8089/ws?token=app-login');
    expect(getHub()).toBe(store);
    expect(() => getHub({ http })).toThrow('already configured');
    store.dispose();
    const next = getHub({ http, socketFactory: factory, visibility: null });
    stores.push(next);
    expect(next).not.toBe(store);
  });

  it('says unauthorized at once when sign-in is required, until the Hub confirms it', async () => {
    vi.useFakeTimers();
    const http = authenticatedHttp();
    http.setToken(null);
    const { store } = createStore({ http });
    store.start();
    store.requireSignIn();
    expect(store.connection).toBe('unauthorized');

    // The refused socket and the 2 s grace bring neither "connecting" nor its banner.
    FakeWebSocket.instances[0].fail();
    await vi.advanceTimersByTimeAsync(10);
    FakeWebSocket.instances[1].fail();
    await vi.advanceTimersByTimeAsync(2000);
    expect(store.connection).toBe('unauthorized');
    expect(store.connectingVisible).toBe(false);

    // The probe confirmed the refusal: no more attempts.
    const attempts = FakeWebSocket.instances.length;
    await vi.advanceTimersByTimeAsync(60000);
    expect(FakeWebSocket.instances).toHaveLength(attempts);
  });

  it('still turns unreachable while sign-in is required', async () => {
    vi.useFakeTimers();
    const { store } = createStore({}, false);
    store.start();
    store.requireSignIn();
    for (let attempt = 0; attempt < 3; attempt += 1) {
      FakeWebSocket.instances.at(-1)!.fail();
      await vi.advanceTimersByTimeAsync(100);
    }
    expect(store.connection).toBe('unreachable');
  });

  it('closes the old session on logout and reaches unauthorized', async () => {
    vi.useFakeTimers();
    const http = authenticatedHttp();
    const { store } = createStore({ http });
    store.start();
    const old = FakeWebSocket.instances[0];
    old.open();
    old.message(snapshotFixture);
    http.setToken(null);
    expect(old.close).toHaveBeenCalledTimes(1);
    expect(store.connection).toBe('connecting');
    expect(FakeWebSocket.instances[1].url).not.toContain('token=');
    old.message({ ...activityStateRunningFixture, seq: 100 });
    expect(store.lastSeq).toBe(snapshotFixture.seq);
    FakeWebSocket.instances[1].fail();
    await vi.advanceTimersByTimeAsync(10);
    FakeWebSocket.instances[2].fail();
    await vi.advanceTimersByTimeAsync(20);
    expect(store.connection).toBe('unauthorized');
    const attempts = FakeWebSocket.instances.length;
    await vi.advanceTimersByTimeAsync(60000);
    expect(FakeWebSocket.instances).toHaveLength(attempts);
  });

  it('replaces the authenticated socket immediately on an account switch', () => {
    const http = authenticatedHttp();
    const { store } = createStore({ http });
    store.start();
    const first = FakeWebSocket.instances[0];
    first.open();
    http.setToken('second');
    expect(first.close).toHaveBeenCalledTimes(1);
    expect(FakeWebSocket.instances[1].url).toContain('token=second');
    expect(store.isConnected).toBe(false);
    FakeWebSocket.instances[1].open();
    expect(store.isConnected).toBe(true);
    http.setToken('second');
    expect(FakeWebSocket.instances).toHaveLength(2);
    store.dispose();
    http.setToken('third');
    expect(FakeWebSocket.instances).toHaveLength(2);
  });

  it('does not count a Retry cancellation as a refused upgrade and probes health on Retry', async () => {
    vi.useFakeTimers();
    const http = authenticatedHttp();
    const get = vi.spyOn(http, 'get');
    const health = vi.spyOn(http, 'checkHealth');
    const { store } = createStore({ http });
    store.start();
    store.retry();
    await vi.advanceTimersByTimeAsync(0);
    expect(health).toHaveBeenCalledTimes(1);
    FakeWebSocket.instances[1].fail();
    await vi.advanceTimersByTimeAsync(10);
    expect(get).not.toHaveBeenCalledWith('/api/auth/me', expect.anything());
    FakeWebSocket.instances[2].fail();
    await vi.advanceTimersByTimeAsync(20);
    expect(get).toHaveBeenCalledWith('/api/auth/me', { timeoutMs: 3000 });
  });

  it('does not count closing an established connection as a refused upgrade', async () => {
    vi.useFakeTimers();
    const http = authenticatedHttp();
    const get = vi.spyOn(http, 'get');
    const { store } = createStore({ http });
    store.start();
    FakeWebSocket.instances[0].open();
    FakeWebSocket.instances[0].close();
    await vi.advanceTimersByTimeAsync(10);
    FakeWebSocket.instances[1].fail();
    await vi.advanceTimersByTimeAsync(20);
    expect(get).not.toHaveBeenCalledWith('/api/auth/me', expect.anything());
  });

  it('keeps an open socket connected when an in-flight health probe fails', async () => {
    vi.useFakeTimers();
    const http = authenticatedHttp();
    let answer: (reachable: boolean) => void = () => {};
    vi.spyOn(http, 'checkHealth').mockImplementation(
      () =>
        new Promise<boolean>((resolve) => {
          answer = resolve;
        }),
    );
    const { store } = createStore({ http, unreachableAfter: 1 });
    store.start();
    store.retry();
    FakeWebSocket.instances[1].open();
    answer(false);
    await vi.advanceTimersByTimeAsync(0);
    expect(store.connection).toBe('connected');
  });

  it('reaches unreachable when every opening attempt hangs', async () => {
    vi.useFakeTimers();
    const { store, checkHealth } = createStore({}, false);
    store.start();
    await vi.advanceTimersByTimeAsync(30070);
    expect(checkHealth).toHaveBeenCalledTimes(3);
    expect(store.connection).toBe('unreachable');
    store.retry();
    await vi.advanceTimersByTimeAsync(0);
    expect(checkHealth).toHaveBeenCalledTimes(4);
    expect(store.connection).toBe('connecting');
    FakeWebSocket.instances.at(-1)?.open();
    expect(store.connection).toBe('connected');
  });
});

describe('third review regressions', () => {
  describe.each([null, 'rejected-token'])('with token %s', (token) => {
    it.each(['retry', 'start'] as const)(
      'allows %s to switch Hubs from unauthorized without carrying over the old token',
      async (action) => {
        vi.useFakeTimers();
        const http = new HubHttpClient({
          baseUrl: 'http://hub-a:8089',
          token,
          fetch: async (url) =>
            new Response(JSON.stringify(url.endsWith('/health') ? { service: 'hub_daemon' } : {}), {
              status: url.endsWith('/health') || url.startsWith('http://hub-b:') ? 200 : 401,
              headers: { 'Content-Type': 'application/json' },
            }),
        });
        const { store } = createStore({ http, webSocketUrl: undefined });
        store.start();
        FakeWebSocket.instances[0].fail();
        await vi.advanceTimersByTimeAsync(10);
        FakeWebSocket.instances[1].fail();
        await vi.advanceTimersByTimeAsync(20);
        expect(store.connection).toBe('unauthorized');
        store[action]();
        await vi.advanceTimersByTimeAsync(5000);
        expect(FakeWebSocket.instances).toHaveLength(2);
        http.setBaseUrl('http://hub-b:8089');
        store[action]();
        expect(FakeWebSocket.instances).toHaveLength(3);
        const socket = FakeWebSocket.instances[2];
        const url = new URL(socket.url);
        expect(url.origin).toBe('ws://hub-b:8089');
        // Switching origins clears the previous Hub's bearer token so it never leaks to Hub B.
        expect(url.searchParams.get('token')).toBeNull();
        socket.open();
        socket.message(snapshotFixture);
        expect(store.connection).toBe('connected');
      },
    );
  });

  it('does not count the online event cancellation as a refused upgrade', async () => {
    vi.useFakeTimers();
    const http = new HubHttpClient({ fetch: async () => new Response('{}') });
    vi.spyOn(http, 'checkHealth').mockResolvedValue(true);
    const get = vi.spyOn(http, 'get').mockResolvedValue({});
    const { store } = createStore({ http });
    store.start();
    window.dispatchEvent(new Event('online'));
    await vi.advanceTimersByTimeAsync(0);
    expect(FakeWebSocket.instances).toHaveLength(2);
    FakeWebSocket.instances[1].fail();
    await vi.advanceTimersByTimeAsync(10);
    expect(get).not.toHaveBeenCalled();
    FakeWebSocket.instances[2].fail();
    await vi.advanceTimersByTimeAsync(20);
    expect(get).toHaveBeenCalledExactlyOnceWith('/api/auth/me', { timeoutMs: 3000 });
  });

  it('ignores a late unauthorized response from the previous Hub', async () => {
    vi.useFakeTimers();
    let answer: (response: Response) => void = () => {};
    const http = new HubHttpClient({
      baseUrl: 'http://hub-a:8089',
      fetch: async (url) =>
        url.endsWith('/health')
          ? new Response(JSON.stringify({ service: 'hub_daemon' }), {
              headers: { 'Content-Type': 'application/json' },
            })
          : new Promise<Response>((resolve) => {
              answer = resolve;
            }),
    });
    const { store } = createStore({ http, webSocketUrl: undefined });
    store.start();
    FakeWebSocket.instances[0].fail();
    await vi.advanceTimersByTimeAsync(10);
    FakeWebSocket.instances[1].fail();
    await vi.advanceTimersByTimeAsync(20);
    http.setBaseUrl('http://hub-b:8089');
    store.retry();
    answer(new Response('{}', { status: 401 }));
    await vi.advanceTimersByTimeAsync(0);
    expect(store.connection).toBe('connecting');
    const socket = FakeWebSocket.instances.at(-1)!;
    expect(socket.url).toBe('ws://hub-b:8089/ws');
    expect(socket.close).not.toHaveBeenCalled();
    socket.open();
    expect(store.connection).toBe('connected');
  });
});

describe('Hub switch isolation', () => {
  function httpForA(): HubHttpClient {
    return new HubHttpClient({
      baseUrl: 'http://hub-a:8089',
      token: 'token-a',
      fetch: async () =>
        new Response(JSON.stringify({ service: 'hub_daemon' }), {
          headers: { 'Content-Type': 'application/json' },
        }),
    });
  }

  function seedA(socket: FakeWebSocket): void {
    socket.open();
    socket.message(snapshotFixture);
    socket.message({ ...activityProgressFixture, seq: 43 });
    socket.message({ ...buttonFixture, seq: 44 });
    socket.message({ ...irReceivedFixture, seq: 45 });
    socket.message({ ...configChangedFixture, seq: 46 });
    socket.message({ ...haBridgeConnectedFixture, seq: 47 });
    socket.message({ ...deviceStateEventFixture, seq: 48 });
  }

  function expectCleared(store: HubStore): void {
    for (const field of [
      'snapshot',
      'lastSeq',
      'activityState',
      'activityProgress',
      'btStatus',
      'rfStatus',
      'mqttStatus',
      'haBridge',
      'lastButton',
      'irReceived',
      'irCapture',
      'configChanged',
      'sleepTimer',
      'updateState',
    ] as const)
      expect(store[field], field).toBeNull();
    expect(store.deviceStates).toEqual({});
    expect(store.isTransitioning).toBe(false);
    expect(store.resyncCount).toBe(0);
    expect(store.staleFiles).toEqual([...CONFIG_FILE_NAMES]);
  }

  it.each(['unreachable', 'unauthorized'] as const)(
    'clears A state and polling when B becomes %s',
    async (outcome) => {
      vi.useFakeTimers();
      const http = httpForA();
      const health = vi.spyOn(http, 'checkHealth').mockResolvedValue(outcome === 'unauthorized');
      const get = vi
        .spyOn(http, 'get')
        .mockRejectedValue(new HubError('unauthorized', 'Sign in', { status: 401 }));
      const { store } = createStore({ http, webSocketUrl: undefined });
      store.start();
      seedA(FakeWebSocket.instances[0]);
      http.setBaseUrl('http://hub-b:8089');
      http.setToken('token-b');
      store.retry();
      expectCleared(store);
      if (outcome === 'unauthorized') {
        FakeWebSocket.instances.at(-1)!.fail();
        await vi.advanceTimersByTimeAsync(10);
        FakeWebSocket.instances.at(-1)!.fail();
        await vi.advanceTimersByTimeAsync(20);
      }
      await vi.advanceTimersByTimeAsync(60000);
      expect(store.connection).toBe(outcome);
      expectCleared(store);
      expect(health).toHaveBeenCalled();
      expect(get).not.toHaveBeenCalledWith('/api/activity', expect.anything());
      for (const socket of FakeWebSocket.instances) {
        const url = new URL(socket.url);
        expect(url.searchParams.get('token')).toBe(
          url.hostname === 'hub-a' ? 'token-a' : 'token-b',
        );
      }
    },
  );

  it('starts fresh sequence history and invalidates every config even with equal mtimes', async () => {
    vi.useFakeTimers();
    const http = httpForA();
    const { store } = createStore({ http, webSocketUrl: undefined });
    store.start();
    seedA(FakeWebSocket.instances[0]);
    // Leave a snapshot request pending on A while switching to B.
    FakeWebSocket.instances[0].message({ ...activityStateRunningFixture, seq: 50 });
    http.setBaseUrl('http://hub-b:8089');
    http.setToken('token-b');
    store.retry();
    const socket = FakeWebSocket.instances.at(-1)!;
    socket.open();
    socket.message({ ...snapshotFixture, seq: 200, activity_state: activityStateRunningFixture });
    await vi.advanceTimersByTimeAsync(0);
    expect(socket.close).not.toHaveBeenCalled();
    expect(store.connection).toBe('connected');
    expect(store.resyncCount).toBe(0);
    expect(store.lastSeq).toBe(200);
    expect(store.staleFiles).toEqual([...CONFIG_FILE_NAMES]);
    socket.message({ ...buttonFixture, seq: 201 });
    expect(store.lastButton?.seq).toBe(201);
    expect(socket.sent).toHaveLength(0);
  });

  it('preserves state and config freshness on a retry of the same Hub', () => {
    const http = httpForA();
    const { store } = createStore({ http, webSocketUrl: undefined });
    store.start();
    seedA(FakeWebSocket.instances[0]);
    store.retry();
    expect(store.snapshot).toEqual(snapshotFixture);
    expect(store.activityProgress).not.toBeNull();
    expect(store.staleFiles).toEqual([]);
  });

  it('does not count a late health failure from A against B', async () => {
    vi.useFakeTimers();
    const http = httpForA();
    let answer: (reachable: boolean) => void = () => {};
    vi.spyOn(http, 'checkHealth')
      .mockImplementationOnce(
        () =>
          new Promise<boolean>((resolve) => {
            answer = resolve;
          }),
      )
      .mockResolvedValue(true);
    const { store } = createStore({ http, webSocketUrl: undefined, unreachableAfter: 1 });
    store.start();
    seedA(FakeWebSocket.instances[0]);
    store.retry();
    http.setBaseUrl('http://hub-b:8089');
    http.setToken('token-b');
    store.retry();
    answer(false);
    await vi.advanceTimersByTimeAsync(0);
    expect(store.connection).toBe('connecting');
    expectCleared(store);
  });

  it('discards an old activity poll and does not poll B for A transition', async () => {
    vi.useFakeTimers();
    const http = httpForA();
    let answer: (response: Response) => void = () => {};
    const fetch = vi.fn(
      async () =>
        new Promise<Response>((resolve) => {
          answer = resolve;
        }),
    );
    const pollingHttp = new HubHttpClient({ baseUrl: http.baseUrl, token: 'token-a', fetch });
    vi.spyOn(pollingHttp, 'checkHealth').mockResolvedValue(true);
    const { store } = createStore({
      http: pollingHttp,
      webSocketUrl: undefined,
      reconnect: { initialDelayMs: 10000, maxDelayMs: 10000 },
    });
    store.start();
    seedA(FakeWebSocket.instances[0]);
    FakeWebSocket.instances[0].close();
    await vi.advanceTimersByTimeAsync(2000);
    expect(fetch).toHaveBeenCalledTimes(1);
    pollingHttp.setBaseUrl('http://hub-b:8089');
    pollingHttp.setToken('token-b');
    store.retry();
    answer(
      new Response(
        JSON.stringify({ activity: '10', state: 2, busy: false, sending: false, queued: null }),
        { headers: { 'Content-Type': 'application/json' } },
      ),
    );
    await vi.advanceTimersByTimeAsync(5000);
    expect(fetch).toHaveBeenCalledTimes(1);
    expectCleared(store);
  });

  it('switches while hidden without sending either token to the other Hub', () => {
    const http = httpForA();
    const visibility = vi.spyOn(document, 'visibilityState', 'get').mockReturnValue('visible');
    try {
      const { store } = createStore({ http, webSocketUrl: undefined, visibility: document });
      store.start();
      seedA(FakeWebSocket.instances[0]);
      visibility.mockReturnValue('hidden');
      document.dispatchEvent(new Event('visibilitychange'));
      http.setBaseUrl('http://hub-b:8089');
      http.setToken('token-b');
      store.retry();
      expectCleared(store);
      expect(FakeWebSocket.instances).toHaveLength(1);
      visibility.mockReturnValue('visible');
      document.dispatchEvent(new Event('visibilitychange'));
      expect(FakeWebSocket.instances).toHaveLength(2);
      expect(FakeWebSocket.instances[1].url).toBe('ws://hub-b:8089/ws?token=token-b');
    } finally {
      visibility.mockRestore();
    }
  });

  it('clears real opening failures when Retry is pressed after the Hub recovers', async () => {
    vi.useFakeTimers();
    const http = httpForA();
    const health = vi.spyOn(http, 'checkHealth').mockResolvedValue(false);
    const get = vi.spyOn(http, 'get').mockResolvedValue({});
    const { store } = createStore({ http });
    store.start();
    FakeWebSocket.instances[0].fail();
    await vi.advanceTimersByTimeAsync(10);
    FakeWebSocket.instances[1].fail();
    await vi.advanceTimersByTimeAsync(20);
    health.mockResolvedValue(true);
    store.retry();
    await vi.advanceTimersByTimeAsync(0);
    FakeWebSocket.instances.at(-1)!.fail();
    await vi.advanceTimersByTimeAsync(10);
    expect(get).not.toHaveBeenCalled();
    FakeWebSocket.instances.at(-1)!.fail();
    await vi.advanceTimersByTimeAsync(20);
    expect(get).toHaveBeenCalledExactlyOnceWith('/api/auth/me', { timeoutMs: 3000 });
  });
});

describe('fifth review regressions', () => {
  function client(baseUrl = ''): HubHttpClient {
    const http = new HubHttpClient({ baseUrl });
    vi.spyOn(http, 'checkHealth').mockResolvedValue(true);
    return http;
  }

  it('adopts the first selected Hub on start without invalidating config, then resets on a later start', () => {
    const http = client();
    const { store } = createStore({ http, webSocketUrl: undefined });
    http.setBaseUrl('http://hub-a:8089');
    store.start();
    const first = FakeWebSocket.instances[0];
    expect(first.url).toBe('ws://hub-a:8089/ws');
    expect(store.staleFiles).toEqual([]);
    first.open();
    first.message(snapshotFixture);
    expect(store.staleFiles).toEqual([]);
    expect(store.resyncCount).toBe(0);
    store.start();
    expect(FakeWebSocket.instances).toHaveLength(1);
    expect(store.connection).toBe('connected');
    http.setBaseUrl('http://hub-b:8089');
    store.start();
    expect(FakeWebSocket.instances[1].url).toBe('ws://hub-b:8089/ws');
    expect(store.snapshot).toBeNull();
    expect(store.staleFiles).toEqual([...CONFIG_FILE_NAMES]);
  });

  it('keeps B snapshot, sequence and refreshed config on Retry after a switch', () => {
    const http = client('http://hub-a:8089');
    const { store } = createStore({ http, webSocketUrl: undefined });
    store.start();
    FakeWebSocket.instances[0].open();
    FakeWebSocket.instances[0].message(snapshotFixture);
    http.setBaseUrl('http://hub-b:8089');
    store.retry();
    const second = FakeWebSocket.instances[1];
    second.open();
    const snapshotB = { ...snapshotFixture, seq: 100 };
    second.message(snapshotB);
    store.markFresh(CONFIG_FILE_NAMES);
    store.retry();
    expect(store.snapshot).toEqual(snapshotB);
    expect(store.lastSeq).toBe(100);
    expect(store.staleFiles).toEqual([]);
  });

  it('requests a snapshot for a gap on B while the snapshot request on A was pending at the switch', async () => {
    vi.useFakeTimers();
    const http = client('http://hub-a:8089');
    const { store } = createStore({ http, webSocketUrl: undefined });
    store.start();
    const first = FakeWebSocket.instances[0];
    first.open();
    first.message(snapshotFixture);
    first.message({ ...buttonFixture, seq: 45 });
    expect(JSON.parse(first.sent[0])).toMatchObject({ action: 'get_snapshot' });
    http.setBaseUrl('http://hub-b:8089');
    store.retry();
    const second = FakeWebSocket.instances[1];
    second.open();
    second.message({ ...snapshotFixture, seq: 100 });
    // Deliver B's gap before A's rejected request finishes its microtasks.
    second.message({ ...buttonFixture, seq: 103 });
    await vi.advanceTimersByTimeAsync(0);
    expect(second.sent).toHaveLength(1);
    expect(JSON.parse(second.sent[0])).toMatchObject({ action: 'get_snapshot' });
    second.message({ ...buttonFixture, seq: 106 });
    expect(second.sent).toHaveLength(1);
    expect(FakeWebSocket.instances).toHaveLength(2);
    expect(second.close).not.toHaveBeenCalled();
  });

  it('clears a nonzero resync count when switching from A to B', () => {
    const http = client('http://hub-a:8089');
    const { store } = createStore({ http, webSocketUrl: undefined });
    store.start();
    const first = FakeWebSocket.instances[0];
    first.open();
    first.message(snapshotFixture);
    first.message({ ...snapshotFixture, seq: 50 });
    expect(store.resyncCount).toBe(1);
    http.setBaseUrl('http://hub-b:8089');
    store.retry();
    expect(store.resyncCount).toBe(0);
    FakeWebSocket.instances[1].open();
    FakeWebSocket.instances[1].message({ ...snapshotFixture, seq: 100 });
    expect(store.resyncCount).toBe(0);
  });

  it.each(['changed', 'unchanged', 'null'] as const)(
    'uses one socket and one health probe for the documented switch with a %s token',
    async (kind) => {
      vi.useFakeTimers();
      const http = client('http://hub-a:8089');
      http.setToken(kind === 'null' ? null : 'token-a');
      const { store } = createStore({ http, webSocketUrl: undefined });
      store.start();
      FakeWebSocket.instances[0].open();
      http.selectHub(
        'http://hub-b:8089',
        kind === 'changed' ? 'token-b' : kind === 'null' ? null : 'token-a',
      );
      await vi.advanceTimersByTimeAsync(0);
      expect(FakeWebSocket.instances).toHaveLength(2);
      const url = new URL(FakeWebSocket.instances[1].url);
      expect(url.origin).toBe('ws://hub-b:8089');
      expect(url.searchParams.get('token')).toBe(
        kind === 'changed' ? 'token-b' : kind === 'null' ? null : 'token-a',
      );
      expect(http.checkHealth).toHaveBeenCalledTimes(1);
    },
  );
});

describe('sixth review regressions', () => {
  function client(baseUrl = ''): HubHttpClient {
    const http = new HubHttpClient({ baseUrl });
    vi.spyOn(http, 'checkHealth').mockResolvedValue(true);
    return http;
  }

  it('treats a Hub change after a retry() before start() as a switch', () => {
    const http = client('http://hub-a:8089');
    const { store } = createStore({ http, webSocketUrl: undefined });
    store.retry();
    const first = FakeWebSocket.instances[0];
    expect(first.url).toBe('ws://hub-a:8089/ws');
    first.open();
    first.message(snapshotFixture);
    expect(store.staleFiles).toEqual([]);

    http.setBaseUrl('http://hub-b:8089');
    store.start();

    expect(FakeWebSocket.instances).toHaveLength(2);
    expect(FakeWebSocket.instances[1].url).toBe('ws://hub-b:8089/ws');
    expect(store.snapshot).toBeNull();
    expect(store.lastSeq).toBeNull();
    expect(store.staleFiles).toEqual([...CONFIG_FILE_NAMES]);
    first.message({ ...snapshotFixture, seq: 99 });
    expect(store.lastSeq).toBeNull();
    FakeWebSocket.instances[1].open();
    FakeWebSocket.instances[1].message({ ...snapshotFixture, seq: 100 });
    expect(store.resyncCount).toBe(0);
  });

  it('adopts the Hub on a retry() before start() without invalidating config', () => {
    const http = client();
    const { store } = createStore({ http, webSocketUrl: undefined });
    http.setBaseUrl('http://hub-a:8089');
    store.retry();
    store.start();
    expect(FakeWebSocket.instances).toHaveLength(1);
    FakeWebSocket.instances[0].open();
    FakeWebSocket.instances[0].message(snapshotFixture);
    expect(store.staleFiles).toEqual([]);
  });

  it.each(['start', 'retry'] as const)(
    'stays connected without the amber dot when start() follows %s() on an open socket',
    async (first) => {
      vi.useFakeTimers();
      const { store } = createStore();
      store[first]();
      FakeWebSocket.instances[0].open();
      FakeWebSocket.instances[0].message(snapshotFixture);
      expect(store.connection).toBe('connected');

      store.start();
      await vi.advanceTimersByTimeAsync(5000);

      expect(FakeWebSocket.instances).toHaveLength(1);
      expect(store.connection).toBe('connected');
      expect(store.connectingVisible).toBe(false);
    },
  );
});

describe('seventh review regressions', () => {
  it.each([
    ['an account switch', 'tok2'],
    ['a sign-out', null],
  ] as const)('replaces the socket on %s after a retry() before start()', (_case, next) => {
    const http = new HubHttpClient({ baseUrl: 'http://hub-a:8089' });
    vi.spyOn(http, 'checkHealth').mockResolvedValue(true);
    http.setToken('tok1');
    const { store } = createStore({ http, webSocketUrl: undefined });
    store.retry();
    const old = FakeWebSocket.instances[0];
    expect(old.url).toContain('?token=tok1');
    old.open();
    old.message(snapshotFixture);

    http.setToken(next);

    expect(old.close).toHaveBeenCalledTimes(1);
    expect(FakeWebSocket.instances).toHaveLength(2);
    const replacement = FakeWebSocket.instances[1].url;
    if (next) expect(replacement).toContain(`?token=${next}`);
    else expect(replacement).not.toContain('token=');
    expect(store.connection).toBe('connecting');
  });

  it('opens nothing on a token change before the first start() or retry()', () => {
    const http = new HubHttpClient({ baseUrl: 'http://hub-a:8089' });
    vi.spyOn(http, 'checkHealth').mockResolvedValue(true);
    const { store } = createStore({ http, webSocketUrl: undefined });

    http.setToken('tok1');
    http.setToken('tok2');

    expect(FakeWebSocket.instances).toHaveLength(0);

    store.start();

    expect(FakeWebSocket.instances).toHaveLength(1);
    expect(FakeWebSocket.instances[0].url).toContain('?token=tok2');
  });
});
