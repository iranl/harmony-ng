import { render, screen } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { describe, expect, it, vi } from 'vitest';
import { HubError, type HubHttpClient } from '../../lib/services/http';
import type { Device, DeviceCommand } from '../../lib/services/types';
import CommandBehaviourSheet from './CommandBehaviourSheet.svelte';

const home: DeviceCommand = { id: '2', name: 'Home', transport: 'bt', commandClass: 'fire_once' };
const livingTv: Device = {
  id: '10',
  name: 'Living TV',
  type: 'Combined',
  transports: ['ir', 'bt'],
  commands: [{ id: '1', name: 'PowerOn', transport: 'ir' }, home],
};

function renderSheet(command: DeviceCommand | null = home) {
  const post = vi.fn(async (): Promise<unknown> => ({ ok: true }));
  const props = {
    device: livingTv,
    command,
    onclose: vi.fn(),
    http: { post } as unknown as Pick<HubHttpClient, 'post'>,
    inventory: { load: vi.fn(async () => {}) },
    snackbar: { show: vi.fn(() => 1) },
  };
  render(CommandBehaviourSheet, props);
  return { post, ...props };
}

describe('CommandBehaviourSheet', () => {
  it('opens on the command hold behaviour and saves another', async () => {
    const { post, onclose, snackbar, inventory } = renderSheet();
    expect(screen.getByRole('dialog', { name: 'Edit hold behavior: Home' })).toBeTruthy();
    expect(screen.getByRole('radio', { name: /Fire once/ })).toBeChecked();

    await userEvent.click(screen.getByRole('radio', { name: /Repeatable/ }));
    await userEvent.click(screen.getByRole('button', { name: 'Save' }));

    expect(post).toHaveBeenCalledWith('/api/command-save', {
      deviceId: '10',
      name: 'Home',
      commandId: '2',
      transport: 'bt',
      commandClass: 'repeatable',
    });
    expect(onclose).toHaveBeenCalled();
    expect(snackbar.show).toHaveBeenCalledWith('Command saved.');
    expect(inventory.load).toHaveBeenCalled();
  });

  it('is closed without a command', () => {
    renderSheet(null);

    expect(screen.queryByRole('dialog')).toBeNull();
  });

  it('stays open and says why the Hub refused the save', async () => {
    const { post, onclose } = renderSheet();
    post.mockRejectedValueOnce(new HubError('http', 'devices.json is full', { status: 413 }));

    await userEvent.click(screen.getByRole('button', { name: 'Save' }));

    expect(await screen.findByText('devices.json is full')).toBeTruthy();
    expect(onclose).not.toHaveBeenCalled();
  });
});
