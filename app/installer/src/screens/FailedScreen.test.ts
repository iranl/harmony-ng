import { render, screen } from '@testing-library/svelte';
import { setLocale } from '@ui/lib/i18n/index.svelte';
import userEvent from '@testing-library/user-event';
import { tick } from 'svelte';
import type { Output } from '../lib/backend';
import { Install } from '../lib/install.svelte';
import { fakeBackend } from '../test/fake-backend';
import FailedScreen from './FailedScreen.svelte';

const ROOT_FAILED: Output = {
  kind: 'event',
  event: {
    type: 'result',
    status: 'failed',
    error: {
      step: 'root',
      code: 'usb_timeout',
      message: 'The Hub did not answer on USB.',
      hint: 'Unplug the Hub and retry.',
    },
  },
};

async function failed(output: Output, remote = false) {
  const backend = fakeBackend();
  const install = new Install(backend);
  await install.load();
  await (remote ? install.startRemote() : install.start());
  backend.emit(output);
  render(FailedScreen, { install });
  await tick();
  return { backend, install };
}

describe('FailedScreen', () => {
  afterEach(async () => {
    await setLocale('en');
    localStorage.clear();
  });

  it('shows the failed step, its message and its hint', async () => {
    await failed(ROOT_FAILED);
    expect(screen.getByRole('heading', { name: 'The install stopped' })).toBeInTheDocument();
    expect(screen.getByText('At the step Open the Hub')).toBeInTheDocument();
    expect(await screen.findByText('The Hub did not answer on USB.')).toHaveAttribute(
      'role',
      'alert',
    );
    expect(screen.getByText('Unplug the Hub and retry.')).toBeInTheDocument();
  });

  it('shows the message and the hint in the window’s language, by their keys', async () => {
    await setLocale('de');
    await failed({
      kind: 'event',
      event: {
        type: 'result',
        status: 'failed',
        error: {
          step: 'root',
          code: 'root_failed',
          message: 'The root tool stopped (exit status 1); see its output.',
          key: 'error.root_failed',
          params: { status: 1 },
          hint: 'Fix the cause it names, then run the install again.',
          hint_key: 'hint.root_failed',
        },
      },
    });
    expect(
      await screen.findByText(
        'Das Öffnen des Hubs wurde abgebrochen (Exit-Code 1); siehe Debug-Protokoll.',
      ),
    ).toHaveAttribute('role', 'alert');
    expect(
      screen.getByText(/^Beheben Sie die im Debug-Protokoll genannte Ursache/),
    ).toBeInTheDocument();
  });

  it('retries, which runs the installer again', async () => {
    const { backend, install } = await failed(ROOT_FAILED);
    await userEvent.click(screen.getByRole('button', { name: 'Retry' }));
    expect(backend.start).toHaveBeenCalledTimes(2);
    expect(install.screen).toBe('run');
  });

  it('explains a failure of the runner itself, with its detail', async () => {
    await failed({ kind: 'failure', code: 'unsupported_version', detail: 'contract version 2' });
    expect(screen.queryByText(/At the step/)).not.toBeInTheDocument();
    expect(await screen.findByText(/This installer is newer than this app/)).toHaveAttribute(
      'role',
      'alert',
    );
    expect(screen.getByText('contract version 2')).toBeInTheDocument();
  });

  it('after a remote: its step names, no Hub address, and Retry runs the remote again', async () => {
    const { backend } = await failed(
      {
        kind: 'event',
        event: {
          type: 'result',
          status: 'failed',
          hub: { address: '192.0.2.10' },
          error: { step: 'detect', code: 'no_remote', message: 'No remote', hint: 'Plug it in' },
        },
      },
      true,
    );
    expect(screen.getByText('At the step Find the remote')).toBeInTheDocument();
    expect(screen.queryByText(/Hub address for the next run/)).not.toBeInTheDocument();
    await userEvent.click(screen.getByRole('button', { name: 'Retry' }));
    expect(backend.start).toHaveBeenLastCalledWith(
      expect.any(String),
      { device: 'remote', skipBackup: false },
      expect.any(Function),
    );
  });
});
