import { render, screen } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { describe, expect, it, vi } from 'vitest';
import PluginConfigFields from './PluginConfigFields.svelte';

/** Kinds as plugins write them, in any case. */
const fields = [
  { key: 'host', label: 'Host', placeholder: '192.168.1.20' },
  { key: 'port', label: 'Port', type: 'Number' },
  { key: 'psk', label: 'Key', type: 'Password' },
  { key: 'use_ir', label: 'Use IR', type: 'Boolean' },
  { key: 'mac', type: 'string' },
];

describe('PluginConfigFields', () => {
  it('draws each setting by its kind, with what is stored', () => {
    render(PluginConfigFields, {
      fields,
      values: { host: '10.0.0.9', port: '8002', psk: 'secret', use_ir: true },
      onchange: vi.fn(),
    });

    expect(screen.getByRole('textbox', { name: 'Host' })).toHaveValue('10.0.0.9');
    expect(screen.getByRole('textbox', { name: 'Host' })).toHaveAttribute(
      'placeholder',
      '192.168.1.20',
    );
    expect(screen.getByRole('spinbutton', { name: 'Port' })).toHaveValue(8002);
    expect(screen.getByLabelText('Key')).toHaveAttribute('type', 'password');
    expect(screen.getByRole('button', { name: 'Show password' })).toBeInTheDocument();
    expect(screen.getByRole('switch', { name: 'Use IR' })).toBeChecked();
    // A field without a label is named by its key.
    expect(screen.getByRole('textbox', { name: 'mac' })).toHaveValue('');
  });

  it('reports each change by key', async () => {
    const onchange = vi.fn();
    render(PluginConfigFields, { fields, values: { use_ir: true }, onchange });

    await userEvent.type(screen.getByRole('textbox', { name: 'mac' }), 'A');
    expect(onchange).toHaveBeenLastCalledWith('mac', 'A');
    await userEvent.click(screen.getByRole('switch', { name: 'Use IR' }));
    expect(onchange).toHaveBeenLastCalledWith('use_ir', false);
  });
});
