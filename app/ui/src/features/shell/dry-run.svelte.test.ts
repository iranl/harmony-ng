import { describe, expect, it, vi } from 'vitest';
import { HubError } from '../../lib/services/http';
import type { HubSettings } from '../../lib/services/types';
import { hubSettingsFixture } from '../../test/fixtures/settings';
import { DryRunState, type DryRunHttp } from './dry-run.svelte';

const settings = (dryRun: boolean): HubSettings => ({ ...hubSettingsFixture, dry_run: dryRun });

/** Each call answers with the next promise its test gives, or the Hub's settings. */
function fakeHttp(dryRun = true) {
  const http = {
    get: vi.fn(async () => settings(dryRun)),
    post: vi.fn(async (_path: string, body: { dry_run: boolean }) => settings(body.dry_run)),
  };
  return { http, state: new DryRunState(http as unknown as DryRunHttp) };
}

function deferred<T>() {
  let resolve: (value: T) => void = () => {};
  const promise = new Promise<T>((done) => (resolve = done));
  return { promise, resolve };
}

describe('DryRunState', () => {
  it('reads the dry run from the Hub settings', async () => {
    const { http, state } = fakeHttp();

    await state.read();

    expect(http.get).toHaveBeenCalledWith('/api/settings');
    expect(state.active).toBe(true);
  });

  it('keeps what it knows when the Hub is out of reach', async () => {
    const { http, state } = fakeHttp();
    await state.read();
    http.get.mockRejectedValueOnce(new HubError('network', 'Failed to fetch'));

    await state.read();

    expect(state.active).toBe(true);
  });

  it('ignores an answer older than the last one', async () => {
    const { http, state } = fakeHttp();
    const first = deferred<HubSettings>();
    http.get.mockReturnValueOnce(first.promise);

    const slow = state.read();
    await state.read();
    first.resolve(settings(false));
    await slow;

    expect(state.active).toBe(true);
  });

  it('turns it off on the Hub', async () => {
    const { http, state } = fakeHttp();
    await state.read();

    expect(await state.turnOff()).toBe(true);

    expect(http.post).toHaveBeenCalledExactlyOnceWith('/api/settings', { dry_run: false });
    expect([state.active, state.failed]).toEqual([false, false]);
  });

  it('says so when it could not turn it off, until the dry run is off', async () => {
    const { http, state } = fakeHttp();
    await state.read();
    http.post.mockRejectedValueOnce(new HubError('network', 'Failed to fetch'));

    expect(await state.turnOff()).toBe(false);
    expect([state.active, state.failed]).toEqual([true, true]);

    http.get.mockResolvedValueOnce(settings(false));
    await state.read();
    expect([state.active, state.failed]).toEqual([false, false]);
  });

  it('says so when the Hub kept it on', async () => {
    const { http, state } = fakeHttp();
    await state.read();
    http.post.mockResolvedValueOnce(settings(true));

    expect(await state.turnOff()).toBe(false);
    expect(state.failed).toBe(true);
  });

  it('does not bring it back with a read asked before Turn off', async () => {
    const { http, state } = fakeHttp();
    await state.read();
    const before = deferred<HubSettings>();
    http.get.mockReturnValueOnce(before.promise);

    const read = state.read();
    await state.turnOff();
    before.resolve(settings(true));
    await read;

    expect(state.active).toBe(false);
  });

  it('sends one request for a second Turn off while the first is under way', async () => {
    const { http, state } = fakeHttp();
    await state.read();

    await Promise.all([state.turnOff(), state.turnOff()]);

    expect(http.post).toHaveBeenCalledOnce();
    expect(state.active).toBe(false);
  });
});
