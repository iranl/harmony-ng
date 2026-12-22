import { render, screen, waitFor } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { afterEach, describe, expect, it } from 'vitest';
import { appSnackbar } from '../../lib/components/snackbar.svelte.js';
import { HubError } from '../../lib/services/http';
import { hubSettingsFixture } from '../../test/fixtures/settings';
import DiscoverySwitch from './DiscoverySwitch.svelte';
import { mockHubHttp } from '../../test/mock-hub-http';

function fakeHub() {
  return mockHubHttp(
    async (): Promise<unknown> => ({ ...hubSettingsFixture, mdns_enabled: true }),
    async (_path: string, body: object): Promise<unknown> => ({ ...hubSettingsFixture, ...body }),
  );
}

afterEach(() => appSnackbar().clear());

describe('DiscoverySwitch', () => {
  it('saves at once and says so', async () => {
    const http = fakeHub();
    render(DiscoverySwitch, { http });
    const toggle = await screen.findByRole('switch', { name: /Find the Hub on the network/ });
    expect(toggle).toBeChecked();
    await userEvent.click(toggle);
    expect(http.post).toHaveBeenCalledWith('/api/settings', { mdns_enabled: false });
    await waitFor(() => expect(appSnackbar().current?.message).toBe('Discovery off'));
    expect(toggle).not.toBeChecked();
  });

  it('turns back when the Hub refuses', async () => {
    const http = fakeHub();
    http.post.mockRejectedValueOnce(new HubError('http', 'flash full', { status: 500 }));
    render(DiscoverySwitch, { http });
    const toggle = await screen.findByRole('switch', { name: /Find the Hub on the network/ });
    await userEvent.click(toggle);
    await waitFor(() =>
      expect(appSnackbar().current?.message).toBe('The Hub did not change discovery: flash full'),
    );
    expect(toggle).toBeChecked();
  });

  it('says when discovery cannot be read, and reads it again on Retry', async () => {
    const http = fakeHub();
    http.get.mockRejectedValueOnce(new HubError('network', 'Cannot reach the Hub'));
    render(DiscoverySwitch, { http });
    expect(await screen.findByText('Discovery could not be read.')).toBeInTheDocument();
    await userEvent.click(screen.getByRole('button', { name: 'Retry' }));
    expect(
      await screen.findByRole('switch', { name: /Find the Hub on the network/ }),
    ).toBeChecked();
  });
});
