import { render, screen, waitFor } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { afterEach, describe, expect, it, vi } from 'vitest';
import { appSnackbar } from '../../../lib/components/snackbar.svelte.js';
import { HubError } from '../../../lib/services/http';
import type { MqttStatusEvent, MqttStatusResponse } from '../../../lib/services/types';
import { routerContext } from '../../../lib/router/context';
import { createRouter } from '../../../lib/router/router.svelte';
import { mqttStatusFixture, mqttStatusResponseFixture } from '../../../test/fixtures/mqttStatus';
import { hubSettingsFixture } from '../../../test/fixtures/settings';
import { holdNextCall, mockHubHttp } from '../../../test/mock-hub-http';
import IntegrationsScreen from './IntegrationsScreen.svelte';

/** A Hub that stores the MQTT settings it is sent, as `POST /api/mqtt-save` does. */
function fakeHub() {
  const stored = structuredClone(mqttStatusResponseFixture) as MqttStatusResponse;
  const settings = { ...hubSettingsFixture };
  const http = mockHubHttp(
    async (path: string): Promise<unknown> => {
      if (path === '/api/mqtt-status') return structuredClone(stored);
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
) {
  const hub = $state({ mqttStatus, sendCommand: vi.fn() });
  const props = {
    http,
    hub,
    inventory: { devices: [], error: null, follow: vi.fn(), load: vi.fn() },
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
    expect(screen.getByText('Connected')).toBeVisible();
    expect(save()).toBeDisabled();

    hub.mqttStatus = { ...mqttStatusFixture, connected: false };
    expect(await screen.findByText('Not connected')).toBeVisible();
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
    const { http } = fakeHub();
    renderScreen(http);
    expect(await screen.findByText('harmony/hub/send_command')).toBeInTheDocument();
    expect(screen.getByLabelText('Send command script (scripts.yaml)')).toHaveTextContent(
      'topic: "harmony/hub/send_command"',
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
    expect(await screen.findByText('Not connected')).toBeVisible();
    expect(screen.getByRole('button', { name: 'Publish' })).toBeDisabled();
  });

  it('offers to publish the entities from the stored settings until the Hub pushes its state', async () => {
    const { http } = fakeHub();
    renderScreen(http, null);
    expect(await screen.findByText('Connected')).toBeVisible();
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
});
