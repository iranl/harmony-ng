import { render, screen, waitFor } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { tick } from 'svelte';
import { describe, expect, it, vi } from 'vitest';
import type { HubConnectionState } from '../../lib/services/hub.svelte';
import type { HubHttpClient } from '../../lib/services/http';
import OutdatedAppDialog from './OutdatedAppDialog.svelte';

const health = (minimum: string) => ({
  status: 'ok',
  service: 'hub_daemon',
  min_app_version: minimum,
});

function renderDialog(get: () => Promise<unknown>, connection: HubConnectionState = 'connected') {
  const hub = $state({ connection });
  render(OutdatedAppDialog, {
    hub,
    http: { get } as unknown as HubHttpClient,
    appVersion: '4.0.0',
  });
  return hub;
}

function open(minimum: string | Error = '4.1.0', connection: HubConnectionState = 'connected') {
  const get = vi.fn(async () => {
    if (minimum instanceof Error) throw minimum;
    return health(minimum);
  });
  const hub = renderDialog(get, connection);
  return { hub, get, setMinimum: (next: string) => (minimum = next) };
}

async function reconnect(hub: { connection: HubConnectionState }): Promise<void> {
  hub.connection = 'unreachable';
  await tick();
  hub.connection = 'connected';
}

const dialog = () => screen.findByRole('alertdialog', { name: 'This app is too old for the Hub' });

describe('OutdatedAppDialog', () => {
  it('says to install the newer release, as a reload loads the same bundle', async () => {
    open();

    expect(await dialog()).toHaveTextContent(
      'The Hub needs version 4.1.0 or newer of the app; this one is 4.0.0. Install the newer release',
    );
    expect(screen.getAllByRole('button').map((button) => button.textContent?.trim())).toEqual([
      'Continue anyway',
    ]);
  });

  it('lets the app go on, until the Hub asks for a newer version still', async () => {
    const { hub, get, setMinimum } = open();
    await userEvent.click(await screen.findByRole('button', { name: 'Continue anyway' }));
    expect(screen.queryByRole('alertdialog')).toBeNull();

    // The Hub reconnects asking the same, then an older one: the choice holds.
    for (const [minimum, reads] of [
      ['4.1.0', 2],
      ['4.0.5', 3],
    ] as const) {
      setMinimum(minimum);
      await reconnect(hub);
      await waitFor(() => expect(get).toHaveBeenCalledTimes(reads));
      await tick();
      expect(screen.queryByRole('alertdialog')).toBeNull();
    }

    // Updated meanwhile, it asks for more: asked again.
    setMinimum('4.2.0');
    await reconnect(hub);
    expect(await dialog()).toHaveTextContent('version 4.2.0');
  });

  it('takes Escape as Continue anyway', async () => {
    const { hub, get } = open();
    await dialog();

    await userEvent.keyboard('{Escape}');
    expect(screen.queryByRole('alertdialog')).toBeNull();

    await reconnect(hub);
    await waitFor(() => expect(get).toHaveBeenCalledTimes(2));
    await tick();
    expect(screen.queryByRole('alertdialog')).toBeNull();
  });

  it('reads /health only once the Hub is connected', async () => {
    const { hub, get } = open('4.1.0', 'connecting');
    await tick();
    expect(get).not.toHaveBeenCalled();

    hub.connection = 'connected';
    await waitFor(() => expect(get).toHaveBeenCalledTimes(1));
  });

  it('keeps the answer of the last read when two answer out of order', async () => {
    const answers: ((value: unknown) => void)[] = [];
    const hub = renderDialog(() => new Promise((resolve) => answers.push(resolve)));
    await reconnect(hub);
    await waitFor(() => expect(answers).toHaveLength(2));

    answers[1](health('3.9.0'));
    await tick();
    answers[0](health('4.1.0'));
    await tick();
    await tick();
    expect(screen.queryByRole('alertdialog')).toBeNull();
  });

  it('asks nothing of an up-to-date app, nor when the Hub does not answer', async () => {
    const { get } = open('3.9.0');
    await waitFor(() => expect(get).toHaveBeenCalled());
    await tick();
    expect(screen.queryByRole('alertdialog')).toBeNull();

    open(new Error('offline'));
    await tick();
    expect(screen.queryByRole('alertdialog')).toBeNull();
  });
});
