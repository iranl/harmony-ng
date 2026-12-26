import { render, screen, waitFor, within } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { afterEach, describe, expect, it, vi } from 'vitest';
import { appSnackbar } from '../../../lib/components/snackbar.svelte.js';
import { routerContext } from '../../../lib/router/context';
import { createRouter } from '../../../lib/router/router.svelte';
import { LocalStorageStore } from '../../../lib/services/storage';
import type {
  HubSnapshot,
  HubUpdateStatus,
  RfSlot,
  RfStatusEvent,
} from '../../../lib/services/types';
import { marketplaceFixture, runningPlugin } from '../../../test/fixtures/plugins';
import { rfStatusFixture } from '../../../test/fixtures/rfStatus';
import { hubSettingsFixture } from '../../../test/fixtures/settings';
import { mockHubHttp } from '../../../test/mock-hub-http';
import { HubUpdate } from '../../update/hub-update.svelte';
import { Updates } from '../../update/updates.svelte';
import UpdatesScreen from './UpdatesScreen.svelte';

const [ultimate, companion] = rfStatusFixture.slots as [RfSlot, RfSlot];
const remoteOffered: RfStatusEvent = {
  ...rfStatusFixture,
  slots: [{ ...ultimate, sw_version: '4.0.0', ota_available: true }, companion],
};
const current = (version: string, extra: Partial<HubUpdateStatus> = {}): HubUpdateStatus => ({
  current_version: version,
  remote_version: version,
  update_available: false,
  update_state: 'idle',
  channel: 'stable',
  ...extra,
});
const hubOffers = current('4.0.0', { update_available: true, remote_version: '4.1.0' });

async function setup(status: HubUpdateStatus) {
  const http = mockHubHttp(
    async (path: string): Promise<unknown> => {
      if (path === '/api/update-status') return status;
      if (path === '/api/settings') return hubSettingsFixture;
      if (path === '/api/plugins') return { ok: true, plugins: [runningPlugin] };
      if (path.startsWith('/api/plugins/marketplace')) return { marketplace: marketplaceFixture };
      throw new Error(`unexpected GET ${path}`);
    },
    async (path: string): Promise<unknown> =>
      path === '/api/update-check'
        ? { ok: true, update_available: false, remote_version: status.current_version }
        : { ok: true },
  );
  const update = new HubUpdate(http, new LocalStorageStore(null), { show: vi.fn() });
  await update.read();
  const hub = {
    rfStatus: remoteOffered,
    snapshot: { hub: { hub_name: 'Living room' } } as HubSnapshot,
  };
  const updates = new Updates(
    http,
    update,
    hub,
    { status: 'signed-in' },
    new LocalStorageStore(null),
  );
  render(UpdatesScreen, {
    props: { http, hub, update, updates },
    context: routerContext(createRouter()),
  });
  await screen.findByRole('list', { name: '3 · Plugins' });
  await waitFor(() => expect(updates.plugins).not.toBeNull());
  return { http, update, updates };
}

const group = (name: string) => within(screen.getByRole('list', { name }));

afterEach(() => appSnackbar().clear());

describe('UpdatesScreen', () => {
  it('offers the Hub first and holds the remotes and plugins, saying why', async () => {
    const { update } = await setup(hubOffers);

    expect(group('1 · Hub').getByText('4.0.0 → 4.1.0 · Update available')).toBeInTheDocument();
    expect(screen.getByText(/Remotes update once the Hub is up to date/)).toBeInTheDocument();
    expect(screen.getByText(/Plugins update once the Hub is up to date/)).toBeInTheDocument();
    expect(group('2 · Remotes').getByText('4.0.0 → 4.1.0 · after the Hub')).toBeInTheDocument();
    expect(group('3 · Plugins').getByText('1.2.0 → 1.3.0 · after the Hub')).toBeInTheDocument();
    expect(group('2 · Remotes').queryByRole('button')).toBeNull();
    expect(group('3 · Plugins').queryByRole('button')).toBeNull();
    expect(screen.getByText('To install: the Hub, in this order.')).toBeInTheDocument();

    // The Hub's own Update asks the app's question, with the token of a private source.
    await userEvent.type(screen.getByLabelText('GitHub token'), 'ghp_x');
    await userEvent.click(group('1 · Hub').getByRole('button', { name: 'Update' }));
    expect(update.pendingInstall).toEqual({ token: 'ghp_x' });
  });

  it('asks before Update all, then runs it with the token', async () => {
    const { updates } = await setup(hubOffers);
    const all = vi.spyOn(updates, 'updateAll').mockResolvedValue();
    await userEvent.type(screen.getByLabelText('GitHub token'), 'ghp_x');
    await userEvent.click(screen.getByRole('button', { name: 'Update all' }));
    const dialog = screen.getByRole('dialog', { name: 'Update everything?' });
    expect(dialog).toHaveTextContent(/restarts its services first/);
    await userEvent.click(within(dialog).getByRole('button', { name: 'Update all' }));
    expect(all).toHaveBeenCalledWith('ghp_x');
  });

  it('turns Update all and Check off for a token the Hub would ignore', async () => {
    await setup(hubOffers);
    await userEvent.type(screen.getByLabelText('GitHub token'), 'ghp x');
    expect(screen.getByRole('button', { name: 'Update all' })).toBeDisabled();
    expect(screen.getByRole('button', { name: 'Check' })).toBeDisabled();
  });

  it('with the Hub current, updates a remote after its question and a plugin at once', async () => {
    const { updates } = await setup(current('4.1.0'));
    const one = vi.spyOn(updates, 'updateOne').mockResolvedValue();
    expect(
      screen.getByText('To install: 1 remote and 1 plugin, in this order.'),
    ).toBeInTheDocument();
    expect(screen.queryByText(/update once the Hub is up to date/)).toBeNull();

    await userEvent.click(group('2 · Remotes').getByRole('button', { name: 'Update' }));
    const dialog = screen.getByRole('dialog', { name: 'Update Harmony Ultimate?' });
    await userEvent.click(within(dialog).getByRole('button', { name: 'Start the update' }));
    expect(one).toHaveBeenLastCalledWith(expect.objectContaining({ key: 'remote:1' }));

    await userEvent.click(group('3 · Plugins').getByRole('button', { name: 'Update' }));
    expect(one).toHaveBeenLastCalledWith(expect.objectContaining({ key: 'plugin:demo-tv' }));
  });

  it('shows where Update all stopped and offers to carry on', async () => {
    const { updates } = await setup(current('4.1.0'));
    updates.finished = {
      'remote:1': {
        item: updates.remotes[0]!,
        result: { kind: 'failed', message: 'The remote did not answer.' },
      },
    };
    expect(await screen.findByText('Stopped at Harmony Ultimate')).toBeInTheDocument();
    expect(screen.getAllByText(/The remote did not answer\./)).toHaveLength(2);
    expect(screen.getByRole('button', { name: 'Carry on' })).toBeEnabled();
    expect(group('2 · Remotes').getByRole('button', { name: 'Retry' })).toBeEnabled();
  });

  it('names the development build installed, and checks the Hub and the catalog again', async () => {
    const { http } = await setup(
      current('4.0.0.24', {
        build: {
          kind: 'pr',
          dev: true,
          pr: 317,
          branch: null,
          commit: 'abc1234',
          version: '4.0.0.24',
        },
      }),
    );
    expect(
      group('1 · Hub').getByText(/Development build: pull request #317, commit abc1234/),
    ).toBeInTheDocument();
    await userEvent.click(screen.getByRole('button', { name: 'Check' }));
    expect(http.post).toHaveBeenCalledWith('/api/update-check', {});
    expect(http.get).toHaveBeenCalledWith('/api/plugins/marketplace?refresh=1', expect.anything());
    await waitFor(() => expect(appSnackbar().current?.message).toBe('No update found.'));
  });

  it('carries on a run kept over the reload once the state it plans from is read', async () => {
    const resume = vi.spyOn(Updates.prototype, 'resume').mockResolvedValue();
    const { updates } = await setup(current('4.1.0'));
    expect(updates.plugins).not.toBeNull();
    await waitFor(() => expect(resume).toHaveBeenCalledOnce());
    resume.mockRestore();
  });

  it('says why the Hub went back from an update and what was lost, and lets it be tried again', async () => {
    const back = { version: '4.1.0', to: '4.0.0', reason: 'hub_rf' };
    const { update } = await setup({ ...hubOffers, update_rolled_back: back });
    const notice = screen.getByRole('region', {
      name: 'Version 4.1.0 did not work: back to 4.0.0.',
    });
    expect(notice).toHaveTextContent('talks to the Harmony remotes did not work.');
    expect(notice).toHaveTextContent(/Settings, accounts and passwords .* Pair again/);

    const hub = group('1 · Hub');
    expect(hub.getByText('4.0.0 → 4.1.0 · Did not work last time')).toBeInTheDocument();
    // The remotes and the plugins follow the version that runs.
    expect(group('2 · Remotes').getByRole('button', { name: 'Update' })).toBeEnabled();
    await userEvent.click(hub.getByRole('button', { name: 'Retry' }));
    expect(update.pendingInstall).toEqual({ token: '' });
  });

  it('does not say that settings were lost when the new version never ran', async () => {
    const back = { version: '4.1.0', to: '4.0.0', reason: 'files' };
    await setup({ ...hubOffers, update_rolled_back: back });
    const notice = screen.getByRole('region', {
      name: 'Version 4.1.0 did not work: back to 4.0.0.',
    });
    expect(notice).toHaveTextContent('Not every file of the new version could be installed.');
    expect(notice).not.toHaveTextContent('Settings, accounts and passwords');
  });

  it('still offers Retry when Update all failed with the version the Hub went back from', async () => {
    const back = { version: '4.1.0', to: '4.0.0', reason: 'hub_rf' };
    const { updates } = await setup({ ...hubOffers, update_rolled_back: back });
    updates.finished = {
      hub: { item: updates.hubEntry!, result: { kind: 'failed', message: 'It went back.' } },
    };
    const hub = group('1 · Hub');
    expect(await hub.findByText('4.0.0 → 4.1.0 · It went back.')).toBeInTheDocument();
    expect(hub.getByRole('button', { name: 'Retry' })).toBeEnabled();
  });

  it('points a version for the release bundle to its release page, without Update', async () => {
    const open = vi.spyOn(window, 'open').mockReturnValue(null);
    await setup(current('4.0.0', { update_available: true, remote_version: '5.0.0' }));
    const hub = group('1 · Hub');
    expect(hub.getByText(/Installs with the release bundle only/)).toBeInTheDocument();
    expect(hub.queryByRole('button', { name: 'Update' })).toBeNull();
    await userEvent.click(hub.getByRole('button', { name: 'Release page' }));
    expect(open).toHaveBeenCalledWith(
      'https://github.com/Harmony-NG/harmony-ng/releases/tag/v5.0.0',
      '_blank',
      'noopener',
    );
    open.mockRestore();
  });
});
