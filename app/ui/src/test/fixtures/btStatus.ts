import type { BtStatusEvent } from '../../lib/services/types';

/** `bt_status`, docs/API.md 6.1 and 10.11. Addresses are documentation placeholders. */
export const btStatusFixture = {
  type: 'bt_status',
  seq: 20,
  ts: 1762387200,
  backend: 'btstack',
  pid: 1234,
  state: 'connecting',
  target: '11:22:33:44:55:66',
  last_button: '',
  last_seen: 0,
  remote: { connected: true, addr: '11:22:33:44:55:66' },
  host: { connected: true, addr: 'AA:BB:CC:DD:EE:FF', name: 'Media Player', pairing: false },
  pin: { state: 'none', addr: '', name: '', reason: null },
  hosts: [
    {
      addr: 'AA:BB:CC:DD:EE:01',
      name: 'Television',
      connected: false,
      paired: true,
      cid: 2,
      profile: 'keyboard',
      pages: ['media'],
      paired_pages: ['media'],
    },
    {
      addr: 'AA:BB:CC:DD:EE:FF',
      name: 'Media Player',
      connected: true,
      paired: true,
      cid: 6,
      profile: 'keyboard',
      pages: ['keyboard', 'media'],
      paired_pages: ['keyboard', 'media', 'mouse'],
    },
  ],
  ok: true,
  running: true,
  connected: true,
  pairing: false,
} satisfies BtStatusEvent;

export const btStatusStoppedFixture = {
  type: 'bt_status',
  seq: 25,
  ts: 1762387220,
  ok: true,
  running: false,
  state: 'stopped',
  connected: false,
  pairing: false,
  hosts: [],
} satisfies BtStatusEvent;
