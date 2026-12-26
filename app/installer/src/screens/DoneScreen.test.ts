import { cleanup, render, screen } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { tick } from 'svelte';
import type { ResultEvent } from '../lib/backend';
import { Install } from '../lib/install.svelte';
import { fakeBackend } from '../test/fake-backend';
import DoneScreen from './DoneScreen.svelte';

async function done(
  result: Omit<ResultEvent, 'type' | 'status'>,
  remote = false,
  recovery = false,
) {
  const backend = fakeBackend();
  const install = new Install(backend);
  await install.load();
  if (recovery) install.showRecovery();
  await (recovery ? install.startRecovery() : remote ? install.startRemote() : install.start());
  backend.emit({ kind: 'event', event: { type: 'result', status: 'ok', ...result } });
  render(DoneScreen, { install });
  await tick();
  return { backend, install };
}

describe('DoneScreen', () => {
  it('gives the Hub address, opens its web UI and says where the backup is', async () => {
    const { backend } = await done({
      hub: { address: '192.0.2.10', web_ui: 'http://192.0.2.10/app/' },
      backup: '/home/user/backups/hub.tar',
    });
    expect(screen.getByRole('heading', { name: 'Harmony-NG is installed' })).toBeInTheDocument();
    expect(screen.getByText('Hub address').closest('li')).toHaveTextContent('192.0.2.10');
    expect(screen.getByText('/home/user/backups/hub.tar')).toBeInTheDocument();
    await userEvent.click(screen.getByRole('button', { name: 'Open the web UI' }));
    expect(backend.openUrl).toHaveBeenCalledWith('http://192.0.2.10/app/');
    await userEvent.click(screen.getByRole('button', { name: 'Close' }));
    expect(backend.quit).toHaveBeenCalledOnce();
  });

  it('leaves out what the result does not give', async () => {
    await done({});
    expect(screen.queryByText('Hub address')).not.toBeInTheDocument();
    expect(screen.queryByText('Backup of the original firmware')).not.toBeInTheDocument();
    expect(screen.queryByRole('button', { name: 'Open the web UI' })).not.toBeInTheDocument();
  });

  it('says that there is no way back after a skipped backup, and only then', async () => {
    await done({ rollback: 'none' });
    expect(await screen.findByText(/no way back to Logitech’s firmware/)).toBeInTheDocument();
    cleanup();
    await done({ rollback: 'none' }, true);
    expect(await screen.findByText(/no way back to this remote’s original/)).toBeInTheDocument();
    cleanup();
    await done({ backup: '/b.tar' });
    expect(screen.queryByText(/no way back/)).not.toBeInTheDocument();
  });

  it('after a repair: the Hub, or the remote it found', async () => {
    await done({}, false, true);
    expect(screen.getByRole('heading', { name: 'The Hub is repaired' })).toBeInTheDocument();
    cleanup();
    await done({ remote: { address: '192.168.2.1', paired: false } }, false, true);
    expect(screen.getByRole('heading', { name: 'The remote is repaired' })).toBeInTheDocument();
    expect(screen.getByText(/runs Harmony-NG again, with its settings/)).toBeInTheDocument();
  });

  it('offers to install a remote next', async () => {
    const { install } = await done({});
    expect(screen.getByText(/also runs on the Harmony screen remotes/)).toBeInTheDocument();
    await userEvent.click(screen.getByRole('button', { name: 'Install a remote' }));
    expect([install.screen, install.device]).toEqual(['remote', 'remote']);
  });

  it('after a remote: Remote ready, its interface’s version, its backup, the next remote', async () => {
    const { install } = await done(
      {
        remote: { address: '192.168.2.1', version: '4.1.0', paired: true },
        backup: '/home/user/backups/remote/remote_backup_1.tar',
      },
      true,
    );
    expect(screen.getByRole('heading', { name: 'Remote ready' })).toBeInTheDocument();
    expect(screen.getByText('Remote interface (remote_ui)').closest('li')).toHaveTextContent(
      '4.1.0',
    );
    expect(screen.getByText('Paired with the Hub')).toBeInTheDocument();
    expect(screen.queryByText(/Not paired/)).not.toBeInTheDocument();
    expect(screen.getByText('Backup of the remote’s original files')).toBeInTheDocument();
    expect(screen.getByText('/home/user/backups/remote/remote_backup_1.tar')).toBeInTheDocument();
    expect(screen.queryByText('Hub address')).not.toBeInTheDocument();
    expect(screen.queryByRole('button', { name: 'Open the web UI' })).not.toBeInTheDocument();
    await userEvent.click(screen.getByRole('button', { name: 'Another remote' }));
    expect(install.screen).toBe('remote');
  });

  it('says how to pair a remote that is not paired yet, and finishes', async () => {
    const { backend } = await done({ remote: { address: '192.168.2.1', paired: false } }, true);
    expect(screen.getByText('Not paired with a Hub yet').closest('li')).toHaveTextContent(
      'Start Pairing to Hub',
    );
    expect(screen.queryByText('Remote interface (remote_ui)')).not.toBeInTheDocument();
    await userEvent.click(screen.getByRole('button', { name: 'Finish' }));
    expect(backend.quit).toHaveBeenCalledOnce();
  });
});
