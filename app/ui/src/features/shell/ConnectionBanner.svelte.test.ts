import { render, screen } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { tick } from 'svelte';
import { describe, expect, it, vi } from 'vitest';
import type { HubConnectionState } from '../../lib/services/hub.svelte';
import ConnectionBanner from './ConnectionBanner.svelte';

/** A connection the test moves; `retry` starts connecting, as the store does. */
function fakeHub(connection: HubConnectionState) {
  const hub = $state({
    connection,
    connectingVisible: false,
    retry: vi.fn(() => {
      hub.connection = 'connecting';
    }),
  });
  return hub;
}

const status = 'Test Hub · connected';
const retry = () => screen.getByRole('button', { name: 'Retry' });

describe('ConnectionBanner', () => {
  it('keeps Retry on screen and busy while the Hub is asked again, then offers it again', async () => {
    const hub = fakeHub('unreachable');
    render(ConnectionBanner, { hub, status });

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
    render(ConnectionBanner, { hub, status });
    await userEvent.click(retry());

    hub.connection = 'connected';
    await tick();
    expect(screen.queryByRole('button', { name: 'Retry' })).toBeNull();
    // A later drop of the connection is not taken for a Retry under way.
    hub.connection = 'connecting';
    await tick();
    expect(screen.queryByRole('button', { name: 'Retry' })).toBeNull();
  });

  it('says it is connecting after the grace period, without Retry', async () => {
    const hub = fakeHub('connecting');
    render(ConnectionBanner, { hub, status });
    expect(screen.queryByText('Connecting to the Hub…')).toBeNull();

    hub.connectingVisible = true;
    await tick();
    expect(await screen.findByText('Connecting to the Hub…')).toBeInTheDocument();
    expect(screen.queryByRole('button', { name: 'Retry' })).toBeNull();
  });

  it('says that the Hub is back after the banner, not after a short loss', async () => {
    const hub = fakeHub('connecting');
    const { container } = render(ConnectionBanner, { hub, status });
    const said = container.querySelector('p[aria-live="polite"]');
    hub.connection = 'connected';
    await tick();
    expect(said).toHaveTextContent('');

    hub.connection = 'unreachable';
    await tick();
    hub.connection = 'connected';
    await tick();
    expect(said).toHaveTextContent(status);
  });
});
