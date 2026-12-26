import { render, screen } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { beforeEach, describe, expect, it, vi } from 'vitest';
import { setLocale } from '../../../lib/i18n/index.svelte';
import type { BtKeyBinding, Device } from '../../../lib/services/types';
import B25KeySheet from './B25KeySheet.svelte';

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

const lamp: Device = {
  id: '22',
  name: 'Lamp',
  type: 'HomeAssistant',
  commands: [
    { name: 'BrightnessUp', kind: 'button', ha: { key: 'bright_up' } },
    { name: 'Brightness', kind: 'slider', by: true, ha: { key: 'brightness' } },
  ],
};

function open(binding: BtKeyBinding, onapply = vi.fn()) {
  // context is also a Svelte option: the props go under `props`.
  render(B25KeySheet, {
    props: {
      keyName: 'Up',
      context: 'Watch TV',
      inLayer: false,
      layerNames: [],
      binding,
      devices: [lounge, lamp],
      activities: [],
      onapply,
      onclose: vi.fn(),
    },
  });
  return onapply;
}

describe('B25KeySheet: a Home Assistant value (docs/API.md 12.4)', () => {
  it('drops the value typed for a slider when another command is picked', async () => {
    const onapply = open({ action: 'device_cmd', deviceId: '21', command: 'Brightness' });
    await userEvent.type(screen.getByRole('spinbutton', { name: 'Value (%)' }), '60');
    await userEvent.selectOptions(screen.getByRole('combobox', { name: 'Command' }), 'Input');
    expect(screen.getByRole('combobox', { name: 'Value' })).toHaveValue('');
    await userEvent.click(screen.getByRole('button', { name: 'Apply' }));

    expect(onapply).toHaveBeenCalledWith({
      action: 'device_cmd',
      deviceId: '21',
      command: 'Input',
    });
  });

  it('keeps a stored value when the key is applied unchanged', async () => {
    const binding = { action: 'device_cmd', deviceId: '21', command: 'Brightness', value: 0.3333 };
    const onapply = open(binding);
    expect(screen.getByRole('spinbutton', { name: 'Value (%)' })).toHaveValue(33.3);
    await userEvent.click(screen.getByRole('button', { name: 'Apply' }));

    expect(onapply).toHaveBeenCalledWith(binding);
  });

  it('keeps a stored step, and offers no button that the slider replaces', async () => {
    const binding = { action: 'device_cmd', deviceId: '22', command: 'Brightness', by: -5 };
    const onapply = open(binding);
    expect(screen.getByRole('spinbutton', { name: 'Amount (%)' })).toHaveValue(5);
    expect(screen.queryByRole('option', { name: 'BrightnessUp' })).toBeNull();
    await userEvent.click(screen.getByRole('button', { name: 'Apply' }));

    expect(onapply).toHaveBeenCalledWith(binding);
  });

  it('still offers the button a slider replaces to the key that has it', async () => {
    const binding = { action: 'device_cmd', deviceId: '22', command: 'BrightnessUp' };
    const onapply = open(binding);
    expect(screen.getByRole('combobox', { name: 'Command' })).toHaveDisplayValue('BrightnessUp');
    await userEvent.click(screen.getByRole('button', { name: 'Apply' }));

    expect(onapply).toHaveBeenCalledWith(binding);
  });

  it('applies a percentage out of range without a value, as the other editors save it', async () => {
    const onapply = open({ action: 'device_cmd', deviceId: '21', command: 'Brightness' });
    await userEvent.type(screen.getByRole('spinbutton', { name: 'Value (%)' }), '140');
    await userEvent.click(screen.getByRole('button', { name: 'Apply' }));

    expect(onapply).toHaveBeenCalledWith({
      action: 'device_cmd',
      deviceId: '21',
      command: 'Brightness',
    });
  });

  it('shows and keeps the value a layer toggle sends as the layer turns on', async () => {
    const binding = {
      action: 'layer_toggle',
      on: { deviceId: '21', command: 'Brightness', value: 0.4 },
    };
    const onapply = open(binding);
    expect(screen.getByRole('spinbutton', { name: 'Value (%)' })).toHaveValue(40);
    await userEvent.clear(screen.getByRole('spinbutton', { name: 'Value (%)' }));
    await userEvent.type(screen.getByRole('spinbutton', { name: 'Value (%)' }), '75');
    await userEvent.click(screen.getByRole('button', { name: 'Apply' }));

    expect(onapply).toHaveBeenCalledWith({
      action: 'layer_toggle',
      on: { deviceId: '21', command: 'Brightness', value: 0.75 },
    });
  });
});
