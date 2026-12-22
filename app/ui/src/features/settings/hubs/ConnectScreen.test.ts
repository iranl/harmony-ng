import { render, screen } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { afterEach, describe, expect, it, vi } from 'vitest';
import { HubScan } from '../../../lib/services/hub-scan.svelte';
import { HubsStore } from '../../../lib/services/hubs.svelte';
import { memoryStore } from '../../../test/memory-storage';
import ConnectScreen from './ConnectScreen.svelte';

function renderScreen(saved: string[]) {
  const hubs = new HubsStore(memoryStore());
  for (const address of saved) hubs.add('', address);
  const scan = new HubScan({ clientFor: () => ({ get: () => new Promise(() => {}) }) });
  const start = vi.spyOn(scan, 'start');
  const select = vi.fn(async () => true);
  render(ConnectScreen, { hubs, select, scan });
  return { hubs, start, select };
}

afterEach(() => vi.unstubAllGlobals());

describe('ConnectScreen', () => {
  it('searches the network by itself on the first run, with manual entry below', () => {
    const { start } = renderScreen([]);

    expect(screen.getByRole('heading', { name: 'Connect to your Hub' })).toBeVisible();
    expect(start).toHaveBeenCalledOnce();
    expect(screen.getByRole('progressbar', { name: 'Search progress' })).toBeVisible();
    expect(screen.getByRole('button', { name: 'Enter an address' })).toBeVisible();
  });

  it('offers the Hubs saved before instead of searching, and remembers the one chosen', async () => {
    const { hubs, start, select } = renderScreen(['10.0.0.5']);

    expect(start).not.toHaveBeenCalled();
    await userEvent.click(screen.getByRole('button', { name: /10\.0\.0\.5/ }));

    expect(select).toHaveBeenCalledWith(hubs.hubs[0].id);
  });

  it('searches by itself in a wrapped app that finds the Hubs', async () => {
    vi.stubGlobal('__HARMONY_NG_SHELL__', { allowHub: async () => {}, findHubs: async () => [] });
    const { start } = renderScreen([]);

    expect(start).toHaveBeenCalledOnce();
    expect(
      await screen.findByText('No Hub found. Check that it is on, or enter its address.'),
    ).toBeVisible();
  });

  it('only takes an address in a wrapped app that reaches the chosen Hubs alone', () => {
    vi.stubGlobal('__HARMONY_NG_SHELL__', { allowHub: async () => {} });
    const { start } = renderScreen([]);

    expect(start).not.toHaveBeenCalled();
    expect(screen.queryByRole('button', { name: 'Search the network' })).toBeNull();
    expect(screen.getByRole('button', { name: 'Enter an address' })).toBeVisible();
  });
});
