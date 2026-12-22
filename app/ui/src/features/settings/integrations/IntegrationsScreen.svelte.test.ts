import { render, screen, waitFor, within } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { flushSync } from 'svelte';
import { afterEach, describe, expect, it, vi } from 'vitest';
import { appSnackbar } from '../../../lib/components/snackbar.svelte.js';
import { HubError } from '../../../lib/services/http';
import type {
  HaBridgeEvent,
  HubSnapshot,
  MqttStatusEvent,
  MqttStatusResponse,
} from '../../../lib/services/types';
import { routerContext } from '../../../lib/router/context';
import { createRouter } from '../../../lib/router/router.svelte';
import { haBridgeConnectedFixture, haBridgeStateFixture } from '../../../test/fixtures/haBridge';
import { mqttStatusFixture, mqttStatusResponseFixture } from '../../../test/fixtures/mqttStatus';
import { hubSettingsFixture } from '../../../test/fixtures/settings';
import { snapshotFixture } from '../../../test/fixtures/snapshot';
import { holdNextCall, mockHubHttp } from '../../../test/mock-hub-http';
import IntegrationsScreen from './IntegrationsScreen.svelte';

/** A Hub that stores the MQTT settings it is sent, as `POST /api/mqtt-save` does. */
function fakeHub() {
  const stored = structuredClone(mqttStatusResponseFixture) as MqttStatusResponse;
  const settings = { ...hubSettingsFixture };
  const http = mockHubHttp(
    async (path: string): Promise<unknown> => {
      if (path === '/api/mqtt-status') return structuredClone(stored);
      if (path === '/api/ha-bridge') return { ok: true, ...haBridgeStateFixture };
      if (path === '/api/settings') return { ...settings };
      throw new HubError('http', 'not here', { status: 404 });
    },
    async (path: string, body: Record<string, unknown>): Promise<unknown> => {
      if (path === '/api/mqtt-save') {
        const { password, ...rest } = body;
        Object.assign(stored.config!, rest, password ? { has_password: true } : {});
      }
      if (path === '/api/settings') Object.assign(settings, body);
      return path === '/api/settings' ? { ...settings } : { ok: true };
    },
  );
  return { http, stored };
}

function renderScreen(
  http: ReturnType<typeof fakeHub>['http'],
  mqttStatus: MqttStatusEvent | null = mqttStatusFixture,
  router = createRouter(),
  haBridge: HaBridgeEvent | null = haBridgeConnectedFixture,
  snapshot: HubSnapshot | null = snapshotFixture,
) {
  const hub = $state({ mqttStatus, haBridge, snapshot, sendCommand: vi.fn() });
  const props = {
    http,
    hub,
    inventory: { devices: [], error: null, follow: vi.fn(), load: vi.fn() },
    session: { role: 'admin' as const },
  };
  render(IntegrationsScreen, { props, context: routerContext(router) });
  return hub;
}

const save = () => screen.getByRole('button', { name: 'Save' });

afterEach(() => appSnackbar().clear());

describe('IntegrationsScreen', () => {
  it('shows the stored broker and its live state', async () => {
    const { http } = fakeHub();
    const hub = renderScreen(http);
    expect(await screen.findByRole('textbox', { name: 'Broker address' })).toHaveValue(
      '192.0.2.50',
    );
    expect(screen.getByRole('textbox', { name: 'Base topic' })).toHaveValue('harmony/hub');
    const mqttList = screen.getByRole('list', { name: 'MQTT broker' });
    expect(within(mqttList).getByText('Connected')).toBeVisible();
    expect(save()).toBeDisabled();

    hub.mqttStatus = { ...mqttStatusFixture, connected: false };
    expect(await within(mqttList).findByText('Not connected')).toBeVisible();
  });

  it('keeps what is typed, and its focus, while the broker’s state is pushed (UI_INVENTORY 19.04)', async () => {
    const { http } = fakeHub();
    const hub = renderScreen(http);
    const address = await screen.findByRole('textbox', { name: 'Broker address' });
    await userEvent.clear(address);
    await userEvent.type(address, 'mqtt.lan');

    hub.mqttStatus = { ...mqttStatusFixture, connected: false };
    hub.mqttStatus = { ...mqttStatusFixture, connected: true };
    flushSync();

    expect(address).toHaveValue('mqtt.lan');
    expect(address).toHaveFocus();
    expect(save()).toBeEnabled();
  });

  it('saves what changed, keeps the stored password unless one is typed, and reads it back', async () => {
    const { http } = fakeHub();
    renderScreen(http);
    const host = await screen.findByRole('textbox', { name: 'Broker address' });
    await userEvent.clear(host);
    await userEvent.type(host, 'broker.lan');
    await userEvent.click(save());
    expect(http.post).toHaveBeenLastCalledWith('/api/mqtt-save', { host: 'broker.lan' });
    await waitFor(() => expect(save()).toBeDisabled());
    expect(http.get).toHaveBeenLastCalledWith('/api/mqtt-status');
    expect(appSnackbar().current?.message).toBe('MQTT settings saved: the Hub connects again.');

    await userEvent.type(screen.getByLabelText('Password'), 'n3w-secret');
    await userEvent.click(save());
    expect(http.post).toHaveBeenLastCalledWith('/api/mqtt-save', { password: 'n3w-secret' });
    await waitFor(() => expect(screen.getByLabelText('Password')).toHaveValue(''));
  });

  it('waits for the save before leaving, without asking', async () => {
    const { http } = fakeHub();
    const router = createRouter();
    renderScreen(http, mqttStatusFixture, router);
    const host = await screen.findByRole('textbox', { name: 'Broker address' });
    await userEvent.clear(host);
    await userEvent.type(host, 'broker.lan');
    const answer = holdNextCall(http.post);
    await userEvent.click(save());
    await router.navigate('/remote');
    expect(router.leavePending).toBe(false);
    expect(router.path).toBe('/');

    answer();
    await waitFor(() => expect(router.path).toBe('/remote'));
  });

  it('saves the switches, the port, the client id and the discovery prefix', async () => {
    const { http } = fakeHub();
    renderScreen(http);
    const port = await screen.findByRole('spinbutton', { name: 'Port' });
    await userEvent.click(screen.getByRole('switch', { name: 'Use MQTT' }));
    await userEvent.clear(port);
    await userEvent.type(port, '8883');
    const clientId = screen.getByRole('textbox', { name: 'Client ID' });
    await userEvent.clear(clientId);
    await userEvent.type(clientId, ' hub-2 ');
    const prefix = screen.getByRole('textbox', { name: 'Discovery prefix' });
    await userEvent.clear(prefix);
    await userEvent.type(prefix, 'ha');
    await userEvent.click(screen.getByRole('switch', { name: /Home Assistant entities/ }));
    await userEvent.click(save());

    expect(http.post).toHaveBeenLastCalledWith('/api/mqtt-save', {
      enabled: false,
      port: 8883,
      clientId: 'hub-2',
      discoveryPrefix: 'ha',
      haDiscovery: false,
    });
    await waitFor(() => expect(save()).toBeDisabled());
    expect(screen.getByRole('switch', { name: 'Use MQTT' })).not.toBeChecked();
  });

  it('never sends an emptied client id, which the Hub would ignore', async () => {
    const { http } = fakeHub();
    renderScreen(http);
    await userEvent.clear(await screen.findByRole('textbox', { name: 'Client ID' }));
    expect(save()).toBeDisabled();
    await userEvent.type(screen.getByRole('textbox', { name: 'Base topic' }), '2');
    await userEvent.click(save());

    expect(http.post).toHaveBeenLastCalledWith('/api/mqtt-save', { baseTopic: 'harmony/hub2' });
  });

  it.each([
    ['Broker address', '', 'Enter the broker’s address.'],
    ['Port', '70000', 'Enter a port from 1 to 65535.'],
    ['Client ID', 'hub 2', 'The client ID cannot hold spaces.'],
    [
      'Discovery prefix',
      'home/#',
      'Enter a topic without spaces, + or #, and without an empty level.',
    ],
  ])('keeps %s from being saved as %j', async (label, value, error) => {
    const { http } = fakeHub();
    renderScreen(http);
    const field = await screen.findByLabelText(label, { selector: 'input' });
    await userEvent.clear(field);
    if (value) await userEvent.type(field, value);

    expect(screen.getAllByText(error).length).toBeGreaterThan(0);
    expect(save()).toBeDisabled();
  });

  it('keeps the input when the Hub refuses, and blocks what it would refuse', async () => {
    const { http } = fakeHub();
    http.post.mockRejectedValueOnce(new HubError('http', 'flash full', { status: 500 }));
    renderScreen(http);
    const topic = await screen.findByRole('textbox', { name: 'Base topic' });
    await userEvent.type(topic, '/#');
    expect(save()).toBeDisabled();
    expect(screen.getAllByText(/Enter a topic without spaces/).length).toBeGreaterThan(0);

    await userEvent.clear(topic);
    await userEvent.type(topic, 'home/harmony');
    await userEvent.click(save());
    await waitFor(() => expect(appSnackbar().current?.message).toBe('Not saved: flash full'));
    expect(topic).toHaveValue('home/harmony');
  });

  it('lists the topics and the script under the stored base topic', async () => {
    const { http, stored } = fakeHub();
    // Another base topic than the default, which a reference fixed to it would not show.
    stored.baseTopic = stored.config!.baseTopic = 'home/harmony';
    renderScreen(http);
    expect(await screen.findByText('home/harmony/send_command')).toBeInTheDocument();
    // The topics of docs/API.md 8.1 an automation uses, the legacy page's retained ones included.
    expect(screen.getAllByRole('term').map((term) => term.textContent)).toEqual(
      [
        'status',
        'hub',
        'activity_state',
        'bt',
        'rf',
        'activity/set',
        'send_command',
        'command/<device>/<command>',
        'cmd',
        'cmd/response',
        'sync',
        'config',
        'inventory/index',
        'remote/<slot>/button',
        'sleep_timer/set',
      ].map((topic) => `home/harmony/${topic}`),
    );
    const definitions = screen.getAllByRole('definition');
    expect(definitions[3]).toHaveTextContent(/^The Bluetooth state/);
    expect(definitions[4]).toHaveTextContent(/^The state of the RF remotes/);
    expect(definitions.filter((item) => item.textContent?.includes('retained'))).toHaveLength(7);
    expect(screen.getByLabelText('Send command script (scripts.yaml)')).toHaveTextContent(
      'topic: "home/harmony/send_command"',
    );
  });

  it('asks the Hub to publish its entities again only while the broker is connected', async () => {
    const { http } = fakeHub();
    const hub = renderScreen(http);
    const publish = await screen.findByRole('button', { name: 'Publish' });
    await userEvent.click(publish);
    expect(http.post).toHaveBeenCalledWith('/api/system-action', {
      action: 'mqtt_publish',
      topic: 'harmony/hub/sync',
      payload: 'PRESS',
    });

    hub.mqttStatus = { ...mqttStatusFixture, connected: false };
    await waitFor(() => expect(publish).toBeDisabled());
  });

  it('shows a stored broker that is on but not connected until the Hub pushes its state', async () => {
    const { http, stored } = fakeHub();
    stored.connected = false;
    renderScreen(http, null);
    const mqttList = await screen.findByRole('list', { name: 'MQTT broker' });
    expect(within(mqttList).getByText('Not connected')).toBeVisible();
    expect(screen.getByRole('button', { name: 'Publish' })).toBeDisabled();
  });

  it('offers to publish the entities from the stored settings until the Hub pushes its state', async () => {
    const { http } = fakeHub();
    renderScreen(http, null);
    const mqttList = await screen.findByRole('list', { name: 'MQTT broker' });
    expect(within(mqttList).getByText('Connected')).toBeVisible();
    expect(screen.getByRole('button', { name: 'Publish' })).toBeEnabled();
  });

  it('turns the Logitech-compatible mode on at once', async () => {
    const { http } = fakeHub();
    renderScreen(http);
    const toggle = await screen.findByRole('switch', { name: 'Answer as a Logitech Hub' });
    await userEvent.click(toggle);
    expect(http.post).toHaveBeenCalledWith('/api/settings', { legacy_enabled: true });
    await waitFor(() => expect(appSnackbar().current?.message).toBe('Logitech-compatible mode on'));
  });

  it('shows the Home Assistant bridge card alongside the Home Assistant section', async () => {
    const { http } = fakeHub();
    renderScreen(http);
    expect(await screen.findByText('Home Assistant bridge')).toBeVisible();
    expect(screen.getByText('Home')).toBeVisible();
    expect(screen.getByText('12 devices')).toBeVisible();
    expect(screen.getByRole('button', { name: 'Forget instance' })).toBeVisible();
  });

  it('hides the bridge card and skips GET /api/ha-bridge on a Hub without ha_bridge', async () => {
    const { http } = fakeHub();
    const withoutBridge: HubSnapshot = {
      ...snapshotFixture,
      hub: {
        ...snapshotFixture.hub,
        capabilities: snapshotFixture.hub.capabilities.filter((cap) => cap !== 'ha_bridge'),
      },
    };
    renderScreen(http, mqttStatusFixture, createRouter(), null, withoutBridge);

    expect(await screen.findByText('Home Assistant')).toBeVisible();
    expect(screen.queryByText('Home Assistant bridge')).not.toBeInTheDocument();
    expect(http.get).not.toHaveBeenCalledWith('/api/ha-bridge');
  });

  it('waits for the snapshot before it shows the bridge card or reads GET /api/ha-bridge', async () => {
    const { http } = fakeHub();
    renderScreen(http, mqttStatusFixture, createRouter(), null, null);

    expect(await screen.findByText('Home Assistant')).toBeVisible();
    expect(screen.queryByText('Home Assistant bridge')).not.toBeInTheDocument();
    expect(http.get).not.toHaveBeenCalledWith('/api/ha-bridge');
  });
});
