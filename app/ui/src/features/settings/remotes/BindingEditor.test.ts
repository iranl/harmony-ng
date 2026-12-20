import { render, screen } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { beforeEach, describe, expect, it, vi } from 'vitest';
import { setLocale } from '../../../lib/i18n/index.svelte';
import type { Device, RemoteKeyBinding } from '../../../lib/services/types';
import BindingEditor from './BindingEditor.svelte';

beforeEach(() => setLocale('en'));

const lounge: Device = {
  id: '21',
  name: 'Lounge',
  type: 'HomeAssistant',
  commands: [
    { name: 'Brightness', kind: 'slider', ha: { key: 'brightness' } },
    { name: 'Input', kind: 'select', options: ['TV', 'HDMI 2'], ha: { key: 'input' } },
  ],
};

/** A second device whose first command is a select: a value left over would fit it. */
const hall: Device = {
  id: '22',
  name: 'Hall',
  type: 'HomeAssistant',
  commands: [{ name: 'Scene', kind: 'select', options: ['60', 'Movie'], ha: { key: 'scene' } }],
};

function open(binding: RemoteKeyBinding, onapply = vi.fn(), layerNames: string[] = []) {
  render(BindingEditor, {
    title: 'Up',
    binding,
    screenItem: false,
    scope: 'activity',
    screenless: false,
    devices: [lounge, hall],
    activities: [],
    layerNames,
    fixedDevice: null,
    inherited: null,
    none: null,
    clearLabel: null,
    onapply,
    onclose: vi.fn(),
  });
  return onapply;
}

describe('BindingEditor: a Home Assistant value (docs/API.md 12.4)', () => {
  it('drops the value typed for a slider when another command is picked', async () => {
    const onapply = open({ action: 'device_cmd', deviceId: '21', command: 'Brightness' });
    await userEvent.type(screen.getByRole('spinbutton', { name: 'Value (%)' }), '60');
    await userEvent.selectOptions(screen.getByRole('combobox', { name: 'Command' }), 'Input');
    expect(screen.getByRole('combobox', { name: 'Value' })).toHaveValue('');
    await userEvent.click(screen.getByRole('button', { name: 'Save' }));

    expect(onapply).toHaveBeenCalledWith({
      type: 'command',
      action: 'device_cmd',
      deviceId: '21',
      command: 'Input',
    });
  });

  it('drops the value typed for a slider when another device is picked', async () => {
    const onapply = open({ action: 'device_cmd', deviceId: '21', command: 'Brightness' });
    await userEvent.type(screen.getByRole('spinbutton', { name: 'Value (%)' }), '60');
    await userEvent.selectOptions(screen.getByRole('combobox', { name: 'Target device' }), 'Hall');
    expect(screen.getByRole('combobox', { name: 'Value' })).toHaveValue('');
    await userEvent.click(screen.getByRole('button', { name: 'Save' }));

    expect(onapply).toHaveBeenCalledWith({
      type: 'command',
      action: 'device_cmd',
      deviceId: '22',
      command: 'Scene',
    });
  });

  it('keeps a stored value when only something else changes', async () => {
    const binding = { action: 'device_cmd', deviceId: '21', command: 'Brightness', value: 0.3333 };
    const onapply = open(binding);
    expect(screen.getByRole('spinbutton', { name: 'Value (%)' })).toHaveValue(33.3);
    await userEvent.click(screen.getByRole('switch', { name: /second press/ }));
    await userEvent.click(screen.getByRole('button', { name: 'Save' }));

    expect(onapply).toHaveBeenCalledWith({ ...binding, confirm: true });
  });

  it('drops the value typed for a layer’s command when another command is picked', async () => {
    const binding = {
      type: 'layer_toggle',
      layer: 'Lights',
      on: { deviceId: '21', command: 'Brightness' },
    } as RemoteKeyBinding;
    const onapply = open(binding, vi.fn(), ['Lights']);
    await userEvent.type(screen.getByRole('spinbutton', { name: 'Value (%)' }), '60');
    await userEvent.selectOptions(screen.getByRole('combobox', { name: 'Command' }), 'Input');
    expect(screen.getByRole('combobox', { name: 'Value' })).toHaveValue('');
    await userEvent.click(screen.getByRole('button', { name: 'Save' }));

    expect(onapply).toHaveBeenCalledWith(
      expect.objectContaining({ on: { deviceId: '21', command: 'Input' } }),
    );
  });
});
