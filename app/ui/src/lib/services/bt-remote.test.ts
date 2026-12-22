import { describe, expect, it } from 'vitest';
import { mockHubHttp } from '../../test/mock-hub-http';
import {
  getBtRemoteMap,
  getBtRemoteStatus,
  pairBtRemote,
  saveBtRemoteMap,
  startBtRemoteScan,
  stopBtRemoteScan,
  unpairBtRemote,
} from './bt-remote';
import type { BtRemoteMap } from './types';

const map: BtRemoteMap = {
  remote: { name: 'Homatics B25', bdaddr: '' },
  activities: { '-1': { power: { action: 'activity_stop' } } },
};

const hub = () =>
  mockHubHttp(
    async (path: string) => (path === '/api/remote-mapping' ? map : { state: 'idle' }),
    async () => ({ ok: true }),
  );

describe('Bluetooth remote service', () => {
  it('reads the status and the map', async () => {
    const http = hub();
    await expect(getBtRemoteStatus(http)).resolves.toEqual({ state: 'idle' });
    await expect(getBtRemoteMap(http)).resolves.toBe(map);
    expect(http.get.mock.calls).toEqual([['/api/remote-status'], ['/api/remote-mapping']]);
  });

  it('scans, stops, pairs, unpairs and saves', async () => {
    const http = hub();
    await startBtRemoteScan(http);
    await stopBtRemoteScan(http);
    await pairBtRemote(http, '11:22:33:44:55:66');
    await unpairBtRemote(http);
    await saveBtRemoteMap(http, map);
    expect(http.post.mock.calls).toEqual([
      ['/api/remote-scan'],
      ['/api/remote-scan-stop'],
      ['/api/remote-pair', { bdaddr: '11:22:33:44:55:66' }],
      ['/api/remote-unpair'],
      ['/api/remote-mapping-save', map],
    ]);
  });
});
