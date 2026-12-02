import { render, screen } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { describe, expect, it } from 'vitest';
import TextField from './TextField.svelte';

describe('TextField', () => {
  it('associates its label with the input', () => {
    render(TextField, { props: { label: 'Device name', value: 'Living room' } });

    const input = screen.getByLabelText('Device name');
    expect(input).toHaveValue('Living room');
  });

  it('describes the input with a hint', () => {
    render(TextField, {
      props: { label: 'Hub address', hint: 'Use the address shown in Settings.' },
    });

    expect(screen.getByLabelText('Hub address')).toHaveAccessibleDescription(
      'Use the address shown in Settings.',
    );
  });

  it('shows an error and marks the field invalid', () => {
    render(TextField, {
      props: { label: 'Hub address', value: '192.168.1.20', error: 'The Hub did not answer.' },
    });

    const input = screen.getByLabelText('Hub address');
    expect(input).toHaveAttribute('aria-invalid', 'true');
    expect(input).toHaveAccessibleDescription('The Hub did not answer.');
    expect(screen.getByText('The Hub did not answer.')).toBeInTheDocument();
  });

  it('accepts typing', async () => {
    const user = userEvent.setup();

    render(TextField, { props: { label: 'Device name' } });

    const input = screen.getByLabelText('Device name');
    await user.type(input, 'Bedroom TV');

    expect(input).toHaveValue('Bedroom TV');
  });

  it('toggles a password between hidden and shown', async () => {
    const user = userEvent.setup();

    render(TextField, {
      props: {
        label: 'Password',
        type: 'password',
        showPasswordLabel: 'Show password',
        hidePasswordLabel: 'Hide password',
      },
    });

    const input = screen.getByLabelText('Password');
    expect(input).toHaveAttribute('type', 'password');

    await user.click(screen.getByRole('button', { name: 'Show password' }));
    expect(input).toHaveAttribute('type', 'text');
    expect(screen.getByRole('button', { name: 'Hide password' })).toBeInTheDocument();

    await user.click(screen.getByRole('button', { name: 'Hide password' }));
    expect(input).toHaveAttribute('type', 'password');
  });

  it('disables the input and its password toggle', () => {
    render(TextField, {
      props: {
        label: 'Password',
        type: 'password',
        disabled: true,
        showPasswordLabel: 'Show password',
        hidePasswordLabel: 'Hide password',
      },
    });

    expect(screen.getByLabelText('Password')).toBeDisabled();
    expect(screen.getByRole('button', { name: 'Show password' })).toBeDisabled();
  });

  it('is reachable with the keyboard', async () => {
    const user = userEvent.setup();

    render(TextField, { props: { label: 'Device name' } });
    await user.tab();

    expect(screen.getByLabelText('Device name')).toHaveFocus();
  });
});
