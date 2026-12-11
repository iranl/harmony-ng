import { describe, expect, it, vi } from 'vitest';
import type { BtStatus, RfSlot, RfStatus } from '../../lib/services/types';
import {
  activeSlots,
  bdPhase,
  BD_SEARCH_MS,
  bleConnected,
  bleFound,
  blePhase,
  BLE_SCAN_MS,
  createAddRemoteApi,
  harmonyPhase,
  hasPs3Host,
  RF_WINDOW_MS,
  slotLabel,
  START_GRACE_MS,
} from './add-remote';

const REMOTE = '00:66:77:88:99:AA';

function bt(extra: Partial<BtStatus> = {}): BtStatus {
  return { ok: true, running: true, connected: false, pairing: false, hosts: [], ...extra };
}

function rf(slots: Partial<RfSlot>[], pairing_active = true): RfStatus {
  return {
    ok: true,
    running: true,
    pairing_active,
    slots: slots.map((slot, index) => ({ slot: index + 1, active: false, ...slot })),
  };
}

describe('createAddRemoteApi', () => {
  it('sends each flow to its Hub route', async () => {
    const http = { get: vi.fn().mockResolvedValue({}), post: vi.fn().mockResolvedValue({}) };
    const api = createAddRemoteApi(http);

    await api.startBd();
    await api.forgetBd();
    await api.startHarmony();
    await api.stopHarmony();
    await api.startBleScan();
    await api.pairBle(REMOTE);
    await api.btStatus();

    expect(http.post.mock.calls).toEqual([
      ['/api/bt-bd-remote', { action: 'pair' }],
      ['/api/bt-bd-remote', { action: 'forget' }],
      ['/api/rf/pair'],
      ['/api/rf/stop-pair'],
      ['/api/remote-scan'],
      ['/api/remote-pair', { bdaddr: REMOTE }],
    ]);
    expect(http.get).toHaveBeenCalledWith('/api/bt-status');
  });
});

describe('harmonyPhase', () => {
  it('finds the slot that gained a remote', () => {
    const before = activeSlots(rf([{ active: true }, {}]));
    const after = rf([{ active: true }, { active: true, model_name: 'Harmony Ultimate' }]);

    const phase = harmonyPhase(after, before, 5000);

    expect(phase.kind).toBe('paired');
    expect(phase.kind === 'paired' && slotLabel(phase.slot)).toBe('Harmony Ultimate');
  });

  it('waits through a stale first status, then ends when the window closes', () => {
    const closed = rf([{}], false);
    expect(harmonyPhase(closed, [], START_GRACE_MS - 1).kind).toBe('waiting');
    expect(harmonyPhase(closed, [], START_GRACE_MS).kind).toBe('ended');
    expect(harmonyPhase(rf([{}]), [], RF_WINDOW_MS).kind).toBe('ended');
  });
});

describe('bdPhase', () => {
  it('searches while the Hub says so', () => {
    const status = bt({ bd_remote: { addr: '', connected: false, pairing: true } });
    expect(bdPhase(status, '', 6000).kind).toBe('searching');
    expect(bdPhase(bt(), '', 1000).kind).toBe('searching');
  });

  it('reports a new remote as registered', () => {
    const status = bt({ bd_remote: { addr: REMOTE, connected: true, pairing: false } });
    expect(bdPhase(status, '', 9000)).toEqual({ kind: 'registered', addr: REMOTE });
  });

  it('tells a failed search from a new registration of the same remote', () => {
    const idle = bt({ bd_remote: { addr: REMOTE, connected: false, pairing: false } });
    const linked = bt({ bd_remote: { addr: REMOTE, connected: true, pairing: false } });
    expect(bdPhase(idle, REMOTE.toLowerCase(), 12000).kind).toBe('not_found');
    expect(bdPhase(linked, REMOTE, 12000).kind).toBe('registered');
  });

  it('gives up when the search never ends', () => {
    const stuck = bt({ bd_remote: { addr: '', connected: false, pairing: true } });
    expect(bdPhase(stuck, '', BD_SEARCH_MS).kind).toBe('not_found');
  });

  it('needs a paired PS3 host', () => {
    expect(hasPs3Host(bt())).toBe(false);
    const hosts = [
      { addr: '00:11:22:33:44:55', name: 'PS3', connected: false, paired: true, profile: 'ps3' },
    ];
    expect(hasPs3Host(bt({ hosts }))).toBe(true);
  });
});

describe('BLE remotes', () => {
  it('lists each remote once, by either address field', () => {
    const found = bleFound({
      devices: [
        { addr: '11:22:33:44:55:66', name: 'B25' },
        { addr: '', bdaddr: '11:22:33:44:55:66' },
        { addr: '', bdaddr: 'aa:bb:cc:dd:ee:ff' },
      ],
    });
    expect(found.map((device) => device.addr)).toEqual(['11:22:33:44:55:66', 'AA:BB:CC:DD:EE:FF']);
  });

  it('scans, then reports what it found or nothing', () => {
    expect(blePhase({ scanning: true }, 4000).kind).toBe('scanning');
    expect(blePhase({ scanning: false }, 9000).kind).toBe('none');
    expect(blePhase({ scanning: true, devices: [{ addr: 'X' }] }, BLE_SCAN_MS).kind).toBe('found');
  });

  it('counts the pinned remote as paired once it connects', () => {
    const status = { remote: { connected: true, addr: '11:22:33:44:55:66' } };
    expect(bleConnected(status, '11:22:33:44:55:66')).toBe(true);
    expect(bleConnected(status, 'AA:BB:CC:DD:EE:FF')).toBe(false);
  });
});
