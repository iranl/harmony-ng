import { render, screen } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { beforeEach, describe, expect, it, vi } from 'vitest';
import { setLocale } from '../../../lib/i18n/index.svelte';
import type { Device } from '../../../lib/services/types';
import { pickCommand } from '../../../test/pick-command';
import type { Names } from './button-map';
import type { ScreenButton, ScreenButtonsAt } from './screen-buttons';
import ScreenButtonSheet from './ScreenButtonSheet.svelte';

beforeEach(() => setLocale('en'));

const lounge: Device = {
  id: '21',
  name: 'Lounge',
  type: 'HomeAssistant',
  commands: [
    { name: 'Brightness', kind: 'slider', ha: { key: 'brightness' } },
    { name: 'Input', kind: 'select', options: ['TV', 'HDMI 2'], ha: { key: 'input' } },
    { name: 'PowerToggle', label: 'Toggle', kind: 'switch', ha: { key: 'toggle' } },
  ],
};

/** A second device whose first command is a select: a value left over would fit it. */
const hall: Device = {
  id: '22',
  name: 'Hall',
  type: 'HomeAssistant',
  commands: [{ name: 'Scene', kind: 'select', options: ['60', 'Movie'], ha: { key: 'scene' } }],
};

function open(button: ScreenButton, onsave = vi.fn(), devices = [lounge, hall]) {
  render(ScreenButtonSheet, {
    button,
    isNew: false,
    at: { scope: 'activity', activityId: '1' },
    names: { activities: [], devices },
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
    await pickCommand(document.body, 'Input');
    expect(screen.getByRole('combobox', { name: 'Value' })).toHaveValue('');
    await userEvent.click(screen.getByRole('button', { name: 'Save' }));

    expect(onsave).toHaveBeenCalledWith(expect.not.objectContaining({ value: expect.anything() }));
    expect(onsave).toHaveBeenCalledWith(expect.objectContaining({ command: 'Input' }));
  });

  it('drops the value typed for a slider when another device is picked', async () => {
    const onsave = open({ label: 'Dim', deviceId: '21', command: 'Brightness' });
    await userEvent.type(screen.getByRole('spinbutton', { name: 'Value (%)' }), '60');
    await pickCommand(document.body, 'Scene', { device: 'Hall' });
    expect(screen.getByRole('combobox', { name: 'Value' })).toHaveValue('');
    await userEvent.click(screen.getByRole('button', { name: 'Save' }));

    expect(onsave).toHaveBeenCalledWith(expect.not.objectContaining({ value: expect.anything() }));
    expect(onsave).toHaveBeenCalledWith(
      expect.objectContaining({ deviceId: '22', command: 'Scene' }),
    );
  });

  it('offers a Home Assistant command’s label as the name of its button', async () => {
    const onsave = open({ label: '', deviceId: '21', command: 'PowerToggle' });
    expect(screen.getByRole('textbox', { name: /Label/ })).toHaveAttribute('placeholder', 'Toggle');
    await userEvent.click(screen.getByRole('button', { name: 'Save' }));

    expect(onsave).toHaveBeenCalledWith(
      expect.objectContaining({ label: 'Toggle', command: 'PowerToggle' }),
    );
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

describe('ScreenButtonSheet: command icons and device pages (#741)', () => {
  const tv: Device = {
    id: '2002',
    name: 'TV',
    type: 'IR',
    commands: [{ name: 'PowerOff', icon: 'power' }, { name: 'Mute' }],
  };
  const iconNames: Names = { devices: [tv], activities: [] };

  function openOn(at: ScreenButtonsAt, remoteDeviceIcons: boolean, onsave = vi.fn()) {
    render(ScreenButtonSheet, {
      button: { label: 'Off', deviceId: '2002', command: 'PowerOff' },
      isNew: false,
      at,
      names: iconNames,
      deviceId: '2002',
      error: null,
      onsave,
      onclose: vi.fn(),
      remoteDeviceIcons,
    });
    return onsave;
  }

  it('says what a remote without device_icons leaves out on a device page', () => {
    openOn({ scope: 'device', deviceId: '2002' }, false);
    expect(screen.getByText(/need a remote update/)).toBeInTheDocument();
  });

  it('shows no update note for a remote that reports device_icons', () => {
    openOn({ scope: 'device', deviceId: '2002' }, true);
    expect(screen.queryByText(/need a remote update/)).toBeNull();
  });

  it('offers Icon only on an activity button with its command’s icon', async () => {
    const onsave = openOn({ scope: 'activity', activityId: '1001' }, false);
    expect(screen.queryByText(/need a remote update/)).toBeNull();
    expect(screen.getByText(/Uses the command’s icon/)).toBeInTheDocument();
    await userEvent.click(screen.getByRole('switch', { name: 'Icon only' }));
    await userEvent.click(screen.getByRole('button', { name: 'Save' }));
    expect(onsave).toHaveBeenCalledWith(expect.objectContaining({ iconOnly: true }));
  });

  it.each([
    [{ range: [15, 32] as [number, number], step: 0.5, unit: '°C' }, /once per press/],
    [{}, /repeats while held/],
  ])('says whether a button with a step goes on while held: %j', (offer, text) => {
    const heater: Device = {
      id: '21',
      name: 'Heater',
      type: 'HomeAssistant',
      commands: [{ name: 'Level', kind: 'slider', by: true, ha: { key: 'level' }, ...offer }],
    };
    const button = { type: 'command', label: 'Up', deviceId: '21', command: 'Level', by: 1 };
    open(button, vi.fn(), [heater]);
    expect(screen.getByText(text)).toBeInTheDocument();
  });

  // A device page's button may name no device: it is the page's.
  it.each<[string, ScreenButtonsAt, ScreenButton]>([
    ['an activity', { scope: 'activity', activityId: '1' }, { deviceId: '21' }],
    ['a device page', { scope: 'device', deviceId: '21' }, {}],
  ])('has nothing against the stored step of %s, above the present range', async (_, at, own) => {
    const heater: Device = {
      id: '21',
      name: 'Heater',
      type: 'HomeAssistant',
      commands: [
        {
          name: 'Level',
          kind: 'slider',
          by: true,
          range: [15, 25],
          step: 0.5,
          ha: { key: 'level' },
        },
      ],
    };
    render(ScreenButtonSheet, {
      button: { type: 'command', label: 'Up', command: 'Level', by: 12, ...own },
      isNew: false,
      at,
      names: { activities: [], devices: [heater] },
      deviceId: '21',
      error: null,
      onsave: vi.fn(),
      onclose: vi.fn(),
    });
    const field = screen.getByRole('spinbutton');
    expect(field).toHaveValue(12);
    expect(screen.queryByText(/saved without a value/)).toBeNull();
    await userEvent.clear(field);
    await userEvent.type(field, '13');
    expect(screen.getByText(/saved without a value/)).toBeInTheDocument();
  });
});
