import { render, screen } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { beforeEach, describe, expect, it, vi } from 'vitest';
import { setLocale } from '../../lib/i18n/index.svelte';
import type { ActivityStep, Device } from '../../lib/services/types';
import StepRow from '../activities/editor/StepRow.svelte';
import HaValueField from './HaValueField.svelte';
import type { HaValueSpec } from './ha-value';

beforeEach(() => setLocale('en'));

const slider: HaValueSpec = { kind: 'slider' };
const select: HaValueSpec = { kind: 'select', options: ['TV', 'HDMI 2'] };

describe('HaValueField', () => {
  it('shows nothing for a command that takes no value', () => {
    const { container } = render(HaValueField, { spec: null, value: '' });
    expect(container.querySelector('input, select')).toBeNull();
  });

  it('takes a slider’s percentage, and says when it would not be sent', async () => {
    const onchange = vi.fn();
    render(HaValueField, { spec: slider, value: '', onchange });
    const field = screen.getByRole('spinbutton', { name: 'Value (%)' });
    expect(field).toHaveAccessibleDescription(
      'No value yet: the Hub sends nothing until one is set.',
    );

    await userEvent.type(field, '140');
    expect(onchange).toHaveBeenLastCalledWith('140');
    expect(field).toHaveAccessibleDescription(
      'A percentage from 0 to 100. Until then it is saved without a value, and the Hub sends nothing.',
    );

    await userEvent.clear(field);
    await userEvent.type(field, '60');
    expect(onchange).toHaveBeenLastCalledWith('60');
    expect(field).toHaveAccessibleDescription(/From 0 to 100/);
  });

  it('takes a thermostat’s target in its degrees', async () => {
    const onchange = vi.fn();
    const spec: HaValueSpec = {
      kind: 'slider',
      range: { low: 15, high: 32, step: 0.5, unit: '°C' },
    };
    render(HaValueField, { spec, value: '22.5', onchange });
    const field = screen.getByRole('spinbutton', { name: 'Value (°C)' });
    expect(field).toHaveValue(22.5);
    expect(field).toHaveAttribute('min', '15');
    expect(field).toHaveAttribute('max', '32');
    expect(field).toHaveAttribute('step', '0.5');
    expect(field).toHaveAccessibleDescription(/From 15 to 32, in steps of 0\.5\./);

    await userEvent.clear(field);
    await userEvent.type(field, '60');
    expect(onchange).toHaveBeenLastCalledWith('60');
    expect(field).toHaveAccessibleDescription(/15.*32/);
    expect(field).toHaveAttribute('aria-invalid', 'true');
  });

  it('offers a select’s options, and shows a value the catalog does not offer now', async () => {
    const onchange = vi.fn();
    render(HaValueField, { spec: select, value: 'Radio', onchange });
    const field = screen.getByRole('combobox', { name: 'Value' });
    expect(field).toHaveValue('Radio');
    expect(field).toHaveAccessibleDescription(
      'Radio is not offered right now. It stays saved, and the Hub sends nothing until the device offers it again.',
    );
    expect(screen.getAllByRole('option').map((option) => option.textContent)).toEqual([
      'No value',
      'Radio',
      'TV',
      'HDMI 2',
    ]);

    await userEvent.selectOptions(field, 'HDMI 2');
    expect(onchange).toHaveBeenCalledWith('HDMI 2');
    expect(field).toHaveValue('HDMI 2');
    expect(field).not.toHaveAttribute('aria-invalid');
    expect(screen.queryByRole('option', { name: 'Radio' })).toBeNull();
  });

  it('clears a select’s value with No value', async () => {
    const onchange = vi.fn();
    render(HaValueField, { spec: select, value: 'TV', onchange });
    const field = screen.getByRole('combobox', { name: 'Value' });
    await userEvent.selectOptions(field, 'No value');
    expect(onchange).toHaveBeenLastCalledWith('');
    expect(field).toHaveValue('');
    expect(field).toHaveAccessibleDescription(
      'No value yet: the Hub sends nothing until one is set.',
    );
  });
});

describe('HaValueField: a slider changed by a step', () => {
  const level: HaValueSpec = { kind: 'slider', by: { unit: '%', step: 1, max: 100 } };
  const way = () => screen.getByRole('combobox', { name: 'What a press does' });

  it('increases or decreases it, or sets it', async () => {
    const onchange = vi.fn();
    render(HaValueField, { spec: level, value: '40', onchange });
    expect(way()).toHaveDisplayValue('Set to');

    await userEvent.selectOptions(way(), 'Increase by');
    const amount = screen.getByRole('spinbutton', { name: 'Amount (%)' });
    expect(amount).toHaveValue(null);
    expect(amount).toHaveAccessibleDescription(/No value yet/);
    await userEvent.type(amount, '5');
    expect(onchange).toHaveBeenLastCalledWith('by +5');
    expect(amount).toHaveAccessibleDescription(/In steps of 1, up to 100 %/);

    await userEvent.selectOptions(way(), 'Decrease by');
    expect(onchange).toHaveBeenLastCalledWith('by -5');
    await userEvent.selectOptions(way(), 'Set to');
    expect(onchange).toHaveBeenLastCalledWith('');
    expect(screen.getByRole('spinbutton', { name: 'Value (%)' })).toHaveValue(null);
  });

  it('says when the amount would not be sent', async () => {
    render(HaValueField, { spec: level, value: 'by +500' });
    expect(screen.getByRole('spinbutton', { name: 'Amount (%)' })).toHaveAccessibleDescription(
      /A number up to 100 %, more than 0/,
    );
  });

  it('shows a stored step the catalog does not offer now', () => {
    render(HaValueField, { spec: slider, value: 'by -5' });
    expect(way()).toHaveDisplayValue('Decrease by');
    expect(screen.getByRole('spinbutton', { name: 'Value' })).toHaveValue(5);
    expect(screen.getByRole('spinbutton')).toHaveAccessibleDescription(/does not offer steps/);
  });

  it('only sets a slider without steps, and one in an activity step', () => {
    const { unmount } = render(HaValueField, { spec: slider, value: '' });
    expect(screen.queryByRole('combobox')).toBeNull();
    unmount();
    render(HaValueField, { spec: level, value: '', changes: false });
    expect(screen.queryByRole('combobox')).toBeNull();
  });
});

describe('a step of a sequence', () => {
  const lounge: Device = {
    id: '21',
    name: 'Lounge',
    type: 'HomeAssistant',
    commands: [
      { name: 'Toggle', kind: 'switch', ha: { key: 'toggle' } },
      { name: 'Brightness', kind: 'slider', ha: { key: 'brightness' } },
      { name: 'Input', kind: 'select', options: ['TV', 'HDMI 2'], ha: { key: 'input' } },
    ],
  };
  const props = (step: ActivityStep, onchange = vi.fn()) => ({
    step,
    position: 1,
    count: 1,
    devices: [lounge],
    onchange,
    onmove: vi.fn(),
    ondelete: vi.fn(),
  });

  it('sets the value of a Home Assistant slider, and keeps the rest of the step', async () => {
    const onchange = vi.fn();
    const step = { type: 'Command', deviceId: '21', command: 'Brightness', delay: 300 };
    render(StepRow, props(step, onchange));
    const field = screen.getByRole('spinbutton', { name: 'Value (%)' });

    await userEvent.type(field, '60');
    expect(onchange).toHaveBeenLastCalledWith({ ...step, value: 0.6 });
  });

  it('stores a thermostat’s target as a part of its range', async () => {
    // The editor gives the row the step it made, also between two digits.
    const onchange = vi.fn((next: ActivityStep): void => void rerender(shown(next)));
    const heating: Device = {
      ...lounge,
      commands: [
        {
          name: 'Temperature',
          kind: 'slider',
          range: [15, 32],
          step: 0.5,
          unit: '°C',
          ha: { key: 'temperature' },
        },
      ],
    };
    const step = { type: 'Command', deviceId: '21', command: 'Temperature' };
    const shown = (of: ActivityStep) => ({ ...props(of, onchange), devices: [heating] });
    const { rerender } = render(StepRow, shown(step));
    const field = screen.getByRole('spinbutton', { name: 'Value (°C)' });
    await userEvent.type(field, '22.5');
    expect(onchange).toHaveBeenLastCalledWith({ ...step, value: 0.441176 });
    expect(field).toHaveValue(22.5);
  });

  it('keeps a stored value it shows, and drops it with the field emptied', async () => {
    const onchange = vi.fn();
    // 33.3 % in the field, 0.3333 stored: typed back to what it showed, it is kept as stored.
    const step = { type: 'Command', deviceId: '21', command: 'Brightness', value: 0.3333 };
    const { rerender } = render(StepRow, props(step, onchange));
    const field = screen.getByRole('spinbutton', { name: 'Value (%)' });
    expect(field).toHaveValue(33.3);
    await userEvent.type(field, '{Backspace}3');
    expect(onchange).toHaveBeenLastCalledWith({ ...step, value: 0.3333 });

    await userEvent.clear(field);
    const emptied = { ...step } as ActivityStep;
    delete emptied.value;
    expect(onchange).toHaveBeenLastCalledWith(emptied);
    await rerender(props(emptied, onchange));
    expect(field).toHaveAccessibleDescription(
      'No value yet: the Hub sends nothing until one is set.',
    );
  });

  it('keeps an option the catalog does not offer now, and clears it with No value', async () => {
    const onchange = vi.fn();
    const step = { type: 'Command', deviceId: '21', command: 'Input', value: 'Radio' };
    render(StepRow, props(step, onchange));
    const field = screen.getByRole('combobox', { name: 'Value' });
    expect(field).toHaveValue('Radio');

    await userEvent.selectOptions(field, 'HDMI 2');
    expect(onchange).toHaveBeenLastCalledWith({ ...step, value: 'HDMI 2' });
    await userEvent.selectOptions(field, 'No value');
    const cleared = { ...step } as ActivityStep;
    delete cleared.value;
    expect(onchange).toHaveBeenLastCalledWith(cleared);
  });

  it('shows the value of the step it is given, also after a move', async () => {
    const step = { type: 'Command', deviceId: '21', command: 'Brightness', value: 0.2 };
    const { rerender } = render(StepRow, props(step));
    const field = screen.getByRole('spinbutton', { name: 'Value (%)' });
    await userEvent.clear(field);
    await userEvent.type(field, '1');
    expect(field).toHaveValue(1);

    // The rows are kept by place: another step moved into this one shows its own value.
    await rerender(props({ ...step, value: 0.75 }));
    expect(screen.getByRole('spinbutton', { name: 'Value (%)' })).toHaveValue(75);
  });

  it('sets a slider to a value only, also one a key may change by a step', () => {
    const marked: Device = {
      ...lounge,
      commands: [{ name: 'Brightness', kind: 'slider', by: true, ha: { key: 'brightness' } }],
    };
    const step = { type: 'Command', deviceId: '21', command: 'Brightness' };
    render(StepRow, { ...props(step), devices: [marked] });
    expect(screen.getByRole('spinbutton', { name: 'Value (%)' })).toBeInTheDocument();
    expect(screen.queryByRole('combobox', { name: 'What a press does' })).toBeNull();
  });

  it('offers no value for a command that takes none', () => {
    render(StepRow, props({ type: 'Command', deviceId: '21', command: 'Toggle' }));
    expect(screen.queryByRole('spinbutton', { name: 'Value (%)' })).toBeNull();
    expect(screen.queryByRole('combobox', { name: 'Value' })).toBeNull();
  });

  it('keeps a command the device no longer has as its own entry, until another is picked', async () => {
    const onchange = vi.fn();
    const step = { type: 'Command', deviceId: '21', command: 'Gone', delay: 300 };
    render(StepRow, props(step, onchange));
    const command = screen.getByRole('combobox', { name: 'Command' }) as HTMLSelectElement;
    expect(
      Array.from(command.querySelectorAll('option'), (option) => option.textContent?.trim()),
    ).toEqual(['Gone', 'Toggle', 'Brightness', 'Input']);
    expect(command.selectedOptions[0]?.textContent?.trim()).toBe('Gone');

    // Picking it again changes nothing: the step keeps its command as it is.
    await userEvent.selectOptions(command, 'Gone');
    expect(onchange).not.toHaveBeenCalled();

    await userEvent.selectOptions(command, 'Toggle');
    expect(onchange).toHaveBeenLastCalledWith({ ...step, command: 'Toggle' });
  });

  it('picks one of two commands of one name by its transport, and offers a value only on `ha`', async () => {
    // A Combined device with Input on IR and on Home Assistant (docs/API.md 3.10).
    const tv: Device = {
      id: '30',
      name: 'Living TV',
      type: 'Combined',
      transports: ['ir', 'ha'],
      commands: [
        { id: 'c_1', name: 'Input', transport: 'ir' },
        { id: 'c_2', name: 'Input', transport: 'ha', ha: { device: '21', key: 'input' } },
      ],
    };
    const onchange = vi.fn();
    const step = {
      type: 'Command',
      deviceId: '30',
      command: 'Input',
      commandId: 'c_1',
      transport: 'ir',
    };
    const shown = (of: ActivityStep) => ({
      ...props(of, onchange),
      devices: [tv],
      inventory: [tv, lounge],
    });
    const { rerender } = render(StepRow, shown(step));
    const command = screen.getByRole('combobox', { name: 'Command' });
    expect(
      Array.from(command.querySelectorAll('option'), (option) => option.textContent?.trim()),
    ).toEqual(['Input [IR]', 'Input [HA]']);
    expect(screen.queryByRole('combobox', { name: 'Value' })).toBeNull();

    await userEvent.selectOptions(command, 'Input [HA]');
    const onHa = {
      type: 'Command',
      deviceId: '30',
      command: 'Input',
      commandId: 'c_2',
      transport: 'ha',
    };
    expect(onchange).toHaveBeenLastCalledWith(onHa);

    await rerender(shown(onHa));
    await userEvent.selectOptions(screen.getByRole('combobox', { name: 'Value' }), 'HDMI 2');
    expect(onchange).toHaveBeenLastCalledWith({ ...onHa, value: 'HDMI 2' });

    // Back to the IR command of the same name: its value goes, and so does the field.
    await rerender(shown({ ...onHa, value: 'HDMI 2' }));
    await userEvent.selectOptions(screen.getByRole('combobox', { name: 'Command' }), 'Input [IR]');
    expect(onchange).toHaveBeenLastCalledWith(step);
  });
});
