import { render, screen, waitFor } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { tick } from 'svelte';
import { afterEach, describe, expect, it, vi } from 'vitest';
import type { HubConnectionState } from '../../lib/services/hub.svelte';
import type { HubHttpClient } from '../../lib/services/http';
import OutdatedAppDialog from './OutdatedAppDialog.svelte';

function open(minimum: string | Error = '4.1.0') {
  const hub = $state({ connection: 'connected' as HubConnectionState });
  const get = vi.fn(async () => {
    if (minimum instanceof Error) throw minimum;
    return { status: 'ok', service: 'hub_daemon', min_app_version: minimum };
  });
  const reload = vi.fn();
  render(OutdatedAppDialog, {
    hub,
    http: { get } as unknown as HubHttpClient,
    appVersion: '4.0.0',
    reload,
  });
  return { hub, get, reload, setMinimum: (next: string) => (minimum = next) };
}

const dialog = () => screen.findByRole('dialog', { name: 'This app is too old for the Hub' });

afterEach(() => vi.unstubAllGlobals());

describe('OutdatedAppDialog', () => {
  it('asks to reload an app older than the Hub accepts', async () => {
    const { reload } = open();

    expect(await dialog()).toHaveTextContent(
      'The Hub needs version 4.1.0 or newer of the app; this one is 4.0.0.',
    );
    await userEvent.click(screen.getByRole('button', { name: 'Reload' }));
    expect(reload).toHaveBeenCalledTimes(1);
  });

  it('clears the cached files, then reloads', async () => {
    const remove = vi.fn(async () => true);
    vi.stubGlobal('caches', { keys: async () => ['app-v1', 'app-v2'], delete: remove });
    const { reload } = open();

    await userEvent.click(
      await screen.findByRole('button', { name: 'Clear the cache and reload' }),
    );

    await waitFor(() => expect(reload).toHaveBeenCalledTimes(1));
    expect(remove.mock.calls).toEqual([['app-v1'], ['app-v2']]);
  });

  it('lets the app go on, until the Hub asks for a newer version still', async () => {
    const { hub, get, setMinimum } = open();
    await userEvent.click(await screen.findByRole('button', { name: 'Continue anyway' }));
    expect(screen.queryByRole('dialog')).toBeNull();

    // The Hub reconnects asking the same: the choice holds.
    hub.connection = 'unreachable';
    await tick();
    hub.connection = 'connected';
    await waitFor(() => expect(get).toHaveBeenCalledTimes(2));
    await tick();
    expect(screen.queryByRole('dialog')).toBeNull();

    // Updated meanwhile, it asks for more: asked again.
    setMinimum('4.2.0');
    hub.connection = 'unreachable';
    await tick();
    hub.connection = 'connected';
    expect(await dialog()).toHaveTextContent('version 4.2.0');
  });

  it('asks nothing of an up-to-date app, nor when the Hub does not answer', async () => {
    const { get } = open('3.9.0');
    await waitFor(() => expect(get).toHaveBeenCalled());
    await tick();
    expect(screen.queryByRole('dialog')).toBeNull();

    open(new Error('offline'));
    await tick();
    expect(screen.queryByRole('dialog')).toBeNull();
  });
});
