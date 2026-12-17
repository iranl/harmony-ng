import { render, screen } from '@testing-library/svelte';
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
  it('says what the install needs and starts it', async () => {
    const { backend } = await show();
    expect(
      screen.getByRole('heading', { name: 'Install Harmony-NG on a Hub' }),
    ).toBeInTheDocument();
    expect(screen.getByRole('heading', { name: 'What you need' })).toBeInTheDocument();
    const needs = screen.getByRole('list', { name: 'What you need' });
    expect(needs).toHaveTextContent('A USB data cable');
    expect(needs).toHaveTextContent('Wi-Fi network');
    expect(needs).toHaveTextContent('Python 3.13 on this computer');
    expect(screen.getByText('Installer: /bundle/tools/install_hub.py')).toBeInTheDocument();
    // Found beside the app: no warning about running a file the user picked.
    expect(screen.queryByText(/runs as a program/)).not.toBeInTheDocument();
    await userEvent.click(screen.getByRole('button', { name: 'Start' }));
    expect(backend.start).toHaveBeenCalledOnce();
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

  it('says that a stopped install resumes where it stopped', async () => {
    const { install } = await show();
    install.stopped = true;
    expect(await screen.findByText(/already has are skipped/)).toBeInTheDocument();
  });

  it('shows what the installer said when it stopped, its hint included', async () => {
    const { install } = await show();
    install.stopped = true;
    install.stopReason = {
      step: 'kernel6',
      code: 'interrupted',
      message: 'Interrupted.',
      hint: 'Do not restart the Hub and run install_hub.py again at once.',
    };
    expect(await screen.findByText('Interrupted.')).toBeInTheDocument();
    expect(screen.getByText(/Do not restart the Hub/)).toBeInTheDocument();
  });

  it('says why a start failed', async () => {
    const { backend, install } = await show();
    backend.start.mockRejectedValueOnce({ code: 'busy' });
    await install.start();
    expect(await screen.findByText('An install is already running.')).toBeInTheDocument();
  });
});
