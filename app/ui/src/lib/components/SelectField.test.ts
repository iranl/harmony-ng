import { render, screen } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { describe, expect, it, vi } from 'vitest';
import SelectField from './SelectField.svelte';

const options = [
  { value: 'UTC', label: 'UTC' },
  {
    label: 'Europe',
    options: [
      { value: 'Europe/Paris', label: 'Paris' },
      { value: 'Europe/Lisbon', label: 'Lisbon' },
    ],
  },
];

describe('SelectField', () => {
  it('names the select by its label, groups the options and reports the choice', async () => {
    const onchange = vi.fn();
    render(SelectField, { label: 'Time zone', options, value: 'UTC', onchange });
    const select = screen.getByRole('combobox', { name: 'Time zone' });
    expect(select).toHaveValue('UTC');
    expect(screen.getByRole('group', { name: 'Europe' })).toBeInTheDocument();

    await userEvent.selectOptions(select, 'Europe/Lisbon');
    expect(onchange).toHaveBeenCalledWith('Europe/Lisbon');
  });

  it('describes the select by its hint, or by its error instead', () => {
    const { rerender } = render(SelectField, { label: 'Log', options, hint: 'One at a time.' });
    const select = screen.getByRole('combobox', { name: 'Log' });
    expect(select).toHaveAccessibleDescription('One at a time.');
    expect(select).not.toHaveAttribute('aria-invalid');

    rerender({ label: 'Log', options, hint: 'One at a time.', error: 'Pick a log.' });
    expect(select).toHaveAccessibleDescription('Pick a log.');
    expect(select).toHaveAttribute('aria-invalid', 'true');
  });

  it('takes two options of the same label', () => {
    render(SelectField, {
      label: 'Source',
      options: [
        { value: 'a', label: 'Same' },
        { value: 'b', label: 'Same' },
      ],
    });
    expect(screen.getAllByRole('option', { name: 'Same' })).toHaveLength(2);
  });
});
