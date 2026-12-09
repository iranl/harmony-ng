import { render, screen } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { describe, expect, it, vi } from 'vitest';
import SwitchRow from './SwitchRow.svelte';

describe('SwitchRow', () => {
  it('is a switch with its whole row as the hit area', () => {
    render(SwitchRow, {
      props: { label: 'Wi-Fi', description: 'Living room network', checked: true },
    });

    const control = screen.getByRole('switch', { name: /Wi-Fi/ });
    expect(control).toHaveAttribute('aria-checked', 'true');
    expect(control).toHaveAccessibleDescription('Living room network');
  });

  it('toggles when the row is clicked', async () => {
    const user = userEvent.setup();
    const onchange = vi.fn();

    render(SwitchRow, { props: { label: 'Wi-Fi', checked: false, onchange } });

    const control = screen.getByRole('switch', { name: 'Wi-Fi' });
    await user.click(control);

    expect(control).toHaveAttribute('aria-checked', 'true');
    expect(onchange).toHaveBeenCalledWith(true);
  });

  it('toggles with the keyboard', async () => {
    const user = userEvent.setup();

    render(SwitchRow, { props: { label: 'Wi-Fi', checked: false } });

    const control = screen.getByRole('switch', { name: 'Wi-Fi' });
    await user.tab();
    expect(control).toHaveFocus();

    await user.keyboard(' ');

    expect(control).toHaveAttribute('aria-checked', 'true');
  });

  it('does not toggle when disabled', async () => {
    const user = userEvent.setup();
    const onchange = vi.fn();

    render(SwitchRow, { props: { label: 'Wi-Fi', checked: false, disabled: true, onchange } });

    const control = screen.getByRole('switch', { name: 'Wi-Fi' });
    expect(control).toBeDisabled();
    await user.click(control);

    expect(control).toHaveAttribute('aria-checked', 'false');
    expect(onchange).not.toHaveBeenCalled();
  });
});
