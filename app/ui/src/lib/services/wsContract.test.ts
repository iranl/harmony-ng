import { afterEach, describe, expect, it } from 'vitest';
import snapshotRaw from '../../../../../tests/fixtures/ha/snapshot.json?raw';
import { FakeWebSocket } from '../../test/fixtures/fakeWebSocket';
import { isRecord } from '../util/guards';
import { HubStore } from './hub.svelte';

const streams = import.meta.glob<string>('../../../../../tests/fixtures/ha/ws_*.ndjson', {
  query: '?raw',
  import: 'default',
  eager: true,
});
const fields = {
  activity_state: 'activityState',
  activity_progress: 'activityProgress',
  button: 'lastButton',
  config_changed: 'configChanged',
  update_state: 'updateState',
  ir_capture: 'irCapture',
  ir_received: 'irReceived',
} as const satisfies Record<string, keyof HubStore>;
/**
 * Recorded events the app does not consume yet. Each is still replayed and must leave the store
 * as it was; any other event without a field above fails the test.
 * - `device_state`: docs/API.md 13.5 (entries that changed, or `{"device", "removed": true}`).
 */
const notConsumed: readonly string[] = ['device_state'];

let store: HubStore | undefined;
afterEach(() => {
  store?.dispose();
  FakeWebSocket.reset();
});

describe('recorded hub_daemon contract', () => {
  it.each(Object.entries(streams))(
    'replays %s through the socket client and store',
    (_path, raw) => {
      store = new HubStore({
        webSocketUrl: 'ws://hub.example/ws',
        socketFactory: (url) => new FakeWebSocket(url),
        visibility: null,
      });
      store.start();
      const socket = FakeWebSocket.instances[0];
      socket.open();
      socket.message(snapshotRaw);
      expect(store.snapshot).toEqual(JSON.parse(snapshotRaw));
      expect(store.rfStatus?.slots[0].gestures).toBe(false);
      expect(store.mqttStatus).not.toHaveProperty('v2');
      for (const line of raw.trim().split('\n')) {
        const frame: unknown = JSON.parse(line);
        if (isRecord(frame) && typeof frame.type === 'string' && notConsumed.includes(frame.type)) {
          const s = store;
          const view = () => ({
            snapshot: s.snapshot,
            lastSeq: s.lastSeq,
            ...Object.fromEntries(Object.values(fields).map((f) => [f, s[f]])),
          });
          const before: unknown = JSON.parse(JSON.stringify(view()));
          socket.message(line);
          expect(view()).toEqual(before);
          continue;
        }
        if (!isRecord(frame) || typeof frame.type !== 'string' || !(frame.type in fields)) {
          throw new Error('Unmapped recorded event');
        }
        socket.message(line);
        const field = fields[frame.type as keyof typeof fields];
        expect(store[field]).toEqual(frame);
        expect(store.lastSeq).toBe(frame.seq);
      }
    },
  );
});
