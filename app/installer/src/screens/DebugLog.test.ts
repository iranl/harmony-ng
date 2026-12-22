import { render, screen, within } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { tick } from 'svelte';
import { copyText } from '@ui/lib/components/clipboard';
import { formatDate } from '@ui/lib/i18n/index.svelte';
import type { LogEvent, Output } from '../lib/backend';
import { Install } from '../lib/install.svelte';
import { fakeBackend } from '../test/fake-backend';
import DebugLog from './DebugLog.svelte';

vi.mock('@ui/lib/components/clipboard', () => ({ copyText: vi.fn(async () => true) }));

const TIME = Date.UTC(2026, 11, 17, 9, 30, 5);

function log(level: LogEvent['level'], message: string, source?: LogEvent['source']): Output {
  return { kind: 'event', event: { type: 'log', level, source, message } };
}

async function shown() {
  const backend = fakeBackend();
  const install = new Install(backend, () => TIME);
  await install.load();
  await install.start();
  render(DebugLog, { install });
  return { backend, install, lines: screen.getByRole('log', { name: 'Debug log' }) };
}

/** jsdom lays nothing out: give the log a size, and a scroll position the panel can set. */
function layOut(element: HTMLElement, scrollHeight: number, clientHeight = 100): void {
  Object.defineProperty(element, 'scrollHeight', { configurable: true, value: scrollHeight });
  Object.defineProperty(element, 'clientHeight', { configurable: true, value: clientHeight });
  Object.defineProperty(element, 'scrollTop', { configurable: true, writable: true, value: 0 });
}

describe('DebugLog', () => {
  it('shows every line live, with its time, level and source', async () => {
    const { backend, lines } = await shown();
    expect(lines).toHaveTextContent('No lines yet.');
    backend.emit(log('info', 'Hub found'));
    backend.emit(log('warn', 'Slow answer', 'http'));
    await tick();
    const rows = lines.querySelectorAll('p.line');
    expect(rows).toHaveLength(2);
    const time = formatDate(TIME, {
      hour: '2-digit',
      minute: '2-digit',
      second: '2-digit',
      hour12: false,
    });
    expect(rows[0]).toHaveTextContent(`${time} Info Hub found`);
    expect(rows[1]).toHaveTextContent(`${time} Warning http Slow answer`);
  });

  it('hides debug lines until asked, then tells commands sent from Hub replies', async () => {
    const { backend, lines } = await shown();
    backend.emit(log('debug', '$ cat /etc/version', 'ssh'));
    backend.emit(log('debug', '4.15.250', 'hub'));
    backend.emit(log('debug', 'mtd0: boot\nmtd1: kernel', 'hub'));
    backend.emit(log('info', 'Root shell open'));
    await tick();
    expect(lines.querySelectorAll('p.line')).toHaveLength(1);
    expect(screen.getByText('Entries shown: 1 of 4')).toBeInTheDocument();

    await userEvent.click(screen.getByRole('button', { name: 'Debug', pressed: false }));
    // A reply over several lines is one entry, as in the filter and the export.
    expect(screen.getByText('Entries shown: 4 of 4')).toBeInTheDocument();
    const sent = within(lines).getByText('$ cat /etc/version').closest('p');
    const reply = within(lines).getByText('4.15.250').closest('p');
    expect(sent).toHaveClass('sent');
    expect(sent).not.toHaveClass('reply');
    expect(reply).toHaveClass('reply');
    expect(reply).not.toHaveClass('sent');
    expect(within(lines).getByText('Root shell open').closest('p')).not.toHaveClass('sent');
    // The remote's replies are replies too.
    backend.emit(log('debug', '6.18.2-harmony', 'remote'));
    await tick();
    const remote = within(lines).getByText('6.18.2-harmony').closest('p');
    expect(remote).toHaveClass('reply');
    expect(remote).not.toHaveClass('sent');
  });

  it('filters by level', async () => {
    const { backend, lines } = await shown();
    backend.emit(log('info', 'an info'));
    backend.emit(log('warn', 'a warning'));
    backend.emit(log('error', 'an error'));
    await tick();
    const filters = screen.getByRole('group', { name: 'Show' });
    await userEvent.click(within(filters).getByRole('button', { name: 'Info' }));
    await userEvent.click(within(filters).getByRole('button', { name: 'Warnings' }));
    expect(lines).toHaveTextContent('an error');
    expect(lines).not.toHaveTextContent('an info');
    expect(lines).not.toHaveTextContent('a warning');
    await userEvent.click(within(filters).getByRole('button', { name: 'Warnings' }));
    expect(lines).toHaveTextContent('a warning');
  });

  it('follows new lines, unless the user has scrolled up', async () => {
    const { backend, lines } = await shown();
    layOut(lines, 500);
    backend.emit(log('info', 'one'));
    await tick();
    expect(lines.scrollTop).toBe(500);

    lines.scrollTop = 120;
    lines.dispatchEvent(new Event('scroll'));
    layOut(lines, 600);
    lines.scrollTop = 120;
    backend.emit(log('info', 'two'));
    await tick();
    expect(lines.scrollTop).toBe(120);

    // Back at the bottom: it follows again.
    lines.scrollTop = 500;
    lines.dispatchEvent(new Event('scroll'));
    backend.emit(log('info', 'three'));
    await tick();
    expect(lines.scrollTop).toBe(600);
  });

  it('copies the lines shown', async () => {
    const { backend } = await shown();
    backend.emit(log('debug', 'hidden'));
    backend.emit(log('error', 'No answer', 'usb'));
    await tick();
    await userEvent.click(screen.getByRole('button', { name: 'Copy' }));
    expect(copyText).toHaveBeenCalledWith(expect.stringMatching(/ error usb No answer$/));
    expect(vi.mocked(copyText).mock.calls[0][0]).not.toContain('hidden');
    expect(screen.getByRole('status')).toHaveTextContent('Lines copied');
  });

  it('exports the whole log where the user picks, and says where', async () => {
    const { backend } = await shown();
    await userEvent.click(screen.getByRole('button', { name: 'Export log' }));
    expect(backend.pickLogPath).toHaveBeenCalledWith('harmony-ng-install.log');
    expect(backend.exportLog).toHaveBeenCalledWith('/home/user/harmony-ng-install.log', []);
    expect(screen.getByRole('status')).toHaveTextContent(
      'Log saved to /home/user/harmony-ng-install.log',
    );
  });

  it('says when the log could not be saved', async () => {
    const { backend } = await shown();
    backend.exportLog.mockRejectedValueOnce({ code: 'write', detail: 'read-only' });
    await userEvent.click(screen.getByRole('button', { name: 'Export log' }));
    expect(screen.getByRole('status')).toHaveTextContent(
      'The log could not be saved: Something went wrong: read-only',
    );
  });
});
