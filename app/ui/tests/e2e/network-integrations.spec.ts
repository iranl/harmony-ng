import { expect, test, type Page, type Request, type WebSocketRoute } from '@playwright/test';

const HUB_ID = '20140101120000-000001';
const MDNS = `http://harmony-ng-${HUB_ID}.local:8089`;

/**
 * A Hub with sign-in off whose network, MQTT and devices answer as stored, for the Network and
 * Integrations pages. `vite preview` has no Hub, so these routes answer as one; a save changes
 * what the next read gives, and the socket acknowledges every request.
 */
async function fakeHub(page: Page) {
  const hub = {
    network: {
      ok: true,
      usb_host_mode: false,
      active_interface: 'ath0',
      connection_type: 'Wi-Fi',
      mode: 'wifi',
      ip: '192.0.2.10',
      netmask: '255.255.255.0',
      mac: '02:00:00:00:00:02',
      gateway: '192.0.2.1',
      eth_present: false,
      eth_interface: 'none',
      wifi_connected: true,
      wifi_ip: '192.0.2.10',
      wifi_ssid: 'HomeNet',
      wifi_fallbacks: [] as string[],
      wifi_country: '',
      config: { eth_mode: 'dhcp', eth_netmask: '255.255.255.0', usb_wifi_setup: true },
      ifconfig: 'ath0      Link encap:Ethernet  HWaddr 02:00:00:00:00:02\n',
    } as Record<string, unknown> & { wifi_fallbacks: string[]; config: Record<string, unknown> },
    mqtt: {
      enabled: true,
      host: '192.0.2.50',
      port: 1883,
      username: 'hub',
      baseTopic: 'harmony/hub',
      clientId: 'harmony_hub_00000000001',
      discoveryPrefix: 'homeassistant',
      haDiscovery: true,
      has_password: true,
    } as Record<string, unknown>,
    password: 'stored-secret',
    posts: [] as { path: string; body: Record<string, unknown> }[],
    frames: [] as Record<string, unknown>[],
    sockets: [] as WebSocketRoute[],
  };

  const broker = () => ({
    connected: true,
    broker: hub.mqtt.host,
    port: hub.mqtt.port,
    baseTopic: hub.mqtt.baseTopic,
    v2: true,
  });
  // The snapshot's `mqtt_status` carries the two switches (docs/API.md 10.13a)...
  const mqttStatus = () => ({
    ok: true,
    enabled: hub.mqtt.enabled,
    haDiscovery: hub.mqtt.haDiscovery,
    ...broker(),
  });
  // ...which `GET /api/mqtt-status` has only in `config` (8.1).
  const mqttStatusAnswer = () => ({
    ok: true,
    ...broker(),
    defaultClientId: 'harmony_hub_00000000001',
    config: hub.mqtt,
  });

  const answers: Record<string, (body: Record<string, unknown>) => unknown> = {
    '/api/auth/me': () => ({ ok: true, auth_enabled: false, authenticated: false }),
    '/api/network-status': () => hub.network,
    '/api/system-info': () => ({ ok: true, network_details: 'Iface\tDestination\nath0\t00000000' }),
    '/api/kernel-packages': () => ({ ok: true, build: '', packages: [], busy: false, message: '' }),
    '/api/settings': () => ({ ok: true, mdns_enabled: true, legacy_enabled: false }),
    '/api/wifi-scan': () => ({
      ok: true,
      networks: [
        {
          ssid: 'Upstairs',
          bssid: '02:00:00:00:01:01',
          signal: -60,
          channel: 6,
          frequency: 2437,
          security: 'WPA2',
          flags: '',
        },
      ],
    }),
    '/api/ethernet-save': (body) => {
      const config = { ...body };
      delete config.apply;
      hub.network.config = config;
      return { ok: true, message: 'Ethernet configuration saved' };
    },
    '/api/wifi-save': (body) => {
      // The network left stays as a fallback (docs/API.md 8.2).
      hub.network.wifi_fallbacks = [String(hub.network.wifi_ssid)];
      hub.network.wifi_ssid = body.ssid;
      return { ok: true, message: 'Wi-Fi settings verified and applied' };
    },
    '/api/wifi-country': (body) => {
      hub.network.wifi_country = body.country;
      return { ok: true, country: body.country };
    },
    '/api/wifi-forget': (body) => {
      hub.network.wifi_fallbacks = hub.network.wifi_fallbacks.filter((s) => s !== body.ssid);
      return { ok: true };
    },
    '/api/mqtt-status': mqttStatusAnswer,
    '/api/ha-bridge': () => ({
      ok: true,
      connected: false,
      instance: null,
      name: null,
      since: null,
      devices: 0,
      notExported: 0,
    }),
    '/api/mqtt-save': (body) => {
      const { password, ...rest } = body;
      Object.assign(hub.mqtt, rest);
      if (typeof password === 'string' && password) hub.password = password;
      return { ok: true, message: 'MQTT settings saved' };
    },
    '/api/system-action': () => ({ ok: true }),
    '/api/inventory': () => ({
      devices: [
        {
          id: '2001',
          name: 'TV',
          type: 'IR',
          commands: [{ name: 'PowerOn' }, { name: 'InputHdmi1' }],
        },
      ],
    }),
  };

  await page.route('**/health', (route) =>
    route.fulfill({ json: { service: 'hub_daemon', status: 'ok' } }),
  );
  await page.route('**/api/**', (route) => {
    const request: Request = route.request();
    const { pathname } = new URL(request.url());
    const answer = answers[pathname];
    if (!answer) return route.abort();
    const body = (request.method() === 'POST' ? request.postDataJSON() : {}) as Record<
      string,
      unknown
    >;
    if (request.method() === 'POST') hub.posts.push({ path: pathname, body });
    return route.fulfill({ json: answer(body) });
  });
  await page.routeWebSocket('**/ws', (socket) => {
    hub.sockets.push(socket);
    socket.send(
      JSON.stringify({
        type: 'snapshot',
        hub: {
          hub_name: 'Test Hub',
          hub_id: HUB_ID,
          version: '4.0.0',
          api_version: 2,
          capabilities: ['events', 'snapshot', 'mdns', 'mqtt_v2'],
          legacy_enabled: false,
          mdns_enabled: true,
          boot_time: null,
          ir_capture: false,
          updating: false,
          update_state: 'idle',
          auth_enabled: false,
          uptime_sec: 10,
        },
        activity_state: null,
        bt_status: null,
        rf_status: null,
        mqtt_status: { type: 'mqtt_status', seq: 1, ts: 1, ...mqttStatus() },
        config: { files: {} },
        seq: 1,
        ts: 1,
      }),
    );
    socket.onMessage((message) => {
      const frame = JSON.parse(String(message)) as Record<string, unknown>;
      hub.frames.push(frame);
      socket.send(
        JSON.stringify({ type: 'ack', action: frame.action, ok: true, msgId: frame.msgId }),
      );
    });
  });
  return hub;
}

test.describe('Network page', () => {
  test('applies a static address after saying where the Hub goes, and reads it back', async ({
    page,
  }) => {
    const hub = await fakeHub(page);
    await page.goto('/#/settings/network');
    await expect(page.getByText('Connected to HomeNet, 192.0.2.10')).toBeVisible();

    await page.getByRole('radio', { name: /Fixed address/ }).check();
    await page.getByRole('textbox', { name: 'Address' }).fill('192.0.2.300');
    await expect(
      page.getByText('Enter an IPv4 address, such as 192.168.1.50.').first(),
    ).toBeVisible();
    await page.getByRole('textbox', { name: 'Address' }).fill('192.0.2.50');
    await page.getByRole('textbox', { name: 'Gateway' }).fill('192.0.2.1');
    await page.getByRole('button', { name: 'Save and apply' }).first().click();

    const dialog = page.getByRole('dialog', { name: 'Apply the IP settings now?' });
    await expect(dialog.getByRole('link', { name: 'http://192.0.2.50:8089' })).toBeVisible();
    await expect(dialog.getByRole('link', { name: MDNS })).toBeVisible();
    await dialog.getByRole('button', { name: 'Save and apply' }).click();

    await expect(page.getByRole('link', { name: 'http://192.0.2.50:8089' })).toBeVisible();
    expect(hub.posts).toEqual([
      {
        path: '/api/ethernet-save',
        body: {
          eth_enabled: true,
          eth_fallback_wifi: true,
          eth_mode: 'static',
          eth_ip: '192.0.2.50',
          eth_netmask: '255.255.255.0',
          eth_gateway: '192.0.2.1',
          eth_dns: '',
          usb_wifi_setup: true,
          apply: 'apply',
        },
      },
    ]);

    await page.reload();
    await expect(page.getByRole('radio', { name: /Fixed address/ })).toBeChecked();
    await expect(page.getByRole('textbox', { name: 'Address' })).toHaveValue('192.0.2.50');
  });

  test('switches Wi-Fi from a scan, keeps the old network as a fallback, then forgets it', async ({
    page,
  }) => {
    const hub = await fakeHub(page);
    await page.goto('/#/settings/network');
    await page.getByRole('button', { name: 'Find networks' }).click();
    await page
      .getByRole('dialog', { name: 'Networks nearby' })
      .getByRole('button', { name: /Upstairs/ })
      .click();
    await page.getByLabel('Password', { exact: true }).fill('upstairs-key');
    await page.getByRole('button', { name: 'Save and apply' }).nth(1).click();
    const dialog = page.getByRole('dialog', { name: 'Switch to Upstairs?' });
    await expect(dialog.getByRole('link', { name: MDNS })).toBeVisible();
    await dialog.getByRole('button', { name: 'Save and apply' }).click();

    await expect(page.getByText('Connected to Upstairs, 192.0.2.10')).toBeVisible();
    expect(hub.posts.at(-1)).toEqual({
      path: '/api/wifi-save',
      body: {
        ssid: 'Upstairs',
        password: 'upstairs-key',
        open: false,
        hidden: false,
        keep_password: false,
        apply: 'apply',
      },
    });

    const fallbacks = page.getByRole('list', { name: 'Fallback networks' });
    await expect(fallbacks.getByText('HomeNet')).toBeVisible();
    await fallbacks.getByRole('button', { name: 'Forget' }).click();
    await page
      .getByRole('alertdialog', { name: 'Forget HomeNet?' })
      .getByRole('button', { name: 'Forget' })
      .click();
    await expect(page.getByText('None.')).toBeVisible();
    expect(hub.posts.at(-1)).toEqual({ path: '/api/wifi-forget', body: { ssid: 'HomeNet' } });
  });

  test('names the countries in Bokmål for Nynorsk, which Chromium has no names for', async ({
    page,
  }) => {
    await fakeHub(page);
    await page.addInitScript(() => localStorage.setItem('harmony-ng.locale', 'nn'));
    await page.goto('/#/settings/network');
    const country = page.getByRole('combobox', { name: 'Land eller region' });
    await expect(country.getByRole('option', { name: 'Tyskland (DE)' })).toHaveCount(1);
  });

  test('sets the Wi-Fi country, named in the language of the page', async ({ page }) => {
    const hub = await fakeHub(page);
    await page.goto('/#/settings/network');
    const country = page.getByRole('combobox', { name: 'Country or region' });
    await expect(country).toHaveValue('');
    await country.selectOption({ label: 'Norway (NO)' });
    await page.getByRole('button', { name: 'Apply country' }).click();

    await expect(page.getByText('Wi-Fi country updated.')).toBeVisible();
    await expect(page.getByRole('button', { name: 'Apply country' })).toBeDisabled();
    expect(hub.posts.at(-1)).toEqual({ path: '/api/wifi-country', body: { country: 'NO' } });
  });
});

test.describe('Integrations page', () => {
  test('saves the broker without sending an empty password, and follows its live state', async ({
    page,
  }) => {
    const hub = await fakeHub(page);
    await page.goto('/#/settings/integrations');
    const host = page.getByRole('textbox', { name: 'Broker address' });
    await expect(host).toHaveValue('192.0.2.50');
    await expect(page.getByText('Connected', { exact: true })).toBeVisible();

    await host.fill('broker.example');
    await page.getByRole('button', { name: 'Save' }).click();
    await expect(page.getByText('MQTT settings saved: the Hub connects again.')).toBeVisible();
    expect(hub.posts).toEqual([{ path: '/api/mqtt-save', body: { host: 'broker.example' } }]);
    expect(hub.password).toBe('stored-secret');

    await page.reload();
    await expect(host).toHaveValue('broker.example');

    for (const socket of hub.sockets) {
      socket.send(
        JSON.stringify({
          type: 'mqtt_status',
          seq: 2,
          ts: 2,
          enabled: true,
          connected: false,
          broker: 'broker.example',
          port: 1883,
          baseTopic: 'harmony/hub',
          haDiscovery: true,
        }),
      );
    }
    await expect(page.getByText('Not connected', { exact: true })).toBeVisible();
    await expect(page.getByRole('button', { name: 'Publish' })).toBeDisabled();
  });

  test('builds a Home Assistant action, tests it on the Hub, and asks for rediscovery', async ({
    page,
  }) => {
    const hub = await fakeHub(page);
    await page.goto('/#/settings/integrations');
    await page.getByRole('combobox', { name: 'Command' }).selectOption('InputHdmi1');
    await page.getByRole('button', { name: 'Add' }).click();
    await page.getByRole('combobox', { name: 'Command' }).selectOption('PowerOn');
    await page.getByRole('button', { name: 'Add' }).click();
    await page.getByRole('button', { name: 'Move PowerOn up' }).click();
    await expect(page.getByLabel('Generated YAML')).toContainText(
      'device_id: "2001"  # TV\n          command:\n            - PowerOn\n            - InputHdmi1',
    );

    await page.getByRole('button', { name: 'Test on the Hub' }).click();
    await expect(page.getByText('Sent to the Hub.')).toBeVisible();
    expect(hub.frames.find((frame) => frame.action === 'send_command')).toMatchObject({
      deviceId: '2001',
      command: ['PowerOn', 'InputHdmi1'],
      num_repeats: 1,
      delay_secs: 0.4,
      hold_secs: 0,
    });

    await page.getByRole('button', { name: 'Publish' }).click();
    await expect(page.getByText('Asked the Hub to publish its entities again.')).toBeVisible();
    expect(hub.posts.at(-1)).toEqual({
      path: '/api/system-action',
      body: { action: 'mqtt_publish', topic: 'harmony/hub/sync', payload: 'PRESS' },
    });
  });
});
