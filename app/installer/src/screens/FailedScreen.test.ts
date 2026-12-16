import { render, screen } from '@testing-library/svelte';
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

async function failed(output: Output) {
  const backend = fakeBackend();
  const install = new Install(backend);
  await install.load();
  await install.start();
  backend.emit(output);
  render(FailedScreen, { install });
  await tick();
  return { backend, install };
}

describe('FailedScreen', () => {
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

  it('retries, which runs the installer again', async () => {
    const { backend, install } = await failed(ROOT_FAILED);
    await userEvent.click(screen.getByRole('button', { name: 'Retry' }));
    expect(backend.start).toHaveBeenCalledTimes(2);
    expect(install.screen).toBe('run');
  });

  it('exports the log and says where it went', async () => {
    const { backend } = await failed(ROOT_FAILED);
    await userEvent.click(screen.getByRole('button', { name: 'Export log' }));
    expect(backend.pickLogPath).toHaveBeenCalledWith('harmony-ng-install.log');
    expect(backend.exportLog).toHaveBeenCalledWith('/home/user/harmony-ng-install.log');
    expect(screen.getByRole('status')).toHaveTextContent(
      'Log saved to /home/user/harmony-ng-install.log',
    );
  });

  it('says when the log could not be saved', async () => {
    const { backend } = await failed(ROOT_FAILED);
    backend.exportLog.mockRejectedValueOnce({ code: 'write', detail: 'read-only' });
    await userEvent.click(screen.getByRole('button', { name: 'Export log' }));
    expect(screen.getByRole('status')).toHaveTextContent(
      'The log could not be saved: Something went wrong: read-only',
    );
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
});
