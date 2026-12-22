import { render, screen } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { describe, expect, it, vi } from 'vitest';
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

  it('draws the password toggle as an icon that follows the state', async () => {
    const user = userEvent.setup();
    render(TextField, {
      props: {
        label: 'Password',
        type: 'password',
        showPasswordLabel: 'Show password',
        hidePasswordLabel: 'Hide password',
      },
    });
    const shown = screen.getByRole('button', { name: 'Show password' });
    const eye = shown.querySelector('path')?.getAttribute('d');

    expect(shown).toHaveAttribute('title', 'Show password');
    expect(shown.textContent?.trim()).toBe('');
    expect(eye).toBeTruthy();

    await user.click(shown);

    const hidden = screen.getByRole('button', { name: 'Hide password' });
    expect(hidden).toHaveAttribute('title', 'Hide password');
    expect(hidden.querySelector('path')?.getAttribute('d')).not.toBe(eye);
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

  it('shows the error instead of the hint', () => {
    render(TextField, {
      props: { label: 'Hub address', hint: 'Use the address shown in Settings.', error: 'Bad.' },
    });

    expect(screen.getByLabelText('Hub address')).toHaveAccessibleDescription('Bad.');
    expect(screen.queryByText('Use the address shown in Settings.')).not.toBeInTheDocument();
  });

  it("keeps the caller's aria-describedby next to its own hint", () => {
    const outside = document.createElement('p');
    outside.id = 'outside-help';
    outside.textContent = 'Ask your admin.';
    document.body.append(outside);

    const { unmount } = render(TextField, {
      props: { label: 'Token', 'aria-describedby': 'outside-help' },
    });
    expect(screen.getByLabelText('Token')).toHaveAttribute('aria-describedby', 'outside-help');
    unmount();

    render(TextField, {
      props: { label: 'Token', hint: 'From the Hub.', 'aria-describedby': 'outside-help' },
    });
    expect(screen.getByLabelText('Token')).toHaveAccessibleDescription(
      'Ask your admin. From the Hub.',
    );
    outside.remove();
  });

  it('takes a code over several lines, monospaced, not spell-checked nor corrected', async () => {
    render(TextField, {
      props: { label: 'Infrared code', rows: 4, code: true, hint: 'Pronto hex' },
    });

    const field = screen.getByLabelText('Infrared code');
    expect(field.tagName).toBe('TEXTAREA');
    expect(field).toHaveAttribute('rows', '4');
    expect(field).toHaveAttribute('spellcheck', 'false');
    expect(field).toHaveAttribute('autocapitalize', 'off');
    expect(field).toHaveAttribute('autocorrect', 'off');
    expect(field).toHaveAccessibleDescription('Pronto hex');
    await userEvent.type(field, '0000{enter}006D');
    expect(field).toHaveValue('0000\n006D');
  });

  it('gives a multi-line field the attributes and handlers it is passed', async () => {
    const oninput = vi.fn();
    render(TextField, {
      props: {
        label: 'Body',
        rows: 3,
        name: 'body',
        maxlength: 64,
        required: true,
        placeholder: '{"on": true}',
        oninput,
      },
    });

    const field = screen.getByLabelText('Body');
    expect(field).toHaveAttribute('name', 'body');
    expect(field).toHaveAttribute('maxlength', '64');
    expect(field).toBeRequired();
    expect(field).toHaveAttribute('placeholder', '{"on": true}');
    await userEvent.type(field, 'x');
    expect(oninput).toHaveBeenCalled();
  });
});

describe('technical text direction', () => {
  it('keeps codes LTR while preserving their value and label', () => {
    render(TextField, {
      props: { label: 'קוד', code: true, rows: 3, value: '{"ip":"192.168.0.106"}' },
    });
    const field = screen.getByLabelText('קוד');
    expect(field).toHaveAttribute('dir', 'ltr');
    expect(field).toHaveValue('{"ip":"192.168.0.106"}');
  });
  it('lets ordinary labels inherit RTL and accepts an explicit direction', () => {
    render(TextField, { props: { label: 'שם', value: 'תאורת כניסה', dir: 'rtl' } });
    expect(screen.getByLabelText('שם')).toHaveAttribute('dir', 'rtl');
  });
  it('keeps a URL LTR without changing it', () => {
    render(TextField, {
      props: { label: 'כתובת', type: 'url', value: 'http://192.168.0.106:8089/' },
    });
    expect(screen.getByLabelText('כתובת')).toHaveAttribute('dir', 'ltr');
    expect(screen.getByLabelText('כתובת')).toHaveValue('http://192.168.0.106:8089/');
  });
});
