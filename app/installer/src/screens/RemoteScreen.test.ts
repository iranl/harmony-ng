import { render, screen, within } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { tick } from 'svelte';
import type { ToolOpened } from '../lib/backend';
import { REMOTE_GUIDE, Remotes } from '../lib/remotes.svelte';
import { fakeBackend, READY } from '../test/fake-backend';
import RemoteScreen from './RemoteScreen.svelte';

const CLOSE_TEXT = 'The step has ended. Press Enter to close this window.';

function show(script: string | null = READY.script) {
  const backend = fakeBackend();
  const remotes = new Remotes(backend, () => script);
  remotes.show();
  render(RemoteScreen, { remotes });
  return { backend, remotes };
}

const run = (step: string) => screen.getByRole('button', { name: `Run: ${step}` });

describe('RemoteScreen', () => {
  it('says what to plug in and lists the steps in the order a stock remote needs them', () => {
    show();
    expect(
      screen.getByRole('heading', { name: 'Install Harmony-NG on a remote' }),
    ).toBeInTheDocument();
    const before = screen.getByRole('list', { name: 'Before you start' });
    expect(before).toHaveTextContent('Unplug the Hub’s USB cable');
    expect(before).toHaveTextContent('USB data cable');
    const steps = within(screen.getByRole('list', { name: 'Steps' })).getAllByRole('listitem');
    expect(steps.map((step) => step.querySelector('.title')?.textContent)).toEqual([
      'Open the remote',
      'Linux 6.18 system',
      'Install Harmony-NG',
    ]);
  });

  it('says the system and the interface are run again with each release', () => {
    show();
    const steps = within(screen.getByRole('list', { name: 'Steps' })).getAllByRole('listitem');
    expect(steps[1]).toHaveTextContent('again with each new Harmony-NG release');
    expect(steps[2]).toHaveTextContent(
      'Run it again with each new release, after the Linux 6.18 system.',
    );
    expect(steps[0]).not.toHaveTextContent('each new');
  });

  it('says what to do when an older remote does not answer', () => {
    show();
    expect(
      screen.getByText(
        'A remote set up with an older release may not answer once plugged back in: restart it with the USB cable plugged in, then run the step again.',
      ),
    ).toBeInTheDocument();
  });

  it('opens each step in a terminal with the window’s install_hub.py', async () => {
    const { backend } = show();
    await userEvent.click(run('Open the remote'));
    expect(backend.openRemoteTool).toHaveBeenCalledWith('root', READY.script, CLOSE_TEXT);
    expect(
      await screen.findByText(
        'Open the remote runs in a terminal window: answer its questions there.',
      ),
    ).toBeInTheDocument();
    // Another remote, or the next step: run again.
    await userEvent.click(run('Install Harmony-NG'));
    expect(backend.openRemoteTool).toHaveBeenLastCalledWith('deploy', READY.script, CLOSE_TEXT);
    expect(
      await screen.findByText(
        'Install Harmony-NG runs in a terminal window: answer its questions there.',
      ),
    ).toBeInTheDocument();
    expect(screen.queryByText(/Open the remote runs/)).not.toBeInTheDocument();
  });

  it('opens one step at a time', async () => {
    const { backend, remotes } = show();
    let finish: (opened: ToolOpened) => void = () => {};
    backend.openRemoteTool.mockImplementationOnce(
      () => new Promise<ToolOpened>((resolve) => (finish = resolve)),
    );
    await userEvent.click(run('Linux 6.18 system'));
    expect(run('Open the remote')).toBeDisabled();
    expect(run('Install Harmony-NG')).toBeDisabled();
    await userEvent.click(run('Linux 6.18 system'));
    await remotes.open('deploy');
    expect(backend.openRemoteTool).toHaveBeenCalledOnce();
    finish({ kind: 'terminal' });
    await tick();
    await tick();
    expect(run('Open the remote')).toBeEnabled();
  });

  it('gives the commands to run when no terminal opens, and why', async () => {
    const { backend } = show();
    backend.openRemoteTool.mockResolvedValueOnce({
      kind: 'manual',
      command: 'cd /bundle\npython3 /bundle/remote/setup_remote.py',
      detail: 'Not authorized to send Apple events to Terminal.',
    });
    await userEvent.click(run('Open the remote'));
    expect(await screen.findByText(/No terminal window could be opened/)).toBeInTheDocument();
    expect(
      screen.getByText('The terminal said: Not authorized to send Apple events to Terminal.'),
    ).toBeInTheDocument();
    expect(screen.getByLabelText('Commands to run')).toHaveTextContent(
      'python3 /bundle/remote/setup_remote.py',
    );
    // No terminal at all: no detail.
    backend.openRemoteTool.mockResolvedValueOnce({ kind: 'manual', command: 'x', detail: null });
    await userEvent.click(run('Open the remote'));
    await tick();
    expect(screen.queryByText(/The terminal said/)).not.toBeInTheDocument();
  });

  it('shows why a step did not start, until the next try', async () => {
    const { backend } = show();
    await userEvent.click(run('Open the remote'));
    expect(await screen.findByText(/runs in a terminal window/)).toBeInTheDocument();
    backend.openRemoteTool.mockRejectedValueOnce({
      code: 'script_missing',
      path: '/bundle/remote/setup_remote.py',
    });
    await userEvent.click(run('Open the remote'));
    expect(
      await screen.findByText('/bundle/remote/setup_remote.py could not be found.'),
    ).toBeInTheDocument();
    // The earlier start is no longer what the window says.
    expect(screen.queryByText(/runs in a terminal window/)).not.toBeInTheDocument();
    backend.openRemoteTool.mockRejectedValueOnce({ code: 'python_missing' });
    await userEvent.click(run('Open the remote'));
    expect(await screen.findByText('Python 3.13 or newer was not found.')).toBeInTheDocument();
    await userEvent.click(run('Open the remote'));
    await tick();
    expect(screen.queryByRole('alert')).not.toBeInTheDocument();
  });

  it('names install_hub.py when the window has none to find the tools by', async () => {
    const { backend } = show(null);
    await userEvent.click(run('Open the remote'));
    expect(await screen.findByText('install_hub.py could not be found.')).toBeInTheDocument();
    expect(backend.openRemoteTool).not.toHaveBeenCalled();
  });

  it('opens the remote guide and goes back', async () => {
    const { backend, remotes } = show();
    await userEvent.click(screen.getByRole('button', { name: 'Remote guide' }));
    expect(backend.openUrl).toHaveBeenCalledWith(REMOTE_GUIDE);
    await userEvent.click(screen.getByRole('button', { name: 'Back' }));
    expect(remotes.shown).toBe(false);
  });

  it('starts clean each time it shows', async () => {
    const { backend, remotes } = show();
    backend.openRemoteTool.mockRejectedValueOnce({ code: 'python_missing' });
    await remotes.open('root');
    await remotes.open('deploy');
    expect(remotes.opened).not.toBeNull();
    remotes.hide();
    remotes.show();
    expect(remotes.opened).toBeNull();
    expect(remotes.error).toBeNull();
    backend.openRemoteTool.mockRejectedValueOnce({ code: 'python_missing' });
    await remotes.open('root');
    remotes.show();
    expect(remotes.error).toBeNull();
  });
});
