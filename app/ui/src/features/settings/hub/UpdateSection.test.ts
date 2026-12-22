import { render, screen, waitFor, within } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { afterEach, describe, expect, it, vi } from 'vitest';
import { appSnackbar } from '../../../lib/components/snackbar.svelte.js';
import { HubError } from '../../../lib/services/http';
import { LocalStorageStore } from '../../../lib/services/storage';
import type { DevBuild, HubUpdateStatus } from '../../../lib/services/types';
import { HubUpdate } from '../../update/hub-update.svelte';
import UpdateSection from './UpdateSection.svelte';
import { mockHubHttp } from '../../../test/mock-hub-http';

const build = (pr: number, extra: Partial<DevBuild> = {}): DevBuild => ({
  kind: 'pr',
  channel: `pr:${pr}`,
  pr,
  folder: null,
  branch: null,
  title: `Change ${pr}`,
  version: `4.0.1.${pr}`,
  sha: 'abcdef1234',
  built_at: null,
  size: null,
  installed: false,
  selected: false,
  ...extra,
});

/** A Hub whose update status the test sets; channel changes and checks update it. */
function setup(initial: Partial<HubUpdateStatus> = {}, builds: DevBuild[] = []) {
  let status: HubUpdateStatus = {
    current_version: '4.0.0',
    remote_version: '4.0.0',
    update_available: false,
    update_state: 'idle',
    channel: 'stable',
    dev_channel_available: true,
    dev_channel_allowed: true,
    ...initial,
  };
  const http = mockHubHttp(
    async (path: string): Promise<unknown> => {
      if (path === '/api/update-status') return { ...status };
      if (path === '/api/update-dev-builds') return { ok: true, builds };
      throw new Error(`unexpected GET ${path}`);
    },
    async (path: string, body: Record<string, unknown>): Promise<unknown> => {
      if (path === '/api/update-channel') {
        status = { ...status, ...body, channel: body.channel as HubUpdateStatus['channel'] };
      }
      if (path === '/api/update-check') {
        status = { ...status, update_available: true, remote_version: '4.1.0' };
        return { ok: true, update_available: true, remote_version: 'v4.1.0' };
      }
      return { ok: true };
    },
  );
  const update = new HubUpdate(http, new LocalStorageStore(null), { show: vi.fn() });
  return {
    http,
    update,
    set: (next: Partial<HubUpdateStatus>) => (status = { ...status, ...next }),
  };
}

async function renderSection(
  { http, update }: ReturnType<typeof setup>,
  sourcePending = false,
): Promise<void> {
  await update.read();
  render(UpdateSection, { update, sourcePending, http });
}

const channel = (name: string) => screen.getByRole('radio', { name: new RegExp(`^${name}`) });

afterEach(() => appSnackbar().clear());

describe('UpdateSection', () => {
  it('asks before following beta, and goes back to the Hub’s channel on Cancel', async () => {
    const hub = setup();
    await renderSection(hub);
    await userEvent.click(channel('Beta'));
    const dialog = screen.getByRole('alertdialog', { name: 'Follow the beta channel?' });
    await userEvent.click(within(dialog).getByRole('button', { name: 'Cancel' }));
    expect(channel('Stable')).toBeChecked();
    expect(hub.http.post).not.toHaveBeenCalled();

    await userEvent.click(channel('Beta'));
    await userEvent.click(
      within(screen.getByRole('alertdialog')).getByRole('button', { name: 'Beta' }),
    );
    expect(hub.http.post).toHaveBeenCalledWith('/api/update-channel', { channel: 'beta' });
    await waitFor(() => expect(hub.update.status?.channel).toBe('beta'));
    expect(channel('Beta')).toBeChecked();
    expect(appSnackbar().current?.message).toBe('Update channel changed');
  });

  it('keeps development builds off, with the reason, while sign-in is off', async () => {
    await renderSection(setup({ dev_channel_allowed: false }));
    expect(channel('Nightly')).toBeDisabled();
    expect(channel('Development build')).toBeDisabled();
    expect(screen.getAllByText('Turn sign-in on to follow development builds.')).toHaveLength(2);
  });

  it('hides development builds from a Hub that has none', async () => {
    await renderSection(setup({ dev_channel_available: false }));
    expect(screen.queryByRole('radio', { name: /^Nightly/ })).toBeNull();
  });

  it('follows a picked pull request build after a confirmation', async () => {
    const hub = setup({}, [
      build(317),
      build(320, { selected: true }),
      { ...build(0), kind: 'nightly', channel: 'nightly' },
    ]);
    await renderSection(hub);
    await userEvent.click(channel('Development build'));
    expect(
      await screen.findByRole('radio', { name: /^pull request #320: Change 320/ }),
    ).toBeChecked();
    expect(screen.queryByRole('radio', { name: /nightly build/ })).toBeNull();
    expect(screen.getByText('4.0.1.317 · abcdef1')).toBeInTheDocument();

    await userEvent.click(screen.getByRole('radio', { name: /^pull request #317/ }));
    await userEvent.click(screen.getByRole('button', { name: 'Follow this build' }));
    await userEvent.click(
      within(screen.getByRole('alertdialog', { name: 'Follow this development build?' })).getByRole(
        'button',
        { name: 'Follow this build' },
      ),
    );
    expect(hub.http.post).toHaveBeenCalledWith('/api/update-channel', { channel: 'pr', pr: 317 });
  });

  it('leaves the build picker for the Hub’s channel without asking the Hub again', async () => {
    const hub = setup({}, [build(317)]);
    await renderSection(hub);
    await userEvent.click(channel('Development build'));
    await screen.findByRole('radio', { name: /^pull request #317/ });
    await userEvent.click(channel('Stable'));
    expect(channel('Stable')).toBeChecked();
    expect(screen.queryByRole('button', { name: 'Follow this build' })).toBeNull();
    expect(hub.http.post).not.toHaveBeenCalled();
  });

  it('says why the build list could not be read', async () => {
    const hub = setup();
    hub.http.get.mockImplementation(async (path: string) => {
      if (path === '/api/update-dev-builds') throw new HubError('network', 'Cannot reach the Hub');
      return {
        current_version: '4.0.0',
        channel: 'stable',
        dev_channel_available: true,
        dev_channel_allowed: true,
      };
    });
    await renderSection(hub);
    await userEvent.click(channel('Development build'));
    expect(
      await screen.findByText('The build list could not be read: Cannot reach the Hub'),
    ).toBeInTheDocument();

    // Back on the Hub's channel, then on development builds again: the list is read again.
    await userEvent.click(channel('Stable'));
    await userEvent.click(channel('Development build'));
    await waitFor(() =>
      expect(
        hub.http.get.mock.calls.filter(([path]) => path === '/api/update-dev-builds'),
      ).toHaveLength(2),
    );
  });

  it('reads the build list again on its Refresh', async () => {
    const hub = setup({}, [build(317)]);
    const read = hub.http.get.getMockImplementation()!;
    let failed = false;
    hub.http.get.mockImplementation(async (path: string) => {
      if (path !== '/api/update-dev-builds' || failed) return read(path);
      failed = true;
      throw new HubError('network', 'Cannot reach the Hub');
    });
    await renderSection(hub);
    await userEvent.click(channel('Development build'));
    expect(
      await screen.findByText('The build list could not be read: Cannot reach the Hub'),
    ).toBeInTheDocument();

    await userEvent.click(screen.getByRole('button', { name: 'Refresh' }));
    expect(await screen.findByRole('radio', { name: /^pull request #317/ })).toBeChecked();
  });

  it('names the development build installed, with its commit', async () => {
    const hub = setup({
      current_version: '4.0.1.317',
      build: {
        kind: 'pr',
        dev: true,
        pr: 317,
        branch: null,
        commit: 'abcdef1',
        version: '4.0.1.317',
      },
    });
    await renderSection(hub);
    expect(
      screen.getByText('Development build: pull request #317, commit abcdef1'),
    ).toBeInTheDocument();
  });

  it('keeps Follow this build off while an update runs', async () => {
    await renderSection(
      setup({ channel: 'pr', updating: true, update_state: 'running' }, [build(317)]),
    );
    expect(await screen.findByRole('radio', { name: /^pull request #317/ })).toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'Follow this build' })).toBeDisabled();
  });

  it('checks with the token, says what it found and offers Install', async () => {
    const hub = setup();
    await renderSection(hub);
    expect(screen.queryByRole('button', { name: 'Install' })).toBeNull();
    await userEvent.type(screen.getByLabelText('GitHub token'), ' ghp_abc ');
    await userEvent.click(screen.getByRole('button', { name: 'Check' }));
    expect(hub.http.post).toHaveBeenCalledWith('/api/update-check', { token: 'ghp_abc' });
    await waitFor(() => expect(appSnackbar().current?.message).toBe('Version 4.1.0 is available.'));
    await userEvent.click(await screen.findByRole('button', { name: 'Install' }));
    expect(hub.update.pendingInstall).toEqual({ token: 'ghp_abc' });
  });

  it('turns Check off for a token the Hub would ignore', async () => {
    await renderSection(setup());
    await userEvent.type(screen.getByLabelText('GitHub token'), 'ghp abc');
    expect(screen.getByText('A token has letters, digits, - and _ only.')).toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'Check' })).toBeDisabled();
  });

  it('waits for the new update source to be saved before Check', async () => {
    await renderSection(setup(), true);
    expect(
      screen.getByText('Save the new update source before Check and Install use it.'),
    ).toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'Check' })).toBeDisabled();
  });

  it('points a version that needs the release bundle to its release page, without Install', async () => {
    const open = vi.spyOn(window, 'open').mockReturnValue(null);
    await renderSection(setup({ update_available: true, remote_version: '5.0.0' }));
    expect(
      screen.getByText('Version 5.0.0 is out: it installs with the release bundle only.'),
    ).toBeInTheDocument();
    expect(screen.queryByRole('button', { name: 'Install' })).toBeNull();
    await userEvent.click(screen.getByRole('button', { name: 'Release page' }));
    expect(open).toHaveBeenCalledWith(
      'https://github.com/Harmony-NG/harmony-ng/releases/tag/v5.0.0',
      '_blank',
      'noopener',
    );
    open.mockRestore();
  });

  it('says when a development build has no way back on the stable channel yet', async () => {
    await renderSection(setup({ current_version: '4.0.0.24', remote_version: '' }));
    expect(
      screen.getByText(
        'A development build is installed: this channel offers the way back once a release of 4.0.0 or newer is out.',
      ),
    ).toBeInTheDocument();
  });
});
