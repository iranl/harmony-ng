import { render, screen } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { tick } from 'svelte';
import { describe, expect, it, vi } from 'vitest';
import type { HubConnectionState } from '../../lib/services/hub.svelte';
import ConnectionBanner from './ConnectionBanner.svelte';

/** A connection the test moves; `retry` starts connecting, as the store does, unless disposed. */
function fakeHub(connection: HubConnectionState, disposed = false) {
  const hub = $state({
    connection,
    connectingVisible: false,
    retry: vi.fn(() => {
      if (!disposed) hub.connection = 'connecting';
    }),
  });
  return hub;
}

const retry = () => screen.getByRole('button', { name: 'Retry' });

describe('ConnectionBanner', () => {
  it('keeps Retry on screen and busy while the Hub is asked again, then offers it again', async () => {
    const hub = fakeHub('unreachable');
    render(ConnectionBanner, { hub });

    expect(retry()).not.toHaveAttribute('aria-busy');
    await userEvent.click(retry());
    expect(hub.retry).toHaveBeenCalledTimes(1);
    expect(retry()).toHaveAttribute('aria-busy', 'true');

    hub.connection = 'unreachable';
    await tick();
    expect(retry()).not.toHaveAttribute('aria-busy');
  });

  it('goes once the Hub answers', async () => {
    const hub = fakeHub('unreachable');
    render(ConnectionBanner, { hub });
    await userEvent.click(retry());

    hub.connection = 'connected';
    await tick();
    expect(screen.queryByRole('button', { name: 'Retry' })).toBeNull();
    // A later drop of the connection is not taken for a Retry under way.
    hub.connection = 'connecting';
    await tick();
    expect(screen.queryByRole('button', { name: 'Retry' })).toBeNull();
  });

  it('shows no spinner when the store is already disposed and starts nothing', async () => {
    const hub = fakeHub('unreachable', true);
    render(ConnectionBanner, { hub });
    await userEvent.click(retry());

    expect(retry()).not.toHaveAttribute('aria-busy');
    hub.connection = 'connecting';
    await tick();
    expect(screen.queryByRole('button', { name: 'Retry' })).toBeNull();
  });

  it('says it is connecting after the grace period, without Retry', async () => {
    const hub = fakeHub('connecting');
    render(ConnectionBanner, { hub });
    expect(screen.queryByText('Connecting to the Hub…')).toBeNull();

    hub.connectingVisible = true;
    await tick();
    expect(await screen.findByText('Connecting to the Hub…')).toBeInTheDocument();
    expect(screen.queryByRole('button', { name: 'Retry' })).toBeNull();
  });
});
