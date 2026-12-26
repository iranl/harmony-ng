import { render, screen, within } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { beforeEach, describe, expect, it, vi } from 'vitest';
import { setLocale } from '../../lib/i18n/index.svelte';
import type { Device } from '../../lib/services/types';
import CommandField from './CommandField.svelte';
import CommandPicker from './CommandPicker.svelte';

beforeEach(() => setLocale('en'));

const many = Array.from({ length: 600 }, (_, index) => ({ name: `Button${index}` }));
const tv: Device = {
  id: '1',
  name: 'Living Room TV',
  type: 'IR',
  commands: [
    { name: 'Mute' },
    { name: 'Netflix' },
    { name: 'Movie night', transport: 'macro', macroSteps: [{ command: 'Mute' }] },
  ] as Device['commands'],
};
const amp: Device = {
  id: '2',
  name: 'Amplifier',
  type: 'Combined',
  commands: [
    { name: 'Mute' },
    { name: 'PowerOn', transport: 'bt' },
    { name: 'PowerOn', transport: 'ir' },
  ],
};
const box: Device = { id: '3', name: 'Récepteur', type: 'IR', commands: many };
const blank: Device = { id: '4', name: 'Lamp', type: 'IR', commands: [] };
const lounge: Device = {
  id: '5',
  name: 'Lounge',
  type: 'HomeAssistant',
  commands: [{ name: 'light_5', label: 'Reading light', ha: { key: 'light' } }],
} as Device;
const devices = [tv, amp, box, blank, lounge];

function open(props: Partial<Parameters<typeof CommandPicker>[1]> = {}) {
  const onpick = vi.fn();
  render(CommandPicker, { devices, current: { deviceId: '2', slot: 0 }, onpick, ...props });
  return onpick;
}

const search = () => screen.getByRole('combobox', { name: 'Search commands' });
const options = () =>
  screen.queryAllByRole('option').map((each) => each.textContent?.replace(/\s+/g, ' ').trim());
const active = () =>
  document.getElementById(search().getAttribute('aria-activedescendant') ?? '')?.textContent;

describe('CommandPicker', () => {
  it('opens on the current command’s device, with a check on that command', () => {
    open();
    expect(screen.getByRole('button', { name: 'Amplifier', pressed: true })).toBeInTheDocument();
    expect(options()).toEqual(['Mute', 'PowerOn Bluetooth', 'PowerOn IR']);
    expect(screen.getByRole('option', { selected: true })).toHaveTextContent('Mute');
  });

  it('lists another device’s commands, sequences included, and picks by place', async () => {
    const onpick = open();
    await userEvent.click(screen.getByRole('option', { name: 'PowerOn IR' }));
    expect(onpick).toHaveBeenLastCalledWith(expect.objectContaining({ device: amp, slot: 2 }));

    await userEvent.click(screen.getByRole('button', { name: 'Living Room TV' }));
    expect(screen.queryByRole('option', { selected: true })).toBeNull();
    await userEvent.click(screen.getByRole('option', { name: /^Movie night 1 step/ }));
    expect(onpick).toHaveBeenLastCalledWith(expect.objectContaining({ device: tv, slot: 2 }));
  });

  it('searches every device, the chosen one first, by command, device or label', async () => {
    open();
    await userEvent.type(search(), 'mute');
    expect(options()).toEqual(['Mute Amplifier', expect.stringMatching(/^Mute Living Room TV/)]);
    await userEvent.clear(search());
    await userEvent.type(search(), 'tv mute');
    expect(options()).toEqual(['Mute Living Room TV']);
    await userEvent.clear(search());
    await userEvent.type(search(), 'recepteur button599');
    expect(options()).toEqual(['Button599 Récepteur']);
    await userEvent.clear(search());
    await userEvent.type(search(), 'reading');
    expect(options()).toEqual(['Reading light Lounge']);
    await userEvent.type(search(), 'zzz');
    expect(screen.getByText('No command matches "readingzzz".')).toBeInTheDocument();
    expect(screen.getByRole('status')).toHaveTextContent('0 commands');
  });

  it('works with the keyboard alone, from the current command', async () => {
    const onpick = open({ current: { deviceId: '2', slot: 1 } });
    await userEvent.click(search());
    expect(active()).toContain('Bluetooth');
    await userEvent.keyboard('{ArrowDown}{ArrowDown}');
    expect(active()).toContain('IR');
    await userEvent.keyboard('{PageUp}');
    expect(active()).toContain('Mute');
    await userEvent.keyboard('netf{Enter}');
    expect(onpick).toHaveBeenCalledWith(expect.objectContaining({ device: tv, slot: 1 }));
  });

  it('picks nothing on Enter when nothing matches', async () => {
    const onpick = open();
    await userEvent.type(search(), 'zzz{ArrowDown}{Enter}');
    expect(onpick).not.toHaveBeenCalled();
  });

  it('draws a long list in parts, down to the current command and as the keys go on', async () => {
    open({ current: { deviceId: '3', slot: 0 } });
    expect(options()).toHaveLength(60);
    await userEvent.click(search());
    await userEvent.keyboard('{PageDown>9/}');
    expect(active()).toContain('Button72');
    expect(options().length).toBeGreaterThan(73);
    expect(options().length).toBeLessThan(200);
  });

  it('draws a current command that is far down the list', () => {
    open({ current: { deviceId: '3', slot: 500 } });
    expect(screen.getByRole('option', { selected: true })).toHaveTextContent('Button500');
  });

  it('says when a device has no commands', async () => {
    open();
    await userEvent.click(screen.getByRole('button', { name: 'Lamp' }));
    expect(screen.getByText('This device has no commands yet.')).toBeInTheDocument();
    expect(screen.queryByRole('listbox')).toBeNull();
  });

  it('leaves the chips out for a single device', () => {
    open({ devices: [amp] });
    expect(screen.queryByRole('group')).toBeNull();
  });
});

describe('CommandField', () => {
  function field(props: Partial<Parameters<typeof CommandField>[1]> = {}) {
    const onpick = vi.fn();
    render(CommandField, { devices, current: { deviceId: '2', slot: 2 }, onpick, ...props });
    return onpick;
  }
  const trigger = () => screen.getByRole('button', { name: /^Command / });

  it('names the current command, opens the picker and gives the focus back', async () => {
    const onpick = field();
    expect(trigger()).toHaveAccessibleName('Command Amplifier › PowerOn IR');
    await userEvent.click(trigger());
    const sheet = screen.getByRole('dialog', { name: 'Choose a command' });
    await userEvent.click(within(sheet).getByRole('option', { name: 'Mute' }));
    expect(onpick).toHaveBeenCalledWith(expect.objectContaining({ device: amp, slot: 0 }));
    expect(screen.queryByRole('dialog')).toBeNull();
    expect(trigger()).toHaveFocus();
  });

  it('changes nothing when the current command is picked again', async () => {
    const onpick = field();
    await userEvent.click(trigger());
    await userEvent.click(screen.getByRole('option', { selected: true }));
    expect(onpick).not.toHaveBeenCalled();
    expect(screen.queryByRole('dialog')).toBeNull();
  });

  it('offers doing nothing where the form allows it', async () => {
    const onnone = vi.fn();
    field({ onnone });
    await userEvent.click(trigger());
    await userEvent.click(screen.getByRole('option', { name: 'Unmapped (do nothing)' }));
    expect(onnone).toHaveBeenCalledOnce();
  });

  it('asks for a command when the stored one is gone', () => {
    field({ current: { deviceId: '9', slot: -1 } });
    expect(trigger()).toHaveAccessibleName('Command Choose a command');
  });
});

describe('the buttons a slider replaces', () => {
  const lamp = {
    id: '6',
    name: 'Lamp',
    type: 'HomeAssistant',
    commands: [
      { name: 'BrightnessUp', kind: 'button', ha: { key: 'bright_up' } },
      { name: 'BrightnessDown', kind: 'button', ha: { key: 'bright_down' } },
      { name: 'Brightness', kind: 'slider', by: true, ha: { key: 'brightness' } },
    ],
  } as Device;

  it('are left out, also of a search', async () => {
    open({ devices: [lamp], current: { deviceId: '6', slot: 2 } });
    expect(options()).toHaveLength(1);
    await userEvent.type(search(), 'bright');
    expect(options()).toHaveLength(1);
  });

  it('stay for a key that has one', () => {
    open({ devices: [lamp], current: { deviceId: '6', slot: 0 } });
    expect(options()).toHaveLength(2);
    expect(screen.getByRole('option', { selected: true })).toHaveTextContent('BrightnessUp');
  });
});
