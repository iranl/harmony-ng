import { render, screen, within } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { tick } from 'svelte';
import type { Setup } from '../lib/backend';
import { Install, REMOTE_GUIDE } from '../lib/install.svelte';
import { fakeBackend, READY } from '../test/fake-backend';
import RemoteScreen from './RemoteScreen.svelte';

async function show(setup: Setup = READY, hubOnUsb = false) {
  const backend = fakeBackend(setup);
  backend.usbState.mockResolvedValue(hubOnUsb);
  const install = new Install(backend);
  await install.load();
  await install.showRemote();
  render(RemoteScreen, { install });
  await tick();
  return { backend, install };
}

const start = () => screen.getByRole('button', { name: 'Install on this remote' });

describe('RemoteScreen', () => {
  it('says what to plug in and what the install does, in the order of its steps', async () => {
    await show();
    expect(screen.getByRole('heading', { name: 'Plug in the remote' })).toBeInTheDocument();
    const before = screen.getByRole('list', { name: 'Before you start' });
    expect(before).toHaveTextContent(
      'USB data cable, on its bottom port (not the charging cradle)',
    );
    // No Hub on USB: nothing to unplug.
    expect(before).not.toHaveTextContent('Unplug the Hub');
    const steps = within(screen.getByRole('list', { name: 'Steps' })).getAllByRole('listitem');
    expect(steps.map((step) => step.querySelector('.title')?.textContent)).toEqual([
      'Open the remote',
      'Linux 6.18 system',
      'Install the remote interface',
    ]);
    // Nothing to run step by step any more: one install drives them all.
    expect(screen.queryByRole('button', { name: /^Run/ })).not.toBeInTheDocument();
  });

  it('says to unplug the Hub when one is on USB', async () => {
    const { backend } = await show(READY, true);
    expect(backend.usbState).toHaveBeenCalledWith(READY.script);
    expect(screen.getByRole('list', { name: 'Before you start' })).toHaveTextContent(
      'Unplug the Hub’s USB cable from this computer',
    );
  });

  it('says what to do when an older remote does not answer, and for the next remote', async () => {
    await show();
    expect(
      screen.getByText(/restart it with the USB cable plugged in, then start again/),
    ).toBeInTheDocument();
    expect(screen.getByText(/Another remote: unplug this one/)).toBeInTheDocument();
  });

  it('skips the backup only when asked, and never for the next remote', async () => {
    const { backend, install } = await show();
    await userEvent.click(screen.getByRole('switch', { name: /Skip the backup/ }));
    await userEvent.click(screen.getByRole('button', { name: 'Install on this remote' }));
    expect(backend.start).toHaveBeenCalledWith(
      READY.script,
      { device: 'remote', skipBackup: true },
      expect.any(Function),
    );
    backend.emit({ kind: 'event', event: { type: 'result', status: 'ok' } });
    await install.showRemote();
    expect(install.skipBackup).toBe(false);
  });

  it('starts install_remote.py through the window’s install_hub.py', async () => {
    const { backend, install } = await show();
    await userEvent.click(start());
    expect(backend.start).toHaveBeenCalledWith(
      READY.script,
      { device: 'remote', skipBackup: false },
      expect.any(Function),
    );
    expect(install.screen).toBe('run');
    expect(install.steps.map((step) => step.id)).toEqual([
      'detect',
      'network',
      'root',
      'backup',
      'kernel6',
      'deploy',
      'verify',
    ]);
  });

  it('cannot start without the installer or Python', async () => {
    await show({ ...READY, script: null });
    expect(start()).toBeDisabled();
  });

  it('shows why the install did not start, and stays', async () => {
    const { backend, install } = await show();
    backend.start.mockRejectedValueOnce({
      code: 'script_missing',
      path: '/bundle/tools/install_remote.py',
    });
    await userEvent.click(start());
    expect(install.screen).toBe('remote');
    expect(
      await screen.findByText('/bundle/tools/install_remote.py could not be found.'),
    ).toBeInTheDocument();
  });

  it('says how the last install of a remote stopped', async () => {
    const { backend, install } = await show();
    await userEvent.click(start());
    backend.emit({
      kind: 'event',
      event: {
        type: 'result',
        status: 'cancelled',
        error: {
          step: 'kernel6',
          code: 'cancelled',
          message: 'Cancelled: nothing more was done.',
          hint: 'Run the install again: it checks the remote and skips the steps already done.',
        },
      },
    });
    await tick();
    expect(install.screen).toBe('remote');
    expect(await screen.findByText('The install of the remote was stopped.')).toBeInTheDocument();
    expect(screen.getByText(/it checks the remote and skips the steps/)).toBeInTheDocument();
  });

  it('opens the remote guide and goes back to the Hub', async () => {
    const { backend, install } = await show();
    await userEvent.click(screen.getByRole('button', { name: 'Remote guide' }));
    expect(backend.openUrl).toHaveBeenCalledWith(REMOTE_GUIDE);
    await userEvent.click(screen.getByRole('button', { name: 'Back' }));
    expect([install.screen, install.device]).toEqual(['start', 'hub']);
  });
});
