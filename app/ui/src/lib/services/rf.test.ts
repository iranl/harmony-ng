import { describe, expect, it, vi } from 'vitest';
import {
  getRemoteConfig,
  getRfStatus,
  getServices,
  pairRemote,
  pullRemoteConfig,
  pushRemoteConfig,
  saveRemoteConfig,
  setRfService,
  sleepRemote,
  startRemoteUpdate,
  stopPairing,
  syncRemotes,
  unpairRemote,
  wakeRemote,
  type RfHttp,
} from './rf';

function fakeHttp() {
  const calls: unknown[][] = [];
  const http = {
    get: vi.fn(async (...args: unknown[]) => void calls.push(['GET', ...args])),
    post: vi.fn(async (...args: unknown[]) => void calls.push(['POST', ...args])),
  };
  return { http: http as unknown as RfHttp, calls };
}

describe('rf service', () => {
  it('uses the methods and paths of docs/API.md 7', async () => {
    const { http, calls } = fakeHttp();
    await getRfStatus(http);
    await getServices(http);
    await setRfService(http, true);
    await pairRemote(http, 3);
    await stopPairing(http);
    await unpairRemote(http, 2);
    await unpairRemote(http, 0);
    await wakeRemote(http, 1);
    await sleepRemote(http, 1);
    await syncRemotes(http);
    await pushRemoteConfig(http);
    await pullRemoteConfig(http, 4);
    await getRemoteConfig(http, 5);
    await saveRemoteConfig(http, 6, { brightness: 3 });
    await startRemoteUpdate(http, 1);

    expect(calls).toEqual([
      ['GET', '/api/rf/status'],
      ['GET', '/api/services'],
      ['POST', '/api/services/rf-toggle', { enable: true }],
      ['POST', '/api/rf/pair?slot=3'],
      ['POST', '/api/rf/stop-pair'],
      ['POST', '/api/rf/unpair?slot=2'],
      ['POST', '/api/rf/unpair?slot=0'],
      ['POST', '/api/rf/wake?slot=1'],
      ['POST', '/api/rf/sleep?slot=1'],
      // hub_rf answers a POST /api/rf/sync with the status and does nothing.
      ['GET', '/api/rf/sync'],
      ['POST', '/api/rf/push-config'],
      ['POST', '/api/rf/pull-config?slot=4'],
      ['GET', '/api/rf/remote-config?slot=5'],
      ['POST', '/api/rf/remote-config?slot=6', { brightness: 3 }, { timeoutMs: 20000 }],
      ['POST', '/api/rf/ota-start?slot=1'],
    ]);
  });
});
