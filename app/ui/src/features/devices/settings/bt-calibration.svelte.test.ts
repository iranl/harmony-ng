import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';
import type { BtStatus } from '../../../lib/services/types';
import { btStatusFixture } from '../../../test/fixtures/btStatus';
import { mockHubHttp } from '../../../test/mock-hub-http';
import { BtCalibration, CALIBRATION_TIMEOUT_MS, suggestedDelay } from './bt-calibration.svelte';

const ADDR = 'AA:BB:CC:DD:EE:01';

/** The status with the host at ADDR connected or not. */
function status(connected: boolean): BtStatus {
  const fixture = btStatusFixture as BtStatus;
  return {
    ...fixture,
    hosts: fixture.hosts.map((host) => (host.addr === ADDR ? { ...host, connected } : host)),
  };
}

function hub(post: (path: string) => Promise<unknown> = async () => ({ ok: true })) {
  let connected = false;
  const http = mockHubHttp(async () => status(connected), post);
  return { http, connect: () => (connected = true) };
}

beforeEach(() => vi.useFakeTimers());
afterEach(() => vi.useRealTimers());

describe('suggestedDelay', () => {
  it('rounds up the tenths shown, then adds a second', () => {
    expect([0, 40, 4040, 4300, 4960, 5000].map(suggestedDelay)).toEqual([1, 1, 5, 6, 6, 6]);
  });

  it('never suggests more than the 60 s the field takes', () => {
    expect([59049, 59500, CALIBRATION_TIMEOUT_MS].map(suggestedDelay)).toEqual([60, 60, 60]);
  });
});

describe('BtCalibration', () => {
  it('sends the wake command, asks for a reconnect, and times the connection', async () => {
    const { http, connect } = hub();
    const calibration = new BtCalibration(http);

    await calibration.start({
      addr: ADDR,
      trigger: { deviceId: '2001', command: { name: 'PowerOn' } },
    });
    expect(http.post.mock.calls).toEqual([
      ['/api/ir-send', { deviceId: '2001', command: 'PowerOn', live: true }],
      ['/api/bt/reconnect', { target: ADDR, duration: 60, delay: 0 }],
    ]);
    expect(calibration.phase).toBe('running');

    await vi.advanceTimersByTimeAsync(3000);
    expect(calibration.phase).toBe('running');
    connect();
    await vi.advanceTimersByTimeAsync(1000);

    expect(calibration.phase).toBe('done');
    expect(calibration.elapsedMs).toBeGreaterThanOrEqual(3000);
    expect(calibration.elapsedMs).toBeLessThanOrEqual(3500);
    expect(calibration.suggested).toBe(5);
    // Done: the status is read no more.
    const reads = http.get.mock.calls.length;
    await vi.advanceTimersByTimeAsync(2000);
    expect(http.get.mock.calls.length).toBe(reads);
  });

  it('still measures when the wake command fails, and says why', async () => {
    const { http } = hub(async (path) => {
      if (path === '/api/ir-send') throw new Error('No such command');
      return { ok: true };
    });
    const calibration = new BtCalibration(http);

    await calibration.start({ addr: ADDR, trigger: { deviceId: '2001', command: { name: 'X' } } });

    expect(calibration.phase).toBe('running');
    expect(calibration.error).toBe('No such command');
  });

  it('asks for no reconnect when it is stopped while the wake command is on its way', async () => {
    let sent: () => void = () => undefined;
    const { http } = hub((path) =>
      path === '/api/ir-send'
        ? new Promise((resolve) => (sent = () => resolve({ ok: true })))
        : Promise.resolve({ ok: true }),
    );
    const calibration = new BtCalibration(http);

    const started = calibration.start({
      addr: ADDR,
      trigger: { deviceId: '2001', command: { name: 'PowerOn' } },
    });
    calibration.stop();
    sent();
    await started;

    expect(http.post.mock.calls.map(([path]) => path)).toEqual(['/api/ir-send']);
    expect(calibration.phase).toBe('idle');
  });

  it('keeps no error of a wake command that fails after the measure was stopped', async () => {
    let failed: () => void = () => undefined;
    const { http } = hub((path) =>
      path === '/api/ir-send'
        ? new Promise((_, reject) => (failed = () => reject(new Error('No such command'))))
        : Promise.resolve({ ok: true }),
    );
    const calibration = new BtCalibration(http);

    const started = calibration.start({
      addr: ADDR,
      trigger: { deviceId: '2001', command: { name: 'X' } },
    });
    calibration.stop();
    failed();
    await started;

    expect(calibration.error).toBe('');
  });

  it('starts no timing when it is stopped while the reconnect request is on its way', async () => {
    let answered: () => void = () => undefined;
    const { http } = hub(() => new Promise((resolve) => (answered = () => resolve({ ok: true }))));
    const calibration = new BtCalibration(http);

    const started = calibration.start({ addr: ADDR });
    calibration.stop();
    answered();
    await started;
    await vi.advanceTimersByTimeAsync(2000);

    expect(http.get).not.toHaveBeenCalled();
    expect(calibration.elapsedMs).toBe(0);
  });

  it('fails when the Hub refuses the reconnect', async () => {
    const { http } = hub(async () => {
      throw new Error('Bluetooth is off');
    });
    const calibration = new BtCalibration(http);

    await calibration.start({ addr: ADDR });

    expect(calibration.phase).toBe('failed');
    expect(calibration.error).toBe('Bluetooth is off');
  });

  it('gives up after a minute without a connection', async () => {
    const { http } = hub();
    const calibration = new BtCalibration(http);

    await calibration.start({ addr: ADDR });
    await vi.advanceTimersByTimeAsync(CALIBRATION_TIMEOUT_MS);

    expect(calibration.phase).toBe('timeout');
  });

  it('stops when cancelled, a late answer changing nothing', async () => {
    const { http, connect } = hub();
    const calibration = new BtCalibration(http);

    await calibration.start({ addr: ADDR });
    calibration.stop();
    connect();
    await vi.advanceTimersByTimeAsync(2000);

    expect(calibration.phase).toBe('idle');
  });
});
