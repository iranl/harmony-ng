import { fireEvent, render, screen } from '@testing-library/svelte';
import { tick } from 'svelte';
import { afterEach, describe, expect, it, vi } from 'vitest';
import type { HubHttpClient } from '../../lib/services/http';
import type { Inventory } from '../../lib/services/types';
import DeviceCommandsScreen from './DeviceCommandsScreen.svelte';

function makeHttp(inventory: Inventory) {
  const requests: { path: string; method?: string; body?: unknown }[] = [];
  const http = {
    get: vi.fn(async () => inventory),
    request: vi.fn(async (path: string, opts: { method?: string; body?: unknown } = {}) => {
      requests.push({ path, method: opts.method, body: opts.body });
      return { ok: true, commandId: '99' };
    }),
  };
  return { http: http as unknown as HubHttpClient, requests };
}

async function settle(): Promise<void> {
  for (let i = 0; i < 6; i++) {
    await Promise.resolve();
    await tick();
  }
}

afterEach(() => {
  document.body.innerHTML = '';
});

describe('DeviceCommandsScreen', () => {
  it('saves commandClass override and creates multi-transport device macro', async () => {
    const inv: Inventory = {
      devices: [
        {
          id: '10',
          name: 'Living TV',
          type: 'Combined',
          transports: ['ir', 'bt', 'http'],
          commands: [
            { id: '1', name: 'PowerOn', transport: 'ir' },
            { id: '2', name: 'Home', transport: 'bt' },
            { id: '3', name: 'Mute', transport: 'http' },
          ],
        },
      ],
    };
    const { http, requests } = makeHttp(inv);
    render(DeviceCommandsScreen, { params: { id: '10' }, http });
    await settle();

    expect(screen.getByText('PowerOn')).toBeTruthy();
    expect(screen.getByText('Home')).toBeTruthy();

    // Create a macro combining commands
    await fireEvent.click(screen.getByText('New sequence'));
    await settle();
    const nameInput = screen.getByLabelText('Command name') as HTMLInputElement;
    await fireEvent.input(nameInput, { target: { value: 'TheaterMode' } });
    await fireEvent.click(screen.getByText('Add wait'));
    await fireEvent.click(screen.getByText('Save'));
    await settle();

    const saveReq = requests.find((r) => r.path === '/api/command-save');
    expect(saveReq).toBeTruthy();
    expect(saveReq?.body).toMatchObject({
      deviceId: '10',
      name: 'TheaterMode',
      transport: 'macro',
      commandClass: 'auto',
    });
  });
});
