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
import { holdNextCall, mockHubHttp } from '../../../test/mock-hub-http';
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
    async (path: string, body: { ssid?: string; country?: string }): Promise<unknown> => {
      if (path === '/api/ethernet-save') {
        const config: Record<string, unknown> = { ...body };
        delete config.apply;
        Object.assign(state.status.config!, config);
      }
      if (path === '/api/wifi-forget') {
        state.status.wifi_fallbacks = state.status.wifi_fallbacks?.filter((s) => s !== body.ssid);
      }
      if (path === '/api/wifi-country') {
        state.status.wifi_country = body.country;
        return { ok: true, country: body.country };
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
  const router = createRouter();
  render(NetworkScreen, { props, context: routerContext(router) });
  return router;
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
    expect(screen.getByText('255.255.255.0')).toBeInTheDocument();
    expect(screen.getByText('192.0.2.1')).toBeInTheDocument();
    expect(screen.getByText('02:00:00:00:00:02')).toBeInTheDocument();
    expect(screen.getByText('Device: USB network and console')).toBeInTheDocument();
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
    for (const save of ['Save', 'Save and apply', 'Save and restart']) {
      const name = `${save} Ethernet and IP address`;
      expect(screen.getByRole('button', { name })).toBeDisabled();
    }
  });

  it('says where the Hub goes before it applies a static address', async () => {
    const { http } = fakeHub();
    renderScreen(http);
    await userEvent.click(await screen.findByRole('radio', { name: /Fixed address/ }));
    await userEvent.type(screen.getByRole('textbox', { name: 'Address' }), '192.0.2.50');
    await userEvent.type(screen.getByRole('textbox', { name: 'Gateway' }), '192.0.2.1');
    await userEvent.click(
      screen.getByRole('button', { name: 'Save and apply Ethernet and IP address' }),
    );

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

  it('says that a new fixed address is tried, then that the Hub gave it up', async () => {
    const { http, state } = fakeHub();
    http.post.mockImplementation(async (_path, body) => {
      Object.assign(state.status.config!, body as object);
      return { ok: true, trial_seconds: 120 };
    });
    renderScreen(http);
    await userEvent.click(await screen.findByRole('radio', { name: /Fixed address/ }));
    await userEvent.type(screen.getByRole('textbox', { name: 'Address' }), '192.0.2.50');
    await userEvent.click(
      screen.getByRole('button', { name: 'Save and apply Ethernet and IP address' }),
    );
    await userEvent.click(
      within(screen.getByRole('dialog')).getByRole('button', { name: 'Save and apply' }),
    );
    expect(
      await screen.findByText(/^The Hub tries this address\..* within 2 minutes,/),
    ).toBeInTheDocument();
    expect(screen.getByRole('radio', { name: /Fixed address/ })).toBeChecked();

    Object.assign(state.status, {
      config: structuredClone(networkStatusFixture.config),
      eth_trial: { state: 'reverted', ip: '192.0.2.50', reason: 'no_answer' },
    });
    await userEvent.click(screen.getByRole('button', { name: 'Refresh' }));
    const message =
      'The Hub went back to its previous IP settings: nothing reached it at 192.0.2.50.';
    expect(await screen.findByText(message)).toBeInTheDocument();
    expect(screen.queryByText(/^The Hub tries this address\./)).toBeNull();
    // The form shows what the Hub stores again.
    expect(screen.getByRole('radio', { name: /Automatic/ })).toBeChecked();

    await userEvent.click(screen.getByRole('button', { name: 'Close' }));
    expect(screen.queryByText(message)).toBeNull();
  });

  it.each([
    [120, '2 minutes'],
    [60, '1 minute'],
  ])('says a plain save has the address tried at the next start: %i s', async (seconds, time) => {
    const { http } = fakeHub();
    http.post.mockResolvedValue({ ok: true, trial_seconds: seconds });
    renderScreen(http);
    await userEvent.click(await screen.findByRole('radio', { name: /Fixed address/ }));
    await userEvent.type(screen.getByRole('textbox', { name: 'Address' }), '192.0.2.50');
    await userEvent.click(screen.getByRole('button', { name: 'Save Ethernet and IP address' }));
    expect(
      await screen.findByText(
        `The Hub tries this address from its next start. If nothing reaches it there within ${time}, it goes back to its previous settings.`,
      ),
    ).toBeInTheDocument();
    expect(screen.getByRole('link', { name: 'http://192.0.2.50:8089' })).toBeInTheDocument();
  });

  it.each([
    ['in_use', 'another device uses 192.0.2.50.'],
    ['interrupted', 'it restarted while it tried 192.0.2.50.'],
  ] as const)('says why the Hub gave an address up: %s', async (reason, text) => {
    const status: NetworkStatus = structuredClone(networkStatusFixture);
    status.eth_trial = { state: 'reverted', ip: '192.0.2.50', reason };
    renderScreen(fakeHub(status).http);
    expect(
      await screen.findByText(`The Hub went back to its previous IP settings: ${text}`),
    ).toBeInTheDocument();
  });

  it('restarts the Hub itself after an Ethernet save, which never does', async () => {
    const { http } = fakeHub();
    renderScreen(http);
    await userEvent.click(await screen.findByRole('switch', { name: 'Wi-Fi setup over USB' }));
    await userEvent.click(
      screen.getByRole('button', { name: 'Save and restart Ethernet and IP address' }),
    );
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

  it('turns the USB Wi-Fi adapter on, and says when the Hub found none', async () => {
    const { http } = fakeHub();
    renderScreen(http);
    expect(
      await screen.findByText(
        'A USB Wi-Fi 5 adapter plugged in at start becomes the Hub’s Wi-Fi, with 5 GHz networks.',
      ),
    ).toBeInTheDocument();
    await userEvent.click(screen.getByRole('switch', { name: 'USB Wi-Fi adapter' }));
    // Not saved yet: the text still follows what the Hub stores.
    expect(screen.queryByText('On, but no adapter was found at the last start.')).toBeNull();
    await userEvent.click(screen.getByRole('button', { name: 'Save Ethernet and IP address' }));
    await waitFor(() =>
      expect(http.post.mock.calls[0]?.[1]).toMatchObject({ usb_wifi_adapter: true }),
    );

    // Stored on, the Hub found no adapter at its last start.
    expect(
      await screen.findByText('On, but no adapter was found at the last start.'),
    ).toBeInTheDocument();
  });

  it('says when the USB Wi-Fi adapter is the Hub’s Wi-Fi', async () => {
    const status: NetworkStatus = structuredClone(networkStatusFixture);
    status.config!.usb_wifi_adapter = true;
    status.wifi_usb_adapter = true;
    renderScreen(fakeHub(status).http);
    expect(await screen.findByText('The adapter is the Hub’s Wi-Fi now.')).toBeInTheDocument();
  });

  it('saves the Wi-Fi network and restarts the Hub after asking', async () => {
    const { http } = fakeHub();
    renderScreen(http);
    await userEvent.click(await screen.findByRole('switch', { name: 'Hidden network' }));
    await userEvent.click(screen.getByRole('button', { name: 'Save and restart Wi-Fi' }));
    const dialog = screen.getByRole('alertdialog', { name: 'Save and restart the Hub?' });
    expect(http.post).not.toHaveBeenCalled();
    await userEvent.click(within(dialog).getByRole('button', { name: 'Save and restart' }));

    expect(http.post.mock.calls).toEqual([
      [
        '/api/wifi-save',
        expect.objectContaining({ ssid: 'HomeNet', hidden: true, apply: 'reboot' }),
        { timeoutMs: 30_000 },
      ],
    ]);
    expect(
      await screen.findByText('The Hub restarts with the new settings: back in about a minute.'),
    ).toBeVisible();
    expect(appSnackbar().current?.message).toBe('Saved: the Hub restarts.');
  });

  it('fills the Wi-Fi form from a scan and switches after the Hub’s test', async () => {
    const { http } = fakeHub();
    renderScreen(http);
    await userEvent.click(await screen.findByRole('button', { name: 'Find networks' }));
    const sheet = await screen.findByRole('dialog', { name: 'Networks nearby' });
    expect(await within(sheet).findByText('Strong signal (-45 dBm)')).toBeInTheDocument();
    expect(within(sheet).getByText('Weak signal (-80 dBm)')).toBeInTheDocument();
    await userEvent.click(await within(sheet).findByRole('button', { name: /Guest/ }));

    const ssid = screen.getByRole('textbox', { name: 'Network name (SSID)' });
    expect(ssid).toHaveValue('Guest');
    expect(screen.getByRole('switch', { name: 'Open network, no password' })).toBeChecked();
    await userEvent.click(screen.getByRole('button', { name: 'Save and apply Wi-Fi' }));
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

  it('waits for an Ethernet save before leaving, without asking', async () => {
    const { http } = fakeHub();
    const router = renderScreen(http);
    await userEvent.click(await screen.findByRole('switch', { name: 'Wi-Fi setup over USB' }));
    const answer = holdNextCall(http.post);
    await userEvent.click(screen.getByRole('button', { name: 'Save Ethernet and IP address' }));
    await router.navigate('/settings');
    expect(router.leavePending).toBe(false);
    expect(router.path).toBe('/');

    answer();
    await waitFor(() => expect(router.path).toBe('/settings'));
  });

  it('waits for a Wi-Fi save and the network read again before leaving, without asking', async () => {
    const { http } = fakeHub();
    const router = renderScreen(http);
    await userEvent.click(await screen.findByRole('switch', { name: 'Hidden network' }));
    const answer = holdNextCall(http.post);
    await userEvent.click(screen.getByRole('button', { name: 'Save Wi-Fi' }));
    await router.navigate('/settings');
    expect(router.leavePending).toBe(false);

    answer();
    await waitFor(() => expect(router.path).toBe('/settings'));
    expect(router.leavePending).toBe(false);
  });

  it('keeps the stored password when none is typed', async () => {
    const { http } = fakeHub();
    renderScreen(http);
    await userEvent.click(await screen.findByRole('switch', { name: 'Hidden network' }));
    await userEvent.click(screen.getByRole('button', { name: 'Save Wi-Fi' }));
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

  it('applies the Wi-Fi country alone and keeps the network being typed', async () => {
    const { http } = fakeHub();
    renderScreen(http);
    const country = await screen.findByRole('combobox', { name: 'Country or region' });
    const apply = screen.getByRole('button', { name: 'Apply country' });
    expect(country).toHaveValue('');
    expect(apply).toBeDisabled();
    await userEvent.type(screen.getByRole('textbox', { name: 'Network name (SSID)' }), '2');
    await userEvent.selectOptions(country, 'Germany (DE)');
    await userEvent.click(apply);

    expect(http.post).toHaveBeenCalledWith(
      '/api/wifi-country',
      { country: 'DE' },
      { timeoutMs: 45_000 },
    );
    await waitFor(() => expect(appSnackbar().current?.message).toBe('Wi-Fi country updated.'));
    expect(apply).toBeDisabled();
    expect(screen.getByRole('textbox', { name: 'Network name (SSID)' })).toHaveValue('HomeNet2');
  });

  it('keeps the country chosen when the Hub refuses it or does not answer', async () => {
    const { http } = fakeHub();
    http.post.mockRejectedValueOnce(
      new HubError(
        'http',
        'Wi-Fi connection failed with this country setting; previous country restored',
        { status: 400 },
      ),
    );
    renderScreen(http);
    const country = await screen.findByRole('combobox', { name: 'Country or region' });
    await userEvent.selectOptions(country, 'United States (US)');
    await userEvent.click(screen.getByRole('button', { name: 'Apply country' }));
    await waitFor(() =>
      expect(appSnackbar().current?.message).toBe(
        'The Hub kept its country: Wi-Fi connection failed with this country setting; previous country restored',
      ),
    );
    expect(country).toHaveValue('US');

    appSnackbar().clear();
    http.post.mockRejectedValueOnce(new HubError('timeout', 'The Hub did not answer'));
    await userEvent.click(screen.getByRole('button', { name: 'Apply country' }));
    await waitFor(() =>
      expect(appSnackbar().current?.message).toBe(
        'No answer from the Hub. Open this page again to see which country it kept.',
      ),
    );
    expect(screen.getByRole('button', { name: 'Apply country' })).toBeEnabled();
  });

  it('tries a new country with the network, and keeps it out of a store-only save', async () => {
    const { http } = fakeHub();
    renderScreen(http);
    const ssid = await screen.findByRole('textbox', { name: 'Network name (SSID)' });
    await userEvent.clear(ssid);
    await userEvent.type(ssid, 'Guest');
    await userEvent.selectOptions(
      screen.getByRole('combobox', { name: 'Country or region' }),
      'Germany (DE)',
    );
    expect(screen.getByText(/The new country goes with the network/)).toBeVisible();
    expect(screen.getByRole('button', { name: 'Save Wi-Fi' })).toBeDisabled();

    await userEvent.click(screen.getByRole('button', { name: 'Save and apply Wi-Fi' }));
    await userEvent.click(
      within(screen.getByRole('dialog', { name: 'Switch to Guest?' })).getByRole('button', {
        name: 'Save and apply',
      }),
    );
    expect(http.post).toHaveBeenCalledWith(
      '/api/wifi-save',
      {
        ssid: 'Guest',
        password: '',
        open: false,
        hidden: false,
        keep_password: true,
        country: 'DE',
        apply: 'apply',
      },
      { timeoutMs: 30_000 },
    );
  });

  it('asks once the country is applied if the network typed is still unsaved', async () => {
    const { http } = fakeHub();
    const router = renderScreen(http);
    await userEvent.type(await screen.findByRole('textbox', { name: 'Network name (SSID)' }), '2');
    await userEvent.selectOptions(
      screen.getByRole('combobox', { name: 'Country or region' }),
      'Norway (NO)',
    );
    const answer = holdNextCall(http.post);
    await userEvent.click(screen.getByRole('button', { name: 'Apply country' }));
    await router.navigate('/settings');
    expect(router.leavePending).toBe(false);

    // The country went alone: the network is not saved.
    answer();
    await waitFor(() => expect(router.leavePending).toBe(true));
    expect(router.path).toBe('/');
  });

  it('holds the form while the country applies, and asks before leaving one not applied', async () => {
    const { http } = fakeHub();
    let answer: (reply: unknown) => void = () => {};
    http.post.mockImplementationOnce(() => new Promise((resolve) => (answer = resolve)));
    const router = renderScreen(http);
    const country = await screen.findByRole('combobox', { name: 'Country or region' });
    await userEvent.selectOptions(country, 'Germany (DE)');
    await router.navigate('/settings');
    expect(router.leavePending).toBe(true);
    router.cancelLeave();

    await userEvent.click(screen.getByRole('button', { name: 'Apply country' }));
    expect(country).toBeDisabled();
    expect(screen.getByRole('button', { name: 'Test' })).toBeDisabled();
    answer({ ok: true, country: 'DE' });
    await waitFor(() => expect(country).toBeEnabled());
    await router.navigate('/settings');
    expect(router.leavePending).toBe(false);
  });

  it('shows a country set elsewhere that the list lacks', async () => {
    const { http } = fakeHub({ ...structuredClone(networkStatusFixture), wifi_country: 'IL' });
    renderScreen(http);
    const country = await screen.findByRole('combobox', { name: 'Country or region' });
    expect(country).toHaveValue('IL');
    expect(within(country).getByRole('option', { name: 'Israel (IL)' })).toBeInTheDocument();
  });

  it('forgets a fallback network after asking, then shows the list the Hub keeps', async () => {
    const { http } = fakeHub();
    renderScreen(http);
    await userEvent.click(await screen.findByRole('button', { name: 'Forget OldNet' }));
    const dialog = screen.getByRole('alertdialog', { name: 'Forget OldNet?' });
    await userEvent.click(within(dialog).getByRole('button', { name: 'Forget' }));
    expect(http.post).toHaveBeenCalledWith('/api/wifi-forget', { ssid: 'OldNet' });
    expect(await screen.findByText('None.')).toBeVisible();
  });

  it('hides the fallbacks and the adapter switch for a Hub that reports neither', async () => {
    const status = structuredClone(networkStatusFixture) as NetworkStatus;
    delete status.wifi_fallbacks;
    delete status.config?.usb_wifi_adapter;
    delete status.wifi_country;
    const { http } = fakeHub(status);
    renderScreen(http);
    await screen.findByRole('switch', { name: 'Wi-Fi setup over USB' });
    expect(screen.queryByText('Fallback networks')).toBeNull();
    expect(screen.queryByRole('combobox', { name: 'Country or region' })).toBeNull();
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
    await userEvent.click(screen.getByRole('button', { name: 'Save Ethernet and IP address' }));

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
