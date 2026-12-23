import { afterEach, describe, expect, it, vi } from 'vitest';
import { HubError } from '../../lib/services/http';
import { LocalStorageStore } from '../../lib/services/storage';
import type { HubUpdateStatus } from '../../lib/services/types';
import { HubUpdate } from './hub-update.svelte';
import { mockHubHttp } from '../../test/mock-hub-http';

const idle = (version: string, extra: Partial<HubUpdateStatus> = {}): HubUpdateStatus => ({
  current_version: version,
  remote_version: version,
  update_available: false,
  updating: false,
  update_state: 'idle',
  ...extra,
});
const running = (step = ''): HubUpdateStatus => ({
  current_version: '4.0.0',
  updating: true,
  update_state: 'running',
  update_step: step,
});

/** An update state on a Hub whose update-status answers are queued by the test. */
function setup(answers: (HubUpdateStatus | Error)[] = []) {
  let now = 0;
  const http = mockHubHttp(
    async () => {
      const next = answers.shift();
      if (!next || next instanceof Error) throw next ?? new Error('no answer');
      return next;
    },
    async (): Promise<unknown> => ({ ok: true }),
  );
  const snackbar = { show: vi.fn() };
  const storage = new LocalStorageStore(globalThis.localStorage, 'test.');
  const update = new HubUpdate(http, storage, snackbar, () => now);
  return {
    http,
    snackbar,
    storage,
    update,
    answer: (status: HubUpdateStatus | Error) => answers.push(status),
    advance: (ms: number) => (now += ms),
  };
}

afterEach(() => localStorage.clear());

describe('HubUpdate', () => {
  it('asks before installing, then follows the install, the restart and the new version', async () => {
    const { http, snackbar, update, answer } = setup([
      idle('4.0.0', { update_available: true, remote_version: '4.1.0' }),
    ]);
    await update.read();
    expect(update.offer).toEqual({ kind: 'update', version: '4.1.0', releaseUrl: null });

    update.askInstall('ghp_x');
    expect(http.post).not.toHaveBeenCalled();
    await update.confirmInstall();
    expect(http.post).toHaveBeenCalledWith('/api/update-apply', { token: 'ghp_x' });
    expect(update.following).toBe(true);

    answer(running('[*] Downloading hub_ota.tar.gz'));
    await update.read();
    expect(update.step).toBe('Downloading hub_ota.tar.gz');
    expect(update.restarted).toBe(false);

    answer({ ...running(), update_state: 'restarting', update_target: '4.1.0' });
    await update.read();
    expect(update.restarted).toBe(true);

    answer(idle('4.1.0'));
    await update.read();
    expect(update.following).toBe(false);
    expect(snackbar.show).toHaveBeenCalledWith(
      'The Hub runs version 4.1.0.',
      expect.objectContaining({ action: expect.objectContaining({ label: 'Reload the app' }) }),
    );
  });

  it('reports a failed update with the Hub’s first error line', async () => {
    const { snackbar, update, answer } = setup([idle('4.0.0')]);
    await update.read();
    update.askInstall();
    await update.confirmInstall();
    answer({ ...running(), updating: false, update_state: 'failed', update_error: '[-] No room' });
    await update.read();
    expect(update.following).toBe(false);
    expect(snackbar.show).toHaveBeenCalledWith('The update failed: [-] No room', expect.anything());
  });

  it('says when the Hub came back on the same version after a restart', async () => {
    const { snackbar, update, answer } = setup([idle('4.0.0')]);
    await update.read();
    update.askInstall();
    await update.confirmInstall();
    update.connectionLost();
    answer(idle('4.0.0'));
    await update.read();
    expect(snackbar.show).toHaveBeenCalledWith(
      'The update ended, but the Hub still runs version 4.0.0.',
      expect.anything(),
    );
  });

  it('ends a repair once the new daemon dropped the record of its run', async () => {
    const { http, snackbar, update, answer } = setup([idle('4.0.0', { kernel_incomplete: true })]);
    http.post.mockResolvedValueOnce({ ok: true, update_run: 'run-1' });
    await update.read();
    update.askInstall();
    await update.confirmInstall();
    answer({ ...running(), update_run: 'run-1' });
    await update.read();
    // The ~1 s `restarting` went by between two reads; the restart left no record of the run.
    answer(idle('4.0.0'));
    await update.read();
    expect(update.following).toBe(false);
    expect(snackbar.show).toHaveBeenCalledWith('The Hub runs version 4.0.0.', expect.anything());
  });

  it('says when a repair left the system unfinished again', async () => {
    const { http, snackbar, update, answer } = setup([idle('4.0.0', { kernel_incomplete: true })]);
    http.post.mockResolvedValueOnce({ ok: true, update_run: 'run-1' });
    await update.read();
    update.askInstall();
    await update.confirmInstall();
    answer(idle('4.0.0', { kernel_incomplete: true }));
    await update.read();
    expect(snackbar.show).toHaveBeenCalledWith(
      'The system is still not written: install the update again.',
      expect.anything(),
    );
  });

  it('keeps waiting while the Hub still has the record of the run', async () => {
    const { http, update, answer } = setup([idle('4.0.0')]);
    http.post.mockResolvedValueOnce({ ok: true, update_run: 'run-1' });
    await update.read();
    update.askInstall();
    await update.confirmInstall();
    answer(idle('4.0.0', { update_run: 'run-1' }));
    await update.read();
    expect(update.following).toBe(true);
    expect(update.restarted).toBe(false);
  });

  it('takes a pushed state for the restart, and leaves an idle one to the read', () => {
    const { update } = setup();
    update.pushed({ type: 'update_state', seq: 1, ts: 1, updating: true, update_state: 'running' });
    expect(update.following).toBe(true);
    update.pushed({
      type: 'update_state',
      seq: 2,
      ts: 2,
      updating: true,
      update_state: 'restarting',
    });
    expect(update.restarted).toBe(true);
    update.pushed({ type: 'update_state', seq: 3, ts: 3, updating: false, update_state: 'idle' });
    expect(update.following).toBe(true);
  });

  it('lets a pushed state overtake a read already under way', async () => {
    const { http, update } = setup([idle('4.0.0')]);
    await update.read();
    update.askInstall();
    await update.confirmInstall();
    let answer!: (status: HubUpdateStatus) => void;
    http.get.mockImplementationOnce(() => new Promise((resolve) => (answer = resolve)));
    const reading = update.read();
    update.pushed({
      type: 'update_state',
      seq: 1,
      ts: 1,
      updating: true,
      update_state: 'restarting',
    });
    answer(running());
    await reading;
    expect(update.restarted).toBe(true);
  });

  it('learns the version from before when the first news of an update was pushed', async () => {
    const { snackbar, update, answer } = setup();
    update.pushed({ type: 'update_state', seq: 1, ts: 1, updating: true, update_state: 'running' });
    answer(running());
    await update.read();
    update.pushed({
      type: 'update_state',
      seq: 2,
      ts: 2,
      updating: true,
      update_state: 'restarting',
    });
    answer(idle('4.0.0'));
    await update.read();
    expect(snackbar.show).toHaveBeenCalledWith(
      'The update ended, but the Hub still runs version 4.0.0.',
      expect.anything(),
    );
  });

  it('takes a connection lost during the download for a blip', async () => {
    const { update, answer } = setup([idle('4.0.0')]);
    await update.read();
    update.askInstall();
    await update.confirmInstall();
    update.connectionLost();
    answer(running());
    await update.read();
    expect(update.restarted).toBe(false);
    expect(update.following).toBe(true);
  });

  it('follows an update started elsewhere: one already running, or a busy Hub on install', async () => {
    const first = setup([running()]);
    await first.update.read();
    expect(first.update.following).toBe(true);

    const second = setup([idle('4.0.0')]);
    second.http.post.mockRejectedValueOnce(
      new HubError('http', 'A software update is already running', {
        status: 409,
        data: { ok: false, status: 'busy' },
      }),
    );
    await second.update.read();
    second.update.askInstall();
    await second.update.confirmInstall();
    expect(second.update.following).toBe(true);
    expect(second.snackbar.show).not.toHaveBeenCalled();
  });

  it('shows the step and the restart of an update it adopts from the first read', async () => {
    const installing = setup([running('[2] Writing the system')]);
    await installing.update.read();
    expect(installing.update.step).toBe('Writing the system');

    const restarting = setup([{ ...running(), update_state: 'restarting' }]);
    await restarting.update.read();
    expect(restarting.update.following).toBe(true);
    expect(restarting.update.restarted).toBe(true);
  });

  it('says why the Hub refused to start, in the user’s words', async () => {
    const { http, snackbar, update } = setup();
    http.post.mockRejectedValueOnce(
      new HubError('http', 'An activity switch is running', {
        status: 409,
        data: { ok: false, status: 'activity_switch' },
      }),
    );
    update.askInstall();
    await update.confirmInstall();
    expect(update.following).toBe(false);
    expect(snackbar.show).toHaveBeenCalledWith(
      'An activity is switching: install again once it has finished.',
      expect.anything(),
    );
  });

  it('gives up on an install past 30 minutes and on a restart past 5', async () => {
    const install = setup([idle('4.0.0')]);
    await install.update.read();
    install.update.askInstall();
    await install.update.confirmInstall();
    install.advance(29 * 60_000);
    install.update.tick();
    expect(install.update.following).toBe(true);
    install.advance(2 * 60_000);
    install.update.tick();
    expect(install.update.following).toBe(false);
    expect(install.snackbar.show).toHaveBeenCalledWith(
      expect.stringContaining('has not finished'),
      expect.anything(),
    );

    const restart = setup([idle('4.0.0')]);
    await restart.update.read();
    restart.update.askInstall();
    await restart.update.confirmInstall();
    restart.update.connectionLost();
    restart.advance(5 * 60_000 + 1);
    restart.update.tick();
    expect(restart.update.following).toBe(false);
    expect(restart.snackbar.show).toHaveBeenCalledWith(
      expect.stringMatching(/Wait about ten more minutes.*only then restart it/),
      expect.anything(),
    );
  });

  it('waits for the sign-in without counting the time against the restart', async () => {
    const { snackbar, update, answer, advance } = setup([idle('4.0.0')]);
    await update.read();
    update.askInstall();
    await update.confirmInstall();
    update.connectionLost();
    advance(4 * 60_000);
    update.tick();
    // The Hub answers but asks to sign in: its restart is over, the user takes their time.
    for (let minute = 0; minute < 10; minute += 1) {
      advance(60_000);
      update.tick(true);
    }
    advance(30_000);
    update.tick();
    expect(update.following).toBe(true);

    answer(idle('4.1.0'));
    await update.read();
    expect(snackbar.show).toHaveBeenCalledWith('The Hub runs version 4.1.0.', expect.anything());
  });

  it('ends a follow the Hub never started after a minute of idle answers', async () => {
    const { snackbar, update, answer, advance } = setup([idle('4.0.0')]);
    await update.read();
    update.askInstall();
    await update.confirmInstall();
    answer(idle('4.0.0'));
    await update.read();
    advance(61_000);
    update.tick();
    expect(update.following).toBe(false);
    expect(snackbar.show).toHaveBeenCalledWith(
      'The Hub did not start the update.',
      expect.anything(),
    );
  });

  it('keeps a read that a newer read overtook from changing anything', async () => {
    const { http, update } = setup();
    let first: (value: HubUpdateStatus) => void = () => undefined;
    http.get.mockImplementationOnce(() => new Promise((resolve) => (first = resolve)));
    http.get.mockResolvedValueOnce(idle('4.1.0'));
    const older = update.read();
    await update.read();
    first(idle('4.0.0'));
    await older;
    expect(update.status?.current_version).toBe('4.1.0');
  });

  it('hides a version from the banner until a newer one, and remembers it', async () => {
    const { storage, update, answer } = setup([
      idle('4.0.0', { update_available: true, remote_version: '4.1.0' }),
    ]);
    await update.read();
    expect(update.bannerOffer?.version).toBe('4.1.0');
    update.dismiss();
    expect(update.bannerOffer).toBeNull();
    expect(update.offer?.version).toBe('4.1.0');
    expect(storage.get('update.dismissed')).toBe('4.1.0');

    const again = new HubUpdate(mockHubHttp(vi.fn(), vi.fn()), storage, { show: vi.fn() });
    expect(again.dismissed).toBe('4.1.0');

    answer(idle('4.0.0', { update_available: true, remote_version: '4.2.0' }));
    await update.read();
    expect(update.bannerOffer?.version).toBe('4.2.0');
  });

  it('hides a going back until that version was tried again, and offers a newer one', async () => {
    const back = { version: '4.1.0', to: '4.0.0', reason: 'hub_daemon' };
    const failed = idle('4.0.0', {
      update_available: true,
      remote_version: '4.1.0',
      update_rolled_back: back,
    });
    const { storage, update, answer } = setup([failed]);
    await update.read();
    expect(update.bannerRolledBack).toEqual(back);
    expect(update.bannerOffer).toBeNull();
    update.hideRolledBack('4.1.0');
    expect(update.bannerRolledBack).toBeNull();
    expect(update.rolledBack).toEqual(back);
    const again = new HubUpdate(mockHubHttp(vi.fn(), vi.fn()), storage, { show: vi.fn() });
    again.status = failed;
    expect(again.bannerRolledBack).toBeNull();

    answer({ ...failed, remote_version: '4.2.0' });
    await update.read();
    expect(update.bannerOffer?.version).toBe('4.2.0');

    // Installed once more, then failed once more.
    answer(idle('4.1.0'));
    await update.read();
    answer(failed);
    await update.read();
    expect(update.bannerRolledBack).toEqual(back);

    // Tried again from this app, which saw nothing of the new version.
    update.hideRolledBack('4.1.0');
    update.askInstall();
    await update.confirmInstall();
    expect(update.bannerRolledBack).toEqual(back);
  });

  it('never hides a repair', async () => {
    const { update } = setup([idle('4.0.0', { kernel_incomplete: true })]);
    await update.read();
    update.dismiss();
    expect(update.bannerOffer?.kind).toBe('repair');
  });
});

describe('HubUpdate.checkIfStale', () => {
  const DAY_MS = 24 * 60 * 60_000;
  const checks = (http: ReturnType<typeof setup>['http']) =>
    (http.post.mock.calls as unknown[][]).filter(([path]) => path === '/api/update-check').length;

  it('asks the Hub for a check when its last one is more than a day old', async () => {
    const { http, update, advance, answer } = setup([idle('4.0.0', { last_check: 1_000 })]);
    advance(1_000_000 + DAY_MS + 1);
    await update.read();
    answer(idle('4.0.0', { update_available: true, remote_version: '4.0.1', last_check: 90_000 }));
    await update.checkIfStale();
    expect(checks(http)).toBe(1);
    expect(update.bannerOffer).toEqual({ kind: 'update', version: '4.0.1', releaseUrl: null });
  });

  it('leaves a check less than a day old alone', async () => {
    const { http, update, advance } = setup([idle('4.0.0', { last_check: 1_000 })]);
    advance(1_000_000 + DAY_MS - 60_000);
    await update.read();
    await update.checkIfStale();
    expect(checks(http)).toBe(0);
  });

  it('asks when the Hub knows no check since it started (null) or is too old to say (absent)', async () => {
    for (const extra of [{ last_check: null }, {}]) {
      const { http, update, answer } = setup([idle('4.0.0', extra)]);
      await update.read();
      answer(idle('4.0.0'));
      await update.checkIfStale();
      expect(checks(http)).toBe(1);
    }
  });

  it('asks once per app start, not on every read', async () => {
    const { http, update, answer } = setup([idle('4.0.0')]);
    await update.read();
    answer(idle('4.0.0'));
    await update.checkIfStale();
    answer(idle('4.0.0'));
    await update.read();
    await update.checkIfStale();
    expect(checks(http)).toBe(1);
  });

  it('waits for a first answer, and never asks during an install', async () => {
    const { http, update, answer } = setup([new Error('out of reach')]);
    await update.read();
    await update.checkIfStale();
    expect(checks(http)).toBe(0);
    answer(running());
    await update.read();
    await update.checkIfStale();
    expect(checks(http)).toBe(0);
  });

  it('does not judge from a pushed state alone (a Hub whose update-status did not answer)', async () => {
    const { http, update } = setup([new Error('not found')]);
    update.pushed({
      type: 'update_state',
      updating: false,
      update_state: 'failed',
      update_error: '[-] No room',
    });
    await update.read();
    await update.checkIfStale();
    expect(checks(http)).toBe(0);
  });

  it('keeps the banner as it was when the check is refused', async () => {
    const { http, update, snackbar } = setup([
      idle('4.0.0', { update_available: true, remote_version: '4.0.1' }),
    ]);
    vi.mocked(http.post).mockRejectedValueOnce(
      new HubError('http', 'Enable authentication', {
        status: 403,
        data: { status: 'auth_required' },
      }),
    );
    await update.read();
    await update.checkIfStale();
    expect(checks(http)).toBe(1);
    expect(update.bannerOffer).toEqual({ kind: 'update', version: '4.0.1', releaseUrl: null });
    expect(snackbar.show).not.toHaveBeenCalled();
  });
});
