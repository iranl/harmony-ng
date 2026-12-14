import { render, screen, waitFor } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { describe, expect, it, vi } from 'vitest';
import { HubError } from '../../../lib/services/http';
import type { IconSync } from '../../../lib/services/icon-cache.svelte';
import AppScreen from './AppScreen.svelte';
import IconCacheSection from './IconCacheSection.svelte';

/** The cache the card reads: its count and sync change as the real one's do. */
class FakeCache {
  count = $state<number | null>(null);
  sync = $state.raw<IconSync | null>(null);
  load = vi.fn(async () => void (this.count = 0));
  syncFromHub = vi.fn(async () => {
    this.count = 812;
    return 812;
  });
  clear = vi.fn(async () => void (this.count = 0));
}

function renderCard(cache = new FakeCache(), disabled = false) {
  const snackbar = { show: vi.fn(() => 1) };
  render(IconCacheSection, { cache, snackbar, disabled });
  return { cache, snackbar };
}

describe('IconCacheSection', () => {
  it('fills the cache from the Hub and says how many icons it keeps', async () => {
    const { cache, snackbar } = renderCard();
    expect(await screen.findByText('None kept: the icons come from the Hub')).toBeTruthy();
    expect(screen.getByRole('button', { name: 'Clear' })).toBeDisabled();

    await userEvent.click(screen.getByRole('button', { name: 'Sync from the Hub' }));

    expect(cache.syncFromHub).toHaveBeenCalled();
    expect(snackbar.show).toHaveBeenCalledWith('812 icons kept on this device');
    expect(screen.getByText('812 icons kept: they show without the Hub')).toBeTruthy();
  });

  it('shows the download, then a stepped meter while the icons are stored', async () => {
    const cache = new FakeCache();
    renderCard(cache);
    await screen.findByText('None kept: the icons come from the Hub');

    cache.sync = { phase: 'download' };
    expect(await screen.findByText("Downloading the Hub's icons…")).toBeTruthy();
    expect(screen.getByRole('button', { name: 'Sync from the Hub' })).toBeDisabled();
    cache.sync = { phase: 'store', done: 100, total: 812 };
    expect(await screen.findByText('Storing icons: 100 of 812')).toBeTruthy();
    expect(screen.getByRole('progressbar', { name: 'Storing the icons' })).toBeTruthy();
  });

  it('says when the Hub has no archive, or why the sync failed', async () => {
    const { cache } = renderCard();
    cache.syncFromHub.mockRejectedValueOnce(new HubError('http', 'Not found', { status: 404 }));
    await userEvent.click(screen.getByRole('button', { name: 'Sync from the Hub' }));
    expect((await screen.findByRole('alert')).textContent).toBe(
      'The Hub has no icon archive to share.',
    );

    cache.syncFromHub.mockRejectedValueOnce(new HubError('timeout', 'The Hub did not answer'));
    await userEvent.click(screen.getByRole('button', { name: 'Sync from the Hub' }));
    await waitFor(() =>
      expect(screen.getByRole('alert').textContent).toBe(
        'Could not get the icons: The Hub did not answer',
      ),
    );
  });

  it('clears the icons kept', async () => {
    const cache = new FakeCache();
    cache.load.mockImplementationOnce(async () => void (cache.count = 3));
    const { snackbar } = renderCard(cache);

    await userEvent.click(await screen.findByRole('button', { name: 'Clear' }));

    expect(cache.clear).toHaveBeenCalled();
    expect(snackbar.show).toHaveBeenCalledWith('Icons removed from this device');
    expect(screen.getByText('None kept: the icons come from the Hub')).toBeTruthy();
  });

  it('cannot sync while the Hub is out of reach', async () => {
    renderCard(new FakeCache(), true);

    expect(await screen.findByRole('button', { name: 'Sync from the Hub' })).toBeDisabled();
  });
});

describe('AppScreen', () => {
  it('shows the icon pack in a wrapped app only', () => {
    const hub = { connection: 'connected' as const };
    const { unmount } = render(AppScreen, { wrapped: false, hub });
    expect(screen.queryByText('Icon pack')).toBeNull();
    unmount();

    render(AppScreen, { wrapped: true, hub });
    expect(screen.getByText('Icon pack')).toBeTruthy();
  });
});
