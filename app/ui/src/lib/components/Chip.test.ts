import { render, screen } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { describe, expect, it, vi } from 'vitest';
import Chip from './Chip.svelte';

describe('Chip', () => {
  it('reads a state chip as text', () => {
    render(Chip, { props: { label: 'TV on' } });

    expect(screen.getByText('TV on')).toBeInTheDocument();
    expect(screen.queryByRole('button')).not.toBeInTheDocument();
  });

  it('toggles a filter chip and exposes aria-pressed', async () => {
    const user = userEvent.setup();
    const onchange = vi.fn();

    render(Chip, {
      props: { label: 'Infrared', variant: 'filter', selected: false, onchange },
    });

    const chip = screen.getByRole('button', { name: 'Infrared' });
    expect(chip).toHaveAttribute('aria-pressed', 'false');

    await user.click(chip);

    expect(chip).toHaveAttribute('aria-pressed', 'true');
    expect(onchange).toHaveBeenCalledWith(true);
  });

  it('toggles with the keyboard', async () => {
    const user = userEvent.setup();

    render(Chip, { props: { label: 'Infrared', variant: 'filter', selected: false } });

    await user.tab();
    await user.keyboard('{Enter}');

    expect(screen.getByRole('button', { name: 'Infrared' })).toHaveAttribute(
      'aria-pressed',
      'true',
    );
  });

  it('does not toggle a disabled filter chip', async () => {
    const user = userEvent.setup();
    const onchange = vi.fn();

    render(Chip, {
      props: {
        label: 'Infrared',
        variant: 'filter',
        selected: false,
        disabled: true,
        onchange,
      },
    });

    const chip = screen.getByRole('button', { name: 'Infrared' });
    expect(chip).toBeDisabled();
    await user.click(chip);

    expect(chip).toHaveAttribute('aria-pressed', 'false');
    expect(onchange).not.toHaveBeenCalled();
  });
});
