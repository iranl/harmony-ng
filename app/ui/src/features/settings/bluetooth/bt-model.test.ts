import { describe, expect, it } from 'vitest';
import { btStatusFixture, btStatusStoppedFixture } from '../../../test/fixtures/btStatus';
import { inventoryFixture } from '../../../test/fixtures/inventory';
import type { BtHost, BtStatus, Device } from '../../../lib/services/types';
import {
  allowedPages,
  canReceiveTyping,
  hasAddress,
  hostConnected,
  hostPages,
  hostState,
  linkState,
  linkedDevices,
  pairingTargets,
  parsePin,
  samePages,
  statusChanges,
  togglePage,
} from './bt-model';

const [television, mediaPlayer] = btStatusFixture.hosts;
const devices = inventoryFixture.devices as Device[];

describe('Bluetooth hosts', () => {
  it('offers only paired hosts with a usable keyboard page, even when disconnected', () => {
    expect(canReceiveTyping(undefined)).toBe(false);
    expect(canReceiveTyping({ ...mediaPlayer, paired: false })).toBe(false);
    expect(canReceiveTyping({ ...mediaPlayer, profile: 'ps3' })).toBe(false);
    expect(canReceiveTyping({ ...mediaPlayer, paired_pages: ['media'] })).toBe(false);
    expect(canReceiveTyping({ ...mediaPlayer, pages: ['media'] })).toBe(false);
    expect(canReceiveTyping({ ...mediaPlayer, connected: false })).toBe(true);
  });

  it('treats the zero address as none', () => {
    expect(hasAddress('00:00:00:00:00:00')).toBe(false);
    expect(hasAddress('')).toBe(false);
    expect(hasAddress(undefined)).toBe(false);
    expect(hasAddress('AA:BB:CC:DD:EE:FF')).toBe(true);
  });

  it('finds the devices linked to a host, by bdaddr or the older btHost, in any case', () => {
    const linked: Device[] = [
      { id: 'a', name: 'A', type: 'BT', commands: [], bdaddr: 'aa:bb:cc:dd:ee:01' },
      { id: 'b', name: 'B', type: 'BT', commands: [], btHost: 'AA:BB:CC:DD:EE:01' },
      { id: 'c', name: 'C', type: 'BT', commands: [], bdaddr: 'AA:BB:CC:DD:EE:02' },
    ];
    expect(linkedDevices('AA:BB:CC:DD:EE:01', linked).map((device) => device.id)).toEqual([
      'a',
      'b',
    ]);
  });

  it('says whether a host is connected, paired, or known without a link key', () => {
    expect(hostState(mediaPlayer)).toBe('connected');
    expect(hostState(television)).toBe('paired');
    expect(hostState({ ...television, paired: false })).toBe('no_key');
  });

  it('says whether the Hub is connected to a host, from the host list or the active host', () => {
    const status = btStatusFixture as BtStatus;
    expect(hostConnected(status, 'aa:bb:cc:dd:ee:ff')).toBe(true);
    expect(hostConnected(status, 'AA:BB:CC:DD:EE:01')).toBe(false);
    const active = { ...status, hosts: [] };
    expect(hostConnected(active, 'AA:BB:CC:DD:EE:FF')).toBe(true);
    expect(hostConnected(status, '00:00:00:00:00:00')).toBe(false);
    expect(hostConnected(null, 'AA:BB:CC:DD:EE:FF')).toBe(false);
  });

  it('gives the keyboard link state', () => {
    expect(linkState(btStatusFixture)).toBe('connected');
    expect(linkState({ ...btStatusFixture, host: null, pairing: true })).toBe('pairing');
    expect(linkState(btStatusStoppedFixture)).toBe('disconnected');
    expect(linkState(null)).toBe('disconnected');
  });

  it('reads the pages of a host, every page when it reports none', () => {
    const bare: BtHost = { addr: 'AA:BB:CC:DD:EE:03', name: 'PC', connected: false };
    expect(hostPages(mediaPlayer)).toEqual(['keyboard', 'media']);
    expect(hostPages(bare)).toEqual(['keyboard', 'media', 'mouse']);
    expect(allowedPages(television)).toEqual(['media']);
    expect(allowedPages(bare)).toEqual(['keyboard', 'media', 'mouse']);
  });

  it('compares and toggles pages in the Hub order', () => {
    expect(samePages(['media', 'keyboard'], ['keyboard', 'media'])).toBe(true);
    expect(samePages(['media'], ['keyboard', 'media'])).toBe(false);
    expect(togglePage(['media'], 'keyboard', true)).toEqual(['keyboard', 'media']);
    expect(togglePage(['keyboard', 'media'], 'keyboard', false)).toEqual(['media']);
  });

  it('accepts 1 to 16 digits for a PIN, spaces dropped', () => {
    expect(parsePin(' 12 34 ')).toBe('1234');
    expect(parsePin('0000')).toBe('0000');
    expect(parsePin('')).toBeNull();
    expect(parsePin('12a4')).toBeNull();
    expect(parsePin('12345678901234567')).toBeNull();
  });

  it('lists the Bluetooth devices first for pairing', () => {
    const { bluetooth, other } = pairingTargets(devices);
    expect(bluetooth.map((device) => device.name)).toEqual(['Media Player']);
    expect(other.map((device) => device.name)).toEqual(['TV', 'Projector', 'Receiver', 'Lamp']);
  });
});

describe('statusChanges', () => {
  const base: BtStatus = { ...btStatusFixture, pairing: false };

  it('logs nothing for the first status or an unchanged one', () => {
    expect(statusChanges(null, base)).toEqual([]);
    expect(statusChanges(base, { ...base })).toEqual([]);
  });

  it('logs the service, pairing mode and the BLE remote', () => {
    expect(statusChanges(btStatusStoppedFixture, { ...base, remote: null })).toEqual([
      { key: 'bt.log_started' },
      { key: 'bt.log_host_added', params: { name: 'Television' } },
      { key: 'bt.log_host_added', params: { name: 'Media Player' } },
      { key: 'bt.log_host_connected', params: { name: 'Media Player' } },
    ]);
    expect(statusChanges(base, { ...base, pairing: true, remote: { connected: false } })).toEqual([
      { key: 'bt.log_pairing_on' },
      { key: 'bt.log_remote_disconnected' },
    ]);
  });

  it('logs hosts that connect, disconnect or go away', () => {
    const after: BtStatus = {
      ...base,
      hosts: [{ ...television, connected: true }],
    };
    expect(statusChanges(base, after)).toEqual([
      { key: 'bt.log_host_connected', params: { name: 'Television' } },
      { key: 'bt.log_host_removed', params: { name: 'Media Player' } },
    ]);
  });

  it('logs the PIN requests by host name, never a code', () => {
    const waiting: BtStatus = {
      ...base,
      pin: { state: 'waiting', addr: 'AA:BB:CC:DD:EE:02', name: 'PlayStation 3', reason: null },
    };
    expect(statusChanges(base, waiting)).toEqual([
      { key: 'bt.log_pin_waiting', params: { name: 'PlayStation 3' } },
    ]);
    expect(
      statusChanges(waiting, {
        ...waiting,
        pin: { ...waiting.pin!, state: 'required', reason: 'wrong_pin' },
      }),
    ).toEqual([{ key: 'bt.log_pin_wrong', params: { name: 'PlayStation 3' } }]);
    expect(
      statusChanges(base, {
        ...base,
        pin: { state: 'required', addr: 'AA:BB:CC:DD:EE:02', name: '', reason: 'default_refused' },
      }),
    ).toEqual([{ key: 'bt.log_pin_refused', params: { name: 'AA:BB:CC:DD:EE:02' } }]);
  });
});
