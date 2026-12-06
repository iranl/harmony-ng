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
import { irCaptureFixture, irReceivedFixture } from '../../test/fixtures/ir';
import { mqttStatusDisabledFixture, mqttStatusFixture } from '../../test/fixtures/mqttStatus';
import { rfStatusFixture, rfStatusStoppedFixture } from '../../test/fixtures/rfStatus';
import { sleepTimerStartedFixture } from '../../test/fixtures/sleepTimer';
import { snapshotFixture } from '../../test/fixtures/snapshot';
import { updateStateRunningFixture } from '../../test/fixtures/updateState';
import { HubStore, getHub, type HubStoreHttp, type HubStoreOptions } from './hub.svelte';

interface Harness {
  store: HubStore;
  checkHealth: ReturnType<typeof vi.fn>;
}

const stores: HubStore[] = [];

function createStore(overrides: Partial<HubStoreOptions> = {}, health = true): Harness {
  FakeWebSocket.reset();
  const checkHealth = vi.fn(async () => health);
  const http = {
    baseUrl: '',
    checkHealth,
    get: vi.fn(async () => ({
      activity: '-1',
      state: 0,
      busy: false,
      sending: false,
      queued: null,
    })),
  } as unknown as HubStoreHttp;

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
  return { store, checkHealth };
}

afterEach(() => {
  for (const store of stores) store.dispose();
  stores.length = 0;
  FakeWebSocket.reset();
  vi.unstubAllGlobals();
  vi.useRealTimers();
});

describe('HubStore', () => {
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

    socket.message({ ...irReceivedFixture, seq: 47 });
    expect(store.irReceived?.timings).toEqual(irReceivedFixture.timings);

    socket.message({ ...irCaptureFixture, seq: 48 });
    expect(store.irCapture?.ir_capture).toBe(true);

    socket.message({ ...activityProgressFixture, seq: 49 });
    expect(store.activityProgress?.currentStep).toBe(2);

    socket.message({ ...activityStateRunningFixture, seq: 50 });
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
    socket.message({ ...activityStateFixture, seq: 47 });

    expect(store.configChanged?.files).toEqual(['activities', 'settings', 'remote_map']);
    expect(store.btStatus?.connected).toBe(true);
    expect(store.rfStatus?.paired).toBe(true);
    expect(store.mqttStatus?.connected).toBe(true);
    expect(store.activityState?.state).toBe(1);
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
    expect(store.staleFiles).toEqual(['devices', 'activities', 'settings', 'remote_map']);
    expect(store.lastSeq).toBe(3);
  });
});

describe('getHub', () => {
  it('creates one store for the whole app', () => {
    expect(getHub()).toBe(getHub());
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
