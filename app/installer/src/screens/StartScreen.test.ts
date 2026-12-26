import { render, screen } from '@testing-library/svelte';
import { setLocale } from '@ui/lib/i18n/index.svelte';
import userEvent from '@testing-library/user-event';
import { tick } from 'svelte';
import { Install } from '../lib/install.svelte';
import { fakeBackend, READY } from '../test/fake-backend';
import type { Setup } from '../lib/backend';
import StartScreen from './StartScreen.svelte';

async function show(setup: Setup = READY) {
  const backend = fakeBackend(setup);
  const install = new Install(backend);
  await install.load();
  render(StartScreen, { install });
  await tick();
  return { backend, install };
}

describe('StartScreen', () => {
  afterEach(async () => {
    await setLocale('en');
    localStorage.clear();
  });

  it('says what the install needs and starts it', async () => {
    const { backend } = await show();
    expect(
      screen.getByRole('heading', { name: 'What do you want to install?' }),
    ).toBeInTheDocument();
    expect(screen.getByRole('heading', { name: 'A Hub over USB' })).toBeInTheDocument();
    const needs = screen.getByRole('list', { name: 'A Hub over USB' });
    expect(needs).toHaveTextContent('A USB data cable');
    expect(needs).toHaveTextContent('Wi-Fi network');
    expect(needs).toHaveTextContent('Python 3.13 on this computer');
    expect(screen.getByText('Installer: /bundle/tools/install_hub.py')).toBeInTheDocument();
    // Found beside the app: no warning about running a file the user picked.
    expect(screen.queryByText(/runs as a program/)).not.toBeInTheDocument();
    await userEvent.click(screen.getByRole('button', { name: 'Start' }));
    expect(backend.start).toHaveBeenCalledOnce();
  });

  it('starts fresh on a second-hand Hub only when asked', async () => {
    const { backend } = await show();
    const fresh = screen.getByRole('switch', { name: /Second-hand Hub/ });
    expect(fresh).not.toBeChecked();
    await userEvent.click(screen.getByRole('button', { name: 'Start' }));
    expect(backend.start).toHaveBeenLastCalledWith(
      READY.script,
      { device: 'hub', hubIp: null, startFresh: false, skipBackup: false, ubootNg: false },
      expect.any(Function),
    );
    await userEvent.click(fresh);
    await userEvent.click(screen.getByRole('button', { name: 'Start' }));
    expect(backend.start).toHaveBeenLastCalledWith(
      READY.script,
      { device: 'hub', hubIp: null, startFresh: true, skipBackup: false, ubootNg: false },
      expect.any(Function),
    );
  });

  it('installs USB recovery only when asked', async () => {
    const { backend } = await show();
    const recovery = screen.getByRole('switch', { name: /USB recovery/ });
    expect(recovery).not.toBeChecked();
    await userEvent.click(recovery);
    await userEvent.click(screen.getByRole('button', { name: 'Start' }));
    expect(backend.start).toHaveBeenLastCalledWith(
      READY.script,
      { device: 'hub', hubIp: null, startFresh: false, skipBackup: false, ubootNg: true },
      expect.any(Function),
    );
  });

  it('asks for the script when none is next to the app', async () => {
    const { backend } = await show({ ...READY, script: null });
    expect(await screen.findByText(/install_hub\.py was not found/)).toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'Start' })).toBeDisabled();
    await userEvent.click(screen.getByRole('button', { name: 'Choose install_hub.py' }));
    expect(backend.pickScript).toHaveBeenCalledOnce();
    expect(await screen.findByText('Installer: /picked/install_hub.py')).toBeInTheDocument();
    expect(screen.getByText(/runs as a program on this computer/)).toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'Start' })).toBeEnabled();
  });

  it("does not list the archive's own Python as something to have", async () => {
    await show({ ...READY, python: { status: 'found', version: '3.13', bundled: true } });
    const needs = screen.getByRole('list', { name: 'A Hub over USB' });
    expect(needs).toHaveTextContent('A USB data cable');
    expect(needs).not.toHaveTextContent('Python');
    expect(screen.getByRole('button', { name: 'Start' })).toBeEnabled();
  });

  it('says when Python is missing or too old, and cannot start', async () => {
    await show({ ...READY, python: { status: 'missing' } });
    expect(
      await screen.findByText(/Python 3\.13 or newer is needed and was not found/),
    ).toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'Start' })).toBeDisabled();
    document.body.innerHTML = '';

    await show({ ...READY, python: { status: 'too_old', version: '3.12' } });
    expect(await screen.findByText(/Python 3\.12 is too old/)).toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'Start' })).toBeDisabled();
  });

  it('promises skipped steps after a stop only when it knows the Hub', async () => {
    const { install } = await show();
    install.stopped = true;
    expect(await screen.findByText('The install was stopped.')).toBeInTheDocument();
    expect(screen.queryByText(/already has are skipped/)).not.toBeInTheDocument();
    expect(screen.queryByRole('button', { name: 'Forget this address' })).not.toBeInTheDocument();
  });

  it('shows the Hub the next run is given, and forgets it on request', async () => {
    const { backend, install } = await show();
    await install.start();
    const error = { step: 'root' as const, code: 'interrupted', message: 'Interrupted.' };
    backend.emit({
      kind: 'event',
      event: { type: 'result', status: 'cancelled', hub: { address: '10.0.0.99' }, error },
    });
    expect(await screen.findByText('Hub address for the next run: 10.0.0.99')).toBeInTheDocument();
    expect(
      screen.getByText(/answers at this address, the steps it already has are skipped/),
    ).toBeInTheDocument();
    await userEvent.click(screen.getByRole('button', { name: 'Forget this address' }));
    expect(screen.queryByText('Hub address for the next run: 10.0.0.99')).not.toBeInTheDocument();
    await userEvent.click(screen.getByRole('button', { name: 'Start' }));
    expect(backend.start).toHaveBeenLastCalledWith(
      READY.script,
      { device: 'hub', hubIp: null, startFresh: false, skipBackup: false, ubootNg: false },
      expect.any(Function),
    );
  });

  it('shows what the installer said when it stopped, its hint included', async () => {
    const { install } = await show();
    install.stopped = true;
    install.stopReason = {
      step: 'kernel6',
      code: 'interrupted',
      message: 'Interrupted.',
      hint: 'Do not restart the Hub and run the install again at once.',
    };
    expect(await screen.findByText('Interrupted.')).toBeInTheDocument();
    expect(screen.getByText(/Do not restart the Hub/)).toBeInTheDocument();
  });

  it('says why it stopped in the window’s language, the tool’s stop included', async () => {
    await setLocale('fr');
    const { install } = await show();
    install.stopped = true;
    install.stopReason = {
      step: 'deploy',
      code: 'interrupted',
      message: 'Interrupted. deploy_hub.py was stopped in the middle of its step and ended it.',
      key: 'error.interrupted_stop',
      params: { stop: { key: 'stop.ended', params: { tool: 'deploy_hub.py' } } },
      hint: 'Run the install again: it checks the Hub and skips the steps already done.',
      hint_key: 'hint.resume',
    };
    expect(
      await screen.findByText(
        'Interrompu : deploy_hub.py a été arrêté au milieu de son étape et l’a terminée.',
      ),
    ).toBeInTheDocument();
    expect(screen.getByText(/^Relancez l’installation : elle vérifie le Hub/)).toBeInTheDocument();
  });

  it('says why a start failed', async () => {
    const { backend, install } = await show();
    backend.start.mockRejectedValueOnce({ code: 'busy' });
    await install.start();
    expect(await screen.findByText('An install is already running.')).toBeInTheDocument();
  });

  it('opens the remote screen for a Hub already done', async () => {
    const { install } = await show();
    await userEvent.click(screen.getByRole('button', { name: 'Install a remote' }));
    expect([install.screen, install.device]).toEqual(['remote', 'remote']);
  });
});
