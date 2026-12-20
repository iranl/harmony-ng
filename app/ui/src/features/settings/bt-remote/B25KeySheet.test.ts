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

function open(binding: BtKeyBinding, onapply = vi.fn()) {
  render(B25KeySheet, {
    keyName: 'Up',
    contextName: 'Watch TV',
    binding,
    devices: [lounge],
    activities: [],
    onapply,
    onclose: vi.fn(),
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
});
