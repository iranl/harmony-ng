import { afterEach, describe, expect, it, vi } from 'vitest';
import { FakeWebSocket } from '../../test/fixtures/fakeWebSocket';
import { activityStateFixture } from '../../test/fixtures/activityState';
import { snapshotFixture } from '../../test/fixtures/snapshot';
import { HubWsClient } from './ws';
import { HubWsError } from './wsRequests';
import type { HubWsOptions, HubWsState, OnlineSource, VisibilitySource } from './wsTypes';
import type { ActivityStateEvent } from './types';

const clients: HubWsClient[] = [];

function createClient(overrides: Partial<HubWsOptions> = {}): HubWsClient {
  FakeWebSocket.reset();
  const client = new HubWsClient({
    url: 'ws://hub.example:8089/ws',
    visibility: null,
    random: () => 0.5,
    socketFactory: (url) => new FakeWebSocket(url),
    ...overrides,
  });
  clients.push(client);
  return client;
}

class FakeVisibility implements VisibilitySource {
  visibilityState = 'visible';
  private readonly listeners = new Set<() => void>();

  addEventListener(_type: 'visibilitychange', listener: () => void): void {
    this.listeners.add(listener);
  }

  removeEventListener(_type: 'visibilitychange', listener: () => void): void {
    this.listeners.delete(listener);
  }

  get count(): number {
    return this.listeners.size;
  }

  set(state: 'visible' | 'hidden'): void {
    this.visibilityState = state;
    for (const listener of [...this.listeners]) listener();
  }
}

class FakeOnline implements OnlineSource {
  private readonly listeners = new Set<() => void>();

  addEventListener(_type: 'online', listener: () => void): void {
    this.listeners.add(listener);
  }

  removeEventListener(_type: 'online', listener: () => void): void {
    this.listeners.delete(listener);
  }

  get count(): number {
    return this.listeners.size;
  }

  goOnline(): void {
    for (const listener of [...this.listeners]) listener();
  }
}

afterEach(() => {
  for (const client of clients) client.destroy();
  clients.length = 0;
  FakeWebSocket.reset();
  vi.useRealTimers();
});

describe('HubWsClient', () => {
  it('adds no page listener until connect', () => {
    const documentAdd = vi.spyOn(document, 'addEventListener');
    const windowAdd = vi.spyOn(window, 'addEventListener');

    createClient({ visibility: document, online: window });

    expect(documentAdd).not.toHaveBeenCalled();
    expect(windowAdd).not.toHaveBeenCalled();

    documentAdd.mockRestore();
    windowAdd.mockRestore();
  });

  it('opens the socket with the token in the query and reports its state', () => {
    const states: HubWsState[] = [];
    const client = createClient({
      token: 'pat_test',
      onStatus: (state) => states.push(state),
    });

    client.connect();

    expect(FakeWebSocket.instances).toHaveLength(1);
    expect(FakeWebSocket.instances[0].url).toBe('ws://hub.example:8089/ws?token=pat_test');
    expect(states).toEqual(['connecting']);

    FakeWebSocket.instances[0].open();

    expect(client.isOpen).toBe(true);
    expect(client.stateValue).toBe('open');
    expect(states).toEqual(['connecting', 'open']);
  });

  it('accepts the snapshot first and adopts its sequence', () => {
    const onSnapshot = vi.fn();
    const client = createClient({ onSnapshot });
    client.connect();
    const socket = FakeWebSocket.instances[0];
    socket.open();

    socket.message(snapshotFixture);

    expect(onSnapshot).toHaveBeenCalledWith(snapshotFixture);
    expect(client.snapshot).toEqual(snapshotFixture);
    expect(client.lastSeq).toBe(42);
  });

  it('routes a typed event to its listener', () => {
    const events: ActivityStateEvent[] = [];
    const client = createClient();
    client.on('activity_state', (event) => events.push(event));
    client.connect();
    const socket = FakeWebSocket.instances[0];
    socket.open();
    socket.message(snapshotFixture);

    socket.message({ ...activityStateFixture, seq: 43 });

    expect(events).toHaveLength(1);
    expect(events[0]).toMatchObject({ type: 'activity_state', activity: '1001', state: 1 });
    expect(client.lastSeq).toBe(43);
  });

  it('drops duplicate and stale frames and reports a sequence gap', () => {
    const onSequenceGap = vi.fn();
    const events: ActivityStateEvent[] = [];
    const client = createClient({ onSequenceGap });
    client.on('activity_state', (event) => events.push(event));
    client.connect();
    const socket = FakeWebSocket.instances[0];
    socket.open();
    socket.message(snapshotFixture);

    socket.message({ ...activityStateFixture, seq: 42 });
    expect(events).toHaveLength(0);

    socket.message({ ...activityStateFixture, seq: 45 });
    expect(events).toHaveLength(1);
    expect(onSequenceGap).toHaveBeenCalledWith({ lastSeq: 42, received: 45, missed: 2 });

    socket.message({ ...activityStateFixture, seq: 45 });
    expect(events).toHaveLength(1);
    expect(client.lastSeq).toBe(45);
  });

  it('ignores unknown message types and reports malformed frames', () => {
    const onError = vi.fn();
    const client = createClient({ onError });
    client.connect();
    const socket = FakeWebSocket.instances[0];
    socket.open();

    socket.message({ type: 'pong', msgId: 1, activity: '-1', state: 0 });
    expect(onError).not.toHaveBeenCalled();

    socket.message('{not json');
    expect(onError).toHaveBeenCalledTimes(1);
  });

  it('reconnects with capped exponential backoff', async () => {
    vi.useFakeTimers();
    const client = createClient({
      reconnect: { initialDelayMs: 100, maxDelayMs: 300, factor: 10, jitter: 0 },
    });
    client.connect();

    FakeWebSocket.instances[0].close();
    await vi.advanceTimersByTimeAsync(99);
    expect(FakeWebSocket.instances).toHaveLength(1);
    await vi.advanceTimersByTimeAsync(1);
    expect(FakeWebSocket.instances).toHaveLength(2);

    FakeWebSocket.instances[1].close();
    await vi.advanceTimersByTimeAsync(299);
    expect(FakeWebSocket.instances).toHaveLength(2);
    await vi.advanceTimersByTimeAsync(1);
    expect(FakeWebSocket.instances).toHaveLength(3);

    FakeWebSocket.instances[2].close();
    await vi.advanceTimersByTimeAsync(300);
    expect(FakeWebSocket.instances).toHaveLength(4);
  });

  it('adds jitter to the backoff', async () => {
    vi.useFakeTimers();
    const client = createClient({
      random: () => 0,
      reconnect: { initialDelayMs: 1000, maxDelayMs: 30000, factor: 2, jitter: 0.2 },
    });
    client.connect();

    FakeWebSocket.instances[0].close();
    await vi.advanceTimersByTimeAsync(799);
    expect(FakeWebSocket.instances).toHaveLength(1);
    await vi.advanceTimersByTimeAsync(1);
    expect(FakeWebSocket.instances).toHaveLength(2);
  });

  it('probes the health route before a reconnect attempt', async () => {
    vi.useFakeTimers();
    const healthCheck = vi.fn(async () => true);
    const onHealthResult = vi.fn();
    const client = createClient({
      healthCheck,
      onHealthResult,
      reconnect: { initialDelayMs: 10 },
    });
    client.connect();

    FakeWebSocket.instances[0].close();
    await vi.advanceTimersByTimeAsync(10);

    expect(healthCheck).toHaveBeenCalledTimes(1);
    expect(onHealthResult).toHaveBeenCalledWith(true);
    expect(FakeWebSocket.instances).toHaveLength(2);
  });

  it('pauses while the page is hidden and reconnects on return', () => {
    const visibility = new FakeVisibility();
    const client = createClient({ visibility });
    client.connect();
    const first = FakeWebSocket.instances[0];
    first.open();

    visibility.set('hidden');

    expect(first.close).toHaveBeenCalledTimes(1);
    expect(client.stateValue).toBe('paused');
    expect(client.isOpen).toBe(false);

    visibility.set('visible');

    expect(FakeWebSocket.instances).toHaveLength(2);
    expect(client.stateValue).toBe('connecting');

    FakeWebSocket.instances[1].open();
    expect(client.isOpen).toBe(true);
  });

  it('registers page listeners only while the client is started', () => {
    const visibility = new FakeVisibility();
    const online = new FakeOnline();
    const client = createClient({ visibility, online });

    expect(visibility.count).toBe(0);
    expect(online.count).toBe(0);

    client.connect();
    expect(visibility.count).toBe(1);
    expect(online.count).toBe(1);

    client.disconnect();
    expect(visibility.count).toBe(0);
    expect(online.count).toBe(0);

    client.connect();
    expect(visibility.count).toBe(1);

    client.destroy();
    expect(visibility.count).toBe(0);
    expect(online.count).toBe(0);
  });

  it('does not reconnect after an explicit disconnect', async () => {
    vi.useFakeTimers();
    const client = createClient({ reconnect: { initialDelayMs: 10 } });
    client.connect();
    client.disconnect();

    await vi.advanceTimersByTimeAsync(1000);

    expect(FakeWebSocket.instances).toHaveLength(1);
    expect(client.stateValue).toBe('closed');
  });

  it('polls the orchestrator only while a transition runs without a socket', async () => {
    vi.useFakeTimers();
    const fetchState = vi.fn(async () => ({
      activity: '1001',
      state: 2 as const,
      stateName: 'running' as const,
      busy: false,
      sending: false,
      queued: null,
    }));
    const events: ActivityStateEvent[] = [];
    const client = createClient({
      transitionPoll: { fetch: fetchState, intervalMs: 1000 },
      // Keep the reconnect loop out of this test so the poll timer is the only one firing.
      reconnect: { initialDelayMs: 60000 },
    });
    client.on('activity_state', (event) => events.push(event));
    client.connect();
    const socket = FakeWebSocket.instances[0];
    socket.open();
    socket.message({ ...activityStateFixture, seq: 43 });

    socket.close();

    await vi.advanceTimersByTimeAsync(999);
    expect(fetchState).not.toHaveBeenCalled();

    await vi.advanceTimersByTimeAsync(1);
    expect(fetchState).toHaveBeenCalledTimes(1);
    expect(events.at(-1)).toMatchObject({
      type: 'activity_state',
      activity: '1001',
      state: 2,
      stateName: 'running',
    });

    await vi.advanceTimersByTimeAsync(2000);
    expect(fetchState).toHaveBeenCalledTimes(1);
  });

  it('follows a transition the Hub took over REST while the socket was down', async () => {
    vi.useFakeTimers();
    const states = [1, 1, 2] as const;
    const fetchState = vi.fn(async () => ({
      activity: '1001',
      state: states[Math.min(fetchState.mock.calls.length - 1, 2)],
      busy: false,
      sending: false,
      queued: null,
    }));
    const events: ActivityStateEvent[] = [];
    const client = createClient({
      transitionPoll: { fetch: fetchState, intervalMs: 1000 },
      reconnect: { initialDelayMs: 60000 },
    });
    client.on('activity_state', (event) => events.push(event));
    client.connect();
    FakeWebSocket.instances[0].fail();

    // Settled before the request: nothing to follow yet.
    await vi.advanceTimersByTimeAsync(5000);
    expect(fetchState).not.toHaveBeenCalled();

    client.expectTransition();
    await vi.advanceTimersByTimeAsync(3000);
    expect(events.map(({ state }) => state)).toEqual([1, 1, 2]);

    // Running: the poll stops.
    await vi.advanceTimersByTimeAsync(5000);
    expect(fetchState).toHaveBeenCalledTimes(3);
  });

  it('polls nothing while the socket is open, and follows the transition once it drops', async () => {
    vi.useFakeTimers();
    const fetchState = vi.fn(async () => ({
      activity: '1001',
      state: 1 as const,
      busy: true,
      sending: true,
      queued: null,
    }));
    const client = createClient({
      transitionPoll: { fetch: fetchState, intervalMs: 1000 },
      reconnect: { initialDelayMs: 60000 },
    });
    client.connect();
    FakeWebSocket.instances[0].open();

    client.expectTransition();
    await vi.advanceTimersByTimeAsync(5000);
    expect(fetchState).not.toHaveBeenCalled();

    // The socket drops before the transition's first event: the fallback follows it.
    FakeWebSocket.instances[0].close();
    await vi.advanceTimersByTimeAsync(3000);
    expect(fetchState).toHaveBeenCalled();
  });

  it('sends a frame only while the socket is open', () => {
    const client = createClient();
    expect(client.send({ action: 'ping' })).toBe(false);

    client.connect();
    const socket = FakeWebSocket.instances[0];
    expect(client.send({ action: 'ping' })).toBe(false);

    socket.open();

    expect(client.send({ action: 'ping', extra: true })).toBe(true);
    expect(JSON.parse(socket.sent[0])).toEqual({ action: 'ping', extra: true });
  });

  it('requests with a msgId and resolves on the matching reply', async () => {
    const client = createClient();
    client.connect();
    const socket = FakeWebSocket.instances[0];
    socket.open();

    const reply = client.request<{ ok: boolean }>('bt_key', { key: 'KEY_ENTER' });

    expect(JSON.parse(socket.sent[0])).toEqual({
      action: 'bt_key',
      key: 'KEY_ENTER',
      msgId: 1,
    });

    socket.message({ type: 'ack', action: 'bt_key', ok: true, msgId: 1 });

    await expect(reply).resolves.toMatchObject({ type: 'ack', ok: true, msgId: 1 });
  });

  it('rejects a request when the socket is not open', async () => {
    const client = createClient();

    const error = await client.request('ping').catch((reason: unknown) => reason);

    expect(error).toBeInstanceOf(HubWsError);
    expect(error).toMatchObject({ name: 'HubWsError', kind: 'not-open' });
  });

  it('rejects a request on timeout and clears it', async () => {
    vi.useFakeTimers();
    const client = createClient();
    client.connect();
    FakeWebSocket.instances[0].open();

    const reply = client.request('ping', {}, { timeoutMs: 50 });
    const assertion = expect(reply).rejects.toMatchObject({ kind: 'timeout', msgId: 1 });

    await vi.advanceTimersByTimeAsync(49);
    await vi.advanceTimersByTimeAsync(1);
    await assertion;
  });

  it('rejects every pending request when the socket closes', async () => {
    const client = createClient();
    client.connect();
    const socket = FakeWebSocket.instances[0];
    socket.open();

    const first = client.request('ping');
    const second = client.request('get_state');

    socket.close();

    await expect(first).rejects.toMatchObject({ kind: 'closed' });
    await expect(second).rejects.toMatchObject({ kind: 'closed' });
  });

  it('answers ping with true on a pong and false on a timeout', async () => {
    vi.useFakeTimers();
    const client = createClient();
    client.connect();
    const socket = FakeWebSocket.instances[0];
    socket.open();

    const answered = client.ping(100);
    expect(JSON.parse(socket.sent[0])).toMatchObject({ action: 'ping' });
    socket.message({ type: 'pong', msgId: 1, activity: '-1', state: 0 });
    await expect(answered).resolves.toBe(true);

    const silent = client.ping(100);
    await vi.advanceTimersByTimeAsync(100);
    await expect(silent).resolves.toBe(false);
  });

  it('still routes a reply that is also a pushed event', async () => {
    const events: ActivityStateEvent[] = [];
    const client = createClient();
    client.on('activity_state', (event) => events.push(event));
    client.connect();
    const socket = FakeWebSocket.instances[0];
    socket.open();

    const reply = client.request('get_state');

    socket.message({
      ...activityStateFixture,
      msgId: 1,
      seq: 43,
    });

    await expect(reply).resolves.toMatchObject({ type: 'activity_state', state: 1 });
    expect(events).toHaveLength(1);
    expect(events[0]).toMatchObject({ state: 1, msgId: 1 });
  });

  it('probes on the online event and reconnects at once when no pong comes back', async () => {
    vi.useFakeTimers();
    const online = new FakeOnline();
    const client = createClient({
      online,
      probeTimeoutMs: 3000,
      // Keep the automatic backoff out of this test: only the failed probe may reconnect.
      reconnect: { initialDelayMs: 60000 },
    });
    client.connect();
    const first = FakeWebSocket.instances[0];
    first.open();

    online.goOnline();

    expect(JSON.parse(first.sent[0])).toMatchObject({ action: 'ping' });

    await vi.advanceTimersByTimeAsync(2999);
    expect(FakeWebSocket.instances).toHaveLength(1);

    await vi.advanceTimersByTimeAsync(1);

    expect(first.close).toHaveBeenCalledTimes(1);
    expect(FakeWebSocket.instances).toHaveLength(2);
    expect(client.stateValue).toBe('connecting');
  });

  it('keeps the socket when the online probe is answered', async () => {
    vi.useFakeTimers();
    const online = new FakeOnline();
    const client = createClient({ online, probeTimeoutMs: 3000 });
    client.connect();
    const socket = FakeWebSocket.instances[0];
    socket.open();

    online.goOnline();
    socket.message({ type: 'pong', msgId: 1, activity: '-1', state: 0 });
    await vi.advanceTimersByTimeAsync(5000);

    expect(socket.close).not.toHaveBeenCalled();
    expect(FakeWebSocket.instances).toHaveLength(1);
    expect(client.isOpen).toBe(true);
  });

  it('probes a socket opened after the page becomes visible again', async () => {
    vi.useFakeTimers();
    const visibility = new FakeVisibility();
    const client = createClient({
      visibility,
      probeTimeoutMs: 3000,
      reconnect: { initialDelayMs: 60000 },
    });
    client.connect();
    FakeWebSocket.instances[0].open();

    visibility.set('hidden');
    expect(client.stateValue).toBe('paused');

    visibility.set('visible');
    const resumed = FakeWebSocket.instances[1];
    resumed.open();

    expect(JSON.parse(resumed.sent[0])).toMatchObject({ action: 'ping' });

    await vi.advanceTimersByTimeAsync(3000);

    expect(resumed.close).toHaveBeenCalledTimes(1);
    expect(FakeWebSocket.instances).toHaveLength(3);
  });

  it('does not resync on the first snapshot', () => {
    const onResync = vi.fn();
    const client = createClient({ onResync });
    client.connect();
    const socket = FakeWebSocket.instances[0];
    socket.open();

    socket.message(snapshotFixture);

    expect(onResync).not.toHaveBeenCalled();
    expect(client.lastSeq).toBe(42);
  });

  it('reports missed events and the config files that changed', () => {
    const onResync = vi.fn();
    const client = createClient({ onResync });
    client.connect();
    const socket = FakeWebSocket.instances[0];
    socket.open();

    socket.message(snapshotFixture);
    socket.message({ ...activityStateFixture, seq: 45 });
    socket.message({
      ...snapshotFixture,
      seq: 47,
      config: {
        files: { ...snapshotFixture.config.files, devices: 1762388000 },
      },
    });

    expect(onResync).toHaveBeenCalledTimes(1);
    expect(onResync).toHaveBeenCalledWith({
      reason: 'missed',
      lastSeq: 45,
      snapshotSeq: 47,
      changedFiles: ['devices'],
    });
    expect(client.lastSeq).toBe(47);
  });

  it('reports a daemon restart when the sequence goes back', () => {
    const onResync = vi.fn();
    const client = createClient({ onResync });
    client.connect();
    const socket = FakeWebSocket.instances[0];
    socket.open();

    socket.message(snapshotFixture);
    socket.message({ ...snapshotFixture, seq: 3 });

    expect(onResync).toHaveBeenCalledWith({
      reason: 'restart',
      lastSeq: 42,
      snapshotSeq: 3,
      changedFiles: [],
    });
    expect(client.lastSeq).toBe(3);
  });
});

describe('review regressions', () => {
  it('reads the token getter again for each attempt and strips Bearer', async () => {
    vi.useFakeTimers();
    let token = 'Bearer old';
    const client = createClient({ token: () => token, reconnect: { initialDelayMs: 10 } });
    client.connect();
    expect(FakeWebSocket.instances[0].url).toContain('?token=old');
    token = 'Bearer new';
    FakeWebSocket.instances[0].fail();
    await vi.advanceTimersByTimeAsync(10);
    expect(FakeWebSocket.instances[1].url).toContain('?token=new');
  });

  it('takes sequence numbers from unknown frames without reporting false gaps', () => {
    const onSequenceGap = vi.fn();
    const client = createClient({ onSequenceGap });
    client.connect();
    const socket = FakeWebSocket.instances[0];
    socket.open();
    socket.message({ ...snapshotFixture, seq: 5 });
    socket.message({ type: 'device_state', seq: 6 });
    socket.message({ ...activityStateFixture, seq: 7 });
    expect(client.lastSeq).toBe(7);
    expect(onSequenceGap).not.toHaveBeenCalled();
    socket.message({ type: 'future_event', seq: 10 });
    expect(onSequenceGap).toHaveBeenCalledWith({ lastSeq: 7, received: 10, missed: 2 });
  });

  it('limits frames by UTF-8 bytes and keeps the socket open', async () => {
    const onError = vi.fn();
    const client = createClient({ onError });
    client.connect();
    const socket = FakeWebSocket.instances[0];
    socket.open();
    expect(client.send({ data: 'a'.repeat(4084) })).toBe(true);
    expect(new TextEncoder().encode(socket.sent[0]).length).toBe(4095);
    expect(client.send({ data: 'a'.repeat(4085) })).toBe(false);
    expect(client.send({ data: 'é'.repeat(2043) })).toBe(false);
    await expect(client.request('ir_raw', { data: 'a'.repeat(4095) })).rejects.toMatchObject({
      kind: 'frame-too-large',
      message: expect.stringContaining('POST /api/ir-raw'),
    });
    expect(onError).toHaveBeenCalledTimes(2);
    expect(socket.sent).toHaveLength(1);
    expect(client.isOpen).toBe(true);
  });

  it('probes after 30 seconds without an incoming frame and reconnects on timeout', async () => {
    vi.useFakeTimers();
    const client = createClient();
    client.connect();
    const socket = FakeWebSocket.instances[0];
    socket.open();
    await vi.advanceTimersByTimeAsync(29000);
    socket.message({ type: 'pong' });
    await vi.advanceTimersByTimeAsync(29999);
    expect(socket.sent).toHaveLength(0);
    await vi.advanceTimersByTimeAsync(1);
    expect(JSON.parse(socket.sent[0])).toMatchObject({ action: 'ping' });
    await vi.advanceTimersByTimeAsync(3000);
    expect(FakeWebSocket.instances).toHaveLength(2);
    expect(socket.close).toHaveBeenCalledTimes(1);
    expect(client.stateValue).toBe('connecting');
  });

  it('keeps probing a healthy quiet socket after each pong', async () => {
    vi.useFakeTimers();
    const client = createClient();
    client.connect();
    const socket = FakeWebSocket.instances[0];
    socket.open();
    await vi.advanceTimersByTimeAsync(30000);
    const ping = JSON.parse(socket.sent[0]) as { msgId: number };
    socket.message({ type: 'pong', msgId: ping.msgId });
    await vi.advanceTimersByTimeAsync(30000);
    expect(socket.sent).toHaveLength(2);
    expect(FakeWebSocket.instances).toHaveLength(1);
  });

  it('probes a connected socket when a command times out', async () => {
    vi.useFakeTimers();
    const client = createClient();
    client.connect();
    const socket = FakeWebSocket.instances[0];
    socket.open();
    const result = expect(client.request('get_state', {}, { timeoutMs: 10 })).rejects.toMatchObject(
      { kind: 'timeout' },
    );
    await vi.advanceTimersByTimeAsync(10);
    await result;
    expect(JSON.parse(socket.sent[1])).toMatchObject({ action: 'ping' });
    await vi.advanceTimersByTimeAsync(3000);
    expect(client.isOpen).toBe(false);
    expect(FakeWebSocket.instances).toHaveLength(2);
  });

  it('does not open on a hidden page, including a manual retry', () => {
    const visibility = new FakeVisibility();
    visibility.set('hidden');
    const client = createClient({ visibility });
    client.connect();
    client.reconnectNow();
    expect(FakeWebSocket.instances).toHaveLength(0);
    visibility.set('visible');
    expect(FakeWebSocket.instances).toHaveLength(1);
  });

  it('caps positive jitter at 30 seconds', async () => {
    vi.useFakeTimers();
    const client = createClient({ random: () => 1, reconnect: { initialDelayMs: 30000 } });
    client.connect();
    FakeWebSocket.instances[0].close();
    await vi.advanceTimersByTimeAsync(29999);
    expect(FakeWebSocket.instances).toHaveLength(1);
    await vi.advanceTimersByTimeAsync(1);
    expect(FakeWebSocket.instances).toHaveLength(2);
  });

  it('polls transitions seen only in the snapshot and ignores a late REST result', async () => {
    vi.useFakeTimers();
    let deliver: (value: {
      activity: string;
      state: 0;
      busy: boolean;
      sending: boolean;
      queued: null;
    }) => void = () => {};
    const fetch = vi.fn(
      () =>
        new Promise<{ activity: string; state: 0; busy: boolean; sending: boolean; queued: null }>(
          (resolve) => {
            deliver = resolve;
          },
        ),
    );
    const listener = vi.fn();
    const client = createClient({
      transitionPoll: { fetch, intervalMs: 10 },
      reconnect: { initialDelayMs: 20 },
    });
    client.on('activity_state', listener);
    client.connect();
    FakeWebSocket.instances[0].open();
    FakeWebSocket.instances[0].message(snapshotFixture);
    FakeWebSocket.instances[0].close();
    await vi.advanceTimersByTimeAsync(10);
    expect(fetch).toHaveBeenCalledTimes(1);
    await vi.advanceTimersByTimeAsync(10);
    FakeWebSocket.instances[1].open();
    deliver({ activity: '-1', state: 0, busy: false, sending: false, queued: null });
    await vi.advanceTimersByTimeAsync(0);
    expect(listener).not.toHaveBeenCalled();
  });
});

it('ignores a failed old probe after another socket has opened', async () => {
  vi.useFakeTimers();
  const online = new FakeOnline();
  const client = createClient({ online });
  client.connect();
  FakeWebSocket.instances[0].open();
  online.goOnline();
  client.reconnectNow();
  FakeWebSocket.instances[1].open();
  await vi.advanceTimersByTimeAsync(3000);
  expect(client.isOpen).toBe(true);
  expect(FakeWebSocket.instances).toHaveLength(2);
});

it('does not revive a stale poll after reopening and losing the socket again', async () => {
  vi.useFakeTimers();
  let resolve: (value: {
    activity: string;
    state: 0;
    busy: boolean;
    sending: boolean;
    queued: null;
  }) => void = () => {};
  const fetch = vi.fn(
    () =>
      new Promise<{ activity: string; state: 0; busy: boolean; sending: boolean; queued: null }>(
        (done) => {
          resolve = done;
        },
      ),
  );
  const client = createClient({
    transitionPoll: { fetch, intervalMs: 10 },
    reconnect: { initialDelayMs: 20 },
  });
  const listener = vi.fn();
  client.on('activity_state', listener);
  client.connect();
  FakeWebSocket.instances[0].open();
  FakeWebSocket.instances[0].message(snapshotFixture);
  FakeWebSocket.instances[0].close();
  await vi.advanceTimersByTimeAsync(20);
  FakeWebSocket.instances[1].open();
  FakeWebSocket.instances[1].close();
  resolve({ activity: '-1', state: 0, busy: false, sending: false, queued: null });
  await vi.advanceTimersByTimeAsync(0);
  expect(listener).not.toHaveBeenCalled();
});

describe('opening deadline', () => {
  it('closes a stuck attempt after 10 seconds and continues health checks and retries', async () => {
    vi.useFakeTimers();
    const healthCheck = vi.fn(async () => false);
    const client = createClient({ healthCheck, reconnect: { initialDelayMs: 10 } });
    client.connect();
    const first = FakeWebSocket.instances[0];
    await vi.advanceTimersByTimeAsync(9999);
    expect(first.close).not.toHaveBeenCalled();
    await vi.advanceTimersByTimeAsync(1);
    expect(first.close).toHaveBeenCalledTimes(1);
    expect(client.stateValue).toBe('closed');
    await vi.advanceTimersByTimeAsync(10);
    expect(healthCheck).toHaveBeenCalledTimes(1);
    expect(FakeWebSocket.instances).toHaveLength(2);
    await vi.advanceTimersByTimeAsync(10020);
    expect(healthCheck).toHaveBeenCalledTimes(2);
    expect(FakeWebSocket.instances).toHaveLength(3);
  });

  it.each(['open', 'pause', 'disconnect', 'destroy'] as const)(
    'clears the opening deadline on %s',
    async (action) => {
      vi.useFakeTimers();
      const client = createClient();
      client.connect();
      const socket = FakeWebSocket.instances[0];
      if (action === 'open') socket.open();
      else client[action]();
      await vi.advanceTimersByTimeAsync(10000);
      expect(FakeWebSocket.instances).toHaveLength(1);
      if (action === 'open') {
        expect(socket.close).not.toHaveBeenCalled();
        expect(client.isOpen).toBe(true);
      } else {
        expect(socket.close).toHaveBeenCalledTimes(1);
        expect(vi.getTimerCount()).toBe(0);
      }
    },
  );
});

describe('opening failure notifications', () => {
  it.each(['error', 'close', 'timeout'] as const)('reports an opening %s once', async (failure) => {
    vi.useFakeTimers();
    const onOpenFailure = vi.fn();
    const client = createClient({ onOpenFailure });
    client.connect();
    const socket = FakeWebSocket.instances[0];
    if (failure === 'error') socket.fail();
    else if (failure === 'close') socket.close();
    else await vi.advanceTimersByTimeAsync(10000);
    expect(onOpenFailure).toHaveBeenCalledTimes(1);
    socket.close();
    expect(onOpenFailure).toHaveBeenCalledTimes(1);
  });

  it('reports a constructor failure', () => {
    const onOpenFailure = vi.fn();
    const client = createClient({
      onOpenFailure,
      socketFactory: () => {
        throw new Error('Cannot open');
      },
    });
    client.connect();
    expect(onOpenFailure).toHaveBeenCalledTimes(1);
  });

  it.each(['reconnectNow', 'disconnect', 'pause', 'destroy'] as const)(
    'does not report %s as an opening failure',
    (action) => {
      const onOpenFailure = vi.fn();
      const client = createClient({ onOpenFailure });
      client.connect();
      client[action]();
      expect(onOpenFailure).not.toHaveBeenCalled();
    },
  );

  it('does not report closing an established socket as an opening failure', () => {
    const onOpenFailure = vi.fn();
    const client = createClient({ onOpenFailure });
    client.connect();
    FakeWebSocket.instances[0].open();
    FakeWebSocket.instances[0].close();
    expect(onOpenFailure).not.toHaveBeenCalled();
  });
});
