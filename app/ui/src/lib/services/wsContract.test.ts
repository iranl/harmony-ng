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
      expect(Object.values(store.deviceStates)).toEqual(JSON.parse(snapshotRaw).device_state);
      for (const line of raw.trim().split('\n')) {
        const frame: unknown = JSON.parse(line);
        // docs/API.md 10.13f: the changed entries, each whole, replace the device's state.
        if (isRecord(frame) && frame.type === 'device_state' && Array.isArray(frame.devices)) {
          socket.message(line);
          for (const entry of frame.devices as { device: string; removed?: true }[]) {
            expect(store.deviceStates[entry.device]).toEqual(entry.removed ? undefined : entry);
          }
          expect(store.lastSeq).toBe(frame.seq);
          continue;
        }
        // docs/API.md 14: the app has no use for this event and leaves it out.
        if (isRecord(frame) && frame.type === 'device_command') {
          const { activityProgress, lastSeq } = store;
          socket.message(line);
          expect(store.activityProgress).toBe(activityProgress);
          expect(store.lastSeq).toBe(lastSeq);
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
