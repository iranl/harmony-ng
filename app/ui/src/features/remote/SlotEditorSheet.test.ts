import { render, screen } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { beforeEach, describe, expect, it, vi } from 'vitest';
import { setLocale } from '../../lib/i18n/index.svelte';
import type { LayoutButton } from '../../lib/services/remote-layouts';
import type { Device } from '../../lib/services/types';
import SlotEditorSheet from './SlotEditorSheet.svelte';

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

function open(button: LayoutButton, onsave = vi.fn()) {
  render(SlotEditorSheet, {
    button,
    devices: [lounge, hall],
    inventory: [lounge, hall],
    onsave,
    onclose: vi.fn(),
  });
  return onsave;
}

describe('SlotEditorSheet: a Home Assistant value (docs/API.md 12.4)', () => {
  it('drops the value typed for a slider when another command is picked', async () => {
    const onsave = open({ deviceId: '21', command: 'Brightness' });
    await userEvent.type(screen.getByRole('spinbutton', { name: 'Value (%)' }), '60');
    await userEvent.selectOptions(screen.getByRole('combobox', { name: 'Command' }), 'Input');
    expect(screen.getByRole('combobox', { name: 'Value' })).toHaveValue('');
    await userEvent.click(screen.getByRole('button', { name: 'Save' }));

    expect(onsave).toHaveBeenCalledWith(expect.not.objectContaining({ value: expect.anything() }));
    expect(onsave).toHaveBeenCalledWith(expect.objectContaining({ command: 'Input' }));
  });

  it('drops the value typed for a slider when another device is picked', async () => {
    const onsave = open({ deviceId: '21', command: 'Brightness' });
    await userEvent.type(screen.getByRole('spinbutton', { name: 'Value (%)' }), '60');
    await userEvent.selectOptions(screen.getByRole('combobox', { name: 'Target device' }), 'Hall');
    expect(screen.getByRole('combobox', { name: 'Value' })).toHaveValue('');
    await userEvent.click(screen.getByRole('button', { name: 'Save' }));

    expect(onsave).toHaveBeenCalledWith(expect.not.objectContaining({ value: expect.anything() }));
    expect(onsave).toHaveBeenCalledWith(
      expect.objectContaining({ deviceId: '22', command: 'Scene' }),
    );
  });

  it('keeps a stored value when only the label changes', async () => {
    const button = { deviceId: '21', command: 'Brightness', value: 0.3333 };
    const onsave = open(button);
    expect(screen.getByRole('spinbutton', { name: 'Value (%)' })).toHaveValue(33.3);
    await userEvent.type(screen.getByRole('textbox', { name: /Label/ }), 'Dim');
    await userEvent.click(screen.getByRole('button', { name: 'Save' }));

    expect(onsave).toHaveBeenCalledWith(
      expect.objectContaining({ label: 'Dim', command: 'Brightness', value: 0.3333 }),
    );
  });
});
