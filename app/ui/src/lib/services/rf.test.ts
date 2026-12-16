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
  RfStoppedError,
  type RfHttp,
} from './rf';

function fakeHttp(answer: unknown = { status: 'synced' }) {
  const calls: unknown[][] = [];
  const record = (method: string, args: unknown[]) => {
    calls.push([method, ...args]);
    return answer;
  };
  const http = {
    get: vi.fn(async (...args: unknown[]) => record('GET', args)),
    post: vi.fn(async (...args: unknown[]) => record('POST', args)),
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

  it('rejects the stopped status hub_daemon answers for hub_rf, except as the status', async () => {
    const { http } = fakeHttp({ ok: true, running: false, slots: [] });

    await expect(getRfStatus(http)).resolves.toMatchObject({ running: false });
    await expect(getRemoteConfig(http, 1)).rejects.toBeInstanceOf(RfStoppedError);
    await expect(saveRemoteConfig(http, 1, {})).rejects.toBeInstanceOf(RfStoppedError);
    await expect(pushRemoteConfig(http)).rejects.toBeInstanceOf(RfStoppedError);
  });

  it('rejects a sync the Hub did not send, during an RF update', async () => {
    const { http } = fakeHttp({ status: 'ota_in_progress', ok: true });

    await expect(syncRemotes(http)).rejects.toThrow('RF OTA in progress');
  });
});
