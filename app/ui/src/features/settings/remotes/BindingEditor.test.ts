import { cleanup, render, screen } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { beforeEach, describe, expect, it, vi } from 'vitest';
import { setLocale } from '../../../lib/i18n/index.svelte';
import type { Device, RemoteKeyBinding } from '../../../lib/services/types';
import { pickCommand } from '../../../test/pick-command';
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

/** Its sliders can be changed by a step. */
const heating: Device = {
  id: '23',
  name: 'Heating',
  type: 'HomeAssistant',
  commands: [
    { name: 'Brightness', kind: 'slider', by: true, ha: { key: 'brightness' } },
    {
      name: 'Temperature',
      kind: 'slider',
      by: true,
      range: [15, 32],
      step: 0.5,
      unit: '°C',
      ha: { key: 'temperature' },
    },
  ],
};

/** A second device whose first command is a select: a value left over would fit it. */
const hall: Device = {
  id: '22',
  name: 'Hall',
  type: 'HomeAssistant',
  commands: [{ name: 'Scene', kind: 'select', options: ['60', 'Movie'], ha: { key: 'scene' } }],
};

function open(
  binding: RemoteKeyBinding,
  onapply = vi.fn(),
  layerNames: string[] = [],
  devices = [lounge, hall, heating],
  fixedDevice: string | null = null,
) {
  render(BindingEditor, {
    title: 'Up',
    binding,
    screenItem: false,
    scope: fixedDevice === null ? 'activity' : 'device',
    screenless: false,
    devices,
    activities: [],
    layerNames,
    fixedDevice,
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
    await pickCommand(document.body, 'Input');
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
    await pickCommand(document.body, 'Scene', { device: 'Hall' });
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

  it('changes a slider by a step, and says whether a held key goes on', async () => {
    const onapply = open({ action: 'device_cmd', deviceId: '23', command: 'Brightness', value: 1 });
    await userEvent.selectOptions(
      screen.getByRole('combobox', { name: 'What a press does' }),
      'Decrease by',
    );
    await userEvent.type(screen.getByRole('spinbutton', { name: 'Amount (%)' }), '5');
    expect(screen.getByText(/repeats while held/)).toBeInTheDocument();
    await userEvent.click(screen.getByRole('button', { name: 'Save' }));

    expect(onapply).toHaveBeenCalledWith({
      type: 'command',
      action: 'device_cmd',
      deviceId: '23',
      command: 'Brightness',
      by: -5,
    });
  });

  it('keeps a thermostat’s stored step, one for each press', async () => {
    const binding = { action: 'device_cmd', deviceId: '23', command: 'Temperature', by: 0.5 };
    const onapply = open(binding);
    expect(screen.getByRole('spinbutton', { name: 'Amount (°C)' })).toHaveValue(0.5);
    expect(screen.getByText(/does not repeat/)).toBeInTheDocument();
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
    await pickCommand(document.body, 'Input', {
      field: 'Feedback command when turned on (optional)',
    });
    expect(screen.getByRole('combobox', { name: 'Value' })).toHaveValue('');
    await userEvent.click(screen.getByRole('button', { name: 'Save' }));

    expect(onapply).toHaveBeenCalledWith(
      expect.objectContaining({ on: { deviceId: '21', command: 'Input' } }),
    );
  });

  it('starts a new key of a device page on a command that page offers', async () => {
    const lamp: Device = {
      id: '30',
      name: 'Lamp',
      type: 'HomeAssistant',
      commands: [
        { name: 'BrightnessUp', ha: { key: 'bright_up' } },
        { name: 'BrightnessDown', ha: { key: 'bright_down' } },
        { name: 'PowerOn', ha: { key: 'on' } },
        { name: 'Brightness', kind: 'slider', by: true, ha: { key: 'brightness' } },
      ],
    };
    const tv: Device = { id: '31', name: 'TV', type: 'IR', commands: [{ name: 'PowerToggle' }] };
    for (const [devices, page, command] of [
      [[tv, lamp], lamp, 'PowerOn'],
      [[lamp, tv], tv, 'PowerToggle'],
    ] as const) {
      const onapply = open({}, vi.fn(), [], [...devices], page.id);
      await userEvent.selectOptions(
        screen.getByRole('combobox', { name: 'Action type' }),
        'command',
      );
      await userEvent.click(screen.getByRole('button', { name: 'Save' }));
      expect(onapply).toHaveBeenCalledWith(expect.objectContaining({ deviceId: page.id, command }));
      cleanup();
    }
  });
});
