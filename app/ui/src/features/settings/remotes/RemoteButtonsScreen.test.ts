import { fireEvent, render, screen } from '@testing-library/svelte';
import { tick } from 'svelte';
import { afterEach, describe, expect, it, vi } from 'vitest';
import type { HubHttpClient } from '../../../lib/services/http';
import RemoteButtonsScreen from './RemoteButtonsScreen.svelte';

function makeHttp() {
  const requests: { path: string; body?: unknown }[] = [];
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
    post: vi.fn(async (path: string, body?: unknown) => {
      requests.push({ path, body });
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

describe('RemoteButtonsScreen', () => {
  it('creates key layers and saves the map', async () => {
    const { http, requests } = makeHttp();
    render(RemoteButtonsScreen, { params: { slot: '1' }, http });
    await settle();

    await fireEvent.click(screen.getByRole('tab', { name: 'Key layer' }));
    await settle();
    const layerInput = screen.getByLabelText('New layer') as HTMLInputElement;
    await fireEvent.input(layerInput, { target: { value: 'kodi' } });
    await fireEvent.click(screen.getByText('Create'));
    await fireEvent.click(screen.getByText('Save map to Hub'));
    await settle();

    // POST /api/rf-mapping-save stores a slot's map (docs/API.md 7.6).
    expect(requests).toEqual([
      {
        path: '/api/rf-mapping-save?slot=1',
        body: expect.objectContaining({ layers: { kodi: {}, gaming: {} } }),
      },
    ]);
  });

  it('refuses a layer name the Hub does not take', async () => {
    const { http, requests } = makeHttp();
    render(RemoteButtonsScreen, { params: { slot: '1' }, http });
    await settle();

    await fireEvent.click(screen.getByRole('tab', { name: 'Key layer' }));
    await settle();
    await fireEvent.input(screen.getByLabelText('New layer'), { target: { value: '42' } });
    await fireEvent.click(screen.getByText('Create'));
    await settle();

    // The banner fills its live region two frames later, to be announced.
    expect(await screen.findByText(/A layer name is 1 to 23 letters/)).toBeTruthy();
    expect((screen.getByLabelText('New layer') as HTMLInputElement).value).toBe('42');
    expect(requests).toEqual([]);
  });

  it('binds the long press of a key in an activity and saves it with its press', async () => {
    const { http, requests } = makeHttp();
    render(RemoteButtonsScreen, { params: { slot: '1' }, http });
    await settle();

    const activity = screen.getByLabelText('Activity') as HTMLSelectElement;
    await fireEvent.change(activity, { target: { value: '100' } });
    await settle();
    expect(screen.getByText('Mute · Long press: Stop activity (Power off)')).toBeTruthy();

    await fireEvent.click(screen.getByRole('button', { name: /VolumeMute/ }));
    await settle();
    await fireEvent.click(screen.getByRole('tab', { name: 'Long press' }));
    await fireEvent.change(screen.getByLabelText('Action type'), { target: { value: 'command' } });
    await settle();
    await fireEvent.change(screen.getByLabelText('Command'), { target: { value: 'PowerOff' } });
    await fireEvent.click(screen.getByRole('button', { name: 'Save' }));
    await settle();
    expect(screen.getByText('Mute · Long press: PowerOff')).toBeTruthy();

    await fireEvent.click(screen.getByText('Save map to Hub'));
    await settle();
    expect(requests[0]?.body).toMatchObject({
      activities: {
        '100': {
          VolumeMute: {
            command: 'Mute',
            longPress: { action: 'device_cmd', deviceId: '1', command: 'PowerOff', commandId: '2' },
          },
        },
      },
    });
  });

  it('reads and saves the Bluetooth remote map at its own routes', async () => {
    const { http, requests } = makeHttp();
    render(RemoteButtonsScreen, { params: { slot: 'b25' }, http });
    await settle();

    expect(http.get).toHaveBeenCalledWith('/api/remote-mapping');
    expect(screen.getByRole('tab', { name: 'Key layer' })).toBeDisabled();
    expect(screen.queryByText('Push to remote')).toBeNull();
    await fireEvent.click(screen.getByText('Save map to Hub'));
    await settle();
    expect(requests.map((r) => r.path)).toEqual(['/api/remote-mapping-save']);
  });
});
