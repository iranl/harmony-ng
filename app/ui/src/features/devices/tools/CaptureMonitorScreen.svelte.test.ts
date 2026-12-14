import { render, screen, waitFor, within } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { flushSync } from 'svelte';
import { describe, expect, it } from 'vitest';
import type { HubConnectionState } from '../../../lib/services/hub.svelte';
import { HubError } from '../../../lib/services/http';
import type { HubSnapshot, IrCaptureEvent, IrReceivedEvent } from '../../../lib/services/types';
import {
  irCaptureErrorFixture,
  irCaptureFixture,
  irReceivedFixture,
  irReceivedWithoutModulationFixture,
} from '../../../test/fixtures/ir';
import { snapshotFixture } from '../../../test/fixtures/snapshot';
import { mockHubHttp } from '../../../test/mock-hub-http';
import { MAX_SIGNALS } from './capture';
import CaptureMonitorScreen from './CaptureMonitorScreen.svelte';

/** The parts of the Hub store the monitor reads; a test pushes events into them. */
class FakeHub {
  snapshot = $state.raw<HubSnapshot | null>(snapshotFixture);
  irCapture = $state.raw<IrCaptureEvent | null>(null);
  irReceived = $state.raw<IrReceivedEvent | null>(null);
  connection = $state<HubConnectionState>('connected');
}

const off: IrCaptureEvent = { ...irCaptureFixture, ir_capture: false };
const heldElsewhere = /Another client turned the capture mode on/;

function renderMonitor(hub = new FakeHub()) {
  const http = mockHubHttp(
    async () => undefined,
    async (_path: string, body: unknown): Promise<unknown> => {
      const enabled = (body as { enabled: boolean }).enabled;
      // The Hub pushes the change to every client (docs/API.md 10.13c).
      hub.irCapture = enabled ? irCaptureFixture : off;
      return { ok: true, ir_capture: enabled };
    },
  );
  const view = render(CaptureMonitorScreen, { http, hub });
  return { hub, http, ...view };
}

describe('CaptureMonitorScreen', () => {
  it('turns the capture mode on and lists each press, newest first', async () => {
    const { hub, http } = renderMonitor();
    expect(screen.getByText('Off')).toBeTruthy();

    await userEvent.click(screen.getByRole('button', { name: 'Start' }));
    expect(http.post).toHaveBeenCalledWith('/api/ir-capture', { enabled: true }, {});
    expect(await screen.findByText('On')).toBeTruthy();
    expect(screen.getByText('Press a key of a remote near the Hub.')).toBeTruthy();
    expect(screen.queryByText(heldElsewhere)).toBeNull();

    hub.irReceived = irReceivedFixture;
    await screen.findByText('Signal 1');
    hub.irReceived = irReceivedWithoutModulationFixture;
    await screen.findByText('Signal 2');

    const items = within(screen.getByRole('list', { name: 'Received (2)' })).getAllByRole(
      'listitem',
    );
    expect(items.map((item) => item.querySelector('.title')?.textContent)).toEqual([
      'Signal 2',
      'Signal 1',
    ]);
    expect(within(items[0]).getByText('Carrier not measured · 4 timings · 14.6 ms')).toBeTruthy();
    expect(within(items[1]).getByText('37.7 kHz carrier · 8 timings · 68.4 ms')).toBeTruthy();
    expect(within(items[1]).getByLabelText('Timings of signal 1').textContent).toBe(
      '4537, -4518, 505, -505, 505, -1513, 505, -55833',
    );

    await userEvent.click(screen.getByRole('button', { name: 'Clear' }));
    expect(screen.queryByRole('list', { name: /Received/ })).toBeNull();
    expect(screen.getByText('Received (0)')).toBeTruthy();
  });

  it('keeps the last presses only', async () => {
    const { hub } = renderMonitor();

    for (let press = 0; press <= MAX_SIGNALS; press += 1) {
      hub.irReceived = { ...irReceivedFixture };
      flushSync();
    }

    const items = (await screen.findByRole('list', { name: /Received/ })).children;
    expect(items).toHaveLength(MAX_SIGNALS);
    expect(items[0].querySelector('.title')?.textContent).toBe(`Signal ${MAX_SIGNALS + 1}`);
    expect(items[MAX_SIGNALS - 1].querySelector('.title')?.textContent).toBe('Signal 2');
  });

  it('follows the answer of the Hub while the socket brings no event', async () => {
    const { http, unmount } = renderMonitor();
    http.post.mockResolvedValueOnce({ ok: true, ir_capture: true });

    await userEvent.click(screen.getByRole('button', { name: 'Start' }));

    expect(await screen.findByText('On')).toBeTruthy();
    expect(screen.getByRole('button', { name: 'Stop' })).toBeTruthy();
    unmount();
    expect(http.post).toHaveBeenLastCalledWith(
      '/api/ir-capture',
      { enabled: false },
      { keepalive: false },
    );
  });

  it('leaves out the press the Hub reported before the screen opened', async () => {
    const hub = new FakeHub();
    hub.irReceived = irReceivedFixture;
    renderMonitor(hub);

    expect(await screen.findByText('Start the capture mode, then press keys of a remote.'));
    expect(screen.queryByText('Signal 1')).toBeNull();
  });

  it('turns off on leaving what it turned on', async () => {
    const { http, unmount } = renderMonitor();
    await userEvent.click(screen.getByRole('button', { name: 'Start' }));
    await screen.findByText('On');

    unmount();

    expect(http.post).toHaveBeenLastCalledWith(
      '/api/ir-capture',
      { enabled: false },
      { keepalive: false },
    );
  });

  it('turns off with a request that outlives the page when the page closes', async () => {
    const { http } = renderMonitor();
    await userEvent.click(screen.getByRole('button', { name: 'Start' }));
    await screen.findByText('On');

    window.dispatchEvent(new Event('pagehide'));

    expect(http.post).toHaveBeenLastCalledWith(
      '/api/ir-capture',
      { enabled: false },
      { keepalive: true },
    );
  });

  it('leaves on a capture mode another client started', async () => {
    const hub = new FakeHub();
    hub.irCapture = irCaptureFixture;
    const { http, unmount } = renderMonitor(hub);
    expect(screen.getByRole('button', { name: 'Stop' })).toBeTruthy();
    // Stop would end it for that client too.
    expect(screen.getByText(heldElsewhere)).toBeTruthy();

    unmount();

    expect(http.post).not.toHaveBeenCalled();
  });

  it('no longer turns off a mode another client turned off meanwhile', async () => {
    const { hub, http, unmount } = renderMonitor();
    await userEvent.click(screen.getByRole('button', { name: 'Start' }));
    await screen.findByText('On');
    hub.irCapture = off;
    await screen.findByText('Off');

    unmount();

    expect(http.post).toHaveBeenCalledTimes(1);
  });

  it('does not say another client turned it on while its own start waits for the answer', async () => {
    const { hub, http } = renderMonitor();
    let answer: () => void = () => undefined;
    http.post.mockImplementationOnce(
      () => new Promise((resolve) => (answer = () => resolve({ ok: true, ir_capture: true }))),
    );
    await userEvent.click(screen.getByRole('button', { name: 'Start' }));

    // The event comes before the answer.
    hub.irCapture = irCaptureFixture;
    expect(await screen.findByText('On')).toBeTruthy();
    expect(screen.queryByText(heldElsewhere)).toBeNull();

    answer();
    await waitFor(() => expect(screen.getByRole('button', { name: 'Stop' })).toBeEnabled());
    expect(screen.queryByText(heldElsewhere)).toBeNull();
  });

  it('turns off again when it was left while the Hub turned it on', async () => {
    const { http, unmount } = renderMonitor();
    let answer: () => void = () => undefined;
    http.post.mockImplementationOnce(
      () => new Promise((resolve) => (answer = () => resolve({ ok: true, ir_capture: true }))),
    );
    await userEvent.click(screen.getByRole('button', { name: 'Start' }));

    unmount();
    answer();

    await waitFor(() =>
      expect(http.post).toHaveBeenLastCalledWith(
        '/api/ir-capture',
        { enabled: false },
        { keepalive: false },
      ),
    );
  });

  it('says why the Hub refused, and shows a receiver problem', async () => {
    const { hub, http } = renderMonitor();
    http.post.mockRejectedValueOnce(new HubError('http', 'No IR receiver', { status: 503 }));

    await userEvent.click(screen.getByRole('button', { name: 'Start' }));
    expect(
      (await screen.findByRole('alert')).textContent?.includes(
        'The Hub could not change the capture mode: No IR receiver',
      ),
    ).toBe(true);

    // A receiver problem reported while the mode is off is not the monitor's.
    hub.irCapture = { ...irCaptureErrorFixture, ir_capture: false };
    // The banner writes its text two frames after it appears.
    await new Promise((resolve) => setTimeout(resolve, 50));
    expect(screen.queryByText(/The infrared receiver has a problem/)).toBeNull();

    hub.irCapture = irCaptureErrorFixture;
    expect(await screen.findByText(/The infrared receiver has a problem \(IR receiver busy\)/));
  });

  it('says a Hub without the capture mode needs an update', () => {
    const hub = new FakeHub();
    hub.snapshot = { ...snapshotFixture, hub: { ...snapshotFixture.hub, capabilities: [] } };
    renderMonitor(hub);

    expect(
      screen.getByText('This Hub has no infrared capture mode: update it to use the monitor.'),
    ).toBeTruthy();
    expect(screen.queryByRole('button', { name: 'Start' })).toBeNull();
  });
});
