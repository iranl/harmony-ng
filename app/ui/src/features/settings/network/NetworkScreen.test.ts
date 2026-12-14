import { render, screen, waitFor, within } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { afterEach, describe, expect, it } from 'vitest';
import { appSnackbar } from '../../../lib/components/snackbar.svelte.js';
import { HubError } from '../../../lib/services/http';
import type { HubSnapshot, NetworkStatus } from '../../../lib/services/types';
import { routerContext } from '../../../lib/router/context';
import { createRouter } from '../../../lib/router/router.svelte';
import { networkStatusFixture, wifiScanFixture } from '../../../test/fixtures/network';
import { hubSettingsFixture } from '../../../test/fixtures/settings';
import { mockHubHttp } from '../../../test/mock-hub-http';
import NetworkScreen from './NetworkScreen.svelte';

/** A Hub whose network answers as stored; `status` changes what the next read gives. */
function fakeHub(status: NetworkStatus = structuredClone(networkStatusFixture)) {
  const state = { status };
  const http = mockHubHttp(
    async (path: string): Promise<unknown> => {
      if (path === '/api/network-status') return structuredClone(state.status);
      if (path === '/api/system-info') return { network_details: 'Routing table\nath0 00000000' };
      if (path === '/api/wifi-scan') return wifiScanFixture;
      if (path === '/api/settings') return hubSettingsFixture;
      throw new HubError('http', 'not here', { status: 404 });
    },
    async (path: string, body: { ssid?: string }): Promise<unknown> => {
      if (path === '/api/wifi-forget') {
        state.status.wifi_fallbacks = state.status.wifi_fallbacks?.filter((s) => s !== body.ssid);
      }
      return { ok: true };
    },
  );
  return { http, state };
}

const hub = {
  snapshot: { hub: { hub_id: '1234-5678', mdns_enabled: true } } as unknown as HubSnapshot,
};

function renderScreen(http: ReturnType<typeof fakeHub>['http']) {
  const props = { http, hub };
  render(NetworkScreen, { props, context: routerContext(createRouter()) });
}

const MDNS = 'http://harmony-ng-1234-5678.local:8089';

afterEach(() => appSnackbar().clear());

describe('NetworkScreen', () => {
  it('shows the state, ifconfig and the routes', async () => {
    const { http } = fakeHub();
    renderScreen(http);
    expect(await screen.findByText('Wi-Fi (ath0)')).toBeInTheDocument();
    expect(screen.getByText('192.0.2.10')).toBeInTheDocument();
    expect(screen.getByText('Connected to HomeNet, 192.0.2.10')).toBeInTheDocument();
    expect(screen.getByText('No adapter found')).toBeInTheDocument();
    expect(screen.getByLabelText('Interfaces (ifconfig)')).toHaveTextContent('Link encap');
    await waitFor(() =>
      expect(screen.getByLabelText('Counters and routes')).toHaveTextContent('Routing table'),
    );
  });

  it('checks a static address before it can be saved', async () => {
    const { http } = fakeHub();
    renderScreen(http);
    await userEvent.click(await screen.findByRole('radio', { name: /Fixed address/ }));
    await userEvent.type(screen.getByRole('textbox', { name: 'Address' }), '192.168.1.0');
    expect(
      screen.getAllByText('This is the network or broadcast address of the subnet.').length,
    ).toBeGreaterThan(0);
    // The first of each pair of buttons is the Ethernet section's.
    for (const name of ['Save', 'Save and apply', 'Save and restart']) {
      expect(screen.getAllByRole('button', { name })[0]).toBeDisabled();
    }
  });

  it('says where the Hub goes before it applies a static address', async () => {
    const { http } = fakeHub();
    renderScreen(http);
    await userEvent.click(await screen.findByRole('radio', { name: /Fixed address/ }));
    await userEvent.type(screen.getByRole('textbox', { name: 'Address' }), '192.0.2.50');
    await userEvent.type(screen.getByRole('textbox', { name: 'Gateway' }), '192.0.2.1');
    await userEvent.click(screen.getAllByRole('button', { name: 'Save and apply' })[0]);

    const dialog = screen.getByRole('dialog', { name: 'Apply the IP settings now?' });
    expect(within(dialog).getByRole('link', { name: 'http://192.0.2.50:8089' })).toBeVisible();
    expect(within(dialog).getByRole('link', { name: MDNS })).toBeVisible();
    await userEvent.click(within(dialog).getByRole('button', { name: 'Save and apply' }));

    expect(http.post).toHaveBeenCalledWith('/api/ethernet-save', {
      eth_enabled: true,
      eth_fallback_wifi: true,
      eth_mode: 'static',
      eth_ip: '192.0.2.50',
      eth_netmask: '255.255.255.0',
      eth_gateway: '192.0.2.1',
      eth_dns: '',
      usb_wifi_setup: true,
      usb_wifi_adapter: false,
      apply: 'apply',
    });
    // The page keeps the way back once the dialog is gone.
    expect(await screen.findByRole('link', { name: 'http://192.0.2.50:8089' })).toBeVisible();
    expect(appSnackbar().current?.message).toBe('Saved and applied.');
  });

  it('restarts the Hub itself after an Ethernet save, which never does', async () => {
    const { http } = fakeHub();
    renderScreen(http);
    await userEvent.click(await screen.findByRole('switch', { name: 'Wi-Fi setup over USB' }));
    await userEvent.click(screen.getAllByRole('button', { name: 'Save and restart' })[0]);
    await userEvent.click(
      within(screen.getByRole('alertdialog')).getByRole('button', { name: 'Save and restart' }),
    );
    await waitFor(() =>
      expect(http.post.mock.calls.map(([path]) => path)).toEqual([
        '/api/ethernet-save',
        '/api/system-action',
      ]),
    );
    expect(http.post.mock.calls[0][1]).toMatchObject({ usb_wifi_setup: false });
    expect(http.post.mock.calls[0][1]).not.toHaveProperty('apply');
    expect(http.post.mock.calls[1][1]).toEqual({ action: 'reboot' });
  });

  it('fills the Wi-Fi form from a scan and switches after the Hub’s test', async () => {
    const { http } = fakeHub();
    renderScreen(http);
    await userEvent.click(await screen.findByRole('button', { name: 'Find networks' }));
    const sheet = await screen.findByRole('dialog', { name: 'Networks nearby' });
    await userEvent.click(await within(sheet).findByRole('button', { name: /Guest/ }));

    const ssid = screen.getByRole('textbox', { name: 'Network name (SSID)' });
    expect(ssid).toHaveValue('Guest');
    expect(screen.getByRole('switch', { name: 'Open network, no password' })).toBeChecked();
    await userEvent.click(screen.getAllByRole('button', { name: 'Save and apply' })[1]);
    const dialog = screen.getByRole('dialog', { name: 'Switch to Guest?' });
    expect(within(dialog).getByRole('link', { name: MDNS })).toBeVisible();
    await userEvent.click(within(dialog).getByRole('button', { name: 'Save and apply' }));

    expect(http.post).toHaveBeenCalledWith(
      '/api/wifi-save',
      {
        ssid: 'Guest',
        password: '',
        open: true,
        hidden: false,
        keep_password: false,
        apply: 'apply',
      },
      { timeoutMs: 30_000 },
    );
    await waitFor(() => expect(appSnackbar().current?.message).toBe('The Hub joined Guest.'));
  });

  it('keeps the stored password when none is typed', async () => {
    const { http } = fakeHub();
    renderScreen(http);
    await userEvent.click(await screen.findByRole('switch', { name: 'Hidden network' }));
    await userEvent.click(screen.getAllByRole('button', { name: 'Save' })[1]);
    expect(http.post).toHaveBeenCalledWith(
      '/api/wifi-save',
      {
        ssid: 'HomeNet',
        password: '',
        open: false,
        hidden: true,
        keep_password: true,
        apply: 'save',
      },
      { timeoutMs: 30_000 },
    );
  });

  it('reads no answer to a switch as a move, and a refusal as a failure', async () => {
    const { http } = fakeHub();
    http.post.mockRejectedValueOnce(new HubError('network', 'Cannot reach the Hub'));
    renderScreen(http);
    await userEvent.click(await screen.findByRole('button', { name: 'Test' }));
    await userEvent.click(
      within(screen.getByRole('dialog', { name: 'Test HomeNet?' })).getByRole('button', {
        name: 'Test',
      }),
    );
    expect(
      await screen.findByText(/No answer: the Hub may be on HomeNet now, with another address/),
    ).toBeVisible();
    expect(screen.getByRole('link', { name: MDNS })).toBeVisible();

    http.post.mockRejectedValueOnce(
      new HubError('http', 'Incorrect Wi-Fi password', { status: 400 }),
    );
    await userEvent.click(screen.getByRole('button', { name: 'Test' }));
    await userEvent.click(
      within(screen.getByRole('dialog', { name: 'Test HomeNet?' })).getByRole('button', {
        name: 'Test',
      }),
    );
    await waitFor(() =>
      expect(appSnackbar().current?.message).toBe(
        'The Hub stayed on its network: Incorrect Wi-Fi password',
      ),
    );
  });

  it('forgets a fallback network after asking, then shows the list the Hub keeps', async () => {
    const { http } = fakeHub();
    renderScreen(http);
    await userEvent.click(await screen.findByRole('button', { name: 'Forget' }));
    const dialog = screen.getByRole('alertdialog', { name: 'Forget OldNet?' });
    await userEvent.click(within(dialog).getByRole('button', { name: 'Forget' }));
    expect(http.post).toHaveBeenCalledWith('/api/wifi-forget', { ssid: 'OldNet' });
    expect(await screen.findByText('None.')).toBeVisible();
  });

  it('hides the fallbacks and the adapter switch for a Hub that reports neither', async () => {
    const status = structuredClone(networkStatusFixture) as NetworkStatus;
    delete status.wifi_fallbacks;
    delete status.config?.usb_wifi_adapter;
    const { http } = fakeHub(status);
    renderScreen(http);
    await screen.findByRole('switch', { name: 'Wi-Fi setup over USB' });
    expect(screen.queryByText('Fallback networks')).toBeNull();
    expect(screen.queryByRole('switch', { name: 'USB Wi-Fi adapter' })).toBeNull();
  });

  it('keeps the typed address when the state cannot be read back after a save', async () => {
    const { http } = fakeHub();
    renderScreen(http);
    await userEvent.click(await screen.findByRole('radio', { name: /Fixed address/ }));
    await userEvent.type(screen.getByRole('textbox', { name: 'Address' }), '192.0.2.50');
    await userEvent.type(screen.getByRole('textbox', { name: 'Gateway' }), '192.0.2.1');
    // The Hub stores the settings, then does not answer the read that follows.
    const answer = http.get.getMockImplementation()!;
    http.get.mockImplementation(async (path: string, ...rest: unknown[]) => {
      if (path === '/api/network-status') throw new HubError('network', 'down');
      return answer(path, ...(rest as []));
    });
    await userEvent.click(screen.getAllByRole('button', { name: 'Save' })[0]);

    await waitFor(() =>
      expect(http.post).toHaveBeenCalledWith('/api/ethernet-save', expect.anything()),
    );
    await waitFor(() =>
      expect(screen.getByRole('textbox', { name: 'Address' })).toHaveValue('192.0.2.50'),
    );
  });

  it('drops the networks of a scan the sheet was closed on', async () => {
    const { http } = fakeHub();
    const answer = http.get.getMockImplementation()!;
    let late: (value: unknown) => void = () => {};
    let scans = 0;
    http.get.mockImplementation(async (path: string, ...rest: unknown[]) => {
      if (path !== '/api/wifi-scan') return answer(path, ...(rest as []));
      scans += 1;
      // The first scan answers last, with a network the second one no longer hears.
      if (scans === 1) return new Promise((resolve) => (late = resolve));
      return { ok: true, networks: [{ ...wifiScanFixture.networks[0], bssid: '' }] };
    });
    renderScreen(http);
    await userEvent.click(await screen.findByRole('button', { name: 'Find networks' }));
    let sheet = await screen.findByRole('dialog', { name: 'Networks nearby' });
    await userEvent.click(within(sheet).getByRole('button', { name: 'Close' }));
    await userEvent.click(screen.getByRole('button', { name: 'Find networks' }));
    sheet = await screen.findByRole('dialog', { name: 'Networks nearby' });
    await within(sheet).findByRole('button', {
      name: new RegExp(wifiScanFixture.networks[0].ssid),
    });

    late({ ok: true, networks: [{ ...wifiScanFixture.networks[1], ssid: 'Gone' }] });
    await new Promise((resolve) => setTimeout(resolve, 0));
    expect(within(sheet).queryByRole('button', { name: /Gone/ })).toBeNull();
  });

  it('offers Retry when the state cannot be read', async () => {
    const { http } = fakeHub();
    http.get.mockRejectedValueOnce(new HubError('network', 'Cannot reach the Hub'));
    renderScreen(http);
    await userEvent.click(await screen.findByRole('button', { name: 'Retry' }));
    expect(await screen.findByText('Wi-Fi (ath0)')).toBeVisible();
  });
});
