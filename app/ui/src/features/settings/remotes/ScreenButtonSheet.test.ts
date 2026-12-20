import { render, screen } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { beforeEach, describe, expect, it, vi } from 'vitest';
import { setLocale } from '../../../lib/i18n/index.svelte';
import type { Device } from '../../../lib/services/types';
import type { Names } from './button-map';
import type { ScreenButton } from './screen-buttons';
import ScreenButtonSheet from './ScreenButtonSheet.svelte';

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

function open(button: ScreenButton, onsave = vi.fn()) {
  render(ScreenButtonSheet, {
    button,
    isNew: false,
    at: { scope: 'activity', activityId: '1' },
    names: { activities: [], devices: [lounge] },
    deviceId: '21',
    error: null,
    onsave,
    onclose: vi.fn(),
  });
  return onsave;
}

describe('ScreenButtonSheet: a Home Assistant value (docs/API.md 12.4)', () => {
  it('drops the value typed for a slider when another command is picked', async () => {
    const onsave = open({ label: 'Dim', deviceId: '21', command: 'Brightness' });
    await userEvent.type(screen.getByRole('spinbutton', { name: 'Value (%)' }), '60');
    await userEvent.selectOptions(screen.getByRole('combobox', { name: 'Command' }), 'Input');
    expect(screen.getByRole('combobox', { name: 'Value' })).toHaveValue('');
    await userEvent.click(screen.getByRole('button', { name: 'Save' }));

    expect(onsave).toHaveBeenCalledWith(expect.not.objectContaining({ value: expect.anything() }));
    expect(onsave).toHaveBeenCalledWith(expect.objectContaining({ command: 'Input' }));
  });

  it('keeps a stored value when only the label changes', async () => {
    const button = { label: 'Dim', deviceId: '21', command: 'Brightness', value: 0.3333 };
    const onsave = open(button);
    expect(screen.getByRole('spinbutton', { name: 'Value (%)' })).toHaveValue(33.3);
    const label = screen.getByRole('textbox', { name: /Label/ });
    await userEvent.clear(label);
    await userEvent.type(label, 'Low');
    await userEvent.click(screen.getByRole('button', { name: 'Save' }));

    expect(onsave).toHaveBeenCalledWith(
      expect.objectContaining({ label: 'Low', command: 'Brightness', value: 0.3333 }),
    );
  });
});

const names: Names = {
  devices: [
    {
      id: '2001',
      name: 'Receiver',
      type: 'IR',
      commands: [{ name: 'VolumeUp' }],
    },
  ],
  activities: [],
};

describe('ScreenButtonSheet', () => {
  it('calls onmultipress when clicking the multi-press button on an existing command', async () => {
    const user = userEvent.setup();
    const onmultipress = vi.fn();
    render(ScreenButtonSheet, {
      props: {
        button: { label: 'Vol +', deviceId: '2001', command: 'VolumeUp' },
        isNew: false,
        at: { scope: 'activity', activityId: '1001' },
        names,
        deviceId: '2001',
        error: null,
        onsave: vi.fn(),
        onclose: vi.fn(),
        onmultipress,
      },
    });

    await user.click(screen.getByRole('button', { name: /Long|Double|Multi/i }));
    expect(onmultipress).toHaveBeenCalledTimes(1);
  });
});
