import { render, screen } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { describe, expect, it, vi } from 'vitest';
import { SignInError } from '../../lib/services/auth';
import SignInCard from './SignInCard.svelte';

describe('SignInCard', () => {
  it('signs in with the typed name and password', async () => {
    const signIn = vi.fn(() => Promise.resolve());
    render(SignInCard, { props: { signIn, hubName: 'Theatre Hub' } });
    expect(screen.getByText(/Theatre Hub/)).toBeInTheDocument();
    expect(screen.queryByRole('button', { name: 'AutoFill with Passwords' })).toBeNull();
    await userEvent.type(screen.getByLabelText('User name'), ' avi ');
    await userEvent.type(screen.getByLabelText('Password'), 'secret');
    await userEvent.click(screen.getByRole('button', { name: 'Sign in' }));
    expect(signIn).toHaveBeenCalledWith('avi', 'secret');
  });

  it('marks the fields and fills the selected Apple login without submitting it', async () => {
    const signIn = vi.fn(() => Promise.resolve());
    const pickPassword = vi.fn(async (): Promise<[string, string]> => ['guest', ' 00 Example ']);
    render(SignInCard, { props: { signIn, pickPassword } });
    const user = screen.getByLabelText('User name');
    const secret = screen.getByLabelText('Password');
    expect(user).toHaveValue('admin');
    expect(user).toHaveAttribute('autocomplete', 'username');
    expect(secret).toHaveAttribute('autocomplete', 'current-password');
    expect(secret).toHaveAttribute('type', 'password');
    await userEvent.click(screen.getByRole('button', { name: 'AutoFill with Passwords' }));
    expect(user).toHaveValue('guest');
    expect(secret).toHaveValue(' 00 Example ');
    expect(signIn).not.toHaveBeenCalled();
    await userEvent.click(screen.getByRole('button', { name: 'Sign in' }));
    expect(signIn).toHaveBeenCalledWith('guest', ' 00 Example ');
  });

  it('preserves admin for a password-only fill and preserves the form on cancellation', async () => {
    const signIn = vi.fn(() => Promise.resolve());
    const pickPassword = vi
      .fn<() => Promise<[string, string] | null>>()
      .mockResolvedValueOnce(['', 'example'])
      .mockResolvedValueOnce(null);
    render(SignInCard, { props: { signIn, pickPassword } });
    const fill = screen.getByRole('button', { name: 'AutoFill with Passwords' });
    await userEvent.click(fill);
    await userEvent.click(fill);
    expect(screen.getByLabelText('User name')).toHaveValue('admin');
    expect(screen.getByLabelText('Password')).toHaveValue('example');
    expect(signIn).not.toHaveBeenCalled();
  });

  it('shows a wrong password inline', async () => {
    const signIn = vi.fn(() => Promise.reject(new SignInError('invalid', 'Invalid')));
    render(SignInCard, { props: { signIn } });
    await userEvent.type(screen.getByLabelText('User name'), 'avi');
    await userEvent.type(screen.getByLabelText('Password'), 'nope');
    await userEvent.click(screen.getByRole('button', { name: 'Sign in' }));
    expect(await screen.findByText('Wrong user name or password.')).toBeInTheDocument();
  });

  it('says how long a locked address waits', async () => {
    const signIn = vi.fn(() => Promise.reject(new SignInError('locked', 'Locked', 8)));
    render(SignInCard, { props: { signIn } });
    await userEvent.type(screen.getByLabelText('User name'), 'avi');
    await userEvent.type(screen.getByLabelText('Password'), 'nope');
    await userEvent.click(screen.getByRole('button', { name: 'Sign in' }));
    expect(await screen.findByText(/Wait 8 seconds/)).toBeInTheDocument();
  });
});
