import { render, screen, waitFor } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { afterEach, describe, expect, it, vi } from 'vitest';
import type { HubConnectionState } from '../../lib/services/hub.svelte';
import { LocalStorageStore } from '../../lib/services/storage';
import type { HubUpdateStatus } from '../../lib/services/types';
import { HubUpdate } from './hub-update.svelte';
import UpdateBanner from './UpdateBanner.svelte';
import UpdateLayer from './UpdateLayer.svelte';
import { mockHubHttp } from '../../test/mock-hub-http';

const available: HubUpdateStatus = {
  current_version: '4.0.0',
  remote_version: 'v4.1.0',
  update_available: true,
  ota_installable: true,
  updating: false,
  update_state: 'idle',
};

function setup(statuses: HubUpdateStatus[]) {
  const http = mockHubHttp(
    async () => (statuses.length > 1 ? statuses.shift()! : statuses[0]!),
    async () => ({ ok: true }),
  );
  const update = new HubUpdate(http, new LocalStorageStore(null), { show: vi.fn() });
  return { http, update };
}

const hubIn = (connection: HubConnectionState, resyncCount = 0) => ({
  connection,
  resyncCount,
  updateState: null,
});

afterEach(() => vi.useRealTimers());

describe('UpdateLayer', () => {
  it('has the Hub check when the app opens and its last check is old or unknown, once', async () => {
    const checks = (http: ReturnType<typeof setup>['http']) =>
      (http.post.mock.calls as unknown[][]).filter(([path]) => path === '/api/update-check').length;
    const fresh = setup([{ ...available, last_check: Date.now() / 1000 - 3600 }]);
    render(UpdateLayer, { hub: hubIn('connected'), update: fresh.update });
    await waitFor(() => expect(fresh.update.status).not.toBeNull());
    expect(checks(fresh.http)).toBe(0);

    const unknown = setup([{ ...available, last_check: null }]);
    const { rerender } = render(UpdateLayer, { hub: hubIn('connected'), update: unknown.update });
    await waitFor(() => expect(checks(unknown.http)).toBe(1));
    await rerender({ hub: hubIn('connected', 1) });
    await waitFor(() => expect(unknown.http.get.mock.calls.length).toBeGreaterThanOrEqual(3));
    expect(checks(unknown.http)).toBe(1);
  });

  it('reads what the Hub offers once connected, and asks before installing', async () => {
    const { http, update } = setup([available]);
    const { rerender } = render(UpdateLayer, { hub: hubIn('connecting'), update });
    expect(http.get).not.toHaveBeenCalled();
    await rerender({ hub: hubIn('connected') });
    await waitFor(() => expect(update.offer?.version).toBe('4.1.0'));

    update.askInstall();
    const dialog = await screen.findByRole('dialog', { name: 'Install the update?' });
    expect(dialog).toBeInTheDocument();
    await userEvent.click(screen.getByRole('button', { name: 'Install' }));
    expect(http.post).toHaveBeenCalledWith('/api/update-apply', {});
    expect(
      await screen.findByRole('alertdialog', { name: 'Updating the Hub' }),
    ).toBeInTheDocument();
  });

  it('blocks the app through install, restart and reconnection, but not the sign-in', async () => {
    const { update } = setup([{ ...available, updating: true, update_state: 'running' }]);
    const { rerender } = render(UpdateLayer, { hub: hubIn('connected'), update });
    expect(await screen.findByRole('alertdialog', { name: 'Updating the Hub' })).toHaveTextContent(
      'Downloading and installing…',
    );
    await rerender({ hub: hubIn('unreachable') });
    expect(screen.getByRole('alertdialog')).toHaveTextContent('Waiting for the Hub to come back…');
    expect(update.restarted).toBe(true);
    await rerender({ hub: hubIn('unauthorized') });
    expect(screen.queryByRole('alertdialog')).toBeNull();
  });

  it('follows the pushed update state, and a services restart seen as a reconnection', async () => {
    const { update } = setup([available]);
    const pushed = vi.spyOn(update, 'pushed');
    const restarting = {
      type: 'update_state' as const,
      seq: 1,
      ts: 1,
      updating: true,
      update_state: 'restarting' as const,
    };
    const { rerender } = render(UpdateLayer, {
      hub: { ...hubIn('connected'), updateState: restarting },
      update,
    });
    expect(pushed).toHaveBeenCalledWith(restarting);

    const running = setup([{ ...available, updating: true, update_state: 'running' }]).update;
    await running.read();
    await rerender({ hub: hubIn('connected'), update: running });
    await rerender({ hub: hubIn('connecting'), update: running });
    expect(running.restarted).toBe(true);
  });

  it('holds the time limits while the Hub asks to sign in', async () => {
    vi.useFakeTimers();
    const { update } = setup([{ ...available, updating: true, update_state: 'running' }]);
    const tick = vi.spyOn(update, 'tick');
    const { rerender } = render(UpdateLayer, { hub: hubIn('connected'), update, pollMs: 100 });
    await vi.advanceTimersByTimeAsync(100);
    expect(tick).toHaveBeenLastCalledWith(false);
    await rerender({ hub: hubIn('unauthorized') });
    await vi.advanceTimersByTimeAsync(100);
    expect(tick).toHaveBeenLastCalledWith(true);
  });

  it('polls while it follows, and stops when it unmounts', async () => {
    vi.useFakeTimers();
    const { http, update } = setup([{ ...available, updating: true, update_state: 'running' }]);
    const { unmount } = render(UpdateLayer, { hub: hubIn('connected'), update, pollMs: 100 });
    await vi.advanceTimersByTimeAsync(0);
    const calls = http.get.mock.calls.length;
    await vi.advanceTimersByTimeAsync(300);
    expect(http.get.mock.calls.length).toBe(calls + 3);
    unmount();
    await vi.advanceTimersByTimeAsync(1000);
    expect(http.get.mock.calls.length).toBe(calls + 3);
  });
});

describe('UpdateBanner', () => {
  async function shown(status: HubUpdateStatus, canInstall = true) {
    const { update } = setup([status]);
    await update.read();
    const onopen = vi.fn();
    render(UpdateBanner, { hub: { connection: 'connected' }, update, canInstall, onopen });
    return { update, onopen };
  }

  it('opens the Updates screen for an admin, installs nothing itself', async () => {
    const { update, onopen } = await shown(available);
    expect(await screen.findByText('Version 4.1.0 is available.')).toBeInTheDocument();
    expect(screen.queryByRole('button', { name: 'Install' })).toBeNull();
    await userEvent.click(screen.getByRole('button', { name: 'See updates' }));
    expect(onopen).toHaveBeenCalled();
    expect(update.pendingInstall).toBeNull();

    document.body.innerHTML = '';
    await shown(available, false);
    expect(await screen.findByText('Version 4.1.0 is available.')).toBeInTheDocument();
    expect(screen.queryByRole('button', { name: 'See updates' })).toBeNull();
  });

  it('opens the release page of a version for the release bundle, for another role', async () => {
    const open = vi.spyOn(window, 'open').mockReturnValue(null);
    await shown({ ...available, ota_installable: false }, false);
    await userEvent.click(await screen.findByRole('button', { name: 'Release page' }));
    expect(open).toHaveBeenCalledWith(
      'https://github.com/Harmony-NG/harmony-ng/releases/tag/v4.1.0',
      '_blank',
      'noopener',
    );
    open.mockRestore();
  });

  it('hides a version on request; a repair has no close button', async () => {
    await shown(available);
    await userEvent.click(
      await screen.findByRole('button', { name: 'Hide until the next version' }),
    );
    expect(screen.queryByText('Version 4.1.0 is available.')).toBeNull();

    document.body.innerHTML = '';
    await shown({ ...available, kernel_incomplete: true });
    expect(await screen.findByText(/install it again before restarting/)).toBeInTheDocument();
    expect(screen.queryByRole('button', { name: 'Hide until the next version' })).toBeNull();
  });

  it('tells that the Hub went back from an update instead of offering it, until hidden', async () => {
    const message = 'Version 4.1.0 did not work: back to 4.0.0.';
    const rolledBack = {
      ...available,
      update_rolled_back: { version: '4.1.0', to: '4.0.0', reason: 'hub_rf' },
    };
    const { onopen } = await shown(rolledBack);
    expect(await screen.findByText(message)).toBeInTheDocument();
    expect(screen.queryByText('Version 4.1.0 is available.')).toBeNull();
    await userEvent.click(screen.getByRole('button', { name: 'See updates' }));
    expect(onopen).toHaveBeenCalled();
    await userEvent.click(screen.getByRole('button', { name: 'Hide until the next version' }));
    expect(document.querySelector('.banner')).toBeNull();

    // Another role cannot act on it, and a system to write again is more urgent.
    document.body.innerHTML = '';
    await shown({ ...rolledBack, ota_installable: false }, false);
    expect(await screen.findByText(message)).toBeInTheDocument();
    expect(screen.queryByRole('button', { name: 'Release page' })).toBeNull();

    document.body.innerHTML = '';
    await shown({ ...rolledBack, kernel_incomplete: true });
    expect(await screen.findByText(/install it again before restarting/)).toBeInTheDocument();
    expect(screen.queryByText(message)).toBeNull();
  });
});
