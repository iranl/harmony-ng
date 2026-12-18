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
    expect(field).toHaveAccessibleDescription('A percentage from 0 to 100.');

    await userEvent.clear(field);
    await userEvent.type(field, '60');
    expect(onchange).toHaveBeenLastCalledWith('60');
    expect(field).toHaveAccessibleDescription(/From 0 to 100/);
  });

  it('offers a select’s options, and shows a value the catalog no longer has', async () => {
    const onchange = vi.fn();
    render(HaValueField, { spec: select, value: 'Radio', onchange });
    const field = screen.getByRole('combobox', { name: 'Value' });
    expect(field).toHaveValue('Radio');
    expect(field).toHaveAccessibleDescription(
      'Radio is no longer offered: the Hub sends nothing until another value is chosen.',
    );

    await userEvent.selectOptions(field, 'HDMI 2');
    expect(onchange).toHaveBeenCalledWith('HDMI 2');
    expect(field).toHaveValue('HDMI 2');
    expect(field).not.toHaveAttribute('aria-invalid');
    expect(screen.queryByRole('option', { name: 'Radio' })).toBeNull();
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

  it('keeps a stored value it shows, and drops it with the field emptied', async () => {
    const onchange = vi.fn();
    const step = { type: 'Command', deviceId: '21', command: 'Input', value: 'TV' };
    render(StepRow, props(step, onchange));
    const field = screen.getByRole('combobox', { name: 'Value' });
    expect(field).toHaveValue('TV');

    await userEvent.selectOptions(field, 'HDMI 2');
    expect(onchange).toHaveBeenLastCalledWith({ ...step, value: 'HDMI 2' });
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

  it('offers no value for a command that takes none', () => {
    render(StepRow, props({ type: 'Command', deviceId: '21', command: 'Toggle' }));
    expect(screen.queryByRole('spinbutton', { name: 'Value (%)' })).toBeNull();
    expect(screen.queryByRole('combobox', { name: 'Value' })).toBeNull();
  });
});
