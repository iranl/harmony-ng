import { render, screen, within } from '@testing-library/svelte';
import { setLocale } from '@ui/lib/i18n/index.svelte';
import userEvent from '@testing-library/user-event';
import { tick } from 'svelte';
import { ti } from '../lib/i18n/index.svelte';
import type { Output } from '../lib/backend';
import { Install } from '../lib/install.svelte';
import { fakeBackend, READY, step, uncutStep } from '../test/fake-backend';
import RunScreen from './RunScreen.svelte';

async function running(setup = READY, remote = false) {
  const backend = fakeBackend(setup);
  const install = new Install(backend);
  await install.load();
  await (remote ? install.startRemote() : install.start());
  render(RunScreen, { install });
  return { backend, install };
}

function row(name: string): HTMLElement {
  const steps = screen.getByRole('list', { name: ti('steps.label') });
  const item = within(steps)
    .getAllByRole('listitem')
    .find((li) => li.textContent?.includes(name));
  if (!item) throw new Error(`no step ${name}`);
  return item;
}

describe('RunScreen', () => {
  afterEach(async () => {
    await setLocale('en');
    localStorage.clear();
  });

  it('says why a stop takes time, and offers no second Cancel meanwhile', async () => {
    const { backend, install } = await running();
    await userEvent.click(screen.getByRole('button', { name: 'Cancel' }));
    expect(backend.cancel).toHaveBeenCalledOnce();
    expect(await screen.findByText(/given up to a minute to clean up/)).toBeInTheDocument();
    expect(screen.getByRole('button', { name: /Cancel/ })).toBeDisabled();
    install.stopping = 'quit';
    expect(await screen.findByText(/then the app closes/)).toBeInTheDocument();
  });

  it('says that writing the system is never cut short, and that a stop waits for it', async () => {
    const { backend, install } = await running({ ...READY, stop_mode: 'kill' }, true);
    backend.emit(uncutStep('kernel6'));
    expect(
      await screen.findByText(/keep the remote on its USB cable\. This part is never cut short/),
    ).toBeInTheDocument();
    install.stopping = 'cancel';
    expect(
      await screen.findByText(/^Stopping once the Linux 6\.18 system is written/),
    ).toBeInTheDocument();
  });

  it('says on Windows that the running step ends at once', async () => {
    const { install } = await running({ ...READY, stop_mode: 'kill' });
    await userEvent.click(screen.getByRole('button', { name: 'Cancel' }));
    expect(
      await screen.findByText(/^Stopping\. On Windows the running step is ended at once/),
    ).toBeInTheDocument();
    install.stopping = 'quit';
    expect(await screen.findByText(/then the app closes\. On Windows/)).toBeInTheDocument();
  });

  it('offers to skip a backup only while it runs, and again after a no', async () => {
    const { backend } = await running(READY, true);
    const progress = (skippable?: true): Output => ({
      kind: 'event',
      event: { type: 'step', id: 'root', status: 'progress', message: 'Opening', skippable },
    });
    backend.emit(progress());
    expect(screen.queryByRole('button', { name: /Skip the backup/ })).not.toBeInTheDocument();
    backend.emit(progress(true));
    await userEvent.click(await screen.findByRole('button', { name: /Skip the backup/ }));
    expect(backend.skipBackup).toHaveBeenCalledOnce();
    expect(screen.getByRole('button', { name: /Skip the backup/ })).toBeDisabled();
    // The tool asks, as no other backup is there; it has its own words and the reason.
    backend.emit({
      kind: 'event',
      event: {
        type: 'prompt',
        id: 'tool_confirm',
        kind: 'confirm',
        label: 'No way back. Go on without a backup? [y/N]',
        default: false,
      },
    });
    expect(await screen.findByText(/Go on without a backup/)).toBeInTheDocument();
    await userEvent.click(screen.getByRole('button', { name: 'No' }));
    expect(backend.answer).toHaveBeenCalledWith({ id: 'tool_confirm', value: false });
    expect(await screen.findByRole('button', { name: /Skip the backup/ })).toBeEnabled();
    backend.emit(progress());
    await vi.waitFor(() =>
      expect(screen.queryByRole('button', { name: /Skip the backup/ })).not.toBeInTheDocument(),
    );
  });

  it('says what to try as soon as the USB link is found slow', async () => {
    const { backend } = await running(READY, true);
    const speed = (slow: boolean): Output => ({
      kind: 'event',
      event: {
        type: 'step',
        id: 'root',
        status: 'progress',
        message: 'Opening',
        speed: { up_kbps: 24, down_kbps: 21, slow },
      },
    });
    backend.emit(speed(false));
    await tick();
    expect(screen.queryByText(/USB link is slow/)).not.toBeInTheDocument();
    backend.emit(speed(true));
    expect(
      await screen.findByText(/slow \(21 KB\/s\).*not a hub, dock or monitor/),
    ).toBeInTheDocument();
  });

  it('lists every step with its live status', async () => {
    const { backend } = await running();
    backend.emit(step('detect', 'done'));
    backend.emit(step('wifi', 'skipped'));
    backend.emit(step('root', 'failed'));
    backend.emit(step('backup', 'progress', 40));
    await tick();
    expect(
      within(screen.getByRole('list', { name: 'Install steps' })).getAllByRole('listitem'),
    ).toHaveLength(7);
    expect(row('Find the Hub')).toHaveTextContent('Done');
    expect(row('Find the Hub')).toHaveTextContent('detect done');
    expect(row('Wi-Fi')).toHaveTextContent('Skipped');
    expect(row('Open the Hub')).toHaveTextContent('Failed');
    expect(row('Back up the original firmware')).toHaveTextContent('40%');
    expect(row('Check the Hub')).toHaveTextContent('Waiting');
    backend.emit(step('backup', 'start'));
    await tick();
    expect(row('Back up the original firmware')).toHaveTextContent('In progress');
  });

  it('shows one progress bar, for the install; the step percentage stays in its row', async () => {
    const { backend } = await running();
    backend.emit(step('detect', 'done'));
    backend.emit(step('backup', 'progress', 75));
    await tick();
    const bars = screen.getAllByRole('progressbar');
    expect(bars).toHaveLength(1);
    expect(bars[0]).toHaveAccessibleName('Install steps');
    expect(bars[0]).toHaveAttribute('aria-valuenow', '1');
    expect(row('Back up the original firmware')).toHaveTextContent('75%');
  });

  it('shows a transfer’s amount, rate and time left in its row, and when it stalls', async () => {
    vi.useFakeTimers();
    let time = 0;
    const backend = fakeBackend();
    const install = new Install(backend, () => time);
    await install.load();
    await install.start();
    render(RunScreen, { install });
    const counts = (done: number) =>
      backend.emit({
        kind: 'event',
        event: {
          type: 'step',
          id: 'backup',
          status: 'progress',
          message: 'Stock backup of /cache and /data',
          percent: Math.floor((done * 100) / 43_000_000),
          done_bytes: done,
          total_bytes: 43_000_000,
        },
      });
    counts(18_116_000);
    time = 4000;
    counts(18_200_000);
    await tick();
    const backup = row('Back up the original firmware');
    expect(backup).toHaveTextContent('42%');
    expect(backup).toHaveTextContent(
      'Stock backup of /cache and /data · 18.2 of 43 MB · 21 kB/s · about 20 min left',
    );
    time = 19_000;
    await vi.advanceTimersByTimeAsync(1000);
    expect(backup).toHaveTextContent('18.2 of 43 MB · no data for 15 sec');
    expect(backup).not.toHaveTextContent('left');
    vi.useRealTimers();
  });

  it('shows the first boot’s time against its limit', async () => {
    const { backend } = await running();
    backend.emit({
      kind: 'event',
      event: {
        type: 'step',
        id: 'kernel6',
        status: 'progress',
        message: 'Switching to the Linux 6.18 system',
        elapsed_s: 125,
        limit_s: 600,
      },
    });
    await tick();
    expect(row('Linux 6.18 system')).toHaveTextContent('2:05 of at most 10:00');
  });

  it('announces the step that moves to screen readers', async () => {
    const { backend } = await running();
    backend.emit(step('root', 'start'));
    await tick();
    expect(document.querySelector('[aria-live="polite"]')).toHaveTextContent(
      'Open the Hub: root start',
    );
  });

  it('warns while the Hub is being written', async () => {
    const { backend } = await running();
    expect(screen.queryByText(/keep it plugged in/)).not.toBeInTheDocument();
    backend.emit(step('kernel6', 'start'));
    await tick();
    expect(
      await screen.findByText('The Hub is being written: keep it plugged in.'),
    ).toBeInTheDocument();
  });

  it('names the remote’s steps and warns while the remote is being written', async () => {
    const { backend } = await running(READY, true);
    expect(
      within(screen.getByRole('list', { name: ti('steps.label') })).getAllByRole('listitem'),
    ).toHaveLength(7);
    expect(row('Check the remote')).toBeInTheDocument();
    expect(row('USB network')).toBeInTheDocument();
    backend.emit(step('deploy', 'start'));
    expect(
      await screen.findByText('The remote is being written: keep it on its USB cable.'),
    ).toBeInTheDocument();
  });

  it('cancels from its Cancel button', async () => {
    const { backend } = await running();
    await userEvent.click(screen.getByRole('button', { name: 'Cancel' }));
    expect(backend.cancel).toHaveBeenCalledOnce();
  });

  it('shows a prompt as a sheet titled with its step and sends the answer', async () => {
    const { backend } = await running();
    backend.emit(step('wifi', 'start'));
    backend.emit({
      kind: 'event',
      event: { type: 'prompt', id: 'wifi_ssid', kind: 'text', label: 'Wi-Fi network name' },
    });
    await tick();
    const sheet = screen.getByRole('dialog', { name: 'Wi-Fi' });
    await userEvent.type(within(sheet).getByLabelText('Wi-Fi network name'), 'Home');
    await userEvent.click(within(sheet).getByRole('button', { name: 'Continue' }));
    expect(backend.answer).toHaveBeenCalledWith({ id: 'wifi_ssid', value: 'Home' });
    expect(screen.queryByRole('dialog')).not.toBeInTheDocument();
  });

  it('shows each step’s message in the window’s language, and the English of a newer key', async () => {
    await setLocale('de');
    const { backend } = await running();
    backend.emit({
      kind: 'event',
      event: {
        type: 'step',
        id: 'detect',
        status: 'done',
        message: 'Hub on the network at 192.0.2.10 (not rooted yet)',
        key: 'detect.lan',
        params: { ip: '192.0.2.10' },
      },
    });
    backend.emit({
      kind: 'event',
      event: {
        type: 'step',
        id: 'wifi',
        status: 'start',
        message: 'Newer text',
        key: 'wifi.newer',
      },
    });
    await tick();
    expect(row('Hub finden')).toHaveTextContent(
      'Hub im Netzwerk unter 192.0.2.10 (noch nicht geöffnet)',
    );
    expect(row('WLAN')).toHaveTextContent('Newer text');
  });

  it('keeps the sheet open with the reason when an answer is refused', async () => {
    const { backend } = await running();
    backend.answer.mockRejectedValueOnce({ code: 'reply', detail: 'the installer is not running' });
    backend.emit({
      kind: 'event',
      event: { type: 'prompt', id: 'deploy', kind: 'confirm', label: 'Install now?' },
    });
    await tick();
    await userEvent.click(screen.getByRole('button', { name: 'Yes' }));
    expect(await screen.findByRole('alert')).toHaveTextContent('the installer is not running');
    expect(screen.getByRole('dialog')).toBeInTheDocument();
  });
});
