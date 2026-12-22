import { describe, expect, it } from 'vitest';
import type { BtRemoteStatus } from '../../../lib/services/types';
import { foundRemotes, pinnedAddress, remoteLink, stateKey } from './b25-status';

describe('B25 status', () => {
  it('takes the pinned address from the status, else from the map', () => {
    const map = { remote: { name: 'Homatics B25', bdaddr: '11:22:33:44:55:66' } };
    expect(pinnedAddress({ bdaddr: '11:22:33:44:55:77' }, map)).toBe('11:22:33:44:55:77');
    expect(pinnedAddress({ state: 'idle' }, map)).toBe('11:22:33:44:55:66');
    expect(pinnedAddress(null, { remote: { bdaddr: '' } })).toBe('');
    expect(pinnedAddress({ bdaddr: '00:00:00:00:00:00' }, null)).toBe('');
  });

  it('says whether the remote is connected, only paired, or not paired', () => {
    expect(remoteLink({ remote: { connected: true } }, '11:22:33:44:55:66')).toBe('connected');
    expect(remoteLink({ remote: { connected: false } }, '11:22:33:44:55:66')).toBe('paired');
    expect(remoteLink(null, '')).toBe('none');
  });

  it('names the known states', () => {
    expect(stateKey('ready')).toBe('b25.state_ready');
    expect(stateKey('warming')).toBeUndefined();
    expect(stateKey(undefined)).toBeUndefined();
  });

  it('lists the remotes found with an address, strongest first', () => {
    const status: BtRemoteStatus = {
      scanning: false,
      devices: [
        { addr: '11:22:33:44:55:01', name: 'B25', rssi: -80 },
        { bdaddr: '11:22:33:44:55:02', rssi: -50 },
        { name: 'No address' },
        { addr: '11:22:33:44:55:03', name: 'Far' },
      ],
    };
    expect(foundRemotes(status)).toEqual([
      { addr: '11:22:33:44:55:02', name: '', rssi: -50 },
      { addr: '11:22:33:44:55:01', name: 'B25', rssi: -80 },
      { addr: '11:22:33:44:55:03', name: 'Far', rssi: undefined },
    ]);
    expect(foundRemotes(null)).toEqual([]);
  });
});
