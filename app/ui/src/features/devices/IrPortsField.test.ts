import { render, screen } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { describe, expect, it, vi } from 'vitest';
import IrPortsField from './IrPortsField.svelte';

const OPTIONS = [
  { value: '0', label: 'None' },
  { value: '7', label: 'All: Hub and both blasters' },
  { value: '1', label: 'Hub only' },
];

describe('IrPortsField', () => {
  it('keeps the list on a Hub with three outputs, an all-outputs mask shown as all', () => {
    render(IrPortsField, {
      props: { label: 'IR port', outputs: 3, value: 0x7f, options: OPTIONS, onchange: vi.fn() },
    });
    expect(screen.getByRole('combobox', { name: 'IR port' })).toHaveValue('7');
    expect(screen.queryByRole('button', { name: 'Blaster 3' })).not.toBeInTheDocument();
  });

  it('gives a Hub Pro 2400 one chip per output, each its own bit (#827)', async () => {
    const user = userEvent.setup();
    const onchange = vi.fn();
    render(IrPortsField, {
      props: { label: 'IR port', outputs: 7, value: 0b0000101, options: OPTIONS, onchange },
    });
    const chips = screen.getAllByRole('button', { pressed: true });
    expect(chips.map((c) => c.textContent?.trim())).toEqual(['Hub', 'Blaster 2']);
    expect(screen.getByRole('button', { name: 'Blaster 6' })).toHaveAttribute(
      'aria-pressed',
      'false',
    );

    await user.click(screen.getByRole('button', { name: 'Blaster 5' }));
    expect(onchange).toHaveBeenLastCalledWith(0b0100101);

    await user.click(screen.getByRole('button', { name: 'All' }));
    expect(onchange).toHaveBeenLastCalledWith(0x7f);

    await user.click(screen.getByRole('button', { name: 'None' }));
    expect(onchange).toHaveBeenLastCalledWith(0);
  });

  it('sends a command on the device port until the switch is off', async () => {
    const user = userEvent.setup();
    const onchange = vi.fn();
    render(IrPortsField, {
      props: {
        label: 'Emitter port',
        outputs: 7,
        value: 0,
        options: OPTIONS,
        useDevice: 'Default (device setting)',
        onchange,
      },
    });
    expect(screen.queryByRole('button', { name: 'Hub' })).not.toBeInTheDocument();
    await user.click(screen.getByRole('switch', { name: /Default \(device setting\)/ }));
    expect(onchange).toHaveBeenLastCalledWith(0x7f);
  });

  it('adds the remote to a command on the device port, and goes back to it', async () => {
    const user = userEvent.setup();
    const onchange = vi.fn();
    const { rerender } = render(IrPortsField, {
      props: {
        label: 'Emitter port',
        outputs: 3,
        value: 0,
        options: OPTIONS,
        useDevice: 'Default (device setting)',
        remote: true,
        devicePort: 1,
        onchange,
      },
    });
    await user.click(screen.getByRole('switch', { name: /RF remote|output_remote/ }));
    expect(onchange).toHaveBeenLastCalledWith(0x81);
    await rerender({ value: 0x81 });
    await user.click(screen.getByRole('switch', { name: /RF remote|output_remote/ }));
    expect(onchange).toHaveBeenLastCalledWith(0);
  });

  it('lets a command send on the remote alone: none of the Hub outputs', async () => {
    const user = userEvent.setup();
    const onchange = vi.fn();
    render(IrPortsField, {
      props: {
        label: 'Emitter port',
        outputs: 3,
        value: 0x81,
        options: OPTIONS,
        useDevice: 'Default (device setting)',
        remote: true,
        devicePort: 1,
        onchange,
      },
    });
    await user.selectOptions(screen.getByRole('combobox', { name: 'Emitter port' }), 'remote-only');
    expect(onchange).toHaveBeenLastCalledWith(0x80);
  });

  it('keeps a command’s last chip on: turning every output off is the switch', async () => {
    const user = userEvent.setup();
    const onchange = vi.fn();
    render(IrPortsField, {
      props: {
        label: 'Emitter port',
        outputs: 7,
        value: 0b0001000,
        options: OPTIONS,
        useDevice: 'Default (device setting)',
        onchange,
      },
    });
    const last = screen.getByRole('button', { name: 'Blaster 3' });
    expect(last).toBeDisabled();
    await user.click(last);
    expect(onchange).not.toHaveBeenCalled();
    expect(screen.getByRole('button', { name: 'Hub' })).toBeEnabled();
  });
});
