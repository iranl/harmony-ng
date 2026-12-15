import { render, screen } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { describe, expect, it, vi } from 'vitest';
import IconChoiceGrid from './IconChoiceGrid.svelte';

const choices = [
  { key: 'tv', label: 'TV', paths: ['M0 0h1'] },
  { key: 'fan', label: 'Fan', paths: ['M1 1h1'] },
];

describe('IconChoiceGrid', () => {
  it('is one choice among named icons, the chosen one checked', async () => {
    const onchange = vi.fn();
    render(IconChoiceGrid, { label: 'Icon', choices, value: 'fan', onchange });

    const group = screen.getByRole('radiogroup', { name: 'Icon' });
    expect(group).toContainElement(screen.getByRole('radio', { name: 'Fan', checked: true }));
    expect(screen.getByRole('radio', { name: 'TV' })).not.toBeChecked();

    await userEvent.click(screen.getByRole('radio', { name: 'TV' }));
    expect(onchange).toHaveBeenCalledWith('tv');
  });
});
