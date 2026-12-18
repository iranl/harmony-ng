import { render, screen } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { tick } from 'svelte';
import type { ResultEvent } from '../lib/backend';
import { Install } from '../lib/install.svelte';
import { Remotes } from '../lib/remotes.svelte';
import { fakeBackend } from '../test/fake-backend';
import DoneScreen from './DoneScreen.svelte';

async function done(result: Omit<ResultEvent, 'type' | 'status'>) {
  const backend = fakeBackend();
  const install = new Install(backend);
  await install.load();
  await install.start();
  backend.emit({ kind: 'event', event: { type: 'result', status: 'ok', ...result } });
  const remotes = new Remotes(backend, () => install.script);
  render(DoneScreen, { install, remotes });
  await tick();
  return { backend, remotes };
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

  it('offers to install a remote next', async () => {
    const { remotes } = await done({});
    expect(screen.getByText(/also runs on the Harmony screen remotes/)).toBeInTheDocument();
    await userEvent.click(screen.getByRole('button', { name: 'Install a remote' }));
    expect(remotes.shown).toBe(true);
  });
});
