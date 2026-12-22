import { describe, expect, it } from 'vitest';
import {
  canRevertToStock,
  getHubStatus,
  getLogs,
  kernelRelease,
  loadAverages,
  rebootHub,
  revertToStock,
  setLogLevel,
  setServiceEnabled,
} from './system';
import { mockHubHttp } from '../../test/mock-hub-http';

const KERNEL_6 =
  'Linux version 6.18.65-harmony (harmony@harmony-ng) (mips-linux-gnu-gcc 12.4.0) #1 Thu Dec 10 2026';
const KERNEL_STOCK = 'Linux version 2.6.31 (logitech@build) (gcc version 4.3.3) #1 Mon Jan 1 2018';

describe('system requests', () => {
  it('sends the requests of docs/API.md 1.1, 1.6, 1.7 and 1.10', async () => {
    const http = mockHubHttp(
      async () => ({}),
      async () => ({}),
    );
    await getHubStatus(http);
    await getHubStatus(http, { auth: false, timeoutMs: 1500 });
    await setServiceEnabled(http, 'rf', false);
    await setServiceEnabled(http, 'bt', true);
    await getLogs(http, 'btstack');
    await setLogLevel(http, 3);
    await rebootHub(http);
    await revertToStock(http);
    expect(http.get.mock.calls).toEqual([
      ['/api/status', {}],
      ['/api/status', { auth: false, timeoutMs: 1500 }],
      ['/api/logs?source=btstack'],
    ]);
    expect(http.post.mock.calls).toEqual([
      ['/api/services/rf-toggle', { enable: false }],
      ['/api/services/bt-toggle', { enable: true }],
      ['/api/system-action', { action: 'log_level', logLevel: 3 }],
      ['/api/system-action', { action: 'reboot' }],
      ['/api/system-action', { action: 'factory_reset', confirm: 'RESET' }],
    ]);
  });
});

describe('system info', () => {
  it('offers the revert to stock on the stock kernel only', () => {
    expect(canRevertToStock(KERNEL_STOCK)).toBe(true);
    expect(canRevertToStock(KERNEL_6)).toBe(false);
    expect(canRevertToStock('')).toBe(false);
  });

  it('keeps the kernel release and the three load averages', () => {
    expect(kernelRelease(KERNEL_6)).toBe('6.18.65-harmony');
    expect(kernelRelease('custom')).toBe('custom');
    expect(loadAverages('0.18 0.19 0.18 1/52 4897')).toBe('0.18 0.19 0.18');
  });
});
