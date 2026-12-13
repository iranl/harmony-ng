import { fireEvent, render, screen } from '@testing-library/svelte';
import { tick } from 'svelte';
import { afterEach, describe, expect, it, vi } from 'vitest';
import type { HubHttpClient } from '../../lib/services/http';
import RemoteSettingsScreen from './RemoteSettingsScreen.svelte';

function makeHttp() {
  const requests: { path: string; method?: string; body?: unknown }[] = [];
  const http = {
    get: vi.fn(async (path: string) => {
      if (path === '/api/inventory') {
        return {
          devices: [
            {
              id: '1',
              name: 'TV',
              commands: [
                { id: '1', name: 'Mute' },
                { id: '2', name: 'PowerOff' },
              ],
            },
          ],
        };
      }
      if (path === '/api/activities') {
        return {
          activities: [
            {
              id: '100',
              name: 'Watch TV',
              order: 1,
              deviceIds: ['1'],
              startSequence: [],
              stopSequence: [],
            },
          ],
        };
      }
      if (path.startsWith('/api/rf/remote-config')) {
        return { keyAckEnabled: false, longPressMs: 500, doublePressMs: 280 };
      }
      if (path.startsWith('/api/rf-mapping')) {
        return {
          activities: {
            '100': {
              VolumeMute: {
                type: 'command',
                action: 'device_cmd',
                deviceId: '1',
                command: 'Mute',
                longPress: { action: 'activity_stop', type: 'activity_stop' },
              },
            },
          },
          devices: {},
          layers: { gaming: {} },
        };
      }
      return {};
    }),
    request: vi.fn(async (path: string, opts: { method?: string; body?: unknown } = {}) => {
      requests.push({ path, method: opts.method, body: opts.body });
      return { ok: true };
    }),
  };
  return { http: http as unknown as HubHttpClient, requests };
}

async function settle(): Promise<void> {
  for (let i = 0; i < 8; i++) {
    await Promise.resolve();
    await tick();
  }
}

afterEach(() => {
  document.body.innerHTML = '';
});

describe('RemoteSettingsScreen', () => {
  it('saves RF key ACK and long/double press settings and creates key layers', async () => {
    const { http, requests } = makeHttp();
    render(RemoteSettingsScreen, { params: { slot: '1' }, http });
    await settle();

    const ackSwitch = screen.getByRole('switch', { name: 'Key delivery ACK & retry' });
    await fireEvent.click(ackSwitch);
    await fireEvent.click(screen.getByText('Save settings'));
    await settle();

    const cfgSave = requests.find((r) => r.path === '/api/rf/remote-config?slot=1');
    expect(cfgSave?.body).toMatchObject({
      keyAckEnabled: true,
      longPressMs: 500,
      doublePressMs: 280,
    });

    await fireEvent.click(screen.getByRole('tab', { name: 'Key layer' }));
    await settle();
    const layerInput = screen.getByLabelText('New layer') as HTMLInputElement;
    await fireEvent.input(layerInput, { target: { value: 'kodi' } });
    await fireEvent.click(screen.getByText('Create'));
    await fireEvent.click(screen.getByText('Save map to Hub'));
    await settle();

    const mapSave = requests.find((r) => r.path === '/api/rf-mapping?slot=1');
    expect(mapSave?.body).toMatchObject({ layers: { kodi: {}, gaming: {} } });
  });
});
