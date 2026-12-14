import { render, screen } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { describe, expect, it, vi } from 'vitest';
import { SignInError, type SignInFailure } from '../../lib/services/session.svelte';
import SignInCard from './SignInCard.svelte';

function renderCard(signIn = vi.fn(async () => {})) {
  render(SignInCard, { session: { signIn } });
  return signIn;
}

async function fill(username: string, password: string): Promise<void> {
  await userEvent.type(screen.getByLabelText('User name'), username);
  await userEvent.type(screen.getByLabelText('Password'), password);
  await userEvent.click(screen.getByRole('button', { name: 'Sign in' }));
}

describe('SignInCard', () => {
  it('signs in with the name, trimmed, and the password as typed', async () => {
    const signIn = renderCard();

    await fill(' admin ', ' secret ');

    expect(signIn).toHaveBeenCalledWith('admin', ' secret ');
    expect(screen.queryByRole('alert')).toBeNull();
  });

  it.each<[SignInFailure, string]>([
    [{ reason: 'invalid' }, 'Wrong user name or password.'],
    [{ reason: 'locked', retryAfter: 4 }, 'Too many attempts: try again in 4 seconds.'],
    [{ reason: 'unreachable' }, 'The Hub did not answer: check the connection and try again.'],
    [{ reason: 'failed', message: 'busy' }, 'Something went wrong: busy'],
  ])('shows a %o failure inline and clears the password', async (failure, text) => {
    renderCard(
      vi.fn(async () => {
        throw new SignInError(failure);
      }),
    );

    await fill('admin', 'wrong');

    expect(await screen.findByRole('alert')).toHaveTextContent(text);
    expect(screen.getByLabelText('Password')).toHaveValue('');
    expect(screen.getByLabelText('User name')).toHaveValue('admin');
  });

  it('sends one request while the first is running, also from the Enter key', async () => {
    let finish: () => void = () => {};
    const signIn = renderCard(vi.fn(() => new Promise<void>((resolve) => (finish = resolve))));

    await fill('admin', 'secret');
    await userEvent.type(screen.getByLabelText('User name'), '{Enter}');
    finish();

    expect(signIn).toHaveBeenCalledTimes(1);
  });
});
