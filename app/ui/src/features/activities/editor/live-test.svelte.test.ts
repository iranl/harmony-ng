import { afterEach, describe, expect, it, vi } from 'vitest';
import { SnackbarService } from '../../../lib/components/snackbar.svelte.js';
import type { ActivitiesHttp } from '../../../lib/services/activities';
import { HubError } from '../../../lib/services/http';
import { appLiveTest, LiveTest } from './live-test.svelte';

const steps = [{ type: 'Command', deviceId: '1', command: 'PowerOn' }];

function setup(answer: () => Promise<unknown>) {
  const http = { get: vi.fn(), post: vi.fn(answer) };
  const snackbar = new SnackbarService();
  return { http, snackbar, test: new LiveTest(http as unknown as ActivitiesHttp, snackbar) };
}

describe('LiveTest', () => {
  afterEach(() => vi.useRealTimers());

  it('sends the steps and says the Hub ran them', async () => {
    const { http, snackbar, test } = setup(async () => ({ ok: true, executed: 1 }));

    await test.run(steps);

    expect(http.post).toHaveBeenCalledExactlyOnceWith(
      '/api/activity-test-sequence',
      { steps },
      { timeoutMs: 12000 + 10000 },
    );
    expect(snackbar.current?.message).toBe('The Hub ran the steps.');
    expect(test.running).toBe(false);
  });

  it('runs one test at a time, whichever sequence asks', async () => {
    let answer: (value: unknown) => void = () => undefined;
    const { http, test } = setup(() => new Promise((resolve) => (answer = resolve)));

    const first = test.run(steps);
    expect(test.running).toBe(true);
    await test.run([{ type: 'Delay', delay: 500 }]);
    expect(http.post).toHaveBeenCalledOnce();

    answer({ ok: true, executed: 1 });
    await first;
    expect(test.running).toBe(false);
  });

  it('sends nothing for an empty sequence', async () => {
    const { http, test } = setup(async () => ({ ok: true, executed: 0 }));

    await test.run([]);
    expect(http.post).not.toHaveBeenCalled();
  });

  it('says why the Hub refused, and can be run again', async () => {
    const { http, snackbar, test } = setup(async () => {
      throw new HubError('http', 'Too many steps (limit 64)');
    });

    await test.run(steps);
    expect(snackbar.current?.message).toBe('The test did not run: Too many steps (limit 64)');
    expect(test.running).toBe(false);

    await test.run(steps);
    expect(http.post).toHaveBeenCalledTimes(2);
  });

  it.each([
    ['did not answer in time', new HubError('timeout', 'The Hub did not answer within 22000 ms')],
    ['dropped the connection', new HubError('network', 'Cannot reach the Hub')],
  ])('says the Hub may still be sending when it %s', async (_, error) => {
    const { snackbar, test } = setup(async () => {
      throw error;
    });

    void test.run(steps);
    await vi.waitFor(() =>
      expect(snackbar.current?.message).toBe(
        'No answer from the Hub: it may still be sending the steps. “Test live” comes back once they would be over.',
      ),
    );
  });

  it('allows no second test without an answer until the first would be over', async () => {
    vi.useFakeTimers();
    const { http, test } = setup(async () => {
      await new Promise((done) => setTimeout(done, 5000));
      throw new HubError('network', 'Cannot reach the Hub');
    });

    const first = test.run(steps);
    // The connection drops 5 s in; the steps may run up to 22 s from the start.
    expect(test.waiting).toBe(false);
    await vi.advanceTimersByTimeAsync(5000);
    expect(test.running).toBe(true);
    expect(test.waiting).toBe(true);
    await test.run(steps);
    expect(http.post).toHaveBeenCalledOnce();

    await vi.advanceTimersByTimeAsync(16999);
    expect(test.running).toBe(true);
    await vi.advanceTimersByTimeAsync(1);
    await first;
    expect(test.running).toBe(false);
    expect(test.waiting).toBe(false);
  });

  it('is one for the whole app', () => {
    expect(appLiveTest()).toBe(appLiveTest());
  });

  it('keeps one test per Hub, and tells its answer only on that Hub', async () => {
    let hub = 'http://a';
    const answers: Array<(value: unknown) => void> = [];
    const http = { get: vi.fn(), post: vi.fn(() => new Promise((done) => answers.push(done))) };
    const snackbar = new SnackbarService();
    const test = new LiveTest(http as unknown as ActivitiesHttp, snackbar, () => hub);

    const onA = test.run(steps);
    expect(test.running).toBe(true);
    // Another Hub: nothing runs there, so its button is on and a test can start.
    hub = 'http://b';
    expect(test.running).toBe(false);
    const onB = test.run(steps);
    expect(http.post).toHaveBeenCalledTimes(2);

    answers[0]!({ ok: true });
    await onA;
    expect(snackbar.current).toBeNull();
    // Back on A while B still runs: A is free again, B is not.
    hub = 'http://a';
    expect(test.running).toBe(false);
    hub = 'http://b';
    expect(test.running).toBe(true);
    answers[1]!({ ok: true });
    await onB;
    expect(snackbar.current?.message).toBe('The Hub ran the steps.');
  });
});
